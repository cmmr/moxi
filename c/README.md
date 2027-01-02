# The C library

A reader and writer of moxi files in plain C99, with no dependencies but the bundled
Zstandard. It runs on little-endian and big-endian machines, and a file has the same bytes
whichever wrote it.

## Files

| Path | Contents |
|---|---|
| `moxi.h`, `moxi.c` | the reader and writer |
| `moxi_biom.h`, `moxi_biom.c` | optional: BIOM tables, as JSON (BIOM 1.0) and as classic text, to and from moxi |
| `cli/` | the command-line program, with [a guide of its own](cli/README.md) |
| `tools/` | `moxi_dump` (file to JSON), `moxi_recode` (read and rewrite), `moxi_example`, and `moxi_results`, which shows how to keep distances, ordinations, tables of tests and dendrograms |
| `tests/` | unit tests, tests with several threads and programs, and fuzzers (`fuzz/`) |
| `vendor/zstd/` | Zstandard 1.6.0 as one source file (BSD-3-Clause) |

## What it does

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
- `moxi_key_info()` says what the format wants an attribute or a column of the history to be, and
  `moxi_check_tree()` whether parent pointers make a tree.
- `moxi_read_newick()` and `moxi_write_newick()` read and write trees as Newick text, with the
  support values that other programs put into it, and `moxi_place_tips()` gives a tree the entries of an axis.
- `moxi_biom.c`, a file of its own, turns BIOM tables into datasets and back.
- Any number of threads may read from one open file at the same time. Several programs
  may use one path: readers always find a complete file, and writers take turns, or
  fail at once when that is asked for.
- A dataset can be in memory as well as in a file, for the same functions: they read
  either, and a writer makes either. `moxi_writer_open_dataset()` starts one and
  `moxi_add_dataset()` puts in all of another, without copying its arrays, or all but
  some objects, or some samples in another order. `moxi_add_step()` adds a row to its history,
  `moxi_link_field()` turns a field of text into a ref, `moxi_set_feature_axis()` turns
  an axis into one of features, and `moxi_add_file()` does what it takes to add to a file. Datasets do not change, share what
  they have in common, and can use the memory of their caller.
- `moxi_status_class()` sorts errors into a few kinds: invalid, unsupported, limit,
  memory, io and usage. The packages raise errors of these classes.

## Building and testing

```sh
cd c
make            # library object, tests and tools, into ../build
make test       # unit tests
make test-cli   # tests of the command-line program, also on the test files
make fuzz       # read 100,000 damaged files; fuzz-biom and fuzz-newick do so with text
cd ..
bash tools/crosscheck.sh
```

A file ends with the SHA-256 of all the bytes before it, so tools that every
system has can check it, without this library:

```sh
[ "$(head -c -32 FILE | sha256sum | cut -c1-64)" = "$(tail -c 32 FILE | od -An -v -tx1 | tr -d ' \n')" ] && echo good
```

[Section F4.1](../spec/file-format.md#f41-the-file-hash) of the specification has a
variant for macOS.

The cross-check needs Python with zstd support; see
[tools/pyref/README.md](../tools/pyref/README.md). To use the library elsewhere,
copy `c/moxi.h`, `c/moxi.c` and `c/vendor/zstd/` and compile the two `.c`
files with `-Ivendor/zstd`. To use the zstd library of the system (1.4.0 or
later) instead, define `MOXI_SYSTEM_ZSTD` and link `-lzstd`, as
`make SYSTEM_ZSTD=1` does. The Python and R packages have the same choice; see
their README files. Files may then differ in their bytes, and so in their hash,
from those of the vendored version, though not in their content.
