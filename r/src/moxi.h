/*
 * moxi.h - reference reader and writer for the moxi file format.
 *
 * Format version 0.3 (draft). Sections in comments are those of the specification:
 * F of spec/file-format.md, D of spec/development.md and U of
 * spec/standard-usage.md.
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
 *     every function that takes one. An open file never changes.
 *     Decoding runs in parallel, so that several threads that each read some
 *     arrays, or some rows of a matrix, share the work.
 *   - The status that a call returns is its own. The message of moxi_errmsg is not:
 *     it is that of the last call on the file to fail, in whatever thread. So ask
 *     for it when no other thread is reading; or give each thread a moxi_file of
 *     its own, which is cheap to open.
 *   - A moxi_file can be let go with moxi_close, and kept with moxi_retain, in any
 *     thread. The memory that a caller has lent (`release`) is given back in the thread
 *     that lets go last.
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
#define MOXI_FORMAT_MINOR 3
#define MOXI_LIBRARY_VERSION "0.10.0"

/* "None" wherever a record refers to another, or a node to its parent, by
 * number. */
#define MOXI_NONE 0xFFFFFFFFu

/* ---- status codes ------------------------------------------------------ */

/* A file is invalid after MOXI_E_FORMAT and MOXI_E_CHECKSUM. It is unsupported,
 * which means that a newer reader may read it, after MOXI_E_VERSION and
 * MOXI_E_UNSUPPORTED (spec D1). The other codes say nothing about the file. */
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

enum { /* physical types, spec F7.2 */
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

enum { /* logical types, spec F7.4 */
    MOXI_L_NONE = 0,
    MOXI_L_ENUM = 1,
    MOXI_L_DATE = 2,
    MOXI_L_DATETIME = 3,
    MOXI_L_REF = 4
};

#define MOXI_ARRAY_ORDERED 0x0001u /* ARRAY flags bit 0: ordered enum */

enum { /* owner codes, spec F9.2 */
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

/* What to ask a writer for. In a file, and in moxi_matrix, it is a flag. */
enum { MOXI_LAYOUT_DENSE = 1, MOXI_LAYOUT_SPARSE = 2 };
enum { MOXI_IMPLICIT_ZERO = 1, MOXI_IMPLICIT_MISSING = 2 }; /* what a sparse matrix leaves out */

#define MOXI_AXIS_FEATURE 0x01u            /* AXIS flags bit 0                        */
#define MOXI_MATRIX_SPARSE 0x01u           /* MATRIX flags bit 0; clear: dense        */
#define MOXI_MATRIX_IMPLICIT_MISSING 0x02u /* bit 1: a cell that a sparse matrix does not
                                            * store is missing; clear: it is zero     */
#define MOXI_MATRIX_SYMMETRIC 0x04u        /* bit 2                                   */
#define MOXI_TREE_ROOTED 0x00000001u       /* TREE flags bit 0                        */
#define MOXI_ATTR_SCALAR 0x01u             /* ATTR flags bit 0                        */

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

/* Sequential output. write appends n bytes and returns 0, or non-zero on
 * failure. */
typedef struct moxi_sink {
    int (*write)(void *ctx, const void *buf, size_t n);
    void *ctx;
} moxi_sink;

/* ---- registered names (spec U2, U3.6, D13.1, D14) ------------------------ */

typedef struct moxi_key {
    const char *key;
    /* What the value must be:
     *   "string", "number", "datetime"
     *   "strings"  a sequence of strings; all others are scalars
     *   "time"     a date or a datetime
     * For a column of the history, this is the value of each step, and "strings" is a
     * list of strings. */
    const char *type;
    const char *meaning;
} moxi_key;

/* Looks up the attribute key that the format registers for a kind of owner,
 * MOXI_OWNER_FILE to MOXI_OWNER_HIERARCHY. A file in which it has another type is
 * invalid, and is neither opened nor written (spec D13.1). Returns NULL when the
 * format registers none of this name for that kind of owner: the key is then the
 * user's own, and its value can be anything. */
const moxi_key *moxi_key_info(uint8_t owner_type, const char *key, size_t key_len);
/* The registered keys of a kind of owner, one by one from 0; NULL after the
 * last.
 *
 * With MOXI_OWNER_HISTORY, which has no attributes, both functions are about the
 * columns of the history: the same rule holds for the type of a field of the history
 * with a registered name (spec D14). */
const moxi_key *moxi_key_at(uint8_t owner_type, uint32_t index);

/* ---- trees --------------------------------------------------------------- */

/* Checks the shape of a tree over an axis of n_tips entries (spec D11.2): every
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
     *   0             the kind that they have (spec D16.3): integers in the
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
    /* Non-NULL hands over the memory of data and validity, so that a dataset in
     * memory need not copy it. The library calls it once, with release_ctx, when it has
     * no more use for that memory: before the function returns when it has made a copy
     * or written a file, and otherwise when the last dataset with these numbers is
     * closed, in the thread that does so. Until then the memory must not change. When
     * the function fails it is never called, and the memory is still the caller's. */
    void (*release)(void *ctx);
    void *release_ctx;
} moxi_values;

/* ======================================================================== */
/*  Reading                                                                  */
/* ======================================================================== */

/* An open file; or a dataset in memory, see "Datasets in memory" below. Every function
 * of this section takes either. */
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
    /* Refuse a file whose blocks decode to more than this together (spec D17.2).
     * 0 means the larger of max_block_size and 1024 times the size of the
     * file. */
    uint64_t max_total_size;
    /* Optional buffer that receives a message when moxi_open fails. */
    char *errbuf;
    size_t errbuf_size;
    /* Optional. Called with release_ctx when nothing reads from the file any more: the
     * memory of moxi_open_memory, or what a moxi_source reads from, can go. That may be
     * later than moxi_close, since datasets hold on to the files they come from. Not
     * called when opening fails. */
    void (*release)(void *ctx);
    void *release_ctx;
} moxi_open_options;

/* Opens a file, reads and decodes the directory, and checks every rule that
 * can be checked without decoding array data. options may be NULL. */
int moxi_open(const moxi_source *source, const moxi_open_options *options, moxi_file **out);
/* The memory is not copied, and must stay as it is until options->release is called or,
 * without that, the file and all datasets that come from it are closed. Arrays that were
 * written without a codec are read where they are, when data is at a multiple of 8 and the
 * host is little-endian: moxi_read_array checks them and gives pointers into data. So a
 * file that is mapped into memory (mmap, MapViewOfFile) is read without a copy, and parts
 * that nobody asks for are never read. See moxi_writer_set_codec. */
int moxi_open_memory(const void *data, size_t size, const moxi_open_options *options, moxi_file **out);
#ifndef MOXI_NO_STDIO
/* path is UTF-8 on Windows, and the bytes of the file name elsewhere. After
 * MOXI_E_IO, errno tells what the system refused. */
int moxi_open_path(const char *path, const moxi_open_options *options, moxi_file **out);
#endif
/* Lets go of a file. It is closed when everyone has: the caller who opened it, those
 * who asked for it with moxi_retain, and the datasets that have arrays in it. */
void moxi_close(moxi_file *file);
/* Makes one more owner of a file, who calls moxi_close as well. Returns file. */
moxi_file *moxi_retain(moxi_file *file);

/* The message that goes with the last failure on this file, in any thread (see
 * "Threads" at the top). Never NULL. */
const char *moxi_errmsg(const moxi_file *file);

/* Decodes every array and checks the rules that depend on array contents
 * (unique identifiers, index ranges, sparse ordering, tree shape, ...),
 * then verifies the hash of the file. */
int moxi_validate(moxi_file *file);

/* Recomputes the SHA-256 of the file (spec F4.1) and compares it with the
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

/* The name of the sample axis, which is axis 0 of every file (spec D8.1). */
#define MOXI_SAMPLES "samples"
/* Whether a name that somebody gives means the sample axis: `sample` or `samples`, in any letter
 * case. In a file, only axis 0 has such a name, and it is always MOXI_SAMPLES. This is for
 * programs that take names from their users; moxi_find_axis compares names as they are. */
int moxi_means_samples(const char *name, size_t name_len);

/* The names of axes, matrices, trees and hierarchies are one set (spec D2.1): no two of them are the
 * same in a file, and the case of the letters A to Z does not tell two names apart. None but axis 0 has
 * a name that means the samples, and none has the name of a matrix followed by `_attached_rows` or
 * `_attached_cols`, which are for the fields of one side of that matrix. The names of the fields of one
 * owner differ in the same way. moxi_writer_finish refuses anything else. A file has each name as it
 * was given, and the functions that look for one compare it as it is. This one says whether two names
 * are the same but for letter case. */
int moxi_same_name(const char *a, size_t a_len, const char *b, size_t b_len);

/* Axis 0 is the sample axis. */
typedef struct moxi_axis {
    moxi_str name;
    uint8_t is_feature; /* 1: its entries are what is measured in samples, such as taxa,
                         * genes or metabolites; 0 for the samples and everything else */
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
    uint8_t elem_type;
    uint8_t flags; /* MOXI_MATRIX_SPARSE, _IMPLICIT_MISSING, _SYMMETRIC */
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
/* The matrix to use when a caller needs one and names none (spec D17.4): the
 * one the file attribute `default` names; without that attribute, the first
 * matrix. MOXI_E_ARG when the file has no matrix. */
int moxi_default_matrix(moxi_file *file, uint32_t *matrix_no);
/* The run of FIELD records that belong to one owner: first number and count. */
void moxi_fields_of(const moxi_file *file, uint8_t owner_type, uint32_t owner,
                    uint32_t *first, uint32_t *count);
/* The run of ATTR records that belong to one owner. */
void moxi_attrs_of(const moxi_file *file, uint8_t owner_type, uint32_t owner,
                   uint32_t *first, uint32_t *count);

/* ---- decoded arrays ------------------------------------------------------ */

/* One array, decoded into memory in the Arrow layout for its type. Buffers are
 * aligned for their element type. They are read only, and stay until moxi_free_array,
 * which comes before moxi_close.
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
    void *owner_; /* private: what holds the buffers, when the structure does not; and */
    int borrowed_; /* which of them lie in the memory of the caller of moxi_open_memory */
} moxi_array;

/* Decodes one array and checks the rules for its type. The child of a list
 * or enum is not decoded; read it separately through child_array.
 *
 * An array that is in memory already is not copied: the buffers are those of the
 * dataset, and the call takes no time. An array in a file is decoded anew by every
 * call. Nothing is kept behind the caller's back; see moxi_change.load. */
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

/* A matrix that is too large for memory can be read chunk by chunk. That decodes each
 * chunk once and holds one at a time; a chunk that this library has made has up to 2^22
 * stored cells, or one row. Several threads can take turns at the chunks.
 *
 *   for (k = 0; k < m.n_chunks; k++) {
 *       moxi_get_chunk(file, m.first_chunk + k, &c);
 *       moxi_read_matrix_dense(file, number, c.row_start, c.row_count, &rows);
 *       ...
 *   }
 *
 * (Not a symmetric matrix, whose rows go on in all later chunks.)
 *
 * Both functions below read rows first_row up to first_row + n_rows - 1 of
 * matrix `number`, whatever its stored layout. n_rows can be MOXI_ALL, for all
 * from first_row on. Only the chunks that hold the rows are decoded, each once;
 * for a symmetric matrix also those after them, where the other halves of the
 * rows are. Symmetric matrices are expanded to both triangles.
 *
 * The value of a missing cell is zero, or *missing when that is given. Which cells are
 * missing is in `validity`, and how many in n_missing. The file has a bitmap only for a
 * dense matrix; for a sparse one the function makes it from what is stored: a missing cell
 * is one that is stored as zero, or with MOXI_MATRIX_IMPLICIT_MISSING one that is not
 * stored. (moxi_read_array gives the values of a chunk without any of this.) A caller to
 * whom an unknown cell is not a zero has to look at one of these.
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

/* The cells of a whole matrix as one array, without a copy: cell (r, c) is element
 * r * n_cols + c of out->data. That works when the matrix is dense, not symmetric and of
 * exactly this type, MOXI_INT8 to MOXI_FLOAT64, and its cells follow each other in memory
 * or are one chunk; with several chunks, none may be missing. Otherwise the function returns
 * MOXI_OK with out->data NULL, and moxi_read_matrix_dense makes what is wanted.
 * moxi_free_array comes last, as always. */
int moxi_read_matrix_array(moxi_file *file, uint32_t number, uint8_t type, moxi_array *out);

/* A matrix in compressed rows, or with by_column in compressed columns. Row r
 * (column c) owns entries offsets[r] .. offsets[r+1]-1; indices are the numbers
 * of their columns (rows) and increase within it. Rows are counted from
 * first_row.
 *
 * The value of a cell that is not listed is zero. In most matrices it is a zero, and zero
 * cells are never listed, but for a negative zero. With implicit_missing it is the other way
 * round: every cell that is not listed is missing, and all that are listed, zeros among
 * them, are present. */
typedef struct moxi_sparse {
    /* set by the caller */
    uint8_t type;
    int by_column;
    const void *missing;
    /* set by the function; moxi_free_sparse frees the memory */
    int implicit_missing; /* 1: a cell that is not listed is missing; 0: it is zero */
    uint64_t n_rows, n_cols, n_entries;
    uint64_t n_missing; /* of all cells, listed or not */
    uint64_t *offsets; /* n_rows + 1 (n_cols + 1) */
    uint32_t *indices; /* n_entries */
    void *values;      /* n_entries elements of `type` */
    uint8_t *validity; /* bitmap of n_entries bits, or NULL when nothing is missing. With
                        * implicit_missing, all are set */
} moxi_sparse;

int moxi_read_matrix_sparse(moxi_file *file, uint32_t number, uint64_t first_row, uint64_t n_rows,
                            moxi_sparse *out);
void moxi_free_sparse(moxi_file *file, moxi_sparse *matrix);

/* ---- trees as Newick text --------------------------------------------------- */

/* A tree in memory, as the format has it: the tips come first, then the internal nodes, each after
 * all nodes below it, and the root is last. The functions below fill it, and moxi_free_newick frees
 * it. A caller can also fill one, for moxi_place_tips and moxi_write_newick: set all members to
 * zero first, and leave `memory` NULL. */
typedef struct moxi_newick {
    uint64_t n_tips, n_nodes;
    int rooted;
    uint32_t *parent;     /* of each node: another node. MOXI_NONE for the root, and for entries of
                           * an axis that are not in the tree */
    moxi_str *tip;        /* the names of the tips */
    uint8_t *tip_quoted;  /* of each tip, 1 when its name stood in quotes, so that an underscore in it
                           * is one. NULL: none did */
    double *length;       /* of the branch above each node. NULL: the tree has no lengths */
    uint8_t *has_length;  /* a bitmap of the nodes that have one. NULL: all */
    moxi_str *label;      /* the names of the internal nodes, from the first of them on; ptr is NULL for
                           * one without. NULL: none has a name */
    double *support;      /* of the branch above each internal node. NULL: the tree has none */
    uint8_t *has_support; /* a bitmap of the internal nodes that have one. NULL: all */
    moxi_str odd_number;  /* moxi_read_newick: ptr is NULL, or some numbers at internal nodes are from 0
                           * to 100, and yet all were taken for names, because of this one */
    moxi_allocator allocator;
    void *memory;
} moxi_newick;

/* What the labels of internal nodes are. */
enum {
    MOXI_LABELS_AUTO = 0, /* see below */
    MOXI_LABELS_NAME,     /* names */
    MOXI_LABELS_SUPPORT   /* support values, when they are numbers, whatever their size */
};

typedef struct moxi_newick_options {
    moxi_allocator allocator;
    int node_labels;
    /* Optional buffer that receives a message on failure, such as "line 1: a ',' or ')' is
     * expected here (at character 17)". */
    char *errbuf;
    size_t errbuf_size;
} moxi_newick_options;

/* Reads one tree from Newick text. options may be NULL. MOXI_E_FORMAT when the text is none.
 *
 *   - A name can stand in single quotes, in which '' is one quote. An underscore is an
 *     underscore, and not a blank. [...] is a comment.
 *   - [&R] or [&U] before the tree says whether it is rooted. Without them it is when its root has
 *     at most two children.
 *   - With MOXI_LABELS_AUTO, a number at an internal node is a support value when all such numbers
 *     of the tree are from 0 to 100, and otherwise a name; 'NUMBER:NAME' in quotes is both; of
 *     NUMBER/NUMBER, the last is the support value, and the whole is the name. All else is a name,
 *     and so is a number in quotes.
 *   - Support values are also read from comments, as BEAST, FigTree, MrBayes, NHX and RAxML write
 *     them, and from the second field of LENGTH:SUPPORT:PROBABILITY. One at the root or at a tip is
 *     dropped.
 *
 * c/cli/docs/newick.md has all of it, with examples. */
int moxi_read_newick(const char *text, size_t n, const moxi_newick_options *options, moxi_newick *out);

/* What moxi_place_tips does about tips that are not on the axis, which can be added. */
enum {
    MOXI_TIPS_PRUNE = 1,                 /* leaves them out, and not an error */
    MOXI_TIPS_UNDERSCORES_AS_BLANKS = 2  /* a name without quotes can also be that of an entry which has
                                          * blanks for its underscores */
};

/* What it has found. The names are those in the tree; ptr is NULL for none. */
typedef struct moxi_tips {
    uint64_t n_found, n_unknown;
    moxi_str unknown;       /* the first one that is not on the axis */
    uint64_t n_with_blanks; /* how many would be with MOXI_TIPS_UNDERSCORES_AS_BLANKS */
    moxi_str with_blanks;
    moxi_str twice;         /* a tip that occurs twice, which is always an error */
} moxi_tips;

/* Gives a tree the entries of an axis as its tips, in their order: what the arrays of
 * moxi_tree_spec need. ids are the identifiers. Entries need not be in the tree. Internal nodes
 * that have no tip left below them go, and all others stay, with their lengths, also those with one
 * child. MOXI_E_ARG when a tip is not on the axis, unless it is pruned, when one occurs twice, or when
 * none is on the axis. report and err may be NULL. The names in `out` are those of `tree` and of
 * ids, which have to stay as long. */
int moxi_place_tips(const moxi_newick *tree, const moxi_str *ids, uint64_t n_ids, int how, moxi_newick *out,
                    moxi_tips *report, char *err, size_t err_size);

/* Reads a tree of a file, with the identifiers of its axis as the names of the tips. */
int moxi_read_tree(moxi_file *file, uint32_t number, moxi_newick *out);

/* Writes a tree as Newick text that ends with a semicolon, and that moxi_read_newick reads back:
 * 'SUPPORT:NAME' when a node has both, and [&support=...] for a value that is not from 0 to 100;
 * names in quotes when they have an underscore or a mark, and those that begin like a number; and
 * [&R] or [&U] when the shape of the tree says otherwise. Entries that are not in the tree are left
 * out, and so are lengths and support values that are infinite or NaN. MOXI_E_ARG when no entry is in
 * the tree; MOXI_E_FORMAT when `parent` is not a tree, see moxi_check_tree. What else Newick text
 * cannot hold are lengths or support values that no node has, a support value at the root, an empty
 * name, and a name such as 95:x next to no support value, which is read as both. */
int moxi_write_newick(const moxi_newick *tree, const moxi_sink *sink, char *err, size_t err_size);

void moxi_free_newick(moxi_newick *tree);

#ifndef MOXI_NO_WRITER

/* ======================================================================== */
/*  Writing                                                                  */
/* ======================================================================== */

typedef struct moxi_writer moxi_writer;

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
    /* For moxi_writer_open_path: non-zero makes moxi_writer_finish read the
     * new file back and run moxi_validate on it before it gets its name. The
     * writer itself does not check rules that need decoded arrays, such as
     * unique identifiers or the shape of a tree. (It does check that `default`
     * names a matrix.) */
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

/* MOXI_CODEC_ZSTD or MOXI_CODEC_NONE for the arrays that are added from now on. Arrays
 * without a codec take more room and can be read where they are, from a file in memory;
 * see moxi_open_memory. */
int moxi_writer_set_codec(moxi_writer *writer, int codec);

/* ---- arrays -------------------------------------------------------------- */

/* Every function that adds an array returns its number, which an object is then
 * given: an axis its identifiers, a field its values, and so on.
 *
 * An array has ONE place in the file, so use each number once. Data that two
 * objects have in common, such as the levels of two enums or the map of two
 * matrices, are added twice. The one exception is the map of a symmetric matrix,
 * which serves both sides; see moxi_matrix_spec. moxi_writer_finish refuses a
 * file in which a number occurs twice. (Only files have this rule. In a dataset in
 * memory, objects may share arrays.) A call that fails has used none of the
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
    /* As in moxi_values, for validity, data and extra. */
    void (*release)(void *ctx);
    void *release_ctx;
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

/* The first axis added is the sample axis, with the name MOXI_SAMPLES. All other objects need names
 * of their own; see moxi_same_name. is_feature says whether the entries are features:
 * what is measured in samples, such as taxa, genes or metabolites. It is 0 for the samples. */
int moxi_add_axis(moxi_writer *writer, const char *name, size_t name_len, int is_feature,
                  uint32_t ids_array, uint32_t *axis_no);

/* Fields may be added in any order; moxi_writer_finish sorts them by owner
 * and keeps the order of addition within one owner. The number returned
 * here is a handle that stays valid for moxi_add_attr and
 * moxi_add_hierarchy; it is replaced by the final record number on finish.
 *
 * What lists hashes of files (the attribute `derived_from`, and the column `inputs` of the
 * history) has to be made of them, each as moxi_sha256_text writes it: MOXI_E_ARG for
 * another element, a missing one, or an array that does not exist yet. */
int moxi_add_field(moxi_writer *writer, uint8_t owner_type, uint32_t owner,
                   const char *name, size_t name_len, uint32_t array,
                   uint32_t reason_array, uint32_t *field_no);

int moxi_add_attr(moxi_writer *writer, uint8_t owner_type, uint32_t owner,
                  const char *key, size_t key_len, uint32_t array, int scalar);

/* Every file has `file_written` and `file_writer` attributes (spec D15.1).
 * moxi_writer_finish fills in whatever the caller did not set: the current
 * time and "moxi-c <version>". Set file_written to get the same bytes, and
 * so the same hash, on every run.
 *
 *   file_written  microseconds since 1970-01-01T00:00:00Z
 *   file_writer   the program writing the file, with its version, for
 *                 example "mieco 1.2.0 (moxi-c 0.10.0)" */
int moxi_set_file_written(moxi_writer *writer, int64_t microseconds);
int moxi_set_file_writer(moxi_writer *writer, const char *program);

/* The SHA-256 of the file (spec F4.1), available once moxi_writer_finish has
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
 * must already follow spec D10.2 and D10.3 for the layout and the implicit value, which are
 * those of the enums above; for a dense matrix, implicit is 0. */
int moxi_begin_matrix(moxi_writer *writer, const moxi_matrix_spec *spec, uint8_t elem_type,
                      uint8_t layout, uint8_t implicit, uint32_t *matrix_no);
int moxi_add_chunk(moxi_writer *writer, uint32_t matrix_no, uint64_t row_count,
                   uint32_t values_array, uint32_t indices_array, uint32_t offsets_array);

/* High level: hand over the cells as they are in memory, and the library chooses
 * the type (as for all moxi_values), whether the matrix is dense, sparse without its zeros
 * or sparse without its missing cells (spec D16.4), and the chunks (D16.5),
 * and puts everything into the order of the file. Cells are not copied but for
 * one chunk at a time; compressed input needs up to 16 bytes per entry besides. */
typedef struct moxi_cells {
    moxi_values values;
    /* Non-zero: the cells are column by column, as in R and Fortran, and compressed
     * input is compressed columns. */
    int by_column;
    /* With values.release, a dataset in memory takes the cells as they are when they
     * are dense, in rows, of the stored type, and none is missing. To have that for sure,
     * ask for MOXI_LAYOUT_DENSE. All others are copied. */
    /* Both NULL: `values` holds n_rows * n_cols cells. Otherwise it holds the
     * n_entries cells of compressed rows (columns); offsets has one element more
     * than there are rows (columns), and indices, the numbers of the columns
     * (rows), increase within each of them. What is not listed is zero, or with
     * unlisted_missing it is missing. Zeros and missing cells may be listed in either
     * case: a listed zero is a zero, and never becomes a missing cell. What
     * moxi_read_matrix_sparse gave is handed over with unlisted_missing = its
     * implicit_missing. */
    const void *offsets, *indices;
    uint8_t offsets_type, indices_type; /* any integer type, such as MOXI_INT32 */
    uint64_t n_entries;
    int unlisted_missing;

    /* How to store them. Zero leaves the choice to the library. */
    uint8_t layout;             /* MOXI_LAYOUT_DENSE or MOXI_LAYOUT_SPARSE */
    uint8_t implicit;           /* MOXI_IMPLICIT_ZERO or MOXI_IMPLICIT_MISSING, if it
                                 * becomes sparse. A matter of size only: values and
                                 * missing cells read the same */
    int keep_true;              /* list the values of a sparse bool matrix also when all
                                 * are true, which says nothing */
    const uint64_t *chunk_rows; /* the number of rows of each of n_chunks chunks */
    uint32_t n_chunks;
} moxi_cells;

/* With spec->symmetric, the cells are still those of the full matrix; only the
 * lower triangle is read, and the upper one is not checked. */
int moxi_write_matrix(moxi_writer *writer, const moxi_matrix_spec *spec, const moxi_cells *cells,
                      uint32_t *matrix_no);

/* ---- datasets in memory ---------------------------------------------------- */

/* A dataset has the same objects as a file, and its arrays are in memory, or still in
 * the files that it comes from. It is a moxi_file: every function that reads takes it,
 * from any number of threads. And it is made with a moxi_writer: every function that adds
 * something works as for a file.
 *
 *   moxi_open_path("study.moxi", NULL, &study);         a file is a dataset that is
 *                                                       decoded as it is read
 *   moxi_writer_open_dataset(NULL, &w);                 a new one: all of the study,
 *   moxi_add_dataset(w, study, NULL);                   without copying or decoding,
 *   moxi_add_values(w, &shannon, n, MOXI_L_NONE, 0, &a);
 *   moxi_add_field(w, MOXI_OWNER_AXIS, 0, "shannon", 7, a, MOXI_NONE, NULL);
 *   moxi_add_step(w, &step);                            one more field, and a row in
 *   moxi_writer_finish_dataset(w, &result);             the history that says so
 *   moxi_writer_close(w);
 *   moxi_close(study);                                  `result` holds on to the file
 *
 *   moxi_writer_open_path("result.moxi", NULL, &w);     writing it
 *   moxi_add_dataset(w, result, NULL);
 *   moxi_writer_finish(w);
 *
 * A dataset never changes. What looks like a change makes another one, which shares with
 * the first all that is the same in both.
 *
 * What differs from a file: there are no blocks (n_blocks is 0, and the blocks of an array
 * are MOXI_NONE), file_size is 0 and sha256 zero, and `file_written` and `file_writer` can
 * be absent. moxi_validate leaves out the hash. */

/* Starts a dataset. Of the options, the allocator, chunk_entries,
 * validate (by moxi_writer_finish_dataset) and errbuf apply. */
int moxi_writer_open_dataset(const moxi_writer_options *options, moxi_writer **out);

/* Checks what moxi_writer_finish checks, and hands over the dataset. What is left of the
 * writer is for moxi_writer_close, before or after moxi_close. */
int moxi_writer_finish_dataset(moxi_writer *writer, moxi_file **out);

/* An object of a dataset: kind is MOXI_OWNER_AXIS, MOXI_OWNER_FIELD, MOXI_OWNER_MATRIX,
 * MOXI_OWNER_TREE, MOXI_OWNER_HIERARCHY or MOXI_ATTRIBUTE. */
#define MOXI_ATTRIBUTE 255
typedef struct moxi_object {
    uint8_t kind;
    uint32_t number;
} moxi_object;

/* What moxi_add_dataset does other than add everything. Set all members to zero first. */
typedef struct moxi_change {
    /* Objects to leave out. What cannot be without them goes, too: with an axis (never
     * the first) its fields, trees and hierarchies, the matrices over it, and the fields
     * and attributes that refer to its entries; with a field, the level of a hierarchy
     * that it is, and with its last level the hierarchy; with a matrix, the fields of its
     * rows and columns and the attribute `default` that names it; and with any object its
     * attributes. */
    const moxi_object *drop;
    uint32_t n_drop;

    /* Non-NULL: entry i of the axis `axis` becomes what entry entries[i] was. An entry can
     * be listed once, and those that are not listed go. All that is over this axis follows:
     *   fields       have their elements in the new order.
     *   matrices     that cover the axis (no map) do so again, with the rows or columns in
     *                the new order. A matrix with a map keeps its rows in their order, but
     *                for those whose entry goes, and the map has the new numbers. Fields of
     *                rows and columns go with them. The type and the layout stay.
     *   trees        lose the tips that go, and the internal nodes that have no tip left
     *                below them. All others stay, with their lengths, labels and support,
     *                also those that now have one child: distances between tips, and to the
     *                root, are as before.
     *   hierarchies  are fields, and stay. So do levels of enums that are no longer used.
     *   refs         have the new numbers. One to an entry that goes is missing.
     * Entries of other axes stay, also when nothing is left of them but zeros. A matrix
     * of which rows or columns move or go is decoded and held in memory in whole. */
    uint32_t axis;
    const uint32_t *entries;
    uint64_t n_entries;

    /* Non-zero, for a dataset in memory: decodes all arrays now. The dataset then needs
     * no file, and reading from it takes no time. Without it, arrays that are in a file
     * stay there, and are decoded by every call that reads them. */
    int load;

    /* Non-zero: what is said about the file is kept (file_written, file_writer, file_author
     * and derived_from), for a copy that is to be the same file. A file written like that by
     * this library is the same, byte for byte, when it is written again from its dataset.
     * Without it, these attributes stay behind and the new file or dataset names the
     * old one in derived_from. Those of a dataset in memory always come along. */
    int same_file;
} moxi_change;

/* Adds the objects of a dataset to a writer that has none yet; change may be NULL. They
 * keep their order, and so, when none is dropped, their numbers; more can be added after
 * them. (To add to a dataset without some of its objects, make that first, and look up the
 * numbers there.) To replace an object, drop the old one.
 *
 * A writer in memory shares the arrays. A writer of a file copies compressed blocks as they
 * are, after checking them, and writes an array that several objects share for each of
 * them. After a failure the writer can only be closed. */
int moxi_add_dataset(moxi_writer *writer, moxi_file *from, const moxi_change *change);

/* A processing step, for the history (spec U3.6): a member for each registered column. Set all
 * to zero first (memset, or = {0}), and then what is known. NULL is what is not known, and
 * leaves a missing value. That holds for every member that is a pointer, so an empty list
 * and a duration of 0 can be told from none:
 *
 *   step.citations = dois;   step.n_citations = 2;      two
 *   step.inputs = none;      step.n_inputs = 0;         none: `none` is any pointer but NULL
 *   step.inputs = NULL;      step.n_inputs = 0;         not known
 *   step.duration = &seconds;                           0 is a duration, too */
typedef struct moxi_step {
    const int64_t *time;    /* when it ran: microseconds since 1970-01-01T00:00:00Z. The
                             * library never looks at the clock for it */
    const char *tool;       /* the software that ran it */
    const char *version;    /* the version of that */
    const char *action;     /* what was done, for example the function called */
    const char *parameters; /* the settings, preferably as a JSON object */
    const char *const *citations; /* what to cite for it, each a DOI or a full reference */
    uint32_t n_citations;
    const char *const *inputs; /* the hash of each file that it read, as moxi_sha256_text
                                * writes it */
    uint32_t n_inputs;
    const char *environment; /* platform and versions of packages, preferably as JSON */
    const double *duration;  /* how long it took, in seconds */
} moxi_step;

/* Adds a row to the end of the history of a dataset in memory that is being made: after
 * moxi_add_dataset, one more than the dataset had. Columns that are new get missing values in
 * the rows before. A missing value in this one goes into those that the step says nothing
 * about, and into columns of your own, which are added with moxi_add_field and the owner
 * MOXI_OWNER_HISTORY. A `duration` that does not fit the type of its column, such as 0.5 among
 * integers, makes that float64.
 *
 * MOXI_E_ARG for text that is not UTF-8, for an input that is not a hash (64 digits from 0 to
 * f), when a column has another type than its name is registered with, and for the writer of a
 * file, which has the history on disk already: make a dataset, and write that. MOXI_E_RANGE
 * when float64 cannot hold the durations before. After these the writer goes on as if nothing
 * was added. */
int moxi_add_step(moxi_writer *writer, const moxi_step *step);

/* Turns a field that is text or an enum into a ref to `axis`, in a dataset in memory that is
 * being made: each value becomes the entry of the axis with that identifier, and a missing value
 * stays missing. The name of the field, its place among the others, its attributes and its
 * reasons for missing values stay. `field` is the number that moxi_add_field gave, or, after
 * moxi_add_dataset or moxi_add_file with nothing left out, the number in that dataset or file.
 * The axis can be one that was added since.
 *
 * MOXI_E_ARG when a value is not on the axis (the message names the value, the field and the
 * axis), for a field of another type, and for the writer of a file, whose arrays are on disk
 * already: make a dataset, and write that. The writer then goes on as if nothing was asked. */
int moxi_link_field(moxi_writer *writer, uint32_t field, uint32_t axis);

/* Turns an axis into one of features, as if moxi_add_axis had been called with is_feature 1: what
 * the axis lists has now been measured in the samples. It is for an axis that came without the
 * flag with moxi_add_dataset or moxi_add_file, and works in a writer of either kind. An axis that
 * has the flag stays as it is. There is no way back: a matrix may depend on the flag by then.
 *
 * MOXI_E_ARG for an axis that does not exist, and for axis 0, the samples. The writer then goes
 * on as if nothing was asked. */
int moxi_set_feature_axis(moxi_writer *writer, uint32_t axis);

#ifndef MOXI_NO_STDIO
/* Adds the objects of a file to a writer that has none yet, and a row to their history
 * unless step is NULL. That is what it takes to add something to a file: its arrays are
 * carried over without compressing them again, and the older file is replaced only when the
 * new one is complete.
 *
 *   moxi_writer_open_path("study.moxi", &options, &w);     first, to have the path
 *   moxi_add_file(w, "study.moxi", &step);
 *   moxi_add_axis(w, ...);                                 their numbers go on where those
 *   moxi_write_matrix(w, ...);                             of the file end
 *   moxi_writer_finish(w);
 *
 * The new file names the older one in derived_from, and the `inputs` of the step begin with the
 * hash of the older file, since the step read it (spec U3.6). What the caller lists in
 * step->inputs follows, each hash once; a step that lists none has that one. After a failure the
 * writer can only be closed. */
int moxi_add_file(moxi_writer *writer, const char *path, const moxi_step *step);
#endif

#endif /* MOXI_NO_WRITER */

#ifdef __cplusplus
}
#endif

#endif /* MOXI_H */
