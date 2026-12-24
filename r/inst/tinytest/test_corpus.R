source("helper.R")

# The test files that come with the specification (section 19) are not in the
# package. MOXI_TESTDATA is the path of the folder testdata of the repository.
folder <- Sys.getenv("MOXI_TESTDATA")
if (folder == "") exit_file("MOXI_TESTDATA is not set")

files <- utils::read.delim(file.path(folder, "manifest.tsv"), quote = "", stringsAsFactors = FALSE)
expect_true(nrow(files) > 200L)
expect_equal(sort(unique(files$result)), c("invalid", "unsupported", "valid"))

for (i in seq_len(nrow(files))) {
  file <- file.path(folder, files$file[[i]])
  tag  <- paste0(files$file[[i]], ": ", files$shows[[i]])
  got  <- tryCatch(if (moxi_validate(file)) "valid", moxi_error = function (e) class(e)[[1L]])
  expect_equal(got, if (files$result[[i]] == "valid") "valid" else paste0("moxi_", files$result[[i]]), info = tag)
  if (files$result[[i]] != "valid") {
    expect_error(moxi_read(file), "", info = tag)
    next
  }
  # integers of 2^53 and more are rounded, with a warning
  x <- suppressWarnings(moxi_read(file))
  expect_equal(moxi_info(file)$sha256, x$sha256, info = tag)
  if (files$file[[i]] == "valid/unknown_keys.moxi") { # a reader takes them and a writer does not
    expect_error(moxi_write(x, temp_moxi(), allow_unregistered = TRUE), "'title': the format wants one string")
    next
  }
  y <- suppressWarnings(round_trip(x, allow_unregistered = TRUE))
  expect_true(suppressWarnings(same(y, round_trip(y, allow_unregistered = TRUE))), info = tag)
}

# integers and doubles are what the file says
kind <- function (file) vapply(moxi_fields(suppressWarnings(moxi_read(file.path(folder, "valid", file)))), function (v) {
  if (identical(attr(v, "moxi_type"), "integer")) "integer in double" else typeof(v)
}, "")
expect_equal(kind("numbers.moxi"), c(
  int8 = "integer", int16 = "integer", int32 = "integer in double", int64 = "integer in double", uint8 = "integer",
  uint16 = "integer", uint32 = "integer in double", uint64 = "integer in double", float32 = "double", float64 = "double",
  bool = "logical"))
