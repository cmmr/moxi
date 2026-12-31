/*
 * keys.c - what `create` does for the structural keys (specification, D15.3).
 *
 * subject_key, time_key and batch_key name a column of a table:
 *   - The column of the subject holds identifiers of an axis of subjects. It
 *     becomes a reference to that axis, unless --type has made it one already.
 *   - The axis of subjects is the one that the column of another table refers
 *     to, or the one called `subject`. Without either it is made, of the
 *     identifiers alone, in order of first appearance: the samples come first,
 *     then the other tables.
 *   - The column of the time must hold what can be one.
 *   - The column of the batch is text, also when its names are numbers.
 *   - A key of an axis with a missing value (--subject-key AXIS=) leaves the columns
 *     of that axis as they are.
 * A folder that `moxi export --all` wrote has all of this in its types.
 *
 * SPDX-License-Identifier: MIT
 */
#include "build.h"

#include <stdlib.h>
#include <string.h>

/* A key of the file, or of an axis, or NULL. With `only_new`, not when the file that is added to
 * has it. The text of its value is NULL when the axis has no such key, not even the file's. */
static const cell *find_key(const builder *b, const char *axis_name, const char *key, int only_new)
{
    static const cell none = {NULL, 0, 0};
    size_t i;
    for (i = 0; i < b->n_attrs; i++) {
        const attribute *a = &b->attrs[i];
        if (strcmp(a->key, key) != 0 || !a->scalar || a->n != 1) continue;
        if (axis_name == NULL ? a->own.kind != OWN_FILE : a->own.kind != OWN_AXIS || strcmp(a->own.name[0], axis_name) != 0) continue;
        if (only_new && a->is_old) return NULL;
        return a->value[0].text != NULL && is_na(a->value[0].text) && !a->value[0].quoted ? &none : &a->value[0];
    }
    return NULL;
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
    const cell *own = find_key(b, x->name, key, 0), *of = own != NULL ? own : find_key(b, NULL, key, 0);
    column *c = of != NULL && of->text != NULL ? find_column(&x->fields, of->text) : NULL;
    if (find_key(b, x->name, key, 1) != NULL && own->text != NULL && c == NULL && ids_find(&x->fields.names, own->text) == CLI_NONE)
        die("the `%s` of the axis '%s' is '%s', and no table of that axis has such a column", key, show(x->name), show(own->text));
    return c;
}

/* ---- subjects ------------------------------------------------------------- */

size_t axis_of_subjects(builder *b, int with_columns, int *several)
{
    const size_t n = b->n_axes, named = find_axis(b, "subject", 7);
    size_t i, found = n;
    *several = 0;
    for (i = 0; i <= n; i++) {
        size_t to = n;
        if (i < n) {
            const column *c = with_columns ? key_column(b, i, "subject_key") : NULL;
            if (c != NULL && c->type.kind == T_REF) to = find_axis(b, c->type.name, strlen(c->type.name));
            else if (b->axes[i].old_subjects > 0) to = b->axes[i].old_subjects - 1;
        } else if (named > 0 && named < n && !b->axes[named].is_feature) {
            to = named;
        }
        if (to == n || to == found) continue;
        if (found < n) *several = 1;
        else found = to;
    }
    return found;
}

/* The axis that a column of subjects refers to. *made is set when it is new. */
static size_t subject_axis(builder *b, size_t of, const char *name, int *made)
{
    int several;
    const size_t found = axis_of_subjects(b, 1, &several);
    if (several)
        die_usage(b->command, "there are several axes of subjects; say which the column means, as in --type field/%s/%s=ref(%s)",
                  show(b->axes[of].name), show(name), show(b->axes[found].name));
    if (found < b->n_axes) return found;
    if (find_axis(b, "subject", 7) < b->n_axes)
        die_usage(b->command, "the axis `subject` is that of the samples or of features; say which axis has the subjects, as in --type field/%s/%s=ref(NAME)",
                  show(b->axes[of].name), show(name));
    *made = 1;
    return add_axis(b, "subject", 0);
}

static void refer(builder *b, size_t axis_no, int *made)
{
    column *c = key_column(b, axis_no, "subject_key");
    size_t to, r;
    if (c == NULL || c->type.kind == T_REF) return;
    /* (Declared an enum or text, it stays that: subjects with no table of their own.) */
    if (c->declared && (c->type.kind == T_ENUM || (c->type.kind == T_PLAIN && c->type.type == MOXI_STRING))) return;
    if (c->declared) die("%s: the column '%s' is the `subject_key`, so its type must be ref(AXIS), enum or string", c->path, show(c->name));
    to = subject_axis(b, axis_no, c->name, made);
    c = key_column(b, axis_no, "subject_key"); /* the axes may have moved */
    for (r = 0; r < c->n && *made; r++) {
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

/* Looks at the type that a column of times would get, when --type does not say it. */
static void check_time(column *c)
{
    size_t i;
    vtype t;
    if (c->declared) return;
    t = guess_type(c->cells, c->n);
    if (t.kind != T_PLAIN || (t.type != MOXI_STRING && t.type != MOXI_BOOL)) return;
    for (i = 0; i < c->n && (c->cells[i].text == NULL || is_na(c->cells[i].text)); i++) {}
    if (i < c->n)
        die("%s: the column '%s' holds times, which are dates (YYYY-MM-DD), datetimes (YYYY-MM-DDThh:mm:ssZ), numbers, or an enum if --type "
            "says so, and here is '%s'", c->path, show(c->name), show(c->cells[i].text));
    c->type.kind = T_DATE; /* all are missing */
    c->declared = 1;
}

/* ---- all ------------------------------------------------------------------- */

void apply_keys(builder *b)
{
    static const char *const keys[3] = {"subject_key", "time_key", "batch_key"};
    size_t i;
    int k, made = 0;
    for (k = 0; k < 3; k++) {
        const cell *of = find_key(b, NULL, keys[k], 1);
        const char *name = of != NULL ? of->text : NULL;
        for (i = 0; name != NULL && i < b->n_axes && find_column(&b->axes[i].fields, name) == NULL && ids_find(&b->axes[i].fields.names, name) == CLI_NONE; i++) {}
        if (name != NULL && i == b->n_axes) die("the `%s` is '%s', and no table has such a column", keys[k], show(name));
    }
    for (i = 0; i < b->n_axes; i++) {
        column *c;
        refer(b, i, &made);
        c = key_column(b, i, "time_key");
        if (c != NULL) check_time(c);
        c = key_column(b, i, "batch_key");
        if (c != NULL && !c->declared && c->type.kind != T_REF) {
            memset(&c->type, 0, sizeof c->type);
            c->type.kind = T_PLAIN;
            c->type.type = MOXI_STRING;
            c->declared = 1;
        }
    }
}
