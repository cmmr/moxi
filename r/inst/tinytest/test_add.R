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
expect_identical(y$history[1:2, names(old$history)], old$history)
keep <- setdiff(names(old$attributes), c("file_written", "file_writer"))
expect_identical(y$attributes[keep], old$attributes[keep])

# what else there is to say about a step; the rows before have none of it
expect_false(any(c("citations", "environment", "duration") %in% names(y$history)))
expect_identical(tail(unclass(y$history$inputs), 1L), list(y$attributes$derived_from)) # which is the file before the step
before <- y$sha256
moxi_add_axis(file, "aa", "1", feature = FALSE, step = list(
  duration = 2L, inputs = c(before, strrep("0a", 32L)), citations = c("10.1/a", "Pers\u00f6n (2025) T; U")))
moxi_add_tree(file, small_tree(), name = "third", axis = "asv", step = list(citations = character(), environment = "{\"R\":\"4.5\"}"))
moxi_add_hierarchy(file, "Phylum", name = "again", axis = "asv", step = list())
z <- moxi_read(file)
n <- nrow(z$history)
expect_equal(n, nrow(y$history) + 3L)
expect_equal(tail(z$history$action, 3), c("moxi_add_axis", "moxi_add_tree", "moxi_add_hierarchy"))
expect_identical(unclass(z$history$citations)[n - 3:0], list(NULL, c("10.1/a", "Pers\u00f6n (2025) T; U"), character(), NULL))
inputs <- unclass(z$history$inputs)[n - 2:0]
expect_identical(inputs[[1L]], c(before, strrep("0a", 32L))) # the file itself only once, also when it is listed
expect_identical(inputs[[3L]], z$attributes$derived_from)
expect_equal(lengths(inputs), c(2L, 1L, 1L))
expect_identical(z$history$environment[n - 3:0], c(NA, NA, "{\"R\":\"4.5\"}", NA))
expect_equal(z$history$duration[n - 3:0], c(NA, 2, NA, NA))
bad <- function (step, pattern) expect_error(moxi_add_axis(file, "bb", "1", feature = FALSE, step = step), pattern)
bad(list(tool = "x"), "`step` must be a list")
bad(list("x"), "`step` must be a list")
bad(c(citations = "x"), "`step` must be a list")
bad(list(citations = 1), "step.citations")
bad(list(citations = NA_character_), "step.citations")
bad(list(inputs = "x.moxi"), "sha256 of a file")
bad(list(environment = c("a", "b")), "one string")
bad(list(duration = "1"), "one number")
bad(list(duration = NA_real_), "one number")
expect_error(moxi_add_axis(z, "bb", "1", feature = FALSE, step = list(duration = 1)), "for adding to a file")
expect_equal(moxi_info(file)$sha256, z$sha256)
y <- z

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

# a column that the file has as text becomes a reference, when the subjects are added
people <- data.frame(born = c(1975, 1980, 1990), row.names = c("ben", "anna", "carla"))
text <- function (keys = c(subject = "who")) {
  s <- data.frame(who = c("anna", NA, "ben"), site = factor(c("gut", "skin", "gut"), c("oral", "gut", "skin")), n = 1:3, row.names = c("s1", "s2", "s3"))
  x <- moxi_new(samples = s)
  x$axes$sample$field_info$who <- list(attributes = list(note = "x"))
  moxi_write(x, file)
  if (is.null(keys)) return(moxi_read(file))
  # only another program writes this: the key of a file whose subjects have no table
  writes <- moxi:::open_writer(file, 9, 2^22, TRUE, "wait")
  on.exit(.Call(moxi:::C_moxi_r_writer_close, writes))
  made <- .Call(moxi:::C_moxi_r_dataset_open)
  .Call(moxi:::C_moxi_r_add_file, made, file, 0, c("t", "1", "a", "{}"), vector("list", 4L))
  .Call(moxi:::C_moxi_r_add_attr, made, 0L, 0L, "subject_key", .Call(moxi:::C_moxi_r_add_strings, made, "who"), TRUE)
  .Call(moxi:::C_moxi_r_add_dataset, writes, made, FALSE)
  .Call(moxi:::C_moxi_r_writer_finish, writes, 0, "test")
  moxi_read(file)
}
last <- function (column) tail(moxi_read(file)$history[[column]], 1)
before <- text()
expect_identical(before$axes$sample$fields$who, c("anna", NA, "ben"))
moxi_add_axis(file, "other", "1", feature = FALSE) # which has nothing to do with the subjects
expect_identical(moxi_read(file)$axes$sample$fields$who, c("anna", NA, "ben"))
expect_equal(last("parameters"), "{\"name\":\"other\"}")
moxi_add_axis(file, "subject", people, feature = FALSE)
y <- moxi_read(file)
expect_identical(y$axes$sample$fields$who, structure(c(2L, NA, 1L), moxi_ref = "subject"))
expect_identical(y$axes$sample$field_info, before$axes$sample$field_info)
expect_identical(names(y$axes$sample$fields), c("who", "site", "n"))
expect_equal(last("parameters"), "{\"name\":\"subject\",\"linked\":{\"sample.who\":\"subject\"}}")
# without such a table, a new column makes the axis, and the older one is part of it
text()
moxi_add_axis(file, "visit", data.frame(who = c("dora", "anna"), row.names = c("v1", "v2")), feature = FALSE)
y <- moxi_read(file)
expect_identical(row.names(y$axes$subject$fields), c("anna", "ben", "dora"))
expect_identical(c(y$axes$sample$fields$who, y$axes$visit$fields$who), c(1L, NA, 2L, 3L, 1L))
# a subject who is not in the table
sha <- text()$sha256
expect_error(moxi_add_axis(file, "subject", people["ben", , drop = FALSE], feature = FALSE), "'anna' is not on the axis 'subject'")
expect_equal(moxi_info(file)$sha256, sha)

# the same for any column, by moxi_add_ref()
x <- text(NULL)
moxi_add_axis(file, "person", people, feature = FALSE)
moxi_add_axis(file, "place", data.frame(cm = 1:2, row.names = c("skin", "gut")), feature = FALSE)
x <- moxi_add_axis(moxi_add_axis(x, "person", people, feature = FALSE), "place", data.frame(cm = 1:2, row.names = c("skin", "gut")), feature = FALSE)
for (to in c("person", "place")) {
  field <- c(person = "who", place = "site")[[to]]
  sha <- moxi_add_ref(file, field, to, step = list(duration = 1))
  x   <- moxi_add_ref(x, field, to)
  y   <- moxi_read(file)
  expect_identical(y$sha256, sha)
  expect_identical(y$axes, x$axes)
  expect_equal(last("action"), "moxi_add_ref")
  expect_equal(last("parameters"), paste0("{\"linked\":{\"sample.", field, "\":\"", to, "\"}}"))
}
expect_identical(moxi_fields(x)$site, c("gut", "skin", "gut"))
for (to in list(x, file)) {
  expect_error(moxi_add_ref(to, "who", "person"), "the field 'sample.who' refers to the axis 'person' already")
  expect_error(moxi_add_ref(to, "n", "person"), "the field 'sample.n' is neither text nor a factor")
  expect_error(moxi_add_ref(to, "nothing", "person"), "axis 'sample' has no field 'nothing'")
  expect_error(moxi_add_ref(to, "who", "nowhere"), "there is no axis named 'nowhere'")
}
x <- text(NULL)
sha <- moxi_add_axis(file, "person", people["ben", , drop = FALSE], feature = FALSE)
expect_error(moxi_add_ref(file, "who", "person"), "'anna', a value of the field 'sample.who', is not on the axis 'person'")
expect_equal(moxi_info(file)$sha256, sha)

# the default matrix, in an object and in a file
m <- matrix(1:4, 2, dimnames = list(c("s1", "s2"), c("a", "b")))
x <- moxi_new(list(one = m, two = m + 1L), samples = data.frame(who = c("p", "q"), row.names = c("s1", "s2")), subjects = c("p", "q"),
              keys = c(subject = "who"), attributes = list(title = "T"))
moxi_write(x, file)
for (name in c("one", "two", "two")) {
  sha <- moxi_set_default(file, name, step = list(duration = 0))
  y   <- moxi_read(file)
  expect_identical(y$sha256, sha)
  expect_identical(y$attributes$default, name)
  expect_identical(moxi_set_default(x, name)$attributes$default, name)
  expect_identical(moxi_matrix(y), moxi_matrix(x, name))
  expect_equal(last("parameters"), paste0("{\"default\":\"", name, "\"}"))
}
expect_identical(y$attributes[c("title", "subject_key")], x$attributes[c("title", "subject_key")])
moxi_add_matrix(file, "three", m) # which leaves it as it is
expect_identical(moxi_read(file)$attributes$default, "two")
expect_equal(last("parameters"), "{\"name\":\"three\"}")
expect_error(moxi_set_default(file, "four"), "there is no matrix named 'four'; there is 'one', 'two', 'three'")
expect_error(moxi_set_default(x, NA), "there is no matrix named 'NA'")
unlink(file)
