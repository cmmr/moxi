# Compares the R package with the C and Python implementations of the format.
#
#   Rscript r/tools/crosscheck.R [LIBRARY] [FILE ...]
#
# Run from the root of the repository. LIBRARY is the R library in which the
# package is installed ("" for the default one). The files default to those in
# testdata/moxi, those that tools/crosscheck.sh left in build/crosscheck, and
# one that R writes with every part of the format in it. Needs
# build/moxi_dump and the virtual environment of tools/pyref/README.md.
#
# For each file: R reads it and writes it again, with the time and the program
# of the original. The new file must be valid for Python, the C and Python
# dumps of it must be the same, and the dump must be that of the original but
# for the hash and the width of numbers. Where the layout or the chunks of a matrix differ, which are
# the choice of the writer, the cells are compared instead.

args <- commandArgs(trailingOnly = TRUE)
lib  <- if (length(args) > 0L && nzchar(args[[1L]])) args[[1L]]
library(moxi, lib.loc = lib)

root <- getwd()
exe  <- if (.Platform$OS.type == "windows") ".exe" else ""
dump_c <- file.path(root, "build", paste0("moxi_dump", exe))
python <- if (exe == "") file.path(root, ".venv/bin/python") else file.path(root, ".venv/Scripts/python.exe")
moxiref <- file.path(root, "tools/pyref/moxiref.py")
stopifnot(file.exists(dump_c), file.exists(python), file.exists(moxiref))

work <- tempfile("crosscheck")
dir.create(work)

run <- function (command, ...) {
  out <- file.path(work, "out.txt")
  err <- file.path(work, "err.txt")
  status <- system2(command, shQuote(c(...)), stdout = out, stderr = err)
  if (status != 0L) stop(paste(c(basename(command), readLines(err, warn = FALSE)), collapse = "\n"))
  readBin(out, "raw", file.size(out))
}
lines <- function (bytes) strsplit(rawToChar(bytes), "\n", fixed = TRUE, useBytes = TRUE)[[1L]]

# Integers of any width are "integer" and floating-point numbers "float".
without_width <- function (x) {
  x <- sub("^( *\"(elem_)?type\": )\"u?int[0-9]+\"", "\\1\"integer\"", x, useBytes = TRUE)
  sub("^( *\"(elem_)?type\": )\"float[0-9]+\"", "\\1\"float\"", x, useBytes = TRUE)
}

# Leaves out the layout and the chunks of the matrices.
without_storage <- function (x) {
  from <- grep("^      \"chunks\": \\[$", x, useBytes = TRUE)
  ends <- grep("^      \\]$", x, useBytes = TRUE)
  drop <- unlist(lapply(from, function (i) i:min(ends[ends > i])))
  drop <- c(drop, grep("^      \"layout\": ", x, useBytes = TRUE))
  if (length(drop) > 0L) x[-drop] else x
}

check <- function (file, ...) {
  x   <- moxi_read(file)
  new <- file.path(work, "new.moxi")
  moxi_write(x, new, file_written = x$attributes$file_written, file_writer = x$attributes$file_writer,
             allow_unregistered = TRUE, ...)
  run(python, "-I", moxiref, "check", "--canonical", new)
  a <- run(dump_c, new)
  b <- run(python, "-I", moxiref, "dump", new)
  if (!identical(a, b)) stop("the C and Python dumps of the file that R wrote differ")
  y <- moxi_read(new)
  x["sha256"] <- y["sha256"] <- list(NULL)
  if (!identical(x, y)) stop("the object changed on the way")

  old  <- grep("^  \"sha256\": ", lines(run(dump_c, file)), value = TRUE, invert = TRUE, useBytes = TRUE)
  new  <- grep("^  \"sha256\": ", lines(a), value = TRUE, invert = TRUE, useBytes = TRUE)
  if (identical(old, new)) return("same dump")
  old <- without_width(old)
  new <- without_width(new)
  if (identical(old, new)) return("same dump, except for the width of numbers")
  if (identical(without_storage(old), without_storage(new)))
    return("same dump, except for the layout or chunks of matrices; the cells are the same")
  stop("the dump changed:\n", paste(utils::head(setdiff(old, new), 5L), collapse = "\n"))
}

files <- args[-1L]
if (length(files) == 0L) {
  source(file.path(root, "r/inst/tinytest/helper.R"))
  made <- file.path(work, "full_object.moxi")
  moxi_write(full_object(), made, file_written = fixed_time, chunk_entries = 7)
  files <- c(list.files(file.path(root, "testdata/moxi"), "[.]moxi$", full.names = TRUE),
             list.files(file.path(root, "build/crosscheck"), "[.]moxi$", full.names = TRUE), made)
}

failed <- 0L
for (f in files) for (level in c(9, NA)) {
  result <- tryCatch(check(f, level = level), error = function (e) {
    failed <<- failed + 1L
    paste("FAILED:", conditionMessage(e))
  })
  cat(sprintf("%-28s %-10s %s\n", basename(f), if (is.na(level)) "no zstd" else "zstd", result))
}
unlink(work, recursive = TRUE)
if (failed > 0L) quit(status = 1L)
cat("all cross-checks passed\n")
