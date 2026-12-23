# Shared by the tests and by tools/crosscheck.R in the repository.

fixed_time <- as.POSIXct("2026-01-02 03:04:05.678901", tz = "UTC")

temp_moxi <- function () tempfile(fileext = ".moxi")

# Writes x, reads it back and gives the result the hash of x, so that the two
# can be compared with identical().
round_trip <- function (x, ..., file = temp_moxi()) {
  moxi_write(
    x, file, file_written = if (is.null(x$attributes$file_written)) fixed_time else x$attributes$file_written,
    file_writer = if (is.null(x$attributes$file_writer)) "tests 1.0" else x$attributes$file_writer, ...)
  moxi_read(file)
}

same <- function (x, y) {
  x["sha256"] <- y["sha256"] <- list(NULL)
  identical(x, y)
}

e_acute <- "\u00e9"
clef    <- "\U0001D11E"

# In a compiled function, R can turn a literal -0.0 into 0.
neg_zero <- -0.0

# A phylo without ape: ((a,b)x,(c,d,e)y) with lengths and labels.
small_tree <- function (rooted = TRUE) {
  tree <- list(
    edge = matrix(c(6L, 7L, 7L, 6L, 8L, 8L, 8L, 7L, 1L, 2L, 8L, 3L, 4L, 5L), ncol = 2L),
    edge.length = c(0.5, 0.1, 0.25, 1.5, 0, 2, 3), Nnode = 3L, node.label = c("", "x", "y"),
    tip.label = c("a", "b", "c", "d", "e"))
  structure(tree, class = "phylo", order = "cladewise")
}

# An object that uses every part of the format.
full_object <- function () {
  ids <- c("s1", "s2", paste0("s", e_acute, "3"), "s4", "s\"5\"", "s\t6")
  na6 <- function (x, i = 2L) { x[i] <- NA; x }
  samples <- structure(list(
    flag       = na6(c(TRUE, FALSE, TRUE, TRUE, FALSE, FALSE)),
    int8       = na6(c(-128L, 0L, 127L, 1L, 2L, 3L)),
    int16      = na6(c(-129L, 0L, 32767L, 1L, 2L, 3L)),
    int32      = na6(c(-32769L, 0L, .Machine$integer.max, 1L, 2L, 3L)),
    int64      = moxi_type(na6(c(-2^53 + 1, 0, 2^53 - 1, 1, 2, 3)), "int64"),
    uint8      = na6(c(0L, 0L, 255L, 1L, 2L, 3L)),
    uint16     = na6(c(0L, 0L, 65535L, 1L, 2L, 3L)),
    uint32     = moxi_type(na6(c(0, 0, 4294967295, 1, 2, 3)), "uint32"),
    uint64     = moxi_type(na6(c(0, 0, 2^53 - 1, 1, 2, 3)), "uint64"),
    wide       = moxi_type(1:6, "int32"),
    low        = moxi_type(na6(c(-2147483648, 0, 1, 2, 3, 4)), "int32"),
    float32    = moxi_type(na6(c(0.1, 0, NaN, Inf, -Inf, neg_zero)), "float32"),
    float64    = na6(c(0.1, 0, NaN, 1e300, -Inf, neg_zero)),
    whole      = c(1, 2, 3, 4, 5, 6),
    text       = na6(c("", "x", paste0("caf", e_acute), clef, "say \"hi\"\\", "tab\tnew\nline")),
    na_text    = c("NA", NA, "NA", NA, "a", "b"),
    group      = factor(c("b", NA, "a", "b", "b", "a"), levels = c("b", "a", "unused")),
    dose       = factor(c("low", NA, "high", "low", "mid", "mid"), levels = c("low", "mid", "high"), ordered = TRUE),
    coded      = moxi_type(factor(c("u", "v", "u", "v", "u", "v")), "uint32"),
    day        = as.Date(c("1969-12-31", NA, "2026-02-28", "1970-01-01", "0001-01-01", "9999-12-31")),
    moment     = as.POSIXct(c(-0.000001, NA, 1767322245.678901, 0, 253402300, -1e9), origin = "1970-01-01", tz = "UTC"),
    twin       = structure(c(2L, NA, 1L, 4L, 4L, 6L), moxi_ref = "sample"),
    best       = moxi_type(structure(c(5L, NA, 1L, 2L, 2L, 5L), moxi_ref = "asv"), "uint64"),
    tags       = list(c("a", NA), NULL, character(), "b", paste0(clef, "\""), "c"),
    numbers    = list(1:3, NULL, integer(), NA, 300L, 5L),
    singles    = moxi_type(list(c(0.5, NaN), NULL, double(), NA_real_, 1, 2), c("list", "float32")),
    kinds      = list(factor("p", c("p", "q")), NULL, factor(character(), c("p", "q")), factor("q", c("p", "q")),
                      factor(NA, c("p", "q")), factor(c("q", "p"), c("p", "q"))),
    days       = list(as.Date("2020-01-01"), NULL, as.Date(character()), as.Date(NA), as.Date("1900-01-01"), as.Date("2020-02-29")),
    nested     = list(list(1:2, NULL), NULL, list(), list(integer()), list(3L), list(4L, 5L))),
    names = NULL, row.names = ids, class = "data.frame")
  names(samples) <- c(
    "flag", "int8", "int16", "int32", "int64", "uint8", "uint16", "uint32", "uint64", "wide", "low", "float32",
    "float64", "whole", "text", "na_text", "group", "dose", "coded", "day", "moment", "twin", "best", "tags",
    "numbers", "singles", "kinds", "days", "nested")
  samples$numbers[[4L]] <- NA_integer_

  asv <- structure(list(
    Kingdom = c("Bacteria", "Bacteria", "Archaea", NA, "Bacteria"),
    Phylum  = factor(c("Bacillota", "Bacteroidota", NA, NA, "Bacillota"), c("Bacillota", "Bacteroidota", "Other")),
    `Kingdom confidence` = c(0.99, 0.5, 0.25, NA, 1),
    sequence = c("ACGT", "ACGA", "TTGA", "GGCC", "ACGT")), row.names = c("a", "b", "c", "d", "e"), class = "data.frame")

  why <- factor(c(NA, "not_collected", NA, NA, NA, NA), levels = c("not_applicable", "not_collected"))
  x <- moxi_new(samples = samples, attributes = list(
    title = "Everything", data_owner = "One Lab", data_citation = c("doi:1", "doi:2"), identifier = paste0("id ", e_acute),
    default = "counts", comment = NA_character_,
    `test:flag` = NA, `test:int` = 5L, `test:one` = I(5L), `test:none` = integer(), `test:double` = c(1, NA, NaN),
    `test:levels` = factor("b", c("a", "b")), `test:day` = as.Date("2026-01-01"), `test:time` = fixed_time,
    `test:ref` = structure(3L, moxi_ref = "asv"), `test:list` = list(c("x", "y")), `test:lists` = list(1L, NULL, 2:3),
    `test:when` = I(as.Date("2026-01-01"))),
    history = data.frame(
      time = fixed_time + 0:1, tool = c("dada2", NA), version = c("1.30", "2"), action = c("denoise", "tree"),
      parameters = c("{\"maxEE\":2}", NA), stringsAsFactors = FALSE))
  x$axes$sample$attributes  <- list(description = "the samples", `test:size` = 6L)
  x$axes$sample$field_info  <- list(
    int8   = list(reason = why, attributes = list(unit = "years", description = "age", `test:range` = c(-128L, 127L))),
    moment = list(attributes = list(tz = "America/Chicago")))
  x$history_info <- list(tool = list(reason = factor(c(NA, "not_provided")), attributes = list(description = "program")))

  x <- moxi_add_axis(x, "asv", asv, attributes = list(feature_type = "asv", target_gene = "16S rRNA"))
  x <- moxi_add_axis(x, "component", c("PC1", "PC2"), role = "other")
  x <- moxi_add_hierarchy(x, c("Kingdom", "Phylum"), confidence = c("Kingdom confidence", NA), axis = "asv",
                          attributes = list(source = "SILVA", version = "138.1"))
  x <- moxi_add_tree(x, small_tree(), axis = "asv", attributes = list(method = "FastTree"))
  dendro <- structure(list(
    edge = matrix(c(4L, 4L, 5L, 5L, 5L, 3L, 1L, 2L), ncol = 2L), Nnode = 2L, tip.label = ids[c(4, 1, 2)],
    node.support = c(NA, 0.75)), class = "phylo")
  dendro$edge <- matrix(c(4L, 4L, 5L, 5L, 5L, 3L, 1L, 2L), ncol = 2L)
  x <- moxi_add_tree(x, dendro, name = "clusters", axis = "sample", rooted = FALSE)

  counts <- matrix(0L, 4L, 5L, dimnames = list(ids[c(6, 1, 3, 4)], letters[1:5]))
  counts[cbind(c(1, 2, 2, 4), c(5, 1, 3, 2))] <- c(9L, 70000L, NA, 1L)
  x <- moxi_add_matrix(x, "counts", counts, col_axis = "asv", attributes = list(value_type = "count", unit = "reads"),
    row_fields = data.frame(run = factor(c("r1", "r2", "r1", "r2")), run_date = as.Date("2025-01-01") + 0:3),
    row_field_info = list(run = list(attributes = list(description = "sequencing run"))),
    col_fields = data.frame(kept = c(TRUE, NA, FALSE, TRUE, TRUE)))
  intensity <- matrix(c(1.5, NA, NaN, neg_zero, 1e300, 0.1, Inf, -Inf, 3, 4, 5, 6), 6L, 2L, dimnames = list(ids, c("d", "b")))
  x <- moxi_add_matrix(x, "intensity", intensity, col_axis = "asv",
                       attributes = list(run_date = as.Date("2025-03-04"), `test:scale` = 2.5))
  x <- moxi_add_matrix(x, "float32", intensity[, 1, drop = FALSE] * 0 + 0.1, col_axis = "asv", type = "float32")
  x <- moxi_add_matrix(x, "coordinates", matrix(as.double(1:12), 6L, 2L), col_axis = "component", type = "float64")
  member <- matrix(FALSE, 6L, 5L)
  member[c(1, 7, 30)] <- TRUE
  x <- moxi_add_matrix(x, "member", member, col_axis = "asv")
  member[12] <- NA
  x <- moxi_add_matrix(x, "member_na", member, col_axis = "asv")
  d <- as.matrix(dist(cbind(1:6, c(2, 2, 9, 9, 1, 0))))
  dimnames(d) <- NULL
  x <- moxi_add_matrix(x, "distance", d, col_axis = "sample")
  d <- diag(c(1L, NA, 3L, 4L))[4:1, 4:1]
  dimnames(d) <- list(ids[c(5, 2, 3, 1)], ids[c(5, 2, 3, 1)])
  x <- moxi_add_matrix(x, "symmetric_part", d, col_axis = "sample")
  x
}
