#!/bin/sh
# The study of the README, built up one piece at a time. Run it in a copy of this folder,
# with the program `moxi` on the PATH. It makes study.moxi, and prints what the file holds
# after each step. c/cli/tests/run_tests.sh runs it, and compares it with the README.
set -e

# 1. a 16S counts matrix
moxi create study.moxi --matrix counts.tsv --name 16s --cols asvs
moxi info study.moxi

# 2. sample metadata, with the name of the subject as text
moxi add study.moxi --fields samples.tsv
moxi info study.moxi

# 3. taxonomic ranks
moxi add study.moxi \
    --fields taxonomy.tsv \
    --hierarchy Domain Phylum Family Genus
moxi info study.moxi

# 4. a phylogenetic tree
moxi add study.moxi --tree tree.nwk
moxi info study.moxi

# 5. subjects: the text becomes a ref to them
moxi add study.moxi \
    --axis subjects.tsv \
    --link subject --to subjects
moxi info study.moxi

# 6. a proteomics matrix
moxi add study.moxi --matrix proteins.tsv
moxi info study.moxi

# 7. three runs of a metabolite panel for each sample
moxi add study.moxi \
    --axis runs.tsv --ref sample samples \
    --matrix metabolite_runs.tsv --cols metabolites \
    --matrix metabolites.tsv
moxi info study.moxi

# the same in one command
moxi create study2.moxi \
    --matrix counts.tsv --name 16s --cols asvs \
    --fields samples.tsv \
    --fields taxonomy.tsv \
    --hierarchy Domain Phylum Family Genus \
    --tree tree.nwk \
    --axis subjects.tsv \
    --link subject --to subjects \
    --matrix proteins.tsv \
    --axis runs.tsv --ref sample samples \
    --matrix metabolite_runs.tsv --cols metabolites \
    --matrix metabolites.tsv
