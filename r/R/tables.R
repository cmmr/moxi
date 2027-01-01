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
#' @seealso [moxi_add_ref()] for a column that a table has already, also in a file.
#' @export
#' @examples
#' x <- moxi_new(samples = "s1")
#' x <- moxi_add_axis(
#'   x, "drug", data.frame(class = c("antibiotic", "biguanide"), row.names = c("D1", "D2")),
#'   feature = FALSE)
#' x$axes$samples$fields$given <- moxi_ref("D2", "drug")
#' moxi_fields(x)
moxi_ref <- function (x, axis) {
  if (!is.character(axis) || length(axis) != 1L || is.na(axis)) fail("`axis` must be the name of one axis")
  if (is.list(x) && !is.object(x)) {
    x[] <- lapply(x, function (e) if (is.null(e)) e else moxi_ref(e, axis))
    return(x)
  }
  structure(as_ids(x, "a reference"), moxi_ref = axis_name(axis))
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
