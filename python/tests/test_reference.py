"""Compares the package with the independent implementation in tools/pyref,
which is run as a program. Needs the repository, Python 3.10, and zstd: the
package zstandard or Python 3.14."""

import importlib.util
import json
import math
import subprocess
import sys

import numpy as np
import pytest

import moxi
from helper import FIXED, HAS_PANDAS, ROOT, STUDIES, full_dataset, plain

REFERENCE = ROOT / "tools" / "pyref" / "moxiref.py"
EXAMPLES = sorted((ROOT / "build" / "crosscheck").glob("*.moxi"))  # left there by tools/crosscheck.sh

pytestmark = pytest.mark.skipif(
    not REFERENCE.exists() or sys.version_info < (3, 10)
    or not (sys.version_info >= (3, 14) or importlib.util.find_spec("zstandard")),
    reason="the reference implementation cannot run here")


def reference(command, path, *options):
    done = subprocess.run([sys.executable, "-I", str(REFERENCE), command, *options, str(path)], stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE)
    assert done.returncode == 0, done.stderr.decode("utf-8", "replace")
    return done.stdout


def expand(a):
    """An array of the dump as a list of Python values."""
    if a["logical"] == "enum":
        return [None if v is None else a["levels"][v] for v in a["data"]]
    if a["type"] != "list":
        return a["data"]
    child, out, at = expand(a["child"]), [], 0
    for n in a["data"]:
        out.append(None if n is None else child[at:at + n])
        at += n or 0
    return out


def values(v):
    """A vector of the package as the same."""
    if isinstance(v, moxi.Enum):
        return list(v)
    if isinstance(v, moxi.Ref):
        return list(v)
    if v.dtype.kind == "M":
        return [None if np.isnat(x) else int(x.astype(np.int64)) for x in v]
    if v.dtype == object:
        return [x if x is None or isinstance(x, str) else values(x) for x in v]
    return [number(x) for x in v.tolist()]


def number(x):
    if isinstance(x, float) and not math.isfinite(x):
        return "NaN" if x != x else "Infinity" if x > 0 else "-Infinity"
    return x


def scalar_or_vector(v, scalar):
    if not scalar:
        return values(v)
    if v is None or isinstance(v, str):
        return [v]
    if isinstance(v, (moxi.Enum, moxi.Ref)):
        return values(type(v)(v.codes.reshape(1), v.levels) if isinstance(v, moxi.Enum) else moxi.Ref(v.index.reshape(1), v.axis))
    return values(np.ma.asanyarray(v).reshape(1) if isinstance(v, np.ma.MaskedArray) else np.asarray(v).reshape(1))


def dense(m):
    """The cells of a matrix of the dump, row by row."""
    cells = [[0] * m["n_cols"] for _ in range(m["n_rows"])]
    if m["elem_type"] == "bool":
        cells = [[False] * m["n_cols"] for _ in range(m["n_rows"])]
    r = 0
    for chunk in m["chunks"]:
        at = 0
        for i in range(chunk["row_count"]):
            if chunk["offsets"] is None:
                columns = range(r + 1 if m["symmetric"] else m["n_cols"])
            else:
                columns = chunk["indices"][chunk["offsets"][i]:chunk["offsets"][i + 1]]
            for c in columns:
                v = True if chunk["values"] is None else chunk["values"][at]
                at += 1
                cells[r][c] = v
                if m["symmetric"]:
                    cells[c][r] = v
            r += 1
    return cells


def compare(path):
    """Reads a file with both and compares everything."""
    d = json.loads(reference("dump", path))
    x = moxi.read(path, pandas=False)
    assert x.sha256 == d["sha256"]
    names = [a["name"] for a in d["axes"]]
    assert list(x.axes) == names
    for a, b in zip(x.axes.values(), d["axes"]):
        assert (a.ids.tolist(), a.role) == (b["ids"], b["role"])

    owned = {"axis": [(a.fields, a.field_info) for a in x.axes.values()],
             "matrix_rows": [(m.row_fields, m.row_field_info) for m in x.matrices.values()],
             "matrix_cols": [(m.col_fields, m.col_field_info) for m in x.matrices.values()],
             "history": [(x.history, x.history_info)]}
    owners = {"file": [x.attributes], "field": [], "axis": [a.attributes for a in x.axes.values()],
              "matrix": [m.attributes for m in x.matrices.values()], "tree": [t.attributes for t in x.trees],
              "hierarchy": [h.attributes for h in x.hierarchies]}
    for f in d["fields"]:
        fields, infos = owned[f["owner_type"]][f["owner"]]
        v, info = fields[f["name"]], infos.get(f["name"], moxi.FieldInfo())
        assert values(v) == expand(f["values"]), f["name"]
        assert (info.reason is not None) == (f["reason"] is not None)
        if f["reason"]:
            assert values(info.reason) == expand(f["reason"])
        owners["field"].append(info.attributes)
        if f["values"]["logical"] == "none" and f["values"]["type"] not in ("string", "list"):
            assert v.dtype == f["values"]["type"]
        if f["values"]["logical"] == "enum":
            assert (v.ordered, v.codes.dtype.name) == (f["values"]["ordered"], f["values"]["type"])
        if f["values"]["logical"] == "ref":
            assert (v.axis, v.index.dtype.name) == (names[f["values"]["axis"]], f["values"]["type"])

    keys = 0
    for a in d["attributes"]:
        assert scalar_or_vector(owners[a["owner_type"]][a["owner"]][a["key"]], a["scalar"]) == expand(a["value"]), a["key"]
        keys += 1
    assert keys == sum(len(v) for vs in owners.values() for v in vs)

    assert list(x.matrices) == [m["name"] for m in d["matrices"]]
    for m, b in zip(x.matrices.values(), d["matrices"]):
        assert (m.row_axis, m.col_axis) == (names[b["row_axis"]], names[b["col_axis"]])
        for ids, entries, axis in ((m.row_ids, b["row_map"], b["row_axis"]), (m.col_ids, b["col_map"], b["col_axis"])):
            all_ids = d["axes"][axis]["ids"]
            assert ids.tolist() == (all_ids if entries is None else [all_ids[i] for i in entries["data"]])
        assert (m.type, m.symmetric, m.values.dtype.name) == (b["elem_type"], b["symmetric"], b["elem_type"])
        assert [[number(v) for v in row] for row in m.values.tolist()] == dense(b)
        s = moxi.read_matrix(path, m_name(x, m), sparse=True, pandas=False)
        s = s.values if isinstance(s.values, np.ndarray) else s.values.toarray()
        assert plain(np.ma.asarray(s)) == plain(np.ma.asarray(m.values))

    for t, b in zip(x.trees, d["trees"]):
        assert (t.name, t.axis, t.rooted) == (b["name"], names[b["axis"]], b["rooted"])
        for part in ("parent", "length", "label", "support"):
            v = getattr(t, part)
            assert (None if v is None else values(v)) == (None if b[part] is None else expand(b[part]))
    assert len(x.trees) == len(d["trees"])
    field_names = [f["name"] for f in d["fields"]]
    assert [(h.name, h.axis, h.levels, h.confidence or [None] * len(h.levels)) for h in x.hierarchies] == [
        (h["name"], names[h["axis"]], [field_names[v["field"]] for v in h["levels"]],
         [None if v["confidence"] is None else field_names[v["confidence"]] for v in h["levels"]]) for h in d["hierarchies"]]
    return d


def m_name(x, m):
    return next(k for k, v in x.matrices.items() if v is m)


def without_storage(d):
    """The dump without the hash and what the writer chooses."""
    d = json.loads(json.dumps(d))
    d.pop("sha256")
    for m in d["matrices"]:
        m["cells"] = dense(m)
        del m["chunks"], m["layout"]
    return d


@pytest.mark.parametrize("options", [{}, {"level": None}, {"chunk_entries": 7}], ids=str)
def test_full_dataset(tmp_path, options):
    path = tmp_path / "full.moxi"
    moxi.write(full_dataset(), path, file_written=FIXED, **options)
    reference("check", path, "--canonical")
    compare(path)


@pytest.mark.parametrize("path", STUDIES + EXAMPLES, ids=lambda p: p.stem)
@pytest.mark.parametrize("pandas", [False, pytest.param(True, marks=pytest.mark.skipif(not HAS_PANDAS, reason="no pandas"))])
def test_files(path, tmp_path, pandas):
    before = json.loads(reference("dump", path)) if pandas else compare(path)
    x = moxi.read(path, pandas=pandas)
    new = tmp_path / "new.moxi"
    moxi.write(x, new, file_written=x.attributes["file_written"], file_writer=x.attributes["file_writer"],
               allow_unregistered=True)
    reference("check", new, "--canonical")
    after = json.loads(reference("dump", new))
    assert without_storage(after) == without_storage(before)
