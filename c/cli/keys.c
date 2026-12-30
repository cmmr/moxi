/*
 * keys.c - what `create` does for the structural keys (specification, 15.1).
 *
 * subject_key, time_key, time_end_key and sample_key name a column of a table:
 *   - The column of the subject holds identifiers of an axis of subjects, and
 *     that of the sample identifiers of the samples. Such a column becomes a
 *     reference to that axis, unless --type has made it one already.
 *   - Without an axis of subjects one is made, of the identifiers alone, in
 *     order of first appearance: the samples come first, then the other tables.
 *   - The columns for a start and an end get one type, which fits both.
 * A folder that `moxi export --all` wrote has all of this in its types.
 *
 * SPDX-License-Identifier: MIT
 */
#include "build.h"

#include <stdlib.h>
#include <string.h>

/* The value of a key, or NULL: of the file, or for an axis. With `only_new`, not when the
 * file that is added to has it. */
static const char *find_key(const builder *b, const char *axis_name, const char *key, int only_new)
{
    size_t i;
    for (i = 0; i < b->n_attrs; i++) {
        const attribute *a = &b->attrs[i];
        if (strcmp(a->key, key) != 0 || !a->scalar || a->n != 1) continue;
        if (axis_name == NULL ? a->own.kind != OWN_FILE : a->own.kind != OWN_AXIS || strcmp(a->own.name[0], axis_name) != 0) continue;
        return only_new && a->is_old ? NULL : a->value[0].text;
    }
    return NULL;
}

static const char *key_of(const builder *b, const char *axis_name, const char *key) { return find_key(b, axis_name, key, 0); }

int names_owner(const builder *b, size_t axis_no, const char *column)
{
    static const char *const keys[2] = {"subject_key", "sample_key"};
    int k;
    for (k = 0; k < 2; k++) {
        const char *name = key_of(b, b->axes[axis_no].name, keys[k]);
        if (name == NULL) name = key_of(b, NULL, keys[k]);
        if (name != NULL && strcmp(name, column) == 0) return 1;
    }
    return 0;
}

static column *find_column(fieldset *f, const char *name)
{
    size_t i;
    for (i = 0; i < f->n; i++)
        if (f->cols[i].type.kind != T_REASON && strcmp(f->cols[i].name, name) == 0) return &f->cols[i];
    return NULL;
}

/* The column that a key names for an axis, or NULL. */
static column *key_column(builder *b, size_t axis_no, const char *key)
{
    axis *x = &b->axes[axis_no];
    const char *own = key_of(b, x->name, key), *name = own != NULL ? own : key_of(b, NULL, key);
    column *c = name != NULL ? find_column(&x->fields, name) : NULL;
    if (find_key(b, x->name, key, 1) != NULL && c == NULL && ids_find(&x->fields.names, own) == CLI_NONE)
        die("the `%s` of the axis '%s' is '%s', and no table of that axis has such a column", key, show(x->name), show(own));
    return c;
}

/* ---- subjects and samples ------------------------------------------------- */

/* The axis that a column of subjects refers to. *made is set when it is new. */
static size_t subject_axis(builder *b, size_t of, const char *name, int *made)
{
    size_t i, found = b->n_axes;
    for (i = 0; i < b->n_axes; i++) {
        if (b->axes[i].role != MOXI_ROLE_SUBJECT) continue;
        if (found < b->n_axes)
            die_usage("create", "there are several axes of subjects; say which the column means, as in --type field/%s/%s=ref(%s)",
                      show(b->axes[of].name), show(name), show(b->axes[found].name));
        found = i;
    }
    if (found < b->n_axes) return found;
    if (find_axis(b, "subject", 7) < b->n_axes)
        die_usage("create", "the axis for the subjects cannot be called `subject`, which is another one; declare it with --axis NAME:subject");
    *made = 1;
    return add_axis(b, "subject", MOXI_ROLE_SUBJECT);
}

static void refer(builder *b, size_t axis_no, int to_samples, int *made)
{
    const char *key = to_samples ? "sample_key" : "subject_key";
    column *c = key_column(b, axis_no, key);
    size_t to, r;
    if (c == NULL || c->type.kind == T_REF) return;
    if (c->declared) die("%s: the column '%s' is the `%s`, so its type must be ref(AXIS)", c->path, show(c->name), key);
    to = to_samples ? 0 : subject_axis(b, axis_no, c->name, made);
    c = key_column(b, axis_no, key); /* the axes may have moved */
    for (r = 0; r < c->n && *made && !to_samples; r++) {
        const char *s = c->cells[r].text;
        if (s == NULL || (is_na(s) && !c->cells[r].quoted)) continue;
        if (*s == '\0') die_at(c->path, c->cells[r].line, "the name of a subject is empty (column '%s')", show(c->name));
        ids_add(&b->axes[to].ids, s);
    }
    memset(&c->type, 0, sizeof c->type);
    c->type.kind = T_REF;
    c->type.name = b->axes[to].name;
    c->declared = 1;
}

/* ---- times ---------------------------------------------------------------- */

/* Numbers get the narrowest integer type that holds them all, or float64. */
static void one_number_type(vtype *t, const cell *c, size_t n)
{
    whole *w = (whole *)cli_alloc(n, sizeof *w);
    uint64_t *data = (uint64_t *)cli_alloc(n, sizeof *data);
    uint8_t *ok = bitmap_new(n);
    moxi_values v;
    size_t i, bad;
    int real = 0;
    for (i = 0; i < n; i++) {
        double d;
        if (c[i].text == NULL || is_na(c[i].text)) continue;
        if (parse_whole(c[i].text, &w[i])) SET_BIT(ok, i);
        else if (t->kind == T_NUMBER) real = 1;
        else if (parse_number(c[i].text, &d) == NUM_REAL && double_whole(d, &w[i])) SET_BIT(ok, i); /* or add_values says what is wrong */
    }
    memset(&v, 0, sizeof v);
    v.data = data;
    v.validity = ok;
    v.type = real ? 0 : hold_wholes(w, ok, n, 0, data, &bad);
    t->kind = T_PLAIN;
    if (v.type == 0 || moxi_stored_type(&v, n, &t->type) != MOXI_OK) t->type = MOXI_FLOAT64;
    free(w);
    free(data);
    free(ok);
}

static int is_open(const column *c) { return !c->declared || c->type.kind == T_INTEGER || c->type.kind == T_NUMBER; }

/* Gives the column of a time, and that of its end when there is one, the type that fits
 * them, when --type does not say it. */
static void one_time_type(column *c, column *end)
{
    const size_t n = c->n + (end != NULL ? end->n : 0);
    cell *all;
    size_t i;
    vtype t;
    if (!is_open(c) && (end == NULL || !is_open(end))) return;
    all = (cell *)cli_alloc(n, sizeof *all);
    for (i = 0; i < n; i++) all[i] = i < c->n ? c->cells[i] : end->cells[i - c->n];
    if (c->declared) t = c->type;
    else if (end != NULL && end->declared) t = end->type;
    else t = guess_type(all, n);
    /* one that is given, and is not only `integer` or `number`, holds for both */
    if (end != NULL && end->declared && !is_open(end)) t = end->type;
    if (t.kind == T_PLAIN && (t.type == MOXI_STRING || t.type == MOXI_BOOL)) {
        for (i = 0; i < n && (all[i].text == NULL || is_na(all[i].text)); i++) {}
        if (i < n)
            die("%s: the column '%s' holds times, which are dates (YYYY-MM-DD), datetimes (YYYY-MM-DDThh:mm:ssZ), numbers, or an enum if --type "
                "says so, and here is '%s'", c->path, show(c->name), show(all[i].text));
        memset(&t, 0, sizeof t);
        t.kind = T_DATE; /* all are missing */
    }
    if (t.kind == T_INTEGER || t.kind == T_NUMBER) one_number_type(&t, all, n);
    c->type = t;
    c->declared = 1;
    if (end != NULL) {
        end->type = t;
        end->declared = 1;
    }
    free(all);
}

/* ---- all ------------------------------------------------------------------- */

void apply_keys(builder *b)
{
    static const char *const keys[4] = {"subject_key", "time_key", "time_end_key", "sample_key"};
    size_t i;
    int k, made = 0;
    for (k = 0; k < 4; k++) {
        const char *name = find_key(b, NULL, keys[k], 1);
        for (i = 0; name != NULL && i < b->n_axes && find_column(&b->axes[i].fields, name) == NULL && ids_find(&b->axes[i].fields.names, name) == CLI_NONE; i++) {}
        if (name != NULL && i == b->n_axes) die("the `%s` is '%s', and no table has such a column", keys[k], show(name));
    }
    for (i = 0; i < b->n_axes; i++) {
        column *c, *end;
        refer(b, i, 0, &made);
        refer(b, i, 1, &made);
        c = key_column(b, i, "time_key");
        end = key_column(b, i, "time_end_key");
        if (end != NULL && c == NULL && !b->axes[i].is_old) /* or the library looks at it */
            die("the column '%s' of '%s' is an end (`time_end_key`), and there is no column for the start (`time_key`)", show(end->name), show(b->axes[i].name));
        if (c != NULL) one_time_type(c, end);
    }
    for (i = 0; i < b->n_axes; i++)
        if (b->axes[i].role == MOXI_ROLE_EVENT && !b->axes[i].is_old && key_column(b, i, "subject_key") == NULL && key_column(b, i, "sample_key") == NULL)
            die("the events of '%s' belong to nobody; name the column of the subject or the sample with --subject-key or --sample-key",
                show(b->axes[i].name));
}
