# Names

How objects are named, in the format and in everything that makes files. Done in this repository. What
remains is in mieco.

## The rule

- Axes, matrices, trees and hierarchies share one set of names: no two of them have the same one. So a name
  alone says what is meant, and can be the name of a file or of a table in a database.
- Letter case does not tell two names apart: a matrix `Proteins` and an axis `proteins` cannot both be in a
  file. This goes for the 26 letters of ASCII; other letters are compared as they are, so that nobody needs
  tables of Unicode. The name is stored as the user wrote it, and a lookup by name is exact.
- Names of fields are not in that set: `samples.subjects` can refer to the axis `subjects`. Within one
  axis, one side of a matrix, or the history they are unique, and letter case does not count there either.
- `samples`, and `sample`, in any letter case are the axis of the samples and nothing else.
- `MATRIX_attached_rows` and `MATRIX_attached_cols` stand for the fields that the rows or the columns of a
  matrix have of their own. No object is called so when there is such a matrix.

The rule is [D2.1](../spec/development.md#d21-names) of the specification. The library refuses other files
when it writes, opens or validates one. `moxi_same_name()` compares two names.

## Names that are made

| What | Its name when the user gives none |
|---|---|
| a matrix | that of its file, without the folder and the endings |
| the new axis of a matrix | `MATRIX_rows` or `MATRIX_cols` |
| the axis that a table of `--metadata` or `--results` makes | that of its file |
| a tree | that of its file, or `tree1`, `tree2` and so on: the first number that nothing is called by |
| a hierarchy | `hierarchy1`, `hierarchy2` and so on |
| a column whose name its axis has already, or that occurs twice in its table | `NAME_1`, `NAME_2` and so on, with a warning |

R and Python follow the same rules, where a name is left out.

## Naming something on the command line

- `--on NAME` is the axis, matrix, tree or hierarchy of that name, or when there is none, the only field of
  that name. `--on OWNER FIELD` is the field of that axis or matrix.
- A field that the rows and the columns of one matrix both have cannot be told apart this way. The program
  says so; R and Python can.
- `--metadata FILE --on MATRIX` is about the rows or the columns of the matrix; the identifiers say which.
  For a matrix over one axis twice they cannot, and the program refuses.

Decided by the owner on 2027-01-01.
