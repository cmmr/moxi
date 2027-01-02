"""Tests BIOM tables in JSON on the ten published tables in testdata.

    python c/cli/tests/check_biom.py MOXI

For each matrix of the studies in testdata/moxi:

  1. `moxi export --format biom json` writes it, and what Python reads in that is compared with
     testdata/source, which was made from the published BIOM files by other programs:
     identifiers, counts, metadata of the samples, and taxonomy;
  2. `moxi create` makes a file of it, and that is exported again, as JSON and as a
     classic table. Both must be the same, byte for byte, as those of the first file, but
     for a taxon that is called `NA`, which is read as missing.

Needs nothing but Python. The metadata of a study hold the columns of all of its tables,
so only samples of the table are compared, and all columns.
"""

import json
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__)))))
SOURCE = os.path.join(ROOT, "testdata", "source")
PREFIX = re.compile(r"^(?:sh|[dkpcofgst])__")
PLACEHOLDERS = {"", "na", "unclassified", "unassigned", "unidentified",
                "unknown", "ambiguous_taxa"}


def rows(*path):
    with open(os.path.join(SOURCE, *path), encoding="utf-8", newline="") as f:
        return [line.split("\t") for line in f.read()[:-1].split("\n")]


def run(moxi, *args):
    done = subprocess.run([moxi, *args], capture_output=True)
    if done.returncode != 0:
        raise SystemExit("moxi %s: %s" % (" ".join(args),
                                          done.stderr.decode("utf-8")))
    return done.stdout


def known(name):
    name = PREFIX.sub("", name)
    return None if name.lower() in PLACEHOLDERS else name


def same_value(text, value):
    """Is this value the one that the dump has as text?"""
    if text == "\\N":
        return value is None
    if isinstance(value, bool):
        return text.lower() == str(value).lower()
    if isinstance(value, (int, float)):
        return float(text) == value
    return text == value


def expected(text):
    """What a file is to give once more: without the date, and without the
    one taxon that the rules for lineages take for a missing one."""
    text = re.sub(rb'"date": "[^"]*"', b"", text, count=1)
    return text.replace(b"k__NA", b"k__")


def check(moxi, study, table, tmp):
    path = os.path.join(ROOT, "testdata", "moxi", study + ".moxi")
    name = table["name"]
    first = run(moxi, "export", path, name, "--format", "biom", "json")
    biom = json.loads(first)
    bad = []

    # 1. against the dump of the published file
    with open(os.path.join(SOURCE, study, name, "samples.txt"),
              encoding="utf-8") as f:
        samples = f.read().splitlines()
    features = rows(study, name, "features.tsv")
    counts = {(int(r[0]), int(r[1])): int(r[2])
              for r in rows(study, name, "counts.tsv")[1:]}
    if [c["id"] for c in biom["columns"]] != samples:
        bad.append("the samples")
    if [r["id"] for r in biom["rows"]] != [r[0] for r in features[1:]]:
        bad.append("the features")
    if biom["shape"] != [len(features) - 1, len(samples)]:
        bad.append("the shape")
    if biom["matrix_element_type"] != "int":
        bad.append("the type of the counts")
    if biom["matrix_type"] == "sparse":
        cells = {(c, r): v for r, c, v in biom["data"]}
    else:
        cells = {(c, r): v for r, row in enumerate(biom["data"])
                 for c, v in enumerate(row) if v != 0}
    if cells != counts:
        bad.append("the counts")
    n_ranks = len(table["taxonomy_ranks"])
    for r, want in zip(biom["rows"], features[1:]):
        md = r["metadata"] or {}
        got = [known(x) for x in md.get("taxonomy", [])]
        got += [None] * (n_ranks - len(got))
        if got != [None if x == "\\N" else known(x)
                   for x in want[1:1 + n_ranks]]:
            bad.append("the taxonomy of " + r["id"])
            break
    header, *body = rows(study, "samples.tsv")
    want = {row[0]: row for row in body}
    for c in biom["columns"]:
        for k, col in enumerate(header[1:], 1):
            if not same_value(want[c["id"]][k], c["metadata"][col]):
                bad.append("%s of %s" % (col, c["id"]))
                break
        if len(bad) > 5:
            break

    # 2. there and back
    json_path = os.path.join(tmp, "t.biom")
    moxi_path = os.path.join(tmp, "t.moxi")
    with open(json_path, "wb") as f:
        f.write(first)
    run(moxi, "create", moxi_path, "--from", json_path, "--name", name,
        "--cols", "x")
    if expected(run(moxi, "export", moxi_path, "--format", "biom", "json")) != \
            expected(first):
        bad.append("the JSON of the second file")
    if run(moxi, "export", moxi_path, "--format", "biom") != \
            expected(run(moxi, "export", path, name, "--format", "biom")):
        bad.append("the table of the second file")
    print("%s %s/%s: %d x %d, %s, %d cells, %d columns of metadata" % (
        "FAIL" if bad else "ok  ", study, name, *biom["shape"],
        biom["matrix_type"], len(cells), len(header) - 1))
    for b in bad:
        print("     differs:", b)
    return not bad


def main():
    moxi = os.path.abspath(sys.argv[1])
    ok = True
    for study in sorted(os.listdir(SOURCE)):
        path = os.path.join(SOURCE, study, "study.json")
        if not os.path.exists(path):
            continue
        with open(path, encoding="utf-8") as f:
            tables = json.load(f)["tables"]
        for table in tables:
            with tempfile.TemporaryDirectory() as tmp:
                ok = check(moxi, study, table, tmp) and ok
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
