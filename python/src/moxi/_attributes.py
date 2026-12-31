"""Attributes: values from and to Python, and what registered keys, and the registered
columns of the history, must be."""

from __future__ import annotations

import datetime
import re
from typing import Any, Dict, Sequence, Tuple

import numpy as np

from ._columns import INTEGER_TYPES, Column, pandas_or_none, read_vector, to_column
from . import _core
from ._core import UsageError
from ._types import FLOAT_TYPES, OWNER_CODES, Enum, Ref, object_array

# The library knows the names that the format registers, and what each must be.
WANTED = {
    "string": "one string", "strings": "a sequence of strings", "number": "one number",
    "datetime": "one date with a time", "time": "one date, with or without a time",
}
WANTED_COLUMN = {"string": "strings", "strings": "lists of strings", "number": "numbers", "datetime": "datetimes"}
MISSING_TYPE = {"string": "string", "strings": "string", "number": "float64", "datetime": "datetime", "time": "date"}

HASH = re.compile("[0-9a-f]{64}")


def is_hash(v: Any) -> bool:
    return isinstance(v, str) and HASH.fullmatch(v) is not None


def is_scalar(v: Any) -> bool:
    """One value, as opposed to a sequence. An array without dimensions is one
    value."""
    if isinstance(v, (np.ndarray, Enum, Ref)):
        return v.ndim == 0
    pd = pandas_or_none()
    if pd is not None and isinstance(v, (pd.Series, pd.Index, pd.api.extensions.ExtensionArray)):
        return False
    return not isinstance(v, (list, tuple))


def as_vector(v: Any) -> Any:
    """A single value as a vector of length one."""
    if isinstance(v, Enum):
        return Enum(v.codes.reshape(1), v.levels, v.ordered)
    if isinstance(v, Ref):
        return Ref(v.index.reshape(1), v.axis)
    if isinstance(v, np.ndarray):
        return v.reshape(1)
    return object_array([v])


def _has_type(c: Column, wanted: str) -> bool:
    """Is each value what a registered name wants? "strings" is one string here."""
    if wanted in ("string", "strings"):
        return c.type == "string"
    if wanted == "number":
        return c.logical == "none" and c.type in INTEGER_TYPES + FLOAT_TYPES
    return c.logical == "datetime" or (c.logical == "date" and wanted == "time")


def _wanted_column(values: Any, what: str, type: Any) -> Column:
    """The type is for values that are all missing, and so have none of their own."""
    c = to_column(values, what)
    return to_column(values, what, type) if type and bool(np.all(c.is_missing())) else c


def history_column(name: str, values: Any, what: str, type: Any = None) -> Column:
    """How to store a column of the history. One with a registered name has the type that
    the format gives it (spec D14)."""
    wanted = _core.key_type(OWNER_CODES["history"], name)
    if wanted is None:
        return to_column(values, what, type)
    lists = wanted == "strings"
    c = to_column(values, what, type) if type else _wanted_column(values, what, ("list", "string") if lists else MISSING_TYPE[wanted])
    if lists and c.type == "list" and len(c.child) == 0:
        c.child = to_column([], what, "string")  # lists without elements have no type of their own
    if (c.type == "list") != lists or not _has_type(c.child if lists else c, wanted):
        raise UsageError(f"{what}: the format wants {WANTED_COLUMN[wanted]}")
    if name == "inputs" and not all(map(is_hash, c.child.data)):
        raise UsageError(f"{what}: every element must be the sha256 of a file")
    return c


def attribute_column(owner: str, key: str, value: Any, what: str) -> Tuple[Column, bool]:
    """How to store the value of an attribute, and whether it is a single one."""
    wanted = _core.key_type(OWNER_CODES[owner], key)
    if wanted == "strings" and isinstance(value, str):
        value = [value]
    scalar = is_scalar(value)
    if scalar and isinstance(value, (set, frozenset, dict, bytes, datetime.timedelta)):
        raise UsageError(f"{what}: cannot store a value of type {type(value).__name__}")
    c = _wanted_column(as_vector(value) if scalar else value, what, MISSING_TYPE.get(wanted))
    if wanted is not None and (scalar == (wanted == "strings") or not _has_type(c, wanted)):
        raise UsageError(f"{what}: the format wants {WANTED[wanted]}")
    if owner == "file" and key == "identifier" and c.data[0] == "":
        raise UsageError(f"{what}: it must not be empty")
    if owner == "file" and key == "derived_from" and not all(map(is_hash, c.data)):
        raise UsageError(f"{what}: every element must be the sha256 of a moxi file")
    return c, scalar


def read_attributes(file, records: Sequence[tuple], axes: Sequence[str], float32: bool = False) -> Dict[str, Any]:
    return {key: _value(read_vector(file, array, axes, float32), scalar) for key, _, _, array, scalar in records}


def _value(v: Any, scalar: bool) -> Any:
    if not scalar:
        return v
    if isinstance(v, Enum):
        return Enum(v.codes.reshape(()), v.levels, v.ordered)
    if isinstance(v, Ref):
        return Ref(v.index.reshape(()), v.axis)
    if isinstance(v, np.ma.MaskedArray):
        return v.reshape(())  # a missing number, which keeps its type this way
    if v.dtype.kind == "O":
        if isinstance(v[0], str) or (v[0] is None):
            return v[0]
        return v.reshape(())  # one list
    if v.dtype.kind == "M":
        return v[0]
    # Python's own types stand for int64, float64 and bool.
    return v[0].item() if v.dtype.name in ("int64", "float64", "bool") else v[0]
