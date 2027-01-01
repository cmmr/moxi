/*
 * build.c - puts a dataset together from tables and trees, and writes it.
 *
 * How the inputs of `moxi create` are put together:
 *   - An axis holds every identifier that a table or a metadata file names,
 *     in order of first appearance: files given with --axis come first, then
 *     the tables, in the order given, then the metadata. With --strict, all
 *     files must name the same identifiers.
 *   - The rows and columns of a matrix follow the order of its axes. A
 *     matrix that lacks some entries has a row map or a column map; an entry
 *     that it lacks has no data there, which is not the same as zeros.
 *   - The cells of a matrix are numbers. An empty cell, NA and NaN are
 *     missing; with --keep-nan, NaN is a value. The matrix holds integers when
 *     all cells are written as such, and floating-point numbers when one has a
 *     decimal point or an exponent, unless --store says otherwise.
 *   - A column of metadata has the type that --type or a line `#moxi:types`
 *     gives it (values.c lists the types), or the one that fits its values. In
 *     a `#q2:types` line, categorical means string and numeric number. An
 *     empty cell and NA are missing. In a column of text, a quoted "" or "NA"
 *     is an ordinary value.
 *   - The structural keys say which columns hold subjects and times; keys.c
 *     turns the first into references.
 *   - `moxi add` leaves the columns that the file has as they are, but for those of text
 *     or enums that become references: by --type field/AXIS/COLUMN=ref(AXIS), or as the
 *     subjects when their table is added (keys.c).
 * A folder that `moxi export --all` wrote is read as it stands: the files of
 * the axes name all identifiers, and rows and columns keep their order.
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
}

char *keep(builder *b, const char *s, size_t n) { return arena_put(&b->mem, s, n); }

/* ---- objects ------------------------------------------------------------- */

static int is_name(const char *name, const char *s, size_t len) { return strlen(name) == len && memcmp(name, s, len) == 0; }

size_t find_axis(const builder *b, const char *name, size_t len)
{
    size_t i;
    for (i = 0; i < b->n_axes && !is_name(b->axes[i].name, name, len); i++) {}
    return i;
}

size_t add_axis(builder *b, const char *name, int is_feature)
{
    size_t i = find_axis(b, name, strlen(name));
    if (i < b->n_axes) return i;
    GROW(b->axes, b->cap_axes, b->n_axes + 1);
    memset(&b->axes[i], 0, sizeof b->axes[i]);
    b->axes[i].name = KEEP(b, name);
    b->axes[i].is_feature = is_feature;
    return b->n_axes++;
}

size_t find_matrix(const builder *b, const char *name, size_t len)
{
    size_t i;
    for (i = 0; i < b->n_mats && !is_name(b->mats[i].name, name, len); i++) {}
    return i;
}

matrix *add_matrix(builder *b, const char *name, const char *path, size_t row_axis, size_t col_axis)
{
    matrix *m;
    GROW(b->mats, b->cap_mats, b->n_mats + 1);
    m = &b->mats[b->n_mats++];
    memset(m, 0, sizeof *m);
    m->name = KEEP(b, name);
    m->path = KEEP(b, path);
    m->side[0].axis = row_axis;
    m->side[1].axis = col_axis;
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

size_t new_source(builder *b, const char *path, size_t axis_no)
{
    source *s;
    GROW(b->sources, b->cap_sources, b->n_sources + 1);
    s = &b->sources[b->n_sources];
    memset(s, 0, sizeof *s);
    s->path = KEEP(b, path);
    s->axis = axis_no;
    return b->n_sources++;
}

uint32_t name_entry(builder *b, size_t source_no, const char *id, uint64_t line, int is_new)
{
    source *s = &b->sources[source_no];
    axis *x = &b->axes[s->axis];
    uint32_t e;
    size_t old = s->cap;
    if (id[0] == '\0') die_at(s->path, line, "an identifier is empty");
    if ((!is_new || x->is_old) && ids_find(&x->ids, id) == CLI_NONE) die_at(s->path, line, "'%s' is not on the axis '%s'", show(id), show(x->name));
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

static void check_strict(const builder *b)
{
    size_t i, k;
    for (i = 0; i < b->n_sources; i++) {
        const source *s = &b->sources[i];
        const axis *x = &b->axes[s->axis];
        if (s->count == x->ids.n) continue;
        for (k = 0; k < s->cap && s->seen[k]; k++) {}
        die("%s: lacks %lu of the %lu identifiers of the axis '%s', the first is '%s' (--strict)", s->path,
            (unsigned long)(x->ids.n - s->count), (unsigned long)x->ids.n, show(x->name), show(x->ids.id[k]));
    }
}

/* ---- lineages ------------------------------------------------------------ */

static void add_lineage(axis *x, uint32_t entry, const char *text, const char *path, uint64_t line)
{
    size_t old = x->cap_lin;
    lineage *l;
    text += strspn(text, " \t");
    if (is_na(text)) return;
    if (strncmp(text, "['", 2) == 0 || strncmp(text, "[u'", 3) == 0)
        die_at(path, line, "the lineage is a Python list; use `biom convert --tsv-metadata-formatter sc_separated`");
    if (entry >= x->cap_lin) {
        GROW(x->lin, x->cap_lin, (size_t)entry + 1);
        memset(x->lin + old, 0, (x->cap_lin - old) * sizeof *x->lin);
    }
    l = &x->lin[entry];
    if (l->text != NULL) {
        if (strcmp(l->text, text) != 0)
            die_at(path, line, "'%s' has another lineage here than in %s, line %" PRIu64, show(x->ids.id[entry]), l->path, l->line);
        return;
    }
    l->text = arena_put(&x->mem, text, strlen(text));
    l->path = path;
    l->line = line;
    if (!x->any_lineage) x->lineage_path = path;
    x->any_lineage = 1;
}

/* Takes the columns of whole lineages out of the metadata of an axis. A
 * column with a type of its own is an ordinary one. */
static void take_lineages(axis *x)
{
    fieldset *f = &x->fields;
    const char *done = NULL; /* one per file */
    size_t i, r, kept = 0;
    for (i = 0; i < f->n; i++) {
        column *c = &f->cols[i];
        if (c->path == done || c->declared || !is_lineage_name(c->name)) {
            f->cols[kept++] = *c;
            continue;
        }
        done = c->path;
        for (r = 0; r < c->n; r++)
            if (c->cells[r].text != NULL) add_lineage(x, c->entry[r], c->cells[r].text, c->path, c->cells[r].line);
        free(c->cells);
    }
    f->n = kept;
}

/* ---- tables of numbers --------------------------------------------------- */

void add_cell(matrix *m, uint32_t row, uint32_t col, uint8_t tag, uint64_t bits)
{
    size_t n = m->n++;
    GROW(m->row, m->cap_row, m->n);
    GROW(m->col, m->cap_col, m->n);
    GROW(m->bits, m->cap_bits, m->n);
    GROW(m->tag, m->cap_tag, m->n);
    m->row[n] = m->flip ? col : row;
    m->col[n] = m->flip ? row : col;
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
            die_at(t->path, t->line, "'%s' is not a number (column '%s'); for a matrix of true and false use --store %s=bool", show(s),
                   show(name), show(m->name));
        *tag = V_WHOLE;
        *bits = 1;
        return is_true(s);
    }
    kind = parse_number(s, &v);
    if (kind == NUM_NOT) die_at(t->path, t->line, "'%s' is not a number (column '%s')", show(s), show(name));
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

void read_matrix(builder *b, matrix *m)
{
    table t;
    size_t n_cols, j, rows, cols;
    side *row_side = &m->side[m->flip ? 1 : 0], *col_side = &m->side[m->flip ? 0 : 1];
    int with_lineage, is_new = !b->from_folder;

    if (is_new && is_json(m->path)) {
        read_biom(b, m);
        return;
    }
    table_open(&t, m->path, b->sep, b->quotes);
    if (t.n_names == 0 && !b->from_folder) die_at(t.path, t.line, "the header has one cell; is the separator right?");
    n_cols = t.n_names;
    with_lineage = m->flip && n_cols > 0 && !b->from_folder && is_lineage_name(t.names[n_cols - 1]);
    if (with_lineage) n_cols--;
    if (!b->from_folder && (n_cols == 0 || !t.have_row)) die("%s: the table has no numbers", t.path);
    /* the sources may move when one is added, so they go by number */
    cols = new_source(b, t.path, col_side->axis);
    rows = new_source(b, t.path, row_side->axis);
    m->path = b->sources[rows].path;
    GROW(col_side->entry, col_side->cap, n_cols);
    for (j = 0; j < n_cols; j++) col_side->entry[j] = name_entry(b, cols, t.names[j], 1, is_new);
    col_side->n = n_cols;
    while (table_next(&t)) {
        uint32_t entry = name_entry(b, rows, CELL(&t, 0), t.line, is_new), row = (uint32_t)row_side->n;
        GROW(row_side->entry, row_side->cap, row_side->n + 1);
        row_side->entry[row_side->n++] = entry;
        if (t.n_cells < n_cols + 1)
            die_at(t.path, t.line, "the row has %lu cells, but the header has %lu", (unsigned long)t.n_cells, (unsigned long)t.n_names + 1);
        for (j = 0; j < n_cols; j++) {
            uint8_t tag;
            uint64_t bits;
            if (read_cell(b, m, &t, j, &tag, &bits)) add_cell(m, row, (uint32_t)j, tag, bits);
        }
        if (with_lineage && t.n_cells > n_cols + 1)
            add_lineage(&b->axes[row_side->axis], entry, CELL(&t, n_cols + 1), m->path, t.line);
    }
    table_close(&t);
}

/* ---- metadata tables ----------------------------------------------------- */

/* What the rows of a table of metadata stand for. */
typedef struct target {
    size_t source; /* for identifiers of an axis */
    int is_new;    /* they may be new */
    const matrix *m;
    int which;        /* the side of the matrix */
    uint32_t *number; /* and for each axis entry, the row or column of it */
    int is_history;
} target;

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

static size_t read_fields(builder *b, const char *path, fieldset *f, target *g)
{
    table t;
    column *c;
    size_t j, n = 0, first = f->n, cap_entry = 0, *cap;
    uint32_t *entry = NULL;

    table_open(&t, path, b->sep, b->quotes);
    path = KEEP(b, t.path);
    GROW(f->cols, f->cap, first + t.n_names);
    cap = (size_t *)cli_alloc(t.n_names, sizeof *cap);
    c = f->cols + first;
    for (j = 0; j < t.n_names; j++) {
        memset(&c[j], 0, sizeof c[j]);
        c[j].name = KEEP(b, t.names[j]);
        c[j].path = path;
    }
    if (g->is_history) {
        const moxi_key *k = moxi_key_info(MOXI_OWNER_HISTORY, t.label, strlen(t.label));
        if (k != NULL) die_at(path, 1, "the first column of a history must number the steps, and here it is '%s'", k->key);
    }
    while (table_next(&t)) {
        const char *id = CELL(&t, 0);
        if (!t.quoted[0] && id[0] == '#') {
            /* a comment, or the types of the columns */
            if (same_nocase(id, TYPES_ROW) || same_nocase(id, Q2_TYPES_ROW)) read_types(&t, c, path);
            continue;
        }
        GROW(entry, cap_entry, n + 1);
        if (g->is_history) {
            if (id[0] == '\0') die_at(path, t.line, "the step has no number");
            entry[n] = (uint32_t)n;
        } else {
            entry[n] = name_entry(b, g->source, id, t.line, g->is_new);
            if (g->m != NULL) {
                if (g->number[entry[n]] == CLI_NONE)
                    die_at(path, t.line, "'%s' is not a %s of the matrix '%s'", show(id), g->which == 0 ? "row" : "column", show(g->m->name));
                entry[n] = g->number[entry[n]];
            }
        }
        for (j = 0; j < t.n_names; j++) {
            cell *k;
            const char *s = j + 1 < t.n_cells ? CELL(&t, j + 1) : NULL;
            GROW(c[j].cells, cap[j], n + 1);
            k = &c[j].cells[n];
            k->text = s != NULL ? KEEP(b, s) : NULL;
            k->quoted = s != NULL && t.quoted[j + 1];
            k->line = t.line;
        }
        n++;
    }
    for (j = 0; j < t.n_names; j++) {
        c[j].n = n;
        c[j].entry = entry;
    }
    f->n = first + t.n_names;
    free(cap);
    table_close(&t);
    return n;
}

void read_axis_fields(builder *b, const char *path, size_t axis_no)
{
    target g;
    memset(&g, 0, sizeof g);
    g.source = new_source(b, strcmp(path, "-") == 0 ? "standard input" : path, axis_no);
    g.is_new = 1;
    read_fields(b, path, &b->axes[axis_no].fields, &g);
}

void read_side_fields(builder *b, const char *path, matrix *m, int which)
{
    side *s = &m->side[which];
    size_t n = b->axes[s->axis].ids.n, i, before = b->n_sources;
    target g;
    memset(&g, 0, sizeof g);
    g.source = new_source(b, strcmp(path, "-") == 0 ? "standard input" : path, s->axis);
    g.m = m;
    g.which = which;
    g.number = (uint32_t *)cli_alloc(n, sizeof *g.number);
    for (i = 0; i < n; i++) g.number[i] = CLI_NONE;
    for (i = 0; i < s->n; i++) g.number[s->entry[i]] = (uint32_t)i;
    read_fields(b, path, &s->fields, &g);
    free(g.number);
    free(b->sources[before].seen); /* --strict is not about this file */
    b->n_sources = before;
}

void read_history(builder *b, const char *path)
{
    target g;
    memset(&g, 0, sizeof g);
    g.is_history = 1;
    if (b->history.n > 0) die_usage(b->command, "the history is given twice");
    b->n_steps = read_fields(b, path, &b->history, &g);
}

/* ---- types of columns ----------------------------------------------------- */

/* --type for a column that the file which is added to has: text or an enum becomes a ref. Returns
 * the number of columns that the request can be about. */
static size_t apply_old_type(builder *b, const type_request *q)
{
    const int any = q->own.kind == OWN_FILE;
    size_t i, n = 0, at = 0, no = 0, to;
    if (!any && q->own.kind != OWN_FIELD) return 0;
    for (i = 0; i < b->n_axes; i++) {
        const uint32_t k = ids_find(&b->axes[i].fields.names, q->column);
        if (k == CLI_NONE || (!any && strcmp(b->axes[i].name, q->own.name[0]) != 0)) continue;
        at = i;
        no = k;
        n++;
    }
    if (n != 1) return n;
    if (q->type.kind != T_REF)
        die_usage(b->command, "--type: the file has the column '%s' of '%s' already, and the only type that it can still get is ref(AXIS)", show(q->column),
                  show(b->axes[at].name));
    if (b->axes[at].old[no].kind == OLD_REF)
        die_usage(b->command, "--type: the column '%s' of '%s' refers to the axis '%s' already", show(q->column), show(b->axes[at].name),
                  show(b->axes[b->axes[at].old[no].to].name));
    to = find_axis(b, q->type.name, strlen(q->type.name));
    if (to == b->n_axes) die_usage(b->command, "--type: ref(%s) names an axis that does not exist", show(q->type.name));
    link_old(b, at, no, to);
    return n;
}

/* Gives a type to the columns of one owner that a request is about. */
static size_t apply_type(fieldset *f, const type_request *q)
{
    size_t i, n = 0;
    for (i = 0; i < f->n; i++) {
        if (strcmp(f->cols[i].name, q->column) != 0) continue;
        f->cols[i].type = q->type;
        f->cols[i].declared = q->type.kind != T_AUTO;
        n++;
    }
    return n;
}

static void apply_types(builder *b)
{
    size_t i, k, n;
    for (i = 0; i < b->n_types; i++) {
        type_request *q = &b->types[i];
        const char *of = q->own.name[0];
        int kind = q->own.kind, any = kind == OWN_FILE;
        n = 0;
        for (k = 0; k < b->n_axes; k++)
            if (any || (kind == OWN_FIELD && strcmp(b->axes[k].name, of) == 0)) n += apply_type(&b->axes[k].fields, q);
        for (k = 0; k < b->n_mats; k++) {
            int mine = !any && strcmp(b->mats[k].name, of) == 0;
            if (any || (kind == OWN_ROW_FIELD && mine)) n += apply_type(&b->mats[k].side[0].fields, q);
            if (any || (kind == OWN_COL_FIELD && mine)) n += apply_type(&b->mats[k].side[1].fields, q);
        }
        if (any || kind == OWN_HISTORY_FIELD) n += apply_type(&b->history, q);
        if (n == 0) n = apply_old_type(b, q);
        if (n == 0) die_usage(b->command, "--type: no table has the column '%s'", show(q->column));
        if (n > 1 && any)
            die_usage(b->command, "--type: several tables have a column '%s'; say which, as in field/%s/%s=...", show(q->column),
                      show(b->axes[0].name), show(q->column));
    }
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

/* The fields of an axis, and its taxonomy: the levels that lineages give, or
 * the columns named with --taxonomy. */
static void write_axis_fields(builder *b, uint32_t axis_no)
{
    axis *x = &b->axes[axis_no];
    fieldset *f = &x->fields;
    size_t i, k, n = x->ids.n, n_levels = 0, cap_levels = 0;
    const char **level = NULL;
    uint32_t *levels, a;

    if (x->levels != NULL) {
        char *s = KEEP(b, x->levels);
        while (s != NULL) {
            char *comma = strchr(s, ',');
            if (comma != NULL) *comma = '\0';
            for (i = 0; i < f->n && strcmp(f->cols[i].name, s) != 0; i++) {}
            if (i == f->n) die("--taxonomy: the metadata of '%s' has no column '%s'", show(x->name), show(s));
            if (f->cols[i].is_taxon) die("--taxonomy names the column '%s' twice", show(s));
            f->cols[i].is_taxon = f->cols[i].is_level = 1;
            GROW(level, cap_levels, n_levels + 1);
            level[n_levels++] = s;
            s = comma != NULL ? comma + 1 : NULL;
        }
        if (x->any_lineage) warn("the lineages in %s are left out, because --taxonomy names columns", x->lineage_path);
    } else if (x->any_lineage) {
        const char **text = (const char **)cli_alloc(n, sizeof *text);
        lineages l;
        for (i = 0; i < n && i < x->cap_lin; i++) text[i] = x->lin[i].text;
        split_lineages(&l, text, n, x->ranks);
        free(text);
        for (i = 0; x->is_old && i < l.n_levels; i++)
            if (ids_find(&f->names, l.names[i]) != CLI_NONE) {
                warn("the lineages in %s are left out, because '%s' has the column '%s' already", x->lineage_path, show(x->name), show(l.names[i]));
                l.n_levels = 0;
            }
        for (i = 0; i < l.n_levels; i++) {
            if (ids_find(&f->names, l.names[i]) != CLI_NONE)
                die("two levels of the taxonomy of '%s' are called '%s'", show(x->name), show(l.names[i]));
            W(b, moxi_add_strings(b->w, l.values + i * n, NULL, n, &a));
            GROW(level, cap_levels, n_levels + 1);
            level[n_levels++] = KEEP(b, l.names[i]);
            add_field(b, f, MOXI_OWNER_AXIS, axis_no, l.names[i], a, MOXI_NONE);
        }
        lineages_free(&l);
    } else if (x->ranks != NULL) {
        die("--ranks: no file has lineages for the axis '%s'", show(x->name));
    }
    for (i = 0; i < b->n_hiers; i++)
        for (k = 0; k < f->n; k++) {
            size_t l;
            if (b->hiers[i].axis != axis_no) break;
            for (l = 0; l < b->hiers[i].n; l++) {
                const char *confidence = b->hiers[i].confidence[l];
                if (strcmp(b->hiers[i].level[l], f->cols[k].name) == 0) f->cols[k].is_level = 1;
                if (confidence != NULL && strcmp(confidence, f->cols[k].name) == 0 && f->cols[k].type.kind == T_AUTO)
                    f->cols[k].type.kind = T_NUMBER;
            }
        }
    write_fields(b, f, MOXI_OWNER_AXIS, axis_no, n, NULL);
    if (n_levels > 0) {
        levels = (uint32_t *)cli_alloc(n_levels, sizeof *levels);
        for (i = 0; i < n_levels; i++) levels[i] = f->number[ids_find(&f->names, level[i])];
        W(b, moxi_add_hierarchy(b->w, "taxonomy", 8, axis_no, levels, NULL, (uint32_t)n_levels, NULL));
        free(levels);
        x->levels = "taxonomy"; /* it exists; find_owner looks at this */
    }
    free((void *)level);
}

static uint32_t need_field(const axis *x, const char *hier, const char *name)
{
    uint32_t i = ids_find(&x->fields.names, name);
    if (i == CLI_NONE) die("the hierarchy '%s' names the column '%s', which the metadata of '%s' lacks", show(hier), show(name), show(x->name));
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

/* Reads a tree and matches its tips to the axis. */
static void open_tree(builder *b, tree *r)
{
    const axis *x = &b->axes[r->axis];
    uint8_t *seen = (uint8_t *)cli_alloc(x->ids.n, 1);
    strbuf work = {NULL, 0, 0};
    size_t i, unknown = 0, found = 0, first = 0;
    int blanks = 0;
    tree_text *t = &r->t;
    read_tree(t, r->path, b->node_labels, b->sep, b->quotes);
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
        (b->prune ? warn : die)("%s: the tip '%s' is not on the axis '%s', which has names with blanks; --underscores-as-blanks lets underscores in the tree "
            "stand for them",
            r->path, show(t->tip_name[first]), show(x->name));
    if (found == 0 && t->n_tips > 0)
        die("%s: no tip of the tree is on the axis '%s'; the first tip is '%s'", r->path, show(x->name), show(t->tip_name[0]));
    if (unknown > 0 && !b->prune)
        die("%s: %lu of the %lu tips are not on the axis '%s', the first is '%s'%s", r->path, (unsigned long)unknown,
            (unsigned long)t->n_tips, show(x->name), show(t->tip_name[first]), b->from_folder ? "" : "; --prune-trees drops them");
    if (b->strict && found < x->ids.n) {
        for (i = 0; seen[i]; i++) {}
        die("%s: lacks %lu of the %lu identifiers of the axis '%s', the first is '%s' (--strict)", r->path,
            (unsigned long)(x->ids.n - found), (unsigned long)x->ids.n, show(x->name), show(x->ids.id[i]));
    }
    free(seen);
    free(work.p);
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
        if (x == b->n_axes) bad_input(path, line, "there is no axis '%s'", show(first));
        *no = (uint32_t)x;
        if (o->kind == OWN_FIELD) f = &b->axes[x].fields;
    } else if (o->kind == OWN_HISTORY_FIELD) {
        f = &b->history;
        second = first;
    } else {
        x = find_matrix(b, first, strlen(first));
        if (x == b->n_mats) bad_input(path, line, "there is no %smatrix '%s'", b->adding ? "new " : "", show(first));
        *no = (uint32_t)(x + b->old_mats.n);
        if (o->kind != OWN_MATRIX) f = &b->mats[x].side[o->kind == OWN_ROW_FIELD ? 0 : 1].fields;
    }
    if (f != NULL) {
        uint32_t k = ids_find(&f->names, second);
        if (k == CLI_NONE) bad_input(path, line, "there is no field '%s'", show(second));
        *no = f->number[k];
    } else if (o->kind == OWN_TREE) {
        for (i = 0; i < b->n_trees && (b->trees[i].axis != x || strcmp(b->trees[i].name, second) != 0); i++) {}
        if (i == b->n_trees) bad_input(path, line, "there is no tree '%s' over the axis '%s'", show(second), show(first));
        *no = (uint32_t)i + b->n_old_trees;
    } else if (o->kind == OWN_HIERARCHY) {
        /* the taxonomies come first, in the order of the axes */
        uint32_t k = 0, found = CLI_NONE;
        for (i = 0; i < b->n_axes; i++) {
            if (b->axes[i].levels == NULL) continue;
            if (i == x && strcmp(second, "taxonomy") == 0) found = k;
            k++;
        }
        for (i = 0; i < b->n_hiers; i++, k++)
            if (b->hiers[i].axis == x && strcmp(b->hiers[i].name, second) == 0) found = k;
        if (found == CLI_NONE) bad_input(path, line, "there is no hierarchy '%s' over the axis '%s'", show(second), show(first));
        *no = found + b->n_old_hiers;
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

/* The structural keys of the file and its axes, which say what new columns are. */
static void old_key(builder *b, moxi_file *f, const moxi_attr *t)
{
    static const char *const keys[3] = {"subject_key", "time_key", "batch_key"};
    attribute *a;
    values v;
    int k;
    for (k = 0; k < 3 && (t->key.len != strlen(keys[k]) || memcmp(t->key.ptr, keys[k], t->key.len) != 0); k++) {}
    if (k == 3 || (t->owner_type != MOXI_OWNER_FILE && t->owner_type != MOXI_OWNER_AXIS)) return;
    values_open(f, t->array, &v);
    if (v.a.type == MOXI_STRING && v.a.length == 1 && (MOXI_IS_VALID(&v.a, 0) || t->owner_type == MOXI_OWNER_AXIS)) {
        GROW(b->attrs, b->cap_attrs, b->n_attrs + 1);
        a = &b->attrs[b->n_attrs++];
        memset(a, 0, sizeof *a);
        a->own.kind = t->owner_type == MOXI_OWNER_AXIS ? OWN_AXIS : OWN_FILE;
        if (a->own.kind == OWN_AXIS) a->own.name[0] = b->axes[t->owner].name;
        a->key = keys[k];
        a->scalar = a->is_old = 1;
        GROW(a->value, a->cap, 1);
        a->value[0].text = NULL; /* missing: the axis has no such key */
        if (MOXI_IS_VALID(&v.a, 0)) {
            const moxi_str s = values_str(&v, 0);
            a->value[0].text = keep(b, s.ptr, s.len);
        }
        a->n = 1;
        a->line = IN_ARGS;
    }
    values_close(f, &v);
}

void open_old(builder *b, const char *path)
{
    moxi_file *f;
    moxi_info n;
    uint32_t i, k;
    if (strcmp(path, "-") == 0) die_usage(b->command, "standard input cannot be added to; name a file");
    f = open_moxi(path); /* so that a mistake in the name leaves nothing behind */
    moxi_close(f);
    b->adding = 1;
    b->old_path = path;
    open_out(b, path, NULL);
    f = open_moxi(path);
    moxi_get_info(f, &n);
    b->n_axes = 0;
    for (i = 0; i < n.n_axes; i++) {
        moxi_axis x;
        values ids;
        uint32_t first, count;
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
        moxi_fields_of(f, MOXI_OWNER_AXIS, i, &first, &count);
        for (k = 0; k < count; k++) {
            fieldset *to = &b->axes[no].fields;
            moxi_field rec;
            moxi_array_info a;
            old_field *o;
            moxi_get_field(f, first + k, &rec);
            moxi_get_array(f, rec.array, &a);
            GROW(b->axes[no].old, b->axes[no].cap_old, b->axes[no].n_old + 1);
            o = &b->axes[no].old[b->axes[no].n_old++];
            memset(o, 0, sizeof *o);
            o->kind = a.logical == MOXI_L_REF ? OLD_REF : a.logical == MOXI_L_ENUM || (a.type == MOXI_STRING && a.logical == MOXI_L_NONE) ? OLD_TEXT : OLD_OTHER;
            o->to = o->kind == OLD_REF ? a.logical_param : 0;
            GROW(to->number, to->cap_number, to->names.n + 1);
            to->number[to->names.n] = first + k;
            ids_add(&to->names, keep(b, rec.name.ptr, rec.name.len));
        }
    }
    for (i = 0; i < n.n_matrices; i++) {
        moxi_matrix x;
        moxi_get_matrix(f, i, &x);
        ids_add(&b->old_mats, keep(b, x.name.ptr, x.name.len));
    }
    for (i = 0; i < n.n_attrs; i++) {
        moxi_attr t;
        moxi_get_attr(f, i, &t);
        old_key(b, f, &t);
    }
    b->n_old_trees = n.n_trees;
    b->n_old_hiers = n.n_hierarchies;
    moxi_close(f);
}

static void put_word(strbuf *to, const char *s) { buf_put(to, s, strlen(s)); }

/* A name in the JSON of the step, or two with a dot between them. */
static void put_json(strbuf *to, const char *name, const char *second)
{
    const char *s = name;
    buf_char(to, '"');
    for (;;) {
        for (; *s != '\0'; s++) {
            if (*s == '"' || *s == '\\') buf_char(to, '\\');
            buf_char(to, (unsigned char)*s < 0x20 ? ' ' : *s);
        }
        if (second == NULL) break;
        buf_char(to, '.');
        s = second;
        second = NULL;
    }
    buf_char(to, '"');
}

/* The columns that the file has and that became refs, as "sample.subject":"subject"; or those that
 * `subject_key` names now and that stay text, as "sample.subject". */
static void put_old_fields(const builder *b, strbuf *what, int linked)
{
    size_t i, k, n = 0;
    for (i = 0; i < b->n_axes; i++)
        for (k = 0; k < b->axes[i].n_old; k++) {
            const old_field *o = &b->axes[i].old[k];
            if (linked ? !o->is_linked : !o->not_linked) continue;
            put_word(what, n++ > 0 ? "," : linked ? ",\"linked\":{" : ",\"not_linked\":[");
            put_json(what, b->axes[i].name, b->axes[i].fields.names.id[k]);
            if (!linked) continue;
            buf_char(what, ':');
            put_json(what, b->axes[o->to].name, NULL);
        }
    if (n > 0) buf_char(what, linked ? '}' : ']');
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

/* Puts what the file has into the new one, with the new axes, and into its history what is added
 * to it. This goes through a dataset in memory, where a field can still become a ref. */
static void carry_over(builder *b, const char *path)
{
    strbuf what = {NULL, 0, 0};
    moxi_step step;
    moxi_writer *m = NULL;
    moxi_file *d = NULL;
    moxi_change change;
    moxi_object old_default;
    const char *new_default = NULL;
    int64_t us = (int64_t)time(NULL) * 1000000;
    size_t i, k, n = 0;
    int kind;
    put_word(&what, "{\"added\":[");
    for (kind = 0; kind < 3; kind++)
        for (i = 0; i < (kind == 0 ? b->n_axes : kind == 1 ? b->n_mats : b->n_trees); i++) {
            if (kind == 0 && b->axes[i].is_old) continue;
            if (n++ > 0) buf_char(&what, ',');
            put_json(&what, kind == 0 ? b->axes[i].name : kind == 1 ? b->mats[i].name : b->trees[i].name, NULL);
        }
    buf_char(&what, ']');
    put_old_fields(b, &what, 1);
    put_old_fields(b, &what, 0);
    for (i = 0; i < b->n_attrs; i++)
        if (b->attrs[i].own.kind == OWN_FILE && strcmp(b->attrs[i].key, "default") == 0 && b->attrs[i].n == 1) new_default = b->attrs[i].value[0].text;
    if (new_default != NULL) {
        put_word(&what, ",\"default\":");
        put_json(&what, new_default, NULL);
    }
    buf_char(&what, '}');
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
    for (i = 0; i < b->n_axes; i++)
        for (k = 0; k < b->axes[i].n_old; k++)
            if (b->axes[i].old[k].is_linked && moxi_link_field(m, b->axes[i].fields.number[k], (uint32_t)b->axes[i].old[k].to) != MOXI_OK) die("%s", moxi_writer_errmsg(m));
    if (moxi_writer_finish_dataset(m, &d) != MOXI_OK) die("cannot build the file: %s", moxi_writer_errmsg(m));
    moxi_writer_close(m);
    memset(&change, 0, sizeof change);
    old_default.kind = MOXI_ATTRIBUTE;
    old_default.number = moxi_find_attr(d, MOXI_OWNER_FILE, 0, "default", 7);
    change.drop = &old_default;
    change.n_drop = new_default != NULL && old_default.number != MOXI_NONE;
    W(b, moxi_add_dataset(b->w, d, &change));
    moxi_close(d);
    free(what.p);
}

void build_file(builder *b, const char *path)
{
    const int to_stdout = strcmp(path, "-") == 0;
    strbuf bytes = {NULL, 0, 0};
    size_t i;
    int k;

    apply_types(b);
    apply_history(b);
    if (!b->from_folder) apply_keys(b);
    if (!b->from_folder)
        for (i = 1; i < b->n_axes; i++)
            if (b->axes[i].levels == NULL) take_lineages(&b->axes[i]);
    if (b->strict) check_strict(b);
    for (i = 0; i < b->n_trees; i++) open_tree(b, &b->trees[i]);

    if (b->adding) carry_over(b, path);
    else {
        open_out(b, path, &bytes);
        add_new_axes(b, b->w);
    }
    for (i = 0; i < b->n_mats; i++) write_matrix(b, &b->mats[i]);
    for (i = 0; i < b->n_axes; i++) write_axis_fields(b, (uint32_t)i);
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

    for (i = 0; i < b->n_mats && !b->from_folder; i++) {
        const matrix *m = &b->mats[i];
        if (m->type == 0 && !m->integers && m->any_real && !m->any_fraction)
            warn("%s: the matrix '%s' has only whole numbers, but some have a decimal point, so it is stored as float64; --store %s=integer "
                 "stores integers", m->path, show(m->name), show(m->name));
    }
}
