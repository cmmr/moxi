"""The objects of a dataset in memory."""

from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any, Dict, Iterable, List, Optional, Sequence, Tuple

import numpy as np

from ._attributes import is_hash
from ._cells import expand, is_scipy, is_symmetric, to_cells, to_float32, to_values, transposed, with_type
from ._columns import Type, fits, pandas_or_none, table_columns, to_column
from ._core import UsageError
from ._refs import identifiers, make_ref, refer, show_ids, target
from ._tree import check_parents, from_newick, parent_array, source_text, to_newick
from ._types import CSR, IMPLICIT, SAMPLES, Ref, axis_name, fold, object_array, quoted


@dataclass
class FieldInfo:
    """What a column of metadata cannot say itself.

    type:       ``"bool"``, ``"integer"``, ``"float32"``, ``"float64"``,
                ``"string"``, ``"date"``, ``"datetime"``, or for lists a tuple
                such as ``("list", "integer")``, where the column does not show
                it. The writer uses it if it can hold the values, and otherwise
                ignores it.
    ref:        name of the axis whose entries the column holds: integers are
                their positions, which is what ``read()`` gives in a DataFrame,
                and text is their identifiers. (Outside of pandas such a column
                is a ``Ref``.)
    reason:     an ``Enum`` with one element per row that says why a value is
                missing, itself missing where the value is present.
    attributes: a dict, for example ``{"unit": "mg/dL"}``. UCUM spelling is preferred for
                units; moxi does not check it.
    """

    type: Optional[Type] = None
    ref: Optional[str] = None
    reason: Any = None
    attributes: Dict[str, Any] = field(default_factory=dict)


@dataclass(repr=False)
class Axis:
    """An ordered set of identifiers with metadata.

    ids:        the identifiers, an object array of str.
    fields:     the metadata: a DataFrame with the identifiers as its index,
                or a dict of vectors.
    feature:    whether the entries are features, which is what was measured in
                the samples; see ``Dataset.add_axis()``. None when nobody has said, which
                is written as False.
    field_info: a dict of FieldInfo by the name of the field. Entries for
                fields that do not exist are ignored.
    attributes: a dict.
    """

    ids: Any
    fields: Any = field(default_factory=dict)
    feature: Optional[bool] = None
    field_info: Dict[str, FieldInfo] = field(default_factory=dict)
    attributes: Dict[str, Any] = field(default_factory=dict)

    def __post_init__(self):
        self.ids = to_ids(self.ids, "an axis")

    def __len__(self) -> int:
        return len(self.ids)

    def __repr__(self) -> str:
        return f"<Axis: {len(self.ids)} {'features' if self.feature else 'entries'}, fields: {', '.join(map(str, self.fields)) or 'none'}>"


def check_feature(feature: Any, first: bool, what: str) -> None:
    if feature is not None and not isinstance(feature, (bool, np.bool_)):
        raise UsageError(f"{what}: `feature` must be True or False, not {feature!r}")
    if first and feature:
        raise UsageError(f"{what}: the first axis holds the samples, so `feature` must be False")


def check_implicit(implicit: Any, what: str) -> None:
    if not isinstance(implicit, str) or implicit not in IMPLICIT:
        raise UsageError(f"{what}: `implicit` must be 'zero' or 'missing', not {implicit!r}")


@dataclass(repr=False)
class Matrix:
    """A table of numbers over two axes.

    values:     a 2-D array (a masked one if cells are missing), a SciPy
                ``csr_array`` or a ``CSR``. Its dtype says how it is stored:
                integers in the narrowest type that holds them, float32,
                float64 and bool as they are.
    row_axis, col_axis: names of the axes; samples are in the rows as a rule.
    row_ids, col_ids:   identifiers of the rows and columns. They say which
                entries of the axes the matrix covers, and in which order.
    symmetric:  store one triangle only.
    row_fields, col_fields: metadata that belongs to this matrix only: like
                ``Axis.fields``, or None.
    implicit:   what the cells are that ``values`` does not store when it is in
                compressed rows: ``"zero"`` or ``"missing"``. For SciPy they
                count as zero in either case. An array has every cell, and its
                missing ones are masked.
    """

    values: Any
    row_axis: str
    col_axis: str
    row_ids: Any
    col_ids: Any
    symmetric: bool = False
    row_fields: Any = None
    col_fields: Any = None
    row_field_info: Dict[str, FieldInfo] = field(default_factory=dict)
    col_field_info: Dict[str, FieldInfo] = field(default_factory=dict)
    attributes: Dict[str, Any] = field(default_factory=dict)
    implicit: str = "zero"

    @property
    def shape(self):
        return self.values.shape

    def to_dataframe(self):
        """The values as a DataFrame with the identifiers as index and
        columns. Missing cells become NaN."""
        import pandas as pd

        v = self.values
        if isinstance(v, CSR) or is_scipy(v):
            v = expand(v, self.implicit)
        if isinstance(v, np.ma.MaskedArray):
            v = v.astype(np.result_type(v.dtype, np.float32) if v.dtype.kind != "b" else object).filled(np.nan)
        return pd.DataFrame(v, index=self.row_ids, columns=self.col_ids)

    def __repr__(self) -> str:
        n_rows, n_cols = self.shape
        kind = "" if isinstance(self.values, np.ndarray) else ", in compressed rows"
        kind += ", implicit missing" if kind and self.implicit == "missing" else ""
        return (f"<Matrix {n_rows} x {n_cols} ({self.row_axis} x {self.col_axis}), "
                f"{self.values.dtype}{', symmetric' if self.symmetric else ''}{kind}>")


@dataclass(repr=False)
class Tree:
    """A tree whose tips are the entries of an axis.

    With ``n`` entries and ``m`` internal nodes, nodes ``0 .. n-1`` are the
    entries of the axis in order, nodes ``n .. n+m-1`` are the internal ones,
    and the last node is the root. A parent comes after its children.

    parent:     the parent of every node, ``n+m`` numbers. -1 means none: it
                marks the root, and entries that are not in the tree. The
                writer also takes ``len(parent)`` for that.
    length:     length of the branch above every node, or None.
    label:      label of every internal node (``m`` str or None), or None.
    support:    support of every internal node (``m`` numbers), or None.
    """

    parent: np.ndarray
    axis: str
    name: str = "tree1"
    rooted: bool = True
    length: Optional[np.ndarray] = None
    label: Optional[np.ndarray] = None
    support: Optional[np.ndarray] = None
    attributes: Dict[str, Any] = field(default_factory=dict)

    def __repr__(self) -> str:
        return f"<Tree '{self.name}' on axis '{self.axis}', {len(self.parent)} nodes{'' if self.rooted else ', unrooted'}>"


def read_newick(source: Any, ids: Any = None, *, prune: bool = False, rooted: Optional[bool] = None, node_labels: str = "auto",
                underscores_as_blanks: bool = False) -> Tuple[Tree, List[str]]:
    """Reads a tree in Newick format, and returns it with the names of its tips.

    source:  a file, or the text itself, which begins with ``(`` or ``[``.
    ids:     the identifiers that the tips are to be, in their order; the names that are returned
             are then these. Without them, the tips are in the order of the text.

    The other arguments are those of ``Dataset.add_tree()``, which reads a tree and adds it in one call.
    The ``axis`` of the result is empty.
    """
    tips, parts = from_newick(source, ids, "the tree", prune, rooted, node_labels, underscores_as_blanks)
    return Tree(axis="", **parts), list(tips)


@dataclass(repr=False)
class Hierarchy:
    """A classification of the entries of an axis, such as a taxonomy.

    levels:     names of fields of the axis, from the broadest to the narrowest.
    confidence: for each level the name of a numeric field with the confidence
                of the assignments, or None.
    """

    levels: List[str]
    axis: str
    name: str = "hierarchy1"
    confidence: Optional[List[Optional[str]]] = None
    attributes: Dict[str, Any] = field(default_factory=dict)

    def __repr__(self) -> str:
        return f"<Hierarchy '{self.name}' on axis '{self.axis}': {' > '.join(self.levels)}>"


class Dataset:
    """A multi-omics dataset: what one moxi file holds.

    Its parts can be read and changed directly; ``moxi.write()`` checks the
    result.

    version:      version of the file format, such as ``"0.3"``.
    sha256:       hash of the file it was read from, or None. Changing the
                  dataset does not change it.
    attributes:   a dict with the attributes of the file. A key that the format defines, such
                  as ``title``, has the type that the format gives it, or the file is invalid.
    axes:         a dict of Axis by name. The first one holds the samples.
    matrices:     a dict of Matrix by name.
    trees:        a list of Tree.
    hierarchies:  a list of Hierarchy.
    history:      a DataFrame or a dict of vectors with one row per processing
                  step, or None. The format defines the columns ``time`` (datetimes),
                  ``tool``, ``version``, ``action``, ``parameters``, ``environment``
                  (strings), ``citations``, ``inputs`` (lists of strings; ``inputs`` holds
                  hashes of files) and ``duration`` (seconds); with another type the file is
                  invalid. All are optional, and other columns are your own.
    history_info: a dict of FieldInfo.

    The names of axes, matrices, trees and hierarchies are one set: no two of them can be
    the same, and the case of the letters A to Z does not tell two names apart. The names of the
    fields of one axis differ in the same way.

    The constructor puts a dataset together from matrices of samples by
    features:

    matrices:     a dict of matrices by name, or one matrix. The features of the matrix
                  ``x`` are the axis ``x_cols``. One without a name is called ``"matrix"``,
                  and its features ``"features"``. See add_matrix() for what can be a
                  matrix.
    samples:      a DataFrame with metadata and the identifiers as index, an
                  Axis, or a sequence of identifiers. It can be left out when
                  the matrices are DataFrames.
    features:     the same for the features; with several matrices, a dict by
                  the name of the matrix.
    taxonomy:     names of the fields of ``features`` that hold the ranks,
                  broadest first; or a dict of such lists.
    """

    def __init__(self, matrices: Any = None, *, samples: Any = None, features: Any = None, taxonomy: Any = None,
                 attributes: Optional[Dict[str, Any]] = None, history: Any = None):
        self.version = "0.3"
        self.sha256: Optional[str] = None
        self.attributes: Dict[str, Any] = {}
        self.axes: Dict[str, Axis] = {}
        self.matrices: Dict[str, Matrix] = {}
        self.trees: List[Tree] = []
        self.hierarchies: List[Hierarchy] = []
        self.history = history
        self.history_info: Dict[str, FieldInfo] = {}

        if matrices is None:
            matrices = {}
        if isinstance(matrices, dict):
            axis_of = {name: f"{name}_cols" for name in matrices}
        else:
            matrices, axis_of = {"matrix": matrices}, {"matrix": "features"}

        def by_matrix(v, what):
            if v is None:
                return {}
            if isinstance(v, dict):
                unknown = [k for k in v if k not in matrices]
                if unknown:
                    raise UsageError(f"{what}: there is no matrix {quoted(unknown)}")
                return v
            if len(matrices) != 1:
                raise UsageError(f"there are {len(matrices)} matrices, so {what} must be a dict by their names")
            return {next(iter(matrices)): v}

        features, taxonomy = by_matrix(features, "features"), by_matrix(taxonomy, "taxonomy")
        if samples is None:
            samples = {}
            for name, values in matrices.items():
                ids = frame_ids(values, 0)
                if ids is None:
                    raise UsageError(f"matrix '{name}': without row names, `samples` must give the identifiers")
                samples.update(dict.fromkeys(ids))
            samples = list(samples)
        self.add_axis(SAMPLES, samples, feature=False)
        for name, values in matrices.items():
            axis = axis_of[name]
            entries = features.get(name)
            if entries is None:
                entries = frame_ids(values, 1)
                if entries is None:
                    raise UsageError(f"matrix '{name}': without column names, `features` must give the identifiers")
            self.add_axis(axis, entries, feature=True)
            self.add_matrix(name, values, axis, row_axis=SAMPLES)
        for name, levels in taxonomy.items():
            self.add_hierarchy(levels, axis=axis_of[name])
        self.attributes = dict(attributes or {})

    # ---- building ----

    def add_axis(self, name: str, entries: Any, *, fields: Any = None, feature: Optional[bool] = None,
                 attributes: Optional[Dict[str, Any]] = None,
                 field_info: Optional[Dict[str, FieldInfo]] = None) -> Axis:
        """Adds an axis and returns it.

        ``entries`` is a sequence of identifiers, a DataFrame with metadata and
        the identifiers as index, or an Axis. ``fields`` is a dict of vectors
        with metadata, for use with a sequence.

        ``feature`` says whether the entries are features: what was measured in the
        samples, such as taxa, genes or metabolites. It is False for anything else: the
        individuals or sites that samples are taken from, ordination components, the
        medications of subjects, or drugs that other tables refer to. When it is left out, the
        entries are not features until add_matrix() adds a matrix of samples by this axis to
        the dataset. The first axis of a dataset holds the samples, and has False. Its name is ``"samples"``, the one name that
        moxi reserves; ``"sample"`` and other letter cases mean the same wherever a method
        takes the name of an axis. No matrix, tree or hierarchy can have the name of an axis.
        """
        name = axis_name(name)
        if not self.axes and name != SAMPLES:
            raise UsageError(f"the first axis holds the samples, so its name is 'samples' and not {name!r}")
        self._new_name(name, "an axis")
        what = f"axis '{name}'"
        pd = pandas_or_none()
        if isinstance(entries, Axis):
            if fields is not None:
                raise UsageError(f"{what}: an Axis has its own fields")
            axis = Axis(entries.ids, entries.fields, feature, field_info or entries.field_info, attributes or entries.attributes)
        elif pd is not None and isinstance(entries, pd.DataFrame):
            if fields is not None:
                raise UsageError(f"{what}: a DataFrame has its own fields")
            axis = Axis(to_ids(entries.index, what), entries, feature, field_info or {}, attributes or {})
        else:
            axis = Axis(to_ids(entries, what), {} if fields is None else fields, feature, field_info or {}, attributes or {})
        check_feature(feature, not self.axes, what)
        if not self.axes:
            axis.feature = False
        table_columns(axis.fields, len(axis), what)
        self.axes[name] = axis
        return axis

    def add_matrix(self, name: str, values: Any, col_axis: Optional[str] = None, *, row_axis: Optional[str] = None,
                   row_ids: Optional[Iterable[str]] = None, col_ids: Optional[Iterable[str]] = None,
                   type: Optional[str] = None, symmetric: Optional[bool] = None,
                   attributes: Optional[Dict[str, Any]] = None, row_fields: Any = None, col_fields: Any = None,
                   row_field_info: Optional[Dict[str, FieldInfo]] = None,
                   col_field_info: Optional[Dict[str, FieldInfo]] = None, implicit: str = "zero",
                   feature: Optional[bool] = None) -> Matrix:
        """Adds a matrix and returns it.

        values:     a 2-D array, a masked array, a DataFrame of numbers, a
                    SciPy sparse matrix or a ``CSR``.
        col_axis, row_axis: the axes of the columns and of the rows. When they are left
                    out, the identifiers say it; see below. A ``col_axis`` that the dataset
                    does not have is made from ``col_ids``.
        row_ids, col_ids: the identifiers of the rows and columns, in any order
                    and not necessarily all of the axis. The default is the
                    index and columns of a DataFrame, and otherwise all entries
                    of the axis in order.
        type:       ``"integer"``, ``"float32"`` or ``"float64"`` to convert the
                    values. ``"integer"`` is for integers in an array of floats,
                    such as counts, and an error if a value is not whole.
                    ``"float32"`` rounds the values.
        symmetric:  store one triangle only. The default finds out.
        implicit:   when ``values`` is a SciPy matrix or a ``CSR``: what the cells
                    are that it does not store, ``"zero"`` or ``"missing"``.
        feature:    whether the entries of the other axis are features, when the samples are
                    on one side. The default is True, unless add_axis() said otherwise. An
                    ordination needs False: its components are not features.

        The identifiers of the rows are looked for on the axes of the dataset. Rows that are all
        on an axis are that axis, also when they are only some of it. The samples go before any
        other axis, and without identifiers, the rows are the samples. The columns are found in the
        same way. Columns that are on no axis make a new one: for the matrix ``x``, it is called
        ``x_cols``. When only some of them are on an axis, that is an error, because it is more often a mistake than a
        new axis; ``col_axis`` with a new name makes one.

        A matrix with the samples in its columns and something else in its rows is turned, so that
        its rows are the samples. A new axis of its rows is then called ``x_rows``. When the identifiers on both sides are samples, as for
        distances, the matrix is over the samples twice, and both sides must have the same ones.

        The columns of a matrix over the samples become features, and so do those of a matrix over
        an axis that refers to the samples, such as the runs of an instrument.
        """
        self._new_name(name, "a matrix")
        what = f"matrix '{name}'"
        if not self.axes:
            raise UsageError(f"{what}: there is no axis yet")
        check_implicit(implicit, what)
        if feature is not None:
            check_feature(feature, False, what)
        cells = to_cells(values, what)
        if implicit == "missing" and not cells.is_sparse:
            raise UsageError(f"{what}: `implicit` is about cells that are not stored, and an array has all; mask the missing ones")
        row_ids = frame_ids(values, 0) if row_ids is None else row_ids
        col_ids = frame_ids(values, 1) if col_ids is None else col_ids
        row_ids, col_ids = (v if v is None else to_ids(v, f"{what}, {side}") for v, side in ((row_ids, "rows"), (col_ids, "columns")))
        row_axis, col_axis, turn = self._find_axes(name, what, row_ids, col_ids, row_axis, col_axis)
        if turn:
            cells, row_ids, col_ids = transposed(cells), col_ids, row_ids
            row_fields, col_fields, row_field_info, col_field_info = col_fields, row_fields, col_field_info, row_field_info
        if col_axis not in self.axes:
            if col_ids is None:
                raise UsageError(f"{what}: there is no axis '{col_axis}', and no `col_ids` to make one")
            self._new_name(col_axis, "an axis", name)

        if type is not None:
            if type not in ("integer", "float32", "float64"):
                raise UsageError(f"{what}: unknown type {type!r}; use 'integer', 'float32' or 'float64'")
            if type == "float32" and cells.data.dtype.kind != "b":
                cells = to_float32(cells, what)
            if not fits(cells.present(), type):
                raise UsageError(f"{what}: the type '{type}' cannot hold these values")
            cells = with_type(cells, type)
        values = to_values(cells)

        new_axis = None
        if col_axis not in self.axes:
            new_axis = Axis(to_ids(col_ids, f"axis '{col_axis}'"))
        rows = self._side(row_ids, self.axes[row_axis], cells.shape[0], f"{what}, rows")
        cols = self._side(col_ids, self.axes[col_axis] if new_axis is None else new_axis, cells.shape[1], f"{what}, columns")

        if symmetric is None or symmetric:
            can = row_axis == col_axis and np.array_equal(rows, cols) and is_symmetric(cells, implicit)
            if symmetric and not can:
                raise UsageError(f"{what}: it is not symmetric")
            symmetric = can and cells.shape[0] > 0
        m = Matrix(values, row_axis, col_axis, rows, cols, bool(symmetric), row_fields, col_fields,
                   row_field_info or {}, col_field_info or {}, dict(attributes or {}), implicit)
        for f, n, side in ((row_fields, len(rows), "rows"), (col_fields, len(cols), "columns")):
            if f is not None:
                table_columns(f, n, f"{what}, {side}")
        other, decided = self._decide_feature(what, row_axis, col_axis, new_axis, feature)
        if new_axis is not None:
            self.axes[col_axis] = new_axis
        if other is not None:
            other.feature = decided
        self.matrices[name] = m
        return m

    def add_tree(self, parent: Any = None, *, newick: Any = None, name: Optional[str] = None, axis: Optional[str] = None,
                 rooted: Optional[bool] = None, length: Any = None, label: Any = None, support: Any = None, prune: bool = False,
                 node_labels: str = "auto", underscores_as_blanks: bool = False, attributes: Optional[Dict[str, Any]] = None) -> Tree:
        """Adds a tree and returns it.

        parent:     the parent of every node; see Tree for the numbering, and for ``length``,
                    ``label`` and ``support``.
        newick:     in place of these four, a tree in Newick format: a file, or the text itself,
                    which begins with ``(`` or ``[``. The names of its tips are identifiers of the axis.
        name:       when it is left out, the tree is called after its file, without the ending, or
                    else ``tree1``, ``tree2`` and so on: the first that nothing is called.
        rooted:     when it is left out, a tree from text is rooted when the text has ``[&R]``, or has no
                    ``[&U]`` and a root with at most two children. Others are rooted.

        For Newick text:

        prune:      leave out tips that are not on the axis, which are an error otherwise.
        node_labels: what the labels of internal nodes are: ``"name"``, ``"support"``, or
                    ``"auto"``, which takes numbers for support values when all are from 0 to 100.
        underscores_as_blanks: let underscores in names without quotes stand for blanks, where the
                    axis has such a name.
        """
        axis = self._feature_axis(axis)
        what = "a tree" if name is None else f"tree '{name}'"
        if (parent is None) == (newick is None):
            raise UsageError(f"{what}: give either `parent` or `newick`")
        if newick is not None:
            if length is not None or label is not None or support is not None:
                raise UsageError(f"{what}: with `newick`, the lengths, labels and support values are those of the text")
            source = source_text(newick)
            name = source[1] if name is None else name
            parts = from_newick(source, self.axes[axis].ids, what if name is None else f"tree '{name}'", prune, rooted, node_labels, underscores_as_blanks)[1]
        else:
            if prune or node_labels != "auto" or underscores_as_blanks:
                raise UsageError(f"{what}: `prune`, `node_labels` and `underscores_as_blanks` are for `newick`")
            parts = {"parent": parent, "rooted": True if rooted is None else bool(rooted), "length": length, "label": label, "support": support}
        name = self._free_name("tree") if name is None else name
        self._new_name(name, "a tree")
        what = f"tree '{name}'"
        parts["parent"] = parent_array(parts["parent"], what)
        check_parents(parts["parent"], len(self.axes[axis]), what)
        tree = Tree(axis=axis, name=name, attributes=dict(attributes or {}), **parts)
        self.trees.append(tree)
        return tree

    def add_hierarchy(self, levels: Sequence[str], *, name: Optional[str] = None, axis: Optional[str] = None,
                      confidence: Optional[Sequence[Optional[str]]] = None,
                      attributes: Optional[Dict[str, Any]] = None) -> Hierarchy:
        """Says that fields of an axis are the levels of a classification, and
        returns it. Levels hold strings; an entry that is not assigned at a
        level has a missing value there, not text such as "unclassified".
        Without a ``name``, it is ``hierarchy1``, ``hierarchy2`` and so on."""
        axis = self._feature_axis(axis)
        name = self._free_name("hierarchy") if name is None else name
        self._new_name(name, "a hierarchy")
        what = f"hierarchy '{name}'"
        if isinstance(levels, str) or not len(levels):
            raise UsageError(f"{what}: `levels` must be the names of at least one field")
        levels = list(levels)
        if confidence is not None:
            confidence = list(confidence)
            if len(confidence) != len(levels):
                raise UsageError(f"{what}: `confidence` must have one element per level")
        present = list(self.axes[axis].fields)
        absent = [f for f in levels + [c for c in confidence or [] if c is not None] if f not in present]
        if absent:
            raise UsageError(f"{what}: axis '{axis}' has no field {quoted(absent)}")
        h = Hierarchy(levels, axis, name, confidence, dict(attributes or {}))
        self.hierarchies.append(h)
        return h

    def ref(self, ids: Any, axis: str) -> Ref:
        """A column that refers to entries of an axis, from their identifiers, with None
        for a missing one: the drug of a medication, or the feature that a test is about."""
        return make_ref(ids, self.axes[self._axis(axis)].ids, axis_name(axis), "a reference")

    def add_ref(self, field: str, to: str, *, axis: Optional[str] = None) -> None:
        """Makes a column of text that a table has already, or an enum, refer to the entries of
        another axis, such as the subject of each sample when the table of subjects comes later.

        field:  the name of the column.
        to:     the axis that has the entries. Each value becomes the entry with that
                identifier. A missing value stays missing, and a value that is not on the
                axis is an error.
        axis:   the axis that has the column. It can be left out when only one axis has a
                column of this name.

        For a column of a new table there is ref().
        """
        to = self._axis(to)
        if axis is None:
            having = [n for n, a in self.axes.items() if field in list(a.fields)]
            if len(having) != 1:
                raise UsageError(f"{len(having)} axes have a field '{field}', {quoted(having)}; say which with `axis`" if having
                                 else f"no axis has a field '{field}'")
            axis = having[0]
        axis = self._axis(axis)
        a, there = self.axes[axis], self.axes[to].ids
        if field not in list(a.fields):
            raise UsageError(f"axis '{axis}' has no field '{field}'")
        what = f"the field '{axis}.{field}'"
        if target(a, field) is not None:
            raise UsageError(f"{what} refers to the axis '{target(a, field)}' already")
        c = to_column(a.fields[field], what)
        if c.logical != "enum" and not (c.type == "string" and c.logical == "none"):
            raise UsageError(f"{what} is neither text nor an enum, so it cannot become a reference to the axis '{to}'")
        ids = identifiers(a.fields[field], what)
        known = set(there)
        for v in ids:
            if v is not None and v not in known:
                raise UsageError(f"'{v}', a value of {what}, is not on the axis '{to}'")
        refer(self, a, field, ids, to)

    def set_default(self, name: str) -> None:
        """Says which matrix is meant when none is named, as in matrix(). It is the attribute
        ``default``, and takes the place of one that was set before."""
        if name not in self.matrices:
            raise UsageError(f"there is no matrix '{name}'" + (f"; there is {quoted(self.matrices)}" if self.matrices else ""))
        self.attributes["default"] = name

    def derive(self, parents: Any = None) -> None:
        """Records that the content was changed after it was read.

        Call it before writing a dataset that was read from a file and changed.
        It lists the hash of the original as the attribute ``derived_from``, and
        removes ``sha256`` and the attributes that describe the original file:
        ``file_written``, ``file_writer`` and ``file_author``.

        ``parents`` is needed when the content comes from elsewhere: a Dataset
        that was read from a file, a hash, or a list of these.
        """
        if parents is None:
            parents = [self]
        elif isinstance(parents, (Dataset, str)):
            parents = [parents]
        hashes = [p.sha256 if isinstance(p, Dataset) else p for p in parents]
        if any(h is None for h in hashes):
            raise UsageError("a dataset that was not read from a file has no hash")
        if not hashes or not all(map(is_hash, hashes)):
            raise UsageError("a hash must be 64 lower-case hexadecimal digits")
        for key in ("file_written", "file_writer", "file_author"):
            self.attributes.pop(key, None)
        self.attributes["derived_from"] = object_array(list(dict.fromkeys(hashes)))
        self.sha256 = None

    # ---- access ----

    @property
    def samples(self) -> Axis:
        """The first axis."""
        if not self.axes:
            raise UsageError("there are no axes")
        return next(iter(self.axes.values()))

    def table(self, axis: Optional[str] = None) -> Any:
        """The fields of an axis, by default of the samples, with the identifiers of
        entries where they refer to another axis: a DataFrame or a dict, as they are."""
        a = self.samples if axis is None else self.axes[self._axis(axis)]
        shown = {n: show_ids(self, v, getattr((a.field_info or {}).get(n), "ref", None))
                 for n, v in table_columns(a.fields, len(a), "the axis")}
        return shown if isinstance(a.fields, dict) else a.fields.assign(**shown)

    def matrix(self, name: Optional[str] = None) -> Matrix:
        """One matrix. Without a name, it is the one that the attribute
        ``default`` names, or else the first one."""
        return self.matrices[pick_matrix(list(self.matrices), name, self.attributes.get("default"))]

    def tree(self, name: Optional[str] = None, axis: Optional[str] = None) -> Tree:
        """One tree. The arguments are needed only as far as there are several."""
        return self._pick(self.trees, name, axis, "tree")

    def hierarchy(self, name: Optional[str] = None, axis: Optional[str] = None) -> Any:
        """The levels of one hierarchy, broadest first: the fields themselves,
        as a DataFrame or a dict."""
        h = self._pick(self.hierarchies, name, axis, "hierarchy")
        fields = self.axes[h.axis].fields
        return {n: fields[n] for n in h.levels} if isinstance(fields, dict) else fields[list(h.levels)]

    def newick(self, name: Optional[str] = None, axis: Optional[str] = None) -> str:
        """One tree as Newick text; see tree() for the arguments.

        An internal node is named by its label, or its support, or by both as
        ``'support:label'``. Names are quoted where a reader could take them for
        something else. The text begins with ``[&R]`` or ``[&U]`` if the shape
        of the tree does not show that it is rooted or unrooted. ``read_newick()`` and
        ``add_tree(newick=...)`` read it back.
        """
        t = self.tree(name, axis)
        return to_newick(t, self.axes[t.axis].ids)

    def __repr__(self) -> str:
        from ._info import summary

        return str(summary(self))

    # ---- helpers ----

    @staticmethod
    def _field_info(ref: str) -> FieldInfo:
        return FieldInfo(ref=ref)

    def _objects(self) -> Dict[str, Tuple[str, str]]:
        """The names of all objects as they are compared, each with what has it and as it is."""
        kinds = (("an axis", self.axes), ("a matrix", self.matrices), ("a tree", [t.name for t in self.trees]),
                 ("a hierarchy", [h.name for h in self.hierarchies]))
        return {fold(n): (kind, n) for kind, names in kinds for n in names if isinstance(n, str)}

    def _new_name(self, name: Any, what: str, matrix: Optional[str] = None) -> None:
        """Refuses a name that something has, or that is taken for the sides of a matrix (spec
        D2.1). `matrix` is the name of one that is being added with this object."""
        if not isinstance(name, str) or not name:
            raise UsageError(f"the name of {what} must be a string and not empty")
        taken = self._objects()
        if matrix is not None:
            taken[fold(matrix)] = ("a matrix", matrix)
        if what != "an axis" and axis_name(name) == SAMPLES:
            raise UsageError(f"'{name}' means the axis of the samples, so {what} cannot be called so")
        if fold(name) in taken:
            kind, other = taken[fold(name)]
            raise UsageError(f"there already is {kind} named '{other}'" + ("" if other == name else "; letter case does not tell two names apart"))
        for end in ("_attached_rows", "_attached_cols"):
            stem = fold(name)[:-len(end)] if fold(name).endswith(end) else ""
            if taken.get(stem, ("",))[0] == "a matrix" or (what == "a matrix" and fold(name) + end in taken):
                raise UsageError(f"{what} cannot be called '{name}': names that end in '{end}' stand for the fields of one side of a matrix")

    def _free_name(self, word: str) -> str:
        taken, i = self._objects(), 1
        while f"{word}{i}" in taken:
            i += 1
        return f"{word}{i}"

    def _axis(self, name: str) -> str:
        name = axis_name(name)
        if name not in self.axes:
            raise UsageError(f"there is no axis '{name}'; there is {quoted(self.axes)}")
        return name

    def _match_axis(self, ids: Any, what: str, argument: str) -> Optional[str]:
        """The axis that has all of these identifiers: the samples before any other. None when
        none has; several are an error."""
        if ids is None or not len(ids):
            return None
        found = []
        for n, a in self.axes.items():
            if len(ids) <= len(a.ids) and set(a.ids).issuperset(ids):
                found.append(n)
                if n == SAMPLES:
                    return n
        if len(found) > 1:
            raise UsageError(f"{what} are on several axes, {quoted(found)}; say which with `{argument}`")
        return found[0] if found else None

    def _no_strangers(self, ids: Any, what: str, argument: str) -> None:
        """Identifiers of which an axis has some, but not all, are an error."""
        for n, a in self.axes.items():
            there = set(a.ids)
            strangers = [v for v in ids if v not in there]
            if len(strangers) < len(ids):
                raise UsageError(f"{what}: '{strangers[0]}' is not on the axis '{n}', and others are; "
                                 f"for a new axis, give its name with `{argument}`")

    def _find_axes(self, name: str, what: str, row_ids: Any, col_ids: Any, row_axis: Optional[str],
                   col_axis: Optional[str]) -> Tuple[str, str, bool]:
        """What the rows and the columns of a matrix are, and whether the samples are in the columns."""
        rows = self._axis(row_axis) if row_axis is not None else self._match_axis(row_ids, f"{what}: the rows", "row_axis")
        cols = axis_name(col_axis) if col_axis is not None else self._match_axis(col_ids, f"{what}: the columns", "col_axis")
        open_ = row_axis is None and col_axis is None
        if open_ and cols == SAMPLES and rows != SAMPLES and row_ids is not None:
            if rows is None:
                self._no_strangers(row_ids, f"{what}, rows", "col_axis")
            return SAMPLES, f"{name}_rows" if rows is None else rows, True
        if rows is None:
            rows = SAMPLES  # which then says which row is not one
        if cols is None:
            cols = f"{name}_cols"
            if cols not in self.axes and col_ids is not None:
                self._no_strangers(col_ids, f"{what}, columns", "col_axis")
        if col_axis is None and rows == cols and row_ids is not None and col_ids is not None and set(row_ids) != set(col_ids):
            raise UsageError(f"{what}: the rows and the columns are both on the axis '{rows}', but are not the same entries; "
                             "say what they are with `row_axis` and `col_axis`")
        return rows, cols, False

    def _decide_feature(self, what: str, rows: str, cols: str, new: Optional[Axis], feature: Optional[bool]) -> Tuple[Optional[Axis], Optional[bool]]:
        """The axis beside the samples, or beside an axis that refers to them, is one of features,
        unless somebody has said that it is not. The axis to change and its new value."""
        other, beside = (rows, cols) if cols == SAMPLES else (cols, rows)
        if other == SAMPLES:
            if feature is not None:
                raise UsageError(f"{what}: both sides are the samples, so `feature` says nothing")
            return None, None
        axis = new if new is not None else self.axes[other]
        if axis.feature is not None:
            if feature is not None and bool(feature) != bool(axis.feature):
                raise UsageError(f"{what}: the axis '{other}' has `feature={bool(axis.feature)}` already")
            return None, None
        if feature is None:
            a = self.axes[beside]
            feature = True if beside == SAMPLES or any(target(a, f) == SAMPLES for f in a.fields) else None
        return axis, feature

    def _feature_axis(self, name: Optional[str]) -> str:
        if name is not None:
            return self._axis(name)
        found = [n for n, a in self.axes.items() if a.feature]
        if len(found) != 1:
            raise UsageError(f"there are {len(found)} feature axes; name the `axis`")
        return found[0]

    @staticmethod
    def _side(ids: Any, axis: Axis, n: int, what: str) -> np.ndarray:
        if ids is None:
            if n != len(axis):
                raise UsageError(f"{what}: there are {n}, but {len(axis)} entries on the axis, and no identifiers")
            return axis.ids
        ids = to_ids(ids, what)
        if len(ids) != n:
            raise UsageError(f"{what}: there are {n}, but {len(ids)} identifiers")
        entry_map(ids, axis.ids, what)
        return ids

    def _pick(self, objects: list, name: Optional[str], axis: Optional[str], what: str) -> Any:
        if axis is not None:
            axis = self._axis(axis)
        hits = [x for x in objects if (name is None or x.name == name) and (axis is None or x.axis == axis)]
        if len(hits) == 1:
            return hits[0]
        if not objects:
            raise UsageError(f"there is no {what}")
        there = ", ".join(f"'{x.name}' on axis '{x.axis}'" for x in objects)
        raise UsageError(f"{'more than one' if hits else 'no'} {what} matches; there is {there}")


def frame_ids(values: Any, side: int) -> Any:
    """The index or columns of a DataFrame; None for anything else."""
    pd = pandas_or_none()
    return values.axes[side] if pd is not None and isinstance(values, pd.DataFrame) else None


def to_ids(values: Any, what: str) -> np.ndarray:
    """Identifiers as an object array of str: unique and not empty."""
    if isinstance(values, str) or not hasattr(values, "__iter__"):
        raise UsageError(f"{what}: the identifiers must be a sequence of strings")
    items = list(values)
    if not all(isinstance(v, str) for v in items):
        raise UsageError(f"{what}: the identifiers must be strings")
    if len(set(items)) != len(items) or "" in items:
        raise UsageError(f"{what}: the identifiers must be unique and not empty")
    return object_array([str(v) for v in items])


def entry_map(ids: np.ndarray, axis_ids: np.ndarray, what: str) -> Optional[np.ndarray]:
    """The entry of the axis that each row (or column) describes. None if they
    are all entries in order."""
    if ids is axis_ids or np.array_equal(ids, axis_ids):
        return None
    position = {v: i for i, v in enumerate(axis_ids)}
    try:
        return np.array([position[v] for v in ids], dtype=np.uint64)
    except KeyError as e:
        raise UsageError(f"{what}: '{e.args[0]}' is not on the axis") from None


def pick_matrix(names: List[str], name: Optional[str], default: Optional[str]) -> str:
    """The name of the matrix to use, by the rule of spec D17.4."""
    if name is None:
        name = default
    if name is None:
        if not names:
            raise UsageError("there are no matrices")
        return names[0]
    if name not in names:
        raise UsageError(f"there is no matrix '{name}'" + (f"; there is {quoted(names)}" if names else ""))
    return name
