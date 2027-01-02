/*
 * matrix.c - matrices on their way to and from text.
 *
 * The library chooses how a matrix is stored: the narrowest integer type, dense
 * or sparse, and the chunks. What is left to `create` is what only text has:
 *   - whether the cells are integers. They are floating-point numbers when a cell
 *     has a decimal point or an exponent, also when all of them are whole;
 *   - the order of the rows and columns, by the axes;
 *   - whether both sides are the same entries of one axis and the table is
 *     symmetric, so that a triangle will do;
 *   - a message that names the row and column of a cell that does not fit.
 *
 * SPDX-License-Identifier: MIT
 */
#include "build.h"

#include <stdlib.h>
#include <string.h>

/* ---- reading --------------------------------------------------------------- */

void sheet_read(moxi_file *m, uint32_t matrix_no, uint64_t first, uint64_t n, int flip, sheet *s)
{
    moxi_matrix x;
    int rc;
    memset(s, 0, sizeof *s);
    moxi_get_matrix(m, matrix_no, &x);
    if (n == MOXI_ALL) n = x.n_rows - first;
    s->n_rows = flip ? x.n_cols : n;
    s->n_cols = flip ? n : x.n_cols;
    s->sparse.by_column = s->dense.by_column = flip;
    if ((x.flags & MOXI_MATRIX_SPARSE) != 0) {
        rc = moxi_read_matrix_sparse(m, matrix_no, first, n, &s->sparse);
        s->type = s->sparse.type;
        s->values = s->sparse.values;
        s->validity = s->sparse.validity;
    } else {
        s->type = x.elem_type == MOXI_BOOL ? MOXI_UINT8 : x.elem_type;
        if (s->n_cols > 0 && s->n_rows > SIZE_MAX / 8 / s->n_cols) die("the matrix is too large");
        s->values = s->dense.data = cli_alloc((size_t)(s->n_rows * s->n_cols), elem_size(s->type));
        s->validity = s->dense.validity = bitmap_new((size_t)(s->n_rows * s->n_cols));
        rc = moxi_read_matrix_dense(m, matrix_no, first, n, &s->dense);
    }
    if (rc != MOXI_OK) die("cannot read the file: %s", moxi_errmsg(m));
}

void sheet_free(moxi_file *m, sheet *s)
{
    moxi_free_sparse(m, &s->sparse);
    free(s->dense.data);
    free(s->dense.validity);
    memset(s, 0, sizeof *s);
}

static void format_cell(char out[NUMBER_TEXT], const void *values, const uint8_t *validity, uint8_t type, uint64_t i)
{
    if (validity != NULL && !MOXI_BIT(validity, i)) strcpy(out, "NA");
    else if (type == MOXI_FLOAT64) format_number(out, ((const double *)values)[i]);
    else if (type == MOXI_FLOAT32) format_float32(out, ((const float *)values)[i]);
    else format_whole(out, get_int(values, type, (size_t)i));
}

const char *sheet_cell(const sheet *s, uint64_t i, char num[NUMBER_TEXT])
{
    if (s->validity != NULL && !MOXI_BIT(s->validity, i)) return NULL;
    format_cell(num, s->values, NULL, s->type, i);
    return num;
}

void put_row(FILE *out, const sheet *s, uint64_t row, int sep)
{
    char num[NUMBER_TEXT];
    const uint64_t *off = s->sparse.offsets;
    uint64_t j, at = off != NULL ? off[row] : row * s->n_cols;
    for (j = 0; j < s->n_cols; j++) {
        putc(sep, out);
        if (off != NULL && (at == off[row + 1] || s->sparse.indices[at] != j)) {
            fputs(s->sparse.implicit_missing ? "NA" : "0", out);
            continue;
        }
        format_cell(num, s->values, s->validity, s->type, at++);
        fputs(num, out);
    }
}

/* ---- the cells of a table, row by row --------------------------------------- */

/* Compressed rows. Until the cells have one type, a cell is a tag and a
 * magnitude or the bytes of a double; see V_WHOLE and its like. */
typedef struct grid {
    size_t n_rows, n_cols, n;
    uint64_t *offsets; /* n_rows + 1 */
    uint32_t *col;
    uint64_t *bits;
    uint8_t *tag;
} grid;

static double bits_double(uint64_t b)
{
    double v;
    memcpy(&v, &b, sizeof v);
    return v;
}

/* Puts entries into the order of their keys, keeping the order of equal ones.
 * offsets has n_keys + 2 elements; afterwards entries offsets[k] up to
 * offsets[k + 1] have key k. */
static void sort_by(const uint32_t *key, const size_t *order, size_t *next, size_t n, uint64_t *offsets, size_t n_keys)
{
    size_t i;
    memset(offsets, 0, (n_keys + 2) * sizeof *offsets);
    for (i = 0; i < n; i++) offsets[(size_t)key[i] + 2]++;
    for (i = 2; i < n_keys + 2; i++) offsets[i] += offsets[i - 1];
    for (i = 0; i < n; i++) {
        size_t e = order != NULL ? order[i] : i;
        next[(size_t)offsets[(size_t)key[e] + 1]++] = e;
    }
}

/* Makes a grid of cells that come in any order. */
static void grid_make(grid *s, size_t n_rows, size_t n_cols, size_t n, const uint32_t *row, const uint32_t *col, const uint64_t *bits,
                      const uint8_t *tag)
{
    size_t *one = (size_t *)cli_alloc(n, sizeof *one), *two = (size_t *)cli_alloc(n, sizeof *two), i;
    memset(s, 0, sizeof *s);
    s->n_rows = n_rows;
    s->n_cols = n_cols;
    s->n = n;
    s->offsets = (uint64_t *)cli_alloc((n_rows > n_cols ? n_rows : n_cols) + 3, sizeof *s->offsets);
    sort_by(col, NULL, one, n, s->offsets, n_cols);
    sort_by(row, one, two, n, s->offsets, n_rows);
    free(one);
    s->col = (uint32_t *)cli_alloc(n, sizeof *s->col);
    s->bits = (uint64_t *)cli_alloc(n, sizeof *s->bits);
    s->tag = (uint8_t *)cli_alloc(n, 1);
    for (i = 0; i < n; i++) {
        s->col[i] = col[two[i]];
        s->bits[i] = bits[two[i]];
        s->tag[i] = tag[two[i]];
    }
    free(two);
}

static void grid_free(grid *s)
{
    free(s->offsets);
    free(s->col);
    free(s->bits);
    free(s->tag);
}

/* The number of the row of every cell. */
static uint32_t *rows_of(const grid *s)
{
    uint32_t *row = (uint32_t *)cli_alloc(s->n, sizeof *row);
    size_t r, i;
    for (r = 0; r < s->n_rows; r++)
        for (i = (size_t)s->offsets[r]; i < s->offsets[r + 1]; i++) row[i] = (uint32_t)r;
    return row;
}

/* Are the two halves of the table equal? *bad receives the place of a cell
 * that differs from its mirror image. */
static int same_halves(const grid *s, size_t bad[2])
{
    uint32_t *row = rows_of(s), *t_row;
    grid t;
    size_t i;
    int same = 1;
    grid_make(&t, s->n_cols, s->n_rows, s->n, s->col, row, s->bits, s->tag);
    t_row = rows_of(&t);
    for (i = 0; i < s->n && same; i++) {
        double x = 0, y = 0;
        if (s->tag[i] == V_REAL && t.tag[i] == V_REAL) x = bits_double(s->bits[i]), y = bits_double(t.bits[i]);
        same = t_row[i] == row[i] && t.col[i] == s->col[i] && s->tag[i] == t.tag[i] && (s->bits[i] == t.bits[i] || (x != x && y != y));
        if (!same) bad[0] = row[i], bad[1] = s->col[i];
    }
    free(row);
    free(t_row);
    grid_free(&t);
    return same;
}

/* ---- writing --------------------------------------------------------------- */

/* The identifier of a row (which 0) or column (1), by its final number. */
static const char *id_of(const builder *b, const matrix *m, int which, size_t final)
{
    const side *s = &m->side[which];
    size_t i;
    for (i = 0; i < s->n; i++)
        if (s->final[i] == final) return show(b->axes[s->axis].ids.id[s->entry[i]]);
    return "?";
}

/* Numbers the rows or columns in the order of the axis, or leaves them in the
 * order of the table. Returns whether they need a map. */
static int order_side(const builder *b, side *s, int as_is)
{
    size_t n_axis = b->axes[s->axis].ids.n, i, k = 0;
    uint32_t *at = (uint32_t *)cli_alloc(n_axis, sizeof *at);
    int all = s->n == n_axis;
    s->final = (uint32_t *)cli_alloc(s->n, sizeof *s->final);
    if (as_is) {
        for (i = 0; i < s->n; i++) {
            s->final[i] = (uint32_t)i;
            all &= s->entry[i] == i;
        }
    } else {
        for (i = 0; i < s->n; i++) at[s->entry[i]] = 1;
        for (i = 0; i < n_axis; i++)
            if (at[i]) at[i] = (uint32_t)k++;
        for (i = 0; i < s->n; i++) s->final[i] = at[s->entry[i]];
    }
    free(at);
    return !all || s->map;
}

/* The axis entry of each row or column, in the final order. */
static uint32_t *entries_of(const side *s)
{
    uint32_t *entry = (uint32_t *)cli_alloc(s->n, sizeof *entry);
    size_t i;
    for (i = 0; i < s->n; i++) entry[s->final[i]] = s->entry[i];
    return entry;
}

static uint32_t add_map(builder *b, const side *s)
{
    uint32_t *entry = entries_of(s), no;
    moxi_values v;
    memset(&v, 0, sizeof v);
    v.data = entry;
    v.type = v.store = MOXI_UINT32;
    W(b, moxi_add_values(b->w, &v, s->n, MOXI_L_NONE, 0, &no));
    free(entry);
    return no;
}

/* Are both sides of the matrix the same entries in the same order? */
static int same_sides(const matrix *m)
{
    const side *r = &m->side[0], *c = &m->side[1];
    uint32_t *a, *b;
    int same = r->axis == c->axis && r->n == c->n;
    if (!same) return 0;
    a = entries_of(r);
    b = entries_of(c);
    same = r->n == 0 || memcmp(a, b, r->n * sizeof *a) == 0;
    free(a);
    free(b);
    return same;
}

/* Says which cell cannot be stored. what is the end of the message. */
CLI_NORETURN static void bad_cell(const builder *b, const matrix *m, const grid *s, size_t i, const char *what, const char *type)
{
    char text[NUMBER_TEXT];
    size_t r = 0;
    whole w;
    w.mag = s->bits[i];
    w.neg = s->tag[i] == V_NEGATIVE;
    if (s->tag[i] == V_REAL) format_number(text, bits_double(s->bits[i]));
    else format_whole(text, w);
    while (s->offsets[r + 1] <= i) r++;
    die("%s: %s (row '%s', column '%s') %s%s", m->path, text, id_of(b, m, 0, r), id_of(b, m, 1, s->col[i]), what, type);
}

/* Gives all cells one type in memory: int64 or uint64 for integers and double for
 * others. The library makes the stored type of it. The memory of *v is to be freed. */
static void hold(const builder *b, const matrix *m, const grid *s, moxi_values *v)
{
    uint64_t *data = (uint64_t *)cli_alloc(s->n, sizeof *data);
    uint8_t *ok = bitmap_new(s->n);
    int real = m->type == MOXI_FLOAT64 || m->type == MOXI_FLOAT32 || (m->type == 0 && m->any_real && !m->integers);
    size_t i, bad;
    memset(v, 0, sizeof *v);
    v->store = m->type;
    for (i = 0; i < s->n; i++)
        if (s->tag[i] != V_MISSING) SET_BIT(ok, i);
    if (!real) {
        whole *w = (whole *)cli_alloc(s->n, sizeof *w);
        for (i = 0; i < s->n; i++) {
            w[i].mag = s->bits[i];
            w[i].neg = s->tag[i] == V_NEGATIVE;
            if (s->tag[i] != V_REAL || double_whole(bits_double(s->bits[i]), &w[i])) continue;
            if (m->type == 0) bad_cell(b, m, s, i, "is not an integer", "");
            bad_cell(b, m, s, i, "does not fit the type ", moxi_type_name(m->type));
        }
        v->type = hold_wholes(w, ok, s->n, m->type, data, &bad);
        free(w);
        if (v->type == 0 && m->type != 0) bad_cell(b, m, s, bad, "does not fit the type ", moxi_type_name(m->type));
        if (v->type == 0 && m->integers) die("%s: no integer type holds both the lowest and the highest value of the matrix `%s`", m->path, show(m->name));
        real = v->type == 0; /* floating point has room for them, if perhaps not for every digit */
    }
    if (real) {
        v->type = MOXI_FLOAT64;
        for (i = 0; i < s->n; i++) {
            double x = bits_double(s->bits[i]);
            float narrow;
            whole w;
            if (s->tag[i] == V_MISSING) continue;
            w.mag = s->bits[i];
            w.neg = s->tag[i] == V_NEGATIVE;
            if (s->tag[i] != V_REAL && !whole_double(w, &x) && m->type == 0)
                bad_cell(b, m, s, i, "cannot be kept exactly, because the matrix needs the type float64", "");
            if (m->type == MOXI_FLOAT32) {
                if (!to_float32(x, &narrow)) bad_cell(b, m, s, i, "does not fit the type ", moxi_type_name(m->type));
                x = (double)narrow;
            }
            memcpy(&data[i], &x, sizeof x);
        }
    }
    v->data = data;
    v->validity = ok;
}

void write_matrix(builder *b, matrix *m)
{
    moxi_matrix_spec spec;
    moxi_cells c;
    grid s;
    uint64_t total = 0;
    size_t i, bad[2] = {0, 0};
    int rc, sides, need_map[2];

    memset(&spec, 0, sizeof spec);
    spec.name = m->name;
    spec.name_len = strlen(m->name);
    spec.row_axis = (uint32_t)m->side[0].axis;
    spec.col_axis = (uint32_t)m->side[1].axis;
    for (i = 0; i < 2; i++) need_map[i] = order_side(b, &m->side[i], m->as_is && !m->is_long);
    spec.n_rows = m->side[0].n;
    spec.n_cols = m->side[1].n;
    for (i = 0; i < m->n; i++) {
        m->row[i] = m->side[0].final[m->row[i]];
        m->col[i] = m->side[1].final[m->col[i]];
    }
    grid_make(&s, m->side[0].n, m->side[1].n, m->n, m->row, m->col, m->bits, m->tag);
    free(m->row);
    free(m->col);
    free(m->bits);
    free(m->tag);

    sides = same_sides(m) && need_map[0] == need_map[1];
    if (m->symmetric == 1 && !sides) die("%s: a symmetric matrix needs the same identifiers, of one axis, on both sides", m->path);
    spec.symmetric = m->symmetric != 0 && sides && same_halves(&s, bad);
    if (m->symmetric == 1 && !spec.symmetric)
        die("%s: the matrix is not symmetric: the cell in row '%s', column '%s' or its mirror image differs", m->path, id_of(b, m, 0, bad[0]),
            id_of(b, m, 1, bad[1]));
    for (i = 0; i < m->n_chunk_rows && m->chunk_rows[i] > 0 && m->chunk_rows[i] <= s.n_rows - total; i++) total += m->chunk_rows[i];
    if (m->n_chunk_rows > 0 && (i < m->n_chunk_rows || total != s.n_rows))
        die("%s: `chunk-rows=` in moxi.tsv does not add up to the %lu rows of the matrix `%s`; leave it out to have them divided anew",
            m->path, (unsigned long)s.n_rows, show(m->name));

    memset(&c, 0, sizeof c);
    hold(b, m, &s, &c.values);
    c.offsets = s.offsets;
    c.offsets_type = MOXI_UINT64;
    c.indices = s.col;
    c.indices_type = MOXI_UINT32;
    c.n_entries = s.n;
    c.layout = m->layout;
    c.implicit = m->implicit;
    c.keep_true = m->store_true;
    c.chunk_rows = m->n_chunk_rows > 0 ? m->chunk_rows : NULL;
    c.n_chunks = (uint32_t)m->n_chunk_rows;
    spec.row_map = need_map[0] ? add_map(b, &m->side[0]) : MOXI_NONE;
    spec.col_map = need_map[1] && !spec.symmetric ? add_map(b, &m->side[1]) : MOXI_NONE;
    rc = moxi_write_matrix(b->w, &spec, &c, NULL);
    if (rc == MOXI_E_RANGE) bad_cell(b, m, &s, first_misfit(&c.values, s.n), "does not fit the type ", moxi_type_name(m->type));
    W(b, rc);
    free((void *)c.values.data);
    free((void *)c.values.validity);
    grid_free(&s);
}
