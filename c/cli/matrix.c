/*
 * matrix.c - the cells of a matrix, with exact values.
 *
 * The library hands out and takes whole matrices as doubles. Here integers
 * keep all 64 bits, and NaN stays apart from a missing cell.
 *
 * How `create` stores a matrix, unless it is told otherwise:
 *   - as float64 when a cell has a decimal point or an exponent, also when all
 *     numbers are whole, and otherwise in the narrowest integer type (spec 7.5);
 *   - sparse when that is estimated to be smaller (spec 10.2);
 *   - as a lower triangle when both sides are the same entries of one axis
 *     and the table is symmetric.
 *
 * SPDX-License-Identifier: MIT
 */
#include "build.h"

#include <stdlib.h>
#include <string.h>

/* ---- reading --------------------------------------------------------------- */

static uint64_t double_bits(double v)
{
    uint64_t b;
    memcpy(&b, &v, sizeof b);
    return b;
}

static double bits_double(uint64_t b)
{
    double v;
    memcpy(&v, &b, sizeof v);
    return v;
}

typedef struct sheet_caps {
    size_t col, bits, tag;
} sheet_caps;

/* Adds a cell unless it is zero. a is NULL when every value is true. */
static void add_cell(sheet *s, sheet_caps *cap, uint32_t col, const moxi_array *a, uint64_t at)
{
    uint8_t tag = V_WHOLE;
    uint64_t bits = 1;
    if (a != NULL) {
        if (!MOXI_IS_VALID(a, at)) {
            tag = V_MISSING;
            bits = 0;
        } else if (a->type == MOXI_BOOL) {
            bits = MOXI_BIT((const uint8_t *)a->data, at);
            if (bits == 0) return;
        } else if (a->type == MOXI_FLOAT64 || a->type == MOXI_FLOAT32) {
            double v = a->type == MOXI_FLOAT64 ? ((const double *)a->data)[at] : (double)((const float *)a->data)[at];
            tag = V_REAL;
            bits = double_bits(v);
            if (bits == 0) return;
        } else {
            whole w = get_int(a->data, a->type, (size_t)at);
            if (w.mag == 0) return;
            tag = w.neg ? V_NEGATIVE : V_WHOLE;
            bits = w.mag;
        }
    }
    GROW(s->col, cap->col, s->n + 1);
    GROW(s->bits, cap->bits, s->n + 1);
    GROW(s->tag, cap->tag, s->n + 1);
    s->col[s->n] = col;
    s->bits[s->n] = bits;
    s->tag[s->n] = tag;
    s->n++;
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

/* Makes a sheet of cells that come in any order. */
static void sheet_make(sheet *s, size_t n_rows, size_t n_cols, size_t n, const uint32_t *row, const uint32_t *col, const uint64_t *bits,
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

/* The number of the row of every cell. */
static uint32_t *rows_of(const sheet *s)
{
    uint32_t *row = (uint32_t *)cli_alloc(s->n, sizeof *row);
    size_t r, i;
    for (r = 0; r < s->n_rows; r++)
        for (i = (size_t)s->offsets[r]; i < s->offsets[r + 1]; i++) row[i] = (uint32_t)r;
    return row;
}

void sheet_transpose(sheet *s)
{
    uint32_t *row = rows_of(s);
    sheet t;
    sheet_make(&t, s->n_cols, s->n_rows, s->n, s->col, row, s->bits, s->tag);
    free(row);
    sheet_free(s);
    *s = t;
}

void sheet_free(sheet *s)
{
    free(s->offsets);
    free(s->col);
    free(s->bits);
    free(s->tag);
    memset(s, 0, sizeof *s);
}

/* Adds the upper triangle to a lower one. */
static void add_mirror(sheet *s)
{
    uint32_t *low = rows_of(s), *row, *col;
    uint64_t *bits;
    uint8_t *tag;
    size_t n = s->n, i, k = n;
    sheet t;
    if (n > SIZE_MAX / 2) die("out of memory");
    row = (uint32_t *)cli_alloc(2 * n, sizeof *row);
    col = (uint32_t *)cli_alloc(2 * n, sizeof *col);
    bits = (uint64_t *)cli_alloc(2 * n, sizeof *bits);
    tag = (uint8_t *)cli_alloc(2 * n, 1);
    for (i = 0; i < n; i++) {
        row[i] = low[i];
        col[i] = s->col[i];
        bits[i] = s->bits[i];
        tag[i] = s->tag[i];
        if (row[i] == col[i]) continue;
        row[k] = col[i];
        col[k] = row[i];
        bits[k] = bits[i];
        tag[k++] = tag[i];
    }
    sheet_make(&t, s->n_rows, s->n_cols, k, row, col, bits, tag);
    free(low);
    free(row);
    free(col);
    free(bits);
    free(tag);
    sheet_free(s);
    *s = t;
}

void sheet_read(moxi_file *m, uint32_t matrix_no, sheet *s)
{
    moxi_matrix x;
    sheet_caps cap = {0, 0, 0};
    uint32_t k;
    size_t r = 0;
    int symmetric;
    moxi_get_matrix(m, matrix_no, &x);
    if (x.n_rows >= CLI_NONE || x.n_cols >= CLI_NONE) die("the matrix is too large");
    symmetric = (x.flags & MOXI_MATRIX_SYMMETRIC) != 0;
    memset(s, 0, sizeof *s);
    s->n_rows = (size_t)x.n_rows;
    s->n_cols = (size_t)x.n_cols;
    s->offsets = (uint64_t *)cli_alloc(s->n_rows + 1, sizeof *s->offsets);
    for (k = 0; k < x.n_chunks; k++) {
        moxi_chunk c;
        moxi_array val, col, off;
        uint64_t i, at = 0;
        int sparse = x.layout == MOXI_LAYOUT_SPARSE;
        moxi_get_chunk(m, x.first_chunk + k, &c);
        memset(&val, 0, sizeof val);
        memset(&col, 0, sizeof col);
        memset(&off, 0, sizeof off);
        if (c.values_array != MOXI_NONE) read_array(m, c.values_array, &val);
        if (sparse) {
            read_array(m, c.indices_array, &col);
            read_array(m, c.offsets_array, &off);
        }
        for (i = 0; i < c.row_count; i++, r++) {
            if (sparse) {
                const uint64_t *o = (const uint64_t *)off.data;
                for (at = o[i]; at < o[i + 1]; at++)
                    add_cell(s, &cap, ((const uint32_t *)col.data)[at], c.values_array != MOXI_NONE ? &val : NULL, at);
            } else {
                size_t width = symmetric ? r + 1 : s->n_cols, j;
                for (j = 0; j < width; j++) add_cell(s, &cap, (uint32_t)j, &val, at++);
            }
            s->offsets[r + 1] = s->n;
        }
        if (c.values_array != MOXI_NONE) moxi_free_array(m, &val);
        if (sparse) {
            moxi_free_array(m, &col);
            moxi_free_array(m, &off);
        }
    }
    if (symmetric) add_mirror(s);
}

void format_cell(char out[NUMBER_TEXT], const sheet *s, size_t i, int is_float32)
{
    whole w;
    if (s->tag[i] == V_MISSING) {
        strcpy(out, "NA");
    } else if (s->tag[i] == V_REAL) {
        if (is_float32) format_float32(out, (float)bits_double(s->bits[i]));
        else format_number(out, bits_double(s->bits[i]));
    } else {
        w.mag = s->bits[i];
        w.neg = s->tag[i] == V_NEGATIVE;
        format_whole(out, w);
    }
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

static size_t row_at(const sheet *s, size_t cell_no)
{
    size_t r = 0;
    while (s->offsets[r + 1] <= cell_no) r++;
    return r;
}

/* Numbers the rows or columns in the order of the axis, or leaves them in the
 * order of the table. Returns whether they need a map. */
static int order_side(const builder *b, side *s)
{
    size_t n_axis = b->axes[s->axis].ids.n, i, k = 0;
    uint32_t *at = (uint32_t *)cli_alloc(n_axis, sizeof *at);
    int all = s->n == n_axis;
    s->final = (uint32_t *)cli_alloc(s->n, sizeof *s->final);
    if (b->from_folder) {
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

static uint32_t add_buffer(builder *b, uint8_t type, const void *data, const uint8_t *ok, size_t n)
{
    moxi_array_spec a;
    uint32_t no;
    memset(&a, 0, sizeof a);
    a.type = type;
    a.child_array = MOXI_NONE;
    a.length = n;
    a.validity = ok;
    a.data = data;
    W(b, moxi_add_array(b->w, &a, &no));
    return no;
}

static uint32_t add_map(builder *b, const side *s)
{
    uint32_t *entry = (uint32_t *)cli_alloc(s->n, sizeof *entry), no;
    size_t i;
    for (i = 0; i < s->n; i++) entry[s->final[i]] = s->entry[i];
    no = add_buffer(b, MOXI_UINT32, entry, NULL, s->n);
    free(entry);
    return no;
}

/* Are both sides of the matrix the same entries in the same order? */
static int same_sides(const matrix *m)
{
    const side *r = &m->side[0], *c = &m->side[1];
    uint32_t *entry;
    size_t i;
    int same = r->axis == c->axis && r->n == c->n;
    if (!same) return 0;
    entry = (uint32_t *)cli_alloc(r->n, sizeof *entry);
    for (i = 0; i < r->n; i++) entry[r->final[i]] = r->entry[i];
    for (i = 0; i < c->n && same; i++) same = entry[c->final[i]] == c->entry[i];
    free(entry);
    return same;
}

/* Are the two halves of the table equal? *bad receives the place of a cell
 * that differs from its mirror image. */
static int same_halves(const sheet *s, size_t bad[2])
{
    uint32_t *row = rows_of(s), *t_row;
    sheet t;
    size_t i;
    int same = 1;
    sheet_make(&t, s->n_cols, s->n_rows, s->n, s->col, row, s->bits, s->tag);
    t_row = rows_of(&t);
    for (i = 0; i < s->n && same; i++) {
        double x = 0, y = 0;
        if (s->tag[i] == V_REAL && t.tag[i] == V_REAL) x = bits_double(s->bits[i]), y = bits_double(t.bits[i]);
        same = t_row[i] == row[i] && t.col[i] == s->col[i] && s->tag[i] == t.tag[i] && (s->bits[i] == t.bits[i] || (x != x && y != y));
        if (!same) bad[0] = row[i], bad[1] = s->col[i];
    }
    free(row);
    free(t_row);
    sheet_free(&t);
    return same;
}

static void keep_lower(sheet *s)
{
    size_t kept = 0, start = 0, r, i;
    for (r = 0; r < s->n_rows; r++) {
        size_t end = (size_t)s->offsets[r + 1];
        for (i = start; i < end && s->col[i] <= r; i++, kept++) {
            s->col[kept] = s->col[i];
            s->bits[kept] = s->bits[i];
            s->tag[kept] = s->tag[i];
        }
        start = end;
        s->offsets[r + 1] = kept;
    }
    s->n = kept;
}

/* The type for values that nobody chose a type for: what the text says, or an
 * integer type when that much is asked for. */
static uint8_t choose_type(const matrix *m, const sheet *s)
{
    uint64_t low = 0, high = 0;
    uint8_t type;
    size_t i;
    if (m->any_real && !m->integers) return MOXI_FLOAT64;
    for (i = 0; i < s->n; i++) {
        whole w;
        if (s->tag[i] == V_MISSING) continue;
        w.neg = s->tag[i] == V_NEGATIVE;
        w.mag = s->bits[i];
        if (s->tag[i] == V_REAL && !double_whole(bits_double(s->bits[i]), &w)) continue; /* convert() finds it */
        if (w.neg && w.mag > low) low = w.mag;
        if (!w.neg && w.mag > high) high = w.mag;
    }
    type = narrowest_int(low, high);
    if (type == 0 && m->integers) die("%s: no integer type holds both the lowest and the highest value of the matrix '%s'", m->path, show(m->name));
    return type != 0 ? type : MOXI_FLOAT64;
}

/* Is this cell zero for a sparse matrix, which cannot keep a sign? */
static int is_zero(const sheet *s, size_t i)
{
    return s->tag[i] != V_MISSING && (s->tag[i] == V_REAL ? bits_double(s->bits[i]) == 0.0 : s->bits[i] == 0);
}

/* Turns every cell into the type that the matrix is stored in, and returns
 * the type. */
static uint8_t convert(const builder *b, const matrix *m, sheet *s)
{
    uint8_t type = m->type != 0 ? m->type : choose_type(m, s);
    int real = type == MOXI_FLOAT64 || type == MOXI_FLOAT32;
    size_t i;
    for (i = 0; i < s->n; i++) {
        whole w;
        double v;
        uint64_t room;
        int good = 1;
        if (s->tag[i] == V_MISSING) continue;
        w.neg = s->tag[i] == V_NEGATIVE;
        w.mag = s->bits[i];
        v = bits_double(s->bits[i]);
        if (real) {
            if (s->tag[i] != V_REAL) good = whole_double(w, &v) || m->type != 0;
            if (type == MOXI_FLOAT32) {
                float narrow;
                if (!to_float32(v, &narrow)) good = 0;
                v = (double)narrow;
            }
        } else {
            if (s->tag[i] == V_REAL) good = double_whole(v, &w);
            good = good && (type == MOXI_BOOL ? !w.neg && w.mag <= 1 : put_int(&room, type, 0, w));
        }
        if (!good) {
            char text[NUMBER_TEXT];
            format_cell(text, s, i, 0);
            if (m->type == 0 && m->integers)
                die("%s: %s (row '%s', column '%s') is not an integer", m->path, text, id_of(b, m, 0, row_at(s, i)), id_of(b, m, 1, s->col[i]));
            if (m->type == 0)
                die("%s: %s (row '%s', column '%s') cannot be kept exactly, because the matrix needs the type float64", m->path, text,
                    id_of(b, m, 0, row_at(s, i)), id_of(b, m, 1, s->col[i]));
            die("%s: %s (row '%s', column '%s') does not fit the type %s", m->path, text, id_of(b, m, 0, row_at(s, i)),
                id_of(b, m, 1, s->col[i]), type_name(type));
        }
        s->tag[i] = real ? V_REAL : w.neg ? V_NEGATIVE : V_WHOLE;
        s->bits[i] = real ? double_bits(v) : w.mag;
    }
    return type;
}

static void store_cell(void *data, uint8_t type, size_t at, const sheet *s, size_t i)
{
    whole w;
    if (type == MOXI_FLOAT64) {
        ((double *)data)[at] = bits_double(s->bits[i]);
    } else if (type == MOXI_FLOAT32) {
        ((float *)data)[at] = (float)bits_double(s->bits[i]);
    } else if (type == MOXI_BOOL) {
        if (s->bits[i] != 0) SET_BIT((uint8_t *)data, at);
    } else {
        w.neg = s->tag[i] == V_NEGATIVE;
        w.mag = s->bits[i];
        put_int(data, type, at, w);
    }
}

/* How a matrix is stored. */
typedef struct form {
    uint32_t matrix_no;
    uint8_t type;
    int sparse, symmetric, store_true;
} form;

/* The number of cells that row r stores. */
static size_t stored_in_row(const sheet *s, size_t r, const form *f)
{
    size_t n = 0, i;
    if (!f->sparse) return f->symmetric ? r + 1 : s->n_cols;
    for (i = (size_t)s->offsets[r]; i < s->offsets[r + 1]; i++) n += !is_zero(s, i);
    return n;
}

/* Writes rows from up to but not including to, which store n cells. */
static void write_chunk(builder *b, const sheet *s, const form *f, size_t from, size_t to, size_t n)
{
    void *data = f->type == MOXI_BOOL ? (void *)bitmap_new(n) : cli_alloc(n, elem_size(f->type));
    uint8_t *ok = bitmap_new(n);
    uint32_t *col = NULL, va = MOXI_NONE, ca = MOXI_NONE, oa = MOXI_NONE;
    uint64_t *off = NULL;
    size_t r, i, at = 0;
    int missing = 0;
    if (f->sparse) {
        col = (uint32_t *)cli_alloc(n, sizeof *col);
        off = (uint64_t *)cli_alloc(to - from + 1, sizeof *off);
    } else {
        for (i = 0; i < n; i++) SET_BIT(ok, i); /* cells that are not listed are zeros */
    }
    for (r = from; r < to; r++) {
        for (i = (size_t)s->offsets[r]; i < s->offsets[r + 1]; i++) {
            size_t to_at = f->sparse ? at : at + s->col[i];
            if (f->sparse && is_zero(s, i)) continue;
            if (s->tag[i] == V_MISSING) {
                missing = 1;
                ok[to_at >> 3] = (uint8_t)(ok[to_at >> 3] & ~(1u << (to_at & 7)));
            } else {
                SET_BIT(ok, to_at);
                store_cell(data, f->type, to_at, s, i);
            }
            if (f->sparse) col[at++] = s->col[i];
        }
        if (f->sparse) off[r - from + 1] = at;
        else at += stored_in_row(s, r, f);
    }
    /* a sparse bool matrix need not say that its cells are true */
    if (!f->sparse || f->type != MOXI_BOOL || missing || f->store_true) va = add_buffer(b, f->type, data, missing ? ok : NULL, n);
    if (f->sparse) {
        ca = add_buffer(b, MOXI_UINT32, col, NULL, n);
        oa = add_buffer(b, MOXI_UINT64, off, NULL, to - from + 1);
    }
    W(b, moxi_add_chunk(b->w, f->matrix_no, to - from, va, ca, oa));
    free(data);
    free(ok);
    free(col);
    free(off);
}

/* The rule of spec 10.2. */
static int sparse_is_smaller(const sheet *s, int symmetric, size_t size)
{
    double rows = (double)s->n_rows, cells = symmetric ? rows * (rows + 1) / 2 : rows * (double)s->n_cols;
    uint64_t n = 0;
    size_t i;
    for (i = 0; i < s->n; i++) n += !is_zero(s, i);
    if (cells * (double)size > 9e15) return 1;
    return n * (size + 4) + 8 * ((uint64_t)s->n_rows + 1) < (uint64_t)cells * size;
}

void write_matrix(builder *b, matrix *m)
{
    uint64_t limit = b->options.chunk_entries != 0 ? b->options.chunk_entries : (uint64_t)1 << 22, total = 0;
    moxi_matrix_spec spec;
    form f;
    sheet s;
    size_t i, r, bad[2] = {0, 0}, from, n;
    int sides, need_map[2];

    memset(&spec, 0, sizeof spec);
    spec.name = m->name;
    spec.name_len = strlen(m->name);
    spec.row_axis = (uint32_t)m->side[0].axis;
    spec.col_axis = (uint32_t)m->side[1].axis;
    for (i = 0; i < 2; i++) need_map[i] = order_side(b, &m->side[i]);
    spec.n_rows = m->side[0].n;
    spec.n_cols = m->side[1].n;
    for (i = 0; i < m->n; i++) {
        m->row[i] = m->side[0].final[m->row[i]];
        m->col[i] = m->side[1].final[m->col[i]];
    }
    sheet_make(&s, m->side[0].n, m->side[1].n, m->n, m->row, m->col, m->bits, m->tag);
    free(m->row);
    free(m->col);
    free(m->bits);
    free(m->tag);

    f.sparse = 0;
    f.store_true = m->store_true;
    sides = same_sides(m) && need_map[0] == need_map[1];
    if (m->symmetric == 1 && !sides) die("%s: a symmetric matrix needs the same identifiers, of one axis, on both sides", m->path);
    f.symmetric = m->symmetric != 0 && sides && same_halves(&s, bad);
    if (m->symmetric == 1 && !f.symmetric)
        die("%s: the matrix is not symmetric: the cell in row '%s', column '%s' or its mirror image differs", m->path, id_of(b, m, 0, bad[0]),
            id_of(b, m, 1, bad[1]));
    if (f.symmetric) keep_lower(&s);
    spec.row_map = need_map[0] ? add_map(b, &m->side[0]) : MOXI_NONE;
    spec.col_map = f.symmetric ? spec.row_map : need_map[1] ? add_map(b, &m->side[1]) : MOXI_NONE; /* spec 10.1 */
    f.type = convert(b, m, &s);
    f.sparse = m->layout != 0 ? m->layout == MOXI_LAYOUT_SPARSE : sparse_is_smaller(&s, f.symmetric, elem_size(f.type));
    spec.symmetric = f.symmetric;
    W(b, moxi_begin_matrix(b->w, &spec, f.type, f.sparse ? MOXI_LAYOUT_SPARSE : MOXI_LAYOUT_DENSE, &f.matrix_no));

    if (m->n_chunk_rows > 0) {
        for (i = 0; i < m->n_chunk_rows && m->chunk_rows[i] > 0 && m->chunk_rows[i] <= s.n_rows - total; i++) total += m->chunk_rows[i];
        if (i < m->n_chunk_rows || total != s.n_rows)
            die("%s: `chunk_rows` in the manifest does not add up to the %lu rows of the matrix '%s'; leave it out to have them divided anew",
                m->path, (unsigned long)s.n_rows, show(m->name));
    }
    for (from = 0, i = 0; from < s.n_rows; from = r, i++) {
        n = stored_in_row(&s, from, &f);
        for (r = from + 1; r < s.n_rows; r++) {
            size_t more = stored_in_row(&s, r, &f);
            if (m->n_chunk_rows > 0 ? r - from >= m->chunk_rows[i] : n + more > limit) break;
            n += more;
        }
        write_chunk(b, &s, &f, from, r, n);
    }
    sheet_free(&s);
}
