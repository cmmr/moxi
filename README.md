# moxi

**One file for a whole multi-omics study.** A moxi file holds your count tables, your
sample and feature metadata, trees, taxonomies, subjects and results, tied together and
compressed. You can read and write it from the command line, R, Python and C, without
HDF5.

> **Status: draft, version 0.3.** Everything on this page works today. The format can
> still change in ways that break older files, so keep your source tables.

- [Why moxi](#why-moxi)
- [Coming from BIOM](#coming-from-biom)
- [What moxi can hold that BIOM can't](#what-moxi-can-hold-that-biom-cant)
- [Arranging your study](#arranging-your-study)
- [Other features](#other-features)
- [Install and use](#install-and-use)
- [Where to read more](#where-to-read-more)

## Why moxi

**It is like a small SQL database in one file.** Your study is a few tables that refer to
each other. The words are different, but the ideas are the same:

| SQL | moxi |
|---|---|
| table | an **axis** and its fields, such as `sample` or `subject` |
| primary key | the identifiers of the axis |
| column with a type | a field: integers, floats, text, true/false, dates, lists |
| `ENUM` | an enum: text with a fixed set of levels, ordered if you like |
| `NULL` | a missing value, in a field of any type |
| foreign key | a field that is a **ref** to another axis |

What SQL does badly is the big table of numbers. In moxi, a matrix is a compressed block
of its own, sparse or dense, whose rows and columns are the entries of two axes.

**It is as flexible as HDF5, with less to agree on.** You can store any number of
matrices, any metadata, and attributes on everything. The layout is small and documented,
and it was made for omics studies, so a program that opens your file knows what it is
looking at. The reader and writer are one C file plus a bundled copy of Zstandard.

**It is made for studies.** Samples always come first. Features are marked as features. A
file can say which column holds the subject, the time and the batch, so a program can pair
and order samples without asking you. Trees and taxonomies travel with the features that
they describe.

### Compared with other formats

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

## Coming from BIOM

**Convert a file.** moxi reads BIOM in JSON (BIOM 1.0) and as a classic text table. It does
not read HDF5 (BIOM 2.x), so convert such a file first:

```sh
biom convert --to-json -i hmp50.biom -o hmp50.json
moxi create -o hmp50.moxi hmp50.json --store integer
```

`--store integer` is there because `biom convert` writes counts as decimal numbers.

**Look inside.**

```console
$ moxi info hmp50.moxi
axes
  sample                 50 samples
    fields:
      Age                    uint8
      BMI                    uint8
      Body Site              string
      Sex                    string
  feature                490 features
  ...
matrices
  matrix                 50 x 490 (sample x feature), uint16, sparse with 2487 cells stored (10.2%)

hierarchies
  taxonomy               over feature: Rank1, Rank2, Rank3, Rank4, Rank5, Rank6
```

**Start from separate files.** Give your count table, sample metadata and tree in one
command. A `taxonomy` column, as in classic BIOM and QIIME tables, becomes a taxonomy:

```sh
moxi create -o study.moxi counts.tsv --samples samples.tsv --tree tree.nwk
```

**Read it in R or Python.** Samples are the rows.

```r
library(moxi)
x <- moxi_read("study.moxi")
moxi_matrix(x)       # the counts
moxi_fields(x)       # the sample metadata, a data frame
moxi_hierarchy(x)    # the taxonomy, a data frame
```

```python
import moxi
ds = moxi.read("study.moxi")
ds.matrix().to_dataframe()
ds.table("sample")
ds.hierarchy()
```

**Go back to BIOM** when another program needs it:

```sh
moxi export hmp50.moxi --biom=json -o back.json    # BIOM 1.0
moxi export hmp50.moxi --biom -o back.tsv          # classic text
```

Identifiers, values, sample and feature metadata and the taxonomy carry over in both
directions. The rest of what a moxi file can hold has no place in BIOM and stays behind.
The [command-line guide](c/cli/README.md#biom-tables) has the details.

## What moxi can hold that BIOM can't

- **Names for taxonomic ranks.** BIOM stores a lineage as a list of strings. In moxi each
  rank is a named column, such as `Phylum`, and can have confidence values.
- **Any number of named classifications.** BIOM 2.1 describes two, `taxonomy` and
  `KEGG_Pathways`, again as lists of strings. In moxi you can keep two taxonomies side by
  side, or any other hierarchy.
- **Trees as data.** BIOM 1.0 describes no tree. BIOM 2.1 can keep one as a string of
  Newick text. In moxi a tree is a set of nodes whose tips *are* your features, with branch
  lengths, support values and node names. The features can have several trees, and each can
  name the reference tree that it came from.
- **Separate, linked tables** of subjects, specimens, medications or anything else. BIOM
  has one record of metadata for each sample and each feature. BIOM 2.1 can also list the
  identifiers of samples that were merged, but nothing more about them.
- **Several matrices over the same samples**, each with its own features: 16S, proteins and
  metabolites in one file.
- **More types of columns.** BIOM 2.1 describes simple values, such as integers, floats and
  text. moxi adds dates and times, categories with ordered levels, lists in any column, a
  missing value for every type, and the reason why a value is missing.
- **Which column is the subject, the time and the batch.**
- **Results beside the data:** distances, ordinations, tables of tests, dendrograms.
- **What the numbers are:** counts, relative abundances or intensities, their unit, and how
  they were transformed and normalized.
- **Where the file came from.** BIOM records the program and the date. moxi adds a history
  of the steps with their settings and citations, the hashes of the files it was made from,
  and a hash of its own.
- **Missing cells that are not zeros**, in sparse and dense matrices. BIOM describes none.
- **Integers that stay integers.** BIOM 2.1 stores every value as float64.

Two more differences matter when files are shared: [compression](#compression-without-the-risk)
and [safety](#files-from-people-you-dont-know).

And what BIOM has that moxi doesn't:

- **Support in many tools today.** Few programs read moxi so far.
- **A stable format.** moxi is still a draft.
- **JSON that you can read in a text editor.** moxi is binary. `moxi export --all` writes
  everything as text files, and `moxi create --from` reads them back.
- **A second copy of the table, sorted the other way.** BIOM 2.x reads one feature across
  all samples quickly. moxi stores matrices by sample only.
- **Text as matrix values**, which BIOM 1.0 allows.

### Compression without the risk

BIOM 2.1 is built on HDF5, and HDF5 does not come with modern codecs such as zstd. They are
[plugins](https://github.com/HDFGroup/hdf5_plugins) that each computer has to install. The
BIOM description doesn't say which codecs a reader must have. So a program can write a
valid-looking BIOM 2.1 file with zstd that other people can't open. We tried it with
`biom-format` 2.1.18, and without the plugin its own reader fails:

```text
OSError: Can't synchronously read data (can't open directory (/usr/local/lib/plugin). Please verify its existence)
```

With BIOM 2.1, gzip is the safe choice, and it is what `biom-format` writes. moxi doesn't
make you choose between modern and safe. Zstandard is part of the format and comes with the
library, and every reader has to support it.

### Files from people you don't know

An HDF5 file can point to data outside itself. Its
[external storage and external links](https://support.hdfgroup.org/documentation/hdf5/latest/_h5_d__u_g.html)
are ordinary features, and useful for splitting large datasets. Any BIOM 2.x file can use
them too, and the HDF5 library follows them by default.

That is a risk for any website that accepts BIOM uploads. Someone can upload a file whose
sample names are "stored" in another file on the server, and the site then shows what that
file says. We tried it with `biom-format` 2.1.18: it returned text from a separate file as
sample names. A server that takes HDF5 uploads should refuse files that use these features,
or read them where there is nothing to find.

A moxi file can't do this. The format has no links, paths or addresses outside the file,
and the reader refuses a file in which any piece of data lies beyond its end. It also
limits how much memory a small file can unpack to. The text in an uploaded file is still
someone else's text, so a website has to escape it, as always.

## Arranging your study

A field is written as `axis.field` here, for example `sample.treatment`.
[Modelling a study](docs/modelling-a-study.md) has these examples and more in full, with
the input files.

### 1. One table and its metadata

This is the BIOM case, with one matrix between two axes:

```text
sample ──── matrix ──── feature
  subject                 Domain
  day                     Phylum
  treatment               Genus
```

```sh
moxi create -o study.moxi counts.tsv --samples samples.tsv
```

### 2. Several samples from each subject

If the subject is just a label, leave it as a text column of the samples. If you know more
about your subjects, give them a table:

| sample | subject | day | | subject | sex | birth_year |
|---|---|---|---|---|---|---|
| s1 | anna | 0 | | anna | female | 1980 |
| s2 | anna | 14 | | ben | male | 1975 |
| s3 | ben | 0 | | | | |

```sh
moxi create -o study.moxi counts.tsv --samples samples.tsv \
    --subjects subjects.tsv --subject-key subject --time-key day
```

`sample.subject` is now a foreign key to the table of subjects, and facts about a person
are stored once. The two keys tell a program which samples belong to one subject and in
which order they were taken. That is what a paired test or a longitudinal model needs to
know. `--batch-key` does the same for a processing batch.

### 3. Several omics over the same samples

```text
          ┌── 16s ────────── 16s         (3 features)
sample ───┼── protein ────── protein     (2 features)
          └── metabolite ─── metabolite  (2 features)
```

```sh
moxi create -o study.moxi --samples samples.tsv \
    -m 16s=counts.tsv -m protein=proteins.tsv -m metabolite=metabolites.tsv \
    --default 16s --attr matrix/metabolite/unit=umol/L
```

```console
matrices
  16s                    4 x 3 (sample x 16s), uint8, dense, default
  protein                3 x 2 (sample x protein), float64, dense, part of 4 x 2
  metabolite             4 x 2 (sample x metabolite), float64, dense
    unit                 umol/L
```

The proteins of one sample were never measured. The file says so (`part of 4 x 2`), and
does not fill in zeros. The default matrix is the one that a program uses when you don't
name one.

### 4. Pooled samples

Sometimes one sample has several parents, for example when swabs are pooled because each
holds too little DNA. A field can be a **list of refs**:

| sample | parents | | specimen | subject | site | biomass_ng |
|---|---|---|---|---|---|---|
| pool1 | sw1;sw2 | | sw1 | anna | left arm | 0.4 |
| single1 | sw3 | | sw2 | anna | right arm | 0.3 |
| | | | sw3 | ben | left arm | 5.1 |

```sh
moxi create -o pooled.moxi pool_counts.tsv --samples pooled.tsv \
    --table specimen=specimens.tsv \
    --type 'field/sample/parents=list(ref(specimen))'
```

```r
moxi_fields(moxi_read("pooled.moxi"))
#>          parents treatment
#> pool1   sw1, sw2   placebo
#> single1      sw3      drug
```

In SQL you would need a third table to link samples and specimens. Here it is one column,
and every name in it is checked against the axis `specimen`.

### More shapes

| You have | You add |
|---|---|
| specimens that were split into several samples | an axis `specimen`, and `sample.specimen` as a ref to it |
| technical replicates | an axis `run` with `run.sample` as a ref, one matrix over the runs, and one of their means over the samples |
| medications, diagnoses, visits | an axis for each, with a ref to `subject` |
| distances between samples | a matrix with the sample axis on both sides |

[Modelling a study](docs/modelling-a-study.md) shows the command and the result for each.
To add to a file that you already have, use `moxi add`:

```sh
moxi add study.moxi -m lipid=lipids.tsv
```

## Other features

- **Storage is chosen for you.** Each matrix is stored dense, without its zeros, or without
  its missing cells, whichever is smallest. Integers get the narrowest type that fits.
- **Files are small.** The ten BIOM 2.1 files in [testdata/biom](testdata/biom) are 6.9 MB
  together. The same five studies as moxi files are 2.1 MB.
- **Trees** go in and out as Newick text. `--prune-trees` cuts a reference tree down to
  your features.
- **Attributes** can have any name: `project`, `pH (water)`. The names that the format
  defines, such as `title`, have a fixed type, so programs can rely on them.
- **Units** are an attribute of a field or a matrix, such as `mg/dL`.
- **Provenance.** The history has a row for each step: when it ran, the tool, its version
  and settings, what to cite, which files it read, its environment and how long it took.
  `moxi add` writes its own row.
- **A checksum.** Every file ends with the SHA-256 of all the bytes before it. `moxi validate` finds
  a single changed byte.
- **Repeatable output.** The same input, time stamp and version of the program give the same
  bytes.
- **Safe reading.** The library checks every offset and size before it uses one, and is
  tested on hundreds of thousands of damaged files. A file cannot make it read any other file.
- **Many readers, one writer.** Programs can read a file while another one replaces it. They
  always see a complete file.

## Install and use

Nothing is on CRAN, PyPI or conda yet, so install from this repository. You need a C
compiler. (The package called `moxi` on PyPI is something else.)

**Command line**

```sh
git clone https://github.com/cmmr/moxi && cd moxi
make -C c moxi          # makes build/moxi
build/moxi help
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

**Python** (3.9 or later; needs NumPy, works with pandas and SciPy)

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
    uint32_t no;
    if (moxi_open_path("study.moxi", NULL, &f) != MOXI_OK) return 1;
    if (moxi_default_matrix(f, &no) == MOXI_OK && moxi_get_matrix(f, no, &m) == MOXI_OK)
        printf("%d samples, %d features\n", (int)m.n_rows, (int)m.n_cols);
    moxi_close(f);
    return 0;
}
```

```sh
gcc -Imoxi/c -Imoxi/c/vendor/zstd show.c moxi/c/moxi.c moxi/c/vendor/zstd/zstd.c -lm -o show
```

## Where to read more

| For | Read |
|---|---|
| more examples of studies | [docs/modelling-a-study.md](docs/modelling-a-study.md) |
| the command line | [c/cli/README.md](c/cli/README.md), and `moxi help` |
| the R package | [r/README.md](r/README.md) |
| the Python package | [python/README.md](python/README.md) |
| the C library | [c/README.md](c/README.md), and the comments in `c/moxi.h` |
| recommended names, units and layouts | [spec/standard-usage.md](spec/standard-usage.md) |
| what every byte of a file means | [spec/file-format.md](spec/file-format.md) |
| the rules, for writing your own reader or writer | [spec/development.md](spec/development.md) |
| why the format is the way it is | [docs/design.md](docs/design.md) |

### This repository

| Path | Contents |
|---|---|
| `spec/` | the specification, in three documents |
| `docs/` | the guide to modelling a study, and the design |
| `plans/` | work that is decided and not yet done |
| `c/` | the C library, the command-line program and their tests |
| `r/`, `python/` | the two packages, with copies of the C library |
| `tools/` | a second implementation in Python for checking the first, and scripts |
| `testdata/` | published BIOM tables, the same data as moxi, and small files for testing a reader |

## Licence and contributing

MIT, see [LICENSE](LICENSE). The bundled Zstandard and the test datasets have their own
licences, which are kept beside them. Questions and problems are welcome as
[issues](https://github.com/cmmr/moxi/issues). [c/README.md](c/README.md) says how to build
and test the code.
