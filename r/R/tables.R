#' Say which columns hold subjects, times and batches
#'
#' The *structural keys* of a file name the columns that programs need to find: whom or
#' what a row is of, when, and in which batch it was processed. They hold for every table that has a column of that name,
#' so that a study says once that `subject` and `date` are such columns. A table that
#' differs has keys of its own.
#'
#' \tabular{ll}{
#'   `subject` \tab the individual or site that a row belongs to \cr
#'   `time` \tab when: of a sample, its collection \cr
#'   `batch` \tab the processing batch: the sequencing run, the extraction plate
#' }
#'
#' @param x      An object of class `"moxi"`.
#' @param axis   Name of an axis. When it is left out, the keys are those of the file.
#' @param value  Names of columns: a character vector or a list, with names from the table
#'               above, such as `c(subject = "patient", time = "visit_date")`. All
#'               keys are replaced; `NULL` removes them. For an axis, `NA` in place of a
#'               name says that the axis has no such key; see *Details*.
#'
#' @details
#' A subject is a reference to an entry of another axis (see [moxi_ref()]). A column of plain
#' identifiers, text or whole numbers, becomes one when the key is given, here or in
#' [moxi_new()] or [moxi_add_axis()]. It refers to the axis that the subjects of
#' another table are on, or to the one with the name `"subject"`. Without either, an axis
#' `"subject"` is made of the identifiers in the column. As long as that axis
#' has nothing but identifiers, new ones are added to it. Otherwise it is an error when an
#' identifier is not there.
#'
#' A key of the file also reaches a table whose column of that name is something else, such as
#' a `subject` that is a part of the body. `moxi_keys(x, axis) <- c(subject = NA)` says that the
#' axis has no such key; so does `keys = c(subject = NA)` of [moxi_add_axis()]. The column then
#' stays as it is.
#'
#' Times are `Date`, `POSIXct`, numbers, or a factor, whose levels should be ordered.
#' Batches are text or a factor, or refer to a table of batches ([moxi_ref()]).
#' Whole numbers become text, since a batch is a name.
#'
#' The keys are the attributes `subject_key`, `time_key` and `batch_key`. [moxi_write()] checks them.
#'
#' @return `moxi_keys(x)` returns the keys of the file, and `moxi_keys(x, axis)` those that
#'   hold for the axis, its own or those of the file: a named character vector of names of
#'   columns.
#' @export
#' @examples
#' x <- moxi_new(
#'   samples = data.frame(
#'     subject   = c("anna", "anna", "ben"),
#'     date      = as.Date("2026-01-05") + c(0, 30, 1),
#'     row.names = c("s1", "s2", "s3")),
#'   keys = c(subject = "subject", time = "date"))
#' x <- moxi_add_axis(
#'   x, "medication", feature = FALSE,
#'   entries = data.frame(
#'     subject   = c("anna", "ben"),
#'     drug      = c("amoxicillin", "metformin"),
#'     date      = as.Date(c("2026-01-01", "2025-06-01")),
#'     row.names = c("M1", "M2")))
#' moxi_keys(x)
#' moxi_keys(x, "medication")
#' moxi_fields(x, "medication")
moxi_keys <- function (x, axis = NULL) {
  check_moxi(x)
  if (is.null(axis)) out <- lapply(key_names, function (k) key_value(x$attributes, k))
  else out <- lapply(key_names, function (k) axis_key(x, check_axis(x, axis), k))
  names(out) <- key_names
  out <- unlist(out)
  if (is.null(out)) structure(character(), names = character()) else out
}

#' @rdname moxi_keys
#' @export
`moxi_keys<-` <- function (x, axis = NULL, value) {
  check_moxi(x)
  value <- check_keys(value, !is.null(axis))
  if (is.null(axis)) {
    x$attributes <- set_keys(x$attributes, value)
  } else {
    absent <- setdiff(value, c(NA_character_, names(x$axes[[check_axis(x, axis)]]$fields)))
    if (length(absent) > 0L) fail("axis '", axis, "' has no field '", absent[[1L]], "'")
    x$axes[[axis]]$attributes <- set_keys(x$axes[[axis]]$attributes, value)
  }
  link_keys(x)
}


#' Refer to the entries of an axis
#'
#' Makes a column that names entries of another table, such as the drug of a
#' medication or the feature that a test is about.
#'
#' @param x      The identifiers of entries, as text, a factor or whole numbers, `NA` for
#'               none. Or a list of such vectors, for a column of lists.
#' @param axis   Name of the axis that has these entries.
#'
#' @return The identifiers, with the attribute `moxi_ref`. [moxi_write()] looks them up on
#'   the axis, and it is an error when one is not there. What [moxi_read()] returns has
#'   their numbers instead, which mean the same; [moxi_fields()] shows identifiers.
#'
#' R drops the attribute when a vector is subset.
#' @seealso [moxi_keys()], which makes the references to subjects, and [moxi_add_ref()] for
#'   a column that a table has already, also in a file.
#' @export
#' @examples
#' x <- moxi_new(samples = "s1")
#' x <- moxi_add_axis(
#'   x, "drug", data.frame(class = c("antibiotic", "biguanide"), row.names = c("D1", "D2")),
#'   feature = FALSE)
#' x$axes$sample$fields$given <- moxi_ref("D2", "drug")
#' moxi_fields(x)
moxi_ref <- function (x, axis) {
  if (!is.character(axis) || length(axis) != 1L || is.na(axis)) fail("`axis` must be the name of one axis")
  if (is.list(x) && !is.object(x)) {
    x[] <- lapply(x, function (e) if (is.null(e)) e else moxi_ref(e, axis))
    return(x)
  }
  structure(as_ids(x, "a reference"), moxi_ref = axis)
}


key_names <- c("subject", "time", "batch")

# The name of a column that a list of attributes has for a key, or NULL.
key_value <- function (attributes, key) {
  v <- attributes[[paste0(key, "_key"), exact = TRUE]]
  if (is.character(v) && length(v) == 1L && !is.na(v)) v
}

# The same for an axis: its own, or that of the file when it has such a field. Its own that is
# NA says that it has none.
axis_key <- function (x, axis, key) {
  a   <- x$axes[[axis]]
  own <- key_value(a$attributes, key)
  if (!is.null(own)) return(own)
  if (is_no_key(a$attributes[[paste0(key, "_key"), exact = TRUE]])) return(NULL)
  all <- key_value(x$attributes, key)
  if (!is.null(all) && all %in% names(a$fields)) all
}

is_no_key <- function (v) is.atomic(v) && !is.object(v) && length(v) == 1L && is.na(v)

check_keys <- function (keys, of_axis) {
  keys <- as.list(keys)
  if (of_axis) keys[vapply(keys, is_no_key, NA)] <- NA_character_
  if (length(keys) == 0L) return(list())
  if (is.null(names(keys)) || !all(names(keys) %in% key_names) || anyDuplicated(names(keys)))
    fail("keys have the names ", paste0("'", key_names, "'", collapse = ", "), ", each once")
  if (!all(vapply(keys, function (k) is.character(k) && length(k) == 1L && (if (is.na(k)) of_axis else k != ""), NA)))
    fail("each key must be the name of one column", if (of_axis) ", or NA for none")
  lapply(keys, as.vector)
}

set_keys <- function (attributes, keys) {
  attributes <- as.list(attributes)
  attributes[paste0(key_names, "_key")] <- NULL
  if (length(keys) > 0L) attributes[paste0(names(keys), "_key")] <- unname(keys)
  attributes
}

# Identifiers as text. as.character() would write 100000 as 1e+05.
as_ids <- function (x, what) {
  if (is.factor(x)) x <- as.character(x)
  if (is.character(x) && !is.object(x)) return(as.vector(x))
  if (all(is.na(x)) && !is.object(x)) return(rep(NA_character_, length(x)))
  if (!is.numeric(x) || is.object(x) || any(x != floor(x), na.rm = TRUE) || any(is.infinite(x)))
    fail(what, ": identifiers must be text or whole numbers")
  out <- sprintf("%.0f", as.double(x))
  out[is.na(x)] <- NA
  out
}

is_ref <- function (x) !is.null(attr(x, "moxi_ref", exact = TRUE))


# Does a step that adds to a file add the axis of the subjects, or make it of the identifiers in
# a new column? Otherwise a column of subjects that the file has as text stays as it is. The
# attribute `in_file` of `x` has the names of the axes that the file has.
subjects_are_new <- function (x) {
  there <- attr(x, "in_file")
  to    <- subject_axes(x)
  if (length(to) > 0L) return(!all(to %in% there))
  any(vapply(setdiff(names(x$axes), there), function (axis) !is.null(axis_key(x, axis, "subject")), NA))
}

# Turns the plain identifiers in the columns that the keys name into references, and the
# numbers of batches into text.
link_keys <- function (x) {
  for (axis in names(x$axes)) {
    name <- axis_key(x, axis, "batch")
    v    <- if (!is.null(name)) x$axes[[axis]]$fields[[name, exact = TRUE]]
    if (is.numeric(v) && !is.object(v) && !is_ref(v)) x$axes[[axis]]$fields[[name]] <- as_ids(v, paste0("axis '", axis, "', field '", name, "', the batch"))
  }
  for (axis in names(x$axes)) {
    name <- axis_key(x, axis, "subject")
    v    <- if (!is.null(name)) x$axes[[axis]]$fields[[name, exact = TRUE]]
    if (is.null(v) || is_ref(v) || is.list(v)) next
    if (axis %in% attr(x, "in_file") && !subjects_are_new(x)) next
    what <- paste0("axis '", axis, "', field '", name, "', the subject")
    ids  <- as_ids(v, what)
    to   <- subject_axes(x)
    if (length(to) > 1L) fail(what, ": there are several axes of subjects; say which with moxi_ref()")
    if (length(to) == 0L) {
      to <- "subject"
      if (to %in% names(x$axes)) fail(what, ": the axis 'subject' is that of the samples or of features; refer to another one with moxi_ref()")
      x <- moxi_add_axis(x, to, unique(ids[!is.na(ids)]), feature = FALSE)
    }
    x  <- more_entries(x, to, ids)
    at <- match(ids, row.names(x$axes[[to]]$fields))
    if (any(is.na(at) & !is.na(ids))) fail(what, ": '", ids[is.na(at) & !is.na(ids)][[1L]], "' is not on the axis '", to, "'")
    x$axes[[axis]]$fields[[name]] <- structure(at, moxi_ref = to)
  }
  x
}

# The axes that subjects are on: those that the columns named by the keys refer to, and the one
# called "subject", unless it is that of the samples or of features.
subject_axes <- function (x) {
  to <- lapply(names(x$axes), function (axis) {
    name <- axis_key(x, axis, "subject")
    if (!is.null(name)) attr(x$axes[[axis]]$fields[[name, exact = TRUE]], "moxi_ref", exact = TRUE)
  })
  named <- if ("subject" %in% names(x$axes)[-1L] && !isTRUE(x$axes[["subject"]]$feature)) "subject"
  unique(c(intersect(unlist(to), names(x$axes)), named))
}

# Adds identifiers to an axis that has nothing else, and that nothing covers.
more_entries <- function (x, axis, ids) {
  a    <- x$axes[[axis]]
  new  <- setdiff(ids, c(row.names(a$fields), NA, ""))
  over <- c(unlist(lapply(x$matrices, `[`, c("row_axis", "col_axis"))), vapply(x$trees, `[[`, "", "axis"))
  if (length(new) == 0L || length(a$fields) > 0L || axis %in% over) return(x)
  x$axes[[axis]]$fields <- structure(list(), names = character(), row.names = c(row.names(a$fields), new), class = "data.frame")
  x
}


# ---- writing

# Checks what the keys name, in the words of R; the library checks it again.
check_axis_keys <- function (x) {
  fields <- lapply(x$axes, function (a) names(a$fields))
  for (key in key_names) {
    name <- key_value(x$attributes, key)
    if (!is.null(name) && !(name %in% unlist(fields)))
      fail("the key '", key, "' is '", name, "', and no axis has a field of that name")
  }
  for (axis in names(x$axes)) {
    a    <- x$axes[[axis]]
    what <- paste0("axis '", axis, "'")
    at   <- lapply(structure(key_names, names = key_names), function (k) axis_key(x, axis, k))
    v    <- lapply(at, function (name) if (!is.null(name)) a$fields[[name, exact = TRUE]])
    for (key in key_names)
      if (!is.null(at[[key]]) && is.null(v[[key]])) fail(what, ": its key '", key, "' is '", at[[key]], "', and it has no field of that name")
    if (!is.null(v$subject) && !is_batch(x, v$subject))
      fail(what, ", field '", at$subject, "': subjects are text, a factor or references to an axis, and this is ",
           if (is_ref(v$subject)) "a reference to none" else class(v$subject)[[1L]])
    if (!is.null(v$time) && !is_time(v$time))
      fail(what, ", field '", at$time, "': times are Date, POSIXct, numbers or a factor, and this is ",
           if (is_ref(v$time)) "a reference" else class(v$time)[[1L]])
    if (!is.null(v$batch) && !is_batch(x, v$batch))
      fail(what, ", field '", at$batch, "': batches are text, a factor or references to an axis, and this is ",
           if (is_ref(v$batch)) "a reference to none" else class(v$batch)[[1L]])
  }
}

is_batch <- function (x, v) {
  to <- attr(v, "moxi_ref", exact = TRUE)
  if (!is.null(to)) to %in% names(x$axes) else is.factor(v) || (is.character(v) && (!is.object(v) || inherits(v, "AsIs")))
}

is_time <- function (v) {
  if (is_ref(v)) FALSE else inherits(v, c("Date", "POSIXct", "POSIXlt", "factor")) || (is.numeric(v) && !is.object(v))
}
