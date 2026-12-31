"""Summaries of files and datasets."""

from __future__ import annotations

import os
import re
import shutil
from dataclasses import dataclass
from typing import Any, Dict, List, NamedTuple, Optional

import numpy as np

from ._keys import KEYS, key_value
from ._types import Enum, Ref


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
    default: Optional[str]      # the matrix to use when none is named
    attributes: Dict[str, Any]
    axes: List[AxisInfo]
    matrices: List[MatrixInfo]
    trees: List[TreeInfo]
    hierarchies: List[HierarchyInfo]
    history: List[str]          # names of the columns

    def __repr__(self) -> str:
        width = shutil.get_terminal_size().columns
        return "\n".join(v if len(v) <= width else v[:max(width - 3, 1)] + "..." for v in self._lines())

    def _lines(self) -> List[str]:
        def some(n, one, many=None):
            return f"{n:,} {one if n == 1 else many or one + 's'}"

        def section(title, names, texts):
            if names:
                pad = max(map(len, names))
                lines.append(f"{title}:")
                lines.extend(f"  {n:<{pad}}  {t}" for n, t in zip(names, texts))

        head = "<moxi>"
        if self.path is not None:
            head += f" {os.path.basename(self.path)}, {some(self.file_size, 'byte')}"
        lines = [f"{head}, format version {self.version}"]
        shown = [k for k in ("title", "identifier", "description", "file_written", "file_writer") if k in self.attributes]
        lines += [f"{k}: {_text(self.attributes[k])}" for k in shown]
        keys = {k: key_value(self.attributes, k) for k in KEYS}
        keys = [f"{k} = {v}" for k, v in keys.items() if v is not None]
        if keys:
            lines.append(f"keys: {', '.join(keys)}")
        rest = len(self.attributes) - len(shown) - len(keys)
        if rest:
            lines.append(f"({some(rest, 'more attribute')})")
        section("axes", [a.name for a in self.axes],
                [f"{some(a.length, *(('sample',) if i == 0 else ('feature',) if a.feature else ('entry', 'entries')))}, {some(a.n_fields, 'field')}"
                 for i, a in enumerate(self.axes)])
        section("matrices", [m.name for m in self.matrices], [
            f"{m.n_rows:,} x {m.n_cols:,}  ({m.row_axis} x {m.col_axis})"
            + "".join(f", {v}" for v in (m.type, m.layout) if v) + (", implicit missing" if m.implicit == "missing" else "")
            + (", symmetric" if m.symmetric else "")
            + (", default" if len(self.matrices) > 1 and m.name == self.default else "") for m in self.matrices])
        section("trees", [t.name for t in self.trees], [
            f"on {t.axis}, {some(t.n_internal, 'internal node')}{'' if t.rooted else ', unrooted'}" for t in self.trees])
        section("hierarchies", [h.name for h in self.hierarchies],
                [f"on {h.axis}: {' > '.join(h.levels)}" for h in self.hierarchies])
        if self.history:
            lines.append(f"history: {', '.join(self.history)}")
        return lines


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
    if default is None and len(ds.matrices) == 1:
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
        history=[] if ds.history is None else [str(c) for c in ds.history])
