source("helper.R")

tips <- c("c", "z", "a", "e", "b", "d") # z is not in the tree
x <- moxi_new(samples = c("s1", "s2"))
x <- moxi_add_axis(x, "f", tips, feature = TRUE)

# Every clade as text: "tips: length above it, label".
clades <- function (tree) {
  k <- length(tree$tip.label)
  below <- function (node) {
    if (node <= k) return(tree$tip.label[[node]])
    sort(unlist(lapply(tree$edge[tree$edge[, 1L] == node, 2L], below)))
  }
  label <- c(rep("", k), if (is.null(tree$node.label)) rep("", tree$Nnode) else tree$node.label)
  length <- tree$edge.length[match(seq_len(k + tree$Nnode), tree$edge[, 2L])]
  sort(vapply(seq_len(k + tree$Nnode), function (i) {
    paste0(paste(below(i), collapse = ""), ": ", format(length[i]), ", ", label[i])
  }, ""))
}

tree <- small_tree()
y    <- moxi_add_tree(x, tree)
t    <- y$trees$tree1
expect_equal(t$parent, c(7L, NA, 8L, 7L, 8L, 7L, 9L, 9L, NA))
expect_equal(t$length, c(0, NA, 0.1, 3, 0.25, 2, 1.5, 0.5, NA))
expect_equal(t$label, c("y", "x", NA))
expect_true(t$rooted)

z    <- round_trip(y)
expect_true(same(z, round_trip(z)))
back <- moxi_phylo(z)
expect_inherits(back, "phylo")
expect_equal(back$tip.label, c("c", "a", "e", "b", "d"))
expect_equal(back$Nnode, 3L)
expect_true(is.integer(back$edge))
expect_equal(clades(back), clades(tree))
expect_equal(attr(back, "order"), "cladewise")
again <- moxi_add_tree(x, back)
expect_identical(again$trees, y$trees)

# nodes that are numbered the other way round
odd <- tree
odd$edge[, 1L] <- c(7L, 8L, 8L, 7L, 6L, 6L, 6L)
odd$edge[, 2L] <- c(8L, 1L, 2L, 6L, 3L, 4L, 5L)
odd$node.label <- c("y", "", "x")
expect_equal(clades(odd), clades(tree))
expect_equal(clades(moxi_phylo(moxi_add_tree(x, odd))), clades(tree))

# rooted or not, by ape's rule or as told
three <- structure(list(edge = matrix(c(4L, 4L, 4L, 1L, 2L, 3L), ncol = 2L), Nnode = 1L, tip.label = c("a", "b", "c")),
                   class = "phylo")
t <- moxi_add_tree(x, three)$trees$tree1
expect_false(t$rooted)
expect_null(t$length)
expect_null(t$label)
expect_true(moxi_add_tree(x, three, rooted = TRUE)$trees$tree1$rooted)
three$root.edge <- 0.5
y <- round_trip(moxi_add_tree(x, three))
expect_true(y$trees$tree1$rooted)
expect_equal(moxi_phylo(y)$root.edge, 0.5)
expect_false(round_trip(moxi_add_tree(x, tree, rooted = FALSE))$trees$tree1$rooted)

# missing lengths, a node with one child, support values
some <- structure(list(
  edge = matrix(c(3L, 4L, 5L, 4L, 5L, 1L, 4L, 2L)[c(1, 2, 3, 2, 4, 5, 6, 8)], ncol = 2L), Nnode = 3L,
  edge.length = c(1, NA, 0.1, 2), tip.label = c("d", "e"), node.support = c(NA, 99, 0.5)), class = "phylo")
some$edge <- matrix(c(3L, 4L, 5L, 4L, 4L, 5L, 1L, 2L), ncol = 2L)
y <- moxi_add_tree(x, some)
z <- round_trip(y)
expect_true(same(z, round_trip(z)))
back <- moxi_phylo(z)
expect_equal(back$node.support, c(NA, 99, 0.5))
expect_equal(sort(back$edge.length, na.last = TRUE), c(0.1, 1, 2, NA), tolerance = 1e-7)

# an axis with no entry in the tree
y <- x
y$trees$none <- list(axis = "f", rooted = TRUE, parent = rep(NA_integer_, 6L), length = NULL, label = NULL, support = NULL,
                     attributes = list())
z <- round_trip(y)
expect_true(same(z, round_trip(z)))
expect_error(moxi_phylo(z), "no entry")

# several trees, whose names differ also on different axes
y <- moxi_add_tree(x, tree)
expect_error(moxi_add_tree(y, tree, name = "Tree1"), "there already is a tree named 'tree1'")
two <- structure(list(edge = matrix(c(3L, 3L, 1L, 2L), ncol = 2L), Nnode = 1L, tip.label = c("s2", "s1")), class = "phylo")
y <- round_trip(moxi_add_tree(y, two, axis = "samples"))
expect_equal(names(y$trees), c("tree1", "tree2"))
expect_error(moxi_phylo(y), "more than one")
expect_equal(moxi_phylo(y, axis = "samples")$tip.label, c("s1", "s2"))
expect_equal(clades(moxi_phylo(y, "tree1", "f")), clades(tree))
expect_error(moxi_phylo(y, "other"), "no tree matches")

# trees that are not
expect_error(moxi_add_tree(x, 1:3), "phylo")
bad <- tree; bad$tip.label[1] <- "q"
expect_error(moxi_add_tree(x, bad), "not on the axis")
bad <- tree; bad$tip.label[1] <- "b"
expect_error(moxi_add_tree(x, bad), "not unique")
bad <- tree; bad$edge[1, 1] <- 7L
expect_error(moxi_add_tree(x, bad), "malformed")
bad <- tree; bad$edge.length <- 1
expect_error(moxi_add_tree(x, bad), "one length per edge")
y <- moxi_add_tree(x, tree)
y$trees$tree1$parent[1] <- 1L
expect_error(moxi_write(y, temp_moxi()), "tree")


# ---- Newick text -----------------------------------------------------------------

x <- moxi_new(samples = c("a b", "c'd", "e_f", "g"))
text <- "((a_b:1,('c''d':1e-07,g:.5):2)'95:x':3,e_f)0.5;"
expect_error(moxi_add_tree(x, text, axis = "samples"), "where the tree has underscores; `underscores_as_blanks = TRUE` lets these stand for them")
expect_error(moxi_add_tree(x, "(x,g);", axis = "samples"), "1 of the 2 tips are not on the axis, the first is 'x'; `prune = TRUE`")
expect_error(moxi_add_tree(x, "(x,y);", axis = "samples"), "no tip of the tree")
expect_error(moxi_add_tree(x, "((g);", axis = "samples"), "tree 'tree1': .*line 1: a '[(]' is never closed", class = "moxi_invalid")
expect_error(moxi_add_tree(x, "no such file.nwk", axis = "samples"), "there is no file", class = "moxi_usage")
expect_error(moxi_add_tree(x, tree, axis = "samples", prune = TRUE), "ape::keep.tip")
y <- moxi_add_tree(x, text, axis = "samples", underscores_as_blanks = TRUE)
t <- y$trees$tree1
expect_equal(t$parent, c(6L, 5L, 7L, 5L, 6L, 7L, NA))
expect_equal(t$length, c(1, 1e-7, NA, 0.5, 2, 3, NA))
expect_equal(t$label, c(NA, "x", NA))
expect_equal(t$support, c(NA, 95, NA))
expect_true(t$rooted)
newick <- "('e_f',('a b':1,('c''d':1e-07,g:0.5):2)'95:x':3);"
expect_equal(moxi_newick(y), newick)
expect_equal(moxi_newick(round_trip(y)), newick)
expect_equal(round_trip(moxi_add_tree(x, newick, axis = "samples"))$trees$tree1[1:6], round_trip(y)$trees$tree1[1:6])

# from a file, which gives the name
file <- file.path(tempdir(), "clusters.nwk")
writeLines(enc2utf8(c("[&U] (('a b',zz)70,", "e_f,(g,'\u00e9')57387);")), file, useBytes = TRUE)
expect_warning(y <- moxi_add_tree(x, file, axis = "samples", prune = TRUE), "57387 is not from 0 to 100")
expect_equal(names(y$trees), "clusters")
expect_equal(y$trees$clusters$label, c("70", "57387", NA))
expect_false(y$trees$clusters$rooted)
y <- moxi_add_tree(x, readLines(file, encoding = "UTF-8"), axis = "samples", prune = TRUE, node_labels = "support")
expect_equal(y$trees$tree1$support, c(70, 57387, NA))
expect_equal(moxi_newick(y), "('e_f',('a b')70,(g)[&support=57387]);")

# without an axis, as a "phylo" object
phy <- moxi_read_newick("(b:1,('a 1':2,\u00e9:3)95:4);")
expect_inherits(phy, "phylo")
expect_equal(phy$tip.label, c("b", "a 1", "\u00e9"))
expect_equal(phy$edge, rbind(c(4L, 1L), c(4L, 5L), c(5L, 2L), c(5L, 3L)))
expect_equal(phy$edge.length, c(1, 4, 2, 3))
expect_equal(phy$node.support, c(NA, 95))
expect_null(phy$node.label)
expect_equal(moxi_newick(phy), "(b:1,('a 1':2,\u00e9:3)95:4);")
expect_equal(moxi_newick(moxi_read_newick(moxi_newick(tree))), moxi_newick(tree))
expect_error(moxi_read_newick(5), "must be Newick text")
