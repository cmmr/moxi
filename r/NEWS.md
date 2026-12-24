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
