# Subjects, other tables and the structural keys (sections 8.1, 15.1 and 15.7 of the specification).

library(moxi)
source("helper.R", local = TRUE)

ids     <- function (df, ids) structure(df, row.names = ids)
day     <- as.Date("2026-01-05")
samples <- ids(data.frame(
  subject = c("anna", "anna", "ben", NA), date = day + c(0, 30, 1, NA), site = "gut", stringsAsFactors = FALSE), paste0("s", 1:4))
meds <- data.frame(
  subject = c("anna", "ben", "anna"), drug = moxi_ref(c("D2", "D1", NA), "drug"), date = day - 1:3,
  dose = c(0.5, 250, 1), row.names = c("M1", "M2", "M3"), stringsAsFactors = FALSE)
drugs <- ids(data.frame(class = c("antibiotic", NA), stringsAsFactors = FALSE), c("D1", "D2"))
keys  <- c(subject = "subject", time = "date")

x <- moxi_new(samples = samples, keys = keys, subjects = ids(data.frame(sex = factor(c("f", "m", NA))), c("ben", "anna", "carl")))
x <- moxi_add_axis(x, "medication", meds, role = "other")
x <- moxi_add_axis(x, "drug", drugs, role = "other")
expect_equal(vapply(x$axes, `[[`, "", "role"), c(sample = "sample", subject = "subject", medication = "other", drug = "other"))
expect_identical(x$axes$sample$fields$subject, structure(c(2L, 2L, 1L, NA), moxi_ref = "subject"))
expect_equal(moxi_keys(x), keys)
expect_equal(moxi_keys(x, "medication"), keys)
expect_equal(moxi_keys(x, "subject"), structure(character(), names = character()))
expect_equal(moxi_keys(x, "drug"), structure(character(), names = character()))
expect_equal(moxi_fields(x)$subject, samples$subject)
expect_equal(moxi_fields(x, "medication")$drug, c("D2", "D1", NA))

y <- round_trip(x)
expect_equal(y$version, "0.3")
expect_equal(lapply(y$axes, `[[`, "role"), lapply(x$axes, `[[`, "role"))
expect_equal(y$attributes[c("subject_key", "time_key")], list(subject_key = "subject", time_key = "date"))
expect_identical(y$axes$medication$fields$drug, structure(c(2L, 1L, NA), moxi_ref = "drug"))
expect_equal(moxi_fields(y), samples)
expect_equal(moxi_fields(y, "medication"), transform(meds, drug = as.vector(drug)))
expect_equal(moxi_fields(y, "medication", ids = FALSE), y$axes$medication$fields)
expect_true(same(y, round_trip(y)))
expect_true(any(grepl("keys: subject = subject, time = date", format(y), fixed = TRUE)))
expect_equal(moxi_info(local({ f <- temp_moxi(); moxi_write(x, f); f }))$axes$role, c("sample", "subject", "other", "other"))

# without a table of the subjects, one is made and grows
x <- moxi_new(samples = samples, keys = keys)
expect_equal(row.names(x$axes$subject$fields), c("anna", "ben"))
expect_equal(length(x$axes$subject$fields), 0L)
x <- moxi_add_axis(x, "symptom", data.frame(subject = factor(c("carl", "ben")), date = day, row.names = c("y1", "y2")), role = "other")
expect_equal(row.names(x$axes$subject$fields), c("anna", "ben", "carl"))
expect_equal(moxi_fields(round_trip(x), "symptom")$subject, c("carl", "ben"))
# one that has fields does not
x$axes$subject$fields$age <- 1:3
expect_error(moxi_add_axis(x, "more", data.frame(subject = "dora", date = day, row.names = "1"), role = "other"), "'dora' is not on the axis 'subject'")

# numbers are identifiers, too; and what is changed in the object is seen when it is written
x <- moxi_new(samples = c("a", "b", "c"))
x$axes$sample$fields$who <- c(100000, 7, NA)
x$attributes$subject_key <- "who"
y <- round_trip(x)
expect_equal(row.names(y$axes$subject$fields), c("100000", "7"))
expect_equal(moxi_fields(y)$who, c("100000", "7", NA))
moxi_keys(x) <- NULL
expect_equal(names(round_trip(x)$axes), "sample")

# keys among the attributes, features and trees next to them
counts <- matrix(1:4, 2, dimnames = list(c("s1", "s3"), c("f1", "f2")))
x <- moxi_new(counts, samples = samples, attributes = list(subject_key = "subject", title = "t"), subjects = c("ben", "anna"))
expect_equal(names(x$axes), c("sample", "feature", "subject"))
expect_equal(row.names(x$axes$subject$fields), c("ben", "anna"))
expect_equal(moxi_fields(round_trip(x))$subject, samples$subject)

# two axes of subjects: the reference says which
x <- moxi_new(samples = samples, subjects = c("anna", "ben"), keys = keys)
x <- moxi_add_axis(x, "site", "pond", role = "subject")
x <- moxi_add_axis(x, "rain", data.frame(subject = moxi_ref("pond", "site"), date = day, row.names = "r1"), role = "other")
expect_equal(moxi_fields(round_trip(x), "rain")$subject, "pond")
expect_error(moxi_add_axis(x, "snow", data.frame(subject = "pond", date = day, row.names = "1"), role = "other"), "several axes of subjects")

# a table of samples, and keys of an axis that differ
x <- moxi_new(samples = samples, keys = keys)
x <- moxi_add_axis(x, "stay", data.frame(
  patient = "ben", subject = "knee", from = fixed_time, of = moxi_ref("s2", "sample"), row.names = "h1", stringsAsFactors = FALSE),
  role = "other", keys = c(subject = "patient", time = "from"))
y <- round_trip(x)
expect_equal(moxi_keys(y, "stay"), c(subject = "patient", time = "from"))
expect_equal(as.list(moxi_fields(y, "stay")[c("patient", "subject", "of")]), list(patient = "ben", subject = "knee", of = "s2"))
expect_identical(y$axes$stay$fields$from, fixed_time)

# an axis that has none of the keys, although it has columns of these names
part <- data.frame(subject = c("knee", NA), date = c("1928", "x"), p = c(0.5, 1), row.names = c("r1", "r2"), stringsAsFactors = FALSE)
x <- moxi_new(samples = samples, keys = keys)
z <- moxi_add_axis(x, "result", part, role = "other", keys = c(subject = NA, time = NA))
y <- round_trip(z)
expect_equal(moxi_keys(y, "result"), structure(character(), names = character()))
expect_equal(moxi_keys(y, "sample"), keys)
expect_identical(y$axes$result$attributes, list(subject_key = NA_character_, time_key = NA_character_))
expect_equal(moxi_fields(y, "result"), part)
expect_equal(row.names(y$axes$subject$fields), c("anna", "ben"))
expect_true(same(y, round_trip(y)))
expect_error(moxi_write(moxi_add_axis(x, "result", part, role = "other", keys = c(subject = NA)), temp_moxi()), "times are Date")
moxi_keys(z, "result") <- NULL # and the file's hold again
expect_equal(moxi_keys(z, "result"), keys)
expect_equal(row.names(z$axes$subject$fields), c("anna", "ben", "knee"))
expect_error({ moxi_keys(x) <- c(subject = NA) }, "name of one column")
z <- moxi_add_axis(x, "result", part, role = "other", keys = c(subject = NA, time = NA))
z$axes$result$attributes <- list(subject_key = NA_character_, time_key = NA_character_) # as attributes
expect_equal(moxi_fields(round_trip(z), "result"), part)
f <- temp_moxi() # to a file
moxi_write(x, f)
moxi_add_axis(f, "result", part, role = "other", keys = c(subject = NA, time = NA))
expect_equal(moxi_fields(moxi_read(f), "result"), part)
x$attributes$subject_key <- NA_character_ # of the file: no key
expect_equal(moxi_keys(round_trip(x)), c(time = "date"))

# batches: text, a factor, a table of them, and numbers, which become text
runs <- c("r1", "r1", "r2", NA)
for (run in list(runs, factor(runs), factor(runs, levels = c("r2", "r1")))) {
  y <- round_trip(moxi_new(samples = cbind(samples, run = run, stringsAsFactors = FALSE), keys = c(keys, batch = "run")))
  expect_equal(moxi_keys(y), c(keys, batch = "run"))
  expect_equal(moxi_fields(y)$run, run)
}
x <- moxi_new(samples = cbind(samples, run = c(1, 1, 100000, NA)), keys = c(batch = "run"))
expect_identical(x$axes$sample$fields$run, c("1", "1", "100000", NA))
expect_identical(moxi_fields(round_trip(x))$run, c("1", "1", "100000", NA))
x <- moxi_new(samples = samples)
x <- moxi_add_axis(x, "run", data.frame(machine = c("a", "b"), row.names = c("r1", "r2"), stringsAsFactors = FALSE), role = "other")
x$axes$sample$fields$run <- moxi_ref(runs, "run")
moxi_keys(x) <- c(batch = "run")
expect_identical(moxi_fields(round_trip(x))$run, runs)
bad <- function (v, message = "batches are text, a factor or references") expect_error(
  moxi_write(moxi_new(samples = structure(list(run = v), row.names = letters[1:2], class = "data.frame"), subjects = c("p", "q"), keys = c(batch = "run")), temp_moxi()), message)
bad(day + 0:1)
bad(c(TRUE, FALSE))
bad(moxi_ref(c("p", "q"), "subject"))
bad(c(1.5, 2), "whole numbers")
x <- moxi_new(samples = data.frame(run = "r1", row.names = "a"), keys = c(batch = "run")) # an axis without it
x <- moxi_add_axis(x, "test", data.frame(run = 0.5, row.names = "t"), role = "other", keys = c(batch = NA))
expect_equal(moxi_fields(round_trip(x), "test")$run, 0.5)

# references of any kind
x <- moxi_new(samples = c("a", "b"))
x <- moxi_add_axis(x, "tag", c("t1", "t2"), role = "other")
x$axes$sample$fields$tags <- moxi_ref(list(c("t2", "t1"), NULL), "tag")
y <- round_trip(x)
expect_identical(y$axes$sample$fields$tags, list(structure(2:1, moxi_ref = "tag"), NULL))
expect_identical(moxi_fields(y)$tags, list(c("t2", "t1"), NULL))
expect_identical(moxi_fields(x)$tags, list(c("t2", "t1"), NULL))
x$axes$sample$fields$tags <- moxi_ref(c("t2", "t9"), "tag")
expect_error(moxi_write(x, temp_moxi()), "'t9' is not on the axis 'tag'")
expect_error(moxi_ref(1.5, "tag"), "whole numbers")
expect_error(moxi_ref("a", NA), "one axis")

# what is refused
refuse <- function (x, message) expect_error(moxi_write(x, temp_moxi()), message, class = "moxi_usage")
base <- moxi_new(samples = samples, keys = keys)
x <- base; x$axes$sample$fields$date <- NULL
refuse(x, "the key 'time' is 'date', and no axis")
x <- base; x$axes$sample$attributes$time_key <- "when"
refuse(x, "no field of that name")
x <- base; x$axes$sample$fields$date <- "today"
refuse(x, "times are Date, POSIXct, numbers or a factor, and this is character")
x <- base; x$axes$sample$fields$subject <- structure(rep(1L, 4), moxi_ref = "sample")
refuse(x, "role 'subject'")
x <- base; x$attributes$subject_key <- c("subject", "site")
refuse(x, "one string")
x <- moxi_new(samples = "a", subjects = "b"); x$axes$subject$role <- "event"
refuse(x, "the role must be")
x <- base; x$axes$sample$role <- "other"
refuse(x, "role 'sample'")
expect_error(moxi_new(samples = samples, keys = c(time_end = "date")), "'subject', 'time', 'batch'")
expect_error(moxi_new(samples = samples, keys = "subject"), "keys have the names")
expect_error(moxi_new(samples = samples, keys = list(subject = 1)), "name of one column")
expect_error(moxi_add_axis(base, "e", data.frame(x = 1, row.names = "1"), role = "other", keys = c(subject = "y")), "no field 'y'")
expect_error(moxi_keys(base, "x"), "no axis named")
expect_error(moxi_add_axis(moxi_new(samples = "a"), "medication", "b", role = "event"))
x <- moxi_add_axis(moxi_new(samples = samples), "subject", "b", role = "other")
expect_error({ moxi_keys(x) <- keys }, "the name 'subject' is taken")
