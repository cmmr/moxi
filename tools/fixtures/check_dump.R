# Verify that the text dump in testdata/source/ reproduces the BIOM files in
# testdata/biom/ exactly. Run from the repository root:
#
#   Rscript tools/fixtures/check_dump.R
#
# The dump is parsed from its documented format only (testdata/source/README.md);
# no code is shared with export_biom.R. Exits with status 1 on any mismatch.

suppressPackageStartupMessages({
  library(rbiom)
  library(h5lite)
  library(jsonlite)
  library(Matrix)
})

biom_root <- "testdata/biom"
dump_root <- "testdata/source"
if (!dir.exists(dump_root)) stop("run this script from the repository root")

n_pass <- 0L
n_fail <- 0L
check <- function(what, ok) {
  if (isTRUE(ok)) {
    n_pass <<- n_pass + 1L
  } else {
    n_fail <<- n_fail + 1L
    cat("FAIL:", what, "\n")
  }
}


# ---- Parse the dump ---------------------------------------------------------

unescape <- function(x) {
  x <- gsub("\\\\", "\001", x, fixed = TRUE)
  x <- gsub("\\t", "\t", x, fixed = TRUE)
  x <- gsub("\\n", "\n", x, fixed = TRUE)
  x <- gsub("\\r", "\r", x, fixed = TRUE)
  gsub("\001", "\\", x, fixed = TRUE)
}

read_lines <- function(path) readLines(path, encoding = "UTF-8")

# List of character vectors; the missing token becomes NA.
read_tsv <- function(path) {
  lines <- read_lines(path)
  # strsplit() drops a trailing empty field, so end every line with a sentinel.
  cells <- strsplit(paste0(lines, "\t."), "\t", fixed = TRUE)
  width <- length(cells[[1]])
  if (any(lengths(cells) != width)) stop("ragged rows in ", path)
  m <- matrix(unlist(cells[-1]), ncol = width, byrow = TRUE)
  out <- lapply(seq_len(width - 1), function(k) {
    v <- m[, k]
    na <- v == "\\N"
    v <- unescape(v)
    v[na] <- NA
    v
  })
  setNames(out, unescape(cells[[1]][-width]))
}

# R's own as.numeric() is not always correctly rounded; jsonlite uses the C
# library's strtod().
parse_num <- function(x) {
  out <- rep(NA_real_, length(x))
  ok  <- !is.na(x)
  if (any(ok)) {
    out[ok] <- as.numeric(fromJSON(paste0("[", paste(x[ok], collapse = ","), "]"),
                                   bigint_as_char = FALSE))
  }
  out
}

parse_column <- function(x, type) {
  switch(type,
    integer = ,
    double  = parse_num(x),
    logical = x == "true",
    date    = as.Date(x, format = "%Y-%m-%d"),
    string  = ,
    factor  = x,
    stop("no parser for type ", type))
}


# ---- Escaping ---------------------------------------------------------------

# None of the present files needs an escape, so exercise the reader here.
local({
  tmp <- tempfile()
  on.exit(unlink(tmp))
  con <- file(tmp, "wb")
  writeLines(c("a\tb", "x\\ty\\\\N\\n\t\\N", "\\\\N\t", "NA\t\\\\t"), con, sep = "\n")
  close(con)
  check("escape sequences", identical(read_tsv(tmp), list(
    a = c("x\ty\\N\n", "\\N", "NA"), b = c(NA, "", "\\t"))))
})


# ---- Compare ----------------------------------------------------------------

check_tree <- function(where, dir, tree, features) {
  js <- fromJSON(file.path(dir, "tree.json"))
  e  <- read_tsv(file.path(dir, "tree.tsv"))
  edge <- cbind(as.integer(e$parent), as.integer(e$child))
  check(paste(where, "tree edges"),   identical(edge, unname(tree$edge)))
  check(paste(where, "tree lengths"), identical(parse_num(e$length), tree$edge.length))
  check(paste(where, "tree tips"),    identical(js$tip_labels, tree$tip.label))
  check(paste(where, "tree node labels"), identical(js$node_labels, tree$node.label))
  check(paste(where, "tree sizes"),
        js$n_tips == length(tree$tip.label) && js$n_nodes == tree$Nnode &&
          js$n_edges == nrow(tree$edge))
  check(paste(where, "tree has no root edge"),
        is.null(js$root_edge) && is.null(tree$root.edge))
  check(paste(where, "tree rooted flag"), identical(js$rooted, ape::is.rooted(tree)))
  check(paste(where, "tree tips are the features"),
        !anyDuplicated(js$tip_labels) && setequal(js$tip_labels, features))
  nwk <- ape::read.tree(file.path(dir, "tree.nwk"))
  check(paste(where, "tree.nwk"),
        isTRUE(all.equal(nwk, tree, use.edge.length = TRUE, tolerance = 1e-12)))
}

check_table <- function(study, info, samples_tsv, columns) {
  where <- paste0(study, "/", info$name)
  dir   <- file.path(dump_root, study, info$name)
  path  <- file.path(biom_root, study, info$source_file)
  b     <- read_biom(path)

  check(paste(where, "source md5"),
        identical(info$source_md5, unname(tools::md5sum(path))))

  # Identifiers and counts, against rbiom and against the raw HDF5 datasets.
  sids <- read_lines(file.path(dir, "samples.txt"))
  feat <- read_tsv(file.path(dir, "features.tsv"))
  cnt  <- read_tsv(file.path(dir, "counts.tsv"))
  fids <- feat$.feature
  si   <- as.integer(cnt$sample_index)
  fi   <- as.integer(cnt$feature_index)
  val  <- parse_num(cnt$value)
  check(paste(where, "sample ids"),  identical(sids, colnames(b$counts)))
  check(paste(where, "feature ids"), identical(fids, rownames(b$counts)))
  check(paste(where, "raw sample ids"),
        identical(sids, as.character(h5_read(path, "/sample/ids"))))
  check(paste(where, "raw feature ids"),
        identical(fids, as.character(h5_read(path, "/observation/ids"))))
  check(paste(where, "dimensions"),
        info$n_samples == length(sids) && info$n_features == length(fids) &&
          info$nnz == length(val))
  check(paste(where, "counts order"), !is.unsorted(si * length(fids) + fi, strictly = TRUE))
  check(paste(where, "counts are non-zero"), all(val != 0))
  check(paste(where, "counts are whole"), identical(info$counts_whole, all(val == round(val))))
  m <- sparseMatrix(i = fi, j = si, x = val, index1 = FALSE,
                    dims = c(length(fids), length(sids)), dimnames = list(fids, sids))
  check(paste(where, "counts matrix"), identical(m, drop0(as(b$counts, "CsparseMatrix"))))
  indptr <- as.integer(h5_read(path, "/sample/matrix/indptr"))
  check(paste(where, "raw sample-major matrix"),
        info$explicit_zeros == 0 &&
          identical(as.integer(diff(indptr)), tabulate(si + 1L, length(sids))) &&
          identical(fi, as.integer(h5_read(path, "/sample/matrix/indices"))) &&
          identical(val, as.numeric(h5_read(path, "/sample/matrix/data"))))

  # Taxonomy, as strings.
  tx <- as.data.frame(b$taxonomy)
  tx$.otu <- NULL
  check(paste(where, "taxonomy ranks"),
        identical(as.character(info$taxonomy_ranks), as.character(names(tx))) &&
          identical(names(feat), c(".feature", names(tx),
                                   if (info$has_sequences) ".sequence")))
  for (r in names(tx))
    check(paste(where, "taxonomy", r), identical(feat[[r]], as.character(tx[[r]])))

  # Sequences.
  check(paste(where, "sequences flag"), identical(info$has_sequences, !is.null(b$sequences)))
  if (info$has_sequences)
    check(paste(where, "sequences"), identical(setNames(feat$.sequence, fids), b$sequences))

  # Sample metadata: values, missing values, types, factor levels.
  md   <- as.data.frame(b$metadata)
  rows <- match(sids, samples_tsv$.sample)
  check(paste(where, "metadata names"),
        !anyNA(rows) &&
          identical(vapply(info$metadata, `[[`, "", "name"), setdiff(names(md), ".sample")))
  for (f in info$metadata) {
    type   <- columns[[f$column]]$type
    values <- parse_column(samples_tsv[[f$column]][rows], type)
    if (type == "factor") {
      lv <- as.character(unlist(f$levels))
      check(paste(where, "levels are in the merged levels:", f$name),
            all(lv %in% unlist(columns[[f$column]]$levels)))
      values <- factor(values, levels = lv, ordered = f$ordered)
    }
    check(paste(where, "metadata", f$name), identical(values, md[[f$name]]))
    if (type == "integer")
      check(paste(where, "integer column", f$name),
            all(values == as.integer(values), na.rm = TRUE))
  }

  # File-level annotations.
  a <- info$attributes
  check(paste(where, "attributes"),
        identical(a$id, b$id) && identical(a$comment, b$comment) &&
          identical(a[["creation-date"]], b$date) &&
          identical(a[["generated-by"]], b$generated_by) &&
          setequal(names(a), h5_attr_names(path, "/")))

  # Tree.
  check(paste(where, "tree flag"), identical(info$has_tree, !is.null(b$tree)))
  if (info$has_tree) check_tree(where, dir, b$tree, fids)
  sids
}

for (study in list.dirs(dump_root, recursive = FALSE, full.names = FALSE)) {
  js      <- fromJSON(file.path(dump_root, study, "study.json"), simplifyVector = FALSE)
  tsv     <- read_tsv(file.path(dump_root, study, "samples.tsv"))
  columns <- setNames(js$metadata, vapply(js$metadata, `[[`, "", "name"))
  check(paste(study, "samples.tsv columns"),
        identical(names(tsv), c(".sample", names(columns))))
  for (nm in names(columns))
    check(paste(study, "n_missing", nm), columns[[nm]]$n_missing == sum(is.na(tsv[[nm]])))
  used <- unlist(lapply(js$tables, function(t) vapply(t$metadata, `[[`, "", "column")))
  check(paste(study, "every column is used by a table"), setequal(used, names(columns)))
  sids <- lapply(js$tables, check_table, study = study, samples_tsv = tsv, columns = columns)
  check(paste(study, "sample union"),
        identical(tsv$.sample, unique(unlist(sids))) &&
          identical(tsv$.sample, unlist(js$samples)))
}

# Byte-level rules: LF only, valid UTF-8, no BOM, final newline.
for (path in list.files(dump_root, recursive = TRUE, full.names = TRUE)) {
  raw <- readBin(path, "raw", file.size(path))
  check(paste(path, "bytes"),
        !any(raw == as.raw(13)) && raw[length(raw)] == as.raw(10) &&
          !identical(raw[1:3], as.raw(c(0xEF, 0xBB, 0xBF))) &&
          validUTF8(rawToChar(raw)))
}

cat(sprintf("%d checks passed, %d failed\n", n_pass, n_fail))
if (n_fail > 0) quit(status = 1)
