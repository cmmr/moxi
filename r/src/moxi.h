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
#define MOXI_LIBRARY_VERSION "0.2.0"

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
    MOXI_E_RANGE = 9        /* a value does not fit the requested type      */
};

/* A fixed description of a status code. Never NULL. */
const char *moxi_strerror(int status);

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

/* ======================================================================== */
/*  Reading                                                                  */
/* ======================================================================== */

typedef struct moxi_file moxi_file;

/* Random-access input. read_at fills buf with n bytes from offset and
 * returns 0, or returns non-zero on failure. */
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

/* The message that goes with the last failure on this file. Never NULL. */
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

/* Copies a bool or numeric array into out[0 .. length-1], converting the
 * type. Missing elements become na. A value that the target type cannot hold
 * exactly gives MOXI_E_RANGE (integers into double are allowed above 2^53
 * and are rounded). */
int moxi_array_as_f64(const moxi_array *array, double *out, double na);
int moxi_array_as_i32(const moxi_array *array, int32_t *out, int32_t na);
int moxi_array_as_i64(const moxi_array *array, int64_t *out, int64_t na);
int moxi_array_as_u64(const moxi_array *array, uint64_t *out, uint64_t na);

/* ---- whole matrices ------------------------------------------------------ */

/* Reads matrix `number` as a full dense table, whatever its stored layout.
 * out has n_rows * n_cols elements, row-major: cell (r, c) is
 * out[r * n_cols + c]. Symmetric matrices are expanded to both triangles. */
int moxi_read_matrix_dense_f64(moxi_file *file, uint32_t number, double *out, double na);
int moxi_read_matrix_dense_i32(moxi_file *file, uint32_t number, int32_t *out, int32_t na);

/* A matrix in compressed-sparse-row form. Row r owns entries
 * offsets[r] .. offsets[r+1]-1; columns increase within a row. validity is
 * NULL when no stored entry is missing. Zero cells are never listed. */
typedef struct moxi_csr {
    uint64_t n_rows, n_cols, n_entries;
    uint64_t *offsets;  /* n_rows + 1 */
    uint32_t *indices;  /* n_entries  */
    double *values;     /* n_entries; a missing entry holds na */
    uint8_t *validity;  /* bitmap of n_entries bits, or NULL   */
} moxi_csr;

/* Reads matrix `number` as CSR, whatever its stored layout. Symmetric
 * matrices are expanded. */
int moxi_read_matrix_csr(moxi_file *file, uint32_t number, moxi_csr *out, double na);
void moxi_free_csr(moxi_file *file, moxi_csr *csr);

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
 * a regular file, such as a pipe, is written directly and is not read back. */
int moxi_writer_open_path(const char *path, const moxi_writer_options *options, moxi_writer **out);
#endif
/* Checks the whole directory, then writes it and the trailer. After a
 * failure anywhere, the output of a sink is not a valid file. */
int moxi_writer_finish(moxi_writer *writer);
/* Frees the writer. An unfinished file that was opened by path is removed. */
void moxi_writer_close(moxi_writer *writer);
const char *moxi_writer_errmsg(const moxi_writer *writer);

/* ---- arrays -------------------------------------------------------------- */

/* Describes an array to add, in the same layout moxi_read_array returns. An
 * array has one place in the file: use the number of each only once.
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

/* Adds numbers. The kind of a number, integer or floating point, is the
 * caller's to know and is never changed (spec 7.5).
 *   moxi_add_integers: stored in the narrowest integer type that holds every
 *                      value. stored_type, when not NULL, receives it.
 *   moxi_add_doubles:  stored as float64, also when all values are whole. Use
 *                      moxi_add_array to store float32 data.
 * validity may be NULL. */
int moxi_add_integers(moxi_writer *writer, const int64_t *values, uint64_t n,
                      const uint8_t *validity, uint32_t *array_no, uint8_t *stored_type);
int moxi_add_doubles(moxi_writer *writer, const double *values, uint64_t n,
                     const uint8_t *validity, uint32_t *array_no);

/* Adds an enum array: codes into levels_array (a string array added before).
 * The code width is chosen from the number of levels. */
int moxi_add_enum(moxi_writer *writer, const uint32_t *codes, uint64_t n,
                  const uint8_t *validity, uint32_t levels_array, int ordered,
                  uint32_t *array_no);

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
 *                 example "mieco 1.2.0 (moxi-c 0.1.0)" */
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
    uint32_t row_map, col_map; /* array numbers or MOXI_NONE; the same when symmetric */
    uint64_t n_rows, n_cols;
    int symmetric;
} moxi_matrix_spec;

/* Low level: declare a matrix, then add its chunks in row order. The arrays
 * must already follow spec 10.3 for the layout. */
int moxi_begin_matrix(moxi_writer *writer, const moxi_matrix_spec *spec, uint8_t elem_type,
                      uint8_t layout, uint32_t *matrix_no);
int moxi_add_chunk(moxi_writer *writer, uint32_t matrix_no, uint64_t row_count,
                   uint32_t values_array, uint32_t indices_array, uint32_t offsets_array);

/* High level: hand over a whole matrix and let the writer choose the layout
 * and the chunking.
 *
 * Dense input is row-major with n_rows * n_cols values; validity, when not
 * NULL, is a bitmap over the same cells. CSR input has n_rows + 1 offsets
 * and strictly increasing columns within each row; validity is a bitmap over
 * the entries. Zero values in CSR input are dropped.
 *
 * With spec->symmetric set, the input is still the full matrix and only its
 * lower triangle is read; the upper triangle is not checked.
 *
 * integers says what the values are. Zero: floating-point numbers, stored as
 * float64. Non-zero: integers that are held in doubles, stored in the narrowest
 * integer type that holds them; it is an error when a value is not whole. */
int moxi_write_matrix_dense(moxi_writer *writer, const moxi_matrix_spec *spec,
                            const double *values, const uint8_t *validity, int integers,
                            uint32_t *matrix_no);
int moxi_write_matrix_csr(moxi_writer *writer, const moxi_matrix_spec *spec,
                          const uint64_t *offsets, const uint32_t *indices,
                          const double *values, const uint8_t *validity, int integers,
                          uint32_t *matrix_no);

#endif /* MOXI_NO_WRITER */

#ifdef __cplusplus
}
#endif

#endif /* MOXI_H */
