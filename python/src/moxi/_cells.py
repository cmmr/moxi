"""The cells of a matrix: from any kind of matrix to the library, and back."""

from __future__ import annotations

import sys
from dataclasses import dataclass
from typing import Any, Optional, Tuple

import numpy as np

from ._columns import _from_pandas, cast, fits, from_bitmap, from_buffer, in_memory, native, pandas_or_none, to_integers
from ._core import MoxiError, UsageError
from ._types import CELL_TYPES, CSR, FLOAT_TYPES, TYPE_CODES, TYPE_NAMES, split_mask, with_mask


@dataclass
class Cells:
    """The values of a matrix: a 2-D array, or compressed rows."""

    shape: Tuple[int, int]
    data: np.ndarray                      # 2-D, or one element per stored cell
    missing: Optional[np.ndarray]         # of the same shape
    indices: Optional[np.ndarray] = None  # None for a 2-D array
    indptr: Optional[np.ndarray] = None

    @property
    def is_sparse(self) -> bool:
        return self.indptr is not None

    def present(self) -> np.ndarray:
        return self.data if self.missing is None else self.data[~self.missing]

    def rows(self) -> np.ndarray:
        return np.repeat(np.arange(self.shape[0]), np.diff(self.indptr))


def transposed(c: Cells) -> Cells:
    """The same cells with the columns as rows."""
    shape = (c.shape[1], c.shape[0])
    if not c.is_sparse:
        return Cells(shape, c.data.T, None if c.missing is None else c.missing.T)
    order = np.argsort(c.indices, kind="stable")
    counts = np.bincount(c.indices, minlength=shape[0])
    return Cells(shape, c.data[order], None if c.missing is None else c.missing[order], c.rows()[order].astype(c.indices.dtype),
                 np.concatenate([[0], np.cumsum(counts)]).astype(c.indptr.dtype))


# ---- from any matrix ------------------------------------------------------------


def is_scipy(values: Any) -> bool:
    module = sys.modules.get("scipy.sparse")
    return module is not None and module.issparse(values)


def to_cells(values: Any, what: str) -> Cells:
    pd = pandas_or_none()
    if pd is not None and isinstance(values, pd.DataFrame):
        return _from_frame(pd, values, what)
    if is_scipy(values):
        if len(values.shape) != 2:
            raise UsageError(f"{what}: the values must have two dimensions")
        m = values.tocsr()
        if not m.has_canonical_format:
            m = m.copy()
            m.sum_duplicates()
        values = CSR(m.data, m.indices, m.indptr, m.shape)
    if isinstance(values, CSR):
        try:
            values.check()
        except MoxiError as e:
            raise UsageError(f"{what}: {e}") from None
        data, missing = split_mask(values.data)
        # the library takes both of one integer type
        index = np.int32 if values.indices.dtype == values.indptr.dtype == np.int32 else np.int64
        return Cells(values.shape, _numeric(data, what), missing, values.indices.astype(index, copy=False),
                     values.indptr.astype(index, copy=False))
    if not isinstance(values, np.ndarray):
        try:
            values = np.asarray(values)
        except ValueError as e:
            raise UsageError(f"{what}: the values are not a matrix: {e}") from None
    if values.ndim != 2:
        raise UsageError(f"{what}: the values must have two dimensions, not {values.ndim}")
    data, missing = split_mask(values)
    return Cells(data.shape, _numeric(data, what), missing)


def _numeric(a: np.ndarray, what: str) -> np.ndarray:
    if a.dtype == np.float16:
        a = a.astype(np.float32)
    elif a.dtype.kind == "f" and a.dtype.itemsize == 8:
        a = a.astype(np.float64, copy=False)
    a = native(a)
    if a.dtype.name not in CELL_TYPES:
        raise UsageError(f"{what}: the values must be numbers or booleans, not {a.dtype}")
    return a


def _from_frame(pd, frame: Any, what: str) -> Cells:
    columns = []
    for i in range(frame.shape[1]):
        c = _from_pandas(pd, frame.iloc[:, i], f"{what}, column '{frame.columns[i]}'", None)
        if c.logical != "none" or c.type not in CELL_TYPES:
            raise UsageError(f"{what}: column '{frame.columns[i]}' does not hold numbers")
        columns.append(c)
    if not columns:
        return Cells(frame.shape, np.zeros(frame.shape), None)
    if len({c.type == "bool" for c in columns}) > 1:
        raise UsageError(f"{what}: numbers and booleans cannot be mixed")
    dtype = np.result_type(*(c.data.dtype for c in columns))
    if dtype.kind == "f" and not all(fits(c.present(), dtype.name) for c in columns):
        raise UsageError(f"{what}: no number type holds the values of all columns")
    data = np.empty(frame.shape, dtype=dtype)
    missing = np.zeros(frame.shape, dtype=bool)
    for i, c in enumerate(columns):
        data[:, i] = c.data
        if c.missing is not None:
            missing[:, i] = c.missing
    return Cells(data.shape, data, missing if missing.any() else None)


def to_values(c: Cells) -> Any:
    """The cells as Matrix.values holds them."""
    data = with_mask(c.data, c.missing)
    if not c.is_sparse:
        return data
    csr = CSR(data, c.indices, c.indptr, c.shape)
    return csr if c.missing is not None or not has_scipy() else csr.to_scipy()


def has_scipy() -> bool:
    try:
        import scipy.sparse  # noqa: F401
    except ImportError:
        return False
    return True


def with_type(c: Cells, type: str) -> Cells:
    """The cells as "integer", "float32" or "float64", which can hold them."""
    data = c.data if c.missing is None else np.where(c.missing, np.zeros((), c.data.dtype), c.data)
    data = to_integers(data) if type == "integer" else cast(data, type)
    return Cells(c.shape, data, c.missing, c.indices, c.indptr)


def is_symmetric(c: Cells, implicit: str = "zero") -> bool:
    if c.shape[0] != c.shape[1]:
        return False
    if not c.is_sparse:
        if c.missing is not None:
            if not np.array_equal(c.missing, c.missing.T):
                return False
            data = np.where(c.missing, np.zeros((), c.data.dtype), c.data)
        else:
            data = c.data
        same = data == data.T
        if data.dtype.kind == "f":
            same |= np.isnan(data) & np.isnan(data.T)
        return bool(same.all())
    rows, cols, data = c.rows(), c.indices, c.data
    missing = np.zeros(len(data), dtype=bool) if c.missing is None else c.missing
    keep = ~missing if implicit == "missing" else missing | (data != 0)
    rows, cols, data, missing = rows[keep], cols[keep], data[keep], missing[keep]
    turned = np.lexsort((rows, cols))
    if not (np.array_equal(rows, cols[turned]) and np.array_equal(cols, rows[turned])
            and np.array_equal(missing, missing[turned])):
        return False
    a, b = data[~missing], data[turned][~missing]
    same = a == b
    if data.dtype.kind == "f":
        same |= np.isnan(a) & np.isnan(b)
    return bool(same.all())


def to_float32(c: Cells, what: str) -> Cells:
    """The cells rounded to float32."""
    with np.errstate(over="ignore"):
        data = c.data.astype(np.float32)
    present = c.present()
    if np.any(np.isfinite(present) & ~np.isfinite(data if c.missing is None else data[~c.missing])):
        raise UsageError(f"{what}: a value is too large for float32")
    return Cells(c.shape, data, c.missing, c.indices, c.indptr)


# ---- to the file and back ----------------------------------------------------------


def write_cells(writer, name: str, axes: Tuple[int, int], maps: Tuple[int, int], symmetric: bool, implicit: str,
                c: Cells) -> int:
    """Hands the cells to the library, which chooses the type, the layout and
    the chunks. Returns the number of the matrix."""
    data, missing, by_column = c.data, c.missing, False
    if data.ndim == 2 and data.flags.f_contiguous and not data.flags.c_contiguous:
        # its memory is that of the transposed array, row by row
        data, missing, by_column = data.T, None if missing is None else missing.T, True
    numbers = in_memory(data, missing)
    offsets = indices = None
    index = 0
    if c.is_sparse:
        offsets, indices = np.ascontiguousarray(c.indptr), np.ascontiguousarray(c.indices)
        index = TYPE_CODES[offsets.dtype.name]
    return writer.add_matrix(name, *axes, *maps, *c.shape, symmetric, implicit == "missing", *numbers, by_column, offsets, indices, index)


def read_cells(file, number: int, record: tuple, first: int, n_rows: int, sparse: bool, float32: bool = False) -> Any:
    """Some rows of a matrix as an array or, if the file has it as sparse and that
    is wanted, as compressed rows. Integers come as int64, or as uint64 if one is
    too large for that, and floats as float64 unless float32 is to stay."""
    n_cols, elem_type, stored_sparse = record
    elem = TYPE_NAMES[elem_type]
    if elem in ("bool", "uint64"):
        want = 0
    else:
        want = TYPE_CODES["int64" if elem not in FLOAT_TYPES else elem if float32 else "float64"]
    is_sparse = sparse and stored_sparse
    type, *parts = (file.sparse if is_sparse else file.dense)(number, first, n_rows, want)
    data = from_buffer(parts[-2], "bool" if elem == "bool" else TYPE_NAMES[type])
    missing = from_bitmap(parts[-1], len(data))
    if elem == "uint64":
        data = to_integers(data)
    if not is_sparse:
        shape = (n_rows, n_cols)
        return with_mask(data.reshape(shape), None if missing is None else missing.reshape(shape))
    indptr, indices = from_buffer(parts[0], np.uint64), from_buffer(parts[1], np.uint32)
    index = np.int32 if max(n_rows, n_cols, len(data)) <= np.iinfo(np.int32).max else np.int64
    return to_values(Cells((n_rows, n_cols), data, missing, indices.astype(index), indptr.astype(index)))


def expand(values: Any, implicit: str) -> np.ndarray:
    """Compressed rows as an ordinary array, or a masked one if cells are missing."""
    c = to_cells(values, "the matrix")
    full = CSR(with_mask(c.data, c.missing), c.indices, c.indptr, c.shape).toarray()
    if implicit != "missing":
        return full
    data, missing = split_mask(full)
    unknown = np.ones(c.shape, dtype=bool)
    unknown[c.rows(), c.indices] = False
    return with_mask(data, unknown if missing is None else unknown | missing)


def take_rows(values: Any, rows: np.ndarray) -> Any:
    """Rows of what read_cells() returns, in any order."""
    if not isinstance(values, CSR):
        return values[rows]
    count = np.diff(values.indptr)[rows]
    indptr = np.concatenate([[0], np.cumsum(count)]).astype(values.indptr.dtype)
    at = np.repeat(values.indptr[rows] - indptr[:-1], count) + np.arange(indptr[-1])
    return CSR(values.data[at], values.indices[at], indptr, (len(rows), values.shape[1]))
