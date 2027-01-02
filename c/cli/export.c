/*
 * export.c - `moxi export`: what to write, and where to.
 *
 * The names of axes, matrices, trees and hierarchies are one set, so WHAT is mostly names. Everything that
 * is asked for goes into a selection, and one of the formats writes it: plain tables (tables.c), on
 * standard output or as a folder (folder.c); SQL (sql.c); or BIOM (biom.c).
 *
 * SPDX-License-Identifier: MIT
 */
#include "cli.h"

#include <stdlib.h>
#include <string.h>

/* ---- the selection --------------------------------------------------------- */

static void select_fields(selection *s, uint8_t owner_type, uint32_t owner)
{
    uint32_t first, n, i;
    moxi_fields_of(s->m, owner_type, owner, &first, &n);
    for (i = first; i < first + n; i++) s->field[i] = 1;
}

static void select_axis(selection *s, uint32_t no)
{
    s->axis[no] = 1;
    select_fields(s, MOXI_OWNER_AXIS, no);
}

static void select_side(selection *s, uint32_t no, int cols)
{
    const uint8_t owner = cols ? MOXI_OWNER_MATRIX_COLS : MOXI_OWNER_MATRIX_ROWS;
    uint32_t n;
    moxi_fields_of(s->m, owner, no, NULL, &n);
    if (n > 0) s->side[2 * (size_t)no + (size_t)cols] = 1;
    select_fields(s, owner, no);
}

/* A matrix brings the fields of its sides along. */
static void select_matrix(selection *s, uint32_t no)
{
    if (!s->matrix[no]) s->matrix[no] = IS_WIDE;
    select_side(s, no, 0);
    select_side(s, no, 1);
}

/* A hierarchy is its levels: a table of its axis, with these fields. */
static void select_hierarchy(selection *s, uint32_t no)
{
    moxi_hierarchy h;
    uint32_t k;
    moxi_get_hierarchy(s->m, no, &h);
    s->hierarchy[no] = s->axis[h.axis] = 1;
    for (k = 0; k < h.n_levels; k++) {
        moxi_level lv;
        moxi_get_level(s->m, h.first_level + k, &lv);
        s->field[lv.field] = 1;
        if (lv.confidence_field != MOXI_NONE) s->field[lv.confidence_field] = 1;
    }
}

static void select_rest(selection *s) /* everything but matrices */
{
    uint32_t i;
    for (i = 0; i < s->n.n_axes; i++) select_axis(s, i);
    for (i = 0; i < s->n.n_trees; i++) s->tree[i] = 1;
    for (i = 0; i < s->n.n_hierarchies; i++) s->hierarchy[i] = 1;
    select_fields(s, MOXI_OWNER_HISTORY, 0);
    s->attributes = s->history = 1;
}

/* The object of this name: its kind, as in owner codes, and its number. Both sides of a matrix have names
 * as well. With nocase, letter case does not count. */
static int find_name(const selection *s, const char *name, int nocase, uint8_t *kind, uint32_t *no)
{
    static const char *const ends[2] = {"_attached_rows", "_attached_cols"};
    const size_t n = strlen(name), end = strlen(ends[0]);
    uint32_t i;
    int k;
    for (k = 0; k < 4; k++) {
        static const uint8_t kinds[4] = {MOXI_OWNER_AXIS, MOXI_OWNER_MATRIX, MOXI_OWNER_TREE, MOXI_OWNER_HIERARCHY};
        for (i = 0;; i++) {
            moxi_axis a;
            moxi_matrix x;
            moxi_tree t;
            moxi_hierarchy h;
            moxi_str own;
            if (k == 0 ? moxi_get_axis(s->m, i, &a) != MOXI_OK : k == 1 ? moxi_get_matrix(s->m, i, &x) != MOXI_OK : k == 2 ? moxi_get_tree(s->m, i, &t) != MOXI_OK : moxi_get_hierarchy(s->m, i, &h) != MOXI_OK) break;
            own = k == 0 ? a.name : k == 1 ? x.name : k == 2 ? t.name : h.name;
            if (own.len == n && (memcmp(own.ptr, name, n) == 0 || (nocase && moxi_same_name(own.ptr, own.len, name, n)))) {
                *kind = kinds[k];
                *no = i;
                return 1;
            }
            if (k == 1 && n == own.len + end && memcmp(own.ptr, name, own.len) == 0) {
                const int cols = same_nocase(name + own.len, ends[1]);
                if (!cols && !same_nocase(name + own.len, ends[0])) continue;
                *kind = cols ? MOXI_OWNER_MATRIX_COLS : MOXI_OWNER_MATRIX_ROWS;
                *no = i;
                return 1;
            }
        }
    }
    return 0;
}

static void need_name(const selection *s, const char *path, const char *name, uint8_t *kind, uint32_t *no)
{
    if (moxi_means_samples(name, strlen(name))) name = MOXI_SAMPLES;
    if (find_name(s, name, 0, kind, no)) return;
    if (find_name(s, name, 1, kind, no)) die("%s: nothing is called `%s`; there is one that differs in letter case, and names are looked for as they are", path, show(name));
    die("%s: there is no axis, matrix, tree or hierarchy `%s`", path, show(name));
}

static void select_name(selection *s, const char *path, const char *name)
{
    uint8_t kind;
    uint32_t no, n;
    need_name(s, path, name, &kind, &no);
    switch (kind) {
    case MOXI_OWNER_AXIS: select_axis(s, no); break;
    case MOXI_OWNER_MATRIX: select_matrix(s, no); break;
    case MOXI_OWNER_TREE: s->tree[no] = 1; break;
    case MOXI_OWNER_HIERARCHY: select_hierarchy(s, no); break;
    default:
        moxi_fields_of(s->m, kind, no, NULL, &n);
        if (n == 0) die("%s: the %s of this matrix have no fields of their own", path, kind == MOXI_OWNER_MATRIX_ROWS ? "rows" : "columns");
        select_side(s, no, kind == MOXI_OWNER_MATRIX_COLS);
    }
}

static uint32_t need_axis(const selection *s, const char *path, const char *option, const char *name)
{
    uint8_t kind;
    uint32_t no;
    need_name(s, path, name, &kind, &no);
    if (kind != MOXI_OWNER_AXIS) die("%s: %s: `%s` is not an axis", path, option, show(name));
    return no;
}

static uint32_t need_matrix(const selection *s, const char *path, const char *option, const char *name)
{
    uint8_t kind;
    uint32_t no;
    need_name(s, path, name, &kind, &no);
    if (kind != MOXI_OWNER_MATRIX) die("%s: %s: `%s` is not a matrix", path, option, show(name));
    return no;
}

/* --metadata AXIS... --fields NAME...: some columns of one axis. */
static void select_columns(selection *s, const char *path, uint32_t axis, const flag *fields)
{
    int k;
    s->axis[axis] = 1;
    for (k = 0; k < fields->n; k++) {
        const uint32_t no = moxi_find_field(s->m, MOXI_OWNER_AXIS, axis, fields->value[k], strlen(fields->value[k]));
        moxi_axis x;
        moxi_get_axis(s->m, axis, &x);
        if (no == MOXI_NONE) die("%s: --fields: `%s` has no field '%s'", path, show_n(x.name.ptr, x.name.len), show(fields->value[k]));
        s->field[no] = 1;
    }
}

/* Does the attribute have this value: the boolean true when value is NULL, and otherwise one of its values
 * is written so? */
static int has_value(moxi_file *m, const moxi_attr *t, const char *value)
{
    values v;
    strbuf text = {NULL, 0, 0};
    uint64_t i;
    int found = 0;
    values_open(m, t->array, &v);
    for (i = 0; i < v.a.length && !found; i++) {
        text.n = 0;
        buf_put(&text, "", 0);
        if (!put_value(&text, &v, i)) continue;
        found = value == NULL ? v.a.type == MOXI_BOOL && strcmp(text.p, "true") == 0 : strlen(value) == text.n && memcmp(text.p, value, text.n) == 0;
    }
    values_close(m, &v);
    free(text.p);
    return found;
}

/* --tagged KEY [VALUE]. */
static void select_tagged(selection *s, const char *path, const char *key, const char *value)
{
    uint32_t i, n = 0;
    for (i = 0; i < s->n.n_attrs; i++) {
        moxi_attr t;
        moxi_field f;
        moxi_get_attr(s->m, i, &t);
        if (t.owner_type == MOXI_OWNER_FILE || t.key.len != strlen(key) || memcmp(t.key.ptr, key, t.key.len) != 0 || !has_value(s->m, &t, value)) continue;
        n++;
        if (t.owner_type == MOXI_OWNER_AXIS) select_axis(s, t.owner);
        if (t.owner_type == MOXI_OWNER_MATRIX) select_matrix(s, t.owner);
        if (t.owner_type == MOXI_OWNER_TREE) s->tree[t.owner] = 1;
        if (t.owner_type == MOXI_OWNER_HIERARCHY) select_hierarchy(s, t.owner);
        if (t.owner_type != MOXI_OWNER_FIELD) continue;
        moxi_get_field(s->m, t.owner, &f);
        s->field[t.owner] = 1;
        if (f.owner_type == MOXI_OWNER_AXIS) s->axis[f.owner] = 1;
        else if (f.owner_type == MOXI_OWNER_HISTORY) s->history = 1;
        else s->side[2 * (size_t)f.owner + (f.owner_type == MOXI_OWNER_MATRIX_COLS)] = 1;
    }
    if (n == 0) die("%s: nothing has the attribute '%s'%s%s", path, show(key), value != NULL ? " with the value " : " with the value true", value != NULL ? show(value) : "");
}

int is_turned(const selection *s, uint32_t matrix_no)
{
    const int side = samples_side(s->m, matrix_no);
    return side >= 0 && side != s->samples_in_columns;
}

/* ---- one table ----------------------------------------------------------------- */

/* The number of files that the selection takes in a folder, without moxi.tsv. */
static size_t count_objects(const selection *s)
{
    size_t n = 0, k;
    for (k = 0; k < s->n.n_axes; k++) n += s->axis[k] != 0;
    for (k = 0; k < s->n.n_matrices; k++) n += s->matrix[k] ? 1u : (size_t)s->side[2 * k] + s->side[2 * k + 1];
    for (k = 0; k < s->n.n_trees; k++) n += s->tree[k] != 0;
    return n + (size_t)s->attributes + (size_t)s->history;
}

static void write_one(const selection *s, FILE *out, int sep)
{
    uint32_t k;
    for (k = 0; k < s->n.n_axes; k++)
        if (s->axis[k]) write_fields_table(s->m, out, MOXI_OWNER_AXIS, k, sep, s->field);
    for (k = 0; k < s->n.n_matrices; k++) {
        if (s->matrix[k]) write_matrix_table(s->m, out, k, s->matrix[k], is_turned(s, k), 0, sep);
        else if (s->side[2 * (size_t)k]) write_fields_table(s->m, out, MOXI_OWNER_MATRIX_ROWS, k, sep, s->field);
        else if (s->side[2 * (size_t)k + 1]) write_fields_table(s->m, out, MOXI_OWNER_MATRIX_COLS, k, sep, s->field);
    }
    for (k = 0; k < s->n.n_trees; k++) {
        if (!s->tree[k]) continue;
        if (s->nodes) write_nodes(out, s->m, k, sep);
        else write_newick(out, s->m, k);
    }
    if (s->attributes) write_attrs_table(s->m, out, sep);
    if (s->history) write_fields_table(s->m, out, MOXI_OWNER_HISTORY, 0, sep, s->field);
}

/* Does a path name one table, and not a folder? */
static int is_table_path(const char *path)
{
    static const char *const ends[] = {".tsv", ".csv", ".txt", ".tab", ".nwk", ".tree", NULL};
    const size_t n = strlen(path);
    int k;
    for (k = 0; ends[k] != NULL; k++)
        if (n > strlen(ends[k]) && same_nocase(path + n - strlen(ends[k]), ends[k])) return 1;
    return 0;
}

/* ---- the command --------------------------------------------------------- */

int cmd_export(int argc, char **argv)
{
    enum { TABLES, SQL, BIOM, BIOM_JSON } format = TABLES;
    enum { MANY = 1 << 30 };
    static const struct {
        const char *name;
        int min, max, again;
    } FLAGS[] = {{"--metadata", 0, MANY, 0}, {"--features", 0, 0, 0}, {"--tagged", 1, 2, 1}, {"--attr", 0, 0, 0}, {"--history", 0, 0, 0}, {"--all", 0, 0, 0},
                 {"--fields", 1, MANY, 0}, {"--long", 0, MANY, 0}, {"--wide", 0, MANY, 0}, {"--rows", 1, 1, 0}, {"--cols", 1, 1, 0}, {"--nodes", 0, 0, 0},
                 {"--format", 1, 2, 0}, {"--to", 1, 1, 0}, {"--force", 0, 0, 0}, {"--sep", 1, 1, 0}, {"--verbose", 0, 0, 0}};
    enum { N_FLAGS = sizeof FLAGS / sizeof FLAGS[0], METADATA = 0, FEATURES, TAGGED, ATTRIBUTES, HISTORY, ALL, FIELDS, AS_LONG, AS_WIDE, ROWS, COLS, NODES, FORMAT, TO, FORCE, SEP, VERBOSE };
    const flag *given[N_FLAGS];
    cmdline l;
    selection s;
    const char *path, *to = NULL;
    int sep = 0, usual, what = 0, j;
    size_t i, k, n;
    uint32_t no, first;

    memset(given, 0, sizeof given);
    memset(&s, 0, sizeof s);
    split_line(&l, "export", argc, argv);
    if (l.n_operands == 0) die_usage("export", "no file given; it comes first, as in `moxi export study.moxi --metadata`");
    path = l.operand[0];
    if (path[0] == '-' && path[1] != '\0') die_usage("export", "the file comes first, as in `moxi export study.moxi --metadata`, and '%s' is none", show(path));
    for (i = 0; i < l.n_flags; i++) {
        const flag *f = &l.flags[i];
        for (k = 0; k < N_FLAGS && strcmp(FLAGS[k].name, f->name) != 0; k++) {}
        if (k == N_FLAGS) die_usage("export", "unknown option '%s'", show(f->name));
        check_values("export", f, FLAGS[k].min, FLAGS[k].max);
        if (given[k] != NULL && !FLAGS[k].again) die_usage("export", "%s is given twice", f->name);
        given[k] = f;
        what |= k <= ALL;
    }
    what |= l.n_operands > 1;
    if (given[FORMAT] != NULL) {
        const flag *f = given[FORMAT];
        const char *v = f->value[0], *form = f->n > 1 ? f->value[1] : NULL;
        if (strcmp(v, "tsv") == 0) format = TABLES;
        else if (strcmp(v, "sql") == 0) format = SQL;
        else if (strcmp(v, "biom") == 0) format = BIOM;
        else die_usage("export", "--format takes tsv, sql or biom, not '%s'", show(v));
        if (form != NULL && (format != BIOM || (strcmp(form, "json") != 0 && strcmp(form, "table") != 0))) die_usage("export", "--format %s: '%s' is not a form of it; only biom has two, `table` and `json`", v, show(form));
        if (form != NULL && strcmp(form, "json") == 0) format = BIOM_JSON;
    }
    if (given[TO] != NULL) to = given[TO]->value[0];
    if (to != NULL && *to == '\0') die_usage("export", "--to: the name is empty");
    if (given[SEP] != NULL) sep = parse_separator("export", given[SEP]->value[0]);
    for (j = 0; j < 2; j++) {
        const flag *f = given[j == 0 ? ROWS : COLS];
        if (f == NULL) continue;
        if (!moxi_means_samples(f->value[0], strlen(f->value[0]))) die_usage("export", "%s takes `samples`, and not '%s'", f->name, show(f->value[0]));
        s.samples_in_columns = j;
    }
    if (given[ROWS] != NULL && given[COLS] != NULL) die_usage("export", "the samples are in the rows or in the columns of a table, and not in both");
    if (given[FIELDS] != NULL && (given[METADATA] == NULL || given[METADATA]->n != 1)) die_usage("export", "--fields is for the table of one axis, as in `--metadata samples --fields %s`", show(given[FIELDS]->value[0]));
    if (given[FORCE] != NULL && to == NULL) die_usage("export", "--force is about the file or the folder of --to");
    if (given[AS_LONG] != NULL && given[AS_WIDE] != NULL && given[AS_LONG]->n == 0 && given[AS_WIDE]->n == 0) die_usage("export", "--long and --wide without names are both about every matrix; name those of one of them");
    if (format >= BIOM) {
        static const int not_these[] = {METADATA, FEATURES, TAGGED, ATTRIBUTES, HISTORY, ALL, FIELDS, AS_LONG, AS_WIDE, ROWS, COLS, NODES, SEP};
        for (k = 0; k < sizeof not_these / sizeof not_these[0]; k++)
            if (given[not_these[k]] != NULL) die_usage("export", "--format biom writes one matrix of features, which is named after the file, and %s has no meaning for it", given[not_these[k]]->name);
        if (l.n_operands > 2) die_usage("export", "--format biom writes one matrix, and here are %d names", l.n_operands - 1);
    }
    if (format == SQL && (sep != 0 || given[NODES] != NULL)) die_usage("export", "%s is not for --format sql", sep != 0 ? "--sep" : "--nodes");

    /* Find what is asked for before anything is written. */
    s.m = open_moxi(path);
    moxi_get_info(s.m, &s.n);
    s.axis = (uint8_t *)cli_alloc(s.n.n_axes, 1);
    s.field = (uint8_t *)cli_alloc(s.n.n_fields, 1);
    s.matrix = (uint8_t *)cli_alloc(s.n.n_matrices, 1);
    s.side = (uint8_t *)cli_alloc(s.n.n_matrices, 2);
    s.tree = (uint8_t *)cli_alloc(s.n.n_trees, 1);
    s.hierarchy = (uint8_t *)cli_alloc(s.n.n_hierarchies, 1);
    s.nodes = given[NODES] != NULL;
    s.verbose = given[VERBOSE] != NULL;
    if (format >= BIOM) {
        FILE *out;
        if (l.n_operands > 1) no = need_matrix(&s, path, "--format biom", l.operand[1]);
        else if (moxi_default_matrix(s.m, &no) != MOXI_OK) die("%s: %s", path, moxi_errmsg(s.m));
        if (samples_side(s.m, no) < 0) die("a BIOM table has features in rows and samples in columns, and this matrix has not both");
        if (moxi_validate(s.m) != MOXI_OK) die("%s: %s", path, moxi_errmsg(s.m));
        out = open_new(to, given[FORCE] != NULL);
        export_biom(s.m, out, no, format == BIOM_JSON);
        close_output(out, to);
        moxi_close(s.m);
        free(l.flags);
        return 0;
    }
    usual = format == SQL ? IS_LONG : IS_WIDE;
    if (!what) select_rest(&s);
    for (j = 1; j < l.n_operands; j++) select_name(&s, path, l.operand[j]);
    for (i = 0; i < l.n_flags; i++) {
        const flag *f = &l.flags[i];
        if (f == given[METADATA]) {
            for (no = 0; f->n == 0 && no < s.n.n_axes; no++) select_axis(&s, no);
            for (j = 0; j < f->n; j++) {
                no = need_axis(&s, path, "--metadata", f->value[j]);
                if (given[FIELDS] != NULL) select_columns(&s, path, no, given[FIELDS]);
                else select_axis(&s, no);
            }
        } else if (f == given[FEATURES]) {
            for (no = 0, n = 0; no < s.n.n_matrices; no++) {
                moxi_matrix x;
                moxi_axis row, col;
                moxi_get_matrix(s.m, no, &x);
                moxi_get_axis(s.m, x.row_axis, &row);
                moxi_get_axis(s.m, x.col_axis, &col);
                if (row.is_feature || col.is_feature) select_matrix(&s, no), n++;
            }
            if (n == 0) die("%s: no matrix has a feature axis", path);
        } else if (strcmp(f->name, "--tagged") == 0) {
            select_tagged(&s, path, f->value[0], f->n > 1 ? f->value[1] : NULL);
        } else if (f == given[ATTRIBUTES]) {
            s.attributes = 1;
        } else if (f == given[HISTORY]) {
            moxi_fields_of(s.m, MOXI_OWNER_HISTORY, 0, &first, &no);
            if (no == 0) die("%s: the file has no history", path);
            s.history = 1;
            select_fields(&s, MOXI_OWNER_HISTORY, 0);
        } else if (f == given[ALL]) {
            select_rest(&s);
            for (no = 0; no < s.n.n_matrices; no++) select_matrix(&s, no);
        }
    }
    /* the matrices that --long and --wide name are written, too, and the others are as usual */
    for (j = 0; j < 2; j++) {
        const flag *f = given[j == 0 ? AS_LONG : AS_WIDE];
        if (f != NULL && f->n == 0) usual = j == 0 ? IS_LONG : IS_WIDE;
    }
    for (no = 0; no < s.n.n_matrices; no++)
        if (s.matrix[no]) s.matrix[no] = (uint8_t)usual;
    for (j = 0; j < 2; j++) {
        const flag *f = given[j == 0 ? AS_LONG : AS_WIDE];
        int v;
        for (v = 0; f != NULL && v < f->n; v++) {
            no = need_matrix(&s, path, f->name, f->value[v]);
            select_matrix(&s, no);
            s.matrix[no] = j == 0 ? IS_LONG : IS_WIDE;
        }
    }
    moxi_fields_of(s.m, MOXI_OWNER_HISTORY, 0, &first, &no);
    if (no == 0) s.history = 0; /* there is nothing to write */
    if (moxi_validate(s.m) != MOXI_OK) die("%s: %s", path, moxi_errmsg(s.m));

    n = count_objects(&s);
    if (format == SQL) {
        FILE *out;
        check_sql(&s);
        out = open_new(to, given[FORCE] != NULL);
        export_sql(&s, out);
        close_output(out, to);
    } else if (to == NULL || (n == 1 && is_table_path(to))) {
        FILE *out;
        if (n != 1) die_usage("export", "here are %lu tables, which go into a folder; name it with --to", (unsigned long)n);
        if (sep == 0) sep = to != NULL && same_nocase(to + strlen(to) - 4, ".csv") ? ',' : '\t';
        out = open_new(to, given[FORCE] != NULL);
        write_one(&s, out, sep);
        close_output(out, to);
    } else {
        if (sep != 0) die_usage("export", "--sep is for one table, and the tables of a folder are separated by tabs");
        export_folder(&s, to, given[FORCE] != NULL);
    }
    moxi_close(s.m);
    free(l.flags);
    return 0;
}
