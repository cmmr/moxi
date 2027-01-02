source("helper.R")

counts <- matrix(c(5L, 0L, 3L, 0L, 9L, NA), 2, dimnames = list(c("s1", "s2"), c("a", "b", "c")))
taxa   <- data.frame(Phylum = c("P1", "P1", NA), Genus = c("G1", NA, NA), row.names = c("c", "a", "b"), stringsAsFactors = FALSE)

# plain matrices
file <- temp_moxi()
hash <- moxi_write(counts, file)
x <- moxi_read(file)
expect_equal(hash, x$sha256)
expect_identical(moxi_matrix(x), counts)
expect_equal(names(x$axes), c("samples", "features"))
expect_true(grepl("^moxi \\(R\\) [0-9.]+ \\(moxi-c [0-9.]+\\)$", x$attributes$file_writer))
expect_true(abs(as.numeric(x$attributes$file_written) - as.numeric(Sys.time())) < 600)

# several matrices: the samples are their union
other <- matrix(c(0.5, 1.5), 1, dimnames = list("s3", c("p1", "p2")))
x <- moxi_new(list(rna = counts, protein = other), features = list(rna = taxa), taxonomy = list(rna = names(taxa)))
expect_equal(row.names(moxi_fields(x)), c("s1", "s2", "s3"))
expect_equal(row.names(moxi_fields(x, "rna_cols")), c("c", "a", "b"))
y <- round_trip(x)
expect_identical(moxi_matrix(y, "rna"), counts)
expect_identical(moxi_matrix(y, "protein"), other)
expect_identical(moxi_hierarchy(y), taxa)
expect_error(moxi_new(list(rna = counts, protein = other), features = taxa), "named list")
expect_error(moxi_new(list(rna = counts), features = list(dna = taxa)), "names of matrices")
expect_error(moxi_new(unname(counts)), "sample names")
expect_error(moxi_new(counts, samples = "s1"), "not on the axis")
expect_error(moxi_new(counts, samples = data.frame(age = 1:2)), "row names")
expect_error(moxi_new(list(counts)), "no name")

# hierarchies
x <- moxi_new(samples = "s")
x <- moxi_add_axis(x, "f", data.frame(p = c(0.5, 1), row.names = c("a", "b")), feature = TRUE)
ranks <- data.frame(Phylum = c("", "P"), Genus = factor(c("", "G")), row.names = c("b", "a"), stringsAsFactors = FALSE)
y <- moxi_add_hierarchy(x, ranks, confidence = c("p", NA), attributes = list(source = "SILVA"))
y <- round_trip(y)
expect_identical(moxi_hierarchy(y)$Phylum, c("P", NA))
expect_identical(as.character(moxi_hierarchy(y)$Genus), c("G", NA))
expect_identical(y$hierarchies$hierarchy1, list(axis = "f", levels = c("Phylum", "Genus"), confidence = c("p", NA),
                                              attributes = list(source = "SILVA")))
expect_true(same(y, round_trip(y)))
expect_error(moxi_add_hierarchy(x, "Phylum"), "no field")
expect_error(moxi_add_hierarchy(y, "Phylum", name = "hierarchy1"), "already")
expect_equal(names(moxi_add_hierarchy(y, "Phylum")$hierarchies), c("hierarchy1", "hierarchy2"))
expect_error(moxi_add_hierarchy(y, data.frame(phylum = c("x", "y"), row.names = c("a", "b"))), "already has a field with the name of a level")
z <- moxi_add_hierarchy(x, "p")
expect_error(moxi_write(z, temp_moxi()), "level must be a string or enum")
z <- y
z$axes$f$fields$Phylum[2] <- ""
expect_error(moxi_write(z, temp_moxi()), "empty")

# the columns of the history that the format defines
steps <- function (...) {
  x <- moxi_new(matrix(1:2, 1L, dimnames = list("s", c("a", "b"))))
  x$history <- data.frame(..., stringsAsFactors = FALSE)
  x
}
hash <- strrep("0a", 32L)
s <- steps(
  time = as.POSIXct(c(0, NA), origin = "1970-01-01", tz = "UTC"), tool = c("x", NA), version = c("1.2", "2"), action = NA_character_,
  parameters = c("{}", NA), citations = I(list(c("10.1/a", "Person (2025) T; U"), NULL)), inputs = I(list(character(), c(hash, hash))),
  environment = c("{}", NA), duration = c(0.5, NA), tools = 1:2)
b <- round_trip(s)$history
expect_equal(names(b), names(s$history))
expect_equal(unclass(b$citations), unclass(s$history$citations))
expect_equal(unclass(b$inputs), unclass(s$history$inputs))
expect_equal(b[c("time", "tool", "version", "action", "duration", "tools")], s$history[c("time", "tool", "version", "action", "duration", "tools")])
b <- round_trip(steps(citations = I(list(NULL, NULL)), duration = 1:2))$history # nothing is known of one
expect_equal(unclass(b$citations), list(NULL, NULL))
expect_identical(b$duration, 1:2)
# (Not expect_error(fixed = TRUE): tinytest before 1.4 passes nothing on to grepl().)
wrong <- function (match, ...) {
  said <- tryCatch({ round_trip(steps(...)); NA_character_ }, error = conditionMessage)
  expect_true(!is.na(said) && grepl(match, said, fixed = TRUE), info = said)
}
wrong("history, field 'tool': the format wants a character vector", tool = factor("x"))
wrong("history, field 'version': the format wants a character vector", version = 1.2)
wrong("history, field 'action': the format wants a character vector", action = NA)
wrong("history, field 'time': the format wants POSIXct times", time = "2025-01-01")
wrong("history, field 'time': the format wants POSIXct times", time = as.Date("2025-01-01"))
wrong("history, field 'citations': the format wants a list of character vectors", citations = "10.1/a")
wrong("history, field 'inputs': the format wants a list of character vectors", inputs = I(list(1:2)))
wrong("history, field 'inputs': every element must be the sha256 of a file", inputs = I(list("x.moxi")))
wrong("history, field 'environment': the format wants a character vector", environment = I(list("x")))
wrong("history, field 'duration': the format wants numbers", duration = "1 s")

# attributes on every kind of owner, single values and sequences
x <- full_object()
y <- round_trip(x)
owned <- function (x) list(
  x$attributes, x$axes$samples$attributes, x$axes$asv$attributes, x$axes$samples$field_info$int8$attributes,
  x$history_info$tool$attributes, x$matrices$counts$row_field_info$run$attributes, x$matrices$counts$attributes,
  x$matrices$intensity$attributes, x$trees$tree1$attributes, x$hierarchies$hierarchy1$attributes)
before <- owned(x)
after  <- owned(y)
after[[1L]]$file_written <- after[[1L]]$file_writer <- NULL
for (i in seq_along(before)) expect_identical(after[[i]], before[[i]][order(names(before[[i]]), method = "radix")], info = i)
expect_identical(y$attributes$data_owner, "One Lab")
expect_inherits(y$attributes$`test:one`, "AsIs")
expect_identical(y$axes$samples$field_info$int8$reason, x$axes$samples$field_info$int8$reason)
expect_identical(y$history, x$history)
expect_identical(y$history_info, x$history_info)
expect_identical(y$matrices$counts$row_fields$run_date, x$matrices$counts$row_fields$run_date)
for (m in setdiff(names(x$matrices), "counts")) expect_identical(moxi_matrix(y, m), moxi_matrix(x, m), info = m)
expect_equal(moxi_matrix(y, "counts"), moxi_matrix(x, "counts")) # 70000 needs uint32, which is double in R

# what the format says about its own keys
refuse <- function (x, pattern) expect_error(moxi_write(x, temp_moxi()), pattern)
with <- function (...) { x <- moxi_new(counts); x$attributes <- list(...); x }
moxi_write(with(project = "x", `Any Key (1)` = 5L, Title = "t", default_x = "not the default"), file)
back <- moxi_read(file)$attributes
expect_equal(back[["project"]], "x")
expect_equal(back[["Any Key (1)"]], 5L)
expect_equal(back[["Title"]], "t")
expect_equal(moxi_matrix(file), counts)
refuse(with(`a\tb` = "x"), "control character")
refuse(with(title = 5), "one string")
refuse(with(title = c("a", "b")), "one string")
refuse(with(data_owner = 1), "character vector")
refuse(with(identifier = ""), "empty")
refuse(with(derived_from = "abc"), "sha256")
refuse(with(sha256 = "abc"), "sha256")
refuse(with(title = NULL, "x"), "name")
x <- moxi_new(list(a = counts))
x$matrices$a$attributes <- list(depth = "many")
refuse(x, "one number")
x$matrices$a$attributes <- list(depth = 1000, run_date = as.Date("2026-01-01"))
expect_identical(round_trip(x)$matrices$a$attributes, x$matrices$a$attributes)
x$matrices$a$row_fields <- data.frame(run_date = as.Date("2026-01-01") + 0:1, row.names = c("s1", "s2"))
refuse(x, "run_date")
x$matrices$a$attributes$run_date <- "yesterday"
refuse(x, "one Date")

# identity
x <- moxi_new(counts, attributes = list(identifier = "project 7", file_author = "Me", data_owner = "Us"))
expect_equal(moxi_write(x, file, file_written = fixed_time), moxi_write(x, file, file_written = fixed_time))
y <- moxi_read(file)
expect_identical(y$attributes$file_written, fixed_time)
moxi_write(y, file, file_writer = "other 2.0")
z <- moxi_read(file)
expect_equal(z$attributes$file_writer, "other 2.0")
expect_true(z$attributes$file_written > fixed_time)
expect_equal(z$attributes$identifier, "project 7")
d <- moxi_derive(y)
expect_equal(d$attributes$derived_from, y$sha256)
expect_null(d$attributes$file_author)
expect_null(d$sha256)
expect_equal(d$attributes[c("identifier", "data_owner")], y$attributes[c("identifier", "data_owner")])
moxi_write(d, file)
expect_equal(moxi_read(file)$attributes$derived_from, y$sha256)
expect_equal(moxi_derive(y, list(y, z))$attributes$derived_from, c(y$sha256, z$sha256))
expect_error(moxi_derive(x), "no hash")
expect_error(moxi_derive(x, "abc"), "64")

# names must differ, reasons must match
x <- moxi_new(list(a = counts))
expect_error(moxi_add_matrix(x, "a", counts), "already")
expect_error(moxi_add_axis(x, "a", "b"), "already")
expect_error(moxi_add_axis(x, "A", "b"), "there already is a matrix named 'a'; letter case does not tell two names apart")
expect_error(moxi_add_axis(x, "a_cols", "b"), "there already is an axis named 'a_cols'")
expect_error(moxi_add_matrix(x, "A_COLS", counts), "there already is an axis")
expect_error(moxi_add_matrix(x, "Sample", counts), "means the axis of the samples")
expect_error(moxi_add_axis(x, "A_attached_rows", "b"), "stands for the fields of one side of a matrix")
expect_error(moxi_add_matrix(moxi_add_axis(x, "m_attached_cols", "b"), "M", counts), "stands for the fields of one side of a matrix")
expect_error(moxi_add_matrix(x, "b", matrix(1, dimnames = list("s1", "new")), col_axis = "b"), "there already is a matrix named 'b'")
y <- moxi_add_axis(x, "tree1", data.frame(l = "u", row.names = "t"))
y <- moxi_add_hierarchy(y, "l", axis = "tree1")
expect_equal(names(y$hierarchies), "hierarchy1")
names(y$hierarchies) <- "A"
expect_error(moxi_write(y, temp_moxi()), "a matrix and a hierarchy have the same name but for letter case")
y <- x
y$axes$samples$fields <- data.frame(age = 1:2, Age = 1:2, row.names = c("s1", "s2"))
expect_error(moxi_write(y, temp_moxi()), "two fields of one owner have the same name but for letter case")
expect_error(moxi_add_axis(x, "b", c("u", "u")), "unique")
expect_error(moxi_add_axis(x, "b", c("u", "")), "unique")
expect_error(moxi_add_axis(x, "b", "u", feature = NA), "`feature` must be TRUE or FALSE")
expect_error(moxi_add_axis(x, "b", "u", feature = "yes"), "`feature` must be TRUE or FALSE")
x$axes$samples$fields$age <- c(1L, NA)
x$axes$samples$field_info$age$reason <- factor(c("not_provided", NA))
refuse(x, "not missing")
x$axes$samples$field_info$age$reason <- factor("not_provided")
refuse(x, "one element per row")
x$axes$samples$field_info$age$reason <- factor(c(NA, "not_provided"))
expect_identical(round_trip(x)$axes$samples$field_info, x$axes$samples$field_info)
x$axes$samples$fields$age <- NULL # what was said about the column is ignored
expect_equal(length(round_trip(x)$axes$samples$field_info), 0L)

# the name of the first axis, and what else means the samples
x <- moxi_new(samples = data.frame(age = 1:2, row.names = c("s1", "s2")))
expect_equal(names(x$axes), "samples")
for (name in c("sample", "samples", "Samples", "SAMPLE")) {
  expect_equal(moxi_fields(x, name)$age, 1:2)
  expect_error(moxi_add_axis(x, name, "a"), "there already is an axis named 'samples'")
}
y <- moxi_add_axis(x, "runs", data.frame(sample = c("s2", "s2"), row.names = c("r1", "r2"), stringsAsFactors = FALSE), feature = FALSE)
y <- moxi_add_ref(y, "sample", to = "Sample", axis = "runs")
y <- moxi_add_matrix(y, "d", matrix(c(0, 1, 1, 0), 2), row_axis = "SAMPLES", col_axis = "sample")
expect_equal(unlist(y$matrices$d[c("row_axis", "col_axis")], use.names = FALSE), c("samples", "samples"))
y$axes$runs$fields$again <- moxi_ref(c("s1", NA), "sample")
y$matrices$d$row_axis <- "Sample" # also what is changed in the object
z <- round_trip(y)
expect_equal(z$matrices$d$row_axis, "samples")
expect_equal(moxi_fields(z, "runs")[c("sample", "again")], data.frame(sample = c("s2", "s2"), again = c("s1", NA), row.names = c("r1", "r2"), stringsAsFactors = FALSE))
file <- temp_moxi()
moxi_write(x, file)
moxi_add_axis(file, "runs", "r1", feature = FALSE)
expect_error(moxi_add_axis(file, "Sample", "a"), "there already is an axis named 'samples'")
names(y$axes)[[1L]] <- "Samples"
expect_error(moxi_write(y, temp_moxi()), "is called 'samples'")
names(y$axes) <- c("samples", "SAMPLE")
expect_error(moxi_write(y, temp_moxi()), "no other can have such a name")
