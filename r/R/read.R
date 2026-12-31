#' Read a moxi file
#'
#' @param file     Name of the file.
#' @param verify   Check the file before reading it: every rule of the format,
#'                 and the hash that covers all of its bytes (see
#'                 [moxi_validate()]). `FALSE` saves the time this takes and
#'                 is for files that were checked before.
#' @param sparse   `TRUE` returns the matrices that the file stores as sparse
#'                 as sparse matrices of the Matrix package (`dgCMatrix`, or
#'                 `lgCMatrix` for bool), which must be installed. `FALSE`
#'                 returns every matrix as an ordinary one, with `NA` for every
#'                 missing cell. A cell without an entry in a sparse matrix can be
#'                 missing, too: see *Sparse matrices* in [moxi_add_matrix()].
#'
#' @return An object of class `"moxi"`, described in [moxi-package].
#'
#' Rows of a matrix are rows of the file, which are the samples in the usual
#' case. Use [t()] for functions that want samples in columns.
#'
#' @seealso [moxi_info()] for a summary of a file, [moxi_matrix()] to read one
#'   matrix only.
#' @export
#' @examples
#' file <- system.file("extdata", "hmp50.moxi", package = "moxi")
#' x <- moxi_read(file)
#' x
#'
#' moxi_matrix(x)[1:3, 1:4]
#' moxi_fields(x)[1:3, ]
#' x$attributes$title
moxi_read <- function (file, verify = TRUE, sparse = FALSE) {
  file <- check_file(file)
  check_flag(verify, "verify")
  check_flag(sparse, "sparse")
  read_object(file, verify, sparse)
}

# With `cells` FALSE, the matrices have no values, and the attribute `field_numbers` has the
# numbers of the fields of each axis.
read_object <- function (file, verify, sparse = FALSE, cells = TRUE) {
  d <- .Call(C_moxi_r_directory, file, verify, 2L)

  axis_names <- member(d$axes, "name", "")
  attrs  <- split_by_owner(d$attributes)
  fields <- split_by_owner(d$fields)
  for (i in seq_along(d$fields)) d$fields[[i]]$number <- i - 1L
  table_of <- function (owner_type, owner, ids) {
    read_table(d$fields[fields[[paste(owner_type, owner)]]], ids, attrs, d$attributes)
  }
  attributes_of <- function (owner_type, owner) {
    read_attributes(d$attributes[attrs[[paste(owner_type, owner)]]])
  }

  x <- list(
    version    = paste(d$version, collapse = "."),
    sha256     = d$sha256,
    attributes = attributes_of("file", 0),
    axes = list(), matrices = list(), trees = list(), hierarchies = list(),
    history = NULL, history_info = list())

  x$axes <- lapply(seq_along(d$axes), function (i) {
    tab <- table_of("axis", i - 1L, d$axes[[i]]$ids)
    list(feature = d$axes[[i]]$feature, fields = tab$fields, field_info = tab$info,
         attributes = attributes_of("axis", i - 1L))
  })
  names(x$axes) <- axis_names

  x$matrices <- lapply(seq_along(d$matrices), function (i) {
    m   <- d$matrices[[i]]
    ids <- matrix_ids(m, d$axes)
    row <- table_of("matrix_rows", i - 1L, ids$rows)
    col <- table_of("matrix_cols", i - 1L, ids$cols)
    values <- if (cells) read_cells(file, i - 1L, m, sparse, ids)
    list(
      row_axis = axis_names[[m$row_axis + 1L]], col_axis = axis_names[[m$col_axis + 1L]], values = values,
      type = if (m$type %in% integer_types && !is.integer(values)) "integer", symmetric = m$symmetric, implicit = if (is_sparse(values)) m$implicit,
      row_fields = if (length(row$fields) > 0L) row$fields, row_field_info = row$info,
      col_fields = if (length(col$fields) > 0L) col$fields, col_field_info = col$info,
      attributes = attributes_of("matrix", i - 1L))
  })
  names(x$matrices) <- member(d$matrices, "name", "")

  x$trees <- lapply(seq_along(d$trees), function (i) {
    t <- d$trees[[i]]
    list(
      axis = axis_names[[t$axis + 1L]], rooted = t$rooted,
      parent = t$parent, length = t$length, label = t$label, support = t$support,
      attributes = attributes_of("tree", i - 1L))
  })
  names(x$trees) <- member(d$trees, "name", "")

  field_names <- member(d$fields, "name", "")
  x$hierarchies <- lapply(seq_along(d$hierarchies), function (i) {
    h <- d$hierarchies[[i]]
    list(axis = axis_names[[h$axis + 1L]], levels = field_names[h$fields + 1L],
         confidence = field_names[h$confidence + 1L], attributes = attributes_of("hierarchy", i - 1L))
  })
  names(x$hierarchies) <- member(d$hierarchies, "name", "")

  steps <- table_of("history", 0, NULL)
  if (length(steps$fields) > 0L) x["history"] <- list(steps$fields)
  x$history_info <- steps$info

  if (!cells) attr(x, "field_numbers") <- lapply(seq_along(d$axes), function (i) {
    at <- fields[[paste("axis", i - 1L)]]
    structure(at - 1L, names = field_names[at])
  })
  structure(x, class = "moxi")
}


#' Check a moxi file
#'
#' Decodes everything in a file and checks every rule of the format. This
#' includes the hash that covers all bytes of the file, so any damage is found.
#'
#' @inheritParams moxi_read
#' @return `TRUE`, invisibly. Otherwise it is an error, and the message says what
#'   is wrong. The condition has the class `"moxi_invalid"` when the file breaks
#'   a rule of the format, `"moxi_unsupported"` when it uses something that
#'   this version of the package does not know, which a newer one may, and another
#'   one when nothing can be said about the file; see *Errors* in [moxi-package].
#' @export
#' @examples
#' moxi_validate(system.file("extdata", "hmp50.moxi", package = "moxi"))
moxi_validate <- function (file) {
  file <- check_file(file)
  msg  <- .Call(C_moxi_r_validate, file)
  if (is.null(msg)) return(invisible(TRUE))
  result <- attr(msg, "result")
  what   <- switch(result, invalid = "' is not a valid moxi file: ", unsupported = "' needs a newer version of this package: ",
                   "' cannot be checked: ")
  fail("'", file, what, msg, class = paste0("moxi_", result))
}


check_file <- function (file) {
  if (!is.character(file) || length(file) != 1L || is.na(file)) fail("`file` must be the name of one file")
  if (!file.exists(file)) fail("there is no file '", file, "'", class = "moxi_io")
  file
}

check_flag <- function (x, name) {
  if (!is.logical(x) || length(x) != 1L || is.na(x)) fail("`", name, "` must be TRUE or FALSE")
}

# One member of every record in a list.
member <- function (records, name, template) vapply(records, `[[`, template, name)

# Positions of the records of each owner: a list named "<owner_type> <owner>".
split_by_owner <- function (records) {
  split(seq_along(records), paste(member(records, "owner_type", ""), member(records, "owner", 0L)))
}

read_attributes <- function (records) {
  out <- lapply(records, function (r) {
    v <- keep_kind(r$value, r$type, r$logical)
    if (!r$scalar && length(v) == 1L && r$key_type != "strings") v <- I(v)
    v
  })
  names(out) <- member(records, "key", "")
  if (length(out) == 0L) list() else out
}

# The fields of one owner: a data frame, and what does not fit in one.
read_table <- function (records, ids, attrs, attributes) {
  columns <- lapply(records, function (r) keep_kind(r$values, r$type, r$logical))
  info <- lapply(records, function (r) {
    out <- list()
    if (!is.null(r$reason)) out$reason <- r$reason
    a <- attrs[[paste("field", r$number)]]
    if (!is.null(a)) out$attributes <- read_attributes(attributes[a])
    out
  })
  names(columns) <- names(info) <- member(records, "name", "")
  info <- info[lengths(info) > 0L]
  if (length(info) == 0L) info <- list()
  rows <- if (is.null(ids)) .set_row_names(if (length(columns) > 0L) length(columns[[1L]]) else 0L) else ids
  list(fields = structure(columns, row.names = rows, class = "data.frame"), info = info)
}

matrix_ids <- function (m, axes) {
  side <- function (axis, map) {
    ids <- axes[[axis + 1L]]$ids
    if (is.null(map)) ids else ids[map]
  }
  list(rows = side(m$row_axis, m$row_map), cols = side(m$col_axis, m$col_map))
}

# The cells of matrix `number` (from 0) with their dimnames. `rows` are positions,
# or NULL for all; what is between the first and the last of them is read, too.
read_cells <- function (file, number, m, sparse, ids, rows = NULL) {
  sparse <- sparse && m$layout == "sparse"
  first <- if (length(rows) > 0L) min(rows) else 1
  count <- if (length(rows) > 0L) max(rows) - first + 1 else if (is.null(rows)) NA else 0
  ids$rows <- if (is.null(rows)) ids$rows else ids$rows[first - 1 + seq_len(count)]
  if (sparse) need_matrix()
  values <- .Call(C_moxi_r_matrix_rows, file, number, if (sparse) 3L else 0L, first, count)
  if (sparse) {
    values <- Matrix::sparseMatrix(
      i = values$j, p = values$p, x = if (is.logical(values$x)) values$x else as.double(values$x),
      dims = values$dim, dimnames = unname(ids), index1 = FALSE)
  } else {
    dimnames(values) <- unname(ids)
  }
  if (!(is.null(rows) || identical(as.double(rows), first - 1 + as.double(seq_len(count)))))
    values <- values[rows - first + 1, , drop = FALSE]
  with_implicit(values, m$implicit)
}

# Marks a sparse matrix whose cells without an entry are missing, and not zero.
with_implicit <- function (values, implicit) {
  if (is_sparse(values)) attr(values, "moxi_implicit") <- if (identical(implicit, "missing")) "missing"
  values
}

need_matrix <- function () {
  if (!requireNamespace("Matrix", quietly = TRUE)) fail("sparse matrices need the package 'Matrix'")
}
