"""Writing files."""

from __future__ import annotations

import datetime
import errno
import os
import time
from typing import Any, Dict, List, Optional

import numpy as np

from . import _core
from ._attributes import attribute_column, history_column
from ._cells import is_symmetric, to_cells, write_cells
from ._columns import add_column, add_numbers, add_strings, pandas_or_none, table_columns, to_column, to_datetime64
from ._core import MoxiError, UsageError
from ._dataset import Axis, Dataset, FieldInfo, Matrix, check_feature, check_implicit, entry_map, to_ids
from ._refs import make_ref, suggest_links
from ._tree import file_parents, parent_array
from ._types import INTEGER_TYPES, NONE, OWNER_CODES, SAMPLES, Ref, axis_name, quoted, with_mask
from ._version import __version__


def write(dataset: Dataset, path: Any, *, level: Optional[int] = 9, file_written: Any = None,
          file_writer: Optional[str] = None, validate: bool = True, chunk_entries: int = 2 ** 22,
          lock: Optional[str] = "wait") -> str:
    """Writes a dataset to a file and returns the hash of the file.

    path:          name of the file. An existing file is replaced, but only
                   once the new one is complete.
    level:         compression level of Zstandard, from 1 (fast) to 22 (small),
                   or None for no compression.
    file_written:  time to record as the time of writing, a datetime or
                   datetime64. The default is the current time. Give a fixed
                   time to get the same bytes, and so the same hash, on every
                   run.
    file_writer:   name and version of the program to record as the writer. The
                   default names this package. A package that calls this
                   function should give its own.
    validate:      check the new file with validate() before it is moved into
                   place.
    chunk_entries: matrices are stored in chunks of whole rows with at most
                   this many cells each.
    lock:          what to do when another program, or another thread, is writing
                   the same file: "wait" until it is done, "fail" with a
                   BlockingIOError, or None, to write without looking. The file is
                   then that of the last to finish. Programs that read the file
                   never wait. On network file systems a lock may not reach other
                   machines.

    The attributes ``file_written`` and ``file_writer`` of the dataset say how
    the file it came from was written. They are not copied; the arguments of the
    same names take their place. If the content was changed after reading, call
    ``dataset.derive()`` first.

    Fields are not turned into references by themselves. When every value of a field of text is an
    identifier of another axis, a warning shows the call of add_ref() that links them. It comes for
    datasets that were not read from a file.

    The hash is the one that read() reports: that of the file without its last
    32 bytes, which are the hash itself.
    """
    if not isinstance(dataset, Dataset):
        raise UsageError("the first argument must be a Dataset")
    if level is not None and not (isinstance(level, int) and 1 <= level <= 22):
        raise UsageError("`level` must be a number from 1 to 22, or None")
    if not isinstance(chunk_entries, (int, np.integer)) or chunk_entries < 1:
        raise UsageError("`chunk_entries` must be a positive number")
    if lock not in ("wait", "fail", None):
        raise UsageError("`lock` must be 'wait', 'fail' or None")
    if file_written is None:
        file_written = datetime.datetime.now(datetime.timezone.utc)
    if not isinstance(file_written, (datetime.datetime, np.datetime64)) or file_written != file_written:
        raise UsageError("`file_written` must be a datetime")
    if file_writer is None:
        file_writer = _program()
    if not isinstance(file_writer, str) or not file_writer or "\0" in file_writer:
        raise UsageError("`file_writer` must be a string and not empty")

    path = os.fsdecode(path)
    folder = os.path.dirname(path)
    if folder and not os.path.isdir(folder):
        raise FileNotFoundError(errno.ENOENT, "there is no such folder", folder)
    writer = _open_writer(path, level, validate, chunk_entries, lock)
    try:
        _Writing(writer, dataset).run()
        written = _to_microseconds(file_written, "`file_written`")
        try:
            sha256 = writer.finish(written, file_writer)
        except UnicodeEncodeError:
            raise UsageError("`file_writer` is not valid text") from None
    finally:
        writer.close()
    if dataset.sha256 is None:
        suggest_links(dataset, list(dataset.axes), path)
    return sha256


def _open_writer(path: str, level: Optional[int], validate: bool, chunk_entries: int, lock: Optional[str]):
    """The C library writes to a temporary file next to the target, and moves it
    into place at the end of finish(). close() before that removes it."""
    while True:
        try:
            return _core.open_writer(path, level or 0, validate, int(chunk_entries), lock is not None)
        except BlockingIOError:
            if lock == "fail":
                raise
        time.sleep(0.05)


def _program() -> str:
    return f"moxi-python {__version__} (moxi-c {_core.LIBRARY_VERSION})"


def _to_microseconds(when: Any, what: str) -> int:
    return int(to_datetime64(when, what).astype(np.int64))


class _Writing:
    """Writes a dataset. ``old`` is how many objects of each kind the writer has already,
    and ``numbers`` are those of the fields of its axes. When there are old axes, it has the
    new ones, too (_add.py)."""

    def __init__(self, writer, ds: Dataset, old: Optional[Dict[str, int]] = None, numbers: Optional[Dict[str, Dict[str, int]]] = None):
        self.w = writer
        self.old = old or {"axes": 0, "matrices": 0, "trees": 0, "hierarchies": 0}
        self.numbers = numbers or {}
        for name, a in ds.axes.items():
            if not isinstance(a, Axis):
                raise UsageError(f"axis '{name}': it must be an Axis")
        self.ds = ds
        self.axes: List[str] = list(ds.axes)

    def run(self) -> None:
        ds = self.ds
        for names, what in ((ds.axes, "an axis"), (ds.matrices, "a matrix")):
            for name in names:
                _check_name(name, what)
        if not ds.axes:
            raise UsageError("there is no sample axis")
        for i, name in enumerate(ds.axes):
            if (name == SAMPLES) != (i == 0) or (i > 0 and axis_name(name) == SAMPLES):
                raise UsageError(f"the first axis holds the samples and is called 'samples', and no other can have such a name; axis {i + 1} is '{name}'")
        default = ds.attributes.get("default")
        if "default" in ds.attributes and not (isinstance(default, str) and default in ds.matrices):
            raise UsageError("the attribute 'default' must be the name of a matrix")

        def new(objects, kind):
            return [(i, x) for i, x in enumerate(objects) if i >= self.old[kind]]

        # Axes first: everything else refers to them.
        self.ids = {}
        for i, (name, a) in enumerate(ds.axes.items()):
            what = f"axis '{name}'"
            self.ids[name] = to_ids(a.ids, what)
            check_feature(a.feature, i == 0, what)
            if not self.old["axes"]:
                self.w.add_axis(name, bool(a.feature), add_strings(self.w, list(self.ids[name]), what))
        numbers = dict(self.numbers)  # of the fields on each axis, for the hierarchies
        for i, (name, a) in new(ds.axes.items(), "axes"):
            what = f"axis '{name}'"
            self.check_index(a.fields, self.ids[name], what, False)
            numbers[name] = self.table("axis", i, a.fields, a.field_info, len(self.ids[name]), what)
            self.attributes("axis", i, a.attributes, what)

        for i, (name, m) in new(ds.matrices.items(), "matrices"):
            self.matrix(i, name, m)
        for i, t in new(ds.trees, "trees"):
            self.tree(i, t)
        for i, h in new(ds.hierarchies, "hierarchies"):
            self.hierarchy(i, h, numbers)
        if self.old["axes"]:
            return  # the rest is there
        if ds.history is not None and len(list(ds.history)) > 0:
            n = len(next(iter(ds.history.values()))) if isinstance(ds.history, dict) else len(ds.history)
            self.table("history", 0, ds.history, ds.history_info, n, "history")
        self.attributes("file", 0, {k: v for k, v in ds.attributes.items() if k not in ("file_written", "file_writer")}, "file")

    def axis(self, name: str, what: str) -> int:
        name = axis_name(name)
        if name not in self.axes:
            raise UsageError(f"{what}: there is no axis '{name}'")
        return self.axes.index(name)

    def check_index(self, fields: Any, ids: np.ndarray, what: str, may_be_default: bool) -> None:
        """The index of a DataFrame must be the identifiers."""
        pd = pandas_or_none()
        if pd is None or not isinstance(fields, pd.DataFrame) or len(fields) != len(ids):
            return  # table() finds a wrong length
        if may_be_default and isinstance(fields.index, pd.RangeIndex):
            return
        if list(fields.index) != list(ids):
            raise UsageError(f"{what}: the index of the DataFrame must be the identifiers, in the same order")

    def table(self, owner_type: str, owner: int, fields: Any, infos: Dict[str, FieldInfo], n: int, what: str) -> Dict[str, int]:
        """Writes fields and returns their numbers by name."""
        numbers = {}
        for name, v in table_columns(fields, n, what):
            where = f"{what}, field '{name}'"
            info = (infos or {}).get(name) or FieldInfo()
            if not isinstance(info, FieldInfo):
                raise UsageError(f"{where}: its entry in the field info must be a FieldInfo")
            c = history_column(name, v, where, info.type) if owner_type == "history" else to_column(v, where, info.type)
            to = axis_name(info.ref)
            if to is not None and c.logical == "none" and c.type in INTEGER_TYPES:
                c = to_column(Ref(with_mask(c.data, c.missing), to), where, info.type)
            elif to is not None and c.type == "string":
                self.axis(to, where)
                c = to_column(make_ref(c.data, self.ids[to], to, where), where)
            array = add_column(self.w, c, self.axes, where)
            reason = NONE
            if info.reason is not None:
                r = to_column(info.reason, f"{where}, reason")
                if r.logical != "enum" or len(r) != n:
                    raise UsageError(f"{where}: `reason` must be an Enum with one element per row")
                if np.any(~r.is_missing() & ~c.is_missing()):
                    raise UsageError(f"{where}: there is a reason for a value that is not missing")
                reason = add_column(self.w, r, self.axes, where)
            numbers[name] = self.w.add_field(OWNER_CODES[owner_type], owner, name, array, reason)
            self.attributes("field", numbers[name], info.attributes, where)
        return numbers

    def attributes(self, owner_type: str, owner: int, attributes: Any, what: str) -> None:
        if not attributes:
            return
        if not isinstance(attributes, dict):
            raise UsageError(f"{what}: attributes must be a dict")
        for key in attributes:
            _check_name(key, f"{what}: an attribute")
        for key, value in sorted(attributes.items(), key=lambda item: item[0]):  # the order in the file
            where = f"{what}, attribute '{key}'"
            c, scalar = attribute_column(owner_type, key, value, where)
            self.w.add_attr(OWNER_CODES[owner_type], owner, key, add_column(self.w, c, self.axes, where), scalar)

    def matrix(self, number: int, name: str, m: Matrix) -> None:
        what = f"matrix '{name}'"
        if not isinstance(m, Matrix):
            raise UsageError(f"{what}: it must be a Matrix")
        check_implicit(m.implicit, what)
        axes = [self.axis(m.row_axis, what), self.axis(m.col_axis, what)]
        cells = to_cells(m.values, what)
        sides = []
        for ids, axis, n, side in ((m.row_ids, m.row_axis, cells.shape[0], "rows"), (m.col_ids, m.col_axis, cells.shape[1], "columns")):
            where = f"{what}, {side}"
            axis = axis_name(axis)
            if ids is not self.ds.axes[axis].ids:
                ids = to_ids(ids, where)
            if len(ids) != n:
                raise UsageError(f"{where}: there are {n}, but {len(ids)} identifiers")
            sides.append(entry_map(ids, self.ids[axis], where))
        rows, cols = sides
        same = (rows is None and cols is None) or (rows is not None and cols is not None and np.array_equal(rows, cols))
        if m.symmetric and not (axes[0] == axes[1] and same and is_symmetric(cells, m.implicit)):
            raise UsageError(f"{what}: it is marked as symmetric but is not")
        # A symmetric matrix has one map for both sides.
        maps = [NONE if entries is None else add_numbers(self.w, entries, None, "uint32")
                for entries in (rows, None if m.symmetric else cols)]
        try:
            write_cells(self.w, name, axes, maps, bool(m.symmetric), m.implicit, cells)
        except MoxiError as e:
            raise type(e)(f"{what}: {e}") from None
        for owner_type, fields, infos, ids, side in (("matrix_rows", m.row_fields, m.row_field_info, m.row_ids, "rows"),
                                                     ("matrix_cols", m.col_fields, m.col_field_info, m.col_ids, "columns")):
            if fields is not None:
                self.check_index(fields, ids, f"{what}, {side}", True)
                self.table(owner_type, number, fields, infos, len(ids), f"{what}, {side}")
        self.attributes("matrix", number, m.attributes, what)

    def tree(self, number: int, t: Any) -> None:
        what = f"tree '{t.name}'"
        _check_name(t.name, "a tree")
        axis = self.axis(t.axis, what)
        parent = parent_array(t.parent, what)
        n_nodes, n = len(parent), len(self.ids[self.axes[axis]])
        if n_nodes < n:
            raise UsageError(f"{what}: `parent` must have at least one node per entry of the axis")

        def node_data(v, count, field):
            if v is None:
                return NONE
            where = f"{what}, `{field}`"
            c = to_column(v, where, "string" if field == "label" else "float64")
            if c.type != ("string" if field == "label" else "float64") or c.logical != "none" or len(c) != count:
                raise UsageError(f"{where}: it must hold {count} {'strings' if field == 'label' else 'numbers'}")
            return add_column(self.w, c, self.axes, where)

        self.w.add_tree(t.name, axis, bool(t.rooted), n_nodes, add_numbers(self.w, file_parents(parent), None, "uint32"),
                        node_data(t.length, n_nodes, "length"), node_data(t.label, n_nodes - n, "label"),
                        node_data(t.support, n_nodes - n, "support"))
        self.attributes("tree", number, t.attributes, what)

    def hierarchy(self, number: int, h: Any, numbers: Dict[str, Dict[str, int]]) -> None:
        what = f"hierarchy '{h.name}'"
        _check_name(h.name, "a hierarchy")
        axis = self.axis(h.axis, what)
        confidence = h.confidence if h.confidence is not None else [None] * len(h.levels)
        if len(h.levels) == 0:
            raise UsageError(f"{what}: it has no levels")
        if len(confidence) != len(h.levels):
            raise UsageError(f"{what}: `confidence` must have one element per level")
        here = numbers[self.axes[axis]]
        absent = [f for f in list(h.levels) + [c for c in confidence if c is not None] if f not in here]
        if absent:
            raise UsageError(f"{what}: axis '{h.axis}' has no field {quoted(absent)}")
        self.w.add_hierarchy(h.name, axis, np.array([here[f] for f in h.levels], dtype=np.uint32),
                             np.array([NONE if c is None else here[c] for c in confidence], dtype=np.uint32))
        self.attributes("hierarchy", number, h.attributes, what)


def _check_name(name: Any, what: str) -> None:
    if not isinstance(name, str) or not name:
        raise UsageError(f"{what} has no name, or one that is not a string")
