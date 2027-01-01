/*
 * build.h - a dataset that is being put together from text.
 *
 * create.c turns the options of `moxi create` into calls of the functions
 * below, and folder.c does the same for the manifest of a folder. build.c and
 * attrs.c hold the functions.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef MOXI_CLI_BUILD_H
#define MOXI_CLI_BUILD_H

#include "cli.h"

/* A column of a table of metadata. */
typedef struct column {
    const char *name, *path;
    cell *cells;     /* one per row of its file */
    uint32_t *entry; /* what each row is about; shared by the columns of a file */
    size_t n;
    vtype type;
    int declared;    /* the type was given in this program's own notation */
    int is_level;    /* a level of a hierarchy: text, and never empty */
    int is_taxon;    /* named with --taxonomy: placeholders are missing */
} column;

/* The fields of one owner. */
typedef struct fieldset {
    column *cols;
    size_t n, cap;
    idset names;      /* once written: all names, and the number of each field */
    uint32_t *number;
    size_t cap_number;
} fieldset;

typedef struct lineage {
    const char *text, *path;
    uint64_t line;
} lineage;

/* A field of the file that is added to. */
enum { OLD_OTHER = 0, OLD_TEXT /* or an enum */, OLD_REF };
typedef struct old_field {
    int kind;
    size_t to;      /* OLD_REF: the axis */
    int is_linked;  /* it was text, and becomes a ref in this step */
    int not_linked; /* `subject_key` names it in this step, and it stays text */
} old_field;

typedef struct axis {
    const char *name;
    int is_feature;
    idset ids;
    fieldset fields;
    lineage *lin;
    size_t cap_lin;
    int any_lineage;
    const char *lineage_path;
    const char *levels, *ranks; /* --taxonomy and --ranks */
    arena mem;
    int is_old; /* the file that is added to has it: no new entries */
    old_field *old; /* the fields that it has there, by their places in fields.names */
    size_t n_old, cap_old;
} axis;

/* The rows or the columns of a matrix. Until the matrix is written they are
 * numbered as in the table that it comes from. */
typedef struct side {
    size_t axis, n, cap;
    uint32_t *entry;  /* the axis entry of each */
    uint32_t *final;  /* the number that each has in the file */
    int map; /* write a map even where none is needed */
    fieldset fields;
} side;

typedef struct matrix {
    const char *name, *path;
    side side[2];  /* rows and columns, as stored */
    int flip;      /* the rows of the table are the columns of the matrix */
    int two_axes;  /* both axes were named */
    /* how to store it; 0 and -1 leave the choice to the program */
    uint8_t type, layout, implicit;
    int integers; /* without a type: the narrowest integer type */
    int symmetric;
    int store_true;       /* list the values of a sparse bool matrix although all are true */
    uint64_t *chunk_rows; /* rows of each chunk */
    size_t n_chunk_rows;
    int any_real, any_fraction; /* a cell has a point or an exponent; one is not whole */
    /* the cells that are not zero */
    uint32_t *row, *col;
    uint64_t *bits;
    uint8_t *tag;
    size_t n, cap_row, cap_col, cap_bits, cap_tag;
} matrix;

/* One file and the entries of an axis that it names. */
typedef struct source {
    const char *path;
    size_t axis;
    uint8_t *seen; /* one byte per entry */
    size_t cap, count;
} source;

typedef struct tree {
    const char *path, *name;
    size_t axis;
    int rooted; /* 1, 0, or -1 for what the tree itself says */
    tree_text t;
    uint32_t *tip; /* the axis entry of each tip, or CLI_NONE */
} tree;

typedef struct hierarchy {
    size_t axis;
    const char *name;
    const char **level, **confidence; /* names of fields; NULL = no confidence */
    size_t n, cap_level, cap_confidence;
} hierarchy;

/* The owner of an attribute, or a field: its kind and one or two names. */
enum { OWN_FILE = 0, OWN_AXIS, OWN_FIELD, OWN_MATRIX, OWN_TREE, OWN_HIERARCHY, OWN_ROW_FIELD, OWN_COL_FIELD, OWN_HISTORY_FIELD };
typedef struct owner {
    int kind;
    const char *name[2];
} owner;

typedef struct attribute {
    owner own;
    const char *key;
    vtype type;
    int scalar;
    cell *value;
    size_t n, cap;
    const char *path; /* where it was given, for messages */
    uint64_t line;
    int is_old; /* a structural key that the file has, which is not written again */
} attribute;

/* A type for one column, given with --type. */
typedef struct type_request {
    owner own;           /* kind OWN_FILE: any table with such a column */
    const char *column;
    vtype type;
} type_request;

typedef struct builder {
    const char *command; /* that was run, for messages: `create` or `add` */
    axis *axes; /* the first is the one of the samples */
    size_t n_axes, cap_axes;
    matrix *mats;
    size_t n_mats, cap_mats;
    source *sources;
    size_t n_sources, cap_sources;
    tree *trees;
    size_t n_trees, cap_trees;
    hierarchy *hiers;
    size_t n_hiers, cap_hiers;
    fieldset history;
    size_t n_steps;
    attribute *attrs;
    size_t n_attrs, cap_attrs;
    type_request *types;
    size_t n_types, cap_types;
    arena mem;

    int sep, quotes, node_labels;
    int strict, prune, keep_nan;
    int underscores; /* those in the names of tips may stand for blanks */
    int from_folder; /* read a folder as it stands: nothing is sorted or split */
    int reencode;    /* keep what the attributes say about the original file */
    const char *written;
    moxi_writer_options options;
    moxi_writer *w;

    /* `moxi add`: how many the file has, and their names */
    int adding;
    const char *old_path;
    size_t subjects; /* the axis that --subjects is for */
    idset old_mats;
    uint32_t n_old_trees, n_old_hiers;
    const char **citations, **inputs; /* what the command line says about the step; NULL: nothing */
    size_t n_citations, cap_citations, n_inputs, cap_inputs;
    const char *environment;
    double *duration;
} builder;

/* Runs a function of the writer. */
#define W(b, expr)                                                                           \
    do {                                                                                     \
        if ((expr) != MOXI_OK) die("cannot build the file: %s", moxi_writer_errmsg((b)->w)); \
    } while (0)

void builder_init(builder *b);
char *keep(builder *b, const char *s, size_t n);
#define KEEP(b, s) keep((b), (s), strlen(s))

/* ---- build.c --------------------------------------------------------------- */

/* The number of the axis, or n_axes when there is none. */
size_t find_axis(const builder *b, const char *name, size_t len);
/* Adds an axis unless it exists. */
size_t add_axis(builder *b, const char *name, int is_feature);
size_t find_matrix(const builder *b, const char *name, size_t len);
/* Adds a matrix over two axes; the name must be new. */
matrix *add_matrix(builder *b, const char *name, const char *path, size_t row_axis, size_t col_axis);
tree *add_tree(builder *b, size_t axis_no, const char *name, const char *path);
hierarchy *add_hierarchy(builder *b, size_t axis_no, const char *name);
void add_level(hierarchy *h, const char *level, const char *confidence);

/* A file that names entries of an axis, for --strict and for messages; its number. */
size_t new_source(builder *b, const char *path, size_t axis_no);
/* Adds an identifier that a file names, once per file. With is_new 0 it must
 * be on the axis already. */
uint32_t name_entry(builder *b, size_t source_no, const char *id, uint64_t line, int is_new);
/* Adds a cell of a table; the tag is one of V_MISSING and the like. */
void add_cell(matrix *m, uint32_t row, uint32_t col, uint8_t tag, uint64_t bits);

/* Reading files. The matrices come before the metadata of their sides. */
void read_matrix(builder *b, matrix *m);
void read_axis_fields(builder *b, const char *path, size_t axis_no);
void read_side_fields(builder *b, const char *path, matrix *m, int which);
void read_history(builder *b, const char *path);

/* Begins `moxi add`: takes the file, so that nobody else writes it meanwhile, and learns what
 * it has. */
void open_old(builder *b, const char *path);
/* Writes everything to a file, or for `-` to standard output, once it is complete
 * and has been checked. */
void build_file(builder *b, const char *path);
/* The record number of the owner of an attribute; dies when there is none. */
void find_owner(const builder *b, const owner *o, const char *path, uint64_t line, uint8_t *type, uint32_t *no);

/* ---- attrs.c --------------------------------------------------------------- */

/* Reads the name of an owner, such as field/sample/age. With bare 0, text
 * that names none leaves *p alone and gives the file. */
void read_owner(builder *b, const char **p, owner *o, int bare, const char *path, uint64_t line);
/* [OWNER/]KEY[[]][(TYPE)]=VALUE from the command line. */
void attr_option(builder *b, const char *text);
/* A text attribute of the file with an option of its own. */
void attr_text(builder *b, const char *option, const char *key, const char *value);
/* The same for an axis; of the file when axis_name is NULL. */
void attr_axis_text(builder *b, const char *option, const char *axis_name, const char *key, const char *value);
/* [OWNER/]COLUMN=TYPE from the command line. */
void type_option(builder *b, const char *text);
void read_attrs_table(builder *b, const char *path, int sep, int quotes);
void write_attrs(builder *b);

/* ---- keys.c ---------------------------------------------------------------- */

/* Makes field `no` of an axis of the file that is added to a ref to the axis `to`. */
void link_old(builder *b, size_t axis_no, size_t no, size_t to);

/* The axis of the subjects: the one that the subjects of the file that is added to are on, or
 * with_columns a column that `subject_key` names, or else the one called `subject`, unless it
 * is that of the samples or of features. n_axes when there is none. *several is set when these
 * are not one axis. */
size_t axis_of_subjects(builder *b, int with_columns, int *several);

/* Gives the columns that the structural keys name their types, and makes an axis of
 * subjects when there is none. Columns of subjects that the file has as text become refs when
 * the axis of the subjects is new. */
void apply_keys(builder *b);
/* The types of the columns of the history with registered names (attrs.c). */
void apply_history(builder *b);

/* ---- folder.c -------------------------------------------------------------- */

void read_folder(builder *b, const char *dir);

/* ---- biom.c ---------------------------------------------------------------- */

int is_json(const char *path);
/* Reads a BIOM table in JSON as a matrix, with the metadata that it has. */
void read_biom(builder *b, matrix *m);

/* ---- matrix.c -------------------------------------------------------------- */

void write_matrix(builder *b, matrix *m);

#endif
