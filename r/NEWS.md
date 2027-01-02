# moxi 0.10.0

- Axes, matrices, trees and hierarchies share one set of names, and letter case does not tell two names
  apart. Files in which two of them have the same name are not valid any more; write them again from
  their sources. The same holds for the names of the fields of one axis.
- The new axis of a matrix `x` is called `x_cols`, or `x_rows` when the samples were in the columns.
  That goes for `moxi_new()` and `moxi_add_matrix()`.
- A tree without a name is called `"tree1"`, `"tree2"` and so on, and a hierarchy `"hierarchy1"`.
- `moxi_info()` and objects print as a tree, in the form of `moxi info`.
- `moxi_add_tree()` also takes a tree in Newick format, as a file or as text, with the options of the
  program `moxi`: `prune`, `node_labels` and `underscores_as_blanks`. `moxi_read_newick()` reads one without
  storing it, and `moxi_newick()` writes one. None of them needs ape. The arguments `attributes` and `step`
  of `moxi_add_tree()` come after the new ones.
- Contains version 0.10.0 of the C library.

# moxi 0.9.0

- Contains version 0.9.0 of the C library. The functions of the package are as they were.

# moxi 0.8.0

- The first axis of a file is called `"samples"`, always. Files in which it has another name are not
  valid any more; write them again from their sources. Wherever a function takes the name of an axis,
  `"sample"` and other letter cases mean the samples, too.
- The attributes `subject_key`, `time_key` and `batch_key` are no longer part of the format.
  `moxi_keys()`, the argument `keys` of `moxi_new()` and `moxi_add_axis()`, and the argument
  `subjects` of `moxi_new()` are gone. The subject, the time and the batch of a sample are ordinary fields.
- When no matrix is named and the file has no attribute `default`, the first matrix is meant.
- The axis of a matrix without a name is called `"features"`.
- `moxi_add_matrix()` finds the axes of a matrix by its row and column names, and turns a matrix that
  has the samples in its columns. Columns that are on no axis still make a new one.
- `feature` of `moxi_add_axis()` can be left out: an axis becomes one of features when a matrix of
  samples by this axis is added to the object. `moxi_add_matrix()` has an argument `feature` for axes
  that are not, such as the components of an ordination.
- `moxi_add_ref()` finds the axis by the name of the field when only one has it.
- When every value of a field of text is an identifier of another axis, `moxi_write()` and the functions
  that add to a file show the call of `moxi_add_ref()` that links them.

# moxi 0.7.0

- Axes have no roles any more. The member `role` of an axis is gone, and so is the argument
  `role` of `moxi_add_axis()`. In their place, `feature` says whether the entries of an axis are
  features: `TRUE` for what was measured in the samples, such as taxa, genes or metabolites, and
  `FALSE` for the samples and everything else. The first axis is that of the samples.
- The format changed with them, and its version is still 0.3: files that 0.6.0 wrote cannot be
  read any more; write them again from their sources.
- The subjects of a table, and its batches, can be on any axis. A column of plain identifiers of
  subjects refers to the axis that the subjects of another table are on, or to the one called
  `"subject"`, which is made when there is none.
- Attributes can have any key, such as `project` or `pH (water)`. A key that the format does not
  define needs no namespace any more, and the argument `allow_unregistered` of `moxi_write()` is
  gone.
- A file in which an attribute that the format defines has another type, such as a number as
  `title`, is invalid, and `moxi_read()` refuses it. `moxi_write()` has never written one.
- The format defines four more columns of the history: `citations`, `inputs`, `environment` and
  `duration`. These and the five that it had (`time`, `tool`, `version`, `action`, `parameters`)
  have a fixed type each, and `moxi_write()` and `moxi_read()` refuse another. A factor is no text:
  use `as.character()`.
- `moxi_add_matrix()`, `moxi_add_axis()`, `moxi_add_tree()` and `moxi_add_hierarchy()` have an
  argument `step` when they add to a file. It says what to cite for the step, which other files it
  read, its environment and how long it took, for the row that the file gets in its history. The
  hash of the file before the step is always among the `inputs` of that row:
  `step = list(citations = "10.1038/nmeth.3869", duration = 840)`.
- `moxi_add_ref()` turns a column of text, or a factor, that a table has already into a reference to
  an axis, in an object or in a file. When `moxi_add_axis()` adds the axis of subjects to a file, the
  columns of subjects that the file has as text become references to it.
- `moxi_set_default()` sets the default matrix of an object or of a file.

# moxi 0.6.0

- Reads and writes version 0.3 of the format. Files of version 0.2 cannot be read any
  more; write them again from their sources.
- Tables of subjects: `moxi_add_axis()` takes the role `"subject"`, and `moxi_new()` a
  table of `subjects`.
- `moxi_keys()`, and `keys` of `moxi_new()` and `moxi_add_axis()`, say which columns hold
  the subject, the time and the processing batch. A column of plain identifiers of subjects then becomes a
  reference, and the axis of subjects is made when there is none.
- A table can say that it has no such key, although the file has one and the table a column
  of that name: `moxi_add_axis(keys = c(subject = NA))`, or `moxi_keys(x, axis) <- c(subject = NA)`.
- `moxi_ref()` makes a column that refers to the entries of any axis, and `moxi_fields()`
  shows such columns as identifiers; `moxi_fields(ids = FALSE)` gives the numbers.
- `moxi_add_matrix()`, `moxi_add_axis()`, `moxi_add_tree()` and `moxi_add_hierarchy()` add
  to a file when their first argument is the name of one.
- A matrix is stored without its missing cells, and with its zeros, when that is the
  smallest, as for one that is mostly `NA`. An ordinary matrix reads as before. With
  `sparse = TRUE`, the member `implicit` of the matrix and the attribute `moxi_implicit` of a
  sparse one say that the cells without an entry are missing; so does the argument
  `implicit` of `moxi_add_matrix()` for a sparse matrix of your own. `moxi_info()` has a column
  `implicit`.
- The preferred names `sample_role`, `subject` and `time_point` of the format are gone.
  Controls are marked by `samp_category`, `neg_cont_type` and `pos_cont_type` of MIxS.
- Needs R 4.0 or later.

# moxi 0.5.0

- The format registers two more attributes, for results: `computed_from`, the names of
  the matrices that a matrix, a tree or an axis was computed from, which is always a
  sequence; and `method` for an axis. Older versions of the package read files that have
  them.

# moxi 0.4.0

- Programs that write the same file take turns. `moxi_write(lock = )` chooses between
  waiting, which is the default, an error, and writing without looking.
- On Windows 10 and later, a file can be replaced while another program has it open.
- Large files are read faster.

# moxi 0.3.0

- `moxi_matrix(rows = )` reads some rows of a matrix, for example a few samples,
  and decodes only the part of the file that holds them.
- Every error has a class that says what kind it is: `moxi_invalid`,
  `moxi_unsupported`, `moxi_limit`, `moxi_memory`, `moxi_io` or `moxi_usage`, all
  of them with the class `moxi_error` as well. Errors that R raises itself, such
  as those about its own memory, have none of them.
- Types, layouts and registered keys are now chosen and known by the C library
  alone. Matrices are handed to it as they are in memory, also sparse ones. Files
  are the same as before.

# moxi 0.2.0

- Reads and writes version 0.2 of the format. Files of version 0.1 cannot be read
  any more; write them again from their sources.
- Integers stay integers and doubles stay doubles. A double vector or matrix that
  holds only whole numbers used to be stored as integers, and an integer vector
  with a value above 65535 used to come back as double. Counts in a matrix of
  doubles are now stored as float64; `moxi_add_matrix(type = "integer")` stores
  them as integers.
- `moxi_type()` and the `type` of a matrix are `"integer"` or `"float32"`. The
  width of integers can no longer be chosen, since no reader sees it.
- There are no lists of lists.
- `moxi_validate()` tells apart files that are invalid from files that need a
  newer version of the package, by the class of the error.

# moxi 0.1.0

- First version. Reads and writes files of format version 0.1, which is a
  draft: files may not be readable by later versions.
