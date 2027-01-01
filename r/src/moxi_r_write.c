/*
 * moxi_r_write.c - writes moxi files for the R package 'moxi'.
 *
 * R code prepares plain vectors and calls the routines below in the order the
 * format needs. The library takes the vectors as they are in memory, finds the
 * NAs, and chooses the stored types and the layout of matrices. The open writer
 * is an external pointer: it is closed by moxi_r_writer_close, or by the
 * garbage collector. Working memory comes from R_alloc, so an R error at any
 * point leaks nothing. Errors have the classes that moxi_r_read.c describes.
 *
 * Numbers of records are integers that count from 0; NA stands for "none".
 *
 * SPDX-License-Identifier: MIT
 */
#define R_NO_REMAP

#include "moxi.h"

#include <R.h>
#include <Rinternals.h>

#include <float.h>
#include <limits.h>
#include <math.h>
#include <string.h>

#include "moxi_r_write.h"

/* ---- the writer handle ----------------------------------------------------- */

static void mxw_finalize(SEXP ptr)
{
    moxi_writer *w = (moxi_writer *)R_ExternalPtrAddr(ptr);
    R_ClearExternalPtr(ptr);
    moxi_writer_close(w);
}

static moxi_writer *mxw_get(SEXP ptr)
{
    moxi_writer *w = TYPEOF(ptr) == EXTPTRSXP ? (moxi_writer *)R_ExternalPtrAddr(ptr) : NULL;
    if (w == NULL) moxi_r_stop(MOXI_E_ARG, "the writer is closed");
    return w;
}

static void mxw_check(const moxi_writer *w, int rc)
{
    if (rc != MOXI_OK) moxi_r_stop(rc, moxi_writer_errmsg(w));
}

NORET static void mxw_stop(const char *what) { moxi_r_stop(MOXI_E_ARG, what); }

static uint32_t mxw_no(SEXP x)
{
    int v = Rf_asInteger(x);
    return v == NA_INTEGER || v < 0 ? MOXI_NONE : (uint32_t)v;
}

static const char *mxw_text(SEXP x)
{
    if (TYPEOF(x) != STRSXP || XLENGTH(x) != 1 || STRING_ELT(x, 0) == NA_STRING) mxw_stop("a name must be one string");
    return Rf_translateCharUTF8(STRING_ELT(x, 0));
}

/* A file name for the library, which wants UTF-8 on Windows and elsewhere the
 * bytes of the name. */
static const char *mxw_path(SEXP path)
{
    const char *p;
    if (TYPEOF(path) != STRSXP || XLENGTH(path) != 1 || STRING_ELT(path, 0) == NA_STRING)
        mxw_stop("the file name must be one string");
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
 * before that. With `lock`, a file at which another writer is gives NULL: R waits, since
 * it can be interrupted there. */
SEXP moxi_r_writer_open(SEXP path, SEXP level, SEXP chunk_entries, SEXP validate, SEXP lock)
{
    SEXP ptr = PROTECT(R_MakeExternalPtr(NULL, R_NilValue, R_NilValue));
    moxi_writer_options o;
    moxi_writer *w = NULL;
    const char *p = mxw_path(path);
    char err[300] = "";
    const double chunk = Rf_asReal(chunk_entries);
    const int lv = Rf_asInteger(level);
    int rc;
    moxi_writer_options_init(&o);
    if (lv == NA_INTEGER) o.codec = MOXI_CODEC_NONE;
    else o.level = lv;
    if (chunk >= 1.0 && chunk < 9e15) o.chunk_entries = (uint64_t)chunk;
    o.validate = Rf_asLogical(validate) == TRUE;
    o.lock = Rf_asLogical(lock) == TRUE ? MOXI_LOCK_TRY : MOXI_LOCK_NONE;
    o.errbuf = err;
    o.errbuf_size = sizeof err;
    R_RegisterCFinalizerEx(ptr, mxw_finalize, TRUE);
    rc = moxi_writer_open_path(p, &o, &w);
    if (rc == MOXI_E_BUSY) {
        UNPROTECT(1);
        return R_NilValue;
    }
    if (rc != MOXI_OK) moxi_r_stop(rc, err);
    R_SetExternalPtrAddr(ptr, w);
    UNPROTECT(1);
    return ptr;
}

/* A writer that makes a dataset in memory, for moxi_r_add_dataset. */
SEXP moxi_r_dataset_open(void)
{
    SEXP ptr = PROTECT(R_MakeExternalPtr(NULL, R_NilValue, R_NilValue));
    moxi_writer *w = NULL;
    int rc;
    R_RegisterCFinalizerEx(ptr, mxw_finalize, TRUE);
    rc = moxi_writer_open_dataset(NULL, &w);
    if (rc != MOXI_OK) moxi_r_stop(rc, moxi_strerror(rc));
    R_SetExternalPtrAddr(ptr, w);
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
    moxi_writer *w = mxw_get(ptr);
    uint8_t sha[32];
    char text[65];
    mxw_check(w, moxi_set_file_written(w, (int64_t)Rf_asReal(written)));
    mxw_check(w, moxi_set_file_writer(w, mxw_text(program)));
    mxw_check(w, moxi_writer_finish(w));
    mxw_check(w, moxi_writer_sha256(w, sha));
    moxi_sha256_text(sha, text);
    return Rf_mkString(text);
}

/* The strings of a vector, for the duration of the call. */
static const char *const *mxw_texts(SEXP x, uint32_t *n)
{
    const char **out;
    R_xlen_t i;
    if (x == R_NilValue) return NULL;
    if (TYPEOF(x) != STRSXP || XLENGTH(x) > INT_MAX) mxw_stop("this must be text");
    *n = (uint32_t)XLENGTH(x);
    out = (const char **)R_alloc((size_t)*n + 1, sizeof *out); /* not NULL, also for none */
    for (i = 0; i < XLENGTH(x); i++) out[i] = Rf_translateCharUTF8(STRING_ELT(x, i));
    return out;
}

/* Puts all of a file into a writer that has nothing yet, with one more row in its history:
 * the time in microseconds; the program, its version, what was done and the settings; and in
 * `details` the citations, the inputs, the environment and the duration, or NULL for each. */
SEXP moxi_r_add_file(SEXP ptr, SEXP path, SEXP when, SEXP texts, SEXP details)
{
    moxi_writer *w = mxw_get(ptr);
    const int64_t time = (int64_t)Rf_asReal(when);
    moxi_step step;
    if (TYPEOF(texts) != STRSXP || XLENGTH(texts) != 4) mxw_stop("a step has four texts");
    if (TYPEOF(details) != VECSXP || XLENGTH(details) != 4) mxw_stop("a step has four details");
    memset(&step, 0, sizeof step);
    step.time = &time;
    step.tool = Rf_translateCharUTF8(STRING_ELT(texts, 0));
    step.version = Rf_translateCharUTF8(STRING_ELT(texts, 1));
    step.action = Rf_translateCharUTF8(STRING_ELT(texts, 2));
    step.parameters = Rf_translateCharUTF8(STRING_ELT(texts, 3));
    step.citations = mxw_texts(VECTOR_ELT(details, 0), &step.n_citations);
    step.inputs = mxw_texts(VECTOR_ELT(details, 1), &step.n_inputs);
    if (VECTOR_ELT(details, 2) != R_NilValue) step.environment = mxw_text(VECTOR_ELT(details, 2));
    if (VECTOR_ELT(details, 3) != R_NilValue) step.duration = REAL(VECTOR_ELT(details, 3));
    mxw_check(w, moxi_add_file(w, mxw_path(path), &step));
    return R_NilValue;
}

/* Turns a field of a dataset that is being made, text or an enum, into a ref to an axis. */
SEXP moxi_r_link_field(SEXP ptr, SEXP field, SEXP axis)
{
    moxi_writer *w = mxw_get(ptr);
    mxw_check(w, moxi_link_field(w, mxw_no(field), mxw_no(axis)));
    return R_NilValue;
}

/* Completes the dataset that the writer `from` makes, and puts all of it into the writer of a
 * file that has nothing yet. With `no_default`, all but the attribute `default`. */
SEXP moxi_r_add_dataset(SEXP ptr, SEXP from, SEXP no_default)
{
    moxi_writer *w = mxw_get(ptr), *m = mxw_get(from);
    moxi_file *d = NULL;
    moxi_change change;
    moxi_object old;
    int rc;
    mxw_check(m, moxi_writer_finish_dataset(m, &d));
    memset(&change, 0, sizeof change);
    old.kind = MOXI_ATTRIBUTE;
    old.number = moxi_find_attr(d, MOXI_OWNER_FILE, 0, "default", 7);
    change.drop = &old;
    change.n_drop = Rf_asLogical(no_default) == TRUE && old.number != MOXI_NONE;
    rc = moxi_add_dataset(w, d, &change);
    moxi_close(d);
    mxw_check(w, rc);
    return R_NilValue;
}

SEXP moxi_r_library_version(void) { return Rf_mkString(MOXI_LIBRARY_VERSION); }

/* What the format wants the value of a key to be, or "" when it does not register
 * the key for this kind of owner. */
SEXP moxi_r_key_type(SEXP owner_type, SEXP key)
{
    const char *k = mxw_text(key);
    const moxi_key *known = moxi_key_info((uint8_t)Rf_asInteger(owner_type), k, strlen(k));
    return Rf_mkString(known != NULL ? known->type : "");
}

/* ---- numbers ---------------------------------------------------------------- */

/* A vector as the library takes it. `store` is 0 for the kind that it has, or the
 * code of what it is to be stored as. */
static moxi_values mxw_values(SEXP x, SEXP store)
{
    static const int na_int = INT_MIN; /* NA_INTEGER and NA_LOGICAL */
    static double na_real;
    moxi_values v;
    const int code = Rf_asInteger(store);
    memset(&v, 0, sizeof v);
    na_real = NA_REAL;
    v.type = MOXI_INT32;
    v.missing = &na_int;
    v.store = (uint8_t)(code == NA_INTEGER || code < 0 || code > UINT8_MAX ? UINT8_MAX : code);
    switch (TYPEOF(x)) {
    case LGLSXP:
        v.data = LOGICAL(x);
        if (v.store == 0) v.store = MOXI_BOOL;
        break;
    case INTSXP: v.data = INTEGER(x); break;
    case REALSXP:
        v.data = REAL(x);
        v.type = MOXI_FLOAT64;
        v.missing = &na_real;
        break;
    default: mxw_stop("expected a logical, integer or double vector");
    }
    return v;
}

/* Can every element be stored as this and stay the same number? */
SEXP moxi_r_can_store(SEXP x, SEXP store)
{
    moxi_values v = mxw_values(x, store);
    uint8_t type;
    return Rf_ScalarLogical(moxi_stored_type(&v, (uint64_t)XLENGTH(x), &type) == MOXI_OK);
}

/* The nearest float32 values, as doubles. */
SEXP moxi_r_as_float32(SEXP x)
{
    R_xlen_t i, n = XLENGTH(x);
    SEXP out = PROTECT(Rf_duplicate(x));
    double *d;
    if (TYPEOF(x) != REALSXP) mxw_stop("expected a double vector");
    d = REAL(out);
    for (i = 0; i < n; i++) {
        if (ISNAN(d[i]) || !R_FINITE(d[i])) continue;
        if (fabs(d[i]) > (double)FLT_MAX) mxw_stop("a value is too large for float32");
        d[i] = (double)(float)d[i];
    }
    UNPROTECT(1);
    return out;
}

/* ---- arrays ------------------------------------------------------------------ */

/* A zeroed buffer from R_alloc, aligned for doubles. */
static void *mxw_zeroed(R_xlen_t n, size_t size)
{
    void *p = R_alloc((size_t)n + 1, (int)size);
    memset(p, 0, ((size_t)n + 1) * size);
    return p;
}

SEXP moxi_r_add_strings(SEXP ptr, SEXP x)
{
    moxi_writer *w = mxw_get(ptr);
    R_xlen_t i, n = XLENGTH(x);
    const char **strs;
    uint32_t no;
    if (TYPEOF(x) != STRSXP) mxw_stop("expected a character vector");
    strs = (const char **)mxw_zeroed(n, sizeof *strs);
    for (i = 0; i < n; i++) strs[i] = STRING_ELT(x, i) == NA_STRING ? NULL : Rf_translateCharUTF8(STRING_ELT(x, i));
    mxw_check(w, moxi_add_strings(w, strs, NULL, (uint64_t)n, &no));
    return Rf_ScalarInteger((int)no);
}

/* A logical, integer or double vector. Entries of an axis, for the logical type
 * ref, count from 0 here. */
SEXP moxi_r_add_values(SEXP ptr, SEXP x, SEXP store, SEXP logical, SEXP axis)
{
    moxi_writer *w = mxw_get(ptr);
    moxi_values v = mxw_values(x, store);
    uint32_t no;
    mxw_check(w, moxi_add_values(w, &v, (uint64_t)XLENGTH(x), (uint8_t)Rf_asInteger(logical), mxw_no(axis), &no));
    return Rf_ScalarInteger((int)no);
}

/* Codes from 0 into the array of strings `levels`. */
SEXP moxi_r_add_enum(SEXP ptr, SEXP codes, SEXP levels, SEXP ordered)
{
    moxi_writer *w = mxw_get(ptr);
    SEXP any = PROTECT(Rf_ScalarInteger(0));
    moxi_values v = mxw_values(codes, any);
    uint32_t no;
    mxw_check(w, moxi_add_enum(w, &v, (uint64_t)XLENGTH(codes), mxw_no(levels), Rf_asLogical(ordered) == TRUE, &no));
    UNPROTECT(1);
    return Rf_ScalarInteger((int)no);
}

/* Lists: the length of each as a double, NA when it is missing, and the array that
 * has their elements end to end. */
SEXP moxi_r_add_list(SEXP ptr, SEXP lengths, SEXP child)
{
    moxi_writer *w = mxw_get(ptr);
    R_xlen_t i, n = XLENGTH(lengths);
    moxi_array_spec a;
    uint64_t *off;
    uint8_t *valid;
    uint32_t no;
    if (TYPEOF(lengths) != REALSXP) mxw_stop("expected a double vector");
    off = (uint64_t *)mxw_zeroed(n + 1, sizeof *off);
    valid = (uint8_t *)mxw_zeroed(n / 8 + 1, 1);
    for (i = 0; i < n; i++) {
        const double len = REAL(lengths)[i];
        off[i + 1] = off[i];
        if (ISNAN(len)) continue;
        off[i + 1] += (uint64_t)len;
        valid[i >> 3] |= (uint8_t)(1u << (i & 7));
    }
    memset(&a, 0, sizeof a);
    a.type = MOXI_LIST;
    a.child_array = mxw_no(child);
    a.length = (uint64_t)n;
    a.validity = valid;
    a.data = off;
    mxw_check(w, moxi_add_array(w, &a, &no));
    return Rf_ScalarInteger((int)no);
}

/* ---- objects ------------------------------------------------------------------- */

SEXP moxi_r_add_axis(SEXP ptr, SEXP name, SEXP feature, SEXP ids)
{
    moxi_writer *w = mxw_get(ptr);
    const char *nm = mxw_text(name);
    uint32_t no;
    mxw_check(w, moxi_add_axis(w, nm, strlen(nm), Rf_asLogical(feature) == TRUE, mxw_no(ids), &no));
    return Rf_ScalarInteger((int)no);
}

SEXP moxi_r_add_field(SEXP ptr, SEXP owner_type, SEXP owner, SEXP name, SEXP array, SEXP reason)
{
    moxi_writer *w = mxw_get(ptr);
    const char *nm = mxw_text(name);
    uint32_t no;
    mxw_check(w, moxi_add_field(w, (uint8_t)Rf_asInteger(owner_type), mxw_no(owner), nm, strlen(nm), mxw_no(array),
                                mxw_no(reason), &no));
    return Rf_ScalarInteger((int)no);
}

SEXP moxi_r_add_attr(SEXP ptr, SEXP owner_type, SEXP owner, SEXP key, SEXP array, SEXP scalar)
{
    moxi_writer *w = mxw_get(ptr);
    const char *nm = mxw_text(key);
    mxw_check(w, moxi_add_attr(w, (uint8_t)Rf_asInteger(owner_type), mxw_no(owner), nm, strlen(nm), mxw_no(array),
                               Rf_asLogical(scalar) == TRUE));
    return R_NilValue;
}

/* arrays: the numbers of the parent, length, label and support arrays. */
SEXP moxi_r_add_tree(SEXP ptr, SEXP name, SEXP axis, SEXP rooted, SEXP n_nodes, SEXP arrays)
{
    moxi_writer *w = mxw_get(ptr);
    moxi_tree_spec t;
    uint32_t no, a[4];
    int i;
    if (TYPEOF(arrays) != INTSXP || XLENGTH(arrays) != 4) mxw_stop("arrays must hold four integers");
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
    mxw_check(w, moxi_add_tree(w, &t, &no));
    return Rf_ScalarInteger((int)no);
}

SEXP moxi_r_add_hierarchy(SEXP ptr, SEXP name, SEXP axis, SEXP fields, SEXP confidence)
{
    moxi_writer *w = mxw_get(ptr);
    const char *nm = mxw_text(name);
    R_xlen_t i, n = XLENGTH(fields);
    uint32_t no, *f, *c;
    if (TYPEOF(fields) != INTSXP || TYPEOF(confidence) != INTSXP || XLENGTH(confidence) != n || n > INT_MAX)
        mxw_stop("fields and confidence must be integers of one length");
    f = (uint32_t *)mxw_zeroed(n, sizeof *f);
    c = (uint32_t *)mxw_zeroed(n, sizeof *c);
    for (i = 0; i < n; i++) {
        f[i] = INTEGER(fields)[i] == NA_INTEGER ? MOXI_NONE : (uint32_t)INTEGER(fields)[i];
        c[i] = INTEGER(confidence)[i] == NA_INTEGER ? MOXI_NONE : (uint32_t)INTEGER(confidence)[i];
    }
    mxw_check(w, moxi_add_hierarchy(w, nm, strlen(nm), mxw_no(axis), f, c, (uint32_t)n, &no));
    return Rf_ScalarInteger((int)no);
}

/* ---- matrices -------------------------------------------------------------------- */

/* Adds a whole matrix.
 *
 *   axes      integer(4): row axis, column axis, row map array, column map
 *             array. A symmetric matrix has no column map, since the row map is
 *             for both sides
 *   dim       integer(2)
 *   unlisted  TRUE: a cell that p and i do not list is missing, and not zero
 *   store     as for moxi_r_add_values
 *   x, p, i   p and i NULL: x holds the cells of an R matrix. Otherwise these are
 *             the slots of a "CsparseMatrix" */
SEXP moxi_r_add_matrix(SEXP ptr, SEXP name, SEXP axes, SEXP dim, SEXP symmetric, SEXP unlisted, SEXP store, SEXP x, SEXP p, SEXP i)
{
    moxi_writer *w = mxw_get(ptr);
    moxi_matrix_spec ms;
    moxi_cells c;
    uint32_t no, a[4];
    int k;
    if (TYPEOF(axes) != INTSXP || XLENGTH(axes) != 4 || TYPEOF(dim) != INTSXP || XLENGTH(dim) != 2 || INTEGER(dim)[0] < 0 ||
        INTEGER(dim)[1] < 0)
        mxw_stop("invalid matrix description");
    for (k = 0; k < 4; k++) a[k] = INTEGER(axes)[k] == NA_INTEGER ? MOXI_NONE : (uint32_t)INTEGER(axes)[k];
    memset(&ms, 0, sizeof ms);
    ms.name = mxw_text(name);
    ms.name_len = strlen(ms.name);
    ms.row_axis = a[0];
    ms.col_axis = a[1];
    ms.row_map = a[2];
    ms.col_map = a[3];
    ms.n_rows = (uint64_t)INTEGER(dim)[0];
    ms.n_cols = (uint64_t)INTEGER(dim)[1];
    ms.symmetric = Rf_asLogical(symmetric) == TRUE;
    memset(&c, 0, sizeof c);
    c.values = mxw_values(x, store);
    c.by_column = 1;
    if (p != R_NilValue) {
        if (TYPEOF(p) != INTSXP || TYPEOF(i) != INTSXP || (uint64_t)XLENGTH(p) != ms.n_cols + 1 || XLENGTH(i) != XLENGTH(x))
            mxw_stop("invalid sparse matrix");
        c.offsets = INTEGER(p);
        c.indices = INTEGER(i);
        c.offsets_type = c.indices_type = MOXI_INT32;
        c.n_entries = (uint64_t)XLENGTH(x);
        c.unlisted_missing = Rf_asLogical(unlisted) == TRUE;
    } else if ((uint64_t)XLENGTH(x) != ms.n_rows * ms.n_cols) { /* both are below 2^31 */
        mxw_stop("invalid matrix");
    }
    mxw_check(w, moxi_write_matrix(w, &ms, &c, &no));
    return Rf_ScalarInteger((int)no);
}
