source("helper.R")

x <- full_object()
y <- round_trip(x)
s <- x$axes$samples$fields
r <- y$axes$samples$fields

# every column comes back as it was, with its type; but float32 as plain doubles
expect_identical(names(r), names(s))
expect_identical(row.names(r), row.names(s))
for (n in names(s)) {
  v <- s[[n]]
  if (identical(attr(v, "moxi_type"), "float32")) attr(v, "moxi_type") <- NULL
  expect_identical(r[[n]], v, info = n)
}
expect_true(same(y, round_trip(y)))
expect_true(same(y, round_trip(y, level = NA)))
expect_true(same(y, round_trip(y, chunk_entries = 1)))

# identical() does not tell zeros apart, nor all kinds of NaN
expect_equal(1 / r$float64[[6L]], -Inf)
expect_equal(1 / r$float32[[6L]], -Inf)
expect_true(is.nan(r$float64[[3L]]))
expect_false(is.nan(r$float64[[2L]]))
expect_true(is.nan(r$singles[[1L]][[2L]]))
expect_false(is.nan(r$singles[[4L]]))
expect_identical(r$float32[[1L]], 0.100000001490116119384765625)
expect_true(is.na(r$na_text[[2L]]))
expect_identical(r$na_text[[1L]], "NA")
expect_equal(Encoding(r$text[[3L]]), "UTF-8")
expect_identical(is.na(r$tags[[1L]]), c(FALSE, TRUE))

# integers that do not fit in an R integer say that they are integers
hints <- vapply(r, function (v) paste(attr(v, "moxi_type"), collapse = " "), "")
expect_equal(hints[hints != ""], c(int64 = "integer", uint32 = "integer", uint64 = "integer", low = "integer", large = "integer"))

# the kind of numbers is that of the vector and not of its values
kinds <- list(
  small = 1:3, above_16_bit = c(1L, 70000L, NA), largest = c(0L, .Machine$integer.max, 1L), negative = c(-.Machine$integer.max, NA, 1L),
  all_missing = rep(NA_integer_, 3L), whole = c(1, 2, 3), whole_large = c(1, 2^31, 2^40), whole_negative = c(-1, NA, 0),
  fractions = c(0.5, 1, 2), all_missing_double = rep(NA_real_, 3L), beyond = moxi_type(c(2^31, 1, NA), "integer"))
z <- moxi_new(samples = c("a", "b", "c"))
for (n in names(kinds)) z$axes$samples$fields[[n]] <- kinds[[n]]
file <- temp_moxi()
moxi_write(z, file)
back <- moxi_fields(moxi_read(file))
for (n in names(kinds)) expect_identical(back[[n]], kinds[[n]], info = n)
stored <- vapply(.Call(moxi:::C_moxi_r_directory, file, FALSE, 0L)$fields, `[[`, "", "type")
expect_equal(stored, c("uint8", "uint32", "uint32", "int32", "uint8", "float64", "float64", "float64", "float64", "float64", "uint32"))
z$attributes <- c(list(title = "x"), stats::setNames(kinds, paste0("test:", names(kinds))))
expect_identical(round_trip(z)$attributes[paste0("test:", names(kinds))], z$attributes[-1L])

# a wish that does not fit any more is dropped
z <- moxi_new(samples = c("a", "b"))
z$axes$samples$fields$n <- moxi_type(c(1, 2), "integer")
z$axes$samples$fields$n[2] <- 0.5
z$axes$samples$fields$f <- moxi_type(c(0.5, 1), "float32")
z$axes$samples$fields$f[2] <- 0.1
back <- moxi_fields(round_trip(z))
expect_identical(back$n, c(1, 0.5))
expect_identical(back$f, c(0.5, 0.1))

# moxi_type()
expect_identical(moxi_type(1:2, "integer"), 1:2)
expect_identical(attr(moxi_type(c(1, 2), "integer"), "moxi_type"), "integer")
expect_true(is.double(moxi_type(1:2, "float32")))
expect_identical(attr(moxi_type(list(1, NULL), "integer"), "moxi_type"), "integer")
expect_error(moxi_type(c(1, 0.5), "integer"), "not all integers")
expect_error(moxi_type(c(1, NaN), "integer"), "not all integers")
expect_error(moxi_type(c(-1, 2^63), "integer"), "not all integers")
expect_error(moxi_type(1e300, "float32"), "too large")
expect_error(moxi_type(1, "int8"), "must be")
expect_error(moxi_type("a", "integer"), "only numbers")
expect_error(moxi_type(factor("a"), "integer"), "only numbers")
z$axes$samples$fields$n <- structure(c(1, 2), moxi_type = "uint8")
expect_error(moxi_write(z, temp_moxi()), "`moxi_type` must be")
z$axes$samples$fields$n <- NULL

# a type that only the attributes of a vector show survives in a list
expect_identical(attributes(r$kinds[[1L]]), attributes(s$kinds[[1L]]))

# many levels: wider codes
big <- moxi_new(samples = paste0("s", 1:300))
big$axes$samples$fields$f <- factor(paste0("level", 1:300))
b <- round_trip(big)
expect_true(same(b, round_trip(b)))
expect_identical(moxi_fields(b)$f, big$axes$samples$fields$f)

# latin1 text becomes UTF-8, an NA level becomes a missing value
z <- moxi_new(samples = c("a", "b"))
z$axes$samples$fields$l <- c("caf\xe9", "x")
Encoding(z$axes$samples$fields$l) <- "latin1"
z$axes$samples$fields$f <- addNA(factor(c("u", NA)))
back <- moxi_fields(round_trip(z))
expect_identical(back$l, c(paste0("caf", e_acute), "x"))
expect_equal(Encoding(back$l[[1L]]), "UTF-8")
expect_identical(back$f, factor(c("u", NA)))

# integers of 2^53 and more: a warning
z$axes$samples$fields <- data.frame(n = moxi_type(c(2^60, 1), "integer"), row.names = c("a", "b"))
expect_warning(back <- round_trip(z), "2\\^53")
expect_identical(as.vector(moxi_fields(back)$n), c(2^60, 1))

# dates and times
z$axes$samples$fields <- data.frame(d = as.Date(c(0.75, NaN), origin = "1970-01-01"), row.names = c("a", "b"))
z$axes$samples$fields$t <- as.POSIXlt(c("2020-06-01 12:00:00", NA), tz = "America/New_York")
back <- moxi_fields(round_trip(z))
expect_identical(back$d, as.Date(c("1970-01-01", NA)))
expect_identical(back$t, as.POSIXct(c("2020-06-01 16:00:00", NA), tz = "UTC"))
times <- as.POSIXct(c(4102444800.123457, -5000000000.654321), origin = "1970-01-01", tz = "UTC")
z$axes$samples$fields <- data.frame(t = times, row.names = c("a", "b"))
expect_identical(moxi_fields(round_trip(z))$t, times)

# what cannot be stored is refused
refuse <- function (column, pattern) {
  z <- moxi_new(samples = c("a", "b"))
  z$axes$samples$fields$bad <- column
  expect_error(moxi_write(z, temp_moxi()), pattern)
}
refuse(c(1i, 2i), "complex")
refuse(as.raw(1:2), "raw")
refuse(as.difftime(c(1, 2), units = "mins"), "difftime")
refuse(list(1L, "a"), "same type")
refuse(list(list(1L), NULL), "lists of lists")
refuse(list(factor("a"), factor("b")), "same levels")
refuse(as.Date(c(Inf, 1), origin = "1970-01-01"), "infinite")
refuse(I(matrix(1:4, 2)), "matrix")
refuse(structure(c(1L, 3L), moxi_ref = "samples"), "out of range for its axis")
refuse(structure(c(1L, 2L), moxi_ref = "nothing"), "no axis")
