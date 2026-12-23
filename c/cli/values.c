/*
 * values.c - the types of columns and attributes, and their values as text.
 *
 * Names of types:
 *   auto (or nothing)   the first of these that fits all values: bool,
 *                       integer, number, date, datetime, string
 *   string bool int8 int16 int32 int64 uint8 uint16 uint32 uint64
 *   float32 float64     stored as it says
 *   integer             the narrowest integer type that holds the values
 *   number              the same, or float64 when there are fractions
 *   date, datetime      YYYY-MM-DD, YYYY-MM-DDThh:mm:ssZ
 *   enum                text with levels, in order of first appearance
 *   enum(a;b;c)         text with these levels in this order
 *   ordered(a;b;c)      the same, and the levels are ranked
 *   ref(AXIS)           identifiers of an axis
 *   list(TYPE)          a list in every cell, as in [a;b;c]
 *   reason(FIELD)       says why values of another field are missing. An enum
 *                       type may follow: reason(age;enum(not_collected))
 * enum8, enum16, enum32, ordered8 and so on fix the width of the codes, and
 * ref32 and ref64 the width of the entry numbers. The words of QIIME 2,
 * categorical and numeric, mean string and number.
 *
 * Items of lists, levels and names in parentheses:
 *   - They are separated by semicolons. Blanks around them are dropped.
 *   - After a backslash, any character stands for itself.
 *   - In a list, an empty item and NA are missing, and "" is an empty text.
 *     \NA is the text NA.
 *   - The brackets of a list may be left out, except for the empty list, [],
 *     for lists of lists, and where an item begins with a bracket.
 *
 * SPDX-License-Identifier: MIT
 */
#include "build.h"

#include <stdlib.h>
#include <string.h>

/* ---- items --------------------------------------------------------------- */

static const char *skip_blanks(const char *s)
{
    while (*s == ' ') s++;
    return s;
}

/* Reads one item, up to a semicolon, the closing mark, or the end. Returns 1
 * when it is certainly text: it is "", or it has an escape. */
static int item_at(const char **p, char close, strbuf *out)
{
    const char *s = skip_blanks(*p);
    size_t kept = 0;
    int literal = 0;
    out->n = 0;
    buf_put(out, "", 0);
    if (s[0] == '"' && s[1] == '"') {
        const char *e = skip_blanks(s + 2);
        if (*e == '\0' || *e == ';' || *e == close) {
            *p = e;
            return 1;
        }
    }
    while (*s != '\0' && *s != ';' && *s != close) {
        int escaped = *s == '\\' && s[1] != '\0';
        if (escaped) s++, literal = 1;
        buf_char(out, *s);
        if (escaped || *s != ' ') kept = out->n;
        s++;
    }
    out->n = kept;
    out->p[kept] = '\0';
    *p = s;
    return literal;
}

void put_item(strbuf *b, const char *s, size_t n)
{
    size_t i;
    if (n == 0) buf_put(b, "\"\"", 2);
    if (n == 2 && memcmp(s, "NA", 2) == 0) buf_char(b, '\\');
    for (i = 0; i < n; i++) {
        if (strchr("\\;()[]\"", s[i]) != NULL || (s[i] == ' ' && (i == 0 || i + 1 == n))) buf_char(b, '\\');
        buf_char(b, s[i]);
    }
}

/* ---- names of types ------------------------------------------------------ */

static const struct {
    const char *name;
    int kind;
    uint8_t type;
    int ordered;
} WORDS[] = {
    {"auto", T_AUTO, 0, 0},
    {"string", T_PLAIN, MOXI_STRING, 0},
    {"text", T_PLAIN, MOXI_STRING, 0},
    {"categorical", T_PLAIN, MOXI_STRING, 0},
    {"bool", T_PLAIN, MOXI_BOOL, 0},
    {"int8", T_PLAIN, MOXI_INT8, 0},
    {"int16", T_PLAIN, MOXI_INT16, 0},
    {"int32", T_PLAIN, MOXI_INT32, 0},
    {"int64", T_PLAIN, MOXI_INT64, 0},
    {"uint8", T_PLAIN, MOXI_UINT8, 0},
    {"uint16", T_PLAIN, MOXI_UINT16, 0},
    {"uint32", T_PLAIN, MOXI_UINT32, 0},
    {"uint64", T_PLAIN, MOXI_UINT64, 0},
    {"float32", T_PLAIN, MOXI_FLOAT32, 0},
    {"float64", T_PLAIN, MOXI_FLOAT64, 0},
    {"integer", T_INTEGER, 0, 0},
    {"number", T_NUMBER, 0, 0},
    {"numeric", T_NUMBER, 0, 0},
    {"date", T_DATE, MOXI_INT32, 0},
    {"datetime", T_DATETIME, MOXI_INT64, 0},
    {"enum", T_ENUM, 0, 0},
    {"enum8", T_ENUM, MOXI_UINT8, 0},
    {"enum16", T_ENUM, MOXI_UINT16, 0},
    {"enum32", T_ENUM, MOXI_UINT32, 0},
    {"ordered", T_ENUM, 0, 1},
    {"ordered8", T_ENUM, MOXI_UINT8, 1},
    {"ordered16", T_ENUM, MOXI_UINT16, 1},
    {"ordered32", T_ENUM, MOXI_UINT32, 1},
    {"ref", T_REF, 0, 0},
    {"ref32", T_REF, MOXI_UINT32, 0},
    {"ref64", T_REF, MOXI_UINT64, 0},
    {"list", T_LIST, MOXI_LIST, 0},
    {"reason", T_REASON, 0, 0},
};
enum { N_WORDS = sizeof WORDS / sizeof WORDS[0], MAX_DEPTH = 63 };

static char *copy_text(const char *s, size_t n)
{
    char *p = (char *)cli_alloc(n + 1, 1);
    memcpy(p, s, n);
    return p;
}

static int type_at(const char **p, vtype *t, int depth, char err[256])
{
    const char *s = skip_blanks(*p);
    size_t n = strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-"), i;
    char word[16] = "";
    strbuf item = {NULL, 0, 0};
    int has_args;

    memset(t, 0, sizeof *t);
    if (n < sizeof word) memcpy(word, s, n);
    if (n == 0) strcpy(word, "auto");
    for (i = 0; i < N_WORDS && (n >= sizeof word || !same_nocase(word, WORDS[i].name)); i++) {}
    if (i == N_WORDS) {
        sprintf(err, "'%s' is not a type; use string, bool, integer, number, float32, date, datetime, enum, ref(AXIS), list(TYPE) ...",
                show_n(s, strcspn(s, "(;)")));
        return 0;
    }
    t->kind = WORDS[i].kind;
    t->type = WORDS[i].type;
    t->ordered = WORDS[i].ordered;
    s = skip_blanks(s + n);
    has_args = *s == '(' && n > 0;
    if (!has_args) {
        *p = s;
        if (t->kind == T_ENUM && t->ordered) {
            strcpy(err, "`ordered` needs its levels from low to high, as in ordered(low;high)");
            return 0;
        }
        if (t->kind == T_REF || t->kind == T_LIST || t->kind == T_REASON) {
            sprintf(err, "the type '%s' needs %s in parentheses", WORDS[i].name,
                    t->kind == T_REF ? "the name of an axis" : t->kind == T_LIST ? "the type of the items" : "the name of a field");
            return 0;
        }
        return 1;
    }
    s = skip_blanks(s + 1);
    switch (t->kind) {
    case T_ENUM: {
        idset seen;
        size_t cap = 0;
        memset(&seen, 0, sizeof seen);
        t->has_levels = 1;
        while (*s != ')') {
            size_t before = seen.n;
            item_at(&s, ')', &item);
            ids_add(&seen, item.p);
            if (seen.n == before) {
                sprintf(err, "the level '%s' is given twice", show(item.p));
                return 0;
            }
            GROW(t->levels, cap, t->n_levels + 1);
            t->levels[t->n_levels++] = copy_text(item.p, item.n);
            if (*s != ';') break;
            s++;
            if (*skip_blanks(s) == ')') {
                strcpy(err, "a level is empty; write \"\" for an empty text");
                return 0;
            }
        }
        ids_free(&seen);
        break;
    }
    case T_REF:
    case T_REASON:
        item_at(&s, ')', &item);
        t->name = copy_text(item.p, item.n);
        if (t->kind == T_REASON && *s == ';') {
            s++;
            t->child = (vtype *)cli_alloc(1, sizeof *t->child);
            if (!type_at(&s, t->child, depth + 1, err)) return 0;
            if (t->child->kind != T_ENUM) {
                strcpy(err, "the reasons for missing values must be an enum");
                return 0;
            }
        }
        break;
    case T_LIST:
        if (depth >= MAX_DEPTH) {
            strcpy(err, "the lists are nested too deeply");
            return 0;
        }
        t->child = (vtype *)cli_alloc(1, sizeof *t->child);
        if (!type_at(&s, t->child, depth + 1, err)) return 0;
        if (t->child->kind == T_REASON) {
            strcpy(err, "a list cannot hold reasons");
            return 0;
        }
        break;
    default: sprintf(err, "the type '%s' takes nothing in parentheses", WORDS[i].name); return 0;
    }
    free(item.p);
    if (*s != ')') {
        sprintf(err, "the parenthesis after '%s' is never closed", WORDS[i].name);
        return 0;
    }
    *p = skip_blanks(s + 1);
    return 1;
}

int parse_type(const char *text, vtype *out, const char **end, char err[256])
{
    const char *p = text;
    if (!type_at(&p, out, 0, err)) return 0;
    if (end != NULL) {
        *end = p;
    } else if (*p != '\0') {
        sprintf(err, "'%s' follows the type", show(p));
        return 0;
    }
    return 1;
}

int is_text_type(const vtype *t)
{
    return (t->kind == T_PLAIN && t->type == MOXI_STRING) || t->kind == T_ENUM || t->kind == T_REF || t->kind == T_REASON;
}

/* ---- text to arrays ------------------------------------------------------- */

/* 007 is an identifier, 0.7 is a number. */
static int leading_zero(const char *s)
{
    if (*s == '+' || *s == '-') s++;
    return s[0] == '0' && s[1] >= '0' && s[1] <= '9';
}

/* The type that fits all of the cells. */
static vtype guess_type(const cell *c, size_t n_cells)
{
    int is_bool = 1, is_int = 1, is_num = 1, is_date = 1, is_time = 1;
    size_t i, n = 0, n_plain = 0;
    int32_t d;
    int64_t v;
    vtype t;
    memset(&t, 0, sizeof t);
    t.kind = T_PLAIN;
    t.type = MOXI_STRING;
    for (i = 0; i < n_cells; i++) {
        const char *s = c[i].text;
        int kind;
        if (s == NULL || is_na(s)) continue;
        n++;
        kind = parse_number(s, NULL);
        if (kind == NUM_INT || kind == NUM_REAL) n_plain++;
        if (kind == NUM_NOT || kind == NUM_RANGE || leading_zero(s)) is_num = 0;
        /* An integer beyond int64 is more likely an identifier than a number. */
        if (kind == NUM_INT && !parse_int64(s, &v)) is_num = 0;
        if (kind != NUM_INT) is_int = 0;
        if (is_bool && !is_true(s) && !is_false(s)) is_bool = 0;
        if (is_date && !parse_date(s, 0, &d)) is_date = 0;
        if (is_time && !parse_datetime(s, 0, &v)) is_time = 0;
        if (!is_bool && !is_num && !is_date && !is_time) break;
    }
    if (n == 0) return t;
    if (is_bool) t.type = MOXI_BOOL;
    else if (is_num && n_plain > 0) t.kind = is_int ? T_INTEGER : T_NUMBER;
    else if (is_date) t.kind = T_DATE;
    else if (is_time) t.kind = T_DATETIME;
    return t;
}

typedef struct place {
    const char *path, *name;
} place;

/* The cell as text, or NULL when it is missing. Quotes make "" and "NA"
 * ordinary values where text is expected. */
static const char *present(const cell *c, int is_text)
{
    if (c->text == NULL || (is_na(c->text) && !(is_text && c->quoted))) return NULL;
    return c->text;
}

/* A whole number, also when it is written as 3.0 or 1e3. */
static whole need_whole(const cell *c, const place *at)
{
    whole w = {0, 0};
    double v;
    int kind;
    if (parse_whole(c->text, &w)) return w;
    kind = parse_number(c->text, &v);
    if (kind == NUM_INT) bad_input(at->path, c->line, "%s is too large an integer (column '%s')", show(c->text), show(at->name));
    if (kind != NUM_REAL || !double_whole(v, &w))
        bad_input(at->path, c->line, "'%s' is not an integer (column '%s')", show(c->text), show(at->name));
    return w;
}

static double need_number(const cell *c, const place *at)
{
    double v = 0;
    int kind = parse_number(c->text, &v);
    if (kind == NUM_NOT) bad_input(at->path, c->line, "'%s' is not a number (column '%s')", show(c->text), show(at->name));
    if (kind == NUM_RANGE) bad_input(at->path, c->line, "%s is too large a number (column '%s')", show(c->text), show(at->name));
    return v;
}

/* The text of a list inside of a list, with its brackets and escapes. */
static size_t nested_length(const char *s)
{
    size_t i = 0, depth = 0;
    for (; s[i] != '\0'; i++) {
        if (s[i] == '\\' && s[i + 1] != '\0') i++;
        else if (s[i] == '[') depth++;
        else if (s[i] == ']' && depth-- == 0) break;
        else if (s[i] == ';' && depth == 0) break;
    }
    return i;
}

void split_list(const cell *in, int of_lists, const char *path, const char *name, cell **out, size_t *n)
{
    const char *s = skip_blanks(in->text);
    char close = '\0';
    size_t cap = 0;
    strbuf item = {NULL, 0, 0};
    *out = NULL;
    *n = 0;
    if (*s == '[') {
        close = ']';
        s = skip_blanks(s + 1);
    }
    while (*s != close || close == '\0') {
        cell *c;
        GROW(*out, cap, *n + 1);
        c = &(*out)[(*n)++];
        c->line = in->line;
        s = skip_blanks(s);
        if (of_lists) {
            size_t len = nested_length(s), used = len;
            while (used > 0 && s[used - 1] == ' ') used--;
            c->text = copy_text(s, used);
            c->quoted = 0;
            s += len;
        } else {
            c->quoted = item_at(&s, close, &item);
            c->text = copy_text(item.p, item.n);
        }
        if (*s != ';') break;
        s++;
        if (close != '\0' && *skip_blanks(s) == close) { /* a last, empty item */
            GROW(*out, cap, *n + 1);
            memset(&(*out)[*n], 0, sizeof **out);
            (*out)[(*n)++].line = in->line;
            s = skip_blanks(s);
        }
    }
    free(item.p);
    if (close != '\0') {
        if (*s != close) bad_input(path, in->line, "the list '%s' is never closed with ']' (column '%s')", show(in->text), show(name));
        s = skip_blanks(s + 1);
    }
    if (*s != '\0') bad_input(path, in->line, "text follows the list '%s' (column '%s')", show(in->text), show(name));
}

static uint32_t add_plain(builder *b, uint8_t type, uint8_t logical, const void *data, const uint8_t *ok, size_t n, uint32_t child,
                          uint32_t param, int ordered)
{
    moxi_array_spec s;
    uint32_t a;
    memset(&s, 0, sizeof s);
    s.type = type;
    s.logical = logical;
    s.flags = ordered ? MOXI_ARRAY_ORDERED : 0;
    s.child_array = child;
    s.logical_param = param;
    s.length = n;
    s.validity = ok;
    s.data = data;
    W(b, moxi_add_array(b->w, &s, &a));
    return a;
}

static uint32_t add_lists(builder *b, const vtype *t, const cell *c, size_t n, const place *at)
{
    uint64_t *off = (uint64_t *)cli_alloc(n + 1, sizeof *off);
    uint8_t *ok = bitmap_new(n);
    cell *all = NULL;
    size_t n_all = 0, cap = 0, i, k, m;
    uint32_t child, a;
    for (i = 0; i < n; i++) {
        off[i] = n_all;
        if (present(&c[i], 0) != NULL) {
            cell *part;
            SET_BIT(ok, i);
            split_list(&c[i], t->child->kind == T_LIST, at->path, at->name, &part, &m);
            GROW(all, cap, n_all + m);
            for (k = 0; k < m; k++) all[n_all++] = part[k];
            free(part);
        }
    }
    off[n] = n_all;
    child = add_values(b, t->child, all, n_all, at->path, at->name);
    a = add_plain(b, MOXI_LIST, MOXI_L_NONE, off, ok, n, child, 0, 0);
    for (k = 0; k < n_all; k++) free((char *)all[k].text);
    free(all);
    free(off);
    free(ok);
    return a;
}

/* Codes into the levels of an enum, or entry numbers of an axis. */
static uint32_t add_codes(builder *b, const vtype *t, const cell *c, size_t n, const place *at)
{
    idset own;
    const idset *set = &own;
    uint64_t *code = (uint64_t *)cli_alloc(n, sizeof *code), limit;
    void *data;
    uint8_t *ok = bitmap_new(n), type = t->type;
    uint32_t child = MOXI_NONE, a;
    size_t i, axis_no = 0;
    whole w = {0, 0};

    memset(&own, 0, sizeof own);
    if (t->kind == T_REF) {
        axis_no = find_axis(b, t->name, strlen(t->name));
        if (axis_no == b->n_axes)
            bad_input(at->path, n > 0 ? c[0].line : 0, "the type ref(%s) names an axis that does not exist (column '%s')", show(t->name),
                      show(at->name));
        set = &b->axes[axis_no].ids;
    }
    for (i = 0; i < t->n_levels; i++) ids_add(&own, t->levels[i]);
    for (i = 0; i < n; i++) {
        const char *s = present(&c[i], 1);
        uint32_t k;
        if (s == NULL) continue;
        SET_BIT(ok, i);
        k = t->kind == T_ENUM && !t->has_levels ? ids_add(&own, s) : ids_find(set, s);
        if (k == CLI_NONE && t->kind == T_REF)
            bad_input(at->path, c[i].line, "'%s' is not on the axis '%s' (column '%s')", show(s), show(t->name), show(at->name));
        if (k == CLI_NONE)
            bad_input(at->path, c[i].line, "'%s' is not one of the %lu levels of the column '%s'; levels are separated by semicolons", show(s),
                      (unsigned long)t->n_levels, show(at->name));
        code[i] = k;
    }
    if (type == 0)
        type = t->kind == T_REF ? MOXI_UINT32 : own.n <= 256 ? MOXI_UINT8 : own.n <= 65536 ? MOXI_UINT16 : MOXI_UINT32;
    limit = type == MOXI_UINT8 ? UINT8_MAX : type == MOXI_UINT16 ? UINT16_MAX : UINT32_MAX;
    data = cli_alloc(n, elem_size(type));
    for (i = 0; i < n; i++) {
        w.mag = code[i];
        if (w.mag > limit)
            bad_input(at->path, c[i].line, "the column '%s' has too many levels for codes of %u bits", show(at->name), 8u * (unsigned)elem_size(type));
        put_int(data, type, i, w);
    }
    if (t->kind == T_ENUM) W(b, moxi_add_strings(b->w, own.id, NULL, own.n, &child));
    a = add_plain(b, type, t->kind == T_ENUM ? MOXI_L_ENUM : MOXI_L_REF, data, ok, n, child, (uint32_t)axis_no, t->ordered);
    ids_free(&own);
    free(code);
    free(data);
    free(ok);
    return a;
}

static uint32_t add_texts(builder *b, const cell *c, size_t n)
{
    const char **v = (const char **)cli_alloc(n, sizeof *v);
    uint32_t a;
    size_t i;
    for (i = 0; i < n; i++) v[i] = present(&c[i], 1);
    W(b, moxi_add_strings(b->w, v, NULL, n, &a));
    free(v);
    return a;
}

/* Integers of the narrowest type, or of the given one. */
static uint32_t add_wholes(builder *b, uint8_t type, const cell *c, size_t n, const place *at)
{
    whole *w = (whole *)cli_alloc(n, sizeof *w);
    uint8_t *ok = bitmap_new(n);
    uint64_t low = 0, high = 0;
    size_t i;
    void *data;
    uint32_t a;
    for (i = 0; i < n; i++) {
        if (present(&c[i], 0) == NULL) continue;
        SET_BIT(ok, i);
        w[i] = need_whole(&c[i], at);
        if (w[i].neg && w[i].mag > low) low = w[i].mag;
        if (!w[i].neg && w[i].mag > high) high = w[i].mag;
    }
    if (type == 0 && (type = narrowest_int(low, high)) == 0)
        bad_input(at->path, 0, "no integer type holds both the lowest and the highest value of the column '%s'; use float64", show(at->name));
    data = cli_alloc(n, elem_size(type));
    for (i = 0; i < n; i++)
        if (!put_int(data, type, i, w[i]))
            bad_input(at->path, c[i].line, "%s does not fit the type %s (column '%s')", show(c[i].text), type_name(type), show(at->name));
    a = add_plain(b, type, MOXI_L_NONE, data, ok, n, MOXI_NONE, 0, 0);
    free(w);
    free(ok);
    free(data);
    return a;
}

/* Floats of the given type; type 0 is float64, or an integer type when all
 * values are whole. */
static uint32_t add_reals(builder *b, uint8_t type, const cell *c, size_t n, const place *at)
{
    double *v = (double *)cli_alloc(n, sizeof *v);
    uint8_t *ok = bitmap_new(n);
    size_t i;
    uint32_t a;
    for (i = 0; i < n; i++) {
        if (present(&c[i], 0) == NULL) continue;
        SET_BIT(ok, i);
        v[i] = need_number(&c[i], at);
    }
    if (type == 0) {
        W(b, moxi_add_doubles(b->w, v, n, ok, 0, &a, NULL));
    } else if (type == MOXI_FLOAT64) {
        a = add_plain(b, type, MOXI_L_NONE, v, ok, n, MOXI_NONE, 0, 0);
    } else {
        float *f = (float *)cli_alloc(n, sizeof *f);
        for (i = 0; i < n; i++) {
            if (!to_float32(v[i], &f[i]))
                bad_input(at->path, c[i].line, "%s does not fit the type float32 (column '%s')", show(c[i].text), show(at->name));
        }
        a = add_plain(b, type, MOXI_L_NONE, f, ok, n, MOXI_NONE, 0, 0);
        free(f);
    }
    free(v);
    free(ok);
    return a;
}

static uint32_t add_bools(builder *b, const cell *c, size_t n, const place *at)
{
    uint8_t *ok = bitmap_new(n), *bits = bitmap_new(n);
    size_t i;
    uint32_t a;
    for (i = 0; i < n; i++) {
        const char *s = present(&c[i], 0);
        if (s == NULL) continue;
        SET_BIT(ok, i);
        if (is_true(s) || strcmp(s, "1") == 0) SET_BIT(bits, i);
        else if (!is_false(s) && strcmp(s, "0") != 0)
            bad_input(at->path, c[i].line, "'%s' is neither true nor false (column '%s')", show(s), show(at->name));
    }
    a = add_plain(b, MOXI_BOOL, MOXI_L_NONE, bits, ok, n, MOXI_NONE, 0, 0);
    free(ok);
    free(bits);
    return a;
}

static uint32_t add_times(builder *b, int kind, const cell *c, size_t n, const place *at)
{
    uint8_t *ok = bitmap_new(n);
    int32_t *days = (int32_t *)cli_alloc(n, sizeof *days);
    int64_t *us = (int64_t *)cli_alloc(n, sizeof *us);
    size_t i;
    uint32_t a;
    for (i = 0; i < n; i++) {
        const char *s = present(&c[i], 0);
        if (s == NULL) continue;
        SET_BIT(ok, i);
        if (kind == T_DATE ? !parse_date(s, 1, &days[i]) : !parse_datetime(s, 1, &us[i]))
            bad_input(at->path, c[i].line, "'%s' is not a %s; use %s (column '%s')", show(s), kind == T_DATE ? "date" : "time",
                      kind == T_DATE ? "YYYY-MM-DD" : "YYYY-MM-DDThh:mm:ssZ", show(at->name));
    }
    if (kind == T_DATE) a = add_plain(b, MOXI_INT32, MOXI_L_DATE, days, ok, n, MOXI_NONE, 0, 0);
    else a = add_plain(b, MOXI_INT64, MOXI_L_DATETIME, us, ok, n, MOXI_NONE, 0, 0);
    free(ok);
    free(days);
    free(us);
    return a;
}

uint32_t add_values(builder *b, const vtype *t, const cell *c, size_t n, const char *path, const char *name)
{
    place at;
    vtype guessed;
    uint64_t low = 0, high = 0;
    int any = 0;
    size_t i;
    at.path = path;
    at.name = name;
    if (t->kind == T_AUTO) {
        guessed = guess_type(c, n);
        t = &guessed;
    }
    switch (t->kind) {
    case T_INTEGER: return add_wholes(b, 0, c, n, &at);
    case T_NUMBER:
        /* integers that a double would round are kept as integers */
        for (i = 0; i < n; i++) {
            const char *s = present(&c[i], 0);
            whole w;
            if (s == NULL) continue;
            if (!parse_whole(s, &w)) return add_reals(b, 0, c, n, &at);
            any = 1;
            if (w.neg && w.mag > low) low = w.mag;
            if (!w.neg && w.mag > high) high = w.mag;
        }
        return any && narrowest_int(low, high) != 0 ? add_wholes(b, 0, c, n, &at) : add_reals(b, 0, c, n, &at);
    case T_ENUM:
    case T_REF: return add_codes(b, t, c, n, &at);
    case T_REASON:
        if (t->child != NULL) return add_codes(b, t->child, c, n, &at);
        memset(&guessed, 0, sizeof guessed);
        guessed.kind = T_ENUM;
        return add_codes(b, &guessed, c, n, &at);
    case T_LIST: return add_lists(b, t, c, n, &at);
    case T_DATE:
    case T_DATETIME: return add_times(b, t->kind, c, n, &at);
    default: break;
    }
    if (t->type == MOXI_STRING) return add_texts(b, c, n);
    if (t->type == MOXI_BOOL) return add_bools(b, c, n, &at);
    if (t->type == MOXI_FLOAT32 || t->type == MOXI_FLOAT64) return add_reals(b, t->type, c, n, &at);
    return add_wholes(b, t->type, c, n, &at);
}

/* ---- arrays to text ------------------------------------------------------- */

void values_open(moxi_file *m, uint32_t array_no, values *v)
{
    uint32_t sub = MOXI_NONE;
    memset(v, 0, sizeof *v);
    read_array(m, array_no, &v->a);
    if (v->a.logical == MOXI_L_ENUM || v->a.type == MOXI_LIST) sub = v->a.child_array;
    if (v->a.logical == MOXI_L_REF) {
        moxi_axis x;
        moxi_get_axis(m, v->a.logical_param, &x);
        sub = x.ids_array;
    }
    if (sub == MOXI_NONE) return;
    v->sub = (values *)cli_alloc(1, sizeof *v->sub);
    values_open(m, sub, v->sub);
}

void values_close(moxi_file *m, values *v)
{
    if (v->sub != NULL) values_close(m, v->sub);
    free(v->sub);
    moxi_free_array(m, &v->a);
    v->sub = NULL;
}

int values_are_text(const values *v) { return v->a.type == MOXI_STRING || v->a.logical == MOXI_L_ENUM || v->a.logical == MOXI_L_REF; }

moxi_str values_str(const values *v, uint64_t i)
{
    moxi_str s = {NULL, 0};
    if (!MOXI_IS_VALID(&v->a, i)) return s;
    if (v->a.type != MOXI_STRING) return values_str(v->sub, get_int(v->a.data, v->a.type, (size_t)i).mag);
    if (moxi_array_string(&v->a, i, &s) != MOXI_OK) die("a text value is too long");
    return s;
}

int put_value(strbuf *b, const values *v, uint64_t i)
{
    const moxi_array *a = &v->a;
    char num[NUMBER_TEXT];
    if (!MOXI_IS_VALID(a, i)) return 0;
    if (a->type == MOXI_LIST) {
        const uint64_t *off = (const uint64_t *)a->data;
        uint64_t k;
        buf_char(b, '[');
        for (k = off[i]; k < off[i + 1]; k++) {
            if (k > off[i]) buf_char(b, ';');
            if (!MOXI_IS_VALID(&v->sub->a, k)) {
                buf_put(b, "NA", 2);
            } else if (values_are_text(v->sub)) {
                moxi_str s = values_str(v->sub, k);
                put_item(b, s.ptr, s.len);
            } else {
                put_value(b, v->sub, k);
            }
        }
        buf_char(b, ']');
        return 1;
    }
    if (values_are_text(v)) {
        moxi_str s = values_str(v, i);
        buf_put(b, s.ptr, s.len);
        return 1;
    }
    if (a->type == MOXI_BOOL) strcpy(num, MOXI_BIT((const uint8_t *)a->data, i) ? "true" : "false");
    else if (a->type == MOXI_FLOAT64) format_number(num, ((const double *)a->data)[i]);
    else if (a->type == MOXI_FLOAT32) format_float32(num, ((const float *)a->data)[i]);
    else if (a->logical == MOXI_L_DATE) format_date(num, ((const int32_t *)a->data)[i]);
    else if (a->logical == MOXI_L_DATETIME) format_datetime(num, ((const int64_t *)a->data)[i]);
    else format_whole(num, get_int(a->data, a->type, (size_t)i));
    buf_put(b, num, strlen(num));
    return 1;
}

void put_type(strbuf *b, moxi_file *m, uint32_t array_no)
{
    moxi_array_info a;
    char word[24];
    moxi_get_array(m, array_no, &a);
    if (a.logical == MOXI_L_ENUM) {
        values levels;
        uint64_t i;
        uint8_t usual;
        values_open(m, a.child_array, &levels);
        usual = levels.a.length <= 256 ? MOXI_UINT8 : levels.a.length <= 65536 ? MOXI_UINT16 : MOXI_UINT32;
        sprintf(word, (a.flags & MOXI_ARRAY_ORDERED) != 0 ? "ordered" : "enum");
        if (a.type != usual) sprintf(word + strlen(word), "%u", 8u * (unsigned)elem_size(a.type));
        buf_put(b, word, strlen(word));
        for (i = 0; i < levels.a.length; i++) {
            moxi_str s = values_str(&levels, i);
            buf_char(b, i == 0 ? '(' : ';');
            put_item(b, s.ptr, s.len);
        }
        buf_put(b, "()", levels.a.length == 0 ? 2 : 0);
        buf_put(b, ")", levels.a.length == 0 ? 0 : 1);
        values_close(m, &levels);
    } else if (a.logical == MOXI_L_REF) {
        moxi_axis x;
        moxi_get_axis(m, a.logical_param, &x);
        buf_put(b, a.type == MOXI_UINT32 ? "ref(" : "ref64(", a.type == MOXI_UINT32 ? 4 : 6);
        put_item(b, x.name.ptr, x.name.len);
        buf_char(b, ')');
    } else if (a.type == MOXI_LIST) {
        buf_put(b, "list(", 5);
        put_type(b, m, a.child_array);
        buf_char(b, ')');
    } else {
        const char *s = a.logical == MOXI_L_DATE ? "date" : a.logical == MOXI_L_DATETIME ? "datetime" : type_name(a.type);
        buf_put(b, s, strlen(s));
    }
}
