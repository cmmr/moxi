# Issues found in the specification

Points at which the specification was ambiguous when `moxiref.py` was written
from it, and how each was settled. A new one is added at the end, with what
`moxiref.py`, and the C library, do until it is settled. None is open.

1. **A bad `identifier` or `derived_from`.** Section D15 names the keys on which a
   reader is strict, and an empty `identifier` was not among them, though
   section D15.5 says that it must not be empty. *Settled in D15.5 and D16.6:* an empty
   `identifier` makes a file invalid. The rule on the entries of `derived_from`
   binds writers only; a reader does not reject a file over one.

2. **"Reject" and "unsupported".** An unknown critical table made a reader
   "reject the file", while unknown flag bits and codes made it "report the file
   as unsupported"; flag bits of table entries were not mentioned. *Settled in D1:*
   an unknown version, code, flag bit (table entries included) or critical table
   makes the whole file unsupported, which a reader reports as something else
   than invalid.

3. **Levels below a missing one.** Section D12 said that once a level is missing,
   all narrower levels SHOULD be missing. In real taxonomies, `bean-rhizo` and
   `ibadan-homes` among them, some features have a genus but no family.
   *Settled in D12:* an entry MAY have a value below a level at which it has none.

4. **`run_date` twice.** A matrix must not have `run_date` both as an attribute and
   as a field. The two implementations differed when the attribute had another
   type or a missing value, which elsewhere means the same as no attribute.
   *Settled in D15.4:* the rule holds also when the value of the attribute is
   missing. Since point 7, an attribute of another type is invalid by itself.

5. **`elem_type` of a matrix.** Codes 12 and 13 are known types, but not allowed
   there, and higher ones are unknown. The C library called all of them invalid.
   *Settled in D1:* a known code in a place where it is not allowed is invalid, an
   unknown one unsupported.

6. **A structural key whose value is missing.** Section D13 says of optional
   keys that a missing value is the same as no key, with `default` as the only
   exception. An axis then had no way to say that the file's key is not meant for
   it. *Settled in D13 and D15.3* (the owner, 2026-12-30): a structural key of an
   axis with a missing value says that the axis has no such key, and the file's
   does not apply there. On the file, a missing value is the same as no key.

7. **A registered key of another type.** Only some of the registered keys were
   enforced. A reader took the others, such as a `title` that was a number, for the
   user's own, and only some writers refused them. *Settled in D13.1* (the owner,
   2026-12-31): every registered key has its registered type, or the file is invalid.
   The same holds for the registered columns of the history (D14), which only SHOULD have
   had theirs.
