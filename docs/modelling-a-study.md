# Modelling a study

How to arrange a study in a moxi file, from one count table to pooled samples and
technical replicates. Each example shows its input files, the command and what
`moxi info` says about the result. The R and Python packages can build the same files, as
[an example below](#the-same-in-r-and-python) shows.

The [README](../README.md#building-a-study-one-piece-at-a-time) builds one small study step
by step with `moxi add`. The examples here have their own input files.

Input files are shown with `cat`, or with `expand -t 12` (or another number) where the columns
need more room to line up.

These are the sections, and the study that each is about:

| Section | Use it when |
|---|---|
| [1](#1-one-table-and-its-metadata) | you have one count table |
| [2](#2-subjects-times-and-batches) | you took several samples from each subject, or had several batches |
| [3](#3-several-omics) | you measured the same samples in several ways |
| [4](#4-specimens-split-into-samples) | one specimen became several samples |
| [5](#5-technical-replicates) | one sample was measured several times |
| [6](#6-pooled-samples) | several specimens became one sample |
| [7](#7-related-tables) | you have lists of medications, diagnoses or visits |
| [8](#8-results-beside-the-data) | you want to keep distances or ordinations |
| [9](#9-where-the-data-came-from) | you want to record what was done |

[A table at the end](#compared-with-other-formats) compares moxi with BIOM, h5ad and text
files.

## 1. One table and its metadata

This is what a BIOM file holds.

```text
samples ──── counts ──── asvs
```

```console
$ cat counts.tsv
#OTU ID s1      s2      s3      s4      taxonomy
asv1    120     0       33      8       d__Bacteria; p__Bacteroidota; g__Bacteroides
asv2    5       64      0       12      d__Bacteria; p__Bacillota; g__Blautia
asv3    0       7       9       0       d__Bacteria; p__Bacillota; g__
```

```console
$ cat samples.tsv
sample  subject day     treatment
s1      anna    0       placebo
s2      anna    14      placebo
s3      ben     0       drug
s4      ben     14      drug
```

```sh
moxi create study.moxi \
    --from counts.tsv --cols asvs \
    --metadata samples.tsv
```

`--from` reads a BIOM table, which has the samples in its columns and the taxonomy in its last one.
In moxi, the table of counts is a **matrix** defined by two **axes**: the samples, and the ASVs.
The matrix is called `counts`, like the file. The axis of the samples is always called `samples`,
and `--cols` gives the other axis the name `asvs`.

`samples.tsv` defines three **fields** for the axis `samples`: `subject`, `day` and `treatment`. A
field is written together with its axis, as in `samples.day`.

```console
axes
  samples                4 samples
    fields:
      subject                string
      day                    uint8
      treatment              string
  asvs                   3 features
    fields:
      Domain                 string
      Phylum                 string
      Genus                  string, 1 missing

matrices
  counts                 4 x 3 (samples x asvs), uint8, dense

hierarchies
  taxonomy               over asvs: Domain, Phylum, Genus
```

The column `taxonomy` became three fields of the axis `asvs`, and the empty genus `g__` a
missing value. Add `--tree tree.nwk` for a phylogeny of the ASVs.

## 2. Subjects, times and batches

Here `samples.subject` is only a label. When you know more about your subjects, give them a
table of their own, so that each fact is stored once:

```text
subjects ◄── samples.subject
```

```console
$ cat subjects.tsv
subject sex     birth_year
anna    female  1980
ben     male    1975
```

```sh
moxi create study.moxi \
    --from counts.tsv --cols asvs \
    --metadata samples.tsv \
    --metadata subjects.tsv
```

```console
counts.tsv: a BIOM table; its columns are the samples (4), its rows are a new feature axis `asvs` (3)
samples.tsv: fields of the samples (4 of 4); `samples.subject` refers to `subjects`
subjects.tsv: a new axis `subjects` (2)
```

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

`--metadata` takes any table about things, one in each row. The identifiers in `samples.tsv` are those
of the samples, so its columns became fields of `samples`. Those in `subjects.tsv` are on no axis, so
the table made a new one, `subjects`, with a row for each person.

Every value of `samples.subject` is an identifier of `subjects`, so moxi made it a **ref**: each value
points to one of these rows. In SQL, it is a foreign key to `subjects`. This happens at the end of the
command, whatever the order of the files. `--no-refs` after a file keeps its columns as text.

The time and the batch of a sample are ordinary fields, such as `samples.day`.

The table of subjects can also come later. For the file of section 1, in which
`samples.subject` is text, this command adds the table and turns the field into the same ref:

```sh
moxi add study.moxi --metadata subjects.tsv
```

If you know SQL, this table shows what corresponds to what. moxi has no query language.

| SQL | moxi |
|---|---|
| table | an axis and its fields, such as `samples` or `subjects` |
| primary key | the identifiers of the axis |
| column with a type | a field: integers, floats, text, true/false, dates, lists |
| `ENUM` | an enum: text with a fixed set of levels, which can be ordered |
| `NULL` | a missing value, in a field of any type |
| foreign key | a field that is a ref to another axis |

## 3. Several omics

Each assay is a matrix with features of its own. All of them share the samples:

```text
           ┌── 16s ─────────── asvs
samples ───┼── proteins ────── proteins
           └── metabolites ─── metabolites
```

```console
$ cat proteins.tsv
sample  P02768  P01023
s1      18.2    15.1
s2      17.9    NA
s4      18.4    14.8
```

```console
$ cat metabolites.tsv
sample  acetate butyrate
s1      40.2    12.5
s2      38.8    9.1
s3      35.1    3.3
s4      41.7    4.0
```

```sh
moxi create study.moxi \
    --from counts.tsv --name 16s --cols asvs \
    --metadata samples.tsv \
    --metadata subjects.tsv \
    --features proteins.tsv \
    --features metabolites.tsv \
    --attr value_type count --on 16s \
    --attr unit umol/L --on-matrix metabolites
```

```console
matrices
  16s                    4 x 3 (samples x asvs), uint8, dense
    value_type           count
  proteins               3 x 2 (samples x proteins), float64, dense, part of 4 x 2
  metabolites            4 x 2 (samples x metabolites), float64, dense
    unit                 umol/L
```

`--features` is for a table of measurements. moxi finds the samples in the first column of
`proteins.tsv` and `metabolites.tsv`, and makes an axis of the other columns. The matrix and the
axis both have the name of the file, so the unit is given to the matrix with `--on-matrix`.

Sample `s3` has no proteins, so that matrix covers three of the four samples. `NA` in the
table is a missing cell. Neither turns into a zero. A program that isn't told which matrix to use
takes the first one, here `16s`. `moxi add study.moxi --attr default proteins` names another.

## 4. Specimens split into samples

You drew blood twice, and split each draw into plasma and cells. The sample is the unit
that you measure and compare, so the draw is a table *above* the samples:

```text
subjects ◄── specimens.subject
             specimens ◄── samples.specimen
```

```console
$ expand -t 12 fractions.tsv
sample      specimen    fraction
B1_plasma   B1          plasma
B1_cells    B1          cells
B2_plasma   B2          plasma
B2_cells    B2          cells
```

```console
$ expand -t 10 specimens.tsv
specimen  subject   date
B1        anna      2026-01-05
B2        ben       2026-01-06
```

```sh
moxi create fractions.moxi \
    --metadata fractions.tsv \
    --metadata specimens.tsv
```

```console
axes
  samples                4 samples
    fields:
      specimen               entries of axis 'specimens'
      fraction               string
  specimens              2 entries
    fields:
      subject                string
      date                   date
```

The first table of a new file gives it its samples, and `samples.specimen` became a ref to the axis that
the second one made. The name `specimens` is your choice: `draws` or
`biopsies` works as well.

## 5. Technical replicates

Each sample went through the instrument twice. The runs are a table *below* the samples,
and the raw matrix is over the runs:

```text
samples ◄── runs.sample
runs    ──── intensities ─── proteins
samples ──── means ───────── proteins
```

```console
$ cat runs.tsv
run     sample  plate
s1_a    s1      p1
s1_b    s1      p2
s2_a    s2      p1
s2_b    s2      p2
```

```console
$ cat intensities.tsv
run     P02768  P01023
s1_a    18.2    15.1
s1_b    18.4    15.3
s2_a    17.9    NA
s2_b    17.7    14.8
```

```console
$ cat means.tsv
sample  P02768  P01023
s1      18.3    15.2
s2      17.8    14.8
```

```sh
moxi create runs.moxi \
    --features means.tsv --cols proteins \
    --metadata runs.tsv \
    --features intensities.tsv \
    --attr computed_from intensities --on means
```

```console
axes
  samples                2 samples
  proteins               2 features
  runs                   4 entries
    fields:
      sample                 entries of axis 'samples'
      plate                  string

matrices
  means                  2 x 2 (samples x proteins), float64, dense
    computed_from        intensities
  intensities            4 x 2 (runs x proteins), float64, dense
```

The column `sample` of `runs.tsv` became a ref to the samples. moxi then finds the runs in the rows of
`intensities.tsv`, and the proteins in its columns. The runs are not features: `--features` gives that
mark to what it measured, and not to what it was measured in.

Keep the matrix with one row for each sample in the file as well, and put it first. Then nobody has
to guess how you combined the replicates, and programs use that matrix when they are told no other.

## 6. Pooled samples

You pooled two swabs, because each held too little DNA. Now a sample has several parents,
so its field is a **list of refs**:

```text
specimens ◄══ samples.parents      (one or more)
```

```console
$ cat pooled.tsv
sample  parents treatment
pool1   sw1;sw2 placebo
single1 sw3     drug
```

```console
$ expand -t 12 specimens.tsv
specimen    subject     site        biomass_ng
sw1         anna        left arm    0.4
sw2         anna        right arm   0.3
sw3         ben         left arm    5.1
```

```console
$ cat pool_counts.tsv
sample  asv1    asv2
pool1   120     5
single1 33      64
```

```sh
moxi create pooled.moxi \
    --features pool_counts.tsv --cols asvs \
    --metadata pooled.tsv --ref-list parents specimens \
    --metadata specimens.tsv \
    --attr unit ng --on biomass_ng
```

```console
axes
  samples                2 samples
    fields:
      parents                lists of entries of axis 'specimens'
      treatment              string
  asvs                   2 features
  specimens              3 entries
    fields:
      subject                string
      site                   string
      biomass_ng             float64
        unit             ng
```

In SQL this is a many-to-many relation, which needs a third table with one row for each
pair. Here it is one field.

`--ref-list parents specimens` says that each cell of the
column `parents` lists entries of the axis `specimens`. moxi makes a ref of a column with one name in
each cell by itself, and a list of refs only when it is told. A name that isn't on the axis is an
error.

## 7. Related tables

What you know about a subject rarely comes as one row for each sample. A subject can have
many medications or none. Give each kind of thing a table, with one row for each. This adds two to
the file from section 3:

```text
subjects ◄── medications.subject
drugs    ◄── medications.drug
```

```console
$ expand -t 12 medications.tsv
medication  subject     drug        day         dose
m1          ben         metformin   -30         500
m2          ben         omeprazole  2           20
m3          anna        metformin   5           850
```

```console
$ expand -t 12 drugs.tsv
drug        class
metformin   antidiabetic
omeprazole  proton pump inhibitor
```

```sh
moxi add study.moxi \
    --metadata drugs.tsv \
    --metadata medications.tsv \
    --attr unit mg --on dose
```

```console
drugs.tsv: a new axis `drugs` (2)
medications.tsv: a new axis `medications` (3); `medications.subject` refers to `subjects`, `medications.drug` to `drugs`
```

```console
  drugs                  2 entries
    fields:
      class                  string
  medications            3 entries
    fields:
      subject                entries of axis 'subjects'
      drug                   entries of axis 'drugs'
      day                    int8
      dose                   uint16
        unit             mg
```

Finding the drugs that go with a sample is a join, as in SQL. In R:

```r
x <- moxi_read("study.moxi")
merge(moxi_fields(x), moxi_fields(x, "medications"), by = "subject")
#>   subject day.x treatment       drug day.y dose
#> 1    anna     0   placebo  metformin     5  850
#> 2    anna    14   placebo  metformin     5  850
#> 3     ben     0      drug  metformin   -30  500
#> 4     ben     0      drug omeprazole     2   20
#> 5     ben    14      drug  metformin   -30  500
#> 6     ben    14      drug omeprazole     2   20
```

## 8. Results beside the data

What was computed from the data goes in with `--results`. Distances are a matrix with the samples on
both sides, which moxi sees from the names. Add them to the file from section 3:

```console
$ cat bray.tsv
sample  s1      s2      s3      s4
s1      0       0.9     0.6     0.8
s2      0.9     0       0.8     0.7
s3      0.6     0.8     0       0.9
s4      0.8     0.7     0.9     0
```

```sh
moxi add study.moxi \
    --results bray.tsv \
    --attr value_type distance --on bray \
    --attr method bray_curtis --on bray \
    --attr computed_from 16s --on bray
```

```console
  bray                   4 x 4 (samples x samples), float64, symmetric, dense
    computed_from        16s
    method               bray_curtis
    value_type           distance
```

An ordination is a matrix of samples by components. `--cols` names the axis of the components, which
are not features:

```console
$ cat pcoa.tsv
sample  PC1     PC2
s1      -0.39   0.09
s2      0.55    -0.07
s3      -0.35   -0.15
s4      0.19    0.13
```

Any other table becomes an axis of its own, with an entry for each row. This one has the tests of two
terms of a model for each ASV. The name of an ASV occurs twice, so the entries get numbers:

```console
$ cat tests.tsv
asv     term    effect  p_value
asv1    drug    0.30    0.85
asv1    day     0.02    0.91
asv2    drug    -0.63   0.78
asv2    day     0.05    0.40
```

```sh
moxi add study.moxi \
    --results pcoa.tsv --cols pcs \
    --attr computed_from bray --on pcoa \
    --results tests.tsv
```

```console
pcoa.tsv: a matrix; rows are the samples (4 of 4), columns are a new axis `pcs` (2)
tests.tsv: a table; a new axis `tests` (4); `tests.asv` refers to `asvs`
```

```console
  pcs                    2 entries
  tests                  4 entries
    fields:
      asv                    entries of axis 'asvs'
      term                   string
      effect                 float64
      p_value                float64
```

The result of a comparison of two samples has two columns with names of samples, and both become refs.
A tree in Newick format, such as a clustering of the samples, goes in with `--results`, too, and is
stored over the axis that has its tips.

One value for each sample, such as a measure of diversity, is a field of the samples, and so it is
metadata. `--tag` marks the fields of a table as results, with a name that you choose:
`--metadata alpha.tsv --tag result`.

[Standard usage](../spec/standard-usage.md#u6-results) lists the recommended names.

## 9. Where the data came from

The history is a table with a row for each step, oldest first:

```console
$ expand -t 6,28,36,45,54,74 steps.tsv
step  time                  tool    version  action   citations           duration
1     2026-01-20T09:30:00Z  dada2   1.30.0   denoise  10.1038/nmeth.3869  840
```

```sh
moxi create history.moxi --from counts.tsv --cols asvs --history steps.tsv
moxi add history.moxi \
    --features metabolites.tsv \
    --step-citation 10.1021/ac051437y \
    --step-duration 95
moxi export history.moxi --history
```

The table that `moxi export` prints, without the column `parameters`:

| step | time | tool | version | action | citations | duration | inputs |
|---|---|---|---|---|---|---|---|
| 1 | 2026-01-20T09:30:00Z | dada2 | 1.30.0 | denoise | [10.1038/nmeth.3869] | 840 | |
| 2 | 2027-01-01T08:35:46Z | moxi-cli | 0.9.0 | add | [10.1021/ac051437y] | 95 | [02808a67…] |

`moxi add` writes the time, the tool, the version and the action. It also writes `inputs`, the
hash of `history.moxi` before the change, which the new file lists in the attribute
`derived_from` as well. The options `--step-...` fill `citations`, `environment` and
`duration`, and a column without one gets a missing value. `--step-input` adds the hash of
another moxi file that the step read.

The columns that the format defines are in
[U3.6](../spec/standard-usage.md#u36-columns-of-the-history), and you can add your own.

## The same in R and Python

Both packages can build files like these. This is the pooled study of section 6, without
its counts. In R:

```r
library(moxi)
x <- moxi_new(samples = data.frame(treatment = c("placebo", "drug"), row.names = c("pool1", "single1")))
x <- moxi_add_axis(x, "specimens", entries = data.frame(
  site = c("left arm", "right arm", "left arm"), row.names = c("sw1", "sw2", "sw3")))
x$axes$samples$fields$parents <- list(
  moxi_ref(c("sw1", "sw2"), "specimens"), moxi_ref("sw3", "specimens"))
moxi_write(x, "pooled.moxi")
```

In Python:

```python
import moxi, pandas as pd
ds = moxi.Dataset(samples=pd.DataFrame({"treatment": ["placebo", "drug"]}, index=["pool1", "single1"]))
ds.add_axis("specimens", entries=pd.DataFrame(
    {"site": ["left arm", "right arm", "left arm"]}, index=["sw1", "sw2", "sw3"]))
ds.samples.fields["parents"] = [ds.ref(["sw1", "sw2"], "specimens"), ds.ref(["sw3"], "specimens")]
moxi.write(ds, "pooled.moxi")
```

The [R](../r/README.md#writing) and [Python](../python/README.md#writing) guides show the
other cases. Recommended names and layouts are in
[Standard usage](../spec/standard-usage.md), sections U7 and U8.

## Compared with other formats

| | BIOM 1.0 | BIOM 2.1 | h5ad | TSV files | moxi |
|---|---|---|---|---|---|
| Matrices in one file | one | one | several of one shape, plus arrays per sample or feature | one per file | any number |
| Sets of features | one | one | one | one per file | any number |
| Numbers | integer or float | float64 | many types | text | integers of 8 to 64 bits, float32, float64, true/false |
| Tree | not described | Newick text | not described | separate file | nodes tied to the features |
| Taxonomy | list without rank names | list without rank names | ordinary columns | ordinary columns | named ranks, in order |
| Tables that refer to each other | no | no | not described | by convention | yes |
| Compression | none | gzip; newer codecs need a plugin | gzip; newer codecs need a plugin | none | zstd, in every reader |
| Can point to data in other files | no | yes | yes | no | no |
| Built on | JSON | HDF5 | HDF5 | text | its own layout |

The first two columns follow the
[BIOM format descriptions](http://biom-format.org/documentation/biom_format.html), and the
third the
[AnnData description](https://anndata.readthedocs.io/en/stable/fileformat-prose.html) of
its files.
