/*
 * create.c - `moxi create`: builds a moxi file from text.
 *
 * How the inputs are put together:
 *   - The sample axis holds every sample that a table or a metadata file
 *     names, in order of first appearance: the tables come first, in the
 *     order given, then the metadata. Feature axes are built the same way.
 *     With --strict, all files must name the same identifiers.
 *   - The rows and columns of a matrix follow the order of its axes. A
 *     matrix that lacks some entries has a row map or a column map; an entry
 *     that it lacks has no data there, which is not the same as zeros.
 *   - The cells of a matrix are numbers. An empty cell, NA and NaN are
 *     missing. The library picks the element type and the layout.
 *   - The type of a metadata column is the first of these that fits all of
 *     its values: bool (true/false), integer, number, date (YYYY-MM-DD),
 *     datetime (YYYY-MM-DDThh:mm:ssZ), string. Numbers with leading zeros
 *     are text. An empty cell and NA are missing. In a column of text, a
 *     quoted "" or "NA" is an ordinary value. A `#q2:types` line overrides
 *     this: `categorical` is string and `numeric` is number.
 *
 * All input is read and checked before the output file is touched.
 *
 * SPDX-License-Identifier: MIT
 */
#include "cli.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---- what is being built ------------------------------------------------- */

typedef struct cell {
    const char *text; /* NULL = the row lacks this cell */
    uint64_t line;
    int quoted;
} cell;

enum { TYPE_GUESS = 0, TYPE_TEXT, TYPE_NUMBER };

typedef struct column {
    const char *name, *path;
    cell *cells;     /* one per row of its file */
    uint32_t *entry; /* the axis entry of each row; shared by the columns of a file */
    size_t n;
    int type;
    int is_level; /* named with --taxonomy */
} column;

typedef struct lineage {
    const char *text, *path;
    uint64_t line;
} lineage;

typedef struct axis {
    const char *name;
    idset ids;
    column *cols;
    size_t n_cols, cap_cols;
    lineage *lin;
    size_t cap_lin;
    int any_lineage;
    const char *lineage_path;
    const char *levels, *ranks; /* --taxonomy and --ranks */
    arena mem;
} axis;

typedef struct matrix {
    const char *name, *path;
    size_t axis;
    int by_sample; /* samples are the rows of the table */
    uint32_t *sample, *feature;
    double *value; /* NaN = missing */
    size_t n, cap_sample, cap_feature, cap_value;
} matrix;

/* One file and the entries of an axis that it names. */
typedef struct source {
    const char *path;
    size_t axis;
    uint8_t *seen; /* one byte per entry */
    size_t cap, count;
} source;

typedef struct tree {
    const char *path, *name;
    size_t axis;
} tree;

typedef struct file_attr {
    const char *key;
    int scalar;
    const char **value;
    size_t n, cap;
} file_attr;

/* An option that names an axis, kept until the axes are known. */
typedef struct request {
    char kind; /* 'f' features, 'l' taxonomy levels, 'r' ranks, 't' tree */
    const char *text;
} request;

typedef struct builder {
    axis *axes;
    size_t n_axes, cap_axes;
    matrix *mats;
    size_t n_mats, cap_mats;
    source *sources;
    size_t n_sources, cap_sources;
    tree *trees;
    size_t n_trees, cap_trees;
    file_attr *attrs;
    size_t n_attrs, cap_attrs;
    arena mem;
    moxi_writer *w;
} builder;

#define W(b, expr)                                                                 \
    do {                                                                           \
        if ((expr) != MOXI_OK) die("cannot build the file: %s", moxi_writer_errmsg((b)->w)); \
    } while (0)

static char *keep(builder *b, const char *s, size_t n) { return arena_put(&b->mem, s, n); }

static size_t find_axis(const builder *b, const char *name, size_t len)
{
    size_t i;
    for (i = 0; i < b->n_axes; i++)
        if (strlen(b->axes[i].name) == len && memcmp(b->axes[i].name, name, len) == 0) return i;
    return b->n_axes;
}

static size_t add_axis(builder *b, const char *name)
{
    size_t i = find_axis(b, name, strlen(name));
    if (i < b->n_axes) return i;
    GROW(b->axes, b->cap_axes, b->n_axes + 1);
    memset(&b->axes[i], 0, sizeof b->axes[i]);
    b->axes[i].name = name;
    return b->n_axes++;
}

/* ---- identifiers --------------------------------------------------------- */

static size_t new_source(builder *b, const char *path, size_t axis_no)
{
    source *s;
    GROW(b->sources, b->cap_sources, b->n_sources + 1);
    s = &b->sources[b->n_sources];
    memset(s, 0, sizeof *s);
    s->path = keep(b, path, strlen(path));
    s->axis = axis_no;
    return b->n_sources++;
}

/* Adds an identifier that a file names, once per file. */
static uint32_t name_entry(builder *b, size_t source_no, const char *id, uint64_t line)
{
    source *s = &b->sources[source_no];
    uint32_t e;
    size_t old = s->cap;
    if (id[0] == '\0') die_at(s->path, line, "an identifier is empty");
    e = ids_add(&b->axes[s->axis].ids, id);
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
            (unsigned long)(x->ids.n - s->count), (unsigned long)x->ids.n, x->name, show(x->ids.id[k]));
    }
}

/* ---- lineages ------------------------------------------------------------ */

static void add_lineage(axis *x, uint32_t entry, const char *text, const char *path, uint64_t line)
{
    size_t old = x->cap_lin;
    lineage *l;
    text += strspn(text, " \t");
    if (text[0] == '\0' || strcmp(text, "NA") == 0) return;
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

/* ---- tables of numbers --------------------------------------------------- */

static void add_value(matrix *m, uint32_t sample, uint32_t feature, double v)
{
    GROW(m->sample, m->cap_sample, m->n + 1);
    GROW(m->feature, m->cap_feature, m->n + 1);
    GROW(m->value, m->cap_value, m->n + 1);
    m->sample[m->n] = sample;
    m->feature[m->n] = feature;
    m->value[m->n] = v;
    m->n++;
}

/* Can a double hold this integer literal exactly? */
static int exact_integer(const char *s, double v)
{
    char text[400];
    if (*s == '+' || *s == '-') s++;
    while (*s == '0' && s[1] != '\0') s++;
    if (strlen(s) <= 15) return 1;
    if (strlen(s) >= sizeof text) return 0;
    sprintf(text, "%.0f", fabs(v));
    return strcmp(text, s) == 0;
}

static void read_matrix(builder *b, matrix *m, int sep, int quotes)
{
    table t;
    size_t n_cols, j, rows, cols;
    uint32_t *col_entry;
    int with_lineage;

    table_open(&t, m->path, sep, quotes);
    if (t.n_names == 0) die_at(t.path, t.line, "the header has one cell; is the separator right?");
    n_cols = t.n_names;
    with_lineage = !m->by_sample && is_lineage_name(t.names[n_cols - 1]);
    if (with_lineage) n_cols--;
    if (n_cols == 0 || !t.have_row) die("%s: the table has no numbers", t.path);
    /* the sources may move when one is added, so they go by number */
    cols = new_source(b, t.path, m->by_sample ? m->axis : 0);
    rows = new_source(b, t.path, m->by_sample ? 0 : m->axis);
    m->path = b->sources[rows].path;
    col_entry = (uint32_t *)cli_alloc(n_cols, sizeof *col_entry);
    for (j = 0; j < n_cols; j++) col_entry[j] = name_entry(b, cols, t.names[j], 1);
    while (table_next(&t)) {
        uint32_t row = name_entry(b, rows, CELL(&t, 0), t.line);
        if (t.n_cells < n_cols + 1)
            die_at(t.path, t.line, "the row has %lu cells, but the header has %lu", (unsigned long)t.n_cells, (unsigned long)t.n_names + 1);
        for (j = 0; j < n_cols; j++) {
            const char *s = CELL(&t, j + 1);
            double v;
            int kind;
            if (s[0] == '0' && s[1] == '\0') continue;
            if (s[0] == '\0' || strcmp(s, "NA") == 0) {
                v = nan("");
            } else {
                kind = parse_number(s, &v);
                if (kind == NUM_NOT)
                    die_at(t.path, t.line, "'%s' is not a number (column '%s')", show(s), show(t.names[j]));
                if (kind == NUM_RANGE)
                    die_at(t.path, t.line, "%s is too large a number (column '%s')", show(s), show(t.names[j]));
                if (kind == NUM_INT && !exact_integer(s, v))
                    die_at(t.path, t.line, "%s is too large an integer to be kept exactly (column '%s')", show(s), show(t.names[j]));
                if (v == 0.0 && !signbit(v)) continue;
            }
            add_value(m, m->by_sample ? row : col_entry[j], m->by_sample ? col_entry[j] : row, v);
        }
        if (with_lineage && t.n_cells > n_cols + 1) add_lineage(&b->axes[m->axis], row, CELL(&t, n_cols + 1), m->path, t.line);
    }
    free(col_entry);
    table_close(&t);
}

/* ---- metadata tables ----------------------------------------------------- */

/* Is this the first cell of a `#q2:types` line? */
static int is_types_line(const table *t) { return !t->quoted[0] && same_nocase(CELL(t, 0), "#q2:types"); }

static void read_metadata(builder *b, const char *path, size_t axis_no, int sep, int quotes)
{
    table t;
    axis *x = &b->axes[axis_no];
    column *c;
    size_t j, n = 0, first = x->n_cols, src, n_lineage;
    size_t *cap;
    uint32_t *entry = NULL;
    size_t cap_entry = 0;

    table_open(&t, path, sep, quotes);
    src = new_source(b, t.path, axis_no);
    path = b->sources[src].path;
    n_lineage = t.n_names; /* the column of lineages, if any */
    GROW(x->cols, x->cap_cols, first + t.n_names);
    cap = (size_t *)cli_alloc(t.n_names, sizeof *cap);
    for (j = 0; j < t.n_names; j++) {
        c = &x->cols[first + j];
        memset(c, 0, sizeof *c);
        c->name = arena_put(&x->mem, t.names[j], strlen(t.names[j]));
        c->path = path;
        if (axis_no != 0 && x->levels == NULL && n_lineage == t.n_names && is_lineage_name(t.names[j])) n_lineage = j;
    }
    c = x->cols + first;
    while (table_next(&t)) {
        if (!t.quoted[0] && CELL(&t, 0)[0] == '#') {
            /* a comment, or the types of the columns */
            if (!is_types_line(&t)) continue;
            for (j = 0; j + 1 < t.n_cells; j++) {
                const char *s = CELL(&t, j + 1);
                if (same_nocase(s, "categorical")) c[j].type = TYPE_TEXT;
                else if (same_nocase(s, "numeric")) c[j].type = TYPE_NUMBER;
                else if (s[0] != '\0') die_at(path, t.line, "'%s' is not a column type; use categorical or numeric", show(s));
            }
            continue;
        }
        GROW(entry, cap_entry, n + 1);
        entry[n] = name_entry(b, src, CELL(&t, 0), t.line);
        for (j = 0; j < t.n_names; j++) {
            cell *k;
            const char *s = j + 1 < t.n_cells ? CELL(&t, j + 1) : NULL;
            if (j == n_lineage) {
                if (s != NULL) add_lineage(x, entry[n], s, path, t.line);
                continue;
            }
            GROW(c[j].cells, cap[j], n + 1);
            k = &c[j].cells[n];
            k->text = s != NULL ? arena_put(&x->mem, s, strlen(s)) : NULL;
            k->quoted = s != NULL && t.quoted[j + 1];
            k->line = t.line;
        }
        n++;
    }
    for (j = 0; j < t.n_names; j++) {
        c[j].n = n;
        c[j].entry = (uint32_t *)cli_alloc(n, sizeof *entry);
        if (n > 0) memcpy(c[j].entry, entry, n * sizeof *entry);
    }
    if (n_lineage < t.n_names) {
        free(c[n_lineage].entry);
        memmove(c + n_lineage, c + n_lineage + 1, (t.n_names - n_lineage - 1) * sizeof *c);
        x->n_cols = first + t.n_names - 1;
    } else {
        x->n_cols = first + t.n_names;
    }
    free(entry);
    free(cap);
    table_close(&t);
}

/* ---- metadata columns to fields ------------------------------------------ */

static int is_na(const char *s) { return s[0] == '\0' || strcmp(s, "NA") == 0; }
static int is_true(const char *s) { return strcmp(s, "true") == 0 || strcmp(s, "TRUE") == 0 || strcmp(s, "True") == 0; }
static int is_false(const char *s) { return strcmp(s, "false") == 0 || strcmp(s, "FALSE") == 0 || strcmp(s, "False") == 0; }

/* 007 is an identifier, 0.7 is a number. */
static int leading_zero(const char *s)
{
    if (*s == '+' || *s == '-') s++;
    return s[0] == '0' && s[1] >= '0' && s[1] <= '9';
}

enum { FIELD_BOOL, FIELD_INT, FIELD_NUMBER, FIELD_DATE, FIELD_DATETIME, FIELD_TEXT };

static int guess_type(const column *c)
{
    int is_bool = 1, is_int = 1, is_num = 1, is_date = 1, is_time = 1;
    size_t i, n = 0, n_plain = 0;
    int32_t d;
    int64_t v;
    for (i = 0; i < c->n; i++) {
        const char *s = c->cells[i].text;
        int kind;
        if (s == NULL || is_na(s)) continue;
        n++;
        kind = parse_number(s, NULL);
        if (kind == NUM_INT || kind == NUM_REAL) n_plain++;
        if (kind == NUM_NOT || kind == NUM_RANGE || leading_zero(s)) is_num = 0;
        /* An integer beyond int64 is more likely an identifier than a number. */
        if (kind == NUM_INT && !parse_int64(s, &v)) is_num = 0;
        if (kind != NUM_INT) is_int = 0;
        if (is_bool && !is_true(s) && !is_false(s)) is_bool = 0;
        if (is_date && !parse_date(s, &d)) is_date = 0;
        if (is_time && !parse_datetime(s, &v)) is_time = 0;
    }
    if (n == 0) return FIELD_TEXT;
    if (is_bool) return FIELD_BOOL;
    if (is_num && n_plain > 0) return is_int ? FIELD_INT : FIELD_NUMBER;
    if (is_date) return FIELD_DATE;
    if (is_time) return FIELD_DATETIME;
    return FIELD_TEXT;
}

static uint32_t add_text_field(builder *b, uint32_t axis_no, const char *name, const char *const *v, size_t n)
{
    uint32_t a, f;
    W(b, moxi_add_strings(b->w, v, NULL, n, &a));
    W(b, moxi_add_field(b->w, MOXI_OWNER_AXIS, axis_no, name, strlen(name), a, MOXI_NONE, &f));
    return f;
}

static uint32_t add_field(builder *b, uint32_t axis_no, const column *c)
{
    size_t n = b->axes[axis_no].ids.n, i, n_missing = n;
    int type = c->is_level || c->type == TYPE_TEXT ? FIELD_TEXT : guess_type(c);
    uint8_t *ok, *bits;
    int32_t *days;
    int64_t *whole;
    double *num;
    uint32_t a, f;
    moxi_array_spec s;

    if (type == FIELD_TEXT && c->type != TYPE_NUMBER) {
        const char **v = (const char **)cli_alloc(n, sizeof *v);
        for (i = 0; i < c->n; i++) {
            const cell *k = &c->cells[i];
            if (k->text == NULL || (is_na(k->text) && !k->quoted)) continue;
            v[c->entry[i]] = c->is_level ? clean_taxon((char *)k->text) : k->text;
        }
        f = add_text_field(b, axis_no, c->name, v, n);
        free(v);
        return f;
    }
    if (c->type == TYPE_NUMBER && type != FIELD_INT) {
        for (i = 0; i < c->n; i++) {
            const char *t = c->cells[i].text;
            int kind;
            if (t == NULL || is_na(t)) continue;
            kind = parse_number(t, NULL);
            if (kind == NUM_NOT || kind == NUM_RANGE)
                die_at(c->path, c->cells[i].line, "'%s' is not a number (column '%s')", show(t), show(c->name));
        }
        type = FIELD_NUMBER;
    }
    ok = bitmap_new(n);
    bits = bitmap_new(n);
    days = (int32_t *)cli_alloc(n, sizeof *days);
    whole = (int64_t *)cli_alloc(n, sizeof *whole);
    num = (double *)cli_alloc(n, sizeof *num);
    for (i = 0; i < c->n; i++) {
        const char *t = c->cells[i].text;
        uint32_t e = c->entry[i];
        if (t == NULL || is_na(t)) continue;
        SET_BIT(ok, e);
        n_missing--;
        switch (type) {
        case FIELD_BOOL:
            if (is_true(t)) SET_BIT(bits, e);
            break;
        case FIELD_INT: parse_int64(t, &whole[e]); break;
        case FIELD_NUMBER: parse_number(t, &num[e]); break;
        case FIELD_DATE: parse_date(t, &days[e]); break;
        default: parse_datetime(t, &whole[e]); break;
        }
    }
    memset(&s, 0, sizeof s);
    s.child_array = MOXI_NONE;
    s.length = n;
    s.validity = n_missing > 0 ? ok : NULL;
    switch (type) {
    case FIELD_INT: W(b, moxi_add_integers(b->w, whole, n, s.validity, &a, NULL)); break;
    case FIELD_NUMBER: W(b, moxi_add_doubles(b->w, num, n, s.validity, 0, &a, NULL)); break;
    case FIELD_BOOL:
        s.type = MOXI_BOOL;
        s.data = bits;
        W(b, moxi_add_array(b->w, &s, &a));
        break;
    case FIELD_DATE:
        s.type = MOXI_INT32;
        s.logical = MOXI_L_DATE;
        s.data = days;
        W(b, moxi_add_array(b->w, &s, &a));
        break;
    default:
        s.type = MOXI_INT64;
        s.logical = MOXI_L_DATETIME;
        s.data = whole;
        W(b, moxi_add_array(b->w, &s, &a));
        break;
    }
    free(ok);
    free(bits);
    free(days);
    free(whole);
    free(num);
    W(b, moxi_add_field(b->w, MOXI_OWNER_AXIS, axis_no, c->name, strlen(c->name), a, MOXI_NONE, &f));
    return f;
}

/* The fields of an axis, and its taxonomy: the levels that lineages give, or
 * the columns named with --taxonomy. */
static void write_fields(builder *b, uint32_t axis_no)
{
    axis *x = &b->axes[axis_no];
    size_t i, n = x->ids.n, n_levels = 0, cap_levels = 0;
    uint32_t *field_of = (uint32_t *)cli_alloc(x->n_cols, sizeof *field_of), *levels = NULL;
    size_t *level_col = NULL, cap_col = 0;
    idset names;

    memset(&names, 0, sizeof names);
    if (x->levels != NULL) {
        char *s = arena_put(&x->mem, x->levels, strlen(x->levels));
        while (s != NULL) {
            char *comma = strchr(s, ',');
            if (comma != NULL) *comma = '\0';
            for (i = 0; i < x->n_cols && strcmp(x->cols[i].name, s) != 0; i++) {}
            if (i == x->n_cols) die("--taxonomy: the metadata of '%s' has no column '%s'", x->name, show(s));
            if (x->cols[i].is_level) die("--taxonomy names the column '%s' twice", show(s));
            x->cols[i].is_level = 1;
            GROW(level_col, cap_col, n_levels + 1);
            level_col[n_levels++] = i;
            s = comma != NULL ? comma + 1 : NULL;
        }
        if (x->any_lineage) warn("the lineages in %s are left out, because --taxonomy names columns", x->lineage_path);
    } else if (x->any_lineage) {
        const char **text = (const char **)cli_alloc(n, sizeof *text);
        lineages l;
        for (i = 0; i < n && i < x->cap_lin; i++) text[i] = x->lin[i].text;
        split_lineages(&l, text, n, x->ranks);
        free(text);
        for (i = 0; i < l.n_levels; i++) {
            if (ids_add(&names, l.names[i]) != i) die("two levels of the taxonomy of '%s' are called '%s'", x->name, show(l.names[i]));
            GROW(levels, cap_levels, i + 1);
            levels[i] = add_text_field(b, axis_no, l.names[i], l.values + i * n, n);
        }
        n_levels = l.n_levels;
        lineages_free(&l);
    } else if (x->ranks != NULL) {
        die("--ranks: no file has lineages for the axis '%s'", x->name);
    }
    for (i = 0; i < x->n_cols; i++) {
        size_t before = names.n;
        ids_add(&names, x->cols[i].name);
        if (names.n == before)
            die("%s: the column '%s' exists already for the axis '%s'", x->cols[i].path, show(x->cols[i].name), x->name);
        field_of[i] = add_field(b, axis_no, &x->cols[i]);
    }
    if (level_col != NULL) {
        levels = (uint32_t *)cli_alloc(n_levels, sizeof *levels);
        for (i = 0; i < n_levels; i++) levels[i] = field_of[level_col[i]];
    }
    if (n_levels > 0) W(b, moxi_add_hierarchy(b->w, "taxonomy", 8, axis_no, levels, NULL, (uint32_t)n_levels, NULL));
    ids_free(&names);
    free(field_of);
    free(levels);
    free(level_col);
}

/* ---- matrices ------------------------------------------------------------ */

/* Numbers the entries of an axis that a file names, in axis order. Returns
 * how many there are, and the map array, or MOXI_NONE when it names all. */
static size_t number_entries(builder *b, const source *s, uint32_t **number, uint32_t *map)
{
    size_t n = b->axes[s->axis].ids.n, i, k = 0;
    uint32_t *entry = (uint32_t *)cli_alloc(n, sizeof *entry);
    moxi_array_spec a;
    *number = (uint32_t *)cli_alloc(n, sizeof **number);
    for (i = 0; i < n && i < s->cap; i++)
        if (s->seen[i]) {
            (*number)[i] = (uint32_t)k;
            entry[k++] = (uint32_t)i;
        }
    *map = MOXI_NONE;
    if (k < n) {
        memset(&a, 0, sizeof a);
        a.type = MOXI_UINT32;
        a.child_array = MOXI_NONE;
        a.length = k;
        a.data = entry;
        W(b, moxi_add_array(b->w, &a, map));
    }
    free(entry);
    return k;
}

/* Sorts entries by key, keeping the order of equal ones. order holds entry
 * numbers, and next receives them in the new order. offsets has n_keys + 1
 * elements, plus one to work in. */
static void sort_by(const uint32_t *key, const uint32_t *number, const size_t *order, size_t *next, size_t n, uint64_t *offsets,
                    size_t n_keys)
{
    size_t i;
    memset(offsets, 0, (n_keys + 2) * sizeof *offsets);
    for (i = 0; i < n; i++) offsets[number[key[i]] + 2]++;
    for (i = 2; i < n_keys + 2; i++) offsets[i] += offsets[i - 1];
    for (i = 0; i < n; i++) {
        size_t e = order != NULL ? order[i] : i;
        next[(size_t)offsets[number[key[e]] + 1]++] = e;
    }
}

/* sources[first] and sources[first + 1] are the columns and rows of the
 * table that the matrix came from. */
static void write_matrix(builder *b, matrix *m, size_t first)
{
    const source *samples = &b->sources[m->by_sample ? first + 1 : first], *features = &b->sources[m->by_sample ? first : first + 1];
    uint32_t *row_no, *col_no, *indices;
    size_t n = m->n, i, *one, *two;
    uint64_t *offsets;
    double *values;
    uint8_t *ok;
    int missing = 0;
    moxi_matrix_spec s;

    memset(&s, 0, sizeof s);
    s.name = m->name;
    s.name_len = strlen(m->name);
    s.row_axis = 0;
    s.col_axis = (uint32_t)m->axis;
    s.n_rows = number_entries(b, samples, &row_no, &s.row_map);
    s.n_cols = number_entries(b, features, &col_no, &s.col_map);
    /* by feature, then by sample: the result is sorted by both */
    offsets = (uint64_t *)cli_alloc((size_t)(s.n_rows > s.n_cols ? s.n_rows : s.n_cols) + 2, sizeof *offsets);
    one = (size_t *)cli_alloc(n, sizeof *one);
    two = (size_t *)cli_alloc(n, sizeof *two);
    sort_by(m->feature, col_no, NULL, one, n, offsets, (size_t)s.n_cols);
    sort_by(m->sample, row_no, one, two, n, offsets, (size_t)s.n_rows);
    free(one);
    indices = (uint32_t *)cli_alloc(n, sizeof *indices);
    values = (double *)cli_alloc(n, sizeof *values);
    ok = bitmap_new(n);
    for (i = 0; i < n; i++) {
        double v = m->value[two[i]];
        indices[i] = col_no[m->feature[two[i]]];
        if (v == v) {
            values[i] = v;
            SET_BIT(ok, i);
        } else {
            missing = 1;
        }
    }
    free(two);
    free(m->sample);
    free(m->feature);
    free(m->value);
    W(b, moxi_write_matrix_csr(b->w, &s, offsets, indices, values, missing ? ok : NULL, 0, NULL));
    free(offsets);
    free(indices);
    free(values);
    free(ok);
    free(row_no);
    free(col_no);
}

/* ---- trees --------------------------------------------------------------- */

/* The axis entry of a tip. Newick readers may turn plain underscores into
 * blanks, so an identifier with blanks is tried as well. */
static uint32_t find_tip(const axis *x, const char *name, int quoted, strbuf *work)
{
    uint32_t e = ids_find(&x->ids, name);
    size_t i;
    if (e != CLI_NONE || quoted || strchr(name, '_') == NULL) return e;
    work->n = 0;
    buf_put(work, name, strlen(name));
    for (i = 0; i < work->n; i++)
        if (work->p[i] == '_') work->p[i] = ' ';
    return ids_find(&x->ids, work->p);
}

static uint32_t add_floats(builder *b, const double *v, size_t n)
{
    moxi_array_spec s;
    uint32_t a;
    size_t i, n_ok = 0;
    uint8_t *ok = bitmap_new(n);
    for (i = 0; i < n; i++)
        if (v[i] == v[i]) {
            SET_BIT(ok, i);
            n_ok++;
        }
    if (n_ok == 0) {
        free(ok);
        return MOXI_NONE;
    }
    memset(&s, 0, sizeof s);
    s.type = MOXI_FLOAT64;
    s.child_array = MOXI_NONE;
    s.length = n;
    s.validity = n_ok < n ? ok : NULL;
    s.data = v;
    W(b, moxi_add_array(b->w, &s, &a));
    free(ok);
    return a;
}

/* A tree that has been read and matched to its axis. */
typedef struct ready_tree {
    newick t;
    uint32_t *tip; /* the axis entry of each tip, or CLI_NONE */
} ready_tree;

static void match_tips(const builder *b, const tree *in, ready_tree *r, int prune, int strict)
{
    const axis *x = &b->axes[in->axis];
    uint8_t *seen = (uint8_t *)cli_alloc(x->ids.n, 1);
    strbuf work = {NULL, 0, 0};
    size_t i, unknown = 0, found = 0, first = 0;
    read_newick(&r->t, in->path);
    r->tip = (uint32_t *)cli_alloc(r->t.n_tips, sizeof *r->tip);
    for (i = 0; i < r->t.n_tips; i++) {
        uint32_t e = r->tip[i] = find_tip(x, r->t.tip_name[i], r->t.tip_quoted[i], &work);
        if (e == CLI_NONE) {
            if (unknown++ == 0) first = i;
            continue;
        }
        if (seen[e]) die("%s: the tip '%s' occurs twice", in->path, show(r->t.tip_name[i]));
        seen[e] = 1;
        found++;
    }
    if (found == 0)
        die("%s: no tip of the tree is on the axis '%s'; the first tip is '%s'", in->path, x->name, show(r->t.tip_name[0]));
    if (unknown > 0 && !prune)
        die("%s: %lu of the %lu tips are not on the axis '%s', the first is '%s'; --prune-trees drops them", in->path,
            (unsigned long)unknown, (unsigned long)r->t.n_tips, x->name, show(r->t.tip_name[first]));
    if (strict && found < x->ids.n) {
        for (i = 0; seen[i]; i++) {}
        die("%s: lacks %lu of the %lu identifiers of the axis '%s', the first is '%s' (--strict)", in->path,
            (unsigned long)(x->ids.n - found), (unsigned long)x->ids.n, x->name, show(x->ids.id[i]));
    }
    free(seen);
    free(work.p);
}

static void write_tree(builder *b, const tree *in, ready_tree *r)
{
    const axis *x = &b->axes[in->axis];
    newick *t = &r->t;
    size_t n = x->ids.n, i, m = 0, total;
    uint32_t *new_no = (uint32_t *)cli_alloc(t->n_inner, sizeof *new_no), *parent, v;
    double *length, *support;
    const char **label;
    int any_label = 0;
    moxi_tree_spec s;
    moxi_array_spec a;

    /* Keep the internal nodes above a kept tip. Children come before their
     * parents, so one pass is enough. */
    for (i = 0; i < t->n_tips; i++)
        if (r->tip[i] != CLI_NONE) new_no[t->tip_parent[i]] = 1;
    for (i = 0; i + 1 < t->n_inner; i++)
        if (new_no[i]) new_no[t->inner_parent[i]] = 1;
    for (i = 0; i < t->n_inner; i++) new_no[i] = new_no[i] ? (uint32_t)m++ : CLI_NONE;
    if (n + m >= CLI_NONE) die("%s: the tree has too many nodes", in->path);
    total = n + m;

    parent = (uint32_t *)cli_alloc(total, sizeof *parent);
    length = (double *)cli_alloc(total, sizeof *length);
    support = (double *)cli_alloc(m, sizeof *support);
    label = (const char **)cli_alloc(m, sizeof *label);
    for (i = 0; i < total; i++) {
        parent[i] = (uint32_t)total;
        length[i] = nan("");
    }
    for (i = 0; i < t->n_tips; i++) {
        if ((v = r->tip[i]) == CLI_NONE) continue;
        parent[v] = (uint32_t)n + new_no[t->tip_parent[i]];
        length[v] = t->tip_length[i];
    }
    for (i = 0; i < t->n_inner; i++) {
        if ((v = new_no[i]) == CLI_NONE) continue;
        if (t->inner_parent[i] != CLI_NONE) parent[n + v] = (uint32_t)n + new_no[t->inner_parent[i]];
        length[n + v] = t->inner_length[i];
        support[v] = t->inner_support[i];
        label[v] = t->inner_label[i];
        if (label[v] != NULL) any_label = 1;
    }
    memset(&s, 0, sizeof s);
    s.name = in->name;
    s.name_len = strlen(in->name);
    s.axis = (uint32_t)in->axis;
    s.rooted = t->rooted;
    s.n_nodes = total;
    memset(&a, 0, sizeof a);
    a.type = MOXI_UINT32;
    a.child_array = MOXI_NONE;
    a.length = total;
    a.data = parent;
    W(b, moxi_add_array(b->w, &a, &s.parent_array));
    s.length_array = add_floats(b, length, total);
    s.label_array = MOXI_NONE;
    if (any_label) W(b, moxi_add_strings(b->w, label, NULL, m, &s.label_array));
    s.support_array = add_floats(b, support, m);
    W(b, moxi_add_tree(b->w, &s, NULL));
    free(new_no);
    free(parent);
    free(length);
    free(support);
    free(label);
    free(r->tip);
    newick_free(t);
}

/* ---- file attributes ----------------------------------------------------- */

static void add_attr(builder *b, const char *key, const char *value)
{
    static const char *const one[] = {"title", "description", "comment", "identifier", "data_license", NULL};
    static const char *const many[] = {"data_owner", "data_citation", "file_author", NULL};
    const char *const *p;
    file_attr *a;
    size_t i;
    int scalar = 1, known = strchr(key, ':') != NULL;
    for (p = one; *p != NULL; p++) known |= strcmp(key, *p) == 0;
    for (p = many; *p != NULL; p++)
        if (strcmp(key, *p) == 0) {
            known = 1;
            scalar = 0;
        }
    if (strcmp(key, "file_written") == 0 || strcmp(key, "default") == 0)
        die_usage("create", "use %s for the attribute '%s'", key[0] == 'd' ? "--default" : "--file-written", key);
    if (!known)
        die_usage("create", "the format has no text attribute '%s'; give it a namespace, as in lab:%s", show(key), show(key));
    {
        /* name or namespace:name, each [a-z][a-z0-9_]* */
        const char *s = key;
        int parts = 0, good = 1;
        do {
            if (*s < 'a' || *s > 'z') good = 0;
            else s += strspn(s, "abcdefghijklmnopqrstuvwxyz0123456789_");
            parts++;
        } while (good && *s == ':' && *++s != '\0' && parts < 2);
        if (!good || *s != '\0' || s[-1] == ':')
            die_usage("create", "'%s' is not a key; keys are lower-case letters, digits and _, as in lab:run_no", show(key));
    }
    if (strcmp(key, "identifier") == 0 && value[0] == '\0') die_usage("create", "the identifier is empty");
    for (i = 0; i < b->n_attrs && strcmp(b->attrs[i].key, key) != 0; i++) {}
    if (i == b->n_attrs) {
        GROW(b->attrs, b->cap_attrs, i + 1);
        memset(&b->attrs[i], 0, sizeof b->attrs[i]);
        b->attrs[i].key = key;
        b->attrs[i].scalar = scalar;
        b->n_attrs++;
    } else if (scalar) {
        die_usage("create", "the attribute '%s' is given twice", show(key));
    }
    a = &b->attrs[i];
    GROW(a->value, a->cap, a->n + 1);
    a->value[a->n++] = value;
}

static void write_attrs(builder *b, const char *default_matrix, const char *written)
{
    size_t i;
    uint32_t a;
    int64_t us;
    for (i = 0; i < b->n_attrs; i++) {
        file_attr *x = &b->attrs[i];
        W(b, moxi_add_strings(b->w, x->value, NULL, x->n, &a));
        W(b, moxi_add_attr(b->w, MOXI_OWNER_FILE, 0, x->key, strlen(x->key), a, x->scalar));
        free(x->value);
    }
    if (default_matrix != NULL) {
        W(b, moxi_add_strings(b->w, &default_matrix, NULL, 1, &a));
        W(b, moxi_add_attr(b->w, MOXI_OWNER_FILE, 0, "default", 7, a, 1));
    }
    W(b, moxi_set_file_writer(b->w, "moxi-cli " CLI_VERSION));
    if (written != NULL && parse_datetime(written, &us)) W(b, moxi_set_file_written(b->w, us));
}

/* ---- options ------------------------------------------------------------- */

/* Splits NAME[:AXIS]=FILE and declares the matrix. */
static void add_matrix(builder *b, const char *text)
{
    const char *eq = strchr(text, '='), *colon;
    matrix *m;
    size_t i;
    if (eq == NULL || eq == text || eq[1] == '\0')
        die_usage("create", "--matrix needs NAME=FILE or NAME:AXIS=FILE, not '%s'", show(text));
    GROW(b->mats, b->cap_mats, b->n_mats + 1);
    m = &b->mats[b->n_mats];
    memset(m, 0, sizeof *m);
    colon = (const char *)memchr(text, ':', (size_t)(eq - text));
    if (colon == text || (colon != NULL && colon + 1 == eq)) die_usage("create", "--matrix needs a name on both sides of ':'");
    m->name = keep(b, text, (size_t)((colon != NULL ? colon : eq) - text));
    m->path = eq + 1;
    m->axis = add_axis(b, colon != NULL ? keep(b, colon + 1, (size_t)(eq - colon - 1)) : m->name);
    if (m->axis == 0) die_usage("create", "the name `sample` is taken by the axis of the samples; use NAME:AXIS=FILE");
    for (i = 0; i < b->n_mats; i++)
        if (strcmp(b->mats[i].name, m->name) == 0) die_usage("create", "two matrices are called '%s'", show(m->name));
    b->n_mats++;
}

/* The only feature axis, for options that leave the axis out. */
static size_t only_axis(const builder *b, const char *option)
{
    if (b->n_axes != 2)
        die_usage("create", b->n_axes < 2 ? "%s needs a matrix with a feature axis" : "%s: there are several feature axes; use AXIS=...",
                  option);
    return 1;
}

/* Splits [AXIS=]REST. For a tree, AXIS may be AXIS:NAME. */
static size_t split_axis(builder *b, const char *option, const char *text, const char **rest, const char **name)
{
    const char *eq = strchr(text, '=');
    *rest = text;
    if (eq != NULL) {
        size_t no = find_axis(b, text, (size_t)(eq - text));
        const char *colon = (const char *)memchr(text, ':', (size_t)(eq - text));
        if (no == b->n_axes && name != NULL && colon != NULL && colon + 1 < eq) {
            no = find_axis(b, text, (size_t)(colon - text));
            if (no < b->n_axes) *name = keep(b, colon + 1, (size_t)(eq - colon - 1));
        }
        if (no < b->n_axes) {
            *rest = eq + 1;
            return no;
        }
        if (b->n_axes > 2) die_usage("create", "%s: there is no axis '%s'", option, show_n(text, (size_t)(eq - text)));
    }
    return only_axis(b, option);
}

static void apply_request(builder *b, const request *q, int sep, int quotes)
{
    const char *rest, *name = NULL;
    size_t no, i;
    switch (q->kind) {
    case 'f':
        no = split_axis(b, "--features", q->text, &rest, NULL);
        if (no == 0) die_usage("create", "use --samples for the metadata of the samples");
        read_metadata(b, rest, no, sep, quotes);
        break;
    case 'l':
    case 'r':
        no = split_axis(b, q->kind == 'l' ? "--taxonomy" : "--ranks", q->text, &rest, NULL);
        if (no == 0) die_usage("create", "a taxonomy belongs to a feature axis");
        if (q->kind == 'l' ? b->axes[no].levels != NULL : b->axes[no].ranks != NULL)
            die_usage("create", "%s is given twice for the axis '%s'", q->kind == 'l' ? "--taxonomy" : "--ranks", b->axes[no].name);
        if (q->kind == 'l') b->axes[no].levels = rest;
        else b->axes[no].ranks = rest;
        break;
    default:
        no = split_axis(b, "--tree", q->text, &rest, &name);
        if (name == NULL) name = "phylogeny";
        for (i = 0; i < b->n_trees; i++)
            if (b->trees[i].axis == no && strcmp(b->trees[i].name, name) == 0)
                die_usage("create", "two trees over '%s' are called '%s'; use AXIS:NAME=FILE", b->axes[no].name, show(name));
        GROW(b->trees, b->cap_trees, b->n_trees + 1);
        b->trees[b->n_trees].path = rest;
        b->trees[b->n_trees].name = name;
        b->trees[b->n_trees].axis = no;
        b->n_trees++;
        break;
    }
}

/* Marks the matrices whose table has samples in rows. */
static void orient(builder *b, const char *list)
{
    size_t i;
    if (list == NULL) {
        for (i = 0; i < b->n_mats; i++) b->mats[i].by_sample = 1;
        return;
    }
    while (list != NULL) {
        const char *comma = strchr(list, ',');
        size_t len = comma != NULL ? (size_t)(comma - list) : strlen(list);
        for (i = 0; i < b->n_mats; i++)
            if (strlen(b->mats[i].name) == len && memcmp(b->mats[i].name, list, len) == 0) break;
        if (i == b->n_mats) die_usage("create", "--samples-in-rows: there is no matrix '%s'", show_n(list, len));
        b->mats[i].by_sample = 1;
        list = comma != NULL ? comma + 1 : NULL;
    }
}

/* ---- the command --------------------------------------------------------- */

static int sink_write(void *ctx, const void *data, size_t n)
{
    buf_put((strbuf *)ctx, (const char *)data, n);
    return 0;
}

int cmd_create(int argc, char **argv)
{
    static const struct {
        const char *option, *key;
    } TEXT_OPTIONS[] = {{"--title", "title"}, {"--description", "description"}, {"--identifier", "identifier"},
                        {"--data-license", "data_license"}, {"--data-owner", "data_owner"},
                        {"--data-citation", "data_citation"}, {"--file-author", "file_author"}};
    enum { N_TEXT = sizeof TEXT_OPTIONS / sizeof TEXT_OPTIONS[0] };
    args a = {"create", 0, 0, NULL, 0, NULL, {NULL, 0, 0}};
    builder b;
    const char *opt, *operand, *to = NULL, *table_path = NULL, *default_matrix = NULL, *written = NULL, *v;
    const char *by_sample = NULL;
    const char **samples = NULL;
    request *reqs = NULL;
    size_t n_samples = 0, cap_samples = 0, n_reqs = 0, cap_reqs = 0, i, k;
    int sep = 0, quotes = 1, strict = 0, prune = 0, all_by_sample = 0;
    ready_tree *ready;
    moxi_sink sink;
    strbuf bytes = {NULL, 0, 0};
    FILE *out;
    int64_t us;

    memset(&b, 0, sizeof b);
    add_axis(&b, "sample");
    a.argc = argc;
    a.argv = argv;
    while ((opt = next_arg(&a, &operand)) != NULL || operand != NULL) {
        char kind = 0;
        if (opt == NULL) {
            if (table_path != NULL) die_usage("create", "one plain TABLE at a time; use --matrix NAME=FILE for several");
            table_path = operand;
            continue;
        }
        if (strcmp(opt, "-f") == 0 || strcmp(opt, "--features") == 0) kind = 'f';
        else if (strcmp(opt, "--taxonomy") == 0) kind = 'l';
        else if (strcmp(opt, "--ranks") == 0) kind = 'r';
        else if (strcmp(opt, "-t") == 0 || strcmp(opt, "--tree") == 0) kind = 't';
        if (kind != 0) {
            GROW(reqs, cap_reqs, n_reqs + 1);
            reqs[n_reqs].kind = kind;
            reqs[n_reqs++].text = arg_value(&a);
            continue;
        }
        for (i = 0; i < N_TEXT && strcmp(opt, TEXT_OPTIONS[i].option) != 0; i++) {}
        if (i < N_TEXT) {
            add_attr(&b, TEXT_OPTIONS[i].key, arg_value(&a));
        } else if (strcmp(opt, "-m") == 0 || strcmp(opt, "--matrix") == 0) {
            add_matrix(&b, arg_value(&a));
        } else if (strcmp(opt, "-s") == 0 || strcmp(opt, "--samples") == 0) {
            v = arg_value(&a);
            GROW(samples, cap_samples, n_samples + 1);
            samples[n_samples++] = v;
        } else if (strcmp(opt, "-o") == 0 || strcmp(opt, "--output") == 0) {
            to = arg_value(&a);
        } else if (strcmp(opt, "--samples-in-rows") == 0) {
            if (a.inline_value != NULL) by_sample = arg_value(&a);
            else all_by_sample = 1;
        } else if (strcmp(opt, "--default") == 0) {
            default_matrix = arg_value(&a);
        } else if (strcmp(opt, "--attr") == 0) {
            const char *eq;
            v = arg_value(&a);
            eq = strchr(v, '=');
            if (eq == NULL) die_usage("create", "--attr needs KEY=VALUE, not '%s'", show(v));
            add_attr(&b, keep(&b, v, (size_t)(eq - v)), eq + 1);
        } else if (strcmp(opt, "--file-written") == 0) {
            written = arg_value(&a);
            if (!parse_datetime(written, &us)) die_usage("create", "'%s' is not a time; use YYYY-MM-DDThh:mm:ssZ", show(written));
        } else if (strcmp(opt, "--sep") == 0) {
            sep = parse_separator(&a, arg_value(&a));
        } else if (strcmp(opt, "--no-quotes") == 0) {
            quotes = 0;
        } else if (strcmp(opt, "--strict") == 0) {
            strict = 1;
        } else if (strcmp(opt, "--prune-trees") == 0) {
            prune = 1;
        } else {
            die_usage("create", "unknown option '%s'", show(opt));
        }
    }
    if (to == NULL) die_usage("create", "no output file; use -o OUT.moxi");
    if (table_path != NULL) {
        if (b.n_mats > 0) die_usage("create", "use either a plain TABLE or --matrix, not both");
        GROW(b.mats, b.cap_mats, 1);
        memset(b.mats, 0, sizeof *b.mats);
        b.mats[0].name = "matrix";
        b.mats[0].path = table_path;
        b.mats[0].axis = add_axis(&b, "feature");
        b.n_mats = 1;
    }
    if (b.n_mats == 0 && n_samples == 0) die_usage("create", "no input; give a table or --samples");
    if (default_matrix != NULL) {
        for (i = 0; i < b.n_mats && strcmp(b.mats[i].name, default_matrix) != 0; i++) {}
        if (i == b.n_mats) die_usage("create", "--default: there is no matrix '%s'", show(default_matrix));
    }
    if (all_by_sample || by_sample != NULL) orient(&b, all_by_sample ? NULL : by_sample);

    /* --- read --- */
    for (i = 0; i < b.n_mats; i++) read_matrix(&b, &b.mats[i], sep, quotes); /* adds two sources each */
    for (i = 0; i < n_samples; i++) read_metadata(&b, samples[i], 0, sep, quotes);
    for (k = 0; k < 2; k++) /* the levels must be known when the metadata are read */
        for (i = 0; i < n_reqs; i++)
            if ((reqs[i].kind == 'l' || reqs[i].kind == 'r') == (k == 0)) apply_request(&b, &reqs[i], sep, quotes);
    if (strict) check_strict(&b);
    ready = (ready_tree *)cli_alloc(b.n_trees, sizeof *ready);
    for (i = 0; i < b.n_trees; i++) match_tips(&b, &b.trees[i], &ready[i], prune, strict);

    /* --- write, into memory --- */
    sink.write = sink_write;
    sink.ctx = &bytes;
    if (moxi_writer_open(&sink, NULL, &b.w) != MOXI_OK) die("out of memory");
    for (i = 0; i < b.n_axes; i++) {
        uint32_t ids;
        W(&b, moxi_add_strings(b.w, b.axes[i].ids.id, NULL, b.axes[i].ids.n, &ids));
        W(&b, moxi_add_axis(b.w, b.axes[i].name, strlen(b.axes[i].name), i == 0 ? MOXI_ROLE_SAMPLE : MOXI_ROLE_FEATURE, ids, NULL));
    }
    for (i = 0; i < b.n_mats; i++) write_matrix(&b, &b.mats[i], 2 * i);
    for (i = 0; i < b.n_axes; i++) write_fields(&b, (uint32_t)i);
    for (i = 0; i < b.n_trees; i++) write_tree(&b, &b.trees[i], &ready[i]);
    write_attrs(&b, default_matrix, written);
    W(&b, moxi_writer_finish(b.w));
    moxi_writer_close(b.w);

    out = open_output(to);
    if (fwrite(bytes.p, 1, bytes.n, out) != bytes.n) die("%s: cannot write; the output is not complete", to);
    close_output(out, to);

    for (i = 0; i < b.n_axes; i++) {
        axis *x = &b.axes[i];
        for (k = 0; k < x->n_cols; k++) {
            free(x->cols[k].cells);
            free(x->cols[k].entry);
        }
        free(x->cols);
        free(x->lin);
        ids_free(&x->ids);
        arena_free(&x->mem);
    }
    for (i = 0; i < b.n_sources; i++) free(b.sources[i].seen);
    free(b.axes);
    free(b.mats);
    free(b.sources);
    free(b.trees);
    free(b.attrs);
    arena_free(&b.mem);
    free(ready);
    free(reqs);
    free(samples);
    free(bytes.p);
    free(a.name.p);
    return 0;
}
