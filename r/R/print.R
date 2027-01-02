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
#'   \item{`default`}{name of the matrix that [moxi_matrix()] returns when none is named, or `NA`
#'     when there is no matrix}
#'   \item{`attributes`}{the attributes of the file}
#'   \item{`history`, `n_steps`}{names of the columns of the history table, and the number of its rows}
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
    file = file, file_size = d$file_size, history = field[owner == "history 0"],
    n_steps = max(0, member(d$fields, "length", 0)[owner == "history 0"]), version = paste(d$version, collapse = "."), sha256 = d$sha256,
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
  if (is.null(default)) default <- if (length(matrix) > 0L) names(matrix)[[1L]] else NA_character_
  tree_n  <- vapply(x$trees, function (t) length(t$parent) - nrow(x$axes[[t$axis]]$fields), 0L)
  new_info(
    file = NA_character_, file_size = NA_real_, history = as.character(names(x$history)),
    n_steps = if (is.null(x$history)) 0 else as.double(nrow(x$history)), version = x$version,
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
  cut  <- function (s) ifelse(nchar(s, "width") > width, paste0(strtrim(s, max(width - 3L, 1L)), "..."), s)
  each <- function (d, f) lapply(seq_len(nrow(d)), function (i) f(d[i, ]))
  box  <- if (isTRUE(l10n_info()[["UTF-8"]])) {
    c(branch = "\u251c\u2500\u2500 ", last = "\u2514\u2500\u2500 ", passing = "\u2502   ", times = "\u00d7")
  } else c(branch = "|-- ", last = "`-- ", passing = "|   ", times = "x")

  # The form of `moxi info`, with what is known here. Each item is a text and the texts below it.
  tree <- function (items) {
    last  <- seq_along(items) == length(items)
    lines <- function (item, last) {
      below <- item[-1L]
      lead  <- if (last) "    " else box[["passing"]]
      c(paste0(if (last) box[["last"]] else box[["branch"]], item[[1L]]),
        if (length(below) > 0L) paste0(lead, rep(box[c("branch", "last")], c(length(below) - 1L, 1L)), below))
    }
    unlist(Map(lines, items, last), use.names = FALSE)
  }
  section <- function (title, items) if (length(items) > 0L) c("", title, tree(items))

  # the columns of the history are shown when one of them is the user's own
  own  <- !all(vapply(x$history, function (key) nzchar(key_type("history", key)), NA))
  a    <- x$attributes
  a    <- a[!(names(a) %in% c("derived_from", "file_writer", "file_written"))]
  text <- function (v) paste(gsub("[[:space:]]+", " ", as_text(v)), collapse = "; ")
  mx   <- x$matrices
  tr   <- x$trees
  hi   <- x$hierarchies
  axis <- function (r) {
    on <- c(each(tr[tr$axis == r$name, ], function (t) paste0(t$name, " <tree: ", if (t$rooted) "rooted" else "unrooted", ">")),
            each(hi[hi$axis == r$name, ], function (h) paste0(h$name, " <hierarchy: ", gsub(" > ", ", ", h$levels, fixed = TRUE), ">")))
    c(paste0(r$name, " <n = ", num(r$length), ", ", num(r$n_fields), if (r$n_fields == 1) " field>" else " fields>"), unlist(on))
  }
  matrix <- function (r) {
    paste0(r$name, " <", if (is.na(r$type)) "matrix" else r$type, ": ", num(r$n_rows), " ", r$row_axis, " ", box[["times"]], " ", num(r$n_cols), " ", r$col_axis,
           if (r$symmetric) ", symmetric", if (nrow(mx) > 1L && identical(r$name, a[["default", exact = TRUE]])) ", default", ">")
  }
  cut(c(
    paste0("<moxi>", if (!is.na(x$file)) paste0(" ", basename(x$file))),
    if (length(a) > 0L) tree(Map(function (key, v) paste0("@", key, " ", text(v)), names(a), a)),
    section("axes", each(x$axes, axis)),
    section("matrices", each(mx, matrix)),
    if (length(x$history) > 0L) c("", paste0("history <table: ", num(x$n_steps), if (x$n_steps == 1) " step>" else " steps>"), if (own) tree(as.list(x$history)))))
}

as_text <- function (v) {
  if (inherits(v, "POSIXct")) format(v, "%Y-%m-%d %H:%M:%S", tz = "UTC", usetz = TRUE) else trimws(format(as.vector(v)))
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
