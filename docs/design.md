# moxi design draft

Status: **draft**. Items marked *Requirement* come from the project owner.
Items marked *Accepted* were proposed and then accepted by the owner on
2026-12-22. Section 12 holds a second round of accepted additions, and section
16 the simplifications of version 0.2; where two sections differ, the later one
wins. Section 13 lists what is still undecided. Section 24 is version 0.3 of the
format: related tables, more roles for an axis, and the structural keys; section 27
is its three ways to store a matrix.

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

*Accepted.* Axes are first-class objects, defined once and referenced by
matrices. Several matrices can then share one feature axis, as
TreeSummarizedExperiment does for counts, relative abundance and transformed
values.

*Accepted, 2026-12-27 (section 24).* An axis has a role: sample, feature,
subject or other. Subjects are a table of their own, tied to the samples by a
field of type ref, and need not index any matrix.

### 2.2 Matrices

*Requirement.* A file stores any number of numeric matrices, integer or
floating point. The writer chooses sparse or dense storage.

*Accepted.*

- Each matrix references two axes. The usual case is the sample axis and one
  feature axis; section 12.1 allows any pair.
- Each matrix may carry an index map into the sample axis, so a matrix can
  cover a subset of samples. A sample missing from an assay is not a row of
  zeros.
- Each matrix has its own key-value metadata: what the values are, their
  units, how they were normalized, where they came from.
- The writer picks sparse or dense by encoded size, not by a fixed density
  threshold.
- One sparse layout only: compressed by sample. This matches a `dgCMatrix`
  with samples in columns.
- The writer narrows integers to the smallest type that fits. Doubles stay
  floating point (section 16). The reader offers "read as int32" and "read as
  double" so callers need not handle every stored type.

### 2.3 Missing values

*Accepted.* Any array may carry a validity bitmap, but for the values of a sparse
matrix, which tells its missing cells by what it stores (section 27). Metabolite
and protein tables need this; missing is not zero.

### 2.4 Key-value metadata

*Requirement.* The file, each axis and each metadata field can carry key-value
metadata. The specification lists preferred key names and their purpose
(section 9).

*Accepted.* Values are typed: string, integer, float, boolean, or an array of
one of those.

## 3. Types

*Accepted.* Two layers.

| Layer | Members |
|---|---|
| Physical | `uint8` `uint16` `uint32` `uint64`, `int8` `int16` `int32` `int64`, `float32` `float64`, `bool`, `string` (UTF-8), `enum` |
| Logical annotation | date, datetime, ordered factor, unit |

- No separate ASCII type; ASCII is a subset of UTF-8.
- `string` is an offsets array plus one byte blob, not fixed width and not
  null terminated.
- `enum` is an integer code array plus a string array of levels. Level order
  and unused levels are preserved.
- `enum` is the type of a categorical variable: a factor in R, a
  `Categorical` in pandas. A writer uses it when its input says the field is
  categorical, and stores plain text as `string`. It does not turn text into
  an `enum` because few distinct values occur.
- Decoded arrays follow Apache Arrow's in-memory column layout, so they can be
  handed to Arrow, numpy or R without conversion.

## 4. Compression

*Requirement.* Built in, not an external dependency. Strings and identifiers
make up much of a file and must compress well.

*Accepted.*

- One mandatory codec, so every reader can open every file. No plug-in
  filters.
- zstd, vendored from its single-file amalgamation (BSD-3-Clause).
- Each array is compressed separately, so metadata can be read without
  decompressing the matrices.
- A byte-shuffle filter runs before the codec on numeric arrays.
- Integrity is checked outside of the frames: see section 14.

Alternative: deflate. It compresses less and decodes more slowly, but every
language's standard library can read it, so readers could be written with no
C at all.

## 5. Trees

*Requirement.* Each axis can define a tree over its entries. It is stored as
arrays, not as a Newick string, and relies on the axis already naming its
entries in order.

*Accepted.* A parent-pointer encoding.

- Nodes `0 .. n-1` are the axis entries, in axis order. No tip labels are
  stored.
- Internal nodes follow, numbered so that every child comes before its
  parent. Bottom-up computations (Faith's PD, UniFrac) are then one loop with
  no recursion.
- Arrays: `parent` (uint32), `length` (float64, the branch above each node),
  and optional node labels and support values.
- A sentinel parent marks an axis entry that is not in the tree.
- Multifurcations are allowed. A flag records whether the tree is rooted.
- An axis may hold several named trees. The same encoding serves sample
  dendrograms.

## 6. Hierarchies

*Requirement.* Metadata fields that form a multi-level assignment scheme
(taxonomy, enzyme families) can be marked as such.

*Accepted.* A hierarchy is a named, ordered list of field names on an axis,
for example `taxonomy = [Kingdom, Phylum, Class, Order, Family, Genus,
Species, Strain]`. The members are called levels.

- A group tag on each field would lose the order.
- Parent-child links between fields would allow branching field trees, which
  nothing needs, and would need more validation.
- Many-to-many schemes (GO terms, KEGG pathways) do not fit a column
  hierarchy. They are a sparse membership matrix between a feature axis and a
  term axis (section 12.1), or a list column.

## 7. File layout

*Accepted.*

- Magic number in the style of PNG, which also detects text-mode transfer
  damage: `\x89MOXI\r\n\x1a\n`.
- Little-endian throughout. Blocks aligned to 8 bytes. 64-bit offsets. The C
  library swaps bytes when it runs on a big-endian host.
- A binary table of contents in a footer, so a writer can stream blocks and
  write the index last.
- Format version as major and minor numbers.
- Each table of the directory is flagged critical or optional. A reader skips
  optional tables it does not know and refuses a file with an unknown critical
  one.
- Files are written once. In-place editing is out of scope for version 1.

## 8. Reference implementation

*Accepted.*

- C99, one `.c` file and one `.h` file, plus the vendored codec.
- No global state. Errors are returned as codes; the library never aborts.
- The caller supplies I/O (file or memory buffer) and may supply allocators.
- No calls into R, Python or any other host runtime.
- Every offset and length read from a file is bounds-checked. Continuous
  integration runs the tests under ASan and UBSan, and fuzzes two inputs with
  them: the reader (`c/tests/fuzz`, for a few minutes on every push) and the
  text that the command-line program reads (`c/cli/tests/fuzz_text.py`). The
  first takes valid files apart, damages records and decoded array data, and
  puts them together with correct checksums, so that the damage gets past
  the CRCs; it then opens and validates the file and reads everything in it, and
  makes datasets of it (section 20) and writes them. The R and Python bindings are
  not fuzzed.
- A file written by path appears under its name only when it is complete. Until
  then it has a temporary name in the same folder, and an older file of that
  name stays as it was. Section 19 has what follows for several programs.
- Bindings are thin wrappers: `.Call` for R, an extension module for Python. What
  a writer has to decide is decided once, in the library (section 17).
- This repository holds the specification and the library. Consumers such as
  mieco vendor a pinned copy.

Rust was considered and set aside: it would add cargo and vendored crates to
R package builds, and it reaches other languages through a C interface in any
case.

## 9. Preferred key names

*Accepted.* Borrow existing vocabularies where they exist.

| Scope | Source | Examples |
|---|---|---|
| File | DataCite, Dublin Core, SPDX | `title`, `identifier`, `comment`, `data_owner`, `data_license`, `data_citation`, `file_written`, `file_writer`, `file_author` |
| Sample fields | MIxS | `collection_date`, `lat_lon`, `env_broad_scale`, `samp_category` |
| Sequencing | MIxS | `target_gene`, `pcr_primers`, `seq_meth` |
| Anything else | Namespace prefix | `mieco:rarefied_depth` |

The full list is still to be written.

For the attribute `unit`, UCUM spelling (such as `mg/dL` or `ug/L`) is preferred, so
that units compare across files; moxi does not check it.

## 10. Conformance

*Accepted.* The specification ships with a corpus of valid and invalid files,
converters to and from BIOM, phyloseq, TreeSummarizedExperiment and h5ad, and
a second, independent reader to show that the specification is complete.

## 11. Naming

- Format name: moxi, read as "Multi-Omics eXperiment Interchange".
- File extension: `.moxi`.
- Package names, checked 2026-12-22: `moxi` is free on CRAN, Bioconductor,
  conda-forge and bioconda, and taken on PyPI, crates.io and npm. `moxifile`,
  `pymoxi`, `libmoxi` and `moxio` are free on PyPI, crates.io, npm and CRAN.

## 12. Additions from the gap review

*Accepted.* These come from comparing the first design against BIOM,
phyloseq, rbiom, TreeSummarizedExperiment, MultiAssayExperiment, AnnData and
MuData, QIIME 2 artifacts, and the metabolomics and proteomics structures
(mzTab-M, QFeatures). All fourteen are in scope for version 1.

### 12.1 Structure

1. **Matrices over any two axes.** Lift the rule that a matrix is always
   sample by feature. One mechanism then covers ordination coordinates
   (sample by component), distance matrices (sample by sample, with a
   symmetric flag), GO and KEGG memberships (feature by term), and links
   between omics layers (gene by taxon). These are `reducedDims`, `obsp` and
   `varp` in the Bioconductor and AnnData models.
2. **Reference columns.** A logical type whose values point at entries of
   another axis. It expresses gene to taxon, peptide to protein, and
   stratified tables where a feature is a (gene family, species) pair.
3. **List columns.** A variable-length list per entry, in Arrow's list
   layout. Needed for ambiguous metabolite annotations, protein groups, and
   features assigned to several pathways.
4. **Per-matrix sample fields.** Each matrix may carry its own sample table,
   aligned to the samples it covers, for fields that belong to one assay:
   sequencing run, batch, read depth, injection order. MuData has this;
   phyloseq and BIOM do not.
5. **Chunking by sample blocks.** Large matrices are stored in blocks of
   samples, so a reader can load a subset of samples and a writer can stream
   with bounded memory.

### 12.2 Meaning

6. **Matrix description keys with a fixed vocabulary.** `value_type` (count,
   relative abundance, intensity, concentration), `unit`, `transform`,
   `normalization`. Existing formats do not say whether a table holds raw
   counts.
7. **Companion matrices.** A key that marks one matrix as describing
   another's values: imputed flags, standard errors, below-detection-limit
   flags, per-value confidence.
8. **Hierarchy metadata and rules.** Each hierarchy records its reference
   database and version and may name per-level confidence fields. An
   unassigned level is a missing value, never a placeholder string, and
   values carry no rank prefixes such as `g__`.
9. **Field dictionary keys.** `description`, `unit` and `ontology` on every
   metadata field, plus an optional reason code for missing values (not
   collected, not applicable, restricted).
10. **Study-design keys.** Preferred names for sample role (sample, negative
    control, blank, mock community, pooled QC), subject and time point.

### 12.3 Provenance and practicality

11. **Provenance.** A file UUID, the UUIDs of the files it was derived from,
    and a history table with one row per processing step: tool, version,
    parameters, time. QIIME 2 artifacts have this; the R structures do not.
12. **Deterministic output.** The same content always produces the same
    bytes. No timestamp is written unless the caller supplies one.
    (Superseded in part: see "Identity" in section 15.)
13. **A lossless text form.** A folder of tab-separated files plus a
    manifest that packs to, and unpacks from, a `.moxi` file with nothing
    lost. It allows inspection, diffs and hand editing without the library.
14. **Decoding limits.** Every block declares its decoded size, and the
    reader refuses sizes beyond a caller-set limit.

### 12.4 Left for later versions

- Linking an axis entry to an internal tree node, as
  TreeSummarizedExperiment's `rowLinks` allows.
- Appending to or editing a file in place.
- Nested key-value metadata and embedded attachments.
- Several rows of one matrix for one sample. Technical replicates are modelled
  without it: they are an axis of their own, with a reference column that says
  which sample each belongs to (specification, section 10.1).
- A second copy of a matrix by column. Matrices are chunked by rows only, so
  reading one feature decodes the whole matrix (specification, section 10.3).

## 13. Open questions

1. Library names for Python and Rust.
2. The owner's review of the choices in section 14.

## 14. Choices made while drafting the specification

The byte-level specification is [spec/moxi-format.md](../spec/moxi-format.md).
Where it and this document differ, the specification is the current text.
Drafting it settled some open questions and changed a few accepted details.
None of these has been reviewed by the owner yet.

Settled:

- The value of an attribute is stored in an array, and the scalar flag of the
  attribute says whether it is one value or a sequence. A missing value is a
  missing element of the array.
- Chunks hold whole rows and close before 2^22 stored entries.
- First-draft vocabularies for `value_type`, `transform`, `normalization`,
  sample role and missing-value reasons are in section 15 of the
  specification.

Changed from the accepted design:

- **Integrity.** Every block has a CRC-32 of its stored bytes in the
  directory, so uncompressed blocks are covered too and a file can be checked
  without decompressing it. The hash of the file covers the rest. A checksum
  inside of the zstd frame would be a third layer, and is not used.
- **Enum.** It is a logical type over an unsigned integer array, not a
  physical type.
- **Filters.** A delta-then-shuffle filter was added for offsets and sparse
  column numbers.
- **Offsets.** String and list offsets are always 64-bit, which removes size
  limits and "large" variants.
- **Narrowing.** A matrix has one element type for all its chunks; the writer
  narrows per matrix, not per chunk, and only among integers.
- **Symmetric matrices.** A symmetric flag, valid on dense and sparse
  matrices, stores only the lower triangle with the diagonal. The owner chose
  this on 2026-12-22 over a separate triangular layout.
- **Membership matrices.** A sparse bool matrix may omit its values.
- **Extensibility.** The critical flag is on directory tables, not on blocks.
  Records may also grow at the end in a minor version. New codes and flags
  need a new major version.
- **Determinism.** The decoded content is canonical. Compressed bytes match
  only between writers built from the same zstd version and settings.
- **Unit.** It is a field attribute, not a logical type.

## 15. Settled while implementing

A C library and an independent Python implementation were written against
the draft on 2026-12-22. The second implementer, working from the
specification alone, reported 38 ambiguities and later 10 more; all are
resolved in the specification. The choices below came out of that work and
have not been reviewed by the owner, except where noted.

- **Default matrix.** The file attribute `default` names the matrix a reader
  uses when a request needs one and names none. Requested by the owner.
- **Identity and dates.** A file is identified by the SHA-256 of its own
  bytes, stored in full as its last 32 bytes and computed over all the bytes
  before them, so that `head` and `sha256sum` can check it. It is not an
  attribute and a caller cannot set
  it, so a reader can verify it, and the check covers every byte of the
  file. The owner chose this over a random UUID, and then over a UUID shaped
  from the digest. Every file also has `file_written` and `file_writer`
  attributes, which the writer fills in when its caller does not.
  `file_written` is when the file was written, which is also when it was
  last modified, because a file is never edited in place. `run_date`, on a
  matrix, is when the instrument run that produced the data took place. The
  names are the owner's; earlier drafts used `created`, `modified`,
  `generator` and `generated`. Output, and with it the hash, is repeatable
  when the caller supplies `file_written`.
- **Key prefixes.** File keys that describe the file begin with `file_`
  (`file_written`, `file_writer`, `file_author`); those that describe the
  data begin with `data_` (`data_owner`, `data_license`, `data_citation`,
  formerly `creator`, `license` and `citation`). The names are the owner's.
- **Dataset identifier.** `identifier` is an optional file attribute that
  holds any identifier the user wants to give the dataset; the format puts
  no rule on it. It stays the same across the files of one dataset while
  each file has its own hash. Persistent identifiers such as a DOI can also
  go in `data_citation`. Requested by the owner, who briefly named it
  `dataset_id`.
- **Versions.** A reader rejects every 0.x version it was not written for.
- **Flags and codes.** Every flag bit and code is critical: a reader that meets
  an unknown one reports the whole file as unsupported and does not guess.
- **Registered keys.** They are registered per kind of owner. Writers may not
  write an unregistered key without a namespace; readers accept them.
- **Chunk and level order.** The chunks of the matrices, and the levels of
  the hierarchies, follow each other in the order of their owners.
- **Negative zero.** It is a value, which a sparse matrix stores (since version 0.3,
  section 27). A writer keeps such a matrix as floating point.
- **Determinism.** Promised for one implementation, not across
  implementations: the numbering of arrays and blocks is the writer's choice.
- **zstd.** Version 1.6.0, vendored without multithreading. The window limit
  of 2^27 bytes is checked from the frame header, because one-shot decoding
  does not enforce it. The C writer uses level 9. The vendored copy is the
  default everywhere, so that a build needs nothing from the system and always
  writes the same bytes. A build option (`MOXI_SYSTEM_ZSTD`) links the zstd of
  the system instead, 1.4.0 or later, for distributions that patch their
  libraries centrally. Its files are equally valid, but not always the same
  bytes: zstd 1.4.0, 1.5.4 and 1.6.0 compress differently at one level.
- **No records without an owner.** Every CHUNK record belongs to a matrix and
  every LEVEL record to a hierarchy. The first draft let a file have more
  records than that, "unused"; nothing checked them, and a reader that went
  through the whole table trusted them.
- **Hierarchies in real data.** The test datasets contain features assigned
  at a level below a missing one, and the same name under different parents.
  Both stay legal.

## 16. Version 0.2

*Accepted.* An outside review of version 0.1 asked for fewer choices and fewer
mechanisms. The owner accepted its recommendations on 2026-12-23. Files of
version 0.1 are not read any more.

- **Fewer widths.** Numbers of axis entries and tree nodes are always uint32, so
  an axis has at most 2^32 - 2 entries. Before, each might also be uint64, which
  doubled the code of every reader for axes that nobody has. Sizes, offsets and
  lengths stay 64-bit: neither files nor matrices are limited to 4 GB. Branch
  lengths and support values are always float64. "No parent" is the value that
  means "none" everywhere else.
- **No lists of lists.** Nothing needed them, and they were the only reason for
  a limit on nesting and a check for cycles.
- **Names in order.** The directory held a pool of strings and an 8-byte
  reference to it in every record, and the writer a hash table to keep the pool
  free of duplicates. Now the names follow each other in the order of the
  records, each with a zero byte after it. There are no references that could be
  wrong, and nothing to keep unique; compression takes care of keys that occur
  often. Ordinary string arrays were the alternative. They would have put the
  names outside of the directory, in up to twelve more blocks that a reader has
  to fetch before it knows what anything is called.
- **Kinds are kept.** A writer used to store whole-number doubles as integers.
  A column then changed its type with its values, and R and Python objects did
  not survive a round trip. Now the caller says whether numbers are integers,
  and only the width of integers is chosen by value. The price is size: a matrix
  of counts that a program holds as doubles is stored as float64, unless the
  program says that they are integers.
- **Everything is used once.** Many records could refer to one array, and many
  arrays to one block, so a file of a few kilobytes could make a reader decode
  terabytes. No writer made use of it. Now the work of reading a file is bounded
  by the sum of its decoded sizes, which is known from the directory, and readers
  refuse a file in which that sum is out of proportion (specification, section
  5.3).
- **Two answers, not three.** A file is invalid or unsupported as a whole. The
  permission to serve those parts of a file that an unknown code does not touch
  is gone, since no reader did so.
- **Only storage in the specification.** How Newick text is read and the layout
  of the text form moved to the documentation of the command-line program
  (`c/cli/docs/`).
- **Test files.** `testdata/valid/` and `testdata/invalid/` have small files for
  every construct and every rule, which all four implementations are tested
  with.

## 17. One place for every decision

An outside review found that the first interface of the C library, which took and
gave matrices of doubles, fitted none of its three users. The command-line program
and the R and Python packages each had their own code for the width of integers,
for dense or sparse, for chunks, triangles, missing values and registered keys.
Version 0.3 of the library, for the same version 0.2 of the format, takes over
what they had in common.

- **Numbers as they are.** A caller describes its memory (type, order, how missing
  elements are marked) and does not convert it. A sentinel is allowed next to the
  bitmap because that is how R holds `NA`; an integer sentinel that is also a value
  is an error when reading, which is how R finds out that it needs doubles.
- **Never by way of double.** Integers are widened to 64 bits and doubles stay
  doubles, so nothing is rounded unless a caller reads integers as floating point.
- **Exact or refused.** When a caller asks for a stored type, a value that would
  change is an error (`MOXI_E_RANGE`), found before anything is written. Rounding to
  float32 is up to the caller.
- **Symmetry is up to the caller, too.** Whether a table is symmetric is a question
  about its content that each language answers in its own terms, for example for
  the names of rows. The library stores the triangle.
- **Rows only.** Readers take a range of rows, which follows the chunks. There is
  none of columns, for the reason in section 12.4.
- **Errors by kind.** Status codes fall into six classes that the bindings turn into
  conditions and exceptions, so that no caller has to read messages.

The files are the same, byte for byte, as those of version 0.2 of the library, but
for its version number where it is recorded.

## 18. Reading from several threads

Requested by the owner on 2026-12-25, for mieco: its kernels run in several threads,
and one of them may hold a file that all of them read. Until now a `moxi_file` could
be used by one thread at a time, for three reasons: the decoder of zstd was kept in
it from call to call, a file opened by path had one position that every read moved,
and a failure wrote its message there.

**The rule.** Any number of threads may read from one open file at the same time.
What a call returns is its own; the message is that of the last call to fail. The
complete text is at the top of `moxi.h`.

- **Nothing shared rather than something guarded.** An open file does not change. A
  call has its own decoder and its own message, on its stack, and passes them down to
  the functions it uses. There is therefore no lock that a decoding thread could hold,
  and none that a caller has to supply.
  - *Locks from the caller*, given with the allocator, would have been one more thing
    that every program has to get right, and the obvious places for them are around
    the decoding, which is the part that is to run in parallel.
  - *A handle for each thread* over one directory would have kept the three shared
    things as they were. It needs a new function, a rule about the order in which
    handles are closed, and callers that know how many threads they have.
- **Read at a place.** `moxi_open_path` uses `pread`, and `ReadFile` with an offset, in
  place of `fseek` and `fread`. On Windows it also lets others replace the file
  meanwhile (section 19).
- **Two atomic operations.** Making a decoder takes about 15 microseconds, thirty
  times as long as decoding a small array. So a call that ends leaves its decoder in
  the file, and the next one takes it: one pointer, exchanged atomically. A failing
  call counts itself in and out while it copies its message, and leaves none when
  another is doing the same. GCC, Clang and MSVC have these operations as built-in
  functions, also in C99. With any other compiler reading is as safe, but decoders are
  not kept.
- **The message is the weak place.** A pointer into the file cannot be right for
  several threads. Messages in thread-local storage would be global state, and an
  argument for them in every function would burden the programs that have one thread.
  A program that wants the message of each failure opens the file once for each thread.

`c/tests/test_threads.c` reads everything in the test files from eight threads and
compares it with what one thread reads. Continuous integration runs it on every system,
and under the thread sanitizer.

## 19. Several programs at one file

Requested by the owner on 2026-12-25: one writer at a time, with the others waiting for
their turn, and any number of readers.

**What was there.** A file written by path gets its name when it is complete. Readers
therefore see the older file or the new one and nothing in between, without a lock, and
one that has the older file open keeps it: a replaced file lives on until it is closed.
Two things were missing. Two writers did not know of each other, so that a program that
read a file, changed something and wrote it could undo what another had just done. And
Windows refuses to rename a file to the name of one that is open, so that a reader could
keep a writer from finishing.

**The lock.** `moxi_writer_open_path` takes a lock and holds it until the file has its name
or is given up. The option `lock` says what happens when another writer has it: wait (the
default, which the owner confirmed on 2026-12-25), fail with `MOXI_E_BUSY`, or go ahead.

- **On a file beside it,** `NAME.lock`.
  - *The target itself* cannot be locked: it may not exist yet, and each writer puts
    another file in its place, so that the next one would wait at a file that is gone.
  - *The folder* would keep out writers of other files in it. On Windows and over NFS it
    cannot be locked at all.
  - *The temporary file as the lock*, under a fixed name, as Git has it. That would need
    no second file and leave none behind. But where locks do not work, which happens on
    network file systems without a word, two writers would then write into one file, and
    give it its name while the other is still at it. With names of their own they
    do what they did before there was a lock: each makes a complete file, and the last
    one stays. A lock that fails must not make things worse.
- **Of the kind that ends with the program.** `flock` on POSIX systems. `fcntl` locks are
  dropped when anything in the program closes the file, and do not keep two writers of one
  program apart. On Windows a file that is opened for one program alone is the lock. That
  needs less code than `LockFileEx`, which would still leave the question of when the
  file can be deleted; the price is that a waiting writer asks fifty times a second.
- **Removed by the one who holds it.** A writer that has waited then holds the lock of a
  file that is gone, sees that the name leads elsewhere or nowhere, and starts again.
- **Not everywhere.** Lustre can be mounted without `flock`, as can NFS. When the system
  says that it has no locks, writers go ahead without: refusing to write on such systems
  would help nobody. When it grants locks that hold on one machine only, there is no way
  to know. `moxi.h` says so.
- **Only for paths.** A writer that has a sink of the caller knows no file, and the core
  has no lock.

**Replacing an open file on Windows.** Since Windows 10, NTFS can rename as POSIX has it
(`FILE_RENAME_FLAG_POSIX_SEMANTICS`), and the reader opens files so that this is allowed.
Where it is not possible, the writer tries for a second, says that another program may have
the file open, and leaves the older file as it was.

**Several writers at once** were looked at and left out.

- *Appending* does not suit the format. The directory is at the end, and the hash covers all
  the bytes before it, so that a second writer would have to take both away while others
  read. Files would no longer be complete at any moment, nor their hash a name for their
  content.
- *Merging* two files that were derived from one is possible, but which of two fields of one
  name is right is a question that this library cannot answer.
- What a program can do instead is little work. To change a file, it takes the lock first and
  reads the file then; nothing of what others did in the meantime is lost, and
  `c/tests/test_processes.c` does this with four programs. To let several programs work at
  one dataset, each writes a file of its own, which can name the common one in
  `derived_from`, and one program puts them together at the end. And the slow part of
  writing, which is compression, needs no second writer to be shared among threads, should
  that be wanted one day.

**Not covered: a power failure.** The library does not wait for the disk (`fsync`) before it
renames. After a program ends or is killed the file is complete; after the machine loses
power, some file systems may have the new name without the content.

## 20. Datasets in memory

Requested by the owner on 2026-12-25: mieco needs one object that holds counts, metadata,
taxonomy, trees and results, that every binding can pass around, that is read from a file
when it is needed or built in memory, and that becomes a file at the end. Others need the
same, so it is here and not in mieco. It must cost next to nothing to use: a function that
wants the counts should get a pointer to them.

**A dataset is a `moxi_file`.** The first idea was an object of its own, with functions to
get its axes, find a field and read a matrix, and others to put things in. These are the
functions of the reader and the writer, a second time. So there is no second set. A
`moxi_file` has its arrays in a file, in memory, or some here and some there, and every
reading function takes it. A `moxi_writer` writes to a file or into memory, and every
function that adds something works for both. Whoever knows how to read and write a file knows
datasets, and whoever does not want them has a few functions more in the header.

| New | |
|---|---|
| `moxi_writer_open_dataset`, `moxi_writer_finish_dataset` | a writer that makes a dataset in memory |
| `moxi_add_dataset` | adds all of a dataset, or all but some of it, to a writer of either kind |
| `moxi_retain` | one more owner; `moxi_close` lets go |
| `moxi_add_step` | one more row of the history (section 22) |
| `release` in four structures | memory of the caller that is lent and not copied |

Opening, building, deriving and writing are then combinations of the same steps: open a
writer, add a dataset or none, add or leave out objects, finish.

- **Never changed.** A dataset is complete when it is made. Threads can read it as they read a
  file (section 18), and an object in R or Python that holds one cannot change under
  another. A change is a new dataset, which costs a copy of the records and one count for
  each array.
- **Arrays with a count of their users.** An array of a dataset is an immutable buffer, or the
  number of an array in an open file. Datasets that are derived from each other share them.
  The counts are atomic (section 18), since threads can let go of datasets at any time.
- **Nothing is kept behind the caller's back.** An array that is in a file is decoded by each
  call that reads it, and the memory is the caller's. A cache would have needed a lock, or
  a limit, or both, and a guess about what is read again. Whoever will read more than once
  says `load`, which makes a dataset with everything decoded; from then on reading an array
  is handing out a pointer.
- **Checked once.** What enters memory is checked as the writer checks it, or as the reader
  does. Reading it later does not check it again.
- **Used once is a rule of files.** In memory two enums can share their levels, and two
  matrices a map. A writer of a file writes such an array for each of them.
- **The same bytes.** From a file that this library has written, through a dataset, back to a
  file: the arrays go in the order of their numbers and the compressed blocks as they
  are. With `same_file` the result is the same file. It is also fast, since compression is
  what takes long in writing.
- **Where it comes from.** A dataset made from a file names it in `derived_from`, by its hash,
  and carries that along; a file written from it names the same file. The attributes that
  begin with `file_` are about the file and stay behind, as the specification has it (15.1).
- **Lent memory.** The vectors of R and the arrays of NumPy have owners of their own. With
  `release`, the library uses them where they are when they are as the format wants
  them (the stored type, in rows, nothing missing under a sentinel), and copies them when
  not; the caller need not know which. It gives them back with one call.

**Choosing entries of an axis** (some samples, or all in another order) is in the library,
because everything over the axis has to follow, and there is one right way for most of it.
Three points were open.

- *A matrix without a map* is taken apart and put together in the new order. Giving it a
  map instead would have copied nothing, but only when no entry goes; and what the caller
  has asked for is a dataset whose samples are in that order. A matrix that has a map
  already keeps its rows, and gets new numbers.
- *Views* that remember a choice and apply it when the matrix is read were left out: every
  reading function would have to know them, and the format cannot store them.
- *A tree* keeps the nodes above the remaining tips, also those with one child. Joining such
  a node with its child needs a decision about two labels and two support values, and
  packages for trees do it in one call when it is wanted. Nothing that is measured along the
  branches changes.

Not in the library:

- *Functions to change an object* (rename it, move it to another place in the order). Leave
  it out and add it again.
- *Joining two datasets*. Their samples would have to be matched, which is a question about
  the study. The arrays of one can be added to a writer for another with `moxi_read_array`
  and `moxi_add_array`, without a copy.
- *Several axes in one step.* One dataset after the other does it.
- *Results as such.* Section 22 shows how the existing objects hold them.

## 21. Without copies, and in pieces

**Without copies.** `moxi_open_memory` used to copy every block. Now `moxi_read_array` gives
pointers into the memory of the caller for a block that has neither codec nor filter, when
its bytes are as the host wants them: blocks begin at multiples of 8, so all that matters is
where the memory begins and the byte order. The checks remain, of the CRC as of the content,
because the file may come from anywhere. They read every byte once, but only of arrays that
are asked for.

- *Mapping files* is left to the caller (`mmap`, `MapViewOfFile`). It is a few lines, and
  what to do when a mapped file is cut short by another program is not for a library to
  decide.
- *Which arrays* are written that way is up to the writer's caller: `moxi_writer_set_codec`
  changes the codec for the arrays that follow. A member of each function's structure would
  have said the same in five places.
- *The lifetime* of the memory is that of the last dataset that has something in it, which
  the caller cannot know. `release` in the options says when it is over.
- *A whole matrix* is a pointer as well when it is dense, of the wanted type and in one piece:
  `moxi_read_matrix_array`. The pieces of a matrix that a caller has lent (section 20) still
  follow each other in memory, however many chunks there are. So a program that builds a
  dataset around its own matrix and hands it to another function costs that function
  nothing.

**In pieces.** A function that goes through the chunks of a matrix was planned and is not
there, since three lines with the existing ones do the same, and leave it to the caller how to
divide the chunks among threads. The lines are in `moxi.h`. A symmetric matrix cannot be read
like that: each row goes on in all later chunks.

**By column.** Compressed columns used to be made from compressed rows, with three times the
memory of the result at the end. Now the chunks are gone through twice, first counting and
then filling, with one chunk at a time besides the result. A matrix of one chunk is decoded
once. It is also faster, by half to two thirds, since decoding costs less than the detour.
Dense tables were filled chunk by chunk before.

**CRC-32** took most of the time once nothing was copied: 240 MB per second. For blocks of
16 KB and more it now goes eight bytes at a time, with tables that each call makes on its
stack, six times as fast.

## 22. Results in a file

mieco keeps its results in moxi files. `c/tools/moxi_results.c` writes one of each kind with
the objects that the format has, as an example and to find out what is missing. No new kind of
object was needed. The table of what is stored as what is in the specification, section 15.6.

*Accepted* by the owner on 2026-12-25, and in the specification since:

- **`computed_from`**, on matrices, trees and axes: the names of the matrices that this was
  computed from, as a sequence of strings. It is what a reader needs to put a result next to
  its source, or to see that the source is gone. Before, only the text of the history said so.
  A name may have no matrix: leaving a source out of a dataset is common, and the name then
  still says what it was. So neither the reader nor `moxi_add_dataset` does anything about it.
- **`method`** on axes, for components and tables of results. Matrices and trees had it.
- **Preferred names of fields** for results: `variance_explained`, `eigenvalue`, `statistic`,
  `p_value`, `p_adjusted`.
- **`moxi_add_step`**, which adds a row to the history. Every column of the history is one array,
  so without it a program has to take all of them apart and add them again. It works on
  datasets in memory only. The writer of a file has put the columns on disk by then, and holding
  them back would have changed the order of the arrays in every copy of a file; making a
  dataset first costs microseconds. It takes no time by itself, since only the caller can say
  whether output has to be repeatable (specification, section 16).

*Not accepted:* `test` as a `feature_type`, for the axis of a table of tests. A ref to a feature
axis and a field `p_value` say as much.

**The version stays 0.2.** Registered keys and preferred names are what a minor version may
add, because a reader takes a key that it does not know and hands it on (specification, sections
13 and 17). But while the major version is 0, a reader refuses every version it was not written
for, so that a new number would shut out all readers of 0.2 for a change that none of them
notices. Libraries 0.3.0 and 0.4.0 validate the new test file, `testdata/valid/results.moxi`.
No other test file has changed. An older *writer* refuses the new keys, as it does every key
that it does not know.

*Awkward, but left as it is:*

- **The order of the leaves** of a dendrogram, left to right, is not in a tree. Children of a
  node are in the order of their numbers, which is that of the samples. A program that wants to
  draw it again in the same way stores the order as a field of the samples.
- **Choosing samples** also chooses among the scores of an ordination and the distances. The
  distances are still right. The ordination is that of all samples, not of those that are
  left, and nothing in the file says so. A program leaves out what it would compute anew.

## 23. BIOM tables

Requested by the owner on 2026-12-25: BIOM in JSON next to the classic table, for reading and
writing, in a form that mieco can use from C; and no HDF5.

- **A file beside the library.** `moxi_biom.c` and `moxi_biom.h` are optional, use only what
  `moxi.h` offers, and follow the rules of the library: no global state, the caller's
  allocator and output, a status and a message for every failure. `moxi.c` does not grow, and a
  program that wants no BIOM leaves them out.
- **From text into a writer, and from a dataset into text.** Since a writer makes files and
  datasets in memory (section 20), there is one function to read, `moxi_read_biom`, and one to
  write, `moxi_write_biom`, each for both forms. That is why this comes after the datasets.
- **The whole text in memory.** JSON may have its parts in any order, so nothing is certain
  before the end. Reading takes the text, once more what the cells and metadata need, and no
  tree of JSON values: the text is checked as a whole first, and each part is then read where
  it is.
- **The rules for lineages moved here** from the command-line program, which uses them as
  well. There is one copy of them.
- **What is written can be read again,** by this library with the same result, and by the
  `biom-format` package, on which it was tried with the ten published tables: identifiers,
  counts and metadata are the same as in its own conversion of the originals. The one
  difference is the taxon `NA` in one table, which by the rules for lineages is a missing one.
- **Kinds stay** (section 16). `biom convert` writes counts as `"float"`, and so they are read as
  floating point unless the caller asks for integers.
- **Missing cells** have no place in BIOM. They are written as `null`, which JSON allows and BIOM
  does not mention. Zero would be a lie, and leaving them out would be zero.
- **HDF5** is recognised by its first bytes and refused, with the command that converts it.

*The command-line program* reads JSON through this file: `moxi create` takes a BIOM table
wherever it takes a table of numbers, and adds its metadata to those of other files. It
writes both forms through it. What it does not share is the reader of classic tables. That
form is one of many kinds of delimited text for the program, which also takes commas, quotes,
samples in rows and a hint at the line of a mistake; the library reads the one form that BIOM
has. The tests compare the two.

## 24. Related tables, roles and keys (version 0.3)

*Accepted by the owner, 2026-12-27 to 2026-12-30.* Specification: sections 8.1,
15.1 to 15.3, 15.7 and 17. In the library from 0.6.0 on; section 25 says how.

**The need.** Samples are taken from subjects at times, and what is known of a
subject does not come one row for each sample: facts that do not change (country
of birth), lists (countries visited), readings at their own times (weight), and
medications, treatments and symptoms, of which a subject has many or none.

**Tables with refs, not nested types.** Each kind of thing is an axis with its
fields, and a field of type ref ties one table to another. The format had all of
this already: axes that index no matrix, refs that readers check, lists in a
cell, a missing list that is not an empty one. A list of records in a subject's
cell (Arrow's struct, map and union) would hold the same facts, but every reader
would have to decode nested types, the result would not be a data frame in R or
pandas, and a biopsy that belongs to a subject *and* to a sample would have no
one parent. So nothing of Arrow's nested types was taken.

**Roles of an axis.**

| Code | Role |
|---|---|
| 1 | sample |
| 2 | feature |
| 3 | subject |
| 255 | other |

- A writer sets the role when a table is added, as for samples and features. A
  user fills in nothing more.
- Everything else is `other`: medications, readings, and tables that others point
  to (drugs, diagnoses). Roles `measurement` and `vocabulary` were drafted and
  dropped, and `event` was deferred (below).
- `other` is at the largest value of the byte, so that roles can be added before
  it. Code 4 is not assigned: a file with it is unsupported, like any code that a
  reader does not know.
- Any number of axes may have the role subject (people and sites in one file).
  The ref of a table's subject field says which is meant.
- An attribute `entity`, to say what the entries of an axis are, was considered
  and dropped: the role says it.

**The version is 0.3.** Code 3 was `other` and is `subject`. The specification
asks for a new version for new codes, and a reader of 0.x reads only the
versions it was written for, so a reader of 0.3 refuses a file of 0.2 and never
misreads its `other` axes as subjects. **No reader looks at the version to
decide how to read a role** (the owner): moxi is in development, and every
example and test file is written again.

**Structural keys.** `subject_key`, `time_key` and `batch_key` each name a field. They are attributes of the file or of an axis; the axis's
wins, and a file's key applies to every axis that has a field of that name.
Users should set them on the file and reuse the same field names.

- **An axis can opt out** (the owner, 2026-12-30). A key of an axis with a missing value says
  that the axis has no such key, although the file's names a field that it has. The
  file's key also reaches tables that a program adds later and that know nothing of it: a table
  of results with a column `subject` that is text would have made the file invalid, or its
  column would have had to be renamed.
  Naming another field does not help such a table, since there is none to name. No new
  attribute was needed, because a missing value had no meaning of its own: it was the
  same as leaving the key out. On the file it still is.
- `time_key` was chosen over `longitudinal_key`.
- **`batch_key`** (the owner, 2026-12-30) names the field of the processing batch: the sequencing
  run, the extraction plate. Which one it is, is a fixed fact about how the study was done, with
  one answer for a file, and several functions need it (batch correction, the search for
  contaminants). That is the test for a key. What an analysis chooses gets none: the groups to
  compare, the variable to split by, the strata to permute within differ from one question to
  the next. The DNA concentration, the microbial load and the location get none either: few
  functions read them, and their names are conventions already (MIxS). The field is a name: an enum, a string, or a ref to
  a table of the batches, an axis of role other. A number is refused, as the run
  number 3 is not three of anything, and a program that took it for a quantity would fit a slope.
- The field that `subject_key` names is **always a ref** to an axis of role
  subject: to use the key, a file has a table of subjects, even a paired design
  with nothing known of them but their identifiers. One rule for readers, and
  the ref says which subject axis is meant.
- **The specification names no fields for the subject or the time.** The
  preferred names `subject` and `time_point` of 0.2 are gone. What MIxS calls
  such fields is for the documentation. MIxS's `collection_date` and
  `host_subject_id` stay in the list of MIxS names that sample fields follow.
- No `control_key`: controls are found by a field's name and values, below.
- No key or attribute for the reference level of a factor: it is the first
  level of the enum, always.

**Controls.** The preferred field `sample_role` of 0.2 is replaced by MIxS's
`samp_category` (MIXS:0001383), with MIxS's values, and by `neg_cont_type` and
`pos_cont_type` for what a control is made of. An established term was preferred
to one of moxi's own. `blank` becomes a negative control with a type,
`mock_community` a positive control with a type, and `pooled_qc`, which MIxS
does not have, `Other`. EMPO's `empo_1` to `empo_3` class controls too, and a
file may carry them as any other fields.

**Not accepted, or left for later.**

- *Tags for the part a field plays in an analysis* (study factor, outcome,
  covariate, block, batch, and others): dropped. The keys are already much to
  ask of most users, and nothing would read the tags. Unregistered attributes
  are allowed, so a tool may carry its own; a list is registered when something
  uses it. Vocabulary to draw on then: "study factor" (ISA-Tab, the Experimental
  Factor Ontology), a blocking variable (STATO), exposure, outcome and
  confounder (epidemiology).
- *Tags on objects*, keys without a value such as `rarefied` on a matrix (the owner,
  2026-12-30): considered and left out. A boolean attribute with a namespace, such as
  `lab:rarefied = true`, already serves; nothing would read tags; and each addition to the
  format costs four implementations: the C library with its program, the reference
  tools, and the R and the Python package.
- *Dual indexing of a matrix* (the owner, 2026-12-30), by rows and by columns, as the HDF5
  form of BIOM 2.x stores each table, with an argument `indices` to choose either or both:
  considered and left out. Turning stored rows into columns in memory is one pass over
  the stored entries. Reading by feature from disk pays only when a table does not fit in
  memory, and a single file is not the tool for that. Two copies can disagree, and would
  need a rule and a check. No named tool would read the second one. What serves instead: each
  matrix names its own row and column axis, so a feature-by-sample matrix can be stored
  as a matrix of its own, alone or beside the sample-by-feature one. An index of
  the columns could be added later as an optional section, without breaking files.
- *An axis of events* (the owner, 2026-12-30), for things that happen to a subject
  or a sample over an interval, such as a course of antibiotics. A role `event`,
  with the keys `time_end_key` and `sample_key`, was specified and implemented, and
  taken out again before any release. A format should standardize only what a tool can
  act on without asking. Every tool that compares samples needs to know the subject and the
  time; nothing yet joins samples to intervals. Adding a role later is cheap, since old
  files have none of it, and removing one is not. Until a tool reads one, such a table
  is an axis of role other with refs, and loses nothing by it. The drafted rules are in
  [plans/format-0.3.md](../plans/format-0.3.md).
- *Coverage*, by which no entries for a subject means "none" within a window and
  "not known" outside it: drafted as field attributes `covers` and `bound` on
  the subject axis and an axis attribute `complete`, and left out of 0.3
  (specification, section 20).
- *Appending to a file in place*: a file is written once. Adding a matrix or a
  table is read, add, write, which replaces the file only when it has been
  written whole; there is one call for it (section 26).

**The rule for additions** (the owner, 2026-12-30). A feature goes into the specification only
when a named tool will read it. moxi stores one kind of dataset, and is not a container for
anything. Free-form attributes are an escape hatch, which stays small and flat: scalars and short
sequences, no nesting, and no kinds of objects of one's own. Tools must not depend on them.

## 25. How the keys are read and checked (library 0.6.0)

**When.** Opening a file does not decode arrays, and the value of a key is in one. So
the rules of the keys are checked when a key is asked for (`moxi_axis_key`), by
`moxi_validate`, and by a writer that finishes. Asking for one key checks all three of the
axis and those of the file, so that nobody gets an answer from keys that contradict each
other.

**A writer can check them.** The arrays of a file are on disk when it is finished, and a
sink cannot be read back. The writer therefore remembers the arrays that hold one string,
which are the only ones that can name something. With the same means it now also refuses a
`default` that names no matrix; before, only the validation of the finished file did, when
it was asked for.

**Leaving something out.** When `moxi_add_dataset` leaves out a field that a key names, or
an axis of subjects and with it the refs to them, the key goes if no field that it names is
left. An axis that has lost its own key would fall back to that of the file, which can name
a field there that is something else, as "subject" can be a part of the body; so its key gets
a missing value, by which it has none, and the file's key stays for the other tables. Who
leaves out the attribute itself asks for the file's key, and gets it when the field can be
one. The writer adds the missing value when it finishes, so that a caller can still add another
key for the axis. So leaving something out of a valid dataset always gives a valid one.

**Plain identifiers become references** in the command-line program and in the packages,
and not in the library, which knows no table of a user. All three follow the same rules:

- A column that `subject_key` names is turned into a ref. Without an axis of
  subjects, one named `subject` is made of the identifiers in the column, the samples
  first.
- A table of subjects that somebody has given is complete: an identifier that is not in it
  is an error, and most likely a mistake in writing. (In R and Python, where tables are added
  one after the other, an axis that has nothing but identifiers still grows.)
- In R and Python, whole numbers are identifiers, too, unless the column says that it is a
  reference.

## 26. One call that adds to an existing file (library 0.6.0)

*Decided by the owner, 2026-12-30.* No change of the format: a file stays written once.

    moxi_add_matrix("study.moxi", "metabolites", m)              R
    moxi.add_matrix("study.moxi", "metabolites", m, col_ids=c)   Python
    moxi add study.moxi --matrix metabolites=metabolites.tsv     command line

- A first argument that is a path, not a dataset, means: take the path as a writer, open
  the file, add, and write to the same path. The writer comes first, so that the file which
  is read is the one that is replaced.
- `moxi_add_file` puts a file into a writer, with one more row in the history, through a
  dataset in memory that shares the arrays of the file. Every array is decoded once, to
  check it, and its compressed blocks are then copied as they are. The packages read what
  they need to check the addition: identifiers and fields, and no matrix. The new file is
  validated before it takes the place of the older one.
- The hash and `file_written` change, as for any new file. `derived_from` has the hash of the
  file before, and the history says what was added.
- What the file has stays as it is: its axes get no new entries, since its matrices, trees
  and refs would have to follow. New columns for the samples can be added from the command
  line. An addition that would change an axis, such as a medication of a subject whom the file
  does not have, is refused.
- *Not: appending in place.* It would complicate one writer with many readers, and a
  half-finished append could damage a file that the present design cannot damage.

## 27. Three ways to store a matrix (version 0.3)

*Decided by the owner, 2026-12-30.*

**The problem.** A sparse matrix left out its zeros and stored an entry for each missing
cell, with a bitmap to tell it from the others. Many matrices are the other way round: in
proteomics and metabolomics most cells of a table can be non-detects, whose value nobody
knows; of pairwise results, only some pairs were tested; and a table merged from several
studies knows nothing about the features that a study did not measure. Such a matrix took an
entry of `elem_size + 4` bytes for every cell of which nothing is known, or was dense.

**The choice.** One bit says what a sparse matrix leaves out: its zeros, or its missing
cells. With the second, zeros are stored like any other number.

- *It is storage, not meaning.* The writer picks the smallest of dense, sparse without
  zeros and sparse without missing cells, as it has always picked between two, and nobody has
  to ask for it. The same matrix stored in each way has the same values and the same missing
  cells. That is why there is no attribute for it and why the packages do not carry it from
  one file to the next.
- *No bitmap for a sparse matrix.* It leaves out one of the two, zero and missing, and only the
  other can be among the entries. So an entry of zero can stand for that other one, whichever
  it is: with implicit zero a stored zero is a missing cell, and with implicit missing it is a
  zero. A bitmap would say it twice.
- *A zero is all bytes zero.* A negative zero is a value and is stored, so that no matrix loses
  a sign by being sparse, and the test is one of bytes. Numeric comparison would have made a
  stored negative zero a missing cell, or a third thing.
- *Values read as zero, and validity says which cells are unknown.* That is the rule for
  every missing element (specification, 7.3), so a reader has the same arrays to go through in
  either case, and makes the validity from them. A program to which unknown is not zero has to
  ask, as before.
- *The price:* a writer that stores a real zero with implicit zero has made it missing, and
  nobody can tell. Before, that file was invalid. SciPy and R's Matrix package often hold
  explicit zeros, so every writer here drops them, and tests say so.

**Not: any fill value.** Zarr and TileDB let the user name the number that stands for what is
not stored. Every algorithm for sparse matrices takes it for zero, though, from a sum over a
column to a product with a vector, and so do the classes of SciPy and of R's Matrix package. A
matrix with a fill value of 1 would have to be made dense to be used at all. Zero and
"not known" are the two that such a program can deal with.

**The record.** Layout, implicit value and symmetry are three bits of one byte of flags. An
unknown bit there makes a file invalid and not unsupported, unlike elsewhere.

**In the library.** `moxi_read_matrix_dense` and `moxi_read_matrix_sparse` make `validity`,
`*missing` and `n_missing` from what is stored. The second gives the entries of the file,
counts in `n_missing` every missing cell, listed or not, and says with `implicit_missing`
what the cells are that are not listed. `moxi_read_array` gives the values of a chunk as they
are, without this. A caller who writes hands over compressed cells, with zeros and missing ones
among them or not, and `unlisted_missing` says what the others are; that is independent of
how they are stored. `moxi_cells.layout` and `moxi_cells.implicit` ask for one way, which only
tests and the text form of a file need.

**In the packages,** an ordinary matrix has `NA`, or is masked, as for any other file. Only
the sparse classes of other packages cannot say that a cell without an entry is unknown. They
come with the entries of the file, and the member `implicit` of the matrix, `"zero"` or
`"missing"`, says what the others are. In R the matrix itself also has the attribute
`moxi_implicit`, because `moxi_matrix()` returns nothing else.

## 28. Annotations: which features belong to which terms

*Decided by the owner, 2026-12-30: documentation, and nothing in the specification.*

Gene families and the terms of GO, or KEGG orthologs and pathways, are a matrix like any other:
features by terms, `value_type = "membership"`, with the terms as an axis of their own: of role
other, or of role feature with the `feature_type` `term` or `pathway` when the file also has
their abundances in the samples. A feature can belong to any number of terms, and the matrix is
sparse; when it is of type bool, its values take no space (specification, section 10.2).

- **Say whether memberships are direct or propagated.** In GO a gene is annotated to a term and
  thereby belongs to all ancestors of that term. A matrix can hold the direct annotations alone
  or those of the ancestors, too, and an enrichment test gives other results for the one than for
  the other. Nothing in the numbers tells them apart. Write it in the matrix's `description`, or
  in `method` when a program made the matrix: "GO terms of each gene family, direct annotations
  only", or "propagated to all ancestors by is_a and part_of". Name the release of the ontology,
  too.
- **Relations between terms** can be a matrix of terms by terms, over the same axis twice, whose
  `description` says which way it goes: "1 where the term of the column is a parent of the term
  of the row". A term of GO has several parents, so that a tree or a hierarchy cannot hold them.
- **moxi checks none of this.** It does not know an ontology, and cannot tell a matrix of direct
  memberships from a propagated one.

An attribute for "direct" and "propagated" was considered and left out: nothing reads it yet, and
a file without it would say as little as one does now.
