/*
 * util.c - messages, memory, numbers, files and options for the program.
 *
 * SPDX-License-Identifier: MIT
 */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200112L
#endif

#include "cli.h"

#include <errno.h>
#include <float.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <wchar.h>
#endif

/* ---- messages ------------------------------------------------------------ */

void die(const char *fmt, ...)
{
    va_list ap;
    fflush(stdout);
    fputs("moxi: ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(1);
}

void die_at(const char *path, uint64_t line, const char *fmt, ...)
{
    va_list ap;
    if (line > 0) fprintf(stderr, "moxi: %s:%" PRIu64 ": ", path, line);
    else fprintf(stderr, "moxi: %s: ", path);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(1);
}

void die_usage(const char *command, const char *fmt, ...)
{
    va_list ap;
    fputs("moxi: ", stderr);
    if (command != NULL) fprintf(stderr, "%s: ", command);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, " (see `moxi help%s%s`)\n", command != NULL ? " " : "", command != NULL ? command : "");
    exit(2);
}

void warn(const char *fmt, ...)
{
    va_list ap;
    fputs("moxi: warning: ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

const char *show_n(const char *s, size_t n)
{
    enum { WIDTH = 60, SLOTS = 6 };
    static char slot[SLOTS][WIDTH + 4];
    static int next = 0;
    char *out = slot[next];
    size_t i, m = n > WIDTH ? WIDTH : n;
    next = (next + 1) % SLOTS;
    if (m < n)
        while (m > 0 && ((unsigned char)s[m] & 0xC0) == 0x80) m--; /* do not cut a character */
    for (i = 0; i < m; i++) out[i] = (unsigned char)s[i] < 0x20 || s[i] == 0x7F ? '?' : s[i];
    if (m < n) {
        memcpy(out + m, "...", 3);
        m += 3;
    }
    out[m] = '\0';
    return out;
}

const char *show(const char *s) { return show_n(s, strlen(s)); }

/* ---- memory -------------------------------------------------------------- */

void *cli_alloc(size_t n, size_t item)
{
    void *p;
    if (n == 0 || item == 0) n = item = 1;
    if (n > SIZE_MAX / item || (p = calloc(n, item)) == NULL) die("out of memory");
    return p;
}

void *cli_grow(void *p, size_t *cap, size_t need, size_t item)
{
    size_t c = *cap;
    void *q;
    if (need <= c && p != NULL) return p;
    if (c < 16) c = 16;
    while (c < need) c = c > SIZE_MAX / 2 ? need : c * 2;
    if (c > SIZE_MAX / item || (q = realloc(p, c * item)) == NULL) die("out of memory");
    *cap = c;
    return q;
}

uint8_t *bitmap_new(size_t n) { return (uint8_t *)cli_alloc(n / 8 + 1, 1); }

void buf_put(strbuf *b, const char *s, size_t n)
{
    if (n > SIZE_MAX - 1 - b->n) die("out of memory");
    b->p = (char *)cli_grow(b->p, &b->cap, b->n + n + 1, 1);
    if (n > 0) memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = '\0';
}

void buf_char(strbuf *b, char c)
{
    if (b->n + 1 >= b->cap) b->p = (char *)cli_grow(b->p, &b->cap, b->n + 2, 1);
    b->p[b->n++] = c;
    b->p[b->n] = '\0';
}

char *arena_put(arena *a, const char *s, size_t n)
{
    enum { BLOCK = 1 << 16 };
    char *p;
    if (n >= SIZE_MAX - BLOCK) die("out of memory");
    if (a->n_blocks == 0 || a->size - a->used < n + 1) {
        a->size = n + 1 > BLOCK ? n + 1 : BLOCK;
        a->used = 0;
        a->block = (char **)cli_grow(a->block, &a->cap_blocks, a->n_blocks + 1, sizeof *a->block);
        a->block[a->n_blocks] = (char *)cli_alloc(a->size, 1);
        a->n_blocks++;
    }
    p = a->block[a->n_blocks - 1] + a->used;
    if (n > 0) memcpy(p, s, n);
    p[n] = '\0';
    a->used += n + 1;
    return p;
}

void arena_free(arena *a)
{
    size_t i;
    for (i = 0; i < a->n_blocks; i++) free(a->block[i]);
    free(a->block);
    memset(a, 0, sizeof *a);
}

static uint64_t hash_text(const char *s)
{
    uint64_t h = UINT64_C(1469598103934665603);
    for (; *s != '\0'; s++) h = (h ^ (unsigned char)*s) * UINT64_C(1099511628211);
    return h ^ (h >> 32);
}

/* The slot that holds `id`, or the empty one where it would go. */
static size_t ids_slot(const idset *s, const char *id)
{
    size_t at = (size_t)hash_text(id) & (s->n_slots - 1);
    while (s->slot[at] != CLI_NONE && strcmp(s->id[s->slot[at]], id) != 0) at = (at + 1) & (s->n_slots - 1);
    return at;
}

uint32_t ids_find(const idset *s, const char *id) { return s->n_slots == 0 ? CLI_NONE : s->slot[ids_slot(s, id)]; }

uint32_t ids_add(idset *s, const char *id)
{
    size_t at, i;
    if (s->n_slots == 0 || s->n >= s->n_slots / 2) {
        size_t bigger = s->n_slots == 0 ? 64 : s->n_slots * 2;
        if (bigger < s->n_slots) die("out of memory");
        free(s->slot);
        s->slot = (uint32_t *)cli_alloc(bigger, sizeof *s->slot);
        s->n_slots = bigger;
        for (i = 0; i < bigger; i++) s->slot[i] = CLI_NONE;
        for (i = 0; i < s->n; i++) s->slot[ids_slot(s, s->id[i])] = (uint32_t)i;
    }
    at = ids_slot(s, id);
    if (s->slot[at] != CLI_NONE) return s->slot[at];
    if (s->n >= CLI_NONE - 1) die("too many identifiers");
    GROW(s->id, s->cap, s->n + 1);
    s->id[s->n] = arena_put(&s->mem, id, strlen(id));
    s->slot[at] = (uint32_t)s->n;
    return (uint32_t)s->n++;
}

void ids_free(idset *s)
{
    free(s->id);
    free(s->slot);
    arena_free(&s->mem);
    memset(s, 0, sizeof *s);
}

/* ---- text and numbers ---------------------------------------------------- */

int utf8_ok(const char *text, size_t n)
{
    const unsigned char *s = (const unsigned char *)text;
    size_t i = 0;
    while (i < n) {
        unsigned char c = s[i];
        size_t len, k;
        uint32_t v;
        if (c < 0x80) {
            if (c == 0) return 0;
            i++;
            continue;
        }
        if (c >= 0xC2 && c <= 0xDF) len = 2, v = c & 0x1Fu;
        else if (c >= 0xE0 && c <= 0xEF) len = 3, v = c & 0x0Fu;
        else if (c >= 0xF0 && c <= 0xF4) len = 4, v = c & 0x07u;
        else return 0;
        if (len > n - i) return 0;
        for (k = 1; k < len; k++) {
            if ((s[i + k] & 0xC0) != 0x80) return 0;
            v = (v << 6) | (s[i + k] & 0x3Fu);
        }
        if ((len == 3 && v < 0x800) || (len == 4 && (v < 0x10000 || v > 0x10FFFF)) || (v >= 0xD800 && v <= 0xDFFF)) return 0;
        i += len;
    }
    return 1;
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; }
static int is_digit(int c) { return c >= '0' && c <= '9'; }

int same_nocase(const char *a, const char *b)
{
    for (; *a != '\0' && *b != '\0'; a++, b++)
        if (lower((unsigned char)*a) != lower((unsigned char)*b)) return 0;
    return *a == *b;
}

int parse_number(const char *s, double *value)
{
    const char *p = s;
    int digits = 0, real = 0;
    double v;
    if (*p == '+' || *p == '-') p++;
    while (is_digit(*p)) p++, digits++;
    if (*p == '.') {
        real = 1;
        p++;
        while (is_digit(*p)) p++, digits++;
    }
    if (digits == 0) {
        p = *s == '+' || *s == '-' ? s + 1 : s;
        if (same_nocase(s, "nan")) v = nan("");
        else if (same_nocase(p, "inf") || same_nocase(p, "infinity")) v = *s == '-' ? -HUGE_VAL : HUGE_VAL;
        else return NUM_NOT;
        if (value != NULL) *value = v;
        return NUM_SPECIAL;
    }
    if (*p == 'e' || *p == 'E') {
        real = 1;
        p++;
        if (*p == '+' || *p == '-') p++;
        if (!is_digit(*p)) return NUM_NOT;
        while (is_digit(*p)) p++;
    }
    if (*p != '\0') return NUM_NOT;
    v = strtod(s, NULL);
    if (v > DBL_MAX || v < -DBL_MAX) return NUM_RANGE;
    if (!real && v == 0.0) v = 0.0 * 0.0; /* the integer -0 has no sign */
    if (value != NULL) *value = v;
    return real ? NUM_REAL : NUM_INT;
}

int parse_int64(const char *s, int64_t *value)
{
    int neg = *s == '-';
    uint64_t v = 0, limit = neg ? (uint64_t)1 << 63 : ((uint64_t)1 << 63) - 1;
    if (*s == '+' || *s == '-') s++;
    if (*s == '\0') return 0;
    for (; *s != '\0'; s++) {
        uint64_t d;
        if (!is_digit(*s)) return 0;
        d = (uint64_t)(*s - '0');
        if (v > (limit - d) / 10) return 0;
        v = v * 10 + d;
    }
    if (!neg) *value = (int64_t)v;
    else *value = v == 0 ? 0 : -(int64_t)(v - 1) - 1;
    return 1;
}

/* Days since 1970-01-01 in the proleptic Gregorian calendar. Years are
 * counted from March, in eras of 400 years. */
static int64_t days_of(int64_t y, int m, int d)
{
    int64_t era, yoe, doy;
    if (m <= 2) y--;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = y - era * 400;
    doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

static void date_of(int64_t days, int64_t *y, int *m, int *d)
{
    int64_t era, doe, yoe, doy, mp;
    days += 719468;
    era = (days >= 0 ? days : days - 146096) / 146097;
    doe = days - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = yoe + era * 400 + (*m <= 2);
}

/* Exactly n digits at s, or -1. */
static int digits_at(const char *s, int n)
{
    int v = 0;
    while (n-- > 0) {
        if (!is_digit(*s)) return -1;
        v = v * 10 + (*s++ - '0');
    }
    return v;
}

/* YYYY-MM-DD at the start of s. */
static int date_at(const char *s, int64_t *days)
{
    static const int in_month[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int y, m, d, leap;
    if ((y = digits_at(s, 4)) < 0 || s[4] != '-' || (m = digits_at(s + 5, 2)) < 0 || s[7] != '-' ||
        (d = digits_at(s + 8, 2)) < 0 || m < 1 || m > 12 || d < 1)
        return 0;
    leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    if (d > in_month[m - 1] + (m == 2 && leap)) return 0;
    *days = days_of(y, m, d);
    return 1;
}

int parse_date(const char *s, int32_t *days)
{
    int64_t v;
    if (!date_at(s, &v) || s[10] != '\0') return 0;
    *days = (int32_t)v;
    return 1;
}

/* YYYY-MM-DDThh:mm:ss, up to six decimals, and a final Z. */
int parse_datetime(const char *s, int64_t *microseconds)
{
    int64_t days, us = 0;
    int h, m, sec, k = 0;
    if (!date_at(s, &days) || s[10] != 'T' || (h = digits_at(s + 11, 2)) < 0 || h > 23 || s[13] != ':' ||
        (m = digits_at(s + 14, 2)) < 0 || m > 59 || s[16] != ':' || (sec = digits_at(s + 17, 2)) < 0 || sec > 59)
        return 0;
    s += 19;
    if (*s == '.') {
        for (s++; is_digit(*s) && k < 6; s++, k++) us = us * 10 + (*s - '0');
        if (k == 0) return 0;
        for (; k < 6; k++) us *= 10;
    }
    if (s[0] != 'Z' || s[1] != '\0') return 0;
    *microseconds = ((days * 24 + h) * 60 + m) * 60000000 + (int64_t)sec * 1000000 + us;
    return 1;
}

void format_number(char out[NUMBER_TEXT], double v)
{
    int prec;
    if (v != v) strcpy(out, "NaN");
    else if (v > DBL_MAX) strcpy(out, "Inf");
    else if (v < -DBL_MAX) strcpy(out, "-Inf");
    else if (v == 0.0) strcpy(out, 1.0 / v < 0 ? "-0.0" : "0");
    else if (v > -1e15 && v < 1e15 && v == (double)(int64_t)v) sprintf(out, "%.0f", v);
    else
        for (prec = 15; prec <= 17; prec++) {
            sprintf(out, "%.*g", prec, v);
            if (strtod(out, NULL) == v) break;
        }
}

void format_date(char out[NUMBER_TEXT], int64_t days)
{
    int64_t y;
    int m, d;
    date_of(days, &y, &m, &d);
    sprintf(out, "%04" PRId64 "-%02d-%02d", y, m, d);
}

void format_datetime(char out[NUMBER_TEXT], int64_t us)
{
    const int64_t day = INT64_C(86400000000);
    int64_t days = us / day, rest = us % day;
    int s;
    if (rest < 0) rest += day, days--;
    format_date(out, days);
    s = (int)(rest / 1000000);
    sprintf(out + strlen(out), "T%02d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    if (rest % 1000000 != 0) sprintf(out + strlen(out), ".%06d", (int)(rest % 1000000));
    strcat(out, "Z");
}

/* ---- files --------------------------------------------------------------- */

static FILE *open_path(const char *path, const char *mode)
{
#if defined(_WIN32)
    /* The C library would read the path in the local code page. */
    wchar_t wmode[4];
    wchar_t *wide;
    FILE *f;
    size_t i;
    int n = MultiByteToWideChar(CP_UTF8, 0, path, -1, NULL, 0);
    if (n <= 0) return NULL;
    wide = (wchar_t *)cli_alloc((size_t)n, sizeof *wide);
    MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, n);
    for (i = 0; i < 3 && mode[i] != '\0'; i++) wmode[i] = (wchar_t)mode[i];
    wmode[i] = 0;
    f = _wfopen(wide, wmode);
    free(wide);
    return f;
#else
    return fopen(path, mode);
#endif
}

FILE *open_input(const char *path)
{
    FILE *f;
    if (strcmp(path, "-") == 0) {
#if defined(_WIN32)
        _setmode(_fileno(stdin), _O_BINARY);
#endif
        return stdin;
    }
    errno = 0;
    f = open_path(path, "rb");
    if (f == NULL) die("%s: cannot open: %s", path, errno != 0 ? strerror(errno) : "not found");
    return f;
}

FILE *open_output(const char *path)
{
    FILE *f;
    if (path == NULL || strcmp(path, "-") == 0) {
#if defined(_WIN32)
        _setmode(_fileno(stdout), _O_BINARY);
#endif
        return stdout;
    }
    errno = 0;
    f = open_path(path, "wb");
    if (f == NULL) die("%s: cannot create: %s", path, errno != 0 ? strerror(errno) : "unknown error");
    return f;
}

void close_output(FILE *f, const char *path)
{
    int bad = ferror(f) != 0;
    if (f == stdout) bad |= fflush(f) != 0;
    else bad |= fclose(f) != 0;
    if (bad) die("%s: cannot write; the output is not complete", path != NULL ? path : "standard output");
}

void check_text(const char *path, const unsigned char *h, size_t n)
{
    size_t i = 0;
    if (n >= 8 && memcmp(h, "\x89HDF\r\n\x1a\n", 8) == 0)
        die("%s: this is an HDF5 file (BIOM 2.x?); convert it to text with `biom convert --to-tsv` first", path);
    if (n >= 5 && memcmp(h, "\x89MOXI", 5) == 0) die("%s: this is a moxi file, not text", path);
    if (n >= 2 && h[0] == 0x1F && h[1] == 0x8B) die("%s: this file is compressed with gzip; decompress it first", path);
    if (n >= 4 && memcmp(h, "PK\x03\x04", 4) == 0) die("%s: this is a zip archive (.xlsx or .qza?), not text", path);
    if (n >= 2 && ((h[0] == 0xFF && h[1] == 0xFE) || (h[0] == 0xFE && h[1] == 0xFF)))
        die("%s: this is UTF-16 text; save it as UTF-8", path);
    if (n >= 3 && h[0] == 0xEF && h[1] == 0xBB && h[2] == 0xBF) i = 3;
    while (i < n && (h[i] == ' ' || h[i] == '\t' || h[i] == '\r' || h[i] == '\n')) i++;
    if (i < n && h[i] == '{')
        die("%s: this is JSON (BIOM 1.0?); convert it to text with `biom convert --to-tsv` first", path);
}

#if defined(_WIN32)
/* moxi_open_path takes its path in the local code page, so files are opened
 * here and handed over as a source. The FILE stays open until exit. */
static int source_read(void *ctx, uint64_t offset, void *buf, size_t n)
{
    FILE *f = (FILE *)ctx;
    if (offset > INT64_MAX || _fseeki64(f, (long long)offset, SEEK_SET) != 0) return 1;
    return fread(buf, 1, n, f) == n ? 0 : 1;
}
#endif

moxi_file *try_open_moxi(const char *path, char *err, size_t err_size)
{
    moxi_open_options oo;
    moxi_file *m = NULL;
    memset(&oo, 0, sizeof oo);
    oo.errbuf = err;
    oo.errbuf_size = err_size;
    err[0] = '\0';
#if defined(_WIN32)
    {
        moxi_source src;
        long long size;
        FILE *f = open_path(path, "rb");
        if (f == NULL || _fseeki64(f, 0, SEEK_END) != 0 || (size = _ftelli64(f)) < 0) {
            snprintf(err, err_size, "cannot open the file");
            return NULL;
        }
        src.read_at = source_read;
        src.ctx = f;
        src.size = (uint64_t)size;
        if (moxi_open(&src, &oo, &m) == MOXI_OK) return m;
        fclose(f);
    }
#else
    if (moxi_open_path(path, &oo, &m) == MOXI_OK) return m;
#endif
    if (err[0] == '\0') snprintf(err, err_size, "cannot open the file");
    return NULL;
}

moxi_file *open_moxi(const char *path)
{
    char err[256];
    moxi_file *m = try_open_moxi(path, err, sizeof err);
    if (m == NULL) die("%s: %s", path, err);
    return m;
}

void read_array(moxi_file *f, uint32_t number, moxi_array *out)
{
    if (moxi_read_array(f, number, out) != MOXI_OK) die("cannot read the file: %s", moxi_errmsg(f));
}

/* ---- options ------------------------------------------------------------- */

const char *next_arg(args *a, const char **operand)
{
    const char *s, *eq;
    *operand = NULL;
    if (a->inline_value != NULL) die_usage(a->command, "option %s takes no value", a->name.p);
    if (a->at >= a->argc) return NULL;
    s = a->argv[a->at++];
    if (a->only_operands || s[0] != '-' || s[1] == '\0') {
        *operand = s;
        return NULL;
    }
    if (strcmp(s, "--") == 0) {
        a->only_operands = 1;
        return next_arg(a, operand);
    }
    eq = s[1] == '-' ? strchr(s, '=') : NULL;
    a->name.n = 0;
    buf_put(&a->name, s, eq != NULL ? (size_t)(eq - s) : strlen(s));
    a->inline_value = eq != NULL ? eq + 1 : NULL;
    return a->name.p;
}

const char *arg_value(args *a)
{
    const char *v = a->inline_value;
    a->inline_value = NULL;
    if (v != NULL) return v;
    if (a->at >= a->argc) die_usage(a->command, "option %s needs a value", a->name.p);
    return a->argv[a->at++];
}

int parse_separator(args *a, const char *v)
{
    if (strcmp(v, "tab") == 0 || strcmp(v, "\\t") == 0 || strcmp(v, "\t") == 0) return '\t';
    if (strcmp(v, "comma") == 0) return ',';
    if (strcmp(v, "semicolon") == 0) return ';';
    if (v[0] > ' ' && v[0] < 0x7F && v[1] == '\0' && v[0] != '"' && v[0] != '#') return v[0];
    die_usage(a->command, "'%s' is not a separator; use tab, comma, semicolon or one character", show(v));
}
