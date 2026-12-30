# Issues found in spec/moxi-format.md

Points at which the specification was ambiguous when `moxiref.py` was written
from it, and how each was settled. A new one is added at the end, with what
`moxiref.py`, and the C library, do until it is settled. Those from number 6 on
are open.

1. **A bad `identifier` or `derived_from`.** Section 15 names the keys on which a
   reader is strict, and an empty `identifier` was not among them, though
   section 15.1 says that it must not be empty. *Settled in 15.1:* an empty
   `identifier` makes a file invalid. The rule on the entries of `derived_from`
   binds writers only; a reader does not reject a file over one.

2. **"Reject" and "unsupported".** An unknown critical table made a reader
   "reject the file", while unknown flag bits and codes made it "report the file
   as unsupported"; flag bits of table entries were not mentioned. *Settled in 17:*
   an unknown version, code, flag bit (table entries included) or critical table
   makes the whole file unsupported, which a reader reports as something else
   than invalid.

3. **Levels below a missing one.** Section 12 said that once a level is missing,
   all narrower levels SHOULD be missing. In real taxonomies, `bean-rhizo` and
   `ibadan-homes` among them, some features have a genus but no family.
   *Settled in 12:* an entry MAY have a value below a level at which it has none.

4. **`run_date` twice.** A matrix must not have `run_date` both as an attribute and
   as a field. The two implementations differed when the attribute had another
   type or a missing value, which elsewhere means the same as no attribute.
   *Settled in 15.4:* the rule holds whatever the type and value of the
   attribute.

5. **`elem_type` of a matrix.** Codes 12 and 13 are known types, but not allowed
   there, and higher ones are unknown. The C library called all of them invalid.
   *Settled in 17:* a known code in a place where it is not allowed is invalid, an
   unknown one unsupported.

6. **The type of an end.** Section 15.1 asks for the same physical type of the
   fields that `time_key` and `time_end_key` name. Section 7.5 has integers
   stored in the narrowest type that holds them, which differs between two
   columns: starts of 0 to 200 are uint8, and ends of 7 to 300 uint16. A writer
   that follows 7.5 makes an invalid file. *Now:* the rule is checked as it is
   written, and `moxi create` and the R and Python packages store both columns in
   the wider of the two types. The same *kind* (section 7.5) could be asked for
   instead. Nothing is said of the levels when both are enums: they may differ.

7. **`sample_key` and the sample axis.** The table of section 15.1 says that the
   key is "on an axis other than the sample axis". Is a file invalid in which the
   file's `sample_key` is `sample` and the sample axis has a field of that name
   with text? *Now:* yes. The key names that field, by the rule for all axes, so
   it must be a ref to the sample axis.

8. **A structural key whose value is missing.** Section 15.4 says of optional
   keys that a missing value is the same as no key, with `default` as the only
   exception. *Now:* so it is for the structural keys, too.
