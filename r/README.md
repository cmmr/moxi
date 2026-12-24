# moxi for R

Reads and writes [moxi](https://github.com/cmmr/moxi) files: one multi-omics
dataset - matrices, sample and feature metadata, trees, taxonomies, attributes -
in one compressed binary file. The package needs no other packages and no
system libraries.

> The file format is a draft (version 0.2). It may still change in ways that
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
#> <moxi> hmp50.moxi, 45,336 bytes, format version 0.2
#> file_writer: moxiref build_fixtures 0.2
#> file_written: 2023-09-22 00:39:26 UTC
#> identifier: hmp50
#> title: Human Microbiome Project - 50 Sample Demo
#> (8 more attributes)
#> axes:
#>   sample  sample   50 entries, 4 fields
#>   16s     feature  490 entries, 7 fields
#> matrices:
#>   16s  50 x 490  (sample x 16s), uint16, sparse
#> trees:
#>   phylogeny  on 16s, 489 internal nodes
#> hierarchies:
#>   taxonomy  on 16s: Kingdom > Phylum > Class > Order > Family > Genus

x <- moxi_read(file)

moxi_matrix(x)[1:3, 1:4]     # samples in rows; use t() for samples in columns
#>       Unc01yki Unc53100 LtbAci52 CnbTube3
#> HMP01        0     1083        0        0
#> HMP02        0      543        0        0
#> HMP03        0      301        0        0

moxi_fields(x)[1:3, ]        # sample metadata
moxi_hierarchy(x)[1:3, ]     # taxonomy of the features
moxi_phylo(x)                # tree, as an ape "phylo" object
```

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

x$axes$sample$field_info$age$attributes$unit <- "years"

moxi_write(x, "example.moxi")
```

Integers stay integers and doubles stay doubles, also when all of them are whole
numbers. Counts that are in a matrix of doubles, as in every sparse matrix of the
Matrix package, are stored as integers with
`moxi_add_matrix(x, "16s", counts, type = "integer")`.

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
`moxi.h` and R, and the comment at its top documents what it returns, so that
other packages can include it.

`tools/crosscheck.R` compares this package with the C and Python implementations.
The tests also read the files of `../testdata/manifest.tsv` when the environment
variable `MOXI_TESTDATA` has the full path of that folder.

## License

MIT. The bundled Zstandard library has a BSD license; see
[inst/COPYRIGHTS](inst/COPYRIGHTS).
