"""Reading files."""

from __future__ import annotations

import errno
import os
from contextlib import contextmanager
from typing import Any, Dict, List, Optional, Tuple

import numpy as np

from . import _core
from ._attributes import read_attributes
from ._cells import read_cells, take_rows
from ._columns import read_numbers, read_strings, read_vector, to_pandas, type_of
from ._core import InvalidError, MoxiError, UsageError
from ._dataset import Axis, Dataset, FieldInfo, Hierarchy, Matrix, Tree, pick_matrix
from ._info import AxisInfo, HierarchyInfo, Info, MatrixInfo, TreeInfo
from ._tree import check_parents, from_file_parents
from ._types import IMPLICIT, NONE, OWNER_CODES, TYPE_CODES, TYPE_NAMES, Ref


def read(path: Any, *, verify: bool = True, sparse: bool = False, pandas: Optional[bool] = None,
         float32: bool = False) -> Dataset:
    """Reads a moxi file.

    path:   name of the file.
    verify: check the file before reading it: every rule of the format, and
            the hash that covers all of its bytes (see validate()). False saves
            the time this takes and is for files that were checked before.
    sparse: return the matrices that the file stores as sparse in compressed
            rows, as a SciPy ``csr_array``. Without SciPy, and for a matrix
            with missing cells, it is a ``moxi.CSR``. With False every matrix
            is an ordinary array, a masked one if cells are missing. When
            ``Matrix.implicit`` is ``"missing"``, the cells that compressed rows
            do not store are missing, and SciPy takes them for zeros.
    pandas: return metadata as DataFrames (True) or as dicts of arrays (False).
            The default is a DataFrame if pandas is installed.
    float32: return numbers that the file stores as float32 as float32 arrays.
            With False they are float64, like all other floating-point numbers.
    """
    with _open(path) as file:
        if verify:
            file.validate()
        return _Reader(file, _pandas(pandas), float32).dataset(sparse)


def read_outline(path: Any) -> Tuple[Dataset, Dict[str, Dict[str, int]]]:
    """A dataset for adding to: its matrices have no values. And the numbers of the fields
    of each axis, by name."""
    with _open(path) as file:
        reader = _Reader(file, None)
        ds = reader.dataset(None)
        fields = reader.directory["fields"]
        return ds, {name: {fields[f][0]: f for f in reader.owned("fields", "axis", i)} for i, name in enumerate(ds.axes)}


def read_matrix(path: Any, name: Optional[str] = None, *, rows: Any = None, sparse: bool = False,
                pandas: Optional[bool] = None, float32: bool = False) -> Matrix:
    """Reads one matrix of a file, and nothing else.

    Without ``name`` it is the matrix that the file attribute ``default`` names,
    or else the first one. The file is not verified. See read() for the
    other arguments.

    ``rows`` are the rows to return: a slice, or a sequence of positions from 0 or
    of identifiers, in any order. Only the part of the matrix that holds the rows
    from the first to the last of them is decoded, so that some samples of a large
    file are read quickly. There is no such way to a few columns.
    """
    with _open(path) as file:
        reader = _Reader(file, _pandas(pandas), float32)
        names = [m[0] for m in reader.directory["matrices"]]
        default = reader.directory["default_matrix"]
        name = pick_matrix(names, name, None if default == NONE else names[default])
        return reader.matrix(names.index(name), sparse, rows)


def info(path: Any) -> Info:
    """Lists what is in a file, without reading the data or verifying it.

    The result has the attributes ``path``, ``file_size``, ``version``,
    ``sha256``, ``default`` (name of the matrix to use when none is named),
    ``attributes``, ``axes``, ``matrices``, ``trees``, ``hierarchies`` (lists of named tuples)
    and ``history`` (names of columns) with ``n_steps`` (its rows).
    """
    with _open(path) as file:
        reader = _Reader(file, None)
        d = reader.directory
        axes, fields, matrices = d["axes"], d["fields"], d["matrices"]
        names = [a[0] for a in axes]
        default = d["default_matrix"]
        return Info(
            path=os.fsdecode(path), file_size=d["file_size"], version="{}.{}".format(*d["version"]), sha256=d["sha256"],
            default=None if default == NONE else matrices[default][0],
            attributes=reader.attributes("file", 0),
            axes=[AxisInfo(name, bool(feature), length, len(reader.owned("fields", "axis", i)))
                  for i, (name, feature, _, length) in enumerate(axes)],
            matrices=[MatrixInfo(m[0], names[m[1]], names[m[2]], m[5], m[6], TYPE_NAMES[m[8]],
                                 "sparse" if m[9] else "dense", m[11], m[7], IMPLICIT[m[10]] if m[9] else None) for m in matrices],
            trees=[TreeInfo(t[0], names[t[1]], t[2], t[3] - axes[t[1]][3]) for t in d["trees"]],
            hierarchies=[HierarchyInfo(name, names[axis], [fields[f][0] for f, _ in d["levels"][first:first + n]])
                         for name, axis, first, n in d["hierarchies"]],
            history=[fields[i][0] for i in reader.owned("fields", "history", 0)],
            n_steps=max((file.array_info(fields[i][3])[5] for i in reader.owned("fields", "history", 0)[:1]), default=0))


def validate(path: Any) -> None:
    """Checks a file: every rule of the format, and the hash that covers all of
    its bytes, so that any damage is found. Raises InvalidError if it is not
    valid, and UnsupportedError if it uses something that this version of the
    package does not know, and a newer one may."""
    with _open(path) as file:
        file.validate()


@contextmanager
def _open(path: Any):
    path = os.fsdecode(path)
    if os.path.isdir(path):
        raise IsADirectoryError(errno.EISDIR, os.strerror(errno.EISDIR), path)
    file = None
    try:
        file = _core.open_file(path)
        yield file
    except MoxiError as e:
        raise type(e)(f"'{path}': {e}") from None
    finally:
        if file is not None:
            file.close()


def _pandas(wanted: Optional[bool]):
    if wanted is None or wanted:
        try:
            import pandas
            return pandas
        except ImportError:
            if wanted:
                raise
    return None


class _Reader:
    def __init__(self, file, pd, float32: bool = False):
        self.file = file
        self.pd = pd
        self.float32 = float32
        self.directory = file.directory()
        self.axis_names = [a[0] for a in self.directory["axes"]]
        self._ids: Dict[int, np.ndarray] = {}
        self._owned: Dict[str, Dict[Tuple[int, int], List[int]]] = {}
        for table in ("fields", "attributes"):
            groups: Dict[Tuple[int, int], List[int]] = {}
            for i, record in enumerate(self.directory[table]):
                groups.setdefault((record[1], record[2]), []).append(i)
            self._owned[table] = groups

    def dataset(self, sparse: Optional[bool]) -> Dataset:
        """Everything; without the values of matrices if ``sparse`` is None."""
        d = self.directory
        ds = Dataset()
        ds.version = "{}.{}".format(*d["version"])
        ds.sha256 = d["sha256"]
        ds.attributes = self.attributes("file", 0)
        ds.axes = {}
        for i, (name, feature, _, _) in enumerate(d["axes"]):
            fields, info = self.table("axis", i, self.ids(i))
            axis = Axis.__new__(Axis)  # the identifiers need no second check
            axis.ids, axis.fields, axis.feature, axis.field_info = self.ids(i), fields, bool(feature), info
            axis.attributes = self.attributes("axis", i)
            ds.axes[name] = axis
        if sparse is None:
            ds.matrices = {m[0]: Matrix(None, self.axis_names[m[1]], self.axis_names[m[2]], None, None) for m in d["matrices"]}
        else:
            ds.matrices = {m[0]: self.matrix(i, sparse) for i, m in enumerate(d["matrices"])}
        ds.trees = [self.tree(i) for i in range(len(d["trees"]))]
        ds.hierarchies = [self.hierarchy(i) for i in range(len(d["hierarchies"]))]
        ds.history, ds.history_info = self.table("history", 0, None)
        if len(list(ds.history)) == 0:
            ds.history = None
        return ds

    def owned(self, table: str, owner_type: str, owner: int) -> List[int]:
        """Numbers of the records of one owner."""
        return self._owned[table].get((OWNER_CODES[owner_type], owner), [])

    def ids(self, axis: int) -> np.ndarray:
        if axis not in self._ids:
            self._ids[axis] = read_strings(self.file, self.directory["axes"][axis][2])
        return self._ids[axis]

    def vector(self, number: int) -> Any:
        return read_vector(self.file, number, self.axis_names, self.float32)

    def attributes(self, owner_type: str, owner: int) -> Dict[str, Any]:
        records = [self.directory["attributes"][i] for i in self.owned("attributes", owner_type, owner)]
        return read_attributes(self.file, records, self.axis_names, self.float32)

    def table(self, owner_type: str, owner: int, ids: Optional[np.ndarray],
              rows: Optional[np.ndarray] = None) -> Tuple[Any, Dict[str, FieldInfo]]:
        """The fields of one owner, all rows or some, and what a column cannot
        say."""
        columns, infos = {}, {}
        for i in self.owned("fields", owner_type, owner):
            name, _, _, array, reason = self.directory["fields"][i]
            v = self.vector(array)
            info = FieldInfo(type=self._type_hint(array, v), attributes=self.attributes("field", i))
            if reason != NONE:
                info.reason = self.vector(reason)
            if rows is not None:
                v = v[rows]
                info.reason = info.reason if info.reason is None else info.reason[rows]
            if self.pd is not None:
                if isinstance(v, Ref):
                    info.ref = v.axis
                v = to_pandas(self.pd, v)
            columns[name] = v
            if info != FieldInfo():
                infos[name] = info
        if self.pd is None:
            return columns, infos
        return self.pd.DataFrame(columns, index=ids), infos

    def _type_hint(self, number: int, v: Any) -> Any:
        """The type where the column in memory does not show it: a date in a
        DataFrame, and what a list is of, which may have no elements."""
        if isinstance(v, np.ndarray) and v.dtype.kind == "M":
            return "date" if self.pd is not None and v.dtype == np.dtype("M8[D]") else None
        type, _, _, child, _, _, _ = self.file.array_info(number)
        return ("list", type_of(self.file, child)) if type == TYPE_CODES["list"] else None

    def matrix(self, i: int, sparse: bool, wanted: Any = None) -> Matrix:
        name, row_axis, col_axis, row_map, col_map, n_rows, n_cols, _, elem, stored_sparse, implicit, symmetric = self.directory["matrices"][i]
        rows = self._side(row_axis, row_map, name)
        cols = rows if (row_axis, row_map) == (col_axis, col_map) else self._side(col_axis, col_map, name)
        at = None if wanted is None else _positions(wanted, rows, f"matrix '{name}'")
        first, n = 0, n_rows
        if at is not None:
            first, n = (int(at.min()), int(at.max() - at.min()) + 1) if len(at) else (0, 0)
        try:
            values = read_cells(self.file, i, (n_cols, elem, stored_sparse), first, n, sparse, self.float32)
        except MoxiError as e:
            raise type(e)(f"matrix '{name}': {e}") from None
        if at is not None:
            rows = rows[at]
            symmetric = symmetric and np.array_equal(at, np.arange(n_rows))
            if not np.array_equal(at, np.arange(first, first + n)):
                values = take_rows(values, at - first)
        row_fields, row_info = self.table("matrix_rows", i, rows, at) if self.owned("fields", "matrix_rows", i) else (None, {})
        col_fields, col_info = self.table("matrix_cols", i, cols) if self.owned("fields", "matrix_cols", i) else (None, {})
        return Matrix(values, self.axis_names[row_axis], self.axis_names[col_axis], rows, cols, symmetric,
                      row_fields, col_fields, row_info, col_info, self.attributes("matrix", i),
                      IMPLICIT[implicit and not isinstance(values, np.ndarray)])

    def _side(self, axis: int, map_array: int, name: str) -> np.ndarray:
        ids = self.ids(axis)
        if map_array == NONE:
            return ids
        entries, _ = read_numbers(self.file, map_array)
        if len(entries) > 0 and int(entries.max()) >= len(ids):
            raise InvalidError(f"matrix '{name}': a map points past the end of its axis")
        return ids[entries.astype(np.int64)]

    def tree(self, i: int) -> Tree:
        name, axis, rooted, _, parent, length, label, support = self.directory["trees"][i]
        parents = from_file_parents(read_numbers(self.file, parent)[0])
        check_parents(parents, len(self.ids(axis)), f"tree '{name}'")
        return Tree(parents, self.axis_names[axis], name, rooted,
                    *(None if a == NONE else self.vector(a) for a in (length, label, support)),
                    attributes=self.attributes("tree", i))

    def hierarchy(self, i: int) -> Hierarchy:
        d = self.directory
        name, axis, first, n = d["hierarchies"][i]
        levels = d["levels"][first:first + n]
        confidence = [None if c == NONE else d["fields"][c][0] for _, c in levels]
        return Hierarchy([d["fields"][f][0] for f, _ in levels], self.axis_names[axis], name,
                         confidence if any(c is not None for c in confidence) else None,
                         attributes=self.attributes("hierarchy", i))


def _positions(wanted: Any, ids: np.ndarray, what: str) -> np.ndarray:
    """The rows that are asked for, as positions from 0."""
    if isinstance(wanted, slice):
        return np.arange(len(ids))[wanted]
    items = [wanted] if isinstance(wanted, (str, int, np.integer)) else list(wanted)
    if items and all(isinstance(v, str) for v in items):
        position = {v: k for k, v in enumerate(ids)}
        absent = [v for v in items if v not in position]
        if absent:
            raise UsageError(f"{what}: there is no row '{absent[0]}'")
        items = [position[v] for v in items]
    if not all(isinstance(v, (int, np.integer)) and not isinstance(v, bool) and 0 <= v < len(ids) for v in items):
        raise UsageError(f"{what}: `rows` must be a slice, identifiers of rows, or numbers from 0 to {len(ids) - 1}")
    return np.array(items, dtype=np.int64)
