# The text form: a folder of tables and a manifest

A dataset can be written as a folder of text files and read back without
loss. `moxi export FILE --all DIR` writes the folder and `moxi create FILE --from DIR` reads it.
The text form is for people and for programs that cannot read the binary file.
It is not a second storage format and not part of the
[specification](../../../spec/README.md) of the binary one. This page
describes version 1 of the text form, which is a draft like the format.

## Tables

Every file except a Newick tree is a table of UTF-8 text.

- Cells are separated by one tab. Lines end with LF; a reader also accepts
  CR LF.
- A cell that begins with a double quote runs to the closing one. Inside,
  tabs and line breaks are data and `""` stands for one quote.
- The first line is the header. A line `#moxi:types` directly below it gives
  the type of every column but the first, in the words of
  [Types and values](#types-and-values).
- An empty cell and `NA` are missing. In a column of text, a quoted `""` is
  the empty text and a quoted `"NA"` the text NA.

## The manifest

The folder holds `manifest.tsv`, which lists every other file. A row is a
word followed by cells of the form `key=value`, in any order. The first row
is `moxi-text` with `version=1`. Rows that begin with `#` are comments.

| Word | Keys |
|---|---|
| `moxi-text` | `version` |
| `original` | `sha256`, `file` |
| `axis` | `name`, `file`; optionally `feature` (`yes` or `no`: whether the entries are features; `no` when left out). The first axis is that of the samples, and cannot have `yes` |
| `matrix` | `name`, `rows`, `cols`, `file`; optionally `type` (a physical type, or `integer` for the narrowest one), `layout` (`dense` or `sparse`), `implicit` (`zero` or `missing`: what the cells are that the file does not store when the matrix is sparse), `symmetric` (`yes` or `no`), `row_map` and `col_map` (`yes`: the file has a map, also when it lists all entries in order), `chunk_rows` (numbers joined by `;`), `true_values` (`stored`), `row_fields` and `col_fields` (files) |
| `tree` | `axis`, `name`, `rooted` (`yes` or `no`), `file` |
| `hierarchy` | `axis`, `name`, then `level` once per level, each optionally followed by `confidence` |
| `history` | `file` |
| `attributes` | `file` |

- Axes, matrices, trees and hierarchies are listed in their order in the
  dataset.
- A `file` is a path inside the folder. A reader MUST refuse a path that
  leads out of it.
- A reader chooses whatever an optional key would have said, by the rules it
  uses for a single table, so a folder can be written by hand. A matrix without
  `type` holds integers when no cell has a decimal point or an exponent, and
  float64 otherwise.
- `original` names the file the folder was made from: its `sha256`, and a
  table of the attributes that describe that file and not the data
  (`file_written`, `file_writer`, `file_author`, `derived_from`). A file made
  from the folder is a new file. It gets its own `file_written` and
  `file_writer`, lists the original's hash in `derived_from`, and does not
  take over `file_author`.

The files:

- **Axis.** The first column holds the identifiers, in order. The other
  columns are the fields. The field that gives the reasons for another
  field's missing values is a column of type `reason(FIELD)`.
- **Matrix.** The header names the entries of the column axis and the first
  column those of the row axis, in stored order; with a map, only the mapped
  entries appear. `NA` is a missing cell and `NaN` is a value. Every cell is
  written, also for a sparse matrix. `row_fields` and `col_fields` are tables
  like that of an axis, for the fields that the rows and the columns of the
  matrix own.
- **Tree.** Either Newick text, read by the [rules for Newick](newick.md), or a table
  with one row per node and the columns `node`, `parent`, `tip`, `length`,
  `label` and `support`. `tip` is the identifier of a tip and is empty for an
  internal node; `parent` is empty for a node with no parent. The types are
  `uint32` for `parent`, `float64` for `length` and `support`, and `string` for
  the others. A writer uses Newick only when reading it back gives the same tree.
- **History.** The columns `step`, `time`, `tool` and `parameters`.
- **Attributes.** The columns `owner`, `key`, `type` and `value`. `owner` is
  empty for the file, and otherwise the kind and name of the object, as in
  `matrix/counts`. A type followed by `[]` is an attribute with several
  values, written as a list. The values of such an attribute may be lists
  themselves, as in `[[1;2];[3]]`.

## Types and values

| Type | Meaning |
|---|---|
| `string`, `bool`, `int8` to `int64`, `uint8` to `uint64`, `float32`, `float64` | the physical type |
| `date`, `datetime` | `YYYY-MM-DD` and `YYYY-MM-DDThh:mm:ssZ`, with a fraction of a second when there is one |
| `enum(a;b;c)`, `ordered(a;b;c)` | an enum with these levels in this order; `ordered` sets the ordered flag |
| `ref(AXIS)` | identifiers of entries of that axis |
| `list(TYPE)` | a list in every cell, written `[a;b;c]`. TYPE is any type but a list |
| `reason(FIELD)` | the reasons for the missing values of that field; an enum type may follow, as in `reason(age;enum(not_collected))` |

`enum8`, `enum16`, `enum32`, `ordered8` and so on fix the width of the codes.

Levels and the items of a list are separated by semicolons, and blanks around
them are dropped. After a backslash, any character stands for itself. In a
list, an empty item and `NA` are missing, `""` is the empty text and `\NA` is
the text NA. `[]` is the empty list. Booleans are `true` and `false`.
Floating-point numbers are written with enough digits to give back the same
value, and `NaN`, `Inf` and `-Inf` as those words.

## What the text form does not hold

How blocks are compressed and filtered, the numbers of arrays and blocks,
and tables that this version of the format does not define.
