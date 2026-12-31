/*
 * biom.c - BIOM tables for `create` and `export`. moxi_biom.c reads and writes them; this
 * file puts what it has read next to what comes from other files.
 *
 * A BIOM table in JSON says which of its sides are the samples, what its metadata are, and
 * whether its numbers are integers. The classic table, which is one of the many forms of
 * delimited text, is read by build.c like any other table.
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

/* Adds the fields of one axis of a dataset to the metadata of an axis; entry i of the one is
 * entry[i] of the other. */
static void take_fields(builder *b, moxi_file *f, uint32_t from, axis *x, uint32_t *entry, const char *path, int with_lineages)
{
    fieldset *to = &x->fields;
    strbuf text = {NULL, 0, 0};
    uint32_t first, n, k;
    int had_lineage = 0;
    moxi_fields_of(f, MOXI_OWNER_AXIS, from, &first, &n);
    GROW(to->cols, to->cap, to->n + n + 1);
    for (k = 0; k < n; k++) {
        column *c = &to->cols[to->n++];
        moxi_field rec;
        values v;
        char err[256];
        size_t i;
        int lineage;
        moxi_get_field(f, first + k, &rec);
        values_open(f, rec.array, &v);
        memset(c, 0, sizeof *c);
        c->name = keep(b, rec.name.ptr, rec.name.len);
        c->path = path;
        c->n = (size_t)v.a.length;
        c->entry = entry;
        c->cells = (cell *)cli_alloc(c->n, sizeof *c->cells);
        lineage = with_lineages && !had_lineage && is_lineage_name(c->name); /* as take_lineages has it */
        had_lineage |= lineage;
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

/* Takes over a text attribute, unless the command line has it. */
static void take_attr(builder *b, moxi_file *f, uint8_t type, uint32_t no, const char *key, const char *axis_name, const char *path)
{
    moxi_attr t;
    values v;
    attribute *a;
    size_t i;
    const char *own = axis_name != NULL ? axis_name : "";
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

void read_biom(builder *b, matrix *m)
{
    strbuf bytes = {NULL, 0, 0};
    moxi_biom_options o;
    moxi_writer *w = NULL;
    moxi_file *f = NULL;
    moxi_sparse s;
    moxi_axis ax;
    char err[300] = "out of memory";
    const char *path = KEEP(b, strcmp(m->path, "-") == 0 ? "standard input" : m->path);
    side *part[2]; /* the samples and the features of the BIOM table */
    uint32_t *entry[2];
    uint64_t r, i;
    int k, real;
    if (!m->flip && !m->two_axes)
        die_usage(b->command, "%s: a BIOM table in JSON says itself which are the samples; leave out --samples-in-rows for the matrix '%s'", show(path), show(m->name));
    read_bytes(m->path, &bytes);
    memset(&o, 0, sizeof o);
    o.errbuf = err;
    o.errbuf_size = sizeof err;
    o.form = MOXI_BIOM_JSON;
    o.taxonomy = ""; /* lineages of several files are split together */
    if (moxi_writer_open_dataset(NULL, &w) != MOXI_OK || moxi_read_biom(bytes.p, bytes.n, &o, w) != MOXI_OK) die("%s: %s", path, err);
    if (moxi_writer_finish_dataset(w, &f) != MOXI_OK) die("%s: %s", path, moxi_writer_errmsg(w));
    moxi_writer_close(w);
    free(bytes.p);

    part[0] = &m->side[m->flip ? 0 : 1]; /* its rows are the features, like those of a table */
    part[1] = &m->side[m->flip ? 1 : 0];
    for (k = 0; k < 2; k++) {
        values ids;
        size_t no = new_source(b, path, part[k]->axis);
        moxi_get_axis(f, (uint32_t)k, &ax);
        values_open(f, ax.ids_array, &ids);
        entry[k] = (uint32_t *)cli_alloc((size_t)ax.length, sizeof **entry);
        for (i = 0; i < ax.length; i++) {
            const moxi_str id = values_str(&ids, i);
            entry[k][i] = name_entry(b, no, keep(b, id.ptr, id.len), 0, 1);
        }
        values_close(f, &ids);
        part[k]->entry = entry[k];
        part[k]->n = part[k]->cap = (size_t)ax.length;
    }
    memset(&s, 0, sizeof s);
    if (moxi_read_matrix_sparse(f, 0, 0, MOXI_ALL, &s) != MOXI_OK) die("%s: %s", path, moxi_errmsg(f));
    real = s.type == MOXI_FLOAT64;
    m->path = path;
    m->any_real |= real && s.n_entries > 0;
    for (r = 0; r < s.n_rows; r++) {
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
    for (k = 0; k < 2; k++) take_fields(b, f, (uint32_t)k, &b->axes[part[k]->axis], entry[k], path, k == 1 && part[k]->axis != 0);
    take_attr(b, f, MOXI_OWNER_FILE, 0, "identifier", NULL, path);
    take_attr(b, f, MOXI_OWNER_FILE, 0, "comment", NULL, path);
    take_attr(b, f, MOXI_OWNER_AXIS, 1, "feature_type", b->axes[part[1]->axis].name, path);
    moxi_close(f);
}

/* ---- writing --------------------------------------------------------------- */

static int put_bytes(void *ctx, const void *p, size_t n) { return fwrite(p, 1, n, (FILE *)ctx) == n ? 0 : 1; }

void export_biom(moxi_file *m, FILE *out, uint32_t no, int json, uint64_t first, uint64_t n)
{
    moxi_biom_options o;
    moxi_sink sink;
    moxi_matrix x;
    moxi_file *part = NULL;
    char err[300] = "";
    moxi_get_matrix(m, no, &x);
    if (n != MOXI_ALL || first > 0) { /* some of its rows: a dataset with those entries of their axis */
        moxi_writer *w = NULL;
        moxi_change ch;
        uint32_t *map = read_map(m, x.row_map, x.n_rows);
        memset(&ch, 0, sizeof ch);
        ch.axis = x.row_axis;
        ch.entries = map + first;
        ch.n_entries = n == MOXI_ALL ? x.n_rows - first : n;
        if (moxi_writer_open_dataset(NULL, &w) != MOXI_OK || moxi_add_dataset(w, m, &ch) != MOXI_OK || moxi_writer_finish_dataset(w, &part) != MOXI_OK)
            die("cannot read the file: %s", moxi_writer_errmsg(w));
        moxi_writer_close(w);
        free(map);
        m = part;
    }
    memset(&o, 0, sizeof o);
    o.errbuf = err;
    o.errbuf_size = sizeof err;
    o.form = json ? MOXI_BIOM_JSON : MOXI_BIOM_TABLE;
    o.generated_by = "moxi " CLI_VERSION;
    sink.write = put_bytes;
    sink.ctx = out;
    if (moxi_write_biom(m, no, &o, &sink) != MOXI_OK) die("%s", err);
    moxi_close(part);
}
