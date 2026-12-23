/*
 * taxonomy.c - lineage strings such as "k__Bacteria; p__Firmicutes".
 *
 * Rules, applied to each name between semicolons, and to each cell of the
 * columns named with --taxonomy:
 *   1. Outer blanks are dropped.
 *   2. A rank prefix is dropped: one of d__ k__ p__ c__ o__ f__ g__ s__ sh__
 *      t__ (lower case), or D_<number>__ as in older SILVA releases.
 *   3. What is left is a missing value when it is empty or, in any case, one
 *      of: NA, unclassified, unassigned, unidentified, unknown,
 *      ambiguous_taxa. Names that only contain such a word, such as
 *      "uncultured bacterium" or "unclassified Bacilli", are kept.
 *
 * Which level a name belongs to:
 *   - When every name in the column has a letter prefix, and each lineage
 *     has its prefixes in order of rank without repeats, the prefix decides.
 *     The levels are the ranks that occur, so "k__A; g__B" leaves the ranks
 *     in between missing.
 *   - Otherwise the position decides. The levels are then called after their
 *     prefixes when every position has one kind of prefix; Kingdom to
 *     Species when there are exactly seven; and Rank1 to RankN otherwise.
 *   - Names given with --ranks replace all this: position decides.
 *
 * SPDX-License-Identifier: MIT
 */
#include "cli.h"

#include <stdlib.h>
#include <string.h>

/* In order of rank. */
static const struct {
    const char *letters, *name;
} RANKS[] = {{"d", "Domain"}, {"k", "Kingdom"}, {"p", "Phylum"}, {"c", "Class"}, {"o", "Order"},
             {"f", "Family"}, {"g", "Genus"}, {"s", "Species"}, {"sh", "Species hypothesis"}, {"t", "Strain"}};
enum { N_RANKS = sizeof RANKS / sizeof RANKS[0] };

int is_lineage_name(const char *name)
{
    static const char *const names[] = {"taxonomy", "taxon", "lineage", "consensuslineage", "consensus lineage",
                                        "consensus_lineage", "classification", NULL};
    const char *const *p;
    for (p = names; *p != NULL; p++)
        if (same_nocase(name, *p)) return 1;
    return 0;
}

const char *rank_letters(const char *name)
{
    int i;
    for (i = 0; i < N_RANKS; i++)
        if (strcmp(name, RANKS[i].name) == 0) return RANKS[i].letters;
    return NULL;
}

/* The rank of the prefix that s begins with, or -1. *skip receives the length
 * of the prefix, which is also set for D_<number>__. */
static int rank_prefix(const char *s, size_t *skip)
{
    size_t n;
    int i;
    *skip = 0;
    for (i = 0; i < N_RANKS; i++) {
        n = strlen(RANKS[i].letters);
        if (strncmp(s, RANKS[i].letters, n) == 0 && s[n] == '_' && s[n + 1] == '_') {
            *skip = n + 2;
            return i;
        }
    }
    if (s[0] == 'D' && s[1] == '_') {
        n = 2 + strspn(s + 2, "0123456789");
        if (n > 2 && s[n] == '_' && s[n + 1] == '_') *skip = n + 2;
    }
    return -1;
}

static int is_placeholder(const char *s)
{
    static const char *const words[] = {"", "NA", "unclassified", "unassigned", "unidentified", "unknown", "ambiguous_taxa", NULL};
    const char *const *p;
    for (p = words; *p != NULL; p++)
        if (same_nocase(s, *p)) return 1;
    return 0;
}

static char *trim(char *s)
{
    char *end;
    while (*s == ' ' || *s == '\t') s++;
    end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t')) end--;
    *end = '\0';
    return s;
}

char *clean_taxon(char *s)
{
    size_t skip;
    s = trim(s);
    rank_prefix(s, &skip);
    s = trim(s + skip);
    return is_placeholder(s) ? NULL : s;
}

/* Cuts the next name off a lineage. Returns NULL after the last one. */
static char *next_name(char **rest)
{
    char *s = *rest, *semi;
    if (s == NULL) return NULL;
    semi = strchr(s, ';');
    if (semi != NULL) *semi = '\0';
    *rest = semi != NULL ? semi + 1 : NULL;
    return trim(s);
}

void split_lineages(lineages *out, const char *const *text, size_t n, const char *ranks)
{
    int by_prefix = ranks == NULL, seen[N_RANKS], level_of[N_RANKS];
    int *at_rank = NULL; /* per position: the rank of its prefix, -1 none yet, -2 mixed */
    size_t cap_at = 0, n_at = 0, depth = 0, i, l, skip;
    strbuf work = {NULL, 0, 0};
    char *rest, *s;

    memset(out, 0, sizeof *out);
    out->n = n;
    memset(seen, 0, sizeof seen);
    for (i = 0; i < n; i++) {
        int last = -1;
        if (text[i] == NULL) continue;
        work.n = 0;
        buf_put(&work, text[i], strlen(text[i]));
        rest = work.p;
        for (l = 0; (s = next_name(&rest)) != NULL; l++) {
            int r = rank_prefix(s, &skip);
            while (l >= n_at) {
                GROW(at_rank, cap_at, n_at + 1);
                at_rank[n_at++] = -1;
            }
            if (*s != '\0') depth = l + 1 > depth ? l + 1 : depth;
            if (r >= 0) {
                if (r <= last) by_prefix = 0;
                last = r;
                seen[r] = 1;
                at_rank[l] = at_rank[l] == -1 || at_rank[l] == r ? r : -2;
            } else if (skip > 0 || !is_placeholder(s)) {
                by_prefix = 0;
            }
        }
    }

    if (depth > 255) die("a lineage has %lu levels; is it a list of names separated by semicolons?", (unsigned long)depth);

    if (ranks != NULL) {
        size_t cap = 0;
        work.n = 0;
        buf_put(&work, ranks, strlen(ranks));
        for (s = work.p; s != NULL;) {
            char *comma = strchr(s, ',');
            if (comma != NULL) *comma = '\0';
            s = trim(s);
            if (*s == '\0') die("--ranks holds an empty name");
            GROW(out->names, cap, out->n_levels + 1);
            out->names[out->n_levels++] = arena_put(&out->mem, s, strlen(s));
            s = comma != NULL ? comma + 1 : NULL;
        }
        if (depth > out->n_levels)
            die("--ranks names %lu levels, but the lineages have up to %lu", (unsigned long)out->n_levels, (unsigned long)depth);
    } else if (by_prefix) {
        out->names = (const char **)cli_alloc(N_RANKS, sizeof *out->names);
        for (l = 0; l < N_RANKS; l++) {
            level_of[l] = (int)out->n_levels;
            if (seen[l]) out->names[out->n_levels++] = RANKS[l].name;
        }
    } else {
        int unique = 1;
        out->n_levels = depth;
        out->names = (const char **)cli_alloc(depth, sizeof *out->names);
        memset(seen, 0, sizeof seen);
        for (l = 0; l < depth; l++) {
            if (at_rank[l] < 0 || seen[at_rank[l]]) {
                unique = 0;
                break;
            }
            seen[at_rank[l]] = 1;
        }
        for (l = 0; l < depth; l++) {
            char name[32];
            sprintf(name, "Rank%lu", (unsigned long)l + 1);
            out->names[l] = unique ? RANKS[at_rank[l]].name : depth == 7 ? RANKS[l + 1].name : arena_put(&out->mem, name, strlen(name));
        }
    }

    if (n > 0 && out->n_levels > SIZE_MAX / n) die("out of memory");
    out->values = (const char **)cli_alloc(out->n_levels * n, sizeof *out->values);
    for (i = 0; i < n; i++) {
        if (text[i] == NULL) continue;
        work.n = 0;
        buf_put(&work, text[i], strlen(text[i]));
        rest = work.p;
        for (l = 0; (s = next_name(&rest)) != NULL; l++) {
            size_t level = l;
            int r = rank_prefix(s, &skip);
            s = clean_taxon(s);
            if (s == NULL) continue;
            if (by_prefix) level = (size_t)level_of[r];
            out->values[level * n + i] = arena_put(&out->mem, s, strlen(s));
        }
    }
    free(at_rank);
    free(work.p);
}

void lineages_free(lineages *l)
{
    free(l->names);
    free(l->values);
    arena_free(&l->mem);
    memset(l, 0, sizeof *l);
}
