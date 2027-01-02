/*
 * attrs.c - attributes: their owners, keys, types and values; and the types of
 * the columns of the history.
 *
 * An attribute belongs to the file or to an object in it. The actions of `create` and `add`
 * name the object with options (find_target). The table of attributes of a folder (folder.c) has the
 * columns kind, object and field for it (read_owner), and then key, type and value.
 *
 * A key that the format registers for this kind of owner (spec U2) has a value
 * of the type listed there; a file with another is invalid (spec D13.1), so another
 * is refused here. Any other key is the user's own, and is text unless a type is
 * given.
 *
 * In such a table, a type with [] after it is a sequence of values, even when there is only one, and is
 * written like a list, [a;b;c].
 *
 * SPDX-License-Identifier: MIT
 */
#include "build.h"

#include <stdlib.h>
#include <string.h>

/* ---- owners ----------------------------------------------------------------- */

/* An owner in words, and how many names it has; see OWN_FILE and its like. */
static const char *const OWNER_WORDS[] = {"the file", "an axis", "a field", "a matrix", "a tree", "a hierarchy", "a field", "a field", "a field"};
static const int N_NAMES[] = {0, 1, 2, 1, 2, 2, 2, 2, 1};

/* The words of a table of attributes for what has one. With a field, the attribute is that field's. The same
 * words stand in the list of a folder (folder.c). */
enum { K_FILE, K_AXIS, K_MATRIX, K_ROWS, K_COLS, K_TREE, K_HIERARCHY, K_HISTORY, N_KINDS };
static const char *const KINDS[N_KINDS] = {"file", "axis", "matrix", "attached_rows", "attached_cols", "tree", "hierarchy", "history"};

/* Reads the columns kind, object and field; what is missing is empty. Returns 0 when this program has made no
 * such thing, and when it is not in the file that is added to. */
static int read_owner(builder *b, const char *kind, const char *object, const char *field, owner *o, const char *path, uint64_t line)
{
    int k;
    memset(o, 0, sizeof *o);
    for (k = 0; k < N_KINDS && strcmp(kind, KINDS[k]) != 0; k++) {}
    if (k == N_KINDS && *kind == '\0') k = K_FILE;
    if (k == N_KINDS) die_at(path, line, "the column 'kind' has one of file, axis, matrix, attached_rows, attached_cols, tree, hierarchy and history, and not '%s'", show(kind));
    if (*object == '\0' ? k != K_FILE && k != K_HISTORY : k == K_FILE || k == K_HISTORY) die_at(path, line, "an attribute of %s %s a name in the column 'object'", KINDS[k], *object == '\0' ? "needs" : "has not");
    if (*field == '\0' ? k == K_ROWS || k == K_COLS || k == K_HISTORY : k == K_FILE || k == K_MATRIX || k == K_TREE || k == K_HIERARCHY)
        die_at(path, line, "an attribute of %s %s a name in the column 'field'", KINDS[k], *field == '\0' ? "needs" : "has not");
    switch (k) {
    case K_FILE: return 1;
    case K_HISTORY:
        o->kind = OWN_HISTORY_FIELD;
        o->name[0] = KEEP(b, field);
        return has_field(&b->history, field);
    case K_ROWS:
    case K_COLS: {
        const size_t no = find_matrix(b, object, strlen(object));
        const uint32_t old = ids_find(&b->old_mats, object);
        const fieldset *of = old != CLI_NONE ? &b->old_mat[old].fields[k == K_COLS] : no < b->n_mats ? &b->mats[no].side[k == K_COLS].fields : NULL;
        o->kind = k == K_ROWS ? OWN_ROW_FIELD : OWN_COL_FIELD;
        o->name[0] = KEEP(b, object);
        o->name[1] = of != NULL ? folder_field(b, of, KEEP(b, field)) : KEEP(b, field);
        return of != NULL && has_field(of, o->name[1]);
    }
    default: {
        static const int want[N_KINDS] = {0, OWN_AXIS, OWN_MATRIX, 0, 0, OWN_TREE, OWN_HIERARCHY, 0};
        size_t no;
        if (!find_object(b, object, o) || o->kind != want[k]) {
            o->kind = want[k];
            o->name[0] = o->name[1] = KEEP(b, object);
            return 0;
        }
        if (*field == '\0') return 1;
        no = find_axis(b, object, strlen(object));
        o->kind = OWN_FIELD;
        o->name[1] = folder_field(b, &b->axes[no].fields, KEEP(b, field));
        return has_field(&b->axes[no].fields, o->name[1]);
    }
    }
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

static void put_word(strbuf *b, const char *s) { buf_put(b, s, strlen(s)); }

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
    for (k = 0; k < N_NAMES[a->kind]; k++)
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
    if (k != NULL && !fits_key(k, type, scalar)) bad_input(path, line, "the attribute '%s' of %s must be %s", show(key), OWNER_WORDS[o->kind], in_words(k));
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

void read_attrs_table(builder *b, const char *path, int part)
{
    enum { KIND, OBJECT, FIELD, KEY, TYPE, VALUE, N_COLUMNS };
    static const char *const names[N_COLUMNS] = {"kind", "object", "field", "key", "type", "value"};
    table t;
    size_t at[N_COLUMNS], j, k, n_left = 0;
    table_open(&t, path, '\t', 1);
    table_distinct(&t);
    path = KEEP(b, t.path);
    memset(at, 0, sizeof at);
    for (j = 0; j <= t.n_names; j++) {
        const char *name = j == 0 ? t.label : t.names[j - 1];
        for (k = 0; k < N_COLUMNS && strcmp(name, names[k]) != 0; k++) {}
        if (k == N_COLUMNS) die_at(path, 1, "a table of attributes has the columns kind, object, field, key, type and value, and not '%s'", show(name));
        at[k] = j + 1;
    }
    if (at[KEY] == 0 || at[VALUE] == 0) die_at(path, 1, "a table of attributes needs the columns key and value");
    while (table_next(&t)) {
        const char *cells[N_COLUMNS], *key;
        size_t len, n = 1;
        int typed = 0, scalar = 1, found;
        vtype type;
        owner o;
        cell c, *values = &c;
        for (k = 0; k < N_COLUMNS; k++) {
            const int there = at[k] > 0 && at[k] <= t.n_cells;
            cells[k] = there ? CELL(&t, at[k] - 1) : "";
            if (k != VALUE && there && is_na(cells[k]) && !t.quoted[at[k] - 1]) cells[k] = "";
        }
        if (!t.quoted[0] && CELL(&t, 0)[0] == '#') continue;
        found = read_owner(b, cells[KIND], cells[OBJECT], cells[FIELD], &o, path, t.line);
        key = cells[KEY];
        if (!b->reencode && o.kind == OWN_FILE && is_file_key(key)) continue; /* this is about the file that the folder is from */
        if (!found) {
            if (part) continue; /* it is not in the folder */
            die_at(path, t.line, "nothing here is the %s `%s`%s%s", show(cells[KIND]), show(cells[OBJECT]), *cells[FIELD] != '\0' ? " with the field " : "", show(cells[FIELD]));
        }
        len = strlen(cells[TYPE]);
        if (len > 0) {
            char err[256];
            char *text = keep(b, cells[TYPE], len);
            if (len >= 2 && strcmp(text + len - 2, "[]") == 0) {
                scalar = 0;
                text[len - 2] = '\0';
            }
            if (!parse_type(text, &type, NULL, err)) die_at(path, t.line, "%s", err);
            if (type.kind == T_REASON) die_at(path, t.line, "an attribute cannot be a reason");
            if (part && ((type.kind == T_REF && find_axis(b, type.name, strlen(type.name)) == b->n_axes) ||
                         (type.kind == T_LIST && type.child->kind == T_REF && find_axis(b, type.child->name, strlen(type.child->name)) == b->n_axes)))
                continue;
            typed = 1;
        } else if (has_type(known_key(o.kind, key), "strings")) {
            scalar = 0;
        }
        if (b->adding && owner_is_old(b, &o)) { /* what the file has is not for the folder to change */
            n_left++;
            continue;
        }
        c.text = at[VALUE] <= t.n_cells ? cells[VALUE] : NULL;
        c.line = t.line;
        c.quoted = at[VALUE] <= t.n_cells && t.quoted[at[VALUE] - 1];
        if (part && o.kind == OWN_FILE && strcmp(key, "default") == 0 && c.text != NULL && !has_matrix(b, c.text)) continue;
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

static void take_name(strbuf *to, moxi_str s)
{
    to->n = 0;
    buf_put(to, s.ptr, s.len);
}

static void describe_owner(moxi_file *m, uint8_t type, uint32_t no, attr_text_row *r)
{
    moxi_axis x;
    moxi_matrix mat;
    moxi_field f;
    moxi_tree t;
    moxi_hierarchy h;
    int k = K_FILE;
    r->object.n = r->field.n = 0;
    if (type == MOXI_OWNER_FIELD) {
        moxi_get_field(m, no, &f);
        take_name(&r->field, f.name);
        type = f.owner_type;
        no = f.owner;
    }
    switch (type) {
    case MOXI_OWNER_AXIS:
        moxi_get_axis(m, no, &x);
        take_name(&r->object, x.name);
        k = K_AXIS;
        break;
    case MOXI_OWNER_MATRIX:
    case MOXI_OWNER_MATRIX_ROWS:
    case MOXI_OWNER_MATRIX_COLS:
        moxi_get_matrix(m, no, &mat);
        take_name(&r->object, mat.name);
        k = type == MOXI_OWNER_MATRIX ? K_MATRIX : type == MOXI_OWNER_MATRIX_ROWS ? K_ROWS : K_COLS;
        break;
    case MOXI_OWNER_TREE:
        moxi_get_tree(m, no, &t);
        take_name(&r->object, t.name);
        k = K_TREE;
        break;
    case MOXI_OWNER_HIERARCHY:
        moxi_get_hierarchy(m, no, &h);
        take_name(&r->object, h.name);
        k = K_HIERARCHY;
        break;
    case MOXI_OWNER_HISTORY: k = K_HISTORY; break;
    default: break;
    }
    r->kind = KINDS[k];
}

void describe_attr(moxi_file *m, uint32_t attr_no, attr_text_row *r)
{
    moxi_attr t;
    values v;
    uint64_t k;
    moxi_get_attr(m, attr_no, &t);
    describe_owner(m, t.owner_type, t.owner, r);
    r->key = t.key;
    r->type.n = r->value.n = 0;
    put_type(&r->type, m, t.array);
    values_open(m, t.array, &v);
    buf_put(&r->value, "", 0);
    if ((t.flags & MOXI_ATTR_SCALAR) != 0) {
        r->is_missing = !put_value(&r->value, &v, 0);
    } else {
        r->is_missing = 0;
        put_word(&r->type, "[]");
        buf_char(&r->value, '[');
        for (k = 0; k < v.a.length; k++) {
            if (k > 0) buf_char(&r->value, ';');
            if (values_are_text(&v) && MOXI_IS_VALID(&v.a, k)) {
                moxi_str s = values_str(&v, k);
                put_item(&r->value, s.ptr, s.len);
            } else if (!put_value(&r->value, &v, k)) {
                put_word(&r->value, "NA");
            }
        }
        buf_char(&r->value, ']');
    }
    values_close(m, &v);
}

void attr_text_free(attr_text_row *r)
{
    free(r->object.p);
    free(r->field.p);
    free(r->type.p);
    free(r->value.p);
}

void write_attrs_table(moxi_file *m, FILE *out, int sep)
{
    moxi_info info;
    attr_text_row r;
    uint32_t i;
    memset(&r, 0, sizeof r);
    moxi_get_info(m, &info);
    fprintf(out, "kind%cobject%cfield%ckey%ctype%cvalue\n", sep, sep, sep, sep, sep);
    for (i = 0; i < info.n_attrs; i++) {
        describe_attr(m, i, &r);
        fprintf(out, "%s%c", r.kind, sep);
        if (r.object.n > 0) put_cell(out, r.object.p, r.object.n, sep, 0);
        else fputs("NA", out);
        putc(sep, out);
        if (r.field.n > 0) put_cell(out, r.field.p, r.field.n, sep, 0);
        else fputs("NA", out);
        putc(sep, out);
        put_cell(out, r.key.ptr, r.key.len, sep, 0);
        putc(sep, out);
        put_cell(out, r.type.p, r.type.n, sep, 0);
        putc(sep, out);
        if (r.is_missing) fputs("NA", out);
        else put_cell(out, r.value.p, r.value.n, sep, 0);
        putc('\n', out);
    }
    attr_text_free(&r);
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
