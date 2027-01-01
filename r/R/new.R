#' Build a moxi object
#'
#' Puts matrices, metadata, trees and taxonomies together. This one call is
#' enough for most datasets. The `moxi_add_` functions add anything else, and
#' the parts of the result can be changed directly; [moxi-package] describes
#' them.
#'
#' @param matrices   A named list of matrices of samples by features, one per
#'                   assay, or one such matrix. Ordinary matrices, data frames
#'                   of numbers and sparse matrices of the Matrix package will
#'                   do. The row names say which samples a matrix covers; they
#'                   need not be all, nor in the same order. Each matrix gets a
#'                   feature axis with its own name (`"matrix"` and
#'                   `"feature"` for a matrix without a name).
#' @param samples    A data frame with sample metadata and the sample
#'                   identifiers as row names, or a vector of identifiers. When
#'                   it is left out, the samples are those of the matrices.
#' @param features   A data frame with feature metadata and the feature
#'                   identifiers as row names; or, when there are several
#'                   matrices, a named list of them.
#' @param trees      A tree over the features as a `"phylo"` object (see
#'                   [moxi_add_tree()]), or a named list of them. The name in the
#'                   file is `"phylogeny"`.
#' @param taxonomy   Names of the columns in `features` that hold the taxonomic
#'                   ranks, broadest first; or a named list of such vectors. The
#'                   name in the file is `"taxonomy"`.
#' @param attributes A named list of attributes for the file, such as `title`.
#' @param history    A data frame with one row per processing step, for example
#'                   with columns `time`, `tool`, `version`, `action` and
#'                   `parameters`; see *History* in [moxi-package].
#' @param subjects   A data frame with what is known of the individuals or sites
#'                   that the samples were taken from, and their identifiers as row
#'                   names, or a vector of identifiers: the axis `"subject"`.
#' @param keys       Which columns hold the subject, the time and the processing batch, such
#'                   as `c(subject = "patient", time = "date", batch = "run")`; see [moxi_keys()]. A
#'                   column of identifiers then refers to the subjects.
#'
#' @details
#' The names of the lists `features`, `trees` and `taxonomy` are the names of
#' the matrices they go with.
#'
#' @return An object of class `"moxi"`.
#' @export
#' @examples
#' counts <- matrix(
#'   c(5L, 0L, 3L, 0L, 9L, 1L), nrow = 2,
#'   dimnames = list(c("s1", "s2"), c("asv1", "asv2", "asv3")))
#' x <- moxi_new(
#'   matrices = list("16s" = counts),
#'   samples  = data.frame(age = c(31, NA), row.names = c("s1", "s2")),
#'   features = data.frame(
#'     Phylum = c("Bacillota", "Bacillota", NA),
#'     Genus  = c("Blautia", NA, NA),
#'     row.names = colnames(counts)),
#'   taxonomy   = c("Phylum", "Genus"),
#'   attributes = list(title = "An example"))
#' x
moxi_new <- function (matrices = list(), samples = NULL, features = NULL, trees = NULL, taxonomy = NULL,
                      attributes = list(), history = NULL, subjects = NULL, keys = NULL) {
  if (is.data.frame(matrices) || !is.list(matrices)) {
    matrices <- list(matrix = matrices)
    axis <- "feature"
  } else {
    check_names(names(matrices), length(matrices), "a matrix")
    axis <- names(matrices)
  }
  matrices <- Map(function (m, name) plain_matrix(m, paste0("matrix '", name, "'")), matrices, names(matrices))

  # features, trees and taxonomy: a named list, or one thing for one matrix.
  by_axis <- function (v, single, what) {
    if (is.null(v)) return(list())
    if (single(v)) {
      if (length(axis) != 1L) fail("there are ", length(axis), " matrices, so `", what, "` must be a named list")
      return(structure(list(v), names = axis))
    }
    if (is.list(v) && !is.null(names(v))) {
      if (length(axis) == 1L && identical(axis, "feature") && identical(names(v), "matrix")) names(v) <- axis
      if (all(names(v) %in% axis)) return(v)
    }
    fail("the names of the list `", what, "` must be names of matrices")
  }
  features <- by_axis(features, function (v) is.data.frame(v) || is.character(v), "features")
  trees    <- by_axis(trees, function (v) inherits(v, "phylo"), "trees")
  taxonomy <- by_axis(taxonomy, is.character, "taxonomy")

  if (is.null(samples)) {
    ids <- lapply(matrices, rownames)
    if (any(vapply(ids, is.null, NA))) fail("the rows of every matrix need sample names")
    samples <- unique(unlist(ids, use.names = FALSE))
    if (is.null(samples)) samples <- character()
  }
  x <- structure(
    list(version = "0.3", sha256 = NULL, attributes = list(), axes = list(), matrices = list(),
         trees = list(), hierarchies = list(), history = history, history_info = list()),
    class = "moxi")
  x <- moxi_add_axis(x, "sample", samples, feature = FALSE)

  for (i in seq_along(matrices)) {
    f <- features[[axis[[i]]]]
    if (is.null(f)) f <- colnames(matrices[[i]])
    if (is.null(f)) fail("matrix '", names(matrices)[[i]], "': the columns need feature names")
    x <- moxi_add_axis(x, axis[[i]], f)
    x <- moxi_add_matrix(x, names(matrices)[[i]], matrices[[i]], col_axis = axis[[i]])
  }
  for (a in names(taxonomy)) x <- moxi_add_hierarchy(x, taxonomy[[a]], axis = a)
  for (a in names(trees)) x <- moxi_add_tree(x, trees[[a]], axis = a)
  if (!is.null(subjects)) x <- moxi_add_axis(x, "subject", subjects, feature = FALSE)
  x$attributes <- as.list(attributes)
  if (!is.null(keys)) moxi_keys(x) <- keys
  link_keys(x)
}


#' Add an axis
#'
#' An axis is an ordered set of identifiers with metadata. Matrices, trees and
#' hierarchies refer to axes.
#'
#' @param x          An object of class `"moxi"`, or the name of a file to add
#'                   to; see *Adding to a file*.
#' @param name       Name of the new axis.
#' @param entries    A data frame with the metadata and the identifiers as row
#'                   names, or a character vector of identifiers.
#' @param feature    `TRUE` when the entries are features: what was measured in the
#'                   samples, such as taxa, genes or metabolites. `FALSE` for
#'                   anything else, such as the individuals or sites that samples
#'                   are taken from, ordination components, the medications of
#'                   subjects, or drugs that other tables refer to. The first axis
#'                   of an object holds the samples, and has `FALSE`.
#' @param attributes A named list of attributes of the axis, such as
#'                   `list(feature_type = "asv")`.
#' @param field_info A named list with attributes of the fields and reasons for
#'                   missing values; see *Fields* in [moxi-package].
#' @param keys       The structural keys of this axis where they differ from those
#'                   of the object, such as `c(time = "visit")`, or
#'                   `c(subject = NA)` for a table that has a column of that name
#'                   and does not mean a subject by it; see [moxi_keys()].
#' @param step       When adding to a file: what else to say about it in its history, as a list
#'                   with any of `citations`, `inputs`, `environment` and `duration`; see
#'                   *Adding to a file* in [moxi_add_matrix()].
#'
#' @return `x` with the axis added, or for a file its new hash, invisibly.
#' @inheritSection moxi_add_matrix Adding to a file
#' @seealso [moxi_ref()] for columns that refer to entries of another axis.
#' @export
#' @examples
#' x <- moxi_new(samples = c("s1", "s2"))
#' x <- moxi_add_axis(
#'   x, "metabolite",
#'   data.frame(mass = c(180.06, 90.03), row.names = c("glucose", "lactate")),
#'   attributes = list(feature_type = "metabolite"),
#'   field_info = list(mass = list(attributes = list(unit = "Da"))))
#' moxi_fields(x, "metabolite")
moxi_add_axis <- function (x, name, entries, feature = TRUE, attributes = list(),
                           field_info = list(), keys = NULL, step = NULL) {
  if (is_path(x)) return(add_to_file(moxi_add_axis, "moxi_add_axis", match.call(), parent.frame()))
  no_step(step)
  check_moxi(x)
  if (!isTRUE(feature) && !isFALSE(feature)) fail("`feature` must be TRUE or FALSE")
  check_new_name(name, x$axes, "an axis")
  if (length(x$axes) == 0L && feature) fail("the first axis holds the samples, so `feature` must be FALSE")
  if (is.character(entries) || is.factor(entries)) {
    entries <- as.character(entries)
    if (anyDuplicated(entries)) fail("axis '", name, "': the identifiers must be unique and not empty")
    entries <- structure(list(), names = character(), row.names = entries, class = "data.frame")
  }
  if (is.data.frame(entries)) entries <- as.data.frame(entries, stringsAsFactors = FALSE)
  axis_ids(entries, paste0("axis '", name, "'"))
  x$axes[[name]] <- list(feature = feature, fields = entries, field_info = field_info, attributes = as.list(attributes))
  if (!is.null(keys)) moxi_keys(x, name) <- keys
  link_keys(x)
}

check_new_name <- function (name, objects, what) {
  if (!is.character(name) || length(name) != 1L || is.na(name) || name == "") fail("the name of ", what, " must be one string")
  if (name %in% names(objects)) fail("there already is ", what, " named '", name, "'")
}


#' Add a matrix
#'
#' @param x          An object of class `"moxi"`, or the name of a file to add
#'                   to; see *Adding to a file*.
#' @param name       Name of the new matrix.
#' @param values     A matrix of numbers or logicals, a data frame of numbers, a
#'                   sparse matrix of the Matrix package or a `"dist"` object. The
#'                   row and column names must be identifiers on the two axes, in
#'                   any order; they need not be all of them. A matrix without
#'                   names must have one row (or column) per entry of the axis.
#' @param col_axis   Name of the axis that the columns refer to. The default is
#'                   the row axis for a `"dist"` object, and otherwise an axis
#'                   with the name of the matrix. If there is no such axis, one is
#'                   made from the column names, as an axis of features.
#' @param row_axis   Name of the axis that the rows refer to. The default is the
#'                   sample axis.
#' @param type       What the values are, when their R type does not say it.
#'                   `"integer"`: integers in a matrix of doubles, such as counts
#'                   in a sparse matrix. It is an error when one is not whole.
#'                   `"float32"`: numbers to be stored in 4 bytes each, which
#'                   rounds them. Without it, a matrix of integers is stored as
#'                   integers, one of doubles as float64, also when all are
#'                   whole, and one of logicals as bool.
#' @param symmetric  Store one triangle only? The default finds out.
#' @param implicit   When `values` is a sparse matrix: what the cells are that have no
#'                   entry, `"zero"` or `"missing"`; see *Sparse matrices*. The default is
#'                   what its attribute `moxi_implicit` says, or else `"zero"`.
#' @param attributes A named list of attributes, such as
#'                   `list(value_type = "count")`.
#' @param row_fields,col_fields Data frames of metadata about the rows and
#'                   columns that belong to this matrix only, such as the
#'                   sequencing run. One row per row or column, in the same order.
#' @param row_field_info,col_field_info See *Fields* in [moxi-package].
#' @param step       When adding to a file: what else to say about it in its history, as a list
#'                   with any of `citations`, `inputs`, `environment` and `duration`; see
#'                   *Adding to a file*.
#'
#' @return `x` with the matrix added, or for a file its new hash, invisibly.
#' @section Sparse matrices:
#' [moxi_write()] stores a matrix in whichever way is the smallest: dense, sparse without its
#' zeros, or sparse without its missing cells, when most of them are `NA`. That changes
#' nothing about the matrix. Read as an ordinary one, it is the same in each case, with
#' `NA` for every missing cell.
#'
#' Read with `sparse = TRUE`, a matrix has the entries of the file. **What has no entry
#' counts as zero for the Matrix package, also where it is missing.** When unknown is not
#' zero to you, look at the member `implicit` of the matrix in the object, or at the attribute
#' `moxi_implicit` of the sparse matrix: when it is `"missing"`, the known cells are those with
#' an entry, `methods::as(values, "nMatrix")`, and no entry is `NA`. Otherwise, a missing cell
#' is an entry that is `NA`. The attribute is there only when it is `"missing"`; operations on
#' a sparse matrix may drop it, and entries that are zero.
#'
#' `implicit = "missing"` says the same of a sparse matrix of your own, that the cells
#' without an entry are unknown. An entry that is zero is always a zero, and one that is `NA`
#' a missing cell.
#' @section Adding to a file:
#' With the name of a file in place of an object, the file gets the addition, and what it
#' has already is carried over without being read into R. The older file is replaced when
#' the new one is complete and has been checked, and stays as it is when anything fails.
#' Others who write the same file wait. The new file names the older one in the attribute
#' `derived_from`, and a row of its history says what was added. The entries and fields
#' that the file has stay as they are, but for a column of text or a factor that becomes a
#' reference: with [moxi_add_ref()], or the column of the subjects (see [moxi_keys()]) when
#' the axis of the subjects is added.
#'
#' That row has the time, this package and its version, the function and the name of what was
#' added. The argument `step` says more, in these columns:
#'
#' \describe{
#'   \item{`citations`}{what to cite for the step, as DOIs or full references}
#'   \item{`inputs`}{the hashes of the moxi files that went into it, as in
#'     `moxi_info(file)$sha256`. To list the older file itself, include its hash}
#'   \item{`environment`}{the platform and the versions of packages, one string, preferably JSON}
#'   \item{`duration`}{how long it took, in seconds}
#' }
#'
#' What is left out is a missing value. `character()` says that there are no citations or
#' inputs, which is something else than not to know.
#' @export
#' @examples
#' counts <- matrix(
#'   c(5L, 0L, 3L, 0L, 9L, 1L), nrow = 2,
#'   dimnames = list(c("s1", "s2"), c("asv1", "asv2", "asv3")))
#' x <- moxi_new(list(asv = counts))
#' x <- moxi_add_matrix(
#'   x, "euclidean", dist(counts),
#'   attributes = list(value_type = "distance", method = "euclidean"))
#' x
#'
#' # to a file, without reading it first
#' file <- tempfile(fileext = ".moxi")
#' moxi_write(x, file)
#' moxi_add_matrix(
#'   file, "manhattan", dist(counts, "manhattan"),
#'   step = list(citations = "10.18637/jss.v022.i07", inputs = moxi_info(file)$sha256))
#' moxi_read(file)$history$citations
#' moxi_info(file)
#' unlink(file)
moxi_add_matrix <- function (x, name, values, col_axis = NULL, row_axis = names(x$axes)[[1L]], type = NULL,
                             symmetric = NULL, attributes = list(), row_fields = NULL, col_fields = NULL,
                             row_field_info = list(), col_field_info = list(), implicit = NULL, step = NULL) {
  if (is_path(x)) return(add_to_file(moxi_add_matrix, "moxi_add_matrix", match.call(), parent.frame()))
  no_step(step)
  check_moxi(x)
  what <- paste0("matrix '", name, "'")
  check_new_name(name, x$matrices, "a matrix")
  check_axis(x, row_axis)
  if (is.null(col_axis)) col_axis <- if (inherits(values, "dist")) row_axis else name
  if (!is.null(implicit) && !is_sparse(values))
    fail(what, ": `implicit` is about cells without an entry, which only a sparse matrix has; a missing cell of another one is NA")
  implicit <- implicit_of(list(implicit = implicit, values = values), what)
  values <- plain_matrix(values, what)
  if (is_sparse(values)) {
    need_matrix()
    values <- methods::as(methods::as(values, "generalMatrix"), "CsparseMatrix")
    if (methods::is(values, "nsparseMatrix")) values <- methods::as(values, "lMatrix")
  } else attributes(values) <- list(dim = dim(values), dimnames = unname(dimnames(values)))

  if (!(col_axis %in% names(x$axes))) {
    if (is.null(colnames(values))) fail(what, ": the columns need names")
    x <- moxi_add_axis(x, col_axis, colnames(values))
  }
  ids <- list(row.names(x$axes[[row_axis]]$fields), row.names(x$axes[[col_axis]]$fields))
  if (is.null(dimnames(values))) dimnames(values) <- list(NULL, NULL)
  rows <- entry_map(rownames(values), ids[[1L]], nrow(values), paste0(what, ", rows"))
  cols <- entry_map(colnames(values), ids[[2L]], ncol(values), paste0(what, ", columns"))
  dimnames(values) <- list(if (is.null(rows)) ids[[1L]] else ids[[1L]][rows], if (is.null(cols)) ids[[2L]] else ids[[2L]][cols])

  if (!is.null(type)) {
    check_type(type, paste0(what, ": `type`"))
    cells <- if (is_sparse(values)) values@x else as.vector(values)
    cells <- tryCatch(moxi_type(cells, type), error = function (e) fail(what, ": ", conditionMessage(e)))
    attr(cells, "moxi_type") <- NULL
    if (is_sparse(values)) values@x <- cells else values[] <- cells
    if (is.integer(cells)) type <- NULL
  }

  values <- with_implicit(values, implicit)
  can <- row_axis == col_axis && identical(rows, cols) && is_symmetric(values)
  if (is.null(symmetric)) symmetric <- can && nrow(values) > 0L
  else if (isTRUE(symmetric) && !can) fail(what, ": it is not symmetric")

  # A data frame without row names describes the rows in order.
  side_table <- function (df, ids) {
    if (is.null(df)) return(NULL)
    if (!is.data.frame(df) || nrow(df) != length(ids)) fail(what, ": there must be one row of metadata per row or column")
    if (is.integer(.row_names_info(df, 0L))) row.names(df) <- ids
    else if (!identical(row.names(df), ids)) fail(what, ": the metadata of its rows or columns is in another order")
    df
  }
  x$matrices[[name]] <- list(
    row_axis = row_axis, col_axis = col_axis, values = values, type = type, symmetric = isTRUE(symmetric), implicit = if (is_sparse(values)) implicit,
    row_fields = side_table(row_fields, rownames(values)), row_field_info = row_field_info,
    col_fields = side_table(col_fields, colnames(values)), col_field_info = col_field_info,
    attributes = as.list(attributes))
  x
}


#' Add a taxonomy or other hierarchy
#'
#' A hierarchy says that some fields of an axis are the levels of a
#' classification.
#'
#' @param x          An object of class `"moxi"`, or the name of a file to add
#'                   to; see *Adding to a file*.
#' @param levels     Names of fields on the axis, from the broadest level to the
#'                   narrowest. Or a data frame with one column per level and the
#'                   identifiers as row names; its columns are then added to the
#'                   axis as fields, with empty strings turned into `NA`.
#' @param name       Name of the hierarchy.
#' @param axis       Name of the axis. It can be left out when there is only one
#'                   feature axis.
#' @param confidence Names of numeric fields on the axis with the confidence of
#'                   the assignment at each level, `NA` for a level without one.
#' @param attributes A named list of attributes, such as
#'                   `list(source = "SILVA", version = "138.1")`.
#'
#' @details
#' Levels are character or factor columns. Use `NA` where an entry is not
#' assigned, not text such as `"unclassified"`.
#' @param step       When adding to a file: what else to say about it in its history, as a list
#'                   with any of `citations`, `inputs`, `environment` and `duration`; see
#'                   *Adding to a file* in [moxi_add_matrix()].
#'
#' @return `x` with the hierarchy added, or for a file its new hash, invisibly.
#' @inheritSection moxi_add_matrix Adding to a file
#' @seealso [moxi_hierarchy()]
#' @export
#' @examples
#' x <- moxi_new(samples = "s1")
#' x <- moxi_add_axis(x, "asv", c("asv1", "asv2"))
#' x <- moxi_add_hierarchy(x, data.frame(
#'   Phylum = c("Bacillota", "Bacteroidota"), Genus = c("Blautia", NA),
#'   row.names = c("asv1", "asv2")))
#' moxi_hierarchy(x)
moxi_add_hierarchy <- function (x, levels, name = "taxonomy", axis = NULL, confidence = NULL, attributes = list(),
                                step = NULL) {
  if (is_path(x)) return(add_to_file(moxi_add_hierarchy, "moxi_add_hierarchy", match.call(), parent.frame()))
  no_step(step)
  check_moxi(x)
  axis   <- feature_axis(x, axis)
  what   <- paste0("hierarchy '", name, "'")
  taken  <- vapply(x$hierarchies, `[[`, "", "axis") == axis
  check_new_name(name, x$hierarchies[taken], paste0("a hierarchy on axis '", axis, "'"))
  fields <- x$axes[[axis]]$fields
  if (is.data.frame(levels)) {
    rows <- match(row.names(fields), row.names(levels))
    if (anyNA(rows)) fail(what, ": '", row.names(fields)[is.na(rows)][[1L]], "' has no row in the data frame")
    if (any(names(levels) %in% names(fields))) fail(what, ": the axis already has a field with the name of a level")
    for (n in names(levels)) {
      v <- levels[[n]][rows]
      if (is.factor(v)) base::levels(v)[base::levels(v) == ""] <- NA
      else if (is.character(v)) v[!is.na(v) & v == ""] <- NA
      fields[[n]] <- v
    }
    x$axes[[axis]]$fields <- fields
    levels <- names(levels)
  }
  if (!is.character(levels) || length(levels) == 0L || anyNA(levels)) fail(what, ": `levels` must name at least one field")
  if (is.null(confidence)) confidence <- rep(NA_character_, length(levels))
  confidence <- as.character(confidence)
  if (length(confidence) != length(levels)) fail(what, ": `confidence` must have one element per level")
  absent <- setdiff(c(levels, confidence), c(names(fields), NA))
  if (length(absent) > 0L) fail(what, ": axis '", axis, "' has no field '", absent[[1L]], "'")
  x$hierarchies <- append_named(x$hierarchies, name, list(
    axis = axis, levels = unname(levels), confidence = unname(confidence), attributes = as.list(attributes)))
  x
}

append_named <- function (objects, name, object) c(objects, structure(list(object), names = name))

# The axis a tree or hierarchy goes with.
feature_axis <- function (x, axis) {
  if (!is.null(axis)) return(check_axis(x, axis))
  found <- names(x$axes)[vapply(x$axes, `[[`, NA, "feature")]
  if (length(found) != 1L) fail("there are ", length(found), " feature axes; name the `axis`")
  found
}
