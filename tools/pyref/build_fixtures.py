"""Build testdata/moxi/<study>.moxi from the text dump in testdata/source.

    python tools/pyref/build_fixtures.py [STUDY ...]

The mapping is described in README.md. The output depends only on the dump,
on this code and on the version of zstd: running it again gives the same bytes.
For this, `uuid`, `created` and `modified` are derived from the dump.
"""

import hashlib
import json
import os
import sys
import uuid
from datetime import date, datetime, timedelta, timezone

import moxiref as mx
from moxiref import array

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__))))
SOURCE = os.path.join(ROOT, "testdata", "source")
TARGET = os.path.join(ROOT, "testdata", "moxi")
LEVEL = 19
NAMESPACE = uuid.UUID("5b0f3c1e-6d0a-4c52-9a43-1f7f6b1d2e90")   # arbitrary
EPOCH = datetime(1970, 1, 1, tzinfo=timezone.utc)

# BIOM root attribute: registered file key. An `id` is a short name and not a
# persistent identifier, so it becomes `title` and not `identifier`.
# The creation date is treated apart from the others, in build_study().
FILE_KEYS = {"id": "title", "comment": "comment",
             "generated-by": "generator"}
# The same for a matrix, when the tables of a study differ.
MATRIX_KEYS = {"id": "description"}


def unescape(s):
    """Undo the escapes of the dump. None is a missing value."""
    if s == "\\N":
        return None
    if "\\" not in s:
        return s
    out, i = [], 0
    while i < len(s):
        if s[i] == "\\":
            out.append({"\\": "\\", "t": "\t", "n": "\n", "r": "\r"}[s[i + 1]])
            i += 2
        else:
            out.append(s[i])
            i += 1
    return "".join(out)


def read_lines(*path):
    with open(os.path.join(SOURCE, *path), encoding="utf-8", newline="") as f:
        text = f.read()
    assert text.endswith("\n") and "\r" not in text
    return text[:-1].split("\n")


def read_tsv(*path):
    """The header and the columns, unescaped."""
    rows = [line.split("\t") for line in read_lines(*path)]
    head = [unescape(x) for x in rows[0]]
    columns = [[unescape(x) for x in col] for col in zip(*rows[1:])]
    return head, columns or [[] for _ in head]


def read_json(*path):
    with open(os.path.join(SOURCE, *path), encoding="utf-8") as f:
        return json.load(f)


def integer_type(values):
    """The narrowest integer type, unsigned when nothing is negative."""
    present = [v for v in values if v is not None] or [0]
    lo, hi = min(present), max(present)
    for bits in (8, 16, 32, 64):
        if lo >= 0 and hi < 1 << bits:
            return "uint%d" % bits
        if lo < 0 and -(1 << (bits - 1)) <= lo and hi < 1 << (bits - 1):
            return "int%d" % bits
    raise ValueError("an integer does not fit in 64 bits")


def microseconds(text):
    """An ISO 8601 time as a moxi datetime, or None if it is not one."""
    try:
        t = datetime.fromisoformat(text.replace("Z", "+00:00"))
    except ValueError:
        return None
    if t.tzinfo is None:
        return None
    return (t - EPOCH) // timedelta(microseconds=1)


def convert(values, f):
    return [None if v is None else f(v) for v in values]


def metadata_array(column, values):
    kind = column["type"]
    if kind == "integer":
        values = convert(values, int)
        return array(integer_type(values), values)
    if kind == "double":
        return array("float64", convert(values, float))
    if kind == "logical":
        return array("bool", convert(values, {"true": True,
                                              "false": False}.get))
    if kind == "string":
        return array("string", values)
    if kind == "factor":
        levels = column["levels"]
        code = {v: i for i, v in enumerate(levels)}
        return array(integer_type([len(levels) - 1] if levels else []),
                     convert(values, code.__getitem__), "enum",
                     levels=levels, ordered=bool(column["ordered"]))
    if kind == "date":
        return array("int32", convert(values, lambda v: (
            date.fromisoformat(v) - date(1970, 1, 1)).days), "date")
    if kind == "datetime":
        return array("int64", convert(values, microseconds), "datetime")
    raise ValueError("unknown column type %r" % kind)


def field(name, owner, values):
    return {"name": name, "owner_type": "axis", "owner": owner,
            "values": values, "reason": None}


def attribute(owner_type, owner, key, value):
    """A scalar attribute, or a sequence when `value` is a list."""
    scalar = not isinstance(value, list)
    data = [value] if scalar else value
    if not isinstance(data[0], str):
        value = array(integer_type(data), data)
    elif key in ("created", "modified", "generated"):
        value = array("int64", [microseconds(v) for v in data], "datetime")
        assert None not in value["data"], "a creation date is not a time"
    else:
        value = array("string", data)
    return {"key": key, "owner_type": owner_type, "owner": owner,
            "scalar": scalar, "value": value}


def study_uuid(study):
    """A version 5 UUID of the SHA-256 of what `sha256sum` would print for
    the study's dump files, sorted by path."""
    top, listing = os.path.join(SOURCE, study), []
    for folder, _, names in os.walk(top):
        for name in names:
            path = os.path.join(folder, name)
            with open(path, "rb") as f:
                digest = hashlib.sha256(f.read()).hexdigest()
            relative = os.path.relpath(path, top).replace(os.sep, "/")
            listing.append((relative, digest))
    text = "".join("%s  %s\n" % (d, r) for r, d in sorted(listing))
    return str(uuid.uuid5(NAMESPACE,
                          hashlib.sha256(text.encode()).hexdigest()))


def biom_key(name):
    return "biom:" + name.lower().replace("-", "_")


def build_matrix(study, table, number, samples):
    name = table["name"]
    ids = [unescape(x) for x in read_lines(study, name, "samples.txt")]
    cells = [[0] * table["n_features"] for _ in ids]
    top = 0
    for line in read_lines(study, name, "counts.tsv")[1:]:
        r, c, v = line.split("\t")
        v = int(v)
        cells[int(r)][int(c)] = v
        top = max(top, v)
    row_map = None
    if ids != samples:
        entry = {v: i for i, v in enumerate(samples)}
        row_map = array("uint32", [entry[x] for x in ids])
    return mx.make_matrix(name, 0, number, cells, integer_type([top]),
                          n_cols=table["n_features"], row_map=row_map)


def build_tree(study, table, number, features):
    """From ape's edge table to parent pointers."""
    info = read_json(study, table["name"], "tree.json")
    _, (parents, children, lengths) = read_tsv(study, table["name"],
                                               "tree.tsv")
    n_tips, n_axis = info["n_tips"], len(features)
    entry = {v: i for i, v in enumerate(features)}
    node = {i + 1: entry[v] for i, v in enumerate(info["tip_labels"])}
    # A parent's own edge comes before the edges to its children, so the
    # reverse order visits children first.
    number_next = n_axis
    for child in map(int, reversed(children)):
        if child > n_tips:
            node[child] = number_next
            number_next += 1
    node[info["root"]] = number_next
    n_nodes = number_next + 1
    assert n_nodes == n_axis + info["n_nodes"]
    parent, length = [n_nodes] * n_nodes, [None] * n_nodes
    for p, c, x in zip(parents, children, lengths):
        parent[node[int(c)]] = node[int(p)]
        length[node[int(c)]] = None if x is None else float(x)
    if info["root_edge"] is not None:
        length[-1] = float(info["root_edge"])
    label = None
    if info["node_labels"] is not None:
        label = [None] * info["n_nodes"]
        for i, text in enumerate(info["node_labels"]):
            label[node[n_tips + 1 + i] - n_axis] = text or None
        label = array("string", label)
    return {"name": "phylogeny", "axis": number, "rooted": info["rooted"],
            "parent": array("uint32", parent),
            "length": array("float64", length)
            if info["has_edge_lengths"] else None,
            "label": label, "support": None}


def build_study(study):
    info = read_json(study, "study.json")
    tables = info["tables"]
    head, columns = read_tsv(study, "samples.tsv")
    samples = info["samples"]
    assert head == [".sample"] + [c["name"] for c in info["metadata"]]
    assert columns[0] == samples
    axes = [{"name": "sample", "role": "sample", "ids": samples}]
    fields = [field(c["name"], 0, metadata_array(c, v))
              for c, v in zip(info["metadata"], columns[1:])]
    matrices, trees, hierarchies, attributes = [], [], [], []

    for number, table in enumerate(tables, 1):
        head, columns = read_tsv(study, table["name"], "features.tsv")
        ranks = table["taxonomy_ranks"]
        assert head == [".feature"] + ranks + \
            [".sequence"] * table["has_sequences"]
        axes.append({"name": table["name"], "role": "feature",
                     "ids": columns[0]})
        if ranks:
            hierarchies.append({"name": "taxonomy", "axis": number, "levels": [
                {"field": len(fields) + i, "confidence": None}
                for i in range(len(ranks))]})
        for name, values in zip(ranks, columns[1:]):
            fields.append(field(name, number, array(
                "string", [v or None for v in values])))
        if table["has_sequences"]:
            fields.append(field("sequence", number, array("string",
                                                          columns[-1])))
        matrices.append(build_matrix(study, table, number, samples))
        if table["has_tree"]:
            trees.append(build_tree(study, table, number, columns[0]))
        attributes.append(attribute("matrix", number - 1, "value_type",
                                    "count"))
        attributes.append(attribute("matrix", number - 1, "generated",
                                    table["attributes"]["creation-date"]))

    # An annotation on which all tables agree belongs to the file. Otherwise
    # each matrix gets its own.
    for name in sorted({k for t in tables for k in t["attributes"]}
                       - {"creation-date"}):
        values = [t["attributes"].get(name) for t in tables]
        if all(v == values[0] for v in values):
            attributes.append(attribute("file", 0, FILE_KEYS.get(
                name, biom_key(name)), values[0]))
        else:
            for i, v in enumerate(values):
                if v is not None:
                    attributes.append(attribute("matrix", i, MATRIX_KEYS.get(
                        name, biom_key(name)), v))
    dates = sorted((t["attributes"]["creation-date"] for t in tables),
                   key=microseconds)
    attributes.append(attribute("file", 0, "created", dates[0]))
    attributes.append(attribute("file", 0, "modified", dates[-1]))
    attributes.append(attribute("file", 0, "uuid", study_uuid(study)))
    if len(tables) > 1:
        attributes.append(attribute("file", 0, "default", tables[0]["name"]))
    attributes.sort(key=lambda a: (mx.OWNER_CODES[a["owner_type"]],
                                   a["owner"], a["key"]))
    return {"version": list(mx.VERSION), "axes": axes, "fields": fields,
            "matrices": matrices, "trees": trees,
            "hierarchies": hierarchies, "attributes": attributes}


def main():
    studies = sys.argv[1:] or sorted(
        d for d in os.listdir(SOURCE)
        if os.path.isfile(os.path.join(SOURCE, d, "study.json")))
    os.makedirs(TARGET, exist_ok=True)
    for study in studies:
        path = os.path.join(TARGET, study + ".moxi")
        model = build_study(study)
        written = mx.write(model, path, level=LEVEL)
        assert written == model         # nothing was generated
        print("%s.moxi: %d bytes" % (study, os.path.getsize(path)))


if __name__ == "__main__":
    main()
