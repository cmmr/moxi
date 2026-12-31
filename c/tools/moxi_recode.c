/*
 * moxi_recode - read a moxi file with the reader and write it again with the
 * writer. A test tool: the output must hold the same logical content.
 *
 * usage: moxi_recode [--raw] [--none] IN OUT
 *
 *   default  matrices are read whole and handed to the high-level writer,
 *            which chooses the integer width, layout and chunking afresh; the
 *            result is then read back and compared cell by cell. Floating-point
 *            numbers become float64. Matrices of bools are copied as with --raw
 *   --raw    matrices are copied chunk by chunk through the low-level writer
 *   --none   write without compression
 */
#include "moxi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static moxi_file *in;
static moxi_writer *out;
static uint32_t *amap; /* input array number -> output array number */

static int fail_in(const char *what, int rc)
{
    fprintf(stderr, "moxi_recode: %s: %s: %s\n", what, moxi_strerror(rc), moxi_errmsg(in));
    return rc;
}

static int fail_out(const char *what, int rc)
{
    fprintf(stderr, "moxi_recode: %s: %s: %s\n", what, moxi_strerror(rc), moxi_writer_errmsg(out));
    return rc;
}

/* Copies one array (children first) and returns its number in the output. */
static int copy_array(uint32_t no, uint32_t *out_no)
{
    moxi_array a;
    moxi_array_spec s;
    uint32_t child = MOXI_NONE;
    int rc;
    if (no == MOXI_NONE) {
        *out_no = MOXI_NONE;
        return MOXI_OK;
    }
    if (amap[no] != MOXI_NONE) {
        *out_no = amap[no];
        return MOXI_OK;
    }
    if ((rc = moxi_read_array(in, no, &a)) != MOXI_OK) return fail_in("read array", rc);
    if (a.child_array != MOXI_NONE && (rc = copy_array(a.child_array, &child)) != MOXI_OK) {
        moxi_free_array(in, &a);
        return rc;
    }
    memset(&s, 0, sizeof s);
    s.type = a.type;
    s.logical = a.logical;
    s.flags = a.flags;
    s.child_array = child;
    s.logical_param = a.logical_param;
    s.length = a.length;
    s.validity = a.validity;
    s.data = a.data;
    s.extra = a.extra;
    rc = moxi_add_array(out, &s, out_no);
    moxi_free_array(in, &a);
    if (rc != MOXI_OK) return fail_out("add array", rc);
    amap[no] = *out_no;
    return MOXI_OK;
}

/* Reads a matrix in compressed rows, with integers as int64 or uint64 and
 * everything else as double, so that both files give the same types. */
static int read_cells(moxi_file *f, uint32_t no, moxi_sparse *s)
{
    moxi_matrix m;
    int rc = moxi_get_matrix(f, no, &m);
    if (rc != MOXI_OK) return rc;
    memset(s, 0, sizeof *s);
    s->type = m.elem_type < MOXI_FLOAT32 ? MOXI_INT64 : MOXI_FLOAT64;
    rc = moxi_read_matrix_sparse(f, no, 0, MOXI_ALL, s);
    if (rc != MOXI_E_RANGE) return rc;
    s->type = MOXI_UINT64;
    return moxi_read_matrix_sparse(f, no, 0, MOXI_ALL, s);
}

/* Cell c of a row whose next entry is *at: 0 is missing, 1 present; its bytes go to *v. */
static int next_cell(const moxi_sparse *s, uint64_t row, uint32_t c, uint64_t *at, uint64_t *v)
{
    int ok = !s->implicit_missing;
    *v = 0;
    if (*at < s->offsets[row + 1] && s->indices[*at] == c) {
        ok = s->validity == NULL || MOXI_BIT(s->validity, *at);
        *v = ((const uint64_t *)s->values)[*at];
        ++*at;
    }
    return ok;
}

/* The same values, and the same cells missing? What is stored may differ. */
static int same_cells(const moxi_sparse *a, const moxi_sparse *b)
{
    uint64_t r, i, j, x, y;
    uint32_t c;
    if (a->n_rows != b->n_rows || a->n_cols != b->n_cols || a->n_missing != b->n_missing || a->type != b->type) return 0;
    for (r = 0; r < a->n_rows; r++) {
        i = a->offsets[r];
        j = b->offsets[r];
        for (c = 0; c < a->n_cols; c++) {
            const int ok = next_cell(a, r, c, &i, &x);
            double u, v;
            if (ok != next_cell(b, r, c, &j, &y)) return 0;
            if (!ok || x == y) continue;
            memcpy(&u, &x, sizeof u);
            memcpy(&v, &y, sizeof v);
            if (a->type != MOXI_FLOAT64 || (u != v && !(u != u && v != v))) return 0; /* there are many NaNs */
        }
    }
    return 1;
}

/* On every way out: a file that is not finished is removed. */
static void close_writer(void)
{
    moxi_writer_close(out);
    out = NULL;
}

int main(int argc, char **argv)
{
    moxi_open_options oo;
    moxi_writer_options wo;
    moxi_info info;
    char err[256] = "";
    const char *in_path = NULL, *out_path = NULL;
    uint32_t i, k, x;
    int rc, raw = 0, argi;

    moxi_writer_options_init(&wo);
    wo.allow_unregistered_keys = 1; /* a copy keeps the keys it reads */
    for (argi = 1; argi < argc; argi++) {
        if (strcmp(argv[argi], "--raw") == 0) raw = 1;
        else if (strcmp(argv[argi], "--none") == 0) wo.codec = MOXI_CODEC_NONE;
        else if (in_path == NULL) in_path = argv[argi];
        else if (out_path == NULL) out_path = argv[argi];
    }
    if (in_path == NULL || out_path == NULL) {
        fprintf(stderr, "usage: moxi_recode [--raw] [--none] IN OUT\n");
        return 2;
    }
    memset(&oo, 0, sizeof oo);
    oo.errbuf = err;
    oo.errbuf_size = sizeof err;
    wo.errbuf = err;
    wo.errbuf_size = sizeof err;
    if ((rc = moxi_open_path(in_path, &oo, &in)) != MOXI_OK) {
        fprintf(stderr, "moxi_recode: %s: %s\n", moxi_strerror(rc), err);
        return 1;
    }
    if ((rc = moxi_validate(in)) != MOXI_OK) return fail_in("validate", rc);
    if ((rc = moxi_writer_open_path(out_path, &wo, &out)) != MOXI_OK) {
        fprintf(stderr, "moxi_recode: %s\n", err);
        return 1;
    }
    atexit(close_writer);
    moxi_get_info(in, &info);
    amap = (uint32_t *)malloc((size_t)(info.n_arrays + 1) * sizeof *amap);
    if (amap == NULL) return 1;
    memset(amap, 0xFF, (size_t)(info.n_arrays + 1) * sizeof *amap);

    for (i = 0; i < info.n_axes; i++) {
        moxi_axis a;
        moxi_get_axis(in, i, &a);
        if ((rc = copy_array(a.ids_array, &x)) != MOXI_OK) return 1;
        if ((rc = moxi_add_axis(out, a.name.ptr, a.name.len, a.is_feature, x, NULL)) != MOXI_OK) return fail_out("axis", rc);
    }
    for (i = 0; i < info.n_matrices; i++) {
        moxi_matrix m;
        moxi_matrix_spec ms;
        uint32_t mno;
        moxi_get_matrix(in, i, &m);
        memset(&ms, 0, sizeof ms);
        ms.name = m.name.ptr;
        ms.name_len = m.name.len;
        ms.row_axis = m.row_axis;
        ms.col_axis = m.col_axis;
        ms.n_rows = m.n_rows;
        ms.n_cols = m.n_cols;
        ms.symmetric = (m.flags & MOXI_MATRIX_SYMMETRIC) != 0;
        if (copy_array(m.row_map, &ms.row_map) != MOXI_OK || copy_array(m.col_map, &ms.col_map) != MOXI_OK) return 1;
        if (raw || m.elem_type == MOXI_BOOL) {
            if ((rc = moxi_begin_matrix(out, &ms, m.elem_type, (m.flags & MOXI_MATRIX_SPARSE) != 0 ? MOXI_LAYOUT_SPARSE : MOXI_LAYOUT_DENSE,
                                        (m.flags & MOXI_MATRIX_IMPLICIT_MISSING) != 0 ? MOXI_IMPLICIT_MISSING : 0, &mno)) != MOXI_OK) return fail_out("matrix", rc);
            for (k = 0; k < m.n_chunks; k++) {
                moxi_chunk c;
                uint32_t v, ix, of;
                moxi_get_chunk(in, m.first_chunk + k, &c);
                if (copy_array(c.values_array, &v) != MOXI_OK || copy_array(c.indices_array, &ix) != MOXI_OK ||
                    copy_array(c.offsets_array, &of) != MOXI_OK)
                    return 1;
                if ((rc = moxi_add_chunk(out, mno, c.row_count, v, ix, of)) != MOXI_OK) return fail_out("chunk", rc);
            }
        } else {
            moxi_sparse s;
            moxi_cells c;
            if ((rc = read_cells(in, i, &s)) != MOXI_OK) return fail_in("read matrix", rc);
            memset(&c, 0, sizeof c);
            c.values.data = s.values;
            c.values.type = s.type;
            c.values.validity = s.validity;
            c.offsets = s.offsets;
            c.offsets_type = MOXI_UINT64;
            c.indices = s.indices;
            c.indices_type = MOXI_UINT32;
            c.n_entries = s.n_entries;
            c.unlisted_missing = s.implicit_missing;
            rc = moxi_write_matrix(out, &ms, &c, &mno);
            moxi_free_sparse(in, &s);
            if (rc != MOXI_OK) return fail_out("write matrix", rc);
        }
    }
    for (i = 0; i < info.n_fields; i++) {
        moxi_field f;
        uint32_t r;
        moxi_get_field(in, i, &f);
        if (copy_array(f.array, &x) != MOXI_OK || copy_array(f.reason_array, &r) != MOXI_OK) return 1;
        if ((rc = moxi_add_field(out, f.owner_type, f.owner, f.name.ptr, f.name.len, x, r, NULL)) != MOXI_OK)
            return fail_out("field", rc);
    }
    for (i = 0; i < info.n_trees; i++) {
        moxi_tree t;
        moxi_tree_spec ts;
        moxi_get_tree(in, i, &t);
        memset(&ts, 0, sizeof ts);
        ts.name = t.name.ptr;
        ts.name_len = t.name.len;
        ts.axis = t.axis;
        ts.rooted = (t.flags & MOXI_TREE_ROOTED) != 0;
        ts.n_nodes = t.n_nodes;
        if (copy_array(t.parent_array, &ts.parent_array) != MOXI_OK || copy_array(t.length_array, &ts.length_array) != MOXI_OK ||
            copy_array(t.label_array, &ts.label_array) != MOXI_OK || copy_array(t.support_array, &ts.support_array) != MOXI_OK)
            return 1;
        if ((rc = moxi_add_tree(out, &ts, NULL)) != MOXI_OK) return fail_out("tree", rc);
    }
    for (i = 0; i < info.n_hierarchies; i++) {
        moxi_hierarchy h;
        uint32_t *fields, *conf;
        moxi_get_hierarchy(in, i, &h);
        fields = (uint32_t *)malloc((size_t)h.n_levels * 2 * sizeof *fields);
        if (fields == NULL) return 1;
        conf = fields + h.n_levels;
        for (k = 0; k < h.n_levels; k++) {
            moxi_level lv;
            moxi_get_level(in, h.first_level + k, &lv);
            fields[k] = lv.field; /* fields were added in table order, so the numbers carry over */
            conf[k] = lv.confidence_field;
        }
        rc = moxi_add_hierarchy(out, h.name.ptr, h.name.len, h.axis, fields, conf, h.n_levels, NULL);
        free(fields);
        if (rc != MOXI_OK) return fail_out("hierarchy", rc);
    }
    for (i = 0; i < info.n_attrs; i++) {
        moxi_attr a;
        moxi_get_attr(in, i, &a);
        if (copy_array(a.array, &x) != MOXI_OK) return 1;
        if ((rc = moxi_add_attr(out, a.owner_type, a.owner, a.key.ptr, a.key.len, x, (a.flags & MOXI_ATTR_SCALAR) != 0)) != MOXI_OK)
            return fail_out("attribute", rc);
    }
    if ((rc = moxi_writer_finish(out)) != MOXI_OK) return fail_out("finish", rc);
    close_writer();

    /* Read the result back and compare every matrix with the input. */
    {
        moxi_file *back = NULL;
        if ((rc = moxi_open_path(out_path, &oo, &back)) != MOXI_OK) {
            fprintf(stderr, "moxi_recode: cannot reopen the output: %s\n", err);
            return 1;
        }
        if ((rc = moxi_validate(back)) != MOXI_OK) {
            fprintf(stderr, "moxi_recode: the output is invalid: %s\n", moxi_errmsg(back));
            return 1;
        }
        for (i = 0; i < info.n_matrices; i++) {
            moxi_sparse a, b;
            moxi_matrix ma, mb;
            if (read_cells(in, i, &a) != MOXI_OK || read_cells(back, i, &b) != MOXI_OK) {
                fprintf(stderr, "moxi_recode: cannot read matrix %u back\n", i);
                return 1;
            }
            moxi_get_matrix(in, i, &ma);
            moxi_get_matrix(back, i, &mb);
            if (!same_cells(&a, &b)) {
                fprintf(stderr, "moxi_recode: matrix %u differs after the round trip\n", i);
                return 1;
            }
            printf("matrix %u: %llu x %llu, %llu entries; in: type %u flags %u chunks %u; out: type %u flags %u chunks %u\n", i,
                   (unsigned long long)a.n_rows, (unsigned long long)a.n_cols, (unsigned long long)a.n_entries, ma.elem_type,
                   ma.flags, ma.n_chunks, mb.elem_type, mb.flags, mb.n_chunks);
            moxi_free_sparse(in, &a);
            moxi_free_sparse(back, &b);
        }
        moxi_close(back);
    }
    moxi_close(in);
    free(amap);
    return 0;
}
