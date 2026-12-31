# Adding to a file: the first argument of a moxi_add_ function is the name of one. The
# arrays that the file has are carried over as they are (moxi_add_file() of the library),
# and only what is new is encoded.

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
  new <- link_keys(do.call(fun, c(list(old), args), quote = TRUE))
  for (axis in names(old$axes)) {
    a <- old$axes[[axis]]
    b <- new$axes[[axis]]
    if (!identical(b$fields[names(a$fields)], a$fields) || !identical(b[c("feature", "attributes")], a[c("feature", "attributes")]))
      fail("this changes the axis '", axis, "', which the file has; read the file, add to the object, and write it")
  }

  version <- as.character(utils::packageVersion("moxi"))
  escaped <- gsub("([\"\\\\])", "\\\\\\1", gsub("[[:cntrl:]]", " ", as.character(name)))
  .Call(C_moxi_r_add_file, ptr, file, to_microseconds(now),
        enc2utf8(c("moxi (R)", version, action, paste0("{\"name\":\"", escaped, "\"}"))), step)
  write_content(list(
    ptr = ptr, axes = names(new$axes), fields = attr(old, "field_numbers"),
    old = vapply(old[c("axes", "matrices", "trees", "hierarchies")], length, 0L)), new)
  invisible(.Call(C_moxi_r_writer_finish, ptr, to_microseconds(now), default_writer()))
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
