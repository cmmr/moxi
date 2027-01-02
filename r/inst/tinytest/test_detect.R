# What the rows and the columns of a matrix are, which axes have features, and the notes about
# fields that could be linked.
library(moxi)
source("helper.R", local = TRUE)

m    <- function (rows, cols) matrix(seq_len(length(rows) * length(cols)), length(rows), dimnames = list(rows, cols))
axes <- function (x, name) c(x$matrices[[name]]$row_axis, x$matrices[[name]]$col_axis)
base <- moxi_new(samples = data.frame(who = c("anna", "ben", "anna"), row.names = c("s1", "s2", "s3")))
base <- moxi_add_matrix(base, "16s", m(c("s1", "s2", "s3"), c("a1", "a2")), col_axis = "asvs")
expect_true(base$axes$asvs$feature)
expect_equal(axes(base, "16s"), c("samples", "asvs"))

# samples in rows or in columns, all or some; a new axis has the name of the matrix and _cols or _rows
x <- moxi_add_matrix(base, "proteins", m(c("s3", "s1"), c("p1", "p2")))
expect_equal(axes(x, "proteins"), c("samples", "proteins_cols"))
expect_true(x$axes$proteins_cols$feature)
y <- moxi_add_matrix(base, "proteins", t(m(c("s3", "s1"), c("p1", "p2"))), col_fields = data.frame(run = 1:2))
expect_identical(moxi_matrix(y, "proteins"), moxi_matrix(x, "proteins"))
expect_equal(axes(y, "proteins"), c("samples", "proteins_rows"))
expect_equal(y$matrices$proteins$row_fields$run, 1:2)
expect_null(y$matrices$proteins$col_fields)
if (requireNamespace("Matrix", quietly = TRUE)) {
  s <- Matrix::Matrix(t(m(c("s3", "s1"), c("p1", "p2"))) + 0, sparse = TRUE)
  y <- moxi_add_matrix(base, "proteins", s)
  expect_equal(as.matrix(moxi_matrix(y, "proteins")), moxi_matrix(x, "proteins") + 0)
}
# an axis that is there is used again, whichever side has the samples
expect_equal(axes(moxi_add_matrix(base, "clr", m(c("s1", "s2"), c("a2", "a1"))), "clr"), c("samples", "asvs"))
expect_equal(axes(moxi_add_matrix(base, "clr", m(c("a2", "a1"), c("s1", "s2"))), "clr"), c("samples", "asvs"))
# the samples twice
d <- m(c("s1", "s2"), c("s2", "s1"))
expect_equal(axes(moxi_add_matrix(base, "d", d), "d"), c("samples", "samples"))
expect_error(moxi_add_matrix(base, "d", m(c("s1", "s2"), c("s1", "s3"))), "both on the axis 'samples', but are not the same entries")
# what is only partly on an axis
expect_error(moxi_add_matrix(base, "q", m(c("s1", "s9"), c("p1", "p2"))), "'s9' is not on the axis")
expect_error(moxi_add_matrix(base, "q", m(c("s1", "s2"), c("a1", "a9"))), "'a9' is not on the axis 'asvs', and others are; for a new axis")
expect_equal(axes(moxi_add_matrix(base, "q", m(c("s1", "s2"), c("a1", "a9")), col_axis = "others"), "q"), c("samples", "others"))
expect_error(moxi_add_matrix(base, "q", m(c("x", "y"), c("p1", "p2"))), "'x' is not on the axis")
# without names, the rows are the samples
expect_equal(axes(moxi_add_matrix(base, "q", matrix(1:6, 3), col_axis = "asvs"), "q"), c("samples", "asvs"))

# runs refer to the samples, so what is measured in them are features, too
x <- moxi_add_axis(base, "runs", data.frame(sample = moxi_ref(c("s1", "s1", "s2"), "samples"), row.names = c("r1", "r2", "r3")))
expect_false(isTRUE(x$axes$runs$feature))
x <- moxi_add_matrix(x, "raw", m(c("r1", "r2", "r3"), c("k1", "k2")), col_axis = "metabolites")
expect_equal(axes(x, "raw"), c("runs", "metabolites"))
expect_true(x$axes$metabolites$feature)
expect_false(round_trip(x)$axes$runs$feature)
# a matrix over axes that have nothing to do with the samples
y <- moxi_add_axis(moxi_add_axis(base, "genes", c("g1", "g2")), "terms", "t1")
y <- moxi_add_matrix(y, "member", m(c("g1", "g2"), "t1"))
expect_equal(axes(y, "member"), c("genes", "terms"))
expect_false(isTRUE(y$axes$terms$feature))
# an axis of which nobody has said what it is
y <- moxi_add_axis(base, "metabolites", c("k1", "k2"))
expect_error(moxi_add_hierarchy(moxi_add_axis(moxi_new(samples = "s"), "b", data.frame(l = "u", row.names = "b1")), "l"), "0 feature axes")
expect_true(moxi_add_matrix(y, "levels", m("s1", c("k1", "k2")))$axes$metabolites$feature)
expect_false(moxi_add_matrix(y, "levels", m("s1", c("k1", "k2")), feature = FALSE)$axes$metabolites$feature)
# and one of which somebody has
expect_false(moxi_add_matrix(base, "pcoa", m("s1", c("PC1", "PC2")), col_axis = "components", feature = FALSE)$axes$components$feature)
y <- moxi_add_axis(base, "components", c("PC1", "PC2"), feature = FALSE)
expect_false(moxi_add_matrix(y, "pcoa", m("s1", c("PC1", "PC2")))$axes$components$feature)
expect_error(moxi_add_matrix(y, "pcoa", m("s1", c("PC1", "PC2")), feature = TRUE), "has `feature = FALSE` already")
expect_error(moxi_add_matrix(base, "d", d, feature = TRUE), "both sides are the samples")
expect_error(moxi_add_matrix(base, "d", d, feature = NA), "`feature` must be TRUE or FALSE")

# the same in a file
file <- temp_moxi()
said <- function (expr) {
  out <- character()
  withCallingHandlers(expr, message = function (e) { out <<- c(out, conditionMessage(e)); invokeRestart("muffleMessage") })
  out
}
expect_equal(said(moxi_write(base, file)), character())
moxi_add_matrix(file, "proteins", m(c("p1", "p2"), c("s3", "s1")))
expect_equal(axes(moxi_read(file), "proteins"), c("samples", "proteins_rows"))

# notes about what could be linked, and none when it is or when there is nothing new
note <- said(moxi_add_axis(file, "subjects", c("anna", "ben", "carla")))
expect_equal(length(note), 1L)
expect_true(grepl("note: every value of `samples.who` is an identifier of `subjects`. To link them: moxi_add_ref(", note, fixed = TRUE))
expect_true(grepl("\"who\", to = \"subjects\")", note, fixed = TRUE))
expect_equal(said(moxi_add_axis(file, "drugs", "metformin")), character())
expect_equal(said(moxi_write(moxi_read(file), file)), character())
eval(parse(text = sub(".*To link them: ", "", note)))
expect_identical(attr(moxi_read(file)$axes$samples$fields$who, "moxi_ref"), "subjects")
y <- moxi_add_axis(moxi_add_axis(base, "subjects", c("anna", "ben")), "visits", data.frame(who = "ben", row.names = "v1"))
note <- said(moxi_write(y, file))
expect_equal(length(note), 2L)
expect_true(grepl(", to = \"subjects\", axis = \"visits\")", note[[2L]], fixed = TRUE))
# a field is found by its name when one axis has it
expect_error(moxi_add_ref(y, "who", to = "subjects"), "2 axes have a field 'who', 'samples', 'visits'; say which with `axis`")
expect_error(moxi_add_ref(y, "none", to = "subjects"), "no axis has a field 'none'")
y <- moxi_add_axis(base, "subjects", c("anna", "ben"))
y <- moxi_add_axis(y, "visits", data.frame(person = "ben", row.names = "v1"))
expect_identical(attr(moxi_add_ref(y, "person", to = "subjects")$axes$visits$fields$person, "moxi_ref"), "subjects")
unlink(file)
