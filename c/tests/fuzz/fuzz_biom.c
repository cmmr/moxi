/*
 * fuzz_biom.c - feeds damaged text to the reader of BIOM tables (moxi_biom.c).
 *
 * run_one() reads a text into a dataset. When that succeeds, the dataset is validated and
 * written in both forms of BIOM; what was written as JSON must be read again, with the same
 * cells. It runs under ASan and UBSan, and must neither crash, nor leak, nor take memory out of
 * proportion to the text.
 *
 *   fuzz_biom [--runs N] [--seconds S] [--seed X] FILE...
 *
 * or, with -DMOXI_LIBFUZZER and -fsanitize=fuzzer, a target of libFuzzer. The text at a crash
 * is saved as fuzz-crash.biom.
 *
 * SPDX-License-Identifier: MIT
 */
#include "../../moxi_biom.h"

#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DIE(what)                                                 \
    do {                                                          \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, what); \
        abort();                                                  \
    } while (0)

typedef struct heap {
    long live, count, fail_at;
    size_t most;
} heap;

static void *heap_alloc(void *ctx, size_t n)
{
    heap *h = (heap *)ctx;
    void *p;
    if (n > h->most) DIE("an allocation is out of proportion to the text");
    if (h->count++ == h->fail_at) return NULL;
    p = malloc(n);
    if (p != NULL) {
        h->live++;
        memset(p, 0xA5, n < 4096 ? n : 4096);
    }
    return p;
}

static void heap_release(void *ctx, void *p)
{
    ((heap *)ctx)->live--;
    free(p);
}

typedef struct text {
    char *p;
    size_t n, cap;
} text;

static int put_text(void *ctx, const void *p, size_t n)
{
    text *t = (text *)ctx;
    if (t->n + n > t->cap) {
        t->cap = (t->n + n) * 2;
        t->p = (char *)realloc(t->p, t->cap);
        if (t->p == NULL) DIE("realloc");
    }
    memcpy(t->p + t->n, p, n);
    t->n += n;
    return 0;
}

static moxi_file *read_text(const char *s, size_t n, heap *h, uint32_t way, int *rc)
{
    static const char *const ranks[4] = {NULL, NULL, "a,b,c,d,e,f,g", ""}, *const names[4] = {NULL, NULL, "", "length"};
    moxi_biom_options o;
    moxi_writer_options wo;
    moxi_writer *w = NULL;
    moxi_file *f = NULL;
    char err[200] = "";
    memset(&o, 0, sizeof o);
    o.allocator.alloc = heap_alloc;
    o.allocator.release = heap_release;
    o.allocator.ctx = h;
    o.errbuf = err;
    o.errbuf_size = sizeof err;
    o.ranks = ranks[way & 3];
    o.taxonomy = names[way >> 2 & 3];
    o.store = (way >> 4 & 3) == 0 ? MOXI_INTEGER : 0;
    moxi_writer_options_init(&wo);
    wo.allocator = o.allocator;
    wo.validate = 1;
    *rc = moxi_writer_open_dataset(&wo, &w);
    if (*rc != MOXI_OK) return NULL;
    *rc = moxi_read_biom(s, n, &o, w);
    if (*rc != MOXI_OK && err[0] == '\0') DIE("no message");
    if (*rc == MOXI_OK) *rc = moxi_writer_finish_dataset(w, &f);
    if (*rc != MOXI_OK && *rc != MOXI_E_NOMEM && *rc != MOXI_E_ARG && *rc != MOXI_E_FORMAT && *rc != MOXI_E_UNSUPPORTED && *rc != MOXI_E_RANGE && *rc != MOXI_E_LIMIT)
        DIE("an odd status");
    moxi_writer_close(w);
    return f;
}

/* All cells, a missing one as a NaN of its own kind. */
static double *cells_of(moxi_file *f, uint64_t *n)
{
    static const double none = 1e300;
    moxi_matrix m;
    moxi_dense d;
    if (moxi_get_matrix(f, 0, &m) != MOXI_OK) DIE("no matrix");
    *n = m.n_rows * m.n_cols;
    if (*n > 1u << 20) return NULL;
    memset(&d, 0, sizeof d);
    d.type = MOXI_FLOAT64;
    d.data = calloc((size_t)*n + 1, sizeof(double));
    d.missing = &none;
    if (d.data == NULL) DIE("calloc");
    if (moxi_read_matrix_dense(f, 0, 0, MOXI_ALL, &d) != MOXI_OK) { /* perhaps there is a cell of 1e300 */
        free(d.data);
        return NULL;
    }
    return (double *)d.data;
}

static int run_one(const char *s, size_t n)
{
    heap h;
    uint32_t c = 0;
    size_t i;
    int rc, form;
    moxi_file *f;
    for (i = 0; i < n; i++) c = c * 31 + (unsigned char)s[i];
    c ^= c >> 15;
    memset(&h, 0, sizeof h);
    h.fail_at = -1;
    h.most = 64 * n + ((size_t)1 << 26);
    f = read_text(s, n, &h, c, &rc);
    if (f != NULL) {
        for (form = MOXI_BIOM_TABLE; form <= MOXI_BIOM_JSON; form++) {
            moxi_biom_options o;
            moxi_sink sink;
            text t = {NULL, 0, 0};
            int wrote;
            memset(&o, 0, sizeof o);
            o.allocator.alloc = heap_alloc;
            o.allocator.release = heap_release;
            o.allocator.ctx = &h;
            o.form = form;
            o.plain_taxa = (int)(c >> 8 & 1);
            sink.write = put_text;
            sink.ctx = &t;
            wrote = moxi_write_biom(f, 0, &o, &sink);
            if (wrote != MOXI_OK && wrote != MOXI_E_ARG) DIE("a table that was read cannot be written");
            if (wrote == MOXI_OK && form == MOXI_BIOM_JSON) {
                uint64_t n1 = 0, n2 = 0;
                double *x, *y;
                moxi_file *g;
                h.most += 64 * t.n;
                g = read_text(t.p, t.n, &h, 0x10, &wrote);
                if (g == NULL && wrote != MOXI_E_LIMIT) {
                    fwrite(t.p, 1, t.n < 4000 ? t.n : 4000, stderr);
                    DIE("what was written cannot be read");
                }
                if (g != NULL) {
                    x = cells_of(f, &n1);
                    y = cells_of(g, &n2);
                    if (n1 != n2 || (x != NULL && y != NULL && memcmp(x, y, (size_t)n1 * sizeof *x) != 0)) DIE("the cells have changed");
                    free(x);
                    free(y);
                    moxi_close(g);
                }
            }
            free(t.p);
        }
        moxi_close(f);
    }
    if (h.live != 0) DIE("a leak");
    if (c % 16 == 0) { /* once more, short of memory */
        int again;
        h.count = 0;
        h.fail_at = (long)(c >> 4) % 100;
        moxi_close(read_text(s, n, &h, c, &again));
        if (h.live != 0) DIE("a leak");
    }
    return rc;
}

#ifdef MOXI_LIBFUZZER

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    run_one((const char *)data, size);
    return 0;
}

#else

#define ROOM ((size_t)1 << 20)

static uint64_t rng_state = 1;
static uint32_t rnd(uint32_t n)
{
    uint64_t z = (rng_state += 0x9E3779B97F4A7C15u);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9u;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBu;
    return n == 0 ? 0 : (uint32_t)((z ^ (z >> 31)) % n);
}

static char *now;
static size_t now_n;

static void on_signal(int sig)
{
    FILE *fp = fopen("fuzz-crash.biom", "wb");
    if (fp != NULL) {
        fwrite(now, 1, now_n, fp);
        fclose(fp);
        fputs("the text is in fuzz-crash.biom\n", stderr);
    }
    signal(sig, SIG_DFL);
    raise(sig);
}

#if defined(__GNUC__) && !defined(_WIN32) && !defined(__APPLE__)
extern void __sanitizer_set_death_callback(void (*)(void)) __attribute__((weak));
static void on_death(void) { on_signal(SIGABRT); }
#define HAVE_DEATH_CALLBACK
#endif

/* Changes a text in a way that often leaves it a table: words, pieces of itself, bytes. */
static size_t damage(char *p, size_t n)
{
    static const char *const words[] = {"null", "NaN", "0", "-1", "1e999", "1.5", "true", "\"\"", "[]", "{}", "[", "]", "{", "}", ",", ":", "\t", "\n", "\r", ";", "\"", "\\",
                                        "\\u0000", "\\ud83d\\ude00", "\\ud800", "k__", "D_1__", "taxonomy", "\"id\": \"x\"", "\"metadata\": null", "99999999999999999999",
                                        "\"taxonomy\": [\"a\", \"b\"]", "[0,0,1]", "\"int\"", "\"float\"", "\"dense\"", "\"sparse\"", "0.1", "-0", "\xC3\xA9", "\xFF", "#", " "};
    const size_t at = rnd((uint32_t)n + 1);
    size_t m, from;
    const char *w;
    switch (rnd(6)) {
    case 0: /* a word in between */
    case 1: /* or in place of something */
        w = words[rnd(sizeof words / sizeof words[0])];
        m = strlen(w);
        if (n + m > ROOM) return n;
        if (rnd(2)) {
            memmove(p + at + m, p + at, n - at);
            n += m;
        } else if (at + m > n) {
            n = at + m;
        }
        memcpy(p + at, w, m);
        return n;
    case 2: /* out */
        m = 1 + rnd(rnd(4) == 0 ? 200 : 6);
        if (at + m >= n) return at;
        memmove(p + at, p + at + m, n - at - m);
        return n - m;
    case 3: /* one stretch once more, somewhere */
        from = rnd((uint32_t)n + 1);
        m = 1 + rnd(60);
        if (from + m > n || n + m > ROOM) return n;
        {
            char piece[64];
            memcpy(piece, p + from, m);
            memmove(p + at + m, p + at, n - at);
            memcpy(p + at, piece, m);
        }
        return n + m;
    case 4:
        if (at < n) p[at] = (char)rnd(256);
        return n;
    default:
        if (at < n && p[at] >= '0' && p[at] <= '9') p[at] = (char)('0' + rnd(10));
        return n;
    }
}

int main(int argc, char **argv)
{
    char **seeds = (char **)calloc((size_t)argc, sizeof *seeds);
    size_t *sizes = (size_t *)calloc((size_t)argc, sizeof *sizes);
    unsigned long runs = 100000, done = 0, tally[2] = {0, 0}, secs = 0;
    time_t start = time(NULL);
    int i, n = 0;
    now = (char *)malloc(ROOM);
    if (seeds == NULL || sizes == NULL || now == NULL) DIE("malloc");
    signal(SIGSEGV, on_signal);
    signal(SIGABRT, on_signal);
#ifdef HAVE_DEATH_CALLBACK
    if (__sanitizer_set_death_callback) __sanitizer_set_death_callback(on_death);
#endif
    for (i = 1; i < argc; i++) {
        if (i + 1 < argc && strcmp(argv[i], "--runs") == 0) runs = strtoul(argv[++i], NULL, 10);
        else if (i + 1 < argc && strcmp(argv[i], "--seconds") == 0) secs = strtoul(argv[++i], NULL, 10), runs = ULONG_MAX;
        else if (i + 1 < argc && strcmp(argv[i], "--seed") == 0) rng_state = strtoul(argv[++i], NULL, 10);
        else {
            FILE *fp = fopen(argv[i], "rb");
            if (fp == NULL || (now_n = fread(now, 1, ROOM, fp)) == ROOM) {
                fprintf(stderr, "%s: cannot read it, or too large\n", argv[i]);
                return 2;
            }
            fclose(fp);
            printf("%s: %s\n", argv[i], moxi_strerror(run_one(now, now_n)));
            if ((seeds[n] = (char *)malloc(now_n + 1)) == NULL) DIE("malloc");
            memcpy(seeds[n], now, now_n);
            sizes[n++] = now_n;
        }
    }
    if (n == 0) {
        fprintf(stderr, "usage: fuzz_biom [--runs N] [--seconds S] [--seed X] FILE...\n");
        return 2;
    }
    for (; done < runs; done++) {
        const uint32_t k = rnd((uint32_t)n);
        uint32_t times;
        if (secs > 0 && done % 256 == 0 && (unsigned long)(time(NULL) - start) >= secs) break;
        memcpy(now, seeds[k], sizes[k]);
        now_n = sizes[k];
        for (times = 1 + rnd(4); times > 0; times--) now_n = damage(now, now_n);
        tally[run_one(now, now_n) == MOXI_OK]++;
    }
    printf("%lu damaged texts: %lu refused, %lu still tables\n", done, tally[0], tally[1]);
    for (i = 0; i < n; i++) free(seeds[i]);
    free(seeds);
    free(sizes);
    free(now);
    return 0;
}
#endif
