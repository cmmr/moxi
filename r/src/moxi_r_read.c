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
 *     SEXP moxi_r_matrix_rows(SEXP path, SEXP number, SEXP form,
 *                             SEXP first, SEXP count);              5 args
 *
 * A package registers those that it uses.
 *
 * ==========================================================================
 *  Interface
 * ==========================================================================
 *
 * Conventions
 *   - `path` is one string.
 *   - Whatever goes wrong here raises an R error whose condition has the class
 *     "moxi_error" and before that one of these, so that a caller need not look
 *     at the message:
 *       moxi_invalid      the file breaks a rule of the format
 *       moxi_unsupported  the file needs a newer reader
 *       moxi_limit        something is too large, for this reader or for R
 *       moxi_memory       the library got no memory
 *       moxi_io           the file cannot be opened or read
 *       moxi_usage        an argument is wrong
 *     Errors that R raises itself, such as "cannot allocate vector of size ...",
 *     have none of these classes: they say nothing about the file.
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
 *                     named (spec D17.4), or NA when the caller must name one
 *     axes            list, one element per axis:
 *       name          string
 *       feature       TRUE when the entries are features, else FALSE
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
 *       length        count of values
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
 *       implicit      "zero" or "missing": what the cells are that a sparse matrix does not
 *                     store; NA for a dense one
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
 *       key_type      what the format wants the value to be, when it registers the
 *                     key for this kind of owner: "string", "strings" (a
 *                     sequence, also when it has one element), "number",
 *                     "datetime" or "time" (a date or a datetime). "" when it does
 *                     not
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
 *                x     value of each entry, NA when missing; never zero, but for a negative one. When
 *                      `implicit` is "missing", the cells without an entry are missing,
 *                      zeros have one, and no entry is NA
 *              p, j and x are also the slots p, i and x of a "dgCMatrix" of
 *              n_cols by n_rows (with x made double).
 *   form = 3   the same with compressed columns: p has n_cols + 1 offsets, and j is
 *              the row of each entry. These are the slots of a "dgCMatrix" of
 *              n_rows by n_cols
 *   No form has dimnames.
 *
 * moxi_r_matrix_rows(path, number, form, first, count)
 *   The same for `count` rows from row `first` (from 1) on; NA for count means all
 *   that follow. Only the chunks that hold these rows are decoded. n_rows in the
 *   description above is then count.
 *
 * moxi_r_validate(path)
 *   NULL when the file is valid (moxi_validate), otherwise one string that
 *   says what is wrong. Its attribute "result" is the class of the error without
 *   "moxi_": "invalid" when the file breaks a rule, "unsupported" when it needs a
 *   newer reader (spec D1), and "limit", "memory" or "io" when nothing can be said
 *   about the file. Raises no error for a bad or absent file.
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

/* The largest block this reader decodes (spec D17.2), 16 GiB. */
#ifndef MOXI_R_MAX_BLOCK
#define MOXI_R_MAX_BLOCK ((uint64_t)1 << 34)
#endif

#define MXR_MAX_HELD 4         /* a list, its elements, and their levels (spec F7.4) */
#define MXR_2_53 9007199254740992.0

SEXP moxi_r_directory(SEXP path, SEXP verify, SEXP arrays);
SEXP moxi_r_matrix(SEXP path, SEXP number, SEXP form);
SEXP moxi_r_matrix_rows(SEXP path, SEXP number, SEXP form, SEXP first, SEXP count);
SEXP moxi_r_validate(SEXP path);
NORET void moxi_r_stop(int status, const char *message);

/* ---- errors --------------------------------------------------------------- */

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

/* Raises an R error with the class of a status of the library, as in "Conventions"
 * above. Release what is held before. */
NORET void moxi_r_stop(int status, const char *message)
{
    static const char *const names[] = {"message", "call", NULL};
    char kind[32];
    SEXP condition = PROTECT(mxr_list(names)), cl = PROTECT(Rf_allocVector(STRSXP, 4)), text, call;
    snprintf(kind, sizeof kind, "moxi_%s", moxi_status_class(status));
    text = PROTECT(Rf_mkCharCE(message, CE_UTF8));
    SET_VECTOR_ELT(condition, 0, Rf_ScalarString(text));
    SET_STRING_ELT(cl, 0, Rf_mkChar(kind));
    SET_STRING_ELT(cl, 1, Rf_mkChar("moxi_error"));
    SET_STRING_ELT(cl, 2, Rf_mkChar("error"));
    SET_STRING_ELT(cl, 3, Rf_mkChar("condition"));
    Rf_setAttrib(condition, R_ClassSymbol, cl);
    call = PROTECT(Rf_lang2(Rf_install("stop"), condition));
    Rf_eval(call, R_BaseEnv);
    Rf_error("%s", message); /* stop() does not return */
}

/* ---- resources ----------------------------------------------------------- */

/* Everything that must be released. It hangs on an external pointer, so that
 * it is freed by the garbage collector when an R error jumps out of here. */
typedef struct mxr_ctx {
    moxi_file *file;
    moxi_array held[MXR_MAX_HELD];
    int n_held;
    moxi_sparse sparse;
    int rounded; /* a 64-bit integer may have lost digits */
} mxr_ctx;

static void mxr_release(mxr_ctx *x)
{
    while (x->n_held > 0) moxi_free_array(x->file, &x->held[--x->n_held]);
    if (x->file != NULL) {
        moxi_free_sparse(x->file, &x->sparse);
        moxi_close(x->file);
        x->file = NULL;
    }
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
    if (x == NULL) moxi_r_stop(MOXI_E_NOMEM, "out of memory");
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
    moxi_r_stop(rc, msg);
}

NORET static void mxr_stop(mxr_ctx *x, int rc, const char *what)
{
    mxr_release(x);
    moxi_r_stop(rc, what);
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
        moxi_r_stop(MOXI_E_ARG, "the file name must be one string");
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
    int rc = mxr_try_open(x, mxr_path(path), msg, sizeof msg);
    if (rc != MOXI_OK) mxr_stop(x, rc, msg);
}

static moxi_array *mxr_hold(mxr_ctx *x, uint32_t number)
{
    int rc;
    if (x->n_held >= MXR_MAX_HELD) mxr_stop(x, MOXI_E_FORMAT, "arrays are nested too deeply");
    rc = moxi_read_array(x->file, number, &x->held[x->n_held]);
    if (rc != MOXI_OK) mxr_fail(x, rc);
    return &x->held[x->n_held++];
}

static void mxr_drop(mxr_ctx *x) { moxi_free_array(x->file, &x->held[--x->n_held]); }

/* ---- small constructors --------------------------------------------------- */

static SEXP mxr_char(moxi_str s)
{
    if (s.len > (uint32_t)INT_MAX) moxi_r_stop(MOXI_E_LIMIT, "a string is longer than R allows");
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

static R_xlen_t mxr_length(mxr_ctx *x, uint64_t n)
{
    if (n > (uint64_t)R_XLEN_T_MAX) mxr_stop(x, MOXI_E_LIMIT, "an array is longer than R allows");
    return (R_xlen_t)n;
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
    if (moxi_get_array(x->file, number, &a) != MOXI_OK) mxr_stop(x, MOXI_E_FORMAT, "broken array reference");
    n = a.type == MOXI_LIST ? 2 : 1;
    out = PROTECT(Rf_allocVector(STRSXP, n));
    for (i = 0; i < n; i++) {
        SET_STRING_ELT(out, i, Rf_mkChar(logical ? mxr_logical_name(a.logical) : moxi_type_name(a.type)));
        if (i + 1 < n && moxi_get_array(x->file, a.child_array, &a) != MOXI_OK) mxr_stop(x, MOXI_E_FORMAT, "broken array reference");
    }
    UNPROTECT(1);
    return out;
}

/* The physical type of an array that may be absent. */
static SEXP mxr_type_or_na(mxr_ctx *x, uint32_t number)
{
    moxi_array_info a;
    if (number == MOXI_NONE || moxi_get_array(x->file, number, &a) != MOXI_OK) return Rf_ScalarString(NA_STRING);
    return Rf_mkString(moxi_type_name(a.type));
}

/* ---- arrays to R vectors -------------------------------------------------- */

static const int mxr_na_int = INT_MIN; /* NA_INTEGER and NA_LOGICAL */

/* The R type to try first for numbers of a physical type. */
static SEXPTYPE mxr_storage(uint8_t type)
{
    if (type == MOXI_BOOL) return LGLSXP;
    return type >= MOXI_FLOAT32 || type == MOXI_INT64 || type == MOXI_UINT64 ? REALSXP : INTSXP;
}

/* Doubles that were 64-bit integers: as R integers, when all of them fit. R's
 * integer has no -2^31. Takes a protected vector and returns an unprotected one. */
static SEXP mxr_narrow(mxr_ctx *x, SEXP v, uint8_t type)
{
    const R_xlen_t n = XLENGTH(v);
    const double *d = TYPEOF(v) == REALSXP ? REAL(v) : NULL;
    R_xlen_t i;
    int fits = 1;
    if (type != MOXI_INT64 && type != MOXI_UINT64) return v;
    for (i = 0; i < n; i++) {
        if (d[i] <= (double)INT32_MIN || d[i] > (double)INT32_MAX) fits = 0;
        if (d[i] >= MXR_2_53 || d[i] <= -MXR_2_53) x->rounded = 1;
    }
    return fits ? Rf_coerceVector(v, INTSXP) : v;
}

/* The numbers of an array as a vector of the given type, or as doubles when an
 * integer vector has no room for one. */
static SEXP mxr_numbers(mxr_ctx *x, const moxi_array *a, SEXPTYPE st)
{
    const double na = NA_REAL;
    const R_xlen_t n = mxr_length(x, a->length);
    SEXP out = PROTECT(Rf_allocVector(st, n));
    int rc = st == REALSXP ? moxi_array_copy(a, MOXI_FLOAT64, REAL(out), &na)
                           : moxi_array_copy(a, MOXI_INT32, st == LGLSXP ? LOGICAL(out) : INTEGER(out), &mxr_na_int);
    UNPROTECT(1);
    if (rc == MOXI_E_RANGE && st == INTSXP) return mxr_numbers(x, a, REALSXP);
    if (rc != MOXI_OK) mxr_stop(x, rc, moxi_strerror(rc));
    return out;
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
        if (moxi_array_string(a, (uint64_t)i, &s) != MOXI_OK) mxr_stop(x, MOXI_E_LIMIT, "a string is longer than R allows");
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
        out = PROTECT(mxr_numbers(x, a, INTSXP));
        for (i = 0; i < n; i++)
            if (INTEGER(out)[i] != NA_INTEGER) INTEGER(out)[i]++;
        levels = PROTECT(mxr_vector(x, a->child_array));
        Rf_setAttrib(out, R_LevelsSymbol, levels);
        if ((a->flags & MOXI_ARRAY_ORDERED) != 0) mxr_set_class(out, "ordered", "factor");
        else mxr_set_class(out, "factor", NULL);
        UNPROTECT(1);
    } else if (a->logical == MOXI_L_DATE) {
        out = PROTECT(mxr_numbers(x, a, REALSXP));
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
        if (moxi_get_axis(x->file, a->logical_param, &ax) != MOXI_OK) mxr_stop(x, MOXI_E_FORMAT, "a ref points at no axis");
        out = PROTECT(mxr_numbers(x, a, ax.length <= (uint64_t)INT_MAX ? INTSXP : REALSXP));
        for (i = 0; i < n; i++) {
            if (!MOXI_IS_VALID(a, (uint64_t)i)) continue;
            if (TYPEOF(out) == INTSXP) INTEGER(out)[i]++;
            else REAL(out)[i] += 1.0;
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
        SEXP narrow;
        out = PROTECT(mxr_numbers(x, a, mxr_storage(a->type)));
        narrow = mxr_narrow(x, out, a->type);
        UNPROTECT(1);
        out = PROTECT(narrow);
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
        if (v >= limit) mxr_stop(x, MOXI_E_FORMAT, "a map points past the end of its axis (D10.1)");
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
    static const char *const names[] = {"name", "feature", "length", "ids", NULL};
    moxi_axis r;
    SEXP out = PROTECT(mxr_list(names));
    moxi_get_axis(x->file, i, &r);
    SET_VECTOR_ELT(out, 0, mxr_string(r.name));
    SET_VECTOR_ELT(out, 1, Rf_ScalarLogical(r.is_feature));
    SET_VECTOR_ELT(out, 2, mxr_count(r.length));
    if (arrays >= 1) SET_VECTOR_ELT(out, 3, mxr_vector(x, r.ids_array));
    UNPROTECT(1);
    return out;
}

static SEXP mxr_field_record(mxr_ctx *x, uint32_t i, int arrays)
{
    static const char *const names[] = {"name", "owner_type", "owner", "type", "logical", "values",
                                        "reason", "reason_type", "length", NULL};
    moxi_field r;
    moxi_array_info a;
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
    moxi_get_array(x->file, r.array, &a);
    SET_VECTOR_ELT(out, 8, mxr_count(a.length));
    UNPROTECT(1);
    return out;
}

static SEXP mxr_matrix_record(mxr_ctx *x, uint32_t i, int arrays)
{
    static const char *const names[] = {"name", "row_axis", "col_axis", "row_map", "col_map", "has_row_map", "has_col_map",
                                        "n_rows", "n_cols", "n_stored", "type", "layout", "implicit", "symmetric", "n_chunks", NULL};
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
    SET_VECTOR_ELT(out, 10, Rf_mkString(moxi_type_name(r.elem_type)));
    SET_VECTOR_ELT(out, 11, Rf_mkString((r.flags & MOXI_MATRIX_SPARSE) != 0 ? "sparse" : "dense"));
    SET_VECTOR_ELT(out, 12, (r.flags & MOXI_MATRIX_SPARSE) == 0 ? Rf_ScalarString(NA_STRING) :
                   Rf_mkString((r.flags & MOXI_MATRIX_IMPLICIT_MISSING) != 0 ? "missing" : "zero"));
    SET_VECTOR_ELT(out, 13, Rf_ScalarLogical((r.flags & MOXI_MATRIX_SYMMETRIC) != 0));
    SET_VECTOR_ELT(out, 14, mxr_count(r.n_chunks));
    UNPROTECT(1);
    return out;
}

/* Parents of the nodes, from 1, NA for "no parent". Checks what a program
 * that walks the tree relies on (spec D11.2). */
static SEXP mxr_parents(mxr_ctx *x, const moxi_tree *t, uint64_t n_tips)
{
    moxi_array *a = mxr_hold(x, t->parent_array);
    const uint32_t *parent = (const uint32_t *)a->data;
    R_xlen_t i, n = mxr_length(x, a->length);
    char msg[256];
    int rc = moxi_check_tree(parent, a->length, n_tips, msg, sizeof msg);
    SEXP out;
    if (rc != MOXI_OK) mxr_stop(x, rc, msg);
    out = PROTECT(Rf_allocVector(t->n_nodes <= (uint64_t)INT_MAX ? INTSXP : REALSXP, n));
    for (i = 0; i < n; i++) {
        const int none = parent[i] == MOXI_NONE;
        if (TYPEOF(out) == INTSXP) INTEGER(out)[i] = none ? NA_INTEGER : (int)parent[i] + 1;
        else REAL(out)[i] = none ? NA_REAL : (double)parent[i] + 1.0;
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
    static const char *const names[] = {"owner_type", "owner", "key", "scalar", "type", "logical", "value", "key_type", NULL};
    moxi_attr r;
    const moxi_key *known;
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
    known = moxi_key_info(r.owner_type, r.key.ptr, r.key.len);
    SET_VECTOR_ELT(out, 7, Rf_mkString(known != NULL ? known->type : ""));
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

/* Rows of a matrix that are to be read. */
typedef struct mxr_rows {
    uint32_t number;
    moxi_matrix m;
    uint64_t first, count;
} mxr_rows;

static SEXP mxr_matrix_sparse(mxr_ctx *x, const mxr_rows *q, int by_column)
{
    static const char *const names[] = {"dim", "p", "j", "x", NULL};
    const double na = NA_REAL;
    const uint8_t type = q->m.elem_type;
    SEXPTYPE st = mxr_storage(type);
    SEXP out = PROTECT(mxr_list(names)), dim, p, j, v;
    moxi_sparse *s = &x->sparse;
    uint64_t i, n_major;
    int rc;
    for (;;) {
        s->type = st == REALSXP ? MOXI_FLOAT64 : MOXI_INT32;
        s->missing = st == REALSXP ? (const void *)&na : (const void *)&mxr_na_int;
        s->by_column = by_column;
        rc = moxi_read_matrix_sparse(x->file, q->number, q->first, q->count, s);
        if (rc != MOXI_E_RANGE || st != INTSXP) break;
        st = REALSXP; /* a value does not fit an R integer */
    }
    if (rc != MOXI_OK) mxr_fail(x, rc);
    mxr_length(x, s->n_entries);
    n_major = by_column ? s->n_cols : s->n_rows;
    SET_VECTOR_ELT(out, 0, dim = Rf_allocVector(INTSXP, 2));
    INTEGER(dim)[0] = (int)s->n_rows;
    INTEGER(dim)[1] = (int)s->n_cols;
    SET_VECTOR_ELT(out, 1, p = Rf_allocVector(s->n_entries <= (uint64_t)INT_MAX ? INTSXP : REALSXP, (R_xlen_t)n_major + 1));
    for (i = 0; i <= n_major; i++) {
        if (TYPEOF(p) == INTSXP) INTEGER(p)[i] = (int)s->offsets[i];
        else REAL(p)[i] = (double)s->offsets[i];
    }
    SET_VECTOR_ELT(out, 2, j = Rf_allocVector(INTSXP, (R_xlen_t)s->n_entries));
    for (i = 0; i < s->n_entries; i++) INTEGER(j)[i] = (int)s->indices[i];
    SET_VECTOR_ELT(out, 3, v = Rf_allocVector(st, (R_xlen_t)s->n_entries));
    if (s->n_entries > 0) {
        if (st == REALSXP) memcpy(REAL(v), s->values, (size_t)s->n_entries * sizeof(double));
        else memcpy(st == LGLSXP ? LOGICAL(v) : INTEGER(v), s->values, (size_t)s->n_entries * sizeof(int));
    }
    SET_VECTOR_ELT(out, 3, mxr_narrow(x, v, type));
    UNPROTECT(1);
    return out;
}

static SEXP mxr_matrix_full(mxr_ctx *x, const mxr_rows *q, int flip)
{
    const double na = NA_REAL;
    const R_xlen_t nr = (R_xlen_t)q->count, nc = (R_xlen_t)q->m.n_cols;
    SEXPTYPE st = mxr_storage(q->m.elem_type);
    SEXP out, dim;
    moxi_dense d;
    int rc;
    if (nr > 0 && nc > R_XLEN_T_MAX / nr) mxr_stop(x, MOXI_E_LIMIT, "the matrix has more cells than R allows");
    for (;;) {
        out = PROTECT(Rf_allocVector(st, nr * nc));
        memset(&d, 0, sizeof d);
        d.type = st == REALSXP ? MOXI_FLOAT64 : MOXI_INT32;
        d.missing = st == REALSXP ? (const void *)&na : (const void *)&mxr_na_int;
        d.data = st == REALSXP ? (void *)REAL(out) : st == LGLSXP ? (void *)LOGICAL(out) : (void *)INTEGER(out);
        d.by_column = !flip;
        rc = moxi_read_matrix_dense(x->file, q->number, q->first, q->count, &d);
        if (rc != MOXI_E_RANGE || st != INTSXP) break;
        st = REALSXP; /* a value does not fit an R integer */
        UNPROTECT(1);
    }
    if (rc != MOXI_OK) mxr_fail(x, rc);
    out = mxr_narrow(x, out, q->m.elem_type);
    UNPROTECT(1);
    PROTECT(out);
    dim = PROTECT(Rf_allocVector(INTSXP, 2));
    INTEGER(dim)[0] = (int)(flip ? nc : nr);
    INTEGER(dim)[1] = (int)(flip ? nr : nc);
    Rf_setAttrib(out, R_DimSymbol, dim);
    UNPROTECT(2);
    return out;
}

SEXP moxi_r_matrix_rows(SEXP path, SEXP number, SEXP form, SEXP first, SEXP count)
{
    SEXP guard = PROTECT(mxr_guard()), out;
    mxr_ctx *x = (mxr_ctx *)R_ExternalPtrAddr(guard);
    const int no = Rf_asInteger(number), how = Rf_asInteger(form);
    const double from = Rf_asReal(first), n = Rf_asReal(count);
    mxr_rows q;
    int rounded;

    if (how == NA_INTEGER || how < 0 || how > 3) moxi_r_stop(MOXI_E_ARG, "form must be 0, 1, 2 or 3");
    mxr_open(x, path);
    memset(&q, 0, sizeof q);
    q.number = (uint32_t)no;
    if (no == NA_INTEGER || no < 0 || moxi_get_matrix(x->file, q.number, &q.m) != MOXI_OK)
        mxr_stop(x, MOXI_E_ARG, "the file has no such matrix");
    if (!(from >= 1.0 && from - 1.0 <= (double)q.m.n_rows) || (!ISNAN(n) && !(n >= 0.0 && n <= (double)q.m.n_rows - (from - 1.0))))
        mxr_stop(x, MOXI_E_ARG, "the matrix has no such rows");
    q.first = (uint64_t)(from - 1.0);
    q.count = ISNAN(n) ? q.m.n_rows - q.first : (uint64_t)n;
    if (q.count > (uint64_t)INT_MAX || q.m.n_cols > (uint64_t)INT_MAX)
        mxr_stop(x, MOXI_E_LIMIT, "the matrix has more rows or columns than R allows");
    out = PROTECT(how >= 2 ? mxr_matrix_sparse(x, &q, how == 3) : mxr_matrix_full(x, &q, how == 1));
    rounded = x->rounded;
    mxr_release(x);
    mxr_warn_rounded(rounded);
    UNPROTECT(2);
    return out;
}

SEXP moxi_r_matrix(SEXP path, SEXP number, SEXP form)
{
    SEXP first = PROTECT(Rf_ScalarReal(1.0)), count = PROTECT(Rf_ScalarReal(NA_REAL)), out = moxi_r_matrix_rows(path, number, form, first, count);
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
        result = PROTECT(Rf_mkString(moxi_status_class(rc)));
        Rf_setAttrib(out, Rf_install("result"), result);
        UNPROTECT(3);
    }
    UNPROTECT(1);
    return out;
}
