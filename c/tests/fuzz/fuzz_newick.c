/*
 * fuzz_newick.c - feeds damaged text to the reader of Newick text in moxi.c.
 *
 * run_one() reads a text. When that succeeds, the tree must have the shape of one; it is given
 * the entries of an axis that has some of its tips; and it is written. What was written must be read
 * again, and be written the same. It runs under ASan and UBSan, and must neither crash, nor leak, nor
 * take memory out of proportion to the text.
 *
 *   fuzz_newick [--runs N] [--seconds S] [--seed X] FILE...
 *
 * or, with -DMOXI_LIBFUZZER and -fsanitize=fuzzer, a target of libFuzzer. Every line of a FILE is a
 * tree. The text at a crash is saved as fuzz-crash.nwk.
 *
 * SPDX-License-Identifier: MIT
 */
#include "../../moxi.h"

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

static int read_tree(const char *s, size_t n, heap *h, int labels, moxi_newick *t)
{
    moxi_newick_options o;
    char err[200] = "";
    int rc;
    memset(&o, 0, sizeof o);
    o.allocator.alloc = heap_alloc;
    o.allocator.release = heap_release;
    o.allocator.ctx = h;
    o.node_labels = labels;
    o.errbuf = err;
    o.errbuf_size = sizeof err;
    rc = moxi_read_newick(s, n, &o, t);
    if (rc != MOXI_OK && err[0] == '\0') DIE("no message");
    if (rc != MOXI_OK && t->memory != NULL) DIE("a tree after a failure");
    if (rc != MOXI_OK && rc != MOXI_E_NOMEM && rc != MOXI_E_FORMAT) DIE("an odd status");
    return rc;
}

static int write_tree(const moxi_newick *t, text *to)
{
    moxi_sink sink;
    char err[200] = "";
    int rc;
    to->n = 0;
    sink.write = put_text;
    sink.ctx = to;
    rc = moxi_write_newick(t, &sink, err, sizeof err);
    if (rc != MOXI_OK && err[0] == '\0') DIE("no message");
    return rc;
}

/* Gives the tree an axis with two of every three tips, in reverse, and an entry of its own. */
static void place(const moxi_newick *t, uint32_t c, text *work)
{
    static const moxi_str own = {"another entry", 13};
    moxi_str *ids = (moxi_str *)malloc(((size_t)t->n_tips + 1) * sizeof *ids);
    moxi_newick out;
    moxi_tips r;
    char err[200] = "";
    uint64_t i, n = 0;
    int rc;
    if (ids == NULL) DIE("malloc");
    for (i = t->n_tips; i-- > 0;)
        if ((i + c) % 3 != 0) ids[n++] = t->tip[i];
    ids[n++] = own;
    rc = moxi_place_tips(t, ids, n, (int)(c >> 2 & 3), &out, &r, err, sizeof err);
    if (rc == MOXI_OK) {
        if (out.n_tips != n || moxi_check_tree(out.parent, out.n_nodes, n, NULL, 0) != MOXI_OK) DIE("not a tree over the axis");
        if (r.n_found + r.n_unknown != t->n_tips) DIE("tips that nobody has counted");
        if (write_tree(&out, work) != MOXI_OK) DIE("a tree over an axis cannot be written");
        moxi_free_newick(&out);
    } else if ((rc != MOXI_E_ARG && rc != MOXI_E_NOMEM) || err[0] == '\0') {
        DIE("an odd status");
    }
    free(ids);
}

/* Newick text cannot hold a name such as 95:x next to no support value. */
static int has_double_name(const moxi_newick *t)
{
    uint64_t i;
    for (i = 0; t->label != NULL && i < t->n_nodes - t->n_tips; i++)
        if (t->label[i].len > 0 && memchr(t->label[i].ptr, ':', t->label[i].len) != NULL && (t->support == NULL || !MOXI_BIT(t->has_support, i) || t->support[i] < 0 || t->support[i] > 100)) return 1;
    return 0;
}

static int run_one(const char *s, size_t n)
{
    heap h;
    uint32_t c = 0;
    size_t i;
    int rc, labels;
    moxi_newick t, again;
    for (i = 0; i < n; i++) c = c * 31 + (unsigned char)s[i];
    c ^= c >> 15;
    memset(&h, 0, sizeof h);
    h.fail_at = -1;
    h.most = 200 * n + 4096;
    labels = c % 4 == 0 ? MOXI_LABELS_NAME : c % 4 == 1 ? MOXI_LABELS_SUPPORT : MOXI_LABELS_AUTO;
    rc = read_tree(s, n, &h, labels, &t);
    if (rc == MOXI_OK) {
        text one = {NULL, 0, 0}, two = {NULL, 0, 0};
        if (moxi_check_tree(t.parent, t.n_nodes, t.n_tips, NULL, 0) != MOXI_OK) DIE("not a tree");
        place(&t, c, &one);
        if (write_tree(&t, &one) != MOXI_OK) DIE("a tree that was read cannot be written");
        h.most += 200 * one.n;
        if (labels == MOXI_LABELS_AUTO && !has_double_name(&t)) { /* (names that look like support values are some only by the option) */
            if (read_tree(one.p, one.n, &h, labels, &again) != MOXI_OK || again.n_nodes != t.n_nodes || write_tree(&again, &two) != MOXI_OK || one.n != two.n ||
                memcmp(one.p, two.p, one.n) != 0 || (again.length == NULL) != (t.length == NULL) || (again.support == NULL) != (t.support == NULL) ||
                (again.label == NULL) != (t.label == NULL) || again.rooted != t.rooted) {
                fwrite(one.p, 1, one.n < 4000 ? one.n : 4000, stderr);
                fputc('\n', stderr);
                DIE("what was written is not the same tree");
            }
            moxi_free_newick(&again);
        }
        free(one.p);
        free(two.p);
        moxi_free_newick(&t);
    }
    if (h.live != 0) DIE("a leak");
    if (c % 16 < 4) { /* once more, short of memory */
        text work = {NULL, 0, 0};
        h.count = 0;
        h.fail_at = (long)(c >> 4) % 4;
        if (read_tree(s, n, &h, labels, &again) == MOXI_OK) {
            place(&again, c, &work);
            moxi_free_newick(&again);
        }
        free(work.p);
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
    FILE *fp = fopen("fuzz-crash.nwk", "wb");
    if (fp != NULL) {
        fwrite(now, 1, now_n, fp);
        fclose(fp);
        fputs("the text is in fuzz-crash.nwk\n", stderr);
    }
    signal(sig, SIG_DFL);
    raise(sig);
}

#if defined(__GNUC__) && !defined(_WIN32) && !defined(__APPLE__)
extern void __sanitizer_set_death_callback(void (*)(void)) __attribute__((weak));
static void on_death(void) { on_signal(SIGABRT); }
#define HAVE_DEATH_CALLBACK
#endif

/* Changes a text in a way that often leaves it a tree: words, pieces of itself, bytes. */
static size_t damage(char *p, size_t n)
{
    static const char *const words[] = {"(", ")", ",", ":", ";", "'", "''", "[", "]", "[&R]", "[&U] ", "95", ":0.1", "1e-3", "-", ":1:95", "[&support=950]", "[&&NHX:B=7]", "[95]",
                                        "'95:x'", "85.2/97", "57387", "nan", "1e999", "_", "a_b", " ", "\n", "\r\n", "\t", "()", "(a,b)", "((a,b)9,c)", "\xC3\xA9", "\xFF", "{", "\"", "=", "&",
                                        ",!prob=", "#NEXUS", "0x1", ".", "+", "-0"};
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

enum { MOST_SEEDS = 1000 };

int main(int argc, char **argv)
{
    char **seeds = (char **)calloc(MOST_SEEDS, sizeof *seeds);
    size_t *sizes = (size_t *)calloc(MOST_SEEDS, sizeof *sizes);
    unsigned long runs = 100000, done = 0, tally[2] = {0, 0}, secs = 0;
    time_t start = time(NULL);
    int i, n = 0, good = 0;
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
            char *line = now, *end;
            if (fp == NULL || (now_n = fread(now, 1, ROOM, fp)) == ROOM) {
                fprintf(stderr, "%s: cannot read it, or too large\n", argv[i]);
                return 2;
            }
            fclose(fp);
            for (; now_n > 0; now_n -= (size_t)(end - line), line = end) {
                end = (char *)memchr(line, '\n', now_n);
                end = end != NULL ? end + 1 : line + now_n;
                if (n == MOST_SEEDS) DIE("too many trees");
                sizes[n] = (size_t)(end - line);
                if ((seeds[n] = (char *)malloc(sizes[n] + 1)) == NULL) DIE("malloc");
                memcpy(seeds[n], line, sizes[n]);
                if (run_one(seeds[n], sizes[n]) == MOXI_OK) good++;
                n++;
            }
            printf("%s: %d trees, %d of them can be read\n", argv[i], n, good);
        }
    }
    if (n == 0) {
        fprintf(stderr, "usage: fuzz_newick [--runs N] [--seconds S] [--seed X] FILE...\n");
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
    printf("%lu damaged texts: %lu refused, %lu still trees\n", done, tally[0], tally[1]);
    for (i = 0; i < n; i++) free(seeds[i]);
    free(seeds);
    free(sizes);
    free(now);
    return 0;
}
#endif
