"""Read and write moxi files.

A moxi file holds one multi-omics dataset in a single compressed binary file:
matrices over one set of samples, metadata for samples and features, trees,
taxonomies, the processing history and key-value attributes.

Reading
    ``read()`` reads a whole file into a ``Dataset``, ``read_matrix()`` one
    matrix or some of its rows, ``info()`` lists what is in a file,
    ``validate()`` checks one. ``read_newick()`` reads a tree from Newick text.

Writing
    ``Dataset()`` puts matrices and metadata together; its ``add_`` methods add
    axes, matrices, trees and hierarchies. ``write()`` writes it.

Adding to a file
    ``add_matrix(path, ...)``, ``add_axis()``, ``add_tree()`` and ``add_hierarchy()`` do in
    one call what these methods do for a ``Dataset``. What the file has is carried
    over as it is. ``add_ref()`` makes a column of text that the file has refer to an axis,
    and ``set_default()`` says which matrix is meant when none is named.

Related tables
    What is known of a subject does not come one row for each sample: facts that do
    not change, readings at their own times, and medications, of which a subject has
    many or none. Each kind of thing is an axis with its fields, which need not be a
    side of a matrix. Columns that refer to the entries of another axis
    (``Dataset.ref()`` and ``Dataset.add_ref()``) tie the tables together.
    ``Dataset.table()`` shows a table with identifiers in place of references.

Types
    ==================  =====================================================
    moxi                Python
    ==================  =====================================================
    bool                NumPy array of bool
    int8 .. int64, uint8 .. uint64
                        NumPy array of int64, or uint64 if a value needs it
    float32, float64    NumPy array of float64; ``read(path, float32=True)``
                        returns float32 as float32
    string              object array of ``str``, ``None`` for a missing one
    date                ``datetime64[D]``, ``NaT`` for a missing one
    datetime            ``datetime64[us]`` in UTC, ``NaT`` for a missing one
    enum                ``Enum``
    ref                 ``Ref``: entries of an axis, counted from 0. In a DataFrame,
                        integers, with the axis in ``FieldInfo.ref``
    list                object array of arrays, ``None`` for a missing one
    ==================  =====================================================

    Missing numbers and booleans make the array a NumPy masked array; without
    any it is an ordinary one. NaN is a value of its own and not missing.

    With pandas, metadata comes as DataFrames instead: an enum is a
    ``Categorical``, missing integers and booleans give the nullable types such
    as ``Int64``, and in a float column NaN means missing. A float column that
    also has NaN as a value gets the type ``Float64``, which can tell the two
    apart. In a DataFrame that is written, NaN is missing.

    Integers stay integers and floats stay floats. The dtype of an array says
    which it is, and never its values: an array of floats is stored as floats,
    also when all are whole numbers. Integers are stored in the narrowest type
    that holds them, whatever the width of the array, and come back as int64.
    Floats are stored with the width that they have. To store counts that are in
    an array of floats as integers, convert it, or use
    ``add_matrix(..., type="integer")``.

Attributes
    A single value is stored as one, and an array, list or tuple as a sequence.
    The format defines some keys and what their values are, for example ``title``,
    ``description`` and ``data_license`` for the file. Any other key is your own,
    with a value of any type: ``project``, or ``pH (water)``. A program that keeps
    something of its own in a file should put its name before the key, as in
    ``mieco:depth``, so that no other program takes the same key. For the ``unit`` of a field or a matrix, UCUM spelling
    (such as ``mg/dL`` or ``ug/L``) is preferred, so that units compare across files;
    moxi does not check it.

Errors
    ``MoxiError``, a ``ValueError``, with one subclass for each kind of error:

    ``InvalidError``      a file breaks a rule of the format, or is damaged
    ``UnsupportedError``  a file needs a newer version of this package
    ``LimitError``        something is too large to be read or written
    ``UsageError``        an argument is wrong, or content cannot be stored

    ``OSError`` for files that cannot be opened, read or written, such as a
    ``FileNotFoundError``; it is a ``FileError``, also a ``MoxiError``, only when
    the system does not say what is wrong. ``MemoryError`` for a lack of memory.
"""

from ._add import add_axis, add_hierarchy, add_matrix, add_ref, add_tree, set_default
from ._core import FileError, InvalidError, LimitError, MoxiError, UnsupportedError, UsageError
from ._dataset import Axis, Dataset, FieldInfo, Hierarchy, Matrix, Tree, read_newick
from ._info import Info
from ._read import info, read, read_matrix, validate
from ._types import CSR, Enum, Ref
from ._version import __version__
from ._write import write

__all__ = [
    "read", "read_matrix", "info", "validate", "write", "Dataset", "Axis", "Matrix", "Tree", "Hierarchy", "FieldInfo",
    "read_newick", "add_axis", "add_matrix", "add_tree", "add_hierarchy", "add_ref", "set_default", "Info", "Enum", "Ref", "CSR", "MoxiError", "InvalidError", "UnsupportedError", "LimitError", "UsageError", "FileError",
    "__version__",
]
