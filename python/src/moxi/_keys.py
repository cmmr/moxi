"""The structural keys: which columns hold subjects, times and batches (spec D15.3).

A column of plain identifiers that a key names becomes a reference: its ``FieldInfo.ref``
gets the name of the axis, and the column stays as it is. ``write()`` looks the identifiers
up.
"""

from __future__ import annotations

import copy
import dataclasses
from typing import Any, Dict, List, Optional

import numpy as np

from ._columns import to_column, to_integers
from ._core import UsageError
from ._types import FLOAT_TYPES, INTEGER_TYPES, Ref, object_array, quoted

KEYS = ("subject", "time", "batch")


def key_value(attributes: Any, key: str) -> Optional[str]:
    """The name of a column that attributes have for a key, or None."""
    v = (attributes or {}).get(f"{key}_key")
    return v if isinstance(v, str) else None


def axis_key(ds: Any, axis: str, key: str) -> Optional[str]:
    """The same for an axis: its own, or that of the file if it has such a field. Its own that
    is missing says that it has none."""
    a = ds.axes[axis]
    own = key_value(a.attributes, key)
    if own is not None or _is_no_key((a.attributes or {}).get(f"{key}_key", "")):
        return own
    name = key_value(ds.attributes, key)
    return name if name is not None and name in list(a.fields) else None


def _is_no_key(v: Any) -> bool:
    return v is None or v is np.ma.masked


def check_keys(keys: Any, of_axis: bool) -> Dict[str, Optional[str]]:
    if not isinstance(keys, dict) or not all(k in KEYS for k in keys):
        raise UsageError(f"keys must be a dict with the keys {quoted(KEYS)}")
    if not all((isinstance(v, str) and v) or (of_axis and v is None) for v in keys.values()):
        raise UsageError(f"each key must be the name of one column{', or None for none' if of_axis else ''}")
    return keys


def set_keys(attributes: Dict[str, Any], keys: Dict[str, Optional[str]]) -> None:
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


def _subjects_are_new(ds: Any) -> bool:
    """Does a step that adds to a file add the axis of the subjects, or make it of the
    identifiers in a new column? Otherwise a column of subjects that the file has as text
    stays as it is. ``ds._in_file`` has the names of the axes that the file has."""
    found = _subject_axes(ds)
    if found:
        return any(a not in ds._in_file for a in found)
    return any(axis_key(ds, name, "subject") is not None for name in ds.axes if name not in ds._in_file)


def refer(ds: Any, a: Any, column: str, ids: List[Optional[str]], to: str) -> None:
    """Makes a column of an axis, whose identifiers are `ids`, refer to the axis `to`."""
    if to_column(a.fields[column], column).type != "string":  # the numbers would be taken for positions
        a.fields = a.fields.copy() if isinstance(a.fields, dict) else a.fields.copy(deep=False)
        a.fields[column] = object_array(ids)
    info = (a.field_info or {}).get(column)
    if info is None or info.ref != to:
        a.field_info = {**(a.field_info or {}), column: dataclasses.replace(info, ref=to) if info is not None else ds._field_info(to)}


def link_keys(ds: Any) -> None:
    """Makes references of the plain identifiers in the columns that the keys name,
    and an axis of the subjects if there is none; and text of the numbers of batches."""
    for name, a in ds.axes.items():
        column = axis_key(ds, name, "batch")
        if column is None or column not in list(a.fields) or isinstance(a.fields[column], Ref) or getattr((a.field_info or {}).get(column), "ref", None) is not None:
            continue
        what = f"axis '{name}', field '{column}', the batch"
        c = to_column(a.fields[column], what)
        if c.logical == "none" and c.type in INTEGER_TYPES + FLOAT_TYPES:
            a.fields = a.fields.copy() if isinstance(a.fields, dict) else a.fields.copy(deep=False)
            a.fields[column] = object_array(identifiers(a.fields[column], what))
    for name in list(ds.axes):
        a = ds.axes[name]
        column = axis_key(ds, name, "subject")
        if column is None or column not in list(a.fields):
            continue
        v = a.fields[column]
        info = (a.field_info or {}).get(column)
        to = getattr(info, "ref", None)
        if isinstance(v, Ref):
            continue
        what = f"axis '{name}', field '{column}', the subject"
        c = to_column(v, what)
        if c.type == "list" or (to is not None and c.type != "string"):
            continue  # nothing that could be a key; or positions on the axis
        if to is None and name in getattr(ds, "_in_file", ()) and not _subjects_are_new(ds):
            continue
        ids = identifiers(v, what)
        if to is None:
            to = _subject_axis(ds, ids, what)
        if to not in ds.axes:
            raise UsageError(f"{what}: there is no axis '{to}'")
        _more_entries(ds, to, ids)
        _known(ids, ds.axes[to].ids, what, to)
        refer(ds, a, column, ids, to)


def target(a: Any, column: str) -> Optional[str]:
    """The axis that a column refers to, or None."""
    v, info = a.fields[column], (a.field_info or {}).get(column)
    return v.axis if isinstance(v, Ref) else getattr(info, "ref", None)


def _subject_axes(ds: Any) -> List[str]:
    """The axes that the subjects of the tables are on, and the one called "subject", unless it
    is that of the samples or of features."""
    found: List[str] = []
    for name, a in ds.axes.items():
        column = axis_key(ds, name, "subject")
        if column is not None and column in list(a.fields):
            to = target(a, column)
            if to in ds.axes and to not in found:
                found.append(to)
    if "subject" in list(ds.axes)[1:] and not ds.axes["subject"].feature and "subject" not in found:
        found.append("subject")
    return found


def _subject_axis(ds: Any, ids: List[Optional[str]], what: str) -> str:
    """The one of them that a column of plain identifiers means."""
    found = _subject_axes(ds)
    if len(found) > 1:
        raise UsageError(f"{what}: there are several axes of subjects, {quoted(found)}; say which with a Ref, or with FieldInfo(ref=)")
    if found:
        return found[0]
    if "subject" in ds.axes:
        raise UsageError(f"{what}: the axis 'subject' is that of the samples or of features; refer to another one with a Ref, or with FieldInfo(ref=)")
    ds.add_axis("subject", list(dict.fromkeys(v for v in ids if v is not None)), feature=False)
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
        if at["time"] is not None:
            where = f"{what}, field '{at['time']}'"
            c = to_column(a.fields[at["time"]], where, getattr((a.field_info or {}).get(at["time"]), "type", None))
            if target(a, at["time"]) is not None or not (c.logical in ("date", "datetime", "enum") or (
                    c.logical == "none" and c.type in INTEGER_TYPES + FLOAT_TYPES)):
                raise UsageError(f"{where}: times are dates, datetimes, numbers or an enum")
        for k, many in (("subject", "subjects"), ("batch", "batches")):
            if at[k] is None:
                continue
            where, to = f"{what}, field '{at[k]}'", target(a, at[k])
            c = to_column(a.fields[at[k]], where, getattr((a.field_info or {}).get(at[k]), "type", None))
            if to not in ds.axes if to is not None else not (c.logical == "enum" or (c.logical == "none" and c.type == "string")):
                raise UsageError(f"{where}: {many} are text, an enum or references to an axis")
