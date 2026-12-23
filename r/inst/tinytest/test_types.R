source("helper.R")

x <- full_object()
y <- round_trip(x)
s <- x$axes$sample$fields
r <- y$axes$sample$fields

# every column comes back as it was, with its type
expect_identical(names(r), names(s))
expect_identical(row.names(r), row.names(s))
for (n in names(s)) expect_identical(r[[n]], s[[n]], info = n)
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

# the stored type is kept only where the writer would pick another
hints <- vapply(r, function (v) paste(attr(v, "moxi_type"), collapse = " "), "")
expect_equal(names(hints)[hints != ""], c("int64", "uint32", "uint64", "wide", "low", "float32", "coded", "best", "singles"))

# a hint that does not fit any more is dropped
z <- moxi_new(samples = c("a", "b"))
z$axes$sample$fields$n <- moxi_type(1:2, "uint8")
z$axes$sample$fields$n[2] <- 300L
z$axes$sample$fields$f <- moxi_type(c(0.5, 1), "float32")
z$axes$sample$fields$f[2] <- 0.1
back <- moxi_fields(round_trip(z))
expect_identical(back$n, c(1L, 300L))
expect_identical(back$f, c(0.5, 0.1))

# moxi_type()
expect_identical(attr(moxi_type(1:2, "float64"), "moxi_type"), "float64")
expect_true(is.double(moxi_type(1:2, "float64")))
expect_error(moxi_type(c(1, 300), "uint8"), "cannot hold")
expect_error(moxi_type(-1L, "uint64"), "cannot hold")
expect_error(moxi_type(0.5, "int32"), "cannot hold")
expect_error(moxi_type(1e300, "float32"), "too large")
expect_error(moxi_type(1, "int128"), "unknown type")
expect_error(moxi_type("a", "int8"), "cannot hold")
expect_error(moxi_type(factor(seq_len(300)), "uint8"), "cannot hold")

# a type that only the attributes of a vector show survives in a list
expect_identical(attributes(r$kinds[[1L]]), attributes(s$kinds[[1L]]))

# many levels: wider codes
big <- moxi_new(samples = paste0("s", 1:300))
big$axes$sample$fields$f <- factor(paste0("level", 1:300))
b <- round_trip(big)
expect_true(same(b, round_trip(b)))
expect_identical(moxi_fields(b)$f, big$axes$sample$fields$f)

# latin1 text becomes UTF-8, an NA level becomes a missing value
z <- moxi_new(samples = c("a", "b"))
z$axes$sample$fields$l <- c("caf\xe9", "x")
Encoding(z$axes$sample$fields$l) <- "latin1"
z$axes$sample$fields$f <- addNA(factor(c("u", NA)))
back <- moxi_fields(round_trip(z))
expect_identical(back$l, c(paste0("caf", e_acute), "x"))
expect_equal(Encoding(back$l[[1L]]), "UTF-8")
expect_identical(back$f, factor(c("u", NA)))

# integers of 2^53 and more: a warning
z$axes$sample$fields <- data.frame(n = moxi_type(c(2^60, 1), "int64"), row.names = c("a", "b"))
expect_warning(back <- round_trip(z), "2\\^53")
expect_identical(as.vector(moxi_fields(back)$n), c(2^60, 1))

# dates and times
z$axes$sample$fields <- data.frame(d = as.Date(c(0.75, NaN), origin = "1970-01-01"), row.names = c("a", "b"))
z$axes$sample$fields$t <- as.POSIXlt(c("2020-06-01 12:00:00", NA), tz = "America/New_York")
back <- moxi_fields(round_trip(z))
expect_identical(back$d, as.Date(c("1970-01-01", NA)))
expect_identical(back$t, as.POSIXct(c("2020-06-01 16:00:00", NA), tz = "UTC"))
times <- as.POSIXct(c(4102444800.123457, -5000000000.654321), origin = "1970-01-01", tz = "UTC")
z$axes$sample$fields <- data.frame(t = times, row.names = c("a", "b"))
expect_identical(moxi_fields(round_trip(z))$t, times)

# what cannot be stored is refused
refuse <- function (column, pattern) {
  z <- moxi_new(samples = c("a", "b"))
  z$axes$sample$fields$bad <- column
  expect_error(moxi_write(z, temp_moxi()), pattern)
}
refuse(c(1i, 2i), "complex")
refuse(as.raw(1:2), "raw")
refuse(as.difftime(c(1, 2), units = "mins"), "difftime")
refuse(list(1L, "a"), "same type")
refuse(list(factor("a"), factor("b")), "same levels")
refuse(as.Date(c(Inf, 1), origin = "1970-01-01"), "infinite")
refuse(I(matrix(1:4, 2)), "matrix")
refuse(structure(c(1L, 3L), moxi_ref = "sample"), "out of range for its axis")
refuse(structure(c(1L, 2L), moxi_ref = "nothing"), "no axis")
