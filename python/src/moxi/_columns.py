"""Vectors of the format, and what they are in Python.

Writing: ``to_column()`` takes any vector and says how to store it, as a
``Column``. ``add_column()`` hands that to the writer.

Reading: ``read_vector()`` decodes an array into NumPy arrays, ``Enum`` and
``Ref``; ``to_pandas()`` turns that into a column for a DataFrame.
"""

from __future__ import annotations

import datetime
import sys
from dataclasses import dataclass
from typing import Any, List, Optional, Sequence, Tuple, Union

import numpy as np

from ._core import MoxiError
from ._types import (
    FLOAT_TYPES, INTEGER_TYPES, LOGICAL_CODES, LOGICAL_NAMES, NONE, TYPE_CODES, TYPE_NAMES, Enum, Ref,
    object_array, quoted, split_mask, with_mask)

# How a type is written in FieldInfo.type: a name, or for lists a tuple of
# "list" and the name of the type of the elements.
Type = Union[str, Tuple[str, ...]]
TYPE_WORDS = ("bool", "integer", "float32", "float64", "string", "date", "datetime", "list")

DAY = np.dtype("M8[D]")
MICROSECOND = np.dtype("M8[us]")
_EPOCH = datetime.datetime(1970, 1, 1)


@dataclass
class Column:
    """How to store a vector."""

    type: str                         # physical type
    data: Any                         # an array; for strings a list of str or None; for lists the offsets
    missing: Optional[np.ndarray]     # which elements are missing, or None; not used for strings
    logical: str = "none"
    child: Optional["Column"] = None  # the elements of a list, or the levels of an enum
    ordered: bool = False
    axis: Optional[str] = None        # for a ref

    def __len__(self) -> int:
        return len(self.data) - (self.type == "list")

    def present(self) -> np.ndarray:
        return self.data if self.missing is None else self.data[~self.missing]

    def is_missing(self) -> np.ndarray:
        if self.type == "string":
            return np.array([v is None for v in self.data], dtype=bool)
        return np.zeros(len(self), dtype=bool) if self.missing is None else self.missing


# ---- numbers -------------------------------------------------------------------


def native(a: np.ndarray) -> np.ndarray:
    """The array in the byte order of this machine."""
    return a if a.dtype.isnative else a.astype(a.dtype.newbyteorder("="))


def has_negative_zero(a: np.ndarray) -> bool:
    return a.dtype.kind == "f" and bool(np.any(np.signbit(a) & (a == 0)))


def fits(a: np.ndarray, type: str) -> bool:
    """Are all of these values integers ("integer"), or can the type hold every
    one of them exactly ("bool", "float32", "float64")?"""
    if type == "bool" or a.dtype.kind == "b":
        return type == "bool" and a.dtype.kind == "b"
    if a.dtype.name == type or a.size == 0:
        return True
    if type == "integer":
        if a.dtype.kind != "f":
            return True
        if not np.all(np.isfinite(a)) or np.any(a != np.floor(a)) or has_negative_zero(a):
            return False
        lo, hi = float(a.min()), float(a.max())
        return -2.0 ** 63 <= lo and hi < (2.0 ** 63 if lo < 0 else 2.0 ** 64)
    if a.dtype.kind == "f":
        if type == "float64":
            return True
        with np.errstate(over="ignore"):
            return bool(np.all((a.astype(np.float32) == a) | np.isnan(a)))
    digits = 53 if type == "float64" else 24
    if max(-int(a.min()), int(a.max())) <= 2 ** digits:
        return True
    return [int(v) for v in a.astype(type)] == [int(v) for v in a]


def narrowest(a: np.ndarray) -> str:
    """The narrowest type for these integers, unsigned if none is negative
    (spec 7.5)."""
    lo, hi = (int(a.min()), int(a.max())) if a.size > 0 else (0, 0)
    for t in ("uint8", "uint16", "uint32") if lo >= 0 else ("int8", "int16", "int32"):
        if int(np.iinfo(t).min) <= lo and hi <= int(np.iinfo(t).max):
            return t
    return "uint64" if lo >= 0 else "int64"


def to_integers(a: np.ndarray) -> np.ndarray:
    """Whole numbers as int64, or as uint64 if one is too large for that."""
    with np.errstate(invalid="ignore"):
        return a.astype(np.uint64 if a.size > 0 and a.max() >= 2 ** 63 else np.int64, copy=False)


def host_type(a: np.ndarray, float32: bool = False) -> np.ndarray:
    """Numbers from a file with the type that a reader gets, whatever their
    width in the file (spec 7.5): int64, or uint64 if a value is too large for
    that, and float64, unless float32 is to stay as it is."""
    if a.dtype.kind in "iu":
        return to_integers(a)
    return a.astype(np.float64, copy=False) if a.dtype.kind == "f" and not float32 else a


def cast(a: np.ndarray, type: str) -> np.ndarray:
    """The array with another type. What is under missing elements may not fit."""
    with np.errstate(all="ignore"):
        return a.astype(np.dtype(type))


# ---- any vector to a column --------------------------------------------------------


def pandas_or_none():
    """The module pandas if the program has loaded it. Until then no value can
    be one of its objects."""
    pd = sys.modules.get("pandas")
    return pd if pd is not None and hasattr(pd, "DataFrame") else None


def to_column(values: Any, what: str, type: Optional[Type] = None) -> Column:
    """How to store a vector.

    ``type`` is a wish: it is granted if the type can hold the values. The kind
    of numbers is that of the values otherwise, and integers get the narrowest
    type. ``what`` names the vector in error messages.
    """
    if isinstance(type, str):
        type = (type,)
    if type and not (all(t in TYPE_WORDS for t in type) and len(type) == 1 + (type[0] == "list") and type[1:] != ("list",)):
        raise MoxiError(f"{what}: unknown type {type!r}; use one of {quoted(TYPE_WORDS)}, and ('list', TYPE) for lists")
    column = _column(values, what, type)
    if type:
        column = _with_type(column, type)
    c = column.child if column.type == "list" else column
    if c.type == "list":
        raise MoxiError(f"{what}: the format has no lists of lists")
    if c.type in INTEGER_TYPES and c.logical == "none":
        c.type = narrowest(c.present())
        c.data = cast(c.data, c.type)
    return column


def _column(values: Any, what: str, type: Optional[Tuple[str, ...]]) -> Column:
    if isinstance(values, Enum):
        if values.ndim != 1:
            raise MoxiError(f"{what}: an enum with one value is not a vector")
        data, missing = split_mask(values.codes)
        return Column(data.dtype.name, data, missing, "enum", Column("string", values.levels, None), values.ordered)
    if isinstance(values, Ref):
        data, missing = split_mask(values.index)
        return Column(data.dtype.name, data, missing, "ref", axis=values.axis)
    pd = pandas_or_none()
    if pd is not None and isinstance(values, (pd.Series, pd.Index, pd.api.extensions.ExtensionArray)):
        return _from_pandas(pd, values, what, type)
    if isinstance(values, np.ndarray):
        return _from_array(values, what, type)
    if isinstance(values, (str, bytes, dict, set, frozenset)) or not hasattr(values, "__iter__"):
        raise MoxiError(f"{what}: expected a vector, not {values!r:.60}")
    return _from_objects(object_array(list(values)), what, type, False)


def _from_array(a: np.ndarray, what: str, type: Optional[Tuple[str, ...]], nan_missing: bool = False) -> Column:
    if a.ndim != 1:
        raise MoxiError(f"{what}: expected a vector, not an array with {a.ndim} dimensions")
    data, missing = split_mask(a)
    kind = data.dtype.kind
    if kind in "biu":
        return Column(data.dtype.name, native(data), missing)
    if kind == "f":
        if data.dtype.itemsize == 2:
            data = data.astype(np.float32)
        elif data.dtype.itemsize == 8:
            data = data.astype(np.float64, copy=False)
        elif data.dtype.itemsize != 4:
            raise MoxiError(f"{what}: numbers of type {data.dtype} cannot be stored; convert them to float64")
        data = native(data)
        if nan_missing:
            nan = np.isnan(data)
            missing = nan if missing is None else missing | nan
            if not missing.any():
                missing = None
        return Column(data.dtype.name, data, missing)
    if kind == "M":
        return _from_dates(data, missing, what)
    if kind in "UTO":
        items = data.astype(object, copy=kind != "O") if kind != "O" else data
        if missing is not None:
            items = items.copy()
            items[missing] = None
        return _from_objects(items, what, type, nan_missing)
    raise MoxiError(f"{what}: values of type {data.dtype} cannot be stored")


def _from_dates(data: np.ndarray, missing: Optional[np.ndarray], what: str) -> Column:
    unit = np.datetime_data(data.dtype)[0]
    if unit in ("Y", "M"):
        raise MoxiError(f"{what}: a date known only to the month or year is stored as a string")
    nat = np.isnat(data)
    missing = nat if missing is None else missing | nat
    is_date = unit in ("W", "D") or (unit == "generic")
    out = _in_unit(native(data), DAY if is_date else MICROSECOND, what)
    out = np.where(missing, np.zeros((), out.dtype), out).view(np.int64)
    if not missing.any():
        missing = None
    if is_date:
        if out.size > 0 and not fits(out, "int32"):
            raise MoxiError(f"{what}: a date is out of range")
        return Column("int32", out.astype(np.int32), missing, "date")
    return Column("int64", out, missing, "datetime")


def _in_unit(times: np.ndarray, dtype: np.dtype, what: str) -> np.ndarray:
    """Dates and times in another unit. Finer units than microseconds lose
    their digits; a coarser one that is out of range is an error."""
    try:
        out = times.astype(dtype)
        kept = np.datetime_data(times.dtype)[0] in ("ns", "ps", "fs", "as") or bool(
            np.all((out.astype(times.dtype) == times) | np.isnat(times)))
    except OverflowError:
        kept = False
    if not kept:
        raise MoxiError(f"{what}: a time is out of the range that microseconds can hold")
    return out


def _from_pandas(pd, values: Any, what: str, type: Optional[Tuple[str, ...]]) -> Column:
    s = pd.Series(values).reset_index(drop=True)
    dtype = s.dtype
    if isinstance(dtype, pd.CategoricalDtype):
        levels = list(dtype.categories)
        if not all(isinstance(v, str) for v in levels):
            raise MoxiError(f"{what}: the categories must be strings; convert them with "
                            f".cat.rename_categories(str)")
        return _column(Enum(s.cat.codes.to_numpy(), levels, bool(dtype.ordered)), what, type)
    if isinstance(dtype, pd.DatetimeTZDtype):
        return _from_array(s.dt.tz_convert("UTC").dt.tz_localize(None).to_numpy(), what, type)
    if isinstance(dtype, np.dtype):
        return _from_array(s.to_numpy(), what, type, True)
    missing = s.isna().to_numpy(dtype=bool)
    numpy_dtype = getattr(dtype, "numpy_dtype", None)
    if isinstance(numpy_dtype, np.dtype) and numpy_dtype.kind in "biuf" and isinstance(
            dtype, (pd.BooleanDtype, *_nullable(pd))):
        data = s.to_numpy(dtype=numpy_dtype, na_value=numpy_dtype.type(0))
        return Column(data.dtype.name, data, missing if missing.any() else None)
    items = s.to_numpy(dtype=object, copy=True)
    items[missing] = None
    return _from_objects(items, what, type, True)


def _nullable(pd):
    names = ("Int8", "Int16", "Int32", "Int64", "UInt8", "UInt16", "UInt32", "UInt64", "Float32", "Float64")
    return tuple(getattr(pd, f"{n}Dtype") for n in names)


def _is_nan(v: Any) -> bool:
    return isinstance(v, (float, np.floating)) and v != v


def _from_objects(items: np.ndarray, what: str, type: Optional[Tuple[str, ...]], nan_missing: bool) -> Column:
    """A column from Python objects. None is missing, and so are the markers of
    pandas. NaN is a value among numbers, and missing among anything else."""
    pd = pandas_or_none()
    na = getattr(pd, "NA", None)
    nat = getattr(pd, "NaT", None)
    missing = np.array(
        [v is None or v is np.ma.masked or (na is not None and (v is na or v is nat))
         or (isinstance(v, np.datetime64) and np.isnat(v)) for v in items], dtype=bool)
    present = [v for v, gone in zip(items, missing) if not gone]

    def number(v):
        return isinstance(v, (int, float, np.integer, np.floating)) and not isinstance(v, bool)

    if present and any(_is_nan(v) for v in present) and (nan_missing or not all(map(number, present))):
        missing = np.array([bool(gone) or _is_nan(v) for v, gone in zip(items, missing)], dtype=bool)
        present = [v for v, gone in zip(items, missing) if not gone]
    gone = missing if missing.any() else None

    if not present:
        return _all_missing(len(items), gone, type)
    if all(isinstance(v, str) for v in present):
        return Column("string", [None if m else str(v) for v, m in zip(items, missing)], None)
    if all(isinstance(v, (bool, np.bool_)) for v in present):
        data = np.zeros(len(items), dtype=bool)
    elif all(map(number, present)):
        data = np.zeros(len(items), dtype=_number_type(present, what))
    elif all(isinstance(v, (datetime.date, np.datetime64)) for v in present):
        return _from_dates(_dates(items, missing, present, what), gone, what)
    elif all(isinstance(v, (list, tuple, np.ndarray, Enum, Ref)) for v in present):
        return _from_lists(items, missing, what, type)
    else:
        found = sorted({v.__class__.__name__ for v in present})
        raise MoxiError(f"{what}: cannot store values of type {' and '.join(found)}"
                        + ("; all must have the same type" if len(found) > 1 else ""))
    data[~missing] = present
    return Column(data.dtype.name, data, gone)


def _number_type(present: Sequence[Any], what: str) -> np.dtype:
    kinds = {v.dtype if isinstance(v, np.generic) else v.__class__ for v in present}
    if len(kinds) == 1 and isinstance(next(iter(kinds)), np.dtype):
        dtype = next(iter(kinds))
        return np.dtype(np.float32) if dtype == np.float16 else dtype
    if any(isinstance(v, (float, np.floating)) for v in present):
        return np.dtype(np.float64)
    lo, hi = int(min(present)), int(max(present))
    for t in (np.int64, np.uint64):
        if lo >= np.iinfo(t).min and hi <= np.iinfo(t).max:
            return np.dtype(t)
    raise MoxiError(f"{what}: an integer does not fit 64 bits")


def _dates(items: np.ndarray, missing: np.ndarray, present: Sequence[Any], what: str) -> np.ndarray:
    def is_day(v):
        if isinstance(v, np.datetime64):
            return np.datetime_data(v.dtype)[0] in ("W", "D")
        return not isinstance(v, datetime.datetime)

    days = [is_day(v) for v in present]
    if any(days) and not all(days):
        raise MoxiError(f"{what}: dates and times cannot be mixed")
    unit = "D" if days[0] else "us"
    out = np.full(len(items), np.datetime64("NaT", unit))
    out[~missing] = [to_datetime64(v, what) if not days[0] else np.datetime64(v, "D") for v in present]
    return out


def to_datetime64(v: Any, what: str) -> np.datetime64:
    """One moment in microseconds. A time without a time zone is taken as UTC."""
    if isinstance(v, np.datetime64):
        return _in_unit(np.array([v]), MICROSECOND, what)[0]
    if v.tzinfo is not None:
        v = v.astimezone(datetime.timezone.utc).replace(tzinfo=None)
    return np.datetime64((v - _EPOCH) // datetime.timedelta(microseconds=1), "us")


def _from_lists(items: np.ndarray, missing: np.ndarray, what: str, type: Optional[Tuple[str, ...]]) -> Column:
    lists = [v for v, gone in zip(items, missing) if not gone]
    if any(isinstance(v, (np.ndarray, Enum, Ref)) and v.ndim != 1 for v in lists):
        raise MoxiError(f"{what}: a list must be a vector")
    lengths = np.zeros(len(items) + 1, dtype=np.uint64)
    lengths[1:][~missing] = [len(v) for v in lists]
    child = _join(lists, what, type[1:] if type and len(type) > 1 and type[0] == "list" else None)
    return Column("list", np.cumsum(lengths, dtype=np.uint64), missing if missing.any() else None, child=child)


def _join(lists: List[Any], what: str, type: Optional[Tuple[str, ...]]) -> Column:
    """The elements of the lists, end to end."""
    what = what + ", in its lists"
    for cls in (Enum, Ref):
        if any(isinstance(v, cls) for v in lists):
            first = next(v for v in lists if isinstance(v, cls))
            part = "codes" if cls is Enum else "index"
            if cls is Enum:
                same = all(isinstance(v, Enum) and v.levels == first.levels and v.ordered == first.ordered for v in lists)
            else:
                same = all(isinstance(v, Ref) and v.axis == first.axis for v in lists)
            if not same:
                raise MoxiError(f"{what}: all must have the same " + ("levels" if cls is Enum else "axis"))
            joined = np.ma.concatenate([getattr(v, part) for v in lists])
            data, missing = split_mask(joined)
            joined = with_mask(data, missing)
            return _column(Enum(joined, first.levels, first.ordered) if cls is Enum else Ref(joined, first.axis), what, type)
    typed = [v for v in lists if isinstance(v, np.ndarray) and v.dtype.kind != "O"]
    others = [v for v in lists if not (isinstance(v, np.ndarray) and v.dtype.kind != "O")]
    if typed and not any(len(v) for v in others):
        # Lists without elements have no type, unless nothing else has one.
        groups = {"number" if v.dtype.kind in "iuf" else v.dtype.kind for v in typed if len(v)}
        if len(groups) > 1:
            raise MoxiError(f"{what}: all elements must have the same type")
        used = [v for v in typed if len(v)] or typed[:1]
        if any(isinstance(v, np.ma.MaskedArray) for v in used):
            return _column(np.ma.concatenate(used), what, type)
        return _column(np.concatenate(used), what, type)
    elements: List[Any] = []
    for v in lists:
        if isinstance(v, np.ma.MaskedArray):
            elements.extend(None if gone else x for x, gone in zip(v.data, np.ma.getmaskarray(v)))
        else:
            elements.extend(v)
    return _from_objects(object_array(elements), what, type, False)


def _all_missing(n: int, missing: Optional[np.ndarray], type: Optional[Tuple[str, ...]]) -> Column:
    """A column without a single value. Only the wish tells its type."""
    name = type[0] if type else "string"
    if name == "list":
        return Column("list", np.zeros(n + 1, dtype=np.uint64), missing, child=_all_missing(0, None, type[1:]))
    if name == "date":
        return Column("int32", np.zeros(n, dtype=np.int32), missing, "date")
    if name == "datetime":
        return Column("int64", np.zeros(n, dtype=np.int64), missing, "datetime")
    if name == "string":
        return Column("string", [None] * n, None)
    return Column("uint8" if name == "integer" else name, np.zeros(n, dtype="uint8" if name == "integer" else name), missing)


def _with_type(c: Column, type: Tuple[str, ...]) -> Column:
    """The column with the type that was wished for, if that can hold it."""
    name = type[0]
    if c.type == "list":
        if name == "list" and len(type) > 1:
            c.child = _with_type(c.child, type[1:])
        return c
    if c.type == "string" or c.logical in ("enum", "ref"):
        return c
    if c.logical == "date":
        if name == "datetime":
            return Column("int64", c.data.astype(np.int64) * 86400000000, c.missing, "datetime")
        return c
    if c.logical == "datetime":
        days = c.data // 86400000000
        if name == "date" and np.all(days * 86400000000 == c.data) and fits(days, "int32"):
            return Column("int32", days.astype(np.int32), c.missing, "date")
        return c
    if name == "integer" and fits(c.present(), name):
        c.data = to_integers(c.data if c.missing is None else np.where(c.missing, np.zeros((), c.data.dtype), c.data))
        c.type = c.data.dtype.name
    elif name in FLOAT_TYPES and fits(c.present(), name):
        c.data = cast(c.data, name)
        c.type = name
    return c


# ---- columns to the file ---------------------------------------------------------


def bitmap(flags: np.ndarray) -> np.ndarray:
    return np.packbits(flags, bitorder="little")


def add_array(writer, type: str, data: np.ndarray, missing: Optional[np.ndarray] = None, logical: str = "none",
              child: int = NONE, param: int = 0, ordered: bool = False, length: Optional[int] = None) -> int:
    """Adds an array of numbers, or of offsets for a list."""
    if length is None:
        length = len(data)
    if type == "bool":
        data = bitmap(data)
    else:
        data = np.require(data, np.uint64 if type == "list" else np.dtype(type), ["C", "A"])
    valid = None if missing is None or not missing.any() else bitmap(~missing)
    return writer.add_array(TYPE_CODES[type], LOGICAL_CODES[logical], int(ordered), child, param, length, valid, data, None)


def add_strings(writer, strings: Sequence[Optional[str]], what: str) -> int:
    try:
        return writer.add_strings(strings)
    except UnicodeEncodeError:
        raise MoxiError(f"{what}: a string holds a lone surrogate, which is not valid text") from None
    except MoxiError as e:
        raise MoxiError(f"{what}: {e}") from None


def add_column(writer, c: Column, axes: Sequence[str], what: str) -> int:
    """Adds a column to the file and returns the number of its array. ``axes``
    are the names of the axes in the file."""
    if c.type == "string":
        return add_strings(writer, c.data, what)
    child, param = NONE, 0
    if c.child is not None:
        child = add_column(writer, c.child, axes, what)
    if c.logical == "ref":
        if c.axis not in axes:
            raise MoxiError(f"{what}: it refers to an axis '{c.axis}' that does not exist")
        param = list(axes).index(c.axis)
    try:
        return add_array(writer, c.type, c.data, c.missing, c.logical, child, param, c.ordered, len(c))
    except MoxiError as e:
        raise MoxiError(f"{what}: {e}") from None


# ---- reading ------------------------------------------------------------------------


def type_of(file, number: int) -> str:
    """The type of an array in the words of FieldInfo.type."""
    type, logical, _, _, _, _, _ = file.array_info(number)
    name = LOGICAL_NAMES[logical]
    if name != "none":
        return "string" if name == "enum" else "integer" if name == "ref" else name
    return "integer" if TYPE_NAMES[type] in INTEGER_TYPES else TYPE_NAMES[type]


def from_buffer(buffer, dtype) -> np.ndarray:
    dtype = np.dtype(dtype)
    if memoryview(buffer).nbytes == 0:
        return np.empty(0, dtype=dtype)
    return np.frombuffer(buffer, dtype=dtype)


def read_numbers(file, number: int) -> Tuple[np.ndarray, Optional[np.ndarray]]:
    """An array of numbers or offsets as it is in the file, and which elements
    are missing."""
    type, _, _, _, _, length, validity, data, _ = file.array(number)
    missing = None
    if validity is not None:
        missing = np.unpackbits(from_buffer(validity, np.uint8), count=length, bitorder="little") == 0
        if not missing.any():
            missing = None
    if type == TYPE_CODES["bool"]:
        return np.unpackbits(from_buffer(data, np.uint8), count=length, bitorder="little").view(bool), missing
    return from_buffer(data, np.uint64 if type == TYPE_CODES["list"] else TYPE_NAMES[type]), missing


def read_strings(file, number: int) -> np.ndarray:
    return object_array(file.strings(number))


def read_vector(file, number: int, axes: Sequence[str], float32: bool = False) -> Any:
    """An array of the file as a NumPy array, Enum or Ref. See host_type() for
    ``float32``."""
    type, logical, flags, child, param, _, _ = file.array_info(number)
    if type == TYPE_CODES["string"]:
        return read_strings(file, number)
    data, missing = read_numbers(file, number)
    name = LOGICAL_NAMES[logical]
    if name == "enum":
        return Enum(with_mask(data, missing), list(file.strings(child)), bool(flags & 1))
    if name == "ref":
        return Ref(with_mask(data, missing), axes[param])
    if name in ("date", "datetime"):
        out = data.astype(np.int64).view(DAY if name == "date" else MICROSECOND)
        if missing is not None:
            out[missing] = np.datetime64("NaT", "D" if name == "date" else "us")
        return out
    if type != TYPE_CODES["list"]:
        return with_mask(host_type(data, float32), missing)
    elements = read_vector(file, child, axes, float32)
    ends = [int(v) for v in data]
    out = np.empty(len(ends) - 1, dtype=object)
    for i in range(len(out)):
        if missing is None or not missing[i]:
            part = elements[ends[i]:ends[i + 1]]
            if isinstance(part, np.ma.MaskedArray):
                part = with_mask(part.data, np.ma.getmaskarray(part))
            out[i] = part
    return out


def to_pandas(pd, v: Any) -> Any:
    """A vector from read_vector() as a column for a DataFrame."""
    if isinstance(v, Enum):
        data, missing = split_mask(v.codes)
        codes = data.astype(np.int64)
        if missing is not None:
            codes[missing] = -1
        return pd.Categorical.from_codes(codes, categories=v.levels, ordered=v.ordered)
    if isinstance(v, Ref):
        v = v.index
    data, missing = split_mask(v)
    kind = data.dtype.kind
    if kind == "O":
        is_text = all(x is None or isinstance(x, str) for x in data)
        return data if is_text else pd.Series(data, dtype=object).array
    if kind == "M":
        return data
    if kind == "f":
        nan = np.isnan(data)
        if missing is not None:
            nan = nan & ~missing
        if nan.any():  # a NaN that is a value: only the nullable type can tell it from a missing one
            return pd.arrays.FloatingArray(data, np.zeros(len(data), dtype=bool) if missing is None else missing)
        if missing is not None:
            data = data.copy()
            data[missing] = np.nan
        return data
    if missing is None:
        return data
    return pd.arrays.BooleanArray(data, missing) if kind == "b" else pd.arrays.IntegerArray(data, missing)


def table_columns(fields: Any, n: int, what: str) -> List[Tuple[str, Any]]:
    """The columns of a DataFrame or of a dict of vectors."""
    pd = pandas_or_none()
    if pd is not None and isinstance(fields, pd.DataFrame):
        columns = [(name, fields.iloc[:, i]) for i, name in enumerate(fields.columns)]
    elif isinstance(fields, dict):
        columns = list(fields.items())
    else:
        raise MoxiError(f"{what}: the fields must be a DataFrame or a dict of vectors")
    names = [name for name, _ in columns]
    if not all(isinstance(name, str) and name for name in names):
        raise MoxiError(f"{what}: the names of fields must be strings and not empty")
    if len(set(names)) != len(names):
        raise MoxiError(f"{what}: two fields have the same name: {quoted(sorted(names))}")
    for name, v in columns:
        if not hasattr(v, "__len__") or isinstance(v, (str, bytes)):
            raise MoxiError(f"{what}, field '{name}': expected a vector")
        if len(v) != n:
            raise MoxiError(f"{what}, field '{name}': it has {len(v)} elements, not {n}")
    return columns
