/*
 * folder.c - a whole dataset as a folder of text files.
 *
 * `moxi export FILE --all DIR` writes the folder and `moxi create --from DIR`
 * reads it. Nothing in the file is lost but what a reader does not see: how
 * the blocks are compressed and numbered.
 *
 * The folder holds a file `manifest.tsv`, which lists the others. Everything
 * is separated by tabs and quoted as in other tables. A row of the manifest
 * is a word and cells of the form key=value, in any order:
 *
 *   moxi-text   version=1
 *   original    sha256=HASH file=FILE
 *   axis        name= [feature=yes|no] file=FILE
 *   matrix      name= rows=AXIS cols=AXIS file=FILE, and optionally
 *               type=TYPE layout=dense|sparse implicit=zero|missing symmetric=yes|no
 *               row_map=yes col_map=yes chunk_rows=N;N;...
 *               true_values=stored row_fields=FILE col_fields=FILE
 *   tree        axis=AXIS name= file=FILE rooted=yes|no
 *   hierarchy   axis=AXIS name= level=FIELD confidence=FIELD level=FIELD ...
 *   history     file=FILE
 *   attributes  file=FILE
 *
 *   - The first row is moxi-text. Rows that begin with # are comments. The
 *     order of the axes, matrices, trees and hierarchies is the one in the
 *     file; the first axis is the one of the samples.
 *   - The table of an axis names its entries, in order, and holds its fields
 *     with a line `#moxi:types`.
 *   - The table of a matrix is written as the matrix is stored: rows are
 *     rows. NA is missing, and NaN is a value. What is left out is chosen by
 *     the program, as for other tables.
 *   - row_map=yes and col_map=yes say that the file has a map, also when it lists
 *     all entries in order and says nothing; true_values=stored that a sparse bool matrix lists its values.
 *   - A tree is Newick text when that gives back the very same tree, and a
 *     table of nodes otherwise.
 *   - A confidence belongs to the level before it.
 *   - `original` names the file that the folder was made from. A file made
 *     from the folder lists the hash in `derived_from`. The table holds the
 *     attributes that describe the old file and not the data (file_written,
 *     file_writer, file_author, derived_from); only --reencode uses it.
 *
 * SPDX-License-Identifier: MIT
 */
#include "build.h"

#include <stdlib.h>
#include <string.h>

#define MANIFEST "manifest.tsv"

/* ---- writing ------------------------------------------------------------- */

typedef struct folder {
    const char *dir;
    idset names; /* in lower case, since some systems do not tell the case */
    FILE *manifest;
} folder;

static void put_key(FILE *f, const char *key, const char *s, size_t n)
{
    strbuf b = {NULL, 0, 0};
    putc('\t', f);
    buf_put(&b, key, strlen(key));
    buf_char(&b, '=');
    buf_put(&b, s, n);
    put_cell(f, b.p, b.n, '\t', 0);
    free(b.p);
}

static void put_text(FILE *f, const char *key, const char *s) { put_key(f, key, s, strlen(s)); }
static void put_name(FILE *f, const char *key, moxi_str s) { put_key(f, key, s.ptr, s.len); }

/* Adds letters, digits and a few signs of a name to a file name. */
static void add_safe(strbuf *b, moxi_str s)
{
    uint32_t i;
    for (i = 0; i < s.len && i < 40; i++) {
        char c = s.ptr[i];
        int good = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.';
        buf_char(b, good ? c : '_');
    }
}

/* Opens a new file in the folder, called after one or two objects, and lists
 * it under a key. The path is to be freed. */
static FILE *new_file(folder *d, const char *key, const char *kind, const moxi_str *one, const moxi_str *two, const char *ending, char **path)
{
    strbuf b = {NULL, 0, 0}, low = {NULL, 0, 0};
    size_t base, i, k, before = d->names.n;
    FILE *f;
    buf_put(&b, kind, strlen(kind));
    if (one != NULL) buf_char(&b, '_'), add_safe(&b, *one);
    if (two != NULL) buf_char(&b, '_'), add_safe(&b, *two);
    base = b.n;
    for (k = 2;; k++) {
        buf_put(&b, ending, strlen(ending));
        low.n = 0;
        for (i = 0; i < b.n; i++) buf_char(&low, b.p[i] >= 'A' && b.p[i] <= 'Z' ? (char)(b.p[i] + ('a' - 'A')) : b.p[i]);
        ids_add(&d->names, low.p);
        if (d->names.n > before) break;
        b.n = base;
        {
            char number[24];
            sprintf(number, "-%lu", (unsigned long)k);
            buf_put(&b, number, strlen(number));
        }
    }
    put_key(d->manifest, key, b.p, b.n);
    *path = join_path(d->dir, b.p);
    f = open_output(*path);
    free(b.p);
    free(low.p);
    return f;
}

static void done(FILE *f, char *path)
{
    close_output(f, path);
    free(path);
}

static void put_field_name(moxi_file *m, FILE *f, const char *key, uint32_t field_no)
{
    moxi_field x;
    moxi_get_field(m, field_no, &x);
    put_name(f, key, x.name);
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

static void export_matrix(moxi_file *m, folder *d, uint32_t no)
{
    moxi_matrix x;
    moxi_axis row, col;
    FILE *f, *list = d->manifest;
    char *path;
    uint32_t k, first, n;
    int stored = 0;
    moxi_get_matrix(m, no, &x);
    moxi_get_axis(m, x.row_axis, &row);
    moxi_get_axis(m, x.col_axis, &col);
    fputs("matrix", list);
    put_name(list, "name", x.name);
    put_name(list, "rows", row.name);
    put_name(list, "cols", col.name);
    put_text(list, "type", moxi_type_name(x.elem_type));
    put_text(list, "layout", (x.flags & MOXI_MATRIX_SPARSE) != 0 ? "sparse" : "dense");
    if ((x.flags & MOXI_MATRIX_SPARSE) != 0) put_text(list, "implicit", (x.flags & MOXI_MATRIX_IMPLICIT_MISSING) != 0 ? "missing" : "zero");
    put_text(list, "symmetric", (x.flags & MOXI_MATRIX_SYMMETRIC) != 0 ? "yes" : "no");
    if (x.row_map != MOXI_NONE) put_text(list, "row_map", "yes");
    if (x.col_map != MOXI_NONE) put_text(list, "col_map", "yes");
    if (x.n_chunks > 1) {
        strbuf rows = {NULL, 0, 0};
        for (k = 0; k < x.n_chunks; k++) {
            moxi_chunk c;
            char number[24];
            moxi_get_chunk(m, x.first_chunk + k, &c);
            sprintf(number, "%s%" PRIu64, k > 0 ? ";" : "", c.row_count);
            buf_put(&rows, number, strlen(number));
        }
        put_key(list, "chunk_rows", rows.p, rows.n);
        free(rows.p);
    }
    if (x.elem_type == MOXI_BOOL && (x.flags & MOXI_MATRIX_SPARSE) != 0)
        for (k = 0; k < x.n_chunks && !stored; k++) {
            moxi_chunk c;
            moxi_array_info a;
            moxi_get_chunk(m, x.first_chunk + k, &c);
            if (c.values_array == MOXI_NONE) continue;
            moxi_get_array(m, c.values_array, &a);
            stored = a.null_count == 0 && all_true(m, c.values_array);
        }
    if (stored) put_text(list, "true_values", "stored");
    f = new_file(d, "file", "matrix", &x.name, NULL, ".tsv", &path);
    write_stored_matrix(m, f, no, '\t');
    done(f, path);
    moxi_fields_of(m, MOXI_OWNER_MATRIX_ROWS, no, &first, &n);
    if (n > 0) {
        f = new_file(d, "row_fields", "rows", &x.name, NULL, ".tsv", &path);
        write_fields_table(m, f, MOXI_OWNER_MATRIX_ROWS, no, '\t', TYPES_MOXI);
        done(f, path);
    }
    moxi_fields_of(m, MOXI_OWNER_MATRIX_COLS, no, &first, &n);
    if (n > 0) {
        f = new_file(d, "col_fields", "cols", &x.name, NULL, ".tsv", &path);
        write_fields_table(m, f, MOXI_OWNER_MATRIX_COLS, no, '\t', TYPES_MOXI);
        done(f, path);
    }
    putc('\n', list);
}

void export_folder(moxi_file *m, const char *dir)
{
    folder d;
    moxi_info info;
    moxi_axis x;
    char hash[65], *path, *list_path = join_path(dir, MANIFEST);
    FILE *f, *list;
    uint32_t i, k, n;

    moxi_get_info(m, &info);
    make_folder(dir);
    memset(&d, 0, sizeof d);
    d.dir = dir;
    ids_add(&d.names, MANIFEST);
    d.manifest = list = open_output(list_path);
    fputs("moxi-text\tversion=1\noriginal", list);
    moxi_sha256_text(info.sha256, hash);
    put_text(list, "sha256", hash);
    f = new_file(&d, "file", "original", NULL, NULL, ".tsv", &path);
    write_attrs_table(m, f, ATTRS_FILE, '\t');
    done(f, path);
    putc('\n', list);

    for (i = 0; i < info.n_axes; i++) {
        moxi_get_axis(m, i, &x);
        fputs("axis", list);
        put_name(list, "name", x.name);
        put_text(list, "feature", x.is_feature ? "yes" : "no");
        f = new_file(&d, "file", "axis", &x.name, NULL, ".tsv", &path);
        write_fields_table(m, f, MOXI_OWNER_AXIS, i, '\t', TYPES_MOXI);
        done(f, path);
        putc('\n', list);
    }
    for (i = 0; i < info.n_matrices; i++) export_matrix(m, &d, i);
    for (i = 0; i < info.n_trees; i++) {
        moxi_tree t;
        int newick = newick_is_exact(m, i);
        moxi_get_tree(m, i, &t);
        moxi_get_axis(m, t.axis, &x);
        fputs("tree", list);
        put_name(list, "axis", x.name);
        put_name(list, "name", t.name);
        put_text(list, "rooted", (t.flags & MOXI_TREE_ROOTED) != 0 ? "yes" : "no");
        f = new_file(&d, "file", "tree", &x.name, &t.name, newick ? ".nwk" : ".tsv", &path);
        if (newick) write_newick(f, m, i);
        else write_nodes(f, m, i, '\t');
        done(f, path);
        putc('\n', list);
    }
    for (i = 0; i < info.n_hierarchies; i++) {
        moxi_hierarchy h;
        moxi_get_hierarchy(m, i, &h);
        moxi_get_axis(m, h.axis, &x);
        fputs("hierarchy", list);
        put_name(list, "axis", x.name);
        put_name(list, "name", h.name);
        for (k = 0; k < h.n_levels; k++) {
            moxi_level lv;
            moxi_get_level(m, h.first_level + k, &lv);
            put_field_name(m, list, "level", lv.field);
            if (lv.confidence_field != MOXI_NONE) put_field_name(m, list, "confidence", lv.confidence_field);
        }
        putc('\n', list);
    }
    moxi_fields_of(m, MOXI_OWNER_HISTORY, 0, &k, &n);
    if (n > 0) {
        fputs("history", list);
        f = new_file(&d, "file", "history", NULL, NULL, ".tsv", &path);
        write_fields_table(m, f, MOXI_OWNER_HISTORY, 0, '\t', TYPES_MOXI);
        done(f, path);
        putc('\n', list);
    }
    fputs("attributes", list);
    f = new_file(&d, "file", "attributes", NULL, NULL, ".tsv", &path);
    write_attrs_table(m, f, ATTRS_DATA, '\t');
    done(f, path);
    putc('\n', list);
    done(list, list_path);
    ids_free(&d.names);
}

/* ---- reading ------------------------------------------------------------- */

typedef struct pair {
    const char *key, *value;
    int used;
} pair;

typedef struct entry {
    const char *word;
    pair *pairs;
    size_t n;
    uint64_t line;
} entry;

/* The value of a key, or NULL. */
static const char *look(const char *path, entry *e, const char *key)
{
    const char *found = NULL;
    size_t i;
    for (i = 0; i < e->n; i++) {
        if (strcmp(e->pairs[i].key, key) != 0) continue;
        if (found != NULL) die_at(path, e->line, "%s= is given twice", key);
        found = e->pairs[i].value;
        e->pairs[i].used = 1;
    }
    return found;
}

static const char *need(const char *path, entry *e, const char *key)
{
    const char *v = look(path, e, key);
    if (v == NULL || *v == '\0') die_at(path, e->line, "the row '%s' needs %s=...", e->word, key);
    return v;
}

/* A file in the folder. The manifest cannot reach out of the folder, since it
 * may come from somebody else. */
static const char *file_in(builder *b, const char *path, const entry *e, const char *dir, const char *name)
{
    const char *s;
    char *full, *copy;
    int bad = name[0] == '/' || name[0] == '\\' || name[0] == '\0' || strchr(name, ':') != NULL;
    for (s = name; !bad && s != NULL; s = s[strcspn(s, "/\\")] != '\0' ? s + strcspn(s, "/\\") + 1 : NULL)
        bad = strncmp(s, "..", 2) == 0 && (s[2] == '\0' || s[2] == '/' || s[2] == '\\');
    if (bad) die_at(path, e->line, "'%s' is not the name of a file in the folder", show(name));
    full = join_path(dir, name);
    copy = KEEP(b, full);
    free(full);
    return copy;
}

static size_t need_axis(const builder *b, const char *path, const entry *e, const char *name)
{
    size_t no = find_axis(b, name, strlen(name));
    if (no == b->n_axes) die_at(path, e->line, "there is no axis `%s`", show(name));
    return no;
}

static int yes_or_no(const char *path, entry *e, const char *key)
{
    const char *v = look(path, e, key);
    if (v == NULL) return -1;
    if (strcmp(v, "yes") == 0) return 1;
    if (strcmp(v, "no") != 0) die_at(path, e->line, "%s= must be yes or no, not '%s'", key, show(v));
    return 0;
}

static void check_free(const builder *b, const char *path, const entry *e, const char *name)
{
    strbuf why = {NULL, 0, 0};
    if (!name_is_free(b, name, &why)) die_at(path, e->line, "%s", why.p);
}

static void from_axis(builder *b, const char *path, const char *dir, entry *e, int is_first)
{
    const char *name = need(path, e, "name"), *file = file_in(b, path, e, dir, need(path, e, "file"));
    const int is_feature = yes_or_no(path, e, "feature") == 1, is_samples = moxi_means_samples(name, strlen(name));
    size_t no = find_axis(b, name, strlen(name));
    const int is_new = no == b->n_axes;
    frame f;
    if (is_first && !is_samples) die_at(path, e->line, "the first axis holds the samples, so its name is `samples`, and not `%s`", show(name));
    if (is_first && is_feature) die_at(path, e->line, "the first axis holds the samples, so it cannot have feature=yes");
    if (!is_first && is_samples) die_at(path, e->line, "two axes are called `samples`");
    read_frame(b, file, FRAME_FIELDS, &f);
    prefix_frame(b, &f, b->prefix);
    if (is_new && !is_first) check_free(b, path, e, name);
    if (is_new) no = add_axis(b, name, is_feature);
    bind_frame(b, &f, no, is_new);
}

static void from_matrix(builder *b, const char *path, const char *dir, entry *e)
{
    const char *name = need(path, e, "name"), *v;
    size_t rows = need_axis(b, path, e, need(path, e, "rows")), cols = need_axis(b, path, e, need(path, e, "cols"));
    matrix *m;
    labels ids[2];
    frame f;
    int k;
    check_free(b, path, e, name);
    m = add_matrix(b, name, file_in(b, path, e, dir, need(path, e, "file")));
    m->as_is = 1;
    if ((v = look(path, e, "type")) != NULL) {
        char err[256];
        vtype t;
        if (!parse_type(v, &t, NULL, err)) die_at(path, e->line, "%s", err);
        if (t.kind != T_INTEGER && (t.kind != T_PLAIN || t.type == MOXI_STRING)) die_at(path, e->line, "a matrix cannot have type=%s", show(v));
        m->integers = t.kind == T_INTEGER;
        m->type = t.type;
    }
    if ((v = look(path, e, "layout")) != NULL) {
        if (strcmp(v, "dense") == 0) m->layout = MOXI_LAYOUT_DENSE;
        else if (strcmp(v, "sparse") == 0) m->layout = MOXI_LAYOUT_SPARSE;
        else die_at(path, e->line, "layout= must be dense or sparse, not '%s'", show(v));
    }
    if ((v = look(path, e, "implicit")) != NULL) {
        if (strcmp(v, "zero") == 0) m->implicit = MOXI_IMPLICIT_ZERO;
        else if (strcmp(v, "missing") == 0) m->implicit = MOXI_IMPLICIT_MISSING;
        else die_at(path, e->line, "implicit= must be zero or missing, not '%s'", show(v));
        if (m->implicit == MOXI_IMPLICIT_MISSING && m->layout == MOXI_LAYOUT_DENSE) die_at(path, e->line, "a matrix with layout=dense cannot have implicit=missing");
    }
    m->symmetric = yes_or_no(path, e, "symmetric");
    m->side[0].map = yes_or_no(path, e, "row_map") == 1;
    m->side[1].map = yes_or_no(path, e, "col_map") == 1;
    if ((v = look(path, e, "true_values")) != NULL) {
        if (strcmp(v, "stored") != 0) die_at(path, e->line, "true_values= must be `stored`, not '%s'", show(v));
        m->store_true = 1;
    }
    if ((v = look(path, e, "chunk_rows")) != NULL) {
        size_t cap = 0;
        for (;;) {
            char number[24];
            size_t n = strcspn(v, ";");
            whole w = {0, 0};
            if (n < sizeof number) memcpy(number, v, n), number[n] = '\0';
            if (n >= sizeof number || !parse_whole(number, &w) || w.neg)
                die_at(path, e->line, "chunk_rows= must be numbers of rows, separated by semicolons");
            GROW(m->chunk_rows, cap, m->n_chunk_rows + 1);
            m->chunk_rows[m->n_chunk_rows++] = w.mag;
            if (v[n] == '\0') break;
            v += n + 1;
        }
    }
    memset(ids, 0, sizeof ids);
    read_numbers(b, m, ids, NULL);
    bind_side(b, m, 0, &ids[0], rows, 0);
    bind_side(b, m, 1, &ids[1], cols, 0);
    for (k = 0; k < 2; k++) {
        if ((v = look(path, e, k == 0 ? "row_fields" : "col_fields")) == NULL) continue;
        read_frame(b, file_in(b, path, e, dir, v), FRAME_FIELDS, &f);
        prefix_frame(b, &f, b->prefix);
        bind_side_frame(b, &f, m, k);
    }
}

static void from_tree(builder *b, const char *path, const char *dir, entry *e)
{
    const char *name = need(path, e, "name");
    size_t no = need_axis(b, path, e, need(path, e, "axis"));
    tree *t;
    check_free(b, path, e, name);
    t = add_tree(b, no, name, file_in(b, path, e, dir, need(path, e, "file")));
    t->rooted = yes_or_no(path, e, "rooted");
    open_tree(b, t);
}

static void from_hierarchy(builder *b, const char *path, entry *e)
{
    const char *name = need(path, e, "name");
    size_t no = need_axis(b, path, e, need(path, e, "axis")), i;
    hierarchy *h;
    check_free(b, path, e, name);
    h = add_hierarchy(b, no, name);
    for (i = 0; i < e->n; i++) {
        pair *p = &e->pairs[i];
        if (strcmp(p->key, "level") == 0 || strcmp(p->key, "confidence") == 0) p->value = folder_field(b, &b->axes[no].fields, p->value);
        if (strcmp(p->key, "level") == 0) {
            column *c = find_column(&b->axes[no].fields, p->value);
            if (c != NULL) c->is_level = 1;
            add_level(h, p->value, NULL);
        } else if (strcmp(p->key, "confidence") == 0) {
            if (h->n == 0 || h->confidence[h->n - 1] != NULL) die_at(path, e->line, "a confidence= must follow the level= that it belongs to");
            h->confidence[h->n - 1] = p->value;
            if (find_column(&b->axes[no].fields, p->value) != NULL && find_column(&b->axes[no].fields, p->value)->type.kind == T_AUTO)
                find_column(&b->axes[no].fields, p->value)->type.kind = T_NUMBER;
        } else {
            continue;
        }
        p->used = 1;
    }
    if (h->n == 0) die_at(path, e->line, "the hierarchy `%s` has no level=", show(name));
}

static void from_original(builder *b, const char *path, const char *dir, entry *e)
{
    const char *hash = need(path, e, "sha256"), *file = look(path, e, "file");
    if (strlen(hash) != 64 || strspn(hash, "0123456789abcdef") != 64) die_at(path, e->line, "sha256= must be 64 digits from 0 to f");
    if (b->adding) { /* the step says what it has read */
        GROW(b->inputs, b->cap_inputs, b->n_inputs + 1);
        b->inputs[b->n_inputs++] = hash;
    } else if (!b->reencode) {
        attr_text(b, "the manifest", "derived_from", hash);
    } else {
        if (file == NULL) die_at(path, e->line, "--reencode needs file=, the attributes of the original file");
        read_attrs_table(b, file_in(b, path, e, dir, file), '\t', 1);
    }
}

int is_folder(const char *path)
{
    char *list = join_path(path, MANIFEST);
    const int found = strcmp(path, "-") != 0 && is_input(list);
    free(list);
    return found;
}

void read_folder(builder *b, const char *dir)
{
    static const char *const words[] = {"axis", "matrix", "tree", "hierarchy", "history", "attributes", "original", NULL};
    char *path = join_path(dir, MANIFEST);
    entry *all = NULL;
    size_t n = 0, cap = 0, i, k;
    int w, seen[7] = {0, 0, 0, 0, 0, 0, 0};
    table t;

    int n_read = 0;
    static size_t n_folders = 0;
    frame f;
    b->folder = ++n_folders;
    b->keep_nan = 1;
    b->sep = '\t';
    b->quotes = 1;
    rows_open(&t, path, '\t');
    while (rows_next(&t)) {
        entry *e;
        if (!t.quoted[0] && CELL(&t, 0)[0] == '#') continue;
        GROW(all, cap, n + 1);
        e = &all[n++];
        e->word = KEEP(b, CELL(&t, 0));
        e->line = t.line;
        e->n = 0;
        e->pairs = (pair *)cli_alloc(t.n_cells, sizeof *e->pairs);
        for (k = 1; k < t.n_cells; k++) {
            char *cell_text = KEEP(b, CELL(&t, k)), *eq = strchr(cell_text, '=');
            if (*cell_text == '\0') continue;
            if (eq == NULL) die_at(path, t.line, "'%s' is not of the form key=value", show(cell_text));
            *eq = '\0';
            e->pairs[e->n].key = cell_text;
            e->pairs[e->n++].value = eq + 1;
        }
    }
    table_close(&t);
    if (n == 0 || strcmp(all[0].word, "moxi-text") != 0)
        die("%s: this is not a manifest of a moxi dataset; its first row must be `moxi-text`", path);
    if (strcmp(need(path, &all[0], "version"), "1") != 0)
        die_at(path, all[0].line, "version=%s of the text form is not known to this program", show(need(path, &all[0], "version")));
    for (i = 1; i < n; i++) {
        for (w = 0; words[w] != NULL && strcmp(all[i].word, words[w]) != 0; w++) {}
        if (words[w] == NULL)
            die_at(path, all[i].line, "'%s' is not one of axis, matrix, tree, hierarchy, history, attributes and original", show(all[i].word));
        if (w >= 4 && seen[w]++ > 0) die_at(path, all[i].line, "a second row '%s'", words[w]);
    }
    /* What others refer to comes first. */
    for (w = 0; words[w] != NULL; w++) {
        for (i = 1; i < n; i++) {
            entry *e = &all[i];
            if (strcmp(e->word, words[w]) != 0) continue;
            switch (w) {
            case 0: from_axis(b, path, dir, e, n_read++ == 0); break;
            case 1: from_matrix(b, path, dir, e); break;
            case 2: from_tree(b, path, dir, e); break;
            case 3: from_hierarchy(b, path, e); break;
            case 4:
                if (b->adding || b->history.n > 0) {
                    need(path, e, "file");
                    warn("%s: the history of the folder is left out, because the file has its own", path);
                    break;
                }
                read_frame(b, file_in(b, path, e, dir, need(path, e, "file")), FRAME_HISTORY, &f);
                read_history(b, &f);
                break;
            case 5: read_attrs_table(b, file_in(b, path, e, dir, need(path, e, "file")), '\t', 1); break;
            default: from_original(b, path, dir, e); break;
            }
            for (k = 0; k < e->n; k++)
                if (!e->pairs[k].used) die_at(path, e->line, "the row '%s' has no key '%s'", e->word, show(e->pairs[k].key));
        }
        if (w == 0 && n_read == 0) die("%s: there is no axis", path);
    }
    for (i = 0; i < n; i++) free(all[i].pairs);
    free(all);
    b->folder = 0;
}
