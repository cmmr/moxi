# `moxi export`: the words of `add`, tables that other tools read, and SQL

Agreed with the owner 2027-01-01 (the five points of section 5, and `--long` and `--wide`). Nothing is
implemented.

## 1. The command

```
moxi export FILE [WHAT...] [--format FORMAT] [--to PATH]
```

Names are unique in the whole file ([names.md](names.md)), so WHAT is mostly names:

| WHAT | Writes |
|---|---|
| `NAME...` | the axes, matrices, trees and hierarchies of those names |
| `--metadata` | the table of every axis: identifiers and fields |
| `--features` | every matrix that has a feature axis |
| `--tagged KEY [VALUE]` | everything that has this attribute with this value; with the boolean true when VALUE is left out. Repeatable. For tagged fields: a table of their axis with the identifiers and those fields only |
| `--attr` | the attributes of the file and of everything in it |
| `--history` | the processing steps |
| `--all` | everything, matrices too |

With no WHAT at all: everything but matrices. A matrix is written only when it is named, tagged, or
`--features` or `--all` is given.

`--to` refuses a folder or a file that exists. `--force` writes over it.

`--tag KEY [VALUE]` of `create` and `add` is for every action that adds something, and tags all that
the action adds: the matrix, an axis that it makes, the tree, and the fields. (It was for fields
only.)

The fields that belong to one side of a matrix are the table `MATRIX_attached_rows` or
`MATRIX_attached_cols`, as a file and in SQL. These names are therefore taken: no object may have a
name that is a matrix's name followed by `_attached_rows` or `_attached_cols`.

Nothing in a file says what is a result, and `--results` of `add` sets no mark (the owner,
2027-01-01, withdrawing the attribute `result` that was agreed earlier that day). Who wants to export
results together tags them when adding them (`--tag result`) and exports with `--tagged result`.

`--long [MATRIX...]` and `--wide [MATRIX...]` say how matrices are written, in tables of text and in
SQL. Long is a table of row, column and value, with a line for each stored cell. Wide is the matrix as
a table, with a column for each entry of one axis. Without names they are for every matrix that the
command writes; with names, for those, and a matrix that is named there is written even when no WHAT
asks for it. When left out: wide for tables of text, long for SQL. Wide in SQL is an error when the
matrix has more columns than the databases take (PostgreSQL 1,600, SQLite 2,000 as it is built by
default), and the message names `--long`.

Other options: `--cols samples` or `--rows samples` for which way a matrix lies (samples are in the
rows when left out); `--fields NAME...` after `--metadata AXIS` for some columns only; `--sep`.

Gone: `--matrix`, `--fields` as an action, `--tree` as an action, `--attributes`,
`--samples-in-columns`.

## 2. Formats

### `--format tsv` (when left out): a folder of tables

`--to DIR`. One object, one file, named after the object. Names are unique in the whole file
([names.md](names.md)), so one flat folder serves:

```
study/
  samples.tsv  asvs.tsv  subjects.tsv  runs.tsv  proteins.tsv  metabolites.tsv     axes
  16s.tsv  proteomics.tsv  metabolite_runs.tsv  metabolite_means.tsv               matrices
  pcoa.tsv  pcs.tsv  drug_effect.tsv                                               results
  phylogeny.nwk
  attributes.tsv  history.tsv  moxi.tsv
```

- `attributes.tsv`, `history.tsv` and `moxi.tsv` are moxi's own. An object with one of these names
  gets `%` before its file name, and `moxi.tsv` says so.
- Every table is plain: one header line, tabs, `NA` for missing, no comment lines.
  `readr::read_tsv("study/metadata/samples.tsv")` and `pandas.read_csv(..., sep="\t")` read it as it
  is. A ref is the identifier that it points to, so tables join on it.
- What a plain table cannot say goes into `moxi.tsv`: for every file its object, and for every
  column its type, and the axis of a ref. `moxi create --from DIR` reads it and makes the same file
  again. Without `moxi.tsv`, the folder is still a set of ordinary tables.
- A name that cannot be a file name (`/`, `:` and the like) is written with `%XX`; `moxi.tsv` has
  the true name.
- One object and no `--to`: the table goes to standard output (`moxi export study.moxi --metadata
  samples`).

### `--format sql`: one file

`--to study.sql`, or standard output. `CREATE TABLE` for every table, then its rows as `INSERT`
statements, in one transaction. It is written so that SQLite, DuckDB and PostgreSQL all take it
(`sqlite3 study.db < study.sql`): quoted names, the types `TEXT`, `BIGINT`, `DOUBLE PRECISION`,
`BOOLEAN`, `DATE`, several rows to an `INSERT`.

| In the file | In SQL |
|---|---|
| an axis | a table named after it; the identifier is the primary key, the fields are columns |
| a ref | a foreign key |
| a list of refs | a table of pairs |
| a matrix, when asked for | long: a table of row, column and value, with a foreign key to each axis; only the stored cells of a sparse matrix. With `--wide`: a table with the row as its key and a column for each entry of the other axis |
| a tree | a table of nodes, each with its parent, length and support |
| a hierarchy | rows in `moxi_attributes` |
| attributes | `moxi_attributes`: object, key, value |
| the history | `moxi_history` |

Tables are written in an order in which every foreign key finds its table. Names are unique in the whole file, so every table has the name of its object.

### `--format biom`

As today, for one matrix of features.

### SQLite and Arrow files: not now

Measured on 2027-01-01 with SQLite 3.55.0 and gcc 13.3:

| | SQLite's one-file source | moxi's library | zstd as copied |
|---|--:|--:|--:|
| source | 9.8 MB, 276,609 lines (2.5 MB compressed) | 0.3 MB, 7,500 lines | |
| compiled, `-O2` | 1,058 KB | 180 KB | 583 KB |
| compiled, `-Os`, options left out | 686 KB | | |
| time to compile | 20 s | 2 s | |

- It is in the public domain, so the licence allows copying it.
- It would be 30 times moxi's own source, in the repository and in every source package that carries
  the program. mieco's CRAN tarball (5.7 MB of 10) could not carry it; mieco does not build the
  program, so only moxi's repository and the Python wheel would grow.
- Writing alone needs all of it: there is no smaller build that only writes. A writer of our own for
  SQLite's file format is possible (pages, B-trees, an index for every primary key), perhaps 1,500
  lines, and every one of them a place for a file that SQLite then refuses.
- Reading a database into moxi needs all of SQLite in any case.
- Everyone who would open the database has SQLite already: the `sqlite3` program, Python's standard
  library, R's RSQLite, DuckDB. `sqlite3 study.db < study.sql` makes the database from the dump, and
  `dbplyr` then reads it: `tbl(DBI::dbConnect(RSQLite::SQLite(), "study.db"), "samples")`. dbplyr
  reads databases, not `.sql` files and not tables of text; for those, plain dplyr with readr.

Proposed: no SQLite inside moxi. If a database file in one step is wanted later, the cheapest ways
are a build option that links the system's SQLite, as the system's zstd can be linked today, or
functions in the R and Python packages that use RSQLite and `sqlite3` when they are installed.

Arrow: moxi's arrays already have Arrow's layout in memory, which is for handing them to Arrow
without copying. An Arrow or Parquet *file* is something else: it needs Arrow's metadata format,
and Parquet its own encodings and compression. The library that does it is far larger than SQLite.
Who uses Arrow has pyarrow or R's arrow installed, so the place for it is a function of the Python
and R packages that hands the arrays over (`to_arrow()`), not the program. It is worth having for
Python users (polars, DuckDB and pandas take Arrow tables), and can wait.

## 3. Newick in the library, for Python

Python's package writes Newick and cannot read it; the program has a reader (`c/cli/newick.c`, about
950 lines), and mieco's core has one (`src/core/`, MIT, the same owner). The owner's direction: copy
mieco's parser into moxi. The worker compares the two first and reports what the program's reader does
that mieco's does not (`--node-labels`, `--underscores-as-blanks`, quotes, a table of nodes), so that
nothing the program can do today is lost. With one library for all, the reader and the writer of
Newick are then two functions of `moxi.c`, and:

- Python gets `add_tree(newick=...)` and `read_newick()`, with the program's options (`prune`,
  `rooted`, `node_labels`, `underscores_as_blanks`).
- R gets the same for text, beside `phylo`, so that it needs no ape to read a tree file.
- The program calls the library. Python's own `to_newick()` goes, so that all three write the same
  text.
- mieco has its own reader of trees and changes nothing.

## 4. Order of work

0. Names unique in the whole file ([names.md](names.md)), since file names and table names rest on it.
2. `export` with the new words, and the folder with `moxi.tsv`; `create --from DIR` follows.
3. `--format sql`, with a test that loads the dump into SQLite and into DuckDB and counts the rows.
4. Newick in the library; Python and R.

## 5. Decided by the owner (yes to all five, 2027-01-01)

1. The attribute `result`, set by `--results`: agreed, then withdrawn the same day. Objects are
   exported by name, by `--metadata`, by `--tagged`, or with `--all`.
2. Folders by purpose in the export of tables: agreed at first, then withdrawn the same day for one
   flat folder, since names became unique in the whole file.
3. Types and refs in one `moxi.tsv` beside plain tables, in place of a line of types in each table?
   Recommended: yes; it is what makes readr and pandas read the tables as they are.
4. One SQL dialect that SQLite, DuckDB and PostgreSQL all take, and no `--dialect`? Recommended: yes,
   until a database refuses it.
5. No SQLite and no Arrow inside moxi for now? Recommended: yes, for the reasons above.
