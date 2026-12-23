source("helper.R")

tips <- c("c", "z", "a", "e", "b", "d") # z is not in the tree
x <- moxi_new(samples = c("s1", "s2"))
x <- moxi_add_axis(x, "f", tips)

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
t    <- y$trees$phylogeny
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
t <- moxi_add_tree(x, three)$trees$phylogeny
expect_false(t$rooted)
expect_null(t$length)
expect_null(t$label)
expect_true(moxi_add_tree(x, three, rooted = TRUE)$trees$phylogeny$rooted)
three$root.edge <- 0.5
y <- round_trip(moxi_add_tree(x, three))
expect_true(y$trees$phylogeny$rooted)
expect_equal(moxi_phylo(y)$root.edge, 0.5)
expect_false(round_trip(moxi_add_tree(x, tree, rooted = FALSE))$trees$phylogeny$rooted)

# missing lengths, a node with one child, support values, float32 lengths
some <- structure(list(
  edge = matrix(c(3L, 4L, 5L, 4L, 5L, 1L, 4L, 2L)[c(1, 2, 3, 2, 4, 5, 6, 8)], ncol = 2L), Nnode = 3L,
  edge.length = c(1, NA, 0.1, 2), tip.label = c("d", "e"), node.support = c(NA, 99, 0.5)), class = "phylo")
some$edge <- matrix(c(3L, 4L, 5L, 4L, 4L, 5L, 1L, 2L), ncol = 2L)
y <- moxi_add_tree(x, some)
y$trees$phylogeny$length <- moxi_type(y$trees$phylogeny$length, "float32")
z <- round_trip(y)
expect_true(same(z, round_trip(z)))
expect_equal(attr(z$trees$phylogeny$length, "moxi_type"), "float32")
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

# several trees, also of the same name on different axes
y <- moxi_add_tree(x, tree)
expect_error(moxi_add_tree(y, tree), "already")
two <- structure(list(edge = matrix(c(3L, 3L, 1L, 2L), ncol = 2L), Nnode = 1L, tip.label = c("s2", "s1")), class = "phylo")
y <- round_trip(moxi_add_tree(y, two, axis = "sample"))
expect_equal(names(y$trees), c("phylogeny", "phylogeny"))
expect_error(moxi_phylo(y), "more than one")
expect_equal(moxi_phylo(y, axis = "sample")$tip.label, c("s1", "s2"))
expect_equal(clades(moxi_phylo(y, "phylogeny", "f")), clades(tree))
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
y$trees$phylogeny$parent[1] <- 1L
expect_error(moxi_write(y, temp_moxi()), "tree")
