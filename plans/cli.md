# The command line, the axis `samples`, and no structural keys

Decided by the owner on 2027-01-01, in three turns of planning. This is the plan of record. The
commands that used to build a file mixed commas, colons, equal signs and slashes in one argument, and
did not show which words belong to moxi and which to the user. The new ones have one value in each
argument, and take what they can from the files themselves.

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

Both take the same actions. An action begins with its flag. The options after it, up to the next
action, belong to it. Every value is an argument of its own, so the usual quoting of the shell is all
that a name with blanks, commas, colons or equal signs needs. What moxi defines is a command or begins
with `--`; what the user chose stands there as it is. The one reserved name is `samples` (or `sample`).

| Action | Value | Options | When they are left out |
|---|---|---|---|
| `--matrix FILE` | a table of numbers | `--name N`, `--rows AXIS`, `--cols AXIS`, `--samples-in-rows`, `--samples-in-columns`, `--feature`, `--not-feature`, `--store WORD...`, `--keep-nan` | the name is that of the file without its extensions; the axes are [detected](#detection) |
| `--fields FILE` | columns for an axis that exists | `--on AXIS`, types of columns, `--ranks NAME...`; `--on-matrix-side MATRIX SIDE` for the rows or the columns of one matrix; `--prune` leaves out rows about entries that are not there | the axis is detected |
| `--axis FILE` | a new axis: its identifiers are the first column | `--name N`, `--feature`, types of columns, `--ranks NAME...` | the name is that of the file; not a feature axis |
| `--tree FILE` | Newick text or a table of nodes | `--on AXIS`, `--name N`, `--prune`, `--rooted`, `--unrooted`, `--node-labels WORD`, `--underscores-as-blanks` | the only feature axis; `phylogeny` |
| `--hierarchy LEVEL...` | fields, from broad to narrow | `--on AXIS`, `--name N`, `--level-confidence LEVEL FIELD`, `--clean-names` | the only feature axis; `taxonomy` |
| `--link FIELD` | a field of text or an enum that becomes a ref | `--to AXIS` (needed), `--on AXIS` | the only axis that has a field of that name |
| `--attr KEY VALUE...` | one value, or several for a sequence | [what it is for](#what-an-attribute-is-for), `--as TYPE`, `--sequence` | of the file; the type is the registered one, or text |
| `--from PATH` | a BIOM table (JSON or classic text), or a folder that `export --all` wrote | `--name N`, `--cols AXIS`, `--store WORD...`, `--ranks NAME...` for BIOM; `--reencode` for a folder | as for `--matrix` |
| `--history FILE` | a table of steps, for `create` alone | types of columns | |

The types of columns are options with a column and one plain value each: `--type COLUMN TYPE`,
`--ref COLUMN AXIS`, `--ref-list COLUMN AXIS`, `--enum COLUMN LEVEL...`, `--ordered COLUMN LEVEL...`,
`--reason COLUMN FIELD`. Actions that read a table also take `--sep CHAR` and `--no-quotes`.

Options of the command are about the whole file and can stand anywhere after FILE: `--step-citation`,
`--step-input`, `--step-environment`, `--step-duration`, `--derived-from`, `--file-written`,
`--compression`, `--chunk-cells`, `--strict`, `--no-wait`.

`--matrix` reads plain tables of numbers and nothing else. `--from` reads BIOM, with the metadata and
the taxonomy that the table has.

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

`--matrix`:

1. `--rows` and `--cols` always win (`--samples-in-rows` is `--rows samples`, and `--samples-in-columns`
   is `--cols samples`). A name that exists is that axis, and it is an error when the side does not match
   it: the message shows the first identifiers that differ. Another name makes a new axis.
2. In a file without samples, the rows are the samples, unless an option says that the columns are.
3. A side that matches `samples` is the samples. One that matches one other axis is that axis. One that
   matches several other axes is an error that asks for the option.
4. When both sides match the samples, or both match the same axis, they must have the same identifiers:
   the matrix is then over that axis twice, as one of distances is. Otherwise it is an error.
5. When one side has an axis by now, the other makes a new one, called after the matrix. If some of its
   identifiers, but not all, are on an axis, that is an error, since it is more often a mistake than a
   new axis; `--cols NAME` makes one.
6. When neither side has one, it is an error that names `--rows` and `--cols`.

`--fields` without `--on` takes the axis that the first column matches. None, or several, is an error
that asks for `--on`.

A new axis is a feature axis when it is the other side of a matrix over `samples`. One that a table made
(`--axis`), or a matrix over other axes, becomes one when such a matrix comes in the same command.
`--feature` and `--not-feature` say it outright; an ordination needs `--not-feature`.

Every action that reads a file prints one line with what was detected:
``proteins.tsv: rows are `samples` (3 of 4), columns are a new feature axis `proteins` ``.

Links are never made by themselves. When a field of text or an enum holds only identifiers of another
axis at the end of the command, a note gives the option that links it. The note comes at the end, so
that nobody is told to do what the next action does.

### The default matrix

A program that is not told which matrix to use takes the one that the file attribute `default` names.
Without the attribute it takes the first matrix of the file. A writer sets the attribute only when the
user does (`--attr default NAME`). There is no option `--default`.

### Rules of a command

- The first action of `create` must supply the samples: `--matrix`, `--fields` or `--from`.
- Actions run from left to right. One can use what an earlier one made, and not what a later one makes.
- The file is written once, at the end. After an error there is no new file, and an existing one is as
  it was.
- `add` writes one step of the history for the command. Its `parameters` list the actions. `create`
  writes none, unless a `--step-...` option is given.
- A value cannot begin with `--`. Such a name goes into a folder for `create --from`, or through R or
  Python.
- `export` follows: `moxi export FILE --matrix NAME`, `--fields --on AXIS`, `--tree NAME --on AXIS`.
  It writes samples as rows, as `create` expects them, unless `--samples-in-columns` is given.
- Messages name the action and the option at fault, and the file and line where a table is wrong.

### The example

```sh
moxi create study.moxi \
    --matrix counts.tsv --name 16s --cols asvs \
    --fields samples.tsv \
    --fields taxonomy.tsv \
    --hierarchy Domain Phylum Family Genus \
    --tree tree.nwk \
    --axis subjects.tsv \
    --link subject --to subjects \
    --matrix proteins.tsv \
    --axis runs.tsv --ref sample samples \
    --matrix metabolite_runs.tsv --cols metabolites \
    --matrix metabolites.tsv
```

## 4. Packages and documents

The functions of the R and the Python package keep their names and lose the arguments about keys.

- They take any spelling of the sample axis's name, as the command line does.
- `moxi_add_matrix()` and `add_matrix()` find the axes of a matrix by the names of its rows and columns,
  by the same rules, and turn a matrix that has the samples in its columns. There are two differences.
  Rows that are on no axis are an error, because the packages make a new axis of columns only. And when
  several axes match, the one with the name of the matrix is taken.
- An axis is one of features by the same rule. `feature` can be left out of `moxi_add_axis()` and
  `add_axis()`; the axis is then not one of features, unless a matrix over the samples uses it before the
  object is written. `feature = FALSE` in `moxi_add_matrix()` is what `--not-feature` is.
- Links are explicit. The functions that write a file give the same note as the program, R as a message
  and Python as a warning. They give none for an object that was read from a file.
- `moxi_add_ref()` and `add_ref()` find the axis by the name of the field when only one axis has it.

The reference implementation follows the format. The README builds its example in seven steps, each with
the input file, the command and what `moxi info` then shows, and ends with the single command above.

## 5. Revision: actions by purpose (design agreed with the owner 2027-01-01; not implemented)

The actions of section 3 describe shapes (`--matrix`, `--fields`, `--axis`). They are to describe
purposes, in words that users already have, and the rule that guesses feature axes goes.

### Actions

| Action | What the file is | What it becomes |
|---|---|---|
| `--features FILE` | a table of measurements | a matrix. An axis that it makes is a feature axis |
| `--metadata FILE` | a table about entries | fields of the axis that its identifiers match; a new axis, not a feature axis, when they match none; an error when they match only in part. `--on AXIS` and `--name N` say it outright |
| `--tree FILE` | a tree that is data, such as a phylogeny | a tree |
| `--results FILE` | what was computed: a table or a tree, which moxi tells apart | see below |

`--hierarchy`, `--link`, `--attr`, `--from` and `--history` stay as they are.

Gone: `--matrix`, `--axis`, `--fields`, `--feature`, `--not-feature`, `--samples-in-rows` and
`--samples-in-columns` (write `--rows samples` or `--cols samples`).

`--features` refuses a tree (use `--tree`) and a table with columns of text (use `--metadata`).

### `--results`

`--results` never adds fields to an axis that exists; that is what `--metadata` is for (alpha
diversity is `--metadata alpha.tsv --tag result`).

- Newick text: a tree, as `--tree` makes it, over the axis that its tips match.
- **A matrix**, when the rows and the columns each have an axis: given by `--rows` or `--cols`, or
  detected. The two options mean what they mean for `--features`. A new axis that is made so is not a feature axis. An ordination
  is `--results pcoa.tsv --cols pcs`; a table of distances needs no option.
- **A table**, otherwise ([U6](../spec/standard-usage.md#u6-results)): a new axis, not a feature axis,
  called after the file or by `--name`, with an entry for each row and the columns as its fields.
  - Its columns of text become refs where they can, as described under "Refs" below: the first
    column, which says what a row is about, and any other (the two samples of a comparison).
  - `--rows` is not accepted for a table; the error names `--ref`.
  - The identifiers of the new axis are the values of the first column when they are unique, and the
    numbers of the rows when they are not (a row for each feature and term). A first column that is
    on no axis is only these identifiers (a table with a row for each term of a model).
  - The other types of columns work as for `--metadata`.
- The line that every action prints says which of these it was.

Nothing marks a result as one. The user says it with `--tag`, or with `--attr` (`computed_from`,
`method`).

### Refs

`--metadata` and tables of `--results` make refs by themselves. A column of text that the action adds,
and whose values are all on one axis (missing values apart), becomes a ref to that axis. This is
settled at the end of the command, so the order of the actions does not matter: `--metadata samples.tsv
--metadata subjects.tsv` links `samples.subject` to `subjects`. The samples win over another axis;
several other axes are an error that names `--ref`. The line that the action prints names each ref.

A field of text that the file had before the command becomes a ref as well, but only to an axis that
the command makes: `moxi add study.moxi --metadata subjects.tsv` links the `samples.subject` of the file
to the new axis `subjects`. Such a field is never linked to an axis that the file already had; that was
settled when the later of the two came. When a field of the file matches several new axes, it is left
as it is, and a note names `--link`.

- `--no-refs` on an action turns both off for that action: its own columns stay text, and no field of
  the file is linked to an axis that it makes.
- `--ref COLUMN AXIS` says it outright, with or without `--no-refs`.
- `--link FIELD --to AXIS` stays, for what was left as text.
- The line that the action prints names each ref that was made, those of fields of the file too.

(This replaces the rule of section 3 that links are only suggested.)

### Options that are new or change

- `--tag KEY [VALUE]`, for `--metadata` and for tables of `--results`: every field that the action adds
  gets this attribute. Without VALUE it is the boolean true. Repeatable. (Two arguments, not
  `KEY=VALUE`: every value is an argument of its own.)
- `--prefix TEXT`, for every action that adds fields (`--metadata`, `--results`, `--from`): the text is
  put before each name of a column, with nothing between. `--prefix deseq2_` gives `deseq2_p_value`.
- A field whose name the axis already has is an error that says to rename the column or to give
  `--prefix`.
- The feature flag of an axis in a file may change once, from not a feature axis to a feature axis,
  when `--features` uses the axis. (Today it cannot change.)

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
    --features metabolites.tsv
```

### What follows in the code

The program (`c/cli/create.c`, `build.c`, help, `run_tests.sh`), the README and its example,
`docs/modelling-a-study.md`, `moxi help actions`, and `moxi export` where it names these options. The
library needs the one change of the feature flag. R and Python keep their functions, which name objects
of the file. mieco does not call the program.
