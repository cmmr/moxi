/*
 * moxi.h - reference reader and writer for the moxi file format.
 *
 * Format version 0.2 (draft). See spec/moxi-format.md.
 *
 * Plain C99. No global state. Every function returns a status code and never
 * aborts. Text is UTF-8 and is passed as pointer plus length; it is never
 * null-terminated in a file.
 *
 * Works on little-endian and big-endian hosts. Numbers are native-endian on
 * this side of the interface and little-endian in the file, which is the same
 * whichever host writes it.
 *
 * Build: compile moxi.c together with vendor/zstd/zstd.c. Define
 * MOXI_NO_ZSTD to build without compression (files that use zstd blocks then
 * fail with MOXI_E_UNSUPPORTED). Define MOXI_NO_STDIO to leave out the
 * functions that take a file path. Define MOXI_NO_WRITER to build the reader
 * alone, which then needs only the decoding half of zstd.
 *
 * Threads. The library starts none and has no lock, and its caller needs none
 * to read:
 *
 *   - Any number of threads may read from one moxi_file at the same time, with
 *     every function that takes one but moxi_close. An open file never changes.
 *     Decoding runs in parallel, so that several threads that each read some
 *     arrays, or some rows of a matrix, share the work.
 *   - The status that a call returns is its own. The message of moxi_errmsg is not:
 *     it is that of the last call on the file to fail, in whatever thread. So ask
 *     for it when no other thread is reading; or give each thread a moxi_file of
 *     its own, which is cheap to open.
 *   - moxi_close comes after everything else, in one thread.
 *   - A moxi_writer belongs to one thread at a time. Different writers have nothing
 *     in common.
 *   - The allocator and the moxi_source of the caller are called from every thread
 *     that reads, and must allow it. malloc does; a read_at that moves a file
 *     position and then reads does not. (moxi_open_path reads at a given place.)
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef MOXI_H
#define MOXI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MOXI_FORMAT_MAJOR 0
#define MOXI_FORMAT_MINOR 2
#define MOXI_LIBRARY_VERSION "0.3.0"

/* "None" wherever a record refers to another, or a node to its parent, by
 * number. */
#define MOXI_NONE 0xFFFFFFFFu

/* ---- status codes ------------------------------------------------------ */

/* A file is invalid after MOXI_E_FORMAT and MOXI_E_CHECKSUM. It is unsupported,
 * which means that a newer reader may read it, after MOXI_E_VERSION and
 * MOXI_E_UNSUPPORTED (spec 17). The other codes say nothing about the file. */
enum {
    MOXI_OK = 0,
    MOXI_E_IO = 1,          /* the source or sink reported a failure        */
    MOXI_E_NOMEM = 2,       /* an allocation failed                         */
    MOXI_E_FORMAT = 3,      /* the file breaks a rule of the specification  */
    MOXI_E_VERSION = 4,     /* unknown format version                       */
    MOXI_E_UNSUPPORTED = 5, /* an unknown code, flag or critical table, or  */
                            /* zstd in a build without it                   */
    MOXI_E_LIMIT = 6,       /* a decoded size exceeds the caller's limit    */
    MOXI_E_ARG = 7,         /* the caller passed something invalid          */
    MOXI_E_CHECKSUM = 8,    /* a block's CRC-32 does not match              */
    MOXI_E_RANGE = 9,       /* a value does not fit the requested type      */
    MOXI_E_BUSY = 10        /* another writer is at the file; MOXI_LOCK_TRY */
};

/* A fixed description of a status code. Never NULL. */
const char *moxi_strerror(int status);

/* The class of a status code, in one word, for bindings that raise errors by
 * class:
 *   "ok"
 *   "invalid"      the file breaks a rule    (MOXI_E_FORMAT, MOXI_E_CHECKSUM)
 *   "unsupported"  a newer reader may read it (MOXI_E_VERSION, MOXI_E_UNSUPPORTED)
 *   "limit"        MOXI_E_LIMIT
 *   "memory"       MOXI_E_NOMEM
 *   "io"           MOXI_E_IO, MOXI_E_BUSY
 *   "usage"        everything else: the caller asked for what cannot be done, or
 *                  handed over what cannot be stored (MOXI_E_ARG, MOXI_E_RANGE) */
const char *moxi_status_class(int status);

/* ---- codes used in records --------------------------------------------- */

enum { /* physical types, spec 7.2 */
    MOXI_BOOL = 1,
    MOXI_INT8 = 2,
    MOXI_INT16 = 3,
    MOXI_INT32 = 4,
    MOXI_INT64 = 5,
    MOXI_UINT8 = 6,
    MOXI_UINT16 = 7,
    MOXI_UINT32 = 8,
    MOXI_UINT64 = 9,
    MOXI_FLOAT32 = 10,
    MOXI_FLOAT64 = 11,
    MOXI_STRING = 12,
    MOXI_LIST = 13
};

/* The name of a physical type as the specification has it, such as "uint8";
 * "unknown" for any other code. */
const char *moxi_type_name(uint8_t type);

enum { /* logical types, spec 7.4 */
    MOXI_L_NONE = 0,
    MOXI_L_ENUM = 1,
    MOXI_L_DATE = 2,
    MOXI_L_DATETIME = 3,
    MOXI_L_REF = 4
};

#define MOXI_ARRAY_ORDERED 0x0001u /* ARRAY flags bit 0: ordered enum */

enum { MOXI_ROLE_SAMPLE = 1, MOXI_ROLE_FEATURE = 2, MOXI_ROLE_OTHER = 3 };

enum { /* owner codes, spec 9.2 */
    MOXI_OWNER_FILE = 0,
    MOXI_OWNER_AXIS = 1,
    MOXI_OWNER_FIELD = 2,
    MOXI_OWNER_MATRIX = 3,
    MOXI_OWNER_TREE = 4,
    MOXI_OWNER_HIERARCHY = 5,
    MOXI_OWNER_MATRIX_ROWS = 6,
    MOXI_OWNER_MATRIX_COLS = 7,
    MOXI_OWNER_HISTORY = 8
};

enum { MOXI_LAYOUT_DENSE = 1, MOXI_LAYOUT_SPARSE = 2 };

#define MOXI_MATRIX_SYMMETRIC 0x0001u /* MATRIX flags bit 0 */
#define MOXI_TREE_ROOTED 0x00000001u  /* TREE flags bit 0   */
#define MOXI_ATTR_SCALAR 0x01u        /* ATTR flags bit 0   */

enum { MOXI_CODEC_NONE = 0, MOXI_CODEC_ZSTD = 1 };
enum { MOXI_FILTER_NONE = 0, MOXI_FILTER_SHUFFLE = 1, MOXI_FILTER_DELTA_SHUFFLE = 2 };

/* ---- common types ------------------------------------------------------- */

/* A run of UTF-8 bytes. Not null-terminated. */
typedef struct moxi_str {
    const char *ptr;
    uint32_t len;
} moxi_str;

/* Optional allocator. Leave all three members zero to use malloc and free. */
typedef struct moxi_allocator {
    void *(*alloc)(void *ctx, size_t size);
    void (*release)(void *ctx, void *ptr);
    void *ctx;
} moxi_allocator;

/* ---- registered keys (spec 15) ------------------------------------------- */

typedef struct moxi_key {
    const char *key;
    /* What the value must be:
     *   "string", "number", "datetime"
     *   "strings"  a sequence of strings; all others are scalars
     *   "time"     a date or a datetime */
    const char *type;
    const char *meaning;
} moxi_key;

/* Looks up the attribute key that the format registers for a kind of owner,
 * MOXI_OWNER_FILE to MOXI_OWNER_HIERARCHY. Returns NULL when it registers none
 * of this name; such a key needs a namespace (spec 13). */
const moxi_key *moxi_key_info(uint8_t owner_type, const char *key, size_t key_len);
/* The registered keys of a kind of owner, one by one from 0; NULL after the
 * last. */
const moxi_key *moxi_key_at(uint8_t owner_type, uint32_t index);

/* ---- trees --------------------------------------------------------------- */

/* Checks the shape of a tree over an axis of n_tips entries (spec 11.2): every
 * parent is an internal node that comes after its child, only the last node is
 * without one, and every internal node has a child. moxi_validate does this for
 * the trees of a file. MOXI_E_FORMAT when it is not a tree; err, which may be
 * NULL, then receives a message. */
int moxi_check_tree(const uint32_t *parent, uint64_t n_nodes, uint64_t n_tips, char *err, size_t err_size);

/* ---- numbers in the caller's memory --------------------------------------- */

/* For moxi_values.store: integers, in the narrowest type that holds them. */
#define MOXI_INTEGER 64

/* Numbers as the caller has them, and what to store them as. Nothing needs to be
 * converted first: the library chooses the stored type, finds the missing
 * elements, and checks that every value is kept exactly. Set the members that
 * are not used to zero. */
typedef struct moxi_values {
    const void *data; /* aligned for its type; may be NULL when there is nothing */
    /* How they are held: MOXI_INT8 to MOXI_FLOAT64, or MOXI_BOOL for a bitmap.
     * Booleans that take a byte or an int each are held as integers, 0 and 1. */
    uint8_t type;
    /* What to store:
     *   0             the kind that they have (spec 7.5): integers in the
     *                 narrowest integer type that holds them all, floating-point
     *                 numbers and bitmaps as they are
     *   MOXI_INTEGER  the same for integers that are held as floating point
     *   a type        MOXI_BOOL to MOXI_FLOAT64, and no other
     * MOXI_E_RANGE when a value would change. A negative zero is no integer, and
     * numbers are not rounded to float32. */
    uint8_t store;
    /* Missing elements, in either way or both: a bitmap over the elements in the
     * order of data, in which a clear bit is a missing one, */
    const uint8_t *validity;
    /* and an element that stands for a missing one, such as the NA_integer_ of R.
     * When it is a NaN of 8 bytes, so does every NaN with the same lower half,
     * which is how R tells NA_real_ from other NaNs; and when it is one of 4 bytes,
     * every NaN does. */
    const void *missing;
} moxi_values;

/* ======================================================================== */
/*  Reading                                                                  */
/* ======================================================================== */

typedef struct moxi_file moxi_file;

/* Random-access input. read_at fills buf with n bytes from offset and
 * returns 0, or returns non-zero on failure. When several threads read from the
 * file, it is called by all of them at the same time. */
typedef struct moxi_source {
    int (*read_at)(void *ctx, uint64_t offset, void *buf, size_t n);
    void *ctx;
    uint64_t size; /* total length in bytes */
} moxi_source;

typedef struct moxi_open_options {
    moxi_allocator allocator;
    /* Refuse to decode any block larger than this. 0 means 1 GiB. */
    uint64_t max_block_size;
    /* Refuse a file whose blocks decode to more than this together (spec 5.3).
     * 0 means the larger of max_block_size and 1024 times the size of the
     * file. */
    uint64_t max_total_size;
    /* Optional buffer that receives a message when moxi_open fails. */
    char *errbuf;
    size_t errbuf_size;
} moxi_open_options;

/* Opens a file, reads and decodes the directory, and checks every rule that
 * can be checked without decoding array data. options may be NULL. */
int moxi_open(const moxi_source *source, const moxi_open_options *options, moxi_file **out);
int moxi_open_memory(const void *data, size_t size, const moxi_open_options *options, moxi_file **out);
#ifndef MOXI_NO_STDIO
/* path is UTF-8 on Windows, and the bytes of the file name elsewhere. After
 * MOXI_E_IO, errno tells what the system refused. */
int moxi_open_path(const char *path, const moxi_open_options *options, moxi_file **out);
#endif
void moxi_close(moxi_file *file);

/* The message that goes with the last failure on this file, in any thread (see
 * "Threads" at the top). Never NULL. */
const char *moxi_errmsg(const moxi_file *file);

/* Decodes every array and checks the rules that depend on array contents
 * (unique identifiers, index ranges, sparse ordering, tree shape, ...),
 * then verifies the hash of the file. */
int moxi_validate(moxi_file *file);

/* Recomputes the SHA-256 of the file (spec 4.1) and compares it with the
 * one stored in the trailer. MOXI_E_CHECKSUM on a mismatch. */
int moxi_verify_sha256(moxi_file *file);

/* Writes a hash in text form: 64 lower-case hexadecimal digits and a
 * terminating zero. */
void moxi_sha256_text(const uint8_t sha256[32], char out[65]);

typedef struct moxi_info {
    uint8_t major, minor;
    uint64_t file_size;
    uint8_t sha256[32]; /* the hash of the file, as stored; see moxi_sha256_text */
    uint32_t n_blocks, n_arrays, n_axes, n_fields, n_matrices, n_chunks;
    uint32_t n_trees, n_hierarchies, n_levels, n_attrs;
} moxi_info;

typedef struct moxi_block_info {
    uint64_t offset, stored_size, decoded_size;
    uint32_t crc32;
    uint8_t codec, filter, item_size;
} moxi_block_info;

typedef struct moxi_array_info {
    uint8_t type, logical;
    uint16_t flags;
    uint32_t validity_block, data_block, extra_block;
    uint32_t child_array, logical_param;
    uint64_t length, null_count;
} moxi_array_info;

typedef struct moxi_axis {
    moxi_str name;
    uint8_t role;
    uint32_t ids_array;
    uint64_t length;
} moxi_axis;

typedef struct moxi_field {
    moxi_str name;
    uint8_t owner_type;
    uint32_t owner;
    uint32_t array;
    uint32_t reason_array;
} moxi_field;

typedef struct moxi_matrix {
    moxi_str name;
    uint32_t row_axis, col_axis;
    uint32_t row_map, col_map;
    uint64_t n_rows, n_cols, n_stored;
    uint32_t first_chunk, n_chunks;
    uint8_t elem_type, layout;
    uint16_t flags;
} moxi_matrix;

typedef struct moxi_chunk {
    uint64_t row_start, row_count;
    uint32_t values_array, indices_array, offsets_array;
} moxi_chunk;

typedef struct moxi_tree {
    moxi_str name;
    uint32_t axis;
    uint32_t flags;
    uint64_t n_nodes;
    uint32_t parent_array, length_array, label_array, support_array;
} moxi_tree;

typedef struct moxi_hierarchy {
    moxi_str name;
    uint32_t axis;
    uint32_t first_level, n_levels;
} moxi_hierarchy;

typedef struct moxi_level {
    uint32_t field, confidence_field;
} moxi_level;

typedef struct moxi_attr {
    moxi_str key;
    uint8_t owner_type, flags;
    uint32_t owner;
    uint32_t array;
} moxi_attr;

/* Record access. Each returns MOXI_E_ARG when the number is out of range.
 * Strings point into memory owned by the file and live until moxi_close. */
int moxi_get_info(const moxi_file *file, moxi_info *out);
int moxi_get_block(const moxi_file *file, uint32_t number, moxi_block_info *out);
int moxi_get_array(const moxi_file *file, uint32_t number, moxi_array_info *out);
int moxi_get_axis(const moxi_file *file, uint32_t number, moxi_axis *out);
int moxi_get_field(const moxi_file *file, uint32_t number, moxi_field *out);
int moxi_get_matrix(const moxi_file *file, uint32_t number, moxi_matrix *out);
int moxi_get_chunk(const moxi_file *file, uint32_t number, moxi_chunk *out);
int moxi_get_tree(const moxi_file *file, uint32_t number, moxi_tree *out);
int moxi_get_hierarchy(const moxi_file *file, uint32_t number, moxi_hierarchy *out);
int moxi_get_level(const moxi_file *file, uint32_t number, moxi_level *out);
int moxi_get_attr(const moxi_file *file, uint32_t number, moxi_attr *out);

/* Lookups. Each returns the record number, or MOXI_NONE when absent. */
uint32_t moxi_find_axis(const moxi_file *file, const char *name, size_t name_len);
uint32_t moxi_find_matrix(const moxi_file *file, const char *name, size_t name_len);
uint32_t moxi_find_field(const moxi_file *file, uint8_t owner_type, uint32_t owner,
                         const char *name, size_t name_len);
uint32_t moxi_find_attr(const moxi_file *file, uint8_t owner_type, uint32_t owner,
                        const char *key, size_t key_len);
/* The matrix to use when a caller needs one and names none (spec 15.1): the
 * one the file attribute `default` names; without that attribute, the only
 * matrix when there is exactly one. Otherwise MOXI_E_ARG. */
int moxi_default_matrix(moxi_file *file, uint32_t *matrix_no);
/* The run of FIELD records that belong to one owner: first number and count. */
void moxi_fields_of(const moxi_file *file, uint8_t owner_type, uint32_t owner,
                    uint32_t *first, uint32_t *count);
/* The run of ATTR records that belong to one owner. */
void moxi_attrs_of(const moxi_file *file, uint8_t owner_type, uint32_t owner,
                   uint32_t *first, uint32_t *count);

/* ---- decoded arrays ------------------------------------------------------ */

/* One array, decoded into memory in the Arrow layout for its type. Buffers
 * are aligned for their element type and owned by the structure.
 *
 *   bool     data = bitmap of `length` bits
 *   numbers  data = `length` native-endian values
 *   string   data = `length + 1` uint64 offsets, extra = text bytes
 *   list     data = `length + 1` uint64 offsets, elements in child_array
 *
 * validity is NULL when nothing is missing; otherwise bit i is set when
 * element i is present. */
typedef struct moxi_array {
    uint8_t type, logical;
    uint16_t flags;
    uint32_t child_array, logical_param;
    uint64_t length, null_count;
    const uint8_t *validity;
    const void *data;
    uint64_t data_size;
    const uint8_t *extra;
    uint64_t extra_size;
    void *owner_; /* private */
} moxi_array;

/* Decodes one array and checks the rules for its type. The child of a list
 * or enum is not decoded; read it separately through child_array. */
int moxi_read_array(moxi_file *file, uint32_t number, moxi_array *out);
void moxi_free_array(moxi_file *file, moxi_array *array);

/* Element tests and access for decoded arrays. No bounds checking. */
#define MOXI_BIT(bitmap, i) (((bitmap)[(i) >> 3] >> ((i) & 7)) & 1u)
#define MOXI_IS_VALID(a, i) ((a)->validity == NULL || MOXI_BIT((a)->validity, (i)))

/* Element i of a string array. A missing element gives ptr NULL, len 0.
 * Elements longer than 4 GiB are reported as MOXI_E_RANGE. */
int moxi_array_string(const moxi_array *array, uint64_t i, moxi_str *out);

/* Copies a bool or numeric array into out[0 .. length-1] as elements of `type`,
 * MOXI_INT8 to MOXI_FLOAT64; a bool becomes 0 or 1. Missing elements become
 * *missing, or zero when that is NULL.
 *
 * MOXI_E_RANGE when an integer type cannot hold an element exactly, or when a
 * present element is the same as *missing: a program that has no room for such
 * a number, as R's integer has none for -2^31, asks again for another type. When
 * *missing is a NaN there is no clash; every NaN that is a value then becomes a
 * plain one. Into a floating-point type, numbers are rounded. */
int moxi_array_copy(const moxi_array *array, uint8_t type, void *out, const void *missing);

/* ---- matrices ------------------------------------------------------------- */

/* Both functions below read rows first_row up to first_row + n_rows - 1 of
 * matrix `number`, whatever its stored layout. n_rows can be MOXI_ALL, for all
 * from first_row on. Only the chunks that hold the rows are decoded, each once;
 * for a symmetric matrix also those after them, where the other halves of the
 * rows are. Symmetric matrices are expanded to both triangles.
 *
 * `type`, `missing` and MOXI_E_RANGE are as for moxi_array_copy. 0 for type means
 * the one of the matrix, with MOXI_UINT8 for bool; the function sets it. */
#define MOXI_ALL UINT64_MAX

typedef struct moxi_dense {
    /* set by the caller */
    uint8_t type;
    int by_column;       /* 0: cell (r, c) is element r * n_cols + c, with r counted
                          * from first_row; otherwise it is c * n_rows + r */
    const void *missing;
    void *data;          /* room for n_rows * n_cols elements */
    uint8_t *validity;   /* NULL, or room for a bitmap over them, which is filled */
    /* set by the function */
    uint64_t n_missing;
} moxi_dense;

int moxi_read_matrix_dense(moxi_file *file, uint32_t number, uint64_t first_row, uint64_t n_rows,
                           moxi_dense *out);

/* A matrix in compressed rows, or with by_column in compressed columns. Row r
 * (column c) owns entries offsets[r] .. offsets[r+1]-1; indices are the numbers
 * of their columns (rows) and increase within it. Rows are counted from
 * first_row. A zero cell is never listed, whatever its sign. */
typedef struct moxi_sparse {
    /* set by the caller */
    uint8_t type;
    int by_column;
    const void *missing;
    /* set by the function; moxi_free_sparse frees the memory */
    uint64_t n_rows, n_cols, n_entries, n_missing;
    uint64_t *offsets; /* n_rows + 1 (n_cols + 1) */
    uint32_t *indices; /* n_entries */
    void *values;      /* n_entries elements of `type` */
    uint8_t *validity; /* bitmap of n_entries bits, or NULL when nothing is missing */
} moxi_sparse;

int moxi_read_matrix_sparse(moxi_file *file, uint32_t number, uint64_t first_row, uint64_t n_rows,
                            moxi_sparse *out);
void moxi_free_sparse(moxi_file *file, moxi_sparse *matrix);

#ifndef MOXI_NO_WRITER

/* ======================================================================== */
/*  Writing                                                                  */
/* ======================================================================== */

typedef struct moxi_writer moxi_writer;

/* Sequential output. write appends n bytes and returns 0, or non-zero on
 * failure. */
typedef struct moxi_sink {
    int (*write)(void *ctx, const void *buf, size_t n);
    void *ctx;
} moxi_sink;

/* What moxi_writer_open_path does when another writer is at the same path. */
enum {
    MOXI_LOCK_WAIT = 0, /* waits until it is done                                    */
    MOXI_LOCK_TRY = 1,  /* fails at once, with MOXI_E_BUSY                           */
    MOXI_LOCK_NONE = 2  /* goes ahead; the file is that of the writer to finish last */
};

typedef struct moxi_writer_options {
    moxi_allocator allocator;
    /* MOXI_CODEC_ZSTD (default when built with zstd) or MOXI_CODEC_NONE.
     * Use -1 for the default. */
    int codec;
    /* zstd level. 0 means the default, 9. */
    int level;
    /* Close a matrix chunk before this many stored entries. 0 means 2^22. */
    uint64_t chunk_entries;
    /* Non-zero lets keys without a namespace through even when the format
     * does not register them. Only for programs that copy a file (spec 13). */
    int allow_unregistered_keys;
    /* For moxi_writer_open_path: non-zero makes moxi_writer_finish read the
     * new file back and run moxi_validate on it before it gets its name. The
     * writer itself does not check rules that need decoded arrays, such as
     * unique identifiers or the shape of a tree. */
    int validate;
    /* Optional buffer that receives a message when opening fails. */
    char *errbuf;
    size_t errbuf_size;
    /* For moxi_writer_open_path: MOXI_LOCK_WAIT, MOXI_LOCK_TRY or MOXI_LOCK_NONE. */
    int lock;
} moxi_writer_options;

/* Sets every member of options to its default. */
void moxi_writer_options_init(moxi_writer_options *options);

/* Starts a file. Array data is written as it is added; the directory is
 * written by moxi_writer_finish. options may be NULL. */
int moxi_writer_open(const moxi_sink *sink, const moxi_writer_options *options, moxi_writer **out);
#ifndef MOXI_NO_STDIO
/* path as for moxi_open_path. The file is written under a temporary name in
 * the same folder and gets its own name, replacing a file that has it, when
 * moxi_writer_finish succeeds. When that fails, or the writer is closed
 * without it, the temporary file (.moxi-*.tmp) is removed and nothing else has
 * changed; only a program that is killed leaves it behind. A path that is not
 * a regular file, such as a pipe, is written directly, is not read back, and is not
 * locked.
 *
 * Several programs may use one path at the same time:
 *   - Readers need no lock and never wait. A path leads to a complete file at any
 *     time, and a program that has opened one goes on reading that one after it is
 *     replaced. (On Windows this takes Windows 10 or later and a local NTFS volume.
 *     Elsewhere an open file cannot be replaced there: moxi_writer_finish tries for a
 *     second and then fails with MOXI_E_IO, and the older file stays.)
 *   - Writers take turns, in no promised order. A writer has the path from
 *     moxi_writer_open_path until it has finished or is closed, which it marks with a
 *     lock on a file beside it, PATH.lock. The system drops the lock of a program that
 *     is killed; the empty file may stay, and is no obstacle.
 *   - To change a file without losing the changes of others, open the writer first,
 *     and read the older file only then.
 *   - A thread that opens a second writer on a path before it has closed the first
 *     waits for itself, for ever.
 * The lock is only between programs that ask for it, that is, writers of this library.
 * Where a file system has none, writers go ahead without it. On network file systems a
 * lock may hold on one machine alone. In both cases several writers can be at a path
 * together. The file is then that of the last to finish, and complete, but what the
 * others wrote is gone. */
int moxi_writer_open_path(const char *path, const moxi_writer_options *options, moxi_writer **out);
#endif
/* Checks the whole directory, then writes it and the trailer. After a
 * failure anywhere, the output of a sink is not a valid file. */
int moxi_writer_finish(moxi_writer *writer);
/* Frees the writer, always. An unfinished file that was opened by path is removed.
 * Returns MOXI_OK after moxi_writer_finish has succeeded, and also when the
 * caller gave up on a file with which nothing was wrong. Otherwise it returns the
 * status of the failure that kept the file from being finished, or MOXI_E_IO when
 * the temporary file cannot be removed. */
int moxi_writer_close(moxi_writer *writer);
const char *moxi_writer_errmsg(const moxi_writer *writer);

/* ---- arrays -------------------------------------------------------------- */

/* Every function that adds an array returns its number, which an object is then
 * given: an axis its identifiers, a field its values, and so on.
 *
 * An array has ONE place in the file, so use each number once. Data that two
 * objects have in common, such as the levels of two enums or the map of two
 * matrices, are added twice. The one exception is the map of a symmetric matrix,
 * which serves both sides; see moxi_matrix_spec. moxi_writer_finish refuses a
 * file in which a number occurs twice. A call that fails has used none of the
 * numbers it was given, so they can go into another try, for example with
 * another `store` after MOXI_E_RANGE. */

/* Describes an array to add, in the same layout moxi_read_array returns.
 * validity may be NULL. Data under a missing element is written as zero
 * whatever the caller supplied; a missing string or list must be empty. */
typedef struct moxi_array_spec {
    uint8_t type, logical;
    uint16_t flags;
    uint32_t child_array;   /* MOXI_NONE unless list or enum */
    uint32_t logical_param; /* axis number for MOXI_L_REF    */
    uint64_t length;
    const uint8_t *validity;
    const void *data;
    const uint8_t *extra;   /* text bytes for strings        */
} moxi_array_spec;

/* Adds an array exactly as described and returns its number. */
int moxi_add_array(moxi_writer *writer, const moxi_array_spec *spec, uint32_t *array_no);

/* Adds a string array. lens may be NULL when every string is
 * null-terminated. A NULL pointer in strs is a missing element. */
int moxi_add_strings(moxi_writer *writer, const char *const *strs, const uint64_t *lens,
                     uint64_t n, uint32_t *array_no);

/* Adds numbers from the caller's memory. `logical` says what they mean:
 *   MOXI_L_NONE      numbers or booleans
 *   MOXI_L_DATE      days since 1970-01-01
 *   MOXI_L_DATETIME  microseconds since 1970-01-01T00:00:00Z
 *   MOXI_L_REF       entry numbers of the axis `ref_axis`, from 0. For the others
 *                    ref_axis is not used
 * With store 0, the last three get the type that the format has for them. */
int moxi_add_values(moxi_writer *writer, const moxi_values *values, uint64_t n, uint8_t logical,
                    uint32_t ref_axis, uint32_t *array_no);

/* Adds an enum array: codes into levels_array (a string array added before).
 * With store 0, their type is chosen from the number of levels. */
int moxi_add_enum(moxi_writer *writer, const moxi_values *codes, uint64_t n, uint32_t levels_array,
                  int ordered, uint32_t *array_no);

/* The type in which moxi_add_values would store numbers, or MOXI_E_RANGE when
 * `store` cannot hold them all. Needs no writer. */
int moxi_stored_type(const moxi_values *values, uint64_t n, uint8_t *type);

/* ---- objects ------------------------------------------------------------- */

/* The first axis added must have role MOXI_ROLE_SAMPLE. */
int moxi_add_axis(moxi_writer *writer, const char *name, size_t name_len, uint8_t role,
                  uint32_t ids_array, uint32_t *axis_no);

/* Fields may be added in any order; moxi_writer_finish sorts them by owner
 * and keeps the order of addition within one owner. The number returned
 * here is a handle that stays valid for moxi_add_attr and
 * moxi_add_hierarchy; it is replaced by the final record number on finish. */
int moxi_add_field(moxi_writer *writer, uint8_t owner_type, uint32_t owner,
                   const char *name, size_t name_len, uint32_t array,
                   uint32_t reason_array, uint32_t *field_no);

int moxi_add_attr(moxi_writer *writer, uint8_t owner_type, uint32_t owner,
                  const char *key, size_t key_len, uint32_t array, int scalar);

/* Every file has `file_written` and `file_writer` attributes (spec 15.1).
 * moxi_writer_finish fills in whatever the caller did not set: the current
 * time and "moxi-c <version>". Set file_written to get the same bytes, and
 * so the same hash, on every run.
 *
 *   file_written  microseconds since 1970-01-01T00:00:00Z
 *   file_writer   the program writing the file, with its version, for
 *                 example "mieco 1.2.0 (moxi-c 0.3.0)" */
int moxi_set_file_written(moxi_writer *writer, int64_t microseconds);
int moxi_set_file_writer(moxi_writer *writer, const char *program);

/* The SHA-256 of the file (spec 4.1), available once moxi_writer_finish has
 * succeeded. The writer computes it; a caller cannot set it. */
int moxi_writer_sha256(const moxi_writer *writer, uint8_t sha256[32]);

/* Records the open files this one is made from: lists their hashes in
 * `derived_from`. */
int moxi_derive_from(moxi_writer *writer, moxi_file *const *parents, uint32_t n_parents);

typedef struct moxi_tree_spec {
    const char *name;
    size_t name_len;
    uint32_t axis;
    int rooted;
    uint64_t n_nodes;
    uint32_t parent_array, length_array, label_array, support_array;
} moxi_tree_spec;
int moxi_add_tree(moxi_writer *writer, const moxi_tree_spec *spec, uint32_t *tree_no);

/* fields lists the levels from broadest to narrowest. confidence_fields may
 * be NULL, or hold MOXI_NONE for levels without one. */
int moxi_add_hierarchy(moxi_writer *writer, const char *name, size_t name_len, uint32_t axis,
                       const uint32_t *fields, const uint32_t *confidence_fields,
                       uint32_t n_levels, uint32_t *hierarchy_no);

/* ---- matrices ------------------------------------------------------------ */

typedef struct moxi_matrix_spec {
    const char *name;
    size_t name_len;
    uint32_t row_axis, col_axis;
    uint32_t row_map, col_map; /* array numbers or MOXI_NONE. For a symmetric matrix,
                                * row_map is the map of both sides, and col_map is the
                                * same number or MOXI_NONE */
    uint64_t n_rows, n_cols;
    int symmetric;
} moxi_matrix_spec;

/* Low level: declare a matrix, then add its chunks in row order. The arrays
 * must already follow spec 10.3 for the layout. */
int moxi_begin_matrix(moxi_writer *writer, const moxi_matrix_spec *spec, uint8_t elem_type,
                      uint8_t layout, uint32_t *matrix_no);
int moxi_add_chunk(moxi_writer *writer, uint32_t matrix_no, uint64_t row_count,
                   uint32_t values_array, uint32_t indices_array, uint32_t offsets_array);

/* High level: hand over the cells as they are in memory, and the library chooses
 * the type (as for all moxi_values), the layout (spec 10.2) and the chunks (10.3),
 * and puts everything into the order of the file. Cells are not copied but for
 * one chunk at a time; compressed input needs up to 16 bytes per entry besides. */
typedef struct moxi_cells {
    moxi_values values;
    /* Non-zero: the cells are column by column, as in R and Fortran, and compressed
     * input is compressed columns. */
    int by_column;
    /* Both NULL: `values` holds n_rows * n_cols cells. Otherwise it holds the
     * n_entries cells of compressed rows (columns); offsets has one element more
     * than there are rows (columns), and indices, the numbers of the columns
     * (rows), increase within each of them. Zeros may be listed. */
    const void *offsets, *indices;
    uint8_t offsets_type, indices_type; /* any integer type, such as MOXI_INT32 */
    uint64_t n_entries;

    /* How to store them. Zero leaves the choice to the library. */
    uint8_t layout;             /* MOXI_LAYOUT_DENSE or MOXI_LAYOUT_SPARSE */
    int keep_true;              /* list the values of a sparse bool matrix also when all
                                 * are true, which says nothing */
    const uint64_t *chunk_rows; /* the number of rows of each of n_chunks chunks */
    uint32_t n_chunks;
} moxi_cells;

/* With spec->symmetric, the cells are still those of the full matrix; only the
 * lower triangle is read, and the upper one is not checked. */
int moxi_write_matrix(moxi_writer *writer, const moxi_matrix_spec *spec, const moxi_cells *cells,
                      uint32_t *matrix_no);

#endif /* MOXI_NO_WRITER */

#ifdef __cplusplus
}
#endif

#endif /* MOXI_H */
