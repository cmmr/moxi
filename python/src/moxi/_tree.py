"""Parent pointers of trees, and Newick text."""

from __future__ import annotations

import os
import re
import warnings
from typing import Any, Optional, Tuple

import numpy as np

from . import _core
from ._core import MoxiError, UsageError
from ._types import NONE, object_array, split_mask

LABELS = {"auto": 0, "name": 1, "support": 2}
PRUNE, UNDERSCORES_AS_BLANKS = 1, 2


def parent_array(parent: Any, what: str) -> np.ndarray:
    """The parent of every node as int64, with -1 for none. In the argument, a
    negative number and len(parent) both mean none."""
    p = np.asarray(parent)
    if p.ndim != 1 or p.dtype.kind not in "iu" or isinstance(parent, np.ma.MaskedArray):
        raise UsageError(f"{what}: `parent` must be a vector of integers")
    if len(p) > 0 and int(p.max()) > len(p):
        raise UsageError(f"{what}: a parent is out of range")
    p = p.astype(np.int64)
    return np.where((p < 0) | (p == len(p)), -1, p)


def file_parents(p: np.ndarray) -> np.ndarray:
    """What parent_array() returns, as it is in the file."""
    return np.where(p < 0, NONE, p).astype(np.uint32)


def from_file_parents(p: np.ndarray) -> np.ndarray:
    return np.where(p == NONE, -1, p.astype(np.int64))


def check_parents(p: np.ndarray, n: int, what: str) -> None:
    """Checks the shape of a tree over n axis entries (spec D11.2)."""
    try:
        _core.check_tree(np.ascontiguousarray(file_parents(p)), n)
    except MoxiError as e:
        raise type(e)(f"{what}: {e}") from None


def source_text(source: Any) -> Tuple[str, Optional[str]]:
    """The Newick text that somebody means, and the name that its file gives to the tree. A str that
    begins with a parenthesis or a bracket is the text itself, and any other a file."""
    if hasattr(source, "read"):
        text = source.read()
        return (text.decode("utf-8") if isinstance(text, bytes) else text), None
    if isinstance(source, str) and source.lstrip()[:1] in ("(", "["):
        return source, None
    if not isinstance(source, (str, os.PathLike)):
        raise UsageError("`newick` must be Newick text, which begins with '(', or a file that has it")
    with open(source, encoding="utf-8-sig", newline="") as f:
        text = f.read()
    return text, re.sub(r"(?<=.)(\.(nwk|tree|txt|gz))+$|(?<=.)\.[^.]*$", "", os.path.basename(os.fspath(source)), flags=re.I)


def from_newick(source: Any, ids: Any, what: str, prune: bool, rooted: Optional[bool], node_labels: str,
                underscores_as_blanks: bool) -> Tuple[Tuple[str, ...], dict]:
    """The names of the tips, and what a Tree needs: over the entries `ids`, or with None over the
    tips as they come."""
    text, _ = source if isinstance(source, tuple) else source_text(source)
    if node_labels not in LABELS:
        raise UsageError(f"`node_labels` must be 'auto', 'name' or 'support', not {node_labels!r}")
    how = (PRUNE if prune else 0) | (UNDERSCORES_AS_BLANKS if underscores_as_blanks else 0)
    try:
        found = _core.read_newick(text, None if ids is None else list(ids), how, LABELS[node_labels])
    except MoxiError as e:
        raise type(e)(f"{what}: {e}") from None
    if found[0] is not None:
        raise UsageError(f"{what}: {found[0]}; " + ("`underscores_as_blanks=True` lets these stand for them" if found[1]
                                                    else "`prune=True` leaves such tips out"))
    _, tips, is_rooted, parent, length, has_length, label, support, has_support, odd, blanks = found
    if odd is not None:
        warnings.warn(f"{what}: the numbers at internal nodes are taken for names, since {odd} is not from 0 to 100; "
                      "use node_labels='support' if they are support values", stacklevel=3)
    if blanks is not None:
        warnings.warn(f"{what}: the tip '{blanks}' is not on the axis, which has names with blanks; "
                      "`underscores_as_blanks=True` lets underscores in the tree stand for them", stacklevel=3)

    def numbers(data, has):
        if data is None:
            return None
        v = np.frombuffer(data, np.float64).copy()
        missing = np.unpackbits(np.frombuffer(has, np.uint8), count=len(v), bitorder="little") == 0
        return np.ma.masked_array(v, mask=missing) if missing.any() else v

    return tips, {"parent": from_file_parents(np.frombuffer(parent, np.uint32)), "rooted": bool(is_rooted) if rooted is None else bool(rooted),
                  "length": numbers(length, has_length), "label": None if label is None else object_array(label),
                  "support": numbers(support, has_support)}


def to_newick(tree: Any, ids: np.ndarray) -> str:
    """A Tree over the entries `ids` as Newick text."""
    n = len(ids)
    what = f"tree '{tree.name}'"
    p = parent_array(tree.parent, what)
    check_parents(p, n, what)
    total = len(p)
    if total == n:
        raise UsageError(f"{what}: no entry of the axis is in this tree")

    def per_node(v, count, name):
        if v is not None and len(v) != count:
            raise UsageError(f"{what}: `{name}` must have {count} elements")
        return v

    def numbers(v):
        if v is None:
            return None, None
        data, missing = split_mask(np.asanyarray(v))
        return np.ascontiguousarray(data, np.float64), None if missing is None else np.packbits(~missing, bitorder="little")

    label = per_node(tree.label, total - n, "label")
    length, has_length = numbers(per_node(tree.length, total, "length"))
    support, has_support = numbers(per_node(tree.support, total - n, "support"))
    return _core.write_newick(list(ids), bool(tree.rooted), np.ascontiguousarray(file_parents(p)), length, has_length,
                              None if label is None else list(label), support, has_support)
