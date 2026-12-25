/*
 * moxi_results - how results are kept in a moxi file: an example, and a test.
 *
 * usage: moxi_results OUT
 *
 * It begins with a small study in memory (samples, features, counts) and adds, one
 * after the other, what an analysis makes of it:
 *
 *   distances between the samples     a symmetric matrix over the axis of the samples
 *   an ordination                     an axis of role "other", with an entry for each
 *                                     component; a matrix of samples by components; and the
 *                                     share of the variance as a field of that axis
 *   a table of tests                  an axis of role "other", with an entry for each row of
 *                                     the table; its columns are fields. One of them is a
 *                                     ref that says which feature the row is about
 *   a dendrogram of the samples       a tree over their axis
 *   what was done                     one more row in the history for each step
 *
 * Every step makes a new dataset that shares its arrays with the one before. At the end the
 * last one is written, read again, and the results are looked up in it as a program would
 * that knows nothing but the format.
 */
#include "moxi.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NS 4 /* samples */
#define NF 3 /* features */

static void die(const char *what, const char *why)
{
    fprintf(stderr, "moxi_results: %s: %s\n", what, why);
    exit(1);
}

#define W(expr)                                                            \
    do {                                                                   \
        if ((expr) != MOXI_OK) die(#expr, moxi_writer_errmsg(w));          \
    } while (0)
#define R(file, expr)                                                      \
    do {                                                                   \
        if ((expr) != MOXI_OK) die(#expr, moxi_errmsg(file));              \
    } while (0)

/* ---- small helpers ---------------------------------------------------------- */

static uint32_t texts(moxi_writer *w, const char *const *s, uint64_t n)
{
    uint32_t a;
    W(moxi_add_strings(w, s, NULL, n, &a));
    return a;
}

static uint32_t numbers(moxi_writer *w, const double *x, uint64_t n)
{
    moxi_values v;
    uint32_t a;
    memset(&v, 0, sizeof v);
    v.data = x;
    v.type = MOXI_FLOAT64;
    W(moxi_add_values(w, &v, n, MOXI_L_NONE, 0, &a));
    return a;
}

static void text_attr(moxi_writer *w, uint8_t kind, uint32_t owner, const char *key, const char *value)
{
    W(moxi_add_attr(w, kind, owner, key, strlen(key), texts(w, &value, 1), 1));
}

static void field(moxi_writer *w, uint32_t axis, const char *name, uint32_t array)
{
    W(moxi_add_field(w, MOXI_OWNER_AXIS, axis, name, strlen(name), array, MOXI_NONE, NULL));
}

static uint32_t matrix(moxi_writer *w, const char *name, uint32_t col_axis, uint64_t n_cols, const double *x, int symmetric)
{
    moxi_matrix_spec ms;
    moxi_cells c;
    uint32_t no;
    memset(&ms, 0, sizeof ms);
    ms.name = name;
    ms.name_len = strlen(name);
    ms.col_axis = col_axis;
    ms.row_map = ms.col_map = MOXI_NONE;
    ms.n_rows = NS;
    ms.n_cols = n_cols;
    ms.symmetric = symmetric;
    memset(&c, 0, sizeof c);
    c.values.data = x;
    c.values.type = MOXI_FLOAT64;
    W(moxi_write_matrix(w, &ms, &c, &no));
    return no;
}

/* ---- steps ------------------------------------------------------------------ */

/* The history has one array for each column, so a row more means new columns: those of the
 * dataset so far are left out, and added again with one more element. */
enum { N_COLS = 4 };
static const char *const HISTORY[N_COLS] = {"tool", "version", "action", "parameters"};

/* Starts a dataset that is `from`, and adds a row to its history. */
static moxi_writer *begin_step(moxi_file *from, const char *action, const char *parameters)
{
    const char *const row[N_COLS] = {"moxi_results", "1.0", action, parameters};
    moxi_writer *w;
    moxi_change ch;
    moxi_object old[N_COLS];
    moxi_array a[N_COLS];
    int k;
    uint32_t n_rows = 0;
    memset(&ch, 0, sizeof ch);
    memset(a, 0, sizeof a);
    if (moxi_writer_open_dataset(NULL, &w) != MOXI_OK) die("open_dataset", "no memory");
    for (k = 0; k < N_COLS && from != NULL; k++) {
        moxi_field f;
        old[k].kind = MOXI_OWNER_FIELD;
        old[k].number = moxi_find_field(from, MOXI_OWNER_HISTORY, 0, HISTORY[k], strlen(HISTORY[k]));
        if (moxi_get_field(from, old[k].number, &f) != MOXI_OK) die("history", "a column is missing");
        R(from, moxi_read_array(from, f.array, &a[k]));
        n_rows = (uint32_t)a[k].length;
        ch.n_drop++;
    }
    ch.drop = old;
    if (from != NULL) W(moxi_add_dataset(w, from, &ch));
    for (k = 0; k < N_COLS; k++) {
        const char **s = (const char **)calloc(n_rows + 1, sizeof *s);
        uint64_t *len = (uint64_t *)calloc(n_rows + 1, sizeof *len);
        uint32_t i, no;
        if (s == NULL || len == NULL) die("history", "no memory");
        for (i = 0; i < n_rows; i++) {
            moxi_str t;
            moxi_array_string(&a[k], i, &t);
            s[i] = t.ptr;
            len[i] = t.len;
        }
        s[n_rows] = row[k];
        len[n_rows] = strlen(row[k]);
        W(moxi_add_strings(w, s, len, n_rows + 1, &no));
        W(moxi_add_field(w, MOXI_OWNER_HISTORY, 0, HISTORY[k], strlen(HISTORY[k]), no, MOXI_NONE, NULL));
        free((void *)s);
        free(len);
        if (from != NULL) moxi_free_array(from, &a[k]);
    }
    return w;
}

/* Ends a step: the new dataset takes the place of the old one. */
static void end_step(moxi_writer *w, moxi_file **data)
{
    moxi_file *old = *data;
    W(moxi_writer_finish_dataset(w, data));
    moxi_writer_close(w);
    moxi_close(old);
}

static const double COUNTS[NS * NF] = {10, 0, 30, 5, 5, 0, 0, 80, 20, 40, 40, 20};

static void add_study(moxi_file **data)
{
    static const char *const samples[NS] = {"S1", "S2", "S3", "S4"}, *const features[NF] = {"asv1", "asv2", "asv3"};
    moxi_writer *w = begin_step(NULL, "import", "{}");
    moxi_matrix_spec ms;
    moxi_cells c;
    uint32_t no;
    W(moxi_add_axis(w, "sample", 6, MOXI_ROLE_SAMPLE, texts(w, samples, NS), NULL));
    W(moxi_add_axis(w, "asv", 3, MOXI_ROLE_FEATURE, texts(w, features, NF), NULL));
    memset(&ms, 0, sizeof ms);
    ms.name = "counts";
    ms.name_len = 6;
    ms.col_axis = 1;
    ms.row_map = ms.col_map = MOXI_NONE;
    ms.n_rows = NS;
    ms.n_cols = NF;
    memset(&c, 0, sizeof c);
    c.values.data = COUNTS;
    c.values.type = MOXI_FLOAT64;
    c.values.store = MOXI_INTEGER; /* they are counts, held as doubles */
    W(moxi_write_matrix(w, &ms, &c, &no));
    text_attr(w, MOXI_OWNER_MATRIX, no, "value_type", "count");
    text_attr(w, MOXI_OWNER_FILE, 0, "default", "counts"); /* there will be other matrices */
    end_step(w, data);
}

static double D[NS * NS];

static void add_distances(moxi_file **data)
{
    moxi_writer *w = begin_step(*data, "beta_div", "{\"method\": \"bray_curtis\"}");
    uint32_t no;
    int i, k, j;
    for (i = 0; i < NS; i++)
        for (k = 0; k < NS; k++) {
            double diff = 0, sum = 0;
            for (j = 0; j < NF; j++) {
                diff += fabs(COUNTS[i * NF + j] - COUNTS[k * NF + j]);
                sum += COUNTS[i * NF + j] + COUNTS[k * NF + j];
            }
            D[i * NS + k] = diff / sum;
        }
    no = matrix(w, "bray", 0, NS, D, 1);
    text_attr(w, MOXI_OWNER_MATRIX, no, "value_type", "distance");
    text_attr(w, MOXI_OWNER_MATRIX, no, "method", "bray_curtis");
    end_step(w, data);
}

static void add_ordination(moxi_file **data)
{
    static const char *const components[2] = {"PC1", "PC2"};
    /* the numbers do not matter here */
    static const double scores[NS * 2] = {-0.31, 0.12, -0.25, -0.33, 0.51, 0.09, 0.05, 0.12}, share[2] = {0.64, 0.21};
    moxi_writer *w = begin_step(*data, "pcoa", "{\"distances\": \"bray\"}");
    uint32_t axis, no;
    W(moxi_add_axis(w, "pcoa", 4, MOXI_ROLE_OTHER, texts(w, components, 2), &axis));
    text_attr(w, MOXI_OWNER_AXIS, axis, "feature_type", "component");
    field(w, axis, "variance_explained", numbers(w, share, 2));
    no = matrix(w, "pcoa", axis, 2, scores, 0);
    text_attr(w, MOXI_OWNER_MATRIX, no, "value_type", "coordinate");
    text_attr(w, MOXI_OWNER_MATRIX, no, "method", "pcoa");
    end_step(w, data);
}

static void add_tests(moxi_file **data)
{
    static const char *const rows[2] = {"asv2", "asv3"}; /* asv1 was not tested */
    static const uint32_t about[2] = {1, 2};
    static const double p[2] = {0.03, 0.4}, statistic[2] = {12, 7};
    moxi_writer *w = begin_step(*data, "da_wilcoxon", "{\"groups\": \"site\"}");
    moxi_values v;
    uint32_t axis, a;
    W(moxi_add_axis(w, "wilcoxon", 8, MOXI_ROLE_OTHER, texts(w, rows, 2), &axis));
    text_attr(w, MOXI_OWNER_AXIS, axis, "description", "Wilcoxon rank sum tests, one for each feature");
    memset(&v, 0, sizeof v);
    v.data = about;
    v.type = MOXI_UINT32;
    W(moxi_add_values(w, &v, 2, MOXI_L_REF, 1, &a));
    field(w, axis, "feature", a);
    field(w, axis, "statistic", numbers(w, statistic, 2));
    field(w, axis, "p_value", numbers(w, p, 2));
    end_step(w, data);
}

static void add_dendrogram(moxi_file **data)
{
    /* ((S1,S2):h1,(S3,S4):h2) */
    static const uint32_t parent[NS + 3] = {4, 4, 5, 5, 6, 6, MOXI_NONE};
    static const double height[NS + 3] = {0.25, 0.25, 0.3, 0.3, 0.15, 0.1, 0};
    moxi_writer *w = begin_step(*data, "hclust", "{\"distances\": \"bray\", \"linkage\": \"average\"}");
    moxi_tree_spec t;
    moxi_values v;
    uint32_t no;
    memset(&t, 0, sizeof t);
    t.name = "bray_average";
    t.name_len = 12;
    t.rooted = 1;
    t.n_nodes = NS + 3;
    t.label_array = t.support_array = MOXI_NONE;
    memset(&v, 0, sizeof v);
    v.data = parent;
    v.type = v.store = MOXI_UINT32;
    W(moxi_add_values(w, &v, NS + 3, MOXI_L_NONE, 0, &t.parent_array));
    t.length_array = numbers(w, height, NS + 3);
    W(moxi_add_tree(w, &t, &no));
    text_attr(w, MOXI_OWNER_TREE, no, "method", "average");
    end_step(w, data);
}

/* ---- reading them again ------------------------------------------------------- */

static int attr_is(moxi_file *f, uint8_t kind, uint32_t owner, const char *key, const char *value)
{
    moxi_attr t;
    moxi_array a;
    moxi_str s;
    int same;
    if (moxi_get_attr(f, moxi_find_attr(f, kind, owner, key, strlen(key)), &t) != MOXI_OK) return 0;
    R(f, moxi_read_array(f, t.array, &a));
    same = moxi_array_string(&a, 0, &s) == MOXI_OK && s.len == strlen(value) && memcmp(s.ptr, value, s.len) == 0;
    moxi_free_array(f, &a);
    return same;
}

#define NEED(cond) \
    if (!(cond)) die("reading the results", #cond)

static void look_up(moxi_file *f)
{
    moxi_info n;
    uint32_t i, k, m = 0, distances = 0, ordinations = 0, tables = 0;
    moxi_get_info(f, &n);
    NEED(moxi_default_matrix(f, &m) == MOXI_OK && m == 0);
    for (i = 0; i < n.n_matrices; i++) {
        moxi_matrix x;
        moxi_dense d;
        double cells[NS * NS];
        moxi_get_matrix(f, i, &x);
        memset(&d, 0, sizeof d);
        d.type = MOXI_FLOAT64;
        d.data = cells;
        if (attr_is(f, MOXI_OWNER_MATRIX, i, "value_type", "distance")) {
            distances++;
            NEED(x.row_axis == 0 && x.col_axis == 0 && (x.flags & MOXI_MATRIX_SYMMETRIC) != 0);
            R(f, moxi_read_matrix_dense(f, i, 0, MOXI_ALL, &d));
            NEED(memcmp(cells, D, sizeof cells) == 0);
        } else if (attr_is(f, MOXI_OWNER_MATRIX, i, "value_type", "coordinate")) {
            ordinations++;
            NEED(attr_is(f, MOXI_OWNER_AXIS, x.col_axis, "feature_type", "component"));
            NEED(moxi_find_field(f, MOXI_OWNER_AXIS, x.col_axis, "variance_explained", 18) != MOXI_NONE);
        }
    }
    for (i = 0; i < n.n_axes; i++) { /* a table about features has a ref to them */
        uint32_t first, count;
        moxi_axis x;
        moxi_get_axis(f, i, &x);
        moxi_fields_of(f, MOXI_OWNER_AXIS, i, &first, &count);
        for (k = first; k < first + count && x.role == MOXI_ROLE_OTHER; k++) {
            moxi_field c;
            moxi_array_info a;
            moxi_get_field(f, k, &c);
            moxi_get_array(f, c.array, &a);
            tables += a.logical == MOXI_L_REF && a.logical_param == 1;
        }
    }
    NEED(distances == 1 && ordinations == 1 && tables == 1 && n.n_trees == 1);
    {
        moxi_field c;
        moxi_array_info a;
        moxi_get_field(f, moxi_find_field(f, MOXI_OWNER_HISTORY, 0, "action", 6), &c);
        moxi_get_array(f, c.array, &a);
        NEED(a.length == 5);
    }
}

int main(int argc, char **argv)
{
    moxi_file *data = NULL, *f = NULL;
    moxi_writer_options o;
    moxi_writer *w;
    char err[256] = "";
    if (argc != 2) {
        fprintf(stderr, "usage: moxi_results OUT\n");
        return 2;
    }
    add_study(&data);
    add_distances(&data);
    add_ordination(&data);
    add_tests(&data);
    add_dendrogram(&data);
    look_up(data);

    moxi_writer_options_init(&o);
    o.validate = 1;
    o.errbuf = err;
    o.errbuf_size = sizeof err;
    if (moxi_writer_open_path(argv[1], &o, &w) != MOXI_OK) die(argv[1], err);
    W(moxi_add_dataset(w, data, NULL));
    W(moxi_set_file_writer(w, "moxi_results 1.0 (moxi-c " MOXI_LIBRARY_VERSION ")"));
    W(moxi_writer_finish(w));
    moxi_writer_close(w);
    moxi_close(data);

    if (moxi_open_path(argv[1], NULL, &f) != MOXI_OK) die(argv[1], "cannot open it");
    look_up(f);
    moxi_close(f);
    printf("wrote %s\n", argv[1]);
    return 0;
}
