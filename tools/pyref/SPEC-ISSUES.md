# Open issues in spec/moxi-format.md (0.1 draft)

Points that are still ambiguous, or are new since the attributes `uuid`,
`file_written`, `file_writer` and `run_date` were defined. Everything reported
earlier and not listed here has been settled in the specification. Each entry
says what `moxiref.py` does.

1. **15.1: re-encoding against the definitions.** `file_written` "says when the
   file was written" and `file_writer` "names the program that wrote the file".
   A program that only re-encodes a file "keeps all three attributes", so in its
   output both are untrue: another program wrote those bytes, at a later time.
   The rule itself is clear. *Here:* `write(read(file))` keeps all three.
   *Suggested:* define them as when, and by which program, "this content was
   first written under this `uuid`".

2. **15.4: `run_date` as a field.**
   - The field goes "on the rows of the matrix (owner code 6)". That holds only
     when the rows are samples. For a matrix with the samples in its columns it
     has to be owner code 7.
   - Whether such a field has to be a date or datetime is not stated.
   - Whether a file may have both the attribute and the field, and which one
     then counts, is open.

   *Here:* none of this is checked. *Suggested:* "on the side of the matrix that
   holds the samples (owner code 6 or 7), as a date or datetime field", and "the
   field takes precedence over the attribute".

3. **15: missing scalars.** May the one element of a scalar such as `title` or
   `run_date` be missing? The text says no only for `uuid`, `file_written` and
   `file_writer`. *Here:* accepted for the others, except `default`, since a
   missing name is not the name of a matrix.

4. **6.1, 17: "reject" and "unsupported".** An unknown critical table makes a
   reader "reject the file", while unknown flag bits and codes make it "report
   the file as unsupported", which is "different from invalid". The first case and
   an unknown version are surely unsupported too. An unknown flag bit on the entry
   of an unknown, non-critical table is not covered. *Here:* all are reported as
   unsupported.

An observation from converting real data:

- **12:** "Once a level is missing, all narrower levels SHOULD be missing" fails
  in real taxonomies. In `bean-rhizo` and `ibadan-homes` some features have a
  genus but no family. A converter can only drop data or go against the SHOULD.
