/*
 * biom.c - BIOM tables for `create` and `export`. moxi_biom.c reads and writes them; this
 * file hands on what it has read as tables, like those of other files.
 *
 * A BIOM table in JSON says what its metadata are, and whether its numbers are integers. The
 * classic table, which is delimited text, is read by build.c.
 *
 * SPDX-License-Identifier: MIT
 */
#include "build.h"
#include "moxi_biom.h"

#include <stdlib.h>
#include <string.h>

/* ---- reading --------------------------------------------------------------- */

/* Does this file begin like JSON? What is looked at can still be read. */
int is_json(const char *path)
{
    FILE *f = open_input(path);
    int c = getc(f);
    if (f == stdin) { /* one character can be given back, and no more */
        if (c != EOF) ungetc(c, f);
        return c == '{';
    }
    if (c == 0xEF && getc(f) == 0xBB && getc(f) == 0xBF) c = getc(f);
    while (c == ' ' || c == '\t' || c == '\r' || c == '\n') c = getc(f);
    fclose(f);
    return c == '{';
}

static void read_bytes(const char *path, strbuf *all)
{
    FILE *f = open_input(path);
    size_t got;
    do {
        all->p = (char *)cli_grow(all->p, &all->cap, all->n + 65536, 1);
        got = fread(all->p + all->n, 1, all->cap - all->n, f);
        all->n += got;
    } while (got > 0);
    if (ferror(f)) die("%s: cannot read the file", path);
    if (f != stdin) fclose(f);
}

/* The names of a lineage as one text, whether they were a list or a text before. */
static const char *lineage_text(builder *b, const values *v, uint64_t i, strbuf *text)
{
    const uint64_t *off = (const uint64_t *)v->a.data;
    uint64_t k;
    if (!MOXI_IS_VALID(&v->a, i)) return NULL;
    text->n = 0;
    buf_put(text, "", 0);
    if (v->a.type != MOXI_LIST || !values_are_text(v->sub)) return put_value(text, v, i) ? keep(b, text->p, text->n) : NULL;
    for (k = off[i]; k < off[i + 1]; k++) {
        moxi_str s = values_str(v->sub, k);
        if (k > off[i]) buf_put(text, "; ", 2);
        if (s.ptr != NULL) buf_put(text, s.ptr, s.len);
    }
    return keep(b, text->p, text->n);
}

/* The fields of one axis of a dataset as a table, with the identifiers. Lineages are one text each. */
/* The field of n with the lineages of the features, as the library finds it: the one that is called
 * `taxonomy`, or else the first with such a name, if it has texts or lists of them. Returns n without one. */
static uint32_t lineage_column(moxi_file *f, uint32_t first, uint32_t n)
{
    uint32_t k, found = n;
    for (k = 0; k < n; k++) {
        moxi_field x;
        moxi_array_info a;
        const char *name;
        moxi_get_field(f, first + k, &x);
        moxi_get_array(f, x.array, &a);
        if (a.type == MOXI_LIST) moxi_get_array(f, a.child_array, &a);
        name = x.name.len < 60 ? show_n(x.name.ptr, x.name.len) : "";
        if (a.type != MOXI_STRING || !is_lineage_name(name)) continue;
        if (same_nocase(name, "taxonomy")) return k;
        if (found == n) found = k;
    }
    return found;
}

static void take_fields(builder *b, moxi_file *f, uint32_t from, frame *to, const char *path)
{
    strbuf text = {NULL, 0, 0};
    uint32_t first, n, k;
    moxi_axis ax;
    values ids;
    uint64_t r;
    uint32_t lineages_in; /* the column that split_taxonomy takes, or n */
    memset(to, 0, sizeof *to);
    to->path = path;
    moxi_get_axis(f, from, &ax);
    values_open(f, ax.ids_array, &ids);
    for (r = 0; r < ax.length; r++) {
        const moxi_str id = values_str(&ids, r);
        add_label(b, &to->ids, keep(b, id.ptr, id.len), 0);
    }
    values_close(f, &ids);
    moxi_fields_of(f, MOXI_OWNER_AXIS, from, &first, &n);
    lineages_in = from == 0 ? n : lineage_column(f, first, n);
    to->n_col = n;
    to->col = (column *)cli_alloc(n, sizeof *to->col);
    for (k = 0; k < n; k++) {
        column *c = &to->col[k];
        moxi_field rec;
        values v;
        char err[256];
        size_t i;
        const int lineage = k == lineages_in;
        moxi_get_field(f, first + k, &rec);
        values_open(f, rec.array, &v);
        c->name = c->in_file = keep(b, rec.name.ptr, rec.name.len);
        c->path = path;
        c->n = (size_t)v.a.length;
        c->cells = (cell *)cli_alloc(c->n, sizeof *c->cells);
        for (i = 0; i < c->n; i++) {
            text.n = 0;
            buf_put(&text, "", 0);
            if (lineage) c->cells[i].text = lineage_text(b, &v, i, &text);
            else if (put_value(&text, &v, i)) c->cells[i].text = keep(b, text.p, text.n);
            c->cells[i].quoted = values_are_text(&v);
        }
        if (!lineage) {
            text.n = 0;
            put_type(&text, f, rec.array);
            buf_char(&text, '\0');
            if (!parse_type(KEEP(b, text.p), &c->type, NULL, err)) die("%s: %s", path, err);
            c->declared = 1;
        }
        values_close(f, &v);
    }
    free(text.p);
}

/* Takes over a text attribute, unless an earlier action or the file that is added to has it. */
static void take_attr(builder *b, moxi_file *f, uint8_t type, uint32_t no, const char *key, const char *axis_name, const char *path)
{
    moxi_attr t;
    values v;
    attribute *a;
    size_t i;
    const char *own = axis_name != NULL ? axis_name : "";
    if (b->adding && (axis_name == NULL || b->axes[find_axis(b, own, strlen(own))].is_old)) return;
    if (moxi_get_attr(f, moxi_find_attr(f, type, no, key, strlen(key)), &t) != MOXI_OK) return;
    for (i = 0; i < b->n_attrs; i++)
        if (b->attrs[i].own.kind == (axis_name != NULL ? OWN_AXIS : OWN_FILE) && strcmp(b->attrs[i].key, key) == 0 &&
            (axis_name == NULL || strcmp(b->attrs[i].own.name[0], own) == 0))
            return;
    values_open(f, t.array, &v);
    GROW(b->attrs, b->cap_attrs, b->n_attrs + 1);
    a = &b->attrs[b->n_attrs++];
    memset(a, 0, sizeof *a);
    a->own.kind = axis_name != NULL ? OWN_AXIS : OWN_FILE;
    a->own.name[0] = axis_name;
    a->key = KEEP(b, key);
    a->type.kind = T_PLAIN;
    a->type.type = MOXI_STRING;
    a->scalar = 1;
    a->value = (cell *)cli_alloc(1, sizeof *a->value);
    a->n = a->cap = 1;
    a->value->text = keep(b, values_str(&v, 0).ptr, values_str(&v, 0).len);
    a->value->quoted = 1;
    a->path = path;
    values_close(f, &v);
}

/* What read_biom has read, until biom_attributes has looked at it. */
static moxi_file *read_table = NULL;
static const char *table_path;

static void say_renamed(void *ctx, moxi_str column, moxi_str field)
{
    warn("%s: the column '%s' becomes the field `%s`, because another column has that name", (const char *)ctx, show_n(column.ptr, column.len), show_n(field.ptr, field.len));
}

void read_biom(builder *b, matrix *m, frame meta[2])
{
    strbuf bytes = {NULL, 0, 0};
    moxi_biom_options o;
    moxi_writer *w = NULL;
    moxi_file *f = NULL;
    moxi_sparse s;
    char err[300] = "out of memory";
    const char *path = KEEP(b, strcmp(m->path, "-") == 0 ? "standard input" : m->path);
    uint64_t r, i;
    int k, real;
    read_bytes(m->path, &bytes);
    memset(&o, 0, sizeof o);
    o.errbuf = err;
    o.errbuf_size = sizeof err;
    o.form = MOXI_BIOM_JSON;
    o.taxonomy = ""; /* split_taxonomy does that */
    o.renamed = say_renamed;
    o.renamed_ctx = (void *)(uintptr_t)path;
    if (moxi_writer_open_dataset(NULL, &w) != MOXI_OK || moxi_read_biom(bytes.p, bytes.n, &o, w) != MOXI_OK) die("%s: %s", path, err);
    if (moxi_writer_finish_dataset(w, &f) != MOXI_OK) die("%s: %s", path, moxi_writer_errmsg(w));
    moxi_writer_close(w);
    free(bytes.p);

    memset(&s, 0, sizeof s);
    if (moxi_read_matrix_sparse(f, 0, 0, MOXI_ALL, &s) != MOXI_OK) die("%s: %s", path, moxi_errmsg(f));
    real = s.type == MOXI_FLOAT64;
    m->path = path;
    m->any_real |= real && s.n_entries > 0;
    for (r = 0; r < s.n_rows; r++) { /* its rows are the samples here */
        uint64_t c = 0;
        for (i = s.offsets[r]; i < s.offsets[r + 1]; i++) {
            uint8_t tag = V_MISSING;
            uint64_t bits = 0;
            whole x;
            if (s.validity != NULL && !MOXI_BIT(s.validity, i)) {
                /* missing */
            } else if (real) {
                const double d = ((const double *)s.values)[i];
                tag = V_REAL;
                memcpy(&bits, &d, sizeof d);
                if (!double_whole(d, &x)) m->any_fraction = 1;
            } else {
                x = get_int(s.values, s.type, (size_t)i);
                tag = x.neg ? V_NEGATIVE : V_WHOLE;
                bits = x.mag;
            }
            for (; s.implicit_missing && c < s.indices[i]; c++) add_cell(m, (uint32_t)c, (uint32_t)r, V_MISSING, 0);
            c = (uint64_t)s.indices[i] + 1;
            add_cell(m, s.indices[i], (uint32_t)r, tag, bits);
        }
        for (; s.implicit_missing && c < s.n_cols; c++) add_cell(m, (uint32_t)c, (uint32_t)r, V_MISSING, 0);
    }
    moxi_free_sparse(f, &s);
    for (k = 0; k < 2; k++) take_fields(b, f, (uint32_t)k, &meta[k], path);
    read_table = f;
    table_path = path;
}

void biom_attributes(builder *b, size_t feature_axis)
{
    if (read_table == NULL) return;
    take_attr(b, read_table, MOXI_OWNER_FILE, 0, "identifier", NULL, table_path);
    take_attr(b, read_table, MOXI_OWNER_FILE, 0, "comment", NULL, table_path);
    take_attr(b, read_table, MOXI_OWNER_AXIS, 1, "feature_type", b->axes[feature_axis].name, table_path);
    moxi_close(read_table);
    read_table = NULL;
}

/* ---- writing --------------------------------------------------------------- */

static int put_bytes(void *ctx, const void *p, size_t n) { return fwrite(p, 1, n, (FILE *)ctx) == n ? 0 : 1; }

void export_biom(moxi_file *m, FILE *out, uint32_t no, int json)
{
    moxi_biom_options o;
    moxi_sink sink;
    char err[300] = "";
    memset(&o, 0, sizeof o);
    o.errbuf = err;
    o.errbuf_size = sizeof err;
    o.form = json ? MOXI_BIOM_JSON : MOXI_BIOM_TABLE;
    o.generated_by = "moxi " CLI_VERSION;
    sink.write = put_bytes;
    sink.ctx = out;
    if (moxi_write_biom(m, no, &o, &sink) != MOXI_OK) die("%s", err);
}
