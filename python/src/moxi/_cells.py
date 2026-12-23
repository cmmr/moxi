"""The cells of a matrix: from any kind of matrix to chunks, and back."""

from __future__ import annotations

import sys
from dataclasses import dataclass
from typing import Any, Iterator, List, Optional, Tuple

import numpy as np

from ._columns import (
    _from_pandas, add_array, cast, fits, has_negative_zero, native, pandas_or_none, read_numbers)
from ._core import MoxiError
from ._types import CELL_TYPES, CSR, DENSE, FLOAT_TYPES, NONE, SPARSE, TYPE_NAMES, split_mask, with_mask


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
            raise MoxiError(f"{what}: the values must have two dimensions")
        m = values.tocsr()
        if not m.has_canonical_format:
            m = m.copy()
            m.sum_duplicates()
        values = CSR(m.data, m.indices, m.indptr, m.shape)
    if isinstance(values, CSR):
        try:
            values.check()
        except MoxiError as e:
            raise MoxiError(f"{what}: {e}") from None
        data, missing = split_mask(values.data)
        return Cells(values.shape, _numeric(data, what), missing, values.indices.astype(np.int64),
                     values.indptr.astype(np.int64))
    if not isinstance(values, np.ndarray):
        try:
            values = np.asarray(values)
        except ValueError as e:
            raise MoxiError(f"{what}: the values are not a matrix: {e}") from None
    if values.ndim != 2:
        raise MoxiError(f"{what}: the values must have two dimensions, not {values.ndim}")
    data, missing = split_mask(values)
    return Cells(data.shape, _numeric(data, what), missing)


def _numeric(a: np.ndarray, what: str) -> np.ndarray:
    if a.dtype == np.float16:
        a = a.astype(np.float32)
    elif a.dtype.kind == "f" and a.dtype.itemsize == 8:
        a = a.astype(np.float64, copy=False)
    a = native(a)
    if a.dtype.name not in CELL_TYPES:
        raise MoxiError(f"{what}: the values must be numbers or booleans, not {a.dtype}")
    return a


def _from_frame(pd, frame: Any, what: str) -> Cells:
    columns = []
    for i in range(frame.shape[1]):
        c = _from_pandas(pd, frame.iloc[:, i], f"{what}, column '{frame.columns[i]}'", None)
        if c.logical != "none" or c.type not in CELL_TYPES:
            raise MoxiError(f"{what}: column '{frame.columns[i]}' does not hold numbers")
        columns.append(c)
    if not columns:
        return Cells(frame.shape, np.zeros(frame.shape), None)
    if len({c.type == "bool" for c in columns}) > 1:
        raise MoxiError(f"{what}: numbers and booleans cannot be mixed")
    dtype = np.result_type(*(c.data.dtype for c in columns))
    if not all(fits(c.present(), dtype.name) for c in columns):
        raise MoxiError(f"{what}: no number type holds the values of all columns")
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
    """The cells with a type that can hold them."""
    data = c.data
    if data.dtype.name != type:
        if c.missing is not None:
            data = np.where(c.missing, np.zeros((), data.dtype), data)
        data = cast(data, type)
    return Cells(c.shape, data, c.missing, c.indices, c.indptr)


def is_symmetric(c: Cells) -> bool:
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
    keep = missing | (data != 0)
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
        raise MoxiError(f"{what}: a value is too large for float32")
    return Cells(c.shape, data, c.missing, c.indices, c.indptr)


def choose_type(c: Cells) -> str:
    """The stored type by the rules of spec 10.2: the narrowest integer type
    for whole numbers, otherwise the float type at hand."""
    name = c.data.dtype.name
    if name == "bool":
        return name
    a = c.present()
    if name in FLOAT_TYPES:
        if a.size == 0 or not np.all(np.isfinite(a)) or np.any(a != np.floor(a)) or has_negative_zero(a):
            return name
    lo, hi = (int(a.min()), int(a.max())) if a.size > 0 else (0, 0)
    for t in ("uint8", "uint16", "uint32", "uint64") if lo >= 0 else ("int8", "int16", "int32", "int64"):
        if int(np.iinfo(t).min) <= lo and hi <= int(np.iinfo(t).max):
            return t
    return name


# ---- to the file -------------------------------------------------------------------


def write_cells(writer, c: Cells, type: str, symmetric: bool, chunk_entries: int, begin) -> None:
    """Writes the cells as chunks. ``begin(layout)`` starts the matrix and
    returns its number; the layout follows the rule of spec 10.2."""
    n_rows, n_cols = c.shape
    if c.is_sparse:
        kept = c.data != 0
        if c.missing is not None:
            kept |= c.missing
        rows = c.rows()
        if symmetric:
            kept &= c.indices <= rows
        count = np.bincount(rows[kept], minlength=n_rows).astype(np.int64)
    else:
        kept = c.data != 0
        if c.missing is not None:
            kept |= c.missing
        if symmetric:
            kept &= np.tri(n_rows, dtype=bool)
        count = np.count_nonzero(kept, axis=1).astype(np.int64) if n_cols > 0 else np.zeros(n_rows, dtype=np.int64)

    width = np.dtype(type).itemsize
    n_dense = n_rows * (n_rows + 1) // 2 if symmetric else n_rows * n_cols
    sparse = int(count.sum()) * (width + 4) + 8 * (n_rows + 1) < n_dense * width
    number = begin(SPARSE if sparse else DENSE)
    if not sparse:
        count = np.arange(1, n_rows + 1) if symmetric else np.full(n_rows, n_cols, dtype=np.int64)

    for r0, r1 in _runs(count, chunk_entries):
        indices = offsets = values = NONE
        if sparse:
            if c.is_sparse:
                at = slice(int(c.indptr[r0]), int(c.indptr[r1]))
                keep = kept[at]
                cols = c.indices[at][keep]
            else:
                at = slice(r0, r1)
                keep = kept[at]
                cols = np.nonzero(keep)[1]
            data = c.data[at][keep]
            missing = None if c.missing is None else c.missing[at][keep]
            ends = np.zeros(r1 - r0 + 1, dtype=np.uint64)
            ends[1:] = np.cumsum(count[r0:r1])
        else:
            block, holes = _dense_rows(c, r0, r1)
            keep = np.tri(r1 - r0, n_cols, r0, dtype=bool) if symmetric else np.ones(block.shape, dtype=bool)
            data = block[keep] if symmetric else block.reshape(-1)
            missing = None if holes is None else holes[keep] if symmetric else holes.reshape(-1)
        some_missing = missing is not None and bool(missing.any())
        # Every entry of a sparse bool matrix is true, so its values say
        # nothing unless some are missing (spec 10.3).
        if not (sparse and type == "bool" and not some_missing):
            if some_missing:
                data = np.where(missing, np.zeros((), data.dtype), data)
            values = add_array(writer, type, cast(data, type), missing)
        if sparse:
            indices = add_array(writer, "uint32", cols.astype(np.uint32))
            offsets = add_array(writer, "uint64", ends)
        writer.add_chunk(number, r1 - r0, values, indices, offsets)


def _runs(count: np.ndarray, limit: int) -> Iterator[Tuple[int, int]]:
    """Runs of whole rows with at most ``limit`` entries, but at least one row."""
    ends = np.cumsum(count)
    r0 = 0
    while r0 < len(count):
        before = int(ends[r0 - 1]) if r0 > 0 else 0
        r1 = max(int(np.searchsorted(ends, before + limit, side="right")), r0 + 1)
        yield r0, r1
        r0 = r1


def _dense_rows(c: Cells, r0: int, r1: int) -> Tuple[np.ndarray, Optional[np.ndarray]]:
    if not c.is_sparse:
        return c.data[r0:r1], None if c.missing is None else c.missing[r0:r1]
    at = slice(int(c.indptr[r0]), int(c.indptr[r1]))
    cell = (np.repeat(np.arange(r1 - r0), np.diff(c.indptr[r0:r1 + 1])), c.indices[at])
    block = np.zeros((r1 - r0, c.shape[1]), dtype=c.data.dtype)
    block[cell] = c.data[at]
    if c.missing is None:
        return block, None
    holes = np.zeros(block.shape, dtype=bool)
    holes[cell] = c.missing[at]
    return block, holes


# ---- from the file -----------------------------------------------------------------


def _bad(name: str) -> MoxiError:
    return MoxiError(f"matrix '{name}': the file is not valid: its column numbers or offsets are out of range or out of order")


def _read_sparse_chunk(file, chunk, n_cols: int, symmetric: bool, name: str):
    """The rows, columns, values and missing marks of the cells of a chunk."""
    row_start, row_count, values_no, indices_no, offsets_no = chunk
    ends, _ = read_numbers(file, offsets_no)
    cols, _ = read_numbers(file, indices_no)
    n = len(cols)
    # The library has checked the lengths, but not what is in these arrays
    # unless the file was verified.
    if len(ends) != row_count + 1 or int(ends[0]) != 0 or int(ends[-1]) != n or np.any(ends[1:] < ends[:-1]):
        raise _bad(name)
    rows = np.repeat(np.arange(row_start, row_start + row_count), np.diff(ends).astype(np.int64))
    if n > 0:
        if int(cols.max()) >= n_cols or np.any((cols[1:] <= cols[:-1]) & (rows[1:] == rows[:-1])):
            raise _bad(name)
        if symmetric and np.any(cols > rows):
            raise _bad(name)
    if values_no == NONE:
        return rows, cols, np.ones(n, dtype=bool), None
    data, missing = read_numbers(file, values_no)
    return rows, cols, data, missing


def read_cells(file, name: str, record: tuple, chunks: List[tuple], sparse: bool) -> Any:
    """The values of a matrix as an array, or as compressed rows."""
    n_rows, n_cols, elem_type, layout, symmetric = record
    dtype = np.dtype(TYPE_NAMES[elem_type])
    if layout == SPARSE and sparse:
        return _read_csr(file, name, record, chunks, dtype)
    if n_rows * n_cols * dtype.itemsize > sys.maxsize:
        raise MoxiError(f"matrix '{name}' is too large to hold as an ordinary array; read it with sparse=True")

    if layout == DENSE and not symmetric and len(chunks) == 1:
        data, missing = read_numbers(file, chunks[0][2])
        shape = (n_rows, n_cols)
        return with_mask(data.reshape(shape), None if missing is None else missing.reshape(shape))

    out = np.zeros((n_rows, n_cols), dtype=dtype)
    holes = None
    for chunk in chunks:
        r0, r1 = chunk[0], chunk[0] + chunk[1]
        if layout == DENSE:
            data, missing = read_numbers(file, chunk[2])
            if not symmetric:
                out[r0:r1] = data.reshape(r1 - r0, n_cols)
                if missing is not None:
                    holes = np.zeros(out.shape, dtype=bool) if holes is None else holes
                    holes[r0:r1] = missing.reshape(r1 - r0, n_cols)
                continue
            rows, cols = np.nonzero(np.tri(r1 - r0, n_cols, r0, dtype=bool))
            rows += r0
        else:
            rows, cols, data, missing = _read_sparse_chunk(file, chunk, n_cols, symmetric, name)
        out[rows, cols] = data
        if symmetric:
            out[cols, rows] = data
        if missing is not None:
            holes = np.zeros(out.shape, dtype=bool) if holes is None else holes
            holes[rows, cols] = missing
            if symmetric:
                holes[cols, rows] = missing
    return with_mask(out, holes)


def _read_csr(file, name: str, record: tuple, chunks: List[tuple], dtype: np.dtype) -> Any:
    n_rows, n_cols, _, _, symmetric = record
    parts = [_read_sparse_chunk(file, chunk, n_cols, symmetric, name) for chunk in chunks]
    if parts:
        rows, cols, data = (np.concatenate([p[k] for p in parts]) for k in range(3))
    else:
        rows, cols, data = np.empty(0, np.int64), np.empty(0, np.uint32), np.empty(0, dtype)
    missing = None
    if any(p[3] is not None for p in parts):
        missing = np.concatenate([np.zeros(len(p[2]), dtype=bool) if p[3] is None else p[3] for p in parts])
    cols = cols.astype(np.int64)
    if symmetric:
        mirror = cols < rows
        rows, cols = np.concatenate([rows, cols[mirror]]), np.concatenate([cols, rows[mirror]])
        order = np.lexsort((cols, rows))
        rows, cols = rows[order], cols[order]
        data = np.concatenate([data, data[mirror]])[order]
        if missing is not None:
            missing = np.concatenate([missing, missing[mirror]])[order]
    indptr = np.zeros(n_rows + 1, dtype=np.int64)
    indptr[1:] = np.cumsum(np.bincount(rows, minlength=n_rows))
    if max(n_rows, n_cols, len(cols)) <= np.iinfo(np.int32).max:
        cols, indptr = cols.astype(np.int32), indptr.astype(np.int32)
    return to_values(Cells((n_rows, n_cols), data, missing, cols, indptr))
