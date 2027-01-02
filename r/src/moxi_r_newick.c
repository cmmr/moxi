/*
 * moxi_r_newick.c - trees from and to Newick text, for R/tree.R.
 *
 * Everything that these routines allocate is from R_alloc(), so that an R error in the middle
 * leaves nothing behind.
 *
 * SPDX-License-Identifier: MIT
 */
#define R_NO_REMAP

#include "moxi_r_write.h"

#include "moxi.h"

#include <limits.h>
#include <string.h>

static void *transient(void *ctx, size_t n)
{
    (void)ctx;
    return (void *)R_alloc(n, 1);
}

static void leave(void *ctx, void *p)
{
    (void)ctx;
    (void)p; /* R frees it when the routine is done */
}

static moxi_allocator r_memory(void)
{
    moxi_allocator a;
    a.alloc = transient;
    a.release = leave;
    a.ctx = NULL;
    return a;
}

/* A character vector; NA and, for labels, the empty text have no ptr. */
static moxi_str *strs_of(SEXP x, int empty_is_none)
{
    const R_xlen_t n = Rf_xlength(x);
    moxi_str *s = (moxi_str *)R_alloc((size_t)n + 1, sizeof *s);
    R_xlen_t i;
    for (i = 0; i < n; i++) {
        SEXP c = STRING_ELT(x, i);
        s[i].ptr = NULL;
        s[i].len = 0;
        if (c == NA_STRING) continue;
        s[i].ptr = Rf_translateCharUTF8(c);
        s[i].len = (uint32_t)strlen(s[i].ptr);
        if (empty_is_none && s[i].len == 0) s[i].ptr = NULL;
    }
    return s;
}

static SEXP char_of(const moxi_str *s)
{
    return s->ptr != NULL ? Rf_mkCharLenCE(s->ptr, (int)s->len, CE_UTF8) : NA_STRING;
}

static SEXP strings_of(const moxi_str *s, uint64_t n)
{
    SEXP out = PROTECT(Rf_allocVector(STRSXP, (R_xlen_t)n));
    uint64_t i;
    for (i = 0; i < n; i++) SET_STRING_ELT(out, (R_xlen_t)i, char_of(&s[i]));
    UNPROTECT(1);
    return out;
}

static SEXP reals_of(const double *x, const uint8_t *has, uint64_t n)
{
    SEXP out;
    uint64_t i;
    if (x == NULL) return R_NilValue;
    out = Rf_allocVector(REALSXP, (R_xlen_t)n);
    for (i = 0; i < n; i++) REAL(out)[i] = MOXI_BIT(has, i) ? x[i] : NA_REAL;
    return out;
}

/* read_newick(text, ids, how, node_labels): ids is NULL for the tips as they come. Returns a list of
 *   rooted, parent, length, label, support   as in an object of class "moxi"
 *   tips         the names of the tips
 *   odd          a number that is no support value, so that all are names, or NA
 *   with_blanks  a tip that is left out and would be on the axis with blanks, or NA
 * or, when a tip is not on the axis, c(message, with_blanks). */
SEXP moxi_r_read_newick(SEXP text, SEXP ids, SEXP how, SEXP node_labels)
{
    static const char *const names[] = {"rooted", "parent", "length", "label", "support", "tips", "odd", "with_blanks"};
    enum { N = sizeof names / sizeof names[0] };
    moxi_newick_options o;
    moxi_newick read, placed;
    const moxi_newick *t = &read;
    moxi_tips tips;
    SEXP out, parent, list_names;
    const char *s = Rf_translateCharUTF8(STRING_ELT(text, 0));
    char msg[400] = "";
    uint64_t i, m;
    int rc, k;
    memset(&o, 0, sizeof o);
    memset(&tips, 0, sizeof tips);
    o.allocator = r_memory();
    o.node_labels = Rf_asInteger(node_labels);
    o.errbuf = msg;
    o.errbuf_size = sizeof msg;
    rc = moxi_read_newick(s, strlen(s), &o, &read);
    if (rc == MOXI_OK && ids != R_NilValue) {
        rc = moxi_place_tips(&read, strs_of(ids, 0), (uint64_t)Rf_xlength(ids), Rf_asInteger(how), &placed, &tips, msg, sizeof msg);
        t = &placed;
        if (rc == MOXI_E_ARG && tips.n_unknown > 0) {
            out = PROTECT(Rf_allocVector(STRSXP, 2));
            SET_STRING_ELT(out, 0, Rf_mkCharCE(msg, CE_UTF8));
            SET_STRING_ELT(out, 1, char_of(&tips.with_blanks));
            UNPROTECT(1);
            return out;
        }
    }
    if (rc != MOXI_OK) moxi_r_stop(rc, msg);
    if (t->n_nodes > INT_MAX) moxi_r_stop(MOXI_E_LIMIT, "the tree has too many nodes for R");
    m = t->n_nodes - t->n_tips;
    out = PROTECT(Rf_allocVector(VECSXP, N));
    list_names = Rf_allocVector(STRSXP, N);
    Rf_setAttrib(out, R_NamesSymbol, list_names);
    for (k = 0; k < N; k++) SET_STRING_ELT(list_names, k, Rf_mkChar(names[k]));
    SET_VECTOR_ELT(out, 0, Rf_ScalarLogical(t->rooted));
    parent = Rf_allocVector(INTSXP, (R_xlen_t)t->n_nodes);
    SET_VECTOR_ELT(out, 1, parent);
    for (i = 0; i < t->n_nodes; i++) INTEGER(parent)[i] = t->parent[i] == MOXI_NONE ? NA_INTEGER : (int)t->parent[i] + 1;
    SET_VECTOR_ELT(out, 2, reals_of(t->length, t->has_length, t->n_nodes));
    if (t->label != NULL) SET_VECTOR_ELT(out, 3, strings_of(t->label, m));
    SET_VECTOR_ELT(out, 4, reals_of(t->support, t->has_support, m));
    SET_VECTOR_ELT(out, 5, strings_of(t->tip, t->n_tips));
    SET_VECTOR_ELT(out, 6, strings_of(&read.odd_number, 1));
    SET_VECTOR_ELT(out, 7, strings_of(&tips.with_blanks, 1));
    UNPROTECT(1);
    return out;
}

typedef struct text {
    char *p;
    size_t n, cap;
} text;

static int text_put(void *ctx, const void *p, size_t n)
{
    text *t = (text *)ctx;
    if (t->cap - t->n < n) {
        const size_t cap = 2 * t->cap + n + 4096;
        char *q = R_alloc(cap, 1);
        if (t->n > 0) memcpy(q, t->p, t->n);
        t->p = q;
        t->cap = cap;
    }
    memcpy(t->p + t->n, p, n);
    t->n += n;
    return 0;
}

static double *numbers_of(SEXP x, uint64_t n, uint8_t **has)
{
    uint64_t i;
    *has = NULL;
    if (x == R_NilValue) return NULL;
    if (TYPEOF(x) != REALSXP || (uint64_t)Rf_xlength(x) != n) moxi_r_stop(MOXI_E_ARG, "a part of the tree has the wrong length");
    *has = (uint8_t *)R_alloc((size_t)(n + 7) / 8 + 1, 1);
    memset(*has, 0, (size_t)(n + 7) / 8 + 1);
    for (i = 0; i < n; i++)
        if (!R_IsNA(REAL(x)[i])) (*has)[i >> 3] = (uint8_t)((*has)[i >> 3] | 1u << (i & 7));
    return REAL(x);
}

/* write_newick(ids, rooted, parent, length, label, support) -> the text */
SEXP moxi_r_write_newick(SEXP ids, SEXP rooted, SEXP parent, SEXP length, SEXP label, SEXP support)
{
    moxi_newick t;
    moxi_sink sink;
    text out = {NULL, 0, 0};
    char msg[256] = "";
    uint64_t i;
    int rc;
    memset(&t, 0, sizeof t);
    t.allocator = r_memory();
    t.n_tips = (uint64_t)Rf_xlength(ids);
    t.n_nodes = (uint64_t)Rf_xlength(parent);
    if (t.n_nodes < t.n_tips || (label != R_NilValue && (uint64_t)Rf_xlength(label) != t.n_nodes - t.n_tips)) moxi_r_stop(MOXI_E_ARG, "a part of the tree has the wrong length");
    t.rooted = Rf_asLogical(rooted) != 0;
    t.tip = strs_of(ids, 0);
    t.parent = (uint32_t *)R_alloc((size_t)t.n_nodes + 1, sizeof *t.parent);
    for (i = 0; i < t.n_nodes; i++) t.parent[i] = INTEGER(parent)[i] == NA_INTEGER ? MOXI_NONE : (uint32_t)INTEGER(parent)[i] - 1;
    t.length = numbers_of(length, t.n_nodes, &t.has_length);
    t.support = numbers_of(support, t.n_nodes - t.n_tips, &t.has_support);
    if (label != R_NilValue) t.label = strs_of(label, 1);
    sink.write = text_put;
    sink.ctx = &out;
    rc = moxi_write_newick(&t, &sink, msg, sizeof msg);
    if (rc != MOXI_OK) moxi_r_stop(rc, msg);
    if (out.n > INT_MAX) moxi_r_stop(MOXI_E_LIMIT, "the text is too long for R");
    return Rf_ScalarString(Rf_mkCharLenCE(out.p, (int)out.n, CE_UTF8));
}
