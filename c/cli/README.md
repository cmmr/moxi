# The `moxi` command-line program

One C99 program on top of `c/moxi.c`, with no other dependencies. Whatever a
moxi file can hold, `moxi create` can put in from text files and options, and
`moxi export` can get out again.

```sh
cd c && make moxi            # ../build/moxi
make test-cli                # tests; add PYTHON=../.venv/bin/python to have
                             # every file checked by tools/pyref as well
```

To compile it without make:

```sh
gcc -std=c99 -O2 -Ic -Ic/vendor/zstd c/cli/*.c c/moxi.c c/vendor/zstd/zstd.c -lm -o moxi
```

or with Microsoft's compiler:

```bat
cl /O2 /D_CRT_SECURE_NO_WARNINGS /Ic /Ic\vendor\zstd /Femoxi.exe c\cli\*.c c\moxi.c c\vendor\zstd\zstd.c
```

## Examples

```sh
# a classic BIOM table with a taxonomy column, QIIME 2 metadata and a tree
moxi create -o study.moxi table.tsv --samples metadata.tsv --tree tree.nwk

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

moxi info study.moxi
moxi validate study.moxi
moxi export study.moxi --matrix 16s --biom -o 16s.tsv
moxi export study.moxi --samples --types -o metadata.tsv
moxi export study.moxi --tree 16s -o tree.nwk

# everything as text, and back
moxi export study.moxi --all study
moxi create --from study -o study2.moxi
```

`moxi help COMMAND` lists all options, and `moxi help types` the types. The exit
status is 0, 1 for an error in the data or the files, and 2 for a mistake in the
arguments.

## How text is read

The full rules are in the comments at the top of these files.

| Topic | File |
|---|---|
| How the files become one dataset | `build.c` |
| Types of columns, and how lists and missing values are written | `values.c` |
| How matrices are stored | `matrix.c` |
| Attributes: owners, keys, types | `attrs.c` |
| Delimited text: separators, quotes, comments, the header | `table.c` |
| Lineages: rank prefixes, placeholder names, names of the levels | `taxonomy.c` |
| Trees: Newick text, support values, rooting, tables of nodes | `newick.c` |
| The folder of `--all` and `--from`, and its manifest | `folder.c` |

In short:

- An axis holds every identifier that any table or metadata file names, in
  order of first appearance. A matrix that lacks some of them says so with a
  map; missing samples are not zeros. `--strict` refuses files that differ.
- In a matrix, an empty cell, `NA` and `NaN` are missing (`--keep-nan` keeps
  `NaN` as a value). In metadata, an empty cell and `NA` are missing, and a
  quoted `""` or `"NA"` in a column of text is an ordinary value.
- A column of metadata has the type that fits its values, unless `--type` or a
  line `#moxi:types` below the header says another. Text columns stay strings;
  none is turned into an enum unless it is asked for.
- A matrix over the same entries on both sides is stored as symmetric when it
  is. `--store` overrides that, the number type and the layout.
- In a taxonomy, prefixes such as `g__` are dropped, and `unclassified`,
  `unassigned`, `unidentified`, `unknown`, `ambiguous_taxa`, `NA` and empty
  names become missing values. `--hierarchy` takes columns as they are.
- Tips are matched to the axis by name, byte for byte: underscores are not
  turned into blanks, unless `--underscores-as-blanks` is given. Axis entries may
  be missing from the tree. Tips that are not on the axis are an error unless
  `--prune-trees` is given, which leaves branch lengths and the nodes above other
  tips alone.

## Labels and support values in Newick trees

| In the tree | Name | Support |
|---|---|---|
| `)95`, `)0.98` | | the number, when all such numbers in the tree are from 0 to 100 |
| `)57387` | `57387` | none, for this and all other numbers in the tree |
| `)Clade_A`, `)'95'` | the text | |
| `)'94.0:g__Azomonas'` (GTDB, Greengenes) | `g__Azomonas` | 94 |
| `)85.2/97` (IQ-TREE: SH-aLRT/UFBoot) | `85.2/97` | 97, the last number |
| `):0.1[95]` (RAxML) | | 95 |
| `)[&&NHX:B=95]` | | 95 |
| `)[&bootstrap=95]`, `posterior`, `prob`, `support` (BEAST, FigTree, MrBayes) | | 95 |
| `):0.1:95` (Rich Newick) | | 95 |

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

## A whole dataset as text

`moxi export FILE --all DIR` writes a new folder with one table for every axis,
matrix and tree, for the history and the attributes, and `manifest.tsv`, which
says what each file is:

```
moxi-text	version=1
original	sha256=a233...	file=original.tsv
axis	name=sample	role=sample	file=axis_sample.tsv
axis	name=asv	role=feature	file=axis_asv.tsv
matrix	name=counts	rows=sample	cols=asv	type=uint32	layout=sparse	symmetric=no	file=matrix_counts.tsv
tree	axis=asv	name=phylogeny	rooted=yes	file=tree_asv_phylogeny.nwk
hierarchy	axis=asv	name=taxonomy	level=Kingdom	confidence=Kingdom conf.	level=Genus
history	file=history.tsv
attributes	file=attributes.tsv
```

`folder.c` lists all keys. A folder can also be written by hand; what is left out,
such as `type=` or a line of types, is chosen as for single tables.
[tests/data/everything](tests/data/everything) has one of everything.

`moxi create --from DIR` makes a new file, with a new `file_written` and
`file_writer`, and names the original in `derived_from`. When nothing in the
folder was changed, `--reencode` keeps these attributes and `file_author` as they
were, and `moxi dump` then prints the same for both files, but for the hash.

What is not in the folder: how blocks are compressed and filtered, the numbers
of arrays and blocks, and tables that this version of the format does not know.

## Limits

- BIOM files in JSON or HDF5 are refused; convert them with
  `biom convert --to-tsv`.
- A matrix is written as text with all its cells, also when it is sparse.
- Axes, and the sides of a matrix, have fewer than 2^32 - 1 entries.
