"""Attributes: the registered keys, and values from and to Python."""

from __future__ import annotations

import datetime
import re
from typing import Any, Dict, Sequence, Tuple

import numpy as np

from ._columns import INTEGER_TYPES, Column, pandas_or_none, read_vector, to_column
from ._core import MoxiError
from ._types import FLOAT_TYPES, Enum, Ref, object_array

# The keys that the format registers, by owner, with the type each must have
# (spec 15.1 to 15.5). "strings" is a sequence, the rest are single values.
REGISTERED = {
    "file": {
        "title": "string", "description": "string", "comment": "string", "data_owner": "strings",
        "identifier": "string", "data_license": "string", "data_citation": "strings", "file_written": "datetime",
        "file_writer": "string", "file_author": "strings", "derived_from": "strings", "default": "string"},
    "axis": {
        "description": "string", "feature_type": "string", "seq_meth": "string", "target_gene": "string",
        "target_subfragment": "string", "pcr_primers": "string", "lib_layout": "string"},
    "field": {"description": "string", "unit": "string", "ontology": "string", "tz": "string"},
    "matrix": {
        "description": "string", "value_type": "string", "unit": "string", "transform": "string",
        "normalization": "string", "depth": "number", "method": "string", "run_date": "time",
        "companion_of": "string", "companion_role": "string"},
    "tree": {"description": "string", "method": "string", "source": "string"},
    "hierarchy": {"description": "string", "source": "string", "version": "string", "classifier": "string"},
}
WANTED = {
    "string": "one string", "strings": "a sequence of strings", "number": "one number",
    "datetime": "one date with a time", "time": "one date, with or without a time",
}
MISSING_TYPE = {"number": "float64", "datetime": "datetime", "time": "date"}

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


def attribute_column(owner: str, key: str, value: Any, what: str) -> Tuple[Column, bool]:
    """How to store the value of an attribute, and whether it is a single one."""
    wanted = REGISTERED[owner].get(key)
    if wanted == "strings" and isinstance(value, str):
        value = [value]
    scalar = is_scalar(value)
    if scalar and isinstance(value, (set, frozenset, dict, bytes, datetime.timedelta)):
        raise MoxiError(f"{what}: cannot store a value of type {type(value).__name__}")
    c = to_column(as_vector(value) if scalar else value, what, MISSING_TYPE.get(wanted))
    plain = c.logical == "none"
    good = {
        None: True,
        "string": scalar and c.type == "string",
        "strings": not scalar and c.type == "string",
        "number": scalar and plain and c.type in INTEGER_TYPES + FLOAT_TYPES,
        "datetime": scalar and c.logical == "datetime",
        "time": scalar and c.logical in ("date", "datetime"),
    }[wanted]
    if not good:
        raise MoxiError(f"{what}: the format wants {WANTED[wanted]}")
    if owner == "file" and key == "identifier" and c.data[0] == "":
        raise MoxiError(f"{what}: it must not be empty")
    if owner == "file" and key == "derived_from" and not all(map(is_hash, c.data)):
        raise MoxiError(f"{what}: every element must be the sha256 of a moxi file")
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
