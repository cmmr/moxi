# Names are unique in the whole file

Decided by the owner, 2027-01-01. Nothing is implemented.

## The rule

- The names of axes, matrices, trees and hierarchies are one set. No two of them may be the same, and
  letter case does not tell two names apart: a matrix `Proteins` and an axis `proteins` cannot both be
  in a file. (Today names are unique within one kind, trees and hierarchies within one axis, and are
  compared byte for byte.)
- Field names are not in that set. They stay unique within their owner, and a field may have the name
  of an axis (`samples.subject` and the axis `subject` are fine).
- So `samples`, in any letter case, is the sample axis and nothing else: no matrix, tree or hierarchy
  has that name.
- "Letter case" means the 26 letters of ASCII. Other letters are compared as they are, so that the
  library needs no tables of Unicode. (Proposed; say if it should be more.)
- The name is stored as the user wrote it. Only the comparison ignores case.

## What follows

- **Spec:** D-rules for axes, matrices, trees, hierarchies; the sentence "an axis and a matrix may
  have the same name" goes. Invalid files for the corpus: the same name twice across kinds, and names
  that differ by case.
- **Library:** the writer refuses, validation refuses. Lookups by name stay exact.
- **The program:**
  - A matrix is called after its file when `--name` is left out. A new axis that a matrix brings is
    called `MATRIX_rows` or `MATRIX_cols` when `--rows` or `--cols` does not name it:
    `--features proteins.tsv` makes the matrix `proteins` over `samples` and `proteins_cols`.
    The README keeps `--cols asvs` and the like where a better name is at hand.
  - `--metadata FILE` and a table of `--results FILE` still call a new axis after the file; that is
    not a matrix.
  - A tree is called after its file when `--name` is left out, under `--tree` and under `--results`.
    There is no built-in name `phylogeny`. The README's `tree.nwk` becomes `phylogeny.nwk`, so that the
    tree keeps its name there. A tree from standard input needs `--name`.
  - A hierarchy comes from no file. `taxonomy` stays its name when `--name` is left out, which serves
    once in a file. (Open: the owner spoke of trees only.)
  - What an attribute is for (`--attr KEY VALUE... --on ...`) needs one option only:
    - `--on NAME`: the axis, matrix, tree or hierarchy of that name; when there is none, the only
      field of that name.
    - `--on OWNER FIELD`: the field of that axis or matrix, for a field name that several owners have,
      or that is also the name of an object.
    - All `--on-*` options for attributes go: `--on-matrix`, `--on-axis`, `--on-field`, `--on-tree`,
      `--on-hierarchy`, `--on-axis-field`, `--on-axis-tree`, `--on-axis-hierarchy`,
      `--on-matrix-axis-field`, `--on-matrix-side-field`. `--on-history-field` stays, since the
      history is no object with a name.
    - A matrix whose rows and columns both have a field of the same name cannot be told apart this
      way. The program says so and names R and Python, which can. The format still allows it.
  - `--metadata FILE --on MATRIX` replaces `--on-matrix-side MATRIX SIDE`: the identifiers of the
    table say whether it is about the rows or the columns. For a matrix over one axis twice they
    cannot, and the program names R and Python again.
- **Export:** a file name or a table name in SQL is the name of the object, with no clash on systems
  and databases that ignore case.
- **R and Python:** the same refusals; defaults that call a matrix and its axis alike go. A tree
  has no file there, so its name has to be given; the default `phylogeny` goes.
- **mieco:** to be checked for files in which a matrix, an axis or a tree share a name (results are
  the likely place), then the sync.
