# moxi for R

Reads and writes [moxi](https://github.com/cmmr/moxi) files: one multi-omics
dataset - matrices, sample and feature metadata, trees, taxonomies, attributes -
in one compressed binary file. The package needs R 4.0 or later, no other packages
and no system libraries.

> The file format is a draft (version 0.3). It may still change in ways that
> break files.

## Installation

The package is in the `r` directory of the repository:

```r
remotes::install_github("cmmr/moxi", subdir = "r")
```

It compiles the Zstandard library, which takes about half a minute.

## Reading

```r
library(moxi)
file <- system.file("extdata", "hmp50.moxi", package = "moxi")

moxi_info(file)
#> <moxi> hmp50.moxi
#> ├── @biom:creation_date 2023-09-22 00:39:26 UTC
#> ...
#> ├── @identifier hmp50
#> └── @title Human Microbiome Project - 50 Sample Demo
#>
#> axes
#> ├── samples <n = 50, 4 fields>
#> └── 16s_features <n = 490, 7 fields>
#>     ├── 16s_phylogeny <tree: rooted>
#>     └── 16s_taxonomy <hierarchy: Kingdom, Phylum, Class, Order, Family, Genus>
#>
#> matrices
#> └── 16s <uint16: 50 samples × 490 16s_features>

x <- moxi_read(file)

moxi_matrix(x)[1:3, 1:4]     # samples in rows; use t() for samples in columns
#>       Unc01yki Unc53100 LtbAci52 CnbTube3
#> HMP01        0     1083        0        0
#> HMP02        0      543        0        0
#> HMP03        0      301        0        0

moxi_matrix(file, rows = c("HMP07", "HMP11")) # some rows, without reading the others
moxi_fields(x)[1:3, ]        # sample metadata
moxi_hierarchy(x)[1:3, ]     # taxonomy of the features
moxi_phylo(x)                # tree, as an ape "phylo" object
```

Errors have classes, for use with `tryCatch()`: `moxi_invalid` for a file that
breaks a rule of the format or is damaged, `moxi_unsupported` for one that needs a
newer version of the package, and `moxi_limit`, `moxi_memory`, `moxi_io` and
`moxi_usage`. All are of the class `moxi_error`, too.

## Writing

```r
counts <- matrix(
  c(5L, 0L, 3L, 0L, 9L, 1L), nrow = 2,
  dimnames = list(c("s1", "s2"), c("asv1", "asv2", "asv3")))

x <- moxi_new(
  matrices   = list("16s" = counts),
  samples    = data.frame(age = c(31, NA), row.names = c("s1", "s2")),
  features   = data.frame(Phylum = c("Bacillota", "Bacillota", NA), Genus = c("Blautia", NA, NA),
                          row.names = colnames(counts)),
  taxonomy   = c("Phylum", "Genus"),
  attributes = list(title = "An example", data_license = "CC-BY-4.0"))

x$axes$samples$field_info$age$attributes$unit <- "years"

moxi_write(x, "example.moxi")
```

Subjects, and what is known of them, are a table of their own. `moxi_add_ref()` makes the
field `samples.subject`, which has the identifiers as text, refer to that table:

```r
x <- moxi_new(samples = data.frame(subject = c("anna", "ben"), row.names = c("s1", "s2")))
x <- moxi_add_axis(
  x, "subjects", data.frame(sex = c("female", "male"), row.names = c("anna", "ben")))
x <- moxi_add_ref(x, "subject", to = "subjects")
```

A tree is a `"phylo"` object of the package ape, a file in Newick format, or Newick text. The file gives
the tree its name:

```r
x <- moxi_add_tree(x, "phylogeny.nwk", axis = "asvs")
moxi_phylo(x)       # for ape
moxi_newick(x)      # as text
```

`moxi_ref()` makes such a column for a new table:

```r
x <- moxi_add_axis(
  x, "medications",
  entries = data.frame(
    subject = moxi_ref("ben", "subjects"), drug = "metformin", date = as.Date("2025-06-01"), row.names = "M1"))

moxi_fields(x, "medications")
#>    subject      drug       date
#> M1     ben metformin 2025-06-01
```

With the name of a file in place of an object, `moxi_add_matrix()`, `moxi_add_axis()`,
`moxi_add_tree()` and `moxi_add_hierarchy()` add to the file, without reading its matrices:

```r
moxi_add_matrix("example.moxi", "metabolites", m)
```

The names of the rows and columns say which axes the matrix is over. Here the samples are found in
the rows, and the columns make a new axis, `metabolites_cols`. A matrix with the samples in its
columns is turned. `col_axis` and `row_axis` name the axes outright.

Axes, matrices, trees and hierarchies need names that differ from each other, and letter case does not
tell two names apart. A tree without a name is called `tree1`, and a hierarchy `hierarchy1`.

An axis is one of features when a matrix of samples by this axis comes in, unless you say
otherwise. The components of an ordination are not features, so they need `feature = FALSE`.

The file gets a row in its history that says what was added. The `inputs` of the row have the
hash of the file as it was before. `step` says more: what to cite, which other moxi files were
read, the environment and how long it took.

```r
moxi_add_matrix(
  "example.moxi", "bray", vegan::vegdist(counts),
  step = list(citations = "10.2307/1942268", duration = 0.2))
```

`moxi_add_ref()` makes a column of text that the file has already refer to an axis, for example
when the table of specimens comes later than the samples. Every value must be on that axis:

```r
moxi_add_axis("example.moxi", "specimens", specimens)
moxi_add_ref("example.moxi", "specimen", to = "specimens")
```

moxi never links a field by itself. When every value of a field of text is an identifier of another
axis, a message shows the call of `moxi_add_ref()` to make.

When no matrix is named, the first one of the file is meant. `moxi_set_default()` names another:

```r
moxi_set_default("example.moxi", "metabolites")
```

Integers stay integers and doubles stay doubles, also when all of them are whole
numbers. Counts that are in a matrix of doubles, as in every sparse matrix of the
Matrix package, are stored as integers with
`moxi_add_matrix(x, "16s", counts, type = "integer")`.

A matrix is stored dense, sparse without its zeros or sparse without its missing cells,
whichever is the smallest, and reads the same. Only with `sparse = TRUE` you see which: the
Matrix package counts every cell without an entry as zero, and the attribute
`moxi_implicit = "missing"` says that they are unknown.

Programs that write the same file take turns: `moxi_write()` waits until another one is
done, or fails with `lock = "fail"`. Reading never waits.

`?moxi` describes the object, the types and what R cannot represent.

## Development

`src/moxi.c` and `src/moxi.h` are copies of files in `../c`, and
`src/zstd/zstd.c`, `src/zstd.h` and `src/zstd_errors.h` of files in
`../c/vendor/zstd`. Do not edit them here: run `tools/sync-r.sh` in the
repository after changing the originals.

To link the zstd library of the system (1.4.0 or later) instead of compiling
the copy, set two environment variables. Files are then compressed by another
version of zstd, which may give other bytes for the same content.

```sh
MOXI_ZSTD_CPPFLAGS=-DMOXI_SYSTEM_ZSTD MOXI_ZSTD_LIBS=-lzstd R CMD INSTALL r
```

`src/moxi_r_read.c` holds all code that reads files into R. It depends only on
`moxi.h` and R, and the comment at its top documents what it returns and the
classes of the errors that it raises, so that other packages can include it.
`src/moxi_r_write.c` hands vectors to the library as they are in memory; the
library finds the NAs and chooses the stored types, the layout and the chunks.

`tools/crosscheck.R` compares this package with the C and Python implementations.
The tests also read the files of `../testdata/manifest.tsv` when the environment
variable `MOXI_TESTDATA` has the full path of that folder.

## License

MIT. The bundled Zstandard library has a BSD license; see
[inst/COPYRIGHTS](inst/COPYRIGHTS).
