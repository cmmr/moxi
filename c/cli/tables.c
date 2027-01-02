/*
 * tables.c - the objects of a file as plain tables of text.
 *
 * Every table has one line with the names of its columns and then a line for each row. NA is what is
 * missing, so text that is empty or NA stands in double quotes, as does text with a separator, a line
 * break, blanks around it or a quote mark at its beginning. Types are not in the tables; moxi.tsv of a
 * folder has them (folder.c).
 *
 * SPDX-License-Identifier: MIT
 */
#include "cli.h"

#include <stdlib.h>
#include <string.h>

static void put_word(strbuf *b, const char *s) { buf_put(b, s, strlen(s)); }

static void put_first_cell(FILE *out, moxi_str s, int sep)
{
    /* a leading # would make the row a comment, and the others the file one of JSON or a tree */
    put_cell(out, s.ptr, s.len, sep, s.len > 0 && memchr("#{([", s.ptr[0], 4) != NULL);
}

/* ---- names of columns ---------------------------------------------------------- */

static int has_field_like(moxi_file *m, uint8_t owner_type, uint32_t owner, const strbuf *name)
{
    uint32_t first, n, i;
    moxi_field f;
    moxi_fields_of(m, owner_type, owner, &first, &n);
    for (i = first; i < first + n; i++)
        if (moxi_get_field(m, i, &f) == MOXI_OK && moxi_same_name(f.name.ptr, f.name.len, name->p, name->n)) return 1;
    return 0;
}

/* Adds _1, _2 and so on, until no field of the owner has the name. */
static void make_free(strbuf *name, moxi_file *m, uint8_t owner_type, uint32_t owner)
{
    const size_t n = name->n;
    char number[24];
    unsigned long i;
    for (i = 1; has_field_like(m, owner_type, owner, name); i++) {
        sprintf(number, "_%lu", i);
        name->n = n;
        put_word(name, number);
    }
}

void name_label(strbuf *name, moxi_file *m, uint8_t owner_type, uint32_t owner)
{
    name->n = 0;
    put_word(name, owner_type == MOXI_OWNER_HISTORY ? "step" : "id");
    make_free(name, m, owner_type, owner);
}

void name_reasons(strbuf *name, moxi_file *m, uint8_t owner_type, uint32_t owner, moxi_str field)
{
    name->n = 0;
    buf_put(name, field.ptr, field.len);
    put_word(name, " (reason)");
    make_free(name, m, owner_type, owner);
}

void put_reason_type(strbuf *to, moxi_file *m, const moxi_field *f)
{
    put_word(to, "reason(");
    put_item(to, f->name.ptr, f->name.len);
    buf_char(to, ';');
    put_type(to, m, f->reason_array);
    buf_char(to, ')');
}

/* ---- fields --------------------------------------------------------------------- */

uint32_t *read_map(moxi_file *m, uint32_t array_no, uint64_t n)
{
    uint32_t *v = (uint32_t *)cli_alloc((size_t)n, sizeof *v), i;
    moxi_array a;
    if (array_no == MOXI_NONE) {
        for (i = 0; i < n; i++) v[i] = i;
        return v;
    }
    read_array(m, array_no, &a);
    if (n > 0) memcpy(v, a.data, (size_t)n * sizeof *v);
    moxi_free_array(m, &a);
    return v;
}

void owner_open(moxi_file *m, uint8_t owner_type, uint32_t owner, const uint8_t *chosen, owner_table *t)
{
    uint32_t first, count, i, axis_no = owner;
    memset(t, 0, sizeof *t);
    moxi_fields_of(m, owner_type, owner, &first, &count);
    if (owner_type == MOXI_OWNER_MATRIX_ROWS || owner_type == MOXI_OWNER_MATRIX_COLS) {
        moxi_matrix x;
        const int rows = owner_type == MOXI_OWNER_MATRIX_ROWS;
        moxi_get_matrix(m, owner, &x);
        axis_no = rows ? x.row_axis : x.col_axis;
        t->n = rows ? x.n_rows : x.n_cols;
        t->map = read_map(m, rows ? x.row_map : x.col_map, t->n);
    }
    t->axis = axis_no;
    t->has_ids = owner_type != MOXI_OWNER_HISTORY;
    if (t->has_ids) {
        moxi_axis x;
        moxi_get_axis(m, axis_no, &x);
        values_open(m, x.ids_array, &t->ids);
        if (t->map == NULL) t->n = x.length;
    } else if (count > 0) {
        moxi_field f;
        moxi_array_info a;
        moxi_get_field(m, first, &f);
        moxi_get_array(m, f.array, &a);
        t->n = a.length;
    }
    t->col = (owner_column *)cli_alloc(count, sizeof *t->col);
    for (i = first; i < first + count; i++) {
        owner_column *c = &t->col[t->n_cols];
        if (chosen != NULL && !chosen[i]) continue;
        moxi_get_field(m, i, &c->field);
        values_open(m, c->field.array, &c->v);
        c->has_reasons = c->field.reason_array != MOXI_NONE;
        if (c->has_reasons) values_open(m, c->field.reason_array, &c->why);
        t->n_cols++;
    }
}

void owner_close(moxi_file *m, owner_table *t)
{
    uint32_t j;
    for (j = 0; j < t->n_cols; j++) {
        values_close(m, &t->col[j].v);
        if (t->col[j].has_reasons) values_close(m, &t->col[j].why);
    }
    if (t->has_ids) values_close(m, &t->ids);
    free(t->col);
    free(t->map);
    memset(t, 0, sizeof *t);
}

moxi_str owner_id(const owner_table *t, uint64_t i) { return values_str(&t->ids, t->map != NULL ? t->map[i] : i); }

static void put_field_cell(FILE *out, const values *v, uint64_t i, int sep, strbuf *work)
{
    putc(sep, out);
    work->n = 0;
    buf_put(work, "", 0);
    if (put_value(work, v, i)) put_cell(out, work->p, work->n, sep, 0);
    else fputs("NA", out);
}

void write_fields_table(moxi_file *m, FILE *out, uint8_t owner_type, uint32_t owner, int sep, const uint8_t *chosen)
{
    owner_table t;
    strbuf text = {NULL, 0, 0};
    uint64_t i;
    uint32_t j;
    owner_open(m, owner_type, owner, chosen, &t);
    name_label(&text, m, owner_type, owner);
    fwrite(text.p, 1, text.n, out);
    for (j = 0; j < t.n_cols; j++) {
        const moxi_str name = t.col[j].field.name;
        putc(sep, out);
        put_cell(out, name.ptr, name.len, sep, 0);
        if (!t.col[j].has_reasons) continue;
        name_reasons(&text, m, owner_type, owner, name);
        putc(sep, out);
        put_cell(out, text.p, text.n, sep, 0);
    }
    putc('\n', out);
    for (i = 0; i < t.n; i++) {
        if (t.has_ids) put_first_cell(out, owner_id(&t, i), sep);
        else fprintf(out, "%" PRIu64, i + 1);
        for (j = 0; j < t.n_cols; j++) {
            put_field_cell(out, &t.col[j].v, i, sep, &text);
            if (t.col[j].has_reasons) put_field_cell(out, &t.col[j].why, i, sep, &text);
        }
        putc('\n', out);
    }
    owner_close(m, &t);
    free(text.p);
}

/* ---- matrices ------------------------------------------------------------------- */

int samples_side(moxi_file *m, uint32_t matrix_no)
{
    moxi_matrix x;
    moxi_get_matrix(m, matrix_no, &x);
    return (x.row_axis == 0) == (x.col_axis == 0) ? -1 : x.row_axis == 0 ? 0 : 1;
}

void table_open_matrix(moxi_file *m, uint32_t no, int flip, matrix_table *t)
{
    moxi_matrix x;
    uint32_t axis_no[2];
    int k;
    memset(t, 0, sizeof *t);
    moxi_get_matrix(m, no, &x);
    sheet_read(m, no, 0, MOXI_ALL, flip, &t->s);
    axis_no[flip] = x.row_axis;
    axis_no[!flip] = x.col_axis;
    t->map[flip] = read_map(m, x.row_map, x.n_rows);
    t->map[!flip] = read_map(m, x.col_map, x.n_cols);
    for (k = 0; k < 2; k++) {
        t->axis[k] = axis_no[k];
        moxi_get_axis(m, axis_no[k], &t->ax[k]);
        values_open(m, t->ax[k].ids_array, &t->ids[k]);
    }
}

void table_close_matrix(moxi_file *m, matrix_table *t)
{
    int k;
    for (k = 0; k < 2; k++) {
        values_close(m, &t->ids[k]);
        free(t->map[k]);
    }
    sheet_free(m, &t->s);
}

moxi_str matrix_id(const matrix_table *t, int side, uint64_t i) { return values_str(&t->ids[side], t->map[side][i]); }

void name_long(const matrix_table *t, strbuf name[3])
{
    int k, j;
    for (k = 0; k < 3; k++) {
        char number[24];
        unsigned long i;
        size_t n;
        name[k].n = 0;
        if (k < 2) buf_put(&name[k], t->ax[k].name.ptr, t->ax[k].name.len);
        else put_word(&name[k], "value");
        n = name[k].n;
        for (i = 2;; i++) {
            for (j = 0; j < k && !moxi_same_name(name[j].p, name[j].n, name[k].p, name[k].n); j++) {}
            if (j == k) break;
            sprintf(number, "_%lu", i);
            name[k].n = n;
            put_word(&name[k], number);
        }
    }
}

void each_cell(const sheet *s, int cover, cell_fn *f, void *ctx)
{
    const uint64_t *off = s->sparse.offsets;
    const char *const rest = s->sparse.implicit_missing ? NULL : "0";
    uint8_t *seen;
    char num[NUMBER_TEXT];
    uint64_t r, c, i;
    if (off == NULL) {
        for (r = 0; r < s->n_rows; r++)
            for (c = 0; c < s->n_cols; c++) f(ctx, r, c, sheet_cell(s, r * s->n_cols + c, num));
        return;
    }
    seen = (uint8_t *)cli_alloc((size_t)s->n_cols, 1);
    for (r = 0; r < s->n_rows; r++) { /* (compressed rows of the sheet, also when it is turned) */
        for (i = off[r]; i < off[r + 1]; i++) {
            seen[s->sparse.indices[i]] = 1;
            f(ctx, r, s->sparse.indices[i], sheet_cell(s, i, num));
        }
        if (cover && off[r] == off[r + 1] && s->n_cols > 0) f(ctx, r, 0, rest), seen[0] = 1;
    }
    for (c = 0; cover && c < s->n_cols && s->n_rows > 0; c++)
        if (!seen[c]) f(ctx, 0, c, rest);
    free(seen);
}

typedef struct long_out {
    FILE *out;
    const matrix_table *t;
    int sep;
} long_out;

static void put_long_line(void *ctx, uint64_t r, uint64_t c, const char *text)
{
    const long_out *o = (const long_out *)ctx;
    const moxi_str col = matrix_id(o->t, 1, c);
    put_first_cell(o->out, matrix_id(o->t, 0, r), o->sep);
    putc(o->sep, o->out);
    put_cell(o->out, col.ptr, col.len, o->sep, 0);
    putc(o->sep, o->out);
    fputs(text != NULL ? text : "NA", o->out);
    putc('\n', o->out);
}

void write_matrix_table(moxi_file *m, FILE *out, uint32_t matrix_no, int shape, int flip, int cover, int sep)
{
    matrix_table t;
    uint64_t r, j;
    table_open_matrix(m, matrix_no, flip, &t);
    if (shape == IS_LONG) {
        strbuf name[3];
        long_out o;
        int k;
        memset(name, 0, sizeof name);
        name_long(&t, name);
        for (k = 0; k < 3; k++) {
            moxi_str s;
            s.ptr = name[k].p;
            s.len = (uint32_t)name[k].n;
            if (k > 0) putc(sep, out), put_cell(out, s.ptr, s.len, sep, 0);
            else put_first_cell(out, s, sep);
            free(name[k].p);
        }
        putc('\n', out);
        o.out = out;
        o.t = &t;
        o.sep = sep;
        each_cell(&t.s, cover, put_long_line, &o);
    } else {
        put_first_cell(out, t.ax[0].name, sep);
        for (j = 0; j < t.s.n_cols; j++) {
            const moxi_str id = matrix_id(&t, 1, j);
            putc(sep, out);
            put_cell(out, id.ptr, id.len, sep, 0);
        }
        putc('\n', out);
        for (r = 0; r < t.s.n_rows; r++) {
            put_first_cell(out, matrix_id(&t, 0, r), sep);
            put_row(out, &t.s, r, sep);
            putc('\n', out);
        }
    }
    table_close_matrix(m, &t);
}
