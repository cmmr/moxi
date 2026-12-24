/*
 * moxi_r_write.c - writes moxi files for the R package 'moxi'.
 *
 * R code prepares plain vectors, decides on the stored type of each and
 * calls the routines below in the order the format needs. The open writer
 * is an external pointer: it is closed by moxi_r_writer_close, or by the
 * garbage collector. Working memory comes from R_alloc, so an R error at any
 * point leaks nothing.
 *
 * Numbers of records are integers that count from 0; NA stands for "none".
 *
 * SPDX-License-Identifier: MIT
 */
#define R_NO_REMAP

#include "moxi.h"

#include <R.h>
#include <Rinternals.h>
#include <R_ext/Utils.h>

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "moxi_r_write.h"

typedef struct mxw {
    moxi_writer *w;
    uint64_t chunk_entries;
} mxw;

/* ---- the writer handle ----------------------------------------------------- */

static void mxw_finalize(SEXP ptr)
{
    mxw *h = (mxw *)R_ExternalPtrAddr(ptr);
    if (h == NULL) return;
    R_ClearExternalPtr(ptr);
    if (h->w != NULL) moxi_writer_close(h->w);
    free(h);
}

static mxw *mxw_get(SEXP ptr)
{
    mxw *h = TYPEOF(ptr) == EXTPTRSXP ? (mxw *)R_ExternalPtrAddr(ptr) : NULL;
    if (h == NULL || h->w == NULL) Rf_error("the writer is closed");
    return h;
}

static void mxw_check(const mxw *h, int rc)
{
    if (rc != MOXI_OK) Rf_error("%s", moxi_writer_errmsg(h->w));
}

static uint32_t mxw_no(SEXP x)
{
    int v = Rf_asInteger(x);
    return v == NA_INTEGER || v < 0 ? MOXI_NONE : (uint32_t)v;
}

static const char *mxw_text(SEXP x)
{
    if (TYPEOF(x) != STRSXP || XLENGTH(x) != 1 || STRING_ELT(x, 0) == NA_STRING) Rf_error("a name must be one string");
    return Rf_translateCharUTF8(STRING_ELT(x, 0));
}

/* A file name for the library, which wants UTF-8 on Windows and elsewhere the
 * bytes of the name. */
static const char *mxw_path(SEXP path)
{
    const char *p;
    if (TYPEOF(path) != STRSXP || XLENGTH(path) != 1 || STRING_ELT(path, 0) == NA_STRING)
        Rf_error("the file name must be one string");
#ifdef _WIN32
    p = Rf_translateCharUTF8(STRING_ELT(path, 0));
    if (p[0] == '~') { /* only R can expand it, in the encoding of the session */
        SEXP full = PROTECT(Rf_mkChar(R_ExpandFileName(Rf_translateChar(STRING_ELT(path, 0)))));
        const char *u = Rf_translateCharUTF8(full);
        char *copy = R_alloc(strlen(u) + 1, 1);
        p = strcpy(copy, u);
        UNPROTECT(1);
    }
    return p;
#else
    p = R_ExpandFileName(Rf_translateChar(STRING_ELT(path, 0)));
    return p;
#endif
}

/* The file gets its name when moxi_r_writer_finish succeeds, and until then
 * stands next to it under a temporary one. With `validate`, it is checked
 * before that. */
SEXP moxi_r_writer_open(SEXP path, SEXP level, SEXP chunk_entries, SEXP any_key, SEXP validate)
{
    SEXP ptr = PROTECT(R_MakeExternalPtr(NULL, R_NilValue, R_NilValue));
    moxi_writer_options o;
    const char *p;
    double chunk = Rf_asReal(chunk_entries);
    int lv = Rf_asInteger(level);
    mxw *h;
    int rc;
    p = mxw_path(path);
    moxi_writer_options_init(&o);
    if (lv == NA_INTEGER) o.codec = MOXI_CODEC_NONE;
    else o.level = lv;
    o.allow_unregistered_keys = Rf_asLogical(any_key) == TRUE;
    o.validate = Rf_asLogical(validate) == TRUE;
    R_RegisterCFinalizerEx(ptr, mxw_finalize, TRUE);
    h = (mxw *)calloc(1, sizeof *h);
    if (h == NULL) Rf_error("out of memory");
    R_SetExternalPtrAddr(ptr, h);
    h->chunk_entries = chunk >= 1.0 && chunk < 9e15 ? (uint64_t)chunk : (uint64_t)1 << 22;
    o.chunk_entries = h->chunk_entries;
    rc = moxi_writer_open_path(p, &o, &h->w);
    if (rc != MOXI_OK) {
        h->w = NULL;
        Rf_error("cannot create '%s': %s", p, moxi_strerror(rc));
    }
    UNPROTECT(1);
    return ptr;
}

SEXP moxi_r_writer_close(SEXP ptr)
{
    if (TYPEOF(ptr) == EXTPTRSXP) mxw_finalize(ptr);
    return R_NilValue;
}

/* Sets file_written (microseconds) and file_writer, finishes the file and
 * returns its hash as text. */
SEXP moxi_r_writer_finish(SEXP ptr, SEXP written, SEXP program)
{
    mxw *h = mxw_get(ptr);
    uint8_t sha[32];
    char text[65];
    mxw_check(h, moxi_set_file_written(h->w, (int64_t)Rf_asReal(written)));
    mxw_check(h, moxi_set_file_writer(h->w, mxw_text(program)));
    mxw_check(h, moxi_writer_finish(h->w));
    mxw_check(h, moxi_writer_sha256(h->w, sha));
    moxi_sha256_text(sha, text);
    return Rf_mkString(text);
}

SEXP moxi_r_library_version(void) { return Rf_mkString(MOXI_LIBRARY_VERSION); }

/* ---- numbers ---------------------------------------------------------------- */

/* Element i of a logical, integer or double vector. Returns 0 when it is
 * missing. */
typedef struct mxw_src {
    const int *i;
    const double *d;
} mxw_src;

static mxw_src mxw_source(SEXP x)
{
    mxw_src s = {NULL, NULL};
    switch (TYPEOF(x)) {
    case LGLSXP: s.i = LOGICAL(x); break;
    case INTSXP: s.i = INTEGER(x); break;
    case REALSXP: s.d = REAL(x); break;
    default: Rf_error("expected a logical, integer or double vector");
    }
    return s;
}

static int mxw_value(const mxw_src *s, R_xlen_t i, double *v)
{
    if (s->d != NULL) {
        *v = s->d[i];
        return !R_IsNA(*v);
    }
    *v = (double)s->i[i];
    return s->i[i] != NA_INTEGER;
}

static int mxw_neg_zero(double v) { return v == 0.0 && signbit(v) != 0; }

static unsigned mxw_width(uint8_t type)
{
    switch (type) {
    case MOXI_INT16: case MOXI_UINT16: return 2;
    case MOXI_INT32: case MOXI_UINT32: case MOXI_FLOAT32: return 4;
    case MOXI_INT64: case MOXI_UINT64: case MOXI_FLOAT64: return 8;
    default: return 1;
    }
}

/* Does the type hold this value exactly? */
static int mxw_fits(uint8_t type, double v)
{
    double lo, hi;
    switch (type) {
    case MOXI_BOOL: return v == 1.0 || (v == 0.0 && !mxw_neg_zero(v));
    case MOXI_INT8: lo = -128.0; hi = 127.0; break;
    case MOXI_INT16: lo = -32768.0; hi = 32767.0; break;
    case MOXI_INT32: lo = -2147483648.0; hi = 2147483647.0; break;
    case MOXI_INT64: lo = -9223372036854775808.0; hi = 9223372036854774784.0; break; /* the doubles next to the limits */
    case MOXI_UINT8: lo = 0.0; hi = 255.0; break;
    case MOXI_UINT16: lo = 0.0; hi = 65535.0; break;
    case MOXI_UINT32: lo = 0.0; hi = 4294967295.0; break;
    case MOXI_UINT64: lo = 0.0; hi = 18446744073709549568.0; break;
    case MOXI_FLOAT32:
        if (v != v || v > DBL_MAX || v < -DBL_MAX) return 1;
        return fabs(v) <= (double)FLT_MAX && (double)(float)v == v;
    case MOXI_FLOAT64: return 1;
    default: return 0;
    }
    return v >= lo && v <= hi && v == floor(v) && !mxw_neg_zero(v);
}

/* Stores v as element i of a zeroed buffer. */
static void mxw_put(void *buf, uint8_t type, uint64_t i, double v)
{
    switch (type) {
    case MOXI_BOOL: if (v != 0.0) ((uint8_t *)buf)[i >> 3] |= (uint8_t)(1u << (i & 7)); break;
    case MOXI_INT8: ((int8_t *)buf)[i] = (int8_t)v; break;
    case MOXI_INT16: ((int16_t *)buf)[i] = (int16_t)v; break;
    case MOXI_INT32: ((int32_t *)buf)[i] = (int32_t)v; break;
    case MOXI_INT64: ((int64_t *)buf)[i] = (int64_t)v; break;
    case MOXI_UINT8: ((uint8_t *)buf)[i] = (uint8_t)v; break;
    case MOXI_UINT16: ((uint16_t *)buf)[i] = (uint16_t)v; break;
    case MOXI_UINT32: ((uint32_t *)buf)[i] = (uint32_t)v; break;
    case MOXI_UINT64: ((uint64_t *)buf)[i] = (uint64_t)v; break;
    case MOXI_FLOAT32: ((float *)buf)[i] = (float)v; break;
    default: ((double *)buf)[i] = v; break;
    }
}

/* A zeroed buffer from R_alloc, aligned for doubles. */
static void *mxw_zeroed(uint64_t n, size_t size)
{
    void *p;
    if (n > (uint64_t)R_XLEN_T_MAX / size) Rf_error("the data are too large");
    p = R_alloc((size_t)(n > 0 ? n : 1), (int)size);
    memset(p, 0, (size_t)(n > 0 ? n : 1) * size);
    return p;
}

static void *mxw_buffer(uint8_t type, uint64_t n)
{
    return type == MOXI_BOOL ? mxw_zeroed(n / 8 + 1, 1) : mxw_zeroed(n, mxw_width(type));
}

static uint8_t mxw_type(SEXP type)
{
    int t = Rf_asInteger(type);
    if (t == NA_INTEGER || t < MOXI_BOOL || t > MOXI_LIST) Rf_error("unknown type");
    return (uint8_t)t;
}

/* Can the vector x be stored as this type with nothing lost? Integer vectors
 * go to integer types and logical vectors to bool only, so that reading the
 * file gives back the same kind of vector. */
SEXP moxi_r_fits(SEXP x, SEXP type)
{
    uint8_t t = mxw_type(type);
    R_xlen_t i, n = XLENGTH(x);
    mxw_src s;
    double v;
    if (TYPEOF(x) == LGLSXP) return Rf_ScalarLogical(t == MOXI_BOOL);
    if (TYPEOF(x) == STRSXP) return Rf_ScalarLogical(t == MOXI_STRING);
    if (TYPEOF(x) == VECSXP) return Rf_ScalarLogical(t == MOXI_LIST);
    if (t == MOXI_BOOL || t > MOXI_FLOAT64 || (TYPEOF(x) == INTSXP && t >= MOXI_FLOAT32)) return Rf_ScalarLogical(0);
    s = mxw_source(x);
    for (i = 0; i < n; i++)
        if (mxw_value(&s, i, &v) && !mxw_fits(t, v)) return Rf_ScalarLogical(0);
    return Rf_ScalarLogical(1);
}

/* The type the writer picks for a vector when none is asked for: bool for
 * logical, the narrowest integer type for integer. Doubles are float64
 * unless `whole` is set and all of them are whole numbers (spec 10.2). */
SEXP moxi_r_auto_type(SEXP x, SEXP whole)
{
    R_xlen_t i, n = XLENGTH(x), present = 0;
    mxw_src s;
    double v, lo = 0.0, hi = 0.0;
    int t;
    if (TYPEOF(x) == LGLSXP) return Rf_ScalarInteger(MOXI_BOOL);
    if (TYPEOF(x) == STRSXP) return Rf_ScalarInteger(MOXI_STRING);
    if (TYPEOF(x) == REALSXP && Rf_asLogical(whole) != TRUE) return Rf_ScalarInteger(MOXI_FLOAT64);
    s = mxw_source(x);
    for (i = 0; i < n; i++) {
        if (!mxw_value(&s, i, &v)) continue;
        present++;
        if (s.d != NULL && !mxw_fits(v < 0.0 ? MOXI_INT64 : MOXI_UINT64, v)) return Rf_ScalarInteger(MOXI_FLOAT64);
        if (v < lo) lo = v;
        if (v > hi) hi = v;
    }
    if (s.d != NULL && n > 0 && present == 0) return Rf_ScalarInteger(MOXI_FLOAT64);
    if (lo < 0.0) {
        for (t = MOXI_INT8; t <= MOXI_INT64; t++)
            if (mxw_fits((uint8_t)t, lo) && mxw_fits((uint8_t)t, hi)) return Rf_ScalarInteger(t);
    } else {
        for (t = MOXI_UINT8; t <= MOXI_UINT64; t++)
            if (mxw_fits((uint8_t)t, hi)) return Rf_ScalarInteger(t);
    }
    return Rf_ScalarInteger(MOXI_FLOAT64);
}

/* The nearest float32 values, as doubles. */
SEXP moxi_r_as_float32(SEXP x)
{
    R_xlen_t i, n = XLENGTH(x);
    SEXP out = PROTECT(Rf_duplicate(x));
    double *d;
    if (TYPEOF(x) != REALSXP) Rf_error("expected a double vector");
    d = REAL(out);
    for (i = 0; i < n; i++) {
        if (ISNAN(d[i]) || !R_FINITE(d[i])) continue;
        if (fabs(d[i]) > (double)FLT_MAX) Rf_error("a value is too large for float32");
        d[i] = (double)(float)d[i];
    }
    UNPROTECT(1);
    return out;
}

/* ---- arrays ------------------------------------------------------------------ */

/* Adds one array and returns its number.
 *   x        character for strings; the length of each element, NA when it is
 *            missing, for lists; otherwise a logical, integer or double
 *            vector that fits the type. Codes and refs count from 0 here.
 *   child    number of the array of levels or list elements, or NA
 *   axis     axis number for refs */
SEXP moxi_r_add_array(SEXP ptr, SEXP x, SEXP type, SEXP logical, SEXP ordered, SEXP child, SEXP axis)
{
    mxw *h = mxw_get(ptr);
    R_xlen_t i, n = XLENGTH(x);
    moxi_array_spec a;
    uint8_t *valid;
    uint32_t no;
    mxw_src s;
    int missing = 0;
    double v;

    if (TYPEOF(x) == STRSXP) {
        const char **strs = (const char **)mxw_zeroed((uint64_t)n, sizeof *strs);
        for (i = 0; i < n; i++)
            strs[i] = STRING_ELT(x, i) == NA_STRING ? NULL : Rf_translateCharUTF8(STRING_ELT(x, i));
        mxw_check(h, moxi_add_strings(h->w, strs, NULL, (uint64_t)n, &no));
        return Rf_ScalarInteger((int)no);
    }

    memset(&a, 0, sizeof a);
    a.type = mxw_type(type);
    a.logical = (uint8_t)Rf_asInteger(logical);
    a.flags = Rf_asLogical(ordered) == TRUE ? MOXI_ARRAY_ORDERED : 0;
    a.child_array = mxw_no(child);
    a.logical_param = a.logical == MOXI_L_REF ? mxw_no(axis) : 0;
    a.length = (uint64_t)n;
    if (a.type == MOXI_STRING) Rf_error("a string array needs a character vector");
    s = mxw_source(x);
    valid = (uint8_t *)mxw_zeroed((uint64_t)n / 8 + 1, 1);
    if (a.type == MOXI_LIST) {
        uint64_t *off = (uint64_t *)mxw_zeroed((uint64_t)n + 1, sizeof *off);
        for (i = 0; i < n; i++) {
            off[i + 1] = off[i];
            if (mxw_value(&s, i, &v)) {
                off[i + 1] += (uint64_t)v;
                valid[i >> 3] |= (uint8_t)(1u << (i & 7));
            } else missing = 1;
        }
        a.data = off;
    } else {
        void *buf = mxw_buffer(a.type, (uint64_t)n);
        for (i = 0; i < n; i++) {
            if (!mxw_value(&s, i, &v)) {
                missing = 1;
                continue;
            }
            if (!mxw_fits(a.type, v)) Rf_error("element %.0f does not fit the stored type", (double)i + 1.0);
            mxw_put(buf, a.type, (uint64_t)i, v);
            valid[i >> 3] |= (uint8_t)(1u << (i & 7));
        }
        a.data = buf;
    }
    a.validity = missing ? valid : NULL;
    mxw_check(h, moxi_add_array(h->w, &a, &no));
    return Rf_ScalarInteger((int)no);
}

/* ---- objects ------------------------------------------------------------------- */

SEXP moxi_r_add_axis(SEXP ptr, SEXP name, SEXP role, SEXP ids)
{
    mxw *h = mxw_get(ptr);
    const char *nm = mxw_text(name);
    uint32_t no;
    mxw_check(h, moxi_add_axis(h->w, nm, strlen(nm), (uint8_t)Rf_asInteger(role), mxw_no(ids), &no));
    return Rf_ScalarInteger((int)no);
}

SEXP moxi_r_add_field(SEXP ptr, SEXP owner_type, SEXP owner, SEXP name, SEXP array, SEXP reason)
{
    mxw *h = mxw_get(ptr);
    const char *nm = mxw_text(name);
    uint32_t no;
    mxw_check(h, moxi_add_field(h->w, (uint8_t)Rf_asInteger(owner_type), mxw_no(owner), nm, strlen(nm), mxw_no(array),
                                mxw_no(reason), &no));
    return Rf_ScalarInteger((int)no);
}

SEXP moxi_r_add_attr(SEXP ptr, SEXP owner_type, SEXP owner, SEXP key, SEXP array, SEXP scalar)
{
    mxw *h = mxw_get(ptr);
    const char *nm = mxw_text(key);
    mxw_check(h, moxi_add_attr(h->w, (uint8_t)Rf_asInteger(owner_type), mxw_no(owner), nm, strlen(nm), mxw_no(array),
                               Rf_asLogical(scalar) == TRUE));
    return R_NilValue;
}

/* arrays: the numbers of the parent, length, label and support arrays. */
SEXP moxi_r_add_tree(SEXP ptr, SEXP name, SEXP axis, SEXP rooted, SEXP n_nodes, SEXP arrays)
{
    mxw *h = mxw_get(ptr);
    moxi_tree_spec t;
    uint32_t no, a[4];
    int i;
    if (TYPEOF(arrays) != INTSXP || XLENGTH(arrays) != 4) Rf_error("arrays must hold four integers");
    for (i = 0; i < 4; i++) a[i] = INTEGER(arrays)[i] == NA_INTEGER ? MOXI_NONE : (uint32_t)INTEGER(arrays)[i];
    memset(&t, 0, sizeof t);
    t.name = mxw_text(name);
    t.name_len = strlen(t.name);
    t.axis = mxw_no(axis);
    t.rooted = Rf_asLogical(rooted) == TRUE;
    t.n_nodes = (uint64_t)Rf_asReal(n_nodes);
    t.parent_array = a[0];
    t.length_array = a[1];
    t.label_array = a[2];
    t.support_array = a[3];
    mxw_check(h, moxi_add_tree(h->w, &t, &no));
    return Rf_ScalarInteger((int)no);
}

SEXP moxi_r_add_hierarchy(SEXP ptr, SEXP name, SEXP axis, SEXP fields, SEXP confidence)
{
    mxw *h = mxw_get(ptr);
    const char *nm = mxw_text(name);
    R_xlen_t i, n = XLENGTH(fields);
    uint32_t no, *f, *c;
    if (TYPEOF(fields) != INTSXP || TYPEOF(confidence) != INTSXP || XLENGTH(confidence) != n || n > INT_MAX)
        Rf_error("fields and confidence must be integers of one length");
    f = (uint32_t *)mxw_zeroed((uint64_t)n, sizeof *f);
    c = (uint32_t *)mxw_zeroed((uint64_t)n, sizeof *c);
    for (i = 0; i < n; i++) {
        f[i] = INTEGER(fields)[i] == NA_INTEGER ? MOXI_NONE : (uint32_t)INTEGER(fields)[i];
        c[i] = INTEGER(confidence)[i] == NA_INTEGER ? MOXI_NONE : (uint32_t)INTEGER(confidence)[i];
    }
    mxw_check(h, moxi_add_hierarchy(h->w, nm, strlen(nm), mxw_no(axis), f, c, (uint32_t)n, &no));
    return Rf_ScalarInteger((int)no);
}

/* ---- matrices -------------------------------------------------------------------- */

static uint32_t mxw_add_raw(mxw *h, uint8_t type, uint64_t n, const uint8_t *valid, const void *data)
{
    moxi_array_spec a;
    uint32_t no = MOXI_NONE;
    memset(&a, 0, sizeof a);
    a.type = type;
    a.child_array = MOXI_NONE;
    a.length = n;
    a.validity = valid;
    a.data = data;
    mxw_check(h, moxi_add_array(h->w, &a, &no));
    return no;
}

/* Cells before row r of a stored lower triangle. */
static uint64_t mxw_triangle(uint64_t r) { return r % 2 == 0 ? r / 2 * (r + 1) : (r + 1) / 2 * r; }

/* Adds a whole matrix with the given type of values. The layout follows spec
 * 10.2 and the chunks 10.3, as in moxi_write_matrix_dense; this function is
 * used instead because it also writes bool, float32 and any integer width,
 * and needs no second copy of the matrix.
 *
 *   axes      integer(4): row axis, column axis, row map array, column map
 *             array
 *   dim       integer(2)
 *   x, p, j   p and j NULL: x holds the cells column by column, as an R
 *             matrix does. Otherwise compressed rows: row r owns entries
 *             p[r] .. p[r+1]-1 of j (columns from 0, increasing) and x. */
SEXP moxi_r_add_matrix(SEXP ptr, SEXP name, SEXP axes, SEXP dim, SEXP symmetric, SEXP type, SEXP x, SEXP p, SEXP j)
{
    mxw *h = mxw_get(ptr);
    moxi_matrix_spec ms;
    const uint8_t t = mxw_type(type);
    const int csr = p != R_NilValue, sym = Rf_asLogical(symmetric) == TRUE;
    const mxw_src s = mxw_source(x);
    const unsigned es = mxw_width(t);
    uint64_t nr, nc, r, c, r0, r1, n_sparse = 0, n_dense;
    uint64_t *count;
    R_xlen_t k;
    uint32_t mno;
    int sparse, i, ok;
    double v;
    const int *cols = NULL;
    const double *start = NULL;

    if (TYPEOF(axes) != INTSXP || XLENGTH(axes) != 4 || TYPEOF(dim) != INTSXP || XLENGTH(dim) != 2 ||
        INTEGER(dim)[0] < 0 || INTEGER(dim)[1] < 0 || t > MOXI_FLOAT64)
        Rf_error("invalid matrix description");
    nr = (uint64_t)INTEGER(dim)[0];
    nc = (uint64_t)INTEGER(dim)[1];
    if (sym && nr != nc) Rf_error("a symmetric matrix must be square");
    if (csr) {
        if (TYPEOF(p) != REALSXP || TYPEOF(j) != INTSXP || (uint64_t)XLENGTH(p) != nr + 1 || XLENGTH(j) != XLENGTH(x) ||
            REAL(p)[0] != 0.0 || REAL(p)[nr] != (double)XLENGTH(x))
            Rf_error("invalid sparse matrix");
        start = REAL(p);
        cols = INTEGER(j);
        for (r = 0; r < nr; r++) {
            if (!(start[r] <= start[r + 1])) Rf_error("invalid sparse matrix");
            for (k = (R_xlen_t)start[r]; k < (R_xlen_t)start[r + 1]; k++)
                if (cols[k] < 0 || (uint64_t)cols[k] >= nc || (k > (R_xlen_t)start[r] && cols[k] <= cols[k - 1]))
                    Rf_error("invalid sparse matrix");
        }
    } else if ((double)XLENGTH(x) != (double)nr * (double)nc) {
        Rf_error("invalid matrix");
    }
    memset(&ms, 0, sizeof ms);
    ms.name = mxw_text(name);
    ms.name_len = strlen(ms.name);
    for (i = 0; i < 4; i++) {
        uint32_t no = INTEGER(axes)[i] == NA_INTEGER ? MOXI_NONE : (uint32_t)INTEGER(axes)[i];
        if (i == 0) ms.row_axis = no;
        else if (i == 1) ms.col_axis = no;
        else if (i == 2) ms.row_map = no;
        else ms.col_map = no;
    }
    ms.n_rows = nr;
    ms.n_cols = nc;
    ms.symmetric = sym;

    /* Entries of each row under the sparse layout: missing or not zero. */
    count = (uint64_t *)mxw_zeroed(nr, sizeof *count);
    if (csr) {
        for (r = 0; r < nr; r++)
            for (k = (R_xlen_t)start[r]; k < (R_xlen_t)start[r + 1] && !(sym && (uint64_t)cols[k] > r); k++) {
                ok = mxw_value(&s, k, &v);
                if (ok && !mxw_fits(t, v)) Rf_error("a cell does not fit the type of the matrix");
                if (!ok || v != 0.0) count[r]++;
            }
    } else {
        for (c = 0; c < nc; c++)
            for (r = sym ? c : 0; r < nr; r++) {
                ok = mxw_value(&s, (R_xlen_t)(c * nr + r), &v);
                if (ok && !mxw_fits(t, v)) Rf_error("a cell does not fit the type of the matrix");
                if (!ok || v != 0.0) count[r]++;
            }
    }
    for (r = 0; r < nr; r++) n_sparse += count[r];
    n_dense = sym ? mxw_triangle(nr) : nr * nc; /* both sides are below 2^31 */
    sparse = (double)n_sparse * (es + 4) + 8.0 * ((double)nr + 1.0) < (double)n_dense * es;
    mxw_check(h, moxi_begin_matrix(h->w, &ms, t, sparse ? MOXI_LAYOUT_SPARSE : MOXI_LAYOUT_DENSE, &mno));

    for (r0 = 0; r0 < nr; r0 = r1) {
        const void *vmax = vmaxget();
        uint64_t n = 0, base = sym ? mxw_triangle(r0) : r0 * nc, *off;
        uint32_t *idx = NULL, va, ia = MOXI_NONE, oa = MOXI_NONE;
        uint8_t *valid;
        void *buf;
        int missing = 0;
        for (r1 = r0; r1 < nr; r1++) {
            uint64_t add = sparse ? count[r1] : sym ? r1 + 1 : nc;
            if (r1 > r0 && n + add > h->chunk_entries) break;
            n += add;
        }
        off = (uint64_t *)mxw_zeroed(r1 - r0 + 1, sizeof *off);
        if (sparse) idx = (uint32_t *)mxw_zeroed(n, sizeof *idx);
        buf = mxw_buffer(t, n);
        valid = (uint8_t *)mxw_zeroed(n / 8 + 1, 1);
        if (!sparse) memset(valid, 0xFF, (size_t)(n / 8 + 1));
        if (sparse) /* off[i] is where row r0 + i - 1 goes next; it ends as that row's end */
            for (r = r0 + 1; r < r1; r++) off[r - r0 + 1] = off[r - r0] + count[r - 1];

#define MXW_CELL(R, C, K)                                                                \
    do {                                                                                 \
        uint64_t at_;                                                                    \
        ok = mxw_value(&s, (K), &v);                                                     \
        if (sparse) {                                                                    \
            if (ok && v == 0.0) break;                                                   \
            at_ = off[(R) - r0 + 1]++;                                                   \
            idx[at_] = (uint32_t)(C);                                                    \
            if (ok) valid[at_ >> 3] |= (uint8_t)(1u << (at_ & 7));                       \
        } else {                                                                         \
            at_ = (sym ? mxw_triangle(R) : (R) * nc) - base + (C);                       \
            if (!ok) valid[at_ >> 3] &= (uint8_t)~(1u << (at_ & 7));                     \
        }                                                                                \
        if (ok) mxw_put(buf, t, at_, v);                                                 \
        else missing = 1;                                                                \
    } while (0)

        if (csr) {
            for (r = r0; r < r1; r++)
                for (k = (R_xlen_t)start[r]; k < (R_xlen_t)start[r + 1] && !(sym && (uint64_t)cols[k] > r); k++)
                    MXW_CELL(r, (uint64_t)cols[k], k);
        } else {
            for (c = 0; c < nc; c++)
                for (r = sym && c > r0 ? c : r0; r < r1; r++) MXW_CELL(r, c, (R_xlen_t)(c * nr + r));
        }
        /* Every entry of a sparse bool matrix is true, so its values say
         * nothing unless some are missing (spec 10.3). */
        va = sparse && t == MOXI_BOOL && !missing ? MOXI_NONE : mxw_add_raw(h, t, n, missing ? valid : NULL, buf);
        if (sparse) {
            ia = mxw_add_raw(h, MOXI_UINT32, n, NULL, idx);
            oa = mxw_add_raw(h, MOXI_UINT64, r1 - r0 + 1, NULL, off);
        }
        mxw_check(h, moxi_add_chunk(h->w, mno, r1 - r0, va, ia, oa));
        vmaxset(vmax);
        R_CheckUserInterrupt();
    }
    return Rf_ScalarInteger((int)mno);
}
