/*
 * moxi_biom.c - BIOM tables to and from moxi. See moxi_biom.h.
 *
 * SPDX-License-Identifier: MIT
 */
#include "moxi_biom.h"

#include <inttypes.h>
#include <locale.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ======================================================================== */
/*  Basics                                                                   */
/* ======================================================================== */

#define BM_NOWHERE UINT64_MAX
#define BM_MAX_DEPTH 200     /* of JSON values in one another */
#define BM_MAX_COLUMNS 10000 /* of metadata */

/* Bytes of the texts that functions write into what their caller has, with the final 0. */
#define BM_NUMBER 40 /* a number */
#define BM_DATE 64   /* a day */
#define BM_TIME 128  /* a day and a time */

/* What a call has for itself. Small things and things of a known size come from the pool,
 * which is freed as a whole at the end. */
typedef struct bm_pool {
    struct bm_pool *next;
    size_t used, size; /* bytes after this head */
} bm_pool;

typedef struct bm {
    moxi_allocator al;
    bm_pool *pool;
    int rc; /* the first failure */
    char *errbuf;
    size_t errbuf_size;
    const char *begin; /* the text, for the places that messages name */
} bm;

#define BM_HEAD ((sizeof(bm_pool) + 15) & ~(size_t)15)

static int bm_fail(bm *b, int rc, const char *fmt, ...)
{
    va_list ap;
    if (b->rc != MOXI_OK) return b->rc;
    b->rc = rc;
    if (b->errbuf != NULL && b->errbuf_size > 0) {
        size_t n;
        va_start(ap, fmt);
        vsnprintf(b->errbuf, b->errbuf_size, fmt, ap);
        va_end(ap);
        /* a message that was cut must not end within a character */
        n = strlen(b->errbuf);
        if (n + 1 == b->errbuf_size) {
            while (n > 0 && ((unsigned char)b->errbuf[n - 1] & 0xC0) == 0x80) n--;
            if (n > 0 && (unsigned char)b->errbuf[n - 1] >= 0xC0) n--;
            b->errbuf[n] = '\0';
        }
    }
    return rc;
}

static int bm_nomem(bm *b) { return bm_fail(b, MOXI_E_NOMEM, "out of memory"); }

static void *bm_raw(const moxi_allocator *al, size_t n) { return al->alloc != NULL ? al->alloc(al->ctx, n) : malloc(n); }
static void bm_raw_free(const moxi_allocator *al, void *p)
{
    if (p == NULL) return;
    if (al->release != NULL) al->release(al->ctx, p);
    else free(p);
}

/* Zeroed memory from the pool; NULL when there is none, which is then the failure of
 * the call. */
static void *bm_new(bm *b, uint64_t n, size_t size)
{
    bm_pool *p = b->pool;
    size_t bytes;
    uint8_t *at;
    if (n > (SIZE_MAX / 2 - 64) / size) {
        bm_nomem(b);
        return NULL;
    }
    bytes = ((size_t)n * size + 15) & ~(size_t)15;
    if (bytes == 0) bytes = 16;
    if (p == NULL || p->size - p->used < bytes) {
        const size_t room = bytes > 1u << 16 ? bytes : (size_t)1 << 16;
        p = (bm_pool *)bm_raw(&b->al, BM_HEAD + room);
        if (p == NULL) {
            bm_nomem(b);
            return NULL;
        }
        p->used = 0;
        p->size = room;
        if (b->pool != NULL && bytes > 1u << 16) { /* leave the one with room in front */
            p->next = b->pool->next;
            b->pool->next = p;
        } else {
            p->next = b->pool;
            b->pool = p;
        }
    }
    at = (uint8_t *)p + BM_HEAD + p->used;
    p->used += bytes;
    memset(at, 0, bytes);
    return at;
}

/* Frees what has come from the pool, but not what was there before, which is `kept`. */
static void bm_free_pool(bm *b, bm_pool *kept)
{
    bm_pool *p = b->pool, *next;
    for (; p != NULL; p = next) {
        next = p->next;
        bm_raw_free(&b->al, p);
    }
    b->pool = kept;
}

/* Room for one more element in an array of the pool. */
static int bm_grow(bm *b, void *pp, uint64_t n, uint64_t *cap, size_t size)
{
    void **p = (void **)pp, *q;
    if (n < *cap) return 1;
    q = bm_new(b, *cap < 8 ? 8 : *cap * 2, size);
    if (q == NULL) return 0;
    if (n > 0) memcpy(q, *p, (size_t)n * size);
    *p = q;
    *cap = *cap < 8 ? 8 : *cap * 2;
    return 1;
}

static void bm_begin(bm *b, const moxi_allocator *al, char *errbuf, size_t errbuf_size)
{
    memset(b, 0, sizeof *b);
    if (al != NULL) b->al = *al;
    b->errbuf = errbuf;
    b->errbuf_size = errbuf_size;
    if (errbuf != NULL && errbuf_size > 0) errbuf[0] = '\0';
}

static int bm_end(bm *b)
{
    bm_free_pool(b, NULL);
    return b->rc;
}

static moxi_str bm_str(const char *p, size_t n)
{
    moxi_str s;
    s.ptr = p;
    s.len = (uint32_t)n;
    return s;
}

static int bm_is(moxi_str s, const char *text) { return s.len == strlen(text) && memcmp(s.ptr, text, s.len) == 0; }

/* In any case, for ASCII letters. */
static int bm_is_nocase(const char *s, size_t n, const char *text)
{
    size_t i;
    if (n != strlen(text)) return 0;
    for (i = 0; i < n; i++) {
        const char c = s[i] >= 'A' && s[i] <= 'Z' ? (char)(s[i] + 32) : s[i], d = text[i] >= 'A' && text[i] <= 'Z' ? (char)(text[i] + 32) : text[i];
        if (c != d) return 0;
    }
    return 1;
}

/* For messages: at most 60 bytes of a text, without half a character at the end. */
static int bm_cut(moxi_str s)
{
    uint32_t n = s.len;
    if (n <= 60) return (int)n;
    for (n = 60; n > 0 && ((unsigned char)s.ptr[n] & 0xC0) == 0x80;) n--;
    return (int)n;
}
#define BM_S(s) bm_cut(s), (s).ptr != NULL ? (s).ptr : ""

/* ---- numbers as text ------------------------------------------------------- */

typedef struct bm_number {
    int whole; /* a literal without a point or an exponent, whose value is i */
    int missing;
    int64_t i;
    double d;
} bm_number;

static int bm_digit(char c) { return c >= '0' && c <= '9'; }

/* The slow and exact way, by the C library, which wants the decimal point of the locale. */
static double bm_strtod(bm *b, const char *p, size_t n)
{
    char brief[64], *s = brief, *dot;
    const struct lconv *lc = localeconv();
    if (n + 1 > sizeof brief && (s = (char *)bm_new(b, n + 1, 1)) == NULL) return 0;
    memcpy(s, p, n);
    s[n] = '\0';
    dot = strchr(s, '.');
    if (dot != NULL && lc != NULL && lc->decimal_point != NULL && lc->decimal_point[0] != '\0' && lc->decimal_point[1] == '\0') *dot = lc->decimal_point[0];
    return strtod(s, NULL);
}

/* Reads all of p[0 .. n-1] as a number, or as a word for a missing one or an infinity.
 * Returns 0 when it is neither, and -1 when it is an integer of more than 64 bits. */
static int bm_read_number(bm *b, const char *p, size_t n, bm_number *out)
{
    static const double ten[23] = {1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,  1e8,  1e9,  1e10, 1e11,
                                   1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
    const int neg = n > 0 && p[0] == '-';
    size_t i = n > 0 && (p[0] == '-' || p[0] == '+');
    uint64_t m = 0;
    int digits = 0, exact = 1, whole = 1;
    long e = 0, e2 = 0;
    out->whole = out->missing = 0;
    out->i = 0;
    out->d = 0;
    if (n == 0 || bm_is_nocase(p, n, "na") || bm_is_nocase(p, n, "nan") || bm_is_nocase(p, n, "null")) {
        out->missing = 1;
        return 1;
    }
    if (bm_is_nocase(p + i, n - i, "infinity") || bm_is_nocase(p + i, n - i, "inf")) {
        out->d = neg ? -HUGE_VAL : HUGE_VAL;
        return 1;
    }
    for (; i < n && bm_digit(p[i]); i++, digits++) {
        if (m > (UINT64_MAX - 9) / 10) exact = 0;
        else m = m * 10 + (uint64_t)(p[i] - '0');
    }
    if (i < n && p[i] == '.') {
        whole = 0;
        for (i++; i < n && bm_digit(p[i]); i++, digits++) {
            if (m > (UINT64_MAX - 9) / 10) exact = 0;
            else m = m * 10 + (uint64_t)(p[i] - '0'), e--;
        }
    }
    if (digits == 0) return 0;
    if (i < n && (p[i] == 'e' || p[i] == 'E')) {
        int down;
        whole = 0;
        i++;
        down = i < n && p[i] == '-';
        if (i < n && (p[i] == '-' || p[i] == '+')) i++;
        if (i == n) return 0;
        for (; i < n && bm_digit(p[i]); i++)
            if (e2 < 100000) e2 = e2 * 10 + (p[i] - '0');
        e += down ? -e2 : e2;
    }
    if (i != n) return 0;
    if (whole && !(neg && m == 0)) { /* -0 is a floating-point number */
        if (!exact || m > (uint64_t)INT64_MAX) return -1;
        out->whole = 1;
        out->i = neg ? -(int64_t)m : (int64_t)m;
        out->d = (double)out->i;
        return 1;
    }
    if (exact && m <= (uint64_t)1 << 53 && e >= -22 && e <= 22) out->d = e < 0 ? (double)m / ten[-e] : (double)m * ten[e]; /* rounded once */
    else {
        out->d = bm_strtod(b, p, n);
        return 1;
    }
    if (neg) out->d = -out->d;
    return 1;
}

/* The shortest text that gives the same number again. `point` makes a whole number look like
 * a floating-point one. */
static void bm_write_double(char out[BM_NUMBER], double v, int single, int point)
{
    int prec;
    char *p;
    if (v != v) {
        strcpy(out, "NaN");
        return;
    }
    if (v - v != 0.0) { /* larger than any double */
        strcpy(out, v > 0 ? "1e999" : "-1e999");
        return;
    }
    if (v == floor(v) && fabs(v) < 1e15) {
        snprintf(out, BM_NUMBER, "%.0f", v);
        if (v == 0.0 && 1.0 / v < 0) strcpy(out, "-0.0");
        else if (point) strcat(out, ".0");
        return;
    }
    for (prec = single ? 6 : 15; prec < 17; prec++) {
        snprintf(out, BM_NUMBER, "%.*g", prec, v);
        if (single ? (float)strtod(out, NULL) == (float)v : strtod(out, NULL) == v) break;
    }
    if (prec == 17) snprintf(out, BM_NUMBER, "%.17g", v);
    for (p = out; *p != '\0'; p++) /* the decimal point of another locale */
        if (!bm_digit(*p) && *p != '-' && *p != '+' && *p != 'e') *p = '.';
}

/* ======================================================================== */
/*  Lineages                                                                 */
/* ======================================================================== */

/* In order of rank. */
static const struct {
    const char *letters, *name;
} BM_RANKS[] = {{"d", "Domain"}, {"k", "Kingdom"}, {"p", "Phylum"}, {"c", "Class"}, {"o", "Order"},
                {"f", "Family"}, {"g", "Genus"}, {"s", "Species"}, {"sh", "Species hypothesis"}, {"t", "Strain"}};
enum { BM_N_RANKS = sizeof BM_RANKS / sizeof BM_RANKS[0] };

int moxi_is_lineage_name(const char *name, size_t n)
{
    static const char *const names[] = {"taxonomy", "taxon", "lineage", "consensuslineage", "consensus lineage", "consensus_lineage", "classification"};
    size_t i;
    for (i = 0; name != NULL && i < sizeof names / sizeof names[0]; i++)
        if (bm_is_nocase(name, n, names[i])) return 1;
    return 0;
}

const char *moxi_rank_letters(const char *name, size_t n)
{
    int i;
    for (i = 0; name != NULL && i < BM_N_RANKS; i++)
        if (strlen(BM_RANKS[i].name) == n && memcmp(name, BM_RANKS[i].name, n) == 0) return BM_RANKS[i].letters;
    return NULL;
}

static moxi_str bm_trim(moxi_str s)
{
    while (s.len > 0 && (s.ptr[0] == ' ' || s.ptr[0] == '\t')) s.ptr++, s.len--;
    while (s.len > 0 && (s.ptr[s.len - 1] == ' ' || s.ptr[s.len - 1] == '\t')) s.len--;
    return s;
}

/* The rank of the prefix that s begins with, or -1. *skip receives the length of the prefix,
 * which is also set for D_<number>__. */
static int bm_rank_prefix(moxi_str s, uint32_t *skip)
{
    uint32_t n;
    int i;
    *skip = 0;
    for (i = 0; i < BM_N_RANKS; i++) {
        n = (uint32_t)strlen(BM_RANKS[i].letters);
        if (s.len >= n + 2 && memcmp(s.ptr, BM_RANKS[i].letters, n) == 0 && s.ptr[n] == '_' && s.ptr[n + 1] == '_') {
            *skip = n + 2;
            return i;
        }
    }
    if (s.len > 2 && s.ptr[0] == 'D' && s.ptr[1] == '_') {
        for (n = 2; n < s.len && bm_digit(s.ptr[n]); n++) {}
        if (n > 2 && s.len >= n + 2 && s.ptr[n] == '_' && s.ptr[n + 1] == '_') *skip = n + 2;
    }
    return -1;
}

static int bm_is_placeholder(moxi_str s)
{
    static const char *const words[] = {"", "na", "unclassified", "unassigned", "unidentified", "unknown", "ambiguous_taxa"};
    size_t i;
    for (i = 0; i < sizeof words / sizeof words[0]; i++)
        if (bm_is_nocase(s.ptr, s.len, words[i])) return 1;
    return 0;
}

moxi_str moxi_clean_taxon(moxi_str s)
{
    const moxi_str none = {NULL, 0};
    uint32_t skip;
    if (s.ptr == NULL) return none;
    s = bm_trim(s);
    bm_rank_prefix(s, &skip);
    s.ptr += skip;
    s.len -= skip;
    s = bm_trim(s);
    return bm_is_placeholder(s) ? none : s;
}

/* Cuts the next name off a list. Returns 0 after the last one. */
static int bm_next_name(moxi_str *rest, char separator, moxi_str *name)
{
    const char *end;
    if (rest->ptr == NULL) return 0;
    end = rest->len > 0 ? (const char *)memchr(rest->ptr, separator, rest->len) : NULL;
    name->ptr = rest->ptr;
    name->len = end != NULL ? (uint32_t)(end - rest->ptr) : rest->len;
    if (end == NULL) rest->ptr = NULL;
    else {
        rest->len -= name->len + 1;
        rest->ptr = end + 1;
    }
    *name = bm_trim(*name);
    return 1;
}

static int bm_lineages(bm *b, const moxi_str *text, uint64_t n, const char *ranks, moxi_lineages *out)
{
    int by_prefix = ranks == NULL, seen[BM_N_RANKS], at_rank[256] /* per position: the rank of its prefix, -1 none yet, -2 mixed */, r, unique;
    uint32_t level_of[BM_N_RANKS], depth = 0, l, skip, cells;
    uint64_t i;
    moxi_str rest, s;
    memset(seen, 0, sizeof seen);
    memset(level_of, 0, sizeof level_of);
    for (l = 0; l < 256; l++) at_rank[l] = -1;
    for (i = 0; i < n; i++) {
        int last = -1;
        rest = text[i];
        for (l = 0; bm_next_name(&rest, ';', &s); l++) {
            if (l > 255 && s.len == 0) continue;
            if (l > 254 && s.len > 0) return bm_fail(b, MOXI_E_LIMIT, "a lineage has more than 255 levels; is it a list of names separated by semicolons?");
            r = bm_rank_prefix(s, &skip);
            if (s.len > 0 && l + 1 > depth) depth = l + 1;
            if (r >= 0) {
                if (r <= last) by_prefix = 0;
                last = r;
                seen[r] = 1;
                at_rank[l] = at_rank[l] == -1 || at_rank[l] == r ? r : -2;
            } else if (skip > 0 || !bm_is_placeholder(s)) {
                by_prefix = 0;
            }
        }
    }
    out->n = n;
    out->names = (moxi_str *)bm_new(b, 256, sizeof *out->names);
    if (out->names == NULL) return b->rc;
    if (ranks != NULL) {
        rest = bm_str(ranks, strlen(ranks));
        while (bm_next_name(&rest, ',', &s)) {
            if (s.len == 0) return bm_fail(b, MOXI_E_ARG, "the names of the levels hold an empty one");
            if (out->n_levels == 255) return bm_fail(b, MOXI_E_LIMIT, "more than 255 names of levels");
            out->names[out->n_levels++] = s;
        }
        if (depth > out->n_levels)
            return bm_fail(b, MOXI_E_ARG, "there are names for %lu levels, but the lineages have up to %lu", (unsigned long)out->n_levels, (unsigned long)depth);
    } else if (by_prefix) {
        for (r = 0; r < BM_N_RANKS; r++) {
            level_of[r] = out->n_levels;
            if (seen[r]) out->names[out->n_levels++] = bm_str(BM_RANKS[r].name, strlen(BM_RANKS[r].name));
        }
    } else {
        memset(seen, 0, sizeof seen);
        for (l = 0, unique = 1; l < depth && unique; l++) {
            unique = at_rank[l] >= 0 && !seen[at_rank[l]];
            if (unique) seen[at_rank[l]] = 1;
        }
        out->n_levels = depth;
        for (l = 0; l < depth; l++) {
            const char *name;
            if (unique) name = BM_RANKS[at_rank[l]].name;
            else if (depth == 7) name = BM_RANKS[l + 1].name;
            else {
                const size_t size = 16;
                char *own = (char *)bm_new(b, size, 1);
                if (own == NULL) return b->rc;
                snprintf(own, size, "Rank%u", (unsigned)l + 1);
                name = own;
            }
            out->names[l] = bm_str(name, strlen(name));
        }
    }
    cells = out->n_levels;
    if (cells > 0 && n > UINT64_MAX / cells) return bm_nomem(b);
    out->values = (moxi_str *)bm_new(b, n * cells, sizeof *out->values);
    if (out->values == NULL) return b->rc;
    for (i = 0; i < n; i++) {
        rest = text[i];
        for (l = 0; bm_next_name(&rest, ';', &s); l++) {
            r = bm_rank_prefix(s, &skip);
            s = moxi_clean_taxon(s);
            if (s.ptr == NULL) continue;
            out->values[(by_prefix ? level_of[r] : l) * n + i] = s;
        }
    }
    return MOXI_OK;
}

int moxi_split_lineages(const moxi_allocator *al, const moxi_str *text, uint64_t n, const char *ranks, moxi_lineages *out, char *errbuf, size_t errbuf_size)
{
    bm b;
    if (out == NULL || (text == NULL && n > 0)) return MOXI_E_ARG;
    memset(out, 0, sizeof *out);
    bm_begin(&b, al, errbuf, errbuf_size);
    if (bm_lineages(&b, text, n, ranks, out) != MOXI_OK) {
        memset(out, 0, sizeof *out);
        return bm_end(&b);
    }
    out->own_[0] = b.pool; /* names and values are in it */
    return MOXI_OK;
}

void moxi_free_lineages(const moxi_allocator *al, moxi_lineages *l)
{
    bm b;
    if (l == NULL) return;
    bm_begin(&b, al, NULL, 0);
    b.pool = (bm_pool *)l->own_[0];
    bm_end(&b);
    memset(l, 0, sizeof *l);
}

/* The types of BIOM tables that say what the features are. */
static const struct {
    const char *type, *feature_type;
} BM_TYPES[] = {{"Pathway table", "pathway"}, {"Ortholog table", "gene_family"}, {"Gene table", "gene"},
                {"Metabolite table", "metabolite"}, {"Taxon table", "taxon"}};
enum { BM_N_BIOM_TYPES = sizeof BM_TYPES / sizeof BM_TYPES[0] };

/* ======================================================================== */
/*  Reading                                                                  */
/* ======================================================================== */

/* A cell that is not zero. */
typedef struct bm_cell {
    union {
        int64_t i;
        double d;
    } v;
    uint32_t feature, sample;
    uint8_t kind;
} bm_cell;
enum { BM_WHOLE, BM_REAL, BM_MISSING };

/* A column of metadata as it is in JSON: where the value of each entry is. */
typedef struct bm_column {
    moxi_str name;
    uint32_t *entry;
    const char **at;
    uint64_t n, cap, cap_at;
} bm_column;

/* One side of the table. */
typedef struct bm_side {
    moxi_str *id;
    uint64_t n, cap;
    bm_column *col;
    uint64_t n_col, cap_col;
} bm_side;

typedef struct bm_table {
    bm_side side[2]; /* rows, which are features, and columns, which are samples */
    bm_cell *cell;
    uint64_t n_cells, cap_cells;
    int real;        /* the numbers are floating-point numbers */
    moxi_str *lineage; /* of each feature; NULL: there are none */
    int64_t lineage_col; /* the column of metadata that they come from, or -1 */
    moxi_str id, comment, type;
} bm_table;

static int bm_add_cell(bm *b, bm_table *t, uint64_t feature, uint64_t sample, const bm_number *x)
{
    bm_cell *c;
    if (!x->missing && (x->whole ? x->i == 0 : x->d == 0.0)) return MOXI_OK;
    if (!bm_grow(b, &t->cell, t->n_cells, &t->cap_cells, sizeof *t->cell)) return b->rc;
    c = &t->cell[t->n_cells++];
    c->feature = (uint32_t)feature;
    c->sample = (uint32_t)sample;
    c->kind = x->missing ? BM_MISSING : x->whole ? BM_WHOLE : BM_REAL;
    if (x->whole) c->v.i = x->i;
    else c->v.d = x->missing ? 0 : x->d;
    return MOXI_OK;
}

static int bm_add_id(bm *b, bm_side *s, moxi_str id)
{
    if (s->n >= MOXI_NONE - 1) return bm_fail(b, MOXI_E_LIMIT, "the table has too many rows or columns");
    if (!bm_grow(b, &s->id, s->n, &s->cap, sizeof *s->id)) return b->rc;
    s->id[s->n++] = id;
    return MOXI_OK;
}

/* ---- the classic table ------------------------------------------------------- */

typedef struct bm_lines {
    const char *p, *end;
    unsigned long no; /* of the current line, from 1 */
} bm_lines;

/* The next line without its end, which is LF, CR LF or CR. */
static int bm_next_line(bm_lines *l, moxi_str *line)
{
    const char *q = l->p;
    if (l->p >= l->end) return 0;
    while (q < l->end && *q != '\n' && *q != '\r') q++;
    if ((uint64_t)(q - l->p) >= UINT32_MAX) return -1;
    *line = bm_str(l->p, (size_t)(q - l->p));
    l->no++;
    if (q < l->end) q += *q == '\r' && q + 1 < l->end && q[1] == '\n' ? 2 : 1;
    l->p = q;
    return 1;
}

static int bm_blank(moxi_str line) { return bm_trim(line).len == 0; }

static int bm_read_table(bm *b, const char *p, const char *end, const moxi_biom_options *o, bm_table *t)
{
    bm_lines l;
    moxi_str line, rest, cell;
    uint64_t j, n_cols, cap_lineage = 0;
    int got, with_taxonomy = 0, header = 0;
    l.p = p;
    l.end = end;
    l.no = 0;
    while (!header && (got = bm_next_line(&l, &line)) != 0) {
        if (got < 0) return bm_fail(b, MOXI_E_LIMIT, "line %lu is longer than 4 GiB", l.no + 1);
        if (bm_blank(line)) continue;
        header = memchr(line.ptr, '\t', line.len) != NULL;
        if (!header && line.ptr[0] != '#') return bm_fail(b, MOXI_E_FORMAT, "line %lu: this is not a BIOM table; its header has no tab", l.no);
    }
    if (!header) return bm_fail(b, MOXI_E_FORMAT, "the text has no header, such as a line that begins with `#OTU ID`");
    rest = line;
    while (rest.len > 0 && (rest.ptr[rest.len - 1] == '\t' || rest.ptr[rest.len - 1] == ' ')) rest.len--; /* empty columns at the end */
    bm_next_name(&rest, '\t', &cell); /* the name of the column of identifiers */
    while (bm_next_name(&rest, '\t', &cell)) {
        if (cell.len == 0) return bm_fail(b, MOXI_E_FORMAT, "line %lu: a column has no name", l.no);
        if (rest.ptr == NULL && (o->taxonomy == NULL ? moxi_is_lineage_name(cell.ptr, cell.len) : bm_is(cell, o->taxonomy))) with_taxonomy = 1;
        else if (bm_add_id(b, &t->side[1], cell) != MOXI_OK) return b->rc;
    }
    n_cols = t->side[1].n;
    while ((got = bm_next_line(&l, &line)) != 0) {
        const uint64_t row = t->side[0].n;
        if (got < 0) return bm_fail(b, MOXI_E_LIMIT, "line %lu is longer than 4 GiB", l.no + 1);
        if (bm_blank(line)) continue;
        rest = line;
        bm_next_name(&rest, '\t', &cell);
        if (cell.len == 0) return bm_fail(b, MOXI_E_FORMAT, "line %lu: the row has no identifier", l.no);
        if (bm_add_id(b, &t->side[0], cell) != MOXI_OK) return b->rc;
        for (j = 0; j < n_cols; j++) {
            bm_number x;
            if (!bm_next_name(&rest, '\t', &cell))
                return bm_fail(b, MOXI_E_FORMAT, "line %lu: the row has %" PRIu64 " cells, but the header has %" PRIu64, l.no, (uint64_t)j + 1,
                               (uint64_t)n_cols + 1 + (unsigned)with_taxonomy);
            if (cell.len == 1 && cell.ptr[0] == '0') continue;
            got = bm_read_number(b, cell.ptr, cell.len, &x);
            if (got == 0) return bm_fail(b, MOXI_E_FORMAT, "line %lu: '%.*s' is not a number (column '%.*s')", l.no, BM_S(cell), BM_S(t->side[1].id[j]));
            if (got < 0) return bm_fail(b, MOXI_E_RANGE, "line %lu: %.*s is too large an integer (column '%.*s')", l.no, BM_S(cell), BM_S(t->side[1].id[j]));
            if (!x.whole && !x.missing) t->real = 1;
            if (bm_add_cell(b, t, row, j, &x) != MOXI_OK) return b->rc;
        }
        if (with_taxonomy) {
            if (!bm_grow(b, &t->lineage, row, &cap_lineage, sizeof *t->lineage)) return b->rc;
            if (!bm_next_name(&rest, '\t', &cell)) cell = bm_str(NULL, 0);
            if (cell.len > 2 && cell.ptr[0] == '[' && (cell.ptr[1] == '\'' || (cell.ptr[1] == 'u' && cell.ptr[2] == '\'')))
                return bm_fail(b, MOXI_E_FORMAT, "line %lu: the lineage is a Python list; use `biom convert --tsv-metadata-formatter sc_separated`", l.no);
            t->lineage[row] = cell;
        }
        while (rest.ptr != NULL && bm_next_name(&rest, '\t', &cell))
            if (cell.len > 0) return bm_fail(b, MOXI_E_FORMAT, "line %lu: the row has more cells than the header", l.no);
    }
    return MOXI_OK;
}

/* ---- JSON --------------------------------------------------------------------- */

static const char *bm_space(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    return p;
}

static const char *bm_bad_json(bm *b, const char *p, const char *what)
{
    bm_fail(b, MOXI_E_FORMAT, "not valid JSON at byte %" PRIu64 ": %s", (uint64_t)(p - b->begin), what);
    return NULL;
}

/* The end of a string whose first quote is at p. */
static const char *bm_skip_string(bm *b, const char *p, const char *end)
{
    const char *from = p;
    for (p++; p < end && *p != '"'; p++) {
        if ((unsigned char)*p < 0x20) return bm_bad_json(b, p, "a control character in a string");
        if (*p != '\\') continue;
        if (++p == end) break;
        if (*p == 'u') {
            int k;
            for (k = 0; k < 4; k++)
                if (++p == end || !(bm_digit(*p) || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F'))) return bm_bad_json(b, p, "a bad \\u escape");
        } else if (strchr("\"\\/bfnrt", *p) == NULL || *p == '\0') {
            return bm_bad_json(b, p, "a bad escape");
        }
    }
    if (p >= end) return bm_bad_json(b, from, "a string that does not end");
    if ((uint64_t)(p - from) >= UINT32_MAX) return bm_bad_json(b, from, "a string of more than 4 GiB");
    return p + 1;
}

/* The end of a word or number at p. */
static const char *bm_skip_word(const char *p, const char *end)
{
    while (p < end && (bm_digit(*p) || (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '-' || *p == '+' || *p == '.')) p++;
    return p;
}

/* The end of the value at p, which is checked: this is the only place that looks at JSON of
 * unknown form, and all that reads it later relies on it. */
static const char *bm_skip(bm *b, const char *p, const char *end)
{
    uint8_t open[BM_MAX_DEPTH]; /* 1: an object */
    int depth = 0;
    for (;;) {
        const char *q;
        p = bm_space(p, end);
        if (p >= end) return bm_bad_json(b, p, "the text ends too early");
        if (*p == '{' || *p == '[') {
            const int object = *p == '{';
            if (depth == BM_MAX_DEPTH) return bm_bad_json(b, p, "too many values in one another");
            open[depth++] = (uint8_t)object;
            q = bm_space(p + 1, end);
            if (q < end && *q == (object ? '}' : ']')) {
                p = q;
                goto closed;
            }
            p = q;
            if (object) goto key;
            continue;
        }
        if (*p == '"') {
            p = bm_skip_string(b, p, end);
            if (p == NULL) return NULL;
        } else {
            bm_number x;
            q = bm_skip_word(p, end);
            if (q == p) return bm_bad_json(b, p, "a value was expected");
            if (!(q - p == 4 && memcmp(p, "true", 4) == 0) && !(q - p == 5 && memcmp(p, "false", 5) == 0) && bm_read_number(b, p, (size_t)(q - p), &x) == 0)
                return bm_bad_json(b, p, "a value was expected");
            if (b->rc != MOXI_OK) return NULL;
            p = q;
        }
    next:
        if (depth == 0) return p;
        p = bm_space(p, end);
        if (p >= end) return bm_bad_json(b, p, "the text ends too early");
        if (*p == ',') {
            p = bm_space(p + 1, end);
            if (!open[depth - 1]) continue;
        } else if (*p == (open[depth - 1] ? '}' : ']')) {
        closed:
            depth--;
            p++;
            goto next;
        } else {
            return bm_bad_json(b, p, "a comma or the end of a list or an object was expected");
        }
    key:
        if (p >= end || *p != '"') return bm_bad_json(b, p, "a name in quotes was expected");
        if ((p = bm_skip_string(b, p, end)) == NULL) return NULL;
        p = bm_space(p, end);
        if (p >= end || *p != ':') return bm_bad_json(b, p, "a colon was expected");
        p++;
    }
}

/* Steps through the values of a list or an object that bm_skip has checked. */
typedef struct bm_iter {
    const char *p, *end; /* end: that of the whole text */
    const char *value;
    moxi_str key; /* with its quotes, as it is written */
    int first, object;
} bm_iter;

static void bm_iterate(bm_iter *i, const char *p, const char *end)
{
    i->object = *p == '{';
    i->p = p + 1;
    i->end = end;
    i->first = 1;
}

static int bm_step(bm *b, bm_iter *i)
{
    const char *p = bm_space(i->p, i->end);
    if (*p == ']' || *p == '}') return 0;
    if (!i->first) p = bm_space(p + 1, i->end); /* a comma */
    i->first = 0;
    if (i->object) {
        const char *q = bm_skip_string(b, p, i->end);
        i->key = bm_str(p, (size_t)(q - p));
        p = bm_space(bm_space(q, i->end) + 1, i->end);
    }
    i->value = p;
    i->p = bm_skip(b, p, i->end);
    return i->p != NULL;
}

static unsigned bm_hex(const char *p)
{
    unsigned v = 0;
    int k;
    for (k = 0; k < 4; k++) v = v * 16 + (unsigned)(bm_digit(p[k]) ? p[k] - '0' : (p[k] | 32) - 'a' + 10);
    return v;
}

/* The text of a string at p. Without escapes, it stays where it is. */
static int bm_text(bm *b, const char *p, const char *end, moxi_str *out)
{
    const char *q = bm_skip_string(b, p, end);
    char *to;
    size_t n;
    if (q == NULL) return b->rc;
    n = (size_t)(q - p) - 2;
    p++;
    q--;
    *out = bm_str(p, n);
    if (n == 0 || memchr(p, '\\', n) == NULL) return MOXI_OK;
    to = (char *)bm_new(b, n, 1); /* no escape is shorter than what it stands for */
    if (to == NULL) return b->rc;
    out->ptr = to;
    while (p < q) {
        unsigned c;
        if (*p != '\\') {
            *to++ = *p++;
            continue;
        }
        p += 2;
        switch (p[-1]) {
        case 'b': *to++ = '\b'; continue;
        case 'f': *to++ = '\f'; continue;
        case 'n': *to++ = '\n'; continue;
        case 'r': *to++ = '\r'; continue;
        case 't': *to++ = '\t'; continue;
        case 'u': break;
        default: *to++ = p[-1]; continue;
        }
        c = bm_hex(p);
        p += 4;
        if (c >= 0xD800 && c < 0xDC00 && q - p >= 6 && p[0] == '\\' && p[1] == 'u') {
            const unsigned low = bm_hex(p + 2);
            if (low >= 0xDC00 && low < 0xE000) {
                c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
                p += 6;
            }
        }
        if (c == 0) return bm_fail(b, MOXI_E_FORMAT, "a text holds a zero byte (at byte %" PRIu64 ")", (uint64_t)(p - b->begin));
        if (c >= 0xD800 && c < 0xE000) return bm_fail(b, MOXI_E_FORMAT, "a \\u escape is half a character (at byte %" PRIu64 ")", (uint64_t)(p - b->begin));
        if (c < 0x80) *to++ = (char)c;
        else if (c < 0x800) *to++ = (char)(0xC0 | c >> 6), *to++ = (char)(0x80 | (c & 63));
        else if (c < 0x10000) *to++ = (char)(0xE0 | c >> 12), *to++ = (char)(0x80 | (c >> 6 & 63)), *to++ = (char)(0x80 | (c & 63));
        else *to++ = (char)(0xF0 | c >> 18), *to++ = (char)(0x80 | (c >> 12 & 63)), *to++ = (char)(0x80 | (c >> 6 & 63)), *to++ = (char)(0x80 | (c & 63));
    }
    out->len = (uint32_t)(to - out->ptr);
    return MOXI_OK;
}

static int bm_is_null(const char *p, const char *end) { return end - p >= 4 && memcmp(p, "null", 4) == 0; }

/* Metadata of one row or column: each value goes to the column of its name. */
static int bm_read_metadata(bm *b, const char *p, const char *end, bm_side *s, uint32_t entry)
{
    bm_iter i;
    uint64_t next = 0, k;
    if (bm_is_null(p, end)) return MOXI_OK;
    if (*p != '{') return bm_fail(b, MOXI_E_FORMAT, "the metadata at byte %" PRIu64 " is not an object", (uint64_t)(p - b->begin));
    bm_iterate(&i, p, end);
    while (bm_step(b, &i)) {
        bm_column *c;
        moxi_str name;
        if (bm_text(b, i.key.ptr, end, &name) != MOXI_OK) return b->rc;
        /* most entries have the same names in the same order */
        for (k = 0; k < s->n_col; k++, next++) {
            if (next >= s->n_col) next = 0;
            if (s->col[next].name.len == name.len && memcmp(s->col[next].name.ptr, name.ptr, name.len) == 0) break;
        }
        if (k == s->n_col) {
            if (name.len == 0) return bm_fail(b, MOXI_E_FORMAT, "the metadata at byte %" PRIu64 " has a value without a name", (uint64_t)(p - b->begin));
            if (s->n_col == BM_MAX_COLUMNS) return bm_fail(b, MOXI_E_LIMIT, "more than %d columns of metadata", BM_MAX_COLUMNS);
            if (!bm_grow(b, &s->col, s->n_col, &s->cap_col, sizeof *s->col)) return b->rc;
            next = s->n_col++;
            memset(&s->col[next], 0, sizeof s->col[next]);
            s->col[next].name = name;
        }
        c = &s->col[next++];
        if (bm_is_null(i.value, end)) continue;
        if (c->n > 0 && c->entry[c->n - 1] == entry)
            return bm_fail(b, MOXI_E_FORMAT, "the metadata at byte %" PRIu64 " has '%.*s' twice", (uint64_t)(p - b->begin), BM_S(name));
        if (!bm_grow(b, &c->entry, c->n, &c->cap, sizeof *c->entry) || !bm_grow(b, &c->at, c->n, &c->cap_at, sizeof *c->at)) return b->rc;
        c->entry[c->n] = entry;
        c->at[c->n++] = i.value;
    }
    return b->rc;
}

/* `rows` or `columns`: a list of objects with an id and metadata. */
static int bm_read_side(bm *b, const char *p, const char *end, const char *what, bm_side *s)
{
    bm_iter all, one;
    if (p == NULL || *p != '[') return bm_fail(b, MOXI_E_FORMAT, "the BIOM table has no list of `%s`", what);
    bm_iterate(&all, p, end);
    while (bm_step(b, &all)) {
        moxi_str key, id = {NULL, 0};
        const char *metadata = NULL;
        if (*all.value != '{') return bm_fail(b, MOXI_E_FORMAT, "one of the `%s` is not an object (at byte %" PRIu64 ")", what, (uint64_t)(all.value - b->begin));
        bm_iterate(&one, all.value, end);
        while (bm_step(b, &one)) {
            if (bm_text(b, one.key.ptr, end, &key) != MOXI_OK) return b->rc;
            if (bm_is(key, "id")) {
                if (*one.value == '"') {
                    if (bm_text(b, one.value, end, &id) != MOXI_OK) return b->rc;
                } else if (bm_digit(*one.value) || *one.value == '-') { /* some writers leave the quotes out */
                    id = bm_str(one.value, (size_t)(bm_skip_word(one.value, end) - one.value));
                }
            } else if (bm_is(key, "metadata")) {
                metadata = one.value;
            }
        }
        if (b->rc != MOXI_OK) return b->rc;
        if (id.len == 0) return bm_fail(b, MOXI_E_FORMAT, "one of the `%s` has no id (at byte %" PRIu64 ")", what, (uint64_t)(all.value - b->begin));
        if (bm_add_id(b, s, id) != MOXI_OK) return b->rc;
        if (metadata != NULL && bm_read_metadata(b, metadata, end, s, (uint32_t)s->n - 1) != MOXI_OK) return b->rc;
    }
    return b->rc;
}

static int bm_json_number(bm *b, const char *p, const char *end, bm_number *x)
{
    const int got = *p == '"' || *p == '[' || *p == '{' ? 0 : bm_read_number(b, p, (size_t)(bm_skip_word(p, end) - p), x);
    if (got > 0) return b->rc;
    return bm_fail(b, got == 0 ? MOXI_E_FORMAT : MOXI_E_RANGE, got == 0 ? "the value at byte %" PRIu64 " of `data` is not a number" : "the integer at byte %" PRIu64 " is too large",
                   (uint64_t)(p - b->begin));
}

static int bm_read_data(bm *b, const char *p, const char *end, int dense, bm_table *t)
{
    bm_iter all, one;
    uint64_t row = 0;
    if (p == NULL || *p != '[') return bm_fail(b, MOXI_E_FORMAT, "the BIOM table has no list called `data`");
    bm_iterate(&all, p, end);
    for (; bm_step(b, &all); row++) {
        bm_number x[3];
        uint64_t k = 0;
        const unsigned long long at = (uint64_t)(all.value - b->begin);
        if (*all.value != '[') return bm_fail(b, MOXI_E_FORMAT, "`data` has something other than lists (at byte %" PRIu64 ")", at);
        if (dense && row >= t->side[0].n) return bm_fail(b, MOXI_E_FORMAT, "`data` has more rows than there are `rows`");
        bm_iterate(&one, all.value, end);
        for (; bm_step(b, &one); k++) {
            if (k >= (dense ? t->side[1].n : 3)) return bm_fail(b, MOXI_E_FORMAT, dense ? "the row at byte %" PRIu64 " of `data` has more cells than there are `columns`" : "the cell at byte %" PRIu64 " of `data` is not a row, a column and a value", at);
            if (bm_json_number(b, one.value, end, &x[dense ? 0 : k]) != MOXI_OK) return b->rc;
            if (dense && bm_add_cell(b, t, row, k, &x[0]) != MOXI_OK) return b->rc;
        }
        if (b->rc != MOXI_OK) return b->rc;
        if (dense) {
            if (k != t->side[1].n) return bm_fail(b, MOXI_E_FORMAT, "the row at byte %" PRIu64 " of `data` has fewer cells than there are `columns`", at);
            continue;
        }
        if (k != 3 || !x[0].whole || !x[1].whole || x[0].i < 0 || x[1].i < 0 || (uint64_t)x[0].i >= t->side[0].n || (uint64_t)x[1].i >= t->side[1].n)
            return bm_fail(b, MOXI_E_FORMAT, "the cell at byte %" PRIu64 " of `data` is not a row, a column and a value of this table", at);
        if (bm_add_cell(b, t, (uint64_t)x[0].i, (uint64_t)x[1].i, &x[2]) != MOXI_OK) return b->rc;
    }
    if (b->rc == MOXI_OK && dense && row != t->side[0].n) return bm_fail(b, MOXI_E_FORMAT, "`data` has fewer rows than there are `rows`");
    return b->rc;
}

/* A lineage in metadata is a text, or a list of names. */
static int bm_lineage(bm *b, const char *p, const char *end, moxi_str *out)
{
    bm_iter i;
    uint64_t n = 0;
    char *to;
    *out = bm_str(NULL, 0);
    if (*p == '"') return bm_text(b, p, end, out);
    if (*p != '[') return bm_fail(b, MOXI_E_FORMAT, "the lineage at byte %" PRIu64 " is neither a text nor a list of names", (uint64_t)(p - b->begin));
    for (bm_iterate(&i, p, end); bm_step(b, &i);) {
        if (*i.value != '"' && !bm_is_null(i.value, end))
            return bm_fail(b, MOXI_E_FORMAT, "the lineage at byte %" PRIu64 " is neither a text nor a list of names", (uint64_t)(p - b->begin));
        n += (uint64_t)(i.p - i.value) + 1;
    }
    if (b->rc != MOXI_OK || (to = (char *)bm_new(b, n + 1, 1)) == NULL) return b->rc;
    if (n >= UINT32_MAX) return bm_fail(b, MOXI_E_LIMIT, "a lineage is longer than 4 GiB");
    out->ptr = to;
    for (bm_iterate(&i, p, end); bm_step(b, &i);) {
        moxi_str name = {NULL, 0};
        if (to != out->ptr) *to++ = ';';
        if (*i.value == '"' && bm_text(b, i.value, end, &name) != MOXI_OK) return b->rc;
        if (name.len > 0) memcpy(to, name.ptr, name.len);
        to += name.len;
        if (name.len == 0 && to == out->ptr) *to++ = ' '; /* the first name is empty; keep its place */
    }
    out->len = (uint32_t)(to - out->ptr);
    return b->rc;
}

/* Is every value a text or a list of names? A column that is called `taxon` and has numbers, for
 * example, is metadata like any other. */
static int bm_has_lineages(bm *b, const bm_column *x, const char *end)
{
    uint64_t r;
    bm_iter i;
    for (r = 0; r < x->n; r++) {
        if (*x->at[r] == '"') continue;
        if (*x->at[r] != '[') return 0;
        for (bm_iterate(&i, x->at[r], end); bm_step(b, &i);)
            if (*i.value != '"' && !bm_is_null(i.value, end)) return 0;
    }
    return b->rc == MOXI_OK;
}

static int bm_read_json(bm *b, const char *p, const char *end, const moxi_biom_options *o, bm_table *t)
{
    static const char *const names[] = {"rows", "columns", "data", "shape", "matrix_type", "matrix_element_type", "id", "comment", "type"};
    enum { ROWS, COLUMNS, DATA, SHAPE, MATRIX_TYPE, ELEMENT_TYPE, ID, COMMENT, TYPE, N_NAMES };
    const char *at[N_NAMES] = {NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL}, *q;
    moxi_str key, word = {"", 0};
    bm_iter i;
    int k, dense;
    uint64_t c, r;
    if ((q = bm_skip(b, p, end)) == NULL) return b->rc;
    if (bm_space(q, end) != end) return bm_bad_json(b, bm_space(q, end), "something follows the table"), b->rc;
    bm_iterate(&i, p, end);
    while (bm_step(b, &i)) {
        if (bm_text(b, i.key.ptr, end, &key) != MOXI_OK) return b->rc;
        for (k = 0; k < N_NAMES && !bm_is(key, names[k]); k++) {}
        if (k == N_NAMES) continue;
        if (at[k] != NULL) return bm_fail(b, MOXI_E_FORMAT, "the BIOM table has `%s` twice", names[k]);
        at[k] = i.value;
    }
    if (b->rc != MOXI_OK) return b->rc;
    if (bm_read_side(b, at[ROWS], end, "rows", &t->side[0]) != MOXI_OK || bm_read_side(b, at[COLUMNS], end, "columns", &t->side[1]) != MOXI_OK) return b->rc;
    if (at[SHAPE] != NULL) {
        bm_number x;
        k = 0;
        if (*at[SHAPE] != '[') return bm_fail(b, MOXI_E_FORMAT, "`shape` is not a list");
        for (bm_iterate(&i, at[SHAPE], end); bm_step(b, &i); k++) {
            if (bm_json_number(b, i.value, end, &x) != MOXI_OK) return b->rc;
            if (k > 1 || !x.whole || x.i < 0 || (uint64_t)x.i != t->side[k].n) return bm_fail(b, MOXI_E_FORMAT, "`shape` does not match the numbers of `rows` and `columns`");
        }
        if (b->rc != MOXI_OK) return b->rc;
        if (k != 2) return bm_fail(b, MOXI_E_FORMAT, "`shape` does not have two numbers");
    }
    if (at[MATRIX_TYPE] != NULL && *at[MATRIX_TYPE] == '"' && bm_text(b, at[MATRIX_TYPE], end, &word) != MOXI_OK) return b->rc;
    dense = bm_is(word, "dense");
    if (!dense && !bm_is(word, "sparse")) return bm_fail(b, MOXI_E_FORMAT, "`matrix_type` is neither \"sparse\" nor \"dense\"");
    word = bm_str("", 0);
    if (at[ELEMENT_TYPE] != NULL && *at[ELEMENT_TYPE] == '"' && bm_text(b, at[ELEMENT_TYPE], end, &word) != MOXI_OK) return b->rc;
    if (bm_is(word, "unicode") || bm_is(word, "str")) return bm_fail(b, MOXI_E_UNSUPPORTED, "a table of text is not supported");
    if (!bm_is(word, "int") && !bm_is(word, "float")) return bm_fail(b, MOXI_E_FORMAT, "`matrix_element_type` is not \"int\", \"float\" or \"unicode\"");
    t->real = bm_is(word, "float");
    if (bm_read_data(b, at[DATA], end, dense, t) != MOXI_OK) return b->rc;
    for (r = 0; r < t->n_cells && !t->real; r++)
        if (t->cell[r].kind == BM_REAL) return bm_fail(b, MOXI_E_FORMAT, "`matrix_element_type` is \"int\", but a value of `data` is no integer");
    if (at[ID] != NULL && *at[ID] == '"' && bm_text(b, at[ID], end, &t->id) != MOXI_OK) return b->rc;
    if (at[COMMENT] != NULL && *at[COMMENT] == '"' && bm_text(b, at[COMMENT], end, &t->comment) != MOXI_OK) return b->rc;
    if (at[TYPE] != NULL && *at[TYPE] == '"' && bm_text(b, at[TYPE], end, &t->type) != MOXI_OK) return b->rc;

    for (c = 0; c < t->side[0].n_col; c++) {
        const bm_column *x = &t->side[0].col[c];
        const int is_usual = bm_is_nocase(x->name.ptr, x->name.len, "taxonomy");
        if (o->taxonomy != NULL) {
            if (x->name.len > 0 && bm_is(x->name, o->taxonomy)) t->lineage_col = (int64_t)c;
        } else if ((t->lineage_col < 0 || is_usual) && moxi_is_lineage_name(x->name.ptr, x->name.len) && bm_has_lineages(b, x, end)) {
            t->lineage_col = (int64_t)c;
            if (is_usual) break;
        }
    }
    if (b->rc != MOXI_OK) return b->rc;
    if (t->lineage_col >= 0) {
        const bm_column *x = &t->side[0].col[t->lineage_col];
        if ((t->lineage = (moxi_str *)bm_new(b, t->side[0].n, sizeof *t->lineage)) == NULL) return b->rc;
        for (r = 0; r < x->n; r++)
            if (bm_lineage(b, x->at[r], end, &t->lineage[x->entry[r]]) != MOXI_OK) return b->rc;
    }
    return b->rc;
}

/* ---- into the writer ------------------------------------------------------------ */

/* A failure of the writer, with its message. */
static int bm_w(bm *b, moxi_writer *w, int rc)
{
    if (rc != MOXI_OK) bm_fail(b, rc, "%s", moxi_writer_errmsg(w));
    return b->rc;
}

/* Adds texts; ptr NULL is a missing one. */
static int bm_add_strings(bm *b, moxi_writer *w, const moxi_str *s, uint64_t n, uint32_t *no)
{
    const char **p = (const char **)bm_new(b, n, sizeof *p);
    uint64_t *len = (uint64_t *)bm_new(b, n, sizeof *len), i;
    if (p == NULL || len == NULL) return b->rc;
    for (i = 0; i < n; i++) p[i] = s[i].ptr, len[i] = s[i].len;
    return bm_w(b, w, moxi_add_strings(w, p, len, n, no));
}

static int bm_add_text_attr(bm *b, moxi_writer *w, uint8_t kind, uint32_t owner, const char *key, moxi_str text)
{
    uint32_t a;
    if (bm_add_strings(b, w, &text, 1, &a) != MOXI_OK) return b->rc;
    return bm_w(b, w, moxi_add_attr(w, kind, owner, key, strlen(key), a, 1));
}

enum { BM_J_STRING = 1, BM_J_WHOLE = 2, BM_J_REAL = 4, BM_J_BOOL = 8, BM_J_LIST = 16, BM_J_OTHER = 32 };

/* What a JSON value is; 0 for a missing one. */
static int bm_json_kind(bm *b, const char *p, const char *end)
{
    bm_number x;
    int got;
    if (*p == '"') return BM_J_STRING;
    if (*p == '[') return BM_J_LIST;
    if (*p == '{') return BM_J_OTHER;
    if (*p == 't' || *p == 'f') return BM_J_BOOL;
    got = bm_read_number(b, p, (size_t)(bm_skip_word(p, end) - p), &x);
    return got < 0 ? BM_J_REAL : x.missing ? 0 : x.whole ? BM_J_WHOLE : BM_J_REAL;
}

/* Adds an array of n values, of which value[i], when not NULL, is JSON of one of the kinds in
 * `kinds`. Texts and numbers in one column all become text. With lists or objects among them,
 * all is added as its JSON text. */
static int bm_add_json(bm *b, moxi_writer *w, const char *const *value, uint64_t n, int kinds, const char *end, uint32_t *no)
{
    uint64_t i;
    moxi_values v;
    uint8_t *ok;
    if (kinds == BM_J_WHOLE || kinds == BM_J_REAL || kinds == (BM_J_WHOLE | BM_J_REAL) || kinds == BM_J_BOOL) {
        uint64_t *data = (uint64_t *)bm_new(b, n, sizeof *data);
        ok = (uint8_t *)bm_new(b, n / 8 + 1, 1);
        if (data == NULL || ok == NULL) return b->rc;
        memset(&v, 0, sizeof v);
        v.data = data;
        v.type = kinds == BM_J_BOOL ? MOXI_BOOL : kinds == BM_J_WHOLE ? MOXI_INT64 : MOXI_FLOAT64;
        v.validity = ok;
        for (i = 0; i < n; i++) {
            bm_number x;
            if (value[i] == NULL || bm_json_kind(b, value[i], end) == 0) continue;
            ok[i >> 3] |= (uint8_t)(1u << (i & 7));
            if (kinds == BM_J_BOOL) {
                if (*value[i] == 't') ((uint8_t *)data)[i >> 3] |= (uint8_t)(1u << (i & 7));
                continue;
            }
            if (bm_read_number(b, value[i], (size_t)(bm_skip_word(value[i], end) - value[i]), &x) < 0) x.d = bm_strtod(b, value[i], (size_t)(bm_skip_word(value[i], end) - value[i]));
            if (kinds == BM_J_WHOLE) memcpy(&data[i], &x.i, sizeof x.i);
            else memcpy(&data[i], &x.d, sizeof x.d);
        }
        if (b->rc != MOXI_OK) return b->rc;
        return bm_w(b, w, moxi_add_values(w, &v, n, MOXI_L_NONE, 0, no));
    }
    {
        moxi_str *s = (moxi_str *)bm_new(b, n, sizeof *s);
        if (s == NULL) return b->rc;
        for (i = 0; i < n; i++) {
            if (value[i] == NULL || bm_json_kind(b, value[i], end) == 0) continue;
            if (*value[i] == '"' && (kinds & (BM_J_LIST | BM_J_OTHER)) == 0) {
                if (bm_text(b, value[i], end, &s[i]) != MOXI_OK) return b->rc;
            } else {
                const char *q = bm_skip(b, value[i], end);
                if (q == NULL) return b->rc;
                if ((uint64_t)(q - value[i]) >= UINT32_MAX) return bm_fail(b, MOXI_E_LIMIT, "a value of the metadata is longer than 4 GiB");
                s[i] = bm_str(value[i], (size_t)(q - value[i]));
            }
        }
        return bm_add_strings(b, w, s, n, no);
    }
}

/* Adds a column of metadata as a field of an axis of n entries. */
static int bm_add_column(bm *b, moxi_writer *w, uint32_t axis, const bm_column *c, uint64_t n, const char *end)
{
    const char **value = (const char **)bm_new(b, n, sizeof *value);
    uint64_t i, n_items = 0;
    int kinds = 0, items = 0, simple;
    uint32_t no;
    bm_iter it;
    if (value == NULL) return b->rc;
    for (i = 0; i < c->n; i++) {
        kinds |= bm_json_kind(b, c->at[i], end);
        value[c->entry[i]] = c->at[i];
        if (*c->at[i] != '[') continue;
        for (bm_iterate(&it, c->at[i], end); bm_step(b, &it); n_items++) items |= bm_json_kind(b, it.value, end);
    }
    if (b->rc != MOXI_OK) return b->rc;
    simple = items == 0 || items == BM_J_STRING || items == BM_J_WHOLE || items == BM_J_REAL || items == (BM_J_WHOLE | BM_J_REAL) || items == BM_J_BOOL;
    if (kinds != BM_J_LIST || !simple) {
        if (bm_add_json(b, w, value, n, kinds, end, &no) != MOXI_OK) return b->rc;
    } else {
        const char **item = (const char **)bm_new(b, n_items, sizeof *item);
        uint64_t *off = (uint64_t *)bm_new(b, n + 1, sizeof *off), k = 0;
        uint8_t *ok = (uint8_t *)bm_new(b, n / 8 + 1, 1);
        moxi_array_spec s;
        if (item == NULL || off == NULL || ok == NULL) return b->rc;
        for (i = 0; i < n; i++) {
            if (value[i] != NULL && *value[i] == '[') {
                ok[i >> 3] |= (uint8_t)(1u << (i & 7));
                for (bm_iterate(&it, value[i], end); bm_step(b, &it);) item[k++] = it.value;
            }
            off[i + 1] = k;
        }
        memset(&s, 0, sizeof s);
        if (b->rc != MOXI_OK || bm_add_json(b, w, item, n_items, items == 0 ? BM_J_STRING : items, end, &s.child_array) != MOXI_OK) return b->rc;
        s.type = MOXI_LIST;
        s.length = n;
        s.validity = ok;
        s.data = off;
        if (bm_w(b, w, moxi_add_array(w, &s, &no)) != MOXI_OK) return b->rc;
    }
    return bm_w(b, w, moxi_add_field(w, MOXI_OWNER_AXIS, axis, c->name.ptr, c->name.len, no, MOXI_NONE, NULL));
}

/* Adds the levels of the taxonomy as fields, and the hierarchy. */
static int bm_add_taxonomy(bm *b, moxi_writer *w, const moxi_lineages *l)
{
    uint32_t field[256], k, no;
    for (k = 0; k < l->n_levels; k++) {
        if (bm_add_strings(b, w, l->values + k * l->n, l->n, &no) != MOXI_OK ||
            bm_w(b, w, moxi_add_field(w, MOXI_OWNER_AXIS, 1, l->names[k].ptr, l->names[k].len, no, MOXI_NONE, &field[k])) != MOXI_OK)
            return b->rc;
    }
    return l->n_levels == 0 ? MOXI_OK : bm_w(b, w, moxi_add_hierarchy(w, "taxonomy", 8, 1, field, NULL, l->n_levels, NULL));
}

/* Is one of the first n columns, other than `skip`, or a level of the taxonomy called so? */
static int bm_has_name(const bm_side *s, uint64_t n, int64_t skip, const moxi_lineages *l, moxi_str name)
{
    uint64_t c;
    uint32_t k;
    for (c = 0; c < n; c++)
        if ((int64_t)c != skip && moxi_same_name(s->col[c].name.ptr, s->col[c].name.len, name.ptr, name.len)) return 1;
    for (k = 0; l != NULL && k < l->n_levels; k++)
        if (moxi_same_name(l->names[k].ptr, l->names[k].len, name.ptr, name.len)) return 1;
    return 0;
}

/* Gives the columns names of their own; see `renamed` in moxi_biom.h. l is NULL for the samples. */
static int bm_name_columns(bm *b, bm_side *s, int64_t lineage_col, const moxi_lineages *l, const moxi_biom_options *o)
{
    uint64_t c, i;
    moxi_str *was = (moxi_str *)bm_new(b, s->n_col, sizeof *was); /* the names before this */
    if (was == NULL) return b->rc;
    for (c = 0; c < s->n_col; c++) was[c] = s->col[c].name;
    for (c = 0; c < s->n_col; c++) {
        const moxi_str old = was[c];
        moxi_str name = old;
        uint32_t k = 1;
        char *own;
        if ((int64_t)c == lineage_col || !bm_has_name(s, c, lineage_col, l, old)) continue;
        if (old.len > UINT32_MAX - 32) return bm_fail(b, MOXI_E_LIMIT, "a name is longer than 4 GiB");
        if ((own = (char *)bm_new(b, (uint64_t)old.len + 16, 1)) == NULL) return b->rc;
        memcpy(own, old.ptr, old.len);
        name.ptr = own;
        for (i = 0; i < c; i++) k += (int64_t)i != lineage_col && moxi_same_name(was[i].ptr, was[i].len, old.ptr, old.len);
        if (k > 1) k--; /* the first of them has kept its name */
        for (;; k++) { /* the other columns keep their names, those after this one, too */
            name.len = old.len + (uint32_t)snprintf(own + old.len, 16, "_%" PRIu32, k);
            if (!bm_has_name(s, s->n_col, lineage_col, l, name)) break;
        }
        s->col[c].name = name;
        if (o->renamed != NULL) o->renamed(o->renamed_ctx, old, name);
    }
    return MOXI_OK;
}

/* The cells as compressed rows of samples. They can come in any order. */
static int bm_add_matrix(bm *b, moxi_writer *w, const bm_table *t, const moxi_biom_options *o)
{
    const uint64_t n = t->n_cells, nf = t->side[0].n, ns = t->side[1].n;
    uint64_t *by_feature = (uint64_t *)bm_new(b, nf + 1, sizeof *by_feature), *off = (uint64_t *)bm_new(b, ns + 2, sizeof *off);
    uint64_t *order = (uint64_t *)bm_new(b, n, sizeof *order), *bits = (uint64_t *)bm_new(b, n, sizeof *bits), i, r;
    uint32_t *col = (uint32_t *)bm_new(b, n, sizeof *col);
    uint8_t *ok = (uint8_t *)bm_new(b, n / 8 + 1, 1);
    const char *name = o->matrix_name != NULL ? o->matrix_name : "counts";
    moxi_matrix_spec ms;
    moxi_cells c;
    int rc;
    if (by_feature == NULL || off == NULL || order == NULL || bits == NULL || col == NULL || ok == NULL) return b->rc;
    /* by feature, then by sample, each time in the order there was */
    for (i = 0; i < n; i++) by_feature[t->cell[i].feature + 1]++;
    for (i = 1; i <= nf; i++) by_feature[i] += by_feature[i - 1];
    for (i = 0; i < n; i++) order[by_feature[t->cell[i].feature]++] = i;
    for (i = 0; i < n; i++) off[t->cell[i].sample + 2]++;
    for (i = 2; i < ns + 2; i++) off[i] += off[i - 1];
    for (i = 0; i < n; i++) {
        const bm_cell *x = &t->cell[order[i]];
        const uint64_t at = off[x->sample + 1]++;
        const double d = x->kind == BM_WHOLE ? (double)x->v.i : x->v.d;
        col[at] = x->feature;
        if (x->kind != BM_MISSING) ok[at >> 3] |= (uint8_t)(1u << (at & 7));
        if (t->real && x->kind == BM_WHOLE && (int64_t)d != x->v.i)
            return bm_fail(b, MOXI_E_RANGE, "the integer in the cell of '%.*s' and '%.*s' is too large to be kept exactly among numbers with a point",
                           BM_S(t->side[0].id[x->feature]), BM_S(t->side[1].id[x->sample]));
        if (x->kind == BM_MISSING) continue;
        if (t->real) memcpy(&bits[at], &d, sizeof d);
        else memcpy(&bits[at], &x->v.i, sizeof x->v.i);
    }
    for (r = 0; r < ns; r++)
        for (i = off[r] + 1; i < off[r + 1]; i++)
            if (col[i] == col[i - 1])
                return bm_fail(b, MOXI_E_FORMAT, "the cell of '%.*s' and '%.*s' is there twice", BM_S(t->side[0].id[col[i]]), BM_S(t->side[1].id[r]));
    memset(&ms, 0, sizeof ms);
    ms.name = name;
    ms.name_len = strlen(name);
    ms.col_axis = 1;
    ms.row_map = ms.col_map = MOXI_NONE;
    ms.n_rows = ns;
    ms.n_cols = nf;
    memset(&c, 0, sizeof c);
    c.values.data = bits;
    c.values.type = t->real ? MOXI_FLOAT64 : MOXI_INT64;
    c.values.store = o->store;
    c.values.validity = ok;
    c.offsets = off;
    c.offsets_type = MOXI_UINT64;
    c.indices = col;
    c.indices_type = MOXI_UINT32;
    c.n_entries = n;
    rc = moxi_write_matrix(w, &ms, &c, NULL);
    return bm_w(b, w, rc);
}

static int bm_add_all(bm *b, moxi_writer *w, bm_table *t, const char *end, const moxi_biom_options *o)
{
    const char *names[2];
    moxi_lineages l;
    uint32_t a;
    uint64_t c;
    int k;
    memset(&l, 0, sizeof l);
    for (k = 0; k < 2; k++) /* names that hardly any entry has could take a lot of memory */
        if (t->side[k].n_col > 0 && t->side[k].n > (((uint64_t)(end - b->begin) << 4) + (1u << 22)) / t->side[k].n_col)
            return bm_fail(b, MOXI_E_LIMIT, "%" PRIu64 " columns of metadata for %" PRIu64 " entries, and most of them empty", (uint64_t)t->side[k].n_col,
                           (uint64_t)t->side[k].n);
    names[0] = MOXI_SAMPLES;
    names[1] = o->feature_axis != NULL ? o->feature_axis : "features";
    for (k = 0; k < 2; k++) {
        const bm_side *s = &t->side[!k];
        if (bm_add_strings(b, w, s->id, s->n, &a) != MOXI_OK) return b->rc;
        if (bm_w(b, w, moxi_add_axis(w, names[k], strlen(names[k]), k != 0, a, NULL)) != MOXI_OK) return b->rc;
    }
    if (bm_add_matrix(b, w, t, o) != MOXI_OK) return b->rc;
    if (t->lineage != NULL && bm_lineages(b, t->lineage, t->side[0].n, o->ranks, &l) != MOXI_OK) return b->rc;
    if (bm_name_columns(b, &t->side[0], t->lineage_col, &l, o) != MOXI_OK || bm_name_columns(b, &t->side[1], -1, NULL, o) != MOXI_OK) return b->rc;
    for (k = 0; k < 2; k++) {
        const bm_side *s = &t->side[!k];
        for (c = 0; c < s->n_col; c++) {
            if (k == 1 && (int64_t)c == t->lineage_col) {
                if (bm_add_taxonomy(b, w, &l) != MOXI_OK) return b->rc;
            } else {
                bm_pool *kept = b->pool; /* there may be many columns, each as long as the axis */
                b->pool = NULL;
                bm_add_column(b, w, (uint32_t)k, &s->col[c], s->n, end);
                bm_free_pool(b, kept);
                if (b->rc != MOXI_OK) return b->rc;
            }
        }
    }
    if (t->lineage != NULL && t->lineage_col < 0 && bm_add_taxonomy(b, w, &l) != MOXI_OK) return b->rc;
    if (t->id.len > 0 && !bm_is(t->id, "None") && bm_add_text_attr(b, w, MOXI_OWNER_FILE, 0, "identifier", t->id) != MOXI_OK) return b->rc;
    if (t->comment.len > 0 && bm_add_text_attr(b, w, MOXI_OWNER_FILE, 0, "comment", t->comment) != MOXI_OK) return b->rc;
    for (k = 0; k < BM_N_BIOM_TYPES; k++)
        if (t->type.ptr != NULL && bm_is_nocase(t->type.ptr, t->type.len, BM_TYPES[k].type))
            return bm_add_text_attr(b, w, MOXI_OWNER_AXIS, 1, "feature_type", bm_str(BM_TYPES[k].feature_type, strlen(BM_TYPES[k].feature_type)));
    return MOXI_OK;
}

int moxi_read_biom(const void *text, size_t size, const moxi_biom_options *options, moxi_writer *w)
{
    static const moxi_biom_options usual;
    const moxi_biom_options *o = options != NULL ? options : &usual;
    const char *p = (const char *)text, *end = p + size, *q;
    bm b;
    bm_table t;
    int form = o->form;
    if (w == NULL || (text == NULL && size > 0)) return MOXI_E_ARG;
    bm_begin(&b, &o->allocator, o->errbuf, o->errbuf_size);
    b.begin = p;
    memset(&t, 0, sizeof t);
    t.lineage_col = -1;
    if (size == 0) return bm_fail(&b, MOXI_E_FORMAT, "the BIOM table is empty");
    if (size >= 8 && memcmp(p, "\x89HDF\r\n\x1a\n", 8) == 0)
        return bm_fail(&b, MOXI_E_UNSUPPORTED, "this is BIOM 2.x, which is HDF5 and not supported; convert it with `biom convert --to-json` first");
    if (size >= 2 && (unsigned char)p[0] == 0x1F && (unsigned char)p[1] == 0x8B) return bm_fail(&b, MOXI_E_UNSUPPORTED, "this is compressed with gzip; decompress it first");
    if (memchr(p, 0, size) != NULL) return bm_fail(&b, MOXI_E_FORMAT, "this is not text: it holds a zero byte");
    if (size >= 3 && memcmp(p, "\xEF\xBB\xBF", 3) == 0) p += 3;
    q = bm_space(p, end);
    if (form == 0) form = q < end && *q == '{' ? MOXI_BIOM_JSON : MOXI_BIOM_TABLE;
    if (form == MOXI_BIOM_JSON) {
        if (q == end || *q != '{') bm_fail(&b, MOXI_E_FORMAT, "a BIOM table in JSON begins with {");
        else bm_read_json(&b, q, end, o, &t);
    } else if (form == MOXI_BIOM_TABLE) {
        bm_read_table(&b, p, end, o, &t);
    } else {
        bm_fail(&b, MOXI_E_ARG, "unknown form %d of a BIOM table", form);
    }
    if (b.rc == MOXI_OK) bm_add_all(&b, w, &t, end, o);
    return bm_end(&b);
}

/* ======================================================================== */
/*  Writing                                                                  */
/* ======================================================================== */

#define BM_OUT ((size_t)1 << 16)

typedef struct bm_out {
    bm *b;
    const moxi_sink *sink;
    char *buf;
    size_t n;
} bm_out;

static void bm_flush(bm_out *o)
{
    if (o->n > 0 && o->b->rc == MOXI_OK && o->sink->write(o->sink->ctx, o->buf, o->n) != 0) bm_fail(o->b, MOXI_E_IO, "cannot write the BIOM table");
    o->n = 0;
}

static void bm_put(bm_out *o, const char *p, size_t n)
{
    while (n > 0) {
        size_t k = BM_OUT - o->n < n ? BM_OUT - o->n : n;
        memcpy(o->buf + o->n, p, k);
        o->n += k;
        p += k;
        n -= k;
        if (o->n == BM_OUT) bm_flush(o);
    }
}

static void bm_puts(bm_out *o, const char *s) { bm_put(o, s, strlen(s)); }

/* A text as JSON, with its quotes, and with something in front that needs no escape. */
static void bm_put_quoted_after(bm_out *o, const char *front, moxi_str s)
{
    static const char hex[] = "0123456789abcdef";
    uint32_t i, from = 0;
    bm_put(o, "\"", 1);
    bm_puts(o, front);
    for (i = 0; i < s.len; i++) {
        const unsigned char c = (unsigned char)s.ptr[i];
        char e[6] = {'\\', 0, '0', '0', 0, 0};
        size_t n = 2;
        if (c >= 0x20 && c != '"' && c != '\\' && c != 0x7F) continue;
        switch (c) {
        case '"':
        case '\\': e[1] = (char)c; break;
        case '\n': e[1] = 'n'; break;
        case '\r': e[1] = 'r'; break;
        case '\t': e[1] = 't'; break;
        default:
            e[1] = 'u';
            e[4] = hex[c >> 4];
            e[5] = hex[c & 15];
            n = 6;
        }
        bm_put(o, s.ptr + from, i - from);
        bm_put(o, e, n);
        from = i + 1;
    }
    if (s.len > from) bm_put(o, s.ptr + from, s.len - from);
    bm_put(o, "\"", 1);
}

static void bm_put_quoted(bm_out *o, moxi_str s) { bm_put_quoted_after(o, "", s); }

/* YYYY-MM-DD; years outside of 0 to 9999 have a sign, as in ISO 8601. */
static void bm_date(char out[BM_DATE], int64_t days)
{
    static const int before[13] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334, 365};
    int64_t y, d = days + 719528, era; /* days since 0000-01-01 */
    int leap, m;
    era = (d >= 0 ? d : d - 146096) / 146097;
    d -= era * 146097; /* 0 .. 146096: the day in 400 years, the first of which is a leap year */
    y = d / 366;
#define BM_YEAR_START(y) ((y) * 365 + ((y) + 3) / 4 - ((y) + 99) / 100 + ((y) + 399) / 400)
    while (y < 399 && BM_YEAR_START(y + 1) <= d) y++;
    d -= BM_YEAR_START(y);
#undef BM_YEAR_START
    leap = y % 4 == 0 && (y % 100 != 0 || y % 400 == 0);
    for (m = 1; m < 12 && d >= before[m] + (m > 1 ? leap : 0); m++) {}
    d -= before[m - 1] + (m > 2 ? leap : 0);
    y += era * 400;
    snprintf(out, BM_DATE, "%s%04" PRId64 "-%02d-%02d", y < 0 ? "-" : y > 9999 ? "+" : "", (int64_t)(y < 0 ? -y : y), m % 100, (int)(d % 100) + 1);
}

static void bm_datetime(char out[BM_TIME], int64_t us, const char *zone)
{
    const int64_t day = (int64_t)86400 * 1000000;
    int64_t days = us / day, rest = us % day;
    char date[BM_DATE];
    int s;
    if (rest < 0) rest += day, days--;
    bm_date(date, days);
    s = (int)(rest / 1000000);
    if (rest % 1000000 != 0) snprintf(out, BM_TIME, "%sT%02d:%02d:%02d.%06d%s", date, s / 3600, s / 60 % 60, s % 60, (int)(rest % 1000000), zone);
    else snprintf(out, BM_TIME, "%sT%02d:%02d:%02d%s", date, s / 3600, s / 60 % 60, s % 60, zone);
}

/* An array with what is needed to say what its elements are. */
typedef struct bm_array {
    moxi_array a;
    moxi_array names;  /* of an enum its levels, of a ref the identifiers */
    struct bm_array *items; /* of a list */
} bm_array;

/* Everything that is open while a table is written. */
typedef struct bm_field {
    moxi_str name;
    bm_array v;
    int by_position; /* element r is about row (column) r of the matrix, not about an entry of the axis */
} bm_field;

typedef struct bm_part { /* the features or the samples of the matrix */
    uint32_t axis;
    uint64_t n;
    moxi_array ids, map;
    bm_field *field;
    uint32_t n_fields;
} bm_part;

typedef struct bm_view {
    bm *b;
    moxi_file *f;
    bm_part part[2]; /* features, samples */
    moxi_sparse cells;
    bm_array *level; /* of the taxonomy */
    const char **letters; /* the prefix of each, or all NULL */
    uint32_t n_levels;
} bm_view;

static int bm_r(bm_view *v, int rc)
{
    if (rc != MOXI_OK) bm_fail(v->b, rc, "%s", moxi_errmsg(v->f));
    return v->b->rc;
}

static int bm_open_array(bm_view *v, uint32_t no, bm_array *x)
{
    if (bm_r(v, moxi_read_array(v->f, no, &x->a)) != MOXI_OK) return v->b->rc;
    if (x->a.logical == MOXI_L_ENUM) return bm_r(v, moxi_read_array(v->f, x->a.child_array, &x->names));
    if (x->a.logical == MOXI_L_REF) {
        moxi_axis ax;
        if (bm_r(v, moxi_get_axis(v->f, x->a.logical_param, &ax)) != MOXI_OK) return v->b->rc;
        return bm_r(v, moxi_read_array(v->f, ax.ids_array, &x->names));
    }
    if (x->a.type != MOXI_LIST) return MOXI_OK;
    x->items = (bm_array *)bm_new(v->b, 1, sizeof *x->items);
    return x->items != NULL ? bm_open_array(v, x->a.child_array, x->items) : v->b->rc;
}

static void bm_close_array(bm_view *v, bm_array *x)
{
    moxi_free_array(v->f, &x->a);
    moxi_free_array(v->f, &x->names);
    if (x->items != NULL) bm_close_array(v, x->items);
}

static moxi_str bm_string(const moxi_array *a, uint64_t i)
{
    moxi_str s;
    if (moxi_array_string(a, i, &s) != MOXI_OK) s = bm_str(NULL, 0);
    return s;
}

static uint64_t bm_code(const moxi_array *a, uint64_t i)
{
    return a->type == MOXI_UINT8 ? ((const uint8_t *)a->data)[i] : a->type == MOXI_UINT16 ? ((const uint16_t *)a->data)[i] : ((const uint32_t *)a->data)[i];
}

/* The text of an element of a string array or an enum; ptr NULL when it is missing. */
static moxi_str bm_name_of(const bm_array *x, uint64_t i)
{
    if (!MOXI_IS_VALID(&x->a, i)) return bm_str(NULL, 0);
    return x->a.type == MOXI_STRING ? bm_string(&x->a, i) : bm_string(&x->names, bm_code(&x->a, i));
}

/* A number of any type. */
static void bm_format(char out[BM_NUMBER], uint8_t type, const void *data, uint64_t i, int point)
{
    switch (type) {
    case MOXI_INT8: snprintf(out, BM_NUMBER, "%d", ((const int8_t *)data)[i]); break;
    case MOXI_INT16: snprintf(out, BM_NUMBER, "%d", ((const int16_t *)data)[i]); break;
    case MOXI_INT32: snprintf(out, BM_NUMBER, "%ld", (long)((const int32_t *)data)[i]); break;
    case MOXI_INT64: snprintf(out, BM_NUMBER, "%" PRId64, (int64_t)((const int64_t *)data)[i]); break;
    case MOXI_UINT8: snprintf(out, BM_NUMBER, "%u", ((const uint8_t *)data)[i]); break;
    case MOXI_UINT16: snprintf(out, BM_NUMBER, "%u", ((const uint16_t *)data)[i]); break;
    case MOXI_UINT32: snprintf(out, BM_NUMBER, "%lu", (unsigned long)((const uint32_t *)data)[i]); break;
    case MOXI_UINT64: snprintf(out, BM_NUMBER, "%" PRIu64, (uint64_t)((const uint64_t *)data)[i]); break;
    case MOXI_FLOAT32: bm_write_double(out, (double)((const float *)data)[i], 1, point); break;
    default: bm_write_double(out, ((const double *)data)[i], 0, point); break;
    }
}

/* Element i of a field as JSON. */
static void bm_put_json(bm_out *o, const bm_array *x, uint64_t i)
{
    char text[128];
    const moxi_array *a = &x->a;
    if (!MOXI_IS_VALID(a, i)) {
        bm_puts(o, "null");
    } else if (a->type == MOXI_STRING || a->logical == MOXI_L_ENUM || a->logical == MOXI_L_REF) {
        bm_put_quoted(o, bm_name_of(x, i));
    } else if (a->type == MOXI_LIST) {
        const uint64_t *off = (const uint64_t *)a->data;
        uint64_t k;
        bm_puts(o, "[");
        for (k = off[i]; k < off[i + 1]; k++) {
            if (k > off[i]) bm_puts(o, ", ");
            bm_put_json(o, x->items, k);
        }
        bm_puts(o, "]");
    } else if (a->type == MOXI_BOOL) {
        bm_puts(o, MOXI_BIT((const uint8_t *)a->data, i) ? "true" : "false");
    } else if (a->logical == MOXI_L_DATE || a->logical == MOXI_L_DATETIME) {
        if (a->logical == MOXI_L_DATE) bm_date(text, ((const int32_t *)a->data)[i]);
        else bm_datetime(text, ((const int64_t *)a->data)[i], "Z");
        bm_put_quoted(o, bm_str(text, strlen(text)));
    } else {
        bm_format(text, a->type, a->data, i, 1);
        bm_puts(o, strcmp(text, "NaN") == 0 ? "null" : text); /* which JSON has none of */
    }
}

/* A text attribute; ptr NULL when there is none. */
static moxi_str bm_attr(bm_view *v, uint8_t kind, uint32_t owner, const char *key)
{
    moxi_attr t;
    moxi_array a;
    moxi_str s = {NULL, 0};
    char *copy;
    if (v->b->rc != MOXI_OK || moxi_get_attr(v->f, moxi_find_attr(v->f, kind, owner, key, strlen(key)), &t) != MOXI_OK) return s;
    if (bm_r(v, moxi_read_array(v->f, t.array, &a)) != MOXI_OK) return s;
    if (a.type == MOXI_STRING && a.length == 1) s = bm_string(&a, 0);
    if (s.ptr != NULL) {
        copy = (char *)bm_new(v->b, (uint64_t)s.len + 1, 1);
        if (copy != NULL) memcpy(copy, s.ptr, s.len);
        else s.len = 0;
        s.ptr = copy;
    }
    moxi_free_array(v->f, &a);
    return s;
}

static uint64_t bm_entry(const bm_part *p, uint64_t i) { return p->map.data != NULL ? ((const uint32_t *)p->map.data)[i] : i; }

/* Opens the hierarchy `taxonomy` of the features, or else their first one. */
static int bm_open_taxonomy(bm_view *v, int plain)
{
    moxi_hierarchy h, x;
    uint32_t i, found = MOXI_NONE;
    int all = !plain;
    memset(&h, 0, sizeof h);
    for (i = 0; moxi_get_hierarchy(v->f, i, &x) == MOXI_OK; i++) {
        if (x.axis != v->part[0].axis) continue;
        if (found == MOXI_NONE || bm_is(x.name, "taxonomy")) found = i, h = x;
    }
    if (found == MOXI_NONE) return MOXI_OK;
    v->level = (bm_array *)bm_new(v->b, h.n_levels, sizeof *v->level);
    v->letters = (const char **)bm_new(v->b, h.n_levels, sizeof *v->letters);
    if (v->level == NULL || v->letters == NULL) return v->b->rc;
    for (i = 0; i < h.n_levels; i++) {
        moxi_level lv;
        moxi_field f;
        if (bm_r(v, moxi_get_level(v->f, h.first_level + i, &lv)) != MOXI_OK || bm_r(v, moxi_get_field(v->f, lv.field, &f)) != MOXI_OK) return v->b->rc;
        v->n_levels++;
        if (bm_open_array(v, f.array, &v->level[i]) != MOXI_OK) return v->b->rc;
        v->letters[i] = moxi_rank_letters(f.name.ptr, f.name.len);
        all = all && v->letters[i] != NULL;
    }
    if (!all) memset((void *)v->letters, 0, v->n_levels * sizeof *v->letters); /* a prefix says something only when every level has one */
    return MOXI_OK;
}

/* The number of levels to write for an entry. */
static uint32_t bm_depth(const bm_view *v, uint64_t entry)
{
    uint32_t n = v->n_levels;
    while (v->letters[0] == NULL && n > 0 && bm_name_of(&v->level[n - 1], entry).ptr == NULL) n--;
    return n;
}

static moxi_str bm_taxon(bm_view *v, uint32_t l, uint64_t entry)
{
    const moxi_str s = bm_name_of(&v->level[l], entry);
    uint32_t i;
    for (i = 0; i < s.len; i++)
        if (s.ptr[i] == ';' || s.ptr[i] == '\t' || s.ptr[i] == '\n' || s.ptr[i] == '\r')
            bm_fail(v->b, MOXI_E_ARG, "the taxon '%.*s' cannot stand in a lineage", BM_S(s));
    return s;
}

/* Is field `no` a level of the taxonomy that is written as such? */
static int bm_is_level(bm_view *v, uint32_t no)
{
    moxi_hierarchy h, x;
    moxi_level lv;
    uint32_t i, found = MOXI_NONE;
    memset(&h, 0, sizeof h);
    for (i = 0; moxi_get_hierarchy(v->f, i, &x) == MOXI_OK; i++)
        if (x.axis == v->part[0].axis && (found == MOXI_NONE || bm_is(x.name, "taxonomy"))) found = i, h = x;
    for (i = 0; i < h.n_levels; i++)
        if (moxi_get_level(v->f, h.first_level + i, &lv) == MOXI_OK && lv.field == no) return 1;
    return 0;
}

/* The fields of one part: those of its side of the matrix, and those of its axis that do not
 * have the name of one of them. */
static int bm_open_fields(bm_view *v, uint32_t matrix, int which, int rows)
{
    bm_part *p = &v->part[which];
    uint32_t first[2], count[2], i, k, side;
    moxi_fields_of(v->f, rows ? MOXI_OWNER_MATRIX_ROWS : MOXI_OWNER_MATRIX_COLS, matrix, &first[0], &count[0]);
    moxi_fields_of(v->f, MOXI_OWNER_AXIS, p->axis, &first[1], &count[1]);
    p->field = (bm_field *)bm_new(v->b, (uint64_t)count[0] + count[1], sizeof *p->field);
    if (p->field == NULL) return v->b->rc;
    for (side = 0; side < 2; side++)
        for (i = 0; i < count[side]; i++) {
            moxi_field f;
            bm_field *to = &p->field[p->n_fields];
            if (bm_r(v, moxi_get_field(v->f, first[side] + i, &f)) != MOXI_OK) return v->b->rc;
            if (which == 0 && v->n_levels > 0 && (bm_is(f.name, "taxonomy") || (side == 1 && bm_is_level(v, first[side] + i)))) continue;
            for (k = 0; k < p->n_fields; k++)
                if (p->field[k].name.len == f.name.len && memcmp(p->field[k].name.ptr, f.name.ptr, f.name.len) == 0) break;
            if (k < p->n_fields) continue;
            to->name = f.name;
            to->by_position = side == 0;
            p->n_fields++;
            if (bm_open_array(v, f.array, &to->v) != MOXI_OK) return v->b->rc;
        }
    return MOXI_OK;
}

static int bm_open_view(bm_view *v, uint32_t matrix, const moxi_biom_options *o, int with_fields)
{
    moxi_matrix m;
    int which, samples_in_rows, rc;
    if (moxi_get_matrix(v->f, matrix, &m) != MOXI_OK) return bm_fail(v->b, MOXI_E_ARG, "matrix %lu does not exist", (unsigned long)matrix);
    if ((m.row_axis == 0) == (m.col_axis == 0)) return bm_fail(v->b, MOXI_E_ARG, "a BIOM table has features and samples, and this matrix has not both");
    samples_in_rows = m.row_axis == 0;
    v->cells.by_column = samples_in_rows;
    v->cells.type = m.elem_type == MOXI_BOOL ? MOXI_UINT8 : m.elem_type;
    if (bm_r(v, moxi_read_matrix_sparse(v->f, matrix, 0, MOXI_ALL, &v->cells)) != MOXI_OK) return v->b->rc;
    if (v->cells.type == MOXI_UINT64) { /* a count that no reader of BIOM takes as an integer: all as float */
        uint64_t *u = (uint64_t *)v->cells.values, i;
        for (i = 0; i < v->cells.n_entries && u[i] <= (uint64_t)INT64_MAX; i++) {}
        if (i < v->cells.n_entries) {
            for (i = 0; i < v->cells.n_entries; i++) {
                const double d = (double)u[i];
                memcpy(&u[i], &d, sizeof d);
            }
            v->cells.type = MOXI_FLOAT64;
        }
    }
    for (which = 0; which < 2; which++) {
        bm_part *p = &v->part[which];
        const int rows = (which == 1) == samples_in_rows;
        const uint32_t map = rows ? m.row_map : m.col_map;
        moxi_axis ax;
        p->axis = rows ? m.row_axis : m.col_axis;
        p->n = rows ? m.n_rows : m.n_cols;
        rc = bm_r(v, moxi_get_axis(v->f, p->axis, &ax));
        if (rc == MOXI_OK) rc = bm_r(v, moxi_read_array(v->f, ax.ids_array, &p->ids));
        if (rc == MOXI_OK && map != MOXI_NONE) rc = bm_r(v, moxi_read_array(v->f, map, &p->map));
        if (rc == MOXI_OK && map != MOXI_NONE) {
            uint64_t i;
            for (i = 0; i < p->n; i++)
                if (bm_entry(p, i) >= ax.length) return bm_fail(v->b, MOXI_E_FORMAT, "matrix %lu: a map value is out of range (D10.1)", (unsigned long)matrix);
        }
        if (rc == MOXI_OK && which == 0) rc = bm_open_taxonomy(v, o->plain_taxa);
        if (rc == MOXI_OK && with_fields) rc = bm_open_fields(v, matrix, which, rows);
        if (rc != MOXI_OK) return rc;
    }
    return MOXI_OK;
}

static void bm_close_view(bm_view *v)
{
    uint32_t i;
    int which;
    for (which = 0; which < 2; which++) {
        moxi_free_array(v->f, &v->part[which].ids);
        moxi_free_array(v->f, &v->part[which].map);
        for (i = 0; i < v->part[which].n_fields; i++) bm_close_array(v, &v->part[which].field[i].v);
    }
    for (i = 0; i < v->n_levels; i++) bm_close_array(v, &v->level[i]);
    moxi_free_sparse(v->f, &v->cells);
}

/* The cells of feature r from the first on; entry at is the next one that is not zero. Returns
 * whether there is a cell in column c, whose text is then in `text`. */
static int bm_next_cell(const bm_view *v, uint64_t r, uint64_t c, uint64_t *at, const char *missing, char text[BM_NUMBER])
{
    const moxi_sparse *s = &v->cells;
    if (*at >= s->offsets[r + 1] || s->indices[*at] != c) return 0;
    if (s->validity != NULL && !MOXI_BIT(s->validity, *at)) strcpy(text, missing);
    else bm_format(text, s->type, s->values, *at, 0);
    ++*at;
    return 1;
}

/* The text of a cell that is not among them. */
static const char *bm_unlisted(const bm_view *v, const char *missing) { return v->cells.implicit_missing ? missing : "0"; }

static void bm_write_table(bm_view *v, bm_out *o)
{
    const bm_part *f = &v->part[0], *s = &v->part[1];
    uint64_t r, c, at;
    uint32_t l, n;
    char text[BM_NUMBER];
    int which;
    for (which = 0; which < 2; which++)
        for (r = 0; r < v->part[which].n; r++) {
            const moxi_str id = bm_string(&v->part[which].ids, bm_entry(&v->part[which], r));
            for (l = 0; l < id.len; l++)
                if (id.ptr[l] == '\t' || id.ptr[l] == '\n' || id.ptr[l] == '\r') {
                    bm_fail(v->b, MOXI_E_ARG, "the identifier '%.*s' cannot stand in a BIOM table", BM_S(id));
                    return;
                }
        }
    bm_puts(o, "# Constructed from biom file\n#OTU ID");
    for (c = 0; c < s->n; c++) {
        const moxi_str id = bm_string(&s->ids, bm_entry(s, c));
        bm_puts(o, "\t");
        bm_put(o, id.ptr, id.len);
    }
    bm_puts(o, v->n_levels > 0 ? "\ttaxonomy\n" : "\n");
    for (r = 0; r < f->n && v->b->rc == MOXI_OK; r++) {
        const uint64_t entry = bm_entry(f, r);
        const moxi_str id = bm_string(&f->ids, entry);
        bm_put(o, id.ptr, id.len);
        for (c = 0, at = v->cells.offsets[r]; c < s->n; c++) {
            bm_puts(o, "\t");
            if (!bm_next_cell(v, r, c, &at, "NA", text)) bm_puts(o, bm_unlisted(v, "NA"));
            else bm_puts(o, strcmp(text, "1e999") == 0 ? "Inf" : strcmp(text, "-1e999") == 0 ? "-Inf" : text);
        }
        n = v->n_levels > 0 ? bm_depth(v, entry) : 0;
        if (v->n_levels > 0) bm_puts(o, "\t");
        for (l = 0; l < n; l++) {
            const moxi_str name = bm_taxon(v, l, entry);
            if (l > 0) bm_puts(o, "; ");
            if (v->letters[l] != NULL) bm_puts(o, v->letters[l]), bm_puts(o, "__");
            bm_put(o, name.ptr, name.len);
        }
        bm_puts(o, "\n");
    }
}

static void bm_write_part(bm_view *v, bm_out *o, int which)
{
    const bm_part *p = &v->part[which];
    const int lineage = which == 0 && v->n_levels > 0;
    uint64_t i;
    uint32_t k, l, n;
    for (i = 0; i < p->n && v->b->rc == MOXI_OK; i++) {
        const uint64_t entry = bm_entry(p, i);
        bm_puts(o, i > 0 ? ",\n{\"id\": " : "\n{\"id\": ");
        bm_put_quoted(o, bm_string(&p->ids, entry));
        bm_puts(o, ", \"metadata\": ");
        if (!lineage && p->n_fields == 0) {
            bm_puts(o, "null}");
            continue;
        }
        bm_puts(o, "{");
        if (lineage) {
            bm_puts(o, "\"taxonomy\": [");
            n = bm_depth(v, entry);
            for (l = 0; l < n; l++) {
                const moxi_str name = bm_taxon(v, l, entry);
                char prefix[8] = "";
                if (l > 0) bm_puts(o, ", ");
                if (v->letters[l] != NULL) snprintf(prefix, sizeof prefix, "%s__", v->letters[l]);
                bm_put_quoted_after(o, prefix, name);
            }
            bm_puts(o, "]");
        }
        for (k = 0; k < p->n_fields; k++) {
            if (k > 0 || lineage) bm_puts(o, ", ");
            bm_put_quoted(o, p->field[k].name);
            bm_puts(o, ": ");
            bm_put_json(o, &p->field[k].v, p->field[k].by_position ? i : entry);
        }
        bm_puts(o, "}}");
    }
}

static void bm_write_json(bm_view *v, bm_out *o, const moxi_biom_options *opt, int dense)
{
    const bm_part *f = &v->part[0], *s = &v->part[1];
    const moxi_str id = bm_attr(v, MOXI_OWNER_FILE, 0, "identifier"), comment = bm_attr(v, MOXI_OWNER_FILE, 0, "comment");
    const moxi_str kind = bm_attr(v, MOXI_OWNER_AXIS, f->axis, "feature_type");
    const char *type = "OTU table", *by = opt->generated_by != NULL ? opt->generated_by : "moxi-c " MOXI_LIBRARY_VERSION;
    char text[128];
    uint64_t r, c, at;
    int k, first = 1;
    for (k = 0; k < BM_N_BIOM_TYPES; k++)
        if (kind.ptr != NULL && bm_is(kind, BM_TYPES[k].feature_type)) type = BM_TYPES[k].type;
    bm_puts(o, "{\"id\": ");
    if (id.len > 0) bm_put_quoted(o, id);
    else bm_puts(o, "null");
    bm_puts(o, ",\n\"format\": \"Biological Observation Matrix 1.0.0\",\n\"format_url\": \"http://biom-format.org\",\n\"generated_by\": ");
    bm_put_quoted(o, bm_str(by, strlen(by)));
    bm_datetime(text, opt->date != NULL ? *opt->date : (int64_t)time(NULL) * 1000000, "");
    bm_puts(o, ",\n\"date\": \"");
    bm_puts(o, text);
    bm_puts(o, "\",\n\"type\": \"");
    bm_puts(o, type);
    if (comment.len > 0) {
        bm_puts(o, "\",\n\"comment\": ");
        bm_put_quoted(o, comment);
        bm_puts(o, ",\n\"matrix_type\": \"");
    } else {
        bm_puts(o, "\",\n\"matrix_type\": \"");
    }
    bm_puts(o, dense ? "dense" : "sparse");
    bm_puts(o, v->cells.type >= MOXI_FLOAT32 ? "\",\n\"matrix_element_type\": \"float\",\n" : "\",\n\"matrix_element_type\": \"int\",\n");
    snprintf(text, sizeof text, "\"shape\": [%" PRIu64 ", %" PRIu64 "],\n\"data\": [", (uint64_t)f->n, (uint64_t)s->n);
    bm_puts(o, text);
    for (r = 0; r < f->n && v->b->rc == MOXI_OK; r++) {
        at = v->cells.offsets[r];
        if (dense) {
            bm_puts(o, r > 0 ? ",\n[" : "\n[");
            for (c = 0; c < s->n; c++) {
                if (c > 0) bm_puts(o, ",");
                if (!bm_next_cell(v, r, c, &at, "null", text)) strcpy(text, bm_unlisted(v, "null"));
                bm_puts(o, strcmp(text, "NaN") == 0 ? "null" : text);
            }
            bm_puts(o, "]");
            continue;
        }
        while (at < v->cells.offsets[r + 1]) {
            char cell[BM_NUMBER];
            c = v->cells.indices[at];
            bm_next_cell(v, r, c, &at, "null", cell);
            snprintf(text, sizeof text, "%s[%" PRIu64 ",%" PRIu64 ",%s]", first ? "\n" : ",", (uint64_t)r, (uint64_t)c, strcmp(cell, "NaN") == 0 ? "null" : cell);
            bm_puts(o, text);
            first = 0;
        }
    }
    bm_puts(o, "],\n\"rows\": [");
    bm_write_part(v, o, 0);
    bm_puts(o, "],\n\"columns\": [");
    bm_write_part(v, o, 1);
    bm_puts(o, "]}\n");
}

int moxi_write_biom(moxi_file *f, uint32_t matrix, const moxi_biom_options *options, const moxi_sink *sink)
{
    static const moxi_biom_options usual;
    const moxi_biom_options *o = options != NULL ? options : &usual;
    const int json = o->form != MOXI_BIOM_TABLE;
    bm b;
    bm_view v;
    bm_out out;
    moxi_matrix m;
    if (f == NULL || sink == NULL || sink->write == NULL) return MOXI_E_ARG;
    bm_begin(&b, &o->allocator, o->errbuf, o->errbuf_size);
    if (o->form < 0 || o->form > MOXI_BIOM_JSON) return bm_fail(&b, MOXI_E_ARG, "unknown form %d of a BIOM table", o->form);
    memset(&v, 0, sizeof v);
    v.b = &b;
    v.f = f;
    if (bm_open_view(&v, matrix, o, json) == MOXI_OK) {
        out.b = &b;
        out.sink = sink;
        out.n = 0;
        out.buf = (char *)bm_new(&b, BM_OUT, 1);
        moxi_get_matrix(f, matrix, &m);
        if (out.buf != NULL) {
            /* what a sparse BIOM table leaves out is always zero */
            if (json) bm_write_json(&v, &out, o, (m.flags & MOXI_MATRIX_SPARSE) == 0 || v.cells.implicit_missing);
            else bm_write_table(&v, &out);
            bm_flush(&out);
        }
    }
    bm_close_view(&v);
    return bm_end(&b);
}
