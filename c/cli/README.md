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

```sh
# a classic BIOM table with a taxonomy column, QIIME 2 metadata and a tree
moxi create -o study.moxi table.tsv --store integer --samples metadata.tsv \
    --tree tree.nwk

# BIOM in JSON, with the metadata that it holds, and back
biom convert --to-json -i study.biom -o study.json     # when it is HDF5
moxi create -o study.moxi study.json --store integer
moxi export study.moxi --biom=json -o again.json

# two assays over the same samples
moxi create -o study.moxi --matrix 16s=16s.tsv --matrix its=its.tsv \
    --default 16s --samples metadata.tsv \
    --features its=its_taxa.csv --taxonomy its=Kingdom,Phylum,Genus

# types and attributes
moxi create -o study.moxi table.tsv --samples metadata.tsv \
    --type 'site=enum(gut;skin;oral)' --type 'severity=ordered(low;high)' \
    --attr matrix/matrix/value_type=count --attr matrix/matrix/run_date=2026-01-31 \
    --attr field/sample/age/unit=years

# distances between samples, and an ordination
moxi create -o derived.moxi --axis component:other \
    --matrix bray:sample,sample=bray.tsv --matrix pcoa:sample,component=pcoa.tsv \
    --derived-from study.moxi

# subjects, and what is known of them: `sample.subject` and `medication.subject` refer to them
moxi create -o study.moxi table.tsv --samples metadata.tsv --subjects patients.tsv \
    --table medication=medication.tsv --table drug=drugs.tsv \
    --type 'field/medication/drug=ref(drug)' --subject-key subject --time-key date

# more of the same study, later: another assay, and more columns for the samples
moxi add study.moxi --matrix metabolites=metabolites.tsv --samples more.tsv

moxi info study.moxi
moxi validate study.moxi
moxi export study.moxi --matrix 16s --biom -o 16s.tsv
moxi export study.moxi --matrix 16s --rows 1-10 -o first_samples.tsv
moxi export study.moxi --samples --types -o metadata.tsv
moxi export study.moxi --tree 16s -o tree.nwk

# everything as text, and back
moxi export study.moxi --all study
moxi create --from study -o study2.moxi
```

`moxi help COMMAND` lists all options, `moxi help types` the types, and `moxi help
keys` the attributes that the format defines. The exit status is 0, 1 for an error
in the data or the files, and 2 for a mistake in the arguments.

`moxi create` writes under a temporary name in the folder of the output, checks the
file, and then gives it its name. When anything fails, nothing is left behind and an
older file of that name is as it was. Programs that write the same file take turns: `create`
waits for its turn, or fails with `--no-wait`. Standard output gets the file when it is
complete.

`moxi add` takes the options of `moxi create` for tables, metadata, trees and attributes. What
the file has is copied without being compressed again. Its axes get no new entries, so an
identifier that is not there is an error; its structural keys hold for new tables. The new
file names the older one in `derived_from`, and a row of its history says what was added. The
column `inputs` of that row has the hash of the file as it was before. To say more in the row,
there are `--step-citation`, `--step-input` for other moxi files that the step read,
`--step-environment` and `--step-duration`:

```sh
moxi add study.moxi --matrix its=its.tsv \
  --step-citation 10.1038/nmeth.3869 --step-duration 840
```

`moxi create` writes no step of its own, also with `--from` and `--derived-from`, which set the
attribute `derived_from`. The history of a new file is the table of `--history`, or that of the
folder, and such a table can have the columns `citations`, `inputs`, `environment` and `duration`.

What the file has can change in two ways. A column of text, or an enum, can become a reference to an
axis. `--type` says so for any column:

```sh
moxi add study.moxi --table specimen=specimens.tsv --type 'field/sample/specimen=ref(specimen)'
```

The axis can be one that the file has already. Each value must be an identifier of it, or nothing
is changed; missing values stay missing. The column that `--subject-key` names becomes a reference
when the same call adds the axis of the subjects, with `--subjects` or from a new table that has
the column. When the file has the key already, `--subjects` is enough. `--subject-key` alone leaves
the column as text. The `parameters` of the step list the columns under `linked` or `not_linked`.

`--default NAME` sets the matrix that programs use when none is named, or another one in its
place. It can be the only option:

```sh
moxi add study.moxi --default 16s
```

## How text is read

[docs/newick.md](docs/newick.md) has the rules for trees and
[docs/text-form.md](docs/text-form.md) those for the folder of `--all` and
`--from`. The rest is in the comments at the top of these files.

| Topic | File |
|---|---|
| How the files become one dataset | `build.c` |
| Types of columns, and how lists and missing values are written | `values.c` |
| What `create` decides about a matrix; the library does the rest | `matrix.c` |
| Attributes: owners, keys, types | `attrs.c` |
| Columns that hold subjects, samples and times | `keys.c` |
| Delimited text: separators, quotes, comments, the header | `table.c` |
| BIOM tables in JSON next to other files | `biom.c` |
| BIOM tables themselves, and lineages: rank prefixes, placeholder names, names of the levels | `../moxi_biom.h` |
| Trees: more on Newick text, and tables of nodes | `newick.c` |

In short:

- An axis holds every identifier that any table or metadata file names, in
  order of first appearance. A matrix that lacks some of them says so with a
  map; missing samples are not zeros. `--strict` refuses files that differ.
- `--subject-key`, `--time-key` and `--batch-key` set the structural keys of the format
  (specification, section D15.3), for every table with a column of that name, or with
  `AXIS=` for one. The column of the subject becomes a reference to the axis of the
  subjects, and must name entries of it. That axis is the one that such a column of another
  table refers to, or the one called `subject`, which `--subjects` makes; without either, it is
  made of the identifiers in the column. The column of the batch is text, also when its names
  are numbers. Dates are `YYYY-MM-DD`. `AXIS=` with
  nothing after it says that the axis has no such key, although it has a column of the
  name; the column then stays what it is.
- In a matrix, an empty cell, `NA` and `NaN` are missing (`--keep-nan` keeps
  `NaN` as a value). In metadata, an empty cell and `NA` are missing, and a
  quoted `""` or `"NA"` in a column of text is an ordinary value.
- A column of metadata has the type that fits its values, unless `--type` or a
  line `#moxi:types` below the header says another. Text columns stay strings;
  none is turned into an enum unless it is asked for.
- Integers and floating-point numbers are told apart by how they are written,
  not by their values. A column or a matrix in which no number has a decimal
  point or an exponent holds integers, in the narrowest type that fits. When one
  has, as in `3.0` or `1e3`, all are float64. That includes the tables of
  `biom convert --to-tsv`, which writes a count as `5.0`: `--store integer`
  stores such a matrix as integers, and `--type COLUMN=integer` a column. The
  type `number` follows the same rule. Going the other way, `export` writes the
  shortest text, `5` for 5.0, so keep the types with `--types` or `--all`.
- A matrix over the same entries on both sides is stored as symmetric when it
  is. `--store` overrides that, the number type and the layout.
- The program stores a matrix in whichever way is the smallest: dense, sparse
  without its zeros, or sparse without its missing cells, which suits one that is mostly
  unknown, as in proteomics or in tests of only some pairs. `--store NAME=sparse,implicit-zero`
  or `--store NAME=sparse,implicit-missing` asks for one of the two. The cells read the same
  whichever it is. A BIOM table can leave out only zeros, so one of a matrix without
  its missing cells is written with every cell.
- In a taxonomy, prefixes such as `g__` are dropped, and `unclassified`,
  `unassigned`, `unidentified`, `unknown`, `ambiguous_taxa`, `NA` and empty
  names become missing values. `--hierarchy` takes columns as they are.
- Tips are matched to the axis by name, byte for byte: underscores are not
  turned into blanks, unless `--underscores-as-blanks` is given. Axis entries may
  be missing from the tree. Tips that are not on the axis are an error unless
  `--prune-trees` is given, which leaves branch lengths and the nodes above other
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
cannot be told from the two in Newick text; `export --nodes` writes a table of
nodes instead, which holds everything, and `create --tree` reads it.

## BIOM tables

`create` takes a BIOM table wherever it takes a table of numbers. A classic one is text like
any other. One in JSON (BIOM 1.0) is recognised by its first character, says itself which
side are the samples, and brings metadata, which join those of `--samples` and
`--features`; options for columns, such as `--type` and `--ranks`, work for them as well.

| BIOM in JSON | moxi |
|---|---|
| ids and cells; `null` or `NaN` for a missing one | identifiers and matrix |
| `matrix_element_type` | integers or float64. `biom convert` calls counts `float`; use `--store integer` |
| metadata | fields: text, numbers, true and false, and lists of these. A column with texts and numbers becomes text. Objects, and lists of lists, are kept as their JSON text |
| the metadata `taxonomy` of the features | the hierarchy `taxonomy`, by the same rules as in text |
| `id`, `comment` | the attributes `identifier` and `comment` |
| `type` | `feature_type` of the features, unless it is `OTU table` |
| `generated_by`, `date`, `format` | not kept: they are about that file |

`export --biom` writes a matrix as a classic table with its taxonomy, and `--biom=json` as BIOM
1.0 with the metadata of its samples and features. Not in it, because BIOM has no place for them:
other matrices, trees, other hierarchies (their levels are ordinary metadata), the history,
other attributes, and samples and features that the matrix does not cover. Enums are written as
their text, dates as text, and references as the identifiers that they stand for.

## A whole dataset as text

`moxi export FILE --all DIR` writes a new folder with one table for every axis,
matrix and tree, for the history and the attributes, and `manifest.tsv`, which
says what each file is:

```
moxi-text	version=1
original	sha256=a233...	file=original.tsv
axis	name=sample	feature=no	file=axis_sample.tsv
axis	name=asv	feature=yes	file=axis_asv.tsv
matrix	name=counts	rows=sample	cols=asv	type=uint32	layout=sparse	implicit=zero	symmetric=no	file=matrix_counts.tsv
tree	axis=asv	name=phylogeny	rooted=yes	file=tree_asv_phylogeny.nwk
hierarchy	axis=asv	name=taxonomy	level=Kingdom	confidence=Kingdom conf.	level=Genus
history	file=history.tsv
attributes	file=attributes.tsv
```

[docs/text-form.md](docs/text-form.md) lists all keys. A folder can also be written by hand; what is left out,
such as `type=` or a line of types, is chosen as for single tables.
[tests/data/everything](tests/data/everything) has one of everything.

`moxi create --from DIR` makes a new file, with a new `file_written` and
`file_writer`, and names the original in `derived_from`. When nothing in the
folder was changed, `--reencode` keeps these attributes and `file_author` as they
were, and `moxi dump` then prints the same for both files, but for the hash.

What is not in the folder: how blocks are compressed and filtered, the numbers
of arrays and blocks, and tables that this version of the format does not know.

## Limits

- BIOM files in HDF5 (BIOM 2.x) are refused; convert them with
  `biom convert --to-json`.
- A matrix is written as text with all its cells, also when it is sparse.
- Axes, the sides of a matrix, and trees have at most 2^32 - 2 entries or nodes.
