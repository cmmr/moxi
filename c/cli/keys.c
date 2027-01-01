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
 *   - `moxi add`: a column of text, or an enum, that the file has and that the key names
 *     becomes a reference, too, when the axis of the subjects is new: when a table of
 *     subjects is added, or when it is made of the identifiers in a new column. It then has
 *     those of the older columns as well. Otherwise it stays as it is, and the step says so.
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

/* The same for the columns of the file that is added to. */
static old_field *old_key_field(builder *b, size_t axis_no, const char *key)
{
    axis *x = &b->axes[axis_no];
    const cell *own = find_key(b, x->name, key, 0), *of = own != NULL ? own : find_key(b, NULL, key, 0);
    const uint32_t k = of != NULL && of->text != NULL ? ids_find(&x->fields.names, of->text) : CLI_NONE;
    return k != CLI_NONE && k < x->n_old ? &x->old[k] : NULL;
}

/* ---- subjects ------------------------------------------------------------- */

void link_old(builder *b, size_t axis_no, size_t no, size_t to)
{
    old_field *o = &b->axes[axis_no].old[no];
    o->is_linked = 1;
    o->to = to;
    if (o->kind == OLD_TEXT) o->kind = OLD_REF; /* (the library refuses another) */
}

/* The axis that the subjects of axis i are on, or n_axes; for i = n_axes, the one called `subject`. */
static size_t subjects_of(builder *b, size_t i, int with_columns)
{
    const size_t n = b->n_axes, named = find_axis(b, "subject", 7);
    const column *c;
    const old_field *o;
    if (i == n) return named > 0 && named < n && !b->axes[named].is_feature ? named : n;
    c = with_columns ? key_column(b, i, "subject_key") : NULL;
    if (c != NULL) return c->type.kind == T_REF ? find_axis(b, c->type.name, strlen(c->type.name)) : n;
    o = old_key_field(b, i, "subject_key");
    return o != NULL && o->kind == OLD_REF ? o->to : n;
}

size_t axis_of_subjects(builder *b, int with_columns, int *several)
{
    const size_t n = b->n_axes;
    size_t i, found = n;
    *several = 0;
    for (i = 0; i <= n; i++) {
        const size_t to = subjects_of(b, i, with_columns);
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

/* Is a column to become a ref, and has not been told to which axis? */
static int wants_subjects(const column *c) { return c != NULL && c->type.kind != T_REF && !c->declared; }

/* Does this step add the axis of the subjects, or make it of the identifiers in a new column? */
static int subjects_are_new(builder *b)
{
    int several;
    size_t i, to;
    for (i = 0; i <= b->n_axes; i++)
        if ((to = subjects_of(b, i, 1)) < b->n_axes && !b->axes[to].is_old) return 1;
    if (axis_of_subjects(b, 1, &several) < b->n_axes) return 0;
    for (i = 0; i < b->n_axes && !wants_subjects(key_column(b, i, "subject_key")); i++) {}
    return i < b->n_axes;
}

/* Adds the values of a column of the file that is added to, to the axis of subjects that is made. */
static void take_old_subjects(builder *b, uint32_t field_no, const char *name, size_t to)
{
    moxi_file *f = open_moxi(b->old_path);
    moxi_field rec;
    values v;
    uint64_t i;
    moxi_get_field(f, field_no, &rec);
    values_open(f, rec.array, &v);
    for (i = 0; i < v.a.length; i++) {
        const moxi_str s = values_str(&v, i);
        if (s.ptr == NULL) continue;
        if (s.len == 0) die("the name of a subject is empty (column '%s')", show(name));
        ids_add(&b->axes[to].ids, keep(b, s.ptr, s.len));
    }
    values_close(f, &v);
    moxi_close(f);
}

/* The same as refer() for a column that the file has as text. */
static void refer_old(builder *b, size_t axis_no, int *made)
{
    old_field *o = old_key_field(b, axis_no, "subject_key");
    const axis *x = &b->axes[axis_no];
    const char *name;
    size_t no, to;
    if (o == NULL || o->kind != OLD_TEXT) return;
    if (!subjects_are_new(b)) { /* subjects with no table of their own */
        const char *owner = find_key(b, x->name, "subject_key", 0) != NULL ? x->name : NULL;
        o->not_linked = find_key(b, owner, "subject_key", 1) != NULL;
        return;
    }
    no = (size_t)(o - x->old);
    name = x->fields.names.id[no];
    to = subject_axis(b, axis_no, name, made);
    if (*made) take_old_subjects(b, b->axes[axis_no].fields.number[no], name, to);
    link_old(b, axis_no, no, to);
}

static void refer(builder *b, size_t axis_no, int *made)
{
    column *c = key_column(b, axis_no, "subject_key");
    size_t to, r;
    if (c == NULL) refer_old(b, axis_no, made);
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
