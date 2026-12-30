/*
 * info.c - `moxi info`: a summary of a file for people.
 *
 * SPDX-License-Identifier: MIT
 */
#include "cli.h"

#include <stdlib.h>
#include <string.h>

/* What a field holds, in words. */
static void show_type(moxi_file *m, uint32_t array_no)
{
    moxi_array_info a, child;
    moxi_axis x;
    moxi_get_array(m, array_no, &a);
    switch (a.logical) {
    case MOXI_L_DATE: fputs("date", stdout); break;
    case MOXI_L_DATETIME: fputs("datetime", stdout); break;
    case MOXI_L_ENUM:
        moxi_get_array(m, a.child_array, &child);
        printf("%s of %" PRIu64 " levels", (a.flags & MOXI_ARRAY_ORDERED) != 0 ? "ordered enum" : "enum", child.length);
        break;
    case MOXI_L_REF:
        moxi_get_axis(m, a.logical_param, &x);
        printf("entries of axis '%s'", show_n(x.name.ptr, x.name.len));
        break;
    default:
        if (a.type == MOXI_LIST) {
            fputs("lists of ", stdout);
            show_type(m, a.child_array);
        } else {
            fputs(moxi_type_name(a.type), stdout);
        }
        break;
    }
}

/* The value of an attribute on one line; long sequences are cut. */
static void show_value(moxi_file *m, uint32_t array_no)
{
    enum { MAX_SHOWN = 4 };
    values v;
    strbuf text = {NULL, 0, 0};
    uint64_t i;
    size_t k;
    values_open(m, array_no, &v);
    for (i = 0; i < v.a.length && i < MAX_SHOWN; i++) {
        if (i > 0) buf_put(&text, "; ", 2);
        if (!put_value(&text, &v, i)) buf_put(&text, "NA", 2);
    }
    for (k = 0; k < text.n; k++) putchar((unsigned char)text.p[k] < 0x20 ? ' ' : text.p[k]);
    if (v.a.length == 0) fputs("(no values)", stdout);
    if (v.a.length > MAX_SHOWN) printf("; ... (%" PRIu64 " values)", v.a.length);
    values_close(m, &v);
    free(text.p);
}

static void put_attributes(moxi_file *m, uint8_t owner_type, uint32_t owner, int indent)
{
    uint32_t first, n, i;
    moxi_attr t;
    moxi_attrs_of(m, owner_type, owner, &first, &n);
    for (i = first; i < first + n; i++) {
        moxi_get_attr(m, i, &t);
        printf("%*s%-*s ", indent, "", indent < 24 ? 24 - indent : 0, show_n(t.key.ptr, t.key.len));
        show_value(m, t.array);
        putchar('\n');
    }
}

static void put_fields(moxi_file *m, uint8_t owner_type, uint32_t owner, const char *what)
{
    static const char *const keys[3] = {"subject_key", "time_key", "batch_key"};
    uint32_t first, n, i, named[3] = {MOXI_NONE, MOXI_NONE, MOXI_NONE};
    int k;
    moxi_field f;
    moxi_array_info a;
    moxi_fields_of(m, owner_type, owner, &first, &n);
    if (n == 0) return;
    if (what != NULL) printf("    %s:\n", what);
    for (k = 0; k < 3 && owner_type == MOXI_OWNER_AXIS; k++) /* none, when a rule for the keys is broken */
        if (moxi_axis_key(m, owner, MOXI_KEY_SUBJECT + k, &named[k]) != MOXI_OK) named[k] = MOXI_NONE;
    for (i = first; i < first + n; i++) {
        moxi_get_field(m, i, &f);
        moxi_get_array(m, f.array, &a);
        printf("%s%-22s ", what != NULL ? "      " : "  ", show_n(f.name.ptr, f.name.len));
        show_type(m, f.array);
        if (a.null_count > 0) printf(", %" PRIu64 " missing", a.null_count);
        if (f.reason_array != MOXI_NONE) {
            moxi_get_array(m, f.reason_array, &a);
            printf(", %" PRIu64 " of them with a reason", a.length - a.null_count);
        }
        for (k = 0; k < 3; k++)
            if (named[k] == i) printf(", the `%s`", keys[k]);
        putchar('\n');
        put_attributes(m, MOXI_OWNER_FIELD, i, what != NULL ? 8 : 4);
    }
}

/* How the blocks of the file are stored. */
static void put_storage(moxi_file *m, uint32_t n_blocks)
{
    uint64_t stored = 0, decoded = 0;
    uint32_t i, n = 0;
    for (i = 0; i < n_blocks; i++) {
        moxi_block_info b;
        moxi_get_block(m, i, &b);
        stored += b.stored_size;
        decoded += b.decoded_size;
        if (b.codec == MOXI_CODEC_ZSTD) n++;
    }
    if (n == 0) printf("  %-22s not compressed\n", "storage");
    else printf("  %-22s zstd, %" PRIu64 " bytes of data in %" PRIu64 "\n", "storage", decoded, stored);
}

static void put_axis_name(moxi_file *m, uint32_t no)
{
    moxi_axis x;
    moxi_get_axis(m, no, &x);
    fputs(show_n(x.name.ptr, x.name.len), stdout);
}

static void put_summary(moxi_file *m, const char *path)
{
    moxi_info n;
    char hash[65];
    uint32_t i, k, chosen = MOXI_NONE;

    moxi_get_info(m, &n);
    moxi_sha256_text(n.sha256, hash);
    printf("%s\n  %-22s moxi %u.%u, %" PRIu64 " bytes\n  %-22s %s\n", path, "format", n.major, n.minor, n.file_size, "sha256", hash);
    put_storage(m, n.n_blocks);
    put_attributes(m, MOXI_OWNER_FILE, 0, 2);

    printf("\naxes\n");
    for (i = 0; i < n.n_axes; i++) {
        moxi_axis x;
        moxi_get_axis(m, i, &x);
        printf("  %-22s %" PRIu64 " %s%s\n", show_n(x.name.ptr, x.name.len), x.length,
               x.role == MOXI_ROLE_OTHER ? "entries" : moxi_role_name(x.role), x.role == MOXI_ROLE_OTHER ? "" : "s");
        put_attributes(m, MOXI_OWNER_AXIS, i, 4);
        put_fields(m, MOXI_OWNER_AXIS, i, "fields");
    }

    if (n.n_matrices > 0) printf("\nmatrices\n");
    if (moxi_default_matrix(m, &chosen) != MOXI_OK) chosen = MOXI_NONE;
    for (i = 0; i < n.n_matrices; i++) {
        moxi_matrix x;
        moxi_axis ax;
        moxi_get_matrix(m, i, &x);
        printf("  %-22s %" PRIu64 " x %" PRIu64 " (", show_n(x.name.ptr, x.name.len), x.n_rows, x.n_cols);
        put_axis_name(m, x.row_axis);
        fputs(" x ", stdout);
        put_axis_name(m, x.col_axis);
        printf("), %s, ", moxi_type_name(x.elem_type));
        if ((x.flags & MOXI_MATRIX_SYMMETRIC) != 0) fputs("symmetric, ", stdout);
        if ((x.flags & MOXI_MATRIX_SPARSE) == 0) {
            fputs("dense", stdout);
        } else {
            double cells = (double)x.n_rows * (double)x.n_cols;
            if ((x.flags & MOXI_MATRIX_SYMMETRIC) != 0) cells = (double)x.n_rows * ((double)x.n_rows + 1) / 2;
            printf("sparse with %" PRIu64 " cells stored (%.3g%%)", x.n_stored, cells > 0 ? 100.0 * (double)x.n_stored / cells : 0.0);
            if ((x.flags & MOXI_MATRIX_IMPLICIT_MISSING) != 0) fputs(", the others missing", stdout);
        }
        {
            uint64_t rows, cols;
            moxi_get_axis(m, x.row_axis, &ax);
            rows = ax.length;
            moxi_get_axis(m, x.col_axis, &ax);
            cols = ax.length;
            if (x.n_rows != rows || x.n_cols != cols) printf(", part of %" PRIu64 " x %" PRIu64, rows, cols);
        }
        if (n.n_matrices > 1 && i == chosen) fputs(", default", stdout);
        putchar('\n');
        put_attributes(m, MOXI_OWNER_MATRIX, i, 4);
        put_fields(m, MOXI_OWNER_MATRIX_ROWS, i, "fields of its rows");
        put_fields(m, MOXI_OWNER_MATRIX_COLS, i, "fields of its columns");
    }

    if (n.n_trees > 0) printf("\ntrees\n");
    for (i = 0; i < n.n_trees; i++) {
        moxi_tree x;
        moxi_axis ax;
        moxi_get_tree(m, i, &x);
        moxi_get_axis(m, x.axis, &ax);
        printf("  %-22s over %s, %s, %" PRIu64 " internal nodes%s%s%s\n", show_n(x.name.ptr, x.name.len),
               show_n(ax.name.ptr, ax.name.len), (x.flags & MOXI_TREE_ROOTED) != 0 ? "rooted" : "unrooted", x.n_nodes - ax.length,
               x.length_array != MOXI_NONE ? ", branch lengths" : "", x.label_array != MOXI_NONE ? ", node labels" : "",
               x.support_array != MOXI_NONE ? ", support values" : "");
        put_attributes(m, MOXI_OWNER_TREE, i, 4);
    }

    if (n.n_hierarchies > 0) printf("\nhierarchies\n");
    for (i = 0; i < n.n_hierarchies; i++) {
        moxi_hierarchy x;
        moxi_get_hierarchy(m, i, &x);
        printf("  %-22s over ", show_n(x.name.ptr, x.name.len));
        put_axis_name(m, x.axis);
        for (k = 0; k < x.n_levels; k++) {
            moxi_level lv;
            moxi_field f;
            moxi_get_level(m, x.first_level + k, &lv);
            moxi_get_field(m, lv.field, &f);
            printf("%s%s", k == 0 ? ": " : ", ", show_n(f.name.ptr, f.name.len));
            if (lv.confidence_field == MOXI_NONE) continue;
            moxi_get_field(m, lv.confidence_field, &f);
            printf(" (%s)", show_n(f.name.ptr, f.name.len));
        }
        putchar('\n');
        put_attributes(m, MOXI_OWNER_HIERARCHY, i, 4);
    }

    moxi_fields_of(m, MOXI_OWNER_HISTORY, 0, &i, &k);
    if (k > 0) {
        moxi_field f;
        moxi_array_info a;
        moxi_get_field(m, i, &f);
        moxi_get_array(m, f.array, &a);
        printf("\nhistory (%" PRIu64 " steps)\n", a.length);
        put_fields(m, MOXI_OWNER_HISTORY, 0, NULL);
    }
}

int cmd_info(int argc, char **argv)
{
    args a = {"info", 0, 0, NULL, 0, NULL, {NULL, 0, 0}};
    const char *opt, *path, *file = NULL;
    moxi_file *m;
    int json = 0, bad = 0;
    a.argc = argc;
    a.argv = argv;
    while ((opt = next_arg(&a, &path)) != NULL || path != NULL) {
        if (opt != NULL && strcmp(opt, "--json") == 0) {
            json = 1;
        } else if (opt != NULL) {
            die_usage("info", "unknown option '%s'", show(opt));
        } else {
            if (file != NULL) die_usage("info", "one file at a time, please");
            file = path;
        }
    }
    if (file == NULL) die_usage("info", "no file given");
    m = open_moxi(file);
    if (json) {
        if (moxi_validate(m) != MOXI_OK) die("%s: %s", file, moxi_errmsg(m));
        open_output(NULL);
        bad = cli_dump(m);
    } else {
        put_summary(m, file);
    }
    moxi_close(m);
    free(a.name.p);
    close_output(stdout, NULL);
    return bad;
}
