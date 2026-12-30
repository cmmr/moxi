#' Say which columns hold subjects, samples and times
#'
#' The *structural keys* of a file name the columns that programs need to find: whom or
#' what a row is of, and when. They hold for every table that has a column of that name,
#' so that a study says once that `subject` and `date` are such columns. A table that
#' differs has keys of its own.
#'
#' \tabular{ll}{
#'   `subject` \tab the individual or site that a row belongs to \cr
#'   `time` \tab when: of a sample, its collection; of an event, its start \cr
#'   `time_end` \tab when an event ended \cr
#'   `sample` \tab the sample that a row of another table belongs to
#' }
#'
#' @param x      An object of class `"moxi"`.
#' @param axis   Name of an axis. When it is left out, the keys are those of the file.
#' @param value  Names of columns: a character vector or a list, with names from the table
#'               above, such as `c(subject = "patient", time = "visit_date")`. All
#'               keys are replaced; `NULL` removes them.
#'
#' @details
#' A subject or a sample is a reference to an entry of another axis (see
#' [moxi_ref()]). A column of plain identifiers, text or whole numbers, becomes one when
#' the key is given, here or in [moxi_new()] or [moxi_add_axis()]. When the
#' object has no axis of role `"subject"`, one with the name `"subject"` is made of the
#' identifiers in the column. As long as that axis has nothing but identifiers, new ones are
#' added to it. Otherwise it is an error when an identifier is not there.
#'
#' Times are `Date`, `POSIXct`, numbers, or a factor, whose levels should be ordered. The two
#' columns of a start and an end must have the same type.
#'
#' The keys are the attributes `subject_key`, `time_key`, `time_end_key` and `sample_key`.
#' [moxi_write()] checks them. A table of events must have a subject or a sample.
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
#'   x, "medication", role = "event",
#'   entries = data.frame(
#'     subject = c("anna", "ben"),
#'     drug    = c("amoxicillin", "metformin"),
#'     date    = as.Date(c("2026-01-01", "2025-06-01")),
#'     end     = as.Date(c("2026-01-10", NA))),
#'   keys = c(time_end = "end"))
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
  value <- check_keys(value)
  if (is.null(axis)) {
    x$attributes <- set_keys(x$attributes, value)
  } else {
    absent <- setdiff(value, names(x$axes[[check_axis(x, axis)]]$fields))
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
#' @seealso [moxi_keys()], which makes the references to subjects and samples.
#' @export
#' @examples
#' x <- moxi_new(samples = "s1")
#' x <- moxi_add_axis(
#'   x, "drug", data.frame(class = c("antibiotic", "biguanide"), row.names = c("D1", "D2")),
#'   role = "other")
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


key_names <- c("subject", "time", "time_end", "sample")

# The name of a column that a list of attributes has for a key, or NULL.
key_value <- function (attributes, key) {
  v <- attributes[[paste0(key, "_key"), exact = TRUE]]
  if (is.character(v) && length(v) == 1L && !is.na(v)) v
}

# The same for an axis: its own, or that of the file when it has such a field.
axis_key <- function (x, axis, key) {
  a   <- x$axes[[axis]]
  own <- key_value(a$attributes, key)
  if (!is.null(own)) return(own)
  all <- key_value(x$attributes, key)
  if (!is.null(all) && all %in% names(a$fields)) all
}

check_keys <- function (keys) {
  keys <- as.list(keys)
  if (length(keys) == 0L) return(list())
  if (is.null(names(keys)) || !all(names(keys) %in% key_names) || anyDuplicated(names(keys)))
    fail("keys have the names ", paste0("'", key_names, "'", collapse = ", "), ", each once")
  if (!all(vapply(keys, function (k) is.character(k) && length(k) == 1L && !is.na(k) && k != "", NA)))
    fail("each key must be the name of one column")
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


# Turns the plain identifiers in the columns that the keys name into references.
link_keys <- function (x) {
  for (axis in names(x$axes)) {
    for (key in c("subject", "sample")) {
      name <- axis_key(x, axis, key)
      v    <- if (!is.null(name)) x$axes[[axis]]$fields[[name, exact = TRUE]]
      if (is.null(v) || is_ref(v) || is.list(v)) next
      what <- paste0("axis '", axis, "', field '", name, "', the ", key)
      ids  <- as_ids(v, what)
      if (key == "sample") {
        to <- names(x$axes)[[1L]]
      } else {
        role <- vapply(x$axes, `[[`, "", "role")
        to   <- names(x$axes)[role == "subject"]
        if (length(to) > 1L) fail(what, ": there are several axes of subjects; say which with moxi_ref()")
        if (length(to) == 0L) {
          to <- "subject"
          if (to %in% names(x$axes)) fail(what, ": add an axis with the role 'subject' first; the name 'subject' is taken by another one")
          x <- moxi_add_axis(x, to, unique(ids[!is.na(ids)]), role = "subject")
        }
        x <- more_entries(x, to, ids)
      }
      at <- match(ids, row.names(x$axes[[to]]$fields))
      if (any(is.na(at) & !is.na(ids))) fail(what, ": '", ids[is.na(at) & !is.na(ids)][[1L]], "' is not on the axis '", to, "'")
      x$axes[[axis]]$fields[[name]] <- structure(at, moxi_ref = to)
    }
  }
  x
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
    if (!is.null(v$subject)) {
      to <- attr(v$subject, "moxi_ref", exact = TRUE)
      if (is.null(to) || !identical(x$axes[[to]]$role, "subject"))
        fail(what, ", field '", at$subject, "': the subject must be a reference to an axis with the role 'subject'")
    }
    if (!is.null(v$sample) && !identical(attr(v$sample, "moxi_ref", exact = TRUE), names(x$axes)[[1L]]))
      fail(what, ", field '", at$sample, "': the sample must be a reference to the samples")
    if (!is.null(v$time_end) && is.null(v$time)) fail(what, ": it has the key 'time_end' and no field for 'time'")
    for (key in c("time", "time_end")) {
      if (is.null(v[[key]]) || is_time(v[[key]]) || (key == "time_end" && all(is.na(v[[key]])))) next
      fail(what, ", field '", at[[key]], "': times are Date, POSIXct, numbers or a factor, and this is ",
           if (is_ref(v[[key]])) "a reference" else class(v[[key]])[[1L]])
    }
    if (identical(a$role, "event") && is.null(v$subject) && is.null(v$sample))
      fail(what, ": events must belong to a subject or a sample; name the field with moxi_keys()")
  }
}

is_time <- function (v) {
  if (is_ref(v)) FALSE else inherits(v, c("Date", "POSIXct", "POSIXlt", "factor")) || (is.numeric(v) && !is.object(v))
}

# A start and an end have one type in the file (spec 15.1), also where one alone would be
# stored in fewer bytes. Returns the fields, with the type to store as the attribute
# `moxi_store`.
pair_times <- function (x, axis) {
  fields <- x$axes[[axis]]$fields
  from   <- axis_key(x, axis, "time")
  to     <- axis_key(x, axis, "time_end")
  if (is.null(from) || is.null(to) || from == to) return(fields)
  a <- fields[[from]]
  b <- fields[[to]]
  if (is.logical(b) && all(is.na(b))) b <- a[rep(NA_integer_, length(b))]
  if (is.numeric(a) && is.numeric(b) && !is.object(a) && !is.object(b)) {
    kind <- function (v) if (is.integer(v)) "integer" else if (is.null(attr(v, "moxi_type"))) "float64" else attr(v, "moxi_type")
    if (kind(a) == "integer" && kind(b) == "integer") {
      code <- .Call(C_moxi_r_stored_type, c(as.double(a), as.double(b)), store_codes[["integer"]])
      if (!is.na(code)) attr(a, "moxi_store") <- attr(b, "moxi_store") <- code
    } else if (kind(a) != kind(b)) {
      a <- as.double(a)
      b <- as.double(b)
    }
  }
  fields[[from]] <- a
  fields[[to]]   <- b
  fields
}
