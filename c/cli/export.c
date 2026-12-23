/*
 * export.c - `moxi export`: a matrix, a metadata table or a tree as text.
 *
 * Text is written so that `moxi create` reads the same content back. A cell
 * of text that would be read as something else (empty, NA, with outer blanks,
 * with a separator, a line break or a leading quote) stands in double quotes.
 *
 * SPDX-License-Identifier: MIT
 */
#include "cli.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---- columns ------------------------------------------------------------- */

/* A string or enum array, read as text. */
typedef struct texts {
    moxi_array a, levels;
} texts;

static void texts_open(moxi_file *m, uint32_t array_no, texts *t)
{
    read_array(m, array_no, &t->a);
    if (t->a.logical == MOXI_L_ENUM) read_array(m, t->a.child_array, &t->levels);
}

static void texts_close(moxi_file *m, texts *t)
{
    if (t->a.logical == MOXI_L_ENUM) moxi_free_array(m, &t->levels);
    moxi_free_array(m, &t->a);
}

static uint64_t code_at(const moxi_array *a, uint64_t i)
{
    switch (a->type) {
    case MOXI_UINT8: return ((const uint8_t *)a->data)[i];
    case MOXI_UINT16: return ((const uint16_t *)a->data)[i];
    case MOXI_UINT32: return ((const uint32_t *)a->data)[i];
    default: return ((const uint64_t *)a->data)[i];
    }
}

/* Element i; ptr is NULL when it is missing. */
static moxi_str text_at(const texts *t, uint64_t i)
{
    moxi_str s = {NULL, 0};
    int rc = MOXI_OK;
    if (!MOXI_IS_VALID(&t->a, i)) return s;
    if (t->a.logical == MOXI_L_ENUM) rc = moxi_array_string(&t->levels, code_at(&t->a, i), &s);
    else rc = moxi_array_string(&t->a, i, &s);
    if (rc != MOXI_OK) die("a text value is too long");
    return s;
}

/* ---- a metadata table ---------------------------------------------------- */

typedef struct column {
    moxi_str name;
    texts t;          /* string and enum */
    moxi_array ids;   /* ref: the identifiers it points into */
    double *num;      /* float */
    int64_t *whole;   /* integers other than uint64, dates and times */
    int is_ref, is_text;
} column;

static void put_first_cell(FILE *out, moxi_str s, int sep)
{
    /* a leading # would make the row a comment */
    put_cell(out, s.ptr, s.len, sep, s.len > 0 && s.ptr[0] == '#');
}

static void export_fields(moxi_file *m, FILE *out, uint32_t axis_no, int sep, int types)
{
    moxi_axis x;
    moxi_array ids;
    column *col;
    uint32_t first, n, n_cols = 0, j;
    uint64_t i;
    char num[NUMBER_TEXT];
    int rc;

    moxi_get_axis(m, axis_no, &x);
    read_array(m, x.ids_array, &ids);
    moxi_fields_of(m, MOXI_OWNER_AXIS, axis_no, &first, &n);
    col = (column *)cli_alloc(n, sizeof *col);
    for (j = 0; j < n; j++) {
        moxi_field f;
        column *c = &col[n_cols];
        moxi_array *a = &c->t.a;
        moxi_get_field(m, first + j, &f);
        texts_open(m, f.array, &c->t);
        if (a->type == MOXI_LIST) {
            warn("the field '%s' holds lists and is left out", show_n(f.name.ptr, f.name.len));
            texts_close(m, &c->t);
            memset(c, 0, sizeof *c);
            continue;
        }
        c->name = f.name;
        rc = MOXI_OK;
        if (a->logical == MOXI_L_REF) {
            moxi_axis target;
            moxi_get_axis(m, a->logical_param, &target);
            read_array(m, target.ids_array, &c->ids);
            c->is_ref = c->is_text = 1;
        } else if (a->logical == MOXI_L_ENUM || a->type == MOXI_STRING) {
            c->is_text = 1;
        } else if (a->type == MOXI_FLOAT32 || a->type == MOXI_FLOAT64) {
            c->num = (double *)cli_alloc((size_t)a->length, sizeof *c->num);
            rc = moxi_array_as_f64(a, c->num, 0);
        } else if (a->type != MOXI_BOOL && a->type != MOXI_UINT64) {
            c->whole = (int64_t *)cli_alloc((size_t)a->length, sizeof *c->whole);
            rc = moxi_array_as_i64(a, c->whole, 0);
        }
        if (rc != MOXI_OK) die("cannot read the field '%s'", show_n(f.name.ptr, f.name.len));
        n_cols++;
    }

    fputs(x.role == MOXI_ROLE_SAMPLE ? "sample-id" : x.role == MOXI_ROLE_FEATURE ? "feature-id" : "id", out);
    for (j = 0; j < n_cols; j++) {
        putc(sep, out);
        put_cell(out, col[j].name.ptr, col[j].name.len, sep, 0);
    }
    putc('\n', out);
    if (types) {
        /* An empty type leaves the column to its content: bool and dates. */
        fputs("#q2:types", out);
        for (j = 0; j < n_cols; j++) {
            putc(sep, out);
            if (col[j].is_text) fputs("categorical", out);
            else if (col[j].t.a.type != MOXI_BOOL && col[j].t.a.logical == MOXI_L_NONE) fputs("numeric", out);
        }
        putc('\n', out);
    }
    for (i = 0; i < x.length; i++) {
        moxi_str s;
        if (moxi_array_string(&ids, i, &s) != MOXI_OK) die("an identifier is too long");
        put_first_cell(out, s, sep);
        for (j = 0; j < n_cols; j++) {
            const column *c = &col[j];
            const moxi_array *a = &c->t.a;
            putc(sep, out);
            if (!MOXI_IS_VALID(a, i)) continue;
            if (c->is_text) {
                if (!c->is_ref) s = text_at(&c->t, i);
                else if (moxi_array_string(&c->ids, code_at(a, i), &s) != MOXI_OK) die("an identifier is too long");
                put_cell(out, s.ptr != NULL ? s.ptr : "", s.len, sep, 0);
                continue;
            }
            if (a->type == MOXI_BOOL) strcpy(num, MOXI_BIT((const uint8_t *)a->data, i) ? "true" : "false");
            else if (c->num != NULL) format_number(num, c->num[i]);
            else if (c->whole == NULL) sprintf(num, "%" PRIu64, ((const uint64_t *)a->data)[i]);
            else if (a->logical == MOXI_L_DATE) format_date(num, c->whole[i]);
            else if (a->logical == MOXI_L_DATETIME) format_datetime(num, c->whole[i]);
            else sprintf(num, "%" PRId64, c->whole[i]);
            fputs(num, out);
        }
        putc('\n', out);
    }
    for (j = 0; j < n_cols; j++) {
        if (col[j].is_ref) moxi_free_array(m, &col[j].ids);
        texts_close(m, &col[j].t);
        free(col[j].num);
        free(col[j].whole);
    }
    free(col);
    moxi_free_array(m, &ids);
}

/* ---- a matrix ------------------------------------------------------------ */

/* The entry of the axis that each row or column of a matrix describes. */
static uint64_t *read_map(moxi_file *m, uint32_t array_no, uint64_t n)
{
    uint64_t *v = (uint64_t *)cli_alloc((size_t)n, sizeof *v), i;
    moxi_array a;
    if (array_no == MOXI_NONE) {
        for (i = 0; i < n; i++) v[i] = i;
        return v;
    }
    read_array(m, array_no, &a);
    if (a.length != n || moxi_array_as_u64(&a, v, 0) != MOXI_OK) die("cannot read a map");
    moxi_free_array(m, &a);
    return v;
}

/* Turns rows into columns. */
static void transpose(moxi_csr *c)
{
    size_t n = (size_t)c->n_entries, rows = (size_t)c->n_rows, cols = (size_t)c->n_cols, i, r;
    uint64_t *off = (uint64_t *)cli_alloc(cols + 2, sizeof *off);
    uint32_t *ix = (uint32_t *)cli_alloc(n, sizeof *ix);
    double *val = (double *)cli_alloc(n, sizeof *val);
    uint8_t *ok = c->validity != NULL ? bitmap_new(n) : NULL;
    if (rows >= CLI_NONE) die("the matrix has too many rows");
    for (i = 0; i < n; i++) off[c->indices[i] + 2]++;
    for (i = 2; i < cols + 2; i++) off[i] += off[i - 1];
    for (r = 0; r < rows; r++)
        for (i = (size_t)c->offsets[r]; i < c->offsets[r + 1]; i++) {
            size_t to = (size_t)off[c->indices[i] + 1]++;
            ix[to] = (uint32_t)r;
            val[to] = c->values[i];
            if (ok != NULL && MOXI_BIT(c->validity, i)) SET_BIT(ok, to);
        }
    c->offsets = off;
    c->indices = ix;
    c->values = val;
    c->validity = ok;
    c->n_rows = cols;
    c->n_cols = rows;
}

/* The level fields of the taxonomy of an axis, or NULL without one. */
static texts *open_taxonomy(moxi_file *m, uint32_t axis_no, uint32_t *n_levels, const char ***letters)
{
    moxi_info info;
    moxi_hierarchy h = {{NULL, 0}, 0, 0, 0}, x;
    uint32_t i, found = MOXI_NONE;
    texts *t;
    int all = 1;
    moxi_get_info(m, &info);
    for (i = 0; i < info.n_hierarchies; i++) {
        moxi_get_hierarchy(m, i, &x);
        if (x.axis != axis_no) continue;
        if (found == MOXI_NONE || (x.name.len == 8 && memcmp(x.name.ptr, "taxonomy", 8) == 0)) found = i, h = x;
    }
    if (found == MOXI_NONE) return NULL;
    t = (texts *)cli_alloc(h.n_levels, sizeof *t);
    *letters = (const char **)cli_alloc(h.n_levels, sizeof **letters);
    for (i = 0; i < h.n_levels; i++) {
        moxi_level lv;
        moxi_field f;
        char name[32];
        moxi_get_level(m, h.first_level + i, &lv);
        moxi_get_field(m, lv.field, &f);
        texts_open(m, f.array, &t[i]);
        name[0] = '\0';
        if (f.name.len < sizeof name) {
            memcpy(name, f.name.ptr, f.name.len);
            name[f.name.len] = '\0';
        }
        (*letters)[i] = rank_letters(name);
        if ((*letters)[i] == NULL) all = 0;
    }
    /* Prefixes only say which level is which when every level has one. */
    if (!all) memset((void *)*letters, 0, h.n_levels * sizeof **letters);
    *n_levels = h.n_levels;
    return t;
}

static void put_lineage(FILE *out, const texts *t, const char *const *letters, uint32_t n_levels, uint64_t entry)
{
    uint32_t l, n = n_levels;
    if (letters[0] == NULL)
        while (n > 0 && text_at(&t[n - 1], entry).ptr == NULL) n--;
    for (l = 0; l < n; l++) {
        moxi_str s = text_at(&t[l], entry);
        if (l > 0) fputs("; ", out);
        if (letters[l] != NULL) fprintf(out, "%s__", letters[l]);
        if (s.ptr == NULL) continue;
        if (memchr(s.ptr, ';', s.len) != NULL || memchr(s.ptr, '\t', s.len) != NULL || memchr(s.ptr, '\n', s.len) != NULL ||
            memchr(s.ptr, '\r', s.len) != NULL)
            die("the taxon '%s' cannot stand in a lineage; use --features", show_n(s.ptr, s.len));
        fwrite(s.ptr, 1, s.len, out);
    }
}

/* An identifier in a BIOM table, which has no quotes. */
static void put_plain(FILE *out, moxi_str s)
{
    if (memchr(s.ptr, '\t', s.len) != NULL || memchr(s.ptr, '\n', s.len) != NULL || memchr(s.ptr, '\r', s.len) != NULL)
        die("the identifier '%s' cannot stand in a BIOM table", show_n(s.ptr, s.len));
    fwrite(s.ptr, 1, s.len, out);
}

static void export_matrix(moxi_file *m, FILE *out, uint32_t no, int sep, int biom, int samples_in_rows)
{
    moxi_matrix x;
    moxi_csr csr;
    moxi_csr own;
    moxi_axis row_axis;
    moxi_array row_ids, col_ids;
    uint64_t *row_map, *col_map, r, j, i;
    uint32_t row_no, col_no, n_levels = 0;
    texts *tax = NULL;
    const char **letters = NULL;
    char num[NUMBER_TEXT];
    int flip, rounded = 0;

    moxi_get_matrix(m, no, &x);
    /* Features go in rows unless samples are asked for there. A matrix that is
     * not samples by something is written as it is stored. */
    flip = x.row_axis == 0 && x.col_axis != 0;
    if (samples_in_rows && (x.row_axis == 0) != (x.col_axis == 0)) flip = !flip;
    if (biom && ((x.row_axis == 0) == (x.col_axis == 0) || samples_in_rows))
        die("a BIOM table has features in rows and samples in columns");
    if (moxi_read_matrix_csr(m, no, &csr, nan("")) != MOXI_OK) die("cannot read the matrix: %s", moxi_errmsg(m));
    own = csr;
    row_map = read_map(m, x.row_map, x.n_rows);
    col_map = read_map(m, x.col_map, x.n_cols);
    row_no = x.row_axis;
    col_no = x.col_axis;
    if (flip) {
        uint64_t *map = row_map;
        row_map = col_map;
        col_map = map;
        row_no = x.col_axis;
        col_no = x.row_axis;
        transpose(&own);
    }
    moxi_get_axis(m, row_no, &row_axis);
    read_array(m, row_axis.ids_array, &row_ids);
    {
        moxi_axis col_axis;
        moxi_get_axis(m, col_no, &col_axis);
        read_array(m, col_axis.ids_array, &col_ids);
    }
    if (biom) tax = open_taxonomy(m, row_no, &n_levels, &letters);

    if (biom) fputs("# Constructed from biom file\n#OTU ID", out);
    else put_first_cell(out, row_axis.name, sep);
    for (j = 0; j < own.n_cols; j++) {
        moxi_str s;
        putc(sep, out);
        if (moxi_array_string(&col_ids, col_map[j], &s) != MOXI_OK) die("an identifier is too long");
        if (biom) put_plain(out, s);
        else put_cell(out, s.ptr, s.len, sep, 0);
    }
    if (tax != NULL) fputs("\ttaxonomy", out);
    putc('\n', out);
    for (r = 0; r < own.n_rows; r++) {
        moxi_str s;
        if (moxi_array_string(&row_ids, row_map[r], &s) != MOXI_OK) die("an identifier is too long");
        if (biom) put_plain(out, s);
        else put_first_cell(out, s, sep);
        i = own.offsets[r];
        for (j = 0; j < own.n_cols; j++) {
            putc(sep, out);
            if (i >= own.offsets[r + 1] || own.indices[i] != j) {
                putc('0', out);
                continue;
            }
            if (own.validity != NULL && !MOXI_BIT(own.validity, i)) {
                fputs("NA", out);
            } else {
                double v = own.values[i];
                if ((x.elem_type == MOXI_INT64 || x.elem_type == MOXI_UINT64) && (v > 9007199254740992.0 || v < -9007199254740992.0))
                    rounded = 1;
                format_number(num, v);
                fputs(num, out);
            }
            i++;
        }
        if (tax != NULL) {
            putc('\t', out);
            put_lineage(out, tax, letters, n_levels, row_map[r]);
        }
        putc('\n', out);
    }
    if (rounded) warn("the matrix holds integers above 2^53, which may have been rounded");

    if (tax != NULL) {
        uint32_t l;
        for (l = 0; l < n_levels; l++) texts_close(m, &tax[l]);
        free(tax);
        free(letters);
    }
    if (flip) {
        free(own.offsets);
        free(own.indices);
        free(own.values);
        free(own.validity);
    }
    moxi_free_csr(m, &csr);
    moxi_free_array(m, &row_ids);
    moxi_free_array(m, &col_ids);
    free(row_map);
    free(col_map);
}

/* ---- the command --------------------------------------------------------- */

static uint32_t need_axis(moxi_file *m, const char *path, const char *name, size_t len)
{
    uint32_t no = moxi_find_axis(m, name, len);
    if (no == MOXI_NONE) die("%s: there is no axis '%s'", path, show_n(name, len));
    return no;
}

/* The tree that AXIS or AXIS:NAME stands for. */
static uint32_t find_tree(moxi_file *m, const char *path, const char *text)
{
    moxi_info info;
    moxi_tree t;
    uint32_t i, axis = moxi_find_axis(m, text, strlen(text)), found = MOXI_NONE, n = 0;
    const char *name = NULL;
    if (axis == MOXI_NONE) {
        const char *colon = strchr(text, ':');
        if (colon == NULL) need_axis(m, path, text, strlen(text));
        else {
            axis = need_axis(m, path, text, (size_t)(colon - text));
            name = colon + 1;
        }
    }
    moxi_get_info(m, &info);
    for (i = 0; i < info.n_trees; i++) {
        moxi_get_tree(m, i, &t);
        if (t.axis != axis) continue;
        if (name != NULL && (strlen(name) != t.name.len || memcmp(name, t.name.ptr, t.name.len) != 0)) continue;
        found = i;
        n++;
    }
    if (n == 0) die("%s: there is no tree '%s'", path, show(text));
    if (n > 1) die("%s: the axis '%s' has %u trees; name one as AXIS:NAME", path, show(text), (unsigned)n);
    return found;
}

int cmd_export(int argc, char **argv)
{
    args a = {"export", 0, 0, NULL, 0, NULL, {NULL, 0, 0}};
    enum { DEFAULT, MATRIX, FIELDS, TREE } what = DEFAULT;
    const char *opt, *operand, *path = NULL, *to = NULL, *name = NULL;
    int sep = 0, biom = 0, samples_in_rows = 0, types = 0, n_what = 0;
    uint32_t no = 0;
    moxi_file *m;
    FILE *out;

    a.argc = argc;
    a.argv = argv;
    while ((opt = next_arg(&a, &operand)) != NULL || operand != NULL) {
        if (opt == NULL) {
            if (path != NULL) die_usage("export", "one file at a time, please");
            path = operand;
        } else if (strcmp(opt, "-m") == 0 || strcmp(opt, "--matrix") == 0) {
            name = arg_value(&a), what = MATRIX, n_what++;
        } else if (strcmp(opt, "-s") == 0 || strcmp(opt, "--samples") == 0) {
            name = NULL, what = FIELDS, n_what++;
        } else if (strcmp(opt, "-f") == 0 || strcmp(opt, "--features") == 0) {
            name = arg_value(&a), what = FIELDS, n_what++;
        } else if (strcmp(opt, "-t") == 0 || strcmp(opt, "--tree") == 0) {
            name = arg_value(&a), what = TREE, n_what++;
        } else if (strcmp(opt, "-o") == 0 || strcmp(opt, "--output") == 0) {
            to = arg_value(&a);
        } else if (strcmp(opt, "--sep") == 0) {
            sep = parse_separator(&a, arg_value(&a));
        } else if (strcmp(opt, "--biom") == 0) {
            biom = 1;
        } else if (strcmp(opt, "--samples-in-rows") == 0) {
            samples_in_rows = 1;
        } else if (strcmp(opt, "--types") == 0) {
            types = 1;
        } else {
            die_usage("export", "unknown option '%s'", show(opt));
        }
    }
    if (path == NULL) die_usage("export", "no file given");
    if (n_what > 1) die_usage("export", "one matrix, table or tree at a time, please");
    if (what == FIELDS || what == TREE) {
        if (biom || samples_in_rows) die_usage("export", "--biom and --samples-in-rows are for a matrix");
    }
    if (types && what != FIELDS) die_usage("export", "--types is for metadata");
    if (biom && sep != 0 && sep != '\t') die_usage("export", "a BIOM table is separated by tabs");
    if (sep == 0) sep = '\t';

    /* Find what is asked for before the output file is touched. */
    m = open_moxi(path);
    if (what == DEFAULT) {
        if (moxi_default_matrix(m, &no) != MOXI_OK) {
            moxi_info info;
            moxi_get_info(m, &info);
            if (info.n_matrices == 0) die("%s: the file has no matrix", path);
            die("%s: the file has %u matrices and no default; choose one with --matrix", path, (unsigned)info.n_matrices);
        }
    } else if (what == MATRIX) {
        no = moxi_find_matrix(m, name, strlen(name));
        if (no == MOXI_NONE) die("%s: there is no matrix '%s'", path, show(name));
    } else if (what == FIELDS) {
        no = name == NULL ? 0 : need_axis(m, path, name, strlen(name));
    } else {
        no = find_tree(m, path, name);
    }
    if (moxi_validate(m) != MOXI_OK) die("%s: %s", path, moxi_errmsg(m));

    out = open_output(to);
    if (what == TREE) write_newick(out, m, no);
    else if (what == FIELDS) export_fields(m, out, no, sep, types);
    else export_matrix(m, out, no, sep, biom, samples_in_rows);
    close_output(out, to);
    moxi_close(m);
    free(a.name.p);
    return 0;
}
