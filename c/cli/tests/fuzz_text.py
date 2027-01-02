"""Feeds damaged text to `moxi create`, best to a build with sanitizers.

    python c/cli/tests/fuzz_text.py MOXI [--count N] [--seed N]

Changes bytes, cells and lines of the folder in tests/data/everything, of
tables with a row of types, of BIOM tables in JSON, of Newick text, and of the
values of options. The program must end with status 0, 1 or 2. With status 0, `moxi validate` must
accept the file that it wrote; otherwise there is one line on standard error
and no file.
"""

import argparse
import os
import random
import shutil
import subprocess
import sys
import tempfile

DATA = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data")
WORDS = [b"", b"NA", b'"', b'""', b"[", b"]", b"[a;b", b"[[1];[2;NA]]", b"\\",
         b"(", b")", b";", b"=", b"/", b":", b"0", b"-1", b"1e999", b"NaN",
         b"18446744073709551616", b"-9223372036854775809", b"3.5e38", b"100",
         b"enum()", b"enum(a;b)", b"ordered32(x)", b"ref(samples)", b"ref64(asv)",
         b"list(" * 70 + b"int8" + b")" * 70, b"list(enum(a))", b"uint8", b"bool",
         b"float32", b"string", b"date[]", b"reason(age)", b"reason(age;enum(x))",
         b"2020-02-30", b"-290308-12-21T19:59:05.224192Z", b"\xff", b"\0",
         b"\xe6\x97\xa5", b"level=Genus", b"rooted=no", b"chunk_rows=1;1;1",
         b"type=bool", b"layout=dense", b"symmetric=yes", b"row_map=uint64",
         b"'95:x'", b"85/97", b"[&support=95]", b"[&&NHX:B=5]", b":1:2:3",
         b"#moxi:types", b"null", b'{"a": 1}', b'"id": "x"', b"x" * 5000, b"\t", b"\n", b"\r", b"field/sample/age"]
NEWICK = [b"((OTU_1:0.1,OTU_2:0.2)95:0.05[3],(OTU_3,OTU_4)'94.0:g__X':0.2)R;",
          b"((OTU_1[&&NHX:B=1],OTU_2:1:2:3)85.2/97:1[&&NHX:S=x:B=100],"
          b"(OTU_3,OTU_4)[&rate={1,2},posterior=\"0.9\"]:1:95)57387;",
          b"node,parent,tip,length,label,support\n#moxi:types,uint64,string,"
          b"float32,string,float64\n0,4,OTU_1,1,,\n1,4,OTU_2,2,,\n"
          b"4,5,,3,x,95\n2,5,OTU_3,,,\n5,,,,,\n"]
TABLE = b"id\ta\tb\tc\nOTU_1\t5\t0\t2\nOTU_2\t0\t1\t0\nOTU_3\t0\t0\t9\nOTU_4\t1\t0\tNA\n"
RESULTS = (b"id\ttwin\tp\na\tb\t0.5\nb\ta\t0.1\n", b"id\tterm\tp\na\tx\t1\na\ty\t2\n",
           b",p\na,1\nb,2\n")
# Options of --metadata, of --features, of a table of --results, and actions and options of the command: the
# values that are bytes can be damaged.
OF_FIELDS = [
    ["--type", b"site", b"ordered(gut;skin)"], ["--type", b"tags", b"list(string)"],
    ["--type", b"why", b"reason(age;enum8(not_collected))"],
    ["--enum", b"site", b"gut", b"skin"], ["--ordered", b"grade", b"a", b"b"],
    ["--reason", b"why", b"age"], ["--ref", b"twin", b"samples"],
    ["--sep", b"comma"], ["--no-quotes"], ["--on", b"samples"], ["--no-refs"],
    ["--tag", b"result"], ["--tag", b"unit", b"x"], ["--prefix", b"p_"]]
OF_MATRIX = [
    ["--store", b"uint8", b"dense"], ["--store", b"sparse", b"implicit-missing"],
    ["--keep-nan"], ["--name", b"m"], ["--rows", b"f"], ["--cols", b"samples"],
    ["--no-refs"], ["--tag", b"raw"]]
OF_RESULTS = [
    ["--name", b"r"], ["--no-refs"], ["--ref", b"id", b"samples"], ["--tag", b"result"],
    ["--prefix", b"p_"], ["--cols", b"pcs"], ["--rows", b"samples"], ["--type", b"a", b"string"]]
OF_TREE = [["--rooted"], ["--unrooted"], ["--node-labels", b"support"],
           ["--name", b"t"], ["--prune"], ["--tag", b"k", b"v"]]
ACTIONS = [
    ["--attr", b"lab:x", b"2020-01-01", b"2020-01-02", "--as", b"date", "--on", b"age"],
    ["--attr", b"value_type", b"count", "--on", b"table"],
    ["--attr", b"lab:l", b"[[1;2];[]]", "--as", b"list(list(uint8))"],
    ["--attr", b"unit", b"years", "--on", b"samples", b"age"],
    ["--attr", b"default", b"table"],
    ["--hierarchy", b"site", b"grade", "--on", b"samples", "--name", b"h",
     "--level-confidence", b"site", b"n"],
    ["--hierarchy", b"site", "--on", b"samples", "--clean-names"],
    ["--link", b"twin", "--to", b"samples"]]
COMMAND = [["--compression", b"zstd", b"3"], ["--chunk-cells", b"2"], ["--strict"],
           ["--step-duration", b"1.5"], ["--step-citation", b"10.1/x"]]


def damage(r, data):
    for _ in range(r.choice([1, 1, 1, 2, 5])):
        kind = r.randrange(7)
        at = r.randrange(len(data) + 1)
        if kind == 0:      # a byte
            data = data[:at] + bytes([r.randrange(256)]) + data[at + 1:]
        elif kind == 1:    # a word in between
            data = data[:at] + r.choice(WORDS) + data[at:]
        elif kind == 2:    # something is gone
            data = data[:at] + data[at + r.choice([1, 3, 30]):]
        elif kind == 3:    # the end is gone
            data = data[:at]
        else:              # another cell, a cell moved, a line twice
            sep = r.choice([b"\t", b"\t", b"\n", b";", b","])
            parts = data.split(sep)
            i, k = r.randrange(len(parts)), r.randrange(len(parts))
            parts[i] = r.choice(WORDS) if kind == 4 else parts[k]
            if kind == 6:
                parts.insert(k, parts[i])
            data = sep.join(parts)
    return data


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("moxi")
    p.add_argument("--count", type=int, default=2000)
    p.add_argument("--seed", type=int, default=1)
    a = p.parse_args()
    moxi = os.path.abspath(a.moxi)
    counts = [0, 0, 0]
    failed = 0
    everything = os.path.join(DATA, "everything")
    files = sorted(os.listdir(everything))
    for seed in range(a.seed, a.seed + a.count):
        r = random.Random(seed)
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "out.moxi")

            def spoilt(name, data):
                with open(os.path.join(tmp, name), "wb") as f:
                    f.write(damage(r, data) if r.random() < 0.6 else data)
                return os.path.join(tmp, name)

            def read(name):
                with open(os.path.join(DATA, name), "rb") as f:
                    return f.read()
            if r.random() < 0.5:
                folder = os.path.join(tmp, "folder")
                shutil.copytree(everything, folder)
                for name in r.sample(files, r.choice([1, 1, 2])):
                    if r.random() < 0.4:
                        name = "moxi.tsv"
                    with open(os.path.join(folder, name), "rb") as f:
                        data = damage(r, f.read())
                    with open(os.path.join(folder, name), "wb") as f:
                        f.write(data)
                args = ["--from", folder] + ["--reencode"] * r.randrange(2)
            else:
                def some(options, most):
                    out = []
                    for option in r.sample(options, r.randrange(most + 1)):
                        for x in option:
                            if isinstance(x, bytes):
                                if r.random() < 0.15:
                                    x = damage(r, x)
                                x = x.replace(b"\0", b"").decode("utf-8", "ignore")
                            out.append(x)
                    return out
                if r.random() < 0.3:
                    args = ["--from", spoilt("t.biom", read(r.choice(
                        ["biom_rich.json", "biom_format.json"])))]
                    args += some(OF_MATRIX[:4], 2)
                else:
                    table = os.path.join(tmp, "table.tsv")
                    with open(table, "wb") as f:
                        f.write(TABLE if r.random() < 0.8 else damage(r, TABLE))
                    args = ["--metadata", spoilt("s.csv", read(r.choice(
                        ["typed.csv", "typed_row.csv"]))), *some(OF_FIELDS, 2)]
                    args += ["--features", table, *some(OF_MATRIX, 2)]
                    if r.random() < 0.5:
                        args += ["--results", spoilt("r.tsv", r.choice([TABLE, NEWICK[0], *RESULTS])),
                                 *some(OF_RESULTS, 2)]
                    if r.random() < 0.5:
                        args += ["--tree", spoilt("t.nwk", r.choice(NEWICK))]
                        args += some(OF_TREE, 1)
                    args += some(ACTIONS, 2)
                if r.random() < 0.3:
                    args += ["--history", spoilt("h", read("history.csv"))]
                args += some(COMMAND, 1)
            args = [moxi, "create", out, *args]
            done = subprocess.run(args, capture_output=True, timeout=60)
            code, err = done.returncode, done.stderr
            lines = [x for x in err.split(b"\n") if x.startswith(b"moxi: ")
                     and not x.startswith(b"moxi: warning: ")]
            bad = None
            if code not in (0, 1, 2) or b"Sanitizer" in err or \
                    b"runtime error" in err:
                bad = "status %d" % code
            elif code == 0:
                done = subprocess.run([moxi, "validate", out],
                                      capture_output=True)
                if done.returncode:
                    bad = "wrote an invalid file: %r" % done.stderr
                again = os.path.join(tmp, "again")
                done = subprocess.run([moxi, "export", out, "--all", "--to", again],
                                      capture_output=True)
                if done.returncode:
                    bad = "cannot be exported: %r" % done.stderr
            elif len(lines) != 1 or os.path.exists(out):
                bad = "not one line, or a file is left"
            if bad:
                failed += 1
                print("FAIL seed %d: %s\n  %s\n  %s" % (
                    seed, bad, " ".join(args), err.decode("utf-8", "replace")))
            else:
                counts[code] += 1
    print("fuzz: %d runs, %d accepted, %d refused as data, %d as arguments, "
          "%d failed" % (a.count, *counts, failed))
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
