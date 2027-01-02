/*
 * attrs.c - attributes: their owners, keys, types and values; and the types of
 * the columns of the history.
 *
 * An attribute belongs to the file or to an object in it. The actions of `create` and `add`
 * name the object with options (find_target). A table of attributes, which a folder of
 * `moxi export --all` has, writes the owner as a path:
 *
 *   axis/AXIS          field/AXIS/FIELD        row-field/MATRIX/FIELD
 *   matrix/MATRIX      tree/AXIS/TREE          col-field/MATRIX/FIELD
 *   hierarchy/AXIS/HIERARCHY                   history-field/FIELD
 *
 * and leaves it out for the file. In a name, \/ stands for a slash and \\ for a backslash.
 *
 * A key that the format registers for this kind of owner (spec U2) has a value
 * of the type listed there; a file with another is invalid (spec D13.1), so another
 * is refused here. Any other key is the user's own, and is text unless a type is
 * given.
 *
 * A table of attributes has the columns owner, key, type and value. A type with [] after
 * it is a sequence of values, even when there is only one, and is written like a list,
 * [a;b;c].
 *
 * SPDX-License-Identifier: MIT
 */
#include "build.h"

#include <stdlib.h>
#include <string.h>

/* ---- owners ----------------------------------------------------------------- */

static const struct {
    const char *word, *what;
    int n_names;
} OWNERS[] = {{"file", "the file", 0},          {"axis", "an axis", 1},          {"field", "a field", 2},
              {"matrix", "a matrix", 1},        {"tree", "a tree", 2},           {"hierarchy", "a hierarchy", 2},
              {"row-field", "a field", 2},      {"col-field", "a field", 2},     {"history-field", "a field", 1}};
enum { N_OWNERS = sizeof OWNERS / sizeof OWNERS[0] };

void read_owner(builder *b, const char *s, owner *o, const char *path, uint64_t line)
{
    const char *all = s;
    size_t n = strspn(s, "abcdefghijklmnopqrstuvwxyz-");
    int i, k;
    memset(o, 0, sizeof *o);
    if (*s == '\0') return;
    for (i = 0; i < N_OWNERS && (strlen(OWNERS[i].word) != n || memcmp(OWNERS[i].word, s, n) != 0); i++) {}
    if (i == N_OWNERS || (s[n] != '/' && s[n] != '\0'))
        bad_input(path, line, "'%s' is not an owner; use axis/NAME, matrix/NAME, field/AXIS/NAME, tree/AXIS/NAME, hierarchy/AXIS/NAME, "
                  "row-field/MATRIX/NAME, col-field/MATRIX/NAME or history-field/NAME", show(s));
    o->kind = i;
    s += n;
    for (k = 0; k < OWNERS[i].n_names; k++) {
        strbuf name = {NULL, 0, 0};
        buf_put(&name, "", 0);
        if (*s == '/')
            for (s++; *s != '\0' && *s != '/'; s++) {
                if (*s == '\\' && s[1] != '\0') s++;
                buf_char(&name, *s);
            }
        if (name.n == 0) bad_input(path, line, "'%s' lacks a name; the owner is written as %s/%s", show(all), OWNERS[i].word,
                                   OWNERS[i].n_names == 2 ? "NAME/NAME" : "NAME");
        o->name[k] = keep(b, name.p, name.n);
        if (k == 0 && (i == OWN_AXIS || i == OWN_FIELD || i == OWN_TREE || i == OWN_HIERARCHY) && moxi_means_samples(name.p, name.n)) o->name[k] = MOXI_SAMPLES;
        free(name.p);
    }
    if (*s != '\0') bad_input(path, line, "'%s' does not fit the form %s/%s", show(all), OWNERS[i].word,
                              OWNERS[i].n_names == 2 ? "NAME/NAME" : OWNERS[i].n_names == 1 ? "NAME" : "");
}

/* ---- what --on means -------------------------------------------------------- */

typedef struct target_list {
    owner *own;
    size_t n, cap;
} target_list;

static void add_target(target_list *l, int kind, const char *first, const char *second)
{
    GROW(l->own, l->cap, l->n + 1);
    l->own[l->n].kind = kind;
    l->own[l->n].name[0] = first;
    l->own[l->n++].name[1] = second;
}

/* The matrix of that number, old ones first: its name and its fields. */
static const char *matrix_at(const builder *b, size_t i, const fieldset *fields[2])
{
    const size_t old = b->old_mats.n;
    int k;
    for (k = 0; k < 2; k++) fields[k] = i < old ? &b->old_mat[i].fields[k] : &b->mats[i - old].side[k].fields;
    return i < old ? b->old_mats.id[i] : b->mats[i - old].name;
}

/* The fields of that name: of one axis or matrix, or when `of` is NULL of all. */
static target_list fields_named(const builder *b, const owner *of, const char *name)
{
    target_list l = {NULL, 0, 0};
    const fieldset *fields[2];
    size_t i;
    int k;
    for (i = 0; i < b->n_axes; i++) {
        if (of != NULL && (of->kind != OWN_AXIS || strcmp(of->name[0], b->axes[i].name) != 0)) continue;
        if (has_field(&b->axes[i].fields, name)) add_target(&l, OWN_FIELD, b->axes[i].name, name);
    }
    for (i = 0; i < b->old_mats.n + b->n_mats; i++) {
        const char *m = matrix_at(b, i, fields);
        if (of != NULL && (of->kind != OWN_MATRIX || strcmp(of->name[0], m) != 0)) continue;
        for (k = 0; k < 2; k++)
            if (has_field(fields[k], name)) add_target(&l, k == 0 ? OWN_ROW_FIELD : OWN_COL_FIELD, m, name);
    }
    return l;
}

CLI_NORETURN static void die_both_sides(const builder *b, const char *option, const char *matrix_name, const char *field)
{
    die_usage(b->command, "%s: the rows and the columns of the matrix `%s` both have a field '%s', which this option cannot tell apart; the packages for R and Python can", option, show(matrix_name), show(field));
}

owner find_target(builder *b, const char *option, char *const *value, int n)
{
    owner o;
    target_list l;
    if (strcmp(option, "--on-history") == 0) {
        if (!has_field(&b->history, value[0])) die_usage(b->command, "%s: no table of this command gives the history a column '%s'", option, show(value[0]));
        memset(&o, 0, sizeof o);
        o.kind = OWN_HISTORY_FIELD;
        o.name[0] = value[0];
        return o;
    }
    if (find_object(b, value[0], &o)) {
        if (n == 1) return o;
        if (o.kind != OWN_AXIS && o.kind != OWN_MATRIX) die_usage(b->command, "%s: `%s` is a %s, and only axes and matrices have fields", option, show(value[0]), o.kind == OWN_TREE ? "tree" : "hierarchy");
        l = fields_named(b, &o, value[1]);
        if (l.n == 0) die_usage(b->command, "%s: the %s `%s` has no field '%s'", option, o.kind == OWN_AXIS ? "axis" : "matrix", show(o.name[0]), show(value[1]));
        if (l.n > 1) die_both_sides(b, option, o.name[0], value[1]);
        return l.own[0];
    }
    if (n == 2) die_usage(b->command, "%s: there is no axis or matrix `%s`", option, show(value[0]));
    l = fields_named(b, NULL, value[0]);
    if (l.n == 0) die_usage(b->command, "%s: nothing is called '%s': no axis, matrix, tree, hierarchy or field", option, show(value[0]));
    if (l.n > 1) { /* each owner once */
        strbuf list = {NULL, 0, 0};
        size_t i, k, owners = 0;
        for (i = 0; i < l.n; i++) {
            for (k = 0; k < i && strcmp(l.own[k].name[0], l.own[i].name[0]) != 0; k++) {}
            if (k < i) continue;
            buf_put(&list, ", or --on ", owners++ > 0 ? 10 : 0);
            put_argument(&list, l.own[i].name[0]);
            buf_char(&list, ' ');
            put_argument(&list, value[0]);
        }
        if (owners == 1) die_both_sides(b, option, l.own[0].name[0], value[0]);
        die_usage(b->command, "%s: %lu things have a field '%s'; say which one is meant: --on %s", option, (unsigned long)owners, show(value[0]), list.p);
    }
    return l.own[0];
}

static void put_path_name(strbuf *b, moxi_str s)
{
    uint32_t i;
    buf_char(b, '/');
    for (i = 0; i < s.len; i++) {
        if (s.ptr[i] == '/' || s.ptr[i] == '\\') buf_char(b, '\\');
        buf_char(b, s.ptr[i]);
    }
}

static void put_word(strbuf *b, const char *s) { buf_put(b, s, strlen(s)); }

void put_owner(strbuf *b, moxi_file *m, uint8_t owner_type, uint32_t no)
{
    moxi_axis x;
    moxi_matrix mat;
    if (owner_type == MOXI_OWNER_AXIS) {
        moxi_get_axis(m, no, &x);
        put_word(b, "axis");
        put_path_name(b, x.name);
    } else if (owner_type == MOXI_OWNER_MATRIX) {
        moxi_get_matrix(m, no, &mat);
        put_word(b, "matrix");
        put_path_name(b, mat.name);
    } else if (owner_type == MOXI_OWNER_FIELD) {
        moxi_field f;
        moxi_get_field(m, no, &f);
        if (f.owner_type == MOXI_OWNER_AXIS) {
            moxi_get_axis(m, f.owner, &x);
            put_word(b, "field");
            put_path_name(b, x.name);
        } else if (f.owner_type == MOXI_OWNER_HISTORY) {
            put_word(b, "history-field");
        } else {
            moxi_get_matrix(m, f.owner, &mat);
            put_word(b, f.owner_type == MOXI_OWNER_MATRIX_ROWS ? "row-field" : "col-field");
            put_path_name(b, mat.name);
        }
        put_path_name(b, f.name);
    } else if (owner_type == MOXI_OWNER_TREE) {
        moxi_tree t;
        moxi_get_tree(m, no, &t);
        moxi_get_axis(m, t.axis, &x);
        put_word(b, "tree");
        put_path_name(b, x.name);
        put_path_name(b, t.name);
    } else if (owner_type == MOXI_OWNER_HIERARCHY) {
        moxi_hierarchy h;
        moxi_get_hierarchy(m, no, &h);
        moxi_get_axis(m, h.axis, &x);
        put_word(b, "hierarchy");
        put_path_name(b, x.name);
        put_path_name(b, h.name);
    }
}

/* ---- registered keys (spec U2) ------------------------------------------------ */

/* What the format says about a key, or NULL when it does not register it. The
 * kinds of owner have the codes of the library, but for the three more kinds of
 * fields. */
static const moxi_key *known_key(int kind, const char *key)
{
    return moxi_key_info((uint8_t)(kind >= OWN_ROW_FIELD ? OWN_FIELD : kind), key, strlen(key));
}

static int has_type(const moxi_key *k, const char *type) { return k != NULL && strcmp(k->type, type) == 0; }

/* The type of a key in words. */
static const char *in_words(const moxi_key *k)
{
    return has_type(k, "strings") ? "a sequence of strings" : has_type(k, "string") ? "one string" : has_type(k, "number") ? "one number"
           : has_type(k, "time") ? "one date or datetime" : "one datetime";
}

static int fits_type(const moxi_key *k, const vtype *t)
{
    if (has_type(k, "number"))
        return t->kind == T_INTEGER || t->kind == T_NUMBER || (t->kind == T_PLAIN && t->type >= MOXI_INT8 && t->type <= MOXI_FLOAT64);
    if (has_type(k, "time") || has_type(k, "datetime")) return t->kind == T_DATETIME || (t->kind == T_DATE && has_type(k, "time"));
    return t->kind == T_PLAIN && t->type == MOXI_STRING;
}

static int fits_key(const moxi_key *k, const vtype *t, int scalar) { return scalar != has_type(k, "strings") && fits_type(k, t); }

static int is_hash(const char *s) { return strlen(s) == 64 && strspn(s, "0123456789abcdef") == 64; }

/* A column of the history with a registered name (spec U3.6) gets its type, and may not
 * have another (spec D14). `strings` is a list of text in every row. */
void apply_history(builder *b)
{
    static const char *const names[][2] = {{"string", "string"}, {"strings", "list(string)"}, {"number", "number"}, {"datetime", "datetime"}};
    size_t i, j, r, n;
    for (i = 0; i < b->history.n; i++) {
        column *c = &b->history.cols[i];
        const moxi_key *k = moxi_key_info(MOXI_OWNER_HISTORY, c->name, strlen(c->name));
        const vtype *of = &c->type;
        char err[256];
        if (k == NULL || c->type.kind == T_REASON) continue;
        for (j = 0; strcmp(names[j][0], k->type) != 0; j++) {}
        if (!c->declared) parse_type(names[j][1], &c->type, NULL, err);
        else if (has_type(k, "strings") ? of->kind != T_LIST || !fits_type(k, of->child) : !fits_type(k, of))
            die("%s: the column '%s' of the history must have the type %s", c->path, show(c->name), names[j][1]);
        c->declared = 1;
        for (r = 0; r < c->n && strcmp(k->key, "inputs") == 0; r++) {
            cell *part;
            if (c->cells[r].text == NULL || (is_na(c->cells[r].text) && !c->cells[r].quoted)) continue;
            split_list(&c->cells[r], 0, c->path, c->name, &part, &n);
            for (j = 0; j < n; j++)
                if (part[j].text == NULL || !is_hash(part[j].text))
                    die_at(c->path, c->cells[r].line, "`inputs` lists the SHA-256 of files, each as 64 digits from 0 to f, and here is '%s'",
                           part[j].text != NULL ? show(part[j].text) : "");
            free(part);
        }
    }
}

static int has_control(const char *s)
{
    for (; *s != '\0'; s++)
        if ((unsigned char)*s < 0x20 || *s == 0x7F) return 1;
    return 0;
}

/* ---- adding ------------------------------------------------------------------- */

static int same_owner(const owner *a, const owner *b)
{
    int k;
    if (a->kind != b->kind) return 0;
    for (k = 0; k < OWNERS[a->kind].n_names; k++)
        if (strcmp(a->name[k], b->name[k]) != 0) return 0;
    return 1;
}

static int is_file_key(const char *key) { return strncmp(key, "file_", 5) == 0 || strcmp(key, "derived_from") == 0; }

/* Adds an attribute, or more values to a sequence. type is NULL for the usual
 * type of the key. A value from the command line takes the place of one from
 * a table. */
static void add_attribute(builder *b, const owner *o, const char *key, const vtype *type, int scalar, const cell *value, size_t n,
                          const char *path, uint64_t line)
{
    const moxi_key *k = known_key(o->kind, key);
    attribute *a;
    vtype usual;
    size_t i;
    memset(&usual, 0, sizeof usual);
    usual.kind = T_PLAIN;
    usual.type = MOXI_STRING;
    if (*key == '\0') bad_input(path, line, "an attribute has no key");
    if (has_control(key)) bad_input(path, line, "the key '%s' has a control character", show(key));
    if (o->kind == OWN_FILE && strcmp(key, "sha256") == 0) bad_input(path, line, "the hash of a file is computed and cannot be set");
    if (type == NULL) {
        type = &usual;
        if (has_type(k, "strings")) scalar = 0;
        if (has_type(k, "number")) usual.kind = T_NUMBER;
        if (has_type(k, "datetime")) usual.kind = T_DATETIME;
        if (has_type(k, "time")) {
            int32_t day;
            usual.kind = n > 0 && value[0].text != NULL && parse_date(value[0].text, 1, &day) ? T_DATE : T_DATETIME;
        }
    }
    if (k != NULL && !fits_key(k, type, scalar)) bad_input(path, line, "the attribute '%s' of %s must be %s", show(key), OWNERS[o->kind].what, in_words(k));
    for (i = 0; i < b->n_attrs && (strcmp(b->attrs[i].key, key) != 0 || !same_owner(&b->attrs[i].own, o)); i++) {}
    if (i == b->n_attrs) {
        GROW(b->attrs, b->cap_attrs, i + 1);
        memset(&b->attrs[i], 0, sizeof b->attrs[i]);
        b->n_attrs++;
    } else if (line != IN_ARGS && b->attrs[i].line == IN_ARGS) {
        return;
    } else if (o->kind == OWN_FILE && strcmp(key, "derived_from") == 0) {
        /* every file that this one is made from */
    } else if ((line == IN_ARGS && b->attrs[i].line != IN_ARGS) || b->attrs[i].line == 0) { /* 0: what a BIOM table says */
        b->attrs[i].n = 0;
    } else {
        bad_input(path, line, "the attribute '%s' is given twice", show(key));
    }
    a = &b->attrs[i];
    a->own = *o;
    a->key = KEEP(b, key);
    a->type = *type;
    a->scalar = scalar;
    a->path = KEEP(b, path);
    a->line = line;
    for (i = 0; i < n; i++) {
        GROW(a->value, a->cap, a->n + 1);
        a->value[a->n] = value[i];
        if (value[i].text != NULL) a->value[a->n].text = KEEP(b, value[i].text);
        a->n++;
    }
}

static cell given(const char *text)
{
    cell c;
    c.text = text;
    c.line = IN_ARGS;
    c.quoted = 1; /* what is typed is meant, also "" and NA */
    return c;
}

void attr_text(builder *b, const char *option, const char *key, const char *value)
{
    owner o;
    cell c = given(value);
    memset(&o, 0, sizeof o);
    add_attribute(b, &o, key, NULL, 1, &c, 1, option, IN_ARGS);
}

void attr_tag(builder *b, const owner *o, const tag *t)
{
    cell c = given(t->value != NULL ? t->value : "true");
    vtype yes;
    size_t i;
    for (i = 0; i < b->n_attrs; i++)
        if (strcmp(b->attrs[i].key, t->key) == 0 && same_owner(&b->attrs[i].own, o)) return;
    memset(&yes, 0, sizeof yes);
    yes.kind = T_PLAIN;
    yes.type = MOXI_BOOL;
    if (t->value == NULL) c.quoted = 0;
    add_attribute(b, o, t->key, t->value == NULL ? &yes : NULL, !has_type(known_key(o->kind, t->key), "strings"), &c, 1, "--tag", IN_ARGS);
}

void attr_action(builder *b, const owner *o, char *const *value, int n, const vtype *type, int sequence)
{
    static const char path[] = "--attr";
    const char *key = value[0];
    const moxi_key *k = known_key(o->kind, key);
    cell *c = (cell *)cli_alloc((size_t)n, sizeof *c);
    int i;
    if (o->kind == OWN_FILE && strcmp(key, "file_written") == 0) bad_input(path, IN_ARGS, "use --file-written for the attribute 'file_written'");
    if (o->kind == OWN_FILE && strcmp(key, "file_writer") == 0) bad_input(path, IN_ARGS, "`file_writer` names this program and cannot be set");
    if (o->kind == OWN_FILE && strcmp(key, "default") == 0 && n == 2 && !has_matrix(b, value[1])) bad_input(path, IN_ARGS, "default: there is no matrix `%s`", show(value[1]));
    for (i = 1; i < n; i++) {
        c[i - 1] = given(value[i]);
        if (type != NULL && !is_text_type(type)) c[i - 1].quoted = 0;
    }
    add_attribute(b, o, key, type, n == 2 && !sequence && !has_type(k, "strings"), c, (size_t)n - 1, path, IN_ARGS);
    free(c);
}

/* ---- tables of attributes ------------------------------------------------------ */

void read_attrs_table(builder *b, const char *path, int sep, int quotes)
{
    static const char *const names[] = {"owner", "key", "type", "value"};
    table t;
    size_t at[4], j, k, n_left = 0;
    table_open(&t, path, sep, quotes);
    path = KEEP(b, t.path);
    for (k = 0; k < 4; k++) at[k] = 0;
    for (j = 0; j <= t.n_names; j++) {
        const char *name = j == 0 ? t.label : t.names[j - 1];
        for (k = 0; k < 4 && strcmp(name, names[k]) != 0; k++) {}
        if (k == 4) die_at(path, 1, "a table of attributes has the columns owner, key, type and value, and not '%s'", show(name));
        at[k] = j + 1;
    }
    if (at[1] == 0 || at[3] == 0) die_at(path, 1, "a table of attributes needs the columns key and value");
    while (table_next(&t)) {
        const char *part[4], *key;
        size_t len, n = 1;
        int typed = 0, scalar = 1;
        vtype type;
        owner o;
        cell c, *values = &c;
        for (k = 0; k < 4; k++) part[k] = at[k] > 0 && at[k] <= t.n_cells ? CELL(&t, at[k] - 1) : "";
        if (!t.quoted[0] && CELL(&t, 0)[0] == '#') continue;
        read_owner(b, part[0], &o, path, t.line);
        if (o.kind == OWN_FIELD || o.kind == OWN_ROW_FIELD || o.kind == OWN_COL_FIELD) { /* (it may have got another name) */
            const size_t x = o.kind == OWN_FIELD ? find_axis(b, o.name[0], strlen(o.name[0])) : find_matrix(b, o.name[0], strlen(o.name[0]));
            static const fieldset none;
            o.name[1] = folder_field(b, o.kind == OWN_FIELD ? (x < b->n_axes ? &b->axes[x].fields : &none) : x < b->n_mats ? &b->mats[x].side[o.kind == OWN_COL_FIELD].fields : &none, o.name[1]);
        }
        key = part[1];
        len = strlen(part[2]);
        if (len > 0) {
            char err[256];
            char *text = keep(b, part[2], len);
            if (len >= 2 && strcmp(text + len - 2, "[]") == 0) {
                scalar = 0;
                text[len - 2] = '\0';
            }
            if (!parse_type(text, &type, NULL, err)) die_at(path, t.line, "%s", err);
            if (type.kind == T_REASON) die_at(path, t.line, "an attribute cannot be a reason");
            typed = 1;
        } else if (has_type(known_key(o.kind, key), "strings")) {
            scalar = 0;
        }
        if (!b->reencode && o.kind == OWN_FILE && (strcmp(key, "file_written") == 0 || strcmp(key, "file_writer") == 0))
            die_at(path, t.line, "every new file has its own `%s`; remove this row%s", key, key[8] == 't' ? " and use --file-written" : "");
        if (b->adding && owner_is_old(b, &o)) { /* what the file has is not for the folder to change */
            n_left++;
            continue;
        }
        c.text = at[3] <= t.n_cells ? part[3] : NULL;
        c.line = t.line;
        c.quoted = at[3] <= t.n_cells && t.quoted[at[3] - 1];
        if (!scalar) {
            if (c.text == NULL || is_na(c.text)) {
                /* a sequence is never missing as a whole; without a type it is one value */
                if (c.text != NULL && c.quoted && !typed) n = 1;
                else die_at(path, t.line, "the sequence '%s' has no value; write [] for an empty one", show(key));
            } else {
                split_list(&c, typed && type.kind == T_LIST, path, key, &values, &n);
            }
        }
        add_attribute(b, &o, key, typed ? &type : NULL, scalar, values, n, path, t.line);
        if (values != &c) free(values);
    }
    table_close(&t);
    if (n_left > 0) warn("%s: %lu attributes of the file, and of what it has already, are left out", path, (unsigned long)n_left);
}

int is_about_file(const moxi_attr *t)
{
    char key[16] = "";
    if (t->owner_type != MOXI_OWNER_FILE || t->key.len < 6) return 0;
    memcpy(key, t->key.ptr, t->key.len < sizeof key ? t->key.len : sizeof key - 1);
    return memchr(t->key.ptr, ':', t->key.len) == NULL && is_file_key(key);
}

void write_attrs_table(moxi_file *m, FILE *out, int which, int sep)
{
    moxi_info info;
    strbuf text = {NULL, 0, 0};
    uint32_t i;
    uint64_t k;
    moxi_get_info(m, &info);
    fprintf(out, "owner%ckey%ctype%cvalue\n", sep, sep, sep);
    for (i = 0; i < info.n_attrs; i++) {
        moxi_attr t;
        values v;
        int scalar;
        moxi_get_attr(m, i, &t);
        if ((which & (is_about_file(&t) ? ATTRS_FILE : ATTRS_DATA)) == 0) continue;
        scalar = (t.flags & MOXI_ATTR_SCALAR) != 0;
        text.n = 0;
        put_owner(&text, m, t.owner_type, t.owner);
        if (text.n > 0) put_cell(out, text.p, text.n, sep, 0);
        putc(sep, out);
        put_cell(out, t.key.ptr, t.key.len, sep, 0);
        putc(sep, out);
        text.n = 0;
        put_type(&text, m, t.array);
        if (!scalar) buf_put(&text, "[]", 2);
        put_cell(out, text.p, text.n, sep, 0);
        putc(sep, out);
        values_open(m, t.array, &v);
        text.n = 0;
        if (scalar) {
            if (put_value(&text, &v, 0)) put_cell(out, text.p != NULL ? text.p : "", text.n, sep, 0);
        } else {
            buf_char(&text, '[');
            for (k = 0; k < v.a.length; k++) {
                if (k > 0) buf_char(&text, ';');
                if (values_are_text(&v) && MOXI_IS_VALID(&v.a, k)) {
                    moxi_str s = values_str(&v, k);
                    put_item(&text, s.ptr, s.len);
                } else if (!put_value(&text, &v, k)) {
                    buf_put(&text, "NA", 2);
                }
            }
            buf_char(&text, ']');
            put_cell(out, text.p, text.n, sep, 0);
        }
        putc('\n', out);
        values_close(m, &v);
    }
    free(text.p);
}

/* ---- writing ------------------------------------------------------------------- */

void write_attrs(builder *b)
{
    size_t i, k;
    int have_writer = 0, have_time = 0;
    int64_t us;
    for (i = 0; i < b->n_attrs; i++) {
        const attribute *a = &b->attrs[i];
        uint8_t type;
        uint32_t no, array;
        find_owner(b, &a->own, a->path, a->line, &type, &no);
        if (type == MOXI_OWNER_FILE) {
            if (strcmp(a->key, "file_writer") == 0) have_writer = 1;
            if (strcmp(a->key, "file_written") == 0) {
                if (b->written != NULL) continue;
                have_time = 1;
            }
            if (strcmp(a->key, "identifier") == 0 && a->n == 1 && a->value[0].text != NULL && a->value[0].text[0] == '\0' && a->value[0].quoted)
                bad_input(a->path, a->line, "the identifier is empty");
            if (strcmp(a->key, "default") == 0 &&
                (a->value[0].text == NULL ||
                 !has_matrix(b, a->value[0].text)))
                bad_input(a->path, a->line, "default: there is no matrix `%s`", a->value[0].text != NULL ? show(a->value[0].text) : "");
            for (k = 0; k < a->n && strcmp(a->key, "derived_from") == 0; k++)
                if (a->value[k].text == NULL || !is_hash(a->value[k].text))
                    bad_input(a->path, a->line, "`derived_from` lists the SHA-256 of files, each as 64 digits from 0 to f; see --derived-from");
        }
        array = add_values(b, &a->type, a->value, a->n, a->path, a->key);
        W(b, moxi_add_attr(b->w, type, no, a->key, strlen(a->key), array, a->scalar));
        free(a->value);
    }
    if (!have_writer) W(b, moxi_set_file_writer(b->w, "moxi-cli " CLI_VERSION));
    if (!have_time && b->written != NULL && parse_datetime(b->written, 1, &us)) W(b, moxi_set_file_written(b->w, us));
}
