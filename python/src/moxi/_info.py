"""Summaries of files and datasets."""

from __future__ import annotations

import os
import re
import shutil
import sys
from dataclasses import dataclass
from typing import Any, Dict, List, NamedTuple, Optional

import numpy as np

from . import _core
from ._types import OWNER_CODES, Enum, Ref


class AxisInfo(NamedTuple):
    name: str
    feature: bool             # whether its entries are features; not for the first, the samples
    length: int
    n_fields: int


class MatrixInfo(NamedTuple):
    name: str
    row_axis: str
    col_axis: str
    n_rows: int
    n_cols: int
    type: Optional[str]       # the stored type; for a Dataset, that of the array
    layout: Optional[str]     # "dense" or "sparse"
    symmetric: bool
    n_stored: Optional[int]   # number of stored cells
    implicit: Optional[str] = None  # what the others are: "zero" or "missing"; None if dense


class TreeInfo(NamedTuple):
    name: str
    axis: str
    rooted: bool
    n_internal: int


class HierarchyInfo(NamedTuple):
    name: str
    axis: str
    levels: List[str]


@dataclass(repr=False)
class Info:
    """What is in a moxi file, without the data. Its text is a summary."""

    path: Optional[str]
    file_size: Optional[int]
    version: str
    sha256: Optional[str]
    default: Optional[str]      # the matrix to use when none is named: the one of the attribute, or the first
    attributes: Dict[str, Any]
    axes: List[AxisInfo]
    matrices: List[MatrixInfo]
    trees: List[TreeInfo]
    hierarchies: List[HierarchyInfo]
    history: List[str]          # names of the columns
    n_steps: int = 0            # rows of the history

    def __repr__(self) -> str:
        width = shutil.get_terminal_size().columns
        return "\n".join(v if len(v) <= width else v[:max(width - 3, 1)] + "..." for v in self._lines())

    def _lines(self) -> List[str]:
        """The form of `moxi info`, with what is known here."""
        branch, last, passing, times = ("\u251c\u2500\u2500 ", "\u2514\u2500\u2500 ", "\u2502   ", "\u00d7") if _has_boxes() else ("|-- ", "`-- ", "|   ", "x")

        def tree(items, lead=""):
            """Lines for (text, texts below it)."""
            out = []
            for i, (text, below) in enumerate(items):
                more = i + 1 < len(items)
                out.append(lead + (branch if more else last) + text)
                out += tree([(v, ()) for v in below], lead + (passing if more else "    "))
            return out

        def axis(a):
            below = [f"{t.name} <tree: {'rooted' if t.rooted else 'unrooted'}>" for t in self.trees if t.axis == a.name]
            below += [f"{h.name} <hierarchy: {', '.join(h.levels)}>" for h in self.hierarchies if h.axis == a.name]
            return f"{a.name} <n = {a.length:,}, {a.n_fields:,} field{'' if a.n_fields == 1 else 's'}>", below

        def matrix(m):
            default = len(self.matrices) > 1 and m.name == self.attributes.get("default")
            return (f"{m.name} <{m.type or 'matrix'}: {m.n_rows:,} {m.row_axis} {times} {m.n_cols:,} {m.col_axis}"
                    f"{', symmetric' if m.symmetric else ''}{', default' if default else ''}>")

        lines = ["<moxi>" + (f" {os.path.basename(self.path)}" if self.path is not None else "")]
        lines += tree([(f"@{k} {_text(v)}", ()) for k, v in self.attributes.items() if k not in ("derived_from", "file_writer", "file_written")])
        if self.axes:
            lines += ["", "axes", *tree([axis(a) for a in self.axes])]
        if self.matrices:
            lines += ["", "matrices", *tree([(matrix(m), ()) for m in self.matrices])]
        if self.history:
            own = [c for c in self.history if _core.key_type(OWNER_CODES["history"], c) is None]
            lines += ["", f"history <table: {self.n_steps:,} step{'' if self.n_steps == 1 else 's'}>", *tree([(c, ()) for c in (self.history if own else [])])]
        return lines


def _has_boxes() -> bool:
    """Can standard output show the lines of the tree? A file or a pipe on Windows often cannot."""
    try:
        "\u251c\u2514\u2502\u00d7".encode(getattr(sys.stdout, "encoding", None) or "utf-8")
    except (UnicodeEncodeError, LookupError):
        return False
    return True


def _text(v: Any) -> str:
    if isinstance(v, np.datetime64):
        text = str(v.astype("M8[s]")).replace("T", " ") + " UTC" if v.dtype != np.dtype("M8[D]") else str(v)
    elif isinstance(v, (np.ndarray, Enum, Ref, list, tuple)) and getattr(v, "ndim", 1) == 1:
        text = "; ".join(map(str, v))
    else:
        text = str(v)
    return re.sub(r"\s+", " ", text)


def summary(ds: Any) -> Info:
    """The Info of a Dataset. None stands for what only a file has."""
    default = ds.attributes.get("default")
    if default is None and ds.matrices:
        default = next(iter(ds.matrices))
    return Info(
        path=None, file_size=None, version=ds.version, sha256=ds.sha256, default=default,
        attributes=ds.attributes,
        axes=[AxisInfo(n, a.feature, len(a.ids), len(list(a.fields))) for n, a in ds.axes.items()],
        matrices=[MatrixInfo(n, m.row_axis, m.col_axis, m.shape[0], m.shape[1], str(getattr(m.values, "dtype", "")) or None,
                             None, bool(m.symmetric), None)
                  for n, m in ds.matrices.items()],
        trees=[TreeInfo(t.name, t.axis, bool(t.rooted), len(t.parent) - (len(ds.axes[t.axis]) if t.axis in ds.axes else 0))
               for t in ds.trees],
        hierarchies=[HierarchyInfo(h.name, h.axis, list(h.levels)) for h in ds.hierarchies],
        history=[] if ds.history is None else [str(c) for c in ds.history],
        n_steps=0 if ds.history is None else max((len(ds.history[c]) for c in ds.history), default=0))
