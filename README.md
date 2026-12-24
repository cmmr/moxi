# moxi

**Multi-Omics eXperiment Interchange** - a single-file binary format for
multi-omics datasets (amplicon and shotgun sequencing, protein expression,
metabolites, and similar), with a reference reader and writer in plain C.

> **Status: draft, version 0.1.** The format may still change in ways that
> break files. The specification is [spec/moxi-format.md](spec/moxi-format.md);
> the reasoning behind it is in [docs/design.md](docs/design.md). A C reader
> and writer and an independent Python implementation exist and agree with
> each other on the test files. On top of the C library there are a
> command-line program (`c/cli/`), an R package (`r/`) and a Python package
> (`python/`).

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
  call C. It runs on little-endian and big-endian machines, and a file has the
  same bytes whichever wrote it.

## Layout of this repository

| Path | Contents |
|---|---|
| `spec/moxi-format.md` | Specification of the file format, version 0.1 (draft) |
| `docs/design.md` | Design decisions, their reasons, and open questions |
| `c/moxi.h`, `c/moxi.c` | The reference reader and writer, plain C99 |
| `c/vendor/zstd/` | Zstandard 1.6.0 as one source file (BSD-3-Clause) |
| `c/tests/` | Unit tests, including damaged-file tests, and a fuzzer of the reader (`fuzz/`) |
| `c/tools/` | `moxi_dump` (file to JSON), `moxi_recode` (read and rewrite), `moxi_example` |
| `c/cli/` | `moxi`, the command-line program: `create` (from delimited tables, classic tabular BIOM, metadata, taxonomy and Newick trees, or from a folder that `export --all` wrote), `export`, `info`, `validate`, `dump`. It can make and write out everything a file can hold |
| `python/` | The `moxi` Python package: `moxi.read()`, `moxi.write()` and `Dataset`, with NumPy and optionally pandas and SciPy. `tools/sync-python.sh` keeps its copies of the C core in step |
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
make test-cli   # tests of the command-line program
make fuzz       # read 100,000 damaged files
cd ..
bash tools/crosscheck.sh
```

The cross-check needs Python with zstd support; see
[tools/pyref/README.md](tools/pyref/README.md). To use the library elsewhere,
copy `c/moxi.h`, `c/moxi.c` and `c/vendor/zstd/` and compile the two `.c`
files with `-Ivendor/zstd`. To use the zstd library of the system (1.4.0 or
later) instead, define `MOXI_SYSTEM_ZSTD` and link `-lzstd`, as
`make SYSTEM_ZSTD=1` does. The Python and R packages have the same choice; see
their README files. Files may then differ in their bytes, and so in their hash,
from those of the vendored version, though not in their content.

```sh
build/moxi create -o study.moxi counts.tsv -s samples.tsv -t tree.nwk
build/moxi info study.moxi
pip install ./python        # then: import moxi; moxi.read("study.moxi")
```

[c/cli/README.md](c/cli/README.md) and [python/README.md](python/README.md)
describe the two.

## License

MIT. See [LICENSE](LICENSE). The vendored zstd and the test datasets carry
their own licences, which are kept beside them.
