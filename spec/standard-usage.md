# Standard usage of moxi files

Version 0.3 (draft). This document is for those who put data into moxi files and take
them out: users, and authors of tools for a field of research. It recommends names,
attributes and ways to arrange a study, so that one program finds what another has
written. **These are recommendations.** A file that follows none of them is as valid as
one that follows them all, and a program should not refuse a file over it. There is one
exception, marked where it applies: the registered names of attributes (U2.1) and of the
columns of the history (U3.6) have fixed types.

What makes a file valid is in [development.md](development.md), and what its bytes mean
in [file-format.md](file-format.md). An **axis** is a named, ordered list of
identifiers: the row names or column names of the matrices that use it, or the row names
of a table of its own. A field of an axis is written `axis.field` here, as
`samples.treatment`, and a field of the rows or columns of a matrix `matrix.axis.field`,
as `counts.samples.depth`; [F1](file-format.md#f1-overview) says more of both.

The key words SHOULD, SHOULD NOT and MAY are used as in RFC 2119.

## U1. How to use these recommendations

Many datasets have metadata for which no standard has a term, or which cannot be
converted to one. Such data go into a file under the names that they have. Where a name
of this document fits, prefer it.

- An established term is preferred to a new one: MIxS has terms for samples and
  sequencing.
- Text SHOULD be in Unicode Normalization Form C, since names and identifiers are
  compared byte for byte.
- A date known only to the month or year is stored as a string field, not as a date.
- The first level of an enum is its reference level. There is no key for it.

## U2. Attributes

### U2.1 Keys

An attribute is a key and a value, on the file, an axis, a field, a matrix, a tree or a
hierarchy. The tables below list the keys that the format registers, each with its type.
All are optional except `file_written` and `file_writer`.

**The types are enforced.** When you use one of these keys on an object of the kind that
its table is for, the value must have the type listed there, or the file is invalid:
`title` is a string and never a number. [D13.1](development.md#d131-registered-keys) has
the rule and says what the types mean. The values are not enforced: where the table lists
some, they are a recommendation.

Any other key is your own, with a value of any type.

- The part of a key before its first `:` is its namespace. A program that keeps
  something of its own in a file SHOULD give its keys a namespace, as in `mieco:depth`,
  so that two programs do not take the same key. A person's own keys need none.
- A key SHOULD NOT differ from a registered key only by case.

### U2.2 Of the file

| Key | Type | Meaning |
|---|---|---|
| `title` | string | short name of the dataset |
| `description` | string | longer description |
| `comment` | string | free text |
| `identifier` | string | any identifier the user gives the dataset (U4.5) |
| `data_owner` | string, sequence | people or organisations the data belong to |
| `data_license` | string | license the data are released under, as an SPDX identifier |
| `data_citation` | string, sequence | how to cite the data, including persistent identifiers such as a DOI |
| `file_written` | datetime | when this file was written; required ([D15.1](development.md#d151-file_written-and-file_writer)) |
| `file_writer` | string | program that wrote this file, with its version; required ([D15.1](development.md#d151-file_written-and-file_writer)) |
| `file_author` | string, sequence | people who made this file |
| `derived_from` | string, sequence | hash ([F4.1](file-format.md#f41-the-file-hash)), in text form, of each file this one was made from directly (U4.5) |
| `default` | string | name of the matrix to use when none is named. Without it, that is the first matrix of the file ([D15.2](development.md#d152-default)) |

### U2.3 Of an axis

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
| `computed_from` | string, sequence | names of the matrices that the axis and its fields were computed from (U6) |

### U2.4 Of a field

| Key | Type | Meaning |
|---|---|---|
| `description` | string | what the field means |
| `unit` | string | unit of measurement (U4.1) |
| `ontology` | string | ontology or vocabulary the values come from |
| `tz` | string | time zone a datetime was recorded in (IANA name) |

### U2.5 Of a matrix

| Key | Type | Meaning |
|---|---|---|
| `description` | string | what the matrix holds |
| `value_type` | string | `count`, `relative_abundance`, `intensity`, `concentration`, `presence`, `membership`, `coordinate`, `distance`, `similarity`, `other` |
| `unit` | string | unit of the values (U4.1) |
| `transform` | string | `none`, `log`, `log2`, `log10`, `log1p`, `sqrt`, `clr`, `alr`, `ilr`, `rank`, `zscore`, `other` |
| `normalization` | string | `none`, `rarefied`, `total_sum`, `css`, `tmm`, `median_ratio`, `quantile`, `other` |
| `depth` | number | depth rarefied to, when `normalization` is `rarefied` |
| `method` | string | method that produced a derived matrix, such as `bray_curtis` or `pcoa` |
| `run_date` | date or datetime | when the instrument run that produced the data took place: the sequencing run, the mass-spectrometry acquisition, the plate read. Left out for matrices computed from other matrices (U4.4) |
| `computed_from` | string, sequence | names of the matrices that this one was computed from (U6) |
| `companion_of` | string | name of the matrix this one describes (U4.3) |
| `companion_role` | string | `imputed`, `below_detection`, `standard_error`, `confidence`, `detected` |

### U2.6 Of a tree

| Key | Type | Meaning |
|---|---|---|
| `description` | string | what the tree shows |
| `method` | string | how the tree was built |
| `computed_from` | string, sequence | names of the matrices that the tree was computed from (U6) |
| `source` | string | reference tree or database it came from |

### U2.7 Of a hierarchy

| Key | Type | Meaning |
|---|---|---|
| `description` | string | what the hierarchy classifies |
| `source` | string | reference database |
| `version` | string | version of that database |
| `classifier` | string | software that made the assignments |

## U3. Names

### U3.1 Axes and matrices

The axis of the samples is called `samples`. That is the one name that the format
reserves ([D8.1](development.md#d81-axis-record)). All other names are your choice, but
each axis, matrix, tree and hierarchy needs a name of its own, and the case of letters does
not tell two names apart ([D2.1](development.md#d21-names)): a matrix `proteins` can be over
the axes `samples` and `proteins_cols`, or `samples` and `uniprot`, and not over an axis
`proteins`. Fields need names of their own only within one axis. A reader finds axes of
features by their flag, and the ties between axes by the refs.

Names of axes SHOULD be in the plural, and names of fields in the singular: `subjects`,
`runs`, `asvs` and `proteins` are axes. The field `samples.subject` refers to the axis
`subjects`, and `runs.sample` to the axis `samples`. Nothing enforces this.

A matrix that was made by combining the rows of another SHOULD have a name that says
what it is of and how it was made, as `intensity_mean` for `intensity`.

### U3.2 Fields of samples

Preferred field names on the sample axis follow MIxS where a term exists
(`collection_date`, `env_broad_scale`, `env_medium`, `geo_loc_name`, `host_subject_id`).
Fields that hold the subject, the time and the batch of a sample have names of your
choice (U7.1).

### U3.3 Control samples

Control samples are marked as MIxS marks them:

| Field name | Values |
|---|---|
| `samp_category` | MIxS's sample category (MIXS:0001383): `sample`, `negative control`, `positive control`, `PCR standard`, `Other` |
| `neg_cont_type` | of a negative control, what it is (MIXS:0001321): `DNA-free PCR mix`, `distilled water`, `empty collection device`, `empty collection tube`, `phosphate buffer`, `sterile swab`, `sterile syringe` |
| `pos_cont_type` | of a positive control, what it is (MIXS:0001322), as text: a mock community, a single strain |

A sample is a negative control when its `samp_category` is `negative control`. A blank
is a negative control with a `neg_cont_type`, and a mock community a positive control
with a `pos_cont_type`. A pooled quality-control sample, for which MIxS has no value, is
`Other`.

### U3.4 Fields of features

Preferred field names on feature axes: `sequence`, `ncbi_taxid`, `length`, `formula`,
`mass_to_charge`, `retention_time`, `inchikey`.

### U3.5 Fields of results

Preferred field names on axes that hold results (U6):

| Field name | Values |
|---|---|
| `variance_explained` | of a component: its share of the total variance, from 0 to 1 |
| `eigenvalue` | of a component |
| `statistic` | of a test: the value of its statistic |
| `p_value` | of a test, before any adjustment for multiple tests |
| `p_adjusted` | of a test, after it |

### U3.6 Columns of the history

| Field name | Type | Meaning |
|---|---|---|
| `time` | datetime | when the step ran |
| `tool` | string | software that ran it |
| `version` | string | version of that software |
| `action` | string | what was done, for example the function called |
| `parameters` | string | the settings used, preferably as a JSON object |
| `citations` | list of strings | what to cite for the step, both the method and the software: each a DOI or a full reference, which may be BibTeX |
| `inputs` | list of strings | the hash ([F4.1](file-format.md#f41-the-file-hash)), in text form, of each file that the step read |
| `environment` | string | the platform and the versions of the packages that the step ran with, preferably as a JSON object |
| `duration` | number | how long the step took, in seconds |

All are optional, and you may add columns of your own with any name and type. **The types
are enforced**, as they are for attributes: a file in which one of these columns has
another type is invalid ([D14](development.md#d14-history)).

- A step is one row. `inputs` turns the list of steps into a graph: in a file that was
  made from several others, it says which step read which of them.
- `inputs` belongs to one step, and the file attribute `derived_from` (U4.5) to the whole
  file. `derived_from` lists the direct parents only. The hash of each parent SHOULD also
  be in the `inputs` of the step that read it. A program that adds to a file, and writes a
  step for it, knows the hash of the older file and puts it there without being asked,
  before those that its user lists. The `inputs` of older steps can name earlier
  ancestors, which `derived_from` leaves out.
- `inputs` lists moxi files. A file of another kind, such as a table of counts, can be
  named in `parameters`.
- An empty list says that there is nothing to list, for example a step that read no moxi
  file. A missing value says that it is not known.

### U3.7 Reasons for missing values

Preferred levels for the reasons why a value of a field is missing
([F9.4](file-format.md#f94-reasons-for-missing-values)): `not_applicable`,
`not_collected`, `not_provided`, `restricted_access`.

## U4. What the data are

### U4.1 Units

The attribute `unit` of a field or a matrix says what its numbers are measured in. UCUM
spelling, such as `mg/dL` or `ug/L`, is preferred, so that units compare across files.

### U4.2 Raw and derived values

Whether values are raw or derived is said by the matrix's `value_type`, `transform` and
`normalization` (U2.5). The feature flag does not say it, since it is of the axis and
not of a matrix: a matrix of runs and the matrix of their samples (U8) are over the same
feature axis.

### U4.3 Companion matrices

By convention a companion matrix has the same axes, maps and shape as the matrix it
describes. Readers do not check this.

The companions `detected`, `below_detection` and `imputed` say *why* a cell is missing,
or how it came by its value. The implicit value of a sparse matrix
([F10.2](file-format.md#f102-layouts)) says nothing of the kind: it is a way to store
zeros and missing cells, which are the same cells with or without it.

### U4.4 When the data were produced

When the data themselves were produced is a different question from when the file was
written, with a different answer for each assay. It is recorded on the matrix, as
`run_date`.

When the samples of one matrix were run on different days, `run_date` is left off the
matrix and given as a field of the same name on the side of the matrix that holds the
samples, such as `counts.samples.run_date`, next to fields such as the run or batch.
[D15.3](development.md#d153-run_date) has the rules for it.

When each sample was collected is a field of the sample axis, such as
`samples.collection_date`, and the time of each processing step is in the history table
(U3.6).

### U4.5 Where a dataset comes from

- `identifier` is any identifier the user wants to give the dataset: a project code, an
  accession, a name of their own. It names the dataset and not the file, so files made
  from one another, and re-encoded copies, normally carry the same `identifier` while
  each has its own hash.
- A program that writes a new file from existing ones SHOULD list their hashes in
  `derived_from`. `derived_from` lists direct parents only; earlier ancestors are found
  by following it from file to file. The history says what was done, and the `inputs` of
  each step (U3.6) say which files it read. A program that writes no step sets
  `derived_from` alone.
- A program that writes a file from others SHOULD carry their histories over: the steps of
  the parents, oldest first, and then its own. The lineage then survives when the earlier
  files are lost. Attributes of the columns go with them. When several parents have steps
  in common, because they were made from one file, these are listed once.
- Keys that begin with `file_` describe this file and are not carried over to a file
  made from it; keys that begin with `data_`, and `identifier`, describe the data and
  normally are.

## U5. Taxonomies and other classifications

A taxonomy is a hierarchy ([F12](file-format.md#f12-hierarchies)) over a feature axis.

- Writers SHOULD turn placeholder text such as `unclassified`, and rank prefixes such as
  `g__`, into missing values and bare names. Readers do not check this.
- Classifications in which an entry has several parents (GO terms, KEGG pathways) are
  stored as a sparse bool matrix between the feature axis and an axis of terms, or as a
  list field.

## U6. Results

What was computed from the matrices of a dataset is kept with the same objects as the
data:

| Result | Objects |
|---|---|
| distances | a symmetric matrix over one axis, with the `value_type` `distance` and the metric as `method` |
| an ordination | an axis, without the feature flag, with the `feature_type` `component`, whose entries are the components, and a matrix of samples by components with the `value_type` `coordinate` |
| a table of tests | an axis, without the feature flag, with an entry for each row. The columns are its fields; one of type ref ([F7.4](file-format.md#f74-logical-types)) says which feature or sample each row is about |
| a dendrogram | a tree |

A value for each sample or feature, such as a measure of diversity, is a field of that axis. The format
has no mark for results as such.

The program `moxi` makes these objects with the following options of `moxi create` and `moxi add`:

| Result | Command |
|---|---|
| distances | `--results bray.tsv`, a matrix, since the identifiers of its rows and columns are on an axis |
| an ordination | `--results pcoa.tsv --cols pcs`, a matrix over the samples and a new axis `pcs` |
| a table of tests | `--results deseq2.tsv`, an axis `deseq2`, with a ref to the feature or sample of each row |
| a dendrogram | `--results clusters.nwk`, a tree over the axis of its tips |
| a value for each sample | `--metadata alpha.tsv`; `--tag result` marks the new fields with an attribute |

It sets no registered attribute. `--attr`, for example `--attr value_type distance --on bray`, adds them.

`computed_from` lists the names of the matrices that were the direct input, in any order
and none of them missing. Each is meant as the name of a matrix of the same file. A name
that no matrix of the file has stands for one that was left out. Readers do not check
this. For files, the attribute `derived_from` (U4.5) serves the same purpose.

## U7. Subjects, times and batches

### U7.1 Fields that say whom, when and in which batch

These are ordinary fields. The format has no attribute that says which field holds the
subject, the time or the batch of a row, so a program that needs one asks its user for
the name.

- A field SHOULD have the same name on every axis where it holds the same property, so
  that `samples.date` and `medications.date` are both dates of the same kind.
- A time that is a number (a day of the study, an age, the position in a series) SHOULD
  have the field attribute `unit` (U4.1) when it has one. An enum that serves as a time
  SHOULD have ordered levels.
- A batch is a name, not a quantity: a field of batches that are numbered holds these
  numbers as text or as an enum. A file that knows more of its batches, such as their
  dates, MAY have a table of them, an axis that the field refers to.
- A subject is a name as well, under the same rule. It can be text, an enum or a ref. A
  file that knows more of its subjects, such as their age, SHOULD have a table of them,
  an axis that the field refers to.

### U7.2 Related tables

What is known of a subject does not come one row for each sample: facts that do not
change, lists, readings at their own times, and medications, of which a subject has many
or none. Each kind of thing is an axis with its fields, one entry for each thing, and
the tables are tied together by fields of type ref
([F7.4](file-format.md#f74-logical-types)):

| Axis | One entry for each | Fields, for example |
|---|---|---|
| `samples` | sample | `samples.subject` (ref to axis `subjects`), `samples.date` |
| `subjects` | individual or site | `subjects.country_of_birth`, `subjects.countries_visited` (a list), `subjects.sex` |
| `medications` | administration | `medications.subject` (ref to axis `subjects`), `medications.drug` (ref to axis `drugs`), `medications.date`, `medications.dose` |
| `drugs` | substance | `drugs.name`, `drugs.class` |

- Which medications go with which sample is a join by subject and time, made by the
  program that asks. Nothing of samples by medications is stored.
- What belongs to one sample, such as the pathology of a biopsy, has a field that is a
  ref to the sample axis.
- The entries of every axis need identifiers ([D8.1](development.md#d81-axis-record)). A
  writer MAY number those that have none, as `medication:1`, `medication:2`.
- A list in a cell is a list array ([F7.2](file-format.md#f72-physical-types)). A
  missing list is not an empty one ([F7.3](file-format.md#f73-missing-values)).
- No entries for a subject in such a table does not by itself say whether there were
  none or whether nothing is known (U9).

## U8. Samples, and what is above and below them

A study may split what it collects, and measure the parts more than once. The format has
nothing special for that: all of it is axes, refs
([F7.4](file-format.md#f74-logical-types)) and matrices.

- **The sample axis** is the set of identifiers that the feature tables of the file have
  in common. A sample is the unit that is compared.
- **What is above a sample,** such as a subject, or a specimen that several samples were
  made from, is an axis that the sample axis refers to: a field of type ref on the
  sample axis. (A ref has one value for each row, so it points from the many to the
  one.)
- **What is below a sample,** such as a run or a technical replicate, is an axis with a
  field that refers to the sample axis.
- **A matrix whose row axis is not the sample axis but refers to it is not analysed
  directly.** A reader combines its rows by sample first, and SHOULD say how. A file MAY
  hold such axes and matrices, and SHOULD also hold the matrix of one row for each
  sample, so that a reader need not choose how to combine them. Nothing in the format
  ties the two; the name says it (U3.1).

A study that splits nothing and measures once has the sample axis alone, and what is
known of a specimen or a run is in fields of the samples.

### U8.1 Several rows for one sample

A map names no entry twice ([D10.1](development.md#d101-matrix-record)), so a matrix has
at most one row for each entry of its row axis. When samples were measured more than
once, as with technical replicates, the measurements are an axis of their own, and a
field of type ref says which sample each belongs to:

| Object | Content |
|---|---|
| axis `samples` | `S1`, `S2` |
| axis `runs` | `S1_a`, `S1_b`, `S2_a` |
| field `runs.sample` | ref to axis `samples`: 0, 0, 1 |
| axis `metabolites`, with the feature flag | the features |
| matrix `intensity` | rows: axis `runs`; columns: axis `metabolites` |

Another matrix of the same file can hold one row per sample, for example the means of
the replicates.

### U8.2 Split samples and replicates

Two blood draws, each split into plasma and cells. Every sample is sequenced once and
goes through proteomics three times:

| Object | Content |
|---|---|
| axis `samples` | `B1_plasma`, `B1_cells`, `B2_plasma`, `B2_cells` |
| field `samples.fraction` | plasma, cells, plasma, cells |
| axis `draws`, above the samples | `B1`, `B2` |
| field `samples.draw` | ref to axis `draws`: 0, 0, 1, 1 |
| axis `proteomics_runs`, below the samples | `B1_plasma_1`, `B1_plasma_2`, `B1_plasma_3`, ... (12 entries) |
| field `proteomics_runs.sample` | ref to axis `samples`: 0, 0, 0, 1, ... |
| axes `taxa` and `proteins`, with the feature flag | the features |
| matrix `counts` | rows: axis `samples`; columns: axis `taxa` |
| matrix `intensity` | rows: axis `proteomics_runs`; columns: axis `proteins` |
| matrix `intensity_mean` | rows: axis `samples`; columns: axis `proteins` |

## U9. Not specified

This version does not specify the following.

- An axis of events: things that happen to a subject or a sample over an interval, such
  as a course of antibiotics. Such a table is an axis with fields that are refs (U7.2).
- How a table says what it covers, so that no entries for a subject can mean "none" and
  not "not known".
- The part a field plays in an analysis, such as study factor, outcome or covariate. A
  tool can keep it in attributes of its own (U2.1).
- A media type and a `file(1)` magic entry.
