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
  name <- if (is.null(args$name)) formals(fun)$name else args$name
  now  <- Sys.time()

  ptr <- open_writer(file, 9, 2^22, FALSE, TRUE, "wait")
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
        enc2utf8(c("moxi (R)", version, action, paste0("{\"name\":\"", escaped, "\"}"))))
  write_content(list(
    ptr = ptr, axes = names(new$axes), fields = attr(old, "field_numbers"),
    old = vapply(old[c("axes", "matrices", "trees", "hierarchies")], length, 0L)), new)
  invisible(.Call(C_moxi_r_writer_finish, ptr, to_microseconds(now), default_writer()))
}

default_writer <- function () {
  paste0("moxi (R) ", utils::packageVersion("moxi"), " (moxi-c ", .Call(C_moxi_r_library_version), ")")
}
