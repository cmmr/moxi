/*
 * build.c - puts a dataset together from tables and trees, and writes it.
 *
 * The actions of `moxi create` and `moxi add` are carried out one after the other (create.c),
 * and add to what is in memory; the file is written at the end.
 *   - An axis gets its entries from the action that makes it, in the order of its file, and no
 *     more later. What another table says about an entry that is not there is an error.
 *     With --strict, every table must name all of them.
 *   - The rows and columns of a matrix follow the order of its axes. A
 *     matrix that lacks some entries has a row map or a column map; an entry
 *     that it lacks has no data there, which is not the same as zeros.
 *   - The cells of a matrix are numbers. An empty cell, NA and NaN are
 *     missing; with --keep-nan, NaN is a value. The matrix holds integers when
 *     all cells are written as such, and floating-point numbers when one has a
 *     decimal point or an exponent, unless --store says otherwise.
 *   - A column of metadata has the type that an option or a line `#moxi:types`
 *     gives it (values.c lists the types), or the one that fits its values. In
 *     a `#q2:types` line, categorical means string and numeric number. An
 *     empty cell and NA are missing. In a column of text, a quoted "" or "NA"
 *     is an ordinary value.
 *   - `moxi add` leaves the columns that the file has as they are, but for those of text
 *     that become references (refs.c), and enums that --link makes references.
 * A folder that `moxi export` wrote is read as it stands: rows and columns keep their
 * order.
 *
 * An error leaves no output behind: the file gets its name when it is complete
 * and has been checked, and until then an older one of that name stays.
 *
 * SPDX-License-Identifier: MIT
 */
#include "build.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void builder_init(builder *b)
{
    memset(b, 0, sizeof *b);
    b->quotes = 1;
    moxi_writer_options_init(&b->options);
    GROW(b->axes, b->cap_axes, 1);
    memset(b->axes, 0, sizeof *b->axes);
    b->axes[0].name = MOXI_SAMPLES;
    b->n_axes = 1;
}

char *keep(builder *b, const char *s, size_t n) { return arena_put(&b->mem, s, n); }

/* ---- objects ------------------------------------------------------------- */

static int is_name(const char *name, const char *s, size_t len) { return strlen(name) == len && memcmp(name, s, len) == 0; }

size_t find_axis(const builder *b, const char *name, size_t len)
{
    size_t i;
    if (moxi_means_samples(name, len)) return b->have_samples ? 0 : b->n_axes;
    for (i = 1; i < b->n_axes && !is_name(b->axes[i].name, name, len); i++) {}
    return i;
}

size_t add_axis(builder *b, const char *name, int is_feature)
{
    const size_t i = b->n_axes;
    if (moxi_means_samples(name, strlen(name))) {
        b->have_samples = 1;
        return 0;
    }
    GROW(b->axes, b->cap_axes, i + 1);
    memset(&b->axes[i], 0, sizeof b->axes[i]);
    b->axes[i].name = KEEP(b, name);
    b->axes[i].is_feature = is_feature;
    b->axes[i].line = b->n_said;
    return b->n_axes++;
}

size_t find_matrix(const builder *b, const char *name, size_t len)
{
    size_t i;
    for (i = 0; i < b->n_mats && !is_name(b->mats[i].name, name, len); i++) {}
    return i;
}

int has_matrix(const builder *b, const char *name)
{
    return find_matrix(b, name, strlen(name)) < b->n_mats || ids_find(&b->old_mats, name) != CLI_NONE;
}

/* Object i of all that there are, those of the file first in each kind. Returns 0 after the last. */
static int object_at(const builder *b, size_t i, owner *out)
{
    memset(out, 0, sizeof *out);
    if (i < b->n_axes) {
        out->kind = OWN_AXIS;
        out->name[0] = b->axes[i].name;
        return 1;
    }
    i -= b->n_axes;
    out->kind = OWN_MATRIX;
    if (i < b->old_mats.n) return out->name[0] = b->old_mats.id[i], 1;
    i -= b->old_mats.n;
    if (i < b->n_mats) return out->name[0] = b->mats[i].name, 1;
    i -= b->n_mats;
    out->kind = OWN_TREE;
    if (i < b->n_old_trees) return out->name[0] = b->axes[b->old_trees[i].axis].name, out->name[1] = b->old_trees[i].name, 1;
    i -= b->n_old_trees;
    if (i < b->n_trees) return out->name[0] = b->axes[b->trees[i].axis].name, out->name[1] = b->trees[i].name, 1;
    i -= b->n_trees;
    out->kind = OWN_HIERARCHY;
    if (i < b->n_old_hiers) return out->name[0] = b->axes[b->old_hiers[i].axis].name, out->name[1] = b->old_hiers[i].name, 1;
    i -= b->n_old_hiers;
    if (i < b->n_hiers) return out->name[0] = b->axes[b->hiers[i].axis].name, out->name[1] = b->hiers[i].name, 1;
    return 0;
}

static const char *object_name(const owner *o) { return o->name[1] != NULL ? o->name[1] : o->name[0]; }

int find_object(const builder *b, const char *name, owner *out)
{
    size_t i;
    if (moxi_means_samples(name, strlen(name))) name = MOXI_SAMPLES;
    for (i = 0; object_at(b, i, out); i++)
        if (strcmp(object_name(out), name) == 0) return 1;
    return 0;
}

static void put_word(strbuf *to, const char *s) { buf_put(to, s, strlen(s)); }

/* The length of a name without the end that stands for the rows or the columns of a matrix, or 0. */
static size_t attached_to(const char *name)
{
    static const char *const ends[2] = {"_attached_rows", "_attached_cols"};
    const size_t n = strlen(name), len = strlen(ends[0]);
    return n > len && (same_nocase(name + n - len, ends[0]) || same_nocase(name + n - len, ends[1])) ? n - len : 0;
}

int name_is_free(const builder *b, const char *name, strbuf *why)
{
    static const char *const kinds[] = {"", "an axis", "", "a matrix", "a tree", "a hierarchy"};
    const size_t stem = attached_to(name);
    owner o;
    size_t i;
    if (moxi_means_samples(name, strlen(name))) {
        if (why != NULL) put_word(why, "`"), put_word(why, show(name)), put_word(why, "` means the axis of the samples, and nothing else can be called so");
        return 0;
    }
    for (i = 0; object_at(b, i, &o); i++) {
        const char *other = object_name(&o);
        const size_t own = attached_to(other);
        if (same_nocase(other, name)) {
            if (why == NULL) return 0;
            put_word(why, "there is ");
            put_word(why, kinds[o.kind]);
            put_word(why, " `");
            put_word(why, show(other));
            put_word(why, strcmp(other, name) == 0 ? "` already" : "` already, and letter case does not tell two names apart");
            return 0;
        }
        /* (this does not know whether the name is for a matrix, and is strict about it) */
        if ((stem > 0 && o.kind == OWN_MATRIX && moxi_same_name(name, stem, other, strlen(other))) || (own > 0 && moxi_same_name(other, own, name, strlen(name)))) {
            const char *const matrix_name = stem > 0 ? other : name, *const end_name = stem > 0 ? name : other;
            if (why == NULL) return 0;
            put_word(why, "the name `");
            put_word(why, show(end_name));
            put_word(why, "` stands for the fields of one side of a matrix `");
            put_word(why, show(matrix_name));
            put_word(why, "`");
            return 0;
        }
    }
    return 1;
}

const char *free_name(builder *b, const char *word)
{
    char name[40];
    unsigned long i;
    for (i = 1;; i++) {
        sprintf(name, "%s%lu", word, i);
        if (name_is_free(b, name, NULL)) return KEEP(b, name);
    }
}

column *find_column(const fieldset *f, const char *name)
{
    size_t i;
    for (i = 0; i < f->n; i++)
        if (f->cols[i].type.kind != T_REASON && strcmp(f->cols[i].name, name) == 0) return &f->cols[i];
    return NULL;
}

const char *field_like(const fieldset *f, const char *name)
{
    size_t i;
    for (i = 0; i < f->names.n; i++)
        if (same_nocase(f->names.id[i], name)) return f->names.id[i];
    for (i = 0; i < f->n; i++)
        if (f->cols[i].type.kind != T_REASON && same_nocase(f->cols[i].name, name)) return f->cols[i].name;
    return NULL;
}

int has_field(const fieldset *f, const char *name) { return ids_find(&f->names, name) != CLI_NONE || find_column(f, name) != NULL; }

matrix *add_matrix(builder *b, const char *name, const char *path)
{
    matrix *m;
    GROW(b->mats, b->cap_mats, b->n_mats + 1);
    m = &b->mats[b->n_mats++];
    memset(m, 0, sizeof *m);
    m->name = KEEP(b, name);
    m->path = KEEP(b, path);
    m->symmetric = -1;
    return m;
}

tree *add_tree(builder *b, size_t axis_no, const char *name, const char *path)
{
    tree *t;
    GROW(b->trees, b->cap_trees, b->n_trees + 1);
    t = &b->trees[b->n_trees++];
    memset(t, 0, sizeof *t);
    t->axis = axis_no;
    t->name = KEEP(b, name);
    t->path = KEEP(b, path);
    t->rooted = -1;
    return t;
}

hierarchy *add_hierarchy(builder *b, size_t axis_no, const char *name)
{
    hierarchy *h;
    GROW(b->hiers, b->cap_hiers, b->n_hiers + 1);
    h = &b->hiers[b->n_hiers++];
    memset(h, 0, sizeof *h);
    h->axis = axis_no;
    h->name = KEEP(b, name);
    return h;
}

void add_level(hierarchy *h, const char *level, const char *confidence)
{
    GROW(h->level, h->cap_level, h->n + 1);
    GROW(h->confidence, h->cap_confidence, h->n + 1);
    h->level[h->n] = level;
    h->confidence[h->n++] = confidence;
}

/* ---- identifiers --------------------------------------------------------- */

static size_t new_source(builder *b, const char *path, size_t axis_no)
{
    source *s;
    GROW(b->sources, b->cap_sources, b->n_sources + 1);
    s = &b->sources[b->n_sources];
    memset(s, 0, sizeof *s);
    s->path = KEEP(b, path);
    s->axis = axis_no;
    return b->n_sources++;
}

/* The entry that an identifier of a file is, which it may name once. */
static uint32_t name_entry(builder *b, size_t source_no, const char *id, uint64_t line, int is_new)
{
    source *s = &b->sources[source_no];
    axis *x = &b->axes[s->axis];
    uint32_t e;
    size_t old = s->cap;
    if (id[0] == '\0') die_at(s->path, line, "an identifier is empty");
    if (!is_new && ids_find(&x->ids, id) == CLI_NONE) die_at(s->path, line, "'%s' is not on the axis `%s`", show(id), show(x->name));
    e = ids_add(&x->ids, id);
    if (e >= s->cap) {
        GROW(s->seen, s->cap, (size_t)e + 1);
        memset(s->seen + old, 0, s->cap - old);
    }
    if (s->seen[e]) die_at(s->path, line, "the identifier '%s' occurs twice", show(id));
    s->seen[e] = 1;
    s->count++;
    return e;
}

void add_label(builder *b, labels *l, const char *id, uint64_t line)
{
    GROW(l->id, l->cap, l->n + 1);
    GROW(l->line, l->cap_line, l->n + 1);
    l->id[l->n] = KEEP(b, id);
    l->line[l->n++] = line;
}

size_t count_known(const builder *b, const labels *l, size_t axis_no)
{
    size_t i, n = 0;
    for (i = 0; i < l->n; i++) n += ids_find(&b->axes[axis_no].ids, l->id[i]) != CLI_NONE;
    return n;
}

static void check_strict(const builder *b)
{
    size_t i, k;
    for (i = 0; i < b->n_sources; i++) {
        const source *s = &b->sources[i];
        const axis *x = &b->axes[s->axis];
        if (s->count == x->ids.n) continue;
        for (k = 0; k < s->cap && s->seen[k]; k++) {}
        die("%s: lacks %lu of the %lu identifiers of the axis `%s`, the first is '%s' (--strict)", s->path,
            (unsigned long)(x->ids.n - s->count), (unsigned long)x->ids.n, show(x->name), show(x->ids.id[k]));
    }
}

/* ---- lineages ------------------------------------------------------------ */

/* The names of the levels: those that the user gives, or what the prefixes say. */
static void split_named(lineages *out, const char *const *text, size_t n, char *const *ranks, int n_ranks)
{
    strbuf places = {NULL, 0, 0};
    int i;
    for (i = 0; i < n_ranks; i++) { /* the library takes them as one text, so names with commas are put in here */
        char number[24];
        sprintf(number, "%s%d", i > 0 ? "," : "", i);
        buf_put(&places, number, strlen(number));
    }
    split_lineages(out, text, n, n_ranks > 0 ? places.p : NULL);
    for (i = 0; n_ranks > 0 && (size_t)i < out->n_levels; i++) out->names[i] = ranks[atoi(out->names[i])];
    free(places.p);
}

const char *with_prefix(builder *b, const char *prefix, const char *name)
{
    strbuf s = {NULL, 0, 0};
    const char *all;
    if (prefix == NULL || *prefix == '\0') return name;
    buf_put(&s, prefix, strlen(prefix));
    buf_put(&s, name, strlen(name));
    all = keep(b, s.p, s.n);
    free(s.p);
    return all;
}

int split_taxonomy(builder *b, frame *f, size_t axis_no, char *const *ranks, int n_ranks, int lenient)
{
    const axis *x = &b->axes[axis_no];
    const char **text, *taken = NULL;
    column *c, *all;
    lineages l;
    size_t at, i, k;
    for (at = 0; at < f->n_col && (f->col[at].declared || f->col[at].is_first || !is_lineage_name(f->col[at].in_file)); at++) {}
    if (at == f->n_col || axis_no == 0) return 0;
    c = &f->col[at];
    text = (const char **)cli_alloc(c->n, sizeof *text);
    for (i = 0; i < c->n; i++) {
        const char *s = c->cells[i].text;
        if (s == NULL) continue;
        s += strspn(s, " \t");
        if (is_na(s)) continue;
        if (strncmp(s, "['", 2) == 0 || strncmp(s, "[u'", 3) == 0)
            die_at(f->path, c->cells[i].line, "the lineage is a Python list; use `biom convert --tsv-metadata-formatter sc_separated`");
        text[i] = s;
    }
    split_named(&l, text, c->n, ranks, n_ranks);
    free((void *)text);
    for (i = 0; i < l.n_levels; i++) {
        l.names[i] = with_prefix(b, f->prefix, l.names[i]);
        for (k = 0; k < i; k++)
            if (same_nocase(l.names[i], l.names[k])) die("%s: two levels of the lineages are called '%s'", f->path, show(l.names[i]));
        if (taken == NULL) taken = field_like(&x->fields, l.names[i]);
    }
    if (lenient && taken != NULL) {
        warn("the lineages in %s are left out, because `%s` has the field '%s' already", f->path, show(x->name), show(taken));
        l.n_levels = 0;
    }
    all = (column *)cli_alloc(f->n_col - 1 + l.n_levels, sizeof *all);
    for (i = 0; i < l.n_levels; i++) {
        all[i].name = all[i].in_file = KEEP(b, l.names[i]);
        all[i].path = f->path;
        all[i].n = c->n;
        all[i].cells = (cell *)cli_alloc(c->n, sizeof *all[i].cells);
        for (k = 0; k < c->n; k++) {
            const char *v = l.values[i * c->n + k];
            all[i].cells[k].text = v != NULL ? KEEP(b, v) : NULL;
            all[i].cells[k].line = c->cells[k].line;
            all[i].cells[k].quoted = 1;
        }
        all[i].type.kind = T_PLAIN;
        all[i].type.type = MOXI_STRING;
        all[i].declared = all[i].is_level = 1;
    }
    for (k = 0; k < f->n_col; k++)
        if (k != at) all[i++] = f->col[k];
    free(c->cells);
    free(f->col);
    f->col = all;
    f->n_col += l.n_levels;
    f->n_col--;
    f->n_levels = l.n_levels;
    lineages_free(&l);
    return 1;
}

/* ---- tables of numbers --------------------------------------------------- */

void add_cell(matrix *m, uint32_t row, uint32_t col, uint8_t tag, uint64_t bits)
{
    size_t n = m->n++;
    GROW(m->row, m->cap_row, m->n);
    GROW(m->col, m->cap_col, m->n);
    GROW(m->bits, m->cap_bits, m->n);
    GROW(m->tag, m->cap_tag, m->n);
    m->row[n] = row;
    m->col[n] = col;
    m->bits[n] = bits;
    m->tag[n] = tag;
}

/* Is this double the very integer that the literal says? */
static int exact_integer(const char *s, double v)
{
    char text[400];
    if (*s == '+' || *s == '-') s++;
    while (*s == '0' && s[1] != '\0') s++;
    if (strlen(s) >= sizeof text) return 0;
    sprintf(text, "%.0f", fabs(v));
    return strcmp(text, s) == 0;
}

CLI_NORETURN static void die_number(const builder *b, const table *t, const char *s, const char *name)
{
    die_at(t->path, t->line, "'%s' is not a number (column '%s')%s", show(s), show(name), b->not_number != NULL ? b->not_number : "");
}

/* Reads the text of a cell. Returns 0 when it is zero. */
static int read_cell(const builder *b, matrix *m, const table *t, size_t j, uint8_t *tag, uint64_t *bits)
{
    const char *s = CELL(t, j + 1), *name = t->names[j];
    double v = 0;
    whole w;
    int kind;
    *tag = V_MISSING;
    *bits = 0;
    if (s[0] == '0' && s[1] == '\0') return 0;
    if (is_na(s)) return 1;
    if (is_true(s) || is_false(s)) {
        if (m->type != MOXI_BOOL)
            die_at(t->path, t->line, "'%s' is not a number (column '%s'); for a matrix of true and false use --store bool", show(s),
                   show(name));
        *tag = V_WHOLE;
        *bits = 1;
        return is_true(s);
    }
    kind = parse_number(s, &v);
    if (kind == NUM_NOT) die_number(b, t, s, name);
    if (kind == NUM_RANGE) die_at(t->path, t->line, "%s is too large a number (column '%s')", show(s), show(name));
    if (v != v && !b->keep_nan) return 1;
    if (kind == NUM_INT && parse_whole(s, &w)) {
        *tag = w.neg ? V_NEGATIVE : V_WHOLE;
        *bits = w.mag;
        return w.mag != 0;
    }
    if (kind != NUM_INT) {
        m->any_real = 1;
        if (!double_whole(v, &w)) m->any_fraction = 1;
    }
    if (kind == NUM_INT && m->type == 0 && !exact_integer(s, v))
        die_at(t->path, t->line, "%s is too large an integer to be kept exactly (column '%s')", show(s), show(name));
    if (v == 0.0 && !signbit(v)) return 0;
    *tag = V_REAL;
    memcpy(bits, &v, sizeof v);
    return 1;
}

/* Opens the file of an action. */
static void open_table(const builder *b, table *t, const char *path)
{
    if (b->text != NULL) table_open_text(t, strcmp(path, "-") == 0 ? "standard input" : path, b->text, b->text_n, b->sep, b->quotes);
    else table_open(t, path, b->sep, b->quotes);
    /* (a file has been looked at before, and a pipe can be read only once) */
    if (b->text == NULL && strcmp(path, "-") == 0 && t->label[0] == '(') die("%s: this is a tree; read it with --tree, or with --results when it was computed from the data", t->path);
}

void read_labels(builder *b, const char *path, labels ids[2])
{
    table t;
    size_t j;
    open_table(b, &t, path);
    for (j = 0; j < t.n_names; j++) add_label(b, &ids[1], t.names[j], 1);
    while (table_next(&t)) {
        if (!t.quoted[0] && CELL(&t, 0)[0] == '#') continue;
        add_label(b, &ids[0], CELL(&t, 0), t.line);
    }
    table_close(&t);
}

void read_numbers(builder *b, matrix *m, labels ids[2], frame *lineage)
{
    table t;
    size_t n_cols, j, cap = 0;
    int with_lineage;

    open_table(b, &t, m->path);
    m->path = KEEP(b, t.path); /* (standard input has a name now) */
    table_distinct(&t);
    if (t.n_names == 0 && !m->as_is) die_at(t.path, t.line, "the header has one cell; is the separator right?");
    n_cols = t.n_names;
    with_lineage = lineage != NULL && n_cols > 0 && is_lineage_name(t.names[n_cols - 1]);
    if (with_lineage) {
        n_cols--;
        memset(lineage, 0, sizeof *lineage);
        lineage->path = m->path;
        lineage->n_col = 1;
        lineage->col = (column *)cli_alloc(1, sizeof *lineage->col);
        lineage->col->name = lineage->col->in_file = KEEP(b, t.names[n_cols]);
        lineage->col->path = m->path;
    }
    if (!m->as_is && (n_cols == 0 || !t.have_row)) die("%s: the table has no numbers", t.path);
    for (j = 0; j < n_cols; j++) add_label(b, &ids[1], t.names[j], 1);
    while (table_next(&t)) {
        const uint32_t row = (uint32_t)ids[0].n;
        add_label(b, &ids[0], CELL(&t, 0), t.line);
        if (t.n_cells < n_cols + 1)
            die_at(t.path, t.line, "the row has %lu cells, but the header has %lu", (unsigned long)t.n_cells, (unsigned long)t.n_names + 1);
        for (j = 0; j < n_cols; j++) {
            uint8_t tag;
            uint64_t bits;
            if (read_cell(b, m, &t, j, &tag, &bits)) add_cell(m, row, (uint32_t)j, tag, bits);
        }
        if (with_lineage) {
            column *c = lineage->col;
            GROW(c->cells, cap, c->n + 1);
            memset(&c->cells[c->n], 0, sizeof *c->cells);
            c->cells[c->n].line = t.line;
            if (t.n_cells > n_cols + 1) c->cells[c->n].text = KEEP(b, CELL(&t, n_cols + 1));
            c->n++;
        }
    }
    table_close(&t);
}

/* A cell that a long table lists. */
typedef struct listed {
    uint32_t row, col;
    uint64_t line;
} listed;

static int by_cell(const void *x, const void *y)
{
    const listed *a = (const listed *)x, *b = (const listed *)y;
    if (a->row != b->row) return a->row < b->row ? -1 : 1;
    if (a->col != b->col) return a->col < b->col ? -1 : 1;
    return a->line < b->line ? -1 : a->line > b->line;
}

void read_long(builder *b, matrix *m, labels ids[2])
{
    table t;
    idset known[2];
    listed *at = NULL;
    size_t n = 0, cap = 0, i;
    uint32_t r, c;
    int k;
    memset(known, 0, sizeof known);
    open_table(b, &t, m->path);
    m->path = KEEP(b, t.path);
    if (t.n_names != 2) die_at(t.path, t.header_line, "a long table of a matrix has three columns: the row, the column and the value");
    while (table_next(&t)) {
        uint32_t no[2];
        uint8_t tag;
        uint64_t bits;
        if (t.n_cells < 3) die_at(t.path, t.line, "the line has %lu cells, and not three", (unsigned long)t.n_cells);
        for (k = 0; k < 2; k++) {
            no[k] = ids_add(&known[k], CELL(&t, k));
            if (no[k] == ids[k].n) add_label(b, &ids[k], CELL(&t, k), t.line);
        }
        GROW(at, cap, n + 1);
        at[n].row = no[0];
        at[n].col = no[1];
        at[n++].line = t.line;
        if (read_cell(b, m, &t, 1, &tag, &bits)) add_cell(m, no[0], no[1], tag, bits);
    }
    if (n > 0) qsort(at, n, sizeof *at, by_cell);
    for (i = 1; i < n; i++)
        if (at[i].row == at[i - 1].row && at[i].col == at[i - 1].col)
            die_at(t.path, at[i].line, "a second line for the row '%s' and the column '%s'", show(ids[0].id[at[i].row]), show(ids[1].id[at[i].col]));
    if (m->implicit == MOXI_IMPLICIT_MISSING) { /* what is not listed is missing, and not zero */
        for (i = 0, r = 0; r < ids[0].n; r++)
            for (c = 0; c < ids[1].n; c++) {
                if (i < n && at[i].row == r && at[i].col == c) i++;
                else add_cell(m, r, c, V_MISSING, 0);
            }
    }
    free(at);
    for (k = 0; k < 2; k++) ids_free(&known[k]);
    table_close(&t);
}

void turn_matrix(matrix *m)
{
    const side s = m->side[0];
    uint32_t *p = m->row;
    size_t cap = m->cap_row;
    m->side[0] = m->side[1];
    m->side[1] = s;
    m->row = m->col;
    m->cap_row = m->cap_col;
    m->col = p;
    m->cap_col = cap;
}

void bind_side(builder *b, matrix *m, int which, const labels *l, size_t axis_no, int is_new)
{
    side *s = &m->side[which];
    const size_t no = new_source(b, m->path, axis_no);
    size_t i;
    s->axis = axis_no;
    GROW(s->entry, s->cap, l->n);
    for (i = 0; i < l->n; i++) s->entry[i] = name_entry(b, no, l->id[i], l->line[i], is_new);
    s->n = l->n;
}

/* ---- metadata tables ----------------------------------------------------- */

static void read_types(const table *t, column *c, const char *path)
{
    int q2 = same_nocase(CELL(t, 0), Q2_TYPES_ROW);
    size_t j;
    for (j = 0; j + 1 < t->n_cells; j++) {
        const char *s = CELL(t, j + 1);
        char err[256];
        vtype v;
        if (s[0] == '\0') continue;
        if (q2 && !same_nocase(s, "categorical") && !same_nocase(s, "numeric"))
            die_at(path, t->line, "'%s' is not a column type of QIIME 2; use categorical or numeric, or a line that begins with %s", show(s),
                   TYPES_ROW);
        if (!parse_type(s, &v, NULL, err)) die_at(path, t->line, "%s (column '%s')", err, show(c[j].name));
        if (q2 && c[j].declared) continue;
        c[j].type = v;
        c[j].declared = !q2 && v.kind != T_AUTO;
    }
}

void read_frame(builder *b, const char *path, int what, frame *f)
{
    table t;
    size_t j, n = 0, *cap;
    const int is_history = what == FRAME_HISTORY, from = what == FRAME_RESULTS ? 0 : 1; /* the cell of the first column */

    memset(f, 0, sizeof *f);
    open_table(b, &t, path);
    f->path = path = KEEP(b, t.path);
    f->n_col = t.n_names + 1 - (size_t)from;
    f->col = (column *)cli_alloc(f->n_col, sizeof *f->col);
    cap = (size_t *)cli_alloc(f->n_col, sizeof *cap);
    for (j = 0; j < f->n_col; j++) {
        f->col[j].is_first = j + (size_t)from == 0;
        f->col[j].name = f->col[j].in_file = KEEP(b, f->col[j].is_first ? t.label : t.names[j + (size_t)from - 1]);
        f->col[j].path = path;
    }
    if (is_history) {
        const moxi_key *k = moxi_key_info(MOXI_OWNER_HISTORY, t.label, strlen(t.label));
        if (k != NULL) die_at(path, 1, "the first column of a history must number the steps, and here it is '%s'", k->key);
    }
    while (table_next(&t)) {
        const char *id = CELL(&t, 0);
        if (!t.quoted[0] && id[0] == '#') {
            /* a comment, or the types of the columns */
            if (same_nocase(id, TYPES_ROW) || same_nocase(id, Q2_TYPES_ROW)) read_types(&t, f->col + 1 - from, path);
            continue;
        }
        if (is_history && id[0] == '\0') die_at(path, t.line, "the step has no number");
        add_label(b, &f->ids, id, t.line);
        for (j = 0; j < f->n_col; j++) {
            cell *k;
            const size_t at = j + (size_t)from;
            const char *s = at < t.n_cells ? CELL(&t, at) : NULL;
            GROW(f->col[j].cells, cap[j], n + 1);
            k = &f->col[j].cells[n];
            k->text = s != NULL ? KEEP(b, s) : NULL;
            k->quoted = s != NULL && t.quoted[at];
            k->line = t.line;
        }
        n++;
    }
    for (j = 0; j < f->n_col; j++) f->col[j].n = n;
    free(cap);
    table_close(&t);
}

void prefix_frame(builder *b, frame *f, const char *prefix)
{
    size_t i, j;
    if (prefix == NULL) return;
    f->prefix = prefix;
    for (i = 0; i < f->n_col; i++) {
        vtype *t = &f->col[i].type;
        /* a reason names its field as the file has it, when it is in the file */
        for (j = 0; t->kind == T_REASON && j < f->n_col && strcmp(t->name, f->col[j].in_file) != 0; j++) {}
        if (t->kind == T_REASON && j < f->n_col) t->name = with_prefix(b, prefix, t->name);
    }
    for (i = 0; i < f->n_col; i++) f->col[i].name = with_prefix(b, prefix, f->col[i].in_file);
}

/* Is there a column of this name before column j, letter case aside? Columns of reasons are no fields. */
static int is_repeated(const frame *f, size_t j, const char *name)
{
    size_t i;
    for (i = 0; i < j && (f->col[i].type.kind == T_REASON || !same_nocase(f->col[i].name, name)); i++) {}
    return i < j;
}

void free_columns(builder *b, frame *f, const fieldset *owned, const char *owner)
{
    size_t j, k;
    for (j = 0; j < f->n_col; j++) {
        column *c = &f->col[j];
        const char *old = c->name, *there;
        char number[24];
        strbuf name = {NULL, 0, 0};
        unsigned long n = 0;
        if (c->type.kind == T_REASON || (c->is_first && c->in_file[0] == '\0')) continue; /* (name_first) */
        there = field_like(owned, old);
        if (there == NULL && !is_repeated(f, j, old)) continue;
        do { /* the other columns keep their names, those after this one, too */
            sprintf(number, "_%lu", ++n);
            name.n = 0;
            put_word(&name, old);
            put_word(&name, number);
            for (k = 0; k < f->n_col && (k == j || f->col[k].type.kind == T_REASON || !same_nocase(f->col[k].name, name.p)); k++) {}
        } while (k < f->n_col || field_like(owned, name.p) != NULL);
        c->name = keep(b, name.p, name.n);
        if (there != NULL) warn("%s: the column '%s' becomes the field `%s`, because %s has a field '%s' already", f->path, show(c->in_file), show(c->name), owner, show(there));
        else warn("%s: the column '%s' becomes the field `%s`, because another column has that name", f->path, show(c->in_file), show(c->name));
        for (k = 0; k < f->n_col; k++) /* the reasons of a column belong to the first one that is called so, and follow it */
            if (f->col[k].type.kind == T_REASON && strcmp(f->col[k].type.name, old) == 0 && !is_repeated(f, j, old)) f->col[k].type.name = c->name;
        free(name.p);
    }
}

const char *folder_field(builder *b, const fieldset *f, const char *name)
{
    size_t i;
    for (i = 0; i < f->n; i++)
        if (f->cols[i].folder == b->folder && f->cols[i].type.kind != T_REASON && strcmp(f->cols[i].in_file, name) == 0) return f->cols[i].name;
    return with_prefix(b, b->prefix, name);
}

/* Adds the columns of a frame to what their owner has. owner is for messages. */
static void take_columns(builder *b, frame *f, fieldset *to, uint32_t *entry, const char *owner)
{
    size_t j;
    free_columns(b, f, to, owner);
    for (j = 0; j < f->n_col; j++) {
        column *c = &f->col[j];
        c->line = b->n_said;
        c->tags = b->tags;
        c->folder = b->folder;
        c->prefix = f->prefix;
        c->n = f->ids.n;
        c->entry = entry;
        GROW(to->cols, to->cap, to->n + 1);
        to->cols[to->n++] = *c;
    }
    free(f->col);
    f->col = NULL;
}

void bind_frame(builder *b, frame *f, size_t axis_no, int is_new)
{
    const size_t no = new_source(b, f->path, axis_no);
    uint32_t *entry = (uint32_t *)cli_alloc(f->ids.n, sizeof *entry);
    strbuf owner = {NULL, 0, 0};
    size_t i;
    for (i = 0; i < f->ids.n; i++) entry[i] = name_entry(b, no, f->ids.id[i], f->ids.line[i], is_new);
    buf_char(&owner, '`');
    put_word(&owner, show(b->axes[axis_no].name));
    buf_char(&owner, '`');
    take_columns(b, f, &b->axes[axis_no].fields, entry, owner.p);
    free(owner.p);
    if (f->n_levels > 0) { /* the lineages of the table are a hierarchy */
        const fieldset *x = &b->axes[axis_no].fields;
        hierarchy *h = add_hierarchy(b, axis_no, free_name(b, "hierarchy"));
        for (i = 0; i < f->n_levels; i++) add_level(h, x->cols[x->n - f->n_col + i].name, NULL);
    }
}

void bind_side_frame(builder *b, frame *f, matrix *m, int which)
{
    side *s = &m->side[which];
    const size_t n = b->axes[s->axis].ids.n, before = b->n_sources, no = new_source(b, f->path, s->axis);
    uint32_t *entry = (uint32_t *)cli_alloc(f->ids.n, sizeof *entry), *number = (uint32_t *)cli_alloc(n, sizeof *number);
    size_t i;
    for (i = 0; i < n; i++) number[i] = CLI_NONE;
    for (i = 0; i < s->n; i++) number[s->entry[i]] = (uint32_t)i;
    for (i = 0; i < f->ids.n; i++) {
        entry[i] = name_entry(b, no, f->ids.id[i], f->ids.line[i], 0);
        if (number[entry[i]] == CLI_NONE)
            die_at(f->path, f->ids.line[i], "'%s' is not a %s of the matrix `%s`", show(f->ids.id[i]), which == 0 ? "row" : "column", show(m->name));
        entry[i] = number[entry[i]];
    }
    take_columns(b, f, &s->fields, entry, which == 0 ? "the rows of the matrix" : "the columns of the matrix");
    free(number);
    free(b->sources[before].seen); /* --strict is not about this file */
    b->n_sources = before;
}

void read_history(builder *b, frame *f)
{
    uint32_t *entry = (uint32_t *)cli_alloc(f->ids.n, sizeof *entry);
    size_t i;
    for (i = 0; i < f->ids.n; i++) entry[i] = (uint32_t)i;
    b->n_steps = f->ids.n;
    take_columns(b, f, &b->history, entry, "the history");
}

/* ---- fields --------------------------------------------------------------- */

static uint32_t add_field(builder *b, fieldset *f, uint8_t owner_type, uint32_t owner, const char *name, uint32_t array, uint32_t reasons)
{
    uint32_t no;
    size_t at = f->names.n;
    ids_add(&f->names, name);
    GROW(f->number, f->cap_number, at + 1);
    W(b, moxi_add_field(b->w, owner_type, owner, name, strlen(name), array, reasons, &no));
    f->number[at] = no;
    return no;
}

/* Writes the columns that belong to one owner of length n. final is NULL, or
 * gives the place of each entry. */
static void write_fields(builder *b, fieldset *f, uint8_t owner_type, uint32_t owner, size_t n, const uint32_t *final)
{
    column **reason = (column **)cli_alloc(f->n, sizeof *reason);
    cell *v = (cell *)cli_alloc(n, sizeof *v), *why = (cell *)cli_alloc(n, sizeof *why);
    size_t i, k, r;
    for (i = 0; i < f->n; i++) {
        column *c = &f->cols[i];
        if (c->type.kind != T_REASON) continue;
        for (k = 0; k < f->n && (f->cols[k].type.kind == T_REASON || strcmp(f->cols[k].name, c->type.name) != 0); k++) {}
        if (k == f->n)
            die("%s: the column '%s' gives reasons for the column '%s', which does not exist", c->path, show(c->name), show(c->type.name));
        if (reason[k] != NULL) die("%s: two columns give reasons for the column '%s'", c->path, show(c->type.name));
        reason[k] = c;
    }
    for (i = 0; i < f->n; i++) {
        column *c = &f->cols[i];
        const vtype *t = &c->type;
        vtype text;
        uint32_t array, reasons = MOXI_NONE;
        if (t->kind == T_REASON) continue;
        if (ids_find(&f->names, c->name) != CLI_NONE) die("%s: the column '%s' exists already for its owner", c->path, show(c->name));
        memset(v, 0, n * sizeof *v);
        for (r = 0; r < c->n; r++) {
            cell *to = &v[final != NULL ? final[c->entry[r]] : c->entry[r]];
            *to = c->cells[r];
            if (to->text == NULL || (is_na(to->text) && !to->quoted)) continue;
            if (c->is_taxon) {
                to->text = clean_taxon((char *)to->text);
                to->quoted = 1;
            } else if (c->is_level && to->text[0] == '\0') {
                die_at(c->path, to->line, "a level of a hierarchy cannot be an empty text; leave the cell empty when it is missing (column '%s')",
                       show(c->name));
            }
        }
        if (c->is_level && !is_text_type(t)) {
            if (c->declared) die("%s: the column '%s' is a level of a hierarchy, so it must be a string or an enum", c->path, show(c->name));
            memset(&text, 0, sizeof text);
            text.kind = T_PLAIN;
            text.type = MOXI_STRING;
            t = &text;
        }
        array = add_values(b, t, v, n, c->path, c->name);
        if (reason[i] != NULL) {
            column *q = reason[i];
            int is_text = is_text_type(t) || t->kind == T_AUTO;
            memset(why, 0, n * sizeof *why);
            for (r = 0; r < q->n; r++) why[final != NULL ? final[q->entry[r]] : q->entry[r]] = q->cells[r];
            for (r = 0; r < n; r++) {
                if (why[r].text == NULL || (is_na(why[r].text) && !why[r].quoted)) continue;
                if (v[r].text != NULL && (!is_na(v[r].text) || (is_text && v[r].quoted)))
                    die_at(q->path, why[r].line, "there is a reason for a missing value, '%s', but the value is '%s' (column '%s')",
                           show(why[r].text), show(v[r].text), show(c->name));
            }
            reasons = add_values(b, &q->type, why, n, q->path, q->name);
        }
        add_field(b, f, owner_type, owner, c->name, array, reasons);
    }
    free(reason);
    free(v);
    free(why);
}

static uint32_t need_field(const axis *x, const char *hier, const char *name)
{
    uint32_t i = ids_find(&x->fields.names, name);
    if (i == CLI_NONE) die("the hierarchy `%s` names the field '%s', which the axis `%s` does not have", show(hier), show(name), show(x->name));
    return x->fields.number[i];
}

static void write_hierarchies(builder *b)
{
    size_t i, k;
    for (i = 0; i < b->n_hiers; i++) {
        const hierarchy *h = &b->hiers[i];
        const axis *x = &b->axes[h->axis];
        uint32_t *field = (uint32_t *)cli_alloc(h->n, sizeof *field), *confidence = (uint32_t *)cli_alloc(h->n, sizeof *confidence);
        for (k = 0; k < h->n; k++) {
            field[k] = need_field(x, h->name, h->level[k]);
            confidence[k] = h->confidence[k] != NULL ? need_field(x, h->name, h->confidence[k]) : MOXI_NONE;
        }
        W(b, moxi_add_hierarchy(b->w, h->name, strlen(h->name), (uint32_t)h->axis, field, confidence, (uint32_t)h->n, NULL));
        free(field);
        free(confidence);
    }
}

/* ---- trees --------------------------------------------------------------- */

/* The axis entry of the tip whose name has blanks in place of underscores.
 * Some programs write blanks that way, but only names in quotes are certain,
 * so this is not done unless it is asked for. */
static uint32_t find_with_blanks(const axis *x, const char *name, strbuf *work)
{
    size_t i;
    if (strchr(name, '_') == NULL) return CLI_NONE;
    work->n = 0;
    buf_put(work, name, strlen(name));
    for (i = 0; i < work->n; i++)
        if (work->p[i] == '_') work->p[i] = ' ';
    return ids_find(&x->ids, work->p);
}

void load_tree(builder *b, tree *r)
{
    if (b->text != NULL) read_tree_text(&r->t, strcmp(r->path, "-") == 0 ? "standard input" : r->path, b->text, b->text_n, b->node_labels, b->sep, b->quotes);
    else read_tree(&r->t, r->path, b->node_labels, b->sep, b->quotes);
}

size_t open_tree(builder *b, tree *r)
{
    load_tree(b, r);
    return match_tree(b, r);
}

size_t match_tree(builder *b, tree *r)
{
    const axis *x = &b->axes[r->axis];
    uint8_t *seen = (uint8_t *)cli_alloc(x->ids.n, 1);
    strbuf work = {NULL, 0, 0};
    size_t i, unknown = 0, found = 0, first = 0;
    int blanks = 0;
    tree_text *t = &r->t;
    if (r->rooted < 0) r->rooted = t->rooted;
    r->tip = (uint32_t *)cli_alloc(t->n_tips, sizeof *r->tip);
    for (i = 0; i < t->n_tips; i++) {
        uint32_t e = ids_find(&x->ids, t->tip_name[i]);
        if (e == CLI_NONE && !t->tip_quoted[i]) {
            e = find_with_blanks(x, t->tip_name[i], &work);
            if (e != CLI_NONE && !b->underscores) {
                e = CLI_NONE;
                blanks = 1;
            }
        }
        r->tip[i] = e;
        if (e == CLI_NONE) {
            if (unknown++ == 0) first = i;
            continue;
        }
        if (seen[e]) die("%s: the tip '%s' occurs twice", r->path, show(t->tip_name[i]));
        seen[e] = 1;
        found++;
    }
    if (blanks)
        (b->prune ? warn : die)("%s: the tip '%s' is not on the axis `%s`, which has names with blanks; --underscores-as-blanks lets underscores in the tree "
            "stand for them",
            r->path, show(t->tip_name[first]), show(x->name));
    if (found == 0 && t->n_tips > 0)
        die("%s: no tip of the tree is on the axis `%s`; the first tip is '%s'", r->path, show(x->name), show(t->tip_name[0]));
    if (unknown > 0 && !b->prune)
        die("%s: %lu of the %lu tips are not on the axis `%s`, the first is '%s'; --prune drops them", r->path, (unsigned long)unknown,
            (unsigned long)t->n_tips, show(x->name), show(t->tip_name[first]));
    if (b->strict && found < x->ids.n) {
        for (i = 0; seen[i]; i++) {}
        die("%s: lacks %lu of the %lu identifiers of the axis `%s`, the first is '%s' (--strict)", r->path,
            (unsigned long)(x->ids.n - found), (unsigned long)x->ids.n, show(x->name), show(x->ids.id[i]));
    }
    free(seen);
    free(work.p);
    return found;
}

static uint32_t add_nodes(builder *b, uint8_t type, const void *data, const uint8_t *ok, size_t n)
{
    moxi_values v;
    uint32_t a;
    memset(&v, 0, sizeof v);
    v.data = data;
    v.type = v.store = type;
    v.validity = ok;
    W(b, moxi_add_values(b->w, &v, n, MOXI_L_NONE, 0, &a));
    return a;
}

static void write_tree(builder *b, tree *r)
{
    tree_text *t = &r->t;
    size_t n = b->axes[r->axis].ids.n, i, m = 0, total;
    uint32_t *new_no = (uint32_t *)cli_alloc(t->n_inner, sizeof *new_no), v;
    uint32_t *parent;
    double *length, *support;
    uint8_t *has_length, *has_support;
    const char **label;
    moxi_tree_spec s;

    /* Keep the internal nodes above a kept tip. Children come before their
     * parents, so one pass is enough. */
    for (i = 0; i < t->n_tips; i++)
        if (r->tip[i] != CLI_NONE && t->tip_parent[i] != CLI_NONE) new_no[t->tip_parent[i]] = 1;
    for (i = 0; i + 1 < t->n_inner; i++)
        if (new_no[i]) new_no[t->inner_parent[i]] = 1;
    for (i = 0; i < t->n_inner; i++) new_no[i] = new_no[i] ? (uint32_t)m++ : CLI_NONE;
    if (n + m >= CLI_NONE) die("%s: the tree has too many nodes", r->path);
    total = n + m;

    parent = (uint32_t *)cli_alloc(total, sizeof *parent);
    length = (double *)cli_alloc(total, sizeof *length);
    support = (double *)cli_alloc(m, sizeof *support);
    has_length = bitmap_new(total);
    has_support = bitmap_new(m);
    label = (const char **)cli_alloc(m, sizeof *label);
    for (i = 0; i < total; i++) parent[i] = MOXI_NONE;
    for (i = 0; i < t->n_tips; i++) {
        if ((v = r->tip[i]) == CLI_NONE) continue;
        if (t->tip_parent[i] != CLI_NONE) parent[v] = (uint32_t)n + new_no[t->tip_parent[i]];
        length[v] = t->tip_length[i];
        if (t->tip_has_length[i]) SET_BIT(has_length, v);
    }
    for (i = 0; i < t->n_inner; i++) {
        if ((v = new_no[i]) == CLI_NONE) continue;
        if (t->inner_parent[i] != CLI_NONE) parent[n + v] = (uint32_t)n + new_no[t->inner_parent[i]];
        length[n + v] = t->inner_length[i];
        if (t->inner_has_length[i]) SET_BIT(has_length, n + v);
        support[v] = t->inner_support[i];
        if (t->inner_has_support[i]) SET_BIT(has_support, v);
        label[v] = t->inner_label[i];
    }
    memset(&s, 0, sizeof s);
    s.name = r->name;
    s.name_len = strlen(r->name);
    s.axis = (uint32_t)r->axis;
    s.rooted = r->rooted;
    s.n_nodes = total;
    s.parent_array = add_nodes(b, MOXI_UINT32, parent, NULL, total);
    s.length_array = t->has_lengths ? add_nodes(b, MOXI_FLOAT64, length, has_length, total) : MOXI_NONE;
    s.label_array = MOXI_NONE;
    if (t->has_labels) W(b, moxi_add_strings(b->w, label, NULL, m, &s.label_array));
    s.support_array = t->has_supports ? add_nodes(b, MOXI_FLOAT64, support, has_support, m) : MOXI_NONE;
    W(b, moxi_add_tree(b->w, &s, NULL));
    free(new_no);
    free(parent);
    free(length);
    free(support);
    free(has_length);
    free(has_support);
    free((void *)label);
    free(r->tip);
    tree_text_free(t);
}

/* ---- the owners of attributes ---------------------------------------------- */

void find_owner(const builder *b, const owner *o, const char *path, uint64_t line, uint8_t *type, uint32_t *no)
{
    static const uint8_t codes[] = {MOXI_OWNER_FILE,      MOXI_OWNER_AXIS,  MOXI_OWNER_FIELD, MOXI_OWNER_MATRIX, MOXI_OWNER_TREE,
                                    MOXI_OWNER_HIERARCHY, MOXI_OWNER_FIELD, MOXI_OWNER_FIELD, MOXI_OWNER_FIELD};
    const char *first = o->name[0], *second = o->name[1];
    const fieldset *f = NULL;
    size_t x = 0, i;
    *type = codes[o->kind];
    *no = 0;
    if (o->kind == OWN_FILE) return;
    if (o->kind == OWN_AXIS || o->kind == OWN_FIELD || o->kind == OWN_TREE || o->kind == OWN_HIERARCHY) {
        x = find_axis(b, first, strlen(first));
        if (x == b->n_axes) bad_input(path, line, "there is no axis `%s`", show(first));
        *no = (uint32_t)x;
        if (o->kind == OWN_FIELD) f = &b->axes[x].fields;
    } else if (o->kind == OWN_HISTORY_FIELD) {
        f = &b->history;
        second = first;
    } else {
        const int which = o->kind == OWN_ROW_FIELD ? 0 : 1;
        const uint32_t old = ids_find(&b->old_mats, first);
        x = find_matrix(b, first, strlen(first));
        if (x == b->n_mats && old == CLI_NONE) bad_input(path, line, "there is no matrix `%s`", show(first));
        *no = old != CLI_NONE ? old : (uint32_t)(x + b->old_mats.n);
        if (o->kind != OWN_MATRIX) f = old != CLI_NONE ? &b->old_mat[old].fields[which] : &b->mats[x].side[which].fields;
    }
    if (f != NULL) {
        uint32_t k = ids_find(&f->names, second);
        if (k == CLI_NONE) bad_input(path, line, "there is no field '%s'", show(second));
        *no = f->number[k];
    } else if (o->kind == OWN_TREE) {
        for (i = 0; i < b->n_old_trees && (b->old_trees[i].axis != x || strcmp(b->old_trees[i].name, second) != 0); i++) {}
        *no = (uint32_t)i;
        if (i < b->n_old_trees) return;
        for (i = 0; i < b->n_trees && (b->trees[i].axis != x || strcmp(b->trees[i].name, second) != 0); i++) {}
        if (i == b->n_trees) bad_input(path, line, "there is no tree `%s` over the axis `%s`", show(second), show(first));
        *no += (uint32_t)i;
    } else if (o->kind == OWN_HIERARCHY) {
        for (i = 0; i < b->n_old_hiers && (b->old_hiers[i].axis != x || strcmp(b->old_hiers[i].name, second) != 0); i++) {}
        *no = (uint32_t)i;
        if (i < b->n_old_hiers) return;
        for (i = 0; i < b->n_hiers && (b->hiers[i].axis != x || strcmp(b->hiers[i].name, second) != 0); i++) {}
        if (i == b->n_hiers) bad_input(path, line, "there is no hierarchy `%s` over the axis `%s`", show(second), show(first));
        *no += (uint32_t)i;
    }
}

/* ---- the file --------------------------------------------------------------- */

static int sink_write(void *ctx, const void *data, size_t n)
{
    buf_put((strbuf *)ctx, (const char *)data, n);
    return 0;
}

/* The program ends wherever it finds an error, and what has been written until
 * then goes with the writer. */
static moxi_writer *unfinished = NULL;
static void give_up(void) { moxi_writer_close(unfinished); }

static void write_stdout(const strbuf *bytes)
{
    moxi_file *check = NULL;
    moxi_open_options oo;
    FILE *out;
    /* a last look, which the library takes only at files that have a name */
    memset(&oo, 0, sizeof oo);
    oo.max_block_size = UINT64_MAX;
    if (moxi_open_memory(bytes->p, bytes->n, &oo, &check) != MOXI_OK) die("the file that was built cannot be read back");
    if (moxi_validate(check) != MOXI_OK) die("cannot build the file: %s", moxi_errmsg(check));
    moxi_close(check);
    out = open_output("-");
    fwrite(bytes->p, 1, bytes->n, out);
    close_output(out, NULL);
}

static void open_out(builder *b, const char *path, strbuf *bytes)
{
    const int to_stdout = bytes != NULL && strcmp(path, "-") == 0;
    moxi_sink sink;
    char err[300] = "out of memory";
    b->options.validate = 1;
    b->options.errbuf = err;
    b->options.errbuf_size = sizeof err;
    sink.write = sink_write;
    sink.ctx = bytes;
    if ((to_stdout ? moxi_writer_open(&sink, &b->options, &b->w) : moxi_writer_open_path(path, &b->options, &b->w)) != MOXI_OK) die("%s", err);
    b->options.errbuf = NULL;
    unfinished = b->w;
    atexit(give_up);
}

/* Learns the names of the fields that an owner has, and which are text. */
static void old_names(builder *b, moxi_file *f, uint8_t owner_type, uint32_t owner, fieldset *to)
{
    uint32_t first, count, k;
    moxi_fields_of(f, owner_type, owner, &first, &count);
    for (k = 0; k < count; k++) {
        moxi_field rec;
        moxi_array_info a;
        old_field *o;
        moxi_get_field(f, first + k, &rec);
        GROW(to->number, to->cap_number, to->names.n + 1);
        to->number[to->names.n] = first + k;
        ids_add(&to->names, keep(b, rec.name.ptr, rec.name.len));
        moxi_get_array(f, rec.array, &a);
        GROW(to->old, to->cap_old, to->n_old + 1);
        o = &to->old[to->n_old++];
        memset(o, 0, sizeof *o);
        o->kind = a.logical == MOXI_L_REF ? OLD_REF : a.logical == MOXI_L_ENUM ? OLD_ENUM : a.type == MOXI_STRING && a.logical == MOXI_L_NONE ? OLD_TEXT : OLD_OTHER;
        o->to = o->kind == OLD_REF ? a.logical_param : 0;
    }
}

/* A table of results has identifiers that say nothing of their own: those of another axis, to which
 * it has a ref, or the numbers of its rows. What is known of such an axis of the file? */
static void look_at_ids(moxi_file *f, axis *x)
{
    size_t k, r;
    char number[24];
    for (r = 0; r < x->ids.n; r++) {
        sprintf(number, "%lu", (unsigned long)r + 1);
        if (strcmp(x->ids.id[r], number) != 0) break;
    }
    x->is_rows = x->ids.n > 0 && r == x->ids.n && x->fields.n_old > 0 && x->fields.old[0].kind == OLD_REF;
    for (k = 0; k < x->fields.n_old && !x->is_shadow; k++) {
        moxi_field rec;
        values v;
        if (x->fields.old[k].kind != OLD_REF) continue;
        moxi_get_field(f, x->fields.number[k], &rec);
        values_open(f, rec.array, &v);
        for (r = 0; r < x->ids.n; r++) {
            const moxi_str s = values_str(&v, r);
            if (s.ptr == NULL || strlen(x->ids.id[r]) != s.len || memcmp(x->ids.id[r], s.ptr, s.len) != 0) break;
        }
        x->is_shadow = x->ids.n > 0 && r == x->ids.n;
        values_close(f, &v);
    }
}

void open_old(builder *b, const char *path)
{
    moxi_file *f;
    moxi_info n;
    uint32_t i, k;
    f = open_moxi(path); /* so that a mistake in the name leaves nothing behind */
    moxi_close(f);
    b->adding = 1;
    b->old_path = path;
    open_out(b, path, NULL);
    f = open_moxi(path);
    moxi_get_info(f, &n);
    for (i = 0; i < n.n_axes; i++) {
        moxi_axis x;
        values ids;
        size_t no;
        moxi_get_axis(f, i, &x);
        no = add_axis(b, keep(b, x.name.ptr, x.name.len), x.is_feature);
        b->axes[no].is_old = 1;
        values_open(f, x.ids_array, &ids);
        for (k = 0; k < x.length; k++) {
            const moxi_str s = values_str(&ids, k);
            ids_add(&b->axes[no].ids, keep(b, s.ptr, s.len));
        }
        values_close(f, &ids);
        old_names(b, f, MOXI_OWNER_AXIS, i, &b->axes[no].fields);
        if (i > 0) look_at_ids(f, &b->axes[no]);
    }
    b->old_mat = (old_matrix *)cli_alloc(n.n_matrices, sizeof *b->old_mat);
    for (i = 0; i < n.n_matrices; i++) {
        moxi_matrix x;
        moxi_get_matrix(f, i, &x);
        ids_add(&b->old_mats, keep(b, x.name.ptr, x.name.len));
        b->old_mat[i].axis[0] = x.row_axis;
        b->old_mat[i].axis[1] = x.col_axis;
        old_names(b, f, MOXI_OWNER_MATRIX_ROWS, i, &b->old_mat[i].fields[0]);
        old_names(b, f, MOXI_OWNER_MATRIX_COLS, i, &b->old_mat[i].fields[1]);
    }
    b->n_old_trees = n.n_trees;
    b->old_trees = (on_axis *)cli_alloc(n.n_trees, sizeof *b->old_trees);
    for (i = 0; i < n.n_trees; i++) {
        moxi_tree x;
        moxi_get_tree(f, i, &x);
        b->old_trees[i].axis = x.axis;
        b->old_trees[i].name = keep(b, x.name.ptr, x.name.len);
    }
    b->n_old_hiers = n.n_hierarchies;
    b->old_hiers = (on_axis *)cli_alloc(n.n_hierarchies, sizeof *b->old_hiers);
    for (i = 0; i < n.n_hierarchies; i++) {
        moxi_hierarchy x;
        moxi_get_hierarchy(f, i, &x);
        b->old_hiers[i].axis = x.axis;
        b->old_hiers[i].name = keep(b, x.name.ptr, x.name.len);
        for (k = 0; k < x.n_levels; k++) {
            const fieldset *s = &b->axes[x.axis].fields;
            moxi_level l;
            size_t at;
            moxi_get_level(f, x.first_level + k, &l);
            for (at = 0; at < s->n_old; at++) s->old[at].is_level |= s->number[at] == l.field;
        }
    }
    moxi_close(f);
}

/* ---- the step for the history ------------------------------------------------ */

void put_json(strbuf *to, const char *s)
{
    buf_char(to, '"');
    for (; *s != '\0'; s++) {
        if (*s == '"' || *s == '\\') buf_char(to, '\\');
        buf_char(to, (unsigned char)*s < 0x20 ? ' ' : *s);
    }
    buf_char(to, '"');
}

void log_begin(builder *b, const char *action, const char *value)
{
    if (b->log.n > 0) buf_char(&b->log, ',');
    buf_char(&b->log, '{');
    put_json(&b->log, action);
    buf_char(&b->log, ':');
    put_json(&b->log, value);
}

void log_put(builder *b, const char *key, const char *value)
{
    buf_char(&b->log, ',');
    put_json(&b->log, key);
    buf_char(&b->log, ':');
    put_json(&b->log, value);
}

void log_list(builder *b, const char *key, const char *const *v, size_t n)
{
    size_t i;
    buf_char(&b->log, ',');
    put_json(&b->log, key);
    put_word(&b->log, ":[");
    for (i = 0; i < n; i++) {
        if (i > 0) buf_char(&b->log, ',');
        put_json(&b->log, v[i]);
    }
    buf_char(&b->log, ']');
}

void log_end(builder *b)
{
    size_t i;
    for (i = 0; b->tags != NULL && i < b->tags->n; i++) {
        const tag *t = &b->tags->t[i];
        put_word(&b->log, i == 0 ? ",\"tag\":{" : ",");
        put_json(&b->log, t->key);
        buf_char(&b->log, ':');
        if (t->value != NULL) put_json(&b->log, t->value);
        else put_word(&b->log, "true");
        if (i + 1 == b->tags->n) buf_char(&b->log, '}');
    }
    buf_char(&b->log, '}');
}

static void put_parameters(const builder *b, strbuf *to)
{
    put_word(to, "{\"actions\":[");
    if (b->log.n > 0) buf_put(to, b->log.p, b->log.n);
    put_word(to, "]}");
}

/* A step at the end of the history of a new file, which is a table of text until it is written. */
static void add_own_step(builder *b)
{
    enum { N = 9 };
    static const char *const names[N] = {"time", "tool", "version", "action", "parameters", "citations", "inputs", "environment", "duration"};
    strbuf v[N];
    int there[N], k;
    char number[NUMBER_TEXT];
    uint32_t *entry = (uint32_t *)cli_alloc(b->n_steps + 1, sizeof *entry);
    int64_t us = (int64_t)time(NULL) * 1000000;
    size_t i, j;
    memset(v, 0, sizeof v);
    memset(there, 0, sizeof there);
    for (i = 0; i <= b->n_steps; i++) entry[i] = (uint32_t)i;
    if (b->written != NULL) parse_datetime(b->written, 1, &us);
    format_datetime(number, us);
    put_word(&v[0], number);
    put_word(&v[1], "moxi-cli");
    put_word(&v[2], CLI_VERSION);
    put_word(&v[3], b->command);
    put_parameters(b, &v[4]);
    for (k = 5; k < 7; k++) {
        const char **list = k == 5 ? b->citations : b->inputs;
        const size_t n = k == 5 ? b->n_citations : b->n_inputs;
        if (list == NULL) continue;
        buf_char(&v[k], '[');
        for (i = 0; i < n; i++) {
            if (i > 0) buf_char(&v[k], ';');
            put_item(&v[k], list[i], strlen(list[i]));
        }
        buf_char(&v[k], ']');
    }
    if (b->environment != NULL) buf_put(&v[7], b->environment, strlen(b->environment));
    if (b->duration != NULL) format_number(number, *b->duration), put_word(&v[8], number);
    for (k = 0; k < N; k++) there[k] = k < 5 || v[k].p != NULL;
    for (k = 0; k < N; k++) { /* columns that are new have nothing to say about the steps before */
        column *c;
        if (!there[k] || find_column(&b->history, names[k]) != NULL) continue;
        GROW(b->history.cols, b->history.cap, b->history.n + 1);
        c = &b->history.cols[b->history.n++];
        memset(c, 0, sizeof *c);
        c->name = names[k];
        c->path = "the history";
        c->n = b->n_steps;
        c->cells = (cell *)cli_alloc(b->n_steps, sizeof *c->cells);
    }
    for (j = 0; j < b->history.n; j++) {
        column *c = &b->history.cols[j];
        cell *more = (cell *)cli_alloc(c->n + 1, sizeof *more);
        if (c->n > 0) memcpy(more, c->cells, c->n * sizeof *more);
        for (k = 0; k < N; k++)
            if (there[k] && strcmp(c->name, names[k]) == 0 && c->type.kind != T_REASON) {
                more[c->n].text = keep(b, v[k].p, v[k].n);
                more[c->n].quoted = k < 8;
            }
        c->cells = more;
        c->entry = entry;
        c->n++;
    }
    b->n_steps++;
    for (k = 0; k < N; k++) free(v[k].p);
}

int owner_is_old(const builder *b, const owner *o)
{
    const char *first = o->name[0];
    size_t i, x;
    if (o->kind == OWN_FILE) return 1;
    if (o->kind == OWN_HISTORY_FIELD) return 0;
    if (o->kind == OWN_MATRIX) return ids_find(&b->old_mats, first) != CLI_NONE;
    if (o->kind == OWN_ROW_FIELD || o->kind == OWN_COL_FIELD) return ids_find(&b->old_mats, first) != CLI_NONE;
    x = find_axis(b, first, strlen(first));
    if (x == b->n_axes || !b->axes[x].is_old) return 0;
    if (o->kind == OWN_FIELD) return ids_find(&b->axes[x].fields.names, o->name[1]) != CLI_NONE;
    if (o->kind == OWN_AXIS) return 1;
    for (i = 0; i < (o->kind == OWN_TREE ? b->n_old_trees : b->n_old_hiers); i++) {
        const on_axis *t = o->kind == OWN_TREE ? &b->old_trees[i] : &b->old_hiers[i];
        if (t->axis == x && strcmp(t->name, o->name[1]) == 0) return 1;
    }
    return 0;
}

static void add_new_axes(builder *b, moxi_writer *w)
{
    size_t i;
    for (i = 0; i < b->n_axes; i++) {
        const axis *x = &b->axes[i];
        uint32_t ids;
        if (x->is_old) continue;
        if (moxi_add_strings(w, x->ids.id, NULL, x->ids.n, &ids) != MOXI_OK || moxi_add_axis(w, x->name, strlen(x->name), x->is_feature, ids, NULL) != MOXI_OK)
            die("cannot build the file: %s", moxi_writer_errmsg(w));
    }
}

/* The fields of the file that have become refs. */
static void link_fields(moxi_writer *m, const fieldset *f)
{
    size_t k;
    for (k = 0; k < f->n_old; k++)
        if (f->old[k].is_linked && moxi_link_field(m, f->number[k], (uint32_t)f->old[k].to) != MOXI_OK) die("%s", moxi_writer_errmsg(m));
}

/* Puts what the file has into the new one, with the new axes, and into its history what is added
 * to it. This goes through a dataset in memory, where a field can still become a ref. An attribute
 * that is given anew takes the place of the one that the file has. */
static void carry_over(builder *b, const char *path)
{
    strbuf what = {NULL, 0, 0};
    moxi_step step;
    moxi_writer *m = NULL;
    moxi_file *d = NULL;
    moxi_change change;
    moxi_object *drop = (moxi_object *)cli_alloc(b->n_attrs, sizeof *drop);
    int64_t us = (int64_t)time(NULL) * 1000000;
    size_t i;
    put_parameters(b, &what);
    if (b->written != NULL) parse_datetime(b->written, 1, &us);
    memset(&step, 0, sizeof step);
    step.time = &us;
    step.tool = "moxi-cli";
    step.version = CLI_VERSION;
    step.action = "add";
    step.parameters = what.p;
    step.citations = b->citations;
    step.n_citations = (uint32_t)b->n_citations;
    step.inputs = b->inputs;
    step.n_inputs = (uint32_t)b->n_inputs;
    step.environment = b->environment;
    step.duration = b->duration;
    if (moxi_writer_open_dataset(NULL, &m) != MOXI_OK) die("out of memory");
    if (moxi_add_file(m, path, &step) != MOXI_OK) die("cannot build the file: %s", moxi_writer_errmsg(m));
    add_new_axes(b, m);
    for (i = 0; i < b->n_axes; i++) {
        link_fields(m, &b->axes[i].fields);
        if (b->axes[i].becomes_feature && moxi_set_feature_axis(m, (uint32_t)i) != MOXI_OK) die("cannot build the file: %s", moxi_writer_errmsg(m));
    }
    for (i = 0; i < b->old_mats.n; i++) {
        link_fields(m, &b->old_mat[i].fields[0]);
        link_fields(m, &b->old_mat[i].fields[1]);
    }
    if (moxi_writer_finish_dataset(m, &d) != MOXI_OK) die("cannot build the file: %s", moxi_writer_errmsg(m));
    moxi_writer_close(m);
    memset(&change, 0, sizeof change);
    for (i = 0; i < b->n_attrs; i++) {
        uint8_t type;
        uint32_t no;
        if (!owner_is_old(b, &b->attrs[i].own)) continue;
        find_owner(b, &b->attrs[i].own, b->attrs[i].path, b->attrs[i].line, &type, &no);
        no = moxi_find_attr(d, type, no, b->attrs[i].key, strlen(b->attrs[i].key));
        if (no == MOXI_NONE) continue;
        drop[change.n_drop].kind = MOXI_ATTRIBUTE;
        drop[change.n_drop++].number = no;
    }
    change.drop = drop;
    W(b, moxi_add_dataset(b->w, d, &change));
    moxi_close(d);
    free(drop);
    free(what.p);
}

void build_file(builder *b, const char *path)
{
    const int to_stdout = strcmp(path, "-") == 0;
    strbuf bytes = {NULL, 0, 0};
    size_t i;
    int k;

    if (!b->adding && b->want_step) add_own_step(b);
    apply_history(b);
    if (b->strict) check_strict(b);

    if (b->adding) carry_over(b, path);
    else {
        open_out(b, path, &bytes);
        if (!to_stdout && is_input(path)) die("%s: another program has made this file in the meantime", path);
        add_new_axes(b, b->w);
    }
    for (i = 0; i < b->n_mats; i++) write_matrix(b, &b->mats[i]);
    for (i = 0; i < b->n_axes; i++) write_fields(b, &b->axes[i].fields, MOXI_OWNER_AXIS, (uint32_t)i, b->axes[i].ids.n, NULL);
    for (i = 0; i < b->n_mats; i++)
        for (k = 0; k < 2; k++) {
            side *s = &b->mats[i].side[k];
            write_fields(b, &s->fields, k == 0 ? MOXI_OWNER_MATRIX_ROWS : MOXI_OWNER_MATRIX_COLS, (uint32_t)(i + b->old_mats.n), s->n, s->final);
        }
    write_fields(b, &b->history, MOXI_OWNER_HISTORY, 0, b->n_steps, NULL);
    write_hierarchies(b);
    for (i = 0; i < b->n_trees; i++) write_tree(b, &b->trees[i]);
    write_attrs(b);
    W(b, moxi_writer_finish(b->w));
    unfinished = NULL;
    moxi_writer_close(b->w);
    if (to_stdout) write_stdout(&bytes);
    free(bytes.p);

    for (i = 0; i < b->n_mats; i++) {
        const matrix *m = &b->mats[i];
        if (!m->as_is && m->type == 0 && !m->integers && m->any_real && !m->any_fraction)
            warn("%s: the matrix `%s` has only whole numbers, but some have a decimal point, so it is stored as float64; `--store integer` "
                 "stores integers", m->path, show(m->name));
    }
}

/* ---- arguments ------------------------------------------------------------------- */

void put_argument(strbuf *to, const char *s)
{
    const char *p;
    for (p = s; *p != '\0' && ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || strchr("_-./:,=+@%", *p) != NULL || (unsigned char)*p >= 0x80); p++) {}
    if (*p == '\0' && *s != '\0') {
        put_word(to, s);
        return;
    }
    buf_char(to, '\'');
    for (p = s; *p != '\0'; p++) {
        if (*p == '\'') put_word(to, "'\\''");
        else buf_char(to, *p);
    }
    buf_char(to, '\'');
}
