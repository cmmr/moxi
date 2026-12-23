/*
 * cli.h - what the files of the `moxi` command-line program share.
 *
 * The program is a short-lived process, so it does not unwind after an
 * error: die() prints one line on stderr and ends the process.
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

#define CLI_VERSION "0.1.0"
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

/* "moxi: ..." and exit status 1. */
CLI_NORETURN void die(const char *fmt, ...) CLI_PRINTF(1, 2);
/* "moxi: FILE:LINE: ..." and exit status 1. Line 0 leaves the line out. */
CLI_NORETURN void die_at(const char *path, uint64_t line, const char *fmt, ...) CLI_PRINTF(3, 4);
/* "moxi: ..." with a pointer to the help, and exit status 2. */
CLI_NORETURN void die_usage(const char *command, const char *fmt, ...) CLI_PRINTF(2, 3);
/* "moxi: warning: ...". */
void warn(const char *fmt, ...) CLI_PRINTF(1, 2);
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
int parse_date(const char *s, int32_t *days);
int parse_datetime(const char *s, int64_t *microseconds);

/* The shortest text that parse_number turns back into the same value. */
#define NUMBER_TEXT 40
void format_number(char out[NUMBER_TEXT], double v);
void format_date(char out[NUMBER_TEXT], int64_t days);
void format_datetime(char out[NUMBER_TEXT], int64_t microseconds);

/* ---- files (util.c) ------------------------------------------------------ */

/* Paths are UTF-8 on every system. "-" is standard input or output. */
FILE *open_input(const char *path);
FILE *open_output(const char *path);
/* Dies when anything written to f got lost. */
void close_output(FILE *f, const char *path);
/* Dies when the first bytes of a file show that it is not plain text. */
void check_text(const char *path, const unsigned char *head, size_t n);
/* Opens a moxi file for reading, or dies. */
moxi_file *open_moxi(const char *path);
/* The same, but returns NULL and leaves a message. */
moxi_file *try_open_moxi(const char *path, char *err, size_t err_size);
/* Reads an array, or dies. */
void read_array(moxi_file *f, uint32_t number, moxi_array *out);

/* ---- options (util.c) ---------------------------------------------------- */

/* Steps through the arguments of a command. */
typedef struct args {
    const char *command;
    int argc, at;
    char **argv;
    int only_operands; /* "--" was seen */
    const char *inline_value; /* the text after '=' in --name=value */
    strbuf name;
} args;
/* The next option name, such as "--output", or NULL for an operand, which is
 * put in *operand. At the end both are NULL. */
const char *next_arg(args *a, const char **operand);
/* The value of the option just returned. */
const char *arg_value(args *a);
int parse_separator(args *a, const char *value);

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
    int have_row; /* the current row has not been handed out yet */
} table;

/* Opens a file and reads its header. sep 0 means tab or comma, by what the
 * header holds. Leading comment lines are skipped. */
void table_open(table *t, const char *path, int sep, int quotes);
/* Steps to the next row that is not blank. Returns 0 at the end. A row never
 * has more cells than the header; it may have fewer. */
int table_next(table *t);
void table_close(table *t);
#define CELL(t, j) ((t)->text.p + (t)->start[j])

/* Writes one cell, quoted when reading it back needs that. quote < 0 never
 * quotes, quote > 0 always does. */
void put_cell(FILE *f, const char *s, size_t n, int sep, int quote);

/* ---- lineages (taxonomy.c) ----------------------------------------------- */

/* Is this the name of a column that holds whole lineages? */
int is_lineage_name(const char *name);
/* A taxon name without its rank prefix and outer blanks, or NULL when it is
 * empty or a placeholder. Works in place. */
char *clean_taxon(char *s);
/* The prefix letters of a level called `name`, or NULL. */
const char *rank_letters(const char *name);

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

/* A parsed Newick tree. Internal nodes are numbered in the order in which
 * they close, so a child comes before its parent and the root is last. */
typedef struct newick {
    size_t n_tips, n_inner;
    const char **tip_name;
    uint8_t *tip_quoted;
    uint32_t *tip_parent; /* number of an internal node */
    double *tip_length;   /* NaN = none */
    uint32_t *inner_parent; /* CLI_NONE for the root */
    double *inner_length, *inner_support;
    const char **inner_label; /* NULL = none */
    int rooted;
    arena mem;
} newick;
void read_newick(newick *t, const char *path);
void newick_free(newick *t);
void write_newick(FILE *f, moxi_file *m, uint32_t tree_no);

/* ---- commands ------------------------------------------------------------ */

int cmd_create(int argc, char **argv);
int cmd_export(int argc, char **argv);
int cmd_info(int argc, char **argv);
/* Prints a validated file as JSON on stdout (dump.c). Returns 0 or 1. */
int cli_dump(moxi_file *f);

#endif
