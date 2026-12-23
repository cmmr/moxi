# Open issues in spec/moxi-format.md (0.1 draft)

Points that are still ambiguous. Everything reported earlier and not listed here
has been settled in the specification. Each entry says what `moxiref.py` does.

1. **15.1: what a reader does with a bad `identifier` or `derived_from`.**
   `identifier` "MUST NOT be empty", and each entry of `derived_from` "is a hash in
   text form, and none is missing". By sections 2 and 18 a file that breaks either
   rule is invalid. But section 15 names only `file_written`, `file_writer` and
   `default` as keys on which a reader is strict, and a bad entry in either key
   does no harm to the rest of the file. *Here:* an empty `identifier` is an error,
   and a bad entry in `derived_from` gives a warning; the writer refuses both.
   *Suggested:* the same for both keys: "A reader treats an attribute that breaks
   these rules as one it does not know."

2. **6.1, 17: "reject" and "unsupported".** An unknown critical table makes a
   reader "reject the file", while unknown flag bits and codes make it "report
   the file as unsupported", which is "different from invalid". The first case and
   an unknown version are surely unsupported too. An unknown flag bit on the entry
   of an unknown, non-critical table is not covered. *Here:* all are reported as
   unsupported.

An observation from converting real data:

- **12:** "Once a level is missing, all narrower levels SHOULD be missing" fails
  in real taxonomies. In `bean-rhizo` and `ibadan-homes` some features have a
  genus but no family. A converter can only drop data or go against the SHOULD.
