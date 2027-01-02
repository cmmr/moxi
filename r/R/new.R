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
#'                   need not be all, nor in the same order. The features of the
#'                   matrix `x` are the axis `x_cols`. A matrix without a name is
#'                   called `"matrix"`, and its features `"features"`.
#' @param samples    A data frame with sample metadata and the sample
#'                   identifiers as row names, or a vector of identifiers. When
#'                   it is left out, the samples are those of the matrices.
#' @param features   A data frame with feature metadata and the feature
#'                   identifiers as row names; or, when there are several
#'                   matrices, a named list of them.
#' @param trees      A tree over the features as a `"phylo"` object (see
#'                   [moxi_add_tree()]), or a named list of them. In the object they are
#'                   called `"tree1"`, `"tree2"` and so on; [moxi_add_tree()] takes a name.
#' @param taxonomy   Names of the columns in `features` that hold the taxonomic
#'                   ranks, broadest first; or a named list of such vectors. In the
#'                   object they are called `"hierarchy1"`, `"hierarchy2"` and so on.
#' @param attributes A named list of attributes for the file, such as `title`.
#' @param history    A data frame with one row per processing step, for example
#'                   with columns `time`, `tool`, `version`, `action` and
#'                   `parameters`; see *History* in [moxi-package].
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
                      attributes = list(), history = NULL) {
  if (is.data.frame(matrices) || !is.list(matrices)) {
    matrices <- list(matrix = matrices)
    axis <- "features"
  } else {
    check_names(names(matrices), length(matrices), "a matrix")
    axis <- paste0(names(matrices), rep("_cols", length(matrices)))
  }
  matrices <- Map(function (m, name) plain_matrix(m, paste0("matrix '", name, "'")), matrices, names(matrices))

  # features, trees and taxonomy: a named list, or one thing for one matrix.
  by_axis <- function (v, single, what) {
    if (is.null(v)) return(list())
    if (single(v)) {
      if (length(axis) != 1L) fail("there are ", length(axis), " matrices, so `", what, "` must be a named list")
      return(structure(list(v), names = axis))
    }
    if (is.list(v) && !is.null(names(v)) && all(names(v) %in% names(matrices)))
      return(structure(v, names = axis[match(names(v), names(matrices))]))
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
  x <- moxi_add_axis(x, "samples", samples, feature = FALSE)

  for (i in seq_along(matrices)) {
    f <- features[[axis[[i]]]]
    if (is.null(f)) f <- colnames(matrices[[i]])
    if (is.null(f)) fail("matrix '", names(matrices)[[i]], "': the columns need feature names")
    x <- moxi_add_axis(x, axis[[i]], f, feature = TRUE)
    x <- moxi_add_matrix(x, names(matrices)[[i]], matrices[[i]], col_axis = axis[[i]], row_axis = "samples")
  }
  for (a in names(taxonomy)) x <- moxi_add_hierarchy(x, taxonomy[[a]], axis = a)
  for (a in names(trees)) x <- moxi_add_tree(x, trees[[a]], axis = a)
  x$attributes <- as.list(attributes)
  x
}


#' Add an axis
#'
#' An axis is an ordered set of identifiers with metadata. Matrices, trees and
#' hierarchies refer to axes.
#'
#' @param x          An object of class `"moxi"`, or the name of a file to add
#'                   to; see *Adding to a file*.
#' @param name       Name of the new axis. The first axis of an object is called `"samples"`.
#'                   That is the one name that moxi reserves: `"sample"`, `"samples"` and other
#'                   letter cases mean the samples wherever a function takes the name of an axis.
#'                   Axes, matrices, trees and hierarchies need names that differ from each other, and
#'                   the case of the letters A to Z does not count; see *Names* in [moxi-package].
#' @param entries    A data frame with the metadata and the identifiers as row
#'                   names, or a character vector of identifiers.
#' @param feature    `TRUE` when the entries are features: what was measured in the
#'                   samples, such as taxa, genes or metabolites. `FALSE` for
#'                   anything else, such as the individuals or sites that samples
#'                   are taken from, ordination components, the medications of
#'                   subjects, or drugs that other tables refer to. When it is left out,
#'                   the entries are not features until [moxi_add_matrix()] adds a matrix of
#'                   samples by this axis to the object. The first axis of an object holds the
#'                   samples, and has `FALSE`.
#' @param attributes A named list of attributes of the axis, such as
#'                   `list(feature_type = "asv")`.
#' @param field_info A named list with attributes of the fields and reasons for
#'                   missing values; see *Fields* in [moxi-package].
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
#'   x, "metabolites",
#'   data.frame(mass = c(180.06, 90.03), row.names = c("glucose", "lactate")),
#'   feature = TRUE,
#'   attributes = list(feature_type = "metabolite"),
#'   field_info = list(mass = list(attributes = list(unit = "Da"))))
#' moxi_fields(x, "metabolites")
moxi_add_axis <- function (x, name, entries, feature = NULL, attributes = list(),
                           field_info = list(), step = NULL) {
  if (is_path(x)) return(add_to_file(moxi_add_axis, "moxi_add_axis", match.call(), parent.frame()))
  no_step(step)
  check_moxi(x)
  if (!is.null(feature)) check_flag(feature, "feature")
  feature <- if (is.null(feature)) NA else feature # NA: nobody has said, and a matrix can
  name <- axis_name(name)
  check_new_name(x, name, "an axis")
  if (length(x$axes) == 0L && name != "samples") fail("the first axis holds the samples, so its name is 'samples' and not '", name, "'")
  if (length(x$axes) == 0L) {
    if (isTRUE(feature)) fail("the first axis holds the samples, so `feature` must be FALSE")
    feature <- FALSE
  }
  if (is.character(entries) || is.factor(entries)) {
    entries <- as.character(entries)
    if (anyDuplicated(entries)) fail("axis '", name, "': the identifiers must be unique and not empty")
    entries <- structure(list(), names = character(), row.names = entries, class = "data.frame")
  }
  if (is.data.frame(entries)) entries <- as.data.frame(entries, stringsAsFactors = FALSE)
  axis_ids(entries, paste0("axis '", name, "'"))
  x$axes[[name]] <- list(feature = feature, fields = entries, field_info = field_info, attributes = as.list(attributes))
  x
}

# A name as it is compared with others: without the case of ASCII letters, whatever the locale is.
fold <- function (name) chartr("ABCDEFGHIJKLMNOPQRSTUVWXYZ", "abcdefghijklmnopqrstuvwxyz", name)

# The names of all objects, which are one set, by what has them.
object_names <- function (x) {
  kinds <- c(axes = "an axis", matrices = "a matrix", trees = "a tree", hierarchies = "a hierarchy")
  out   <- lapply(names(kinds), function (k) as.character(names(x[[k]])))
  structure(unlist(out), names = rep(kinds, lengths(out)))
}

# Refuses a name that something has, or that stands for the sides of a matrix. `matrix` is the name of
# one that is being added with this object.
check_new_name <- function (x, name, what, matrix = NULL) {
  if (!is.character(name) || length(name) != 1L || is.na(name) || name == "") fail("the name of ", what, " must be one string")
  taken <- c(object_names(x), if (!is.null(matrix)) c("a matrix" = matrix))
  if (what != "an axis" && identical(axis_name(name), "samples"))
    fail("'", name, "' means the axis of the samples, so ", what, " cannot be called so")
  at <- match(fold(name), fold(taken))
  if (!is.na(at))
    fail("there already is ", names(taken)[[at]], " named '", taken[[at]], "'", if (taken[[at]] != name) "; letter case does not tell two names apart")
  ends <- c("_attached_rows", "_attached_cols")
  if (any(paste0(rep(fold(taken[names(taken) == "a matrix"]), each = 2L), ends) == fold(name)) ||
      (what == "a matrix" && any(paste0(fold(name), ends) %in% fold(taken))))
    fail(what, " cannot be called '", name, "': a name that ends in '_attached_rows' or '_attached_cols' stands for the fields of one side of a matrix")
}

# The first of word1, word2, ... that nothing is called.
free_name <- function (x, word) {
  taken <- fold(object_names(x))
  i <- 1L
  while (paste0(word, i) %in% taken) i <- i + 1L
  paste0(word, i)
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
#' @param col_axis,row_axis Names of the axes that the columns and the rows refer to. When
#'                   they are left out, the row and column names say it; see *Axes of a matrix*.
#'                   A `col_axis` that `x` does not have is made from the column names.
#' @param feature    Are the entries of the other axis features, when the samples are on one
#'                   side? The default is yes, unless [moxi_add_axis()] said otherwise. An
#'                   ordination needs `FALSE`: its components are not features.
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
#' @section Axes of a matrix:
#' The row names are looked for on the axes of `x`. Rows that are all on an axis are that
#' axis, also when they are only some of it. The samples go before any other axis, and
#' without row names, the rows are the samples. The columns are found in the same way. Columns
#' that are on no axis make a new one: for the matrix `x`, it is called `x_cols`. When only some of
#' them are on an axis, that is an error, because it is more often a mistake than a new axis; `col_axis` with a
#' new name makes one.
#'
#' A matrix with the samples in its columns and something else in its rows is turned, so that its
#' rows are the samples. A new axis of its rows is then called `x_rows`. When all names on both sides are samples, as for distances, the
#' matrix is over the samples twice, and both sides must have the same ones.
#'
#' The columns of a matrix over the samples become features, and so do those of a matrix over an
#' axis that refers to the samples, such as the runs of an instrument.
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
#' that the file has stay as they are, but for a column of text or a factor that
#' [moxi_add_ref()] turns into a reference.
#'
#' That row has the time, this package and its version, the function and the name of what was
#' added. The argument `step` says more, in these columns:
#'
#' \describe{
#'   \item{`citations`}{what to cite for the step, as DOIs or full references}
#'   \item{`inputs`}{the hashes of other moxi files that went into it, as in
#'     `moxi_info(file)$sha256`. That of the older file is always there, before these}
#'   \item{`environment`}{the platform and the versions of packages, one string, preferably JSON}
#'   \item{`duration`}{how long it took, in seconds}
#' }
#'
#' What is left out is a missing value. `character()` says that there are no citations,
#' which is something else than not to know.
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
#'   step = list(citations = "10.18637/jss.v022.i07"))
#' moxi_read(file)$history[c("citations", "inputs")]
#' moxi_info(file)
#' unlink(file)
moxi_add_matrix <- function (x, name, values, col_axis = NULL, row_axis = NULL, type = NULL,
                             symmetric = NULL, attributes = list(), row_fields = NULL, col_fields = NULL,
                             row_field_info = list(), col_field_info = list(), implicit = NULL, feature = NULL, step = NULL) {
  if (is_path(x)) return(add_to_file(moxi_add_matrix, "moxi_add_matrix", match.call(), parent.frame()))
  no_step(step)
  check_moxi(x)
  what <- paste0("matrix '", name, "'")
  check_new_name(x, name, "a matrix")
  if (!is.null(feature)) check_flag(feature, "feature")
  if (!is.null(implicit) && !is_sparse(values))
    fail(what, ": `implicit` is about cells without an entry, which only a sparse matrix has; a missing cell of another one is NA")
  implicit <- implicit_of(list(implicit = implicit, values = values), what)
  values <- plain_matrix(values, what)
  if (is_sparse(values)) {
    need_matrix()
    values <- methods::as(methods::as(values, "generalMatrix"), "CsparseMatrix")
    if (methods::is(values, "nsparseMatrix")) values <- methods::as(values, "lMatrix")
  } else attributes(values) <- list(dim = dim(values), dimnames = unname(dimnames(values)))

  found <- find_axes(x, name, what, dimnames(values), row_axis, col_axis)
  if (found$turn) {
    values <- if (is_sparse(values)) methods::as(Matrix::t(values), "CsparseMatrix") else t(values)
    side <- row_fields; row_fields <- col_fields; col_fields <- side
    side <- row_field_info; row_field_info <- col_field_info; col_field_info <- side
  }
  row_axis <- found$rows
  col_axis <- found$cols
  if (!(col_axis %in% names(x$axes))) {
    if (is.null(colnames(values))) fail(what, ": the columns need names")
    check_new_name(x, col_axis, "an axis", name)
    x <- moxi_add_axis(x, col_axis, colnames(values))
  }
  x <- decide_feature(x, what, row_axis, col_axis, feature)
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
#' @param name       Name of the hierarchy. When it is left out, it is `"hierarchy1"`,
#'                   `"hierarchy2"` and so on: the first that nothing in `x` is called.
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
#' x <- moxi_add_axis(x, "asvs", c("asv1", "asv2"), feature = TRUE)
#' x <- moxi_add_hierarchy(x, data.frame(
#'   Phylum = c("Bacillota", "Bacteroidota"), Genus = c("Blautia", NA),
#'   row.names = c("asv1", "asv2")))
#' moxi_hierarchy(x)
moxi_add_hierarchy <- function (x, levels, name = NULL, axis = NULL, confidence = NULL, attributes = list(),
                                step = NULL) {
  if (is_path(x)) return(add_to_file(moxi_add_hierarchy, "moxi_add_hierarchy", match.call(), parent.frame()))
  no_step(step)
  check_moxi(x)
  axis   <- feature_axis(x, axis)
  if (is.null(name)) name <- free_name(x, "hierarchy")
  what   <- paste0("hierarchy '", name, "'")
  check_new_name(x, name, "a hierarchy")
  fields <- x$axes[[axis]]$fields
  if (is.data.frame(levels)) {
    rows <- match(row.names(fields), row.names(levels))
    if (anyNA(rows)) fail(what, ": '", row.names(fields)[is.na(rows)][[1L]], "' has no row in the data frame")
    if (any(fold(names(levels)) %in% fold(names(fields)))) fail(what, ": the axis already has a field with the name of a level")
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

# The axis that has all of these identifiers: the samples before any other. NULL when none has; it
# is an error when several have.
match_axis <- function (x, ids, what, argument) {
  if (length(ids) == 0L) return(NULL)
  known <- vapply(x$axes, function (a) sum(ids %in% row.names(a$fields)), 0L)
  all   <- names(x$axes)[known == length(ids)]
  if ("samples" %in% all) return("samples")
  if (length(all) > 1L) fail(what, " are on several axes, ", paste0("'", all, "'", collapse = ", "), "; say which with `", argument, "`")
  if (length(all) == 1L) return(all)
  NULL
}

# An axis that has some of the identifiers, but not all, makes for an error.
no_strangers <- function (x, ids, what, argument) {
  for (axis in names(x$axes)) {
    there <- ids %in% row.names(x$axes[[axis]]$fields)
    if (any(there)) fail(what, ": '", ids[!there][[1L]], "' is not on the axis '", axis, "', and others are; for a new axis, give its name with `", argument, "`")
  }
}

# What the rows and the columns of a matrix are, from the arguments and the names of both.
# `turn` says that the samples are in the columns.
find_axes <- function (x, name, what, ids, row_axis, col_axis) {
  rows <- if (!is.null(row_axis)) check_axis(x, row_axis) else match_axis(x, ids[[1L]], paste0(what, ": the rows"), "row_axis")
  cols <- if (!is.null(col_axis)) axis_name(col_axis)     else match_axis(x, ids[[2L]], paste0(what, ": the columns"), "col_axis")
  if (is.null(row_axis) && is.null(col_axis) && is.null(rows) && identical(cols, "samples")) {
    no_strangers(x, ids[[1L]], paste0(what, ", rows"), "col_axis")
    return(list(rows = "samples", cols = paste0(name, "_rows"), turn = TRUE))
  }
  if (is.null(row_axis) && is.null(col_axis) && identical(cols, "samples") && !identical(rows, "samples"))
    return(list(rows = "samples", cols = rows, turn = TRUE))
  if (is.null(rows)) rows <- "samples" # which then says which row is not one
  if (is.null(cols)) {
    cols <- paste0(name, "_cols")
    if (!(cols %in% names(x$axes))) no_strangers(x, ids[[2L]], paste0(what, ", columns"), "col_axis")
  }
  if (is.null(col_axis) && rows == cols && !setequal(ids[[1L]], ids[[2L]]))
    fail(what, ": the rows and the columns are both on the axis '", rows, "', but are not the same entries; say what they are with `row_axis` and `col_axis`")
  list(rows = rows, cols = cols, turn = FALSE)
}

# The axis beside the samples, or beside an axis that refers to them, is one of features, unless
# somebody has said that it is not.
decide_feature <- function (x, what, rows, cols, feature) {
  other <- if (cols == "samples") rows else cols
  if (other == "samples") {
    if (!is.null(feature)) fail(what, ": both sides are the samples, so `feature` says nothing")
    return(x)
  }
  said <- x$axes[[other]]$feature
  if (!is.na(said)) {
    if (!is.null(feature) && feature != said) fail(what, ": the axis '", other, "' has `feature = ", said, "` already")
    return(x)
  }
  if (is.null(feature)) {
    beside  <- if (cols == "samples") cols else rows
    refers  <- vapply(x$axes[[beside]]$fields, function (v) identical(axis_name(attr(v, "moxi_ref", exact = TRUE)), "samples"), NA)
    feature <- if (beside == "samples" || any(refers)) TRUE else NA
  }
  x$axes[[other]]$feature <- feature
  x
}

append_named <- function (objects, name, object) c(objects, structure(list(object), names = name))

# The axis a tree or hierarchy goes with.
feature_axis <- function (x, axis) {
  if (!is.null(axis)) return(check_axis(x, axis))
  found <- names(x$axes)[vapply(x$axes, function (a) isTRUE(a$feature), NA)]
  if (length(found) != 1L) fail("there are ", length(found), " feature axes; name the `axis`")
  found
}
