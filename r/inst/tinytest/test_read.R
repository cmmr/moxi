source("helper.R")

file <- system.file("extdata", "hmp50.moxi", package = "moxi")
x <- moxi_read(file)

expect_inherits(x, "moxi")
expect_equal(x$version, "0.3")
expect_true(moxi_validate(file))
expect_equal(names(x$axes), c("samples", "16s_features"))
expect_equal(x$attributes$title, "Human Microbiome Project - 50 Sample Demo")
expect_equal(x$attributes$identifier, "hmp50")
expect_inherits(x$attributes$file_written, "POSIXct")

# metadata: identifiers are row names, types are those of the file
samples <- moxi_fields(x)
expect_equal(dim(samples), c(50L, 4L))
expect_equal(row.names(samples)[1:2], c("HMP01", "HMP02"))
expect_identical(samples["HMP03", "Age"], 28L)
expect_identical(levels(samples$`Body Site`), c("Anterior nares", "Buccal mucosa", "Mid vagina", "Saliva", "Stool"))
expect_identical(moxi_fields(x, "16s_features"), x$axes$`16s_features`$fields)
expect_error(moxi_fields(x, "its"), "no axis named")

# the matrix, from the object and straight from the file
counts <- moxi_matrix(x)
expect_equal(dim(counts), c(50L, 490L))
expect_true(is.integer(counts))
expect_equal(sum(counts > 0), 2487)
expect_identical(rownames(counts), row.names(samples))
expect_identical(moxi_matrix(file), counts)
expect_identical(moxi_matrix(x, "16s"), counts)

# the tree and the taxonomy
tree <- moxi_phylo(x)
expect_equal(length(tree$tip.label), 490L)
expect_equal(tree$Nnode, 489L)
taxonomy <- moxi_hierarchy(x)
expect_equal(names(taxonomy), c("Kingdom", "Phylum", "Class", "Order", "Family", "Genus"))
expect_equal(row.names(taxonomy), colnames(counts))

# the summary of a file and of an object
info <- moxi_info(file)
expect_equal(info$sha256, x$sha256)
expect_equal(nchar(info$sha256), 64L)
expect_equal(info$file_size, file.size(file))
expect_equal(info$axes, data.frame(name = c("samples", "16s_features"), feature = c(FALSE, TRUE), length = c(50, 490),
                                   n_fields = c(4L, 7L), stringsAsFactors = FALSE))
expect_equal(info$matrices$type, "uint16")
expect_equal(info$matrices$layout, "sparse")
expect_equal(info$matrices$n_stored, 2487)
expect_equal(info$trees$n_internal, 489)
expect_equal(info$default, "16s")
expect_equal(info$attributes, x$attributes)
same_parts <- c("version", "sha256", "default", "attributes", "axes", "trees", "hierarchies")
expect_equal(unclass(summary(x))[same_parts], unclass(info)[same_parts])
shown <- gsub("\u251c\u2500\u2500", "|--", gsub("\u2514\u2500\u2500", "`--", gsub("\u00d7", "x", format(info, width = 200L), fixed = TRUE), fixed = TRUE), fixed = TRUE)
expect_equal(shown[[1L]], "<moxi> hmp50.moxi")
expect_true("|-- @identifier hmp50" %in% shown || "`-- @identifier hmp50" %in% shown)
expect_false(any(grepl("file_writ|derived_from", shown)))
expect_equal(shown[match("axes", shown):length(shown)], c(
  "axes", "|-- samples <n = 50, 4 fields>", "`-- 16s_features <n = 490, 7 fields>",
  "    |-- 16s_phylogeny <tree: rooted>", "    `-- 16s_taxonomy <hierarchy: Kingdom, Phylum, Class, Order, Family, Genus>", "",
  "matrices", "`-- 16s <uint16: 50 samples x 490 16s_features>"))
expect_stdout(print(x), "16s_taxonomy")
expect_true(all(nchar(format(x, width = 30L), "width") <= 30L))

# reading, writing and reading again changes nothing
again <- temp_moxi()
hash  <- moxi_write(x, again, file_written = x$attributes$file_written, file_writer = x$attributes$file_writer)
y     <- moxi_read(again)
expect_equal(hash, y$sha256)
expect_true(same(x, y))
expect_equal(hash, moxi_write(y, again, file_written = x$attributes$file_written, file_writer = x$attributes$file_writer))
