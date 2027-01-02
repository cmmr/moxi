/*
 * test_biom - BIOM tables to and from moxi (moxi_biom.c).
 *
 * moxi_biom.c is included, for the functions on numbers and dates that it keeps to itself.
 */
#include "../moxi_biom.c"

static int n_checks = 0, n_failed = 0;

#define CHECK(cond)                                                \
    do {                                                           \
        n_checks++;                                                \
        if (!(cond)) {                                             \
            n_failed++;                                            \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                          \
    } while (0)

static long heap_live = 0, heap_count = 0, heap_fail_at = -1;
static void *heap_alloc(void *ctx, size_t n)
{
    void *p;
    (void)ctx;
    if (heap_count++ == heap_fail_at) return NULL;
    p = malloc(n);
    if (p == NULL) exit(2);
    memset(p, 0xA5, n < 4096 ? n : 4096);
    heap_live++;
    return p;
}
static void heap_release(void *ctx, void *p)
{
    (void)ctx;
    heap_live--;
    free(p);
}

typedef struct text {
    char *p;
    size_t n, cap;
} text;
static int put_text(void *ctx, const void *p, size_t n)
{
    text *t = (text *)ctx;
    if (t->n + n + 1 > t->cap) {
        t->cap = (t->n + n + 1) * 2;
        t->p = (char *)realloc(t->p, t->cap);
        if (t->p == NULL) exit(2);
    }
    memcpy(t->p + t->n, p, n);
    t->n += n;
    t->p[t->n] = '\0';
    return 0;
}

static char message[300];

static moxi_biom_options defaults(void)
{
    static const int64_t when = 1700000000000000; /* 2023-11-14T22:13:20 */
    moxi_biom_options o;
    memset(&o, 0, sizeof o);
    o.allocator.alloc = heap_alloc;
    o.allocator.release = heap_release;
    o.errbuf = message;
    o.errbuf_size = sizeof message;
    o.generated_by = "test";
    o.date = &when;
    return o;
}

/* Reads a table into a dataset and validates that; NULL, with the status in *rc, when it is
 * refused. */
static moxi_file *read_n(const char *s, size_t n, const moxi_biom_options *o, int *rc)
{
    moxi_writer_options wo;
    moxi_writer *w = NULL;
    moxi_file *f = NULL;
    moxi_writer_options_init(&wo);
    wo.allocator = o->allocator;
    wo.validate = 1;
    message[0] = '\0';
    *rc = moxi_writer_open_dataset(&wo, &w);
    if (*rc != MOXI_OK) return NULL;
    *rc = moxi_read_biom(s, n, o, w);
    if (*rc == MOXI_OK) {
        *rc = moxi_writer_finish_dataset(w, &f);
        if (*rc != MOXI_OK) sprintf(message, "%.250s", moxi_writer_errmsg(w));
    }
    moxi_writer_close(w);
    return f;
}

static moxi_file *read_text(const char *s, const moxi_biom_options *o)
{
    int rc;
    moxi_file *f = read_n(s, strlen(s), o, &rc);
    if (rc != MOXI_OK) printf("  %s: %s\n", moxi_strerror(rc), message);
    CHECK(rc == MOXI_OK && f != NULL);
    return f;
}

static int written_as(moxi_file *f, const moxi_biom_options *o, const char *want)
{
    text t = {NULL, 0, 0};
    moxi_sink sink;
    int rc, same;
    sink.write = put_text;
    sink.ctx = &t;
    rc = moxi_write_biom(f, 0, o, &sink);
    same = rc == MOXI_OK && t.p != NULL && strcmp(t.p, want) == 0;
    if (!same) printf("  %s %s\n--- is\n%s\n--- should be\n%s\n", moxi_strerror(rc), message, t.p != NULL ? t.p : "", want);
    free(t.p);
    return same;
}

/* ---- numbers and dates --------------------------------------------------------- */

static uint32_t rng_state = 7;
static uint32_t rng(void) { return (rng_state = rng_state * 1664525u + 1013904223u) >> 4; }

static void test_numbers(void)
{
    static const struct {
        const char *s;
        int got, whole;
        double d;
    } T[] = {{"0", 1, 1, 0}, {"-0", 1, 0, 0}, {"12", 1, 1, 12}, {"-7", 1, 1, -7}, {"+3", 1, 1, 3}, {"5.0", 1, 0, 5}, {"1e3", 1, 0, 1000}, {".5", 1, 0, 0.5},
             {"5.", 1, 0, 5}, {"1E-2", 1, 0, 0.01}, {"", 1, 0, 0}, {"1x", 0, 0, 0}, {"e5", 0, 0, 0}, {"1e", 0, 0, 0}, {"1e+", 0, 0, 0}, {"-", 0, 0, 0}, {".", 0, 0, 0},
             {"9223372036854775807", 1, 1, 9223372036854775807.0}, {"9223372036854775808", -1, 0, 0}, {"99999999999999999999999", -1, 0, 0},
             {"0.1", 1, 0, 0.1}, {"123456789012345678901234567890.5", 1, 0, 123456789012345678901234567890.5}, {"1e400", 1, 0, HUGE_VAL}, {"-inf", 1, 0, -HUGE_VAL},
             {"4.35", 1, 0, 4.35}, {"2.2250738585072011e-308", 1, 0, 2.2250738585072011e-308}};
    bm b;
    size_t i;
    int k, same = 1, short_enough = 1;
    bm_begin(&b, NULL, NULL, 0);
    for (i = 0; i < sizeof T / sizeof T[0]; i++) {
        bm_number x;
        const int got = bm_read_number(&b, T[i].s, strlen(T[i].s), &x);
        CHECK(got == T[i].got && (got != 1 || T[i].s[0] == '\0' || (x.whole == T[i].whole && x.d == T[i].d && !x.missing)));
        CHECK(T[i].s[0] != '\0' || x.missing);
    }
    for (k = 0; k < 200000; k++) {
        uint64_t bits = (uint64_t)rng() << 36 ^ (uint64_t)rng() << 14 ^ rng();
        char s[40];
        double v;
        bm_number x;
        if (k % 3 == 0) v = (double)(rng() % 100000) / 1000; /* like those in metadata */
        else memcpy(&v, &bits, sizeof v);
        if (v - v != 0) continue;
        bm_write_double(s, v, 0, k & 1);
        same = same && bm_read_number(&b, s, strlen(s), &x) == 1 && memcmp(&x.d, &v, sizeof v) == 0;
        if (k % 3 == 0) short_enough = short_enough && strlen(s) <= 8;
        bm_write_double(s, (double)(float)v, 1, 0);
        if ((float)v - (float)v == 0) same = same && (float)strtod(s, NULL) == (float)v;
    }
    CHECK(same && short_enough);
    bm_end(&b);
}

static void test_dates(void)
{
    /* a calendar that only counts, against the one that computes */
    static const int len[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int64_t day = -719528 - 366; /* -0001-01-01 is a year of 365 days before 0000-01-01 */
    int y = -1, m = 1, d = 1, same = 1;
    char got[64], want[64];
    day += 1;
    for (; y < 2500; day++) {
        sprintf(want, "%s%04d-%02d-%02d", y < 0 ? "-" : "", y < 0 ? -y : y, m, d);
        bm_date(got, day);
        if (strcmp(got, want) != 0 && same) printf("  day %ld: %s, not %s\n", (long)day, got, want), same = 0;
        if (++d > len[m - 1] + (m == 2 && y % 4 == 0 && (y % 100 != 0 || y % 400 == 0))) {
            d = 1;
            if (++m > 12) m = 1, y++;
        }
    }
    CHECK(same);
    bm_date(got, 0);
    CHECK(strcmp(got, "1970-01-01") == 0);
    bm_date(got, 2932897);
    CHECK(strcmp(got, "+10000-01-01") == 0);
    {
        char t[128];
        bm_datetime(t, -1, "Z");
        CHECK(strcmp(t, "1969-12-31T23:59:59.999999Z") == 0);
    }
}

/* ---- lineages -------------------------------------------------------------------- */

static int is_text(moxi_str s, const char *want) { return want == NULL ? s.ptr == NULL : s.ptr != NULL && bm_is(s, want); }

static void test_lineages(void)
{
    static const char *const by_rank[3] = {"k__A; p__B;g__C", " k__unclassified; g__D ", NULL}, *const seven[1] = {"A;B;;D;NA;F;G"}, *const free_[2] = {"A; B", "C"};
    moxi_str s[3];
    moxi_lineages l;
    int i;
    char err[100];
    for (i = 0; i < 3; i++) s[i] = bm_str(by_rank[i], by_rank[i] != NULL ? strlen(by_rank[i]) : 0);
    CHECK(moxi_split_lineages(NULL, s, 3, NULL, &l, NULL, 0) == MOXI_OK);
    CHECK(l.n_levels == 3 && l.n == 3 && is_text(l.names[0], "Kingdom") && is_text(l.names[1], "Phylum") && is_text(l.names[2], "Genus"));
    CHECK(is_text(l.values[0], "A") && is_text(l.values[1], NULL) && is_text(l.values[4], NULL) && is_text(l.values[6], "C") && is_text(l.values[7], "D") && is_text(l.values[8], NULL));
    moxi_free_lineages(NULL, &l);
    s[0] = bm_str(seven[0], strlen(seven[0]));
    CHECK(moxi_split_lineages(NULL, s, 1, NULL, &l, NULL, 0) == MOXI_OK);
    CHECK(l.n_levels == 7 && is_text(l.names[6], "Species") && is_text(l.values[2], NULL) && is_text(l.values[4], NULL) && is_text(l.values[6], "G"));
    moxi_free_lineages(NULL, &l);
    s[0] = bm_str(free_[0], 4);
    s[1] = bm_str(free_[1], 1);
    CHECK(moxi_split_lineages(NULL, s, 2, NULL, &l, NULL, 0) == MOXI_OK && l.n_levels == 2 && is_text(l.names[1], "Rank2"));
    moxi_free_lineages(NULL, &l);
    CHECK(moxi_split_lineages(NULL, s, 2, "x, y ,z", &l, NULL, 0) == MOXI_OK && l.n_levels == 3 && is_text(l.names[1], "y"));
    moxi_free_lineages(NULL, &l);
    CHECK(moxi_split_lineages(NULL, s, 2, "x", &l, err, sizeof err) == MOXI_E_ARG && strstr(err, "up to 2") != NULL && l.values == NULL);
    CHECK(moxi_split_lineages(NULL, NULL, 0, NULL, &l, NULL, 0) == MOXI_OK && l.n_levels == 0);
    moxi_free_lineages(NULL, &l);
    CHECK(strcmp(moxi_rank_letters("Species hypothesis", 18), "sh") == 0 && moxi_rank_letters("genus", 5) == NULL);
}

/* ---- JSON ------------------------------------------------------------------------- */

/* Out of the usual order, with everything that metadata can be. */
static const char RICH[] =
    " {\"columns\": [{\"metadata\": {\"age\": 3, \"ph\": 7, \"site\": \"gut\", \"ok\": true, \"tags\": [\"a\", null], \"mix\": 1}, \"id\": \"S1\"},\n"
    "  {\"id\": \"S\\u00e9\\ud83d\\ude00\", \"metadata\": {\"site\": \"\", \"age\": null, \"ph\": 6.5, \"ok\": false, \"tags\": [], \"mix\": {\"x\": [1]}, \"n\": [1, 2]}},\n"
    "  {\"id\": \"S3\", \"metadata\": null}],\n"
    "  \"data\": [[1, 2, 7], [0, 0, 5], [0,2,-1],[1, 0, null]], \"matrix_type\": \"sparse\", \"matrix_element_type\": \"int\", \"shape\": [2, 3],\n"
    "  \"rows\": [{\"id\": \"f1\", \"metadata\": {\"taxonomy\": [\"k__A\", \"p__\"], \"len\": 1.5}}, {\"id\": \"f2\", \"metadata\": {\"taxonomy\": \"k__A; p__B\", \"len\": 1e999}}],\n"
    "  \"type\": \"Gene table\", \"id\": \"a \\\"study\\\"\", \"comment\": \"line\\nbreak\", \"format\": \"x\", \"unknown\": [{}, [], {\"a\": [[[]]]}]}  \n";

static const char RICH_BACK[] =
    "{\"id\": \"a \\\"study\\\"\",\n\"format\": \"Biological Observation Matrix 1.0.0\",\n\"format_url\": \"http://biom-format.org\",\n\"generated_by\": \"test\",\n"
    "\"date\": \"2023-11-14T22:13:20\",\n\"type\": \"Gene table\",\n\"comment\": \"line\\nbreak\",\n\"matrix_type\": \"dense\",\n\"matrix_element_type\": \"int\",\n\"shape\": [2, 3],\n"
    "\"data\": [\n[5,0,-1],\n[null,0,7]],\n"
    "\"rows\": [\n{\"id\": \"f1\", \"metadata\": {\"taxonomy\": [\"k__A\", \"p__\"], \"len\": 1.5}},\n"
    "{\"id\": \"f2\", \"metadata\": {\"taxonomy\": [\"k__A\", \"p__B\"], \"len\": 1e999}}],\n"
    "\"columns\": [\n{\"id\": \"S1\", \"metadata\": {\"age\": 3, \"ph\": 7.0, \"site\": \"gut\", \"ok\": true, \"tags\": [\"a\", null], \"mix\": \"1\", \"n\": null}},\n"
    "{\"id\": \"S\xC3\xA9\xF0\x9F\x98\x80\", \"metadata\": {\"age\": null, \"ph\": 6.5, \"site\": \"\", \"ok\": false, \"tags\": [], \"mix\": \"{\\\"x\\\": [1]}\", \"n\": [1, 2]}},\n"
    "{\"id\": \"S3\", \"metadata\": {\"age\": null, \"ph\": null, \"site\": null, \"ok\": null, \"tags\": null, \"mix\": null, \"n\": null}}]}\n";

static uint8_t type_of(moxi_file *f, uint32_t axis, const char *name)
{
    moxi_field x;
    moxi_array_info a;
    if (moxi_get_field(f, moxi_find_field(f, MOXI_OWNER_AXIS, axis, name, strlen(name)), &x) != MOXI_OK) return 0;
    moxi_get_array(f, x.array, &a);
    return a.type;
}

static void test_json(void)
{
    moxi_biom_options o = defaults();
    moxi_file *f = read_text(RICH, &o), *g;
    moxi_matrix m;
    moxi_axis x;
    moxi_hierarchy h;
    if (f == NULL) return;
    CHECK(moxi_get_matrix(f, 0, &m) == MOXI_OK && m.n_rows == 3 && m.n_cols == 2 && m.elem_type == MOXI_INT8 && bm_is(m.name, "counts"));
    CHECK(moxi_get_axis(f, 0, &x) == MOXI_OK && bm_is(x.name, "samples") && moxi_get_axis(f, 1, &x) == MOXI_OK && bm_is(x.name, "features"));
    CHECK(type_of(f, 0, "age") == MOXI_UINT8 && type_of(f, 0, "ph") == MOXI_FLOAT64 && type_of(f, 0, "ok") == MOXI_BOOL && type_of(f, 0, "tags") == MOXI_LIST &&
          type_of(f, 0, "mix") == MOXI_STRING && type_of(f, 0, "n") == MOXI_LIST && type_of(f, 1, "Kingdom") == MOXI_STRING && type_of(f, 1, "taxonomy") == 0);
    CHECK(moxi_get_hierarchy(f, 0, &h) == MOXI_OK && h.n_levels == 2 && bm_is(h.name, "taxonomy"));
    CHECK(moxi_find_attr(f, MOXI_OWNER_AXIS, 1, "feature_type", 12) != MOXI_NONE);
    CHECK(written_as(f, &o, RICH_BACK));
    g = read_text(RICH_BACK, &o); /* and that says the same */
    CHECK(g != NULL && written_as(g, &o, RICH_BACK));
    moxi_close(g);

    o.form = MOXI_BIOM_TABLE;
    CHECK(written_as(f, &o, "# Constructed from biom file\n#OTU ID\tS1\tS\xC3\xA9\xF0\x9F\x98\x80\tS3\ttaxonomy\nf1\t5\t0\t-1\tk__A; p__\nf2\tNA\t0\t7\tk__A; p__B\n"));
    o.plain_taxa = 1;
    CHECK(written_as(f, &o, "# Constructed from biom file\n#OTU ID\tS1\tS\xC3\xA9\xF0\x9F\x98\x80\tS3\ttaxonomy\nf1\t5\t0\t-1\tA\nf2\tNA\t0\t7\tA; B\n"));
    moxi_close(f);

    /* names, no taxonomy, a type for the cells */
    o = defaults();
    o.matrix_name = "asv", o.feature_axis = "bug";
    o.taxonomy = "";
    o.store = MOXI_FLOAT32;
    f = read_text(RICH, &o);
    if (f == NULL) return;
    CHECK(moxi_get_matrix(f, 0, &m) == MOXI_OK && m.elem_type == MOXI_FLOAT32 && moxi_find_matrix(f, "asv", 3) == 0 && moxi_find_axis(f, "bug", 3) == 1 &&
          moxi_find_axis(f, MOXI_SAMPLES, 7) == 0);
    CHECK(type_of(f, 1, "taxonomy") == MOXI_STRING && moxi_get_hierarchy(f, 0, &h) == MOXI_E_ARG);
    moxi_close(f);
}

static char renames[200];
static void note_renamed(void *ctx, moxi_str column, moxi_str field)
{
    (void)ctx;
    sprintf(renames + strlen(renames), "%.*s > %.*s; ", (int)column.len, column.ptr, (int)field.len, field.ptr);
}

/* Is field `no` of an axis called so? */
static int is_field(moxi_file *f, uint32_t axis, uint32_t no, const char *name)
{
    uint32_t first, n;
    moxi_field x;
    moxi_fields_of(f, MOXI_OWNER_AXIS, axis, &first, &n);
    return no < n && moxi_get_field(f, first + no, &x) == MOXI_OK && bm_is(x.name, name);
}

/* Metadata that is called like a lineage and is none, and names that fields cannot have together. */
static void test_names_of_metadata(void)
{
#define BIOM_TABLE(rows, columns)                                                                                                         \
    "{\"matrix_type\": \"dense\", \"matrix_element_type\": \"int\", \"data\": [[1]], \"rows\": [{\"id\": \"f\", \"metadata\": " rows \
    "}], \"columns\": [{\"id\": \"s\", \"metadata\": " columns "}]}"
    /* (found by the fuzzer: what had been written was not read again) */
    static const char number[] = BIOM_TABLE("{\"taxon\": 900, \"taxonomy\": [\"Bacteria\"], \"length\": 1200}", "{}");
    static const char both[] = BIOM_TABLE("{\"taxon\": \"x\", \"Taxonomy\": \"k__A; p__B\"}", "null");
    static const char none[] = BIOM_TABLE("{\"classification\": {\"a\": 1}, \"lineage\": [1, 2], \"taxonomy\": 5}", "null");
    static const char clash[] = BIOM_TABLE("{\"kingdom\": 5, \"taxonomy\": \"k__A; p__B\", \"Phylum\": true}", "{\"Site\": 1, \"site\": \"gut\", \"SITE_1\": 2, \"sITE\": 3}");
    moxi_biom_options o = defaults();
    moxi_file *f;
    moxi_info n;
    int rc;
    o.renamed = note_renamed;
    renames[0] = '\0';
    f = read_n(number, sizeof number - 1, &o, &rc);
    CHECK(f != NULL && is_field(f, 1, 0, "taxon") && is_field(f, 1, 1, "Rank1") && is_field(f, 1, 2, "length") && !is_field(f, 1, 3, ""));
    if (f != NULL) {
        text t = {NULL, 0, 0};
        moxi_sink sink;
        moxi_file *g;
        sink.write = put_text;
        sink.ctx = &t;
        CHECK(moxi_write_biom(f, 0, &o, &sink) == MOXI_OK);
        g = read_n(t.p, t.n, &o, &rc);
        CHECK(g != NULL && is_field(g, 1, 0, "Rank1") + is_field(g, 1, 0, "taxon") == 1);
        moxi_close(g);
        free(t.p);
        moxi_close(f);
    }
    f = read_n(both, sizeof both - 1, &o, &rc);
    CHECK(f != NULL && is_field(f, 1, 0, "taxon") && is_field(f, 1, 1, "Kingdom") && is_field(f, 1, 2, "Phylum"));
    moxi_close(f);
    f = read_n(none, sizeof none - 1, &o, &rc);
    CHECK(f != NULL && moxi_get_info(f, &n) == MOXI_OK && n.n_hierarchies == 0 && is_field(f, 1, 0, "classification") && is_field(f, 1, 1, "lineage") && is_field(f, 1, 2, "taxonomy"));
    moxi_close(f);
    CHECK(renames[0] == '\0');
    f = read_n(clash, sizeof clash - 1, &o, &rc);
    CHECK(f != NULL && is_field(f, 0, 0, "Site") && is_field(f, 0, 1, "site_2") && is_field(f, 0, 2, "SITE_1") && is_field(f, 0, 3, "sITE_3"));
    CHECK(f != NULL && is_field(f, 1, 0, "kingdom_1") && is_field(f, 1, 1, "Kingdom") && is_field(f, 1, 2, "Phylum") && is_field(f, 1, 3, "Phylum_1"));
    CHECK(strcmp(renames, "kingdom > kingdom_1; Phylum > Phylum_1; site > site_2; sITE > sITE_3; ") == 0);
    moxi_close(f);
    o.taxonomy = "taxon"; /* who names the metadata wants to know when it is no lineage */
    f = read_n(number, sizeof number - 1, &o, &rc);
    CHECK(f == NULL && rc == MOXI_E_FORMAT && strstr(message, "neither a text nor a list of names") != NULL);
    moxi_close(f);
#undef BIOM_TABLE
}

static void test_table(void)
{
    static const char T[] = "# Constructed from biom file\r\n#OTU ID\ts1\ts2\ttaxonomy\r\nf1\t0.0\t5.0\tk__A; p__B\r\nf2\tNA\t1.0\t\r\n";
    static const char PLAIN[] = "\xEF\xBB\xBFx\ta\tb\n\nf1\t1\t0\nf2\t0\t2";
    static const char JSON[] =
        "{\"id\": null,\n\"format\": \"Biological Observation Matrix 1.0.0\",\n\"format_url\": \"http://biom-format.org\",\n\"generated_by\": \"test\",\n"
        "\"date\": \"2023-11-14T22:13:20\",\n\"type\": \"OTU table\",\n\"matrix_type\": \"dense\",\n\"matrix_element_type\": \"int\",\n\"shape\": [2, 2],\n"
        "\"data\": [\n[1,0],\n[0,2]],\n\"rows\": [\n{\"id\": \"f1\", \"metadata\": null},\n{\"id\": \"f2\", \"metadata\": null}],\n"
        "\"columns\": [\n{\"id\": \"a\", \"metadata\": null},\n{\"id\": \"b\", \"metadata\": null}]}\n";
    moxi_biom_options o = defaults();
    moxi_file *f = read_text(T, &o);
    moxi_matrix m;
    if (f == NULL) return;
    CHECK(moxi_get_matrix(f, 0, &m) == MOXI_OK && m.elem_type == MOXI_FLOAT64 && m.n_rows == 2);
    CHECK(type_of(f, 1, "Phylum") == MOXI_STRING);
    o.form = MOXI_BIOM_TABLE;
    CHECK(written_as(f, &o, "# Constructed from biom file\n#OTU ID\ts1\ts2\ttaxonomy\nf1\t0\t5\tk__A; p__B\nf2\tNA\t1\tk__; p__\n"));
    moxi_close(f);
    o.store = MOXI_INTEGER;
    f = read_text(T, &o);
    CHECK(moxi_get_matrix(f, 0, &m) == MOXI_OK && m.elem_type == MOXI_UINT8);
    moxi_close(f);
    o = defaults();
    f = read_text(PLAIN, &o);
    if (f == NULL) return;
    CHECK(moxi_get_matrix(f, 0, &m) == MOXI_OK && m.elem_type == MOXI_UINT8);
    CHECK(written_as(f, &o, JSON));
    moxi_close(f);
}

/* Types that only moxi has, a matrix with maps and fields of its own, and one that is stored
 * as features by samples. */
static void test_other_types(void)
{
    static const char *const samples[3] = {"a", "b", "c"}, *const features[2] = {"x", "y"}, *const levels[2] = {"low", "high"};
    static const int32_t day[3] = {0, 11016, -1};
    static const int64_t moment[3] = {0, 1700000000500000, -1};
    static const uint8_t ok[1] = {3}, level[3] = {1, 0, 1};
    static const uint32_t near_[3] = {1, 0, 0}, map[2] = {2, 0};
    static const double cells[4] = {0.5, 0, 1e-7, 3}, depth[2] = {30, 10};
    static const char ROWS[] =
        "\"rows\": [\n{\"id\": \"x\", \"metadata\": null},\n{\"id\": \"y\", \"metadata\": null}],\n"
        "\"columns\": [\n{\"id\": \"c\", \"metadata\": {\"depth\": 30.0, \"day\": null, \"at\": null, \"level\": \"high\", \"near\": \"a\"}},\n"
        "{\"id\": \"a\", \"metadata\": {\"depth\": 10.0, \"day\": \"1970-01-01\", \"at\": \"1970-01-01T00:00:00Z\", \"level\": \"high\", \"near\": \"b\"}}]}\n";
    moxi_biom_options o = defaults();
    moxi_writer *w = NULL;
    moxi_file *f = NULL;
    moxi_values v;
    moxi_matrix_spec ms;
    moxi_cells c;
    uint32_t a, lv;
    text t = {NULL, 0, 0};
    moxi_sink sink;
    int transposed;
    { /* a sparse BIOM table leaves out only zeros, so this one is dense */
        static const double x[4] = {0, 7, 2, 0};
        const uint8_t there[1] = {0x07};
        CHECK(moxi_writer_open_dataset(NULL, &w) == MOXI_OK);
        moxi_add_strings(w, samples, NULL, 2, &a);
        moxi_add_axis(w, "samples", 7, 0, a, NULL);
        moxi_add_strings(w, features, NULL, 2, &a);
        moxi_add_axis(w, "asv", 3, 1, a, NULL);
        memset(&ms, 0, sizeof ms);
        ms.name = "m", ms.name_len = 1;
        ms.col_axis = 1;
        ms.row_map = ms.col_map = MOXI_NONE;
        ms.n_rows = ms.n_cols = 2;
        memset(&c, 0, sizeof c);
        c.layout = MOXI_LAYOUT_SPARSE, c.implicit = MOXI_IMPLICIT_MISSING;
        c.values.data = x, c.values.type = MOXI_FLOAT64, c.values.validity = there;
        CHECK(moxi_write_matrix(w, &ms, &c, NULL) == MOXI_OK);
        CHECK(moxi_writer_finish_dataset(w, &f) == MOXI_OK);
        moxi_writer_close(w);
        sink.write = put_text;
        sink.ctx = &t;
        CHECK(moxi_write_biom(f, 0, &o, &sink) == MOXI_OK);
        CHECK(strstr(t.p, "\"dense\"") != NULL && strstr(t.p, "[0,2],\n[7,null]]") != NULL);
        o.form = MOXI_BIOM_TABLE;
        t.n = 0;
        CHECK(moxi_write_biom(f, 0, &o, &sink) == MOXI_OK);
        CHECK(strstr(t.p, "\t0\t2\n") != NULL && strstr(t.p, "\t7\tNA\n") != NULL);
        o = defaults();
        moxi_close(f);
    }
    for (transposed = 0; transposed < 2; transposed++) {
        CHECK(moxi_writer_open_dataset(NULL, &w) == MOXI_OK);
        moxi_add_strings(w, samples, NULL, 3, &a);
        moxi_add_axis(w, "samples", 7, 0, a, NULL);
        moxi_add_strings(w, features, NULL, 2, &a);
        moxi_add_axis(w, "asv", 3, 1, a, NULL);
#define FIELD(kind, own, name, d, t, n, logical)                                         \
    memset(&v, 0, sizeof v), v.data = d, v.type = t, v.validity = logical == MOXI_L_DATE || logical == MOXI_L_DATETIME ? ok : NULL; \
    CHECK(moxi_add_values(w, &v, n, logical, 0, &a) == MOXI_OK);                          \
    CHECK(moxi_add_field(w, kind, own, name, strlen(name), a, MOXI_NONE, NULL) == MOXI_OK)
        FIELD(MOXI_OWNER_AXIS, 0, "day", day, MOXI_INT32, 3, MOXI_L_DATE);
        FIELD(MOXI_OWNER_AXIS, 0, "at", moment, MOXI_INT64, 3, MOXI_L_DATETIME);
        moxi_add_strings(w, levels, NULL, 2, &lv);
        memset(&v, 0, sizeof v), v.data = level, v.type = MOXI_UINT8;
        moxi_add_enum(w, &v, 3, lv, 1, &a);
        moxi_add_field(w, MOXI_OWNER_AXIS, 0, "level", 5, a, MOXI_NONE, NULL);
        FIELD(MOXI_OWNER_AXIS, 0, "near", near_, MOXI_UINT32, 3, MOXI_L_REF);
        FIELD(MOXI_OWNER_AXIS, 0, "depth", moment, MOXI_INT64, 3, MOXI_L_NONE); /* the matrix has one of its own */
        FIELD(transposed ? MOXI_OWNER_MATRIX_COLS : MOXI_OWNER_MATRIX_ROWS, 0, "depth", depth, MOXI_FLOAT64, 2, MOXI_L_NONE);
        memset(&v, 0, sizeof v), v.data = map, v.type = v.store = MOXI_UINT32;
        moxi_add_values(w, &v, 2, MOXI_L_NONE, 0, &a);
        memset(&ms, 0, sizeof ms);
        ms.name = "m", ms.name_len = 1;
        ms.row_axis = (uint32_t)transposed, ms.col_axis = (uint32_t)!transposed;
        ms.row_map = transposed ? MOXI_NONE : a, ms.col_map = transposed ? a : MOXI_NONE;
        ms.n_rows = ms.n_cols = 2;
        memset(&c, 0, sizeof c);
        c.values.data = cells, c.values.type = MOXI_FLOAT64;
        c.by_column = transposed;
        c.layout = MOXI_LAYOUT_SPARSE;
        CHECK(moxi_write_matrix(w, &ms, &c, NULL) == MOXI_OK);
        CHECK(moxi_writer_finish_dataset(w, &f) == MOXI_OK);
        moxi_writer_close(w);
        sink.write = put_text;
        sink.ctx = &t;
        t.n = 0;
        CHECK(moxi_write_biom(f, 0, &o, &sink) == MOXI_OK);
        CHECK(strstr(t.p, "\"sparse\",\n\"matrix_element_type\": \"float\",\n\"shape\": [2, 2],\n\"data\": [\n[0,0,0.5],[0,1,1e-07],[1,1,3]],\n") != NULL);
        CHECK(strstr(t.p, ROWS) != NULL);
        if (strstr(t.p, ROWS) == NULL) puts(t.p);
        CHECK(moxi_write_biom(f, 1, &o, &sink) == MOXI_E_ARG);
        moxi_close(f);
    }
    free(t.p);
}

/* ---- refusals ----------------------------------------------------------------------- */

#define PARTS(rows, columns, type, element, data) \
    "{\"rows\": " rows ", \"columns\": " columns ", \"matrix_type\": " type ", \"matrix_element_type\": " element ", \"data\": " data "}"
#define SMALL(data) PARTS("[{\"id\": \"a\"}]", "[{\"id\": \"b\"}, {\"id\": \"c\"}]", "\"sparse\"", "\"int\"", data)

static void test_refusals(void)
{
    static const struct {
        const char *s;
        int rc;
        const char *says;
    } T[] = {
        {"", MOXI_E_FORMAT, "empty"},
        {"\x89HDF\r\n\x1a\n and more", MOXI_E_UNSUPPORTED, "biom convert --to-json"},
        {"\x1f\x8b\x08 gz", MOXI_E_UNSUPPORTED, "gzip"},
        {"hello", MOXI_E_FORMAT, "no tab"},
        {"# only a comment\n", MOXI_E_FORMAT, "no header"},
        {"#OTU ID\ta\t\tb\nx\t1\t2\t3\n", MOXI_E_FORMAT, "line 1: a column has no name"},
        {"#OTU ID\ta\tb\nx\t1\n", MOXI_E_FORMAT, "line 2: the row has 2 cells, but the header has 3"},
        {"#OTU ID\ta\tb\nx\t1\t2\t3\n", MOXI_E_FORMAT, "more cells"},
        {"#OTU ID\ta\tb\nx\t1\ttwo\n", MOXI_E_FORMAT, "line 2: 'two' is not a number (column 'b')"},
        {"#OTU ID\ta\n\t1\n", MOXI_E_FORMAT, "no identifier"},
        {"#OTU ID\ta\nx\t99999999999999999999\n", MOXI_E_RANGE, "too large"},
        {"#OTU ID\ta\ttaxonomy\nx\t1\t['k__A']\n", MOXI_E_FORMAT, "Python list"},
        {"#OTU ID\ta\ta\nx\t1\t2\n", MOXI_E_ARG, "the same"},
        {"{", MOXI_E_FORMAT, "a name in quotes"},
        {"{\"a\": [", MOXI_E_FORMAT, "ends too early"},
        {"{}", MOXI_E_FORMAT, "no list of `rows`"},
        {"{\"rows\": [}", MOXI_E_FORMAT, "byte 10"},
        {"{\"a\": tru}", MOXI_E_FORMAT, "value was expected"},
        {"{\"a\" 1}", MOXI_E_FORMAT, "a colon"},
        {"{\"a\": 1, }", MOXI_E_FORMAT, "a name in quotes"},
        {"{\"a\": [1 2]}", MOXI_E_FORMAT, "a comma"},
        {"{\"a\": \"\\x\"}", MOXI_E_FORMAT, "a bad escape"},
        {"{\"a\": \"\\u12g4\"}", MOXI_E_FORMAT, "a bad \\u escape"},
        {"{\"a\": \"b\n\"}", MOXI_E_FORMAT, "control character"},
        {"{\"a\": \"b", MOXI_E_FORMAT, "does not end"},
        {"{\"a\": 1} x", MOXI_E_FORMAT, "something follows"},
        {SMALL("[[0,0]]"), MOXI_E_FORMAT, "a row, a column and a value"},
        {SMALL("[[0,0,1,2]]"), MOXI_E_FORMAT, "a row, a column and a value"},
        {SMALL("[[0,2,1]]"), MOXI_E_FORMAT, "of this table"},
        {SMALL("[[-1,0,1]]"), MOXI_E_FORMAT, "of this table"},
        {SMALL("[[0,0.0,1]]"), MOXI_E_FORMAT, "of this table"},
        {SMALL("[[0,0,\"1\"]]"), MOXI_E_FORMAT, "not a number"},
        {SMALL("[[0,0,1.5]]"), MOXI_E_FORMAT, "is no integer"},
        {SMALL("[[0,1,1],[0,1,2]]"), MOXI_E_FORMAT, "'a' and 'c' is there twice"},
        {SMALL("[1]"), MOXI_E_FORMAT, "other than lists"},
        {SMALL("{}"), MOXI_E_FORMAT, "no list called `data`"},
        {PARTS("[{\"id\": \"a\"}]", "[{\"id\": \"b\"}]", "\"dense\"", "\"int\"", "[[1,2]]"), MOXI_E_FORMAT, "more cells"},
        {PARTS("[{\"id\": \"a\"}]", "[{\"id\": \"b\"}]", "\"dense\"", "\"int\"", "[[]]"), MOXI_E_FORMAT, "fewer cells"},
        {PARTS("[{\"id\": \"a\"}]", "[{\"id\": \"b\"}]", "\"dense\"", "\"int\"", "[[1],[2]]"), MOXI_E_FORMAT, "more rows"},
        {PARTS("[{\"id\": \"a\"}]", "[{\"id\": \"b\"}]", "\"dense\"", "\"int\"", "[]"), MOXI_E_FORMAT, "fewer rows"},
        {PARTS("[{\"id\": \"a\"}]", "[{\"id\": \"b\"}]", "\"full\"", "\"int\"", "[]"), MOXI_E_FORMAT, "matrix_type"},
        {PARTS("[{\"id\": \"a\"}]", "[{\"id\": \"b\"}]", "\"sparse\"", "\"unicode\"", "[]"), MOXI_E_UNSUPPORTED, "table of text"},
        {PARTS("[{\"id\": \"a\"}]", "[{\"id\": \"b\"}]", "\"sparse\"", "7", "[]"), MOXI_E_FORMAT, "matrix_element_type"},
        {PARTS("[{\"id\": null}]", "[]", "\"sparse\"", "\"int\"", "[]"), MOXI_E_FORMAT, "one of the `rows` has no id"},
        {PARTS("[7]", "[]", "\"sparse\"", "\"int\"", "[]"), MOXI_E_FORMAT, "not an object"},
        {PARTS("[{\"id\": \"a\", \"metadata\": 3}]", "[]", "\"sparse\"", "\"int\"", "[]"), MOXI_E_FORMAT, "metadata at byte 34 is not an object"},
        {PARTS("[{\"id\": \"a\", \"metadata\": {\"x\": 1, \"x\": 2}}]", "[]", "\"sparse\"", "\"int\"", "[]"), MOXI_E_FORMAT, "'x' twice"},
        {PARTS("[{\"id\": \"a\", \"metadata\": {\"\": 1}}]", "[]", "\"sparse\"", "\"int\"", "[]"), MOXI_E_FORMAT, "without a name"},
        {PARTS("[{\"id\": \"a\\u0000\"}]", "[]", "\"sparse\"", "\"int\"", "[]"), MOXI_E_FORMAT, "zero byte"},
        {PARTS("[{\"id\": \"a\\ud800\"}]", "[]", "\"sparse\"", "\"int\"", "[]"), MOXI_E_FORMAT, "half a character"},
        {PARTS("[{\"id\": \"a\xff\"}]", "[]", "\"sparse\"", "\"int\"", "[]"), MOXI_E_ARG, "UTF-8"},
        {PARTS("[{\"id\": \"a\"}]", "[]", "\"sparse\"", "\"int\"", "[]") "", MOXI_OK, ""},
        {"{\"rows\": [], \"columns\": [], \"shape\": [0, 1], \"matrix_type\": \"sparse\", \"matrix_element_type\": \"int\", \"data\": []}", MOXI_E_FORMAT, "`shape`"},
        {"{\"rows\": [], \"rows\": []}", MOXI_E_FORMAT, "`rows` twice"}};
    moxi_biom_options o = defaults();
    size_t i;
    int rc;
    moxi_file *f;
    char *deep;
    for (i = 0; i < sizeof T / sizeof T[0]; i++) {
        f = read_n(T[i].s, strlen(T[i].s), &o, &rc);
        if (rc != T[i].rc || strstr(message, T[i].says) == NULL) printf("  %s\n  %s: %s\n", T[i].s, moxi_strerror(rc), message);
        CHECK(rc == T[i].rc && strstr(message, T[i].says) != NULL);
        moxi_close(f);
        CHECK(heap_live == 0);
    }
    CHECK(read_n("a\0b\tc\n", 6, &o, &rc) == NULL && rc == MOXI_E_FORMAT && strstr(message, "zero byte") != NULL);
    deep = (char *)malloc(100001);
    if (deep == NULL) exit(2);
    memset(deep, '[', 100000);
    memcpy(deep, "{\"a\":", 5);
    deep[100000] = '\0';
    CHECK(read_n(deep, 100000, &o, &rc) == NULL && rc == MOXI_E_FORMAT && strstr(message, "in one another") != NULL);
    free(deep);
    o.store = MOXI_INTEGER;
    CHECK(read_n("#OTU ID\ta\nx\t1.5\n", 16, &o, &rc) == NULL && rc == MOXI_E_RANGE);
    o = defaults();
    o.form = 9;
    CHECK(read_n("x\ta\n", 4, &o, &rc) == NULL && rc == MOXI_E_ARG);
    /* what cannot be written */
    o = defaults();
    f = read_text(PARTS("[{\"id\": \"a\\tb\", \"metadata\": {\"g\": \"x\"}}]", "[{\"id\": \"c\"}]", "\"sparse\"", "\"int\"", "[]"), &o);
    if (f != NULL) {
        text t = {NULL, 0, 0};
        moxi_sink sink;
        sink.write = put_text;
        sink.ctx = &t;
        CHECK(moxi_write_biom(f, 0, &o, &sink) == MOXI_OK && strstr(t.p, "\"a\\tb\"") != NULL);
        o.form = MOXI_BIOM_TABLE;
        CHECK(moxi_write_biom(f, 0, &o, &sink) == MOXI_E_ARG && strstr(message, "cannot stand in a BIOM table") != NULL);
        free(t.p);
        moxi_close(f);
    }
}

/* Every allocation fails once, while reading and while writing. */
static void test_short_of_memory(void)
{
    moxi_biom_options o = defaults();
    int rc = MOXI_E_NOMEM, k;
    long at;
    for (at = 0; rc != MOXI_OK && at < 5000; at++) {
        moxi_file *f;
        heap_count = 0;
        heap_fail_at = at;
        f = read_n(RICH, sizeof RICH - 1, &o, &rc);
        for (k = 1; k <= 2 && rc == MOXI_OK; k++) {
            text t = {NULL, 0, 0};
            moxi_sink sink;
            sink.write = put_text;
            sink.ctx = &t;
            o.form = k;
            rc = moxi_write_biom(f, 0, &o, &sink);
            free(t.p);
        }
        o.form = 0;
        heap_fail_at = -1;
        CHECK(rc == MOXI_OK || rc == MOXI_E_NOMEM);
        moxi_close(f);
        CHECK(heap_live == 0);
    }
    CHECK(rc == MOXI_OK);
}

int main(void)
{
    test_numbers();
    test_dates();
    test_lineages();
    test_json();
    test_names_of_metadata();
    test_table();
    test_other_types();
    test_refusals();
    test_short_of_memory();
    CHECK(heap_live == 0);
    printf("biom: %d checks, %d failed\n", n_checks, n_failed);
    return n_failed == 0 ? 0 : 1;
}
