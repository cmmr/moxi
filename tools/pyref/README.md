# moxiref: an independent moxi reader and writer in Python

`moxiref.py` reads and writes moxi files, format version 0.3. It was written
from the specification in `spec/` alone, without looking at the C library, so that
the two can check each other and the specification. It favours strictness over
speed, holds whole files in memory, and is not meant for production use.

| File | Content |
|---|---|
| `moxiref.py` | the module and command line |
| `test_moxiref.py` | tests (unittest) |
| `build_fixtures.py` | builds `testdata/moxi/*.moxi` from `testdata/source` |
| `check_fixtures.py` | compares those files with `testdata/source` |
| `make_corpus.py` | writes the files of section D20, `testdata/valid`, `testdata/invalid` and `testdata/manifest.tsv` |
| `SPEC-ISSUES.md` | points at which the specification was ambiguous, and how each was settled |

## Running it

It needs Python 3.10 or later. Reading or writing compressed files also needs
Python 3.14, which has zstd in its standard library, or the `zstandard`
package. From the root of the repository:

```
python -m venv .venv
.venv/Scripts/python -m pip install zstandard      # Windows
.venv/bin/python -m pip install zstandard          # elsewhere
```

```
.venv/Scripts/python tools/pyref/moxiref.py check FILE
.venv/Scripts/python tools/pyref/moxiref.py check --canonical FILE
.venv/Scripts/python tools/pyref/moxiref.py dump FILE
.venv/Scripts/python tools/pyref/test_moxiref.py
.venv/Scripts/python tools/pyref/build_fixtures.py [STUDY ...]
.venv/Scripts/python tools/pyref/check_fixtures.py [STUDY ...]
.venv/Scripts/python tools/pyref/make_corpus.py [--check]
```

- `check` validates a file. It prints `FILE: valid` and exits with 0, or prints
  `invalid`, `unsupported` or `too large` (section D17.2) with the reason and its
  section to stderr and exits with 1. Departures from a
  SHOULD, non-zero reserved bytes and similar oddities are printed to stderr as
  warnings and do not change the exit status.
- `check --canonical` also checks what a reader can see of section D16: the
  position of every block, and that no array or block is unused. A valid file
  need not pass.
- Both commands recompute the hash of the file (section D4.1) and treat a
  mismatch as an error. This finds damage that no other rule finds, such as a
  changed reserved byte. `--no-verify` leaves it out.
- `dump` validates a file and prints its content as JSON (below). On an invalid
  file it prints nothing to stdout and exits with 1.
- `--max-decoded-size N` and `--max-total-size N` set the limits of section D17.2:
  2^31 bytes for a block by default, and for all blocks together the larger of
  that and 1024 times the length of the file.

## In Python

```python
import moxiref as mx

model = mx.read("x.moxi")                  # raises mx.MoxiError
written = mx.write(model, "y.moxi", codec="zstd", level=9)
data = mx.dumps(model, codec="none")       # bytes instead of files
model = mx.loads(data)
```

- `read(path, *, verify, max_decoded_size, max_total_size, canonical, warnings)`: `warnings` may
  be a list, to which the messages are appended. `verify=False` skips the check
  of the hash; the model then has the stored one, right or wrong.
- `write(model, path, *, codec, level)` returns the model as it was written, and
  leaves its argument alone. The writer adds the file attributes of section D15.1
  that the model does not have: the current time as `file_written`, and
  `moxiref 0.3` as `file_writer`. Values that the model does have are kept, or
  refused when they are malformed. The writer then computes the hash from the
  bytes of the file, and the returned model has it as `sha256`. It cannot be
  chosen: a `sha256` in the argument is ignored.
- Before `write()` writes anything, it reads the bytes back with the validating
  reader and compares the result with the model. A model that would give an
  invalid file raises `MoxiError`. So does what only a writer must refuse: an entry of
  `derived_from` that is not a hash.
- `complete(model)` returns the model with the version and those two attributes
  filled in, without writing it and without a `sha256`. `dumps(model)` returns the
  bytes of the file, and `file_sha256(data)` the hash that such bytes ought to
  have in their trailer.
- For content that was **changed after reading**, use `derive(parents, model)`:
  `parents` is the model read from the old file, or a list of models when several
  files were merged, and `model` is the new content. In the result, `derived_from`
  lists the `sha256` of each parent and nothing else, since the key lists direct
  parents only. `file_written` and `file_writer` are gone, so that the writer
  supplies new ones, and so is a `file_author` that is the same as a parent's.
  Everything else stays as `model` has it, `identifier` and the `data_` keys too.
  For example:

  ```python
  old = mx.read("x.moxi")
  new = copy.deepcopy(old)
  ...                                      # change `new`
  mx.write(mx.derive(old, new), "y.moxi")
  ```
- `add_step(model, *, time, tool, version, action, parameters, citations, inputs,
  environment, duration)` returns the model with one more row in its history. All are
  optional, and what is left out is a missing value.
- `MoxiError.section` is the section of the broken rule, or `"model"` when the
  model does not have the shape described below. It has two subclasses:
  `MoxiUnsupported`, for a version, code, flag bit or critical table that this
  reader does not know (section D1), and `MoxiLimit`, for a file that decodes to
  more than the caller allows (section D17.2).
- `array()` and `make_matrix()` help to build models. `matrix_cells()` expands
  a matrix model to full rows. `default_matrix(model)` returns the matrix to use
  when none is named, by the three steps of section D17.4, or raises `MoxiError`.
  `axis_key(model, axis, key)` gives the number of the field that a structural key
  such as `"subject_key"` names for an axis, or None.

The writer stores what the model says. It does not narrow integers, turn floats
into integers or change a layout; the SHOULD rules of sections D16.3 and D16.4 are
left to whoever builds the model. `make_matrix()` applies the rules for choosing a
layout and for closing chunks.

Filters: shuffle for numeric arrays wider than one byte; delta then shuffle for
offsets, column numbers, maps and parents; none for bitmaps, text, one-byte
types and the directory. A block that zstd does not shrink is stored without
codec and filter.

## Model schema

A model is a dict that mirrors the object tables of the file. It holds every
logical detail, including physical types and chunks, but nothing about blocks,
offsets, compression, array numbers or shared arrays. Objects refer to each
other by record number, as in the file.

After `written = write(model, path)`, `read(path) == written` holds for every
valid model. `written` is equal to `model` but for `sha256`, when `model` has a
version and the file attributes `file_written` and `file_writer`. Two notes on
floats: NaN must be the object `math.nan` for `==` to work, because Python lists
compare identical objects as equal (`read` always returns that object), and the
sign and payload of NaNs are not kept.

All keys are required, and no others are allowed. When writing, `version` and
`sha256` may be left out, and so may those two attributes. Keys marked "or None"
take `None` when the file has `NONE`.

**File**

| Key | Value |
|---|---|
| `version` | `[0, 3]` |
| `sha256` | the hash of the file (section F4.1) in text form, 64 hexadecimal digits; ignored when writing |
| `axes`, `fields`, `matrices`, `trees`, `hierarchies`, `attributes` | lists of the objects below, in the order of their tables |

**Axis**

| Key | Value |
|---|---|
| `name` | string |
| `feature` | bool: whether the entries are features; False for the first axis, which is that of the samples |
| `ids` | list of strings; its length is the axis length |

**Field**

| Key | Value |
|---|---|
| `name` | string |
| `owner_type` | `"axis"`, `"matrix_rows"`, `"matrix_cols"` or `"history"` |
| `owner` | record number, 0 for the history table |
| `values` | array |
| `reason` | array or None |

**Matrix**

| Key | Value |
|---|---|
| `name` | string |
| `row_axis`, `col_axis` | axis numbers |
| `row_map`, `col_map` | array or None |
| `n_rows`, `n_cols` | integers |
| `elem_type` | name of a physical type, `"bool"` to `"float64"` |
| `layout` | `"dense"` or `"sparse"` |
| `implicit_missing` | bool: a cell that a sparse matrix does not store is missing, and not zero |
| `symmetric` | bool |
| `chunks` | list of chunks |

**Chunk**

| Key | Value |
|---|---|
| `row_count` | integer |
| `offsets` | list of integers, or None for dense |
| `indices` | list of integers, or None for dense |
| `values` | list of values of type `elem_type`, with None for missing, also where the file says so by a stored zero, and which does not occur with `implicit_missing`; or None when a sparse bool chunk omits its values |

`row_start` and `n_stored` follow from the rest and are left out. The reader has
checked them.

**Tree**

| Key | Value |
|---|---|
| `name` | string |
| `axis` | axis number |
| `rooted` | bool |
| `parent` | array; its length is `n_nodes`, and the value 4294967295 (`NONE`) means "no parent" |
| `length`, `label`, `support` | array or None |

**Hierarchy**

| Key | Value |
|---|---|
| `name` | string |
| `axis` | axis number |
| `levels` | list of `{"field": number, "confidence": number or None}` |

**Attribute**

| Key | Value |
|---|---|
| `key` | string |
| `owner_type` | `"file"`, `"axis"`, `"field"`, `"matrix"`, `"tree"` or `"hierarchy"` |
| `owner` | record number, 0 for the file |
| `scalar` | bool |
| `value` | array, also when `scalar` is true |

**Array**

| Key | Present | Value |
|---|---|---|
| `type` | always | `"bool"`, `"int8"`, `"int16"`, `"int32"`, `"int64"`, `"uint8"`, `"uint16"`, `"uint32"`, `"uint64"`, `"float32"`, `"float64"`, `"string"` or `"list"` |
| `logical` | always | `"none"`, `"enum"`, `"date"`, `"datetime"` or `"ref"` |
| `ordered` | enum only | bool |
| `levels` | enum only | list of strings |
| `axis` | ref only | axis number |
| `data` | always | list with one item per element, None when missing |
| `child` | list only | array of the items of all elements, end to end; not a list |

`data` holds bools, integers, floats or strings, by `type`. Enums hold their
codes, dates and datetimes their integers, refs their entry numbers. A float32
is held as the float64 of the same value.

For a list array, `data` holds the **number of child elements** of each element,
None for a missing list. So `[[7, 8], missing, []]` is

```python
{"type": "list", "logical": "none", "data": [2, None, 0],
 "child": {"type": "int8", "logical": "none", "data": [7, 8]}}
```

## JSON layout of `dump`

The output is the model as `read()` returns it, printed by fixed rules, so that a second program can
produce the same bytes from the same file. `test_json_layout` in the tests has a
complete example.

1. The text is UTF-8 without a byte order mark. Lines end with LF, also on
   Windows, and the last line ends with one LF.
2. **Objects** are printed over several lines: `{`, LF, the members, then `}` at
   the indentation of the line on which the object began. Every member is on a
   new line, indented by two more spaces: the key in quotes, a colon, one space,
   the value. A comma directly follows every member but the last.
3. Members come in the order of the tables above. At the top level that is
   `version`, `sha256`, `axes`, `fields`, `matrices`, `trees`, `hierarchies`,
   `attributes`. In an array it is `type`, `logical`, `ordered`, `levels`,
   `axis`, `data`, `child`, and only the members marked present for that array
   are printed. All other objects always have all their members, with `null` for
   None. `sha256` is a string: the 32 bytes of the field in the trailer as 64
   hexadecimal digits in lower case.
4. **Lists of objects** (`axes`, `fields`, `matrices`, `chunks`, `trees`,
   `hierarchies`, `attributes`, and `levels` of a hierarchy) are printed over
   several lines: `[`, LF, the objects, each beginning on a new line indented by
   two more spaces than the line with the key, separated by a comma and LF, then
   LF and `]` at the indentation of the key.
5. **Lists of values** (`version`, `ids`, `offsets`, `indices`, `values` of a
   chunk, `data`, and `levels` of an enum) are printed on one line, with commas
   and no spaces: `[1,null,3]`.
6. Any empty list is `[]`.
7. **Integers** are decimal, without a plus sign or leading zeros. The full
   range of int64 and uint64 occurs. In C, use `PRId64` and `PRIu64`.
8. **Floats** are what C's `printf("%.17g", x)` prints for the value as a
   `double`, also for float32. So 5 prints as `5`, 0.1 as `0.10000000000000001`,
   negative zero as `-0` and 1e300 as `1.0000000000000001e+300`. The exponent
   has a sign and at least two digits. The decimal separator is always a point,
   so a C program must run in the "C" locale. NaN, whatever its sign and
   payload, and the infinities are the strings `"NaN"`, `"Infinity"` and
   `"-Infinity"`.
9. **Bools** are `true` and `false`. Missing elements are `null`.
10. **Strings** are in double quotes. `"` becomes `\"` and `\` becomes `\\`.
    Bytes 0x01 to 0x1F become `\u00` and two lower-case hexadecimal digits, with
    no short forms such as `\n`. All other bytes, 0x7F included, are copied
    unchanged.

A reader in C can print this in one pass over the tables: AXIS, FIELD, MATRIX
(with the chunks of each matrix), TREE, HIERARCHY (with its levels) and ATTR. A
list's `data` is the differences of its offsets.

Two files whose dumps differ only in `sha256` have the same logical content.
Their hashes differ when their bytes do, for example with other compression. The
dump does not show array and block numbers, sharing, compression, reserved bytes, unknown
tables, or arrays and blocks that nothing refers to.

## Fixtures

`build_fixtures.py` writes one file per study of `testdata/source`, with zstd
level 19. Running it again gives the same bytes, given the same version of zstd.

| Dump | File |
|---|---|
| union of the samples | axis `sample` |
| `samples.tsv` | fields on that axis: integers in the narrowest type, unsigned if possible; doubles as float64; factors as enums |
| each table | a feature axis and a matrix, both named after the table; rows are the table's samples, with a `row_map` unless they are all samples in the same order |
| taxonomy ranks | string fields on the feature axis and a hierarchy `taxonomy` |
| sequences | string field `sequence` |
| `counts.tsv` | narrowest unsigned type; layout and chunks by `make_matrix()`; attribute `value_type` = `count` |
| `tree.tsv`, `tree.json` | tree `phylogeny`; node labels in `label` |
| BIOM attributes on which all tables of the study agree | file attributes: `id` as `title`, `comment`, all others as `biom:<name>` |
| BIOM attributes that differ between tables | attributes of each matrix: `id` as `description`, all others as `biom:<name>` |
| first table, when there are several | file attribute `default` |
| name of the study | file attribute `identifier` |
| latest BIOM `creation-date` of the study | file attribute `file_written` |
| nothing | file attribute `file_writer` = `moxiref build_fixtures 0.3` |

The writer would supply a new `file_written` each time. To keep the output
reproducible, the builder sets it to the time of the study's last BIOM file. It
should be the time when the `.moxi` file was written, so this is a stand-in for
the sake of the tests. The hash then follows from the bytes: it stays the same
until the data, the builder or the version of zstd changes.

The matrices have no `run_date`, because BIOM records when its file was made
(kept as `biom:creation_date`) and not when the sequencing was done.

`check_fixtures.py` shares no code with the builder. It reads each file with
`read()` and compares every identifier, metadata value, factor level, taxon,
sequence, count and attribute with the dump, and the hash with its own
computation. Trees are compared without node
numbers, as sets of (parent clade, child clade, length) and (clade, label).

## Test files

`make_corpus.py` writes the small files that section D20 of the specification
describes, and the expected content of the valid ones, as `dump` prints it. It
checks that `moxiref` says of each file what the manifest says, with the same
section. `--check` compares the result with what is there and writes nothing.

An invalid file is made from a model that breaks a rule, or by changing bytes of
a correct file and making its checksums right again. The files are not
compressed, and the zstd frames in a few of them are made by hand, so running the
program again gives the same bytes on every machine and with every version of
zstd. To add a file, call `valid()`, `invalid()` or `unsupported()` in it. The
tests of the C library, the R package and the Python package read the manifest
and need no change.

## Specification issues

[SPEC-ISSUES.md](SPEC-ISSUES.md) lists the points at which the specification
used to be ambiguous. Where a reader has a choice, `check` does
this:

- keys that differ from a registered one only by case, and entries of
  `derived_from` that are not hashes, give a warning;
- padding that is not zero is an error, though readers need not check it.
