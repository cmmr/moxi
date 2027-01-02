/*
 * info.c - `moxi info`: a summary of a file for people.
 *
 * The contents are a tree, in the style of h5_str() of the R package h5lite: a line for each object with
 * its name and what it is, as in `day <uint8>` and `16s <uint8: 4 samples x 3 asvs>`. Attributes begin with `@`, and everything stands below
 * the object that it belongs to. On a terminal, the lines of the tree and the descriptions are grey.
 *
 * --verbose adds the facts that moxi finds or writes by itself (is_generated), which axes are of
 * features, how each matrix is stored and which part of its axes it covers, and the number of internal
 * nodes of each tree.
 *
 * SPDX-License-Identifier: MIT
 */
#include "cli.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

/* ---- the tree of lines --------------------------------------------------------- */

/* UTF-8, as escapes, since not every compiler reads a source file as UTF-8. */
#define BRANCH "\xE2\x94\x9C\xE2\x94\x80\xE2\x94\x80 " /* |-- */
#define LAST "\xE2\x94\x94\xE2\x94\x80\xE2\x94\x80 "   /* the same at the end */
#define PASSING "\xE2\x94\x82   "                       /* | */
#define TIMES "\xC3\x97"
#define ARROW "\xE2\x86\x92"

static const char *grey = "", *plain = ""; /* escape sequences for a terminal */
static strbuf lead;                        /* what the lines below an object begin with */
static int verbose = 0;

/* Begins the line of an object, after which `left` others of the same owner follow. */
static void begin(uint32_t left) { printf("%s%s%s%s", grey, lead.n > 0 ? lead.p : "", left > 0 ? BRANCH : LAST, plain); }

/* Steps down to what belongs to that object, and `up` back with the value of `down`. */
static size_t down(uint32_t left)
{
    const size_t n = lead.n;
    const char *s = left > 0 ? PASSING : "    ";
    buf_put(&lead, s, strlen(s));
    return n;
}

static void up(size_t n)
{
    lead.n = n;
    lead.p[n] = '\0';
}

/* ---- descriptions --------------------------------------------------------------- */

/* An object is described as <TYPE: DETAIL, DETAIL>, or as <TYPE> when there are no details. An axis, which
 * has no type, has its length there. */
static int n_details;

static void begin_object(uint32_t left, const char *name, const char *type)
{
    begin(left);
    printf("%s %s<%s", name, grey, type);
    n_details = 0;
}

static void detail(const char *fmt, ...) CLI_PRINTF(1, 2);
static void detail(const char *fmt, ...)
{
    va_list ap;
    fputs(n_details++ == 0 ? ": " : ", ", stdout);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}

static void end_object(void) { printf(">%s\n", plain); }

static const char *plural(uint64_t n) { return n == 1 ? "" : "s"; }

/* ---- the parts ------------------------------------------------------------------ */

/* The type of a field. For a list, that of its elements follows, and for a ref the axis. */
static void put_kind(const moxi_array_info *a, moxi_file *m)
{
    static const char *const logical[] = {NULL, "enum", "date", "datetime", "ref"};
    moxi_array_info child;
    fputs(a->logical != MOXI_L_NONE && a->logical <= MOXI_L_REF ? logical[a->logical] : moxi_type_name(a->type), stdout);
    if (a->logical == MOXI_L_REF) {
        moxi_axis x;
        moxi_get_axis(m, a->logical_param, &x);
        printf(" " ARROW " %s", show_n(x.name.ptr, x.name.len));
    }
    if (a->type != MOXI_LIST) return;
    fputs(" of ", stdout);
    moxi_get_array(m, a->child_array, &child);
    put_kind(&child, m);
}

/* What there is to say about an enum, or a list of them. */
static void detail_levels(moxi_array_info a, moxi_file *m)
{
    moxi_array_info levels;
    if (a.type == MOXI_LIST) moxi_get_array(m, a.child_array, &a);
    if (a.logical != MOXI_L_ENUM) return;
    moxi_get_array(m, a.child_array, &levels);
    detail("%" PRIu64 " level%s", levels.length, plural(levels.length));
    if ((a.flags & MOXI_ARRAY_ORDERED) != 0) detail("ordered");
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
    for (k = 0; k < text.n; k++) putchar((unsigned char)text.p[k] < 0x20 || text.p[k] == 0x7F ? ' ' : text.p[k]);
    if (v.a.length == 0) fputs("(no values)", stdout);
    if (v.a.length > MAX_SHOWN) printf("; ... (%" PRIu64 " values)", v.a.length);
    putchar('\n');
    values_close(m, &v);
    free(text.p);
}

static uint32_t count_fields(moxi_file *m, uint8_t owner_type, uint32_t owner)
{
    uint32_t n;
    moxi_fields_of(m, owner_type, owner, NULL, &n);
    return n;
}

/* The attributes of the file that every writer makes by itself. */
static int is_generated(const moxi_attr *t)
{
    static const char *const keys[] = {"derived_from", "file_writer", "file_written"};
    size_t k;
    for (k = 0; k < sizeof keys / sizeof keys[0]; k++)
        if (t->owner_type == MOXI_OWNER_FILE && t->key.len == strlen(keys[k]) && memcmp(t->key.ptr, keys[k], t->key.len) == 0) return 1;
    return 0;
}

/* The attributes of an object, which has `left` things more to show after them. */
static void put_attributes(moxi_file *m, uint8_t owner_type, uint32_t owner, uint32_t left)
{
    uint32_t first, n, i;
    moxi_attr t;
    moxi_attrs_of(m, owner_type, owner, &first, &n);
    for (i = 0; i < n; i++) left += moxi_get_attr(m, first + i, &t) == MOXI_OK && !is_generated(&t);
    for (i = 0; i < n; i++) {
        moxi_get_attr(m, first + i, &t);
        if (is_generated(&t)) continue;
        begin(--left);
        printf("@%s ", show_n(t.key.ptr, t.key.len));
        show_value(m, t.array);
    }
}

/* All that belongs to an object that has nothing but attributes. */
static void put_own_attributes(moxi_file *m, uint8_t owner_type, uint32_t owner, uint32_t left)
{
    const size_t n = down(left);
    put_attributes(m, owner_type, owner, 0);
    up(n);
}

static void put_fields(moxi_file *m, uint8_t owner_type, uint32_t owner, uint32_t left)
{
    uint32_t first, n, i;
    moxi_field f;
    moxi_array_info a;
    moxi_fields_of(m, owner_type, owner, &first, &n);
    for (i = 0; i < n; i++) {
        moxi_get_field(m, first + i, &f);
        moxi_get_array(m, f.array, &a);
        begin_object(n - i - 1 + left, show_n(f.name.ptr, f.name.len), "");
        put_kind(&a, m);
        detail_levels(a, m);
        if (a.null_count > 0) detail("%" PRIu64 " missing", a.null_count);
        if (f.reason_array != MOXI_NONE) {
            moxi_get_array(m, f.reason_array, &a);
            detail("%" PRIu64 " with a reason", a.length - a.null_count);
        }
        end_object();
        put_own_attributes(m, MOXI_OWNER_FIELD, first + i, n - i - 1 + left);
    }
}

static void put_tree(moxi_file *m, uint32_t no, uint64_t n_tips, uint32_t left)
{
    moxi_tree x;
    moxi_get_tree(m, no, &x);
    begin_object(left, show_n(x.name.ptr, x.name.len), "tree");
    detail("%s", (x.flags & MOXI_TREE_ROOTED) != 0 ? "rooted" : "unrooted");
    if (verbose) detail("%" PRIu64 " internal node%s", x.n_nodes - n_tips, plural(x.n_nodes - n_tips));
    if (x.length_array != MOXI_NONE) detail("branch lengths");
    if (x.label_array != MOXI_NONE) detail("node labels");
    if (x.support_array != MOXI_NONE) detail("support values");
    end_object();
    put_own_attributes(m, MOXI_OWNER_TREE, no, left);
}

static void put_hierarchy(moxi_file *m, uint32_t no, uint32_t left)
{
    moxi_hierarchy x;
    uint32_t k;
    moxi_get_hierarchy(m, no, &x);
    begin_object(left, show_n(x.name.ptr, x.name.len), "hierarchy");
    for (k = 0; k < x.n_levels; k++) {
        moxi_level lv;
        moxi_field f;
        moxi_get_level(m, x.first_level + k, &lv);
        moxi_get_field(m, lv.field, &f);
        detail("%s", show_n(f.name.ptr, f.name.len));
        if (lv.confidence_field == MOXI_NONE) continue;
        moxi_get_field(m, lv.confidence_field, &f);
        printf(" (%s)", show_n(f.name.ptr, f.name.len));
    }
    end_object();
    put_own_attributes(m, MOXI_OWNER_HIERARCHY, no, left);
}

/* An axis with its attributes, fields, trees and hierarchies. */
static void put_axis(moxi_file *m, const moxi_info *n, uint32_t no)
{
    const uint32_t left = n->n_axes - no - 1;
    uint32_t i, more = 0;
    size_t was;
    moxi_axis x;
    moxi_tree t;
    moxi_hierarchy h;
    moxi_get_axis(m, no, &x);
    begin(left);
    printf("%s %s<n = %" PRIu64 "%s", show_n(x.name.ptr, x.name.len), grey, x.length, verbose && x.is_feature ? ", features" : "");
    end_object();
    was = down(left);
    for (i = 0; i < n->n_trees; i++) more += moxi_get_tree(m, i, &t) == MOXI_OK && t.axis == no;
    for (i = 0; i < n->n_hierarchies; i++) more += moxi_get_hierarchy(m, i, &h) == MOXI_OK && h.axis == no;
    put_attributes(m, MOXI_OWNER_AXIS, no, count_fields(m, MOXI_OWNER_AXIS, no) + more);
    put_fields(m, MOXI_OWNER_AXIS, no, more);
    for (i = 0; i < n->n_trees; i++)
        if (moxi_get_tree(m, i, &t) == MOXI_OK && t.axis == no) put_tree(m, i, x.length, --more);
    for (i = 0; i < n->n_hierarchies; i++)
        if (moxi_get_hierarchy(m, i, &h) == MOXI_OK && h.axis == no) put_hierarchy(m, i, --more);
    up(was);
}

/* The fields of one side of a matrix, below a line for that side. */
static void put_side(moxi_file *m, uint8_t owner_type, uint32_t no, const char *what, uint32_t left)
{
    size_t was;
    if (count_fields(m, owner_type, no) == 0) return;
    begin(left);
    printf("%s\n", what);
    was = down(left);
    put_fields(m, owner_type, no, 0);
    up(was);
}

static void put_matrix(moxi_file *m, const moxi_info *n, uint32_t no, int is_default)
{
    const uint32_t left = n->n_matrices - no - 1, rows = count_fields(m, MOXI_OWNER_MATRIX_ROWS, no) > 0, cols = count_fields(m, MOXI_OWNER_MATRIX_COLS, no) > 0;
    size_t was;
    moxi_matrix x;
    moxi_axis row, col;
    moxi_get_matrix(m, no, &x);
    moxi_get_axis(m, x.row_axis, &row);
    moxi_get_axis(m, x.col_axis, &col);
    begin_object(left, show_n(x.name.ptr, x.name.len), moxi_type_name(x.elem_type));
    detail("%" PRIu64 " %s " TIMES " %" PRIu64 " %s", x.n_rows, show_n(row.name.ptr, row.name.len), x.n_cols, show_n(col.name.ptr, col.name.len));
    if ((x.flags & MOXI_MATRIX_SYMMETRIC) != 0) detail("symmetric");
    if (verbose && (x.flags & MOXI_MATRIX_SPARSE) == 0) {
        detail("dense");
    } else if (verbose) {
        double cells = (double)x.n_rows * (double)x.n_cols;
        if ((x.flags & MOXI_MATRIX_SYMMETRIC) != 0) cells = (double)x.n_rows * ((double)x.n_rows + 1) / 2;
        detail("sparse implicit-%s", (x.flags & MOXI_MATRIX_IMPLICIT_MISSING) != 0 ? "missing" : "zero");
        detail("%" PRIu64 " cell%s stored (%.3g%%)", x.n_stored, plural(x.n_stored), cells > 0 ? 100.0 * (double)x.n_stored / cells : 0.0);
    }
    if (verbose && (x.n_rows != row.length || x.n_cols != col.length)) detail("part of %" PRIu64 " " TIMES " %" PRIu64, row.length, col.length);
    if (is_default) detail("default");
    end_object();
    was = down(left);
    put_attributes(m, MOXI_OWNER_MATRIX, no, rows + cols);
    put_side(m, MOXI_OWNER_MATRIX_ROWS, no, "rows", cols);
    put_side(m, MOXI_OWNER_MATRIX_COLS, no, "columns", 0);
    up(was);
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

/* What nobody chose: the format, the hash, the storage, and the attributes that writers make. */
static void put_facts(moxi_file *m, const moxi_info *n)
{
    char hash[65];
    uint32_t i, first, count;
    moxi_sha256_text(n->sha256, hash);
    printf("  %-22s moxi %u.%u, %" PRIu64 " bytes\n  %-22s %s\n", "format", n->major, n->minor, n->file_size, "sha256", hash);
    put_storage(m, n->n_blocks);
    moxi_attrs_of(m, MOXI_OWNER_FILE, 0, &first, &count);
    for (i = first; i < first + count; i++) {
        moxi_attr t;
        moxi_get_attr(m, i, &t);
        if (!is_generated(&t)) continue;
        printf("  %-22s ", show_n(t.key.ptr, t.key.len));
        show_value(m, t.array);
    }
}

/* The name of a file without its folder. */
static const char *base_name(const char *path)
{
    const char *s = path, *p;
    for (p = path; *p != '\0'; p++)
#if defined(_WIN32)
        if (*p == '/' || *p == '\\' || *p == ':') s = p + 1;
#else
        if (*p == '/') s = p + 1;
#endif
    return *s != '\0' ? s : path;
}

/* Is there more to say of the n columns of the history than that it is one: a column of the user's own, or
 * an attribute of one? */
static int has_own_columns(moxi_file *m, uint32_t first, uint32_t n)
{
    uint32_t i, count;
    for (i = first; i < first + n; i++) {
        moxi_field f;
        moxi_get_field(m, i, &f);
        moxi_attrs_of(m, MOXI_OWNER_FIELD, i, NULL, &count);
        if (count > 0 || moxi_key_info(MOXI_OWNER_HISTORY, f.name.ptr, f.name.len) == NULL) return 1;
    }
    return 0;
}

static void put_summary(moxi_file *m, const char *path)
{
    moxi_info n;
    uint32_t i, k, chosen = MOXI_NONE;

    moxi_get_info(m, &n);
    printf("%s\n", base_name(path));
    if (verbose) put_facts(m, &n);
    put_attributes(m, MOXI_OWNER_FILE, 0, 0);

    printf("\naxes\n");
    for (i = 0; i < n.n_axes; i++) put_axis(m, &n, i);

    if (n.n_matrices > 0) printf("\nmatrices\n");
    /* what the file says, and not that the first one is taken when it says nothing */
    if (moxi_find_attr(m, MOXI_OWNER_FILE, 0, "default", 7) == MOXI_NONE || moxi_default_matrix(m, &chosen) != MOXI_OK) chosen = MOXI_NONE;
    for (i = 0; i < n.n_matrices; i++) put_matrix(m, &n, i, n.n_matrices > 1 && i == chosen);

    moxi_fields_of(m, MOXI_OWNER_HISTORY, 0, &i, &k);
    if (k > 0) {
        moxi_field f;
        moxi_array_info a;
        moxi_get_field(m, i, &f);
        moxi_get_array(m, f.array, &a);
        printf("\nhistory %s<table", grey);
        n_details = 0;
        detail("%" PRIu64 " step%s", a.length, plural(a.length));
        end_object();
        if (verbose || has_own_columns(m, i, k)) put_fields(m, MOXI_OWNER_HISTORY, 0, 0);
    }
    free(lead.p);
}

int cmd_info(int argc, char **argv)
{
    cmdline l;
    const char *file;
    moxi_file *m;
    int json = 0, bad = 0;
    size_t i;
    split_line(&l, "info", argc, argv);
    for (i = 0; i < l.n_flags; i++) {
        if (strcmp(l.flags[i].name, "--json") == 0) json = 1;
        else if (strcmp(l.flags[i].name, "--verbose") == 0) verbose = 1;
        else die_usage("info", "unknown option '%s'", show(l.flags[i].name));
        if (l.n_operands == 0 && l.flags[i].n == 1) l.operand = l.flags[i].value, l.n_operands = 1; /* the file after an option */
        else check_values("info", &l.flags[i], 0, 0);
    }
    if (json && verbose) die_usage("info", "--json prints everything; leave out --verbose");
    if (l.n_operands == 0) die_usage("info", "no file given");
    if (l.n_operands > 1) die_usage("info", "one file at a time, please");
    file = l.operand[0];
    m = open_moxi(file);
    if (json) {
        if (moxi_validate(m) != MOXI_OK) die("%s: %s", file, moxi_errmsg(m));
        open_output(NULL);
        bad = cli_dump(m);
    } else {
        open_output(NULL); /* (lines end in the same way everywhere) */
        if (is_terminal()) grey = "\033[90m", plain = "\033[0m";
        put_summary(m, file);
    }
    moxi_close(m);
    free(l.flags);
    close_output(stdout, NULL);
    return bad;
}
