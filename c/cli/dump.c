/*
 * dump.c - print the whole logical content of a moxi file as JSON.
 *
 * The layout is the one documented in tools/pyref/README.md, so the output
 * can be compared byte for byte with `moxiref.py dump`. c/tools/moxi_dump.c
 * includes this file, so it uses nothing but moxi.h.
 *
 * SPDX-License-Identifier: MIT
 */
#include "moxi.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int cli_dump(moxi_file *f);

static moxi_file *F;
static int failed = 0;

static void die(const char *what)
{
    fprintf(stderr, "moxi: cannot read the file: %s: %s\n", what, moxi_errmsg(F));
    failed = 1;
}

static void indent(int n)
{
    while (n-- > 0) putchar(' ');
}

static void put_str(const char *p, uint64_t len)
{
    uint64_t i;
    putchar('"');
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c == '"') fputs("\\\"", stdout);
        else if (c == '\\') fputs("\\\\", stdout);
        else if (c < 0x20) printf("\\u00%02x", c);
        else putchar(c);
    }
    putchar('"');
}

static void put_mstr(moxi_str s) { put_str(s.ptr, s.len); }

static void put_double(double v)
{
    if (v != v) fputs("\"NaN\"", stdout);
    else if (v > 1.7976931348623157e308) fputs("\"Infinity\"", stdout);
    else if (v < -1.7976931348623157e308) fputs("\"-Infinity\"", stdout);
    else printf("%.17g", v);
}

/* One element of a decoded bool or numeric array. */
static void put_number(const moxi_array *a, uint64_t i)
{
    switch (a->type) {
    case MOXI_BOOL: fputs(MOXI_BIT((const uint8_t *)a->data, i) ? "true" : "false", stdout); break;
    case MOXI_INT8: printf("%" PRId64, (int64_t)((const int8_t *)a->data)[i]); break;
    case MOXI_INT16: printf("%" PRId64, (int64_t)((const int16_t *)a->data)[i]); break;
    case MOXI_INT32: printf("%" PRId64, (int64_t)((const int32_t *)a->data)[i]); break;
    case MOXI_INT64: printf("%" PRId64, ((const int64_t *)a->data)[i]); break;
    case MOXI_UINT8: printf("%" PRIu64, (uint64_t)((const uint8_t *)a->data)[i]); break;
    case MOXI_UINT16: printf("%" PRIu64, (uint64_t)((const uint16_t *)a->data)[i]); break;
    case MOXI_UINT32: printf("%" PRIu64, (uint64_t)((const uint32_t *)a->data)[i]); break;
    case MOXI_UINT64: printf("%" PRIu64, ((const uint64_t *)a->data)[i]); break;
    case MOXI_FLOAT32: put_double((double)((const float *)a->data)[i]); break;
    default: put_double(((const double *)a->data)[i]); break;
    }
}

/* The elements of an array as a one-line list. For a list array these are
 * the lengths of the elements. */
static void put_data(const moxi_array *a)
{
    uint64_t i;
    putchar('[');
    for (i = 0; i < a->length; i++) {
        if (i > 0) putchar(',');
        if (!MOXI_IS_VALID(a, i)) {
            fputs("null", stdout);
        } else if (a->type == MOXI_STRING) {
            const uint64_t *off = (const uint64_t *)a->data;
            put_str((const char *)a->extra + off[i], off[i + 1] - off[i]);
        } else if (a->type == MOXI_LIST) {
            const uint64_t *off = (const uint64_t *)a->data;
            printf("%" PRIu64, off[i + 1] - off[i]);
        } else {
            put_number(a, i);
        }
    }
    putchar(']');
}

/* A plain one-line list of the values of an array, or null for MOXI_NONE. */
static void put_plain(uint32_t no)
{
    moxi_array a;
    if (no == MOXI_NONE) {
        fputs("null", stdout);
        return;
    }
    if (moxi_read_array(F, no, &a) != MOXI_OK) {
        die("array");
        fputs("null", stdout);
        return;
    }
    put_data(&a);
    moxi_free_array(F, &a);
}

/* The values of a chunk. In a sparse matrix that leaves out its zeros, a zero is a missing
 * cell (F10.2). */
static void put_cells(uint32_t no, int zero_is_missing)
{
    static const unsigned width[12] = {0, 0, 1, 2, 4, 8, 1, 2, 4, 8, 4, 8};
    static const uint8_t zero[8] = {0};
    moxi_array a;
    const uint8_t *was, *data;
    uint8_t *ok;
    uint64_t i;
    if (no == MOXI_NONE || !zero_is_missing || moxi_read_array(F, no, &a) != MOXI_OK) {
        put_plain(no);
        return;
    }
    data = (const uint8_t *)a.data;
    ok = (uint8_t *)calloc((size_t)(a.length / 8 + 1), 1);
    if (ok == NULL) {
        die("array");
        moxi_free_array(F, &a);
        return;
    }
    for (i = 0; i < a.length; i++)
        if (a.type == MOXI_BOOL ? MOXI_BIT(data, i) : memcmp(data + i * width[a.type], zero, width[a.type]) != 0) ok[i >> 3] |= (uint8_t)(1u << (i & 7));
    was = a.validity;
    a.validity = ok;
    put_data(&a);
    a.validity = was;
    free(ok);
    moxi_free_array(F, &a);
}

/* An array object, or null for MOXI_NONE. `in` is the indentation of the
 * line the object begins on. */
static void put_array(uint32_t no, int in)
{
    moxi_array a;
    if (no == MOXI_NONE) {
        fputs("null", stdout);
        return;
    }
    if (moxi_read_array(F, no, &a) != MOXI_OK) {
        die("array");
        fputs("null", stdout);
        return;
    }
    fputs("{\n", stdout);
    indent(in + 2);
    printf("\"type\": \"%s\",\n", moxi_type_name(a.type));
    indent(in + 2);
    printf("\"logical\": \"%s\",\n", a.logical == MOXI_L_ENUM ? "enum" : a.logical == MOXI_L_DATE ? "date"
                                     : a.logical == MOXI_L_DATETIME ? "datetime" : a.logical == MOXI_L_REF ? "ref" : "none");
    if (a.logical == MOXI_L_ENUM) {
        indent(in + 2);
        printf("\"ordered\": %s,\n", (a.flags & MOXI_ARRAY_ORDERED) ? "true" : "false");
        indent(in + 2);
        fputs("\"levels\": ", stdout);
        put_plain(a.child_array);
        fputs(",\n", stdout);
    }
    if (a.logical == MOXI_L_REF) {
        indent(in + 2);
        printf("\"axis\": %u,\n", a.logical_param);
    }
    indent(in + 2);
    fputs("\"data\": ", stdout);
    put_data(&a);
    if (a.type == MOXI_LIST) {
        fputs(",\n", stdout);
        indent(in + 2);
        fputs("\"child\": ", stdout);
        put_array(a.child_array, in + 2);
    }
    putchar('\n');
    indent(in);
    putchar('}');
    moxi_free_array(F, &a);
}

static void member_array(const char *key, uint32_t no, int in, int last)
{
    indent(in);
    printf("\"%s\": ", key);
    put_array(no, in);
    fputs(last ? "\n" : ",\n", stdout);
}

static const char *owner_name(uint8_t t)
{
    static const char *const names[9] = {"file", "axis", "field", "matrix", "tree", "hierarchy",
                                         "matrix_rows", "matrix_cols", "history"};
    return t <= 8 ? names[t] : "?";
}

/* Opens a list of objects: prints the key and "[", or "[]" when empty. */
static int open_list(const char *key, uint32_t n, int in, int last)
{
    indent(in);
    if (n == 0) {
        printf("\"%s\": []%s\n", key, last ? "" : ",");
        return 0;
    }
    printf("\"%s\": [\n", key);
    return 1;
}

static void close_list(int in, int last)
{
    putchar('\n');
    indent(in);
    fputs(last ? "]\n" : "],\n", stdout);
}

/* Prints a file that moxi_validate has accepted. Returns 1 when some part of
 * it could not be read. */
int cli_dump(moxi_file *f)
{
    moxi_info info;
    uint32_t i, k;

    F = f;
    failed = 0;
    moxi_get_info(F, &info);

    fputs("{\n", stdout);
    printf("  \"version\": [%u,%u],\n", info.major, info.minor);
    {
        char text[65];
        moxi_sha256_text(info.sha256, text);
        printf("  \"sha256\": \"%s\",\n", text);
    }

    if (open_list("axes", info.n_axes, 2, 0)) {
        for (i = 0; i < info.n_axes; i++) {
            moxi_axis x;
            moxi_get_axis(F, i, &x);
            if (i > 0) fputs(",\n", stdout);
            fputs("    {\n      \"name\": ", stdout);
            put_mstr(x.name);
            printf(",\n      \"feature\": %s,\n      \"ids\": ", x.is_feature ? "true" : "false");
            put_plain(x.ids_array);
            fputs("\n    }", stdout);
        }
        close_list(2, 0);
    }

    if (open_list("fields", info.n_fields, 2, 0)) {
        for (i = 0; i < info.n_fields; i++) {
            moxi_field x;
            moxi_get_field(F, i, &x);
            if (i > 0) fputs(",\n", stdout);
            fputs("    {\n      \"name\": ", stdout);
            put_mstr(x.name);
            printf(",\n      \"owner_type\": \"%s\",\n      \"owner\": %u,\n", owner_name(x.owner_type), x.owner);
            member_array("values", x.array, 6, 0);
            member_array("reason", x.reason_array, 6, 1);
            fputs("    }", stdout);
        }
        close_list(2, 0);
    }

    if (open_list("matrices", info.n_matrices, 2, 0)) {
        for (i = 0; i < info.n_matrices; i++) {
            moxi_matrix x;
            moxi_get_matrix(F, i, &x);
            if (i > 0) fputs(",\n", stdout);
            fputs("    {\n      \"name\": ", stdout);
            put_mstr(x.name);
            printf(",\n      \"row_axis\": %u,\n      \"col_axis\": %u,\n", x.row_axis, x.col_axis);
            member_array("row_map", x.row_map, 6, 0);
            member_array("col_map", x.col_map, 6, 0);
            printf("      \"n_rows\": %" PRIu64 ",\n      \"n_cols\": %" PRIu64 ",\n", x.n_rows, x.n_cols);
            printf("      \"elem_type\": \"%s\",\n      \"layout\": \"%s\",\n      \"implicit_missing\": %s,\n      \"symmetric\": %s,\n",
                   moxi_type_name(x.elem_type), (x.flags & MOXI_MATRIX_SPARSE) == 0 ? "dense" : "sparse",
                   (x.flags & MOXI_MATRIX_IMPLICIT_MISSING) ? "true" : "false",
                   (x.flags & MOXI_MATRIX_SYMMETRIC) ? "true" : "false");
            if (open_list("chunks", x.n_chunks, 6, 1)) {
                for (k = 0; k < x.n_chunks; k++) {
                    moxi_chunk c;
                    moxi_get_chunk(F, x.first_chunk + k, &c);
                    if (k > 0) fputs(",\n", stdout);
                    printf("        {\n          \"row_count\": %" PRIu64 ",\n          \"offsets\": ", c.row_count);
                    put_plain(c.offsets_array);
                    fputs(",\n          \"indices\": ", stdout);
                    put_plain(c.indices_array);
                    fputs(",\n          \"values\": ", stdout);
                    put_cells(c.values_array, (x.flags & (MOXI_MATRIX_SPARSE | MOXI_MATRIX_IMPLICIT_MISSING)) == MOXI_MATRIX_SPARSE);
                    fputs("\n        }", stdout);
                }
                close_list(6, 1);
            }
            fputs("    }", stdout);
        }
        close_list(2, 0);
    }

    if (open_list("trees", info.n_trees, 2, 0)) {
        for (i = 0; i < info.n_trees; i++) {
            moxi_tree x;
            moxi_get_tree(F, i, &x);
            if (i > 0) fputs(",\n", stdout);
            fputs("    {\n      \"name\": ", stdout);
            put_mstr(x.name);
            printf(",\n      \"axis\": %u,\n      \"rooted\": %s,\n", x.axis, (x.flags & MOXI_TREE_ROOTED) ? "true" : "false");
            member_array("parent", x.parent_array, 6, 0);
            member_array("length", x.length_array, 6, 0);
            member_array("label", x.label_array, 6, 0);
            member_array("support", x.support_array, 6, 1);
            fputs("    }", stdout);
        }
        close_list(2, 0);
    }

    if (open_list("hierarchies", info.n_hierarchies, 2, 0)) {
        for (i = 0; i < info.n_hierarchies; i++) {
            moxi_hierarchy x;
            moxi_get_hierarchy(F, i, &x);
            if (i > 0) fputs(",\n", stdout);
            fputs("    {\n      \"name\": ", stdout);
            put_mstr(x.name);
            printf(",\n      \"axis\": %u,\n", x.axis);
            if (open_list("levels", x.n_levels, 6, 1)) {
                for (k = 0; k < x.n_levels; k++) {
                    moxi_level lv;
                    moxi_get_level(F, x.first_level + k, &lv);
                    if (k > 0) fputs(",\n", stdout);
                    printf("        {\n          \"field\": %u,\n          \"confidence\": ", lv.field);
                    if (lv.confidence_field == MOXI_NONE) fputs("null", stdout);
                    else printf("%u", lv.confidence_field);
                    fputs("\n        }", stdout);
                }
                close_list(6, 1);
            }
            fputs("    }", stdout);
        }
        close_list(2, 0);
    }

    if (open_list("attributes", info.n_attrs, 2, 1)) {
        for (i = 0; i < info.n_attrs; i++) {
            moxi_attr x;
            moxi_get_attr(F, i, &x);
            if (i > 0) fputs(",\n", stdout);
            fputs("    {\n      \"key\": ", stdout);
            put_mstr(x.key);
            printf(",\n      \"owner_type\": \"%s\",\n      \"owner\": %u,\n      \"scalar\": %s,\n", owner_name(x.owner_type),
                   x.owner, (x.flags & MOXI_ATTR_SCALAR) ? "true" : "false");
            member_array("value", x.array, 6, 1);
            fputs("    }", stdout);
        }
        close_list(2, 1);
    }
    fputs("}\n", stdout);
    return failed;
}
