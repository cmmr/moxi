# The `moxi` command-line program

One C99 program on top of `c/moxi.c` and `c/moxi_biom.c`, with no other dependencies. Whatever a
moxi file can hold, `moxi create` can put in from text files and options, `moxi add` can
add to a file, and `moxi export` can get out again.

```sh
cd c && make moxi            # ../build/moxi
make test-cli                # tests; add PYTHON=../.venv/bin/python to have
                             # every file checked by tools/pyref as well
```

To compile it without make:

```sh
gcc -std=c99 -O2 -Ic -Ic/vendor/zstd c/cli/*.c c/moxi.c c/moxi_biom.c c/vendor/zstd/zstd.c -lm -o moxi
```

or with Microsoft's compiler:

```bat
cl /O2 /D_CRT_SECURE_NO_WARNINGS /Ic /Ic\vendor\zstd /Femoxi.exe c\cli\*.c c\moxi.c c\moxi_biom.c c\vendor\zstd\zstd.c
```

## Examples

Every command names the moxi file first. Actions follow, and the options of an action stand
after it. The file names, and the names of matrices, axes and fields, are yours, but for
`samples`: that is always the axis of the samples.

```sh
# one table of counts, with the samples in its columns; metadata; and a tree
moxi create study.moxi \
    --features counts.tsv --cols samples --rows asvs \
    --metadata metadata.tsv \
    --tree phylogeny.nwk

# a BIOM table in JSON, with the metadata and the taxonomy that it holds, and back
biom convert --to-json -i study.biom -o study.json     # when it is HDF5
moxi create study.moxi --from study.json --store integer
moxi export study.moxi --format biom json --to again.json

# two matrices over the same samples, and a taxonomy for the features of one
moxi create study.moxi \
    --features 16s.tsv \
    --features its.tsv \
    --metadata its_taxa.csv \
    --hierarchy Kingdom Phylum Genus --on its_cols

# types of columns, and attributes
moxi create study.moxi \
    --metadata metadata.tsv --enum site gut skin oral --ordered severity low high \
    --features counts.tsv \
    --attr value_type count --on counts \
    --attr run_date 2026-01-31 --on counts \
    --attr unit years --on age

# results: distances between samples, an ordination, a table of tests, a tree that clusters the
# samples, and the diversity of each sample
moxi add study.moxi \
    --results bray.tsv \
    --results pcoa.tsv --cols components \
    --results deseq2.csv \
    --results clusters.nwk \
    --metadata alpha.tsv --tag result

# patients, and what is known of them: `samples.patient` becomes a ref to them
moxi add study.moxi --metadata patients.tsv

# the same columns from another program
moxi add study.moxi --metadata alpha2.tsv --prefix qiime2_

# a name with a blank or another special character is quoted, as for any program
moxi add study.moxi --attr "sampling site" "Houston, TX"

moxi info study.moxi
moxi validate study.moxi

# one table on standard output, or in a file; a matrix for a program that reads BIOM
moxi export study.moxi patients
moxi export study.moxi counts --to counts.csv
moxi export study.moxi counts --format biom --to counts.biom.tsv
moxi export study.moxi phylogeny --to phylogeny.nwk

# all metadata, trees and attributes as a folder of tables, or only what has a tag
moxi export study.moxi --to study_metadata
moxi export study.moxi --tagged result --to results

# everything as text, and back
moxi export study.moxi --all --to study
moxi create study2.moxi --from study
```

`moxi help create` explains the actions, and `moxi help actions` lists all their options.
`moxi help types` has the types, and `moxi help keys` the attributes that the format defines.
The exit status is 0, 1 for an error in the data or the files, and 2 for a mistake in the
arguments.

Nothing is printed unless something is wrong, but for commands whose purpose is output. With
`--verbose`, `create` and `add` say what they have found out from the files, which names they chose, and
which fields became refs. [plans/cli.md](../../plans/cli.md) has the rules in full, with those by which moxi
finds out what the rows and the columns of a table are, and which axis a column of text
refers to.

Both commands write under a temporary name in the folder of the output, check the file, and then
give it its name. When anything fails, nothing is left behind, and the file to which `add` was
to add is as it was. Programs that write the same file take turns: each waits for its turn, or
fails with `--no-wait`. With `-` as FILE, `create` writes to standard output when the file is
complete.

## Names

A matrix and a tree are called after their files, without the folder and the extensions, and so is the
axis that a table of `--metadata` or `--results` makes. The new axis of a matrix is called
`MATRIX_rows` or `MATRIX_cols`. `--name`, `--rows` and `--cols` give better names. A hierarchy is
`hierarchy1`, `hierarchy2` and so on, and so is a tree from standard input, `tree1`.

Axes, matrices, trees and hierarchies share one set of names, in which letter case does not count
([D2.1](../../spec/development.md#d21-names)). So `--on NAME` is enough to say what an attribute is for.
Names of fields are not in that set. When several axes have a field of one name, `--on AXIS FIELD` says
which is meant. A field of one side of a matrix is `--on MATRIX FIELD`, unless both sides have it.

A column whose name its axis has already, or that occurs twice in a table, becomes the field `NAME_1`,
or the next number that is free, with a warning. The options of the action still name the column as the file
has it. `--prefix` avoids such names.

## The history

`moxi add` names the older file in `derived_from`, and adds one row to the history. It has the
time, this program, the actions, and in `inputs` the hash of the file as it was before. To say more
in the row, there are `--step-citation`, `--step-input` for other moxi files that the step read,
`--step-environment` and `--step-duration`:

```sh
moxi add study.moxi --features its.tsv \
    --step-citation 10.1038/nmeth.3869 --step-duration 840
```

`moxi create` writes such a row only when one of these options is given. The history of a new file
is otherwise the table of `--history`, or that of the folder that `--from` reads. Such a table can
have the columns `citations`, `inputs`, `environment` and `duration`.

## What `add` can change

What the file has is copied without being compressed again. Its axes get no new entries, so an
identifier that is not on an axis is an error. Four things can change: an axis can get more
fields; it can become one of features, when a table of `--features` is over it; a field of text
can become a ref to an axis; and `--attr` gives an attribute another value.

A field of text becomes a ref by itself when the command makes an axis that has all of its values.
`--no-refs` on the action that makes the axis keeps the field as it is. With `--verbose`, moxi then says
what could be linked, and prints the command: `--link` makes a ref of a field of text, or of an enum. Every value
must be an identifier of the axis, or nothing is changed. Missing values stay missing.

Programs that are told no matrix use the first one of the file. `--attr default NAME` names
another.

## How text is read

[docs/newick.md](docs/newick.md) has the rules for trees and
[docs/text-form.md](docs/text-form.md) those for the folder that `export` writes and
`--from` reads. The rest is in the comments at the top of these files.

| Topic | File |
|---|---|
| The actions, what belongs to each, and how moxi finds the axes of a table | `create.c` |
| How the files become one dataset | `build.c` |
| Which axis a field of text refers to, and what the actions say with `--verbose` | `refs.c` |
| Types of columns, and how lists and missing values are written | `values.c` |
| What `create` decides about a matrix; the library does the rest | `matrix.c` |
| Attributes: owners, keys, types | `attrs.c` |
| What `export` writes | `export.c` |
| Plain tables, and the folder of them with `moxi.tsv` | `tables.c`, `folder.c` |
| SQL for three databases | `sql.c` |
| Delimited text: separators, quotes, comments, the header | `table.c` |
| BIOM tables in JSON next to other files | `biom.c` |
| BIOM tables themselves, and lineages: rank prefixes, placeholder names, names of the levels | `../moxi_biom.h` |
| Trees as tables of nodes | `newick.c` |
| Newick text | the library, `moxi_read_newick` in `../moxi.h` |

In short:

- An axis gets its entries from the action that makes it, in the order of the file.
  Later tables may lack some of them, but may not have others. A matrix that lacks
  some samples says so with a map; missing samples are not zeros. When your tables
  have different samples, begin with one that lists all of them. `--strict` refuses
  tables that lack entries.
- In a matrix, an empty cell, `NA` and `NaN` are missing (`--keep-nan` keeps
  `NaN` as a value). In metadata, an empty cell and `NA` are missing, and a
  quoted `""` or `"NA"` in a column of text is an ordinary value.
- A column of metadata has the type that fits its values, unless an option or a
  line `#moxi:types` below the header says another. A column of text becomes a ref when all
  of its values are identifiers of one axis. None is turned into an enum unless it is asked for.
- Integers and floating-point numbers are told apart by how they are written,
  not by their values. A column or a matrix in which no number has a decimal
  point or an exponent holds integers, in the narrowest type that fits. When one
  has, as in `3.0` or `1e3`, all are float64. That includes the tables of
  `biom convert --to-tsv`, which writes a count as `5.0`: `--store integer`
  stores such a matrix as integers, and `--type COLUMN integer` a column. The
  type `number` follows the same rule. Going the other way, `export` writes the
  shortest text, `5` for 5.0, and a folder keeps the types in `moxi.tsv`.
- A matrix over the same entries on both sides is stored as symmetric when it
  is. `--store` overrides that, the number type and the layout.
- The program stores a matrix in whichever way is the smallest: dense, sparse
  without its zeros, or sparse without its missing cells, which suits one that is mostly
  unknown, as in proteomics or in tests of only some pairs. `--store sparse implicit-zero`
  or `--store sparse implicit-missing` asks for one of the two. The cells read the same
  whichever it is. A BIOM table can leave out only zeros, so one of a matrix without
  its missing cells is written with every cell.
- In a column of lineages, prefixes such as `g__` are dropped, and `unclassified`,
  `unassigned`, `unidentified`, `unknown`, `ambiguous_taxa`, `NA` and empty
  names become missing values. `--hierarchy` takes fields as they are, unless
  `--clean-names` asks for the same.
- Tips are matched to the axis by name, byte for byte: underscores are not
  turned into blanks, unless `--underscores-as-blanks` is given. Axis entries may
  be missing from the tree. Tips that are not on the axis are an error unless
  `--prune` is given, which leaves branch lengths and the nodes above other
  tips alone.

## Labels and support values in Newick trees

[docs/newick.md](docs/newick.md) says which labels of internal nodes are names and
which are support values, with examples from the programs that write them.

`--node-labels name` takes every label for a name, and `--node-labels support`
every number for a support value, whatever its size. When some numbers of a tree
lie from 0 to 100 and others do not, a note says that they were taken for names.
A support value belongs to the branch above its node, so those of the root and of
tips are dropped. When a comment and a number in the label differ, the label is a
name. `0.98:g__X:0.3` without quotes is an error; `0.98:12:95` has the length 12.

`export` writes a support value as a number, a name as text (in quotes when it
begins like a number), and both as `'95:name'`. Support values outside of 0 to 100
are written as `[&support=950]`. A name such as `95:x` without a support value
cannot be told from the two in Newick text; `moxi export FILE TREE --nodes` writes a table of
nodes instead, which holds everything, and `create --tree` reads it.

## BIOM tables

`--from` reads a BIOM table, classic text or JSON (BIOM 1.0), and finds out which it is. The
samples are the columns of a classic table; one in JSON says itself which side they are. The
metadata in the JSON, and the taxonomy in the last column of a classic table, become fields and a
hierarchy. Further actions add other metadata. `--features` does not read BIOM tables.

| BIOM in JSON | moxi |
|---|---|
| ids and cells; `null` or `NaN` for a missing one | identifiers and matrix |
| `matrix_element_type` | integers or float64. `biom convert` calls counts `float`; use `--store integer` |
| metadata | fields: text, numbers, true and false, and lists of these. A column with texts and numbers becomes text. Objects, and lists of lists, are kept as their JSON text |
| the metadata `taxonomy` of the features, or else the first that is called `taxon`, `lineage` or similar | a hierarchy, by the same rules as in text. `--ranks` names its levels. When a value is neither text nor a list of names, it is an ordinary field |
| two metadata whose names differ only by letter case | the second gets a number after its name, with a warning |
| `id`, `comment` | the attributes `identifier` and `comment` |
| `type` | `feature_type` of the features, unless it is `OTU table` |
| `generated_by`, `date`, `format` | not kept: they are about that file |

`export --format biom` writes a matrix as a classic table with its taxonomy, and `--format biom json` as BIOM
1.0 with the metadata of its samples and features. Not in it, because BIOM has no place for them:
other matrices, trees, other hierarchies (their levels are ordinary metadata), the history,
other attributes, and samples and features that the matrix does not cover. Enums are written as
their text, dates as text, and references as the identifiers that they stand for.

## Tables and folders

`moxi export FILE NAME` writes one object as a table, and `--to DIR` writes a folder with a table for
every object that is asked for. Each file is called after its object, since names are unique in a
dataset:

```
study/
  samples.tsv  asvs.tsv  patients.tsv     the axes, with their fields
  counts.tsv  its.tsv                     the matrices
  phylogeny.nwk
  attributes.tsv  history.tsv  moxi.tsv
```

The tables are plain: one line with the names of the columns, tabs, `NA` for what is missing, and no
comments. `readr::read_tsv("study/samples.tsv")` and `pandas.read_csv("study/samples.tsv", sep="\t")`
read them as they are. A ref is the identifier that it points to, so tables can be joined on it.

`moxi.tsv` says what a plain table cannot: what each file is, and the type of every column.
[docs/text-form.md](docs/text-form.md) describes it. A folder can also be written by hand; what is left out is
chosen as for single tables. [tests/data/everything](tests/data/everything) has one of everything.

`moxi create FILE --from DIR` makes a new file, with a new `file_written` and `file_writer`, and names
the original in `derived_from`. When nothing in the folder was changed, `--reencode` keeps these
attributes and `file_author` as they were, and `moxi dump` then prints the same for both files, but for
the hash.

## SQL

`--format sql` writes statements that make a database, for SQLite, DuckDB and PostgreSQL alike:

```sh
moxi export study.moxi --all --format sql --to study.sql
sqlite3 study.db < study.sql
duckdb study.duckdb < study.sql
psql -v ON_ERROR_STOP=1 -f study.sql mydatabase
```

R reads the database with `dplyr::tbl(DBI::dbConnect(RSQLite::SQLite(), "study.db"), "samples")`.

| In the file | In the database |
|---|---|
| an axis | a table with its name. `id` is the primary key, and the fields are columns |
| a field | `TEXT`, `BIGINT`, `DOUBLE PRECISION`, `BOOLEAN`, `DATE`, or `TIMESTAMP` in UTC. Enums are text. Integers from 2^63 on are `NUMERIC(20, 0)`, which SQLite rounds. Dates are text when one of the column is not in the years 1 to 9999. Reasons for missing values are a column such as `age (reason)` |
| a ref | a foreign key |
| a list of refs | a table of pairs, `samples_drugs` for the field `drugs` of `samples` |
| another list | its text, `[a;b;c]` |
| a matrix | a table of row, column and `value`, with a foreign key to each axis. It has the stored cells. For a sparse matrix, `moxi_attributes` says with the key `moxi:cells_not_listed` whether the others are `0` or `missing` |
| a matrix with `--wide` | a table with a column for each entry of one axis, which `--cols samples` chooses. An error when there are more than 1,000 numbers in a row, or when the identifiers cannot be names of columns |
| the fields of one side of a matrix | `MATRIX_attached_rows` or `MATRIX_attached_cols` |
| a tree | a table with `node`, `parent`, `tip`, and `length`, `label` and `support` when it has them |
| attributes | `moxi_attributes`, with the columns `kind`, `object`, `field`, `key`, `type` and `value` |
| a hierarchy | rows of `moxi_attributes` with the keys `moxi:axis`, `moxi:level` and `moxi:confidence` |
| the history | `moxi_history` |

- The three databases have different limits, and the script keeps to all of them. PostgreSQL cuts a
  name after 63 bytes, takes 1,600 columns, and keeps a row within 8,160 bytes, about 1,000 numbers.
  SQLite takes 2,000 columns, and keeps names that begin with `sqlite_` for itself. PostgreSQL also has
  `xmin` and a few other columns in every table, and calls indexes `TABLE_pkey`. An object or a field
  whose name does not fit gets another one, and a row of `moxi_attributes` with the key
  `moxi:sql_name` gives it.
- A foreign key leads to a table that the script has filled before. A ref to its own axis, the parent of
  a node, and the last ref of a circle of axes have none.
- `NaN` and the infinities are the text `NaN`, `Infinity` and `-Infinity` in SQLite, which has no
  literals for them. R takes a column with such a value for one of text when it reads from SQLite.
- A ref to an axis that is not exported is plain text.
- Some versions of SQLite, 3.46 among them, read some decimal numbers as the double next to the right one. The
  script has all digits that are needed; the difference is in the 16th.

## Limits

- BIOM files in HDF5 (BIOM 2.x) are refused; convert them with
  `biom convert --to-json`.
- A matrix is written as text with all its cells, also when it is sparse, unless `--long` is given.
- Axes, the sides of a matrix, and trees have at most 2^32 - 2 entries or nodes.
