source("helper.R")

ids <- paste0("s", 1:9)
fts <- paste0("f", 1:7)
base <- moxi_new(samples = ids)
base <- moxi_add_axis(base, "f", fts, feature = TRUE)

# writes one matrix and returns what is read, with the layout and the chunks
trip <- function (values, ..., chunk_entries = NULL, col_axis = "f") {
  file <- temp_moxi()
  x    <- moxi_add_matrix(base, "m", values, col_axis = col_axis, ...)
  moxi_write(x, file, chunk_entries = chunk_entries, file_written = fixed_time)
  info <- moxi_info(file)$matrices
  list(values = moxi_matrix(file), type = info$type, layout = info$layout, stored = info$n_stored, file = file,
       object = x)
}
fill <- function (x) matrix(x, 9L, 7L, dimnames = list(ids, fts))

set.seed(1)
few <- function (values) { v <- rep(values[[1L]], 63L); v[c(2, 9, 10, 33, 60)] <- values[-1L]; v }
cases <- list(
  bool    = few(c(FALSE, TRUE, TRUE, NA, TRUE, TRUE)),
  int8    = few(c(0L, -128L, 127L, NA, 1L, 2L)),
  int16   = few(c(0L, -129L, 127L, NA, 1L, 2L)),
  int32   = few(c(0L, -32769L, 127L, NA, 1L, .Machine$integer.max)),
  uint8   = few(c(0L, 255L, 1L, NA, 1L, 2L)),
  uint16  = few(c(0L, 65535L, 1L, NA, 1L, 2L)),
  uint32  = few(c(0L, 70000L, 1L, NA, 1L, 2L)),
  float64 = few(c(0, 0.1, NaN, NA, Inf, -1e300)))
for (type in names(cases)) for (dense in c(FALSE, TRUE)) for (chunk in list(NULL, 1, 10)) {
  v <- cases[[type]]
  if (dense) v[!is.na(v) & v == 0] <- if (is.logical(v)) TRUE else if (is.integer(v)) 1L else 1
  if (dense && type == "bool") v[5] <- FALSE
  got <- trip(fill(v), chunk_entries = chunk)
  tag <- paste(type, dense, chunk)
  expect_identical(got$values, fill(v), info = tag)
  expect_equal(got$type, type, info = tag)
  if (type != "bool" && type != "int8" && type != "uint8") expect_equal(got$layout, if (dense) "dense" else "sparse", info = tag)
}

# whole numbers in a matrix of doubles stay doubles, unless it says otherwise
whole <- fill(few(c(0, 1, 2, NA, 4, 5)))
got   <- trip(whole)
expect_equal(got$type, "float64")
expect_identical(got$values, whole)
got   <- trip(whole, type = "integer")
expect_equal(got$type, "uint8")
expect_identical(got$values, fill(few(c(0L, 1L, 2L, NA, 4L, 5L))))
# integers beyond those of R: doubles that know what they are, sparse and dense
for (v in list(few(c(0, 4294967295, 1, NA, 1, 2)), few(c(0, -4294967296, 1, NA, 1, 2)), few(c(1, 2^40, 1, NA, 1, 2)))) {
  for (chunk in list(NULL, 10)) {
    got <- trip(fill(v), type = "integer", chunk_entries = chunk)
    expect_equal(got$type, if (max(v, na.rm = TRUE) == 2^40) "uint64" else if (min(v, na.rm = TRUE) < 0) "int64" else "uint32")
    expect_identical(got$values, fill(v))
    y <- moxi_read(got$file)
    expect_identical(y$matrices$m$type, "integer")
    expect_true(same(y, round_trip(y)))
    moxi_write(y, got$file)
    expect_true(grepl("int", moxi_info(got$file)$matrices$type))
  }
}
got <- trip(fill(few(c(0, 0.1, NaN, NA, Inf, 5))), type = "float32")
expect_equal(got$type, "float32")
expect_equal(got$values, fill(few(c(0, 0.1, NaN, NA, Inf, 5))), tolerance = 1e-7)
expect_null(moxi_read(got$file)$matrices$m$type)
expect_error(trip(fill(0.5), type = "integer"), "not all integers")
expect_error(trip(fill(1L), type = "uint8"), "must be")
expect_error(trip(fill("a")), "numbers or logicals")

# a recorded type that does not fit any more
x <- got$object
x$matrices$m$values[1] <- 0.1
file <- temp_moxi()
moxi_write(x, file)
expect_equal(moxi_info(file)$matrices$type, "float64")

# a negative zero keeps its sign, in a dense matrix and in a sparse one
v <- fill(c(-0.0, seq(0.5, 31, by = 0.5)))
expect_equal(1 / trip(v)$values[[1L]], -Inf)
v <- fill(0); v[1] <- -0.0; v[2] <- 0.5
got <- trip(v)
expect_equal(got$layout, "sparse")
expect_equal(got$stored, 2)
expect_equal(1 / got$values[[1L]], -Inf)
expect_equal(1 / got$values[[3L]], Inf)

# rows and columns that are not all entries, in another order
part <- fill(1:63)[c(7, 2, 9), c(5, 1)]
got  <- trip(part, row_fields = data.frame(run = c("a", NA, "b"), stringsAsFactors = FALSE),
             col_fields = data.frame(kept = c(NA, TRUE)))
expect_identical(got$values, part)
y <- moxi_read(got$file)
expect_identical(y$matrices$m$row_fields, data.frame(run = c("a", NA, "b"), row.names = ids[c(7, 2, 9)], stringsAsFactors = FALSE))
expect_identical(y$matrices$m$col_fields, data.frame(kept = c(NA, TRUE), row.names = fts[c(5, 1)]))
expect_true(same(y, round_trip(y)))
expect_error(trip(`rownames<-`(part, c("s1", "s2", "x"))), "not on the axis")
expect_error(trip(`rownames<-`(part, c("s1", "s2", "s1"))), "twice")
expect_error(trip(unname(part)), "no names")
expect_identical(trip(unname(fill(1:63)))$values, fill(1:63))

# empty matrices
expect_identical(trip(fill(1L)[0, , drop = FALSE])$values, fill(1L)[0, , drop = FALSE])
expect_identical(trip(fill(1L)[, 0, drop = FALSE])$values, matrix(0L, 9, 0, dimnames = list(ids, NULL)))

# symmetric matrices
d <- as.matrix(dist(cbind(sin(1:9), cos(1:9)^2)))
dimnames(d) <- list(ids, ids)
got <- trip(d, col_axis = "samples")
expect_identical(got$values, d)
expect_equal(got$stored, 45)
expect_true(moxi_info(got$file)$matrices$symmetric)
expect_identical(trip(d, col_axis = "samples", chunk_entries = 4)$values, d)
band <- diag(9L)
band[cbind(c(1, 2, 5, 9), c(2, 1, 9, 5))] <- c(3, 3, NA, NA)
band <- band * 100000 # integers of 4 bytes, so that the sparse form is the smaller one
storage.mode(band) <- "integer"
dimnames(band) <- list(ids, ids)
for (chunk in list(NULL, 1, 3)) {
  got <- trip(band[9:1, 9:1], col_axis = "samples", chunk_entries = chunk)
  expect_equal(got$layout, "sparse")
  expect_identical(got$values, band[9:1, 9:1])
  expect_equal(got$stored, 11)
  expect_identical(trip(band[9:2, 9:2], col_axis = "samples", chunk_entries = chunk)$values, band[9:2, 9:2])
}
got <- trip(d, col_axis = "samples", symmetric = FALSE)
expect_equal(got$stored, 81)
expect_error(trip(fill(1:63)[1:7, ], col_axis = "f", symmetric = TRUE), "not symmetric")
x <- trip(d, col_axis = "samples")$object
x$matrices$m$values[1, 2] <- 100
expect_error(moxi_write(x, temp_moxi()), "marked as symmetric")
x <- moxi_add_matrix(base, "m", dist(`rownames<-`(cbind(1:9), ids)))
expect_equal(c(x$matrices$m$row_axis, x$matrices$m$col_axis), c("samples", "samples"))

# the same results in the memory layout of the file, and as compressed rows
for (v in list(d, band)) for (chunk in list(NULL, 4)) {
  file <- trip(v, col_axis = "samples", chunk_entries = chunk)$file
  expect_identical(.Call(moxi:::C_moxi_r_matrix, file, 0L, 1L), t(unname(v)))
}
for (v in list(fill(cases$uint16), fill(1:63), fill(cases$bool), fill(sqrt(1:63)))) for (chunk in list(NULL, 10)) {
  file <- trip(v, chunk_entries = chunk)$file
  expect_identical(.Call(moxi:::C_moxi_r_matrix, file, 0L, 1L), t(unname(v)))
  s <- .Call(moxi:::C_moxi_r_matrix, file, 0L, 2L)
  w <- matrix(if (is.logical(v)) FALSE else if (is.integer(v)) 0L else 0, 9, 7)
  w[cbind(rep(1:9, diff(s$p)), s$j + 1L)] <- s$x
  expect_identical(w, unname(v))
  s <- .Call(moxi:::C_moxi_r_matrix_rows, file, 0L, 3L, 3, 5) # rows 3 to 7 by column
  expect_identical(s$dim, c(5L, 7L))
  w[] <- vector(typeof(w), 1L)
  w[cbind(s$j + 3L, rep(1:7, diff(s$p)))] <- s$x
  expect_identical(w[3:7, ], unname(v)[3:7, ])
}

# an int32 matrix with -2^31, which R's integer cannot hold, in a later chunk
v <- matrix(as.double(1:63), 9, 7, dimnames = list(ids, fts))
v[8, 3] <- -2147483648
v[2, 2] <- NA
got <- trip(v, type = "integer", chunk_entries = 7)
expect_identical(got$values, v)
v[v != -2147483648] <- 0
v[2, 2] <- NA
got <- trip(v, type = "integer", chunk_entries = 7)
expect_equal(got$layout, "sparse")
expect_identical(got$values, v)

# some rows, from a file and from an object
for (v in list(d, band)) {
  got <- trip(v, col_axis = "samples", chunk_entries = 4)
  for (rows in list(1:9, 3:5, 9, c(7, 2, 9), c("s8", "s3"), integer())) {
    expect_identical(moxi_matrix(got$file, rows = rows), v[rows, , drop = FALSE])
    expect_identical(moxi_matrix(got$object, rows = rows), v[rows, , drop = FALSE])
  }
}
for (v in cases) for (chunk in list(NULL, 1, 10)) {
  got <- trip(fill(v), chunk_entries = chunk)
  for (rows in list(2:4, c(9, 1), 5)) expect_identical(moxi_matrix(got$file, rows = rows), fill(v)[rows, , drop = FALSE])
}
expect_error(moxi_matrix(got$file, rows = 10), "from 1 to 9")
expect_error(moxi_matrix(got$file, rows = 1.5), "from 1 to 9")
expect_error(moxi_matrix(got$file, rows = "s10"), "no row 's10'")
part <- fill(1:63)[c(7, 2, 9), c(5, 1)]
got  <- trip(part)
expect_identical(moxi_matrix(got$file, rows = c("s9", "s7")), part[c("s9", "s7"), ])
# whether a value fits an R integer is asked of the rows that are read
v <- fill(1:63) * 1000
v[9, 1] <- 2^31
got <- trip(v, type = "integer", chunk_entries = 7)
expect_true(is.double(moxi_matrix(got$file)))
expect_true(is.integer(moxi_matrix(got$file, rows = 1:8)))
expect_identical(moxi_matrix(got$file, rows = 1:8), `storage.mode<-`(v[1:8, ], "integer"))

# the default matrix
counts <- fill(1:63)
x <- moxi_add_matrix(base, "one", counts, col_axis = "f")
expect_identical(moxi_matrix(x), counts)
x <- moxi_add_matrix(x, "two", counts + 1L, col_axis = "f")
file <- temp_moxi()
moxi_write(x, file) # which does not set a default of its own: the first matrix is taken
expect_null(moxi_read(file)$attributes$default)
expect_identical(moxi_matrix(x), counts)
expect_identical(moxi_matrix(file), counts)
expect_equal(moxi_info(file)$default, "one")
expect_equal(summary(x)$default, "one")
expect_false(any(grepl(", default", c(format(x), format(moxi_info(file))), fixed = TRUE)))
expect_identical(moxi_matrix(file, "two"), counts + 1L)
expect_error(moxi_matrix(file, "three"), "no matrix 'three'")
x$attributes$default <- "two"
moxi_write(x, file)
expect_identical(moxi_matrix(x), counts + 1L)
expect_identical(moxi_matrix(file), counts + 1L)
expect_equal(moxi_info(file)$default, "two")
expect_equal(sum(grepl(", default", format(moxi_info(file)), fixed = TRUE)), 1L)
x$attributes$default <- "three"
expect_error(moxi_write(x, file), "name of a matrix")
expect_error(moxi_matrix(base), "no matrices")

# sparse matrices of the Matrix package
if (requireNamespace("Matrix", quietly = TRUE)) {
  v <- fill(as.double(cases$uint16))
  m <- Matrix::Matrix(v, sparse = TRUE)
  expect_equal(trip(m)$type, "float64")
  got <- trip(m, type = "integer")
  expect_equal(got$type, "uint16")
  expect_identical(got$values, fill(cases$uint16))
  y <- moxi_read(got$file, sparse = TRUE)
  expect_inherits(moxi_matrix(y), "dgCMatrix")
  expect_identical(as.matrix(moxi_matrix(y)), v)
  expect_identical(moxi_matrix(got$file, sparse = TRUE), moxi_matrix(y))
  moxi_write(y, got$file, file_written = fixed_time)
  expect_true(same(y, moxi_read(got$file, sparse = TRUE)))
  expect_equal(y$matrices$m$type, "integer") # that package has doubles only
  expect_equal(moxi_info(got$file)$matrices$type, "uint16")
  # other classes: triplets, patterns, logicals, symmetric, rows first
  expect_identical(trip(methods::as(m, "TsparseMatrix"), type = "integer")$values, got$values)
  expect_identical(trip(methods::as(m, "RsparseMatrix"), type = "integer")$values, got$values)
  expect_identical(trip(methods::as(m != 0 | is.na(m), "nMatrix"))$values, fill(v != 0 | is.na(v)))
  l <- fill(cases$bool)
  expect_identical(trip(Matrix::Matrix(l, sparse = TRUE))$values, l)
  s <- Matrix::forceSymmetric(Matrix::Matrix(band * 1.0, sparse = TRUE))
  got <- trip(s, col_axis = "samples", type = "integer")
  expect_identical(got$values, band)
  expect_equal(got$stored, 11)
  # an explicit zero is not stored
  m@x[2] <- 0
  expect_equal(trip(m)$stored, 4)
  # and does not become a missing cell, which the file marks by a stored zero
  z <- Matrix::sparseMatrix(i = 1:4, p = c(0, 1, 2, 3, 4, 4, 4, 4), x = c(0, NA, 0, 2), dims = c(9, 7), dimnames = list(ids, fts))
  expect_equal(length(z@x), 4L)
  w <- fill(0)
  w[2, 2] <- NA
  w[4, 4] <- 2
  got <- trip(z)
  expect_identical(got$values, w)
  expect_equal(got$stored, 2)
  got <- moxi_matrix(got$file, sparse = TRUE)
  expect_equal(got@x, c(NA, 2))
  expect_equal(sum(is.na(trip(Matrix::sparseMatrix(i = 1:3, j = 1:3, x = rep(0, 3), dims = c(9, 7), dimnames = list(ids, fts)))$values)), 0)
  # some rows
  got <- trip(s, col_axis = "samples", type = "integer", chunk_entries = 3)
  part <- moxi_matrix(got$file, sparse = TRUE, rows = c(5, 9, 2))
  expect_inherits(part, "dgCMatrix")
  expect_equal(as.matrix(part), band[c(5, 9, 2), ])
  expect_equal(dimnames(moxi_matrix(got$file, sparse = TRUE, rows = 2:3)), dimnames(band[2:3, ]))
  # dense ones stay dense
  file <- trip(fill(1:63))$file
  expect_identical(moxi_matrix(file, sparse = TRUE), fill(1:63))
}

# a matrix that is mostly missing is stored without its missing cells, and with its zeros
v    <- fill(NA_real_)
v[c(1, 5, 20, 63)] <- c(0, 2.5, -1, 0)
got  <- trip(v)
expect_equal(got$layout, "sparse")
expect_equal(moxi_info(got$file)$matrices$implicit, "missing")
expect_equal(got$stored, 4)
expect_identical(got$values, v)
expect_equal(unlist(moxi_info(got$file)$matrices[c("type", "layout", "implicit")], use.names = FALSE), c("float64", "sparse", "missing"))
expect_identical(moxi_matrix(got$file, rows = c(5, 1)), v[c(5, 1), ])
hash <- moxi_read(got$file)$sha256
expect_equal(moxi_write(moxi_read(got$file), got$file, file_written = fixed_time), hash)
expect_equal(moxi_info(trip(fill(1:63))$file)$matrices$implicit, NA_character_)
b <- fill(NA)
b[c(2, 7)] <- c(TRUE, FALSE)
expect_identical(trip(b)$values, b)
w <- fill(0) # mostly zero
w[c(1, 5, 20)] <- c(NA, 2.5, NaN)
z <- trip(w)
expect_equal(moxi_info(z$file)$matrices$implicit, "zero")
expect_identical(z$values, w)
expect_error(trip(v, implicit = "missing"), "only a sparse matrix has")
if (requireNamespace("Matrix", quietly = TRUE)) {
  s <- moxi_matrix(got$file, sparse = TRUE)
  expect_inherits(s, "dgCMatrix")
  expect_equal(s@x, c(0, 2.5, -1, 0)) # the entries of the file; the others count as zero
  expect_equal(attr(s, "moxi_implicit"), "missing")
  expect_equal(as.vector(as.matrix(methods::as(s, "nMatrix"))), !is.na(as.vector(v)))
  expect_null(attr(moxi_matrix(z$file, sparse = TRUE), "moxi_implicit"))
  expect_equal(moxi_read(got$file, sparse = TRUE)$matrices$m$implicit, "missing")
  expect_equal(moxi_read(z$file, sparse = TRUE)$matrices$m$implicit, "zero")
  expect_null(moxi_read(got$file)$matrices$m$implicit)
  expect_equal(attr(moxi_matrix(got$file, sparse = TRUE, rows = c(5, 1)), "moxi_implicit"), "missing")
  expect_equal(attr(moxi_matrix(moxi_read(got$file, sparse = TRUE), rows = c(5, 1)), "moxi_implicit"), "missing")
  # and back: by the member of an object, by the attribute of a matrix, and by the argument
  file <- temp_moxi()
  expect_equal(moxi_write(moxi_read(got$file, sparse = TRUE), file, file_written = fixed_time), hash)
  expect_identical(trip(s)$values, v)
  attr(s, "moxi_implicit") <- NULL
  expect_identical(trip(s, implicit = "missing")$values, v)
  expect_equal(sum(is.na(trip(s)$values)), 0)
  expect_error(trip(s, implicit = "none"), "`implicit` must be")
  x <- trip(s)$object
  x$matrices$m$implicit <- NA
  expect_error(moxi_write(x, temp_moxi()), "`implicit` must be")
}
