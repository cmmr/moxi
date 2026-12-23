/*
 * info.c - `moxi info`: a summary of a file for people.
 *
 * SPDX-License-Identifier: MIT
 */
#include "cli.h"

#include <stdlib.h>
#include <string.h>

static const char *type_name(uint8_t t)
{
    static const char *const names[14] = {"?", "bool", "int8", "int16", "int32", "int64", "uint8", "uint16",
                                          "uint32", "uint64", "float32", "float64", "string", "list"};
    return t <= 13 ? names[t] : "?";
}

/* What a field holds, in words. */
static void put_type(moxi_file *m, uint32_t array_no)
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
            put_type(m, a.child_array);
        } else {
            fputs(type_name(a.type), stdout);
        }
        break;
    }
}

static void put_fields(moxi_file *m, uint8_t owner_type, uint32_t owner, const char *what)
{
    uint32_t first, n, i;
    moxi_field f;
    moxi_array_info a;
    moxi_fields_of(m, owner_type, owner, &first, &n);
    if (n == 0) return;
    printf("    %s:\n", what);
    for (i = first; i < first + n; i++) {
        moxi_get_field(m, i, &f);
        moxi_get_array(m, f.array, &a);
        printf("      %-22s ", show_n(f.name.ptr, f.name.len));
        put_type(m, f.array);
        if (a.null_count > 0) printf(", %" PRIu64 " missing", a.null_count);
        putchar('\n');
    }
}

/* The value of an attribute on one line, or how long it is. */
static void put_value(moxi_file *m, uint32_t array_no)
{
    enum { MAX_SHOWN = 4 };
    moxi_array a;
    uint64_t i;
    char num[NUMBER_TEXT];
    read_array(m, array_no, &a);
    for (i = 0; i < a.length && i < MAX_SHOWN; i++) {
        if (i > 0) fputs("; ", stdout);
        if (!MOXI_IS_VALID(&a, i)) {
            fputs("NA", stdout);
        } else if (a.type == MOXI_STRING) {
            moxi_str s;
            uint32_t k;
            moxi_array_string(&a, i, &s);
            for (k = 0; k < s.len; k++) putchar((unsigned char)s.ptr[k] < 0x20 ? ' ' : s.ptr[k]);
        } else if (a.logical == MOXI_L_DATETIME) {
            format_datetime(num, ((const int64_t *)a.data)[i]);
            fputs(num, stdout);
        } else if (a.logical == MOXI_L_DATE) {
            format_date(num, ((const int32_t *)a.data)[i]);
            fputs(num, stdout);
        } else if (a.type == MOXI_LIST || a.logical != MOXI_L_NONE) {
            fputs("...", stdout);
        } else if (a.type == MOXI_BOOL) {
            fputs(MOXI_BIT((const uint8_t *)a.data, i) ? "true" : "false", stdout);
        } else {
            double *v = (double *)cli_alloc((size_t)a.length, sizeof *v);
            if (moxi_array_as_f64(&a, v, 0) == MOXI_OK) {
                format_number(num, v[i]);
                fputs(num, stdout);
            }
            free(v);
        }
    }
    if (a.length > MAX_SHOWN) printf("; ... (%" PRIu64 " values)", a.length);
    moxi_free_array(m, &a);
}

static void put_attributes(moxi_file *m, uint8_t owner_type, uint32_t owner, int indent)
{
    uint32_t first, n, i;
    moxi_attr t;
    moxi_attrs_of(m, owner_type, owner, &first, &n);
    for (i = first; i < first + n; i++) {
        moxi_get_attr(m, i, &t);
        printf("%*s%-*s ", indent, "", 24 - indent, show_n(t.key.ptr, t.key.len));
        put_value(m, t.array);
        putchar('\n');
    }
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
    put_attributes(m, MOXI_OWNER_FILE, 0, 2);

    printf("\naxes\n");
    for (i = 0; i < n.n_axes; i++) {
        moxi_axis x;
        moxi_get_axis(m, i, &x);
        printf("  %-22s %" PRIu64 " %s\n", show_n(x.name.ptr, x.name.len), x.length,
               x.role == MOXI_ROLE_SAMPLE ? "samples" : x.role == MOXI_ROLE_FEATURE ? "features" : "entries");
        put_attributes(m, MOXI_OWNER_AXIS, i, 4);
        put_fields(m, MOXI_OWNER_AXIS, i, "fields");
    }

    if (n.n_matrices > 0) printf("\nmatrices\n");
    if (moxi_default_matrix(m, &chosen) != MOXI_OK) chosen = MOXI_NONE;
    for (i = 0; i < n.n_matrices; i++) {
        moxi_matrix x;
        moxi_get_matrix(m, i, &x);
        printf("  %-22s %" PRIu64 " x %" PRIu64 " (", show_n(x.name.ptr, x.name.len), x.n_rows, x.n_cols);
        put_axis_name(m, x.row_axis);
        fputs(" x ", stdout);
        put_axis_name(m, x.col_axis);
        printf("), %s, ", type_name(x.elem_type));
        if ((x.flags & MOXI_MATRIX_SYMMETRIC) != 0) fputs("symmetric, ", stdout);
        if (x.layout == MOXI_LAYOUT_DENSE) {
            fputs("dense", stdout);
        } else {
            double cells = (double)x.n_rows * (double)x.n_cols;
            if ((x.flags & MOXI_MATRIX_SYMMETRIC) != 0) cells = (double)x.n_rows * ((double)x.n_rows + 1) / 2;
            printf("sparse with %" PRIu64 " cells stored (%.3g%%)", x.n_stored, cells > 0 ? 100.0 * (double)x.n_stored / cells : 0.0);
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
        }
        putchar('\n');
        put_attributes(m, MOXI_OWNER_HIERARCHY, i, 4);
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
