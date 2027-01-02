/*
 * refs.c - which axis a field of text refers to, and what the actions say about it.
 *
 * At the end of a command every field of text is compared with the axes:
 *   - A column that --metadata or a table of --results added becomes a ref to the axis that all
 *     of its values are on, missing ones apart. The samples go first. Several other axes are an
 *     error that asks for --ref.
 *   - A field that the file had before becomes a ref, too, but only to an axis that the command
 *     makes. Several of them leave it as it is, with a note.
 *   - --no-refs turns both off for one action: for the columns that it adds, and for the axis
 *     that it makes.
 * This is done at the end, so the order of the actions does not matter.
 *
 * Text is a string, and the first column of a table of results, which names what a row is about,
 * also when the names are numbers. An enum has levels that somebody has chosen, in an order, so it stays one; a
 * level of a hierarchy has to stay text; and a column that repeats the identifiers of its own
 * rows says nothing. What could be a ref and was left as text gets a note with the command that
 * links it.
 *
 * Some axes are never found by identifiers, neither here nor for the sides of a table, since
 * they repeat what another axis says, or say nothing (is_candidate).
 *
 * SPDX-License-Identifier: MIT
 */
#include "build.h"

#include <stdlib.h>
#include <string.h>

static void put_text(strbuf *to, const char *s) { buf_put(to, s, strlen(s)); }

static void put_name(strbuf *to, const char *name)
{
    buf_char(to, '`');
    put_text(to, show(name));
    buf_char(to, '`');
}

/* ---- what the actions say, with --verbose ---------------------------------------- */

static builder *waiting = NULL;

static void print_waiting(void) { print_said(waiting); }

void say(builder *b, const char *path, const strbuf *line)
{
    said_line *s;
    GROW(b->said, b->cap_said, b->n_said + 1);
    s = &b->said[b->n_said++];
    memset(s, 0, sizeof *s);
    s->path = strcmp(path, "-") == 0 ? "standard input" : KEEP(b, path);
    buf_put(&s->text, line->p, line->n);
    waiting = b;
    before_error = print_waiting;
}

void print_said(builder *b)
{
    size_t i;
    before_error = NULL;
    for (i = 0; b->verbose && i < b->n_said; i++) fprintf(stderr, "%s: %s\n", b->said[i].path, b->said[i].text.p);
    b->n_said = 0;
}

/* Adds a ref to the line of an action. second is NULL for the field of an axis. */
static void say_ref(builder *b, size_t line, const char *first, const char *second, const char *field, const char *to)
{
    strbuf name = {NULL, 0, 0};
    said_line *s;
    if (line >= b->n_said) return;
    s = &b->said[line];
    put_text(&name, first);
    if (second != NULL) buf_char(&name, '.'), put_text(&name, second);
    buf_char(&name, '.');
    put_text(&name, field);
    put_text(&s->text, s->n_refs == 0 ? "; " : ", ");
    put_name(&s->text, name.p);
    put_text(&s->text, s->n_refs++ == 0 ? " refers to " : " to ");
    put_name(&s->text, to);
    free(name.p);
}

/* ---- axes that text can refer to ------------------------------------------------- */

static int has_all(const builder *b, size_t axis_no, const char *const *text, size_t n)
{
    size_t i;
    for (i = 0; i < n && (text[i] == NULL || ids_find(&b->axes[axis_no].ids, text[i]) != CLI_NONE); i++) {}
    return i == n;
}

int is_candidate(const builder *b, size_t axis_no)
{
    const axis *x = &b->axes[axis_no];
    size_t i;
    if (axis_no == 0) return b->have_samples;
    if (x->is_rows || x->is_shadow) return 0;
    if (!x->is_echo) return 1;
    for (i = 0; i < b->n_axes; i++) {
        const axis *y = &b->axes[i];
        if (i == axis_no || y->is_rows || y->is_shadow || y->is_echo || (i == 0 && !b->have_samples)) continue;
        if (x->ids.n > 0 && has_all(b, i, x->ids.id, x->ids.n)) return 0;
    }
    return 1;
}

typedef struct axis_list {
    size_t *no;
    size_t n, cap;
} axis_list;

/* The texts of a field, and for each the identifier of its own row. */
typedef struct texts {
    const char **text, **own;
    size_t n;
    size_t axis; /* whose field it is */
} texts;

/* The axes that have all of the texts; the samples alone when they do. Without `old`, only axes that
 * this command has made. */
static axis_list axes_of(const builder *b, const texts *t, int old, int first)
{
    axis_list l = {NULL, 0, 0};
    size_t i, k, there = 0;
    for (k = 0; k < t->n; k++) there += t->text[k] != NULL;
    for (i = 0; i < b->n_axes && there > 0; i++) {
        if (!old && b->axes[i].is_old) continue;
        /* the first columns of two tables of results, about things that no axis has, say nothing of each other */
        if (first && b->axes[i].is_echo) continue;
        if (!has_all(b, i, t->text, t->n) || !is_candidate(b, i)) continue;
        if (i == t->axis) {
            for (k = 0; k < t->n && (t->text[k] == NULL || strcmp(t->text[k], t->own[k]) == 0); k++) {}
            if (k == t->n) continue;
        }
        GROW(l.no, l.cap, l.n + 1);
        l.no[l.n++] = i;
        if (i == 0) break;
    }
    return l;
}

/* s is the side of a matrix that has the column, or NULL. */
static texts texts_of(const builder *b, const column *c, size_t axis_no, const side *s)
{
    texts t;
    size_t i;
    t.n = c->n;
    t.axis = axis_no;
    t.text = (const char **)cli_alloc(c->n, sizeof *t.text);
    t.own = (const char **)cli_alloc(c->n, sizeof *t.own);
    for (i = 0; i < c->n; i++) {
        const cell *v = &c->cells[i];
        if (v->text != NULL && (!is_na(v->text) || v->quoted)) t.text[i] = v->text;
        t.own[i] = b->axes[axis_no].ids.id[s != NULL ? s->entry[c->entry[i]] : c->entry[i]];
    }
    return t;
}

static void texts_free(texts *t)
{
    free((void *)t->text);
    free((void *)t->own);
}

static int is_string(const vtype *t) { return t->kind == T_PLAIN && t->type == MOXI_STRING; }

static vtype type_of(const column *c) { return c->type.kind == T_AUTO ? guess_type(c->cells, c->n) : c->type; }

int refers_to_samples(const builder *b, size_t axis_no)
{
    const axis *x = &b->axes[axis_no];
    size_t i;
    if (axis_no == 0) return 1;
    for (i = 0; i < x->fields.n_old; i++)
        if (x->fields.old[i].kind == OLD_REF && x->fields.old[i].to == 0) return 1;
    for (i = 0; i < x->fields.n; i++) {
        const column *c = &x->fields.cols[i];
        const vtype t = type_of(c);
        int found;
        if (t.kind == T_REF && moxi_means_samples(t.name, strlen(t.name))) return 1;
        if (is_string(&t) && c->refs) {
            texts all = texts_of(b, c, axis_no, NULL);
            axis_list l = axes_of(b, &all, 1, c->is_first);
            found = l.n > 0 && l.no[0] == 0;
            free(l.no);
            texts_free(&all);
            if (found) return 1;
        }
    }
    return 0;
}

/* ---- notes ------------------------------------------------------------------------ */

/* A field of text that could be a ref to one of these axes. */
static void note(builder *b, const char *file, size_t axis_no, const char *name, const axis_list *l)
{
    strbuf *to = &b->notes, full = {NULL, 0, 0};
    size_t i, n = 0;
    for (i = 0; i < b->n_axes; i++) n += (size_t)has_field(&b->axes[i].fields, name);
    put_text(&full, b->axes[axis_no].name);
    buf_char(&full, '.');
    put_text(&full, name);
    put_text(to, "note: every value of ");
    put_name(to, full.p);
    put_text(to, " is an identifier of ");
    for (i = 0; i < l->n; i++) put_text(to, i > 0 ? ", and of " : ""), put_name(to, b->axes[l->no[i]].name);
    put_text(to, l->n > 1 ? ". To link them to one: moxi add " : ". To link them: moxi add ");
    put_argument(to, strcmp(file, "-") == 0 ? "FILE" : file);
    put_text(to, " --link ");
    put_argument(to, name);
    if (n > 1) put_text(to, " --on "), put_argument(to, b->axes[axis_no].name);
    for (i = 0; i < l->n; i++) put_text(to, i > 0 ? ", or --to " : " --to "), put_argument(to, b->axes[l->no[i]].name);
    buf_char(to, '\n');
    free(full.p);
}

/* ---- settling ----------------------------------------------------------------------- */

/* The step in the history has each ref that was found as if --link had made it. */
static void log_ref(builder *b, const char *field, const char *first, const char *second, size_t to)
{
    const char *on[2];
    on[0] = first;
    on[1] = second;
    log_begin(b, "link", field);
    if (second != NULL) log_list(b, "on", on, 2);
    else log_put(b, "on", first);
    log_put(b, "to", b->axes[to].name);
    log_end(b);
}

/* Is the first column of a table of results needed as a field, when it refers to nothing? */
static int is_wanted(const builder *b, const column *c, size_t axis_no)
{
    const fieldset *f = &b->axes[axis_no].fields;
    size_t i;
    if (b->axes[axis_no].is_rows || c->is_level || c->type.kind != T_AUTO) return 1;
    for (i = 0; i < b->n_attrs; i++) {
        const owner *o = &b->attrs[i].own;
        if (o->kind == OWN_FIELD && strcmp(o->name[0], b->axes[axis_no].name) == 0 && strcmp(o->name[1], c->name) == 0) return 1;
    }
    for (i = 0; i < f->n; i++)
        if (f->cols[i].type.kind == T_REASON && strcmp(f->cols[i].type.name, c->name) == 0) return 1;
    return 0;
}

/* The first column of a table of results can lack a name, as the names of the rows do that R writes.
 * It then gets the name of the axis that it is about, or the first of NAME_1, NAME_2, ... that is free. */
static void name_first(builder *b, column *c, size_t axis_no, const char *about)
{
    const axis *x = &b->axes[axis_no];
    const char *name, *first;
    unsigned long n = 0;
    size_t i;
    if (c->in_file[0] != '\0') return;
    if (about == NULL) die_usage(b->command, "--results %s: the first column has no name; give it one in the header", show(c->path));
    name = first = with_prefix(b, c->prefix, about);
    while (field_like(&x->fields, name) != NULL) { /* (its own name is empty) */
        strbuf next = {NULL, 0, 0};
        char number[24];
        sprintf(number, "_%lu", ++n);
        put_text(&next, first);
        put_text(&next, number);
        name = keep(b, next.p, next.n);
        free(next.p);
    }
    if (n > 0) warn("%s: the first column has no name, and becomes the field `%s`, because another column is called '%s'", c->path, show(name), show(first));
    for (i = 0; i < b->n_attrs; i++) {
        owner *o = &b->attrs[i].own;
        if (o->kind == OWN_FIELD && strcmp(o->name[0], x->name) == 0 && strcmp(o->name[1], c->name) == 0) o->name[1] = name;
    }
    c->name = name;
}

/* The axis that a type refers to, or NULL. */
static const char *target_of(const vtype *t) { return t->kind == T_REF ? t->name : t->kind == T_LIST && t->child->kind == T_REF ? t->child->name : NULL; }

/* The new columns of an axis, or of one side of the matrix m. */
static void settle_columns(builder *b, const char *file, size_t axis_no, fieldset *f, const matrix *m, int which)
{
    const char *const first = m != NULL ? m->name : b->axes[axis_no].name;
    size_t i;
    for (i = 0; i < f->n; i++) {
        column *c = &f->cols[i];
        const vtype t = type_of(c);
        const int is_text = is_string(&t) || (c->is_first && c->type.kind == T_AUTO); /* (names can be numbers) */
        const char *to = target_of(&t), *about;
        axis_list l = {NULL, 0, 0};
        int found = 0;
        if (to != NULL) {
            const size_t no = find_axis(b, to, strlen(to));
            if (no == b->n_axes) die("%s: the column '%s' refers to the axis `%s`, and there is none", c->path, show(c->in_file), show(to));
            to = b->axes[no].name;
        } else if (!c->is_level && (is_text || t.kind == T_ENUM)) {
            texts all = texts_of(b, c, axis_no, m != NULL ? &m->side[which] : NULL);
            l = axes_of(b, &all, 1, c->is_first);
            texts_free(&all);
        }
        about = to != NULL ? to : l.n > 0 ? b->axes[l.no[0]].name : NULL;
        if (c->refs && is_text && l.n > 1) {
            strbuf ref = {NULL, 0, 0};
            put_argument(&ref, c->in_file);
            buf_char(&ref, ' ');
            put_argument(&ref, about);
            die_usage(b->command, "%s: every value of the column '%s' is on the axis `%s`, and also on `%s`; say which one is meant, as in --ref %s", c->path, show(c->in_file), show(about),
                      show(b->axes[l.no[1]].name), ref.p);
        }
        if (c->is_first && about == NULL && !is_wanted(b, c, axis_no)) {
            memmove(c, c + 1, (f->n - i - 1) * sizeof *c);
            f->n--;
            i--;
            continue;
        }
        if (c->is_first) name_first(b, c, axis_no, about);
        if (c->refs && is_text && l.n == 1) {
            to = about;
            memset(&c->type, 0, sizeof c->type);
            c->type.kind = T_REF;
            c->type.name = to;
            c->declared = found = 1;
        }
        if (found) log_ref(b, c->name, first, m != NULL ? (which == 0 ? "rows" : "cols") : NULL, l.no[0]);
        if (to != NULL) say_ref(b, c->line, first, m != NULL ? b->axes[axis_no].name : NULL, c->name, to);
        else if (l.n > 0 && m == NULL) note(b, file, axis_no, c->name, &l); /* (--link is for the fields of axes) */
        free(l.no);
    }
}

/* The fields of text that the file has, and the axes that are new. m is a matrix of the file, or NULL. */
static void settle_old(builder *b, const char *file, moxi_file *in, size_t axis_no, fieldset *f, const char *matrix_name, int which)
{
    size_t k, r;
    for (k = 0; k < f->n_old; k++) {
        old_field *o = &f->old[k];
        const char *name = f->names.id[k];
        moxi_field rec;
        values v;
        texts t;
        axis_list l;
        if ((o->kind != OLD_TEXT && o->kind != OLD_ENUM) || o->is_level) continue;
        moxi_get_field(in, f->number[k], &rec);
        values_open(in, rec.array, &v);
        t.n = (size_t)v.a.length;
        t.axis = CLI_NONE; /* (its own axis is not new) */
        t.own = NULL;
        t.text = (const char **)cli_alloc(t.n, sizeof *t.text);
        for (r = 0; r < t.n; r++) {
            const moxi_str s = values_str(&v, r);
            if (s.ptr != NULL) t.text[r] = keep(b, s.ptr, s.len);
        }
        values_close(in, &v);
        l = axes_of(b, &t, 0, 0);
        if (l.n == 1 && o->kind == OLD_TEXT && !b->axes[l.no[0]].no_refs) {
            const axis *x = &b->axes[l.no[0]];
            link_old(f, k, l.no[0]);
            log_ref(b, name, matrix_name != NULL ? matrix_name : b->axes[axis_no].name, matrix_name != NULL ? (which == 0 ? "rows" : "cols") : NULL, l.no[0]);
            say_ref(b, x->line, matrix_name != NULL ? matrix_name : b->axes[axis_no].name, matrix_name != NULL ? b->axes[axis_no].name : NULL, name, x->name);
        } else if (l.n > 0 && matrix_name == NULL) note(b, file, axis_no, name, &l);
        free(l.no);
        texts_free(&t);
    }
}

void link_old(fieldset *f, size_t no, size_t to)
{
    f->old[no].is_linked = 1;
    f->old[no].to = to;
    f->old[no].kind = OLD_REF;
}

/* --tag: on the fields that are there in the end. */
static void tag_columns(builder *b, const fieldset *f, int kind, const char *first)
{
    size_t i, k;
    for (i = 0; i < f->n; i++) {
        const column *c = &f->cols[i];
        owner o;
        if (c->tags == NULL || c->type.kind == T_REASON) continue;
        memset(&o, 0, sizeof o);
        o.kind = kind;
        o.name[0] = first;
        o.name[1] = c->name;
        for (k = 0; k < c->tags->n; k++) attr_tag(b, &o, &c->tags->t[k]);
    }
}

void settle_refs(builder *b, const char *file)
{
    size_t i, t;
    int k, any_new = 0;
    for (i = 0; i < b->n_axes; i++) {
        any_new |= !b->axes[i].is_old;
        settle_columns(b, file, i, &b->axes[i].fields, NULL, 0);
    }
    for (i = 0; i < b->n_mats; i++)
        for (k = 0; k < 2; k++) settle_columns(b, file, b->mats[i].side[k].axis, &b->mats[i].side[k].fields, &b->mats[i], k);
    if (b->adding && any_new) {
        moxi_file *in = open_moxi(b->old_path);
        for (i = 0; i < b->n_axes; i++) settle_old(b, file, in, i, &b->axes[i].fields, NULL, 0);
        for (i = 0; i < b->old_mats.n; i++)
            for (k = 0; k < 2; k++) settle_old(b, file, in, b->old_mat[i].axis[k], &b->old_mat[i].fields[k], b->old_mats.id[i], k);
        moxi_close(in);
    }
    for (i = 0; i < b->n_tagged; i++)
        for (t = 0; t < b->tagged[i].tags->n; t++) attr_tag(b, &b->tagged[i].own, &b->tagged[i].tags->t[t]);
    for (i = 0; i < b->n_axes; i++) tag_columns(b, &b->axes[i].fields, OWN_FIELD, b->axes[i].name);
    for (i = 0; i < b->n_mats; i++)
        for (k = 0; k < 2; k++) tag_columns(b, &b->mats[i].side[k].fields, k == 0 ? OWN_ROW_FIELD : OWN_COL_FIELD, b->mats[i].name);
}
