/*
 * moxi_biom.h - BIOM tables to and from moxi, for programs that want them.
 *
 * An optional part of the library: moxi_biom.c next to moxi.c, on top of the functions
 * in moxi.h and nothing else. It follows the same rules: plain C99, no global state,
 * the caller's allocator and output, a status for each call and never an abort. It
 * needs the writer of moxi.c.
 *
 * It reads and writes the two forms of BIOM that are text:
 *
 *   MOXI_BIOM_TABLE   the classic table, which `biom convert --to-tsv` writes: features in
 *                     rows, samples in columns, separated by tabs, below a line that
 *                     begins with #OTU ID. The last column can be a taxonomy
 *   MOXI_BIOM_JSON    BIOM 1.0: https://biom-format.org/documentation/format_versions/biom-1.0.html
 *
 * BIOM 2.x is HDF5 and is not read. Such a file is recognised, and the message says how to
 * convert it.
 *
 * What becomes of what, in both directions:
 *
 *   BIOM                            moxi
 *   the table                       a matrix of samples by features
 *   ids of rows and columns         the identifiers of the axes
 *   metadata of rows and columns    fields of the axes. Numbers, booleans and text keep
 *                                   their kind, and lists of them are lists. A mixture
 *                                   of these becomes text, and anything else (objects,
 *                                   lists of lists) is kept as its JSON text
 *   the metadata `taxonomy`         the hierarchy `taxonomy` and a field for each level
 *   id, comment                     the file attributes `identifier` and `comment`
 *   type                            `feature_type` of the axis of the features, where it
 *                                   says more than "OTU table"
 *   matrix_element_type             whether the numbers are integers
 *
 * What BIOM cannot hold is left out: everything about other matrices and axes, trees,
 * other hierarchies as such, the history, attributes but for those above, levels and order
 * of enums (their text is written), reasons for missing values, and entries of an axis that
 * the matrix does not cover. Dates are written as text, a ref as the identifier that it
 * stands for. Of a BIOM file, `generated_by` and `date` are not kept: they are about that
 * file, as file_writer and file_written are about a moxi file.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef MOXI_BIOM_H
#define MOXI_BIOM_H

#include "moxi.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { MOXI_BIOM_TABLE = 1, MOXI_BIOM_JSON = 2 };

/* Set all members to zero first; that is the default of each. */
typedef struct moxi_biom_options {
    moxi_allocator allocator;
    /* Optional buffer that receives a message when a function fails. */
    char *errbuf;
    size_t errbuf_size;
    /* MOXI_BIOM_TABLE or MOXI_BIOM_JSON. 0: moxi_read_biom finds out from the text, and
     * moxi_write_biom writes JSON. */
    int form;

    /* ---- for moxi_read_biom */

    /* The names of the matrix and of the axis of its features: "counts" and "features". */
    const char *matrix_name, *feature_axis;
    /* What to store the cells as, as in moxi_values. With 0, they are integers when JSON says
     * so in matrix_element_type, and in a table when no cell has a decimal point or an
     * exponent. `biom convert` writes counts as 5.0, and as "float": MOXI_INTEGER makes
     * integers of them, and fails with MOXI_E_RANGE when one is not whole. */
    uint8_t store;
    /* The metadata that holds the lineages. NULL: what is called `taxonomy`, or else the first
     * that is called `taxon`, `lineage`, `ConsensusLineage` or `classification`, in any case; in
     * JSON only when all of its values are texts or lists of names, and in a table only when it is
     * the last column. "": none, so that they become an ordinary field. */
    const char *taxonomy;
    /* Names for the levels of the taxonomy, separated by commas; see moxi_split_lineages. */
    const char *ranks;
    /* Two columns of metadata in JSON can have names that differ only by letter case, which fields
     * cannot, and one can be called like a level of the taxonomy. The field is then called NAME_1, or
     * by the next number that is free. Optional: is called for each of them. */
    void (*renamed)(void *ctx, moxi_str column, moxi_str field);
    void *renamed_ctx;

    /* ---- for moxi_write_biom */

    /* Non-zero: names of taxa without rank prefixes. Otherwise they have them ("g__") when
     * every level has the name of a rank. */
    int plain_taxa;
    /* What JSON says in generated_by and date. NULL: "moxi-c VERSION", and the current time. */
    const char *generated_by;
    const int64_t *date; /* microseconds since 1970-01-01T00:00:00Z */
} moxi_biom_options;

/* Reads a BIOM table into a writer that has nothing yet, of a file or of a dataset in
 * memory. Afterwards the samples are axis 0, the features axis 1 and the table matrix 0, and
 * the caller can add more. The text is not needed after the call. options may be NULL.
 *
 * MOXI_E_FORMAT when the text is not a BIOM table, MOXI_E_UNSUPPORTED for HDF5 and for a
 * table of text ("unicode"), MOXI_E_RANGE when a number cannot be kept as it is. After a
 * failure the writer can only be closed. Repeated identifiers are found by
 * moxi_validate, or the option `validate` of the writer. */
int moxi_read_biom(const void *text, size_t size, const moxi_biom_options *options, moxi_writer *writer);

/* Writes a matrix of samples by features, or of features by samples, as a BIOM table.
 * options may be NULL. Missing cells are written as null in JSON, which this library reads
 * and others may not, and as NA in a table. MOXI_E_ARG when the matrix has another shape, or
 * an identifier cannot stand in a table. */
int moxi_write_biom(moxi_file *file, uint32_t matrix, const moxi_biom_options *options, const moxi_sink *sink);

/* ---- lineages -------------------------------------------------------------- */

/* Lineages such as "k__Bacteria; p__Firmicutes", taken apart. For each name between
 * semicolons:
 *   1. Outer blanks are dropped.
 *   2. A rank prefix is dropped: one of d__ k__ p__ c__ o__ f__ g__ s__ sh__ t__ (lower
 *      case), or D_<number>__ as in older SILVA releases.
 *   3. What is left is a missing value when it is empty or, in any case, one of NA,
 *      unclassified, unassigned, unidentified, unknown, ambiguous_taxa. Names that only
 *      contain such a word, such as "uncultured bacterium", are kept.
 * Which level a name belongs to:
 *   - When every name has a letter prefix, and each lineage has its prefixes in order of rank
 *     without repeats, the prefix decides. The levels are the ranks that occur, so
 *     "k__A; g__B" leaves the ranks in between missing.
 *   - Otherwise the position decides. The levels are then called after their prefixes when
 *     every position has one kind of prefix; Kingdom to Species when there are exactly
 *     seven; and Rank1 to RankN otherwise.
 *   - Names given with `ranks`, separated by commas, replace all this: position decides. */
typedef struct moxi_lineages {
    uint32_t n_levels;
    uint64_t n;
    moxi_str *names;  /* one for each level */
    moxi_str *values; /* level l of lineage i is values[l * n + i]; ptr NULL: missing */
    void *own_[2];    /* private */
} moxi_lineages;

/* text has n lineages; ptr NULL is none. The names and values point into text and ranks,
 * which must stay. moxi_free_lineages frees the rest. allocator, ranks and errbuf may be
 * NULL. MOXI_E_ARG when ranks are empty or too few, MOXI_E_LIMIT for more than 255 levels. */
int moxi_split_lineages(const moxi_allocator *allocator, const moxi_str *text, uint64_t n, const char *ranks,
                        moxi_lineages *out, char *errbuf, size_t errbuf_size);
void moxi_free_lineages(const moxi_allocator *allocator, moxi_lineages *lineages);

/* A single name without its prefix and outer blanks; ptr NULL when it is a placeholder. */
moxi_str moxi_clean_taxon(moxi_str name);
/* The letters of the prefix for a level of this name, such as "g" for Genus, or NULL. */
const char *moxi_rank_letters(const char *name, size_t name_len);
/* Is this a usual name for a column of lineages? */
int moxi_is_lineage_name(const char *name, size_t name_len);

#ifdef __cplusplus
}
#endif

#endif /* MOXI_BIOM_H */
