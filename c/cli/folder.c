/*
 * folder.c - a dataset as a folder of plain tables, and back.
 *
 * `moxi export FILE --to DIR` writes the folder and `moxi create --from DIR` reads it. Every object is
 * one file that is called after it: NAME.tsv for an axis with its fields and for a matrix, NAME.nwk for a
 * tree, or NAME.tsv when Newick text cannot hold the tree. The names are unique, so no folders are needed.
 * The fields of one side of a matrix are MATRIX_attached_rows.tsv or MATRIX_attached_cols.tsv. tables.c says
 * how a table is written.
 *
 * Three files are moxi's own: attributes.tsv, history.tsv and moxi.tsv. moxi.tsv says what a plain table
 * cannot: for every file its object, and for every column its type. It has a row for each object, and
 * after it one for each column of its table. Its columns are
 *
 *   file      the name of the file; NA for a hierarchy, whose levels are in the table of its axis
 *   object    folder, axis, matrix, attached_rows, attached_cols, tree, hierarchy, history or attributes
 *   name      the name of the object; for attached_rows and attached_cols, that of the matrix
 *   column    NA in the row of the object. In the others, the name of the column, or of a level
 *   type      of a matrix or a column, as --type takes it. `level` for a level of a hierarchy, and
 *             `confidence` for the field with the confidence of the level before it
 *   axis      what the rows of a matrix are, the axis of the tips of a tree, or that of a hierarchy
 *   cols      what the columns of a matrix are
 *   options   words, separated by blanks:
 *             folder      version=1  sha256=HASH (of the file it was made from)  part (when some of it is
 *                         left out)
 *             axis        features
 *             matrix      long  turned (the rows of the table are the columns of the matrix)  dense
 *                         sparse  implicit-zero  implicit-missing  symmetric  full  row-map  col-map (there
 *                         is a map, also when it says nothing)  chunk-rows=N;N;...  true-values (a sparse
 *                         bool matrix lists its values)
 *             tree        rooted  unrooted
 *
 * What is left out is chosen by the program, as for a single table, so a folder can also be written by
 * hand. A long table has no order of its own: the rows and columns of its matrix come in that of the axes.
 * The order of the axes, matrices, trees and hierarchies is the one in the file, and the first axis
 * is the one of the samples.
 *
 * A name that cannot be that of a file has %XX for each byte that is at fault.
 *
 * SPDX-License-Identifier: MIT
 */
#include "build.h"

#include <stdlib.h>
#include <string.h>

#define MANIFEST "moxi.tsv"

enum { C_FILE, C_OBJECT, C_NAME, C_COLUMN, C_TYPE, C_AXIS, C_COLS, C_OPTIONS, N_COLUMNS };
static const char *const COLUMNS[N_COLUMNS] = {"file", "object", "name", "column", "type", "axis", "cols", "options"};

/* ---- writing ------------------------------------------------------------- */

typedef struct folder {
    const selection *s;
    const char *dir;
    idset names; /* in lower case, since some systems do not tell the case */
    FILE *list;
} folder;

static void put_word(strbuf *b, const char *s) { buf_put(b, s, strlen(s)); }

static void add_word(strbuf *b, const char *s)
{
    if (b->n > 0) buf_char(b, ' ');
    put_word(b, s);
}

/* A name that Windows keeps for a device, with any ending. */
static int is_device(const char *s, size_t n)
{
    static const char *const names[] = {"con", "prn", "aux", "nul", "com", "lpt", NULL};
    size_t stem = 0;
    int k;
    while (stem < n && s[stem] != '.') stem++;
    for (k = 0; names[k] != NULL; k++) {
        const int numbered = k >= 4;
        if (stem == (size_t)(numbered ? 4 : 3) && moxi_same_name(s, 3, names[k], 3) && (!numbered || (s[3] >= '0' && s[3] <= '9'))) return 1;
    }
    return 0;
}

/* The name of an object as that of a file, without an ending. */
static void file_name(strbuf *to, moxi_str name)
{
    static const char *const own[] = {"attributes", "history", "moxi", NULL};
    enum { LONGEST = 180 }; /* with what comes after it, file systems take 255 bytes */
    uint32_t i;
    int k;
    to->n = 0;
    buf_put(to, "", 0);
    for (k = 0; own[k] != NULL; k++)
        if (moxi_same_name(name.ptr, name.len, own[k], strlen(own[k]))) buf_char(to, '%');
    for (i = 0; i < name.len; i++) {
        const unsigned char c = (unsigned char)name.ptr[i];
        char code[8];
        if (to->n >= LONGEST && (c & 0xC0) != 0x80) { /* new_file gives it a number when that is needed */
            put_word(to, "%...");
            return;
        }
        if (c < 0x20 || c == 0x7F || strchr("/\\:*?\"<>|%", c) != NULL || (i == 0 && (c == '.' || is_device(name.ptr, name.len)))) {
            sprintf(code, "%%%02X", c);
            put_word(to, code);
        } else {
            buf_char(to, (char)c);
        }
    }
}

/* Opens a new file in the folder, and leaves its name in `name`. */
static FILE *new_file(folder *d, strbuf *name, const char *ending)
{
    strbuf low = {NULL, 0, 0};
    const size_t base = name->n;
    size_t before = d->names.n;
    unsigned long k;
    size_t i;
    char *path;
    FILE *f;
    for (k = 1;; k++) {
        char number[24];
        name->n = base;
        if (k > 1) sprintf(number, "%%%lu", k), put_word(name, number);
        put_word(name, ending);
        low.n = 0;
        for (i = 0; i < name->n; i++) buf_char(&low, name->p[i] >= 'A' && name->p[i] <= 'Z' ? (char)(name->p[i] + ('a' - 'A')) : name->p[i]);
        ids_add(&d->names, low.p);
        if (d->names.n == before) continue;
        path = join_path(d->dir, name->p);
        /* some systems take two names with letters outside of ASCII for the same */
        for (i = 0; i < name->n && (unsigned char)name->p[i] < 0x80; i++) {}
        if (i == name->n || !is_input(path)) break;
        before = d->names.n;
        free(path);
    }
    free(low.p);
    f = open_output(path);
    if (d->s->verbose) fprintf(stderr, "%s\n", path);
    free(path);
    return f;
}

static void done(const folder *d, FILE *f, const strbuf *name)
{
    char *path = join_path(d->dir, name->p);
    close_output(f, path);
    free(path);
}

static void put_list_cell(FILE *f, const char *s, size_t n)
{
    if (s == NULL) fputs("NA", f);
    else put_cell(f, s, n, '\t', n > 0 && s[0] == '#');
}

/* A row of moxi.tsv. NULL is NA. */
static void put_row_of(folder *d, const strbuf *file, const char *object, const moxi_str *name, const strbuf *column, const strbuf *type, const moxi_str *axis, const moxi_str *cols,
                       const strbuf *options)
{
    FILE *f = d->list;
    put_list_cell(f, file != NULL ? file->p : NULL, file != NULL ? file->n : 0);
    fprintf(f, "\t%s\t", object);
    put_list_cell(f, name != NULL ? name->ptr : NULL, name != NULL ? name->len : 0);
    putc('\t', f);
    put_list_cell(f, column != NULL ? column->p : NULL, column != NULL ? column->n : 0);
    putc('\t', f);
    put_list_cell(f, type != NULL ? type->p : NULL, type != NULL ? type->n : 0);
    putc('\t', f);
    put_list_cell(f, axis != NULL ? axis->ptr : NULL, axis != NULL ? axis->len : 0);
    putc('\t', f);
    put_list_cell(f, cols != NULL ? cols->ptr : NULL, cols != NULL ? cols->len : 0);
    putc('\t', f);
    put_list_cell(f, options != NULL && options->n > 0 ? options->p : NULL, options != NULL ? options->n : 0);
    putc('\n', f);
}

/* The table of an axis, of one side of a matrix or of the history, and its columns. */
static void put_table(folder *d, strbuf *file, const char *object, const moxi_str *name, uint8_t owner_type, uint32_t owner, const strbuf *options)
{
    moxi_file *m = d->s->m;
    strbuf column = {NULL, 0, 0}, type = {NULL, 0, 0};
    uint32_t first, n, i;
    FILE *f = new_file(d, file, ".tsv");
    write_fields_table(m, f, owner_type, owner, '\t', d->s->field);
    done(d, f, file);
    put_row_of(d, file, object, name, NULL, NULL, NULL, NULL, options);
    moxi_fields_of(m, owner_type, owner, &first, &n);
    for (i = first; i < first + n; i++) {
        moxi_field x;
        if (!d->s->field[i]) continue;
        moxi_get_field(m, i, &x);
        column.n = type.n = 0;
        buf_put(&column, x.name.ptr, x.name.len);
        put_type(&type, m, x.array);
        put_row_of(d, file, object, name, &column, &type, NULL, NULL, NULL);
        if (x.reason_array == MOXI_NONE) continue;
        name_reasons(&column, m, owner_type, owner, x.name);
        type.n = 0;
        put_reason_type(&type, m, &x);
        put_row_of(d, file, object, name, &column, &type, NULL, NULL, NULL);
    }
    free(column.p);
    free(type.p);
}

/* Implicit missing: a sparse bool matrix can have false cells, whose values must be listed. */
static int all_true(moxi_file *m, uint32_t array_no)
{
    moxi_array a;
    uint64_t i;
    if (moxi_read_array(m, array_no, &a) != MOXI_OK) die("cannot read the file: %s", moxi_errmsg(m));
    for (i = 0; i < a.length && MOXI_BIT((const uint8_t *)a.data, i); i++) {}
    i = i == a.length;
    moxi_free_array(m, &a);
    return (int)i;
}

static int lists_true_values(moxi_file *m, const moxi_matrix *x)
{
    uint32_t k;
    if (x->elem_type != MOXI_BOOL || (x->flags & MOXI_MATRIX_SPARSE) == 0) return 0;
    for (k = 0; k < x->n_chunks; k++) {
        moxi_chunk c;
        moxi_array_info a;
        moxi_get_chunk(m, x->first_chunk + k, &c);
        if (c.values_array == MOXI_NONE) continue;
        moxi_get_array(m, c.values_array, &a);
        if (a.null_count == 0 && all_true(m, c.values_array)) return 1;
    }
    return 0;
}

static void put_matrix(folder *d, uint32_t no)
{
    moxi_file *m = d->s->m;
    const int flip = is_turned(d->s, no);
    moxi_matrix x;
    moxi_axis row, col;
    strbuf file = {NULL, 0, 0}, type = {NULL, 0, 0}, options = {NULL, 0, 0};
    FILE *f;
    uint32_t k;
    int shape = d->s->matrix[no];
    moxi_get_matrix(m, no, &x);
    moxi_get_axis(m, x.row_axis, &row);
    moxi_get_axis(m, x.col_axis, &col);
    if (x.n_rows == 0 || x.n_cols == 0) shape = IS_WIDE; /* a long table would have nothing to say */
    if (shape == IS_LONG) add_word(&options, "long");
    if (flip) add_word(&options, "turned");
    add_word(&options, (x.flags & MOXI_MATRIX_SPARSE) != 0 ? "sparse" : "dense");
    if ((x.flags & MOXI_MATRIX_SPARSE) != 0) add_word(&options, (x.flags & MOXI_MATRIX_IMPLICIT_MISSING) != 0 ? "implicit-missing" : "implicit-zero");
    if (x.row_axis == x.col_axis) add_word(&options, (x.flags & MOXI_MATRIX_SYMMETRIC) != 0 ? "symmetric" : "full");
    if (x.row_map != MOXI_NONE) add_word(&options, "row-map");
    if (x.col_map != MOXI_NONE) add_word(&options, "col-map");
    for (k = 0; x.n_chunks > 1 && k < x.n_chunks; k++) {
        moxi_chunk c;
        char number[40];
        moxi_get_chunk(m, x.first_chunk + k, &c);
        sprintf(number, "%s%" PRIu64, k > 0 ? ";" : " chunk-rows=", c.row_count);
        put_word(&options, number);
    }
    if (lists_true_values(m, &x)) add_word(&options, "true-values");
    put_word(&type, moxi_type_name(x.elem_type));
    file_name(&file, x.name);
    f = new_file(d, &file, ".tsv");
    write_matrix_table(m, f, no, shape, flip, 1, '\t');
    done(d, f, &file);
    put_row_of(d, &file, "matrix", &x.name, NULL, &type, &row.name, &col.name, &options);
    free(file.p);
    free(type.p);
    free(options.p);
}

/* The fields of the rows and of the columns. */
static void put_sides(folder *d, uint32_t no)
{
    static const char *const sides[2] = {"_attached_rows", "_attached_cols"}, *const objects[2] = {"attached_rows", "attached_cols"};
    strbuf file = {NULL, 0, 0};
    moxi_matrix x;
    int k;
    moxi_get_matrix(d->s->m, no, &x);
    for (k = 0; k < 2; k++) {
        if (!d->s->side[2 * (size_t)no + (size_t)k]) continue;
        file_name(&file, x.name);
        put_word(&file, sides[k]);
        put_table(d, &file, objects[k], &x.name, k == 0 ? MOXI_OWNER_MATRIX_ROWS : MOXI_OWNER_MATRIX_COLS, no, NULL);
    }
    free(file.p);
}

static void put_hierarchy(folder *d, uint32_t no)
{
    static const char *const types[2] = {"level", "confidence"};
    moxi_file *m = d->s->m;
    moxi_hierarchy h;
    moxi_axis ax;
    strbuf column = {NULL, 0, 0}, type = {NULL, 0, 0};
    uint32_t k;
    int j;
    moxi_get_hierarchy(m, no, &h);
    moxi_get_axis(m, h.axis, &ax);
    put_row_of(d, NULL, "hierarchy", &h.name, NULL, NULL, &ax.name, NULL, NULL);
    for (k = 0; k < h.n_levels; k++) {
        moxi_level lv;
        moxi_get_level(m, h.first_level + k, &lv);
        for (j = 0; j < 2; j++) {
            const uint32_t field = j == 0 ? lv.field : lv.confidence_field;
            moxi_field f;
            if (field == MOXI_NONE) continue;
            moxi_get_field(m, field, &f);
            column.n = type.n = 0;
            buf_put(&column, f.name.ptr, f.name.len);
            put_word(&type, types[j]);
            put_row_of(d, NULL, "hierarchy", &h.name, &column, &type, NULL, NULL, NULL);
        }
    }
    free(column.p);
    free(type.p);
}

/* Is every part of the file in the folder? */
static int is_whole(const selection *s)
{
    uint32_t i;
    for (i = 0; i < s->n.n_axes; i++)
        if (!s->axis[i]) return 0;
    for (i = 0; i < s->n.n_fields; i++)
        if (!s->field[i]) return 0;
    for (i = 0; i < s->n.n_matrices; i++)
        if (!s->matrix[i]) return 0;
    for (i = 0; i < s->n.n_trees; i++)
        if (!s->tree[i]) return 0;
    for (i = 0; i < s->n.n_hierarchies; i++)
        if (!s->hierarchy[i]) return 0;
    moxi_fields_of(s->m, MOXI_OWNER_HISTORY, 0, NULL, &i);
    return s->attributes && (s->history || i == 0);
}

/* --force: the files that an earlier export has written here, as its list says, go. */
static void remove_old(const char *dir)
{
    char *path = join_path(dir, MANIFEST);
    table t;
    idset files;
    size_t i;
    if (!is_input(path)) {
        free(path);
        return;
    }
    memset(&files, 0, sizeof files);
    table_open(&t, path, '\t', 1);
    while (strcmp(t.label, COLUMNS[C_FILE]) == 0 && table_next(&t)) {
        const char *name = CELL(&t, 0);
        const size_t n = strlen(name);
        if (is_na(name) || strpbrk(name, "/\\:") != NULL || n < 5 || (strcmp(name + n - 4, ".tsv") != 0 && strcmp(name + n - 4, ".nwk") != 0)) continue;
        ids_add(&files, name);
    }
    table_close(&t);
    for (i = 0; i < files.n; i++) {
        char *file = join_path(dir, files.id[i]);
        remove_file(file);
        free(file);
    }
    ids_free(&files);
    free(path);
}

void export_folder(const selection *s, const char *dir, int force)
{
    moxi_file *m = s->m;
    folder d;
    strbuf file = {NULL, 0, 0}, options = {NULL, 0, 0};
    moxi_axis x;
    char hash[65], *list_path = join_path(dir, MANIFEST);
    FILE *f;
    uint32_t i, k, n;

    if (!make_folder(dir)) {
        if (!force) die("%s: there is a file or a folder of this name already; --force writes over it", dir);
        if (!is_directory(dir)) die("%s: this is a file, and tables go into a folder", dir);
        remove_old(dir);
    }
    memset(&d, 0, sizeof d);
    d.s = s;
    d.dir = dir;
    ids_add(&d.names, MANIFEST);
    d.list = open_output(list_path);
    for (k = 0; k < N_COLUMNS; k++) fprintf(d.list, "%s%c", COLUMNS[k], k + 1 < N_COLUMNS ? '\t' : '\n');
    moxi_sha256_text(s->n.sha256, hash);
    put_word(&options, "version=1 sha256=");
    put_word(&options, hash);
    if (!is_whole(s)) add_word(&options, "part");
    put_word(&file, MANIFEST);
    put_row_of(&d, &file, "folder", NULL, NULL, NULL, NULL, NULL, &options);

    for (i = 0; i < s->n.n_axes; i++) {
        if (!s->axis[i]) continue;
        moxi_get_axis(m, i, &x);
        file_name(&file, x.name);
        options.n = 0;
        if (x.is_feature) add_word(&options, "features");
        put_table(&d, &file, "axis", &x.name, MOXI_OWNER_AXIS, i, &options);
    }
    for (i = 0; i < s->n.n_matrices; i++) {
        if (s->matrix[i]) put_matrix(&d, i);
        put_sides(&d, i);
    }
    for (i = 0; i < s->n.n_trees; i++) {
        moxi_tree t;
        int newick;
        if (!s->tree[i]) continue;
        newick = !s->nodes && newick_is_exact(m, i);
        moxi_get_tree(m, i, &t);
        moxi_get_axis(m, t.axis, &x);
        file_name(&file, t.name);
        f = new_file(&d, &file, newick ? ".nwk" : ".tsv");
        if (newick) write_newick(f, m, i);
        else write_nodes(f, m, i, '\t');
        done(&d, f, &file);
        options.n = 0;
        add_word(&options, (t.flags & MOXI_TREE_ROOTED) != 0 ? "rooted" : "unrooted");
        put_row_of(&d, &file, "tree", &t.name, NULL, NULL, &x.name, NULL, &options);
    }
    for (i = 0; i < s->n.n_hierarchies; i++)
        if (s->hierarchy[i]) put_hierarchy(&d, i);
    moxi_fields_of(m, MOXI_OWNER_HISTORY, 0, &k, &n);
    if (s->history && n > 0) {
        file.n = 0;
        put_word(&file, "history");
        put_table(&d, &file, "history", NULL, MOXI_OWNER_HISTORY, 0, NULL);
    }
    if (s->attributes) {
        file.n = 0;
        put_word(&file, "attributes");
        f = new_file(&d, &file, ".tsv");
        write_attrs_table(m, f, '\t');
        done(&d, f, &file);
        put_row_of(&d, &file, "attributes", NULL, NULL, NULL, NULL, NULL, NULL);
    }
    close_output(d.list, list_path);
    if (s->verbose) fprintf(stderr, "%s\n", list_path);
    free(list_path);
    free(file.p);
    free(options.p);
    ids_free(&d.names);
}

/* ---- reading ------------------------------------------------------------- */

enum { O_FOLDER, O_AXIS, O_MATRIX, O_ROWS, O_COLS, O_TREE, O_HIERARCHY, O_HISTORY, O_ATTRIBUTES, N_OBJECTS };
static const char *const OBJECTS[N_OBJECTS] = {"folder", "axis", "matrix", "attached_rows", "attached_cols", "tree", "hierarchy", "history", "attributes"};

typedef struct entry {
    int object;
    const char *cell[N_COLUMNS]; /* NULL: missing */
    uint64_t line;
    uint32_t used; /* words of options, by their places */
} entry;

typedef struct list {
    const char *path, *dir;
    entry *e;
    size_t n;
    int part;
} list;

static const char *need(const list *l, const entry *e, int column)
{
    if (e->cell[column] == NULL || *e->cell[column] == '\0') die_at(l->path, e->line, "the row of %s `%s` needs something in the column '%s'", OBJECTS[e->object], e->cell[C_NAME] != NULL ? show(e->cell[C_NAME]) : "", COLUMNS[column]);
    return e->cell[column];
}

/* Is the word among the options? With `value`, the word goes on with =, and *value is what follows, which
 * ends at the next blank. */
static int has_option(entry *e, const char *word, const char **value, size_t *len)
{
    const char *s = e->cell[C_OPTIONS];
    const size_t n = strlen(word);
    uint32_t bit = 1;
    while (s != NULL && *s != '\0') {
        const size_t k = strcspn(s, " ");
        if (k > 0) {
            if (k >= n && memcmp(s, word, n) == 0 && (value != NULL ? k > n && s[n] == '=' : k == n)) {
                e->used |= bit;
                if (value != NULL) *value = s + n + 1, *len = k - n - 1;
                return 1;
            }
            bit <<= 1;
        }
        s += k;
        s += strspn(s, " ");
    }
    return 0;
}

/* After all options have been asked for: is there one that nobody knows? */
static void check_options_used(const list *l, const entry *e)
{
    const char *s = e->cell[C_OPTIONS];
    uint32_t bit = 1;
    while (s != NULL && *s != '\0') {
        const size_t k = strcspn(s, " ");
        if (k > 0) {
            if ((e->used & bit) == 0) die_at(l->path, e->line, "%s has no option '%s', or it is given twice", OBJECTS[e->object], show_n(s, k));
            bit <<= 1;
        }
        s += k;
        s += strspn(s, " ");
    }
}

/* A file in the folder. The list cannot reach out of the folder, since it may come from somebody else. */
static const char *file_in(builder *b, const list *l, const entry *e)
{
    const char *name = need(l, e, C_FILE), *s;
    char *full, *copy;
    int bad = name[0] == '/' || name[0] == '\\' || strchr(name, ':') != NULL;
    for (s = name; !bad && s != NULL; s = s[strcspn(s, "/\\")] != '\0' ? s + strcspn(s, "/\\") + 1 : NULL)
        bad = strncmp(s, "..", 2) == 0 && (s[2] == '\0' || s[2] == '/' || s[2] == '\\');
    if (bad) die_at(l->path, e->line, "'%s' is not the name of a file in the folder", show(name));
    full = join_path(l->dir, name);
    copy = KEEP(b, full);
    free(full);
    return copy;
}

static size_t need_axis(const builder *b, const list *l, const entry *e, int column)
{
    const char *name = need(l, e, column);
    const size_t no = find_axis(b, name, strlen(name));
    if (no == b->n_axes) die_at(l->path, e->line, "there is no axis `%s`%s", show(name), l->part ? " in this folder, which has only a part of its file" : "");
    return no;
}

static void check_free(const builder *b, const list *l, const entry *e)
{
    strbuf why = {NULL, 0, 0};
    if (!name_is_free(b, need(l, e, C_NAME), &why)) die_at(l->path, e->line, "%s", why.p);
}

/* Is there an axis of this name, now or in the list? */
static int will_have_axis(const builder *b, const list *l, const char *name)
{
    size_t i;
    if (find_axis(b, name, strlen(name)) < b->n_axes || moxi_means_samples(name, strlen(name))) return 1;
    for (i = 0; i < l->n && (l->e[i].object != O_AXIS || l->e[i].cell[C_NAME] == NULL || strcmp(l->e[i].cell[C_NAME], name) != 0); i++) {}
    return i < l->n;
}

/* The table of entry i, with the types of its columns from the rows after it. */
static void read_columns(builder *b, const list *l, size_t i, int what, frame *f)
{
    const entry *own = &l->e[i];
    size_t j;
    read_frame(b, file_in(b, l, own), what, f);
    for (i++; i < l->n && l->e[i].cell[C_COLUMN] != NULL; i++) {
        const entry *e = &l->e[i];
        char err[256];
        vtype t;
        for (j = 0; j < f->n_col && strcmp(f->col[j].in_file, e->cell[C_COLUMN]) != 0; j++) {}
        if (j == f->n_col) die_at(l->path, e->line, "%s has no column '%s'", f->path, show(e->cell[C_COLUMN]));
        if (e->cell[C_TYPE] == NULL) continue;
        if (!parse_type(e->cell[C_TYPE], &t, NULL, err)) die_at(l->path, e->line, "%s", err);
        if (l->part && ((t.kind == T_REF && !will_have_axis(b, l, t.name)) || (t.kind == T_LIST && t.child->kind == T_REF && !will_have_axis(b, l, t.child->name)))) {
            vtype *to = t.kind == T_REF ? &t : t.child; /* the axis is not in this folder, so the identifiers are text */
            memset(to, 0, sizeof *to);
            to->kind = T_PLAIN;
            to->type = MOXI_STRING;
        }
        f->col[j].type = t;
        f->col[j].declared = t.kind != T_AUTO;
    }
    if (what != FRAME_HISTORY) prefix_frame(b, f, b->prefix);
}

static void from_axis(builder *b, const list *l, size_t i, int is_first)
{
    entry *e = &l->e[i];
    const char *name = need(l, e, C_NAME);
    const int is_feature = has_option(e, "features", NULL, NULL), is_samples = moxi_means_samples(name, strlen(name));
    size_t no = find_axis(b, name, strlen(name));
    const int is_new = no == b->n_axes;
    frame f;
    if (is_first && !is_samples) die_at(l->path, e->line, "the first axis holds the samples, so its name is `samples`, and not `%s`", show(name));
    if (is_samples && is_feature) die_at(l->path, e->line, "the first axis holds the samples, so it cannot be one of features");
    if (!is_first && is_samples) die_at(l->path, e->line, "two axes are called `samples`");
    read_columns(b, l, i, FRAME_FIELDS, &f);
    if (is_new && !is_first) check_free(b, l, e);
    if (is_new) no = add_axis(b, name, is_feature);
    bind_frame(b, &f, no, is_new);
}

static void chunk_rows(const list *l, const entry *e, matrix *m, const char *v, size_t len)
{
    const char *end = v + len;
    size_t cap = 0;
    while (v <= end) {
        char number[24];
        size_t n = 0;
        whole w = {0, 0};
        while (v + n < end && v[n] != ';') n++;
        if (n < sizeof number) memcpy(number, v, n), number[n] = '\0';
        if (n >= sizeof number || !parse_whole(number, &w) || w.neg) die_at(l->path, e->line, "chunk-rows= must be numbers of rows, separated by semicolons");
        GROW(m->chunk_rows, cap, m->n_chunk_rows + 1);
        m->chunk_rows[m->n_chunk_rows++] = w.mag;
        v += n + 1;
    }
}

static void from_matrix(builder *b, const list *l, size_t i)
{
    entry *e = &l->e[i];
    const size_t axis_no[2] = {need_axis(b, l, e, C_AXIS), need_axis(b, l, e, C_COLS)};
    const int turned = has_option(e, "turned", NULL, NULL);
    const char *v;
    size_t len;
    matrix *m;
    labels ids[2];
    int k;
    check_free(b, l, e);
    m = add_matrix(b, need(l, e, C_NAME), file_in(b, l, e));
    m->as_is = 1;
    m->is_long = has_option(e, "long", NULL, NULL);
    if (e->cell[C_TYPE] != NULL) {
        char err[256];
        vtype t;
        if (!parse_type(e->cell[C_TYPE], &t, NULL, err)) die_at(l->path, e->line, "%s", err);
        if (t.kind != T_INTEGER && (t.kind != T_PLAIN || t.type == MOXI_STRING)) die_at(l->path, e->line, "a matrix cannot have the type %s", show(e->cell[C_TYPE]));
        m->integers = t.kind == T_INTEGER;
        m->type = t.type;
    }
    if (has_option(e, "dense", NULL, NULL)) m->layout = MOXI_LAYOUT_DENSE;
    if (has_option(e, "sparse", NULL, NULL)) {
        if (m->layout != 0) die_at(l->path, e->line, "a matrix is dense or sparse, and not both");
        m->layout = MOXI_LAYOUT_SPARSE;
    }
    if (has_option(e, "implicit-zero", NULL, NULL)) m->implicit = MOXI_IMPLICIT_ZERO;
    if (has_option(e, "implicit-missing", NULL, NULL)) m->implicit = MOXI_IMPLICIT_MISSING;
    if (m->implicit == MOXI_IMPLICIT_MISSING && m->layout == MOXI_LAYOUT_DENSE) die_at(l->path, e->line, "a dense matrix stores every cell, so it cannot have the option implicit-missing");
    if (has_option(e, "full", NULL, NULL)) m->symmetric = 0;
    if (has_option(e, "symmetric", NULL, NULL)) m->symmetric = 1;
    m->store_true = has_option(e, "true-values", NULL, NULL);
    if (has_option(e, "chunk-rows", &v, &len)) chunk_rows(l, e, m, v, len);
    memset(ids, 0, sizeof ids);
    if (m->is_long) read_long(b, m, ids);
    else read_numbers(b, m, ids, NULL);
    for (k = 0; k < 2; k++) bind_side(b, m, k, &ids[k], axis_no[turned ? !k : k], 0);
    if (turned) turn_matrix(m);
    m->side[0].map = has_option(e, "row-map", NULL, NULL);
    m->side[1].map = has_option(e, "col-map", NULL, NULL);
}

static void from_side(builder *b, const list *l, size_t i)
{
    const entry *e = &l->e[i];
    const char *name = need(l, e, C_NAME);
    const size_t no = find_matrix(b, name, strlen(name));
    frame f;
    if (no == b->n_mats) die_at(l->path, e->line, "there is no matrix `%s`%s", show(name), l->part ? " in this folder, which has only a part of its file" : "");
    read_columns(b, l, i, FRAME_FIELDS, &f);
    bind_side_frame(b, &f, &b->mats[no], e->object == O_COLS);
}

static void from_tree(builder *b, const list *l, entry *e)
{
    const size_t no = need_axis(b, l, e, C_AXIS);
    tree *t;
    check_free(b, l, e);
    t = add_tree(b, no, need(l, e, C_NAME), file_in(b, l, e));
    if (has_option(e, "rooted", NULL, NULL)) t->rooted = 1;
    if (has_option(e, "unrooted", NULL, NULL)) t->rooted = 0;
    open_tree(b, t);
}

static void from_hierarchy(builder *b, const list *l, size_t i)
{
    const entry *own = &l->e[i];
    const size_t no = need_axis(b, l, own, C_AXIS);
    const fieldset *fields = &b->axes[no].fields;
    hierarchy *h;
    check_free(b, l, own);
    h = add_hierarchy(b, no, need(l, own, C_NAME));
    for (i++; i < l->n && l->e[i].cell[C_COLUMN] != NULL; i++) {
        const entry *e = &l->e[i];
        const char *type = need(l, e, C_TYPE), *name = folder_field(b, fields, e->cell[C_COLUMN]);
        column *c = find_column(fields, name);
        if (strcmp(type, "level") == 0) {
            if (c != NULL) c->is_level = 1;
            add_level(h, name, NULL);
        } else if (strcmp(type, "confidence") == 0) {
            if (h->n == 0 || h->confidence[h->n - 1] != NULL) die_at(l->path, e->line, "a confidence must follow the level that it belongs to");
            h->confidence[h->n - 1] = name;
            if (c != NULL && c->type.kind == T_AUTO) c->type.kind = T_NUMBER;
        } else {
            die_at(l->path, e->line, "a column of a hierarchy has the type level or confidence, and not '%s'", show(type));
        }
    }
    if (h->n == 0) die_at(l->path, own->line, "the hierarchy `%s` has no level", show(h->name));
}

static void from_original(builder *b, const list *l, entry *e)
{
    const char *v;
    char hash[65];
    size_t n;
    if (!has_option(e, "sha256", &v, &n)) return;
    if (n != 64 || strspn(v, "0123456789abcdef") < 64) die_at(l->path, e->line, "sha256= must be 64 digits from 0 to f");
    memcpy(hash, v, 64);
    hash[64] = '\0';
    if (b->adding) { /* the step says what it has read */
        GROW(b->inputs, b->cap_inputs, b->n_inputs + 1);
        b->inputs[b->n_inputs++] = KEEP(b, hash);
    } else if (!b->reencode) {
        attr_text(b, "the folder", "derived_from", KEEP(b, hash));
    }
}

int is_folder(const char *path)
{
    char *own = join_path(path, MANIFEST);
    const int found = strcmp(path, "-") != 0 && is_input(own);
    free(own);
    return found;
}

static void read_list(builder *b, list *l)
{
    table t;
    size_t cap = 0, i, j, at[N_COLUMNS];
    int k;
    memset(at, 0, sizeof at);
    table_open(&t, l->path, '\t', 1);
    for (j = 0; j <= t.n_names; j++) {
        const char *name = j == 0 ? t.label : t.names[j - 1];
        for (k = 0; k < N_COLUMNS && strcmp(name, COLUMNS[k]) != 0; k++) {}
        if (k == N_COLUMNS) die_at(l->path, 1, "this is not the list of a folder that moxi has written: it has a column '%s'", show(name));
        at[k] = j + 1;
    }
    table_distinct(&t);
    if (at[C_FILE] == 0 || at[C_OBJECT] == 0 || at[C_NAME] == 0) die_at(l->path, 1, "the list of a folder needs the columns file, object and name");
    while (table_next(&t)) {
        entry *e;
        const char *object;
        if (!t.quoted[0] && CELL(&t, 0)[0] == '#') continue;
        GROW(l->e, cap, l->n + 1);
        e = &l->e[l->n++];
        memset(e, 0, sizeof *e);
        e->line = t.line;
        for (k = 0; k < N_COLUMNS; k++) {
            const size_t c = at[k] - 1;
            if (at[k] == 0 || c >= t.n_cells || (is_na(CELL(&t, c)) && !t.quoted[c])) continue;
            e->cell[k] = KEEP(b, CELL(&t, c));
        }
        object = e->cell[C_OBJECT] != NULL ? e->cell[C_OBJECT] : "";
        for (k = 0; k < N_OBJECTS && strcmp(object, OBJECTS[k]) != 0; k++) {}
        if (k == N_OBJECTS) die_at(l->path, t.line, "'%s' is not one of folder, axis, matrix, attached_rows, attached_cols, tree, hierarchy, history and attributes", show(object));
        e->object = k;
        if (e->cell[C_COLUMN] != NULL) { /* it belongs to the object before it */
            const entry *p = l->n > 1 ? e - 1 : NULL;
            if (p == NULL || p->object != k || (p->cell[C_NAME] == NULL ? e->cell[C_NAME] != NULL : e->cell[C_NAME] == NULL || strcmp(p->cell[C_NAME], e->cell[C_NAME]) != 0))
                die_at(l->path, t.line, "the column '%s' does not stand below its object", show(e->cell[C_COLUMN]));
            continue;
        }
        for (i = 0; i + 1 < l->n && (k == O_FOLDER || k >= O_HISTORY); i++)
            if (l->e[i].object == k && l->e[i].cell[C_COLUMN] == NULL) die_at(l->path, t.line, "a second row '%s'", OBJECTS[k]);
    }
    table_close(&t);
}

void read_folder(builder *b, const char *dir)
{
    static size_t n_folders = 0;
    list l;
    char *path = join_path(dir, MANIFEST);
    size_t i, n_read = 0;
    int o, k;
    frame f;
    memset(&l, 0, sizeof l);
    l.path = KEEP(b, path);
    l.dir = dir;
    free(path);
    b->folder = ++n_folders;
    b->keep_nan = 1;
    b->sep = '\t';
    b->quotes = 1;
    read_list(b, &l);
    if (l.n == 0 || l.e[0].object != O_FOLDER) die("%s: this is not the list of a folder that moxi has written; its first row must be about the folder", l.path);
    {
        const char *v = "";
        size_t n = 0;
        if (!has_option(&l.e[0], "version", &v, &n) || n != 1 || *v != '1') die_at(l.path, l.e[0].line, "version=%s of such a folder is not known to this program", show_n(v, n));
        l.part = has_option(&l.e[0], "part", NULL, NULL);
    }
    for (k = 0; k < N_OBJECTS; k++) { /* so that what others refer to comes first */
        o = (k + 1) % N_OBJECTS;
        for (i = 0; i < l.n; i++) {
            entry *e = &l.e[i];
            if (e->object != o || e->cell[C_COLUMN] != NULL) continue;
            switch (o) {
            case O_FOLDER: from_original(b, &l, e); break;
            case O_AXIS: from_axis(b, &l, i, n_read++ == 0); break;
            case O_MATRIX: from_matrix(b, &l, i); break;
            case O_ROWS:
            case O_COLS: from_side(b, &l, i); break;
            case O_TREE: from_tree(b, &l, e); break;
            case O_HIERARCHY: from_hierarchy(b, &l, i); break;
            case O_HISTORY:
                if (b->adding || b->history.n > 0) {
                    warn("%s: the history of the folder is left out, because the file has its own", l.path);
                    break;
                }
                read_columns(b, &l, i, FRAME_HISTORY, &f);
                read_history(b, &f);
                break;
            default: read_attrs_table(b, file_in(b, &l, e), l.part); break;
            }
            check_options_used(&l, e);
        }
        if (o == O_AXIS && n_read == 0) die("%s: there is no axis", l.path);
    }
    free(l.e);
    b->folder = 0;
}
