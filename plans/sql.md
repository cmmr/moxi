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

The rule that `moxi_biom.c` already follows: **a part can be a file of its own when it needs only the
public functions of `moxi.h`.** A part that needs the inside of `moxi.c` stays there, behind a
switch like `MOXI_NO_WRITER`, since a shared private header would be one more thing to copy and to keep
in step.

To be looked into when this task starts (sizes are of `moxi.c` at 0.8.0, about 7,500 lines):

| Part | Lines, about | Today | Could become |
|---|---|---|---|
| BIOM | 1,900 | `moxi_biom.c` | stays; it is the model |
| a dataset changed and written again: rows, columns and tips that move, a field that becomes a ref | 1,100 | in `moxi.c`, under the writer | `moxi_edit.c` if the public functions suffice; else a switch `MOXI_NO_EDIT`. A reader that vendors moxi, and a writer that only writes new files, need none of it |
| full validation | 300 | in `moxi.c`, in the reader | a switch `MOXI_NO_VALIDATE`; it walks the inside of a file and cannot move out |
| Newick, tables of text, the folder of `export --all` | 2,600 | in the program (`c/cli`), so no one but the program has them | `moxi_text.c`, if the R and Python packages would use it in place of their own readers. To be checked: what they do today |
| the lock between writers | small | `MOXI_NO_LOCK` | stays |
| zstd | — | `MOXI_NO_ZSTD`, and the decoder alone for readers | stays |

For each candidate, the work begins with a count: how many lines leave `moxi.c`, what a copy without
the part loses, and which tests show that both builds work. A part moves only when that count is
worth a second file.
