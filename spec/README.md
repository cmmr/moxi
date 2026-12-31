# The specification of the moxi file format

Version 0.3 (draft), in three documents. Read them in this order, and stop where you
have what you need:

| Document | For whom | Sections |
|---|---|---|
| [file-format.md](file-format.md) | anyone who wants to know what the bytes of a file mean: header, trailer, blocks, arrays, and the records of axes, fields, matrices, trees, hierarchies and attributes | F1 to F14 |
| [development.md](development.md) | those who write a reader or a writer of their own: every rule that makes a file valid or invalid, and what programs must do and may choose | D1 to D20 |
| [standard-usage.md](standard-usage.md) | those who put data into files: recommended names, attributes and units, and ways to arrange subjects, samples, replicates and results. Of all this, only the types of the registered names are enforced | U1 to U9 |

Whoever only uses moxi files, with one of the packages, needs the third alone.

Error messages, comments in the code and the test files cite sections by letter and
number: D8.1 has the rules for the AXIS record, and F8.1 its bytes. Sections 2 to 14 of
the first two documents are about the same objects.
