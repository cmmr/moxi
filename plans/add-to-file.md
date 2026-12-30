# One call that adds to an existing file

Decided by the owner, 2026-12-30. Not started. No change of the format: a
file stays written once.

Today, adding a matrix to a file is three steps: read it, add to the
dataset, write it to the same path. The writer replaces the file only when
the new one has been written whole, so a failure leaves the old file.

To add, in the R and Python packages (and `moxi add` in the command-line
program):

    moxi_add_matrix("study.moxi", "metabolites", m, feature_axis = ...)
    moxi_add_axis("study.moxi", "medication", role = "event", fields = ...)
    moxi_add_tree("study.moxi", ...)

- A first argument that is a path, not a dataset, means: open, add, write
  to the same path, under the writer's lock (`moxi_writer_open_path`).
- In C the arrays of the old file are carried over without being decoded
  (`moxi_add_dataset`), so the cost is that of copying the file.
- The file's hash and `file_written` change, as for any new file; a row of
  the history says what was added.
- Not: appending in place. It would complicate one writer with many
  readers, and a half-finished append could damage a file that the present
  design cannot damage.
