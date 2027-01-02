#' Trees
#'
#' `moxi_add_tree()` stores a `"phylo"` object, the tree class of the ape
#' package. `moxi_phylo()` turns a stored tree into one. Neither needs ape.
#'
#' @param x          An object of class `"moxi"`, or for `moxi_add_tree()` the name
#'                   of a file to add to; see *Adding to a file*.
#' @param tree       A `"phylo"` object. Its tip labels must be entries of the
#'                   axis. Entries that are not tips of the tree are allowed. To
#'                   drop tips that are not on the axis, use `ape::keep.tip()`
#'                   first. Nodes with one child or with more than two are fine.
#' @param name       Name of the tree. When it is left out, `moxi_add_tree()` calls it
#'                   `"tree1"`, `"tree2"` and so on: the first that nothing in `x` is called.
#'                   For `moxi_phylo()` it can be left out when there is only one tree.
#' @param axis       Name of the axis whose entries are the tips. For
#'                   `moxi_add_tree()` it can be left out when there is only one
#'                   feature axis, for `moxi_phylo()` when the name is enough. A
#'                   tree on the sample axis is a dendrogram of the samples.
#' @param rooted     Is the tree rooted? The default follows the rule of
#'                   `ape::is.rooted()`: it is, if it has a root edge or if its
#'                   root has at most two children.
#' @param attributes A named list of attributes, such as
#'                   `list(method = "FastTree 2.1")`.
#'
#' @details
#' `edge.length`, `node.label` and `root.edge` are kept. An empty node label is
#' stored as missing, and a missing one is returned as an empty label. A tree in
#' a file can also have a support value for every internal node, apart from the
#' labels. ape has no place for them: `moxi_phylo()` returns them as the element
#' `node.support`, and `moxi_add_tree()` stores an element of that name.
#'
#' The tips of the result are in the order of the axis. A `"phylo"` object has
#' no mark for an unrooted tree whose root has two children, so `rooted` in
#' `x$trees` is the only place that says so.
#' @param step       When adding to a file: what else to say about it in its history, as a list
#'                   with any of `citations`, `inputs`, `environment` and `duration`; see
#'                   *Adding to a file* in [moxi_add_matrix()].
#'
#' @inheritSection moxi_add_matrix Adding to a file
#' @return `moxi_add_tree()` returns `x` with the tree added, or for a file its
#'   new hash, invisibly. `moxi_phylo()`
#'   returns a `"phylo"` object.
#' @export
#' @examples
#' x <- moxi_read(system.file("extdata", "hmp50.moxi", package = "moxi"))
#' tree <- moxi_phylo(x)
#' str(tree)
#'
#' y <- moxi_new(samples = "s1")
#' y <- moxi_add_axis(y, "asvs", moxi_fields(x, "16s_features"), feature = TRUE)
#' y <- moxi_add_tree(y, tree, name = "phylogeny")
moxi_add_tree <- function (x, tree, name = NULL, axis = NULL, rooted = NULL, attributes = list(), step = NULL) {
  if (is_path(x)) return(add_to_file(moxi_add_tree, "moxi_add_tree", match.call(), parent.frame()))
  no_step(step)
  check_moxi(x)
  axis  <- feature_axis(x, axis)
  if (is.null(name)) name <- free_name(x, "tree")
  check_new_name(x, name, "a tree")
  t <- phylo_to_tree(tree, row.names(x$axes[[axis]]$fields), paste0("tree '", name, "'"))
  if (!is.null(rooted)) {
    check_flag(rooted, "rooted")
    t$rooted <- rooted
  }
  x$trees <- append_named(x$trees, name, c(list(axis = axis), t, list(attributes = as.list(attributes))))
  x
}


#' @rdname moxi_add_tree
#' @export
moxi_phylo <- function (x, name = NULL, axis = NULL) {
  check_moxi(x)
  t <- x$trees[[pick_on_axis(x, x$trees, name, axis, "tree")]]
  tree_to_phylo(t, row.names(x$axes[[t$axis]]$fields))
}


# Node numbers. In a moxi tree over n axis entries, nodes 1 .. n are the
# entries, internal nodes follow, and a parent has a larger number than its
# children. In a phylo with k tips, nodes 1 .. k are the tips and the root is
# k + 1. Internal nodes are numbered in reverse here, which makes a phylo
# whose parents come before their children, and the reverse again on the way
# back gives the same file.

tree_to_phylo <- function (t, ids) {
  n      <- length(ids)
  parent <- as.integer(t$parent)
  nodes  <- length(parent)
  if (nodes < n) fail("the tree has fewer nodes than its axis has entries")
  m <- nodes - n
  if (m == 0L) fail("no entry of the axis is in this tree")
  kept   <- which(!is.na(parent[seq_len(n)]))
  k      <- length(kept)
  number <- integer(nodes)
  number[kept] <- seq_len(k)
  number[n + seq_len(m)] <- k + m:1L

  # One pass from the tips to the root: the first tip and the number of edges
  # in each clade, the edge above it included.
  child <- c(kept, n + seq_len(m - 1L))
  first <- number
  first[n + seq_len(m)] <- k + 1L
  size  <- rep(1L, nodes)
  for (i in child) {
    p <- parent[[i]]
    if (first[[i]] < first[[p]]) first[[p]] <- first[[i]]
    size[[p]] <- size[[p]] + size[[i]]
  }
  # One pass back: the row of each edge, so that every clade is a run of rows
  # and clades are in the order of their first tip.
  child <- child[order(-parent[child], first[child])]
  row   <- integer(nodes)
  free  <- integer(nodes)
  for (i in child) {
    p <- parent[[i]]
    row[[i]]  <- free[[p]] + 1L
    free[[i]] <- row[[i]]
    free[[p]] <- free[[p]] + size[[i]]
  }
  child[row[child]] <- child

  back <- m:1L
  out  <- list(edge = cbind(number[parent[child]], number[child], deparse.level = 0))
  if (!is.null(t$length)) out$edge.length <- as.vector(t$length)[child]
  out$Nnode <- m
  if (!is.null(t$label)) {
    label <- t$label[back]
    label[is.na(label)] <- ""
    out$node.label <- label
  }
  out$tip.label <- ids[kept]
  if (!is.null(t$length) && !is.na(t$length[[nodes]])) out$root.edge <- t$length[[nodes]]
  if (!is.null(t$support)) out$node.support <- as.vector(t$support)[back]
  structure(out, class = "phylo", order = "cladewise")
}


phylo_to_tree <- function (phy, ids, what) {
  if (!inherits(phy, "phylo") || !is.list(phy)) fail(what, ": it must be a \"phylo\" object")
  tips <- as.character(phy$tip.label)
  edge <- phy$edge
  k <- length(tips)
  m <- as.integer(phy$Nnode)
  n <- length(ids)
  if (!is.matrix(edge) || ncol(edge) != 2L || length(m) != 1L || is.na(m) || m < 1L || k < 1L) fail(what, ": it is malformed")
  storage.mode(edge) <- "integer"
  above <- edge[, 1L]
  below <- edge[, 2L]
  root  <- setdiff(k + seq_len(m), below)
  if (anyNA(edge) || nrow(edge) != k + m - 1L || any(above <= k) || any(above > k + m) || any(below < 1L) ||
      any(below > k + m) || anyDuplicated(below) || length(root) != 1L || !all(k + seq_len(m) %in% above))
    fail(what, ": it is malformed; every node but the root needs one parent, and every internal node a child")
  tip <- match(tips, ids)
  if (anyNA(tip)) {
    fail(what, ": ", sum(is.na(tip)), " tips are not on the axis, such as '", tips[is.na(tip)][[1L]],
         "'; ape::keep.tip() can drop them")
  }
  if (anyDuplicated(tip)) fail(what, ": the tip label '", tips[anyDuplicated(tip)], "' is not unique")

  # Internal nodes from the root down: a parent comes before its children.
  inner <- below > k
  if (all(above[inner] < below[inner])) {
    down <- k + seq_len(m)
  } else {
    children <- split(below[inner], factor(above[inner], levels = k + seq_len(m)))
    down <- layer <- root
    while (length(layer <- unlist(children[as.character(layer)], use.names = FALSE)) > 0L) down <- c(down, layer)
    if (length(down) != m) fail(what, ": it is malformed; it has a cycle")
  }
  number <- integer(k + m)
  number[seq_len(k)] <- tip
  number[rev(down)]  <- n + seq_len(m)
  parent <- rep(NA_integer_, n + m)
  parent[number[below]] <- number[above]

  len <- NULL
  if (!is.null(phy$edge.length) || !is.null(phy$root.edge)) {
    len <- rep(NA_real_, n + m)
    if (!is.null(phy$edge.length)) {
      if (length(phy$edge.length) != nrow(edge)) fail(what, ": it must have one length per edge")
      len[number[below]] <- as.double(phy$edge.length)
    }
    if (!is.null(phy$root.edge)) len[[n + m]] <- as.double(phy$root.edge)[[1L]]
  }
  per_node <- function (v, name) {
    if (is.null(v)) return(NULL)
    if (length(v) != m) fail(what, ": `", name, "` must have one element per internal node")
    v[rev(down) - k]
  }
  label <- per_node(phy$node.label, "node.label")
  if (!is.null(label)) {
    label <- as.character(label)
    label[!is.na(label) & label == ""] <- NA
    if (all(is.na(label))) label <- NULL
  }
  support <- per_node(phy$node.support, "node.support")
  if (!is.null(support)) support <- as.double(support)

  list(rooted = !is.null(phy$root.edge) || sum(above == root) <= 2L, parent = parent, length = len, label = label,
       support = support)
}
