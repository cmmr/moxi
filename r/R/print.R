#' List what is in a moxi file
#'
#' Reads the description of everything in a file, but not the matrices, the
#' identifiers or the metadata. This is fast for files of any size.
#'
#' @param file   Name of the file. The file is not verified; see
#'               [moxi_validate()].
#'
#' @return An object of class `"moxi_info"`: a list of
#' \describe{
#'   \item{`file`, `file_size`}{name, and size in bytes}
#'   \item{`version`, `sha256`}{version of the format, and hash of the file}
#'   \item{`default`}{name of the default matrix, see [moxi_matrix()], or `NA`}
#'   \item{`attributes`}{the attributes of the file}
#'   \item{`history`}{names of the columns of the history table}
#'   \item{`axes`}{data frame: `name`, `feature`, `length`, `n_fields`}
#'   \item{`matrices`}{data frame: `name`, `row_axis`, `col_axis`, `n_rows`,
#'     `n_cols`, `type`, `layout`, `implicit`, `symmetric`, `n_stored`. `implicit` is what
#'     the cells are that a sparse matrix does not store, `"zero"` or `"missing"`, and `NA` for a
#'     dense one}
#'   \item{`trees`}{data frame: `name`, `axis`, `rooted`, `n_internal`}
#'   \item{`hierarchies`}{data frame: `name`, `axis`, `levels`}
#' }
#' `summary()` of a `"moxi"` object returns the same, with `NA` for what only a
#' file has.
#' @export
#' @examples
#' moxi_info(system.file("extdata", "hmp50.moxi", package = "moxi"))
moxi_info <- function (file) {
  file  <- check_file(file)
  d     <- .Call(C_moxi_r_directory, file, FALSE, 0L)
  axis  <- member(d$axes, "name", "")
  names <- member(d$matrices, "name", "")
  field <- member(d$fields, "name", "")
  owner <- paste(member(d$fields, "owner_type", ""), member(d$fields, "owner", 0L))
  len   <- member(d$axes, "length", 0)
  tree_axis <- member(d$trees, "axis", 0L) + 1L
  new_info(
    file = file, file_size = d$file_size, history = field[owner == "history 0"], version = paste(d$version, collapse = "."), sha256 = d$sha256,
    default = if (is.na(d$default_matrix)) NA_character_ else names[[d$default_matrix + 1L]],
    attributes = read_attributes(Filter(function (a) a$owner_type == "file", d$attributes)),
    axes = list(
      name = axis, feature = member(d$axes, "feature", NA), length = len,
      n_fields = vapply(seq_along(axis), function (i) sum(owner == paste("axis", i - 1L)), 0L)),
    matrices = list(
      name = names, row_axis = axis[member(d$matrices, "row_axis", 0L) + 1L],
      col_axis = axis[member(d$matrices, "col_axis", 0L) + 1L], n_rows = member(d$matrices, "n_rows", 0),
      n_cols = member(d$matrices, "n_cols", 0), type = member(d$matrices, "type", ""),
      layout = member(d$matrices, "layout", ""), implicit = member(d$matrices, "implicit", ""),
      symmetric = member(d$matrices, "symmetric", NA),
      n_stored = member(d$matrices, "n_stored", 0)),
    trees = list(
      name = member(d$trees, "name", ""), axis = axis[tree_axis], rooted = member(d$trees, "rooted", NA),
      n_internal = member(d$trees, "n_nodes", 0) - len[tree_axis]),
    hierarchies = list(
      name = member(d$hierarchies, "name", ""), axis = axis[member(d$hierarchies, "axis", 0L) + 1L],
      levels = vapply(d$hierarchies, function (h) paste(field[h$fields + 1L], collapse = " > "), "")))
}

new_info <- function (..., axes, matrices, trees, hierarchies) {
  frame <- function (columns) {
    columns <- lapply(columns, unname)
    structure(columns, row.names = .set_row_names(length(columns[[1L]])), class = "data.frame")
  }
  structure(
    list(..., axes = frame(axes), matrices = frame(matrices), trees = frame(trees), hierarchies = frame(hierarchies)),
    class = "moxi_info")
}


# What the cells of a matrix are: "bool", "integer", "float32" or "float64". The
# width of integers is not known before they are written.
cells_kind <- function (m) {
  if (!is.null(m$type)) return(m$type)
  type <- typeof(if (is_sparse(m$values)) m$values@x else m$values)
  switch(type, logical = "bool", double = "float64", type)
}

#' @export
summary.moxi <- function (object, ...) {
  x       <- object
  n_rows  <- function (a) nrow(a$fields)
  matrix  <- x$matrices
  default <- x$attributes[["default", exact = TRUE]]
  if (is.null(default)) default <- if (length(matrix) == 1L) names(matrix) else NA_character_
  tree_n  <- vapply(x$trees, function (t) length(t$parent) - nrow(x$axes[[t$axis]]$fields), 0L)
  new_info(
    file = NA_character_, file_size = NA_real_, history = as.character(names(x$history)), version = x$version,
    sha256 = if (is.null(x$sha256)) NA_character_ else x$sha256, default = default, attributes = x$attributes,
    axes = list(
      name = if (length(x$axes) > 0L) names(x$axes) else character(), feature = member(x$axes, "feature", NA),
      length = as.double(vapply(x$axes, n_rows, 0L)), n_fields = vapply(x$axes, function (a) length(a$fields), 0L)),
    matrices = list(
      name = if (length(matrix) > 0L) names(matrix) else character(), row_axis = member(matrix, "row_axis", ""),
      col_axis = member(matrix, "col_axis", ""), n_rows = as.double(vapply(matrix, function (m) nrow(m$values), 0L)),
      n_cols = as.double(vapply(matrix, function (m) ncol(m$values), 0L)),
      type = vapply(matrix, cells_kind, ""),
      layout = rep(NA_character_, length(matrix)), implicit = rep(NA_character_, length(matrix)),
      symmetric = vapply(matrix, function (m) isTRUE(m$symmetric), NA),
      n_stored = rep(NA_real_, length(matrix))),
    trees = list(
      name = if (length(x$trees) > 0L) names(x$trees) else character(), axis = member(x$trees, "axis", ""),
      rooted = member(x$trees, "rooted", NA), n_internal = as.double(tree_n)),
    hierarchies = list(
      name = if (length(x$hierarchies) > 0L) names(x$hierarchies) else character(), axis = member(x$hierarchies, "axis", ""),
      levels = vapply(x$hierarchies, function (h) paste(h$levels, collapse = " > "), "")))
}

#' @export
format.moxi_info <- function (x, width = getOption("width"), ...) {
  num  <- function (n) format(n, big.mark = ",", scientific = FALSE, trim = TRUE)
  some <- function (n, one, many = paste0(one, "s")) paste(num(n), if (n == 1) one else many)
  pad  <- function (s) paste0(s, strrep(" ", max(nchar(s, "width"), 0L) - nchar(s, "width")))
  cut  <- function (s) ifelse(nchar(s, "width") > width, paste0(strtrim(s, max(width - 3L, 1L)), "..."), s)
  section <- function (title, lines) if (length(lines) > 0L) c(paste0(title, ":"), paste0("  ", lines))

  a     <- x$attributes
  text  <- function (v) paste(gsub("[[:space:]]+", " ", as_text(v)), collapse = "; ")
  shown <- a[names(a) %in% c("title", "identifier", "description", "file_written", "file_writer")]
  keys  <- unlist(lapply(structure(key_names, names = key_names), function (k) key_value(a, k)))
  rest  <- length(a) - length(shown) - length(keys)

  head <- "<moxi>"
  if (!is.na(x$file)) head <- paste0(head, " ", basename(x$file), ", ", some(x$file_size, "byte"))
  ax <- x$axes
  mx <- x$matrices
  tr <- x$trees
  hi <- x$hierarchies
  each <- function (d, f) vapply(seq_len(nrow(d)), function (i) f(d[i, ]), "")
  cut(c(
    paste0(head, ", format version ", x$version),
    if (length(shown) > 0L) paste0(names(shown), ": ", vapply(shown, text, "")),
    if (length(keys) > 0L) paste0("keys: ", paste(names(keys), "=", keys, collapse = ", ")),
    if (rest > 0L) paste0("(", some(rest, "more attribute"), ")"),
    section("axes", paste0(pad(ax$name), "  ", each(ax, function (r) {
      what <- if (r$name == ax$name[[1L]]) some(r$length, "sample") else if (r$feature) some(r$length, "feature") else some(r$length, "entry", "entries")
      paste0(what, ", ", some(r$n_fields, "field"))
    }))[seq_len(nrow(ax))]),
    section("matrices", paste0(pad(mx$name), "  ", each(mx, function (r) {
      paste0(num(r$n_rows), " x ", num(r$n_cols), "  (", r$row_axis, " x ", r$col_axis, ")",
             if (!is.na(r$type)) paste0(", ", r$type), if (!is.na(r$layout)) paste0(", ", r$layout),
             if (identical(r$implicit, "missing")) ", implicit missing", if (r$symmetric) ", symmetric", if (nrow(mx) > 1L && identical(r$name, x$default)) ", default")
    }))[seq_len(nrow(mx))]),
    section("trees", paste0(pad(tr$name), "  ", each(tr, function (r) {
      paste0("on ", r$axis, ", ", some(r$n_internal, "internal node"), if (!r$rooted) ", unrooted")
    }))[seq_len(nrow(tr))]),
    section("hierarchies", paste0(pad(hi$name), "  ", each(hi, function (r) paste0("on ", r$axis, ": ", r$levels)))[seq_len(nrow(hi))]),
    if (length(x$history) > 0L) paste0("history: ", paste(x$history, collapse = ", "))))
}

as_text <- function (v) {
  if (inherits(v, "POSIXct")) format(v, "%Y-%m-%d %H:%M:%S", tz = "UTC", usetz = TRUE) else format(as.vector(v))
}

#' @export
print.moxi_info <- function (x, ...) {
  cat(format(x, ...), sep = "\n")
  invisible(x)
}

#' @export
format.moxi <- function (x, ...) format(summary(x), ...)

#' @export
print.moxi <- function (x, ...) {
  cat(format(x, ...), sep = "\n")
  invisible(x)
}
