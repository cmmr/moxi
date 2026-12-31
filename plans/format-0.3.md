# Version 0.3 of the format: what remains

Decided by the owner, 2026-12-27 to 2026-12-31. The specification
(`spec/`) and the design (`docs/design.md`) describe 0.3.

**Done** (2026-12-31), all of this repository: the C library 0.7.0, the
reference tools, every test and example file, the command-line program, the R
and the Python package, by the rules below; and one call that adds to an
existing file, which was a plan of its own (`docs/design.md`, section 7.5).

## The rules, all implemented (each makes a file invalid when broken)

1. Axis 0 is the sample axis, by its position. The first byte of an AXIS record is flags:
   bit 0 says that the entries are features, and is clear for axis 0. Any other bit is
   invalid (section D8.1 of the specification).
2. A key on an axis names a field of that axis. A key on the file names a
   field of at least one axis.
3. For an axis, a key resolves to: the axis's own attribute, and to none when
   that has a missing value; else the file's, when the axis has a field of that
   name; else none.
4. The field that `subject_key` resolves to is an enum, a string or a ref to an axis, whichever it is (as `batch_key`: the owner, 2026-12-31).
5. The field of `time_key` is a date, a datetime, an integer, a float or an
   enum. That of `batch_key` is an enum, a string or a ref to an axis.
6. Every registered key has its registered type (the owner, 2026-12-31; section D13.1 of
   the specification). A structural key is a scalar string.

7. The byte of flags of a MATRIX record has bit 0 sparse, bit 1 implicit missing, bit 2
   symmetric. Any other bit, and bit 1 without bit 0, is invalid.
8. A sparse matrix has no validity bitmap. With implicit zero, a stored zero is a missing
   cell; with implicit missing, a cell that is not stored is. Zero is all bytes zero, so a
   negative zero is a value. The writer chooses the implicit value by size, like dense or
   sparse, and drops the zeros that it is handed (`docs/design.md`, section 2.6).

## Decided by the owner, 2026-12-31

- **No axis roles.** The byte that held one is flags, with one bit, for features. What is above
  and below a sample is told by refs alone, without recommended names (`docs/design.md`, sections
  2.1, 2.5 and 12.1; section U8 of the specification). Done, in library 0.7.0. The version of the
  format stays 0.3. A file of the earlier draft of 0.3 is invalid by rule 1, since its first axis
  has the code 1, sample, where there is now the feature flag.

## Decided by the owner, 2026-12-30

- **An axis can opt out of a key of the file**: its own key has a missing value (rule 3;
  point 6 of [tools/pyref/SPEC-ISSUES.md](../tools/pyref/SPEC-ISSUES.md)). Done.
- **A third structural key, `batch_key`**: the processing batch (`docs/design.md`, section 2.4).
  `groups`, `split` and `strata` are choices of an analysis and get no key; nor do the DNA
  concentration, the load and the location. Done.
- **The R and the Python package get no argument that forces a way to store a matrix.** The
  writer picks the smallest; only the C library, the command-line program (`--store`) and the
  text form of a file can ask for one.
- **Whether memberships are direct or propagated** (GO, KEGG) is written in the `description` or
  the `method` of the matrix. That is documentation (`docs/design.md`, section 2.13) and no
  attribute.
- **The R package needs R 4.0 or later.**

## Every other moxi file that can be found

- `cmmr/mieco`: sync the library (`Rscript data-raw/sync_moxi.r`); its reader has to follow
  `moxi_matrix`, which has no `layout` but a flag, and has to look at
  `moxi_sparse.implicit_missing` or at `n_missing` wherever unknown is not zero. Then
  write again `inst/extdata/example.moxi`,
  `data-raw/reference/valencia_centroids.moxi`, `galaxy/test-data/*.moxi`,
  `nf-core/test-data/mieco/*.moxi`, the files under `python/` and
  `src/cli/tests/`, and every stored result file. mieco's result files
  (`MI_RESULT_VERSION`) have axes without the feature flag for components and tests.
- mieco then: `write_moxi(..., keys = )`; arguments that need the subject,
  the time or the negative controls take them from the keys and from
  `samp_category` when the user gives none (a given argument always wins;
  the record of the call names the field used).

## Deferred: an axis of events

Decided by the owner, 2026-12-30: not in 0.3, until a tool reads one. The
reasons are in `docs/design.md`, section 12.1. An event is something that happens to a
subject or a sample at a time or over an interval: a course of antibiotics, a symptom, a
reading of weight. Until then such a table is an axis with refs.

What was drafted, so that it is not lost (when axes had roles; an axis of events would now be
told by a flag, or by its keys):

- An axis of events has a field that `subject_key` or
  `sample_key` resolves to, so that every table of events can be joined.
- `time_key` names the start of an event. `time_end_key` names its end: a field of
  the same type as that of `time_key`, and there is none where `time_key` resolves to
  none.
- `sample_key` names, on an axis other than the sample axis, the sample that a row belongs
  to: a ref to axis 0.
- Both keys are resolved like the others, by the axis and then by the file.

What the implementation showed, for whoever takes it up (it was complete in commits
`6467d80` to `3489302` of this repository):

- "The same physical type" for a start and an end makes files of integers invalid by
  accident, since each column is stored in the narrowest type that holds it (section D16.3 of the specification).
  Ask for the same *kind*.
- Say whether `sample_key` of the file applies to the sample axis itself, when it has a
  field of that name.
- Leaving the subjects out of a dataset leaves events that belong to nobody; they had to
  go with them.
- Programs have events without identifiers, and numbered them, as in `medication:1`.
- What would make it worth having: one function in the packages that joins events to samples
  by subject and a window of time.

## Left out of 0.3 (do not implement)

- Coverage: `covers`, `bound`, `complete`.
- Tags for a field's part in an analysis.
- `entity`, `control_key`, a key for the reference level.

## Versions of the format

A reader of 0.x reads only the versions it was written for. Files of another version are written
again from their sources.

| Version | What changed |
|---|---|
| 0.1 | the first draft |
| 0.2 | Numbers of axis entries and tree nodes are uint32, and branch lengths float64. No lists of lists. Names follow each other in the order of the records, not in a pool. Doubles that are whole numbers stay floating point. Every array and block is used once. An unknown code or flag makes the whole file unsupported. Later, without a new number: `computed_from`, `method` on axes, and preferred names for fields of results |
| 0.3 | An axis has a flag for features in place of a role, and the first is the sample axis. The structural keys. The flags of a MATRIX record, with implicit missing, and no validity bitmap for a sparse matrix. MIxS's names for controls in place of `sample_role`, and no preferred names `subject` and `time_point` |
