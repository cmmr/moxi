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
#'                 returns every matrix as an ordinary one.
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
    list(role = d$axes[[i]]$role, fields = tab$fields, field_info = tab$info,
         attributes = attributes_of("axis", i - 1L))
  })
  names(x$axes) <- axis_names

  x$matrices <- lapply(seq_along(d$matrices), function (i) {
    m   <- d$matrices[[i]]
    ids <- matrix_ids(m, d$axes)
    row <- table_of("matrix_rows", i - 1L, ids$rows)
    col <- table_of("matrix_cols", i - 1L, ids$cols)
    values <- read_cells(file, i - 1L, sparse && m$layout == "sparse", ids)
    list(
      row_axis = axis_names[[m$row_axis + 1L]], col_axis = axis_names[[m$col_axis + 1L]], values = values,
      type = if (m$type %in% integer_types && !is.integer(values)) "integer", symmetric = m$symmetric,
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
#'   a rule of the format, and `"moxi_unsupported"` when it uses something that
#'   this version of the package does not know, which a newer one may.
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
  stop(errorCondition(paste0("'", file, what, msg), class = c(paste0("moxi_", result), "moxi_error")))
}


check_file <- function (file) {
  if (!is.character(file) || length(file) != 1L || is.na(file)) fail("`file` must be the name of one file")
  if (!file.exists(file)) fail("there is no file '", file, "'")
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
    if (!r$scalar && length(v) == 1L && key_type(r$owner_type, r$key) != "strings") v <- I(v)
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

# The cells of matrix `number` (from 0) with their dimnames.
read_cells <- function (file, number, sparse, ids) {
  if (!sparse) {
    values <- .Call(C_moxi_r_matrix, file, number, 0L)
    dimnames(values) <- list(ids$rows, ids$cols)
    return(values)
  }
  need_matrix()
  s <- .Call(C_moxi_r_matrix, file, number, 2L)
  # Compressed rows are the compressed columns of the transposed matrix.
  values <- Matrix::sparseMatrix(
    i = s$j, p = s$p, x = if (is.logical(s$x)) s$x else as.double(s$x), dims = rev(s$dim),
    dimnames = list(ids$cols, ids$rows), index1 = FALSE)
  Matrix::t(values)
}

need_matrix <- function () {
  if (!requireNamespace("Matrix", quietly = TRUE)) fail("sparse matrices need the package 'Matrix'")
}
