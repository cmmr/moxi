# Subjects and other tables (sections D8.1 and U7.2 of the specification).

library(moxi)
source("helper.R", local = TRUE)

ids     <- function (df, ids) structure(df, row.names = ids)
day     <- as.Date("2026-01-05")
samples <- ids(data.frame(
  subject = c("anna", "anna", "ben", NA), date = day + c(0, 30, 1, NA), site = "gut", stringsAsFactors = FALSE), paste0("s", 1:4))
meds <- data.frame(
  subject = moxi_ref(c("anna", "ben", "anna"), "subjects"), drug = moxi_ref(c("D2", "D1", NA), "drugs"), date = day - 1:3,
  dose = c(0.5, 250, 1), row.names = c("M1", "M2", "M3"), stringsAsFactors = FALSE)
drugs <- ids(data.frame(class = c("antibiotic", NA), stringsAsFactors = FALSE), c("D1", "D2"))

x <- moxi_new(samples = samples)
x <- moxi_add_axis(x, "subjects", ids(data.frame(sex = factor(c("f", "m", NA))), c("ben", "anna", "carl")), feature = FALSE)
x <- moxi_add_ref(x, "subject", to = "subjects")
x <- moxi_add_axis(x, "medications", meds, feature = FALSE)
x <- moxi_add_axis(x, "drugs", drugs, feature = FALSE)
expect_equal(vapply(x$axes, `[[`, NA, "feature"), c(samples = FALSE, subjects = FALSE, medications = FALSE, drugs = FALSE))
expect_identical(x$axes$samples$fields$subject, structure(c(2L, 2L, 1L, NA), moxi_ref = "subjects"))
expect_equal(moxi_fields(x)$subject, samples$subject)
expect_equal(moxi_fields(x, "medications")$drug, c("D2", "D1", NA))

y <- round_trip(x)
expect_equal(y$version, "0.3")
expect_equal(lapply(y$axes, `[[`, "feature"), lapply(x$axes, `[[`, "feature"))
expect_identical(y$axes$medications$fields$drug, structure(c(2L, 1L, NA), moxi_ref = "drugs"))
expect_equal(moxi_fields(y), samples)
expect_equal(moxi_fields(y, "medications"), transform(meds, subject = as.vector(subject), drug = as.vector(drug)))
expect_equal(moxi_fields(y, "medications", ids = FALSE), y$axes$medications$fields)
expect_true(same(y, round_trip(y)))
expect_equal(moxi_info(local({ f <- temp_moxi(); moxi_write(x, f); f }))$axes$feature, rep(FALSE, 4))

# subject_key and the like are names that the format does not register
x <- moxi_new(samples = samples, attributes = list(subject_key = "nothing", time_key = c(1.5, 2)))
x$axes$samples$attributes$batch_key <- 7L
y <- round_trip(x)
expect_equal(y$attributes[c("subject_key", "time_key")], x$attributes[c("subject_key", "time_key")])
expect_equal(y$axes$samples$attributes, list(batch_key = 7L))
expect_equal(y$axes$samples$fields$subject, samples$subject)

# references of any kind
x <- moxi_new(samples = c("a", "b"))
x <- moxi_add_axis(x, "tag", c("t1", "t2"), feature = FALSE)
x$axes$samples$fields$tags <- moxi_ref(list(c("t2", "t1"), NULL), "tag")
y <- round_trip(x)
expect_identical(y$axes$samples$fields$tags, list(structure(2:1, moxi_ref = "tag"), NULL))
expect_identical(moxi_fields(y)$tags, list(c("t2", "t1"), NULL))
expect_identical(moxi_fields(x)$tags, list(c("t2", "t1"), NULL))
x$axes$samples$fields$tags <- moxi_ref(c("t2", "t9"), "tag")
expect_error(moxi_write(x, temp_moxi()), "'t9' is not on the axis 'tag'")
expect_error(moxi_ref(1.5, "tag"), "whole numbers")
expect_error(moxi_ref("a", NA), "one axis")

# what is refused
refuse <- function (x, message) expect_error(moxi_write(x, temp_moxi()), message, class = "moxi_usage")
x <- moxi_add_axis(moxi_new(samples = "a"), "subjects", "b", feature = FALSE); x$axes$subjects$feature <- "yes"
refuse(x, "`feature` must be TRUE or FALSE")
x <- moxi_new(samples = samples); x$axes$samples$feature <- TRUE
refuse(x, "the first axis holds the samples")
x <- moxi_new(samples = samples); x$axes$samples$fields$subject <- moxi_ref(samples$subject, "nowhere")
refuse(x, "nowhere")
expect_error(moxi_add_axis(moxi_new(samples = "a"), "medications", "b", role = "other"))
