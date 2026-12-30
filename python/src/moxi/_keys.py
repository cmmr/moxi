"""The structural keys: which columns hold subjects, samples and times (spec 8.1, 15.1).

A column of plain identifiers that a key names becomes a reference: its ``FieldInfo.ref``
gets the name of the axis, and the column stays as it is. ``write()`` looks the identifiers
up.
"""

from __future__ import annotations

import copy
import dataclasses
from typing import Any, Dict, List, Optional

import numpy as np

from . import _core
from ._columns import Column, _with_type, cast, in_memory, to_column, to_integers
from ._core import UsageError
from ._types import FLOAT_TYPES, INTEGER_TYPES, TYPE_NAMES, Ref, object_array, quoted

KEYS = ("subject", "time", "time_end", "sample")


def key_value(attributes: Any, key: str) -> Optional[str]:
    """The name of a column that attributes have for a key, or None."""
    v = (attributes or {}).get(f"{key}_key")
    return v if isinstance(v, str) else None


def axis_key(ds: Any, axis: str, key: str) -> Optional[str]:
    """The same for an axis: its own, or that of the file if it has such a field."""
    a = ds.axes[axis]
    own = key_value(a.attributes, key)
    if own is not None:
        return own
    name = key_value(ds.attributes, key)
    return name if name is not None and name in list(a.fields) else None


def check_keys(keys: Any) -> Dict[str, str]:
    if not isinstance(keys, dict) or not all(k in KEYS for k in keys):
        raise UsageError(f"keys must be a dict with the keys {quoted(KEYS)}")
    if not all(isinstance(v, str) and v for v in keys.values()):
        raise UsageError("each key must be the name of one column")
    return keys


def set_keys(attributes: Dict[str, Any], keys: Dict[str, str]) -> None:
    for key in KEYS:
        attributes.pop(f"{key}_key", None)
    attributes.update({f"{k}_key": v for k, v in keys.items()})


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


def link_keys(ds: Any) -> None:
    """Makes references of the plain identifiers in the columns that the keys name,
    and an axis of the subjects if there is none."""
    for name in list(ds.axes):
        for key in ("subject", "sample"):
            a = ds.axes[name]
            column = axis_key(ds, name, key)
            if column is None or column not in list(a.fields):
                continue
            v = a.fields[column]
            info = (a.field_info or {}).get(column)
            to = getattr(info, "ref", None)
            if isinstance(v, Ref):
                continue
            what = f"axis '{name}', field '{column}', the {key}"
            c = to_column(v, what)
            if c.type == "list" or (to is not None and c.type != "string"):
                continue  # positions on the axis; or nothing that could be a key
            ids = identifiers(v, what)
            if to is None:
                to = next(iter(ds.axes)) if key == "sample" else _subject_axis(ds, ids, what)
            if key == "subject":
                _more_entries(ds, to, ids)
            _known(ids, ds.axes[to].ids, what, to)
            if c.type != "string":  # the numbers would be taken for positions
                a.fields = a.fields.copy() if isinstance(a.fields, dict) else a.fields.copy(deep=False)
                a.fields[column] = object_array(ids)
            if info is None or info.ref != to:
                a.field_info = {**(a.field_info or {}), column: dataclasses.replace(info, ref=to) if info is not None else ds._field_info(to)}


def _subject_axis(ds: Any, ids: List[Optional[str]], what: str) -> str:
    found = [n for n, a in ds.axes.items() if a.role == "subject"]
    if len(found) > 1:
        raise UsageError(f"{what}: there are several axes of subjects, {quoted(found)}; say which with a Ref, or with FieldInfo(ref=)")
    if found:
        return found[0]
    if "subject" in ds.axes:
        raise UsageError(f"{what}: add an axis with the role 'subject' first; the name 'subject' is taken by another one")
    ds.add_axis("subject", list(dict.fromkeys(v for v in ids if v is not None)), role="subject")
    return "subject"


def _more_entries(ds: Any, axis: str, ids: List[Optional[str]]) -> None:
    """Adds identifiers to an axis that has nothing else, and that nothing covers."""
    a = ds.axes.get(axis)
    if a is None or len(list(a.fields)) > 0 or any(axis in (m.row_axis, m.col_axis) for m in ds.matrices.values()) or any(
            t.axis == axis for t in ds.trees):
        return
    there = set(a.ids)
    new = [v for v in dict.fromkeys(ids) if v and v not in there]
    if new:
        a.ids = object_array(list(a.ids) + new)
        if not isinstance(a.fields, dict):
            a.fields = a.fields.reindex(a.ids)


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


def linked(ds: Any) -> Any:
    """The dataset for the writer, with references; the one of the caller stays as it is."""
    ds = copy.copy(ds)
    ds.axes = {n: copy.copy(a) for n, a in ds.axes.items()}
    link_keys(ds)
    return ds


# ---- writing -----------------------------------------------------------------------


def check_axes(ds: Any) -> None:
    """Checks what the keys name, in the words of this package; the library checks it
    again."""
    names = {n for a in ds.axes.values() for n in list(a.fields)}
    for key in KEYS:
        name = key_value(ds.attributes, key)
        if name is not None and name not in names:
            raise UsageError(f"the key '{key}' is '{name}', and no axis has a field of that name")
    for axis, a in ds.axes.items():
        what = f"axis '{axis}'"
        at = {k: axis_key(ds, axis, k) for k in KEYS}
        for key, name in at.items():
            if name is not None and name not in list(a.fields):
                raise UsageError(f"{what}: its key '{key}' is '{name}', and it has no field of that name")

        def target(name):
            v, info = a.fields[name], (a.field_info or {}).get(name)
            return v.axis if isinstance(v, Ref) else getattr(info, "ref", None)
        if at["subject"] is not None and getattr(ds.axes.get(target(at["subject"])), "role", None) != "subject":
            raise UsageError(f"{what}, field '{at['subject']}': the subject must be a reference to an axis with the role 'subject'")
        if at["sample"] is not None and target(at["sample"]) != next(iter(ds.axes)):
            raise UsageError(f"{what}, field '{at['sample']}': the sample must be a reference to the samples")
        if at["time_end"] is not None and at["time"] is None:
            raise UsageError(f"{what}: it has the key 'time_end' and no field for 'time'")
        if at["time"] is not None:
            where = f"{what}, field '{at['time']}'"
            c = to_column(a.fields[at["time"]], where, getattr((a.field_info or {}).get(at["time"]), "type", None))
            if target(at["time"]) is not None or not (c.logical in ("date", "datetime", "enum") or (
                    c.logical == "none" and c.type in INTEGER_TYPES + FLOAT_TYPES)):
                raise UsageError(f"{where}: times are dates, datetimes, numbers or an enum")
        if a.role == "event" and at["subject"] is None and at["sample"] is None:
            raise UsageError(f"{what}: events must belong to a subject or a sample; name the field with `keys`")


def time_columns(ds: Any, axis: str) -> Dict[str, Column]:
    """The start and the end of an axis as columns of one type, which the format asks for,
    also where one alone would be stored in fewer bytes."""
    a = ds.axes[axis]
    names = [axis_key(ds, axis, k) for k in ("time", "time_end")]
    if None in names or names[0] == names[1]:
        return {}
    start, end = (to_column(a.fields[n], f"axis '{axis}', field '{n}'", getattr((a.field_info or {}).get(n), "type", None))
                  for n in names)
    if end.is_missing().all():
        end = Column(start.type, [None] * len(start) if start.type == "string" else np.zeros_like(start.data), np.ones(len(start), dtype=bool),
                     start.logical, start.child, start.ordered)
    if {start.logical, end.logical} == {"date", "datetime"}:  # pandas has no dates without a time
        start, end = _with_type(start, ("date",)), _with_type(end, ("date",))
    if start.logical == end.logical == "enum" and start.type != end.type:
        wide = max(start.type, end.type, key=lambda t: int(t[4:]))
        for c in (start, end):
            c.data, c.type = c.data.astype(wide), wide
    elif start.logical == end.logical == "none" and "string" not in (start.type, end.type) and "bool" not in (start.type, end.type):
        if start.type in INTEGER_TYPES and end.type in INTEGER_TYPES:
            both = [to_integers(np.where(c.is_missing(), np.zeros((), c.data.dtype), c.data)) for c in (start, end)]
            if both[0].dtype == both[1].dtype:
                code = _core.stored_type(*in_memory(np.concatenate(both), None, "")[:4])
                start.store = end.store = "" if code is None else TYPE_NAMES[code]
        elif start.type != end.type:
            for c in (start, end):
                c.data, c.type = cast(c.data, "float64"), "float64"
    return dict(zip(names, (start, end)))
