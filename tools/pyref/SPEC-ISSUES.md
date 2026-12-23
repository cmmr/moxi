# Open issues in spec/moxi-format.md (0.1 draft)

Points that are still ambiguous, or are new since the attributes `uuid`,
`created` and `modified` were defined. Everything reported earlier and not listed
here has been settled in the specification. Each entry says what `moxiref.py`
does.

1. **15.1: parents or ancestors in `derived_from`.** The key holds the "`uuid` of
   each file this one was made from", and a new file "SHOULD list the old `uuid`".
   When the old file has a `derived_from` of its own, does the new one keep those
   entries, or list only its direct parent? A reader cannot tell a file with two
   parents from one with a parent and a grandparent. *Here:* `derive()` adds the
   parent at the end and keeps what the new content already lists, so a changed
   copy lists its whole line. *Suggested:* "It lists direct parents only", or
   "ancestors, oldest first".

2. **15.1: `created` of a file with several parents.** "A file made from another
   one carries its parent's `created`" does not cover merging two files.
   *Here:* `derive()` takes one parent. *Suggested:* "With several parents, it
   carries the earliest `created` among them."

3. **15.1: re-encoding and `modified`.** `modified` "says when this file was
   written", and "every change makes a new file with a new `uuid` and a new
   `modified`". But a program that only re-encodes a file "keeps all three
   attributes", although it does write a file, at a later time. The intent is
   clear, the definition is not. Two files with the same `uuid` can then differ
   byte for byte. *Here:* `write(read(file))` keeps all three. *Suggested:*
   "`modified` says when this logical content was written", and "files with the
   same `uuid` have the same logical content, but not always the same bytes".

4. **15: missing scalars.** May the one element of a scalar such as `title` or
   `generated` be missing? The text says no only for `uuid`, `created` and
   `modified`. *Here:* accepted for the others, except `default`, since a missing
   name is not the name of a matrix.

5. **6.1, 17: "reject" and "unsupported".** An unknown critical table makes a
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
