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


#' Choose the stored type of a vector
#'
#' The writer picks a type for every vector (see *Types* in [moxi-package]).
#' Use this function to ask for another one, for example to store
#' measurements as float32 or to give a column a fixed integer width.
#'
#' @param x      A vector: a column of metadata, the value of an attribute, or
#'               the `length` or `support` of a tree. For the cells of a
#'               matrix, use the `type` argument of [moxi_add_matrix()].
#' @param type   `"bool"`, `"int8"`, `"int16"`, `"int32"`, `"int64"`,
#'               `"uint8"`, `"uint16"`, `"uint32"`, `"uint64"`, `"float32"`,
#'               `"float64"` or `"string"`. For a list, `"list"` followed by
#'               the type of its elements, such as `c("list", "uint8")`.
#'
#' @return `x` with the attribute `moxi_type`. With `"float32"` the values are
#'   rounded to float32 precision, which is what a reader of the file will see.
#'   It is an error when `type` cannot hold a value of `x`.
#' @export
#' @examples
#' moxi_type(c(0.1, 0.2), "float32")
#' moxi_type(1:3, "int32")
moxi_type <- function (x, type) {
  if (!is.character(type) || length(type) == 0L || anyNA(match(type, names(type_codes))))
    fail("unknown type: ", paste(type, collapse = ", "))
  if (length(type) == 1L && !is.object(x)) {
    if (is.integer(x) && type %in% c("float32", "float64")) x[] <- as.double(x)
    if (is.double(x) && type == "float32") x <- .Call(C_moxi_r_as_float32, x)
  }
  if (!holds_type(x, type))
    fail("the type ", paste(type, collapse = " of "), " cannot hold these values")
  attr(x, "moxi_type") <- type
  x
}


# The type the writer uses when a vector does not ask for one.
default_type <- function (x) {
  if (is.factor(x)) return(enum_type(nlevels(x)))
  if (inherits(x, "Date")) return("int32")
  if (inherits(x, "POSIXct")) return("int64")
  if (!is.null(attr(x, "moxi_ref", exact = TRUE))) return("uint32")
  if (is.list(x)) return(c("list", default_type(list_child(x))))
  names(type_codes)[.Call(C_moxi_r_auto_type, x, FALSE)]
}

enum_type <- function (n_levels) if (n_levels <= 256L) "uint8" else if (n_levels <= 65536L) "uint16" else "uint32"


# Can `type` hold x, with nothing lost?
holds_type <- function (x, type) {
  if (is.list(x) && !is.object(x))
    return(type[[1L]] == "list" && length(type) > 1L && holds_type(list_child(x, type[-1L]), type[-1L]))
  if (length(type) != 1L) return(FALSE)
  if (is.factor(x)) return(type %in% c("uint8", "uint16", "uint32") && match(type, c("uint8", "uint16", "uint32")) >=
                             match(enum_type(nlevels(x)), c("uint8", "uint16", "uint32")))
  if (inherits(x, "Date")) return(type == "int32")
  if (inherits(x, "POSIXct")) return(type == "int64")
  if (!is.null(attr(x, "moxi_ref", exact = TRUE))) return(type %in% c("uint32", "uint64"))
  if (is.complex(x) || is.raw(x)) return(FALSE)
  .Call(C_moxi_r_fits, x, type_codes[[type]])
}


# Records the stored type on a vector that was read, when the writer would
# have picked another.
mark_type <- function (x, type) {
  if (!identical(default_type(x), type)) attr(x, "moxi_type") <- type
  x
}


# The elements of a list column, end to end.
list_child <- function (x, type = NULL, what = "a list") {
  x <- unname(x[!vapply(x, is.null, NA)])
  if (length(x) == 0L) {
    type <- if (is.null(type)) "string" else type[[1L]]
    return(switch(type, bool = logical(), string = character(), list = list(),
                  float32 = , float64 = , uint32 = , int64 = , uint64 = double(), integer()))
  }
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
  if (is.list(first)) {
    if (!same(is.list)) mixed()
    return(do.call(c, x))
  }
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


# Describes how to store a vector: what moxi_r_add_array() needs.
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

  if (!is.null(type)) {
    if (!is.character(type) || anyNA(match(type, names(type_codes))))
      fail(what, ": unknown type ", paste(type, collapse = ", "))
    if (!holds_type(x, type)) type <- NULL
  }

  out <- list(values = x, type = NULL, logical = "none", ordered = FALSE, axis = NULL, child = NULL)
  ref <- attr(x, "moxi_ref", exact = TRUE)
  if (is.factor(x)) {
    out$logical <- "enum"
    out$ordered <- is.ordered(x)
    out$values  <- as.integer(x) - 1L
    out$child   <- describe(as.character(levels(x)), what)
  } else if (inherits(x, "Date")) {
    out$logical <- "date"
    out$values  <- floor(as.double(unclass(x)))
  } else if (inherits(x, "POSIXct")) {
    out$logical <- "datetime"
    out$values  <- to_microseconds(x)
  } else if (is.list(x)) {
    if (!is.null(type)) type <- type[-1L]
    out$child  <- describe(list_child(x, type, what), what, type)
    out$values <- vapply(x, function (e) if (is.null(e)) NA_real_ else as.double(length(e)), 0)
    type <- "list"
  } else if (!is.null(ref)) {
    if (!is.numeric(x)) fail(what, ": numbers of axis entries must be numeric")
    out$logical <- "ref"
    out$axis    <- ref
    out$values  <- x - 1
  }
  if (out$logical %in% c("date", "datetime")) {
    out$values[is.nan(out$values)] <- NA
    if (any(is.infinite(out$values))) fail(what, ": an infinite date or time cannot be stored")
  }
  out$type <- if (is.null(type)) default_type(x) else type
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
