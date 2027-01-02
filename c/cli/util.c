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
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <wchar.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

/* ---- messages ------------------------------------------------------------ */

void (*before_error)(void) = NULL;

static void print_waiting(void)
{
    void (*f)(void) = before_error;
    before_error = NULL; /* (it may fail itself) */
    if (f != NULL) f();
}

void die(const char *fmt, ...)
{
    va_list ap;
    print_waiting();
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
    print_waiting();
    if (line > 0) fprintf(stderr, "moxi: %s:%" PRIu64 ": ", path, line);
    else fprintf(stderr, "moxi: %s: ", path);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(1);
}

void bad_input(const char *path, uint64_t line, const char *fmt, ...)
{
    va_list ap;
    print_waiting();
    if (line == IN_ARGS || line == 0) fprintf(stderr, "moxi: %s: ", path);
    else fprintf(stderr, "moxi: %s:%" PRIu64 ": ", path, line);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(line == IN_ARGS ? 2 : 1);
}

void die_usage(const char *command, const char *fmt, ...)
{
    va_list ap;
    print_waiting();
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

/* YYYY-MM-DD at the start of s. Returns the number of characters, or 0. */
static size_t date_at(const char *s, int any_year, int64_t *days)
{
    static const int in_month[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const char *p = s;
    int neg = 0, m, d, leap;
    int64_t y = 0;
    size_t n;
    if (any_year && (*p == '+' || *p == '-')) neg = *p++ == '-';
    for (n = 0; is_digit(p[n]) && n < 8; n++) y = y * 10 + (p[n] - '0');
    if (n < 4 || (n > 4 && (!any_year || p == s))) return 0;
    if (neg) y = -y;
    p += n;
    if (p[0] != '-' || (m = digits_at(p + 1, 2)) < 0 || p[3] != '-' || (d = digits_at(p + 4, 2)) < 0 || m < 1 || m > 12 || d < 1)
        return 0;
    leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    if (d > in_month[m - 1] + (m == 2 && leap)) return 0;
    *days = days_of(y, m, d);
    return (size_t)(p + 6 - s);
}

int parse_date(const char *s, int any_year, int32_t *days)
{
    int64_t v;
    size_t n = date_at(s, any_year, &v);
    if (n == 0 || s[n] != '\0' || v < INT32_MIN || v > INT32_MAX) return 0;
    *days = (int32_t)v;
    return 1;
}

/* YYYY-MM-DDThh:mm:ss, up to six decimals, and a final Z. */
int parse_datetime(const char *s, int any_year, int64_t *microseconds)
{
    const int64_t day = INT64_C(86400000000);
    int64_t days, us = 0, t;
    int h, m, sec, k = 0;
    size_t n = date_at(s, any_year, &days);
    if (n == 0) return 0;
    s += n;
    if (s[0] != 'T' || (h = digits_at(s + 1, 2)) < 0 || h > 23 || s[3] != ':' || (m = digits_at(s + 4, 2)) < 0 || m > 59 ||
        s[6] != ':' || (sec = digits_at(s + 7, 2)) < 0 || sec > 59)
        return 0;
    s += 9;
    if (*s == '.') {
        for (s++; is_digit(*s) && k < 6; s++, k++) us = us * 10 + (*s - '0');
        if (k == 0) return 0;
        for (; k < 6; k++) us *= 10;
    }
    if (s[0] != 'Z' || s[1] != '\0') return 0;
    t = ((int64_t)h * 60 + m) * 60000000 + (int64_t)sec * 1000000 + us;
    if (days < 0) { /* count back from the next midnight, which int64 holds */
        days++;
        t -= day;
        if (days < INT64_MIN / day || days * day < INT64_MIN - t) return 0;
    } else if (days > INT64_MAX / day || days * day > INT64_MAX - t) {
        return 0;
    }
    *microseconds = days * day + t;
    return 1;
}

int is_na(const char *s) { return s[0] == '\0' || strcmp(s, "NA") == 0; }
int is_true(const char *s) { return strcmp(s, "true") == 0 || strcmp(s, "TRUE") == 0 || strcmp(s, "True") == 0; }
int is_false(const char *s) { return strcmp(s, "false") == 0 || strcmp(s, "FALSE") == 0 || strcmp(s, "False") == 0; }

/* ---- integers of every type ----------------------------------------------- */

size_t elem_size(uint8_t type)
{
    switch (type) {
    case MOXI_BOOL:
    case MOXI_INT8:
    case MOXI_UINT8: return 1;
    case MOXI_INT16:
    case MOXI_UINT16: return 2;
    case MOXI_INT32:
    case MOXI_UINT32:
    case MOXI_FLOAT32: return 4;
    case MOXI_INT64:
    case MOXI_UINT64:
    case MOXI_FLOAT64: return 8;
    default: return 0;
    }
}

int parse_whole(const char *s, whole *out)
{
    whole w = {0, 0};
    w.neg = *s == '-';
    if (*s == '+' || *s == '-') s++;
    if (*s == '\0') return 0;
    for (; *s != '\0'; s++) {
        uint64_t d;
        if (!is_digit(*s)) return 0;
        d = (uint64_t)(*s - '0');
        if (w.mag > (UINT64_MAX - d) / 10) return 0;
        w.mag = w.mag * 10 + d;
    }
    if (w.mag == 0) w.neg = 0;
    if (w.neg && w.mag > (uint64_t)1 << 63) return 0;
    *out = w;
    return 1;
}

int double_whole(double v, whole *out)
{
    if (!(v >= -9223372036854775808.0 && v < 18446744073709551616.0) || floor(v) != v) return 0;
    out->neg = v < 0;
    out->mag = (uint64_t)(v < 0 ? -v : v);
    return 1;
}

int whole_double(whole w, double *out)
{
    whole back;
    double v = (double)w.mag;
    if (w.neg) v = -v;
    *out = v;
    return double_whole(v, &back) && back.mag == w.mag;
}

int to_float32(double v, float *out)
{
    const double limit = 3.4028235677973366e+38; /* from here on, numbers round to infinity */
    *out = 0;
    if (v > DBL_MAX) *out = HUGE_VALF;
    else if (v < -DBL_MAX) *out = -HUGE_VALF;
    else if (v >= limit || v <= -limit) return 0;
    else if (v > FLT_MAX) *out = FLT_MAX;
    else if (v < -FLT_MAX) *out = -FLT_MAX;
    else *out = (float)v;
    return 1;
}

uint8_t hold_wholes(const whole *w, const uint8_t *ok, size_t n, uint8_t type, uint64_t *out, size_t *bad)
{
    int neg = type >= MOXI_INT8 && type <= MOXI_INT64;
    size_t i;
    for (i = 0; i < n && type == 0; i++) neg |= MOXI_BIT(ok, i) && w[i].neg;
    for (i = 0; i < n; i++) {
        if (!MOXI_BIT(ok, i)) continue;
        if (w[i].neg ? !neg : neg && w[i].mag > (uint64_t)INT64_MAX) {
            *bad = i;
            return 0;
        }
        out[i] = w[i].neg ? 0 - w[i].mag : w[i].mag; /* two's complement */
    }
    return neg ? MOXI_INT64 : MOXI_UINT64;
}

size_t first_misfit(const moxi_values *v, size_t n)
{
    moxi_values one = *v;
    uint8_t type;
    size_t i;
    one.validity = NULL;
    for (i = 0; i < n; i++) {
        if (v->validity != NULL && !MOXI_BIT(v->validity, i)) continue;
        one.data = (const uint64_t *)v->data + i;
        if (moxi_stored_type(&one, 1, &type) != MOXI_OK) break;
    }
    return i;
}

whole get_int(const void *data, uint8_t type, size_t i)
{
    whole w = {0, 0};
    int64_t v = 0;
    switch (type) {
    case MOXI_UINT8: w.mag = ((const uint8_t *)data)[i]; return w;
    case MOXI_UINT16: w.mag = ((const uint16_t *)data)[i]; return w;
    case MOXI_UINT32: w.mag = ((const uint32_t *)data)[i]; return w;
    case MOXI_UINT64: w.mag = ((const uint64_t *)data)[i]; return w;
    case MOXI_INT8: v = ((const int8_t *)data)[i]; break;
    case MOXI_INT16: v = ((const int16_t *)data)[i]; break;
    case MOXI_INT32: v = ((const int32_t *)data)[i]; break;
    default: v = ((const int64_t *)data)[i]; break;
    }
    w.neg = v < 0;
    w.mag = v < 0 ? 0 - (uint64_t)v : (uint64_t)v;
    return w;
}

/* ---- numbers to text ------------------------------------------------------- */

/* NaN, the infinities, zero, and whole numbers. */
static int simple_number(char out[NUMBER_TEXT], double v)
{
    if (v != v) strcpy(out, "NaN");
    else if (v > DBL_MAX) strcpy(out, "Inf");
    else if (v < -DBL_MAX) strcpy(out, "-Inf");
    else if (v == 0.0) strcpy(out, signbit(v) ? "-0.0" : "0");
    else if (v > -1e15 && v < 1e15 && v == (double)(int64_t)v) sprintf(out, "%.0f", v);
    else return 0;
    return 1;
}

void format_number(char out[NUMBER_TEXT], double v)
{
    int prec;
    if (simple_number(out, v)) return;
    for (prec = 15; prec <= 17; prec++) {
        sprintf(out, "%.*g", prec, v);
        if (strtod(out, NULL) == v) break;
    }
}

void format_float32(char out[NUMBER_TEXT], float v)
{
    int prec;
    if (simple_number(out, v)) return;
    for (prec = 6; prec <= 17; prec++) {
        sprintf(out, "%.*g", prec, (double)v);
        if ((float)strtod(out, NULL) == v) break;
    }
}

void format_whole(char out[NUMBER_TEXT], whole w) { sprintf(out, "%s%" PRIu64, w.neg ? "-" : "", w.mag); }

/* Years outside of 0 to 9999 have a sign, as in ISO 8601. */
void format_date(char out[NUMBER_TEXT], int64_t days)
{
    int64_t y;
    int m, d;
    date_of(days, &y, &m, &d);
    sprintf(out, "%s%04" PRId64 "-%02d-%02d", y < 0 ? "-" : y > 9999 ? "+" : "", y < 0 ? -y : y, m, d);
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

#if defined(_WIN32)
/* The C library would read a path in the local code page. */
static wchar_t *wide_path(const char *path)
{
    wchar_t *wide;
    int n = MultiByteToWideChar(CP_UTF8, 0, path, -1, NULL, 0);
    if (n <= 0) return NULL;
    wide = (wchar_t *)cli_alloc((size_t)n, sizeof *wide);
    MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, n);
    return wide;
}
#endif

static FILE *open_path(const char *path, const char *mode)
{
#if defined(_WIN32)
    wchar_t wmode[4];
    wchar_t *wide = wide_path(path);
    FILE *f;
    size_t i;
    if (wide == NULL) return NULL;
    for (i = 0; i < 3 && mode[i] != '\0'; i++) wmode[i] = (wchar_t)mode[i];
    wmode[i] = 0;
    f = _wfopen(wide, wmode);
    free(wide);
    return f;
#else
    return fopen(path, mode);
#endif
}

char *join_path(const char *dir, const char *name)
{
    size_t n = strlen(dir), k = strlen(name);
    char *s = (char *)cli_alloc(n + k + 2, 1);
    memcpy(s, dir, n);
    if (n > 0 && dir[n - 1] != '/' && dir[n - 1] != '\\') s[n++] = '/';
    memcpy(s + n, name, k + 1);
    return s;
}

void make_folder(const char *path)
{
    int made, exists, empty = 1;
#if defined(_WIN32)
    wchar_t *wide = wide_path(path);
    errno = 0;
    made = wide != NULL && _wmkdir(wide) == 0;
    exists = errno == EEXIST;
    if (!made && exists) {
        struct _wfinddata_t entry;
        intptr_t at;
        strbuf all = {NULL, 0, 0};
        wchar_t *pattern;
        buf_put(&all, path, strlen(path));
        buf_put(&all, "/*", 2);
        pattern = wide_path(all.p);
        at = _wfindfirst(pattern, &entry);
        if (at == -1) die("%s: cannot create the folder: a file has this name", path);
        do {
            if (wcscmp(entry.name, L".") != 0 && wcscmp(entry.name, L"..") != 0) empty = 0;
        } while (empty && _wfindnext(at, &entry) == 0);
        _findclose(at);
        free(pattern);
        free(all.p);
    }
    free(wide);
#else
    errno = 0;
    made = mkdir(path, 0777) == 0;
    exists = errno == EEXIST;
    if (!made && exists) {
        DIR *d = opendir(path);
        struct dirent *entry;
        if (d == NULL) die("%s: cannot create the folder: a file has this name", path);
        while (empty && (entry = readdir(d)) != NULL)
            if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0) empty = 0;
        closedir(d);
    }
#endif
    if (!made && !exists) die("%s: cannot create the folder: %s", path, errno != 0 ? strerror(errno) : "unknown error");
    if (!empty) die("%s: the folder is not empty; give the name of a new one", path);
}

/* Whether a file of this name can be read. */
int is_input(const char *path)
{
    FILE *f = strcmp(path, "-") == 0 ? NULL : open_path(path, "rb");
    if (f != NULL) fclose(f);
    return f != NULL || strcmp(path, "-") == 0;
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

int is_terminal(void)
{
    const char *term = getenv("TERM");
    if (getenv("NO_COLOR") != NULL || (term != NULL && strcmp(term, "dumb") == 0)) return 0;
#if defined(_WIN32)
    {
        HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD mode;
#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif
        if (out == INVALID_HANDLE_VALUE || !GetConsoleMode(out, &mode)) return 0; /* a file or a pipe */
        return (mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0 || SetConsoleMode(out, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }
#else
    return isatty(STDOUT_FILENO);
#endif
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
        die("%s: this is an HDF5 file (BIOM 2.x?); convert it with `biom convert --to-json` first", path);
    if (n >= 5 && memcmp(h, "\x89MOXI", 5) == 0) die("%s: this is a moxi file, not text", path);
    if (n >= 2 && h[0] == 0x1F && h[1] == 0x8B) die("%s: this file is compressed with gzip; decompress it first", path);
    if (n >= 4 && memcmp(h, "PK\x03\x04", 4) == 0) die("%s: this is a zip archive (.xlsx or .qza?), not text", path);
    if (n >= 2 && ((h[0] == 0xFF && h[1] == 0xFE) || (h[0] == 0xFE && h[1] == 0xFF)))
        die("%s: this is UTF-16 text; save it as UTF-8", path);
    if (n >= 3 && h[0] == 0xEF && h[1] == 0xBB && h[2] == 0xBF) i = 3;
    while (i < n && (h[i] == ' ' || h[i] == '\t' || h[i] == '\r' || h[i] == '\n')) i++;
    if (i < n && h[i] == '{')
        die("%s: this is JSON (BIOM 1.0?), which only --from reads", path);
}

void read_text(const char *path, char **base, char **text, size_t *n)
{
    strbuf all = {NULL, 0, 0};
    const char *name = strcmp(path, "-") == 0 ? "standard input" : path;
    FILE *f = open_input(path);
    size_t got;
    for (;;) {
        all.p = (char *)cli_grow(all.p, &all.cap, all.n + 65537, 1);
        got = fread(all.p + all.n, 1, all.cap - all.n - 1, f);
        if (got == 0) break;
        all.n += got;
    }
    if (ferror(f)) die("%s: cannot read the file", name);
    if (f != stdin) fclose(f);
    all.p[all.n] = '\0';
    check_text(name, (const unsigned char *)all.p, all.n);
    if (!utf8_ok(all.p, all.n)) die("%s: the text is not valid UTF-8; save the file as UTF-8", name);
    *base = *text = all.p;
    *n = all.n;
    if (all.n >= 3 && memcmp(all.p, "\xEF\xBB\xBF", 3) == 0) *text += 3, *n -= 3;
}

int try_open_moxi(const char *path, moxi_file **out, char *err, size_t err_size)
{
    moxi_open_options oo;
    int rc;
    memset(&oo, 0, sizeof oo);
    oo.errbuf = err;
    oo.errbuf_size = err_size;
    err[0] = '\0';
    rc = moxi_open_path(path, &oo, out);
    if (rc != MOXI_OK && err[0] == '\0') snprintf(err, err_size, "cannot open the file");
    return rc;
}

moxi_file *open_moxi(const char *path)
{
    char err[256];
    moxi_file *m = NULL;
    if (try_open_moxi(path, &m, err, sizeof err) != MOXI_OK) die("%s: %s", path, err);
    return m;
}

void read_array(moxi_file *f, uint32_t number, moxi_array *out)
{
    if (moxi_read_array(f, number, out) != MOXI_OK) die("cannot read the file: %s", moxi_errmsg(f));
}

/* ---- options ------------------------------------------------------------- */

void split_line(cmdline *l, const char *command, int argc, char **argv)
{
    size_t cap = 0;
    int i;
    memset(l, 0, sizeof *l);
    l->command = command;
    l->operand = argv;
    for (i = 0; i < argc && strncmp(argv[i], "--", 2) != 0; i++) l->n_operands++;
    for (; i < argc; i++) {
        if (strncmp(argv[i], "--", 2) != 0) {
            l->flags[l->n_flags - 1].n++;
            continue;
        }
        GROW(l->flags, cap, l->n_flags + 1);
        l->flags[l->n_flags].name = argv[i];
        l->flags[l->n_flags].value = argv + i + 1;
        l->flags[l->n_flags++].n = 0;
    }
}

void check_values(const char *command, const flag *f, int min, int max)
{
    static const char *const numbers[4] = {"no value", "one value", "two values", "three values"};
    if (f->n >= min && f->n <= max) return;
    if (f->n < min && min == max) die_usage(command, "%s needs %s%s. A value cannot begin with `--`", f->name, numbers[min], f->n > 0 ? ", and has fewer" : "");
    if (f->n < min) die_usage(command, "%s needs %s or more. A value cannot begin with `--`", f->name, numbers[min]);
    die_usage(command, "%s takes %s, and '%s' is one too many; put quotes around a value that has blanks", f->name, numbers[max], show(f->value[max]));
}

int parse_separator(const char *command, const char *v)
{
    if (strcmp(v, "tab") == 0 || strcmp(v, "\\t") == 0 || strcmp(v, "\t") == 0) return '\t';
    if (strcmp(v, "comma") == 0) return ',';
    if (strcmp(v, "semicolon") == 0) return ';';
    if (v[0] > ' ' && v[0] < 0x7F && v[1] == '\0' && v[0] != '"' && v[0] != '#') return v[0];
    die_usage(command, "--sep: '%s' is not a separator; use tab, comma, semicolon or one character", show(v));
}
