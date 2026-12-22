# moxi design draft

Status: **proposal**. Sections marked *Requirement* come from the project
owner. Sections marked *Proposed* are recommendations that have not been
accepted yet. Section 12 lists what is still undecided.

## 1. Goals

*Requirement.*

- Store multi-omics datasets in one file: amplicon sequencing, shotgun
  sequencing, protein expression, metabolites, and similar.
- Capture what BIOM, phyloseq, rbiom and TreeSummarizedExperiment capture,
  plus what they leave out.
- Be easy to parse in base C, with no HDF5 and no other external dependency.
- Offer flexible storage types, as HDF5 does: sized integers, floats, enums,
  strings.
- Support compression, vendored into the library and not linked from outside.
- Be easy to embed in other packages and other languages. The first consumer
  is the mieco R package, which must be able to build the code in its `src/`
  directory without new dependencies.

## 2. Data model

### 2.1 Axes

*Requirement.* A file has one sample axis, shared by every matrix, and any
number of feature axes (ASVs or OTUs, genes, proteins, metabolites). Each axis
has:

- an ordered list of unique identifiers;
- a metadata table, one column per field (samples: age, collection date, pH,
  treatment; features: sequence, phylum, genus, species);
- key-value metadata about the axis itself (sequencing platform, primers);
- optional trees (section 5);
- optional hierarchies (section 6).

*Proposed.* Axes are first-class objects, defined once and referenced by
matrices. Several matrices can then share one feature axis, as
TreeSummarizedExperiment does for counts, relative abundance and transformed
values.

### 2.2 Matrices

*Requirement.* A file stores any number of numeric matrices, integer or
floating point. The writer chooses sparse or dense storage.

*Proposed.*

- Each matrix references the sample axis and one feature axis.
- Each matrix may carry an index map into the sample axis, so a matrix can
  cover a subset of samples. A sample missing from an assay is not a row of
  zeros.
- Each matrix has its own key-value metadata: what the values are, their
  units, how they were normalized, where they came from.
- The writer picks sparse or dense by encoded size, not by a fixed density
  threshold.
- One sparse layout only: compressed by sample. This matches a `dgCMatrix`
  with samples in columns.
- The writer narrows integers to the smallest type that fits and stores
  integer-valued doubles as integers. The reader offers "read as int32" and
  "read as double" so callers need not handle every stored type.

### 2.3 Missing values

*Proposed.* Any array may carry a validity bitmap. In a sparse matrix the
implicit value is zero and missing values are stored explicitly. Metabolite
and protein tables need this; missing is not zero.

### 2.4 Key-value metadata

*Requirement.* The file, each axis and each metadata field can carry key-value
metadata. The specification lists preferred key names and their purpose
(section 9).

*Proposed.* Values are typed: string, integer, float, boolean, or an array of
one of those.

## 3. Types

*Proposed.* Two layers.

| Layer | Members |
|---|---|
| Physical | `uint8` `uint16` `uint32` `uint64`, `int8` `int16` `int32` `int64`, `float32` `float64`, `bool`, `string` (UTF-8), `enum` |
| Logical annotation | date, datetime, ordered factor, unit |

- No separate ASCII type; ASCII is a subset of UTF-8.
- `string` is an offsets array plus one byte blob, not fixed width and not
  null terminated.
- `enum` is an integer code array plus a string array of levels. Level order
  and unused levels are preserved.
- Not every string column is dictionary encoded. The writer uses `enum` for
  low-cardinality fields and `string` for identifiers and sequences.
- Decoded arrays follow Apache Arrow's in-memory column layout, so they can be
  handed to Arrow, numpy or R without conversion.

## 4. Compression

*Requirement.* Built in, not an external dependency. Strings and identifiers
make up much of a file and must compress well.

*Proposed.*

- One mandatory codec, so every reader can open every file. No plug-in
  filters.
- zstd, vendored from its single-file amalgamation (BSD-3-Clause).
- Each array is compressed separately, so metadata can be read without
  decompressing the matrices.
- A byte-shuffle filter runs before the codec on numeric arrays.
- The zstd frame checksum provides integrity checking.

Alternative: deflate. It compresses less and decodes more slowly, but every
language's standard library can read it, so readers could be written with no
C at all.

## 5. Trees

*Requirement.* Each axis can define a tree over its entries. It is stored as
arrays, not as a Newick string, and relies on the axis already naming its
entries in order.

*Proposed.* A parent-pointer encoding.

- Nodes `0 .. n-1` are the axis entries, in axis order. No tip labels are
  stored.
- Internal nodes follow, numbered so that every child comes before its
  parent. Bottom-up computations (Faith's PD, UniFrac) are then one loop with
  no recursion.
- Arrays: `parent` (unsigned integer), `length` (float, the branch above each
  node), and optional node labels and support values.
- A sentinel parent marks an axis entry that is not in the tree.
- Multifurcations are allowed. A flag records whether the tree is rooted.
- An axis may hold several named trees. The same encoding serves sample
  dendrograms.

## 6. Hierarchies

*Requirement.* Metadata fields that form a multi-level assignment scheme
(taxonomy, enzyme families) can be marked as such.

*Proposed.* A hierarchy is a named, ordered list of field names on an axis,
for example `taxonomy = [Kingdom, Phylum, Class, Order, Family, Genus,
Species, Strain]`. The members are called levels.

- A group tag on each field would lose the order.
- Parent-child links between fields would allow branching field trees, which
  nothing needs, and would need more validation.
- Many-to-many schemes (GO terms, KEGG pathways) do not fit a column
  hierarchy. They are a sparse membership matrix between a feature axis and a
  term axis, left for a later version.

## 7. File layout

*Proposed.*

- Magic number in the style of PNG, which also detects text-mode transfer
  damage: `\x89MOXI\r\n\x1a\n`.
- Little-endian throughout. Blocks aligned to 8 bytes. 64-bit offsets.
- A binary table of contents in a footer, so a writer can stream blocks and
  write the index last.
- Format version as major and minor numbers.
- Each block is flagged critical or optional. A reader skips optional blocks
  it does not understand and refuses a file with an unknown critical block.
- Files are written once. In-place editing is out of scope for version 1.

## 8. Reference implementation

*Proposed.*

- C99, one `.c` file and one `.h` file, plus the vendored codec.
- No global state. Errors are returned as codes; the library never aborts.
- The caller supplies I/O (file or memory buffer) and may supply allocators.
- No calls into R, Python or any other host runtime.
- Every offset and length read from a file is bounds-checked. The reader is
  fuzzed and run under ASan and UBSan in continuous integration.
- Bindings are thin wrappers: `.Call` for R, cffi for Python.
- This repository holds the specification and the library. Consumers such as
  mieco vendor a pinned copy.

Rust was considered and set aside: it would add cargo and vendored crates to
R package builds, and it reaches other languages through a C interface in any
case.

## 9. Preferred key names

*Proposed.* Borrow existing vocabularies where they exist.

| Scope | Source | Examples |
|---|---|---|
| File | DataCite, Dublin Core, SPDX | `title`, `creator`, `identifier`, `license`, `created`, `citation`, `generator`, `comment` |
| Sample fields | MIxS | `collection_date`, `lat_lon`, `env_broad_scale` |
| Sequencing | MIxS | `target_gene`, `pcr_primers`, `seq_meth` |
| Anything else | Namespace prefix | `mieco:rarefied_depth` |

The full list is still to be written.

## 10. Conformance

*Proposed.* The specification ships with a corpus of valid and invalid files,
converters to and from BIOM, phyloseq, TreeSummarizedExperiment and h5ad, and
a second, independent reader to show that the specification is complete.

## 11. Naming

- Format name: moxi, read as "Multi-Omics eXperiment Interchange".
- File extension: `.moxi`.
- Package names, checked 2026-12-22: `moxi` is free on CRAN, Bioconductor,
  conda-forge and bioconda, and taken on PyPI, crates.io and npm. `moxifile`,
  `pymoxi`, `libmoxi` and `moxio` are free on PyPI, crates.io, npm and CRAN.

## 12. Open questions

1. Accept or change each *Proposed* item above.
2. zstd or deflate as the mandatory codec.
3. Whether large arrays are split into chunks, and by what rule.
4. How a missing value is represented in key-value metadata.
5. Whether one sample may map to several rows of a matrix (technical
   replicates), as MultiAssayExperiment allows.
6. Whether matrices between two feature axes, or between two copies of the
   sample axis (distance matrices), belong in version 1.
7. Whether the expansion "Multi-Omics eXperiment Interchange" is the one to
   keep.
8. Library names for Python and Rust.
