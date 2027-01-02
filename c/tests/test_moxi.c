/*
 * Unit tests for the moxi reference library.
 *
 * Builds files in memory with the writer, reads them back with the reader,
 * and then damages them to check that the reader fails cleanly.
 */
#include "moxi.h"

#include <math.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
static void remove_utf8(const char *path)
{
    wchar_t wide[64];
    MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, 64);
    DeleteFileW(wide);
}
#else
static void remove_utf8(const char *path) { remove(path); }
#endif

static int n_checks = 0, n_failed = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        n_checks++;                                                              \
        if (!(cond)) {                                                           \
            n_failed++;                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);               \
        }                                                                        \
    } while (0)

#define CHECK_OK(expr)                                                           \
    do {                                                                         \
        int rc_ = (expr);                                                        \
        n_checks++;                                                              \
        if (rc_ != MOXI_OK) {                                                    \
            n_failed++;                                                          \
            printf("FAIL %s:%d: %s -> %d (%s)\n", __FILE__, __LINE__, #expr, rc_, moxi_strerror(rc_)); \
        }                                                                        \
    } while (0)

#define MX_COUNT(a) ((int)(sizeof(a) / sizeof(a)[0]))

/* ---- a growable memory sink ---------------------------------------------- */

typedef struct membuf {
    uint8_t *p;
    size_t n, cap;
} membuf;

static int mem_write(void *ctx, const void *buf, size_t n)
{
    membuf *m = (membuf *)ctx;
    if (m->n + n > m->cap) {
        size_t cap = m->cap ? m->cap * 2 : 4096;
        uint8_t *q;
        while (cap < m->n + n) cap *= 2;
        q = (uint8_t *)realloc(m->p, cap);
        if (q == NULL) return 1;
        m->p = q;
        m->cap = cap;
    }
    memcpy(m->p + m->n, buf, n);
    m->n += n;
    return 0;
}

static moxi_writer *open_writer(membuf *m, int codec, uint64_t chunk_entries)
{
    moxi_sink sink;
    moxi_writer_options o;
    moxi_writer *w = NULL;
    memset(m, 0, sizeof *m);
    sink.write = mem_write;
    sink.ctx = m;
    moxi_writer_options_init(&o);
    o.codec = codec;
    o.chunk_entries = chunk_entries;
    CHECK_OK(moxi_writer_open(&sink, &o, &w));
    return w;
}

static uint32_t add_str_attr(moxi_writer *w, uint8_t owner_type, uint32_t owner, const char *key, const char *value)
{
    uint32_t a = MOXI_NONE;
    CHECK_OK(moxi_add_strings(w, &value, NULL, 1, &a));
    CHECK_OK(moxi_add_attr(w, owner_type, owner, key, strlen(key), a, 1));
    return a;
}

/* What most tests need of the functions for numbers of any type. */
static moxi_values numbers(const void *data, uint8_t type, const uint8_t *validity)
{
    moxi_values v;
    memset(&v, 0, sizeof v);
    v.data = data;
    v.type = type;
    v.validity = validity;
    return v;
}

static int add_integers(moxi_writer *w, const int64_t *x, uint64_t n, const uint8_t *validity, uint32_t *no, uint8_t *type)
{
    moxi_values v = numbers(x, MOXI_INT64, validity);
    int rc = moxi_stored_type(&v, n, type);
    return rc != MOXI_OK ? rc : moxi_add_values(w, &v, n, MOXI_L_NONE, 0, no);
}

static int add_doubles(moxi_writer *w, const double *x, uint64_t n, const uint8_t *validity, uint32_t *no)
{
    moxi_values v = numbers(x, MOXI_FLOAT64, validity);
    return moxi_add_values(w, &v, n, MOXI_L_NONE, 0, no);
}

static int write_dense(moxi_writer *w, const moxi_matrix_spec *ms, const double *x, const uint8_t *validity, int integers, uint32_t *no)
{
    moxi_cells c;
    memset(&c, 0, sizeof c);
    c.values = numbers(x, MOXI_FLOAT64, validity);
    if (integers) c.values.store = MOXI_INTEGER;
    return moxi_write_matrix(w, ms, &c, no);
}

static int write_csr(moxi_writer *w, const moxi_matrix_spec *ms, const uint64_t *off, const uint32_t *idx, const double *x,
                     const uint8_t *validity, int integers, uint32_t *no)
{
    moxi_cells c;
    memset(&c, 0, sizeof c);
    c.values = numbers(x, MOXI_FLOAT64, validity);
    if (integers) c.values.store = MOXI_INTEGER;
    c.offsets = off;
    c.offsets_type = MOXI_UINT64;
    c.indices = idx;
    c.indices_type = MOXI_UINT32;
    c.n_entries = off != NULL ? off[ms->n_rows] : 0;
    return moxi_write_matrix(w, ms, &c, no);
}

/* With na 0, missing cells become zero. */
static int read_dense(moxi_file *f, uint32_t no, double *out, double na)
{
    moxi_dense d;
    memset(&d, 0, sizeof d);
    d.type = MOXI_FLOAT64;
    d.missing = na != 0 ? &na : NULL;
    d.data = out;
    return moxi_read_matrix_dense(f, no, 0, MOXI_ALL, &d);
}

static int read_dense_i32(moxi_file *f, uint32_t no, int32_t *out)
{
    moxi_dense d;
    memset(&d, 0, sizeof d);
    d.type = MOXI_INT32;
    d.data = out;
    return moxi_read_matrix_dense(f, no, 0, MOXI_ALL, &d);
}

typedef struct csr {
    moxi_sparse s;
    const uint64_t *offsets;
    const uint32_t *indices;
    const double *values;
} csr_t;

static int read_csr(moxi_file *f, uint32_t no, csr_t *c, double na)
{
    int rc;
    memset(c, 0, sizeof *c);
    c->s.type = MOXI_FLOAT64;
    c->s.missing = na != 0 ? &na : NULL;
    rc = moxi_read_matrix_sparse(f, no, 0, MOXI_ALL, &c->s);
    c->offsets = c->s.offsets;
    c->indices = c->s.indices;
    c->values = (const double *)c->s.values;
    return rc;
}

static int str_is(moxi_str s, const char *lit) { return s.len == strlen(lit) && memcmp(s.ptr, lit, s.len) == 0; }

/* ---- the reference dataset ----------------------------------------------- */

#define NS 5 /* samples  */
#define NF 4 /* features */

static const char *const SAMPLES[NS] = {"s1", "s2", "s3", "s4", ("s\xC3\xA9" "5")};
static const char *const FEATURES[NF] = {"asv1", "asv2", "asv3", "asv4"};
/* row-major, samples by features */
static const double COUNTS[NS * NF] = {0, 5, 0, 0, 7, 0, 0, 300, 0, 0, 0, 0, 1, 0, 70000, 0, 0, 0, 0, 2};
static const double DIST[NS * NS] = {0,   0.5, 1.5, 2.5, 3.5, 0.5, 0,   4.5, 5.5, 6.5, 1.5, 4.5, 0,
                                     7.5, 8.5, 2.5, 5.5, 7.5, 0,   9.5, 3.5, 6.5, 8.5, 9.5, 0};

static void build(membuf *m, int codec, uint64_t chunk_entries)
{
    moxi_writer *w = open_writer(m, codec, chunk_entries);
    moxi_matrix_spec ms;
    moxi_tree_spec ts;
    moxi_array_spec as;
    uint32_t ids, sample_axis, feature_axis, a, lv, f_age, f_site, f_note, f_date, f_k, f_p, f_conf, mat, tree, hier;
    uint8_t type;

    CHECK_OK(moxi_add_strings(w, SAMPLES, NULL, NS, &ids));
    CHECK_OK(moxi_add_axis(w, "samples", 7, 0, ids, &sample_axis));
    CHECK_OK(moxi_add_strings(w, FEATURES, NULL, NF, &ids));
    CHECK_OK(moxi_add_axis(w, "asv", 3, 1, ids, &feature_axis));
    CHECK(sample_axis == 0 && feature_axis == 1);

    /* Sample fields: narrowed integers with a missing value, an enum, strings
     * with a missing value, dates before and after 1970. Added out of owner
     * order on purpose, to exercise the sort on finish. */
    {
        const double kingdom_conf[NF] = {0.99, 0.5, 0.25, 1.0};
        const char *const kingdom[NF] = {"Bacteria", "Bacteria", "Archaea", NULL};
        const char *const phylum[NF] = {"Firmicutes", "Bacteroidota", NULL, NULL};
        CHECK_OK(moxi_add_strings(w, kingdom, NULL, NF, &a));
        CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, feature_axis, "Kingdom", 7, a, MOXI_NONE, &f_k));
        CHECK_OK(moxi_add_strings(w, phylum, NULL, NF, &a));
        CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, feature_axis, "Phylum", 6, a, MOXI_NONE, &f_p));
        CHECK_OK(add_doubles(w, kingdom_conf, NF, NULL, &a));
        CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, feature_axis, "Kingdom confidence", 18, a, MOXI_NONE, &f_conf));
    }
    {
        const int64_t age[NS] = {34, 61, 0, 250, 47};
        const uint8_t age_valid[1] = {0x1B}; /* element 2 missing */
        const char *const levels[2] = {"gut", "skin"};
        const uint8_t codes[NS] = {0, 1, 1, 0, 0};
        moxi_values v = numbers(codes, MOXI_UINT8, NULL);
        const char *const note[NS] = {"first", "", NULL, "tab\tinside", "\xE6\x97\xA5\xE6\x9C\xAC"};
        const int32_t dates[NS] = {-3653, 0, 19000, 20000, -1};
        CHECK_OK(add_integers(w, age, NS, age_valid, &a, &type));
        CHECK(type == MOXI_UINT8);
        CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, sample_axis, "age", 3, a, MOXI_NONE, &f_age));
        CHECK_OK(moxi_add_strings(w, levels, NULL, 2, &lv));
        CHECK_OK(moxi_add_enum(w, &v, NS, lv, 0, &a));
        CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, sample_axis, "body site", 9, a, MOXI_NONE, &f_site));
        CHECK_OK(moxi_add_strings(w, note, NULL, NS, &a));
        CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, sample_axis, "note", 4, a, MOXI_NONE, &f_note));
        memset(&as, 0, sizeof as);
        as.type = MOXI_INT32;
        as.logical = MOXI_L_DATE;
        as.child_array = MOXI_NONE;
        as.length = NS;
        as.data = dates;
        CHECK_OK(moxi_add_array(w, &as, &a));
        CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, sample_axis, "collection_date", 15, a, MOXI_NONE, &f_date));
    }
    add_str_attr(w, MOXI_OWNER_FIELD, f_age, "unit", "years");
    add_str_attr(w, MOXI_OWNER_FIELD, f_k, "description", "top rank");

    /* A sparse count matrix and a symmetric distance matrix. */
    memset(&ms, 0, sizeof ms);
    ms.name = "counts";
    ms.name_len = 6;
    ms.row_axis = sample_axis;
    ms.col_axis = feature_axis;
    ms.row_map = MOXI_NONE;
    ms.col_map = MOXI_NONE;
    ms.n_rows = NS;
    ms.n_cols = NF;
    CHECK_OK(write_dense(w, &ms, COUNTS, NULL, 1, &mat));
    add_str_attr(w, MOXI_OWNER_MATRIX, mat, "value_type", "count");
    ms.name = "bray";
    ms.name_len = 4;
    ms.col_axis = sample_axis;
    ms.n_cols = NS;
    ms.symmetric = 1;
    CHECK_OK(write_dense(w, &ms, DIST, NULL, 0, &mat));

    /* A tree: ((asv1, asv2), asv3) with asv4 left out. */
    {
        const uint32_t parent[6] = {4, 4, 5, MOXI_NONE, 5, MOXI_NONE};
        const double length[6] = {0.1, 0.2, 0.3, 0, 0.05, 0};
        const char *const labels[2] = {"inner", NULL};
        uint32_t pa, la, ba;
        memset(&as, 0, sizeof as);
        as.type = MOXI_UINT32;
        as.child_array = MOXI_NONE;
        as.length = 6;
        as.data = parent;
        CHECK_OK(moxi_add_array(w, &as, &pa));
        as.type = MOXI_FLOAT64;
        as.data = length;
        CHECK_OK(moxi_add_array(w, &as, &la));
        CHECK_OK(moxi_add_strings(w, labels, NULL, 2, &ba));
        memset(&ts, 0, sizeof ts);
        ts.name = "phylogeny";
        ts.name_len = 9;
        ts.axis = feature_axis;
        ts.rooted = 1;
        ts.n_nodes = 6;
        ts.parent_array = pa;
        ts.length_array = la;
        ts.label_array = ba;
        ts.support_array = MOXI_NONE;
        CHECK_OK(moxi_add_tree(w, &ts, &tree));
    }
    {
        uint32_t fields[2], conf[2];
        fields[0] = f_k;
        fields[1] = f_p;
        conf[0] = f_conf;
        conf[1] = MOXI_NONE;
        CHECK_OK(moxi_add_hierarchy(w, "taxonomy", 8, feature_axis, fields, conf, 2, &hier));
        add_str_attr(w, MOXI_OWNER_HIERARCHY, hier, "source", "SILVA");
    }
    add_str_attr(w, MOXI_OWNER_FILE, 0, "title", "unit test");
    add_str_attr(w, MOXI_OWNER_FILE, 0, "default", "counts");
    CHECK_OK(moxi_set_file_written(w, -86400000000LL)); /* a day before 1970 */
    CHECK(moxi_set_file_written(w, 2000000) == MOXI_E_ARG); /* set twice */
    CHECK(moxi_set_file_writer(w, "") == MOXI_E_ARG);
    CHECK_OK(moxi_set_file_writer(w, "test_moxi 1.0"));
    {
        const char *const tools[2] = {"moxi-test", "moxi-test"};
        CHECK_OK(moxi_add_strings(w, tools, NULL, 2, &a));
        CHECK_OK(moxi_add_field(w, MOXI_OWNER_HISTORY, 0, "tool", 4, a, MOXI_NONE, NULL));
    }
    CHECK_OK(moxi_writer_finish(w));
    if (moxi_writer_errmsg(w)[0] != '\0') printf("writer: %s\n", moxi_writer_errmsg(w));
    moxi_writer_close(w);
}

static void verify(const membuf *m)
{
    moxi_open_options oo;
    moxi_file *f = NULL;
    moxi_info info;
    moxi_axis ax;
    moxi_field fd;
    moxi_matrix mx;
    moxi_tree tr;
    moxi_hierarchy hi;
    moxi_level lv;
    moxi_attr at;
    moxi_array a, child;
    moxi_str s;
    csr_t csr;
    char err[256] = "";
    double dense[NS * NS], age[NS];
    const double minus_one = -1;
    int32_t counts[NS * NF];
    uint32_t first, count, no, i;
    uint64_t parent[6];

    memset(&oo, 0, sizeof oo);
    oo.errbuf = err;
    oo.errbuf_size = sizeof err;
    CHECK_OK(moxi_open_memory(m->p, m->n, &oo, &f));
    if (f == NULL) {
        printf("open: %s\n", err);
        return;
    }
    CHECK_OK(moxi_validate(f));
    if (moxi_errmsg(f)[0] != '\0') printf("validate: %s\n", moxi_errmsg(f));
    CHECK_OK(moxi_get_info(f, &info));
    CHECK(info.n_axes == 2 && info.n_matrices == 2 && info.n_trees == 1 && info.n_hierarchies == 1);
    CHECK(info.minor == MOXI_FORMAT_MINOR && info.n_attrs == 8 && info.n_fields == 8 && info.n_levels == 2 && info.file_size == m->n && m->n % 8 == 0);

    CHECK_OK(moxi_get_axis(f, 0, &ax));
    CHECK(str_is(ax.name, "samples") && ax.is_feature == 0 && ax.length == NS);
    CHECK_OK(moxi_read_array(f, ax.ids_array, &a));
    CHECK_OK(moxi_array_string(&a, 4, &s));
    CHECK(str_is(s, SAMPLES[4]));
    moxi_free_array(f, &a);
    CHECK(moxi_find_axis(f, "asv", 3) == 1 && moxi_find_axis(f, "nope", 4) == MOXI_NONE);

    /* Fields come back grouped by owner, in the order they were added. */
    moxi_fields_of(f, MOXI_OWNER_AXIS, 0, &first, &count);
    CHECK(first == 0 && count == 4);
    CHECK_OK(moxi_get_field(f, 0, &fd));
    CHECK(str_is(fd.name, "age"));
    CHECK_OK(moxi_read_array(f, fd.array, &a));
    CHECK(a.type == MOXI_UINT8 && a.null_count == 1 && a.validity != NULL);
    CHECK_OK(moxi_array_copy(&a, MOXI_FLOAT64, age, &minus_one));
    CHECK(age[0] == 34 && age[2] == -1.0 && age[3] == 250);
    moxi_free_array(f, &a);
    no = moxi_find_attr(f, MOXI_OWNER_FIELD, 0, "unit", 4);
    CHECK(no != MOXI_NONE);

    no = moxi_find_field(f, MOXI_OWNER_AXIS, 0, "body site", 9);
    CHECK_OK(moxi_get_field(f, no, &fd));
    CHECK_OK(moxi_read_array(f, fd.array, &a));
    CHECK(a.logical == MOXI_L_ENUM && a.type == MOXI_UINT8 && ((const uint8_t *)a.data)[1] == 1);
    CHECK_OK(moxi_read_array(f, a.child_array, &child));
    CHECK_OK(moxi_array_string(&child, 1, &s));
    CHECK(str_is(s, "skin"));
    moxi_free_array(f, &child);
    moxi_free_array(f, &a);

    no = moxi_find_field(f, MOXI_OWNER_AXIS, 0, "note", 4);
    CHECK_OK(moxi_get_field(f, no, &fd));
    CHECK_OK(moxi_read_array(f, fd.array, &a));
    CHECK(a.null_count == 1);
    CHECK_OK(moxi_array_string(&a, 1, &s));
    CHECK(s.ptr != NULL && s.len == 0);
    CHECK_OK(moxi_array_string(&a, 2, &s));
    CHECK(s.ptr == NULL);
    CHECK_OK(moxi_array_string(&a, 3, &s));
    CHECK(str_is(s, "tab\tinside"));
    moxi_free_array(f, &a);

    no = moxi_find_field(f, MOXI_OWNER_AXIS, 0, "collection_date", 15);
    CHECK_OK(moxi_get_field(f, no, &fd));
    CHECK_OK(moxi_read_array(f, fd.array, &a));
    CHECK(a.logical == MOXI_L_DATE && ((const int32_t *)a.data)[0] == -3653);
    moxi_free_array(f, &a);

    moxi_fields_of(f, MOXI_OWNER_HISTORY, 0, &first, &count);
    CHECK(count == 1 && first == 7);

    /* Matrices. */
    CHECK_OK(moxi_default_matrix(f, &no));
    CHECK(no == 0);
    CHECK_OK(moxi_get_matrix(f, 0, &mx));
    /* 20 cells of 4 bytes are smaller dense than 6 entries stored sparse */
    CHECK(str_is(mx.name, "counts") && (mx.flags & MOXI_MATRIX_SPARSE) == 0 && mx.elem_type == MOXI_UINT32);
    CHECK(mx.n_stored == NS * NF);
    CHECK_OK(read_dense_i32(f, 0, counts));
    for (i = 0; i < NS * NF; i++) CHECK((double)counts[i] == COUNTS[i]);
    CHECK_OK(read_csr(f, 0, &csr, 0.0));
    CHECK(csr.s.n_entries == 6 && csr.offsets[NS] == 6 && csr.indices[0] == 1 && csr.values[0] == 5);
    CHECK(csr.offsets[2] == 3 && csr.offsets[3] == 3 && csr.s.validity == NULL);
    moxi_free_sparse(f, &csr.s);

    CHECK_OK(moxi_get_matrix(f, 1, &mx));
    CHECK(str_is(mx.name, "bray") && (mx.flags & MOXI_MATRIX_SYMMETRIC) != 0 && mx.elem_type == MOXI_FLOAT64);
    CHECK((mx.flags & MOXI_MATRIX_SPARSE) == 0 && mx.n_stored == NS * (NS + 1) / 2);
    CHECK_OK(read_dense(f, 1, dense, -1.0));
    for (i = 0; i < NS * NS; i++) CHECK(dense[i] == DIST[i]);
    CHECK_OK(read_csr(f, 1, &csr, 0.0));
    CHECK(csr.s.n_entries == NS * (NS - 1));
    CHECK(csr.indices[0] == 1 && csr.values[0] == 0.5 && csr.indices[4] == 0 && csr.values[4] == 0.5);
    moxi_free_sparse(f, &csr.s);
    {
        int32_t wide[NS * NS];
        CHECK(read_dense_i32(f, 1, wide) == MOXI_E_RANGE); /* 0.5 is not an integer */
    }

    /* Tree and hierarchy. */
    CHECK_OK(moxi_get_tree(f, 0, &tr));
    CHECK(str_is(tr.name, "phylogeny") && tr.n_nodes == 6 && (tr.flags & MOXI_TREE_ROOTED) != 0);
    CHECK_OK(moxi_read_array(f, tr.parent_array, &a));
    CHECK_OK(moxi_array_copy(&a, MOXI_UINT64, parent, NULL));
    CHECK(parent[0] == 4 && parent[3] == MOXI_NONE && parent[5] == MOXI_NONE);
    moxi_free_array(f, &a);
    CHECK_OK(moxi_get_hierarchy(f, 0, &hi));
    CHECK(str_is(hi.name, "taxonomy") && hi.n_levels == 2);
    CHECK_OK(moxi_get_level(f, hi.first_level, &lv));
    CHECK_OK(moxi_get_field(f, lv.field, &fd));
    CHECK(str_is(fd.name, "Kingdom"));
    CHECK_OK(moxi_get_field(f, lv.confidence_field, &fd));
    CHECK(str_is(fd.name, "Kingdom confidence"));
    CHECK_OK(moxi_get_level(f, hi.first_level + 1, &lv));
    CHECK(lv.confidence_field == MOXI_NONE);

    /* Attributes are sorted by owner, then key. */
    moxi_attrs_of(f, MOXI_OWNER_FILE, 0, &first, &count);
    CHECK(first == 0 && count == 4);
    CHECK_OK(moxi_get_attr(f, 0, &at));
    CHECK(str_is(at.key, "default") && (at.flags & MOXI_ATTR_SCALAR) != 0);
    CHECK_OK(moxi_get_attr(f, 1, &at));
    CHECK(str_is(at.key, "file_writer"));
    CHECK_OK(moxi_read_array(f, at.array, &a));
    CHECK_OK(moxi_array_string(&a, 0, &s));
    CHECK(str_is(s, "test_moxi 1.0"));
    moxi_free_array(f, &a);
    CHECK_OK(moxi_get_attr(f, 2, &at));
    CHECK(str_is(at.key, "file_written"));
    CHECK_OK(moxi_read_array(f, at.array, &a));
    CHECK(a.logical == MOXI_L_DATETIME && ((const int64_t *)a.data)[0] == -86400000000LL);
    moxi_free_array(f, &a);
    CHECK_OK(moxi_get_attr(f, 3, &at));
    CHECK(str_is(at.key, "title"));
    {
        /* the stored hash matches the bytes of the file */
        char text[65];
        moxi_sha256_text(info.sha256, text);
        CHECK(strlen(text) == 64 && strspn(text, "0123456789abcdef") == 64);
        CHECK_OK(moxi_verify_sha256(f));
    }
    moxi_close(f);
}

/* ---- targeted checks ----------------------------------------------------- */

static void test_types(void)
{
    membuf m;
    moxi_writer *w = open_writer(&m, -1, 0);
    moxi_file *f = NULL;
    moxi_array a;
    uint32_t ids, no[8];
    uint8_t type;
    const char *const one[1] = {"only"};
    const double whole[3] = {-5, 0, 70000}, frac[2] = {0.5, 1}, negzero[2] = {-0.0, 1};
    const int64_t some_neg[3] = {-5, 0, 70000}, big[2] = {0, 5000000000LL}, ints[3] = {0, 65535, 3};
    const uint64_t offs[4] = {0, 2, 2, 5};
    const uint16_t child_vals[5] = {1, 2, 3, 4, 5};
    const uint8_t bools[1] = {0xFF}, bool_valid[1] = {0x05};
    moxi_array_spec as;
    int64_t i64[3];

    CHECK_OK(moxi_add_strings(w, one, NULL, 1, &ids));
    CHECK_OK(moxi_add_axis(w, "samples", 7, 0, ids, NULL));
    /* integers take the narrowest type; doubles stay doubles, also whole ones */
    CHECK_OK(add_integers(w, some_neg, 3, NULL, &no[0], &type));
    CHECK(type == MOXI_INT32);
    CHECK_OK(add_doubles(w, frac, 2, NULL, &no[1]));
    CHECK_OK(add_doubles(w, negzero, 2, NULL, &no[2]));
    CHECK_OK(add_integers(w, big, 2, NULL, &no[3], &type));
    CHECK(type == MOXI_UINT64);
    CHECK_OK(add_doubles(w, whole, 3, NULL, &no[4]));
    CHECK_OK(add_integers(w, ints, 3, NULL, &no[5], &type));
    CHECK(type == MOXI_UINT16);
    /* list of uint16: [1,2], [], [3,4,5] */
    memset(&as, 0, sizeof as);
    as.type = MOXI_UINT16;
    as.child_array = MOXI_NONE;
    as.length = 5;
    as.data = child_vals;
    CHECK_OK(moxi_add_array(w, &as, &no[6]));
    as.type = MOXI_LIST;
    as.child_array = no[6];
    as.length = 3;
    as.data = offs;
    CHECK_OK(moxi_add_array(w, &as, &no[6]));
    /* no lists of lists */
    as.child_array = no[6];
    CHECK(moxi_add_array(w, &as, &ids) == MOXI_E_ARG);
    /* bool with a missing element: unused bits and hidden data are cleared */
    memset(&as, 0, sizeof as);
    as.type = MOXI_BOOL;
    as.child_array = MOXI_NONE;
    as.length = 3;
    as.data = bools;
    as.validity = bool_valid;
    CHECK_OK(moxi_add_array(w, &as, &no[7]));
    /* things the writer must refuse */
    as.type = MOXI_FLOAT64;
    as.logical = MOXI_L_ENUM;
    as.validity = NULL;
    as.data = whole;
    CHECK(moxi_add_array(w, &as, &ids) == MOXI_E_ARG);
    {
        const uint64_t bad_offs[3] = {0, 3, 2};
        memset(&as, 0, sizeof as);
        as.type = MOXI_STRING;
        as.child_array = MOXI_NONE;
        as.length = 2;
        as.data = bad_offs;
        as.extra = (const uint8_t *)"abc";
        CHECK(moxi_add_array(w, &as, &ids) == MOXI_E_ARG);
    }
    {
        const char *const bad_utf8[1] = {"\xC3\x28"};
        CHECK(moxi_add_strings(w, bad_utf8, NULL, 1, &ids) == MOXI_E_ARG);
    }
    CHECK_OK(moxi_writer_finish(w));
    moxi_writer_close(w);

    CHECK_OK(moxi_open_memory(m.p, m.n, NULL, &f));
    if (f != NULL) {
        CHECK_OK(moxi_validate(f));
        CHECK_OK(moxi_read_array(f, no[0], &a));
        CHECK_OK(moxi_array_copy(&a, MOXI_INT64, i64, NULL));
        CHECK(i64[0] == -5 && i64[2] == 70000);
        moxi_free_array(f, &a);
        CHECK_OK(moxi_read_array(f, no[2], &a));
        CHECK(signbit(((const double *)a.data)[0]));
        moxi_free_array(f, &a);
        CHECK_OK(moxi_read_array(f, no[4], &a));
        CHECK(a.type == MOXI_FLOAT64 && ((const double *)a.data)[2] == 70000);
        moxi_free_array(f, &a);
        CHECK_OK(moxi_read_array(f, no[3], &a));
        CHECK(((const uint64_t *)a.data)[1] == 5000000000ull);
        CHECK(moxi_array_copy(&a, MOXI_INT32, i64, NULL) == MOXI_E_RANGE);
        moxi_free_array(f, &a);
        CHECK_OK(moxi_read_array(f, no[6], &a));
        CHECK(a.type == MOXI_LIST && ((const uint64_t *)a.data)[3] == 5);
        moxi_free_array(f, &a);
        CHECK_OK(moxi_read_array(f, no[7], &a));
        CHECK(a.null_count == 1 && ((const uint8_t *)a.data)[0] == 0x05);
        moxi_free_array(f, &a);
        moxi_close(f);
    }
    free(m.p);
}

/* Matrices: missing values, chunking, CSR input, negative zero, defaults. */
static void test_matrices(void)
{
    enum { R = 6, C = 7 };
    membuf m;
    moxi_writer *w = open_writer(&m, -1, 10); /* tiny chunks */
    moxi_file *f = NULL;
    moxi_matrix_spec ms;
    moxi_matrix mx;
    csr_t csr;
    uint32_t ids, cid, no;
    const char *const rows[R] = {"a", "b", "c", "d", "e", "f"};
    const char *const cols[C] = {"p", "q", "r", "s", "t", "u", "v"};
    double x[R * C], back[R * C], full[R * R], fback[R * R];
    uint8_t valid[(R * C + 7) / 8];
    uint64_t off[R + 1];
    uint32_t idx[R * C];
    double val[R * C];
    int i, j, n = 0;

    memset(valid, 0xFF, sizeof valid);
    for (i = 0; i < R; i++)
        for (j = 0; j < C; j++) x[i * C + j] = 0.25 * (i + 1) + j;
    valid[1] &= (uint8_t)~0x04; /* cell 10 missing */
    x[3] = -0.0;

    CHECK_OK(moxi_add_strings(w, rows, NULL, R, &ids));
    CHECK_OK(moxi_add_axis(w, "samples", 7, 0, ids, NULL));
    CHECK_OK(moxi_add_strings(w, cols, NULL, C, &cid));
    CHECK_OK(moxi_add_axis(w, "metabolite", 10, 1, cid, NULL));

    memset(&ms, 0, sizeof ms);
    ms.name = "dense";
    ms.name_len = 5;
    ms.row_axis = 0;
    ms.col_axis = 1;
    ms.row_map = MOXI_NONE;
    ms.col_map = MOXI_NONE;
    ms.n_rows = R;
    ms.n_cols = C;
    CHECK(write_dense(w, &ms, x, valid, 1, NULL) == MOXI_E_RANGE); /* not whole */
    CHECK_OK(write_dense(w, &ms, x, valid, 0, NULL));

    /* The same shape from CSR input, very sparse, with one missing entry and
     * one explicit zero that must be dropped. */
    for (i = 0; i < R; i++) {
        off[i] = (uint64_t)n;
        if (i % 2 == 0) {
            idx[n] = (uint32_t)i;
            val[n] = i == 2 ? 0.0 : 1000.0 * (i + 1);
            n++;
        }
    }
    off[R] = (uint64_t)n;
    ms.name = "sparse";
    ms.name_len = 6;
    {
        uint8_t ev[1] = {0x07};
        ev[0] &= (uint8_t)~0x01; /* entry 0 missing */
        CHECK_OK(write_csr(w, &ms, off, idx, val, ev, 1, NULL));
    }

    /* Symmetric and sparse. */
    memset(full, 0, sizeof full);
    full[1 * R + 0] = full[0 * R + 1] = 3;
    full[5 * R + 2] = full[2 * R + 5] = 9;
    full[4 * R + 4] = 1;
    ms.name = "network";
    ms.name_len = 7;
    ms.col_axis = 0;
    ms.n_cols = R;
    ms.symmetric = 1;
    CHECK_OK(write_dense(w, &ms, full, NULL, 1, NULL));
    ms.name = "doubles";
    CHECK_OK(write_dense(w, &ms, full, NULL, 0, NULL));
    CHECK_OK(moxi_writer_finish(w));
    moxi_writer_close(w);

    CHECK_OK(moxi_open_memory(m.p, m.n, NULL, &f));
    if (f != NULL) {
        CHECK_OK(moxi_validate(f));
        if (moxi_errmsg(f)[0] != '\0') printf("validate: %s\n", moxi_errmsg(f));
        CHECK_OK(moxi_get_matrix(f, 0, &mx));
        CHECK((mx.flags & MOXI_MATRIX_SPARSE) == 0 && mx.elem_type == MOXI_FLOAT64 && mx.n_chunks == R);
        CHECK_OK(read_dense(f, 0, back, -99.0));
        for (i = 0; i < R * C; i++) CHECK(i == 10 ? back[i] == -99.0 : back[i] == x[i]);
        CHECK(signbit(back[3]));

        CHECK_OK(moxi_get_matrix(f, 1, &mx));
        CHECK((mx.flags & MOXI_MATRIX_SPARSE) != 0 && mx.elem_type == MOXI_UINT16 && mx.n_stored == 2);
        CHECK_OK(read_csr(f, 1, &csr, -1.0));
        CHECK(csr.s.n_entries == 2 && csr.s.validity != NULL && csr.values[0] == -1.0 && csr.values[1] == 5000.0);
        CHECK(csr.indices[0] == 0 && csr.indices[1] == 4 && !MOXI_BIT(csr.s.validity, 0) && MOXI_BIT(csr.s.validity, 1));
        moxi_free_sparse(f, &csr.s);

        CHECK_OK(moxi_get_matrix(f, 2, &mx));
        CHECK((mx.flags & MOXI_MATRIX_SPARSE) == 0 && (mx.flags & MOXI_MATRIX_SYMMETRIC) != 0 && mx.n_stored == 21);
        CHECK(mx.elem_type == MOXI_UINT8);
        CHECK_OK(read_dense(f, 2, fback, 0.0));
        for (i = 0; i < R * R; i++) CHECK(fback[i] == full[i]);
        CHECK_OK(read_csr(f, 2, &csr, 0.0));
        CHECK(csr.s.n_entries == 5 && csr.indices[0] == 1 && csr.offsets[2] == 2 && csr.indices[2] == 5);
        moxi_free_sparse(f, &csr.s);

        /* whole numbers, but given as floating point */
        CHECK_OK(moxi_get_matrix(f, 3, &mx));
        CHECK(mx.elem_type == MOXI_FLOAT64);

        /* four matrices and no `default` attribute: the first */
        CHECK(moxi_default_matrix(f, &no) == MOXI_OK && no == 0);
        moxi_close(f);
    }
    free(m.p);
}

/* A symmetric matrix large and empty enough to be stored sparse. */
static void test_symmetric_sparse(void)
{
    enum { N = 40 };
    membuf m;
    moxi_writer *w = open_writer(&m, -1, 0);
    moxi_file *f = NULL;
    moxi_matrix_spec ms;
    moxi_matrix mx;
    csr_t csr;
    char names[N][8];
    const char *ptrs[N];
    static double full[N * N], back[N * N];
    uint32_t ids;
    int i;
    for (i = 0; i < N; i++) {
        sprintf(names[i], "n%d", i);
        ptrs[i] = names[i];
    }
    memset(full, 0, sizeof full);
    full[7 * N + 3] = full[3 * N + 7] = 2.5;
    full[39 * N + 0] = full[0 * N + 39] = -1;
    full[20 * N + 20] = 4;
    CHECK_OK(moxi_add_strings(w, ptrs, NULL, N, &ids));
    CHECK_OK(moxi_add_axis(w, "samples", 7, 0, ids, NULL));
    memset(&ms, 0, sizeof ms);
    ms.name = "network";
    ms.name_len = 7;
    ms.row_map = MOXI_NONE;
    ms.col_map = MOXI_NONE;
    ms.n_rows = N;
    ms.n_cols = N;
    ms.symmetric = 1;
    CHECK_OK(write_dense(w, &ms, full, NULL, 0, NULL));
    CHECK_OK(moxi_writer_finish(w));
    moxi_writer_close(w);
    CHECK_OK(moxi_open_memory(m.p, m.n, NULL, &f));
    if (f != NULL) {
        CHECK_OK(moxi_validate(f));
        CHECK_OK(moxi_get_matrix(f, 0, &mx));
        CHECK((mx.flags & MOXI_MATRIX_SPARSE) != 0 && (mx.flags & MOXI_MATRIX_SYMMETRIC) != 0 && mx.n_stored == 3);
        CHECK(mx.elem_type == MOXI_FLOAT64);
        CHECK_OK(read_dense(f, 0, back, 0.0));
        for (i = 0; i < N * N; i++) CHECK(back[i] == full[i]);
        CHECK_OK(read_csr(f, 0, &csr, 0.0));
        CHECK(csr.s.n_entries == 5 && csr.indices[0] == 39 && csr.values[0] == -1 && csr.offsets[4] == 2);
        CHECK(csr.indices[1] == 7 && csr.indices[2] == 3 && csr.indices[3] == 20 && csr.indices[4] == 0);
        moxi_free_sparse(f, &csr.s);
        CHECK_OK(moxi_default_matrix(f, &ids));
        CHECK(ids == 0);
        moxi_close(f);
    }
    free(m.p);
}

/* A sparse matrix that leaves out what is missing, and not its zeros (F10.2). */
static void test_implicit_missing(void)
{
    static const char *const names[3] = {"a", "b", "c"};
    /* 0 is missing in ok: rows a: 0, 5, NA; b: NA, NA, NA; c: 2, NA, 0 */
    static const double x[9] = {0, 5, 0, 0, 0, 0, 2, 0, 0};
    static const uint8_t yes[9] = {1, 1, 0, 1, 1, 1, 1, 0, 1};
    const uint8_t valid[2] = {0x43, 0x01}, some[1] = {0x02}, all[1] = {0x03};
    const uint64_t off[3] = {0, 1, 2};
    const uint32_t idx[2] = {0, 1};
    membuf m;
    moxi_writer *w = open_writer(&m, MOXI_CODEC_NONE, 0);
    moxi_file *f = NULL;
    moxi_matrix_spec ms;
    moxi_cells c;
    moxi_matrix mx;
    moxi_chunk ch;
    moxi_array_info a;
    moxi_dense d;
    moxi_sparse s;
    double back[9];
    uint8_t bits[2], sevens[3] = {7, 7, 7};
    uint32_t ids, no, v, ix, of;
    int i;
    CHECK_OK(moxi_add_strings(w, names, NULL, 3, &ids));
    CHECK_OK(moxi_add_axis(w, "samples", 7, 0, ids, NULL));
    memset(&ms, 0, sizeof ms);
    ms.name = "m";
    ms.name_len = 1;
    ms.row_map = ms.col_map = MOXI_NONE;
    ms.n_rows = ms.n_cols = 3;
    memset(&c, 0, sizeof c);
    c.values = numbers(x, MOXI_FLOAT64, valid);
    c.layout = MOXI_LAYOUT_DENSE;
    c.implicit = MOXI_IMPLICIT_MISSING;
    CHECK(moxi_write_matrix(w, &ms, &c, NULL) == MOXI_E_ARG);
    CHECK(moxi_begin_matrix(w, &ms, MOXI_FLOAT64, MOXI_LAYOUT_DENSE, MOXI_IMPLICIT_MISSING, &no) == MOXI_E_ARG);
    CHECK(moxi_begin_matrix(w, &ms, MOXI_FLOAT64, 0, 0, &no) == MOXI_E_ARG);
    CHECK(moxi_begin_matrix(w, &ms, MOXI_FLOAT64, MOXI_LAYOUT_SPARSE, 3, &no) == MOXI_E_ARG);
    c.layout = MOXI_LAYOUT_SPARSE;
    CHECK_OK(moxi_write_matrix(w, &ms, &c, &no));
    /* true and false: the values are needed as soon as one is false */
    ms.name = "b";
    c.values.store = MOXI_BOOL;
    c.values.data = yes;
    c.values.type = MOXI_UINT8;
    CHECK_OK(moxi_write_matrix(w, &ms, &c, &no));
    c.values.data = sevens; /* and nothing is known of any cell */
    c.values.validity = NULL;
    c.values.store = 0;
    c.n_entries = 0;
    c.offsets = calloc(4, 8);
    c.offsets_type = MOXI_UINT64;
    c.unlisted_missing = 1;
    ms.name = "e";
    CHECK_OK(moxi_write_matrix(w, &ms, &c, &no));
    free((void *)c.offsets);
    CHECK_OK(moxi_writer_finish(w));
    moxi_writer_close(w);
    CHECK_OK(moxi_open_memory(m.p, m.n, NULL, &f));
    if (f == NULL) return;
    CHECK_OK(moxi_validate(f));
    CHECK_OK(moxi_get_matrix(f, 0, &mx));
    CHECK(mx.flags == (MOXI_MATRIX_SPARSE | MOXI_MATRIX_IMPLICIT_MISSING) && mx.n_stored == 4);
    CHECK_OK(moxi_get_chunk(f, mx.first_chunk, &ch));
    CHECK_OK(moxi_get_array(f, ch.values_array, &a));
    CHECK(a.validity_block == MOXI_NONE && a.null_count == 0);
    memset(&d, 0, sizeof d);
    d.type = MOXI_FLOAT64;
    d.data = back;
    CHECK_OK(moxi_read_matrix_dense(f, 0, 0, MOXI_ALL, &d)); /* the values alone are zeros */
    CHECK(d.n_missing == 5 && memcmp(back, x, sizeof x) == 0);
    memset(back, 1, sizeof back);
    d.validity = bits;
    CHECK_OK(moxi_read_matrix_dense(f, 0, 0, MOXI_ALL, &d));
    CHECK(d.n_missing == 5 && bits[0] == valid[0] && bits[1] == valid[1] && memcmp(back, x, sizeof x) == 0);
    d.validity = NULL;
    CHECK_OK(read_dense(f, 0, back, -9.0));
    for (i = 0; i < 9; i++) CHECK(back[i] == (MOXI_BIT(valid, i) ? x[i] : -9.0));
    CHECK_OK(read_dense(f, 2, back, -9.0));
    for (i = 0; i < 9; i++) CHECK(back[i] == -9.0);
    memset(&s, 0, sizeof s);
    CHECK_OK(moxi_read_matrix_sparse(f, 0, 0, MOXI_ALL, &s));
    CHECK(s.implicit_missing == 1 && s.n_entries == 4 && s.n_missing == 5 && s.validity != NULL && (s.validity[0] & 0x0F) == 0x0F && s.indices[0] == 0 && s.indices[1] == 1 && ((double *)s.values)[0] == 0);
    moxi_free_sparse(f, &s);
    CHECK_OK(moxi_get_matrix(f, 1, &mx));
    CHECK_OK(moxi_get_chunk(f, mx.first_chunk, &ch));
    CHECK(mx.elem_type == MOXI_BOOL && mx.n_stored == 4 && ch.values_array == MOXI_NONE);
    moxi_close(f);
    free(m.p);

    /* by hand: a missing entry is refused; a bitmap without any is not written, as always */
    for (i = 0; i < 2; i++) {
        moxi_array_spec as;
        const double two[2] = {i == 0 ? 0 : 1, 0};
        w = open_writer(&m, MOXI_CODEC_NONE, 0);
        CHECK_OK(moxi_add_strings(w, names, NULL, 2, &ids));
        CHECK_OK(moxi_add_axis(w, "samples", 7, 0, ids, NULL));
        memset(&as, 0, sizeof as);
        as.child_array = MOXI_NONE;
        as.type = MOXI_FLOAT64;
        as.length = 2;
        as.data = two;
        as.validity = i == 0 ? some : all;
        CHECK_OK(moxi_add_array(w, &as, &v));
        as.validity = NULL;
        as.type = MOXI_UINT32;
        as.data = idx;
        CHECK_OK(moxi_add_array(w, &as, &ix));
        as.type = MOXI_UINT64;
        as.length = 3;
        as.data = off;
        CHECK_OK(moxi_add_array(w, &as, &of));
        ms.name = "m";
        ms.n_rows = ms.n_cols = 2;
        CHECK_OK(moxi_begin_matrix(w, &ms, MOXI_FLOAT64, MOXI_LAYOUT_SPARSE, MOXI_IMPLICIT_MISSING, &no));
        CHECK_OK(moxi_add_chunk(w, no, 2, v, ix, of));
        CHECK(moxi_writer_finish(w) == (i == 0 ? MOXI_E_ARG : MOXI_OK) && (i == 1 || strstr(moxi_writer_errmsg(w), "(D10.2)") != NULL));
        moxi_writer_close(w);
        free(m.p);
    }
}

/* How a matrix is stored is a matter of size, and changes nothing about its cells: one
 * matrix written in the three ways, from an array and from compressed rows of either kind,
 * and in the way that the library chooses. */
static void test_three_ways(void)
{
    enum { N = 30 };
    static const struct { uint8_t layout, implicit; } way[4] = {
        {MOXI_LAYOUT_DENSE, 0}, {MOXI_LAYOUT_SPARSE, MOXI_IMPLICIT_ZERO}, {MOXI_LAYOUT_SPARSE, MOXI_IMPLICIT_MISSING}, {0, 0}};
    static const uint8_t flags[3] = {0, MOXI_MATRIX_SPARSE, MOXI_MATRIX_SPARSE | MOXI_MATRIX_IMPLICIT_MISSING};
    static double x[N * N], back[N * N];
    static uint32_t idx[N * N];
    static double val[N * N];
    char names[N][8];
    const char *ptrs[N];
    uint64_t off[N + 1];
    uint8_t valid[(N * N + 7) / 8], got[(N * N + 7) / 8];
    int i, j, k, mostly, input, sym;
    for (i = 0; i < N; i++) sprintf(names[i], "n%d", i), ptrs[i] = names[i];
    for (mostly = 0; mostly < 3; mostly++) /* what most cells are: some number, zero, missing */
        for (sym = 0; sym < 2; sym++)
            for (input = 0; input < 3; input++) {
                membuf m;
                moxi_writer *w = open_writer(&m, MOXI_CODEC_NONE, 100);
                moxi_file *f = NULL;
                moxi_matrix_spec ms;
                moxi_cells c;
                moxi_dense d;
                moxi_matrix mx;
                uint32_t ids;
                uint64_t n = 0, missing = 0;
                memset(valid, 0, sizeof valid);
                for (i = 0; i < N * N; i++) {
                    const int a = i / N, b = i % N, at = sym && a > b ? b * N + a : i;
                    const int kind = at % 13 == 0 ? 0 : at % 17 == 0 ? 1 : at % 19 == 0 ? 2 : mostly;
                    x[i] = kind == 0 ? at + 0.5 : kind == 1 && at % 23 == 0 ? -0.0 : 0;
                    if (kind != 2) valid[i >> 3] |= (uint8_t)(1u << (i & 7));
                    missing += kind == 2;
                }
                CHECK_OK(moxi_add_strings(w, ptrs, NULL, N, &ids));
                CHECK_OK(moxi_add_axis(w, "samples", 7, 0, ids, NULL));
                memset(&ms, 0, sizeof ms);
                ms.name_len = 1;
                ms.row_map = ms.col_map = MOXI_NONE;
                ms.n_rows = ms.n_cols = N;
                ms.symmetric = sym;
                memset(&c, 0, sizeof c);
                if (input == 0) {
                    c.values = numbers(x, MOXI_FLOAT64, valid);
                } else { /* without the zeros, or without the missing cells */
                    static uint8_t listed[(N * N + 7) / 8];
                    memset(listed, 0, sizeof listed);
                    for (i = 0; i < N; i++) {
                        off[i] = n;
                        for (j = 0; j < N; j++) {
                            const int present = (int)MOXI_BIT(valid, i * N + j);
                            if (input == 1 ? present && x[i * N + j] == 0 && !signbit(x[i * N + j]) && (i + j) % 5 != 0 : !present) continue; /* some zeros are listed */
                            idx[n] = (uint32_t)j;
                            val[n] = x[i * N + j];
                            if (present) listed[n >> 3] |= (uint8_t)(1u << (n & 7));
                            n++;
                        }
                    }
                    off[N] = n;
                    c.values = numbers(val, MOXI_FLOAT64, listed);
                    c.offsets = off;
                    c.indices = idx;
                    c.offsets_type = MOXI_UINT64;
                    c.indices_type = MOXI_UINT32;
                    c.n_entries = n;
                    c.unlisted_missing = input == 2;
                }
                for (k = 0; k < 4; k++) {
                    ms.name = ptrs[k] + 1;
                    c.layout = way[k].layout;
                    c.implicit = way[k].implicit;
                    CHECK_OK(moxi_write_matrix(w, &ms, &c, NULL));
                }
                CHECK_OK(moxi_writer_finish(w));
                moxi_writer_close(w);
                CHECK_OK(moxi_open_memory(m.p, m.n, NULL, &f));
                if (f == NULL) continue;
                CHECK_OK(moxi_validate(f));
                for (k = 0; k < 4; k++) {
                    moxi_sparse s;
                    memset(&d, 0, sizeof d);
                    d.type = MOXI_FLOAT64;
                    d.data = back;
                    d.validity = got;
                    CHECK_OK(moxi_get_matrix(f, (uint32_t)k, &mx));
                    CHECK((mx.flags & ~MOXI_MATRIX_SYMMETRIC) == flags[k < 3 ? k : mostly]);
                    if ((mx.flags & MOXI_MATRIX_SPARSE) != 0) { /* no bitmap: a stored zero is what is missing */
                        moxi_chunk ch;
                        moxi_array a;
                        uint64_t zeros = 0, want = 0, e;
                        CHECK_OK(moxi_get_chunk(f, mx.first_chunk, &ch));
                        CHECK_OK(moxi_read_array(f, ch.values_array, &a));
                        for (e = 0; e < a.length; e++) zeros += ((const double *)a.data)[e] == 0 && !signbit(((const double *)a.data)[e]);
                        for (i = 0; i < (int)ch.row_count; i++)
                            for (j = 0; j < (sym ? i + 1 : N); j++)
                                want += (mx.flags & MOXI_MATRIX_IMPLICIT_MISSING) == 0 ? !MOXI_BIT(valid, i * N + j)
                                                                                      : MOXI_BIT(valid, i * N + j) && x[i * N + j] == 0 && !signbit(x[i * N + j]);
                        CHECK(a.validity == NULL && a.null_count == 0 && zeros == want);
                        moxi_free_array(f, &a);
                    }
                    CHECK_OK(moxi_read_matrix_dense(f, (uint32_t)k, 0, MOXI_ALL, &d));
                    CHECK(memcmp(back, x, sizeof x) == 0 && memcmp(got, valid, sizeof valid) == 0 && d.n_missing == missing);
                    memset(&s, 0, sizeof s);
                    CHECK_OK(moxi_read_matrix_sparse(f, (uint32_t)k, 0, MOXI_ALL, &s));
                    CHECK(s.n_missing == missing && s.implicit_missing == ((mx.flags & MOXI_MATRIX_IMPLICIT_MISSING) != 0));
                    moxi_free_sparse(f, &s);
                }
                moxi_close(f);
                free(m.p);
            }
}

/* ---- numbers of any type -------------------------------------------------- */

static uint32_t any_state = 99;
static uint32_t any(uint32_t n)
{
    any_state = any_state * 1664525u + 1013904223u;
    return (any_state >> 10) % n;
}

static size_t width_of(uint8_t type)
{
    static const uint8_t width[12] = {0, 0, 1, 2, 4, 8, 1, 2, 4, 8, 4, 8};
    return width[type];
}

/* A number of the given type: often zero, and otherwise the largest, the
 * smallest, a brief one, or something odd. */
static void any_number(void *p, uint8_t type)
{
    uint8_t bytes[8];
    const uint32_t k = any(12);
    memset(bytes, 0, sizeof bytes);
    if (type >= MOXI_FLOAT32) {
        static const double odd[8] = {-0.0, 0.5, 1, -3, 65536, 16777216, 1e30, -2.5e-20};
        double v = k < 4 ? 0 : k < 11 ? odd[any(8)] : any(2) ? HUGE_VAL : HUGE_VAL - HUGE_VAL;
        float f = (float)v;
        if (type == MOXI_FLOAT64) memcpy(p, &v, 8);
        else memcpy(p, &f, 4);
        return;
    }
    if (k >= 11) memset(bytes, 0xFF, 8); /* -1, or the largest */
    if (k >= 4 && k < 10) {
        uint64_t v = any(3);
        if (k == 9) v = (uint64_t)1 << any(8 * (uint32_t)width_of(type) - 1);
        switch (width_of(type)) {
        case 1: { uint8_t x = (uint8_t)v; memcpy(bytes, &x, 1); } break;
        case 2: { uint16_t x = (uint16_t)v; memcpy(bytes, &x, 2); } break;
        case 4: { uint32_t x = (uint32_t)v; memcpy(bytes, &x, 4); } break;
        default: memcpy(bytes, &v, 8); break;
        }
    }
    memcpy(p, bytes, width_of(type));
}

/* Are two elements of one type the same number? A negative zero is another one than zero. */
static int same_number(uint8_t type, const void *a, const void *b)
{
    if (type == MOXI_FLOAT64) {
        double x, y;
        memcpy(&x, a, 8);
        memcpy(&y, b, 8);
        return (x == y && !signbit(x) == !signbit(y)) || (x != x && y != y);
    }
    if (type == MOXI_FLOAT32) {
        float x, y;
        memcpy(&x, a, 4);
        memcpy(&y, b, 4);
        return (x == y && !signbit(x) == !signbit(y)) || (x != x && y != y);
    }
    return memcmp(a, b, width_of(type)) == 0;
}

static int is_zero_number(uint8_t type, const void *a)
{
    const uint8_t none[8] = {0};
    return same_number(type, a, none);
}

/* The rows of a matrix from `first` on, read in every way, are those of cell[]. */
static int rows_are(moxi_file *f, uint8_t type, uint64_t first, uint64_t n, uint64_t nc, const uint8_t *cell, const uint8_t *ok, int implicit)
{
    const size_t es = width_of(type);
    int by_column, good = 1;
    uint64_t r, c, i;
    for (by_column = 0; by_column < 2; by_column++) {
        uint64_t data[100];
        uint8_t valid[16];
        moxi_dense d;
        moxi_sparse s;
        uint64_t missing = 0, there = 0, major = by_column ? nc : n, minor = by_column ? n : nc;
        memset(&d, 0, sizeof d);
        d.type = type;
        d.by_column = by_column;
        d.data = data;
        d.validity = valid;
        if (moxi_read_matrix_dense(f, 0, first, n, &d) != MOXI_OK) return 0;
        for (r = 0; r < n; r++)
            for (c = 0; c < nc; c++) {
                uint64_t at = by_column ? c * n + r : r * nc + c, from = (first + r) * nc + c;
                missing += !ok[from];
                there += implicit ? ok[from] : !ok[from] || !is_zero_number(type, cell + from * es);
                good = good && MOXI_BIT(valid, at) == ok[from] && same_number(type, (uint8_t *)data + at * es, cell + from * es);
            }
        good = good && d.n_missing == missing;
        memset(&s, 0, sizeof s);
        s.type = type;
        s.by_column = by_column;
        if (moxi_read_matrix_sparse(f, 0, first, n, &s) != MOXI_OK) return 0;
        good = good && s.implicit_missing == implicit && s.n_rows == n && s.n_cols == nc && s.n_entries == there && s.n_missing == missing && s.offsets[0] == 0 &&
               s.offsets[major] == there && (s.validity == NULL) == (missing == 0);
        for (r = 0; r < major && good; r++)
            for (i = s.offsets[r]; i < s.offsets[r + 1]; i++) {
                uint64_t from = by_column ? (first + s.indices[i]) * nc + r : (first + r) * nc + s.indices[i];
                good = good && s.indices[i] < minor && (i == s.offsets[r] || s.indices[i] > s.indices[i - 1]) &&
                       same_number(type, (uint8_t *)s.values + i * es, cell + from * es) &&
                       (s.validity == NULL ? 1u : MOXI_BIT(s.validity, i)) == ok[from];
            }
        moxi_free_sparse(f, &s);
    }
    return good;
}

/* Small matrices of every type, stored as every type, in every layout, from rows
 * and columns, whole and compressed, with missing cells marked in both ways,
 * symmetric or not, in chunks of any size; and what a reader gets from them. */
static void test_any_matrix(void)
{
    static const char *const names[10] = {"a", "b", "c", "d", "e", "f", "g", "h", "i", "j"};
    int trial, written = 0, refused = 0, bad = 0, n_implicit = 0, layouts[3] = {0, 0, 0};
    for (trial = 0; trial < 6000; trial++) {
        const uint8_t type = (uint8_t)(MOXI_INT8 + any(10));
        const size_t es = width_of(type);
        const uint64_t nr = any(10), nc = any(4) == 0 ? nr : any(10);
        const int sym = nr == nc && any(2), by_column = (int)any(2), compressed = (int)any(2), marks = (int)any(3), all = any(4) == 0, unlisted_missing = any(3) == 0;
        uint64_t cell8[100], data8[100], chunk_rows[10], r, c, k = 0;
        uint8_t *cell = (uint8_t *)cell8, *data = (uint8_t *)data8, ok[100], valid[16], mark[8], best;
        int32_t off[11], idx[100];
        moxi_matrix_spec ms;
        moxi_cells in;
        moxi_matrix mx;
        moxi_file *f = NULL;
        membuf m;
        moxi_writer *w = open_writer(&m, MOXI_CODEC_NONE, 1 + any(30));
        uint32_t ids;
        int rc, i, implicit;

        CHECK_OK(moxi_add_strings(w, names, NULL, nr, &ids));
        CHECK_OK(moxi_add_axis(w, "samples", 7, 0, ids, NULL));
        CHECK_OK(moxi_add_strings(w, names, NULL, nc, &ids));
        CHECK_OK(moxi_add_axis(w, "f", 1, 1, ids, NULL));

        /* the element that stands for a missing one: the smallest or largest
         * number, or the NA of R */
        memset(mark, 0, sizeof mark);
        if (type == MOXI_FLOAT64) {
            uint64_t na = ((uint64_t)0x7FF00000u << 32) | 1954u;
            memcpy(mark, &na, 8);
        } else if (type == MOXI_FLOAT32) {
            float na = 12345;
            memcpy(mark, &na, 4);
        } else {
            memset(mark, 0x7E, es);
        }
        memset(cell8, 0, sizeof cell8);
        for (r = 0; r < nr; r++)
            for (c = 0; c < nc; c++) {
                uint8_t *p = cell + (r * nc + c) * es;
                const uint64_t mirror = c * nc + r;
                ok[r * nc + c] = 1;
                if (sym && c < r) {
                    memcpy(p, cell + mirror * es, es);
                    ok[r * nc + c] = ok[mirror];
                    continue;
                }
                any_number(p, type);
                if (any(3) && !all) memset(p, 0, es);
                if (marks && any(8) == 0) {
                    ok[r * nc + c] = 0;
                    memset(p, 0, es);
                }
            }
        memset(valid, 0, sizeof valid);
        memset(data8, 0xEE, sizeof data8);
        for (r = 0; r < (by_column ? nc : nr); r++) {
            off[r] = (int32_t)k;
            for (c = 0; c < (by_column ? nr : nc); c++) {
                const uint64_t from = by_column ? c * nc + r : r * nc + c;
                if (compressed && (unlisted_missing ? !ok[from] : ok[from] && is_zero_number(type, cell + from * es)) && any(10)) continue; /* some are listed */
                idx[k] = (int32_t)c;
                memcpy(data + k * es, ok[from] || marks == 1 ? cell + from * es : mark, es);
                if (ok[from] || marks == 2) valid[k >> 3] |= (uint8_t)(1u << (k & 7));
                k++;
            }
        }
        off[by_column ? nc : nr] = (int32_t)k;

        memset(&in, 0, sizeof in);
        in.values.data = data;
        in.values.type = type;
        in.values.store = any(2) ? 0 : (uint8_t)(any(4) == 0 ? MOXI_INTEGER : MOXI_BOOL + any(11));
        if (marks == 1) in.values.validity = valid;
        if (marks == 2) in.values.missing = mark;
        in.by_column = by_column;
        if (compressed) {
            in.offsets = off;
            in.indices = idx;
            in.offsets_type = in.indices_type = MOXI_INT32;
            in.n_entries = k;
        }
        in.layout = (uint8_t)(any(2) ? 0 : 1 + any(2));
        in.implicit = (uint8_t)(any(2) ? 0 : 1 + any(in.layout == MOXI_LAYOUT_DENSE ? 1 : 2));
        in.unlisted_missing = unlisted_missing;
        in.keep_true = (int)any(2);
        if (any(5) == 0) { /* rows of the chunks, given */
            uint64_t left = nr;
            while (left > 0) left -= chunk_rows[in.n_chunks++] = 1 + any((uint32_t)left);
            in.chunk_rows = chunk_rows;
        }
        memset(&ms, 0, sizeof ms);
        ms.name = "m";
        ms.name_len = 1;
        ms.col_axis = nr == nc ? 0 : 1;
        ms.row_map = ms.col_map = MOXI_NONE;
        ms.n_rows = nr;
        ms.n_cols = nc;
        ms.symmetric = sym;
        rc = moxi_write_matrix(w, &ms, &in, NULL);
        if (rc == MOXI_E_RANGE) { /* the type that was asked for does not do; its own always does */
            if (in.values.store == 0 || in.values.store == type) bad++;
            refused++;
            in.values.store = 0;
            rc = moxi_write_matrix(w, &ms, &in, NULL);
        }
        CHECK_OK(rc);
        CHECK_OK(moxi_writer_finish(w));
        CHECK_OK(moxi_writer_close(w));
        CHECK_OK(moxi_open_memory(m.p, m.n, NULL, &f));
        if (f == NULL) continue;
        CHECK_OK(moxi_validate(f));
        CHECK_OK(moxi_get_matrix(f, 0, &mx));
        written++;
        best = (mx.flags & MOXI_MATRIX_SPARSE) != 0 ? MOXI_LAYOUT_SPARSE : MOXI_LAYOUT_DENSE;
        layouts[best]++;
        CHECK(in.layout == 0 || best == in.layout);
        implicit = (mx.flags & MOXI_MATRIX_IMPLICIT_MISSING) != 0;
        CHECK(in.implicit == 0 || best == MOXI_LAYOUT_DENSE || implicit == (in.implicit == MOXI_IMPLICIT_MISSING));
        n_implicit += implicit;
        if (in.implicit == 0) { /* the smallest encoding, by the rule of spec D16.4 */
            const uint64_t width = mx.elem_type == MOXI_BOOL ? 1 : width_of(mx.elem_type), more = 8 * (nr + 1);
            uint64_t n_dense = 0, n_zero = 0, n_known = 0, sparse;
            for (r = 0; r < nr; r++)
                for (c = 0; c < (sym ? r + 1 : nc); c++) {
                    const uint8_t there = ok[r * nc + c];
                    n_dense++;
                    n_known += there;
                    n_zero += !there || !is_zero_number(type, cell + (r * nc + c) * es);
                }
            sparse = (n_known < n_zero ? n_known : n_zero) * (width + 4) + more;
            CHECK(best == MOXI_LAYOUT_DENSE || implicit == (n_known < n_zero));
            if (in.layout == 0) CHECK((best == MOXI_LAYOUT_SPARSE) == (sparse < n_dense * width));
        }
        CHECK(in.chunk_rows == NULL || mx.n_chunks == in.n_chunks);
        CHECK(in.values.store == 0 || in.values.store == MOXI_INTEGER ? 1 : mx.elem_type == in.values.store);
        if (in.values.store == 0 && type >= MOXI_FLOAT32) CHECK(mx.elem_type == type);
        /* the narrowest integer type, and no narrower one */
        if (mx.elem_type <= MOXI_UINT64 && mx.elem_type > MOXI_BOOL && (in.values.store == 0 || in.values.store == MOXI_INTEGER) && !sym) {
            moxi_values v = in.values;
            v.store = mx.elem_type;
            CHECK_OK(moxi_stored_type(&v, k, &best));
            if (mx.elem_type != MOXI_INT8 && mx.elem_type != MOXI_UINT8) {
                v.store = (uint8_t)(mx.elem_type - 1);
                CHECK(moxi_stored_type(&v, k, &best) == MOXI_E_RANGE);
            }
        }
        for (i = 0; i < 3; i++) {
            const uint64_t first = i == 0 ? 0 : any((uint32_t)nr + 1), n = i == 0 ? nr : any((uint32_t)(nr - first) + 1);
            if (!rows_are(f, type, first, n, nc, cell, ok, implicit)) {
                if (bad++ == 0) printf("  trial %d: type %u as %u, %u x %u, rows %u + %u\n", trial, type, mx.elem_type, (unsigned)nr, (unsigned)nc,
                                       (unsigned)first, (unsigned)n);
            }
        }
        moxi_close(f);
        free(m.p);
    }
    printf("  %d matrices, %d dense, %d sparse, %d of them without the missing cells; %d refused at first\n", written, layouts[1], layouts[2], n_implicit, refused);
    CHECK(bad == 0 && written == 6000 && refused > 500 && layouts[1] > 1000 && layouts[2] > 1000 && n_implicit > 300);
}

/* Numbers that a double cannot hold, and those that a type has no room for. */
static void test_exact(void)
{
    static const uint64_t big[4] = {UINT64_MAX, 9007199254740993u, 0, 1};
    static const int64_t low[4] = {INT64_MIN, -9007199254740993, 5, 0};
    static const int32_t r_int[4] = {5, INT32_MIN, 0, -7}; /* the second is NA in R */
    static const uint8_t bytes[4] = {1, 0, 1, 1};
    const double na_like[2] = {1.0, 0.0};
    const char *const ids4[4] = {"a", "b", "c", "d"}, *const one[1] = {"x"};
    const int32_t na = INT32_MIN;
    membuf m;
    moxi_writer *w = open_writer(&m, -1, 0);
    moxi_file *f = NULL;
    moxi_matrix_spec ms;
    moxi_cells c;
    moxi_dense d;
    moxi_array a;
    moxi_values v;
    uint64_t u[4];
    int64_t s[4];
    int32_t i32[4];
    double f64[4];
    uint32_t ids, no[4];
    uint8_t type;
    int i;
    CHECK_OK(moxi_add_strings(w, ids4, NULL, 4, &ids));
    CHECK_OK(moxi_add_axis(w, "samples", 7, 0, ids, NULL));
    CHECK_OK(moxi_add_strings(w, one, NULL, 1, &ids));
    CHECK_OK(moxi_add_axis(w, "f", 1, 1, ids, NULL));
    memset(&ms, 0, sizeof ms);
    ms.name_len = 1;
    ms.col_axis = 1;
    ms.row_map = ms.col_map = MOXI_NONE;
    ms.n_rows = 4;
    ms.n_cols = 1;
    for (i = 0; i < 4; i++) {
        memset(&c, 0, sizeof c);
        c.values = i == 0 ? numbers(big, MOXI_UINT64, NULL) : i == 1 ? numbers(low, MOXI_INT64, NULL) : i == 2 ? numbers(r_int, MOXI_INT32, NULL)
                   : numbers(bytes, MOXI_UINT8, NULL);
        if (i == 3) c.values.store = MOXI_BOOL;
        ms.name = ids4[i];
        CHECK_OK(moxi_write_matrix(w, &ms, &c, NULL));
    }
    v = numbers(r_int, MOXI_INT32, NULL);
    v.missing = &na;
    CHECK_OK(moxi_stored_type(&v, 4, &type));
    CHECK(type == MOXI_INT8);
    CHECK_OK(moxi_add_values(w, &v, 4, MOXI_L_NONE, 0, &no[0]));
    v = numbers(big, MOXI_UINT64, NULL);
    v.store = MOXI_FLOAT64;
    CHECK(moxi_stored_type(&v, 4, &type) == MOXI_E_RANGE && type == 0);
    CHECK(moxi_add_values(w, &v, 4, MOXI_L_NONE, 0, &no[1]) == MOXI_E_RANGE); /* and the writer goes on */
    v.store = 0;
    CHECK_OK(moxi_add_values(w, &v, 4, MOXI_L_NONE, 0, &no[1]));
    v = numbers(na_like, MOXI_FLOAT64, NULL);
    CHECK_OK(moxi_add_values(w, &v, 2, MOXI_L_DATE, 0, &no[2])); /* whole numbers in doubles */
    v.type = MOXI_STRING;
    CHECK(moxi_add_values(w, &v, 2, MOXI_L_NONE, 0, &no[3]) == MOXI_E_ARG);
    v = numbers(bytes, MOXI_UINT8, NULL);
    v.store = 12;
    CHECK(moxi_add_values(w, &v, 4, MOXI_L_NONE, 0, &no[3]) == MOXI_E_ARG);
    CHECK_OK(moxi_writer_finish(w));
    CHECK_OK(moxi_writer_close(w));

    CHECK_OK(moxi_open_memory(m.p, m.n, NULL, &f));
    if (f == NULL) return;
    CHECK_OK(moxi_validate(f));
    memset(&d, 0, sizeof d);
    d.type = MOXI_UINT64;
    d.data = u;
    CHECK_OK(moxi_read_matrix_dense(f, 0, 0, MOXI_ALL, &d));
    CHECK(memcmp(u, big, sizeof big) == 0);
    d.type = MOXI_INT64;
    d.data = s;
    CHECK(moxi_read_matrix_dense(f, 0, 0, MOXI_ALL, &d) == MOXI_E_RANGE && strstr(moxi_errmsg(f), "int64") != NULL);
    CHECK_OK(moxi_read_matrix_dense(f, 1, 0, MOXI_ALL, &d));
    CHECK(memcmp(s, low, sizeof low) == 0);
    d.type = MOXI_FLOAT64; /* rounded, as it is for a program that has nothing else */
    d.data = f64;
    CHECK_OK(moxi_read_matrix_dense(f, 0, 1, 2, &d));
    CHECK(f64[0] == 9007199254740992.0 && f64[1] == 0);
    /* a present number that looks like a missing one */
    d.type = MOXI_INT32;
    d.data = i32;
    CHECK_OK(moxi_read_matrix_dense(f, 2, 0, MOXI_ALL, &d));
    CHECK(i32[1] == INT32_MIN);
    d.missing = &na;
    CHECK(moxi_read_matrix_dense(f, 2, 0, MOXI_ALL, &d) == MOXI_E_RANGE);
    CHECK_OK(moxi_read_matrix_dense(f, 2, 2, MOXI_ALL, &d));
    CHECK(i32[0] == 0 && i32[1] == -7);
    d.type = 0; /* bool comes as bytes */
    d.missing = NULL;
    CHECK_OK(moxi_read_matrix_dense(f, 3, 0, MOXI_ALL, &d));
    CHECK(d.type == MOXI_UINT8 && memcmp(i32, bytes, 4) == 0);
    /* rows that are not there, and things that are no types */
    CHECK(moxi_read_matrix_dense(f, 3, 5, MOXI_ALL, &d) == MOXI_E_ARG);
    CHECK(moxi_read_matrix_dense(f, 3, 2, 3, &d) == MOXI_E_ARG);
    CHECK_OK(moxi_read_matrix_dense(f, 3, 4, MOXI_ALL, &d));
    CHECK(moxi_read_matrix_dense(f, 4, 0, MOXI_ALL, &d) == MOXI_E_ARG);
    d.type = MOXI_BOOL;
    CHECK(moxi_read_matrix_dense(f, 3, 0, MOXI_ALL, &d) == MOXI_E_ARG);

    CHECK_OK(moxi_read_array(f, no[0], &a));
    CHECK(a.type == MOXI_INT8 && a.null_count == 1);
    CHECK_OK(moxi_array_copy(&a, MOXI_INT32, i32, &na));
    CHECK(memcmp(i32, r_int, sizeof r_int) == 0);
    f64[0] = f64[1] = HUGE_VAL - HUGE_VAL;
    CHECK_OK(moxi_array_copy(&a, MOXI_FLOAT64, f64, &f64[1]));
    CHECK(f64[0] == 5 && f64[1] != f64[1] && f64[3] == -7);
    CHECK(moxi_array_copy(&a, MOXI_UINT8, i32, NULL) == MOXI_E_RANGE);
    moxi_free_array(f, &a);
    CHECK_OK(moxi_read_array(f, no[2], &a));
    CHECK(a.type == MOXI_INT32 && a.logical == MOXI_L_DATE && ((const int32_t *)a.data)[0] == 1);
    moxi_free_array(f, &a);
    moxi_close(f);
    free(m.p);
}

/* What the bindings ask the library instead of having it themselves. */
static void test_tables(void)
{
    static const uint32_t good[5] = {3, 3, 4, 4, MOXI_NONE}, twice[5] = {3, 3, 4, MOXI_NONE, MOXI_NONE}, back[5] = {3, 3, 2, 4, MOXI_NONE},
                          idle[5] = {4, 4, 4, 4, MOXI_NONE};
    const moxi_key *k;
    char err[200] = "";
    uint32_t n = 0;
    uint8_t owner;
    k = moxi_key_info(MOXI_OWNER_MATRIX, "depth", 5);
    CHECK(k != NULL && strcmp(k->type, "number") == 0 && k->meaning[0] != '\0');
    k = moxi_key_info(MOXI_OWNER_FILE, "data_owner", 10);
    CHECK(k != NULL && strcmp(k->type, "strings") == 0);
    CHECK(moxi_key_info(MOXI_OWNER_AXIS, "depth", 5) == NULL && moxi_key_info(MOXI_OWNER_MATRIX, "dept", 4) == NULL);
    CHECK(moxi_key_info(MOXI_OWNER_MATRIX_ROWS, "depth", 5) == NULL && moxi_key_at(MOXI_OWNER_MATRIX_COLS, 0) == NULL && moxi_key_at(9, 0) == NULL);
    k = moxi_key_info(MOXI_OWNER_HISTORY, "citations", 9);
    CHECK(k != NULL && strcmp(k->type, "strings") == 0 && k->meaning[0] != '\0');
    for (n = 0; (k = moxi_key_at(MOXI_OWNER_HISTORY, n)) != NULL; n++) CHECK(moxi_key_info(MOXI_OWNER_HISTORY, k->key, strlen(k->key)) == k);
    CHECK(n == 9);
    n = 0;
    for (owner = MOXI_OWNER_FILE; owner <= MOXI_OWNER_HIERARCHY; owner++) {
        uint32_t i;
        for (i = 0; (k = moxi_key_at(owner, i)) != NULL; i++, n++)
            CHECK(moxi_key_info(owner, k->key, strlen(k->key)) == k && strstr("string strings number datetime time", k->type) != NULL);
    }
    CHECK(n == 44);
    for (owner = MOXI_OWNER_AXIS; owner <= MOXI_OWNER_TREE; owner++) {
        k = moxi_key_info(owner, "computed_from", 13);
        CHECK(owner == MOXI_OWNER_FIELD ? k == NULL : k != NULL && strcmp(k->type, "strings") == 0);
        k = moxi_key_info(owner, "method", 6);
        CHECK(owner == MOXI_OWNER_FIELD ? k == NULL : k != NULL && strcmp(k->type, "string") == 0);
    }

    CHECK_OK(moxi_check_tree(good, 5, 3, err, sizeof err));
    CHECK(err[0] == '\0');
    CHECK_OK(moxi_check_tree(NULL, 0, 0, NULL, 0));
    CHECK(moxi_check_tree(good, 5, 6, err, sizeof err) == MOXI_E_FORMAT && strstr(err, "fewer nodes") != NULL);
    CHECK(moxi_check_tree(twice, 5, 3, err, sizeof err) == MOXI_E_FORMAT && strstr(err, "not the root") != NULL);
    CHECK(moxi_check_tree(back, 5, 3, err, sizeof err) == MOXI_E_FORMAT && strstr(err, "node 2") != NULL);
    CHECK(moxi_check_tree(idle, 5, 3, NULL, 0) == MOXI_E_FORMAT);

    CHECK(strcmp(moxi_status_class(MOXI_OK), "ok") == 0 && strcmp(moxi_status_class(MOXI_E_CHECKSUM), "invalid") == 0);
    CHECK(strcmp(moxi_status_class(MOXI_E_VERSION), "unsupported") == 0 && strcmp(moxi_status_class(MOXI_E_NOMEM), "memory") == 0);
    CHECK(strcmp(moxi_status_class(MOXI_E_LIMIT), "limit") == 0 && strcmp(moxi_status_class(MOXI_E_IO), "io") == 0);
    CHECK(strcmp(moxi_status_class(MOXI_E_RANGE), "usage") == 0 && strcmp(moxi_type_name(MOXI_UINT16), "uint16") == 0);
}

static int full_disk(void *ctx, const void *buf, size_t n)
{
    size_t *room = (size_t *)ctx;
    (void)buf;
    if (n > *room) return 1;
    *room -= n;
    return 0;
}

/* Closing a writer says whether something went wrong. */
static void test_close(void)
{
    const char *const one[1] = {"only"};
    size_t room;
    int k;
    for (k = 0; k < 4; k++) {
        moxi_sink sink;
        moxi_writer *w = NULL;
        moxi_writer_options o;
        uint32_t ids;
        char err[100] = "";
        moxi_writer_options_init(&o);
        o.errbuf = err;
        o.errbuf_size = sizeof err;
        sink.write = full_disk;
        sink.ctx = &room;
        room = k == 0 ? 10 : k == 1 ? 20 : 100000;
        if (k == 0) {
            CHECK(moxi_writer_open(&sink, &o, &w) == MOXI_E_IO && w == NULL && err[0] != '\0');
            CHECK_OK(moxi_writer_close(NULL));
            continue;
        }
        CHECK_OK(moxi_writer_open(&sink, &o, &w));
        CHECK(moxi_add_strings(w, one, NULL, 1, &ids) == (k == 1 ? MOXI_E_IO : MOXI_OK));
        if (k == 2) CHECK(moxi_writer_finish(w) == MOXI_E_ARG); /* no axis */
        CHECK(moxi_writer_close(w) == (k == 1 ? MOXI_E_IO : k == 2 ? MOXI_E_ARG : MOXI_OK)); /* the last was given up */
    }
}

/* Identity: the hash follows from the bytes, and the writer fills in the
 * time and its own name. */
static int64_t read_time(moxi_file *f, const char *key)
{
    moxi_attr at;
    moxi_array a;
    int64_t v = 0;
    uint32_t no = moxi_find_attr(f, MOXI_OWNER_FILE, 0, key, strlen(key));
    CHECK(no != MOXI_NONE);
    if (no == MOXI_NONE) return 0;
    CHECK_OK(moxi_get_attr(f, no, &at));
    CHECK_OK(moxi_read_array(f, at.array, &a));
    CHECK(a.logical == MOXI_L_DATETIME && a.length == 1);
    if (a.length == 1) v = ((const int64_t *)a.data)[0];
    moxi_free_array(f, &a);
    return v;
}

/* Writes a one-sample file; when stamp is not zero it is the file_written
 * time. Returns the hash the writer reports. */
static void tiny_file(membuf *m, int64_t stamp, uint8_t sha[32])
{
    const char *const one[1] = {"only"};
    moxi_writer *w = open_writer(m, -1, 0);
    uint32_t ids;
    CHECK_OK(moxi_add_strings(w, one, NULL, 1, &ids));
    CHECK_OK(moxi_add_axis(w, "samples", 7, 0, ids, NULL));
    if (stamp != 0) CHECK_OK(moxi_set_file_written(w, stamp));
    CHECK(moxi_writer_sha256(w, sha) == MOXI_E_ARG); /* not finished yet */
    CHECK_OK(moxi_writer_finish(w));
    CHECK_OK(moxi_writer_sha256(w, sha));
    moxi_writer_close(w);
}

static void test_identity(void)
{
    membuf m1, m2, m3;
    uint8_t u1[32], u2[32], u3[32];
    moxi_file *f = NULL;
    moxi_info info;
    moxi_attr wa;
    moxi_array arr;
    moxi_str prog;
    char text[65];
    const char *bad = "00";
    uint32_t a;

    tiny_file(&m1, 1700000000000000LL, u1);
    tiny_file(&m2, 1700000000000000LL, u2);
    tiny_file(&m3, 1700000000000001LL, u3);
    CHECK(m1.n == m2.n && memcmp(m1.p, m2.p, m1.n) == 0); /* same input, same bytes */
    CHECK(memcmp(u1, u2, 32) == 0);
    CHECK(memcmp(u1, u3, 32) != 0); /* one microsecond later, another hash */
    moxi_sha256_text(u1, text);
    printf("  sha256 %s\n", text);

    CHECK_OK(moxi_open_memory(m1.p, m1.n, NULL, &f));
    if (f != NULL) {
        CHECK_OK(moxi_get_info(f, &info));
        CHECK(memcmp(info.sha256, u1, 32) == 0 && memcmp(m1.p + m1.n - 32, u1, 32) == 0);
        CHECK_OK(moxi_verify_sha256(f));
        CHECK_OK(moxi_validate(f));
        CHECK(read_time(f, "file_written") == 1700000000000000LL);
        CHECK_OK(moxi_get_attr(f, moxi_find_attr(f, MOXI_OWNER_FILE, 0, "file_writer", 11), &wa));
        CHECK_OK(moxi_read_array(f, wa.array, &arr));
        CHECK_OK(moxi_array_string(&arr, 0, &prog));
        CHECK(str_is(prog, "moxi-c " MOXI_LIBRARY_VERSION));
        moxi_free_array(f, &arr);
        moxi_close(f);
    }
    /* a changed byte that no block checksum covers is caught by the hash */
    m1.p[12] ^= 1u; /* reserved byte of the header */
    CHECK_OK(moxi_open_memory(m1.p, m1.n, NULL, &f));
    if (f != NULL) {
        CHECK(moxi_verify_sha256(f) == MOXI_E_CHECKSUM);
        CHECK(moxi_validate(f) == MOXI_E_CHECKSUM);
        moxi_close(f);
    }
    m1.p[12] ^= 1u;
    m1.p[m1.n - 1] ^= 1u; /* the stored hash itself: the last 32 bytes */
    CHECK_OK(moxi_open_memory(m1.p, m1.n, NULL, &f));
    if (f != NULL) {
        CHECK(moxi_verify_sha256(f) == MOXI_E_CHECKSUM);
        moxi_close(f);
    }
    /* no time given: the writer uses the clock */
    free(m3.p);
    tiny_file(&m3, 0, u3);
    CHECK_OK(moxi_open_memory(m3.p, m3.n, NULL, &f));
    if (f != NULL) {
        CHECK(read_time(f, "file_written") > 1700000000000000LL);
        moxi_close(f);
    }
    /* `sha256` cannot be written as an attribute */
    {
        membuf m4;
        const char *const one[1] = {"only"};
        moxi_writer *w = open_writer(&m4, -1, 0);
        CHECK_OK(moxi_add_strings(w, one, NULL, 1, &a));
        CHECK_OK(moxi_add_axis(w, "samples", 7, 0, a, NULL));
        CHECK_OK(moxi_add_strings(w, &bad, NULL, 1, &a));
        CHECK_OK(moxi_add_attr(w, MOXI_OWNER_FILE, 0, "sha256", 6, a, 1));
        CHECK(moxi_writer_finish(w) == MOXI_E_ARG);
        moxi_writer_close(w);
        free(m4.p);
    }
    free(m1.p);
    free(m2.p);
    free(m3.p);
}

/* A file made from another names its parent. */
static void test_derive(const membuf *parent_bytes)
{
    membuf m;
    moxi_file *parent = NULL, *f = NULL;
    moxi_writer *w;
    moxi_info pinfo, info;
    moxi_attr at;
    moxi_array a;
    moxi_str s;
    char text[65];
    const char *const one[1] = {"only"};
    uint32_t ids, no;
    CHECK_OK(moxi_open_memory(parent_bytes->p, parent_bytes->n, NULL, &parent));
    if (parent == NULL) return;
    CHECK_OK(moxi_get_info(parent, &pinfo));
    moxi_sha256_text(pinfo.sha256, text);
    w = open_writer(&m, -1, 0);
    CHECK_OK(moxi_add_strings(w, one, NULL, 1, &ids));
    CHECK_OK(moxi_add_axis(w, "samples", 7, 0, ids, NULL));
    CHECK_OK(moxi_derive_from(w, &parent, 1));
    CHECK(moxi_derive_from(w, &parent, 1) == MOXI_E_ARG); /* twice */
    CHECK_OK(moxi_writer_finish(w));
    moxi_writer_close(w);
    moxi_close(parent);
    CHECK_OK(moxi_open_memory(m.p, m.n, NULL, &f));
    if (f != NULL) {
        CHECK_OK(moxi_validate(f));
        CHECK_OK(moxi_get_info(f, &info));
        CHECK(memcmp(info.sha256, pinfo.sha256, 32) != 0);
        no = moxi_find_attr(f, MOXI_OWNER_FILE, 0, "derived_from", 12);
        CHECK(no != MOXI_NONE);
        CHECK_OK(moxi_get_attr(f, no, &at));
        CHECK((at.flags & MOXI_ATTR_SCALAR) == 0);
        CHECK_OK(moxi_read_array(f, at.array, &a));
        CHECK_OK(moxi_array_string(&a, 0, &s));
        CHECK(a.length == 1 && str_is(s, text));
        moxi_free_array(f, &a);
        moxi_close(f);
    }
    free(m.p);
}

/* The writer must refuse directories that break the rules. */
static void test_writer_refusals(void)
{
    membuf m;
    moxi_writer *w;
    uint32_t ids, a;
    const char *const two[2] = {"x", "y"};
    const char *const three[3] = {"x", "y", "z"};

    /* `identifier` takes any text the user likes */
    w = open_writer(&m, -1, 0);
    CHECK_OK(moxi_add_strings(w, two, NULL, 2, &ids));
    CHECK_OK(moxi_add_axis(w, "samples", 7, 0, ids, NULL));
    add_str_attr(w, MOXI_OWNER_FILE, 0, "identifier", "PRJ-42 / anything at all");
    CHECK_OK(moxi_writer_finish(w));
    moxi_writer_close(w);
    {
        moxi_file *f = NULL;
        CHECK_OK(moxi_open_memory(m.p, m.n, NULL, &f));
        if (f != NULL) {
            CHECK_OK(moxi_validate(f));
            CHECK(moxi_find_attr(f, MOXI_OWNER_FILE, 0, "identifier", 10) != MOXI_NONE);
            moxi_close(f);
        }
    }
    free(m.p);

    w = open_writer(&m, -1, 0);
    CHECK_OK(moxi_add_strings(w, two, NULL, 2, &ids));
    CHECK(moxi_add_axis(w, "f", 1, 1, ids, NULL) == MOXI_E_ARG); /* the first holds the samples */
    CHECK_OK(moxi_add_axis(w, "samples", 7, 0, ids, NULL));
    CHECK_OK(moxi_add_strings(w, three, NULL, 3, &a));
    CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 0, "wrong length", 12, a, MOXI_NONE, NULL));
    CHECK(moxi_writer_finish(w) == MOXI_E_ARG);
    moxi_writer_close(w);
    free(m.p);

    w = open_writer(&m, -1, 0);
    CHECK_OK(moxi_add_strings(w, two, NULL, 2, &ids));
    CHECK_OK(moxi_add_axis(w, "samples", 7, 0, ids, NULL));
    CHECK_OK(moxi_add_strings(w, two, NULL, 2, &a));
    CHECK_OK(moxi_add_attr(w, MOXI_OWNER_FILE, 0, "Bad\tKey", 7, a, 0));
    CHECK(moxi_writer_finish(w) == MOXI_E_ARG);
    CHECK(strstr(moxi_writer_errmsg(w), "control character") != NULL);
    moxi_writer_close(w);
    free(m.p);

    w = open_writer(&m, -1, 0);
    CHECK_OK(moxi_add_strings(w, two, NULL, 2, &ids));
    CHECK_OK(moxi_add_axis(w, "samples", 7, 0, ids, NULL));
    CHECK_OK(moxi_add_strings(w, two, NULL, 2, &a));
    CHECK_OK(moxi_add_attr(w, MOXI_OWNER_FILE, 0, "title", 5, a, 0));
    CHECK_OK(moxi_add_strings(w, two, NULL, 2, &a));
    CHECK_OK(moxi_add_attr(w, MOXI_OWNER_FILE, 0, "title", 5, a, 0));
    CHECK(moxi_writer_finish(w) == MOXI_E_ARG);
    CHECK(strstr(moxi_writer_errmsg(w), "repeated") != NULL);
    moxi_writer_close(w);
    free(m.p);

    /* one array in two places */
    w = open_writer(&m, -1, 0);
    CHECK_OK(moxi_add_strings(w, two, NULL, 2, &ids));
    CHECK_OK(moxi_add_axis(w, "samples", 7, 0, ids, NULL));
    CHECK_OK(moxi_add_attr(w, MOXI_OWNER_FILE, 0, "titles", 6, ids, 0));
    CHECK(moxi_writer_finish(w) == MOXI_E_ARG);
    CHECK(strstr(moxi_writer_errmsg(w), "used elsewhere") != NULL);
    moxi_writer_close(w);
    free(m.p);

    /* CSR input: a NULL array is refused before it is read, also when the
     * last offset says that there are no entries */
    w = open_writer(&m, -1, 0);
    CHECK_OK(moxi_add_strings(w, two, NULL, 2, &ids));
    CHECK_OK(moxi_add_axis(w, "samples", 7, 0, ids, NULL));
    {
        const uint64_t offs[3] = {0, 1, 2}, none[3] = {0, 0, 0}, falling[3] = {0, 1, 0};
        const uint32_t idx[2] = {0, 1};
        const double val[2] = {3, 4};
        moxi_matrix_spec ms;
        memset(&ms, 0, sizeof ms);
        ms.name = "m";
        ms.name_len = 1;
        ms.row_map = ms.col_map = MOXI_NONE;
        ms.n_rows = ms.n_cols = 2;
        CHECK(write_csr(w, &ms, offs, NULL, val, NULL, 0, NULL) == MOXI_E_ARG);
        CHECK(write_csr(w, &ms, offs, idx, NULL, NULL, 0, NULL) == MOXI_E_ARG);
        CHECK(write_csr(w, &ms, falling, NULL, NULL, NULL, 0, NULL) == MOXI_E_ARG);
        CHECK(write_csr(w, &ms, NULL, idx, val, NULL, 0, NULL) == MOXI_E_ARG);
        CHECK_OK(write_csr(w, &ms, none, NULL, NULL, NULL, 0, NULL));
        ms.name = "n";
        CHECK_OK(write_csr(w, &ms, offs, idx, val, NULL, 0, NULL));
    }
    CHECK_OK(moxi_writer_finish(w));
    moxi_writer_close(w);
    free(m.p);
}

/* ---- byte order ---------------------------------------------------------- */

/* Built with MOXI_TEST_FLIP_ORDER, against a moxi.c built the same way, all
 * the tests here run with the bytes of array data reversed: on a
 * little-endian host as the library does on a big-endian one. */
#ifdef MOXI_TEST_FLIP_ORDER
enum { FLIPPED = 1 };
#else
enum { FLIPPED = 0 };
#endif

/* The bytes of array data in a file, against a literal copy of them. */
static void test_byte_order(void)
{
    static const int8_t i8[3] = {1, -2, 127};
    static const uint8_t u8[3] = {1, 254, 127};
    static const int16_t i16[2] = {1, -2};
    static const uint16_t u16[2] = {0x0102, 0xFFFE};
    static const int32_t i32[2] = {0x01020304, -3653};
    static const uint32_t u32[2] = {0x01020304u, 0xFFFFFFFEu};
    static const int64_t i64[1] = {-2};
    static const uint64_t u64[2] = {(uint64_t)0x01020304u << 32 | 0x05060708u, 3};
    static const float f32[2] = {1.5f, -0.0f};
    static const double f64[2] = {-0.1, 1.0};
    static const uint8_t bits[2] = {0x35, 0x02};
    static const uint64_t text_at[3] = {0, 1, 3}, list_at[3] = {0, 1, 2};
    static const struct {
        uint8_t type, width;
        uint64_t length, size;
        const void *data;
        const char *bytes; /* as the specification has them */
    } T[12] = {
        {MOXI_INT8, 1, 3, 3, i8, "\x01\xFE\x7F"},
        {MOXI_UINT8, 1, 3, 3, u8, "\x01\xFE\x7F"},
        {MOXI_INT16, 2, 2, 4, i16, "\x01\x00\xFE\xFF"},
        {MOXI_UINT16, 2, 2, 4, u16, "\x02\x01\xFE\xFF"},
        {MOXI_INT32, 4, 2, 8, i32, "\x04\x03\x02\x01\xBB\xF1\xFF\xFF"},
        {MOXI_UINT32, 4, 2, 8, u32, "\x04\x03\x02\x01\xFE\xFF\xFF\xFF"},
        {MOXI_INT64, 8, 1, 8, i64, "\xFE\xFF\xFF\xFF\xFF\xFF\xFF\xFF"},
        {MOXI_UINT64, 8, 2, 16, u64, "\x08\x07\x06\x05\x04\x03\x02\x01\x03\x00\x00\x00\x00\x00\x00\x00"},
        {MOXI_FLOAT32, 4, 2, 8, f32, "\x00\x00\xC0\x3F\x00\x00\x00\x80"},
        {MOXI_FLOAT64, 8, 2, 16, f64, "\x9A\x99\x99\x99\x99\x99\xB9\xBF\x00\x00\x00\x00\x00\x00\xF0\x3F"},
        {MOXI_BOOL, 1, 10, 2, bits, "\x35\x02"},
        {MOXI_STRING, 8, 2, 24, text_at,
         "\x00\x00\x00\x00\x00\x00\x00\x00\x01\x00\x00\x00\x00\x00\x00\x00\x03\x00\x00\x00\x00\x00\x00\x00"}};
    membuf m;
    moxi_writer *w = open_writer(&m, MOXI_CODEC_NONE, 0);
    moxi_file *f = NULL;
    moxi_array_spec as;
    moxi_array a;
    moxi_array_info info;
    moxi_block_info b;
    const char *const one[1] = {"only"};
    const uint8_t second[1] = {0x02};
    uint32_t ids, no[12], list, holes, t;
    uint64_t k;

    CHECK_OK(moxi_add_strings(w, one, NULL, 1, &ids));
    CHECK_OK(moxi_add_axis(w, "samples", 7, 0, ids, NULL));
    for (t = 0; t < 12; t++) {
        uint8_t before[24];
        memset(&as, 0, sizeof as);
        as.type = T[t].type;
        as.child_array = MOXI_NONE;
        as.length = T[t].length;
        as.data = T[t].data;
        as.extra = (const uint8_t *)"abc";
        memcpy(before, T[t].data, (size_t)T[t].size);
        CHECK_OK(moxi_add_array(w, &as, &no[t]));
        CHECK(memcmp(before, T[t].data, (size_t)T[t].size) == 0); /* the caller's data are left alone */
    }
    memset(&as, 0, sizeof as);
    as.type = MOXI_LIST;
    as.child_array = no[3];
    as.length = 2;
    as.data = list_at;
    CHECK_OK(moxi_add_array(w, &as, &list));
    as.type = MOXI_INT32; /* its first element missing */
    as.child_array = MOXI_NONE;
    as.data = i32;
    as.validity = second;
    CHECK_OK(moxi_add_array(w, &as, &holes));
    CHECK_OK(moxi_writer_finish(w));
    moxi_writer_close(w);

    CHECK_OK(moxi_open_memory(m.p, m.n, NULL, &f));
    if (f != NULL) {
        CHECK_OK(moxi_validate(f));
        for (t = 0; t < 12; t++) {
            int same = 1;
            CHECK_OK(moxi_get_array(f, no[t], &info));
            CHECK_OK(moxi_get_block(f, info.data_block, &b));
            CHECK(b.stored_size == T[t].size && b.codec == MOXI_CODEC_NONE && b.offset + b.stored_size <= m.n);
            for (k = 0; k < T[t].size; k++) {
                uint64_t from = FLIPPED ? k ^ (uint64_t)(T[t].width - 1u) : k;
                if (m.p[b.offset + k] != (uint8_t)T[t].bytes[from]) same = 0;
            }
            if (!same) printf("  type %u\n", T[t].type);
            CHECK(same);
            CHECK_OK(moxi_read_array(f, no[t], &a));
            CHECK(a.data_size == T[t].size && memcmp(a.data, T[t].data, (size_t)T[t].size) == 0);
            moxi_free_array(f, &a);
        }
        CHECK_OK(moxi_get_array(f, list, &info));
        CHECK_OK(moxi_get_block(f, info.data_block, &b));
        CHECK(m.p[b.offset + (FLIPPED ? 15 : 8)] == 1 && m.p[b.offset + (FLIPPED ? 23 : 16)] == 2);
        CHECK_OK(moxi_get_array(f, holes, &info));
        CHECK_OK(moxi_get_block(f, info.validity_block, &b));
        CHECK(b.stored_size == 1 && m.p[b.offset] == 0x02);
        CHECK_OK(moxi_get_block(f, info.data_block, &b));
        CHECK(memcmp(m.p + b.offset, FLIPPED ? "\0\0\0\0\xFF\xFF\xF1\xBB" : "\0\0\0\0\xBB\xF1\xFF\xFF", 8) == 0);
        moxi_close(f);
    }
    free(m.p);
}

/* A file of some size, whose bytes must not depend on the machine that wrote
 * it: same input, same hash, on every host. After a change of the vendored
 * zstd the first hash may be another one; the second needs no zstd. */
static void test_same_bytes(void)
{
    enum { R = 150, C = 400 };
    static const char *const want[2] = {"9a62fdbd1ebf366580a002d89eee5b6c23e34823739c12bae885f96372b1b6a5", "5568450b286f563e65a18c75daf98ed0a6bfacbd79df306c74a1ef8c671b869f"};
    static double counts[R * C], abund[R * C], back[R * C];
    static char names[C][8];
    const char *ptrs[C];
    uint32_t x = 1, ids, map_no, map[R], parent[C + 1];
    int k, i, same;
    for (i = 0; i < R * C; i++) {
        x = x * 1664525u + 1013904223u;
        counts[i] = x >> 28 < 13 ? 0 : (double)(1u << (x >> 20 & 15)) + (x >> 8 & 7);
        abund[i] = (double)(x >> 12) / 1048576.0;
    }
    for (i = 0; i < C; i++) {
        sprintf(names[i], "n%d", i * 7 % C);
        ptrs[i] = names[i];
        parent[i] = C;
    }
    parent[C] = MOXI_NONE;
    for (i = 0; i < R; i++) map[i] = (uint32_t)(i * 2);
#ifdef MOXI_NO_ZSTD
    enum { FIRST = 1 };
#else
    enum { FIRST = 0 };
#endif
    for (k = FIRST; k < 2; k++) {
        membuf m;
        moxi_writer *w = open_writer(&m, k == 0 ? MOXI_CODEC_ZSTD : MOXI_CODEC_NONE, 5000);
        moxi_file *f = NULL;
        moxi_matrix_spec ms;
        moxi_matrix mx;
        moxi_array_spec as;
        moxi_tree_spec ts;
        uint8_t sha[32];
        char text[65];
        CHECK_OK(moxi_add_strings(w, ptrs, NULL, C, &ids));
        CHECK_OK(moxi_add_axis(w, "samples", 7, 0, ids, NULL));
        CHECK_OK(moxi_add_strings(w, ptrs, NULL, C, &ids));
        CHECK_OK(moxi_add_axis(w, "asv", 3, 1, ids, NULL));
        memset(&as, 0, sizeof as);
        as.type = MOXI_UINT32;
        as.child_array = MOXI_NONE;
        as.length = R;
        as.data = map;
        CHECK_OK(moxi_add_array(w, &as, &map_no));
        memset(&ms, 0, sizeof ms);
        ms.name = "counts";
        ms.name_len = 6;
        ms.col_axis = 1;
        ms.row_map = map_no;
        ms.col_map = MOXI_NONE;
        ms.n_rows = R;
        ms.n_cols = C;
        CHECK_OK(write_dense(w, &ms, counts, NULL, 1, NULL));
        ms.name = "abund";
        ms.name_len = 5;
        CHECK_OK(moxi_add_array(w, &as, &ms.row_map));
        CHECK_OK(write_dense(w, &ms, abund, NULL, 0, NULL));
        memset(&ts, 0, sizeof ts);
        as.length = C + 1;
        as.data = parent;
        CHECK_OK(moxi_add_array(w, &as, &ts.parent_array));
        ts.name = "star";
        ts.name_len = 4;
        ts.axis = 1;
        ts.n_nodes = C + 1;
        ts.length_array = ts.label_array = ts.support_array = MOXI_NONE;
        CHECK_OK(moxi_add_tree(w, &ts, NULL));
        CHECK_OK(moxi_set_file_written(w, 1700000000000000LL));
        CHECK_OK(moxi_set_file_writer(w, "test_moxi 1.0"));
        CHECK_OK(moxi_writer_finish(w));
        CHECK_OK(moxi_writer_sha256(w, sha));
        moxi_writer_close(w);
        moxi_sha256_text(sha, text);
        printf("  %u bytes, sha256 %s\n", (unsigned)m.n, text);
#ifdef MOXI_SYSTEM_ZSTD
        if (k == 0) text[0] = '\0'; /* see spec D16.2: another zstd may write other bytes */
#endif
        CHECK(FLIPPED || text[0] == '\0' || strcmp(text, want[k]) == 0);
        CHECK_OK(moxi_open_memory(m.p, m.n, NULL, &f));
        if (f != NULL) {
            CHECK_OK(moxi_validate(f));
            CHECK_OK(moxi_get_matrix(f, 0, &mx));
            CHECK((mx.flags & MOXI_MATRIX_SPARSE) != 0 && mx.elem_type == MOXI_UINT16 && mx.n_chunks > 1);
            CHECK_OK(read_dense(f, 0, back, -1.0));
            for (same = 1, i = 0; i < R * C; i++) same = same && back[i] == counts[i];
            CHECK(same);
            CHECK_OK(moxi_get_matrix(f, 1, &mx));
            CHECK((mx.flags & MOXI_MATRIX_SPARSE) == 0 && mx.elem_type == MOXI_FLOAT64);
            CHECK_OK(read_dense(f, 1, back, -1.0));
            for (same = 1, i = 0; i < R * C; i++) same = same && back[i] == abund[i];
            CHECK(same);
            moxi_close(f);
        }
        free(m.p);
    }
}

/* ---- damage -------------------------------------------------------------- */

/* Opens a possibly damaged file and touches everything in it. Returns the
 * first failure; must never crash or read out of bounds. */
static int exercise(const uint8_t *p, size_t n)
{
    moxi_open_options oo;
    moxi_file *f = NULL;
    moxi_info info;
    uint32_t i, no;
    int rc;
    memset(&oo, 0, sizeof oo);
    oo.max_block_size = 1u << 24;
    rc = moxi_open_memory(p, n, &oo, &f);
    if (rc != MOXI_OK) return rc;
    moxi_get_info(f, &info);
    rc = moxi_validate(f);
    for (i = 0; i < info.n_matrices; i++) {
        moxi_matrix mx;
        csr_t csr;
        double *d;
        moxi_get_matrix(f, i, &mx);
        if (mx.n_rows > 4096 || mx.n_cols > 4096) continue;
        d = (double *)malloc((size_t)(mx.n_rows * mx.n_cols + 1) * sizeof *d);
        if (d != NULL) {
            int r2 = read_dense(f, i, d, 0.0);
            if (rc == MOXI_OK) rc = r2;
            free(d);
        }
        if (read_csr(f, i, &csr, 0.0) == MOXI_OK) moxi_free_sparse(f, &csr.s);
    }
    moxi_default_matrix(f, &no);
    moxi_close(f);
    return rc;
}

static uint32_t rng_state = 12345;
static uint32_t rng(void)
{
    rng_state = rng_state * 1664525u + 1013904223u;
    return rng_state >> 8;
}

static void test_damage(const membuf *good)
{
    uint8_t *p = (uint8_t *)malloc(good->n);
    size_t i;
    int rejected = 0, trials = 0, t;
    if (p == NULL) return;

    CHECK(exercise(good->p, good->n) == MOXI_OK);
    /* truncation at every length */
    for (i = 0; i < good->n; i += (good->n > 4000 ? 7 : 1)) CHECK(exercise(good->p, i) != MOXI_OK);
    /* one flipped bit in every byte: each is either caught or harmless */
    for (i = 0; i < good->n; i++) {
        memcpy(p, good->p, good->n);
        p[i] ^= (uint8_t)(1u << (i % 8));
        trials++;
        if (exercise(p, good->n) != MOXI_OK) rejected++;
    }
    printf("  bit flips: %d of %d rejected\n", rejected, trials);
    CHECK(rejected > trials * 9 / 10);
    /* random multi-byte damage */
    for (t = 0; t < 3000; t++) {
        int k, nb = 1 + (int)(rng() % 6);
        memcpy(p, good->p, good->n);
        for (k = 0; k < nb; k++) p[rng() % good->n] = (uint8_t)rng();
        exercise(p, good->n);
    }
    free(p);
}

/* Without compression the damage reaches the decoded structures directly,
 * past the CRC, by fixing nothing: the CRC then rejects it. To test the
 * checks behind the CRC, the directory of an uncompressed file is damaged
 * and its CRC in the trailer recomputed. */
static uint32_t crc32_ref(const uint8_t *p, size_t n)
{
    uint32_t crc = 0xFFFFFFFFu;
    size_t i;
    int k;
    for (i = 0; i < n; i++) {
        crc ^= p[i];
        for (k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static uint64_t rd64(const uint8_t *p)
{
    uint64_t v = 0;
    int k;
    for (k = 7; k >= 0; k--) v = (v << 8) | p[k];
    return v;
}

static void test_directory_damage(void)
{
    membuf good;
    uint8_t *p, *tail;
    uint64_t dir_off, dir_size;
    size_t i;
    int t, rejected = 0, trials = 0;
    build(&good, MOXI_CODEC_NONE, 0);
    p = (uint8_t *)malloc(good.n);
    if (p == NULL || good.n < 64) return;
    tail = good.p + good.n - 80;
    dir_off = rd64(tail);
    dir_size = rd64(tail + 8);
    CHECK(tail[28] == MOXI_CODEC_NONE && crc32_ref(good.p + dir_off, (size_t)dir_size) == (uint32_t)rd64(tail + 24));
    for (i = 0; i < dir_size; i++) {
        for (t = 0; t < 3; t++) {
            uint32_t crc;
            memcpy(p, good.p, good.n);
            p[dir_off + i] = t == 0 ? (uint8_t)(p[dir_off + i] ^ 1u) : t == 1 ? 0xFF : (uint8_t)rng();
            crc = crc32_ref(p + dir_off, (size_t)dir_size);
            p[good.n - 80 + 24] = (uint8_t)crc;
            p[good.n - 80 + 25] = (uint8_t)(crc >> 8);
            p[good.n - 80 + 26] = (uint8_t)(crc >> 16);
            p[good.n - 80 + 27] = (uint8_t)(crc >> 24);
            trials++;
            if (exercise(p, good.n) != MOXI_OK) rejected++;
        }
    }
    printf("  directory damage: %d of %d rejected\n", rejected, trials);
    free(p);
    free(good.p);
}

static void wr64(uint8_t *p, uint64_t v)
{
    int k;
    for (k = 0; k < 8; k++) p[k] = (uint8_t)(v >> (8 * k));
}

/* A copy of an uncompressed file in which directory table `table` (its
 * records `size` bytes each) has one more record, `extra`. */
static void add_record(const membuf *in, unsigned table, unsigned size, const uint8_t *extra, membuf *out)
{
    const uint8_t *tail = in->p + in->n - 80;
    size_t dir_at = (size_t)rd64(tail), dir_n = (size_t)rd64(tail + 8), e, old;
    uint8_t trailer[80], zero[8] = {0};
    memset(out, 0, sizeof *out);
    memcpy(trailer, tail, 80);
    mem_write(out, in->p, dir_at + dir_n);
    mem_write(out, zero, (8 - out->n % 8) % 8);
    e = dir_at + 8 + 24 * (size_t)(table - 1);
    CHECK(in->p[e] == table && in->p[e + 4] == size);
    old = (size_t)rd64(in->p + e + 8) * size;
    wr64(out->p + e + 8, rd64(in->p + e + 8) + 1);
    wr64(out->p + e + 16, out->n - dir_at);
    mem_write(out, in->p + dir_at + (size_t)rd64(in->p + e + 16), old);
    mem_write(out, extra, size);
    wr64(trailer + 8, out->n - dir_at);
    wr64(trailer + 16, out->n - dir_at);
    wr64(trailer + 24, crc32_ref(out->p + dir_at, out->n - dir_at) | (uint64_t)1 << 48);
    mem_write(out, zero, (8 - out->n % 8) % 8);
    wr64(trailer + 32, out->n + 80);
    mem_write(out, trailer, 80);
}

/* CHUNK and LEVEL records that no matrix or hierarchy owns: nothing would
 * check them, so a file cannot have them (spec D10.1, D12). */
static void test_unowned_records(void)
{
    membuf good, bad;
    moxi_file *f = NULL;
    moxi_open_options oo;
    char err[200];
    uint8_t level[8] = {0xF0, 0xFF, 0xFF, 0x7F, 0xFF, 0xFF, 0xFF, 0xFF}, chunk[32] = {0}, axis[16] = {0};
    memset(&oo, 0, sizeof oo);
    oo.errbuf = err;
    oo.errbuf_size = sizeof err;
    build(&good, MOXI_CODEC_NONE, 0);

    add_record(&good, 10, sizeof level, level, &bad);
    CHECK(moxi_open_memory(bad.p, bad.n, &oo, &f) == MOXI_E_FORMAT && f == NULL && strstr(err, "LEVEL") != NULL);
    free(bad.p);
    memset(level, 0, sizeof level); /* also when what it refers to exists */
    add_record(&good, 10, sizeof level, level, &bad);
    CHECK(moxi_open_memory(bad.p, bad.n, &oo, &f) == MOXI_E_FORMAT && f == NULL);
    free(bad.p);
    add_record(&good, 7, sizeof chunk, chunk, &bad);
    CHECK(moxi_open_memory(bad.p, bad.n, &oo, &f) == MOXI_E_FORMAT && f == NULL && strstr(err, "CHUNK") != NULL);
    free(bad.p);
    /* add_record itself is right: this one gets as far as the names */
    add_record(&good, 4, sizeof axis, axis, &bad);
    CHECK(moxi_open_memory(bad.p, bad.n, &oo, &f) == MOXI_E_FORMAT && strstr(err, "NAMES has fewer") != NULL);
    free(bad.p);
    free(good.p);
}

/* Record `i` of directory table `table` in an uncompressed file. */
static uint8_t *record(const membuf *m, unsigned table, uint32_t i)
{
    uint8_t *dir = m->p + rd64(m->p + m->n - 80), *e = dir + 8 + 24 * (size_t)(table - 1);
    return dir + rd64(e + 16) + (size_t)i * (e[4] | (size_t)e[5] << 8);
}

/* Makes the CRC of an uncompressed directory right again. */
static void fix_directory(const membuf *m)
{
    uint8_t *tail = m->p + m->n - 80;
    wr64(tail + 24, crc32_ref(m->p + rd64(tail), (size_t)rd64(tail + 8)) | (uint64_t)1 << 48);
}

/* A brief file whose matrix has no columns and claims as many rows as an axis
 * can have. Nothing but the identifiers is large, and reading the matrix does
 * not need those, so neither time nor memory may depend on the number. */
static void test_many_rows(void)
{
    static const char *const one[1] = {"x"};
    uint64_t rows = 0xFFFFFFFEu;
    membuf m;
    moxi_writer *w = open_writer(&m, MOXI_CODEC_NONE, 0);
    moxi_file *f = NULL;
    moxi_open_options oo;
    moxi_matrix_spec ms;
    csr_t csr;
    char err[200] = "";
    uint32_t ids, none, ids_block;
    double cell;
    int32_t whole;
    int k;
    CHECK_OK(moxi_add_strings(w, one, NULL, 1, &ids));
    CHECK_OK(moxi_add_axis(w, "samples", 7, 0, ids, NULL));
    CHECK_OK(moxi_add_strings(w, NULL, NULL, 0, &none));
    CHECK_OK(moxi_add_axis(w, "nothing", 7, 1, none, NULL));
    memset(&ms, 0, sizeof ms);
    ms.name = "m";
    ms.name_len = 1;
    ms.col_axis = 1;
    ms.row_map = ms.col_map = MOXI_NONE;
    ms.n_rows = 1;
    CHECK_OK(write_dense(w, &ms, NULL, NULL, 0, NULL));
    CHECK_OK(moxi_writer_finish(w));
    moxi_writer_close(w);
    CHECK(record(&m, 6, 0)[49] == 0); /* dense */
    ids_block = record(&m, 3, ids)[8];
    record(&m, 2, ids_block)[28] = MOXI_CODEC_ZSTD; /* so that the two sizes may differ */
    memset(&oo, 0, sizeof oo);
    oo.max_total_size = UINT64_MAX;
    oo.errbuf = err;
    oo.errbuf_size = sizeof err;
    for (k = 0; k < 2; k++, rows++) {
        wr64(record(&m, 2, ids_block) + 16, 8 * (rows + 1));
        wr64(record(&m, 3, ids) + 24, rows);
        wr64(record(&m, 4, 0) + 8, rows);
        wr64(record(&m, 6, 0) + 16, rows);
        wr64(record(&m, 7, 0) + 8, rows);
        fix_directory(&m);
        if (k == 1) { /* one entry too many for an axis */
            CHECK(moxi_open_memory(m.p, m.n, &oo, &f) == MOXI_E_FORMAT && strstr(err, "2^32 - 2 entries") != NULL);
            break;
        }
        CHECK(moxi_open_memory(m.p, m.n, NULL, &f) == MOXI_E_LIMIT); /* by default, 1 GiB in all */
        CHECK_OK(moxi_open_memory(m.p, m.n, &oo, &f));
        if (f != NULL) {
            CHECK_OK(read_dense(f, 0, &cell, 0));
            CHECK_OK(read_dense_i32(f, 0, &whole));
            CHECK(read_csr(f, 0, &csr, 0) == MOXI_E_LIMIT);
            CHECK(moxi_validate(f) == MOXI_E_LIMIT);
            moxi_close(f);
            f = NULL;
        }
    }
    free(m.p);
}

static void wr32(uint8_t *p, uint32_t v)
{
    int k;
    for (k = 0; k < 4; k++) p[k] = (uint8_t)(v >> (8 * k));
}

/* Opens the bytes, after making the CRC of the directory right. */
static int open_changed(const membuf *m, uint64_t max_total, char *err)
{
    moxi_open_options oo;
    moxi_file *f = NULL;
    int rc;
    memset(&oo, 0, sizeof oo);
    oo.max_total_size = max_total;
    oo.errbuf = err;
    oo.errbuf_size = 200;
    err[0] = '\0';
    fix_directory(m);
    rc = moxi_open_memory(m->p, m->n, &oo, &f);
    moxi_close(f);
    return rc;
}

/* Many records that share one array, or arrays that share one block, would
 * make a brief file decode to a very large one (spec D7.1); and a file that
 * decodes to more than the caller allows is refused (D17.2). */
static void test_used_once(void)
{
    membuf m;
    moxi_file *f = NULL;
    moxi_info info;
    moxi_block_info b;
    uint64_t total;
    uint32_t i, was;
    char err[200];
    uint8_t *p;
    build(&m, MOXI_CODEC_NONE, 0);
    CHECK_OK(open_changed(&m, 0, err));

    p = record(&m, 5, 1) + 8; /* the array of field 1: that of field 0 */
    was = (uint32_t)rd64(p);
    wr32(p, (uint32_t)rd64(record(&m, 5, 0) + 8));
    CHECK(open_changed(&m, 0, err) == MOXI_E_FORMAT && strstr(err, "field 1") != NULL && strstr(err, "used elsewhere") != NULL);
    wr32(p, was);
    p = record(&m, 3, 1) + 8; /* the data of array 1: the text of array 0 */
    was = (uint32_t)rd64(p);
    wr32(p, (uint32_t)rd64(record(&m, 3, 0) + 8));
    CHECK(open_changed(&m, 0, err) == MOXI_E_FORMAT);
    wr32(p, was);
    CHECK_OK(open_changed(&m, 0, err));

    CHECK_OK(moxi_open_memory(m.p, m.n, NULL, &f));
    CHECK_OK(moxi_get_info(f, &info));
    total = rd64(m.p + m.n - 80 + 16);
    for (i = 0; i < info.n_blocks; i++) {
        moxi_get_block(f, i, &b);
        total += b.decoded_size;
    }
    moxi_close(f);
    CHECK_OK(open_changed(&m, total, err));
    CHECK(open_changed(&m, total - 1, err) == MOXI_E_LIMIT);
    CHECK(open_changed(&m, 1, err) == MOXI_E_LIMIT);
    free(m.p);
}

/* An unknown code or flag means that the file needs a newer reader; code 0 is
 * invalid where it has no meaning (spec D1). */
static void test_unsupported(void)
{
    static const struct {
        uint8_t table, record, at, value;
        int rc;
    } T[] = {
        {2, 0, 28, 2, MOXI_E_UNSUPPORTED},    /* codec */
        {2, 0, 29, 3, MOXI_E_UNSUPPORTED},    /* filter */
        {3, 0, 0, 14, MOXI_E_UNSUPPORTED},    /* type */
        {3, 0, 0, 0, MOXI_E_FORMAT},
        {3, 0, 1, 5, MOXI_E_UNSUPPORTED},     /* logical */
        {3, 0, 2, 2, MOXI_E_UNSUPPORTED},     /* flags of an array */
        {4, 1, 0, 0, MOXI_OK},                /* flags of an axis: no features, features */
        {4, 1, 0, 1, MOXI_OK},
        {4, 1, 0, 2, MOXI_E_FORMAT},          /* no bit but the first is allowed (D8.1) */
        {4, 1, 0, 3, MOXI_E_FORMAT},
        {4, 1, 0, 0x80, MOXI_E_FORMAT},
        {4, 1, 1, 1, MOXI_OK},                /* reserved */
        {4, 0, 0, 1, MOXI_E_FORMAT},          /* the samples are no features */
        {5, 7, 0, 9, MOXI_E_UNSUPPORTED},     /* owner of a field */
        {5, 7, 0, 3, MOXI_E_FORMAT},          /* a known one, but not for fields */
        {6, 0, 48, 14, MOXI_E_UNSUPPORTED},   /* elem_type */
        {6, 0, 48, 12, MOXI_E_FORMAT},
        {6, 0, 48, 0, MOXI_E_FORMAT},
        {6, 0, 49, 2, MOXI_E_FORMAT},         /* flags of a matrix: implicit missing, but dense */
        {6, 0, 49, 1, MOXI_E_FORMAT},         /* sparse, with the chunks of a dense one */
        {6, 0, 49, 8, MOXI_E_FORMAT},         /* no bit but the three is allowed (D10.1) */
        {6, 0, 49, 0x80, MOXI_E_FORMAT},
        {6, 0, 50, 1, MOXI_OK},               /* reserved */
        {6, 0, 55, 1, MOXI_OK},
        {8, 0, 7, 0x80, MOXI_E_UNSUPPORTED},  /* flags of a tree, an attribute */
        {11, 0, 1, 3, MOXI_E_UNSUPPORTED},
        {11, 7, 0, 9, MOXI_E_UNSUPPORTED},    /* owner of an attribute */
        {11, 7, 0, 6, MOXI_E_FORMAT},
    };
    membuf m;
    char err[200];
    size_t i;
    uint8_t *dir;
    build(&m, MOXI_CODEC_NONE, 0);
    for (i = 0; i < sizeof T / sizeof T[0]; i++) {
        uint8_t *p = record(&m, T[i].table, T[i].record) + T[i].at, was = *p;
        int rc;
        *p = T[i].value;
        rc = open_changed(&m, 0, err);
        if (rc != T[i].rc) printf("  table %u, value %u: %d %s\n", T[i].table, T[i].value, rc, err);
        CHECK(rc == T[i].rc);
        *p = was;
    }
    dir = m.p + rd64(m.p + m.n - 80);
    dir[8 + 2] = 3; /* flags of a table entry */
    CHECK(open_changed(&m, 0, err) == MOXI_E_UNSUPPORTED);
    dir[8 + 2] = 1;
    CHECK_OK(open_changed(&m, 0, err));
    m.p[9] = 1; /* versions */
    CHECK(open_changed(&m, 0, err) == MOXI_E_VERSION);
    m.p[9] = 0;
    for (i = 0; i < 6; i++) { /* no reader looks at the version to decide how to read a file */
        m.p[10] = (uint8_t)i;
        CHECK(open_changed(&m, 0, err) == (i == MOXI_FORMAT_MINOR ? MOXI_OK : MOXI_E_VERSION));
    }
    free(m.p);
}

/* ---- the feature flag, spec D8.1 --------------------------------------------- */

static void test_feature_axes(void)
{
    static const char *const ids[2] = {"a", "b"};
    membuf m;
    moxi_writer *w = open_writer(&m, MOXI_CODEC_NONE, 0);
    moxi_file *f = NULL;
    moxi_axis x;
    uint32_t a[4];
    int i;
    for (i = 0; i < 4; i++) CHECK_OK(moxi_add_strings(w, ids, NULL, 2, &a[i]));
    CHECK(moxi_add_axis(w, "asv", 3, 1, a[0], NULL) == MOXI_E_ARG && strstr(moxi_writer_errmsg(w), "the first axis is the sample axis") != NULL);
    for (i = 0; i < 4; i++) { /* the name of the first axis is `samples`, and no other is like it */
        static const char *const names[4] = {"sample", "Samples", "subject", ""};
        CHECK(moxi_add_axis(w, names[i], strlen(names[i]), 0, a[0], NULL) == MOXI_E_ARG && strstr(moxi_writer_errmsg(w), "its name must be `samples`") != NULL);
    }
    CHECK_OK(moxi_add_axis(w, "samples", 7, 0, a[0], NULL));
    for (i = 0; i < 4; i++) {
        static const char *const names[4] = {"sample", "samples", "SAMPLE", "sAmPlEs"};
        CHECK(moxi_add_axis(w, names[i], strlen(names[i]), 1, a[1], NULL) == MOXI_E_ARG && strstr(moxi_writer_errmsg(w), "only the first axis can be called") != NULL);
        CHECK(moxi_means_samples(names[i], strlen(names[i])));
    }
    CHECK(!moxi_means_samples("sampl", 5) && !moxi_means_samples("samplez", 7) && !moxi_means_samples("sampless", 8) && !moxi_means_samples("s\xC3\xA4mple", 7) &&
          !moxi_means_samples(NULL, 0) && !moxi_means_samples("", 0));
    CHECK_OK(moxi_add_axis(w, "asv", 3, 1, a[1], NULL));
    CHECK_OK(moxi_add_axis(w, "subject", 7, 0, a[2], NULL));
    CHECK_OK(moxi_add_axis(w, "gene", 4, 256, a[3], NULL)); /* any number but 0 is yes */
    CHECK_OK(moxi_writer_finish(w));
    moxi_writer_close(w);
    CHECK_OK(moxi_open_memory(m.p, m.n, NULL, &f));
    CHECK_OK(moxi_validate(f));
    for (i = 0; i < 4; i++) {
        CHECK(record(&m, 4, (uint32_t)i)[0] == i % 2);
        CHECK(moxi_get_axis(f, (uint32_t)i, &x) == MOXI_OK && x.is_feature == i % 2);
    }
    moxi_close(f);
    free(m.p);
}

static uint32_t add_strs(moxi_writer *w, const char *const *s, uint64_t n)
{
    uint32_t a = MOXI_NONE;
    CHECK_OK(moxi_add_strings(w, s, NULL, n, &a));
    return a;
}

/* ---- the default matrix, spec D15.2 and D17.4 ---------------------------------- */

/* A file with n matrices, a, b and c, in which the attribute `default` is `name`, or a number
 * when that is empty, or absent when it is NULL. */
static int finish_with_default(membuf *m, int n, const char *name, char *err, size_t err_size)
{
    static const char *const ids[2] = {"x", "y"}, *const names[3] = {"a", "b", "c"};
    static const int8_t cells[4] = {1, 2, 3, 4};
    moxi_writer *w = open_writer(m, MOXI_CODEC_NONE, 0);
    uint32_t a;
    int i, rc;
    CHECK_OK(moxi_add_axis(w, "samples", 7, 0, add_strs(w, ids, 2), NULL));
    for (i = 0; i < n; i++) {
        moxi_matrix_spec ms;
        moxi_cells c;
        memset(&ms, 0, sizeof ms);
        ms.name = names[i];
        ms.name_len = 1;
        ms.row_map = ms.col_map = MOXI_NONE;
        ms.n_rows = ms.n_cols = 2;
        memset(&c, 0, sizeof c);
        c.values = numbers(cells, MOXI_INT8, NULL);
        CHECK_OK(moxi_write_matrix(w, &ms, &c, NULL));
    }
    if (name != NULL && *name == '\0') {
        CHECK_OK(add_integers(w, (const int64_t[1]){1}, 1, NULL, &a, (uint8_t[1]){0}));
        CHECK_OK(moxi_add_attr(w, MOXI_OWNER_FILE, 0, "default", 7, a, 1));
    } else if (name != NULL) {
        add_str_attr(w, MOXI_OWNER_FILE, 0, "default", name);
    }
    rc = moxi_writer_finish(w);
    snprintf(err, err_size, "%s", moxi_writer_errmsg(w));
    moxi_writer_close(w);
    return rc;
}

static void test_default_matrix(void)
{
    static const struct {
        int n;
        const char *name;
        uint32_t no; /* MOXI_NONE: there is none */
        const char *error;
    } cases[] = {{1, NULL, 0, NULL}, {0, NULL, MOXI_NONE, NULL}, {3, "b", 1, NULL}, {3, "a", 0, NULL}, {3, NULL, 0, NULL},
                 {3, "d", 0, "names a matrix that does not exist (D15.2)"}, {3, "", 0, "`default` of the file must be one string, and is one value of type uint8 (D13.1)"}};
    size_t i;
    for (i = 0; i < MX_COUNT(cases); i++) {
        membuf m;
        moxi_file *f = NULL;
        uint32_t no = 12345;
        char err[300];
        int rc = finish_with_default(&m, cases[i].n, cases[i].name, err, sizeof err);
        CHECK(cases[i].error == NULL ? rc == MOXI_OK : rc == MOXI_E_ARG && strstr(err, cases[i].error) != NULL);
        if (rc == MOXI_OK) {
            CHECK_OK(moxi_open_memory(m.p, m.n, NULL, &f));
            CHECK_OK(moxi_validate(f));
            CHECK(moxi_default_matrix(f, &no) == (cases[i].no == MOXI_NONE ? MOXI_E_ARG : MOXI_OK) && no == cases[i].no);
            moxi_close(f);
        }
        free(m.p);
    }
}

/* A file whose `default` names no matrix opens, since no other record depends on it; asking for
 * the default matrix and validating find it (spec D18). */
static void test_default_of_invalid_file(void)
{
    membuf m;
    moxi_file *f = NULL;
    moxi_attr at;
    moxi_array_info a;
    uint32_t no = 12345;
    char err[300];
    uint8_t *block;
    CHECK_OK(finish_with_default(&m, 3, "b", err, sizeof err));
    CHECK_OK(moxi_open_memory(m.p, m.n, NULL, &f));
    CHECK_OK(moxi_get_attr(f, moxi_find_attr(f, MOXI_OWNER_FILE, 0, "default", 7), &at));
    CHECK_OK(moxi_get_array(f, at.array, &a));
    moxi_close(f);
    f = NULL;
    block = record(&m, 2, a.extra_block); /* the text of the attribute: "b" becomes "d" */
    m.p[rd64(block)] = 'd';
    wr32(block + 24, crc32_ref(m.p + rd64(block), rd64(block + 8)));
    CHECK_OK(open_changed(&m, 0, err));
    CHECK_OK(moxi_open_memory(m.p, m.n, NULL, &f));
    CHECK(moxi_default_matrix(f, &no) == MOXI_E_FORMAT && no == MOXI_NONE && strstr(moxi_errmsg(f), "does not exist (D15.2)") != NULL);
    CHECK(moxi_validate(f) == MOXI_E_FORMAT);
    moxi_close(f);
    free(m.p);
}

/* ---- the types of registered keys, spec D13.1 -------------------------------- */

/* What a value can be. A sequence of the first is what "strings" asks for. */
enum { V_STRING, V_ENUM, V_REF, V_BOOL, V_INT8, V_UINT64, V_FLOAT32, V_FLOAT64, V_DATE, V_DATETIME, V_LIST, V_LIST_OF_INT8, V_LIST_OF_ENUM, N_VALUES };

/* What every string says. The hashes of files are the only text whose content is checked. */
static const char A_HASH[] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
static const char *a_text = "m";

static uint32_t add_one_value(moxi_writer *w, int v, int missing)
{
    static const uint8_t types[N_VALUES] = {MOXI_STRING, MOXI_UINT8, MOXI_UINT32, MOXI_BOOL, MOXI_INT8, MOXI_UINT64, MOXI_FLOAT32, MOXI_FLOAT64, MOXI_INT32, MOXI_INT64, MOXI_LIST, MOXI_LIST, MOXI_LIST};
    static const uint8_t logicals[N_VALUES] = {0, MOXI_L_ENUM, MOXI_L_REF, 0, 0, 0, 0, 0, MOXI_L_DATE, MOXI_L_DATETIME, 0, 0, 0};
    static const char *const none[1] = {NULL};
    const char *const text[1] = {a_text};
    static const uint64_t zero[2] = {0, 0}, one[2] = {0, 1};
    static const uint8_t no = 0;
    moxi_array_spec s;
    uint32_t a = MOXI_NONE;
    if (v == V_STRING) return add_strs(w, missing ? none : text, 1);
    memset(&s, 0, sizeof s);
    s.type = types[v];
    s.logical = logicals[v];
    s.child_array = v == V_ENUM || v == V_LIST ? add_strs(w, text, 1) : v > V_LIST ? add_one_value(w, v == V_LIST_OF_ENUM ? V_ENUM : V_INT8, 0) : MOXI_NONE;
    s.length = 1;
    s.validity = missing ? &no : NULL;
    s.data = v >= V_LIST && !missing ? one : zero;
    if (v == V_LIST && missing) s.child_array = add_strs(w, text, 0);
    if (v > V_LIST && missing) return add_one_value(w, V_LIST, 1);
    CHECK_OK(moxi_add_array(w, &s, &a));
    return a;
}

/* A file with a tree, a hierarchy, a matrix, a history, and fields of each kind. The matrix is
 * called m, which is also what every string says: so `default` names something. */
static void add_all_kinds(moxi_writer *w)
{
    static const uint8_t field_of[4] = {MOXI_OWNER_AXIS, MOXI_OWNER_MATRIX_ROWS, MOXI_OWNER_MATRIX_COLS, MOXI_OWNER_HISTORY};
    static const uint32_t root[1] = {MOXI_NONE};
    static const int8_t cell[1] = {1};
    const moxi_values parents = numbers(root, MOXI_UINT32, NULL);
    moxi_cells c;
    moxi_matrix_spec ms;
    moxi_tree_spec ts;
    const uint32_t level = 0, none = MOXI_NONE;
    int i;
    CHECK_OK(moxi_add_axis(w, "samples", 7, 0, add_strs(w, (const char *const[1]){"m"}, 1), NULL));
    for (i = 0; i < 4; i++) CHECK_OK(moxi_add_field(w, field_of[i], 0, "m", 1, add_one_value(w, V_ENUM, 0), MOXI_NONE, NULL));
    memset(&ms, 0, sizeof ms);
    ms.name = "m";
    ms.name_len = 1;
    ms.row_map = ms.col_map = MOXI_NONE;
    ms.n_rows = ms.n_cols = 1;
    memset(&c, 0, sizeof c);
    c.values = numbers(cell, MOXI_INT8, NULL);
    CHECK_OK(moxi_write_matrix(w, &ms, &c, NULL));
    memset(&ts, 0, sizeof ts);
    ts.name = "t";
    ts.name_len = 1;
    ts.n_nodes = 1;
    ts.length_array = ts.label_array = ts.support_array = MOXI_NONE;
    CHECK_OK(moxi_add_values(w, &parents, 1, MOXI_L_NONE, 0, &ts.parent_array));
    CHECK_OK(moxi_add_tree(w, &ts, NULL));
    CHECK_OK(moxi_add_hierarchy(w, "h", 1, 0, &level, &none, 1, NULL));
}

/* One file with an axis, a matrix, a tree, a hierarchy and two fields of these names, which is valid,
 * or refused for the reason that `why` is a part of. */
static void names_case(const char *axis, const char *matrix, const char *tree, const char *hierarchy, const char *field, const char *why)
{
    static const uint32_t root[2] = {MOXI_NONE, MOXI_NONE};
    static const int8_t cell[1] = {1};
    static const char *const one[1] = {"x"};
    const moxi_values parents = numbers(root, MOXI_UINT32, NULL);
    const uint32_t level = 0, none = MOXI_NONE;
    int memory;
    for (memory = 0; memory < 2; memory++) {
        membuf m;
        moxi_writer *w;
        moxi_file *f = NULL;
        moxi_cells c;
        moxi_matrix_spec ms;
        moxi_tree_spec ts;
        int rc;
        if (memory) CHECK_OK(moxi_writer_open_dataset(NULL, &w));
        else w = open_writer(&m, MOXI_CODEC_NONE, 0);
        CHECK_OK(moxi_add_axis(w, "samples", 7, 0, add_strs(w, one, 1), NULL));
        CHECK_OK(moxi_add_axis(w, axis, strlen(axis), 1, add_strs(w, one, 1), NULL));
        CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 0, "Age", 3, add_strs(w, one, 1), MOXI_NONE, NULL));
        CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 0, field, strlen(field), add_strs(w, one, 1), MOXI_NONE, NULL));
        CHECK_OK(moxi_add_field(w, MOXI_OWNER_AXIS, 1, "age", 3, add_strs(w, one, 1), MOXI_NONE, NULL)); /* another owner */
        memset(&ms, 0, sizeof ms);
        ms.name = matrix;
        ms.name_len = strlen(matrix);
        ms.col_axis = 1;
        ms.row_map = ms.col_map = MOXI_NONE;
        ms.n_rows = ms.n_cols = 1;
        memset(&c, 0, sizeof c);
        c.values = numbers(cell, MOXI_INT8, NULL);
        CHECK_OK(moxi_write_matrix(w, &ms, &c, NULL));
        memset(&ts, 0, sizeof ts);
        ts.name = tree;
        ts.name_len = strlen(tree);
        ts.n_nodes = 1;
        ts.length_array = ts.label_array = ts.support_array = MOXI_NONE;
        CHECK_OK(moxi_add_values(w, &parents, 1, MOXI_L_NONE, 0, &ts.parent_array));
        CHECK_OK(moxi_add_tree(w, &ts, NULL));
        CHECK_OK(moxi_add_hierarchy(w, hierarchy, strlen(hierarchy), 0, &level, &none, 1, NULL));
        rc = memory ? moxi_writer_finish_dataset(w, &f) : moxi_writer_finish(w);
        if (why == NULL) CHECK_OK(rc);
        else if (rc != MOXI_E_ARG || strstr(moxi_writer_errmsg(w), why) == NULL) {
            printf("  %d: %s\n", rc, moxi_writer_errmsg(w));
            CHECK(!"the names are refused for this reason");
        }
        moxi_close(f);
        moxi_writer_close(w);
        if (!memory) free(m.p);
    }
}

static void test_names(void)
{
    CHECK(moxi_same_name("16S", 3, "16s", 3) && moxi_same_name("", 0, "", 0) && !moxi_same_name("a", 1, "ab", 2) && !moxi_same_name("[", 1, "{", 1));
    CHECK(!moxi_same_name("\xC3\x84", 2, "\xC3\xA4", 2) && !moxi_same_name("@", 1, "`", 1)); /* letters of ASCII, and no others */
    names_case("asvs", "16s", "phylogeny", "taxonomy", "samples", NULL); /* a field can be called as an object */
    names_case("asvs", "\xC3\x84", "\xC3\xA4", "taxonomy", "sex", NULL);
    names_case("16s", "16s", "t", "h", "sex", "an axis and a matrix have the same name, `16s` (D2.1)");
    names_case("asvs", "16s", "t", "ASVS", "sex", "an axis and a hierarchy have the same name but for letter case, `asvs` (D2.1)");
    names_case("asvs", "16s", "16S", "h", "sex", "a matrix and a tree have the same name but for letter case, `16s` (D2.1)");
    names_case("asvs", "16s", "t", "t", "sex", "a tree and a hierarchy have the same name, `t` (D2.1)");
    names_case("asvs", "Samples", "t", "h", "sex", "a matrix is called `Samples`");
    names_case("asvs", "16s", "sample", "h", "sex", "a tree is called `sample`");
    names_case("asvs", "16s", "t", "h", "age", "two fields of one owner have the same name but for letter case, `");
    names_case("asvs", "16s", "t", "h", "Age", "two fields of one owner have the same name, `Age` (D2.1)");
    names_case("16s_attached_rows", "16s", "t", "h", "sex", "an axis is called `16s_attached_rows`, which stands for the rows of the matrix `16s` (D2.1)");
    names_case("asvs", "16s", "t", "16S_Attached_Cols", "sex", "which stands for the columns of the matrix `16s` (D2.1)");
    names_case("asvs", "16s", "asvs_attached_rows", "t_attached_cols", "sex", NULL); /* no matrices */
    names_case("asvs", "16s", "_attached_rows", "16s_attached_row", "16s_attached_rows", NULL);
}

/* Every registered key with a value of every type, as one value and as a sequence, also when
 * the value is missing: the writer takes the ones that the specification lists. */
static void test_key_types(void)
{
    uint8_t owner;
    uint32_t i;
    int v, missing, scalar, memory, n = 0, n_good = 0;
    const moxi_key *k;
    for (owner = MOXI_OWNER_FILE; owner <= MOXI_OWNER_HIERARCHY; owner++)
        for (i = 0; (k = moxi_key_at(owner, i)) != NULL; i++)
            for (v = 0; v < N_VALUES; v++)
                for (missing = 0; missing < 2; missing++)
                    for (scalar = 0; scalar < 2; scalar++) {
                        const int fits = strcmp(k->type, "strings") == 0 ? v == V_STRING && !scalar : scalar &&
                                         (strcmp(k->type, "string") == 0 ? v == V_STRING : strcmp(k->type, "number") == 0 ? v >= V_INT8 && v <= V_FLOAT64
                                          : v == V_DATETIME || (v == V_DATE && strcmp(k->type, "time") == 0));
                        /* a value that every file has, or that names the default matrix, is never missing */
                        const int value = !missing || owner != MOXI_OWNER_FILE ||
                                          (strcmp(k->key, "file_written") != 0 && strcmp(k->key, "file_writer") != 0 && strcmp(k->key, "default") != 0);
                        const int hashes = strcmp(k->key, "derived_from") == 0;
                        for (memory = 0; memory < 2; memory++) {
                            membuf m;
                            moxi_file *f = NULL;
                            moxi_writer *w;
                            int rc;
                            if (memory) CHECK_OK(moxi_writer_open_dataset(NULL, &w));
                            else w = open_writer(&m, MOXI_CODEC_NONE, 0);
                            add_all_kinds(w);
                            a_text = hashes ? A_HASH : "m";
                            rc = moxi_add_attr(w, owner, owner == MOXI_OWNER_FIELD ? i : 0, k->key, strlen(k->key), add_one_value(w, v, missing), scalar);
                            a_text = "m";
                            if (hashes && fits && missing) { /* a missing one is no hash */
                                CHECK(rc == MOXI_E_ARG && strstr(moxi_writer_errmsg(w), "(D16.6)") != NULL);
                                moxi_writer_close(w);
                                if (!memory) free(m.p);
                                continue;
                            }
                            CHECK_OK(rc);
                            rc = memory ? moxi_writer_finish_dataset(w, &f) : moxi_writer_finish(w);
                            /* a dataset in memory need not say when it was written */
                            if (fits && (value || (memory && strcmp(k->key, "default") != 0 && strcmp(k->key, "file_writer") != 0))) {
                                CHECK_OK(rc);
                                if (rc == MOXI_OK && !memory) CHECK_OK(moxi_open_memory(m.p, m.n, NULL, &f));
                                if (f != NULL) CHECK_OK(moxi_validate(f));
                                n_good++;
                            } else {
                                CHECK(rc == MOXI_E_ARG || (memory && fits && rc == MOXI_OK));
                                if (!fits) CHECK(strstr(moxi_writer_errmsg(w), k->key) != NULL && strstr(moxi_writer_errmsg(w), "(D13.1)") != NULL);
                            }
                            moxi_close(f);
                            moxi_writer_close(w);
                            if (!memory) free(m.p);
                            n++;
                        }
                    }
    printf("  %d of %d values fit their key\n", n_good, n);
}

/* The same for the columns of the history, spec D14, where "strings" is a list in every row;
 * and a column of another name. */
static void test_column_types(void)
{
    uint32_t i;
    int v, missing, memory, n_good = 0;
    for (i = 0; i < 10; i++)
        for (v = 0; v < N_VALUES; v++)
            for (missing = 0; missing < 2; missing++)
                for (memory = 0; memory < 2; memory++) {
                    const moxi_key *k = moxi_key_at(MOXI_OWNER_HISTORY, i);
                    const char *const name = k != NULL ? k->key : "a tool", *const type = k != NULL ? k->type : "";
                    const int is = v > V_LIST && missing ? V_LIST : v; /* see add_one_value */
                    const int fits = k == NULL || (strcmp(type, "strings") == 0 ? is == V_LIST : strcmp(type, "string") == 0 ? is == V_STRING
                                     : strcmp(type, "number") == 0 ? is >= V_INT8 && is <= V_FLOAT64 : is == V_DATETIME);
                    membuf m;
                    moxi_file *f = NULL;
                    moxi_writer *w;
                    int rc;
                    if (memory) CHECK_OK(moxi_writer_open_dataset(NULL, &w));
                    else w = open_writer(&m, MOXI_CODEC_NONE, 0);
                    add_all_kinds(w);
                    a_text = strcmp(name, "inputs") == 0 ? A_HASH : "m";
                    CHECK_OK(moxi_add_field(w, MOXI_OWNER_HISTORY, 0, name, strlen(name), add_one_value(w, v, missing), MOXI_NONE, NULL));
                    a_text = "m";
                    rc = memory ? moxi_writer_finish_dataset(w, &f) : moxi_writer_finish(w);
                    if (fits) {
                        CHECK_OK(rc);
                        if (rc == MOXI_OK && !memory) CHECK_OK(moxi_open_memory(m.p, m.n, NULL, &f));
                        if (f != NULL) CHECK_OK(moxi_validate(f));
                        n_good++;
                    } else {
                        CHECK(rc == MOXI_E_ARG && strstr(moxi_writer_errmsg(w), name) != NULL && strstr(moxi_writer_errmsg(w), "(D14)") != NULL);
                        if (is == V_LIST_OF_INT8 && i == 5) CHECK(strstr(moxi_writer_errmsg(w), "must have the type list of string, and has the type list of int8") != NULL);
                    }
                    moxi_close(f);
                    moxi_writer_close(w);
                    if (!memory) free(m.p);
                }
    CHECK(n_good == 4 * (1 + 5 + 4 + N_VALUES) + 2 * 2 * (1 + 1 + 1 + 1));
    for (i = 0; i < 2; i++) { /* a name that is a registered one but for letter case is none */
        moxi_file *f = NULL;
        moxi_writer *w;
        CHECK_OK(moxi_writer_open_dataset(NULL, &w));
        add_all_kinds(w);
        CHECK_OK(moxi_add_field(w, i == 0 ? MOXI_OWNER_HISTORY : MOXI_OWNER_AXIS, 0, "Tool", 4, add_one_value(w, V_STRING, 0), MOXI_NONE, NULL));
        if (i == 0) CHECK(moxi_writer_finish_dataset(w, &f) == MOXI_E_ARG && strstr(moxi_writer_errmsg(w), "the history has a column `Tool`, which is the registered name `tool`") != NULL);
        else CHECK_OK(moxi_writer_finish_dataset(w, &f));
        moxi_close(f);
        moxi_writer_close(w);
    }
}

/* What lists the hashes of files has nothing else in it (spec D16.6): in `derived_from`, and in
 * the lists of the column `inputs`. Any other key and column can say what it likes. */
static void test_hashes(void)
{
    static const char UPPER[] = "0123456789ABCDEF0123456789abcdef0123456789abcdef0123456789abcdef";
    static const char LONG[] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0";
    static const struct { const char *text[3]; uint64_t n; int good; } lists[] = {
        {{A_HASH, A_HASH, A_HASH}, 3, 1}, {{NULL}, 0, 1}, {{A_HASH, "x.moxi", A_HASH}, 3, 0}, {{A_HASH, A_HASH, ""}, 3, 0},
        {{NULL, A_HASH}, 2, 0}, {{A_HASH, UPPER}, 2, 0}, {{LONG}, 1, 0}, {{LONG + 2}, 1, 0}};
    size_t i;
    int memory, column, named;
    for (i = 0; i < sizeof lists / sizeof lists[0]; i++)
        for (memory = 0; memory < 2; memory++)
            for (column = 0; column < 2; column++)
                for (named = 0; named < 2; named++) {
                    membuf m;
                    moxi_file *f = NULL;
                    moxi_writer *w;
                    const char *const name = !named ? "others" : column ? "inputs" : "derived_from";
                    uint32_t no, k;
                    int rc;
                    if (memory) CHECK_OK(moxi_writer_open_dataset(NULL, &w));
                    else w = open_writer(&m, -1, 0);
                    CHECK_OK(moxi_add_axis(w, "samples", 7, 0, add_strs(w, (const char *const[1]){"m"}, 1), NULL));
                    for (k = 0; k < 2; k++) { /* it says so at once, and goes on after a mistake */
                        const int good = lists[i].good || !named || k == 1;
                        no = add_strs(w, lists[k == 0 ? i : 0].text, k == 0 ? lists[i].n : 3);
                        if (column) {
                            const uint64_t all[2] = {0, k == 0 ? lists[i].n : 3};
                            moxi_array_spec s;
                            memset(&s, 0, sizeof s);
                            s.type = MOXI_LIST;
                            s.child_array = no;
                            s.length = 1;
                            s.data = all;
                            CHECK_OK(moxi_add_array(w, &s, &no));
                            rc = moxi_add_field(w, MOXI_OWNER_HISTORY, 0, name, strlen(name), no, MOXI_NONE, NULL);
                        } else rc = moxi_add_attr(w, MOXI_OWNER_FILE, 0, name, strlen(name), no, 0);
                        CHECK(good ? rc == MOXI_OK : rc == MOXI_E_ARG && strstr(moxi_writer_errmsg(w), name) != NULL && strstr(moxi_writer_errmsg(w), "(D16.6)") != NULL);
                        if (rc == MOXI_OK) break;
                    }
                    rc = memory ? moxi_writer_finish_dataset(w, &f) : moxi_writer_finish(w);
                    CHECK_OK(rc);
                    if (memory) CHECK_OK(moxi_validate(f));
                    moxi_close(f);
                    moxi_writer_close(w);
                    if (!memory) free(m.p);
                }
    { /* an array that comes later could say anything */
        moxi_writer *w;
        CHECK_OK(moxi_writer_open_dataset(NULL, &w));
        CHECK(moxi_add_attr(w, MOXI_OWNER_FILE, 0, "derived_from", 12, 0, 0) == MOXI_E_ARG && strstr(moxi_writer_errmsg(w), "does not exist yet") != NULL);
        CHECK(moxi_add_field(w, MOXI_OWNER_HISTORY, 0, "inputs", 6, MOXI_NONE, MOXI_NONE, NULL) == MOXI_E_ARG);
        moxi_writer_close(w);
    }
}

/* A key means nothing on an owner of another kind, and neither does one that is not
 * registered: any type will do. */
static void test_keys_of_the_user(void)
{
    static const struct { uint8_t owner; const char *key; } free_keys[] = {
        {MOXI_OWNER_FILE, "depth"}, {MOXI_OWNER_FILE, "Title"}, {MOXI_OWNER_FILE, "lab:title"}, {MOXI_OWNER_AXIS, "title"}, {MOXI_OWNER_AXIS, "default"},
        {MOXI_OWNER_FILE, "subject_key"}, {MOXI_OWNER_AXIS, "time_key"}, {MOXI_OWNER_FIELD, "computed_from"}, {MOXI_OWNER_MATRIX, "file_written"}, {MOXI_OWNER_MATRIX, "source"},
        {MOXI_OWNER_TREE, "unit"}, {MOXI_OWNER_HIERARCHY, "method"}};
    size_t i;
    int v;
    for (i = 0; i < MX_COUNT(free_keys); i++)
        for (v = 0; v < N_VALUES; v++) {
            membuf m;
            moxi_file *f = NULL;
            moxi_writer *w = open_writer(&m, MOXI_CODEC_NONE, 0);
            add_all_kinds(w);
            CHECK_OK(moxi_add_attr(w, free_keys[i].owner, 0, free_keys[i].key, strlen(free_keys[i].key), add_one_value(w, v, v % 3 == 0), v % 2));
            CHECK_OK(moxi_writer_finish(w));
            moxi_writer_close(w);
            CHECK_OK(moxi_open_memory(m.p, m.n, NULL, &f));
            CHECK_OK(moxi_validate(f));
            moxi_close(f);
            free(m.p);
        }
}

#ifndef MOXI_NO_ZSTD

/* What reading a block of 4000 zero bytes gives when it is stored as this
 * zstd frame. */
static int read_frame(const char *frame, size_t n)
{
    static const char *const one[1] = {"x"};
    membuf m;
    moxi_writer *w = open_writer(&m, MOXI_CODEC_NONE, 0);
    moxi_file *f = NULL;
    moxi_array_spec as;
    moxi_array a;
    uint32_t ids, no;
    uint8_t *rec;
    int rc;
    CHECK_OK(moxi_add_strings(w, one, NULL, 1, &ids));
    CHECK_OK(moxi_add_axis(w, "samples", 7, 0, ids, NULL));
    memset(&as, 0, sizeof as);
    as.type = MOXI_UINT8;
    as.child_array = MOXI_NONE;
    as.length = n;
    as.data = frame;
    CHECK_OK(moxi_add_array(w, &as, &no));
    CHECK_OK(moxi_writer_finish(w));
    moxi_writer_close(w);
    rec = record(&m, 3, no);
    wr64(rec + 24, 4000);
    rec = record(&m, 2, rec[8]);
    wr64(rec + 16, 4000);
    rec[28] = MOXI_CODEC_ZSTD;
    fix_directory(&m);
    CHECK_OK(moxi_open_memory(m.p, m.n, NULL, &f));
    rc = moxi_read_array(f, no, &a);
    if (rc == MOXI_OK) {
        uint32_t i, sum = 0;
        for (i = 0; i < a.length; i++) sum += ((const uint8_t *)a.data)[i];
        CHECK(a.length == 4000 && sum == 0);
        moxi_free_array(f, &a);
    }
    moxi_close(f);
    free(m.p);
    return rc;
}

/* The header of a zstd frame, against RFC 8878 and spec D5.2. */
static void test_zstd_frames(void)
{
#define MAGIC "\x28\xB5\x2F\xFD"
#define ZEROS "\x03\x7D\x00\x00" /* one block: 4000 times the byte 0 */
#define FRAME(header) read_frame(MAGIC header ZEROS, sizeof(MAGIC header ZEROS) - 1)
    /* window of 8 KiB; without a content size, and with one of each width */
    CHECK_OK(FRAME("\x00\x18"));
    CHECK_OK(FRAME("\x40\x18\xA0\x0E"));
    CHECK_OK(FRAME("\x80\x18\xA0\x0F\x00\x00"));
    CHECK_OK(FRAME("\xC0\x18\xA0\x0F\x00\x00\x00\x00\x00\x00"));
    CHECK_OK(FRAME("\x60\xA0\x0E")); /* a single segment */
    CHECK_OK(FRAME("\x03\x18\x00\x00\x00\x00")); /* dictionary 0 is none */
    CHECK_OK(FRAME("\x00\x88")); /* exactly 2^27 */
    CHECK(FRAME("\x00\x89") == MOXI_E_FORMAT); /* an eighth more */
    CHECK(FRAME("\x00\xFF") == MOXI_E_FORMAT);
    CHECK(FRAME("\xE0\x01\x00\x00\x08\x00\x00\x00\x00") == MOXI_E_FORMAT); /* 2^27 + 1, one segment */
    CHECK(FRAME("\x40\x18\xA1\x0E") == MOXI_E_FORMAT); /* 4001 */
    CHECK(FRAME("\x20\xA0") == MOXI_E_FORMAT);         /* 160 */
    CHECK(FRAME("\xC0\x18\xA0\x0F\x00\x00\x01\x00\x00\x00") == MOXI_E_FORMAT);
    CHECK(FRAME("\x01\x18\x05") == MOXI_E_FORMAT); /* dictionaries */
    CHECK(FRAME("\x02\x18\x00\x01") == MOXI_E_FORMAT);
    CHECK(FRAME("\x03\x18\x00\x00\x00\x01") == MOXI_E_FORMAT);
    CHECK(FRAME("\x08\x18") == MOXI_E_FORMAT); /* the reserved bit */
    CHECK(read_frame(MAGIC "\x00\x18" ZEROS ZEROS, 14) == MOXI_E_FORMAT); /* data after the frame */
    CHECK(read_frame(MAGIC "\x00\x18\x03\x7D\x00", 9) == MOXI_E_FORMAT); /* cut short */
    CHECK(read_frame(MAGIC "\xC3\x18\x00\x00\x00\x00\xA0\x0F\x00\x00\x00\x00\x00", 17) == MOXI_E_FORMAT);
    CHECK(read_frame(MAGIC "\x00", 5) == MOXI_E_FORMAT);
    CHECK(read_frame(MAGIC, 4) == MOXI_E_FORMAT);
    CHECK(read_frame("\x50\x2A\x4D\x18\x04\x00\x00\x00" ZEROS, 12) == MOXI_E_FORMAT); /* a skippable frame */
    CHECK(read_frame("\x27\xB5\x2F\xFD\x00\x18" ZEROS, 10) == MOXI_E_FORMAT); /* the format of zstd 0.7 */
#undef FRAME
#undef ZEROS
#undef MAGIC
}
#endif

#ifndef MOXI_NO_STDIO
/* ---- files --------------------------------------------------------------- */

/* The size of a file, or -1 when there is none. */
static long file_size(const char *path)
{
    moxi_file *f = NULL;
    moxi_info info;
    FILE *fp = fopen(path, "rb"); /* the plain names in these tests only */
    long n;
    if (fp == NULL) return -1;
    fseek(fp, 0, SEEK_END);
    n = ftell(fp);
    fclose(fp);
    if (moxi_open_path(path, NULL, &f) == MOXI_OK) {
        moxi_get_info(f, &info);
        CHECK(info.file_size == (uint64_t)n);
        moxi_close(f);
    }
    return n;
}

/* Starts a brief file at a path. With `bad`, its identifiers repeat, which
 * only moxi_validate finds. */
static moxi_writer *start_path(const char *path, int validate, int bad)
{
    const char *const ids[2] = {"a", bad ? "a" : "b"};
    moxi_writer_options o;
    moxi_writer *w = NULL;
    uint32_t a;
    moxi_writer_options_init(&o);
    o.validate = validate;
    CHECK_OK(moxi_writer_open_path(path, &o, &w));
    if (w == NULL) return NULL;
    CHECK_OK(moxi_add_strings(w, ids, NULL, 2, &a));
    CHECK_OK(moxi_add_axis(w, "samples", 7, 0, a, NULL));
    return w;
}

static void test_paths(void)
{
    /* "e-acute, CJK", in UTF-8: not in any one Windows code page */
    static const char *const name = "test_moxi-\xC3\xA9-\xE6\x97\xA5.moxi";
    static const char *const plain = "test_moxi-tmp.moxi";
    static const char old[] = "an older file";
    moxi_writer *w;
    moxi_file *f = NULL;
    FILE *fp;
    long n;
    int again;

    remove(plain);
    /* nothing has the name before the end */
    w = start_path(plain, 0, 0);
    if (w == NULL) return;
    CHECK(file_size(plain) == -1);
    CHECK_OK(moxi_writer_finish(w));
    n = file_size(plain);
    CHECK(n > 0);
    moxi_writer_close(w);
    CHECK(file_size(plain) == n);

    /* an older file is replaced by a complete one only */
    fp = fopen(plain, "wb");
    CHECK(fp != NULL && fwrite(old, 1, sizeof old, fp) == sizeof old);
    if (fp != NULL) fclose(fp);
    w = start_path(plain, 0, 0); /* abandoned */
    CHECK(file_size(plain) == (long)sizeof old);
    moxi_writer_close(w);
    CHECK(file_size(plain) == (long)sizeof old);
    w = start_path(plain, 0, 0); /* refused by finish */
    CHECK_OK(moxi_add_attr(w, MOXI_OWNER_FILE, 0, "", 0, 0, 0));
    CHECK(moxi_writer_finish(w) == MOXI_E_ARG);
    CHECK(moxi_writer_close(w) == MOXI_E_ARG);
    CHECK(file_size(plain) == (long)sizeof old);
    w = start_path(plain, 1, 1); /* refused by the validation */
    CHECK(moxi_writer_finish(w) == MOXI_E_ARG);
    CHECK(strstr(moxi_writer_errmsg(w), "the same") != NULL);
    CHECK(moxi_writer_finish(w) == MOXI_E_ARG);
    moxi_writer_close(w);
    CHECK(file_size(plain) == (long)sizeof old);
    w = start_path(plain, 1, 0);
    CHECK_OK(moxi_writer_finish(w));
    CHECK(file_size(plain) == n);
    moxi_writer_close(w);
    CHECK(remove(plain) == 0);

    /* any name, on any system, and a second time over the first file */
    for (again = 0; again < 2; again++) {
        w = start_path(name, 1, 0);
        if (w == NULL) return;
        CHECK_OK(moxi_writer_finish(w));
        moxi_writer_close(w);
        CHECK_OK(moxi_open_path(name, NULL, &f));
        if (f != NULL) CHECK_OK(moxi_validate(f));
        moxi_close(f);
        f = NULL;
    }
    remove_utf8(name);
    CHECK(moxi_open_path(name, NULL, &f) == MOXI_E_IO && f == NULL);

    {
        moxi_writer_options o;
        char err[200] = "";
        moxi_writer_options_init(&o);
        o.errbuf = err;
        o.errbuf_size = sizeof err;
        CHECK(moxi_writer_open_path("no-such-folder/x.moxi", &o, &w) == MOXI_E_IO && w == NULL);
        CHECK(strstr(err, "no-such-folder/x.moxi: ") != NULL);
    }
    CHECK(moxi_writer_open_path("no-such-folder/x.moxi", NULL, &w) == MOXI_E_IO && w == NULL);
    CHECK(moxi_writer_open_path(".", NULL, &w) == MOXI_E_IO && w == NULL);
    CHECK(moxi_writer_open_path("", NULL, &w) == MOXI_E_ARG && w == NULL);
#ifndef _WIN32
    /* not a regular file: written directly, and still there afterwards */
    w = start_path("/dev/null", 1, 0);
    CHECK_OK(moxi_writer_finish(w));
    moxi_writer_close(w);
    CHECK(file_size("/dev/null") == 0);
    CHECK(system("ln -s test_moxi-tmp.moxi test_moxi-link.moxi && : > test_moxi-tmp.moxi && chmod 600 test_moxi-tmp.moxi") == 0);
    w = start_path("test_moxi-link.moxi", 1, 0);
    CHECK(system("ls -la | grep '[.]moxi-' | grep -q '^-rw-------'") == 0); /* private from the start */
    CHECK_OK(moxi_writer_finish(w));
    moxi_writer_close(w);
    CHECK(file_size(plain) == n);
    CHECK(system("test -h test_moxi-link.moxi && ls -l test_moxi-tmp.moxi | grep -q '^-rw-------'") == 0);
    remove("test_moxi-link.moxi");
    remove(plain);
    CHECK(system("ls -a | grep -q '^[.]moxi-'") != 0); /* no temporary file is left */
#endif
}
#endif

#ifndef MOXI_NO_STDIO
/* Whether `s` ends with a whole UTF-8 character (given that it is made of them). */
static int whole_utf8(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    while (*p != 0) {
        int need = *p < 0x80 ? 1 : *p >= 0xF0 ? 4 : *p >= 0xE0 ? 3 : *p >= 0xC0 ? 2 : 0, i;
        if (need == 0) return 0;
        for (i = 1; i < need; i++) if ((p[i] & 0xC0) != 0x80) return 0;
        p += need;
    }
    return 1;
}

/* A path too long for a message is cut between two characters, not within one. */
static void test_cut_messages(void)
{
    static const char *const chars[3] = { "\xC3\xA9", "\xE2\x82\xAC", "\xF0\x9F\x98\x80" };
    char path[400], err[256], brief[24];
    moxi_open_options oo;
    moxi_file *f;
    size_t pad, c, n, size;

    for (c = 0; c < 3; c++) for (pad = 180; pad <= 200; pad++) {
        n = 0;
        memcpy(path, "no-such-folder/", 15); n = 15;
        while (n < pad) path[n++] = 'a';
        while (n < 300) { memcpy(path + n, chars[c], strlen(chars[c])); n += strlen(chars[c]); }
        path[n] = '\0';

        memset(&oo, 0, sizeof oo);
        oo.errbuf = err;
        oo.errbuf_size = sizeof err;
        f = NULL;
        CHECK(moxi_open_path(path, &oo, &f) == MOXI_E_IO && f == NULL);
        CHECK(strncmp(err, "cannot open no-such-folder/", 27) == 0 && whole_utf8(err) && strlen(err) > 200);

        /* and so is a message too long for the caller's buffer */
        memcpy(path, "\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC", 15);
        for (size = 13; size <= sizeof brief; size++) {
            memset(brief, 'x', sizeof brief);
            oo.errbuf = brief;
            oo.errbuf_size = size;
            CHECK(moxi_open_path(path, &oo, &f) == MOXI_E_IO);
            CHECK(strncmp(brief, "cannot open ", 12) == 0 && whole_utf8(brief) && strlen(brief) < size && strlen(brief) + 3 >= size);
        }
#ifndef MOXI_NO_WRITER
        {
            moxi_writer_options wo;
            moxi_writer *w = NULL;
            memset(&wo, 0, sizeof wo);
            wo.errbuf = err;
            wo.errbuf_size = sizeof err;
            memcpy(path, "no-such-folder/", 15);
            CHECK(moxi_writer_open_path(path, &wo, &w) != MOXI_OK && w == NULL);
            CHECK(strncmp(err, "cannot create no-such-folder/", 29) == 0 && whole_utf8(err));
        }
#endif
    }
}
#endif

/* ---- Newick text --------------------------------------------------------------- */

typedef struct small_text {
    char p[400];
    size_t n;
} small_text;

static int to_small_text(void *ctx, const void *p, size_t n)
{
    small_text *t = (small_text *)ctx;
    if (t->n + n >= sizeof t->p) return 1;
    memcpy(t->p + t->n, p, n);
    t->n += n;
    t->p[t->n] = '\0';
    return 0;
}

/* Reads a tree and writes it: the text that comes out, or the message. */
static const char *rewritten(const char *newick, int labels)
{
    static small_text t;
    moxi_newick_options o;
    moxi_newick tree;
    moxi_sink sink;
    memset(&o, 0, sizeof o);
    o.node_labels = labels;
    o.errbuf = t.p;
    o.errbuf_size = sizeof t.p;
    t.n = 0;
    sink.write = to_small_text;
    sink.ctx = &t;
    if (moxi_read_newick(newick, strlen(newick), &o, &tree) != MOXI_OK) return t.p;
    CHECK_OK(moxi_write_newick(&tree, &sink, t.p, sizeof t.p));
    moxi_free_newick(&tree);
    return t.p;
}

static moxi_str as_str(const char *s)
{
    moxi_str x;
    x.ptr = s;
    x.len = (uint32_t)strlen(s);
    return x;
}

static void test_newick(void)
{
    static const struct {
        const char *in, *out; /* NULL: the same */
        int labels;
    } TEXTS[] = {
        {"(a,(b,c));", NULL, 0},
        {" ( a , ( b , c ) ) ", "(a,(b,c));", 0},
        {"(a:1,b:0.1,(c:2.5e-30,d)x:3)y:4;", NULL, 0},
        {"('a b','it''s',a_b,'',\"q\");", "line 1: a tip has no name (at character 22)", 0},
        {"('a b','it''s',a_b,(\"q\",\xC3\xA9));", "('a b','it''s','a_b',('\"q\"',\xC3\xA9));", 0},
        {"[&U] (a,b);", NULL, 0},
        {"[&R] (a,b,c);", NULL, 0},
        {"[&R] (a,b);", "(a,b);", 0},
        {"((a,b)95,(c,d)0.5);", NULL, 0},
        {"((a,b)95,(c,d)101);", "((a,b)'95',(c,d)'101');", 0},
        {"((a,b)95,(c,d)101);", "((a,b)95,(c,d)[&support=101]);", MOXI_LABELS_SUPPORT},
        {"((a,b)95,(c,d)7);", "((a,b)'95',(c,d)'7');", MOXI_LABELS_NAME},
        {"((a,b)'95:x',(c,d)85.2/97);", "((a,b)'95:x',(c,d)'97:85.2/97');", 0},
        {"((a,b):1[95],(c,d)[&&NHX:B=7]:2);", "((a,b)95:1,(c,d)7:2);", 0},
        {"((a,b):1:95,(c,d)[&posterior=0.5,rate=3]:2);", "((a,b)95:1,(c,d)0.5:2);", 0},
        {"(a,b)95;", "(a,b);", 0},
        {"", "there is no tree in the text", 0},
        {"#nexus", "this is a NEXUS file; convert the tree to Newick format first", 0},
        {"a;", "line 1: a tree must begin with '(' (at character 1)", 0},
        {"(a,\n(b,c);", "line 2: a '(' is never closed with ')' (at character 6)", 0},
        {"(a,b));", "line 1: a ')' has no matching '(' (at character 6)", 0},
        {"(a:x);", "line 1: 'x' is not a branch length (at character 4)", 0},
        {"(a,b) c d;e", "line 1: text follows the tree; there must be one tree (at character 11)", 0},
        {"(a,\xFF);", "the text is not valid UTF-8, or has a zero byte", 0},
    };
    static const char three[] = "((a,'b c')x:1,(d_e:2,(f,g)y:3)z:4)r:5;";
    moxi_newick t, out, own;
    moxi_tips r;
    moxi_str ids[6];
    moxi_sink sink;
    small_text text;
    char err[200];
    size_t i;
    uint32_t parent[5] = {3, MOXI_NONE, 4, 4, MOXI_NONE};
    double support[2] = {250, 0};
    uint8_t has = 1;
    for (i = 0; i < sizeof TEXTS / sizeof TEXTS[0]; i++) {
        const char *got = rewritten(TEXTS[i].in, TEXTS[i].labels), *want = TEXTS[i].out != NULL ? TEXTS[i].out : TEXTS[i].in;
        CHECK(strcmp(got, want) == 0);
        if (strcmp(got, want) != 0) printf("     %s\n  -> %s\n", TEXTS[i].in, got);
    }
    /* a comma in place of the point, where the system has such a locale */
    if (setlocale(LC_NUMERIC, "de_DE.UTF-8") != NULL || setlocale(LC_NUMERIC, "et_EE.UTF-8") != NULL || setlocale(LC_NUMERIC, "de-DE") != NULL) {
        printf("  decimal point: %s\n", localeconv()->decimal_point);
        CHECK(strcmp(rewritten("((a:0.25,b)0.5:1e-7,c);", 0), "(c,(a:0.25,b)0.5:1e-07);") == 0);
        setlocale(LC_NUMERIC, "C");
    }

    /* the tree itself */
    CHECK_OK(moxi_read_newick(three, sizeof three - 1, NULL, &t));
    CHECK(t.n_tips == 5 && t.n_nodes == 9 && t.rooted == 1 && t.support == NULL && t.odd_number.ptr == NULL);
    CHECK(t.parent[0] == 5 && t.parent[1] == 5 && t.parent[2] == 7 && t.parent[3] == 6 && t.parent[5] == 8 && t.parent[6] == 7 && t.parent[7] == 8 && t.parent[8] == MOXI_NONE);
    CHECK(t.tip_quoted[1] == 1 && t.tip_quoted[2] == 0 && t.tip[1].len == 3 && memcmp(t.tip[1].ptr, "b c", 3) == 0);
    CHECK(t.label[1].len == 1 && t.label[1].ptr[0] == 'y' && t.length[2] == 2 && !MOXI_BIT(t.has_length, 0) && MOXI_BIT(t.has_length, 8));

    /* over an axis: only some of the entries are tips, and only some of the tips are entries */
    ids[0] = as_str("g");
    ids[1] = as_str("other");
    ids[2] = as_str("d e");
    ids[3] = as_str("a");
    CHECK(moxi_place_tips(&t, ids, 4, 0, &out, &r, err, sizeof err) == MOXI_E_ARG && strstr(err, "3 of the 5 tips are not on the axis, the first is 'b c'; the axis has names with blanks") != NULL);
    CHECK(out.memory == NULL && r.n_found == 2 && r.n_unknown == 3 && r.n_with_blanks == 1 && r.with_blanks.len == 3);
    CHECK_OK(moxi_place_tips(&t, ids, 4, MOXI_TIPS_PRUNE, &out, &r, err, sizeof err));
    CHECK(out.n_tips == 4 && out.n_nodes == 8 && out.parent[0] == 5 && out.parent[1] == MOXI_NONE && out.parent[2] == MOXI_NONE && out.parent[3] == 4);
    CHECK_OK(moxi_check_tree(out.parent, out.n_nodes, 4, err, sizeof err));
    moxi_free_newick(&out);
    CHECK_OK(moxi_place_tips(&t, ids, 4, MOXI_TIPS_PRUNE | MOXI_TIPS_UNDERSCORES_AS_BLANKS, &out, &r, NULL, 0));
    CHECK(r.n_found == 3 && out.length[2] == 2 && out.parent[2] == 6);
    sink.write = to_small_text;
    sink.ctx = &text;
    text.n = 0;
    CHECK_OK(moxi_write_newick(&out, &sink, err, sizeof err));
    CHECK(strcmp(text.p, "((a)x:1,('d e':2,(g)y:3)z:4)r:5;") == 0);
    moxi_free_newick(&out);
    CHECK(moxi_place_tips(&t, ids, 2, MOXI_TIPS_PRUNE, &out, NULL, err, sizeof err) == MOXI_OK);
    moxi_free_newick(&out);
    CHECK(moxi_place_tips(&t, ids + 1, 1, MOXI_TIPS_PRUNE, &out, NULL, err, sizeof err) == MOXI_E_ARG && strstr(err, "no tip of the tree is on the axis; the first tip is 'a'") != NULL);
    moxi_free_newick(&t);
    CHECK_OK(moxi_read_newick("(a,a);", 6, NULL, &t));
    CHECK(moxi_place_tips(&t, ids, 4, MOXI_TIPS_PRUNE, &out, &r, err, sizeof err) == MOXI_E_ARG && r.twice.len == 1 && strstr(err, "occurs twice") != NULL);
    moxi_free_newick(&t);
    moxi_free_newick(&t);

    /* a tree that the caller has */
    memset(&own, 0, sizeof own);
    own.n_tips = 3;
    own.n_nodes = 5;
    own.parent = parent;
    own.tip = ids;
    own.support = support;
    own.has_support = &has;
    text.n = 0;
    CHECK_OK(moxi_write_newick(&own, &sink, err, sizeof err));
    CHECK(strcmp(text.p, "[&U] ('d e',(g)[&support=250]);") == 0);
    own.rooted = 1;
    text.n = sizeof text.p;
    CHECK(moxi_write_newick(&own, &sink, err, sizeof err) == MOXI_E_IO);
    parent[3] = MOXI_NONE;
    CHECK(moxi_write_newick(&own, &sink, err, sizeof err) == MOXI_E_FORMAT);
    own.n_nodes = own.n_tips = 0;
    CHECK(moxi_write_newick(&own, &sink, err, sizeof err) == MOXI_E_ARG && strstr(err, "empty") != NULL);
}

int main(void)
{
    membuf m;
    printf("round trip, zstd\n");
    build(&m, -1, 0);
    printf("  %u bytes\n", (unsigned)m.n);
    verify(&m);
    printf("derive\n");
    test_derive(&m);
    printf("damage\n");
    test_damage(&m);
    free(m.p);

    printf("round trip, no codec\n");
    build(&m, MOXI_CODEC_NONE, 0);
    printf("  %u bytes\n", (unsigned)m.n);
    verify(&m);
    free(m.p);

    printf("types\n");
    test_types();
    printf("matrices\n");
    test_matrices();
    test_symmetric_sparse();
    test_implicit_missing();
    test_three_ways();
    test_any_matrix();
    test_exact();
    test_tables();
    test_close();
    printf("byte order%s\n", FLIPPED ? ", flipped" : "");
    test_byte_order();
    test_same_bytes();
    printf("identity\n");
    test_identity();
    printf("writer refusals\n");
    test_writer_refusals();
    printf("directory damage\n");
    test_directory_damage();
    test_unowned_records();
    test_many_rows();
    test_used_once();
    test_unsupported();
    printf("names\n");
    test_names();
    printf("Newick text\n");
    test_newick();
    printf("feature axes and keys\n");
    test_feature_axes();
    test_default_matrix();
    test_key_types();
    test_column_types();
    test_hashes();
    test_keys_of_the_user();
    test_default_of_invalid_file();
#ifndef MOXI_NO_ZSTD
    printf("zstd frames\n");
    test_zstd_frames();
#endif

#ifndef MOXI_NO_STDIO
    printf("files\n");
    test_paths();
    test_cut_messages();
#endif

    printf("%d checks, %d failed\n", n_checks, n_failed);
    return n_failed == 0 ? 0 : 1;
}
