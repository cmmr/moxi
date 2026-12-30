# Subjects, events and the structural keys (sections 8.1, 15.1 and 15.7 of the specification).

library(moxi)
source("helper.R", local = TRUE)

ids     <- function (df, ids) structure(df, row.names = ids)
day     <- as.Date("2026-01-05")
samples <- ids(data.frame(
  subject = c("anna", "anna", "ben", NA), date = day + c(0, 30, 1, NA), site = "gut", stringsAsFactors = FALSE), paste0("s", 1:4))
meds <- data.frame(
  subject = c("anna", "ben", "anna"), drug = moxi_ref(c("D2", "D1", NA), "drug"), date = day - 1:3,
  end = c(day, NA, day), dose = c(0.5, 250, 1), stringsAsFactors = FALSE)
drugs <- ids(data.frame(class = c("antibiotic", NA), stringsAsFactors = FALSE), c("D1", "D2"))
keys  <- c(subject = "subject", time = "date")

x <- moxi_new(samples = samples, keys = keys, subjects = ids(data.frame(sex = factor(c("f", "m", NA))), c("ben", "anna", "carl")))
x <- moxi_add_axis(x, "medication", meds, role = "event", keys = c(time_end = "end"))
x <- moxi_add_axis(x, "drug", drugs, role = "other")
expect_equal(vapply(x$axes, `[[`, "", "role"), c(sample = "sample", subject = "subject", medication = "event", drug = "other"))
expect_equal(row.names(x$axes$medication$fields), paste0("medication:", 1:3))
expect_identical(x$axes$sample$fields$subject, structure(c(2L, 2L, 1L, NA), moxi_ref = "subject"))
expect_equal(moxi_keys(x), keys)
expect_equal(moxi_keys(x, "medication"), c(subject = "subject", time = "date", time_end = "end"))
expect_equal(moxi_keys(x, "drug"), structure(character(), names = character()))
expect_equal(moxi_fields(x)$subject, samples$subject)
expect_equal(moxi_fields(x, "medication")$drug, c("D2", "D1", NA))

y <- round_trip(x)
expect_equal(y$version, "0.3")
expect_equal(lapply(y$axes, `[[`, "role"), lapply(x$axes, `[[`, "role"))
expect_equal(y$attributes[c("subject_key", "time_key")], list(subject_key = "subject", time_key = "date"))
expect_equal(y$axes$medication$attributes, list(time_end_key = "end"))
expect_identical(y$axes$medication$fields$drug, structure(c(2L, 1L, NA), moxi_ref = "drug"))
expect_equal(moxi_fields(y), samples)
expect_equal(moxi_fields(y, "medication"), ids(transform(meds, drug = as.vector(drug)), paste0("medication:", 1:3)))
expect_equal(moxi_fields(y, "medication", ids = FALSE), y$axes$medication$fields)
expect_true(same(y, round_trip(y)))
expect_true(any(grepl("keys: subject = subject, time = date", format(y), fixed = TRUE)))
expect_equal(moxi_info(local({ f <- temp_moxi(); moxi_write(x, f); f }))$axes$role, c("sample", "subject", "event", "other"))

# without a table of the subjects, one is made and grows
x <- moxi_new(samples = samples, keys = keys)
expect_equal(row.names(x$axes$subject$fields), c("anna", "ben"))
expect_equal(length(x$axes$subject$fields), 0L)
x <- moxi_add_axis(x, "symptom", data.frame(subject = factor(c("carl", "ben")), date = day), role = "event")
expect_equal(row.names(x$axes$subject$fields), c("anna", "ben", "carl"))
expect_equal(moxi_fields(round_trip(x), "symptom")$subject, c("carl", "ben"))
# one that has fields does not
x$axes$subject$fields$age <- 1:3
expect_error(moxi_add_axis(x, "more", data.frame(subject = "dora", date = day), role = "event"), "'dora' is not on the axis 'subject'")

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
x <- moxi_add_axis(x, "rain", data.frame(subject = moxi_ref("pond", "site"), date = day), role = "event")
expect_equal(moxi_fields(round_trip(x), "rain")$subject, "pond")
expect_error(moxi_add_axis(x, "snow", data.frame(subject = "pond", date = day), role = "event"), "several axes of subjects")

# events of samples, and keys of an axis that differ
x <- moxi_new(samples = c("a", "b"), keys = c(sample = "of"))
x <- moxi_add_axis(x, "biopsy", data.frame(of = c("b", "b"), stage = 1:2), role = "event")
x <- moxi_add_axis(x, "scan", data.frame(sample = "a", of = "above"), role = "event", keys = c(sample = "sample"))
y <- round_trip(x)
expect_equal(moxi_fields(y, "biopsy")$of, c("b", "b"))
expect_equal(moxi_fields(y, "scan"), ids(data.frame(sample = "a", of = "above", stringsAsFactors = FALSE), "scan:1"))
expect_equal(moxi_keys(y, "scan"), c(sample = "sample"))

# a start and an end are stored as one type
times <- function (from, to) {
  x <- moxi_new(samples = "s", subjects = "p", keys = c(subject = "p", time = "from", time_end = "to"))
  y <- round_trip(moxi_add_axis(x, "e", data.frame(p = "p", from = from, to = to), role = "event"))
  y$axes$e$fields[c("from", "to")]
}
expect_identical(times(c(1L, 200L), c(3L, 300L))$to, c(3L, 300L))
expect_identical(times(c(0L, 200L), c(-3L, 300L))$from, c(0L, 200L))
expect_identical(times(c(1L, 200L), c(3.5, 300))$from, c(1, 200))
expect_identical(times(c(1L, 200L), NA)$to, c(NA_integer_, NA_integer_))
expect_identical(times(day + 0:1, NA)$to, as.Date(c(NA, NA)))
expect_identical(times(fixed_time, fixed_time)$to, fixed_time)
expect_identical(times(ordered(c("a", "b")), ordered(c("b", "b"), c("a", "b")))$to, ordered(c("b", "b"), c("a", "b")))
expect_error(times(day, fixed_time), "not of the same type", class = "moxi_usage")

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
x <- base; x$axes$sample$attributes$sample_key <- "subject"
refuse(x, "reference to the samples")
x <- moxi_new(samples = "a", attributes = list(time_end_key = "end")); x$axes$sample$fields$end <- 1
refuse(x, "no field for 'time'")
refuse(moxi_add_axis(base, "e", data.frame(x = 1), role = "event"), "must belong to a subject or a sample")
x <- base; x$attributes$subject_key <- c("subject", "site")
refuse(x, "one string")
x <- base; x$axes$sample$role <- "event"
refuse(x, "role 'sample'")
expect_error(moxi_new(samples = samples, keys = c(who = "subject")), "'subject', 'time'")
expect_error(moxi_new(samples = samples, keys = "subject"), "keys have the names")
expect_error(moxi_new(samples = samples, keys = list(subject = 1)), "name of one column")
expect_error(moxi_add_axis(base, "e", data.frame(x = 1), role = "event", keys = c(subject = "y")), "no field 'y'")
expect_error(moxi_keys(base, "x"), "no axis named")
expect_error(moxi_add_axis(moxi_new(samples = "a"), "subject", "b", role = "patient"))
x <- moxi_add_axis(moxi_new(samples = samples), "subject", "b", role = "other")
expect_error({ moxi_keys(x) <- keys }, "the name 'subject' is taken")
