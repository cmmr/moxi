# The command line

The rules of `moxi create`, `moxi add` and `moxi info` in full, such as those by which moxi finds the axes of
a table. Done in this repository. What remains is in mieco. `moxi export` is in [export.md](export.md), and
how things are named in [names.md](names.md).

Every value is an argument of its own, so that it is clear which words belong to moxi and which to the
user. What can be found out from the files is not asked for.

## The axis `samples`

- The first axis of a file is that of the samples, and its name is `samples`.
- On input (the command line, R, Python, the folder that `create --from` reads), `sample`, `samples`,
  `Samples` and `SAMPLE` all mean it. A writer stores `samples`. A reader compares names as they are, and never
  handles other spellings.
- The axis cannot be renamed.
- Subjects, times and batches are ordinary fields, and no attribute says which field has them.
- A recommendation that nothing enforces: axes are in the plural (`subjects`, `runs`, `asvs`) and fields in
  the singular. `samples.subject` refers to `subjects`, and `runs.sample` to `samples`.

## `create` and `add`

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
| `--metadata FILE` | a table about entries | fields of the axis that its identifiers match, or a new axis when they match none. With `--on MATRIX`, fields of one side of that matrix | `--on AXIS` or `--on MATRIX`, `--name N`, `--prune`, [options of fields](#options-of-fields) |
| `--tree FILE` | a tree that is data, such as a phylogeny: Newick text or a table of nodes | a tree | `--on AXIS` (the only feature axis when left out), `--name N`, `--prune`, `--rooted`, `--unrooted`, `--node-labels WORD`, `--underscores-as-blanks` |
| `--results FILE` | what was computed | a matrix, an axis or a tree; see [Results](#results) | `--name N`, and those of what it becomes |
| `--from PATH` | a BIOM table (JSON or classic text), or a folder that `export` wrote | everything in it | `--name N`, `--cols AXIS`, `--store WORD...`, `--keep-nan`, `--ranks NAME...` for BIOM; `--reencode` for a folder; `--prefix TEXT`, `--no-refs` |
| `--history FILE` | a table of steps, for `create` alone | the history | types of columns |

| Action | What it does | Options |
|---|---|---|
| `--hierarchy LEVEL...` | fields, from broad to narrow, become the levels of a classification | `--on AXIS` (the only feature axis), `--name N` (`hierarchy1`), `--level-confidence LEVEL FIELD`, `--clean-names` |
| `--link FIELD` | a field of text or an enum becomes a ref | `--to AXIS` (needed), `--on AXIS` (the only axis that has such a field) |
| `--attr KEY VALUE...` | an attribute, with one value or several for a sequence | [what it is for](#what-an-attribute-is-for) (the file), `--as TYPE` (the registered type, or text), `--sequence` |

A name that is left out is that of the file without its extensions; see [names.md](names.md). Actions that
read a table also take `--sep CHAR` and `--no-quotes`. Every action that adds something takes
`--tag KEY [VALUE]`, repeatedly: an attribute for all that the action adds, which are the matrix, a new axis,
the tree, the hierarchy and the fields. Without VALUE it is the boolean true. A registered key keeps its type.
An `--attr` for one of these things wins.

`--features` reads plain tables of numbers and nothing else. It refuses a tree, a BIOM table and a table
with columns of text, and names the action for each. `--from` reads BIOM, with the metadata and the
taxonomy that the table has.

Options of the command are about the whole file and can stand anywhere after FILE: `--step-citation`,
`--step-input`, `--step-environment`, `--step-duration`, `--derived-from`, `--file-written`,
`--compression`, `--chunk-cells`, `--strict`, `--no-wait`, `--verbose`.

#### Options of fields

They are for `--metadata`, and for a table of `--results`.

| Option | Meaning |
|---|---|
| `--type COLUMN TYPE`, `--enum COLUMN LEVEL...`, `--ordered COLUMN LEVEL...`, `--reason COLUMN FIELD` | the type of a column |
| `--ref COLUMN AXIS`, `--ref-list COLUMN AXIS` | the column has identifiers of an axis, which can also come later in the command |
| `--no-refs` | [no refs by themselves](#refs) |
| `--ranks NAME...` | names for the levels of a column of lineages |
| `--prefix TEXT` | the text is put before the name of each field, with nothing between: `--prefix deseq2_` gives `deseq2_p_value`. Also for `--from` |

The options of an action name a column as the file has it. Later actions, `--hierarchy` and `--link` among
them, name the field as it is stored, with its prefix.

A column whose name the axis already has, or that occurs twice in the table, letter case aside, becomes the
field `NAME_1`, or the next number that is free. This comes after `--prefix`. A warning names the column, the
file and the new name. The metadata and the taxonomy of a BIOM table that the axis already has are left out
instead, with a warning, since several tables of a study often repeat them.

#### What an attribute is for

Without an option, `--attr` is for the file.

| Option | What it is for |
|---|---|
| `--on NAME` | the axis, matrix, tree or hierarchy of this name; when there is none, the only field of this name |
| `--on OWNER FIELD` | the field of this axis or matrix, for a name that several have, or that is also the name of an object |
| `--on-history FIELD` | a column of the history, which `--history` adds |

When several fields have the name, the error lists them with the option that selects each.
`--link FIELD` follows the same rule: without `--on AXIS`, exactly one axis must have a field of that name.

### Detection

A side of a table **matches** an axis when every one of its identifiers is on the axis. It may lack
some of them: a matrix with three of four samples matches. It may not have others. An axis gets its
entries from the action that makes it and no more later, in `create` as in `add`. A study whose tables have different samples therefore begins with the table that
lists all of them, and the error about an unknown sample says so.

`--features`:

1. `--rows` and `--cols` always win. A name that exists is that axis, and it is an error when the side
   does not match it: the message shows the first identifiers that differ. Another name makes a new axis.
2. In a file without samples, the rows are the samples, unless an option says that the columns are.
3. A side that matches `samples` is the samples. One that matches one other axis is that axis. One that
   matches several other axes is an error that asks for the option.
4. When both sides match the samples, or both match the same axis, they must have the same identifiers:
   the matrix is then over that axis twice, as one of distances is. Otherwise it is an error.
5. When one side has an axis by now, the other makes a new one, called `MATRIX_rows` or `MATRIX_cols`.
   If some of its identifiers, but not all, are on an axis, that is an error, since it is more often a
   mistake than a new axis; `--cols NAME` makes one.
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

### What is printed

`create` and `add` print nothing unless something is wrong. Errors and warnings go to standard error. With
`--verbose`, every action that reads a file gets one line with what was detected:
``proteins.tsv: a matrix `proteomics`; rows are the samples (3 of 4), columns are a new feature axis
`proteins` (2)``. The lines are printed at the end of the command, or before its error, since they name
the [refs](#refs). `info`, `dump` and `export` print what they are asked for, and `validate` its verdict.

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

With `--verbose`, the line of the action says which of these it was. Nothing marks a result as one. The user says it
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
the later of the two came. When a field of the file matches several new axes, it is left as it is.

- `--no-refs` on an action turns both off for that action: its own columns stay text, and no field of the
  file is linked to an axis that it makes.
- `--ref COLUMN AXIS` says it outright, with or without `--no-refs`.
- `--link FIELD --to AXIS` is for what was left as text. With `--verbose`, a note at the end of the command gives
  the option for each such field whose values are all on an axis.
- With `--verbose`, the line of an action names each ref of its columns, and each field of the file that now
  refers to the axis that it makes. The history has them, always.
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
- Messages name the action and the option at fault, and the file and line where a table is wrong.

### The example

```sh
moxi create study.moxi \
    --features counts.tsv --name 16s --cols asvs \
    --metadata samples.tsv \
    --metadata taxonomy.tsv \
    --hierarchy Domain Phylum Family Genus \
    --tree phylogeny.nwk \
    --metadata subjects.tsv \
    --features proteins.tsv --name proteomics --cols proteins \
    --metadata runs.tsv \
    --features metabolite_runs.tsv --cols metabolites \
    --features metabolite_means.tsv \
    --results pcoa.tsv --cols pcs \
    --results drug_effect.tsv \
    --metadata alpha.tsv --tag result
```

## `info`

`moxi info FILE` draws what is in a file as a tree, with one line for each object:

```
study.moxi
└── @title Example study

axes
├── samples <n = 4>
│   ├── subject <ref → subjects>
│   ├── day <uint8>
│   │   └── @unit days
│   └── treatment <string>
├── asvs <n = 3>
│   ├── Domain <string>
│   ├── Phylum <string>
│   ├── Family <string>
│   ├── Genus <string: 1 missing>
│   ├── phylogeny <tree: rooted, branch lengths, support values>
│   └── hierarchy1 <hierarchy: Domain, Phylum, Family, Genus>
└── subjects <n = 2>
    ├── sex <string>
    └── birth_year <uint16>

matrices
└── 16s <uint8: 4 samples × 3 asvs>
    └── @value_type count
```

- The first line is the name of the file, without its folder. Below it are its attributes, as `@key value`, and then the sections `axes`,
  `matrices` and `history`, as far as the file has them.
- What belongs to something stands below it: fields, trees and hierarchies below their axis, the fields of its
  rows and columns below a matrix, and attributes below what they describe.
- The description in brackets is `<TYPE: DETAILS>`, with commas between the details, or `<TYPE>` when there are
  none: `<string: 1 missing>`, `<enum: 3 levels, ordered>`, `<list of string>`,
  `<tree: rooted, branch lengths, support values>`, `<float64: 4 samples × 4 samples, symmetric>`. A ref is
  `<ref → AXIS>`, a list of them `<list of ref → AXIS>`, and an axis `<n = 4>`.
- The history is `<table: 7 steps>`. Its columns follow when one of them is the user's own or has an
  attribute, or with `--verbose`.
- `--verbose` adds what programs write by themselves: the format, the hash, the size and the compression, and the
  attributes `derived_from`, `file_writer` and `file_written`; `features` at an axis that has the flag; the number
  of internal nodes of a tree; and for a matrix whether it is dense or sparse, how many cells are stored, and
  the size of its axes when it covers a part of them.
- On a terminal, the lines of the tree and the descriptions are grey, unless `NO_COLOR` is set.
- The objects of the R and the Python package print in the same form.

The form is that of `h5_str()` of the R package h5lite, without its `$` before names, its root and its rounded
sizes.

## The R and the Python package

- They take any spelling of the name of the sample axis, as the command line does.
- `moxi_add_matrix()` and `add_matrix()` find the axes of a matrix by the names of its rows and columns,
  by the same rules, and turn a matrix that has the samples in its columns. Rows that are on no axis are an
  error, because the packages make a new axis of columns only.
- The functions name objects of the file, and not what a table is for. An axis is one of features when it is
  the other side of a matrix over `samples`, or over an axis that refers to them. `feature` can be left out of
  `moxi_add_axis()` and `add_axis()`; the axis is then not one of features, unless a matrix over the samples
  uses it before the object is written. An ordination needs `feature = FALSE` in `moxi_add_matrix()`.
- Links are explicit. The functions that write a file say which fields of text could be refs, and give the
  call that links them, R as a message and Python as a warning. They give none for an object that was read
  from a file.
- `moxi_add_ref()` and `add_ref()` find the axis by the name of the field when only one axis has it.

Decided by the owner from 2027-01-01 to 2027-01-02: the grammar and the rules of detection; quiet unless
`--verbose`; numbers after the names of fields that clash; the form of `info`.
