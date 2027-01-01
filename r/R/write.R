#' Write a moxi file
#'
#' @param x        An object of class `"moxi"`, from [moxi_read()] or
#'                 [moxi_new()]. Anything else is handed to [moxi_new()]
#'                 first, together with `...`: a matrix of samples by features,
#'                 or a named list of such matrices.
#' @param file     Name of the file to write. An existing file is replaced, but
#'                 only once the new one is complete.
#' @param ...      Arguments for [moxi_new()] when `x` is not a `"moxi"` object.
#' @param file_written   Time to record as the time of writing, as a `POSIXct`.
#'                 The default is the current time. Give a fixed time to get the
#'                 same bytes, and so the same hash, on every run.
#' @param file_writer    Name and version of the program to record as the writer
#'                 of the file. The default names this package. A package that
#'                 calls this function should give its own.
#' @param validate Check the new file with [moxi_validate()] before it is moved
#'                 into place.
#' @param level    Compression level of Zstandard, from 1 (fast) to 19 (small),
#'                 or `NA` for no compression.
#' @param chunk_entries  Matrices are stored in chunks of whole rows with at most
#'                 this many cells each.
#' @param lock     What to do when another program is writing the same file:
#'                 `"wait"` until it is done, `"fail"` with an error of class
#'                 `"moxi_io"`, or `"none"`, to write without looking. The file is
#'                 then that of the last to finish. Programs that read the file
#'                 never wait, and always find a complete one. On network file
#'                 systems a lock may not reach other machines.
#'
#' @details
#' `x$attributes$file_written` and `x$attributes$file_writer` say how the file
#' that `x` came from was written. They are not copied to the new file; the
#' arguments of the same names take their place. All other attributes are
#' written as they are. If the content of `x` was changed after reading, call
#' [moxi_derive()] first, to record which file the new one is based on.
#'
#' `x$version` and `x$sha256` are ignored.
#'
#' Reading a file and writing it again keeps the logical content. These things
#' can change:
#' - the hash, the compression, and the layout (dense, or sparse of either kind) and chunks of
#'   the matrices, which the writer chooses;
#' - a row or column map that lists all entries of an axis in order is left
#'   out, since it says nothing;
#' - the true cells of a sparse bool matrix are no longer listed as values,
#'   unless some cell is missing;
#' - integers of 2^53 and more, and times before 1698 or after 2242, may have
#'   been rounded when they were read;
#' - integers are stored in the narrowest type again, and float32 numbers as
#'   float64, unless [moxi_type()] says that they are float32;
#' - a list field in which every list is missing becomes a list of strings;
#' - an attribute that the format defines as a sequence is written as one, even
#'   if the file had it as a single value.
#'
#' Fields are not turned into references by themselves. When every value of a field of text is an
#' identifier of another axis, a message shows the call of [moxi_add_ref()] that links them. It
#' comes for objects that were not read from a file.
#'
#' @return The SHA-256 hash of the file, invisibly, as 64 hexadecimal digits.
#'   It is the one that [moxi_read()] reports: the hash of the file without its
#'   last 32 bytes, which are the hash itself.
#' @export
#' @examples
#' counts <- matrix(
#'   c(5L, 0L, 3L, 0L, 9L, NA), nrow = 2,
#'   dimnames = list(c("s1", "s2"), c("asv1", "asv2", "asv3")))
#' file <- tempfile(fileext = ".moxi")
#' moxi_write(counts, file)
#' moxi_read(file)$matrices[[1]]$values
#' unlink(file)
moxi_write <- function (x, file, ..., file_written = NULL, file_writer = NULL, validate = TRUE, level = 9,
                        chunk_entries = NULL, lock = c("wait", "fail", "none")) {
  if (!identical(lock, c("wait", "fail", "none")) && !(is.character(lock) && length(lock) == 1L && lock %in% c("wait", "fail", "none")))
    fail("`lock` must be \"wait\", \"fail\" or \"none\"")
  lock <- lock[[1L]]
  if (!inherits(x, "moxi")) x <- moxi_new(x, ...)
  else if (length(list(...)) > 0L) fail("unknown arguments in `...`; they are for moxi_new()")
  if (!is.character(file) || length(file) != 1L || is.na(file)) fail("`file` must be the name of one file")
  check_flag(validate, "validate")
  if (length(level) != 1L || !(is.na(level) || (is.numeric(level) && level >= 1 && level <= 22)))
    fail("`level` must be a number from 1 to 22, or NA")
  if (is.null(chunk_entries)) chunk_entries <- 2^22
  if (!is.numeric(chunk_entries) || length(chunk_entries) != 1L || is.na(chunk_entries) || chunk_entries < 1)
    fail("`chunk_entries` must be a positive number")
  if (is.null(file_written)) file_written <- Sys.time()
  if (inherits(file_written, "POSIXlt")) file_written <- as.POSIXct(file_written)
  if (!inherits(file_written, "POSIXct") || length(file_written) != 1L || !is.finite(unclass(file_written)))
    fail("`file_written` must be one POSIXct time")
  if (is.null(file_writer))
    file_writer <- default_writer()
  if (!is.character(file_writer) || length(file_writer) != 1L || is.na(file_writer) || file_writer == "")
    fail("`file_writer` must be one string")

  file <- path.expand(file)
  if (!dir.exists(dirname(file))) fail("there is no folder '", dirname(file), "'", class = "moxi_io")
  ptr <- open_writer(file, level, chunk_entries, validate, lock)
  out <- list(ptr = ptr, axes = names(x$axes), old = no_objects)
  on.exit(.Call(C_moxi_r_writer_close, out$ptr))

  write_content(out, x)
  hash <- .Call(C_moxi_r_writer_finish, out$ptr, to_microseconds(file_written), enc2utf8(file_writer))
  if (is.null(x$sha256)) suggest_links(x, names(x$axes), file)
  invisible(hash)
}


# The library writes to a temporary file and gives it its name at the end. Closing the
# writer before that removes it.
open_writer <- function (file, level, chunk_entries, validate, lock) {
  while (is.null(ptr <- .Call(C_moxi_r_writer_open, file, as.integer(level), as.double(chunk_entries),
                              validate, lock != "none"))) {
    if (lock == "fail") fail("another program is writing '", file, "'", class = "moxi_io")
    Sys.sleep(0.05)
  }
  ptr
}

# How many objects of each kind the writer has already. When it has axes, it has the new ones,
# too (add.R).
no_objects <- c(axes = 0L, matrices = 0L, trees = 0L, hierarchies = 0L)
new_objects <- function (out, x, kind) {
  i <- seq_along(x[[kind]])
  i[i > out$old[[kind]]]
}

# Writes an object, but for what out$old says is there already.
write_content <- function (out, x) {
  check_names(names(x$axes), length(x$axes), "an axis")
  check_names(names(x$matrices), length(x$matrices), "a matrix")
  check_names(names(x$trees), length(x$trees), "a tree", unique = FALSE)
  check_names(names(x$hierarchies), length(x$hierarchies), "a hierarchy", unique = FALSE)
  if (length(x$axes) == 0L) fail("there is no sample axis")
  means <- vapply(names(x$axes), axis_name, "") == "samples"
  if (names(x$axes)[[1L]] != "samples" || any(means[-1L]))
    fail("the first axis holds the samples and is called 'samples', and no other can have such a name; there is ",
         paste0("'", names(x$axes), "'", collapse = ", "))

  default <- x$attributes[["default", exact = TRUE]]
  if (!is.null(default) && !(is.character(default) && length(default) == 1L && default %in% names(x$matrices)))
    fail("the attribute 'default' must be the name of a matrix")

  out$axes <- names(x$axes)
  out$ids  <- lapply(x$axes, function (a) row.names(a$fields)) # for references by name

  # Axes first: everything else refers to them.
  ids <- vector("list", length(x$axes))
  names(ids) <- names(x$axes)
  for (i in seq_along(x$axes)) {
    a    <- x$axes[[i]]
    what <- paste0("axis '", names(ids)[[i]], "'")
    ids[[i]] <- axis_ids(a$fields, what)
    if (!is.logical(a$feature) || length(a$feature) != 1L) fail(what, ": its member `feature` must be TRUE or FALSE")
    if (i == 1L && isTRUE(a$feature)) fail(what, ": the first axis holds the samples, so its member `feature` must be FALSE")
    if (out$old[["axes"]] == 0L) .Call(C_moxi_r_add_axis, out$ptr, names(ids)[[i]], isTRUE(a$feature), add_array(out, describe(ids[[i]], what)))
  }

  numbers <- list() # field numbers on each axis, for the hierarchies
  for (i in seq_along(x$axes)) {
    a      <- x$axes[[i]]
    what   <- paste0("axis '", names(ids)[[i]], "'")
    fields <- a$fields
    there  <- if (i <= out$old[["axes"]]) out$fields[[i]]
    if (length(there) > 0L) fields <- fields[setdiff(names(fields), names(there))]
    numbers[[i]] <- c(there, write_table(out, "axis", i - 1L, fields, a$field_info, length(ids[[i]]), what))
    if (i > out$old[["axes"]]) write_attributes(out, "axis", i - 1L, a$attributes, what)
  }
  for (i in new_objects(out, x, "matrices")) write_matrix(out, i - 1L, names(x$matrices)[[i]], x$matrices[[i]], ids)

  for (i in new_objects(out, x, "trees")) {
    t    <- x$trees[[i]]
    what <- paste0("tree '", names(x$trees)[[i]], "'")
    axis <- axis_number(out$axes, t$axis, what)
    n    <- length(ids[[axis + 1L]])
    if (!is.numeric(t$parent) || length(t$parent) < n) fail(what, ": `parent` must have at least one node per entry of the axis")
    nodes  <- length(t$parent)
    parent <- t$parent - 1
    parent[is.na(parent)] <- 4294967295 # the format's "none"
    node_data <- function (v, n, name) {
      if (is.null(v)) return(NA_integer_)
      if (name != "label" && (is.numeric(v) || all(is.na(v)))) v <- as.double(v)
      if (typeof(v) != (if (name == "label") "character" else "double") || length(v) != n)
        fail(what, ": `", name, "` must be a ", if (name == "label") "character" else "numeric", " vector of length ", n)
      add_array(out, describe(v, what, NULL))
    }
    arrays <- c(
      add_numbers(out, parent),
      node_data(t$length, nodes, "length"),
      node_data(t$label, nodes - n, "label"),
      node_data(t$support, nodes - n, "support"))
    .Call(C_moxi_r_add_tree, out$ptr, names(x$trees)[[i]], axis, isTRUE(t$rooted), as.double(nodes), arrays)
    write_attributes(out, "tree", i - 1L, t$attributes, what)
  }

  for (i in new_objects(out, x, "hierarchies")) {
    h    <- x$hierarchies[[i]]
    what <- paste0("hierarchy '", names(x$hierarchies)[[i]], "'")
    axis <- axis_number(out$axes, h$axis, what)
    if (length(h$levels) == 0L) fail(what, ": it has no levels")
    confidence <- if (is.null(h$confidence)) rep(NA_character_, length(h$levels)) else as.character(h$confidence)
    if (length(confidence) != length(h$levels)) fail(what, ": `confidence` must have one element per level")
    here <- numbers[[axis + 1L]]
    find <- function (names) {
      no <- here[names]
      if (any(is.na(no) & !is.na(names))) fail(what, ": the axis has no field '", names[is.na(no) & !is.na(names)][[1L]], "'")
      unname(no)
    }
    if (anyNA(h$levels)) fail(what, ": a level is NA")
    .Call(C_moxi_r_add_hierarchy, out$ptr, names(x$hierarchies)[[i]], axis, find(h$levels), find(confidence))
    write_attributes(out, "hierarchy", i - 1L, h$attributes, what)
  }

  if (out$old[["axes"]] > 0L) return(invisible()) # the rest is there

  if (length(x$history) > 0L) {
    if (!is.data.frame(x$history)) fail("`history` must be a data frame")
    write_table(out, "history", 0L, x$history, x$history_info, nrow(x$history), "history")
  }

  a <- x$attributes
  write_attributes(out, "file", 0L, a[!(names(a) %in% c("file_written", "file_writer"))], "file")
}


check_names <- function (names, n, what, unique = TRUE) {
  if (n == 0L) return(invisible())
  if (is.null(names) || anyNA(names) || any(names == "")) fail(what, " has no name")
  if (unique && anyDuplicated(names)) fail("two objects have the name '", names[anyDuplicated(names)], "': ", what, " needs its own")
}

# The identifiers of an axis: the row names of its data frame.
axis_ids <- function (fields, what) {
  if (!is.data.frame(fields)) fail(what, ": `fields` must be a data frame")
  if (nrow(fields) > 0L && is.integer(.row_names_info(fields, 0L)))
    fail(what, ": the row names of the data frame must be the identifiers, but it has none")
  ids <- row.names(fields)
  if (anyNA(ids) || any(ids == "") || anyDuplicated(ids)) fail(what, ": the identifiers must be unique and not empty")
  ids
}

# Writes a data frame of fields. Returns the field numbers, named.
write_table <- function (out, owner_type, owner, fields, info, n, what) {
  if (length(fields) == 0L) return(integer())
  if (!is.data.frame(fields)) fail(what, ": the fields must be a data frame")
  if (nrow(fields) != n) fail(what, ": the data frame has ", nrow(fields), " rows, not ", n)
  check_names(names(fields), length(fields), paste0(what, ": a field"))
  numbers <- integer(length(fields))
  for (i in seq_along(fields)) {
    name  <- names(fields)[[i]]
    where <- paste0(what, ", field '", name, "'")
    extra <- info[[name, exact = TRUE]]
    v     <- fields[[i]]
    d     <- describe(v, where)
    if (owner_type == "history") check_history(name, d, where)
    array <- add_array(out, d)
    reason <- NA
    if (!is.null(extra$reason)) {
      r <- extra$reason
      if (!is.factor(r) || length(r) != n) fail(where, ": `reason` must be a factor with one element per row")
      if (any(!is.na(r) & !is_missing(v))) fail(where, ": there is a reason for a value that is not missing")
      reason <- add_array(out, describe(r, where))
    }
    numbers[[i]] <- .Call(C_moxi_r_add_field, out$ptr, owner_codes[[owner_type]], owner, name, array, reason)
    write_attributes(out, "field", numbers[[i]], extra$attributes, where)
  }
  names(numbers) <- names(fields)
  numbers
}

# Which elements of a field are missing? NaN is a value, unlike in is.na().
is_missing <- function (x) {
  if (is.list(x) && !inherits(x, "POSIXlt")) vapply(x, is.null, NA)
  else if (is.double(x) && !is.object(x)) is.na(x) & !is.nan(x)
  else is.na(x)
}

write_attributes <- function (out, owner_type, owner, attributes, what) {
  if (length(attributes) == 0L) return(invisible())
  if (!is.list(attributes)) fail(what, ": attributes must be a named list")
  check_names(names(attributes), length(attributes), paste0(what, ": an attribute"))
  for (key in names(attributes)) {
    value  <- attributes[[key, exact = TRUE]]
    where  <- paste0(what, ", attribute '", key, "'")
    if (inherits(value, "POSIXlt")) value <- as.POSIXct(value)
    scalar <- check_attribute(owner_type, key, value, where)
    .Call(C_moxi_r_add_attr, out$ptr, owner_codes[[owner_type]], owner, key, add_array(out, describe(value, where)), scalar)
  }
}

write_matrix <- function (out, number, name, m, ids) {
  what   <- paste0("matrix '", name, "'")
  row_no <- axis_number(out$axes, m$row_axis, what)
  col_no <- axis_number(out$axes, m$col_axis, what)
  values <- plain_matrix(m$values, what)
  names  <- if (is.null(dimnames(values))) list(NULL, NULL) else dimnames(values)
  maps   <- list(
    entry_map(names[[1L]], ids[[row_no + 1L]], nrow(values), paste0(what, ", rows")),
    entry_map(names[[2L]], ids[[col_no + 1L]], ncol(values), paste0(what, ", columns")))
  symmetric <- isTRUE(m$symmetric)
  if (symmetric && !(row_no == col_no && identical(maps[[1L]], maps[[2L]]) && is_symmetric(values)))
    fail(what, ": it is marked as symmetric but is not")

  cells <- matrix_cells(values)
  if (!is.null(m$type)) check_type(m$type, paste0(what, ": `type`"))
  # A symmetric matrix has one map for both sides.
  if (symmetric) maps[2L] <- list(NULL)
  maps  <- vapply(maps, function (map) if (is.null(map)) NA_integer_ else add_numbers(out, map - 1L), 0L)
  .Call(C_moxi_r_add_matrix, out$ptr, name, c(row_no, col_no, maps), dim(values), symmetric,
        implicit_of(m, what) == "missing", store_code(cells$x, m$type), cells$x, cells$p, cells$i)

  write_table(out, "matrix_rows", number, m$row_fields, m$row_field_info, nrow(values), paste0(what, ", rows"))
  write_table(out, "matrix_cols", number, m$col_fields, m$col_field_info, ncol(values), paste0(what, ", columns"))
  write_attributes(out, "matrix", number, m$attributes, what)
}

# What the cells without an entry are, "zero" or "missing". Of an ordinary matrix it says nothing.
implicit_of <- function (m, what) {
  if (!is_sparse(m$values)) return("zero")
  implicit <- m$implicit
  if (is.null(implicit)) implicit <- attr(m$values, "moxi_implicit", exact = TRUE)
  if (is.null(implicit)) return("zero")
  if (!(identical(implicit, "zero") || identical(implicit, "missing"))) fail(what, ": `implicit` must be \"zero\" or \"missing\"")
  implicit
}

is_sparse <- function (x) isS4(x) && inherits(x, "sparseMatrix")

# A base matrix of numbers or logicals, or a sparse one of the Matrix package.
plain_matrix <- function (x, what) {
  if (is_sparse(x)) return(x)
  if (is.data.frame(x) || inherits(x, "dist") || isS4(x)) x <- as.matrix(x)
  if (!is.matrix(x)) fail(what, ": the values must be a matrix")
  if (!(is.logical(x) || is.numeric(x))) fail(what, ": the values must be numbers or logicals, not ", typeof(x))
  x
}

# The values of a matrix as moxi_r_add_matrix() takes them.
matrix_cells <- function (x) {
  if (!is_sparse(x)) return(list(x = x, p = NULL, i = NULL))
  need_matrix()
  x <- methods::as(methods::as(x, "generalMatrix"), "CsparseMatrix")
  list(x = if (methods::is(x, "nsparseMatrix")) rep(TRUE, length(x@i)) else x@x, p = x@p, i = x@i)
}

is_symmetric <- function (x) {
  if (nrow(x) != ncol(x)) return(FALSE)
  if (is_sparse(x)) {
    a <- matrix_cells(x)
    b <- matrix_cells(Matrix::t(x))
    return(identical(a, b))
  }
  x <- unname(x)
  attributes(x) <- list(dim = dim(x))
  identical(x, t(x))
}

# Which entries of an axis do the rows (or columns) of a matrix describe?
# NULL when they are all entries in order.
entry_map <- function (names, ids, n, what) {
  if (is.null(names)) {
    if (n == 0L && length(ids) > 0L) return(integer()) # R drops the names of a side of length 0
    if (n != length(ids)) fail(what, ": they have no names, and their number is not that of the axis")
    return(NULL)
  }
  map <- match(names, ids)
  if (anyNA(map)) fail(what, ": '", names[is.na(map)][[1L]], "' is not on the axis")
  if (anyDuplicated(map)) fail(what, ": '", names[anyDuplicated(map)], "' appears twice")
  if (length(map) == length(ids) && identical(map, seq_along(ids))) NULL else map
}
