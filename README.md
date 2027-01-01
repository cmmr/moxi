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

### 1. A 16S counts matrix

```console
$ cat counts.tsv
sample  asv1    asv2    asv3
s1      120     5       0
s2      0       64      7
s3      33      0       9
s4      8       12      0
```

This command makes a moxi file from it:

```sh
moxi create study.moxi --features counts.tsv --name 16s --cols asvs
```

`--features` is for a table of measurements. In moxi, it becomes a matrix that is defined by
two **axes**: the samples, which are its rows, and the features, here ASVs, which are its
columns. `--name` and `--cols` give the matrix and the axis of its columns a name. The axis
of the samples is always called `samples`. That is the one name that moxi reserves.

moxi prints what it found in the file, and `moxi info` lists what the moxi file holds:

```console
counts.tsv: rows are the samples (4), columns are a new feature axis `asvs` (3)
```

```console
$ moxi info study.moxi
...
axes
  samples                4 samples
  asvs                   3 features

matrices
  16s                    4 x 3 (samples x asvs), uint8, dense
```

### 2. Sample metadata

```console
$ cat samples.tsv
sample  subject day     treatment
s1      anna    0       placebo
s2      anna    14      placebo
s3      ben     0       drug
s4      ben     14      drug
```

```sh
moxi add study.moxi --metadata samples.tsv
```

`--metadata` is for a table that describes things, one in each row. This one defines three
**fields** for the axis `samples`: `subject`, the name of the person; `day`, when the sample
was taken; and `treatment`, what the person received. The first column says which sample
each row is about. moxi compares it with the axes of the file, so it knows that the table is
about the samples. From here on, a field is written together with its axis, as in
`samples.day`.

```console
axes
  samples                4 samples
    fields:
      subject                string
      day                    uint8
      treatment              string
```

### 3. Taxonomic ranks

The names in this file are long. `expand -t 16` prints it as `cat` does, with wider columns:

```console
$ expand -t 16 taxonomy.tsv
asv             Domain          Phylum          Family          Genus
asv1            Bacteria        Bacteroidota    Bacteroidaceae  Bacteroides
asv2            Bacteria        Bacillota       Lachnospiraceae Blautia
asv3            Bacteria        Bacillota       Lachnospiraceae NA
```

```sh
moxi add study.moxi \
    --metadata taxonomy.tsv \
    --hierarchy Domain Phylum Family Genus
```

This file defines four fields for the axis `asvs`, one for each rank. `--hierarchy` records that
they are the levels of one classification, from the broadest to the narrowest. moxi calls this
a **hierarchy**, and this one is named `taxonomy`. A program that sums counts by family can find
the ranks in the file. `NA` is stored as a missing value.

```console
axes
  ...
  asvs                   3 features
    fields:
      Domain                 string
      Phylum                 string
      Family                 string
      Genus                  string, 1 missing
...
hierarchies
  taxonomy               over asvs: Domain, Phylum, Family, Genus
```

### 4. A phylogenetic tree

```console
$ cat tree.nwk
((asv2:0.12,asv3:0.10)0.98:0.21,asv1:0.35);
```

```sh
moxi add study.moxi --tree tree.nwk
```

This file defines a tree whose tips are the three ASVs of the axis `asvs`, with branch lengths
and one support value. Measures such as UniFrac and Faith's phylogenetic diversity need it. A
tip that is not on the axis is an error. If your tree is a larger reference tree, add `--prune`
to drop the tips that the file has no ASV for.

```console
trees
  phylogeny              over asvs, rooted, 2 internal nodes, branch lengths, support values
```

### 5. Subjects

```console
$ cat subjects.tsv
subject sex     birth_year
anna    female  1980
ben     male    1975
```

```sh
moxi add study.moxi --metadata subjects.tsv
```

```console
subjects.tsv: a new axis `subjects` (2); `samples.subject` refers to `subjects`
```

None of these identifiers is on an axis of the file, so the table defines a new one,
`subjects`, with a row for each person and the fields `sex` and `birth_year`. What is known
about a person is stored here once, and not again for each sample. The axis has the name of
the file, since the command gives no other.

`samples.subject` was text until now. All of its values are identifiers of the new axis, so
moxi turned it into a **ref**: each value now points to a row of the axis `subjects`. SQL
calls this a foreign key.

```console
axes
  samples                4 samples
    fields:
      subject                entries of axis 'subjects'
      day                    uint8
      treatment              string
  ...
  subjects               2 entries
    fields:
      sex                    string
      birth_year             uint16
```

### 6. A proteomics matrix

These are log2 intensities of two proteins. Sample `s3` was not measured, and one value of `s2`
is missing:

```console
$ cat proteins.tsv
sample  P02768  P01023
s1      18.2    15.1
s2      17.9    NA
s4      18.4    14.8
```

```sh
moxi add study.moxi --features proteins.tsv
```

This file defines a second matrix. moxi finds the samples in its rows, and makes a new axis of its
columns. Both the matrix and the new axis are called `proteins`, like the file. The matrix has
rows for three of the four samples, which `moxi info` shows as `part of 4 x 2`.

```console
matrices
  16s                    4 x 3 (samples x asvs), uint8, dense
  proteins               3 x 2 (samples x proteins), float64, dense, part of 4 x 2
```

### 7. Three runs of a metabolite panel

Each sample went through the mass spectrometer three times, which makes 12 runs. The first file
lists the runs, the second has the concentrations of two metabolites in each run, and the third
has the mean of the three runs for each sample:

```console
$ head -5 runs.tsv
run     sample  replicate
s1_1    s1      1
s1_2    s1      2
s1_3    s1      3
s2_1    s2      1
$ head -5 metabolite_runs.tsv
run     acetate butyrate
s1_1    40.6    12.3
s1_2    39.7    12.6
s1_3    40.3    12.6
s2_1    39.2    8.9
$ cat metabolites.tsv
sample  acetate butyrate
s1      40.2    12.5
s2      38.8    9.1
s3      35.1    3.3
s4      41.7    4.0
```

```sh
moxi add study.moxi \
    --metadata runs.tsv \
    --features metabolite_runs.tsv --cols metabolites \
    --features metabolites.tsv
```

```console
runs.tsv: a new axis `runs` (12); `runs.sample` refers to `samples`
```

`runs.tsv` defines an axis `runs`. Its column `sample` became a ref to the samples, so
`runs.sample` says which sample was measured. The other two files define matrices.
`metabolite_runs` has a row for each run and keeps every measurement. `metabolites` has a
row for each sample, for analysis beside the 16S counts and the proteins. Both are over one
axis, `metabolites`.

```console
axes
  ...
  runs                   12 entries
    fields:
      sample                 entries of axis 'samples'
      replicate              uint8
  metabolites            2 features

matrices
  ...
  metabolite_runs        12 x 2 (runs x metabolites), float64, dense
  metabolites            4 x 2 (samples x metabolites), float64, dense
```

### 8. Results

An ordination of the samples by their 16S counts, a table with a test for each ASV, and the
Shannon diversity of each sample:

```console
$ cat pcoa.tsv
sample  PC1     PC2
s1      -0.39   0.09
s2      0.55    -0.07
s3      -0.35   -0.15
s4      0.19    0.13
$ cat drug_effect.tsv
asv     log2fc  p_value
asv1    0.30    0.85
asv2    -0.63   0.78
asv3    0.98    0.67
$ cat alpha.tsv
sample  shannon
s1      0.17
s2      0.32
s3      0.52
s4      0.67
```

```sh
moxi add study.moxi \
    --results pcoa.tsv --cols pcs \
    --results drug_effect.tsv \
    --metadata alpha.tsv --tag result
```

```console
pcoa.tsv: a matrix; rows are the samples (4 of 4), columns are a new axis `pcs` (2)
drug_effect.tsv: a table; a new axis `drug_effect` (3); `drug_effect.asv` refers to `asvs`
alpha.tsv: fields of the samples (4 of 4)
```

`--results` is for what was computed from the data. With a name for the axis of its columns,
the ordination becomes a matrix of samples by components. Any other table, such as the one
of tests, becomes an axis of its own, with a row for each test. `drug_effect.asv` is a ref
that says which ASV a test is about. `moxi info` counts `entries` on both new axes, and not
`features`, since nothing on them was measured in the samples.

The Shannon diversity is one number for each sample, which makes it a field of `samples`.
`--tag` gives the **attribute** `result` to every field of the table, so that a program can
tell `samples.shannon` from what was recorded. The name of the attribute is your choice.

```console
axes
  samples                4 samples
    fields:
      ...
      shannon                float64
        result           true
  ...
  pcs                    2 entries
  drug_effect            3 entries
    fields:
      asv                    entries of axis 'asvs'
      log2fc                 float64
      p_value                float64

matrices
  ...
  pcoa                   4 x 2 (samples x pcs), float64, dense
```

### All in one command

`create` and `add` take any number of files. This command makes the same study in one go:

```sh
moxi create study2.moxi \
    --features counts.tsv --name 16s --cols asvs \
    --metadata samples.tsv \
    --metadata taxonomy.tsv \
    --hierarchy Domain Phylum Family Genus \
    --tree tree.nwk \
    --metadata subjects.tsv \
    --features proteins.tsv \
    --metadata runs.tsv \
    --features metabolite_runs.tsv --cols metabolites \
    --features metabolites.tsv \
    --results pcoa.tsv --cols pcs \
    --results drug_effect.tsv \
    --metadata alpha.tsv --tag result
```

The files are read from left to right, and the refs are made when all have been read. So
`samples.subject` refers to `subjects` here, too, although `samples.tsv` comes first.

### The finished file

```console
$ moxi info study.moxi
study.moxi
  format                 moxi 0.3, 3896 bytes
  sha256                 7346772d35b39e600ab7a7dcaa078ee87596c30c68213d44c288207fc5133e6b
  storage                zstd, 3615 bytes of data in 2022
  derived_from           1480b7b946cbc6d78b1f1026c00febba2fb805494e6f3f2cbf1c013d30503fc4
  file_writer            moxi-cli 0.9.0
  file_written           2027-01-01T22:19:17Z

axes
  samples                4 samples
    fields:
      subject                entries of axis 'subjects'
      day                    uint8
      treatment              string
      shannon                float64
        result           true
  asvs                   3 features
    fields:
      Domain                 string
      Phylum                 string
      Family                 string
      Genus                  string, 1 missing
  subjects               2 entries
    fields:
      sex                    string
      birth_year             uint16
  proteins               2 features
  runs                   12 entries
    fields:
      sample                 entries of axis 'samples'
      replicate              uint8
  metabolites            2 features
  pcs                    2 entries
  drug_effect            3 entries
    fields:
      asv                    entries of axis 'asvs'
      log2fc                 float64
      p_value                float64

matrices
  16s                    4 x 3 (samples x asvs), uint8, dense
  proteins               3 x 2 (samples x proteins), float64, dense, part of 4 x 2
  metabolite_runs        12 x 2 (runs x metabolites), float64, dense
  metabolites            4 x 2 (samples x metabolites), float64, dense
  pcoa                   4 x 2 (samples x pcs), float64, dense

trees
  phylogeny              over asvs, rooted, 2 internal nodes, branch lengths, support values

hierarchies
  taxonomy               over asvs: Domain, Phylum, Family, Genus

history (7 steps)
  time                   datetime
  tool                   string
  version                string
  action                 string
  parameters             string
  inputs                 lists of string
```

Each `moxi add` wrote a row of the history. The column `inputs` has the hash of the file as it
was before that step, and `derived_from` has the one from before the last step.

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
samples = ds.table("samples")                # a data frame of the sample metadata
```

## What else a file can hold

- **Pooled samples.** A field can be a list of refs. A sample that was pooled from several
  specimens lists all of them.
  ([Modelling a study](docs/modelling-a-study.md#6-pooled-samples))
- **Results.** Distance matrices and ordinations are matrices, a table of tests is an axis
  with a row for each test, and a dendrogram is a tree. The attribute `computed_from` names
  the matrices that a result was computed from. ([U6](spec/standard-usage.md#u6-results))
- **Related tables.** Medications, diagnoses and visits are axes with a field that refers to
  `subjects`. A subject can have any number of them.
  ([Modelling a study](docs/modelling-a-study.md#7-related-tables))
- **Attributes.** The file and its axes, fields, matrices, trees and hierarchies can have
  attributes with names of your choice. The format registers some names, such as `title` and
  `feature_type`, and a registered attribute must have the registered type.
  ([U2](spec/standard-usage.md#u2-attributes))
- **What the numbers are.** The attribute `unit` applies to a field or a matrix, as in
  `moxi add study.moxi --attr unit umol/L --on-matrix metabolites`.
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
moxi create hmp50.moxi --from hmp50.json --store integer
```

`biom convert` writes counts as decimal numbers, and `--store integer` turns them back into
integers. To convert a moxi file to BIOM:

```sh
moxi export hmp50.moxi --biom json --output back.json    # BIOM 1.0
moxi export hmp50.moxi --biom --output back.tsv          # classic text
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
