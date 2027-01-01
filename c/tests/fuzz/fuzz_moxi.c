/*
 * fuzz_moxi.c - feeds damaged files to the reader.
 *
 * run_one() opens a file from memory, validates it and reads everything in it
 * through every reading function, whatever the validation said; and makes a dataset
 * of it, or of some of it, and reads and writes that. It is run under ASan and UBSan,
 * and must neither crash, nor leak, nor take an amount of memory that is out of
 * proportion to the caller's limit.
 *
 * Damage at random is of little use here: nearly all of it stops at a checksum.
 * mutate() takes a file apart into its directory and its decoded blocks,
 * changes those, and puts the file together again with the right offsets, sizes
 * and CRCs, so that the change gets to the code behind the checksums. Some of
 * the time it damages the bytes of the file instead, with or without repair.
 *
 * Two ways to run it (see `make fuzz` and `make libfuzzer` in ../../Makefile):
 *
 *   a plain program with a random generator of its own, for any compiler:
 *     fuzz_moxi [--runs N] [--seconds S] [--seed X] FILE...
 *   Runs every FILE as it is, then N damaged copies. The same seed and files
 *   give the same runs. The input at a crash is saved as fuzz-crash.moxi.
 *
 *   with -DMOXI_LIBFUZZER and -fsanitize=fuzzer, a target of libFuzzer.
 *
 * Every input, a saved one too, is a file that `moxi validate` can be tried on.
 *
 * moxi.c is included, for its checksums and its table of record sizes.
 *
 * SPDX-License-Identifier: MIT
 */
#include "../../moxi.c"

#include <limits.h>

/* The limit that run_one gives the reader, and the most it may allocate at
 * once: a bitmap of that size, as one double per bit. */
#define LIMIT ((uint64_t)1 << 20)
#define MOST (65 * LIMIT)

#define DIE(what)                                                 \
    do {                                                          \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, what); \
        abort();                                                  \
    } while (0)

/* ---- reading ------------------------------------------------------------- */

typedef struct heap {
    long live, count, fail_at; /* fail_at: number of the allocation that fails, or -1 */
} heap;

static void *heap_alloc(void *ctx, size_t n)
{
    heap *h = (heap *)ctx;
    void *p;
    if (n > MOST) DIE("an allocation is out of proportion to the limit");
    if (h->count++ == h->fail_at) return NULL;
    p = malloc(n);
    if (p != NULL) {
        h->live++;
        memset(p, 0xA5, n < 4096 ? n : 4096);
    }
    return p;
}

static void heap_release(void *ctx, void *p)
{
    ((heap *)ctx)->live--;
    free(p);
}

static volatile unsigned sink_hole; /* so that what is read is not optimised away */

static void use_text(moxi_str s)
{
    uint32_t i;
    for (i = 0; i < s.len; i++) sink_hole += (unsigned char)s.ptr[i];
}

static void use_array(moxi_file *f, uint32_t no)
{
    moxi_array a;
    moxi_str s;
    uint64_t i;
    if (moxi_read_array(f, no, &a) != MOXI_OK) return;
    if (a.type == MOXI_STRING) {
        for (i = 0; i < a.length; i++)
            if (moxi_array_string(&a, i, &s) == MOXI_OK) use_text(s);
    } else if (a.type == MOXI_LIST) {
        const uint64_t *off = (const uint64_t *)a.data;
        moxi_array_info child;
        if (moxi_get_array(f, a.child_array, &child) != MOXI_OK) DIE("a list without a child");
        for (i = 0; i < a.length; i++)
            if (off[i] > off[i + 1] || off[i + 1] > child.length) DIE("a list runs past its child");
    } else {
        void *out = malloc((size_t)(a.length * 8 + 1));
        if (out == NULL) DIE("malloc");
        uint8_t type;
        const double minus_one = -1.0;
        const int32_t low = INT32_MIN;
        for (type = MOXI_INT8; type <= MOXI_FLOAT64; type++) moxi_array_copy(&a, type, out, NULL);
        moxi_array_copy(&a, MOXI_INT32, out, &low);
        moxi_array_copy(&a, MOXI_FLOAT64, out, &minus_one);
        moxi_array_copy(&a, MOXI_UINT64, out, NULL);
        if (a.logical == MOXI_L_ENUM || a.logical == MOXI_L_REF) {
            const uint64_t *v = (const uint64_t *)out;
            uint64_t end;
            if (a.logical == MOXI_L_ENUM) {
                moxi_array_info levels;
                if (moxi_get_array(f, a.child_array, &levels) != MOXI_OK) DIE("an enum without levels");
                end = levels.length;
            } else {
                moxi_axis x;
                if (moxi_get_axis(f, a.logical_param, &x) != MOXI_OK) DIE("a ref without an axis");
                end = x.length;
            }
            for (i = 0; i < a.length; i++)
                if (MOXI_IS_VALID(&a, i) && v[i] >= end) DIE("a code or ref is out of range");
        }
        free(out);
    }
    moxi_free_array(f, &a);
}

static void use_owner(moxi_file *f, uint8_t type, uint32_t owner)
{
    uint32_t first, n, i;
    moxi_fields_of(f, type, owner, &first, &n);
    for (i = 0; i < n; i++) {
        moxi_field x;
        if (moxi_get_field(f, first + i, &x) != MOXI_OK || x.owner != owner) DIE("fields_of");
        use_text(x.name);
        if (moxi_find_field(f, type, owner, x.name.ptr, x.name.len) != first + i) DIE("find_field");
        use_array(f, x.array);
        if (x.reason_array != MOXI_NONE) use_array(f, x.reason_array);
    }
    moxi_attrs_of(f, type, owner, &first, &n);
    for (i = 0; i < n; i++) {
        moxi_attr x;
        if (moxi_get_attr(f, first + i, &x) != MOXI_OK || x.owner != owner) DIE("attrs_of");
        use_text(x.key);
        if (moxi_find_attr(f, type, owner, x.key.ptr, x.key.len) != first + i) DIE("find_attr");
        use_array(f, x.array);
    }
}

/* Reads rows first .. first + n - 1 in every other way, and compares them with the
 * whole matrix, which is in d and valid, row by row. */
static void compare_rows(moxi_file *f, uint32_t no, uint64_t first, uint64_t n, const moxi_dense *all, uint64_t n_cols)
{
    const unsigned es = mx_elem_size(all->type);
    const uint8_t *whole = (const uint8_t *)all->data;
    uint64_t r, c, i;
    int by_column, rc;
    for (by_column = 0; by_column < 2; by_column++) {
        moxi_dense d = *all;
        moxi_sparse s;
        d.by_column = by_column;
        d.data = malloc((size_t)(n * n_cols * es + 1));
        d.validity = (uint8_t *)malloc((size_t)(n * n_cols / 8 + 1));
        if (d.data == NULL || d.validity == NULL) DIE("malloc");
        rc = moxi_read_matrix_dense(f, no, first, n, &d);
        if (rc != MOXI_OK && rc != MOXI_E_NOMEM) DIE("some rows cannot be read, but all can");
        for (r = 0; r < n && rc == MOXI_OK; r++)
            for (c = 0; c < n_cols; c++) {
                uint64_t at = by_column ? c * n + r : r * n_cols + c, from = (first + r) * n_cols + c;
                if (memcmp((const uint8_t *)d.data + at * es, whole + from * es, es) != 0 || MOXI_BIT(d.validity, at) != MOXI_BIT(all->validity, from))
                    DIE("some rows are not the same as when all are read");
            }
        free(d.data);
        free(d.validity);

        memset(&s, 0, sizeof s);
        s.by_column = by_column;
        rc = moxi_read_matrix_sparse(f, no, first, n, &s);
        if (rc == MOXI_OK) {
            uint64_t n_major = by_column ? n_cols : n, listed = 0, there = 0;
            if (s.offsets[0] != 0 || s.offsets[n_major] != s.n_entries || s.n_rows != n || s.n_cols != n_cols || s.type != all->type) DIE("sparse shape");
            for (r = 0; r < n_major; r++)
                for (i = s.offsets[r]; i < s.offsets[r + 1]; i++, listed++) {
                    uint64_t from = by_column ? (first + s.indices[i]) * n_cols + r : (first + r) * n_cols + s.indices[i];
                    if (s.indices[i] >= (by_column ? n : n_cols) || (i > s.offsets[r] && s.indices[i] <= s.indices[i - 1])) DIE("sparse indices");
                    if (memcmp((const uint8_t *)s.values + i * es, whole + from * es, es) != 0 ||
                        (s.validity == NULL ? 1u : MOXI_BIT(s.validity, i)) != MOXI_BIT(all->validity, from))
                        DIE("a sparse cell is not the same as the dense one");
                }
            for (i = first * n_cols; i < (first + n) * n_cols; i++) {
                moxi_values v;
                mx_run run;
                memset(&v, 0, sizeof v);
                v.data = all->data;
                v.type = all->type;
                mx_load(&v, mx_from(i, 1), 1, &run);
                there += s.implicit_missing ? MOXI_BIT(all->validity, i) : !MOXI_BIT(all->validity, i) || !mx_plain_zero(&run, 0);
            }
            if (listed != s.n_entries || there != listed) DIE("a sparse matrix lacks a cell");
            if (by_column == 0) {
                uint64_t missing = 0;
                for (i = first * n_cols; i < (first + n) * n_cols; i++) missing += !MOXI_BIT(all->validity, i);
                if (s.n_missing != missing || (s.validity == NULL) != (missing == 0)) DIE("the missing cells of a sparse matrix");
            }
            moxi_free_sparse(f, &s);
        } else if (rc != MOXI_E_NOMEM && rc != MOXI_E_LIMIT) {
            DIE("some rows cannot be read as sparse, but all can");
        }
    }
}

/* Are these the same numbers? Which NaN one is has no meaning (spec F7.3), and does change:
 * on the way through a double a signaling NaN of 4 bytes becomes a quiet one. */
static int same_cells(uint8_t type, const void *a, const void *b, uint64_t size)
{
    const uint8_t *p = (const uint8_t *)a, *q = (const uint8_t *)b;
    uint64_t i;
    if (type != MOXI_FLOAT32) return memcmp(a, b, (size_t)size) == 0;
    for (i = 0; i < size; i += 4) {
        float v, w;
        memcpy(&v, p + i, 4);
        memcpy(&w, q + i, 4);
        if (memcmp(p + i, q + i, 4) != 0 && !(v != v && w != w)) return 0;
    }
    return 1;
}

static void use_matrix(moxi_file *f, uint32_t no)
{
    moxi_matrix x;
    moxi_chunk c;
    moxi_sparse s;
    uint64_t cells, i;
    uint32_t k;
    if (moxi_get_matrix(f, no, &x) != MOXI_OK) DIE("a record is missing");
    use_text(x.name);
    if (moxi_find_matrix(f, x.name.ptr, x.name.len) != no) DIE("find_matrix");
    if (x.row_map != MOXI_NONE) use_array(f, x.row_map);
    if (x.col_map != MOXI_NONE) use_array(f, x.col_map);
    for (k = 0; k < x.n_chunks; k++)
        if (moxi_get_chunk(f, x.first_chunk + k, &c) != MOXI_OK) DIE("a matrix without its chunks");
    memset(&s, 0, sizeof s);
    if (moxi_read_matrix_sparse(f, no, 0, MOXI_ALL, &s) == MOXI_OK) {
        if (s.offsets[0] != 0 || s.offsets[s.n_rows] != s.n_entries) DIE("CSR offsets");
        for (i = 0; i < s.n_entries; i++)
            if (s.indices[i] >= s.n_cols) DIE("a CSR column is out of range");
        moxi_free_sparse(f, &s);
    }
    /* A caller of these allocates the table and so decides on its size. */
    if (mx_mul(x.n_rows, x.n_cols, &cells) && cells <= LIMIT) {
        const int32_t low = INT32_MIN;
        moxi_dense d;
        memset(&d, 0, sizeof d);
        d.data = malloc((size_t)cells * 8 + 1);
        d.validity = (uint8_t *)malloc((size_t)cells / 8 + 1);
        if (d.data == NULL || d.validity == NULL) DIE("malloc");
        d.type = MOXI_INT32;
        d.missing = &low;
        moxi_read_matrix_dense(f, no, x.n_rows / 2, MOXI_ALL, &d);
        d.type = 0;
        d.missing = NULL;
        if (moxi_read_matrix_dense(f, no, 0, MOXI_ALL, &d) == MOXI_OK && cells > 0 && cells <= 1 << 16) {
            uint64_t a = x.n_stored % (x.n_rows + 1), b = (x.n_stored * 7 + x.n_cols) % (x.n_rows + 1);
            compare_rows(f, no, 0, x.n_rows, &d, x.n_cols);
            compare_rows(f, no, a < b ? a : b, a < b ? b - a : a - b, &d, x.n_cols);
        }
        if (x.elem_type != MOXI_BOOL && x.elem_type == d.type) { /* and the cells where they are */
            moxi_array a;
            if (moxi_read_matrix_array(f, no, x.elem_type, &a) == MOXI_OK && a.data != NULL) {
                if (a.length != cells) DIE("the array of a matrix has the wrong length");
                if (moxi_read_matrix_dense(f, no, 0, MOXI_ALL, &d) == MOXI_OK && !same_cells(x.elem_type, a.data, d.data, a.data_size)) DIE("the array of a matrix is another one");
                moxi_free_array(f, &a);
            }
        }
        free(d.data);
        free(d.validity);
    }
}

/* Reads everything in a file or a dataset, through every reading function. */
static int use_all(moxi_file *f, size_t size)
{
    moxi_info n;
    uint32_t i;
    int rc, key;
    if (moxi_get_info(f, &n) != MOXI_OK) DIE("a record is missing");
    rc = moxi_validate(f);
    if (rc != MOXI_OK && moxi_errmsg(f)[0] == '\0') DIE("no message");
    for (i = 0; i < n.n_blocks; i++) {
        moxi_block_info b;
        if (moxi_get_block(f, i, &b) != MOXI_OK || b.offset + b.stored_size > size) DIE("a block outside of the file");
    }
    for (i = 0; i < n.n_arrays; i++) use_array(f, i);
    use_owner(f, MOXI_OWNER_FILE, 0);
    use_owner(f, MOXI_OWNER_HISTORY, 0);
    for (i = 0; i < n.n_axes; i++) {
        moxi_axis x;
        if (moxi_get_axis(f, i, &x) != MOXI_OK) DIE("a record is missing");
        if (moxi_find_axis(f, x.name.ptr, x.name.len) != i) DIE("find_axis");
        use_array(f, x.ids_array);
        use_owner(f, MOXI_OWNER_AXIS, i);
    }
    for (i = 0; i < n.n_fields; i++) use_owner(f, MOXI_OWNER_FIELD, i);
    for (i = 0; i < n.n_matrices; i++) {
        use_matrix(f, i);
        use_owner(f, MOXI_OWNER_MATRIX, i);
        use_owner(f, MOXI_OWNER_MATRIX_ROWS, i);
        use_owner(f, MOXI_OWNER_MATRIX_COLS, i);
    }
    for (i = 0; i < n.n_trees; i++) {
        moxi_tree t;
        if (moxi_get_tree(f, i, &t) != MOXI_OK) DIE("a record is missing");
        use_text(t.name);
        use_array(f, t.parent_array);
        if (t.length_array != MOXI_NONE) use_array(f, t.length_array);
        if (t.label_array != MOXI_NONE) use_array(f, t.label_array);
        if (t.support_array != MOXI_NONE) use_array(f, t.support_array);
        use_owner(f, MOXI_OWNER_TREE, i);
    }
    for (i = 0; i < n.n_hierarchies; i++) {
        moxi_hierarchy t;
        moxi_level lv;
        uint32_t k;
        if (moxi_get_hierarchy(f, i, &t) != MOXI_OK) DIE("a record is missing");
        use_text(t.name);
        for (k = 0; k < t.n_levels; k++)
            if (moxi_get_level(f, t.first_level + k, &lv) != MOXI_OK || lv.field >= n.n_fields ||
                (lv.confidence_field != MOXI_NONE && lv.confidence_field >= n.n_fields))
                DIE("a level without its field");
        use_owner(f, MOXI_OWNER_HIERARCHY, i);
    }
    moxi_default_matrix(f, &i);
    for (i = 0; i < n.n_axes; i++)
        for (key = MOXI_KEY_SUBJECT; key <= MOXI_KEY_BATCH; key++) {
            uint32_t no = 0;
            moxi_field fd;
            const int got = moxi_axis_key(f, i, key, &no);
            if (rc == MOXI_OK && got != MOXI_OK && got != MOXI_E_NOMEM) DIE("a valid file whose keys are wrong");
            if (no != MOXI_NONE && (got != MOXI_OK || moxi_get_field(f, no, &fd) != MOXI_OK || fd.owner_type != MOXI_OWNER_AXIS || fd.owner != i))
                DIE("a key that names no field of its axis");
        }
    return rc;
}

static int count_bytes(void *ctx, const void *buf, size_t n)
{
    sink_hole += n > 0 ? *(const uint8_t *)buf : 0u;
    *(uint64_t *)ctx += n;
    return 0;
}

/* Makes a dataset of the file and reads that; and writes one into a file. `way` chooses the
 * entries of an axis, what to leave out, and whether to decode everything first. Of a file
 * that is valid, each of these must work. */
static void use_as_dataset(moxi_file *f, const heap *h, uint32_t way, int valid)
{
    moxi_writer_options o;
    moxi_change ch;
    moxi_object drop;
    moxi_info n;
    moxi_axis x;
    moxi_sink sink;
    uint64_t written = 0;
    int pass, rc;
    uint32_t *entries = NULL;
    if (moxi_get_info(f, &n) != MOXI_OK) DIE("a record is missing");
    memset(&ch, 0, sizeof ch);
    ch.load = way & 1;
    ch.same_file = way >> 1 & 1;
    if (way >> 2 & 1) {
        static const uint8_t kinds[6] = {MOXI_OWNER_AXIS, MOXI_OWNER_FIELD, MOXI_OWNER_MATRIX, MOXI_OWNER_TREE, MOXI_OWNER_HIERARCHY, MOXI_ATTRIBUTE};
        const uint32_t counts[6] = {n.n_axes, n.n_fields, n.n_matrices, n.n_trees, n.n_hierarchies, n.n_attrs};
        const uint32_t kind = (way >> 8) % 6;
        drop.kind = kinds[kind];
        drop.number = counts[kind] > 0 ? (way >> 11) % counts[kind] : 0;
        ch.drop = &drop;
        ch.n_drop = counts[kind] > (kind == 0 ? 1u : 0u);
        if (kind == 0 && drop.number == 0) drop.number = 1;
    }
    ch.axis = (way >> 16) % n.n_axes;
    if (moxi_get_axis(f, ch.axis, &x) != MOXI_OK) DIE("a record is missing");
    if ((way >> 3 & 1) && x.length <= LIMIT && !(ch.n_drop > 0 && drop.kind == MOXI_OWNER_AXIS && drop.number == ch.axis)) {
        /* some, in reverse in blocks */
        const uint32_t len = (uint32_t)x.length;
        uint32_t i;
        entries = (uint32_t *)malloc((size_t)(len + 1) * sizeof *entries);
        if (entries == NULL) DIE("malloc");
        for (i = 0; i < len; i++) {
            const uint32_t e = (way >> 4 & 1) ? len - 1 - i : i;
            if ((way >> 5 & 1) && ((e * 2654435761u) >> 30) == (way >> 20 & 3)) continue;
            entries[ch.n_entries++] = e;
        }
        ch.entries = entries;
    }
    for (pass = 0; pass < 2; pass++) {
        moxi_writer *w = NULL;
        moxi_file *g = NULL;
        moxi_writer_options_init(&o);
        o.allocator.alloc = heap_alloc;
        o.allocator.release = heap_release;
        o.allocator.ctx = (void *)(uintptr_t)h;
        o.level = 1;
        sink.write = count_bytes;
        sink.ctx = &written;
        rc = pass == 0 ? moxi_writer_open_dataset(&o, &w) : moxi_writer_open(&sink, &o, &w);
        if (rc == MOXI_OK) rc = moxi_add_dataset(w, f, &ch);
        if (rc == MOXI_OK && pass == 0 && (way >> 6 & 1)) {
            static const char *const cite[2] = {"10.1/x", ""},
                              *const hash[1] = {"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"};
            const int64_t when = 0;
            const double seconds = way >> 8 & 1 ? 0.5 : 60;
            moxi_step step;
            memset(&step, 0, sizeof step);
            step.time = way >> 7 & 1 ? &when : NULL;
            step.tool = "fuzz";
            if (way >> 9 & 1) {
                step.citations = cite, step.n_citations = way >> 10 & 1 ? 2 : 0;
                step.inputs = hash, step.n_inputs = 1;
                step.environment = "{}";
                step.duration = &seconds;
            }
            rc = moxi_add_step(w, &step);
            if (rc == MOXI_E_ARG || rc == MOXI_E_RANGE) rc = MOXI_OK; /* it does not go with a column; nothing has changed */
        }
        if (rc == MOXI_OK && pass == 0 && (way >> 7 & 1) && ch.n_drop == 0 && n.n_fields > 0) {
            rc = moxi_link_field(w, (way >> 11) % n.n_fields, (way >> 16) % n.n_axes);
            if (rc == MOXI_OK) valid = 0; /* a level of a hierarchy, for one, may not be a ref */
            if (rc == MOXI_E_ARG) rc = MOXI_OK; /* the values are not there; nothing has changed */
        }
        if (rc == MOXI_OK) rc = pass == 0 ? moxi_writer_finish_dataset(w, &g) : moxi_writer_finish(w);
        if (rc != MOXI_OK && w != NULL && moxi_writer_errmsg(w)[0] == '\0') DIE("no message");
        if (rc != MOXI_OK && rc != MOXI_E_NOMEM && valid) DIE(moxi_writer_errmsg(w));
        moxi_writer_close(w);
        if (g != NULL) {
            rc = use_all(g, 0);
            if (rc != MOXI_OK && rc != MOXI_E_NOMEM && valid) DIE(moxi_errmsg(g));
            moxi_close(g);
        }
    }
    free(entries);
}

static int read_all(const uint8_t *data, size_t size, long fail_at)
{
    heap h;
    moxi_open_options oo;
    moxi_file *f = NULL;
    char err[256];
    int rc;
    h.live = h.count = 0;
    h.fail_at = fail_at;
    memset(&oo, 0, sizeof oo);
    oo.allocator.alloc = heap_alloc;
    oo.allocator.release = heap_release;
    oo.allocator.ctx = &h;
    oo.max_block_size = LIMIT;
    oo.errbuf = err;
    oo.errbuf_size = sizeof err;
    rc = moxi_open_memory(data, size, &oo, &f);
    if (rc == MOXI_OK) {
        const uint32_t way = mx_crc32(0, data, size) * 2654435761u;
        rc = use_all(f, size);
        if (fail_at >= 0) h.count = 0; /* so that this runs out of memory, too */
        if (way % 4 == 0 || fail_at >= 0 || rc == MOXI_OK) use_as_dataset(f, &h, way >> 2 ^ way << 7, rc == MOXI_OK);
        moxi_close(f);
    }
    if (h.live != 0) DIE("a leak");
    return rc;
}

static int run_one(const uint8_t *data, size_t size)
{
    int rc = read_all(data, size, -1);
    uint32_t c = mx_crc32(0, data, size);
    if (c % 16 == 0) read_all(data, size, (long)(c >> 4) % 300); /* once more, short of memory */
    return rc;
}

/* ---- damage --------------------------------------------------------------- */

static uint64_t rng_state;

static uint32_t rnd(uint32_t n) /* 0 .. n-1 */
{
    uint64_t z = (rng_state += 0x9E3779B97F4A7C15u);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9u;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBu;
    return n == 0 ? 0 : (uint32_t)((z ^ (z >> 31)) % n);
}

/* Changes some bytes of p, n of them with room for max. Returns the new
 * number. */
static size_t change_bytes(uint8_t *p, size_t n, size_t max)
{
    uint32_t k;
    if (n == 0) {
        if (max == 0) return 0;
        p[0] = (uint8_t)rnd(256);
        return 1;
    }
    for (k = 1 + rnd(4); k > 0; k--) {
        size_t at = rnd((uint32_t)n), m;
        switch (rnd(8)) {
        case 0: p[at] ^= (uint8_t)(1u << rnd(8)); break;
        case 1: p[at] = (uint8_t)rnd(256); break;
        case 2: p[at] = (uint8_t)(rnd(2) ? 0xFF : 0); break;
        case 3: p[at] = (uint8_t)(p[at] + (rnd(2) ? 1 : -1)); break;
        case 4: /* a number, at its natural alignment */
            m = (size_t)2 << rnd(3);
            at -= at % m;
            if (at + m <= n) mx_wrn(p + at, (unsigned)m, mx_rdn(p + at, (unsigned)m) + rnd(5) - 2);
            break;
        case 5: /* one stretch over another */
            m = 1 + rnd(16);
            if (at + m <= n) memmove(p + rnd((uint32_t)(n - m + 1)), p + at, m);
            break;
        case 6: /* out */
            m = 1 + rnd(8);
            if (at + m < n) {
                memmove(p + at, p + at + m, n - at - m);
                n -= m;
            }
            break;
        default: /* in */
            m = 1 + rnd(8);
            if (n + m <= max) {
                memmove(p + at + m, p + at, n - at);
                n += m;
            }
            break;
        }
    }
    return n;
}

#ifdef MOXI_LIBFUZZER
size_t LLVMFuzzerMutate(uint8_t *data, size_t size, size_t max);
#define any_bytes(p, n, max) (rnd(2) ? LLVMFuzzerMutate(p, n, max) : change_bytes(p, n, max))
#else
#define any_bytes change_bytes
#endif

/* A file in parts: the directory and the blocks. A block is decoded, as far as
 * its codec goes, only when it is to be changed. */
#define MAX_PARTS 512
#define SLACK 4096 /* room for a part to grow */

typedef struct part {
    const uint8_t *stored; /* in the file */
    size_t n_stored;
    uint64_t decoded;
    uint8_t *p; /* NULL: not decoded */
    size_t n, cap;
    int codec;
} part;

typedef struct parts {
    part dir;
    uint32_t n_blocks;
    uint64_t block_table; /* where in the directory */
    uint32_t block_rec;
    ZSTD_DCtx *dctx;
    ZSTD_CCtx *cctx;
    part blocks[MAX_PARTS];
} parts;

static void free_parts(parts *x)
{
    uint32_t i;
    for (i = 0; i < x->n_blocks; i++) free(x->blocks[i].p);
    free(x->dir.p);
}

static int take_part(part *x, const uint8_t *file, size_t size, const uint8_t *desc)
{
    uint64_t at = mx_rd64(desc), stored = mx_rd64(desc + 8);
    memset(x, 0, sizeof *x);
    x->decoded = mx_rd64(desc + 16);
    if (at > size || stored > size - at || x->decoded > LIMIT) return 0;
    x->codec = desc[28];
    x->stored = file + at;
    x->n_stored = (size_t)stored;
    return 1;
}

static void decode_part(parts *x, part *y)
{
    if (y->p != NULL) return;
    y->cap = (y->codec == MOXI_CODEC_ZSTD && y->decoded > y->n_stored ? (size_t)y->decoded : y->n_stored) + SLACK;
    y->p = (uint8_t *)calloc(y->cap, 1);
    if (y->p == NULL) DIE("malloc");
    if (y->codec == MOXI_CODEC_ZSTD) {
        y->n = ZSTD_decompressDCtx(x->dctx, y->p, (size_t)y->decoded, y->stored, y->n_stored);
        if (!ZSTD_isError(y->n)) return;
        y->codec = -1; /* keep it as it is */
    }
    y->n = y->n_stored;
    memcpy(y->p, y->stored, y->n);
}

/* The entry of a table in the directory, or NULL when that makes no sense. */
static uint8_t *find_table(parts *x, unsigned id)
{
    uint32_t n, i;
    if (x->dir.n < 8) return NULL;
    n = mx_rd32(x->dir.p);
    for (i = 0; i < n && 8 + 24 * (uint64_t)(i + 1) <= x->dir.n; i++) {
        uint8_t *e = x->dir.p + 8 + 24 * (size_t)i;
        uint64_t count = mx_rd64(e + 8), at = mx_rd64(e + 16), rec = mx_rd32(e + 4);
        if (mx_rd16(e) == id)
            return at <= x->dir.n && rec > 0 && rec < 4096 && count <= (x->dir.n - at) / rec ? e : NULL;
    }
    return NULL;
}

static int take_apart(parts *x, const uint8_t *file, size_t size)
{
    uint8_t *e;
    uint32_t i, n;
    x->n_blocks = 0;
    if (x->dctx == NULL) x->dctx = ZSTD_createDCtx();
    if (x->cctx == NULL) x->cctx = ZSTD_createCCtx();
    if (x->dctx == NULL || x->cctx == NULL) DIE("malloc");
    if (size < MX_HEADER_SIZE + MX_TRAILER_SIZE || !take_part(&x->dir, file, size, file + size - MX_TRAILER_SIZE)) return 0;
    decode_part(x, &x->dir);
    e = find_table(x, MX_T_BLOCK);
    if (e == NULL || mx_rd64(e + 8) > MAX_PARTS || mx_rd32(e + 4) < MX_BLOCK_REC) {
        free_parts(x);
        return 0;
    }
    x->block_table = mx_rd64(e + 16);
    x->block_rec = mx_rd32(e + 4);
    n = (uint32_t)mx_rd64(e + 8);
    for (i = 0; i < n; i++) {
        if (!take_part(&x->blocks[i], file, size, x->dir.p + x->block_table + (uint64_t)i * x->block_rec)) {
            free_parts(x);
            return 0;
        }
        x->n_blocks++;
    }
    return 1;
}

typedef struct out_buf {
    uint8_t *p;
    size_t n, max;
    int full;
} out_buf;

/* Appends a part, encoded, and fills in the numbers of its descriptor. The
 * decoded size is set only when the part itself has changed its size: what the
 * damage did to the descriptor is to stay. */
static void put_part(out_buf *o, ZSTD_CCtx *cctx, const part *x, uint8_t *desc, int set_decoded)
{
    size_t at = (o->n + 7) & ~(size_t)7, n = x->p != NULL ? x->n : x->n_stored;
    if (o->full || at + ZSTD_compressBound(n) > o->max) {
        o->full = 1;
        return;
    }
    memset(o->p + o->n, 0, at - o->n);
    if (x->p == NULL) memcpy(o->p + at, x->stored, n);
    else if (x->codec == MOXI_CODEC_ZSTD && n > 0) n = ZSTD_compressCCtx(cctx, o->p + at, o->max - at, x->p, x->n, 1);
    else memcpy(o->p + at, x->p, n);
    if (ZSTD_isError(n)) DIE("ZSTD_compress");
    mx_wr64(desc, at);
    mx_wr64(desc + 8, n);
    if (set_decoded) mx_wr64(desc + 16, x->n);
    if (x->p != NULL) mx_wr32(desc + 24, mx_crc32(0, o->p + at, n));
    o->n = at + n;
}

/* Writes the trailer of a file whose directory ends at o->n. */
static void put_trailer(out_buf *o, uint8_t *tail)
{
    size_t at = (o->n + 7) & ~(size_t)7;
    mx_sha256 sha;
    if (o->full || at + MX_TRAILER_SIZE > o->max) {
        o->full = 1;
        return;
    }
    memset(o->p + o->n, 0, at - o->n);
    mx_wr64(tail + 32, at + MX_TRAILER_SIZE);
    memcpy(tail + MX_TRAILER_MAGIC, MX_END_MAGIC, 8);
    memcpy(o->p + at, tail, MX_TRAILER_SIZE);
    o->n = at + MX_TRAILER_SIZE;
    if (rnd(4) != 0) return; /* the hash is slow, and only looked at when all else is right */
    mx_sha256_init(&sha);
    mx_sha256_update(&sha, o->p, o->n - 32);
    mx_sha256_final(&sha, o->p + o->n - 32);
}

static size_t put_together(parts *x, const uint8_t *head, uint8_t *tail, uint8_t *out, size_t max)
{
    out_buf o;
    uint32_t i;
    o.p = out;
    o.n = MX_HEADER_SIZE;
    o.max = max;
    o.full = 0;
    memcpy(out, head, MX_HEADER_SIZE);
    for (i = 0; i < x->n_blocks && !o.full; i++) {
        uint64_t at = x->block_table + (uint64_t)i * x->block_rec;
        const part *b = &x->blocks[i];
        if (at + MX_BLOCK_REC <= x->dir.n) put_part(&o, x->cctx, b, x->dir.p + at, b->p != NULL && b->n != b->decoded);
    }
    put_part(&o, x->cctx, &x->dir, tail, 1);
    put_trailer(&o, tail);
    return o.full ? 0 : o.n;
}

/* A value for a field of `width` bytes: one that means something somewhere. */
static uint64_t odd_value(parts *x, uint64_t old, unsigned width)
{
    uint8_t *e = find_table(x, 1 + rnd(MX_N_TABLES));
    uint64_t count = e != NULL ? mx_rd64(e + 8) : 0, v;
    switch (rnd(12)) {
    case 0: v = 0; break;
    case 1: v = old + 1; break;
    case 2: v = old - 1; break;
    case 3: v = count; break;
    case 4: v = count - 1; break;
    case 5: v = count > 0 ? rnd((uint32_t)count) : 0; break;
    case 6: v = MOXI_NONE; break;
    case 7: v = 0x7FFFFFF0u; break;
    case 8: v = (uint64_t)1 << rnd(64); break;
    case 9: v = UINT64_MAX - rnd(9); break;
    case 10: v = rnd(16); break;
    default: v = old ^ ((uint64_t)1 << rnd(8 * width)); break;
    }
    return v;
}

/* Keeps NAMES in step with a table that has lost its last record, or got one
 * more: takes out the name of that record, or puts in a new one. `before` is the
 * number of records that the table had. Without this, every such file would end
 * at the check that there are as many names as records. */
static void change_names(parts *x, unsigned id, uint64_t before, int more)
{
    static const uint8_t order[] = {MX_T_AXIS, MX_T_FIELD, MX_T_MATRIX, MX_T_TREE, MX_T_HIERARCHY, MX_T_ATTR};
    uint8_t *e = find_table(x, MX_T_NAMES), *t, *p;
    uint64_t skip = more ? before : before - 1;
    size_t i, at = 0, n, to, len;
    char name[24];
    for (i = 0; i < sizeof order && order[i] != id; i++) {
        t = find_table(x, order[i]);
        if (t == NULL) return;
        skip += mx_rd64(t + 8);
    }
    if (e == NULL || i == sizeof order) return; /* BLOCK, ARRAY, CHUNK and LEVEL have no names */
    n = (size_t)mx_rd64(e + 8);
    p = x->dir.p + mx_rd64(e + 16);
    for (; skip > 0 && at < n; at++) skip -= p[at] == 0;
    if (skip > 0) return;
    if (!more) {
        for (len = 0; at + len < n && p[at + len] != 0; len++) {}
        if (at + len == n) return;
        memmove(p + at, p + at + len + 1, n - at - len - 1);
        mx_wr64(e + 8, n - len - 1);
        return;
    }
    to = (x->dir.n + 7) & ~(size_t)7; /* there is no room for it but at the end */
    len = (size_t)sprintf(name, "lab:new%lu", (unsigned long)rnd(1000)) + 1;
    if (to + n + len > x->dir.cap) return;
    memset(x->dir.p + x->dir.n, 0, to - x->dir.n);
    memcpy(x->dir.p + to, p, at);
    memcpy(x->dir.p + to + at, name, len);
    memcpy(x->dir.p + to + at + len, p + at, n - at);
    mx_wr64(e + 8, n + len);
    mx_wr64(e + 16, to);
    x->dir.n = to + n + len;
}

/* Puts an odd value into one field of record `no` of a table. */
static void change_field(parts *x, unsigned id, uint64_t no)
{
    /* the widths of the fields of each record, in order; 3 is padding */
    static const char *const fields[MX_N_TABLES + 1] = {
        "", "1", /* BLOCK */ "8884111", /* ARRAY */ "1124444488", /* AXIS */ "1348", /* FIELD */ "13444",
        /* MATRIX */ "4444888441124", /* CHUNK */ "884444", /* TREE */ "4484444", /* HIERARCHY */ "4444",
        /* LEVEL */ "44", /* ATTR */ "112444"};
    uint8_t *e = find_table(x, id), *rec;
    unsigned width, at = 0;
    uint64_t count, start;
    uint32_t size, i;
    const char *w;
    if (e == NULL) return;
    count = mx_rd64(e + 8);
    size = mx_rd32(e + 4);
    start = mx_rd64(e + 16);
    for (w = fields[id]; *w != '\0'; w++) at += (unsigned)(*w - '0');
    if (MX_REC_SIZE[id] - at > 1) DIE("the table of fields is out of date"); /* BLOCK ends with a byte that is reserved */
    w = fields[id];
    for (at = 0, i = rnd((uint32_t)strlen(w)); i > 0; i--) at += (unsigned)(*w++ - '0');
    width = *w == '3' ? 1u : (unsigned)(*w - '0');
    if (no >= count || at + width > size) return;
    rec = x->dir.p + start + no * size + at;
    if (rnd(4) == 0) memmove(rec, x->dir.p + start + (uint64_t)rnd((uint32_t)count) * size + at, width); /* that of another record */
    else mx_wrn(rec, width, odd_value(x, mx_rdn(rec, width), width));
}

/* One change of the directory, mostly at a place where a number is. */
static void change_directory(parts *x)
{
    unsigned id = 0, width = 1, at = 0;
    uint8_t *e = NULL, *rec;
    uint64_t count, start;
    uint32_t size, i, j;
    for (i = 0; i < 8 && (e == NULL || mx_rd64(e + 8) == 0); i++) /* small files have many empty tables */
        e = find_table(x, id = 2 + rnd(MX_N_TABLES - 1));
    if (e == NULL || rnd(16) == 0) { /* the entries, or anything */
        size_t to = 8 + 24 * (size_t)MX_N_TABLES;
        at = rnd((uint32_t)(rnd(2) && to < x->dir.n ? to : x->dir.n));
        width = 1u << rnd(4);
        at -= at % width;
        if (at + width <= x->dir.n) mx_wrn(x->dir.p + at, width, odd_value(x, mx_rdn(x->dir.p + at, width), width));
        return;
    }
    count = mx_rd64(e + 8);
    size = mx_rd32(e + 4);
    start = mx_rd64(e + 16);
    switch (rnd(12)) {
    case 0: /* one record more or fewer */
        if (rnd(2) && count > 0) {
            change_names(x, id, count, 0);
            mx_wr64(e + 8, count - 1);
        } else if (count > 0) {
            size_t to = (x->dir.n + 7) & ~(size_t)7, n = (size_t)(count * size);
            if (to + n + size > x->dir.cap || id == MX_T_BLOCK) return;
            memset(x->dir.p + x->dir.n, 0, to - x->dir.n);
            memmove(x->dir.p + to, x->dir.p + start, n);
            memmove(x->dir.p + to + n, x->dir.p + to + rnd((uint32_t)count) * (size_t)size, size);
            mx_wr64(e + 8, count + 1);
            mx_wr64(e + 16, to);
            x->dir.n = to + n + size;
            change_names(x, id, count, 1);
            if (rnd(2)) change_field(x, id, count);
        }
        return;
    case 1: /* two records change places, or one overwrites the other */
        if (count < 2) return;
        i = rnd((uint32_t)count);
        j = rnd((uint32_t)count);
        rec = x->dir.p + start;
        if (rnd(2)) memmove(rec + (size_t)i * size, rec + (size_t)j * size, size);
        else
            for (at = 0; at < size; at++) {
                uint8_t *a = rec + (size_t)i * size + at, *b = rec + (size_t)j * size + at, t = *a;
                *a = *b;
                *b = t;
            }
        return;
    default: break;
    }
    if (count > 0) change_field(x, id, rnd((uint32_t)count));
}

/* Changes a file of n bytes in place; there is room for max. Returns its new
 * size. */
static size_t mutate(uint8_t *data, size_t n, size_t max)
{
    static parts x; /* large, and kept, as is `made`: this program has one thread */
    static uint8_t *made;
    static size_t made_max;
    size_t out;
    uint8_t head[MX_HEADER_SIZE], tail[MX_TRAILER_SIZE];
    uint32_t i, k;
    if (n < MX_HEADER_SIZE + MX_TRAILER_SIZE || rnd(32) == 0) return any_bytes(data, n, max);
    if (rnd(8) == 0) { /* damage to the stored bytes, zstd frames included, with new CRCs */
        size_t was = n - MX_TRAILER_SIZE;
        out_buf o;
        for (k = 1 + rnd(3); k > 0; k--) data[MX_HEADER_SIZE + rnd((uint32_t)(was - MX_HEADER_SIZE))] = (uint8_t)rnd(256);
        if (!take_apart(&x, data, n)) return n;
        for (i = 0; i < x.n_blocks; i++) {
            uint8_t *d = x.dir.p + x.block_table + (uint64_t)i * x.block_rec;
            mx_wr32(d + 24, mx_crc32(0, data + mx_rd64(d), mx_rd64(d + 8)));
        }
        memcpy(tail, data + was, sizeof tail);
        o.p = data;
        o.n = (size_t)mx_rd64(tail);
        o.max = max;
        o.full = x.dir.codec < 0;
        put_part(&o, x.cctx, &x.dir, tail, 1);
        put_trailer(&o, tail);
        free_parts(&x);
        return o.full ? n : o.n;
    }
    if (!take_apart(&x, data, n)) return any_bytes(data, n, max);
    memcpy(head, data, sizeof head);
    memcpy(tail, data + n - MX_TRAILER_SIZE, sizeof tail);
    for (k = 1 + rnd(3); k > 0; k--) {
        if (rnd(3) != 0 || x.n_blocks == 0) {
            change_directory(&x);
        } else {
            part *b = &x.blocks[rnd(x.n_blocks)];
            size_t m;
            decode_part(&x, b);
            m = b->n;
            b->n = any_bytes(b->p, b->n, rnd(8) == 0 ? b->cap : b->n);
            if (rnd(4) != 0 && b->n < m) { /* mostly the size stays */
                memset(b->p + b->n, 0, m - b->n);
                b->n = m;
            }
        }
    }
    if (rnd(64) == 0 && x.n_blocks > 0) { /* another codec */
        part *b = &x.blocks[i = rnd(x.n_blocks)];
        decode_part(&x, b);
        if (b->codec >= 0 && x.block_table + (uint64_t)(i + 1) * x.block_rec <= x.dir.n) {
            b->codec = !b->codec;
            x.dir.p[x.block_table + (uint64_t)i * x.block_rec + 28] = (uint8_t)b->codec;
        }
    }
    if (made_max < max) {
        free(made);
        made = (uint8_t *)malloc(max);
        if (made == NULL) DIE("malloc");
        made_max = max;
    }
    out = put_together(&x, head, tail, made, max);
    if (out > 0) memcpy(data, made, out);
    free_parts(&x);
    return out > 0 ? out : n;
}

/* ---- the two programs ----------------------------------------------------- */

#ifdef MOXI_LIBFUZZER

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    run_one(data, size);
    return 0;
}

size_t LLVMFuzzerCustomMutator(uint8_t *data, size_t size, size_t max, unsigned seed);
size_t LLVMFuzzerCustomMutator(uint8_t *data, size_t size, size_t max, unsigned seed)
{
    rng_state = seed;
    return mutate(data, size, max);
}

#else

#include <signal.h>

#define ROOM ((size_t)1 << 21) /* the largest input */

static uint8_t *now; /* what is being read */
static size_t now_n;

static void save_input(void)
{
    static int saved = 0;
    FILE *fp;
    if (saved++ || now_n == 0) return;
    fp = fopen("fuzz-crash.moxi", "wb");
    if (fp == NULL) return;
    fwrite(now, 1, now_n, fp);
    fclose(fp);
    fputs("the input is in fuzz-crash.moxi\n", stderr);
}

static void on_signal(int sig)
{
    save_input();
    signal(sig, SIG_DFL);
    raise(sig);
}

#if defined(__GNUC__) && !defined(_WIN32) && !defined(__APPLE__)
/* Of ASan and UBSan, which end the program without a signal. */
extern void __sanitizer_set_death_callback(void (*)(void)) __attribute__((weak));
#define HAVE_DEATH_CALLBACK
#endif

int main(int argc, char **argv)
{
    uint8_t **seeds = (uint8_t **)calloc((size_t)argc, sizeof *seeds);
    size_t *sizes = (size_t *)calloc((size_t)argc, sizeof *sizes);
    unsigned long runs = 100000, done = 0, tally[2] = {0, 0}, seconds = 0;
    time_t start = time(NULL);
    int i, n = 0;
    rng_state = 1;
    now = (uint8_t *)malloc(ROOM);
    if (seeds == NULL || sizes == NULL || now == NULL) DIE("malloc");
    signal(SIGSEGV, on_signal);
    signal(SIGABRT, on_signal);
#ifdef HAVE_DEATH_CALLBACK
    if (__sanitizer_set_death_callback) __sanitizer_set_death_callback(save_input);
#endif
    for (i = 1; i < argc; i++) {
        FILE *fp;
        if (i + 1 < argc && strcmp(argv[i], "--runs") == 0) runs = strtoul(argv[++i], NULL, 10);
        else if (i + 1 < argc && strcmp(argv[i], "--seconds") == 0) seconds = strtoul(argv[++i], NULL, 10), runs = ULONG_MAX;
        else if (i + 1 < argc && strcmp(argv[i], "--seed") == 0) rng_state = strtoul(argv[++i], NULL, 10);
        else {
            int rc;
            fp = fopen(argv[i], "rb");
            if (fp == NULL || (now_n = fread(now, 1, ROOM, fp)) == ROOM) {
                fprintf(stderr, "%s: cannot read it, or too large\n", argv[i]);
                return 2;
            }
            fclose(fp);
            rc = run_one(now, now_n);
            printf("%s: %s\n", argv[i], moxi_strerror(rc));
            seeds[n] = (uint8_t *)malloc(now_n + 1);
            if (seeds[n] == NULL) DIE("malloc");
            memcpy(seeds[n], now, now_n);
            sizes[n++] = now_n;
        }
    }
    if (n == 0) {
        fprintf(stderr, "usage: fuzz_moxi [--runs N] [--seconds S] [--seed X] FILE...\n");
        return 2;
    }
    for (; done < runs; done++) {
        uint32_t k = rnd((uint32_t)n), times;
        size_t size = sizes[k];
        if (seconds > 0 && done % 256 == 0 && (unsigned long)(time(NULL) - start) >= seconds) break;
        now_n = 0;
        memcpy(now, seeds[k], size);
        for (times = 1 + rnd(3); times > 0; times--) size = mutate(now, size, ROOM);
        now_n = size;
        tally[run_one(now, now_n) == MOXI_OK]++;
    }
    printf("%lu damaged files: %lu refused, %lu still valid\n", done, tally[0], tally[1]);
    for (i = 0; i < n; i++) free(seeds[i]);
    free(seeds);
    free(sizes);
    free(now);
    return 0;
}
#endif
