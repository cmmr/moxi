source("helper.R")

file  <- system.file("extdata", "hmp50.moxi", package = "moxi")
bytes <- readBin(file, "raw", file.size(file))
damaged <- function (bytes) {
  f <- temp_moxi()
  writeBin(bytes, f)
  f
}

expect_error(moxi_read(tempfile()), "there is no file")
expect_error(moxi_read(1), "name of one file")
expect_error(moxi_read(c(file, file)), "name of one file")
expect_error(moxi_read(file, verify = NA), "TRUE or FALSE")
expect_error(moxi_read(tempdir()), "")
expect_error(moxi_info(damaged(charToRaw("This is not a moxi file, but some text that is long enough to be one."))), "magic|format|short")
expect_error(moxi_read(damaged(raw())), "")
expect_error(moxi_read(damaged(bytes[seq_len(length(bytes) - 100L)])), "")
expect_error(moxi_validate(damaged(bytes[seq_len(40000)])), "not a valid moxi file")

# a changed byte in the header is found by the hash and by nothing else
flipped <- bytes
flipped[12] <- as.raw(1)
f <- damaged(flipped)
expect_error(moxi_read(f), "hash|SHA-256|sha256")
expect_error(moxi_validate(f), "hash|SHA-256|sha256")
expect_inherits(moxi_read(f, verify = FALSE), "moxi")

# damage anywhere is an error and never a crash, verified or not
set.seed(1)
for (at in c(17L, 5000L, 30000L, length(bytes) - 90:80, sample(length(bytes), 150))) {
  flipped <- bytes
  flipped[at] <- xor(flipped[at], as.raw(sample(255L, 1L)))
  f <- damaged(flipped)
  expect_error(moxi_read(f), "", info = at)
  try(moxi_read(f, verify = FALSE), silent = TRUE)
  try(moxi_info(f), silent = TRUE)
  unlink(f)
}

# a failed write leaves nothing behind, and an existing file as it was
folder <- tempfile("dir")
dir.create(folder)
f <- file.path(folder, "x.moxi")
x <- moxi_new(matrix(1:4, 2, dimnames = list(c("a", "b"), c("c", "d"))))
hash <- moxi_write(x, f)
x$attributes$nonsense <- "x"
expect_error(moxi_write(x, f), "not registered")
expect_equal(list.files(folder, all.files = TRUE, no.. = TRUE), "x.moxi")
expect_equal(moxi_info(f)$sha256, hash)

# one writer at a time
x$attributes$nonsense <- NULL
other <- .Call(moxi:::C_moxi_r_writer_open, f, 9L, 0, FALSE, FALSE, TRUE)
expect_error(moxi_write(x, f, lock = "fail"), "another program is writing")
expect_true(inherits(tryCatch(moxi_write(x, f, lock = "fail"), error = identity), "moxi_io"))
expect_equal(moxi_info(f)$sha256, hash)
hash <- moxi_write(x, f, lock = "none")
expect_equal(moxi_info(f)$sha256, hash)
.Call(moxi:::C_moxi_r_writer_close, other)
expect_equal(moxi_info(f)$sha256, moxi_write(x, f, file_written = moxi_info(f)$attributes$file_written))
expect_error(moxi_write(x, f, lock = "maybe"), "lock")
expect_error(moxi_write(x, f, lock = NA), "lock")
expect_equal(list.files(folder, all.files = TRUE, no.. = TRUE), "x.moxi")

x <- moxi_new(samples = "a")
expect_error(moxi_write(x), "missing")
expect_error(moxi_write(x, file.path(folder, "no", "x.moxi")), "no folder")
expect_error(moxi_write(x, f, level = 0), "level")
expect_error(moxi_write(x, f, chunk_entries = 0), "chunk_entries")
expect_error(moxi_write(x, f, file_written = "today"), "POSIXct")
expect_error(moxi_write(x, f, file_writer = ""), "file_writer")
expect_error(moxi_write(x, f, sampels = 1), "unknown arguments")
expect_error(moxi_matrix(list()), "name of one file")

# a name with other characters
f <- file.path(folder, "a b.moxi")
moxi_write(x, f)
expect_true(same(moxi_read(f), round_trip(moxi_read(f))))
if (isTRUE(l10n_info()$`UTF-8`)) {
  f <- file.path(folder, paste0("d", e_acute, "j", e_acute, ".moxi"))
  moxi_write(x, f)
  expect_true(moxi_validate(f))
  expect_true(basename(f) %in% enc2utf8(list.files(folder)))
}

# content that only the validation refuses: an empty string as a taxon
f <- file.path(folder, "x.moxi")
hash <- moxi_write(x, f)
bad <- moxi_new(matrix(1:2, 1, dimnames = list("a", c("c", "d"))), taxonomy = "Phylum",
                features = data.frame(Phylum = c("A", NA), row.names = c("c", "d"), stringsAsFactors = FALSE))
bad$axes[[2]]$fields$Phylum[1] <- ""
expect_error(moxi_write(bad, f), "does not make a valid moxi file")
expect_equal(moxi_info(f)$sha256, hash)
expect_false(any(grepl("tmp$", list.files(folder, all.files = TRUE))))
moxi_write(bad, f, validate = FALSE)
expect_error(moxi_validate(f), "empty string")

# the class of an error says what kind it is
kind <- function (expr) tryCatch({ expr; "none" }, error = function (e) {
  if (inherits(e, "moxi_error")) paste(class(e), collapse = " ") else "other"
})
is_a <- function (x) paste0("moxi_", x, " moxi_error error condition")
f <- file.path(folder, "kinds.moxi")
expect_equal(kind(moxi_read(f)), is_a("io"))
writeBin(flipped, f)
expect_equal(kind(moxi_read(f)), is_a("invalid"))
expect_equal(kind(moxi_validate(f)), is_a("invalid"))
newer <- bytes
newer[10] <- as.raw(9)
writeBin(newer, f)
expect_equal(kind(moxi_read(f)), is_a("unsupported"))
expect_equal(kind(moxi_info(f)), is_a("unsupported"))
expect_equal(kind(moxi_matrix(f)), is_a("unsupported"))
expect_equal(kind(moxi_validate(f)), is_a("unsupported"))
expect_equal(kind(moxi_read(tempdir())), is_a("io"))
expect_equal(kind(moxi_matrix(file, rows = 0)), is_a("usage"))
expect_equal(kind(moxi_write(bad, f)), is_a("usage"))
expect_equal(kind(moxi_write(bad, file.path(folder, "no", "x.moxi"))), is_a("io"))
expect_equal(kind(.Call(moxi:::C_moxi_r_matrix, file, 7L, 0L)), is_a("usage"))
expect_equal(kind(.Call(moxi:::C_moxi_r_matrix, file, 0L, 9L)), is_a("usage"))
expect_equal(kind(.Call(moxi:::C_moxi_r_matrix_rows, file, 0L, 0L, 51, 1)), is_a("usage"))
expect_equal(kind(.Call(moxi:::C_moxi_r_directory, tempfile(), TRUE, 2L)), is_a("io"))
expect_equal(kind(.Call(moxi:::C_moxi_r_directory, 1, TRUE, 2L)), is_a("usage"))
expect_equal(attr(.Call(moxi:::C_moxi_r_validate, tempfile()), "result"), "io")
expect_equal(kind(moxi_add_axis(moxi_new(samples = "a"), "sample", "b")), is_a("usage"))
# the message is that of the library, and the writer is closed after an error
expect_error(.Call(moxi:::C_moxi_r_writer_open, folder, 9L, 1, FALSE, TRUE, FALSE), "cannot create")

# every exported name starts with moxi_, so that nothing else is masked
expect_true(all(grepl("^moxi_", getNamespaceExports("moxi"))))
unlink(folder, recursive = TRUE)
