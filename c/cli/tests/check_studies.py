"""Tests `moxi create` and `moxi export` on the five studies in testdata.

    python c/cli/tests/check_studies.py MOXI [STUDY ...]

For every study, a file is built in two ways and compared with
testdata/moxi/<study>.moxi, which tools/pyref made from the same data:

  source   from tables written out of the text dump in testdata/source
  export   from what `moxi export` writes for testdata/moxi/<study>.moxi

Files are read with the independent implementation in tools/pyref, which
also validates them. Everything is compared by identifier. Differences that
the rules of `create` call for are counted and printed, and all others are
failures. The expected ones:

  - factors come back as strings, or as numbers or bools when all their
    levels look like that;
  - placeholder names in a taxonomy, such as `NA`, become missing values;
  - node labels that are numbers become support values (source only).
"""

import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__)))))
sys.path.insert(0, os.path.join(ROOT, "tools", "pyref"))
import moxiref as mx  # noqa: E402

SOURCE = os.path.join(ROOT, "testdata", "source")
PREFIX = re.compile(r"^(?:(?:sh|[dkpcofgst])__|D_[0-9]+__)")
PLACEHOLDERS = {"", "na", "unclassified", "unassigned", "unidentified",
                "unknown", "ambiguous_taxa"}
WRITTEN = "2026-01-02T03:04:05Z"


def clean(name):
    if name is None:
        return None
    name = PREFIX.sub("", name.strip()).strip()
    return None if name.lower() in PLACEHOLDERS else name


def rows(*path):
    with open(os.path.join(SOURCE, *path), encoding="utf-8", newline="") as f:
        return [line.split("\t") for line in f.read()[:-1].split("\n")]


def write_rows(path, table):
    with open(path, "w", encoding="utf-8", newline="") as f:
        for row in table:
            f.write("\t".join("" if x == "\\N" else x for x in row) + "\n")


def run(moxi, *args):
    done = subprocess.run([moxi, *args], capture_output=True, text=True,
                          encoding="utf-8")
    # `create` also says what it found in each file
    if done.returncode or "moxi: " in done.stderr:
        sys.exit("moxi %s: %s" % (" ".join(args), done.stderr))


def from_source(moxi, study, model, tmp):
    """The arguments of `create` for tables made from the text dump."""
    args = ["--metadata", os.path.join(tmp, "samples.tsv")]
    write_rows(args[1], rows(study, "samples.tsv"))
    for m in model["matrices"]:
        name = m["name"]
        path = os.path.join(tmp, name)
        samples = [r[0] for r in rows(study, name, "samples.txt")]
        features = rows(study, name, "features.tsv")
        table = [["0"] * len(samples) for _ in features[1:]]
        for s, f, v in rows(study, name, "counts.tsv")[1:]:
            table[int(f)][int(s)] = v
        write_rows(path + ".tsv", [["#OTU ID"] + samples] + [
            [f[0]] + r for f, r in zip(features[1:], table)])
        write_rows(path + "-features.tsv", features)
        axis = model["axes"][m["col_axis"]]["name"]
        args += ["--from", path + ".tsv", "--name", name, "--cols", axis]
        args += ["--metadata", path + "-features.tsv", "--on", axis]
        ranks = [x for x in features[0][1:] if not x.startswith(".")]
        if ranks:
            args += ["--hierarchy", *ranks, "--on", axis, "--name",
                     name + "_taxonomy", "--clean-names"]
        tree = os.path.join(SOURCE, study, name, "tree.nwk")
        if os.path.exists(tree):
            args += ["--tree", tree, "--on", axis, "--name",
                     name + "_phylogeny"]
    return args


def from_export(moxi, study, model, tmp):
    """The arguments of `create` for what `export` writes. The taxonomy goes
    through the lineage column of a BIOM table."""
    old = os.path.join(ROOT, "testdata", "moxi", study + ".moxi")
    args = ["--metadata", os.path.join(tmp, "samples.tsv")]
    run(moxi, "export", old, "--fields", "--types", "--output", args[1])
    for m in model["matrices"]:
        name = m["name"]
        path = os.path.join(tmp, name)
        run(moxi, "export", old, "--matrix", name, "--biom", "--output",
            path + ".tsv")
        axis = model["axes"][m["col_axis"]]["name"]
        args += ["--from", path + ".tsv", "--name", name, "--cols", axis]
        if any(t["axis"] == m["col_axis"] for t in model["trees"]):
            run(moxi, "export", old, "--tree", "--on", axis, "--output",
                path + ".nwk")
            args += ["--tree", path + ".nwk", "--on", axis, "--name",
                     name + "_phylogeny"]
    return args


def cells(model, m):
    """{(sample, feature): value} for the cells that are not zero."""
    def ids(axis, mapping):
        names = model["axes"][axis]["ids"]
        return names if mapping is None else [names[i] for i in
                                              mapping["data"]]
    r_ids = ids(m["row_axis"], m["row_map"])
    c_ids = ids(m["col_axis"], m["col_map"])
    out, r = {}, 0
    for c in m["chunks"]:
        for i in range(c["row_count"]):
            if m["layout"] == "sparse":
                span = range(c["offsets"][i], c["offsets"][i + 1])
                pairs = [(c["indices"][e], c["values"][e]) for e in span]
            else:
                at = i * m["n_cols"]
                pairs = enumerate(c["values"][at:at + m["n_cols"]])
            for col, v in pairs:
                if v != 0:
                    out[r_ids[r], c_ids[col]] = v
            r += 1
    return out, set(r_ids), set(c_ids)


def fields(model, axis):
    out = {}
    for f in model["fields"]:
        if f["owner_type"] == "axis" and f["owner"] == axis:
            a = f["values"]
            data = a["data"]
            if a["logical"] == "enum":
                data = [None if v is None else a["levels"][v] for v in data]
            out[f["name"].lstrip(".")] = data
    return out


def levels(model, axis):
    names = [f["name"] for f in model["fields"]]
    return [[names[x["field"]] for x in h["levels"]]
            for h in model["hierarchies"] if h["axis"] == axis]


def number(v):
    if v is None or isinstance(v, bool):
        return v
    try:
        return float(v)
    except ValueError:
        return v


def tree_shape(model, t):
    """The branches as {tips below: length}, and the numbers and names of the
    internal nodes in the same form."""
    ids = model["axes"][t["axis"]]["ids"]
    parent, n = t["parent"]["data"], len(ids)
    below = [{x} for x in ids] + [set() for _ in parent[n:]]
    lengths, labels = {}, {}
    for i, p in enumerate(parent):
        # hashes keep this small: a clade is the sum of those of its tips
        key = sum(hash(x) for x in below[i]) if i < n else below[i]
        below[i] = key
        if p == len(parent) and i < n:
            continue
        v = t["length"]["data"][i] if t["length"] else None
        lengths.setdefault(key, []).append(v)
        if p < len(parent):
            below[p] = (below[p] if isinstance(below[p], int) else 0) + key
        if i >= n:
            for part in ("label", "support"):
                x = t[part]["data"][i - n] if t[part] else None
                if x is not None:
                    labels.setdefault(key, []).append(number(x))
    return lengths, labels


def check(study, old, new, how):
    bad, notes = [], {}

    def same(a, b, what):
        if a != b:
            bad.append(what)

    def note(what):
        notes[what] = notes.get(what, 0) + 1

    same([(a["name"], a["feature"], a["ids"]) for a in old["axes"]],
         [(a["name"], a["feature"], a["ids"]) for a in new["axes"]], "axes")
    for i, axis in enumerate(old["axes"]):
        a, b = fields(old, i), fields(new, i)
        ranks = [x for h in levels(old, i) for x in h]
        if how == "export":
            a = {k: v for k, v in a.items() if i == 0 or k in ranks}
        same(levels(old, i), levels(new, i), "hierarchy of " + axis["name"])
        same(list(a), list(b), "field names of " + axis["name"])
        for name in a:
            want = a[name]
            if name in ranks:
                want = [clean(x) for x in want]
                for x, y in zip(a[name], want):
                    if x != y:
                        note("taxon %r is now %r" % (x, y))
            if want != b[name]:
                same([number(x) for x in want], [number(x) for x in b[name]],
                     "field %s of %s" % (name, axis["name"]))
                note("text that is now numbers")
    same([m["name"] for m in old["matrices"]],
         [m["name"] for m in new["matrices"]], "matrix names")
    n_cells = 0
    for m, k in zip(old["matrices"], new["matrices"]):
        a, b = cells(old, m), cells(new, k)
        same(a, b, "matrix " + m["name"])
        same((m["elem_type"], m["layout"]), (k["elem_type"], k["layout"]),
             "type or layout of " + m["name"])
        n_cells += len(a[0])
    same([(t["name"], t["axis"], t["rooted"]) for t in old["trees"]],
         [(t["name"], t["axis"], t["rooted"]) for t in new["trees"]], "trees")
    for t, k in zip(old["trees"], new["trees"]):
        a, b = tree_shape(old, t), tree_shape(new, k)
        same(a[0], b[0], "branches of the tree")
        same(a[1], b[1], "labels of the tree")
        if k["support"]:
            note("tree with support values")
    print("%s %-18s %-7s %6d cells, %3d fields%s" % (
        "FAIL" if bad else "ok  ", study, how, n_cells, len(new["fields"]),
        "".join("; %s (%d)" % x for x in notes.items())))
    for what in bad:
        print("     differs: " + what)
    return not bad


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    moxi = os.path.abspath(sys.argv[1])
    studies = sys.argv[2:] or sorted(
        x for x in os.listdir(SOURCE)
        if os.path.isdir(os.path.join(SOURCE, x)))
    good = True
    for study in studies:
        old = mx.read(os.path.join(ROOT, "testdata", "moxi", study + ".moxi"))
        for how, inputs in ("source", from_source), ("export", from_export):
            with tempfile.TemporaryDirectory() as tmp:
                out = os.path.join(tmp, "new.moxi")
                run(moxi, "create", out, "--file-written", WRITTEN,
                    *inputs(moxi, study, old, tmp))
                run(moxi, "validate", out)
                good &= check(study, old, mx.read(out), how)
    sys.exit(0 if good else 1)


if __name__ == "__main__":
    main()
