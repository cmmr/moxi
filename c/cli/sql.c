/*
 * sql.c - a dataset as SQL statements that make a database of it.
 *
 * One script serves SQLite, DuckDB and PostgreSQL. What that asks for:
 *
 *   - Types are TEXT, BIGINT, DOUBLE PRECISION, BOOLEAN, DATE and TIMESTAMP, which SQLite takes for
 *     hints. Integers from 2^63 on make a column NUMERIC(20, 0). Dates outside of the years 1 to 9999
 *     make one TEXT.
 *   - Names stand in double quotes, and no two tables, and no two columns of a table, differ only by
 *     letter case. PostgreSQL cuts a name after 63 bytes, so longer ones are cut here, and get a number
 *     when that makes them equal. SQLite keeps names that begin with sqlite_ for itself, and PostgreSQL
 *     has xmin and a few others in every table and calls indexes TABLE_pkey.
 *   - NaN and the infinities are text in quotes, which SQLite stores as text and the others as numbers.
 *   - A foreign key points to a table that the script has filled before. DuckDB does not find a key
 *     that the same statement adds, so a ref to its own axis has no foreign key, and neither has the
 *     parent of a node, nor the last ref of a circle of axes.
 *   - PostgreSQL takes 1,600 columns, and rows of 8,160 bytes, which hold about 1,000 numbers. SQLite
 *     takes 2,000 columns.
 *   - Statements are short, since SQLite refuses one of more than 1,000,000 bytes.
 *
 * SPDX-License-Identifier: MIT
 */
#include "cli.h"

#include <stdlib.h>
#include <string.h>

enum { LONGEST_NAME = 63, MOST_COLUMNS = 1600, MOST_NUMBERS = 1000, ROWS_AT_ONCE = 500, BYTES_AT_ONCE = 100000 };

static void put_word(strbuf *b, const char *s) { buf_put(b, s, strlen(s)); }

/* ---- names ----------------------------------------------------------------- */

static void fold(strbuf *to, const char *s, size_t n)
{
    size_t i;
    to->n = 0;
    buf_put(to, "", 0);
    for (i = 0; i < n; i++) buf_char(to, s[i] >= 'A' && s[i] <= 'Z' ? (char)(s[i] + ('a' - 'A')) : s[i]);
}

static int starts(const strbuf *s, const char *with) { return strncmp(s->p, with, strlen(with)) == 0; }

static int is_system_column(const char *name)
{
    static const char *const names[] = {"tableoid", "xmin", "cmin", "xmax", "cmax", "ctid", NULL};
    int k;
    for (k = 0; names[k] != NULL && strcmp(names[k], name) != 0; k++) {}
    return names[k] != NULL;
}

/* Can a table, or a column, have this name as it is? */
static int is_good(const char *s, size_t n, int is_table)
{
    strbuf low = {NULL, 0, 0};
    int good;
    fold(&low, s, n);
    good = n <= LONGEST_NAME && (is_table ? !starts(&low, "sqlite_") && (n < 5 || strcmp(low.p + n - 5, "_pkey") != 0) : !is_system_column(low.p));
    free(low.p);
    return good;
}

/* Takes the name, or the first one like it that is free. */
static void take_name(idset *taken, strbuf *to, const char *s, size_t n, int is_table)
{
    strbuf low = {NULL, 0, 0}, base = {NULL, 0, 0};
    unsigned long k;
    fold(&low, s, n);
    if (is_table && starts(&low, "sqlite_")) put_word(&base, "moxi_");
    buf_put(&base, s, n);
    for (k = 1;; k++) {
        char number[24] = "";
        size_t keep = base.n, before = taken->n;
        if (k > 1) sprintf(number, "_%lu", k);
        if (keep + strlen(number) > LONGEST_NAME)
            for (keep = LONGEST_NAME - strlen(number); keep > 0 && ((unsigned char)base.p[keep] & 0xC0) == 0x80; keep--) {}
        to->n = 0;
        buf_put(to, base.p, keep);
        put_word(to, number);
        if (!is_good(to->p, to->n, is_table)) continue;
        fold(&low, to->p, to->n);
        ids_add(taken, low.p);
        if (taken->n > before) break;
    }
    free(low.p);
    free(base.p);
}

/* ---- statements ------------------------------------------------------------- */

typedef struct script {
    const selection *s;
    moxi_file *m;
    FILE *out;
    idset tables;
    strbuf *axis, *matrix, *side, *tree; /* the names of tables, by the numbers of their objects */
    strbuf *key;                         /* of each axis: its column of identifiers */
    uint8_t *axis_done;
    strbuf notes, attributes; /* rows of moxi_attributes about the script; and the name of that table */
    size_t n_notes;
    /* the INSERT that is being written */
    strbuf table;
    size_t rows, bytes;
} script;

static void put_quoted(strbuf *to, const char *s, size_t n, char quote)
{
    size_t i;
    buf_char(to, quote);
    for (i = 0; i < n; i++) {
        if (s[i] == quote) buf_char(to, quote);
        buf_char(to, s[i]);
    }
    buf_char(to, quote);
}

static void put_name(strbuf *to, const strbuf *name) { put_quoted(to, name->p, name->n, '"'); }

static void put_text(strbuf *to, moxi_str s)
{
    if (s.ptr == NULL) put_word(to, "NULL");
    else put_quoted(to, s.ptr, s.len, '\'');
}

static void send(script *q, strbuf *text)
{
    fwrite(text->p, 1, text->n, q->out);
    text->n = 0;
}

static void begin_rows(script *q, const strbuf *table)
{
    q->table.n = 0;
    put_name(&q->table, table);
    q->rows = q->bytes = 0;
}

/* A row is what stands between the parentheses. */
static void put_row_of(script *q, strbuf *row)
{
    if (q->rows == ROWS_AT_ONCE || (q->rows > 0 && q->bytes + row->n > BYTES_AT_ONCE)) {
        fputs(";\n", q->out);
        q->rows = q->bytes = 0;
    }
    if (q->rows == 0) fprintf(q->out, "INSERT INTO %s VALUES\n(", q->table.p);
    else fputs(",\n(", q->out);
    q->rows++;
    q->bytes += row->n + 4;
    send(q, row);
    putc(')', q->out);
}

static void end_rows(script *q)
{
    if (q->rows > 0) fputs(";\n", q->out);
}

/* A row of moxi_attributes that this script adds. Empty texts are NULL. */
static void note(script *q, const char *kind, moxi_str object, moxi_str field, const char *key, const char *type, const char *value, size_t n)
{
    strbuf *to = &q->notes;
    moxi_str s;
    if (q->n_notes++ > 0) buf_char(to, '\0'); /* (no text has a zero byte) */
    put_word(to, "'");
    put_word(to, kind);
    put_word(to, "', ");
    put_text(to, object);
    put_word(to, ", ");
    if (field.len == 0) field.ptr = NULL;
    put_text(to, field);
    put_word(to, ", '");
    put_word(to, key);
    put_word(to, "', '");
    put_word(to, type);
    put_word(to, "', ");
    s.ptr = value;
    s.len = (uint32_t)n;
    put_text(to, s);
}

/* Says what a table or a column is called when that is not its own name. */
static void note_name(script *q, const char *kind, moxi_str object, moxi_str field, const strbuf *wish, const strbuf *got)
{
    if (wish->n != got->n || memcmp(wish->p, got->p, wish->n) != 0) note(q, kind, object, field, "moxi:sql_name", "string", got->p, got->n);
}

/* ---- columns ------------------------------------------------------------------- */

enum { AS_TEXT = 0, AS_WHOLE, AS_LARGE, AS_REAL, AS_BOOL, AS_DATE, AS_TIME };
static const char *const SQL_TYPES[] = {"TEXT", "BIGINT", "NUMERIC(20, 0)", "DOUBLE PRECISION", "BOOLEAN", "DATE", "TIMESTAMP"};

static int usual_year(const moxi_array *a)
{
    const int is_date = a->logical == MOXI_L_DATE;
    const int64_t day = INT64_C(86400000000);
    const int64_t low = -INT64_C(719162), high = INT64_C(2932896); /* 0001-01-01 and 9999-12-31 */
    uint64_t i;
    for (i = 0; i < a->length; i++) {
        int64_t d;
        if (!MOXI_IS_VALID(a, i)) continue;
        d = is_date ? ((const int32_t *)a->data)[i] : ((const int64_t *)a->data)[i];
        if (is_date ? d < low || d > high : d < low * day || d >= (high + 1) * day) return 0;
    }
    return 1;
}

static int whole_type(uint8_t type, const void *data, const uint8_t *ok, uint64_t n)
{
    uint64_t i;
    if (type != MOXI_UINT64) return AS_WHOLE;
    for (i = 0; i < n; i++)
        if ((ok == NULL || MOXI_BIT(ok, i)) && ((const uint64_t *)data)[i] > (uint64_t)INT64_MAX) return AS_LARGE;
    return AS_WHOLE;
}

static int sql_type(const values *v)
{
    if (values_are_text(v) || v->a.type == MOXI_LIST) return AS_TEXT;
    if (v->a.logical == MOXI_L_DATE || v->a.logical == MOXI_L_DATETIME) return !usual_year(&v->a) ? AS_TEXT : v->a.logical == MOXI_L_DATE ? AS_DATE : AS_TIME;
    if (v->a.type == MOXI_BOOL) return AS_BOOL;
    if (v->a.type == MOXI_FLOAT32 || v->a.type == MOXI_FLOAT64) return AS_REAL;
    return whole_type(v->a.type, v->a.data, v->a.null_count > 0 ? v->a.validity : NULL, v->a.length);
}

static void put_number(strbuf *to, const char *text)
{
    if (text == NULL) put_word(to, "NULL");
    else if (strcmp(text, "NaN") == 0) put_word(to, "'NaN'");
    else if (strcmp(text, "Inf") == 0) put_word(to, "'Infinity'");
    else if (strcmp(text, "-Inf") == 0) put_word(to, "'-Infinity'");
    else put_word(to, text);
}

/* Value i as a literal. work is for its text. */
static void put_sql(strbuf *to, const values *v, int type, uint64_t i, strbuf *work)
{
    work->n = 0;
    buf_put(work, "", 0);
    if (!put_value(work, v, i)) {
        put_word(to, "NULL");
    } else if (type == AS_TEXT || type == AS_DATE) {
        put_quoted(to, work->p, work->n, '\'');
    } else if (type == AS_TIME) { /* YYYY-MM-DDThh:mm:ssZ */
        work->p[10] = ' ';
        put_quoted(to, work->p, work->n - 1, '\'');
    } else if (type == AS_BOOL) {
        put_word(to, work->p[0] == 't' ? "TRUE" : "FALSE");
    } else {
        put_number(to, work->p);
    }
}

/* The axis that a field of refs, or with of_lists one of lists of refs, points to, or MOXI_NONE. */
static uint32_t refers_to(const values *v, int of_lists)
{
    const values *of = of_lists ? v->a.type == MOXI_LIST ? v->sub : NULL : v;
    return of != NULL && of->a.logical == MOXI_L_REF ? of->a.logical_param : MOXI_NONE;
}

/* "name" TEXT, more, and a foreign key to the table of the axis when that is there already. */
static void put_id_column(script *q, strbuf *to, const strbuf *name, uint32_t axis, const char *more)
{
    put_name(to, name);
    put_word(to, " TEXT");
    put_word(to, more);
    if (axis == MOXI_NONE || !q->axis_done[axis]) return;
    put_word(to, " REFERENCES ");
    put_name(to, &q->axis[axis]);
    put_word(to, " (");
    put_name(to, &q->key[axis]);
    buf_char(to, ')');
}

/* ---- the tables ------------------------------------------------------------------ */

static const moxi_str NOTHING = {NULL, 0};

static moxi_str as_str(const strbuf *b)
{
    moxi_str s;
    s.ptr = b->p;
    s.len = (uint32_t)b->n;
    return s;
}

/* The pairs of an entry and each of the entries that a list of refs names. */
static void put_pairs(script *q, const char *kind, moxi_str object, const strbuf *table, const owner_table *t, const owner_column *c)
{
    const uint32_t to = refers_to(&c->v, 1);
    const uint64_t *off = (const uint64_t *)c->v.a.data;
    strbuf wish = {NULL, 0, 0}, name = {NULL, 0, 0}, text = {NULL, 0, 0}, column = {NULL, 0, 0};
    idset columns;
    moxi_axis ax;
    uint64_t i, k;
    memset(&columns, 0, sizeof columns);
    buf_put(&wish, table->p, table->n);
    buf_char(&wish, '_');
    buf_put(&wish, c->field.name.ptr, c->field.name.len);
    take_name(&q->tables, &name, wish.p, wish.n, 1);
    note_name(q, kind, object, c->field.name, &wish, &name);
    put_word(&text, "CREATE TABLE ");
    put_name(&text, &name);
    put_word(&text, " (\n  ");
    if (t->has_ids) {
        moxi_get_axis(q->m, t->axis, &ax);
        take_name(&columns, &column, ax.name.ptr, ax.name.len, 0);
        put_id_column(q, &text, &column, t->axis, " NOT NULL");
    } else {
        put_word(&text, "\"step\" BIGINT NOT NULL");
        ids_add(&columns, "step");
    }
    put_word(&text, ",\n  ");
    take_name(&columns, &column, c->field.name.ptr, c->field.name.len, 0);
    put_id_column(q, &text, &column, to, "");
    put_word(&text, "\n);\n");
    send(q, &text);
    begin_rows(q, &name);
    for (i = 0; i < t->n; i++) {
        if (!MOXI_IS_VALID(&c->v.a, i)) continue;
        for (k = off[i]; k < off[i + 1]; k++) {
            if (t->has_ids) {
                put_text(&text, owner_id(t, i));
            } else {
                char number[24];
                sprintf(number, "%" PRIu64, i + 1);
                put_word(&text, number);
            }
            put_word(&text, ", ");
            put_text(&text, values_str(c->v.sub, k));
            put_row_of(q, &text);
        }
    }
    end_rows(q);
    ids_free(&columns);
    free(wish.p);
    free(name.p);
    free(text.p);
    free(column.p);
}

/* The fields of an axis, of one side of a matrix, or of the history. key gets the name of the column of
 * identifiers; of an axis, it is there already. */
static void put_fields(script *q, const char *kind, moxi_str object, const strbuf *table, uint8_t owner_type, uint32_t owner, strbuf *key)
{
    typedef struct named {
        strbuf value, why;
        int type;
    } named;
    owner_table t;
    idset columns;
    strbuf text = {NULL, 0, 0}, work = {NULL, 0, 0};
    named *c;
    uint64_t i;
    uint32_t j;
    int pass;
    memset(&columns, 0, sizeof columns);
    owner_open(q->m, owner_type, owner, q->s->field, &t);
    c = (named *)cli_alloc(t.n_cols, sizeof *c);
    name_label(&work, q->m, owner_type, owner);
    take_name(&columns, key, work.p, work.n, 0);
    for (pass = 0; pass < 2; pass++) /* those that keep their names come first */
        for (j = 0; j < t.n_cols; j++) {
            const moxi_str name = t.col[j].field.name;
            strbuf wish = {NULL, 0, 0};
            if (is_good(name.ptr, name.len, 0) != (pass == 0)) continue;
            buf_put(&wish, name.ptr, name.len);
            take_name(&columns, &c[j].value, name.ptr, name.len, 0);
            note_name(q, kind, object, name, &wish, &c[j].value);
            free(wish.p);
        }
    for (j = 0; j < t.n_cols; j++) {
        c[j].type = sql_type(&t.col[j].v);
        if (!t.col[j].has_reasons) continue;
        name_reasons(&work, q->m, owner_type, owner, t.col[j].field.name);
        take_name(&columns, &c[j].why, work.p, work.n, 0);
        if (c[j].why.n != work.n || memcmp(c[j].why.p, work.p, work.n) != 0) note(q, kind, object, t.col[j].field.name, "moxi:sql_reasons", "string", c[j].why.p, c[j].why.n);
    }

    put_word(&text, "CREATE TABLE ");
    put_name(&text, table);
    put_word(&text, " (\n  ");
    if (owner_type == MOXI_OWNER_HISTORY) {
        put_name(&text, key);
        put_word(&text, " BIGINT NOT NULL PRIMARY KEY");
    } else {
        put_id_column(q, &text, key, owner_type == MOXI_OWNER_AXIS ? MOXI_NONE : t.axis, " NOT NULL PRIMARY KEY");
    }
    for (j = 0; j < t.n_cols; j++) {
        const uint32_t to = refers_to(&t.col[j].v, 0);
        if (refers_to(&t.col[j].v, 1) != MOXI_NONE) continue; /* (put_pairs) */
        put_word(&text, ",\n  ");
        if (to != MOXI_NONE) {
            put_id_column(q, &text, &c[j].value, to, "");
        } else {
            put_name(&text, &c[j].value);
            buf_char(&text, ' ');
            put_word(&text, SQL_TYPES[c[j].type]);
        }
        if (!t.col[j].has_reasons) continue;
        put_word(&text, ",\n  ");
        put_name(&text, &c[j].why);
        put_word(&text, " TEXT");
    }
    put_word(&text, "\n);\n");
    send(q, &text);

    begin_rows(q, table);
    for (i = 0; i < t.n; i++) {
        if (t.has_ids) {
            put_text(&text, owner_id(&t, i));
        } else {
            char number[24];
            sprintf(number, "%" PRIu64, i + 1);
            put_word(&text, number);
        }
        for (j = 0; j < t.n_cols; j++) {
            if (refers_to(&t.col[j].v, 1) != MOXI_NONE) continue;
            put_word(&text, ", ");
            put_sql(&text, &t.col[j].v, c[j].type, i, &work);
            if (!t.col[j].has_reasons) continue;
            put_word(&text, ", ");
            put_sql(&text, &t.col[j].why, AS_TEXT, i, &work);
        }
        put_row_of(q, &text);
    }
    end_rows(q);
    for (j = 0; j < t.n_cols; j++) {
        free(c[j].value.p);
        free(c[j].why.p);
    }
    free(c);
    free(text.p);
    free(work.p);
    ids_free(&columns);
    owner_close(q->m, &t);
}

/* The tables of pairs of an owner, once every axis has its table. */
static void put_all_pairs(script *q, const char *kind, moxi_str object, const strbuf *table, uint8_t owner_type, uint32_t owner)
{
    owner_table t;
    uint32_t j;
    owner_open(q->m, owner_type, owner, q->s->field, &t);
    for (j = 0; j < t.n_cols; j++)
        if (refers_to(&t.col[j].v, 1) != MOXI_NONE) put_pairs(q, kind, object, table, &t, &t.col[j]);
    owner_close(q->m, &t);
}

/* Does the axis have a ref to one that is to come and has no table yet? */
static int waits(const script *q, uint32_t no)
{
    uint32_t first, n, i;
    moxi_fields_of(q->m, MOXI_OWNER_AXIS, no, &first, &n);
    for (i = first; i < first + n; i++) {
        moxi_field f;
        moxi_array_info a;
        if (!q->s->field[i]) continue;
        moxi_get_field(q->m, i, &f);
        moxi_get_array(q->m, f.array, &a);
        if (a.logical == MOXI_L_REF && a.logical_param != no && q->s->axis[a.logical_param] && !q->axis_done[a.logical_param]) return 1;
    }
    return 0;
}

static void put_axes(script *q)
{
    uint32_t i, n_left = 0;
    for (i = 0; i < q->s->n.n_axes; i++) n_left += q->s->axis[i];
    while (n_left > 0) {
        uint32_t next = MOXI_NONE;
        moxi_axis x;
        for (i = 0; i < q->s->n.n_axes; i++) {
            if (!q->s->axis[i] || q->axis_done[i]) continue;
            if (!waits(q, i)) break;
            if (next == MOXI_NONE) next = i; /* when all wait for each other, the first one goes ahead */
        }
        if (i < q->s->n.n_axes) next = i;
        moxi_get_axis(q->m, next, &x);
        put_fields(q, "axis", x.name, &q->axis[next], MOXI_OWNER_AXIS, next, &q->key[next]);
        q->axis_done[next] = 1;
        n_left--;
    }
}

typedef struct long_rows {
    script *q;
    const matrix_table *t;
    strbuf text;
    int is_bool;
} long_rows;

static void put_matrix_cell(strbuf *to, const char *text, int is_bool)
{
    if (is_bool && text != NULL) put_word(to, text[0] == '0' ? "FALSE" : "TRUE");
    else put_number(to, text);
}

static void put_long_row(void *ctx, uint64_t r, uint64_t c, const char *text)
{
    long_rows *o = (long_rows *)ctx;
    put_text(&o->text, matrix_id(o->t, 0, r));
    put_word(&o->text, ", ");
    put_text(&o->text, matrix_id(o->t, 1, c));
    put_word(&o->text, ", ");
    put_matrix_cell(&o->text, text, o->is_bool);
    put_row_of(o->q, &o->text);
}

static int matrix_type(const matrix_table *t, int is_bool)
{
    const uint64_t n = t->s.sparse.offsets != NULL ? t->s.sparse.n_entries : t->s.n_rows * t->s.n_cols;
    if (is_bool) return AS_BOOL;
    if (t->s.type == MOXI_FLOAT32 || t->s.type == MOXI_FLOAT64) return AS_REAL;
    return whole_type(t->s.type, t->s.values, t->s.validity, n);
}

static void put_matrix(script *q, uint32_t no)
{
    moxi_matrix x;
    matrix_table t;
    strbuf name[3], text = {NULL, 0, 0}, column = {NULL, 0, 0};
    idset columns;
    uint64_t r, j;
    int k, type;
    moxi_get_matrix(q->m, no, &x);
    memset(&columns, 0, sizeof columns);
    memset(name, 0, sizeof name);
    table_open_matrix(q->m, no, is_turned(q->s, no), &t);
    type = matrix_type(&t, x.elem_type == MOXI_BOOL);
    put_word(&text, "CREATE TABLE ");
    put_name(&text, &q->matrix[no]);
    put_word(&text, " (\n  ");
    if (q->s->matrix[no] == IS_LONG) {
        long_rows o;
        name_long(&t, name);
        for (k = 0; k < 3; k++) {
            take_name(&columns, &column, name[k].p, name[k].n, 0);
            if (k < 2) {
                put_id_column(q, &text, &column, t.axis[k], " NOT NULL");
                put_word(&text, ",\n  ");
            } else {
                put_name(&text, &column);
                buf_char(&text, ' ');
                put_word(&text, SQL_TYPES[type]);
            }
        }
        put_word(&text, "\n);\n");
        send(q, &text);
        begin_rows(q, &q->matrix[no]);
        memset(&o, 0, sizeof o);
        o.q = q;
        o.t = &t;
        o.is_bool = type == AS_BOOL;
        each_cell(&t.s, 0, put_long_row, &o);
        end_rows(q);
        free(o.text.p);
        if ((x.flags & MOXI_MATRIX_SPARSE) != 0)
            note(q, "matrix", x.name, NOTHING, "moxi:cells_not_listed", "string", (x.flags & MOXI_MATRIX_IMPLICIT_MISSING) != 0 ? "missing" : "0", (x.flags & MOXI_MATRIX_IMPLICIT_MISSING) != 0 ? 7 : 1);
    } else {
        strbuf low = {NULL, 0, 0}, cells = {NULL, 0, 0};
        const uint64_t *off = t.s.sparse.offsets;
        for (j = 0; j < t.s.n_cols; j++) { /* (check_sql has looked at them) */
            const moxi_str id = matrix_id(&t, 1, j);
            fold(&low, id.ptr, id.len);
            ids_add(&columns, low.p);
        }
        take_name(&columns, &column, t.ax[0].name.ptr, t.ax[0].name.len, 0);
        put_id_column(q, &text, &column, t.axis[0], " NOT NULL PRIMARY KEY");
        for (j = 0; j < t.s.n_cols; j++) {
            put_word(&text, ",\n  ");
            put_quoted(&text, matrix_id(&t, 1, j).ptr, matrix_id(&t, 1, j).len, '"');
            buf_char(&text, ' ');
            put_word(&text, SQL_TYPES[type]);
        }
        put_word(&text, "\n);\n");
        send(q, &text);
        begin_rows(q, &q->matrix[no]);
        for (r = 0; r < t.s.n_rows; r++) {
            uint64_t at = off != NULL ? off[r] : r * t.s.n_cols;
            put_text(&text, matrix_id(&t, 0, r));
            for (j = 0; j < t.s.n_cols; j++) {
                char num[NUMBER_TEXT];
                const int is_listed = off == NULL || (at < off[r + 1] && t.s.sparse.indices[at] == j);
                put_word(&text, ", ");
                put_matrix_cell(&text, is_listed ? sheet_cell(&t.s, at++, num) : t.s.sparse.implicit_missing ? NULL : "0", type == AS_BOOL);
            }
            put_row_of(q, &text);
        }
        end_rows(q);
        free(low.p);
        free(cells.p);
    }
    for (k = 0; k < 3; k++) free(name[k].p);
    free(text.p);
    free(column.p);
    ids_free(&columns);
    table_close_matrix(q->m, &t);
}

/* ---- trees: each node, its parent before it ------------------------------------------ */

typedef struct tree_rows {
    script *q;
    strbuf text;
} tree_rows;

static void put_tree_node(void *ctx, const tree_node *n)
{
    tree_rows *o = (tree_rows *)ctx;
    char num[NUMBER_TEXT];
    sprintf(num, "%" PRIu64, n->number);
    put_word(&o->text, num);
    put_word(&o->text, ", ");
    if (n->parent != MOXI_NONE) sprintf(num, "%" PRIu32, n->parent);
    put_word(&o->text, n->parent != MOXI_NONE ? num : "NULL");
    put_word(&o->text, ", ");
    put_text(&o->text, n->tip);
    if (n->has[0]) {
        if (n->length != NULL) format_number(num, *n->length);
        put_word(&o->text, ", ");
        put_number(&o->text, n->length != NULL ? num : NULL);
    }
    if (n->has[1]) {
        put_word(&o->text, ", ");
        put_text(&o->text, n->label);
    }
    if (n->has[2]) {
        if (n->support != NULL) format_number(num, *n->support);
        put_word(&o->text, ", ");
        put_number(&o->text, n->support != NULL ? num : NULL);
    }
    put_row_of(o->q, &o->text);
}

static void put_tree(script *q, uint32_t no)
{
    static const char *const more[3] = {"length", "label", "support"}, *const types[3] = {"DOUBLE PRECISION", "TEXT", "DOUBLE PRECISION"};
    moxi_tree t;
    strbuf column = {NULL, 0, 0};
    tree_rows o;
    int k;
    moxi_get_tree(q->m, no, &t);
    memset(&o, 0, sizeof o);
    o.q = q;
    put_word(&o.text, "CREATE TABLE ");
    put_name(&o.text, &q->tree[no]);
    put_word(&o.text, " (\n  \"node\" BIGINT NOT NULL PRIMARY KEY,\n  \"parent\" BIGINT,\n  ");
    put_word(&column, "tip");
    put_id_column(q, &o.text, &column, t.axis, "");
    for (k = 0; k < 3; k++) {
        if ((k == 0 ? t.length_array : k == 1 ? t.label_array : t.support_array) == MOXI_NONE) continue;
        put_word(&o.text, ",\n  \"");
        put_word(&o.text, more[k]);
        put_word(&o.text, "\" ");
        put_word(&o.text, types[k]);
    }
    put_word(&o.text, "\n);\n");
    send(q, &o.text);
    begin_rows(q, &q->tree[no]);
    each_node(q->m, no, put_tree_node, &o);
    end_rows(q);
    free(o.text.p);
    free(column.p);
}

/* ---- attributes ------------------------------------------------------------------------- */

static void put_hierarchy_notes(script *q, uint32_t no)
{
    moxi_hierarchy h;
    moxi_axis ax;
    uint32_t k;
    moxi_get_hierarchy(q->m, no, &h);
    moxi_get_axis(q->m, h.axis, &ax);
    note(q, "hierarchy", h.name, NOTHING, "moxi:axis", "string", ax.name.ptr, ax.name.len);
    for (k = 0; k < h.n_levels; k++) {
        moxi_level lv;
        moxi_field f, conf;
        char number[24];
        moxi_get_level(q->m, h.first_level + k, &lv);
        moxi_get_field(q->m, lv.field, &f);
        sprintf(number, "%" PRIu32, k + 1);
        note(q, "hierarchy", h.name, f.name, "moxi:level", "uint32", number, strlen(number));
        if (lv.confidence_field == MOXI_NONE) continue;
        moxi_get_field(q->m, lv.confidence_field, &conf);
        note(q, "hierarchy", h.name, f.name, "moxi:confidence", "string", conf.name.ptr, conf.name.len);
    }
}

static void put_attributes(script *q)
{
    strbuf text = {NULL, 0, 0};
    attr_text_row r;
    uint32_t i;
    size_t at = 0;
    for (i = 0; i < q->s->n.n_hierarchies; i++)
        if (q->s->hierarchy[i]) put_hierarchy_notes(q, i);
    if (!q->s->attributes && q->n_notes == 0) return;
    put_word(&text, "CREATE TABLE ");
    put_name(&text, &q->attributes);
    put_word(&text, " (\n  \"kind\" TEXT,\n  \"object\" TEXT,\n  \"field\" TEXT,\n  \"key\" TEXT,\n  \"type\" TEXT,\n  \"value\" TEXT\n);\n");
    send(q, &text);
    begin_rows(q, &q->attributes);
    memset(&r, 0, sizeof r);
    for (i = 0; q->s->attributes && i < q->s->n.n_attrs; i++) {
        describe_attr(q->m, i, &r);
        put_word(&text, "'");
        put_word(&text, r.kind);
        put_word(&text, "', ");
        put_text(&text, r.object.n > 0 ? as_str(&r.object) : NOTHING);
        put_word(&text, ", ");
        put_text(&text, r.field.n > 0 ? as_str(&r.field) : NOTHING);
        put_word(&text, ", ");
        put_text(&text, r.key);
        put_word(&text, ", ");
        put_text(&text, as_str(&r.type));
        put_word(&text, ", ");
        put_text(&text, r.is_missing ? NOTHING : as_str(&r.value));
        put_row_of(q, &text);
    }
    attr_text_free(&r);
    while (at < q->notes.n) {
        const size_t n = strlen(q->notes.p + at);
        buf_put(&text, q->notes.p + at, n);
        put_row_of(q, &text);
        at += n + 1;
    }
    end_rows(q);
    free(text.p);
}

/* ---- all of it ------------------------------------------------------------------------- */

static void side_name(strbuf *to, moxi_str matrix, int cols)
{
    to->n = 0;
    buf_put(to, matrix.ptr, matrix.len);
    put_word(to, cols ? "_attached_cols" : "_attached_rows");
}

/* The name of object i of a kind, and the place for that of its table; 0 when there is none. */
static int object_at(script *q, int kind, uint32_t i, strbuf *wish, strbuf **to, moxi_str *name, const char **word)
{
    static const char *const words[4] = {"axis", "matrix", "attached_rows", "tree"};
    const selection *s = q->s;
    moxi_axis a;
    moxi_matrix x;
    moxi_tree t;
    *to = NULL;
    *word = words[kind];
    if (i >= (kind == 0 ? s->n.n_axes : kind == 1 ? s->n.n_matrices : kind == 2 ? 2 * s->n.n_matrices : s->n.n_trees)) return 0;
    wish->n = 0;
    if (kind == 0) {
        moxi_get_axis(q->m, i, &a);
        *name = a.name;
        if (s->axis[i]) *to = &q->axis[i];
    } else if (kind == 3) {
        moxi_get_tree(q->m, i, &t);
        *name = t.name;
        if (s->tree[i]) *to = &q->tree[i];
    } else {
        moxi_get_matrix(q->m, kind == 1 ? i : i / 2, &x);
        *name = x.name;
        if (kind == 1 && s->matrix[i]) *to = &q->matrix[i];
        if (kind == 2 && s->side[i]) *to = &q->side[i];
        if (kind == 2 && i % 2 == 1) *word = "attached_cols";
    }
    if (kind == 2) side_name(wish, *name, i % 2 == 1);
    else buf_put(wish, name->ptr, name->len);
    return 1;
}

void export_sql(const selection *s, FILE *out)
{
    script q;
    strbuf wish = {NULL, 0, 0}, key = {NULL, 0, 0}, *to, history = {NULL, 0, 0};
    moxi_str name;
    const char *word;
    char hash[65];
    uint32_t i;
    int kind, pass;
    memset(&q, 0, sizeof q);
    q.s = s;
    q.m = s->m;
    q.out = out;
    q.axis = (strbuf *)cli_alloc(s->n.n_axes, sizeof *q.axis);
    q.key = (strbuf *)cli_alloc(s->n.n_axes, sizeof *q.key);
    q.matrix = (strbuf *)cli_alloc(s->n.n_matrices, sizeof *q.matrix);
    q.side = (strbuf *)cli_alloc(s->n.n_matrices, 2 * sizeof *q.side);
    q.tree = (strbuf *)cli_alloc(s->n.n_trees, sizeof *q.tree);
    q.axis_done = (uint8_t *)cli_alloc(s->n.n_axes, 1);
    for (pass = 0; pass < 2; pass++) /* those that keep their names come first */
        for (kind = 0; kind < 4; kind++)
            for (i = 0; object_at(&q, kind, i, &wish, &to, &name, &word); i++) {
                if (to == NULL || is_good(wish.p, wish.n, 1) != (pass == 0)) continue;
                take_name(&q.tables, to, wish.p, wish.n, 1);
                note_name(&q, word, name, NOTHING, &wish, to);
            }
    take_name(&q.tables, &q.attributes, "moxi_attributes", 15, 1);
    take_name(&q.tables, &history, "moxi_history", 12, 1);

    moxi_sha256_text(s->n.sha256, hash);
    fprintf(out, "-- Made by moxi " CLI_VERSION " for SQLite, DuckDB and PostgreSQL, from the file with the SHA-256\n-- %s\nBEGIN;\n", hash);
    put_axes(&q);
    for (i = 0; i < s->n.n_axes; i++) {
        moxi_axis x;
        if (!s->axis[i]) continue;
        moxi_get_axis(q.m, i, &x);
        put_all_pairs(&q, "axis", x.name, &q.axis[i], MOXI_OWNER_AXIS, i);
    }
    for (i = 0; i < s->n.n_matrices; i++) {
        moxi_matrix x;
        moxi_get_matrix(q.m, i, &x);
        if (s->matrix[i]) put_matrix(&q, i);
        for (kind = 0; kind < 2; kind++) {
            const uint8_t owner = kind == 0 ? MOXI_OWNER_MATRIX_ROWS : MOXI_OWNER_MATRIX_COLS;
            word = kind == 0 ? "attached_rows" : "attached_cols";
            to = &q.side[2 * (size_t)i + (size_t)kind];
            if (!s->side[2 * (size_t)i + (size_t)kind]) continue;
            put_fields(&q, word, x.name, to, owner, i, &key);
            put_all_pairs(&q, word, x.name, to, owner, i);
        }
    }
    for (i = 0; i < s->n.n_trees; i++)
        if (s->tree[i]) put_tree(&q, i);
    if (s->history) {
        put_fields(&q, "history", NOTHING, &history, MOXI_OWNER_HISTORY, 0, &key);
        put_all_pairs(&q, "history", NOTHING, &history, MOXI_OWNER_HISTORY, 0);
    }
    put_attributes(&q);
    fputs("COMMIT;\n", out);

    for (i = 0; i < s->n.n_axes; i++) free(q.axis[i].p), free(q.key[i].p);
    for (i = 0; i < s->n.n_matrices; i++) free(q.matrix[i].p), free(q.side[2 * (size_t)i].p), free(q.side[2 * (size_t)i + 1].p);
    for (i = 0; i < s->n.n_trees; i++) free(q.tree[i].p);
    free(q.axis);
    free(q.key);
    free(q.matrix);
    free(q.side);
    free(q.tree);
    free(q.axis_done);
    free(q.notes.p);
    free(q.attributes.p);
    free(q.table.p);
    free(history.p);
    free(wish.p);
    free(key.p);
    ids_free(&q.tables);
}

/* ---- what cannot be written ------------------------------------------------------------ */

static void check_wide(const selection *s, uint32_t no)
{
    const int flip = is_turned(s, no);
    const char *name;
    moxi_matrix x;
    moxi_axis ax;
    values ids;
    uint32_t *map, axis_no;
    uint64_t n, j;
    idset seen;
    strbuf low = {NULL, 0, 0};
    moxi_get_matrix(s->m, no, &x);
    name = show_n(x.name.ptr, x.name.len);
    axis_no = flip ? x.row_axis : x.col_axis;
    n = flip ? x.n_rows : x.n_cols;
    if (n + 1 > (x.elem_type == MOXI_BOOL ? MOST_COLUMNS : MOST_NUMBERS))
        die("the matrix `%s` would be a table with %" PRIu64 " columns. PostgreSQL takes %d, and no more than %d numbers in a row, and SQLite takes 2000 columns. Use --long, which makes a table of row, column and value",
            name, n + 1, MOST_COLUMNS, MOST_NUMBERS);
    moxi_get_axis(s->m, axis_no, &ax);
    values_open(s->m, ax.ids_array, &ids);
    map = read_map(s->m, flip ? x.row_map : x.col_map, n);
    memset(&seen, 0, sizeof seen);
    for (j = 0; j < n; j++) {
        const moxi_str id = values_str(&ids, map[j]);
        if (!is_good(id.ptr, id.len, 0))
            die("the matrix `%s` cannot be a table with a column for each identifier, since '%s' cannot be the name of a column in PostgreSQL. Use --long, which makes a table of row, column and value", name,
                show_n(id.ptr, id.len));
        fold(&low, id.ptr, id.len);
        if (ids_add(&seen, low.p) != j)
            die("the matrix `%s` cannot be a table with a column for each identifier, since there is another one like '%s' but for letter case. Use --long, which makes a table of row, column and value", name,
                show_n(id.ptr, id.len));
    }
    ids_free(&seen);
    values_close(s->m, &ids);
    free(map);
    free(low.p);
}

static void check_fields(const selection *s, uint8_t owner_type, uint32_t owner, const char *what)
{
    uint32_t first, n, i, count = 1;
    moxi_fields_of(s->m, owner_type, owner, &first, &n);
    for (i = first; i < first + n; i++) {
        moxi_field f;
        moxi_get_field(s->m, i, &f);
        if (s->field[i]) count += f.reason_array != MOXI_NONE ? 2 : 1;
    }
    if (count > MOST_COLUMNS) die("the table of %s would have %lu columns, and PostgreSQL takes %d. Choose some of them with --metadata AXIS --fields NAME...", what, (unsigned long)count, MOST_COLUMNS);
}

void check_sql(const selection *s)
{
    uint32_t i;
    for (i = 0; i < s->n.n_axes; i++) {
        moxi_axis x;
        moxi_get_axis(s->m, i, &x);
        if (s->axis[i]) check_fields(s, MOXI_OWNER_AXIS, i, show_n(x.name.ptr, x.name.len));
    }
    for (i = 0; i < s->n.n_matrices; i++) {
        if (s->matrix[i] == IS_WIDE) check_wide(s, i);
        if (s->side[2 * (size_t)i]) check_fields(s, MOXI_OWNER_MATRIX_ROWS, i, "the rows of a matrix");
        if (s->side[2 * (size_t)i + 1]) check_fields(s, MOXI_OWNER_MATRIX_COLS, i, "the columns of a matrix");
    }
}
