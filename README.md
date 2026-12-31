# moxi

**Multi-Omics eXperiment Interchange** - a single-file binary format for
multi-omics datasets (amplicon and shotgun sequencing, protein expression,
metabolites, and similar), with a reference reader and writer in plain C.

> **Status: draft, version 0.3.** The format may still change in ways that
> break files, and files of version 0.2 are not read any more. The
> specification is in [spec/](spec/README.md): how a file is laid out
> ([file-format.md](spec/file-format.md)), what a reader or writer of your own
> has to do ([development.md](spec/development.md)), and recommended names and
> usage ([standard-usage.md](spec/standard-usage.md)). The reasoning behind
> it is in [docs/design.md](docs/design.md). A C reader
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
- **Subjects and related tables.** Whom the samples were taken from, and what is known
  of them - medications, readings at their own times - are tables of their own, tied
  together by references. Keys say which columns hold the subject and the time.
- **Typed, compact storage.** Integers stay integers, in the narrowest type
  that fits, and floating-point numbers stay floating point; sparse or dense
  chosen by the writer, strings, enums, and built-in compression.
- **No dependencies.** A small C99 library that can be copied into the `src/`
  directory of an R package, a Python extension, or anything else that can
  call C. It runs on little-endian and big-endian machines, and a file has the
  same bytes whichever wrote it.

## Layout of this repository

| Path | Contents |
|---|---|
| `spec/file-format.md` | Specification, version 0.3 (draft): the layout of a file on disk, and what every byte means |
| `spec/development.md` | Specification: the rules that make a file valid, and what readers and writers must do. For those who write their own |
| `spec/standard-usage.md` | Specification: recommended names, attributes, units and ways to arrange a study, which nothing enforces. For those who put data into files |
| `plans/` | Work that is decided and not yet done |
| `docs/design.md` | Design decisions, their reasons, and open questions |
| `c/moxi.h`, `c/moxi.c` | The reference reader and writer, plain C99 |
| `c/moxi_biom.h`, `c/moxi_biom.c` | An optional addition to the library: BIOM tables, as JSON (BIOM 1.0) and as classic text, to and from moxi. HDF5 (BIOM 2.x) is not read; `biom convert --to-json` converts it |
| `c/vendor/zstd/` | Zstandard 1.6.0 as one source file (BSD-3-Clause) |
| `c/tests/` | Unit tests, including damaged-file tests, datasets, several threads and several programs, and a fuzzer of the reader and of datasets (`fuzz/`) |
| `c/tools/` | `moxi_dump` (file to JSON), `moxi_recode` (read and rewrite), `moxi_example`, and `moxi_results`, an example of how to keep distances, ordinations, tables of tests and dendrograms |
| `c/cli/` | `moxi`, the command-line program: `create` (from delimited tables, BIOM tables in JSON or as text, metadata, taxonomy and Newick trees, or from a folder that `export --all` wrote), `add` (the same to an existing file), `export`, `info`, `validate`, `dump`. It can make and write out everything a file can hold. `docs/` describes how it reads Newick trees ([newick.md](c/cli/docs/newick.md)) and the folder of text files that holds a whole dataset ([text-form.md](c/cli/docs/text-form.md)) |
| `python/` | The `moxi` Python package: `moxi.read()`, `moxi.write()` and `Dataset`, with NumPy and optionally pandas and SciPy. `tools/sync-python.sh` keeps its copies of the C core in step |
| `r/` | The `moxi` R package: `moxi_read()`, `moxi_write()`, `moxi_add_matrix()` and helpers. Its `src/` holds copies of the C core, kept in step by `tools/sync-r.sh` |
| `tools/pyref/` | A second implementation in pure Python, written from the specification alone, with the builder and checker for the test files |
| `tools/fixtures/` | R scripts that export BIOM files to a neutral text dump |
| `tools/crosscheck.sh` | Compares the C and Python implementations on every test file |
| `testdata/biom/` | Ten published BIOM tables from five studies, with their licences |
| `testdata/source/` | The same data as plain text |
| `testdata/moxi/` | The five studies as `.moxi` files |
| `testdata/valid/`, `testdata/invalid/` | Some 250 small files for testing a reader: valid ones for every construct, each with its content as JSON, and ones that break one rule each. `testdata/manifest.tsv` says what a reader must report for each |

## The C library

`c/moxi.h` documents every function. The library makes the decisions that every
program would otherwise make for itself, so the command-line program and the two
packages are thin:

- `moxi_write_matrix()` and `moxi_add_values()` take numbers as they are in memory:
  any integer or floating-point type, by row or by column, whole or as compressed
  rows or columns, with missing elements marked by a bitmap or by a value such as
  R's `NA`. The library picks the narrowest type, dense or sparse, and the chunks.
- `moxi_read_matrix_dense()` and `moxi_read_matrix_sparse()` give a matrix, or some
  of its rows, in the type and the order that is asked for. 64-bit integers stay
  exact.
- `moxi_axis_key()` says which field holds the subject, which the time, and which the
  processing batch, of a table.
- `moxi_key_info()` says what the format wants an attribute to be, and
  `moxi_check_tree()` whether parent pointers make a tree.
- `moxi_biom.c`, a file of its own, turns BIOM tables into datasets and back.
- Any number of threads may read from one open file at the same time. Several programs
  may use one path: readers always find a complete file, and writers take turns, or
  fail at once when that is asked for.
- A dataset can be in memory as well as in a file, for the same functions: they read
  either, and a writer makes either. `moxi_writer_open_dataset()` starts one and
  `moxi_add_dataset()` puts in all of another, without copying its arrays, or all but
  some objects, or some samples in another order. `moxi_add_step()` adds a row to its history, and
  `moxi_add_file()` does what it takes to add to a file. Datasets do not change, share what
  they have in common, and can use the memory of their caller.
- `moxi_status_class()` sorts errors into a few kinds: invalid, unsupported, limit,
  memory, io and usage. The packages raise errors of these classes.

## Building and testing

```sh
cd c
make            # library object, tests and tools, into ../build
make test       # unit tests
make test-cli   # tests of the command-line program, also on the test files
make fuzz       # read 100,000 damaged files
cd ..
bash tools/crosscheck.sh
```

A file ends with the SHA-256 of all the bytes before it, so tools that every
system has can check it, without this library:

```sh
[ "$(head -c -32 FILE | sha256sum | cut -c1-64)" = "$(tail -c 32 FILE | od -An -v -tx1 | tr -d ' \n')" ] && echo good
```

[Section F4.1](spec/file-format.md#f41-the-file-hash) of the specification has a
variant for macOS.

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
build/moxi add study.moxi -m metabolites=metabolites.tsv
build/moxi info study.moxi
pip install ./python        # then: import moxi; moxi.read("study.moxi")
```

[c/cli/README.md](c/cli/README.md) and [python/README.md](python/README.md)
describe the two.

## License

MIT. See [LICENSE](LICENSE). The vendored zstd and the test datasets carry
their own licences, which are kept beside them.
