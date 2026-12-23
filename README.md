# moxi

**Multi-Omics eXperiment Interchange** - a single-file binary format for
multi-omics datasets (amplicon and shotgun sequencing, protein expression,
metabolites, and similar), with a reference reader and writer in plain C.

> **Status: draft, version 0.1.** The format may still change in ways that
> break files. The specification is [spec/moxi-format.md](spec/moxi-format.md);
> the reasoning behind it is in [docs/design.md](docs/design.md). A C reader
> and writer and an independent Python implementation exist and agree with
> each other on the test files. An R package is in `r/`; there is no Python
> package yet.

## Why another format

Existing options (BIOM, phyloseq, rbiom, TreeSummarizedExperiment, h5ad) each
leave something out, and the binary ones need HDF5 to read. moxi aims for:

- **One file, many tables.** Any number of matrices over one shared set of
  samples, each with its own feature axis (ASVs, genes, proteins, metabolites).
- **Everything that belongs with the data.** Sample and feature metadata,
  trees, taxonomic and other hierarchies, missing values, and key-value
  annotations on the file, the axes, the fields and the matrices.
- **Typed, compact storage.** Integers and floats in the narrowest type that
  fits, sparse or dense chosen by the writer, strings, enums, and built-in
  compression.
- **No dependencies.** A small C99 library that can be copied into the `src/`
  directory of an R package, a Python extension, or anything else that can
  call C.

## Layout of this repository

| Path | Contents |
|---|---|
| `spec/moxi-format.md` | Specification of the file format, version 0.1 (draft) |
| `docs/design.md` | Design decisions, their reasons, and open questions |
| `c/moxi.h`, `c/moxi.c` | The reference reader and writer, plain C99 |
| `c/vendor/zstd/` | Zstandard 1.6.0 as one source file (BSD-3-Clause) |
| `c/tests/` | Unit tests, including damaged-file tests |
| `c/tools/` | `moxi_dump` (file to JSON), `moxi_recode` (read and rewrite), `moxi_example` |
| `r/` | The `moxi` R package: `moxi_read()`, `moxi_write()` and helpers. Its `src/` holds copies of the C core, kept in step by `tools/sync-r.sh` |
| `tools/pyref/` | A second implementation in pure Python, written from the specification alone, with the builder and checker for the test files |
| `tools/fixtures/` | R scripts that export BIOM files to a neutral text dump |
| `tools/crosscheck.sh` | Compares the C and Python implementations on every test file |
| `testdata/biom/` | Ten published BIOM tables from five studies, with their licences |
| `testdata/source/` | The same data as plain text |
| `testdata/moxi/` | The five studies as `.moxi` files |

## Building and testing

```sh
cd c
make            # library object, tests and tools, into ../build
make test       # unit tests
cd ..
bash tools/crosscheck.sh
```

The cross-check needs Python with zstd support; see
[tools/pyref/README.md](tools/pyref/README.md). To use the library elsewhere,
copy `c/moxi.h`, `c/moxi.c` and `c/vendor/zstd/` and compile the two `.c`
files with `-Ivendor/zstd`.

## License

MIT. See [LICENSE](LICENSE). The vendored zstd and the test datasets carry
their own licences, which are kept beside them.
