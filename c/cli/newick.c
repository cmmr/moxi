/*
 * newick.c - reads and writes trees in Newick format.
 *
 * The parser is a port of src/read_tree.c of the mieco R package
 * (https://github.com/cmmr/mieco, MIT License, copyright mieco authors). It
 * scans the text twice, front to back, with an explicit stack: once to count
 * nodes and to check that quotes, comments and parentheses are balanced, and
 * once to build the tree.
 *
 * Lexical rules:
 *   - A label may stand in single quotes. Inside, every byte is literal and
 *     '' stands for one quote.
 *   - Outside of quotes [...] is a comment, which may nest. [&R] or [&U]
 *     before the tree says whether it is rooted. Blanks around labels and
 *     lengths are ignored. A line break inside a label or number is removed
 *     with the blanks that touch it.
 *   - Underscores are kept as they are, and do not stand for blanks.
 *
 * These are the rules of section 11.5 of the specification, and some more.
 *
 * Labels of internal nodes are names or support values (LABELS_AUTO):
 *   - Plain numbers without quotes are support values when all of them in the
 *     tree lie from 0 to 100. When one does not, they are all names, such as
 *     the taxon identifiers in the trees of SILVA.
 *   - 'NUMBER:NAME' in quotes, as GTDB and Greengenes write it, is a support
 *     value and a name when the number lies from 0 to 100.
 *   - NUMBER/NUMBER without quotes, as IQ-TREE writes several measures of
 *     support, is kept as the name, and the last number, which is the
 *     ultrafast bootstrap, is the support value. All must lie from 0 to 100.
 *   - Everything else is a name, also a number in quotes.
 * With LABELS_NAME all labels are names. With LABELS_SUPPORT any number is a
 * support value, whatever its size and also in quotes.
 *
 * Support values that are not labels, in order of preference:
 *   - [&support=95], [&bootstrap=95], [&posterior=0.98], [&prob=0.98] before
 *     or after the length, as BEAST, FigTree and MrBayes write them;
 *   - [&&NHX:B=95], the extended format of NHX;
 *   - :0.1[95], a number after the length, as RAxML writes it. It belongs to
 *     the node below the branch;
 *   - :0.1:95, the second field of Rich Newick (length:bootstrap:probability).
 * So 0.98:g__X:0.3 without quotes is an error, and 0.98:12:95 has length 12.
 * When such a value differs from a number in the label, the label is a name.
 * A support value belongs to the branch above its node (spec 11.4), so one at
 * the root is dropped, and so are those of tips, for which the format has no
 * place.
 *
 * Without [&R] or [&U], a tree is rooted when its root has at most two
 * children.
 *
 * A tree can also be a table with one row per node, which holds everything
 * that a moxi file can. Its columns are
 *   node      the name of the row, any text that occurs once
 *   parent    the row of the parent; empty for the root
 *   tip       the identifier on the axis; empty for an internal node. Without
 *             this column, a node that has no children is a tip, and its name
 *             is the identifier
 *   length, label, support   optional
 * An internal node comes after all internal nodes below it.
 *
 * SPDX-License-Identifier: MIT
 */
#include "cli.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct parser {
    const char *path;
    const char *str;
    size_t n, pos;
    strbuf buf; /* the current label or number */
    int quoted; /* the current label was quoted */
    int notes;  /* look for support values in comments */
    int after_length;
    int found;  /* where the support value of this node was found, 0 = nowhere */
    double support;
} parser;

/* ---- lexer --------------------------------------------------------------- */

static uint64_t line_of(const parser *p, size_t pos)
{
    uint64_t line = 1;
    size_t i;
    for (i = 0; i < pos && i < p->n; i++)
        if (p->str[i] == '\n' || (p->str[i] == '\r' && !(i + 1 < p->n && p->str[i + 1] == '\n'))) line++;
    return line;
}

/* Fails at a position in the text. It is given as a line, and as a character
 * of that line because trees are often one long line. */
CLI_NORETURN static void fail(const parser *p, size_t pos, const char *what)
{
    size_t from = pos < p->n ? pos : p->n, i, column = 1;
    while (from > 0 && p->str[from - 1] != '\n' && p->str[from - 1] != '\r') from--;
    for (i = from; i < pos && i < p->n; i++)
        if (((unsigned char)p->str[i] & 0xC0) != 0x80) column++;
    die_at(p->path, line_of(p, pos), "%s (at character %lu)", what, (unsigned long)column);
}

static int is_blank(char c) { return c == ' ' || c == '\t'; }
static int is_newline(char c) { return c == '\n' || c == '\r'; }

/* Places that give a support value, the best one last. */
enum { FROM_RICH = 1, FROM_RAXML, FROM_NHX, FROM_PROB, FROM_POSTERIOR, FROM_BOOTSTRAP, FROM_SUPPORT };

static int is_real(const char *s, double *x)
{
    int kind = parse_number(s, x);
    return kind == NUM_INT || kind == NUM_REAL;
}

static int in_range(double x) { return x >= 0 && x <= 100; }

static void take_support(parser *p, int from, const char *s, size_t n)
{
    char text[64];
    double x;
    while (n > 0 && (is_blank(*s) || *s == '"')) s++, n--;
    while (n > 0 && (is_blank(s[n - 1]) || s[n - 1] == '"')) n--;
    if (from <= p->found || n >= sizeof text) return;
    memcpy(text, s, n);
    text[n] = '\0';
    if (!is_real(text, &x)) return;
    /* This program writes [&support=...] for values outside of the range. */
    if (from == FROM_RAXML ? !in_range(x) : from != FROM_SUPPORT && x < 0) return;
    p->found = from;
    p->support = x;
}

/* Looks for a support value in a comment, given without its brackets. */
static void read_note(parser *p, const char *s, size_t n)
{
    static const struct {
        const char *key;
        int from;
    } KEYS[] = {{"support", FROM_SUPPORT}, {"bootstrap", FROM_BOOTSTRAP}, {"posterior", FROM_POSTERIOR}, {"prob", FROM_PROB}};
    size_t i = 1, k;
    int nhx = n >= 5 && memcmp(s, "&&NHX", 5) == 0;
    if (n == 0) return;
    if (s[0] != '&') {
        if (p->after_length) take_support(p, FROM_RAXML, s, n);
        return;
    }
    if (nhx) i = 5;
    while (i < n) {
        size_t key = i, eq, depth = 0;
        int quoted = 0;
        while (i < n && s[i] != '=' && s[i] != (nhx ? ':' : ',')) i++;
        eq = i;
        for (; i < n && (depth > 0 || quoted || s[i] != (nhx ? ':' : ',')); i++) {
            if (s[i] == '"') quoted = !quoted;
            else if (s[i] == '{') depth++;
            else if (s[i] == '}' && depth > 0) depth--;
        }
        while (key < eq && (is_blank(s[key]) || s[key] == '!')) key++;
        if (eq < i) {
            if (nhx) {
                if (eq - key == 1 && s[key] == 'B') take_support(p, FROM_NHX, s + eq + 1, i - eq - 1);
            } else {
                for (k = 0; k < sizeof KEYS / sizeof KEYS[0]; k++) {
                    char word[16];
                    if (eq - key != strlen(KEYS[k].key)) continue;
                    memcpy(word, s + key, eq - key);
                    word[eq - key] = '\0';
                    if (same_nocase(word, KEYS[k].key)) take_support(p, KEYS[k].from, s + eq + 1, i - eq - 1);
                }
            }
        }
        i++;
    }
}

/* At a '['. Steps past the matching ']'. */
static void skip_comment(parser *p)
{
    size_t start = p->pos, depth = 0;
    do {
        char c;
        if (p->pos >= p->n) fail(p, start, "a '[' comment is never closed with ']'");
        c = p->str[p->pos++];
        if (c == '[') depth++;
        else if (c == ']') depth--;
    } while (depth > 0);
    if (p->notes) read_note(p, p->str + start + 1, p->pos - start - 2);
}

static void skip_ignorable(parser *p)
{
    while (p->pos < p->n) {
        char c = p->str[p->pos];
        if (is_blank(c) || is_newline(c)) p->pos++;
        else if (c == '[') skip_comment(p);
        else break;
    }
}

/* At an opening quote. Steps past the closing one. */
static void read_quoted(parser *p, int store)
{
    size_t start = p->pos++;
    for (;;) {
        char c;
        if (p->pos >= p->n) fail(p, start, "a quoted label is never closed (inside quotes, write '' for one quote)");
        c = p->str[p->pos++];
        if (c == '\'') {
            if (p->pos < p->n && p->str[p->pos] == '\'') p->pos++;
            else return;
        }
        if (store) buf_char(&p->buf, c);
    }
}

static void drop_blanks(strbuf *b)
{
    while (b->n > 0 && is_blank(b->p[b->n - 1])) b->n--;
    b->p[b->n] = '\0';
}

/* Reads up to the next punctuation mark. */
static void read_unquoted(parser *p)
{
    while (p->pos < p->n) {
        char c = p->str[p->pos];
        if (c == '(' || c == ')' || c == ',' || c == ':' || c == ';' || c == '\'') break;
        if (c == '[') {
            skip_comment(p);
        } else if (is_newline(c)) {
            drop_blanks(&p->buf);
            while (p->pos < p->n && (is_blank(p->str[p->pos]) || is_newline(p->str[p->pos]))) p->pos++;
        } else {
            buf_char(&p->buf, c);
            p->pos++;
        }
    }
    drop_blanks(&p->buf);
}

/* Reads an optional label into p->buf, which is empty when there is none. */
static void read_label(parser *p)
{
    skip_ignorable(p);
    p->buf.n = 0;
    p->buf.p[0] = '\0';
    p->quoted = p->pos < p->n && p->str[p->pos] == '\'';
    if (p->quoted) read_quoted(p, 1);
    else read_unquoted(p);
}

/* Reads an optional ":length", which may go on as in Rich Newick:
 * ":length:bootstrap:probability", where every field but the last may be
 * empty. Returns 0 when there is no length. */
static int read_length(parser *p, double *length)
{
    int field, got = 0, after_number = !p->quoted && p->buf.n > 0 && is_real(p->buf.p, NULL);
    *length = 0;
    skip_ignorable(p);
    for (field = 0; p->pos < p->n && p->str[p->pos] == ':'; field++) {
        size_t start = p->pos++;
        double x;
        if (field == 3) fail(p, start, "a node has more than a length, a bootstrap value and a probability");
        skip_ignorable(p);
        p->buf.n = 0;
        p->buf.p[0] = '\0';
        p->after_length = 1;
        read_unquoted(p);
        p->after_length = 0;
        if (p->buf.n == 0) {
            if (p->pos < p->n && p->str[p->pos] == ':') continue;
            fail(p, start, field == 0 ? "a branch length is missing after ':'" : "a number is missing after ':'");
        }
        if (!is_real(p->buf.p, &x)) {
            char what[200];
            sprintf(what, "'%s' is not a %s%s", show(p->buf.p), field == 0 ? "branch length" : "number",
                    field == 0 && after_number ? "; a label such as 95:name must stand in single quotes" : "");
            fail(p, start + 1, what);
        }
        if (field == 0) {
            *length = x;
            got = 1;
        } else if (field == 1) {
            take_support(p, FROM_RICH, p->buf.p, p->buf.n);
        }
    }
    return got;
}

/* ---- parser -------------------------------------------------------------- */

/* Pass 1: counts nodes and checks that everything opened is closed. */
static void count_tree(parser *p, size_t *n_inner, size_t *n_tips, size_t *max_depth)
{
    size_t depth = 0, opened = 0, commas = 0, deepest = 0;
    while (p->pos < p->n) {
        char c = p->str[p->pos];
        if (c == '\'') {
            read_quoted(p, 0);
            continue;
        }
        if (c == '[') {
            skip_comment(p);
            continue;
        }
        if (c == ']') fail(p, p->pos, "a ']' has no matching '['");
        if (c == ';') break;
        if (c == '(') {
            opened++;
            if (++depth > deepest) deepest = depth;
        }
        if (c == ',') commas++;
        if (c == ')') {
            if (depth == 0) fail(p, p->pos, "a ')' has no matching '('");
            depth--;
        }
        p->pos++;
    }
    if (depth > 0) fail(p, p->pos, "a '(' is never closed with ')'");
    *n_inner = opened;
    *n_tips = commas + 1;
    *max_depth = deepest;
}

/* The last number of text such as 85.2/97. Returns 0 for other text. */
static int read_measures(const char *s, int any_size, double *x)
{
    char part[64];
    int n = 0;
    for (;; s++) {
        size_t len = strcspn(s, "/");
        if (len >= sizeof part) return 0;
        memcpy(part, s, len);
        part[len] = '\0';
        if (!is_real(part, x) || (!any_size && !in_range(*x))) return 0;
        n++;
        s += len;
        if (*s == '\0') return n > 1;
    }
}

/* Splits text such as 95:name. Returns 0 for other text. */
static int read_combined(const char *s, int any_size, double *x, const char **name)
{
    const char *colon = strchr(s, ':');
    char number[64];
    if (colon == NULL || colon[1] == '\0' || (size_t)(colon - s) >= sizeof number) return 0;
    memcpy(number, s, (size_t)(colon - s));
    number[colon - s] = '\0';
    if (!is_real(number, x) || (!any_size && !in_range(*x))) return 0;
    *name = colon + 1;
    return 1;
}

/* Decides which labels are support values. Until now inner_label holds all of
 * them, and inner_support what the comments say. */
static void sort_labels(tree_text *t, const uint8_t *quoted, int node_labels, const char *path)
{
    int any_size = node_labels == LABELS_SUPPORT;
    size_t i, inside = 0, outside = 0;
    const char *odd = "";
    double x = 0;
    for (i = 0; i < t->n_inner; i++) {
        if (t->inner_label[i] == NULL || quoted[i] || !is_real(t->inner_label[i], &x)) continue;
        if (in_range(x)) inside++;
        else if (outside++ == 0) odd = t->inner_label[i];
    }
    if (node_labels == LABELS_AUTO && inside > 0 && outside > 0)
        warn("%s: the numbers at internal nodes are taken for names, since %s is not from 0 to 100; use --node-labels support if they "
             "are support values",
             path, show(odd));
    for (i = 0; i < t->n_inner; i++) {
        const char *s = t->inner_label[i], *name = NULL;
        int got = 0;
        if (s == NULL || node_labels == LABELS_NAME) continue;
        if (any_size || !quoted[i]) {
            if (is_real(s, &x)) got = any_size || outside == 0;
            else if ((got = read_measures(s, any_size, &x)) != 0) name = s;
        }
        if (!got && (any_size || quoted[i])) got = read_combined(s, any_size, &x, &name);
        if (!got) continue;
        if (!t->inner_has_support[i]) {
            t->inner_has_support[i] = 1;
            t->inner_support[i] = x;
        } else if (t->inner_support[i] != x) {
            name = s;
        }
        t->inner_label[i] = name;
    }
}

/* Reads the comments and blanks before the tree. Returns 1 for [&R], 0 for
 * [&U], and -1 when neither is there. */
static int read_rooting(parser *p)
{
    int rooted = -1;
    for (;;) {
        while (p->pos < p->n && (is_blank(p->str[p->pos]) || is_newline(p->str[p->pos]))) p->pos++;
        if (p->pos >= p->n || p->str[p->pos] != '[') return rooted;
        if (p->n - p->pos >= 4 && p->str[p->pos + 1] == '&' && p->str[p->pos + 3] == ']') {
            char c = p->str[p->pos + 2];
            if (c == 'R' || c == 'r') rooted = 1;
            if (c == 'U' || c == 'u') rooted = 0;
        }
        skip_comment(p);
    }
}

static void make_tree(tree_text *t)
{
    t->tip_name = (const char **)cli_alloc(t->n_tips, sizeof *t->tip_name);
    t->tip_quoted = (uint8_t *)cli_alloc(t->n_tips, 1);
    t->tip_parent = (uint32_t *)cli_alloc(t->n_tips, sizeof *t->tip_parent);
    t->tip_length = (double *)cli_alloc(t->n_tips, sizeof *t->tip_length);
    t->tip_has_length = (uint8_t *)cli_alloc(t->n_tips, 1);
    t->inner_parent = (uint32_t *)cli_alloc(t->n_inner, sizeof *t->inner_parent);
    t->inner_length = (double *)cli_alloc(t->n_inner, sizeof *t->inner_length);
    t->inner_has_length = (uint8_t *)cli_alloc(t->n_inner, 1);
    t->inner_support = (double *)cli_alloc(t->n_inner, sizeof *t->inner_support);
    t->inner_has_support = (uint8_t *)cli_alloc(t->n_inner, 1);
    t->inner_label = (const char **)cli_alloc(t->n_inner, sizeof *t->inner_label);
}

static void read_newick(tree_text *t, const char *path, const char *text, size_t n, int node_labels)
{
    enum { NODES_OPEN = 1 };
    parser p;
    size_t start, depth = 0, max_depth, next_tip = 0, next_close = 0, root_children = 0, i;
    size_t *first_child_of; /* chains of children waiting for their parent's number */
    uint32_t *waiting;      /* next in the chain; tips first, then internal nodes */
    uint8_t *quoted;
    int expect_child = 1, marked;

    memset(&p, 0, sizeof p);
    p.path = path;
    p.str = text;
    p.n = n;
    buf_put(&p.buf, "", 0);

    marked = read_rooting(&p);
    if (p.pos >= p.n) die("%s: the file holds no tree", p.path);
    if (p.n - p.pos >= 6 && p.str[p.pos] == '#') {
        char word[7];
        memcpy(word, p.str + p.pos, 6);
        word[6] = '\0';
        if (same_nocase(word, "#NEXUS")) die("%s: this is a NEXUS file; convert the tree to Newick format first", p.path);
    }
    if (p.str[p.pos] != '(') fail(&p, p.pos, "a tree must begin with '('");

    start = p.pos;
    count_tree(&p, &t->n_inner, &t->n_tips, &max_depth);
    if (t->n_tips > CLI_NONE - 2 || t->n_inner > CLI_NONE - 2 - t->n_tips) die("%s: the tree has too many nodes", p.path);
    make_tree(t);
    quoted = (uint8_t *)cli_alloc(t->n_inner, 1);
    first_child_of = (size_t *)cli_alloc(max_depth + NODES_OPEN, sizeof *first_child_of);
    waiting = (uint32_t *)cli_alloc(t->n_tips + t->n_inner, sizeof *waiting);

    p.pos = start;
    p.notes = 1;
    for (;;) {
        char c;
        skip_ignorable(&p);
        c = p.pos < p.n ? p.str[p.pos] : '\0';
        if (expect_child) {
            if (c == '(') {
                first_child_of[depth++] = CLI_NONE;
                p.pos++;
                continue;
            }
            /* anything else is a tip */
            if (next_tip >= t->n_tips) fail(&p, p.pos, "the tree cannot be read");
            read_label(&p);
            if (p.buf.n == 0) fail(&p, p.pos, "a tip has no name");
            t->tip_name[next_tip] = arena_put(&t->mem, p.buf.p, p.buf.n);
            t->tip_quoted[next_tip] = (uint8_t)p.quoted;
            t->tip_has_length[next_tip] = (uint8_t)read_length(&p, &t->tip_length[next_tip]);
            waiting[next_tip] = (uint32_t)first_child_of[depth - 1];
            first_child_of[depth - 1] = next_tip++;
            expect_child = 0;
            continue;
        }
        if (c == ',') {
            p.pos++;
            expect_child = 1;
            continue;
        }
        if (c == ')') {
            uint32_t v = (uint32_t)next_close++, k;
            depth--;
            root_children = 0;
            for (k = (uint32_t)first_child_of[depth]; k != CLI_NONE; k = waiting[k]) {
                if (k < t->n_tips) t->tip_parent[k] = v;
                else t->inner_parent[k - t->n_tips] = v;
                root_children++;
            }
            p.pos++;
            p.found = 0;
            read_label(&p);
            quoted[v] = (uint8_t)p.quoted;
            t->inner_label[v] = p.buf.n > 0 ? arena_put(&t->mem, p.buf.p, p.buf.n) : NULL;
            t->inner_has_length[v] = (uint8_t)read_length(&p, &t->inner_length[v]);
            skip_ignorable(&p);
            t->inner_has_support[v] = p.found != 0;
            t->inner_support[v] = p.found != 0 ? p.support : 0;
            if (depth == 0) {
                t->inner_parent[v] = CLI_NONE;
                break;
            }
            k = (uint32_t)(t->n_tips + v);
            waiting[k] = (uint32_t)first_child_of[depth - 1];
            first_child_of[depth - 1] = k;
            continue;
        }
        if (c == '\'') fail(&p, p.pos, "quotes must enclose a whole label");
        if (c == '(') fail(&p, p.pos, "a ',' or ')' is missing before '('");
        fail(&p, p.pos, "a ',' or ')' is expected here");
    }
    if (p.pos < p.n && p.str[p.pos] == ',') fail(&p, p.pos, "a ',' follows the root; are the outermost parentheses missing?");
    if (p.pos < p.n && p.str[p.pos] != ';') fail(&p, p.pos, "a ';' is expected after the root");
    if (p.pos < p.n) {
        p.pos++;
        skip_ignorable(&p);
        if (p.pos < p.n) fail(&p, p.pos, "text follows the tree; the file must hold one tree");
    }
    for (i = 0; i + 1 < next_close; i++)
        if (t->inner_parent[i] == CLI_NONE) die("%s: the tree cannot be read", p.path);
    sort_labels(t, quoted, node_labels, path);
    t->inner_has_support[t->n_inner - 1] = 0; /* the root has no branch above it */
    t->rooted = marked >= 0 ? marked : root_children <= 2;
    t->parent_type = MOXI_UINT32;
    for (i = 0; i < t->n_tips; i++)
        if (t->tip_has_length[i]) t->length_type = MOXI_FLOAT64;
    for (i = 0; i < t->n_inner; i++) {
        if (t->inner_has_length[i]) t->length_type = MOXI_FLOAT64;
        if (t->inner_has_support[i]) t->support_type = MOXI_FLOAT64;
        if (t->inner_label[i] != NULL) t->has_labels = 1;
    }
    free(first_child_of);
    free(waiting);
    free(quoted);
    free(p.buf.p);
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

static void read_nodes(tree_text *t, const char *path, char *text, size_t n, int sep, int quotes)
{
    table in;
    idset names;
    node_row *row = NULL;
    uint8_t type[N_COLUMNS] = {MOXI_UINT32, MOXI_STRING, MOXI_FLOAT64, MOXI_STRING, MOXI_FLOAT64};
    int where[N_COLUMNS], k;
    size_t n_rows = 0, cap = 0, i, j, last = 0, root_children = 0;

    memset(&names, 0, sizeof names);
    table_open_text(&in, path, text, n, sep, quotes);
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
        if (!in.quoted[0] && name[0] == '#') {
            if (!same_nocase(name, TYPES_ROW)) continue;
            for (k = 0; k < N_COLUMNS; k++) {
                char err[256];
                vtype v;
                int good;
                if (where[k] < 0 || (size_t)where[k] >= in.n_cells) continue;
                if (!parse_type(CELL(&in, where[k]), &v, NULL, err)) die_at(path, in.line, "%s", err);
                if (v.kind == T_AUTO) continue;
                good = v.kind == T_PLAIN && (k == N_PARENT ? v.type == MOXI_UINT32 || v.type == MOXI_UINT64
                                             : k == N_TIP || k == N_LABEL ? v.type == MOXI_STRING
                                                                          : v.type == MOXI_FLOAT32 || v.type == MOXI_FLOAT64);
                if (!good)
                    die_at(path, in.line, "the column '%s' cannot have the type '%s'", NODE_COLUMNS[k], show(CELL(&in, where[k])));
                type[k] = v.type;
            }
            continue;
        }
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
            r->cell[k] = arena_put(&t->mem, s, strlen(s));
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
        r->number = (uint32_t)(r->is_tip ? t->n_tips++ : t->n_inner++);
        if (!r->is_tip) last = i;
    }
    make_tree(t);
    for (i = 0; i < n_rows; i++) {
        node_row *r = &row[i];
        uint32_t v = r->number, up = r->parent != CLI_NONE ? row[r->parent].number : CLI_NONE;
        double length = 0;
        if (r->cell[N_LENGTH] != NULL) length = node_number(path, r, N_LENGTH);
        if (r->parent == last && r->parent != CLI_NONE) root_children++;
        if (r->is_tip) {
            t->tip_name[v] = where[N_TIP] > 0 ? r->cell[N_TIP] : arena_put(&t->mem, names.id[i], strlen(names.id[i]));
            t->tip_quoted[v] = 1;
            t->tip_parent[v] = up;
            t->tip_length[v] = length;
            t->tip_has_length[v] = r->cell[N_LENGTH] != NULL;
            if (up == CLI_NONE && length != 0) die_at(path, r->line, "a tip without a parent is not in the tree and cannot have a length");
            if (r->cell[N_LABEL] != NULL || r->cell[N_SUPPORT] != NULL)
                die_at(path, r->line, "only internal nodes have a label or a support value, and this is a tip");
            continue;
        }
        if (up == CLI_NONE && i != last)
            die_at(path, r->line, "the node '%s' has no parent, but it is not the last internal node, which is the root", show(names.id[i]));
        if (up != CLI_NONE && up <= v)
            die_at(path, r->line, "the parent of the node '%s' comes before it; children come first", show(names.id[i]));
        t->inner_parent[v] = up;
        t->inner_length[v] = length;
        t->inner_has_length[v] = r->cell[N_LENGTH] != NULL;
        t->inner_label[v] = r->cell[N_LABEL];
        t->inner_has_support[v] = r->cell[N_SUPPORT] != NULL;
        if (r->cell[N_SUPPORT] != NULL) t->inner_support[v] = node_number(path, r, N_SUPPORT);
    }
    t->rooted = root_children <= 2;
    t->parent_type = type[N_PARENT];
    t->length_type = where[N_LENGTH] > 0 ? type[N_LENGTH] : 0;
    t->support_type = where[N_SUPPORT] > 0 ? type[N_SUPPORT] : 0;
    t->has_labels = where[N_LABEL] > 0;
    free(row);
    ids_free(&names);
}

void read_tree(tree_text *t, const char *path, int node_labels, int sep, int quotes)
{
    char *base, *text;
    size_t n;
    memset(t, 0, sizeof *t);
    read_text(path, &base, &text, &n);
    if (strcmp(path, "-") == 0) path = "standard input";
    if (is_node_table(text)) read_nodes(t, path, text, n, sep, quotes);
    else read_newick(t, path, text, n, node_labels);
    free(base);
}

void tree_text_free(tree_text *t)
{
    free(t->tip_name);
    free(t->tip_quoted);
    free(t->tip_parent);
    free(t->tip_length);
    free(t->tip_has_length);
    free(t->inner_parent);
    free(t->inner_length);
    free(t->inner_has_length);
    free(t->inner_support);
    free(t->inner_has_support);
    free(t->inner_label);
    arena_free(&t->mem);
    memset(t, 0, sizeof *t);
}

/* ---- writer -------------------------------------------------------------- */

/* Quotes a label when plain text could be read as something else. Strict
 * readers turn plain underscores into blanks, so those are quoted too. */
static void put_label(FILE *f, const char *s, size_t n, int force)
{
    size_t i;
    int quote = force || n == 0;
    for (i = 0; i < n && !quote; i++) quote = (unsigned char)s[i] <= ' ' || strchr("()[]{}:;,'\"_", s[i]) != NULL;
    if (!quote) {
        fwrite(s, 1, n, f);
        return;
    }
    putc('\'', f);
    for (i = 0; i < n; i++) {
        if (s[i] == '\'') putc('\'', f);
        putc(s[i], f);
    }
    putc('\'', f);
}

/* A tree of a moxi file, in memory. */
typedef struct stored_tree {
    moxi_tree t;
    size_t total, n; /* all nodes, and the entries of the axis */
    values ids, length, support, label;
    int has_length, has_support, has_label;
    uint64_t *parent;
    uint32_t *child, *sibling; /* first child and next sibling, CLI_NONE at the end */
} stored_tree;

static int open_part(moxi_file *m, uint32_t array_no, values *v)
{
    if (array_no == MOXI_NONE) return 0;
    values_open(m, array_no, v);
    return 1;
}

static void tree_open(moxi_file *m, uint32_t tree_no, stored_tree *s)
{
    moxi_axis ax;
    moxi_array parents;
    size_t i;
    memset(s, 0, sizeof *s);
    moxi_get_tree(m, tree_no, &s->t);
    moxi_get_axis(m, s->t.axis, &ax);
    if (s->t.n_nodes >= CLI_NONE) die("the tree is too large");
    s->total = (size_t)s->t.n_nodes;
    s->n = (size_t)ax.length;
    values_open(m, ax.ids_array, &s->ids);
    s->has_length = open_part(m, s->t.length_array, &s->length);
    s->has_label = open_part(m, s->t.label_array, &s->label);
    s->has_support = open_part(m, s->t.support_array, &s->support);
    read_array(m, s->t.parent_array, &parents);
    s->parent = (uint64_t *)cli_alloc(s->total, sizeof *s->parent);
    if (moxi_array_as_u64(&parents, s->parent, 0) != MOXI_OK) die("cannot read the tree");
    moxi_free_array(m, &parents);
    s->child = (uint32_t *)cli_alloc(s->total, sizeof *s->child);
    s->sibling = (uint32_t *)cli_alloc(s->total, sizeof *s->sibling);
    for (i = 0; i < s->total; i++) s->child[i] = s->sibling[i] = CLI_NONE;
    for (i = s->total; i-- > 0;) {
        if (s->parent[i] >= s->total) continue;
        s->sibling[i] = s->child[s->parent[i]];
        s->child[s->parent[i]] = (uint32_t)i;
    }
}

static void tree_close(moxi_file *m, stored_tree *s)
{
    values_close(m, &s->ids);
    if (s->has_length) values_close(m, &s->length);
    if (s->has_label) values_close(m, &s->label);
    if (s->has_support) values_close(m, &s->support);
    free(s->parent);
    free(s->child);
    free(s->sibling);
}

/* Steps to the next node in the order in which Newick text closes them.
 * Begins with v = CLI_NONE and ends by returning it. */
static size_t next_closed(const stored_tree *s, size_t v)
{
    if (v == s->total - 1) return CLI_NONE;
    if (v == CLI_NONE) v = s->total - 1;
    else if (s->sibling[v] == CLI_NONE) return (size_t)s->parent[v];
    else v = s->sibling[v];
    while (s->child[v] != CLI_NONE) v = s->child[v];
    return v;
}

static double real_at(const values *v, size_t i)
{
    return v->a.type == MOXI_FLOAT32 ? (double)((const float *)v->a.data)[i] : ((const double *)v->a.data)[i];
}

void write_newick(FILE *f, moxi_file *m, uint32_t tree_no)
{
    stored_tree s;
    strbuf num = {NULL, 0, 0};
    size_t v, k, root_children = 0;

    tree_open(m, tree_no, &s);
    if (s.total == s.n) die("the tree '%s' is empty; a table of nodes can hold it (--nodes)", show_n(s.t.name.ptr, s.t.name.len));
    /* Say how the tree is rooted when its shape says otherwise. */
    for (k = s.child[s.total - 1]; k != CLI_NONE; k = s.sibling[k]) root_children++;
    if (((s.t.flags & MOXI_TREE_ROOTED) != 0) != (root_children <= 2)) fputs((s.t.flags & MOXI_TREE_ROOTED) != 0 ? "[&R] " : "[&U] ", f);

    for (v = s.total - 1; v >= s.n; v = s.child[v]) putc('(', f);
    for (v = next_closed(&s, CLI_NONE); v != CLI_NONE;) {
        size_t next = next_closed(&s, v);
        if (v < s.n) {
            moxi_str id = values_str(&s.ids, v);
            put_label(f, id.ptr, id.len, 0);
        } else {
            moxi_str name = {NULL, 0};
            size_t j = v - s.n;
            int plain = 0;
            putc(')', f);
            if (s.has_label) name = values_str(&s.label, j);
            num.n = 0;
            if (s.has_support && put_value(&num, &s.support, j)) plain = in_range(real_at(&s.support, j));
            if (name.len > 0 && plain) {
                buf_char(&num, ':');
                buf_put(&num, name.ptr, name.len);
                put_label(f, num.p, num.n, 1);
            } else if (name.len > 0) {
                /* a name that looks like a number is quoted, so that it stays a name */
                put_label(f, name.ptr, name.len, strchr("+-.0123456789", name.ptr[0]) != NULL);
            } else if (plain) {
                fwrite(num.p, 1, num.n, f);
            }
            if (num.n > 0 && !plain) fprintf(f, "[&support=%s]", num.p);
        }
        num.n = 0;
        if (s.has_length && put_value(&num, &s.length, v)) {
            putc(':', f);
            fwrite(num.p, 1, num.n, f);
        }
        if (next != CLI_NONE && s.sibling[v] != CLI_NONE) {
            putc(',', f);
            for (k = s.sibling[v]; k >= s.n; k = s.child[k]) putc('(', f);
        }
        v = next;
    }
    fputs(";\n", f);
    free(num.p);
    tree_close(m, &s);
}

int newick_is_exact(moxi_file *m, uint32_t tree_no)
{
    stored_tree s;
    moxi_array_info a;
    size_t v, next, i, any = 0;
    int good;
    tree_open(m, tree_no, &s);
    moxi_get_array(m, s.t.parent_array, &a);
    good = s.total > s.n && a.type == MOXI_UINT32;
    /* internal nodes are numbered in the order in which they close */
    for (v = CLI_NONE, next = s.n; good && (v = next_closed(&s, v)) != CLI_NONE;)
        if (v >= s.n) good = v == next++;
    if (good && s.has_length) {
        good = s.length.a.type == MOXI_FLOAT64;
        for (i = 0; good && i < s.total; i++) {
            double x = real_at(&s.length, i);
            if (!MOXI_IS_VALID(&s.length.a, i)) continue;
            any = 1;
            good = x - x == 0 && (s.parent[i] < s.total || i + 1 == s.total); /* finite, and in the tree */
        }
        good = good && any;
    }
    if (good && s.has_support) {
        good = s.support.a.type == MOXI_FLOAT64 && !MOXI_IS_VALID(&s.support.a, s.total - s.n - 1); /* none at the root */
        for (i = any = 0; good && i < s.total - s.n; i++) {
            double x = real_at(&s.support, i);
            if (!MOXI_IS_VALID(&s.support.a, i)) continue;
            any = 1;
            good = x - x == 0;
        }
        good = good && any;
    }
    if (good && s.has_label) {
        strbuf text = {NULL, 0, 0};
        for (i = any = 0; good && i < s.total - s.n; i++) {
            const char *name;
            double x;
            text.n = 0;
            if (!put_value(&text, &s.label, i)) continue;
            any = 1;
            good = text.n > 0;
            /* a name such as 95:x next to no support value would be split */
            if (good && !(s.has_support && MOXI_IS_VALID(&s.support.a, i) && in_range(real_at(&s.support, i))))
                good = !read_combined(text.p, 0, &x, &name);
        }
        good = good && any;
        free(text.p);
    }
    tree_close(m, &s);
    return good;
}

void write_nodes(FILE *f, moxi_file *m, uint32_t tree_no, int sep)
{
    stored_tree s;
    moxi_array_info a;
    strbuf text = {NULL, 0, 0};
    size_t v;
    tree_open(m, tree_no, &s);
    moxi_get_array(m, s.t.parent_array, &a);
    fprintf(f, "node%cparent%ctip", sep, sep);
    if (s.has_length) fprintf(f, "%clength", sep);
    if (s.has_label) fprintf(f, "%clabel", sep);
    if (s.has_support) fprintf(f, "%csupport", sep);
    fprintf(f, "\n%s%c%s%cstring", TYPES_ROW, sep, type_name(a.type), sep);
    if (s.has_length) fprintf(f, "%c%s", sep, type_name(s.length.a.type));
    if (s.has_label) fprintf(f, "%cstring", sep);
    if (s.has_support) fprintf(f, "%c%s", sep, type_name(s.support.a.type));
    putc('\n', f);
    for (v = 0; v < s.total; v++) {
        int inner = v >= s.n, has_length = s.has_length && MOXI_IS_VALID(&s.length.a, v);
        if (!inner && s.parent[v] == s.total && !has_length) continue; /* not in the tree */
        fprintf(f, "%lu%c", (unsigned long)v, sep);
        if (s.parent[v] < s.total) fprintf(f, "%lu", (unsigned long)s.parent[v]);
        putc(sep, f);
        if (!inner) {
            moxi_str id = values_str(&s.ids, v);
            put_cell(f, id.ptr, id.len, sep, 0);
        }
        if (s.has_length) {
            putc(sep, f);
            text.n = 0;
            if (put_value(&text, &s.length, v)) fwrite(text.p, 1, text.n, f);
        }
        if (s.has_label) {
            putc(sep, f);
            text.n = 0;
            if (inner && put_value(&text, &s.label, v - s.n)) put_cell(f, text.p != NULL ? text.p : "", text.n, sep, 0);
        }
        if (s.has_support) {
            putc(sep, f);
            text.n = 0;
            if (inner && put_value(&text, &s.support, v - s.n)) fwrite(text.p, 1, text.n, f);
        }
        putc('\n', f);
    }
    free(text.p);
    tree_close(m, &s);
}
