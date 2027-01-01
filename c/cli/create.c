/*
 * create.c - `moxi create` and `moxi add`: the actions, their options, and what is found out from
 * the files. See build.c for what is done with the files, attrs.c for attributes, and folder.c for
 * folders.
 *
 * The command line is read first, and its actions are carried out afterwards, from left to
 * right. Each adds to what is in memory. The file is written at the end, so an error leaves
 * everything as it was.
 *
 * SPDX-License-Identifier: MIT
 */
#include "build.h"

#include <stdlib.h>
#include <string.h>

/* ---- the command line -------------------------------------------------------- */

enum { MATRIX = 1, FIELDS = 2, AXIS = 4, TREE = 8, HIERARCHY = 16, LINK = 32, ATTR = 64, FROM = 128, HISTORY = 256, COMMAND = 512,
       /* in the same enum: MSVC warns about `|` between two enum types */
       TABLES = MATRIX | FIELDS | AXIS | TREE | FROM | HISTORY, METADATA = FIELDS | AXIS, MANY = 1 << 30 };

static const struct {
    const char *name;
    int kind, min, max;
} ACTIONS[] = {{"--matrix", MATRIX, 1, 1}, {"--fields", FIELDS, 1, 1}, {"--axis", AXIS, 1, 1}, {"--tree", TREE, 1, 1}, {"--hierarchy", HIERARCHY, 1, MANY},
               {"--link", LINK, 1, 1}, {"--attr", ATTR, 2, MANY}, {"--from", FROM, 1, 1}, {"--history", HISTORY, 1, 1}};
enum { N_ACTIONS = sizeof ACTIONS / sizeof ACTIONS[0] };

/* The options, the actions that they belong to, and how many values they take. */
static const struct {
    const char *name;
    int of, min, max, again; /* again: it can be given several times */
} OPTIONS[] = {{"--name", MATRIX | AXIS | TREE | HIERARCHY | FROM, 1, 1, 0},
               {"--rows", MATRIX, 1, 1, 0},
               {"--cols", MATRIX | FROM, 1, 1, 0},
               {"--samples-in-rows", MATRIX, 0, 0, 0},
               {"--samples-in-columns", MATRIX, 0, 0, 0},
               {"--feature", MATRIX | AXIS, 0, 0, 0},
               {"--not-feature", MATRIX | AXIS, 0, 0, 0},
               {"--store", MATRIX | FROM, 1, MANY, 0},
               {"--keep-nan", MATRIX | FROM, 0, 0, 0},
               {"--on", FIELDS | TREE | HIERARCHY | LINK | ATTR, 1, 1, 0},
               {"--on-matrix-side", FIELDS, 2, 2, 0},
               {"--type", METADATA | HISTORY, 2, 2, 1},
               {"--ref", METADATA, 2, 2, 1},
               {"--ref-list", METADATA, 2, 2, 1},
               {"--enum", METADATA | HISTORY, 2, MANY, 1},
               {"--ordered", METADATA | HISTORY, 2, MANY, 1},
               {"--reason", METADATA | HISTORY, 2, 2, 1},
               {"--ranks", METADATA | FROM, 1, MANY, 0},
               {"--prune", TREE | FIELDS, 0, 0, 0},
               {"--rooted", TREE, 0, 0, 0},
               {"--unrooted", TREE, 0, 0, 0},
               {"--node-labels", TREE, 1, 1, 0},
               {"--underscores-as-blanks", TREE, 0, 0, 0},
               {"--level-confidence", HIERARCHY, 2, 2, 1},
               {"--clean-names", HIERARCHY, 0, 0, 0},
               {"--to", LINK, 1, 1, 0},
               {"--on-matrix", ATTR, 1, 1, 0},
               {"--on-axis", ATTR, 1, 1, 0},
               {"--on-field", ATTR, 1, 1, 0},
               {"--on-tree", ATTR, 1, 1, 0},
               {"--on-hierarchy", ATTR, 1, 1, 0},
               {"--on-axis-field", ATTR, 2, 2, 0},
               {"--on-matrix-axis-field", ATTR, 3, 3, 0},
               {"--on-matrix-side-field", ATTR, 3, 3, 0},
               {"--on-axis-tree", ATTR, 2, 2, 0},
               {"--on-axis-hierarchy", ATTR, 2, 2, 0},
               {"--on-history-field", ATTR, 1, 1, 0},
               {"--as", ATTR, 1, 1, 0},
               {"--sequence", ATTR, 0, 0, 0},
               {"--reencode", FROM, 0, 0, 0},
               {"--sep", TABLES, 1, 1, 0},
               {"--no-quotes", TABLES, 0, 0, 0},
               {"--step-citation", COMMAND, 1, 1, 1},
               {"--step-input", COMMAND, 1, 1, 1},
               {"--step-environment", COMMAND, 1, 1, 0},
               {"--step-duration", COMMAND, 1, 1, 0},
               {"--derived-from", COMMAND, 1, 1, 1},
               {"--file-written", COMMAND, 1, 1, 0},
               {"--compression", COMMAND, 1, 2, 0},
               {"--chunk-cells", COMMAND, 1, 1, 0},
               {"--strict", COMMAND, 0, 0, 0},
               {"--no-wait", COMMAND, 0, 0, 0}};
enum { N_OPTIONS = sizeof OPTIONS / sizeof OPTIONS[0] };

typedef struct action {
    int kind;
    const flag *self;
    flag *opt;
    size_t n_opt, cap_opt;
} action;

/* An option of an action, or NULL. */
static const flag *option(const action *a, const char *name)
{
    size_t i;
    for (i = 0; i < a->n_opt; i++)
        if (strcmp(a->opt[i].name, name) == 0) return &a->opt[i];
    return NULL;
}

/* Its first value, or NULL. */
static const char *value_of(const action *a, const char *name)
{
    const flag *o = option(a, name);
    return o != NULL ? o->value[0] : NULL;
}

/* The actions that take an option, for a message. */
static void put_actions(strbuf *to, int kinds)
{
    size_t i, n = 0;
    for (i = 0; i < N_ACTIONS; i++) {
        if ((ACTIONS[i].kind & kinds) == 0) continue;
        if (n++ > 0) buf_put(to, ", ", 2);
        buf_put(to, ACTIONS[i].name, strlen(ACTIONS[i].name));
    }
}

static void unknown_flag(const char *command, const flag *f)
{
    const char *eq = strchr(f->name, '=');
    size_t i, n = eq != NULL ? (size_t)(eq - f->name) : 0;
    for (i = 0; n > 0 && i < N_OPTIONS + N_ACTIONS; i++) {
        const char *name = i < N_OPTIONS ? OPTIONS[i].name : ACTIONS[i - N_OPTIONS].name;
        if (strlen(name) == n && memcmp(name, f->name, n) == 0) die_usage(command, "the value of %s is an argument of its own: %s '%s'", name, name, show(eq + 1));
    }
    die_usage(command, "unknown option '%s'", show(f->name));
}

/* Sorts the flags into actions with their options, and options of the command. */
static action *read_actions(const char *command, flag *f, size_t n, size_t *n_actions, action *all)
{
    action *act = NULL;
    size_t cap = 0, i, k, j;
    *n_actions = 0;
    for (i = 0; i < n; i++) {
        action *to;
        for (k = 0; k < N_ACTIONS && strcmp(f[i].name, ACTIONS[k].name) != 0; k++) {}
        if (k < N_ACTIONS) {
            check_values(command, &f[i], ACTIONS[k].min, ACTIONS[k].max);
            GROW(act, cap, *n_actions + 1);
            memset(&act[*n_actions], 0, sizeof *act);
            act[*n_actions].kind = ACTIONS[k].kind;
            act[(*n_actions)++].self = &f[i];
            continue;
        }
        for (k = 0; k < N_OPTIONS && strcmp(f[i].name, OPTIONS[k].name) != 0; k++) {}
        if (k == N_OPTIONS) unknown_flag(command, &f[i]);
        to = OPTIONS[k].of == COMMAND ? all : *n_actions > 0 ? &act[*n_actions - 1] : NULL;
        if (to == NULL || (OPTIONS[k].of != COMMAND && (OPTIONS[k].of & to->kind) == 0)) {
            strbuf of = {NULL, 0, 0};
            put_actions(&of, OPTIONS[k].of);
            if (to == NULL) die_usage(command, "%s stands before any action; it is an option of %s", f[i].name, of.p);
            die_usage(command, "%s is not an option of %s but of %s, and an option stands after its action", f[i].name, to->self->name, of.p);
        }
        check_values(command, &f[i], OPTIONS[k].min, OPTIONS[k].max);
        for (j = 0; j < to->n_opt && !OPTIONS[k].again; j++)
            if (strcmp(to->opt[j].name, f[i].name) == 0) {
                if (to == all) die_usage(command, "%s is given twice", f[i].name);
                die_usage(command, "%s is given twice for %s %s", f[i].name, to->self->name, show(to->self->value[0]));
            }
        GROW(to->opt, to->cap_opt, to->n_opt + 1);
        to->opt[to->n_opt++] = f[i];
    }
    return act;
}

/* ---- options of the command --------------------------------------------------- */

/* The hash of a moxi file that an option names, after checking it. */
static const char *hash_of(builder *b, const char *name, const char *path)
{
    char hash[65];
    moxi_info info;
    moxi_file *f = open_moxi(path);
    if (moxi_verify_sha256(f) != MOXI_OK) die("%s: %s", name, moxi_errmsg(f));
    moxi_get_info(f, &info);
    moxi_sha256_text(info.sha256, hash);
    moxi_close(f);
    return KEEP(b, hash);
}

static void command_option(builder *b, const flag *o)
{
    const char *v = o->n > 0 ? o->value[0] : NULL;
    int64_t us;
    if (strncmp(o->name, "--step-", 7) == 0) b->want_step = 1;
    if (strcmp(o->name, "--step-citation") == 0) {
        GROW(b->citations, b->cap_citations, b->n_citations + 1);
        b->citations[b->n_citations++] = v;
    } else if (strcmp(o->name, "--step-input") == 0) {
        GROW(b->inputs, b->cap_inputs, b->n_inputs + 1);
        b->inputs[b->n_inputs++] = hash_of(b, o->name, v);
    } else if (strcmp(o->name, "--step-environment") == 0) {
        b->environment = v;
    } else if (strcmp(o->name, "--step-duration") == 0) {
        double d;
        const int kind = parse_number(v, &d);
        if ((kind != NUM_INT && kind != NUM_REAL) || d < 0) die_usage(b->command, "--step-duration needs a number of seconds, not '%s'", show(v));
        b->duration = (double *)cli_alloc(1, sizeof *b->duration);
        *b->duration = d;
    } else if (strcmp(o->name, "--derived-from") == 0) {
        if (b->adding) die_usage(b->command, "--derived-from is for `moxi create`; with `add`, use --step-input");
        attr_text(b, o->name, "derived_from", hash_of(b, o->name, v));
    } else if (strcmp(o->name, "--file-written") == 0) {
        b->written = v;
        if (!parse_datetime(v, 1, &us)) die_usage(b->command, "--file-written: '%s' is not a time; use YYYY-MM-DDThh:mm:ssZ", show(v));
    } else if (strcmp(o->name, "--compression") == 0) {
        double level = 0;
        const int none = strcmp(v, "none") == 0;
        if ((!none && strcmp(v, "zstd") != 0) || (none && o->n > 1) || (o->n > 1 && (parse_number(o->value[1], &level) != NUM_INT || level < 1 || level > 22)))
            die_usage(b->command, "--compression needs `none`, `zstd`, or `zstd` and a level from 1 to 22");
        b->options.codec = none ? MOXI_CODEC_NONE : MOXI_CODEC_ZSTD;
        b->options.level = (int)level;
    } else if (strcmp(o->name, "--chunk-cells") == 0) {
        whole w;
        if (!parse_whole(v, &w) || w.neg || w.mag == 0) die_usage(b->command, "--chunk-cells needs a number of cells, not '%s'", show(v));
        b->options.chunk_entries = w.mag;
    } else if (strcmp(o->name, "--strict") == 0) {
        b->strict = 1;
    } else {
        b->options.lock = MOXI_LOCK_TRY;
    }
}

/* ---- names -------------------------------------------------------------------- */

/* The name of a file without its folder and its extensions: counts for data/counts.tsv.gz. */
static const char *name_of_file(builder *b, const action *a)
{
    static const char *const known[] = {"tsv", "txt", "csv", "tab", "json", "biom", "gz", "nwk", "tree", NULL};
    const char *path = a->self->value[0], *s = path, *p;
    char *name, *dot;
    int k, any = 0;
    if (strcmp(path, "-") == 0) return NULL;
    for (p = path; *p != '\0'; p++)
        if (*p == '/' || *p == '\\') s = p + 1;
    name = KEEP(b, s);
    while ((dot = strrchr(name, '.')) != NULL && dot != name) {
        for (k = 0; known[k] != NULL && !same_nocase(dot + 1, known[k]); k++) {}
        if (known[k] == NULL && any) break;
        *dot = '\0';
        if (known[k] == NULL) break; /* one that is not known goes, too, and then no more */
        any = 1;
    }
    return name;
}

/* --name, or the name that the file gives. */
static const char *own_name(builder *b, const action *a)
{
    const char *name = value_of(a, "--name");
    if (name == NULL) name = name_of_file(b, a);
    if (name == NULL) die_usage(b->command, "%s -: standard input has no name; give one with --name", a->self->name);
    if (*name == '\0') die_usage(b->command, "%s %s: the name is empty", a->self->name, show(a->self->value[0]));
    return name;
}

static size_t axis_named(const builder *b, const action *a, const char *opt)
{
    const char *name = value_of(a, opt);
    const size_t no = find_axis(b, name, strlen(name));
    if (no == b->n_axes) die_usage(b->command, "%s %s: %s: there is no axis `%s`", a->self->name, show(a->self->value[0]), opt, show(name));
    return no;
}

static void say(const char *path, const strbuf *s)
{
    fprintf(stderr, "%s: %s\n", strcmp(path, "-") == 0 ? "standard input" : path, s->p);
}

static void put_text(strbuf *to, const char *s) { buf_put(to, s, strlen(s)); }

static void put_count(strbuf *to, size_t n)
{
    char number[24];
    sprintf(number, "%lu", (unsigned long)n);
    put_text(to, number);
}

static void put_name(strbuf *to, const char *name)
{
    buf_char(to, '`');
    put_text(to, show(name));
    buf_char(to, '`');
}

/* ---- whose a table is ------------------------------------------------------------ */

/* Dies because some identifiers are not on an axis; what says which, as in "columns". */
CLI_NORETURN static void die_strangers(const builder *b, const char *path, const char *what, const labels *l, size_t axis_no, const char *advice)
{
    enum { SHOWN = 3 };
    const axis *x = &b->axes[axis_no];
    const size_t bad = l->n - count_known(b, l, axis_no);
    strbuf list = {NULL, 0, 0};
    size_t i, n = 0;
    for (i = 0; i < l->n && n < SHOWN; i++) {
        if (ids_find(&x->ids, l->id[i]) != CLI_NONE) continue;
        if (n++ > 0) put_text(&list, ", ");
        buf_char(&list, '\'');
        put_text(&list, show(l->id[i]));
        buf_char(&list, '\'');
        if (l->line[i] > 1) put_text(&list, " (line "), put_count(&list, (size_t)l->line[i]), buf_char(&list, ')');
    }
    if (bad > SHOWN) put_text(&list, " ...");
    die("%s: %lu of its %lu %s %s not on the axis `%s`: %s%s%s", path, (unsigned long)bad, (unsigned long)l->n, what, bad == 1 ? "is" : "are", show(x->name), list.p, advice,
        axis_no == 0 && !b->adding ? ". (When tables have different samples, begin with a table that lists all of them)" : "");
}

static const char *kind_word(const axis *x) { return x->is_feature ? "the feature axis " : "the axis "; }

/* Says what one side of a matrix is. */
static void describe_side(const builder *b, strbuf *to, const char *side, size_t axis_no, size_t n, int is_new)
{
    const axis *x = &b->axes[axis_no];
    put_text(to, side);
    put_text(to, " are ");
    if (axis_no == 0) {
        put_text(to, "the samples (");
    } else {
        put_text(to, is_new ? (x->is_feature ? "a new feature axis " : "a new axis ") : kind_word(x));
        put_name(to, x->name);
        put_text(to, " (");
    }
    put_count(to, n);
    if (!is_new) put_text(to, " of "), put_count(to, x->ids.n);
    buf_char(to, ')');
}

enum { NONE_FOUND = -1, SEVERAL = -2, PARTIAL = -3 };

/* The axis that all identifiers of a side are on. The samples go first. `part` gets the axis with
 * some of them, and `other` a second one. */
static long match_axis(const builder *b, const labels *l, int with_samples, size_t *part, size_t *other)
{
    size_t i, most = 0;
    long found = NONE_FOUND;
    for (i = 0; i < b->n_axes; i++) {
        size_t n;
        if (i == 0 && (!b->have_samples || !with_samples)) continue;
        n = count_known(b, l, i);
        if (n == l->n && n > 0) {
            if (i == 0) return 0;
            if (found >= 0) {
                *part = (size_t)found;
                *other = i;
                return SEVERAL;
            }
            found = (long)i;
        } else if (n > most) {
            most = n;
            *part = i;
        }
    }
    return found >= 0 ? found : most > 0 ? PARTIAL : NONE_FOUND;
}

/* Is what is measured along this axis measured in samples: is it the samples, or does it refer to them? */
static int is_of_samples(const builder *b, size_t axis_no)
{
    const axis *x = &b->axes[axis_no];
    size_t i;
    if (axis_no == 0) return 1;
    for (i = 0; i < x->n_old; i++)
        if (x->old[i].kind == OLD_REF && x->old[i].to == 0) return 1;
    for (i = 0; i < x->fields.n; i++)
        if (x->fields.cols[i].type.kind == T_REF && moxi_means_samples(x->fields.cols[i].type.name, strlen(x->fields.cols[i].type.name))) return 1;
    return 0;
}

/* Makes an axis of the samples, or another one, out of the identifiers of a side. */
static size_t new_axis(builder *b, const action *a, const char *name, const char *opt)
{
    if (find_axis(b, name, strlen(name)) < b->n_axes)
        die_usage(b->command, "%s %s: its %s would make a new axis `%s`, and there is an axis of that name with other identifiers; give the new one a name with %s", a->self->name,
                  show(a->self->value[0]), strcmp(opt, "--rows") == 0 ? "rows" : "columns", show(name), opt);
    return add_axis(b, name, 0);
}

/* Finds out what the rows and the columns of a table are, and makes the axes that are new. */
static void find_sides(builder *b, const action *a, matrix *m, labels ids[2], size_t ax[2], int is_new[2])
{
    static const char *const opts[2] = {"--rows", "--cols"}, *const words[2] = {"rows", "columns"};
    const char *want[2], *file = show(a->self->value[0]);
    const int in_rows = option(a, "--samples-in-rows") != NULL, in_columns = option(a, "--samples-in-columns") != NULL;
    int done[2] = {0, 0}, k, pass;
    want[0] = value_of(a, "--rows");
    want[1] = value_of(a, "--cols");
    if (in_rows && in_columns) die_usage(b->command, "--matrix %s: give --samples-in-rows or --samples-in-columns, not both", file);
    for (k = 0; k < 2; k++) {
        if (!(k == 0 ? in_rows : in_columns)) continue;
        if (want[k] != NULL && !moxi_means_samples(want[k], strlen(want[k]))) die_usage(b->command, "--matrix %s: %s and %s say different things about the %s", file, k == 0 ? "--samples-in-rows" : "--samples-in-columns", opts[k], words[k]);
        want[k] = MOXI_SAMPLES;
    }
    is_new[0] = is_new[1] = 0;
    if (!b->have_samples) { /* this table says what the samples are */
        for (k = 0; k < 2 && !(want[k] != NULL && moxi_means_samples(want[k], strlen(want[k]))); k++) {}
        if (k == 2) k = want[0] == NULL ? 0 : 1;
        if (want[k] != NULL && !moxi_means_samples(want[k], strlen(want[k])))
            die_usage(b->command, "--matrix %s: there are no samples yet, so its rows or its columns must be the samples, and --rows and --cols say otherwise", file);
        ax[k] = add_axis(b, MOXI_SAMPLES, 0);
        is_new[k] = done[k] = 1;
        bind_side(b, m, k, &ids[k], 0, 1);
    }
    for (pass = 0; pass < 2; pass++) /* what the options say, and then what they leave open */
        for (k = 0; k < 2; k++) {
            size_t no;
            if (done[k] || (want[k] != NULL) != (pass == 0)) continue;
            if (pass == 0) {
                no = find_axis(b, want[k], strlen(want[k]));
                if (no < b->n_axes) {
                    if (count_known(b, &ids[k], no) < ids[k].n) {
                        strbuf advice = {NULL, 0, 0};
                        put_text(&advice, " (");
                        put_text(&advice, k == 0 && in_rows ? "--samples-in-rows" : k == 1 && in_columns ? "--samples-in-columns" : opts[k]);
                        put_text(&advice, " says that they are)");
                        die_strangers(b, m->path, words[k], &ids[k], no, advice.p);
                    }
                    ax[k] = no;
                } else {
                    if (*want[k] == '\0') die_usage(b->command, "--matrix %s: %s: the name is empty", file, opts[k]);
                    ax[k] = add_axis(b, want[k], 0);
                    is_new[k] = 1;
                }
                bind_side(b, m, k, &ids[k], ax[k], is_new[k]);
                done[k] = 1;
            } else {
                size_t part = 0, other = 0;
                const long found = match_axis(b, &ids[k], 1, &part, &other);
                if (found == SEVERAL)
                    die_usage(b->command, "--matrix %s: its %s match several axes, `%s` and `%s`; say which they are with %s", file, words[k], show(b->axes[part].name), show(b->axes[other].name), opts[k]);
                if (found < 0) continue;
                ax[k] = (size_t)found;
                bind_side(b, m, k, &ids[k], ax[k], 0);
                done[k] = 1;
            }
        }
    if (!done[0] && !done[1]) {
        size_t part = 0, other = 0;
        for (k = 0; k < 2; k++)
            if (match_axis(b, &ids[k], 1, &part, &other) == PARTIAL) die_strangers(b, m->path, words[k], &ids[k], part, "");
        die_usage(b->command, "--matrix %s: neither its rows ('%s' ...) nor its columns ('%s' ...) are on an axis that is there; the first sample is '%s'. Say what they are with --rows and --cols", file,
                  show(ids[0].id[0]), show(ids[1].id[0]), b->axes[0].ids.n > 0 ? show(b->axes[0].ids.id[0]) : "");
    }
    for (k = 0; k < 2; k++) {
        size_t part = 0, other = 0;
        strbuf advice = {NULL, 0, 0};
        if (done[k]) continue;
        if (match_axis(b, &ids[k], 1, &part, &other) == PARTIAL) {
            put_text(&advice, ". For a new axis, give its name with ");
            put_text(&advice, opts[k]);
            die_strangers(b, m->path, words[k], &ids[k], part, advice.p);
        }
        ax[k] = new_axis(b, a, m->name, opts[k]);
        is_new[k] = 1;
        bind_side(b, m, k, &ids[k], ax[k], 1);
    }
    if (ax[0] == ax[1] && (want[0] == NULL || want[1] == NULL) && (ids[0].n != ids[1].n || count_known(b, &ids[0], ax[0]) != ids[0].n))
        die_usage(b->command, "--matrix %s: its %lu rows and its %lu columns are both on the axis `%s`; say what they are with --rows and --cols", file, (unsigned long)ids[0].n, (unsigned long)ids[1].n,
                  show(b->axes[ax[0]].name));
}

/* A new axis of a matrix is one of features when its other side is the samples, or something that
 * refers to them, unless an option says otherwise. One that was made by this command becomes one. */
static void find_feature(builder *b, const action *a, const size_t ax[2], const int is_new[2])
{
    const int yes = option(a, "--feature") != NULL, no = option(a, "--not-feature") != NULL;
    /* the side that it is about: not the samples, and a new axis rather than one that is there */
    const int k = ax[0] == 0 ? 1 : ax[1] == 0 ? 0 : is_new[0] && !is_new[1] ? 0 : 1;
    axis *x = &b->axes[ax[k]];
    if (yes && no) die_usage(b->command, "--matrix %s: give --feature or --not-feature, not both", show(a->self->value[0]));
    if (yes || no) {
        if (ax[k] == 0) die_usage(b->command, "--matrix %s: %s: both sides are the samples", show(a->self->value[0]), yes ? "--feature" : "--not-feature");
        if (x->is_old && x->is_feature != yes) die_usage(b->command, "%s: the file has the axis `%s` already, as one %s features", yes ? "--feature" : "--not-feature", show(x->name), yes ? "without" : "with");
        x->is_feature = yes;
        x->no_feature = no;
        return;
    }
    if (ax[k] != 0 && ax[0] != ax[1] && !x->is_old && !x->no_feature && is_of_samples(b, ax[!k])) x->is_feature = 1;
}

/* ---- the actions -------------------------------------------------------------- */

static void store_option(builder *b, const action *a, matrix *m)
{
    const flag *o = option(a, "--store");
    int i;
    for (i = 0; o != NULL && i < o->n; i++) {
        const char *w = o->value[i];
        char err[256];
        vtype t;
        if (strcmp(w, "dense") == 0) m->layout = MOXI_LAYOUT_DENSE;
        else if (strcmp(w, "sparse") == 0) m->layout = MOXI_LAYOUT_SPARSE;
        else if (strcmp(w, "implicit-zero") == 0) m->implicit = MOXI_IMPLICIT_ZERO;
        else if (strcmp(w, "implicit-missing") == 0) m->implicit = MOXI_IMPLICIT_MISSING;
        else if (strcmp(w, "symmetric") == 0) m->symmetric = 1;
        else if (strcmp(w, "full") == 0) m->symmetric = 0;
        else if (*w != '\0' && parse_type(w, &t, NULL, err) && (t.kind == T_INTEGER || (t.kind == T_PLAIN && t.type != MOXI_STRING))) {
            m->type = t.type;
            m->integers = t.kind == T_INTEGER;
        } else die_usage(b->command, "--store: '%s' is not one of dense, sparse, implicit-zero, implicit-missing, symmetric, full, bool, integer, int8 ... uint64, float32 and float64",
                       show(w));
    }
    if (m->implicit == MOXI_IMPLICIT_MISSING && m->layout == MOXI_LAYOUT_DENSE) die_usage(b->command, "--store: a dense matrix stores every cell; leave out dense or implicit-missing");
}

static void check_matrix_name(const builder *b, const action *a, const char *name)
{
    if (has_matrix(b, name)) die_usage(b->command, "%s %s: there is a matrix `%s` already; give this one another name with --name", a->self->name, show(a->self->value[0]), show(name));
}

static void log_matrix(builder *b, const char *action_name, const matrix *m, const size_t ax[2])
{
    log_begin(b, action_name, m->name);
    log_put(b, "rows", b->axes[ax[0]].name);
    log_put(b, "cols", b->axes[ax[1]].name);
    log_end(b);
}

/* Puts the samples into the rows of a matrix over them and something else. */
static void samples_first(matrix *m)
{
    side s = m->side[0];
    if (m->side[0].axis == 0 || m->side[1].axis != 0) return;
    m->side[0] = m->side[1];
    m->side[1] = s;
    turn_cells(m);
}

/* Is the header of a file that of a classic BIOM table: does it begin with #OTU ID, or end with a column
 * of lineages? */
static int is_classic_biom(const builder *b, const char *path)
{
    table t;
    int found;
    if (strcmp(path, "-") == 0) return 0; /* it can be read only once */
    table_open(&t, path, b->sep, b->quotes);
    found = same_nocase(t.label, "#OTU ID") || same_nocase(t.label, "#OTUID") || (t.n_names > 1 && is_lineage_name(t.names[t.n_names - 1]));
    table_close(&t);
    return found;
}

static void run_matrix(builder *b, const action *a)
{
    const char *path = a->self->value[0];
    matrix *m;
    labels ids[2];
    size_t ax[2], n[2], stored[2];
    int is_new[2], k;
    strbuf line = {NULL, 0, 0};
    const char *name = own_name(b, a); /* (before a pipe is read) */
    if (strcmp(path, "-") != 0 && is_folder(path)) die_usage(b->command, "--matrix %s: this is a folder of moxi text; read it with --from", show(path));
    if (is_json(path) || is_classic_biom(b, path)) die_usage(b->command, "--matrix %s: this is a BIOM table; read it with --from", show(path));
    check_matrix_name(b, a, name);
    m = add_matrix(b, name, path);
    store_option(b, a, m);
    memset(ids, 0, sizeof ids);
    read_numbers(b, m, ids, NULL);
    find_sides(b, a, m, ids, ax, is_new);
    find_feature(b, a, ax, is_new);
    for (k = 0; k < 2; k++) n[k] = ids[k].n;
    describe_side(b, &line, "rows", ax[0], n[0], is_new[0]);
    put_text(&line, ", ");
    describe_side(b, &line, "columns", ax[1], n[1], is_new[1]);
    say(path, &line);
    samples_first(m);
    for (k = 0; k < 2; k++) stored[k] = m->side[k].axis;
    log_matrix(b, "matrix", m, stored);
}

static column *frame_column(frame *f, const char *name)
{
    size_t j;
    for (j = 0; j < f->n_col; j++)
        if (strcmp(f->col[j].name, name) == 0) return &f->col[j];
    return NULL;
}

/* Gives the columns of a table the types that the options say. */
static void set_types(builder *b, const action *a, frame *f)
{
    size_t i;
    int k, j;
    for (i = 0; i < a->n_opt; i++) {
        const flag *o = &a->opt[i];
        char err[256];
        vtype t, *item;
        column *c;
        memset(&t, 0, sizeof t);
        if (strcmp(o->name, "--type") == 0) {
            if (!parse_type(o->value[1], &t, NULL, err)) die_usage(b->command, "--type %s: %s", show(o->value[0]), err);
        } else if (strcmp(o->name, "--ref") == 0) {
            t.kind = T_REF;
            t.name = o->value[1];
        } else if (strcmp(o->name, "--ref-list") == 0) {
            item = (vtype *)cli_alloc(1, sizeof *item);
            item->kind = T_REF;
            item->name = o->value[1];
            t.kind = T_LIST;
            t.child = item;
        } else if (strcmp(o->name, "--enum") == 0 || strcmp(o->name, "--ordered") == 0) {
            t.kind = T_ENUM;
            t.ordered = o->name[2] == 'o';
            t.has_levels = 1;
            t.n_levels = (size_t)o->n - 1;
            t.levels = (const char **)cli_alloc(t.n_levels, sizeof *t.levels);
            for (k = 1; k < o->n; k++) {
                for (j = 1; j < k; j++)
                    if (strcmp(o->value[j], o->value[k]) == 0) die_usage(b->command, "%s %s: the level '%s' is given twice", o->name, show(o->value[0]), show(o->value[k]));
                t.levels[k - 1] = o->value[k];
            }
        } else if (strcmp(o->name, "--reason") == 0) {
            t.kind = T_REASON;
            t.name = o->value[1];
        } else continue;
        c = frame_column(f, o->value[0]);
        if (c == NULL) die_usage(b->command, "%s %s: %s has no column '%s'", o->name, show(o->value[0]), f->path, show(o->value[0]));
        c->type = t;
        c->declared = t.kind != T_AUTO;
    }
}

static void take_ranks(builder *b, const action *a, frame *f, size_t axis_no)
{
    const flag *ranks = option(a, "--ranks");
    if (!split_taxonomy(b, f, axis_no, ranks != NULL ? ranks->value : NULL, ranks != NULL ? ranks->n : 0) && ranks != NULL)
        die_usage(b->command, "--ranks: %s has no column of lineages, called `taxonomy`, `Taxon` or similar", f->path);
}

static const char **names_of(const frame *f)
{
    const char **names = (const char **)cli_alloc(f->n_col, sizeof *names);
    size_t i;
    for (i = 0; i < f->n_col; i++) names[i] = f->col[i].name;
    return names;
}

static void run_side_fields(builder *b, const action *a, frame *f)
{
    const flag *o = option(a, "--on-matrix-side");
    const int which = strcmp(o->value[1], "cols") == 0;
    const size_t no = find_matrix(b, o->value[0], strlen(o->value[0]));
    const char **names = names_of(f);
    const size_t n = f->n_col;
    strbuf line = {NULL, 0, 0};
    if (option(a, "--on") != NULL) die_usage(b->command, "--fields %s: give --on or --on-matrix-side, not both", show(a->self->value[0]));
    if (!which && strcmp(o->value[1], "rows") != 0) die_usage(b->command, "--on-matrix-side: the second value is `rows` or `cols`, and not '%s'", show(o->value[1]));
    if (no == b->n_mats && has_matrix(b, o->value[0])) die_usage(b->command, "--on-matrix-side: the file has the matrix `%s` already; its rows and columns can get fields only when it is added", show(o->value[0]));
    if (no == b->n_mats) die_usage(b->command, "--on-matrix-side: there is no matrix `%s`", show(o->value[0]));
    bind_side_frame(b, f, &b->mats[no], which);
    put_text(&line, which ? "fields of the columns of the matrix " : "fields of the rows of the matrix ");
    put_name(&line, o->value[0]);
    say(a->self->value[0], &line);
    log_begin(b, "fields_of_matrix", o->value[0]);
    log_put(b, "side", o->value[1]);
    log_list(b, "fields", names, n);
    log_end(b);
}

/* Leaves out the rows of a table that are about nothing on the axis. Returns their number. */
static size_t prune_frame(const builder *b, frame *f, size_t axis_no)
{
    const size_t all = f->ids.n;
    size_t i, j, n = 0;
    for (i = 0; i < all; i++) {
        if (ids_find(&b->axes[axis_no].ids, f->ids.id[i]) == CLI_NONE) continue;
        f->ids.id[n] = f->ids.id[i];
        f->ids.line[n] = f->ids.line[i];
        for (j = 0; j < f->n_col; j++) f->col[j].cells[n] = f->col[j].cells[i];
        n++;
    }
    f->ids.n = n;
    for (j = 0; j < f->n_col; j++) f->col[j].n = n;
    return all - n;
}

static void run_fields(builder *b, const action *a)
{
    static const char *const advice = "; --prune leaves these rows out";
    const int prune = option(a, "--prune") != NULL;
    const char *path = a->self->value[0], **names;
    const int is_new = !b->have_samples;
    strbuf line = {NULL, 0, 0};
    size_t no = 0, n_ids, n_left = 0;
    frame f;
    read_frame(b, path, 0, &f);
    set_types(b, a, &f);
    if (option(a, "--on-matrix-side") != NULL) {
        run_side_fields(b, a, &f);
        return;
    }
    if (is_new) {
        const char *on = value_of(a, "--on");
        if (on != NULL && !moxi_means_samples(on, strlen(on))) die_usage(b->command, "--fields %s: --on: there is no axis `%s`; the first table of a new file is about the samples", show(path), show(on));
        add_axis(b, MOXI_SAMPLES, 0);
    } else if (value_of(a, "--on") != NULL) {
        no = axis_named(b, a, "--on");
        if (!prune && count_known(b, &f.ids, no) < f.ids.n) die_strangers(b, f.path, "identifiers", &f.ids, no, advice);
    } else {
        size_t part = 0, other = 0;
        long found;
        for (no = 0, found = NONE_FOUND; no < b->n_axes; no++) { /* (here the samples do not go first) */
            const size_t n = count_known(b, &f.ids, no);
            if (n < f.ids.n || n == 0) continue;
            if (found >= 0)
                die_usage(b->command, "--fields %s: its first column matches several axes, `%s` and `%s`; say which it is about with --on", show(path), show(b->axes[found].name), show(b->axes[no].name));
            found = (long)no;
        }
        if (found < 0 && match_axis(b, &f.ids, 1, &part, &other) == PARTIAL) {
            if (!prune) die_strangers(b, f.path, "identifiers", &f.ids, part, advice);
            found = (long)part;
        }
        if (found < 0)
            die_usage(b->command, "--fields %s: its first column ('%s' ...) has the identifiers of no axis that is there; name the axis with --on, or make a new one of this table with --axis", show(path),
                      f.ids.n > 0 ? show(f.ids.id[0]) : "");
        no = (size_t)found;
    }
    if (prune && !is_new) n_left = prune_frame(b, &f, no);
    take_ranks(b, a, &f, no);
    names = names_of(&f);
    n_ids = f.ids.n;
    log_begin(b, "fields_of_axis", b->axes[no].name);
    log_list(b, "fields", names, f.n_col);
    log_end(b);
    put_text(&line, "fields of ");
    if (no != 0) put_text(&line, kind_word(&b->axes[no])), put_name(&line, b->axes[no].name);
    else put_text(&line, "the samples");
    bind_frame(b, &f, no, is_new);
    put_text(&line, " (");
    put_count(&line, n_ids);
    if (!is_new) put_text(&line, " of "), put_count(&line, b->axes[no].ids.n);
    buf_char(&line, ')');
    if (n_left > 0) put_text(&line, "; "), put_count(&line, n_left), put_text(&line, n_left == 1 ? " row is left out" : " rows are left out");
    say(path, &line);
}

static void run_axis(builder *b, const action *a)
{
    const char *path = a->self->value[0], *name = own_name(b, a), **names;
    strbuf line = {NULL, 0, 0};
    frame f;
    size_t no;
    const size_t n = find_axis(b, name, strlen(name));
    if (moxi_means_samples(name, strlen(name))) die_usage(b->command, "--axis %s: the samples are there already; --fields %s adds columns for them", show(path), show(path));
    if (n < b->n_axes) die_usage(b->command, "--axis %s: there is an axis `%s` already; --fields adds columns to it, and --name gives this one another name", show(path), show(name));
    if (option(a, "--feature") != NULL && option(a, "--not-feature") != NULL) die_usage(b->command, "--axis %s: give --feature or --not-feature, not both", show(path));
    read_frame(b, path, 0, &f);
    set_types(b, a, &f);
    no = add_axis(b, name, option(a, "--feature") != NULL);
    b->axes[no].no_feature = option(a, "--not-feature") != NULL;
    take_ranks(b, a, &f, no);
    names = names_of(&f);
    log_begin(b, "axis", name);
    log_list(b, "fields", names, f.n_col);
    log_end(b);
    put_text(&line, b->axes[no].is_feature ? "a new feature axis " : "a new axis ");
    put_name(&line, name);
    put_text(&line, " (");
    put_count(&line, f.ids.n);
    buf_char(&line, ')');
    bind_frame(b, &f, no, 1);
    say(path, &line);
}

/* The axis of --on, or the only one of features. */
static size_t on_features(builder *b, const action *a)
{
    strbuf list = {NULL, 0, 0};
    size_t i, n = 0, found = 0;
    if (value_of(a, "--on") != NULL) return axis_named(b, a, "--on");
    for (i = 1; i < b->n_axes; i++) {
        if (!b->axes[i].is_feature) continue;
        if (n++ > 0) put_text(&list, ", ");
        put_name(&list, b->axes[i].name);
        found = i;
    }
    if (n == 0) die_usage(b->command, "%s %s: there is no feature axis; name the axis with --on", a->self->name, show(a->self->value[0]));
    if (n > 1) die_usage(b->command, "%s %s: there are several feature axes, %s; say which with --on", a->self->name, show(a->self->value[0]), list.p);
    return found;
}

static void run_tree(builder *b, const action *a)
{
    const char *path = a->self->value[0], *name = value_of(a, "--name"), *labels_are = value_of(a, "--node-labels");
    const size_t no = on_features(b, a);
    strbuf line = {NULL, 0, 0};
    size_t n;
    tree *t;
    if (name == NULL) name = "phylogeny";
    if (*name == '\0') die_usage(b->command, "--tree %s: the name is empty", show(path));
    if (has_tree(b, no, name)) die_usage(b->command, "--tree %s: there is a tree `%s` over `%s` already; give this one another name with --name", show(path), show(name), show(b->axes[no].name));
    if (option(a, "--rooted") != NULL && option(a, "--unrooted") != NULL) die_usage(b->command, "--tree %s: give --rooted or --unrooted, not both", show(path));
    b->node_labels = LABELS_AUTO;
    if (labels_are != NULL && strcmp(labels_are, "name") == 0) b->node_labels = LABELS_NAME;
    else if (labels_are != NULL && strcmp(labels_are, "support") == 0) b->node_labels = LABELS_SUPPORT;
    else if (labels_are != NULL && strcmp(labels_are, "auto") != 0) die_usage(b->command, "--node-labels needs auto, name or support, not '%s'", show(labels_are));
    b->prune = option(a, "--prune") != NULL;
    b->underscores = option(a, "--underscores-as-blanks") != NULL;
    t = add_tree(b, no, name, path);
    if (option(a, "--rooted") != NULL) t->rooted = 1;
    if (option(a, "--unrooted") != NULL) t->rooted = 0;
    n = open_tree(b, t);
    put_text(&line, "a tree over ");
    put_name(&line, b->axes[no].name);
    put_text(&line, ", with ");
    put_count(&line, n);
    put_text(&line, " of its ");
    put_count(&line, b->axes[no].ids.n);
    put_text(&line, b->axes[no].ids.n == 1 ? " entry as tip" : " entries as tips");
    if (n < t->t.n_tips) put_text(&line, "; "), put_count(&line, t->t.n_tips - n), put_text(&line, " other tips are left out");
    say(path, &line);
    log_begin(b, "tree", name);
    log_put(b, "on", b->axes[no].name);
    log_end(b);
}

/* A field of an axis that an option names: a new column, or NULL for one that the file has. */
static column *field_of(builder *b, const action *a, const char *opt, size_t axis_no, const char *name)
{
    if (!has_field(&b->axes[axis_no].fields, name)) die_usage(b->command, "%s: `%s` has no field '%s'", opt != NULL ? opt : a->self->name, show(b->axes[axis_no].name), show(name));
    return find_column(&b->axes[axis_no].fields, name);
}

static void run_hierarchy(builder *b, const action *a)
{
    const char *name = value_of(a, "--name");
    const int clean = option(a, "--clean-names") != NULL;
    const size_t no = on_features(b, a);
    hierarchy *h;
    size_t i;
    int k, j;
    if (name == NULL) name = "taxonomy";
    if (*name == '\0') die_usage(b->command, "--hierarchy: the name is empty");
    if (has_hierarchy(b, no, name)) die_usage(b->command, "--hierarchy: there is a hierarchy `%s` over `%s` already; give this one another name with --name", show(name), show(b->axes[no].name));
    h = add_hierarchy(b, no, name);
    for (k = 0; k < a->self->n; k++) {
        column *c = field_of(b, a, NULL, no, a->self->value[k]);
        for (j = 0; j < k; j++)
            if (strcmp(a->self->value[j], a->self->value[k]) == 0) die_usage(b->command, "--hierarchy names the field '%s' twice", show(a->self->value[k]));
        if (c == NULL && clean) die_usage(b->command, "--clean-names: the file has the field '%s' already, and it stays as it is", show(a->self->value[k]));
        if (c != NULL) c->is_level = 1, c->is_taxon |= clean;
        add_level(h, a->self->value[k], NULL);
    }
    for (i = 0; i < a->n_opt; i++) {
        const flag *o = &a->opt[i];
        column *c;
        size_t l;
        if (strcmp(o->name, "--level-confidence") != 0) continue;
        for (l = 0; l < h->n && strcmp(h->level[l], o->value[0]) != 0; l++) {}
        if (l == h->n) die_usage(b->command, "--level-confidence: '%s' is not a level of this hierarchy", show(o->value[0]));
        if (h->confidence[l] != NULL) die_usage(b->command, "--level-confidence is given twice for '%s'", show(o->value[0]));
        c = field_of(b, a, "--level-confidence", no, o->value[1]);
        if (c != NULL && c->type.kind == T_AUTO) c->type.kind = T_NUMBER;
        h->confidence[l] = o->value[1];
    }
    log_begin(b, "hierarchy", name);
    log_put(b, "on", b->axes[no].name);
    log_list(b, "levels", h->level, h->n);
    log_end(b);
}

static void run_link(builder *b, const action *a)
{
    const char *name = a->self->value[0];
    strbuf list = {NULL, 0, 0};
    size_t no = b->n_axes, to, i, n = 0;
    column *c;
    axis *x;
    if (option(a, "--to") == NULL) die_usage(b->command, "--link %s needs --to AXIS, the axis that has the identifiers", show(name));
    to = axis_named(b, a, "--to");
    if (option(a, "--on") != NULL) {
        no = axis_named(b, a, "--on");
        field_of(b, a, NULL, no, name);
    } else {
        for (i = 0; i < b->n_axes; i++) {
            if (!has_field(&b->axes[i].fields, name)) continue;
            put_text(&list, n++ > 0 ? ", --on " : "--on ");
            put_argument(&list, b->axes[i].name);
            no = i;
        }
        if (n == 0) die_usage(b->command, "--link: no axis has a field '%s'", show(name));
        if (n > 1) die_usage(b->command, "--link: %lu axes have a field '%s'; say which with one of: %s", (unsigned long)n, show(name), list.p);
    }
    x = &b->axes[no];
    c = find_column(&x->fields, name);
    if (c != NULL) {
        const vtype t = c->type.kind == T_AUTO ? guess_type(c->cells, c->n) : c->type;
        if (c->type.kind == T_REF) die_usage(b->command, "--link: the field `%s.%s` refers to the axis `%s` already", show(x->name), show(name), show(c->type.name));
        if (c->is_level) die_usage(b->command, "--link: the field `%s.%s` is a level of a hierarchy, and stays text", show(x->name), show(name));
        if (c->declared && !is_text_type(&t)) die_usage(b->command, "--link: the field `%s.%s` is neither text nor an enum", show(x->name), show(name));
        for (i = 0; i < c->n; i++) {
            const cell *v = &c->cells[i];
            if (v->text == NULL || (is_na(v->text) && !v->quoted) || ids_find(&b->axes[to].ids, v->text) != CLI_NONE) continue;
            die_at(c->path, v->line, "--link: '%s', a value of `%s.%s`, is not on the axis `%s`", show(v->text), show(x->name), show(name), show(b->axes[to].name));
        }
        memset(&c->type, 0, sizeof c->type);
        c->type.kind = T_REF;
        c->type.name = b->axes[to].name;
        c->declared = 1;
    } else {
        const size_t k = ids_find(&x->fields.names, name);
        if (x->old[k].kind == OLD_REF) die_usage(b->command, "--link: the field `%s.%s` refers to the axis `%s` already", show(x->name), show(name), show(b->axes[x->old[k].to].name));
        if (x->old[k].kind != OLD_TEXT) die_usage(b->command, "--link: the field `%s.%s` is neither text nor an enum", show(x->name), show(name));
        link_old(b, no, k, to);
    }
    log_begin(b, "link", name);
    log_put(b, "on", x->name);
    log_put(b, "to", b->axes[to].name);
    log_end(b);
}

static void run_attr(builder *b, const action *a)
{
    const flag *as = option(a, "--as"), *on = NULL;
    owner o;
    vtype t;
    size_t i;
    memset(&o, 0, sizeof o);
    memset(&t, 0, sizeof t);
    for (i = 0; i < a->n_opt; i++) {
        if (strncmp(a->opt[i].name, "--on", 4) != 0) continue;
        if (on != NULL) die_usage(b->command, "--attr %s: %s and %s both say what it is for; give one", show(a->self->value[0]), on->name, a->opt[i].name);
        on = &a->opt[i];
        o = find_target(b, on->name, on->value);
    }
    if (as != NULL) {
        char err[256];
        if (!parse_type(as->value[0], &t, NULL, err)) die_usage(b->command, "--as: %s", err);
        if (t.kind == T_REASON) die_usage(b->command, "--as: an attribute cannot be a reason");
    }
    attr_action(b, &o, a->self->value, a->self->n, as != NULL ? &t : NULL, option(a, "--sequence") != NULL);
    log_begin(b, "attr", a->self->value[0]);
    if (o.name[1] != NULL) log_list(b, "on", o.name, 2);
    else if (o.name[0] != NULL) log_put(b, "on", o.name[0]);
    log_list(b, "value", (const char *const *)a->self->value + 1, (size_t)a->self->n - 1);
    log_end(b);
}

/* Leaves out the columns of a BIOM table that an axis has already, as from another table of the study. */
static void drop_known(frame *f, const axis *x)
{
    size_t j, n = 0;
    for (j = 0; j < f->n_col; j++) {
        if (has_field(&x->fields, f->col[j].name)) warn("%s: the metadata '%s' are left out, because `%s` has a field of that name already", f->path, show(f->col[j].name), show(x->name));
        else f->col[n++] = f->col[j];
    }
    f->n_col = n;
}

static void run_biom(builder *b, const action *a, const char *name, int json)
{
    const char *path = a->self->value[0], *cols = value_of(a, "--cols");
    const int first = !b->have_samples;
    matrix *m = add_matrix(b, name, path);
    labels ids[2]; /* the features are its rows */
    frame meta[2]; /* of the samples and of the features */
    size_t ax[2], part = 0, other = 0, n[2];
    int is_new = 0;
    strbuf line = {NULL, 0, 0};
    store_option(b, a, m);
    memset(ids, 0, sizeof ids);
    memset(meta, 0, sizeof meta);
    if (json) {
        read_biom(b, m, meta);
        ids[0] = meta[1].ids;
        ids[1] = meta[0].ids;
    } else {
        read_numbers(b, m, ids, &meta[1]);
        meta[0].path = meta[1].path = m->path;
        meta[1].ids = ids[0];
    }
    if (first) add_axis(b, MOXI_SAMPLES, 0);
    else if (count_known(b, &ids[1], 0) < ids[1].n) die_strangers(b, m->path, "samples", &ids[1], 0, "");
    if (cols != NULL) {
        if (moxi_means_samples(cols, strlen(cols))) die_usage(b->command, "--from %s: --cols names the axis of the features, and `%s` is that of the samples", show(path), show(cols));
        ax[0] = find_axis(b, cols, strlen(cols));
        if (ax[0] < b->n_axes && count_known(b, &ids[0], ax[0]) < ids[0].n) die_strangers(b, m->path, "features", &ids[0], ax[0], "");
        if (ax[0] == b->n_axes) ax[0] = add_axis(b, cols, 1), is_new = 1;
    } else {
        const long found = match_axis(b, &ids[0], 0, &part, &other);
        if (found == SEVERAL)
            die_usage(b->command, "--from %s: its features match several axes, `%s` and `%s`; say which with --cols", show(path), show(b->axes[part].name), show(b->axes[other].name));
        if (found == PARTIAL) die_strangers(b, m->path, "features", &ids[0], part, ". For a new axis, give its name with --cols");
        if (found == NONE_FOUND) ax[0] = new_axis(b, a, m->name, "--cols"), is_new = 1;
        else ax[0] = (size_t)found;
        if (is_new) b->axes[ax[0]].is_feature = 1;
    }
    ax[1] = 0;
    n[0] = ids[0].n;
    n[1] = ids[1].n;
    bind_side(b, m, 0, &ids[0], ax[0], is_new);
    bind_side(b, m, 1, &ids[1], 0, first);
    put_text(&line, "a BIOM table; ");
    describe_side(b, &line, "its columns", 0, n[1], first);
    put_text(&line, ", ");
    describe_side(b, &line, "its rows", ax[0], n[0], is_new);
    say(path, &line);
    samples_first(m);
    if (json) {
        drop_known(&meta[0], &b->axes[0]);
        bind_frame(b, &meta[0], 0, 0);
    }
    take_ranks(b, a, &meta[1], ax[0]);
    drop_known(&meta[1], &b->axes[ax[0]]);
    bind_frame(b, &meta[1], ax[0], 0);
    biom_attributes(b, ax[0]);
    ax[1] = ax[0];
    ax[0] = 0;
    log_matrix(b, "biom", m, ax);
}

static void run_from(builder *b, const action *a, size_t n_actions)
{
    static const char *const FOR_BIOM[] = {"--name", "--cols", "--store", "--ranks", "--keep-nan", "--sep", "--no-quotes"};
    const char *path = a->self->value[0];
    strbuf line = {NULL, 0, 0};
    const size_t n_axes = b->have_samples ? b->n_axes : 0, n_mats = b->n_mats, n_trees = b->n_trees;
    size_t i;
    if (!is_folder(path)) {
        const char *name = own_name(b, a); /* (before a pipe is read) */
        const int json = is_json(path);
        if (option(a, "--reencode") != NULL) die_usage(b->command, "--reencode goes with a folder that `moxi export --all` wrote");
        if (!json && strcmp(path, "-") != 0 && !is_classic_biom(b, path))
            die_usage(b->command, "--from %s: this is neither a BIOM table (JSON, or text whose header begins with `#OTU ID`) nor a folder with a file manifest.tsv. Read a plain table with --matrix or --fields", show(path));
        check_matrix_name(b, a, name);
        run_biom(b, a, name, json);
        return;
    }
    for (i = 0; i < sizeof FOR_BIOM / sizeof FOR_BIOM[0]; i++)
        if (option(a, FOR_BIOM[i]) != NULL) die_usage(b->command, "--from %s: %s is for a BIOM table, and this is a folder, which says everything itself", show(path), FOR_BIOM[i]);
    if (option(a, "--reencode") != NULL) {
        if (b->adding || n_actions > 1) die_usage(b->command, "--reencode makes the same file again, so --from must be the only action of `moxi create`");
        b->reencode = 1;
    }
    read_folder(b, path);
    put_text(&line, "a folder with ");
    put_count(&line, b->n_axes - n_axes);
    put_text(&line, b->n_axes - n_axes == 1 ? " new axis, " : " new axes, ");
    put_count(&line, b->n_mats - n_mats);
    put_text(&line, b->n_mats - n_mats == 1 ? " matrix and " : " matrices and ");
    put_count(&line, b->n_trees - n_trees);
    put_text(&line, b->n_trees - n_trees == 1 ? " tree" : " trees");
    say(path, &line);
    log_begin(b, "from", "folder");
    log_end(b);
}

static void run_history(builder *b, const action *a)
{
    frame f;
    if (b->adding) die_usage(b->command, "--history is for `moxi create`; `add` writes a step of its own, and the --step- options say more about it");
    if (b->history.n > 0) die_usage(b->command, "--history %s: the history is given twice", show(a->self->value[0]));
    read_frame(b, a->self->value[0], 1, &f);
    set_types(b, a, &f);
    read_history(b, &f);
}

static int run(const char *command, int argc, char **argv, int adding)
{
    builder b;
    cmdline l;
    action *act, all;
    size_t n, i, k;
    const char *to;

    split_line(&l, command, argc, argv);
    builder_init(&b);
    b.command = command;
    b.adding = adding;
    memset(&all, 0, sizeof all);
    if (l.n_operands > 0 && l.operand[0][0] == '-' && l.operand[0][1] != '\0') die_usage(command, "the file comes first, as in `moxi %s study.moxi --matrix counts.tsv`, and '%s' is none", command, show(l.operand[0]));
    if (l.n_operands > 1) die_usage(command, "unexpected argument '%s' after the file; an action begins with two dashes, as --matrix does", show(l.operand[1]));
    if (l.n_operands == 0) die_usage(command, "no file given; it comes first, as in `moxi %s study.moxi --matrix counts.tsv`", command);
    to = l.operand[0];
    act = read_actions(command, l.flags, l.n_flags, &n, &all);
    if (n == 0) die_usage(command, adding ? "nothing to add; the actions are --matrix, --fields, --axis, --tree, --hierarchy, --link, --attr and --from"
                                          : "no action; the first must supply the samples, with --matrix, --fields or --from");
    if (!adding && (act[0].kind & (MATRIX | FIELDS | FROM)) == 0)
        die_usage(command, act[0].kind == AXIS ? "the first action must supply the samples, with --matrix, --fields or --from, and here it is %s; for a table of the samples, use --fields %s"
                                               : "the first action must supply the samples, with --matrix, --fields or --from, and here it is %s %s", act[0].self->name, show(act[0].self->value[0]));
    if (adding && strcmp(to, "-") == 0) die_usage(command, "standard input cannot be added to; name a file");
    if (adding && !is_input(to)) die("%s: there is no such file; `moxi create` makes a new one", to);
    if (!adding && strcmp(to, "-") != 0 && is_input(to)) die("%s: the file exists already; `moxi add` adds to it, or remove it first", to);
    for (i = 0; i < all.n_opt; i++) command_option(&b, &all.opt[i]);
    if (adding) open_old(&b, to);

    for (i = 0; i < n; i++) {
        const action *a = &act[i];
        const char *sep = value_of(a, "--sep");
        b.sep = sep != NULL ? parse_separator(command, sep) : 0;
        b.quotes = option(a, "--no-quotes") == NULL;
        b.keep_nan = option(a, "--keep-nan") != NULL;
        b.prune = b.underscores = 0;
        b.node_labels = LABELS_AUTO;
        switch (a->kind) {
        case MATRIX: run_matrix(&b, a); break;
        case FIELDS: run_fields(&b, a); break;
        case AXIS: run_axis(&b, a); break;
        case TREE: run_tree(&b, a); break;
        case HIERARCHY: run_hierarchy(&b, a); break;
        case LINK: run_link(&b, a); break;
        case ATTR: run_attr(&b, a); break;
        case FROM: run_from(&b, a, n); break;
        default: run_history(&b, a); break;
        }
    }
    build_file(&b, to);
    suggest_links(&b, to);
    for (k = 0; k < n; k++) free(act[k].opt);
    free(act);
    free(all.opt);
    free(l.flags);
    return 0;
}

int cmd_create(int argc, char **argv) { return run("create", argc, argv, 0); }
int cmd_add(int argc, char **argv) { return run("add", argc, argv, 1); }
