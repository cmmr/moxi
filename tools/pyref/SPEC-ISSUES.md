# Open issues in spec/moxi-format.md (0.1 draft)

Points that are still ambiguous, or are new since `uuid` and `created` became
required. Everything reported earlier and not listed here has been settled in
the specification. Each entry says what `moxiref.py` does.

1. **15, 15.1: required keys in an optional registry.** Section 15 still opens
   with "Every key and name in it is optional in a file" and "a reader that finds
   another type treats the attribute as one it does not know, except for
   `default`". Both contradict "Every file has the attributes `uuid` and
   `created`. A file without either is invalid." *Here:* section 15.1 wins: a
   missing or malformed `uuid` or `created` is an error. *Suggested:* "Every key
   in it is optional except `uuid` and `created`", and "except for `uuid`,
   `created` and `default`".

2. **15.1: which UUIDs are valid.** The text fixes the form but not the version
   or the variant, so the nil UUID and any 32 digits in the right groups pass.
   *Here:* only the form is checked. *Suggested:* "Any version is allowed;
   readers check only the form."

3. **15.1: what is an unchanged copy.** "A program that copies a file unchanged
   keeps both attributes", while one that "writes a new file from an existing
   one" gives it a new `uuid`. A program that writes the same content with other
   compression, chunks or array order lies between the two. *Here:*
   `write(read(file))` keeps both, because the model holds them; a caller that
   changes the content has to remove them. *Suggested:* say whether "unchanged"
   means the bytes or the content.

4. **15.1: the meaning of `created`.** It is now the time "when this file was
   written". There is no longer a key for the date of the dataset itself, which
   DataCite and BIOM record and which `created` used to hold. A converter that
   passes on the source's date, as `build_fixtures.py` does, strictly goes
   against the definition. *Suggested:* a separate key, such as `issued`.

5. **8.1, 10.1: scope of unique names.** Axis names and matrix names are each
   "unique within the file". Whether an axis and a matrix may have the same name
   is open, and the files in `testdata/moxi` do that (`16s`). *Here:* unique among
   axes, and among matrices. *Suggested:* "An axis and a matrix may have the same
   name."

6. **15: missing scalars.** May the one element of a scalar such as `title` be
   missing? The text says no for `uuid` and `created` only. *Here:* accepted for
   the other keys, except `default`, since a missing name is not the name of a
   matrix.

7. **6.1, 17: "reject" and "unsupported".** An unknown critical table makes a
   reader "reject the file", while unknown flag bits and codes make it "report
   the file as unsupported", which is "different from invalid". The first case and
   an unknown version are surely unsupported too. An unknown flag bit on the entry
   of an unknown, non-critical table is not covered. *Here:* all are reported as
   unsupported.

Two observations from converting real data:

- **12:** "Once a level is missing, all narrower levels SHOULD be missing" fails
  in real taxonomies. In `bean-rhizo` and `ibadan-homes` some features have a
  genus but no family. A converter can only drop data or go against the SHOULD.
- **15.1:** `generator` is the software "that wrote the file". A converter has
  to choose between its own name and that of the source file, and there is no
  registered key for the other one.
