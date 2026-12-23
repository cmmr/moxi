"""Compare testdata/moxi/<study>.moxi with the text dump in testdata/source.

    python tools/pyref/check_fixtures.py [STUDY ...]

Shares no code with build_fixtures.py. The moxi files are read with
moxiref.read(); everything after that, including the expansion of matrices and
the comparison of trees, is done here from the dump. Exits with 1 when
anything differs.
"""

import csv
import hashlib
import json
import os
import re
import sys
import uuid
from collections import Counter
from datetime import datetime, timezone

import moxiref

DATA = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..",
                    "testdata")
WIDTHS = {"uint8": (0, 2**8), "uint16": (0, 2**16), "uint32": (0, 2**32),
          "uint64": (0, 2**64), "int8": (-2**7, 2**7),
          "int16": (-2**15, 2**15), "int32": (-2**31, 2**31),
          "int64": (-2**63, 2**63)}
FILE_KEY = {"id": "title", "comment": "comment", "generated-by": "generator"}


NAMESPACE = uuid.UUID("5b0f3c1e-6d0a-4c52-9a43-1f7f6b1d2e90")


def expected_uuid(top):
    """See "Fixtures" in README.md."""
    files = [os.path.relpath(os.path.join(d, x), top).replace("\\", "/")
             for d, _, names in os.walk(top) for x in names]
    listing = hashlib.sha256()
    for name in sorted(files):
        with open(os.path.join(top, name), "rb") as f:
            digest = hashlib.sha256(f.read()).hexdigest()
        listing.update((digest + "  " + name + "\n").encode("utf-8"))
    return str(uuid.uuid5(NAMESPACE, listing.hexdigest()))


class Checker:
    def __init__(self, study):
        self.study, self.checks, self.errors = study, 0, []

    def same(self, got, want, what):
        self.checks += 1
        if type(got) is not type(want) or got != want:
            self.errors.append("%s: got %.80r, expected %.80r"
                               % (what, got, want))

    def same_list(self, got, want, what):
        self.same(len(got), len(want), what + ": length")
        for i, (a, b) in enumerate(zip(got, want)):
            self.same(a, b, "%s[%d]" % (what, i))

    def path(self, *parts):
        return os.path.join(DATA, "source", self.study, *parts)

    def tsv(self, *parts):
        """Rows of a dump file as dicts; None is missing."""
        special = {r"\\": "\\", r"\t": "\t", r"\n": "\n", r"\r": "\r"}

        def value(s):
            return None if s == r"\N" else re.sub(
                r"\\.", lambda m: special[m.group()], s)
        with open(self.path(*parts), encoding="utf-8", newline="") as f:
            rows = csv.reader(f, delimiter="\t", quoting=csv.QUOTE_NONE)
            head = [value(x) for x in next(rows)]
            return head, [dict(zip(head, map(value, r), strict=True))
                          for r in rows]


def narrowest(kind, values):
    """Is this the narrowest integer type, unsigned where possible?"""
    present = [v for v in values if v is not None]
    if not present:
        return kind == "uint8"
    unsigned = min(present) >= 0
    fits = [t for t, (lo, hi) in WIDTHS.items()
            if t.startswith("uint") == unsigned and
            lo <= min(present) and max(present) < hi]
    return kind == min(fits, key=lambda t: WIDTHS[t][1])


def check_metadata(c, model, info):
    head, rows = c.tsv("samples.tsv")
    c.same_list(model["axes"][0]["ids"], [r[".sample"] for r in rows],
                "sample ids")
    c.same(model["axes"][0]["name"], "sample", "sample axis name")
    c.same(model["axes"][0]["role"], "sample", "sample axis role")
    fields = [f for f in model["fields"]
              if (f["owner_type"], f["owner"]) == ("axis", 0)]
    c.same_list([f["name"] for f in fields], head[1:], "metadata names")
    for f, column in zip(fields, info["metadata"], strict=True):
        what, v = "metadata %r" % f["name"], f["values"]
        got, want = v["data"], [r[column["name"]] for r in rows]
        c.same(want.count(None), column["n_missing"], what + ": n_missing")
        c.same(f["reason"], None, what + ": reasons")
        if column["type"] == "factor":
            c.same(v["logical"], "enum", what + ": logical type")
            c.same(v["ordered"], column["ordered"], what + ": ordered")
            c.same_list(v["levels"], column["levels"], what + ": levels")
            c.same(narrowest(v["type"], [0, len(v["levels"]) - 1]), True,
                   what + ": width")
            got = [None if x is None else v["levels"][x] for x in got]
        elif column["type"] == "integer":
            c.same(v["logical"], "none", what + ": logical type")
            want = [None if x is None else int(x) for x in want]
            c.same(narrowest(v["type"], want), True, what + ": width")
        elif column["type"] == "double":
            c.same((v["type"], v["logical"]), ("float64", "none"),
                   what + ": type")
            want = [None if x is None else float(x) for x in want]
        else:
            c.errors.append("%s: no check for type %s" % (what,
                                                          column["type"]))
            continue
        c.same_list(got, want, what)


def check_features(c, model, table, number):
    name = table["name"]
    head, rows = c.tsv(name, "features.tsv")
    ax = model["axes"][number]
    c.same((ax["name"], ax["role"]), (name, "feature"), name + ": axis")
    c.same_list(ax["ids"], [r[".feature"] for r in rows], name + ": ids")
    expected = [(r, r) for r in table["taxonomy_ranks"]]
    if table["has_sequences"]:
        expected.append(("sequence", ".sequence"))
    c.same([".feature"] + [x for _, x in expected], head, name + ": header")
    fields = [(i, f) for i, f in enumerate(model["fields"])
              if (f["owner_type"], f["owner"]) == ("axis", number)]
    c.same([f["name"] for _, f in fields], [x for x, _ in expected],
           name + ": field names")
    for (_, f), (_, column) in zip(fields, expected, strict=True):
        what = "%s: field %r" % (name, f["name"])
        c.same((f["values"]["type"], f["values"]["logical"]),
               ("string", "none"), what + ": type")
        # An empty rank means unassigned; the dump has none.
        c.same_list(f["values"]["data"], [r[column] or None for r in rows],
                    what)
    found = [h for h in model["hierarchies"] if h["axis"] == number]
    n = len(table["taxonomy_ranks"])
    c.same(found, [{"name": "taxonomy", "axis": number, "levels": [
        {"field": i, "confidence": None} for i, _ in fields[:n]]}]
        if n else [], name + ": hierarchy")


def check_matrix(c, model, info, table, number):
    name = table["name"]
    m = model["matrices"][number - 1]
    c.same((m["name"], m["row_axis"], m["col_axis"], m["symmetric"]),
           (name, 0, number, False), name + ": matrix")
    with open(c.path(name, "samples.txt"), encoding="utf-8") as f:
        ids = f.read().splitlines()
    c.same((m["n_rows"], m["n_cols"]), (len(ids), table["n_features"]),
           name + ": shape")
    c.same((len(ids), table["n_features"]),
           (table["n_samples"], len(model["axes"][number]["ids"])),
           name + ": shape in study.json")
    c.same(m["col_map"], None, name + ": col_map")
    everyone = model["axes"][0]["ids"]
    c.same(m["row_map"] is None, ids == info["samples"], name + ": row_map")
    rows = range(m["n_rows"]) if m["row_map"] is None else m["row_map"]["data"]
    c.same_list([everyone[r] for r in rows], ids, name + ": sample ids")

    got, r, zeros = {}, 0, 0
    for chunk in m["chunks"]:
        values, at = chunk["values"], 0
        for k in range(chunk["row_count"]):
            if m["layout"] == "sparse":
                span = range(chunk["offsets"][k], chunk["offsets"][k + 1])
                cells = [(chunk["indices"][e], values[e]) for e in span]
            else:
                cells = list(enumerate(values[at:at + m["n_cols"]]))
                at += m["n_cols"]
            for col, v in cells:
                if v == 0:
                    zeros += 1
                else:
                    got[r, col] = v
            r += 1
    c.same(r, len(ids), name + ": rows in chunks")
    want = {}
    with open(c.path(name, "counts.tsv"), encoding="ascii") as f:
        c.same(next(f), "sample_index\tfeature_index\tvalue\n",
               name + ": counts header")
        for line in f:
            a, b, v = map(int, line.split("\t"))
            want[a, b] = v
    c.same(len(want), table["nnz"], name + ": nnz")
    c.same(len(got), len(want), name + ": stored counts")
    if m["layout"] == "dense":
        c.same(zeros, len(ids) * m["n_cols"] - len(want), name + ": zeros")
    for key, v in want.items():
        c.same(got.get(key), v, "%s: count %s" % (name, key))
    c.same(narrowest(m["elem_type"], [0, *want.values()]), True,
           name + ": width")
    return m


def signature(edges, tips, extra):
    """Describe a tree without node numbers. `edges` are (parent, child,
    length), `tips` maps a tip's node to its label, `extra` a node to its
    label. A clade is the sum of the hashes of its tips and their number."""
    children, has_parent = {}, set()
    for p, child, _ in edges:
        children.setdefault(p, []).append(child)
        has_parent.add(child)
    roots = [p for p in children if p not in has_parent]
    clade = {k: (int.from_bytes(hashlib.sha256(v.encode()).digest(), "big"), 1)
             for k, v in tips.items()}
    stack = [(r, False) for r in roots]
    while stack:
        node, done = stack.pop()
        if node in clade:
            continue
        if done:
            parts = [clade[k] for k in children[node]]
            clade[node] = (sum(p[0] for p in parts), sum(p[1] for p in parts))
        else:
            stack.append((node, True))
            stack.extend((k, False) for k in children[node])
    splits = Counter((clade[p], clade[k], x) for p, k, x in edges)
    labels = Counter((clade[k], extra.get(k)) for k in children)
    return [clade[r] for r in roots], splits, labels


def check_tree(c, model, table, number):
    name = table["name"]
    found = [t for t in model["trees"] if t["axis"] == number]
    c.same(len(found), int(table["has_tree"]), name + ": number of trees")
    if not found or not table["has_tree"]:
        return
    t, ids = found[0], model["axes"][number]["ids"]
    with open(c.path(name, "tree.json"), encoding="utf-8") as f:
        ape = json.load(f)
    c.same((t["name"], t["rooted"]), ("phylogeny", ape["rooted"]),
           name + ": tree")
    c.same(t["support"], None, name + ": support")
    n, up = len(ids), t["parent"]["data"]
    c.same(len(up), n + ape["n_nodes"], name + ": nodes")
    blank = [None] * len(up)
    length = t["length"]["data"] if t["length"] else blank
    c.same(length[-1], None if ape["root_edge"] is None
           else float(ape["root_edge"]), name + ": root edge")
    label = t["label"]["data"] if t["label"] else blank
    got = signature([(p, i, length[i]) for i, p in enumerate(up)
                     if p != len(up)],
                    dict(enumerate(ids)),
                    {n + j: x for j, x in enumerate(label)})

    _, rows = c.tsv(name, "tree.tsv")
    c.same(len(rows), ape["n_edges"], name + ": edges")
    edges = [(int(r["parent"]), int(r["child"]),
              None if r["length"] is None else float(r["length"]))
             for r in rows]
    names = ape["node_labels"] or [""] * ape["n_nodes"]
    want = signature(edges, dict(enumerate(ape["tip_labels"], 1)),
                     {ape["n_tips"] + 1 + j: x or None
                      for j, x in enumerate(names)})
    c.same(len(got[0]), 1, name + ": number of roots")
    c.same(got[0], want[0], name + ": root clade")
    for k, what in ((1, "edges"), (2, "node labels")):
        c.checks += sum(want[k].values())
        wrong = (got[k] - want[k]) + (want[k] - got[k])
        if wrong:
            c.errors.append("%s: %d differing %s" % (name, sum(wrong.values()),
                                                     what))


def check_attributes(c, model, info):
    found = {(a["owner_type"], a["owner"], a["key"]): a
             for a in model["attributes"]}
    c.same(len(found), len(model["attributes"]), "attributes: distinct")

    def take(owner_type, owner, key):
        a = found.pop((owner_type, owner, key), None)
        if a is None:
            return None
        v = a["value"]
        data = v["data"]
        if v["logical"] == "datetime":
            data = [datetime.fromtimestamp(x // 10**6, timezone.utc).strftime(
                "%Y-%m-%dT%H:%M:%SZ") if x % 10**6 == 0 else x for x in data]
        return data[0] if a["scalar"] else data

    tables = info["tables"]
    for i in range(len(tables)):
        c.same(take("matrix", i, "value_type"), "count", "value_type")
    c.same(take("file", 0, "default"),
           tables[0]["name"] if len(tables) > 1 else None, "default")
    c.same(moxiref.default_matrix(model)["name"], tables[0]["name"],
           "default matrix")
    for name in {k for t in tables for k in t["attributes"]}:
        if name == "creation-date":
            continue
        values = [t["attributes"].get(name) for t in tables]
        other = "biom:" + name.replace("-", "_")
        if len({json.dumps(v) for v in values}) == 1:
            c.same(take("file", 0, FILE_KEY.get(name, other)), values[0],
                   "attribute %r" % name)
        else:
            for i, v in enumerate(values):
                key = "description" if name == "id" else other
                c.same(take("matrix", i, key), v,
                       "attribute %r of table %d" % (name, i))
    dates = [t["attributes"]["creation-date"] for t in tables]
    for i, v in enumerate(dates):
        c.same(take("matrix", i, "generated"), v, "generated of table %d" % i)
    # All have the form 2026-12-18T19:13:21Z: text order is time order.
    c.same(take("file", 0, "created"), min(dates), "created")
    c.same(take("file", 0, "modified"), max(dates), "modified")
    c.same(take("file", 0, "uuid"), expected_uuid(c.path()), "uuid")
    c.same(sorted(found), [], "unexpected attributes")


def check_study(study):
    c = Checker(study)
    path = os.path.join(DATA, "moxi", study + ".moxi")
    warnings = []
    model = moxiref.read(path, canonical=True, warnings=warnings)
    with open(c.path("study.json"), encoding="utf-8") as f:
        info = json.load(f)
    tables = info["tables"]
    c.same(len(model["axes"]), 1 + len(tables), "number of axes")
    c.same(len(model["matrices"]), len(tables), "number of matrices")
    c.same({f["owner_type"] for f in model["fields"]}, {"axis"},
           "field owners")
    check_metadata(c, model, info)
    layouts = []
    for number, table in enumerate(tables, 1):
        check_features(c, model, table, number)
        m = check_matrix(c, model, info, table, number)
        check_tree(c, model, table, number)
        layouts.append("%s %s %s" % (m["name"], m["layout"], m["elem_type"]))
    check_attributes(c, model, info)
    biom = sum(os.path.getsize(os.path.join(DATA, "biom", study,
                                            t["source_file"]))
               for t in tables)
    size = os.path.getsize(path)
    print("%-18s %8d values compared, %d differ; %8d bytes, BIOM %8d (%.0f%%)"
          % (study, c.checks, len(c.errors), size, biom, 100 * size / biom))
    print("    matrices: " + ", ".join(layouts))
    for text in warnings:
        print("    warning: " + text)
    for text in c.errors[:20]:
        print("    DIFFERS: " + text)
    return not c.errors


def main():
    studies = sys.argv[1:] or sorted(
        d for d in os.listdir(os.path.join(DATA, "source"))
        if os.path.isdir(os.path.join(DATA, "source", d)))
    return 0 if all([check_study(s) for s in studies]) else 1


if __name__ == "__main__":
    sys.exit(main())
