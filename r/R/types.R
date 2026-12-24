# Codes of the format (spec 7.2, 7.4, 8.1, 9.2).
type_codes <- c(
  bool = 1L, int8 = 2L, int16 = 3L, int32 = 4L, int64 = 5L, uint8 = 6L, uint16 = 7L,
  uint32 = 8L, uint64 = 9L, float32 = 10L, float64 = 11L, string = 12L, list = 13L)
logical_codes <- c(none = 0L, enum = 1L, date = 2L, datetime = 3L, ref = 4L)
role_codes    <- c(sample = 1L, feature = 2L, other = 3L)
owner_codes   <- c(
  file = 0L, axis = 1L, field = 2L, matrix = 3L, tree = 4L, hierarchy = 5L,
  matrix_rows = 6L, matrix_cols = 7L, history = 8L)


fail <- function(...) stop(paste0(...), call. = FALSE)


#' Say what kind of numbers a vector holds
#'
#' The writer stores an integer vector as integers and a double vector as
#' float64, whatever the values are (see *Types* in [moxi-package]). Use this
#' function where the R type does not say what is meant: for integers that are
#' in a double vector, and for numbers with the precision of float32.
#'
#' @param x      A numeric vector: a column of metadata or the value of an
#'               attribute. Or a list of such vectors. For the cells of a matrix,
#'               use the `type` argument of [moxi_add_matrix()].
#' @param type   `"integer"`: the values are integers, though they are stored as
#'               doubles, for example because they are larger than an R integer
#'               can be. `"float32"`: store the values in 4 bytes each.
#'
#' @return `x` with the attribute `moxi_type`. With `"float32"` the values are
#'   rounded to float32 precision, which is what a reader of the file will see.
#'   With `"integer"` it is an error when a value is not whole. An integer vector
#'   stays as it is then.
#'
#' R drops the attribute when a vector is subset.
#' @export
#' @examples
#' moxi_type(c(3e9, 5), "integer")
#' moxi_type(c(0.1, 0.2), "float32")
moxi_type <- function (x, type) {
  check_type(type, "`type`")
  if (is.list(x) && !is.object(x)) {
    x[] <- lapply(x, function (e) if (is.null(e)) e else structure(moxi_type(e, type), moxi_type = NULL))
  } else {
    if (is.object(x) || !is.numeric(x)) fail("only numbers can have a type")
    if (type == "integer") {
      if (is.integer(x)) return(x)
      if (number_type(x, type) == "float64") fail("the values are not all integers, or no integer type holds them all")
    } else {
      if (is.integer(x)) x[] <- as.double(x)
      x <- .Call(C_moxi_r_as_float32, x)
    }
  }
  attr(x, "moxi_type") <- type
  x
}

check_type <- function (type, what) {
  if (!(identical(type, "integer") || identical(type, "float32"))) fail(what, " must be \"integer\" or \"float32\"")
}


# The physical type for a vector without a class. `type` is what moxi_type()
# takes, or NULL. It is ignored when the values do not fit it any more.
number_type <- function (x, type = NULL) {
  code <- type_codes[["float64"]]
  if (identical(type, "integer") && is.double(x)) code <- .Call(C_moxi_r_auto_type, x, TRUE)
  if (identical(type, "float32") && .Call(C_moxi_r_is_float32, x)) return("float32")
  if (code == type_codes[["float64"]]) code <- .Call(C_moxi_r_auto_type, x, FALSE)
  names(type_codes)[[code]]
}

enum_type <- function (n_levels) if (n_levels <= 256L) "uint8" else if (n_levels <= 65536L) "uint16" else "uint32"

integer_types <- names(type_codes)[2:9]


# Says of a vector that was read that it holds integers, when it is a double
# vector only because an R integer cannot hold them. `type` and `logical` are as
# moxi_r_directory() gives them.
keep_kind <- function (x, type, logical) {
  n <- length(type)
  if (logical[[n]] == "none" && type[[n]] %in% integer_types && (if (n == 1L) is.double(x) else any(vapply(x, is.double, NA))))
    attr(x, "moxi_type") <- "integer"
  x
}


# The elements of a list column, end to end.
list_child <- function (x, what) {
  x <- unname(x[!vapply(x, is.null, NA)])
  if (length(x) == 0L) return(character())
  first <- x[[1L]]
  same  <- function (f) all(vapply(x, f, NA))
  mixed <- function () fail(what, ": the elements of a list must all have the same type")
  if (is.factor(first)) {
    if (!same(function (e) identical(levels(e), levels(first)) && identical(class(e), class(first))))
      fail(what, ": factors in a list must all have the same levels")
    codes <- unlist(lapply(x, as.integer))
    return(structure(codes, levels = levels(first), class = class(first)))
  }
  if (inherits(first, c("Date", "POSIXct"))) {
    cls <- if (inherits(first, "Date")) "Date" else "POSIXct"
    if (!same(function (e) inherits(e, cls))) mixed()
    out <- unlist(lapply(x, function (e) as.double(unclass(e))))
    return(if (cls == "Date") structure(out, class = "Date") else .POSIXct(out, "UTC"))
  }
  if (!same(function (e) !is.object(e))) fail(what, ": it holds elements of an unsupported class")
  if (is.list(first)) fail(what, ": the format has no lists of lists")
  if (!(same(is.character) || same(is.logical) || same(is.numeric))) mixed()
  out <- unlist(x, use.names = FALSE)
  ref <- unique(lapply(x, attr, "moxi_ref", exact = TRUE))
  if (length(ref) > 1L) fail(what, ": all elements must refer to the same axis")
  if (!is.null(ref[[1L]])) attr(out, "moxi_ref") <- ref[[1L]]
  out
}


# Microseconds since 1970 of a POSIXct. The whole seconds are split off, since
# the product would lose digits.
to_microseconds <- function (x) {
  x <- as.double(unclass(x))
  s <- floor(x)
  s * 1e6 + round((x - s) * 1e6)
}


# Describes how to store a vector: what moxi_r_add_array() needs. `type` is a
# wish, see number_type().
#   values, type, logical, ordered, axis (name), child (another description)
describe <- function (x, what, type = attr(x, "moxi_type", exact = TRUE)) {
  if (inherits(x, "AsIs")) {
    cls <- setdiff(oldClass(x), "AsIs")
    oldClass(x) <- if (length(cls) > 0L) cls
  }
  if (inherits(x, "POSIXlt")) x <- as.POSIXct(x)
  if (length(dim(x)) > 1L) fail(what, ": a matrix or data frame cannot be one field")
  known <- is.factor(x) || inherits(x, c("Date", "POSIXct"))
  if (is.object(x) && !known)
    fail(what, ": cannot store an object of class ", paste(class(x), collapse = "/"), "; convert it first")
  if (!(is.logical(x) || is.numeric(x) || is.character(x) || is.list(x) || known))
    fail(what, ": cannot store a vector of type ", typeof(x))

  if (is.factor(x) && anyNA(levels(x))) { # an NA level says the same as a missing value
    lv    <- levels(x)
    codes <- cumsum(!is.na(lv))
    codes[is.na(lv)] <- NA
    x <- structure(as.integer(codes)[unclass(x)], levels = lv[!is.na(lv)], class = oldClass(x))
  }

  if (!is.null(type)) check_type(type, paste0(what, ": `moxi_type`"))
  out <- list(values = x, type = NULL, logical = "none", ordered = FALSE, axis = NULL, child = NULL)
  ref <- attr(x, "moxi_ref", exact = TRUE)
  if (is.factor(x)) {
    out$type    <- enum_type(nlevels(x))
    out$logical <- "enum"
    out$ordered <- is.ordered(x)
    out$values  <- as.integer(x) - 1L
    out$child   <- describe(as.character(levels(x)), what)
  } else if (inherits(x, "Date")) {
    out$type    <- "int32"
    out$logical <- "date"
    out$values  <- floor(as.double(unclass(x)))
  } else if (inherits(x, "POSIXct")) {
    out$type    <- "int64"
    out$logical <- "datetime"
    out$values  <- to_microseconds(x)
  } else if (is.list(x)) {
    out$type   <- "list"
    out$child  <- describe(list_child(x, what), what, type)
    out$values <- vapply(x, function (e) if (is.null(e)) NA_real_ else as.double(length(e)), 0)
  } else if (!is.null(ref)) {
    if (!is.numeric(x)) fail(what, ": numbers of axis entries must be numeric")
    out$type    <- "uint32"
    out$logical <- "ref"
    out$axis    <- ref
    out$values  <- x - 1
  } else {
    out$type <- number_type(x, type)
  }
  if (out$logical %in% c("date", "datetime")) {
    out$values[is.nan(out$values)] <- NA
    if (any(is.infinite(out$values))) fail(what, ": an infinite date or time cannot be stored")
  }
  out
}


# Adds a described array to the file that is being written. `out` is the
# state of the writer, see moxi_write().
add_array <- function (out, d) {
  child <- if (is.null(d$child)) NA else add_array(out, d$child)
  axis  <- if (is.null(d$axis)) NA else axis_number(out$axes, d$axis, "a reference")
  .Call(C_moxi_r_add_array, out$ptr, d$values, type_codes[[d$type]], logical_codes[[d$logical]],
        d$ordered, child, axis)
}

axis_number <- function (axes, name, what) {
  no <- if (is.character(name) && length(name) == 1L) match(name, axes) else NA
  if (is.na(no)) fail(what, ": there is no axis named '", paste(name, collapse = ", "), "'")
  no - 1L
}
