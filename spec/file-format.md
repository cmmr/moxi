# The moxi file format

Version 0.3 (draft). Files written to a 0.x version are experimental and carry no
compatibility promise.

This document says how a moxi file is laid out on disk and what every byte of it means.
It is enough to take a file apart. Two other documents go with it:

- [development.md](development.md) is for those who write a reader or a writer of their
  own: the rules that make a file valid, and what programs must do. Its sections D2 to
  D14 have the rules for the objects of sections F2 to F14 here.
- [standard-usage.md](standard-usage.md) is for those who put data into files:
  recommended names, attributes, units and ways to arrange a study.

## F1. Overview

A moxi file stores one multi-omics dataset:

- **axes**: ordered lists of identifiers. One axis holds the samples. Others hold
  features (ASVs, genes, proteins, metabolites), the subjects that samples are taken
  from, or anything else that has entries (ordination components, ontology terms,
  medications);
- **matrices**: numeric tables over two axes;
- **fields**: metadata columns attached to an axis, to one side of a matrix, or to the
  history table;
- **trees** and **hierarchies** over an axis;
- **attributes**: key-value metadata on the file and on any object in it.

**An axis is a named, ordered list of identifiers: the row names or column names of the
matrices that use it, or the row names of a table of its own.** The word is used as
BIOM, pandas and AnnData use it, for the labels along one side of a matrix, and not for
the numeric axis of a plot: an axis holds identifiers, never numbers to compute with.

**Naming a field.** The documentation of moxi writes a field of an axis as `axis.field`,
for example `samples.treatment`, and a field of the rows or columns of a matrix as
`matrix.axis.field`, for example `counts.samples.depth`: of the side of `counts` that is
over the axis `samples`. Where both sides are over one axis, as in a matrix of distances
between samples, the text says which side is meant. This is a notation for reading only:
names in a file may hold spaces and periods, so it is not a syntax that any program
parses.

The file has three layers.

1. **Blocks** are byte ranges, optionally filtered and compressed.
2. **Arrays** are typed one-dimensional sequences built from one to three blocks. All
   bulk data is held in arrays.
3. **Objects** (axes, fields, matrices, and so on) are fixed-size records that refer to
   arrays by number.

All records live in one **directory** at the end of the file.

```
+--------+---------+---------+-----+-----------+---------+
| header | block 0 | block 1 | ... | directory | trailer |
+--------+---------+---------+-----+-----------+---------+
  16 B                                            80 B
```

To take a file apart:

1. Read the header (section F3) and the last 80 bytes, the trailer (section F4). The
   trailer says where the directory is.
2. Decode the directory like any other block (section F5) and find its tables (section
   F6). Now everything has a name, a number and a place.
3. For the values of an object, look up its arrays (section F7) and decode the blocks of
   each.

## F2. Numbers, text and bitmaps

- All multi-byte integers and floats are little-endian. Floats are IEEE 754.
- `u8`, `u16`, `u32`, `u64` are unsigned integers of that many bits.
- File offsets are absolute, counted in bytes from the start of the file.
- Counting starts at zero everywhere: rows, columns, array elements, table records, axis
  entries.
- `NONE` is the `u32` value `0xFFFFFFFF`. It means "none" wherever a record or an array
  refers to a record or to a node of a tree by number.
- Bytes marked *reserved* are zero, and have no meaning.
- Text is UTF-8. It is not null-terminated, except in the NAMES table (section F6.3).
- A **bitmap** of `n` bits occupies `ceil(n / 8)` bytes. Bit `i` is bit `i mod 8` of
  byte `i / 8`, counting the least significant bit as bit 0.
- Where a table of this document gives *flags* and names some bits, the others are zero.

## F3. Header

The file starts with 16 bytes.

| Offset | Size | Field | Value |
|---|---|---|---|
| 0 | 9 | magic | `89 4D 4F 58 49 0D 0A 1A 0A` |
| 9 | 1 | major | format major version, `u8` |
| 10 | 1 | minor | format minor version, `u8` |
| 11 | 5 | reserved | zero |

The magic bytes are `\x89MOXI\r\n\x1a\n`. As in PNG, the high bit, the CR-LF pair and
the lone LF expose a transfer that stripped a bit or rewrote line endings.

## F4. Trailer

The file ends with 80 bytes.

| Offset | Size | Field | Value |
|---|---|---|---|
| 0 | 32 | directory | block descriptor (section F5.1) of the directory |
| 32 | 8 | file_size | total length of the file in bytes, `u64` |
| 40 | 8 | end magic | `89 4D 4F 58 49 45 4E 44` (`\x89MOXIEND`) |
| 48 | 32 | sha256 | SHA-256 digest of all bytes before this field (section F4.1) |

### F4.1 The file hash

The last 32 bytes of a file are the SHA-256 digest (FIPS 180-4) of all the bytes before
them, unchanged and in the order the standard gives them. The digest identifies the file
and lets a reader verify it.

In text, the hash is written as 64 hexadecimal digits in lower case, the bytes in order,
with no separators. That is the form tools such as `sha256sum` print, so general tools
can check a file. The first command below computes the hash and the second prints the
stored one:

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

The hash is not the digest of the complete file, which also covers the hash itself:
`sha256sum FILE` prints something else.

## F5. Blocks

A block is a contiguous range of bytes in the file. Blocks carry no framing of their
own; a block descriptor says where the block is and how to decode it. Blocks begin at
multiples of 8, with zero bytes in the gaps.

### F5.1 Block descriptor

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

`crc32` is the CRC-32 used by zlib and PNG (reflected polynomial `0xEDB88320`, initial
value and final XOR `0xFFFFFFFF`).

A block with `decoded_size` 0 is empty and occupies no bytes, wherever its `offset`
points.

### F5.2 Codecs and filters

A writer applies the filter, then the codec. A reader checks the CRC, undoes the codec,
then undoes the filter.

**No codec.** Codec 0 stores the filtered bytes as they are.

**zstd.** The stored bytes are exactly one Zstandard frame (RFC 8878).

**Shuffle.** For `n` items of `s` bytes each, where `s` is `item_size`, byte `j` of item
`i` moves from position `i * s + j` to position `j * n + i`. The output has the same
length.

**Delta then shuffle.** Each item is read as an unsigned little-endian integer of `s`
bytes. Item 0 is kept. Every later item is replaced by its difference from the item
before it, modulo `2^(8 * s)`. The result is then shuffled.

## F6. Directory

The directory is one block, described by the trailer. It is the last block in the file
and is followed only by padding and the trailer. It is not listed in the BLOCK table;
every other block is. Once decoded, it is a set of tables.

### F6.1 Directory header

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

Go from record to record by `record_size`: a later version can add fields at the end of
a record.

### F6.2 Tables

| Id | Table | Record size | Section |
|---|---|---|---|
| 1 | NAMES | 1 | F6.3 |
| 2 | BLOCK | 32 | F5.1 |
| 3 | ARRAY | 40 | F7 |
| 4 | AXIS | 16 | F8 |
| 5 | FIELD | 16 | F9 |
| 6 | MATRIX | 56 | F10 |
| 7 | CHUNK | 32 | F10.3 |
| 8 | TREE | 32 | F11 |
| 9 | HIERARCHY | 16 | F12 |
| 10 | LEVEL | 8 | F12 |
| 11 | ATTR | 16 | F13 |

All eleven are there, with a count of zero when empty. A record's number is its position
in its table.

### F6.3 Names

NAMES is text: the names of all objects and the keys of all attributes, each followed by
one zero byte. It has one name for each record of these tables, in this order:

AXIS, FIELD, MATRIX, TREE, HIERARCHY, ATTR

and within a table in the order of the records. The first name is that of axis 0; the
last is the key of the last attribute. Records do not refer to their names; the position
says which is whose. A name that several records share is stored for each of them.

Only names and keys are stored here. Identifiers and metadata values are stored in
arrays.

## F7. Arrays

An array is a typed sequence of `length` elements, any of which may be missing. The
in-memory form of every array type is the Apache Arrow layout for the Arrow type named
below, so decoded buffers can be handed to Arrow consumers unchanged.

### F7.1 ARRAY record

40 bytes.

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 1 | type | physical type (F7.2) |
| 1 | 1 | logical | logical type (F7.4) |
| 2 | 2 | flags | bit 0: ordered (enum only) |
| 4 | 4 | validity_block | BLOCK number or `NONE` |
| 8 | 4 | data_block | BLOCK number |
| 12 | 4 | extra_block | BLOCK number or `NONE` |
| 16 | 4 | child_array | ARRAY number or `NONE` |
| 20 | 4 | logical_param | depends on `logical` |
| 24 | 8 | length | number of elements, `u64` |
| 32 | 8 | null_count | number of missing elements, `u64` |

### F7.2 Physical types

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

Signed integers are two's complement. A dash stands for `NONE`.

**string.** Element `i` is the bytes of `extra_block` from `offsets[i]` up to but not
including `offsets[i + 1]`.

**list.** Element `i` is the elements of `child_array` from `offsets[i]` up to but not
including `offsets[i + 1]`. The child is an array of any type but list: there are no
lists of lists. It may have a logical type.

There is one string type and one list type. Offsets are always 64-bit, so there are no
size limits and no "large" variants to handle.

### F7.3 Missing values

When `validity_block` is not `NONE` it is a bitmap of `length` bits in which a set bit
marks a present element and a clear bit marks a missing one. When it is `NONE`, nothing
is missing; only the values of a sparse matrix tell their missing cells in another way
(section F10.2).

A floating-point NaN is a value, not a missing element. Its sign and payload carry no
meaning. A missing list or string is not an empty one.

### F7.4 Logical types

A logical type says how to read a physical type.

| Code | Logical type | Physical types | Meaning |
|---|---|---|---|
| 0 | none | any | the physical type as is |
| 1 | enum | uint8, uint16, uint32 | codes into a set of levels |
| 2 | date | int32 | days since 1970-01-01 |
| 3 | datetime | int64 | microseconds since 1970-01-01T00:00:00Z, no leap seconds |
| 4 | ref | uint32 | entry numbers of an axis |

**enum.** `child_array` is a string array holding the levels in order. Flag bit 0 marks
the levels as ordered. This is the only case in which a non-list array has a child.

**date, datetime.** Both are signed: a negative value is a moment before 1970. A date
covers about 5.8 million years either side of 1970, and a datetime about 292,000 years.

**ref.** `logical_param` is the AXIS number the values point into, which may be the axis
the field itself belongs to.

An array thus has at most two others below it: a list of enums has the codes as its
child, and those have the levels as theirs.

## F8. Axes

### F8.1 AXIS record

16 bytes. The name of the axis is in NAMES (section F6.3).

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 1 | flags | bit 0: feature |
| 1 | 3 | reserved | zero |
| 4 | 4 | ids_array | ARRAY number |
| 8 | 8 | length | number of entries, `u64` |

- `ids_array` is a string array of `length` identifiers. The order of entries is
  significant and is preserved.
- AXIS record 0 is the **sample axis**, and its name is `samples`. Every file has it.
- The feature flag says that the entries of the axis are features: what is measured in
  samples, such as taxa, genes or metabolites. It is clear on an axis of anything else:
  the samples, the subjects that samples are taken from, ordination components, tests,
  ontology terms, what is recorded of subjects, such as medications, and the things that
  other tables name, such as drugs or diagnoses.
- An axis need not index a matrix: it can be a table by itself, of its identifiers and
  fields.

## F9. Fields

A field is a named metadata column.

### F9.1 FIELD record

16 bytes. The name of the field is in NAMES (section F6.3).

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 1 | owner_type | owner code (F9.2) |
| 1 | 3 | reserved | zero |
| 4 | 4 | owner | record number of the owner, or 0 |
| 8 | 4 | array | ARRAY number of the values |
| 12 | 4 | reason_array | ARRAY number or `NONE` |

### F9.2 Owner codes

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

### F9.3 Fields as tables

The fields of one owner form a table. They follow each other in the FIELD table, and
their order there is the column order. Element `i` of a field belongs to entry `i` of
its axis.

Fields with owner code 6 or 7 hold metadata that belongs to one matrix only, such as
sequencing run, batch, read depth or injection order. Element `i` describes row or
column `i` of that matrix.

### F9.4 Reasons for missing values

`reason_array`, when present, is an enum array of the same length as the field. Where
the field's value is missing, the reason can be present and says why.

## F10. Matrices

### F10.1 MATRIX record

56 bytes. The name of the matrix is in NAMES (section F6.3).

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

- Rows are the major dimension: data is stored row by row. For a matrix of samples by
  features, `row_axis` is the sample axis (0). Any pair of axes is allowed, including
  the same axis twice.
- `row_map`, when present, is a uint32 array of `n_rows` elements. Element `i` is the
  entry of `row_axis` that row `i` describes. When it is `NONE`, row `i` is entry `i`.
  `col_map` works the same way for columns.
- An axis entry that a map leaves out has no data in this matrix. That is different from
  a row of zeros.
- `n_stored` is the number of stored entries. For dense it is `n_rows * n_cols`, or
  `n_rows * (n_rows + 1) / 2` with the symmetric flag. For sparse it is the number of
  explicit entries.
- The sparse flag gives the layout, the implicit-missing flag says what a cell is that a
  sparse matrix does not store, and the symmetric flag means that only the lower
  triangle is stored (section F10.2).

### F10.2 Layouts

A matrix is stored in one of three ways: dense, sparse without its zeros, or sparse
without its missing cells. The choice is the writer's, and it says nothing about the
data. A matrix is its values and which of its cells are missing, and both read the same
whichever way it is stored.

**Dense** (sparse flag clear). Every cell is stored. Cell (`r`, `c`) is element
`r * n_cols + c` of the matrix. Missing cells are marked in the validity bitmap of
`values_array` (section F7.3).

**Sparse** (sparse flag set). Only some cells are stored, row by row, as column numbers
and values. A cell that is not stored has the **implicit value** of the matrix, except
for the mirrored cells of a symmetric matrix (below). The implicit value is zero or
missing, as the implicit-missing flag says, and nothing else.

A sparse matrix has no validity bitmap. Which cells are missing follows from what is
stored:

| | Implicit zero (flag clear) | Implicit missing (flag set) |
|---|---|---|
| a cell that is not stored | is zero | is **missing** |
| a cell that is stored as zero | is **missing** | is zero |
| a cell that is stored as anything else | has that value | has that value |

A row holding `0, 5, missing, 0, 2` is stored with implicit zero as column numbers
`1, 2, 4` and values `5, 0, 2`, and with implicit missing as column numbers `0, 1, 3, 4`
and values `0, 5, 0, 2`.

*Zero* means here that all bytes of the element are zero, or for bool that its bit is
clear. For a floating-point type that is `+0.0` only. A negative zero is a value like
any other: it is stored, it is present, and it keeps its sign. So is a NaN.

**Symmetric flag.** With either layout, the flag restricts storage to the cells whose
column number is at most their row number: the lower triangle with the diagonal. Cell
(`r`, `c`) with `c` > `r` is not stored anywhere and has the value of cell (`c`, `r`),
including when that one is missing.

- Dense and symmetric: row `r` stores cells (`r`, 0) through (`r`, `r`), so it has
  `r + 1` values.
- Sparse and symmetric: an entry below the diagonal stands for both itself and its
  mirror. A cell of the lower triangle that is not stored has the implicit value, and so
  has its mirror. The diagonal is no exception: a cell (`r`, `r`) that is not stored is
  zero or missing like any other. A distance matrix with implicit missing therefore
  stores the zeros of its diagonal.

### F10.3 Chunks

A matrix is stored as `n_chunks` consecutive CHUNK records starting at `first_chunk`.
Each chunk holds a run of whole rows, and each begins where the one before it ended.

CHUNK record, 32 bytes:

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 8 | row_start | first row in the chunk, `u64` |
| 8 | 8 | row_count | number of rows in the chunk, `u64` |
| 16 | 4 | values_array | ARRAY number or `NONE` |
| 20 | 4 | indices_array | ARRAY number or `NONE` |
| 24 | 4 | offsets_array | ARRAY number or `NONE` |
| 28 | 4 | reserved | zero |

`values_array` has the physical type `elem_type`, `indices_array` is uint32 and
`offsets_array` uint64.

| Layout | values_array | indices_array | offsets_array |
|---|---|---|---|
| dense | `row_count * n_cols` values | `NONE` | `NONE` |
| dense, symmetric | the `r + 1` values of each row `r` in the chunk, in row order | `NONE` | `NONE` |
| sparse | one value per stored entry | one column number per stored entry | `row_count + 1` offsets |

In a sparse chunk, row `row_start + i` owns entries `offsets[i]` up to but not including
`offsets[i + 1]`.

When `elem_type` is bool, `values_array` of a sparse chunk can be `NONE`, which means
every stored entry is true. This is the compact form for membership matrices.

## F11. Trees

A tree arranges the entries of one axis as tips. It is stored as one parent pointer per
node.

### F11.1 TREE record

32 bytes. The name of the tree is in NAMES (section F6.3).

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 4 | axis | AXIS number |
| 4 | 4 | flags | bit 0: rooted |
| 8 | 8 | n_nodes | tips plus internal nodes, `u64` |
| 16 | 4 | parent_array | ARRAY number |
| 20 | 4 | length_array | ARRAY number or `NONE` |
| 24 | 4 | label_array | ARRAY number or `NONE` |
| 28 | 4 | support_array | ARRAY number or `NONE` |

### F11.2 Nodes

Let `n` be the axis `length` and `m` = `n_nodes - n` the number of internal nodes.

- Nodes 0 to `n - 1` are the tips. Tip `i` is axis entry `i`. Tips have no stored
  labels.
- Nodes `n` to `n_nodes - 1` are the internal nodes.
- `parent_array` is a uint32 array of `n_nodes` elements. `parent[i]` is the parent of
  node `i`, or `NONE`, which means "no parent". A parent has a larger number than its
  child, so one pass over the nodes in order visits children first.
- When `m` > 0, the last node is the root. When `m` is 0, no entry is in the tree and
  there is no root.
- A tip with no parent is an axis entry that is not in the tree.
- When the rooted flag is clear, the tree is unrooted and the root node is only a
  storage anchor.

### F11.3 Node data

- `length_array`: float64, `n_nodes` elements. Element `i` is the length of the branch
  above node `i`. For the root it is the root edge.
- `label_array`: string, `m` elements. Element `j` labels internal node `n + j`.
- `support_array`: float64, `m` elements. Element `j` is the support value of internal
  node `n + j`.

Elements of all three can be missing. The same structure stores a dendrogram over the
sample axis.

The format stores a tree and not the text that it came from. How the reference program
turns Newick text into a tree is described in [its
documentation](../c/cli/docs/newick.md).

### F11.4 Support values

A support value belongs to a branch, not to a node. Element `j` of `support_array` is
the support of the branch above internal node `n + j`, the one that leads to its parent.
The root has no branch above it.

## F12. Hierarchies

A hierarchy names an ordered list of fields on one axis as the levels of a
classification, such as a taxonomy.

HIERARCHY record, 16 bytes. The name is in NAMES (section F6.3).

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

- A hierarchy's levels are `n_levels` consecutive LEVEL records, ordered from the
  broadest level to the narrowest.
- `confidence_field`, when present, is a numeric field on the same axis that gives the
  confidence of each entry's assignment at that level.
- An entry that is not assigned at a level has a missing value there. An entry's
  position in the hierarchy is its whole path, not its value at one level.

## F13. Attributes

An attribute is a key and a value attached to the file or to an object.

ATTR record, 16 bytes. The key is in NAMES (section F6.3).

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 1 | owner_type | owner code (F9.2), 0 to 5 |
| 1 | 1 | flags | bit 0: scalar |
| 2 | 2 | reserved | zero |
| 4 | 4 | owner | record number of the owner, or 0 for the file |
| 8 | 4 | array | ARRAY number of the value |
| 12 | 4 | reserved | zero |

The value is an array of any type. With the scalar flag set, the array has one element,
and the value is that element. Without it, the value is the whole sequence, of any
length. A missing value is a missing element of the array.

Every file has the attributes `file_written` and `file_writer`
([D15.1](development.md#d151-file_written-and-file_writer)). What other keys mean is in
[U2](standard-usage.md#u2-attributes).

## F14. History

The history table records how the data was produced. It is the set of fields with owner
code 8. Each row is one processing step, oldest first. The columns that the format
registers are in [U3.6](standard-usage.md#u36-columns-of-the-history), and the rule for
their types in [D14](development.md#d14-history).
