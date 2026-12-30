/*
 * test_threads - many threads read everything in one open file at the same time,
 * and must see what one thread sees; the same with datasets in memory, which they also
 * make and let go.
 *
 * usage: test_threads FILE...
 *
 * Meant to be run under the thread sanitizer as well: `make tsan`.
 */
#include "moxi.h"
#include "threads.h"

#include <string.h>

#define N_THREADS 8

static int n_checks = 0, n_failed = 0; /* of the main thread */

#define CHECK(cond)                                                \
    do {                                                           \
        n_checks++;                                                \
        if (!(cond)) {                                             \
            n_failed++;                                            \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                          \
    } while (0)

static uint64_t mix(uint64_t h, const void *p, uint64_t n)
{
    const uint8_t *b = (const uint8_t *)p;
    uint64_t i;
    for (i = 0; b != NULL && i < n; i++) h = (h ^ b[i]) * 0x100000001B3u;
    return (h ^ n) * 0x100000001B3u;
}

static const unsigned WIDTH[12] = {0, 0, 1, 2, 4, 8, 1, 2, 4, 8, 4, 8};

/* One thing to read, and what came out: a status and a digest. */
enum { READ_ARRAY, READ_DENSE, READ_DENSE_BY_COLUMN, READ_SPARSE, READ_SPARSE_BY_COLUMN, READ_SOME_ROWS, READ_AS_INT8, READ_NOTHING, VALIDATE, AXIS_KEYS, DEFAULT_MATRIX };

typedef struct job {
    int what;
    uint32_t no;
    int rc;
    uint64_t digest;
} job;

static int read_dense(moxi_file *f, uint32_t no, uint64_t first, uint64_t n, uint8_t type, int by_column, uint64_t *h)
{
    moxi_matrix m;
    moxi_dense d;
    uint64_t cells;
    int rc = moxi_get_matrix(f, no, &m);
    if (rc != MOXI_OK) return rc;
    if (n == MOXI_ALL) n = m.n_rows - first;
    cells = n * m.n_cols;
    if (m.n_cols != 0 && (cells / m.n_cols != n || cells > (uint64_t)1 << 24)) return MOXI_OK; /* too large to be read whole */
    memset(&d, 0, sizeof d);
    d.type = type;
    d.by_column = by_column;
    d.data = malloc((size_t)cells * 8 + 1);
    d.validity = (uint8_t *)malloc((size_t)cells / 8 + 1);
    if (d.data == NULL || d.validity == NULL) exit(2);
    rc = moxi_read_matrix_dense(f, no, first, n, &d);
    if (rc == MOXI_OK && cells > 0) *h = mix(mix(*h, d.data, cells * WIDTH[d.type]), d.validity, (cells + 7) / 8);
    free(d.data);
    free(d.validity);
    return rc;
}

static int read_sparse(moxi_file *f, uint32_t no, int by_column, uint64_t *h)
{
    moxi_sparse s;
    int rc;
    memset(&s, 0, sizeof s);
    s.by_column = by_column;
    rc = moxi_read_matrix_sparse(f, no, 0, MOXI_ALL, &s);
    if (rc != MOXI_OK) return rc;
    *h = mix(*h, s.offsets, ((by_column ? s.n_cols : s.n_rows) + 1) * 8);
    *h = mix(mix(*h, s.indices, s.n_entries * 4), s.values, s.n_entries * WIDTH[s.type]);
    moxi_free_sparse(f, &s);
    return rc;
}

static int run_job(moxi_file *f, const job *j, uint64_t *h)
{
    moxi_array a;
    moxi_matrix m;
    uint32_t no;
    int rc, k;
    *h = 0xCBF29CE484222325u;
    switch (j->what) {
    case READ_ARRAY:
        if ((rc = moxi_read_array(f, j->no, &a)) != MOXI_OK) return rc;
        *h = mix(mix(*h, a.data, a.data_size), a.extra, a.extra_size);
        *h = mix(*h, a.validity, a.validity != NULL ? (a.length + 7) / 8 : 0);
        moxi_free_array(f, &a);
        return rc;
    case READ_DENSE: return read_dense(f, j->no, 0, MOXI_ALL, 0, 0, h);
    case READ_DENSE_BY_COLUMN: return read_dense(f, j->no, 0, MOXI_ALL, MOXI_FLOAT64, 1, h);
    case READ_SPARSE: return read_sparse(f, j->no, 0, h);
    case READ_SPARSE_BY_COLUMN: return read_sparse(f, j->no, 1, h);
    case READ_SOME_ROWS:
        if ((rc = moxi_get_matrix(f, j->no, &m)) != MOXI_OK) return rc;
        return read_dense(f, j->no, m.n_rows / 3, m.n_rows / 2, 0, 0, h);
    case READ_AS_INT8: return read_dense(f, j->no, 0, MOXI_ALL, MOXI_INT8, 0, h); /* fails for most */
    case READ_NOTHING: return moxi_read_array(f, 1000000u + j->no, &a);           /* fails for all */
    case VALIDATE: return moxi_validate(f);
    case AXIS_KEYS:
        for (k = MOXI_KEY_SUBJECT, rc = MOXI_OK; k <= MOXI_KEY_SAMPLE && rc == MOXI_OK; k++) {
            rc = moxi_axis_key(f, j->no, k, &no);
            *h = mix(*h, &no, sizeof no);
        }
        return rc;
    default:
        rc = moxi_default_matrix(f, &no);
        *h = no;
        return rc;
    }
}

typedef struct work {
    moxi_file *f;
    const job *jobs;
    int n_jobs;
    int wrong[MAX_THREADS];
} work;

/* Every thread does every job, each beginning elsewhere. */
static void do_jobs(void *ctx, int no)
{
    work *w = (work *)ctx;
    int i, round;
    for (round = 0; round < 2; round++)
        for (i = 0; i < w->n_jobs; i++) {
            const job *j = &w->jobs[(i + no * w->n_jobs / N_THREADS) % w->n_jobs];
            uint64_t h;
            int rc = run_job(w->f, j, &h);
            if (rc != j->rc || (rc == MOXI_OK && h != j->digest)) w->wrong[no]++;
        }
}

static void test_file(moxi_file *f, const char *name)
{
    moxi_info info;
    work w;
    job *jobs;
    uint32_t i;
    int k, n = 0, failing = 0;
    moxi_get_info(f, &info);
    jobs = (job *)calloc((size_t)info.n_arrays + (size_t)info.n_matrices * 8 + info.n_axes + 8, sizeof *jobs);
    if (jobs == NULL) exit(2);
    for (i = 0; i < info.n_arrays; i++) jobs[n].what = READ_ARRAY, jobs[n++].no = i;
    for (i = 0; i < info.n_matrices; i++)
        for (k = READ_DENSE; k <= READ_AS_INT8; k++) jobs[n].what = k, jobs[n++].no = i;
    for (i = 0; i < 3; i++) jobs[n].what = READ_NOTHING, jobs[n++].no = i;
    for (i = 0; i < info.n_axes; i++) jobs[n].what = AXIS_KEYS, jobs[n++].no = i;
    if (info.file_size < 100000) jobs[n++].what = VALIDATE;
    jobs[n++].what = DEFAULT_MATRIX;
    for (k = 0; k < n; k++) {
        jobs[k].rc = run_job(f, &jobs[k], &jobs[k].digest);
        failing += jobs[k].rc != MOXI_OK;
    }
    CHECK(failing >= 3);
    memset(&w, 0, sizeof w);
    w.f = f;
    w.jobs = jobs;
    w.n_jobs = n;
    run_threads(N_THREADS, do_jobs, &w);
    for (k = 0; k < N_THREADS; k++) {
        if (w.wrong[k] != 0) printf("%s: thread %d: %d of %d reads differ\n", name, k, w.wrong[k], 2 * n);
        CHECK(w.wrong[k] == 0);
    }
    free(jobs);
}

/* A message is one that some call has left, and whole. */
static void fail_often(void *ctx, int no)
{
    moxi_file *f = (moxi_file *)ctx;
    moxi_array a;
    int i;
    for (i = 0; i < 20000; i++) moxi_read_array(f, 1111111111u * (uint32_t)(no % 3 + 1), &a);
}

static void test_messages(moxi_file *f)
{
    unsigned long no = 0;
    char again[64];
    run_threads(N_THREADS, fail_often, f);
    CHECK(sscanf(moxi_errmsg(f), "array %lu", &no) == 1 && no % 1111111111u == 0 && no > 0);
    sprintf(again, "array %lu does not exist", no);
    CHECK(strcmp(moxi_errmsg(f), again) == 0);
}

/* A dataset of all of a file, decoded or not. */
static moxi_file *dataset_of(moxi_file *f, int load)
{
    moxi_writer *w = NULL;
    moxi_file *g = NULL;
    moxi_change ch;
    memset(&ch, 0, sizeof ch);
    ch.load = load;
    if (moxi_writer_open_dataset(NULL, &w) != MOXI_OK || moxi_add_dataset(w, f, &ch) != MOXI_OK) return NULL;
    moxi_writer_finish_dataset(w, &g);
    moxi_writer_close(w);
    return g;
}

/* Threads derive datasets from one, share their arrays, and let go of them in any order. */
typedef struct sharing {
    moxi_file *f;
    int failed[MAX_THREADS];
} sharing;

static void share(void *ctx, int no)
{
    sharing *s = (sharing *)ctx;
    int i;
    for (i = 0; i < 50; i++) {
        moxi_file *kept = moxi_retain(s->f), *g = dataset_of(kept, (no + i) % 2), *h = NULL;
        if (g != NULL) h = dataset_of(g, i % 3 == 0);
        moxi_close(kept);
        moxi_close(g);
        if (h == NULL || moxi_validate(h) != MOXI_OK) s->failed[no]++;
        moxi_close(h);
    }
    moxi_close(s->f); /* each thread had one */
}

static uint64_t size_of(moxi_file *f)
{
    moxi_info n;
    moxi_get_info(f, &n);
    return n.file_size;
}

static void test_sharing(moxi_file *f)
{
    sharing s;
    int i;
    memset(&s, 0, sizeof s);
    s.f = f;
    for (i = 0; i < N_THREADS; i++) moxi_retain(f);
    run_threads(N_THREADS, share, &s);
    for (i = 0; i < N_THREADS; i++) CHECK(s.failed[i] == 0);
}

int main(int argc, char **argv)
{
    int i;
    for (i = 1; i < argc; i++) {
        moxi_file *f = NULL;
        FILE *fp = fopen(argv[i], "rb");
        uint8_t *bytes;
        long size;
        int load;
        CHECK(moxi_open_path(argv[i], NULL, &f) == MOXI_OK);
        if (f == NULL || fp == NULL) return 1;
        test_file(f, argv[i]);
        if (i == 1) test_messages(f);
        if (size_of(f) < 20000) test_sharing(f);
        for (load = 0; load < 2; load++) {
            moxi_file *g = dataset_of(f, load);
            CHECK(g != NULL);
            if (g == NULL) continue;
            test_file(g, argv[i]);
            if (size_of(f) < 20000) test_sharing(g);
            moxi_close(g);
        }
        moxi_close(f);

        /* the same from memory */
        f = NULL;
        fseek(fp, 0, SEEK_END);
        size = ftell(fp);
        rewind(fp);
        bytes = (uint8_t *)malloc((size_t)size);
        if (bytes == NULL || fread(bytes, 1, (size_t)size, fp) != (size_t)size) return 1;
        fclose(fp);
        CHECK(moxi_open_memory(bytes, (size_t)size, NULL, &f) == MOXI_OK);
        if (f != NULL) test_file(f, argv[i]);
        moxi_close(f);
        free(bytes);
    }
    printf("%d files, %d threads: %d checks, %d failed\n", argc - 1, N_THREADS, n_checks, n_failed);
    return n_failed == 0 ? 0 : 1;
}
