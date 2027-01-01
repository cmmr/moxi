# The command line, the axis `samples`, and no structural keys

Decided by the owner on 2027-01-01. This is the plan of record. On the same day, the actions got names
for the purpose of a file (`--features`, `--metadata`, `--tree`, `--results`), and refs are made by
themselves. Every value is an argument of its own, so that it is clear which words belong to moxi and
which to the user. What can be found out from the files is not asked for.

The work has four stages: the structural keys go; the sample axis gets its one name; `create` and
`add` get a new grammar; the R and Python packages and the documents follow. moxi is in development,
so no old syntax stays as an alias, and every test and example file is written again.

## 1. No structural keys

`subject_key`, `time_key` and `batch_key` are removed from the format, the library, the program and
the packages. They were not required, so a program could not count on them, and where they were
present it could not trust that they had been set correctly. Subjects, times and batches are ordinary
fields. A subject can be text, an enum or a ref to an axis of subjects, like any other field.

An attribute called `subject_key` is now one that the format does not register. A user may write it,
and it means nothing to moxi.

## 2. The axis `samples`

- Axis 0 of a file is the sample axis, and its name is `samples`. A file in which axis 0 has another
  name is invalid. So is one in which another axis is called `sample` or `samples`, in any letter case.
- On input (the command line, R, Python, the folder that `create --from` reads), `sample`, `samples`,
  `Samples` and `SAMPLE` all mean axis 0. A writer stores `samples`. A reader compares names as they
  are, and never handles other spellings.
- Output and documents say `samples`, as in `samples.day` and `4 x 3 (samples x asvs)`.
- The sample axis cannot be renamed.
- One recommendation, which nothing enforces: name axes in the plural (`subjects`, `runs`, `asvs`) and
  fields in the singular. `samples.subject` refers to `subjects`, and `runs.sample` to `samples`.

## 3. The command line

### Grammar

```
moxi create FILE ACTION...     FILE must not exist
moxi add    FILE ACTION...     FILE must exist
```

Both take the same actions. An action begins with its flag, which says what a file is for. The options
after it, up to the next action, belong to it. Every value is an argument of its own, so the usual
quoting of the shell is all that a name with blanks, commas, colons or equal signs needs. What moxi
defines is a command or begins with `--`; what the user chose stands there as it is. The one reserved
name is `samples` (or `sample`).

| Action | What the file is | What it becomes | Options |
|---|---|---|---|
| `--features FILE` | a table of measurements | a matrix. An axis that it makes is a feature axis | `--name N`, `--rows AXIS`, `--cols AXIS`, `--store WORD...`, `--keep-nan`, `--no-refs` |
| `--metadata FILE` | a table about entries | fields of the axis that its identifiers match, or a new axis when they match none | `--on AXIS`, `--name N`, `--prune`, `--on-matrix-side MATRIX SIDE`, [options of fields](#options-of-fields) |
| `--tree FILE` | a tree that is data, such as a phylogeny: Newick text or a table of nodes | a tree | `--on AXIS` (the only feature axis when left out), `--name N` (`phylogeny`), `--prune`, `--rooted`, `--unrooted`, `--node-labels WORD`, `--underscores-as-blanks` |
| `--results FILE` | what was computed | a matrix, an axis or a tree; see [Results](#results) | `--name N`, and those of what it becomes |
| `--from PATH` | a BIOM table (JSON or classic text), or a folder that `export --all` wrote | everything in it | `--name N`, `--cols AXIS`, `--store WORD...`, `--keep-nan`, `--ranks NAME...` for BIOM; `--reencode` for a folder; `--prefix TEXT`, `--no-refs` |
| `--history FILE` | a table of steps, for `create` alone | the history | types of columns |

| Action | What it does | Options |
|---|---|---|
| `--hierarchy LEVEL...` | fields, from broad to narrow, become the levels of a classification | `--on AXIS` (the only feature axis), `--name N` (`taxonomy`), `--level-confidence LEVEL FIELD`, `--clean-names` |
| `--link FIELD` | a field of text or an enum becomes a ref | `--to AXIS` (needed), `--on AXIS` (the only axis that has such a field) |
| `--attr KEY VALUE...` | an attribute, with one value or several for a sequence | [what it is for](#what-an-attribute-is-for) (the file), `--as TYPE` (the registered type, or text), `--sequence` |

A name that is left out is that of the file without its extensions. Actions that read a table also take
`--sep CHAR` and `--no-quotes`.

`--features` reads plain tables of numbers and nothing else. It refuses a tree, a BIOM table and a table
with columns of text, and names the action for each. `--from` reads BIOM, with the metadata and the
taxonomy that the table has.

Options of the command are about the whole file and can stand anywhere after FILE: `--step-citation`,
`--step-input`, `--step-environment`, `--step-duration`, `--derived-from`, `--file-written`,
`--compression`, `--chunk-cells`, `--strict`, `--no-wait`.

#### Options of fields

They are for `--metadata`, and for a table of `--results`.

| Option | Meaning |
|---|---|
| `--type COLUMN TYPE`, `--enum COLUMN LEVEL...`, `--ordered COLUMN LEVEL...`, `--reason COLUMN FIELD` | the type of a column |
| `--ref COLUMN AXIS`, `--ref-list COLUMN AXIS` | the column has identifiers of an axis, which can also come later in the command |
| `--no-refs` | [no refs by themselves](#refs) |
| `--ranks NAME...` | names for the levels of a column of lineages |
| `--tag KEY [VALUE]` | every field that the action adds gets this attribute. Without VALUE it is the boolean true. A registered key keeps its type. Repeatable. An `--attr` for one of the fields wins |
| `--prefix TEXT` | the text is put before the name of each field, with nothing between: `--prefix deseq2_` gives `deseq2_p_value`. Also for `--from` |

The options of an action name a column as the file has it. Later actions, `--hierarchy` and `--link` among
them, name the field as it is stored, with its prefix. The hierarchy that a column of lineages makes is
called `taxonomy` with the prefix before it.

A field whose name the axis already has is an error that says to rename the column or to give `--prefix`.
The one exception is a BIOM table whose metadata or taxonomy the axis already has: they are left out with a
warning, since several tables of a study often repeat them.

#### What an attribute is for

Without an option, `--attr` is for the file. Three kinds of options name something else:

| Option | What it searches | Example |
|---|---|---|
| `--on NAME` | everything that can have an attribute: matrices, axes, fields, trees and hierarchies | `--attr value_type count --on 16s` |
| `--on-matrix NAME`, `--on-axis NAME`, `--on-field NAME`, `--on-tree NAME`, `--on-hierarchy NAME` | things of one kind. `--on-field` looks at the fields of every axis and of the rows and columns of every matrix | `--attr unit umol/L --on-matrix metabolites`, where `metabolites` is an axis, too |
| `--on-axis-field AXIS FIELD`, `--on-matrix-axis-field MATRIX AXIS FIELD`, `--on-matrix-side-field MATRIX SIDE FIELD`, `--on-axis-tree AXIS NAME`, `--on-axis-hierarchy AXIS NAME`, `--on-history-field FIELD` | nothing: they say where it is | `--attr unit days --on-axis-field samples day` |

The name of an option says what its values are, in order. SIDE is `rows` or `cols`. It is for a matrix
with the same axis on both sides, such as one of distances, where the axis does not say which side is
meant.

The first two must find exactly one thing. When they find several, the error lists each of them with the
shortest option that selects it. When they find none, the error says what was searched.

`--link FIELD` follows the same rule: without `--on AXIS`, exactly one axis must have a field of that
name.

### Detection

A side of a table **matches** an axis when every one of its identifiers is on the axis. It may lack
some of them: a matrix with three of four samples matches, and says `part of 4 x 2` in `moxi info`. It
may not have others. An axis gets its entries from the action that makes it and no more later, in
`create` as in `add`. A study whose tables have different samples therefore begins with the table that
lists all of them, and the error about an unknown sample says so.

`--features`:

1. `--rows` and `--cols` always win. A name that exists is that axis, and it is an error when the side
   does not match it: the message shows the first identifiers that differ. Another name makes a new axis.
2. In a file without samples, the rows are the samples, unless an option says that the columns are.
3. A side that matches `samples` is the samples. One that matches one other axis is that axis. One that
   matches several other axes is an error that asks for the option.
4. When both sides match the samples, or both match the same axis, they must have the same identifiers:
   the matrix is then over that axis twice, as one of distances is. Otherwise it is an error.
5. When one side has an axis by now, the other makes a new one, called after the matrix. If some of its
   identifiers, but not all, are on an axis, that is an error, since it is more often a mistake than a
   new axis; `--cols NAME` makes one.
6. When neither side has one, it is an error that names `--rows` and `--cols`.

`--metadata`:

1. `--on AXIS` gives fields of an axis that exists, and `--name N` a new axis.
2. When every identifier is on one axis, the columns become its fields. Several axes are an error that
   asks for `--on`.
3. When none is on an axis, the table makes a new one. When only some are, it is an error. `--prune`
   leaves out the other rows.

Two kinds of axes that tables of `--results` make are not looked at, here and for refs, because their
identifiers say nothing of their own: an axis with the same identifiers as the axis to which it refers (one
row of tests for each ASV), and one whose identifiers are the numbers of its rows. An option can name them.

Every action that reads a file gets one line with what was detected:
``proteins.tsv: rows are the samples (3 of 4), columns are a new feature axis `proteins` (2)``. The lines are
printed at the end of the command, or before its error, since they name the [refs](#refs).

### Feature axes

No rule guesses whether an axis is one of features. One that `--features` makes is, and one that
`--metadata` or `--results` makes is not. An axis that is there, in the file or from an earlier action, turns
into a feature axis when `--features` uses it as the features of a table. This happens once and is never
undone. It is for a table in which nothing else is a feature: beside the samples, the other axis turns. When
neither side is the samples, a new axis or one that has the flag is the features already, and so runs do not
turn. When there is none, the axis of the columns turns, or that of the rows when only the columns refer to
samples. `--from` treats the features of a BIOM table in the same way.

### Results

`--results` never adds fields to an axis that exists; that is what `--metadata` is for (alpha diversity is
`--metadata alpha.tsv --tag result`). moxi sees from the file what it is:

- **A tree**, when it is Newick text. It is over the axis that its tips match, with the samples first, and
  has the name of the file. `--on` is needed when several axes match. The options of `--tree` apply.
- **A matrix**, when the rows and the columns each have an axis: given by `--rows` or `--cols`, or detected.
  The options mean what they mean for `--features`. A new axis is not a feature axis. An ordination is
  `--results pcoa.tsv --cols pcs`; a table of distances needs no option.
- **A table**, otherwise ([U6](../spec/standard-usage.md#u6-results)): a new axis, not a feature axis, called
  after the file or by `--name`, with an entry for each row and the columns as its fields.
  - Its columns of text become refs as described under [Refs](#refs): the first column, which says what a
    row is about, and any other (the two samples of a comparison).
  - The identifiers of the new axis are the values of the first column when they are unique, and the numbers
    of the rows when they are not (a row for each feature and term). A first column that is on no axis and is
    unique is only these identifiers (a row for each term of a model), and no field. One that repeats itself
    stays a field of text.
  - A first column without a name, as R writes it, gets the name of the axis that it refers to. When it has
    only the numbers of the rows, it is left out.
  - `--rows` is not accepted for a table; the error names `--ref`. Nor is `--on`; the error names
    `--metadata`.

The line that the action prints says which of these it was. Nothing marks a result as one. The user says it
with `--tag`, or with `--attr` (`computed_from`, `method`).

### Refs

`--metadata` and tables of `--results` make refs by themselves. A column of text that the action adds, and
whose values are all on one axis (missing values apart), becomes a ref to that axis. This is settled at the
end of the command, so the order of the actions does not matter: `--metadata samples.tsv --metadata
subjects.tsv` links `samples.subject` to `subjects`. The samples win over another axis; several other axes are
an error that names `--ref`.

A field of text that the file had before the command becomes a ref as well, but only to an axis that the
command makes: `moxi add study.moxi --metadata subjects.tsv` links the `samples.subject` of the file to the
new axis `subjects`. Such a field is never linked to an axis that the file already had; that was settled when
the later of the two came. When a field of the file matches several new axes, it is left as it is, and a note
names `--link`.

- `--no-refs` on an action turns both off for that action: its own columns stay text, and no field of the
  file is linked to an axis that it makes.
- `--ref COLUMN AXIS` says it outright, with or without `--no-refs`.
- `--link FIELD --to AXIS` is for what was left as text. At the end of the command, a note gives the option
  for each such field whose values are all on an axis.
- The line that an action prints names each ref of its columns, and each field of the file that now refers to
  the axis that it makes. The history has them, too.
- An enum stays an enum, since somebody has chosen its levels and their order. It gets the note. A level of a
  hierarchy stays text. So does a column that only repeats the identifiers of its own rows.
- A column can refer to its own axis, as `subjects.mother` does.

### The default matrix

A program that is not told which matrix to use takes the one that the file attribute `default` names.
Without the attribute it takes the first matrix of the file. A writer sets the attribute only when the
user does (`--attr default NAME`). There is no option `--default`.

### Rules of a command

- The first action of `create` must supply the samples: `--features`, `--metadata` or `--from`.
- Actions run from left to right. One can use what an earlier one made, and not what a later one makes.
  Refs are the exception, as they are settled at the end.
- The file is written once, at the end. After an error there is no new file, and an existing one is as
  it was.
- `add` writes one step of the history for the command. Its `parameters` list the actions. `create`
  writes none, unless a `--step-...` option is given.
- A value cannot begin with `--`. Such a name goes into a folder for `create --from`, or through R or
  Python.
- `export` names objects of the file and not purposes, since a file does not say which of its matrices
  are results: `moxi export FILE --matrix NAME`, `--fields --on AXIS`, `--tree NAME --on AXIS`. It writes
  samples as rows, as `create` expects them, unless `--samples-in-columns` is given.
- Messages name the action and the option at fault, and the file and line where a table is wrong.

### The example

```sh
moxi create study.moxi \
    --features counts.tsv --name 16s --cols asvs \
    --metadata samples.tsv \
    --metadata taxonomy.tsv \
    --hierarchy Domain Phylum Family Genus \
    --tree tree.nwk \
    --metadata subjects.tsv \
    --features proteins.tsv \
    --metadata runs.tsv \
    --features metabolite_runs.tsv --cols metabolites \
    --features metabolites.tsv \
    --results pcoa.tsv --cols pcs \
    --results drug_effect.tsv \
    --metadata alpha.tsv --tag result
```

## 4. Packages and documents

The functions of the R and the Python package keep their names and lose the arguments about keys.

- They take any spelling of the sample axis's name, as the command line does.
- `moxi_add_matrix()` and `add_matrix()` find the axes of a matrix by the names of its rows and columns,
  by the same rules, and turn a matrix that has the samples in its columns. There are two differences.
  Rows that are on no axis are an error, because the packages make a new axis of columns only. And when
  several axes match, the one with the name of the matrix is taken.
- The functions name objects of the file, and not what a table is for. An axis is one of features when it is
  the other side of a matrix over `samples`, or over an axis that refers to them. `feature` can be left out of
  `moxi_add_axis()` and `add_axis()`; the axis is then not one of features, unless a matrix over the samples
  uses it before the object is written. An ordination needs `feature = FALSE` in `moxi_add_matrix()`.
- Links are explicit. The functions that write a file say which fields of text could be refs, and give the
  call that links them, R as a message and Python as a warning. They give none for an object that was read
  from a file.
- `moxi_add_ref()` and `add_ref()` find the axis by the name of the field when only one axis has it.

The reference implementation follows the format. The README builds its example in eight steps, each with
the input file, the command and what `moxi info` then shows, and ends with the single command above.
