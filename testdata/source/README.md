# Plain-text dump of the test datasets

The contents of the BIOM files in [`../biom`](../biom/README.md) as JSON and
tab-separated text. Credits and licences are in that directory's README and
apply here too.

Generated; do not edit. From the repository root:

```
Rscript tools/fixtures/export_biom.R   # rewrite every study directory
Rscript tools/fixtures/check_dump.R    # compare the dump with the BIOM files
```

## Studies

Table order is the order in `study.json`.

| Study | Samples (union) | Table | Samples | Features | Non-zeros | Ranks | Tree | Sequences |
|---|--:|---|--:|--:|--:|--:|---|---|
| `glacier-forefield` | 254 | `16s` | 252 | 4697 | 210650 | 6 | unrooted | no |
| | | `18s` | 243 | 1636 | 43174 | 6 | unrooted | no |
| `panama-soil` | 211 | `16s` | 71 | 26266 | 59052 | 0 | no | no |
| | | `its` | 69 | 10644 | 17284 | 0 | no | no |
| | | `amf` | 71 | 1488 | 4955 | 0 | no | no |
| `ibadan-homes` | 197 | `16s` | 197 | 16659 | 376387 | 7 | no | no |
| | | `its` | 196 | 8565 | 40466 | 7 | no | no |
| `bean-rhizo` | 44 | `16s` | 38 | 16656 | 222575 | 6 | rooted | no |
| | | `its` | 39 | 1712 | 9639 | 7 | no | no |
| `hmp50` | 50 | `16s` | 50 | 490 | 2487 | 6 | rooted | yes |

Samples shared by two tables: 241 of 254 in `glacier-forefield`, 196 of 197 in
`ibadan-homes`, 33 of 44 in `bean-rhizo`, **none in `panama-soil`**. The Panama
tables describe the same soil cores, but the BIOM files name each sample after
its assay (`P1-1b-16s`, `P1-1b-ITS`, `KS-AMF-P1-1b`). The dump keeps the
identifiers as they are, so the union is the sum of the three tables.

All counts in all tables are whole numbers. No table has an empty sample, an
empty feature, or an explicit zero in the BIOM file.

## Layout

```
<study>/study.json
<study>/samples.tsv
<study>/<table>/samples.txt
<study>/<table>/features.tsv
<study>/<table>/counts.tsv
<study>/<table>/tree.tsv     only if the table has a tree
<study>/<table>/tree.json    only if the table has a tree
<study>/<table>/tree.nwk     only if the table has a tree
```

## Rules for all text files

- UTF-8 without a byte order mark, LF line endings, newline after the last line.
- A `.tsv` file has exactly one header line, then one line per record. Fields
  are separated by one tab. Every line has the same number of fields. There is
  no quoting: quote characters are ordinary data.
- A field that is exactly `\N` (backslash, capital N) is a missing value.
- An empty field is an empty string. `NA` is the two-letter string "NA", and it
  does occur: feature `ASV37128` of `ibadan-homes/16s` has the Kingdom `NA`.
  Turn off automatic NA detection in readers such as pandas.
- In strings and in header names, backslash, tab, LF and CR are written `\\`,
  `\t`, `\n` and `\r`. The string `\N` is therefore written `\\N`. (None of
  the present files contains any of these characters.)
- Numbers are written as C's `printf("%.17g")` does, which identifies every
  double exactly. Whole numbers have no decimal point, also in columns of
  doubles. Exponent notation can occur. `NaN`, `Inf` and `-Inf` are reserved
  for those values; none occurs.

## `study.json`

| Key | Meaning |
|---|---|
| `study` | study name, same as the directory |
| `tables` | array of tables, in a fixed order; see below |
| `n_samples` | number of samples in the union |
| `samples` | the union's sample ids, in order of first appearance over the tables |
| `metadata` | array describing the columns of `samples.tsv` after the first, in file order |
| `metadata_conflicts` | names of the columns that had to be split by table; empty in every present study |

Each element of `metadata`:

| Key | Meaning |
|---|---|
| `name` | column name in `samples.tsv` |
| `type` | `integer`, `double`, `logical`, `string`, `factor`, `date` or `datetime` |
| `n_missing` | number of `\N` in the column, counting samples whose tables lack the column |
| `tables` | names of the tables that have the column |
| `ordered` | factors only: whether the levels are ordered |
| `levels` | factors only: the levels in order |

A numeric column is `integer` when all its values that are present are whole
and fit in 32 bits, otherwise `double`. BIOM has no reliable distinction: the
same column is stored as an integer or, if a value is missing, as a float
(`Plot` in `bean-rhizo`). The present files have only `integer`, `double` and
unordered `factor` columns. The other types would be written as `true`/`false`,
`YYYY-MM-DD`, and `YYYY-MM-DDThh:mm:ss.ffffffZ` in UTC.

Each element of `tables`:

| Key | Meaning |
|---|---|
| `name` | table name, same as the subdirectory |
| `source_file`, `source_md5` | the BIOM file in `../biom/<study>/` |
| `n_samples`, `n_features`, `nnz` | dimensions and number of non-zero counts |
| `explicit_zeros` | zeros that were stored in the BIOM file and are left out of `counts.tsv` |
| `counts_whole`, `counts_max` | whether all counts are whole numbers; the largest count |
| `taxonomy_ranks` | rank names in order, highest first; empty if there is no taxonomy |
| `has_tree`, `has_sequences` | whether these optional parts exist |
| `attributes` | every attribute of the BIOM file's root group, under its original name: `id`, `comment`, `creation-date`, `generated-by`, `format-url`, `format-version`, `type`, `nnz`, `shape` (features, samples) |
| `metadata` | the table's own metadata columns, in the table's own order |

Each element of a table's `metadata`:

| Key | Meaning |
|---|---|
| `name` | column name in the BIOM file |
| `column` | the column of `samples.tsv` that holds the values |
| `hdf5_type` | how the BIOM file stores the column |
| `ordered`, `levels` | factors only: the levels in this table, which can be fewer than the merged column's |

## `samples.tsv`

One row per sample of the union, in the order of `samples` in `study.json`. The
first column, `.sample`, is the sample id. The others are the metadata columns
of all the tables, in order of first appearance.

A column name that occurs in several tables is one column if its class is the
same in all of them and every sample that two tables share has the same value,
or is missing, in both. Otherwise each table gets its own column, named
`<table>.<column>`, and the name is listed in `metadata_conflicts`. No present
study has a conflict.

The levels of a merged factor are the union of the tables' levels, in order of
first appearance. They differ between tables only in `panama-soil`, where the
tables also spell some values differently (`AS-P` in `its`, `AS-Pasture` in
`amf`).

`\N` in a row means that the value is missing or that none of the sample's
tables has the column. To tell these apart, use the `metadata` of the tables
and their `samples.txt`.

## `<table>/samples.txt`

The table's sample ids, one per line, no header, in the table's own order. The
ids are escaped like strings in a `.tsv`. The line number, counted from 0, is
the `sample_index` in `counts.tsv`.

## `<table>/features.tsv`

One row per feature, in the table's own order. The row number, counted from 0
after the header, is the `feature_index` in `counts.tsv`. Columns:

1. `.feature`: feature id, unique in the table;
2. one column per taxonomy rank, in the order of `taxonomy_ranks`;
3. `.sequence`: DNA sequence, only if `has_sequences` is true.

Taxon names are as stored in the BIOM file, except that BIOM has no missing
strings and stores an unassigned rank as an empty string: these are `\N` here.
A rank can be missing above a rank that is present.

## `<table>/counts.tsv`

One row per non-zero count, with the columns `sample_index`, `feature_index`
and `value`. Both indices count from 0. Rows are sorted by `sample_index`, then
`feature_index`, and no pair occurs twice.

## `<table>/tree.tsv`, `tree.json`, `tree.nwk`

`tree.tsv` has one row per edge with the columns `parent`, `child` and
`length`. Nodes are numbered **from 1**, as in the R package ape: tips are
1 to `n_tips`, in the order of `tip_labels`; internal nodes are `n_tips + 1` to
`n_tips + n_nodes`, in the order of `node_labels`. Edges are in depth-first
order: a parent's own edge comes before the edges to its children.

| Key in `tree.json` | Meaning |
|---|---|
| `n_tips`, `n_nodes`, `n_edges` | tips, internal nodes including the root, edges |
| `root` | number of the root node, always `n_tips + 1` |
| `rooted` | `ape::is.rooted()`: false when the root has three or more children |
| `has_edge_lengths` | if false, `length` is `\N` throughout |
| `root_edge` | length of the edge above the root, as a string; null if there is none |
| `edge_order` | ape's name for the row order, `cladewise` |
| `n_singleton_nodes` | internal nodes with one child |
| `n_multifurcations` | internal nodes with more than two children |
| `max_children` | largest number of children of a node |
| `tip_labels` | array of strings; as a set, equal to the feature ids |
| `node_labels` | array of strings, empty where a node has none; null if no node has a label |

The tip order equals the feature order in `glacier-forefield` but not in
`bean-rhizo` or `hmp50`. Node labels are support values kept as text
(`0.868`, and `root` for the root of `bean-rhizo`).

`tree.nwk` is the same tree in Newick format, for convenience.
