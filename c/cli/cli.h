/*
 * cli.h - what the files of the `moxi` command-line program share.
 *
 * The program is a short-lived process. It does not unwind after an error:
 * die() prints one line on stderr and ends the process. Large buffers are
 * freed when they are done with; small things that live as long as the
 * dataset that is being built are left to the end of the process.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef MOXI_CLI_H
#define MOXI_CLI_H

#include "moxi.h"

#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define CLI_VERSION "0.10.0"
#define CLI_NONE 0xFFFFFFFFu

#if defined(__GNUC__) && !defined(_WIN32)
#define CLI_PRINTF(fmt, args) __attribute__((format(printf, fmt, args)))
#else
#define CLI_PRINTF(fmt, args)
#endif
#if defined(__GNUC__)
#define CLI_NORETURN __attribute__((noreturn))
#elif defined(_MSC_VER)
#define CLI_NORETURN __declspec(noreturn)
#else
#define CLI_NORETURN
#endif

/* ---- messages (util.c) --------------------------------------------------- */

/* NULL, or what prints the lines that wait to be printed. Every message below that ends the program
 * calls it first, so that its own line is the last one. */
extern void (*before_error)(void);
/* "moxi: ..." and exit status 1. */
CLI_NORETURN void die(const char *fmt, ...) CLI_PRINTF(1, 2);
/* "moxi: FILE:LINE: ..." and exit status 1. Line 0 leaves the line out. */
CLI_NORETURN void die_at(const char *path, uint64_t line, const char *fmt, ...) CLI_PRINTF(3, 4);
/* "moxi: ..." with a pointer to the help, and exit status 2. */
CLI_NORETURN void die_usage(const char *command, const char *fmt, ...) CLI_PRINTF(2, 3);
/* "moxi: warning: ...". */
void warn(const char *fmt, ...) CLI_PRINTF(1, 2);
/* Bad input: die_at() for text from a file, die_usage() for text from the
 * command line, which is recognised by its line number, IN_ARGS. */
#define IN_ARGS UINT64_MAX
CLI_NORETURN void bad_input(const char *path, uint64_t line, const char *fmt, ...) CLI_PRINTF(3, 4);
/* Text from a file, made fit for a message: short, and without control
 * characters. The result is one of a few static buffers. */
const char *show(const char *s);
const char *show_n(const char *s, size_t n);

/* ---- memory (util.c) ----------------------------------------------------- */

/* Zeroed memory for n items; dies when there is none. Never NULL. */
void *cli_alloc(size_t n, size_t item);
/* Makes room for `need` items, at least doubling the capacity. */
void *cli_grow(void *p, size_t *cap, size_t need, size_t item);
#define GROW(p, cap, need) ((p) = cli_grow((p), &(cap), (need), sizeof *(p)))
/* A bitmap with room for n bits, all clear. */
uint8_t *bitmap_new(size_t n);
#define SET_BIT(map, i) ((map)[(i) >> 3] = (uint8_t)((map)[(i) >> 3] | (1u << ((i) & 7))))

typedef struct strbuf {
    char *p;
    size_t n, cap;
} strbuf;
void buf_put(strbuf *b, const char *s, size_t n);
void buf_char(strbuf *b, char c);

/* Keeps copies of strings, each with a terminating zero, until it is freed. */
typedef struct arena {
    char **block;
    size_t n_blocks, cap_blocks, used, size;
} arena;
char *arena_put(arena *a, const char *s, size_t n);
void arena_free(arena *a);

/* An ordered set of identifiers. */
typedef struct idset {
    const char **id;
    size_t n, cap;
    uint32_t *slot; /* open addressing; CLI_NONE = empty */
    size_t n_slots;
    arena mem;
} idset;
uint32_t ids_find(const idset *s, const char *id);
/* The number of `id`, which is added when it is new. */
uint32_t ids_add(idset *s, const char *id);
void ids_free(idset *s);

/* ---- text and numbers (util.c) ------------------------------------------- */

int utf8_ok(const char *s, size_t n);
int same_nocase(const char *a, const char *b); /* ASCII letters only */

enum { NUM_NOT = 0, NUM_INT, NUM_REAL, NUM_SPECIAL, NUM_RANGE };
/* Reads a whole string as a number. NUM_INT is a literal of digits,
 * NUM_REAL has a point or an exponent, NUM_SPECIAL is NaN or an infinity,
 * and NUM_RANGE is too large for a double. *value may be NULL. */
int parse_number(const char *s, double *value);
/* Reads an integer literal. Returns 0 when int64 cannot hold it. */
int parse_int64(const char *s, int64_t *value);
/* With `any_year` 0 a year has four digits. Otherwise it may also have a sign
 * and more digits, as format_date writes years outside of 0 to 9999. */
int parse_date(const char *s, int any_year, int32_t *days);
int parse_datetime(const char *s, int any_year, int64_t *microseconds);
int is_true(const char *s);  /* true, TRUE, True    */
int is_false(const char *s); /* false, FALSE, False */
int is_na(const char *s);    /* empty or NA         */

/* Integers from -2^63 to 2^64-1, as a sign and a magnitude. */
typedef struct whole {
    uint64_t mag;
    int neg;
} whole;
int parse_whole(const char *s, whole *out);  /* an integer literal            */
int double_whole(double v, whole *out);      /* a double without a fraction   */
int whole_double(whole w, double *out);      /* 0 when a double cannot hold it */
/* The nearest float32. Returns 0 when a finite number is too large for one. */
int to_float32(double v, float *out);
/* Puts whole numbers into int64, or into uint64 when none is negative, for the
 * library to store as `type`, or as what fits when that is 0. ok is a bitmap of
 * those that are present. Returns the type that they have in memory, or 0 when
 * number *bad has no place there. */
uint8_t hold_wholes(const whole *w, const uint8_t *ok, size_t n, uint8_t type, uint64_t *out, size_t *bad);
/* The first of n values, of 8 bytes each, that the library does not store as
 * v->store. */
size_t first_misfit(const moxi_values *v, size_t n);
whole get_int(const void *data, uint8_t type, size_t i);
size_t elem_size(uint8_t type); /* 1 for bool; 0 for strings and lists */

/* The shortest text that parse_number turns back into the same value. */
#define NUMBER_TEXT 40
void format_number(char out[NUMBER_TEXT], double v);
void format_float32(char out[NUMBER_TEXT], float v);
void format_whole(char out[NUMBER_TEXT], whole w);
void format_date(char out[NUMBER_TEXT], int64_t days);
void format_datetime(char out[NUMBER_TEXT], int64_t microseconds);

/* ---- files (util.c) ------------------------------------------------------ */

/* Paths are UTF-8 on every system. "-" is standard input or output. */
FILE *open_input(const char *path);
int is_input(const char *path);
FILE *open_output(const char *path);
/* Is standard output a terminal that takes escape sequences, and does NO_COLOR not forbid them? */
int is_terminal(void);
char *join_path(const char *dir, const char *name);
/* Makes a folder. One that exists must be empty. */
void make_folder(const char *path);
/* Reads a whole text file, checks that it is UTF-8, and skips a byte order
 * mark. *text ends with a zero and is to be freed through *base. */
void read_text(const char *path, char **base, char **text, size_t *n);
/* Dies when anything written to f got lost. */
void close_output(FILE *f, const char *path);
/* Dies when the first bytes of a file show that it is not plain text. */
void check_text(const char *path, const unsigned char *head, size_t n);
/* Opens a moxi file for reading, or dies. */
moxi_file *open_moxi(const char *path);
/* Opens a file, or leaves a message and returns the status of the library. */
int try_open_moxi(const char *path, moxi_file **out, char *err, size_t err_size);
/* Reads an array, or dies. */
void read_array(moxi_file *f, uint32_t number, moxi_array *out);

/* ---- options (util.c) ---------------------------------------------------- */

/* An argument that begins with `--`, and the values after it, up to the next one. */
typedef struct flag {
    const char *name;
    char **value;
    int n;
} flag;

typedef struct cmdline {
    const char *command;
    char **operand; /* what stands before the first flag */
    int n_operands;
    flag *flags;
    size_t n_flags;
} cmdline;
void split_line(cmdline *l, const char *command, int argc, char **argv);
/* Dies unless a flag has from min to max values. */
void check_values(const char *command, const flag *f, int min, int max);
int parse_separator(const char *command, const char *value);

/* ---- delimited text (table.c) -------------------------------------------- */

typedef struct table {
    const char *path;
    FILE *f;
    unsigned char *in;
    size_t in_n, in_at;
    int eof;
    strbuf pending; /* bytes given back to the reader */
    size_t pending_at;
    int sep, quotes;
    uint64_t next_line; /* number of the line the reader is at */

    uint64_t line; /* line on which the current row starts */
    strbuf text;   /* the cells of the row, each with a terminating zero */
    size_t *start;
    uint8_t *quoted;
    size_t n_cells, cap_start, cap_quoted;

    /* from the header */
    arena mem;
    const char *label;  /* the first cell, "" when the header lacks it */
    const char **names; /* the other cells */
    size_t n_names, cap_names;
    uint64_t header_line;
    int have_row; /* the current row has not been handed out yet */
} table;

/* Opens a file and reads its header. sep 0 means tab or comma, by what the
 * header holds. Leading comment lines are skipped. */
void table_open(table *t, const char *path, int sep, int quotes);
/* The same for text that has been read already. */
void table_open_text(table *t, const char *path, const char *text, size_t n, int sep, int quotes);
/* Dies when two columns have the same name, for a table in which the names have to be distinct. */
void table_distinct(const table *t);
/* Steps to the next row that is not blank. Returns 0 at the end. A row never
 * has more cells than the header; it may have fewer. */
int table_next(table *t);
/* The same for text without a header: every row is handed out as it is. */
void rows_open(table *t, const char *path, int sep);
int rows_next(table *t);
void table_close(table *t);
#define CELL(t, j) ((t)->text.p + (t)->start[j])

/* Writes one cell, quoted when reading it back needs that. quote < 0 never
 * quotes, quote > 0 always does. */
void put_cell(FILE *f, const char *s, size_t n, int sep, int quote);

/* The types of the columns stand in a row that begins with one of these. The
 * first is this program's own, the second the one of QIIME 2. */
#define TYPES_ROW "#moxi:types"
#define Q2_TYPES_ROW "#q2:types"

/* ---- values: text to arrays and back (values.c) --------------------------- */

typedef struct cell {
    const char *text; /* NULL = there is none */
    uint64_t line;
    int quoted;
} cell;

enum { T_AUTO = 0, T_INTEGER, T_NUMBER, T_PLAIN, T_ENUM, T_DATE, T_DATETIME, T_REF, T_LIST, T_REASON };

/* What a column or an attribute holds. The names are listed in values.c. */
typedef struct vtype {
    int kind;
    uint8_t type; /* T_PLAIN: the physical type. T_ENUM: that of the codes, 0 = choose */
    int ordered, has_levels;
    const char **levels;
    size_t n_levels;
    const char *name;    /* T_REF: the axis. T_REASON: the field */
    struct vtype *child; /* T_LIST: the elements. T_REASON: the enum */
} vtype;

/* Reads the name of a type. Returns 0 and leaves a message when it is not
 * one. *end, when end is not NULL, is set to the text after the type;
 * otherwise nothing may follow. */
int parse_type(const char *text, vtype *out, const char **end, char err[256]);
int is_text_type(const vtype *t);
/* The type that fits all of the cells. */
vtype guess_type(const cell *c, size_t n_cells);
/* Turns n cells into an array of the file that is being built. path and name
 * are for messages. */
struct builder;
uint32_t add_values(struct builder *b, const vtype *t, const cell *c, size_t n, const char *path, const char *name);
/* Splits the text of a list, or of a sequence whose items are lists. The cells
 * are new. */
void split_list(const cell *in, int of_lists, const char *path, const char *name, cell **out, size_t *n);
/* One item of a list, with escapes where they are needed. */
void put_item(strbuf *b, const char *s, size_t n);

/* An array that is being read, with what is needed to print it. */
typedef struct values {
    moxi_array a;
    struct values *sub; /* levels, identifiers or elements; NULL without */
} values;
void values_open(moxi_file *m, uint32_t array_no, values *v);
void values_close(moxi_file *m, values *v);
/* Is this a type whose values are free text: string, enum or ref? */
int values_are_text(const values *v);
/* A string, enum or ref. ptr is NULL when the element is missing. */
moxi_str values_str(const values *v, uint64_t i);
/* Appends the text of element i. Returns 0 when it is missing. */
int put_value(strbuf *b, const values *v, uint64_t i);
/* Appends the name of the type of an array, as parse_type reads it. */
void put_type(strbuf *b, moxi_file *m, uint32_t array_no);

/* ---- matrices (matrix.c) --------------------------------------------------- */

/* What the text of a cell is. */
enum { V_MISSING = 0, V_WHOLE, V_NEGATIVE, V_REAL };

/* A matrix as it is to be printed: all cells of one that is stored as dense, and
 * otherwise those that are not zero. */
typedef struct sheet {
    uint64_t n_rows, n_cols;
    uint8_t type;
    const void *values;
    const uint8_t *validity;
    moxi_sparse sparse;
    moxi_dense dense;
} sheet;
/* Reads n rows from `first` on, or with n MOXI_ALL the rest. With flip, they are
 * the columns of the sheet. */
void sheet_read(moxi_file *m, uint32_t matrix_no, uint64_t first, uint64_t n, int flip, sheet *s);
void sheet_free(moxi_file *m, sheet *s);
/* Writes the cells of a row, each after a separator. */
void put_row(FILE *out, const sheet *s, uint64_t row, int sep);

/* ---- lineages (taxonomy.c) ----------------------------------------------- */

/* Is this the name of a column that holds whole lineages? */
int is_lineage_name(const char *name);
/* A taxon name without its rank prefix and outer blanks, or NULL when it is
 * empty or a placeholder. Works in place. */
char *clean_taxon(char *s);

typedef struct lineages {
    size_t n_levels, n;
    const char **names;  /* one per level */
    const char **values; /* level l of entry i is values[l * n + i]; NULL = missing */
    arena mem;
} lineages;
/* Splits n lineages, NULL for an entry without one. ranks, when not NULL, is
 * a comma-separated list of level names. */
void split_lineages(lineages *out, const char *const *text, size_t n, const char *ranks);
void lineages_free(lineages *l);

/* ---- trees (newick.c) ---------------------------------------------------- */

/* What the labels of internal nodes in Newick text are. */
enum { LABELS_AUTO = 0, LABELS_NAME, LABELS_SUPPORT };

/* A tree read from text. A child comes before its parent and the root is the
 * last internal node. */
typedef struct tree_text {
    size_t n_tips, n_inner;
    const char **tip_name;
    uint8_t *tip_quoted;
    uint32_t *tip_parent; /* number of an internal node, or CLI_NONE */
    double *tip_length;
    uint8_t *tip_has_length;
    uint32_t *inner_parent; /* CLI_NONE for the root */
    double *inner_length, *inner_support;
    uint8_t *inner_has_length, *inner_has_support;
    const char **inner_label; /* NULL = none */
    int rooted;
    int has_lengths, has_supports, has_labels; /* are there such arrays? */
    arena mem;
} tree_text;
/* Reads Newick text or a table of nodes; the file itself says which. */
void read_tree(tree_text *t, const char *path, int node_labels, int sep, int quotes);
/* The same for text that has been read already. */
void read_tree_text(tree_text *t, const char *path, const char *text, size_t n, int node_labels, int sep, int quotes);
void tree_text_free(tree_text *t);
void write_newick(FILE *f, moxi_file *m, uint32_t tree_no);
/* Does read_tree give the very same tree for what write_newick writes, but
 * for the rooted flag? */
int newick_is_exact(moxi_file *m, uint32_t tree_no);
void write_nodes(FILE *f, moxi_file *m, uint32_t tree_no, int sep);

/* ---- tables written by export (export.c) ---------------------------------- */

enum { TYPES_NONE = 0, TYPES_MOXI, TYPES_Q2 };
/* The fields of one owner. */
void write_fields_table(moxi_file *m, FILE *out, uint8_t owner_type, uint32_t owner, int sep, int types);
/* A matrix as it is stored: its rows are rows. */
void write_stored_matrix(moxi_file *m, FILE *out, uint32_t matrix_no, int sep);
/* The entry of the axis that each row or column of a matrix describes. */
uint32_t *read_map(moxi_file *m, uint32_t array_no, uint64_t n);

/* ---- BIOM (biom.c) ---------------------------------------------------------- */

/* Writes n rows of a matrix from `first` on as a BIOM table: the classic one, or JSON. */
void export_biom(moxi_file *m, FILE *out, uint32_t matrix_no, int json, uint64_t first, uint64_t n);

/* ---- attributes (attrs.c) -------------------------------------------------- */

/* The name of the owner of an attribute, such as field/sample/age. */
void put_owner(strbuf *b, moxi_file *m, uint8_t owner_type, uint32_t owner);
/* Does this attribute describe the file and not the data in it? */
int is_about_file(const moxi_attr *t);
enum { ATTRS_DATA = 1, ATTRS_FILE = 2 };
void write_attrs_table(moxi_file *m, FILE *out, int which, int sep);

/* ---- a whole dataset as text (folder.c) ------------------------------------ */

void export_folder(moxi_file *m, const char *dir);

/* ---- commands ------------------------------------------------------------ */

int cmd_create(int argc, char **argv);
int cmd_add(int argc, char **argv);
int cmd_export(int argc, char **argv);
int cmd_info(int argc, char **argv);
/* Prints a validated file as JSON on stdout (dump.c). Returns 0 or 1. */
int cli_dump(moxi_file *f);

#endif
