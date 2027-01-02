/*
 * build.h - a dataset that is being put together from text.
 *
 * create.c turns the actions of `moxi create` and `moxi add` into calls of the functions below,
 * from left to right, and folder.c does the same for the list of a folder. build.c and
 * attrs.c hold the functions.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef MOXI_CLI_BUILD_H
#define MOXI_CLI_BUILD_H

#include "cli.h"

/* --tag KEY [VALUE]: an attribute of all that an action adds. */
typedef struct tag {
    const char *key, *value; /* value NULL: true */
} tag;
typedef struct tag_list {
    tag *t;
    size_t n, cap;
} tag_list;

/* A column of a table of metadata. */
typedef struct column {
    const char *name, *path;
    const char *in_file; /* its name there, which options of its action use: without --prefix, the same */
    cell *cells;     /* one per row of its file */
    uint32_t *entry; /* what each row is about; shared by the columns of a file */
    size_t n;
    vtype type;
    int declared;    /* the type was given in this program's own notation */
    int is_level;    /* a level of a hierarchy: text, and never empty */
    int is_taxon;    /* --clean-names: placeholders are missing */
    int refs;        /* text that matches an axis becomes a ref by itself (refs.c) */
    int is_first;    /* the first column of a table of results, which may be no more than identifiers */
    const char *prefix; /* --prefix, or NULL */
    const tag_list *tags;
    size_t line;     /* what the action says, a number in said[] */
    size_t folder;   /* which folder of --from has it, from 1 on; 0: none */
} column;

/* A field of the file that is added to. */
enum { OLD_OTHER = 0, OLD_TEXT, OLD_ENUM, OLD_REF };
typedef struct old_field {
    int kind;
    size_t to;     /* OLD_REF: the axis */
    int is_linked; /* it was text, and becomes a ref in this step */
    int is_level;  /* of a hierarchy: it stays text */
} old_field;

/* The fields of one owner. */
typedef struct fieldset {
    column *cols;
    size_t n, cap;
    idset names;      /* those of the file that is added to, and once written all: the names, */
    uint32_t *number; /* and the number of each field */
    size_t cap_number;
    old_field *old;   /* the fields that the file has, by their places in names */
    size_t n_old, cap_old;
} fieldset;

typedef struct axis {
    const char *name;
    int is_feature;
    int becomes_feature; /* the file has it without the flag */
    idset ids;
    fieldset fields;
    int is_old;  /* the file that is added to has it */
    int no_refs; /* --no-refs: no field of the file becomes a ref to it */
    /* Axes that are not looked at when something is searched for its identifiers; see is_candidate(). */
    int is_rows;      /* a table of results whose identifiers are the numbers of its rows */
    int is_echo;      /* one whose identifiers are its first column, which may be those of another axis */
    int is_shadow;    /* an axis of the file, of which the same is known */
    size_t line;      /* what the action that made it says, a number in said[] */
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
    int as_is;     /* it comes from a folder: keep the order of the table, if it has one, and its numbers */
    int is_long;   /* a table of row, column and value, whose order is that of the axes */
    /* how to store it; 0 and -1 leave the choice to the program */
    uint8_t type, layout, implicit;
    int integers; /* without a type: the narrowest integer type */
    int symmetric;
    int store_true;       /* list the values of a sparse bool matrix although all are true */
    uint64_t *chunk_rows; /* rows of each chunk */
    size_t n_chunk_rows;
    int any_real, any_fraction; /* a cell has a point or an exponent; one is not whole */
    /* the cells that are not zero, by the rows and columns of the table */
    uint32_t *row, *col;
    uint64_t *bits;
    uint8_t *tag;
    size_t n, cap_row, cap_col, cap_bits, cap_tag;
} matrix;

/* A matrix of the file that is added to. */
typedef struct old_matrix {
    size_t axis[2];
    fieldset fields[2];
} old_matrix;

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
    moxi_newick t;
    int how; /* --prune and --underscores-as-blanks, as in moxi.h */
} tree;

typedef struct hierarchy {
    size_t axis;
    const char *name;
    const char **level, **confidence; /* names of fields; NULL = no confidence */
    size_t n, cap_level, cap_confidence;
} hierarchy;

/* A tree or a hierarchy of the file that is added to. */
typedef struct on_axis {
    size_t axis;
    const char *name;
} on_axis;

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
} attribute;

/* What an action says with --verbose. The lines come out together, since the refs that they name are
 * settled at the end of the command. */
typedef struct said_line {
    const char *path;
    strbuf text;
    int n_refs;
} said_line;

/* Something that an action with --tag has added, other than a field. */
typedef struct tagged {
    owner own;
    const tag_list *tags;
} tagged;

typedef struct builder {
    const char *command; /* that was run, for messages: `create` or `add` */
    axis *axes; /* the first is the one of the samples */
    size_t n_axes, cap_axes;
    int have_samples; /* an action has said what the samples are, or the file has */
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
    arena mem;

    /* how the action that runs reads its files */
    int sep, quotes, node_labels, prune, keep_nan;
    int underscores; /* those in the names of tips may stand for blanks */
    const char *text; /* NULL, or what its file holds, when that has been read already */
    size_t text_n;
    const char *not_number; /* what else to say about a cell that is not a number, or NULL */
    const char *prefix;     /* of a folder's fields, or NULL */
    size_t folder;          /* the number of the folder that is being read, from 1 on, or 0 */
    const tag_list *tags;   /* --tag of the action, or NULL */
    tagged *tagged;
    size_t n_tagged, cap_tagged;

    int verbose;
    int strict;
    int reencode;    /* keep what the attributes say about the original file */
    const char *written;
    moxi_writer_options options;
    moxi_writer *w;

    /* `moxi add`: what the file has */
    int adding;
    const char *old_path;
    idset old_mats; /* names */
    old_matrix *old_mat;
    on_axis *old_trees, *old_hiers;
    size_t n_old_trees, n_old_hiers;

    said_line *said;
    size_t n_said, cap_said;
    strbuf notes; /* what --verbose prints when the file is there */

    /* the step for the history: what the actions did, as JSON, and what the options say */
    strbuf log;
    int want_step;
    const char **citations, **inputs; /* NULL: nothing is known */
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

/* The number of the axis, or n_axes when there is none. `sample`, `samples`, `Samples` and the like
 * are the axis of the samples. */
size_t find_axis(const builder *b, const char *name, size_t len);
/* Adds an axis; the name must be new. One that means the samples makes those, and they must not be
 * there yet. */
size_t add_axis(builder *b, const char *name, int is_feature);
/* The number of a new matrix, or n_mats when there is none. */
size_t find_matrix(const builder *b, const char *name, size_t len);
/* Adds a matrix without axes; the name must be new. */
matrix *add_matrix(builder *b, const char *name, const char *path);
tree *add_tree(builder *b, size_t axis_no, const char *name, const char *path);
hierarchy *add_hierarchy(builder *b, size_t axis_no, const char *name);
void add_level(hierarchy *h, const char *level, const char *confidence);
/* Is there such a matrix, in the file that is added to or from this command? */
int has_matrix(const builder *b, const char *name);
/* The axis, matrix, tree or hierarchy of exactly this name. Returns 0 when there is none. */
int find_object(const builder *b, const char *name, owner *out);
/* The names of axes, matrices, trees and hierarchies are one set, in which letter case does not count.
 * Is this name still free? When it is not, why gets a text such as "there is a matrix `x` already". */
int name_is_free(const builder *b, const char *name, strbuf *why);
/* The first of WORD1, WORD2, ... that is free. */
const char *free_name(builder *b, const char *word);
/* The column of that name, new ones only, or NULL. Columns of reasons are no fields. */
column *find_column(const fieldset *f, const char *name);
/* Is there a field of that name, new or old? */
int has_field(const fieldset *f, const char *name);
/* Or one whose name differs from it only by letter case, or not at all? Returns that name, or NULL. */
const char *field_like(const fieldset *f, const char *name);

/* The identifiers of one side of a table, with their lines. */
typedef struct labels {
    const char **id;
    uint64_t *line;
    size_t n, cap, cap_line;
} labels;
void add_label(builder *b, labels *l, const char *id, uint64_t line);
/* How many of them are on the axis. */
size_t count_known(const builder *b, const labels *l, size_t axis_no);

/* A table of metadata before it is known whose it is. */
typedef struct frame {
    const char *path, *prefix;
    column *col;
    size_t n_col;
    labels ids;
    size_t n_levels; /* the first columns are so many levels of a hierarchy, which comes with the table */
} frame;
/* The first column is the identifiers; for a history, the numbers of the steps; and for results it is
 * a column, too. */
enum { FRAME_FIELDS = 0, FRAME_HISTORY, FRAME_RESULTS };
void read_frame(builder *b, const char *path, int what, frame *f);
/* A name with a text before it, which can be NULL. */
const char *with_prefix(builder *b, const char *prefix, const char *name);
/* --prefix: puts a text before the names of the columns. */
void prefix_frame(builder *b, frame *f, const char *prefix);
/* The identifiers of the rows and the columns of a table, and nothing else. */
void read_labels(builder *b, const char *path, labels ids[2]);
/* Gives a column another name, with a warning, when a field of the owner or another column of the table
 * has its name: the first of NAME_1, NAME_2, ... that is free. owner is how the warning calls the
 * owner. */
void free_columns(builder *b, frame *f, const fieldset *owned, const char *owner);
/* The name that a field of the folder that is being read has got, which may be another than it has there. */
const char *folder_field(builder *b, const fieldset *f, const char *name);
/* Gives the columns of a table to an axis. With is_new, the identifiers are added to it, and
 * otherwise they must be there. */
void bind_frame(builder *b, frame *f, size_t axis_no, int is_new);
/* Or to the rows (which 0) or columns (1) of a new matrix. */
void bind_side_frame(builder *b, frame *f, matrix *m, int which);
void read_history(builder *b, frame *f);
/* Splits a column of whole lineages into the levels of a hierarchy. ranks are names for the levels, or
 * NULL. With `lenient` the lineages are left out, with a warning, when the axis has a field with the
 * name of a level already. Returns 0 when there is no such column. */
int split_taxonomy(builder *b, frame *f, size_t axis_no, char *const *ranks, int n_ranks, int lenient);

/* Adds a cell of a table; the tag is one of V_MISSING and the like. */
void add_cell(matrix *m, uint32_t row, uint32_t col, uint8_t tag, uint64_t bits);
/* Reads a table of numbers: the cells, and the identifiers of its rows (ids[0]) and columns. When
 * lineage is not NULL, a last column of lineages becomes the column of that frame. */
void read_numbers(builder *b, matrix *m, labels ids[2], frame *lineage);
/* The same for a table of three columns: row, column and value. What it does not list is zero, or missing
 * when that is what the matrix says of such cells. */
void read_long(builder *b, matrix *m, labels ids[2]);
/* Exchanges the rows and the columns. */
void turn_matrix(matrix *m);
/* Says what the rows (which 0) or columns (1) of a matrix are. */
void bind_side(builder *b, matrix *m, int which, const labels *l, size_t axis_no, int is_new);

/* Reads a tree and matches its tips to the axis. Returns the number of tips that are on it. */
size_t open_tree(builder *b, tree *r);
/* The same in two steps: the axis may depend on the tips. */
void load_tree(builder *b, tree *r);
size_t match_tree(builder *b, tree *r);

/* Begins `moxi add`: takes the file, so that nobody else writes it meanwhile, and learns what
 * it has. */
void open_old(builder *b, const char *path);
/* Writes everything to a file, or for `-` to standard output, once it is complete
 * and has been checked. */
void build_file(builder *b, const char *path);
/* The record number of the owner of an attribute; dies when there is none. */
void find_owner(const builder *b, const owner *o, const char *path, uint64_t line, uint8_t *type, uint32_t *no);

/* Does the file that is added to have the owner of an attribute? */
int owner_is_old(const builder *b, const owner *o);

/* What an action did, for the history: put_json writes a string, and begin and end stand around one
 * action. */
void put_json(strbuf *to, const char *s);
void log_begin(builder *b, const char *action, const char *value);
void log_put(builder *b, const char *key, const char *value);
void log_list(builder *b, const char *key, const char *const *values, size_t n);
void log_end(builder *b);
/* An argument as the shell needs it. */
void put_argument(strbuf *to, const char *s);

/* ---- refs.c ---------------------------------------------------------------- */

/* Is this axis looked at when identifiers are searched for the axis that they are on? */
int is_candidate(const builder *b, size_t axis_no);
/* Does the axis say of its entries which samples they belong to, or will it at the end? */
int refers_to_samples(const builder *b, size_t axis_no);
/* A line that the action prints, which is known before its columns and axes are added. */
void say(builder *b, const char *path, const strbuf *line);
void print_said(builder *b);
/* At the end of a command: makes the refs that the text of fields asks for, and checks all. */
void settle_refs(builder *b, const char *file);
/* A field of the file becomes a ref to the axis `to`. */
void link_old(fieldset *f, size_t no, size_t to);

/* ---- attrs.c --------------------------------------------------------------- */

/* The thing that `--on NAME`, `--on OWNER FIELD` or `--on-history FIELD` means. */
owner find_target(builder *b, const char *option, char *const *value, int n);
/* --attr KEY VALUE...; type is NULL without --as. */
void attr_action(builder *b, const owner *o, char *const *value, int n, const vtype *type, int sequence);
/* --tag: a text, or true when the value is NULL. An attribute that --attr gave stays. */
void attr_tag(builder *b, const owner *o, const tag *t);
/* A text attribute of the file, or one more value of it when it is a sequence. */
void attr_text(builder *b, const char *option, const char *key, const char *value);
/* Reads the attributes of a folder, which has only a part of its file when `part` is set: what the rest has
 * is left out then. */
void read_attrs_table(builder *b, const char *path, int part);
void write_attrs(builder *b);
/* The types of the columns of the history with registered names. */
void apply_history(builder *b);

/* ---- folder.c -------------------------------------------------------------- */

/* Is there a moxi.tsv in this folder? */
int is_folder(const char *path);
/* Reads a folder. What the dataset has already is completed, and never changed. */
void read_folder(builder *b, const char *dir);

/* ---- biom.c ---------------------------------------------------------------- */

int is_json(const char *path);
/* Reads a BIOM table in JSON: the cells, with features in rows; and the metadata of the samples
 * (meta[0]) and the features, with their identifiers. */
void read_biom(builder *b, matrix *m, frame meta[2]);
/* Takes over the attributes of the table that read_biom has read. */
void biom_attributes(builder *b, size_t feature_axis);

/* ---- matrix.c -------------------------------------------------------------- */

void write_matrix(builder *b, matrix *m);

#endif
