/*
 * create.c - `moxi create` and `moxi add`: the actions, their options, and what is found out from
 * the files. See build.c for what is done with the files, refs.c for the fields that refer to an
 * axis, attrs.c for attributes, and folder.c for folders.
 *
 * The command line is read first, and its actions are carried out afterwards, from left to
 * right. Each adds to what is in memory. At the end the refs are settled and the file is written,
 * so an error leaves everything as it was.
 *
 * SPDX-License-Identifier: MIT
 */
#include "build.h"

#include <stdlib.h>
#include <string.h>

/* ---- the command line -------------------------------------------------------- */

enum { FEATURES = 1, METADATA = 2, RESULTS = 4, TREE = 8, HIERARCHY = 16, LINK = 32, ATTR = 64, FROM = 128, HISTORY = 256, COMMAND = 512,
       /* in the same enum: MSVC warns about `|` between two enum types */
       NUMBERS = FEATURES | RESULTS, FIELDS = METADATA | RESULTS, ADDS = FEATURES | METADATA | RESULTS | TREE | HIERARCHY | FROM, TREES = TREE | RESULTS, TABLES = FEATURES | METADATA | RESULTS | TREE | FROM | HISTORY, MANY = 1 << 30 };

static const struct {
    const char *name;
    int kind, min, max;
} ACTIONS[] = {{"--features", FEATURES, 1, 1}, {"--metadata", METADATA, 1, 1}, {"--tree", TREE, 1, 1}, {"--results", RESULTS, 1, 1}, {"--hierarchy", HIERARCHY, 1, MANY},
               {"--link", LINK, 1, 1}, {"--attr", ATTR, 2, MANY}, {"--from", FROM, 1, 1}, {"--history", HISTORY, 1, 1}};
enum { N_ACTIONS = sizeof ACTIONS / sizeof ACTIONS[0] };

/* The options, the actions that they belong to, and how many values they take. */
static const struct {
    const char *name;
    int of, min, max, again; /* again: it can be given several times */
} OPTIONS[] = {{"--name", FEATURES | METADATA | TREE | RESULTS | HIERARCHY | FROM, 1, 1, 0},
               {"--rows", NUMBERS, 1, 1, 0},
               {"--cols", NUMBERS | FROM, 1, 1, 0},
               {"--store", NUMBERS | FROM, 1, MANY, 0},
               {"--keep-nan", NUMBERS | FROM, 0, 0, 0},
               {"--on", METADATA | TREES | HIERARCHY | LINK | ATTR, 1, 2, 0}, /* (two only for --attr) */
               {"--on-history", ATTR, 1, 1, 0},
               {"--type", FIELDS | HISTORY, 2, 2, 1},
               {"--ref", FIELDS, 2, 2, 1},
               {"--ref-list", FIELDS, 2, 2, 1},
               {"--no-refs", FEATURES | FIELDS | FROM, 0, 0, 0},
               {"--enum", FIELDS | HISTORY, 2, MANY, 1},
               {"--ordered", FIELDS | HISTORY, 2, MANY, 1},
               {"--reason", FIELDS | HISTORY, 2, 2, 1},
               {"--ranks", FIELDS | FROM, 1, MANY, 0},
               {"--tag", ADDS, 1, 2, 1},
               {"--prefix", FIELDS | FROM, 1, 1, 0},
               {"--prune", TREES | METADATA, 0, 0, 0},
               {"--rooted", TREES, 0, 0, 0},
               {"--unrooted", TREES, 0, 0, 0},
               {"--node-labels", TREES, 1, 1, 0},
               {"--underscores-as-blanks", TREES, 0, 0, 0},
               {"--level-confidence", HIERARCHY, 2, 2, 1},
               {"--clean-names", HIERARCHY, 0, 0, 0},
               {"--to", LINK, 1, 1, 0},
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
               {"--verbose", COMMAND, 0, 0, 0},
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
        check_values(command, &f[i], OPTIONS[k].min, strcmp(f[i].name, "--on") == 0 && to->kind != ATTR ? 1 : OPTIONS[k].max);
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
    } else if (strcmp(o->name, "--verbose") == 0) {
        b->verbose = 1;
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

/* Dies when the name of something new is taken. What it is and the option that gives it another name are
 * for the message. */
static void need_free(const builder *b, const action *a, const char *name, const char *what, const char *opt)
{
    strbuf why = {NULL, 0, 0};
    if (name_is_free(b, name, &why)) return;
    die_usage(b->command, "%s %s: %s; give %s another name with %s", a->self->name, show(a->self->value[0]), why.p, what, opt);
}

/* --name, the name that the file gives, or for standard input the first free one of WORD1, WORD2, ... */
static const char *tree_name(builder *b, const action *a)
{
    const char *name = value_of(a, "--name");
    if (name == NULL) name = name_of_file(b, a);
    if (name == NULL) name = free_name(b, "tree");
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

/* What is known about a side of a table: its axis, whether that is new, and whether it has just become
 * one of features. */
typedef struct found_side {
    size_t axis, n;
    int is_new, turned;
} found_side;

/* Says what one side of a matrix is. */
static void describe_side(const builder *b, strbuf *to, const char *side, const found_side *s)
{
    const size_t axis_no = s->axis;
    const int is_new = s->is_new;
    const axis *x = &b->axes[axis_no];
    put_text(to, side);
    put_text(to, " are ");
    if (axis_no == 0) {
        put_text(to, "the samples (");
    } else {
        put_text(to, is_new ? (x->is_feature ? "a new feature axis " : "a new axis ") : s->turned ? "the axis " : kind_word(x));
        put_name(to, x->name);
        put_text(to, " (");
    }
    put_count(to, s->n);
    if (!is_new) put_text(to, " of "), put_count(to, x->ids.n);
    buf_char(to, ')');
    if (s->turned) put_text(to, ", a feature axis from now on");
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
        if ((i == 0 && !with_samples) || !is_candidate(b, i)) continue;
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

/* Makes the axis that one side of a matrix brings: MATRIX_rows or MATRIX_cols. */
static size_t new_axis(builder *b, const action *a, const char *matrix_name, const char *opt)
{
    const int rows = strcmp(opt, "--rows") == 0;
    strbuf name = {NULL, 0, 0};
    size_t no;
    put_text(&name, matrix_name);
    put_text(&name, rows ? "_rows" : "_cols");
    need_free(b, a, name.p, rows ? "the axis of its rows" : "the axis of its columns", opt);
    no = add_axis(b, name.p, 0);
    free(name.p);
    return no;
}

/* An axis that was none of features becomes one. */
static void turn_axis(builder *b, found_side to[2], int k)
{
    axis *x = &b->axes[to[k].axis];
    x->is_feature = 1;
    x->becomes_feature = x->is_old;
    to[k].turned = 1;
    if (to[0].axis == to[1].axis) to[!k].turned = 1;
}

/* Finds out what the rows and the columns of a table are, and makes the axes that are new. */
static void find_sides(builder *b, const action *a, matrix *m, labels ids[2], found_side to[2])
{
    static const char *const opts[2] = {"--rows", "--cols"}, *const words[2] = {"rows", "columns"};
    const char *want[2], *flag = a->self->name, *file = show(a->self->value[0]);
    int done[2] = {0, 0}, k, pass;
    want[0] = value_of(a, "--rows");
    want[1] = value_of(a, "--cols");
    memset(to, 0, 2 * sizeof *to);
    if (!b->have_samples) { /* this table says what the samples are */
        for (k = 0; k < 2 && !(want[k] != NULL && moxi_means_samples(want[k], strlen(want[k]))); k++) {}
        if (k == 2) k = want[0] == NULL ? 0 : 1;
        if (want[k] != NULL && !moxi_means_samples(want[k], strlen(want[k])))
            die_usage(b->command, "%s %s: there are no samples yet, so its rows or its columns must be the samples, and --rows and --cols say otherwise", flag, file);
        to[k].axis = add_axis(b, MOXI_SAMPLES, 0);
        to[k].is_new = done[k] = 1;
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
                        die_strangers(b, m->path, words[k], &ids[k], no, k == 0 ? " (--rows says that they are)" : " (--cols says that they are)");
                    }
                    to[k].axis = no;
                } else {
                    if (*want[k] == '\0') die_usage(b->command, "%s %s: %s: the name is empty", flag, file, opts[k]);
                    need_free(b, a, want[k], k == 0 ? "the axis of its rows" : "the axis of its columns", opts[k]);
                    to[k].axis = add_axis(b, want[k], 0);
                    to[k].is_new = 1;
                }
                bind_side(b, m, k, &ids[k], to[k].axis, to[k].is_new);
                done[k] = 1;
            } else {
                size_t part = 0, other = 0;
                const long found = match_axis(b, &ids[k], 1, &part, &other);
                if (found == SEVERAL)
                    die_usage(b->command, "%s %s: its %s match several axes, `%s` and `%s`; say which they are with %s", flag, file, words[k], show(b->axes[part].name), show(b->axes[other].name), opts[k]);
                if (found < 0) continue;
                to[k].axis = (size_t)found;
                bind_side(b, m, k, &ids[k], to[k].axis, 0);
                done[k] = 1;
            }
        }
    if (!done[0] && !done[1]) {
        size_t part = 0, other = 0;
        for (k = 0; k < 2; k++)
            if (match_axis(b, &ids[k], 1, &part, &other) == PARTIAL) die_strangers(b, m->path, words[k], &ids[k], part, "");
        die_usage(b->command, "%s %s: neither its rows ('%s' ...) nor its columns ('%s' ...) are on an axis that is there; the first sample is '%s'. Say what they are with --rows and --cols", flag, file,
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
        to[k].axis = new_axis(b, a, m->name, opts[k]);
        to[k].is_new = 1;
        bind_side(b, m, k, &ids[k], to[k].axis, 1);
    }
    if (to[0].axis == to[1].axis && (want[0] == NULL || want[1] == NULL) && (ids[0].n != ids[1].n || count_known(b, &ids[0], to[0].axis) != ids[0].n))
        die_usage(b->command, "%s %s: its %lu rows and its %lu columns are both on the axis `%s`; say what they are with --rows and --cols", flag, file, (unsigned long)ids[0].n, (unsigned long)ids[1].n,
                  show(b->axes[to[0].axis].name));
}

/* What --features measures is a feature: every axis that it makes is one. When it makes none, and neither
 * side is one yet, the axis that is beside the samples turns into one; or that of the columns, unless
 * these belong to samples and the rows do not. */
static void mark_features(builder *b, found_side to[2])
{
    int k, any = 0;
    for (k = 0; k < 2; k++) {
        axis *x = &b->axes[to[k].axis];
        if (to[k].is_new && to[k].axis != 0) x->is_feature = 1;
        any |= x->is_feature;
    }
    if (any || (to[0].axis == 0 && to[1].axis == 0)) return;
    k = to[1].axis == 0 || (to[0].axis != 0 && refers_to_samples(b, to[1].axis) && !refers_to_samples(b, to[0].axis)) ? 0 : 1;
    turn_axis(b, to, k);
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

/* An action in the history: what it was, the thing that it made, and what that is. */
static void log_action(builder *b, const action *a, const char *name, const char *as)
{
    log_begin(b, a->self->name + 2, name);
    log_put(b, "as", as);
}

static void log_matrix(builder *b, const action *a, const matrix *m)
{
    log_action(b, a, m->name, "matrix");
    log_put(b, "rows", b->axes[m->side[0].axis].name);
    log_put(b, "cols", b->axes[m->side[1].axis].name);
    log_end(b);
}

/* Puts the samples into the rows of a matrix over them and something else. */
static void samples_first(matrix *m)
{
    if (m->side[0].axis != 0 && m->side[1].axis == 0) turn_matrix(m);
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

/* What the first character that says something makes of a file: a tree in Newick format? (NEXUS, too:
 * the reader of trees knows it, and says what to do.) */
static int is_tree_text(const char *s, size_t n)
{
    size_t i = 0;
    if (n >= 3 && memcmp(s, "\xEF\xBB\xBF", 3) == 0) i = 3;
    while (i < n && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) i++;
    return i < n && (s[i] == '(' || s[i] == '[' || (n - i >= 6 && (memcmp(s + i, "#NEXUS", 6) == 0 || memcmp(s + i, "#nexus", 6) == 0)));
}

/* Refuses a file that is for another action: a tree, a BIOM table or a folder. */
static void check_kind(builder *b, const action *a)
{
    const char *path = a->self->value[0], *flag = a->self->name;
    char head[512];
    size_t n;
    FILE *f;
    if (strcmp(path, "-") == 0) return; /* it can be read only once */
    if (is_folder(path)) die_usage(b->command, "%s %s: this is a folder of moxi text; read it with --from", flag, show(path));
    if (is_json(path)) die_usage(b->command, "%s %s: this is a BIOM table; read it with --from", flag, show(path));
    f = open_input(path);
    n = fread(head, 1, sizeof head, f);
    fclose(f);
    if (a->kind != RESULTS && is_tree_text(head, n)) die_usage(b->command, "%s %s: this is a tree; read it with --tree, or with --results when it was computed from the data", flag, show(path));
}

/* A table of numbers, of which the axes are found: --features, and --results with an axis on each side. */
static void run_matrix(builder *b, const action *a)
{
    const char *path = a->self->value[0];
    const int is_result = a->kind == RESULTS;
    matrix *m;
    labels ids[2];
    found_side to[2];
    strbuf line = {NULL, 0, 0};
    const char *name = own_name(b, a); /* (before a pipe is read) */
    if (!is_result && is_classic_biom(b, path)) die_usage(b->command, "--features %s: this is a BIOM table; read it with --from", show(path));
    need_free(b, a, name, "this one", "--name");
    m = add_matrix(b, name, path);
    store_option(b, a, m);
    memset(ids, 0, sizeof ids);
    b->not_number = is_result ? "; each side of this table has an axis, so it is read as a matrix" : "; --features reads numbers, and --metadata a table with columns of text";
    read_numbers(b, m, ids, NULL);
    b->not_number = NULL;
    find_sides(b, a, m, ids, to);
    to[0].n = ids[0].n;
    to[1].n = ids[1].n;
    if (!is_result) mark_features(b, to);
    put_text(&line, "a matrix ");
    put_name(&line, m->name);
    put_text(&line, "; ");
    describe_side(b, &line, "rows", &to[0]);
    put_text(&line, ", ");
    describe_side(b, &line, "columns", &to[1]);
    say(b, path, &line);
    samples_first(m);
    log_matrix(b, a, m);
}

/* Gives the columns of a table the types that the options say. */
static void set_types(builder *b, const action *a, frame *f)
{
    size_t i, n;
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
        for (c = NULL, n = 0; n < f->n_col && c == NULL; n++) /* (of two with this name, the first) */
            if (strcmp(f->col[n].in_file, o->value[0]) == 0) c = &f->col[n];
        if (c == NULL) die_usage(b->command, "%s %s: %s has no column '%s'", o->name, show(o->value[0]), f->path, show(o->value[0]));
        c->type = t;
        c->declared = t.kind != T_AUTO;
    }
}

/* Reads the table of an action that adds fields, with the types that the options give. */
static void read_fields(builder *b, const action *a, int what, frame *f)
{
    read_frame(b, a->self->value[0], what, f);
    set_types(b, a, f);
    prefix_frame(b, f, value_of(a, "--prefix"));
}

static void take_ranks(builder *b, const action *a, frame *f, size_t axis_no)
{
    const flag *ranks = option(a, "--ranks");
    if (!split_taxonomy(b, f, axis_no, ranks != NULL ? ranks->value : NULL, ranks != NULL ? ranks->n : 0, a->kind == FROM) && ranks != NULL)
        die_usage(b->command, "--ranks: %s has no column of lineages, called `taxonomy`, `Taxon` or similar", f->path);
}

/* What --tag says, or NULL without one. */
static const tag_list *read_tags(const builder *b, const action *a)
{
    tag_list *l = (tag_list *)cli_alloc(1, sizeof *l);
    size_t i, k;
    for (i = 0; i < a->n_opt; i++) {
        const flag *o = &a->opt[i];
        if (strcmp(o->name, "--tag") != 0) continue;
        for (k = 0; k < l->n; k++)
            if (strcmp(l->t[k].key, o->value[0]) == 0) die_usage(b->command, "%s %s: --tag %s is given twice", a->self->name, show(a->self->value[0]), show(o->value[0]));
        GROW(l->t, l->cap, l->n + 1);
        l->t[l->n].key = o->value[0];
        l->t[l->n++].value = o->n > 1 ? o->value[1] : NULL;
    }
    return l->n > 0 ? l : NULL;
}

static void tag_object(builder *b, int kind, const char *first, const char *second)
{
    tagged *t;
    GROW(b->tagged, b->cap_tagged, b->n_tagged + 1);
    t = &b->tagged[b->n_tagged++];
    memset(t, 0, sizeof *t);
    t->own.kind = kind;
    t->own.name[0] = first;
    t->own.name[1] = second;
    t->tags = b->tags;
}

/* How many there are of each kind of object. */
typedef struct tally {
    size_t axes, mats, trees, hiers;
} tally;

static tally count_objects(const builder *b)
{
    tally t;
    t.axes = b->have_samples ? b->n_axes : 0;
    t.mats = b->n_mats;
    t.trees = b->n_trees;
    t.hiers = b->n_hiers;
    return t;
}

/* --tag is for all that an action adds: the fields (take_columns), and what is new since `was`. */
static void tag_new(builder *b, const tally *was)
{
    size_t i;
    if (b->tags == NULL) return;
    for (i = was->axes; i < b->n_axes; i++) tag_object(b, OWN_AXIS, b->axes[i].name, NULL);
    for (i = was->mats; i < b->n_mats; i++) tag_object(b, OWN_MATRIX, b->mats[i].name, NULL);
    for (i = was->trees; i < b->n_trees; i++) tag_object(b, OWN_TREE, b->axes[b->trees[i].axis].name, b->trees[i].name);
    for (i = was->hiers; i < b->n_hiers; i++) tag_object(b, OWN_HIERARCHY, b->axes[b->hiers[i].axis].name, b->hiers[i].name);
}

/* The columns have their last names now. Can their text become refs? */
static void mark_fields(builder *b, const action *a, frame *f, const fieldset *owned, const char *owner)
{
    size_t i;
    free_columns(b, f, owned, owner);
    for (i = 0; i < f->n_col; i++) f->col[i].refs = option(a, "--no-refs") == NULL;
}

/* How a warning names an axis. */
static const char *in_words(builder *b, size_t axis_no)
{
    strbuf s = {NULL, 0, 0};
    const char *text;
    put_name(&s, b->axes[axis_no].name);
    text = KEEP(b, s.p);
    free(s.p);
    return text;
}

/* The fields of an action, for the history. */
static void log_fields(builder *b, const frame *f)
{
    const char **names = (const char **)cli_alloc(f->n_col, sizeof *names);
    size_t i, n = 0;
    for (i = 0; i < f->n_col; i++)
        if (!f->col[i].is_first) names[n++] = f->col[i].name; /* (the first column of results: refs.c) */
    log_list(b, "fields", names, n);
    free((void *)names);
    log_end(b);
}

/* Leaves out the rows i of a table for which keep[i] is 0. Returns their number. */
static size_t drop_rows(frame *f, const uint8_t *keep_row)
{
    const size_t all = f->ids.n;
    size_t i, j, n = 0;
    for (i = 0; i < all; i++) {
        if (!keep_row[i]) continue;
        f->ids.id[n] = f->ids.id[i];
        f->ids.line[n] = f->ids.line[i];
        for (j = 0; j < f->n_col; j++) f->col[j].cells[n] = f->col[j].cells[i];
        n++;
    }
    f->ids.n = n;
    for (j = 0; j < f->n_col; j++) f->col[j].n = n;
    return all - n;
}

static void put_left_out(strbuf *to, size_t n)
{
    if (n > 0) put_text(to, "; "), put_count(to, n), put_text(to, n == 1 ? " row is left out" : " rows are left out");
}

/* Is the identifier one of the rows or the columns of a matrix? */
static uint8_t *on_side(const builder *b, const side *s, const labels *ids, size_t *n)
{
    const axis *x = &b->axes[s->axis];
    uint8_t *entry = (uint8_t *)cli_alloc(x->ids.n, 1), *found = (uint8_t *)cli_alloc(ids->n, 1);
    size_t i;
    for (i = 0; i < s->n; i++) entry[s->entry[i]] = 1;
    for (*n = i = 0; i < ids->n; i++) {
        const uint32_t e = ids_find(&x->ids, ids->id[i]);
        found[i] = (uint8_t)(e != CLI_NONE && entry[e]);
        *n += found[i];
    }
    free(entry);
    return found;
}

/* --metadata FILE --on MATRIX: fields of the rows or of the columns of a matrix. The identifiers say of
 * which. */
static void run_side_fields(builder *b, const action *a, frame *f, const char *name)
{
    const char *path = show(a->self->value[0]);
    const size_t no = find_matrix(b, name, strlen(name));
    const int prune = option(a, "--prune") != NULL;
    strbuf line = {NULL, 0, 0};
    uint8_t *found[2];
    size_t n[2], left = 0;
    matrix *m;
    int which, k;
    if (no == b->n_mats) die_usage(b->command, "--metadata %s: the file has the matrix `%s` already; its rows and columns can get fields only in the command that adds it", path, show(name));
    m = &b->mats[no];
    for (k = 0; k < 2; k++) found[k] = on_side(b, &m->side[k], &f->ids, &n[k]);
    if (f->ids.n > 0 && (m->side[0].axis == m->side[1].axis || (n[0] == n[1] && n[0] > 0)))
        die_usage(b->command, "--metadata %s: its identifiers are those of rows and of columns of the matrix `%s`, so they do not say which of the two the table is about; the packages for R and Python can add such fields", path, show(name));
    which = n[1] > n[0];
    if (n[which] < f->ids.n) {
        size_t i;
        for (i = 0; i < f->ids.n && found[which][i]; i++) {}
        if (!prune || n[which] == 0)
            die_at(a->self->value[0], f->ids.line[i], "'%s' is %s of the matrix `%s`%s", show(f->ids.id[i]), n[which] == 0 ? "neither a row nor a column" : which == 0 ? "not a row" : "not a column", show(name),
                   n[which] == 0 ? "" : "; --prune leaves such rows out");
        left = drop_rows(f, found[which]);
    }
    mark_fields(b, a, f, &m->side[which].fields, which == 0 ? "the rows of the matrix" : "the columns of the matrix");
    log_action(b, a, name, which ? "fields of its columns" : "fields of its rows");
    log_fields(b, f);
    bind_side_frame(b, f, m, which);
    put_text(&line, which ? "fields of the columns of the matrix " : "fields of the rows of the matrix ");
    put_name(&line, name);
    put_left_out(&line, left);
    say(b, a->self->value[0], &line);
    free(found[0]);
    free(found[1]);
}

/* Leaves out the rows of a table that are about nothing on the axis. Returns their number. */
static size_t prune_frame(const builder *b, frame *f, size_t axis_no)
{
    uint8_t *there = (uint8_t *)cli_alloc(f->ids.n, 1);
    size_t i, left;
    for (i = 0; i < f->ids.n; i++) there[i] = ids_find(&b->axes[axis_no].ids, f->ids.id[i]) != CLI_NONE;
    left = drop_rows(f, there);
    free(there);
    return left;
}

/* Makes the axis that a table of --metadata or --results is, without its entries. */
static size_t table_axis(builder *b, const action *a, const char *name)
{
    const char *flag = a->self->name, *path = show(a->self->value[0]);
    if (moxi_means_samples(name, strlen(name))) {
        if (a->kind == RESULTS) die_usage(b->command, "%s %s: results get an axis of their own, and `samples` is that of the samples; give the new one a name with --name", flag, path);
        if (value_of(a, "--name") != NULL) die_usage(b->command, "%s %s: the samples are there already; --on samples adds fields to them", flag, path);
        die_usage(b->command, "%s %s: the samples are there already, and none of its identifiers is one of them; --on samples says that it is about them, and --name gives a new axis another name", flag, path);
    }
    if (a->kind == METADATA && find_axis(b, name, strlen(name)) < b->n_axes)
        die_usage(b->command, "%s %s: there is an axis `%s` already; --on adds fields to it, and --name gives a new one another name", flag, path, show(name));
    need_free(b, a, name, "this one", "--name");
    return add_axis(b, name, 0);
}

/* The axis that a table of --metadata is about, or n_axes for a new one. */
static size_t axis_of_table(builder *b, const action *a, const labels *ids)
{
    static const char *const advice = "; --prune leaves these rows out";
    const char *path = show(a->self->value[0]);
    const int prune = option(a, "--prune") != NULL;
    size_t no, part = 0, other = 0;
    long found = NONE_FOUND;
    if (value_of(a, "--on") != NULL && value_of(a, "--name") != NULL)
        die_usage(b->command, "--metadata %s: --on names an axis that is there, and --name a new one; give one of them", path);
    if (value_of(a, "--on") != NULL) {
        if (find_axis(b, value_of(a, "--on"), strlen(value_of(a, "--on"))) == b->n_axes) die_usage(b->command, "--metadata %s: --on: there is no axis or matrix `%s`", path, show(value_of(a, "--on")));
        no = axis_named(b, a, "--on");
        if (!prune && count_known(b, ids, no) < ids->n) die_strangers(b, a->self->value[0], "identifiers", ids, no, advice);
        return no;
    }
    if (value_of(a, "--name") != NULL) {
        if (prune) die_usage(b->command, "--metadata %s: --prune leaves out rows about entries that are not there, and --name makes a new axis of all rows", path);
        return b->n_axes;
    }
    for (no = 0; no < b->n_axes; no++) { /* (here the samples do not go first) */
        if (!is_candidate(b, no) || ids->n == 0 || count_known(b, ids, no) < ids->n) continue;
        if (found >= 0)
            die_usage(b->command, "--metadata %s: its first column matches several axes, `%s` and `%s`; say which it is about with --on, or make a new one with --name", path, show(b->axes[found].name), show(b->axes[no].name));
        found = (long)no;
    }
    if (found >= 0) return (size_t)found;
    if (match_axis(b, ids, 1, &part, &other) == PARTIAL) {
        if (!prune) die_strangers(b, a->self->value[0], "identifiers", ids, part, "; --prune leaves these rows out, and --name makes a new axis of the table");
        return part;
    }
    if (prune) die_usage(b->command, "--metadata %s: --prune leaves out rows about entries that are not there, and no identifier of this table ('%s' ...) is on an axis", path, ids->n > 0 ? show(ids->id[0]) : "");
    return b->n_axes;
}

static void run_metadata(builder *b, const action *a)
{
    const char *path = a->self->value[0], *on = value_of(a, "--on"), *name = value_of(a, "--name");
    const int first = !b->have_samples;
    int is_new = first;
    strbuf line = {NULL, 0, 0};
    size_t no = 0, n_ids, n_left = 0;
    frame f;
    check_kind(b, a);
    read_fields(b, a, FRAME_FIELDS, &f);
    if (on != NULL && !first && find_axis(b, on, strlen(on)) == b->n_axes && has_matrix(b, on)) {
        if (name != NULL) die_usage(b->command, "--metadata %s: --on names a matrix that is there, and --name a new axis; give one of them", show(path));
        run_side_fields(b, a, &f, on);
        return;
    }
    if (first) {
        if (on == NULL) on = name;
        if (on != NULL && !moxi_means_samples(on, strlen(on)))
            die_usage(b->command, "--metadata %s: there are no samples yet, so this table is about them, and %s says otherwise; begin with the samples", show(path), value_of(a, "--on") != NULL ? "--on" : "--name");
        add_axis(b, MOXI_SAMPLES, 0);
    } else if ((no = axis_of_table(b, a, &f.ids)) == b->n_axes) {
        no = table_axis(b, a, own_name(b, a));
        is_new = 1;
    }
    if (!is_new && option(a, "--prune") != NULL) n_left = prune_frame(b, &f, no);
    take_ranks(b, a, &f, no);
    mark_fields(b, a, &f, &b->axes[no].fields, in_words(b, no));
    log_action(b, a, b->axes[no].name, is_new ? "axis" : "fields");
    log_fields(b, &f);
    n_ids = f.ids.n;
    bind_frame(b, &f, no, is_new);
    if (no == 0) {
        put_text(&line, "fields of the samples");
    } else {
        put_text(&line, is_new ? "a new axis " : "fields of ");
        if (!is_new) put_text(&line, kind_word(&b->axes[no]));
        put_name(&line, b->axes[no].name);
    }
    put_text(&line, " (");
    put_count(&line, n_ids);
    if (!is_new) put_text(&line, " of "), put_count(&line, b->axes[no].ids.n);
    buf_char(&line, ')');
    put_left_out(&line, n_left);
    say(b, path, &line);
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

/* Adds a tree: its axis is known, and its text has been read. */
static void finish_tree(builder *b, const action *a, tree *t)
{
    const char *path = a->self->value[0];
    const size_t no = t->axis;
    strbuf line = {NULL, 0, 0};
    size_t n;
    if (option(a, "--rooted") != NULL) t->rooted = 1;
    if (option(a, "--unrooted") != NULL) t->rooted = 0;
    n = match_tree(b, t);
    put_text(&line, "a tree ");
    put_name(&line, t->name);
    put_text(&line, " over ");
    put_name(&line, b->axes[no].name);
    put_text(&line, ", with ");
    put_count(&line, n);
    put_text(&line, " of its ");
    put_count(&line, b->axes[no].ids.n);
    put_text(&line, b->axes[no].ids.n == 1 ? " entry as tip" : " entries as tips");
    if (n < t->t.n_tips) put_text(&line, "; "), put_count(&line, t->t.n_tips - n), put_text(&line, " other tips are left out");
    say(b, path, &line);
    log_action(b, a, t->name, "tree");
    log_put(b, "on", b->axes[no].name);
    log_end(b);
}

/* The options about how a tree is read. */
static void tree_options(builder *b, const action *a)
{
    const char *flag = a->self->name, *path = show(a->self->value[0]), *labels_are = value_of(a, "--node-labels");
    if (option(a, "--rooted") != NULL && option(a, "--unrooted") != NULL) die_usage(b->command, "%s %s: give --rooted or --unrooted, not both", flag, path);
    b->node_labels = MOXI_LABELS_AUTO;
    if (labels_are != NULL && strcmp(labels_are, "name") == 0) b->node_labels = MOXI_LABELS_NAME;
    else if (labels_are != NULL && strcmp(labels_are, "support") == 0) b->node_labels = MOXI_LABELS_SUPPORT;
    else if (labels_are != NULL && strcmp(labels_are, "auto") != 0) die_usage(b->command, "--node-labels needs auto, name or support, not '%s'", show(labels_are));
    b->prune = option(a, "--prune") != NULL;
    b->underscores = option(a, "--underscores-as-blanks") != NULL;
}

static void run_tree(builder *b, const action *a)
{
    const char *name = tree_name(b, a);
    const size_t no = on_features(b, a);
    tree *t;
    tree_options(b, a);
    need_free(b, a, name, "this one", "--name");
    t = add_tree(b, no, name, a->self->value[0]);
    load_tree(b, t);
    finish_tree(b, a, t);
}

/* ---- results ------------------------------------------------------------------- */

/* Refuses options for another kind of results than the file has. */
static void check_options(const builder *b, const action *a, const char *const *not_these, const char *what)
{
    for (; *not_these != NULL; not_these++)
        if (option(a, *not_these) != NULL) die_usage(b->command, "--results %s: this is %s, and %s is not an option for one", show(a->self->value[0]), what, *not_these);
}

/* A tree over the axis that its tips are on. */
static void results_tree(builder *b, const action *a)
{
    static const char *const not_these[] = {"--rows", "--cols", "--store", "--keep-nan", "--type", "--ref", "--ref-list", "--no-refs", "--enum", "--ordered", "--reason", "--ranks", "--prefix", NULL};
    const char *path = a->self->value[0], *name = tree_name(b, a);
    tree *t;
    labels tips;
    size_t i, part = 0, other = 0;
    long found;
    check_options(b, a, not_these, "a tree");
    tree_options(b, a);
    need_free(b, a, name, "this one", "--name");
    t = add_tree(b, 0, name, path);
    load_tree(b, t);
    if (value_of(a, "--on") != NULL) {
        t->axis = axis_named(b, a, "--on");
    } else {
        memset(&tips, 0, sizeof tips);
        for (i = 0; i < t->t.n_tips; i++) {
            const char *tip_name = keep(b, t->t.tip[i].ptr, t->t.tip[i].len);
            char *tip, *p;
            add_label(b, &tips, tip_name, 0);
            if (!b->underscores || t->t.tip_quoted[i]) continue;
            tip = KEEP(b, tip_name); /* with blanks, when that is a name and the other is none */
            for (p = tip; *p != '\0'; p++)
                if (*p == '_') *p = ' ';
            for (found = 0; (size_t)found < b->n_axes; found++)
                if (ids_find(&b->axes[found].ids, tip_name) != CLI_NONE) break;
            if ((size_t)found == b->n_axes) tips.id[i] = tip;
        }
        found = match_axis(b, &tips, 1, &part, &other);
        if (found == SEVERAL) die_usage(b->command, "--results %s: the tips of the tree are on several axes, `%s` and `%s`; say which one is meant with --on", show(path), show(b->axes[part].name), show(b->axes[other].name));
        if (found == NONE_FOUND) die_usage(b->command, "--results %s: no tip of the tree ('%s' ...) is on an axis", show(path), t->t.n_tips > 0 ? show_n(t->t.tip[0].ptr, t->t.tip[0].len) : "");
        t->axis = found == PARTIAL ? part : (size_t)found;
    }
    finish_tree(b, a, t);
}

/* Are the identifiers the numbers 1, 2, 3 and so on? */
static int are_numbers_of_rows(const labels *l)
{
    size_t i;
    char number[24];
    for (i = 0; i < l->n; i++) {
        sprintf(number, "%lu", (unsigned long)i + 1);
        if (strcmp(l->id[i], number) != 0) return 0;
    }
    return 1;
}

/* A table with something in each row that was computed: an axis of its own. */
static void results_table(builder *b, const action *a, const labels ids[2])
{
    static const char *const not_these[] = {"--cols", "--store", "--keep-nan", "--prune", "--rooted", "--unrooted", "--node-labels", "--underscores-as-blanks", NULL};
    const char *path = a->self->value[0], *name = own_name(b, a);
    strbuf line = {NULL, 0, 0};
    size_t no, i, n, part = 0, other = 0;
    int by_number = 0;
    idset seen;
    frame f;
    if (option(a, "--on") != NULL) die_usage(b->command, "--results %s: results in a table get an axis of their own, and add no fields to another one; for that, use --metadata %s --on %s", show(path), show(path), show(value_of(a, "--on")));
    if (option(a, "--rows") != NULL)
        die_usage(b->command, "--results %s: its columns ('%s' ...) are on no axis, so this is a table, and --rows is for a matrix. --ref COLUMN AXIS says what a column refers to; for a matrix, name the axis of the columns with --cols", show(path),
                  ids[1].n > 0 ? show(ids[1].id[0]) : "");
    check_options(b, a, not_these, "a table");
    if (match_axis(b, &ids[1], 1, &part, &other) == PARTIAL && match_axis(b, &ids[0], 1, &part, &other) != NONE_FOUND)
        warn("%s: some of its rows and of its columns are identifiers of axes, but not all, so it is read as a table; --rows and --cols make a matrix of it", show(path));
    read_fields(b, a, FRAME_RESULTS, &f);
    no = table_axis(b, a, name);
    /* the first column has the identifiers, or else the rows are numbered */
    memset(&seen, 0, sizeof seen);
    for (i = 0; i < f.ids.n && !by_number; i++) {
        const cell *c = &f.col[0].cells[i];
        by_number = f.ids.id[i][0] == '\0' || (is_na(f.ids.id[i]) && !c->quoted) || ids_add(&seen, f.ids.id[i]) != i;
    }
    ids_free(&seen);
    b->axes[no].is_rows = by_number;
    b->axes[no].is_echo = !by_number;
    if (!by_number && f.col[0].in_file[0] == '\0' && f.ids.n > 0 && are_numbers_of_rows(&f.ids)) { /* the numbers that R writes before the rows */
        b->axes[no].is_rows = 1;
        b->axes[no].is_echo = 0;
        memmove(f.col, f.col + 1, --f.n_col * sizeof *f.col);
    }
    for (i = 0; i < f.ids.n && by_number; i++) {
        char number[24];
        sprintf(number, "%lu", (unsigned long)i + 1);
        f.ids.id[i] = KEEP(b, number);
    }
    take_ranks(b, a, &f, no);
    mark_fields(b, a, &f, &b->axes[no].fields, in_words(b, no));
    log_action(b, a, name, "axis");
    log_fields(b, &f);
    n = f.ids.n;
    bind_frame(b, &f, no, 1);
    put_text(&line, "a table; a new axis ");
    put_name(&line, name);
    put_text(&line, " (");
    put_count(&line, n);
    buf_char(&line, ')');
    say(b, path, &line);
}

static void run_results(builder *b, const action *a)
{
    static const char *const not_these[] = {"--on", "--type", "--ref", "--ref-list", "--enum", "--ordered", "--reason", "--ranks", "--prefix", "--prune", "--rooted", "--unrooted", "--node-labels", "--underscores-as-blanks", NULL};
    static const char *const opts[2] = {"--rows", "--cols"}, *const words[2] = {"rows", "columns"};
    const char *path = a->self->value[0];
    char *base, *text;
    size_t n, part = 0, other = 0;
    labels ids[2];
    int has[2], k;
    check_kind(b, a);
    read_text(path, &base, &text, &n); /* it is looked at more than once, and can be a pipe */
    b->text = text;
    b->text_n = n;
    if (is_tree_text(text, n)) {
        results_tree(b, a);
    } else {
        memset(ids, 0, sizeof ids);
        read_labels(b, path, ids);
        for (k = 0; k < 2; k++) {
            const long found = ids[k].n > 0 ? match_axis(b, &ids[k], 1, &part, &other) : NONE_FOUND;
            has[k] = option(a, opts[k]) != NULL || found >= 0 || found == SEVERAL;
        }
        if (has[0] && has[1]) {
            check_options(b, a, not_these, "a matrix, since its rows and its columns each have an axis");
            run_matrix(b, a);
        } else if (option(a, "--cols") != NULL) {
            if (match_axis(b, &ids[0], 1, &part, &other) == PARTIAL) die_strangers(b, path, words[0], &ids[0], part, ". For a new axis, give its name with --rows");
            die_usage(b->command, "--results %s: its rows ('%s' ...) are on no axis; say what they are with --rows", show(path), ids[0].n > 0 ? show(ids[0].id[0]) : "");
        } else {
            results_table(b, a, ids);
        }
    }
    free(base);
    b->text = NULL;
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
    strbuf line = {NULL, 0, 0};
    hierarchy *h;
    size_t i;
    int k, j;
    if (name == NULL) name = free_name(b, "hierarchy");
    if (*name == '\0') die_usage(b->command, "--hierarchy: the name is empty");
    need_free(b, a, name, "this one", "--name");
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
    put_text(&line, "a hierarchy ");
    put_name(&line, name);
    put_text(&line, " over ");
    put_name(&line, b->axes[no].name);
    say(b, "--hierarchy", &line);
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
        const old_field *o = &x->fields.old[k];
        if (o->kind == OLD_REF) die_usage(b->command, "--link: the field `%s.%s` refers to the axis `%s` already", show(x->name), show(name), show(b->axes[o->to].name));
        if (o->kind != OLD_TEXT && o->kind != OLD_ENUM) die_usage(b->command, "--link: the field `%s.%s` is neither text nor an enum", show(x->name), show(name));
        link_old(&x->fields, k, to);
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
        o = find_target(b, on->name, on->value, on->n);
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
static void drop_known(const builder *b, frame *f, const axis *x)
{
    size_t j, n = 0;
    for (j = 0; j < f->n_col; j++) {
        if (x != b->axes && is_lineage_name(f->col[j].in_file)) f->col[n++] = f->col[j]; /* (split_taxonomy looks at its levels) */
        else if (field_like(&x->fields, f->col[j].name) != NULL) warn("%s: the metadata '%s' are left out, because `%s` has a field of that name already", f->path, show(f->col[j].name), show(x->name));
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
    found_side to[2];
    size_t part = 0, other = 0;
    int k;
    strbuf line = {NULL, 0, 0};
    store_option(b, a, m);
    memset(ids, 0, sizeof ids);
    memset(to, 0, sizeof to);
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
        to[0].axis = find_axis(b, cols, strlen(cols));
        if (to[0].axis < b->n_axes && count_known(b, &ids[0], to[0].axis) < ids[0].n) die_strangers(b, m->path, "features", &ids[0], to[0].axis, "");
        if (to[0].axis == b->n_axes) {
            need_free(b, a, cols, "the axis of the features", "--cols");
            to[0].axis = add_axis(b, cols, 1);
            to[0].is_new = 1;
        }
    } else {
        const long found = match_axis(b, &ids[0], 0, &part, &other);
        if (found == SEVERAL)
            die_usage(b->command, "--from %s: its features match several axes, `%s` and `%s`; say which with --cols", show(path), show(b->axes[part].name), show(b->axes[other].name));
        if (found == PARTIAL) die_strangers(b, m->path, "features", &ids[0], part, ". For a new axis, give its name with --cols");
        if (found == NONE_FOUND) to[0].axis = new_axis(b, a, m->name, "--cols"), to[0].is_new = 1;
        else to[0].axis = (size_t)found;
        if (to[0].is_new) b->axes[to[0].axis].is_feature = 1;
    }
    if (!b->axes[to[0].axis].is_feature) turn_axis(b, to, 0);
    to[1].is_new = first;
    for (k = 0; k < 2; k++) to[k].n = ids[k].n;
    bind_side(b, m, 0, &ids[0], to[0].axis, to[0].is_new);
    bind_side(b, m, 1, &ids[1], 0, first);
    put_text(&line, "a BIOM table, which becomes the matrix ");
    put_name(&line, m->name);
    put_text(&line, "; ");
    describe_side(b, &line, "its columns", &to[1]);
    put_text(&line, ", ");
    describe_side(b, &line, "its rows", &to[0]);
    samples_first(m);
    for (k = 0; k < 2; k++) prefix_frame(b, &meta[k], value_of(a, "--prefix"));
    if (json) {
        drop_known(b, &meta[0], &b->axes[0]);
        bind_frame(b, &meta[0], 0, 0);
    }
    drop_known(b, &meta[1], &b->axes[to[0].axis]);
    take_ranks(b, a, &meta[1], to[0].axis);
    bind_frame(b, &meta[1], to[0].axis, 0);
    biom_attributes(b, to[0].axis);
    say(b, path, &line);
    log_matrix(b, a, m);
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
        if (option(a, "--reencode") != NULL) die_usage(b->command, "--reencode goes with a folder that `moxi export --all --to FOLDER` wrote");
        if (!json && strcmp(path, "-") != 0 && !is_classic_biom(b, path))
            die_usage(b->command, "--from %s: this is neither a BIOM table (JSON, or text whose header begins with `#OTU ID`) nor a folder with a file manifest.tsv. Read a plain table with --features or --metadata", show(path));
        need_free(b, a, name, "this one", "--name");
        run_biom(b, a, name, json);
        return;
    }
    for (i = 0; i < sizeof FOR_BIOM / sizeof FOR_BIOM[0]; i++)
        if (option(a, FOR_BIOM[i]) != NULL) die_usage(b->command, "--from %s: %s is for a BIOM table, and this is a folder, which says everything itself", show(path), FOR_BIOM[i]);
    if (option(a, "--reencode") != NULL) {
        if (b->adding || n_actions > 1) die_usage(b->command, "--reencode makes the same file again, so --from must be the only action of `moxi create`");
        if (option(a, "--prefix") != NULL) die_usage(b->command, "--reencode makes the same file again, and --prefix gives its fields other names");
        b->reencode = 1;
    }
    b->prefix = value_of(a, "--prefix");
    read_folder(b, path);
    b->prefix = NULL;
    put_text(&line, "a folder with ");
    put_count(&line, b->n_axes - n_axes);
    put_text(&line, b->n_axes - n_axes == 1 ? " new axis, " : " new axes, ");
    put_count(&line, b->n_mats - n_mats);
    put_text(&line, b->n_mats - n_mats == 1 ? " matrix and " : " matrices and ");
    put_count(&line, b->n_trees - n_trees);
    put_text(&line, b->n_trees - n_trees == 1 ? " tree" : " trees");
    say(b, path, &line);
    log_action(b, a, path, "folder");
    log_end(b);
}

static void run_history(builder *b, const action *a)
{
    frame f;
    if (b->adding) die_usage(b->command, "--history is for `moxi create`; `add` writes a step of its own, and the --step- options say more about it");
    if (b->history.n > 0) die_usage(b->command, "--history %s: the history is given twice", show(a->self->value[0]));
    read_frame(b, a->self->value[0], FRAME_HISTORY, &f);
    set_types(b, a, &f);
    read_history(b, &f);
}

static int run(const char *command, int argc, char **argv, int adding)
{
    builder b;
    cmdline l;
    action *act, all;
    size_t n, i, k, n_axes;
    const char *to;

    split_line(&l, command, argc, argv);
    builder_init(&b);
    b.command = command;
    b.adding = adding;
    memset(&all, 0, sizeof all);
    if (l.n_operands > 0 && l.operand[0][0] == '-' && l.operand[0][1] != '\0') die_usage(command, "the file comes first, as in `moxi %s study.moxi --features counts.tsv`, and '%s' is none", command, show(l.operand[0]));
    if (l.n_operands > 1) die_usage(command, "unexpected argument '%s' after the file; an action begins with two dashes, as --features does", show(l.operand[1]));
    if (l.n_operands == 0) die_usage(command, "no file given; it comes first, as in `moxi %s study.moxi --features counts.tsv`", command);
    to = l.operand[0];
    act = read_actions(command, l.flags, l.n_flags, &n, &all);
    if (n == 0) die_usage(command, adding ? "nothing to add; the actions are --features, --metadata, --tree, --results, --hierarchy, --link, --attr and --from"
                                          : "no action; the first must supply the samples, with --features, --metadata or --from");
    if (!adding && (act[0].kind & (FEATURES | METADATA | FROM)) == 0)
        die_usage(command, "the first action must supply the samples, with --features, --metadata or --from, and here it is %s %s", act[0].self->name, show(act[0].self->value[0]));
    if (adding && strcmp(to, "-") == 0) die_usage(command, "standard input cannot be added to; name a file");
    if (adding && !is_input(to)) die("%s: there is no such file; `moxi create` makes a new one", to);
    if (!adding && strcmp(to, "-") != 0 && is_input(to)) die("%s: the file exists already; `moxi add` adds to it, or remove it first", to);
    for (i = 0; i < all.n_opt; i++) command_option(&b, &all.opt[i]);
    if (adding) open_old(&b, to);

    for (i = 0; i < n; i++) {
        const action *a = &act[i];
        const tally was = count_objects(&b);
        const char *sep = value_of(a, "--sep");
        b.sep = sep != NULL ? parse_separator(command, sep) : 0;
        b.quotes = option(a, "--no-quotes") == NULL;
        b.keep_nan = option(a, "--keep-nan") != NULL;
        b.prune = b.underscores = 0;
        b.node_labels = MOXI_LABELS_AUTO;
        b.tags = read_tags(&b, a);
        n_axes = b.n_axes;
        switch (a->kind) {
        case FEATURES:
            check_kind(&b, a);
            run_matrix(&b, a);
            break;
        case METADATA: run_metadata(&b, a); break;
        case RESULTS: run_results(&b, a); break;
        case TREE: run_tree(&b, a); break;
        case HIERARCHY: run_hierarchy(&b, a); break;
        case LINK: run_link(&b, a); break;
        case ATTR: run_attr(&b, a); break;
        case FROM: run_from(&b, a, n); break;
        default: run_history(&b, a); break;
        }
        tag_new(&b, &was);
        b.tags = NULL;
        for (k = n_axes; k < b.n_axes; k++) b.axes[k].no_refs = option(a, "--no-refs") != NULL;
    }
    settle_refs(&b, to);
    print_said(&b);
    build_file(&b, to);
    if (b.verbose && b.notes.n > 0) fputs(b.notes.p, stderr);
    for (k = 0; k < n; k++) free(act[k].opt);
    free(act);
    free(all.opt);
    free(l.flags);
    return 0;
}

int cmd_create(int argc, char **argv) { return run("create", argc, argv, 0); }
int cmd_add(int argc, char **argv) { return run("add", argc, argv, 1); }
