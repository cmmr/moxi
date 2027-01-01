/*
 * create.c - `moxi create` and `moxi add`: the options. See build.c for what is done with
 * the files, attrs.c for attributes, and folder.c for --from.
 *
 * SPDX-License-Identifier: MIT
 */
#include "build.h"

#include <stdlib.h>
#include <string.h>

/* An option that names an object, kept until all options are read. */
typedef struct request {
    char kind;
    const char *option, *text;
} request;

enum {
    R_AXIS = 'a',
    R_MATRIX = 'm',
    R_STORE = 'w',
    R_SAMPLES = 's',
    R_FEATURES = 'f',
    R_LEVELS = 'l',
    R_RANKS = 'r',
    R_ROWS = 'x',
    R_COLS = 'y',
    R_HIERARCHY = 'h',
    R_TREE = 't',
    R_ROOTED = 'o',
    R_UNROOTED = 'u',
    R_SUBJECTS = 'j',
    R_TABLE = 'b',
    R_KEY = 'k'
};

/* The hash of a moxi file that an option names, after checking it. */
static const char *hash_of(builder *b, const char *option, const char *path)
{
    char hash[65];
    moxi_info info;
    moxi_file *f = open_moxi(path);
    if (moxi_verify_sha256(f) != MOXI_OK) die("%s: %s", option, moxi_errmsg(f));
    moxi_get_info(f, &info);
    moxi_sha256_text(info.sha256, hash);
    moxi_close(f);
    return KEEP(b, hash);
}

/* The options of `moxi add` for its row in the history. */
static void step_option(builder *b, const char *opt, const char *value)
{
    if (!utf8_ok(value, strlen(value))) die_usage(b->command, "%s: the text is not valid UTF-8", opt);
    if (strcmp(opt, "--step-citation") == 0) {
        GROW(b->citations, b->cap_citations, b->n_citations + 1);
        b->citations[b->n_citations++] = value;
    } else if (strcmp(opt, "--step-input") == 0) {
        GROW(b->inputs, b->cap_inputs, b->n_inputs + 1);
        b->inputs[b->n_inputs++] = hash_of(b, opt, value);
    } else if (strcmp(opt, "--step-environment") == 0) {
        if (b->environment != NULL) die_usage(b->command, "%s is given twice", opt);
        b->environment = value;
    } else {
        double v;
        const int kind = parse_number(value, &v);
        if (b->duration != NULL) die_usage(b->command, "%s is given twice", opt);
        if ((kind != NUM_INT && kind != NUM_REAL) || v < 0) die_usage(b->command, "%s needs a number of seconds, not '%s'", opt, show(value));
        b->duration = (double *)cli_alloc(1, sizeof *b->duration);
        *b->duration = v;
    }
}

/* ---- names on the command line -------------------------------------------- */

/* --axis NAME[:KIND][=FILE], where KIND is feature, other or, to rename the first axis, sample */
static void axis_option(builder *b, const char *text, const char **path)
{
    const char *eq = strchr(text, '=');
    size_t len = eq != NULL ? (size_t)(eq - text) : strlen(text);
    const char *colon = (const char *)memchr(text, ':', len);
    char *name = keep(b, text, colon != NULL ? (size_t)(colon - text) : len), *word = NULL;
    int is_feature = 1, is_sample = 0;
    size_t no;
    *path = eq != NULL ? eq + 1 : NULL;
    if (name[0] == '\0' || (eq != NULL && eq[1] == '\0')) die_usage(b->command, "--axis needs NAME, NAME:KIND or NAME:KIND=FILE, not '%s'", show(text));
    if (colon != NULL) {
        word = keep(b, colon + 1, (size_t)(text + len - colon - 1));
        is_feature = strcmp(word, "feature") == 0;
        is_sample = strcmp(word, "sample") == 0;
        if (!is_feature && !is_sample && strcmp(word, "other") != 0) die_usage(b->command, "--axis: '%s' is not one of feature, other and sample", show(word));
    }
    no = find_axis(b, name, strlen(name));
    if (is_sample) {
        if (b->adding) die_usage(b->command, "the axis of the samples keeps its name, '%s'", show(b->axes[0].name));
        if (no < b->n_axes && no != 0) die_usage(b->command, "two axes are called '%s'", show(name));
        b->axes[0].name = name;
        return;
    }
    if (no == 0 && word == NULL) return; /* the samples, with a file */
    if (no < b->n_axes) die_usage(b->command, "two axes are called '%s'", show(name));
    add_axis(b, name, is_feature);
}

/* --matrix NAME[:AXIS]=FILE or NAME:ROWS,COLUMNS=FILE */
static void matrix_option(builder *b, const char *text)
{
    const char *eq = strchr(text, '='), *colon, *comma = NULL;
    char *name;
    matrix *m;
    size_t row_axis = 0, col_axis;
    if (eq == NULL || eq == text || eq[1] == '\0')
        die_usage(b->command, "--matrix needs NAME=FILE, NAME:AXIS=FILE or NAME:ROWS,COLUMNS=FILE, not '%s'", show(text));
    colon = (const char *)memchr(text, ':', (size_t)(eq - text));
    if (colon == text || (colon != NULL && colon + 1 == eq)) die_usage(b->command, "--matrix needs a name on both sides of ':'");
    name = keep(b, text, (size_t)((colon != NULL ? colon : eq) - text));
    if (find_matrix(b, name, strlen(name)) < b->n_mats || ids_find(&b->old_mats, name) != CLI_NONE) die_usage(b->command, "two matrices are called '%s'", show(name));
    if (colon != NULL) comma = (const char *)memchr(colon, ',', (size_t)(eq - colon));
    if (comma != NULL) {
        if (comma == colon + 1 || comma + 1 == eq) die_usage(b->command, "--matrix needs an axis on both sides of ','");
        row_axis = add_axis(b, keep(b, colon + 1, (size_t)(comma - colon - 1)), 1);
        col_axis = add_axis(b, keep(b, comma + 1, (size_t)(eq - comma - 1)), 1);
    } else {
        col_axis = add_axis(b, colon != NULL ? keep(b, colon + 1, (size_t)(eq - colon - 1)) : name, 1);
        if (col_axis == 0) die_usage(b->command, "the name `%s` is taken by the axis of the samples; use NAME:AXIS=FILE", show(b->axes[0].name));
    }
    m = add_matrix(b, name, eq + 1, row_axis, col_axis);
    m->two_axes = comma != NULL;
    m->flip = comma == NULL;
}

/* --table NAME=FILE: the name; *path is the file. */
static char *table_name(builder *b, const char *text, const char **path)
{
    const char *eq = strchr(text, '=');
    if (eq == NULL || eq == text || eq[1] == '\0') die_usage(b->command, "--table needs NAME=FILE, not '%s'", show(text));
    *path = eq + 1;
    return keep(b, text, (size_t)(eq - text));
}

static void table_option(builder *b, const char *text)
{
    const char *path;
    char *name = table_name(b, text, &path);
    if (find_axis(b, name, strlen(name)) < b->n_axes) die_usage(b->command, "two axes are called '%s'", show(name));
    add_axis(b, name, 0);
}

/* The axis for --subjects: that of the subjects of the file that is added to, or `subject`. */
static size_t subjects_axis(builder *b)
{
    int several;
    const size_t found = axis_of_subjects(b, 0, &several);
    if (several) die_usage(b->command, "--subjects: there are several axes of subjects; use --features AXIS=FILE for each");
    if (found < b->n_axes) return found;
    if (find_axis(b, "subject", 7) < b->n_axes) die_usage(b->command, "--subjects: the axis `subject` is that of the samples or of features; use --table NAME=FILE");
    return add_axis(b, "subject", 0);
}

/* --subject-key [AXIS=]COLUMN and the like. AXIS= alone: that axis has no such key. */
static void key_option(builder *b, const char *option, const char *text)
{
    const char *eq = strchr(text, '=');
    const size_t no = eq != NULL ? find_axis(b, text, (size_t)(eq - text)) : b->n_axes;
    char key[16];
    size_t i;
    snprintf(key, sizeof key, "%s", option + 2);
    for (i = 0; key[i] != '\0'; i++)
        if (key[i] == '-') key[i] = '_';
    if (no < b->n_axes) text = eq + 1;
    if (*text == '\0') {
        if (no == b->n_axes) die_usage(b->command, "%s needs the name of a column", option);
        text = NULL;
    }
    attr_axis_text(b, option, no < b->n_axes ? b->axes[no].name : NULL, key, text);
}

/* The only feature axis, for options that leave the axis out; or the only one besides that
 * of the samples. */
static size_t only_axis(const builder *b, const char *option)
{
    size_t i, n = 0, found = 1;
    for (i = 0; i < b->n_axes; i++)
        if (b->axes[i].is_feature) n++, found = i;
    if (n != 1 && b->n_axes != 2)
        die_usage(b->command, n == 0 ? "%s needs a matrix with a feature axis" : "%s: there are several feature axes; use AXIS=...", option);
    return found;
}

/* Splits [AXIS=]REST. When name is not NULL, AXIS may be AXIS:NAME. */
static size_t split_axis(builder *b, const char *option, const char *text, const char **rest, const char **name)
{
    const char *eq = strchr(text, '=');
    *rest = text;
    if (eq != NULL) {
        size_t no = find_axis(b, text, (size_t)(eq - text));
        const char *colon = (const char *)memchr(text, ':', (size_t)(eq - text));
        if (no == b->n_axes && name != NULL && colon != NULL && colon + 1 < eq) {
            no = find_axis(b, text, (size_t)(colon - text));
            if (no < b->n_axes) *name = keep(b, colon + 1, (size_t)(eq - colon - 1));
        }
        if (no < b->n_axes) {
            *rest = eq + 1;
            return no;
        }
        if (b->n_axes > 2) die_usage(b->command, "%s: there is no axis '%s'", option, show_n(text, (size_t)(eq - text)));
        /* (A file's name may have a '='; one that is no file is an axis that is not there.) */
        if (!is_input(text)) die_usage(b->command, "%s: there is no axis '%s'", option, show_n(text, (size_t)(eq - text)));
    }
    return only_axis(b, option);
}

/* Splits NAME=REST, where NAME is a matrix. */
static matrix *split_matrix(builder *b, const char *option, const char *text, const char **rest)
{
    const char *eq = strchr(text, '=');
    size_t no = eq != NULL ? find_matrix(b, text, (size_t)(eq - text)) : 0;
    if (eq == NULL) {
        if (b->n_mats != 1) die_usage(b->command, "%s needs MATRIX=..., not '%s'", option, show(text));
        *rest = text;
        return &b->mats[0];
    }
    if (no == b->n_mats) die_usage(b->command, "%s: there is no matrix '%s'", option, show_n(text, (size_t)(eq - text)));
    *rest = eq + 1;
    return &b->mats[no];
}

/* The part of a list up to the next comma. Returns 0 after the last one. */
static int next_word(const char **list, const char **word, size_t *len)
{
    if (*list == NULL) return 0;
    *word = *list;
    *len = strcspn(*list, ",");
    *list = (*word)[*len] == ',' ? *word + *len + 1 : NULL;
    return 1;
}

/* --store [MATRIX=]WORD,... */
static void store_option(builder *b, const char *text)
{
    const char *list, *word;
    size_t len;
    matrix *m = split_matrix(b, "--store", text, &list);
    while (next_word(&list, &word, &len)) {
        char *w = keep(b, word, len), err[256];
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

/* --hierarchy [AXIS:]NAME=LEVEL[(CONFIDENCE)],... */
static void hierarchy_option(builder *b, const char *text)
{
    const char *eq = strchr(text, '='), *s, *name = text;
    size_t axis_no = b->n_axes, i;
    hierarchy *h;
    if (eq == NULL || eq == text || eq[1] == '\0') die_usage(b->command, "--hierarchy needs [AXIS:]NAME=COLUMN,..., not '%s'", show(text));
    for (i = 0; text + i < eq; i++) /* the axis is a name that exists, up to a colon */
        if (text[i] == ':' && (axis_no = find_axis(b, text, i)) < b->n_axes) break;
    if (axis_no < b->n_axes) name = text + i + 1;
    else axis_no = only_axis(b, "--hierarchy");
    name = keep(b, name, (size_t)(eq - name));
    for (i = 0; i < b->n_hiers; i++)
        if (b->hiers[i].axis == axis_no && strcmp(b->hiers[i].name, name) == 0) break;
    if (i < b->n_hiers || (b->axes[axis_no].levels != NULL && strcmp(name, "taxonomy") == 0))
        die_usage(b->command, "two hierarchies over '%s' are called '%s'", show(b->axes[axis_no].name), show(name));
    h = add_hierarchy(b, axis_no, name);
    for (s = eq + 1; ; s++) {
        strbuf part[2] = {{NULL, 0, 0}, {NULL, 0, 0}};
        int in = 0;
        buf_put(&part[0], "", 0);
        buf_put(&part[1], "", 0);
        for (; *s != '\0' && *s != ','; s++) {
            if (*s == '(' && in == 0) in = 1;
            else if (*s == ')' && in == 1 && (s[1] == ',' || s[1] == '\0')) in = 2;
            else {
                if (*s == '\\' && s[1] != '\0') s++;
                buf_char(&part[in == 0 ? 0 : 1], *s);
            }
        }
        if (in == 1 || part[0].n == 0 || (in == 2 && part[1].n == 0))
            die_usage(b->command, "--hierarchy needs [AXIS:]NAME=COLUMN,... or COLUMN(CONFIDENCE),..., not '%s'", show(text));
        add_level(h, keep(b, part[0].p, part[0].n), in == 2 ? keep(b, part[1].p, part[1].n) : NULL);
        free(part[0].p);
        free(part[1].p);
        if (*s == '\0') break;
    }
}

/* Marks the matrices whose table has samples in rows. */
static void orient(builder *b, const char *list)
{
    const char *word;
    size_t i, len;
    if (list == NULL)
        for (i = 0; i < b->n_mats; i++) b->mats[i].flip = 0;
    while (next_word(&list, &word, &len)) {
        i = find_matrix(b, word, len);
        if (i == b->n_mats) die_usage(b->command, "--samples-in-rows: there is no matrix '%s'", show_n(word, len));
        if (b->mats[i].two_axes)
            die_usage(b->command, "--samples-in-rows: the axes of the matrix '%s' are given, so its table is read as it is", show(b->mats[i].name));
        b->mats[i].flip = 0;
    }
}

/* --rooted[=TREE,...] and --unrooted[=TREE,...] */
static void root_trees(builder *b, const char *option, const char *list, int rooted)
{
    const char *word;
    size_t i, len, n;
    if (b->n_trees == 0) die_usage(b->command, "%s: there is no tree", option);
    if (list == NULL) {
        for (i = 0; i < b->n_trees; i++) b->trees[i].rooted = rooted;
        return;
    }
    while (next_word(&list, &word, &len)) {
        for (i = n = 0; i < b->n_trees; i++) {
            const tree *t = &b->trees[i];
            const char *axis_name = b->axes[t->axis].name;
            size_t k = strlen(axis_name), l = strlen(t->name);
            if (len < k || memcmp(word, axis_name, k) != 0) continue;
            if (len > k && (word[k] != ':' || len != k + 1 + l || memcmp(word + k + 1, t->name, l) != 0)) continue;
            b->trees[i].rooted = rooted;
            n++;
        }
        if (n == 0) die_usage(b->command, "%s: there is no tree '%s'", option, show_n(word, len));
    }
}

static void tree_option(builder *b, const char *text)
{
    const char *path, *name = NULL;
    size_t no = split_axis(b, "--tree", text, &path, &name), i;
    if (name == NULL) name = "phylogeny";
    for (i = 0; i < b->n_trees; i++)
        if (b->trees[i].axis == no && strcmp(b->trees[i].name, name) == 0)
            die_usage(b->command, "two trees over '%s' are called '%s'; use AXIS:NAME=FILE", show(b->axes[no].name), show(name));
    add_tree(b, no, name, path);
}

static void compression_option(builder *b, const char *text)
{
    size_t n = strcspn(text, ":");
    double level = 0;
    if (strcmp(text, "none") == 0) {
        b->options.codec = MOXI_CODEC_NONE;
        return;
    }
    if (n != 4 || memcmp(text, "zstd", 4) != 0 ||
        (text[4] == ':' && (parse_number(text + 5, &level) != NUM_INT || level < 1 || level > 22)))
        die_usage(b->command, "'%s' is not a compression; use none, zstd or zstd:LEVEL, with a level from 1 to 22", show(text));
    b->options.codec = MOXI_CODEC_ZSTD;
    b->options.level = (int)level;
}

/* ---- the command --------------------------------------------------------- */

/* The requests of one kind, in the order in which they were made. */
static const request *next_request(const request *all, size_t n, size_t *at, char kind)
{
    while (*at < n)
        if (all[(*at)++].kind == kind) return &all[*at - 1];
    return NULL;
}

static void make_objects(builder *b, const request *reqs, size_t n, const char **axis_file)
{
    const request *q;
    size_t at, k = 0;
    for (at = 0; (q = next_request(reqs, n, &at, R_AXIS)) != NULL; k++) axis_option(b, q->text, &axis_file[k]);
    for (at = 0; (q = next_request(reqs, n, &at, R_MATRIX)) != NULL;) matrix_option(b, q->text);
}

/* The axes of related tables. */
static void make_tables(builder *b, const request *reqs, size_t n)
{
    const request *q;
    size_t at = 0;
    if (next_request(reqs, n, &at, R_SUBJECTS) != NULL) b->subjects = subjects_axis(b);
    for (at = 0; (q = next_request(reqs, n, &at, R_TABLE)) != NULL;) table_option(b, q->text);
}

static void set_keys(builder *b, const request *reqs, size_t n)
{
    const request *q;
    size_t at;
    for (at = 0; (q = next_request(reqs, n, &at, R_KEY)) != NULL;) key_option(b, q->option, q->text);
}

static void read_files(builder *b, const request *reqs, size_t n, const char **axis_file)
{
    const request *q;
    const char *rest;
    size_t at, no, k = 0;
    int pass;
    for (at = 0; (q = next_request(reqs, n, &at, R_AXIS)) != NULL; k++) {
        if (axis_file[k] == NULL) continue;
        no = find_axis(b, q->text, strcspn(q->text, ":="));
        read_axis_fields(b, axis_file[k], no);
    }
    for (at = 0; (q = next_request(reqs, n, &at, R_STORE)) != NULL;) store_option(b, q->text);
    for (k = 0; k < b->n_mats; k++) read_matrix(b, &b->mats[k]);
    for (at = 0; (q = next_request(reqs, n, &at, R_SAMPLES)) != NULL;) read_axis_fields(b, q->text, 0);
    for (at = 0; (q = next_request(reqs, n, &at, R_SUBJECTS)) != NULL;) read_axis_fields(b, q->text, b->subjects);
    for (at = 0; (q = next_request(reqs, n, &at, R_TABLE)) != NULL;) {
        const char *name = table_name(b, q->text, &rest);
        read_axis_fields(b, rest, find_axis(b, name, strlen(name)));
    }
    for (pass = 0; pass < 2; pass++) {
        char kind = pass == 0 ? R_LEVELS : R_RANKS;
        for (at = 0; (q = next_request(reqs, n, &at, kind)) != NULL;) {
            const char **to;
            no = split_axis(b, q->option, q->text, &rest, NULL);
            if (no == 0) die_usage(b->command, "a taxonomy belongs to a feature axis; use --hierarchy for the samples");
            to = pass == 0 ? &b->axes[no].levels : &b->axes[no].ranks;
            if (*to != NULL) die_usage(b->command, "%s is given twice for the axis '%s'", q->option, show(b->axes[no].name));
            *to = rest;
        }
    }
    for (at = 0; (q = next_request(reqs, n, &at, R_FEATURES)) != NULL;) {
        no = split_axis(b, "--features", q->text, &rest, NULL);
        if (no == 0) die_usage(b->command, "use --samples for the metadata of the samples");
        read_axis_fields(b, rest, no);
    }
    for (pass = 0; pass < 2; pass++)
        for (at = 0; (q = next_request(reqs, n, &at, pass == 0 ? R_ROWS : R_COLS)) != NULL;) {
            matrix *m = split_matrix(b, q->option, q->text, &rest);
            read_side_fields(b, rest, m, pass);
        }
    for (at = 0; (q = next_request(reqs, n, &at, R_HIERARCHY)) != NULL;) hierarchy_option(b, q->text);
    for (at = 0; (q = next_request(reqs, n, &at, R_TREE)) != NULL;) tree_option(b, q->text);
}

static int run_create(int argc, char **argv, int adding)
{
    static const struct {
        const char *option, *key;
    } TEXT_OPTIONS[] = {{"--title", "title"}, {"--description", "description"}, {"--identifier", "identifier"},
                        {"--data-license", "data_license"}, {"--data-owner", "data_owner"},
                        {"--data-citation", "data_citation"}, {"--file-author", "file_author"}};
    static const struct {
        const char *shorter, *option;
        char kind;
    } REQUESTS[] = {{"-m", "--matrix", R_MATRIX}, {"-s", "--samples", R_SAMPLES}, {"-f", "--features", R_FEATURES},
                    {"-t", "--tree", R_TREE}, {"", "--axis", R_AXIS}, {"", "--store", R_STORE},
                    {"", "--taxonomy", R_LEVELS}, {"", "--ranks", R_RANKS}, {"", "--matrix-rows", R_ROWS},
                    {"", "--matrix-cols", R_COLS}, {"", "--hierarchy", R_HIERARCHY}, {"", "--subjects", R_SUBJECTS},
                    {"", "--table", R_TABLE}, {"", "--subject-key", R_KEY}, {"", "--time-key", R_KEY}, {"", "--batch-key", R_KEY}};
    static const char *const NOT_TO_ADD[] = {"-o", "--output", "--from", "--reencode", "--history", "--derived-from"};
    static const char *const STEP_OPTIONS[] = {"--step-citation", "--step-input", "--step-environment", "--step-duration"};
    enum { N_STEP = sizeof STEP_OPTIONS / sizeof STEP_OPTIONS[0], N_TEXT = sizeof TEXT_OPTIONS / sizeof TEXT_OPTIONS[0], N_REQ = sizeof REQUESTS / sizeof REQUESTS[0] };
    args a = {adding ? "add" : "create", 0, 0, NULL, 0, NULL, {NULL, 0, 0}};
    builder b;
    const char *opt, *operand, *to = NULL, *table_path = NULL, *default_matrix = NULL, *folder = NULL, *history = NULL;
    const char *by_sample = NULL, *input = NULL, **tables = NULL, **axis_file;
    request *reqs = NULL;
    size_t n_tables = 0, cap_tables = 0, n_reqs = 0, cap_reqs = 0, i;
    int all_by_sample = 0, any_input = 0;
    int64_t us;

    builder_init(&b);
    b.command = a.command;
    add_axis(&b, "sample", 0);
    a.argc = argc;
    a.argv = argv;
    while ((opt = next_arg(&a, &operand)) != NULL || operand != NULL) {
        if (opt == NULL && adding) {
            if (to != NULL) die_usage(a.command, "one file at a time; use --matrix NAME=FILE for a table");
            to = operand;
            continue;
        }
        if (adding)
            for (i = 0; i < sizeof NOT_TO_ADD / sizeof NOT_TO_ADD[0]; i++)
                if (strcmp(opt, NOT_TO_ADD[i]) == 0) die_usage(a.command, "%s is for `moxi create`", opt);
        if (opt == NULL) {
            if (table_path != NULL) die_usage(a.command, "one plain TABLE at a time; use --matrix NAME=FILE for several");
            table_path = operand;
            input = "a table";
            continue;
        }
        for (i = 0; i < N_REQ && strcmp(opt, REQUESTS[i].option) != 0 && strcmp(opt, REQUESTS[i].shorter) != 0; i++) {}
        if (i < N_REQ) {
            GROW(reqs, cap_reqs, n_reqs + 1);
            reqs[n_reqs].kind = REQUESTS[i].kind;
            reqs[n_reqs].option = REQUESTS[i].option;
            if (adding || reqs[n_reqs].kind != R_KEY) input = REQUESTS[i].option;
            reqs[n_reqs++].text = arg_value(&a);
            continue;
        }
        for (i = 0; i < N_STEP && strcmp(opt, STEP_OPTIONS[i]) != 0; i++) {}
        if (i < N_STEP) {
            if (!adding) die_usage(a.command, "%s is for `moxi add`; the steps of a new file are the table of --history", opt);
            step_option(&b, STEP_OPTIONS[i], arg_value(&a));
            continue;
        }
        for (i = 0; i < N_TEXT && strcmp(opt, TEXT_OPTIONS[i].option) != 0; i++) {}
        if (i < N_TEXT) {
            attr_text(&b, TEXT_OPTIONS[i].option, TEXT_OPTIONS[i].key, arg_value(&a));
        } else if (strcmp(opt, "-o") == 0 || strcmp(opt, "--output") == 0) {
            to = arg_value(&a);
        } else if (strcmp(opt, "--from") == 0) {
            folder = arg_value(&a);
        } else if (strcmp(opt, "--no-wait") == 0) {
            b.options.lock = MOXI_LOCK_TRY;
        } else if (strcmp(opt, "--reencode") == 0) {
            b.reencode = 1;
        } else if (strcmp(opt, "--samples-in-rows") == 0) {
            if (a.inline_value != NULL) by_sample = arg_value(&a);
            else all_by_sample = 1;
        } else if (strcmp(opt, "--rooted") == 0 || strcmp(opt, "--unrooted") == 0) {
            GROW(reqs, cap_reqs, n_reqs + 1);
            reqs[n_reqs].kind = opt[2] == 'r' ? R_ROOTED : R_UNROOTED;
            reqs[n_reqs].option = input = opt[2] == 'r' ? "--rooted" : "--unrooted";
            reqs[n_reqs++].text = a.inline_value != NULL ? arg_value(&a) : NULL;
        } else if (strcmp(opt, "--node-labels") == 0) {
            const char *v = arg_value(&a);
            if (strcmp(v, "auto") == 0) b.node_labels = LABELS_AUTO;
            else if (strcmp(v, "name") == 0) b.node_labels = LABELS_NAME;
            else if (strcmp(v, "support") == 0) b.node_labels = LABELS_SUPPORT;
            else die_usage(a.command, "--node-labels needs auto, name or support, not '%s'", show(v));
            input = "--node-labels";
        } else if (strcmp(opt, "--history") == 0) {
            if (history != NULL) die_usage(a.command, "--history is given twice");
            history = arg_value(&a);
            input = "--history";
        } else if (strcmp(opt, "--default") == 0) {
            default_matrix = arg_value(&a);
            if (adding) input = "--default";
        } else if (strcmp(opt, "--type") == 0) {
            type_option(&b, arg_value(&a));
            input = "--type";
        } else if (strcmp(opt, "--attr") == 0) {
            attr_option(&b, arg_value(&a));
        } else if (strcmp(opt, "--attributes") == 0) {
            GROW(tables, cap_tables, n_tables + 1);
            tables[n_tables++] = arg_value(&a);
        } else if (strcmp(opt, "--derived-from") == 0) {
            attr_text(&b, "--derived-from", "derived_from", hash_of(&b, "--derived-from", arg_value(&a)));
        } else if (strcmp(opt, "--file-written") == 0) {
            b.written = arg_value(&a);
            if (!parse_datetime(b.written, 1, &us)) die_usage(a.command, "'%s' is not a time; use YYYY-MM-DDThh:mm:ssZ", show(b.written));
        } else if (strcmp(opt, "--compression") == 0) {
            compression_option(&b, arg_value(&a));
        } else if (strcmp(opt, "--chunk-cells") == 0) {
            const char *v = arg_value(&a);
            whole w;
            if (!parse_whole(v, &w) || w.neg || w.mag == 0) die_usage(a.command, "--chunk-cells needs a number of cells, not '%s'", show(v));
            b.options.chunk_entries = w.mag;
        } else if (strcmp(opt, "--sep") == 0) {
            b.sep = parse_separator(&a, arg_value(&a));
        } else if (strcmp(opt, "--no-quotes") == 0) {
            b.quotes = 0;
        } else if (strcmp(opt, "--strict") == 0) {
            b.strict = 1;
        } else if (strcmp(opt, "--prune-trees") == 0) {
            b.prune = 1;
        } else if (strcmp(opt, "--underscores-as-blanks") == 0) {
            b.underscores = 1;
        } else if (strcmp(opt, "--keep-nan") == 0) {
            b.keep_nan = 1;
        } else {
            die_usage(a.command, "unknown option '%s'", show(opt));
        }
    }
    if (to == NULL) die_usage(a.command, adding ? "no file given" : "no output file; use -o OUT.moxi");
    if (adding && input == NULL) die_usage(a.command, "nothing to add");
    if (adding) open_old(&b, to);
    if (folder != NULL && input != NULL)
        die_usage(a.command, "--from reads a whole dataset and does not go with %s; edit the files in the folder instead", input);
    if (b.reencode && folder == NULL) die_usage(a.command, "--reencode goes with --from");

    if (folder != NULL) {
        read_folder(&b, folder);
        set_keys(&b, reqs, n_reqs);
    } else {
        axis_file = (const char **)cli_alloc(n_reqs, sizeof *axis_file);
        make_objects(&b, reqs, n_reqs, axis_file);
        if (table_path != NULL) {
            if (b.n_mats > 0) die_usage(a.command, "use either a plain TABLE or --matrix, not both");
            add_matrix(&b, "matrix", table_path, 0, add_axis(&b, "feature", 1))->flip = 1;
        }
        make_tables(&b, reqs, n_reqs);
        set_keys(&b, reqs, n_reqs);
        for (i = 0; i < n_reqs; i++) any_input |= reqs[i].kind == R_SAMPLES || (reqs[i].kind == R_AXIS && strchr(reqs[i].text, '=') != NULL);
        if (b.n_mats == 0 && !any_input && !adding) die_usage(a.command, "no input; give a table or --samples");
        if (all_by_sample || by_sample != NULL) orient(&b, all_by_sample ? NULL : by_sample);
        if (default_matrix != NULL && find_matrix(&b, default_matrix, strlen(default_matrix)) == b.n_mats && ids_find(&b.old_mats, default_matrix) == CLI_NONE)
            die_usage(a.command, "--default: there is no matrix '%s'", show(default_matrix));
        read_files(&b, reqs, n_reqs, axis_file);
        if (history != NULL) read_history(&b, history);
        for (i = 0; i < n_reqs; i++)
            if (reqs[i].kind == R_ROOTED || reqs[i].kind == R_UNROOTED) root_trees(&b, reqs[i].option, reqs[i].text, reqs[i].kind == R_ROOTED);
    }
    for (i = 0; i < n_tables; i++) read_attrs_table(&b, tables[i], b.sep, b.quotes);
    if (default_matrix != NULL) attr_text(&b, "create: --default", "default", default_matrix);

    build_file(&b, to);
    free(a.name.p);
    return 0;
}

int cmd_create(int argc, char **argv) { return run_create(argc, argv, 0); }
int cmd_add(int argc, char **argv) { return run_create(argc, argv, 1); }
