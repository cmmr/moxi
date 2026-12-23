# Export the BIOM files of testdata/biom/ to the plain-text dump in
# testdata/source/. Run from the repository root:
#
#   Rscript tools/fixtures/export_biom.R
#
# The format of the dump is described in testdata/source/README.md.
# tools/fixtures/check_dump.R verifies the dump against the BIOM files.

suppressPackageStartupMessages({
  library(rbiom)
  library(h5lite)
  library(jsonlite)
  library(Matrix)
})

biom_root <- "testdata/biom"
dump_root <- "testdata/source"
if (!dir.exists(biom_root)) stop("run this script from the repository root")

# Studies and their tables, in export order: table name = file name.
studies <- list(
  "glacier-forefield" = c("16s" = "glacier-forefield-16s.biom",
                          "18s" = "glacier-forefield-18s.biom"),
  "panama-soil"       = c("16s" = "panama-soil-16s.biom",
                          "its" = "panama-soil-its.biom",
                          "amf" = "panama-soil-amf.biom"),
  "ibadan-homes"      = c("16s" = "ibadan-homes-16s.biom",
                          "its" = "ibadan-homes-its.biom"),
  "bean-rhizo"        = c("16s" = "bean-rhizo-16s.biom",
                          "its" = "bean-rhizo-its.biom"),
  "hmp50"             = c("16s" = "hmp50.biom")
)


# ---- Text output ------------------------------------------------------------

# UTF-8, LF line endings on every platform.
write_text <- function(lines, path) {
  con <- file(path, "wb")
  on.exit(close(con))
  writeLines(enc2utf8(lines), con, sep = "\n", useBytes = TRUE)
}

write_json_file <- function(x, path) {
  write_text(toJSON(x, auto_unbox = TRUE, null = "null", na = "null",
                    digits = NA, pretty = 2), path)
}

escape <- function(x) {
  x <- gsub("\\", "\\\\", x, fixed = TRUE)
  x <- gsub("\t", "\\t", x, fixed = TRUE)
  x <- gsub("\n", "\\n", x, fixed = TRUE)
  gsub("\r", "\\r", x, fixed = TRUE)
}

# 17 significant digits; whole numbers come out without a decimal point.
fmt_num <- function(x) sprintf("%.17g", x)

fmt_field <- function(x) {
  out <- if (is.factor(x) || is.character(x)) escape(as.character(x))
    else if (is.logical(x)) ifelse(x, "true", "false")
    else if (inherits(x, "Date")) format(x, "%Y-%m-%d")
    else if (inherits(x, "POSIXct")) format(x, "%Y-%m-%dT%H:%M:%OS6Z", tz = "UTC")
    else if (is.numeric(x)) fmt_num(x)
    else stop("unsupported column class: ", paste(class(x), collapse = "/"))
  out[is.na(x) & !(is.numeric(x) & is.nan(x))] <- "\\N"
  out
}

write_tsv <- function(cols, path) {
  body <- do.call(paste, c(unname(lapply(cols, fmt_field)), sep = "\t"))
  write_text(c(paste(escape(names(cols)), collapse = "\t"), body), path)
}


# ---- Sample metadata --------------------------------------------------------

# rbiom hands every number over as a double. A column is "integer" when all its
# values that are present are whole and fit in 32 bits.
column_type <- function(x) {
  if (is.factor(x)) return("factor")
  if (is.character(x)) return("string")
  if (is.logical(x)) return("logical")
  if (inherits(x, "Date")) return("date")
  if (inherits(x, "POSIXct")) return("datetime")
  if (!is.numeric(x)) stop("unsupported column class: ", class(x)[1])
  v <- x[!is.na(x)]
  whole <- length(v) > 0 && !any(is.nan(x)) &&
    all(is.finite(v) & v == round(v) & abs(v) <= 2147483647)
  if (whole) "integer" else "double"
}

same_kind <- function(a, b) {
  identical(class(a), class(b))
}

same_values <- function(a, b) {
  if (is.factor(a)) { a <- as.character(a); b <- as.character(b) }
  identical(a, b)
}

# Merge the metadata of a study's tables by sample id. A column name shared by
# several tables becomes one column when the class agrees and every sample that
# two tables share has the same value (or is missing) in both. Otherwise each
# table keeps its own column, named <table>.<column>.
merge_metadata <- function(mds, samples) {
  names_all <- unique(unlist(lapply(mds, names)))
  columns   <- list()  # output name -> values in union order
  from      <- lapply(mds, function(md) character())  # name -> output name
  conflicts <- character()

  for (nm in names_all) {
    has <- names(mds)[vapply(mds, function(md) nm %in% names(md), TRUE)]
    ok  <- TRUE
    for (pair in if (length(has) > 1) combn(has, 2, simplify = FALSE)) {
      a <- mds[[pair[1]]]
      b <- mds[[pair[2]]]
      shared <- intersect(rownames(a), rownames(b))
      if (!same_kind(a[[nm]], b[[nm]]) ||
          !same_values(a[shared, nm], b[shared, nm])) ok <- FALSE
    }
    if (!ok) conflicts <- c(conflicts, nm)

    for (group in if (ok) list(has) else as.list(has)) {
      out <- if (ok) nm else paste0(group, ".", nm)
      if (out %in% c(names(columns), if (!ok) names_all))
        stop("column name clash: ", out)
      first  <- mds[[group[1]]][[nm]]
      values <- if (is.factor(first)) {
        # Levels: union over the tables, in order of first appearance.
        lv <- unique(unlist(lapply(mds[group], function(md) levels(md[[nm]]))))
        factor(rep(NA, length(samples)), levels = lv, ordered = is.ordered(first))
      } else {
        first[rep(NA_integer_, length(samples))]
      }
      for (tbl in group) {
        md  <- mds[[tbl]]
        idx <- match(rownames(md), samples)
        values[idx] <- if (is.factor(first)) as.character(md[[nm]]) else md[[nm]]
        from[[tbl]][nm] <- out
      }
      columns[[out]] <- values
    }
  }
  list(columns = columns, from = from, conflicts = conflicts)
}


# ---- One table --------------------------------------------------------------

read_table <- function(path) {
  b  <- read_biom(path)
  md <- as.data.frame(b$metadata)
  rownames(md) <- md$.sample
  md$.sample <- NULL
  tx <- as.data.frame(b$taxonomy)
  stopifnot(
    identical(rownames(md), colnames(b$counts)),
    identical(tx$.otu, rownames(b$counts)),
    !anyDuplicated(colnames(b$counts)),
    !anyDuplicated(rownames(b$counts)))
  tx$.otu <- NULL
  list(path = path, biom = b, metadata = md, taxonomy = tx)
}

# Every attribute on the root of the HDF5 file.
file_attributes <- function(path) {
  nms <- h5_attr_names(path, "/")
  out <- lapply(nms, function(a) {
    v <- h5_read(path, "/", attr = a)
    if (length(v) == 1) as.vector(v) else I(as.vector(v))
  })
  setNames(out, nms)
}

export_tree <- function(tree, dir) {
  stopifnot(inherits(tree, "phylo"))
  n_tip <- length(tree$tip.label)
  kids  <- tabulate(tree$edge[, 1], n_tip + tree$Nnode)[-seq_len(n_tip)]
  has_length <- !is.null(tree$edge.length)
  write_tsv(list(
    parent = tree$edge[, 1],
    child  = tree$edge[, 2],
    length = if (has_length) tree$edge.length else rep(NA_real_, nrow(tree$edge))
  ), file.path(dir, "tree.tsv"))
  write_json_file(list(
    n_tips             = n_tip,
    n_nodes            = tree$Nnode,
    n_edges            = nrow(tree$edge),
    root               = setdiff(tree$edge[, 1], tree$edge[, 2]),
    rooted             = ape::is.rooted(tree),
    has_edge_lengths   = has_length,
    root_edge          = if (is.null(tree$root.edge)) NULL else fmt_num(tree$root.edge),
    edge_order         = attr(tree, "order"),
    n_singleton_nodes  = sum(kids == 1),
    n_multifurcations  = sum(kids > 2),
    max_children       = max(kids),
    tip_labels         = I(tree$tip.label),
    node_labels        = if (is.null(tree$node.label)) NULL else I(tree$node.label)
  ), file.path(dir, "tree.json"))
  write_text(ape::write.tree(tree, digits = 17), file.path(dir, "tree.nwk"))
}

export_table <- function(tbl, name, dir) {
  dir.create(dir)
  b      <- tbl$biom
  counts <- as(b$counts, "CsparseMatrix")
  ranks  <- names(tbl$taxonomy)
  seqs   <- b$sequences
  tree   <- b$tree

  write_text(colnames(counts), file.path(dir, "samples.txt"))

  cols <- c(list(.feature = rownames(counts)), as.list(tbl$taxonomy))
  if (!is.null(seqs)) {
    stopifnot(identical(names(seqs), rownames(counts)))
    cols$.sequence <- unname(seqs)
  }
  write_tsv(cols, file.path(dir, "features.tsv"))

  # Compressed columns (samples) with sorted rows (features) are already in
  # sample, feature order.
  j    <- rep(seq_len(ncol(counts)) - 1L, diff(counts@p))
  keep <- counts@x != 0
  stopifnot(!anyNA(keep), !is.unsorted(order(j, counts@i)))
  x    <- counts@x[keep]
  write_tsv(list(sample_index = j[keep], feature_index = counts@i[keep], value = x),
            file.path(dir, "counts.tsv"))

  if (!is.null(tree)) export_tree(tree, dir)

  list(
    name           = name,
    source_file    = basename(tbl$path),
    source_md5     = unname(tools::md5sum(tbl$path)),
    n_samples      = ncol(counts),
    n_features     = nrow(counts),
    nnz            = length(x),
    explicit_zeros = sum(!keep),
    counts_whole   = all(x == round(x)),
    counts_max     = max(x),
    taxonomy_ranks = I(as.character(ranks)),
    has_tree       = !is.null(tree),
    has_sequences  = !is.null(seqs),
    attributes     = file_attributes(tbl$path)
  )
}


# ---- One study --------------------------------------------------------------

export_study <- function(study) {
  files <- studies[[study]]
  dir   <- file.path(dump_root, study)
  unlink(dir, recursive = TRUE)
  dir.create(dir, recursive = TRUE)

  tables  <- lapply(file.path(biom_root, study, files), read_table)
  names(tables) <- names(files)
  samples <- unique(unlist(lapply(tables, function(t) colnames(t$biom$counts))))
  merged  <- merge_metadata(lapply(tables, `[[`, "metadata"), samples)

  write_tsv(c(list(.sample = samples), merged$columns),
            file.path(dir, "samples.tsv"))

  factor_info <- function(x) {
    if (is.factor(x)) list(ordered = is.ordered(x), levels = I(levels(x)))
  }

  table_info <- lapply(names(tables), function(name) {
    t    <- tables[[name]]
    info <- export_table(t, name, file.path(dir, name))
    info$metadata <- I(lapply(names(t$metadata), function(nm) {
      c(list(name      = nm,
             column    = unname(merged$from[[name]][nm]),
             hdf5_type = h5_typeof(t$path, paste0("/sample/metadata/", nm))),
        factor_info(t$metadata[[nm]]))
    }))
    info
  })

  column_info <- lapply(names(merged$columns), function(nm) {
    x    <- merged$columns[[nm]]
    uses <- vapply(names(tables), function(t) nm %in% merged$from[[t]], TRUE)
    c(list(name      = nm,
           type      = column_type(x),
           n_missing = sum(is.na(x)),
           tables    = I(names(tables)[uses])),
      factor_info(x))
  })

  write_json_file(list(
    study              = study,
    tables             = table_info,
    n_samples          = length(samples),
    samples            = I(samples),
    metadata           = column_info,
    metadata_conflicts = I(as.character(merged$conflicts))
  ), file.path(dir, "study.json"))

  for (t in table_info)
    message(sprintf("%-18s %-4s %4d samples (union %3d) %6d features %7d nnz",
                    study, t$name, t$n_samples, length(samples), t$n_features, t$nnz))
  if (length(merged$conflicts))
    message("  conflicting metadata: ", paste(merged$conflicts, collapse = ", "))
}

for (study in names(studies)) export_study(study)
