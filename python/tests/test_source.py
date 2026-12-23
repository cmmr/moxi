"""Compares the files of testdata/moxi with the plain text in testdata/source."""

import json
import re

import numpy as np
import pytest

import moxi
from helper import HAS_PANDAS, STUDIES, TESTDATA

SOURCE = TESTDATA / "source"
pytestmark = pytest.mark.skipif(not STUDIES or not SOURCE.exists(), reason="the test data are not here")


def text(v):
    if v == "\\N":
        return None
    return re.sub(r"\\(.)", lambda m: {"t": "\t", "n": "\n", "r": "\r"}.get(m[1], m[1]), v)


def table(path):
    """Columns of a tab-separated file by name."""
    lines = path.read_bytes().decode("utf-8").split("\n")
    assert lines.pop() == ""
    rows = [line.split("\t") for line in lines]
    return {text(name): [text(r[i]) for r in rows[1:]] for i, name in enumerate(rows[0])}


def strings(column):
    """A column of a DataFrame or of a dict, as str or None."""
    if hasattr(column, "isna"):
        return [None if gone else v for v, gone in zip(column, column.isna())]
    return list(column.tolist() if isinstance(column, np.ndarray) else column)


@pytest.mark.parametrize("pandas", [False, pytest.param(True, marks=pytest.mark.skipif(not HAS_PANDAS, reason="no pandas"))])
@pytest.mark.parametrize("path", STUDIES, ids=lambda p: p.stem)
def test_study(path, pandas):
    x = moxi.read(path, pandas=pandas)
    folder = SOURCE / path.stem
    study = json.loads((folder / "study.json").read_text("utf-8"))
    assert x.samples.ids.tolist() == study["samples"]
    assert [m for m in x.matrices] == [t["name"] for t in study["tables"]]

    samples = table(folder / "samples.tsv")
    assert samples.pop(".sample") == study["samples"]
    assert list(x.samples.fields) == list(samples)
    for meta in study["metadata"]:
        got, want = strings(x.samples.fields[meta["name"]]), samples[meta["name"]]
        if meta["type"] in ("integer", "double"):
            got = [None if v is None else float(v) for v in got]
            want = [None if v is None else float(v) for v in want]
        assert got == want, meta["name"]

    for t in study["tables"]:
        m = x.matrices[t["name"]]
        part = folder / t["name"]
        ids = [text(v) for v in (part / "samples.txt").read_bytes().decode("utf-8").split("\n")[:-1]]
        features = table(part / "features.tsv")
        assert m.row_ids.tolist() == ids
        assert m.col_ids.tolist() == features[".feature"]
        counts = table(part / "counts.tsv")
        want = np.zeros((len(ids), len(m.col_ids)))
        want[[int(v) for v in counts["sample_index"]], [int(v) for v in counts["feature_index"]]] = [
            float(v) for v in counts["value"]]
        assert np.array_equal(m.values, want)
        if t["taxonomy_ranks"]:
            taxonomy = x.hierarchy(axis=m.col_axis)
            assert list(taxonomy) == t["taxonomy_ranks"]
            for rank in taxonomy:
                assert strings(taxonomy[rank]) == features[rank]
        if t["has_tree"]:
            tree = x.tree(axis=m.col_axis)
            about = json.loads((part / "tree.json").read_text("utf-8"))
            assert tree.rooted == about["rooted"]
            check_tree(tree, m.col_ids.tolist(), about, table(part / "tree.tsv"))
            check_newick(x.newick(axis=m.col_axis), (part / "tree.nwk").read_text("utf-8"))


def check_tree(tree, ids, about, edges):
    """The same edges, with every node named by the tips below it."""
    n = len(ids)
    total = about["n_tips"] + about["n_nodes"]
    parent = [None] * (total + 1)
    length = [None] * (total + 1)
    for p, c, v in zip(edges["parent"], edges["child"], edges["length"]):
        parent[int(c)], length[int(c)] = int(p), float(v)
    # nodes from the tips to the root
    order, children = [], {}
    for c, p in enumerate(parent):
        if p is not None:
            children.setdefault(p, []).append(c)
    todo = [about["root"]]
    while todo:
        node = todo.pop()
        order.append(node)
        todo.extend(children.get(node, []))
    names = dict(enumerate(about["tip_labels"], 1))
    want = signature(order[::-1], parent.__getitem__, lambda i: names.get(i), lambda i: length[i])
    got = signature(range(len(tree.parent)), lambda i: None if tree.parent[i] == len(tree.parent) else int(tree.parent[i]),
                    lambda i: ids[i] if i < n else None, lambda i: None if tree.parent[i] == len(tree.parent) else float(tree.length[i]))
    assert got == want
    if about["node_labels"]:
        assert sorted(v or "" for v in tree.label) == sorted(about["node_labels"])


def signature(order, parent, name, length):
    """One entry per node: a hash of the names below it, and its branch."""
    below, out = {}, []
    for i in order:
        if name(i) is not None:
            below[i] = hash(name(i))
        out.append((below[i], length(i)))
        if parent(i) is not None:
            below[parent(i)] = below.get(parent(i), 0) + below[i]
    return sorted(out, key=lambda v: (v[0], v[1] is None, v[1] or 0))


def check_newick(got, want):
    def clades(newick):
        stack, out = [[]], []
        name = r"(?:'(?:[^']|'')*'|[^,();:']*)"
        for token in re.findall(rf"\(|\){name}|,|:[^,();]*|;|{name}", newick.strip()):
            if not token:
                continue
            token = re.sub(r"^(\)?)'(.*)'$", lambda m: m[1] + m[2].replace("''", "'"), token)
            if token == "(":
                stack.append([])
            elif token[0] == ")":
                inner = stack.pop()
                stack[-1].append(sum(inner))
                out.append([stack[-1][-1], token[1:], None])
            elif token[0] == ":":
                out[-1][2] = float(token[1:])
            elif token not in ",;":
                stack[-1].append(hash(token))
                out.append([hash(token), token, None])
        return sorted(out, key=repr)

    assert clades(got) == clades(want)
