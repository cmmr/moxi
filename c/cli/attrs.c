/*
 * attrs.c - attributes: their owners, keys, types and values; and the types of
 * the columns of the history.
 *
 * An attribute belongs to the file or to an object in it. The owner is
 * written as a path:
 *
 *   axis/AXIS          field/AXIS/FIELD        row-field/MATRIX/FIELD
 *   matrix/MATRIX      tree/AXIS/TREE          col-field/MATRIX/FIELD
 *   hierarchy/AXIS/HIERARCHY                   history-field/FIELD
 *
 * and is left out for the file. In a name, \/ stands for a slash, \= for an
 * equals sign and \\ for a backslash; in a key also \( and \[ for brackets.
 *
 * A key that the format registers for this kind of owner (spec U2) has a value
 * of the type listed there; a file with another is invalid (spec D13.1), so another
 * is refused here. Any other key is the user's own, and is text unless a type is
 * given. An attribute with [] after its type is a sequence of values, even when
 * there is only one.
 *
 * A table of attributes has the columns owner, key, type and value. A
 * sequence is written like a list, [a;b;c].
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

void read_owner(builder *b, const char **p, owner *o, int bare, const char *path, uint64_t line)
{
    const char *s = *p;
    size_t n = strspn(s, "abcdefghijklmnopqrstuvwxyz-");
    int i, k;
    memset(o, 0, sizeof *o);
    if (bare && *s == '\0') return;
    for (i = 0; i < N_OWNERS && (strlen(OWNERS[i].word) != n || memcmp(OWNERS[i].word, s, n) != 0); i++) {}
    if (i == N_OWNERS || (s[n] != '/' && !(bare && s[n] == '\0'))) {
        if (bare || (n > 0 && s[n] == '/'))
            bad_input(path, line, "'%s' is not an owner; use axis/NAME, matrix/NAME, field/AXIS/NAME, tree/AXIS/NAME, hierarchy/AXIS/NAME, "
                      "row-field/MATRIX/NAME, col-field/MATRIX/NAME or history-field/NAME", show(s));
        return;
    }
    o->kind = i;
    s += n;
    for (k = 0; k < OWNERS[i].n_names; k++) {
        strbuf name = {NULL, 0, 0};
        buf_put(&name, "", 0);
        if (*s == '/')
            for (s++; *s != '\0' && *s != '/' && (bare || *s != '='); s++) {
                if (*s == '\\' && s[1] != '\0') s++;
                buf_char(&name, *s);
            }
        if (name.n == 0) bad_input(path, line, "'%s' lacks a name; the owner is written as %s/%s", show(*p), OWNERS[i].word,
                                   OWNERS[i].n_names == 2 ? "NAME/NAME" : "NAME");
        o->name[k] = keep(b, name.p, name.n);
        free(name.p);
    }
    if (bare ? *s != '\0' : *s != '/') bad_input(path, line, "'%s' does not fit the form %s/%s%s", show(*p), OWNERS[i].word,
                                                 OWNERS[i].n_names == 2 ? "NAME/NAME" : OWNERS[i].n_names == 1 ? "NAME" : "", bare ? "" : "/...");
    *p = bare ? s : s + 1;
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
    } else if (b->attrs[i].is_old) {
        bad_input(path, line, "the file has the attribute '%s' already", show(key));
    } else if (line != IN_ARGS && b->attrs[i].line == IN_ARGS) {
        return;
    } else if ((line == IN_ARGS && b->attrs[i].line != IN_ARGS) || b->attrs[i].line == 0) { /* 0: what a BIOM table says */
        b->attrs[i].n = 0;
    } else if (scalar || line != IN_ARGS) {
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

void attr_text(builder *b, const char *option, const char *key, const char *value) { attr_axis_text(b, option, NULL, key, value); }

void attr_axis_text(builder *b, const char *option, const char *axis_name, const char *key, const char *value)
{
    owner o;
    cell c = given(value);
    memset(&o, 0, sizeof o);
    if (axis_name != NULL) o.kind = OWN_AXIS, o.name[0] = axis_name;
    add_attribute(b, &o, key, NULL, 1, &c, 1, option, IN_ARGS);
}

void attr_option(builder *b, const char *text)
{
    static const char path[] = "create: --attr";
    const char *s = text, *key;
    vtype type;
    int typed = 0, sequence = 0;
    cell c;
    owner o;
    strbuf name = {NULL, 0, 0};
    read_owner(b, &s, &o, 0, path, IN_ARGS);
    buf_put(&name, "", 0);
    for (; *s != '\0' && strchr("=([", *s) == NULL; s++) {
        if (*s == '\\' && s[1] != '\0') s++;
        buf_char(&name, *s);
    }
    if (*s == '\0') bad_input(path, IN_ARGS, "KEY=VALUE is needed, not '%s'", show(text));
    key = keep(b, name.p, name.n);
    free(name.p);
    if (s[0] == '[' && s[1] == ']') sequence = 1, s += 2;
    if (*s == '(') {
        char err[256];
        s++;
        if (!parse_type(s, &type, &s, err)) bad_input(path, IN_ARGS, "%s", err);
        if (type.kind == T_REASON) bad_input(path, IN_ARGS, "an attribute cannot be a reason");
        if (*s++ != ')') bad_input(path, IN_ARGS, "the type in '%s' is never closed with ')'", show(text));
        typed = 1;
    }
    if (*s != '=') bad_input(path, IN_ARGS, "KEY[](TYPE)=VALUE is needed, not '%s'", show(text));
    if (o.kind == OWN_FILE && (strcmp(key, "file_written") == 0 || strcmp(key, "default") == 0))
        bad_input(path, IN_ARGS, "use %s for the attribute '%s'", key[0] == 'd' ? "--default" : "--file-written", key);
    if (o.kind == OWN_FILE && strcmp(key, "file_writer") == 0) bad_input(path, IN_ARGS, "`file_writer` names this program and cannot be set");
    c = given(s + 1);
    if (typed && !is_text_type(&type)) c.quoted = 0;
    add_attribute(b, &o, key, typed ? &type : NULL, !sequence && !(typed && has_type(known_key(o.kind, key), "strings")), &c, 1, path, IN_ARGS);
}

void type_option(builder *b, const char *text)
{
    static const char path[] = "create: --type";
    const char *s = text;
    type_request *q;
    char err[256];
    size_t n;
    GROW(b->types, b->cap_types, b->n_types + 1);
    q = &b->types[b->n_types++];
    memset(q, 0, sizeof *q);
    n = strcspn(s, "/");
    if (n == 5 || n == 9 || n == 13) { /* field/, row-field/, col-field/, history-field/ */
        owner o;
        const char *p = s;
        if (strncmp(s, "field/", 6) == 0 || strncmp(s, "row-field/", 10) == 0 || strncmp(s, "col-field/", 10) == 0 ||
            strncmp(s, "history-field/", 14) == 0) {
            /* the path ends at the equals sign and not at a slash */
            strbuf whole_path = {NULL, 0, 0};
            for (n = 0; s[n] != '\0' && s[n] != '='; n++)
                if (s[n] == '\\' && s[n + 1] != '\0') n++;
            buf_put(&whole_path, s, n);
            p = whole_path.p;
            read_owner(b, &p, &o, 1, path, IN_ARGS);
            q->own = o;
            q->column = o.kind == OWN_HISTORY_FIELD ? o.name[0] : o.name[1];
            if (o.kind == OWN_HISTORY_FIELD) q->own.name[0] = "";
            free(whole_path.p);
            s += n;
        }
    }
    if (q->column == NULL) {
        n = strcspn(s, "=");
        q->column = keep(b, s, n);
        s += n;
    }
    if (*s != '=' || q->column[0] == '\0') bad_input(path, IN_ARGS, "COLUMN=TYPE is needed, not '%s'", show(text));
    if (!parse_type(s + 1, &q->type, NULL, err)) bad_input(path, IN_ARGS, "%s", err);
}

/* ---- tables of attributes ------------------------------------------------------ */

void read_attrs_table(builder *b, const char *path, int sep, int quotes)
{
    static const char *const names[] = {"owner", "key", "type", "value"};
    table t;
    size_t at[4], j, k;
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
        const char *part[4], *s, *key;
        size_t len, n = 1;
        int typed = 0, scalar = 1;
        vtype type;
        owner o;
        cell c, *values = &c;
        for (k = 0; k < 4; k++) part[k] = at[k] > 0 && at[k] <= t.n_cells ? CELL(&t, at[k] - 1) : "";
        if (!t.quoted[0] && CELL(&t, 0)[0] == '#') continue;
        s = part[0];
        read_owner(b, &s, &o, 1, path, t.line);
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
        if (a->is_old) continue;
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
                 (find_matrix(b, a->value[0].text, strlen(a->value[0].text)) == b->n_mats && ids_find(&b->old_mats, a->value[0].text) == CLI_NONE)))
                bad_input(a->path, a->line, "there is no matrix '%s'", a->value[0].text != NULL ? show(a->value[0].text) : "");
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
