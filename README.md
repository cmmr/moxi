# moxi

**A file format for multi-omics studies**

A moxi file holds the matrices of a study, such as 16S counts and protein intensities,
together with the metadata of its samples and features, trees, taxonomies and results. The
tables in the file refer to each other, so a program can tell which sample a row belongs to
and which subject the sample came from. This repository has the specification, a C library,
a command-line program, and packages for R and Python.

> **Status: draft, version 0.3.** The format can still change in ways that make older files
> unreadable. Keep your source tables.

[Build a study](#building-a-study-one-piece-at-a-time) ·
[What else a file can hold](#what-else-a-file-can-hold) ·
[Coming from BIOM](#coming-from-biom) ·
[Install and use](#install-and-use) ·
[Where to read more](#where-to-read-more)

## Building a study, one piece at a time

This example has four samples from two people. It starts with a table of 16S counts and
adds one kind of data in each step. To run it yourself, [install](#install-and-use) the
program `moxi` and work in a copy of the folder [docs/example](docs/example), which has the
input files and all commands in `build.sh`:

```sh
cp -r docs/example study
cd study
```

Three terms are used throughout. An **axis** is a table with one row for each sample, ASV or
other entry. A **field** is a column of an axis, written `axis.field`: `sample.day` is the
field `day` of the axis `sample`. A **matrix** has the entries of one axis as rows and those
of another as columns.

### 1. A 16S counts matrix

`counts.tsv` has a row for each sample and a column for each ASV:

| sample | asv1 | asv2 | asv3 |
|---|---|---|---|
| s1 | 120 | 5 | 0 |
| s2 | 0 | 64 | 7 |
| s3 | 33 | 0 | 9 |
| s4 | 8 | 12 | 0 |

```sh
moxi create -o study.moxi --matrix 16s:sample,asv=counts.tsv \
    --attr matrix/16s/value_type=count
```

`16s:sample,asv` gives the name of the matrix, of the axis of its rows and of the axis of
its columns. The attribute `value_type` records that the numbers are counts. `moxi info`
lists what the file holds:

```console
$ moxi info study.moxi
axes
  sample                 4 samples
  asv                    3 features

matrices
  16s                    4 x 3 (sample x asv), uint8, dense
    value_type           count
```

### 2. Sample metadata

`samples.tsv` says when each sample was taken and what the person received:

| sample | day | treatment |
|---|---|---|
| s1 | 0 | placebo |
| s2 | 14 | placebo |
| s3 | 0 | drug |
| s4 | 14 | drug |

```sh
moxi add study.moxi --samples samples.tsv
```

Each column becomes a field of the axis `sample`. Rows are matched to the samples in the
file by their identifiers.

```console
axes
  sample                 4 samples
    fields:
      day                    uint8
      treatment              string
```

### 3. Taxonomic ranks

`taxonomy.tsv` has a column for each rank:

| asv | Domain | Phylum | Family | Genus |
|---|---|---|---|---|
| asv1 | Bacteria | Bacteroidota | Bacteroidaceae | Bacteroides |
| asv2 | Bacteria | Bacillota | Lachnospiraceae | Blautia |
| asv3 | Bacteria | Bacillota | Lachnospiraceae | NA |

```sh
moxi add study.moxi --features asv=taxonomy.tsv \
    --hierarchy asv:taxonomy=Domain,Phylum,Family,Genus
```

The ranks become fields of the axis `asv`. The **hierarchy** `taxonomy` records that these
four fields are the levels of one classification, from the broadest to the narrowest, so a
program that sums counts by family can find the ranks in the file.

```console
axes
  ...
  asv                    3 features
    fields:
      Domain                 string
      Phylum                 string
      Family                 string
      Genus                  string, 1 missing
...
hierarchies
  taxonomy               over asv: Domain, Phylum, Family, Genus
```

### 4. A phylogenetic tree

`tree.nwk` has the three ASVs as tips, with branch lengths and one support value:

```text
((asv2:0.12,asv3:0.10)0.98:0.21,asv1:0.35);
```

```sh
moxi add study.moxi --tree asv=tree.nwk
```

Measures such as UniFrac and Faith's phylogenetic diversity need this tree. Its tips are the
entries of the axis `asv`, and a tip that is not on the axis is an error. If your tree is a
larger reference tree, `--prune-trees` drops the tips that the file has no ASV for.

```console
trees
  phylogeny              over asv, rooted, 2 internal nodes, branch lengths, support values
```

### 5. Subjects

The four samples come from two people. What is known about a person goes into an axis of its
own, `subject`, where it is stored once. A new field, `sample.subject`, says which person
each sample came from.

**`subject`** (`subjects.tsv`)

| subject | sex | birth_year |
|---|---|---|
| anna | female | 1980 |
| ben | male | 1975 |

**`sample`** (`sample_subjects.tsv`, the new field)

| sample | subject |
|---|---|
| s1 | anna |
| s2 | anna |
| s3 | ben |
| s4 | ben |

```sh
moxi add study.moxi --subjects subjects.tsv --samples sample_subjects.tsv \
    --subject-key subject --time-key day
```

`sample.subject` is a **ref**: each value is an entry of the axis `subject`. SQL calls this a
foreign key. `--subject-key` and `--time-key` record which fields hold the subject and the
time, so that a program can pair the samples of each person and put them in order.

```console
axes
  sample                 4 samples
    fields:
      day                    uint8, the `time_key`
      treatment              string
      subject                entries of axis 'subject', the `subject_key`
  ...
  subject                2 entries
    fields:
      sex                    string
      birth_year             uint16
```

### 6. A proteomics matrix

`proteins.tsv` has log2 intensities of two proteins. Sample `s3` was not measured, and one
value of `s2` is missing:

| sample | P02768 | P01023 |
|---|---|---|
| s1 | 18.2 | 15.1 |
| s2 | 17.9 | NA |
| s4 | 18.4 | 14.8 |

```sh
moxi add study.moxi --matrix protein:sample,protein=proteins.tsv \
    --attr matrix/protein/value_type=intensity --attr matrix/protein/transform=log2
```

The matrix has a feature axis of its own, `protein`, and shares the axis `sample` with the
16S counts. It has rows for three of the four samples, which `moxi info` shows as
`part of 4 x 2`. `NA` is stored as a missing value.

```console
matrices
  16s                    4 x 3 (sample x asv), uint8, dense
    value_type           count
  protein                3 x 2 (sample x protein), float64, dense, part of 4 x 2
    transform            log2
    value_type           intensity
```

### 7. Three runs of a metabolite panel

Each sample went through the mass spectrometer three times. The 12 runs are an axis `run`,
and the field `run.sample` refers to the sample that was measured. `runs.tsv` begins like
this:

| run | sample | replicate |
|---|---|---|
| s1_1 | s1 | 1 |
| s1_2 | s1 | 2 |
| s1_3 | s1 | 3 |
| s2_1 | s2 | 1 |

`metabolite_runs.tsv` has the concentrations of two metabolites in each run.
`metabolite_means.tsv` has the mean of the three runs for each sample.

```sh
moxi add study.moxi --axis run:other=runs.tsv --type 'field/run/sample=ref(sample)' \
    --matrix metabolite_runs:run,metabolite=metabolite_runs.tsv \
    --matrix metabolite:sample,metabolite=metabolite_means.tsv \
    --attr matrix/metabolite_runs/unit=umol/L --attr matrix/metabolite/unit=umol/L \
    --attr matrix/metabolite/computed_from=metabolite_runs
```

`run:other` declares that the runs are neither samples nor features. The matrix
`metabolite_runs` keeps every measurement, and the matrix `metabolite` has one row for each
sample, for analysis beside the 16S counts and the proteins.

### The finished file

```console
$ moxi info study.moxi
study.moxi
  format                 moxi 0.3, 3256 bytes
  sha256                 0f61840fe1c2951b8d5803ff9fa05528c6f879ecc2aa0b673781eb0018d1f5ce
  storage                zstd, 2011 bytes of data in 1410
  derived_from           e745771791db50614e921e974632975bd7fbbc3187824a2e8a8d13e9f304af4e
  file_writer            moxi-cli 0.7.0
  file_written           2026-12-31T23:35:31Z
  subject_key            subject
  time_key               day

axes
  sample                 4 samples
    fields:
      day                    uint8, the `time_key`
      treatment              string
      subject                entries of axis 'subject', the `subject_key`
  asv                    3 features
    fields:
      Domain                 string
      Phylum                 string
      Family                 string
      Genus                  string, 1 missing
  subject                2 entries
    fields:
      sex                    string
      birth_year             uint16
  protein                2 features
  run                    12 entries
    fields:
      sample                 entries of axis 'sample'
      replicate              uint8
  metabolite             2 features

matrices
  16s                    4 x 3 (sample x asv), uint8, dense
    value_type           count
  protein                3 x 2 (sample x protein), float64, dense, part of 4 x 2
    transform            log2
    value_type           intensity
  metabolite_runs        12 x 2 (run x metabolite), float64, dense
    unit                 umol/L
  metabolite             4 x 2 (sample x metabolite), float64, dense
    computed_from        metabolite_runs
    unit                 umol/L

trees
  phylogeny              over asv, rooted, 2 internal nodes, branch lengths, support values

hierarchies
  taxonomy               over asv: Domain, Phylum, Family, Genus

history (6 steps)
  time                   datetime
  tool                   string
  version                string
  action                 string
  parameters             string
  inputs                 lists of string
```

Each `moxi add` wrote a row of the history. `derived_from` is the hash of the file as it was
before the last step.

In R:

```r
library(moxi)

x       <- moxi_read("study.moxi")
counts  <- moxi_matrix(x, "16s")    # a matrix with the samples as rows
samples <- moxi_fields(x)           # a data frame of the sample metadata
```

In Python:

```python
import moxi

ds = moxi.read("study.moxi")
counts = ds.matrix("16s").to_dataframe()    # a data frame with the samples as rows
samples = ds.table("sample")                # a data frame of the sample metadata
```

## What else a file can hold

- **Pooled samples.** A field can be a list of refs. A sample that was pooled from several
  specimens lists all of them.
  ([Modelling a study](docs/modelling-a-study.md#6-pooled-samples))
- **Results.** Distance matrices and ordinations are matrices, a table of tests is an axis
  with a row for each test, and a dendrogram is a tree. The attribute `computed_from` names
  the matrices that a result was computed from. ([U6](spec/standard-usage.md#u6-results))
- **Related tables.** Medications, diagnoses and visits are axes with a field that refers to
  `subject`. A subject can have any number of them.
  ([Modelling a study](docs/modelling-a-study.md#7-related-tables))
- **Attributes.** The file and its axes, fields, matrices, trees and hierarchies can have
  attributes with names of your choice. The format registers some names, such as `title` and
  `feature_type`, and a registered attribute must have the registered type.
  ([U2](spec/standard-usage.md#u2-attributes))
- **What the numbers are.** The attribute `unit` applies to a field or a matrix.
  `value_type`, `transform` and `normalization` record whether a matrix holds counts,
  relative abundances or intensities, and how they were processed.
  ([U2.5](spec/standard-usage.md#u25-of-a-matrix))
- **Missing values.** Fields of every type and all matrices can have missing values, which
  are distinct from zero and from empty text. A field can also store the reason for each
  missing value, such as `not_collected`.
  ([U3.7](spec/standard-usage.md#u37-reasons-for-missing-values))
- **Several trees and hierarchies.** An axis can have any number of both, for example the
  taxonomies of two reference databases.
  ([F11](spec/file-format.md#f11-trees), [F12](spec/file-format.md#f12-hierarchies))
- **History.** Each processing step is a row with the time, the software and its version,
  the settings, what to cite, the hashes of the files it read, the environment and the
  duration. ([U3.6](spec/standard-usage.md#u36-columns-of-the-history))
- **A content hash.** A file ends with the SHA-256 of all bytes before it, which
  `moxi validate` checks. The attribute `derived_from` lists the hashes of the files that a
  file was made from. ([F4.1](spec/file-format.md#f41-the-file-hash))
- **Dense and sparse matrices.** A sparse matrix leaves out its zeros or its missing cells.
  The library picks the layout that needs the least space.
  ([F10.2](spec/file-format.md#f102-layouts))
- **Number types.** Matrices and fields hold integers of 8 to 64 bits, float32, float64 or
  true/false values. Integers are not converted to floating point.
  ([F7.2](spec/file-format.md#f72-physical-types))
- **Compression.** Data are compressed with Zstandard, which every reader of the format
  includes. The ten BIOM 2.1 files in [testdata/biom](testdata/biom) have 6.9 MB together,
  and the same five studies as moxi files have 2.1 MB.
  ([F5.2](spec/file-format.md#f52-codecs-and-filters))
- **All data inside the file.** The format has no way to refer to data in another file.
  ([D18](spec/development.md#d18-files-that-cannot-be-trusted))

## Coming from BIOM

moxi reads BIOM as JSON (BIOM 1.0) and as a classic text table. Convert an HDF5 file (BIOM
2.x) to JSON first:

```sh
biom convert --to-json -i hmp50.biom -o hmp50.json
moxi create -o hmp50.moxi hmp50.json --store integer
```

`biom convert` writes counts as decimal numbers, and `--store integer` turns them back into
integers. To convert a moxi file to BIOM:

```sh
moxi export hmp50.moxi --biom=json -o back.json    # BIOM 1.0
moxi export hmp50.moxi --biom -o back.tsv          # classic text
```

Identifiers, values, sample and feature metadata and the taxonomy are converted in both
directions. The [command-line guide](c/cli/README.md#biom-tables) has the details.

### What moxi can hold that BIOM can't

- **Named taxonomic ranks.** BIOM stores a lineage as a list of strings. In moxi each rank
  is a field with a name, and can have confidence values.
- **Any number of classifications.** BIOM 2.1 describes two, `taxonomy` and `KEGG_Pathways`.
- **Trees tied to the features.** BIOM 1.0 describes no tree, and BIOM 2.1 stores one as
  Newick text. In moxi the tips of a tree are entries of the feature axis.
- **Tables of subjects, specimens or medications** that the samples refer to. BIOM has one
  record of metadata for each sample and each feature.
- **Several matrices over the same samples**, each with its own features.
- **More types of fields:** dates and times, categories with ordered levels, refs, lists of
  any of these, and missing values with reasons.
- **Which field is the subject, the time or the batch.**
- **Results:** distances, ordinations, tables of tests and dendrograms.
- **What the numbers are:** counts, relative abundances or intensities, their unit, and how
  they were transformed and normalized.
- **A history** of the processing steps, with settings and citations. BIOM records the
  program that wrote the file and the date.
- **Missing cells**, which BIOM does not describe.
- **Integer matrices.** BIOM 2.1 stores every value as float64.
- **Every reader can open every file.** Zstandard is part of the format and comes with the
  library. BIOM 2.1 is built on HDF5, where newer codecs such as zstd are
  [plugins](https://github.com/HDFGroup/hdf5_plugins) that each computer has to install, and
  the BIOM description doesn't say which a reader must have. A BIOM 2.1 file written with
  zstd failed to open in `biom-format` 2.1.18 without the plugin.
- **Less to trust.** The reader is one C file and a bundled copy of Zstandard, with no HDF5
  library or plugins to keep up to date. A moxi file can't point to data outside itself. An
  HDF5 file can, through
  [external storage and external links](https://support.hdfgroup.org/documentation/hdf5/latest/_h5_d__u_g.html),
  and `biom-format` 2.1.18 followed them: it returned text from another file as sample names.
  That matters to any site that accepts uploads.

[Modelling a study](docs/modelling-a-study.md#compared-with-other-formats) has a table that
compares moxi with BIOM, h5ad and text files.

## Install and use

Nothing is on CRAN, PyPI or conda yet, so install from this repository. You need a C
compiler. The package called `moxi` on PyPI is a different project.

**Command line**

```sh
git clone https://github.com/cmmr/moxi && cd moxi
make -C c moxi                     # makes build/moxi
export PATH="$PWD/build:$PATH"     # so that the shell finds it
moxi help
```

**R** (4.0 or later)

```r
remotes::install_github("cmmr/moxi", subdir = "r")
```

```r
library(moxi)
counts <- matrix(c(5L, 0L, 3L, 9L), 2, dimnames = list(c("s1", "s2"), c("asv1", "asv2")))
moxi_write(counts, "small.moxi")
```

**Python** (3.9 or later, with NumPy; pandas and SciPy are optional)

```sh
pip install "moxi-format @ git+https://github.com/cmmr/moxi#subdirectory=python"
```

```python
import moxi, pandas as pd
counts = pd.DataFrame([[5, 3], [0, 9]], index=["s1", "s2"], columns=["asv1", "asv2"])
moxi.write(moxi.Dataset({"16s": counts}), "small.moxi")
```

**C** (C99). Copy `c/moxi.h`, `c/moxi.c` and `c/vendor/zstd/` into your project:

```c
#include <stdio.h>
#include "moxi.h"

int main(void)
{
    moxi_file *f;
    moxi_matrix m;
    if (moxi_open_path("study.moxi", NULL, &f) != MOXI_OK) return 1;
    if (moxi_get_matrix(f, moxi_find_matrix(f, "16s", 3), &m) == MOXI_OK)
        printf("%d samples, %d features\n", (int)m.n_rows, (int)m.n_cols);
    moxi_close(f);
    return 0;
}
```

```sh
gcc -Imoxi/c -Imoxi/c/vendor/zstd show.c moxi/c/moxi.c moxi/c/vendor/zstd/zstd.c -lm -o show
```

## Where to read more

The specification has three documents:

| Document | For |
|---|---|
| [spec/standard-usage.md](spec/standard-usage.md) | people who put data into files: recommended names, units and layouts |
| [spec/file-format.md](spec/file-format.md) | people who want to know what each byte of a file means |
| [spec/development.md](spec/development.md) | people who write their own reader or writer: the rules for valid files and for programs |

The guides:

| Document | Contents |
|---|---|
| [docs/modelling-a-study.md](docs/modelling-a-study.md) | how to arrange batches, split specimens, replicates, pooled samples and related tables, with commands |
| [docs/design.md](docs/design.md) | the reasons for the decisions about the format and the library |
| [c/cli/README.md](c/cli/README.md) | the command-line program; `moxi help` lists all options |
| [r/README.md](r/README.md) | the R package |
| [python/README.md](python/README.md) | the Python package |
| [c/README.md](c/README.md) | the C library, and how to build and test it |

## Licence

MIT, see [LICENSE](LICENSE). The bundled Zstandard and the test datasets have their own
licences, which are kept beside them. Please report problems and ask questions as
[issues](https://github.com/cmmr/moxi/issues).
