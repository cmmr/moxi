/*
 * moxi_recode - read a moxi file with the reader and write it again with the
 * writer. A test tool: the output must hold the same logical content.
 *
 * usage: moxi_recode [--raw] [--none] IN OUT
 *
 *   default  matrices are read whole and handed to the high-level writer,
 *            which chooses the integer width, layout and chunking afresh; the
 *            result is then read back and compared cell by cell. Matrices of
 *            bools are copied as with --raw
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

static int same_csr(const moxi_csr *a, const moxi_csr *b)
{
    uint64_t i;
    if (a->n_rows != b->n_rows || a->n_cols != b->n_cols || a->n_entries != b->n_entries) return 0;
    if (memcmp(a->offsets, b->offsets, (size_t)(a->n_rows + 1) * sizeof *a->offsets) != 0) return 0;
    for (i = 0; i < a->n_entries; i++) {
        int va = a->validity == NULL || MOXI_BIT(a->validity, i), vb = b->validity == NULL || MOXI_BIT(b->validity, i);
        if (a->indices[i] != b->indices[i] || va != vb) return 0;
        if (va && a->values[i] != b->values[i] && !(a->values[i] != a->values[i] && b->values[i] != b->values[i])) return 0;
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
    if ((rc = moxi_open_path(in_path, &oo, &in)) != MOXI_OK) {
        fprintf(stderr, "moxi_recode: %s: %s\n", moxi_strerror(rc), err);
        return 1;
    }
    if ((rc = moxi_validate(in)) != MOXI_OK) return fail_in("validate", rc);
    if ((rc = moxi_writer_open_path(out_path, &wo, &out)) != MOXI_OK) {
        fprintf(stderr, "moxi_recode: cannot create %s\n", out_path);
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
        if ((rc = moxi_add_axis(out, a.name.ptr, a.name.len, a.role, x, NULL)) != MOXI_OK) return fail_out("axis", rc);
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
            if ((rc = moxi_begin_matrix(out, &ms, m.elem_type, m.layout, &mno)) != MOXI_OK) return fail_out("matrix", rc);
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
            moxi_csr csr;
            if ((rc = moxi_read_matrix_csr(in, i, &csr, 0.0)) != MOXI_OK) return fail_in("read matrix", rc);
            rc = moxi_write_matrix_csr(out, &ms, csr.offsets, csr.indices, csr.values, csr.validity,
                                       m.elem_type < MOXI_FLOAT32, &mno);
            moxi_free_csr(in, &csr);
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
            moxi_csr a, b;
            moxi_matrix ma, mb;
            if (moxi_read_matrix_csr(in, i, &a, 0.0) != MOXI_OK || moxi_read_matrix_csr(back, i, &b, 0.0) != MOXI_OK) {
                fprintf(stderr, "moxi_recode: cannot read matrix %u back\n", i);
                return 1;
            }
            moxi_get_matrix(in, i, &ma);
            moxi_get_matrix(back, i, &mb);
            if (!same_csr(&a, &b)) {
                fprintf(stderr, "moxi_recode: matrix %u differs after the round trip\n", i);
                return 1;
            }
            printf("matrix %u: %llu x %llu, %llu entries; in: type %u layout %u chunks %u; out: type %u layout %u chunks %u\n", i,
                   (unsigned long long)a.n_rows, (unsigned long long)a.n_cols, (unsigned long long)a.n_entries, ma.elem_type,
                   ma.layout, ma.n_chunks, mb.elem_type, mb.layout, mb.n_chunks);
            moxi_free_csr(in, &a);
            moxi_free_csr(back, &b);
        }
        moxi_close(back);
    }
    moxi_close(in);
    free(amap);
    return 0;
}
