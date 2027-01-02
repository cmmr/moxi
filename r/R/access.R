#' Get one matrix
#'
#' @param x      An object of class `"moxi"`, or the name of a file. From a
#'               file, only this matrix is decoded.
#' @param name   Name of the matrix. When it is `NULL`, the matrix is the one
#'               that the file attribute `default` names, or else the first one.
#' @param sparse When `x` is the name of a file: return the matrix as a sparse
#'               matrix of the Matrix package if it is stored as sparse. See
#'               [moxi_read()].
#' @param rows   The rows to return, as numbers or names, in any order. The
#'               default is all of them. From a file, only the part of the matrix
#'               that holds the rows from the first to the last of them is
#'               decoded, so that some samples of a large file are read quickly.
#'               There is no such way to a few columns.
#'
#' @return A matrix with identifiers as dimnames. Rows are entries of the row
#'   axis, which are the samples in the usual case. A sparse one whose cells without
#'   an entry are missing, and not zero, has the attribute `moxi_implicit`, which is
#'   `"missing"`; see *Sparse matrices* in [moxi_add_matrix()].
#' @export
#' @examples
#' file <- system.file("extdata", "hmp50.moxi", package = "moxi")
#' moxi_matrix(file)[1:3, 1:4]
#' moxi_matrix(file, rows = 11:12)[, 1:4]
moxi_matrix <- function (x, name = NULL, sparse = FALSE, rows = NULL) {
  check_name_arg(name)
  if (inherits(x, "moxi")) {
    m      <- x$matrices[[pick_matrix(names(x$matrices), name, x$attributes[["default", exact = TRUE]])]]
    values <- m$values
    if (!is.null(rows)) values <- values[row_numbers(rows, rownames(values), nrow(values)), , drop = FALSE]
    return(with_implicit(values, implicit_of(m, "the matrix")))
  }
  file <- check_file(x)
  check_flag(sparse, "sparse")
  d     <- .Call(C_moxi_r_directory, file, FALSE, 1L)
  names <- member(d$matrices, "name", "")
  no    <- pick_matrix(names, name, if (!is.na(d$default_matrix)) names[[d$default_matrix + 1L]])
  m     <- d$matrices[[no]]
  ids   <- matrix_ids(m, d$axes)
  if (!is.null(rows)) rows <- row_numbers(rows, ids$rows, m$n_rows)
  read_cells(file, no - 1L, m, sparse, ids, rows)
}

# Rows given as numbers or names, as numbers.
row_numbers <- function (rows, ids, n) {
  if (is.character(rows)) {
    at <- match(rows, ids)
    if (anyNA(at)) fail("the matrix has no row '", rows[is.na(at)][[1L]], "'")
    return(at)
  }
  if (!is.numeric(rows) || anyNA(rows) || any(rows != floor(rows)) || any(rows < 1) || any(rows > n))
    fail("`rows` must be names of rows or numbers from 1 to ", n)
  rows
}

check_name_arg <- function (name) {
  if (!is.null(name) && !(is.character(name) && length(name) == 1L && !is.na(name))) fail("`name` must be one string")
}

# The position of a matrix, by the rule of spec D17.4.
pick_matrix <- function (names, name, default) {
  listing <- paste0("'", names, "'", collapse = ", ")
  if (is.null(name)) name <- default
  if (is.null(name)) {
    if (length(names) == 0L) fail("there are no matrices")
    return(1L)
  }
  no <- match(name, names)
  if (is.na(no)) fail("there is no matrix '", name, "'", if (length(names) > 0L) paste0("; there is ", listing))
  no
}


#' Get the metadata of an axis
#'
#' @param x      An object of class `"moxi"`.
#' @param axis   Name of an axis. The default is the first axis, which holds the
#'               samples.
#' @param ids    Show references to entries of another axis, such as the subject of a
#'               sample, as the identifiers of those entries? With `FALSE` they are as in
#'               the object: numbers with the attribute `moxi_ref`.
#'
#' @return A data frame with one row per entry, in the order of the axis, and
#'   the identifiers as row names.
#' @export
#' @examples
#' x <- moxi_read(system.file("extdata", "hmp50.moxi", package = "moxi"))
#' moxi_fields(x)[1:3, ]
#' names(x$axes)
#' names(moxi_fields(x, "16s_features"))
moxi_fields <- function (x, axis = names(x$axes)[[1L]], ids = TRUE) {
  check_moxi(x)
  check_flag(ids, "ids")
  fields <- x$axes[[check_axis(x, axis)]]$fields
  if (ids) for (i in seq_along(fields)) fields[[i]] <- show_ids(x, fields[[i]])
  fields
}

# References as the identifiers that they stand for; anything else as it is.
show_ids <- function (x, v) {
  if (is.list(v) && !is.object(v)) {
    if (any(vapply(v, is_ref, NA))) v[] <- lapply(v, function (e) show_ids(x, e))
    return(v)
  }
  to <- attr(v, "moxi_ref", exact = TRUE)
  if (is.null(to)) return(v)
  if (is.character(v)) return(as.vector(v))
  row.names(x$axes[[check_axis(x, to)]]$fields)[v]
}

check_moxi <- function (x) if (!inherits(x, "moxi")) fail("`x` must be an object of class \"moxi\"")

# What the caller means by the name of an axis: `sample` and `samples`, in any letter case, are the
# samples, the first axis. Any other name is itself. (tolower() depends on the locale.)
axis_name <- function (name) {
  if (is.character(name) && length(name) == 1L &&
      chartr("ABCDEFGHIJKLMNOPQRSTUVWXYZ", "abcdefghijklmnopqrstuvwxyz", name) %in% c("sample", "samples")) "samples" else name
}

check_axis <- function (x, axis) {
  axis <- axis_name(axis)
  if (!is.character(axis) || length(axis) != 1L || !(axis %in% names(x$axes)))
    fail("there is no axis named '", paste(axis, collapse = ", "), "'; there is ", paste0("'", names(x$axes), "'", collapse = ", "))
  axis
}


#' Get a taxonomy or other hierarchy
#'
#' @param x      An object of class `"moxi"`.
#' @param name   Name of the hierarchy. It can be left out when there is only
#'               one.
#' @param axis   Name of the axis. It is needed only when several axes have a
#'               hierarchy of this name.
#'
#' @return A data frame with one column per level, broadest first, and one row
#'   per entry of the axis. An entry that is not assigned at a level has `NA`.
#' @export
#' @examples
#' x <- moxi_read(system.file("extdata", "hmp50.moxi", package = "moxi"))
#' moxi_hierarchy(x)[1:3, ]
moxi_hierarchy <- function (x, name = NULL, axis = NULL) {
  check_moxi(x)
  h <- x$hierarchies[[pick_on_axis(x, x$hierarchies, name, axis, "hierarchy")]]
  x$axes[[h$axis]]$fields[h$levels]
}

# The position of a tree or hierarchy, whose names are unique on one axis only.
pick_on_axis <- function (x, objects, name, axis, what) {
  check_name_arg(name)
  on <- vapply(objects, `[[`, "", "axis")
  hit <- rep(TRUE, length(objects))
  if (!is.null(name)) hit <- hit & names(objects) == name
  if (!is.null(axis)) hit <- hit & on == check_axis(x, axis)
  if (sum(hit) == 1L) return(which(hit))
  listing <- paste0("'", names(objects), "' on axis '", on, "'", collapse = ", ")
  if (length(objects) == 0L) fail("there is no ", what)
  fail(if (any(hit)) "more than one " else "no ", what, " matches; there is ", listing)
}


#' Record where changed data came from
#'
#' Call this after changing an object that was read from a file and before
#' writing it. It records the hash of the original file as the attribute
#' `derived_from`, and removes what describes the original file only.
#'
#' @param x      An object of class `"moxi"`.
#' @param from   What the new file is made from: an object of class `"moxi"` that
#'               was read from a file, or a list of them, or a character vector
#'               of hashes.
#'
#' @return `x` with a new `derived_from` attribute, and without `sha256` and the
#'   attributes `file_written`, `file_writer` and `file_author`. Attributes
#'   that describe the data, such as `identifier` and `data_owner`, stay.
#' @export
#' @examples
#' x <- moxi_read(system.file("extdata", "hmp50.moxi", package = "moxi"))
#' x$axes$samples$fields$BMI <- NULL
#' y <- moxi_derive(x)
#' y$attributes$derived_from
moxi_derive <- function (x, from = x) {
  check_moxi(x)
  if (is.character(from)) {
    hashes <- from
  } else {
    if (inherits(from, "moxi")) from <- list(from)
    if (!is.list(from) || !all(vapply(from, inherits, NA, "moxi"))) fail("`from` must hold \"moxi\" objects or hashes")
    hashes <- unlist(lapply(from, function (f) {
      if (is.null(f$sha256)) fail("an object that was not read from a file has no hash")
      f$sha256
    }))
  }
  if (length(hashes) == 0L || !all(grepl("^[0-9a-f]{64}$", hashes))) fail("a hash must be 64 lower-case hexadecimal digits")
  for (key in c("file_written", "file_writer", "file_author")) x$attributes[[key]] <- NULL
  x$attributes$derived_from <- unique(hashes)
  x["sha256"] <- list(NULL)
  x
}
