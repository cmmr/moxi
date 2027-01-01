/*
 * test_datasets - datasets in memory: from files and back, built, derived.
 *
 * usage: test_datasets FILE...
 *
 * Everything runs with an allocator that counts, so that a leak fails here also
 * without a sanitizer.
 */
#include "moxi.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int n_checks = 0, n_failed = 0;
static const char *at_file = "";

#define CHECK(cond)                                                             \
    do {                                                                        \
        n_checks++;                                                             \
        if (!(cond)) {                                                          \
            n_failed++;                                                         \
            printf("FAIL %s:%d: %s %s\n", __FILE__, __LINE__, #cond, at_file);  \
        }                                                                       \
    } while (0)

#define CHECK_OK(expr)                                                                                    \
    do {                                                                                                  \
        int rc_ = (expr);                                                                                 \
        n_checks++;                                                                                       \
        if (rc_ != MOXI_OK) {                                                                             \
            n_failed++;                                                                                   \
            printf("FAIL %s:%d: %s -> %s %s\n", __FILE__, __LINE__, #expr, moxi_strerror(rc_), at_file);  \
        }                                                                                                 \
    } while (0)

/* ---- memory ---------------------------------------------------------------- */

static long heap_live = 0, heap_count = 0, heap_fail_at = -1;
static size_t heap_bytes = 0, heap_peak = 0;
#define HEAD 16 /* before each allocation: its size */

static void *heap_alloc(void *ctx, size_t n)
{
    uint8_t *p;
    (void)ctx;
    if (heap_count++ == heap_fail_at) return NULL;
    p = (uint8_t *)malloc(n + HEAD);
    if (p == NULL) exit(2);
    memcpy(p, &n, sizeof n);
    memset(p + HEAD, 0xA5, n < 4096 ? n : 4096);
    heap_live++;
    heap_bytes += n;
    if (heap_bytes > heap_peak) heap_peak = heap_bytes;
    return p + HEAD;
}

static void heap_release(void *ctx, void *p)
{
    size_t n;
    (void)ctx;
    heap_live--;
    memcpy(&n, (uint8_t *)p - HEAD, sizeof n);
    heap_bytes -= n;
    free((uint8_t *)p - HEAD);
}

static moxi_allocator heap(void)
{
    moxi_allocator a;
    a.alloc = heap_alloc;
    a.release = heap_release;
    a.ctx = NULL;
    return a;
}

typedef struct membuf {
    uint8_t *p;
    size_t n, cap;
} membuf;

static int mem_write(void *ctx, const void *buf, size_t n)
{
    membuf *m = (membuf *)ctx;
    if (m->n + n > m->cap) {
        m->cap = (m->n + n) * 2;
        m->p = (uint8_t *)realloc(m->p, m->cap);
        if (m->p == NULL) exit(2);
    }
    memcpy(m->p + m->n, buf, n);
    m->n += n;
    return 0;
}

static moxi_writer_options options(void)
{
    moxi_writer_options o;
    moxi_writer_options_init(&o);
    o.allocator = heap();
    return o;
}

static moxi_writer *file_writer(membuf *m, int codec)
{
    moxi_writer_options o = options();
    moxi_writer *w = NULL;
    moxi_sink sink;
    memset(m, 0, sizeof *m);
    sink.write = mem_write;
    sink.ctx = m;
    o.codec = codec;
    CHECK_OK(moxi_writer_open(&sink, &o, &w));
    return w;
}

static moxi_writer *dataset_writer(void)
{
    moxi_writer_options o = options();
    moxi_writer *w = NULL;
    CHECK_OK(moxi_writer_open_dataset(&o, &w));
    return w;
}

static moxi_file *open_bytes(const void *p, size_t n)
{
    moxi_open_options o;
    moxi_file *f = NULL;
    memset(&o, 0, sizeof o);
    o.allocator = heap();
    CHECK_OK(moxi_open_memory(p, n, &o, &f));
    return f;
}

/* A dataset that is another with a change. */
static moxi_file *derive(moxi_file *from, const moxi_change *ch)
{
    moxi_writer *w = dataset_writer();
    moxi_file *f = NULL;
    int rc = moxi_add_dataset(w, from, ch);
    if (rc == MOXI_OK) rc = moxi_writer_finish_dataset(w, &f);
    if (rc != MOXI_OK) printf("  derive: %s\n", moxi_writer_errmsg(w));
    CHECK_OK(rc);
    moxi_writer_close(w);
    if (f != NULL) CHECK_OK(moxi_validate(f));
    return f;
}

static void write_file(moxi_file *from, const moxi_change *ch, int codec, membuf *out)
{
    moxi_writer *w = file_writer(out, codec);
    int rc = moxi_add_dataset(w, from, ch);
    if (rc == MOXI_OK) rc = moxi_writer_finish(w);
    if (rc != MOXI_OK) printf("  write: %s\n", moxi_writer_errmsg(w));
    CHECK_OK(rc);
    moxi_writer_close(w);
}

/* ---- comparing ------------------------------------------------------------- */

static int str_is(moxi_str s, const char *lit) { return s.len == strlen(lit) && memcmp(s.ptr, lit, s.len) == 0; }
static int same_str(moxi_str a, moxi_str b) { return a.len == b.len && (a.len == 0 || memcmp(a.ptr, b.ptr, a.len) == 0); }

/* Are two arrays the same, with their children? */
static int same_array(moxi_file *f, uint32_t i, moxi_file *g, uint32_t k)
{
    moxi_array a, b;
    int same;
    if (i == MOXI_NONE || k == MOXI_NONE) return i == k;
    if (moxi_read_array(f, i, &a) != MOXI_OK) return 0;
    if (moxi_read_array(g, k, &b) != MOXI_OK) {
        moxi_free_array(f, &a);
        return 0;
    }
    same = a.type == b.type && a.logical == b.logical && a.flags == b.flags && a.length == b.length && a.null_count == b.null_count &&
           a.data_size == b.data_size && a.extra_size == b.extra_size && (a.validity == NULL) == (b.validity == NULL) && a.logical_param == b.logical_param &&
           (a.data_size == 0 || memcmp(a.data, b.data, (size_t)a.data_size) == 0) && (a.extra_size == 0 || memcmp(a.extra, b.extra, (size_t)a.extra_size) == 0) &&
           (a.validity == NULL || memcmp(a.validity, b.validity, (size_t)((a.length + 7) / 8)) == 0) && same_array(f, a.child_array, g, b.child_array);
    moxi_free_array(f, &a);
    moxi_free_array(g, &b);
    return same;
}

static int about_file(moxi_str key)
{
    static const char *const keys[4] = {"file_written", "file_writer", "file_author", "derived_from"};
    int i;
    for (i = 0; i < 4; i++)
        if (key.len == strlen(keys[i]) && memcmp(key.ptr, keys[i], key.len) == 0) return 1;
    return 0;
}

/* Do two datasets have the same objects, in the same order? What is said about the file
 * is left out unless `exactly` is set. */
static int same_dataset(moxi_file *f, moxi_file *g, int exactly)
{
    moxi_info m, n;
    uint32_t i, k;
    moxi_get_info(f, &m);
    moxi_get_info(g, &n);
#define NEED(cond) \
    if (!(cond)) return printf("  differs: %s\n", #cond), 0
    NEED(m.n_axes == n.n_axes && m.n_fields == n.n_fields && m.n_matrices == n.n_matrices && m.n_chunks == n.n_chunks && m.n_trees == n.n_trees &&
         m.n_hierarchies == n.n_hierarchies && m.n_levels == n.n_levels);
    for (i = 0; i < m.n_axes; i++) {
        moxi_axis a, b;
        moxi_get_axis(f, i, &a), moxi_get_axis(g, i, &b);
        NEED(same_str(a.name, b.name) && a.is_feature == b.is_feature && a.length == b.length && same_array(f, a.ids_array, g, b.ids_array));
    }
    for (i = 0; i < m.n_fields; i++) {
        moxi_field a, b;
        moxi_get_field(f, i, &a), moxi_get_field(g, i, &b);
        NEED(same_str(a.name, b.name) && a.owner_type == b.owner_type && a.owner == b.owner && same_array(f, a.array, g, b.array) &&
             same_array(f, a.reason_array, g, b.reason_array));
    }
    for (i = 0; i < m.n_matrices; i++) {
        moxi_matrix a, b;
        moxi_get_matrix(f, i, &a), moxi_get_matrix(g, i, &b);
        NEED(same_str(a.name, b.name) && a.row_axis == b.row_axis && a.col_axis == b.col_axis && a.n_rows == b.n_rows && a.n_cols == b.n_cols &&
             a.n_stored == b.n_stored && a.first_chunk == b.first_chunk && a.n_chunks == b.n_chunks && a.elem_type == b.elem_type && a.flags == b.flags &&
             a.flags == b.flags && same_array(f, a.row_map, g, b.row_map) && same_array(f, a.col_map, g, b.col_map));
    }
    for (i = 0; i < m.n_chunks; i++) {
        moxi_chunk a, b;
        moxi_get_chunk(f, i, &a), moxi_get_chunk(g, i, &b);
        NEED(a.row_start == b.row_start && a.row_count == b.row_count && same_array(f, a.values_array, g, b.values_array) &&
             same_array(f, a.indices_array, g, b.indices_array) && same_array(f, a.offsets_array, g, b.offsets_array));
    }
    for (i = 0; i < m.n_trees; i++) {
        moxi_tree a, b;
        moxi_get_tree(f, i, &a), moxi_get_tree(g, i, &b);
        NEED(same_str(a.name, b.name) && a.axis == b.axis && a.flags == b.flags && a.n_nodes == b.n_nodes && same_array(f, a.parent_array, g, b.parent_array) &&
             same_array(f, a.length_array, g, b.length_array) && same_array(f, a.label_array, g, b.label_array) &&
             same_array(f, a.support_array, g, b.support_array));
    }
    for (i = 0; i < m.n_hierarchies; i++) {
        moxi_hierarchy a, b;
        moxi_get_hierarchy(f, i, &a), moxi_get_hierarchy(g, i, &b);
        NEED(same_str(a.name, b.name) && a.axis == b.axis && a.first_level == b.first_level && a.n_levels == b.n_levels);
    }
    for (i = 0; i < m.n_levels; i++) {
        moxi_level a, b;
        moxi_get_level(f, i, &a), moxi_get_level(g, i, &b);
        NEED(a.field == b.field && a.confidence_field == b.confidence_field);
    }
    for (i = k = 0; i < m.n_attrs || k < n.n_attrs; i++, k++) {
        moxi_attr a, b;
        while (!exactly && moxi_get_attr(f, i, &a) == MOXI_OK && a.owner_type == MOXI_OWNER_FILE && about_file(a.key)) i++;
        while (!exactly && moxi_get_attr(g, k, &b) == MOXI_OK && b.owner_type == MOXI_OWNER_FILE && about_file(b.key)) k++;
        if (i == m.n_attrs && k == n.n_attrs) break;
        NEED(moxi_get_attr(f, i, &a) == MOXI_OK && moxi_get_attr(g, k, &b) == MOXI_OK);
        NEED(same_str(a.key, b.key) && a.owner_type == b.owner_type && a.owner == b.owner && a.flags == b.flags && same_array(f, a.array, g, b.array));
    }
#undef NEED
    return 1;
}

/* ---- files as datasets, and back ------------------------------------------- */

static void test_round_trip(moxi_file *f)
{
    moxi_change ch;
    membuf one, two;
    moxi_file *g, *lazy, *loaded, *again;
    int codec, load;
    memset(&ch, 0, sizeof ch);
    ch.same_file = 1;
#ifdef MOXI_NO_ZSTD
    codec = MOXI_CODEC_NONE;
#else
    for (codec = MOXI_CODEC_NONE; codec <= MOXI_CODEC_ZSTD; codec++)
#endif
    {
        /* the first copy is a file of this library; the test files are of another */
        ch.load = 1;
        loaded = derive(f, &ch);
        write_file(loaded, NULL, codec, &one);
        moxi_close(loaded);
        g = open_bytes(one.p, one.n);
        if (g == NULL) return;
        CHECK_OK(moxi_validate(g));
        CHECK(same_dataset(f, g, 1));
        for (load = 0; load < 2; load++) {
            /* file, dataset, file: the same bytes */
            ch.load = load;
            loaded = derive(g, &ch);
            CHECK(same_dataset(g, loaded, 1));
            write_file(loaded, NULL, codec, &two);
            CHECK(one.n == two.n && memcmp(one.p, two.p, one.n) == 0);
            free(two.p);
            moxi_close(loaded);
        }
        write_file(g, &ch, codec, &two); /* and without a dataset in between */
        CHECK(one.n == two.n && memcmp(one.p, two.p, one.n) == 0);
        free(two.p);

        /* a dataset holds on to its file, and one derived from it as well */
        ch.load = 0;
        lazy = derive(g, NULL);
        moxi_close(g);
        again = derive(lazy, NULL);
        CHECK(same_dataset(f, lazy, 0) && same_dataset(lazy, again, 1));
        moxi_close(lazy);
        CHECK(same_dataset(f, again, 0));
        /* a file written from it names the one it came from */
        write_file(again, NULL, codec, &two);
        g = open_bytes(two.p, two.n);
        CHECK_OK(moxi_validate(g));
        CHECK(same_dataset(f, g, 0));
        {
            uint32_t no = moxi_find_attr(g, MOXI_OWNER_FILE, 0, "derived_from", 12);
            moxi_attr t;
            moxi_array a;
            moxi_str id;
            char want[65];
            moxi_sha256_text(one.p + one.n - 32, want);
            CHECK(no != MOXI_NONE);
            moxi_get_attr(g, no, &t);
            CHECK_OK(moxi_read_array(g, t.array, &a));
            CHECK(a.length == 1 && moxi_array_string(&a, 0, &id) == MOXI_OK && id.len == 64 && memcmp(id.ptr, want, 64) == 0);
            moxi_free_array(g, &a);
        }
        moxi_close(g);
        moxi_close(again);
        free(two.p);
        free(one.p);
    }
}

/* ---- some entries of an axis ------------------------------------------------ */

static uint32_t rng_state = 1;
static uint32_t rnd(uint32_t n)
{
    rng_state = rng_state * 1664525u + 1013904223u;
    return n == 0 ? 0 : (rng_state >> 8) % n;
}

/* Element i of an array as a number, a missing one as a NaN, and of a string array its
 * hash. An enum gives the hash of the level. */
static double element(moxi_file *f, uint32_t no, const moxi_array *a, uint64_t i)
{
    moxi_str s;
    double h = 0;
    uint32_t k;
    (void)no;
    if (!MOXI_IS_VALID(a, i)) return NAN;
    if (a->type == MOXI_STRING) {
        moxi_array_string(a, i, &s);
        for (k = 0; k < s.len; k++) h = fmod(h * 257 + (unsigned char)s.ptr[k] + 1, 4503599627370449.0);
        return h;
    }
    if (a->type == MOXI_LIST) {
        const uint64_t *off = (const uint64_t *)a->data;
        moxi_array c;
        uint64_t j;
        CHECK_OK(moxi_read_array(f, a->child_array, &c));
        for (j = off[i]; j < off[i + 1]; j++) {
            double x = element(f, a->child_array, &c, j);
            h = fmod(h * 263 + (x == x ? x : -5) + 3, 4503599627370449.0);
        }
        moxi_free_array(f, &c);
        return h;
    }
    {
        double *all = (double *)malloc((size_t)a->length * sizeof *all);
        if (all == NULL) exit(2);
        CHECK_OK(moxi_array_copy(a, MOXI_FLOAT64, all, NULL));
        h = all[i];
        free(all);
    }
    if (a->logical == MOXI_L_ENUM || a->logical == MOXI_L_REF) { /* what it stands for */
        moxi_array c;
        moxi_axis x;
        uint32_t names = a->child_array;
        if (a->logical == MOXI_L_REF) moxi_get_axis(f, a->logical_param, &x), names = x.ids_array;
        CHECK_OK(moxi_read_array(f, names, &c));
        h = element(f, names, &c, (uint64_t)h);
        moxi_free_array(f, &c);
    }
    return h;
}

static int same_number(double a, double b) { return a == b || (a != a && b != b); }

/* Are elements pick[0 .. n-1] of one array those of the other? A ref may have become
 * missing when what it stands for is gone. */
static int picked(moxi_file *f, uint32_t i, const uint32_t *pick, uint64_t n, moxi_file *g, uint32_t k)
{
    moxi_array a, b;
    uint64_t j;
    int same = 1;
    if (i == MOXI_NONE || k == MOXI_NONE) return i == k;
    CHECK_OK(moxi_read_array(f, i, &a));
    CHECK_OK(moxi_read_array(g, k, &b));
    same = a.type == b.type && a.logical == b.logical && a.flags == b.flags && b.length == n;
    for (j = 0; j < n && same; j++) {
        double x = element(f, i, &a, pick != NULL ? pick[j] : j), y = element(g, k, &b, j);
        moxi_array_info child;
        int may_go = a.logical == MOXI_L_REF || (a.type == MOXI_LIST && moxi_get_array(f, a.child_array, &child) == MOXI_OK && child.logical == MOXI_L_REF);
        same = same_number(x, y) || (may_go && (y != y || a.type == MOXI_LIST));
    }
    moxi_free_array(f, &a);
    moxi_free_array(g, &b);
    return same;
}

/* The matrix over the whole of both axes: cells that it does not cover are 1e300, and
 * missing ones 1e301. */
static double *spread(moxi_file *f, uint32_t no, uint64_t *nr, uint64_t *nc)
{
    moxi_matrix m;
    moxi_axis x[2];
    moxi_array map[2];
    moxi_dense d;
    const double na = 1e301;
    double *cells, *out;
    uint64_t r, c;
    moxi_get_matrix(f, no, &m);
    moxi_get_axis(f, m.row_axis, &x[0]);
    moxi_get_axis(f, m.col_axis, &x[1]);
    memset(map, 0, sizeof map);
    if (m.row_map != MOXI_NONE) CHECK_OK(moxi_read_array(f, m.row_map, &map[0]));
    if (m.col_map != MOXI_NONE) CHECK_OK(moxi_read_array(f, m.col_map, &map[1]));
    *nr = x[0].length;
    *nc = x[1].length;
    cells = (double *)malloc((size_t)(m.n_rows * m.n_cols + 1) * sizeof *cells);
    out = (double *)malloc((size_t)(*nr * *nc + 1) * sizeof *out);
    if (cells == NULL || out == NULL) exit(2);
    memset(&d, 0, sizeof d);
    d.type = MOXI_FLOAT64;
    d.missing = &na;
    d.data = cells;
    CHECK_OK(moxi_read_matrix_dense(f, no, 0, MOXI_ALL, &d));
    for (r = 0; r < *nr * *nc; r++) out[r] = 1e300;
    for (r = 0; r < m.n_rows; r++)
        for (c = 0; c < m.n_cols; c++) {
            uint64_t i = map[0].data != NULL ? ((const uint32_t *)map[0].data)[r] : r, k = map[1].data != NULL ? ((const uint32_t *)map[1].data)[c] : c;
            out[i * *nc + k] = cells[r * m.n_cols + c];
        }
    moxi_free_array(f, &map[0]);
    moxi_free_array(f, &map[1]);
    free(cells);
    return out;
}

/* The distance from a tip to the root, and a hash of the labels on the way. */
static double to_root(const uint32_t *parent, const double *len, moxi_file *f, const moxi_tree *t, uint64_t n_tips, uint32_t node, double *labels)
{
    double sum = 0;
    moxi_array a;
    memset(&a, 0, sizeof a);
    if (t->label_array != MOXI_NONE) CHECK_OK(moxi_read_array(f, t->label_array, &a));
    *labels = 0;
    for (; parent[node] != MOXI_NONE; node = parent[node]) {
        if (len != NULL) sum += len[node];
        if (a.type == MOXI_STRING) {
            double h = element(f, t->label_array, &a, parent[node] - n_tips);
            *labels = fmod(*labels * 31 + (h == h ? h : 7), 1e15);
        }
    }
    moxi_free_array(f, &a);
    return sum;
}

static void check_tree(moxi_file *f, moxi_file *g, uint32_t no, const uint32_t *pick, uint64_t n)
{
    moxi_tree s, t;
    moxi_axis x;
    moxi_array p, q, l, m;
    uint64_t i;
    int same = 1;
    moxi_get_tree(f, no, &s);
    moxi_get_tree(g, no, &t);
    moxi_get_axis(f, s.axis, &x);
    memset(&l, 0, sizeof l);
    memset(&m, 0, sizeof m);
    CHECK_OK(moxi_read_array(f, s.parent_array, &p));
    CHECK_OK(moxi_read_array(g, t.parent_array, &q));
    if (s.length_array != MOXI_NONE) CHECK_OK(moxi_read_array(f, s.length_array, &l));
    if (t.length_array != MOXI_NONE) CHECK_OK(moxi_read_array(g, t.length_array, &m));
    CHECK(s.flags == t.flags && t.n_nodes <= s.n_nodes && t.n_nodes >= n);
    for (i = 0; i < n && same; i++) {
        double h1, h2;
        double a = to_root((const uint32_t *)p.data, (const double *)l.data, f, &s, x.length, pick[i], &h1);
        double b = to_root((const uint32_t *)q.data, (const double *)m.data, g, &t, n, (uint32_t)i, &h2);
        same = fabs(a - b) < 1e-12 * (1 + fabs(a)) && h1 == h2 && (((const uint32_t *)p.data)[pick[i]] == MOXI_NONE) == (((const uint32_t *)q.data)[i] == MOXI_NONE);
    }
    CHECK(same);
    moxi_free_array(f, &p);
    moxi_free_array(g, &q);
    moxi_free_array(f, &l);
    moxi_free_array(g, &m);
}

/* Compares a dataset with some entries of an axis with the original, cell by cell. */
static void check_choice(moxi_file *f, moxi_file *g, uint32_t axis, const uint32_t *pick, uint64_t n)
{
    moxi_info info;
    uint32_t i;
    moxi_get_info(f, &info);
    for (i = 0; i < info.n_axes; i++) {
        moxi_axis a, b;
        moxi_get_axis(f, i, &a), moxi_get_axis(g, i, &b);
        CHECK(same_str(a.name, b.name) && a.is_feature == b.is_feature && b.length == (i == axis ? n : a.length));
        CHECK(picked(f, a.ids_array, i == axis ? pick : NULL, b.length, g, b.ids_array));
    }
    for (i = 0; i < info.n_fields; i++) {
        moxi_field a, b;
        moxi_array_info x;
        moxi_get_field(f, i, &a), moxi_get_field(g, i, &b);
        moxi_get_array(g, b.array, &x);
        CHECK(same_str(a.name, b.name) && a.owner_type == b.owner_type && a.owner == b.owner);
        if (a.owner_type == MOXI_OWNER_AXIS || a.owner_type == MOXI_OWNER_HISTORY) {
            const uint32_t *p = a.owner_type == MOXI_OWNER_AXIS && a.owner == axis ? pick : NULL;
            CHECK(picked(f, a.array, p, x.length, g, b.array) && picked(f, a.reason_array, p, x.length, g, b.reason_array));
        }
    }
    for (i = 0; i < info.n_matrices; i++) {
        moxi_matrix a, b;
        uint64_t nr, nc, mr, mc, r, c;
        double *x, *y;
        int same = 1;
        moxi_get_matrix(f, i, &a), moxi_get_matrix(g, i, &b);
        CHECK(same_str(a.name, b.name) && a.row_axis == b.row_axis && a.col_axis == b.col_axis && a.elem_type == b.elem_type && a.flags == b.flags &&
              a.flags == b.flags && (a.row_map == MOXI_NONE) == (b.row_map == MOXI_NONE) && (a.col_map == MOXI_NONE) == (b.col_map == MOXI_NONE));
        if (a.n_rows * a.n_cols > 3000000) continue;
        x = spread(f, i, &nr, &nc);
        y = spread(g, i, &mr, &mc);
        for (r = 0; r < mr && same; r++)
            for (c = 0; c < mc && same; c++)
                same = same_number(y[r * mc + c], x[(a.row_axis == axis ? pick[r] : r) * nc + (a.col_axis == axis ? pick[c] : c)]);
        CHECK(same);
        free(x);
        free(y);
    }
    for (i = 0; i < info.n_trees; i++) {
        moxi_tree t;
        moxi_get_tree(f, i, &t);
        if (t.axis == axis) check_tree(f, g, i, pick, n);
    }
}

static void test_choices(moxi_file *f)
{
    enum { SAME, SOME, NONE_AT_ALL, ORDER, SOME_IN_ORDER, N_WAYS };
    moxi_info info;
    uint32_t axis;
    int way;
    moxi_get_info(f, &info);
    for (axis = 0; axis < info.n_axes; axis++)
        for (way = 0; way < N_WAYS; way++) {
            moxi_axis x;
            moxi_change ch;
            moxi_file *g, *h;
            membuf m;
            uint32_t *pick, i, k, t, n = 0;
            moxi_get_axis(f, axis, &x);
            if (x.length > 1000 && way != SOME && way != SOME_IN_ORDER) continue; /* the large ones take long */
            pick = (uint32_t *)malloc((size_t)(x.length + 1) * sizeof *pick);
            if (pick == NULL) exit(2);
            for (i = 0; i < x.length; i++)
                if (way == SAME || way == ORDER || (way != NONE_AT_ALL && rnd(x.length > 1000 ? 40 : 2) == 0)) pick[n++] = i;
            if (x.length > 1000 && n > 100) n = 100;
            for (i = n; i > 1 && way >= ORDER; i--) {
                k = rnd(i);
                t = pick[k];
                pick[k] = pick[i - 1];
                pick[i - 1] = t;
            }
            memset(&ch, 0, sizeof ch);
            ch.axis = axis;
            ch.entries = pick;
            ch.n_entries = n;
            g = derive(f, &ch);
            check_choice(f, g, axis, pick, n);
            if (way == SAME) CHECK(same_dataset(f, g, 0));
            /* the same, written straight into a file */
            write_file(f, &ch, -1, &m);
            h = open_bytes(m.p, m.n);
            CHECK_OK(moxi_validate(h));
            CHECK(same_dataset(g, h, 0));
            moxi_close(g);
            moxi_close(h);
            free(m.p);
            free(pick);
        }
}

/* ---- leaving out ------------------------------------------------------------- */

static void test_drops(moxi_file *f)
{
    moxi_info n, m;
    uint32_t k, i, first, count;
    moxi_get_info(f, &n);
    for (k = 0; k < 6; k++) {
        static const uint8_t kinds[6] = {MOXI_OWNER_AXIS, MOXI_OWNER_FIELD, MOXI_OWNER_MATRIX, MOXI_OWNER_TREE, MOXI_OWNER_HIERARCHY, MOXI_ATTRIBUTE};
        const uint32_t counts[6] = {n.n_axes, n.n_fields, n.n_matrices, n.n_trees, n.n_hierarchies, n.n_attrs};
        for (i = k == 0 ? 1 : 0; i < counts[k]; i++) {
            moxi_object o;
            moxi_change ch;
            moxi_file *g;
            membuf b;
            memset(&ch, 0, sizeof ch);
            o.kind = kinds[k];
            o.number = i;
            ch.drop = &o;
            ch.n_drop = 1;
            g = derive(f, &ch);
            if (g == NULL) continue;
            moxi_get_info(g, &m);
            CHECK((k != 0 || m.n_axes == n.n_axes - 1) && (k != 1 || m.n_fields == n.n_fields - 1) && (k != 2 || m.n_matrices == n.n_matrices - 1) &&
                  (k != 3 || m.n_trees == n.n_trees - 1) && (k != 4 || m.n_hierarchies == n.n_hierarchies - 1));
            CHECK((k == 0 || m.n_axes == n.n_axes) && (k <= 1 || k == 2 || m.n_fields == n.n_fields) && (k == 0 || k == 2 || m.n_matrices == n.n_matrices) &&
                  (k == 0 || k == 3 || m.n_trees == n.n_trees));
            if (k == 2) { /* the fields of its rows and columns, and no others */
                uint32_t gone = 0;
                moxi_fields_of(f, MOXI_OWNER_MATRIX_ROWS, i, &first, &count);
                gone += count;
                moxi_fields_of(f, MOXI_OWNER_MATRIX_COLS, i, &first, &count);
                gone += count;
                CHECK(m.n_fields == n.n_fields - gone);
            }
            write_file(g, NULL, MOXI_CODEC_NONE, &b); /* finds what refers to something that is gone */
            free(b.p);
            moxi_close(g);
        }
    }
}

/* ---- built in memory --------------------------------------------------------- */

#define NS 6
#define NF 5

static int lent = 0; /* how much of the caller's memory the library has */
static void give_back(void *ctx) { lent -= *(int *)ctx; }

static uint32_t strings(moxi_writer *w, const char *const *s, uint64_t n)
{
    uint32_t a = MOXI_NONE;
    CHECK_OK(moxi_add_strings(w, s, NULL, n, &a));
    return a;
}

/* Samples, features, counts, an enum, a tree and distances. The numbers of the caller are
 * lent when `lend` is set. */
static void put_things(moxi_writer *w, int lend)
{
    static const char *const samples[NS] = {"s1", "s2", "s3", "s4", "s5", "s6"}, *const features[NF] = {"f1", "f2", "f3", "f4", "f5"};
    static const char *const levels[3] = {"gut", "skin", "oral"};
    static double counts[NS * NF], dist[NS * NS];
    static const double ph[NS] = {7, 6.5, 7.25, 1e10, 5, 4};
    static const uint8_t ph_ok[1] = {0x37};
    static const int32_t site[NS] = {0, 1, 1, 2, INT32_MIN, 0}, no_int = INT32_MIN;
    static const uint32_t parent[NF + 3] = {5, 5, 6, MOXI_NONE, 7, 6, 7, MOXI_NONE};
    static const double length[NF + 3] = {1, 2, 3, 0, 5, 6, 7, 0};
    static int one = 1;
    moxi_matrix_spec ms;
    moxi_cells c;
    moxi_values v;
    moxi_tree_spec t;
    uint32_t ids, a, i, k;
    for (i = 0; i < NS * NF; i++) counts[i] = i * 7 % 11 < 5 ? 0 : (double)(i * 7 % 11);
    for (i = 0; i < NS; i++)
        for (k = 0; k < NS; k++) dist[i * NS + k] = i == k ? 0 : 0.125 * (double)(i + k) + (double)(i * k);
    ids = strings(w, samples, NS);
    CHECK_OK(moxi_add_axis(w, "sample", 6, 0, ids, NULL));
    ids = strings(w, features, NF);
    CHECK_OK(moxi_add_axis(w, "asv", 3, 1, ids, NULL));

    memset(&ms, 0, sizeof ms);
    ms.name = "counts";
    ms.name_len = 6;
    ms.col_axis = 1;
    ms.row_map = ms.col_map = MOXI_NONE;
    ms.n_rows = NS;
    ms.n_cols = NF;
    memset(&c, 0, sizeof c);
    c.values.data = counts;
    c.values.type = MOXI_FLOAT64;
    c.layout = MOXI_LAYOUT_DENSE;
    if (lend) c.values.release = give_back, c.values.release_ctx = &one, lent++;
    CHECK_OK(moxi_write_matrix(w, &ms, &c, NULL));

    ms.name = "bray";
    ms.name_len = 4;
    ms.col_axis = 0;
    ms.n_cols = NS;
    ms.symmetric = 1;
    c.values.data = dist;
    if (lend) lent++; /* a triangle has to be copied */
    CHECK_OK(moxi_write_matrix(w, &ms, &c, NULL));

    memset(&v, 0, sizeof v);
    v.data = ph;
    v.type = MOXI_FLOAT64;
    v.validity = ph_ok;
    if (lend) v.release = give_back, v.release_ctx = &one, lent++;
    CHECK_OK(moxi_add_values(w, &v, NS, MOXI_L_NONE, 0, &a));
    CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 0, "ph", 2, a, MOXI_NONE, NULL));

    ids = strings(w, levels, 3);
    memset(&v, 0, sizeof v);
    v.data = site;
    v.type = MOXI_INT32;
    v.missing = &no_int;
    if (lend) v.release = give_back, v.release_ctx = &one, lent++;
    CHECK_OK(moxi_add_enum(w, &v, NS, ids, 0, &a));
    CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 0, "site", 4, a, MOXI_NONE, NULL));

    memset(&t, 0, sizeof t);
    t.name = "nj";
    t.name_len = 2;
    t.axis = 1;
    t.n_nodes = NF + 3;
    t.rooted = 1;
    t.label_array = t.support_array = MOXI_NONE;
    memset(&v, 0, sizeof v);
    v.data = parent;
    v.type = v.store = MOXI_UINT32;
    CHECK_OK(moxi_add_values(w, &v, NF + 3, MOXI_L_NONE, 0, &t.parent_array));
    v.data = length;
    v.type = v.store = MOXI_FLOAT64;
    CHECK_OK(moxi_add_values(w, &v, NF + 3, MOXI_L_NONE, 0, &t.length_array));
    CHECK_OK(moxi_add_tree(w, &t, NULL));
    CHECK_OK(moxi_set_file_written(w, 1700000000000000LL));
    CHECK_OK(moxi_set_file_writer(w, "test 1"));
}

static moxi_file *build(int lend)
{
    moxi_writer *w = dataset_writer();
    moxi_file *f = NULL, *g = NULL;
    put_things(w, lend);
    CHECK_OK(moxi_writer_finish_dataset(w, &f));
    CHECK(moxi_writer_finish_dataset(w, &g) == MOXI_E_ARG && g == NULL); /* once only */
    CHECK_OK(moxi_writer_close(w));
    return f;
}

static void test_built(void)
{
    membuf direct, by_way;
    moxi_writer *w;
    moxi_file *f;
    moxi_info info;
    moxi_array a, b;
    moxi_chunk ch;
    long before = heap_live;
    /* built in memory and written, it is the file that is written without that */
    w = file_writer(&direct, -1);
    put_things(w, 0);
    CHECK_OK(moxi_writer_finish(w));
    moxi_writer_close(w);
    w = dataset_writer(); /* given up */
    put_things(w, 1);
    CHECK(lent == 2);
    CHECK_OK(moxi_writer_close(w));
    CHECK(lent == 0);
    w = dataset_writer();
    put_things(w, 1);
    CHECK(lent == 2); /* the counts and ph; distances and the enum were copied */
    CHECK_OK(moxi_writer_finish_dataset(w, &f));
    CHECK_OK(moxi_writer_close(w));
    CHECK(lent == 2);
    CHECK_OK(moxi_validate(f));
    write_file(f, NULL, -1, &by_way);
    CHECK(direct.n == by_way.n && memcmp(direct.p, by_way.p, direct.n) == 0);

    /* what differs from a file */
    moxi_get_info(f, &info);
    CHECK(info.file_size == 0 && info.n_blocks == 0 && info.sha256[0] == 0 && info.n_arrays > 0);
    CHECK(moxi_verify_sha256(f) == MOXI_E_ARG && strstr(moxi_errmsg(f), "no hash") != NULL);

    /* an array is handed out, not copied, and is still there after others are gone */
    CHECK_OK(moxi_get_chunk(f, 0, &ch));
    CHECK_OK(moxi_read_array(f, ch.values_array, &a));
    CHECK_OK(moxi_read_array(f, ch.values_array, &b));
    CHECK(a.data == b.data);
    moxi_free_array(f, &b);
    {
        moxi_change drop;
        moxi_object o;
        moxi_file *g, *h;
        memset(&drop, 0, sizeof drop);
        o.kind = MOXI_OWNER_MATRIX;
        o.number = 0;
        drop.drop = &o;
        drop.n_drop = 1;
        g = derive(f, NULL);
        CHECK_OK(moxi_get_chunk(g, 0, &ch));
        CHECK_OK(moxi_read_array(g, ch.values_array, &b));
        CHECK(a.data == b.data); /* shared */
        moxi_free_array(g, &b);
        h = derive(g, &drop);
        moxi_free_array(f, &a);
        moxi_close(f);
        CHECK(lent == 2);
        CHECK(moxi_retain(g) == g);
        moxi_close(g);
        CHECK_OK(moxi_validate(g));
        moxi_close(g); /* the last with counts */
        CHECK(lent == 1);
        moxi_close(h);
        CHECK(lent == 0);
    }
    free(direct.p);
    free(by_way.p);
    CHECK(heap_live == before);
}

/* One array for several objects: once in memory, and once for each in a file. */
static void test_shared(void)
{
    static const char *const ids[3] = {"a", "b", "c"}, *const levels[2] = {"x", "y"};
    static const uint8_t codes[3] = {1, 0, 1};
    moxi_writer *w = dataset_writer();
    moxi_file *f = NULL, *g;
    moxi_values v;
    moxi_info n;
    membuf m;
    uint32_t i, a, e, lv;
    memset(&v, 0, sizeof v);
    v.data = codes;
    v.type = MOXI_UINT8;
    i = strings(w, ids, 3);
    CHECK_OK(moxi_add_axis(w, "sample", 6, 0, i, NULL));
    CHECK_OK(moxi_add_axis(w, "asv", 3, 1, i, NULL));
    lv = strings(w, levels, 2);
    CHECK_OK(moxi_add_enum(w, &v, 3, lv, 0, &a));
    CHECK_OK(moxi_add_enum(w, &v, 3, lv, 0, &e));
    CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 0, "p", 1, a, MOXI_NONE, NULL));
    CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 0, "q", 1, e, MOXI_NONE, NULL));
    CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 1, "p", 1, a, MOXI_NONE, NULL));
    CHECK(moxi_writer_finish(w) == MOXI_E_ARG);
    CHECK_OK(moxi_writer_finish_dataset(w, &f));
    moxi_writer_close(w);
    moxi_get_info(f, &n);
    CHECK(n.n_arrays == 4 && n.n_attrs == 0);
    write_file(f, NULL, -1, &m);
    g = open_bytes(m.p, m.n);
    CHECK_OK(moxi_validate(g));
    CHECK(same_dataset(f, g, 0));
    moxi_get_info(g, &n);
    CHECK(n.n_arrays == 2 + 3 * 2 + 2); /* and file_written and file_writer */
    moxi_close(g);
    moxi_close(f);
    free(m.p);
}

/* The example at the top of the section in moxi.h; and mistakes. */
static void test_derived(void)
{
    static const double shannon[NS] = {1, 2, 3, 4, 5, 6};
    moxi_file *f = build(0), *g = NULL;
    moxi_writer *w;
    moxi_values v;
    moxi_change ch;
    moxi_object o;
    moxi_array_spec s;
    uint32_t a, no, twice[2] = {1, 1}, far[1] = {NS};
    memset(&v, 0, sizeof v);
    v.data = shannon;
    v.type = MOXI_FLOAT64;
    w = dataset_writer();
    CHECK_OK(moxi_add_dataset(w, f, NULL));
    CHECK_OK(moxi_add_values(w, &v, NS, MOXI_L_NONE, 0, &a));
    CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 0, "shannon", 7, a, MOXI_NONE, NULL));
    CHECK_OK(moxi_writer_finish_dataset(w, &g));
    moxi_writer_close(w);
    no = moxi_find_field(g, MOXI_OWNER_AXIS, 0, "shannon", 7);
    CHECK(no == 2 && moxi_find_field(f, MOXI_OWNER_AXIS, 0, "shannon", 7) == MOXI_NONE);

    moxi_close(f);

    /* replacing it: without dropping, two have the name */
    w = dataset_writer();
    CHECK_OK(moxi_add_dataset(w, g, NULL));
    CHECK_OK(moxi_add_values(w, &v, NS, MOXI_L_NONE, 0, &a));
    CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 0, "shannon", 7, a, MOXI_NONE, NULL));
    CHECK(moxi_writer_finish_dataset(w, &f) == MOXI_E_ARG && strstr(moxi_writer_errmsg(w), "same name") != NULL);
    CHECK(moxi_writer_close(w) == MOXI_E_ARG);
    CHECK(f == NULL);
    memset(&ch, 0, sizeof ch);
    o.kind = MOXI_OWNER_FIELD;
    o.number = no;
    ch.drop = &o;
    ch.n_drop = 1;
    w = dataset_writer();
    CHECK_OK(moxi_add_dataset(w, g, &ch));
    CHECK(moxi_add_dataset(w, g, NULL) == MOXI_E_ARG); /* one is there already */
    CHECK_OK(moxi_add_values(w, &v, NS, MOXI_L_NONE, 0, &a));
    CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 0, "shannon", 7, a, MOXI_NONE, NULL));
    CHECK_OK(moxi_writer_finish_dataset(w, &f));
    moxi_writer_close(w);
    CHECK(same_dataset(f, g, 1));
    moxi_close(f);

    /* mistakes */
#define REFUSED(text)                                                                              \
    w = dataset_writer();                                                                          \
    CHECK(moxi_add_dataset(w, g, &ch) == MOXI_E_ARG && strstr(moxi_writer_errmsg(w), text) != NULL); \
    CHECK(moxi_writer_close(w) == MOXI_E_ARG)
    o.number = 99;
    REFUSED("no object");
    o.kind = MOXI_OWNER_FILE;
    o.number = 0;
    REFUSED("no object");
    o.kind = MOXI_OWNER_AXIS;
    REFUSED("samples cannot be left out");
    ch.n_drop = 0;
    ch.entries = twice;
    ch.n_entries = 2;
    REFUSED("listed twice");
    ch.entries = far;
    ch.n_entries = 1;
    REFUSED("the axis has none");
    ch.axis = 7;
    REFUSED("no axis 7");
    ch.axis = 0;
    ch.entries = NULL;
    REFUSED("NULL");
#undef REFUSED
    /* a call that fails leaves the memory with its caller */
    memset(&s, 0, sizeof s);
    s.type = MOXI_LIST; /* without a child */
    s.child_array = MOXI_NONE;
    s.length = 1;
    s.data = shannon;
    s.release = give_back;
    w = dataset_writer();
    CHECK(moxi_add_array(w, &s, &a) == MOXI_E_ARG && lent == 0);
    v.store = MOXI_UINT8;
    v.data = "\0\0\0\0\0\0\xE0\x3F"; /* one half */
    v.release = give_back;
    CHECK(moxi_add_values(w, &v, 1, MOXI_L_NONE, 0, &a) == MOXI_E_RANGE && lent == 0);
    moxi_writer_close(w);
    moxi_close(g);
}

/* ---- keys ---------------------------------------------------------------------- */

static uint32_t refs(moxi_writer *w, const uint32_t *x, uint64_t n, uint32_t axis)
{
    moxi_values v;
    uint32_t a = MOXI_NONE;
    memset(&v, 0, sizeof v);
    v.data = x;
    v.type = MOXI_UINT32;
    CHECK_OK(moxi_add_values(w, &v, n, MOXI_L_REF, axis, &a));
    return a;
}

/* Numbers that refer to nothing. */
static uint32_t plain(moxi_writer *w, const uint32_t *x, uint64_t n)
{
    moxi_values v;
    uint32_t a = MOXI_NONE;
    memset(&v, 0, sizeof v);
    v.data = x;
    v.type = MOXI_UINT32;
    CHECK_OK(moxi_add_values(w, &v, n, MOXI_L_NONE, MOXI_NONE, &a));
    return a;
}

/* Subjects, their pains, and what was given for each pain. */
static moxi_file *with_subjects(void)
{
    static const char *const ids[3] = {"a", "b", "c"}, *const keys[2] = {"subject", "whose"};
    static const uint32_t of[3] = {1, 0, 1};
    moxi_writer *w = dataset_writer();
    moxi_file *f = NULL;
    CHECK_OK(moxi_add_axis(w, "sample", 6, 0, strings(w, ids, 3), NULL));
    CHECK_OK(moxi_add_axis(w, "subject", 7, 0, strings(w, ids, 2), NULL));
    CHECK_OK(moxi_add_axis(w, "pain", 4, 0, strings(w, ids, 3), NULL));
    CHECK_OK(moxi_add_axis(w, "remedy", 6, 0, strings(w, ids, 3), NULL));
    CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 0, "subject", 7, refs(w, of, 3, 1), MOXI_NONE, NULL));
    CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 2, "whose", 5, refs(w, of, 3, 1), MOXI_NONE, NULL));
    CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 3, "subject", 7, refs(w, of, 3, 1), MOXI_NONE, NULL));
    CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 3, "for", 3, refs(w, of, 3, 2), MOXI_NONE, NULL));
    CHECK_OK(moxi_add_attr(w, MOXI_OWNER_FILE, 0, "subject_key", 11, strings(w, keys, 1), 1));
    CHECK_OK(moxi_add_attr(w, MOXI_OWNER_AXIS, 2, "subject_key", 11, strings(w, keys + 1, 1), 1));
    CHECK_OK(moxi_writer_finish_dataset(w, &f));
    CHECK_OK(moxi_writer_close(w));
    return f;
}

/* A key goes when no field that it names is left; the same from memory and from a file. */
static void test_keys(void)
{
    int from_file;
    for (from_file = 0; from_file < 2; from_file++) {
        moxi_file *f = with_subjects(), *g;
        moxi_change ch;
        moxi_object o[2];
        moxi_info n;
        membuf m;
        uint32_t no;
        memset(&m, 0, sizeof m);
        if (from_file) {
            write_file(f, NULL, -1, &m);
            moxi_close(f);
            f = open_bytes(m.p, m.n);
            CHECK_OK(moxi_validate(f));
        }
        memset(&ch, 0, sizeof ch);
        ch.drop = o;
        ch.n_drop = 1;
        o[0].kind = MOXI_OWNER_AXIS;
        o[0].number = 1; /* the subjects: every table stays, without the refs to them */
        g = derive(f, &ch);
        moxi_get_info(g, &n);
        CHECK(n.n_axes == 3 && n.n_fields == 1 && moxi_find_field(g, MOXI_OWNER_AXIS, 2, "for", 3) == 0);
        CHECK(moxi_find_attr(g, MOXI_OWNER_FILE, 0, "subject_key", 11) == MOXI_NONE && moxi_find_attr(g, MOXI_OWNER_AXIS, 1, "subject_key", 11) == MOXI_NONE);
        moxi_close(g);

        /* the key of the file stays as long as one table has the field */
        o[0].kind = o[1].kind = MOXI_OWNER_FIELD;
        o[0].number = moxi_find_field(f, MOXI_OWNER_AXIS, 0, "subject", 7);
        o[1].number = moxi_find_field(f, MOXI_OWNER_AXIS, 3, "subject", 7);
        g = derive(f, &ch);
        CHECK(moxi_axis_key(g, 0, MOXI_KEY_SUBJECT, &no) == MOXI_OK && no == MOXI_NONE);
        CHECK(moxi_axis_key(g, 3, MOXI_KEY_SUBJECT, &no) == MOXI_OK && no == moxi_find_field(g, MOXI_OWNER_AXIS, 3, "subject", 7) && no != MOXI_NONE);
        moxi_close(g);
        ch.n_drop = 2;
        g = derive(f, &ch);
        CHECK(moxi_find_attr(g, MOXI_OWNER_FILE, 0, "subject_key", 11) == MOXI_NONE);
        CHECK(moxi_axis_key(g, 2, MOXI_KEY_SUBJECT, &no) == MOXI_OK && no == moxi_find_field(g, MOXI_OWNER_AXIS, 2, "whose", 5) && no != MOXI_NONE);
        moxi_close(g);
        moxi_close(f);
        free(m.p);
    }
}

/* Is there an attribute `subject_key` of the owner with a missing value? */
static int says_no_key(moxi_file *f, uint8_t owner_type, uint32_t owner)
{
    const uint32_t no = moxi_find_attr(f, owner_type, owner, "subject_key", 11);
    moxi_attr t;
    moxi_array_info a;
    return no != MOXI_NONE && moxi_get_attr(f, no, &t) == MOXI_OK && moxi_get_array(f, t.array, &a) == MOXI_OK && a.type == MOXI_STRING && a.null_count == 1;
}

/* Samples, pains and remedies, each with a number as `subject`, or what the file
 * means by it, or both; the pains and the remedies differ from the file. */
static moxi_file *with_parts(int fits)
{
    static const char *const ids[3] = {"a", "b", "c"}, *const keys[3] = {"subject", "whose", NULL};
    static const uint32_t of[3] = {1, 0, 1};
    moxi_writer *w = dataset_writer();
    moxi_file *f = NULL;
    CHECK_OK(moxi_add_axis(w, "sample", 6, 0, strings(w, ids, 3), NULL));
    CHECK_OK(moxi_add_axis(w, "subject", 7, 0, strings(w, ids, 2), NULL));
    CHECK_OK(moxi_add_axis(w, "pain", 4, 0, strings(w, ids, 3), NULL));
    CHECK_OK(moxi_add_axis(w, "remedy", 6, 0, strings(w, ids, 3), NULL));
    CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 0, "subject", 7, refs(w, of, 3, 1), MOXI_NONE, NULL));
    CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 2, "subject", 7, fits ? refs(w, of, 3, 1) : plain(w, of, 3), MOXI_NONE, NULL));
    CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 2, "whose", 5, refs(w, of, 3, 1), MOXI_NONE, NULL));
    CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 3, "subject", 7, fits ? refs(w, of, 3, 1) : plain(w, of, 3), MOXI_NONE, NULL));
    CHECK_OK(moxi_add_attr(w, MOXI_OWNER_FILE, 0, "subject_key", 11, strings(w, keys, 1), 1));
    CHECK_OK(moxi_add_attr(w, MOXI_OWNER_AXIS, 2, "subject_key", 11, strings(w, keys + 1, 1), 1));
    CHECK_OK(moxi_add_attr(w, MOXI_OWNER_AXIS, 3, "subject_key", 11, strings(w, keys + 2, 1), 1));
    CHECK_OK(moxi_writer_finish_dataset(w, &f));
    CHECK_OK(moxi_writer_close(w));
    return f;
}

/* An axis that says that it has no such key goes on saying so, and one that loses the field of
 * its own key begins to, where the file's would take over. */
static void test_no_key(void)
{
    int fits;
    for (fits = 0; fits < 2; fits++) {
        moxi_file *f = with_parts(fits), *g;
        moxi_change ch;
        moxi_object o[2];
        uint32_t no;
        CHECK(moxi_axis_key(f, 3, MOXI_KEY_SUBJECT, &no) == MOXI_OK && no == MOXI_NONE);
        g = derive(f, NULL); /* everything */
        CHECK(says_no_key(g, MOXI_OWNER_AXIS, 3) && !says_no_key(g, MOXI_OWNER_AXIS, 2) && !says_no_key(g, MOXI_OWNER_FILE, 0));
        moxi_close(g);
        memset(&ch, 0, sizeof ch);
        ch.drop = o;
        ch.n_drop = 1;
        o[0].kind = o[1].kind = MOXI_OWNER_FIELD;
        o[0].number = moxi_find_field(f, MOXI_OWNER_AXIS, 2, "whose", 5);
        g = derive(f, &ch);
        CHECK(says_no_key(g, MOXI_OWNER_AXIS, 2) && says_no_key(g, MOXI_OWNER_AXIS, 3));
        CHECK(moxi_axis_key(g, 2, MOXI_KEY_SUBJECT, &no) == MOXI_OK && no == MOXI_NONE);
        CHECK(moxi_axis_key(g, 0, MOXI_KEY_SUBJECT, &no) == MOXI_OK && no != MOXI_NONE);
        moxi_close(g);
        /* without the other field, there is nothing to say */
        ch.n_drop = 2;
        o[1].number = moxi_find_field(f, MOXI_OWNER_AXIS, 2, "subject", 7);
        g = derive(f, &ch);
        CHECK(moxi_find_attr(g, MOXI_OWNER_AXIS, 2, "subject_key", 11) == MOXI_NONE);
        moxi_close(g);
        /* the keys themselves: then the file's holds, if it can */
        o[0].kind = o[1].kind = MOXI_ATTRIBUTE;
        o[0].number = moxi_find_attr(f, MOXI_OWNER_AXIS, 2, "subject_key", 11);
        o[1].number = moxi_find_attr(f, MOXI_OWNER_AXIS, 3, "subject_key", 11);
        g = derive(f, &ch);
        CHECK(moxi_axis_key(g, 2, MOXI_KEY_SUBJECT, &no) == MOXI_OK && (no == MOXI_NONE) == !fits);
        CHECK(moxi_axis_key(g, 3, MOXI_KEY_SUBJECT, &no) == MOXI_OK && (no == MOXI_NONE) == !fits);
        CHECK(says_no_key(g, MOXI_OWNER_AXIS, 2) == !fits && says_no_key(g, MOXI_OWNER_AXIS, 3) == !fits);
        moxi_close(g);
        {   /* one that is added takes the place of the missing value */
            static const char *const whose[1] = {"whose"};
            moxi_writer *w = dataset_writer();
            CHECK_OK(moxi_add_dataset(w, f, &ch));
            CHECK_OK(moxi_add_attr(w, MOXI_OWNER_AXIS, 2, "subject_key", 11, strings(w, whose, 1), 1));
            CHECK_OK(moxi_writer_finish_dataset(w, &g));
            CHECK_OK(moxi_writer_close(w));
            CHECK_OK(moxi_validate(g));
            CHECK(moxi_axis_key(g, 2, MOXI_KEY_SUBJECT, &no) == MOXI_OK && no == moxi_find_field(g, MOXI_OWNER_AXIS, 2, "whose", 5));
            CHECK(says_no_key(g, MOXI_OWNER_AXIS, 3) == !fits);
            moxi_close(g);
        }
        /* the batch in the same way */
        {
            static const char *const key[2] = {"part", "run"};
            static const char *const runs[3] = {"r1", "r1", "r2"};
            moxi_writer *w = dataset_writer();
            moxi_file *b;
            moxi_info n;
            CHECK_OK(moxi_add_dataset(w, f, NULL));
            CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 0, "part", 4, strings(w, runs, 3), MOXI_NONE, NULL));
            CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 2, "part", 4, strings(w, runs, 3), MOXI_NONE, NULL));
            CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 2, "run", 3, strings(w, runs, 3), MOXI_NONE, NULL));
            CHECK_OK(moxi_add_attr(w, MOXI_OWNER_FILE, 0, "batch_key", 9, strings(w, key, 1), 1));
            CHECK_OK(moxi_add_attr(w, MOXI_OWNER_AXIS, 2, "batch_key", 9, strings(w, key + 1, 1), 1));
            CHECK_OK(moxi_writer_finish_dataset(w, &b));
            CHECK_OK(moxi_writer_close(w));
            o[0].kind = MOXI_OWNER_FIELD;
            o[0].number = moxi_find_field(b, MOXI_OWNER_AXIS, 2, "run", 3);
            ch.n_drop = 1;
            g = derive(b, &ch);
            CHECK(moxi_axis_key(g, 2, MOXI_KEY_BATCH, &no) == MOXI_OK && no == MOXI_NONE && moxi_find_attr(g, MOXI_OWNER_AXIS, 2, "batch_key", 9) != MOXI_NONE);
            CHECK(moxi_axis_key(g, 0, MOXI_KEY_BATCH, &no) == MOXI_OK && no == moxi_find_field(g, MOXI_OWNER_AXIS, 0, "part", 4) && no != MOXI_NONE);
            moxi_close(g);
            o[0].number = moxi_find_field(b, MOXI_OWNER_AXIS, 0, "part", 4);
            o[1].kind = MOXI_OWNER_FIELD;
            o[1].number = moxi_find_field(b, MOXI_OWNER_AXIS, 2, "part", 4);
            ch.n_drop = 2;
            g = derive(b, &ch);
            CHECK(moxi_find_attr(g, MOXI_OWNER_FILE, 0, "batch_key", 9) == MOXI_NONE && moxi_axis_key(g, 2, MOXI_KEY_BATCH, &no) == MOXI_OK && no != MOXI_NONE);
            moxi_get_info(g, &n);
            CHECK(n.n_axes == 4);
            moxi_close(g);
            moxi_close(b);
            o[0].kind = o[1].kind = MOXI_ATTRIBUTE;
        }
        /* and that of the file */
        o[0].number = moxi_find_attr(f, MOXI_OWNER_FILE, 0, "subject_key", 11);
        ch.n_drop = 1;
        g = derive(f, &ch);
        CHECK(moxi_find_attr(g, MOXI_OWNER_FILE, 0, "subject_key", 11) == MOXI_NONE && says_no_key(g, MOXI_OWNER_AXIS, 3));
        CHECK(moxi_axis_key(g, 2, MOXI_KEY_SUBJECT, &no) == MOXI_OK && no == moxi_find_field(g, MOXI_OWNER_AXIS, 2, "whose", 5));
        moxi_close(g);
        moxi_close(f);
    }
}

static const char *history(moxi_file *f, const char *name, uint64_t row);
static const char *history_list(moxi_file *f, const char *name, uint64_t row);

/* ---- a field that becomes a ref ------------------------------------------------- */

/* Samples s1 to s4 with a field `who` of text, a field `site` that is an enum, a field of numbers,
 * and an axis `subject` of people. */
static moxi_file *with_people(const char *fourth)
{
    static const char *const ids[4] = {"s1", "s2", "s3", "s4"}, *const people[3] = {"ben", "anna", "carla"};
    static const char *const levels[3] = {"carla", "dora", "ben"}, *const why[1] = {"not_collected"}, *const key[1] = {"who"}, *const note[1] = {"x"};
    static const uint8_t codes[4] = {2, 0, 0, 2}, all_but_2[1] = {0x0D}, second[1] = {0x02}, zero[4] = {0, 0, 0, 0};
    static const uint32_t ages[4] = {1, 2, 3, 4};
    const char *who[4];
    moxi_writer *w = dataset_writer();
    moxi_file *f = NULL;
    moxi_values v;
    uint32_t a, reasons, no;
    who[0] = "anna", who[1] = NULL, who[2] = "ben", who[3] = fourth;
    CHECK_OK(moxi_add_axis(w, "sample", 6, 0, strings(w, ids, 4), NULL));
    CHECK_OK(moxi_add_axis(w, "subject", 7, 0, strings(w, people, 3), NULL));
    memset(&v, 0, sizeof v);
    v.type = MOXI_UINT8;
    v.data = zero;
    v.validity = second;
    CHECK_OK(moxi_add_enum(w, &v, 4, strings(w, why, 1), 0, &reasons));
    CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 0, "who", 3, strings(w, who, 4), reasons, &no));
    CHECK_OK(moxi_add_attr(w, MOXI_OWNER_FIELD, no, "note", 4, strings(w, note, 1), 1));
    v.data = codes;
    v.validity = all_but_2;
    CHECK_OK(moxi_add_enum(w, &v, 4, strings(w, levels, 3), 0, &a)); /* nobody has the level `dora` */
    CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 0, "site", 4, a, MOXI_NONE, NULL));
    CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 0, "age", 3, plain(w, ages, 4), MOXI_NONE, NULL));
    CHECK_OK(moxi_add_attr(w, MOXI_OWNER_FILE, 0, "subject_key", 11, strings(w, key, 1), 1));
    CHECK_OK(moxi_writer_finish_dataset(w, &f));
    moxi_writer_close(w);
    return f;
}

/* Is field `no` a ref to the axis 1, with these entries, of which the second is missing? */
static int is_ref_to(moxi_file *f, uint32_t no, uint32_t e0, uint32_t e2, uint32_t e3)
{
    moxi_field x;
    moxi_array a;
    const uint32_t *v;
    int same;
    if (moxi_get_field(f, no, &x) != MOXI_OK || moxi_read_array(f, x.array, &a) != MOXI_OK) return 0;
    v = (const uint32_t *)a.data;
    same = a.logical == MOXI_L_REF && a.logical_param == 1 && a.length == 4 && a.null_count == 1 && !MOXI_IS_VALID(&a, 1) && v[0] == e0 && v[2] == e2 && v[3] == e3;
    moxi_free_array(f, &a);
    return same;
}

static void test_link(void)
{
    static const char *const why[6] = {"there is no field 9", "there is no axis 2", "'sample.age' is neither text nor an enum", "'dora', a value of the field 'sample.who', is not on the axis 'subject'",
                                       "'anna', a value of the field 'sample.who', is not on the axis 'sample'", "'ben', a value of the field 'sample.site', is not on the axis 'sample'"};
    static const uint32_t what[6][2] = {{9, 1}, {0, 2}, {2, 1}, {0, 1}, {0, 0}, {1, 0}};
    int from_file, k, rc;
    uint32_t k_field = MOXI_NONE;
    long at;
    for (from_file = 0; from_file < 2; from_file++) { /* with the arrays in memory, and in a file */
        moxi_file *f = with_people("anna"), *bad = with_people("dora"), *g = NULL;
        moxi_writer *w;
        moxi_field x, y;
        membuf m, m2, out;
        memset(&m, 0, sizeof m);
        memset(&m2, 0, sizeof m2);
        if (from_file) {
            write_file(f, NULL, -1, &m);
            write_file(bad, NULL, -1, &m2);
            moxi_close(f);
            moxi_close(bad);
            f = open_bytes(m.p, m.n);
            bad = open_bytes(m2.p, m2.n);
        }
        w = dataset_writer();
        CHECK_OK(moxi_add_dataset(w, f, NULL));
        CHECK_OK(moxi_link_field(w, 0, 1));
        CHECK_OK(moxi_link_field(w, 1, 1));
        CHECK(moxi_link_field(w, 0, 1) == MOXI_E_ARG && strstr(moxi_writer_errmsg(w), "neither text nor an enum") != NULL); /* it is a ref now */
        CHECK_OK(moxi_writer_finish_dataset(w, &g));
        moxi_writer_close(w);
        CHECK_OK(moxi_validate(g));
        CHECK(is_ref_to(g, 0, 1, 0, 1) && is_ref_to(g, 1, 0, 2, 0));
        /* the name, the reasons, the attribute and the key are as before */
        moxi_get_field(f, 0, &x);
        moxi_get_field(g, 0, &y);
        CHECK(str_is(y.name, "who") && same_array(f, x.reason_array, g, y.reason_array));
        CHECK(moxi_find_attr(g, MOXI_OWNER_FIELD, 0, "note", 4) != MOXI_NONE && moxi_axis_key(g, 0, MOXI_KEY_SUBJECT, &k_field) == MOXI_OK && k_field == 0);
        write_file(g, NULL, -1, &out); /* only one of the two arrays goes into the file */
        moxi_close(g);
        g = open_bytes(out.p, out.n);
        CHECK_OK(moxi_validate(g));
        CHECK(is_ref_to(g, 0, 1, 0, 1) && is_ref_to(g, 1, 0, 2, 0));
        moxi_close(g);
        free(out.p);

        /* what is wrong leaves everything as it was */
        w = dataset_writer();
        CHECK_OK(moxi_add_dataset(w, bad, NULL));
        for (k = 0; k < 6; k++) {
            if (k == 4) { /* (`dora` is the last, so the first that is wrong is another one) */
                CHECK_OK(moxi_writer_finish_dataset(w, &g));
                moxi_writer_close(w);
                CHECK(same_dataset(bad, g, 0));
                moxi_close(g);
                w = dataset_writer();
                CHECK_OK(moxi_add_dataset(w, f, NULL));
            }
            CHECK(moxi_link_field(w, what[k][0], what[k][1]) == MOXI_E_ARG);
            CHECK(strstr(moxi_writer_errmsg(w), why[k]) != NULL);
        }
        moxi_writer_close(w);
        w = file_writer(&out, -1);
        CHECK_OK(moxi_add_dataset(w, f, NULL));
        CHECK(moxi_link_field(w, 0, 1) == MOXI_E_ARG && strstr(moxi_writer_errmsg(w), "in a dataset in memory") != NULL);
        moxi_writer_close(w);
        free(out.p);

        /* every allocation fails once */
        for (at = 0, rc = MOXI_E_NOMEM; rc != MOXI_OK && at < 1000; at++) {
            const long live = heap_live;
            w = dataset_writer();
            CHECK_OK(moxi_add_dataset(w, f, NULL));
            heap_count = 0;
            heap_fail_at = at;
            rc = moxi_link_field(w, 1, 1);
            heap_fail_at = -1;
            CHECK(rc == MOXI_OK || rc == MOXI_E_NOMEM);
            moxi_writer_close(w);
            CHECK(heap_live == live);
        }
        CHECK(rc == MOXI_OK);
        moxi_close(f);
        moxi_close(bad);
        free(m.p);
        free(m2.p);
    }
}

/* ---- adding to a file ------------------------------------------------------------ */

static void test_add_file(void)
{
    static const char path[] = "test_datasets-tmp.moxi";
    static const char *const ids[2] = {"m1", "m2"};
    static const double cells[6] = {1, 2, 3, 4, 5, 6};
    static const char other[] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    const char *inputs[3];
    moxi_file *f = with_subjects(), *g = NULL;
    moxi_writer_options o = options();
    moxi_writer *w = NULL;
    moxi_step step;
    moxi_matrix_spec ms;
    moxi_cells c;
    moxi_info n, m;
    char hash[2][65];
    int k;
    moxi_get_info(f, &n);
    CHECK_OK(moxi_writer_open_path(path, &o, &w));
    CHECK_OK(moxi_add_dataset(w, f, NULL));
    CHECK_OK(moxi_writer_finish(w));
    moxi_writer_close(w);
    memset(&step, 0, sizeof step);
    step.action = "add";
    step.citations = ids, step.n_citations = 2;
    step.inputs = inputs, step.n_inputs = 3;
    memset(&ms, 0, sizeof ms);
    ms.name_len = 2;
    ms.row_map = ms.col_map = MOXI_NONE;
    ms.n_rows = 3;
    ms.n_cols = 2;
    memset(&c, 0, sizeof c);
    c.values.data = cells;
    c.values.type = MOXI_FLOAT64;
    for (k = 0; k < 2; k++) { /* once with a row in the history, and once without */
        uint32_t axis;
        CHECK_OK(moxi_open_path(path, NULL, &g));
        moxi_get_info(g, &m);
        moxi_sha256_text(m.sha256, hash[k]);
        inputs[0] = inputs[2] = other;
        inputs[1] = hash[0]; /* the file itself, which is there only once, and first */
        moxi_close(g);
        o.validate = 1;
        CHECK_OK(moxi_writer_open_path(path, &o, &w));
        CHECK_OK(moxi_add_file(w, path, k == 0 ? &step : NULL));
        CHECK(moxi_add_file(w, path, NULL) == MOXI_E_ARG); /* it has one already, and is done for */
        moxi_writer_close(w);
        CHECK_OK(moxi_writer_open_path(path, &o, &w));
        CHECK_OK(moxi_add_file(w, path, k == 0 ? &step : NULL));
        CHECK_OK(moxi_add_axis(w, k == 0 ? "a0" : "a1", 2, 1, strings(w, ids, 2), &axis));
        CHECK(axis == n.n_axes + (uint32_t)k);
        ms.name = k == 0 ? "m0" : "m1";
        ms.col_axis = axis;
        CHECK_OK(moxi_write_matrix(w, &ms, &c, NULL));
        CHECK_OK(moxi_writer_finish(w));
        moxi_writer_close(w);
    }
    CHECK_OK(moxi_open_path(path, NULL, &g));
    CHECK_OK(moxi_validate(g));
    moxi_get_info(g, &m);
    CHECK(m.n_axes == n.n_axes + 2 && m.n_matrices == 2 && m.n_fields == n.n_fields + 3);
    CHECK(strcmp(history(g, "action", 0), "add") == 0 && strcmp(history_list(g, "citations", 0), "|m1;m2;") == 0);
    {
        char want[140];
        sprintf(want, "|%s;%s;", hash[0], other);
        CHECK(strcmp(history_list(g, "inputs", 0), want) == 0);
    }
    for (k = 0; k < (int)n.n_axes; k++) {
        moxi_axis a, b;
        moxi_get_axis(f, (uint32_t)k, &a);
        moxi_get_axis(g, (uint32_t)k, &b);
        CHECK(same_str(a.name, b.name) && same_array(f, a.ids_array, g, b.ids_array));
    }
    { /* made from the file before it, and from no other */
        moxi_attr t;
        moxi_array a;
        moxi_str s;
        CHECK_OK(moxi_get_attr(g, moxi_find_attr(g, MOXI_OWNER_FILE, 0, "derived_from", 12), &t));
        CHECK_OK(moxi_read_array(g, t.array, &a));
        CHECK_OK(moxi_array_string(&a, 0, &s));
        CHECK(a.length == 1 && str_is(s, hash[1]) && strcmp(hash[0], hash[1]) != 0);
        moxi_free_array(g, &a);
    }
    moxi_close(g);
    moxi_close(f);
    /* a step that lists none has the file; and what is wrong in a list is still found */
    for (k = 0; k < 3; k++) {
        static const char *const no_hash[2] = {"study.moxi", NULL};
        moxi_step s;
        memset(&s, 0, sizeof s);
        if (k > 0) s.inputs = no_hash + k - 1, s.n_inputs = 1;
        w = dataset_writer();
        CHECK(moxi_add_file(w, path, &s) == (k == 0 ? MOXI_OK : MOXI_E_ARG));
        if (k > 0) CHECK(strstr(moxi_writer_errmsg(w), k == 1 ? "here is 'study.moxi'" : "of the `inputs` of a step is NULL") != NULL);
        if (k == 0) {
            char want[70];
            CHECK_OK(moxi_writer_finish_dataset(w, &g));
            CHECK_OK(moxi_open_path(path, NULL, &f));
            moxi_get_info(f, &m);
            moxi_sha256_text(m.sha256, hash[0]);
            moxi_close(f);
            sprintf(want, "|%s;", hash[0]);
            CHECK(strcmp(history_list(g, "inputs", 1), want) == 0);
            moxi_close(g);
        }
        moxi_writer_close(w);
    }
    CHECK(remove(path) == 0);
    CHECK_OK(moxi_writer_open_path(path, &o, &w));
    CHECK(moxi_add_file(w, path, &step) == MOXI_E_IO && strstr(moxi_writer_errmsg(w), path) != NULL);
    CHECK(moxi_writer_finish(w) == MOXI_E_ARG && moxi_writer_close(w) == MOXI_E_IO);
    CHECK(fopen(path, "rb") == NULL);
}

/* ---- the history -------------------------------------------------------------- */

/* One cell of the history as text; "NA" for a missing one, "-" without the column. */
static const char *history(moxi_file *f, const char *name, uint64_t row)
{
    static char out[8][64];
    static int k = 0;
    char *to = out[k++ % 8];
    moxi_field x;
    moxi_array a;
    moxi_str s;
    if (moxi_get_field(f, moxi_find_field(f, MOXI_OWNER_HISTORY, 0, name, strlen(name)), &x) != MOXI_OK) return "-";
    CHECK_OK(moxi_read_array(f, x.array, &a));
    if (row >= a.length) strcpy(to, "no such row");
    else if (!MOXI_IS_VALID(&a, row)) strcpy(to, "NA");
    else if (a.type == MOXI_STRING) {
        moxi_array_string(&a, row, &s);
        sprintf(to, "%.*s", (int)s.len, s.ptr);
    } else {
        double *v = (double *)malloc((size_t)a.length * sizeof *v);
        if (v == NULL) exit(2);
        moxi_array_copy(&a, MOXI_FLOAT64, v, NULL);
        sprintf(to, "%.0f", v[row]);
        free(v);
    }
    moxi_free_array(f, &a);
    return to;
}
#define ROW(f, row, a, b, c, d, e)                                                                                                                 \
    (strcmp(history(f, "time", row), a) == 0 && strcmp(history(f, "tool", row), b) == 0 && strcmp(history(f, "version", row), c) == 0 && \
     strcmp(history(f, "action", row), d) == 0 && strcmp(history(f, "parameters", row), e) == 0)

static moxi_file *with_step(moxi_file *from, const moxi_step *one, const moxi_step *two)
{
    moxi_writer *w = dataset_writer();
    moxi_file *g = NULL;
    if (from != NULL) CHECK_OK(moxi_add_dataset(w, from, NULL));
    else {
        static const char *const id = "s";
        CHECK_OK(moxi_add_axis(w, "sample", 6, 0, strings(w, &id, 1), NULL));
    }
    CHECK_OK(moxi_add_step(w, one));
    if (two != NULL) CHECK_OK(moxi_add_step(w, two));
    CHECK_OK(moxi_writer_finish_dataset(w, &g));
    moxi_writer_close(w);
    CHECK_OK(moxi_validate(g));
    return g;
}

static void test_steps(void)
{
    static const int64_t when[2] = {1000000, 2000000};
    static const int32_t cost[2] = {5, 6}, day = 3;
    moxi_step a, b, c;
    moxi_file *f, *g, *h;
    moxi_writer *w;
    moxi_values v;
    moxi_attr t;
    membuf m;
    uint32_t no, field;
    long at;
    int rc;
    memset(&a, 0, sizeof a);
    memset(&b, 0, sizeof b);
    memset(&c, 0, sizeof c);
    a.tool = "x", a.action = "\xC3\xA9";
    b.time = &when[0], b.tool = "", b.parameters = "{}";
    c.version = "2";
    /* the first says some things, the second others */
    f = with_step(NULL, &a, &b);
    CHECK(ROW(f, 0, "NA", "x", "-", "\xC3\xA9", "NA") && ROW(f, 1, "1000000", "", "-", "NA", "{}"));
    g = with_step(f, &c, NULL); /* more, on a dataset that shares them */
    CHECK(ROW(g, 0, "NA", "x", "NA", "\xC3\xA9", "NA") && ROW(g, 1, "1000000", "", "NA", "NA", "{}") && ROW(g, 2, "NA", "NA", "2", "NA", "NA"));
    CHECK(strcmp(history(f, "tool", 2), "no such row") == 0); /* the older one is as it was */
    /* and through a file, whose arrays are decoded for it; nothing superfluous is written */
    write_file(g, NULL, -1, &m);
    moxi_close(f);
    f = open_bytes(m.p, m.n);
    CHECK(same_dataset(f, g, 0));
    h = with_step(f, &b, &a);
    CHECK(ROW(h, 2, "NA", "NA", "2", "NA", "NA") && ROW(h, 3, "1000000", "", "NA", "NA", "{}") && ROW(h, 4, "NA", "x", "NA", "\xC3\xA9", "NA"));
    {
        moxi_info n;
        membuf again;
        write_file(h, NULL, -1, &again);
        moxi_close(g);
        g = open_bytes(again.p, again.n);
        moxi_get_info(g, &n);
        CHECK(n.n_arrays == 1 + 5 + n.n_attrs); /* one for the axis, each column and each attribute */
        CHECK(same_dataset(g, h, 0));
        moxi_close(g);
        free(again.p);
    }
    moxi_close(h);

    /* columns of other names, with an attribute and reasons; and an order of its own */
    w = dataset_writer();
    CHECK_OK(moxi_add_dataset(w, f, NULL));
    CHECK(moxi_add_step(w, NULL) == MOXI_E_ARG);
    memset(&c, 0, sizeof c);
    CHECK(moxi_add_step(w, &c) == MOXI_E_ARG && strstr(moxi_writer_errmsg(w), "says nothing") != NULL);
    c.tool = "\xFF";
    CHECK(moxi_add_step(w, &c) == MOXI_E_ARG && strstr(moxi_writer_errmsg(w), "UTF-8") != NULL);
    CHECK_OK(moxi_add_step(w, &a)); /* and it goes on after a mistake */
    CHECK_OK(moxi_writer_finish_dataset(w, &g));
    moxi_writer_close(w);
    CHECK(ROW(g, 3, "NA", "x", "NA", "\xC3\xA9", "NA"));
    moxi_close(g);
    moxi_close(f);
    free(m.p);

    w = dataset_writer();
    {
        static const char *const id = "s", *const why[1] = {"free"};
        static const uint8_t ok[1] = {1}, not_ok[1] = {2}, code[2] = {0, 0};
        uint32_t lv, reason;
        CHECK_OK(moxi_add_axis(w, "sample", 6, 0, strings(w, &id, 1), NULL));
        memset(&v, 0, sizeof v);
        v.data = cost, v.type = MOXI_INT32, v.validity = ok;
        CHECK_OK(moxi_add_values(w, &v, 2, MOXI_L_NONE, 0, &no));
        lv = strings(w, why, 1);
        v.data = code, v.type = MOXI_UINT8, v.validity = not_ok;
        CHECK_OK(moxi_add_enum(w, &v, 2, lv, 0, &reason));
        CHECK_OK(moxi_add_field(w, MOXI_OWNER_HISTORY, 0, "lab cost", 8, no, reason, &field));
        CHECK_OK(moxi_add_attr(w, MOXI_OWNER_FIELD, field, "unit", 4, strings(w, why, 1), 1));
        CHECK_OK(moxi_add_step(w, &b));
    }
    CHECK_OK(moxi_writer_finish_dataset(w, &f));
    moxi_writer_close(w);
    CHECK_OK(moxi_validate(f));
    CHECK(strcmp(history(f, "lab cost", 0), "5") == 0 && strcmp(history(f, "lab cost", 1), "NA") == 0 && strcmp(history(f, "lab cost", 2), "NA") == 0);
    CHECK(ROW(f, 2, "1000000", "", "-", "-", "{}") && ROW(f, 0, "NA", "NA", "-", "-", "NA"));
    CHECK(moxi_get_attr(f, 0, &t) == MOXI_OK && t.owner_type == MOXI_OWNER_FIELD);

    /* every allocation fails once; a step then leaves a writer that can only be closed */
    for (at = 0, rc = MOXI_E_NOMEM; rc != MOXI_OK && at < 1000; at++) {
        const long before = heap_live;
        w = dataset_writer();
        CHECK_OK(moxi_add_dataset(w, f, NULL));
        heap_count = 0;
        heap_fail_at = at;
        rc = moxi_add_step(w, &a);
        heap_fail_at = -1;
        CHECK(rc == MOXI_OK || (rc == MOXI_E_NOMEM && moxi_writer_finish_dataset(w, &g) == MOXI_E_ARG));
        moxi_writer_close(w);
        CHECK(heap_live == before);
    }
    moxi_close(f);

    /* a column of the wrong type, also for a step without a time */
    w = dataset_writer();
    memset(&v, 0, sizeof v);
    v.data = &day, v.type = MOXI_INT32;
    CHECK_OK(moxi_add_values(w, &v, 1, MOXI_L_DATE, 0, &no));
    CHECK_OK(moxi_add_field(w, MOXI_OWNER_HISTORY, 0, "time", 4, no, MOXI_NONE, NULL));
    CHECK(moxi_add_step(w, &b) == MOXI_E_ARG && strstr(moxi_writer_errmsg(w), "`time`") != NULL);
    CHECK(moxi_add_step(w, &a) == MOXI_E_ARG && strstr(moxi_writer_errmsg(w), "`time`") != NULL);
    moxi_writer_close(w);

    /* the registered columns that a step does not set, of which two hold lists */
    w = dataset_writer();
    {
        static const char *const id = "s", *const text[3] = {"10.1/a", "10.1/b", "{}"},
                          *const hash[2] = {"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef", "ab23456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"};
        static const uint64_t two[2] = {0, 2};
        static const double seconds = 7;
        static const char *const lists[2] = {"citations", "inputs"};
        moxi_array_spec s;
        int i;
        CHECK_OK(moxi_add_axis(w, "sample", 6, 0, strings(w, &id, 1), NULL));
        for (i = 0; i < 2; i++) {
            memset(&s, 0, sizeof s);
            s.type = MOXI_LIST;
            s.length = 1;
            s.data = two;
            s.child_array = strings(w, i == 0 ? text : hash, 2);
            CHECK_OK(moxi_add_array(w, &s, &no));
            CHECK_OK(moxi_add_field(w, MOXI_OWNER_HISTORY, 0, lists[i], strlen(lists[i]), no, MOXI_NONE, NULL));
        }
        CHECK_OK(moxi_add_field(w, MOXI_OWNER_HISTORY, 0, "environment", 11, strings(w, text + 2, 1), MOXI_NONE, NULL));
        memset(&v, 0, sizeof v);
        v.data = &seconds, v.type = MOXI_FLOAT64;
        CHECK_OK(moxi_add_values(w, &v, 1, MOXI_L_NONE, 0, &no));
        CHECK_OK(moxi_add_field(w, MOXI_OWNER_HISTORY, 0, "duration", 8, no, MOXI_NONE, NULL));
    }
    CHECK_OK(moxi_writer_finish_dataset(w, &f));
    moxi_writer_close(w);
    g = with_step(f, &a, &b);
    CHECK(strcmp(history(g, "duration", 0), "7") == 0 && strcmp(history(g, "duration", 1), "NA") == 0 && strcmp(history(g, "duration", 2), "NA") == 0);
    CHECK(strcmp(history(g, "environment", 0), "{}") == 0 && strcmp(history(g, "environment", 2), "NA") == 0 && strcmp(history(g, "tool", 1), "x") == 0);
    {
        moxi_field x;
        moxi_array l;
        CHECK_OK(moxi_get_field(g, moxi_find_field(g, MOXI_OWNER_HISTORY, 0, "citations", 9), &x));
        CHECK_OK(moxi_read_array(g, x.array, &l));
        CHECK(l.type == MOXI_LIST && l.length == 3 && MOXI_IS_VALID(&l, 0) && !MOXI_IS_VALID(&l, 1) && !MOXI_IS_VALID(&l, 2));
        CHECK(((const uint64_t *)l.data)[1] == 2 && ((const uint64_t *)l.data)[3] == 2);
        moxi_free_array(g, &l);
    }
    write_file(g, NULL, -1, &m);
    h = open_bytes(m.p, m.n);
    CHECK_OK(moxi_validate(h));
    CHECK(same_dataset(g, h, 0));
    moxi_close(h);
    moxi_close(g);
    moxi_close(f);
    free(m.p);
    /* a file has its history on disk */
    w = file_writer(&m, -1);
    CHECK(moxi_add_step(w, &a) == MOXI_E_ARG && strstr(moxi_writer_errmsg(w), "in memory") != NULL);
    moxi_writer_close(w);
    free(m.p);
}

/* A list of the history as text: the elements between | and ;, "NA" for a missing list, "-"
 * without the column. */
static const char *history_list(moxi_file *f, const char *name, uint64_t row)
{
    static char out[4][512];
    static int k = 0;
    char *to = out[k++ % 4];
    moxi_field x;
    moxi_array a, child;
    moxi_array_info info;
    moxi_str s;
    uint64_t i;
    if (moxi_get_field(f, moxi_find_field(f, MOXI_OWNER_HISTORY, 0, name, strlen(name)), &x) != MOXI_OK) return "-";
    CHECK_OK(moxi_get_array(f, x.array, &info));
    CHECK_OK(moxi_read_array(f, x.array, &a));
    CHECK_OK(moxi_read_array(f, info.child_array, &child));
    CHECK(a.type == MOXI_LIST && child.type == MOXI_STRING);
    if (row >= a.length) strcpy(to, "no such row");
    else if (!MOXI_IS_VALID(&a, row)) strcpy(to, "NA");
    else {
        strcpy(to, "|");
        for (i = ((const uint64_t *)a.data)[row]; i < ((const uint64_t *)a.data)[row + 1]; i++) {
            CHECK_OK(moxi_array_string(&child, i, &s));
            sprintf(to + strlen(to), "%.*s;", (int)s.len, s.ptr);
        }
    }
    moxi_free_array(f, &child);
    moxi_free_array(f, &a);
    return to;
}
#define ROW2(f, row, a, b, c, d)                                                                                            \
    (strcmp(history_list(f, "citations", row), a) == 0 && strcmp(history_list(f, "inputs", row), b) == 0 &&                 \
     strcmp(history(f, "environment", row), c) == 0 && strcmp(history(f, "duration", row), d) == 0)

/* A dataset with one step before, whose `duration` is a number of that type. */
static moxi_file *with_duration(const void *seconds, uint8_t type)
{
    static const char *const id = "s";
    moxi_writer *w = dataset_writer();
    moxi_file *f = NULL;
    moxi_values v;
    uint32_t no;
    CHECK_OK(moxi_add_axis(w, "sample", 6, 0, strings(w, &id, 1), NULL));
    memset(&v, 0, sizeof v);
    v.data = seconds, v.type = v.store = type;
    CHECK_OK(moxi_add_values(w, &v, 1, MOXI_L_NONE, 0, &no));
    CHECK_OK(moxi_add_field(w, MOXI_OWNER_HISTORY, 0, "duration", 8, no, MOXI_NONE, NULL));
    CHECK_OK(moxi_writer_finish_dataset(w, &f));
    moxi_writer_close(w);
    return f;
}

static uint8_t type_of_duration(moxi_file *f)
{
    moxi_field x;
    moxi_array_info info;
    CHECK_OK(moxi_get_field(f, moxi_find_field(f, MOXI_OWNER_HISTORY, 0, "duration", 8), &x));
    CHECK_OK(moxi_get_array(f, x.array, &info));
    return info.type;
}

/* The four columns that say what a step needed. */
static void test_step_details(void)
{
#define H1 "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
#define H2 "aa23456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
    static const char *const cite[2] = {"10.1/a", "A. Person (2025) \xC3\xA9; U"}, *const hash[2] = {H1, H2};
    static const double zero = 0, half = 0.5, minute = 60;
    static const uint8_t before = 60;
    static const int64_t huge = INT64_MAX;
    moxi_step a, b, c, d;
    moxi_file *f, *g, *h;
    moxi_writer *w;
    membuf m;
    long at;
    int rc, k;
    memset(&a, 0, sizeof a);
    b = c = d = a;
    a.tool = "x";
    b.citations = cite, b.n_citations = 2, b.inputs = hash, b.n_inputs = 1, b.environment = "{}", b.duration = &zero;
    c.citations = cite, c.inputs = hash; /* none of them, which is known */
    d.citations = cite + 1, d.n_citations = 1, d.inputs = hash, d.n_inputs = 2, d.duration = &half;

    /* a step that says none of these makes no column, and one that does makes it for all before */
    f = with_step(NULL, &a, NULL);
    CHECK(ROW2(f, 0, "-", "-", "-", "-"));
    g = with_step(f, &b, &c);
    CHECK(ROW2(g, 0, "NA", "NA", "NA", "NA") && ROW2(g, 1, "|10.1/a;A. Person (2025) \xC3\xA9; U;", "|" H1 ";", "{}", "0") && ROW2(g, 2, "|", "|", "NA", "NA"));
    CHECK(strcmp(history(g, "tool", 0), "x") == 0 && strcmp(history(g, "tool", 1), "NA") == 0);
    moxi_close(f);
    /* and through a file; after it, one that leaves all out, and more elements */
    write_file(g, NULL, -1, &m);
    f = open_bytes(m.p, m.n);
    CHECK(same_dataset(f, g, 0));
    moxi_close(g);
    g = with_step(f, &a, &d);
    CHECK(ROW2(g, 1, "|10.1/a;A. Person (2025) \xC3\xA9; U;", "|" H1 ";", "{}", "0") && ROW2(g, 2, "|", "|", "NA", "NA") && ROW2(g, 3, "NA", "NA", "NA", "NA"));
    CHECK(strcmp(history_list(g, "citations", 4), "|A. Person (2025) \xC3\xA9; U;") == 0 && strcmp(history_list(g, "inputs", 4), "|" H1 ";" H2 ";") == 0);
    CHECK(type_of_duration(g) == MOXI_FLOAT64);
    {
        membuf again;
        moxi_info n;
        write_file(g, NULL, -1, &again);
        h = open_bytes(again.p, again.n);
        CHECK_OK(moxi_validate(h));
        CHECK(same_dataset(h, g, 0));
        moxi_get_info(h, &n);
        CHECK(n.n_fields == 5 && n.n_arrays == 1 + 5 + 2 + n.n_attrs); /* the axis, the columns, and what is in the lists */
        moxi_close(h);
        free(again.p);
    }
    moxi_close(g);

    /* what is wrong is found before anything changes */
    w = dataset_writer();
    CHECK_OK(moxi_add_dataset(w, f, NULL));
    for (k = 0; k < 9; k++) {
        static const char *const no_text[2] = {H1, NULL}, *const no_utf8[1] = {"\xFF"}, *const no_hash[2] = {H1, "study.moxi"};
        static const char *const why[9] = {"`citations` of a step are NULL", "`inputs` of a step are NULL", "element 1 of the `citations`", "element 1 of the `inputs`",
                                           "`citations` of a step is not valid UTF-8", "here is 'study.moxi'", "here is '\xC3\xA9'", "`environment` of a step is not valid UTF-8",
                                           "`inputs` of a step is not valid UTF-8"};
        static const char *const e_acute[1] = {"\xC3\xA9"};
        moxi_step x = a;
        if (k == 0) x.n_citations = 1;
        if (k == 1) x.n_inputs = 1;
        if (k == 2) x.citations = no_text, x.n_citations = 2;
        if (k == 3) x.inputs = no_text, x.n_inputs = 2;
        if (k == 4) x.citations = no_utf8, x.n_citations = 1;
        if (k == 5) x.inputs = no_hash, x.n_inputs = 2;
        if (k == 6) x.inputs = e_acute, x.n_inputs = 1;
        if (k == 7) x.environment = no_utf8[0];
        if (k == 8) x.inputs = no_utf8, x.n_inputs = 1;
        CHECK(moxi_add_step(w, &x) == MOXI_E_ARG);
        CHECK(strstr(moxi_writer_errmsg(w), why[k]) != NULL);
    }
    CHECK_OK(moxi_add_step(w, &c)); /* a list of none says something */
    CHECK_OK(moxi_writer_finish_dataset(w, &g));
    moxi_writer_close(w);
    CHECK(ROW2(g, 3, "|", "|", "NA", "NA") && strcmp(history(g, "duration", 4), "no such row") == 0);
    moxi_close(g);

    /* every allocation fails once */
    for (at = 0, rc = MOXI_E_NOMEM; rc != MOXI_OK && at < 1000; at++) {
        const long live = heap_live;
        w = dataset_writer();
        CHECK_OK(moxi_add_dataset(w, f, NULL));
        heap_count = 0;
        heap_fail_at = at;
        rc = moxi_add_step(w, &d);
        heap_fail_at = -1;
        CHECK(rc == MOXI_OK || (rc == MOXI_E_NOMEM && moxi_writer_finish_dataset(w, &g) == MOXI_E_ARG));
        moxi_writer_close(w);
        CHECK(heap_live == live);
    }
    CHECK(rc == MOXI_OK);
    moxi_close(f);
    free(m.p);

    /* a duration of the type that the column has, and one that needs another */
    f = with_duration(&before, MOXI_UINT8);
    memset(&a, 0, sizeof a);
    a.duration = &minute;
    g = with_step(f, &a, NULL);
    CHECK(type_of_duration(g) == MOXI_UINT8 && strcmp(history(g, "duration", 0), "60") == 0 && strcmp(history(g, "duration", 1), "60") == 0);
    moxi_close(g);
    for (at = 0, rc = MOXI_E_NOMEM; rc != MOXI_OK && at < 1000; at++) {
        const long live = heap_live;
        w = dataset_writer();
        CHECK_OK(moxi_add_dataset(w, f, NULL));
        heap_count = 0;
        heap_fail_at = at;
        rc = moxi_add_step(w, &d);
        heap_fail_at = -1;
        CHECK(rc == MOXI_OK || rc == MOXI_E_NOMEM);
        moxi_writer_close(w);
        CHECK(heap_live == live);
    }
    a.duration = &half;
    g = with_step(f, &a, NULL);
    {
        moxi_field x;
        moxi_array r;
        CHECK(type_of_duration(g) == MOXI_FLOAT64);
        CHECK_OK(moxi_get_field(g, moxi_find_field(g, MOXI_OWNER_HISTORY, 0, "duration", 8), &x));
        CHECK_OK(moxi_read_array(g, x.array, &r));
        CHECK(((const double *)r.data)[0] == 60 && ((const double *)r.data)[1] == 0.5);
        moxi_free_array(g, &r);
    }
    moxi_close(g);
    moxi_close(f);
    /* an integer that float64 cannot hold beside a fraction */
    f = with_duration(&huge, MOXI_INT64);
    w = dataset_writer();
    CHECK_OK(moxi_add_dataset(w, f, NULL));
    a.environment = "{}";
    CHECK(moxi_add_step(w, &a) == MOXI_E_RANGE && strstr(moxi_writer_errmsg(w), "`duration`") != NULL);
    a.duration = &minute;
    CHECK_OK(moxi_add_step(w, &a));
    CHECK_OK(moxi_writer_finish_dataset(w, &g));
    moxi_writer_close(w);
    CHECK(type_of_duration(g) == MOXI_INT64 && strcmp(history(g, "environment", 0), "NA") == 0 && strcmp(history(g, "environment", 1), "{}") == 0);
    moxi_close(g);
    moxi_close(f);

    /* a column of lists of something else */
    w = dataset_writer();
    {
        static const uint64_t none[2] = {0, 0};
        moxi_array_spec s;
        uint32_t no;
        memset(&s, 0, sizeof s);
        s.type = MOXI_INT8;
        s.child_array = MOXI_NONE;
        s.data = none;
        CHECK_OK(moxi_add_array(w, &s, &s.child_array));
        s.type = MOXI_LIST;
        s.length = 1;
        CHECK_OK(moxi_add_array(w, &s, &no));
        CHECK_OK(moxi_add_field(w, MOXI_OWNER_HISTORY, 0, "citations", 9, no, MOXI_NONE, NULL));
    }
    CHECK(moxi_add_step(w, &d) == MOXI_E_ARG && strstr(moxi_writer_errmsg(w), "must have the type list of string (D14)") != NULL);
    moxi_writer_close(w);
#undef H1
#undef H2
}

/* Every allocation fails once. */
static void test_short_of_memory(moxi_file *f)
{
    uint32_t pick[3] = {2, 0, 1};
    long before = heap_live, at;
    int what, rc;
    moxi_axis x;
    moxi_info info;
    moxi_object last;
    moxi_get_info(f, &info);
    last.kind = MOXI_OWNER_AXIS;
    last.number = info.n_axes - 1;
    moxi_get_axis(f, 0, &x);
    if (x.length < 3) pick[0] = 0;
    for (what = 0; what < 5; what++)
        for (at = 0, rc = MOXI_E_NOMEM; rc != MOXI_OK; at++) {
            moxi_writer_options o = options();
            moxi_writer *w = NULL;
            moxi_file *g = NULL;
            moxi_change ch;
            membuf m;
            moxi_sink sink;
            memset(&m, 0, sizeof m);
            memset(&ch, 0, sizeof ch);
            sink.write = mem_write;
            sink.ctx = &m;
            ch.load = what == 1;
            if (what == 4) ch.drop = &last, ch.n_drop = last.number > 0; /* the last axis goes */
            else if (what >= 2) ch.entries = pick, ch.n_entries = x.length < 3 ? x.length > 0 : 3;
            heap_count = 0;
            heap_fail_at = at;
            rc = what == 3 ? moxi_writer_open(&sink, &o, &w) : moxi_writer_open_dataset(&o, &w);
            if (rc == MOXI_OK) rc = moxi_add_dataset(w, f, &ch);
            if (rc == MOXI_OK) rc = what == 3 ? moxi_writer_finish(w) : moxi_writer_finish_dataset(w, &g);
            heap_fail_at = -1;
            if (rc != MOXI_OK && rc != MOXI_E_NOMEM) printf("  %s\n", moxi_writer_errmsg(w));
            CHECK(rc == MOXI_OK || rc == MOXI_E_NOMEM);
            moxi_writer_close(w);
            moxi_close(g);
            free(m.p);
            if (heap_live != before) {
                CHECK(heap_live == before);
                printf("  allocation %ld of way %d\n", at, what);
                return;
            }
            if (at > 20000) break;
        }
}

/* ---- without copies, and in pieces -------------------------------------------- */

static int inside(const void *p, const membuf *m) { return (const uint8_t *)p >= m->p && (const uint8_t *)p < m->p + m->n; }

static void test_no_copies(void)
{
    enum { R = 400, C = 100 };
    static double x[R * C], y[R * C];
    static char names[R][8];
    const char *ids[R];
    static int one = 1;
    moxi_writer_options o = options();
    moxi_writer *w = NULL;
    moxi_sink sink;
    moxi_matrix_spec ms;
    moxi_matrix m;
    moxi_cells c;
    moxi_array a, b;
    moxi_file *f, *g;
    moxi_dense d;
    moxi_sparse s, t;
    membuf file, odd;
    uint32_t i, k, n;
    size_t before, whole;
    int same;
    for (i = 0; i < R * C; i++) x[i] = i % 3 == 0 ? 0 : (double)i / 7;
    for (i = 0; i < R; i++) sprintf(names[i], "n%u", (unsigned)i), ids[i] = names[i];
    memset(&ms, 0, sizeof ms);
    ms.name = "dense";
    ms.name_len = 5;
    ms.col_axis = 1;
    ms.row_map = ms.col_map = MOXI_NONE;
    ms.n_rows = R;
    ms.n_cols = C;
    memset(&c, 0, sizeof c);
    c.values.data = x;
    c.values.type = MOXI_FLOAT64;
    c.layout = MOXI_LAYOUT_DENSE;
    memset(&file, 0, sizeof file);
    sink.write = mem_write;
    sink.ctx = &file;
    o.chunk_entries = 1000; /* ten rows */

    /* a file with one matrix that can be used where it is, and others that cannot */
    CHECK_OK(moxi_writer_open(&sink, &o, &w));
    i = strings(w, ids, R);
    CHECK_OK(moxi_add_axis(w, "sample", 6, 0, i, NULL));
    i = strings(w, ids, C);
    CHECK_OK(moxi_add_axis(w, "asv", 3, 1, i, NULL));
    CHECK(moxi_writer_set_codec(w, 7) == MOXI_E_ARG);
    CHECK_OK(moxi_writer_set_codec(w, MOXI_CODEC_NONE));
    CHECK_OK(moxi_write_matrix(w, &ms, &c, NULL));
    c.layout = MOXI_LAYOUT_SPARSE;
    ms.name = "sparse", ms.name_len = 6;
    CHECK_OK(moxi_write_matrix(w, &ms, &c, NULL));
#ifndef MOXI_NO_ZSTD
    CHECK_OK(moxi_writer_set_codec(w, MOXI_CODEC_ZSTD));
#endif
    c.layout = MOXI_LAYOUT_DENSE;
    ms.name = "small", ms.name_len = 5;
    CHECK_OK(moxi_write_matrix(w, &ms, &c, NULL));
    CHECK_OK(moxi_writer_finish(w));
    moxi_writer_close(w);

    f = open_bytes(file.p, file.n);
    CHECK_OK(moxi_validate(f));
    CHECK_OK(moxi_get_matrix(f, 0, &m));
    CHECK(m.n_chunks == 40);
#if !defined(MOXI_TEST_FLIP_ORDER)
    if (*(const uint8_t *)&one == 1) { /* little-endian */
        moxi_chunk ch;
        CHECK_OK(moxi_read_matrix_array(f, 0, MOXI_FLOAT64, &a));
        CHECK(a.data != NULL && inside(a.data, &file) && a.length == R * C && memcmp(a.data, x, sizeof x) == 0);
        moxi_free_array(f, &a);
        moxi_get_matrix(f, 1, &m);
        moxi_get_chunk(f, m.first_chunk + 3, &ch);
        CHECK_OK(moxi_read_array(f, ch.indices_array, &a));
        CHECK(inside(a.data, &file));
        g = derive(f, NULL);
        CHECK_OK(moxi_read_array(g, ch.indices_array, &b)); /* also by way of a dataset */
        CHECK(a.data == b.data);
        moxi_free_array(g, &b);
        moxi_free_array(f, &a);
        moxi_close(g);
    }
#endif
    CHECK_OK(moxi_read_matrix_array(f, 0, MOXI_FLOAT32, &a)); /* another type */
    CHECK(a.data == NULL);
    CHECK_OK(moxi_read_matrix_array(f, 1, MOXI_FLOAT64, &a)); /* sparse */
    CHECK(a.data == NULL);
#ifndef MOXI_NO_ZSTD
    CHECK_OK(moxi_read_matrix_array(f, 2, MOXI_FLOAT64, &a)); /* compressed, in pieces */
    CHECK(a.data == NULL);
#endif
    CHECK(moxi_read_matrix_array(f, 3, MOXI_FLOAT64, &a) == MOXI_E_ARG);

    /* memory that is not aligned is copied */
    odd.n = file.n;
    odd.p = (uint8_t *)malloc(file.n + 1);
    if (odd.p == NULL) exit(2);
    memcpy(odd.p + 1, file.p, file.n);
    g = open_bytes(odd.p + 1, odd.n);
    CHECK_OK(moxi_validate(g));
    CHECK(same_dataset(f, g, 1));
    moxi_close(g);
    free(odd.p);

    /* chunk by chunk, it is the whole; and holds little */
    memset(&d, 0, sizeof d);
    d.type = MOXI_FLOAT64;
    for (n = 0; n < 3; n++) {
        moxi_get_matrix(f, n, &m);
        memset(y, 0, sizeof y);
        before = heap_peak = heap_bytes;
        for (k = 0; k < m.n_chunks; k++) {
            moxi_chunk ch;
            CHECK_OK(moxi_get_chunk(f, m.first_chunk + k, &ch));
            d.data = y + ch.row_start * C;
            CHECK_OK(moxi_read_matrix_dense(f, n, ch.row_start, ch.row_count, &d));
        }
        CHECK(memcmp(x, y, sizeof x) == 0);
        CHECK(heap_peak - before < 40000); /* of 320000 */
        /* by column: little more than the result, of 12 bytes an entry */
        for (i = 0; i < 2; i++) {
            memset(&s, 0, sizeof s);
            s.by_column = 1;
            before = heap_peak = heap_bytes;
            CHECK_OK(moxi_read_matrix_sparse(f, n, i * 25, i == 0 ? MOXI_ALL : 110, &s));
            whole = (size_t)s.n_entries * 12;
            CHECK(heap_peak - before < whole + whole / 40 + 45000);
            for (k = 0, same = 1; k < C; k++) {
                uint64_t j;
                for (j = s.offsets[k]; j < s.offsets[k + 1] && same; j++)
                    same = ((const double *)s.values)[j] == x[(i * 25 + s.indices[j]) * C + k] && (j == s.offsets[k] || s.indices[j] > s.indices[j - 1]);
            }
            memset(&t, 0, sizeof t);
            CHECK_OK(moxi_read_matrix_sparse(f, n, i * 25, i == 0 ? MOXI_ALL : 110, &t));
            CHECK(same && s.n_entries == t.n_entries && s.n_missing == 0 && s.validity == NULL);
            moxi_free_sparse(f, &t);
            moxi_free_sparse(f, &s);
        }
    }
    moxi_close(f);
    free(file.p);

    /* the caller's own matrix, lent to a dataset, comes back as it is */
    CHECK_OK(moxi_writer_open_dataset(&o, &w));
    i = strings(w, ids, R);
    CHECK_OK(moxi_add_axis(w, "sample", 6, 0, i, NULL));
    i = strings(w, ids, C);
    CHECK_OK(moxi_add_axis(w, "asv", 3, 1, i, NULL));
    c.values.release = give_back;
    c.values.release_ctx = &one;
    lent++;
    CHECK_OK(moxi_write_matrix(w, &ms, &c, NULL));
    CHECK_OK(moxi_writer_finish_dataset(w, &f));
    moxi_writer_close(w);
    CHECK_OK(moxi_read_matrix_array(f, 0, MOXI_FLOAT64, &a));
    CHECK(a.data == (const void *)x && a.length == R * C);
    moxi_free_array(f, &a);
    CHECK(lent == 1);
    moxi_close(f);
    CHECK(lent == 0);
}

static int closed = 0;
static void on_close(void *ctx) { closed += *(int *)ctx; }

/* The caller hears when nothing needs the memory of a file any more. */
static void test_release(const uint8_t *p, size_t n)
{
    static int one = 1;
    moxi_open_options o;
    moxi_file *f = NULL, *g;
    memset(&o, 0, sizeof o);
    o.allocator = heap();
    o.release = on_close;
    o.release_ctx = &one;
    CHECK(moxi_open_memory(p, n - 8, &o, &f) == MOXI_E_FORMAT && closed == 0);
    CHECK_OK(moxi_open_memory(p, n, &o, &f));
    g = derive(f, NULL);
    moxi_close(f);
    CHECK(closed == 0);
    CHECK_OK(moxi_validate(g));
    moxi_close(g);
    CHECK(closed == 1);
    closed = 0;
}

static uint8_t *read_bytes(const char *path, size_t *n)
{
    FILE *fp = fopen(path, "rb");
    uint8_t *p;
    long size;
    if (fp == NULL) exit(2);
    fseek(fp, 0, SEEK_END);
    size = ftell(fp);
    rewind(fp);
    p = (uint8_t *)malloc((size_t)size);
    if (p == NULL || fread(p, 1, (size_t)size, fp) != (size_t)size) exit(2);
    fclose(fp);
    *n = (size_t)size;
    return p;
}

int main(int argc, char **argv)
{
    int i;
    test_built();
    CHECK(lent == 0 && heap_live == 0);
    test_shared();
    test_derived();
    test_no_copies();
    test_steps();
    test_step_details();
    test_keys();
    test_no_key();
    test_link();
    test_add_file();
    CHECK(lent == 0 && heap_live == 0);
    for (i = 1; i < argc; i++) {
        size_t n;
        uint8_t *p = read_bytes(argv[i], &n);
        moxi_file *f = open_bytes(p, n);
        at_file = argv[i];
        if (f == NULL) continue;
        test_release(p, n);
        test_round_trip(f);
        test_choices(f);
        if (n < 200000) test_drops(f);
        if (n < 20000) test_short_of_memory(f);
        moxi_close(f);
        CHECK(heap_live == 0);
        free(p);
    }
    printf("datasets: %d files, %d checks, %d failed\n", argc - 1, n_checks, n_failed);
    return n_failed == 0 ? 0 : 1;
}
