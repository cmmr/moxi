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
        label = axis_no == 0 ? "sample-id" : x.is_feature ? "feature-id" : "id";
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

enum { AS_STORED = 0, SAMPLES_IN_COLUMNS, SAMPLES_IN_ROWS, AS_BIOM, AS_BIOM_JSON };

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
    if (form >= AS_BIOM) {
        if (!by_samples) die("a BIOM table has features in rows and samples in columns, and this matrix has not both");
        export_biom(m, out, no, form == AS_BIOM_JSON, first, n);
        return;
    }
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
    put_table(out, &s, &ids[0], part[0], &ids[1], part[1], label, sep);
    for (k = 0; k < 2; k++) {
        values_close(m, &ids[k]);
        free(map[k]);
    }
    sheet_free(m, &s);
}

void write_stored_matrix(moxi_file *m, FILE *out, uint32_t matrix_no, int sep) { export_matrix(m, out, matrix_no, sep, AS_STORED, 0, MOXI_ALL); }

/* ---- the command --------------------------------------------------------- */

static uint32_t need_axis(moxi_file *m, const char *path, const char *name)
{
    uint32_t no = moxi_means_samples(name, strlen(name)) ? 0 : moxi_find_axis(m, name, strlen(name));
    if (no == MOXI_NONE) die("%s: there is no axis `%s`", path, show(name));
    return no;
}

/* The only tree with that name, and on that axis; either can be left open. */
static uint32_t find_tree(moxi_file *m, const char *path, const char *name, const char *on)
{
    moxi_info info;
    moxi_tree t;
    moxi_axis x;
    uint32_t i, axis = on != NULL ? need_axis(m, path, on) : MOXI_NONE, found = MOXI_NONE, n = 0;
    strbuf list = {NULL, 0, 0};
    moxi_get_info(m, &info);
    for (i = 0; i < info.n_trees; i++) {
        char text[600];
        moxi_get_tree(m, i, &t);
        if (on != NULL && t.axis != axis) continue;
        if (name != NULL && (strlen(name) != t.name.len || memcmp(name, t.name.ptr, t.name.len) != 0)) continue;
        found = i;
        moxi_get_axis(m, t.axis, &x);
        snprintf(text, sizeof text, "%s`%s` on `%s`", n++ > 0 ? ", " : "", show_n(t.name.ptr, t.name.len), show_n(x.name.ptr, x.name.len));
        buf_put(&list, text, strlen(text));
    }
    if (info.n_trees == 0) die("%s: the file has no tree", path);
    if (n == 0) die("%s: there is no such tree", path);
    if (n > 1) die("%s: there are %u such trees, %s; say which with --tree NAME and --on AXIS", path, (unsigned)n, list.p);
    free(list.p);
    return found;
}

static uint32_t need_matrix(moxi_file *m, const char *path, const char *name)
{
    uint32_t no = moxi_find_matrix(m, name, strlen(name));
    if (no == MOXI_NONE) die("%s: there is no matrix `%s`", path, show(name));
    return no;
}

/* --rows FIRST [LAST], counted from 1. */
static void parse_rows(const flag *f, uint64_t *first, uint64_t *n)
{
    whole a = {0, 0}, b = {0, 0};
    if (!parse_whole(f->value[0], &a) || a.neg || a.mag == 0 || (f->n == 2 && (!parse_whole(f->value[1], &b) || b.neg || b.mag < a.mag)))
        die_usage("export", "--rows needs the numbers of the first and the last row, from 1 on, as in `--rows 1 20`, or one number, and not '%s'", show(f->value[f->n - 1]));
    *first = a.mag - 1;
    *n = f->n == 2 ? b.mag - a.mag + 1 : 1;
}

int cmd_export(int argc, char **argv)
{
    enum { DEFAULT, MATRIX, FIELDS, HISTORY, TREE, ATTRS, ALL } what = DEFAULT;
    static const struct {
        const char *name;
        int min, max, what;
    } FLAGS[] = {{"--matrix", 1, 1, MATRIX}, {"--fields", 0, 0, FIELDS}, {"--history", 0, 0, HISTORY}, {"--tree", 0, 1, TREE}, {"--attributes", 0, 0, ATTRS},
                 {"--all", 1, 1, ALL}, {"--on", 1, 1, 0}, {"--on-matrix-side", 2, 2, 0}, {"--output", 1, 1, 0}, {"--sep", 1, 1, 0}, {"--biom", 0, 1, 0},
                 {"--samples-in-columns", 0, 0, 0}, {"--rows", 1, 2, 0}, {"--types", 0, 1, 0}, {"--nodes", 0, 0, 0}};
    enum { N_FLAGS = sizeof FLAGS / sizeof FLAGS[0] };
    cmdline l;
    const char *path, *to = NULL, *name = NULL, *on = NULL, *side_of = NULL, *side = NULL, *chosen = NULL;
    int sep = 0, form = SAMPLES_IN_ROWS, types = TYPES_NONE, nodes = 0, owner = MOXI_OWNER_AXIS;
    uint64_t first_row = 0, n_rows = MOXI_ALL;
    uint32_t no = 0, first, n;
    size_t i, k;
    moxi_file *m;
    FILE *out;

    split_line(&l, "export", argc, argv);
    if (l.n_operands == 0) die_usage("export", "no file given; it comes first, as in `moxi export study.moxi --matrix 16s`");
    if (l.n_operands > 1) die_usage("export", "unexpected argument '%s' after the file; options begin with two dashes", show(l.operand[1]));
    path = l.operand[0];
    for (i = 0; i < l.n_flags; i++) {
        const flag *f = &l.flags[i];
        const char *v = f->n > 0 ? f->value[0] : NULL;
        for (k = 0; k < N_FLAGS && strcmp(FLAGS[k].name, f->name) != 0; k++) {}
        if (k == N_FLAGS) die_usage("export", "unknown option '%s'", show(f->name));
        check_values("export", f, FLAGS[k].min, FLAGS[k].max);
        for (k = 0; k < i; k++)
            if (strcmp(l.flags[k].name, f->name) == 0) die_usage("export", "%s is given twice", f->name);
        for (k = 0; strcmp(FLAGS[k].name, f->name) != 0; k++) {}
        if (FLAGS[k].what != 0) {
            if (chosen != NULL) die_usage("export", "%s and %s: one thing at a time, or everything with --all", chosen, f->name);
            chosen = f->name;
            what = FLAGS[k].what;
            name = v;
        } else if (strcmp(f->name, "--on") == 0) {
            on = v;
        } else if (strcmp(f->name, "--on-matrix-side") == 0) {
            side_of = v;
            side = f->value[1];
            if (strcmp(side, "rows") != 0 && strcmp(side, "cols") != 0) die_usage("export", "--on-matrix-side: the second value is `rows` or `cols`, and not '%s'", show(side));
        } else if (strcmp(f->name, "--output") == 0) {
            to = v;
        } else if (strcmp(f->name, "--sep") == 0) {
            sep = parse_separator("export", v);
        } else if (strcmp(f->name, "--biom") == 0) {
            if (form == SAMPLES_IN_COLUMNS) die_usage("export", "a BIOM table has the samples in columns anyway; leave out --samples-in-columns");
            if (v != NULL && strcmp(v, "json") != 0 && strcmp(v, "table") != 0) die_usage("export", "--biom takes `json` or `table`, not '%s'", show(v));
            form = v != NULL && strcmp(v, "json") == 0 ? AS_BIOM_JSON : AS_BIOM;
        } else if (strcmp(f->name, "--samples-in-columns") == 0) {
            if (form >= AS_BIOM) die_usage("export", "a BIOM table has the samples in columns anyway; leave out --samples-in-columns");
            form = SAMPLES_IN_COLUMNS;
        } else if (strcmp(f->name, "--rows") == 0) {
            parse_rows(f, &first_row, &n_rows);
        } else if (strcmp(f->name, "--types") == 0) {
            if (v != NULL && strcmp(v, "q2") != 0) die_usage("export", "--types takes `q2` or nothing, not '%s'", show(v));
            types = v != NULL ? TYPES_Q2 : TYPES_MOXI;
        } else {
            nodes = 1;
        }
    }
    if (form != SAMPLES_IN_ROWS && what != DEFAULT && what != MATRIX) die_usage("export", "--biom and --samples-in-columns are for a matrix");
    if (n_rows != MOXI_ALL && what != DEFAULT && what != MATRIX) die_usage("export", "--rows is for a matrix");
    if (types != TYPES_NONE && what != FIELDS && what != HISTORY) die_usage("export", "--types is for --fields and --history");
    if (on != NULL && what != FIELDS && what != TREE) die_usage("export", "--on is for --fields and --tree");
    if (side_of != NULL && (what != FIELDS || on != NULL)) die_usage("export", "--on-matrix-side is for --fields, in place of --on");
    if (nodes && what != TREE) die_usage("export", "--nodes is for --tree");
    if (form == AS_BIOM && sep != 0 && sep != '\t') die_usage("export", "a BIOM table is separated by tabs");
    if (form == AS_BIOM_JSON && sep != 0) die_usage("export", "--sep has no meaning for JSON");
    if (what == ALL && (to != NULL || sep != 0)) die_usage("export", "--all writes into its folder and takes neither --output nor --sep");
    if (sep == 0) sep = '\t';

    /* Find what is asked for before the output file is touched. */
    m = open_moxi(path);
    if (what == DEFAULT) {
        if (moxi_default_matrix(m, &no) != MOXI_OK) die("%s: %s", path, moxi_errmsg(m));
    } else if (what == MATRIX) {
        no = need_matrix(m, path, name);
    } else if (side_of != NULL) {
        no = need_matrix(m, path, side_of);
        owner = strcmp(side, "rows") == 0 ? MOXI_OWNER_MATRIX_ROWS : MOXI_OWNER_MATRIX_COLS;
    } else if (what == FIELDS) {
        no = on == NULL ? 0 : need_axis(m, path, on);
    } else if (what == HISTORY) {
        owner = MOXI_OWNER_HISTORY;
        moxi_fields_of(m, MOXI_OWNER_HISTORY, 0, &first, &n);
        if (n == 0) die("%s: the file has no history", path);
    } else if (what == TREE) {
        no = find_tree(m, path, name, on);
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
        else write_fields_table(m, out, (uint8_t)owner, no, sep, types);
        close_output(out, to);
    }
    moxi_close(m);
    free(l.flags);
    return 0;
}
