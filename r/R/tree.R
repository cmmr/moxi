#' Trees
#'
#' `moxi_add_tree()` stores a tree: a `"phylo"` object, which is the tree class of the
#' ape package, or a tree in Newick format. `moxi_phylo()` turns a stored tree into a `"phylo"` object, and
#' `moxi_newick()` into Newick text. `moxi_read_newick()` reads a tree without storing it. None of
#' them needs ape.
#'
#' @param x          An object of class `"moxi"`, or for `moxi_add_tree()` the name
#'                   of a file to add to; see *Adding to a file*. For `moxi_newick()`, it can also
#'                   be a `"phylo"` object.
#' @param tree       A `"phylo"` object; the name of a file in Newick format; or Newick text, which
#'                   begins with `(` or `[`. Its tip labels must be entries of the
#'                   axis. Entries that are not tips of the tree are allowed.
#'                   Nodes with one child or with more than two are fine.
#' @param name       Name of the tree. When it is left out, `moxi_add_tree()` calls a tree from a file
#'                   after that, without the ending, and others
#'                   `"tree1"`, `"tree2"` and so on: the first that nothing in `x` is called.
#'                   For `moxi_phylo()` it can be left out when there is only one tree.
#' @param axis       Name of the axis whose entries are the tips. For
#'                   `moxi_add_tree()` it can be left out when there is only one
#'                   feature axis, for `moxi_phylo()` when the name is enough. A
#'                   tree on the sample axis is a dendrogram of the samples.
#' @param rooted     Is the tree rooted? The default follows the rule of
#'                   `ape::is.rooted()`: it is, if it has a root edge or if its
#'                   root has at most two children. For Newick text, `[&R]` or `[&U]` before the
#'                   tree decides, and otherwise the number of children.
#' @param prune      For Newick text: `TRUE` leaves out tips that are not on the axis. They are an
#'                   error otherwise. For a `"phylo"` object, use `ape::keep.tip()` first.
#' @param node_labels What the labels of internal nodes are in Newick text: `"name"`, `"support"`, or
#'                   `"auto"`, which takes numbers for support values when all of them are from 0 to 100.
#' @param underscores_as_blanks `TRUE` lets underscores in the tip labels of Newick text stand for blanks,
#'                   where the axis has such an entry and the label is not in quotes.
#' @param attributes A named list of attributes, such as
#'                   `list(method = "FastTree 2.1")`.
#'
#' @details
#' `edge.length`, `node.label` and `root.edge` are kept. An empty node label is
#' stored as missing, and a missing one is returned as an empty label. A tree in
#' a file can also have a support value for every internal node, apart from the
#' labels. ape has no place for them: `moxi_phylo()` returns them as the element
#' `node.support`, and `moxi_add_tree()` stores an element of that name. So does `moxi_read_newick()`:
#' what is a support value and what a name is told apart by the rules of the program `moxi`, which
#' ape leaves to the user.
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
#'   new hash, invisibly. `moxi_phylo()` and `moxi_read_newick()`
#'   return a `"phylo"` object, and `moxi_newick()` returns a string.
#' @export
#' @examples
#' x <- moxi_read(system.file("extdata", "hmp50.moxi", package = "moxi"))
#' tree <- moxi_phylo(x)
#' str(tree)
#'
#' y <- moxi_new(samples = "s1")
#' y <- moxi_add_axis(y, "asvs", moxi_fields(x, "16s_features"), feature = TRUE)
#' y <- moxi_add_tree(y, tree, name = "phylogeny")
#'
#' z <- moxi_new(samples = c("s1", "s2", "s3"))
#' z <- moxi_add_tree(z, "((s1:1,s2:2)95:0.5,s3:3);", axis = "samples")
#' moxi_newick(z)
moxi_add_tree <- function (x, tree, name = NULL, axis = NULL, rooted = NULL, prune = FALSE, node_labels = c("auto", "name", "support"),
                           underscores_as_blanks = FALSE, attributes = list(), step = NULL) {
  if (is_path(x)) return(add_to_file(moxi_add_tree, "moxi_add_tree", match.call(), parent.frame()))
  no_step(step)
  check_moxi(x)
  axis  <- feature_axis(x, axis)
  check_flag(prune, "prune")
  check_flag(underscores_as_blanks, "underscores_as_blanks")
  node_labels <- match.arg(node_labels)
  source <- if (is.character(tree)) newick_source(tree)
  if (is.null(name)) name <- if (!is.null(source$name)) source$name else free_name(x, "tree")
  check_new_name(x, name, "a tree")
  ids  <- row.names(x$axes[[axis]]$fields)
  what <- paste0("tree '", name, "'")
  if (!is.null(source)) {
    t <- newick_to_tree(source$text, ids, what, prune, node_labels, underscores_as_blanks)
  } else {
    if (prune || underscores_as_blanks || node_labels != "auto") fail(what, ": `prune`, `node_labels` and `underscores_as_blanks` are for Newick text; ape::keep.tip() drops tips")
    t <- phylo_to_tree(tree, ids, what)
  }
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


#' @rdname moxi_add_tree
#' @export
moxi_newick <- function (x, name = NULL, axis = NULL) {
  if (inherits(x, "phylo")) {
    ids <- as.character(x$tip.label)
    t   <- phylo_to_tree(x, ids, "the tree")
  } else {
    check_moxi(x)
    t   <- x$trees[[pick_on_axis(x, x$trees, name, axis, "tree")]]
    ids <- row.names(x$axes[[t$axis]]$fields)
  }
  numbers <- function (v) if (is.null(v)) NULL else as.double(v)
  .Call(C_moxi_r_write_newick, ids, t$rooted, as.integer(t$parent), numbers(t$length), t$label, numbers(t$support))
}


#' @rdname moxi_add_tree
#' @export
moxi_read_newick <- function (tree, node_labels = c("auto", "name", "support")) {
  if (!is.character(tree)) fail("`tree` must be Newick text or the name of a file")
  t <- newick_to_tree(newick_source(tree)$text, NULL, "the tree", FALSE, match.arg(node_labels), FALSE)
  tree_to_phylo(t, attr(t, "tips"))
}


# The text of a tree, and the name of its file without the ending. A string that begins with a
# parenthesis or a bracket is the text itself, as no file is called so.
newick_source <- function (tree) {
  if (length(tree) < 1L || anyNA(tree)) fail("a tree in Newick format must be text or the name of a file")
  if (length(tree) > 1L || grepl("^[[:space:]]*[([]", tree)) return(list(text = paste(tree, collapse = "\n")))
  if (!file.exists(tree)) fail("there is no file '", tree, "'; Newick text begins with '('")
  text <- readChar(tree, file.size(tree), useBytes = TRUE)
  Encoding(text) <- "UTF-8"
  name <- sub("([.](nwk|tree|txt|gz))+$", "", basename(tree), ignore.case = TRUE)
  if (name == basename(tree)) name <- sub("(.)[.][^.]*$", "\\1", name)
  list(text = sub("^\ufeff", "", text), name = name)
}


newick_to_tree <- function (text, ids, what, prune, node_labels, underscores_as_blanks) {
  how <- prune + 2L * underscores_as_blanks
  kind <- match(node_labels, c("auto", "name", "support")) - 1L
  t <- tryCatch(.Call(C_moxi_r_read_newick, text, ids, as.integer(how), kind),
                moxi_error = function (e) fail(what, ": ", conditionMessage(e), class = class(e)[[1L]]))
  if (is.character(t)) {
    fail(what, ": ", t[[1L]], "; ", if (is.na(t[[2L]])) "`prune = TRUE` leaves such tips out" else "`underscores_as_blanks = TRUE` lets these stand for them")
  }
  if (!is.na(t$odd)) {
    warning(what, ": the numbers at internal nodes are taken for names, since ", t$odd, " is not from 0 to 100; use node_labels = \"support\" ",
            "if they are support values", call. = FALSE)
  }
  if (!is.na(t$with_blanks)) {
    warning(what, ": the tip '", t$with_blanks, "' is not on the axis, which has names with blanks; `underscores_as_blanks = TRUE` lets ",
            "underscores in the tree stand for them", call. = FALSE)
  }
  structure(t[c("rooted", "parent", "length", "label", "support")], tips = t$tips)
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
