/*
 * taxonomy.c - lineage strings such as "k__Bacteria; p__Firmicutes".
 *
 * The rules are those of moxi_split_lineages (moxi_biom.h). This file has them in the terms
 * of this program: strings that end with a zero, and no way back after an error.
 *
 * SPDX-License-Identifier: MIT
 */
#include "cli.h"
#include "moxi_biom.h"

#include <stdlib.h>
#include <string.h>

int is_lineage_name(const char *name) { return moxi_is_lineage_name(name, strlen(name)); }

char *clean_taxon(char *s)
{
    moxi_str t;
    size_t at;
    t.ptr = s;
    t.len = (uint32_t)strlen(s);
    t = moxi_clean_taxon(t);
    if (t.ptr == NULL) return NULL;
    at = (size_t)(t.ptr - s);
    s[at + t.len] = '\0';
    return s + at;
}

void split_lineages(lineages *out, const char *const *text, size_t n, const char *ranks)
{
    moxi_str *s = (moxi_str *)cli_alloc(n, sizeof *s);
    moxi_lineages l;
    char err[256] = "out of memory";
    size_t i, k;
    memset(out, 0, sizeof *out);
    for (i = 0; i < n; i++) {
        s[i].ptr = text[i];
        s[i].len = text[i] != NULL ? (uint32_t)strlen(text[i]) : 0;
    }
    if (moxi_split_lineages(NULL, s, n, ranks, &l, err, sizeof err) != MOXI_OK) die("%s%s", ranks != NULL ? "--ranks: " : "", err);
    out->n = n;
    out->n_levels = l.n_levels;
    out->names = (const char **)cli_alloc(l.n_levels, sizeof *out->names);
    for (k = 0; k < l.n_levels; k++) out->names[k] = arena_put(&out->mem, l.names[k].ptr, l.names[k].len);
    if (n > 0 && l.n_levels > SIZE_MAX / n) die("out of memory");
    out->values = (const char **)cli_alloc(l.n_levels * n, sizeof *out->values);
    for (i = 0; i < l.n_levels * n; i++)
        if (l.values[i].ptr != NULL) out->values[i] = arena_put(&out->mem, l.values[i].ptr, l.values[i].len);
    moxi_free_lineages(NULL, &l);
    free(s);
}

void lineages_free(lineages *l)
{
    free(l->names);
    free(l->values);
    arena_free(&l->mem);
    memset(l, 0, sizeof *l);
}
