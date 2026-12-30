# Version 0.3 of the format: what remains

Decided by the owner, 2026-12-27 to 2026-12-30. The specification
(`spec/moxi-format.md`) and the design (`docs/design.md`, section 24)
describe 0.3.

**Done** (2026-12-30), all of this repository: the C library 0.6.0, the
reference tools, every test and example file, the command-line program, the R
and the Python package; and one call that adds to an existing file, which was a
plan of its own (`docs/design.md`, sections 25 and 26).

## To be decided by the owner

Points 6 to 8 of [tools/pyref/SPEC-ISSUES.md](../tools/pyref/SPEC-ISSUES.md):

- whether a start and an end must have the same physical type, or the same
  kind;
- whether `sample_key` of the file applies to the sample axis itself;
- whether a structural key may have a missing value.

## Every other moxi file that can be found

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

## Later, not part of 0.3

- One function in the packages that joins events to samples by subject and a
  window of time.

## Left out of 0.3 (do not implement)

- Coverage: `covers`, `bound`, `complete`.
- Tags for a field's part in an analysis.
- `entity`, `control_key`, a key for the reference level.
