/*
 * table.c - delimited text, read row by row.
 *
 * Rules:
 *   - Cells are separated by one tab or comma, whichever the header line
 *     holds (a tab wins), unless the caller names the separator.
 *   - Lines end with LF, CR LF or CR. The last line may lack its end. A UTF-8
 *     byte order mark at the start is skipped. The text must be UTF-8.
 *   - Blanks around a cell are dropped.
 *   - A cell that begins with a double quote runs to the closing one; inside,
 *     separators and line breaks are data and "" stands for one quote. A
 *     quote anywhere else in a cell is data, and so is every quote when
 *     `quotes` is 0.
 *   - Rows whose cells are all empty are skipped.
 *   - Before the header, lines that start with `#` are comments, unless they
 *     look like a header: `#OTU ID<tab>...`, `#SampleID,...`.
 *   - A header with one cell fewer than the first row lacks the name of the
 *     first column, as R's write.table() leaves it. This is not assumed when
 *     the first cell is a usual name for a column of identifiers.
 *
 * SPDX-License-Identifier: MIT
 */
#include "cli.h"

#include <stdlib.h>
#include <string.h>

#define IN_SIZE ((size_t)1 << 16)

/* ---- characters ---------------------------------------------------------- */

static void fill(table *t)
{
    t->in_at = 0;
    t->in_n = t->eof ? 0 : fread(t->in, 1, IN_SIZE, t->f);
    if (t->in_n < IN_SIZE) {
        if (ferror(t->f)) die("%s: cannot read the file", t->path);
        t->eof = 1;
    }
}

static int peek_char(table *t)
{
    if (t->pending_at < t->pending.n) return (unsigned char)t->pending.p[t->pending_at];
    if (t->in_at >= t->in_n) {
        if (t->eof) return EOF;
        fill(t);
        if (t->in_n == 0) return EOF;
    }
    return t->in[t->in_at];
}

/* Counts a line at LF, and at a CR that no LF follows. */
static int next_char(table *t)
{
    int c = peek_char(t);
    if (c == EOF) return EOF;
    if (t->pending_at < t->pending.n) t->pending_at++;
    else t->in_at++;
    if (c == '\n' || (c == '\r' && peek_char(t) != '\n')) t->next_line++;
    return c;
}

/* ---- rows ---------------------------------------------------------------- */

static void start_cell(table *t)
{
    GROW(t->start, t->cap_start, t->n_cells + 1);
    GROW(t->quoted, t->cap_quoted, t->n_cells + 1);
    t->start[t->n_cells] = t->text.n;
    t->quoted[t->n_cells] = 0;
    t->n_cells++;
}

/* Reads the next row whatever it holds. Returns 0 at the end of the file. */
static int read_row(table *t)
{
    size_t i;
    int c;
    t->line = t->next_line;
    t->text.n = 0;
    t->n_cells = 0;
    if (peek_char(t) == EOF) return 0;
    for (;;) {
        size_t at;
        start_cell(t);
        at = t->text.n;
        while (peek_char(t) == ' ') next_char(t);
        if (t->quotes && peek_char(t) == '"') {
            uint64_t from = t->next_line;
            t->quoted[t->n_cells - 1] = 1;
            next_char(t);
            for (;;) {
                c = next_char(t);
                if (c == EOF)
                    die_at(t->path, from, "a quoted cell is never closed; use --no-quotes if quote marks are plain text here");
                if (c == '"') {
                    if (peek_char(t) != '"') break;
                    next_char(t);
                }
                buf_char(&t->text, (char)c);
            }
            while (peek_char(t) == ' ') next_char(t);
            c = next_char(t);
            if (c != EOF && c != t->sep && c != '\n' && c != '\r')
                die_at(t->path, from, "text follows a quoted cell; use --no-quotes if quote marks are plain text here");
        } else {
            while ((c = next_char(t)) != EOF && c != t->sep && c != '\n' && c != '\r') buf_char(&t->text, (char)c);
            while (t->text.n > at && t->text.p[t->text.n - 1] == ' ') t->text.n--;
        }
        if (!utf8_ok(t->text.n > at ? t->text.p + at : "", t->text.n - at)) {
            if (t->text.n > at && memchr(t->text.p + at, 0, t->text.n - at) != NULL)
                die_at(t->path, t->line, "a cell holds a zero byte; this is not a text file");
            die_at(t->path, t->line, "the text is not valid UTF-8; save the file as UTF-8");
        }
        buf_char(&t->text, '\0');
        if (c == t->sep) continue; /* a separator at the very end still starts a cell */
        if (c == '\r' && peek_char(t) == '\n') next_char(t);
        break;
    }
    for (i = 0; i < t->n_cells; i++)
        if (t->quoted[i] || *CELL(t, i) != '\0') return 1;
    t->n_cells = 0; /* a blank row */
    return 1;
}

static int is_empty(const table *t, size_t j) { return !t->quoted[j] && *CELL(t, j) == '\0'; }

int table_next(table *t)
{
    if (t->have_row) {
        t->have_row = 0;
        return 1;
    }
    do {
        if (!read_row(t)) return 0;
    } while (t->n_cells == 0);
    while (t->n_cells > t->n_names + 1 && is_empty(t, t->n_cells - 1)) t->n_cells--;
    if (t->n_cells > t->n_names + 1)
        die_at(t->path, t->line, "the row has %lu cells, but the header has %lu", (unsigned long)t->n_cells,
               (unsigned long)t->n_names + 1);
    return 1;
}

int rows_next(table *t)
{
    do {
        if (!read_row(t)) return 0;
    } while (t->n_cells == 0);
    return 1;
}

/* ---- the header ---------------------------------------------------------- */

/* Is this a usual name for the column of identifiers? */
static int is_id_label(const char *s)
{
    static const char *const names[] = {"id", "sample", "sampleid", "sample id", "sample-id", "sample_id", "sample name",
                                        "feature", "featureid", "feature id", "feature-id", "feature_id", "subject-id", "otu", "otuid",
                                        "otu id", "otu-id", "otu_id", "asv", "asv id", "asv_id", "name", NULL};
    const char *const *p;
    if (*s == '#') s++;
    while (*s == ' ') s++;
    for (p = names; *p != NULL; p++)
        if (same_nocase(s, *p)) return 1;
    return 0;
}

/* Is this line, which starts with '#', a comment and not the header? */
static int is_comment(const char *line, int sep)
{
    char word[32];
    size_t n = strcspn(line, "\r\n");
    if (memchr(line, '\t', n) != NULL) return 0;
    if (line[1] != ' ' && memchr(line, sep != 0 ? sep : ',', n) != NULL) return 0;
    if (n >= sizeof word) return 1;
    memcpy(word, line, n);
    word[n] = '\0';
    return !is_id_label(word);
}

static int count_outside_quotes(const char *s, int c)
{
    int n = 0, in = 0;
    for (; *s != '\0'; s++) {
        if (*s == '"') in = !in;
        else if (*s == c && !in) n++;
    }
    return n;
}

static void read_header(table *t, int sep);

static void start_file(table *t, const char *path, int quotes)
{
    memset(t, 0, sizeof *t);
    t->path = strcmp(path, "-") == 0 ? "standard input" : path;
    t->f = open_input(path);
    t->in = (unsigned char *)cli_alloc(IN_SIZE, 1);
    t->quotes = quotes;
    t->next_line = 1;
    fill(t);
    check_text(t->path, t->in, t->in_n);
    if (t->in_n >= 3 && memcmp(t->in, "\xEF\xBB\xBF", 3) == 0) t->in_at = 3;
}

void rows_open(table *t, const char *path, int sep)
{
    start_file(t, path, 1);
    t->sep = sep;
}

void table_open(table *t, const char *path, int sep, int quotes)
{
    start_file(t, path, quotes);
    read_header(t, sep);
}

void table_open_text(table *t, const char *path, const char *text, size_t n, int sep, int quotes)
{
    memset(t, 0, sizeof *t);
    t->path = path;
    t->in = (unsigned char *)cli_alloc(n, 1);
    memcpy(t->in, text, n);
    t->in_n = n;
    t->eof = 1;
    t->quotes = quotes;
    t->next_line = 1;
    read_header(t, sep);
}

static void read_header(table *t, int sep)
{
    strbuf line = {NULL, 0, 0};
    size_t i, first;
    int c;

    /* Find the header line, look at it, and give it back to the reader. */
    for (;;) {
        uint64_t at = t->next_line;
        line.n = 0;
        while ((c = next_char(t)) != EOF) {
            buf_char(&line, (char)c);
            if (c == '\n' || (c == '\r' && peek_char(t) != '\n')) break;
        }
        if (line.n == 0) die("%s: the file has no header line", t->path);
        if (line.p[strspn(line.p, " \t\r\n")] == '\0' && strlen(line.p) == line.n) continue;
        if (line.p[0] == '#' && is_comment(line.p, sep)) continue;
        t->next_line = at;
        break;
    }
    t->sep = sep != 0 ? sep : count_outside_quotes(line.p, '\t') > 0 ? '\t' : count_outside_quotes(line.p, ',') > 0 ? ',' : '\t';
    t->pending = line;
    t->pending_at = 0;

    read_row(t);
    if (t->n_cells == 0) die_at(t->path, t->line, "the header line is empty");
    while (t->n_cells > 1 && is_empty(t, t->n_cells - 1)) t->n_cells--;
    for (i = 0; i < t->n_cells; i++) {
        GROW(t->names, t->cap_names, t->n_names + 1);
        t->names[t->n_names++] = arena_put(&t->mem, CELL(t, i), strlen(CELL(t, i)));
    }
    {
        uint64_t header_line = t->line;
        int got;
        /* Accept one more cell for the moment. */
        while ((got = read_row(t)) != 0 && t->n_cells == 0) {}
        first = got && t->n_cells == t->n_names + 1 && !is_empty(t, t->n_cells - 1) && !is_id_label(t->names[0]) ? 0 : 1;
        t->label = first == 1 ? t->names[0] : "";
        if (first == 1) {
            memmove(t->names, t->names + 1, (t->n_names - 1) * sizeof *t->names);
            t->n_names--;
        }
        t->header_line = header_line;
        for (i = 0; i < t->n_names; i++) {
            if (t->names[i][0] == '\0') die_at(t->path, header_line, "column %lu has no name", (unsigned long)(i + first + 1));
        }
        if (got) {
            while (t->n_cells > t->n_names + 1 && is_empty(t, t->n_cells - 1)) t->n_cells--;
            if (t->n_cells > t->n_names + 1)
                die_at(t->path, t->line, "the row has %lu cells, but the header has %lu", (unsigned long)t->n_cells,
                       (unsigned long)t->n_names + 1);
            t->have_row = 1;
        }
    }
}

void table_distinct(const table *t)
{
    idset seen;
    size_t i;
    memset(&seen, 0, sizeof seen);
    for (i = 0; i < t->n_names; i++)
        if (ids_add(&seen, t->names[i]) != i) die_at(t->path, t->header_line, "two columns are called '%s'", show(t->names[i]));
    ids_free(&seen);
}

void table_close(table *t)
{
    if (t->f != NULL && t->f != stdin) fclose(t->f);
    free(t->in);
    free(t->pending.p);
    free(t->text.p);
    free(t->start);
    free(t->quoted);
    free(t->names);
    arena_free(&t->mem);
    memset(t, 0, sizeof *t);
}

/* ---- writing ------------------------------------------------------------- */

void put_cell(FILE *f, const char *s, size_t n, int sep, int quote)
{
    size_t i;
    if (quote == 0) {
        quote = n == 0 || (n == 2 && memcmp(s, "NA", 2) == 0) || s[0] == '"' || s[0] == ' ' || s[n - 1] == ' ' ||
                memchr(s, sep, n) != NULL || memchr(s, '\n', n) != NULL || memchr(s, '\r', n) != NULL;
    }
    if (quote <= 0) {
        fwrite(s, 1, n, f);
        return;
    }
    putc('"', f);
    for (i = 0; i < n; i++) {
        if (s[i] == '"') putc('"', f);
        putc(s[i], f);
    }
    putc('"', f);
}
