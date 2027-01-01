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
sample ──── matrix ──── feature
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
moxi create -o study.moxi counts.tsv --samples samples.tsv
```

In moxi, the table of counts is a **matrix** defined by two **axes**: the samples, and the ASVs,
which get the name `feature` here because the command gives none. `samples.tsv` defines three
**fields** for the axis `sample`: `subject`, `day` and `treatment`. A field is written together
with its axis, as in `sample.day`.

```console
axes
  sample                 4 samples
    fields:
      subject                string
      day                    uint8
      treatment              string
  feature                3 features
    fields:
      Domain                 string
      Phylum                 string
      Genus                  string, 1 missing

matrices
  matrix                 4 x 3 (sample x feature), uint8, dense

hierarchies
  taxonomy               over feature: Domain, Phylum, Genus
```

The column `taxonomy` became three fields of the axis `feature`, and the empty genus `g__` a
missing value. Add `--tree tree.nwk` for a phylogeny of the ASVs.

## 2. Subjects, times and batches

Here `sample.subject` is only a label. When you know more about your subjects, give them a
table of their own, so that each fact is stored once:

```text
subject ◄── sample.subject
```

```console
$ cat subjects.tsv
subject sex     birth_year
anna    female  1980
ben     male    1975
```

```sh
moxi create -o study.moxi counts.tsv --samples samples.tsv \
    --subjects subjects.tsv --subject-key subject --time-key day
```

```console
axes
  sample                 4 samples
    fields:
      subject                entries of axis 'subject', the `subject_key`
      day                    uint8, the `time_key`
      treatment              string
  ...
  subject                2 entries
    fields:
      sex                    string
      birth_year             uint16
```

The axis `subject` has a row for each person, and `sample.subject` is a **ref** now: each value
points to one of these rows. In SQL, it is a foreign key to `subject`.

`subject_key` and `time_key` are **structural keys**. There are three, and each names a field,
whatever you call it:

| Key | Says | So a program can |
|---|---|---|
| `subject_key` | whose a sample is | pair samples, or treat them as repeated measures |
| `time_key` | when it was taken: a date, a number or ordered levels | put them in order |
| `batch_key` | with which run, plate or kit it was processed | correct for batches |

A key holds for every table that has a field of that name. Without `--subjects`,
`--subject-key` makes the axis of subjects from the names in the column.

The table of subjects can also come later. For the file of section 1, in which
`sample.subject` is text, this command adds the table and turns the field into the same ref:

```sh
moxi add study.moxi --subjects subjects.tsv --subject-key subject --time-key day
```

If you know SQL, this table shows what corresponds to what. moxi has no query language.

| SQL | moxi |
|---|---|
| table | an axis and its fields, such as `sample` or `subject` |
| primary key | the identifiers of the axis |
| column with a type | a field: integers, floats, text, true/false, dates, lists |
| `ENUM` | an enum: text with a fixed set of levels, which can be ordered |
| `NULL` | a missing value, in a field of any type |
| foreign key | a field that is a ref to another axis |

## 3. Several omics

Each assay is a matrix with features of its own. All of them share the samples:

```text
          ┌── 16s ────────── 16s
sample ───┼── protein ────── protein
          └── metabolite ─── metabolite
```

```console
$ cat proteins.tsv
protein s1      s2      s4
P02768  18.2    17.9    18.4
P01023  15.1    NA      14.8
```

```console
$ expand -t 12 metabolites.tsv
metabolite  s1          s2          s3          s4
butyrate    12.5        9.1         3.3         4.0
acetate     40.2        38.8        35.1        41.7
```

```sh
moxi create -o study.moxi --samples samples.tsv \
    --subjects subjects.tsv --subject-key subject --time-key day \
    -m 16s=counts.tsv -m protein=proteins.tsv -m metabolite=metabolites.tsv \
    --default 16s --attr matrix/16s/value_type=count --attr matrix/metabolite/unit=umol/L
```

```console
matrices
  16s                    4 x 3 (sample x 16s), uint8, dense, default
    value_type           count
  protein                3 x 2 (sample x protein), float64, dense, part of 4 x 2
  metabolite             4 x 2 (sample x metabolite), float64, dense
    unit                 umol/L
```

Sample `s3` has no proteins, so that matrix covers three of the four samples. `NA` in the
table is a missing cell. Neither turns into a zero. A program that needs one matrix and
isn't told which takes the default. `moxi add study.moxi --default protein` makes another one
the default.

## 4. Specimens split into samples

You drew blood twice, and split each draw into plasma and cells. The sample is the unit
that you measure and compare, so the draw is a table *above* the samples:

```text
subject ◄── specimen.subject
            specimen ◄── sample.specimen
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
$ expand -t 10 draws.tsv
specimen  subject   date
B1        anna      2026-01-05
B2        ben       2026-01-06
```

```sh
moxi create -o fractions.moxi --samples fractions.tsv --table specimen=draws.tsv \
    --type 'field/sample/specimen=ref(specimen)' \
    --subject-key specimen=subject --time-key specimen=date
```

```console
axes
  sample                 4 samples
    fields:
      specimen               entries of axis 'specimen'
      fraction               string
  specimen               2 entries
    subject_key          subject
    time_key             date
    fields:
      subject                entries of axis 'subject', the `subject_key`
      date                   date, the `time_key`
  subject                2 entries
```

`--table` makes an axis from any table, and `--type` says that a column points to it. The
name `specimen` is your choice: `draw` or `biopsy` works as well. With `moxi add`, the same
two options add the table to a file that has `sample.specimen` as text, and link it.

## 5. Technical replicates

Each sample went through the instrument twice. The runs are a table *below* the samples,
and the raw matrix is over the runs:

```text
sample ◄── run.sample
run    ──── intensity ─────── protein
sample ──── intensity_mean ── protein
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
$ cat intensity.tsv
run     P02768  P01023
s1_a    18.2    15.1
s1_b    18.4    15.3
s2_a    17.9    NA
s2_b    17.7    14.8
```

```console
$ cat mean.tsv
protein s1      s2
P02768  18.3    17.8
P01023  15.2    14.8
```

```sh
moxi create -o runs.moxi --axis run:other=runs.tsv \
    --type 'field/run/sample=ref(sample)' --batch-key run=plate \
    -m intensity:run,protein=intensity.tsv -m intensity_mean:protein=mean.tsv \
    --default intensity_mean --attr matrix/intensity_mean/computed_from=intensity
```

```console
axes
  sample                 2 samples
  run                    4 entries
    batch_key            plate
    fields:
      sample                 entries of axis 'sample'
      plate                  string, the `batch_key`
  protein                2 features

matrices
  intensity              4 x 2 (run x protein), float64, dense
  intensity_mean         2 x 2 (sample x protein), float64, dense, default
    computed_from        intensity
```

`--axis run:other=` is what `--table run=` is for an axis that a matrix uses: `other` says
that the runs are neither samples nor features.

Keep the matrix with one row for each sample in the file as well, and make it the default.
Then nobody has to guess how you combined the replicates.

## 6. Pooled samples

You pooled two swabs, because each held too little DNA. Now a sample has several parents,
so its field is a **list of refs**:

```text
specimen ◄══ sample.parents      (one or more)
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
#OTU ID pool1   single1
asv1    120     33
asv2    5       64
```

```sh
moxi create -o pooled.moxi pool_counts.tsv --samples pooled.tsv \
    --table specimen=specimens.tsv --attr field/specimen/biomass_ng/unit=ng \
    --type 'field/sample/parents=list(ref(specimen))'
```

```console
axes
  sample                 2 samples
    fields:
      parents                lists of entries of axis 'specimen'
      treatment              string
  feature                2 features
  specimen               3 entries
    fields:
      subject                string
      site                   string
      biomass_ng             float64
        unit             ng
```

In SQL this is a many-to-many relation, which needs a third table with one row for each
pair. Here it is one field. A name that isn't on the axis `specimen` is an error.

## 7. Related tables

What you know about a subject rarely comes as one row for each sample. A subject can have
many medications or none. Give each kind of thing a table, with one row for each:

```text
subject ◄── medication.subject
drug    ◄── medication.drug
```

```console
$ expand -t 12 medication.tsv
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
moxi create -o medication.moxi counts.tsv --samples samples.tsv \
    --subjects subjects.tsv --subject-key subject --time-key day \
    --table medication=medication.tsv --table drug=drugs.tsv \
    --type 'field/medication/drug=ref(drug)' --attr field/medication/dose/unit=mg
```

```console
  medication             3 entries
    fields:
      subject                entries of axis 'subject', the `subject_key`
      drug                   entries of axis 'drug'
      day                    int8, the `time_key`
      dose                   uint16
        unit             mg
  drug                   2 entries
    fields:
      class                  string
```

The keys of the file hold for this table too, because it has the fields `subject` and
`day`. Finding the drugs that go with a sample is a join, as in SQL. In R:

```r
x <- moxi_read("medication.moxi")
merge(moxi_fields(x), moxi_fields(x, "medication"), by = "subject")
#>   subject day.x treatment       drug day.y dose
#> 1    anna     0   placebo  metformin     5  850
#> 2    anna    14   placebo  metformin     5  850
#> 3     ben     0      drug  metformin   -30  500
#> 4     ben     0      drug omeprazole     2   20
#> 5     ben    14      drug  metformin   -30  500
#> 6     ben    14      drug omeprazole     2   20
```

## 8. Results beside the data

Distances are a matrix with the sample axis on both sides. Add them to the file from
section 3:

```console
$ cat bray.tsv
sample  s1      s2      s3      s4
s1      0       0.9     0.6     0.8
s2      0.9     0       0.8     0.7
s3      0.6     0.8     0       0.9
s4      0.8     0.7     0.9     0
```

```sh
moxi add study.moxi -m bray:sample,sample=bray.tsv \
    --attr matrix/bray/value_type=distance --attr matrix/bray/method=bray_curtis \
    --attr matrix/bray/computed_from=16s
```

```console
  bray                   4 x 4 (sample x sample), float64, symmetric, dense
    computed_from        16s
    method               bray_curtis
    value_type           distance
```

An ordination is a matrix of samples by components, and a table of tests is an axis with a
row for each test. [Standard usage](../spec/standard-usage.md#u6-results) lists the
recommended names.

## 9. Where the data came from

The history is a table with a row for each step, oldest first:

```console
$ expand -t 6,28,36,45,54,74 steps.tsv
step  time                  tool    version  action   citations           duration
1     2026-01-20T09:30:00Z  dada2   1.30.0   denoise  10.1038/nmeth.3869  840
```

```sh
moxi create -o history.moxi counts.tsv --history steps.tsv
moxi add history.moxi -m metabolite=metabolites.tsv \
    --step-citation 10.1021/ac051437y --step-duration 95
moxi export history.moxi --history
```

The table that `moxi export` prints, without the column `parameters`:

| step | time | tool | version | action | citations | duration | inputs |
|---|---|---|---|---|---|---|---|
| 1 | 2026-01-20T09:30:00Z | dada2 | 1.30.0 | denoise | [10.1038/nmeth.3869] | 840 | |
| 2 | 2026-12-31T23:23:42Z | moxi-cli | 0.7.0 | add | [10.1021/ac051437y] | 95 | [66d7ba01…] |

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
x <- moxi_add_axis(x, "specimen", feature = FALSE, entries = data.frame(
  site = c("left arm", "right arm", "left arm"), row.names = c("sw1", "sw2", "sw3")))
x$axes$sample$fields$parents <- list(
  moxi_ref(c("sw1", "sw2"), "specimen"), moxi_ref("sw3", "specimen"))
moxi_write(x, "pooled.moxi")
```

In Python:

```python
import moxi, pandas as pd
ds = moxi.Dataset(samples=pd.DataFrame({"treatment": ["placebo", "drug"]}, index=["pool1", "single1"]))
ds.add_axis("specimen", feature=False, entries=pd.DataFrame(
    {"site": ["left arm", "right arm", "left arm"]}, index=["sw1", "sw2", "sw3"]))
ds.samples.fields["parents"] = [ds.ref(["sw1", "sw2"], "specimen"), ds.ref(["sw3"], "specimen")]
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
