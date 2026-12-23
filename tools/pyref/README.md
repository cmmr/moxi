# moxiref: an independent moxi reader and writer in Python

`moxiref.py` reads and writes moxi files, format version 0.1. It was written
from `spec/moxi-format.md` alone, without looking at the C library, so that
the two can check each other and the specification. It favours strictness over
speed, holds whole files in memory, and is not meant for production use.

| File | Content |
|---|---|
| `moxiref.py` | the module and command line |
| `test_moxiref.py` | tests (unittest) |
| `build_fixtures.py` | builds `testdata/moxi/*.moxi` from `testdata/source` |
| `check_fixtures.py` | compares those files with `testdata/source` |
| `SPEC-ISSUES.md` | points at which the specification is still ambiguous |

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
```

- `check` validates a file. It prints `FILE: valid` and exits with 0, or prints
  the broken rule and its section to stderr and exits with 1. Departures from a
  SHOULD, non-zero reserved bytes and similar oddities are printed to stderr as
  warnings and do not change the exit status.
- `check --canonical` also checks what a reader can see of section 16: the
  position of every block, the order of STRINGS, and that no array, block or
  string is unused. A valid file need not pass.
- `dump` validates a file and prints its content as JSON (below). On an invalid
  file it prints nothing to stdout and exits with 1.
- `--max-decoded-size N` sets the limit of section 5.3 (default 2^31 bytes per
  block).

## In Python

```python
import moxiref as mx

model = mx.read("x.moxi")                  # raises mx.MoxiError
written = mx.write(model, "y.moxi", codec="zstd", level=9)
data = mx.dumps(model, codec="none")       # bytes instead of files
model = mx.loads(data)
```

- `read(path, *, max_decoded_size, canonical, warnings)`: `warnings` may be a
  list, to which the messages are appended.
- `write(model, path, *, codec, level)` returns the model as it was written, and
  leaves its argument alone. The writer adds the file attributes of section 15.1
  that the model does not have: a random version 4 UUID as `uuid`, the current
  time as `modified`, and the value of `modified` as `created`. The returned
  model shows them. Values that the model does
  have are kept, or refused when they are malformed. `write()` builds the file in
  memory, reads it back with the validating reader and compares the result with
  the model. A model that would give an invalid file raises `MoxiError`, and
  nothing is written. So does an attribute that only a writer must refuse: a key
  without a namespace that section 15 does not register for that kind of owner,
  or a registered key with another type.
- `complete(model)` returns the model with those attributes and the version
  filled in, without writing it. `dumps(model)` adds them too, but returns only
  bytes, so pass it `complete(model)` when the values matter.
- `write(read(path), other)` keeps all three attributes, which is right for the
  same content in another encoding. For **changed content**, use
  `derive(parent, model)`: `parent` is the model read from the old file, `model`
  the new content. It returns the new content without `uuid` and `modified`, so
  that the writer generates them, with the parent's `created`, and with the
  parent's `uuid` added at the end of `derived_from`. Entries that `model`
  already has there stay, so a changed copy of the parent lists its whole line
  of ancestors. For example:

  ```python
  old = mx.read("x.moxi")
  new = copy.deepcopy(old)
  ...                                      # change `new`
  mx.write(mx.derive(old, new), "y.moxi")
  ```
- `MoxiError.section` is the section of the broken rule, or `"model"` when the
  model does not have the shape described below. `MoxiUnsupported`, a subclass,
  is raised for versions and codes that this reader does not know.
- `array()` and `make_matrix()` help to build models. `matrix_cells()` expands
  a matrix model to full rows. `default_matrix(model)` returns the matrix to use
  when none is named, by the three steps of section 15.1, or raises `MoxiError`.

The writer stores what the model says. It does not narrow integers, turn floats
into integers or change a layout; the SHOULD rules of section 10.2 are left to
whoever builds the model. `make_matrix()` applies the rules for choosing a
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
valid model, and `read(path) == model` for every valid model that has a version
and the file attributes `uuid`, `created` and `modified`. Two notes on floats: NaN must be the object `math.nan` for `==` to work, because Python lists compare
identical objects as equal (`read` always returns that object), and the sign and
payload of NaNs are not kept.

All keys are required, and no others are allowed. The exception is `version`,
which may be left out when writing. The attributes `uuid`, `created` and
`modified` may be left out of `attributes` when writing, too. Keys marked "or None" take `None` when the
file has `NONE`.

**File**

| Key | Value |
|---|---|
| `version` | `[0, 1]` |
| `axes`, `fields`, `matrices`, `trees`, `hierarchies`, `attributes` | lists of the objects below, in the order of their tables |

**Axis**

| Key | Value |
|---|---|
| `name` | string |
| `role` | `"sample"`, `"feature"` or `"other"` |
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
| `symmetric` | bool |
| `chunks` | list of chunks |

**Chunk**

| Key | Value |
|---|---|
| `row_count` | integer |
| `offsets` | list of integers, or None for dense |
| `indices` | list of integers, or None for dense |
| `values` | list of values of type `elem_type`, with None for missing; or None when a sparse bool chunk omits its values |

`row_start` and `n_stored` follow from the rest and are left out. The reader has
checked them.

**Tree**

| Key | Value |
|---|---|
| `name` | string |
| `axis` | axis number |
| `rooted` | bool |
| `parent` | array; its length is `n_nodes`, and the value `n_nodes` means "no parent" |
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
| `child` | list only | array of the values of all elements, end to end |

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

The output is the model, printed by fixed rules, so that a second program can
produce the same bytes from the same file. `test_json_layout` in the tests has a
complete example.

1. The text is UTF-8 without a byte order mark. Lines end with LF, also on
   Windows, and the last line ends with one LF.
2. **Objects** are printed over several lines: `{`, LF, the members, then `}` at
   the indentation of the line on which the object began. Every member is on a
   new line, indented by two more spaces: the key in quotes, a colon, one space,
   the value. A comma directly follows every member but the last.
3. Members come in the order of the tables above, for example `type`,
   `logical`, `ordered`, `levels`, `axis`, `data`, `child` for an array. An
   array has only the members marked present for it. All other objects always
   have all their members, with `null` for None.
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

Two files with equal dumps have the same logical content. The dump does not show
array and block numbers, sharing, compression, unused records, reserved bytes or
unknown tables.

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
| BIOM attributes on which all tables of the study agree | file attributes: `id` as `title`, `comment`, `generated-by` as `generator`, all others as `biom:<name>` |
| BIOM attributes that differ between tables | attributes of each matrix: `id` as `description`, all others as `biom:<name>` |
| first table, when there are several | file attribute `default` |
| BIOM `creation-date` of each table | attribute `generated` of its matrix |
| earliest and latest `creation-date` of the study | file attributes `created` and `modified` |
| all files of the study | file attribute `uuid` |

The writer would generate `uuid`, `created` and `modified` anew each time. To
keep the output reproducible, the builder supplies all three:

- `uuid` is a version 5 UUID, in a namespace fixed in the code, of a SHA-256 in
  hexadecimal: that of the text that `sha256sum` would print for all files of the
  study's dump, with paths relative to the study and sorted. It changes when the
  data changes, and not when only the builder does.
- `created` is the time of the study's first BIOM file, as section 15.1 asks of
  converters.
- `modified` is the time of its last one. It should be the time when the `.moxi`
  file was written, so this is a stand-in for the sake of the tests. So is
  `generated`: BIOM records when its file was made, not when the sequencing was
  done.

`check_fixtures.py` shares no code with the builder. It reads each file with
`read()` and compares every identifier, metadata value, factor level, taxon,
sequence, count and attribute with the dump. Trees are compared without node
numbers, as sets of (parent clade, child clade, length) and (clade, label).

## Specification issues

[SPEC-ISSUES.md](SPEC-ISSUES.md) lists what the specification still leaves open,
and what this module does there. These choices affect which files `check`
accepts:

- the element of a scalar attribute may be missing, except for `uuid`,
  `created`, `modified` and `default`;
- other registered keys with the wrong type or shape, and unregistered keys
  without a namespace, give a warning;
- padding that is not zero is an error, though readers need not check it.
