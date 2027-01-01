# SQL for a moxi file, and what else could be a file of its own

Proposed 2027-01-01, agreed by the owner as a task for after the command line's revision
([cli.md](cli.md), section 5). Nothing is implemented.

## 1. `schema.sql` beside the exported tables

`moxi export FILE --all DIR` already writes every table of a file as delimited text. With
`--sql DIALECT`, the folder also gets a `schema.sql` that makes a database of it. No `INSERT`
statements and no database file: the tables are loaded in bulk by the database's own reader, and moxi
does not come to depend on a database.

| In the file | In SQL |
|---|---|
| an axis | a table; the identifier is its primary key |
| a field | a column |
| a ref | a foreign key |
| a list of refs | a table of pairs |
| a matrix | a long table of row, column and value, with foreign keys to both axes; only the stored cells of a sparse matrix |
| a tree | a table of nodes, each with its parent |
| a hierarchy | rows in the table of attributes (SQL has nothing like it) |
| attributes | one table of object, key and value |
| the history | a table of steps |

- **Dialects.** DuckDB first, since it reads the tables directly and is what an analyst reaches for.
  SQLite and PostgreSQL after it. Each dialect has a test that loads the result and counts the rows.
- **Matrices.** A dense matrix of 3,000 by 20,000 is 60 million rows in long form. `--no-matrices`
  leaves them out; the statement for each is written as a comment then.
- **Names.** A name of the file may hold nearly any character. Every name is quoted by the rules of
  the dialect, and a test has names with quotes, blanks and other letters.
- **One way.** The way back into moxi is the folder itself (`create --from DIR`).

### Where the code lives

`c/moxi_sql.c` and `c/moxi_sql.h`, beside `moxi_biom.c`: a function that writes the schema for an open
file to a stream. It uses only what `moxi.h` declares, so a project that copies `moxi.c` alone gets
none of it, and one that wants it adds the two files. The program calls it from `export`. R, Python
and mieco do not get it unless they ask.

## 2. What else could be a file of its own

See [modules.md](modules.md), which measured it. In short: `moxi_sql.c` is an add-on on `moxi.h`
alone, as planned here. The editing of a dataset cannot be one, since it needs the inside of `moxi.c`;
it can be a file that `moxi.c` includes. Validation, the lock and the text tables of the program are
not worth a file.
