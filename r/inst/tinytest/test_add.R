# Adding to a file with one call.

library(moxi)
source("helper.R", local = TRUE)

file <- temp_moxi()
full <- full_object()
moxi_write(full, file, file_written = fixed_time)
old  <- moxi_read(file)

# what the same calls make of an object is what is in the file
more  <- matrix(c(1.5, 2, NA, 4), 2, dimnames = list(row.names(old$axes$sample$fields)[c(3, 1)], c("m1", "m2")))
steps <- list(
  function (x) moxi_add_matrix(x, "metabolites", more, attributes = list(value_type = "intensity")),
  function (x) moxi_add_axis(x, "site", data.frame(depth = 1:2, row.names = c("p", "q")), feature = FALSE),
  function (x) moxi_add_axis(
    x, "rain", data.frame(at = moxi_ref(c("q", "q"), "site"), day = as.Date("2026-01-01") + 0:1, row.names = c("r1", "r2")), feature = FALSE, keys = c(subject = "at", time = "day")),
  function (x) moxi_add_tree(x, small_tree(), name = "second", axis = "asv"),
  function (x) moxi_add_hierarchy(x, data.frame(top = c("u", "u", "v", NA, "v"), row.names = letters[1:5]), name = "other", axis = "asv"),
  function (x) moxi_add_hierarchy(x, "Phylum", name = "short", axis = "asv"))
now <- old
for (i in seq_along(steps)) {
  before <- moxi_read(file)$sha256
  sha    <- steps[[i]](file)
  now    <- steps[[i]](now)
  y      <- moxi_read(file)
  expect_identical(sha, y$sha256)
  expect_identical(y$attributes$derived_from, before)
  for (part in c("axes", "matrices", "trees", "hierarchies")) {
    f <- temp_moxi()
    moxi_write(now, f)
    expect_identical(y[[part]], moxi_read(f)[[part]], info = paste(i, part))
  }
}
expect_equal(tail(y$history$action, 6), c("moxi_add_matrix", "moxi_add_axis", "moxi_add_axis", "moxi_add_tree", "moxi_add_hierarchy", "moxi_add_hierarchy"))
expect_equal(tail(y$history$parameters, 1), "{\"name\":\"short\"}")
expect_equal(nrow(y$history), nrow(old$history) + 6L)
expect_identical(y$history[1:2, ], old$history)
keep <- setdiff(names(old$attributes), c("file_written", "file_writer"))
expect_identical(y$attributes[keep], old$attributes[keep])

# nothing changes when it fails
sha <- y$sha256
expect_error(moxi_add_matrix(file, "counts", more), "already")
expect_error(moxi_add_matrix(file, "new", matrix(1, 1, 1, dimnames = list("nobody", "f"))), "not on the axis")
expect_error(moxi_add_matrix(file, "new", stop("on the way")), "on the way")
expect_error(moxi_add_axis(temp_moxi(), "a", "b"), "there is no file", class = "moxi_io")
expect_equal(moxi_info(file)$sha256, sha)
expect_equal(length(list.files(dirname(file), "^[.]moxi-")), 0L)

# subjects that the file does not have would change another axis
moxi_write(moxi_new(samples = data.frame(who = "a", row.names = "s"), keys = c(subject = "who")), file)
moxi_add_axis(file, "e", data.frame(who = "a", row.names = "1"), feature = FALSE)
expect_equal(moxi_fields(moxi_read(file), "e")$who, "a")
expect_error(moxi_add_axis(file, "f", data.frame(who = "b", row.names = "1"), feature = FALSE), "changes the axis 'subject'")
unlink(file)
