# moxi for Python

Reads and writes [moxi](https://github.com/cmmr/moxi) files: one multi-omics
dataset - matrices, sample and feature metadata, trees, taxonomies, attributes -
in one compressed binary file. NumPy is the only package it needs. With pandas,
metadata comes as DataFrames; with SciPy, sparse matrices as `csr_array`.

> The file format is a draft (version 0.3). It may still change in ways that
> break files.

## Installation

The distribution is named `moxi-format` and the module it installs is `moxi`,
as `biom-format` installs `biom`. It is not on PyPI yet; the package named
`moxi` there is something else.

```sh
pip install "moxi-format @ git+https://github.com/cmmr/moxi#subdirectory=python"
```

It needs Python 3.9 or later and a C compiler, and compiles the Zstandard
library.

## Reading

```python
import moxi

moxi.info("hmp50.moxi")
# <moxi> hmp50.moxi, 45,344 bytes, format version 0.3
# title: Human Microbiome Project - 50 Sample Demo
# identifier: hmp50
# file_written: 2023-09-22 00:39:26 UTC
# file_writer: moxiref build_fixtures 0.3
# (8 more attributes)
# axes:
#   samples  50 samples, 4 fields
#   16s      490 features, 7 fields
# matrices:
#   16s  50 x 490  (samples x 16s), uint16, sparse
# trees:
#   phylogeny  on 16s, 489 internal nodes
# hierarchies:
#   taxonomy  on 16s: Kingdom > Phylum > Class > Order > Family > Genus

ds = moxi.read("hmp50.moxi")

ds.matrix().values[:3, :4]       # samples in rows
ds.matrix().row_ids              # and which samples they are
ds.matrix().to_dataframe()
ds.samples.fields                # sample metadata
ds.axes["16s"].fields            # feature metadata
ds.hierarchy()                   # taxonomy of the features
ds.newick()                      # tree, as Newick text
ds.attributes["title"]

moxi.read_matrix("hmp50.moxi", sparse=True)   # one matrix and nothing else
moxi.read_matrix("hmp50.moxi", rows=["HMP07", "HMP11"])   # and only some rows of it
moxi.validate("hmp50.moxi")                   # raises moxi.InvalidError if damaged
```

`read()` checks every rule of the format and the hash of the file first;
`verify=False` skips that.

`rows` is a slice, or a sequence of positions or identifiers. Only the part of the
matrix that holds the rows from the first to the last of them is decoded, so a
few samples of a large file are read quickly.

### Errors

Every error is a `moxi.MoxiError`, which is a `ValueError`, of one of these
classes:

| Class | Meaning |
|---|---|
| `InvalidError` | the file breaks a rule of the format, or is damaged |
| `UnsupportedError` | the file uses something this version of the package does not know, which a newer one may |
| `LimitError` | something is too large to be read or written |
| `UsageError` | an argument is wrong, or content cannot be stored |

Files that cannot be opened, read or written raise the `OSError` of the system,
such as `FileNotFoundError`, or a `FileError`, which is both, when the system gives
no reason. A lack of memory is a `MemoryError`.

## Writing

```python
import pandas as pd

counts = pd.DataFrame([[5, 0, 3], [0, 9, 1]], index=["s1", "s2"], columns=["asv1", "asv2", "asv3"])

ds = moxi.Dataset(
    {"16s": counts},
    samples=pd.DataFrame({"age": [31, None]}, index=["s1", "s2"]),
    features=pd.DataFrame({"Phylum": ["Bacillota", "Bacillota", None], "Genus": ["Blautia", None, None]},
                          index=counts.columns),
    taxonomy=["Phylum", "Genus"],
    attributes={"title": "An example", "data_license": "CC-BY-4.0"})

ds.samples.field_info["age"] = moxi.FieldInfo(attributes={"unit": "years"})

moxi.write(ds, "example.moxi")
```

The same without pandas:

```python
import numpy as np

ds = moxi.Dataset(samples=moxi.Axis(["s1", "s2"], {"age": [31, None]}))
ds.add_axis("asvs", ["asv1", "asv2", "asv3"], fields={"Genus": ["Blautia", None, None]})
ds.add_matrix("16s", np.array([[5, 0, 3], [0, 9, 1]]), "asvs", attributes={"value_type": "count"})
ds.add_hierarchy(["Genus"])
ds.add_tree([3, 3, 4, 4, 5], length=[0.1, 0.2, 0.5, 0.3, 0])   # see help(moxi.Tree)
```

Subjects, and what is known of them, are a table of their own. `add_ref()` makes the field
`samples.subject`, which has the identifiers as text, refer to that table:

```python
ds = moxi.Dataset(samples=pd.DataFrame({"subject": ["anna", "ben"]}, index=["s1", "s2"]))
ds.add_axis("subjects", pd.DataFrame({"sex": ["female", "male"]}, index=["anna", "ben"]))
ds.add_ref("subject", to="subjects")

ds.add_axis("medications", entries=pd.DataFrame(
    {"subject": ["ben"], "drug": ["metformin"], "date": pd.to_datetime(["2025-06-01"])}, index=["M1"]))
ds.add_ref("subject", to="subjects", axis="medications")

ds.table("medications")       # with identifiers, also after reading
```

`ds.ref(ids, axis)` makes such a column for a new table.

Programs and threads that write the same file take turns: `write()` waits until another
one is done, or raises `BlockingIOError` with `lock="fail"`. Reading never waits, and
several threads can read at the same time.

After changing a dataset that was read from a file, `ds.derive()` records the
hash of the original in the attribute `derived_from`.

To add to a file in one call, without reading its matrices:

```python
moxi.add_matrix("example.moxi", "metabolites", values, row_ids=samples, col_ids=names)
moxi.add_axis("example.moxi", "symptoms", symptoms)
```

The identifiers of the rows and columns, or the index and columns of a DataFrame, say which axes the
matrix is over. Here the samples are found in the rows, and the columns make a new axis,
`metabolites`. A matrix with the samples in its columns is turned. `col_axis` and `row_axis` name the
axes outright.

An axis is one of features when a matrix of samples by this axis comes in, unless you say
otherwise. The components of an ordination are not features, so they need `feature=False`.

`add_matrix()`, `add_axis()`, `add_tree()` and `add_hierarchy()` take what the methods of
`Dataset` take. The new file replaces the older one when it is complete, names it in
`derived_from`, and has a row in its history that says what was added. The `inputs` of the row
have the hash of the file as it was before. `step` says more: what to cite, which other moxi
files were read, the environment and how long it took.

```python
moxi.add_matrix("example.moxi", "bray", distances, row_ids=samples, col_ids=samples,
                step={"citations": ["10.2307/1942268"], "duration": 0.2})
```

`add_ref()` makes a column of text that the file has already refer to an axis, for example
when the table of specimens comes later than the samples. Every value must be on that axis:

```python
moxi.add_axis("example.moxi", "specimens", specimens)
moxi.add_ref("example.moxi", "specimen", "specimens")
```

moxi never links a field by itself. When every value of a field of text is an identifier of another
axis, a warning shows the call of `add_ref()` to make.

When no matrix is named, the first one of the file is meant. `set_default()` names another:

```python
moxi.set_default("example.moxi", "metabolites")
```

## The dataset

| Part | Content |
|---|---|
| `version`, `sha256` | version of the format; hash of the file it was read from |
| `attributes` | dict |
| `axes` | dict of `Axis`: `ids`, `feature`, `fields`, `field_info`, `attributes`. The first one holds the samples |
| `matrices` | dict of `Matrix`: `values`, `row_axis`, `col_axis`, `row_ids`, `col_ids`, `symmetric`, `row_fields`, `col_fields`, `row_field_info`, `col_field_info`, `attributes` |
| `trees` | list of `Tree`: `parent`, `axis`, `name`, `rooted`, `length`, `label`, `support`, `attributes` |
| `hierarchies` | list of `Hierarchy`: `levels`, `axis`, `name`, `confidence`, `attributes` |
| `history`, `history_info` | table of processing steps, or `None` |

These are plain objects. Change them as you like; `write()` checks the result.
A matrix may cover a part of an axis, in any order: `row_ids` and `col_ids` say
what its rows and columns are.

`field_info` holds what a column cannot say itself, as a `FieldInfo` by the name
of the field: its `attributes`, the `reason` why values are missing, and, where
the column does not show it, the `type` or the axis of a `ref`.

The `feature` of an axis is True when its entries are features: what was measured in the samples,
such as taxa, genes or metabolites. It is False for the samples and for everything else, and None in a
new dataset when nobody has said, which is written as False.

In a tree, `parent` is -1 for the root and for entries that are not in the tree.

## Types

| moxi | `pandas=False` | DataFrame |
|---|---|---|
| bool | `bool` | `bool`, or `boolean` if values are missing |
| int8 ... uint64 | `int64`; `uint64` if a value is 2^63 or more | the same, or `Int64`, `UInt64` if values are missing |
| float32, float64 | `float64` | `float64` with NaN for missing; `Float64` if NaN is also a value |
| string | object array of `str` | the string type of pandas |
| enum | `moxi.Enum` | `Categorical` |
| date | `datetime64[D]` | `datetime64[s]`, and `FieldInfo.type` is `"date"` |
| datetime | `datetime64[us]`, in UTC | `datetime64[us]`, in UTC |
| ref (entry of an axis) | `moxi.Ref`, counted from 0 | unsigned integers, and `FieldInfo.ref` is the name of the axis |
| list | object array of arrays | object column of arrays |

**Missing values.** An array of numbers or booleans is a NumPy masked array if
something is missing, and an ordinary one otherwise. A missing string or list is
`None`, a missing date `NaT`. NaN is a value of its own. pandas uses NaN for
missing values, so NaN in a float column of a DataFrame that is written (also as
a matrix) becomes missing, while NaN in a NumPy array stays NaN.

Strings are object arrays and not NumPy's `StringDType`, since that needs NumPy
2, and object arrays with `None` are what pandas and most other packages take.
`StringDType` arrays can be written.

**Integers and floats.** The dtype of an array decides whether it is stored as
integers or as floats, and its values never do: an array of floats is stored as
floats, also when all of them are whole numbers. A list of Python numbers is
int64 if all are `int`, and float64 otherwise. This holds for metadata,
attributes and matrices alike.

- *Integers* are stored in the narrowest type that holds the values, whatever
  the width of the array, and come back as `int64`, or as `uint64` if a value is
  2^63 or more. So arithmetic on what was read does not overflow at 255.
- *Floats* are stored with the width they have, float32 or float64 (float16
  becomes float32), and come back as `float64`. `read(path, float32=True)`, also
  for `read_matrix()`, returns what is stored as float32 as `float32`; use it to
  copy a file without widening such numbers.
- Counts that are in an array of floats are stored as integers when you say so:
  `add_matrix(..., type="integer")`, `FieldInfo(type="integer")`, or
  `values.astype(int)`. `type="float32"` rounds a matrix to float32.

**Attributes.** A single value is stored as one, and a list, tuple or array as a
sequence. Values of type int64, float64, bool and string come back as Python's
own types, larger integers as NumPy scalars, dates as `datetime64`. An array
without dimensions stands for a single value that has no other form: a missing
number, or a list. The format defines some keys and the type of each, such as
`title`, one string. A file in which one of them has another type is invalid:
`write()` refuses to write it and `read()` to read it. Any other key takes any value.

**Sparse matrices.** `read(path, sparse=True)` returns matrices that are stored
as sparse in compressed rows. SciPy has no missing cells, so a matrix with
missing cells, and every one if SciPy is not installed, is a `moxi.CSR`. It has
the attributes `data`, `indices`, `indptr` and `shape` too, but `data` can be a
masked array.

A matrix is stored dense, sparse without its zeros or sparse without its missing
cells, whichever is the smallest. As an array it reads the same, with its missing
cells masked. In compressed rows, the cells that are not stored count as zero for
SciPy; when `Matrix.implicit` is `"missing"`, and not `"zero"`, they are unknown.
`add_matrix(..., implicit="missing")` says so of compressed rows of your own.

### Limits

- A list field without a single element, and an attribute that is one missing
  list, lose the logical type of the elements, such as enum. `FieldInfo.type`
  keeps the rest.
- Digits below a microsecond are cut off. A time without a time zone is taken as
  UTC; the time zone of others is not stored, only the moment. The format has the
  field attribute `tz` for it.
- The datetime -2^63, some 292,000 years ago, is read as `NaT`.
- The categories of a `Categorical` must be strings.
- Newick text can be written but not read.

## Development

The C library chooses how numbers are stored: their width, the layout of a matrix
and its chunks. `c/core.c` hands it the memory of the arrays as it is, row by row
or column by column, and Python code only turns other objects into arrays.

`c/moxi.c`, `c/moxi.h` and `c/zstd/` are copies of files in `../c`. Do not edit
them here: run `tools/sync-python.sh` in the repository after changing the
originals. `c/core.c` is the extension module; it needs no NumPy headers, and from
Python 3.11 on one binary serves all later versions.

```sh
pip install ./python pytest
pytest python/tests
```

With `MOXI_SYSTEM_ZSTD=1` in the environment, the build links the zstd library of
the system (1.4.0 or later) instead of compiling the copy in `c/zstd`. Files are
then compressed by another version of zstd, which may give other bytes, and
another hash, for the same content.

Tests that need pandas, SciPy, the test data of the repository or `zstandard` (for
the independent implementation in `tools/pyref`) are skipped without them.

## License

MIT. The bundled Zstandard library has a BSD license, see `c/zstd/LICENSE`.
