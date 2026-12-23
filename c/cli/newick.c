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
 *   - Outside of quotes [...] is a comment, which may nest, and is ignored.
 *     [&R] or [&U] before the tree says whether it is rooted. Blanks around
 *     labels and lengths are ignored. A line break inside a label or number
 *     is removed with the blanks that touch it.
 *   - Underscores are kept as they are.
 *
 * Labels of internal nodes:
 *   - An unquoted label that is a number is a support value.
 *   - A quoted label of the form 'number:text' is a support value and a name.
 *   - Any other label is a name.
 *
 * Without [&R] or [&U], a tree is rooted when its root has at most two
 * children.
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

/* Reads an optional ":length". NaN when there is none. */
static double read_length(parser *p)
{
    size_t start;
    double x;
    int kind;
    skip_ignorable(p);
    if (p->pos >= p->n || p->str[p->pos] != ':') return nan("");
    start = p->pos++;
    skip_ignorable(p);
    p->buf.n = 0;
    p->buf.p[0] = '\0';
    read_unquoted(p);
    if (p->buf.n == 0) fail(p, start, "a branch length is missing after ':'");
    kind = parse_number(p->buf.p, &x);
    if (kind != NUM_INT && kind != NUM_REAL) {
        char what[120];
        sprintf(what, "'%s' is not a branch length", show(p->buf.p));
        fail(p, start + 1, what);
    }
    return x;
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

/* Stores the label of internal node v. */
static void set_inner_label(newick *t, uint32_t v, parser *p)
{
    char *s = p->buf.p, *colon;
    double x;
    int kind;
    t->inner_support[v] = nan("");
    t->inner_label[v] = NULL;
    if (p->buf.n == 0) return;
    if (!p->quoted) {
        kind = parse_number(s, &x);
        if (kind == NUM_INT || kind == NUM_REAL) {
            t->inner_support[v] = x;
            return;
        }
    } else if ((colon = strchr(s, ':')) != NULL && colon[1] != '\0') {
        *colon = '\0';
        kind = parse_number(s, &x);
        if (kind == NUM_INT || kind == NUM_REAL) {
            t->inner_support[v] = x;
            s = colon + 1;
        } else {
            *colon = ':';
        }
    }
    t->inner_label[v] = arena_put(&t->mem, s, strlen(s));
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

void read_newick(newick *t, const char *path)
{
    enum { NODES_OPEN = 1 };
    parser p;
    strbuf text = {NULL, 0, 0};
    FILE *f;
    size_t got, start, depth = 0, max_depth, next_tip = 0, next_close = 0, root_children = 0, i;
    size_t *first_child_of; /* chains of children waiting for their parent's number */
    uint32_t *waiting;      /* next in the chain; tips first, then internal nodes */
    int expect_child = 1, marked;

    memset(t, 0, sizeof *t);
    memset(&p, 0, sizeof p);
    p.path = strcmp(path, "-") == 0 ? "standard input" : path;
    f = open_input(path);
    for (;;) {
        text.p = (char *)cli_grow(text.p, &text.cap, text.n + 65537, 1);
        got = fread(text.p + text.n, 1, text.cap - text.n - 1, f);
        if (got == 0) break;
        text.n += got;
    }
    if (ferror(f)) die("%s: cannot read the file", p.path);
    if (f != stdin) fclose(f);
    text.p[text.n] = '\0';
    check_text(p.path, (const unsigned char *)text.p, text.n);
    if (!utf8_ok(text.p, text.n)) die("%s: the text is not valid UTF-8; save the file as UTF-8", p.path);
    p.str = text.p;
    p.n = text.n;
    if (p.n >= 3 && memcmp(p.str, "\xEF\xBB\xBF", 3) == 0) p.str += 3, p.n -= 3;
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
    t->tip_name = (const char **)cli_alloc(t->n_tips, sizeof *t->tip_name);
    t->tip_quoted = (uint8_t *)cli_alloc(t->n_tips, 1);
    t->tip_parent = (uint32_t *)cli_alloc(t->n_tips, sizeof *t->tip_parent);
    t->tip_length = (double *)cli_alloc(t->n_tips, sizeof *t->tip_length);
    t->inner_parent = (uint32_t *)cli_alloc(t->n_inner, sizeof *t->inner_parent);
    t->inner_length = (double *)cli_alloc(t->n_inner, sizeof *t->inner_length);
    t->inner_support = (double *)cli_alloc(t->n_inner, sizeof *t->inner_support);
    t->inner_label = (const char **)cli_alloc(t->n_inner, sizeof *t->inner_label);
    first_child_of = (size_t *)cli_alloc(max_depth + NODES_OPEN, sizeof *first_child_of);
    waiting = (uint32_t *)cli_alloc(t->n_tips + t->n_inner, sizeof *waiting);

    p.pos = start;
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
            t->tip_length[next_tip] = read_length(&p);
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
            read_label(&p);
            set_inner_label(t, v, &p);
            t->inner_length[v] = read_length(&p);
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
        if (c == ':') fail(&p, p.pos, "a node has two branch lengths");
        if (c == '(') fail(&p, p.pos, "a ',' or ')' is missing before '('");
        fail(&p, p.pos, "a ',' or ')' is expected here");
    }
    skip_ignorable(&p);
    if (p.pos < p.n && p.str[p.pos] == ',') fail(&p, p.pos, "a ',' follows the root; are the outermost parentheses missing?");
    if (p.pos < p.n && p.str[p.pos] != ';') fail(&p, p.pos, "a ';' is expected after the root");
    if (p.pos < p.n) {
        p.pos++;
        skip_ignorable(&p);
        if (p.pos < p.n) fail(&p, p.pos, "text follows the tree; the file must hold one tree");
    }
    for (i = 0; i < next_close; i++)
        if (i + 1 < next_close && t->inner_parent[i] == CLI_NONE) die("%s: the tree cannot be read", p.path);
    t->rooted = marked >= 0 ? marked : root_children <= 2;
    free(first_child_of);
    free(waiting);
    free(text.p);
    free(p.buf.p);
}

void newick_free(newick *t)
{
    free(t->tip_name);
    free(t->tip_quoted);
    free(t->tip_parent);
    free(t->tip_length);
    free(t->inner_parent);
    free(t->inner_length);
    free(t->inner_support);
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

static double *read_doubles(moxi_file *m, uint32_t no)
{
    moxi_array a;
    double *v;
    if (no == MOXI_NONE) return NULL;
    read_array(m, no, &a);
    v = (double *)cli_alloc((size_t)a.length, sizeof *v);
    if (moxi_array_as_f64(&a, v, nan("")) != MOXI_OK) die("cannot read the numbers of the tree");
    moxi_free_array(m, &a);
    return v;
}

void write_newick(FILE *f, moxi_file *m, uint32_t tree_no)
{
    moxi_tree t;
    moxi_axis ax;
    moxi_array ids, parents, labels;
    uint64_t *parent;
    uint32_t *child, *sibling; /* first child and next sibling, CLI_NONE at the end */
    double *length, *support;
    size_t total, n, i, v, root_children = 0;
    char num[NUMBER_TEXT];

    moxi_get_tree(m, tree_no, &t);
    moxi_get_axis(m, t.axis, &ax);
    if (t.n_nodes >= CLI_NONE || t.n_nodes > SIZE_MAX) die("the tree is too large");
    total = (size_t)t.n_nodes;
    n = (size_t)ax.length;
    if (total <= n) die("the tree '%s' is empty", show_n(t.name.ptr, t.name.len));
    read_array(m, ax.ids_array, &ids);
    read_array(m, t.parent_array, &parents);
    if (t.label_array != MOXI_NONE) read_array(m, t.label_array, &labels);
    parent = (uint64_t *)cli_alloc(total, sizeof *parent);
    if (moxi_array_as_u64(&parents, parent, 0) != MOXI_OK) die("cannot read the tree");
    length = read_doubles(m, t.length_array);
    support = read_doubles(m, t.support_array);
    child = (uint32_t *)cli_alloc(total, sizeof *child);
    sibling = (uint32_t *)cli_alloc(total, sizeof *sibling);
    for (i = 0; i < total; i++) child[i] = sibling[i] = CLI_NONE;
    for (i = total; i-- > 0;) {
        if (parent[i] >= total) continue;
        sibling[i] = child[parent[i]];
        child[parent[i]] = (uint32_t)i;
        if (parent[i] == total - 1) root_children++;
    }

    /* Say how the tree is rooted when its shape says otherwise. */
    if (((t.flags & MOXI_TREE_ROOTED) != 0) != (root_children <= 2)) fputs((t.flags & MOXI_TREE_ROOTED) != 0 ? "[&R] " : "[&U] ", f);
    v = total - 1;
    putc('(', f);
    v = child[v];
    for (;;) {
        /* v is reached from above: go down to a tip. */
        while (v >= n) {
            putc('(', f);
            v = child[v];
        }
        {
            moxi_str s;
            moxi_array_string(&ids, v, &s);
            put_label(f, s.ptr, s.len, 0);
        }
        /* Finish nodes until one has a sibling to go to. */
        for (;;) {
            if (v >= n) {
                size_t j = v - n;
                double x = support != NULL ? support[j] : nan("");
                moxi_str s = {NULL, 0};
                putc(')', f);
                if (t.label_array != MOXI_NONE) moxi_array_string(&labels, j, &s);
                if (x == x) format_number(num, x);
                if (s.len > 0 && x == x) {
                    strbuf both = {NULL, 0, 0};
                    buf_put(&both, num, strlen(num));
                    buf_char(&both, ':');
                    buf_put(&both, s.ptr, s.len);
                    put_label(f, both.p, both.n, 1);
                    free(both.p);
                } else if (s.len > 0) {
                    /* a name that is a number is quoted, so that it stays a name */
                    int digits = s.len > 0 && (s.ptr[0] == '.' || s.ptr[0] == '-' || s.ptr[0] == '+' || (s.ptr[0] >= '0' && s.ptr[0] <= '9'));
                    put_label(f, s.ptr, s.len, digits);
                } else if (x == x) {
                    fputs(num, f);
                }
            }
            if (length != NULL && length[v] == length[v]) {
                format_number(num, length[v]);
                fprintf(f, ":%s", num);
            }
            if (v == total - 1) break;
            if (sibling[v] != CLI_NONE) {
                putc(',', f);
                v = sibling[v];
                break;
            }
            v = (size_t)parent[v];
        }
        if (v == total - 1) break;
    }
    fputs(";\n", f);

    moxi_free_array(m, &ids);
    moxi_free_array(m, &parents);
    if (t.label_array != MOXI_NONE) moxi_free_array(m, &labels);
    free(parent);
    free(length);
    free(support);
    free(child);
    free(sibling);
}
