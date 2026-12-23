# Open issues in spec/moxi-format.md (0.1 draft)

The first list was resolved in commit 2bd05bf. These points are still
ambiguous, or are new in the revised text. Each entry ends with what
`moxiref.py` does.

1. **8.1, 10.1: scope of unique names.** Axis names and matrix names are each
   "unique within the file". It is still open whether an axis and a matrix may
   have the same name, and the files in `testdata/moxi` do that (`16s`).
   *Here:* unique among axes, and among matrices. *Suggested:* "An axis and a
   matrix may have the same name."

2. **7.1: length of a chain of children.** "A chain of children MUST NOT be
   longer than 64" does not say whether the array at the top counts, or the
   levels of an enum at the bottom. *Here:* an array may have 64 generations
   below it, enum levels included, so a chain has at most 65 arrays.

3. **4, 5.1: padding before the trailer.** The list of gaps that MUST be zero
   (5.1) leaves out the one between the directory and the trailer, and section 4
   does not say that its padding is zero. *Here:* non-zero bytes give a warning.

4. **5.1: an empty block inside another block.** Its offset may be any multiple
   of 8 from the header to the directory, so it may point into the middle of a
   block with data. "Another block may start at the same offset" suggests that
   only this case was meant. *Here:* accepted anywhere in that range.

5. **6.1: order of the tables.** "A writer stores them in the order of their
   entries ... with zero padding" stands outside section 16, whose rules a reader
   must not enforce. By section 18 a file with another order is then invalid, but
   the sentence speaks only of writers. *Here:* the reader does not check it.
   *Suggested:* move the sentence to section 16.

6. **10.1, 12, 16: unused CHUNK and LEVEL records.** The runs have "nothing
   between them", but records after the last run are not mentioned. Section 16
   forbids unused arrays, blocks and strings, not chunks or levels. *Here:*
   accepted. *Suggested:* the sum of all `n_chunks` MUST equal the number of
   CHUNK records, and likewise for LEVEL.

7. **15: types of registered keys.**
   - "`string` and `number` mean a scalar unless `sequence` is added" leaves out
     `datetime`, the type of `created`.
   - Must a "string, sequence" have the scalar flag clear, even for one creator?
   - May a "string" be an enum array?
   - May the one element of a scalar be missing?

   *Here:* the writer wants a scalar for `created`, a sequence for "string,
   sequence" and a plain string array, and accepts a missing element. For
   `default` a missing element is an error, since it names no matrix.

8. **13: passing on unknown keys.** A reader hands an unregistered plain key to
   its caller, but a writer MUST NOT write it, so a tool that reads and rewrites
   a file has to drop or rename the key. *Here:* `write()` raises an error.

9. **6.1, 17: "reject" and "unsupported".** An unknown critical table makes a
   reader "reject the file", while unknown flag bits and codes make it "report
   the file as unsupported", which is "different from invalid". An unknown
   critical table, and an unknown 0.x version, are surely unsupported too. An
   unknown flag bit on the entry of an unknown, non-critical table is not
   covered. *Here:* all of these are reported as unsupported.

10. **18, item 5.** "`first_chunk` and `first_level` of an object with none ...
    refer to nothing": a hierarchy always has at least one level (12), so only
    `first_chunk` can be meant.

Two observations from converting real data, which need no change to be valid:

- **12:** "Once a level is missing, all narrower levels SHOULD be missing" fails
  in real taxonomies. In `bean-rhizo` and `ibadan-homes` some features have a
  genus but no family. A converter can only drop data or go against the SHOULD.
- **15.1:** `generator` is the software "that wrote the file". A converter has
  to choose between its own name and that of the source file, and there is no
  registered key for the other one.
