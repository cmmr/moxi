/*
 * moxi.c - reference reader and writer for the moxi file format.
 *
 * Format version 0.3 (draft). Sections in comments and messages are those of the
 * specification: F of spec/file-format.md, D of spec/development.md and U of
 * spec/standard-usage.md.
 *
 * SPDX-License-Identifier: MIT
 */
#if defined(_WIN32)
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS /* MSVC would have other names for fopen and the like */
#endif
#if !defined(MOXI_NO_STDIO) && (!defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0600)
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0600 /* SetFileInformationByHandle */
#endif
#elif !defined(MOXI_NO_STDIO)
/* For the functions on files that C99 does not have. macOS and the BSDs show them
 * all when nothing is asked for, and hide flock when this is. */
#if !defined(_XOPEN_SOURCE) && !defined(__APPLE__) && !defined(__FreeBSD__) && !defined(__NetBSD__) && !defined(__OpenBSD__) && \
    !defined(__DragonFly__)
#define _XOPEN_SOURCE 700
#endif
#ifndef _FILE_OFFSET_BITS
#define _FILE_OFFSET_BITS 64
#endif
#endif

#include "moxi.h"

#include <inttypes.h>
#include <locale.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef MOXI_NO_STDIO
#include <errno.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#ifndef MOXI_NO_WRITER
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#endif
typedef HANDLE mx_handle; /* an open file */
#define MX_NO_HANDLE INVALID_HANDLE_VALUE
#else
#include <fcntl.h>
#include <sys/types.h>
#include <unistd.h>
#ifndef MOXI_NO_WRITER
#include <sys/file.h>
#include <sys/stat.h>
#if !defined(LOCK_EX) && !defined(MOXI_NO_LOCK)
#error "flock is hidden (by a feature macro such as _XOPEN_SOURCE?) or absent; MOXI_NO_LOCK builds without it"
#endif
#endif
typedef int mx_handle;
#define MX_NO_HANDLE (-1)
#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#endif
#endif

/* Only the stable functions of zstd 1.4.0 and later are used, so that
 * MOXI_SYSTEM_ZSTD can take the library of any current system. */
#ifndef MOXI_NO_ZSTD
#ifdef MOXI_SYSTEM_ZSTD
#include <zstd.h>
#else
#include "zstd.h"
#endif
#if ZSTD_VERSION_NUMBER < 10400
#error "moxi needs zstd 1.4.0 or later"
#endif
#endif

/* ======================================================================== */
/*  Basics                                                                   */
/* ======================================================================== */

#define MX_ERRLEN 256
#define MX_HEADER_SIZE 16u
#define MX_TRAILER_SIZE 80u
#define MX_TRAILER_MAGIC 40u
#define MX_TRAILER_HASH 48u /* the hash is last: 32 bytes over all the others */
#define MX_BLOCK_REC 32u
#define MX_WINDOW_LOG_MAX 27
#define MX_DEFAULT_MAX_BLOCK ((uint64_t)1 << 30)
#define MX_DEFAULT_RATIO 1024u /* decoded bytes per byte of the file, spec D17.2 */
#define MX_MAX_RECORDS 0xFFFFFFFEu
#define MX_MAX_ENTRIES 0xFFFFFFFEu /* of an axis, or nodes of a tree; spec D8.1, D11.2 */
#define MX_DEFAULT_CHUNK_ENTRIES ((uint64_t)1 << 22)
#define MX_DEFAULT_LEVEL 9

static const uint8_t MX_MAGIC[9] = {0x89, 'M', 'O', 'X', 'I', 0x0D, 0x0A, 0x1A, 0x0A};
static const uint8_t MX_END_MAGIC[8] = {0x89, 'M', 'O', 'X', 'I', 'E', 'N', 'D'};

enum { /* table identifiers, spec F6.2 */
    MX_T_NAMES = 1,
    MX_T_BLOCK = 2,
    MX_T_ARRAY = 3,
    MX_T_AXIS = 4,
    MX_T_FIELD = 5,
    MX_T_MATRIX = 6,
    MX_T_CHUNK = 7,
    MX_T_TREE = 8,
    MX_T_HIERARCHY = 9,
    MX_T_LEVEL = 10,
    MX_T_ATTR = 11,
    MX_N_TABLES = 11
};

/* Record sizes, indexed by table identifier. */
static const uint32_t MX_REC_SIZE[MX_N_TABLES + 1] = {0, 1, 32, 40, 16, 16, 56, 32, 32, 16, 8, 16};

typedef struct mx_err {
    int code;
    char msg[MX_ERRLEN];
} mx_err;

/* Messages hold names and paths, which are UTF-8, and are cut to fit. A cut
 * must not leave the first bytes of a character behind. */

/* The number of bytes of `s`, at most `max`, that end with a whole character:
 * the precision for a "%.*s". */
static int mx_cut(const char *s, size_t max)
{
    size_t n = strlen(s);
    if (n <= max) return (int)n;
    n = max;
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    return (int)n;
}

/* The same for text that is not null-terminated. */
static int mx_cut_n(const char *s, uint32_t n, uint32_t max)
{
    if (n <= max) return (int)n;
    n = max;
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    return (int)n;
}

/* After (v)snprintf() returned `n` for a buffer of `size` bytes: when the
 * text was cut, drops a character that lost its last bytes. */
static void mx_trim(char *buf, size_t size, int n)
{
    size_t len, i, have;
    unsigned char lead;
    if (size == 0) return;
    if (n >= 0 && (size_t)n < size) return;
    buf[size - 1] = '\0';
    len = i = strlen(buf);
    while (i > 0 && len - i < 3 && ((unsigned char)buf[i - 1] & 0xC0) == 0x80) i--;
    if (i == 0) return;
    lead = (unsigned char)buf[i - 1];
    have = len - i + 1;
    if (lead >= 0xC0 && have < (size_t)(lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2)) buf[i - 1] = '\0';
}

static int mx_fail(mx_err *e, int code, const char *fmt, ...)
{
    if (e != NULL) {
        va_list ap;
        int n;
        e->code = code;
        va_start(ap, fmt);
        n = vsnprintf(e->msg, sizeof e->msg, fmt, ap);
        va_end(ap);
        mx_trim(e->msg, sizeof e->msg, n);
    }
    return code;
}

#define MX_U(x) ((uint64_t)(x))

const char *moxi_strerror(int status)
{
    switch (status) {
    case MOXI_OK: return "success";
    case MOXI_E_IO: return "input or output failed";
    case MOXI_E_NOMEM: return "out of memory";
    case MOXI_E_FORMAT: return "the file is not a valid moxi file";
    case MOXI_E_VERSION: return "unknown format version";
    case MOXI_E_UNSUPPORTED: return "not supported by this reader";
    case MOXI_E_LIMIT: return "a decoded size exceeds the limit";
    case MOXI_E_ARG: return "invalid argument";
    case MOXI_E_CHECKSUM: return "checksum mismatch";
    case MOXI_E_RANGE: return "a value does not fit the requested type";
    case MOXI_E_BUSY: return "another writer is at this file";
    default: return "unknown status";
    }
}

const char *moxi_status_class(int status)
{
    switch (status) {
    case MOXI_OK: return "ok";
    case MOXI_E_FORMAT:
    case MOXI_E_CHECKSUM: return "invalid";
    case MOXI_E_VERSION:
    case MOXI_E_UNSUPPORTED: return "unsupported";
    case MOXI_E_LIMIT: return "limit";
    case MOXI_E_NOMEM: return "memory";
    case MOXI_E_BUSY:
    case MOXI_E_IO: return "io";
    default: return "usage";
    }
}

const char *moxi_type_name(uint8_t type)
{
    static const char *const names[14] = {"unknown", "bool",   "int8",   "int16",   "int32",   "int64",  "uint8",
                                          "uint16",  "uint32", "uint64", "float32", "float64", "string", "list"};
    return names[type <= MOXI_LIST ? type : 0];
}

/* ---- memory -------------------------------------------------------------- */

static void *mx_alloc(const moxi_allocator *a, uint64_t n)
{
    if (n == 0) n = 1;
    if (n > (uint64_t)SIZE_MAX) return NULL;
    return a->alloc != NULL ? a->alloc(a->ctx, (size_t)n) : malloc((size_t)n);
}

static void mx_free(const moxi_allocator *a, void *p)
{
    if (p == NULL) return;
    if (a->release != NULL) a->release(a->ctx, p);
    else free(p);
}

static int mx_mul(uint64_t a, uint64_t b, uint64_t *out)
{
    if (a != 0 && b > UINT64_MAX / a) return 0;
    *out = a * b;
    return 1;
}

static int mx_add(uint64_t a, uint64_t b, uint64_t *out)
{
    if (b > UINT64_MAX - a) return 0;
    *out = a + b;
    return 1;
}

static void *mx_calloc(const moxi_allocator *a, uint64_t n, uint64_t size)
{
    uint64_t total;
    void *p;
    if (!mx_mul(n, size, &total)) return NULL;
    p = mx_alloc(a, total);
    if (p != NULL && total > 0) memset(p, 0, (size_t)total);
    return p;
}

/* Grows *p (elements of `elem` bytes) so that it can hold `need` elements. */
static int mx_reserve(const moxi_allocator *a, void *pp, uint64_t *cap, uint64_t used,
                      uint64_t need, size_t elem)
{
    void **p = (void **)pp;
    uint64_t ncap, bytes;
    void *np;
    if (need <= *cap) return MOXI_OK;
    ncap = *cap < 16 ? 16 : *cap * 2;
    if (ncap < need) ncap = need;
    if (!mx_mul(ncap, elem, &bytes)) return MOXI_E_NOMEM;
    np = mx_alloc(a, bytes);
    if (np == NULL) return MOXI_E_NOMEM;
    if (used > 0) memcpy(np, *p, (size_t)(used * elem));
    mx_free(a, *p);
    *p = np;
    *cap = ncap;
    return MOXI_OK;
}

/* qsort, but safe to call with no elements and a NULL base. */
static void mx_sort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *))
{
    if (n > 1) qsort(base, n, size, cmp);
}

/* ---- what threads share ----------------------------------------------------
 *
 * C99 has no threads, and the library starts none. Several of the caller's may
 * be in it at the same time, though (see "Threads" in moxi.h), and these two
 * operations are all it needs to let them: mx_count_add returns the new value,
 * and mx_swap the old pointer. A compiler for which neither is known gets
 * MX_ONE_THREAD: reading is still safe, but a decoder is made for each call, and
 * the message of a failure can be garbled when several threads fail at once.
 */
#if defined(__GNUC__) || defined(__clang__)
typedef long mx_count;
static long mx_count_add(mx_count *n, long by) { return __atomic_add_fetch(n, by, __ATOMIC_ACQ_REL); }
static void *mx_swap(void **slot, void *p) { return __atomic_exchange_n(slot, p, __ATOMIC_ACQ_REL); }
#elif defined(_MSC_VER)
#include <intrin.h>
typedef volatile long mx_count;
static long mx_count_add(mx_count *n, long by) { return _InterlockedExchangeAdd(n, by) + by; }
static void *mx_swap(void **slot, void *p) { return _InterlockedExchangePointer((void *volatile *)slot, p); }
#else
#define MX_ONE_THREAD
typedef long mx_count;
static long mx_count_add(mx_count *n, long by) { return *n += by; }
#endif

/* ---- byte order ----------------------------------------------------------
 *
 * Every number in a file is little-endian (spec F2). The functions below read
 * and write the fields of the header, trailer and directory one byte at a
 * time, which is right on any host. Array data is handed to and taken from
 * the caller as native integers and floats. On a big-endian host each element
 * is byte-swapped in between, in two places only: moxi_read_array, once the
 * block is decoded, and moxi_add_array, before it is encoded. The filters and
 * everything else that works on blocks see the bytes of the file.
 *
 * MX_HOST_BE says whether the host is big-endian. It is a constant where the
 * compiler tells, so that a little-endian host has no code for the swap.
 */
#if defined(__BYTE_ORDER__) && defined(__ORDER_LITTLE_ENDIAN__) && defined(__ORDER_BIG_ENDIAN__)
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define MX_HOST_BE 0
#elif __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define MX_HOST_BE 1
#else
#error "moxi needs a little-endian or big-endian host"
#endif
#elif defined(_WIN32) || defined(__LITTLE_ENDIAN__) || defined(__x86_64__) || defined(__i386__) || defined(__ARMEL__) || \
    defined(__AARCH64EL__) || defined(__MIPSEL__) || (defined(_LITTLE_ENDIAN) && !defined(_BIG_ENDIAN))
#define MX_HOST_BE 0
#elif defined(__BIG_ENDIAN__) || defined(__s390__) || defined(__sparc) || defined(__hppa__) || defined(_AIX) || \
    defined(__ARMEB__) || defined(__AARCH64EB__) || defined(__MIPSEB__) || (defined(_BIG_ENDIAN) && !defined(_LITTLE_ENDIAN))
#define MX_HOST_BE 1
#else
static int mx_host_be(void)
{
    const uint16_t one = 1;
    uint8_t first;
    memcpy(&first, &one, 1);
    return first == 0;
}
#define MX_HOST_BE mx_host_be()
#endif

/* For tests only: MOXI_TEST_FLIP_ORDER turns the swap around, so that it runs
 * on a little-endian host. Array data in files is then big-endian, which is
 * not valid. `make test` runs the unit tests with and without it. */
#ifdef MOXI_TEST_FLIP_ORDER
#define MX_SWAP (!MX_HOST_BE)
#else
#define MX_SWAP MX_HOST_BE
#endif

/* Reverses the bytes of each of the n elements of s bytes. */
static void mx_swap_bytes(uint8_t *p, uint64_t n, unsigned s)
{
    unsigned a, b;
    if (s < 2) return;
    for (; n > 0; n--, p += s)
        for (a = 0, b = s - 1; a < b; a++, b--) {
            uint8_t t = p[a];
            p[a] = p[b];
            p[b] = t;
        }
}

static uint16_t mx_rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static uint32_t mx_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t mx_rd64(const uint8_t *p)
{
    return (uint64_t)mx_rd32(p) | ((uint64_t)mx_rd32(p + 4) << 32);
}

#ifndef MOXI_NO_WRITER
static void mx_wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
#endif

#ifndef MOXI_NO_WRITER
static void mx_wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}
#endif

#ifndef MOXI_NO_WRITER
static void mx_wr64(uint8_t *p, uint64_t v)
{
    mx_wr32(p, (uint32_t)v);
    mx_wr32(p + 4, (uint32_t)(v >> 32));
}
#endif

/* ---- CRC-32 (zlib, PNG), spec F5.1 ---------------------------------------- */

static uint32_t mx_crc32(uint32_t crc, const uint8_t *p, uint64_t n)
{
    static const uint32_t t[16] = {
        0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu, 0x76DC4190u, 0x6B6B51F4u,
        0x4DB26158u, 0x5005713Cu, 0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu,
        0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu};
    crc = ~crc;
    if (n >= 1u << 14) { /* eight bytes at a time, with tables that are made in no time for so many */
        uint32_t s[8][256], i, a, b;
        for (i = 0; i < 256; i++) {
            a = t[i & 15u] ^ (i >> 4);
            s[0][i] = t[a & 15u] ^ (a >> 4);
        }
        for (i = 0; i < 256; i++)
            for (a = 1; a < 8; a++) s[a][i] = s[0][s[a - 1][i] & 255u] ^ (s[a - 1][i] >> 8);
        for (; n >= 8; n -= 8, p += 8) {
            a = crc ^ mx_rd32(p);
            b = mx_rd32(p + 4);
            crc = s[7][a & 255u] ^ s[6][a >> 8 & 255u] ^ s[5][a >> 16 & 255u] ^ s[4][a >> 24] ^ s[3][b & 255u] ^ s[2][b >> 8 & 255u] ^ s[1][b >> 16 & 255u] ^
                  s[0][b >> 24];
        }
    }
    while (n-- > 0) {
        crc ^= *p++;
        crc = t[crc & 15u] ^ (crc >> 4);
        crc = t[crc & 15u] ^ (crc >> 4);
    }
    return ~crc;
}

/* ---- SHA-256 (FIPS 180-4), the hash of a file, spec F4.1 ------------------- */

typedef struct mx_sha256 {
    uint32_t h[8];
    uint64_t length; /* bytes hashed so far */
    uint8_t buf[64];
    unsigned fill;
} mx_sha256;

static uint32_t mx_rotr(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }

static void mx_sha256_block(mx_sha256 *s, const uint8_t *p)
{
    static const uint32_t k[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};
    uint32_t w[64], a, b, c, d, e, f, g, h;
    unsigned i;
    for (i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[4 * i] << 24) | ((uint32_t)p[4 * i + 1] << 16) | ((uint32_t)p[4 * i + 2] << 8) | p[4 * i + 3];
    for (i = 16; i < 64; i++) {
        uint32_t s0 = mx_rotr(w[i - 15], 7) ^ mx_rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = mx_rotr(w[i - 2], 17) ^ mx_rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4], f = s->h[5], g = s->h[6], h = s->h[7];
    for (i = 0; i < 64; i++) {
        uint32_t t1 = h + (mx_rotr(e, 6) ^ mx_rotr(e, 11) ^ mx_rotr(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
        uint32_t t2 = (mx_rotr(a, 2) ^ mx_rotr(a, 13) ^ mx_rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
    }
    s->h[0] += a, s->h[1] += b, s->h[2] += c, s->h[3] += d, s->h[4] += e, s->h[5] += f, s->h[6] += g, s->h[7] += h;
}

static void mx_sha256_init(mx_sha256 *s)
{
    static const uint32_t h0[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                                   0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    memcpy(s->h, h0, sizeof h0);
    s->length = 0;
    s->fill = 0;
}

static void mx_sha256_update(mx_sha256 *s, const uint8_t *p, uint64_t n)
{
    s->length += n;
    while (n > 0) {
        unsigned take = 64 - s->fill;
        if (take > n) take = (unsigned)n;
        memcpy(s->buf + s->fill, p, take);
        s->fill += take;
        p += take;
        n -= take;
        if (s->fill == 64) {
            mx_sha256_block(s, s->buf);
            s->fill = 0;
        }
    }
}

static void mx_sha256_final(mx_sha256 *s, uint8_t out[32])
{
    uint64_t bits = s->length * 8;
    uint8_t pad[72];
    unsigned i, n = (s->fill < 56 ? 56 : 120) - s->fill;
    memset(pad, 0, sizeof pad);
    pad[0] = 0x80;
    for (i = 0; i < 8; i++) pad[n + i] = (uint8_t)(bits >> (56 - 8 * i));
    mx_sha256_update(s, pad, (uint64_t)n + 8);
    for (i = 0; i < 8; i++) {
        out[4 * i] = (uint8_t)(s->h[i] >> 24);
        out[4 * i + 1] = (uint8_t)(s->h[i] >> 16);
        out[4 * i + 2] = (uint8_t)(s->h[i] >> 8);
        out[4 * i + 3] = (uint8_t)s->h[i];
    }
}

void moxi_sha256_text(const uint8_t sha256[32], char out[65])
{
    static const char hex[] = "0123456789abcdef";
    int i;
    for (i = 0; i < 32; i++) {
        out[2 * i] = hex[sha256[i] >> 4];
        out[2 * i + 1] = hex[sha256[i] & 15u];
    }
    out[64] = '\0';
}

/* ---- UTF-8, spec F2 ------------------------------------------------------- */

static int mx_is_cont(uint8_t c) { return (c & 0xC0u) == 0x80u; }

/* Valid UTF-8 with no NUL, no overlong forms, no surrogates. */
static int mx_utf8_ok(const uint8_t *s, uint64_t n)
{
    uint64_t i = 0;
    while (i < n) {
        uint8_t c = s[i];
        if (c == 0) return 0;
        if (c < 0x80u) {
            i += 1;
        } else if (c < 0xC2u) {
            return 0;
        } else if (c < 0xE0u) {
            if (n - i < 2 || !mx_is_cont(s[i + 1])) return 0;
            i += 2;
        } else if (c < 0xF0u) {
            if (n - i < 3 || !mx_is_cont(s[i + 1]) || !mx_is_cont(s[i + 2])) return 0;
            if (c == 0xE0u && s[i + 1] < 0xA0u) return 0;
            if (c == 0xEDu && s[i + 1] >= 0xA0u) return 0;
            i += 3;
        } else if (c < 0xF5u) {
            if (n - i < 4 || !mx_is_cont(s[i + 1]) || !mx_is_cont(s[i + 2]) || !mx_is_cont(s[i + 3]))
                return 0;
            if (c == 0xF0u && s[i + 1] < 0x90u) return 0;
            if (c == 0xF4u && s[i + 1] >= 0x90u) return 0;
            i += 4;
        } else {
            return 0;
        }
    }
    return 1;
}

/* ---- types --------------------------------------------------------------- */

static int mx_is_numeric(uint8_t type) { return type >= MOXI_INT8 && type <= MOXI_FLOAT64; }

/* Width of one element of the data block. 0 for bool, which is bit-packed. */
static unsigned mx_elem_size(uint8_t type)
{
    switch (type) {
    case MOXI_INT8:
    case MOXI_UINT8: return 1;
    case MOXI_INT16:
    case MOXI_UINT16: return 2;
    case MOXI_INT32:
    case MOXI_UINT32:
    case MOXI_FLOAT32: return 4;
    case MOXI_INT64:
    case MOXI_UINT64:
    case MOXI_FLOAT64:
    case MOXI_STRING:
    case MOXI_LIST: return 8;
    default: return 0;
    }
}

static uint64_t mx_bitmap_bytes(uint64_t bits) { return bits / 8 + (bits % 8 != 0); }

/* Decoded size of the data block of an array (spec F7.2). */
static int mx_data_size(uint8_t type, uint64_t length, uint64_t *out)
{
    if (type == MOXI_BOOL) {
        *out = mx_bitmap_bytes(length);
        return 1;
    }
    if (type == MOXI_STRING || type == MOXI_LIST) {
        uint64_t n;
        return mx_add(length, 1, &n) && mx_mul(n, 8, out);
    }
    return mx_mul(length, mx_elem_size(type), out);
}

/* n * (n + 1) / 2 */
static int mx_triangle(uint64_t n, uint64_t *out)
{
    if (n == UINT64_MAX) return 0;
    return (n % 2 == 0) ? mx_mul(n / 2, n + 1, out) : mx_mul(n, (n + 1) / 2, out);
}

/* ---- filters, spec F5.2 --------------------------------------------------- */

#ifndef MOXI_NO_WRITER
static void mx_shuffle(const uint8_t *in, uint8_t *out, uint64_t n, unsigned s)
{
    unsigned j;
    uint64_t i;
    for (j = 0; j < s; j++)
        for (i = 0; i < n; i++) out[(uint64_t)j * n + i] = in[i * s + j];
}
#endif

static void mx_unshuffle(const uint8_t *in, uint8_t *out, uint64_t n, unsigned s)
{
    unsigned j;
    uint64_t i;
    for (j = 0; j < s; j++)
        for (i = 0; i < n; i++) out[i * s + j] = in[(uint64_t)j * n + i];
}

static uint64_t mx_rdn(const uint8_t *p, unsigned s)
{
    uint64_t v = 0;
    unsigned k;
    for (k = 0; k < s; k++) v |= (uint64_t)p[k] << (8 * k);
    return v;
}

static void mx_wrn(uint8_t *p, unsigned s, uint64_t v)
{
    unsigned k;
    for (k = 0; k < s; k++) p[k] = (uint8_t)(v >> (8 * k));
}

#ifndef MOXI_NO_WRITER
static void mx_delta_encode(uint8_t *buf, uint64_t n, unsigned s)
{
    uint64_t i;
    for (i = n; i-- > 1;) mx_wrn(buf + i * s, s, mx_rdn(buf + i * s, s) - mx_rdn(buf + (i - 1) * s, s));
}
#endif

static void mx_delta_decode(uint8_t *buf, uint64_t n, unsigned s)
{
    uint64_t i, acc;
    if (n == 0) return;
    acc = mx_rdn(buf, s);
    for (i = 1; i < n; i++) {
        acc += mx_rdn(buf + i * s, s);
        mx_wrn(buf + i * s, s, acc);
    }
}

/* ---- names --------------------------------------------------------------- */

typedef struct mx_key {
    uint64_t group;
    const char *ptr;
    uint32_t len;
} mx_key;

static int mx_str_cmp(const char *a, uint32_t alen, const char *b, uint32_t blen)
{
    uint32_t n = alen < blen ? alen : blen;
    int c = n > 0 ? memcmp(a, b, n) : 0;
    if (c != 0) return c;
    return alen < blen ? -1 : (alen > blen ? 1 : 0);
}

static int mx_key_cmp(const void *pa, const void *pb)
{
    const mx_key *a = (const mx_key *)pa, *b = (const mx_key *)pb;
    if (a->group != b->group) return a->group < b->group ? -1 : 1;
    return mx_str_cmp(a->ptr, a->len, b->ptr, b->len);
}

/* Names are compared without the case of the 26 letters of ASCII, whatever the locale is (spec D2.1). */
static uint8_t mx_lower(char c) { return (uint8_t)(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c); }

static int mx_name_cmp(const char *a, uint32_t alen, const char *b, uint32_t blen)
{
    uint32_t i;
    for (i = 0; i < alen && i < blen; i++) {
        const uint8_t x = mx_lower(a[i]), y = mx_lower(b[i]);
        if (x != y) return x < y ? -1 : 1;
    }
    return alen < blen ? -1 : (alen > blen ? 1 : 0);
}

/* Names by the group that they have to be unique in. */
static int mx_field_key_cmp(const void *pa, const void *pb)
{
    const mx_key *a = (const mx_key *)pa, *b = (const mx_key *)pb;
    if (a->group != b->group) return a->group < b->group ? -1 : 1;
    return mx_name_cmp(a->ptr, a->len, b->ptr, b->len);
}

/* Names of objects, which are one set. The group says what the object is, for messages. */
static int mx_object_key_cmp(const void *pa, const void *pb)
{
    const mx_key *a = (const mx_key *)pa, *b = (const mx_key *)pb;
    return mx_name_cmp(a->ptr, a->len, b->ptr, b->len);
}

/* Sorts keys. Returns the place of the first one that is the same as the one before it, and 0 when all
 * are distinct. */
static uint64_t mx_same_keys(mx_key *keys, uint64_t n, int (*cmp)(const void *, const void *))
{
    uint64_t i;
    if (n < 2) return 0;
    mx_sort(keys, (size_t)n, sizeof *keys, cmp);
    for (i = 1; i < n; i++)
        if (cmp(&keys[i - 1], &keys[i]) == 0) return i;
    return 0;
}

static int mx_str_eq(moxi_str s, const char *p, size_t len)
{
    return s.len == len && (len == 0 || memcmp(s.ptr, p, len) == 0);
}

/* Whether text has a control character, U+0000 to U+001F or U+007F: a key has none (spec D13). */
static int mx_has_control(moxi_str s)
{
    uint32_t i;
    for (i = 0; i < s.len; i++)
        if ((uint8_t)s.ptr[i] < 0x20u || (uint8_t)s.ptr[i] == 0x7Fu) return 1;
    return 0;
}

/* ---- registered names, spec U2 and U3.6; that they have these types is spec D13.1 and D14 */

static const moxi_key MX_FILE_KEYS[] = {
    {"title", "string", "short name of the dataset"},
    {"description", "string", "longer description"},
    {"comment", "string", "free text"},
    {"identifier", "string", "any identifier the user gives the dataset"},
    {"data_owner", "strings", "people or organisations the data belong to"},
    {"data_license", "string", "license the data are released under, as an SPDX identifier"},
    {"data_citation", "strings", "how to cite the data, including identifiers such as a DOI"},
    {"file_written", "datetime", "when this file was written; every file has it"},
    {"file_writer", "string", "program that wrote this file, with its version; every file has it"},
    {"file_author", "strings", "people who made this file"},
    {"derived_from", "strings", "hash of each file this one was made from directly"},
    {"default", "string", "name of the matrix to use when none is named; without it, that is the first"},
    {NULL, NULL, NULL}};
static const moxi_key MX_AXIS_KEYS[] = {
    {"description", "string", "what the axis holds"},
    {"feature_type", "string", "asv, otu, taxon, gene, gene_family, pathway, protein, peptide, metabolite, component, term or other"},
    {"seq_meth", "string", "sequencing platform (MIxS)"},
    {"target_gene", "string", "targeted gene or locus (MIxS)"},
    {"target_subfragment", "string", "targeted region, such as V4 (MIxS)"},
    {"pcr_primers", "string", "forward and reverse primers (MIxS)"},
    {"lib_layout", "string", "single or paired (MIxS)"},
    {"method", "string", "method that made the entries of an axis of results, such as pcoa or wilcoxon"},
    {"computed_from", "strings", "names of the matrices that the axis and its fields were computed from"},
    {NULL, NULL, NULL}};
static const moxi_key MX_FIELD_KEYS[] = {
    {"description", "string", "what the field means"},
    {"unit", "string", "unit of measurement"},
    {"ontology", "string", "ontology or vocabulary the values come from"},
    {"tz", "string", "time zone a datetime was recorded in (IANA name)"},
    {NULL, NULL, NULL}};
static const moxi_key MX_MATRIX_KEYS[] = {
    {"description", "string", "what the matrix holds"},
    {"value_type", "string", "count, relative_abundance, intensity, concentration, presence, membership, coordinate, distance, similarity or other"},
    {"unit", "string", "unit of the values"},
    {"transform", "string", "none, log, log2, log10, log1p, sqrt, clr, alr, ilr, rank, zscore or other"},
    {"normalization", "string", "none, rarefied, total_sum, css, tmm, median_ratio, quantile or other"},
    {"depth", "number", "depth rarefied to, when normalization is rarefied"},
    {"method", "string", "method that produced a derived matrix, such as bray_curtis or pcoa"},
    {"run_date", "time", "when the instrument run that produced the data took place"},
    {"computed_from", "strings", "names of the matrices that this one was computed from"},
    {"companion_of", "string", "name of the matrix this one describes"},
    {"companion_role", "string", "imputed, below_detection, standard_error, confidence or detected"},
    {NULL, NULL, NULL}};
static const moxi_key MX_TREE_KEYS[] = {
    {"description", "string", "what the tree shows"},
    {"method", "string", "how the tree was built"},
    {"computed_from", "strings", "names of the matrices that the tree was computed from"},
    {"source", "string", "reference tree or database it came from"},
    {NULL, NULL, NULL}};
static const moxi_key MX_HIERARCHY_KEYS[] = {
    {"description", "string", "what the hierarchy classifies"},
    {"source", "string", "reference database"},
    {"version", "string", "version of that database"},
    {"classifier", "string", "software that made the assignments"},
    {NULL, NULL, NULL}};
/* The columns of the history: the type is that of the value of one step. */
static const moxi_key MX_HISTORY_COLUMNS[] = {
    {"time", "datetime", "when the step ran"},
    {"tool", "string", "software that ran it"},
    {"version", "string", "version of that software"},
    {"action", "string", "what was done, for example the function called"},
    {"parameters", "string", "the settings used, preferably as a JSON object"},
    {"citations", "strings", "what to cite for the step, each a DOI or a full reference"},
    {"inputs", "strings", "hash of each file that the step read"},
    {"environment", "string", "platform and versions of packages, preferably as a JSON object"},
    {"duration", "number", "how long the step took, in seconds"},
    {NULL, NULL, NULL}};

const moxi_key *moxi_key_at(uint8_t owner_type, uint32_t index)
{
    static const moxi_key *const tables[6] = {MX_FILE_KEYS, MX_AXIS_KEYS, MX_FIELD_KEYS, MX_MATRIX_KEYS, MX_TREE_KEYS, MX_HIERARCHY_KEYS};
    const moxi_key *k;
    if (owner_type > MOXI_OWNER_HIERARCHY && owner_type != MOXI_OWNER_HISTORY) return NULL;
    for (k = owner_type == MOXI_OWNER_HISTORY ? MX_HISTORY_COLUMNS : tables[owner_type]; k->key != NULL && index > 0; k++) index--;
    return k->key != NULL ? k : NULL;
}

const moxi_key *moxi_key_info(uint8_t owner_type, const char *key, size_t key_len)
{
    const moxi_key *k = moxi_key_at(owner_type, 0);
    if (k == NULL || key == NULL) return NULL;
    for (; k->key != NULL; k++)
        if (strlen(k->key) == key_len && memcmp(k->key, key, key_len) == 0) return k;
    return NULL;
}

/* ======================================================================== */
/*  The directory as native records, and the rules it must obey              */
/* ======================================================================== */

typedef struct mx_model {
    int memory;        /* a dataset in memory: no blocks, and arrays may be shared */
    uint64_t data_end; /* file offset at which the directory block starts */
    uint32_t n_blocks, n_arrays, n_axes, n_fields, n_matrices, n_chunks;
    uint32_t n_trees, n_hiers, n_levels, n_attrs;
    moxi_block_info *blocks;
    moxi_array_info *arrays;
    moxi_axis *axes;
    moxi_field *fields;
    moxi_matrix *matrices;
    moxi_chunk *chunks;
    moxi_tree *trees;
    moxi_hierarchy *hiers;
    moxi_level *levels;
    moxi_attr *attrs;
} mx_model;

typedef struct mx_span {
    uint64_t offset, size;
} mx_span;

static int mx_span_cmp(const void *pa, const void *pb)
{
    const mx_span *a = (const mx_span *)pa, *b = (const mx_span *)pb;
    if (a->offset != b->offset) return a->offset < b->offset ? -1 : 1;
    return a->size < b->size ? -1 : (a->size > b->size ? 1 : 0);
}

static int mx_check_block_desc(const moxi_block_info *b, uint64_t lo, uint64_t hi, mx_err *e,
                               const char *what, uint32_t no)
{
    uint64_t end;
    if (b->offset % 8 != 0)
        return mx_fail(e, MOXI_E_FORMAT, "%s %u: offset is not a multiple of 8 (D5.1)", what, no);
    if (!mx_add(b->offset, b->stored_size, &end) || b->offset < lo || end > hi)
        return mx_fail(e, MOXI_E_FORMAT, "%s %u: lies outside the data area (D5.1)", what, no);
    if (b->codec != MOXI_CODEC_NONE && b->codec != MOXI_CODEC_ZSTD)
        return mx_fail(e, MOXI_E_UNSUPPORTED, "%s %u: unknown codec %u (D1)", what, no, b->codec);
    if (b->filter > MOXI_FILTER_DELTA_SHUFFLE)
        return mx_fail(e, MOXI_E_UNSUPPORTED, "%s %u: unknown filter %u (D1)", what, no, b->filter);
    if (b->item_size != 1 && b->item_size != 2 && b->item_size != 4 && b->item_size != 8)
        return mx_fail(e, MOXI_E_FORMAT, "%s %u: item_size must be 1, 2, 4 or 8 (D5.1)", what, no);
    if (b->filter == MOXI_FILTER_NONE && b->item_size != 1)
        return mx_fail(e, MOXI_E_FORMAT, "%s %u: item_size must be 1 without a filter (D5.1)", what, no);
    if (b->decoded_size % b->item_size != 0)
        return mx_fail(e, MOXI_E_FORMAT, "%s %u: decoded_size is not a multiple of item_size (D5.1)", what, no);
    if (b->decoded_size == 0 &&
        (b->stored_size != 0 || b->codec != MOXI_CODEC_NONE || b->filter != MOXI_FILTER_NONE || b->crc32 != 0))
        return mx_fail(e, MOXI_E_FORMAT, "%s %u: an empty block must be stored empty and unfiltered (D5.1)", what, no);
    if (b->codec == MOXI_CODEC_NONE && b->stored_size != b->decoded_size)
        return mx_fail(e, MOXI_E_FORMAT, "%s %u: stored and decoded sizes differ without a codec (D5.2)", what, no);
    return MOXI_OK;
}

static int mx_check_blocks(const mx_model *m, const moxi_allocator *al, mx_err *e)
{
    uint32_t i;
    uint64_t n = 0, k, pos = MX_HEADER_SIZE;
    mx_span *spans;
    int rc = MOXI_OK;
    for (i = 0; i < m->n_blocks; i++) {
        rc = mx_check_block_desc(&m->blocks[i], MX_HEADER_SIZE, m->data_end, e, "block", i);
        if (rc != MOXI_OK) return rc;
    }
    spans = (mx_span *)mx_calloc(al, m->n_blocks, sizeof *spans);
    if (spans == NULL) return mx_fail(e, MOXI_E_NOMEM, "out of memory");
    for (i = 0; i < m->n_blocks; i++) {
        if (m->blocks[i].stored_size == 0) continue;
        spans[n].offset = m->blocks[i].offset;
        spans[n].size = m->blocks[i].stored_size;
        n++;
    }
    mx_sort(spans, (size_t)n, sizeof *spans, mx_span_cmp);
    for (k = 0; k < n; k++) {
        if (spans[k].offset < pos) {
            rc = mx_fail(e, MOXI_E_FORMAT, "blocks overlap at offset %" PRIu64 " (D5.1)", MX_U(spans[k].offset));
            break;
        }
        if (spans[k].offset - pos >= 8) {
            rc = mx_fail(e, MOXI_E_FORMAT, "gap of 8 or more bytes before offset %" PRIu64 " (D5.1)", MX_U(spans[k].offset));
            break;
        }
        pos = spans[k].offset + spans[k].size;
    }
    if (rc == MOXI_OK && m->data_end - pos >= 8)
        rc = mx_fail(e, MOXI_E_FORMAT, "gap of 8 or more bytes before the directory (D5.1)");
    mx_free(al, spans);
    return rc;
}

static int mx_check_arrays(const mx_model *m, mx_err *e)
{
    uint32_t i;
    for (i = 0; i < m->n_arrays; i++) {
        const moxi_array_info *a = &m->arrays[i];
        uint64_t need;
        if (a->type == 0) return mx_fail(e, MOXI_E_FORMAT, "array %u: type 0 is never valid (D1)", i);
        if (a->type > MOXI_LIST) return mx_fail(e, MOXI_E_UNSUPPORTED, "array %u: unknown type %u (D1)", i, a->type);
        if (a->logical > MOXI_L_REF)
            return mx_fail(e, MOXI_E_UNSUPPORTED, "array %u: unknown logical type %u (D1)", i, a->logical);
        if ((a->flags & ~MOXI_ARRAY_ORDERED) != 0)
            return mx_fail(e, MOXI_E_UNSUPPORTED, "array %u: unknown flag bits (D1)", i);
        if ((a->flags & MOXI_ARRAY_ORDERED) != 0 && a->logical != MOXI_L_ENUM)
            return mx_fail(e, MOXI_E_FORMAT, "array %u: the ordered flag is for enum arrays only (D7.1)", i);
        if (!m->memory && a->data_block >= m->n_blocks)
            return mx_fail(e, MOXI_E_FORMAT, "array %u: data_block out of range (D7.1)", i);
        if (a->validity_block != MOXI_NONE && a->validity_block >= m->n_blocks)
            return mx_fail(e, MOXI_E_FORMAT, "array %u: validity_block out of range (D7.1)", i);
        if (m->memory) {
            /* its buffers were checked when they were added */
        } else if (a->type == MOXI_STRING) {
            if (a->extra_block == MOXI_NONE || a->extra_block >= m->n_blocks)
                return mx_fail(e, MOXI_E_FORMAT, "array %u: a string array needs an extra_block (D7.2)", i);
        } else if (a->extra_block != MOXI_NONE) {
            return mx_fail(e, MOXI_E_FORMAT, "array %u: extra_block must be NONE for this type (D7.2)", i);
        }
        if (a->type == MOXI_LIST || a->logical == MOXI_L_ENUM) {
            if (a->child_array == MOXI_NONE || a->child_array >= m->n_arrays)
                return mx_fail(e, MOXI_E_FORMAT, "array %u: child_array missing or out of range (D7.2)", i);
        } else if (a->child_array != MOXI_NONE) {
            return mx_fail(e, MOXI_E_FORMAT, "array %u: child_array must be NONE for this type (D7.2)", i);
        }
        switch (a->logical) {
        case MOXI_L_ENUM:
            if (a->type != MOXI_UINT8 && a->type != MOXI_UINT16 && a->type != MOXI_UINT32)
                return mx_fail(e, MOXI_E_FORMAT, "array %u: enum codes must be uint8, uint16 or uint32 (D7.4)", i);
            break;
        case MOXI_L_DATE:
            if (a->type != MOXI_INT32)
                return mx_fail(e, MOXI_E_FORMAT, "array %u: a date must be int32 (D7.4)", i);
            break;
        case MOXI_L_DATETIME:
            if (a->type != MOXI_INT64)
                return mx_fail(e, MOXI_E_FORMAT, "array %u: a datetime must be int64 (D7.4)", i);
            break;
        case MOXI_L_REF:
            if (a->type != MOXI_UINT32)
                return mx_fail(e, MOXI_E_FORMAT, "array %u: a ref must be uint32 (D7.4)", i);
            if (a->logical_param >= m->n_axes)
                return mx_fail(e, MOXI_E_FORMAT, "array %u: ref points at an axis that does not exist (D7.4)", i);
            break;
        default: break;
        }
        if (a->logical != MOXI_L_REF && a->logical_param != 0)
            return mx_fail(e, MOXI_E_FORMAT, "array %u: logical_param must be zero (D7.1)", i);
        if (a->null_count > a->length)
            return mx_fail(e, MOXI_E_FORMAT, "array %u: null_count exceeds length (D7.3)", i);
        if (m->memory) continue;
        if (a->validity_block == MOXI_NONE) {
            if (a->null_count != 0)
                return mx_fail(e, MOXI_E_FORMAT, "array %u: null_count without a validity block (D7.3)", i);
        } else if (m->blocks[a->validity_block].decoded_size != mx_bitmap_bytes(a->length)) {
            return mx_fail(e, MOXI_E_FORMAT, "array %u: validity block has the wrong size (D7.3)", i);
        }
        if (!mx_data_size(a->type, a->length, &need) || m->blocks[a->data_block].decoded_size != need)
            return mx_fail(e, MOXI_E_FORMAT, "array %u: data block has the wrong size for its type and length (D7.2)", i);
    }
    /* Children: the items of a list are of any type but list, and enum levels
     * are plain strings with nothing missing. So there are no cycles. */
    for (i = 0; i < m->n_arrays; i++) {
        const moxi_array_info *a = &m->arrays[i], *c;
        if (a->child_array == MOXI_NONE) continue;
        c = &m->arrays[a->child_array];
        if (a->type == MOXI_LIST && c->type == MOXI_LIST)
            return mx_fail(e, MOXI_E_FORMAT, "array %u: a list of lists (D7.2)", i);
        if (a->logical == MOXI_L_ENUM && (c->type != MOXI_STRING || c->logical != MOXI_L_NONE || c->null_count != 0))
            return mx_fail(e, MOXI_E_FORMAT, "array %u: enum levels must be a string array with nothing missing (D7.4)", i);
    }
    return MOXI_OK;
}

/* Is `no` an array of one of the listed kinds? */
static const moxi_array_info *mx_arr(const mx_model *m, uint32_t no)
{
    return no < m->n_arrays ? &m->arrays[no] : NULL;
}

static int mx_owner_length(const mx_model *m, uint8_t owner_type, uint32_t owner, uint64_t *len)
{
    switch (owner_type) {
    case MOXI_OWNER_AXIS:
        if (owner >= m->n_axes) return 0;
        *len = m->axes[owner].length;
        return 1;
    case MOXI_OWNER_MATRIX_ROWS:
        if (owner >= m->n_matrices) return 0;
        *len = m->matrices[owner].n_rows;
        return 1;
    case MOXI_OWNER_MATRIX_COLS:
        if (owner >= m->n_matrices) return 0;
        *len = m->matrices[owner].n_cols;
        return 1;
    default: return 0;
    }
}

static int mx_check_name(moxi_str s, mx_err *e, const char *what, uint32_t no)
{
    if (s.len == 0) return mx_fail(e, MOXI_E_FORMAT, "%s %u: the name is empty (D2.1)", what, no);
    if (!mx_utf8_ok((const uint8_t *)s.ptr, s.len))
        return mx_fail(e, MOXI_E_FORMAT, "%s %u: the name is not valid UTF-8 (D2)", what, no);
    return MOXI_OK;
}

/* ASCII letters only, whatever the locale is. */
int moxi_means_samples(const char *name, size_t name_len)
{
    size_t i;
    if (name == NULL || (name_len != 6 && name_len != 7)) return 0;
    for (i = 0; i < name_len; i++)
        if (mx_lower(name[i]) != (uint8_t)MOXI_SAMPLES[i]) return 0;
    return 1;
}

int moxi_same_name(const char *a, size_t a_len, const char *b, size_t b_len)
{
    size_t i;
    if (a_len != b_len || a == NULL || b == NULL) return 0;
    for (i = 0; i < a_len; i++)
        if (mx_lower(a[i]) != mx_lower(b[i])) return 0;
    return 1;
}

static const char *const MX_KINDS[4] = {"an axis", "a matrix", "a tree", "a hierarchy"};

static uint64_t mx_object_keys(const mx_model *m, mx_key *keys)
{
    uint64_t n = 0, i;
#define MX_KEYS(MEMBER, COUNT, KIND)                 \
    for (i = 0; i < m->COUNT; i++, n++) {            \
        keys[n].group = ((uint64_t)(KIND) << 32) | i; \
        keys[n].ptr = m->MEMBER[i].name.ptr;         \
        keys[n].len = m->MEMBER[i].name.len;         \
    }
    MX_KEYS(axes, n_axes, 0)
    MX_KEYS(matrices, n_matrices, 1)
    MX_KEYS(trees, n_trees, 2)
    MX_KEYS(hiers, n_hiers, 3)
#undef MX_KEYS
    return n;
}

/* The names of axes, matrices, trees and hierarchies are one set (spec D2.1). */
static int mx_check_names(const mx_model *m, mx_key *keys, mx_err *e)
{
    static const char *const ends[2] = {"_attached_rows", "_attached_cols"};
    const uint64_t n = mx_object_keys(m, keys);
    uint64_t i;
    unsigned k;
    for (i = 0; i < n; i++) /* (the axes have been looked at) */
        if (keys[i].group >> 32 != 0 && moxi_means_samples(keys[i].ptr, keys[i].len))
            return mx_fail(e, MOXI_E_FORMAT, "%s is called `%.*s`, and only axis 0 can be called `sample` or `samples`, in any letter case (D2.1)",
                           MX_KINDS[keys[i].group >> 32], (int)keys[i].len, keys[i].ptr);
    i = mx_same_keys(keys, n, mx_object_key_cmp);
    if (i > 0) {
        const mx_key *a = &keys[i - 1], *b = &keys[i];
        const int same = mx_str_cmp(a->ptr, a->len, b->ptr, b->len) == 0;
        if (a->group > b->group) a = &keys[i], b = &keys[i - 1];
        return mx_fail(e, MOXI_E_FORMAT, "%s and %s%s have the same name%s, `%.*s` (D2.1)", MX_KINDS[a->group >> 32], a->group >> 32 == b->group >> 32 ? "another" : MX_KINDS[b->group >> 32],
                       a->group >> 32 == b->group >> 32 ? " one" : "", same ? "" : " but for letter case", mx_cut_n(a->ptr, a->len, 60), a->ptr);
    }
    for (i = 0; i < n; i++)
        for (k = 0; k < 2; k++) {
            const uint32_t len = 14; /* of both ends */
            mx_key of;
            const mx_key *found;
            if (keys[i].len <= len || mx_name_cmp(keys[i].ptr + keys[i].len - len, len, ends[k], len) != 0) continue;
            of.group = 0;
            of.ptr = keys[i].ptr;
            of.len = keys[i].len - len;
            found = (const mx_key *)bsearch(&of, keys, (size_t)n, sizeof *keys, mx_object_key_cmp);
            if (found != NULL && found->group >> 32 == 1)
                return mx_fail(e, MOXI_E_FORMAT, "%s is called `%.*s%s`, which stands for the %s of the matrix `%.*s` (D2.1)", MX_KINDS[keys[i].group >> 32], mx_cut_n(of.ptr, of.len, 60),
                               of.ptr, ends[k], k == 0 ? "rows" : "columns", mx_cut_n(found->ptr, found->len, 60), found->ptr);
        }
    return MOXI_OK;
}

static int mx_check_axes(const mx_model *m, mx_err *e)
{
    uint32_t i;
    int rc;
    if (m->n_axes == 0) return mx_fail(e, MOXI_E_FORMAT, "the file has no sample axis (D8.1)");
    for (i = 0; i < m->n_axes; i++) {
        const moxi_axis *x = &m->axes[i];
        const moxi_array_info *ids = mx_arr(m, x->ids_array);
        if ((rc = mx_check_name(x->name, e, "axis", i)) != MOXI_OK) return rc;
        if (i == 0 && !mx_str_eq(x->name, MOXI_SAMPLES, 7))
            return mx_fail(e, MOXI_E_FORMAT, "axis 0 is the sample axis, and its name is not `samples` (D8.1)");
        if (i > 0 && moxi_means_samples(x->name.ptr, x->name.len))
            return mx_fail(e, MOXI_E_FORMAT, "axis %u: only axis 0 can be called `sample` or `samples`, in any letter case (D8.1)", i);
        if (x->is_feature > MOXI_AXIS_FEATURE) return mx_fail(e, MOXI_E_FORMAT, "axis %u: unknown flags (D8.1)", i);
        if (x->length > MX_MAX_ENTRIES)
            return mx_fail(e, MOXI_E_FORMAT, "axis %u: it has more than 2^32 - 2 entries (D8.1)", i);
        if (i == 0 && x->is_feature)
            return mx_fail(e, MOXI_E_FORMAT, "axis 0 is the sample axis, and has the feature flag (D8.1)");
        if (ids == NULL || ids->type != MOXI_STRING || ids->logical != MOXI_L_NONE ||
            ids->null_count != 0 || ids->length != x->length)
            return mx_fail(e, MOXI_E_FORMAT, "axis %u: ids_array must be a complete string array of the axis length (D8.1)", i);
    }
    return MOXI_OK;
}

static int mx_is_sparse(const moxi_matrix *x) { return (x->flags & MOXI_MATRIX_SPARSE) != 0; }

static int mx_check_matrices(const mx_model *m, mx_err *e)
{
    uint32_t i, k, next_chunk = 0;
    int rc;
    for (i = 0; i < m->n_matrices; i++) {
        const moxi_matrix *x = &m->matrices[i];
        int sym = (x->flags & MOXI_MATRIX_SYMMETRIC) != 0;
        uint64_t row = 0, stored = 0, want;
        if ((rc = mx_check_name(x->name, e, "matrix", i)) != MOXI_OK) return rc;
        if (x->row_axis >= m->n_axes || x->col_axis >= m->n_axes)
            return mx_fail(e, MOXI_E_FORMAT, "matrix %u: axis out of range (D10.1)", i);
        if (x->elem_type > MOXI_LIST)
            return mx_fail(e, MOXI_E_UNSUPPORTED, "matrix %u: unknown elem_type %u (D1)", i, x->elem_type);
        if (x->elem_type == 0) return mx_fail(e, MOXI_E_FORMAT, "matrix %u: elem_type 0 is never valid (D1)", i);
        if (x->elem_type > MOXI_FLOAT64)
            return mx_fail(e, MOXI_E_FORMAT, "matrix %u: elem_type must be bool or a number (D10.1)", i);
        if ((x->flags & ~(MOXI_MATRIX_SYMMETRIC | MOXI_MATRIX_SPARSE | MOXI_MATRIX_IMPLICIT_MISSING)) != 0)
            return mx_fail(e, MOXI_E_FORMAT, "matrix %u: a flag bit is set that must be zero (D10.1)", i);
        if ((x->flags & MOXI_MATRIX_IMPLICIT_MISSING) != 0 && !mx_is_sparse(x))
            return mx_fail(e, MOXI_E_FORMAT, "matrix %u: a dense matrix has the flag for implicit missing (D10.1)", i);
        for (k = 0; k < 2; k++) {
            uint32_t map = k == 0 ? x->row_map : x->col_map;
            uint64_t n = k == 0 ? x->n_rows : x->n_cols;
            uint64_t axis_len = m->axes[k == 0 ? x->row_axis : x->col_axis].length;
            if (map == MOXI_NONE) {
                if (n != axis_len)
                    return mx_fail(e, MOXI_E_FORMAT, "matrix %u: without a map the shape must equal the axis length (D10.1)", i);
            } else {
                const moxi_array_info *a = mx_arr(m, map);
                if (a == NULL || a->type != MOXI_UINT32 || a->logical != MOXI_L_NONE || a->null_count != 0 || a->length != n)
                    return mx_fail(e, MOXI_E_FORMAT, "matrix %u: a map must be a complete uint32 array of the right length (D10.1)", i);
            }
        }
        if (sym && (x->row_axis != x->col_axis || x->n_rows != x->n_cols || x->row_map != x->col_map))
            return mx_fail(e, MOXI_E_FORMAT, "matrix %u: a symmetric matrix needs the same axis, map and size on both sides (D10.1)", i);
        /* Chunks: consecutive records that cover the rows exactly once. */
        if (x->first_chunk != next_chunk || x->n_chunks > m->n_chunks - next_chunk)
            return mx_fail(e, MOXI_E_FORMAT, "matrix %u: its chunks must follow those of the matrix before it (D10.1)", i);
        next_chunk += x->n_chunks;
        for (k = 0; k < x->n_chunks; k++) {
            const moxi_chunk *c = &m->chunks[x->first_chunk + k];
            const moxi_array_info *val = mx_arr(m, c->values_array);
            if (c->row_start != row || c->row_count == 0 || c->row_count > x->n_rows - row)
                return mx_fail(e, MOXI_E_FORMAT, "matrix %u, chunk %u: chunks must cover the rows in order, at least one row each (D10.3)", i, k);
            if (c->values_array != MOXI_NONE &&
                (val == NULL || val->type != x->elem_type || val->logical != MOXI_L_NONE))
                return mx_fail(e, MOXI_E_FORMAT, "matrix %u, chunk %u: values_array must have the matrix's elem_type (D10.3)", i, k);
            if (!mx_is_sparse(x)) {
                uint64_t a, b;
                if (sym) {
                    if (!mx_mul(c->row_count, c->row_start, &a) || !mx_triangle(c->row_count, &b) || !mx_add(a, b, &want))
                        return mx_fail(e, MOXI_E_FORMAT, "matrix %u, chunk %u: size overflow", i, k);
                } else if (!mx_mul(c->row_count, x->n_cols, &want)) {
                    return mx_fail(e, MOXI_E_FORMAT, "matrix %u, chunk %u: size overflow", i, k);
                }
                if (val == NULL || val->length != want || c->indices_array != MOXI_NONE || c->offsets_array != MOXI_NONE)
                    return mx_fail(e, MOXI_E_FORMAT, "matrix %u, chunk %u: a dense chunk has only a values_array of the right length (D10.3)", i, k);
            } else {
                const moxi_array_info *idx = mx_arr(m, c->indices_array);
                const moxi_array_info *off = mx_arr(m, c->offsets_array);
                if (off == NULL || off->type != MOXI_UINT64 || off->logical != MOXI_L_NONE ||
                    off->null_count != 0 || off->length != c->row_count + 1)
                    return mx_fail(e, MOXI_E_FORMAT, "matrix %u, chunk %u: offsets_array must be a complete uint64 array of row_count + 1 (D10.3)", i, k);
                if (idx == NULL || idx->type != MOXI_UINT32 || idx->logical != MOXI_L_NONE || idx->null_count != 0)
                    return mx_fail(e, MOXI_E_FORMAT, "matrix %u, chunk %u: indices_array must be a complete uint32 array (D10.3)", i, k);
                if (val == NULL) {
                    if (x->elem_type != MOXI_BOOL)
                        return mx_fail(e, MOXI_E_FORMAT, "matrix %u, chunk %u: only a bool matrix may omit values_array (D10.3)", i, k);
                } else if (val->length != idx->length) {
                    return mx_fail(e, MOXI_E_FORMAT, "matrix %u, chunk %u: values and indices differ in length (D10.3)", i, k);
                } else if (val->validity_block != MOXI_NONE || val->null_count != 0) {
                    return mx_fail(e, MOXI_E_FORMAT, "matrix %u, chunk %u: the values_array of a sparse matrix has a validity bitmap (D10.2)", i, k);
                }
                want = idx->length;
            }
            if (!mx_add(stored, want, &stored))
                return mx_fail(e, MOXI_E_FORMAT, "matrix %u: size overflow", i);
            row += c->row_count;
        }
        if (row != x->n_rows)
            return mx_fail(e, MOXI_E_FORMAT, "matrix %u: the chunks do not cover every row (D10.3)", i);
        if (stored != x->n_stored)
            return mx_fail(e, MOXI_E_FORMAT, "matrix %u: n_stored does not match the chunks (D10.1)", i);
    }
    if (next_chunk != m->n_chunks)
        return mx_fail(e, MOXI_E_FORMAT, "CHUNK has %u records but the matrices have %u chunks (D10.1)", m->n_chunks, next_chunk);
    return MOXI_OK;
}

static int mx_check_fields(const mx_model *m, mx_key *keys, mx_err *e)
{
    uint32_t i;
    int rc, have_history = 0;
    uint64_t history_len = 0, dup;
    for (i = 0; i < m->n_fields; i++) {
        const moxi_field *f = &m->fields[i];
        const moxi_array_info *a = mx_arr(m, f->array);
        uint64_t len = 0;
        if ((rc = mx_check_name(f->name, e, "field", i)) != MOXI_OK) return rc;
        if (a == NULL) return mx_fail(e, MOXI_E_FORMAT, "field %u: array out of range (D9.1)", i);
        if (f->owner_type == MOXI_OWNER_HISTORY) {
            if (f->owner != 0) return mx_fail(e, MOXI_E_FORMAT, "field %u: a history field has owner 0 (D9.2)", i);
            if (!have_history) {
                have_history = 1;
                history_len = a->length;
            }
            len = history_len;
        } else if (f->owner_type != MOXI_OWNER_AXIS && f->owner_type != MOXI_OWNER_MATRIX_ROWS &&
                   f->owner_type != MOXI_OWNER_MATRIX_COLS) {
            if (f->owner_type > MOXI_OWNER_HISTORY)
                return mx_fail(e, MOXI_E_UNSUPPORTED, "field %u: unknown owner code %u (D1)", i, f->owner_type);
            return mx_fail(e, MOXI_E_FORMAT, "field %u: owner code %u cannot own fields (D9.2)", i, f->owner_type);
        } else if (!mx_owner_length(m, f->owner_type, f->owner, &len)) {
            return mx_fail(e, MOXI_E_FORMAT, "field %u: owner out of range (D9.2)", i);
        }
        if (a->length != len)
            return mx_fail(e, MOXI_E_FORMAT, "field %u: its length differs from its owner's (D9.3)", i);
        if (f->reason_array != MOXI_NONE) {
            const moxi_array_info *r = mx_arr(m, f->reason_array);
            if (r == NULL || r->logical != MOXI_L_ENUM || r->length != a->length)
                return mx_fail(e, MOXI_E_FORMAT, "field %u: reason_array must be an enum array of the same length (D9.4)", i);
        }
        if (i > 0) {
            const moxi_field *p = &m->fields[i - 1];
            if (p->owner_type > f->owner_type || (p->owner_type == f->owner_type && p->owner > f->owner))
                return mx_fail(e, MOXI_E_FORMAT, "field %u: the FIELD table is not sorted by owner (D9.3)", i);
        }
        keys[i].group = ((uint64_t)f->owner_type << 32) | f->owner;
        keys[i].ptr = f->name.ptr;
        keys[i].len = f->name.len;
    }
    dup = mx_same_keys(keys, m->n_fields, mx_field_key_cmp);
    if (dup > 0)
        return mx_fail(e, MOXI_E_FORMAT, "two fields of one owner have the same name%s, `%.*s` (D2.1)",
                       mx_key_cmp(&keys[dup - 1], &keys[dup]) == 0 ? "" : " but for letter case", mx_cut_n(keys[dup].ptr, keys[dup].len, 60), keys[dup].ptr);
    return MOXI_OK;
}

static int mx_check_trees(const mx_model *m, mx_err *e)
{
    uint32_t i;
    int rc;
    for (i = 0; i < m->n_trees; i++) {
        const moxi_tree *t = &m->trees[i];
        const moxi_array_info *a;
        uint64_t n, internal;
        if ((rc = mx_check_name(t->name, e, "tree", i)) != MOXI_OK) return rc;
        if (t->axis >= m->n_axes) return mx_fail(e, MOXI_E_FORMAT, "tree %u: axis out of range (D11.1)", i);
        if ((t->flags & ~MOXI_TREE_ROOTED) != 0)
            return mx_fail(e, MOXI_E_UNSUPPORTED, "tree %u: unknown flag bits (D1)", i);
        n = m->axes[t->axis].length;
        if (t->n_nodes < n)
            return mx_fail(e, MOXI_E_FORMAT, "tree %u: n_nodes is less than the axis length (D11.2)", i);
        if (t->n_nodes > MX_MAX_ENTRIES)
            return mx_fail(e, MOXI_E_FORMAT, "tree %u: it has more than 2^32 - 2 nodes (D11.2)", i);
        internal = t->n_nodes - n;
        a = mx_arr(m, t->parent_array);
        if (a == NULL || a->type != MOXI_UINT32 || a->logical != MOXI_L_NONE || a->null_count != 0 || a->length != t->n_nodes)
            return mx_fail(e, MOXI_E_FORMAT, "tree %u: parent_array must be a complete uint32 array of n_nodes (D11.2)", i);
        if (t->length_array != MOXI_NONE) {
            a = mx_arr(m, t->length_array);
            if (a == NULL || a->type != MOXI_FLOAT64 || a->logical != MOXI_L_NONE || a->length != t->n_nodes)
                return mx_fail(e, MOXI_E_FORMAT, "tree %u: length_array must be a float64 array of n_nodes (D11.3)", i);
        }
        if (t->label_array != MOXI_NONE) {
            a = mx_arr(m, t->label_array);
            if (a == NULL || a->type != MOXI_STRING || a->logical != MOXI_L_NONE || a->length != internal)
                return mx_fail(e, MOXI_E_FORMAT, "tree %u: label_array must be a string array, one per internal node (D11.3)", i);
        }
        if (t->support_array != MOXI_NONE) {
            a = mx_arr(m, t->support_array);
            if (a == NULL || a->type != MOXI_FLOAT64 || a->logical != MOXI_L_NONE || a->length != internal)
                return mx_fail(e, MOXI_E_FORMAT, "tree %u: support_array must be a float64 array, one per internal node (D11.3)", i);
        }
    }
    return MOXI_OK;
}

static int mx_check_hierarchies(const mx_model *m, mx_key *level_keys, mx_err *e)
{
    uint32_t i, k, next_level = 0;
    int rc;
    for (i = 0; i < m->n_hiers; i++) {
        const moxi_hierarchy *h = &m->hiers[i];
        if ((rc = mx_check_name(h->name, e, "hierarchy", i)) != MOXI_OK) return rc;
        if (h->axis >= m->n_axes) return mx_fail(e, MOXI_E_FORMAT, "hierarchy %u: axis out of range (D12)", i);
        if (h->n_levels == 0) return mx_fail(e, MOXI_E_FORMAT, "hierarchy %u: it has no levels (D12)", i);
        if (h->first_level != next_level || h->n_levels > m->n_levels - next_level)
            return mx_fail(e, MOXI_E_FORMAT, "hierarchy %u: its levels must follow those of the hierarchy before it (D12)", i);
        for (k = 0; k < h->n_levels; k++) {
            const moxi_level *lv = &m->levels[next_level + k];
            const moxi_field *f;
            const moxi_array_info *a;
            if (lv->field >= m->n_fields)
                return mx_fail(e, MOXI_E_FORMAT, "hierarchy %u, level %u: field out of range (D12)", i, k);
            f = &m->fields[lv->field];
            a = &m->arrays[f->array];
            if (f->owner_type != MOXI_OWNER_AXIS || f->owner != h->axis)
                return mx_fail(e, MOXI_E_FORMAT, "hierarchy %u, level %u: the field belongs to another owner (D12)", i, k);
            if (!(a->type == MOXI_STRING && a->logical == MOXI_L_NONE) && a->logical != MOXI_L_ENUM)
                return mx_fail(e, MOXI_E_FORMAT, "hierarchy %u, level %u: a level must be a string or enum field (D12)", i, k);
            if (lv->confidence_field != MOXI_NONE) {
                const moxi_field *cf;
                if (lv->confidence_field >= m->n_fields)
                    return mx_fail(e, MOXI_E_FORMAT, "hierarchy %u, level %u: confidence_field out of range (D12)", i, k);
                cf = &m->fields[lv->confidence_field];
                a = &m->arrays[cf->array];
                if (cf->owner_type != MOXI_OWNER_AXIS || cf->owner != h->axis || !mx_is_numeric(a->type) ||
                    a->logical != MOXI_L_NONE)
                    return mx_fail(e, MOXI_E_FORMAT, "hierarchy %u, level %u: confidence_field must be a numeric field on the same axis (D12)", i, k);
            }
            /* The level's field number, as bytes, is the key for the "once
             * per hierarchy" rule. */
            level_keys[next_level + k].group = i;
            level_keys[next_level + k].ptr = (const char *)&lv->field;
            level_keys[next_level + k].len = (uint32_t)sizeof lv->field;
        }
        next_level += h->n_levels;
    }
    if (next_level != m->n_levels)
        return mx_fail(e, MOXI_E_FORMAT, "LEVEL has %u records but the hierarchies have %u levels (D12)", m->n_levels, next_level);
    if (mx_same_keys(level_keys, m->n_levels, mx_key_cmp) > 0)
        return mx_fail(e, MOXI_E_FORMAT, "a field appears twice in one hierarchy (D12)");
    return MOXI_OK;
}

static int mx_check_attrs(const mx_model *m, mx_err *e)
{
    static const char *const owner_names[6] = {"file", "axis", "field", "matrix", "tree", "hierarchy"};
    uint32_t i;
    for (i = 0; i < m->n_attrs; i++) {
        const moxi_attr *t = &m->attrs[i];
        const moxi_array_info *a = mx_arr(m, t->array);
        uint32_t limit;
        if (t->owner_type > MOXI_OWNER_HISTORY)
            return mx_fail(e, MOXI_E_UNSUPPORTED, "attribute %u: unknown owner code %u (D1)", i, t->owner_type);
        if (t->owner_type > MOXI_OWNER_HIERARCHY)
            return mx_fail(e, MOXI_E_FORMAT, "attribute %u: owner code %u cannot own attributes (D9.2)", i, t->owner_type);
        switch (t->owner_type) {
        case MOXI_OWNER_FILE: limit = 1; break;
        case MOXI_OWNER_AXIS: limit = m->n_axes; break;
        case MOXI_OWNER_FIELD: limit = m->n_fields; break;
        case MOXI_OWNER_MATRIX: limit = m->n_matrices; break;
        case MOXI_OWNER_TREE: limit = m->n_trees; break;
        default: limit = m->n_hiers; break;
        }
        if (t->owner >= limit)
            return mx_fail(e, MOXI_E_FORMAT, "attribute %u: its %s owner is out of range (D13)", i, owner_names[t->owner_type]);
        if ((t->flags & ~MOXI_ATTR_SCALAR) != 0)
            return mx_fail(e, MOXI_E_UNSUPPORTED, "attribute %u: unknown flag bits (D1)", i);
        if (a == NULL) return mx_fail(e, MOXI_E_FORMAT, "attribute %u: array out of range (D13)", i);
        if ((t->flags & MOXI_ATTR_SCALAR) != 0 && a->length != 1)
            return mx_fail(e, MOXI_E_FORMAT, "attribute %u: a scalar value must have length 1 (D13)", i);
        if (t->key.len == 0) return mx_fail(e, MOXI_E_FORMAT, "attribute %u: the key is empty (D13)", i);
        if (!mx_utf8_ok((const uint8_t *)t->key.ptr, t->key.len))
            return mx_fail(e, MOXI_E_FORMAT, "attribute %u: the key is not valid UTF-8 (D2)", i);
        if (mx_has_control(t->key)) return mx_fail(e, MOXI_E_FORMAT, "attribute %u: the key has a control character (D13)", i);
        if (i > 0) {
            const moxi_attr *p = &m->attrs[i - 1];
            int c = p->owner_type != t->owner_type ? (p->owner_type < t->owner_type ? -1 : 1)
                    : p->owner != t->owner ? (p->owner < t->owner ? -1 : 1)
                    : mx_str_cmp(p->key.ptr, p->key.len, t->key.ptr, t->key.len);
            if (c > 0) return mx_fail(e, MOXI_E_FORMAT, "attribute %u: the ATTR table is not sorted (D13)", i);
            if (c == 0) return mx_fail(e, MOXI_E_FORMAT, "attribute %u: the key is repeated for one owner (D13)", i);
        }
    }
    return MOXI_OK;
}

/* The number of the first record of a sorted table that is not before (type,
 * owner). KIND is fields or attrs. */
#define MX_LOWER(NAME, REC)                                                              \
    static uint32_t NAME(const REC *t, uint32_t n, uint8_t owner_type, uint32_t owner)   \
    {                                                                                    \
        uint32_t lo = 0, hi = n;                                                         \
        while (lo < hi) {                                                                \
            uint32_t mid = lo + (hi - lo) / 2;                                           \
            if (t[mid].owner_type < owner_type || (t[mid].owner_type == owner_type && t[mid].owner < owner)) \
                lo = mid + 1;                                                            \
            else hi = mid;                                                               \
        }                                                                                \
        return lo;                                                                       \
    }
MX_LOWER(mx_first_field, moxi_field)
MX_LOWER(mx_first_attr, moxi_attr)
#undef MX_LOWER

static uint32_t mx_find_attr(const mx_model *m, uint8_t owner_type, uint32_t owner, const char *key, size_t len)
{
    uint32_t i;
    for (i = mx_first_attr(m->attrs, m->n_attrs, owner_type, owner);
         i < m->n_attrs && m->attrs[i].owner_type == owner_type && m->attrs[i].owner == owner; i++)
        if (mx_str_eq(m->attrs[i].key, key, len)) return i;
    return MOXI_NONE;
}

static uint32_t mx_find_field(const mx_model *m, uint8_t owner_type, uint32_t owner, const char *name, size_t len)
{
    uint32_t i;
    for (i = mx_first_field(m->fields, m->n_fields, owner_type, owner);
         i < m->n_fields && m->fields[i].owner_type == owner_type && m->fields[i].owner == owner; i++)
        if (mx_str_eq(m->fields[i].name, name, len)) return i;
    return MOXI_NONE;
}

/* Every file has the attributes `file_written` and `file_writer`, with a value (spec D15.1).
 * That the text is not empty is checked where array data is read. */
static int mx_check_identity(const mx_model *m, mx_err *e)
{
    static const char *const keys[2] = {"file_writer", "file_written"};
    uint32_t k;
    for (k = 0; k < 2; k++) {
        const uint32_t no = mx_find_attr(m, MOXI_OWNER_FILE, 0, keys[k], strlen(keys[k]));
        if (no == MOXI_NONE) return mx_fail(e, MOXI_E_FORMAT, "the file has no `%s` attribute (D15.1)", keys[k]);
        if (m->arrays[m->attrs[no].array].null_count != 0) return mx_fail(e, MOXI_E_FORMAT, "`%s` is a missing value (D15.1)", keys[k]);
    }
    return MOXI_OK;
}

/* Is an array of the type that a registered key has? The words are those of moxi_key.type. */
static int mx_has_type(const moxi_array_info *a, const char *type)
{
    if (strcmp(type, "time") == 0) return a->logical == MOXI_L_DATE || a->logical == MOXI_L_DATETIME;
    if (strcmp(type, "datetime") == 0) return a->logical == MOXI_L_DATETIME;
    return a->logical == MOXI_L_NONE && (strcmp(type, "number") == 0 ? mx_is_numeric(a->type) : a->type == MOXI_STRING);
}

static const char *mx_type_in_words(const moxi_array_info *a)
{
    static const char *const logical[] = {NULL, "enum", "date", "datetime", "ref"};
    return a->logical != MOXI_L_NONE ? logical[a->logical] : moxi_type_name(a->type);
}

/* A key that the format registers for this kind of owner has the type that it is registered
 * with, and is one value or a sequence as listed there (spec D13.1). */
static int mx_check_key_types(const mx_model *m, mx_err *e)
{
    static const char *const owners[6] = {"file", "axis", "field", "matrix", "tree", "hierarchy"};
    uint32_t i;
    for (i = 0; i < m->n_attrs; i++) {
        const moxi_attr *t = &m->attrs[i];
        const moxi_array_info *a = &m->arrays[t->array];
        const moxi_key *k = moxi_key_info(t->owner_type, t->key.ptr, t->key.len);
        const int scalar = (t->flags & MOXI_ATTR_SCALAR) != 0;
        char owner[32];
        if (k == NULL || (scalar == (strcmp(k->type, "strings") != 0) && mx_has_type(a, k->type))) continue;
        if (t->owner_type == MOXI_OWNER_FILE) strcpy(owner, "the file");
        else snprintf(owner, sizeof owner, "%s %u", owners[t->owner_type], t->owner);
        return mx_fail(e, MOXI_E_FORMAT, "`%s` of %s must be %s, and is %s of type %s (D13.1)", k->key, owner,
                       strcmp(k->type, "strings") == 0 ? "a sequence of strings" : strcmp(k->type, "time") == 0 ? "one date or datetime"
                       : strcmp(k->type, "string") == 0 ? "one string" : strcmp(k->type, "number") == 0 ? "one number" : "one datetime",
                       scalar ? "one value" : "a sequence", mx_type_in_words(a));
    }
    return MOXI_OK;
}

/* Is a column of the history of the type that its name is registered with? "strings" is a list
 * of strings in every row. */
static int mx_column_fits(const moxi_array_info *arrays, const moxi_array_info *a, const char *type)
{
    if (strcmp(type, "strings") != 0) return mx_has_type(a, type);
    return a->type == MOXI_LIST && mx_has_type(&arrays[a->child_array], "string");
}

/* The columns of the history with registered names have their types (spec D14). */
static int mx_check_history(const mx_model *m, mx_err *e)
{
    uint32_t i, j;
    for (i = mx_first_field(m->fields, m->n_fields, MOXI_OWNER_HISTORY, 0); i < m->n_fields; i++) { /* the last code of all */
        const moxi_field *f = &m->fields[i];
        const moxi_array_info *a = &m->arrays[f->array];
        const moxi_key *k = moxi_key_info(MOXI_OWNER_HISTORY, f->name.ptr, f->name.len), *like;
        for (j = 0; k == NULL && (like = moxi_key_at(MOXI_OWNER_HISTORY, j)) != NULL; j++)
            if (moxi_same_name(f->name.ptr, f->name.len, like->key, strlen(like->key)))
                return mx_fail(e, MOXI_E_FORMAT, "the history has a column `%.*s`, which is the registered name `%s` but for letter case (D14)", (int)f->name.len, f->name.ptr, like->key);
        if (k == NULL || mx_column_fits(m->arrays, a, k->type)) continue;
        return mx_fail(e, MOXI_E_FORMAT, "the column `%s` of the history must have the type %s, and has the type %s%s (D14)", k->key,
                       strcmp(k->type, "strings") == 0 ? "list of string" : k->type, a->type == MOXI_LIST ? "list of " : "",
                       mx_type_in_words(a->type == MOXI_LIST ? &m->arrays[a->child_array] : a));
    }
    return MOXI_OK;
}

/* `run_date` as a field on one side of a matrix is a date or datetime, and
 * the matrix does not also have it as an attribute (spec D15.3). */
static int mx_check_run_date(const mx_model *m, mx_err *e)
{
    uint32_t i;
    for (i = 0; i < m->n_fields; i++) {
        const moxi_field *f = &m->fields[i];
        uint8_t logical;
        if ((f->owner_type != MOXI_OWNER_MATRIX_ROWS && f->owner_type != MOXI_OWNER_MATRIX_COLS) ||
            !mx_str_eq(f->name, "run_date", 8))
            continue;
        logical = m->arrays[f->array].logical;
        if (logical != MOXI_L_DATE && logical != MOXI_L_DATETIME)
            return mx_fail(e, MOXI_E_FORMAT, "field %u: a `run_date` field must be a date or datetime (D15.3)", i);
        if (mx_find_attr(m, MOXI_OWNER_MATRIX, f->owner, "run_date", 8) != MOXI_NONE)
            return mx_fail(e, MOXI_E_FORMAT, "matrix %u has `run_date` both as an attribute and as a field (D15.3)", f->owner);
    }
    return MOXI_OK;
}

/* ---- the attribute that names an object: `default` (D15.2) */

/* That it is one string has been checked (mx_check_key_types). The rule here needs the text
 * of the attribute, which is in an array. The reader and the writer get at those in different
 * ways, and share the rule: `read` makes a copy of the one string that an array holds. */
typedef struct mx_texts {
    int (*read)(void *ctx, uint32_t array_no, moxi_str *out, mx_err *e);
    void *ctx;
    const moxi_allocator *al;
} mx_texts;

/* A copy, never NULL when it is there; mx_free frees it. */
static int mx_copy_str(const moxi_allocator *al, moxi_str s, moxi_str *out, mx_err *e)
{
    char *p = (char *)mx_alloc(al, s.len);
    if (p == NULL) return mx_fail(e, MOXI_E_NOMEM, "out of memory");
    if (s.len > 0) memcpy(p, s.ptr, s.len);
    out->ptr = p;
    out->len = s.len;
    return MOXI_OK;
}

/* The matrix that the attribute `default` names; without the attribute, MOXI_NONE. */
static int mx_named_matrix(const mx_model *m, const mx_texts *t, uint32_t *matrix_no, mx_err *e)
{
    const uint32_t no = mx_find_attr(m, MOXI_OWNER_FILE, 0, "default", 7);
    const moxi_array_info *a;
    moxi_str name;
    uint32_t i;
    int rc;
    *matrix_no = MOXI_NONE;
    if (no == MOXI_NONE) return MOXI_OK;
    a = &m->arrays[m->attrs[no].array];
    if (a->null_count != 0) return mx_fail(e, MOXI_E_FORMAT, "the `default` attribute is a missing value (D15.2)");
    if ((rc = t->read(t->ctx, m->attrs[no].array, &name, e)) != MOXI_OK) return rc;
    for (i = 0; i < m->n_matrices && *matrix_no == MOXI_NONE; i++)
        if (mx_str_eq(m->matrices[i].name, name.ptr, name.len)) *matrix_no = i;
    mx_free(t->al, (void *)name.ptr);
    if (*matrix_no == MOXI_NONE) return mx_fail(e, MOXI_E_FORMAT, "the `default` attribute names a matrix that does not exist (D15.2)");
    return MOXI_OK;
}

/* Marks one use of block or array `no`. Returns 0 when it is the second. */
static int mx_use(uint8_t *used, uint32_t no)
{
    if (no == MOXI_NONE) return 1;
    if (MOXI_BIT(used, no)) return 0;
    used[no >> 3] |= (uint8_t)(1u << (no & 7));
    return 1;
}

/* No block and no array is used twice (spec D7.1), so that what a file decodes
 * to is no more than the sum of its decoded sizes. All numbers have been
 * checked before. */
static int mx_check_used_once(const mx_model *m, const moxi_allocator *al, mx_err *e)
{
    uint8_t *used = (uint8_t *)mx_calloc(al, mx_bitmap_bytes(m->n_blocks), 1);
    uint32_t i;
    int ok = 1;
    if (used == NULL) return mx_fail(e, MOXI_E_NOMEM, "out of memory");
    for (i = 0; i < m->n_arrays && ok; i++) {
        const moxi_array_info *a = &m->arrays[i];
        ok = mx_use(used, a->validity_block) && mx_use(used, a->data_block) && mx_use(used, a->extra_block);
    }
    mx_free(al, used);
    if (!ok) return mx_fail(e, MOXI_E_FORMAT, "array %u: it has a block that is used before (D7.1)", i - 1);
    used = (uint8_t *)mx_calloc(al, mx_bitmap_bytes(m->n_arrays), 1);
    if (used == NULL) return mx_fail(e, MOXI_E_NOMEM, "out of memory");
#define MX_USE_ALL(N, WHAT, TEST)                                                                                  \
    for (i = 0; i < m->N && ok; i++)                                                                               \
        if (!(TEST)) ok = mx_fail(e, MOXI_E_FORMAT, "%s %u: it has an array that is used elsewhere (D7.1)", WHAT, i) == MOXI_OK
    MX_USE_ALL(n_arrays, "array", mx_use(used, m->arrays[i].child_array));
    MX_USE_ALL(n_axes, "axis", mx_use(used, m->axes[i].ids_array));
    MX_USE_ALL(n_fields, "field", mx_use(used, m->fields[i].array) && mx_use(used, m->fields[i].reason_array));
    MX_USE_ALL(n_matrices, "matrix", mx_use(used, m->matrices[i].row_map) &&
               ((m->matrices[i].flags & MOXI_MATRIX_SYMMETRIC) != 0 || mx_use(used, m->matrices[i].col_map)));
    MX_USE_ALL(n_chunks, "chunk", mx_use(used, m->chunks[i].values_array) && mx_use(used, m->chunks[i].indices_array) &&
               mx_use(used, m->chunks[i].offsets_array));
    MX_USE_ALL(n_trees, "tree", mx_use(used, m->trees[i].parent_array) && mx_use(used, m->trees[i].length_array) &&
               mx_use(used, m->trees[i].label_array) && mx_use(used, m->trees[i].support_array));
    MX_USE_ALL(n_attrs, "attribute", mx_use(used, m->attrs[i].array));
#undef MX_USE_ALL
    mx_free(al, used);
    return ok ? MOXI_OK : MOXI_E_FORMAT;
}

/* Every rule that can be checked from the directory alone. Every record of
 * every table is checked, whether or not another record refers to it, so that
 * a record number taken from any record can be used as an index afterwards.
 * CHUNK and LEVEL records are checked through the matrix or hierarchy that
 * owns them, and there are none without an owner. */
static int mx_check_model(const mx_model *m, const moxi_allocator *al, mx_err *e)
{
    uint64_t nkeys = (uint64_t)m->n_axes + m->n_matrices + m->n_trees + m->n_hiers;
    mx_key *keys, *level_keys;
    int rc;
    if (m->n_fields > nkeys) nkeys = m->n_fields;
    keys = (mx_key *)mx_calloc(al, nkeys, sizeof *keys);
    level_keys = (mx_key *)mx_calloc(al, m->n_levels, sizeof *level_keys);
    if (keys == NULL || level_keys == NULL) {
        rc = mx_fail(e, MOXI_E_NOMEM, "out of memory");
    } else {
        rc = m->memory ? MOXI_OK : mx_check_blocks(m, al, e);
        if (rc == MOXI_OK) rc = mx_check_arrays(m, e);
        if (rc == MOXI_OK) rc = mx_check_axes(m, e);
        if (rc == MOXI_OK) rc = mx_check_matrices(m, e);
        if (rc == MOXI_OK) rc = mx_check_fields(m, keys, e);
        if (rc == MOXI_OK) rc = mx_check_trees(m, e);
        if (rc == MOXI_OK) rc = mx_check_hierarchies(m, level_keys, e);
        if (rc == MOXI_OK) rc = mx_check_names(m, keys, e);
        if (rc == MOXI_OK) rc = mx_check_attrs(m, e);
        if (rc == MOXI_OK) rc = mx_check_key_types(m, e);
        if (rc == MOXI_OK) rc = mx_check_history(m, e);
        if (rc == MOXI_OK && !m->memory) rc = mx_check_identity(m, e);
        if (rc == MOXI_OK) rc = mx_check_run_date(m, e);
        if (rc == MOXI_OK && !m->memory) rc = mx_check_used_once(m, al, e);
    }
    mx_free(al, keys);
    mx_free(al, level_keys);
    return rc;
}

/* ======================================================================== */
/*  Array contents                                                           */
/* ======================================================================== */

static uint64_t mx_popcount_bits(const uint8_t *bitmap, uint64_t nbits)
{
    uint64_t i, n = 0, bytes = nbits / 8;
    for (i = 0; i < bytes; i++) {
        uint8_t b = bitmap[i];
        while (b != 0) {
            n += b & 1u;
            b >>= 1;
        }
    }
    for (i = bytes * 8; i < nbits; i++) n += MOXI_BIT(bitmap, i);
    return n;
}

static int mx_bitmap_tail_clear(const uint8_t *bitmap, uint64_t nbits)
{
    if (nbits % 8 == 0) return 1;
    return (bitmap[nbits / 8] >> (nbits % 8)) == 0;
}

/* An enum code or the number of an axis entry. */
static uint32_t mx_load_code(const void *data, uint8_t type, uint64_t i)
{
    switch (type) {
    case MOXI_UINT8: return ((const uint8_t *)data)[i];
    case MOXI_UINT16: return ((const uint16_t *)data)[i];
    default: return ((const uint32_t *)data)[i];
    }
}

/* Checks decoded buffers against the rules for their type (D7.2 to D7.4).
 * child_length is the length of the child array, when there is one;
 * ref_length is the length of the axis a ref points into. */
static int mx_check_content(const moxi_array_info *a, const uint8_t *validity, const void *data,
                            const uint8_t *extra, uint64_t extra_size, uint64_t child_length,
                            uint64_t ref_length, mx_err *e)
{
    uint64_t i, n = a->length;
    if (validity != NULL) {
        if (!mx_bitmap_tail_clear(validity, n))
            return mx_fail(e, MOXI_E_FORMAT, "unused bits of the validity bitmap are set (D2)");
        if (n - mx_popcount_bits(validity, n) != a->null_count)
            return mx_fail(e, MOXI_E_FORMAT, "null_count does not match the validity bitmap (D7.3)");
    }
    if (a->type == MOXI_BOOL) {
        const uint8_t *bits = (const uint8_t *)data;
        if (!mx_bitmap_tail_clear(bits, n))
            return mx_fail(e, MOXI_E_FORMAT, "unused bits of a bool array are set (D2)");
        if (validity != NULL && a->null_count > 0) {
            uint64_t bytes = mx_bitmap_bytes(n);
            for (i = 0; i < bytes; i++)
                if ((bits[i] & (uint8_t)~validity[i]) != 0)
                    return mx_fail(e, MOXI_E_FORMAT, "data under a missing element is not zero (D7.3)");
        }
        return MOXI_OK;
    }
    if (a->type == MOXI_STRING || a->type == MOXI_LIST) {
        const uint64_t *off = (const uint64_t *)data;
        uint64_t end = a->type == MOXI_STRING ? extra_size : child_length;
        if (off[0] != 0) return mx_fail(e, MOXI_E_FORMAT, "the first offset is not zero (D7.2)");
        for (i = 0; i < n; i++) {
            if (off[i + 1] < off[i]) return mx_fail(e, MOXI_E_FORMAT, "offsets decrease at element %" PRIu64 " (D7.2)", MX_U(i));
            if (off[i + 1] > end) return mx_fail(e, MOXI_E_FORMAT, "an offset runs past the end at element %" PRIu64 " (D7.2)", MX_U(i));
            if (validity != NULL && !MOXI_BIT(validity, i) && off[i + 1] != off[i])
                return mx_fail(e, MOXI_E_FORMAT, "missing element %" PRIu64 " is not empty (D7.3)", MX_U(i));
            if (a->type == MOXI_STRING && off[i + 1] > off[i] && !mx_utf8_ok(extra + off[i], off[i + 1] - off[i]))
                return mx_fail(e, MOXI_E_FORMAT, "element %" PRIu64 " is not valid UTF-8 without zero bytes (D2)", MX_U(i));
        }
        if (off[n] != end) return mx_fail(e, MOXI_E_FORMAT, "the last offset does not match the data it indexes (D7.2)");
        return MOXI_OK;
    }
    /* numbers */
    if (validity != NULL && a->null_count > 0) {
        unsigned s = mx_elem_size(a->type), k;
        const uint8_t *p = (const uint8_t *)data;
        for (i = 0; i < n; i++) {
            if (MOXI_BIT(validity, i)) continue;
            for (k = 0; k < s; k++)
                if (p[i * s + k] != 0)
                    return mx_fail(e, MOXI_E_FORMAT, "data under missing element %" PRIu64 " is not zero (D7.3)", MX_U(i));
        }
    }
    if (a->logical == MOXI_L_ENUM || a->logical == MOXI_L_REF) {
        uint64_t limit = a->logical == MOXI_L_ENUM ? child_length : ref_length;
        for (i = 0; i < n; i++) {
            if (validity != NULL && !MOXI_BIT(validity, i)) continue;
            if (mx_load_code(data, a->type, i) >= limit)
                return mx_fail(e, MOXI_E_FORMAT, "element %" PRIu64 " is out of range for its %s (D7.4)", MX_U(i),
                               a->logical == MOXI_L_ENUM ? "levels" : "axis");
        }
    }
    return MOXI_OK;
}

/* ======================================================================== */
/*  Numbers of any type                                                      */
/* ======================================================================== */

/* Whatever turns numbers of one type into another goes through these few
 * functions, a run of elements at a time: mx_load widens them to int64, uint64
 * or double, so that no digit is lost, and mx_store narrows them again and
 * finds those that do not fit. The reader takes the elements of arrays through
 * them and the writer those of its caller. */
#define MX_RUN 256

enum { MX_SIGNED, MX_UNSIGNED, MX_REAL };

typedef union mx_numbers {
    int64_t s[MX_RUN];
    uint64_t u[MX_RUN];
    double d[MX_RUN];
    float f[MX_RUN];
} mx_numbers;

typedef struct mx_run {
    mx_numbers v;
    int kind; /* which member of v holds the numbers */
    uint8_t ok[MX_RUN]; /* 0: missing */
} mx_run;

/* Where the elements of a run are: element i is number list[base + i], or
 * base + i * step without a list. MX_SKIP is nowhere. */
typedef struct mx_place {
    uint64_t base, step;
    const uint64_t *list;
} mx_place;
#define MX_AT(p, i) ((p).list != NULL ? (p).list[(p).base + (i)] : (p).base + (i) * (p).step)
#define MX_SKIP UINT64_MAX

static mx_place mx_from(uint64_t base, uint64_t step)
{
    mx_place p;
    p.base = base;
    p.step = step;
    p.list = NULL;
    return p;
}

static mx_place mx_listed(const uint64_t *list, uint64_t base)
{
    mx_place p = mx_from(base, 1);
    p.list = list;
    return p;
}

static int mx_kind(uint8_t type)
{
    return type >= MOXI_INT8 && type <= MOXI_INT64 ? MX_SIGNED : type == MOXI_FLOAT32 || type == MOXI_FLOAT64 ? MX_REAL : MX_UNSIGNED;
}

/* Conversion of a double that is a whole number of that range. */
static int mx_double_to_i64(double v, int64_t *out)
{
    if (!(v >= -9223372036854775808.0 && v < 9223372036854775808.0)) return 0;
    *out = (int64_t)v;
    return (double)*out == v;
}

static int mx_double_to_u64(double v, uint64_t *out)
{
    if (!(v >= 0.0 && v < 18446744073709551616.0)) return 0;
    *out = (uint64_t)v;
    return (double)*out == v;
}

static uint64_t mx_double_bits(double v)
{
    uint64_t b;
    memcpy(&b, &v, sizeof b);
    return b;
}

static int mx_negative_zero(double v) { return mx_double_bits(v) == (uint64_t)1 << 63; }

static double mx_plain_nan(void)
{
    const uint64_t b = (uint64_t)0x7FF8 << 48;
    double v;
    memcpy(&v, &b, sizeof v);
    return v;
}

/* Reads n elements, at most MX_RUN. The type is MOXI_BOOL to MOXI_FLOAT64. */
static void mx_load(const moxi_values *x, mx_place p, uint64_t n, mx_run *r)
{
    uint64_t i;
    r->kind = mx_kind(x->type);
#define MX_LOAD(T, M)                                              \
    {                                                              \
        const T *from = (const T *)x->data;                        \
        for (i = 0; i < n; i++) r->v.M[i] = from[MX_AT(p, i)];     \
    }                                                              \
    break
    switch (x->type) {
    case MOXI_INT8: MX_LOAD(int8_t, s);
    case MOXI_INT16: MX_LOAD(int16_t, s);
    case MOXI_INT32: MX_LOAD(int32_t, s);
    case MOXI_INT64: MX_LOAD(int64_t, s);
    case MOXI_UINT8: MX_LOAD(uint8_t, u);
    case MOXI_UINT16: MX_LOAD(uint16_t, u);
    case MOXI_UINT32: MX_LOAD(uint32_t, u);
    case MOXI_UINT64: MX_LOAD(uint64_t, u);
    case MOXI_FLOAT32: MX_LOAD(float, d);
    case MOXI_FLOAT64: MX_LOAD(double, d);
    default:
        for (i = 0; i < n; i++) r->v.u[i] = MOXI_BIT((const uint8_t *)x->data, MX_AT(p, i));
        break;
    }
#undef MX_LOAD
    memset(r->ok, 1, (size_t)n);
    if (x->validity != NULL)
        for (i = 0; i < n; i++) r->ok[i] = (uint8_t)MOXI_BIT(x->validity, MX_AT(p, i));
    if (x->missing != NULL) {
        mx_run one;
        moxi_values m;
        memset(&m, 0, sizeof m);
        m.data = x->missing;
        m.type = x->type;
        mx_load(&m, mx_from(0, 1), 1, &one);
        for (i = 0; i < n; i++)
            if (r->kind != MX_REAL ? r->v.u[i] == one.v.u[0]
                : one.v.d[0] == one.v.d[0] ? r->v.d[i] == one.v.d[0]
                : r->v.d[i] != r->v.d[i] &&
                  (x->type == MOXI_FLOAT32 || (uint32_t)mx_double_bits(r->v.d[i]) == (uint32_t)mx_double_bits(one.v.d[0])))
                r->ok[i] = 0;
    }
}

/* Is element i of a run zero? For those that are not missing. */
static int mx_zero(const mx_run *r, uint64_t i) { return r->kind == MX_REAL ? r->v.d[i] == 0.0 : r->v.u[i] == 0; }

/* Writes a run as elements of `type`; into a bitmap, for MOXI_BOOL, that is all
 * zero. A missing element becomes *missing, or zero. Returns the number of the
 * first element that does not fit or that looks like a missing one, or n. With
 * `round`, floating-point types need not be exact. */
static uint64_t mx_store(const mx_run *r, uint64_t n, uint8_t type, void *data, mx_place p, const void *missing, int round)
{
    uint64_t i, at;
#define MX_EACH                                                    \
    for (i = 0; i < n; i++)                                        \
        if ((at = MX_AT(p, i)) != MX_SKIP)
/* SIGNED and UNSIGNED say whether v, an int64 or uint64, fits. */
#define MX_STORE(T, SIGNED, UNSIGNED)                                                           \
    {                                                                                           \
        T *to = (T *)data;                                                                      \
        const T none = missing != NULL ? *(const T *)missing : 0;                               \
        MX_EACH {                                                                               \
            if (!r->ok[i]) {                                                                    \
                to[at] = none;                                                                  \
                continue;                                                                       \
            }                                                                                   \
            if (r->kind == MX_SIGNED || (r->kind == MX_REAL && r->v.d[i] < 0.0)) {              \
                int64_t v = 0;                                                                  \
                if (r->kind == MX_SIGNED) v = r->v.s[i];                                        \
                else if (!mx_double_to_i64(r->v.d[i], &v)) return i;                            \
                if (!(SIGNED)) return i;                                                        \
                to[at] = (T)v;                                                                  \
            } else {                                                                            \
                uint64_t v = 0;                                                                 \
                if (r->kind == MX_UNSIGNED) v = r->v.u[i];                                      \
                else if (!mx_double_to_u64(r->v.d[i], &v) || mx_negative_zero(r->v.d[i])) return i; \
                if (!(UNSIGNED)) return i;                                                      \
                to[at] = (T)v;                                                                  \
            }                                                                                   \
            if (missing != NULL && to[at] == none) return i;                                    \
        }                                                                                       \
    }                                                                                           \
    return n
    switch (type) {
    case MOXI_BOOL:
        MX_EACH {
            int one = !mx_zero(r, i);
            if (!r->ok[i]) continue;
            if (one ? (r->kind == MX_REAL ? r->v.d[i] != 1.0 : r->v.u[i] != 1) : r->kind == MX_REAL && mx_negative_zero(r->v.d[i])) return i;
            if (one) ((uint8_t *)data)[at >> 3] |= (uint8_t)(1u << (at & 7));
        }
        return n;
    case MOXI_INT8: MX_STORE(int8_t, v >= INT8_MIN && v <= INT8_MAX, v <= INT8_MAX);
    case MOXI_INT16: MX_STORE(int16_t, v >= INT16_MIN && v <= INT16_MAX, v <= INT16_MAX);
    case MOXI_INT32: MX_STORE(int32_t, v >= INT32_MIN && v <= INT32_MAX, v <= INT32_MAX);
    case MOXI_INT64: MX_STORE(int64_t, 1, v <= INT64_MAX);
    case MOXI_UINT8: MX_STORE(uint8_t, v >= 0 && v <= UINT8_MAX, v <= UINT8_MAX);
    case MOXI_UINT16: MX_STORE(uint16_t, v >= 0 && v <= UINT16_MAX, v <= UINT16_MAX);
    case MOXI_UINT32: MX_STORE(uint32_t, v >= 0 && v <= (int64_t)UINT32_MAX, v <= UINT32_MAX);
    case MOXI_UINT64: MX_STORE(uint64_t, v >= 0, 1);
    default: break;
    }
#undef MX_STORE
    {
        const double float_max = 3.4028234663852886e+38, float_end = 3.4028235677973366e+38; /* rounds to infinity from there on */
        const int single = type == MOXI_FLOAT32;
        const double none = missing == NULL ? 0.0 : single ? (double)*(const float *)missing : *(const double *)missing;
        MX_EACH {
            double v = r->kind == MX_SIGNED ? (double)r->v.s[i] : r->kind == MX_UNSIGNED ? (double)r->v.u[i] : r->v.d[i];
            int finite = v - v == 0.0;
            if (!r->ok[i]) {
                if (single) ((float *)data)[at] = missing != NULL ? *(const float *)missing : 0.0f;
                else ((double *)data)[at] = none;
                continue;
            }
            if (single && finite) {
                double narrow;
                if (v >= float_end || v <= -float_end) return i;
                narrow = v > float_max ? float_max : v < -float_max ? -float_max : (double)(float)v;
                if (!round && r->kind == MX_REAL && narrow != v) return i;
                v = narrow;
            }
            if (!round && r->kind != MX_REAL) { /* does the integer come back? */
                int64_t s;
                uint64_t u;
                if (r->kind == MX_SIGNED ? !mx_double_to_i64(v, &s) || s != r->v.s[i] : !mx_double_to_u64(v, &u) || u != r->v.u[i]) return i;
            }
            if (missing != NULL && v != v && none != none) v = mx_plain_nan();
            else if (missing != NULL && v == none) return i;
            if (single) ((float *)data)[at] = (float)v;
            else ((double *)data)[at] = v;
        }
    }
#undef MX_EACH
    return n;
}

/* Copies n elements from one place to another, of another type. `validity`,
 * when not NULL, is a bitmap at the same places as `data`; *n_missing goes up by
 * the number of missing elements. Returns MOXI_E_RANGE when one does not fit. */
static int mx_copy(const moxi_values *x, mx_place from, uint64_t n, uint8_t type, void *data, mx_place to, const void *missing,
                   uint8_t *validity, int round, uint64_t *n_missing)
{
    mx_run r;
    uint64_t i, m;
    if (x->type == type && type != MOXI_BOOL && x->validity == NULL && x->missing == NULL && missing == NULL && validity == NULL &&
        from.list == NULL && to.list == NULL && from.step == 1 && to.step == 1) {
        unsigned es = mx_elem_size(type);
        if (n > 0) memcpy((uint8_t *)data + to.base * es, (const uint8_t *)x->data + from.base * es, (size_t)(n * es));
        return MOXI_OK;
    }
    for (; n > 0; n -= m) {
        m = n < MX_RUN ? n : MX_RUN;
        mx_load(x, from, m, &r);
        if (mx_store(&r, m, type, data, to, missing, round) < m) return MOXI_E_RANGE;
        for (i = 0; i < m; i++) {
            uint64_t at = MX_AT(to, i);
            if (at == MX_SKIP) continue;
            if (!r.ok[i]) ++*n_missing;
            if (validity == NULL) continue;
            if (r.ok[i]) validity[at >> 3] |= (uint8_t)(1u << (at & 7));
            else validity[at >> 3] &= (uint8_t)~(1u << (at & 7));
        }
        from.base += from.list != NULL ? m : m * from.step;
        to.base += to.list != NULL ? m : m * to.step;
    }
    return MOXI_OK;
}

/* Turns compressed rows into compressed columns, or the reverse: off has
 * n_major + 1 offsets, idx the minor numbers. The results are off2, with
 * n_minor + 1 offsets, idx2, and from2, the entry that each comes from. The
 * caller frees them, also after a failure. */
static int mx_transpose(const moxi_allocator *al, uint64_t n_major, uint64_t n_minor, const uint64_t *off, const uint32_t *idx,
                        uint64_t **off2, uint32_t **idx2, uint64_t **from2)
{
    uint64_t n = off[n_major], i, k;
    uint64_t *o = *off2 = (uint64_t *)mx_calloc(al, n_minor + 2, sizeof *o);
    *idx2 = (uint32_t *)mx_calloc(al, n, sizeof **idx2);
    *from2 = (uint64_t *)mx_calloc(al, n, sizeof **from2);
    if (o == NULL || *idx2 == NULL || *from2 == NULL) return MOXI_E_NOMEM;
    for (k = 0; k < n; k++) o[(uint64_t)idx[k] + 2]++;
    for (i = 2; i < n_minor + 2; i++) o[i] += o[i - 1];
    for (i = 0; i < n_major; i++)
        for (k = off[i]; k < off[i + 1]; k++) { /* o[m + 1] is where minor m goes next, and ends as its end */
            uint64_t at = o[(uint64_t)idx[k] + 1]++;
            (*idx2)[at] = (uint32_t)i;
            (*from2)[at] = k;
        }
    return MOXI_OK;
}

/* ======================================================================== */
/*  Reader                                                                   */
/* ======================================================================== */

/* Memory that a caller has lent, and how many use it. */
typedef struct mx_lent {
    moxi_allocator al;
    mx_count users;
    void (*release)(void *ctx);
    void *ctx;
} mx_lent;

/* An array of a dataset in memory, and how many datasets have it. It does not change. */
typedef struct mx_held {
    moxi_allocator al;
    mx_count users;
    moxi_file *file; /* where it still is, under this number; NULL: it is in memory */
    uint32_t number;
    const uint8_t *validity, *extra;
    const void *data;
    uint64_t data_size, extra_size;
    void *own[3]; /* what is to be freed */
    mx_lent *lent;
} mx_held;

/* Nothing in here changes once the file is open, but for the last four members:
 * that is what lets several threads read it. */
struct moxi_file {
    moxi_allocator al;
    moxi_source src;
    uint64_t max_block, max_total; /* spec D17.2 */
    const uint8_t *mem; /* moxi_open_memory */
#ifndef MOXI_NO_STDIO
    mx_handle fd; /* moxi_open_path */
#endif
    void (*release)(void *ctx); /* moxi_open_options */
    void *release_ctx;
    mx_held **held; /* a dataset in memory: its arrays. NULL: a file */
    char **names;   /* and the memory of its names */
    uint64_t n_names;
    uint8_t *dir;
    uint64_t dir_size;
    mx_model m;
    moxi_info info;
    mx_err err;        /* the message of the last call that failed */
    mx_count failing;  /* how many calls are about to write it */
    void *dctx;        /* a decoder that no call is using; NULL: none */
    mx_count users;
};

static void mx_lent_drop(mx_lent *l)
{
    if (l == NULL || mx_count_add(&l->users, -1) > 0) return;
    if (l->release != NULL) l->release(l->ctx);
    mx_free(&l->al, l);
}

static void mx_held_drop(mx_held *h)
{
    int i;
    if (h == NULL || mx_count_add(&h->users, -1) > 0) return;
    for (i = 0; i < 3; i++) mx_free(&h->al, h->own[i]);
    mx_lent_drop(h->lent);
    moxi_close(h->file);
    mx_free(&h->al, h);
}

/* What one call of a reading function has for itself. */
typedef struct mx_call {
    mx_err err;
    const moxi_allocator *al;
    void *dctx;
} mx_call;

static void mx_begin(mx_call *call, moxi_file *f)
{
    memset(call, 0, sizeof *call);
    call->al = &f->al;
#ifndef MX_ONE_THREAD
    call->dctx = mx_swap(&f->dctx, NULL);
#endif
}

/* Ends a call: leaves its decoder for the next one, which takes long to make in
 * comparison to decoding a small array, and its message when it has failed. Of
 * two calls that fail at the same moment, the second leaves none. */
static int mx_end(moxi_file *f, mx_call *call, int rc)
{
#ifndef MOXI_NO_ZSTD
#ifndef MX_ONE_THREAD
    if (call->dctx != NULL) call->dctx = mx_swap(&f->dctx, call->dctx);
#endif
    if (call->dctx != NULL) ZSTD_freeDCtx((ZSTD_DCtx *)call->dctx);
#endif
    if (rc != MOXI_OK) {
        if (mx_count_add(&f->failing, 1) == 1) f->err = call->err;
        mx_count_add(&f->failing, -1);
    }
    return rc;
}

static int mx_prefix(mx_err *e, int rc, const char *fmt, ...)
{
    char tail[MX_ERRLEN], head[64];
    va_list ap;
    if (rc == MOXI_OK) return rc;
    va_start(ap, fmt);
    vsnprintf(head, sizeof head, fmt, ap);
    va_end(ap);
    memcpy(tail, e->msg, sizeof tail);
    tail[sizeof tail - 1] = '\0';
    snprintf(e->msg, sizeof e->msg, "%s: %.*s", head, mx_cut(tail, 180), tail);
    return rc;
}

static void mx_parse_block(const uint8_t *p, moxi_block_info *b)
{
    b->offset = mx_rd64(p);
    b->stored_size = mx_rd64(p + 8);
    b->decoded_size = mx_rd64(p + 16);
    b->crc32 = mx_rd32(p + 24);
    b->codec = p[28];
    b->filter = p[29];
    b->item_size = p[30];
}

#ifndef MOXI_NO_ZSTD
/* Checks the header of a zstd frame (RFC 8878, 3.1.1.1) against section D5.2:
 * an ordinary frame, no dictionary, a window of at most 2^27 bytes, and the
 * right content size when it gives one. Decoding in one call does not enforce
 * a window limit, and no stable function of zstd reports the window. */
static int mx_zstd_header(const uint8_t *p, uint64_t n, uint64_t decoded_size, mx_err *e)
{
    static const uint8_t dict_bytes[4] = {0, 1, 2, 4}, size_bytes[4] = {0, 2, 4, 8};
    uint64_t window = 0, content = 0;
    unsigned desc, single, nd, nc, at = 5;
    if (n < 5 || mx_rd32(p) != 0xFD2FB528u)
        return mx_fail(e, MOXI_E_FORMAT, "a zstd block must be one ordinary frame (D5.2)");
    desc = p[4];
    single = (desc >> 5) & 1u;
    nd = dict_bytes[desc & 3u];
    nc = size_bytes[desc >> 6];
    if (nc == 0 && single) nc = 1;
    if ((desc & 8u) != 0 || n - at < (single ? 0u : 1u) + nd + nc)
        return mx_fail(e, MOXI_E_FORMAT, "the header of a zstd frame is invalid (D5.2)");
    if (!single) {
        window = (uint64_t)1 << (10 + (p[at] >> 3));
        window += window / 8 * (p[at] & 7u);
        at++;
    }
    if (mx_rdn(p + at, nd) != 0) return mx_fail(e, MOXI_E_FORMAT, "a zstd frame must not use a dictionary (D5.2)");
    at += nd;
    if (nc > 0) {
        content = mx_rdn(p + at, nc) + (nc == 2 ? 256u : 0u);
        if (content != decoded_size)
            return mx_fail(e, MOXI_E_FORMAT, "a zstd frame disagrees with decoded_size (D5.2)");
        if (single) window = content;
    }
    if (window > (uint64_t)1 << MX_WINDOW_LOG_MAX)
        return mx_fail(e, MOXI_E_FORMAT, "a zstd frame needs a window larger than 2^27 bytes (D5.2)");
    return MOXI_OK;
}
#endif

static int mx_zstd_decode(mx_call *call, const uint8_t *src, uint64_t n, uint8_t *dst, uint64_t dn)
{
#ifdef MOXI_NO_ZSTD
    (void)src;
    (void)n;
    (void)dst;
    (void)dn;
    return mx_fail(&call->err, MOXI_E_UNSUPPORTED, "this build has no zstd support");
#else
    ZSTD_DCtx *d;
    size_t r;
    int rc = mx_zstd_header(src, n, dn, &call->err);
    if (rc != MOXI_OK) return rc;
    if (call->dctx == NULL) call->dctx = ZSTD_createDCtx();
    if (call->dctx == NULL) return mx_fail(&call->err, MOXI_E_NOMEM, "out of memory");
    d = (ZSTD_DCtx *)call->dctx;
    r = ZSTD_findFrameCompressedSize(src, (size_t)n);
    if (ZSTD_isError(r) || r != n)
        return mx_fail(&call->err, MOXI_E_FORMAT, "a zstd block must be exactly one frame (D5.2)");
    r = ZSTD_decompressDCtx(d, dst, (size_t)dn, src, (size_t)n);
    if (ZSTD_isError(r))
        return mx_fail(&call->err, MOXI_E_FORMAT, "zstd: %s (D5.2)", ZSTD_getErrorName(r));
    if (r != dn) return mx_fail(&call->err, MOXI_E_FORMAT, "a zstd frame decoded to the wrong length (D5.2)");
    return MOXI_OK;
#endif
}

/* Reads, verifies and decodes one block into a fresh buffer. When the file is in
 * memory, the block is there as it is needed, and `borrowed` is not NULL, *out points at
 * it instead and *borrowed is set. */
static int mx_decode_block(const moxi_file *f, mx_call *call, const moxi_block_info *b, uint8_t **out, int *borrowed)
{
    uint8_t *stored = NULL, *plain = NULL, *result = NULL;
    int rc;
    *out = NULL;
    if (b->decoded_size > f->max_block || b->stored_size > f->max_block)
        return mx_fail(&call->err, MOXI_E_LIMIT, "a block of %" PRIu64 " bytes exceeds the limit of %" PRIu64 " (D17.2)",
                       MX_U(b->decoded_size > b->stored_size ? b->decoded_size : b->stored_size),
                       MX_U(f->max_block));
    if (borrowed != NULL) *borrowed = 0;
    if (borrowed != NULL && f->mem != NULL && b->codec == MOXI_CODEC_NONE && b->filter == MOXI_FILTER_NONE && b->stored_size > 0 &&
        ((uintptr_t)(f->mem + b->offset) & 7) == 0) {
        if (mx_crc32(0, f->mem + b->offset, b->stored_size) != b->crc32)
            return mx_fail(&call->err, MOXI_E_CHECKSUM, "CRC-32 mismatch in the block at offset %" PRIu64 " (D5.1)", MX_U(b->offset));
        *out = (uint8_t *)(uintptr_t)(f->mem + b->offset); /* nobody writes to it */
        *borrowed = 1;
        return MOXI_OK;
    }
    stored = (uint8_t *)mx_alloc(call->al, b->stored_size);
    if (stored == NULL) return mx_fail(&call->err, MOXI_E_NOMEM, "out of memory");
    if (b->stored_size > 0) {
        if (f->src.read_at(f->src.ctx, b->offset, stored, (size_t)b->stored_size) != 0) {
            mx_free(call->al, stored);
            return mx_fail(&call->err, MOXI_E_IO, "cannot read %" PRIu64 " bytes at offset %" PRIu64, MX_U(b->stored_size), MX_U(b->offset));
        }
    }
    if (mx_crc32(0, stored, b->stored_size) != b->crc32) {
        mx_free(call->al, stored);
        return mx_fail(&call->err, MOXI_E_CHECKSUM, "CRC-32 mismatch in the block at offset %" PRIu64 " (D5.1)", MX_U(b->offset));
    }
    if (b->codec == MOXI_CODEC_NONE) {
        plain = stored;
    } else {
        plain = (uint8_t *)mx_alloc(call->al, b->decoded_size);
        if (plain == NULL) {
            mx_free(call->al, stored);
            return mx_fail(&call->err, MOXI_E_NOMEM, "out of memory");
        }
        rc = mx_zstd_decode(call, stored, b->stored_size, plain, b->decoded_size);
        mx_free(call->al, stored);
        if (rc != MOXI_OK) {
            mx_free(call->al, plain);
            return rc;
        }
    }
    if (b->filter == MOXI_FILTER_NONE) {
        result = plain;
    } else {
        result = (uint8_t *)mx_alloc(call->al, b->decoded_size);
        if (result == NULL) {
            mx_free(call->al, plain);
            return mx_fail(&call->err, MOXI_E_NOMEM, "out of memory");
        }
        mx_unshuffle(plain, result, b->decoded_size / b->item_size, b->item_size);
        mx_free(call->al, plain);
        if (b->filter == MOXI_FILTER_DELTA_SHUFFLE)
            mx_delta_decode(result, b->decoded_size / b->item_size, b->item_size);
    }
    *out = result;
    return MOXI_OK;
}

typedef struct mx_table {
    int present;
    uint32_t record_size;
    uint64_t count, offset;
} mx_table;

/* Takes the next name from NAMES, *p, which ends at `end` (spec F6.3). */
static int mx_next_name(mx_call *call, const char **p, const char *end, moxi_str *out)
{
    const char *zero = *p < end ? (const char *)memchr(*p, 0, (size_t)(end - *p)) : NULL;
    if (zero == NULL) return mx_fail(&call->err, MOXI_E_FORMAT, "NAMES has fewer names than there are records (D6.3)");
    out->ptr = *p;
    out->len = (uint32_t)(zero - *p); /* NAMES is shorter than 2^32 bytes */
    *p = zero + 1;
    return MOXI_OK;
}

static int mx_parse_directory(moxi_file *f, mx_call *call)
{
    mx_table tab[MX_N_TABLES + 1];
    mx_span *spans;
    const uint8_t *d = f->dir;
    const char *name, *names_end;
    uint64_t header_end, i, n;
    uint32_t n_tables, prev_id = 0, k;
    int rc = MOXI_OK;
    mx_model *m = &f->m;
    mx_err *e = &call->err;

    memset(tab, 0, sizeof tab);
    if (f->dir_size < 8) return mx_fail(e, MOXI_E_FORMAT, "the directory is too short (D6.1)");
    n_tables = mx_rd32(d);
    header_end = 8 + (uint64_t)n_tables * 24;
    if (header_end > f->dir_size) return mx_fail(e, MOXI_E_FORMAT, "the table entries run past the directory (D6.1)");

    spans = (mx_span *)mx_calloc(call->al, (uint64_t)n_tables + 1, sizeof *spans);
    if (spans == NULL) return mx_fail(e, MOXI_E_NOMEM, "out of memory");
    spans[0].offset = 0;
    spans[0].size = header_end;
    n = 1;
    for (i = 0; i < n_tables && rc == MOXI_OK; i++) {
        const uint8_t *p = d + 8 + i * 24;
        uint32_t id = mx_rd16(p), flags = mx_rd16(p + 2), rec = mx_rd32(p + 4);
        uint64_t count = mx_rd64(p + 8), off = mx_rd64(p + 16), size = 0, end = 0;
        if (id <= prev_id) rc = mx_fail(e, MOXI_E_FORMAT, "table entries are not sorted by id (D6.1)");
        else if (off % 8 != 0) rc = mx_fail(e, MOXI_E_FORMAT, "table %u does not start at a multiple of 8 (D6.1)", id);
        else if (!mx_mul(count, rec, &size) || !mx_add(off, size, &end) || end > f->dir_size)
            rc = mx_fail(e, MOXI_E_FORMAT, "table %u runs past the directory (D6.1)", id);
        else if ((flags & ~1u) != 0) rc = mx_fail(e, MOXI_E_UNSUPPORTED, "table %u: unknown flag bits (D1)", id);
        else if (id > MX_N_TABLES) {
            if ((flags & 1u) != 0) rc = mx_fail(e, MOXI_E_UNSUPPORTED, "unknown critical table %u (D1)", id);
            else if (rec % 8 != 0) rc = mx_fail(e, MOXI_E_FORMAT, "table %u has an invalid record_size %u (D6.1)", id, rec);
            else if (count > MX_MAX_RECORDS) rc = mx_fail(e, MOXI_E_FORMAT, "table %u has too many records (D6.1)", id);
        } else if (rec < MX_REC_SIZE[id] || (id == MX_T_NAMES ? rec != 1 : rec % 8 != 0)) {
            rc = mx_fail(e, MOXI_E_FORMAT, "table %u has an invalid record_size %u (D6.1)", id, rec);
        } else if ((flags & 1u) == 0) {
            rc = mx_fail(e, MOXI_E_FORMAT, "table %u must have the critical bit set (D6.2)", id);
        } else if (count > (id == MX_T_NAMES ? 0xFFFFFFFFu : MX_MAX_RECORDS)) {
            rc = mx_fail(e, MOXI_E_FORMAT, "table %u has too many records (D6.1)", id);
        } else {
            tab[id].present = 1;
            tab[id].record_size = rec;
            tab[id].count = count;
            tab[id].offset = off;
        }
        prev_id = id;
        if (rc == MOXI_OK && size > 0) {
            spans[n].offset = off;
            spans[n].size = size;
            n++;
        }
    }
    if (rc == MOXI_OK) {
        mx_sort(spans, (size_t)n, sizeof *spans, mx_span_cmp);
        for (i = 1; i < n; i++)
            if (spans[i].offset < spans[i - 1].offset + spans[i - 1].size) {
                rc = mx_fail(e, MOXI_E_FORMAT, "directory tables overlap (D6.1)");
                break;
            }
    }
    mx_free(call->al, spans);
    if (rc != MOXI_OK) return rc;
    for (k = 1; k <= MX_N_TABLES; k++)
        if (!tab[k].present) return mx_fail(e, MOXI_E_FORMAT, "table %u is absent (D6.2)", k);

    name = (const char *)d + tab[MX_T_NAMES].offset;
    names_end = name + tab[MX_T_NAMES].count;

    m->n_blocks = (uint32_t)tab[MX_T_BLOCK].count;
    m->n_arrays = (uint32_t)tab[MX_T_ARRAY].count;
    m->n_axes = (uint32_t)tab[MX_T_AXIS].count;
    m->n_fields = (uint32_t)tab[MX_T_FIELD].count;
    m->n_matrices = (uint32_t)tab[MX_T_MATRIX].count;
    m->n_chunks = (uint32_t)tab[MX_T_CHUNK].count;
    m->n_trees = (uint32_t)tab[MX_T_TREE].count;
    m->n_hiers = (uint32_t)tab[MX_T_HIERARCHY].count;
    m->n_levels = (uint32_t)tab[MX_T_LEVEL].count;
    m->n_attrs = (uint32_t)tab[MX_T_ATTR].count;

    m->blocks = (moxi_block_info *)mx_calloc(call->al, m->n_blocks, sizeof *m->blocks);
    m->arrays = (moxi_array_info *)mx_calloc(call->al, m->n_arrays, sizeof *m->arrays);
    m->axes = (moxi_axis *)mx_calloc(call->al, m->n_axes, sizeof *m->axes);
    m->fields = (moxi_field *)mx_calloc(call->al, m->n_fields, sizeof *m->fields);
    m->matrices = (moxi_matrix *)mx_calloc(call->al, m->n_matrices, sizeof *m->matrices);
    m->chunks = (moxi_chunk *)mx_calloc(call->al, m->n_chunks, sizeof *m->chunks);
    m->trees = (moxi_tree *)mx_calloc(call->al, m->n_trees, sizeof *m->trees);
    m->hiers = (moxi_hierarchy *)mx_calloc(call->al, m->n_hiers, sizeof *m->hiers);
    m->levels = (moxi_level *)mx_calloc(call->al, m->n_levels, sizeof *m->levels);
    m->attrs = (moxi_attr *)mx_calloc(call->al, m->n_attrs, sizeof *m->attrs);
    if (!m->blocks || !m->arrays || !m->axes || !m->fields || !m->matrices || !m->chunks || !m->trees ||
        !m->hiers || !m->levels || !m->attrs)
        return mx_fail(e, MOXI_E_NOMEM, "out of memory");

#define MX_REC(T, i) (d + tab[T].offset + (uint64_t)(i) * tab[T].record_size)
    for (k = 0; k < m->n_blocks; k++) mx_parse_block(MX_REC(MX_T_BLOCK, k), &m->blocks[k]);
    for (k = 0; k < m->n_arrays; k++) {
        const uint8_t *p = MX_REC(MX_T_ARRAY, k);
        moxi_array_info *a = &m->arrays[k];
        a->type = p[0];
        a->logical = p[1];
        a->flags = mx_rd16(p + 2);
        a->validity_block = mx_rd32(p + 4);
        a->data_block = mx_rd32(p + 8);
        a->extra_block = mx_rd32(p + 12);
        a->child_array = mx_rd32(p + 16);
        a->logical_param = mx_rd32(p + 20);
        a->length = mx_rd64(p + 24);
        a->null_count = mx_rd64(p + 32);
    }
    for (k = 0; k < m->n_axes; k++) {
        const uint8_t *p = MX_REC(MX_T_AXIS, k);
        moxi_axis *x = &m->axes[k];
        if ((rc = mx_next_name(call, &name, names_end, &x->name)) != MOXI_OK) return rc;
        x->is_feature = p[0]; /* mx_check_axes refuses more than bit 0 */
        x->ids_array = mx_rd32(p + 4);
        x->length = mx_rd64(p + 8);
    }
    for (k = 0; k < m->n_fields; k++) {
        const uint8_t *p = MX_REC(MX_T_FIELD, k);
        moxi_field *x = &m->fields[k];
        if ((rc = mx_next_name(call, &name, names_end, &x->name)) != MOXI_OK) return rc;
        x->owner_type = p[0];
        x->owner = mx_rd32(p + 4);
        x->array = mx_rd32(p + 8);
        x->reason_array = mx_rd32(p + 12);
    }
    for (k = 0; k < m->n_matrices; k++) {
        const uint8_t *p = MX_REC(MX_T_MATRIX, k);
        moxi_matrix *x = &m->matrices[k];
        if ((rc = mx_next_name(call, &name, names_end, &x->name)) != MOXI_OK) return rc;
        x->row_axis = mx_rd32(p);
        x->col_axis = mx_rd32(p + 4);
        x->row_map = mx_rd32(p + 8);
        x->col_map = mx_rd32(p + 12);
        x->n_rows = mx_rd64(p + 16);
        x->n_cols = mx_rd64(p + 24);
        x->n_stored = mx_rd64(p + 32);
        x->first_chunk = mx_rd32(p + 40);
        x->n_chunks = mx_rd32(p + 44);
        x->elem_type = p[48];
        x->flags = p[49];
    }
    for (k = 0; k < m->n_chunks; k++) {
        const uint8_t *p = MX_REC(MX_T_CHUNK, k);
        moxi_chunk *x = &m->chunks[k];
        x->row_start = mx_rd64(p);
        x->row_count = mx_rd64(p + 8);
        x->values_array = mx_rd32(p + 16);
        x->indices_array = mx_rd32(p + 20);
        x->offsets_array = mx_rd32(p + 24);
    }
    for (k = 0; k < m->n_trees; k++) {
        const uint8_t *p = MX_REC(MX_T_TREE, k);
        moxi_tree *x = &m->trees[k];
        if ((rc = mx_next_name(call, &name, names_end, &x->name)) != MOXI_OK) return rc;
        x->axis = mx_rd32(p);
        x->flags = mx_rd32(p + 4);
        x->n_nodes = mx_rd64(p + 8);
        x->parent_array = mx_rd32(p + 16);
        x->length_array = mx_rd32(p + 20);
        x->label_array = mx_rd32(p + 24);
        x->support_array = mx_rd32(p + 28);
    }
    for (k = 0; k < m->n_hiers; k++) {
        const uint8_t *p = MX_REC(MX_T_HIERARCHY, k);
        moxi_hierarchy *x = &m->hiers[k];
        if ((rc = mx_next_name(call, &name, names_end, &x->name)) != MOXI_OK) return rc;
        x->axis = mx_rd32(p);
        x->first_level = mx_rd32(p + 4);
        x->n_levels = mx_rd32(p + 8);
    }
    for (k = 0; k < m->n_levels; k++) {
        const uint8_t *p = MX_REC(MX_T_LEVEL, k);
        m->levels[k].field = mx_rd32(p);
        m->levels[k].confidence_field = mx_rd32(p + 4);
    }
    for (k = 0; k < m->n_attrs; k++) {
        const uint8_t *p = MX_REC(MX_T_ATTR, k);
        moxi_attr *x = &m->attrs[k];
        if ((rc = mx_next_name(call, &name, names_end, &x->key)) != MOXI_OK) return rc;
        x->owner_type = p[0];
        x->flags = p[1];
        x->owner = mx_rd32(p + 4);
        x->array = mx_rd32(p + 8);
    }
#undef MX_REC
    if (name != names_end) return mx_fail(e, MOXI_E_FORMAT, "NAMES has more names than there are records (D6.3)");
    return MOXI_OK;
}

/* Refuses a file that decodes to more than the caller allows (spec D17.2). */
static int mx_check_total(const moxi_file *f, mx_call *call, uint64_t total)
{
    uint32_t i;
    int ok = 1;
    for (i = 0; i < f->m.n_blocks && ok; i++) ok = mx_add(total, f->m.blocks[i].decoded_size, &total);
    if (ok && total <= f->max_total) return MOXI_OK;
    return mx_fail(&call->err, MOXI_E_LIMIT, "the file decodes to %" PRIu64 " bytes%s, which exceeds the limit of %" PRIu64 " (D17.2)",
                   MX_U(ok ? total : UINT64_MAX), ok ? "" : " or more", MX_U(f->max_total));
}

static void mx_count_records(moxi_file *f)
{
    f->info.n_blocks = f->m.n_blocks;
    f->info.n_arrays = f->m.n_arrays;
    f->info.n_axes = f->m.n_axes;
    f->info.n_fields = f->m.n_fields;
    f->info.n_matrices = f->m.n_matrices;
    f->info.n_chunks = f->m.n_chunks;
    f->info.n_trees = f->m.n_trees;
    f->info.n_hierarchies = f->m.n_hiers;
    f->info.n_levels = f->m.n_levels;
    f->info.n_attrs = f->m.n_attrs;
}

static int mx_open_impl(moxi_file *f, mx_call *call)
{
    uint8_t head[MX_HEADER_SIZE], tail[MX_TRAILER_SIZE];
    moxi_block_info dirb;
    uint64_t body_end, end;
    mx_err *e = &call->err;
    int rc;

    if (f->src.size < MX_HEADER_SIZE + MX_TRAILER_SIZE)
        return mx_fail(e, MOXI_E_FORMAT, "too short to be a moxi file (D4)");
    if (f->src.read_at(f->src.ctx, 0, head, sizeof head) != 0)
        return mx_fail(e, MOXI_E_IO, "cannot read the header");
    if (memcmp(head, MX_MAGIC, sizeof MX_MAGIC) != 0)
        return mx_fail(e, MOXI_E_FORMAT, "not a moxi file: the magic bytes are wrong (D3)");
    f->info.major = head[9];
    f->info.minor = head[10];
    if (f->info.major != MOXI_FORMAT_MAJOR || f->info.minor != MOXI_FORMAT_MINOR)
        return mx_fail(e, MOXI_E_VERSION, "format version %u.%u is not supported (D1)", head[9], head[10]);

    body_end = f->src.size - MX_TRAILER_SIZE;
    if (f->src.read_at(f->src.ctx, body_end, tail, sizeof tail) != 0)
        return mx_fail(e, MOXI_E_IO, "cannot read the trailer");
    if (memcmp(tail + MX_TRAILER_MAGIC, MX_END_MAGIC, sizeof MX_END_MAGIC) != 0)
        return mx_fail(e, MOXI_E_FORMAT, "the end magic is wrong: the file is truncated or has trailing data (D4)");
    if (mx_rd64(tail + 32) != f->src.size)
        return mx_fail(e, MOXI_E_FORMAT, "file_size in the trailer does not match the file (D4)");
    f->info.file_size = f->src.size;
    memcpy(f->info.sha256, tail + MX_TRAILER_HASH, 32);

    mx_parse_block(tail, &dirb);
    if ((rc = mx_check_block_desc(&dirb, MX_HEADER_SIZE, body_end, e, "directory", 0)) != MOXI_OK) return rc;
    end = dirb.offset + dirb.stored_size;
    if (body_end - end >= 8)
        return mx_fail(e, MOXI_E_FORMAT, "gap of 8 or more bytes between the directory and the trailer (D4)");
    if ((rc = mx_check_total(f, call, dirb.decoded_size)) != MOXI_OK) return rc;
    if ((rc = mx_decode_block(f, call, &dirb, &f->dir, NULL)) != MOXI_OK) return mx_prefix(e, rc, "directory");
    f->dir_size = dirb.decoded_size;
    f->m.data_end = dirb.offset;

    if ((rc = mx_parse_directory(f, call)) != MOXI_OK) return rc;
    if ((rc = mx_check_model(&f->m, call->al, e)) != MOXI_OK) return rc;
    if ((rc = mx_check_total(f, call, dirb.decoded_size)) != MOXI_OK) return rc;

    mx_count_records(f);
    return MOXI_OK;
}

static int mx_open_common(moxi_file *f, const moxi_open_options *options, moxi_file **out)
{
    mx_call call;
    int rc;
    mx_begin(&call, f);
    f->max_block = (options != NULL && options->max_block_size != 0) ? options->max_block_size : MX_DEFAULT_MAX_BLOCK;
    f->max_total = options != NULL ? options->max_total_size : 0;
    if (f->max_total == 0) {
        if (!mx_mul(f->src.size, MX_DEFAULT_RATIO, &f->max_total)) f->max_total = UINT64_MAX;
        if (f->max_total < f->max_block) f->max_total = f->max_block;
    }
    rc = mx_end(f, &call, mx_open_impl(f, &call));
    if (rc != MOXI_OK) {
        if (options != NULL && options->errbuf != NULL && options->errbuf_size > 0)
            mx_trim(options->errbuf, options->errbuf_size,
                    snprintf(options->errbuf, options->errbuf_size, "%s", f->err.msg));
        moxi_close(f);
        return rc;
    }
    f->err.msg[0] = '\0';
    if (options != NULL) f->release = options->release, f->release_ctx = options->release_ctx;
    *out = f;
    return MOXI_OK;
}

static moxi_file *mx_new_file(const moxi_open_options *options)
{
    moxi_allocator al;
    moxi_file *f;
    memset(&al, 0, sizeof al);
    if (options != NULL) al = options->allocator;
    f = (moxi_file *)mx_calloc(&al, 1, sizeof *f);
    if (f == NULL) return NULL;
    f->al = al;
    f->users = 1;
#ifndef MOXI_NO_STDIO
    f->fd = MX_NO_HANDLE;
#endif
    return f;
}

int moxi_open(const moxi_source *source, const moxi_open_options *options, moxi_file **out)
{
    moxi_file *f;
    if (out == NULL) return MOXI_E_ARG;
    *out = NULL;
    if (source == NULL || source->read_at == NULL) return MOXI_E_ARG;
    f = mx_new_file(options);
    if (f == NULL) return MOXI_E_NOMEM;
    f->src = *source;
    return mx_open_common(f, options, out);
}

static int mx_mem_read(void *ctx, uint64_t offset, void *buf, size_t n)
{
    const moxi_file *f = (const moxi_file *)ctx;
    if (offset > f->src.size || n > f->src.size - offset) return 1;
    if (n > 0) memcpy(buf, f->mem + offset, n);
    return 0;
}

int moxi_open_memory(const void *data, size_t size, const moxi_open_options *options, moxi_file **out)
{
    moxi_file *f;
    if (out == NULL) return MOXI_E_ARG;
    *out = NULL;
    if (data == NULL && size > 0) return MOXI_E_ARG;
    f = mx_new_file(options);
    if (f == NULL) return MOXI_E_NOMEM;
    f->mem = (const uint8_t *)data;
    f->src.read_at = mx_mem_read;
    f->src.ctx = f;
    f->src.size = size;
    return mx_open_common(f, options, out);
}

#ifndef MOXI_NO_STDIO
#ifdef _WIN32
/* A UTF-8 path as Windows wants it. The C library's own functions would read
 * the path in the local code page. */
static wchar_t *mx_wide(const moxi_allocator *a, const char *path)
{
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    wchar_t *wide = n > 0 ? (wchar_t *)mx_alloc(a, (uint64_t)n * sizeof *wide) : NULL;
    if (wide != NULL) MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, n);
    else errno = n > 0 ? ENOMEM : ENOENT;
    return wide;
}
#endif

/* The three functions below are all of the reader that differs between systems.
 * They set errno when they fail. A file is read at a given place, without a
 * position in it that threads would have to share. */
#ifdef _WIN32
static int mx_failed_with(DWORD why)
{
    errno = why == ERROR_FILE_NOT_FOUND || why == ERROR_PATH_NOT_FOUND || why == ERROR_INVALID_NAME ? ENOENT
            : why == ERROR_ACCESS_DENIED || why == ERROR_SHARING_VIOLATION || why == ERROR_LOCK_VIOLATION ? EACCES
            : why == ERROR_NOT_ENOUGH_MEMORY ? ENOMEM : why == ERROR_TOO_MANY_OPEN_FILES ? EMFILE : EIO;
    return 1;
}

/* Others may write the file, and replace it, while it is open. */
static int mx_open_read(const moxi_allocator *a, const char *path, mx_handle *fd, uint64_t *size)
{
    wchar_t *wide = mx_wide(a, path);
    LARGE_INTEGER n;
    if (wide == NULL) return 1;
    *fd = CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (*fd == MX_NO_HANDLE) mx_failed_with(GetLastError());
    mx_free(a, wide);
    if (*fd == MX_NO_HANDLE) return 1;
    if (!GetFileSizeEx(*fd, &n)) return mx_failed_with(GetLastError());
    *size = (uint64_t)n.QuadPart;
    return 0;
}

static int mx_file_read(void *ctx, uint64_t offset, void *buf, size_t n)
{
    const moxi_file *f = (const moxi_file *)ctx;
    if (offset > f->src.size || n > f->src.size - offset) return 1;
    while (n > 0) {
        OVERLAPPED at;
        DWORD got = 0, want = n < (1u << 30) ? (DWORD)n : 1u << 30;
        memset(&at, 0, sizeof at);
        at.Offset = (DWORD)offset;
        at.OffsetHigh = (DWORD)(offset >> 32);
        if (!ReadFile(f->fd, buf, want, &got, &at)) return mx_failed_with(GetLastError());
        if (got == 0) return 1; /* it has become shorter */
        buf = (uint8_t *)buf + got;
        offset += got;
        n -= got;
    }
    return 0;
}

static void mx_close_handle(mx_handle fd) { CloseHandle(fd); }
#else
static int mx_open_read(const moxi_allocator *a, const char *path, mx_handle *fd, uint64_t *size)
{
    off_t n;
    (void)a;
    *fd = open(path, O_RDONLY | O_CLOEXEC);
    if (*fd == MX_NO_HANDLE || (n = lseek(*fd, 0, SEEK_END)) < 0) return 1;
    *size = (uint64_t)n;
    return 0;
}

static int mx_file_read(void *ctx, uint64_t offset, void *buf, size_t n)
{
    const moxi_file *f = (const moxi_file *)ctx;
    if (offset > f->src.size || n > f->src.size - offset) return 1;
    while (n > 0) {
        ssize_t got = pread(f->fd, buf, n < (size_t)1 << 30 ? n : (size_t)1 << 30, (off_t)offset);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return 1; /* 0: it has become shorter */
        buf = (uint8_t *)buf + got;
        offset += (uint64_t)got;
        n -= (size_t)got;
    }
    return 0;
}

static void mx_close_handle(mx_handle fd) { close(fd); }
#endif

int moxi_open_path(const char *path, const moxi_open_options *options, moxi_file **out)
{
    moxi_file *f;
    if (out == NULL) return MOXI_E_ARG;
    *out = NULL;
    if (path == NULL) return MOXI_E_ARG;
    f = mx_new_file(options);
    if (f == NULL) return MOXI_E_NOMEM;
    if (mx_open_read(&f->al, path, &f->fd, &f->src.size) != 0) {
        if (errno == ENOMEM) { /* Windows needs memory for the path */
            moxi_close(f);
            return MOXI_E_NOMEM;
        }
        if (options != NULL && options->errbuf != NULL && options->errbuf_size > 0)
            mx_trim(options->errbuf, options->errbuf_size,
                    snprintf(options->errbuf, options->errbuf_size, "cannot open %.*s", mx_cut(path, 200), path));
        moxi_close(f);
        return MOXI_E_IO;
    }
    f->src.read_at = mx_file_read;
    f->src.ctx = f;
    return mx_open_common(f, options, out);
}
#endif

moxi_file *moxi_retain(moxi_file *f)
{
    if (f != NULL) mx_count_add(&f->users, 1);
    return f;
}

void moxi_close(moxi_file *f)
{
    moxi_allocator al;
    uint64_t i;
    if (f == NULL || mx_count_add(&f->users, -1) > 0) return;
    al = f->al;
    for (i = 0; f->held != NULL && i < f->m.n_arrays; i++) mx_held_drop(f->held[i]);
    for (i = 0; i < f->n_names; i++) mx_free(&al, f->names[i]);
    mx_free(&al, f->held);
    mx_free(&al, f->names);
#ifndef MOXI_NO_ZSTD
    if (f->dctx != NULL) ZSTD_freeDCtx((ZSTD_DCtx *)f->dctx);
#endif
#ifndef MOXI_NO_STDIO
    if (f->fd != MX_NO_HANDLE) mx_close_handle(f->fd);
#endif
    mx_free(&al, f->m.blocks);
    mx_free(&al, f->m.arrays);
    mx_free(&al, f->m.axes);
    mx_free(&al, f->m.fields);
    mx_free(&al, f->m.matrices);
    mx_free(&al, f->m.chunks);
    mx_free(&al, f->m.trees);
    mx_free(&al, f->m.hiers);
    mx_free(&al, f->m.levels);
    mx_free(&al, f->m.attrs);
    mx_free(&al, f->dir);
    if (f->release != NULL) f->release(f->release_ctx);
    mx_free(&al, f);
}

const char *moxi_errmsg(const moxi_file *f) { return f != NULL ? f->err.msg : "no file"; }

int moxi_get_info(const moxi_file *f, moxi_info *out)
{
    if (f == NULL || out == NULL) return MOXI_E_ARG;
    *out = f->info;
    return MOXI_OK;
}

#define MX_GETTER(NAME, T, MEMBER, COUNT)                              \
    int NAME(const moxi_file *f, uint32_t number, T *out)              \
    {                                                                  \
        if (f == NULL || out == NULL || number >= f->m.COUNT) return MOXI_E_ARG; \
        *out = f->m.MEMBER[number];                                    \
        return MOXI_OK;                                                \
    }
MX_GETTER(moxi_get_block, moxi_block_info, blocks, n_blocks)
MX_GETTER(moxi_get_array, moxi_array_info, arrays, n_arrays)
MX_GETTER(moxi_get_axis, moxi_axis, axes, n_axes)
MX_GETTER(moxi_get_field, moxi_field, fields, n_fields)
MX_GETTER(moxi_get_matrix, moxi_matrix, matrices, n_matrices)
MX_GETTER(moxi_get_chunk, moxi_chunk, chunks, n_chunks)
MX_GETTER(moxi_get_tree, moxi_tree, trees, n_trees)
MX_GETTER(moxi_get_hierarchy, moxi_hierarchy, hiers, n_hiers)
MX_GETTER(moxi_get_level, moxi_level, levels, n_levels)
MX_GETTER(moxi_get_attr, moxi_attr, attrs, n_attrs)
#undef MX_GETTER

uint32_t moxi_find_axis(const moxi_file *f, const char *name, size_t name_len)
{
    uint32_t i;
    if (f == NULL || name == NULL) return MOXI_NONE;
    for (i = 0; i < f->m.n_axes; i++)
        if (mx_str_eq(f->m.axes[i].name, name, name_len)) return i;
    return MOXI_NONE;
}

uint32_t moxi_find_matrix(const moxi_file *f, const char *name, size_t name_len)
{
    uint32_t i;
    if (f == NULL || name == NULL) return MOXI_NONE;
    for (i = 0; i < f->m.n_matrices; i++)
        if (mx_str_eq(f->m.matrices[i].name, name, name_len)) return i;
    return MOXI_NONE;
}

#define MX_RUN_OF(NAME, FIRST, ARR, N)                                                                     \
    void NAME(const moxi_file *f, uint8_t owner_type, uint32_t owner, uint32_t *first, uint32_t *count)    \
    {                                                                                                      \
        uint32_t a = 0, n = 0;                                                                             \
        if (f != NULL) {                                                                                   \
            a = FIRST(f->m.ARR, f->m.N, owner_type, owner);                                                \
            while (a + n < f->m.N && f->m.ARR[a + n].owner_type == owner_type && f->m.ARR[a + n].owner == owner) n++; \
        }                                                                                                  \
        if (first != NULL) *first = n > 0 ? a : 0;                                                         \
        if (count != NULL) *count = n;                                                                     \
    }
MX_RUN_OF(moxi_fields_of, mx_first_field, fields, n_fields)
MX_RUN_OF(moxi_attrs_of, mx_first_attr, attrs, n_attrs)
#undef MX_RUN_OF

uint32_t moxi_find_field(const moxi_file *f, uint8_t owner_type, uint32_t owner, const char *name, size_t name_len)
{
    return f != NULL && name != NULL ? mx_find_field(&f->m, owner_type, owner, name, name_len) : MOXI_NONE;
}

uint32_t moxi_find_attr(const moxi_file *f, uint8_t owner_type, uint32_t owner, const char *key, size_t key_len)
{
    return f != NULL && key != NULL ? mx_find_attr(&f->m, owner_type, owner, key, key_len) : MOXI_NONE;
}

/* ---- decoded arrays ------------------------------------------------------ */

/* The bits of moxi_array.borrowed_. */
enum { MX_B_VALIDITY = 1, MX_B_DATA = 2, MX_B_EXTRA = 4 };

static void mx_free_array(const moxi_allocator *al, moxi_array *a)
{
    if (a->owner_ != NULL) {
        mx_held_drop((mx_held *)a->owner_);
    } else {
        if (!(a->borrowed_ & MX_B_VALIDITY)) mx_free(al, (void *)a->validity);
        if (!(a->borrowed_ & MX_B_DATA)) mx_free(al, (void *)a->data);
        if (!(a->borrowed_ & MX_B_EXTRA)) mx_free(al, (void *)a->extra);
    }
    memset(a, 0, sizeof *a);
}

void moxi_free_array(moxi_file *f, moxi_array *a)
{
    if (f != NULL && a != NULL) mx_free_array(&f->al, a);
}

static int mx_read_array(const moxi_file *f, mx_call *call, uint32_t number, moxi_array *out)
{
    const moxi_array_info *a, *there;
    const moxi_file *src = f; /* the file that has its blocks */
    uint8_t *validity = NULL, *data = NULL, *extra = NULL;
    uint64_t child_length = 0, ref_length = 0;
    unsigned es;
    int rc = MOXI_OK, borrowed = 0;
    memset(out, 0, sizeof *out);
    if (number >= f->m.n_arrays) return mx_fail(&call->err, MOXI_E_ARG, "array %u does not exist", number);
    a = there = &f->m.arrays[number];
    out->type = a->type;
    out->logical = a->logical;
    out->flags = a->flags;
    out->child_array = a->child_array;
    out->logical_param = a->logical_param;
    out->length = a->length;
    out->null_count = a->null_count;
    if (f->held != NULL) {
        mx_held *h = f->held[number];
        if (h->file == NULL) { /* checked when it was added */
            mx_count_add(&h->users, 1);
            out->owner_ = h;
            out->validity = h->validity;
            out->data = h->data;
            out->data_size = h->data_size;
            out->extra = h->extra;
            out->extra_size = h->extra_size;
            return MOXI_OK;
        }
        src = h->file;
        there = &src->m.arrays[h->number];
    }
    es = mx_elem_size(a->type);
    if (there->validity_block != MOXI_NONE) rc = mx_decode_block(src, call, &src->m.blocks[there->validity_block], &validity, &borrowed);
    if (borrowed) out->borrowed_ |= MX_B_VALIDITY;
    out->validity = validity;
    borrowed = 0;
    if (rc == MOXI_OK) {
        out->data_size = src->m.blocks[there->data_block].decoded_size;
        rc = mx_decode_block(src, call, &src->m.blocks[there->data_block], &data, MX_SWAP && es > 1 ? NULL : &borrowed);
    }
    if (borrowed) out->borrowed_ |= MX_B_DATA;
    out->data = data;
    borrowed = 0;
    if (MX_SWAP && rc == MOXI_OK && es > 1) mx_swap_bytes(data, out->data_size / es, es);
    if (rc == MOXI_OK && there->extra_block != MOXI_NONE) {
        out->extra_size = src->m.blocks[there->extra_block].decoded_size;
        rc = mx_decode_block(src, call, &src->m.blocks[there->extra_block], &extra, &borrowed);
    }
    if (borrowed) out->borrowed_ |= MX_B_EXTRA;
    out->extra = extra;
    if (rc == MOXI_OK) {
        if (a->child_array != MOXI_NONE) child_length = f->m.arrays[a->child_array].length;
        if (a->logical == MOXI_L_REF) ref_length = f->m.axes[a->logical_param].length;
        rc = mx_check_content(a, validity, data, extra, out->extra_size, child_length, ref_length, &call->err);
    }
    if (rc == MOXI_OK) return rc;
    mx_free_array(call->al, out);
    return mx_prefix(&call->err, rc, "array %u", number);
}

int moxi_read_array(moxi_file *f, uint32_t number, moxi_array *out)
{
    mx_call call;
    if (f == NULL || out == NULL) return MOXI_E_ARG;
    mx_begin(&call, f);
    return mx_end(f, &call, mx_read_array(f, &call, number, out));
}

int moxi_array_string(const moxi_array *a, uint64_t i, moxi_str *out)
{
    const uint64_t *off;
    uint64_t len;
    if (a == NULL || out == NULL || a->type != MOXI_STRING || i >= a->length) return MOXI_E_ARG;
    out->ptr = NULL;
    out->len = 0;
    if (!MOXI_IS_VALID(a, i)) return MOXI_OK;
    off = (const uint64_t *)a->data;
    len = off[i + 1] - off[i];
    if (len > 0xFFFFFFFFu) return MOXI_E_RANGE;
    out->ptr = (const char *)a->extra + off[i];
    out->len = (uint32_t)len;
    return MOXI_OK;
}

static moxi_values mx_array_values(const moxi_array *a)
{
    moxi_values x;
    memset(&x, 0, sizeof x);
    x.data = a->data;
    x.type = a->type;
    x.validity = a->validity;
    return x;
}

int moxi_array_copy(const moxi_array *a, uint8_t type, void *out, const void *missing)
{
    moxi_values x;
    uint64_t ignored = 0;
    if (a == NULL || (out == NULL && a->length > 0)) return MOXI_E_ARG;
    if ((a->type != MOXI_BOOL && !mx_is_numeric(a->type)) || !mx_is_numeric(type)) return MOXI_E_ARG;
    x = mx_array_values(a);
    return mx_copy(&x, mx_from(0, 1), a->length, type, out, mx_from(0, 1), missing, NULL, 1, &ignored);
}

/* ---- matrices ------------------------------------------------------------ */

/* One chunk, decoded. */
typedef struct mx_chunk {
    uint64_t row_start, row_count;
    moxi_array val, idx, off;
    uint8_t *present; /* made for a sparse matrix, or NULL */
    moxi_values values;
} mx_chunk;

static void mx_free_chunk(mx_call *call, mx_chunk *c)
{
    mx_free_array(call->al, &c->val);
    mx_free_array(call->al, &c->idx);
    mx_free_array(call->al, &c->off);
    mx_free(call->al, c->present);
    c->present = NULL;
}

/* The first element of an array from `i` on, but before `end`, that is a zero in all its
 * bytes and not missing; or with `zero` 0, that is anything else. */
static uint64_t mx_next(const moxi_array *a, uint64_t i, uint64_t end, int zero)
{
/* what is missing is zero in memory, too (D7.3) */
#define MX_NEXT(T, PLAIN)                                                                                          \
    {                                                                                                       \
        const T *x = (const T *)a->data;                                                                    \
        while (i < end && (x[i] == 0 PLAIN && MOXI_IS_VALID(a, i)) != zero) i++;                                  \
    }                                                                                                       \
    break
    switch (a->type) {
    case MOXI_FLOAT64: MX_NEXT(double, && !mx_negative_zero(x[i]));
    case MOXI_FLOAT32: MX_NEXT(float, && !mx_negative_zero((double)x[i]));
    case MOXI_BOOL:
        while (i < end && (!MOXI_BIT((const uint8_t *)a->data, i) && MOXI_IS_VALID(a, i)) != zero) i++;
        break;
    default: /* signed or not is the same here */
        switch (mx_elem_size(a->type)) {
        case 1: MX_NEXT(uint8_t, );
        case 2: MX_NEXT(uint16_t, );
        case 4: MX_NEXT(uint32_t, );
        default: MX_NEXT(uint64_t, );
        }
    }
#undef MX_NEXT
    return i;
}

/* A stored zero of a sparse matrix that leaves out its zeros is a missing cell (F10.2). Makes
 * the bitmap that says so, when there is one. */
static int mx_find_missing(mx_call *call, mx_chunk *c)
{
    const uint64_t n = c->val.length;
    uint64_t i = mx_next(&c->val, 0, n, 1);
    if (i == n) return MOXI_OK;
    c->present = (uint8_t *)mx_alloc(call->al, mx_bitmap_bytes(n));
    if (c->present == NULL) return mx_fail(&call->err, MOXI_E_NOMEM, "out of memory");
    memset(c->present, 0xFF, (size_t)mx_bitmap_bytes(n));
    for (; i < n; i = mx_next(&c->val, i + 1, n, 1)) c->present[i >> 3] &= (uint8_t)~(1u << (i & 7));
    return MOXI_OK;
}

/* The rules for a sparse chunk that need its data (D10.2, D10.3). */
static int mx_check_sparse(const moxi_file *f, mx_call *call, uint32_t number, uint32_t k, const mx_chunk *c)
{
    const moxi_matrix *x = &f->m.matrices[number];
    const uint64_t *o = (const uint64_t *)c->off.data;
    const uint32_t *idx = (const uint32_t *)c->idx.data;
    const int sym = (x->flags & MOXI_MATRIX_SYMMETRIC) != 0;
    uint64_t r, j;
    if (o[0] != 0 || o[c->row_count] != c->idx.length)
        return mx_fail(&call->err, MOXI_E_FORMAT, "matrix %u, chunk %u: offsets do not span the entries (D10.3)", number, k);
    for (r = 0; r < c->row_count; r++)
        if (o[r + 1] < o[r] || o[r + 1] > c->idx.length)
            return mx_fail(&call->err, MOXI_E_FORMAT, "matrix %u, chunk %u: offsets decrease or overrun (D10.3)", number, k);
    for (r = 0; r < c->row_count; r++)
        for (j = o[r]; j < o[r + 1]; j++) {
            if (sym && idx[j] > c->row_start + r && idx[j] < x->n_cols)
                return mx_fail(&call->err, MOXI_E_FORMAT, "matrix %u, chunk %u: a cell above the diagonal is stored in row %" PRIu64 " (D10.2)", number, k,
                               MX_U(c->row_start + r));
            if (idx[j] >= x->n_cols || (j > o[r] && idx[j] <= idx[j - 1]))
                return mx_fail(&call->err, MOXI_E_FORMAT, "matrix %u, chunk %u: column numbers are out of range or out of order in row %" PRIu64 " (D10.3)",
                               number, k, MX_U(c->row_start + r));
        }
    return MOXI_OK;
}

/* Decodes chunk k of a matrix and checks it. After a failure there is nothing to
 * free. */
static int mx_read_chunk(const moxi_file *f, mx_call *call, uint32_t number, uint32_t k, mx_chunk *c)
{
    const moxi_matrix *x = &f->m.matrices[number];
    const moxi_chunk *rec = &f->m.chunks[x->first_chunk + k];
    int rc = MOXI_OK;
    memset(c, 0, sizeof *c);
    c->row_start = rec->row_start;
    c->row_count = rec->row_count;
    if (mx_is_sparse(x)) {
        rc = mx_read_array(f, call, rec->indices_array, &c->idx);
        if (rc == MOXI_OK) rc = mx_read_array(f, call, rec->offsets_array, &c->off);
    }
    if (rc == MOXI_OK && rec->values_array != MOXI_NONE) rc = mx_read_array(f, call, rec->values_array, &c->val);
    if (rc == MOXI_OK && rec->values_array == MOXI_NONE) { /* every entry is true */
        uint64_t size = mx_bitmap_bytes(c->idx.length);
        uint8_t *ones = (uint8_t *)mx_alloc(call->al, size);
        if (ones == NULL) rc = mx_fail(&call->err, MOXI_E_NOMEM, "out of memory");
        else if (size > 0) memset(ones, 0xFF, (size_t)size);
        c->val.type = MOXI_BOOL;
        c->val.length = c->idx.length;
        c->val.data = ones;
    }
    if (rc == MOXI_OK && mx_is_sparse(x)) rc = mx_check_sparse(f, call, number, k, c);
    if (rc == MOXI_OK && mx_is_sparse(x) && (x->flags & MOXI_MATRIX_IMPLICIT_MISSING) == 0) rc = mx_find_missing(call, c);
    c->values = mx_array_values(&c->val);
    if (c->present != NULL) c->values.validity = c->present;
    if (rc != MOXI_OK) mx_free_chunk(call, c);
    return rc;
}

/* What both ways of reading a matrix begin with: the number of the matrix, the
 * range of rows and the type. */
static int mx_read_args(const moxi_file *f, mx_call *call, uint32_t number, uint64_t first, uint64_t *n_rows, uint8_t *type)
{
    const moxi_matrix *x;
    if (number >= f->m.n_matrices) return mx_fail(&call->err, MOXI_E_ARG, "matrix %u does not exist", number);
    x = &f->m.matrices[number];
    if (first > x->n_rows || (*n_rows != MOXI_ALL && *n_rows > x->n_rows - first))
        return mx_fail(&call->err, MOXI_E_ARG, "matrix %u has %" PRIu64 " rows, and not all that are asked for", number, MX_U(x->n_rows));
    if (*n_rows == MOXI_ALL) *n_rows = x->n_rows - first;
    if (*type == 0) *type = x->elem_type == MOXI_BOOL ? MOXI_UINT8 : x->elem_type;
    if (!mx_is_numeric(*type)) return mx_fail(&call->err, MOXI_E_ARG, "matrices are read as int8 to float64");
    return MOXI_OK;
}

static int mx_misfit(mx_call *call, uint32_t number, uint8_t type)
{
    return mx_fail(&call->err, MOXI_E_RANGE, "matrix %u has a value that cannot be read as %s", number, moxi_type_name(type));
}

/* Is chunk k needed for rows first .. end-1? The other half of a row of a
 * symmetric matrix is in the rows after it. */
static int mx_chunk_needed(const moxi_file *f, const moxi_matrix *x, uint32_t k, uint64_t first, uint64_t end)
{
    const moxi_chunk *c = &f->m.chunks[x->first_chunk + k];
    return c->row_start + c->row_count > first && (c->row_start < end || (x->flags & MOXI_MATRIX_SYMMETRIC) != 0) && first < end;
}

/* Makes n cells missing: *missing, when there is one, and no bit set. */
static void mx_all_missing(void *data, uint8_t *validity, const void *missing, uint64_t n, unsigned es)
{
    uint64_t i;
    if (validity != NULL) memset(validity, 0, (size_t)mx_bitmap_bytes(n));
    for (i = 0; i < n && missing != NULL; i++) memcpy((uint8_t *)data + i * es, missing, es);
}

static int mx_read_dense(const moxi_file *f, mx_call *call, uint32_t number, uint64_t first, uint64_t n_rows, moxi_dense *out)
{
    const moxi_matrix *x;
    uint64_t cells, end, nc, r, i, j, to[MX_RUN], across, down, stored = 0;
    uint32_t k;
    unsigned es;
    int rc, sym, implicit_missing;
    if ((rc = mx_read_args(f, call, number, first, &n_rows, &out->type)) != MOXI_OK) return rc;
    x = &f->m.matrices[number];
    nc = x->n_cols;
    es = mx_elem_size(out->type);
    sym = (x->flags & MOXI_MATRIX_SYMMETRIC) != 0;
    implicit_missing = (x->flags & MOXI_MATRIX_IMPLICIT_MISSING) != 0;
    if (!mx_mul(n_rows, nc, &cells) || cells > (uint64_t)SIZE_MAX / es)
        return mx_fail(&call->err, MOXI_E_LIMIT, "matrix %u is too large to hold densely", number);
    out->n_missing = 0;
    if (cells == 0) return MOXI_OK; /* also when the file claims any number of rows */
    if (out->data == NULL) return mx_fail(&call->err, MOXI_E_ARG, "there is no memory for the cells");
    memset(out->data, 0, (size_t)(cells * es));
    if (implicit_missing) {
        mx_all_missing(out->data, out->validity, out->missing, cells, es);
    } else if (out->validity != NULL) {
        memset(out->validity, 0xFF, (size_t)mx_bitmap_bytes(cells));
        if (cells % 8 != 0) out->validity[cells / 8] = (uint8_t)((1u << (cells % 8)) - 1u);
    }
    end = first + n_rows;
    /* Steps from a cell to the next one in its row and in its column. */
    across = out->by_column ? n_rows : 1;
    down = out->by_column ? 1 : nc;
    for (k = 0; k < x->n_chunks && rc == MOXI_OK; k++) {
        mx_chunk c;
        uint64_t at = 0;
        if (!mx_chunk_needed(f, x, k, first, end)) continue;
        if ((rc = mx_read_chunk(f, call, number, k, &c)) != MOXI_OK) return rc;
#define MX_COPY(FROM, N, TO)                                                                                                 \
    if (rc == MOXI_OK && mx_copy(&c.values, FROM, N, out->type, out->data, TO, out->missing, out->validity, 1, &out->n_missing) != MOXI_OK) \
        rc = mx_misfit(call, number, out->type)
        for (r = c.row_start; r < c.row_start + c.row_count && rc == MOXI_OK; r++) {
            const int wanted = r >= first && r < end;
            /* the cells above the diagonal that this row stands for, too: rows first to top - 1 of column r */
            const uint64_t top = !sym ? first : r < end ? r : end;
            if (!mx_is_sparse(x)) {
                uint64_t width = sym ? r + 1 : nc;
                if (wanted) MX_COPY(mx_from(at, 1), width, mx_from((r - first) * down, across));
                if (top > first) MX_COPY(mx_from(at + first, 1), top - first, mx_from(r * across, down));
                at += width;
            } else {
                const uint64_t *o = (const uint64_t *)c.off.data + (r - c.row_start);
                const uint32_t *idx = (const uint32_t *)c.idx.data;
                for (i = o[0]; i < o[1]; i += MX_RUN) {
                    uint64_t n = o[1] - i < MX_RUN ? o[1] - i : MX_RUN;
                    for (j = 0; j < n; j++) to[j] = wanted ? (r - first) * down + idx[i + j] * across : MX_SKIP;
                    if (wanted) MX_COPY(mx_from(i, 1), n, mx_listed(to, 0));
                    stored += wanted ? n : 0;
                    if (!sym) continue;
                    for (j = 0; j < n; j++) {
                        to[j] = idx[i + j] >= first && idx[i + j] < top ? (idx[i + j] - first) * down + r * across : MX_SKIP;
                        stored += to[j] != MX_SKIP;
                    }
                    MX_COPY(mx_from(i, 1), n, mx_listed(to, 0));
                }
            }
        }
#undef MX_COPY
        mx_free_chunk(call, &c);
    }
    if (implicit_missing) out->n_missing = cells - stored;
    return rc;
}

/* A dense matrix whose cells follow each other in memory, or are in one array. */
static int mx_read_matrix_array(const moxi_file *f, mx_call *call, uint32_t number, uint8_t type, moxi_array *out)
{
    const moxi_matrix *x;
    const unsigned es = mx_elem_size(type);
    uint64_t cells, n = 0;
    uint32_t k;
    int rc = MOXI_OK;
    memset(out, 0, sizeof *out);
    if (number >= f->m.n_matrices) return mx_fail(&call->err, MOXI_E_ARG, "matrix %u does not exist", number);
    x = &f->m.matrices[number];
    if (mx_is_sparse(x) || (x->flags & MOXI_MATRIX_SYMMETRIC) != 0 || x->elem_type != type || es == 0 || x->n_chunks == 0 ||
        !mx_mul(x->n_rows, x->n_cols, &cells))
        return MOXI_OK;
    if (x->n_chunks > 1 && f->held == NULL && f->mem == NULL) return MOXI_OK; /* each would be decoded for itself */
    for (k = 0; k < x->n_chunks && rc == MOXI_OK; k++) {
        moxi_array a;
        const uint32_t no = f->m.chunks[x->first_chunk + k].values_array;
        if (x->n_chunks > 1 && f->held != NULL && f->held[no]->file != NULL) break;
        if ((rc = mx_read_array(f, call, no, &a)) != MOXI_OK) break;
        if (k == 0) {
            *out = a;
            n = a.length;
            if (x->n_chunks > 1 && ((a.owner_ == NULL && !(a.borrowed_ & MX_B_DATA)) || a.validity != NULL)) break;
        } else {
            const int follows = a.validity == NULL && (const uint8_t *)a.data == (const uint8_t *)out->data + n * es && (a.owner_ != NULL || (a.borrowed_ & MX_B_DATA));
            n += follows ? a.length : 0;
            mx_free_array(call->al, &a);
            if (!follows) break;
        }
    }
    if (rc != MOXI_OK || n != cells) {
        mx_free_array(call->al, out);
        return rc;
    }
    out->length = cells;
    out->data_size = cells * es;
    return MOXI_OK;
}

int moxi_read_matrix_array(moxi_file *f, uint32_t number, uint8_t type, moxi_array *out)
{
    mx_call call;
    if (f == NULL || out == NULL) return MOXI_E_ARG;
    mx_begin(&call, f);
    return mx_end(f, &call, mx_read_matrix_array(f, &call, number, type, out));
}

int moxi_read_matrix_dense(moxi_file *f, uint32_t number, uint64_t first, uint64_t n_rows, moxi_dense *out)
{
    mx_call call;
    if (f == NULL || out == NULL) return MOXI_E_ARG;
    mx_begin(&call, f);
    return mx_end(f, &call, mx_read_dense(f, &call, number, first, n_rows, out));
}

/* A sparse matrix that grows. */
typedef struct mx_grow {
    uint64_t c_indices, c_values, c_validity; /* room for so many entries or bytes */
    uint64_t from[MX_RUN];                    /* entries to add, by their place in the chunk */
    uint32_t col[MX_RUN];
    uint64_t n;
} mx_grow;

static int mx_reserve_entries(mx_call *call, moxi_sparse *out, mx_grow *g, uint64_t more)
{
    const unsigned es = mx_elem_size(out->type);
    uint64_t n = out->n_entries, need, bytes;
    if (!mx_add(n, more, &need) || !mx_mul(need, es, &bytes) || mx_reserve(call->al, &out->indices, &g->c_indices, n, need, sizeof *out->indices) != MOXI_OK ||
        mx_reserve(call->al, &out->values, &g->c_values, n * es, bytes, 1) != MOXI_OK ||
        mx_reserve(call->al, &out->validity, &g->c_validity, mx_bitmap_bytes(n), mx_bitmap_bytes(need), 1) != MOXI_OK)
        return mx_fail(&call->err, MOXI_E_NOMEM, "out of memory");
    return MOXI_OK;
}

static int mx_flush_entries(mx_call *call, uint32_t number, moxi_sparse *out, mx_grow *g, const mx_chunk *c)
{
    int rc = mx_reserve_entries(call, out, g, g->n);
    if (rc != MOXI_OK) return rc;
    if (g->n > 0) memcpy(out->indices + out->n_entries, g->col, (size_t)g->n * sizeof g->col[0]);
    if (mx_copy(&c->values, mx_listed(g->from, 0), g->n, out->type, out->values, mx_from(out->n_entries, 1), out->missing, out->validity, 1,
                &out->n_missing) != MOXI_OK)
        return mx_misfit(call, number, out->type);
    out->n_entries += g->n;
    g->n = 0;
    return MOXI_OK;
}

/* Puts other entries in place of those of a matrix: entry i is the old entry
 * from[i]. Takes over offsets and indices. */
static int mx_rearrange(mx_call *call, moxi_sparse *out, uint64_t *offsets, uint32_t *indices, const uint64_t *from, uint64_t n)
{
    const unsigned es = mx_elem_size(out->type);
    moxi_values old;
    void *values = mx_calloc(call->al, n, es);
    uint8_t *validity = (uint8_t *)mx_calloc(call->al, mx_bitmap_bytes(n), 1);
    memset(&old, 0, sizeof old);
    old.data = out->values;
    old.type = out->type;
    mx_free(call->al, out->offsets);
    mx_free(call->al, out->indices);
    out->offsets = offsets;
    out->indices = indices;
    if (values != NULL && validity != NULL) {
        uint64_t i, ignored = 0;
        out->n_missing = 0;
        for (i = 0; i < n; i++) {
            if (MOXI_BIT(out->validity, from[i])) validity[i >> 3] |= (uint8_t)(1u << (i & 7));
            else out->n_missing++;
        }
        mx_copy(&old, mx_listed(from, 0), n, out->type, values, mx_from(0, 1), NULL, NULL, 1, &ignored); /* the same type, so it fits */
    }
    mx_free(call->al, out->values);
    mx_free(call->al, out->validity);
    out->values = values;
    out->validity = validity;
    out->n_entries = n;
    return values != NULL && validity != NULL ? MOXI_OK : mx_fail(&call->err, MOXI_E_NOMEM, "out of memory");
}

/* From the lower triangle, rows `first` on, to rows first .. first + n_rows - 1
 * of the whole matrix. Row r of that is row r of the lower triangle and then,
 * below the diagonal, its column r. */
static int mx_mirror(mx_call *call, moxi_sparse *out, uint64_t first, uint64_t n_rows, uint64_t n_stored_rows)
{
    uint64_t *off2 = NULL, *from2 = NULL, *offsets = NULL, *from = NULL, r, i, n = 0;
    uint32_t *idx2 = NULL, *indices = NULL;
    int pass, rc = mx_transpose(call->al, n_stored_rows, out->n_cols, out->offsets, out->indices, &off2, &idx2, &from2);
    if (rc == MOXI_OK) offsets = (uint64_t *)mx_calloc(call->al, n_rows + 1, sizeof *offsets);
    if (offsets == NULL) rc = MOXI_E_NOMEM;
    for (pass = 0; pass < 2 && rc == MOXI_OK; pass++) { /* count, then fill */
        for (n = 0, r = 0; r < n_rows; r++) {
            for (i = out->offsets[r]; i < out->offsets[r + 1]; i++, n++)
                if (pass == 1) indices[n] = out->indices[i], from[n] = i;
            for (i = off2[first + r]; i < off2[first + r + 1]; i++) {
                if (idx2[i] <= r) continue;
                if (pass == 1) indices[n] = (uint32_t)(first + idx2[i]), from[n] = from2[i];
                n++;
            }
            offsets[r + 1] = n;
        }
        if (pass == 1) break;
        indices = (uint32_t *)mx_calloc(call->al, n, sizeof *indices);
        from = (uint64_t *)mx_calloc(call->al, n, sizeof *from);
        if (indices == NULL || from == NULL) rc = MOXI_E_NOMEM;
    }
    if (rc == MOXI_OK) {
        rc = mx_rearrange(call, out, offsets, indices, from, n);
    } else {
        mx_free(call->al, offsets);
        mx_free(call->al, indices);
        mx_fail(&call->err, rc, "out of memory");
    }
    mx_free(call->al, off2);
    mx_free(call->al, idx2);
    mx_free(call->al, from2);
    mx_free(call->al, from);
    return rc;
}

static void mx_free_sparse(const moxi_allocator *al, moxi_sparse *s)
{
    mx_free(al, s->offsets);
    mx_free(al, s->indices);
    mx_free(al, s->values);
    mx_free(al, s->validity);
    s->offsets = NULL;
    s->indices = NULL;
    s->values = NULL;
    s->validity = NULL;
}

void moxi_free_sparse(moxi_file *f, moxi_sparse *s)
{
    if (f != NULL && s != NULL) mx_free_sparse(&f->al, s);
}

/* Adds the entries of a chunk that are in rows first .. end-1, or stand for some
 * that are. */
static int mx_add_chunk_entries(const moxi_file *f, mx_call *call, uint32_t number, const mx_chunk *c, uint64_t first, uint64_t end, moxi_sparse *out, mx_grow *g)
{
    const moxi_matrix *x = &f->m.matrices[number];
    const int sym = (x->flags & MOXI_MATRIX_SYMMETRIC) != 0, dense = !mx_is_sparse(x);
    const uint32_t *idx = (const uint32_t *)c->idx.data;
    uint64_t r, i, base = 0, to;
    int rc = MOXI_OK;
    if (!dense) rc = mx_reserve_entries(call, out, g, c->idx.length); /* as many at most */
    for (r = c->row_start; r < c->row_start + c->row_count && rc == MOXI_OK && (r < end || sym); r++, base = to) {
        if (!dense) base = ((const uint64_t *)c->off.data)[r - c->row_start];
        to = !dense ? ((const uint64_t *)c->off.data)[r - c->row_start + 1] : base + (sym ? r + 1 : x->n_cols);
        if (r < first) continue;
        for (i = dense ? mx_next(&c->val, base, to, 0) : base; i < to && rc == MOXI_OK; i = dense ? mx_next(&c->val, i + 1, to, 0) : i + 1) {
            uint64_t col = dense ? i - base : idx[i];
            if (r >= end && (col < first || col >= end)) continue;
            g->from[g->n] = i;
            g->col[g->n++] = (uint32_t)col;
            if (g->n == MX_RUN) rc = mx_flush_entries(call, number, out, g, c);
        }
        out->offsets[r - first + 1] = out->n_entries + g->n;
    }
    return rc == MOXI_OK ? mx_flush_entries(call, number, out, g, c) : rc;
}

/* Rows first .. end-1 of a matrix that is not symmetric, in compressed columns. The chunks
 * are read twice, first to count and then to fill, so that nothing is held but the result
 * and one of them; when only one is needed, it stays. out->offsets has room for one more. */
static int mx_read_columns(const moxi_file *f, mx_call *call, uint32_t number, uint64_t first, uint64_t end, moxi_sparse *out)
{
    const moxi_matrix *x = &f->m.matrices[number];
    const int dense = !mx_is_sparse(x);
    const unsigned es = mx_elem_size(out->type);
    uint64_t *next = out->offsets + 1; /* where column c goes next is next[c]; it ends as the end of c */
    uint64_t r, i, j, base, stop, to[MX_RUN], from[MX_RUN], n_run = 0;
    uint32_t k, needed = 0;
    int pass, held = 0, rc = MOXI_OK;
    mx_chunk c;
    for (k = 0; k < x->n_chunks; k++) needed += (uint32_t)mx_chunk_needed(f, x, k, first, end);
    for (pass = 0; pass < 2 && rc == MOXI_OK; pass++) {
        if (pass == 1) { /* from the number of entries of each column to the place of its first */
            for (i = 0, base = 0; i < x->n_cols; i++) {
                const uint64_t n = next[i];
                next[i] = base;
                base += n;
            }
            out->n_entries = base;
            out->indices = (uint32_t *)mx_calloc(call->al, base, sizeof *out->indices);
            out->values = mx_calloc(call->al, base, es);
            out->validity = (uint8_t *)mx_calloc(call->al, mx_bitmap_bytes(base), 1);
            if (out->indices == NULL || out->values == NULL || out->validity == NULL) {
                if (held) mx_free_chunk(call, &c);
                return mx_fail(&call->err, MOXI_E_NOMEM, "out of memory");
            }
        }
        for (k = 0; k < x->n_chunks && rc == MOXI_OK; k++) {
            if (!mx_chunk_needed(f, x, k, first, end)) continue;
            if (!held && (rc = mx_read_chunk(f, call, number, k, &c)) != MOXI_OK) break;
            held = 1;
            for (r = c.row_start > first ? c.row_start : first; r < c.row_start + c.row_count && r < end && rc == MOXI_OK; r++) {
                base = dense ? (r - c.row_start) * x->n_cols : ((const uint64_t *)c.off.data)[r - c.row_start];
                stop = dense ? base + x->n_cols : ((const uint64_t *)c.off.data)[r - c.row_start + 1];
                for (i = dense ? mx_next(&c.val, base, stop, 0) : base; i < stop; i = dense ? mx_next(&c.val, i + 1, stop, 0) : i + 1) {
                    j = dense ? i - base : ((const uint32_t *)c.idx.data)[i];
                    if (pass == 0) {
                        next[j]++;
                        continue;
                    }
                    if (next[j] >= out->n_entries) {
                        mx_free_chunk(call, &c);
                        return mx_fail(&call->err, MOXI_E_IO, "the file has changed while it was read");
                    }
                    out->indices[next[j]] = (uint32_t)(r - first);
                    from[n_run] = i;
                    to[n_run++] = next[j]++;
                    if (n_run < MX_RUN) continue;
                    if (mx_copy(&c.values, mx_listed(from, 0), n_run, out->type, out->values, mx_listed(to, 0), out->missing, out->validity, 1, &out->n_missing) != MOXI_OK)
                        rc = mx_misfit(call, number, out->type);
                    n_run = 0;
                    if (rc != MOXI_OK) break;
                }
            }
            if (rc == MOXI_OK && mx_copy(&c.values, mx_listed(from, 0), n_run, out->type, out->values, mx_listed(to, 0), out->missing, out->validity, 1, &out->n_missing) != MOXI_OK)
                rc = mx_misfit(call, number, out->type);
            n_run = 0;
            if (needed == 1 && pass == 0 && rc == MOXI_OK) continue;
            mx_free_chunk(call, &c);
            held = 0;
        }
    }
    return rc;
}

/* Counts the cells that are missing because they are not listed, too, and drops a bitmap
 * that says nothing. After a failure nothing is left. */
static int mx_end_sparse(mx_call *call, moxi_sparse *out, int rc)
{
    if (rc != MOXI_OK) {
        mx_free_sparse(call->al, out);
        return rc;
    }
    if (out->implicit_missing) out->n_missing = out->n_rows * out->n_cols - out->n_entries; /* both are below 2^32 */
    if (out->n_missing == 0) {
        mx_free(call->al, out->validity);
        out->validity = NULL;
    }
    return rc;
}

static int mx_read_sparse(const moxi_file *f, mx_call *call, uint32_t number, uint64_t first, uint64_t n_rows, moxi_sparse *out)
{
    const moxi_matrix *x;
    mx_grow *g;
    uint64_t rows, limit;
    uint32_t k;
    int rc, sym;
    out->implicit_missing = 0;
    out->n_rows = out->n_cols = out->n_entries = out->n_missing = 0;
    out->offsets = NULL;
    out->indices = NULL;
    out->values = NULL;
    out->validity = NULL;
    if ((rc = mx_read_args(f, call, number, first, &n_rows, &out->type)) != MOXI_OK) return rc;
    x = &f->m.matrices[number];
    out->implicit_missing = (x->flags & MOXI_MATRIX_IMPLICIT_MISSING) != 0;
    sym = (x->flags & MOXI_MATRIX_SYMMETRIC) != 0;
    rows = sym ? x->n_rows - first : n_rows; /* those to look at */
    limit = f->max_block / 8; /* as many identifiers would be beyond the limit, too (D17.2) */
    if (rows >= limit || (out->by_column && x->n_cols >= limit))
        return mx_fail(&call->err, MOXI_E_LIMIT, "matrix %u is %" PRIu64 " x %" PRIu64 ", which exceeds the limit", number, MX_U(x->n_rows), MX_U(x->n_cols));
    out->n_rows = n_rows;
    out->n_cols = x->n_cols;
    if (out->by_column && !sym) {
        out->offsets = (uint64_t *)mx_calloc(call->al, x->n_cols + 1, sizeof *out->offsets);
        rc = out->offsets != NULL ? mx_read_columns(f, call, number, first, first + n_rows, out) : mx_fail(&call->err, MOXI_E_NOMEM, "out of memory");
        return mx_end_sparse(call, out, rc);
    }
    out->offsets = (uint64_t *)mx_calloc(call->al, rows + 1, sizeof *out->offsets);
    g = (mx_grow *)mx_calloc(call->al, 1, sizeof *g);
    if (out->offsets == NULL || g == NULL) rc = mx_fail(&call->err, MOXI_E_NOMEM, "out of memory");
    else rc = mx_reserve_entries(call, out, g, 1);
    for (k = 0; k < x->n_chunks && rc == MOXI_OK; k++) {
        mx_chunk c;
        if (!mx_chunk_needed(f, x, k, first, first + n_rows)) continue;
        if ((rc = mx_read_chunk(f, call, number, k, &c)) != MOXI_OK) break;
        rc = mx_add_chunk_entries(f, call, number, &c, first, first + n_rows, out, g);
        mx_free_chunk(call, &c);
    }
    mx_free(call->al, g);
    if (rc == MOXI_OK && sym && n_rows > 0) rc = mx_mirror(call, out, first, n_rows, rows);
    if (rc == MOXI_OK && out->by_column && n_rows != x->n_rows) { /* a whole symmetric one is the same by column */
        uint64_t *offsets, *from;
        uint32_t *indices;
        rc = mx_transpose(call->al, n_rows, x->n_cols, out->offsets, out->indices, &offsets, &indices, &from);
        if (rc == MOXI_OK) {
            rc = mx_rearrange(call, out, offsets, indices, from, out->n_entries);
        } else {
            mx_fail(&call->err, rc, "out of memory");
            mx_free(call->al, offsets);
            mx_free(call->al, indices);
        }
        mx_free(call->al, from);
    }
    return mx_end_sparse(call, out, rc);
}

int moxi_read_matrix_sparse(moxi_file *f, uint32_t number, uint64_t first, uint64_t n_rows, moxi_sparse *out)
{
    mx_call call;
    if (f == NULL || out == NULL) return MOXI_E_ARG;
    mx_begin(&call, f);
    return mx_end(f, &call, mx_read_sparse(f, &call, number, first, n_rows, out));
}

/* ---- full validation ----------------------------------------------------- */

/* Are the elements of a decoded string array all distinct (and, when asked,
 * non-empty)? */
static int mx_strings_distinct(mx_call *call, const moxi_array *a, int need_nonempty, const char *what, uint32_t no,
                               const char *section)
{
    const uint64_t *off = (const uint64_t *)a->data;
    mx_key *keys;
    uint64_t i;
    int rc = MOXI_OK;
    keys = (mx_key *)mx_calloc(call->al, a->length, sizeof *keys);
    if (keys == NULL) return mx_fail(&call->err, MOXI_E_NOMEM, "out of memory");
    for (i = 0; i < a->length && rc == MOXI_OK; i++) {
        uint64_t len = off[i + 1] - off[i];
        if (len > 0xFFFFFFFFu) rc = mx_fail(&call->err, MOXI_E_UNSUPPORTED, "%s %u: an element is longer than 4 GiB", what, no);
        else if (need_nonempty && len == 0) rc = mx_fail(&call->err, MOXI_E_FORMAT, "%s %u: element %" PRIu64 " is empty (%s)", what, no, MX_U(i), section);
        keys[i].group = 0;
        keys[i].ptr = (const char *)a->extra + off[i];
        keys[i].len = (uint32_t)len;
    }
    if (rc == MOXI_OK && mx_same_keys(keys, a->length, mx_key_cmp) > 0)
        rc = mx_fail(&call->err, MOXI_E_FORMAT, "%s %u: two elements are the same (%s)", what, no, section);
    mx_free(call->al, keys);
    return rc;
}

/* Every value of a map is an entry of the axis, and none repeats (D10.1). */
static int mx_validate_map(const moxi_file *f, mx_call *call, uint32_t array_no, uint64_t axis_length, uint32_t matrix_no)
{
    moxi_array a;
    uint64_t i;
    uint8_t *seen;
    int rc = mx_read_array(f, call, array_no, &a);
    if (rc != MOXI_OK) return rc;
    seen = (uint8_t *)mx_calloc(call->al, mx_bitmap_bytes(axis_length), 1);
    if (seen == NULL) rc = mx_fail(&call->err, MOXI_E_NOMEM, "out of memory");
    for (i = 0; i < a.length && rc == MOXI_OK; i++) {
        uint32_t v = ((const uint32_t *)a.data)[i];
        if (v >= axis_length || MOXI_BIT(seen, v))
            rc = mx_fail(&call->err, MOXI_E_FORMAT, "matrix %u: a map value is out of range or repeated (D10.1)", matrix_no);
        else seen[v >> 3] |= (uint8_t)(1u << (v & 7));
    }
    mx_free(call->al, seen);
    mx_free_array(call->al, &a);
    return rc;
}

static int mx_check_parents(const moxi_allocator *al, const uint32_t *parent, uint64_t total, uint64_t n, mx_err *e)
{
    uint8_t *has_child;
    uint64_t i;
    int rc = MOXI_OK;
    if (total < n) return mx_fail(e, MOXI_E_FORMAT, "there are fewer nodes than entries of the axis (D11.2)");
    if (total > MX_MAX_ENTRIES) return mx_fail(e, MOXI_E_FORMAT, "there are more than 2^32 - 2 nodes (D11.2)");
    has_child = (uint8_t *)mx_calloc(al, total - n, 1);
    if (has_child == NULL) return mx_fail(e, MOXI_E_NOMEM, "out of memory");
    for (i = 0; i < total && rc == MOXI_OK; i++) {
        uint32_t p = parent[i];
        if (p == MOXI_NONE) {
            if (i >= n && i != total - 1) rc = mx_fail(e, MOXI_E_FORMAT, "internal node %" PRIu64 " has no parent and is not the root (D11.2)", MX_U(i));
        } else if (p < n || p <= i || p >= total) {
            rc = mx_fail(e, MOXI_E_FORMAT, "the parent of node %" PRIu64 " is not an internal node that comes after it (D11.2)", MX_U(i));
        } else {
            has_child[p - n] = 1;
        }
    }
    for (i = 0; i < total - n && rc == MOXI_OK; i++)
        if (!has_child[i]) rc = mx_fail(e, MOXI_E_FORMAT, "internal node %" PRIu64 " has no children (D11.2)", MX_U(n + i));
    mx_free(al, has_child);
    return rc;
}

int moxi_check_tree(const uint32_t *parent, uint64_t n_nodes, uint64_t n_tips, char *err, size_t err_size)
{
    moxi_allocator al;
    mx_err e;
    int rc;
    if (parent == NULL && n_nodes > 0) return MOXI_E_ARG;
    memset(&al, 0, sizeof al);
    e.msg[0] = '\0';
    rc = mx_check_parents(&al, parent, n_nodes, n_tips, &e);
    if (err != NULL && err_size > 0) snprintf(err, err_size, "%s", e.msg);
    return rc;
}

static int mx_validate_tree(const moxi_file *f, mx_call *call, uint32_t no)
{
    const moxi_tree *t = &f->m.trees[no];
    uint64_t n = f->m.axes[t->axis].length, i;
    moxi_array pa, la;
    const uint32_t *parent;
    const double *len;
    int rc;
    memset(&la, 0, sizeof la);
    rc = mx_read_array(f, call, t->parent_array, &pa);
    if (rc != MOXI_OK) return rc;
    parent = (const uint32_t *)pa.data;
    rc = mx_prefix(&call->err, mx_check_parents(call->al, parent, t->n_nodes, n, &call->err), "tree %u", no);
    if (rc == MOXI_OK && t->length_array != MOXI_NONE) {
        rc = mx_read_array(f, call, t->length_array, &la);
        len = (const double *)la.data; /* zero where it is missing */
        for (i = 0; i < n && rc == MOXI_OK; i++)
            if (parent[i] == MOXI_NONE && len[i] != 0.0)
                rc = mx_fail(&call->err, MOXI_E_FORMAT, "tree %u: tip %" PRIu64 " is not in the tree but has a branch length (D11.3)", no, MX_U(i));
    }
    mx_free_array(call->al, &pa);
    mx_free_array(call->al, &la);
    return rc;
}

static int mx_verify_sha256(const moxi_file *f, mx_call *call)
{
    mx_sha256 sha;
    uint8_t digest[32], *buf;
    uint64_t pos = 0, size;
    const uint64_t step = 1u << 16;
    if (f->held != NULL) return mx_fail(&call->err, MOXI_E_ARG, "a dataset in memory has no hash");
    size = f->src.size - sizeof digest; /* the hash itself is last */
    buf = (uint8_t *)mx_alloc(call->al, step);
    if (buf == NULL) return mx_fail(&call->err, MOXI_E_NOMEM, "out of memory");
    mx_sha256_init(&sha);
    while (pos < size) {
        uint64_t n = size - pos < step ? size - pos : step;
        if (f->src.read_at(f->src.ctx, pos, buf, (size_t)n) != 0) {
            mx_free(call->al, buf);
            return mx_fail(&call->err, MOXI_E_IO, "cannot read %" PRIu64 " bytes at offset %" PRIu64, MX_U(n), MX_U(pos));
        }
        mx_sha256_update(&sha, buf, n);
        pos += n;
    }
    mx_free(call->al, buf);
    mx_sha256_final(&sha, digest);
    if (memcmp(digest, f->info.sha256, 32) != 0)
        return mx_fail(&call->err, MOXI_E_CHECKSUM, "the SHA-256 at the end does not match the bytes before it (D4.1)");
    return MOXI_OK;
}

int moxi_verify_sha256(moxi_file *f)
{
    mx_call call;
    if (f == NULL) return MOXI_E_ARG;
    mx_begin(&call, f);
    return mx_end(f, &call, mx_verify_sha256(f, &call));
}

/* The text of an attribute, for mx_texts. */
typedef struct mx_file_texts {
    const moxi_file *f;
    mx_call *call;
} mx_file_texts;

static int mx_file_text(void *ctx, uint32_t array_no, moxi_str *out, mx_err *e)
{
    const mx_file_texts *t = (const mx_file_texts *)ctx;
    moxi_array a;
    moxi_str s;
    int rc = mx_read_array(t->f, t->call, array_no, &a);
    if (rc != MOXI_OK) {
        if (e != &t->call->err) *e = t->call->err;
        return rc;
    }
    if ((rc = moxi_array_string(&a, 0, &s)) != MOXI_OK) rc = mx_fail(e, rc, "array %u: a name is longer than 4 GiB", array_no);
    else rc = mx_copy_str(t->call->al, s, out, e);
    mx_free_array(t->call->al, &a);
    return rc;
}

static mx_texts mx_texts_of(mx_file_texts *t, const moxi_file *f, mx_call *call)
{
    mx_texts x;
    t->f = f;
    t->call = call;
    x.read = mx_file_text;
    x.ctx = t;
    x.al = call->al;
    return x;
}

static int mx_default_matrix(const moxi_file *f, mx_call *call, uint32_t *matrix_no)
{
    mx_file_texts ft;
    const mx_texts t = mx_texts_of(&ft, f, call);
    const int rc = mx_named_matrix(&f->m, &t, matrix_no, &call->err);
    if (rc != MOXI_OK || *matrix_no != MOXI_NONE) return rc;
    if (f->m.n_matrices == 0) return mx_fail(&call->err, MOXI_E_ARG, "the file has no matrix");
    *matrix_no = 0;
    return MOXI_OK;
}

int moxi_default_matrix(moxi_file *f, uint32_t *matrix_no)
{
    mx_call call;
    if (f == NULL || matrix_no == NULL) return MOXI_E_ARG;
    mx_begin(&call, f);
    return mx_end(f, &call, mx_default_matrix(f, &call, matrix_no));
}

static int mx_validate(const moxi_file *f, mx_call *call)
{
    const mx_model *m;
    uint32_t i, chunk;
    int rc = MOXI_OK;
    m = &f->m;
    /* Every array decodes and obeys the rules for its type. */
    for (i = 0; i < m->n_arrays && rc == MOXI_OK; i++) {
        moxi_array a;
        rc = mx_read_array(f, call, i, &a);
        if (rc == MOXI_OK && a.logical == MOXI_L_ENUM) {
            moxi_array lv;
            rc = mx_read_array(f, call, a.child_array, &lv);
            if (rc == MOXI_OK) rc = mx_strings_distinct(call, &lv, 0, "enum levels of array", i, "D7.4");
            mx_free_array(call->al, &lv);
        }
        mx_free_array(call->al, &a);
    }
    for (i = 0; i < m->n_axes && rc == MOXI_OK; i++) {
        moxi_array ids;
        rc = mx_read_array(f, call, m->axes[i].ids_array, &ids);
        if (rc == MOXI_OK) rc = mx_strings_distinct(call, &ids, 1, "identifiers of axis", i, "D8.1");
        mx_free_array(call->al, &ids);
    }
    for (i = 0; i < m->n_matrices && rc == MOXI_OK; i++) {
        const moxi_matrix *x = &m->matrices[i];
        if (x->row_map != MOXI_NONE) rc = mx_validate_map(f, call, x->row_map, m->axes[x->row_axis].length, i);
        if (rc == MOXI_OK && x->col_map != MOXI_NONE && x->col_map != x->row_map)
            rc = mx_validate_map(f, call, x->col_map, m->axes[x->col_axis].length, i);
        for (chunk = 0; chunk < x->n_chunks && rc == MOXI_OK && mx_is_sparse(x); chunk++) { /* dense ones have no more rules */
            mx_chunk c;
            rc = mx_read_chunk(f, call, i, chunk, &c);
            if (rc == MOXI_OK) mx_free_chunk(call, &c);
        }
    }
    for (i = 0; i < m->n_trees && rc == MOXI_OK; i++) rc = mx_validate_tree(f, call, i);
    for (i = 0; i < m->n_levels && rc == MOXI_OK; i++) {
        /* a present value of a hierarchy level is never an empty string (D12) */
        moxi_array a, lv;
        const moxi_array *strs;
        uint64_t k;
        memset(&lv, 0, sizeof lv);
        rc = mx_read_array(f, call, m->fields[m->levels[i].field].array, &a);
        if (rc == MOXI_OK && a.logical == MOXI_L_ENUM) rc = mx_read_array(f, call, a.child_array, &lv);
        strs = a.logical == MOXI_L_ENUM ? &lv : &a;
        for (k = 0; rc == MOXI_OK && k < strs->length; k++) {
            const uint64_t *off = (const uint64_t *)strs->data;
            if (MOXI_IS_VALID(strs, k) && off[k + 1] == off[k])
                rc = mx_fail(&call->err, MOXI_E_FORMAT, "level %u: a present value is an empty string (D12)", i);
        }
        mx_free_array(call->al, &a);
        mx_free_array(call->al, &lv);
    }
    if (rc == MOXI_OK) {
        moxi_array a;
        moxi_str id;
        const uint32_t writer = moxi_find_attr(f, MOXI_OWNER_FILE, 0, "file_writer", 11); /* a dataset in memory may lack it */
        memset(&a, 0, sizeof a);
        if (writer != MOXI_NONE) rc = mx_read_array(f, call, m->attrs[writer].array, &a);
        if (rc == MOXI_OK && writer != MOXI_NONE && (moxi_array_string(&a, 0, &id) != MOXI_OK || id.len == 0))
            rc = mx_fail(&call->err, MOXI_E_FORMAT, "`file_writer` is empty (D15.1)");
        mx_free_array(call->al, &a);
        if (rc == MOXI_OK) {
            /* identifier, when it is present, is not empty (D15.4) */
            uint32_t no = moxi_find_attr(f, MOXI_OWNER_FILE, 0, "identifier", 10);
            if (no != MOXI_NONE) {
                rc = mx_read_array(f, call, m->attrs[no].array, &a);
                if (rc == MOXI_OK && MOXI_IS_VALID(&a, 0) && ((const uint64_t *)a.data)[1] == 0)
                    rc = mx_fail(&call->err, MOXI_E_FORMAT, "`identifier` is empty (D15.4)");
                mx_free_array(call->al, &a);
            }
        }
    }
    if (rc == MOXI_OK) {
        mx_file_texts ft;
        const mx_texts t = mx_texts_of(&ft, f, call);
        uint32_t ignored;
        rc = mx_named_matrix(m, &t, &ignored, &call->err);
    }
    for (i = 0; i < m->n_fields && rc == MOXI_OK; i++) {
        moxi_array v, r;
        uint64_t k;
        if (m->fields[i].reason_array == MOXI_NONE) continue;
        memset(&r, 0, sizeof r);
        rc = mx_read_array(f, call, m->fields[i].array, &v);
        if (rc == MOXI_OK) rc = mx_read_array(f, call, m->fields[i].reason_array, &r);
        for (k = 0; k < v.length && rc == MOXI_OK; k++)
            if (MOXI_IS_VALID(&v, k) && MOXI_IS_VALID(&r, k))
                rc = mx_fail(&call->err, MOXI_E_FORMAT, "field %u: element %" PRIu64 " has both a value and a reason for missing it (D9.4)", i, MX_U(k));
        mx_free_array(call->al, &v);
        mx_free_array(call->al, &r);
    }
    if (rc == MOXI_OK && f->held == NULL) rc = mx_verify_sha256(f, call);
    return rc;
}

int moxi_validate(moxi_file *f)
{
    mx_call call;
    if (f == NULL) return MOXI_E_ARG;
    mx_begin(&call, f);
    return mx_end(f, &call, mx_validate(f, &call));
}

/* ======================================================================== */
/*  Trees as Newick text                                                     */
/* ======================================================================== */

/* The reader began as a port of src/core/read_tree.c of the R package mieco
 * (https://github.com/cmmr/mieco, MIT License, copyright mieco authors). It scans the
 * text twice, front to back, with a stack of its own: once to count nodes and to check
 * that quotes, comments and parentheses are balanced, and once to build the tree.
 * moxi.h and c/cli/docs/newick.md say what it takes for what. */

/* ---- entries of an axis, by their identifiers ----------------------------- */

typedef struct mx_entry {
    const char *ptr;
    uint32_t len, no;
} mx_entry;

static int mx_entry_cmp(const void *pa, const void *pb)
{
    const mx_entry *a = (const mx_entry *)pa, *b = (const mx_entry *)pb;
    return mx_str_cmp(a->ptr, a->len, b->ptr, b->len);
}

/* The start of a text, for a message. */
static const char *mx_short(char out[64], const char *s, uint64_t len)
{
    size_t n = len < 60 ? (size_t)len : 60;
    while (n < len && n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    if (n > 0) memcpy(out, s, n);
    snprintf(out + n, 4, "%s", n < len ? "..." : "");
    return out;
}

/* The entry that has the identifier e, among n in order; MOXI_NONE when there is none. */
static uint32_t mx_find_entry(const mx_entry *ids, uint64_t n, const mx_entry *e)
{
    uint64_t from = 0, to = n;
    while (from < to) {
        const uint64_t mid = from + (to - from) / 2;
        if (mx_entry_cmp(&ids[mid], e) < 0) from = mid + 1;
        else to = mid;
    }
    return from < n && mx_entry_cmp(&ids[from], e) == 0 ? ids[from].no : MOXI_NONE;
}

/* Gives the caller the message. */
static void mx_tell(char *buf, size_t size, const mx_err *e)
{
    if (buf == NULL || size == 0) return;
    snprintf(buf, size, "%.*s", mx_cut(e->msg, size - 1), e->msg);
}

/* ---- numbers ------------------------------------------------------------- */

enum { MX_NUMBER = 40 };

static int mx_is_digit(char c) { return c >= '0' && c <= '9'; }

/* The decimal point of the locale, which strtod and printf use. */
static char mx_point(void)
{
    const struct lconv *lc = localeconv();
    return lc != NULL && lc->decimal_point != NULL && lc->decimal_point[0] != '\0' && lc->decimal_point[1] == '\0' ? lc->decimal_point[0] : '.';
}

/* Reads s[0 .. n-1], after which comes something that cannot belong to a number. Returns 0 when it
 * is none, and for the words nan and inf and a number that is too large for a double. x may be NULL. */
static int mx_real(const char *s, size_t n, double *x)
{
    char copy[512];
    const char point = mx_point();
    size_t i = n > 0 && (s[0] == '-' || s[0] == '+'), digits = 0;
    int whole = 1;
    double v;
    for (; i < n && mx_is_digit(s[i]); i++) digits++;
    if (i < n && s[i] == '.') {
        whole = 0;
        for (i++; i < n && mx_is_digit(s[i]); i++) digits++;
    }
    if (digits == 0) return 0;
    if (i < n && (s[i] == 'e' || s[i] == 'E')) {
        whole = 0;
        i++;
        if (i < n && (s[i] == '-' || s[i] == '+')) i++;
        if (i == n) return 0;
        while (i < n && mx_is_digit(s[i])) i++;
    }
    if (i != n) return 0;
    if (point != '.') {
        if (n >= sizeof copy) return 0;
        memcpy(copy, s, n);
        copy[n] = '\0';
        for (i = 0; i < n; i++)
            if (copy[i] == '.') copy[i] = point;
        s = copy;
    }
    v = strtod(s, NULL);
    if (v - v != 0) return 0;
    if (whole && v == 0) v = 0; /* the integer -0 has no sign */
    if (x != NULL) *x = v;
    return 1;
}

/* The shortest text that gives the same finite number again. */
static size_t mx_number_text(char out[MX_NUMBER], double v)
{
    int prec;
    char *p;
    if (v == 0) {
        strcpy(out, 1 / v < 0 ? "-0.0" : "0");
    } else if (v > -1e15 && v < 1e15 && v == (double)(int64_t)v) {
        snprintf(out, MX_NUMBER, "%.0f", v);
    } else {
        for (prec = 15; prec <= 17; prec++) {
            snprintf(out, MX_NUMBER, "%.*g", prec, v);
            if (strtod(out, NULL) == v) break;
        }
        for (p = out; *p != '\0'; p++)
            if (!mx_is_digit(*p) && *p != '-' && *p != '+' && *p != 'e') *p = '.';
    }
    return strlen(out);
}

/* ---- the memory of a tree -------------------------------------------------- */

/* All in one piece, with room for text_size bytes of names, which *text points to. */
static int mx_tree_new(const moxi_allocator *al, uint64_t n_tips, uint64_t n_nodes, uint64_t text_size, moxi_newick *t, char **text, mx_err *e)
{
    const uint64_t m = n_nodes - n_tips, bits = (n_nodes + 7) / 8 + (m + 7) / 8;
    uint64_t need;
    char *p;
    memset(t, 0, sizeof *t);
    if (n_nodes >= MOXI_NONE || text_size > UINT64_MAX / 4) return mx_fail(e, MOXI_E_LIMIT, "the tree has too many nodes");
    need = (n_nodes + m) * sizeof(double) + n_nodes * sizeof(moxi_str) + n_nodes * sizeof(uint32_t) + bits + n_tips + text_size + 1;
    p = (char *)mx_alloc(al, need);
    if (p == NULL) return mx_fail(e, MOXI_E_NOMEM, "out of memory");
    memset(p, 0, (size_t)(need - text_size));
    t->allocator = *al;
    t->memory = p;
    t->n_tips = n_tips;
    t->n_nodes = n_nodes;
    t->length = (double *)(void *)p;
    t->support = t->length + n_nodes;
    t->tip = (moxi_str *)(void *)(t->support + m);
    t->label = t->tip + n_tips;
    t->parent = (uint32_t *)(void *)(t->label + m);
    t->has_length = (uint8_t *)(t->parent + n_nodes);
    t->has_support = t->has_length + (n_nodes + 7) / 8;
    t->tip_quoted = t->has_support + (m + 7) / 8;
    *text = (char *)t->tip_quoted + n_tips;
    return MOXI_OK;
}

void moxi_free_newick(moxi_newick *t)
{
    if (t == NULL) return;
    mx_free(&t->allocator, t->memory);
    memset(t, 0, sizeof *t);
}

static void mx_set_bit(uint8_t *map, uint64_t i) { map[i >> 3] = (uint8_t)(map[i >> 3] | 1u << (i & 7)); }

/* What no node has is NULL. */
static void mx_tree_done(moxi_newick *t)
{
    const uint64_t m = t->n_nodes - t->n_tips;
    uint64_t i;
    for (i = 0; i < t->n_nodes && !MOXI_BIT(t->has_length, i); i++) {}
    if (i == t->n_nodes) t->length = NULL, t->has_length = NULL;
    for (i = 0; i < m && !MOXI_BIT(t->has_support, i); i++) {}
    if (i == m) t->support = NULL, t->has_support = NULL;
    for (i = 0; i < m && t->label[i].ptr == NULL; i++) {}
    if (i == m) t->label = NULL;
}

/* ---- the characters of Newick text -------------------------------------------- */

typedef struct mx_newick {
    const char *s;
    size_t n, pos;
    mx_err *e;
    char *pool;       /* the names so far, each with a terminating zero */
    size_t used, len; /* the current label or number is pool[used .. used + len] */
    int quoted;       /* the current label was quoted */
    int notes;        /* look for support values in comments */
    int after_length;
    int found;        /* where the support value of this node was found, 0 = nowhere */
    double support;
} mx_newick;

/* Fails at a position in the text. It is given as a line, and as a character of that line
 * because trees are often one long line. */
static int mx_nw_fail(const mx_newick *p, size_t pos, const char *fmt, ...)
{
    size_t from = pos < p->n ? pos : p->n, i, line = 1, column = 1;
    char what[300];
    va_list ap;
    va_start(ap, fmt);
    mx_trim(what, sizeof what, vsnprintf(what, sizeof what, fmt, ap));
    va_end(ap);
    while (from > 0 && p->s[from - 1] != '\n' && p->s[from - 1] != '\r') from--;
    for (i = from; i < pos && i < p->n; i++)
        if (((unsigned char)p->s[i] & 0xC0) != 0x80) column++;
    for (i = 0; i < from; i++)
        if (p->s[i] == '\n' || (p->s[i] == '\r' && !(i + 1 < p->n && p->s[i + 1] == '\n'))) line++;
    return mx_fail(p->e, MOXI_E_FORMAT, "line %lu: %s (at character %lu)", (unsigned long)line, what, (unsigned long)column);
}

static int mx_is_blank(char c) { return c == ' ' || c == '\t'; }
static int mx_is_newline(char c) { return c == '\n' || c == '\r'; }
static int mx_is_share(double x) { return x >= 0 && x <= 100; } /* can it be a support value? */

static int mx_is_word(const char *s, size_t n, const char *word) { return moxi_same_name(s, n, word, strlen(word)); }

/* Places that give a support value, the best one last. */
enum { MX_FROM_RICH = 1, MX_FROM_RAXML, MX_FROM_NHX, MX_FROM_PROB, MX_FROM_POSTERIOR, MX_FROM_BOOTSTRAP, MX_FROM_SUPPORT };

static void mx_take_support(mx_newick *p, int from, const char *s, size_t n)
{
    double x;
    while (n > 0 && (mx_is_blank(*s) || *s == '"')) s++, n--;
    while (n > 0 && (mx_is_blank(s[n - 1]) || s[n - 1] == '"')) n--;
    if (from <= p->found || n >= 64 || !mx_real(s, n, &x)) return;
    /* The writer has [&support=...] for values outside of the range. */
    if (from == MX_FROM_RAXML ? !mx_is_share(x) : from != MX_FROM_SUPPORT && x < 0) return;
    p->found = from;
    p->support = x;
}

/* Looks for a support value in a comment, given without its brackets. */
static void mx_read_note(mx_newick *p, const char *s, size_t n)
{
    static const struct {
        const char *key;
        int from;
    } KEYS[] = {{"support", MX_FROM_SUPPORT}, {"bootstrap", MX_FROM_BOOTSTRAP}, {"posterior", MX_FROM_POSTERIOR}, {"prob", MX_FROM_PROB}};
    const int nhx = n >= 5 && memcmp(s, "&&NHX", 5) == 0;
    const char next = nhx ? ':' : ',';
    size_t i = nhx ? 5 : 1, k;
    if (n == 0) return;
    if (s[0] != '&') {
        if (p->after_length) mx_take_support(p, MX_FROM_RAXML, s, n);
        return;
    }
    for (; i < n; i++) {
        size_t key = i, eq, depth = 0;
        int quoted = 0;
        while (i < n && s[i] != '=' && s[i] != next) i++;
        eq = i;
        for (; i < n && (depth > 0 || quoted || s[i] != next); i++) {
            if (s[i] == '"') quoted = !quoted;
            else if (s[i] == '{') depth++;
            else if (s[i] == '}' && depth > 0) depth--;
        }
        while (key < eq && (mx_is_blank(s[key]) || s[key] == '!')) key++;
        if (eq >= i) continue;
        if (nhx) {
            if (eq - key == 1 && s[key] == 'B') mx_take_support(p, MX_FROM_NHX, s + eq + 1, i - eq - 1);
            continue;
        }
        for (k = 0; k < sizeof KEYS / sizeof KEYS[0]; k++)
            if (mx_is_word(s + key, eq - key, KEYS[k].key)) mx_take_support(p, KEYS[k].from, s + eq + 1, i - eq - 1);
    }
}

/* At a '['. Steps past the matching ']'. */
static int mx_skip_comment(mx_newick *p)
{
    size_t start = p->pos, depth = 0;
    do {
        char c;
        if (p->pos >= p->n) return mx_nw_fail(p, start, "a '[' comment is never closed with ']'");
        c = p->s[p->pos++];
        if (c == '[') depth++;
        else if (c == ']') depth--;
    } while (depth > 0);
    if (p->notes) mx_read_note(p, p->s + start + 1, p->pos - start - 2);
    return MOXI_OK;
}

static int mx_skip_ignorable(mx_newick *p)
{
    int rc = MOXI_OK;
    while (rc == MOXI_OK && p->pos < p->n) {
        const char c = p->s[p->pos];
        if (mx_is_blank(c) || mx_is_newline(c)) p->pos++;
        else if (c == '[') rc = mx_skip_comment(p);
        else break;
    }
    return rc;
}

static void mx_nw_char(mx_newick *p, char c) { p->pool[p->used + p->len++] = c; }

/* At an opening quote. Steps past the closing one. */
static int mx_read_quoted(mx_newick *p, int store)
{
    size_t start = p->pos++;
    for (;;) {
        char c;
        if (p->pos >= p->n) return mx_nw_fail(p, start, "a quoted label is never closed (inside quotes, write '' for one quote)");
        c = p->s[p->pos++];
        if (c == '\'') {
            if (p->pos < p->n && p->s[p->pos] == '\'') p->pos++;
            else return MOXI_OK;
        }
        if (store) mx_nw_char(p, c);
    }
}

static void mx_drop_blanks(mx_newick *p)
{
    while (p->len > 0 && mx_is_blank(p->pool[p->used + p->len - 1])) p->len--;
}

/* Reads up to the next punctuation mark. */
static int mx_read_unquoted(mx_newick *p)
{
    while (p->pos < p->n) {
        const char c = p->s[p->pos];
        if (c == '(' || c == ')' || c == ',' || c == ':' || c == ';' || c == '\'') break;
        if (c == '[') {
            int rc = mx_skip_comment(p);
            if (rc != MOXI_OK) return rc;
        } else if (mx_is_newline(c)) {
            mx_drop_blanks(p);
            while (p->pos < p->n && (mx_is_blank(p->s[p->pos]) || mx_is_newline(p->s[p->pos]))) p->pos++;
        } else {
            mx_nw_char(p, c);
            p->pos++;
        }
    }
    mx_drop_blanks(p);
    p->pool[p->used + p->len] = '\0';
    return MOXI_OK;
}

/* Reads an optional label; len is 0 when there is none. */
static int mx_read_label(mx_newick *p)
{
    int rc = mx_skip_ignorable(p);
    if (rc != MOXI_OK) return rc;
    p->len = 0;
    p->quoted = p->pos < p->n && p->s[p->pos] == '\'';
    rc = p->quoted ? mx_read_quoted(p, 1) : mx_read_unquoted(p);
    p->pool[p->used + p->len] = '\0';
    return rc;
}

/* Keeps the label that was read. */
static moxi_str mx_keep_label(mx_newick *p)
{
    moxi_str s;
    s.ptr = p->pool + p->used;
    s.len = (uint32_t)p->len;
    p->used += p->len + 1;
    return s;
}

/* Reads an optional ":length", which may go on as in Rich Newick:
 * ":length:bootstrap:probability", where every field but the last may be empty. */
static int mx_read_length(mx_newick *p, double *length, int *got, int after_number)
{
    int field, rc = mx_skip_ignorable(p);
    *got = 0;
    for (field = 0; rc == MOXI_OK && p->pos < p->n && p->s[p->pos] == ':'; field++) {
        size_t start = p->pos++;
        double x;
        char name[64];
        if (field == 3) return mx_nw_fail(p, start, "a node has more than a length, a bootstrap value and a probability");
        if ((rc = mx_skip_ignorable(p)) != MOXI_OK) return rc;
        p->len = 0;
        p->after_length = 1;
        rc = mx_read_unquoted(p);
        p->after_length = 0;
        if (rc != MOXI_OK) return rc;
        if (p->len == 0) {
            if (p->pos < p->n && p->s[p->pos] == ':') continue;
            return mx_nw_fail(p, start, field == 0 ? "a branch length is missing after ':'" : "a number is missing after ':'");
        }
        if (!mx_real(p->pool + p->used, p->len, &x))
            return mx_nw_fail(p, start + 1, "'%s' is not a %s%s", mx_short(name, p->pool + p->used, p->len), field == 0 ? "branch length" : "number",
                              field == 0 && after_number ? "; a label such as 95:name must stand in single quotes" : "");
        if (field == 0) {
            *length = x;
            *got = 1;
        } else if (field == 1) {
            mx_take_support(p, MX_FROM_RICH, p->pool + p->used, p->len);
        }
    }
    return rc;
}

/* ---- the tree ------------------------------------------------------------------- */

/* Pass 1: counts nodes and checks that everything opened is closed. */
static int mx_count_tree(mx_newick *p, uint64_t *n_inner, uint64_t *n_tips, size_t *max_depth)
{
    size_t depth = 0, opened = 0, commas = 0, deepest = 0;
    int rc = MOXI_OK;
    while (rc == MOXI_OK && p->pos < p->n) {
        const char c = p->s[p->pos];
        if (c == '\'') {
            rc = mx_read_quoted(p, 0);
            continue;
        }
        if (c == '[') {
            rc = mx_skip_comment(p);
            continue;
        }
        if (c == ']') return mx_nw_fail(p, p->pos, "a ']' has no matching '['");
        if (c == ';') break;
        if (c == '(') {
            opened++;
            if (++depth > deepest) deepest = depth;
        }
        if (c == ',') commas++;
        if (c == ')') {
            if (depth == 0) return mx_nw_fail(p, p->pos, "a ')' has no matching '('");
            depth--;
        }
        p->pos++;
    }
    if (rc == MOXI_OK && depth > 0) return mx_nw_fail(p, p->pos, "a '(' is never closed with ')'");
    *n_inner = opened;
    *n_tips = (uint64_t)commas + 1;
    *max_depth = deepest;
    return rc;
}

/* The last number of text such as 85.2/97. Returns 0 for other text. */
static int mx_read_measures(const moxi_str *s, int any_size, double *x)
{
    size_t from = 0, i;
    int n = 0;
    for (i = 0; i <= s->len; i++) {
        if (i < s->len && s->ptr[i] != '/') continue;
        if (!mx_real(s->ptr + from, i - from, x) || (!any_size && !mx_is_share(*x))) return 0;
        n++;
        from = i + 1;
    }
    return n > 1;
}

/* Splits text such as 95:name. Returns 0 for other text. */
static int mx_read_combined(const moxi_str *s, int any_size, double *x, moxi_str *name)
{
    size_t i = 0;
    while (i < s->len && s->ptr[i] != ':') i++;
    if (i + 1 >= s->len || !mx_real(s->ptr, i, x) || (!any_size && !mx_is_share(*x))) return 0;
    name->ptr = s->ptr + i + 1;
    name->len = (uint32_t)(s->len - i - 1);
    return 1;
}

/* Decides which labels are support values. Until now label holds all of them, and support
 * what the comments say. */
static void mx_sort_labels(moxi_newick *t, const uint8_t *quoted, int node_labels)
{
    const int any_size = node_labels == MOXI_LABELS_SUPPORT;
    const uint64_t m = t->n_nodes - t->n_tips;
    uint64_t i, inside = 0, outside = 0;
    double x = 0;
    for (i = 0; i < m; i++) {
        if (t->label[i].ptr == NULL || quoted[i] || !mx_real(t->label[i].ptr, t->label[i].len, &x)) continue;
        if (mx_is_share(x)) inside++;
        else if (outside++ == 0) t->odd_number = t->label[i];
    }
    if (node_labels != MOXI_LABELS_AUTO || inside == 0) memset(&t->odd_number, 0, sizeof t->odd_number);
    for (i = 0; i < m; i++) {
        const moxi_str s = t->label[i];
        moxi_str name = {NULL, 0};
        int got = 0;
        if (s.ptr == NULL || node_labels == MOXI_LABELS_NAME) continue;
        if (any_size || !quoted[i]) {
            if (mx_real(s.ptr, s.len, &x)) got = any_size || outside == 0;
            else if ((got = mx_read_measures(&s, any_size, &x)) != 0) name = s;
        }
        if (!got && (any_size || quoted[i])) got = mx_read_combined(&s, any_size, &x, &name);
        if (!got) continue;
        if (!MOXI_BIT(t->has_support, i)) {
            mx_set_bit(t->has_support, i);
            t->support[i] = x;
        } else if (t->support[i] != x) {
            name = s;
        }
        t->label[i] = name;
    }
}

/* Reads the comments and blanks before the tree. *rooted becomes 1 for [&R], 0 for [&U], and
 * stays when neither is there. */
static int mx_read_rooting(mx_newick *p, int *rooted)
{
    for (;;) {
        int rc;
        while (p->pos < p->n && (mx_is_blank(p->s[p->pos]) || mx_is_newline(p->s[p->pos]))) p->pos++;
        if (p->pos >= p->n || p->s[p->pos] != '[') return MOXI_OK;
        if (p->n - p->pos >= 4 && p->s[p->pos + 1] == '&' && p->s[p->pos + 3] == ']') {
            const char c = p->s[p->pos + 2];
            if (c == 'R' || c == 'r') *rooted = 1;
            if (c == 'U' || c == 'u') *rooted = 0;
        }
        if ((rc = mx_skip_comment(p)) != MOXI_OK) return rc;
    }
}

/* Pass 2. quoted has a byte for each internal node, first_child one chain for each level of
 * parentheses, and waiting is the next one in the chain of each node. */
static int mx_build_tree(mx_newick *p, moxi_newick *t, uint8_t *quoted, uint32_t *first_child, uint32_t *waiting, int *root_children)
{
    const uint64_t n = t->n_tips, m = t->n_nodes - n;
    uint64_t next_tip = 0, next_inner = 0;
    size_t depth = 0;
    int expect_child = 1;
    for (;;) {
        const int rc = mx_skip_ignorable(p);
        const char c = p->pos < p->n ? p->s[p->pos] : '\0';
        int got, number, rc2;
        uint32_t v, k;
        if (rc != MOXI_OK) return rc;
        if (expect_child) {
            if (c == '(') {
                first_child[depth++] = MOXI_NONE;
                p->pos++;
                continue;
            }
            /* anything else is a tip */
            if (depth == 0 || next_tip >= n) return mx_nw_fail(p, p->pos, "the tree cannot be read");
            if ((rc2 = mx_read_label(p)) != MOXI_OK) return rc2;
            if (p->len == 0) return mx_nw_fail(p, p->pos, "a tip has no name");
            v = (uint32_t)next_tip++;
            number = !p->quoted && mx_real(p->pool + p->used, p->len, NULL);
            t->tip[v] = mx_keep_label(p);
            t->tip_quoted[v] = (uint8_t)p->quoted;
            if ((rc2 = mx_read_length(p, &t->length[v], &got, number)) != MOXI_OK) return rc2;
            if (got) mx_set_bit(t->has_length, v);
            waiting[v] = first_child[depth - 1];
            first_child[depth - 1] = v;
            expect_child = 0;
            continue;
        }
        if (c == ',') {
            p->pos++;
            expect_child = 1;
            continue;
        }
        if (c == ')') {
            if (depth == 0 || next_inner >= m) return mx_nw_fail(p, p->pos, "the tree cannot be read");
            depth--;
            *root_children = 0;
            v = (uint32_t)(n + next_inner);
            for (k = first_child[depth]; k != MOXI_NONE; k = waiting[k]) {
                t->parent[k] = v;
                (*root_children)++;
            }
            p->pos++;
            p->found = 0;
            if ((rc2 = mx_read_label(p)) != MOXI_OK) return rc2;
            number = !p->quoted && mx_real(p->pool + p->used, p->len, NULL);
            quoted[next_inner] = (uint8_t)p->quoted;
            if (p->len > 0) t->label[next_inner] = mx_keep_label(p);
            if ((rc2 = mx_read_length(p, &t->length[v], &got, number)) != MOXI_OK || (rc2 = mx_skip_ignorable(p)) != MOXI_OK) return rc2;
            if (got) mx_set_bit(t->has_length, v);
            if (p->found != 0) {
                mx_set_bit(t->has_support, next_inner);
                t->support[next_inner] = p->support;
            }
            next_inner++;
            if (depth == 0) {
                t->parent[v] = MOXI_NONE;
                break;
            }
            waiting[v] = first_child[depth - 1];
            first_child[depth - 1] = v;
            continue;
        }
        if (c == '\'') return mx_nw_fail(p, p->pos, "quotes must enclose a whole label");
        if (c == '(') return mx_nw_fail(p, p->pos, "a ',' or ')' is missing before '('");
        return mx_nw_fail(p, p->pos, "a ',' or ')' is expected here");
    }
    if (p->pos < p->n) {
        int rc;
        if (p->s[p->pos] == ',') return mx_nw_fail(p, p->pos, "a ',' follows the root; are the outermost parentheses missing?");
        if (p->s[p->pos] != ';') return mx_nw_fail(p, p->pos, "a ';' is expected after the root");
        p->pos++;
        if ((rc = mx_skip_ignorable(p)) != MOXI_OK) return rc;
        if (p->pos < p->n) return mx_nw_fail(p, p->pos, "text follows the tree; there must be one tree");
    }
    if (next_tip != n || next_inner != m) return mx_nw_fail(p, p->pos, "the tree cannot be read");
    return MOXI_OK;
}

static int mx_parse_newick(const char *text, size_t n, int node_labels, const moxi_allocator *al, moxi_newick *t, mx_err *e)
{
    mx_newick p;
    size_t start, max_depth = 0;
    uint64_t n_inner = 0, n_tips = 0, size;
    uint32_t *work;
    uint8_t *quoted;
    int rooted = -1, root_children = 0, rc;
    memset(&p, 0, sizeof p);
    p.s = text;
    p.n = n;
    p.e = e;
    if (!mx_utf8_ok((const uint8_t *)text, n)) return mx_fail(e, MOXI_E_FORMAT, "the text is not valid UTF-8, or has a zero byte");
    if ((rc = mx_read_rooting(&p, &rooted)) != MOXI_OK) return rc;
    if (p.pos >= n) return mx_fail(e, MOXI_E_FORMAT, "there is no tree in the text");
    if (n - p.pos >= 6 && mx_is_word(text + p.pos, 6, "#NEXUS")) return mx_fail(e, MOXI_E_FORMAT, "this is a NEXUS file; convert the tree to Newick format first");
    if (text[p.pos] != '(') return mx_nw_fail(&p, p.pos, "a tree must begin with '('");
    start = p.pos;
    if ((rc = mx_count_tree(&p, &n_inner, &n_tips, &max_depth)) != MOXI_OK) return rc;
    if (n_tips + n_inner >= MOXI_NONE - 1) return mx_fail(e, MOXI_E_LIMIT, "the tree has too many nodes");
    /* a name is no longer than its text, and there is one more at work after the last one */
    if ((rc = mx_tree_new(al, n_tips, n_tips + n_inner, (uint64_t)n + n_tips + n_inner + 2, t, &p.pool, e)) != MOXI_OK) return rc;
    size = (max_depth + n_tips + n_inner) * sizeof *work + n_inner;
    work = (uint32_t *)mx_alloc(al, size);
    if (work == NULL) {
        moxi_free_newick(t);
        return mx_fail(e, MOXI_E_NOMEM, "out of memory");
    }
    memset(work, 0, (size_t)size);
    quoted = (uint8_t *)(work + max_depth + n_tips + n_inner);
    p.pos = start;
    p.notes = 1;
    rc = mx_build_tree(&p, t, quoted, work, work + max_depth, &root_children);
    if (rc == MOXI_OK) {
        mx_sort_labels(t, quoted, node_labels);
        t->has_support[(n_inner - 1) >> 3] = (uint8_t)(t->has_support[(n_inner - 1) >> 3] & ~(1u << ((n_inner - 1) & 7))); /* no branch is above the root */
        t->support[n_inner - 1] = 0;
        t->rooted = rooted >= 0 ? rooted : root_children <= 2;
        mx_tree_done(t);
    }
    mx_free(al, work);
    if (rc != MOXI_OK) moxi_free_newick(t);
    return rc;
}

int moxi_read_newick(const char *text, size_t n, const moxi_newick_options *options, moxi_newick *out)
{
    static const moxi_newick_options usual;
    mx_err e;
    int rc;
    if (out == NULL) return MOXI_E_ARG;
    memset(out, 0, sizeof *out);
    if (options == NULL) options = &usual;
    if (text == NULL && n > 0) return MOXI_E_ARG;
    e.msg[0] = '\0';
    if (options->node_labels < MOXI_LABELS_AUTO || options->node_labels > MOXI_LABELS_SUPPORT) rc = mx_fail(&e, MOXI_E_ARG, "node_labels is not one of the three");
    else rc = mx_parse_newick(text != NULL ? text : "", n, options->node_labels, &options->allocator, out, &e);
    if (rc != MOXI_OK) mx_tell(options->errbuf, options->errbuf_size, &e);
    return rc;
}

/* ---- the tips, and the entries of an axis ------------------------------------------ */

/* The start of a text, for a message. */
static const char *mx_short_str(char out[64], const moxi_str *s) { return mx_short(out, s->ptr, s->len); }

/* The entry of each tip, or MOXI_NONE. work has room for the longest name. */
static void mx_match_tips(const moxi_newick *t, const mx_entry *sorted, uint64_t n, int underscores, uint32_t *entry, uint8_t *seen, char *work, moxi_tips *r)
{
    uint64_t i;
    uint32_t k;
    for (i = 0; i < t->n_tips; i++) {
        mx_entry want;
        want.ptr = t->tip[i].ptr;
        want.len = t->tip[i].len;
        entry[i] = mx_find_entry(sorted, n, &want);
        if (entry[i] == MOXI_NONE && !t->tip_quoted[i]) {
            for (k = 0; k < want.len; k++) work[k] = want.ptr[k] == '_' ? ' ' : want.ptr[k];
            want.ptr = work;
            entry[i] = mx_find_entry(sorted, n, &want);
            if (entry[i] != MOXI_NONE && !underscores) {
                entry[i] = MOXI_NONE;
                if (r->n_with_blanks++ == 0) r->with_blanks = t->tip[i];
            }
        }
        if (entry[i] == MOXI_NONE) {
            if (r->n_unknown++ == 0) r->unknown = t->tip[i];
        } else if (seen[entry[i]]) {
            if (r->twice.ptr == NULL) r->twice = t->tip[i];
        } else {
            seen[entry[i]] = 1;
            r->n_found++;
        }
    }
}

/* Puts the tips where their entries are, and leaves out the internal nodes that have none below
 * them. new_no has room for a number for each of those. */
static int mx_move_tips(const moxi_newick *t, const moxi_str *ids, uint64_t n, const uint32_t *entry, uint32_t *new_no, moxi_newick *out, mx_err *e)
{
    const uint64_t m = t->n_nodes - t->n_tips;
    uint64_t i, kept = 0;
    char *none;
    int rc;
    memset(new_no, 0, (size_t)m * sizeof *new_no);
    for (i = 0; i < t->n_tips; i++)
        if (entry[i] != MOXI_NONE && t->parent[i] != MOXI_NONE) new_no[t->parent[i] - t->n_tips] = 1;
    for (i = 0; i + 1 < m; i++) /* a parent comes after its children */
        if (new_no[i]) new_no[t->parent[t->n_tips + i] - t->n_tips] = 1;
    for (i = 0; i < m; i++) new_no[i] = new_no[i] ? (uint32_t)kept++ : MOXI_NONE;
    if (n + kept >= MOXI_NONE) return mx_fail(e, MOXI_E_LIMIT, "the tree has too many nodes");
    if ((rc = mx_tree_new(&t->allocator, n, n + kept, 0, out, &none, e)) != MOXI_OK) return rc;
    out->rooted = t->rooted;
    out->odd_number = t->odd_number;
    for (i = 0; i < n; i++) {
        out->tip[i] = ids[i];
        out->parent[i] = MOXI_NONE;
        out->tip_quoted[i] = 1;
    }
    for (i = 0; i < t->n_nodes; i++) {
        const int inner = i >= t->n_tips;
        const uint32_t no = inner ? new_no[i - t->n_tips] : entry[i];
        const uint64_t v = inner ? n + no : no;
        if (no == MOXI_NONE) continue;
        out->parent[v] = t->parent[i] != MOXI_NONE ? (uint32_t)n + new_no[t->parent[i] - t->n_tips] : MOXI_NONE;
        if (t->length != NULL && MOXI_BIT(t->has_length, i)) {
            out->length[v] = t->length[i];
            mx_set_bit(out->has_length, v);
        }
        if (!inner) continue;
        if (t->label != NULL) out->label[no] = t->label[i - t->n_tips];
        if (t->support != NULL && MOXI_BIT(t->has_support, i - t->n_tips)) {
            out->support[no] = t->support[i - t->n_tips];
            mx_set_bit(out->has_support, no);
        }
    }
    /* what the tree has stays there, also when no node is left that has it */
    if (t->length == NULL) out->length = NULL, out->has_length = NULL;
    if (t->support == NULL) out->support = NULL, out->has_support = NULL;
    if (t->label == NULL) out->label = NULL;
    return MOXI_OK;
}

static int mx_place_tips(const moxi_newick *t, const moxi_str *ids, uint64_t n, int how, moxi_newick *out, moxi_tips *r, mx_err *e)
{
    const moxi_allocator *al = &t->allocator;
    const uint64_t m = t->n_nodes - t->n_tips;
    mx_entry *sorted;
    uint32_t *entry;
    uint8_t *seen;
    char *work, name[64];
    uint64_t i, longest = 0;
    int rc;
    if (n >= MOXI_NONE) return mx_fail(e, MOXI_E_LIMIT, "the axis has too many entries");
    if ((rc = moxi_check_tree(t->parent, t->n_nodes, t->n_tips, e->msg, sizeof e->msg)) != MOXI_OK) return rc;
    for (i = 0; i < t->n_tips; i++)
        if (t->tip[i].len > longest) longest = t->tip[i].len;
    sorted = (mx_entry *)mx_alloc(al, n * sizeof *sorted + (t->n_tips + m) * sizeof *entry + n + longest);
    if (sorted == NULL) return mx_fail(e, MOXI_E_NOMEM, "out of memory");
    entry = (uint32_t *)(void *)(sorted + n);
    seen = (uint8_t *)(entry + t->n_tips + m);
    work = (char *)seen + n;
    if (n > 0) memset(seen, 0, (size_t)n);
    for (i = 0; i < n; i++) {
        sorted[i].ptr = ids[i].ptr;
        sorted[i].len = ids[i].len;
        sorted[i].no = (uint32_t)i;
    }
    mx_sort(sorted, (size_t)n, sizeof *sorted, mx_entry_cmp);
    mx_match_tips(t, sorted, n, (how & MOXI_TIPS_UNDERSCORES_AS_BLANKS) != 0, entry, seen, work, r);
    if (r->twice.ptr != NULL) rc = mx_fail(e, MOXI_E_ARG, "the tip '%s' occurs twice", mx_short_str(name, &r->twice));
    else if (r->n_found == 0 && t->n_tips > 0) rc = mx_fail(e, MOXI_E_ARG, "no tip of the tree is on the axis; the first tip is '%s'", mx_short_str(name, &t->tip[0]));
    else if (r->n_unknown > 0 && (how & MOXI_TIPS_PRUNE) == 0)
        rc = mx_fail(e, MOXI_E_ARG, "%" PRIu64 " of the %" PRIu64 " tips are not on the axis, the first is '%s'%s", MX_U(r->n_unknown), MX_U(t->n_tips), mx_short_str(name, &r->unknown),
                     r->n_with_blanks > 0 ? "; the axis has names with blanks where the tree has underscores" : "");
    else rc = mx_move_tips(t, ids, n, entry, entry + t->n_tips, out, e);
    mx_free(al, sorted);
    return rc;
}

int moxi_place_tips(const moxi_newick *tree, const moxi_str *ids, uint64_t n_ids, int how, moxi_newick *out, moxi_tips *report, char *err, size_t err_size)
{
    moxi_tips r;
    mx_err e;
    int rc;
    if (out == NULL) return MOXI_E_ARG;
    memset(out, 0, sizeof *out);
    memset(&r, 0, sizeof r);
    if (report != NULL) *report = r;
    if (tree == NULL || (ids == NULL && n_ids > 0)) return MOXI_E_ARG;
    e.msg[0] = '\0';
    rc = mx_place_tips(tree, ids, n_ids, how, out, &r, &e);
    if (report != NULL) *report = r;
    if (rc != MOXI_OK) mx_tell(err, err_size, &e);
    return rc;
}

/* ---- a tree of a file ------------------------------------------------------------- */

static uint64_t mx_text_size(const moxi_array *a) { return a->length > 0 ? ((const uint64_t *)a->data)[a->length] : 0; }

/* Copies the strings of an array, for which there is room at *text. */
static void mx_copy_texts(const moxi_array *a, moxi_str *to, char **text)
{
    const uint64_t *off = (const uint64_t *)a->data;
    uint64_t i;
    for (i = 0; i < a->length; i++) {
        const uint64_t n = off[i + 1] - off[i];
        if (!MOXI_IS_VALID(a, i)) continue;
        to[i].ptr = *text;
        to[i].len = (uint32_t)n;
        if (n > 0) memcpy(*text, a->extra + off[i], (size_t)n);
        *text += n;
    }
}

static int mx_copy_reals(const moxi_array *a, double *to, uint8_t *has)
{
    uint64_t i;
    for (i = 0; i < a->length; i++)
        if (MOXI_IS_VALID(a, i)) mx_set_bit(has, i);
    return moxi_array_copy(a, MOXI_FLOAT64, to, NULL);
}

static int mx_read_tree(moxi_file *f, mx_call *call, uint32_t number, moxi_newick *out)
{
    enum { IDS, PARENT, LENGTH, LABEL, SUPPORT, N };
    uint32_t no[N];
    moxi_array a[N];
    const moxi_tree *t;
    uint64_t text_size;
    char *text;
    int k, rc = MOXI_OK;
    if (number >= f->m.n_trees) return mx_fail(&call->err, MOXI_E_ARG, "there is no tree %u", number);
    t = &f->m.trees[number];
    no[IDS] = f->m.axes[t->axis].ids_array;
    no[PARENT] = t->parent_array;
    no[LENGTH] = t->length_array;
    no[LABEL] = t->label_array;
    no[SUPPORT] = t->support_array;
    memset(a, 0, sizeof a);
    for (k = 0; k < N && rc == MOXI_OK; k++)
        if (no[k] != MOXI_NONE) rc = mx_read_array(f, call, no[k], &a[k]);
    if (rc == MOXI_OK) {
        text_size = mx_text_size(&a[IDS]) + (no[LABEL] != MOXI_NONE ? mx_text_size(&a[LABEL]) : 0);
        rc = mx_tree_new(&f->al, a[IDS].length, t->n_nodes, text_size, out, &text, &call->err);
    }
    if (rc == MOXI_OK) {
        out->rooted = (t->flags & MOXI_TREE_ROOTED) != 0;
        if (t->n_nodes > 0) memcpy(out->parent, a[PARENT].data, (size_t)t->n_nodes * sizeof *out->parent);
        memset(out->tip_quoted, 1, (size_t)out->n_tips);
        mx_copy_texts(&a[IDS], out->tip, &text);
        if (no[LABEL] != MOXI_NONE) mx_copy_texts(&a[LABEL], out->label, &text);
        else out->label = NULL;
        if (no[LENGTH] != MOXI_NONE) rc = mx_copy_reals(&a[LENGTH], out->length, out->has_length);
        else out->length = NULL, out->has_length = NULL;
        if (no[SUPPORT] == MOXI_NONE) out->support = NULL, out->has_support = NULL;
        else if (rc == MOXI_OK) rc = mx_copy_reals(&a[SUPPORT], out->support, out->has_support);
        if (rc != MOXI_OK) moxi_free_newick(out);
    }
    for (k = 0; k < N; k++) mx_free_array(&f->al, &a[k]);
    return rc;
}

int moxi_read_tree(moxi_file *f, uint32_t number, moxi_newick *out)
{
    mx_call call;
    if (out == NULL) return MOXI_E_ARG;
    memset(out, 0, sizeof *out);
    if (f == NULL) return MOXI_E_ARG;
    mx_begin(&call, f);
    return mx_end(f, &call, mx_read_tree(f, &call, number, out));
}

/* ---- writing ---------------------------------------------------------------------- */

typedef struct mx_out {
    const moxi_sink *sink;
    char buf[4096];
    size_t n;
    int failed;
} mx_out;

static void mx_flush(mx_out *t)
{
    if (t->n > 0 && !t->failed && t->sink->write(t->sink->ctx, t->buf, t->n) != 0) t->failed = 1;
    t->n = 0;
}

static void mx_put_char(mx_out *t, char c)
{
    if (t->n == sizeof t->buf) mx_flush(t);
    t->buf[t->n++] = c;
}

static void mx_put(mx_out *t, const char *s, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) mx_put_char(t, s[i]);
}

static void mx_put_inside(mx_out *t, const char *s, size_t n) /* of quotes */
{
    size_t i;
    for (i = 0; i < n; i++) {
        if (s[i] == '\'') mx_put_char(t, '\'');
        mx_put_char(t, s[i]);
    }
}

/* Quotes a name when plain text could be read as something else. Strict readers turn plain
 * underscores into blanks, so those are quoted too. */
static void mx_put_label(mx_out *t, const moxi_str *s, int force)
{
    uint32_t i;
    int quote = force || s->len == 0;
    for (i = 0; i < s->len && !quote; i++) quote = (unsigned char)s->ptr[i] <= ' ' || memchr("()[]{}:;,'\"_", s->ptr[i], 12) != NULL;
    if (!quote) {
        mx_put(t, s->ptr, s->len);
        return;
    }
    mx_put_char(t, '\'');
    mx_put_inside(t, s->ptr, s->len);
    mx_put_char(t, '\'');
}

static int mx_is_finite(double x) { return x - x == 0; }

/* The name of internal node j, its support value, or both as 'support:name'. */
static void mx_put_node_name(mx_out *out, const moxi_newick *t, uint64_t j)
{
    moxi_str name = {NULL, 0};
    char num[MX_NUMBER];
    size_t n = 0;
    int plain = 0;
    if (t->label != NULL && t->label[j].ptr != NULL) name = t->label[j];
    if (t->support != NULL && (t->has_support == NULL || MOXI_BIT(t->has_support, j)) && mx_is_finite(t->support[j])) {
        n = mx_number_text(num, t->support[j]);
        plain = mx_is_share(t->support[j]);
    }
    if (name.len > 0 && plain) {
        mx_put_char(out, '\'');
        mx_put(out, num, n);
        mx_put_char(out, ':');
        mx_put_inside(out, name.ptr, name.len);
        mx_put_char(out, '\'');
    } else if (name.len > 0) {
        /* a name that looks like a number is quoted, so that it stays a name */
        mx_put_label(out, &name, memchr("+-.0123456789", name.ptr[0], 13) != NULL);
    } else if (plain) {
        mx_put(out, num, n);
    }
    if (n > 0 && !plain) {
        mx_put(out, "[&support=", 10);
        mx_put(out, num, n);
        mx_put_char(out, ']');
    }
}

int moxi_write_newick(const moxi_newick *t, const moxi_sink *sink, char *err, size_t err_size)
{
    uint32_t *child, *sibling, v, k;
    uint64_t i, n, total, root_children = 0;
    char num[MX_NUMBER];
    mx_out out;
    mx_err e;
    int rc;
    if (t == NULL || sink == NULL || sink->write == NULL) return MOXI_E_ARG;
    n = t->n_tips;
    total = t->n_nodes;
    if ((rc = moxi_check_tree(t->parent, total, n, err, err_size)) != MOXI_OK) return rc;
    e.msg[0] = '\0';
    if (total == n) {
        mx_fail(&e, MOXI_E_ARG, "the tree is empty: none of its tips is in it");
        mx_tell(err, err_size, &e);
        return MOXI_E_ARG;
    }
    child = (uint32_t *)mx_alloc(&t->allocator, 2 * total * sizeof *child);
    if (child == NULL) {
        mx_fail(&e, MOXI_E_NOMEM, "out of memory");
        mx_tell(err, err_size, &e);
        return MOXI_E_NOMEM;
    }
    sibling = child + total;
    for (i = 0; i < 2 * total; i++) child[i] = MOXI_NONE;
    for (i = total; i-- > 0;) {
        if (t->parent[i] == MOXI_NONE) continue;
        sibling[i] = child[t->parent[i]];
        child[t->parent[i]] = (uint32_t)i;
        root_children += t->parent[i] == total - 1;
    }
    out.sink = sink;
    out.n = 0;
    out.failed = 0;
    /* Say how the tree is rooted when its shape says otherwise. */
    if ((t->rooted != 0) != (root_children <= 2)) mx_put(&out, t->rooted != 0 ? "[&R] " : "[&U] ", 5);
    for (v = (uint32_t)total - 1; v >= n; v = child[v]) mx_put_char(&out, '(');
    for (;;) { /* each node where its text ends, children before their parent */
        if (v < n) {
            mx_put_label(&out, &t->tip[v], 0);
        } else {
            mx_put_char(&out, ')');
            mx_put_node_name(&out, t, v - n);
        }
        if (t->length != NULL && (t->has_length == NULL || MOXI_BIT(t->has_length, v)) && mx_is_finite(t->length[v])) {
            mx_put_char(&out, ':');
            mx_put(&out, num, mx_number_text(num, t->length[v]));
        }
        if (v == total - 1) break;
        if (sibling[v] == MOXI_NONE) {
            v = t->parent[v];
            continue;
        }
        mx_put_char(&out, ',');
        for (k = sibling[v]; k >= n; k = child[k]) mx_put_char(&out, '(');
        v = k;
    }
    mx_put_char(&out, ';');
    mx_flush(&out);
    mx_free(&t->allocator, child);
    if (!out.failed) return MOXI_OK;
    mx_fail(&e, MOXI_E_IO, "the text cannot be written");
    mx_tell(err, err_size, &e);
    return MOXI_E_IO;
}

#ifndef MOXI_NO_WRITER

/* ======================================================================== */
/*  Writer                                                                   */
/* ======================================================================== */

typedef struct mx_text {
    uint32_t array;
    moxi_str text;
} mx_text;

struct moxi_writer {
    moxi_allocator al;
    moxi_sink sink;
    mx_err err;
    int broken;   /* an output or memory failure left the stream unusable */
    int finished;
    int failed;   /* the status of the failure that kept the file from being finished */
#ifndef MOXI_NO_STDIO
    FILE *fp;    /* moxi_writer_open_path */
    char *path;  /* the file to make */
    char *temp;  /* what is written until it is complete; NULL: path itself */
    char *lock;  /* the file that keeps other writers out; NULL: none does */
    mx_handle lock_fd;
#endif
    int codec, level, validate;
    uint64_t chunk_entries;
    uint64_t pos;
    void *cctx;
    mx_sha256 sha; /* over every byte written */
    uint8_t sha256[32];

    moxi_block_info *blocks;
    moxi_array_info *arrays;
    moxi_axis *axes;
    moxi_field *fields;
    moxi_matrix *matrices;
    moxi_chunk *chunks;
    moxi_tree *trees;
    moxi_hierarchy *hiers;
    moxi_level *levels;
    moxi_attr *attrs;
    char **names;
    uint64_t n_blocks, n_arrays, n_axes, n_fields, n_matrices, n_chunks, n_trees, n_hiers, n_levels, n_attrs, n_names;
    uint64_t c_blocks, c_arrays, c_axes, c_fields, c_matrices, c_chunks, c_trees, c_hiers, c_levels, c_attrs, c_names;

    /* a file: what its arrays of one string say, which attributes may name objects with */
    mx_text *texts;
    uint64_t n_texts, c_texts;
    uint8_t *no_hashes; /* for each array: is it text of which an element is known to be no hash? */
    uint64_t c_no_hashes;

    uint32_t open_matrix; /* the matrix that may still receive chunks */
    uint64_t open_rows;

    /* a dataset in memory */
    int memory;
    mx_held **held; /* its arrays */
    uint64_t c_held;
    uint64_t max_block; /* the strictest limit of the files that it has arrays in */

    /* moxi_add_dataset */
    char (*parents)[65]; /* the hashes of the files that the objects come from */
    uint64_t n_parents, c_parents;
};

static int mx_w_fail(moxi_writer *w, int code, const char *fmt, ...)
{
    va_list ap;
    int n;
    w->err.code = code;
    va_start(ap, fmt);
    n = vsnprintf(w->err.msg, sizeof w->err.msg, fmt, ap);
    va_end(ap);
    mx_trim(w->err.msg, sizeof w->err.msg, n);
    if (code == MOXI_E_IO || code == MOXI_E_NOMEM) {
        if (!w->broken) w->failed = code;
        w->broken = 1;
    }
    return code;
}

static int mx_w_nomem(moxi_writer *w) { return mx_w_fail(w, MOXI_E_NOMEM, "out of memory"); }

static int mx_w_ready(moxi_writer *w)
{
    if (w == NULL) return MOXI_E_ARG;
    if (w->broken) return mx_w_fail(w, MOXI_E_ARG, "the writer failed earlier and cannot continue");
    if (w->finished) return mx_w_fail(w, MOXI_E_ARG, "the file is already finished");
    return MOXI_OK;
}

static int mx_w_write(moxi_writer *w, const void *buf, uint64_t n)
{
    if (n == 0) return MOXI_OK;
    if (w->sink.write(w->sink.ctx, buf, (size_t)n) != 0) return mx_w_fail(w, MOXI_E_IO, "cannot write %" PRIu64 " bytes", MX_U(n));
    mx_sha256_update(&w->sha, (const uint8_t *)buf, n);
    w->pos += n;
    return MOXI_OK;
}

static int mx_w_pad(moxi_writer *w)
{
    static const uint8_t zeros[8] = {0};
    return mx_w_write(w, zeros, (8 - w->pos % 8) % 8);
}

static int mx_w_name(moxi_writer *w, const char *p, size_t len, moxi_str *out)
{
    char *copy;
    if (p == NULL && len > 0) return mx_w_fail(w, MOXI_E_ARG, "a name is NULL");
    if (len > 0xFFFFFFFFu) return mx_w_fail(w, MOXI_E_ARG, "a name is too long");
    if (mx_reserve(&w->al, &w->names, &w->c_names, w->n_names, w->n_names + 1, sizeof *w->names) != MOXI_OK)
        return mx_w_nomem(w);
    copy = (char *)mx_alloc(&w->al, len);
    if (copy == NULL) return mx_w_nomem(w);
    if (len > 0) memcpy(copy, p, len);
    w->names[w->n_names++] = copy;
    out->ptr = copy;
    out->len = (uint32_t)len;
    return MOXI_OK;
}

#define MX_PUSH(w, ARR, N, CAP)                                                                          \
    (((w)->N >= MX_MAX_RECORDS) ? mx_w_fail((w), MOXI_E_LIMIT, "too many records")                        \
     : (mx_reserve(&(w)->al, &(w)->ARR, &(w)->CAP, (w)->N, (w)->N + 1, sizeof *(w)->ARR) != MOXI_OK)      \
           ? mx_w_nomem(w)                                                                                \
           : MOXI_OK)

/* ---- blocks -------------------------------------------------------------- */

/* Compresses src into a fresh buffer. *out is NULL when the block is better
 * stored as it is. */
static int mx_w_compress(moxi_writer *w, const uint8_t *src, uint64_t n, uint8_t **out, uint64_t *out_size)
{
    *out = NULL;
    *out_size = n;
#ifdef MOXI_NO_ZSTD
    (void)w;
    (void)src;
    return MOXI_OK;
#else
    if (w->codec != MOXI_CODEC_ZSTD || n == 0) return MOXI_OK;
    {
        ZSTD_CCtx *c = (ZSTD_CCtx *)w->cctx;
        size_t bound = ZSTD_compressBound((size_t)n), r;
        uint8_t *dst;
        if (c == NULL) {
            c = ZSTD_createCCtx();
            if (c == NULL) return mx_w_nomem(w);
            w->cctx = c;
            ZSTD_CCtx_setParameter(c, ZSTD_c_compressionLevel, w->level);
            ZSTD_CCtx_setParameter(c, ZSTD_c_contentSizeFlag, 1);
        }
        dst = (uint8_t *)mx_alloc(&w->al, bound);
        if (dst == NULL) return mx_w_nomem(w);
        r = ZSTD_compress2(c, dst, bound, src, (size_t)n);
        if (ZSTD_isError(r)) {
            mx_free(&w->al, dst);
            return mx_w_fail(w, MOXI_E_IO, "zstd: %s", ZSTD_getErrorName(r));
        }
        if (r >= n) {
            mx_free(&w->al, dst);
            return MOXI_OK;
        }
        *out = dst;
        *out_size = r;
    }
    return MOXI_OK;
#endif
}

/* Filters, compresses and writes one block; fills in its descriptor.
 * item is the element width; try_delta asks for the delta filter to be
 * tried as well and kept when it compresses better. */
static int mx_w_emit(moxi_writer *w, const uint8_t *data, uint64_t size, unsigned item, int try_delta,
                     moxi_block_info *b)
{
    uint8_t *shuf = NULL, *delta = NULL, *dshuf = NULL, *z1 = NULL, *z2 = NULL;
    const uint8_t *stored = data;
    uint64_t z1n = size, z2n = size, n = item > 0 ? size / item : 0;
    int rc;
    memset(b, 0, sizeof *b);
    b->decoded_size = size;
    b->stored_size = size;
    b->item_size = 1;
    if ((rc = mx_w_pad(w)) != MOXI_OK) return rc;
    b->offset = w->pos;
    if (size == 0) return MOXI_OK;

    if (w->codec == MOXI_CODEC_ZSTD) {
        if (item > 1) {
            shuf = (uint8_t *)mx_alloc(&w->al, size);
            if (shuf == NULL) rc = mx_w_nomem(w);
            else {
                mx_shuffle(data, shuf, n, item);
                rc = mx_w_compress(w, shuf, size, &z1, &z1n);
            }
            if (rc == MOXI_OK && try_delta) {
                delta = (uint8_t *)mx_alloc(&w->al, size);
                dshuf = (uint8_t *)mx_alloc(&w->al, size);
                if (delta == NULL || dshuf == NULL) rc = mx_w_nomem(w);
                else {
                    memcpy(delta, data, (size_t)size);
                    mx_delta_encode(delta, n, item);
                    mx_shuffle(delta, dshuf, n, item);
                    rc = mx_w_compress(w, dshuf, size, &z2, &z2n);
                }
            }
            if (rc == MOXI_OK) {
                if (z2 != NULL && z2n < z1n) {
                    stored = z2;
                    b->stored_size = z2n;
                    b->filter = MOXI_FILTER_DELTA_SHUFFLE;
                    b->item_size = (uint8_t)item;
                    b->codec = MOXI_CODEC_ZSTD;
                } else if (z1 != NULL) {
                    stored = z1;
                    b->stored_size = z1n;
                    b->filter = MOXI_FILTER_SHUFFLE;
                    b->item_size = (uint8_t)item;
                    b->codec = MOXI_CODEC_ZSTD;
                }
            }
        } else {
            rc = mx_w_compress(w, data, size, &z1, &z1n);
            if (rc == MOXI_OK && z1 != NULL) {
                stored = z1;
                b->stored_size = z1n;
                b->codec = MOXI_CODEC_ZSTD;
            }
        }
    }
    if (rc == MOXI_OK) {
        b->crc32 = mx_crc32(0, stored, b->stored_size);
        rc = mx_w_write(w, stored, b->stored_size);
    }
    mx_free(&w->al, shuf);
    mx_free(&w->al, delta);
    mx_free(&w->al, dshuf);
    mx_free(&w->al, z1);
    mx_free(&w->al, z2);
    return rc;
}

static int mx_w_block(moxi_writer *w, const uint8_t *data, uint64_t size, unsigned item, int try_delta,
                      uint32_t *block_no)
{
    moxi_block_info b;
    int rc = MX_PUSH(w, blocks, n_blocks, c_blocks);
    if (rc != MOXI_OK) return rc;
    if ((rc = mx_w_emit(w, data, size, item, try_delta, &b)) != MOXI_OK) return rc;
    *block_no = (uint32_t)w->n_blocks;
    w->blocks[w->n_blocks++] = b;
    return MOXI_OK;
}

/* ---- lifecycle ----------------------------------------------------------- */

void moxi_writer_options_init(moxi_writer_options *o)
{
    if (o == NULL) return;
    memset(o, 0, sizeof *o);
    o->codec = -1;
}

/* The message of a writer that does not come to be. */
static int mx_w_not_open(const moxi_writer_options *o, int code, const char *fmt, ...)
{
    va_list ap;
    int n;
    if (o == NULL || o->errbuf == NULL || o->errbuf_size == 0) return code;
    va_start(ap, fmt);
    n = vsnprintf(o->errbuf, o->errbuf_size, fmt, ap);
    va_end(ap);
    mx_trim(o->errbuf, o->errbuf_size, n);
    return code;
}

/* Makes a writer that has nowhere to write to yet; NULL when it fails. */
static int mx_w_new(const moxi_writer_options *options, moxi_writer **out)
{
    moxi_allocator al;
    moxi_writer *w;
    int codec = -1;
    *out = NULL;
    memset(&al, 0, sizeof al);
    if (options != NULL) {
        al = options->allocator;
        codec = options->codec;
    }
#ifdef MOXI_NO_ZSTD
    if (codec == MOXI_CODEC_ZSTD) return mx_w_not_open(options, MOXI_E_UNSUPPORTED, "this build has no zstd support");
    if (codec < 0) codec = MOXI_CODEC_NONE;
#else
    if (codec < 0) codec = MOXI_CODEC_ZSTD;
#endif
    if (codec != MOXI_CODEC_NONE && codec != MOXI_CODEC_ZSTD) return mx_w_not_open(options, MOXI_E_ARG, "unknown codec %d", codec);
    w = (moxi_writer *)mx_calloc(&al, 1, sizeof *w);
    if (w == NULL) return mx_w_not_open(options, MOXI_E_NOMEM, "out of memory");
    w->al = al;
    w->codec = codec;
    w->level = (options != NULL && options->level != 0) ? options->level : MX_DEFAULT_LEVEL;
    w->chunk_entries = (options != NULL && options->chunk_entries != 0) ? options->chunk_entries : MX_DEFAULT_CHUNK_ENTRIES;
    w->validate = options != NULL && options->validate;
    w->open_matrix = MOXI_NONE;
    w->max_block = UINT64_MAX;
    *out = w;
    return MOXI_OK;
}

int moxi_writer_open(const moxi_sink *sink, const moxi_writer_options *options, moxi_writer **out)
{
    moxi_writer *w;
    uint8_t head[MX_HEADER_SIZE];
    int rc;
    if (out == NULL) return MOXI_E_ARG;
    *out = NULL;
    if (sink == NULL || sink->write == NULL) return MOXI_E_ARG;
    if ((rc = mx_w_new(options, &w)) != MOXI_OK) return rc;
    w->sink = *sink;
    mx_sha256_init(&w->sha);
    memset(head, 0, sizeof head);
    memcpy(head, MX_MAGIC, sizeof MX_MAGIC);
    head[9] = MOXI_FORMAT_MAJOR;
    head[10] = MOXI_FORMAT_MINOR;
    if (mx_w_write(w, head, sizeof head) != MOXI_OK) {
        moxi_writer_close(w);
        return mx_w_not_open(options, MOXI_E_IO, "cannot write the header");
    }
    *out = w;
    return MOXI_OK;
}

int moxi_writer_open_dataset(const moxi_writer_options *options, moxi_writer **out)
{
    int rc;
    if (out == NULL) return MOXI_E_ARG;
    *out = NULL;
    rc = mx_w_new(options, out);
    if (rc == MOXI_OK) (*out)->memory = 1;
    return rc;
}

#ifndef MOXI_NO_STDIO
static int mx_fp_write(void *ctx, const void *buf, size_t n)
{
    return fwrite(buf, 1, n, (FILE *)ctx) == n ? 0 : 1;
}

/* A file is written under another name in the folder of its path, and gets
 * its own name only once it is complete. An older file of that name is left as
 * it was until then, and for good when writing fails. The functions below are all
 * that differs between systems. They set errno when they fail. */

#define MX_LOCK_SUFFIX ".lock"
#ifdef _WIN32
#define MX_WHY_NOT "; another program may have the older file open"
#else
#define MX_WHY_NOT ""
#endif

/* What mx_lock returns. The last: this system or file system has no locks. */
enum { MX_LOCKED, MX_LOCK_TAKEN, MX_LOCK_FAILED, MX_LOCK_UNKNOWN };

static char *mx_copy_text(const moxi_allocator *a, const char *s)
{
    size_t n = strlen(s) + 1;
    char *copy = (char *)mx_alloc(a, n);
    if (copy != NULL) memcpy(copy, s, n);
    return copy;
}

#ifdef _WIN32
/* May *path be written? 0: yes, by way of a temporary file; -1: no; and 1, on
 * other systems only: yes, but directly, since it is not a regular file. */
static int mx_target(const moxi_allocator *a, char **path)
{
    wchar_t *wide = mx_wide(a, *path);
    DWORD attr;
    if (wide == NULL) return -1;
    attr = GetFileAttributesW(wide);
    mx_free(a, wide);
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY)) != 0) {
        errno = EACCES;
        return -1;
    }
    return 0;
}

/* Creates a file that does not exist yet and that is to replace `target`; or,
 * when that is NULL, opens path. */
static FILE *mx_create(const moxi_allocator *a, const char *path, const char *target)
{
    wchar_t *wide = mx_wide(a, path);
    FILE *fp = NULL;
    int fd = -1;
    if (wide != NULL && target == NULL) fp = _wfopen(wide, L"wb");
    else if (wide != NULL) fd = _wopen(wide, _O_CREAT | _O_EXCL | _O_WRONLY | _O_BINARY, _S_IREAD | _S_IWRITE);
    if (fd >= 0 && (fp = _fdopen(fd, "wb")) == NULL) _close(fd);
    mx_free(a, wide);
    return fp;
}

/* Renames a file in the way of Windows 10 and later, in which an open file may be
 * replaced: whoever has the old one open keeps it, as on other systems. Not every
 * file system and version can. */
static int mx_rename_over_open(const moxi_allocator *a, const wchar_t *from, const wchar_t *to)
{
    /* FILE_RENAME_INFO, whose first member older headers lack */
    typedef struct mx_rename_info {
        DWORD flags; /* 1: replace; 2: as POSIX has it */
        HANDLE root;
        DWORD length;
        WCHAR name[1];
    } mx_rename_info;
    const FILE_INFO_BY_HANDLE_CLASS rename_info_ex = (FILE_INFO_BY_HANDLE_CLASS)22;
    DWORD room = GetFullPathNameW(to, 0, NULL, NULL), n; /* with the final zero */
    size_t size = sizeof(mx_rename_info) + room * sizeof(WCHAR);
    mx_rename_info *info = (mx_rename_info *)mx_calloc(a, size, 1);
    HANDLE h;
    int ok = 0;
    if (info == NULL || room == 0) {
        mx_free(a, info);
        return 0;
    }
    n = GetFullPathNameW(to, room, info->name, NULL);
    info->flags = 1 | 2;
    info->length = n * sizeof(WCHAR);
    h = CreateFileW(from, DELETE | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        ok = n > 0 && n < room && SetFileInformationByHandle(h, rename_info_ex, info, (DWORD)size) != 0;
        CloseHandle(h);
    }
    mx_free(a, info);
    return ok;
}

static int mx_move(const moxi_allocator *a, const char *from, const char *to)
{
    wchar_t *wfrom = mx_wide(a, from), *wto = mx_wide(a, to);
    int ok = 0, tries;
    for (tries = 0; wfrom != NULL && wto != NULL && !ok && tries < 20; tries++) {
        DWORD why;
        if (tries > 0) Sleep(50); /* virus scanners and the like hold new files for a moment, and readers may close the old one */
        ok = mx_rename_over_open(a, wfrom, wto) || MoveFileExW(wfrom, wto, MOVEFILE_REPLACE_EXISTING) != 0;
        why = ok ? 0 : GetLastError();
        if (why != ERROR_ACCESS_DENIED && why != ERROR_SHARING_VIOLATION && why != ERROR_USER_MAPPED_FILE) break;
    }
    mx_free(a, wfrom);
    mx_free(a, wto);
    if (!ok) errno = EACCES;
    return ok ? 0 : -1;
}

/* Takes the lock that is the file at `path`. A file that is open for one program
 * alone is a lock in itself, and Windows removes it with the program. */
static int mx_lock(const moxi_allocator *a, const char *path, int wait, mx_handle *fd)
{
    wchar_t *wide = mx_wide(a, path);
    DWORD why = 0;
    int denied = 0;
    *fd = MX_NO_HANDLE;
    if (wide == NULL) return MX_LOCK_FAILED;
    for (;;) {
        *fd = CreateFileW(wide, GENERIC_WRITE | DELETE, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
        if (*fd != MX_NO_HANDLE) break;
        why = GetLastError();
        if (why == ERROR_SHARING_VIOLATION ? !wait : why != ERROR_ACCESS_DENIED || ++denied > 50) break;
        Sleep(20); /* access is denied for a moment while the file goes away, and for good without permission */
    }
    mx_free(a, wide);
    if (*fd != MX_NO_HANDLE) return MX_LOCKED;
    mx_failed_with(why);
    return why == ERROR_SHARING_VIOLATION ? MX_LOCK_TAKEN : MX_LOCK_FAILED;
}

static void mx_unlock(const char *path, mx_handle fd)
{
    (void)path;
    CloseHandle(fd);
}

static int mx_delete(const moxi_allocator *a, const char *path)
{
    /* A path of a usual length needs no memory: a writer that ran out of it is to
     * remove its temporary file all the same. */
    wchar_t small[512], *wide = small;
    int rc;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, small, 512) == 0) wide = mx_wide(a, path);
    rc = wide != NULL ? _wremove(wide) : -1;
    if (wide != small) mx_free(a, wide);
    return rc;
}
#else
/* As above. A symbolic link stays; the file it leads to is replaced. */
static int mx_target(const moxi_allocator *a, char **path)
{
    struct stat st;
    char *real, *copy;
    if (stat(*path, &st) != 0) return errno == ENOENT ? 0 : -1;
    if (S_ISDIR(st.st_mode)) {
        errno = EISDIR;
        return -1;
    }
    if (!S_ISREG(st.st_mode)) return 1;
    if (access(*path, W_OK) != 0) return -1;
    real = realpath(*path, NULL);
    if (real == NULL) return -1;
    copy = mx_copy_text(a, real);
    if (copy != NULL) {
        mx_free(a, *path);
        *path = copy;
    }
    free(real);
    if (copy == NULL) errno = ENOMEM;
    return copy != NULL ? 0 : -1;
}

static FILE *mx_create(const moxi_allocator *a, const char *path, const char *target)
{
    struct stat st;
    FILE *fp;
    int fd, old;
    (void)a;
    if (target == NULL) return fopen(path, "wb");
    old = stat(target, &st) == 0; /* the new file is as private as the old one, from the start */
    fd = open(path, O_CREAT | O_EXCL | O_WRONLY, old ? st.st_mode & 0777 : 0666);
    if (fd < 0) return NULL;
    if (old) (void)!fchmod(fd, st.st_mode & 0777);
    fp = fdopen(fd, "wb");
    if (fp == NULL) close(fd);
    return fp;
}

static int mx_move(const moxi_allocator *a, const char *from, const char *to)
{
    (void)a;
    return rename(from, to);
}

static int mx_delete(const moxi_allocator *a, const char *path)
{
    (void)a;
    return remove(path);
}

/* As above. The lock is on the open file (flock), so that it goes with the program
 * that has it, and two writers of one program keep each other out as well. */
static int mx_lock(const moxi_allocator *a, const char *path, int wait, mx_handle *fd)
{
    (void)a;
    *fd = MX_NO_HANDLE;
#ifdef MOXI_NO_LOCK
    (void)path;
    (void)wait;
    return MX_LOCK_UNKNOWN;
#else
    {
        struct stat mine, named;
        int tries, rc, why;
        for (tries = 0; tries < 10000; tries++) {
            *fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0666);
            if (*fd < 0 && errno == EACCES) { /* left behind by another user */
                *fd = open(path, O_RDONLY | O_CLOEXEC);
                if (*fd < 0 && errno == ENOENT) errno = EACCES;
            }
            if (*fd < 0) return errno == ENAMETOOLONG ? MX_LOCK_UNKNOWN : MX_LOCK_FAILED;
            while ((rc = flock(*fd, wait ? LOCK_EX : LOCK_EX | LOCK_NB)) != 0 && errno == EINTR) {}
            /* The writer before this one has removed the file, and another may have
             * made a new one. The lock is the file that has the name. */
            if (rc == 0 && fstat(*fd, &mine) == 0 && stat(path, &named) == 0 && mine.st_dev == named.st_dev && mine.st_ino == named.st_ino) return MX_LOCKED;
            why = errno;
            if (rc != 0 && why != EWOULDBLOCK) unlink(path);
            close(*fd);
            *fd = MX_NO_HANDLE;
            errno = why;
            if (rc != 0) return why == EWOULDBLOCK ? MX_LOCK_TAKEN : MX_LOCK_UNKNOWN;
        }
        return MX_LOCK_UNKNOWN;
    }
#endif
}

static void mx_unlock(const char *path, mx_handle fd)
{
    unlink(path); /* first, since afterwards it may be that of another writer */
#ifndef MOXI_NO_LOCK
    flock(fd, LOCK_UN); /* also for a child process that has a copy of fd */
#endif
    close(fd);
}
#endif

int moxi_writer_open_path(const char *path, const moxi_writer_options *options, moxi_writer **out)
{
    moxi_allocator al;
    moxi_sink sink;
    FILE *fp = NULL;
    char *target, *temp = NULL, *lock = NULL;
    mx_handle lock_fd = MX_NO_HANDLE;
    size_t len, dir;
    int rc = MOXI_E_IO, kind, tries, why, locked = MX_LOCKED;
    if (out == NULL) return MOXI_E_ARG;
    *out = NULL;
    if (path == NULL || path[0] == '\0') return mx_w_not_open(options, MOXI_E_ARG, "the file has no name");
    memset(&al, 0, sizeof al);
    if (options != NULL) al = options->allocator;
    target = mx_copy_text(&al, path);
    if (target == NULL) return mx_w_not_open(options, MOXI_E_NOMEM, "out of memory");
    errno = 0;
    kind = mx_target(&al, &target);
    if (kind == 1) fp = mx_create(&al, target, NULL);
    len = strlen(target);
    if (kind == 0 && (options == NULL || options->lock != MOXI_LOCK_NONE)) {
        lock = (char *)mx_alloc(&al, (uint64_t)len + sizeof MX_LOCK_SUFFIX);
        if (lock != NULL) {
            memcpy(lock, target, len);
            memcpy(lock + len, MX_LOCK_SUFFIX, sizeof MX_LOCK_SUFFIX);
            locked = mx_lock(&al, lock, options == NULL || options->lock != MOXI_LOCK_TRY, &lock_fd);
        } else {
            rc = MOXI_E_NOMEM;
        }
        if (lock == NULL || locked == MX_LOCK_TAKEN || locked == MX_LOCK_FAILED) kind = -1;
        if (locked == MX_LOCK_TAKEN) rc = MOXI_E_BUSY;
    }
    if (kind == 0) {
        for (dir = len; dir > 0 && target[dir - 1] != '/'; dir--) {
#ifdef _WIN32
            if (target[dir - 1] == '\\' || target[dir - 1] == ':') break;
#endif
        }
        temp = (char *)mx_alloc(&al, (uint64_t)dir + 32);
        if (temp == NULL) rc = MOXI_E_NOMEM;
        for (tries = 0; temp != NULL && fp == NULL && tries < 100; tries++) {
            /* Any name will do that is not taken; O_EXCL finds out. */
            uint64_t id = ((uint64_t)time(NULL) << 20) ^ ((uint64_t)clock() << 40) ^ (uint64_t)(size_t)target ^ (uint64_t)tries;
            memcpy(temp, target, dir);
            snprintf(temp + dir, 32, ".moxi-%016" PRIx64 ".tmp", MX_U(id * 0x9E3779B97F4A7C15u));
            errno = 0;
            fp = mx_create(&al, temp, target);
            if (fp == NULL && errno != EEXIST) break;
        }
    }
    if (fp != NULL) {
        sink.write = mx_fp_write;
        sink.ctx = fp;
        rc = moxi_writer_open(&sink, options, out);
        if (rc == MOXI_OK) {
            (*out)->fp = fp;
            (*out)->path = target;
            (*out)->temp = temp;
            (*out)->lock_fd = lock_fd;
            if (locked == MX_LOCKED) (*out)->lock = lock;
            else mx_free(&al, lock);
            return MOXI_OK;
        }
    }
    why = errno;
    if (fp == NULL && rc == MOXI_E_NOMEM) mx_w_not_open(options, rc, "out of memory");
    else if (rc == MOXI_E_BUSY) mx_w_not_open(options, rc, "another writer is at %.*s", mx_cut(path, 200), path);
    else if (fp == NULL) mx_w_not_open(options, rc, "cannot create %.*s: %s", mx_cut(path, 200), path, why != 0 ? strerror(why) : "unknown error");
    if (fp != NULL) {
        fclose(fp);
        if (temp != NULL) mx_delete(&al, temp);
    }
    if (lock_fd != MX_NO_HANDLE) mx_unlock(lock, lock_fd);
    mx_free(&al, lock);
    mx_free(&al, temp);
    mx_free(&al, target);
    errno = why;
    return rc;
}

/* Lets the next writer in. */
static void mx_w_unlock(moxi_writer *w)
{
    if (w->lock == NULL) return;
    mx_unlock(w->lock, w->lock_fd);
    mx_free(&w->al, w->lock);
    w->lock = NULL;
}

/* Closes a complete file and gives it its name. */
static int mx_w_place(moxi_writer *w)
{
    int bad = fflush(w->fp) != 0 || ferror(w->fp) != 0;
    bad = fclose(w->fp) != 0 || bad;
    w->fp = NULL;
    if (bad) return mx_w_fail(w, MOXI_E_IO, "cannot write the end of the file");
    if (w->validate && w->temp != NULL) {
        moxi_open_options oo;
        moxi_file *f = NULL;
        char msg[MX_ERRLEN] = "";
        int rc;
        memset(&oo, 0, sizeof oo);
        oo.allocator = w->al;
        oo.max_block_size = UINT64_MAX;
        oo.errbuf = msg;
        oo.errbuf_size = sizeof msg;
        rc = moxi_open_path(w->temp, &oo, &f);
        if (rc == MOXI_OK && (rc = moxi_validate(f)) != MOXI_OK) snprintf(msg, sizeof msg, "%s", moxi_errmsg(f));
        moxi_close(f);
        if (rc != MOXI_OK) {
            mx_w_fail(w, rc == MOXI_E_NOMEM || rc == MOXI_E_IO ? rc : MOXI_E_ARG,
                      "the content does not make a valid moxi file: %.*s", mx_cut(msg, 200), msg);
            w->broken = 1;
            return w->err.code;
        }
    }
    if (w->temp != NULL) {
        if (mx_move(&w->al, w->temp, w->path) != 0)
            return mx_w_fail(w, MOXI_E_IO, "the file is complete but cannot be moved to its place: %s" MX_WHY_NOT, strerror(errno));
        mx_free(&w->al, w->temp);
        w->temp = NULL;
        mx_w_unlock(w);
    }
    return MOXI_OK;
}
#endif

int moxi_writer_close(moxi_writer *w)
{
    moxi_allocator al;
    uint64_t i;
    int rc;
    if (w == NULL) return MOXI_OK;
    al = w->al;
    rc = w->finished ? MOXI_OK : w->failed;
#ifndef MOXI_NO_ZSTD
    if (w->cctx != NULL) ZSTD_freeCCtx((ZSTD_CCtx *)w->cctx);
#endif
#ifndef MOXI_NO_STDIO
    if (w->fp != NULL) fclose(w->fp); /* never finished, so what is lost here is of no use */
    if (w->temp != NULL && mx_delete(&al, w->temp) != 0 && rc == MOXI_OK) rc = MOXI_E_IO;
    mx_w_unlock(w);
    mx_free(&al, w->temp);
    mx_free(&al, w->path);
#endif
    for (i = 0; i < w->n_names; i++) mx_free(&al, w->names[i]);
    for (i = 0; w->held != NULL && i < w->n_arrays; i++) mx_held_drop(w->held[i]);
    mx_free(&al, w->held);
    mx_free(&al, w->parents);
    mx_free(&al, w->texts);
    mx_free(&al, w->no_hashes);
    mx_free(&al, w->names);
    mx_free(&al, w->blocks);
    mx_free(&al, w->arrays);
    mx_free(&al, w->axes);
    mx_free(&al, w->fields);
    mx_free(&al, w->matrices);
    mx_free(&al, w->chunks);
    mx_free(&al, w->trees);
    mx_free(&al, w->hiers);
    mx_free(&al, w->levels);
    mx_free(&al, w->attrs);
    mx_free(&al, w);
    return rc;
}

int moxi_writer_set_codec(moxi_writer *w, int codec)
{
    int rc = mx_w_ready(w);
    if (rc != MOXI_OK) return rc;
#ifdef MOXI_NO_ZSTD
    if (codec == MOXI_CODEC_ZSTD) return mx_w_fail(w, MOXI_E_UNSUPPORTED, "this build has no zstd support");
#endif
    if (codec != MOXI_CODEC_NONE && codec != MOXI_CODEC_ZSTD) return mx_w_fail(w, MOXI_E_ARG, "unknown codec %d", codec);
    w->codec = codec;
    return MOXI_OK;
}

const char *moxi_writer_errmsg(const moxi_writer *w) { return w != NULL ? w->err.msg : "no writer"; }

int moxi_writer_sha256(const moxi_writer *w, uint8_t sha256[32])
{
    if (w == NULL || sha256 == NULL || !w->finished) return MOXI_E_ARG;
    memcpy(sha256, w->sha256, 32);
    return MOXI_OK;
}

/* ---- arrays -------------------------------------------------------------- */

/* The buffers of an array on their way into a file or a dataset. */
typedef struct mx_buffers {
    const uint8_t *validity, *extra;
    const void *data;
    uint64_t data_size, extra_size;
    void *own[3]; /* validity, data and extra, when they are the writer's to keep or free */
} mx_buffers;

static void mx_free_buffers(const moxi_allocator *al, mx_buffers *b)
{
    int i;
    for (i = 0; i < 3; i++) mx_free(al, b->own[i]);
    memset(b, 0, sizeof *b);
}

/* Room for one more array. */
static int mx_w_array_room(moxi_writer *w)
{
    int rc = MX_PUSH(w, arrays, n_arrays, c_arrays);
    if (rc == MOXI_OK && w->memory && mx_reserve(&w->al, &w->held, &w->c_held, w->n_arrays, w->n_arrays + 1, sizeof *w->held) != MOXI_OK) rc = mx_w_nomem(w);
    if (rc == MOXI_OK && mx_reserve(&w->al, &w->no_hashes, &w->c_no_hashes, w->n_arrays, w->n_arrays + 1, 1) != MOXI_OK) rc = mx_w_nomem(w);
    if (rc == MOXI_OK) w->no_hashes[w->n_arrays] = 0;
    return rc;
}

/* Is it a hash in text form (spec F4.1)? */
static int mx_hash_ok(const uint8_t *s, uint64_t n)
{
    uint64_t i;
    if (n != 64) return 0;
    for (i = 0; i < n; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return 0;
    return 1;
}

/* Is every element of a string array there, and the hash of a file? The first that is not ends
 * the search, so that this costs nothing for other text. */
static int mx_all_hashes(const moxi_array_info *a, const mx_buffers *b)
{
    const uint64_t *off = (const uint64_t *)b->data;
    uint64_t i;
    if (a->null_count > 0) return 0;
    for (i = 0; i < a->length; i++)
        if (!mx_hash_ok(b->extra + off[i], off[i + 1] - off[i])) return 0;
    return 1;
}

static mx_held *mx_new_held(const moxi_allocator *al)
{
    mx_held *h = (mx_held *)mx_calloc(al, 1, sizeof *h);
    if (h == NULL) return NULL;
    h->al = *al;
    h->users = 1;
    return h;
}

/* Keeps an array in memory. Buffers that are lent stay where they are, and others are
 * copied unless they are the writer's own. */
static int mx_w_hold(moxi_writer *w, mx_buffers *b, mx_lent *lent)
{
    const void *from[3];
    uint64_t size[3];
    mx_held *h = mx_new_held(&w->al);
    int i, uses_lent = 0;
    if (h == NULL) return mx_w_nomem(w);
    from[0] = b->validity;
    from[1] = b->data;
    from[2] = b->extra;
    size[0] = b->validity != NULL ? mx_bitmap_bytes(w->arrays[w->n_arrays].length) : 0;
    size[1] = b->data_size;
    size[2] = b->extra_size;
    for (i = 0; i < 3; i++) {
        if (b->own[i] != NULL) {
            h->own[i] = b->own[i];
            b->own[i] = NULL;
        } else if (from[i] != NULL && lent != NULL) {
            uses_lent = 1;
        } else if (from[i] != NULL || i == 1 || (i == 2 && w->arrays[w->n_arrays].type == MOXI_STRING)) { /* what an array has is never NULL */
            h->own[i] = mx_alloc(&w->al, size[i]);
            if (h->own[i] == NULL) {
                mx_held_drop(h);
                return mx_w_nomem(w);
            }
            if (size[i] > 0) memcpy(h->own[i], from[i], (size_t)size[i]);
            from[i] = h->own[i];
        }
    }
    h->validity = (const uint8_t *)from[0];
    h->data = from[1];
    h->extra = (const uint8_t *)from[2];
    h->data_size = b->data_size;
    h->extra_size = b->extra_size;
    if (uses_lent) {
        mx_count_add(&lent->users, 1);
        h->lent = lent;
    }
    w->held[w->n_arrays] = h;
    return MOXI_OK;
}

/* Remembers an array of one string that goes into the file, where the writer cannot read it
 * again when it checks the attributes. `end` is where the text ends. */
static int mx_w_keep_text(moxi_writer *w, const moxi_array_info *a, uint32_t array_no, const uint8_t *text, uint64_t end)
{
    mx_text t;
    int rc;
    if (a->type != MOXI_STRING || a->logical != MOXI_L_NONE || a->length != 1 || a->null_count != 0 || end > 0xFFFFFFFFu) return MOXI_OK;
    if ((rc = mx_w_name(w, (const char *)text, (size_t)end, &t.text)) != MOXI_OK) return rc;
    if (mx_reserve(&w->al, &w->texts, &w->c_texts, w->n_texts, w->n_texts + 1, sizeof *w->texts) != MOXI_OK) return mx_w_nomem(w);
    t.array = array_no;
    w->texts[w->n_texts++] = t;
    return MOXI_OK;
}

/* Puts an array whose content is in order into the file or the dataset. *a has all but
 * its blocks. Whatever happens, the buffers are not the caller's any more. */
static int mx_w_put(moxi_writer *w, moxi_array_info *a, mx_buffers *b, mx_lent *lent, uint32_t *array_no)
{
    const unsigned item = a->type == MOXI_BOOL ? 1 : mx_elem_size(a->type);
    int rc = mx_w_array_room(w), try_delta;
    a->validity_block = a->data_block = a->extra_block = MOXI_NONE;
    if (rc == MOXI_OK) w->no_hashes[w->n_arrays] = a->type == MOXI_STRING && !mx_all_hashes(a, b);
    if (rc == MOXI_OK && w->memory) {
        w->arrays[w->n_arrays] = *a;
        rc = mx_w_hold(w, b, lent);
    } else if (rc == MOXI_OK) {
        const uint8_t *data = (const uint8_t *)b->data;
        if (MX_SWAP && item > 1 && b->data_size > 0) { /* into the byte order of the file */
            if (b->own[1] == NULL) {
                b->own[1] = mx_alloc(&w->al, b->data_size);
                if (b->own[1] == NULL) rc = mx_w_nomem(w);
                else memcpy(b->own[1], data, (size_t)b->data_size);
            }
            data = (const uint8_t *)b->own[1];
            if (rc == MOXI_OK) mx_swap_bytes((uint8_t *)b->own[1], b->data_size / item, item);
        }
        if (rc == MOXI_OK && b->validity != NULL) rc = mx_w_block(w, b->validity, mx_bitmap_bytes(a->length), 1, 0, &a->validity_block);
        try_delta = a->type == MOXI_UINT32 || a->type == MOXI_UINT64 || a->type == MOXI_STRING || a->type == MOXI_LIST;
        if (rc == MOXI_OK) rc = mx_w_block(w, data, b->data_size, item, try_delta, &a->data_block);
        if (rc == MOXI_OK && a->type == MOXI_STRING) rc = mx_w_block(w, b->extra, b->extra_size, 1, 0, &a->extra_block);
        if (rc == MOXI_OK) rc = mx_w_keep_text(w, a, (uint32_t)w->n_arrays, b->extra, b->extra_size);
        if (rc == MOXI_OK) w->arrays[w->n_arrays] = *a;
    }
    mx_free_buffers(&w->al, b);
    if (rc == MOXI_OK) *array_no = (uint32_t)w->n_arrays++;
    return rc;
}

/* Is all zero that is under a missing element? */
static int mx_zero_under_missing(const uint8_t *data, const uint8_t *validity, uint64_t n, unsigned es)
{
    uint64_t i;
    unsigned k;
    for (i = 0; i < n; i++)
        if (!MOXI_BIT(validity, i))
            for (k = 0; k < es; k++)
                if (data[i * es + k] != 0) return 0;
    return 1;
}

static int mx_w_add(moxi_writer *w, const moxi_array_spec *s, mx_lent *lent, uint32_t *array_no)
{
    moxi_array_info a;
    mx_buffers b;
    uint64_t child_length = 0, ref_length = 0, i, nulls = 0;
    const uint64_t vb = s != NULL ? mx_bitmap_bytes(s->length) : 0;
    const uint8_t tail = (uint8_t)(s == NULL || s->length % 8 == 0 ? 0xFFu : (1u << (s->length % 8)) - 1u); /* the bits in use of a last byte */
    int rc;
    mx_err ce;

    if ((rc = mx_w_ready(w)) != MOXI_OK) return rc;
    if (s == NULL || array_no == NULL) return mx_w_fail(w, MOXI_E_ARG, "NULL argument");
    if (s->type < MOXI_BOOL || s->type > MOXI_LIST) return mx_w_fail(w, MOXI_E_ARG, "unknown array type %u", s->type);
    if (s->logical > MOXI_L_REF) return mx_w_fail(w, MOXI_E_ARG, "unknown logical type %u", s->logical);
    if (s->logical == MOXI_L_ENUM && s->type != MOXI_UINT8 && s->type != MOXI_UINT16 && s->type != MOXI_UINT32)
        return mx_w_fail(w, MOXI_E_ARG, "enum codes must be uint8, uint16 or uint32");
    if (s->logical == MOXI_L_REF && s->type != MOXI_UINT32) return mx_w_fail(w, MOXI_E_ARG, "a ref must be uint32");
    memset(&b, 0, sizeof b);
    if (!mx_data_size(s->type, s->length, &b.data_size) || b.data_size > (uint64_t)SIZE_MAX)
        return mx_w_fail(w, MOXI_E_ARG, "the array is too long");
    if (s->data == NULL && b.data_size > 0) return mx_w_fail(w, MOXI_E_ARG, "data is NULL");

    memset(&a, 0, sizeof a);
    a.type = s->type;
    a.logical = s->logical;
    a.flags = s->flags;
    a.child_array = MOXI_NONE;
    a.logical_param = s->logical == MOXI_L_REF ? s->logical_param : 0;
    a.length = s->length;

    if (s->type == MOXI_LIST || s->logical == MOXI_L_ENUM) {
        if (s->child_array >= w->n_arrays) return mx_w_fail(w, MOXI_E_ARG, "child_array does not exist yet");
        if (s->type == MOXI_LIST && w->arrays[s->child_array].type == MOXI_LIST)
            return mx_w_fail(w, MOXI_E_ARG, "a list cannot hold lists");
        a.child_array = s->child_array;
        child_length = w->arrays[s->child_array].length;
    }
    if (s->logical == MOXI_L_REF) {
        if (s->logical_param >= w->n_axes) return mx_w_fail(w, MOXI_E_ARG, "a ref points at an axis that does not exist yet");
        ref_length = w->axes[s->logical_param].length;
    }

    /* Missing elements: count them, and drop the bitmap when none are. */
    b.data = s->data;
    if (s->validity != NULL) nulls = s->length - mx_popcount_bits(s->validity, s->length);
    if (nulls > 0) {
        b.validity = s->validity;
        if ((s->validity[vb - 1] & (uint8_t)~tail) != 0) {
            b.own[0] = mx_alloc(&w->al, vb);
            if (b.own[0] == NULL) return mx_w_nomem(w);
            memcpy(b.own[0], s->validity, (size_t)vb);
            ((uint8_t *)b.own[0])[vb - 1] &= tail;
            b.validity = (const uint8_t *)b.own[0];
        }
    }
    a.null_count = nulls;

    /* Canonical data: zero under missing elements, zero in unused bits. */
    if (s->type == MOXI_BOOL ? b.data_size > 0 : mx_is_numeric(s->type) && b.validity != NULL &&
                                                 !mx_zero_under_missing((const uint8_t *)s->data, b.validity, s->length, mx_elem_size(s->type))) {
        const unsigned es = mx_elem_size(s->type);
        uint8_t *copy = (uint8_t *)mx_alloc(&w->al, b.data_size);
        b.own[1] = copy;
        if (copy == NULL) {
            mx_free_buffers(&w->al, &b);
            return mx_w_nomem(w);
        }
        memcpy(copy, s->data, (size_t)b.data_size);
        if (s->type == MOXI_BOOL) {
            copy[b.data_size - 1] &= tail;
            for (i = 0; i < b.data_size && b.validity != NULL; i++) copy[i] &= b.validity[i];
        } else {
            for (i = 0; i < s->length; i++)
                if (!MOXI_BIT(b.validity, i)) memset(copy + i * es, 0, es);
        }
        b.data = copy;
    }
    if (s->type == MOXI_STRING) {
        b.extra = s->extra;
        b.extra_size = ((const uint64_t *)s->data)[s->length];
        if (b.extra == NULL && b.extra_size > 0) {
            mx_free_buffers(&w->al, &b);
            return mx_w_fail(w, MOXI_E_ARG, "extra is NULL");
        }
    }

    rc = mx_check_content(&a, b.validity, b.data, b.extra, b.extra_size, child_length, ref_length, &ce);
    if (rc != MOXI_OK) {
        mx_free_buffers(&w->al, &b);
        return mx_w_fail(w, MOXI_E_ARG, "invalid array: %.*s", mx_cut(ce.msg, 200), ce.msg);
    }
    return mx_w_put(w, &a, &b, lent, array_no);
}

/* Memory that the caller lends for a call: NULL when it does not. */
static int mx_lend(moxi_writer *w, void (*release)(void *ctx), void *ctx, mx_lent **out)
{
    *out = NULL;
    if (release == NULL) return MOXI_OK;
    *out = (mx_lent *)mx_calloc(&w->al, 1, sizeof **out);
    if (*out == NULL) return mx_w_nomem(w);
    (*out)->al = w->al;
    (*out)->users = 1;
    (*out)->release = release;
    (*out)->ctx = ctx;
    return MOXI_OK;
}

/* Ends that call. When it failed, the memory is the caller's again, and a writer that
 * already uses some of it is done for. */
static int mx_lend_end(moxi_writer *w, mx_lent *l, int rc)
{
    if (l != NULL && rc != MOXI_OK) {
        l->release = NULL;
        if (mx_count_add(&l->users, 0) > 1 && !w->broken) w->broken = 1, w->failed = rc;
    }
    mx_lent_drop(l);
    return rc;
}

int moxi_add_array(moxi_writer *w, const moxi_array_spec *s, uint32_t *array_no)
{
    mx_lent *lent;
    int rc = mx_w_ready(w);
    if (rc != MOXI_OK) return rc;
    if (s == NULL) return mx_w_fail(w, MOXI_E_ARG, "NULL argument");
    if ((rc = mx_lend(w, s->release, s->release_ctx, &lent)) != MOXI_OK) return rc;
    return mx_lend_end(w, lent, mx_w_add(w, s, lent, array_no));
}

int moxi_add_strings(moxi_writer *w, const char *const *strs, const uint64_t *lens, uint64_t n, uint32_t *array_no)
{
    moxi_array_spec s;
    uint64_t *off, total = 0, i;
    uint8_t *bytes, *validity;
    int rc, any_missing = 0;
    if ((rc = mx_w_ready(w)) != MOXI_OK) return rc;
    if (strs == NULL && n > 0) return mx_w_fail(w, MOXI_E_ARG, "strs is NULL");
    off = (uint64_t *)mx_calloc(&w->al, n + 1, sizeof *off);
    validity = (uint8_t *)mx_calloc(&w->al, mx_bitmap_bytes(n), 1);
    if (off == NULL || validity == NULL) {
        mx_free(&w->al, off);
        mx_free(&w->al, validity);
        return mx_w_nomem(w);
    }
    for (i = 0; i < n; i++) {
        off[i] = total;
        if (strs[i] == NULL) any_missing = 1;
        else {
            total += lens != NULL ? lens[i] : (uint64_t)strlen(strs[i]);
            validity[i >> 3] |= (uint8_t)(1u << (i & 7));
        }
    }
    off[n] = total;
    bytes = (uint8_t *)mx_alloc(&w->al, total);
    if (bytes == NULL) {
        mx_free(&w->al, off);
        mx_free(&w->al, validity);
        return mx_w_nomem(w);
    }
    for (i = 0; i < n; i++)
        if (off[i + 1] > off[i]) memcpy(bytes + off[i], strs[i], (size_t)(off[i + 1] - off[i]));
    memset(&s, 0, sizeof s);
    s.type = MOXI_STRING;
    s.child_array = MOXI_NONE;
    s.length = n;
    s.validity = any_missing ? validity : NULL;
    s.data = off;
    s.extra = bytes;
    rc = moxi_add_array(w, &s, array_no);
    mx_free(&w->al, off);
    mx_free(&w->al, validity);
    mx_free(&w->al, bytes);
    return rc;
}

/* ---- numbers of the caller ------------------------------------------------ */

static int mx_is_integer(uint8_t type) { return type >= MOXI_INT8 && type <= MOXI_UINT64; }

/* Finds the stored type for numbers that go by in runs. */
typedef struct mx_choice {
    uint8_t held, type; /* type 0: the narrowest integer type is to be found */
    int fits;
    int64_t low; /* of all present values and zero */
    uint64_t high;
    mx_numbers scratch;
} mx_choice;

static int mx_choose_start(mx_choice *c, const moxi_values *x)
{
    memset(c, 0, sizeof *c);
    c->held = x->type;
    c->fits = 1;
    if (x->type < MOXI_BOOL || x->type > MOXI_FLOAT64) return 0;
    if (x->store == 0) c->type = mx_is_integer(x->type) ? 0 : x->type;
    else if (x->store == MOXI_INTEGER) c->type = 0;
    else if (x->store <= MOXI_FLOAT64) c->type = x->store;
    else return 0;
    return 1;
}

static void mx_choose_add(mx_choice *c, const mx_run *r, uint64_t n)
{
    uint64_t i;
    if (!c->fits || c->type == c->held) return;
    if (c->type != 0) {
        memset(&c->scratch, 0, sizeof c->scratch);
        c->fits = mx_store(r, n, c->type, &c->scratch, mx_from(0, 1), NULL, 0) == n;
        return;
    }
    for (i = 0; i < n; i++) {
        int64_t s = 0;
        uint64_t u = 0;
        if (!r->ok[i]) continue;
        if (r->kind == MX_SIGNED && r->v.s[i] < 0) s = r->v.s[i];
        else if (r->kind != MX_REAL) u = r->v.u[i];
        else if (r->v.d[i] < 0.0 ? !mx_double_to_i64(r->v.d[i], &s) : !mx_double_to_u64(r->v.d[i], &u) || mx_negative_zero(r->v.d[i])) c->fits = 0;
        if (s < c->low) c->low = s;
        if (u > c->high) c->high = u;
    }
}

/* The type, or 0 when there is none (spec D16.3). */
static uint8_t mx_choose_end(const mx_choice *c)
{
    static const uint64_t top[4] = {INT8_MAX, INT16_MAX, INT32_MAX, INT64_MAX};
    uint8_t k;
    if (!c->fits || c->type != 0) return c->fits ? c->type : 0;
    for (k = 0; k < 4; k++) {
        if (c->low < 0 ? c->low >= -(int64_t)top[k] - 1 && c->high <= top[k] : c->high <= 2 * top[k] + 1)
            return (uint8_t)((c->low < 0 ? MOXI_INT8 : MOXI_UINT8) + k);
    }
    return 0;
}

static int mx_choose(mx_choice *c, const moxi_values *x, uint64_t n)
{
    mx_run r;
    uint64_t at, m;
    if (!mx_choose_start(c, x) || (x->data == NULL && n > 0)) return MOXI_E_ARG;
    for (at = 0; at < n && c->fits && c->type != c->held; at += m) {
        m = n - at < MX_RUN ? n - at : MX_RUN;
        mx_load(x, mx_from(at, 1), m, &r);
        mx_choose_add(c, &r, m);
    }
    return mx_choose_end(c) != 0 ? MOXI_OK : MOXI_E_RANGE;
}

int moxi_stored_type(const moxi_values *x, uint64_t n, uint8_t *type)
{
    mx_choice c;
    int rc;
    if (x == NULL || type == NULL) return MOXI_E_ARG;
    rc = mx_choose(&c, x, n);
    *type = rc == MOXI_OK ? mx_choose_end(&c) : 0;
    return rc;
}

/* The message for the two failures of mx_choose. */
static int mx_w_no_type(moxi_writer *w, int rc, const mx_choice *c)
{
    if (rc == MOXI_E_ARG) return mx_w_fail(w, rc, "the values are NULL or have an unknown type");
    if (c->type == 0) return mx_w_fail(w, rc, "not all values are integers, or no integer type holds them all");
    return mx_w_fail(w, rc, "a value does not fit the type %s", moxi_type_name(c->type));
}

/* Is no element the one that stands for a missing one? */
static int mx_no_sentinel(const moxi_values *x, uint64_t n)
{
    moxi_values y = *x;
    mx_run r;
    uint64_t at, m;
    if (x->missing == NULL) return 1;
    y.validity = NULL; /* elements that are missing in both ways count, too */
    for (at = 0; at < n; at += m) {
        m = n - at < MX_RUN ? n - at : MX_RUN;
        mx_load(&y, mx_from(at, 1), m, &r);
        if (memchr(r.ok, 0, (size_t)m) != NULL) return 0;
    }
    return 1;
}

static int mx_w_values(moxi_writer *w, const moxi_values *x, uint64_t n, moxi_array_spec *s, uint32_t *array_no)
{
    mx_lent *lent;
    mx_choice c;
    uint64_t missing = 0, size;
    uint8_t *validity = NULL;
    void *data = NULL;
    int rc = mx_choose(&c, x, n);
    if (rc != MOXI_OK) return mx_w_no_type(w, rc, &c);
    s->type = mx_choose_end(&c);
    s->length = n;
    s->validity = x->validity;
    s->data = x->data;
    if ((rc = mx_lend(w, x->release, x->release_ctx, &lent)) != MOXI_OK) return rc;
    if (s->type == x->type && mx_no_sentinel(x, n)) return mx_lend_end(w, lent, mx_w_add(w, s, lent, array_no)); /* as it is */
    if (mx_data_size(s->type, n, &size)) data = mx_calloc(&w->al, size, 1);
    validity = (uint8_t *)mx_calloc(&w->al, mx_bitmap_bytes(n), 1);
    if (data == NULL || validity == NULL) rc = mx_w_nomem(w);
    else rc = mx_copy(x, mx_from(0, 1), n, s->type, data, mx_from(0, 1), NULL, validity, 0, &missing);
    if (rc == MOXI_OK) {
        s->validity = validity;
        s->data = data;
        rc = mx_w_add(w, s, NULL, array_no);
    }
    mx_free(&w->al, data);
    mx_free(&w->al, validity);
    return mx_lend_end(w, lent, rc);
}

int moxi_add_values(moxi_writer *w, const moxi_values *values, uint64_t n, uint8_t logical, uint32_t ref_axis, uint32_t *array_no)
{
    static const uint8_t usual[5] = {0, 0, MOXI_INT32, MOXI_INT64, MOXI_UINT32};
    moxi_array_spec s;
    moxi_values x;
    int rc;
    if ((rc = mx_w_ready(w)) != MOXI_OK) return rc;
    if (values == NULL) return mx_w_fail(w, MOXI_E_ARG, "NULL argument");
    if (logical > MOXI_L_REF || logical == MOXI_L_ENUM) return mx_w_fail(w, MOXI_E_ARG, "unknown logical type %u", logical);
    x = *values;
    if (x.store == 0) x.store = usual[logical];
    memset(&s, 0, sizeof s);
    s.logical = logical;
    s.logical_param = ref_axis;
    s.child_array = MOXI_NONE;
    return mx_w_values(w, &x, n, &s, array_no);
}

int moxi_add_enum(moxi_writer *w, const moxi_values *codes, uint64_t n, uint32_t levels_array, int ordered, uint32_t *array_no)
{
    moxi_array_spec s;
    moxi_values x;
    uint64_t n_levels;
    int rc;
    if ((rc = mx_w_ready(w)) != MOXI_OK) return rc;
    if (codes == NULL) return mx_w_fail(w, MOXI_E_ARG, "NULL argument");
    if (levels_array >= w->n_arrays) return mx_w_fail(w, MOXI_E_ARG, "levels_array does not exist yet");
    n_levels = w->arrays[levels_array].length;
    x = *codes;
    if (x.store == 0) x.store = n_levels <= 256 ? MOXI_UINT8 : n_levels <= 65536 ? MOXI_UINT16 : MOXI_UINT32;
    memset(&s, 0, sizeof s);
    s.logical = MOXI_L_ENUM;
    s.flags = ordered ? MOXI_ARRAY_ORDERED : 0;
    s.child_array = levels_array;
    return mx_w_values(w, &x, n, &s, array_no);
}

/* ---- objects ------------------------------------------------------------- */

int moxi_add_axis(moxi_writer *w, const char *name, size_t name_len, int is_feature, uint32_t ids_array, uint32_t *axis_no)
{
    moxi_axis x;
    int rc;
    if ((rc = mx_w_ready(w)) != MOXI_OK) return rc;
    if (ids_array >= w->n_arrays) return mx_w_fail(w, MOXI_E_ARG, "ids_array does not exist yet");
    if (w->n_axes == 0 && is_feature) return mx_w_fail(w, MOXI_E_ARG, "the first axis is the sample axis, so its entries are not features");
    if (w->n_axes == 0 && (name == NULL || name_len != 7 || memcmp(name, MOXI_SAMPLES, 7) != 0))
        return mx_w_fail(w, MOXI_E_ARG, "the first axis is the sample axis, and its name must be `samples` (D8.1)");
    if (w->n_axes > 0 && moxi_means_samples(name, name_len))
        return mx_w_fail(w, MOXI_E_ARG, "only the first axis can be called `sample` or `samples`, in any letter case (D8.1)");
    memset(&x, 0, sizeof x);
    if ((rc = MX_PUSH(w, axes, n_axes, c_axes)) != MOXI_OK) return rc;
    if ((rc = mx_w_name(w, name, name_len, &x.name)) != MOXI_OK) return rc;
    x.is_feature = is_feature != 0;
    x.ids_array = ids_array;
    x.length = w->arrays[ids_array].length;
    if (axis_no != NULL) *axis_no = (uint32_t)w->n_axes;
    w->axes[w->n_axes++] = x;
    return MOXI_OK;
}

/* `derived_from` and the column `inputs` of the history list hashes (spec D16.6). Those that come
 * from a file or a dataset stay as they are: a reader does not reject them, and a bad one is no
 * reason to refuse to add something to the file. */
static int mx_w_check_hashes(moxi_writer *w, const char *key, uint32_t array)
{
    if (array >= w->n_arrays) return mx_w_fail(w, MOXI_E_ARG, "the array of `%s` does not exist yet", key);
    if (w->arrays[array].type == MOXI_LIST) array = w->arrays[array].child_array;
    if (!mx_has_type(&w->arrays[array], "string") || !w->no_hashes[array]) return MOXI_OK; /* another type is refused in the end */
    return mx_w_fail(w, MOXI_E_ARG, "`%s` lists the hashes of files, each as 64 digits from 0 to f, and has another element (D16.6)", key);
}

static int mx_w_field(moxi_writer *w, uint8_t owner_type, uint32_t owner, const char *name, size_t name_len,
                      uint32_t array, uint32_t reason_array, uint32_t *field_no)
{
    moxi_field x;
    int rc;
    if ((rc = mx_w_ready(w)) != MOXI_OK) return rc;
    memset(&x, 0, sizeof x);
    if ((rc = MX_PUSH(w, fields, n_fields, c_fields)) != MOXI_OK) return rc;
    if ((rc = mx_w_name(w, name, name_len, &x.name)) != MOXI_OK) return rc;
    x.owner_type = owner_type;
    x.owner = owner_type == MOXI_OWNER_HISTORY ? 0 : owner;
    x.array = array;
    x.reason_array = reason_array;
    if (field_no != NULL) *field_no = (uint32_t)w->n_fields;
    w->fields[w->n_fields++] = x;
    return MOXI_OK;
}

int moxi_add_field(moxi_writer *w, uint8_t owner_type, uint32_t owner, const char *name, size_t name_len,
                   uint32_t array, uint32_t reason_array, uint32_t *field_no)
{
    int rc = mx_w_ready(w);
    if (rc == MOXI_OK && owner_type == MOXI_OWNER_HISTORY && name != NULL && name_len == 6 && memcmp(name, "inputs", 6) == 0 &&
        (array >= w->n_arrays || w->arrays[array].type == MOXI_LIST))
        rc = mx_w_check_hashes(w, "inputs", array);
    return rc != MOXI_OK ? rc : mx_w_field(w, owner_type, owner, name, name_len, array, reason_array, field_no);
}

static int mx_w_attr(moxi_writer *w, uint8_t owner_type, uint32_t owner, const char *key, size_t key_len, uint32_t array, int scalar)
{
    moxi_attr x;
    int rc;
    if ((rc = mx_w_ready(w)) != MOXI_OK) return rc;
    memset(&x, 0, sizeof x);
    if ((rc = MX_PUSH(w, attrs, n_attrs, c_attrs)) != MOXI_OK) return rc;
    if ((rc = mx_w_name(w, key, key_len, &x.key)) != MOXI_OK) return rc;
    x.owner_type = owner_type;
    x.owner = owner_type == MOXI_OWNER_FILE ? 0 : owner;
    x.flags = scalar ? MOXI_ATTR_SCALAR : 0;
    x.array = array;
    w->attrs[w->n_attrs++] = x;
    return MOXI_OK;
}

int moxi_add_attr(moxi_writer *w, uint8_t owner_type, uint32_t owner, const char *key, size_t key_len,
                  uint32_t array, int scalar)
{
    int rc = mx_w_ready(w);
    if (rc == MOXI_OK && owner_type == MOXI_OWNER_FILE && !scalar && key != NULL && key_len == 12 && memcmp(key, "derived_from", 12) == 0)
        rc = mx_w_check_hashes(w, "derived_from", array);
    return rc != MOXI_OK ? rc : mx_w_attr(w, owner_type, owner, key, key_len, array, scalar);
}

int moxi_add_tree(moxi_writer *w, const moxi_tree_spec *spec, uint32_t *tree_no)
{
    moxi_tree x;
    int rc;
    if ((rc = mx_w_ready(w)) != MOXI_OK) return rc;
    if (spec == NULL) return mx_w_fail(w, MOXI_E_ARG, "NULL argument");
    memset(&x, 0, sizeof x);
    if ((rc = MX_PUSH(w, trees, n_trees, c_trees)) != MOXI_OK) return rc;
    if ((rc = mx_w_name(w, spec->name, spec->name_len, &x.name)) != MOXI_OK) return rc;
    x.axis = spec->axis;
    x.flags = spec->rooted ? MOXI_TREE_ROOTED : 0;
    x.n_nodes = spec->n_nodes;
    x.parent_array = spec->parent_array;
    x.length_array = spec->length_array;
    x.label_array = spec->label_array;
    x.support_array = spec->support_array;
    if (tree_no != NULL) *tree_no = (uint32_t)w->n_trees;
    w->trees[w->n_trees++] = x;
    return MOXI_OK;
}

int moxi_add_hierarchy(moxi_writer *w, const char *name, size_t name_len, uint32_t axis, const uint32_t *fields,
                       const uint32_t *confidence_fields, uint32_t n_levels, uint32_t *hierarchy_no)
{
    moxi_hierarchy x;
    uint32_t i;
    int rc;
    if ((rc = mx_w_ready(w)) != MOXI_OK) return rc;
    if (fields == NULL || n_levels == 0) return mx_w_fail(w, MOXI_E_ARG, "a hierarchy needs at least one level");
    memset(&x, 0, sizeof x);
    if ((rc = MX_PUSH(w, hiers, n_hiers, c_hiers)) != MOXI_OK) return rc;
    if (w->n_levels + n_levels > MX_MAX_RECORDS) return mx_w_fail(w, MOXI_E_LIMIT, "too many records");
    if (mx_reserve(&w->al, &w->levels, &w->c_levels, w->n_levels, w->n_levels + n_levels, sizeof *w->levels) != MOXI_OK)
        return mx_w_nomem(w);
    if ((rc = mx_w_name(w, name, name_len, &x.name)) != MOXI_OK) return rc;
    x.axis = axis;
    x.first_level = (uint32_t)w->n_levels;
    x.n_levels = n_levels;
    for (i = 0; i < n_levels; i++) {
        w->levels[w->n_levels].field = fields[i];
        w->levels[w->n_levels].confidence_field = confidence_fields != NULL ? confidence_fields[i] : MOXI_NONE;
        w->n_levels++;
    }
    if (hierarchy_no != NULL) *hierarchy_no = (uint32_t)w->n_hiers;
    w->hiers[w->n_hiers++] = x;
    return MOXI_OK;
}

/* ---- matrices ------------------------------------------------------------ */

int moxi_begin_matrix(moxi_writer *w, const moxi_matrix_spec *spec, uint8_t elem_type, uint8_t layout, uint8_t implicit,
                      uint32_t *matrix_no)
{
    moxi_matrix x;
    int rc;
    if ((rc = mx_w_ready(w)) != MOXI_OK) return rc;
    if (spec == NULL) return mx_w_fail(w, MOXI_E_ARG, "NULL argument");
    if (layout != MOXI_LAYOUT_DENSE && layout != MOXI_LAYOUT_SPARSE) return mx_w_fail(w, MOXI_E_ARG, "unknown layout %u", layout);
    if (implicit > MOXI_IMPLICIT_MISSING || (implicit == MOXI_IMPLICIT_MISSING && layout != MOXI_LAYOUT_SPARSE))
        return mx_w_fail(w, MOXI_E_ARG, "only a sparse matrix can leave out its missing cells (D10.1)");
    memset(&x, 0, sizeof x);
    if ((rc = MX_PUSH(w, matrices, n_matrices, c_matrices)) != MOXI_OK) return rc;
    if ((rc = mx_w_name(w, spec->name, spec->name_len, &x.name)) != MOXI_OK) return rc;
    x.row_axis = spec->row_axis;
    x.col_axis = spec->col_axis;
    x.row_map = spec->row_map;
    x.col_map = spec->symmetric && spec->col_map == MOXI_NONE ? spec->row_map : spec->col_map; /* one array serves both sides (D10.1) */
    x.n_rows = spec->n_rows;
    x.n_cols = spec->n_cols;
    x.first_chunk = (uint32_t)w->n_chunks;
    x.elem_type = elem_type;
    x.flags = (uint8_t)((spec->symmetric ? MOXI_MATRIX_SYMMETRIC : 0u) | (layout == MOXI_LAYOUT_SPARSE ? MOXI_MATRIX_SPARSE : 0u) |
                         (implicit == MOXI_IMPLICIT_MISSING ? MOXI_MATRIX_IMPLICIT_MISSING : 0u));
    w->open_matrix = (uint32_t)w->n_matrices;
    w->open_rows = 0;
    if (matrix_no != NULL) *matrix_no = w->open_matrix;
    w->matrices[w->n_matrices++] = x;
    return MOXI_OK;
}

int moxi_add_chunk(moxi_writer *w, uint32_t matrix_no, uint64_t row_count, uint32_t values_array,
                   uint32_t indices_array, uint32_t offsets_array)
{
    moxi_matrix *x;
    moxi_chunk c;
    uint32_t counted;
    int rc;
    if ((rc = mx_w_ready(w)) != MOXI_OK) return rc;
    if (matrix_no == MOXI_NONE || matrix_no != w->open_matrix)
        return mx_w_fail(w, MOXI_E_ARG, "chunks can only be added to the matrix begun last");
    x = &w->matrices[matrix_no];
    counted = mx_is_sparse(x) ? indices_array : values_array;
    if (counted >= w->n_arrays) return mx_w_fail(w, MOXI_E_ARG, "a chunk array does not exist yet");
    if ((rc = MX_PUSH(w, chunks, n_chunks, c_chunks)) != MOXI_OK) return rc;
    memset(&c, 0, sizeof c);
    c.row_start = w->open_rows;
    c.row_count = row_count;
    c.values_array = values_array;
    c.indices_array = indices_array;
    c.offsets_array = offsets_array;
    w->chunks[w->n_chunks++] = c;
    w->open_rows += row_count;
    x->n_chunks++;
    x->n_stored += w->arrays[counted].length;
    return MOXI_OK;
}

/* The cells that the caller handed over. Compressed input is turned into
 * compressed rows with offsets and column numbers of the types below; its values
 * stay where they are. */
typedef struct mx_source {
    const moxi_cells *c;
    uint64_t n_rows, n_cols;
    int sym;
    const uint64_t *off; /* NULL: every cell is there */
    const uint32_t *idx;
    const uint64_t *from; /* where the value of each entry is; NULL: in the same order */
    int gaps;             /* go through the cells without an entry, too */
    void *own[5];         /* to be freed */
    mx_lent *lent;
} mx_source;

/* Some cells of one row, or of one column when `down` is set, that follow each
 * other in the memory of the caller. */
typedef struct mx_cells {
    mx_run r;
    uint64_t n, row, col;
    int down;
    const uint32_t *cols; /* the columns, when they are not consecutive */
} mx_cells;

static uint64_t mx_row_of(const mx_cells *s, uint64_t i) { return s->down ? s->row + i : s->row; }
static uint64_t mx_col_of(const mx_cells *s, uint64_t i) { return s->cols != NULL ? s->cols[i] : s->down ? s->col : s->col + i; }

typedef void (*mx_cells_fn)(void *ctx, const mx_cells *cells);

/* One row of compressed cells, those without an entry among them, for columns below end. */
static void mx_each_with_gaps(const mx_source *s, uint64_t row, uint64_t end, mx_cells *cells, mx_cells_fn fn, void *ctx)
{
    uint64_t e = s->off[row], i, k, col, to[MX_RUN], from[MX_RUN];
    mx_run listed;
    cells->row = row;
    cells->cols = NULL;
    for (col = 0; col < end; col += cells->n) {
        cells->n = end - col < MX_RUN ? end - col : MX_RUN;
        cells->col = col;
        for (k = 0; e < s->off[row + 1] && s->idx[e] < col + cells->n; e++, k++) {
            to[k] = s->idx[e] - col;
            from[k] = s->from != NULL ? s->from[e] : e;
        }
        mx_load(&s->c->values, mx_listed(from, 0), k, &listed);
        cells->r.kind = listed.kind;
        memset(cells->r.v.u, 0, (size_t)cells->n * sizeof cells->r.v.u[0]);
        memset(cells->r.ok, !s->c->unlisted_missing, (size_t)cells->n);
        for (i = 0; i < k; i++) {
            cells->r.v.u[to[i]] = listed.v.u[i];
            cells->r.ok[to[i]] = listed.ok[i];
        }
        fn(ctx, cells);
    }
}

/* Calls fn for the cells of rows r0 .. r1-1, in the order in which they are in
 * memory. With the symmetric flag only for those up to the diagonal. */
static void mx_each_cell(const mx_source *s, uint64_t r0, uint64_t r1, mx_cells *cells, mx_cells_fn fn, void *ctx)
{
    const moxi_values *x = &s->c->values;
    uint64_t i, end, major, n_major;
    cells->down = s->off == NULL && s->c->by_column;
    n_major = cells->down ? s->n_cols : r1;
    for (major = cells->down ? 0 : r0; major < n_major; major++) {
        if (s->gaps) {
            mx_each_with_gaps(s, major, s->sym ? major + 1 : s->n_cols, cells, fn, ctx);
            continue;
        }
        if (s->off != NULL) {
            i = s->off[major];
            end = s->off[major + 1];
            while (s->sym && end > i && s->idx[end - 1] > major) end--;
        } else if (cells->down) {
            i = s->sym && major > r0 ? major : r0;
            end = r1;
        } else {
            i = 0;
            end = s->sym ? major + 1 : s->n_cols;
        }
        for (; i < end; i += cells->n) {
            cells->n = end - i < MX_RUN ? end - i : MX_RUN;
            cells->row = cells->down ? i : major;
            cells->col = cells->down ? major : i;
            cells->cols = s->off != NULL ? s->idx + i : NULL;
            if (s->off != NULL) mx_load(x, s->from != NULL ? mx_listed(s->from, i) : mx_from(i, 1), cells->n, &cells->r);
            else mx_load(x, mx_from(major * (cells->down ? s->n_rows : s->n_cols) + i, 1), cells->n, &cells->r);
            fn(ctx, cells);
        }
    }
}

/* Is element i of a run a zero with all bytes zero (F10.2)? A negative zero is not. */
static int mx_plain_zero(const mx_run *r, uint64_t i) { return mx_zero(r, i) && !(r->kind == MX_REAL && mx_negative_zero(r->v.d[i])); }

/* Is cell i the implicit value of the matrix, so that a sparse one leaves it out (F10.2)? */
static int mx_is_implicit(const mx_run *r, uint64_t i, int implicit_missing) { return implicit_missing ? !r->ok[i] : r->ok[i] && mx_plain_zero(r, i); }

/* The first look at the cells: how many each row has that a sparse matrix stores, for
 * either implicit value, and what type holds them. */
typedef struct mx_survey {
    uint64_t *count[2]; /* by implicit_missing */
    uint64_t n_missing;
    mx_choice choice;
} mx_survey;

static void mx_survey_cells(void *ctx, const mx_cells *s)
{
    mx_survey *v = (mx_survey *)ctx;
    uint64_t i;
    for (i = 0; i < s->n; i++) {
        if (!s->r.ok[i]) v->n_missing++;
        v->count[0][mx_row_of(s, i)] += !mx_is_implicit(&s->r, i, 0);
        v->count[1][mx_row_of(s, i)] += !mx_is_implicit(&s->r, i, 1);
    }
    mx_choose_add(&v->choice, &s->r, s->n);
}

/* The second look: into the arrays of a chunk. */
typedef struct mx_fill {
    uint8_t type;
    int sparse, sym, bad;
    int implicit_missing, any_zero;
    uint64_t row_start, n_cols, base, n_missing; /* base: dense cells before the chunk */
    void *values;
    uint8_t *validity; /* all set to begin with */
    uint64_t *off;     /* off[i + 1] is where row row_start + i goes next, and ends as its end */
    uint32_t *idx;
} mx_fill;

static void mx_fill_cells(void *ctx, const mx_cells *s)
{
    mx_fill *b = (mx_fill *)ctx;
    uint64_t to[MX_RUN], i;
    for (i = 0; i < s->n; i++) {
        uint64_t row = mx_row_of(s, i), col = mx_col_of(s, i), before = 0;
        if (b->sparse) {
            to[i] = MX_SKIP;
            if (mx_is_implicit(&s->r, i, b->implicit_missing)) continue;
            if (s->r.ok[i] && mx_zero(&s->r, i)) b->any_zero = 1;
            to[i] = b->off[row - b->row_start + 1]++;
            b->idx[to[i]] = (uint32_t)col;
        } else {
            if (b->sym) mx_triangle(row, &before);
            else before = row * b->n_cols;
            to[i] = before - b->base + col;
        }
        if (s->r.ok[i]) continue;
        b->validity[to[i] >> 3] &= (uint8_t)~(1u << (to[i] & 7));
        b->n_missing++;
    }
    if (mx_store(&s->r, s->n, b->type, b->values, mx_listed(to, 0), NULL, 0) < s->n) b->bad = 1;
}

/* Writes rows r0 .. r1-1, which store n cells. */
static int mx_w_chunk(moxi_writer *w, const mx_source *src, uint32_t matrix_no, const mx_survey *v, const uint64_t *count, mx_fill *b, mx_cells *cells, uint64_t r0,
                      uint64_t r1, uint64_t n)
{
    const moxi_values *x = &src->c->values;
    const unsigned es = mx_elem_size(b->type);
    moxi_array_spec s;
    uint64_t size, r;
    uint32_t va = MOXI_NONE, ia = MOXI_NONE, oa = MOXI_NONE;
    int rc = MOXI_OK;
    memset(&s, 0, sizeof s);
    s.child_array = MOXI_NONE;
    s.type = b->type;
    s.length = n;
    if (!b->sparse && !b->sym && src->off == NULL && !src->c->by_column && x->type == b->type && es > 0 && v->n_missing == 0) {
        /* the cells are in memory as they are in the file */
        s.data = n > 0 ? (const uint8_t *)x->data + r0 * src->n_cols * es : NULL;
        if ((rc = mx_w_add(w, &s, src->lent, &va)) != MOXI_OK) return rc;
        return moxi_add_chunk(w, matrix_no, r1 - r0, va, ia, oa);
    }
    b->row_start = r0;
    b->n_missing = 0;
    b->any_zero = 0;
    if (b->sym) mx_triangle(r0, &b->base);
    else b->base = r0 * src->n_cols;
    b->values = mx_data_size(b->type, n, &size) ? mx_calloc(&w->al, size, 1) : NULL;
    b->validity = (uint8_t *)mx_alloc(&w->al, mx_bitmap_bytes(n));
    b->idx = b->sparse ? (uint32_t *)mx_calloc(&w->al, n, sizeof *b->idx) : NULL;
    b->off = b->sparse ? (uint64_t *)mx_calloc(&w->al, r1 - r0 + 1, sizeof *b->off) : NULL;
    if (b->values == NULL || b->validity == NULL || (b->sparse && (b->idx == NULL || b->off == NULL))) rc = mx_w_nomem(w);
    if (rc == MOXI_OK) {
        if (n > 0) memset(b->validity, 0xFF, (size_t)mx_bitmap_bytes(n));
        for (r = r0 + 1; r < r1 && b->sparse; r++) b->off[r - r0 + 1] = b->off[r - r0] + count[r - 1];
        mx_each_cell(src, r0, r1, cells, mx_fill_cells, b);
        s.data = b->values;
        s.validity = b->n_missing > 0 && !b->sparse ? b->validity : NULL; /* in a sparse one, what is missing is a zero (F10.2) */
        /* when every entry of a sparse bool matrix is true, its values say nothing (F10.3) */
        if (!b->sparse || b->type != MOXI_BOOL || b->n_missing > 0 || b->any_zero || src->c->keep_true) rc = moxi_add_array(w, &s, &va);
    }
    if (rc == MOXI_OK && b->sparse) {
        s.type = MOXI_UINT32;
        s.validity = NULL;
        s.data = b->idx;
        rc = moxi_add_array(w, &s, &ia);
        s.type = MOXI_UINT64;
        s.length = r1 - r0 + 1;
        s.data = b->off;
        if (rc == MOXI_OK) rc = moxi_add_array(w, &s, &oa);
    }
    if (rc == MOXI_OK) rc = moxi_add_chunk(w, matrix_no, r1 - r0, va, ia, oa);
    mx_free(&w->al, b->values);
    mx_free(&w->al, b->validity);
    mx_free(&w->al, b->idx);
    mx_free(&w->al, b->off);
    return rc;
}

/* Copies offsets or indices of any integer type. */
static int mx_w_indices(moxi_writer *w, const void *data, uint8_t type, uint64_t n, uint8_t to, void **out)
{
    moxi_values x;
    uint64_t ignored = 0;
    *out = NULL;
    if (!mx_is_integer(type) || (data == NULL && n > 0)) return mx_w_fail(w, MOXI_E_ARG, "offsets or indices are NULL or not integers");
    *out = mx_calloc(&w->al, n, mx_elem_size(to));
    if (*out == NULL) return mx_w_nomem(w);
    memset(&x, 0, sizeof x);
    x.data = data;
    x.type = type;
    if (mx_copy(&x, mx_from(0, 1), n, to, *out, mx_from(0, 1), NULL, NULL, 0, &ignored) == MOXI_OK) return MOXI_OK;
    return mx_w_fail(w, MOXI_E_ARG, "an offset or a row or column number is negative or too large");
}

/* Checks compressed input and turns it into compressed rows. */
static int mx_w_compressed(moxi_writer *w, mx_source *s)
{
    const moxi_cells *c = s->c;
    const char *major_name = c->by_column ? "column" : "row", *minor_name = c->by_column ? "row" : "column";
    uint64_t n_major = c->by_column ? s->n_cols : s->n_rows, n_minor = c->by_column ? s->n_rows : s->n_cols, i, j;
    const uint64_t *off;
    const uint32_t *idx;
    int rc = mx_w_indices(w, c->offsets, c->offsets_type, n_major + 1, MOXI_UINT64, &s->own[0]);
    if (rc != MOXI_OK) return rc;
    s->off = off = (const uint64_t *)s->own[0];
    if (off[0] != 0 || off[n_major] != c->n_entries) return mx_w_fail(w, MOXI_E_ARG, "the offsets do not run from zero to the number of entries");
    for (i = 0; i < n_major; i++)
        if (off[i + 1] < off[i]) return mx_w_fail(w, MOXI_E_ARG, "offsets decrease at %s %" PRIu64, major_name, MX_U(i));
    if (c->n_entries > 0 && (c->indices == NULL || c->values.data == NULL)) return mx_w_fail(w, MOXI_E_ARG, "indices or values is NULL");
    if ((rc = mx_w_indices(w, c->indices, c->n_entries > 0 ? c->indices_type : (uint8_t)MOXI_UINT32, c->n_entries, MOXI_UINT32, &s->own[1])) != MOXI_OK) return rc;
    s->idx = idx = (const uint32_t *)s->own[1];
    for (i = 0; i < n_major; i++)
        for (j = off[i]; j < off[i + 1]; j++)
            if (idx[j] >= n_minor || (j > off[i] && idx[j] <= idx[j - 1]))
                return mx_w_fail(w, MOXI_E_ARG, "%s numbers are out of range or out of order in %s %" PRIu64, minor_name, major_name, MX_U(i));
    if (!c->by_column) return MOXI_OK;
    {
        uint64_t *off2, *from2;
        uint32_t *idx2;
        rc = mx_transpose(&w->al, n_major, n_minor, off, idx, &off2, &idx2, &from2);
        s->own[2] = off2;
        s->own[3] = idx2;
        s->own[4] = from2;
        s->off = off2;
        s->idx = idx2;
        s->from = from2;
    }
    mx_free(&w->al, s->own[0]);
    mx_free(&w->al, s->own[1]);
    s->own[0] = s->own[1] = NULL;
    return rc == MOXI_OK ? rc : mx_w_nomem(w);
}

/* The size that spec D16.4 compares, of a sparse matrix with n entries; or UINT64_MAX. */
static uint64_t mx_sparse_size(uint64_t n, uint64_t es, uint64_t n_rows)
{
    uint64_t size, t;
    return mx_mul(n, es + 4, &size) && mx_mul(n_rows + 1, 8, &t) && mx_add(size, t, &size) ? size : UINT64_MAX;
}

static int mx_w_matrix(moxi_writer *w, const moxi_matrix_spec *spec, mx_source *src, mx_survey *v, mx_cells *cells, uint32_t *matrix_no)
{
    const moxi_cells *c = src->c;
    mx_fill b;
    uint64_t r, r1, n, n_sparse[2] = {0, 0}, n_dense;
    const uint64_t *count;
    uint32_t k = 0, mno;
    int rc;
    memset(&b, 0, sizeof b);
    mx_each_cell(src, 0, src->n_rows, cells, mx_survey_cells, v);
    b.type = mx_choose_end(&v->choice);
    if (b.type == 0) return mx_w_no_type(w, MOXI_E_RANGE, &v->choice);
    b.sym = src->sym;
    b.n_cols = src->n_cols;
    for (r = 0; r < src->n_rows; r++) {
        if (src->off != NULL) { /* the cells that are not listed count where they are not the implicit value */
            uint64_t end = src->off[r + 1];
            while (src->sym && end > src->off[r] && src->idx[end - 1] > r) end--;
            v->count[c->unlisted_missing ? 0 : 1][r] += (src->sym ? r + 1 : src->n_cols) - (end - src->off[r]);
        }
        n_sparse[0] += v->count[0][r];
        n_sparse[1] += v->count[1][r];
    }
    /* spec D16.4: the smallest encoding, of those that are not ruled out */
    b.implicit_missing = c->implicit != 0 ? c->implicit == MOXI_IMPLICIT_MISSING : n_sparse[1] < n_sparse[0];
    if (c->layout != 0) {
        b.sparse = c->layout == MOXI_LAYOUT_SPARSE;
    } else {
        const uint64_t es = b.type == MOXI_BOOL ? 1 : mx_elem_size(b.type);
        if (!(src->sym ? mx_triangle(src->n_rows, &n_dense) : mx_mul(src->n_rows, src->n_cols, &n_dense)) || !mx_mul(n_dense, es, &n_dense)) b.sparse = 1;
        else b.sparse = mx_sparse_size(n_sparse[b.implicit_missing], es, src->n_rows) < n_dense;
    }
    b.implicit_missing = b.implicit_missing && b.sparse;
    count = v->count[b.implicit_missing];
    src->gaps = src->off != NULL && (b.sparse ? (c->unlisted_missing != 0) != b.implicit_missing : c->unlisted_missing != 0);
    rc = moxi_begin_matrix(w, spec, b.type, b.sparse ? MOXI_LAYOUT_SPARSE : MOXI_LAYOUT_DENSE,
                           (uint8_t)(b.implicit_missing ? MOXI_IMPLICIT_MISSING : 0), &mno);
    for (r = 0; r < src->n_rows && rc == MOXI_OK; r = r1, k++) {
        for (n = 0, r1 = r; r1 < src->n_rows; r1++) {
            uint64_t more = b.sparse ? count[r1] : src->sym ? r1 + 1 : src->n_cols;
            if (c->chunk_rows != NULL ? r1 - r == c->chunk_rows[k] : r1 > r && n + more > w->chunk_entries) break;
            n += more;
        }
        rc = mx_w_chunk(w, src, mno, v, count, &b, cells, r, r1, n);
    }
    if (rc == MOXI_OK && b.bad) rc = mx_w_fail(w, MOXI_E_ARG, "the cells changed while they were written");
    if (rc == MOXI_OK && matrix_no != NULL) *matrix_no = mno;
    return rc;
}

int moxi_write_matrix(moxi_writer *w, const moxi_matrix_spec *spec, const moxi_cells *c, uint32_t *matrix_no)
{
    mx_source src;
    mx_survey v;
    mx_cells *cells;
    uint64_t n, total = 0;
    uint32_t k;
    int rc;
    if ((rc = mx_w_ready(w)) != MOXI_OK) return rc;
    if (spec == NULL || c == NULL) return mx_w_fail(w, MOXI_E_ARG, "NULL argument");
    if (c->layout > MOXI_LAYOUT_SPARSE) return mx_w_fail(w, MOXI_E_ARG, "unknown layout %u", c->layout);
    if (c->implicit > MOXI_IMPLICIT_MISSING || (c->implicit == MOXI_IMPLICIT_MISSING && c->layout == MOXI_LAYOUT_DENSE))
        return mx_w_fail(w, MOXI_E_ARG, "only a sparse matrix can leave out its missing cells (D10.1)");
    if (spec->n_rows > MX_MAX_ENTRIES || spec->n_cols > MX_MAX_ENTRIES) return mx_w_fail(w, MOXI_E_ARG, "a matrix has at most 2^32 - 2 rows and columns");
    if (spec->symmetric && spec->n_rows != spec->n_cols) return mx_w_fail(w, MOXI_E_ARG, "a symmetric matrix must be square");
    for (k = 0; k < c->n_chunks && c->chunk_rows != NULL; k++)
        if (c->chunk_rows[k] == 0 || !mx_add(total, c->chunk_rows[k], &total)) return mx_w_fail(w, MOXI_E_ARG, "a chunk without rows");
    if (c->chunk_rows != NULL && total != spec->n_rows) return mx_w_fail(w, MOXI_E_ARG, "the chunks do not add up to the rows of the matrix");
    memset(&src, 0, sizeof src);
    memset(&v, 0, sizeof v);
    if ((rc = mx_lend(w, c->values.release, c->values.release_ctx, &src.lent)) != MOXI_OK) return rc;
    src.c = c;
    src.n_rows = spec->n_rows;
    src.n_cols = spec->n_cols;
    src.sym = spec->symmetric != 0;
    if (!mx_choose_start(&v.choice, &c->values)) return mx_lend_end(w, src.lent, mx_w_no_type(w, MOXI_E_ARG, &v.choice));
    if (c->offsets != NULL || c->indices != NULL) rc = mx_w_compressed(w, &src);
    else if (!mx_mul(src.n_rows, src.n_cols, &n) || (c->values.data == NULL && n > 0)) rc = mx_w_fail(w, MOXI_E_ARG, "the values are NULL or the matrix is too large");
    for (k = 0; k < 2; k++) v.count[k] = (uint64_t *)mx_calloc(&w->al, src.n_rows, sizeof *v.count[k]);
    cells = (mx_cells *)mx_calloc(&w->al, 1, sizeof *cells);
    if (rc == MOXI_OK && (v.count[0] == NULL || v.count[1] == NULL || cells == NULL)) rc = mx_w_nomem(w);
    if (rc == MOXI_OK) rc = mx_w_matrix(w, spec, &src, &v, cells, matrix_no);
    for (k = 0; k < 2; k++) mx_free(&w->al, v.count[k]);
    mx_free(&w->al, cells);
    for (k = 0; k < 5; k++) mx_free(&w->al, src.own[k]);
    return mx_lend_end(w, src.lent, rc);
}

/* ---- identity ------------------------------------------------------------ */

static int mx_w_has_file_attr(const moxi_writer *w, const char *key)
{
    uint64_t i;
    size_t len = strlen(key);
    for (i = 0; i < w->n_attrs; i++)
        if (w->attrs[i].owner_type == MOXI_OWNER_FILE && mx_str_eq(w->attrs[i].key, key, len)) return 1;
    return 0;
}

int moxi_set_file_written(moxi_writer *w, int64_t microseconds)
{
    moxi_array_spec s;
    uint32_t a;
    int rc;
    if ((rc = mx_w_ready(w)) != MOXI_OK) return rc;
    if (mx_w_has_file_attr(w, "file_written")) return mx_w_fail(w, MOXI_E_ARG, "the file already has a `file_written` time");
    memset(&s, 0, sizeof s);
    s.type = MOXI_INT64;
    s.logical = MOXI_L_DATETIME;
    s.child_array = MOXI_NONE;
    s.length = 1;
    s.data = &microseconds;
    if ((rc = moxi_add_array(w, &s, &a)) != MOXI_OK) return rc;
    return moxi_add_attr(w, MOXI_OWNER_FILE, 0, "file_written", 12, a, 1);
}

int moxi_set_file_writer(moxi_writer *w, const char *program)
{
    uint32_t a;
    int rc;
    if ((rc = mx_w_ready(w)) != MOXI_OK) return rc;
    if (program == NULL || program[0] == '\0') return mx_w_fail(w, MOXI_E_ARG, "the name of the writing program is empty");
    if (mx_w_has_file_attr(w, "file_writer")) return mx_w_fail(w, MOXI_E_ARG, "the file already has a `file_writer`");
    if ((rc = moxi_add_strings(w, &program, NULL, 1, &a)) != MOXI_OK) return rc;
    return moxi_add_attr(w, MOXI_OWNER_FILE, 0, "file_writer", 11, a, 1);
}

int moxi_derive_from(moxi_writer *w, moxi_file *const *parents, uint32_t n_parents)
{
    char (*text)[65];
    const char **ids;
    uint32_t i, out;
    int rc;
    if ((rc = mx_w_ready(w)) != MOXI_OK) return rc;
    if (parents == NULL || n_parents == 0) return mx_w_fail(w, MOXI_E_ARG, "no parent file given");
    if (mx_w_has_file_attr(w, "derived_from")) return mx_w_fail(w, MOXI_E_ARG, "`derived_from` is already set");
    text = (char (*)[65])mx_calloc(&w->al, n_parents, sizeof *text);
    ids = (const char **)mx_calloc(&w->al, n_parents, sizeof *ids);
    if (text == NULL || ids == NULL) rc = mx_w_nomem(w);
    for (i = 0; i < n_parents && rc == MOXI_OK; i++) {
        if (parents[i] == NULL || parents[i]->held != NULL) {
            rc = mx_w_fail(w, MOXI_E_ARG, parents[i] == NULL ? "parent %u is NULL" : "parent %u is a dataset in memory, which has no hash", i);
            break;
        }
        moxi_sha256_text(parents[i]->info.sha256, text[i]);
        ids[i] = text[i];
    }
    if (rc == MOXI_OK) rc = moxi_add_strings(w, ids, NULL, n_parents, &out);
    if (rc == MOXI_OK) rc = moxi_add_attr(w, MOXI_OWNER_FILE, 0, "derived_from", 12, out, 0);
    mx_free(&w->al, text);
    mx_free(&w->al, (void *)ids);
    return rc;
}

/* Gives the file its `file_written` and `file_writer` where the caller set
 * none (spec D15.1). */
static int mx_w_identity(moxi_writer *w)
{
    int rc = MOXI_OK;
    if (mx_w_has_file_attr(w, "sha256"))
        return mx_w_fail(w, MOXI_E_ARG, "`sha256` is not an attribute; the hash is computed from the file (D4.1)");
    if (w->n_parents > 0 && !mx_w_has_file_attr(w, "derived_from")) {
        const char **ids = (const char **)mx_calloc(&w->al, w->n_parents, sizeof *ids);
        uint32_t no;
        uint64_t i;
        if (ids == NULL) return mx_w_nomem(w);
        for (i = 0; i < w->n_parents; i++) ids[i] = w->parents[i];
        rc = moxi_add_strings(w, ids, NULL, w->n_parents, &no);
        mx_free(&w->al, (void *)ids);
        if (rc == MOXI_OK) rc = moxi_add_attr(w, MOXI_OWNER_FILE, 0, "derived_from", 12, no, 0);
        if (rc != MOXI_OK) return rc;
    }
    if (w->memory) return MOXI_OK; /* the rest is about a file */
    if (!mx_w_has_file_attr(w, "file_written")) {
        time_t now = time(NULL);
        rc = moxi_set_file_written(w, now == (time_t)-1 ? 0 : (int64_t)now * 1000000);
    }
    if (rc == MOXI_OK && !mx_w_has_file_attr(w, "file_writer")) rc = moxi_set_file_writer(w, "moxi-c " MOXI_LIBRARY_VERSION);
    return rc;
}

/* ---- finishing ----------------------------------------------------------- */

typedef struct mx_field_order {
    uint8_t owner_type;
    uint32_t owner, index;
} mx_field_order;

static int mx_field_order_cmp(const void *pa, const void *pb)
{
    const mx_field_order *a = (const mx_field_order *)pa, *b = (const mx_field_order *)pb;
    if (a->owner_type != b->owner_type) return a->owner_type < b->owner_type ? -1 : 1;
    if (a->owner != b->owner) return a->owner < b->owner ? -1 : 1;
    return a->index < b->index ? -1 : (a->index > b->index ? 1 : 0);
}

static int mx_attr_cmp(const void *pa, const void *pb)
{
    const moxi_attr *a = (const moxi_attr *)pa, *b = (const moxi_attr *)pb;
    if (a->owner_type != b->owner_type) return a->owner_type < b->owner_type ? -1 : 1;
    if (a->owner != b->owner) return a->owner < b->owner ? -1 : 1;
    return mx_str_cmp(a->key.ptr, a->key.len, b->key.ptr, b->key.len);
}

/* Puts FIELD and ATTR into the order the specification requires and renumbers
 * every reference to a field. */
static int mx_w_sort(moxi_writer *w)
{
    mx_field_order *order;
    moxi_field *sorted;
    uint32_t *renum;
    uint64_t i, n = w->n_fields;
    order = (mx_field_order *)mx_calloc(&w->al, n, sizeof *order);
    sorted = (moxi_field *)mx_calloc(&w->al, n, sizeof *sorted);
    renum = (uint32_t *)mx_calloc(&w->al, n, sizeof *renum);
    if (order == NULL || sorted == NULL || renum == NULL) {
        mx_free(&w->al, order);
        mx_free(&w->al, sorted);
        mx_free(&w->al, renum);
        return mx_w_nomem(w);
    }
    for (i = 0; i < n; i++) {
        order[i].owner_type = w->fields[i].owner_type;
        order[i].owner = w->fields[i].owner;
        order[i].index = (uint32_t)i;
    }
    mx_sort(order, (size_t)n, sizeof *order, mx_field_order_cmp);
    for (i = 0; i < n; i++) {
        sorted[i] = w->fields[order[i].index];
        renum[order[i].index] = (uint32_t)i;
    }
    if (n > 0) memcpy(w->fields, sorted, (size_t)(n * sizeof *sorted));
    for (i = 0; i < w->n_levels; i++) {
        moxi_level *lv = &w->levels[i];
        if (lv->field < n) lv->field = renum[lv->field];
        if (lv->confidence_field != MOXI_NONE && lv->confidence_field < n) lv->confidence_field = renum[lv->confidence_field];
    }
    for (i = 0; i < w->n_attrs; i++)
        if (w->attrs[i].owner_type == MOXI_OWNER_FIELD && w->attrs[i].owner < n)
            w->attrs[i].owner = renum[w->attrs[i].owner];
    mx_sort(w->attrs, (size_t)w->n_attrs, sizeof *w->attrs, mx_attr_cmp);
    mx_free(&w->al, order);
    mx_free(&w->al, sorted);
    mx_free(&w->al, renum);
    return MOXI_OK;
}

/* Appends a name and a zero byte to NAMES (spec F6.3); with a NULL buffer, only
 * counts. */
static uint64_t mx_put_name(uint8_t *names, uint64_t at, moxi_str s)
{
    if (names != NULL) {
        if (s.len > 0) memcpy(names + at, s.ptr, s.len);
        names[at + s.len] = 0;
    }
    return at + s.len + 1;
}

static uint64_t mx_put_names(const moxi_writer *w, uint8_t *names)
{
    uint64_t at = 0, i;
    for (i = 0; i < w->n_axes; i++) at = mx_put_name(names, at, w->axes[i].name);
    for (i = 0; i < w->n_fields; i++) at = mx_put_name(names, at, w->fields[i].name);
    for (i = 0; i < w->n_matrices; i++) at = mx_put_name(names, at, w->matrices[i].name);
    for (i = 0; i < w->n_trees; i++) at = mx_put_name(names, at, w->trees[i].name);
    for (i = 0; i < w->n_hiers; i++) at = mx_put_name(names, at, w->hiers[i].name);
    for (i = 0; i < w->n_attrs; i++) at = mx_put_name(names, at, w->attrs[i].key);
    return at;
}

static void mx_put_block(uint8_t *p, const moxi_block_info *b)
{
    mx_wr64(p, b->offset);
    mx_wr64(p + 8, b->stored_size);
    mx_wr64(p + 16, b->decoded_size);
    mx_wr32(p + 24, b->crc32);
    p[28] = b->codec;
    p[29] = b->filter;
    p[30] = b->item_size;
    p[31] = 0;
}

static int mx_w_directory(moxi_writer *w, uint8_t **out, uint64_t *out_size)
{
    uint64_t counts[MX_N_TABLES + 1], offsets[MX_N_TABLES + 1], pos, i;
    uint8_t *d;
    uint32_t t;

    counts[MX_T_NAMES] = mx_put_names(w, NULL);
    if (counts[MX_T_NAMES] > 0xFFFFFFFFu) return mx_w_fail(w, MOXI_E_LIMIT, "names and keys exceed 4 GiB");
    counts[MX_T_BLOCK] = w->n_blocks;
    counts[MX_T_ARRAY] = w->n_arrays;
    counts[MX_T_AXIS] = w->n_axes;
    counts[MX_T_FIELD] = w->n_fields;
    counts[MX_T_MATRIX] = w->n_matrices;
    counts[MX_T_CHUNK] = w->n_chunks;
    counts[MX_T_TREE] = w->n_trees;
    counts[MX_T_HIERARCHY] = w->n_hiers;
    counts[MX_T_LEVEL] = w->n_levels;
    counts[MX_T_ATTR] = w->n_attrs;
    pos = 8 + 24 * (uint64_t)MX_N_TABLES;
    for (t = 1; t <= MX_N_TABLES; t++) {
        pos += (8 - pos % 8) % 8;
        offsets[t] = pos;
        pos += counts[t] * MX_REC_SIZE[t];
    }
    d = (uint8_t *)mx_calloc(&w->al, pos, 1);
    if (d == NULL) return mx_w_nomem(w);
    mx_wr32(d, MX_N_TABLES);
    for (t = 1; t <= MX_N_TABLES; t++) {
        uint8_t *p = d + 8 + (uint64_t)(t - 1) * 24;
        mx_wr16(p, (uint16_t)t);
        mx_wr16(p + 2, 1);
        mx_wr32(p + 4, MX_REC_SIZE[t]);
        mx_wr64(p + 8, counts[t]);
        mx_wr64(p + 16, offsets[t]);
    }

#define MX_REC(T, i) (d + offsets[T] + (i) * MX_REC_SIZE[T])
    mx_put_names(w, d + offsets[MX_T_NAMES]);
    for (i = 0; i < w->n_blocks; i++) mx_put_block(MX_REC(MX_T_BLOCK, i), &w->blocks[i]);
    for (i = 0; i < w->n_arrays; i++) {
        uint8_t *p = MX_REC(MX_T_ARRAY, i);
        const moxi_array_info *a = &w->arrays[i];
        p[0] = a->type;
        p[1] = a->logical;
        mx_wr16(p + 2, a->flags);
        mx_wr32(p + 4, a->validity_block);
        mx_wr32(p + 8, a->data_block);
        mx_wr32(p + 12, a->extra_block);
        mx_wr32(p + 16, a->child_array);
        mx_wr32(p + 20, a->logical_param);
        mx_wr64(p + 24, a->length);
        mx_wr64(p + 32, a->null_count);
    }
    for (i = 0; i < w->n_axes; i++) {
        uint8_t *p = MX_REC(MX_T_AXIS, i);
        const moxi_axis *x = &w->axes[i];
        p[0] = x->is_feature ? MOXI_AXIS_FEATURE : 0;
        mx_wr32(p + 4, x->ids_array);
        mx_wr64(p + 8, x->length);
    }
    for (i = 0; i < w->n_fields; i++) {
        uint8_t *p = MX_REC(MX_T_FIELD, i);
        const moxi_field *x = &w->fields[i];
        p[0] = x->owner_type;
        mx_wr32(p + 4, x->owner);
        mx_wr32(p + 8, x->array);
        mx_wr32(p + 12, x->reason_array);
    }
    for (i = 0; i < w->n_matrices; i++) {
        uint8_t *p = MX_REC(MX_T_MATRIX, i);
        const moxi_matrix *x = &w->matrices[i];
        mx_wr32(p, x->row_axis);
        mx_wr32(p + 4, x->col_axis);
        mx_wr32(p + 8, x->row_map);
        mx_wr32(p + 12, x->col_map);
        mx_wr64(p + 16, x->n_rows);
        mx_wr64(p + 24, x->n_cols);
        mx_wr64(p + 32, x->n_stored);
        mx_wr32(p + 40, x->first_chunk);
        mx_wr32(p + 44, x->n_chunks);
        p[48] = x->elem_type;
        p[49] = x->flags;
    }
    for (i = 0; i < w->n_chunks; i++) {
        uint8_t *p = MX_REC(MX_T_CHUNK, i);
        const moxi_chunk *x = &w->chunks[i];
        mx_wr64(p, x->row_start);
        mx_wr64(p + 8, x->row_count);
        mx_wr32(p + 16, x->values_array);
        mx_wr32(p + 20, x->indices_array);
        mx_wr32(p + 24, x->offsets_array);
    }
    for (i = 0; i < w->n_trees; i++) {
        uint8_t *p = MX_REC(MX_T_TREE, i);
        const moxi_tree *x = &w->trees[i];
        mx_wr32(p, x->axis);
        mx_wr32(p + 4, x->flags);
        mx_wr64(p + 8, x->n_nodes);
        mx_wr32(p + 16, x->parent_array);
        mx_wr32(p + 20, x->length_array);
        mx_wr32(p + 24, x->label_array);
        mx_wr32(p + 28, x->support_array);
    }
    for (i = 0; i < w->n_hiers; i++) {
        uint8_t *p = MX_REC(MX_T_HIERARCHY, i);
        const moxi_hierarchy *x = &w->hiers[i];
        mx_wr32(p, x->axis);
        mx_wr32(p + 4, x->first_level);
        mx_wr32(p + 8, x->n_levels);
    }
    for (i = 0; i < w->n_levels; i++) {
        uint8_t *p = MX_REC(MX_T_LEVEL, i);
        mx_wr32(p, w->levels[i].field);
        mx_wr32(p + 4, w->levels[i].confidence_field);
    }
    for (i = 0; i < w->n_attrs; i++) {
        uint8_t *p = MX_REC(MX_T_ATTR, i);
        const moxi_attr *x = &w->attrs[i];
        p[0] = x->owner_type;
        p[1] = x->flags;
        mx_wr32(p + 4, x->owner);
        mx_wr32(p + 8, x->array);
    }
#undef MX_REC
    *out = d;
    *out_size = pos;
    return MOXI_OK;
}

/* The text of an attribute of what is being written, for mx_texts. */
typedef struct mx_writer_texts {
    moxi_writer *w;
    mx_call *call;
} mx_writer_texts;

static int mx_w_text(void *ctx, uint32_t array_no, moxi_str *out, mx_err *e)
{
    const mx_writer_texts *t = (const mx_writer_texts *)ctx;
    const moxi_writer *w = t->w;
    uint64_t i;
    if (w->memory) {
        const mx_held *h = w->held[array_no];
        moxi_str s;
        if (h->file != NULL) {
            mx_file_texts ft;
            ft.f = h->file;
            ft.call = t->call;
            return mx_file_text(&ft, h->number, out, e);
        }
        if (((const uint64_t *)h->data)[1] > 0xFFFFFFFFu) return mx_fail(e, MOXI_E_RANGE, "array %u: a name is longer than 4 GiB", array_no);
        s.ptr = (const char *)h->extra;
        s.len = (uint32_t)((const uint64_t *)h->data)[1];
        return mx_copy_str(&w->al, s, out, e);
    }
    for (i = w->n_texts; i > 0; i--)
        if (w->texts[i - 1].array == array_no) return mx_copy_str(&w->al, w->texts[i - 1].text, out, e);
    return mx_fail(e, MOXI_E_RANGE, "array %u: a name is longer than 4 GiB", array_no);
}

/* The matrix that `default` names is there (D15.2). */
static int mx_w_check_names(moxi_writer *w, const mx_model *m, mx_err *e)
{
    mx_call call;
    mx_writer_texts wt;
    mx_texts t;
    uint32_t ignored;
    int rc;
    memset(&call, 0, sizeof call);
    call.al = &w->al;
    wt.w = w;
    wt.call = &call;
    t.read = mx_w_text;
    t.ctx = &wt;
    t.al = &w->al;
    rc = mx_named_matrix(m, &t, &ignored, e);
#ifndef MOXI_NO_ZSTD
    if (call.dctx != NULL) ZSTD_freeDCtx((ZSTD_DCtx *)call.dctx);
#endif
    return rc;
}

/* Puts the records in order and checks them all. */
static int mx_w_complete(moxi_writer *w, mx_model *m)
{
    mx_err ce;
    int rc;
    if ((rc = mx_w_identity(w)) != MOXI_OK) return rc;
    if ((rc = mx_w_sort(w)) != MOXI_OK) return rc;
    if (!w->memory && (rc = mx_w_pad(w)) != MOXI_OK) return rc;
    memset(m, 0, sizeof *m);
    m->memory = w->memory;
    m->data_end = w->pos;
    m->n_blocks = (uint32_t)w->n_blocks;
    m->n_arrays = (uint32_t)w->n_arrays;
    m->n_axes = (uint32_t)w->n_axes;
    m->n_fields = (uint32_t)w->n_fields;
    m->n_matrices = (uint32_t)w->n_matrices;
    m->n_chunks = (uint32_t)w->n_chunks;
    m->n_trees = (uint32_t)w->n_trees;
    m->n_hiers = (uint32_t)w->n_hiers;
    m->n_levels = (uint32_t)w->n_levels;
    m->n_attrs = (uint32_t)w->n_attrs;
    m->blocks = w->blocks;
    m->arrays = w->arrays;
    m->axes = w->axes;
    m->fields = w->fields;
    m->matrices = w->matrices;
    m->chunks = w->chunks;
    m->trees = w->trees;
    m->hiers = w->hiers;
    m->levels = w->levels;
    m->attrs = w->attrs;
    rc = mx_check_model(m, &w->al, &ce);
    if (rc == MOXI_OK) rc = mx_w_check_names(w, m, &ce);
    if (rc != MOXI_OK) return mx_w_fail(w, rc == MOXI_E_NOMEM || rc == MOXI_E_IO ? rc : MOXI_E_ARG, "%.*s", mx_cut(ce.msg, 250), ce.msg);
    return MOXI_OK;
}

static int mx_w_finish(moxi_writer *w)
{
    mx_model m;
    moxi_block_info dirb;
    uint8_t *dir = NULL, tail[MX_TRAILER_SIZE];
    uint64_t dir_size = 0;
    int rc = mx_w_complete(w, &m);
    if (rc != MOXI_OK) return rc;
    if ((rc = mx_w_directory(w, &dir, &dir_size)) != MOXI_OK) return rc;
    rc = mx_w_emit(w, dir, dir_size, 1, 0, &dirb);
    mx_free(&w->al, dir);
    if (rc == MOXI_OK) rc = mx_w_pad(w);
    if (rc != MOXI_OK) return rc;
    memset(tail, 0, sizeof tail);
    mx_put_block(tail, &dirb);
    mx_wr64(tail + 32, w->pos + MX_TRAILER_SIZE);
    memcpy(tail + MX_TRAILER_MAGIC, MX_END_MAGIC, sizeof MX_END_MAGIC);
    /* The hash covers everything before it (F4.1). */
    mx_sha256_update(&w->sha, tail, MX_TRAILER_HASH);
    mx_sha256_final(&w->sha, w->sha256);
    memcpy(tail + MX_TRAILER_HASH, w->sha256, 32);
    if (w->sink.write(w->sink.ctx, tail, sizeof tail) != 0) return mx_w_fail(w, MOXI_E_IO, "cannot write the trailer");
    w->pos += sizeof tail;
#ifndef MOXI_NO_STDIO
    if (w->fp != NULL && (rc = mx_w_place(w)) != MOXI_OK) return rc;
#endif
    w->finished = 1;
    w->err.msg[0] = '\0';
    return MOXI_OK;
}

int moxi_writer_finish(moxi_writer *w)
{
    int rc = mx_w_ready(w);
    if (rc != MOXI_OK) return rc;
    if (w->memory) return mx_w_fail(w, MOXI_E_ARG, "this writer makes a dataset in memory; use moxi_writer_finish_dataset");
    rc = mx_w_finish(w);
    if (rc != MOXI_OK && w->failed == MOXI_OK) w->failed = rc;
    return rc;
}

/* ---- datasets in memory ---------------------------------------------------- */

/* The writer's tables become those of the dataset. */
static int mx_w_finish_dataset(moxi_writer *w, moxi_file **out)
{
    mx_model m;
    moxi_file *f;
    int rc = mx_w_complete(w, &m);
    if (rc != MOXI_OK) return rc;
    f = (moxi_file *)mx_calloc(&w->al, 1, sizeof *f);
    if (f != NULL && w->held == NULL) w->held = (mx_held **)mx_calloc(&w->al, 1, sizeof *w->held); /* it is what makes a dataset */
    if (f == NULL || w->held == NULL) {
        mx_free(&w->al, f);
        return mx_w_nomem(w);
    }
    f->al = w->al;
    f->users = 1;
#ifndef MOXI_NO_STDIO
    f->fd = MX_NO_HANDLE;
#endif
    f->max_block = w->max_block;
    f->max_total = UINT64_MAX;
    f->m = m;
    f->held = w->held;
    f->names = w->names;
    f->n_names = w->n_names;
    f->info.major = MOXI_FORMAT_MAJOR;
    f->info.minor = MOXI_FORMAT_MINOR;
    mx_count_records(f);
    if (w->validate) {
        mx_call call;
        mx_begin(&call, f);
        rc = mx_end(f, &call, mx_validate(f, &call));
        if (rc != MOXI_OK) {
            mx_w_fail(w, rc == MOXI_E_NOMEM || rc == MOXI_E_IO ? rc : MOXI_E_ARG, "the content does not make a valid dataset: %.*s", mx_cut(f->err.msg, 200), f->err.msg);
            w->broken = 1;
#ifndef MOXI_NO_ZSTD
            if (f->dctx != NULL) ZSTD_freeDCtx((ZSTD_DCtx *)f->dctx);
#endif
            mx_free(&w->al, f); /* the rest is still the writer's */
            return w->err.code;
        }
    }
    w->blocks = NULL;
    w->arrays = NULL;
    w->axes = NULL;
    w->fields = NULL;
    w->matrices = NULL;
    w->chunks = NULL;
    w->trees = NULL;
    w->hiers = NULL;
    w->levels = NULL;
    w->attrs = NULL;
    w->held = NULL;
    w->names = NULL;
    w->n_names = 0;
    w->finished = 1;
    w->err.msg[0] = '\0';
    *out = f;
    return MOXI_OK;
}

/* ---- the history ----------------------------------------------------------- */

/* Reads an array of a dataset that is being made. Its child has another number here. */
static int mx_w_read_held(moxi_writer *w, mx_call *call, uint32_t no, moxi_array *a)
{
    const mx_held *h = w->held[no];
    if (h->file != NULL) {
        const int rc = mx_read_array(h->file, call, h->number, a);
        return rc == MOXI_OK ? rc : mx_w_fail(w, rc, "%.*s", mx_cut(call->err.msg, 250), call->err.msg);
    }
    memset(a, 0, sizeof *a);
    a->type = w->arrays[no].type;
    a->length = w->arrays[no].length;
    a->validity = h->validity;
    a->data = h->data;
    a->data_size = h->data_size;
    a->extra = h->extra;
    a->extra_size = h->extra_size;
    a->borrowed_ = MX_B_VALIDITY | MX_B_DATA | MX_B_EXTRA; /* the writer has it */
    return MOXI_OK;
}

/* The columns that a step can set, by their places in MX_HISTORY_COLUMNS. */
enum { MX_H_TIME, MX_H_TOOL, MX_H_VERSION, MX_H_ACTION, MX_H_PARAMETERS, MX_H_CITATIONS, MX_H_INPUTS, MX_H_ENVIRONMENT, MX_H_DURATION, MX_H_COLUMNS };

/* What a step adds to an array. All zero: one missing element. */
typedef struct mx_more {
    const char *const *text; /* n_text strings */
    uint32_t n_text;
    const int64_t *when;
    const double *number;    /* one that the type of the array can hold */
    const uint32_t *n_items; /* a list: that many elements at the end of array `child` */
    uint32_t child;
} mx_more;

/* Adds an array that is array `no` and one more element, or n_text of them. */
static int mx_w_more(moxi_writer *w, mx_call *call, uint32_t no, const mx_more *add, uint32_t *out)
{
    const moxi_array_info info = w->arrays[no];
    const uint64_t n = info.length, n_new = add->text != NULL ? add->n_text : 1;
    const int missing = add->text == NULL && add->when == NULL && add->number == NULL && add->n_items == NULL;
    moxi_array_spec s;
    moxi_array a;
    uint8_t *validity, *data = NULL, *extra = NULL;
    uint64_t size = 0, more = 0, i;
    int rc = mx_w_read_held(w, call, no, &a);
    if (rc != MOXI_OK) return rc;
    for (i = 0; i < n_new && add->text != NULL; i++) more += (uint64_t)strlen(add->text[i]);
    validity = (uint8_t *)mx_alloc(&w->al, mx_bitmap_bytes(n + n_new));
    if (mx_data_size(info.type, n + n_new, &size)) data = (uint8_t *)mx_calloc(&w->al, size, 1);
    if (info.type == MOXI_STRING) extra = (uint8_t *)mx_alloc(&w->al, a.extra_size + more);
    if (validity == NULL || data == NULL || (info.type == MOXI_STRING && extra == NULL)) rc = mx_w_nomem(w);
    if (rc == MOXI_OK) {
        memset(validity, 0xFF, (size_t)mx_bitmap_bytes(n + n_new));
        for (i = 0; i < n && a.validity != NULL; i++)
            if (!MOXI_BIT(a.validity, i)) validity[i >> 3] &= (uint8_t)~(1u << (i & 7));
        if (missing) validity[n >> 3] &= (uint8_t)~(1u << (n & 7));
        if (a.data_size > 0) memcpy(data, a.data, (size_t)a.data_size);
        if (info.type == MOXI_STRING && a.extra_size > 0) memcpy(extra, a.extra, (size_t)a.extra_size);
        if (info.type == MOXI_STRING || info.type == MOXI_LIST) {
            uint64_t *off = (uint64_t *)(void *)data;
            for (i = n; i < n + n_new; i++) {
                const size_t len = add->text != NULL ? strlen(add->text[i - n]) : 0;
                if (len > 0) memcpy(extra + off[i], add->text[i - n], len);
                off[i + 1] = off[i] + (add->n_items != NULL ? *add->n_items : len);
            }
        }
        if (add->when != NULL) ((int64_t *)(void *)data)[n] = *add->when;
        if (add->number != NULL) {
            moxi_values v;
            mx_run r;
            memset(&v, 0, sizeof v);
            v.data = add->number;
            v.type = MOXI_FLOAT64;
            mx_load(&v, mx_from(0, 1), 1, &r);
            mx_store(&r, 1, info.type, data, mx_from(n, 1), NULL, 0);
        }
        memset(&s, 0, sizeof s);
        s.type = info.type;
        s.logical = info.logical;
        s.flags = info.flags;
        s.child_array = add->n_items != NULL ? add->child : info.child_array;
        s.logical_param = info.logical_param;
        s.length = n + n_new;
        s.validity = validity;
        s.data = data;
        s.extra = extra;
        rc = mx_w_add(w, &s, NULL, out);
    }
    mx_free_array(&w->al, &a);
    mx_free(&w->al, validity);
    mx_free(&w->al, data);
    mx_free(&w->al, extra);
    return rc;
}

/* Adds a column of n missing elements, for a step that is the first to say this. */
static int mx_w_new_column(moxi_writer *w, int k, uint64_t n, uint64_t *field)
{
    const moxi_key *const c = &MX_HISTORY_COLUMNS[k];
    uint64_t *data = (uint64_t *)mx_calloc(&w->al, n + 1, sizeof *data);
    uint8_t *validity = (uint8_t *)mx_calloc(&w->al, mx_bitmap_bytes(n), 1);
    moxi_array_spec s;
    uint32_t no;
    int rc = data != NULL && validity != NULL ? MOXI_OK : mx_w_nomem(w);
    memset(&s, 0, sizeof s);
    s.type = k == MX_H_TIME ? MOXI_INT64 : k == MX_H_DURATION ? MOXI_FLOAT64 : MOXI_STRING;
    s.logical = k == MX_H_TIME ? MOXI_L_DATETIME : MOXI_L_NONE;
    s.child_array = MOXI_NONE;
    if (k == MX_H_CITATIONS || k == MX_H_INPUTS) {
        s.type = MOXI_LIST;
        if (rc == MOXI_OK) rc = moxi_add_strings(w, NULL, NULL, 0, &s.child_array);
    }
    s.length = n;
    s.validity = validity;
    s.data = data;
    if (rc == MOXI_OK) rc = mx_w_add(w, &s, NULL, &no);
    *field = w->n_fields;
    if (rc == MOXI_OK) rc = mx_w_field(w, MOXI_OWNER_HISTORY, 0, c->key, strlen(c->key), no, MOXI_NONE, NULL);
    mx_free(&w->al, data);
    mx_free(&w->al, validity);
    return rc;
}

/* A column of numbers that cannot hold the next one, such as 0.5 among integers, becomes one of
 * float64. MOXI_E_RANGE when that cannot hold those before it; nothing has changed then. */
static int mx_w_make_room(moxi_writer *w, mx_call *call, moxi_field *f, const double *number)
{
    moxi_values v;
    moxi_array a;
    uint8_t type;
    uint32_t no;
    int rc;
    memset(&v, 0, sizeof v);
    v.data = number;
    v.type = MOXI_FLOAT64;
    v.store = w->arrays[f->array].type;
    if (moxi_stored_type(&v, 1, &type) == MOXI_OK) return MOXI_OK;
    if ((rc = mx_w_read_held(w, call, f->array, &a)) != MOXI_OK) return rc;
    v = mx_array_values(&a);
    v.store = MOXI_FLOAT64;
    rc = moxi_add_values(w, &v, a.length, MOXI_L_NONE, 0, &no);
    mx_free_array(&w->al, &a);
    if (rc == MOXI_E_RANGE) return mx_w_fail(w, rc, "no type holds both the `duration` of the step and those before it");
    if (rc == MOXI_OK) f->array = no;
    return rc;
}

static int mx_w_check_step_text(moxi_writer *w, int k, const char *text)
{
    const size_t len = strlen(text);
    if (!mx_utf8_ok((const uint8_t *)text, len)) return mx_w_fail(w, MOXI_E_ARG, "the `%s` of a step is not valid UTF-8", MX_HISTORY_COLUMNS[k].key);
    if (k == MX_H_INPUTS && !mx_hash_ok((const uint8_t *)text, len))
        return mx_w_fail(w, MOXI_E_ARG, "the `inputs` of a step are the hashes of files, each as 64 digits from 0 to f, and here is '%.*s' (D16.6)", mx_cut(text, 80), text);
    return MOXI_OK;
}

int moxi_add_step(moxi_writer *w, const moxi_step *step)
{
    /* what the step says, by column */
    const char *text[MX_H_COLUMNS] = {NULL};
    const char *const *list[MX_H_COLUMNS] = {NULL};
    uint32_t n_items[MX_H_COLUMNS] = {0}, j;
    int says[MX_H_COLUMNS];
    uint64_t i, n = 0, fields, at[MX_H_COLUMNS];
    int k, any = 0, rc = mx_w_ready(w);
    mx_call call;
    if (rc != MOXI_OK) return rc;
    if (step == NULL) return mx_w_fail(w, MOXI_E_ARG, "NULL argument");
    if (!w->memory) return mx_w_fail(w, MOXI_E_ARG, "steps are added to a dataset in memory, which is then written; see moxi_writer_open_dataset");
    text[MX_H_TOOL] = step->tool;
    text[MX_H_VERSION] = step->version;
    text[MX_H_ACTION] = step->action;
    text[MX_H_PARAMETERS] = step->parameters;
    text[MX_H_ENVIRONMENT] = step->environment;
    list[MX_H_CITATIONS] = step->citations;
    list[MX_H_INPUTS] = step->inputs;
    n_items[MX_H_CITATIONS] = step->n_citations;
    n_items[MX_H_INPUTS] = step->n_inputs;
    for (k = 0; k < MX_H_COLUMNS; k++) {
        const char *const key = MX_HISTORY_COLUMNS[k].key;
        says[k] = k == MX_H_TIME ? step->time != NULL : k == MX_H_DURATION ? step->duration != NULL : text[k] != NULL || list[k] != NULL;
        any = any || says[k];
        if (text[k] != NULL && (rc = mx_w_check_step_text(w, k, text[k])) != MOXI_OK) return rc;
        if (list[k] == NULL && n_items[k] > 0) return mx_w_fail(w, MOXI_E_ARG, "the `%s` of a step are NULL, and their number is %u", key, n_items[k]);
        for (j = 0; j < n_items[k]; j++) {
            if (list[k][j] == NULL) return mx_w_fail(w, MOXI_E_ARG, "element %u of the `%s` of a step is NULL", j, key);
            if ((rc = mx_w_check_step_text(w, k, list[k][j])) != MOXI_OK) return rc;
        }
    }
    if (!any) return mx_w_fail(w, MOXI_E_ARG, "a step that says nothing");
    /* everything that can be wrong is found before anything changes */
    for (k = 0; k < MX_H_COLUMNS; k++) at[k] = UINT64_MAX;
    for (i = 0; i < w->n_fields; i++) {
        const moxi_field *f = &w->fields[i];
        const moxi_array_info *a;
        if (f->owner_type != MOXI_OWNER_HISTORY) continue;
        if (f->array >= w->n_arrays) return mx_w_fail(w, MOXI_E_ARG, "a column of the history has no array");
        a = &w->arrays[f->array];
        n = a->length;
        for (k = 0; k < MX_H_COLUMNS; k++) {
            const moxi_key *const c = &MX_HISTORY_COLUMNS[k];
            if (!mx_str_eq(f->name, c->key, strlen(c->key))) continue;
            at[k] = i;
            if (!mx_column_fits(w->arrays, a, c->type))
                return mx_w_fail(w, MOXI_E_ARG, "the column `%s` of the history must have the type %s (D14)", c->key, strcmp(c->type, "strings") == 0 ? "list of string" : c->type);
        }
    }
    memset(&call, 0, sizeof call);
    call.al = &w->al;
    if (says[MX_H_DURATION] && at[MX_H_DURATION] != UINT64_MAX) rc = mx_w_make_room(w, &call, &w->fields[at[MX_H_DURATION]], step->duration);
    if (rc != MOXI_E_RANGE) { /* from here on, a failure leaves half a step */
        for (k = 0; k < MX_H_COLUMNS && rc == MOXI_OK; k++)
            if (at[k] == UINT64_MAX && says[k]) rc = mx_w_new_column(w, k, n, &at[k]);
        fields = w->n_fields;
        for (i = 0; i < fields && rc == MOXI_OK; i++) {
            moxi_field *f = &w->fields[i];
            uint32_t array = MOXI_NONE, reasons = MOXI_NONE;
            mx_more add, items, none;
            if (f->owner_type != MOXI_OWNER_HISTORY) continue;
            memset(&none, 0, sizeof none);
            add = items = none;
            for (k = 0; k < MX_H_COLUMNS && at[k] != i; k++) {}
            if (k == MX_H_TIME) add.when = step->time;
            else if (k == MX_H_DURATION) add.number = step->duration;
            else if (k < MX_H_COLUMNS && text[k] != NULL) add.text = &text[k], add.n_text = 1;
            else if (k < MX_H_COLUMNS && list[k] != NULL) {
                items.text = list[k];
                items.n_text = n_items[k];
                add.n_items = &n_items[k];
                add.child = w->arrays[f->array].child_array;
                if (n_items[k] > 0) rc = mx_w_more(w, &call, add.child, &items, &add.child);
            }
            if (rc == MOXI_OK) rc = mx_w_more(w, &call, f->array, &add, &array);
            if (rc == MOXI_OK && f->reason_array != MOXI_NONE) rc = mx_w_more(w, &call, f->reason_array, &none, &reasons);
            if (rc != MOXI_OK) break;
            f->array = array; /* nothing refers to the old one any more */
            f->reason_array = reasons;
        }
        if (rc != MOXI_OK && !w->broken) w->broken = 1, w->failed = rc;
    }
#ifndef MOXI_NO_ZSTD
    if (call.dctx != NULL) ZSTD_freeDCtx((ZSTD_DCtx *)call.dctx);
#endif
    return rc;
}

/* ---- a field that becomes a ref ------------------------------------------------ */

/* Element i of a string array. Its length is cut to what an identifier can have; no longer one
 * is in a list of entries. */
static mx_entry mx_text_at(const moxi_array *a, uint64_t i)
{
    const uint64_t *off = (const uint64_t *)a->data;
    const uint64_t n = off[i + 1] - off[i];
    mx_entry e;
    e.ptr = (const char *)a->extra + off[i];
    e.len = n > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)n;
    e.no = (uint32_t)i;
    return e;
}

static uint32_t mx_code(const moxi_array *a, uint64_t i)
{
    return a->type == MOXI_UINT8 ? ((const uint8_t *)a->data)[i] : a->type == MOXI_UINT16 ? ((const uint16_t *)a->data)[i] : ((const uint32_t *)a->data)[i];
}

int moxi_link_field(moxi_writer *w, uint32_t field, uint32_t axis)
{
    moxi_array ids, values, levels;
    moxi_values v;
    moxi_field *f;
    mx_entry *sorted = NULL;
    uint32_t *entry = NULL, no;
    uint64_t i, n, n_ids;
    char field_name[64], owner_name[64], axis_name[64], text[64];
    int is_enum, rc = mx_w_ready(w);
    mx_call call;
    if (rc != MOXI_OK) return rc;
    if (!w->memory) return mx_w_fail(w, MOXI_E_ARG, "a field becomes a ref in a dataset in memory, which is then written; see moxi_writer_open_dataset");
    if (field >= w->n_fields) return mx_w_fail(w, MOXI_E_ARG, "there is no field %u", field);
    if (axis >= w->n_axes) return mx_w_fail(w, MOXI_E_ARG, "there is no axis %u", axis);
    f = &w->fields[field];
    if (f->array >= w->n_arrays || w->axes[axis].ids_array >= w->n_arrays || w->arrays[w->axes[axis].ids_array].type != MOXI_STRING)
        return mx_w_fail(w, MOXI_E_ARG, "the field, or the axis, has no array of the right type");
    mx_short(axis_name, w->axes[axis].name.ptr, w->axes[axis].name.len);
    mx_short(field_name, f->name.ptr, f->name.len);
    memcpy(owner_name, "history", 8);
    if (f->owner_type == MOXI_OWNER_AXIS && f->owner < w->n_axes) mx_short(owner_name, w->axes[f->owner].name.ptr, w->axes[f->owner].name.len);
    else if (f->owner_type != MOXI_OWNER_HISTORY && f->owner < w->n_matrices) mx_short(owner_name, w->matrices[f->owner].name.ptr, w->matrices[f->owner].name.len);
    is_enum = w->arrays[f->array].logical == MOXI_L_ENUM;
    if (!is_enum && (w->arrays[f->array].type != MOXI_STRING || w->arrays[f->array].logical != MOXI_L_NONE))
        return mx_w_fail(w, MOXI_E_ARG, "the field '%s.%s' is neither text nor an enum, so it cannot become a ref to the axis '%s'", owner_name, field_name, axis_name);

    memset(&call, 0, sizeof call);
    call.al = &w->al;
    memset(&ids, 0, sizeof ids);
    memset(&values, 0, sizeof values);
    memset(&levels, 0, sizeof levels);
    n = w->arrays[f->array].length;
    n_ids = w->arrays[w->axes[axis].ids_array].length;
    rc = mx_w_read_held(w, &call, w->axes[axis].ids_array, &ids);
    if (rc == MOXI_OK) rc = mx_w_read_held(w, &call, f->array, &values);
    if (rc == MOXI_OK && is_enum) rc = mx_w_read_held(w, &call, w->arrays[f->array].child_array, &levels);
    if (rc == MOXI_OK) {
        sorted = (mx_entry *)mx_calloc(&w->al, n_ids, sizeof *sorted);
        entry = (uint32_t *)mx_calloc(&w->al, n, sizeof *entry);
        if (sorted == NULL || entry == NULL) rc = mx_w_nomem(w);
    }
    if (rc == MOXI_OK) {
        for (i = 0; i < n_ids; i++) sorted[i] = mx_text_at(&ids, i);
        mx_sort(sorted, (size_t)n_ids, sizeof *sorted, mx_entry_cmp);
        for (i = 0; i < n && rc == MOXI_OK; i++) { /* a level that no element has need not be on the axis */
            mx_entry e;
            if (!MOXI_IS_VALID(&values, i)) continue;
            e = mx_text_at(is_enum ? &levels : &values, is_enum ? mx_code(&values, i) : i);
            entry[i] = mx_find_entry(sorted, n_ids, &e);
            if (entry[i] == MOXI_NONE)
                rc = mx_w_fail(w, MOXI_E_ARG, "'%s', a value of the field '%s.%s', is not on the axis '%s'", mx_short(text, e.ptr, e.len), owner_name, field_name, axis_name);
        }
    }
    if (rc == MOXI_OK) {
        memset(&v, 0, sizeof v);
        v.data = entry;
        v.type = MOXI_UINT32;
        v.validity = values.validity;
        rc = moxi_add_values(w, &v, n, MOXI_L_REF, axis, &no);
        if (rc == MOXI_OK) f->array = no; /* nothing refers to the old one any more */
    }
    mx_free(&w->al, sorted);
    mx_free(&w->al, entry);
    mx_free_array(&w->al, &ids);
    mx_free_array(&w->al, &values);
    mx_free_array(&w->al, &levels);
#ifndef MOXI_NO_ZSTD
    if (call.dctx != NULL) ZSTD_freeDCtx((ZSTD_DCtx *)call.dctx);
#endif
    return rc;
}

int moxi_set_feature_axis(moxi_writer *w, uint32_t axis)
{
    const int rc = mx_w_ready(w);
    if (rc != MOXI_OK) return rc;
    if (axis >= w->n_axes) return mx_w_fail(w, MOXI_E_ARG, "there is no axis %u", axis);
    if (axis == 0) return mx_w_fail(w, MOXI_E_ARG, "axis 0 is the sample axis, so its entries are not features (D8.1)");
    w->axes[axis].is_feature = 1;
    return MOXI_OK;
}

int moxi_writer_finish_dataset(moxi_writer *w, moxi_file **out)
{
    int rc = mx_w_ready(w);
    if (out != NULL) *out = NULL;
    if (rc != MOXI_OK) return rc;
    if (out == NULL) return mx_w_fail(w, MOXI_E_ARG, "NULL argument");
    if (!w->memory) return mx_w_fail(w, MOXI_E_ARG, "this writer makes a file; use moxi_writer_finish");
    rc = mx_w_finish_dataset(w, out);
    if (rc != MOXI_OK && w->failed == MOXI_OK) w->failed = rc;
    return rc;
}

/* ---- from a dataset into a writer ------------------------------------------- */

/* What the choice of entries does to one side of a matrix. */
typedef struct mx_side {
    int over;       /* the side is over the chosen axis */
    int moves;      /* some rows go, or change places */
    uint64_t *pick; /* then: the old row of each new one */
    uint64_t n;     /* the number of new rows */
    uint32_t *map;  /* the new map, when there is one */
} mx_side;


typedef struct mx_carry {
    moxi_writer *w;
    moxi_file *from;
    const mx_model *m; /* that of `from` */
    mx_call call;
    int load;
    /* the new number of each object; MOXI_NONE: it is left out */
    uint32_t *axis, *field, *matrix, *tree, *hier;
    uint32_t *attr;  /* 0: it stays; MOXI_NONE: it is left out */
    uint32_t *array; /* the new number of each array that is copied as it is; MOXI_NONE: not yet */
    uint8_t *given;  /* a bitmap: that number is in use */
    /* the chosen entries */
    int choosing;
    uint32_t chosen;       /* the axis */
    uint64_t n_new;
    uint64_t *pick;        /* the old number of each entry */
    uint32_t *moved;       /* the new number of each old one; MOXI_NONE: it goes */
    mx_side (*sides)[2];   /* of each matrix */
} mx_carry;

/* A failure to read from the dataset becomes one of the writer. */
static int mx_c_read(mx_carry *c, int rc)
{
    return rc == MOXI_OK ? rc : mx_w_fail(c->w, rc, "%.*s", mx_cut(c->call.err.msg, 250), c->call.err.msg);
}

static int mx_c_nomem(mx_carry *c) { return mx_w_nomem(c->w); }

static uint32_t *mx_c_numbers(mx_carry *c, uint32_t n)
{
    uint32_t *t = (uint32_t *)mx_calloc(&c->w->al, n, sizeof *t);
    if (t != NULL && n > 0) memset(t, 0, (size_t)n * sizeof *t);
    return t;
}

/* Numbers what is kept: 0 is kept, and MOXI_NONE stays. */
static void mx_c_number(uint32_t *t, uint32_t n)
{
    uint32_t i, k = 0;
    for (i = 0; i < n; i++)
        if (t[i] != MOXI_NONE) t[i] = k++;
}

static int mx_c_refers(const mx_carry *c, uint32_t no, uint32_t axis)
{
    const moxi_array_info *a = &c->m->arrays[no];
    if (a->type == MOXI_LIST) a = &c->m->arrays[a->child_array];
    return a->logical == MOXI_L_REF && a->logical_param == axis;
}

/* Does an array refer to an axis that is left out? */
static int mx_c_dangles(const mx_carry *c, uint32_t no)
{
    const moxi_array_info *a = &c->m->arrays[no];
    if (a->type == MOXI_LIST) a = &c->m->arrays[a->child_array];
    return a->logical == MOXI_L_REF && c->axis[a->logical_param] == MOXI_NONE;
}

static int mx_c_drop(mx_carry *c, const moxi_change *ch)
{
    const mx_model *m = c->m;
    uint32_t i, k, dflt = MOXI_NONE;
    for (i = 0; i < ch->n_drop; i++) {
        const moxi_object *o = &ch->drop[i];
        uint32_t *t = o->kind == MOXI_OWNER_AXIS ? c->axis : o->kind == MOXI_OWNER_FIELD ? c->field : o->kind == MOXI_OWNER_MATRIX ? c->matrix
                      : o->kind == MOXI_OWNER_TREE ? c->tree : o->kind == MOXI_OWNER_HIERARCHY ? c->hier : o->kind == MOXI_ATTRIBUTE ? c->attr : NULL;
        uint32_t n = o->kind == MOXI_OWNER_AXIS ? m->n_axes : o->kind == MOXI_OWNER_FIELD ? m->n_fields : o->kind == MOXI_OWNER_MATRIX ? m->n_matrices
                     : o->kind == MOXI_OWNER_TREE ? m->n_trees : o->kind == MOXI_OWNER_HIERARCHY ? m->n_hiers : m->n_attrs;
        if (t == NULL || o->number >= n) return mx_w_fail(c->w, MOXI_E_ARG, "there is no object of kind %u and number %u to leave out", o->kind, o->number);
        if (o->kind == MOXI_OWNER_AXIS && o->number == 0) return mx_w_fail(c->w, MOXI_E_ARG, "the axis of the samples cannot be left out");
        t[o->number] = MOXI_NONE;
    }
    for (i = 0; i < m->n_matrices; i++)
        if (c->axis[m->matrices[i].row_axis] == MOXI_NONE || c->axis[m->matrices[i].col_axis] == MOXI_NONE) c->matrix[i] = MOXI_NONE;
    for (i = 0; i < m->n_fields; i++) {
        const moxi_field *f = &m->fields[i];
        if ((f->owner_type == MOXI_OWNER_AXIS && c->axis[f->owner] == MOXI_NONE) ||
            ((f->owner_type == MOXI_OWNER_MATRIX_ROWS || f->owner_type == MOXI_OWNER_MATRIX_COLS) && c->matrix[f->owner] == MOXI_NONE) ||
            mx_c_dangles(c, f->array))
            c->field[i] = MOXI_NONE;
    }
    for (i = 0; i < m->n_trees; i++)
        if (c->axis[m->trees[i].axis] == MOXI_NONE) c->tree[i] = MOXI_NONE;
    for (i = 0; i < m->n_hiers; i++) {
        const moxi_hierarchy *h = &m->hiers[i];
        for (k = 0; k < h->n_levels && c->field[m->levels[h->first_level + k].field] == MOXI_NONE; k++) {}
        if (k == h->n_levels) c->hier[i] = MOXI_NONE;
    }
    if (ch->n_drop > 0 && moxi_find_attr(c->from, MOXI_OWNER_FILE, 0, "default", 7) != MOXI_NONE) {
        int rc = mx_c_read(c, mx_default_matrix(c->from, &c->call, &dflt));
        if (rc != MOXI_OK) return rc;
    }
    for (i = 0; i < m->n_attrs; i++) {
        const moxi_attr *a = &m->attrs[i];
        const uint32_t *t = a->owner_type == MOXI_OWNER_AXIS ? c->axis : a->owner_type == MOXI_OWNER_FIELD ? c->field : a->owner_type == MOXI_OWNER_MATRIX ? c->matrix
                            : a->owner_type == MOXI_OWNER_TREE ? c->tree : a->owner_type == MOXI_OWNER_HIERARCHY ? c->hier : NULL;
        if ((t != NULL && t[a->owner] == MOXI_NONE) || mx_c_dangles(c, a->array)) c->attr[i] = MOXI_NONE;
        if (t == NULL && dflt != MOXI_NONE && c->matrix[dflt] == MOXI_NONE && mx_str_eq(a->key, "default", 7)) c->attr[i] = MOXI_NONE;
        /* what is about the old file is not about the new one (U4.5) */
        if (t == NULL && !ch->same_file && c->from->held == NULL &&
            (mx_str_eq(a->key, "file_written", 12) || mx_str_eq(a->key, "file_writer", 11) || mx_str_eq(a->key, "file_author", 11) || mx_str_eq(a->key, "derived_from", 12)))
            c->attr[i] = MOXI_NONE;
    }
    return MOXI_OK;
}

/* Checks the list of entries, and finds out what it does to the matrices. */
static int mx_c_choose(mx_carry *c, const moxi_change *ch)
{
    const mx_model *m = c->m;
    uint64_t i, n_old;
    uint32_t k;
    int side, same, rc = MOXI_OK;
    if (ch->entries == NULL) return ch->n_entries == 0 ? MOXI_OK : mx_w_fail(c->w, MOXI_E_ARG, "the list of entries is NULL");
    if (ch->axis >= m->n_axes || c->axis[ch->axis] == MOXI_NONE) return mx_w_fail(c->w, MOXI_E_ARG, "there is no axis %u to choose entries of", ch->axis);
    n_old = m->axes[ch->axis].length;
    if (ch->n_entries > n_old) return mx_w_fail(c->w, MOXI_E_ARG, "more entries are listed than the axis has");
    c->pick = (uint64_t *)mx_calloc(&c->w->al, ch->n_entries, sizeof *c->pick);
    c->moved = (uint32_t *)mx_calloc(&c->w->al, n_old, sizeof *c->moved);
    if (c->pick == NULL || c->moved == NULL) return mx_c_nomem(c);
    if (n_old > 0) memset(c->moved, 0xFF, (size_t)n_old * sizeof *c->moved);
    for (i = 0, same = ch->n_entries == n_old; i < ch->n_entries; i++) {
        uint32_t e = ch->entries[i];
        if (e >= n_old || c->moved[e] != MOXI_NONE) return mx_w_fail(c->w, MOXI_E_ARG, "entry %u is listed twice, or the axis has none", e);
        c->moved[e] = (uint32_t)i;
        c->pick[i] = e;
        same = same && e == i;
    }
    if (same) return MOXI_OK; /* nothing changes */
    c->choosing = 1;
    c->chosen = ch->axis;
    c->n_new = ch->n_entries;
    for (k = 0; k < m->n_matrices; k++) {
        const moxi_matrix *x = &m->matrices[k];
        if (c->matrix[k] == MOXI_NONE) continue;
        for (side = 0; side < 2; side++) {
            mx_side *s = &c->sides[k][side];
            const uint32_t map = side == 0 ? x->row_map : x->col_map;
            const uint64_t n = side == 0 ? x->n_rows : x->n_cols;
            moxi_array a;
            s->n = n;
            s->over = (side == 0 ? x->row_axis : x->col_axis) == c->chosen;
            if (!s->over) continue;
            if (map == MOXI_NONE) {
                s->moves = 1;
                s->n = c->n_new;
                s->pick = (uint64_t *)mx_alloc(&c->w->al, c->n_new * sizeof *s->pick);
                if (s->pick == NULL) return mx_c_nomem(c);
                if (s->n > 0) memcpy(s->pick, c->pick, (size_t)s->n * sizeof *s->pick);
                continue;
            }
            if ((rc = mx_c_read(c, mx_read_array(c->from, &c->call, map, &a))) != MOXI_OK) return rc;
            s->pick = (uint64_t *)mx_calloc(&c->w->al, n, sizeof *s->pick);
            s->map = (uint32_t *)mx_calloc(&c->w->al, n, sizeof *s->map);
            if (s->pick == NULL || s->map == NULL) rc = mx_c_nomem(c);
            for (i = 0, s->n = 0; i < n && rc == MOXI_OK; i++) {
                uint32_t e = ((const uint32_t *)a.data)[i];
                if (e >= n_old) rc = mx_w_fail(c->w, MOXI_E_FORMAT, "matrix %u: a map value is out of range (D10.1)", k);
                else if (c->moved[e] != MOXI_NONE) {
                    s->map[s->n] = c->moved[e];
                    s->pick[s->n++] = i;
                }
            }
            s->moves = s->n < n;
            mx_free_array(&c->w->al, &a);
            if (rc != MOXI_OK) return rc;
        }
    }
    return MOXI_OK;
}

/* ---- whole arrays */

static int mx_c_array(mx_carry *c, uint32_t no, uint32_t *out);

/* Writes a block as it is stored in another file. */
static int mx_c_block(mx_carry *c, const moxi_file *src, uint32_t no, uint32_t *out)
{
    moxi_writer *w = c->w;
    moxi_block_info b = src->m.blocks[no];
    uint8_t *stored;
    int rc = MX_PUSH(w, blocks, n_blocks, c_blocks);
    if (rc == MOXI_OK) rc = mx_w_pad(w);
    if (rc != MOXI_OK) return rc;
    stored = (uint8_t *)mx_alloc(&w->al, b.stored_size);
    if (stored == NULL) return mx_w_nomem(w);
    if (b.stored_size > 0 && src->src.read_at(src->src.ctx, b.offset, stored, (size_t)b.stored_size) != 0)
        rc = mx_w_fail(w, MOXI_E_IO, "cannot read %" PRIu64 " bytes at offset %" PRIu64, MX_U(b.stored_size), MX_U(b.offset));
    else if (mx_crc32(0, stored, b.stored_size) != b.crc32)
        rc = mx_w_fail(w, MOXI_E_CHECKSUM, "CRC-32 mismatch in the block at offset %" PRIu64 " (D5.1)", MX_U(b.offset));
    b.offset = w->pos;
    if (rc == MOXI_OK) rc = mx_w_write(w, stored, b.stored_size);
    mx_free(&w->al, stored);
    if (rc != MOXI_OK) return rc;
    *out = (uint32_t)w->n_blocks;
    w->blocks[w->n_blocks++] = b;
    return MOXI_OK;
}

/* Can the blocks of an array be written as they are? Not those that are compressed when
 * the caller wants none compressed. */
static int mx_c_blocks_fit(const mx_carry *c, const moxi_file *src, const moxi_array_info *a)
{
    const uint32_t no[3] = {a->validity_block, a->data_block, a->extra_block};
    int i;
    for (i = 0; i < 3; i++)
        if (no[i] != MOXI_NONE && c->w->codec == MOXI_CODEC_NONE && src->m.blocks[no[i]].codec != MOXI_CODEC_NONE) return 0;
    return 1;
}

/* Adds array `no` as it is, but for the numbers in it. */
static int mx_c_copy(mx_carry *c, uint32_t no, uint32_t *out)
{
    moxi_writer *w = c->w;
    moxi_array_info a = c->m->arrays[no];
    moxi_file *src = c->from;
    const moxi_array_info *there = &c->m->arrays[no];
    mx_held *h = src->held != NULL ? src->held[no] : NULL;
    moxi_array x;
    mx_buffers b;
    int rc;
    if (a.child_array != MOXI_NONE && (rc = mx_c_array(c, a.child_array, &a.child_array)) != MOXI_OK) return rc;
    if (a.logical == MOXI_L_REF) a.logical_param = c->axis[a.logical_param];
    a.validity_block = a.data_block = a.extra_block = MOXI_NONE;
    if (w->memory && (h != NULL ? h->file == NULL || !c->load : !c->load)) { /* share it */
        if ((rc = mx_w_array_room(w)) != MOXI_OK) return rc;
        if (h != NULL) {
            mx_count_add(&h->users, 1);
        } else {
            h = mx_new_held(&w->al);
            if (h == NULL) return mx_w_nomem(w);
            h->file = moxi_retain(src);
            h->number = no;
        }
        w->held[w->n_arrays] = h;
        w->arrays[w->n_arrays] = a;
        *out = (uint32_t)w->n_arrays++;
        return MOXI_OK;
    }
    if ((rc = mx_c_read(c, mx_read_array(src, &c->call, no, &x))) != MOXI_OK) return rc; /* and check it */
    if (h != NULL && h->file != NULL) {
        there = &h->file->m.arrays[h->number];
        src = h->file;
        h = NULL;
    }
    if (!w->memory && h == NULL && mx_c_blocks_fit(c, src, there)) {
        rc = mx_w_keep_text(w, &a, (uint32_t)w->n_arrays, x.extra, x.extra_size);
        mx_free_array(&w->al, &x);
        if (rc == MOXI_OK) rc = mx_w_array_room(w);
        if (rc == MOXI_OK && there->validity_block != MOXI_NONE) rc = mx_c_block(c, src, there->validity_block, &a.validity_block);
        if (rc == MOXI_OK) rc = mx_c_block(c, src, there->data_block, &a.data_block);
        if (rc == MOXI_OK && there->extra_block != MOXI_NONE) rc = mx_c_block(c, src, there->extra_block, &a.extra_block);
        if (rc != MOXI_OK) return rc;
        w->arrays[w->n_arrays] = a;
        *out = (uint32_t)w->n_arrays++;
        return MOXI_OK;
    }
    memset(&b, 0, sizeof b);
    b.validity = x.validity;
    b.data = x.data;
    b.data_size = x.data_size;
    b.extra = x.extra;
    b.extra_size = x.extra_size;
    if (x.owner_ == NULL) { /* freshly decoded: hand it on */
        if (!(x.borrowed_ & MX_B_VALIDITY)) b.own[0] = (void *)x.validity, x.validity = NULL;
        if (!(x.borrowed_ & MX_B_DATA)) b.own[1] = (void *)x.data, x.data = NULL;
        if (!(x.borrowed_ & MX_B_EXTRA)) b.own[2] = (void *)x.extra, x.extra = NULL;
    }
    rc = mx_w_put(w, &a, &b, NULL, out);
    mx_free_array(&w->al, &x);
    return rc;
}

/* The number that array `no` has in the writer, for one use of it. In a file each use
 * needs an array of its own (D7.1). */
static int mx_c_array(mx_carry *c, uint32_t no, uint32_t *out)
{
    int rc = MOXI_OK;
    uint32_t made;
    *out = MOXI_NONE;
    if (no == MOXI_NONE) return MOXI_OK;
    if (c->array[no] == MOXI_NONE) {
        if ((rc = mx_c_copy(c, no, &made)) != MOXI_OK) return rc;
        c->array[no] = made;
    } else if (!c->w->memory && MOXI_BIT(c->given, no)) {
        return mx_c_copy(c, no, out);
    }
    c->given[no >> 3] |= (uint8_t)(1u << (no & 7));
    *out = c->array[no];
    return MOXI_OK;
}

/* ---- some elements of an array */

/* Adds an array that has elements pick[0 .. n-1] of array `no`; all, when pick is NULL.
 * What refers to the chosen axis gets the new numbers. */
static int mx_c_take(mx_carry *c, uint32_t no, const uint64_t *pick, uint64_t n, uint32_t *out)
{
    moxi_writer *w = c->w;
    const moxi_array_info info = c->m->arrays[no];
    const int renumber = c->choosing && info.logical == MOXI_L_REF && info.logical_param == c->chosen;
    moxi_array a;
    moxi_array_spec s;
    uint8_t *validity = NULL, *extra = NULL;
    uint64_t size = 0, i, k, total = 0, *items = NULL;
    void *data = NULL;
    int rc;
    *out = MOXI_NONE;
    if (pick == NULL) n = info.length;
    if ((rc = mx_c_read(c, mx_read_array(c->from, &c->call, no, &a))) != MOXI_OK) return rc;
#define MX_PICK(i) (pick != NULL ? pick[i] : (i))
    memset(&s, 0, sizeof s);
    s.type = a.type;
    s.logical = a.logical;
    s.flags = a.flags;
    s.child_array = MOXI_NONE;
    s.logical_param = a.logical == MOXI_L_REF ? c->axis[a.logical_param] : 0;
    s.length = n;
    if (mx_data_size(a.type, n, &size)) data = mx_calloc(&w->al, size, 1);
    validity = (uint8_t *)mx_calloc(&w->al, mx_bitmap_bytes(n), 1);
    if (data == NULL || validity == NULL) rc = mx_w_nomem(w);
    for (i = 0; i < n && rc == MOXI_OK; i++) validity[i >> 3] |= (uint8_t)(MOXI_IS_VALID(&a, MX_PICK(i)) << (i & 7));
    if (rc == MOXI_OK && (a.type == MOXI_STRING || a.type == MOXI_LIST)) {
        const uint64_t *off = (const uint64_t *)a.data;
        uint64_t *to = (uint64_t *)data;
        for (i = 0; i < n; i++) to[i + 1] = to[i] + (off[MX_PICK(i) + 1] - off[MX_PICK(i)]);
        total = to[n];
        if (a.type == MOXI_STRING) {
            extra = (uint8_t *)mx_alloc(&w->al, total);
            if (extra == NULL) rc = mx_w_nomem(w);
            for (i = 0; i < n && rc == MOXI_OK; i++)
                if (to[i + 1] > to[i]) memcpy(extra + to[i], a.extra + off[MX_PICK(i)], (size_t)(to[i + 1] - to[i]));
        } else {
            items = (uint64_t *)mx_calloc(&w->al, total, sizeof *items);
            if (items == NULL) rc = mx_w_nomem(w);
            for (i = k = 0; i < n && rc == MOXI_OK; i++) {
                uint64_t at = off[MX_PICK(i)], end = off[MX_PICK(i) + 1];
                for (; at < end; at++) items[k++] = at;
            }
            if (rc == MOXI_OK) rc = mx_c_take(c, info.child_array, items, total, &s.child_array);
        }
    } else if (rc == MOXI_OK && a.type == MOXI_BOOL) {
        for (i = 0; i < n; i++) ((uint8_t *)data)[i >> 3] |= (uint8_t)(MOXI_BIT((const uint8_t *)a.data, MX_PICK(i)) << (i & 7));
    } else if (rc == MOXI_OK && renumber) {
        for (i = 0; i < n; i++) {
            uint32_t to = MOXI_BIT(validity, i) ? c->moved[((const uint32_t *)a.data)[MX_PICK(i)]] : MOXI_NONE;
            if (to == MOXI_NONE) validity[i >> 3] &= (uint8_t)~(1u << (i & 7));
            else ((uint32_t *)data)[i] = to;
        }
    } else if (rc == MOXI_OK) {
        const unsigned es = mx_elem_size(a.type);
        for (i = 0; i < n; i++) memcpy((uint8_t *)data + i * es, (const uint8_t *)a.data + MX_PICK(i) * es, es);
    }
#undef MX_PICK
    mx_free_array(&w->al, &a);
    if (rc == MOXI_OK && info.logical == MOXI_L_ENUM) rc = mx_c_array(c, info.child_array, &s.child_array);
    s.validity = validity;
    s.data = data;
    s.extra = extra;
    if (rc == MOXI_OK) rc = mx_w_add(w, &s, NULL, out);
    mx_free(&w->al, items);
    mx_free(&w->al, validity);
    mx_free(&w->al, data);
    mx_free(&w->al, extra);
    return rc;
}

/* Is an array of values copied as it is? */
static int mx_c_plain(const mx_carry *c, uint32_t no) { return !c->choosing || !mx_c_refers(c, no, c->chosen); }

/* The array of a field or an attribute, whose elements follow `pick` when `moves` is set. */
static int mx_c_values(mx_carry *c, uint32_t no, int moves, const uint64_t *pick, uint64_t n, uint32_t *out)
{
    if (no != MOXI_NONE && (moves || !mx_c_plain(c, no))) return mx_c_take(c, no, moves ? pick : NULL, n, out);
    return mx_c_array(c, no, out);
}

/* The rows that the elements of a field stand for, when those move. */
static const uint64_t *mx_c_field_pick(const mx_carry *c, const moxi_field *f, uint64_t *n, int *moves)
{
    const mx_side *s;
    *moves = 0;
    *n = 0;
    if (!c->choosing) return NULL;
    if (f->owner_type == MOXI_OWNER_AXIS && f->owner == c->chosen) {
        *moves = 1;
        *n = c->n_new;
        return c->pick;
    }
    if (f->owner_type != MOXI_OWNER_MATRIX_ROWS && f->owner_type != MOXI_OWNER_MATRIX_COLS) return NULL;
    s = &c->sides[f->owner][f->owner_type == MOXI_OWNER_MATRIX_COLS];
    *moves = s->moves;
    *n = s->n;
    return s->pick;
}

/* Copies the arrays that stay as they are, in the order of their numbers, so that a file
 * that this library has written gets the same arrays in the same places. */
static int mx_c_arrays(mx_carry *c)
{
    const mx_model *m = c->m;
    uint8_t *used = (uint8_t *)mx_calloc(&c->w->al, mx_bitmap_bytes(m->n_arrays), 1);
    uint32_t i, k;
    int moves, rc = MOXI_OK;
    uint64_t n;
    if (used == NULL) return mx_c_nomem(c);
#define MX_MARK(no)                                                                                                           \
    if ((no) != MOXI_NONE) {                                                                                                  \
        const uint32_t at = (no);                                                                                             \
        const uint32_t child = m->arrays[at].child_array;                                                                     \
        used[at >> 3] |= (uint8_t)(1u << (at & 7));                                                                           \
        if (child != MOXI_NONE) used[child >> 3] |= (uint8_t)(1u << (child & 7));                                             \
        if (child != MOXI_NONE && m->arrays[child].child_array != MOXI_NONE)                                                  \
            used[m->arrays[child].child_array >> 3] |= (uint8_t)(1u << (m->arrays[child].child_array & 7));                   \
    }
    for (i = 0; i < m->n_axes; i++)
        if (c->axis[i] != MOXI_NONE && !(c->choosing && i == c->chosen)) MX_MARK(m->axes[i].ids_array);
    for (i = 0; i < m->n_fields; i++) {
        if (c->field[i] == MOXI_NONE) continue;
        mx_c_field_pick(c, &m->fields[i], &n, &moves);
        if (moves) continue;
        if (mx_c_plain(c, m->fields[i].array)) MX_MARK(m->fields[i].array);
        MX_MARK(m->fields[i].reason_array);
    }
    for (i = 0; i < m->n_matrices; i++) {
        const moxi_matrix *x = &m->matrices[i];
        if (c->matrix[i] == MOXI_NONE) continue;
        if (!c->sides[i][0].over) MX_MARK(x->row_map);
        if (!c->sides[i][1].over) MX_MARK(x->col_map);
        if (c->sides[i][0].moves || c->sides[i][1].moves) continue;
        for (k = 0; k < x->n_chunks; k++) {
            const moxi_chunk *ch = &m->chunks[x->first_chunk + k];
            MX_MARK(ch->values_array);
            MX_MARK(ch->indices_array);
            MX_MARK(ch->offsets_array);
        }
    }
    for (i = 0; i < m->n_trees; i++) {
        const moxi_tree *t = &m->trees[i];
        if (c->tree[i] == MOXI_NONE || (c->choosing && t->axis == c->chosen)) continue;
        MX_MARK(t->parent_array);
        MX_MARK(t->length_array);
        MX_MARK(t->label_array);
        MX_MARK(t->support_array);
    }
    for (i = 0; i < m->n_attrs; i++)
        if (c->attr[i] == 0 && mx_c_plain(c, m->attrs[i].array)) MX_MARK(m->attrs[i].array);
#undef MX_MARK
    for (i = 0; i < m->n_arrays && rc == MOXI_OK; i++)
        if (MOXI_BIT(used, i) && c->array[i] == MOXI_NONE) {
            uint32_t made;
            rc = mx_c_copy(c, i, &made);
            if (rc == MOXI_OK) c->array[i] = made;
        }
    mx_free(&c->w->al, used);
    return rc;
}

/* ---- matrices whose rows or columns move */

static int mx_c_dense(mx_carry *c, uint32_t no, const mx_side *rows, const mx_side *cols, const moxi_matrix_spec *spec)
{
    moxi_writer *w = c->w;
    const moxi_matrix *x = &c->m->matrices[no];
    const uint64_t nc = x->n_cols;
    moxi_dense d;
    moxi_cells cells;
    uint64_t old, all, i, j, size = 0;
    uint8_t *data = NULL, *validity = NULL;
    unsigned es;
    int rc = MOXI_OK;
    memset(&d, 0, sizeof d);
    memset(&cells, 0, sizeof cells);
    d.type = x->elem_type == MOXI_BOOL ? MOXI_UINT8 : x->elem_type;
    es = mx_elem_size(d.type);
    if (!mx_mul(x->n_rows, nc, &old) || !mx_mul(rows->n, cols->n, &all) || !mx_mul(old, es, &size))
        return mx_w_fail(w, MOXI_E_LIMIT, "matrix %u is too large to hold densely", no);
    d.data = mx_alloc(&w->al, size);
    d.validity = (uint8_t *)mx_alloc(&w->al, mx_bitmap_bytes(old));
    if (d.data == NULL || d.validity == NULL) rc = mx_w_nomem(w);
    if (rc == MOXI_OK) rc = mx_c_read(c, mx_read_dense(c->from, &c->call, no, 0, MOXI_ALL, &d));
    if (rc == MOXI_OK) {
        data = (uint8_t *)mx_calloc(&w->al, all, es);
        validity = (uint8_t *)mx_calloc(&w->al, mx_bitmap_bytes(all), 1);
        if (data == NULL || validity == NULL) rc = mx_w_nomem(w);
    }
    for (i = 0; i < rows->n && rc == MOXI_OK; i++) {
        const uint64_t r = rows->moves ? rows->pick[i] : i;
        if (!cols->moves && nc > 0) memcpy(data + i * nc * es, (const uint8_t *)d.data + r * nc * es, (size_t)(nc * es));
        for (j = 0; j < cols->n; j++) {
            const uint64_t from = r * nc + (cols->moves ? cols->pick[j] : j), to = i * cols->n + j;
            if (cols->moves) memcpy(data + to * es, (const uint8_t *)d.data + from * es, es);
            validity[to >> 3] |= (uint8_t)(MOXI_BIT(d.validity, from) << (to & 7));
        }
    }
    mx_free(&w->al, d.data);
    mx_free(&w->al, d.validity);
    cells.values.data = data;
    cells.values.type = d.type;
    cells.values.store = x->elem_type;
    cells.values.validity = validity;
    cells.layout = MOXI_LAYOUT_DENSE;
    if (rc == MOXI_OK) rc = moxi_write_matrix(w, spec, &cells, NULL);
    mx_free(&w->al, data);
    mx_free(&w->al, validity);
    return rc;
}

static int mx_c_sparse(mx_carry *c, uint32_t no, const mx_side *rows, const mx_side *cols, const moxi_matrix_spec *spec)
{
    moxi_writer *w = c->w;
    const moxi_allocator *al = &w->al;
    const moxi_matrix *x = &c->m->matrices[no];
    moxi_sparse s;
    moxi_cells cells;
    moxi_values old;
    uint64_t *off, *from = NULL, *off2 = NULL, *from2 = NULL, i, k, n = 0, ignored = 0;
    uint32_t *idx = NULL, *idx2 = NULL, *col = NULL;
    uint8_t *validity = NULL;
    void *values = NULL;
    int rc;
    memset(&s, 0, sizeof s);
    memset(&cells, 0, sizeof cells);
    memset(&old, 0, sizeof old);
    s.type = x->elem_type == MOXI_BOOL ? MOXI_UINT8 : x->elem_type;
    if ((rc = mx_c_read(c, mx_read_sparse(c->from, &c->call, no, 0, MOXI_ALL, &s))) != MOXI_OK) return rc;
    /* the entries that stay, with the new numbers of their rows and columns */
    off = (uint64_t *)mx_calloc(al, rows->n + 1, sizeof *off);
    idx = (uint32_t *)mx_calloc(al, s.n_entries, sizeof *idx);
    from = (uint64_t *)mx_calloc(al, s.n_entries, sizeof *from);
    if (cols->moves) {
        col = (uint32_t *)mx_calloc(al, x->n_cols, sizeof *col);
        if (col != NULL && x->n_cols > 0) memset(col, 0xFF, (size_t)x->n_cols * sizeof *col);
        for (i = 0; i < cols->n && col != NULL; i++) col[cols->pick[i]] = (uint32_t)i;
    }
    if (off == NULL || idx == NULL || from == NULL || (cols->moves && col == NULL)) rc = mx_w_nomem(w);
    for (i = 0; i < rows->n && rc == MOXI_OK; i++) {
        const uint64_t r = rows->moves ? rows->pick[i] : i;
        for (k = s.offsets[r]; k < s.offsets[r + 1]; k++) {
            const uint32_t to = cols->moves ? col[s.indices[k]] : s.indices[k];
            if (to == MOXI_NONE) continue;
            idx[n] = to;
            from[n++] = k;
        }
        off[i + 1] = n;
    }
    /* Columns that have moved are out of order within a row. By column, the rows are in order. */
    if (rc == MOXI_OK && cols->moves) {
        if (mx_transpose(al, rows->n, cols->n, off, idx, &off2, &idx2, &from2) != MOXI_OK) rc = mx_w_nomem(w);
        for (i = 0; i < n && rc == MOXI_OK; i++) from2[i] = from[from2[i]];
    }
    if (rc == MOXI_OK) {
        values = mx_calloc(al, n, mx_elem_size(s.type));
        validity = (uint8_t *)mx_calloc(al, mx_bitmap_bytes(n), 1);
        if (values == NULL || validity == NULL) rc = mx_w_nomem(w);
    }
    if (rc == MOXI_OK) {
        old.data = s.values;
        old.type = s.type;
        old.validity = s.validity;
        mx_copy(&old, mx_listed(cols->moves ? from2 : from, 0), n, s.type, values, mx_from(0, 1), NULL, validity, 1, &ignored); /* the same type, so it fits */
        cells.values.data = values;
        cells.values.type = s.type;
        cells.values.store = x->elem_type;
        cells.values.validity = validity;
        cells.by_column = cols->moves;
        cells.offsets = cols->moves ? off2 : off;
        cells.offsets_type = MOXI_UINT64;
        cells.indices = cols->moves ? idx2 : idx;
        cells.indices_type = MOXI_UINT32;
        cells.n_entries = n;
        cells.unlisted_missing = s.implicit_missing;
        cells.layout = MOXI_LAYOUT_SPARSE; /* as it was */
        cells.implicit = s.implicit_missing ? MOXI_IMPLICIT_MISSING : MOXI_IMPLICIT_ZERO;
    }
    mx_free_sparse(al, &s);
    if (rc == MOXI_OK) rc = moxi_write_matrix(w, spec, &cells, NULL);
    mx_free(al, off);
    mx_free(al, idx);
    mx_free(al, from);
    mx_free(al, col);
    mx_free(al, off2);
    mx_free(al, idx2);
    mx_free(al, from2);
    mx_free(al, values);
    mx_free(al, validity);
    return rc;
}

static int mx_c_map(mx_carry *c, const mx_side *s, uint32_t old, uint32_t *out)
{
    moxi_array_spec a;
    if (s->map == NULL) return mx_c_array(c, s->over ? MOXI_NONE : old, out);
    memset(&a, 0, sizeof a);
    a.type = MOXI_UINT32;
    a.child_array = MOXI_NONE;
    a.length = s->n;
    a.data = s->map;
    return mx_w_add(c->w, &a, NULL, out);
}

static int mx_c_matrix(mx_carry *c, uint32_t no)
{
    const moxi_matrix *x = &c->m->matrices[no];
    const mx_side *rows = &c->sides[no][0], *cols = &c->sides[no][1];
    moxi_matrix_spec spec;
    uint32_t k, made;
    int rc;
    memset(&spec, 0, sizeof spec);
    spec.name = x->name.ptr;
    spec.name_len = x->name.len;
    spec.row_axis = c->axis[x->row_axis];
    spec.col_axis = c->axis[x->col_axis];
    spec.row_map = spec.col_map = MOXI_NONE;
    spec.symmetric = (x->flags & MOXI_MATRIX_SYMMETRIC) != 0;
    spec.n_rows = c->choosing ? rows->n : x->n_rows;
    spec.n_cols = c->choosing ? cols->n : x->n_cols;
    if ((rc = mx_c_map(c, rows, x->row_map, &spec.row_map)) != MOXI_OK) return rc;
    if (!spec.symmetric && (rc = mx_c_map(c, cols, x->col_map, &spec.col_map)) != MOXI_OK) return rc;
    if (rows->moves || cols->moves) return mx_is_sparse(x) ? mx_c_sparse(c, no, rows, cols, &spec) : mx_c_dense(c, no, rows, cols, &spec);
    if ((rc = moxi_begin_matrix(c->w, &spec, x->elem_type, mx_is_sparse(x) ? MOXI_LAYOUT_SPARSE : MOXI_LAYOUT_DENSE,
                                (uint8_t)((x->flags & MOXI_MATRIX_IMPLICIT_MISSING) != 0 ? MOXI_IMPLICIT_MISSING : 0), &made)) != MOXI_OK) return rc;
    for (k = 0; k < x->n_chunks; k++) {
        const moxi_chunk *ch = &c->m->chunks[x->first_chunk + k];
        uint32_t v, i, o;
        if ((rc = mx_c_array(c, ch->values_array, &v)) != MOXI_OK || (rc = mx_c_array(c, ch->indices_array, &i)) != MOXI_OK ||
            (rc = mx_c_array(c, ch->offsets_array, &o)) != MOXI_OK || (rc = moxi_add_chunk(c->w, made, ch->row_count, v, i, o)) != MOXI_OK)
            return rc;
    }
    return MOXI_OK;
}

/* ---- trees whose tips move */

static int mx_c_prune(mx_carry *c, const moxi_tree *t, moxi_tree_spec *spec)
{
    moxi_writer *w = c->w;
    const uint64_t n_old = c->m->axes[t->axis].length, total = t->n_nodes;
    moxi_array a;
    moxi_array_spec s;
    uint32_t *to = NULL, *parent = NULL; /* the new number of each old node; and the new parents */
    uint64_t *pick = NULL, i, n = c->n_new, n_kept = 0;
    int rc;
    if ((rc = mx_c_read(c, mx_read_array(c->from, &c->call, t->parent_array, &a))) != MOXI_OK) return rc;
    if ((rc = mx_check_parents(&w->al, (const uint32_t *)a.data, total, n_old, &c->call.err)) != MOXI_OK) rc = mx_c_read(c, rc);
    to = (uint32_t *)mx_calloc(&w->al, total, sizeof *to);
    parent = (uint32_t *)mx_calloc(&w->al, total, sizeof *parent);
    pick = (uint64_t *)mx_calloc(&w->al, total, sizeof *pick);
    if (rc == MOXI_OK && (to == NULL || parent == NULL || pick == NULL)) rc = mx_w_nomem(w);
    if (rc == MOXI_OK) {
        const uint32_t *p = (const uint32_t *)a.data;
        for (i = 0; i < total; i++) to[i] = i < n_old ? c->moved[i] : MOXI_NONE;
        for (i = 0; i < total; i++) /* children come first */
            if (to[i] != MOXI_NONE && p[i] != MOXI_NONE) to[p[i]] = 0;
        for (i = 0; i < n; i++) pick[i] = c->pick[i];
        for (i = n_old; i < total; i++)
            if (to[i] != MOXI_NONE) {
                to[i] = (uint32_t)n;
                pick[n++] = i;
            }
        n_kept = n - c->n_new;
        for (i = 0; i < n; i++) parent[i] = p[pick[i]] == MOXI_NONE ? MOXI_NONE : to[p[pick[i]]];
    }
    mx_free_array(&w->al, &a);
    memset(&s, 0, sizeof s);
    s.type = MOXI_UINT32;
    s.child_array = MOXI_NONE;
    s.length = n;
    s.data = parent;
    spec->n_nodes = n;
    if (rc == MOXI_OK) rc = mx_w_add(w, &s, NULL, &spec->parent_array);
    if (rc == MOXI_OK && t->length_array != MOXI_NONE) rc = mx_c_take(c, t->length_array, pick, n, &spec->length_array);
    for (i = 0; i < n_kept && rc == MOXI_OK; i++) pick[i] = pick[c->n_new + i] - n_old;
    if (rc == MOXI_OK && t->label_array != MOXI_NONE) rc = mx_c_take(c, t->label_array, pick, n_kept, &spec->label_array);
    if (rc == MOXI_OK && t->support_array != MOXI_NONE) rc = mx_c_take(c, t->support_array, pick, n_kept, &spec->support_array);
    mx_free(&w->al, to);
    mx_free(&w->al, parent);
    mx_free(&w->al, pick);
    return rc;
}

/* ---- everything in its order */

static int mx_c_objects(mx_carry *c)
{
    moxi_writer *w = c->w;
    const mx_model *m = c->m;
    uint32_t i, k, a, b;
    uint64_t n;
    int moves, rc = MOXI_OK;
    for (i = 0; i < m->n_axes && rc == MOXI_OK; i++) {
        const moxi_axis *x = &m->axes[i];
        if (c->axis[i] == MOXI_NONE) continue;
        rc = mx_c_values(c, x->ids_array, c->choosing && i == c->chosen, c->pick, c->n_new, &a);
        if (rc == MOXI_OK) rc = moxi_add_axis(w, x->name.ptr, x->name.len, x->is_feature, a, NULL);
    }
    for (i = 0; i < m->n_matrices && rc == MOXI_OK; i++)
        if (c->matrix[i] != MOXI_NONE) rc = mx_c_matrix(c, i);
    for (i = 0; i < m->n_fields && rc == MOXI_OK; i++) {
        const moxi_field *f = &m->fields[i];
        const uint64_t *pick = mx_c_field_pick(c, f, &n, &moves);
        const uint32_t *owners = f->owner_type == MOXI_OWNER_AXIS ? c->axis : f->owner_type == MOXI_OWNER_HISTORY ? NULL : c->matrix;
        if (c->field[i] == MOXI_NONE) continue;
        if ((rc = mx_c_values(c, f->array, moves, pick, n, &a)) == MOXI_OK) rc = mx_c_values(c, f->reason_array, moves, pick, n, &b);
        if (rc == MOXI_OK) rc = mx_w_field(w, f->owner_type, owners != NULL ? owners[f->owner] : 0, f->name.ptr, f->name.len, a, b, NULL);
    }
    for (i = 0; i < m->n_trees && rc == MOXI_OK; i++) {
        const moxi_tree *t = &m->trees[i];
        moxi_tree_spec spec;
        if (c->tree[i] == MOXI_NONE) continue;
        memset(&spec, 0, sizeof spec);
        spec.name = t->name.ptr;
        spec.name_len = t->name.len;
        spec.axis = c->axis[t->axis];
        spec.rooted = (t->flags & MOXI_TREE_ROOTED) != 0;
        spec.n_nodes = t->n_nodes;
        spec.length_array = spec.label_array = spec.support_array = MOXI_NONE;
        if (c->choosing && t->axis == c->chosen) rc = mx_c_prune(c, t, &spec);
        else if ((rc = mx_c_array(c, t->parent_array, &spec.parent_array)) == MOXI_OK && (rc = mx_c_array(c, t->length_array, &spec.length_array)) == MOXI_OK &&
                 (rc = mx_c_array(c, t->label_array, &spec.label_array)) == MOXI_OK)
            rc = mx_c_array(c, t->support_array, &spec.support_array);
        if (rc == MOXI_OK) rc = moxi_add_tree(w, &spec, NULL);
    }
    for (i = 0; i < m->n_hiers && rc == MOXI_OK; i++) {
        const moxi_hierarchy *h = &m->hiers[i];
        uint32_t *fields, *confidence, n_levels = 0;
        if (c->hier[i] == MOXI_NONE) continue;
        fields = (uint32_t *)mx_calloc(&w->al, (uint64_t)h->n_levels * 2, sizeof *fields);
        if (fields == NULL) return mx_c_nomem(c);
        confidence = fields + h->n_levels;
        for (k = 0; k < h->n_levels; k++) {
            const moxi_level *lv = &m->levels[h->first_level + k];
            if (c->field[lv->field] == MOXI_NONE) continue;
            fields[n_levels] = c->field[lv->field];
            confidence[n_levels++] = lv->confidence_field != MOXI_NONE ? c->field[lv->confidence_field] : MOXI_NONE;
        }
        rc = moxi_add_hierarchy(w, h->name.ptr, h->name.len, c->axis[h->axis], fields, confidence, n_levels, NULL);
        mx_free(&w->al, fields);
    }
    for (i = 0; i < m->n_attrs && rc == MOXI_OK; i++) {
        const moxi_attr *t = &m->attrs[i];
        const uint32_t *owners = t->owner_type == MOXI_OWNER_AXIS ? c->axis : t->owner_type == MOXI_OWNER_FIELD ? c->field : t->owner_type == MOXI_OWNER_MATRIX ? c->matrix
                                 : t->owner_type == MOXI_OWNER_TREE ? c->tree : t->owner_type == MOXI_OWNER_HIERARCHY ? c->hier : NULL;
        if (c->attr[i] == MOXI_NONE) continue;
        rc = mx_c_values(c, t->array, 0, NULL, 0, &a);
        if (rc == MOXI_OK) rc = mx_w_attr(w, t->owner_type, owners != NULL ? owners[t->owner] : 0, t->key.ptr, t->key.len, a, (t->flags & MOXI_ATTR_SCALAR) != 0);
    }
    return rc;
}

static int mx_c_run(mx_carry *c, const moxi_change *ch)
{
    const mx_model *m = c->m;
    moxi_writer *w = c->w;
    int rc;
    c->axis = mx_c_numbers(c, m->n_axes);
    c->field = mx_c_numbers(c, m->n_fields);
    c->matrix = mx_c_numbers(c, m->n_matrices);
    c->tree = mx_c_numbers(c, m->n_trees);
    c->hier = mx_c_numbers(c, m->n_hiers);
    c->attr = mx_c_numbers(c, m->n_attrs);
    c->array = mx_c_numbers(c, m->n_arrays);
    c->given = (uint8_t *)mx_calloc(&w->al, mx_bitmap_bytes(m->n_arrays), 1);
    c->sides = (mx_side(*)[2])mx_calloc(&w->al, m->n_matrices, sizeof *c->sides);
    if (c->axis == NULL || c->field == NULL || c->matrix == NULL || c->tree == NULL || c->hier == NULL || c->attr == NULL || c->array == NULL ||
        c->given == NULL || c->sides == NULL)
        return mx_c_nomem(c);
    if (m->n_arrays > 0) memset(c->array, 0xFF, (size_t)m->n_arrays * sizeof *c->array);
    if ((rc = mx_c_drop(c, ch)) != MOXI_OK) return rc;
    mx_c_number(c->axis, m->n_axes);
    mx_c_number(c->field, m->n_fields);
    mx_c_number(c->matrix, m->n_matrices);
    mx_c_number(c->tree, m->n_trees);
    mx_c_number(c->hier, m->n_hiers);
    if ((rc = mx_c_choose(c, ch)) != MOXI_OK) return rc;
    if ((rc = mx_c_arrays(c)) != MOXI_OK) return rc;
    if ((rc = mx_c_objects(c)) != MOXI_OK) return rc;
    if (c->from->held == NULL && !ch->same_file) {
        if (mx_reserve(&w->al, &w->parents, &w->c_parents, w->n_parents, w->n_parents + 1, sizeof *w->parents) != MOXI_OK) return mx_c_nomem(c);
        moxi_sha256_text(c->from->info.sha256, w->parents[w->n_parents++]);
    }
    return MOXI_OK;
}

int moxi_add_dataset(moxi_writer *w, moxi_file *from, const moxi_change *change)
{
    static const moxi_change none = {NULL, 0, 0, NULL, 0, 0, 0};
    mx_carry c;
    uint32_t i;
    int rc = mx_w_ready(w);
    if (rc != MOXI_OK) return rc;
    if (from == NULL) return mx_w_fail(w, MOXI_E_ARG, "NULL argument");
    if (change != NULL && change->drop == NULL && change->n_drop > 0) return mx_w_fail(w, MOXI_E_ARG, "the list of objects to leave out is NULL");
    if (w->n_arrays + w->n_axes + w->n_fields + w->n_matrices + w->n_trees + w->n_hiers + w->n_attrs > 0)
        return mx_w_fail(w, MOXI_E_ARG, "a dataset can only be added to a writer that has nothing yet");
    memset(&c, 0, sizeof c);
    c.w = w;
    c.from = from;
    c.m = &from->m;
    c.load = change != NULL && change->load;
    mx_begin(&c.call, from);
    c.call.al = &w->al; /* what is read becomes the writer's */
    rc = mx_c_run(&c, change != NULL ? change : &none);
    mx_end(from, &c.call, MOXI_OK);
    if (from->max_block < w->max_block) w->max_block = from->max_block;
    for (i = 0; i < c.m->n_matrices && c.sides != NULL; i++) {
        mx_free(&w->al, c.sides[i][0].pick);
        mx_free(&w->al, c.sides[i][0].map);
        mx_free(&w->al, c.sides[i][1].pick);
        mx_free(&w->al, c.sides[i][1].map);
    }
    mx_free(&w->al, c.sides);
    mx_free(&w->al, c.axis);
    mx_free(&w->al, c.field);
    mx_free(&w->al, c.matrix);
    mx_free(&w->al, c.tree);
    mx_free(&w->al, c.hier);
    mx_free(&w->al, c.attr);
    mx_free(&w->al, c.array);
    mx_free(&w->al, c.given);
    mx_free(&w->al, c.pick);
    mx_free(&w->al, c.moved);
    if (rc != MOXI_OK && !w->broken) w->broken = 1, w->failed = rc;
    return rc;
}

#ifndef MOXI_NO_STDIO
/* Adds a step that read `from`: the hash of that file comes first in its inputs, and then what the
 * caller lists, each hash once. */
static int mx_w_step_from(moxi_writer *w, moxi_file *from, const moxi_step *step)
{
    moxi_step s = *step;
    char own[65];
    const char **all;
    uint32_t i, k, n = 0;
    int rc;
    if (s.inputs == NULL && s.n_inputs > 0) return moxi_add_step(w, step); /* which refuses it */
    all = (const char **)mx_calloc(&w->al, (uint64_t)s.n_inputs + 1, sizeof *all);
    if (all == NULL) return mx_w_nomem(w);
    moxi_sha256_text(from->info.sha256, own);
    all[n++] = own;
    for (i = 0; i < s.n_inputs; i++) {
        for (k = 0; k < n && s.inputs[i] != NULL && (all[k] == NULL || strcmp(all[k], s.inputs[i]) != 0); k++) {}
        if (k == n || s.inputs[i] == NULL) all[n++] = s.inputs[i];
    }
    s.inputs = all;
    s.n_inputs = n;
    rc = moxi_add_step(w, &s);
    mx_free(&w->al, (void *)all);
    return rc;
}

int moxi_add_file(moxi_writer *w, const char *path, const moxi_step *step)
{
    moxi_file *old = NULL, *with_step = NULL;
    moxi_writer *made = NULL;
    moxi_open_options oo;
    moxi_writer_options wo;
    char err[MX_ERRLEN] = "";
    int rc = mx_w_ready(w);
    if (rc != MOXI_OK) return rc;
    if (path == NULL) return mx_w_fail(w, MOXI_E_ARG, "NULL argument");
    memset(&oo, 0, sizeof oo);
    oo.allocator = w->al;
    oo.max_block_size = oo.max_total_size = UINT64_MAX; /* it is the caller's own file */
    oo.errbuf = err;
    oo.errbuf_size = sizeof err;
    if ((rc = moxi_open_path(path, &oo, &old)) == MOXI_OK && step != NULL) {
        /* the history of a writer of files is on disk already, so it gets its row before that */
        moxi_writer_options_init(&wo);
        wo.allocator = w->al;
        wo.errbuf = err;
        wo.errbuf_size = sizeof err;
        rc = moxi_writer_open_dataset(&wo, &made);
        if (rc == MOXI_OK && (rc = moxi_add_dataset(made, old, NULL)) == MOXI_OK && (rc = mx_w_step_from(made, old, step)) == MOXI_OK)
            rc = moxi_writer_finish_dataset(made, &with_step);
        if (rc != MOXI_OK && made != NULL) snprintf(err, sizeof err, "%.*s", mx_cut(made->err.msg, 250), made->err.msg);
        moxi_writer_close(made);
    }
    if (rc != MOXI_OK) {
        const int why = errno;
        mx_w_fail(w, rc, "%s", err);
        if (!w->broken) w->broken = 1, w->failed = rc;
        moxi_close(old);
        errno = why;
        return rc;
    }
    rc = moxi_add_dataset(w, with_step != NULL ? with_step : old, NULL);
    moxi_close(with_step);
    moxi_close(old);
    return rc;
}
#endif

#endif /* MOXI_NO_WRITER */
