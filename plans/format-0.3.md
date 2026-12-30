# Version 0.3 of the format: what is to be implemented

Decided by the owner, 2026-12-27 to 2026-12-30. The specification
(`spec/moxi-format.md`) and the design (`docs/design.md`, section 24)
describe 0.3. Everything else in this repository, and every moxi file
anywhere, is still of 0.2. Nothing below is started.

## What changed in the specification

| Section | Change |
|---|---|
| head, 17 | version 0.3; a reader of 0.3 does not read files of 0.2 |
| 8.1 | roles: 1 sample, 2 feature, 3 subject, 4 event, 255 other (3 was other); an axis need not index a matrix; an event axis must have a subject or sample field named by a key |
| 15.1, 15.2 | structural keys `subject_key`, `time_key`, `time_end_key`, `sample_key`, on the file or an axis; the axis's wins |
| 15.3 | preferred names `subject` and `time_point` removed; `sample_role` replaced by MIxS's `samp_category`, with `neg_cont_type` and `pos_cont_type` |
| 15.6 | "role 3" is now "role other" |
| 15.7 | new: related tables, with an example |
| 18 | the rules of the keys are checked when validating or when a key is asked for |
| 20 | coverage (none against not known) and tags of fields: left out |

## Rules to implement (all make a file invalid when broken)

1. `role` is 1, 2, 3, 4 or 255. Any other code: unsupported (section 17).
2. A key on an axis names a field of that axis. A key on the file names a
   field of at least one axis.
3. For an axis, a key resolves to: the axis's own attribute; else the
   file's, when the axis has a field of that name; else none.
4. The field that `subject_key` resolves to is a ref to an axis of role
   subject. The field of `sample_key`, a ref to axis 0.
5. The field of `time_key` is a date, a datetime, an integer, a float or
   an enum. That of `time_end_key` has the same physical and logical type,
   and there is none where `time_key` resolves to none.
6. An axis of role event has a field that `subject_key` or `sample_key`
   resolves to.
7. A structural key is a scalar string. Unlike other registered keys,
   another type is invalid, not "a key the reader does not know".

**No reader decides how to read a role by a file's version.** Files of 0.2
are refused as unsupported and written again.

## Work, in order

### 1. C library (`c/moxi.h`, `c/moxi.c`)

- `MOXI_FORMAT_MINOR` 3. `MOXI_ROLE_SUBJECT = 3`, `MOXI_ROLE_EVENT = 4`,
  `MOXI_ROLE_OTHER = 255`. Find every use of the number 3 for a role
  (`moxi.c`, `moxi_biom.c`, `c/cli/*.c`, `c/tools/*.c`, `c/tests/*.c`).
- Reader and `moxi_validate`: rules 1 to 7. The writer's `finish` refuses
  what the reader would call invalid, as it does for `default`.
- A function that resolves a key for an axis (rule 3) and gives the field's
  number, for readers and for the bindings:
  `moxi_axis_key(file, axis, MOXI_KEY_SUBJECT | TIME | TIME_END | SAMPLE, &field)`.
- Confirm that an axis which no matrix uses passes every check (the table
  of tests of 15.6 is already one).
- Library version 0.6.0.

### 2. Reference tools and test files

- `tools/pyref/moxiref.py`, `make_corpus.py`, `build_fixtures.py`,
  `check_fixtures.py`: roles, version, keys.
- Write every file of `testdata/` again (`valid/`, `invalid/`, `moxi/`,
  the `.json` beside each, `manifest.tsv`). Add:
  - valid: `related.moxi`, the example of 15.7 (two subject axes in a
    second file, `related-sites.moxi`); keys on the file, one overridden
    on an axis; an event tied to a sample by `sample_key`;
  - invalid, one each: a key naming no field; a subject field that is not
    a ref; a ref to an axis that is not of role subject; an event axis
    without subject or sample; `time_end_key` without `time_key`; a time
    field of type string; a key that is a sequence;
  - unsupported: role 5; a file of version 0.2.
- `tools/crosscheck.sh` passes.

### 3. Command-line program (`c/cli/`)

- `create`: `--subjects <table>`, `--events <name>=<table>` (repeatable),
  `--table <name>=<table>` for role other; `--subject-key`, `--time-key`,
  `--time-end-key`, `--sample-key`. A column of the sample table that the
  subject key names becomes a ref to the subject table; with no
  `--subjects`, a subject axis of the identifiers alone is made from it.
- `export`, `info`, `dump` and the folder of text files
  (`c/cli/docs/text-form.md`): roles by name, the keys.

### 4. R and Python packages

- `moxi_add_axis()` / `add_axis()`: `role` takes "subject", "event",
  "other". Keys: an argument `keys` of `moxi_new()` and of `moxi_add_axis()`,
  and `moxi_keys(x)` / `moxi_keys(x) <- `.
- Reading: a related table as a data frame, with refs shown as the
  identifiers they point to.
- Convenience: giving `subject_key` for a column of plain identifiers
  makes the subject axis and the ref (as the command line does).
- `tools/sync-r.sh`, `tools/sync-python.sh`; READMEs say 0.3.
- Later, not part of 0.3: one function that joins events to samples by
  subject and a window of time.

### 5. Every other moxi file that can be found

- This repository: `r/inst/`, `python/tests/`, examples in the READMEs.
- `cmmr/mieco`: sync the library (`Rscript data-raw/sync_moxi.r`), then
  write again `inst/extdata/example.moxi`,
  `data-raw/reference/valencia_centroids.moxi`, `galaxy/test-data/*.moxi`,
  `nf-core/test-data/mieco/*.moxi`, the files under `python/` and
  `src/cli/tests/`, and every stored result file. mieco's result files
  (`MI_RESULT_VERSION`) use axes of role other for components and tests.
- mieco then: `write_moxi(..., keys = )`; arguments that need the subject,
  the time or the negative controls take them from the keys and from
  `samp_category` when the user gives none (a given argument always wins;
  the record of the call names the field used).

## Left out of 0.3 (do not implement)

- Coverage: `covers`, `bound`, `complete`.
- Tags for a field's part in an analysis.
- `entity`, `control_key`, a key for the reference level.
