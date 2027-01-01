# Adding to a file: the first argument of a moxi_add_ function is the name of one. The
# arrays that the file has are carried over as they are (moxi_add_file() of the library),
# and only what is new is encoded. A field that the file has changes in one case: text, or a
# factor, can become a reference (moxi_link_field() of the library). And moxi_set_default() is the
# one function that changes an attribute of the file.

is_path <- function (x) is.character(x) && length(x) == 1L && !is.object(x)

# Does for the file `x` what the call of `fun` would do for an object. The file is read
# when nobody else can write it any more.
add_to_file <- function (fun, action, call, envir) {
  args <- lapply(as.list(call)[-1L], eval, envir = envir)
  file <- path.expand(check_file(args$x))
  args$x <- NULL
  step <- check_step(args[["step"]])
  args[["step"]] <- NULL
  name <- if (is.null(args$name)) formals(fun)$name else args$name
  now  <- Sys.time()

  ptr <- open_writer(file, 9, 2^22, TRUE, "wait")
  on.exit(.Call(C_moxi_r_writer_close, ptr))
  old <- read_object(file, verify = FALSE, cells = FALSE)
  attr(old, "in_file") <- names(old$axes) # for link_keys()
  new <- link_keys(do.call(fun, c(list(old), args), quote = TRUE))
  links <- list()
  for (axis in names(old$axes)) {
    a <- old$axes[[axis]]
    b <- new$axes[[axis]]
    for (field in names(a$fields)) {
      if (!is_text(a$fields[[field]]) || !is_ref(b$fields[[field]])) next
      links[[length(links) + 1L]] <- c(axis = axis, field = field, to = attr(b$fields[[field]], "moxi_ref"))
      b$fields[[field]] <- a$fields[[field]]
    }
    if (!identical(b$fields[names(a$fields)], a$fields) || !identical(b[c("feature", "attributes")], a[c("feature", "attributes")]))
      fail("this changes the axis '", axis, "', which the file has; read the file, add to the object, and write it")
  }

  default <- new$attributes["default"]
  changes <- !identical(default, old$attributes["default"]) || identical(action, "moxi_set_default")

  version <- as.character(utils::packageVersion("moxi"))
  link_of <- function (l) paste0(json_text(paste0(l[["axis"]], ".", l[["field"]])), ":", json_text(l[["to"]]))
  parameters <- c(
    if (!is.null(name)) paste0("\"name\":", json_text(name)),
    if (length(links) > 0L) paste0("\"linked\":{", paste(vapply(links, link_of, ""), collapse = ","), "}"),
    if (changes) paste0("\"default\":", json_text(default[[1L]])))

  # what the file has, and the new axes, go through a dataset in memory
  made <- .Call(C_moxi_r_dataset_open)
  on.exit(.Call(C_moxi_r_writer_close, made), add = TRUE)
  .Call(C_moxi_r_add_file, made, file, to_microseconds(now),
        enc2utf8(c("moxi (R)", version, action, paste0("{", paste(parameters, collapse = ","), "}"))), step)
  for (axis in setdiff(names(new$axes), names(old$axes))) {
    a <- new$axes[[axis]]
    .Call(C_moxi_r_add_axis, made, axis, a$feature, .Call(C_moxi_r_add_strings, made, enc2utf8(row.names(a$fields))))
  }
  for (l in links)
    .Call(C_moxi_r_link_field, made, attr(old, "field_numbers")[[match(l[["axis"]], names(old$axes))]][[l[["field"]]]],
          match(l[["to"]], names(new$axes)) - 1L)
  .Call(C_moxi_r_add_dataset, ptr, made, changes)
  out <- list(
    ptr = ptr, axes = names(new$axes), fields = attr(old, "field_numbers"),
    old = vapply(old[c("axes", "matrices", "trees", "hierarchies")], length, 0L))
  write_content(out, new)
  if (changes) write_attributes(out, "file", 0L, default, "file")
  invisible(.Call(C_moxi_r_writer_finish, ptr, to_microseconds(now), default_writer()))
}

is_text <- function (v) (is.character(v) && !is_ref(v)) || is.factor(v)

json_text <- function (s) paste0("\"", gsub("([\"\\\\])", "\\\\\\1", gsub("[[:cntrl:]]", " ", as.character(s))), "\"")


#' Turn a column into a reference
#'
#' Makes a column of text that a table has already, or a factor, refer to the entries of another
#' axis, such as the subject of each sample when the table of subjects comes later. Each value
#' becomes the entry with that identifier. A missing value stays missing, and a value that is not
#' on the axis is an error. In a file, nothing else about the column changes.
#'
#' @param x      An object of class `"moxi"`, or the name of a file to change; see *Adding to
#'               a file* in [moxi_add_matrix()].
#' @param field  Name of the column.
#' @param to     Name of the axis that has the entries.
#' @param axis   Name of the axis that has the column. The default is the sample axis.
#' @param step   When adding to a file: what else to say about it in its history; see
#'               [moxi_add_matrix()].
#'
#' @details
#' Columns that the key `"subject"` names need no call: they become references when an axis
#' of subjects is added, also in a file; see [moxi_keys()].
#'
#' @return `x` with the column changed, or for a file its new hash, invisibly.
#' @seealso [moxi_ref()] makes such a column for a new table.
#' @export
#' @examples
#' x <- moxi_new(samples = data.frame(subject = c("anna", "ben"), row.names = c("s1", "s2")))
#' file <- tempfile(fileext = ".moxi")
#' moxi_write(x, file)
#'
#' # later, a table of the subjects
#' subjects <- data.frame(birth_year = c(1980, 1975), row.names = c("anna", "ben"))
#' moxi_add_axis(file, "subject", subjects, feature = FALSE)
#' moxi_add_ref(file, "subject", to = "subject")
#' moxi_info(file)
#' unlink(file)
moxi_add_ref <- function (x, field, to, axis = names(x$axes)[[1L]], step = NULL) {
  if (is_path(x)) return(add_to_file(moxi_add_ref, "moxi_add_ref", match.call(), parent.frame()))
  no_step(step)
  check_moxi(x)
  check_axis(x, axis)
  check_axis(x, to)
  v    <- if (is.character(field) && length(field) == 1L && !is.na(field)) x$axes[[axis]]$fields[[field, exact = TRUE]]
  what <- paste0("the field '", axis, ".", field, "'")
  if (is.null(v)) fail("axis '", axis, "' has no field '", field, "'")
  if (is_ref(v)) fail(what, " refers to the axis '", attr(v, "moxi_ref"), "' already")
  if (!is_text(v)) fail(what, " is neither text nor a factor, so it cannot become a reference to the axis '", to, "'")
  ids <- as.character(v)
  at  <- match(ids, row.names(x$axes[[to]]$fields))
  if (any(is.na(at) & !is.na(ids))) fail("'", ids[is.na(at) & !is.na(ids)][[1L]], "', a value of ", what, ", is not on the axis '", to, "'")
  x$axes[[axis]]$fields[[field]] <- structure(at, moxi_ref = to)
  x
}


#' Set the default matrix
#'
#' Says which matrix is meant when none is named, for example in [moxi_matrix()]. It is the
#' attribute `default`, and takes the place of one that was set before.
#'
#' @param x      An object of class `"moxi"`, or the name of a file to change; see *Adding to
#'               a file* in [moxi_add_matrix()].
#' @param matrix Name of a matrix that `x` has.
#' @param step   When adding to a file: what else to say about it in its history; see
#'               [moxi_add_matrix()].
#'
#' @return `x` with the attribute set, or for a file its new hash, invisibly.
#' @export
#' @examples
#' counts <- matrix(1:4, 2, dimnames = list(c("s1", "s2"), c("a", "b")))
#' x <- moxi_new(list("16s" = counts, its = counts))
#' x <- moxi_set_default(x, "its")
#' moxi_matrix(x)
moxi_set_default <- function (x, matrix, step = NULL) {
  if (is_path(x)) return(add_to_file(moxi_set_default, "moxi_set_default", match.call(), parent.frame()))
  no_step(step)
  check_moxi(x)
  if (!is.character(matrix) || length(matrix) != 1L || !(matrix %in% names(x$matrices)))
    fail("there is no matrix named '", paste(matrix, collapse = ", "), "'",
         if (length(x$matrices) > 0L) paste0("; there is ", paste0("'", names(x$matrices), "'", collapse = ", ")))
  x$attributes$default <- as.vector(matrix)
  x
}

# What the argument `step` says about the row that the file gets in its history: a list with
# one element for each of these columns, NULL where nothing is known.
check_step <- function (step) {
  columns <- c("citations", "inputs", "environment", "duration")
  known   <- names(step)
  if (!is.null(step) && (!is.list(step) || is.data.frame(step) || length(known) != length(step) || !all(known %in% columns) || anyDuplicated(known) > 0L))
    fail("`step` must be a list with elements of these names: ", paste0("`", columns, "`", collapse = ", "))
  out  <- structure(lapply(columns, function (column) step[[column]]), names = columns)
  text <- function (column) {
    v <- out[[column]]
    if (!is.null(v) && (!is.character(v) || is.object(v) || anyNA(v))) fail("`step$", column, "`: it must be text without missing values")
    if (!is.null(v)) enc2utf8(as.vector(v))
  }
  for (column in columns[1:3]) out[column] <- list(text(column))
  if (!all(grepl("^[0-9a-f]{64}$", out$inputs)))
    fail("`step$inputs`: every element must be the sha256 of a file, as moxi_info() shows it")
  if (length(out$environment) > 1L || identical(out$environment, character())) fail("`step$environment`: it must be one string")
  if (!is.null(out$duration)) {
    if (!is.numeric(out$duration) || is.object(out$duration) || length(out$duration) != 1L || !is.finite(out$duration))
      fail("`step$duration`: it must be one number, in seconds")
    out$duration <- as.double(out$duration)
  }
  unname(out)
}

# An object has its history as a data frame, which is there to be changed.
no_step <- function (step) {
  if (!is.null(step)) fail("`step` is for adding to a file; add a row to `x$history` of an object")
}

default_writer <- function () {
  paste0("moxi (R) ", utils::packageVersion("moxi"), " (moxi-c ", .Call(C_moxi_r_library_version), ")")
}
