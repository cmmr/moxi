# The moxi file format

Version 0.3 (draft). Files written to a 0.x version are experimental and carry
no compatibility promise. The reasons for the rules are in
[docs/design.md](../docs/design.md).

The key words MUST, MUST NOT, SHOULD, SHOULD NOT and MAY are used as in
RFC 2119.

## 1. Overview

A moxi file stores one multi-omics dataset:

- **axes**: ordered lists of identifiers. One axis holds the samples. Others
  hold features (ASVs, genes, proteins, metabolites), the subjects that samples
  are taken from, or anything else that has entries (ordination components,
  ontology terms, medications);
- **matrices**: numeric tables over two axes;
- **fields**: metadata columns attached to an axis, to one side of a matrix,
  or to the history table;
- **trees** and **hierarchies** over an axis;
- **attributes**: key-value metadata on the file and on any object in it.

The file has three layers.

1. **Blocks** are byte ranges, optionally filtered and compressed.
2. **Arrays** are typed one-dimensional sequences built from one to three
   blocks. All bulk data is held in arrays.
3. **Objects** (axes, fields, matrices, and so on) are fixed-size records that
   refer to arrays by number.

All records live in one **directory** at the end of the file. A reader reads
the 16-byte header, the 80-byte trailer and the directory, and then knows
where everything is.

```
+--------+---------+---------+-----+-----------+---------+
| header | block 0 | block 1 | ... | directory | trailer |
+--------+---------+---------+-----+-----------+---------+
  16 B                                            80 B
```

## 2. Conventions

- All multi-byte integers and floats are little-endian. Floats are IEEE 754.
  An implementation on a big-endian host converts them on reading and on
  writing; a file does not depend on the byte order of the host that wrote it.
- `u8`, `u16`, `u32`, `u64` are unsigned integers of that many bits.
- File offsets are absolute, counted in bytes from the start of the file.
- Counting starts at zero everywhere: rows, columns, array elements, table
  records, axis entries.
- `NONE` is the `u32` value `0xFFFFFFFF`. It means "none" wherever a record or
  an array refers to a record or to a node of a tree by number.
- Entries of an axis, and the rows, columns and tree nodes that stand for
  them, are numbered by `u32` values. That limits the length of an axis
  (section 8.1). Sizes in bytes, offsets into the file, the lengths of arrays,
  and the offsets of string arrays, list arrays and sparse rows are `u64`, so
  neither a file nor a matrix has a size limit of its own.
- Bytes and fields marked *reserved* MUST be written as zero and MUST be
  ignored by readers. A reserved byte that is not zero does not make a file
  invalid.
- A plain statement about the content of a file, such as "the table is
  sorted", has the force of MUST.
- Text is UTF-8. It MUST be valid UTF-8, MUST NOT contain the byte `0x00`, and
  SHOULD be in Unicode Normalization Form C. Text is not null-terminated,
  except in the NAMES table (section 6.3). Names, keys, identifiers and enum
  levels are compared byte for byte. Names are unique among objects of one kind
  only: an axis and a matrix may have the same name.
- A **bitmap** of `n` bits occupies `ceil(n / 8)` bytes. Bit `i` is bit
  `i mod 8` of byte `i / 8`, counting the least significant bit as bit 0.
  Unused bits in the last byte MUST be zero.

## 3. Header

The file starts with 16 bytes.

| Offset | Size | Field | Value |
|---|---|---|---|
| 0 | 9 | magic | `89 4D 4F 58 49 0D 0A 1A 0A` |
| 9 | 1 | major | format major version, `u8` |
| 10 | 1 | minor | format minor version, `u8` |
| 11 | 5 | reserved | zero |

The magic bytes are `\x89MOXI\r\n\x1a\n`. As in PNG, the high bit, the CR-LF
pair and the lone LF expose a transfer that stripped a bit or rewrote line
endings.

## 4. Trailer

The file ends with 80 bytes.

| Offset | Size | Field | Value |
|---|---|---|---|
| 0 | 32 | directory | block descriptor (section 5.1) of the directory |
| 32 | 8 | file_size | total length of the file in bytes, `u64` |
| 40 | 8 | end magic | `89 4D 4F 58 49 45 4E 44` (`\x89MOXIEND`) |
| 48 | 32 | sha256 | SHA-256 digest of all bytes before this field (section 4.1) |

The trailer starts at the first multiple of 8 at or after the end of the
directory, so the length of a file is a multiple of 8. Padding bytes are
zero everywhere in a file; readers need not check them.

A reader MUST check both magic values and MUST check `file_size` against the
actual length. A mismatch means the file is truncated or has trailing data.

### 4.1 The file hash

The last 32 bytes of a file are the SHA-256 digest (FIPS 180-4) of all the
bytes before them, unchanged and in the order the standard gives them. The
digest identifies the file and lets a reader verify it.

In text, the hash is written as 64 hexadecimal digits in lower case, the
bytes in order, with no separators. That is the form tools such as
`sha256sum` print, so general tools can check a file. The first command below
computes the hash and the second prints the stored one:

```sh
head -c -32 FILE | sha256sum
tail -c 32 FILE | od -An -v -tx1 | tr -d ' \n'
```

In one line:

```sh
[ "$(head -c -32 FILE | sha256sum | cut -c1-64)" = "$(tail -c 32 FILE | od -An -v -tx1 | tr -d ' \n')" ] && echo good
```

Where `head` does not take a negative count, as on macOS, the first command is
`head -c $(($(wc -c < FILE) - 32)) FILE | shasum -a 256`.

- A writer computes the hash as the last step of writing a file. A caller
  cannot choose it.
- A reader that verifies a file recomputes the hash and MUST treat a
  mismatch as an invalid file. The check covers every byte, so it also
  detects damage that the block checksums cannot see, such as a changed
  header or padding byte. A reader MAY open and use a file without verifying
  it, and then reports the hash as stored.
- Two verified files with the same hash are the same bytes. A program that
  re-encodes a file, for example with other compression, produces a file
  with another hash.
- The hash is not the digest of the complete file, which also covers the hash
  itself: `sha256sum FILE` prints something else.

## 5. Blocks

A block is a contiguous range of bytes in the file. Blocks carry no framing of
their own; a block descriptor says where the block is and how to decode it.

### 5.1 Block descriptor

32 bytes.

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 8 | offset | file offset of the first stored byte, `u64` |
| 8 | 8 | stored_size | bytes occupied in the file, `u64` |
| 16 | 8 | decoded_size | bytes after decoding, `u64` |
| 24 | 4 | crc32 | CRC-32 of the stored bytes, `u32` |
| 28 | 1 | codec | 0 = none, 1 = zstd |
| 29 | 1 | filter | 0 = none, 1 = shuffle, 2 = delta then shuffle |
| 30 | 1 | item_size | element width in bytes for the filter: 1, 2, 4 or 8 |
| 31 | 1 | reserved | zero |

- `offset` MUST be a multiple of 8. Gaps are filled with zero bytes and MUST
  be shorter than 8 bytes: between the header and the first block, between
  blocks, and between the last block and the directory.
- Blocks MUST NOT overlap each other, the header, the directory or the
  trailer.
- A block with `decoded_size` 0 is empty: it has `stored_size` 0, codec 0,
  filter 0, `item_size` 1 and `crc32` 0. Its `offset` is still a multiple of 8
  that lies from the end of the header to the start of the directory. It
  occupies no bytes, so it overlaps nothing, wherever it points.
- `item_size` need not match the type of the array that uses the block.
  Writers SHOULD use the element width, which is 8 for string and list
  offsets.
- `crc32` is the CRC-32 used by zlib and PNG (reflected polynomial
  `0xEDB88320`, initial value and final XOR `0xFFFFFFFF`).
- When `filter` is 0, `item_size` MUST be 1. Otherwise `decoded_size` MUST be
  a multiple of `item_size`.

### 5.2 Writing and reading

A writer applies the filter, then the codec. A reader checks the CRC, undoes
the codec, then undoes the filter.

**Shuffle.** For `n` items of `s` bytes each, byte `j` of item `i` moves from
position `i * s + j` to position `j * n + i`. The output has the same length.

**Delta then shuffle.** Each item is read as an unsigned little-endian integer
of `s` bytes. Item 0 is kept. Every later item is replaced by its difference
from the item before it, modulo `2^(8 * s)`. The result is then shuffled.

**zstd.** The stored bytes are exactly one Zstandard frame (RFC 8878).

- It MUST be an ordinary frame, not a skippable one.
- The frame MUST NOT use a dictionary: its Dictionary_ID is absent or zero.
- Its Window_Size, as RFC 8878 section 3.1.1.1.2 defines it, MUST NOT exceed
  `2^27` bytes. For a single-segment frame that is the content size.
- The frame SHOULD record its content size. It needs no content checksum,
  since the `crc32` of the block covers the frame; a reader accepts one.
- The decoded length MUST equal `decoded_size`, and so MUST the content size
  when the frame records one.

Codec 0 stores the filtered bytes as they are, so `stored_size` equals
`decoded_size`.

### 5.3 Decoding limits

A few bytes can decode to many: zstd turns 4 bytes into 128 KiB. A reader
therefore works with two limits, which its caller can set:

- on the `decoded_size` of one block, the directory included. A reader MUST
  take the size from the descriptor and MUST refuse to decode a block that
  exceeds the limit;
- on the sum of `decoded_size` over the directory and all blocks of the BLOCK
  table. A reader MUST refuse a file that exceeds it, before it decodes any
  array.

No block is used twice (section 7.1), so the second limit bounds the work and
the memory that reading everything in a file takes. A reader MUST treat
decoder output of any other length than `decoded_size` as an error.

A file that exceeds a limit is not invalid, and a reader reports the two
differently. The limits are the choice of the reader. The reference library
allows 1 GiB for a block and, for the sum, the larger of the limit for a block
and 1024 times the length of the file.

## 6. Directory

The directory is one block, described by the trailer. It is the last block in
the file and is followed only by padding and the trailer. It is not listed in
the BLOCK table; every other block is. Once decoded, it is a set of tables.

### 6.1 Directory header

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 4 | n_tables | number of table entries, `u32` |
| 4 | 4 | reserved | zero |
| 8 | 24 each | entries | one table entry per table |

Table entry, 24 bytes:

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 2 | id | table identifier, `u16` |
| 2 | 2 | flags | bit 0: critical |
| 4 | 4 | record_size | bytes per record, `u32` |
| 8 | 8 | count | number of records, `u64` |
| 16 | 8 | offset | offset from the start of the decoded directory, `u64` |

- Entries are sorted by `id`, and each `id` appears once.
- Each table starts at a multiple of 8 and lies wholly inside the directory.
  Tables do not overlap each other or the entries. A writer stores them in
  the order of their entries, the first directly after the entries and each
  at the first multiple of 8 at or after the end of the one before, with zero
  padding. A reader accepts any layout that obeys the first two sentences.
- The record size of NAMES is always 1. Every other record size is a
  multiple of 8. `record_size` is checked even when `count` is 0.
- No table other than NAMES holds more than `2^32 - 2` records, and NAMES
  holds less than `2^32` bytes.
- A reader steps through a table by `record_size`, not by the size it knows.
  If `record_size` is larger than expected, the extra bytes at the end of
  each record are ignored. If it is smaller, the file is invalid.
- A reader that meets an unknown `id` skips the table when the critical bit
  is clear. When it is set, the file is unsupported (section 17).

### 6.2 Tables

| Id | Table | Record size | Section |
|---|---|---|---|
| 1 | NAMES | 1 | 6.3 |
| 2 | BLOCK | 32 | 5.1 |
| 3 | ARRAY | 40 | 7 |
| 4 | AXIS | 16 | 8 |
| 5 | FIELD | 16 | 9 |
| 6 | MATRIX | 56 | 10 |
| 7 | CHUNK | 32 | 10.3 |
| 8 | TREE | 32 | 11 |
| 9 | HIERARCHY | 16 | 12 |
| 10 | LEVEL | 8 | 12 |
| 11 | ATTR | 16 | 13 |

All eleven tables MUST be present, with a count of zero when empty, and all
have the critical bit set. A record's number is its position in its table.

### 6.3 Names

NAMES is text: the names of all objects and the keys of all attributes, each
followed by one zero byte. It has one name for each record of these tables,
in this order:

AXIS, FIELD, MATRIX, TREE, HIERARCHY, ATTR

and within a table in the order of the records. The first name is that of
axis 0; the last is the key of the last attribute. Records do not refer to
their names; the position says which is whose. A name that several records
share is stored for each of them.

NAMES has exactly as many zero bytes as those tables have records together,
and ends with one. It is empty when there are no such records.

Only names and keys are stored here. Identifiers and metadata values are
stored in arrays.

## 7. Arrays

An array is a typed sequence of `length` elements, any of which may be
missing. The in-memory form of every array type is the Apache Arrow layout
for the Arrow type named below, so decoded buffers can be handed to Arrow
consumers unchanged.

### 7.1 ARRAY record

40 bytes.

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 1 | type | physical type (7.2) |
| 1 | 1 | logical | logical type (7.4) |
| 2 | 2 | flags | bit 0: ordered (enum only) |
| 4 | 4 | validity_block | BLOCK number or `NONE` |
| 8 | 4 | data_block | BLOCK number |
| 12 | 4 | extra_block | BLOCK number or `NONE` |
| 16 | 4 | child_array | ARRAY number or `NONE` |
| 20 | 4 | logical_param | depends on `logical` |
| 24 | 8 | length | number of elements, `u64` |
| 32 | 8 | null_count | number of missing elements, `u64` |

`data_block` is never `NONE`, even when the block is empty. Flag bit 0 and
`logical_param` are zero wherever this section gives them no meaning.

**Everything is used once.** No two references in the ARRAY table name the
same block, and no two references in the file name the same array. There is
one exception: `row_map` and `col_map` of a symmetric matrix are the same
array (section 10.1). Data that two objects have in common, such as the levels
of two enums, is stored twice. Blocks and arrays that nothing refers to are
allowed, though a writer does not make them (section 16).

### 7.2 Physical types

| Code | Type | Arrow type | data_block | extra_block | child_array |
|---|---|---|---|---|---|
| 1 | bool | Boolean | bitmap of `length` bits | - | - |
| 2 | int8 | Int8 | `length` x 1 byte | - | - |
| 3 | int16 | Int16 | `length` x 2 bytes | - | - |
| 4 | int32 | Int32 | `length` x 4 bytes | - | - |
| 5 | int64 | Int64 | `length` x 8 bytes | - | - |
| 6 | uint8 | UInt8 | `length` x 1 byte | - | - |
| 7 | uint16 | UInt16 | `length` x 2 bytes | - | - |
| 8 | uint32 | UInt32 | `length` x 4 bytes | - | - |
| 9 | uint64 | UInt64 | `length` x 8 bytes | - | - |
| 10 | float32 | Float32 | `length` x 4 bytes | - | - |
| 11 | float64 | Float64 | `length` x 8 bytes | - | - |
| 12 | string | LargeUtf8 | `length + 1` offsets, `u64` each | text bytes | - |
| 13 | list | LargeList | `length + 1` offsets, `u64` each | - | the items |

Signed integers are two's complement. A dash means the reference MUST be
`NONE`.

**string.** Element `i` is the bytes of `extra_block` from `offsets[i]` up to
but not including `offsets[i + 1]`. `offsets[0]` MUST be 0, offsets MUST NOT
decrease, and the last offset MUST equal the decoded size of `extra_block`.
Each element MUST be text in the sense of section 2 on its own: valid UTF-8
with no zero byte.

**list.** Element `i` is the elements of `child_array` from `offsets[i]` up to
but not including `offsets[i + 1]`. `offsets[0]` MUST be 0, offsets MUST NOT
decrease, and the last offset MUST equal the child's `length`. The child is an
array of any type but list: there are no lists of lists. It may have a logical
type.

There is one string type and one list type. Offsets are always 64-bit, so
there are no size limits and no "large" variants to handle.

### 7.3 Missing values

When `validity_block` is not `NONE` it is a bitmap of `length` bits in which a
set bit marks a present element and a clear bit marks a missing one.
`null_count` MUST equal the number of clear bits. When `validity_block` is
`NONE`, `null_count` MUST be 0.

Under a missing element the data MUST be zero: every byte of a number is
zero, a bool bit is clear, a string or list is empty.

A writer SHOULD leave `validity_block` as `NONE` when nothing is missing.

The values of a sparse matrix never have a bitmap. Section 10.2 says how its
missing cells are told.

A floating-point NaN is a value, not a missing element. Its sign and payload
carry no meaning. Writers that convert from a system with a missing-value NaN
(R's `NA_real_`) MUST store such an element as a missing one.

### 7.4 Logical types

A logical type says how to read a physical type.

| Code | Logical type | Physical types | Meaning |
|---|---|---|---|
| 0 | none | any | the physical type as is |
| 1 | enum | uint8, uint16, uint32 | codes into a set of levels |
| 2 | date | int32 | days since 1970-01-01 |
| 3 | datetime | int64 | microseconds since 1970-01-01T00:00:00Z, no leap seconds |
| 4 | ref | uint32 | entry numbers of an axis |

**enum.** `child_array` is a string array holding the levels in order. It
MUST have no missing elements and no repeated values. Every present code MUST
be less than the number of levels. Levels that no element uses are allowed and are
kept. Flag bit 0 marks the levels as ordered. `logical_param` is zero. This
is the only case in which a non-list array has a child.

**date, datetime.** `logical_param` is zero. Both are signed: a negative value
is a moment before 1970. A date covers about 5.8 million years either side of
1970, and a datetime about 292,000 years. A date known only to the month or
year is stored as a string field, not as a date.

**ref.** `logical_param` is the AXIS number the values point into, which may
be the axis the field itself belongs to. Every present value MUST be less
than that axis's `length`.

An array thus has at most two others below it: a list of enums has the codes
as its child, and those have the levels as theirs.

Only the values of fields and attributes, the children of lists, and
`reason_array` may have a logical type other than none. Every array that
another section describes by its physical type alone (identifiers, enum
levels, maps, chunk arrays, the arrays of a tree) has logical type none.

### 7.5 Integers and floating point

Whether a number is an integer or a floating-point number is its **kind**. The
kind belongs to the data, and a file keeps it. How many bytes a number takes
is a matter of storage. These rules hold for all numbers: matrix values,
fields and attributes.

- A writer MUST store integers as an integer type and floating-point numbers
  as a floating-point type, as its caller has them. It MUST NOT look at the
  values to decide: a column of floating-point numbers that are all whole
  stays floating point.
- A writer SHOULD store integers in the narrowest type that holds every
  present value, and in an unsigned type when none is negative.
- A writer stores float32 data as float32 and all other floating-point data as
  float64. It MUST NOT store float64 data as float32 unless its caller asks for
  that.
- A program that reads numbers from text has no kind to go by. It takes the
  kind from the way the numbers are written or from its user, and documents
  how.
- A reader maps types by kind, not by width. Any integer type becomes the
  usual integer type of the host language when all values fit in it, and
  otherwise a wider or exact one; when the host has none, the reader says that
  it rounds. Any floating-point type becomes float64, or float32 where the
  host has it and the caller asks for it.

Values of type bool are neither, and stay bool.

## 8. Axes

### 8.1 AXIS record

16 bytes. The name of the axis is in NAMES (section 6.3).

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 1 | role | 1 = sample, 2 = feature, 3 = subject, 255 = other |
| 1 | 3 | reserved | zero |
| 4 | 4 | ids_array | ARRAY number |
| 8 | 8 | length | number of entries, `u64` |

- `length` is at most 4,294,967,294 (`2^32 - 2`), so every entry has a number
  that fits in a `u32` and differs from `NONE`.
- AXIS record 0 MUST have role 1 (sample). No other axis may have role 1.
- Axis names MUST be non-empty and unique within the file.
- `ids_array` is a string array of `length` elements with logical type none.
  It MUST have no missing elements, no empty strings and no repeated values.
  Identifiers are compared byte for byte.
- The roles are:

  | Code | Role | The axis holds |
  |---|---|---|
  | 1 | sample | the samples |
  | 2 | feature | measured features |
  | 3 | subject | the individuals or sites that samples are taken from |
  | 255 | other | anything else: ordination components, tests, ontology terms, what is recorded of subjects, such as medications, and the things that other tables name, such as drugs or diagnoses |

- A file MAY have any number of axes of each role but sample. Codes 4 to
  254 are not defined (section 17).
- An axis need not index a matrix: an axis of role subject or other MAY be a
  table by itself, of its identifiers and fields (section 15.7).

The order of entries is significant and is preserved.

## 9. Fields

A field is a named metadata column.

### 9.1 FIELD record

16 bytes. The name of the field is in NAMES (section 6.3).

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 1 | owner_type | owner code (9.2) |
| 1 | 3 | reserved | zero |
| 4 | 4 | owner | record number of the owner, or 0 |
| 8 | 4 | array | ARRAY number of the values |
| 12 | 4 | reason_array | ARRAY number or `NONE` |

### 9.2 Owner codes

The same codes are used by fields and attributes.

| Code | Owner | Fields | Attributes |
|---|---|---|---|
| 0 | the file (`owner` = 0) | no | yes |
| 1 | an axis | yes | yes |
| 2 | a field | no | yes |
| 3 | a matrix | no | yes |
| 4 | a tree | no | yes |
| 5 | a hierarchy | no | yes |
| 6 | the rows of a matrix | yes | no |
| 7 | the columns of a matrix | yes | no |
| 8 | the history table (`owner` = 0) | yes | no |

### 9.3 Rules

- Fields of one owner form a table. Their order in the FIELD table is the
  column order.
- The FIELD table is sorted by `owner_type`, then `owner`. Records with the
  same owner are therefore adjacent.
- Field names MUST be non-empty and unique within one owner. Any characters
  are allowed.
- The array's `length` MUST equal the owner's length: the axis `length` for
  code 1, the matrix `n_rows` for code 6, the matrix `n_cols` for code 7. All
  fields of the history table MUST have the same length.
- Fields with owner code 6 or 7 hold metadata that belongs to one matrix
  only, such as sequencing run, batch, read depth or injection order. Element
  `i` describes row or column `i` of that matrix.

### 9.4 Reasons for missing values

`reason_array`, when present, is an enum array of the same length as the
field. Where the field's value is missing, the reason MAY be present and says
why. Where the field's value is present, the reason MUST be missing.
Preferred levels are listed in section 15.5.

## 10. Matrices

### 10.1 MATRIX record

56 bytes. The name of the matrix is in NAMES (section 6.3).

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 4 | row_axis | AXIS number |
| 4 | 4 | col_axis | AXIS number |
| 8 | 4 | row_map | ARRAY number or `NONE` |
| 12 | 4 | col_map | ARRAY number or `NONE` |
| 16 | 8 | n_rows | `u64` |
| 24 | 8 | n_cols | `u64` |
| 32 | 8 | n_stored | number of stored entries, `u64` |
| 40 | 4 | first_chunk | CHUNK number of the first chunk |
| 44 | 4 | n_chunks | number of chunks, `u32` |
| 48 | 1 | elem_type | physical type of the values, codes 1 to 11 |
| 49 | 1 | flags | bit 0: sparse; bit 1: implicit missing; bit 2: symmetric |
| 50 | 6 | reserved | zero |

- Matrix names MUST be non-empty and unique within the file.
- Rows are the major dimension: data is stored row by row. For a matrix of
  samples by features, `row_axis` is the sample axis (0). Any pair of axes is
  allowed, including the same axis twice.
- `row_map`, when present, is a uint32 array of `n_rows` elements
  with no missing and no repeated values. Element `i` is the entry of
  `row_axis` that row `i` describes. When it is `NONE`, row `i` is entry `i`
  and `n_rows` MUST equal the axis `length`. `col_map` works the same way for
  columns. Each map value MUST be less than the axis `length`; the values may
  be in any order.
- The chunks of the matrices follow each other in the CHUNK table in the
  order of the matrices, with nothing between them: `first_chunk` equals the
  sum of `n_chunks` over all earlier matrices, also for a matrix that has no
  chunks. The CHUNK table has no other records: its count equals the sum of
  `n_chunks` over all matrices.
- An axis entry that a map leaves out has no data in this matrix. That is
  different from a row of zeros.
- `n_stored` is the number of stored entries. For dense it is
  `n_rows * n_cols`, or `n_rows * (n_rows + 1) / 2` with the symmetric flag.
  For sparse it is the number of explicit entries.
- The sparse flag gives the layout (section 10.2): the matrix is sparse when it
  is set and dense when it is clear.
- The implicit-missing flag says what a cell is that a sparse matrix does not
  store: missing when it is set, zero when it is clear (section 10.2). It MUST be
  clear when the sparse flag is clear, since a dense matrix stores every cell.
- Bits 3 to 7 of `flags` MUST be zero. A file in which one is set is invalid.
- The symmetric flag means that only the lower triangle is stored
  (section 10.2). It requires `row_axis` = `col_axis`, `row_map` = `col_map`
  (the same ARRAY number, or both `NONE`) and `n_rows` = `n_cols`.

A dense matrix of samples by features, stored row-major, has the same memory
layout as a column-major matrix of features by samples, which is how R and
Fortran hold it.

**Several rows for one sample.** A map names no entry twice, so a matrix has
at most one row for each entry of its row axis. When samples were measured more
than once, as with technical replicates, the measurements are an axis of their
own, and a field of type ref says which sample each belongs to:

| Object | Content |
|---|---|
| axis `sample`, role sample | `S1`, `S2` |
| axis `run`, role other | `S1_a`, `S1_b`, `S2_a` |
| field `derived_from` of axis `run` | ref to axis `sample`: 0, 0, 1 |
| axis `metabolite`, role feature | the features |
| matrix `intensity` | rows: axis `run`; columns: axis `metabolite` |

Another matrix of the same file can hold one row per sample, for example the
means of the replicates. Section 15.8 has the words for this and a longer
example.

### 10.2 Layouts

A matrix is stored in one of three ways: dense, sparse without its zeros, or sparse
without its missing cells. The choice is the writer's, and it says nothing about the
data. A matrix is its values and which of its cells are missing, and both read the
same whichever way it is stored.

**Dense** (sparse flag clear). Every cell is stored. Cell (`r`, `c`) is element
`r * n_cols + c` of the matrix. Missing cells are marked in the validity bitmap of
`values_array` (section 7.3).

**Sparse** (sparse flag set). Only some cells are stored, row by row, as column
numbers and values. A cell that is not stored has the **implicit value** of the
matrix, except for the mirrored cells of a symmetric matrix (below). The implicit
value is zero or missing, as the implicit-missing flag says, and nothing else. A cell
that has the implicit value is never stored, so the same cells with the same implicit
value always make the same entries.

A sparse matrix has no validity bitmap: the `validity_block` of every `values_array`
MUST be `NONE`. Which cells are missing follows from what is stored:

| | Implicit zero (flag clear) | Implicit missing (flag set) |
|---|---|---|
| a cell that is not stored | is zero | is **missing** |
| a cell that is stored as zero | is **missing** | is zero |
| a cell that is stored as anything else | has that value | has that value |

A row holding `0, 5, missing, 0, 2` is stored with implicit zero as column numbers
`1, 2, 4` and values `5, 0, 2`, and with implicit missing as column numbers
`0, 1, 3, 4` and values `0, 5, 0, 2`.

*Zero* means here that all bytes of the element are zero, or for bool that its bit is
clear. For a floating-point type that is `+0.0` only. A negative zero is a value like
any other: it is stored, it is present, and it keeps its sign. So is a NaN.

With implicit zero, a zero that is stored by mistake is a missing cell, and no reader
can tell. A writer MUST therefore leave out the zeros of what it is handed, also those
that a sparse matrix in memory lists as entries, as those of SciPy and of R's Matrix
package often do.

*Reading.* Values read as zero, and validity says which cells are unknown. The value of
a missing cell is zero, as the data under every missing element is (section 7.3), whether
the cell is stored or not. A reader that gives the validity of the cells of a sparse
matrix MUST make it by the table above. One that gives the entries of the file MUST
let its caller know of the missing cells, by such a validity or by giving the implicit
value and this rule. A program to which an unknown cell is something else than a zero
has to ask for it.

**Symmetric flag.** With either layout, the flag restricts storage to the
cells whose column number is at most their row number: the lower triangle
with the diagonal. Cell (`r`, `c`) with `c` > `r` is not stored anywhere and
has the value of cell (`c`, `r`), including when that one is missing.

- Dense and symmetric: row `r` stores cells (`r`, 0) through (`r`, `r`), so
  it has `r + 1` values.
- Sparse and symmetric: a stored entry MUST have a column number that is at
  most its row number. An entry below the diagonal stands for both itself and
  its mirror. A cell of the lower triangle that is not stored has the implicit
  value, and so has its mirror. The diagonal is no exception: a cell (`r`, `r`)
  that is not stored is zero or missing like any other. A distance matrix with
  implicit missing therefore stores the zeros of its diagonal.

A symmetric matrix is therefore symmetric by construction, and a writer that
knows a matrix is symmetric SHOULD set the flag.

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
results of only some pairwise tests.
The rule is deliberately rough; it does not count bitmaps.
Readers MUST support both layouts, with and without the symmetric flag, and both
implicit values.

All chunks of a matrix have one `elem_type`, which follows section 7.5.

### 10.3 Chunks

A matrix is stored as `n_chunks` consecutive CHUNK records starting at
`first_chunk`. Each chunk holds a run of whole rows.

CHUNK record, 32 bytes:

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 8 | row_start | first row in the chunk, `u64` |
| 8 | 8 | row_count | number of rows in the chunk, `u64` |
| 16 | 4 | values_array | ARRAY number or `NONE` |
| 20 | 4 | indices_array | ARRAY number or `NONE` |
| 24 | 4 | offsets_array | ARRAY number or `NONE` |
| 28 | 4 | reserved | zero |

- The first chunk has `row_start` 0. Each later chunk starts where the one
  before it ended. Together the chunks cover rows 0 to `n_rows - 1` exactly
  once. `row_count` MUST be at least 1. A matrix with no rows has no chunks.
- `values_array` has physical type `elem_type` and logical type none. Only that of
  a dense matrix can have a validity bitmap (section 10.2).

| Layout | values_array | indices_array | offsets_array |
|---|---|---|---|
| dense | `row_count * n_cols` values | `NONE` | `NONE` |
| dense, symmetric | the `r + 1` values of each row `r` in the chunk, in row order | `NONE` | `NONE` |
| sparse | one value per stored entry | one column number per stored entry | `row_count + 1` offsets |

For a sparse chunk:

- `offsets_array` is a uint64 array with no missing elements. `offsets[0]` is
  0, offsets do not decrease, and the last offset equals the number of stored
  entries in the chunk. Row `row_start + i` owns entries `offsets[i]` up to
  but not including `offsets[i + 1]`.
- `indices_array` is a uint32 array with no missing elements. Within one row
  the column numbers MUST strictly increase, and each MUST be less than
  `n_cols`. With the symmetric flag, each MUST also be at most the number of
  its row.
- When `elem_type` is bool, `values_array` MAY be `NONE`, which means every
  stored entry is true. This is the compact form for membership matrices.

A writer SHOULD close a chunk before the row that would take it past
4,194,304 (`2^22`) stored entries, and MUST put at least one row in each
chunk. Readers MUST accept any chunking.

A reader finds the chunks that hold a range of rows from the CHUNK table and
decodes no others. There is no such way to a range of columns: matrices are
stored by row only, and reading one column, for example the counts of one
feature in all samples, decodes the whole matrix. BIOM 2.x files hold a second
copy of the table, by column, for that purpose. moxi does not, because it would
double the size of most files; a program that works by column reads the matrix
once and transposes it.

## 11. Trees

A tree arranges the entries of one axis as tips. It is stored as one parent
pointer per node.

### 11.1 TREE record

32 bytes. The name of the tree is in NAMES (section 6.3).

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 4 | axis | AXIS number |
| 4 | 4 | flags | bit 0: rooted |
| 8 | 8 | n_nodes | tips plus internal nodes, `u64` |
| 16 | 4 | parent_array | ARRAY number |
| 20 | 4 | length_array | ARRAY number or `NONE` |
| 24 | 4 | label_array | ARRAY number or `NONE` |
| 28 | 4 | support_array | ARRAY number or `NONE` |

Tree names MUST be non-empty and unique within one axis.

### 11.2 Nodes

Let `n` be the axis `length` and `m` = `n_nodes - n` the number of internal
nodes. `n_nodes` MUST be at least `n` and at most `2^32 - 2`. When `m` is 0, no
entry is in the tree and there is no root.

- Nodes 0 to `n - 1` are the tips. Tip `i` is axis entry `i`. Tips have no
  stored labels.
- Nodes `n` to `n_nodes - 1` are the internal nodes.
- `parent_array` is a uint32 array of `n_nodes` elements with no missing
  elements. `parent[i]` is the parent of node `i`, or `NONE`, which means "no
  parent".
- A parent MUST be an internal node with a larger number than its child:
  `n <= parent[i]`, `i < parent[i]` and `parent[i] < n_nodes`. Every child therefore comes before
  its parent, and one pass over the nodes in order visits children first.
- When `m` > 0, the last node is the root. It is the only internal node with
  no parent.
- A tip with no parent is an axis entry that is not in the tree.
- Every internal node MUST have at least one child. Nodes with one child and
  nodes with more than two are allowed.
- When the rooted flag is clear, the tree is unrooted and the root node is
  only a storage anchor.

### 11.3 Node data

- `length_array`: float64, `n_nodes` elements. Element `i` is the
  length of the branch above node `i`. It MAY be missing. For a node with no
  parent it is the root edge when the node is the root, and MUST be zero or
  missing otherwise.
- `label_array`: string, `m` elements. Element `j` labels internal node
  `n + j`. It MAY be missing.
- `support_array`: float64, `m` elements. Element `j` is the
  support value of internal node `n + j`. It MAY be missing.

The same structure stores a dendrogram over the sample axis.

### 11.4 Support values

A support value belongs to a branch, not to a node. Element `j` of
`support_array` is the support of the branch above internal node `n + j`,
the one that leads to its parent. Software that moves the root of a tree
MUST move each support value with its branch. The root has no branch above
it, so a writer SHOULD leave its support missing.

How the reference program turns Newick text into a tree is described in
[its documentation](../c/cli/docs/newick.md), not here.

## 12. Hierarchies

A hierarchy names an ordered list of fields on one axis as the levels of a
classification, such as a taxonomy.

HIERARCHY record, 16 bytes. The name is in NAMES (section 6.3).

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 4 | axis | AXIS number |
| 4 | 4 | first_level | LEVEL number of the first level |
| 8 | 4 | n_levels | number of levels, `u32` |
| 12 | 4 | reserved | zero |

LEVEL record, 8 bytes:

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 4 | field | FIELD number |
| 4 | 4 | confidence_field | FIELD number or `NONE` |

- Hierarchy names MUST be non-empty and unique within one axis.
- A hierarchy's levels are `n_levels` consecutive LEVEL records, ordered from
  the broadest level to the narrowest. `n_levels` MUST be at least 1. The
  levels of the hierarchies follow each other in the LEVEL table in the order
  of the hierarchies: `first_level` equals the sum of `n_levels` over all
  earlier hierarchies. The LEVEL table has no other records: its count equals
  the sum of `n_levels` over all hierarchies.
- Each `field` MUST be owned by the hierarchy's axis (owner code 1) and MUST
  be a string array or an enum array. A field MAY appear in more than one
  hierarchy but only once in each.
- `confidence_field`, when present, is a numeric field on the same axis that
  gives the confidence of each entry's assignment at that level. Numeric
  means a physical type from int8 to float64 with logical type none.
- An entry that is not assigned at a level has a missing value there. A
  present value MUST NOT be an empty string.
- Writers SHOULD turn placeholder text such as `unclassified`, and rank
  prefixes such as `g__`, into missing values and bare names. Readers do not
  check this.
- An entry MAY have a value below a level at which it has none. Published
  taxonomies hold features with a genus but no family.
- The same value MAY appear under different parents. An entry's position in
  the hierarchy is its whole path, not its value at one level.

Classifications in which an entry has several parents (GO terms, KEGG
pathways) are stored as a sparse bool matrix between the feature axis and an
axis of terms, or as a list field.

## 13. Attributes

An attribute is a key and a value attached to the file or to an object.

ATTR record, 16 bytes. The key is in NAMES (section 6.3).

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 1 | owner_type | owner code (9.2), 0 to 5 |
| 1 | 1 | flags | bit 0: scalar |
| 2 | 2 | reserved | zero |
| 4 | 4 | owner | record number of the owner, or 0 for the file |
| 8 | 4 | array | ARRAY number of the value |
| 12 | 4 | reserved | zero |

- The value is an array of any type. With the scalar flag set, the array MUST
  have `length` 1 and the value is that one element. Without it, the value is
  the whole sequence, of any length.
- A missing value is a missing element of the array.
- Keys MUST be unique within one owner.
- A key has the form `name` or `namespace:name`, where each part matches
  `[a-z][a-z0-9_]*`. A key without a namespace is a registered key: section
  15 lists them, each for the kinds of owner it applies to.
- A writer MUST NOT write a key without a namespace unless section 15
  registers it for that kind of owner. A reader MUST accept one it does not
  know and SHOULD pass it on to its caller, since later versions will
  register more. A program that copies a file MAY keep such a key.
- The ATTR table is sorted by `owner_type`, then `owner`, then `key`. Keys
  are compared byte by byte as unsigned values, and a key comes before a
  longer key that starts with it.

## 14. History

The history table records how the data was produced. It is the set of fields
with owner code 8. Each row is one processing step, oldest first.

| Field name | Type | Meaning |
|---|---|---|
| `time` | datetime | when the step ran |
| `tool` | string | software that ran it |
| `version` | string | version of that software |
| `action` | string | what was done, for example the function called |
| `parameters` | string | the settings used, preferably as a JSON object |

All are optional and others may be added. A field with one of these names
SHOULD have the type given. The hash of a file (section 4.1) and the file
attributes `derived_from` and `identifier` (section 15.1) link a file to the
files it came from.

## 15. Registered keys and preferred names

This section is the registry of keys and names. Every one of them is optional
in a file, except `file_written` and `file_writer`. A writer that
writes a registered key MUST give it the type listed. A reader that finds
another type, or a sequence where the tables below say scalar or the reverse,
treats the attribute as one it does not know. The exceptions are
`file_written`, `file_writer`, `default`, `run_date` and the structural keys
(`subject_key`, `time_key`, `batch_key`), whose rules are below.

### 15.1 File attributes

| Key | Type | Meaning |
|---|---|---|
| `title` | string | short name of the dataset |
| `description` | string | longer description |
| `comment` | string | free text |
| `data_owner` | string, sequence | people or organisations the data belong to |
| `identifier` | string | any identifier the user gives the dataset |
| `data_license` | string | license the data are released under, as an SPDX identifier |
| `data_citation` | string, sequence | how to cite the data, including persistent identifiers such as a DOI |
| `file_written` | datetime | when this file was written; required |
| `file_writer` | string | program that wrote this file, with its version; required |
| `file_author` | string, sequence | people who made this file |
| `derived_from` | string, sequence | hash (section 4.1), in text form, of each file this one was made from directly |
| `default` | string | name of the matrix to use when none is named |

**Identity.** Every file has the attributes `file_written` and
`file_writer`. A file without either is invalid. Together with the hash in
the trailer (section 4.1) they say what a file is, when it was written and by
what.

- `file_written` is a scalar datetime. It says when the file was written.
  Files are never edited in place, so it is also when the file was last
  modified: every change makes a new file with a new hash and a new
  `file_written`.
- `file_writer` is a scalar string that names the program that wrote the
  file, with its version, for example `mieco 1.2.0 (moxi-c 0.6.0)`. It MUST
  NOT be empty.
- Neither may be missing.
- A writer uses the values its caller supplies. When the caller supplies no
  `file_written`, the writer MUST use the current time. When the caller
  supplies no `file_writer`, the writer MUST use its own name and version.
- The hash is not an attribute. A writer MUST NOT write a file attribute
  with the key `sha256`; a reader that meets one treats it as a key it does
  not know.
- `identifier` is optional and is never generated. It is any identifier the
  user wants to give the dataset: a project code, an accession, a name of
  their own. The format puts no rule on its content, except that it MUST NOT
  be empty. It names the dataset and not the file, so files made from one
  another, and re-encoded copies, normally carry the same `identifier` while
  each has its own hash.
- A program that writes a new file from existing ones SHOULD list their
  hashes in `derived_from`. `derived_from` lists direct parents only;
  earlier ancestors are found by following it from file to file. Each entry
  is a hash in text form, and none is missing. This binds writers: a reader
  does not reject a file over a malformed entry, whereas an empty
  `identifier` does make a file invalid.
- `file_author` is optional and is never generated: a writer records it only
  when its caller supplies it. Keys that begin with `file_` describe this
  file and are not carried over to a file made from it; keys that begin with
  `data_`, and `identifier`, describe the data and normally are.
- A program that only re-encodes a file, leaving its logical content as it
  was, MAY keep `file_written` and `file_writer` as they were, and MAY list
  the original in `derived_from`.
- A reader reports `file_written` and never the time stamps of the file
  system, which change whenever a file is copied.

When the data themselves were produced is a different question with a
different answer for each assay. It is recorded on the matrix, as `run_date`
(section 15.4). When each sample was collected is a field on the sample axis
(`collection_date`), and the time of each processing step is in the history
table (section 14).

**The default matrix.** Some requests need one matrix and do not say which,
for example "the counts of this file". A reader answers them as follows.

1. When the file has the attribute `default`, the reader uses the matrix it
   names.
2. Otherwise, when the file has exactly one matrix, the reader uses that one.
3. Otherwise the request is an error, and the caller must name a matrix.

`default` MUST be a scalar string that is the name of a matrix in the file. A
file in which it is anything else is invalid.

**Structural keys.** Three attributes say which field of a table plays a
part that programs need to find: whom a row belongs to, when, and in which
batch it was processed. Each is a scalar string, the **name of a field**. This
document names no such fields itself: a key says which field plays the part,
whatever it is called.

| Key | Names the field that holds | That field MUST be |
|---|---|---|
| `subject_key` | the individual or site that a row belongs to | a ref (section 7.4) to an axis of role subject |
| `time_key` | when: of a sample, its collection | a date, a datetime, an integer, a float or an enum |
| `batch_key` | which processing batch: the sequencing run, the extraction plate | an enum, a string, or a ref to an axis of role other |

- A key is an attribute of the file or of an axis. For an axis, the key is
  **the axis's own when it has one; otherwise the file's, when the axis has
  a field of that name; otherwise the axis has none.**
- An axis can say that it has no such key: its own attribute then has a
  **missing value**, and the file's key does not apply to it, also when the
  axis has a field of that name. A program that adds a table to a file, such as
  one of results, does this when a field of the table happens to have the name
  and holds something else, or holds it in another form. On the file, a missing
  value is the same as no key.
- Writers SHOULD set the keys on the file and give a field the same name on
  every axis where it holds the same property, so that a study says
  `subject_key = "subject"` and `time_key = "date"` once. A key on an axis is
  for the table that must differ.
- A key on an axis MUST name a field of that axis. A key on the file MUST
  name a field of at least one axis. Every field that a key names for an
  axis MUST have the type that the table gives. A file that breaks one of
  these rules is invalid.
- A file with several axes of role subject says which one a table means by
  the axis that its `subject_key` field points into.
- A time that is a number (a day of the study, an age, the position in a
  series) SHOULD have the field attribute `unit` (section 15.3) when it has
  one. An enum that serves as a time SHOULD have ordered levels.
- A batch is a name, not a quantity: a field of batches that are numbered holds
  these numbers as text or as an enum. A file that knows more of its batches,
  such as their dates, MAY have a table of them, an axis of role other that the
  field refers to.
- The first level of an enum is its reference level. There is no key for
  it.

### 15.2 Axis attributes

| Key | Type | Meaning |
|---|---|---|
| `description` | string | what the axis holds |
| `feature_type` | string | `asv`, `otu`, `taxon`, `gene`, `gene_family`, `pathway`, `protein`, `peptide`, `metabolite`, `component`, `term`, `other` |
| `seq_meth` | string | sequencing platform (MIxS) |
| `target_gene` | string | targeted gene or locus (MIxS) |
| `target_subfragment` | string | targeted region, such as V4 (MIxS) |
| `pcr_primers` | string | forward and reverse primers (MIxS) |
| `lib_layout` | string | `single` or `paired` (MIxS) |
| `method` | string | for an axis of results: the method that made its entries, such as `pcoa` or `wilcoxon` |
| `computed_from` | string, sequence | names of the matrices that the axis and its fields were computed from (section 15.6) |
| `subject_key`, `time_key`, `batch_key` | string | the structural keys of this axis, where they differ from the file's; a missing value says that it has none (section 15.1) |

### 15.3 Field attributes

| Key | Type | Meaning |
|---|---|---|
| `description` | string | what the field means |
| `unit` | string | unit of measurement |
| `ontology` | string | ontology or vocabulary the values come from |
| `tz` | string | time zone a datetime was recorded in (IANA name) |

Preferred field names on the sample axis follow MIxS where a term exists
(`collection_date`, `env_broad_scale`, `env_medium`, `geo_loc_name`,
`host_subject_id`). Which field holds the subject of a sample and which its
time is said by the structural keys (section 15.1), not by a name.

Control samples are marked as MIxS marks them:

| Field name | Values |
|---|---|
| `samp_category` | MIxS's sample category (MIXS:0001383): `sample`, `negative control`, `positive control`, `PCR standard`, `Other` |
| `neg_cont_type` | of a negative control, what it is (MIXS:0001321): `DNA-free PCR mix`, `distilled water`, `empty collection device`, `empty collection tube`, `phosphate buffer`, `sterile swab`, `sterile syringe` |
| `pos_cont_type` | of a positive control, what it is (MIXS:0001322), as text: a mock community, a single strain |

A sample is a negative control when its `samp_category` is
`negative control`. A blank is a negative control with a `neg_cont_type`,
and a mock community a positive control with a `pos_cont_type`. A pooled
quality-control sample, for which MIxS has no value, is `Other`.

Preferred field names on feature axes: `sequence`, `ncbi_taxid`, `length`,
`formula`, `mass_to_charge`, `retention_time`, `inchikey`.

Preferred field names on axes of role other that hold results (section 15.6):

| Field name | Values |
|---|---|
| `variance_explained` | of a component: its share of the total variance, from 0 to 1 |
| `eigenvalue` | of a component |
| `statistic` | of a test: the value of its statistic |
| `p_value` | of a test, before any adjustment for multiple tests |
| `p_adjusted` | of a test, after it |

### 15.4 Matrix attributes

| Key | Type | Meaning |
|---|---|---|
| `description` | string | what the matrix holds |
| `value_type` | string | `count`, `relative_abundance`, `intensity`, `concentration`, `presence`, `membership`, `coordinate`, `distance`, `similarity`, `other` |
| `unit` | string | unit of the values |
| `transform` | string | `none`, `log`, `log2`, `log10`, `log1p`, `sqrt`, `clr`, `alr`, `ilr`, `rank`, `zscore`, `other` |
| `normalization` | string | `none`, `rarefied`, `total_sum`, `css`, `tmm`, `median_ratio`, `quantile`, `other` |
| `depth` | number | depth rarefied to, when `normalization` is `rarefied` |
| `method` | string | method that produced a derived matrix, such as `bray_curtis` or `pcoa` |
| `run_date` | date or datetime | when the instrument run that produced the data took place: the sequencing run, the mass-spectrometry acquisition, the plate read. Left out for matrices computed from other matrices |
| `computed_from` | string, sequence | names of the matrices that this one was computed from (section 15.6) |
| `companion_of` | string | name of the matrix this one describes |
| `companion_role` | string | `imputed`, `below_detection`, `standard_error`, `confidence`, `detected` |

By convention a companion matrix has the same axes, maps and shape as the
matrix it describes. Readers do not check this.

The companions `detected`, `below_detection` and `imputed` say *why* a cell is
missing, or how it came by its value. The implicit value of a sparse matrix
(section 10.2) says nothing of the kind: it is a way to store zeros and missing cells,
which are the same cells with or without it.

When the samples of one matrix were run on different days, `run_date` is
left off the matrix and given as a field of the same name on the side of the
matrix that holds the samples (owner code 6 for rows, 7 for columns), next to
fields such as the run or batch. That field MUST be a date or a datetime. A
matrix MUST NOT have both the field and an attribute with the key `run_date`,
whatever the type and value of the attribute.

In these tables "string", "number", "date" and "datetime" mean a scalar unless
"sequence" is added; a sequence of one element is not a scalar. "String"
means the physical type string with logical type none, and "number" a
physical type from int8 to float64 with logical type none. The value of an
optional scalar key MAY be missing, which means the same as leaving the key
out. There are two exceptions: `default` is never missing, and a structural
key of an axis with a missing value says that the axis has no such key, whatever
that of the file is (section 15.1).

### 15.5 Tree and hierarchy attributes, and missing-value reasons

Trees:

| Key | Type | Meaning |
|---|---|---|
| `description` | string | what the tree shows |
| `method` | string | how the tree was built |
| `computed_from` | string, sequence | names of the matrices that the tree was computed from (section 15.6) |
| `source` | string | reference tree or database it came from |

Hierarchies:

| Key | Type | Meaning |
|---|---|---|
| `description` | string | what the hierarchy classifies |
| `source` | string | reference database |
| `version` | string | version of that database |
| `classifier` | string | software that made the assignments |

Preferred levels for `reason_array` (section 9.4): `not_applicable`,
`not_collected`, `not_provided`, `restricted_access`.

### 15.6 Results

What was computed from the matrices of a dataset is kept with the same objects as
the data:

| Result | Objects |
|---|---|
| distances | a symmetric matrix over one axis, with the `value_type` `distance` and the metric as `method` |
| an ordination | an axis of role other with the `feature_type` `component`, whose entries are the components, and a matrix of samples by components with the `value_type` `coordinate` |
| a table of tests | an axis of role other with an entry for each row. The columns are its fields; one of type ref (section 7.4) says which feature or sample each row is about |
| a dendrogram | a tree |

`computed_from` lists the names of the matrices that were the direct input, in any
order and none of them missing. Each is meant as the name of a matrix of the same file.
A name that no matrix of the file has stands for one that was left out. Readers do not
check this. For files, the attribute `derived_from` (section 15.1) serves the same
purpose.

### 15.7 Related tables

What is known of a subject does not come one row for each sample: facts
that do not change, lists, readings at their own times, and medications, of
which a subject has many or none. Each kind of thing is an axis with its
fields, one entry for each thing, and the tables are tied together by fields
of type ref (section 7.4):

| Axis | Role | One entry for each | Fields, for example |
|---|---|---|---|
| `sample` | sample | sample | `subject` (ref to `subject`), `date` |
| `subject` | subject | individual or site | `country_of_birth`, `countries_visited` (a list), `sex` |
| `medication` | other | administration | `subject` (ref), `drug` (ref to `drug`), `date`, `dose` |
| `drug` | other | substance | `name`, `class` |

with the file attributes `subject_key = "subject"` and `time_key = "date"`,
which hold for `medication` as they do for `sample`: the keys do not depend on
the role of an axis.

- Which medications go with which sample is a join by subject and time, made
  by the program that asks. Nothing of samples by medications is stored.
- What belongs to one sample, such as the pathology of a biopsy, has a field
  that is a ref to the sample axis.
- The entries of every axis need identifiers (section 8.1). A writer MAY
  number those that have none, as `medication:1`, `medication:2`.
- A list in a cell is a list array (section 7.2). A missing list is not an
  empty one (section 7.3).
- No entries for a subject in such a table does not by itself say whether
  there were none or whether nothing is known (section 20).

### 15.8 Specimens, samples and runs

A study may split what it collects and measure the parts more than once. This
section gives the words that this document uses for that, and the layout that
a writer SHOULD follow. It adds nothing to the format: all of it is axes, refs
(section 7.4) and matrices.

| Word | Meaning | In a file |
|---|---|---|
| subject | whom or what the material came from | the axis of role subject, or a field of the samples |
| specimen | the material as it was collected from a subject | an axis of role other, when a specimen gives more than one sample |
| sample | the unit that is compared: one row of the sample metadata | the axis of role sample |
| run | one measurement of a sample by one assay | an axis of role other, when an assay has more than one run for a sample |

A part of a specimen that is treated on its own, such as the plasma of a blood
draw, is an aliquot. Technical replicates are several runs of one sample. In a
study that splits nothing and measures once, the specimen, the sample and the
run are one thing, and the file has the sample axis alone.

moxi takes no one existing vocabulary whole, since the standards do not agree:

| Word | Used as in | Used otherwise in |
|---|---|---|
| subject | moxi's own role (section 8.1); HL7 FHIR | ISA, where it is the `Source`; GDC, the `case` |
| specimen | HL7 FHIR `Specimen`; OBI `specimen` | INSDC, the `BioSample`; GDC, the `sample` |
| sample | moxi's own definition | ISA, GDC and SDRF-Proteomics, each differently |
| run | INSDC (SRA, ENA) `run`; the `assay name` of SDRF-Proteomics | ISA, the `Assay` |
| aliquot | GDC and biobanking, a part of a specimen | |

No standard's `sample` is taken, because none is the same as another's. Here
the sample is the unit of comparison, so that the tables of several assays
have their samples in common. A writer that converts from one of these
standards keeps that standard's identifiers in fields.

- **An axis for each level that the study has, and no other.** A level that
  is one to one with the samples is fields of the samples, not an axis.
- **A run axis for each assay with repeated runs.** An assay without them has
  its matrix over the sample axis. A file may have both kinds.
- **A ref to the level above,** in a field that SHOULD be called
  `derived_from`: that of a run axis refers to the sample axis, that of the
  sample axis to the specimen axis. The name is that of BioSample (DDBJ,
  EBI) and of Phenopackets (`derived_from_id`) for the same link. MIxS has no
  term for it. A reader finds the sample of a run by the ref, whatever the
  field is called. (The file attribute `derived_from` of section 15.1 is of
  files, and another thing.)
- **A matrix of one row for each sample** SHOULD go with each matrix over a
  run axis, so that a reader that compares samples need not choose how to
  combine the runs. Its name SHOULD say what it is of and how it was made, as
  `intensity_mean` for `intensity`. Nothing in the format ties the two.
- A reader that finds a matrix over a run axis alone combines the runs of a
  sample itself, and SHOULD say how.

Two blood draws, each split into plasma and cells. Every sample is sequenced
once and goes through proteomics three times:

| Object | Content |
|---|---|
| axis `specimen`, role other | `B1`, `B2` |
| axis `sample`, role sample | `B1_plasma`, `B1_cells`, `B2_plasma`, `B2_cells` |
| field `derived_from` of axis `sample` | ref to axis `specimen`: 0, 0, 1, 1 |
| field `fraction` of axis `sample` | plasma, cells, plasma, cells |
| axis `proteomics_run`, role other | `B1_plasma_1`, `B1_plasma_2`, `B1_plasma_3`, ... (12 entries) |
| field `derived_from` of axis `proteomics_run` | ref to axis `sample`: 0, 0, 0, 1, ... |
| axes `taxon` and `protein`, role feature | the features |
| matrix `counts` | rows: axis `sample`; columns: axis `taxon` |
| matrix `intensity` | rows: axis `proteomics_run`; columns: axis `protein` |
| matrix `intensity_mean` | rows: axis `sample`; columns: axis `protein` |

## 16. Determinism

One implementation MUST produce the same decoded content for the same input
and the same settings: the same tables, records and array contents, in the
same order. The input includes `file_written`; a caller that wants
repeatable output supplies it (section 15.1). Built from the same zstd
version, the implementation MUST also produce the same bytes, and therefore
the same hash. Another version of zstd may compress the same data at the same
level to other bytes: 1.4.0, 1.5.4 and 1.6.0 do. The files then hold the same
content and have different hashes. Only a file written without compression
has the same bytes whatever the version of zstd. To that end:

- Blocks are written in the order of the BLOCK table, each at the first
  multiple of 8 at or after the end of the block before it. The first block
  starts at offset 16, and the directory follows the last block by the same
  rule.
- Apart from a generated `file_written`, nothing that varies between runs is
  written unless the caller supplies it: no other timestamps, no random
  values, no host or user names.
- A writer does not write arrays or blocks that nothing refers to.

Two different implementations need not produce the same file for the same
data. The numbering of ARRAY and BLOCK records is the writer's choice, and so
are the choices this document leaves open, such as the layout and the implicit value
of a matrix, its chunking, and the codec and filter of each block.

This section binds writers. A reader MUST NOT reject a file because it does
not follow it.

## 17. Versions and compatibility

A file is **invalid** when it breaks a rule of this document. It is
**unsupported** when it may be correct but needs a newer reader. A reader MUST
report the two differently, and MUST NOT guess at what it does not know.

A file is unsupported when it has any of these:

- a version that the reader does not know. Major version 0 is experimental:
  any 0.x version may break any other, so a reader knows only the 0.x versions
  it was written for. From version 1.0 on, a reader that knows a major version
  knows all its minor versions;
- a code in `type`, `logical`, `elem_type`, `codec`, `filter`, `role` or
  `owner_type` that this document does not define;
- a set bit in any `flags` field, those of the table entries included, that
  this document does not define, except in the `flags` of a matrix, where it
  makes the file invalid (section 10.1);
- a table that the reader does not know and that has the critical bit set.

The whole file is unsupported, also when only one object has the unknown code
or bit. Code 0 is never valid for `type`, `elem_type` or `role`, and
a known code in a place where it is not allowed, such as an `elem_type` of
string, makes a file invalid. When a file is both invalid and unsupported, a
reader reports whichever it finds first.

It follows that new codes, new flags and new critical tables need a new major
version. A minor version MAY add only what a reader of an earlier one can
ignore without misreading the rest:

- tables without the critical bit, which a reader skips (section 6.1);
- fields at the end of a record, which a reader steps over (section 6.1), and
  uses for reserved bytes, which it ignores (section 2);
- registered keys and preferred names (section 15).

While the major version is 0, registered keys and preferred names are added
without a new version number, since a reader of 0.x would refuse the new number
and does not need to know the new keys.

## 18. Validation

A file is valid when every MUST in this document holds. A reader that is
handed an untrusted file MUST at least check, before using any value as an
offset, length or record number, that:

0. every sum and product of sizes is computed without overflow;
1. both magic values, the version and `file_size` are as expected, and the
   directory's own descriptor lies inside the file;
2. every block lies inside the file, between the header and the trailer;
3. every table lies inside the decoded directory, and `record_size` is at
   least the size this document gives;
4. NAMES has one name for every record that needs one, and the lengths of
   axes and trees are within their limits;
5. every record number is `NONE` where allowed or less than the count of the
   table it refers to (`first_chunk` of a matrix without chunks, and `owner`
   of the file and the history table, refer to nothing);
6. every block's `decoded_size` matches what its array's type and `length`
   require;
7. every offset in a string, list or sparse chunk is in range and does not
   decrease;
8. every enum code, ref value, map value, column number and parent pointer
   is in range;
9. the CRC-32 of every block it decodes matches, and the decoded sizes are
   within the caller's limits;
10. no block and no array is used twice, the child of a list is not a list,
    and `null_count` agrees with the validity bitmap;
11. the implicit-missing flag is set only together with the sparse flag, and no
    `values_array` of a sparse matrix has a validity bitmap (section 10.2).

The rules of the structural keys (section 15.1) are among the MUSTs that
make a file valid, but no offset, length or record
number depends on them: a reader MAY check them only when it validates a
file or when a key is asked for.

## 19. Test files

The folder [testdata](../testdata) of the repository of this document holds
small files for testing a reader.

- `testdata/valid/` holds valid files, which together use every table, type,
  layout, codec, filter and flag, and the edge cases of this document. Beside
  each, a `.json` file of the same name gives its content. The layout of that
  text is described in [tools/pyref/README.md](../tools/pyref/README.md).
- `testdata/invalid/` holds files that each break one rule, or need a newer
  reader in one way, and are otherwise in order: their checksums and their hash
  are correct unless those are what is wrong.
- `testdata/manifest.tsv` lists all of them. For each file it gives what a
  reader must report (`valid`, `invalid` or `unsupported`), the section that
  has the rule, and what the file shows.

`tools/pyref/make_corpus.py` writes the files. They are the same on every
machine.

## 20. Not specified

This version does not specify the following.

- An axis of events: things that happen to a subject or a sample over an
  interval, such as a course of antibiotics. Such a table is an axis of role
  other with fields that are refs (section 15.7).
- How a table says what it covers, so that no entries for a subject can mean
  "none" and not "not known".
- The part a field plays in an analysis, such as study factor, outcome or
  covariate. A tool can keep it in attributes with a namespace (section 13).
- A media type and a `file(1)` magic entry.
