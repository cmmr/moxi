#!/bin/sh
# The study of the README, built up one piece at a time. Run it in a copy of this folder,
# with the program `moxi` on the PATH. It makes study.moxi, and prints what the file holds
# after each step. c/cli/tests/run_tests.sh runs it, and compares it with the README.
set -e

# 1. a 16S counts matrix
moxi create -o study.moxi --matrix 16s:sample,asv=counts.tsv \
    --attr matrix/16s/value_type=count
moxi info study.moxi

# 2. sample metadata, with the name of the subject as text
moxi add study.moxi --samples samples.tsv
moxi info study.moxi

# 3. taxonomic ranks
moxi add study.moxi --features asv=taxonomy.tsv \
    --hierarchy asv:taxonomy=Domain,Phylum,Family,Genus
moxi info study.moxi

# 4. a phylogenetic tree
moxi add study.moxi --tree asv=tree.nwk
moxi info study.moxi

# 5. subjects: the text becomes a ref to them
moxi add study.moxi --table subject=subjects.tsv \
    --type 'field/samples/subject=ref(subject)'
moxi info study.moxi

# 6. a proteomics matrix
moxi add study.moxi --matrix protein:sample,protein=proteins.tsv \
    --attr matrix/protein/value_type=intensity --attr matrix/protein/transform=log2 \
    --default 16s
moxi info study.moxi

# 7. three runs of a metabolite panel for each sample
moxi add study.moxi --axis run:other=runs.tsv --type 'field/run/sample=ref(samples)' \
    --matrix metabolite_runs:run,metabolite=metabolite_runs.tsv \
    --matrix metabolite:sample,metabolite=metabolite_means.tsv \
    --attr matrix/metabolite_runs/unit=umol/L --attr matrix/metabolite/unit=umol/L \
    --attr matrix/metabolite/computed_from=metabolite_runs
moxi info study.moxi
