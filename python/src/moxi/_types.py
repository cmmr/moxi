"""Codes of the format, and the containers for what NumPy has no type for."""

from __future__ import annotations

from typing import Any, List, Optional, Sequence, Tuple

import numpy as np

from ._core import UsageError

NONE = 0xFFFFFFFF  # "no such object" in a record

# Codes of the format (spec F7.2, F7.4, F8.1, F9.2).
TYPE_CODES = {
    "bool": 1, "int8": 2, "int16": 3, "int32": 4, "int64": 5, "uint8": 6, "uint16": 7,
    "uint32": 8, "uint64": 9, "float32": 10, "float64": 11, "string": 12, "list": 13,
}
TYPE_NAMES = {code: name for name, code in TYPE_CODES.items()}
# What the library can be asked to store numbers as: the kind that they have, or a
# type, or integers of the narrowest type.
STORE_CODES = {"": 0, "integer": 64, **TYPE_CODES}
LOGICAL_CODES = {"none": 0, "enum": 1, "date": 2, "datetime": 3, "ref": 4}
LOGICAL_NAMES = {code: name for name, code in LOGICAL_CODES.items()}
OWNER_CODES = {
    "file": 0, "axis": 1, "field": 2, "matrix": 3, "tree": 4, "hierarchy": 5,
    "matrix_rows": 6, "matrix_cols": 7, "history": 8,
}
OWNER_NAMES = {code: name for name, code in OWNER_CODES.items()}
IMPLICIT = ("zero", "missing")  # what the cells are that compressed rows do not store

INTEGER_TYPES = ("int8", "int16", "int32", "int64", "uint8", "uint16", "uint32", "uint64")
FLOAT_TYPES = ("float32", "float64")
CELL_TYPES = ("bool",) + INTEGER_TYPES + FLOAT_TYPES
CODE_TYPES = ("uint8", "uint16", "uint32")  # for the codes of an enum


def quoted(names) -> str:
    return ", ".join(f"'{n}'" for n in names)


def object_array(items: Sequence[Any]) -> np.ndarray:
    """A 1-D object array of the items, whatever they are."""
    out = np.empty(len(items), dtype=object)
    for i, item in enumerate(items):
        out[i] = item
    return out


def with_mask(data: np.ndarray, missing: Optional[np.ndarray]) -> np.ndarray:
    """A masked array if anything is missing, otherwise data itself."""
    if missing is None or not missing.any():
        return data
    return np.ma.MaskedArray(data, mask=missing)


def split_mask(a: np.ndarray) -> Tuple[np.ndarray, Optional[np.ndarray]]:
    """The data of an array, and which elements are missing (None: none are)."""
    if not isinstance(a, np.ma.MaskedArray):
        return np.asarray(a), None
    mask = np.ma.getmaskarray(a)
    return np.asarray(a.data), (np.array(mask) if mask.any() else None)


def _numbers(values: Any, what: str) -> Tuple[np.ndarray, Optional[np.ndarray]]:
    """Codes or entry numbers as unsigned integers. Negative means missing."""
    a = values if isinstance(values, np.ndarray) else np.asarray(values)
    if a.size == 0 and a.dtype.kind == "f":
        a = a.astype(np.uint8)
    data, missing = split_mask(a)
    if data.dtype.kind not in "iu" or data.ndim > 1:
        raise UsageError(f"{what} must be a vector of integers")
    if data.dtype.kind == "i":
        negative = data < 0
        if missing is not None:
            negative = negative | missing
        missing = negative if negative.any() else None
        data = np.where(negative, 0, data).astype(np.uint64)
    elif missing is not None:
        data = np.where(missing, np.zeros((), data.dtype), data)
    return data, missing


class Enum:
    """Strings from a fixed set of levels: what pandas calls a Categorical.

    ``codes`` are positions in ``levels``, as unsigned integers; it is a masked
    array if elements are missing. In the constructor, negative codes mean
    missing. Levels that no element uses are kept.
    """

    __hash__ = None

    def __init__(self, codes: Any, levels: Sequence[str], ordered: bool = False):
        self.levels: List[str] = [str(v) if isinstance(v, str) else v for v in levels]
        if not all(isinstance(v, str) for v in self.levels):
            raise UsageError("the levels of an enum must be strings")
        if len(set(self.levels)) != len(self.levels):
            raise UsageError("the levels of an enum must be unique")
        data, missing = _numbers(codes, "the codes of an enum")
        if data.size > 0 and int(data.max()) >= len(self.levels) and not (missing is not None and missing.all()):
            raise UsageError("a code of an enum is not below the number of levels")
        if data.dtype.name not in CODE_TYPES:
            data = data.astype(code_type(len(self.levels)))
        self.codes = with_mask(data, missing)
        self.ordered = bool(ordered)

    @classmethod
    def from_strings(cls, values: Sequence[Optional[str]], levels: Optional[Sequence[str]] = None,
                     ordered: bool = False) -> "Enum":
        """Makes an enum from strings, with None for missing ones. Without
        ``levels``, these are the distinct strings in sorted order."""
        if levels is None:
            levels = sorted({v for v in values if v is not None})
        number = {v: i for i, v in enumerate(levels)}
        try:
            codes = [-1 if v is None else number[v] for v in values]
        except KeyError as e:
            raise UsageError(f"{e.args[0]!r} is not a level of the enum") from None
        return cls(np.array(codes, dtype=np.int64), levels, ordered)

    @property
    def ndim(self) -> int:
        return self.codes.ndim

    def to_numpy(self) -> np.ndarray:
        """The strings as an object array, with None for missing ones."""
        data, missing = split_mask(self.codes)
        out = np.empty(data.shape, dtype=object)
        if data.size > 0 and self.levels:
            out[...] = object_array(self.levels)[np.where(missing, 0, data) if missing is not None else data]
        if missing is not None:
            out[missing] = None
        return out

    def __array__(self, dtype=None, copy=None) -> np.ndarray:
        out = self.to_numpy()
        return out if dtype is None else out.astype(dtype)

    def __len__(self) -> int:
        return len(self.codes)

    def __getitem__(self, item):
        if isinstance(item, (int, np.integer)):
            code = self.codes[item]
            return None if code is np.ma.masked else self.levels[code]
        return Enum(self.codes[item], self.levels, self.ordered)

    def __iter__(self):
        return iter(self.to_numpy())

    def __eq__(self, other) -> bool:
        """Is the other one the same enum as a whole?"""
        return (isinstance(other, Enum) and self.levels == other.levels and self.ordered == other.ordered
                and _same(self.codes, other.codes))

    def __repr__(self) -> str:
        levels = (" < " if self.ordered else ", ").join(map(repr, self.levels[:10]))
        more = ", ..." if len(self.levels) > 10 else ""
        return f"Enum({_short(self.to_numpy())}, levels: {levels}{more})"


SAMPLES = "samples"  # the name of the first axis of every file
_LOWER = {c: c + 32 for c in range(ord("A"), ord("Z") + 1)}


def fold(name: str) -> str:
    """A name as it is compared with others: without the case of ASCII letters (spec D2.1)."""
    return name.translate(_LOWER)


def axis_name(name: Any) -> Any:
    """What the caller means by the name of an axis: ``sample`` and ``samples``, in any letter
    case, are the samples. Any other name is itself."""
    return SAMPLES if isinstance(name, str) and fold(name) in ("sample", SAMPLES) else name


class Ref:
    """Entries of an axis.

    ``index`` holds their positions on the axis, counted from 0, as uint32; it
    is a masked array if elements are missing. ``axis`` is the name of the axis.
    In the constructor, negative positions mean missing.
    """

    __hash__ = None

    def __init__(self, index: Any, axis: str):
        data, missing = _numbers(index, "the entries of a ref")
        if data.size > 0 and int(data.max()) >= NONE:
            raise UsageError("an entry of a ref is beyond the end of any axis")
        data = data.astype(np.uint32)
        self.index = with_mask(data, missing)
        self.axis = axis_name(axis)

    @property
    def ndim(self) -> int:
        return self.index.ndim

    def __len__(self) -> int:
        return len(self.index)

    def __getitem__(self, item):
        if isinstance(item, (int, np.integer)):
            number = self.index[item]
            return None if number is np.ma.masked else int(number)
        return Ref(self.index[item], self.axis)

    def __iter__(self):
        return (self[i] for i in range(len(self)))

    def __eq__(self, other) -> bool:
        """Is the other one the same as a whole?"""
        return isinstance(other, Ref) and self.axis == other.axis and _same(self.index, other.index)

    def __repr__(self) -> str:
        return f"Ref({_short(self.index)}, axis={self.axis!r})"


class CSR:
    """A sparse matrix in compressed rows, for what SciPy cannot hold.

    It has the attributes of a SciPy ``csr_array`` - ``data``, ``indices``,
    ``indptr`` and ``shape`` - but ``data`` can be a masked array, which marks
    missing cells. Cells that are not stored are zero, unless the ``Matrix`` that
    it belongs to says that they are missing (``Matrix.implicit``). Within a row
    the column numbers increase.
    """

    def __init__(self, data: Any, indices: Any, indptr: Any, shape: Tuple[int, int]):
        self.data = data if isinstance(data, np.ndarray) else np.asarray(data)
        self.indices = np.asarray(indices)
        self.indptr = np.asarray(indptr)
        self.shape = (int(shape[0]), int(shape[1]))

    @property
    def nnz(self) -> int:
        return len(self.data)

    @property
    def dtype(self) -> np.dtype:
        return self.data.dtype

    def check(self) -> None:
        """Raises MoxiError if the parts do not make a matrix."""
        n = len(self.data)
        rows, cols = self.shape
        ptr, idx = self.indptr, self.indices
        ok = (self.data.ndim == 1 and ptr.shape == (rows + 1,) and idx.shape == (n,)
              and ptr.dtype.kind in "iu" and (n == 0 or idx.dtype.kind in "iu")
              and int(ptr[0]) == 0 and int(ptr[-1]) == n and bool(np.all(ptr[1:] >= ptr[:-1])))
        if ok and n > 0:
            ok = int(idx.min()) >= 0 and int(idx.max()) < cols
            step = idx[1:] > idx[:-1]
            starts = ptr[1:-1]
            step[starts[(starts > 0) & (starts < n)].astype(np.int64) - 1] = True  # a new row starts
            ok = ok and bool(step.all())
        if not ok:
            raise UsageError("invalid sparse matrix: indptr, indices, data and shape do not fit together")

    def rows(self) -> np.ndarray:
        """The row number of every stored cell."""
        return np.repeat(np.arange(self.shape[0]), np.diff(self.indptr.astype(np.int64)))

    def toarray(self) -> np.ndarray:
        """The matrix as an ordinary array, or a masked one."""
        self.check()
        data, missing = split_mask(self.data)
        at = (self.rows(), self.indices)
        out = np.zeros(self.shape, dtype=data.dtype)
        out[at] = data
        if missing is None:
            return out
        mask = np.zeros(self.shape, dtype=bool)
        mask[at] = missing
        return np.ma.MaskedArray(out, mask=mask)

    def to_scipy(self, missing: Any = np.nan):
        """The matrix as a SciPy ``csr_array``, with ``missing`` in place of
        missing cells. NaN makes integers floats."""
        from scipy.sparse import csr_array

        data = self.data
        if isinstance(data, np.ma.MaskedArray):
            dtype = np.result_type(data.dtype, np.min_scalar_type(missing))
            data = data.astype(dtype).filled(missing)
        return csr_array((data, self.indices, self.indptr), shape=self.shape)

    def __repr__(self) -> str:
        n = int(np.ma.getmaskarray(self.data).sum())
        return f"<CSR {self.shape[0]} x {self.shape[1]}, {self.dtype}, {self.nnz} stored cells, {n} of them missing>"


def code_type(n_levels: int) -> str:
    """The narrowest type for codes into this many levels."""
    return "uint8" if n_levels <= 256 else "uint16" if n_levels <= 65536 else "uint32"


def _same(a: np.ndarray, b: np.ndarray) -> bool:
    x, xm = split_mask(a)
    y, ym = split_mask(b)
    if x.shape != y.shape or (xm is None) != (ym is None):
        return False
    if xm is None:
        return bool(np.array_equal(x, y))
    return bool(np.array_equal(xm, ym) and np.array_equal(x[~xm], y[~ym]))


def _short(a: np.ndarray) -> str:
    with np.printoptions(threshold=10, edgeitems=3):
        return np.array2string(a, separator=", ").replace("\n", "")
