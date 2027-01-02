# The text form: a folder of plain tables

`moxi export FILE --all --to DIR` writes a dataset as a folder of text files, and
`moxi create FILE --from DIR` reads it back without loss. The folder is for people, and for programs
that cannot read moxi files: every table in it is one that R, Python or a spreadsheet reads as it is.
It is not a second storage format and not part of the
[specification](../../../spec/README.md) of the binary one. This page describes version 1 of the text
form, which is a draft like the format.

## The files

The names of axes, matrices, trees and hierarchies are unique in a dataset, so each object is one
file with its name, and there are no folders in the folder.

| File | Holds |
|---|---|
| `AXIS.tsv` | the identifiers of an axis, and its fields |
| `MATRIX.tsv` | a matrix |
| `MATRIX_attached_rows.tsv`, `MATRIX_attached_cols.tsv` | the fields that the rows or the columns of this matrix have of their own |
| `TREE.nwk` | a tree in Newick format, by the [rules for Newick](newick.md) |
| `TREE.tsv` | a tree that Newick text cannot hold, as a table of its nodes |
| `attributes.tsv` | the attributes of the file and of everything in it |
| `history.tsv` | the processing steps |
| `moxi.tsv` | what the tables do not say: see [below](#moxitsv) |

A hierarchy has no file. Its levels are columns of the table of its axis.

A name that no file can have on some system is changed: the bytes of `/ \ : * ? " < > | %` and of
control characters are written as `%` and two hexadecimal digits, and so is the first one of a name
that begins with a dot or that Windows keeps for a device (`con`, `lpt1`). An object called
`attributes`, `history` or `moxi` gets a `%` before its name. When two names differ only for some
systems, the second one ends with `%2`. `moxi.tsv` has the true names.

## Tables

- The text is UTF-8. Cells are separated by one tab. Lines end with LF; a reader also accepts CR LF.
- The first line has the names of the columns. There are no comments and no lines of types.
- `NA` is missing. Text that is empty stands in double quotes, and so does the text `NA`, and text
  with a tab, a line break, a blank at one end or a quote mark at its beginning. `""` inside stands
  for one quote mark.
- A ref is written as the identifier that it points to, so that tables can be joined on it. Enums are
  written as text. Dates are `YYYY-MM-DD`, and points in time `YYYY-MM-DDThh:mm:ssZ`. Numbers have
  enough digits to give back the same value, and there are `NaN`, `Inf` and `-Inf`.
- A list is `[a;b;c]`; see [Types](#types).

**Axis.** The first column is `id`, or `id_1` when a field is called `id`. The other columns are the
fields. Next to a field with reasons for its missing values stands a column such as `age (reason)`.

**Matrix.** The first line begins with the name of the axis of the rows and goes on with the
identifiers of the columns. Each further line is an identifier and its values. Samples are in the
rows, or with `--cols samples` in the columns. Every cell is written, also for a sparse matrix. With
`--long`, a matrix is a table with three columns instead: the row, the column and `value`. It lists the
cells that the file stores; what it does not list is zero, or missing when `moxi.tsv` says
`implicit-missing`. A row or a column without any stored cell has one line as well.

**Tree as a table.** The columns are `node`, `parent`, `tip`, and when the tree has them `length`,
`label` and `support`. `tip` is the identifier of a tip, and `NA` for an internal node. `parent` is
`NA` for a node without one. Children come before their parents, and the root is last.

**Attributes.** The columns are `kind`, `object`, `field`, `key`, `type` and `value`. `kind` and
`object` are the words and names of `moxi.tsv`, or `file` and `NA`. With a name in `field`, the
attribute is that of the field. A type followed by `[]` is an attribute with several values, written as
a list. They may be lists themselves, as in `[[1;2];[3]]`.

**History.** The first column numbers the steps. The others are those of the file.

## `moxi.tsv`

It has a row for every object, and below it a row for every column of its table.

| Column | In the row of an object | In the row of a column |
|---|---|---|
| `file` | its file; `NA` for a hierarchy | the same |
| `object` | `folder`, `axis`, `matrix`, `attached_rows`, `attached_cols`, `tree`, `hierarchy`, `history` or `attributes` | the same |
| `name` | its name; for `attached_rows` and `attached_cols`, that of the matrix | the same |
| `column` | `NA` | the name of the column; for a hierarchy, of a level or of its confidence |
| `type` | of a matrix: a physical type, or `integer` for the narrowest one | a [type](#types); for a hierarchy, `level` or `confidence` |
| `axis` | the axis of the rows of a matrix, of the tips of a tree, or of a hierarchy | `NA` |
| `cols` | the axis of the columns of a matrix | `NA` |
| `options` | words, separated by blanks | `NA` |

The options:

| Object | Options |
|---|---|
| `folder`, the first row | `version=1`; `sha256=...`, the hash of the file that the folder is from; `part` when something of the file is not in the folder |
| `axis` | `features` |
| `matrix` | `long`; `turned`: the rows of the table are the columns of the matrix; `dense` or `sparse`; `implicit-zero` or `implicit-missing`; `symmetric` or `full`; `row-map`, `col-map`: the file has a map, also when it lists all entries in order; `chunk-rows=N;N...`; `true-values`: the file lists the values of a sparse bool matrix |
| `tree` | `rooted` or `unrooted` |

- Axes, matrices, trees and hierarchies stand in their order in the dataset. The first axis is that of
  the samples.
- A file is a path inside the folder. A reader must refuse a path that leads out of it.
- What an option or a type would say is chosen as for a single table when it is left out, and so are
  columns that are not listed. A folder can therefore be written by hand. Only `file`, `object` and
  `name` are needed.
- The rows and the columns of a long table come in the order of their axes.

A file made from the folder is a new file. It gets its own `file_written` and `file_writer`, and lists
the hash of the original in `derived_from`. It does not take over the attributes that describe the
original and not the data (`file_written`, `file_writer`, `file_author`, `derived_from`), unless
`--reencode` is given.

A folder that is marked `part` can be read, too, when it has the axes of what is in it. A ref to an axis
that is not there becomes text, and the attributes of what is not there are left out.

## Types

| Type | Meaning |
|---|---|
| `string`, `bool`, `int8` to `int64`, `uint8` to `uint64`, `float32`, `float64` | the physical type |
| `date`, `datetime` | `YYYY-MM-DD` and `YYYY-MM-DDThh:mm:ssZ`, with a fraction of a second when there is one |
| `enum(a;b;c)`, `ordered(a;b;c)` | an enum with these levels in this order; `ordered` sets the ordered flag |
| `ref(AXIS)` | identifiers of entries of that axis |
| `list(TYPE)` | a list in every cell, written `[a;b;c]`. TYPE is any type but a list |
| `reason(FIELD)` | the reasons for the missing values of that field; an enum type may follow, as in `reason(age;enum(not_collected))` |

`enum8`, `enum16`, `enum32`, `ordered8` and so on fix the width of the codes.

Levels and the items of a list are separated by semicolons, and blanks around them are dropped. After
a backslash, any character stands for itself. In a list, an empty item and `NA` are missing, `""` is
the empty text and `\NA` is the text NA. `[]` is the empty list. Booleans are `true` and `false`.

## What the text form does not hold

How blocks are compressed and filtered, the numbers of arrays and blocks, and tables that this
version of the format does not define.
