/*
 * moxi_example - write a small, fully featured moxi file.
 *
 * A test tool: the file it writes is read by the independent Python
 * implementation to check that the C writer follows the specification.
 *
 * usage: moxi_example OUT [--none]
 */
#include "moxi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OK(expr)                                                                         \
    do {                                                                                 \
        int rc_ = (expr);                                                                \
        if (rc_ != MOXI_OK) {                                                            \
            fprintf(stderr, "moxi_example: %s failed: %s: %s\n", #expr, moxi_strerror(rc_), moxi_writer_errmsg(w)); \
            return 1;                                                                    \
        }                                                                                \
    } while (0)

static moxi_writer *w;

static int str_attr(uint8_t owner_type, uint32_t owner, const char *key, const char *value)
{
    uint32_t a;
    int rc = moxi_add_strings(w, &value, NULL, 1, &a);
    if (rc != MOXI_OK) return rc;
    return moxi_add_attr(w, owner_type, owner, key, strlen(key), a, 1);
}

static moxi_values numbers(const void *data, uint8_t type, const uint8_t *validity)
{
    moxi_values v;
    memset(&v, 0, sizeof v);
    v.data = data;
    v.type = type;
    v.validity = validity;
    return v;
}

static int add_numbers(const void *data, uint8_t type, uint64_t n, const uint8_t *validity, uint32_t *array_no)
{
    moxi_values v = numbers(data, type, validity);
    return moxi_add_values(w, &v, n, MOXI_L_NONE, 0, array_no);
}

static int add_codes(const uint32_t *codes, uint64_t n, const uint8_t *validity, uint32_t levels, int ordered, uint32_t *array_no)
{
    moxi_values v = numbers(codes, MOXI_UINT32, validity);
    return moxi_add_enum(w, &v, n, levels, ordered, array_no);
}

/* A matrix of doubles, row by row. `store` is 0 or MOXI_INTEGER. */
static int add_matrix(const moxi_matrix_spec *spec, const double *cells, const uint8_t *validity, uint8_t store, uint32_t *matrix_no)
{
    moxi_cells c;
    memset(&c, 0, sizeof c);
    c.values = numbers(cells, MOXI_FLOAT64, validity);
    c.values.store = store;
    return moxi_write_matrix(w, spec, &c, matrix_no);
}

/* On every way out: a file that is not finished is removed. */
static void close_writer(void)
{
    moxi_writer_close(w);
    w = NULL;
}

int main(int argc, char **argv)
{
    enum { NS = 6, NF = 5, NC = 2 };
    static const char *const samples[NS] = {"s1", "s2", "s3", "s4", "s5", ("s\xC3\xA9" "6")};
    static const char *const features[NF] = {"asv1", "asv2", "asv3", "asv4", "asv5"};
    static const char *const comps[NC] = {"PC1", "PC2"};
    static const double counts[NS * NF] = {0, 5, 0, 0, 0, 7, 0, 0, 300, 0, 0, 0, 0, 0, 0,
                                           1, 0, 70000, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 9};
    static const double intensity[4 * NF] = {1.5, 0, 2.25, -0.75, 1e300, 0.1, 0.2, 0.3, 0.4, 0.5,
                                             0, 0, 0, 0, 0, 3, 1e-300, 7, 8, 9};
    static const uint8_t intensity_valid[3] = {0xFB, 0xFF, 0x0F}; /* cell 2 missing */
    static const double coords[NS * NC] = {0.5, -1.25, 0.25, 2, -3, 0.125, 1, 1, -0.5, 0, 0.75, -2};
    double dist[NS * NS];
    char err[256] = "";
    moxi_writer_options wo;
    moxi_matrix_spec ms;
    moxi_tree_spec ts;
    moxi_array_spec as;
    uint32_t a, lv, sample_axis, feature_axis, comp_axis, f_k, f_p, f_conf, f_age, mat, hier, tree, map;
    int i, j;

    if (argc < 2) {
        fprintf(stderr, "usage: moxi_example OUT [--none]\n");
        return 2;
    }
    moxi_writer_options_init(&wo);
    wo.chunk_entries = 12; /* small, so that matrices have several chunks */
    if (argc > 2 && strcmp(argv[2], "--none") == 0) wo.codec = MOXI_CODEC_NONE;
    wo.errbuf = err;
    wo.errbuf_size = sizeof err;
    if (moxi_writer_open_path(argv[1], &wo, &w) != MOXI_OK) {
        fprintf(stderr, "moxi_example: %s\n", err);
        return 1;
    }
    atexit(close_writer);

    OK(moxi_add_strings(w, samples, NULL, NS, &a));
    OK(moxi_add_axis(w, "sample", 6, MOXI_ROLE_SAMPLE, a, &sample_axis));
    OK(moxi_add_strings(w, features, NULL, NF, &a));
    OK(moxi_add_axis(w, "asv", 3, MOXI_ROLE_FEATURE, a, &feature_axis));
    OK(moxi_add_strings(w, comps, NULL, NC, &a));
    OK(moxi_add_axis(w, "pcoa component", 14, MOXI_ROLE_OTHER, a, &comp_axis));

    /* feature fields and a hierarchy with a confidence field */
    {
        static const char *const kingdom[NF] = {"Bacteria", "Bacteria", "Archaea", NULL, "Bacteria"};
        static const char *const phylum[NF] = {"Firmicutes", "Bacteroidota", NULL, NULL, "Firmicutes"};
        static const double conf[NF] = {0.99, 0.5, 0.25, 0, 1.0};
        static const uint8_t conf_valid[1] = {0x17};
        static const char *const seq[NF] = {"ACGT", "ACGA", "TTGA", "GGCC", "ACGT"};
        uint32_t fields[2], cf[2];
        OK(moxi_add_strings(w, kingdom, NULL, NF, &a));
        OK(moxi_add_field(w, MOXI_OWNER_AXIS, feature_axis, "Kingdom", 7, a, MOXI_NONE, &f_k));
        OK(moxi_add_strings(w, phylum, NULL, NF, &a));
        OK(moxi_add_field(w, MOXI_OWNER_AXIS, feature_axis, "Phylum", 6, a, MOXI_NONE, &f_p));
        OK(add_numbers(conf, MOXI_FLOAT64, NF, conf_valid, &a));
        OK(moxi_add_field(w, MOXI_OWNER_AXIS, feature_axis, "Kingdom confidence", 18, a, MOXI_NONE, &f_conf));
        OK(moxi_add_strings(w, seq, NULL, NF, &a));
        OK(moxi_add_field(w, MOXI_OWNER_AXIS, feature_axis, "sequence", 8, a, MOXI_NONE, NULL));
        fields[0] = f_k;
        fields[1] = f_p;
        cf[0] = f_conf;
        cf[1] = MOXI_NONE;
        OK(moxi_add_hierarchy(w, "taxonomy", 8, feature_axis, fields, cf, 2, &hier));
        OK(str_attr(MOXI_OWNER_HIERARCHY, hier, "source", "SILVA"));
        OK(str_attr(MOXI_OWNER_HIERARCHY, hier, "version", "138.1"));
    }

    /* sample fields of every kind, one with reasons for its missing values */
    {
        static const int64_t age[NS] = {34, 61, 0, 250, 47, 0};
        static const uint8_t age_valid[1] = {0x1B};
        static const char *const reasons[2] = {"not_collected", "restricted_access"};
        static const uint32_t reason_codes[NS] = {0, 0, 0, 0, 0, 1};
        static const uint8_t reason_valid[1] = {0x24};
        static const char *const sites[3] = {"gut", "skin", "oral"};
        static const uint32_t site_codes[NS] = {0, 1, 1, 0, 0, 0};
        static const uint8_t site_valid[1] = {0x1F};
        static const char *const note[NS] = {"first", "", NULL, "tab\tand \"quote\" and back\\slash", "\xE6\x97\xA5\xE6\x9C\xAC", "x"};
        static const int32_t dates[NS] = {-3653, 0, 19000, 20000, -1, 7};
        static const int64_t stamps[NS] = {-1, 0, 1700000000000000LL, 1, 2, 3};
        static const double ph[NS] = {6.5, 7.25, -0.0, 8, 5.125, 7};
        static const uint8_t flags[1] = {0x15};
        static const uint32_t partner[NS] = {1, 0, 3, 2, 5, 4};
        static const uint64_t list_off[NS + 1] = {0, 2, 2, 3, 3, 3, 6};
        static const uint8_t list_valid[1] = {0x37};
        static const char *const tags[6] = {"a", "b", "c", "d", "e", "f"};
        uint32_t r, tag_strings;
        OK(moxi_add_strings(w, reasons, NULL, 2, &lv));
        OK(add_codes(reason_codes, NS, reason_valid, lv, 0, &r));
        OK(add_numbers(age, MOXI_INT64, NS, age_valid, &a));
        OK(moxi_add_field(w, MOXI_OWNER_AXIS, sample_axis, "age", 3, a, r, &f_age));
        OK(str_attr(MOXI_OWNER_FIELD, f_age, "unit", "years"));
        OK(moxi_add_strings(w, sites, NULL, 3, &lv));
        OK(add_codes(site_codes, NS, site_valid, lv, 1, &a));
        OK(moxi_add_field(w, MOXI_OWNER_AXIS, sample_axis, "body site", 9, a, MOXI_NONE, NULL));
        OK(moxi_add_strings(w, note, NULL, NS, &a));
        OK(moxi_add_field(w, MOXI_OWNER_AXIS, sample_axis, "note", 4, a, MOXI_NONE, NULL));
        memset(&as, 0, sizeof as);
        as.child_array = MOXI_NONE;
        as.length = NS;
        as.type = MOXI_INT32;
        as.logical = MOXI_L_DATE;
        as.data = dates;
        OK(moxi_add_array(w, &as, &a));
        OK(moxi_add_field(w, MOXI_OWNER_AXIS, sample_axis, "collection_date", 15, a, MOXI_NONE, NULL));
        as.type = MOXI_INT64;
        as.logical = MOXI_L_DATETIME;
        as.data = stamps;
        OK(moxi_add_array(w, &as, &a));
        OK(moxi_add_field(w, MOXI_OWNER_AXIS, sample_axis, "sequenced", 9, a, MOXI_NONE, NULL));
        OK(add_numbers(ph, MOXI_FLOAT64, NS, NULL, &a));
        OK(moxi_add_field(w, MOXI_OWNER_AXIS, sample_axis, "pH", 2, a, MOXI_NONE, NULL));
        as.type = MOXI_BOOL;
        as.logical = MOXI_L_NONE;
        as.data = flags;
        OK(moxi_add_array(w, &as, &a));
        OK(moxi_add_field(w, MOXI_OWNER_AXIS, sample_axis, "is control", 10, a, MOXI_NONE, NULL));
        as.type = MOXI_UINT32;
        as.logical = MOXI_L_REF;
        as.logical_param = sample_axis;
        as.data = partner;
        OK(moxi_add_array(w, &as, &a));
        OK(moxi_add_field(w, MOXI_OWNER_AXIS, sample_axis, "paired sample", 13, a, MOXI_NONE, NULL));
        OK(moxi_add_strings(w, tags, NULL, 6, &tag_strings));
        memset(&as, 0, sizeof as);
        as.type = MOXI_LIST;
        as.child_array = tag_strings;
        as.length = NS;
        as.data = list_off;
        as.validity = list_valid;
        OK(moxi_add_array(w, &as, &a));
        OK(moxi_add_field(w, MOXI_OWNER_AXIS, sample_axis, "tags", 4, a, MOXI_NONE, NULL));
    }

    /* matrices */
    memset(&ms, 0, sizeof ms);
    ms.name = "counts";
    ms.name_len = 6;
    ms.row_axis = sample_axis;
    ms.col_axis = feature_axis;
    ms.row_map = MOXI_NONE;
    ms.col_map = MOXI_NONE;
    ms.n_rows = NS;
    ms.n_cols = NF;
    OK(add_matrix(&ms, counts, NULL, MOXI_INTEGER, &mat));
    OK(str_attr(MOXI_OWNER_MATRIX, mat, "value_type", "count"));
    {
        /* per-matrix sample fields */
        static const int64_t depth[NS] = {5, 307, 0, 70001, 2, 9};
        static const char *const run[NS] = {"r1", "r1", "r2", "r2", "r2", "r1"};
        OK(add_numbers(depth, MOXI_INT64, NS, NULL, &a));
        OK(moxi_add_field(w, MOXI_OWNER_MATRIX_ROWS, mat, "depth", 5, a, MOXI_NONE, NULL));
        OK(moxi_add_strings(w, run, NULL, NS, &a));
        OK(moxi_add_field(w, MOXI_OWNER_MATRIX_ROWS, mat, "run", 3, a, MOXI_NONE, NULL));
    }
    {
        /* a matrix that covers four of the six samples, out of order */
        static const uint32_t rows[4] = {4, 0, 5, 2};
        memset(&as, 0, sizeof as);
        as.type = MOXI_UINT32;
        as.child_array = MOXI_NONE;
        as.length = 4;
        as.data = rows;
        OK(moxi_add_array(w, &as, &map));
        ms.name = "intensity";
        ms.name_len = 9;
        ms.row_map = map;
        ms.n_rows = 4;
        OK(add_matrix(&ms, intensity, intensity_valid, 0, &mat));
        OK(str_attr(MOXI_OWNER_MATRIX, mat, "value_type", "intensity"));
        OK(str_attr(MOXI_OWNER_MATRIX, mat, "moxitest:note", "namespaced key"));
    }
    for (i = 0; i < NS; i++)
        for (j = 0; j < NS; j++) dist[i * NS + j] = i == j ? 0.0 : 0.125 * (i + 1) * (j + 1);
    ms.name = "bray";
    ms.name_len = 4;
    ms.col_axis = sample_axis;
    ms.row_map = MOXI_NONE;
    ms.n_rows = NS;
    ms.n_cols = NS;
    ms.symmetric = 1;
    OK(add_matrix(&ms, dist, NULL, 0, &mat));
    OK(str_attr(MOXI_OWNER_MATRIX, mat, "method", "bray_curtis"));
    ms.name = "pcoa";
    ms.name_len = 4;
    ms.col_axis = comp_axis;
    ms.n_cols = NC;
    ms.symmetric = 0;
    OK(add_matrix(&ms, coords, NULL, 0, &mat));

    /* a tree: ((asv1, asv2), asv3, asv5) with asv4 left out */
    {
        static const uint32_t parent[7] = {5, 5, 6, MOXI_NONE, 6, 6, MOXI_NONE};
        static const double length[7] = {0.1, 0.2, 0.3, 0, 0.4, 0.05, 0};
        static const uint8_t length_valid[1] = {0x3F};
        static const char *const labels[2] = {"0.87", NULL};
        static const double support[2] = {0.87, 0};
        static const uint8_t support_valid[1] = {0x01};
        memset(&as, 0, sizeof as);
        as.child_array = MOXI_NONE;
        memset(&ts, 0, sizeof ts);
        as.type = MOXI_UINT32;
        as.length = 7;
        as.data = parent;
        OK(moxi_add_array(w, &as, &ts.parent_array));
        as.type = MOXI_FLOAT64;
        as.data = length;
        as.validity = length_valid;
        OK(moxi_add_array(w, &as, &ts.length_array));
        OK(moxi_add_strings(w, labels, NULL, 2, &ts.label_array));
        as.length = 2;
        as.data = support;
        as.validity = support_valid;
        OK(moxi_add_array(w, &as, &ts.support_array));
        ts.name = "phylogeny";
        ts.name_len = 9;
        ts.axis = feature_axis;
        ts.rooted = 1;
        ts.n_nodes = 7;
        OK(moxi_add_tree(w, &ts, &tree));
        OK(str_attr(MOXI_OWNER_TREE, tree, "method", "fasttree"));
    }

    OK(moxi_set_file_written(w, 1767323045000000LL)); /* fixed, so that every run writes the same bytes */
    OK(str_attr(MOXI_OWNER_FILE, 0, "title", "moxi example"));
    OK(str_attr(MOXI_OWNER_FILE, 0, "identifier", "EXAMPLE-0001"));
    OK(str_attr(MOXI_OWNER_FILE, 0, "default", "counts"));
    OK(str_attr(MOXI_OWNER_FILE, 0, "data_license", "CC0-1.0"));
    {
        static const char *const owners[2] = {"A. Person", "B. Person"};
        static const char *const author[1] = {"C. Person"};
        OK(moxi_add_strings(w, owners, NULL, 2, &a));
        OK(moxi_add_attr(w, MOXI_OWNER_FILE, 0, "data_owner", 10, a, 0));
        OK(moxi_add_strings(w, author, NULL, 1, &a));
        OK(moxi_add_attr(w, MOXI_OWNER_FILE, 0, "file_author", 11, a, 0));
    }
    OK(str_attr(MOXI_OWNER_AXIS, feature_axis, "target_gene", "16S rRNA"));
    {
        static const char *const tools[2] = {"dada2", "moxi_example"};
        static const char *const versions[2] = {"1.30", MOXI_LIBRARY_VERSION};
        OK(moxi_add_strings(w, tools, NULL, 2, &a));
        OK(moxi_add_field(w, MOXI_OWNER_HISTORY, 0, "tool", 4, a, MOXI_NONE, NULL));
        OK(moxi_add_strings(w, versions, NULL, 2, &a));
        OK(moxi_add_field(w, MOXI_OWNER_HISTORY, 0, "version", 7, a, MOXI_NONE, NULL));
    }
    OK(moxi_writer_finish(w));
    close_writer();
    return 0;
}
