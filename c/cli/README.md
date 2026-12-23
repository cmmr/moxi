# The `moxi` command-line program

One C99 program on top of `c/moxi.c`, with no other dependencies.

```sh
cd c && make moxi            # ../build/moxi
make test-cli                # tests; add PYTHON=../.venv/bin/python to have
                             # every file checked by tools/pyref as well
```

To compile it without make:

```sh
gcc -std=c99 -O2 -Ic -Ic/vendor/zstd c/cli/*.c c/moxi.c c/vendor/zstd/zstd.c -lm -o moxi
```

## Examples

```sh
# a classic BIOM table with a taxonomy column, QIIME 2 metadata and a tree
moxi create -o study.moxi table.tsv --samples metadata.tsv --tree tree.nwk

# two assays over the same samples
moxi create -o study.moxi --matrix 16s=16s.tsv --matrix its=its.tsv \
    --default 16s --samples metadata.tsv \
    --features its=its_taxa.csv --taxonomy its=Kingdom,Phylum,Genus

moxi info study.moxi
moxi validate study.moxi
moxi export study.moxi --matrix 16s --biom -o 16s.tsv
moxi export study.moxi --samples -o metadata.tsv
moxi export study.moxi --tree 16s -o tree.nwk
```

`moxi help COMMAND` lists all options. The exit status is 0, 1 for an error in
the data or the files, and 2 for a mistake in the arguments.

## How text is read

The full rules are in the comments at the top of these files.

| Topic | File |
|---|---|
| How the files become one dataset; types of metadata columns | `create.c` |
| Delimited text: separators, quotes, comments, the header | `table.c` |
| Lineages: rank prefixes, placeholder names, names of the levels | `taxonomy.c` |
| Newick trees: labels, support values, rooting | `newick.c` |

In short:

- An axis holds every identifier that any table or metadata file names, in
  order of first appearance. A matrix that lacks some of them says so with a
  map; missing samples are not zeros. `--strict` refuses files that differ.
- In a matrix, an empty cell, `NA` and `NaN` are missing. In metadata, an
  empty cell and `NA` are missing, and a quoted `""` or `"NA"` in a column of
  text is an ordinary value.
- Text columns stay strings; none is turned into an enum.
- In a taxonomy, prefixes such as `g__` are dropped, and `unclassified`,
  `unassigned`, `unidentified`, `unknown`, `ambiguous_taxa`, `NA` and empty
  names become missing values.
- Tips are matched to the axis by name. Axis entries may be missing from the
  tree. Tips that are not on the axis are an error unless `--prune-trees` is
  given, which leaves branch lengths and the nodes above other tips alone.

## What `export` leaves out

Attributes, reasons for missing values, fields that belong to one matrix, the
history table, and fields that hold lists have no place in these text forms.
