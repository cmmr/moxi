#!/bin/sh
# The study of the README, built up one piece at a time. Run it in a copy of this folder,
# with the program `moxi` on the PATH. It makes study.moxi, and prints what the file holds
# after each step. c/cli/tests/run_tests.sh runs it, and compares it with the README.
set -e

# 1. a 16S counts matrix
moxi create study.moxi --features counts.tsv --name 16s --cols asvs
moxi info study.moxi

# 2. sample metadata, with the name of the subject as text
moxi add study.moxi --metadata samples.tsv
moxi info study.moxi

# 3. taxonomic ranks
moxi add study.moxi \
    --metadata taxonomy.tsv \
    --hierarchy Domain Phylum Family Genus
moxi info study.moxi

# 4. a phylogenetic tree
moxi add study.moxi --tree phylogeny.nwk
moxi info study.moxi

# 5. subjects: the text becomes a ref to them
moxi add study.moxi --metadata subjects.tsv
moxi info study.moxi

# 6. a proteomics matrix
moxi add study.moxi --features proteins.tsv --name proteomics --cols proteins
moxi info study.moxi

# 7. three runs of a metabolite panel for each sample
moxi add study.moxi \
    --metadata runs.tsv \
    --features metabolite_runs.tsv --cols metabolites \
    --features metabolite_means.tsv
moxi info study.moxi

# 8. results: an ordination, a table of tests, and alpha diversity
moxi add study.moxi \
    --results pcoa.tsv --cols pcs \
    --results drug_effect.tsv \
    --metadata alpha.tsv --tag result
moxi info study.moxi

# the same in one command
moxi create study2.moxi \
    --features counts.tsv --name 16s --cols asvs \
    --metadata samples.tsv \
    --metadata taxonomy.tsv \
    --hierarchy Domain Phylum Family Genus \
    --tree phylogeny.nwk \
    --metadata subjects.tsv \
    --features proteins.tsv --name proteomics --cols proteins \
    --metadata runs.tsv \
    --features metabolite_runs.tsv --cols metabolites \
    --features metabolite_means.tsv \
    --results pcoa.tsv --cols pcs \
    --results drug_effect.tsv \
    --metadata alpha.tsv --tag result
