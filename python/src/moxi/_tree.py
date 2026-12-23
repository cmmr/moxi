"""Parent pointers of trees, and Newick text."""

from __future__ import annotations

import re
from typing import Any, List, Optional

import numpy as np

from ._core import MoxiError
from ._types import split_mask

# Strict readers turn a plain underscore into a blank, so it is quoted too.
_QUOTE = re.compile(r"[\x00-\x20()\[\]{}:;,'\"_]")


def parent_array(parent: Any, what: str) -> np.ndarray:
    """The parent of every node as uint32 or uint64, with len(parent) for none."""
    p = np.asarray(parent)
    if p.ndim != 1 or p.dtype.kind not in "iu" or isinstance(parent, np.ma.MaskedArray):
        raise MoxiError(f"{what}: `parent` must be a vector of integers")
    if p.dtype.kind == "i":
        p = np.where(p < 0, len(p), p)
    if p.dtype in (np.uint32, np.uint64):
        return p
    if len(p) > 0 and int(p.max()) > len(p):
        raise MoxiError(f"{what}: a parent is out of range")
    return p.astype(np.uint32 if len(p) <= 0xFFFFFFFF else np.uint64)


def check_parents(p: np.ndarray, n: int, what: str) -> None:
    """Checks the shape of a tree over n axis entries (spec 11.2)."""
    total = len(p)
    if total < n:
        raise MoxiError(f"{what}: `parent` must have at least one node per entry of the axis")
    node = np.arange(total)
    none = p == total
    if np.any(~none & ((p > total) | (p < n) | (p <= node))):
        raise MoxiError(f"{what}: a parent is not an internal node that comes after its child")
    if np.any(none[n:-1]):
        raise MoxiError(f"{what}: an internal node before the last one has no parent")
    if total > n:
        has_child = np.zeros(total, dtype=bool)
        has_child[p[~none].astype(np.int64)] = True
        if not has_child[n:].all():
            raise MoxiError(f"{what}: an internal node has no children")


def _name(text: str, force: bool = False) -> str:
    if force or text == "" or _QUOTE.search(text):
        return "'" + text.replace("'", "''") + "'"
    return text


def _node_name(label: Optional[str], support: str) -> str:
    """The name of an internal node: its label, its support, or both as
    'support:label'. A label that begins like a number is quoted, so that it
    is not taken for a support value."""
    if not label:
        return support
    if support:
        return _name(f"{support}:{label}", True)
    return _name(label, label[0] in "+-.0123456789")


def _number_texts(values: Any) -> List[str]:
    """Numbers in the shortest form that gives them back; empty for missing."""
    data, missing = split_mask(np.asanyarray(values))
    if data.dtype != np.float32:
        data = data.astype(np.float64)
    texts = ["" if v != v else str(v)[:-2] if str(v).endswith(".0") else str(v) for v in data]
    if missing is not None:
        texts = ["" if gone else t for t, gone in zip(texts, missing)]
    return texts


def to_newick(tree: Any, ids: np.ndarray) -> str:
    """A Tree over the entries `ids` as Newick text, by the rules that the
    command-line program follows too."""
    n = len(ids)
    what = f"tree '{tree.name}'"
    p = parent_array(tree.parent, what)
    check_parents(p, n, what)
    total = len(p)
    if total == n:
        raise MoxiError(f"{what}: no entry of the axis is in this tree")

    def per_node(v, count, name):
        if len(v) != count:
            raise MoxiError(f"{what}: `{name}` must have {count} elements")
        return v

    labels = [None] * (total - n) if tree.label is None else per_node(tree.label, total - n, "label")
    support = [""] * (total - n) if tree.support is None else _number_texts(per_node(tree.support, total - n, "support"))
    names = [_name(v) for v in ids] + [_node_name(v, x) for v, x in zip(labels, support)]
    if tree.length is not None:
        lengths = _number_texts(per_node(tree.length, total, "length"))
        names = [f"{a}:{b}" if b else a for a, b in zip(names, lengths)]

    children: List[List[int]] = [[] for _ in range(total - n)]
    for i, up in enumerate(p.tolist()):
        if up < total:
            children[up - n].append(i)

    out: List[str] = []
    todo: List[Any] = [total - 1]
    while todo:
        item = todo.pop()
        if isinstance(item, str):
            out.append(item)
        elif item < n:
            out.append(names[item])
        else:
            out.append("(")
            todo.append(")" + names[item])
            for k, child in enumerate(reversed(children[item - n])):
                if k > 0:
                    todo.append(",")
                todo.append(child)
    # Say how the tree is rooted when its shape says otherwise.
    shape = len(children[-1]) <= 2
    mark = "" if bool(tree.rooted) == shape else "[&R] " if tree.rooted else "[&U] "
    return mark + "".join(out) + ";"
