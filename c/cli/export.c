/*
 * export.c - `moxi export`: parts of a file as text.
 *
 * Text is written so that `moxi create` reads the same content back. A cell
 * of text that would be read as something else (empty, NA, with outer blanks,
 * with a separator, a line break or a leading quote) stands in double quotes.
 *
 * SPDX-License-Identifier: MIT
 */
#include "cli.h"

#include <stdlib.h>
#include <string.h>

/* ---- a metadata table ---------------------------------------------------- */

static void put_first_cell(FILE *out, moxi_str s, int sep)
{
    /* a leading # would make the row a comment */
    put_cell(out, s.ptr, s.len, sep, s.len > 0 && s.ptr[0] == '#');
}

/* A name for the column of reasons that no field has. */
static void name_reasons(strbuf *name, moxi_file *m, uint8_t owner_type, uint32_t owner, moxi_str field)
{
    name->n = 0;
    buf_put(name, field.ptr, field.len);
    buf_put(name, " (reason)", 9);
    while (moxi_find_field(m, owner_type, owner, name->p, name->n) != MOXI_NONE) buf_char(name, '*');
}

/* The word of QIIME 2 for a type, or nothing where the content says it. */
static const char *q2_type(const values *v)
{
    if (values_are_text(v) || v->a.type == MOXI_LIST) return "categorical";
    return v->a.type != MOXI_BOOL && v->a.logical == MOXI_L_NONE ? "numeric" : "";
}

void write_fields_table(moxi_file *m, FILE *out, uint8_t owner_type, uint32_t owner, int sep, int types)
{
    values ids, *v, *why;
    moxi_field f;
    uint64_t n = 0, i;
    uint32_t *map = NULL;
    uint32_t first, n_cols, j, axis_no = owner;
    const char *label = "step";
    strbuf text = {NULL, 0, 0};
    int with_ids = owner_type != MOXI_OWNER_HISTORY, dropped = 0;

    memset(&ids, 0, sizeof ids);
    moxi_fields_of(m, owner_type, owner, &first, &n_cols);
    if (owner_type == MOXI_OWNER_MATRIX_ROWS || owner_type == MOXI_OWNER_MATRIX_COLS) {
        moxi_matrix x;
        int rows = owner_type == MOXI_OWNER_MATRIX_ROWS;
        moxi_get_matrix(m, owner, &x);
        axis_no = rows ? x.row_axis : x.col_axis;
        n = rows ? x.n_rows : x.n_cols;
        map = read_map(m, rows ? x.row_map : x.col_map, n);
    }
    if (with_ids) {
        moxi_axis x;
        moxi_get_axis(m, axis_no, &x);
        values_open(m, x.ids_array, &ids);
        if (map == NULL) n = x.length;
        label = x.role == MOXI_ROLE_SAMPLE ? "sample-id" : x.role == MOXI_ROLE_FEATURE ? "feature-id" : "id";
    }
    v = (values *)cli_alloc(n_cols, sizeof *v);
    why = (values *)cli_alloc(n_cols, sizeof *why);
    for (j = 0; j < n_cols; j++) {
        moxi_get_field(m, first + j, &f);
        values_open(m, f.array, &v[j]);
        if (!with_ids) n = v[j].a.length;
        if (f.reason_array == MOXI_NONE) continue;
        if (types == TYPES_MOXI) values_open(m, f.reason_array, &why[j]);
        else dropped = 1;
    }
    if (dropped) warn("the reasons for missing values are left out; --types keeps them");

    fputs(label, out);
    for (j = 0; j < n_cols; j++) {
        moxi_get_field(m, first + j, &f);
        putc(sep, out);
        put_cell(out, f.name.ptr, f.name.len, sep, 0);
        if (why[j].a.type == 0) continue;
        name_reasons(&text, m, owner_type, owner, f.name);
        putc(sep, out);
        put_cell(out, text.p, text.n, sep, 0);
    }
    putc('\n', out);
    if (types != TYPES_NONE) fputs(types == TYPES_MOXI ? TYPES_ROW : Q2_TYPES_ROW, out);
    for (j = 0; types != TYPES_NONE && j < n_cols; j++) {
        moxi_get_field(m, first + j, &f);
        putc(sep, out);
        if (types == TYPES_Q2) {
            fputs(q2_type(&v[j]), out);
            continue;
        }
        text.n = 0;
        put_type(&text, m, f.array);
        put_cell(out, text.p, text.n, sep, 0);
        if (why[j].a.type == 0) continue;
        text.n = 0;
        buf_put(&text, "reason(", 7);
        put_item(&text, f.name.ptr, f.name.len);
        buf_char(&text, ';');
        put_type(&text, m, f.reason_array);
        buf_char(&text, ')');
        putc(sep, out);
        put_cell(out, text.p, text.n, sep, 0);
    }
    if (types != TYPES_NONE) putc('\n', out);

    for (i = 0; i < n; i++) {
        if (with_ids) put_first_cell(out, values_str(&ids, map != NULL ? map[i] : i), sep);
        else fprintf(out, "%" PRIu64, i + 1);
        for (j = 0; j < n_cols; j++) {
            putc(sep, out);
            text.n = 0;
            if (put_value(&text, &v[j], i)) put_cell(out, text.p != NULL ? text.p : "", text.n, sep, 0);
            if (why[j].a.type == 0) continue;
            putc(sep, out);
            text.n = 0;
            if (put_value(&text, &why[j], i)) put_cell(out, text.p != NULL ? text.p : "", text.n, sep, 0);
        }
        putc('\n', out);
    }
    for (j = 0; j < n_cols; j++) {
        values_close(m, &v[j]);
        if (why[j].a.type != 0) values_close(m, &why[j]);
    }
    if (with_ids) values_close(m, &ids);
    free(v);
    free(why);
    free(map);
    free(text.p);
}

/* ---- a matrix ------------------------------------------------------------ */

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

/* The level fields of the taxonomy of an axis, or NULL without one. */
static values *open_taxonomy(moxi_file *m, uint32_t axis_no, uint32_t *n_levels, const char ***letters)
{
    moxi_info info;
    moxi_hierarchy h = {{NULL, 0}, 0, 0, 0}, x;
    uint32_t i, found = MOXI_NONE;
    values *t;
    int all = 1;
    moxi_get_info(m, &info);
    for (i = 0; i < info.n_hierarchies; i++) {
        moxi_get_hierarchy(m, i, &x);
        if (x.axis != axis_no) continue;
        if (found == MOXI_NONE || (x.name.len == 8 && memcmp(x.name.ptr, "taxonomy", 8) == 0)) found = i, h = x;
    }
    if (found == MOXI_NONE) return NULL;
    t = (values *)cli_alloc(h.n_levels, sizeof *t);
    *letters = (const char **)cli_alloc(h.n_levels, sizeof **letters);
    for (i = 0; i < h.n_levels; i++) {
        moxi_level lv;
        moxi_field f;
        char name[32];
        moxi_get_level(m, h.first_level + i, &lv);
        moxi_get_field(m, lv.field, &f);
        values_open(m, f.array, &t[i]);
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

static void put_lineage(FILE *out, const values *t, const char *const *letters, uint32_t n_levels, uint64_t entry)
{
    uint32_t l, n = n_levels;
    if (letters[0] == NULL)
        while (n > 0 && values_str(&t[n - 1], entry).ptr == NULL) n--;
    for (l = 0; l < n; l++) {
        moxi_str s = values_str(&t[l], entry);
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

/* Writes a table of numbers. */
static void put_table(FILE *out, const sheet *s, const values *row_ids, const uint32_t *row_map, const values *col_ids, const uint32_t *col_map,
                      moxi_str label, int sep)
{
    uint64_t r, j;
    put_first_cell(out, label, sep);
    for (j = 0; j < s->n_cols; j++) {
        moxi_str id = values_str(col_ids, col_map[j]);
        putc(sep, out);
        put_cell(out, id.ptr, id.len, sep, 0);
    }
    putc('\n', out);
    for (r = 0; r < s->n_rows; r++) {
        put_first_cell(out, values_str(row_ids, row_map[r]), sep);
        put_row(out, s, r, sep);
        putc('\n', out);
    }
}

static void put_biom_table(moxi_file *m, FILE *out, const sheet *s, const values *row_ids, const uint32_t *row_map, const values *col_ids,
                           const uint32_t *col_map, uint32_t row_axis)
{
    uint32_t n_levels = 0, l;
    const char **letters = NULL;
    values *tax = open_taxonomy(m, row_axis, &n_levels, &letters);
    uint64_t r, j;
    fputs("# Constructed from biom file\n#OTU ID", out);
    for (j = 0; j < s->n_cols; j++) {
        putc('\t', out);
        put_plain(out, values_str(col_ids, col_map[j]));
    }
    fputs(tax != NULL ? "\ttaxonomy\n" : "\n", out);
    for (r = 0; r < s->n_rows; r++) {
        put_plain(out, values_str(row_ids, row_map[r]));
        put_row(out, s, r, '\t');
        if (tax != NULL) {
            putc('\t', out);
            put_lineage(out, tax, letters, n_levels, row_map[r]);
        }
        putc('\n', out);
    }
    if (tax == NULL) return;
    for (l = 0; l < n_levels; l++) values_close(m, &tax[l]);
    free(tax);
    free((void *)letters);
}

enum { AS_STORED = 0, FEATURES_IN_ROWS, SAMPLES_IN_ROWS, AS_BIOM };

/* Writes n rows of a matrix from `first` on. They are columns of the table when
 * that has the other orientation. */
static void export_matrix(moxi_file *m, FILE *out, uint32_t no, int sep, int form, uint64_t first, uint64_t n)
{
    moxi_matrix x;
    sheet s;
    uint32_t axis_no[2];
    uint32_t *map[2], *part[2];
    values ids[2];
    moxi_axis row_axis;
    moxi_str label = {"id", 2};
    int k, flip = 0, by_samples;

    moxi_get_matrix(m, no, &x);
    /* A matrix that is not samples by something is written as it is stored. */
    by_samples = (x.row_axis == 0) != (x.col_axis == 0);
    if (form == AS_BIOM && !by_samples) die("a BIOM table has features in rows and samples in columns, and this matrix has not both");
    if (form != AS_STORED && by_samples) flip = (x.row_axis == 0) != (form == SAMPLES_IN_ROWS);
    sheet_read(m, no, first, n, flip, &s);
    axis_no[flip] = x.row_axis;
    axis_no[!flip] = x.col_axis;
    map[flip] = read_map(m, x.row_map, x.n_rows);
    map[!flip] = read_map(m, x.col_map, x.n_cols);
    part[flip] = map[flip] + first;
    part[!flip] = map[!flip];
    moxi_get_axis(m, axis_no[0], &row_axis);
    for (k = 0; k < 2; k++) {
        moxi_axis ax;
        moxi_get_axis(m, axis_no[k], &ax);
        values_open(m, ax.ids_array, &ids[k]);
    }
    if (form != AS_STORED) label = row_axis.name;
    if (form == AS_BIOM) put_biom_table(m, out, &s, &ids[0], part[0], &ids[1], part[1], axis_no[0]);
    else put_table(out, &s, &ids[0], part[0], &ids[1], part[1], label, sep);
    for (k = 0; k < 2; k++) {
        values_close(m, &ids[k]);
        free(map[k]);
    }
    sheet_free(m, &s);
}

void write_stored_matrix(moxi_file *m, FILE *out, uint32_t matrix_no, int sep) { export_matrix(m, out, matrix_no, sep, AS_STORED, 0, MOXI_ALL); }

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

static uint32_t need_matrix(moxi_file *m, const char *path, const char *name)
{
    uint32_t no = moxi_find_matrix(m, name, strlen(name));
    if (no == MOXI_NONE) die("%s: there is no matrix '%s'", path, show(name));
    return no;
}

/* Rows of a matrix, FROM-TO or a single number, counted from 1. */
static void parse_rows(const char *text, uint64_t *first, uint64_t *n)
{
    char *from = join_path("", text), *dash = strchr(from, '-');
    whole a = {0, 0}, b;
    if (dash != NULL) *dash = '\0';
    if (!parse_whole(from, &a) || a.neg || a.mag == 0 || (dash != NULL && (!parse_whole(dash + 1, &b) || b.neg || b.mag < a.mag)))
        die_usage("export", "--rows needs numbers from 1 on, as in 1-20 or 7, not '%s'", show(text));
    *first = a.mag - 1;
    *n = dash != NULL ? b.mag - a.mag + 1 : 1;
    free(from);
}

int cmd_export(int argc, char **argv)
{
    args a = {"export", 0, 0, NULL, 0, NULL, {NULL, 0, 0}};
    enum { DEFAULT, MATRIX, FIELDS, ROWS, COLS, HISTORY, TREE, ATTRS, ALL } what = DEFAULT;
    const char *opt, *operand, *path = NULL, *to = NULL, *name = NULL;
    int sep = 0, form = FEATURES_IN_ROWS, types = TYPES_NONE, nodes = 0, n_what = 0;
    uint64_t first_row = 0, n_rows = MOXI_ALL;
    uint32_t no = 0, first, n;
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
        } else if (strcmp(opt, "--matrix-rows") == 0) {
            name = arg_value(&a), what = ROWS, n_what++;
        } else if (strcmp(opt, "--matrix-cols") == 0) {
            name = arg_value(&a), what = COLS, n_what++;
        } else if (strcmp(opt, "--history") == 0) {
            what = HISTORY, n_what++;
        } else if (strcmp(opt, "-t") == 0 || strcmp(opt, "--tree") == 0) {
            name = arg_value(&a), what = TREE, n_what++;
        } else if (strcmp(opt, "--attributes") == 0) {
            what = ATTRS, n_what++;
        } else if (strcmp(opt, "--all") == 0) {
            name = arg_value(&a), what = ALL, n_what++;
        } else if (strcmp(opt, "-o") == 0 || strcmp(opt, "--output") == 0) {
            to = arg_value(&a);
        } else if (strcmp(opt, "--sep") == 0) {
            sep = parse_separator(&a, arg_value(&a));
        } else if (strcmp(opt, "--biom") == 0) {
            if (form == SAMPLES_IN_ROWS) die_usage("export", "a BIOM table has features in rows");
            form = AS_BIOM;
        } else if (strcmp(opt, "--samples-in-rows") == 0) {
            if (form == AS_BIOM) die_usage("export", "a BIOM table has features in rows");
            form = SAMPLES_IN_ROWS;
        } else if (strcmp(opt, "--rows") == 0) {
            parse_rows(arg_value(&a), &first_row, &n_rows);
        } else if (strcmp(opt, "--types") == 0) {
            types = TYPES_MOXI;
            if (a.inline_value != NULL) {
                const char *v = arg_value(&a);
                if (strcmp(v, "q2") != 0) die_usage("export", "--types can be --types or --types=q2, not '%s'", show(v));
                types = TYPES_Q2;
            }
        } else if (strcmp(opt, "--nodes") == 0) {
            nodes = 1;
        } else {
            die_usage("export", "unknown option '%s'", show(opt));
        }
    }
    if (path == NULL) die_usage("export", "no file given");
    if (n_what > 1) die_usage("export", "one matrix, table or tree at a time, please, or --all");
    if (form != FEATURES_IN_ROWS && what != DEFAULT && what != MATRIX) die_usage("export", "--biom and --samples-in-rows are for a matrix");
    if (n_rows != MOXI_ALL && what != DEFAULT && what != MATRIX) die_usage("export", "--rows is for a matrix");
    if (types != TYPES_NONE && what != FIELDS && what != ROWS && what != COLS && what != HISTORY)
        die_usage("export", "--types is for metadata");
    if (nodes && what != TREE) die_usage("export", "--nodes is for a tree");
    if (form == AS_BIOM && sep != 0 && sep != '\t') die_usage("export", "a BIOM table is separated by tabs");
    if (what == ALL && (to != NULL || sep != 0)) die_usage("export", "--all writes into its folder and takes neither --output nor --sep");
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
    } else if (what == MATRIX || what == ROWS || what == COLS) {
        no = need_matrix(m, path, name);
    } else if (what == FIELDS) {
        no = name == NULL ? 0 : need_axis(m, path, name, strlen(name));
    } else if (what == HISTORY) {
        moxi_fields_of(m, MOXI_OWNER_HISTORY, 0, &first, &n);
        if (n == 0) die("%s: the file has no history", path);
    } else if (what == TREE) {
        no = find_tree(m, path, name);
    }
    if (n_rows != MOXI_ALL) {
        moxi_matrix x;
        moxi_get_matrix(m, no, &x);
        if (first_row >= x.n_rows || n_rows > x.n_rows - first_row) die("%s: the matrix has only %" PRIu64 " rows", path, x.n_rows);
    }
    if (moxi_validate(m) != MOXI_OK) die("%s: %s", path, moxi_errmsg(m));

    if (what == ALL) {
        export_folder(m, name);
    } else {
        out = open_output(to);
        if (what == TREE && nodes) write_nodes(out, m, no, sep);
        else if (what == TREE) write_newick(out, m, no);
        else if (what == ATTRS) write_attrs_table(m, out, ATTRS_DATA, sep);
        else if (what == DEFAULT || what == MATRIX) export_matrix(m, out, no, sep, form, first_row, n_rows);
        else
            write_fields_table(m, out, what == FIELDS ? MOXI_OWNER_AXIS : what == ROWS ? MOXI_OWNER_MATRIX_ROWS
                                       : what == COLS ? MOXI_OWNER_MATRIX_COLS : MOXI_OWNER_HISTORY, no, sep, types);
        close_output(out, to);
    }
    moxi_close(m);
    free(a.name.p);
    return 0;
}
