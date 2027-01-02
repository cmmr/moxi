# `moxi export`

What the command writes, and why it is so. Done in this repository. `moxi help export` has all options,
[c/cli/docs/text-form.md](../c/cli/docs/text-form.md) the folder of tables, and
[c/cli/README.md](../c/cli/README.md#sql) the SQL.

```
moxi export FILE [WHAT...] [--format FORMAT] [--to PATH]
```

## What

Names are unique in a file ([names.md](names.md)), so WHAT is mostly names:

| WHAT | Writes |
|---|---|
| `NAME...` | the axes, matrices, trees and hierarchies of those names. They stand before the options |
| `--metadata [AXIS...]` | the tables of all axes, or of these. `--fields NAME...` picks columns when there is one |
| `--features` | every matrix that has a feature axis |
| `--tagged KEY [VALUE]` | everything that has this attribute with this value, or with the value true. Of a tagged field, a table of its axis with the identifiers and such fields only. Repeatable |
| `--attr`, `--history` | the attributes of the file and of everything in it; the processing steps |
| `--all` | everything |

Without WHAT, it is everything but the matrices, which are large. A matrix comes when it is named, tagged,
or with `--features` or `--all`, and brings the fields of its rows and columns. A hierarchy is its levels: the
table of its axis with these fields.

Nothing in a file says what is a result. Who wants to export results together tags them when adding them
(`--tag result`), and exports with `--tagged result`.

`--long` and `--wide` say how matrices are written. Long is a table of row, column and value, with a line for
each stored cell. Wide has a column for each entry of one axis. Without names they are for all matrices;
those that they name are written in any case, next to what WHAT says. Left out, text is wide and SQL is
long. `--cols samples` puts the samples into the columns, and otherwise they are in the rows.

`--to` refuses a folder or a file that exists. `--force` writes over it; of a folder, it removes the files of
the older export and no others. One object without `--to` goes to standard output.

## Formats

**`tsv`**, when `--format` is left out: a flat folder with one file for each object, called after it, and
`attributes.tsv`, `history.tsv` and `moxi.tsv`. The tables are plain, so that `readr` and `pandas` read them
as they are: one line with names, tabs, `NA` for what is missing, and refs as identifiers on which tables can
be joined. What a plain table cannot say is in `moxi.tsv`: for every file its object, and for every column
its type. `moxi create FILE --from DIR` reads the folder, and with `--reencode` makes the same file again.

**`sql`**: one script of `CREATE TABLE` and `INSERT` statements that SQLite, DuckDB and PostgreSQL all take,
without an option for the dialect. It keeps to the limits of all three: names of 63 bytes, 1,600 columns, and
rows of 8,160 bytes, about 1,000 numbers, in PostgreSQL. A wide matrix that is larger is an error that names
`--long`. `c/cli/tests/check_sql.py` loads the scripts into the databases and compares every value.

**`biom`**: one matrix, as a classic BIOM table or as JSON.

## Newick text

The library reads and writes it ([c/cli/docs/newick.md](../c/cli/docs/newick.md)), so the program, R and
Python take the same trees and write the same text. The reader began as a port of the one of mieco, which has
its own and needs no change.

## Not done

- **A database file.** SQLite's source is 30 times that of moxi (9.8 MB in one file), and everybody who would
  open the database has SQLite already: `sqlite3 study.db < study.sql` makes it. Should one step be wanted, a
  build option could link the SQLite of the system, or the packages could use RSQLite and `sqlite3` where these
  are installed.
- **Arrow and Parquet files.** Their library is larger still. Arrays in memory have Arrow's layout already, so
  the place for it is a function `to_arrow()` of the R and Python packages, for users who have Arrow.

Decided by the owner on 2027-01-01.
