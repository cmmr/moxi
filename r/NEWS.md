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
