/*
 * newick.c - trees from and to text.
 *
 * The library reads and writes Newick text (moxi_read_newick in moxi.h); docs/newick.md
 * describes its rules for users of the program. Here is what is around it: messages with the name of
 * the file, and trees as tables.
 *
 * A tree can also be a table with one row per node, which holds everything that a moxi file can. Its
 * columns are
 *   node      the name of the row, any text that occurs once
 *   parent    the row of the parent; missing for the root
 *   tip       the identifier on the axis; missing for an internal node. Without
 *             this column, a node that has no children is a tip, and its name
 *             is the identifier
 *   length, label, support   optional
 * An internal node comes after all internal nodes below it.
 *
 * SPDX-License-Identifier: MIT
 */
#include "cli.h"

#include <stdlib.h>
#include <string.h>

/* ---- Newick text ------------------------------------------------------------- */

/* The library says "line 3: ..."; the program says it with the name of the file. */
CLI_NORETURN static void die_reading(const char *path, const char *err)
{
    const char *rest = strstr(err, ": ");
    if (strncmp(err, "line ", 5) == 0 && rest != NULL) die_at(path, strtoul(err + 5, NULL, 10), "%s", rest + 2);
    die("%s: %s", path, err);
}

static void read_newick(moxi_newick *t, const char *path, const char *text, size_t n, int node_labels)
{
    moxi_newick_options o;
    char err[400] = "out of memory";
    memset(&o, 0, sizeof o);
    o.node_labels = node_labels;
    o.errbuf = err;
    o.errbuf_size = sizeof err;
    if (moxi_read_newick(text, n, &o, t) != MOXI_OK) die_reading(path, err);
    if (t->odd_number.ptr != NULL)
        warn("%s: the numbers at internal nodes are taken for names, since %s is not from 0 to 100; use --node-labels support if they "
             "are support values",
             path, show_n(t->odd_number.ptr, t->odd_number.len));
}

/* ---- a table of nodes ------------------------------------------------------ */

enum { N_PARENT, N_TIP, N_LENGTH, N_LABEL, N_SUPPORT, N_COLUMNS };
static const char *const NODE_COLUMNS[N_COLUMNS] = {"parent", "tip", "length", "label", "support"};

/* Does this text begin with the header of a table of nodes? */
static int is_node_table(const char *s)
{
    char word[5];
    if (*s == '#') s++;
    if (strlen(s) < 5 || (s[4] != '\t' && s[4] != ',' && s[4] != ';')) return 0;
    memcpy(word, s, 4);
    word[4] = '\0';
    return same_nocase(word, "node");
}

typedef struct node_row {
    const char *cell[N_COLUMNS]; /* NULL = missing */
    uint64_t line;
    uint32_t parent; /* a row, or CLI_NONE */
    uint32_t number; /* among the tips, or among the internal nodes */
    int is_tip, has_child;
} node_row;

static double node_number(const char *path, const node_row *r, int column)
{
    double x;
    int kind = parse_number(r->cell[column], &x);
    if (kind == NUM_NOT || kind == NUM_RANGE)
        die_at(path, r->line, "'%s' is not a number (column '%s')", show(r->cell[column]), NODE_COLUMNS[column]);
    return x;
}

static void read_nodes(moxi_newick *t, arena *mem, const char *path, const char *text, size_t n, int sep, int quotes)
{
    table in;
    idset names;
    node_row *row = NULL;
    int where[N_COLUMNS], k;
    size_t n_rows = 0, cap = 0, i, j, last = 0, root_children = 0, n_tips = 0, n_inner = 0;

    memset(&names, 0, sizeof names);
    table_open_text(&in, path, text, n, sep, quotes);
    table_distinct(&in);
    for (k = 0; k < N_COLUMNS; k++) where[k] = -1;
    for (j = 0; j < in.n_names; j++) {
        for (k = 0; k < N_COLUMNS && strcmp(in.names[j], NODE_COLUMNS[k]) != 0; k++) {}
        if (k == N_COLUMNS)
            die_at(path, 1, "a table of nodes has no column '%s', only node, parent, tip, length, label and support", show(in.names[j]));
        where[k] = (int)j + 1;
    }
    if (where[N_PARENT] < 0) die_at(path, 1, "the table of nodes has no column 'parent'");
    while (table_next(&in)) {
        node_row *r;
        const char *name = CELL(&in, 0);
        if (!in.quoted[0] && name[0] == '#') continue;
        if (name[0] == '\0') die_at(path, in.line, "a node has no name");
        if (n_rows >= CLI_NONE - 2) die("%s: the tree has too many nodes", path);
        if (ids_add(&names, name) != n_rows) die_at(path, in.line, "the node '%s' occurs twice", show(name));
        GROW(row, cap, n_rows + 1);
        r = &row[n_rows++];
        memset(r, 0, sizeof *r);
        r->line = in.line;
        r->parent = CLI_NONE;
        for (k = 0; k < N_COLUMNS; k++) {
            const char *s = where[k] > 0 && (size_t)where[k] < in.n_cells ? CELL(&in, where[k]) : "";
            /* quotes make "" and "NA" ordinary text, as in metadata */
            if (is_na(s) && !(*s == '\0' ? k == N_LABEL && where[k] > 0 && (size_t)where[k] < in.n_cells && in.quoted[where[k]]
                                         : k != N_LENGTH && k != N_SUPPORT && in.quoted[where[k]]))
                continue;
            r->cell[k] = arena_put(mem, s, strlen(s));
        }
    }
    table_close(&in);

    for (i = 0; i < n_rows; i++) {
        if (row[i].cell[N_PARENT] == NULL) continue;
        row[i].parent = ids_find(&names, row[i].cell[N_PARENT]);
        if (row[i].parent == CLI_NONE) die_at(path, row[i].line, "the parent '%s' is not in the table", show(row[i].cell[N_PARENT]));
        row[row[i].parent].has_child = 1;
    }
    for (i = 0; i < n_rows; i++) {
        node_row *r = &row[i];
        r->is_tip = where[N_TIP] > 0 ? r->cell[N_TIP] != NULL : !r->has_child;
        if (r->is_tip && r->has_child) die_at(path, r->line, "the node '%s' is a tip, but it has children", show(names.id[i]));
        if (!r->is_tip && !r->has_child)
            die_at(path, r->line, "the node '%s' has no children, and no identifier in the column 'tip'", show(names.id[i]));
        r->number = (uint32_t)(r->is_tip ? n_tips++ : n_inner++);
        if (!r->is_tip) last = i;
    }
    t->n_tips = n_tips;
    t->n_nodes = (uint64_t)n_tips + n_inner;
    t->parent = (uint32_t *)cli_alloc(n_rows, sizeof *t->parent);
    t->tip = (moxi_str *)cli_alloc(n_tips, sizeof *t->tip);
    t->tip_quoted = (uint8_t *)cli_alloc(n_tips, 1);
    if (where[N_LENGTH] > 0) {
        t->length = (double *)cli_alloc(n_rows, sizeof *t->length);
        t->has_length = bitmap_new(n_rows);
    }
    if (where[N_LABEL] > 0) t->label = (moxi_str *)cli_alloc(n_inner, sizeof *t->label);
    if (where[N_SUPPORT] > 0) {
        t->support = (double *)cli_alloc(n_inner, sizeof *t->support);
        t->has_support = bitmap_new(n_inner);
    }
    for (i = 0; i < n_rows; i++) {
        const node_row *r = &row[i];
        const size_t v = r->is_tip ? r->number : n_tips + r->number;
        const node_row *up = r->parent != CLI_NONE ? &row[r->parent] : NULL;
        double length = 0;
        if (r->cell[N_LENGTH] != NULL) {
            t->length[v] = length = node_number(path, r, N_LENGTH);
            SET_BIT(t->has_length, v);
        }
        if (up != NULL && r->parent == last) root_children++;
        t->parent[v] = up != NULL ? (uint32_t)(n_tips + up->number) : MOXI_NONE;
        if (r->is_tip) {
            t->tip[v].ptr = where[N_TIP] > 0 ? r->cell[N_TIP] : arena_put(mem, names.id[i], strlen(names.id[i]));
            t->tip[v].len = (uint32_t)strlen(t->tip[v].ptr);
            t->tip_quoted[v] = 1;
            if (up == NULL && length != 0) die_at(path, r->line, "a tip without a parent is not in the tree and cannot have a length");
            if (r->cell[N_LABEL] != NULL || r->cell[N_SUPPORT] != NULL)
                die_at(path, r->line, "only internal nodes have a label or a support value, and this is a tip");
            continue;
        }
        if (up == NULL && i != last)
            die_at(path, r->line, "the node '%s' has no parent, but it is not the last internal node, which is the root", show(names.id[i]));
        if (up != NULL && up->number <= r->number)
            die_at(path, r->line, "the parent of the node '%s' comes before it; children come first", show(names.id[i]));
        if (r->cell[N_LABEL] != NULL) {
            t->label[r->number].ptr = r->cell[N_LABEL];
            t->label[r->number].len = (uint32_t)strlen(r->cell[N_LABEL]);
        }
        if (r->cell[N_SUPPORT] != NULL) {
            t->support[r->number] = node_number(path, r, N_SUPPORT);
            SET_BIT(t->has_support, r->number);
        }
    }
    t->rooted = root_children <= 2;
    free(row);
    ids_free(&names);
}

void read_tree_text(moxi_newick *t, arena *mem, const char *path, const char *text, size_t n, int node_labels, int sep, int quotes)
{
    memset(t, 0, sizeof *t);
    if (is_node_table(text)) read_nodes(t, mem, path, text, n, sep, quotes);
    else read_newick(t, path, text, n, node_labels);
}

void read_tree(moxi_newick *t, arena *mem, const char *path, int node_labels, int sep, int quotes)
{
    char *base, *text;
    size_t n;
    read_text(path, &base, &text, &n);
    read_tree_text(t, mem, strcmp(path, "-") == 0 ? "standard input" : path, text, n, node_labels, sep, quotes);
    free(base);
}

/* ---- writing --------------------------------------------------------------- */

/* A tree of a moxi file. */
static void tree_open(moxi_file *m, uint32_t tree_no, moxi_newick *t)
{
    if (moxi_read_tree(m, tree_no, t) != MOXI_OK) die("cannot read the file: %s", moxi_errmsg(m));
}

static int to_file(void *ctx, const void *p, size_t n) { return fwrite(p, 1, n, (FILE *)ctx) == n ? 0 : 1; }

static int to_buffer(void *ctx, const void *p, size_t n)
{
    buf_put((strbuf *)ctx, (const char *)p, n);
    return 0;
}

void write_newick(FILE *f, moxi_file *m, uint32_t tree_no)
{
    moxi_newick t;
    moxi_tree stored;
    moxi_sink sink;
    char err[300] = "";
    tree_open(m, tree_no, &t);
    moxi_get_tree(m, tree_no, &stored);
    if (t.n_nodes == t.n_tips) die("the tree `%s` is empty; a table of nodes can hold it (--nodes)", show_n(stored.name.ptr, stored.name.len));
    sink.write = to_file;
    sink.ctx = f;
    if (moxi_write_newick(&t, &sink, err, sizeof err) != MOXI_OK) die("cannot write the tree `%s`: %s", show_n(stored.name.ptr, stored.name.len), err);
    putc('\n', f);
    moxi_free_newick(&t);
}

/* Are these the same n numbers, with the same ones missing? */
static int same_numbers(const double *a, const uint8_t *has_a, const double *b, const uint8_t *has_b, uint64_t n)
{
    uint64_t i;
    if (a == NULL || b == NULL) return a == b;
    for (i = 0; i < n; i++)
        if (MOXI_BIT(has_a, i) != MOXI_BIT(has_b, i) || (MOXI_BIT(has_a, i) && memcmp(&a[i], &b[i], sizeof a[i]) != 0)) return 0;
    return 1;
}

static int same_names(const moxi_str *a, const moxi_str *b, uint64_t n)
{
    uint64_t i;
    if (a == NULL || b == NULL) return a == b;
    for (i = 0; i < n; i++)
        if ((a[i].ptr == NULL) != (b[i].ptr == NULL) || a[i].len != b[i].len || (a[i].len > 0 && memcmp(a[i].ptr, b[i].ptr, a[i].len) != 0)) return 0;
    return 1;
}

int newick_is_exact(moxi_file *m, uint32_t tree_no)
{
    moxi_newick t, read, back;
    moxi_sink sink;
    strbuf text = {NULL, 0, 0};
    int good;
    memset(&read, 0, sizeof read);
    memset(&back, 0, sizeof back);
    tree_open(m, tree_no, &t);
    sink.write = to_buffer;
    sink.ctx = &text;
    good = moxi_write_newick(&t, &sink, NULL, 0) == MOXI_OK && moxi_read_newick(text.p, text.n, NULL, &read) == MOXI_OK &&
           moxi_place_tips(&read, t.tip, t.n_tips, 0, &back, NULL, NULL, 0) == MOXI_OK && back.n_nodes == t.n_nodes &&
           memcmp(back.parent, t.parent, (size_t)t.n_nodes * sizeof *t.parent) == 0 &&
           same_numbers(back.length, back.has_length, t.length, t.has_length, t.n_nodes) &&
           same_numbers(back.support, back.has_support, t.support, t.has_support, t.n_nodes - t.n_tips) && same_names(back.label, t.label, t.n_nodes - t.n_tips);
    free(text.p);
    moxi_free_newick(&back);
    moxi_free_newick(&read);
    moxi_free_newick(&t);
    return good;
}

void each_node(moxi_file *m, uint32_t tree_no, node_fn *f, void *ctx)
{
    static const moxi_str none = {NULL, 0};
    moxi_newick t;
    uint64_t v;
    tree_open(m, tree_no, &t);
    for (v = 0; v < t.n_nodes; v++) {
        tree_node node;
        const uint64_t j = v - t.n_tips; /* among the internal nodes */
        const int inner = v >= t.n_tips;
        memset(&node, 0, sizeof node);
        node.number = v;
        node.parent = t.parent[v];
        node.length = t.length != NULL && MOXI_BIT(t.has_length, v) ? &t.length[v] : NULL;
        if (!inner && node.parent == MOXI_NONE && node.length == NULL) continue; /* not in the tree */
        node.tip = inner ? none : t.tip[v];
        node.label = inner && t.label != NULL ? t.label[j] : none;
        node.support = inner && t.support != NULL && MOXI_BIT(t.has_support, j) ? &t.support[j] : NULL;
        node.has[0] = t.length != NULL;
        node.has[1] = t.label != NULL;
        node.has[2] = t.support != NULL;
        f(ctx, &node);
    }
    moxi_free_newick(&t);
}

typedef struct node_table {
    FILE *f;
    int sep;
} node_table;

static void put_node(void *ctx, const tree_node *n)
{
    const node_table *t = (const node_table *)ctx;
    int k;
    fprintf(t->f, "%" PRIu64 "%c", n->number, t->sep);
    if (n->parent != MOXI_NONE) fprintf(t->f, "%" PRIu32, n->parent);
    else fputs("NA", t->f);
    for (k = 0; k < 4; k++) {
        char num[NUMBER_TEXT] = "";
        const double *x = k == 1 ? n->length : n->support;
        const moxi_str s = k == 0 ? n->tip : n->label;
        if (k > 0 && !n->has[k - 1]) continue;
        putc(t->sep, t->f);
        if (k % 2 == 0 ? s.ptr == NULL : x == NULL) fputs("NA", t->f);
        else if (k % 2 == 0) put_cell(t->f, s.ptr, s.len, t->sep, 0);
        else format_number(num, *x), fputs(num, t->f);
    }
    putc('\n', t->f);
}

void write_nodes(FILE *f, moxi_file *m, uint32_t tree_no, int sep)
{
    moxi_tree t;
    node_table to;
    to.f = f;
    to.sep = sep;
    moxi_get_tree(m, tree_no, &t);
    fprintf(f, "node%cparent%ctip", sep, sep);
    if (t.length_array != MOXI_NONE) fprintf(f, "%clength", sep);
    if (t.label_array != MOXI_NONE) fprintf(f, "%clabel", sep);
    if (t.support_array != MOXI_NONE) fprintf(f, "%csupport", sep);
    putc('\n', f);
    each_node(m, tree_no, put_node, &to);
}
