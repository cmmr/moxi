# The moxi file format

Version 0.1 (draft). Files written to a 0.x version are experimental and carry
no compatibility promise.

The key words MUST, MUST NOT, SHOULD, SHOULD NOT and MAY are used as in
RFC 2119.

## 1. Overview

A moxi file stores one multi-omics dataset:

- **axes**: ordered lists of identifiers. One axis holds the samples. Others
  hold features (ASVs, genes, proteins, metabolites) or anything else that
  indexes a matrix (ordination components, ontology terms);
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
- `NONE` is the `u32` value `0xFFFFFFFF`. It means "no such object" wherever a
  record refers to another record by number.
- Bytes and fields marked *reserved* MUST be written as zero and MUST be
  ignored by readers. A reserved byte that is not zero does not make a file
  invalid.
- A plain statement about the content of a file, such as "the table is
  sorted", has the force of MUST.
- Text is UTF-8. It MUST be valid UTF-8, MUST NOT contain the byte `0x00`, and
  SHOULD be in Unicode Normalization Form C. Text is never null-terminated.
  Names, keys, identifiers and enum levels are compared byte for byte.
  Names are unique among objects of one kind only: an axis and a matrix may
  have the same name.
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
| 40 | 32 | sha256 | SHA-256 digest of the file (section 4.1) |
| 72 | 8 | end magic | `89 4D 4F 58 49 45 4E 44` (`\x89MOXIEND`) |

The trailer starts at the first multiple of 8 at or after the end of the
directory, so the length of a file is a multiple of 8. Padding bytes are
zero everywhere in a file; readers need not check them.

A reader MUST check both magic values and MUST check `file_size` against the
actual length. A mismatch means the file is truncated or has trailing data.

### 4.1 The file hash

Every file carries the SHA-256 digest of its own bytes in the `sha256` field
of the trailer. The digest identifies the file and lets a reader verify it.

1. Take the complete file with the 32 `sha256` bytes of the trailer set to
   zero.
2. Compute the SHA-256 digest (FIPS 180-4) of those bytes.
3. Store the 32 bytes of the digest in the trailer, unchanged and in the
   order the standard gives them.

In text, the hash is written as 64 hexadecimal digits in lower case, the
bytes in order, with no separators. That is the form tools such as
`sha256sum` print.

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
- The hash is not the SHA-256 of the file as stored, because the field
  itself counts as zero. To check a file with a general tool, zero those 32
  bytes in a copy first.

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
- The frame SHOULD record its content size and SHOULD carry a content
  checksum.
- The decoded length MUST equal `decoded_size`, and so MUST the content size
  when the frame records one.

Codec 0 stores the filtered bytes as they are, so `stored_size` equals
`decoded_size`.

### 5.3 Decoding limits

A reader MUST take `decoded_size` from the descriptor, MUST refuse to decode a
block whose `decoded_size` exceeds a limit set by its caller, and MUST treat
any decoder output of a different length as an error.

## 6. Directory

The directory is one block, described by the trailer. It is the last block in
the file and is followed only by padding and the trailer. It is not listed in
the BLOCK table; every other block is. Once decoded, it is
a set of tables.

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
- The record size of STRINGS is always 1. Every other record size is a
  multiple of 8. `record_size` is checked even when `count` is 0.
- No table other than STRINGS holds more than `2^32 - 2` records, and STRINGS
  holds less than `2^32` bytes.
- A reader steps through a table by `record_size`, not by the size it knows.
  If `record_size` is larger than expected, the extra bytes at the end of
  each record are ignored. If it is smaller, the file is invalid.
- A reader that meets an unknown `id` skips the table when the critical bit
  is clear and rejects the file when it is set.

### 6.2 Tables

| Id | Table | Record size | Section |
|---|---|---|---|
| 1 | STRINGS | 1 | 6.3 |
| 2 | BLOCK | 32 | 5.1 |
| 3 | ARRAY | 40 | 7 |
| 4 | AXIS | 24 | 8 |
| 5 | FIELD | 24 | 9 |
| 6 | MATRIX | 64 | 10 |
| 7 | CHUNK | 32 | 10.3 |
| 8 | TREE | 40 | 11 |
| 9 | HIERARCHY | 24 | 12 |
| 10 | LEVEL | 8 | 12 |
| 11 | ATTR | 24 | 13 |

All eleven tables MUST be present, with a count of zero when empty, and all
have the critical bit set. A record's number is its position in its table.

### 6.3 Strings

Names and keys are stored in the STRINGS table, which is a run of bytes. A
record refers to a string with a **string reference** of 8 bytes:

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | offset into STRINGS, `u32` |
| 4 | 4 | length in bytes, `u32` |

Only object names and attribute keys are stored here. Identifiers and
metadata values are stored in arrays.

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

References from an array to its child MUST NOT form a cycle, and an array
MUST NOT have more than 64 arrays below it, counting enum levels. Two arrays MAY refer to the same block,
and several records MAY refer to the same array. `data_block` is never
`NONE`, even when the block is empty. Flag bit 0 and `logical_param` are zero
wherever this section gives them no meaning.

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
| 13 | list | LargeList | `length + 1` offsets, `u64` each | - | the values |

Signed integers are two's complement. A dash means the reference MUST be
`NONE`.

**string.** Element `i` is the bytes of `extra_block` from `offsets[i]` up to
but not including `offsets[i + 1]`. `offsets[0]` MUST be 0, offsets MUST NOT
decrease, and the last offset MUST equal the decoded size of `extra_block`.
Each element MUST be text in the sense of section 2 on its own: valid UTF-8
with no zero byte.

**list.** Element `i` is the elements of `child_array` from `offsets[i]` up to
but not including `offsets[i + 1]`. `offsets[0]` MUST be 0, offsets MUST NOT
decrease, and the last offset MUST equal the child's `length`. The child may
be of any type, including list.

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

A floating-point NaN is a value, not a missing element. Its sign and payload
carry no meaning. Writers that convert
from a system with a missing-value NaN (R's `NA_real_`) MUST record it in the
validity bitmap.

### 7.4 Logical types

A logical type says how to read a physical type.

| Code | Logical type | Physical types | Meaning |
|---|---|---|---|
| 0 | none | any | the physical type as is |
| 1 | enum | uint8, uint16, uint32 | codes into a set of levels |
| 2 | date | int32 | days since 1970-01-01 |
| 3 | datetime | int64 | microseconds since 1970-01-01T00:00:00Z, no leap seconds |
| 4 | ref | uint32, uint64 | entry numbers of an axis |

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

Only the values of fields and attributes, the children of lists, and
`reason_array` may have a logical type other than none. Every array that
another section describes by its physical type alone (identifiers, enum
levels, maps, chunk arrays, the arrays of a tree) has logical type none.

### 7.5 Floating-point width

These rules apply wherever a float32 or float64 array is allowed: matrix
values, fields, attributes, and the branch lengths and support values of a
tree. The array's `type` tells a reader which width was written.

- A writer stores floating-point data at the width its caller supplied.
- A writer MUST NOT convert float64 data to float32 unless every present
  value converts back to exactly the same float64 value, or the caller asks
  for float32 explicitly. A NaN counts as converting exactly.

## 8. Axes

### 8.1 AXIS record

24 bytes.

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 8 | name | string reference |
| 8 | 1 | role | 1 = sample, 2 = feature, 3 = other |
| 9 | 3 | reserved | zero |
| 12 | 4 | ids_array | ARRAY number |
| 16 | 8 | length | number of entries, `u64` |

- AXIS record 0 MUST have role 1 (sample). No other axis may have role 1.
- Axis names MUST be non-empty and unique within the file.
- `ids_array` is a string array of `length` elements with logical type none.
  It MUST have no missing elements, no empty strings and no repeated values.
  Identifiers are compared byte for byte.
- An axis of role 3 indexes a matrix dimension that is neither samples nor
  measured features, for example ordination components or ontology terms.

The order of entries is significant and is preserved.

## 9. Fields

A field is a named metadata column.

### 9.1 FIELD record

24 bytes.

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 8 | name | string reference |
| 8 | 1 | owner_type | owner code (9.2) |
| 9 | 3 | reserved | zero |
| 12 | 4 | owner | record number of the owner, or 0 |
| 16 | 4 | array | ARRAY number of the values |
| 20 | 4 | reason_array | ARRAY number or `NONE` |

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

64 bytes.

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 8 | name | string reference |
| 8 | 4 | row_axis | AXIS number |
| 12 | 4 | col_axis | AXIS number |
| 16 | 4 | row_map | ARRAY number or `NONE` |
| 20 | 4 | col_map | ARRAY number or `NONE` |
| 24 | 8 | n_rows | `u64` |
| 32 | 8 | n_cols | `u64` |
| 40 | 8 | n_stored | number of stored entries, `u64` |
| 48 | 4 | first_chunk | CHUNK number of the first chunk |
| 52 | 4 | n_chunks | number of chunks, `u32` |
| 56 | 1 | elem_type | physical type of the values, codes 1 to 11 |
| 57 | 1 | layout | 1 = dense, 2 = sparse |
| 58 | 2 | flags | bit 0: symmetric |
| 60 | 4 | reserved | zero |

- Matrix names MUST be non-empty and unique within the file.
- Rows are the major dimension: data is stored row by row. For a matrix of
  samples by features, `row_axis` is the sample axis (0). Any pair of axes is
  allowed, including the same axis twice.
- `row_map`, when present, is a uint32 or uint64 array of `n_rows` elements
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
- The symmetric flag means that only the lower triangle is stored
  (section 10.2). It requires `row_axis` = `col_axis`, the same map on both
  sides (both `NONE`, or element-wise equal) and `n_rows` = `n_cols`.

A dense matrix of samples by features, stored row-major, has the same memory
layout as a column-major matrix of features by samples, which is how R and
Fortran hold it.

### 10.2 Layouts

**Dense (1).** Every cell is stored. Cell (`r`, `c`) is element
`r * n_cols + c` of the matrix.

**Sparse (2).** Only some cells are stored, row by row, as column numbers and
values. A cell that is not stored is zero, except for the mirrored cells of a
symmetric matrix (below). Every stored entry MUST be either a non-zero value
or a missing value; a zero cell is never stored.

Zero is tested by numeric comparison, so a negative zero is a zero cell and a
sparse matrix cannot keep its sign. A NaN is a non-zero value.

A missing cell is a stored entry whose bit in the validity bitmap of
`values_array` is clear (section 7.3). It has a column number and a slot in
`values_array` like any other entry, and the bytes in that slot are zero, as
section 7.3 requires. A row holding `0, 5, missing, 0, 2` is stored as
column numbers `1, 2, 4`, values `5, 0, 2` and validity bits `1, 0, 1`.

**Symmetric flag.** With either layout, the flag restricts storage to the
cells whose column number is at most their row number: the lower triangle
with the diagonal. Cell (`r`, `c`) with `c` > `r` is not stored anywhere and
has the value of cell (`c`, `r`), including when that value is missing.

- Dense and symmetric: row `r` stores cells (`r`, 0) through (`r`, `r`), so
  it has `r + 1` values.
- Sparse and symmetric: a stored entry MUST have a column number that is at
  most its row number. An entry below the diagonal stands for both itself and
  its mirror.

A symmetric matrix is therefore symmetric by construction, and a writer that
knows a matrix is symmetric SHOULD set the flag.

Writers choose the layout. A writer SHOULD use sparse when

```
n_sparse * (elem_size + 4) + 8 * (n_rows + 1)  <  n_dense * elem_size
```

where `n_sparse` and `n_dense` are what `n_stored` would be under each
layout, and `elem_size` is the width of `elem_type` in bytes (1 for bool).
The rule is deliberately rough; it does not count bitmaps.
Readers MUST support both layouts, with and without the symmetric flag.

For integer data, writers SHOULD choose the narrowest integer `elem_type`
that holds every value, and an unsigned type when no value is negative.
Writers SHOULD store floating-point input as an integer type when every
present value is a whole number that an integer type holds exactly and none
is a negative zero. Floating-point
data that stays floating-point follows section 7.5.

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
- `values_array` has physical type `elem_type` and logical type none. Missing
  cells are marked in its validity bitmap.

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
- `indices_array` has no missing elements. It MUST be uint32 when `n_cols`
  is at most `2^32`, and uint64 otherwise. Within one row the column numbers MUST strictly
  increase, and each MUST be less than `n_cols`. With the symmetric flag,
  each MUST also be at most the number of its row.
- When `elem_type` is bool, `values_array` MAY be `NONE`, which means every
  stored entry is true. This is the compact form for membership matrices.

A writer SHOULD close a chunk before the row that would take it past
4,194,304 (`2^22`) stored entries, and MUST put at least one row in each
chunk. Readers MUST accept any chunking.

## 11. Trees

A tree arranges the entries of one axis as tips. It is stored as one parent
pointer per node.

### 11.1 TREE record

40 bytes.

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 8 | name | string reference |
| 8 | 4 | axis | AXIS number |
| 12 | 4 | flags | bit 0: rooted |
| 16 | 8 | n_nodes | tips plus internal nodes, `u64` |
| 24 | 4 | parent_array | ARRAY number |
| 28 | 4 | length_array | ARRAY number or `NONE` |
| 32 | 4 | label_array | ARRAY number or `NONE` |
| 36 | 4 | support_array | ARRAY number or `NONE` |

Tree names MUST be non-empty and unique within one axis.

### 11.2 Nodes

Let `n` be the axis `length` and `m` = `n_nodes - n` the number of internal
nodes. `n_nodes` MUST be at least `n`. When `m` is 0, no entry is in the tree
and there is no root.

- Nodes 0 to `n - 1` are the tips. Tip `i` is axis entry `i`. Tips have no
  stored labels.
- Nodes `n` to `n_nodes - 1` are the internal nodes.
- `parent_array` is a uint32 or uint64 array of `n_nodes` elements with no
  missing elements. `parent[i]` is the parent of node `i`, or the value
  `n_nodes`, which means "no parent".
- A parent MUST be an internal node with a larger number than its child:
  `n <= parent[i]` and `i < parent[i]`. Every child therefore comes before
  its parent, and one pass over the nodes in order visits children first.
- When `m` > 0, the last node is the root. It is the only internal node with
  no parent.
- A tip with no parent is an axis entry that is not in the tree.
- Every internal node MUST have at least one child. Nodes with one child and
  nodes with more than two are allowed.
- When the rooted flag is clear, the tree is unrooted and the root node is
  only a storage anchor.

### 11.3 Node data

- `length_array`: float32 or float64, `n_nodes` elements. Element `i` is the
  length of the branch above node `i`. It MAY be missing. For a node with no
  parent it is the root edge when the node is the root, and MUST be zero or
  missing otherwise.
- `label_array`: string, `m` elements. Element `j` labels internal node
  `n + j`. It MAY be missing.
- `support_array`: float32 or float64, `m` elements. Element `j` is the
  support value of internal node `n + j`. It MAY be missing.

The width of `length_array` and `support_array` follows section 7.5.

The same structure stores a dendrogram over the sample axis.

### 11.4 Support values

A support value belongs to a branch, not to a node. Element `j` of
`support_array` is the support of the branch above internal node `n + j`,
the one that leads to its parent. Software that moves the root of a tree
MUST move each support value with its branch. The root has no branch above
it, so a writer SHOULD leave its support missing.

### 11.5 Trees read from Newick

A Newick string does not say whether its tree is rooted, and it has one slot
after each closing parenthesis that programs use for a name, for a support
value, or for both. A writer that reads Newick SHOULD follow these rules, so
that the same text gives the same tree whichever program reads it, and
SHOULD let its caller override each of them.

Rooting:

- A `[&R]` or `[&U]` comment before the tree decides.
- Otherwise the tree is rooted when its outermost node has at most two
  children, and unrooted when it has three or more.

Names of tips are identifiers of the axis and are matched byte for byte. An
underscore is not turned into a blank.

The text after a closing parenthesis:

- Text that is a number counts as a support value only when every such
  number in the tree is between 0 and 100. One number outside that range
  means the numbers are names, as in trees that name their nodes by integer
  identifiers, and all of them are stored in `label_array`.
- `support:name` inside quotes, as in `'94.0:g__Azomonas'`, is split at the
  first colon when the part before it is a number between 0 and 100.
- Two numbers joined by a slash, as in `85.2/97`, are kept whole as the
  label, and the last number is the support value.
- Any other text is a label. A number inside quotes is a label, and does not
  count when deciding whether the numbers of a tree are support values.

Support written elsewhere is read too. When more than one of these gives a
value for the same branch, the first in this list is used, and text after
the closing parenthesis then stays a label:

1. the `support`, `bootstrap`, `posterior` and `prob` keys, in that order,
   of a `[&key=value]` comment;
2. the `B` tag of an NHX comment;
3. a number alone in a comment after the branch length, as in `:0.1[95]`;
4. the second field of `:length:bootstrap:probability`.

## 12. Hierarchies

A hierarchy names an ordered list of fields on one axis as the levels of a
classification, such as a taxonomy.

HIERARCHY record, 24 bytes:

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 8 | name | string reference |
| 8 | 4 | axis | AXIS number |
| 12 | 4 | first_level | LEVEL number of the first level |
| 16 | 4 | n_levels | number of levels, `u32` |
| 20 | 4 | reserved | zero |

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
- Once a level is missing for an entry, all narrower levels SHOULD be missing
  for that entry.
- The same value MAY appear under different parents. An entry's position in
  the hierarchy is its whole path, not its value at one level.

Classifications in which an entry has several parents (GO terms, KEGG
pathways) are stored as a sparse bool matrix between the feature axis and an
axis of terms, or as a list field.

## 13. Attributes

An attribute is a key and a value attached to the file or to an object.

ATTR record, 24 bytes:

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 8 | key | string reference |
| 8 | 1 | owner_type | owner code (9.2), 0 to 5 |
| 9 | 1 | flags | bit 0: scalar |
| 10 | 2 | reserved | zero |
| 12 | 4 | owner | record number of the owner, or 0 for the file |
| 16 | 4 | array | ARRAY number of the value |
| 20 | 4 | reserved | zero |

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

This section is a first draft of the registry. Every key and name in it is
optional in a file, except `file_written` and `file_writer`. A writer that
writes a registered key MUST give it the type listed. A reader that finds
another type treats the attribute as one it does not know, except for
`file_written`, `file_writer` and `default`, whose rules are below.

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
  file, with its version, for example `mieco 1.2.0 (moxi-c 0.1.0)`. It MUST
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

### 15.3 Field attributes

| Key | Type | Meaning |
|---|---|---|
| `description` | string | what the field means |
| `unit` | string | unit of measurement |
| `ontology` | string | ontology or vocabulary the values come from |
| `tz` | string | time zone a datetime was recorded in (IANA name) |

Preferred field names on the sample axis follow MIxS where a term exists
(`collection_date`, `env_broad_scale`, `env_medium`, `geo_loc_name`,
`host_subject_id`). Three more are preferred here:

| Field name | Values |
|---|---|
| `sample_role` | `sample`, `negative_control`, `positive_control`, `blank`, `mock_community`, `pooled_qc` |
| `subject` | identifier of the individual or site sampled |
| `time_point` | position of the sample in a time series |

Preferred field names on feature axes: `sequence`, `ncbi_taxid`, `length`,
`formula`, `mass_to_charge`, `retention_time`, `inchikey`.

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
| `companion_of` | string | name of the matrix this one describes |
| `companion_role` | string | `imputed`, `below_detection`, `standard_error`, `confidence`, `detected` |

By convention a companion matrix has the same axes, maps and shape as the
matrix it describes. Readers do not check this.

When the samples of one matrix were run on different days, `run_date` is
left off the matrix and given as a field of the same name on the side of the
matrix that holds the samples (owner code 6 for rows, 7 for columns), next to
fields such as the run or batch. That field MUST be a date or a datetime. A
matrix MUST NOT have both the attribute and the field.

In these tables "string", "number", "date" and "datetime" mean a scalar unless
"sequence" is added; a sequence of one element is not a scalar. "String"
means the physical type string with logical type none, and "number" a
physical type from int8 to float64 with logical type none. The value of an
optional scalar key MAY be missing, which means the same as leaving the key
out; `default` is the exception and is never missing.

### 15.5 Tree and hierarchy attributes, and missing-value reasons

Trees:

| Key | Type | Meaning |
|---|---|---|
| `description` | string | what the tree shows |
| `method` | string | how the tree was built |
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
- STRINGS holds each distinct string once, with no other bytes, in order of
  first use when the tables are read in order of table id and record number.
- Apart from a generated `file_written`, nothing that varies between runs is
  written unless the caller supplies it: no other timestamps, no random
  values, no host or user names.
- A writer does not write arrays, blocks or strings that nothing refers to.

Two different implementations need not produce the same file for the same
data. The numbering of ARRAY and BLOCK records is the writer's choice, and so
are the choices this document leaves open, such as integer widths, the layout
of a matrix, its chunking, and the codec and filter of each block.

This section binds writers. A reader MUST NOT reject a file because it does
not follow it.

## 17. Versions and compatibility

- A reader MUST reject a file whose major version it does not know.
- Major version 0 is experimental: any 0.x version may break any other. A
  reader MUST reject every 0.x version it was not written for.
- From version 1.0 on, a reader MUST accept every minor version of a major
  version it knows, subject to the rules below.
- A minor version MAY add non-critical tables, fields at the end of existing
  records, and registered keys. Readers ignore what they do not know.
- A minor version MAY also define new bits in `flags` fields and new codes.
  A reader that meets a set flag bit it does not know, or an unknown code in
  `type`, `logical`, `elem_type`, `codec`, `filter`, `layout`, `role` or
  `owner_type`, MUST NOT guess. It reports the file as unsupported, which is
  different from invalid, and MAY still serve the objects that do not depend
  on the unknown one. Code 0 is never valid for `type`, `elem_type`, `role`
  or `layout`.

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
4. every string reference lies inside STRINGS;
5. every record number is `NONE` where allowed or less than the count of the
   table it refers to (`first_chunk` of a matrix without chunks, and `owner`
   of the file and the history table, refer to nothing);
6. every block's `decoded_size` matches what its array's type and `length`
   require;
7. every offset in a string, list or sparse chunk is in range and does not
   decrease;
8. every enum code, ref value, map value, column number and parent pointer
   is in range;
9. the CRC-32 of every block it decodes matches, and `decoded_size` is
   within the caller's limit;
10. references between arrays do not form a cycle, and `null_count` agrees
    with the validity bitmap.

## 19. Text form

A dataset can be written as a folder of text files and read back without
loss. The text form is for people and for programs that cannot read the
binary file; it is not a second storage format, and a program need not
support it. This section describes version 1 of the text form, which is a
draft like the rest of this document. The reference program writes it with
`moxi export --all` and reads it with `moxi create --from`.

### 19.1 Tables

Every file except a Newick tree is a table of UTF-8 text.

- Cells are separated by one tab. Lines end with LF; a reader also accepts
  CR LF.
- A cell that begins with a double quote runs to the closing one. Inside,
  tabs and line breaks are data and `""` stands for one quote.
- The first line is the header. A line `#moxi:types` directly below it gives
  the type of every column but the first, in the words of section 19.3.
- An empty cell and `NA` are missing. In a column of text, a quoted `""` is
  the empty text and a quoted `"NA"` the text NA.

### 19.2 The manifest

The folder holds `manifest.tsv`, which lists every other file. A row is a
word followed by cells of the form `key=value`, in any order. The first row
is `moxi-text` with `version=1`. Rows that begin with `#` are comments.

| Word | Keys |
|---|---|
| `moxi-text` | `version` |
| `original` | `sha256`, `file` |
| `axis` | `name`, `role` (`sample`, `feature` or `other`), `file` |
| `matrix` | `name`, `rows`, `cols`, `file`; optionally `type`, `layout` (`dense` or `sparse`), `symmetric` (`yes` or `no`), `row_map` and `col_map` (`uint32` or `uint64`), `chunk_rows` (numbers joined by `;`), `true_values` (`stored`), `row_fields` and `col_fields` (files) |
| `tree` | `axis`, `name`, `rooted` (`yes` or `no`), `file` |
| `hierarchy` | `axis`, `name`, then `level` once per level, each optionally followed by `confidence` |
| `history` | `file` |
| `attributes` | `file` |

- Axes, matrices, trees and hierarchies are listed in their order in the
  dataset.
- A `file` is a path inside the folder. A reader MUST refuse a path that
  leads out of it.
- A reader chooses whatever an optional key would have said, by the rules it
  uses for a single table, so a folder can be written by hand.
- `original` names the file the folder was made from: its `sha256`, and a
  table of the attributes that describe that file and not the data
  (`file_written`, `file_writer`, `file_author`, `derived_from`). A file made
  from the folder is a new file. It gets its own `file_written` and
  `file_writer`, lists the original's hash in `derived_from`, and does not
  take over `file_author`.

The files:

- **Axis.** The first column holds the identifiers, in order. The other
  columns are the fields. The field that gives the reasons for another
  field's missing values is a column of type `reason(FIELD)`.
- **Matrix.** The header names the entries of the column axis and the first
  column those of the row axis, in stored order; with a map, only the mapped
  entries appear. `NA` is a missing cell and `NaN` is a value. Every cell is
  written, also for a sparse matrix. `row_fields` and `col_fields` are tables
  like that of an axis, for the fields that the rows and the columns of the
  matrix own (section 9.2).
- **Tree.** Either Newick text, read by the rules of section 11.5, or a table
  with one row per node and the columns `node`, `parent`, `tip`, `length`,
  `label` and `support`. `tip` is the identifier of a tip and is empty for an
  internal node; `parent` is empty for a node with no parent. A writer uses
  Newick only when reading it back gives the same tree.
- **History.** The columns `step`, `time`, `tool` and `parameters`.
- **Attributes.** The columns `owner`, `key`, `type` and `value`. `owner` is
  empty for the file, and otherwise the kind and name of the object, as in
  `matrix/counts`. A type followed by `[]` is an attribute with several
  values, written as a list.

### 19.3 Types and values

| Type | Meaning |
|---|---|
| `string`, `bool`, `int8` to `int64`, `uint8` to `uint64`, `float32`, `float64` | the physical type |
| `date`, `datetime` | `YYYY-MM-DD` and `YYYY-MM-DDThh:mm:ssZ`, with a fraction of a second when there is one |
| `enum(a;b;c)`, `ordered(a;b;c)` | an enum with these levels in this order; `ordered` sets the ordered flag |
| `ref(AXIS)` | identifiers of entries of that axis |
| `list(TYPE)` | a list in every cell, written `[a;b;c]` |
| `reason(FIELD)` | the reasons for the missing values of that field; an enum type may follow, as in `reason(age;enum(not_collected))` |

`enum8`, `enum16`, `enum32`, `ordered8` and so on fix the width of the codes,
and `ref32` and `ref64` the width of the entry numbers.

Levels and the items of a list are separated by semicolons, and blanks around
them are dropped. After a backslash, any character stands for itself. In a
list, an empty item and `NA` are missing, `""` is the empty text and `\NA` is
the text NA. `[]` is the empty list. Booleans are `true` and `false`.
Floating-point numbers are written with enough digits to give back the same
value, and `NaN`, `Inf` and `-Inf` as those words.

### 19.4 What the text form does not hold

How blocks are compressed and filtered, the numbers of arrays and blocks,
and tables that a reader of this version does not know.

## 20. Not yet specified

- Test files and the expected reading of each.
- A media type and a `file(1)` magic entry.
