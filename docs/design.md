# moxi design

This document says why the moxi file format, version 0.3, and its C library are the way they
are. The rules themselves are in the three documents of the [specification](../spec/README.md): how a
file is laid out ([file-format.md](../spec/file-format.md), sections F1 to F14), what readers and
writers must do ([development.md](../spec/development.md), D1 to D20) and the recommended names and
usage ([standard-usage.md](../spec/standard-usage.md), U1 to U9). Where the specification and this
document differ, the specification is right. The functions of the library are documented in
[c/moxi.h](../c/moxi.h). A field is written here as there: `sample.treatment` is a field of the axis
`sample`, and `counts.sample.depth` one of that side of the matrix `counts`.

1. [Goals and scope](#1-goals-and-scope)
2. [Data model](#2-data-model)
3. [Types](#3-types)
4. [Compression and integrity](#4-compression-and-integrity)
5. [File layout](#5-file-layout)
6. [The library](#6-the-library)
7. [Reading and writing](#7-reading-and-writing)
8. [Datasets in memory](#8-datasets-in-memory)
9. [BIOM tables](#9-biom-tables)
10. [Conformance](#10-conformance)
11. [Naming](#11-naming)
12. [Considered and left out](#12-considered-and-left-out)
13. [Open questions](#13-open-questions)

## 1. Goals and scope

### 1.1 Goals

- Store multi-omics datasets in one file: amplicon sequencing, shotgun sequencing, protein
  expression, metabolites, and similar.
- Capture what BIOM, phyloseq, rbiom and TreeSummarizedExperiment capture, plus what they leave
  out.
- Be easy to parse in base C, with no HDF5 and no other external dependency.
- Offer flexible storage types, as HDF5 does: sized integers, floats, enums, strings.
- Support compression that is vendored into the library and not linked from outside.
- Be easy to embed in other packages and other languages. The first consumer is the mieco R
  package, which builds the code in its `src/` directory without new dependencies.

### 1.2 What moxi is, and is not

moxi stores and transfers one kind of dataset in a standard form: matrices over samples and
features, and what belongs with them. It is a file format in the sense of BIOM, and is not a
general container in the sense of HDF5, XML or JSON. A program cannot define kinds of objects of
its own in it.

Free-form attributes are an escape hatch, for what a user or a tool wants to note and the format
does not know. The hatch stays small and flat: scalars and short sequences under a key, and no
nesting. Tools must not depend on them.

### 1.3 The rule for additions

A feature goes into the specification only when a named tool will read it. Each addition costs four
implementations: the C library with its program, the reference tools, and the R and the Python
package. An attribute, for example, is cheap to add later, since old files have none of it, and not
cheap to remove.

A format should standardize only what a tool can act on without asking. For example, every tool that
compares samples needs to know the subject and the time, so the format has keys for these. The
features that this rule has kept out are in section 12.

## 2. Data model

A file has axes, matrices over pairs of axes, fields (metadata columns), trees and hierarchies over
an axis, attributes, and a history. The model takes in what BIOM, phyloseq, rbiom,
TreeSummarizedExperiment, MultiAssayExperiment, AnnData, MuData, QIIME 2 artifacts, mzTab-M and
QFeatures hold.

### 2.1 Axes

An axis is an ordered list of unique identifiers, with a table of fields, attributes, trees and
hierarchies. Axes are objects of their own, defined once and referred to by matrices. Several
matrices can then share one feature axis, as TreeSummarizedExperiment does for counts, relative
abundance and transformed values.

The first axis of a file is that of the samples, shared by every matrix of samples. Any number of
others can follow. One flag says what a program cannot see for itself: whether the entries of an
axis are features, which is what is measured in samples, such as ASVs, genes, proteins or
metabolites. It is clear for everything else: subjects, components, tests, terms, medications,
readings, drugs, diagnoses.

- **The sample axis is known by its position,** so there is nothing to look up and nothing that
  could contradict it.
- **The flag is of the axis, not of a matrix.** A matrix of runs and the matrix of its samples are
  over the same feature axis. Whether values are raw or derived is said by the matrix's
  `value_type`, `transform` and `normalization`.
- **Why a flag at all.** Samples by taxa and samples by ordination components are both a matrix
  over the sample axis and another one. A program that looks for the features, to filter them, to
  draw them or to give them a taxonomy, has to tell the two apart.
- **Everything else is told by refs.** Which axis has the subjects is said by the table's subject
  field (section 2.4), and what is above or below a sample by who refers to whom (section 2.5).
- A user fills in nothing for this in most cases: the columns of a matrix are features unless
  somebody says otherwise.
- An axis need not index a matrix. It can be a table by itself (section 2.3).

### 2.2 Fields

A field is a named column with one value for each entry of its owner. An axis has fields, such as
`sample.age`, `sample.treatment`, `taxon.sequence` and `taxon.genus`. So does each side of a matrix,
for metadata that belong to one assay only, such as `counts.sample.run`, `counts.sample.depth` and
`intensity.sample.injection_order`. MuData has such fields; phyloseq and BIOM do not.

Three kinds of columns go beyond numbers and text:

- **Enums**, for categorical variables (section 3). The first level of an enum is its reference
  level, always.
- **Refs**, whose values are entries of another axis. They express gene to taxon, peptide to
  protein, a stratified feature that is a pair of gene family and species, and every relation
  between tables (section 2.3).
- **Lists**, of variable length per entry: ambiguous metabolite annotations, protein groups,
  features in several pathways, countries visited.

A field has attributes for its `description`, `unit` and `ontology`. For `unit`, UCUM spelling (such
as `mg/dL` or `ug/L`) is preferred, so that units compare across files; moxi does not check it.

### 2.3 Related tables

Samples are taken from subjects at times, and what is known of a subject does not come one row for
each sample. There are facts that do not change (country of birth), lists (countries visited),
readings at their own times (weight), and medications, treatments and symptoms, of which a subject
has many or none.

Each kind of thing is an axis with its fields, and a field of type ref ties one table to another.
This needs nothing beyond what axes, refs and lists offer anyway. Each table is a data frame in R
and in pandas, and a biopsy that belongs to a subject *and* to a sample has two refs,
`biopsy.subject` and `biopsy.sample`. Specification, section U7.2.

### 2.4 Structural keys

`subject_key`, `time_key` and `batch_key` each name the field of a table that holds the subject, the
time, or the processing batch. They are attributes of the file or of an axis. The axis's key wins,
and a file's key applies to every axis that has a field of that name. Users should set the keys on
the file and use the same field names in every table. Specification, sections D15.3 and U7.1.

The subject and the batch may each be an enum, a string or a ref to an axis. A ref is for a file
that has a table of its subjects; an enum or a string is for one that only knows which rows are of
the same subject, as a table read from a spreadsheet does.

**What gets a key.** A key is for a fixed fact about how the study was done, with one answer for a
file, that several functions need. The subject, the time and the batch are such facts. What an
analysis chooses gets no key (section 12.2).

**The subject**, when it is a ref, says which axis has the subjects, such as people or sites.

**The batch** is the sequencing run or the extraction plate. Batch correction and the search for
contaminants need it. The field is a name: an enum, a string, or a ref to a table of the batches.
A number is refused, because the run number 3 is not three of
anything, and a program that took it for a quantity would fit a slope.

**An axis can opt out.** A key of an axis with a missing value says that the axis has no such key,
although the file's names a field that it has. The file's key also reaches tables that a program
adds later and that know nothing of it. A table of results with a column of text `result.subject` would
otherwise make the file invalid, or its column would have to be renamed. Naming another field does
not help such a table, since there is none to name. On the file, a missing value is the same as no
key.

The specification names no fields for the subject or the time. A key says which field plays the
part, whatever it is called.

### 2.5 Matrices

A file stores any number of numeric matrices, each over two axes.

- **Any two axes.** The usual case is samples by features. The same mechanism covers ordination
  coordinates (sample by component), distance matrices (sample by sample), memberships in GO terms
  and KEGG pathways (feature by term), and links between omics layers (gene by taxon). These are
  `reducedDims`, `obsp` and `varp` in the Bioconductor and AnnData models.
- **Index maps.** A matrix can cover a subset of an axis. A sample missing from an assay is not a
  row of zeros.
- **Stored by row.** For samples by features this is compressed by sample, and matches a
  `dgCMatrix` with samples in columns. Reading some samples is the common request.
- **Chunks of whole rows.** A reader can load some of the samples, and a writer can stream with
  bounded memory. A chunk closes before it would pass 2^22 stored entries.
- **One element type for all chunks.** The writer narrows integers per matrix, not per chunk.
- **A symmetric flag**, for every layout, stores only the lower triangle with the diagonal.
- **A membership matrix** that is sparse and of type bool may leave out its values.
- **Replicates.** A matrix has at most one row for each entry of its row axis. Technical
  replicates are an axis of their own, with a ref that says which sample each belongs to
  (specification, section U8.1).
- **Above and below a sample.** The sample axis is the set of identifiers that the feature tables
  have in common: the unit that is compared. What several samples come from, such as a subject or a
  specimen that was split, is an axis that the sample axis refers to. What repeats
  a sample, such as its runs, is an axis that refers to the sample axis. A ref has one value for each row, so it
  points from the many to the one, and a reader sees the ties by the refs, whatever the axes and
  fields are called. A matrix of runs is not analysed directly: its rows are combined by sample
  first, and a file with such a matrix should also have the one with a row for each sample.
  Specification, section U8.

Attributes with fixed vocabularies say what the numbers are: `value_type`, `unit`, `transform`,
`normalization`. Other formats do not say whether a table holds raw counts. `companion_of` and
`companion_role` mark a matrix that describes the values of another: imputed or below-detection
flags, standard errors, confidence. The file attribute `default` names the matrix that a reader uses
when a request needs one and names none.

### 2.6 Three ways to store a matrix

A matrix is stored dense, sparse without its zeros, or sparse without its missing cells. The last is
for matrices of which little is known: in proteomics and metabolomics most cells can be
non-detects, whose value nobody knows; of pairwise results, only some pairs were tested; and a table
merged from several studies knows nothing about the features that a study did not measure. Without
it, such a matrix would take an entry for every unknown cell.

- **It is storage, not meaning.** The writer picks the smallest of the three by encoded size. The
  same matrix stored in each way has the same values and the same missing cells. That is why there
  is no attribute for it, and why the packages do not carry it from one file to the next. Only the C
  library, the command-line program and the text form of a file can ask for one way.
- **A sparse matrix has no bitmap.** It leaves out one of the two, zero and missing, and only the
  other can be among its entries. So an entry of zero stands for that other one: with implicit zero
  a stored zero is a missing cell, and with implicit missing it is a zero. A bitmap would say it
  twice.
- **Zero means all bytes zero.** A negative zero is a value and is stored, so that no matrix loses
  a sign by being sparse, and the test is one of bytes. A numeric comparison would make a stored
  negative zero a missing cell, or a third thing.
- **Values read as zero, and validity says which cells are unknown.** That is the rule for every
  missing element. A reader has the same arrays to go through in either case and makes the validity
  from them. A program to which unknown is not zero has to ask.
- **The price.** A writer that stores a real zero with implicit zero has made it missing, and
  nobody can tell. SciPy and R's Matrix package often hold explicit zeros, so every writer here
  drops them, and tests check it.

The layout, the implicit value and the symmetry are three bits of one byte of flags. An unknown bit
there makes a file invalid and not unsupported, as in the flags of an axis and unlike elsewhere.

**In the library.** `moxi_read_matrix_dense` and `moxi_read_matrix_sparse` make `validity`,
`*missing` and `n_missing` from what is stored. The second gives the entries of the file, counts in
`n_missing` every missing cell, listed or not, and says with `implicit_missing` what the cells are
that are not listed. `moxi_read_array` gives the values of a chunk as they are, without this. A
caller who writes hands over compressed cells, with zeros and missing ones among them or not, and
`unlisted_missing` says what the others are; that is independent of how they are stored.
`moxi_cells.layout` and `moxi_cells.implicit` ask for one way.

**In the packages,** an ordinary matrix has `NA`, or is masked, whichever way it is stored. Only the
sparse classes of other packages cannot say that a cell without an entry is unknown. They come with
the entries of the file, and the member `implicit` of the matrix, `"zero"` or `"missing"`, says what
the others are. In R the matrix itself also has the attribute `moxi_implicit`, because
`moxi_matrix()` returns nothing else.

### 2.7 Missing values

Missing is not zero; tables of metabolites and proteins need the difference. Any array can carry a
validity bitmap, except the values of a sparse matrix (section 2.6). NaN is a value, not a missing
element.

A field can have a second array with the reason why each value is missing, such as not collected, not
applicable or restricted.

### 2.8 Trees

A tree over an axis is stored as arrays, with a parent pointer for each node. The axis already names
its entries in order, so the tree stores no labels of tips.

- Nodes `0 .. n-1` are the axis entries, in axis order. Internal nodes follow, numbered so that
  every child comes before its parent. Bottom-up computations (Faith's PD, UniFrac) are then one
  loop with no recursion.
- The arrays are `parent`, and optionally branch lengths, labels of internal nodes and support
  values.
- The value `NONE` as the parent marks an axis entry that is not in the tree.
- Nodes with more than two children are allowed. A flag records whether the tree is rooted.
- An axis may hold several named trees. The same encoding serves dendrograms of samples.

The order of the leaves of a dendrogram, left to right, is not in a tree. The children of a node are
in the order of their numbers, which is that of the axis. A program that wants to draw the
dendrogram again in the same way stores the order as a field of the samples.

How Newick text is read is a matter of the command-line program
([c/cli/docs/newick.md](../c/cli/docs/newick.md)).

### 2.9 Hierarchies

A hierarchy is a named, ordered list of fields on an axis, for example `taxonomy = [Kingdom, Phylum,
Class, Order, Family, Genus, Species, Strain]`. The members are called levels.

- Its attributes record the reference database and its version. Each level may name a field with the
  confidence of the assignments.
- An unassigned level is a missing value and not a placeholder text, and names carry no rank
  prefixes such as `g__`. That is for writers to see to; readers do not check it.
- A value below a missing level is legal, and so is one name under different parents. Published
  taxonomies have both.
- Schemes in which an entry has several parents are not hierarchies but matrices (section 2.13).

### 2.10 Attributes

An attribute is a key and a typed value, on the file or on an axis, field, matrix, tree or
hierarchy. The value is stored in an array, and the scalar flag says whether it is one value or a
sequence. A missing value is a missing element of the array.

Section U2 of the specification registers keys, for each kind of owner, with a meaning and a type.
Any other key is the user's own, in any letters and with any value.

**Why the types are enforced.** A file in which a registered key has another type is invalid. The
other choice was that a reader treats such an attribute as the user's own. But then every program
that asks for `depth` has to look at its type first and decide what a text means there, each would
decide something else, and only some writers would tell the user of the mistake. With the rule, a
program that finds the key knows what it has. It costs users nothing, since any other name is
free. The values are not enforced: a list of `value_type` can never be complete.

**Why a key needs no namespace.** Most metadata have no term in MIxS or another vocabulary. To ask
for a conversion to one, or for a prefix on every key, is a barrier to using the format at all, and a
prefix that is there only because it must be says nothing. So the format recommends names and lets
users decide. What the rule was to protect, that a later version can register a key without changing
what an older file means, the version number protects: a key is registered only together with a new
version, and a reader applies the registry of the version that the file declares. A program that
keeps something of its own in a file should use its name as a namespace, as in
`mieco:rarefied_depth`, since it writes to the files of many people.

The names are borrowed from existing vocabularies where these have a term:

| Scope | Source | Examples |
|---|---|---|
| File | DataCite, Dublin Core, SPDX | `title`, `identifier`, `data_license`, `data_citation` |
| Fields of samples | MIxS | `collection_date`, `lat_lon`, `env_broad_scale`, `samp_category` |
| Sequencing | MIxS | `target_gene`, `pcr_primers`, `seq_meth` |
| State of a program | its own namespace | `mieco:rarefied_depth` |

File keys that describe the file begin with `file_`, and those that describe the data begin with
`data_`. The former stay behind when a file is made from another; the latter are carried over.

**Controls** are marked by MIxS's `samp_category`, with MIxS's values, and `neg_cont_type` and
`pos_cont_type` say what a control is made of. An established term is preferred to one of moxi's
own. A blank is a negative control with a type, a mock community a positive control with a type, and
a pooled quality control, which MIxS does not have, is `Other`. EMPO's `empo_1` to `empo_3` class
controls too, and a file may carry them as any other fields.

### 2.11 Identity and history

**Hash.** A file is identified by the SHA-256 of its own bytes, stored in full as its last 32 bytes
and computed over all the bytes before them, so that `head` and `sha256sum` can check it. It covers
every byte of the file. It is not an attribute and a caller cannot set it, so a reader can verify
it.

**Dates.** Every file has the attributes `file_written` and `file_writer`, which the writer fills in
when its caller does not. `file_written` is also when the file was last modified, because a file is
never edited in place. `run_date`, on a matrix, is when the instrument run that produced the data
took place.

**Dataset identifier.** `identifier` is an optional attribute with any identifier that the user wants
to give the dataset; the format puts no rule on it. It stays the same across the files of one
dataset, while each file has its own hash. A persistent identifier such as a DOI can also go in
`data_citation`.

**Provenance.** `derived_from` lists the hashes of the files that a file was made from directly. The
history is a table with one row per processing step: time, tool, version, action, parameters. QIIME 2
artifacts have this; the R structures do not.

Four more columns come from QIIME 2, whose archives hold the provenance of every ancestor with
citations and the environment of each step: `citations`, `inputs`, `environment` and `duration`.
With `inputs`, the hashes of the files that a step read, the history of a merged file is a graph and
not only a list. The columns with registered names have fixed types, for the reason that registered
keys do (section 2.10). An archive of QIIME 2 holds the records of all its ancestors; a moxi file
does when each program carries the steps of the older file over. `moxi_add_dataset` and
`moxi_add_file` do; a program that builds a file from the start has to see to it.

### 2.12 Results

What was computed from the matrices is kept with the same objects as the data. No kind of object is
for results alone.

| Result | Objects |
|---|---|
| distances | a symmetric matrix over one axis |
| an ordination | an axis for the components, which are no features, and a matrix of samples by components |
| a table of tests | an axis, not of features, with an entry for each row, and its columns as fields. A ref says which feature a row is about |
| a dendrogram | a tree |

`computed_from`, on matrices, trees and axes, lists the names of the matrices that a result was
computed from. A reader needs it to put a result next to its source, or to see that the source is
gone. A name may have no matrix: leaving a source out of a dataset is common, and the name then still
says what it was. So neither the reader nor `moxi_add_dataset` does anything about it.

`method` names the method that made a matrix, a tree or an axis of results, and the specification has
preferred names for fields such as `variance_explained` and `p_value`. The conventions are in
section U6 of the specification, and [c/tools/moxi_results.c](../c/tools/moxi_results.c) writes one
result of each kind.

Choosing samples of a dataset also chooses among the scores of an ordination and the distances. The
distances are still right. The ordination is that of all samples, not of those that are left, and
nothing in the file says so. A program leaves out what it would compute anew.

### 2.13 Annotations: which features belong to which terms

Gene families and the terms of GO, or KEGG orthologs and pathways, are a matrix like any other:
features by terms, with `value_type = "membership"`. The terms are an axis of their own. It has the
feature flag, with the `feature_type` `term` or `pathway`, when the file also has their abundances
in the samples, and otherwise not. A feature can belong to any number of terms, and the matrix is
sparse. When it is of type bool, its values take no space (specification, section F10.3).

- **Say whether memberships are direct or propagated.** In GO a gene is annotated to a term and
  thereby belongs to all ancestors of that term. A matrix can hold the direct annotations alone or
  those of the ancestors too, and an enrichment test gives other results for the one than for the
  other. Nothing in the numbers tells them apart. Write it in the matrix's `description`, or in
  `method` when a program made the matrix: "GO terms of each gene family, direct annotations only",
  or "propagated to all ancestors by is_a and part_of". Name the release of the ontology, too.
- **Relations between terms** can be a matrix of terms by terms, over the same axis twice, whose
  `description` says which way it goes: "1 where the term of the column is a parent of the term of
  the row". A term of GO has several parents, so a tree or a hierarchy cannot hold them.
- **moxi checks none of this.** It does not know an ontology, and cannot tell a matrix of direct
  memberships from a propagated one.

## 3. Types

A type has two layers.

| Layer | Members |
|---|---|
| Physical | bool, signed and unsigned integers of 8 to 64 bits, float32, float64, string, list |
| Logical | enum, date, datetime, ref |

- **Arrow's layout.** Decoded arrays follow Apache Arrow's in-memory column layout, so they can be
  handed to Arrow, NumPy or R without conversion.
- **Strings** are an offsets array plus one run of UTF-8 bytes, neither of fixed width nor
  null-terminated. ASCII is a subset of UTF-8 and has no type of its own.
- **Offsets are always 64-bit.** There are no size limits, and no "large" variants.
- **Lists** hold any type but lists.
- **Enums** are integer codes plus a string array of levels. The order of the levels and levels that
  nothing uses are preserved, and a flag marks ordered levels. An enum is a factor in R and a
  `Categorical` in pandas. A writer uses it when its input says that a field is categorical, and
  stores plain text as strings. It does not turn text into an enum because few distinct values occur.
- **Units** are an attribute of a field, not a type.

**Kinds are kept.** Whether a number is an integer or floating point is part of the data. The caller
says which it is, and a writer does not look at the values to decide. Otherwise a column would change
its type with its values, and R and Python objects would not survive a round trip. Only the width of
integers is chosen by value: the narrowest that holds them all. Doubles stay float64. The price is
size: a matrix of counts that a program holds as doubles is stored as float64, unless the program
says that they are integers.

**Few widths.** Numbers of axis entries and tree nodes are always uint32, so an axis has at most
2^32 - 2 entries. A choice of uint64 would double the code of every reader for axes that nobody has.
Sizes, offsets and lengths are 64-bit: neither files nor matrices are limited to 4 GB. Branch lengths
and support values are always float64.

## 4. Compression and integrity

Strings and identifiers make up much of a file and must compress well.

- **One codec,** zstd, so that every reader can open every file. An array may also be stored without
  a codec.
- **Each array is compressed separately,** so that metadata can be read without decompressing the
  matrices.
- **Filters** run before the codec: a byte shuffle for numbers, and a delta followed by a shuffle for
  offsets and column numbers.
- **Every block has a CRC-32** of its stored bytes in the directory. Blocks without a codec are
  covered too, and a file can be checked without decompressing it. The hash of the file (section
  2.11) covers the rest.
- **Limits.** Every block declares its decoded size, and a reader refuses what exceeds the limits of
  its caller, for one block and for the whole file. No array and no block is used twice in a file, so
  the work of reading it is bounded by the sum of its decoded sizes, which is known from the
  directory. If records could share arrays, a file of a few kilobytes could make a reader decode
  terabytes. Specification, section 5.3.

**The zstd library** is version 1.6.0, vendored from its single-file amalgamation (BSD-3-Clause)
without multithreading. The library writes at level 9. It checks the window limit of 2^27 bytes from
the header of the frame, because one-shot decoding does not enforce it. The vendored copy is the
default everywhere, so that a build needs nothing from the system and always writes the same bytes.
The build option `MOXI_SYSTEM_ZSTD` links the zstd of the system instead, 1.4.0 or later, for
distributions that patch their libraries centrally. Its files are equally valid, but not always the
same bytes: zstd 1.4.0, 1.5.4 and 1.6.0 compress differently at one level.

## 5. File layout

- **Magic number** in the style of PNG, `\x89MOXI\r\n\x1a\n`, which also detects damage by a transfer
  in text mode.
- **Little-endian** throughout, with blocks aligned to 8 bytes and 64-bit offsets. The C library
  swaps bytes when it runs on a big-endian host.
- **The directory is at the end,** so that a writer can stream blocks and write the index last.
- **Names in order.** The names of all objects follow each other in the directory in the order of the
  records, each with a zero byte after it. No reference to a name can be wrong, and nothing has to be
  kept unique. Compression takes care of keys that occur often. A reader knows what everything is
  called once it has the directory.
- **No records without an owner.** Every CHUNK record belongs to a matrix and every LEVEL record to a
  hierarchy, in the order of their owners. A reader that goes through a whole table can trust its
  records.
- **Written once.** A file is never edited in place. Adding to a file makes a new one (section 7.5).

**Versions.** The version is a major and a minor number. A reader reads only the 0.x versions that it
was written for. From 1.0 on, a minor version may add what an older reader can skip: tables without
the critical flag, fields at the end of a record, and registered keys. New codes and flags need a new
major version. A key is registered only with a new number, also while the major version is 0, since
the same key can be a user's own in an older file (section 2.10). Preferred names and recommended
values bind nobody and are added at any time.

**Two answers.** A file that breaks a rule is invalid, and one that needs a newer reader is
unsupported. Either holds for the whole file. Every flag bit and code is critical: a reader that
meets an unknown one does not guess.

**Determinism.** The same input and settings give the same decoded content, from one implementation.
Built with one version of zstd they also give the same bytes, and with them the same hash. No time is
written that the caller did not supply, except for `file_written`. Two implementations need not
produce the same file, since the numbering of arrays and blocks is the writer's choice.

## 6. The library

- **C99, one `.c` and one `.h` file,** plus the vendored codec. Consumers such as mieco copy them at a
  pinned commit. This repository holds the specification and the library.
- **No global state.** Errors are returned as codes, and the library never aborts.
- **The caller supplies input and output** (a file, a memory buffer, or functions) and may supply an
  allocator.
- **No calls into R, Python or any other host runtime.**
- **Every offset and length read from a file is checked.** Section 10 says how this is tested.

**One place for every decision.** What a writer has to decide is decided in the library: the width of
integers, dense or sparse, chunks, triangles, missing values, the types of registered keys. The
command-line program and the packages are thin on top of it: `.Call` for R, an extension module for
Python.

- *Numbers as they are.* A caller describes its memory (type, order, how missing elements are marked)
  and does not convert it. A sentinel is allowed next to the bitmap because that is how R holds `NA`.
  An integer sentinel that is also a value is an error when reading, which is how R finds out that it
  needs doubles. A reader gets numbers in the type that it asks for, and need not handle every
  stored type.
- *Never by way of double.* Integers are widened to 64 bits and doubles stay doubles, so nothing is
  rounded unless a caller reads integers as floating point.
- *Exact or refused.* When a caller asks for a stored type, a value that would change is an error
  (`MOXI_E_RANGE`), found before anything is written. Rounding to float32 is up to the caller.
- *Symmetry is up to the caller, too.* Whether a table is symmetric is a question about its content
  that each language answers in its own terms, for example for the names of rows. The library stores
  the triangle.
- *Errors by kind.* Status codes fall into six classes that the bindings turn into conditions and
  exceptions, so that no caller has to read messages.

## 7. Reading and writing

### 7.1 Several threads

Any number of threads may read from one open file at the same time. What a call returns is its own;
the message is that of the last call to fail. The complete text is at the top of `moxi.h`.

- **Nothing shared rather than something guarded.** An open file does not change. A call has its own
  decoder and its own message, on its stack, and passes them down to the functions it uses. There is
  therefore no lock that a decoding thread could hold, and none that a caller has to supply.
- **Read at a place.** `moxi_open_path` uses `pread`, and on Windows `ReadFile` with an offset, so
  that threads share no position in the file.
- **Two atomic operations.** Making a decoder takes about 15 microseconds, thirty times as long as
  decoding a small array. So a call that ends leaves its decoder in the file, and the next one takes
  it: one pointer, exchanged atomically. A failing call counts itself in and out while it copies its
  message, and leaves none when another is doing the same. GCC, Clang and MSVC have these operations
  as built-in functions, also in C99. With any other compiler decoders are not kept, and messages can
  be garbled when several threads fail at once.
- **The message is the weak place.** A pointer into the file cannot be right for several threads. A
  program that wants the message of each failure opens the file once for each thread.

`c/tests/test_threads.c` reads everything in the test files from eight threads and compares it with
what one thread reads. Continuous integration runs it on every system, and under the thread
sanitizer.

### 7.2 Several programs at one file

There is one writer at a time, with the others waiting for their turn, and any number of readers.

**Readers need no lock.** A file written by path has a temporary name in the same folder until it is
complete, and only then gets its own. Readers see the older file or the new one and nothing in
between. One that has the older file open keeps it: a replaced file lives on until it is closed.

**Writers take a lock.** `moxi_writer_open_path` takes it and holds it until the file has its name or
is given up. Without it, a program that reads a file, changes something and writes it could undo what
another has just done. The option `lock` says what happens when another writer has it: wait (the
default), fail with `MOXI_E_BUSY`, or go ahead.

- **On a file beside it,** `NAME.lock`.
- **Of the kind that ends with the program:** `flock` on POSIX systems. On Windows a file that is
  opened for one program alone is the lock, and a waiting writer asks fifty times a second.
- **Removed by the one who holds it.** A writer that has waited then holds the lock of a file that is
  gone, sees that the name leads elsewhere or nowhere, and starts again.
- **Not everywhere.** Lustre can be mounted without `flock`, as can NFS. When the system says that it
  has no locks, writers go ahead without: refusing to write on such systems would help nobody. When it
  grants locks that hold on one machine only, there is no way to know. Without a lock, each writer
  still makes a complete file, and the last one stays.
- **Only for paths.** A writer that has a sink of the caller knows no file, and has no lock.

**Replacing an open file on Windows.** Since Windows 10, NTFS can rename as POSIX has it
(`FILE_RENAME_FLAG_POSIX_SEMANTICS`), and the reader opens files so that this is allowed. Where it is
not possible, the writer tries for a second, says that another program may have the file open, and
leaves the older file as it was.

**What a program can do.** To change a file, it takes the lock first and reads the file then; nothing
of what others did in the meantime is lost. `c/tests/test_processes.c` does this with four programs.
To let several programs work at one dataset, each writes a file of its own, which can name the common
one in `derived_from`, and one program puts them together at the end.

**Not covered: a power failure.** The library does not wait for the disk (`fsync`) before it renames.
After a program ends or is killed the file is complete. After the machine loses power, some file
systems may have the new name without the content.

### 7.3 Without copies

`moxi_read_array` gives pointers into the memory of the caller of `moxi_open_memory` for a block that
has neither codec nor filter, when its bytes are as the host wants them. Blocks begin at multiples of
8, so all that matters is where the memory begins and the byte order. The CRC and the content are
still checked, because the file may come from anywhere. The checks read every byte once, but only of
arrays that are asked for.

- **Which arrays** are written that way is up to the writer's caller: `moxi_writer_set_codec` changes
  the codec for the arrays that follow.
- **The lifetime** of the memory is that of the last dataset that has something in it, which the
  caller cannot know. `release` in the options says when it is over.
- **A whole matrix** is a pointer as well when it is dense, of the wanted type and in one piece
  (`moxi_read_matrix_array`). The pieces of a matrix that a caller has lent (section 8) follow each
  other in memory, however many chunks there are. So a program that builds a dataset around its own
  matrix and hands it to another function costs that function nothing.
- **The CRC-32** goes eight bytes at a time for blocks of 16 KB and more, with tables that each call
  makes on its stack. That is six times as fast as the loop for small blocks, which matters when
  nothing is copied.

### 7.4 In pieces, and by column

**In pieces.** Readers take a range of rows, which follows the chunks. To go through a matrix chunk by
chunk takes three lines, which are in `moxi.h`, and the caller can divide the chunks among threads. A
symmetric matrix cannot be read like that: each row goes on in all later chunks.

**By column.** Compressed columns are made in two passes over the chunks, first counting and then
filling, with one chunk at a time in memory besides the result. A matrix of one chunk is decoded once.
Making compressed rows first and turning them would take three times the memory of the result, and more
time, since decoding costs less than the detour.

### 7.5 Adding to a file

A file stays written once. To add to one is to read, add, and write, which replaces the file only
when the new one is complete. There is one call for it:

    moxi_add_matrix("study.moxi", "metabolites", m)              R
    moxi.add_matrix("study.moxi", "metabolites", m, col_ids=c)   Python
    moxi add study.moxi --matrix metabolites=metabolites.tsv     command line

- A first argument that is a path, not a dataset, means: take the path as a writer, open the file,
  add, and write to the same path. The writer comes first, so that the file which is read is the one
  that is replaced.
- `moxi_add_file` puts a file into a writer, with one more row in the history, through a dataset in
  memory that shares the arrays of the file. Every array is decoded once, to check it, and its
  compressed blocks are then copied as they are. The packages read what they need to check the
  addition: identifiers and fields, and no matrix. The new file is validated before it takes the
  place of the older one.
- The hash and `file_written` change, as for any new file. `derived_from` has the hash of the file
  before, and the history says what was added. `moxi_add_file` also puts that hash into the `inputs`
  of the step, before what the caller lists: it has read the file and knows the hash, and a caller who
  had to list it would forget it.
- What the file has stays as it is, but for the next point. Its axes get no new entries, since its
  matrices, trees and refs would have to follow. An addition that would change an axis, such as a
  medication of a subject whom the file does not have, is refused. New columns for the samples can be
  added from the command line.
- A field of text, or an enum, can become a ref: a table of subjects or specimens often comes later
  than the samples that name them. `moxi_link_field` does it in a dataset in memory, where no array is
  on disk yet, and keeps the name, the place, the attributes and the reasons of the field. The command
  line has `--type field/sample/specimen=ref(specimen)` for it, R `moxi_add_ref()` and Python
  `add_ref()`. A value that is not on the axis is an error, and the file stays as it was.

### 7.6 How the structural keys are read and checked

**When.** Opening a file does not decode arrays, and the value of a key is in one. So the rules of the
keys are checked when a key is asked for (`moxi_axis_key`), by `moxi_validate`, and by a writer that
finishes. Asking for one key checks all three of the axis and those of the file, so that nobody gets
an answer from keys that contradict each other.

**A writer can check them.** The arrays of a file are on disk when it is finished, and a sink cannot
be read back. The writer therefore remembers the arrays that hold one string, which are the only ones
that can name something. With the same means it refuses a `default` that names no matrix.

**Leaving something out.** When `moxi_add_dataset` leaves out a field that a key names, or an axis of
subjects and with it the refs to them, the key goes if no field that it names is left. An axis that
has lost its own key would fall back to that of the file, which can name a field there that is
something else, as "subject" can be a part of the body. So its key gets a missing value, by which it
has none, and the file's key stays for the other tables. Who leaves out the attribute itself asks for
the file's key, and gets it when the field can be one. The writer adds the missing value when it
finishes, so that a caller can still add another key for the axis. Leaving something out of a valid
dataset always gives a valid one.

**Plain identifiers become references** in the command-line program and in the packages, and not in
the library, which knows no table of a user. All three follow the same rules:

- A column that `subject_key` names is turned into a ref, to the axis that such a column of another
  table refers to, or to the one named `subject`. Without either, an axis `subject` is made of the
  identifiers in the column, the samples first. When there are several such axes, the user has to
  say which. A column whose type the user declared as enum or string stays that.
- When something is added to a file, a field of subjects that the file has as text or as an enum
  becomes a ref if the axis of the subjects is new: it is added in the same step, or made for a column
  of a new table, and then it has the identifiers of the older field as well. Otherwise the field stays
  as it is, since subjects with no table of their own are valid (section D15.3 of the specification),
  and a step that only adds a matrix should not change it.
- A table of subjects that somebody has given is complete: an identifier that is not in it is an
  error, and most likely a mistake in writing. (In R and Python, where tables are added one after the
  other, an axis that has nothing but identifiers still grows.)
- In R and Python, whole numbers are identifiers, too, unless the column says that it is a reference.
- The numbers in a column that `batch_key` names become text.

## 8. Datasets in memory

A program such as mieco needs one object that holds counts, metadata, taxonomy, trees and results,
that every binding can pass around, that is read from a file when it is needed or built in memory, and
that becomes a file at the end. It must cost next to nothing to use: a function that wants the counts
gets a pointer to them.

**A dataset is a `moxi_file`.** A `moxi_file` has its arrays in a file, in memory, or some here and
some there, and every reading function takes it. A `moxi_writer` writes to a file or into memory, and
every function that adds something works for both. Whoever knows how to read and write a file knows
datasets.

| Function | |
|---|---|
| `moxi_writer_open_dataset`, `moxi_writer_finish_dataset` | a writer that makes a dataset in memory |
| `moxi_add_dataset` | adds all of a dataset, or all but some of it, to a writer of either kind |
| `moxi_retain` | one more owner; `moxi_close` lets go |
| `moxi_add_step` | one more row of the history |
| `moxi_link_field` | text, or an enum, becomes a ref |
| `release` in four structures | memory of the caller that is lent and not copied |

Opening, building, deriving and writing are combinations of the same steps: open a writer, add a
dataset or none, add or leave out objects, finish.

- **Never changed.** A dataset is complete when it is made. Threads can read it as they read a file,
  and an object in R or Python that holds one cannot change under another. A change is a new dataset,
  which costs a copy of the records and one count for each array.
- **Arrays with a count of their users.** An array of a dataset is an immutable buffer, or the number
  of an array in an open file. Datasets that are derived from each other share them. The counts are
  atomic, since threads can let go of datasets at any time.
- **Nothing is kept behind the caller's back.** An array that is in a file is decoded by each call
  that reads it, and the memory is the caller's. Whoever will read more than once says `load`, which
  makes a dataset with everything decoded; from then on reading an array is handing out a pointer.
- **Checked once.** What enters memory is checked as the writer checks it, or as the reader does.
  Reading it later does not check it again.
- **Used once is a rule of files.** In memory two enums can share their levels, and two matrices a
  map. A writer of a file writes such an array for each of them.
- **The same bytes.** From a file that this library has written, through a dataset, back to a file, the
  arrays go in the order of their numbers and the compressed blocks as they are. With `same_file` the
  result is the same file. It is also fast, since compression is what takes long in writing.
- **Where it comes from.** A dataset made from a file names it in `derived_from`, by its hash, and
  carries that along; a file written from it names the same file. The attributes that begin with
  `file_` are about the file and stay behind.
- **Lent memory.** The vectors of R and the arrays of NumPy have owners of their own. With `release`,
  the library uses them where they are when they are as the format wants them (the stored type, in
  rows, nothing missing under a sentinel), and copies them when not; the caller need not know which.
  It gives them back with one call.

**Choosing entries of an axis** (some samples, or all in another order) is in the library, because
everything over the axis has to follow, and there is one right way for most of it.

- *A matrix without a map* is taken apart and put together in the new order, since the caller has asked
  for a dataset whose samples are in that order. A matrix that has a map keeps its rows, and gets new
  numbers.
- *A tree* keeps the nodes above the remaining tips, also those with one child. Nothing that is
  measured along the branches changes.

**The history** has one array for each column, so a program would have to take all of them apart to
add a row. `moxi_add_step` does it, for datasets in memory only. A step has a member for each of the
registered columns, and each is a pointer, so that NULL can say that nothing is known: an empty list
of `inputs` and a `duration` of 0 are statements. What a step leaves out, and the columns of a user,
get a missing value in the new row, and a column that is new gets them in the rows before. The library
takes no time by itself, since only the caller can say whether output has to be repeatable.

`inputs` and `derived_from` list hashes, and the writer refuses anything else from its caller (section
D16.6 of the specification). It looks at each string array when it is added, up to the first element
that is no hash, because an array that has gone into a file cannot be read again. What
`moxi_add_dataset` carries over is not looked at: a reader accepts a malformed entry, and one that
another program has written should not keep anybody from adding to the file.

## 9. BIOM tables

The library reads and writes BIOM as JSON (BIOM 1.0) and as classic text.

- **A file beside the library.** `moxi_biom.c` and `moxi_biom.h` are optional, use only what `moxi.h`
  offers, and follow the rules of the library: no global state, the caller's allocator and output, a
  status and a message for every failure. A program that wants no BIOM leaves them out.
- **From text into a writer, and from a dataset into text.** Since a writer makes files and datasets
  in memory, there is one function to read, `moxi_read_biom`, and one to write, `moxi_write_biom`,
  each for both forms.
- **The whole text in memory.** JSON may have its parts in any order, so nothing is certain before the
  end. Reading takes the text, once more what the cells and metadata need, and no tree of JSON values:
  the text is checked as a whole first, and each part is then read where it is.
- **The rules for lineages** (rank prefixes, placeholder names, names of the levels) are here, and the
  command-line program uses them as well.
- **What is written can be read again,** by this library with the same result, and by the
  `biom-format` package. For the ten published tables in `testdata/biom/`, identifiers, counts and
  metadata are the same as in that package's own conversion of the originals. The one difference is
  the taxon `NA` in one table, which by the rules for lineages is a missing one.
- **Kinds stay** (section 3). `biom convert` writes counts as `"float"`, and so they are read as
  floating point unless the caller asks for integers.
- **Missing cells** have no place in BIOM. In JSON they are written as `null`, which JSON allows and
  BIOM does not mention, and in a classic table as `NA`. Zero would be a lie, and leaving them out
  would be zero.
- **HDF5** (BIOM 2.x) is recognised by its first bytes and refused, with the command that converts it.

*The command-line program* reads and writes BIOM through this file: `moxi create` takes a BIOM table in
JSON wherever it takes a table of numbers, and adds its metadata to those of other files. It has its
own reader of classic tables, since that form is one of many kinds of delimited text for the program,
which also takes commas, quotes, samples in rows and a hint at the line of a mistake. The library
reads the one form that BIOM has. The tests compare the two.

## 10. Conformance

- **Test files.** `testdata/valid/` and `testdata/invalid/` have small files for every construct and
  every rule of the specification, and `testdata/manifest.tsv` says what a reader must report for
  each. The C library, the reference tools, the R package and the Python package are all tested with
  them.
- **A second implementation.** `tools/pyref` reads and writes the format in pure Python. It was written
  from the specification alone, to show that the specification is complete, and
  `tools/crosscheck.sh` compares it with the C library.
- **Damaged input.** Continuous integration runs the tests under ASan and UBSan, and fuzzes three
  inputs with them: the reader (`c/tests/fuzz/fuzz_moxi.c`), BIOM tables (`c/tests/fuzz/fuzz_biom.c`)
  and the text that the command-line program reads (`c/cli/tests/fuzz_text.py`). The first takes valid
  files apart, damages records and decoded array data, and puts them together with correct checksums,
  so that the damage gets past the CRCs. It then opens and validates the file, reads everything in it,
  makes datasets of it and writes them. The R and Python bindings are not fuzzed.
- **A lossless text form.** `moxi export --all` writes a folder of tab-separated files plus a manifest,
  and `moxi create --from` packs it again. It allows inspection, diffs and hand editing. Its layout is
  in [c/cli/docs/text-form.md](../c/cli/docs/text-form.md).

The specification describes storage only. How Newick text is read, and the text form, are matters of the
command-line program and are in its documentation.

## 11. Naming

- Format name: moxi, read as "Multi-Omics eXperiment Interchange".
- File extension: `.moxi`.
- The R package is `moxi`. The Python module is `moxi`, and its distribution `moxi-format`, as
  `biom-format` installs `biom`.
- Checked on 2026-12-22, `moxi` is free on CRAN, Bioconductor, conda-forge and bioconda, and taken on
  PyPI, crates.io and npm. `moxifile`, `pymoxi`, `libmoxi` and `moxio` are free on PyPI, crates.io, npm
  and CRAN.

## 12. Considered and left out

These are decisions. *Deferred* marks what may come in a later version, by the rule of section 1.3.

### 12.1 Tables, axes and objects

- **Nested types** (Arrow's struct, map and union, for a list of records in a subject's cell). They
  would hold the same facts as related tables, but every reader would have to decode them, the result
  would not be a data frame in R or pandas, and a biopsy that belongs to a subject *and* to a sample
  would have no one parent.
- **Lists of lists.** Nothing needs them, and they would need a limit on nesting and a check for
  cycles.
- **Roles of an axis.** A draft gave each axis one: sample, feature, subject or other. They said
  what is known already. The sample axis is the first, and the subjects are on the axis that the
  subject field points into, so a role could only agree with that or make the file invalid. `other`
  said nothing. And they asked for more of their kind: specimen, aliquot, replicate, measurement,
  vocabulary, event. One flag stays, for features, because nothing else in a file says it: samples
  by taxa and samples by ordination components would look the same. `feature_type` cannot say it,
  since `component` is one of its values.
- **An axis of events** (*deferred*), for things that happen to a subject or a sample over an interval,
  such as a course of antibiotics, marked as such and with the keys `time_end_key` and `sample_key`.
  Every tool that compares samples needs to know the subject and the time; nothing yet joins samples to
  intervals. Until a tool reads one, such a table is an axis with refs, and loses nothing
  by it. The drafted rules are in [plans/format-0.3.md](../plans/format-0.3.md).
- **Coverage** (*deferred*), by which no entries for a subject means "none" within a window and "not
  known" outside it. It was drafted as field attributes `covers` and `bound` on the subject axis and an
  axis attribute `complete`.
- **An attribute `entity`,** to say what the entries of an axis are. Its name and `description` say it to a
  person, and no program would act on more than the feature flag and the refs.
- **The `feature_type` `test`,** for the axis of a table of tests. A ref to a feature axis and a field
  `p_value` say as much.
- **Several rows of one matrix for one sample.** Technical replicates are an axis of their own (section
  2.5).
- **A vocabulary for what is above and below a sample,** such as specimen, aliquot and run, with
  recommended names for the axes or for the fields that tie them, or a key that names the field
  which refers to the samples. A ref already says which axis it points to, so a reader walks from a
  run to its sample without being told a name. Studies differ in how many levels they have, and ISA,
  INSDC, GDC, FHIR, OBI and SDRF-Proteomics do not agree on the words, on `sample` least of all.
- **A tie between a matrix of runs and the matrix of its samples** (*deferred*), such as the mean of the
  replicates. Its name says it, until a tool needs to find the one from the other.
- **Linking an axis entry to an internal tree node** (*deferred*), as TreeSummarizedExperiment's
  `rowLinks` allows.
- **Trees as Newick strings.** The axis already names its entries in order, so arrays are enough.
- **Hierarchies by a group tag on each field,** which would lose the order, **or by parent-child links
  between fields,** which would allow branching trees of fields that nothing needs, and would need more
  validation.

### 12.2 Keys, tags and attributes

- **Keys for what an analysis chooses:** the groups to compare, the variable to split by, the strata to
  permute within. They differ from one question to the next.
- **Keys for the DNA concentration, the microbial load and the location.** Few functions read them, and
  their names are conventions already (MIxS).
- **A `control_key`.** Controls are found by a field's name and values (section 2.10).
- **A key or attribute for the reference level of a factor.** It is the first level of the enum.
- **The name `longitudinal_key`.** The key is called `time_key`.
- **Preferred names for the fields of the subject and the time.** The keys say which fields they are.
  What MIxS calls such fields is for the documentation. MIxS's `collection_date` and `host_subject_id`
  are in the list of MIxS names that sample fields follow.
- **Tags for the part a field plays in an analysis** (study factor, outcome, covariate, block, batch,
  and others). The keys are already much to ask of most users, and nothing would read the tags.
  Any attribute is allowed, so a tool may carry its own; a list is registered when something
  uses it. Vocabulary to draw on then: "study factor" (ISA-Tab, the Experimental Factor Ontology), a
  blocking variable (STATO), exposure, outcome and confounder (epidemiology).
- **Tags on objects:** keys without a value, such as `rarefied` on a matrix. A boolean attribute, such
  as `rarefied = true`, already serves, and nothing would read tags.
- **An attribute for direct and propagated memberships.** Nothing reads it yet, and a file without it
  would say as little as one does now. It is text in `description` or `method` (section 2.13).
- **Nested key-value metadata and embedded attachments.** Attributes stay small and flat (section 1.2).

### 12.3 Storage of matrices

- **Dual indexing,** by rows and by columns, as the HDF5 form of BIOM 2.x stores each table, with an
  argument `indices` to choose either or both. Turning stored rows into columns in memory is one pass
  over the stored entries. Reading by feature from disk pays only when a table does not fit in memory,
  and a single file is not the tool for that. Two copies can disagree, and would need a rule and a
  check. No named tool would read the second one. What serves instead: each matrix names its own row and
  column axis, so a feature-by-sample matrix can be stored as a matrix of its own, alone or beside the
  sample-by-feature one. An index of the columns could be added later as an optional section, without
  breaking files.
- **Reading a range of columns.** Matrices are chunked by rows only, so reading one feature decodes the
  whole matrix (specification, section D17.6).
- **Any fill value,** as Zarr and TileDB let the user name the number that stands for what is not
  stored. Every algorithm for sparse matrices takes it for zero, from a sum over a column to a product
  with a vector, and so do the classes of SciPy and of R's Matrix package. A matrix with a fill value of
  1 would have to be made dense to be used at all. Zero and "not known" are the two that such a program
  can deal with.
- **A fixed density threshold** for dense or sparse. The encoded size decides.
- **An argument of the R or the Python package that forces a way to store a matrix.** The writer picks
  the smallest.
- **A separate triangular layout.** The symmetric flag serves dense and sparse matrices alike.

### 12.4 Types, compression and file layout

- **An ASCII type, and strings of fixed width.** ASCII is a subset of UTF-8.
- **Storing whole-number doubles as integers.** See "Kinds are kept" in section 3.
- **Deflate** as the codec. Every language's standard library can read it, so readers could be written
  with no C at all, but it compresses less and decodes more slowly.
- **Plug-in filters.** A reader without the plug-in could not open the file.
- **A checksum inside the zstd frame.** It would be a third layer, next to the CRC of the block and the
  hash of the file.
- **A random UUID,** or one shaped from the digest, to identify a file. The full hash lets a reader, and
  tools that every system has, verify every byte.
- **A pool of names** with references to it in the records. References can be wrong, and a writer needs a
  hash table to keep the pool free of duplicates. **Names in ordinary string arrays** would be outside
  of the directory, in up to twelve more blocks that a reader has to fetch before it knows what anything
  is called.
- **Serving the parts of a file that an unknown code does not touch.** No reader does so.
- **Appending to or editing a file in place.** The directory is at the end, and the hash covers all the
  bytes before it, so a writer would have to take both away while others read. Files would no longer be
  complete at any moment, nor their hash a name for their content. A half-finished append could damage a
  file that the present design cannot damage.

### 12.5 The library

- **Rust.** It would add cargo and vendored crates to R package builds, and it reaches other languages
  through a C interface in any case.

For threads (section 7.1):

- **Locks from the caller,** given with the allocator. They are one more thing that every program has to
  get right, and the obvious places for them are around the decoding, which is the part that is to run in
  parallel.
- **A handle for each thread** over one directory. It needs a new function, a rule about the order in
  which handles are closed, and callers that know how many threads they have.
- **Messages in thread-local storage** would be global state. **An argument for them in every function**
  would burden the programs that have one thread.

For several programs (section 7.2):

- **Locking the target itself.** It may not exist yet, and each writer puts another file in its place, so
  that the next one would wait at a file that is gone.
- **Locking the folder.** That would keep out writers of other files in it. On Windows and over NFS it
  cannot be locked at all.
- **The temporary file as the lock,** under a fixed name, as Git has it. It would need no second file and
  leave none behind. But where locks do not work, which happens on network file systems without a word, two
  writers would then write into one file, and give it its name while the other is still at it. With names
  of their own, each makes a complete file. A lock that fails must not make things worse.
- **`fcntl` locks** are dropped when anything in the program closes the file, and do not keep two writers
  of one program apart.
- **`LockFileEx`** needs more code than a file opened for one program alone, and leaves the question of
  when the file can be deleted.
- **Several writers at once.** Appending does not suit the format (section 12.4). Merging two files that
  were derived from one is possible, but which of two fields of one name is right is a question that this
  library cannot answer. The slow part of writing, which is compression, needs no second writer to be
  shared among threads, should that be wanted one day.

For datasets in memory (section 8):

- **An object of its own,** with functions to get its axes, find a field, read a matrix and put things
  in. These are the functions of the reader and the writer, a second time.
- **A cache of decoded arrays.** It would need a lock, or a limit, or both, and a guess about what is read
  again. `load` serves instead.
- **Functions to change an object** (rename it, move it to another place in the order). Leave it out and
  add it again.
- **Joining two datasets.** Their samples would have to be matched, which is a question about the study.
  The arrays of one can be added to a writer for another with `moxi_read_array` and `moxi_add_array`,
  without a copy.
- **Choosing entries of several axes in one step.** One dataset after the other does it.
- **A new map in place of a reordered matrix,** when entries are chosen. It would copy nothing, but only
  when no entry goes.
- **Views** that remember a choice and apply it when the matrix is read. Every reading function would have
  to know them, and the format cannot store them.
- **Joining a node that has one child with that child,** when tips are left out of a tree. It needs a
  decision about two labels and two support values, and packages for trees do it in one call when it is
  wanted.
- **`moxi_add_step` for the writer of a file.** The writer has put the columns on disk by then, and holding
  them back would change the order of the arrays in every copy of a file. Making a dataset first costs
  microseconds.

For reading (sections 7.3 and 7.4):

- **Mapping files.** It is a few lines for the caller (`mmap`, `MapViewOfFile`), and what to do when a
  mapped file is cut short by another program is not for a library to decide.
- **A member for the codec in each function's structure.** It would say in five places what
  `moxi_writer_set_codec` says in one.
- **A function that goes through the chunks of a matrix.** Three lines with the existing ones do the same,
  and leave it to the caller how to divide the chunks among threads.

## 13. Open questions

1. **Converters.** Tables go to and from BIOM. Converters for phyloseq, TreeSummarizedExperiment and h5ad
   are intended and not written.
2. **The name of a Rust library,** should there be one. `moxi` is taken on crates.io.
3. **A media type and a `file(1)` magic entry** for moxi files.
