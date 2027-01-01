"""Columns that refer to the entries of an axis."""

from __future__ import annotations

import dataclasses
from typing import Any, List, Optional

import numpy as np

from ._columns import to_column, to_integers
from ._core import UsageError
from ._types import FLOAT_TYPES, INTEGER_TYPES, Ref, axis_name, object_array


def identifiers(values: Any, what: str) -> List[Optional[str]]:
    """A column of text or whole numbers as text, with None for missing ones."""
    c = to_column(values, what)
    if c.type == "string":
        return list(c.data)
    if c.logical == "enum":
        levels = c.child.data
        return [None if m else levels[int(v)] for v, m in zip(c.data, c.is_missing())]
    data = c.data
    if c.logical == "none" and c.type in FLOAT_TYPES and np.all(np.isfinite(c.present())) and np.all(c.present() == np.floor(c.present())):
        data = to_integers(np.where(c.is_missing(), 0, data))
    elif c.logical != "none" or c.type not in INTEGER_TYPES:
        raise UsageError(f"{what}: identifiers must be text or whole numbers")
    return [None if m else str(int(v)) for v, m in zip(data, c.is_missing())]


def refer(ds: Any, a: Any, column: str, ids: List[Optional[str]], to: str) -> None:
    """Makes a column of an axis, whose identifiers are `ids`, refer to the axis `to`."""
    if to_column(a.fields[column], column).type != "string":  # the numbers would be taken for positions
        a.fields = a.fields.copy() if isinstance(a.fields, dict) else a.fields.copy(deep=False)
        a.fields[column] = object_array(ids)
    info = (a.field_info or {}).get(column)
    if info is None or info.ref != to:
        a.field_info = {**(a.field_info or {}), column: dataclasses.replace(info, ref=to) if info is not None else ds._field_info(to)}


def target(a: Any, column: str) -> Optional[str]:
    """The axis that a column refers to, or None."""
    v, info = a.fields[column], (a.field_info or {}).get(column)
    return v.axis if isinstance(v, Ref) else axis_name(getattr(info, "ref", None))


def _known(ids: Any, there: Any, what: str, axis: str) -> np.ndarray:
    """Positions on the axis, -1 for a missing one."""
    number = {v: i for i, v in enumerate(there)}
    try:
        return np.array([-1 if v is None else number[v] for v in ids], dtype=np.int64)
    except KeyError as e:
        raise UsageError(f"{what}: {e.args[0]!r} is not on the axis '{axis}'") from None


def make_ref(ids: Any, there: Any, axis: str, what: str) -> Ref:
    return Ref(_known(identifiers(ids, what), there, what, axis), axis)


def show_ids(ds: Any, v: Any, ref: Optional[str]) -> Any:
    """A column with the identifiers in place of references; others as they are."""
    if isinstance(v, Ref):
        ids, index = ds.axes[v.axis].ids, v.index
        gone = np.ma.getmaskarray(index)
        return object_array([None if m else ids[int(i)] for i, m in zip(np.asarray(index), gone)])
    if ref is not None:
        c = to_column(v, "a reference")
        if c.type in INTEGER_TYPES and c.logical == "none":
            return show_ids(ds, Ref(np.where(c.is_missing(), -1, c.data.astype(np.int64)), ref), None)
    if getattr(v, "dtype", None) == object and any(isinstance(x, Ref) for x in v):  # lists
        return object_array([show_ids(ds, x, None) for x in v])
    return v
