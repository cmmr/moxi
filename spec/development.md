# Developing readers and writers of moxi files

Version 0.3 (draft). This document is for those who write their own program, in any
language, that reads or writes moxi files. It has two parts:

- **The constraints** (sections D1 to D15): every rule that a valid file obeys. Sections
  D2 to D14 have the numbers of the sections of [file-format.md](file-format.md) that
  describe the same objects, so that [F8.1](file-format.md#f81-axis-record) says what
  the bytes of an AXIS record are, and D8.1 what is required of them.
- **The behaviour of programs** (sections D16 to D20): what a writer must do and may
  choose, what a reader must refuse and must accept, and what holds for later versions.

Beside those two documents, an implementation needs two lists of registered names, with
the type of each: the keys in [U2](standard-usage.md#u2-attributes) (section D13.1) and
the columns of the history in [U3.6](standard-usage.md#u36-columns-of-the-history)
(section D14). The rest of
[standard-usage.md](standard-usage.md) recommends names, attributes and ways to arrange
a study, and no reader refuses a file over it. An **axis** is a named, ordered list of
identifiers; [F1](file-format.md#f1-overview) has the definition, and the notation
`axis.field` or `matrix.axis.field` for a field. The reasons for the rules are in
[docs/design.md](../docs/design.md).

The key words MUST, MUST NOT, SHOULD, SHOULD NOT and MAY are used as in RFC 2119. A
plain statement about the content of a file, here or in file-format.md, such as "the
table is sorted", has the force of MUST.

There are two implementations in this repository: a library in C ([c/](../c)), on which
the R package ([r/](../r)), the Python package ([python/](../python)) and the
command-line program `moxi` are built, and a reference checker in pure Python
([tools/pyref/](../tools/pyref)). The files in [testdata](../testdata) test any other
(section D20).

# The constraints

## D1. Valid, invalid and unsupported

A file is **valid** when every MUST about its content in this document holds. It is
**invalid** when it breaks one. It is **unsupported** when it may be correct but needs a
newer reader. A reader MUST report the two differently, and MUST NOT guess at what it
does not know.

A file is unsupported when it has any of these:

- a version that the reader does not know (section D19);
- a code in `type`, `logical`, `elem_type`, `codec`, `filter` or `owner_type` that
  file-format.md does not define;
- a set bit in any `flags` field, those of the table entries included, that
  file-format.md does not define, except in the `flags` of an axis or a matrix, where it
  makes the file invalid (sections D8.1 and D10.1);
- a table that the reader does not know and that has the critical bit set.

The whole file is unsupported, also when only one object has the unknown code or bit.
Code 0 is never valid for `type` or `elem_type`, and a known code in a place where it is
not allowed, such as an `elem_type` of string, makes a file invalid. When a file is both
invalid and unsupported, a reader reports whichever it finds first.

## D2. Numbers, text and bitmaps

- Entries of an axis, and the rows, columns and tree nodes that stand for them, are
  numbered by `u32` values. That limits the length of an axis (section D8.1). Sizes in
  bytes, offsets into the file, the lengths of arrays, and the offsets of string arrays,
  list arrays and sparse rows are `u64`, so neither a file nor a matrix has a size limit
  of its own.
- The number of a record is less than the count of the table it refers to. It is `NONE`
  only where file-format.md says so.
- Bytes and fields marked *reserved* MUST be written as zero and MUST be ignored by
  readers. A reserved byte that is not zero does not make a file invalid.
- Text MUST be valid UTF-8 and MUST NOT contain the byte `0x00`. Names, keys,
  identifiers and enum levels are compared byte for byte.
- Names are unique among objects of one kind only: an axis and a matrix may have the
  same name.
- Unused bits in the last byte of a bitmap MUST be zero.
- An implementation on a big-endian host converts numbers on reading and on writing; a
  file does not depend on the byte order of the host that wrote it.

## D3. Header

The magic bytes are those of [F3](file-format.md#f3-header). A reader MUST check them,
and the version (section D1).

## D4. Trailer

- The trailer starts at the first multiple of 8 at or after the end of the directory, so
  the length of a file is a multiple of 8. Padding bytes are zero everywhere in a file;
  readers need not check them.
- A reader MUST check the end magic and MUST check `file_size` against the actual
  length. A mismatch means the file is truncated or has trailing data.

### D4.1 The file hash

- A writer computes the hash as the last step of writing a file. A caller cannot choose
  it.
- A reader that verifies a file recomputes the hash and MUST treat a mismatch as an
  invalid file. The check covers every byte, so it also detects damage that the block
  checksums cannot see, such as a changed header or padding byte. A reader MAY open and
  use a file without verifying it, and then reports the hash as stored.
- Two verified files with the same hash are the same bytes. A program that re-encodes a
  file, for example with other compression, produces a file with another hash.
- The hash is not an attribute. A writer MUST NOT write a file attribute with the key
  `sha256`; a reader that meets one treats it as a key of the user's own (section D13).

## D5. Blocks

### D5.1 Block descriptor

- `offset` MUST be a multiple of 8. Gaps are filled with zero bytes and MUST be shorter
  than 8 bytes: between the header and the first block, between blocks, and between the
  last block and the directory.
- Blocks MUST NOT overlap each other, the header, the directory or the trailer.
- A block with `decoded_size` 0 has `stored_size` 0, codec 0, filter 0, `item_size` 1
  and `crc32` 0. Its `offset` is still a multiple of 8 that lies from the end of the
  header to the start of the directory. It occupies no bytes, so it overlaps nothing,
  wherever it points.
- `crc32` is that of the stored bytes.
- When `filter` is 0, `item_size` MUST be 1. Otherwise it is 1, 2, 4 or 8, and
  `decoded_size` MUST be a multiple of it. It need not match the type of the array that
  uses the block.

### D5.2 Codecs and filters

With codec 0, `stored_size` equals `decoded_size`. For a zstd frame:

- It MUST be an ordinary frame, not a skippable one, and the only one in the block.
- The frame MUST NOT use a dictionary: its Dictionary_ID is absent or zero.
- Its Window_Size, as RFC 8878 section 3.1.1.1.2 defines it, MUST NOT exceed `2^27`
  bytes. For a single-segment frame that is the content size.
- The decoded length MUST equal `decoded_size`, and so MUST the content size when the
  frame records one.
- It needs no content checksum, since the `crc32` of the block covers the frame; a
  reader accepts one.

## D6. Directory

The directory is the last block in the file: no other lies after it.

### D6.1 Directory header

- Entries are sorted by `id`, and each `id` appears once.
- Each table starts at a multiple of 8 and lies wholly inside the directory. Tables do
  not overlap each other or the entries.
- The record size of NAMES is always 1. Every other record size is a multiple of 8.
  `record_size` is checked even when `count` is 0.
- No table other than NAMES holds more than `2^32 - 2` records, and NAMES holds less
  than `2^32` bytes.
- A reader steps through a table by `record_size`, not by the size it knows. If
  `record_size` is larger than expected, the extra bytes at the end of each record are
  ignored. If it is smaller, the file is invalid.
- A reader that meets an unknown `id` skips the table when the critical bit is clear.
  When it is set, the file is unsupported (section D1).

### D6.2 Tables

All eleven tables of [F6.2](file-format.md#f62-tables) MUST be present, and all have the
critical bit set.

### D6.3 Names

NAMES has exactly as many zero bytes as the tables with names have records together, and
ends with one. It is empty when there are no such records.

## D7. Arrays

### D7.1 ARRAY record

- `data_block` is never `NONE`, even when the block is empty.
- Flag bit 0 is set for an enum only, and `logical_param` is zero but for a ref.
- **Everything is used once.** No two references in the ARRAY table name the same block,
  and no two references in the file name the same array. There is one exception:
  `row_map` and `col_map` of a symmetric matrix are the same array (section D10.1). Data
  that two objects have in common, such as the levels of two enums, is stored twice.
  Blocks and arrays that nothing refers to are allowed, though a writer does not make
  them (section D16.2).

### D7.2 Physical types

- The decoded size of each block is the one that the table in
  [F7.2](file-format.md#f72-physical-types) gives for the type and `length`. Where the
  table has a dash, the reference MUST be `NONE`, and where it does not, it MUST NOT be.
  The one exception is an enum, whose `child_array` has its levels (section D7.4).
- **string.** `offsets[0]` MUST be 0, offsets MUST NOT decrease, and the last offset
  MUST equal the decoded size of `extra_block`. Each element MUST be text in the sense
  of section D2 on its own: valid UTF-8 with no zero byte.
- **list.** `offsets[0]` MUST be 0, offsets MUST NOT decrease, and the last offset MUST
  equal the child's `length`. The child MUST NOT be a list.

### D7.3 Missing values

- `null_count` MUST equal the number of clear bits in the validity bitmap. When
  `validity_block` is `NONE`, `null_count` MUST be 0.
- Under a missing element the data MUST be zero: every byte of a number is zero, a bool
  bit is clear, a string or list is empty.
- The values of a sparse matrix never have a bitmap (section D10.2).

### D7.4 Logical types

- A logical type goes with the physical types that
  [F7.4](file-format.md#f74-logical-types) lists for it.
- **enum.** The levels MUST have no missing elements and no repeated values. Every
  present code MUST be less than the number of levels. Levels that no element uses are
  allowed and are kept.
- **ref.** Every present value MUST be less than the `length` of the axis that
  `logical_param` names.
- Only the values of fields and attributes, the children of lists, and `reason_array`
  may have a logical type other than none. Every array that another section describes by
  its physical type alone (identifiers, enum levels, maps, chunk arrays, the arrays of a
  tree) has logical type none.

## D8. Axes

### D8.1 AXIS record

- `length` is at most 4,294,967,294 (`2^32 - 2`), so every entry has a number that fits
  in a `u32` and differs from `NONE`. The limit is that of the `u32` entry numbers in
  refs (section D7.4), sparse indices, row maps and trees, and not of this field, which
  is a `u64` for the record's alignment and so that a later version of the format can
  lift the limit without another record. A file with a greater `length` is invalid.
- AXIS record 0 is the sample axis. Every file has it, and its feature flag MUST be
  clear.
- Bits 1 to 7 of `flags` MUST be zero. A file in which one is set is invalid.
- Axis names MUST be non-empty and unique within the file.
- `ids_array` is a string array of `length` elements with logical type none. It MUST
  have no missing elements, no empty strings and no repeated values.
- A file MAY have any number of axes besides the sample axis, with the feature flag or
  without it, and an axis need not index a matrix.

## D9. Fields

### D9.1 FIELD record

`array` is the number of an array, and so is `reason_array` unless it is `NONE`.

### D9.2 Owner codes

- A field has an owner code that the table in [F9.2](file-format.md#f92-owner-codes)
  marks with "yes" for fields, and an attribute one that it marks for attributes.
- `owner` is the number of a record of that kind: of an axis, or of the matrix for codes
  6 and 7. For the file and the history it is 0.

### D9.3 Fields as tables

- The FIELD table is sorted by `owner_type`, then `owner`. Records with the same owner
  are therefore adjacent.
- Field names MUST be non-empty and unique within one owner. Any characters are allowed.
- The array's `length` MUST equal the owner's length: the axis `length` for code 1, the
  matrix `n_rows` for code 6, the matrix `n_cols` for code 7. All fields of the history
  table MUST have the same length.

### D9.4 Reasons for missing values

`reason_array` is an enum array of the same length as the field. Where the field's value
is missing, the reason MAY be present. Where the field's value is present, the reason
MUST be missing.

## D10. Matrices

### D10.1 MATRIX record

- Matrix names MUST be non-empty and unique within the file.
- `elem_type` is a code from 1 to 11: bool or a number.
- `row_map`, when present, is a uint32 array of `n_rows` elements with no missing and no
  repeated values. When it is `NONE`, `n_rows` MUST equal the axis `length`. `col_map`
  works the same way for columns. Each map value MUST be less than the axis `length`;
  the values may be in any order.
- The chunks of the matrices follow each other in the CHUNK table in the order of the
  matrices, with nothing between them: `first_chunk` equals the sum of `n_chunks` over
  all earlier matrices, also for a matrix that has no chunks. The CHUNK table has no
  other records: its count equals the sum of `n_chunks` over all matrices.
- `n_stored` is the number of entries that the chunks store.
- The implicit-missing flag MUST be clear when the sparse flag is clear, since a dense
  matrix stores every cell.
- Bits 3 to 7 of `flags` MUST be zero. A file in which one is set is invalid.
- The symmetric flag requires `row_axis` = `col_axis`, `row_map` = `col_map` (the same
  ARRAY number, or both `NONE`) and `n_rows` = `n_cols`.

### D10.2 Layouts

- The `validity_block` of every `values_array` of a sparse matrix MUST be `NONE`.
- A cell that has the implicit value is never stored, so the same cells with the same
  implicit value always make the same entries. A stored zero is therefore not invalid:
  with implicit zero, it is a missing cell ([F10.2](file-format.md#f102-layouts)).
- In a sparse and symmetric matrix, a stored entry MUST have a column number that is at
  most its row number.

### D10.3 Chunks

- The first chunk has `row_start` 0. Each later chunk starts where the one before it
  ended. Together the chunks cover rows 0 to `n_rows - 1` exactly once. `row_count` MUST
  be at least 1. A matrix with no rows has no chunks.
- `values_array` has physical type `elem_type` and logical type none. Only that of a
  dense matrix can have a validity bitmap (section D10.2).
- A chunk has the arrays, with the lengths, that the table in
  [F10.3](file-format.md#f103-chunks) gives for the layout. Only when `elem_type` is
  bool MAY the `values_array` of a sparse chunk be `NONE`.

For a sparse chunk:

- `offsets_array` is a uint64 array with no missing elements. `offsets[0]` is 0, offsets
  do not decrease, and the last offset equals the number of stored entries in the chunk.
- `indices_array` is a uint32 array with no missing elements. Within one row the column
  numbers MUST strictly increase, and each MUST be less than `n_cols`.

## D11. Trees

### D11.1 TREE record

`axis` is the number of an axis. Tree names MUST be non-empty and unique within one
axis.

### D11.2 Nodes

With `n` and `m` as in [F11.2](file-format.md#f112-nodes):

- `n_nodes` MUST be at least `n` and at most `2^32 - 2`.
- `parent_array` is a uint32 array of `n_nodes` elements with no missing elements.
- A parent MUST be an internal node with a larger number than its child:
  `n <= parent[i]`, `i < parent[i]` and `parent[i] < n_nodes`. Every child therefore
  comes before its parent.
- When `m` > 0, the last node is the root. It is the only internal node with no parent.
- Every internal node MUST have at least one child. Nodes with one child and nodes with
  more than two are allowed.

### D11.3 Node data

- `length_array`, when present, is a float64 array of `n_nodes` elements. An element MAY
  be missing. For a node with no parent it is the root edge when the node is the root,
  and MUST be zero or missing otherwise.
- `label_array`, when present, is a string array of `m` elements, and `support_array` a
  float64 array of `m` elements. An element of either MAY be missing.

### D11.4 Support values

Software that moves the root of a tree MUST move each support value with its branch. The
root has no branch above it, so a writer SHOULD leave its support missing.

## D12. Hierarchies

- `axis` is the number of an axis. Hierarchy names MUST be non-empty and unique within
  one axis.
- `n_levels` MUST be at least 1. The levels of the hierarchies follow each other in the
  LEVEL table in the order of the hierarchies: `first_level` equals the sum of
  `n_levels` over all earlier hierarchies. The LEVEL table has no other records: its
  count equals the sum of `n_levels` over all hierarchies.
- Each `field` MUST be owned by the hierarchy's axis (owner code 1) and MUST be a string
  array or an enum array. A field MAY appear in more than one hierarchy but only once in
  each.
- `confidence_field`, when present, is a numeric field on the same axis. Numeric means a
  physical type from int8 to float64 with logical type none.
- An entry that is not assigned at a level has a missing value there. A present value
  MUST NOT be an empty string.
- An entry MAY have a value below a level at which it has none. Published taxonomies
  hold features with a genus but no family.
- The same value MAY appear under different parents.

## D13. Attributes

- `owner_type` and `owner` follow section D9.2, and `array` is the number of an array.
  With the scalar flag set, the array MUST have `length` 1.
- A key is text that is not empty and has no control characters: none of U+0000 to
  U+001F, and not U+007F. Nothing else is required of it, neither a pattern nor lower
  case. Keys are compared byte for byte, so `Title` is not `title`.
- Keys MUST be unique within one owner.
- The ATTR table is sorted by `owner_type`, then `owner`, then `key`. Keys are compared
  byte by byte as unsigned values, and a key comes before a longer key that starts with
  it.

### D13.1 Registered keys

The format **registers** some keys, each for the kinds of owner it applies to: the file,
an axis, a field, a matrix, a tree or a hierarchy. The tables of
[U2](standard-usage.md#u2-attributes) list them all, with their meanings and types.
Section D15 has further rules for some of them.

**A registered key MUST have its registered type on every owner of its kind.** A file in
which it has another type is invalid. The words of the tables mean:

| Type in the tables | Scalar flag | The array of the value |
|---|---|---|
| string | set | physical type string, logical type none |
| string, sequence | clear | the same, of any length, also 0 |
| number | set | physical type from int8 to float64, logical type none |
| datetime | set | logical type datetime |
| date or datetime | set | logical type date or datetime |

- **One value or a sequence** is part of the type. A sequence of one string is not a
  string, and a string is not a sequence.
- **A missing value has a type, too**, and it MUST be the registered one. A scalar key
  with a missing value means the same as no key, with two exceptions. `file_written`,
  `file_writer` and `default` MUST NOT be missing (sections D15.1 and D15.2). And a
  structural key of an axis with a missing value says that the axis has no such key,
  whatever that of the file is (section D15.3). Elements of a sequence MAY be missing.
- **The kind of owner counts.** The keys of a field hold for the fields of an axis, of
  one side of a matrix and of the history alike. On an owner of a kind for which it is
  not registered, a key is the user's own: `title` of a matrix can be a number.
- **Only the type is enforced.** Where the tables list values, such as those of
  `value_type`, any other string is valid.
- **The registry belongs to a version of the format.** The keys and types that hold for
  a file are those of the version that it declares (section D19).

Any other key is the user's own, with a value of any type. That includes a key that
differs from a registered one only by case. A writer MAY write such a key. A reader MUST
accept it and SHOULD pass it on to its caller.

## D14. History

The fields of the history have owner code 8. They follow section D9.

The format registers the names of some columns, as it registers the keys of attributes.
The table of [U3.6](standard-usage.md#u36-columns-of-the-history) lists them, with their
meanings and types. **A column of the history with a registered name MUST have its
registered type.** A file in which it has another type is invalid. The words of the table
mean:

| Type in the table | The array of the column |
|---|---|
| string | physical type string, logical type none |
| list of strings | physical type list; its child has physical type string, logical type none |
| number | physical type from int8 to float64, logical type none |
| datetime | logical type datetime |

- All of these columns are optional, and an element of any of them MAY be missing. A
  missing list says that nothing is known, and an empty one that there is nothing to list.
- Only the type is enforced, and not what the text says.
- Any other column is the user's own, with values of any type. That includes one whose
  name differs from a registered one only by case.
- The names belong to a version of the format, as the registered keys do (section D13.1).

## D15. Attributes with further rules

Every registered key is optional in a file, except `file_written` and `file_writer`. All
have their registered types (section D13.1). The attributes of this section have rules
beyond that, and a file that breaks one is invalid.

### D15.1 `file_written` and `file_writer`

Every file has the file attributes `file_written` and `file_writer`. A file without
either is invalid. Together with the hash in the trailer (section D4.1) they say what a
file is, when it was written and by what.

- `file_written` is a datetime. It says when the file was written. Files are
  never edited in place, so it is also when the file was last modified: every change
  makes a new file with a new hash and a new `file_written`.
- `file_writer` is a string that names the program that wrote the file, with its
  version, for example `mieco 1.2.0 (moxi-c 0.7.0)`. It MUST NOT be empty.
- Neither may be missing.

### D15.2 `default`

The file attribute `default` names the matrix to use when none is named (section D17.4).
It MUST be the name of a matrix in the file, and MUST NOT be missing.

### D15.3 The structural keys

Three attributes say which field of a table plays a part that programs need to find:
whom a row belongs to, when, and in which batch it was processed. Each is a string, the
**name of a field**. The format names no such fields itself: a key says
which field plays the part, whatever it is called.

| Key | Names the field that holds | That field MUST be |
|---|---|---|
| `subject_key` | the individual or site that a row belongs to | an enum, a string, or a ref (section D7.4) to an axis |
| `time_key` | when: of a sample, its collection | a date, a datetime, an integer, a float or an enum |
| `batch_key` | which processing batch: the sequencing run, the extraction plate | an enum, a string, or a ref to an axis |

- A key is an attribute of the file or of an axis. For an axis, the key is **the axis's
  own when it has one; otherwise the file's, when the axis has a field of that name;
  otherwise the axis has none.** When a file says `time_key = "date"`, that is
  `sample.date` for the axis `sample` and `medication.date` for the axis `medication`.
- An axis can say that it has no such key: its own attribute then has a **missing
  value**, and the file's key does not apply to it, also when the axis has a field of
  that name. On the file, a missing value is the same as no key.
- A key on an axis MUST name a field of that axis. A key on the file MUST name a field
  of at least one axis. Every field that a key names for an axis MUST have the type that
  the table gives. A file that breaks one of these rules is invalid.
- The subjects and the batches MAY be on any axis. In a file with several axes of
  subjects, such as people and sites, the axis that the `subject_key` field of a table
  points into says which one the table means.

No offset, length or record number depends on these rules: a reader MAY check them only
when it validates a file or when a key is asked for.

### D15.4 `run_date`

`run_date` says when the instrument run that produced the data of a matrix took place
([U4.4](standard-usage.md#u44-when-the-data-were-produced)). It is an attribute of the
matrix, or a field of its rows or columns, such as `counts.sample.run_date`. The field
MUST be a date or a datetime. A matrix MUST NOT have both the field and an attribute
with the key `run_date`, also when the value of the attribute is missing.

### D15.5 `identifier`

The file attribute `identifier` is any identifier that the user gives the dataset
([U4.5](standard-usage.md#u45-where-a-dataset-comes-from)), as a string. The format puts
no rule on its content, except that it MUST NOT be empty.

# The behaviour of programs

## D16. Writing a file

A program that writes files obeys the constraints above. This section adds what cannot
be seen in a file, and what a writer chooses. It binds writers. A reader MUST NOT reject
a file because it does not follow it.

### D16.1 The order of a file

A file can be written from its beginning to its end: header, blocks, directory, trailer.
The directory comes last because it says where the blocks went.

- Blocks are written in the order of the BLOCK table, each at the first multiple of 8 at
  or after the end of the block before it. The first block starts at offset 16, and the
  directory follows the last block by the same rule.
- The tables of the directory are stored in the order of their entries, the first
  directly after the entries and each at the first multiple of 8 at or after the end of
  the one before, with zero padding.

### D16.2 The same input gives the same file

One implementation MUST produce the same decoded content for the same input and the same
settings: the same tables, records and array contents, in the same order. The input
includes `file_written`; a caller that wants repeatable output supplies it (section
D16.6). Built from the same zstd version, the implementation MUST also produce the same
bytes, and therefore the same hash. Another version of zstd may compress the same data
at the same level to other bytes: 1.4.0, 1.5.4 and 1.6.0 do. The files then hold the
same content and have different hashes. Only a file written without compression has the
same bytes whatever the version of zstd. To that end:

- Apart from a generated `file_written`, nothing that varies between runs is written
  unless the caller supplies it: no other timestamps, no random values, no host or user
  names.
- A writer does not write arrays or blocks that nothing refers to.

Two different implementations need not produce the same file for the same data. The
numbering of ARRAY and BLOCK records is the writer's choice, and so are the choices this
document leaves open, such as the layout and the implicit value of a matrix, its
chunking, and the codec and filter of each block.

### D16.3 Integers and floating point

Whether a number is an integer or a floating-point number is its **kind**. The kind
belongs to the data, and a file keeps it. How many bytes a number takes is a matter of
storage. These rules hold for all numbers: matrix values, fields and attributes. Values
of type bool are neither, and stay bool.

- A writer MUST store integers as an integer type and floating-point numbers as a
  floating-point type, as its caller has them. It MUST NOT look at the values to decide:
  a column of floating-point numbers that are all whole stays floating point.
- A writer SHOULD store integers in the narrowest type that holds every present value,
  and in an unsigned type when none is negative.
- A writer stores float32 data as float32 and all other floating-point data as float64.
  It MUST NOT store float64 data as float32 unless its caller asks for that.
- A program that reads numbers from text has no kind to go by. It takes the kind from
  the way the numbers are written or from its user, and documents how.

Missing values:

- Writers that convert from a system with a missing-value NaN (R's `NA_real_`) MUST
  store such an element as a missing one.
- A writer SHOULD leave `validity_block` as `NONE` when nothing is missing.

### D16.4 The layout of a matrix

A writer that knows a matrix is symmetric SHOULD set the symmetric flag.

A writer SHOULD store a matrix in the way that has the smallest of these sizes, and
prefer the earlier one when two are equal:

| Stored as | Size |
|---|---|
| dense | `n_cells * elem_size` |
| sparse, implicit zero | `n_not_zero * (elem_size + 4) + 8 * (n_rows + 1)` |
| sparse, implicit missing | `n_present * (elem_size + 4) + 8 * (n_rows + 1)` |

Here `n_cells` is the number of cells, `n_not_zero` that of the cells that are missing
or not zero, and `n_present` that of the cells that are not missing, in each case only
those of the lower triangle with the symmetric flag. `elem_size` is the width of
`elem_type` in bytes (1 for bool). Implicit missing is thus for a matrix most of whose
cells are unknown, such as the intensities of a mass-spectrometry experiment or the
results of only some pairwise tests. The rule is deliberately rough; it does not count
bitmaps.

With implicit zero, a zero that is stored by mistake is a missing cell, and no reader
can tell. A writer MUST therefore leave out the zeros of what it is handed, also those
that a sparse matrix in memory lists as entries, as those of SciPy and of R's Matrix
package often do.

A dense matrix of samples by features, stored row-major, has the same memory layout as a
column-major matrix of features by samples, which is how R and Fortran hold it.

### D16.5 Chunks, codecs and filters

- A writer SHOULD close a chunk before the row that would take it past 4,194,304
  (`2^22`) stored entries, and MUST put at least one row in each chunk.
- The codec, the compression level and the filter are the writer's choice for each
  block. `item_size` SHOULD be the element width, which is 8 for string and list
  offsets.
- A zstd frame SHOULD record its content size.

### D16.6 Attributes and the history

- A writer uses the values of `file_written` and `file_writer` that its caller supplies.
  When the caller supplies no `file_written`, the writer MUST use the current time. When
  the caller supplies no `file_writer`, the writer MUST use its own name and version.
- A writer MUST refuse a value of another type for a registered key (section D13.1) or a
  registered column of the history (section D14), or convert it to that type. It does not
  drop the value without a word.
- Each entry of `derived_from`, and of the lists in the column `inputs` of the history, is
  a hash in text form ([F4.1](file-format.md#f41-the-file-hash)), and none is missing. A
  reader does not reject a file over a malformed entry.
- `identifier` and `file_author` are never generated: a writer records them only when
  its caller supplies them.
- A program that only re-encodes a file, leaving its logical content as it was, MAY keep
  `file_written` and `file_writer` as they were, and MAY list the original in
  `derived_from`.

### D16.7 Replacing a file

A file is written once and never edited in place. To change or add something is to read,
change, and write a new file.

- A writer SHOULD write the new file under a temporary name in the same folder and give
  it its own name only when it is complete. Whoever opens the file then finds the older
  one or the new one, and nothing in between, and a writer that fails leaves the older
  one as it was.
- There SHOULD be one writer of a file at a time. Of two programs that read a file,
  change something and write it, the second undoes what the first did, unless each takes
  a lock before it reads. The C library, and all that is built on it, holds a lock on
  the file `NAME.lock` beside the file `NAME` while it writes. The format does not ask
  for one.

## D17. Reading a file

### D17.1 Opening

A reader reads the header, the trailer and the directory, and then knows where
everything is. It need not decode an array before its values are asked for: the rules
that need the content of arrays (identifiers that repeat, codes out of range, the shape
of a tree) can wait until the array is read or the file is validated. Section D18 says
what cannot wait.

A reader reports `file_written` and never the time stamps of the file system, which
change whenever a file is copied.

### D17.2 Decoding limits

A few bytes can decode to many: zstd turns 4 bytes into 128 KiB. A reader therefore
works with two limits, which its caller can set:

- on the `decoded_size` of one block, the directory included. A reader MUST take the
  size from the descriptor and MUST refuse to decode a block that exceeds the limit;
- on the sum of `decoded_size` over the directory and all blocks of the BLOCK table. A
  reader MUST refuse a file that exceeds it, before it decodes any array.

No block is used twice (section D7.1), so the second limit bounds the work and the
memory that reading everything in a file takes. A reader MUST treat decoder output of
any other length than `decoded_size` as an error.

A file that exceeds a limit is not invalid, and a reader reports the two differently.
The limits are the choice of the reader. The reference library allows 1 GiB for a block
and, for the sum, the larger of the limit for a block and 1024 times the length of the
file.

### D17.3 What a reader accepts

A reader MUST accept every valid file of a version that it knows, whatever its writer
chose:

- both layouts of a matrix, with and without the symmetric flag, and both implicit
  values;
- any chunking;
- both codecs and all filters, for any block;
- any order of the tables in the directory, records that are longer than it knows, and
  tables that it does not know and that are not critical (section D6.1);
- blocks and arrays that nothing refers to;
- reserved bytes that are not zero (section D2);
- keys and columns of the history that it does not know, of any type (sections D13.1 and
  D14);
- a file that follows no SHOULD, and nothing of standard-usage.md but the types of
  registered keys and columns.

### D17.4 What a file leaves implicit

- **A map that is `NONE`** stands for all entries of the axis in order.
- **The missing cells of a sparse matrix.** Values read as zero, and validity says which
  cells are unknown. The value of a missing cell is zero, as the data under every
  missing element is (section D7.3), whether the cell is stored or not. A reader that
  gives the validity of the cells of a sparse matrix MUST make it by the table in
  [F10.2](file-format.md#f102-layouts). One that gives the entries of the file MUST let
  its caller know of the missing cells, by such a validity or by giving the implicit
  value and this rule. A program to which an unknown cell is something else than a zero
  has to ask for it.
- **The upper triangle of a symmetric matrix** mirrors the lower one
  ([F10.2](file-format.md#f102-layouts)).
- **A `values_array` that is `NONE`** in a sparse bool matrix stands for entries that
  are all true.
- **The structural keys of an axis** can be those of the file (section D15.3).
- **The default matrix.** Some requests need one matrix and do not say which, for
  example "the counts of this file". A reader answers them as follows.

  1. When the file has the attribute `default`, the reader uses the matrix it names.
  2. Otherwise, when the file has exactly one matrix, the reader uses that one.
  3. Otherwise the request is an error, and the caller must name a matrix.

### D17.5 Numbers in the host language

A reader maps types by kind (section D16.3), not by width. Any integer type becomes the
usual integer type of the host language when all values fit in it, and otherwise a wider
or exact one; when the host has none, the reader says that it rounds. Any floating-point
type becomes float64, or float32 where the host has it and the caller asks for it.

### D17.6 Rows and columns

A reader finds the chunks that hold a range of rows from the CHUNK table and decodes no
others. There is no such way to a range of columns: matrices are stored by row only, and
reading one column, for example the counts of one feature in all samples, decodes the
whole matrix. BIOM 2.x files hold a second copy of the table, by column, for that
purpose. moxi does not, because it would double the size of most files; a program that
works by column reads the matrix once and transposes it.

### D17.7 Many readers at once

A file does not change once it has its name, so any number of programs and threads can
read it at the same time, without a lock. A reader that keeps the file open keeps the
file that it opened, also when a writer puts a new one in its place (section D16.7); one
that opens the file by its name for each access can meet a new one, which has another
hash.

## D18. Files that cannot be trusted

A reader that is handed an untrusted file MUST at least check, before using any value as
an offset, length or record number, that:

0. every sum and product of sizes is computed without overflow;
1. both magic values, the version and `file_size` are as expected, and the directory's
   own descriptor lies inside the file;
2. every block lies inside the file, between the header and the trailer;
3. every table lies inside the decoded directory, and `record_size` is at least the size
   that file-format.md gives;
4. NAMES has one name for every record that needs one, and the lengths of axes and trees
   are within their limits;
5. every record number is `NONE` where allowed or less than the count of the table it
   refers to (`first_chunk` of a matrix without chunks, and `owner` of the file and the
   history table, refer to nothing);
6. every block's `decoded_size` matches what its array's type and `length` require;
7. every offset in a string, list or sparse chunk is in range and does not decrease;
8. every enum code, ref value, map value, column number and parent pointer is in range;
9. the CRC-32 of every block it decodes matches, and the decoded sizes are within the
   caller's limits;
10. no block and no array is used twice, the child of a list is not a list, and
    `null_count` agrees with the validity bitmap;
11. the implicit-missing flag is set only together with the sparse flag, and no
    `values_array` of a sparse matrix has a validity bitmap (section D10.2).

## D19. Versions and compatibility

Major version 0 is experimental: any 0.x version may break any other, so a reader knows
only the 0.x versions it was written for. From version 1.0 on, a reader that knows a
major version knows all its minor versions.

New codes, new flags and new critical tables need a new major version, since a reader
refuses those that it does not know (section D1). So does another type for a registered
key or column, which would make files invalid that were valid. A minor version MAY add only what a
reader of an earlier one can ignore without misreading the rest:

- tables without the critical bit, which a reader skips (section D6.1);
- fields at the end of a record, which a reader steps over (section D6.1), and uses for
  reserved bytes, which it ignores (section D2);
- registered keys (section D13.1) and registered columns of the history (section D14),
  which a reader of an earlier version takes for the user's own.

A key without a namespace, or a column of the history, is registered only together with a
new version number, also while the major version is 0, and a reader applies the registry
of the version that the file declares. So a name that is the user's own in a file of this
version stays so, whatever later versions register. This holds from the release of a
version on: version 0.3 is a draft, and its registry can still grow. Preferred names and
recommended values bind nobody, and are added without a new version number.

## D20. Test files

The folder [testdata](../testdata) of the repository of this document holds small files
for testing a reader.

- `testdata/valid/` holds valid files, which together use every table, type, layout,
  codec, filter and flag, and the edge cases of these documents. Beside each, a `.json`
  file of the same name gives its content. The layout of that text is described in
  [tools/pyref/README.md](../tools/pyref/README.md).
- `testdata/invalid/` holds files that each break one rule, or need a newer reader in
  one way, and are otherwise in order: their checksums and their hash are correct unless
  those are what is wrong.
- `testdata/manifest.tsv` lists all of them. For each file it gives what a reader must
  report (`valid`, `invalid` or `unsupported`), the section that has the rule or
  describes the construct, and what the file shows. The letter of a section says in
  which document it is: F is file-format.md, D this one and U standard-usage.md.

`tools/pyref/make_corpus.py` writes the files. They are the same on every machine.
