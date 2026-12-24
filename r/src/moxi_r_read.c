/*
 * moxi_r_read.c - reads moxi files into plain R lists.
 *
 * This file is self-contained: it needs only moxi.h (moxi.c and a zstd
 * decoder at link time) and the R API, and it compiles with
 * -DMOXI_NO_WRITER. Packages other than 'moxi' may copy it unchanged. It
 * does not register its routines; each package does that in its own init.c:
 *
 *     SEXP moxi_r_directory(SEXP path, SEXP verify, SEXP arrays);   3 args
 *     SEXP moxi_r_matrix(SEXP path, SEXP number, SEXP form);        3 args
 *     SEXP moxi_r_validate(SEXP path);                              1 arg
 *
 * ==========================================================================
 *  Interface
 * ==========================================================================
 *
 * Conventions
 *   - `path` is one string. A file that cannot be read raises an R error.
 *   - Numbers of records (axes, fields, matrices) are kept as stored: they
 *     count from 0, and NA stands for "none". To index one of the lists
 *     below, add 1.
 *   - Numbers of entries (refs, maps, tree nodes) count from 1.
 *   - "count" below is a double, since it may exceed 2^31.
 *   - Text is marked as UTF-8.
 *   - Members that do not apply are present and NULL.
 *
 * moxi_r_directory(path, verify, arrays)
 *   Everything in the file except the cells of the matrices.
 *   verify   TRUE checks every rule of the format and the hash of the file
 *            before anything is read (moxi_validate).
 *   arrays   what to decode: 0 = attributes only, 1 = also identifiers and
 *            maps, 2 = also field values, reasons and tree arrays. Members
 *            that are left out are NULL.
 *   Returns a list:
 *     version         integer(2): major, minor
 *     sha256          string: the hash of the file, 64 hexadecimal digits
 *     file_size       count, in bytes
 *     default_matrix  integer: number of the matrix to use when none is
 *                     named (spec 15.1), or NA when the caller must name one
 *     axes            list, one element per axis:
 *       name          string
 *       role          "sample", "feature" or "other"
 *       length        count
 *       ids           character vector
 *     fields          list, one element per field, sorted by owner:
 *       name          string
 *       owner_type    "axis", "matrix_rows", "matrix_cols" or "history"
 *       owner         integer: number of the axis or matrix; 0 for history
 *       type          see "Types"
 *       logical       see "Types"
 *       values        vector, see "Values"
 *       reason        factor of the same length: why a value is missing; or
 *                     NULL when the field has no reasons
 *       reason_type   string: physical type of the reasons, or NA
 *     matrices        list, one element per matrix:
 *       name          string
 *       row_axis      integer: axis number
 *       col_axis      integer: axis number
 *       row_map       entry of row_axis for each row, from 1; NULL when row i
 *                     is entry i of the axis
 *       col_map       the same for columns
 *       has_row_map   logical: does the file have a row map?
 *       has_col_map   logical
 *       n_rows        count
 *       n_cols        count
 *       n_stored      count of stored entries
 *       type          string: physical type of the values
 *       layout        "dense" or "sparse"
 *       symmetric     logical
 *       n_chunks      count
 *     trees           list, one element per tree. Nodes 1 .. n are the
 *                     entries of the axis; the internal nodes follow; the
 *                     last node is the root.
 *       name          string
 *       axis          integer: axis number
 *       rooted        logical
 *       n_nodes       count
 *       parent        node number of each node's parent, always larger than
 *                     the node's own; NA for the root and for axis entries
 *                     that are not in the tree
 *       length        double, one per node, or NULL
 *       label         character, one per internal node, or NULL
 *       support       double, one per internal node, or NULL
 *     hierarchies     list, one element per hierarchy:
 *       name          string
 *       axis          integer: axis number
 *       fields        integer: field numbers, broadest level first
 *       confidence    integer: field number of the confidence of each level,
 *                     or NA
 *     attributes      list, one element per attribute, sorted by owner and
 *                     key:
 *       owner_type    "file", "axis", "field", "matrix", "tree" or
 *                     "hierarchy"
 *       owner         integer: record number of the owner; 0 for the file
 *       key           string
 *       scalar        logical: TRUE for one value, FALSE for a sequence
 *       type          see "Types"
 *       logical       see "Types"
 *       value         vector, see "Values"
 *
 * moxi_r_matrix(path, number, form)
 *   The cells of matrix `number` (from 0). Missing cells are NA. Symmetric
 *   matrices are expanded to both triangles.
 *   form = 0   R matrix of n_rows by n_cols (samples by features in the
 *              usual case)
 *   form = 1   R matrix of n_cols by n_rows, which is the memory layout of
 *              the file and so saves a rearrangement
 *   form = 2   list, whatever the stored layout: the compressed rows
 *                dim   integer(2): n_rows, n_cols
 *                p     n_rows + 1 offsets, from 0 (integer, or double when
 *                      there are more than 2^31 - 1 entries)
 *                j     integer: column of each entry, FROM 0, increasing
 *                      within a row
 *                x     value of each entry, NA when missing; never zero
 *              p, j and x are also the slots p, i and x of a "dgCMatrix" of
 *              n_cols by n_rows (with x made double).
 *   No form has dimnames.
 *
 * moxi_r_validate(path)
 *   NULL when the file is valid (moxi_validate), otherwise one string that
 *   says what is wrong. Its attribute "result" is "invalid" when the file
 *   breaks a rule, "unsupported" when it needs a newer reader (spec 17), and
 *   "error" when nothing can be said about the file. Raises no error for a bad
 *   or absent file.
 *
 * Types
 *   `type` names the physical type: "bool", "int8", "int16", "int32",
 *   "int64", "uint8", "uint16", "uint32", "uint64", "float32", "float64",
 *   "string" or "list". `logical` is "none", "enum", "date", "datetime" or
 *   "ref". For a list array both are vectors of two: "list" and the type of
 *   its elements, for example c("list", "uint8").
 *
 * Values
 *   bool                        logical
 *   int8 to uint64              integer when all values fit, that is, when
 *                               none is beyond 2^31 - 1 on either side;
 *                               otherwise double, which is exact up to 2^53.
 *                               Beyond that values are rounded, with a warning
 *   float32 float64             double. NaN stays NaN and is not NA
 *   string                      character
 *   enum                        factor or ordered factor with all its levels
 *   date                        Date (double)
 *   datetime                    POSIXct in UTC
 *   ref                         number of an axis entry, from 1 (integer, or
 *                               double for an axis longer than 2^31 - 1),
 *                               with the name of the axis as the attribute
 *                               "moxi_ref"
 *   list                        list of such vectors, NULL when missing
 *   A missing element is NA of the type at hand. The cells of a matrix follow
 *   the same rules, over the whole matrix.
 *
 * SPDX-License-Identifier: MIT
 */
#define R_NO_REMAP

#include "moxi.h"

#include <R.h>
#include <Rinternals.h>
#include <R_ext/Utils.h>

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The largest block this reader decodes (spec 5.3), 16 GiB. */
#ifndef MOXI_R_MAX_BLOCK
#define MOXI_R_MAX_BLOCK ((uint64_t)1 << 34)
#endif

#define MXR_MAX_HELD 4         /* a list, its elements, and their levels (spec 7.4) */
#define MXR_2_53 9007199254740992.0

SEXP moxi_r_directory(SEXP path, SEXP verify, SEXP arrays);
SEXP moxi_r_matrix(SEXP path, SEXP number, SEXP form);
SEXP moxi_r_validate(SEXP path);

/* ---- resources ----------------------------------------------------------- */

/* Everything that must be released. It hangs on an external pointer, so that
 * it is freed by the garbage collector when an R error jumps out of here. */
typedef struct mxr_ctx {
    moxi_file *file;
    moxi_array held[MXR_MAX_HELD];
    int n_held;
    moxi_csr csr;
    void *buf;
    int rounded; /* a 64-bit integer may have lost digits */
} mxr_ctx;

static void mxr_release(mxr_ctx *x)
{
    while (x->n_held > 0) moxi_free_array(x->file, &x->held[--x->n_held]);
    if (x->file != NULL) {
        moxi_free_csr(x->file, &x->csr);
        moxi_close(x->file);
        x->file = NULL;
    }
    free(x->buf);
    x->buf = NULL;
}

static void mxr_finalize(SEXP guard)
{
    mxr_ctx *x = (mxr_ctx *)R_ExternalPtrAddr(guard);
    if (x == NULL) return;
    R_ClearExternalPtr(guard);
    mxr_release(x);
    free(x);
}

/* Returns an unprotected external pointer that owns a fresh context. */
static SEXP mxr_guard(void)
{
    SEXP guard = PROTECT(R_MakeExternalPtr(NULL, R_NilValue, R_NilValue));
    mxr_ctx *x;
    R_RegisterCFinalizerEx(guard, mxr_finalize, TRUE);
    x = (mxr_ctx *)calloc(1, sizeof *x);
    if (x == NULL) Rf_error("out of memory");
    R_SetExternalPtrAddr(guard, x);
    UNPROTECT(1);
    return guard;
}

/* Releases everything, then raises an R error. */
NORET static void mxr_fail(mxr_ctx *x, int rc)
{
    char msg[512];
    snprintf(msg, sizeof msg, "%s: %s", moxi_strerror(rc), moxi_errmsg(x->file));
    mxr_release(x);
    Rf_error("%s", msg);
}

NORET static void mxr_stop(mxr_ctx *x, const char *what)
{
    mxr_release(x);
    Rf_error("%s", what);
}

/* Opens the file. On failure msg says why. */
static int mxr_try_open(mxr_ctx *x, const char *path, char *msg, size_t msg_size)
{
    moxi_open_options oo;
    char err[256] = "";
    int rc;
    memset(&oo, 0, sizeof oo);
    oo.max_block_size = MOXI_R_MAX_BLOCK;
    oo.errbuf = err;
    oo.errbuf_size = sizeof err;
    rc = moxi_open_path(path, &oo, &x->file);
    if (rc != MOXI_OK) {
        x->file = NULL;
        snprintf(msg, msg_size, "%s: %s", moxi_strerror(rc), err);
    }
    return rc;
}

/* A file name for the library, which wants UTF-8 on Windows and elsewhere the
 * bytes of the name. */
static const char *mxr_path(SEXP path)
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

static void mxr_open(mxr_ctx *x, SEXP path)
{
    char msg[512];
    if (mxr_try_open(x, mxr_path(path), msg, sizeof msg) != MOXI_OK) mxr_stop(x, msg);
}

static moxi_array *mxr_hold(mxr_ctx *x, uint32_t number)
{
    int rc;
    if (x->n_held >= MXR_MAX_HELD) mxr_stop(x, "arrays are nested too deeply");
    rc = moxi_read_array(x->file, number, &x->held[x->n_held]);
    if (rc != MOXI_OK) mxr_fail(x, rc);
    return &x->held[x->n_held++];
}

static void mxr_drop(mxr_ctx *x) { moxi_free_array(x->file, &x->held[--x->n_held]); }

/* ---- small constructors --------------------------------------------------- */

static SEXP mxr_char(moxi_str s)
{
    if (s.len > (uint32_t)INT_MAX) Rf_error("a string is longer than R allows");
    return Rf_mkCharLenCE(s.len > 0 ? s.ptr : "", (int)s.len, CE_UTF8);
}

static SEXP mxr_string(moxi_str s)
{
    SEXP c = PROTECT(mxr_char(s)), out = Rf_ScalarString(c);
    UNPROTECT(1);
    return out;
}

static SEXP mxr_number(uint32_t no) { return Rf_ScalarInteger(no > (uint32_t)INT_MAX ? NA_INTEGER : (int)no); }

static SEXP mxr_count(uint64_t n) { return Rf_ScalarReal((double)n); }

/* A list with the given names, which end with NULL. */
static SEXP mxr_list(const char *const *names)
{
    SEXP out, nm;
    int n = 0, i;
    while (names[n] != NULL) n++;
    out = PROTECT(Rf_allocVector(VECSXP, n));
    nm = PROTECT(Rf_allocVector(STRSXP, n));
    for (i = 0; i < n; i++) SET_STRING_ELT(nm, i, Rf_mkChar(names[i]));
    Rf_setAttrib(out, R_NamesSymbol, nm);
    UNPROTECT(2);
    return out;
}

static R_xlen_t mxr_length(mxr_ctx *x, uint64_t n)
{
    if (n > (uint64_t)R_XLEN_T_MAX) mxr_stop(x, "an array is longer than R allows");
    return (R_xlen_t)n;
}

static const char *mxr_type_name(uint8_t t)
{
    static const char *const names[14] = {"unknown", "bool", "int8", "int16", "int32", "int64", "uint8", "uint16",
                                          "uint32", "uint64", "float32", "float64", "string", "list"};
    return names[t <= 13 ? t : 0];
}

static const char *mxr_logical_name(uint8_t t)
{
    static const char *const names[5] = {"none", "enum", "date", "datetime", "ref"};
    return t <= 4 ? names[t] : "unknown";
}

static const char *mxr_owner_name(uint8_t t)
{
    static const char *const names[9] = {"file", "axis", "field", "matrix", "tree", "hierarchy",
                                         "matrix_rows", "matrix_cols", "history"};
    return t <= 8 ? names[t] : "unknown";
}

/* The type of an array and, for lists, of what is in it. */
static SEXP mxr_types(mxr_ctx *x, uint32_t number, int logical)
{
    moxi_array_info a;
    SEXP out;
    int i, n;
    if (moxi_get_array(x->file, number, &a) != MOXI_OK) mxr_stop(x, "broken array reference");
    n = a.type == MOXI_LIST ? 2 : 1;
    out = PROTECT(Rf_allocVector(STRSXP, n));
    for (i = 0; i < n; i++) {
        SET_STRING_ELT(out, i, Rf_mkChar(logical ? mxr_logical_name(a.logical) : mxr_type_name(a.type)));
        if (i + 1 < n && moxi_get_array(x->file, a.child_array, &a) != MOXI_OK) mxr_stop(x, "broken array reference");
    }
    UNPROTECT(1);
    return out;
}

/* The physical type of an array that may be absent. */
static SEXP mxr_type_or_na(mxr_ctx *x, uint32_t number)
{
    moxi_array_info a;
    if (number == MOXI_NONE || moxi_get_array(x->file, number, &a) != MOXI_OK) return Rf_ScalarString(NA_STRING);
    return Rf_mkString(mxr_type_name(a.type));
}

/* ---- arrays to R vectors -------------------------------------------------- */

/* Which R type holds bool and numeric values. R's integer has no -2^31. */
static SEXPTYPE mxr_storage(const moxi_array *a)
{
    uint64_t i;
/* Zero under a missing element, so the bitmap need not be looked at. */
#define MXR_ALL(T, TEST)                                                       \
    for (i = 0; i < a->length; i++) {                                          \
        const T v = ((const T *)a->data)[i];                                   \
        if (!(TEST)) return REALSXP;                                           \
    }                                                                          \
    return INTSXP
    switch (a->type) {
    case MOXI_BOOL: return LGLSXP;
    case MOXI_INT8:
    case MOXI_INT16:
    case MOXI_UINT8:
    case MOXI_UINT16: return INTSXP;
    case MOXI_INT32: MXR_ALL(int32_t, v != INT32_MIN);
    case MOXI_UINT32: MXR_ALL(uint32_t, v <= INT32_MAX);
    case MOXI_INT64: MXR_ALL(int64_t, v > INT32_MIN && v <= INT32_MAX);
    case MOXI_UINT64: MXR_ALL(uint64_t, v <= INT32_MAX);
    default: return REALSXP;
    }
#undef MXR_ALL
}

static void mxr_fill_int(mxr_ctx *x, const moxi_array *a, int *out)
{
    int rc = a->length > 0 ? moxi_array_as_i32(a, (int32_t *)out, NA_INTEGER) : MOXI_OK;
    if (rc != MOXI_OK) mxr_stop(x, moxi_strerror(rc));
}

static void mxr_fill_double(mxr_ctx *x, const moxi_array *a, double *out)
{
    uint64_t i;
    int rc = a->length > 0 ? moxi_array_as_f64(a, out, NA_REAL) : MOXI_OK;
    if (rc != MOXI_OK) mxr_stop(x, moxi_strerror(rc));
    if (a->type == MOXI_FLOAT32 || a->type == MOXI_FLOAT64) {
        /* One NaN payload means NA in R, so give every stored NaN the plain one. */
        for (i = 0; i < a->length; i++)
            if (out[i] != out[i] && MOXI_IS_VALID(a, i)) out[i] = R_NaN;
    } else if (a->type == MOXI_INT64 || a->type == MOXI_UINT64) {
        for (i = 0; i < a->length; i++)
            if (out[i] >= MXR_2_53 || out[i] <= -MXR_2_53) x->rounded = 1;
    }
}

static void mxr_set_class(SEXP v, const char *first, const char *second)
{
    SEXP cl = PROTECT(Rf_allocVector(STRSXP, second != NULL ? 2 : 1));
    SET_STRING_ELT(cl, 0, Rf_mkChar(first));
    if (second != NULL) SET_STRING_ELT(cl, 1, Rf_mkChar(second));
    Rf_setAttrib(v, R_ClassSymbol, cl);
    UNPROTECT(1);
}

static SEXP mxr_strings(mxr_ctx *x, const moxi_array *a)
{
    R_xlen_t i, n = mxr_length(x, a->length);
    SEXP out = PROTECT(Rf_allocVector(STRSXP, n));
    for (i = 0; i < n; i++) {
        moxi_str s;
        if (!MOXI_IS_VALID(a, (uint64_t)i)) {
            SET_STRING_ELT(out, i, NA_STRING);
            continue;
        }
        if (moxi_array_string(a, (uint64_t)i, &s) != MOXI_OK) mxr_stop(x, "a string is longer than R allows");
        SET_STRING_ELT(out, i, mxr_char(s));
    }
    UNPROTECT(1);
    return out;
}

/* Reads array `number` as documented under "Values". */
static SEXP mxr_vector(mxr_ctx *x, uint32_t number)
{
    moxi_array *a = mxr_hold(x, number);
    R_xlen_t i, n = mxr_length(x, a->length);
    SEXP out;

    if (a->logical == MOXI_L_ENUM) {
        SEXP levels;
        out = PROTECT(Rf_allocVector(INTSXP, n));
        mxr_fill_int(x, a, INTEGER(out));
        for (i = 0; i < n; i++)
            if (INTEGER(out)[i] != NA_INTEGER) INTEGER(out)[i]++;
        levels = PROTECT(mxr_vector(x, a->child_array));
        Rf_setAttrib(out, R_LevelsSymbol, levels);
        if ((a->flags & MOXI_ARRAY_ORDERED) != 0) mxr_set_class(out, "ordered", "factor");
        else mxr_set_class(out, "factor", NULL);
        UNPROTECT(1);
    } else if (a->logical == MOXI_L_DATE) {
        out = PROTECT(Rf_allocVector(REALSXP, n));
        mxr_fill_double(x, a, REAL(out));
        mxr_set_class(out, "Date", NULL);
    } else if (a->logical == MOXI_L_DATETIME) {
        const int64_t *us = (const int64_t *)a->data;
        SEXP tz;
        out = PROTECT(Rf_allocVector(REALSXP, n));
        for (i = 0; i < n; i++) REAL(out)[i] = MOXI_IS_VALID(a, (uint64_t)i) ? (double)us[i] / 1e6 : NA_REAL;
        mxr_set_class(out, "POSIXct", "POSIXt");
        tz = PROTECT(Rf_mkString("UTC"));
        Rf_setAttrib(out, Rf_install("tzone"), tz);
        UNPROTECT(1);
    } else if (a->logical == MOXI_L_REF) {
        moxi_axis ax;
        SEXP name;
        if (moxi_get_axis(x->file, a->logical_param, &ax) != MOXI_OK) mxr_stop(x, "a ref points at no axis");
        out = PROTECT(Rf_allocVector(REALSXP, n));
        mxr_fill_double(x, a, REAL(out));
        for (i = 0; i < n; i++)
            if (MOXI_IS_VALID(a, (uint64_t)i)) REAL(out)[i] += 1.0;
        if (ax.length <= (uint64_t)INT_MAX) {
            SEXP narrow = Rf_coerceVector(out, INTSXP);
            UNPROTECT(1);
            out = PROTECT(narrow);
        }
        name = PROTECT(mxr_string(ax.name));
        Rf_setAttrib(out, Rf_install("moxi_ref"), name);
        UNPROTECT(1);
    } else if (a->type == MOXI_STRING) {
        out = PROTECT(mxr_strings(x, a));
    } else if (a->type == MOXI_LIST) {
        const uint64_t *off = (const uint64_t *)a->data;
        SEXP child = PROTECT(mxr_vector(x, a->child_array));
        out = PROTECT(Rf_allocVector(VECSXP, n));
        for (i = 0; i < n; i++) {
            R_xlen_t k, from, len;
            SEXP e;
            if (!MOXI_IS_VALID(a, (uint64_t)i)) continue; /* NULL */
            from = (R_xlen_t)off[i];
            len = (R_xlen_t)(off[i + 1] - off[i]);
            e = Rf_allocVector(TYPEOF(child), len);
            SET_VECTOR_ELT(out, i, e);
            switch (TYPEOF(child)) {
            case LGLSXP:
                if (len > 0) memcpy(LOGICAL(e), LOGICAL(child) + from, (size_t)len * sizeof(int));
                break;
            case INTSXP:
                if (len > 0) memcpy(INTEGER(e), INTEGER(child) + from, (size_t)len * sizeof(int));
                break;
            case REALSXP:
                if (len > 0) memcpy(REAL(e), REAL(child) + from, (size_t)len * sizeof(double));
                break;
            case STRSXP:
                for (k = 0; k < len; k++) SET_STRING_ELT(e, k, STRING_ELT(child, from + k));
                break;
            default:
                for (k = 0; k < len; k++) SET_VECTOR_ELT(e, k, VECTOR_ELT(child, from + k));
                break;
            }
            Rf_copyMostAttrib(child, e);
        }
        UNPROTECT(2);
        PROTECT(out);
    } else {
        SEXPTYPE st = mxr_storage(a);
        out = PROTECT(Rf_allocVector(st, n));
        if (st == REALSXP) mxr_fill_double(x, a, REAL(out));
        else mxr_fill_int(x, a, st == LGLSXP ? LOGICAL(out) : INTEGER(out));
    }
    mxr_drop(x);
    UNPROTECT(1);
    return out;
}

static SEXP mxr_vector_or_null(mxr_ctx *x, uint32_t number)
{
    return number == MOXI_NONE ? R_NilValue : mxr_vector(x, number);
}

/* Reads an array of numbers of things that count from 0, such as a map, as
 * numbers from 1. Every value must be below limit. */
static SEXP mxr_index(mxr_ctx *x, uint32_t number, uint64_t limit)
{
    moxi_array *a;
    R_xlen_t i, n;
    SEXP out;
    if (number == MOXI_NONE) return R_NilValue;
    a = mxr_hold(x, number);
    n = mxr_length(x, a->length);
    out = PROTECT(Rf_allocVector(limit <= (uint64_t)INT_MAX ? INTSXP : REALSXP, n));
    for (i = 0; i < n; i++) {
        uint32_t v = ((const uint32_t *)a->data)[i];
        if (v >= limit) mxr_stop(x, "a map points past the end of its axis (10.1)");
        if (TYPEOF(out) == INTSXP) INTEGER(out)[i] = (int)v + 1;
        else REAL(out)[i] = (double)v + 1.0;
    }
    mxr_drop(x);
    UNPROTECT(1);
    return out;
}

/* ---- the directory --------------------------------------------------------- */

static SEXP mxr_axis_record(mxr_ctx *x, uint32_t i, int arrays)
{
    static const char *const names[] = {"name", "role", "length", "ids", NULL};
    moxi_axis r;
    SEXP out = PROTECT(mxr_list(names));
    moxi_get_axis(x->file, i, &r);
    SET_VECTOR_ELT(out, 0, mxr_string(r.name));
    SET_VECTOR_ELT(out, 1, Rf_mkString(r.role == MOXI_ROLE_SAMPLE ? "sample" : r.role == MOXI_ROLE_FEATURE ? "feature" : "other"));
    SET_VECTOR_ELT(out, 2, mxr_count(r.length));
    if (arrays >= 1) SET_VECTOR_ELT(out, 3, mxr_vector(x, r.ids_array));
    UNPROTECT(1);
    return out;
}

static SEXP mxr_field_record(mxr_ctx *x, uint32_t i, int arrays)
{
    static const char *const names[] = {"name", "owner_type", "owner", "type", "logical", "values",
                                        "reason", "reason_type", NULL};
    moxi_field r;
    SEXP out = PROTECT(mxr_list(names));
    moxi_get_field(x->file, i, &r);
    SET_VECTOR_ELT(out, 0, mxr_string(r.name));
    SET_VECTOR_ELT(out, 1, Rf_mkString(mxr_owner_name(r.owner_type)));
    SET_VECTOR_ELT(out, 2, mxr_number(r.owner));
    SET_VECTOR_ELT(out, 3, mxr_types(x, r.array, 0));
    SET_VECTOR_ELT(out, 4, mxr_types(x, r.array, 1));
    if (arrays >= 2) {
        SET_VECTOR_ELT(out, 5, mxr_vector(x, r.array));
        SET_VECTOR_ELT(out, 6, mxr_vector_or_null(x, r.reason_array));
    }
    SET_VECTOR_ELT(out, 7, mxr_type_or_na(x, r.reason_array));
    UNPROTECT(1);
    return out;
}

static SEXP mxr_matrix_record(mxr_ctx *x, uint32_t i, int arrays)
{
    static const char *const names[] = {"name", "row_axis", "col_axis", "row_map", "col_map", "has_row_map", "has_col_map",
                                        "n_rows", "n_cols", "n_stored", "type", "layout", "symmetric", "n_chunks", NULL};
    moxi_matrix r;
    moxi_axis row, col;
    SEXP out = PROTECT(mxr_list(names));
    moxi_get_matrix(x->file, i, &r);
    moxi_get_axis(x->file, r.row_axis, &row);
    moxi_get_axis(x->file, r.col_axis, &col);
    SET_VECTOR_ELT(out, 0, mxr_string(r.name));
    SET_VECTOR_ELT(out, 1, mxr_number(r.row_axis));
    SET_VECTOR_ELT(out, 2, mxr_number(r.col_axis));
    if (arrays >= 1) {
        SET_VECTOR_ELT(out, 3, mxr_index(x, r.row_map, row.length));
        SET_VECTOR_ELT(out, 4, mxr_index(x, r.col_map, col.length));
    }
    SET_VECTOR_ELT(out, 5, Rf_ScalarLogical(r.row_map != MOXI_NONE));
    SET_VECTOR_ELT(out, 6, Rf_ScalarLogical(r.col_map != MOXI_NONE));
    SET_VECTOR_ELT(out, 7, mxr_count(r.n_rows));
    SET_VECTOR_ELT(out, 8, mxr_count(r.n_cols));
    SET_VECTOR_ELT(out, 9, mxr_count(r.n_stored));
    SET_VECTOR_ELT(out, 10, Rf_mkString(mxr_type_name(r.elem_type)));
    SET_VECTOR_ELT(out, 11, Rf_mkString(r.layout == MOXI_LAYOUT_DENSE ? "dense" : "sparse"));
    SET_VECTOR_ELT(out, 12, Rf_ScalarLogical((r.flags & MOXI_MATRIX_SYMMETRIC) != 0));
    SET_VECTOR_ELT(out, 13, mxr_count(r.n_chunks));
    UNPROTECT(1);
    return out;
}

/* Parents of the nodes, from 1, NA for "no parent". Checks what a program
 * that walks the tree relies on (spec 11.2). */
static SEXP mxr_parents(mxr_ctx *x, const moxi_tree *t, uint64_t n_tips)
{
    moxi_array *a = mxr_hold(x, t->parent_array);
    R_xlen_t i, n = mxr_length(x, a->length);
    SEXP out = PROTECT(Rf_allocVector(t->n_nodes <= (uint64_t)INT_MAX ? INTSXP : REALSXP, n));
    for (i = 0; i < n; i++) {
        uint32_t v = ((const uint32_t *)a->data)[i];
        int none = v == MOXI_NONE;
        if (!none && (v >= t->n_nodes || v < n_tips || v <= (uint64_t)i))
            mxr_stop(x, "a tree has a parent that is out of range or does not follow its child (11.2)");
        if (none && (uint64_t)i >= n_tips && i != n - 1) mxr_stop(x, "a tree has more than one root (11.2)");
        if (TYPEOF(out) == INTSXP) INTEGER(out)[i] = none ? NA_INTEGER : (int)v + 1;
        else REAL(out)[i] = none ? NA_REAL : (double)v + 1.0;
    }
    mxr_drop(x);
    UNPROTECT(1);
    return out;
}

static SEXP mxr_tree_record(mxr_ctx *x, uint32_t i, int arrays)
{
    static const char *const names[] = {"name", "axis", "rooted", "n_nodes", "parent", "length", "label", "support",
                                        NULL};
    moxi_tree r;
    moxi_axis ax;
    SEXP out = PROTECT(mxr_list(names));
    moxi_get_tree(x->file, i, &r);
    moxi_get_axis(x->file, r.axis, &ax);
    SET_VECTOR_ELT(out, 0, mxr_string(r.name));
    SET_VECTOR_ELT(out, 1, mxr_number(r.axis));
    SET_VECTOR_ELT(out, 2, Rf_ScalarLogical((r.flags & MOXI_TREE_ROOTED) != 0));
    SET_VECTOR_ELT(out, 3, mxr_count(r.n_nodes));
    if (arrays >= 2) {
        SET_VECTOR_ELT(out, 4, mxr_parents(x, &r, ax.length));
        SET_VECTOR_ELT(out, 5, mxr_vector_or_null(x, r.length_array));
        SET_VECTOR_ELT(out, 6, mxr_vector_or_null(x, r.label_array));
        SET_VECTOR_ELT(out, 7, mxr_vector_or_null(x, r.support_array));
    }
    UNPROTECT(1);
    return out;
}

static SEXP mxr_hierarchy_record(mxr_ctx *x, uint32_t i, int arrays)
{
    static const char *const names[] = {"name", "axis", "fields", "confidence", NULL};
    moxi_hierarchy r;
    uint32_t k;
    SEXP out = PROTECT(mxr_list(names)), f, c;
    (void)arrays;
    moxi_get_hierarchy(x->file, i, &r);
    SET_VECTOR_ELT(out, 0, mxr_string(r.name));
    SET_VECTOR_ELT(out, 1, mxr_number(r.axis));
    SET_VECTOR_ELT(out, 2, f = Rf_allocVector(INTSXP, (R_xlen_t)r.n_levels));
    SET_VECTOR_ELT(out, 3, c = Rf_allocVector(INTSXP, (R_xlen_t)r.n_levels));
    for (k = 0; k < r.n_levels; k++) {
        moxi_level lv;
        moxi_get_level(x->file, r.first_level + k, &lv);
        INTEGER(f)[k] = lv.field > (uint32_t)INT_MAX ? NA_INTEGER : (int)lv.field;
        INTEGER(c)[k] = lv.confidence_field > (uint32_t)INT_MAX ? NA_INTEGER : (int)lv.confidence_field;
    }
    UNPROTECT(1);
    return out;
}

static SEXP mxr_attr_record(mxr_ctx *x, uint32_t i, int arrays)
{
    static const char *const names[] = {"owner_type", "owner", "key", "scalar", "type", "logical", "value", NULL};
    moxi_attr r;
    SEXP out = PROTECT(mxr_list(names));
    (void)arrays;
    moxi_get_attr(x->file, i, &r);
    SET_VECTOR_ELT(out, 0, Rf_mkString(mxr_owner_name(r.owner_type)));
    SET_VECTOR_ELT(out, 1, mxr_number(r.owner));
    SET_VECTOR_ELT(out, 2, mxr_string(r.key));
    SET_VECTOR_ELT(out, 3, Rf_ScalarLogical((r.flags & MOXI_ATTR_SCALAR) != 0));
    SET_VECTOR_ELT(out, 4, mxr_types(x, r.array, 0));
    SET_VECTOR_ELT(out, 5, mxr_types(x, r.array, 1));
    SET_VECTOR_ELT(out, 6, mxr_vector(x, r.array));
    UNPROTECT(1);
    return out;
}

static SEXP mxr_table(mxr_ctx *x, uint32_t n, int arrays, SEXP (*record)(mxr_ctx *, uint32_t, int))
{
    SEXP out = PROTECT(Rf_allocVector(VECSXP, (R_xlen_t)n));
    uint32_t i;
    for (i = 0; i < n; i++) SET_VECTOR_ELT(out, (R_xlen_t)i, record(x, i, arrays));
    UNPROTECT(1);
    return out;
}

/* Warns about rounded integers. Call it after everything is released. */
static void mxr_warn_rounded(int rounded)
{
    if (rounded) Rf_warning("the file has integers of 2^53 or more; R keeps them as doubles and may have rounded them");
}

SEXP moxi_r_directory(SEXP path, SEXP verify, SEXP arrays)
{
    static const char *const names[] = {"version", "sha256", "file_size", "default_matrix", "axes", "fields",
                                        "matrices", "trees", "hierarchies", "attributes", NULL};
    SEXP guard = PROTECT(mxr_guard()), out, version;
    mxr_ctx *x = (mxr_ctx *)R_ExternalPtrAddr(guard);
    int want = Rf_asInteger(arrays), rc, rounded; /* NA is negative */
    uint32_t def = MOXI_NONE;
    moxi_info info;
    char text[65];

    mxr_open(x, path);
    if (Rf_asLogical(verify) == TRUE && (rc = moxi_validate(x->file)) != MOXI_OK) mxr_fail(x, rc);
    moxi_get_info(x->file, &info);
    out = PROTECT(mxr_list(names));
    SET_VECTOR_ELT(out, 0, version = Rf_allocVector(INTSXP, 2));
    INTEGER(version)[0] = info.major;
    INTEGER(version)[1] = info.minor;
    moxi_sha256_text(info.sha256, text);
    SET_VECTOR_ELT(out, 1, Rf_mkString(text));
    SET_VECTOR_ELT(out, 2, mxr_count(info.file_size));
    if (moxi_default_matrix(x->file, &def) != MOXI_OK) def = MOXI_NONE;
    SET_VECTOR_ELT(out, 3, mxr_number(def));
    SET_VECTOR_ELT(out, 4, mxr_table(x, info.n_axes, want, mxr_axis_record));
    SET_VECTOR_ELT(out, 5, mxr_table(x, info.n_fields, want, mxr_field_record));
    SET_VECTOR_ELT(out, 6, mxr_table(x, info.n_matrices, want, mxr_matrix_record));
    SET_VECTOR_ELT(out, 7, mxr_table(x, info.n_trees, want, mxr_tree_record));
    SET_VECTOR_ELT(out, 8, mxr_table(x, info.n_hierarchies, want, mxr_hierarchy_record));
    SET_VECTOR_ELT(out, 9, mxr_table(x, info.n_attrs, want, mxr_attr_record));
    rounded = x->rounded;
    mxr_release(x);
    mxr_warn_rounded(rounded);
    UNPROTECT(2);
    return out;
}

/* ---- matrices --------------------------------------------------------------- */

/* Reads the compressed rows. *st is the R type that holds the values. */
static void mxr_read_csr(mxr_ctx *x, uint32_t number, const moxi_matrix *m, SEXPTYPE *st)
{
    uint64_t i;
    int rc = moxi_read_matrix_csr(x->file, number, &x->csr, 0.0);
    if (rc != MOXI_OK) mxr_fail(x, rc);
    *st = m->elem_type == MOXI_BOOL ? LGLSXP : m->elem_type >= MOXI_FLOAT32 ? REALSXP : INTSXP;
    for (i = 0; i < x->csr.n_entries && *st == INTSXP; i++) /* as mxr_storage() */
        if (x->csr.values[i] <= (double)INT32_MIN || x->csr.values[i] > (double)INT32_MAX) *st = REALSXP;
    if (m->elem_type == MOXI_INT64 || m->elem_type == MOXI_UINT64)
        for (i = 0; i < x->csr.n_entries; i++)
            if (x->csr.values[i] >= MXR_2_53 || x->csr.values[i] <= -MXR_2_53) x->rounded = 1;
}

static double mxr_csr_double(const moxi_csr *c, uint64_t i)
{
    if (c->validity != NULL && !MOXI_BIT(c->validity, i)) return NA_REAL;
    return c->values[i] != c->values[i] ? R_NaN : c->values[i];
}

static int mxr_csr_int(const moxi_csr *c, uint64_t i)
{
    if (c->validity != NULL && !MOXI_BIT(c->validity, i)) return NA_INTEGER;
    return (int)c->values[i];
}

static SEXP mxr_matrix_sparse(mxr_ctx *x, uint32_t number, const moxi_matrix *m)
{
    static const char *const names[] = {"dim", "p", "j", "x", NULL};
    SEXP out = PROTECT(mxr_list(names)), dim, p, j, v;
    SEXPTYPE st;
    const moxi_csr *c = &x->csr;
    uint64_t i;
    mxr_read_csr(x, number, m, &st);
    mxr_length(x, c->n_entries);
    SET_VECTOR_ELT(out, 0, dim = Rf_allocVector(INTSXP, 2));
    INTEGER(dim)[0] = (int)m->n_rows;
    INTEGER(dim)[1] = (int)m->n_cols;
    SET_VECTOR_ELT(out, 1, p = Rf_allocVector(c->n_entries <= (uint64_t)INT_MAX ? INTSXP : REALSXP, (R_xlen_t)m->n_rows + 1));
    for (i = 0; i <= m->n_rows; i++) {
        if (TYPEOF(p) == INTSXP) INTEGER(p)[i] = (int)c->offsets[i];
        else REAL(p)[i] = (double)c->offsets[i];
    }
    SET_VECTOR_ELT(out, 2, j = Rf_allocVector(INTSXP, (R_xlen_t)c->n_entries));
    for (i = 0; i < c->n_entries; i++) INTEGER(j)[i] = (int)c->indices[i];
    SET_VECTOR_ELT(out, 3, v = Rf_allocVector(st, (R_xlen_t)c->n_entries));
    if (st == REALSXP)
        for (i = 0; i < c->n_entries; i++) REAL(v)[i] = mxr_csr_double(c, i);
    else {
        int *vi = st == LGLSXP ? LOGICAL(v) : INTEGER(v);
        for (i = 0; i < c->n_entries; i++) vi[i] = mxr_csr_int(c, i);
    }
    UNPROTECT(1);
    return out;
}

/* Position of cell (r, c) in the R matrix. */
#define MXR_AT(r, c) (flip ? (R_xlen_t)(r) * nc + (R_xlen_t)(c) : (R_xlen_t)(c) * nr + (R_xlen_t)(r))

static SEXP mxr_matrix_full(mxr_ctx *x, uint32_t number, const moxi_matrix *m, int flip)
{
    const R_xlen_t nr = (R_xlen_t)m->n_rows, nc = (R_xlen_t)m->n_cols;
    const int sym = (m->flags & MOXI_MATRIX_SYMMETRIC) != 0;
    R_xlen_t cells, r, c;
    SEXP out, dim;
    SEXPTYPE st;
    PROTECT_INDEX ipx;

    if (nr > 0 && nc > R_XLEN_T_MAX / nr) mxr_stop(x, "the matrix has more cells than R allows");
    cells = nr * nc;

    if (m->layout == MOXI_LAYOUT_SPARSE) {
        const moxi_csr *s = &x->csr;
        uint64_t i;
        mxr_read_csr(x, number, m, &st);
        PROTECT_WITH_INDEX(out = Rf_allocVector(st, cells), &ipx);
        if (st == REALSXP) {
            double *d = REAL(out);
            for (r = 0; r < cells; r++) d[r] = 0.0;
            for (r = 0; r < nr; r++)
                for (i = s->offsets[r]; i < s->offsets[r + 1]; i++) d[MXR_AT(r, s->indices[i])] = mxr_csr_double(s, i);
        } else {
            int *d = st == LGLSXP ? LOGICAL(out) : INTEGER(out);
            for (r = 0; r < cells; r++) d[r] = 0;
            for (r = 0; r < nr; r++)
                for (i = s->offsets[r]; i < s->offsets[r + 1]; i++) d[MXR_AT(r, s->indices[i])] = mxr_csr_int(s, i);
        }
    } else {
        uint32_t k;
        st = m->elem_type == MOXI_BOOL ? LGLSXP : m->elem_type >= MOXI_FLOAT32 ? REALSXP : INTSXP;
        PROTECT_WITH_INDEX(out = Rf_allocVector(st, cells), &ipx);
        if (st == INTSXP && cells > 0) memset(INTEGER(out), 0, (size_t)cells * sizeof(int)); /* it may be coerced half full */
        for (k = 0; k < m->n_chunks; k++) {
            moxi_chunk ch;
            const moxi_array *a;
            R_xlen_t first, last, at = 0;
            int direct = flip && !sym;
            moxi_get_chunk(x->file, m->first_chunk + k, &ch);
            a = mxr_hold(x, ch.values_array);
            first = (R_xlen_t)ch.row_start;
            last = first + (R_xlen_t)ch.row_count;
            if (st == INTSXP && mxr_storage(a) == REALSXP) { /* a value does not fit an R integer */
                st = REALSXP;
                REPROTECT(out = Rf_coerceVector(out, REALSXP), ipx);
            }
            if (a->length == 0) {
                mxr_drop(x);
                continue;
            }
            if (!direct) {
                size_t width = st == REALSXP ? sizeof(double) : sizeof(int);
                x->buf = a->length <= SIZE_MAX / width ? malloc((size_t)a->length * width) : NULL;
                if (x->buf == NULL) mxr_stop(x, "out of memory");
            }
            if (st == REALSXP) {
                double *d = REAL(out), *b = direct ? d + first * nc : (double *)x->buf;
                mxr_fill_double(x, a, b);
                if (!direct)
                    for (r = first; r < last; r++)
                        for (c = 0; c < (sym ? r + 1 : nc); c++, at++) {
                            d[MXR_AT(r, c)] = b[at];
                            if (sym) d[MXR_AT(c, r)] = b[at];
                        }
            } else {
                int *d = st == LGLSXP ? LOGICAL(out) : INTEGER(out), *b = direct ? d + first * nc : (int *)x->buf;
                mxr_fill_int(x, a, b);
                if (!direct)
                    for (r = first; r < last; r++)
                        for (c = 0; c < (sym ? r + 1 : nc); c++, at++) {
                            d[MXR_AT(r, c)] = b[at];
                            if (sym) d[MXR_AT(c, r)] = b[at];
                        }
            }
            free(x->buf);
            x->buf = NULL;
            mxr_drop(x);
        }
    }
    dim = PROTECT(Rf_allocVector(INTSXP, 2));
    INTEGER(dim)[0] = (int)(flip ? nc : nr);
    INTEGER(dim)[1] = (int)(flip ? nr : nc);
    Rf_setAttrib(out, R_DimSymbol, dim);
    UNPROTECT(2);
    return out;
}

SEXP moxi_r_matrix(SEXP path, SEXP number, SEXP form)
{
    SEXP guard = PROTECT(mxr_guard()), out;
    mxr_ctx *x = (mxr_ctx *)R_ExternalPtrAddr(guard);
    int no = Rf_asInteger(number), how = Rf_asInteger(form), rounded;
    moxi_matrix m;

    if (how == NA_INTEGER || how < 0 || how > 2) Rf_error("form must be 0, 1 or 2");
    mxr_open(x, path);
    if (no == NA_INTEGER || no < 0 || moxi_get_matrix(x->file, (uint32_t)no, &m) != MOXI_OK)
        mxr_stop(x, "the file has no such matrix");
    if (m.n_rows > (uint64_t)INT_MAX || m.n_cols > (uint64_t)INT_MAX)
        mxr_stop(x, "the matrix has more rows or columns than R allows");
    if (how == 2) out = PROTECT(mxr_matrix_sparse(x, (uint32_t)no, &m));
    else out = PROTECT(mxr_matrix_full(x, (uint32_t)no, &m, how == 1));
    rounded = x->rounded;
    mxr_release(x);
    mxr_warn_rounded(rounded);
    UNPROTECT(2);
    return out;
}

/* ---- validation --------------------------------------------------------------- */

SEXP moxi_r_validate(SEXP path)
{
    SEXP guard = PROTECT(mxr_guard()), out = R_NilValue;
    mxr_ctx *x = (mxr_ctx *)R_ExternalPtrAddr(guard);
    char msg[512];
    int rc = mxr_try_open(x, mxr_path(path), msg, sizeof msg);
    if (rc == MOXI_OK) {
        rc = moxi_validate(x->file);
        if (rc != MOXI_OK) snprintf(msg, sizeof msg, "%s: %s", moxi_strerror(rc), moxi_errmsg(x->file));
    }
    mxr_release(x);
    if (rc != MOXI_OK) {
        SEXP result;
        out = PROTECT(Rf_ScalarString(PROTECT(Rf_mkCharCE(msg, CE_UTF8))));
        result = PROTECT(Rf_mkString(rc == MOXI_E_FORMAT || rc == MOXI_E_CHECKSUM ? "invalid"
                                     : rc == MOXI_E_VERSION || rc == MOXI_E_UNSUPPORTED ? "unsupported" : "error"));
        Rf_setAttrib(out, Rf_install("result"), result);
        UNPROTECT(3);
    }
    UNPROTECT(1);
    return out;
}
