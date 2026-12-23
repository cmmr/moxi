# Issues found in spec/moxi-format.md (0.1 draft)

Found while writing `moxiref.py` from the specification alone. Each entry gives
the section, the problem, what `moxiref.py` does, and a suggested wording.

- **Part A**: two careful implementers could disagree about whether a file is
  valid or what it means, or the text contradicts itself.
- **Part B**: a case or a rule is missing, but the likely readings are close.
- **Part C**: small gaps and clarifications.

Summary of part A:

| # | Section | Problem |
|---|---|---|
| 1 | 3, 17 | Is a 0.2 file accepted by a 0.1 reader? Two rules disagree |
| 2 | 18, 2, 16 | "Valid when every MUST holds" does not say which rules a reader enforces |
| 3 | 7.3, 10.2 | Non-zero bytes under a missing element: error or ignored? |
| 4 | 7.3, 10.2, 11.3 | Is negative zero a zero? |
| 5 | 7.4, 7.3 | Enum with no levels: the filler code 0 breaks "every code" |
| 6 | 16 | The order of ARRAY, BLOCK, CHUNK and LEVEL records is undefined |
| 7 | 16 | One dataset has many encodings; no rule picks one |
| 8 | 4, 6, 16 | The trailer's position after the directory is not defined |
| 9 | 5.1, 16 | Position and use of zero-length blocks |
| 10 | 10.1, 18 | `first_chunk` of a matrix without chunks |
| 11 | 10, 11 | Logical type of maps, parents, indices, values and labels |
| 12 | 13, 15 | Which keys are registered for which owner, and what a reader does with others |
| 13 | 17 | Ignoring unknown flag bits can silently change the data |
| 14 | 12 | The placeholder and rank-prefix rules cannot be checked |

## Part A

### 1. Sections 3, 4 and 17: minor versions of major version 0

"A reader MUST accept a file with a known major version and a higher minor
version than it knows" and "any 0.x version may break any other" cannot both
be followed by a 0.1 reader that is given a 0.2 file. The first is "subject to
the rules below", and the second is one of the rules below, so the second
probably wins, but another reader will accept the file. The behaviour for a
*lower* minor version (0.0) is not stated either.

*Chosen:* only version 0.1 is accepted. Anything else is "unsupported".

*Suggested:* "While the major version is 0, a reader MUST reject any minor
version it was not written for. From version 1.0 on, a reader MUST accept
every minor version of a major version it knows."

### 2. Section 18 (with 2, 6.1, 10.2 and 16): what makes a file invalid

"A file is valid when every MUST in this document holds" has three problems.

- Many constraints are plain statements, not MUSTs: "Entries are sorted by
  `id`", "The FIELD table is sorted", "The ATTR table is sorted",
  "`offsets[0]` is 0" (10.3, whereas 7.2 says MUST), "`logical_param` is
  zero", "A block with `decoded_size` 0 has `stored_size` 0", "Together the
  chunks cover rows 0 to `n_rows - 1` exactly once", "`owner` = 0",
  "`reason_array` ... is an enum array", "`confidence_field` ... is a numeric
  field", the value of `n_stored`.
- Reserved bytes MUST be zero and MUST be ignored by readers, so a file with a
  non-zero reserved byte is invalid by section 18, yet no reader may say so.
- Section 16 is a MUST on writers. Read literally, a file whose blocks are not
  in BLOCK order, or whose STRINGS table has an unused byte, is invalid.

*Chosen:* every plain statement about the bytes is enforced as a MUST. Non-zero
reserved bytes give a warning. Section 16 is checked only by
`check --canonical`.

*Suggested:* say in section 2 that statements of fact about the content of a
file have the force of MUST. In section 18: "Section 16 binds writers; a reader
MUST NOT reject a file because it is not in canonical form. Non-zero reserved
bytes do not make a file invalid."

### 3. Sections 7.3 and 10.2: bytes under a missing element

7.3: "Under a missing element the data MUST be zero". 10.2: the slot of a
missing cell holds "zero filler that readers ignore". One reader rejects a
non-zero filler, as 7.3 with section 18 asks; another ignores it, as 10.2 says.

*Chosen:* rejected in every array, `values_array` included.

*Suggested:* in 10.2, replace "the bytes in that slot are zero filler that
readers ignore" with "the bytes in that slot are zero, as section 7.3
requires".

### 4. Sections 7.3, 10.2 and 11.3: negative zero

- 10.2: "Every stored entry MUST be either a non-zero value or a missing
  value." A float `-0.0` compares equal to zero but its bytes are not zero. A
  reader that tests `v == 0` rejects it and one that tests the bytes accepts it.
- 7.3: data under a missing element MUST be "a zero number". Is `-0.0` one?
- 11.3: the length above a tip with no parent MUST be "zero".

*Chosen:* 10.2 and 11.3 compare as numbers, so `-0.0` is a zero cell and may
not be stored in a sparse matrix. 7.3 compares bytes, so `-0.0` is not allowed
as filler.

*Suggested:* in 10.2, "Zero is tested by numeric comparison: negative zero is a
zero cell, and its sign is lost in a sparse matrix. NaN is a non-zero value."
In 7.3, "all bytes of the element MUST be zero".

### 5. Section 7.4: enum codes under missing elements

"Every code MUST be less than the number of levels." Under a missing element
the code is 0 (7.3). An enum whose elements are all missing and which has no
levels, such as an all-`NA` factor or a `reason_array` that is never used, then
breaks the rule, because 0 is not less than 0. The next paragraph is careful to
say "every *present* value" for ref.

*Chosen:* only present elements are checked.

*Suggested:* "Every present code MUST be less than the number of levels."

### 6. Section 16: the order of records is not defined

"The same tables, records and array contents, in the same order" depends on an
order that is given only for FIELD and ATTR (and, inside one matrix or
hierarchy, for CHUNK and LEVEL). Nothing says in which order a writer numbers
ARRAY and BLOCK records, whether a child array comes before or after its
parent, whether the validity block comes before the data block, or how the
chunk runs of several matrices follow each other. Two correct writers therefore
give the same dataset different directories, and the block rule of section 16
then gives them different file layouts.

*Chosen:* arrays are numbered in the order in which the tables refer to them,
reading AXIS, FIELD, MATRIX, TREE, HIERARCHY and ATTR in turn and the fields of
a record in this order:

- AXIS: ids;
- FIELD: values, reason;
- MATRIX: row_map, col_map, then for each chunk values, indices, offsets;
- TREE: parent, length, label, support;
- ATTR: value.

A child is numbered directly after its parent. The blocks of an array are
numbered validity, data, extra, before those of its child. Chunks follow the
order of the matrices, and levels the order of the hierarchies.

*Suggested:* adopt that list or another one, or say plainly that determinism is
promised only for one implementation and that numbering is free.

### 7. Section 16: one dataset has many valid encodings

Even with a fixed order, these choices are free, so "the same input" does not
lead to "the same decoded content" in two implementations:

- a validity block that is present although nothing is missing (`null_count`
  0), or `NONE`;
- two arrays that share a block, two records that share an array, or copies;
- uint32 or uint64 for `row_map`, `parent_array` and ref arrays;
- uint8, uint16 or uint32 for enum codes;
- `row_map` `NONE`, or an identity map;
- a sparse bool chunk with `values_array` `NONE`, or with all values true;
- `label_array` or `reason_array` `NONE`, or all missing;
- int8 or uint8 for a matrix whose values are all between 0 and 127: "the
  narrowest integer `elem_type`" has two answers (also int16 and uint16, and so
  on);
- codec, filter and `item_size` of each block, and whether `STRINGS` may hold
  overlapping strings.

*Chosen:* the validity block is `NONE` when nothing is missing, and nothing is
shared. The other choices are part of the model, except codec and filter.

*Suggested:* add to section 16: "`validity_block` is `NONE` when `null_count`
is 0. No two arrays share a block and no two references share an array. Unsigned
types are preferred over signed ones of the same width." Reword the opening to
"One implementation MUST produce the same ... for the same input" if the rest
stays free.

### 8. Sections 4, 5.1, 6 and 16: the end of the file

Section 6 says the directory "is followed only by padding and the trailer".
How much padding is not stated: the gap rule of 5.1 is about gaps *between
blocks*, and section 16 places blocks only. If the directory's stored size is
13 modulo 8, one writer puts the trailer directly behind it and another at the
next multiple of 8. Section 16 does not say that the directory itself follows
its placement rule either, since the directory is not in the BLOCK table.

*Chosen:* the writer aligns the directory and the trailer to 8 bytes. The
reader accepts 0 to 7 zero bytes before the trailer, aligned or not;
`check --canonical` requires alignment.

*Suggested:* in section 4, "The trailer starts at the first multiple of 8 at or
after the end of the directory, so the file length is a multiple of 8. Padding
bytes are zero." In 5.1, count the header and the trailer as neighbours in the
gap rule. In 16, "The directory follows the last block by the same rule."

### 9. Sections 5.1, 7.2 and 16: zero-length blocks

An empty bool array, an array of empty strings and a sparse chunk with no
entries all need a zero-length block, because `data_block` has no `NONE`.

- Its `offset` "MUST be a multiple of 8" but is otherwise open. Offset 0 does
  not overlap the header, yet section 18 wants every block "between the header
  and the trailer".
- Section 16: "each at the first multiple of 8 after the block before it". Read
  strictly, "after" an empty block at offset 40 is 48. Read as "at or after the
  end", it is 40.
- Is an empty block allowed inside the range of another block, or at the offset
  of the directory, which is "the last block in the file"?
- The CRC of no bytes (0) and `item_size` (1, by the filter rule) are not
  stated.
- The base rule that `data_block` is required even when it is empty is not
  stated. Arrow permits a null buffer there, so implementers may write `NONE`.

*Chosen:* the offset must lie from 16 up to the directory's offset and not
inside another block. The writer uses the next multiple of 8 at or after the end
of the block before, so an empty block and its successor have the same offset.
`NONE` is rejected.

*Suggested:* "An empty block has an `offset` like any other: the first multiple
of 8 at or after the end of the block before it. The next block may have the
same offset. Its `item_size` is 1 and its `crc32` is 0. `data_block` is never
`NONE`, nor is `extra_block` for strings, even when the block is empty."

### 10. Sections 10.1, 10.3 and 18: matrices without rows

A matrix with no rows has no chunks, but `first_chunk` is still a CHUNK number,
with no `NONE` allowed. When the CHUNK table is empty, no number is valid, so a
reader that applies item 5 of section 18 mechanically rejects every such file.
Writers will put 0, `NONE` or the running count there.

*Chosen:* the reader ignores `first_chunk` when `n_chunks` is 0. The writer
stores 0.

*Suggested:* "When `n_chunks` is 0, `first_chunk` MUST be 0 and does not refer
to a record." In section 18, exempt this case and `owner` of the file and of the
history table.

### 11. Sections 10.1, 10.3, 11.2, 11.3 and 7.4: logical types of structural arrays

The logical type is fixed ("none") only for `ids_array` and `values_array`.
For `row_map`, `col_map`, `indices_array`, `offsets_array`, `parent_array`,
`length_array`, `label_array`, `support_array` and the levels of an enum, only
the physical type is given. A map is by definition a list of entry numbers of an
axis, so a writer may well mark it as `ref`, and the text allows that. A
`label_array` that is "string" cannot be an enum, but some may read it so.

*Chosen:* all of them must have logical type none.

*Suggested:* in section 7.4: "Arrays that other sections describe only by a
physical type have logical type none. Only the values of fields and attributes,
the children of lists, and `reason_array` may have another logical type."

### 12. Sections 13, 15 and 17: registered keys

- "Registered key from section 15" does not say registered *for that owner*.
  Is `unit` allowed on the file, or `title` on an axis?
- Section 15 has no table for trees, so by a strict reading a tree cannot have
  even a `description`. Hierarchies have no `description` either.
- "Unprefixed keys that are not registered are reserved" does not say what a
  reader does with one. Rejecting it breaks section 17 ("a minor version MAY add
  ... registered keys. Readers ignore what they do not know").
- The Type columns: is a file with an integer `title`, or a two-element
  `license`, invalid? "Everything in it is optional" may mean only that keys can
  be left out. "string, sequence" does not say whether one creator may be
  written with the scalar flag. For all other keys, a non-scalar array of length
  1 is a different value from a scalar.
- "number" is not defined (any integer or float type?).

*Chosen:* a key counts as registered only for the owner whose table lists it.
Reader and writer reject other unprefixed keys. That is safe because only
version 0.1 is accepted. Types and the scalar flag give warnings only.

*Suggested:* state each point; add a table for trees with `description`,
`source` and `method`, and `description` for hierarchies; "A writer MUST NOT
write an unregistered unprefixed key. A reader MUST accept one and report it as
unknown. A registered key MUST have the type given here."

### 13. Section 17: unknown flag bits are ignored

"A minor version MAY add ... bits in `flags` fields. Readers ignore what they do
not know." The existing symmetric flag shows the danger: a reader that did not
know it would return wrong matrices without any error. Tables have a critical
bit for this purpose, but records do not. The same holds for new fields at the
end of a record.

*Chosen:* unknown flag bits are ignored, as written, without a warning.

*Suggested:* split each `flags` field, for example "bits 0 to 7 are critical: a
reader that meets an unknown one that is set MUST report the object as
unsupported; bits 8 to 15 may be ignored".

### 14. Section 12: rules on hierarchy values

"Writers MUST NOT store placeholder text such as `unclassified` or an empty
string, and MUST NOT add rank prefixes such as `g__`." By section 18 a file that
does so is invalid, but no reader can decide what is a placeholder: the list is
open, and a real name may look like one. It is also unclear whether an unused
enum level that is empty matters, and whether a converter that is given `g__`
values must strip them.

*Chosen:* a hierarchy field with a *present* empty string is rejected. Nothing
else is checked.

*Suggested:* "A present value MUST NOT be an empty string. Writers SHOULD turn
placeholder text and rank prefixes into missing values and bare names; readers
do not check this."

## Part B

### 15. Sections 6.1 and 6.3: `record_size`

- STRINGS has record size 1, and "a reader steps through a table by
  `record_size`". With record size 2 a string would be scattered over every
  second byte, or the offset would count bytes; neither makes sense.
- Nothing requires a grown `record_size` to be a multiple of 8, so later
  records may be misaligned even though tables start at multiples of 8.
- It is not stated that `record_size` is checked when `count` is 0.

*Chosen:* STRINGS must have record size 1. Other sizes only have to be large
enough, also for empty tables.

*Suggested:* "The record size of STRINGS is always 1. All other record sizes are
multiples of 8. `record_size` is meaningful even when `count` is 0."

### 16. Section 6.1: layout inside the directory

Not stated: whether a table may overlap the table entries, where an empty table
"starts", in which order the tables lie, whether gaps between tables must be
zero or short, whether bytes may follow the last table, and whether the last
table is padded to 8 bytes.

*Chosen:* the reader rejects overlap with the table entries, asks of an empty
table only that its offset is a multiple of 8 and not beyond the end, and
ignores gaps and trailing bytes. The writer stores the tables in id order, each
at the next multiple of 8, and pads the last one.

*Suggested:* "Tables are stored in the order of their entries, the first
directly after the entries and each at the first multiple of 8 at or after the
end of the one before. Padding is zero, and the decoded size of the directory is
a multiple of 8."

### 17. Section 5.2: Zstandard frames

- "Need a window larger than `2^27`": with the Single_Segment flag, RFC 8878
  sets the window size to the content size, so any single-segment frame of more
  than 128 MiB breaks the rule even though one-shot decoders read it.
- "Exactly one Zstandard frame" should exclude skippable frames by name: RFC
  8878 calls them a kind of frame, and libraries skip them silently.
- "MUST NOT use a dictionary" can be checked only through a non-zero
  Dictionary_ID.
- Whether a frame whose recorded content size differs from `decoded_size` is
  invalid follows only indirectly.

*Chosen:* window size as RFC 8878 defines it, single-segment frames included.
The frame is walked block by block, and it must fill `stored_size` exactly.

*Suggested:* "Window_Size as defined in RFC 8878, section 3.1.1.1.2, MUST NOT
exceed `2^27`. Skippable frames are not allowed. Dictionary_ID MUST be absent or
zero."

### 18. Section 5.1: filter and `item_size`

`item_size` is not tied to the array type, so shuffling an int32 array with
item size 8, or text with item size 2, is legal when the sizes divide. Filter 1
with `item_size` 1 does nothing, but is legal. A block that two arrays of
different widths share can match only one of them. Readers must therefore take
`item_size` from the descriptor and never from the array type.

*Chosen:* any legal descriptor is accepted. The writer uses the width of the
element (8 for offsets), and no filter for bitmaps, text, one-byte types and the
directory.

*Suggested:* "`item_size` need not match the array type. Writers SHOULD use the
element width: 8 for string and list offsets."

### 19. Sections 6.1, 17 and 18: unsupported objects

- "MUST report that object as unsupported and MAY still serve the rest": if an
  axis has an unknown role, what happens to the matrices, fields and trees on
  it, and to the rule that only axis 0 has role 1? If an array has an unknown
  type, its blocks cannot be checked against item 6 of section 18.
- Unknown codes and forbidden ones are not distinguished. FIELD `owner_type` 0
  and ATTR `owner_type` 6 are known but not allowed; `role` 0 and `type` 0 are
  neither known nor plausible.
- Section 17 lists `type` but not `elem_type`.

*Chosen:* the whole file is refused with a separate error class for unknown
codes. Known codes in the wrong place are plain errors.

*Suggested:* "An object that refers to an unsupported object is itself
unsupported. Code 0 is never valid for `type`, `role` or `layout`."

### 20. Sections 8.1, 9.3, 10.1, 11.1, 12: names

- "Unique within the file" for axes and matrices: unique among all names, or
  among names of the same kind? Can a matrix and an axis both be called `asv`?
- Only identifiers are "compared byte for byte". For names, enum levels and
  keys the comparison is not stated, and NFC is only a SHOULD, so two field
  names that look the same can differ in bytes.

*Chosen:* unique within one table (and owner or axis); bytes are compared.

*Suggested:* "Names are compared byte for byte. Axis names are unique among
axes, and matrix names among matrices; the two may coincide."

### 21. Section 2: does the rule for text cover array elements?

"Text ... MUST NOT contain the byte `0x00`" stands in the conventions, while 7.2
repeats only the UTF-8 rule for string elements. A C implementer needs to know
that identifiers and metadata values cannot contain a zero byte, and a writer
must reject such input.

*Chosen:* the rule covers names, keys and every string array element.

*Suggested:* in 7.2, "Each element is text in the sense of section 2."

### 22. Section 7.1: records that nothing refers to, and shared arrays

Not stated: whether arrays, blocks, chunks, levels or bytes of STRINGS may exist
that nothing refers to; whether two chunks, fields or matrices may share an
array or a chunk run (only blocks are mentioned); and whether such arrays must
be valid.

*Chosen:* all of it is accepted. Unused arrays and blocks are still decoded and
checked. Unused chunks and levels are not, since they have no meaning alone.

*Suggested:* "Several records MAY refer to the same array. A writer MUST NOT
write arrays, blocks, chunks, levels or strings that nothing refers to; a reader
ignores them."

### 23. Section 7.2: nesting depth

"The child may be of any type, including list" has no limit, so a hostile file
with a few megabytes of ARRAY records can overflow the stack of a recursive
reader.

*Chosen:* more than 100 levels are rejected, which is stricter than the text.

*Suggested:* "Lists MUST NOT be nested more than 8 deep" (or 16 or 64), which
every reader must then support.

### 24. Section 7.1: flags and `logical_param` without a meaning

"Bit 0: ordered (enum only)" and "`logical_param` depends on `logical`": what if
the bit is set on another type, or the parameter is not zero with logical type
none? For enum, date and datetime the parameter "is zero".

*Chosen:* a warning in both cases, an error for enum, date and datetime.

*Suggested:* "Flag bit 0 and `logical_param` are zero whenever this section
gives them no meaning, and readers ignore them there."

### 25. Section 10.2: narrowing and layout

- "Whole number in range" does not say which range: that of the integer types,
  or the range in which a float holds every whole number exactly. Whether
  missing cells and NaN stop the conversion is not stated (a NaN must), and
  converting `-0.0` to 0 loses its sign.
- The rule conflicts in spirit with 7.5: "A writer stores floating-point data at
  the width its caller supplied."
- The size formula takes 4 bytes per column number, but uint64 indices take 8,
  and `n_dense * elem_size` counts one byte per bool although a dense bool
  matrix takes one bit. This makes the rule choose sparse too often for bool.
  If `values_array` is `NONE`, a sparse bool entry has no value byte.

*Chosen:* the writer stores the type and layout given in the model.
`make_matrix()` applies the size formula as written and never changes the type.

*Suggested:* "... when every present value is a whole number between `-2^53` and
`2^53` and none is negative zero." Give bool its own formula, or say that the
formula is deliberately rough.

### 26. Section 10.3: width of `indices_array`

"A uint32 array, or uint64 when `n_cols` exceeds `2^32`": is uint64 *allowed*
or *required* then, and is it forbidden for fewer columns? For maps and parents
the writer may choose freely.

*Chosen:* the width follows from `n_cols` alone: uint64 if and only if `n_cols`
exceeds `2^32`.

*Suggested:* "It MUST be uint32 when `n_cols` is at most `2^32` and uint64
otherwise."

### 27. Sections 10.1 and 18: range of map values

Section 10.1 never says that map values MUST be less than the axis `length`;
only item 8 of section 18 hints at it with "in range". Likewise, 10.1 does not
say that a map may list entries in any order.

*Chosen:* values must be in range, in any order.

*Suggested:* in 10.1, "Each value MUST be less than the axis `length`. The
values may be in any order."

### 28. Section 7.4: ref to "another axis"

"Entry numbers of another axis" can be read as forbidding a field that points
into its own axis, such as the parent term of an ontology term or the paired
sample of a sample. Attributes and history fields have no axis of their own.

*Chosen:* any axis is allowed.

*Suggested:* "entry numbers of an axis, which may be the field's own".

### 29. Section 11: trees without internal nodes

An axis can have a tree with `m` = 0, in which no entry is in the tree. This
follows from the rules but is easy to miss: the "last node" is then a tip, and a
reader that takes the last node as the root goes wrong. A tree of one tip needs
an internal node with one child. `label_array` and `support_array` of length 0
are then allowed beside `NONE`. Also not stated: `n_nodes` MUST be at least the
axis length (otherwise `m` underflows), `n_nodes` itself must fit in the type of
`parent_array`, and branch lengths may be negative, NaN or infinite.

*Chosen:* all as described; `n_nodes` below the axis length is an error, and
lengths are not restricted.

*Suggested:* "`n_nodes` MUST be at least `n`. When `m` is 0, no entry is in the
tree and there is no root." Say whether lengths may be negative or NaN.

### 30. Section 12: numeric confidence, repeated use

"Numeric field" is not defined: does it include bool, dates and ref values,
which have integer physical types? Can a level's confidence field be shared by
two levels, or also be a level of the hierarchy?

*Chosen:* physical types int8 to float64 (codes 2 to 11) with logical type none.
Sharing is allowed.

*Suggested:* "a field of physical type 2 to 11 with logical type none". The same
definition serves "number" in section 15.4.

## Part C

### 31. Section 7.3: NaN payloads

"NaN is a value." Whether its sign and payload are data is not stated. Section
16 ("the same array contents") suggests they are preserved, but languages do not
preserve them reliably, and R's `NA_real_` differs from NaN only there.

*Chosen:* all NaNs are the same value in the model, and a rewritten file has the
default quiet NaN.

*Suggested:* "The sign and payload of a NaN carry no meaning. Writers SHOULD
write the quiet NaN `0x7FF8000000000000` (float32: `0x7FC00000`)."

### 32. Section 10.3: matrices with rows and no columns

`n_rows` > 0 with `n_cols` = 0 needs at least one chunk with empty arrays, while
0 rows need none. This is consistent but surprising.

*Suggested:* one sentence: "A matrix with rows but no columns still has chunks."

### 33. Sections 6.2 and 7.1: limits of record numbers

Counts are `u64` but record numbers are `u32` with `0xFFFFFFFF` reserved. No
rule limits a table to `2^32 - 1` records or STRINGS to 4 GiB.

*Suggested:* "No table may hold more than `2^32 - 1` records."

### 34. Section 14: types of the history fields

The table gives types for `time`, `tool` and others, but not whether a `time`
field of type string is invalid.

*Chosen:* a warning.

*Suggested:* "A field with one of these names MUST have the type given."

### 35. Section 15.4: companion matrices

"A companion matrix has the same axes, maps and shape" is a constraint inside a
section in which everything is optional. Whether `companion_of` must name an
existing matrix is open.

*Chosen:* not checked.

*Suggested:* move the rule to section 10 with MUST, or call it a convention.

### 36. Section 18: checks that are missing from the list

The minimum for untrusted files omits the CRC, `null_count`, the directory's own
descriptor, `decoded_size` against the caller's limit, and overflow:
`offset + stored_size`, `count * record_size`, `length * width`,
`n_rows * n_cols` and `n_rows * (n_rows + 1) / 2` can all exceed 64 bits in a
hostile file. It also omits cycles between child arrays and enum levels that are
not strings.

*Suggested:* add them, with "computed without overflow".

### 37. Section 13: the order of keys

"Then the bytes of `key`" should say that a key that is a prefix of another
comes first, and that bytes compare as unsigned. For the allowed characters only
the prefix rule matters (`a:b` before `a:b_c`).

*Suggested:* "then `key`, compared byte by byte as unsigned values, a shorter key
before a longer one that starts with it".

### 38. Section 6: is the directory in the BLOCK table?

"The directory is one block, described by the trailer." It would be natural to
list it in BLOCK as well, but that cannot work, since its CRC would have to
contain itself. BLOCK should also list *every* other block, so that data used
only by an unknown table is not reported as an over-long gap.

*Chosen:* a BLOCK record that overlaps the directory is an error.

*Suggested:* "The directory is not listed in the BLOCK table. Every other block
is."
