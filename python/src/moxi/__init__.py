"""Read and write moxi files.

A moxi file holds one multi-omics dataset in a single compressed binary file:
matrices over one set of samples, metadata for samples and features, trees,
taxonomies, the processing history and key-value attributes.

Reading
    ``read()`` reads a whole file into a ``Dataset``, ``read_matrix()`` one
    matrix, ``info()`` lists what is in a file, ``validate()`` checks one.

Writing
    ``Dataset()`` puts matrices and metadata together; its ``add_`` methods add
    axes, matrices, trees and hierarchies. ``write()`` writes it.

Types
    ==================  =====================================================
    moxi                Python
    ==================  =====================================================
    bool, int8 .. int64, uint8 .. uint64, float32, float64
                        NumPy array of the same type
    string              object array of ``str``, ``None`` for a missing one
    date                ``datetime64[D]``, ``NaT`` for a missing one
    datetime            ``datetime64[us]`` in UTC, ``NaT`` for a missing one
    enum                ``Enum``
    ref                 ``Ref``: entries of an axis, counted from 0
    list                object array of arrays, ``None`` for a missing one
    ==================  =====================================================

    Missing numbers and booleans make the array a NumPy masked array; without
    any it is an ordinary one. NaN is a value of its own and not missing.

    With pandas, metadata comes as DataFrames instead: an enum is a
    ``Categorical``, missing integers and booleans give the nullable types such
    as ``Int64``, and in a float column NaN means missing. A float column that
    also has NaN as a value gets the type ``Float64``, which can tell the two
    apart. In a DataFrame that is written, NaN is missing.

    When writing, metadata keeps the type it has in memory: store an array as
    float32 or uint8 by making it one. The cells of a matrix are stored in the
    narrowest integer type if all are whole numbers, unless ``Matrix.type``
    asks for another.

Attributes
    A single value is stored as one, and an array, list or tuple as a sequence.
    Keys without a namespace are defined by the format, for example ``title``,
    ``description`` and ``data_license`` for the file. Keys of your own need a
    namespace: ``mylab:batch``.

Errors
    ``MoxiError``, a ``ValueError``, for files that are not valid and content
    that cannot be stored; ``OSError`` for files that cannot be opened.
"""

from ._core import MoxiError
from ._dataset import Axis, Dataset, FieldInfo, Hierarchy, Matrix, Tree
from ._info import Info
from ._read import info, read, read_matrix, validate
from ._types import CSR, Enum, Ref
from ._version import __version__
from ._write import write

__all__ = [
    "read", "read_matrix", "info", "validate", "write", "Dataset", "Axis", "Matrix", "Tree", "Hierarchy", "FieldInfo",
    "Info", "Enum", "Ref", "CSR", "MoxiError", "__version__",
]
