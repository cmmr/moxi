#!/usr/bin/env bash
# Tests of the `moxi` command-line program.
#
#   run_tests.sh MOXI [PYTHON]
#
# MOXI is the program to test. PYTHON, when given, is a Python that can run
# tools/pyref/moxiref.py; every file that `create` writes is then also checked
# by that independent implementation, and the two dumps are compared.
# Works in Git Bash and on Linux. Prints one line per failure and a summary.
set -u
[ $# -ge 1 ] || { echo "usage: run_tests.sh MOXI [PYTHON]" >&2; exit 2; }
abs() { case "$1" in /*|?:*) printf '%s' "$1" ;; *) printf '%s/%s' "$PWD" "$1" ;; esac; }
MOXI=$(abs "$1")
PY=${2:-}
case "$PY" in */*) PY=$(abs "$PY") ;; esac
HERE=$(cd "$(dirname "$0")" && pwd)
REF=$HERE/../../../tools/pyref/moxiref.py
T=$(mktemp -d)
cd "$HERE/data" || exit 2
# Small inputs of single tests are written here as tmp_in*.txt: a program that
# is not of this shell (Windows) cannot open the shell's <(...), nor can one on
# macOS started from a function.
trap 'rm -rf "$T"; rm -f "$HERE"/data/tmp_in*.txt' EXIT

pass=0
fail=0
good() { pass=$((pass + 1)); }
bad() { printf 'FAIL %s\n' "$*"; fail=$((fail + 1)); }

# create NAME ARGS...: builds $T/NAME.moxi and has it checked by everyone.
create() {
    local name=$1 f=$T/$1.moxi
    shift
    rm -f "$f"
    if ! "$MOXI" create "$f" --verbose --file-written 2026-01-02T03:04:05Z "$@" 2> "$T/err"; then
        bad "$name: create: $(cat "$T/err")"
        return
    fi
    cp "$T/err" "$T/$name.said"
    "$MOXI" validate "$f" > /dev/null 2> "$T/err" || { bad "$name: validate: $(cat "$T/err")"; return; }
    "$MOXI" info "$f" > "$T/$name.info" 2> "$T/err" && "$MOXI" info --verbose "$f" > "$T/$name.verbose" 2> "$T/err" || { bad "$name: info: $(cat "$T/err")"; return; }
    if [ -n "$PY" ]; then
        "$PY" "$REF" check --canonical "$f" > /dev/null 2> "$T/err" || { bad "$name: moxiref check: $(cat "$T/err")"; return; }
        "$PY" "$REF" dump "$f" > "$T/py.json"
        "$MOXI" dump "$f" > "$T/c.json"
        cmp -s "$T/py.json" "$T/c.json" || { bad "$name: the dumps differ"; return; }
    fi
    good
}

# same LABEL EXPECTED COMMAND...: compares standard output.
same() {
    local label=$1 want=$2
    shift 2
    "$@" > "$T/got" 2> "$T/err" || { bad "$label: $(cat "$T/err")"; return; }
    printf '%s\n' "$want" > "$T/want"
    if cmp -s "$T/want" "$T/got"; then good; else bad "$label"; diff "$T/want" "$T/got" | head -10; fi
}

# has LABEL TEXT FILE: the file has a line with this text.
has() { if grep -qF -- "$2" "$3"; then good; else bad "$1: no '$2'"; fi; }

# stored LABEL TEXT FILE MATRIX: the line of `moxi info --verbose` about the matrix has this text, which
# says how it is stored.
stored() {
    local got
    got=$("$MOXI" info --verbose "$3" | tr -d '\r' | sed '1,/^matrices$/d' | grep -F -- "── $4 <")
    case "$got" in *"$2"*) good ;; *) bad "$1: no '$2' in '$got'" ;; esac
}

# says LABEL TEXT NAME: a line that `create NAME` printed is exactly this.
# (The temporary folder is written as T in both: MSYS on Windows turns /tmp/... into D:/...)
# (and without the quotes that the program puts around a path with `~`, as Windows' short names have)
plain() { local b; b=$(basename "$T"); sed -e "s|'\\([^ ']*$b[^ ']*\\)'|\\1|g" -e "s|[^ \`']*$b|T|g"; }
says() { if plain < "$T/$3.said" | grep -qxF -- "$(printf '%s\n' "$2" | plain)"; then good; else bad "$1: no '$2' in: $(cat "$T/$3.said")"; fi; }

# refuses STATUS TEXT ARGS...: the program must fail with this status and with
# one message, the last line on standard error, that contains TEXT, and must write no file.
refuses() {
    local status=$1 text=$2 got
    shift 2
    rm -f "$T/none.moxi"
    "$MOXI" "$@" < /dev/null > "$T/out" 2> "$T/err"
    got=$?
    if [ $got -ne "$status" ]; then bad "'$*': status $got, not $status: $(head -2 "$T/err")"
    elif [ "$(grep -c '^moxi: ' "$T/err")" -ne 1 ] || ! tail -n 1 "$T/err" | grep -q '^moxi: '; then bad "'$*': not one message: $(cat "$T/err")"
    elif ! tail -n 1 "$T/err" | grep -qF -- "$text"; then bad "'$*': no '$text' in: $(cat "$T/err")"
    elif [ -e "$T/none.moxi" ]; then bad "'$*': left a file"
    else good; fi
}
N=$T/none.moxi
# a BIOM table with names for its matrix and features, and a plain table of one column for each sample
B="--from biom.tsv --name matrix --cols features"
X="--name matrix --rows features"
TAB=$(printf '\t')

# ---- BIOM tables --------------------------------------------------------------

# `biom convert` writes every number with a decimal point.
create biom $B --store integer
same "biom: the matrix" "samples,OTU_1,OTU_2,OTU_3,OTU_4
s1,0,1,300,0
s2,5,0,0,0
s3,2,0,0,7" "$MOXI" export "$T/biom.moxi" matrix --sep comma
same "biom: samples in columns" "features${TAB}s1${TAB}s2${TAB}s3
OTU_1${TAB}0${TAB}5${TAB}2
OTU_2${TAB}1${TAB}0${TAB}0
OTU_3${TAB}300${TAB}0${TAB}0
OTU_4${TAB}0${TAB}0${TAB}7" "$MOXI" export "$T/biom.moxi" matrix --cols samples
same "biom: the taxonomy" "id${TAB}Kingdom${TAB}Phylum${TAB}Class${TAB}Order${TAB}Family${TAB}Genus${TAB}Species
OTU_1${TAB}Bacteria${TAB}Firmicutes${TAB}Bacilli${TAB}Lactobacillales${TAB}NA${TAB}NA${TAB}NA
OTU_2${TAB}Bacteria${TAB}Bacteroidota${TAB}NA${TAB}NA${TAB}NA${TAB}NA${TAB}NA
OTU_3${TAB}NA${TAB}NA${TAB}NA${TAB}NA${TAB}NA${TAB}NA${TAB}NA
OTU_4${TAB}Archaea${TAB}NA${TAB}NA${TAB}NA${TAB}NA${TAB}NA${TAB}NA" "$MOXI" export "$T/biom.moxi" --metadata features
says "biom: what was found" "biom.tsv: a BIOM table, which becomes the matrix \`matrix\`; its columns are the samples (3), its rows are a new feature axis \`features\` (4)" biom
has "biom: uint16" "<uint16: 3 samples × 4 features" "$T/biom.info"
create biomreal $B
has "a decimal point makes it floating point" "<float64: 3 samples × 4 features" "$T/biomreal.info"
has "a hint at integers" "\`--store integer\` stores integers" "$T/biomreal.said"
# without names, the file gives them
create biomname --from biom.tsv
has "biom: the name of the file" "biom <float64: 3 samples × 4 biom_cols>" "$T/biomname.info"

# BIOM text and back: the second file has the same bytes, so the same content.
"$MOXI" export "$T/biom.moxi" --format biom --to "$T/again.tsv"
create biom2 --from "$T/again.tsv" --name matrix --cols features
if cmp -s "$T/biom.moxi" "$T/biom2.moxi"; then good; else bad "biom: the round trip changed the file"; fi

# BIOM in JSON. biom_format.json is what `biom convert --to-json` makes of biom.tsv.
create biomjson --from biom_format.json --name matrix --cols features --store integer
if cmp -s "$T/biom.moxi" "$T/biomjson.moxi"; then good; else bad "biom json: not the file that the table makes"; fi
"$MOXI" export "$T/biom.moxi" --format biom json --to "$T/again.json"
create biomjson2 --from "$T/again.json" --name matrix --cols features
if cmp -s "$T/biom.moxi" "$T/biomjson2.moxi"; then good; else bad "biom json: the round trip changed the file"; fi
for v in biom_format.json biom.tsv; do
    "$MOXI" create - --file-written 2026-01-02T03:04:05Z --from - --name matrix --cols features --store integer < $v > "$T/pipe.moxi" 2> "$T/err"
    if cmp -s "$T/biom.moxi" "$T/pipe.moxi"; then good; else bad "$v: not the same file from a pipe: $(cat "$T/err")"; fi
done
create rich --from biom_rich.json --name matrix --cols features
same "biom json: the matrix" "features${TAB}s1${TAB}s$(printf '\303\251')2
g1${TAB}0${TAB}1.5
g2${TAB}2${TAB}0
g\"3\"${TAB}NA${TAB}-0.001" "$MOXI" export "$T/rich.moxi" matrix --cols samples
same "biom json: types of metadata" "id${TAB}site${TAB}ph${TAB}fresh${TAB}note${TAB}both
s1${TAB}gut${TAB}7${TAB}true${TAB}\"NA\"${TAB}1
s$(printf '\303\251')2${TAB}\"\"${TAB}6.25${TAB}false${TAB}NA${TAB}one" "$MOXI" export "$T/rich.moxi" --metadata samples
for x in "site <string>" "ph <float64>" "fresh <bool>" "note <string: 1 missing>" "both <string>"; do has "biom json: types of metadata" "$x" "$T/rich.info"; done
same "biom json: lineages without prefixes" "id${TAB}Rank1${TAB}Rank2${TAB}length${TAB}tags
g1${TAB}Bacteria${TAB}Bacilli${TAB}900${TAB}[x;y\\;z]
g2${TAB}Bacteria${TAB}NA${TAB}NA${TAB}[]
g\"3\"${TAB}NA${TAB}NA${TAB}1200${TAB}NA" "$MOXI" export "$T/rich.moxi" --metadata features
has "biom json: its comment" "one of every kind of metadata" "$T/rich.info"
has "biom json: its type" "@feature_type gene" "$T/rich.info"
"$MOXI" export "$T/rich.moxi" --format biom json --to "$T/rich.json"
create rich2 --from "$T/rich.json" --name matrix --cols features
if cmp -s "$T/rich.moxi" "$T/rich2.moxi"; then good; else bad "biom json: the round trip changed the rich table"; fi
printf 'id\tdepth\ns1\t3\n' > "$T/depth.tsv"
create richer --from biom_rich.json --ranks Kingdom "Class, or so" --attr identifier mine --metadata "$T/depth.tsv" --on biom_rich
has "biom json: an attribute has the last word" "@identifier mine" "$T/richer.info"
has "biom json: names for the levels, with a comma" "<hierarchy: Kingdom, Class, or so>" "$T/richer.info"
# metadata `taxon` that is a number is no lineage, next to one that is; and names that differ by case
create taxon --from biom_taxon.json
for x in "taxon <uint16: 2 missing>" "Rank1 <string: 2 missing>" "hierarchy1 <hierarchy: Rank1>"; do has "biom json: a taxon that is a number" "$x" "$T/taxon.info"; done
sed 's/"ph": 7.0/"Site": 3, "site_1": 4, "ph": 7.0/; s/"length": 1200/"length": 1200, "rank1": 5/' biom_taxon.json > "$T/case.json"
create biomcase --from "$T/case.json"
says "biom json: names that differ by case" "moxi: warning: $T/case.json: the column 'Site' becomes the field \`Site_2\`, because another column has that name" biomcase
for x in "Site_2 <uint8: 1 missing>" "site_1 <uint8: 1 missing>" "rank1_1 <uint8: 2 missing>"; do has "biom json: names that differ by case" "$x" "$T/biomcase.info"; done
same "biom: the lineages with their prefixes" "# Constructed from biom file
#OTU ID${TAB}s1${TAB}s2${TAB}s3${TAB}taxonomy
OTU_1${TAB}0${TAB}5${TAB}2${TAB}k__Bacteria; p__Firmicutes; c__Bacilli; o__Lactobacillales; f__; g__; s__
OTU_2${TAB}1${TAB}0${TAB}0${TAB}k__Bacteria; p__Bacteroidota; c__; o__; f__; g__; s__
OTU_3${TAB}300${TAB}0${TAB}0${TAB}k__; p__; c__; o__; f__; g__; s__
OTU_4${TAB}0${TAB}0${TAB}7${TAB}k__Archaea; p__; c__; o__; f__; g__; s__" "$MOXI" export "$T/biom.moxi" --format biom
refuses 2 "--features biom.tsv: this is a BIOM table; read it with --from" create $N --features biom.tsv
refuses 2 "--features biom_rich.json: this is a BIOM table; read it with --from" create $N --features biom_rich.json
refuses 2 "--features everything: this is a folder of moxi text; read it with --from" create $N --features everything
refuses 2 "--from distance.csv: this is neither a BIOM table" create $N --from distance.csv
refuses 2 "--cols names the axis of the features, and \`Sample\` is that of the samples" create $N --from biom.tsv --cols Sample
refuses 2 "--metadata biom_rich.json: this is a BIOM table; read it with --from" create $N $B --metadata biom_rich.json
refuses 2 "'hdf5' is not a form of it; only biom has two" export "$T/biom.moxi" --format biom hdf5
refuses 2 "and --sep has no meaning for it" export "$T/biom.moxi" --format biom json --sep comma
refuses 2 "and --cols has no meaning for it" export "$T/biom.moxi" --format biom --cols samples
refuses 2 "and --cols has no meaning for it" export "$T/biom.moxi" --cols samples --format biom

# The same table with CR LF, with CR, with a byte order mark and no final line end.
sed 's/$/\r/' biom.tsv > "$T/crlf.tsv"
tr '\n' '\r' < biom.tsv > "$T/cr.tsv"
{ printf '\357\273\277'; printf '%s' "$(cat biom.tsv)"; } > "$T/bom.tsv"
for v in crlf cr bom; do
    create "$v" --from "$T/$v.tsv" --name matrix --cols features --store integer
    if cmp -s "$T/biom.moxi" "$T/$v.moxi"; then good; else bad "$v: not the same file"; fi
done

# ---- tables of numbers -----------------------------------------------------------

# the samples come first when the tables have different ones
printf 'id\ns1\ns2\ns3\ns4\n' > "$T/samples.tsv"
create union --metadata "$T/samples.tsv" --from biom.tsv --name 16s --from its.tsv --attr default its
same "union: the second table keeps its samples, in axis order" "its_cols${TAB}s1${TAB}s3${TAB}s4
its1${TAB}NA${TAB}1.5${TAB}0
its2${TAB}NA${TAB}0${TAB}-2
its3${TAB}NA${TAB}0${TAB}0.001" "$MOXI" export "$T/union.moxi" its --cols samples
has "union: samples" "<n = 4>" "$T/union.info"
has "union: default" "its <float64: 3 samples × 3 its_cols, default>" "$T/union.info"
stored "union: some of the samples" "dense, part of 4 × 3, default>" "$T/union.moxi" its
says "union: some of the samples" "its.tsv: a BIOM table, which becomes the matrix \`its\`; its columns are the samples (3 of 4), its rows are a new feature axis \`its_cols\` (3)" union
refuses 1 "biom.tsv: 1 of its 3 samples is not on the axis \`samples\`: 's2'. (When tables have different samples, begin with a table that lists all of them)" create $N --from its.tsv --from biom.tsv
create shared --from biom.tsv --name a --cols otus --from biom.tsv --name b
has "shared: one axis" "3 samples × 4 otus" "$T/shared.info"
says "shared: one axis" "biom.tsv: a BIOM table, which becomes the matrix \`b\`; its columns are the samples (3 of 3), its rows are the feature axis \`otus\` (4 of 4)" shared
has "shared: one taxonomy" "the lineages in biom.tsv are left out, because \`otus\` has the field 'Kingdom' already" "$T/shared.said"
create rows --features by_sample.csv
same "rows" "by_sample_cols${TAB}s1${TAB}s2
f1${TAB}1${TAB}0
f,2${TAB}2${TAB}0
f3${TAB}3${TAB}4" "$MOXI" export "$T/rows.moxi" by_sample --cols samples
create mixed --features by_sample.csv --name x --features r_table.tsv --name y --rows genes --strict
same "mixed: samples in columns are found" "genes${TAB}s1${TAB}s2
f1${TAB}1${TAB}2
f2${TAB}3${TAB}4" "$MOXI" export "$T/mixed.moxi" y --cols samples
create comments --features comments.csv --cols samples
same "comments" "comments_rows${TAB}s1${TAB}s2
f1${TAB}1${TAB}2
f2${TAB}3${TAB}4" "$MOXI" export "$T/comments.moxi" comments --cols samples
create hash --features no_header_comment.tsv --cols samples
same "hash: an identifier with # is quoted" "no_header_comment_rows${TAB}s1
\"#f1\"${TAB}1
f2${TAB}2" "$MOXI" export "$T/hash.moxi" no_header_comment --cols samples

# ---- what moxi finds out from a file ------------------------------------------------

D=$T/detect
mkdir "$D"
printf 'sample\tasv1\tasv2\tasv3\ns1\t1\t2\t3\ns2\t4\t5\t6\ns3\t7\t8\t9\n' > "$D/counts.tsv"
printf 'asv\ts3\ts1\nasv9\t1\t2\nasv8\t3\t4\n' > "$D/turned.tsv"                # samples in columns, and not all
printf 'asv\tpath1\tpath2\nasv1\t1\t0\nasv3\t0\t1\n' > "$D/paths.tsv"           # over the ASVs
printf 'x\ts1\ts2\ts3\ns1\t0\t1\t2\ns2\t1\t0\t3\ns3\t2\t3\t0\n' > "$D/dist.tsv"  # a distance matrix
printf 'x\ts1\ts2\ns1\t0\t1\ns2\t1\t0\ns3\t2\t3\n' > "$D/both.tsv"               # rows and columns are samples, and not the same
printf 'x\ta\tb\nc\t0\t1\n' > "$D/strange.tsv"
printf 'x\tp1\tp2\ns1\t0\t1\ns9\t1\t0\n' > "$D/partly.tsv"
printf 'x\tasv1\tnew\ns1\t0\t1\ns2\t1\t0\n' > "$D/partly2.tsv"
printf 'run\tsample\nr1\ts1\nr2\ts1\nr3\ts2\n' > "$D/runs.tsv"
printf 'run\tm1\tm2\nr1\t0.5\t1\nr2\t0.7\t2\nr3\t0.1\t3\n' > "$D/raw.tsv"
printf 'sample\tm1\tm2\ns1\t0.6\t1.5\ns2\t0.1\t3\n' > "$D/mean.tsv"
printf 'id\tage\ns1\t30\ns3\t40\n' > "$D/ages.tsv"
printf 'id\tage\ns1\t30\ns7\t40\ns8\t41\n' > "$D/more.tsv"
C="--features $D/counts.tsv --cols asvs"
create counts --features "$D/counts.tsv"
says "counts: names from the file" "$D/counts.tsv: a matrix \`counts\`; rows are the samples (3), columns are a new feature axis \`counts_cols\` (3)" counts
has "counts: the matrix" "counts <uint8: 3 samples × 3 counts_cols>" "$T/counts.info"
create detect $C --features "$D/turned.tsv" --features "$D/paths.tsv" --features "$D/dist.tsv" --metadata "$D/ages.tsv"
says "the samples are in the columns" "$D/turned.tsv: a matrix \`turned\`; rows are a new feature axis \`turned_rows\` (2), columns are the samples (2 of 3)" detect
has "and are stored in the rows" "turned <uint8: 2 samples × 2 turned_rows>" "$T/detect.info"
stored "a table with some of the samples" "dense, part of 3 × 2>" "$T/detect.moxi" turned
says "a second matrix over an axis" "$D/paths.tsv: a matrix \`paths\`; rows are the feature axis \`asvs\` (2 of 3), columns are a new feature axis \`paths_cols\` (2)" detect
has "and what --features makes is one of features" "paths_cols <n = 2, features>" "$T/detect.verbose"
says "a square table of the samples" "$D/dist.tsv: a matrix \`dist\`; rows are the samples (3 of 3), columns are the samples (3 of 3)" detect
has "a square table of the samples" "<uint8: 3 samples × 3 samples, symmetric" "$T/detect.info"
says "fields without --on" "$D/ages.tsv: fields of the samples (2 of 3)" detect
has "no matrix is the default by itself" "16s" <(echo 16s)
if grep -q "default" "$T/detect.info"; then bad "a default matrix that nobody asked for"; else good; fi
create square --features "$D/dist.tsv"
has "a square table alone" "<uint8: 3 samples × 3 samples, symmetric" "$T/square.info"
create runs $C --metadata "$D/runs.tsv" --features "$D/raw.tsv" --cols metabolites --features "$D/mean.tsv"
says "runs" "$D/raw.tsv: a matrix \`raw\`; rows are the axis \`runs\` (3 of 3), columns are a new feature axis \`metabolites\` (2)" runs
has "what is measured in runs is a feature" "metabolites <n = 2, features>" "$T/runs.verbose"
has "and the runs are none" "runs <n = 3>" "$T/runs.verbose"
create named --features "$D/strange.tsv" --rows sample --cols "a name, with = and :" --features "$D/strange.tsv" --name again --rows other --cols more
has "--rows and --cols win" "again <uint8: 1 other × 2 more>" "$T/named.info"
says "both are new" "$D/strange.tsv: a matrix \`again\`; rows are a new feature axis \`other\` (1), columns are a new feature axis \`more\` (2)" named
create forced $C --features "$D/both.tsv" --rows samples --cols samples
has "two sides of samples that are not the same" "both <uint8: 3 samples × 2 samples>" "$T/forced.info"
stored "two sides of samples that are not the same" "dense, part of 3 × 3>" "$T/forced.moxi" both
create cols --features "$D/turned.tsv" --rows asvs
has "--rows that are not the samples: the columns are" "turned <uint8: 2 samples × 2 asvs>" "$T/cols.info"
refuses 2 "its 3 rows and its 2 columns are both on the axis \`samples\`; say what they are with --rows and --cols" create $N $C --features "$D/both.tsv"
refuses 2 "neither its rows ('c' ...) nor its columns ('a' ...) are on an axis that is there; the first sample is 's1'" create $N $C --features "$D/strange.tsv"
refuses 1 "partly.tsv: 1 of its 2 rows is not on the axis \`samples\`: 's9' (line 3)" create $N $C --features "$D/partly.tsv"
refuses 1 "partly2.tsv: 1 of its 2 columns is not on the axis \`asvs\`: 'new'. For a new axis, give its name with --cols" create $N $C --features "$D/partly2.tsv"
refuses 1 "raw.tsv: 3 of its 3 rows are not on the axis \`samples\`: 'r1' (line 2), 'r2' (line 3), 'r3' (line 4) (--rows says that they are)" create $N $C --features "$D/raw.tsv" --rows SAMPLE
refuses 1 "'m1', 'm2' (--cols says that they are)" create $N $C --features "$D/mean.tsv" --cols samples
refuses 2 "there are no samples yet, so its rows or its columns must be the samples" create $N --features "$D/mean.tsv" --rows a --cols b
# names are one set for all objects, and letter case does not count
refuses 2 "there is an axis \`asvs\` already; give this one another name with --name" create $N $C --features "$D/mean.tsv" --name asvs
refuses 2 "there is an axis \`asvs\` already, and letter case does not tell two names apart; give this one another name with --name" create $N $C --features "$D/mean.tsv" --name ASVs
refuses 2 "there is a matrix \`mean\` already; give the axis of its columns another name with --cols" create $N $C --features "$D/mean.tsv" --cols mean
refuses 2 "there is an axis \`mean_cols\` already; give the axis of its columns another name with --cols" create $N $C --metadata "$D/runs.tsv" --name mean_cols --no-refs --features "$D/mean.tsv"
refuses 2 "there is an axis \`asvs\` already, and letter case" create $N $C --features "$D/mean.tsv" --cols Asvs
refuses 2 "there is a matrix \`counts\` already; give this one another name with --name" create $N $C --metadata "$D/runs.tsv" --name counts
refuses 2 "there is a matrix \`counts\` already; give this one another name with --name" create $N $C --tree "$(echo '(asv1,asv2);' > "$D/counts.nwk"; echo "$D/counts.nwk")"
refuses 2 "there is a tree \`low\` already" create $N $C --tree "$D/counts.nwk" --name low --metadata "$D/ages.tsv" --hierarchy age --on samples --name low
refuses 2 "the name \`counts_attached_rows\` stands for the fields of one side of a matrix \`counts\`" create $N $C --metadata "$D/runs.tsv" --name counts_attached_rows
refuses 2 "the name \`x_Attached_Cols\` stands for the fields of one side of a matrix \`X\`" create $N $C --metadata "$D/runs.tsv" --name x_Attached_Cols --features "$D/mean.tsv" --name X
refuses 2 "\`Samples\` means the axis of the samples, and nothing else can be called so; give this one another name with --name" create $N $C --features "$D/mean.tsv" --name Samples
refuses 2 "\`sample\` means the axis of the samples" create $N $C --tree "$D/counts.nwk" --name sample
create numbered_names $C --metadata "$D/runs.tsv" --name hierarchy2 --metadata "$D/ages.tsv" --type age string --hierarchy age --on samples --hierarchy age --on samples --tree - < "$D/counts.nwk"
has "names without a file" "hierarchy1 <hierarchy: age>" "$T/numbered_names.info"
has "names without a file: the first that is free" "hierarchy3 <hierarchy: age>" "$T/numbered_names.info"
has "names without a file: a tree from a pipe" "tree1 <tree: rooted>" "$T/numbered_names.info"
refuses 2 "there is a matrix \`counts\` already; give this one another name with --name" create $N $C $C
refuses 2 "its rows match several axes, \`runs\` and \`again\`; say which they are with --rows" create $N $C --metadata "$D/runs.tsv" --metadata "$D/runs.tsv" --name again --features "$D/raw.tsv"
refuses 2 "its first column matches several axes, \`samples\` and \`twins\`; say which it is about with --on, or make a new one with --name" create $N $C --metadata "$D/ages.tsv" --name twins --metadata "$D/ages.tsv"
refuses 1 "more.tsv: 2 of its 3 identifiers are not on the axis \`samples\`: 's7' (line 3), 's8' (line 4); --prune leaves these rows out, and --name makes a new axis of the table" create $N $C --metadata "$D/more.tsv"
refuses 1 "is not on the axis \`samples\`: 'f1'" create $N $C --metadata "$(printf 'id,x\nf1,1\n' > "$T/f1.csv"; echo "$T/f1.csv")" --on Samples
create pruned $C --metadata "$D/more.tsv" --prune
says "--prune" "$D/more.tsv: fields of the samples (1 of 3); 2 rows are left out" pruned

# every spelling of the sample axis
create alias --features "$D/counts.tsv" --rows SAMPLE --metadata "$D/ages.tsv" --on sample --metadata "$D/runs.tsv" --link sample --to Sample \
    --attr description "all of them" --on Samples --tree "$(echo '(s1,(s2,s3));' > "$D/s.nwk"; echo "$D/s.nwk")" --on SAMPLES
has "other spellings of \`samples\`" "samples <n = 3>" "$T/alias.info"
has "other spellings: a ref" "sample <ref → samples>" "$T/alias.info"
has "other spellings: a tree" "<tree: rooted" "$T/alias.info"
same "other spellings: export" "id${TAB}age
s1${TAB}30
s2${TAB}NA
s3${TAB}40" "$MOXI" export "$T/alias.moxi" --metadata SAMPLE
refuses 2 "the samples are there already; --on samples adds fields to them" create $N $C --metadata "$D/ages.tsv" --name Samples

# ---- create and add, and what their arguments look like -------------------------------

cp "$T/counts.moxi" "$T/there.moxi"
refuses 1 "there.moxi: the file exists already; \`moxi add\` adds to it" create "$T/there.moxi" --features "$D/counts.tsv"
if cmp -s "$T/counts.moxi" "$T/there.moxi"; then good; else bad "create changed a file that was there"; fi
refuses 1 "none.moxi: there is no such file; \`moxi create\` makes a new one" add $N --features "$D/counts.tsv"
refuses 2 "standard input cannot be added to" add - --features "$D/counts.tsv"
refuses 2 "create: no file given; it comes first, as in \`moxi create study.moxi --features counts.tsv\`" create --features "$D/counts.tsv"
refuses 2 "the file comes first, as in \`moxi create study.moxi --features counts.tsv\`, and '-o' is none" create -o $N
refuses 2 "unexpected argument '-m' after the file; an action begins with two dashes, as --features does" create $N -m x
refuses 2 "no action; the first must supply the samples, with --features, --metadata or --from" create $N
refuses 2 "no action; the first must supply the samples" create $N --strict
refuses 2 "the first action must supply the samples, with --features, --metadata or --from, and here it is --tree tree.nwk" create $N --tree tree.nwk $C
refuses 2 "and here it is --attr title" create $N --attr title x $C
refuses 2 "and here it is --results typed.csv" create $N --results typed.csv
refuses 2 "add: nothing to add" add "$T/there.moxi"
refuses 2 "nothing to add" add "$T/there.moxi" --step-duration 1
refuses 2 "moxi: add: unknown option '--nothing' (see \`moxi help add\`)" add "$T/there.moxi" --nothing
refuses 2 "moxi: create: unknown option '--nothing' (see \`moxi help create\`)" create $N $C --nothing
refuses 2 "the value of --name is an argument of its own: --name 'x y'" create $N $C "--name=x y"
refuses 2 "the value of --features is an argument of its own: --features 'a=b.tsv'" create $N --features=a=b.tsv
refuses 2 "--name needs one value. A value cannot begin with \`--\`" create $N --features "$D/counts.tsv" --name --cols x
refuses 2 "--type needs two values, and has fewer" create $N --metadata typed.csv --type site
refuses 2 "--attr needs two values or more" create $N $C --attr title
refuses 2 "--name takes one value, and 'b' is one too many; put quotes around a value that has blanks" create $N --features "$D/counts.tsv" --name a b
refuses 2 "--strict takes no value, and 'x' is one too many" create $N $C --strict x
refuses 2 "--cols is given twice for --features" create $N $C --cols x
refuses 2 "--on stands before any action; it is an option of --metadata, --tree, --results, --hierarchy, --link, --attr" create $N --on samples $C
refuses 2 "--on is not an option of --features but of --metadata, --tree, --results, --hierarchy, --link, --attr, and an option stands after its action" create $N $C --on samples
refuses 2 "--file-written is given twice" create $N $C --file-written 2026-01-02T03:04:05Z --file-written 2026-01-02T03:04:05Z
refuses 2 "--features -: standard input has no name; give one with --name" create $N --features -
refuses 2 "the name is empty" create $N --features "$D/counts.tsv" --name ""
# options of the command stand anywhere, and an action can use what an earlier one made and nothing else
"$MOXI" create "$T/order.moxi" --strict $C --file-written 2026-01-02T03:04:05Z --name c 2> "$T/err" || bad "options of the command: $(cat "$T/err")"
create order2 $C --name c --strict
if cmp -s "$T/order.moxi" "$T/order2.moxi"; then good; else bad "options of the command can stand anywhere"; fi
refuses 1 "the column 'sample' refers to the axis \`people\`, and there is none" create $N $C --metadata "$D/runs.tsv" --ref sample people
refuses 2 "--link sample: --to: there is no axis \`people\`" create $N $C --metadata "$D/runs.tsv" --link sample --to people --metadata "$D/ages.tsv" --name people
# an error at the end of a command leaves nothing behind
cp "$T/counts.moxi" "$T/same.moxi"
refuses 2 "nothing is called 'nothing'" add "$T/there.moxi" --metadata "$D/ages.tsv" --metadata "$D/runs.tsv" --attr unit x --on nothing
refuses 2 "nothing is called 'nothing'" create $N $C --metadata "$D/ages.tsv" --metadata "$D/runs.tsv" --attr unit x --on nothing
if cmp -s "$T/same.moxi" "$T/there.moxi"; then good; else bad "an error in the last action changed the file"; fi

# nothing is printed but errors and warnings, unless --verbose is given
"$MOXI" create "$T/quiet.moxi" $C --metadata "$D/runs.tsv" --no-refs > "$T/out" 2>&1 && "$MOXI" add "$T/quiet.moxi" --metadata "$D/ages.tsv" --attr title x >> "$T/out" 2>&1 || bad "quiet: $(cat "$T/out")"
if [ -s "$T/out" ]; then bad "a command that says something by itself: $(cat "$T/out")"; else good; fi
cp "$T/counts.moxi" "$T/loud.moxi"
"$MOXI" add "$T/loud.moxi" --verbose --metadata "$D/ages.tsv" > "$T/out" 2> "$T/loud.said" || bad "--verbose: $(cat "$T/loud.said")"
says "--verbose" "$D/ages.tsv: fields of the samples (2 of 3)" loud
if [ -s "$T/out" ]; then bad "--verbose writes to standard output"; else good; fi
# and the same before an error
"$MOXI" create $N --verbose $C --metadata "$D/ages.tsv" --on nothing > /dev/null 2> "$T/loud.said"
says "--verbose: what was found until the error" "$D/counts.tsv: a matrix \`counts\`; rows are the samples (3), columns are a new feature axis \`asvs\` (3)" loud
if "$MOXI" create $N $C --metadata "$D/ages.tsv" --on nothing 2>&1 | grep -vq "^moxi: "; then bad "an error says more than itself"; else good; fi

# ---- names with blanks, commas, colons, equal signs and other letters --------------------

O1="16S, V4: run=1"
O2="a=b, c:d (é) 'q'"
F1="age, in years: y=1"
# (the files have plain names: Windows allows no colon in one)
cp "$D/counts.tsv" "$D/oddm.tsv"
printf 'sample\t%s\twho\ns1\t30\tp 1, x:y=z\ns2\t40\t\ns3\t50\tp 1, x:y=z\n' "$F1" > "$D/odd.tsv"
printf 'id\tk\np 1, x:y=z\t1\n' > "$D/odda.tsv"
printf 'id\tDomain, old\tGenus: new=1\tp=1\nasv1\tA\tB\t0.5\nasv2\tA\t\t\n' > "$D/taxa.tsv"
create odd --features "$D/oddm.tsv" --name "$O1" --cols "$O2 2" \
    --metadata "$D/odd.tsv" --type "$F1" int16 \
    --metadata "$D/taxa.tsv" --enum "Domain, old" "A" "b, c=d:e" \
    --hierarchy "Domain, old" "Genus: new=1" --name "$O1 h" --level-confidence "Genus: new=1" "p=1" \
    --tree "$(echo '(asv1,asv2);' > "$D/a b.nwk"; echo "$D/a b.nwk")" \
    --metadata "$D/odda.tsv" --name "$O2" \
    --link who --on samples --to "$O2" \
    --attr "my key, a=b: c" "x=1, y:2" --on "$O1" \
    --attr unit "years, or so" --on "$F1" --attr lab:x y --on samples "$F1" \
    --attr method "by hand: =" --on "a b" \
    --attr default "$O1"
has "odd names: the matrix" "$O1 " "$T/odd.info"
has "odd names: the axis" "$O2 2 <n = 3, features>" "$T/odd.verbose"
has "odd names: a ref" "who <ref → $O2: 1 missing>" "$T/odd.info"
has "odd names: the hierarchy" "<hierarchy: Domain, old, Genus: new=1 (p=1)>" "$T/odd.info"
has "odd names: an attribute" "@my key, a=b: c x=1, y:2" "$T/odd.info"
has "odd names: of a field" "@unit years, or so" "$T/odd.info"
has "odd names: of a tree" "@method by hand: =" "$T/odd.info"
has "odd names: the levels" "<enum: 2 levels, 1 missing>" "$T/odd.info"
same "odd names: export" "x: of a tree
(asv1,asv2);" sh -c 'echo "x: of a tree"; "$1" export "$2" "a b"' sh "$MOXI" "$T/odd.moxi" "$O2"
same "odd names: a table" "id${TAB}k
p 1, x:y=z${TAB}1" "$MOXI" export "$T/odd.moxi" --metadata "$O2"
"$MOXI" export "$T/odd.moxi" --all --to "$T/odd-folder"
create odd2 --from "$T/odd-folder" --reencode
if [ "$("$MOXI" dump "$T/odd.moxi" | grep -v sha256)" = "$("$MOXI" dump "$T/odd2.moxi" | grep -v sha256)" ]; then good; else bad "odd names: the folder changed the file"; fi

# ---- lineages ----------------------------------------------------------------

levels() { # NAME LEVELS: creates NAME from NAME.tsv and checks its taxonomy
    create "$1" --from "$1.tsv" --name matrix --cols features
    has "$1" "<hierarchy: $2>" "$T/$1.info"
}
levels lineage7 "Kingdom, Phylum, Class, Order, Family, Genus, Species"
levels lineage3 "Rank1, Rank2, Rank3"
levels lineage8 "Rank1, Rank2, Rank3, Rank4, Rank5, Rank6, Rank7, Rank8"
levels lineage_silva "Rank1, Rank2"
levels lineage_gaps "Domain, Phylum, Genus, Strain"
levels lineage_mixed "Kingdom, Phylum"
same "lineage3: placeholders" "id${TAB}Rank1${TAB}Rank2${TAB}Rank3
a${TAB}Bacteria${TAB}Firmicutes${TAB}unclassified Bacilli
b${TAB}Bacteria${TAB}NA${TAB}NA" "$MOXI" export "$T/lineage3.moxi" --metadata features
same "lineage_gaps: the prefix decides" "id${TAB}Domain${TAB}Phylum${TAB}Genus${TAB}Strain
a${TAB}Bacteria${TAB}NA${TAB}Foo${TAB}NA
b${TAB}Bacteria${TAB}Bar${TAB}Baz${TAB}X1" "$MOXI" export "$T/lineage_gaps.moxi" --metadata features
create ranks --from lineage8.tsv --name matrix --cols features --ranks Domain Supergroup Division Class Order Family Genus Species
has "ranks" "<hierarchy: Domain, Supergroup, Division, Class, Order, Family, Genus, Species>" "$T/ranks.info"
same "lineage3: as BIOM" "# Constructed from biom file
#OTU ID${TAB}s1${TAB}taxonomy
a${TAB}1${TAB}Bacteria; Firmicutes; unclassified Bacilli
b${TAB}2${TAB}Bacteria" "$MOXI" export "$T/lineage3.moxi" --format biom

cut -f 1-4 biom.tsv | sed '1d;s/#OTU ID/id/' > "$T/plain.tsv"
PLAIN="--features $T/plain.tsv --cols samples $X"
refuses 1 "qiime_taxonomy.tsv: 1 of its 4 identifiers is not on the axis \`features\`: 'OTU_9'" create $N $PLAIN --metadata qiime_taxonomy.tsv
create qiime $PLAIN --metadata qiime_taxonomy.tsv --prune
same "qiime taxonomy" "id${TAB}Domain${TAB}Phylum${TAB}Genus${TAB}Confidence
OTU_1${TAB}Bacteria${TAB}Firmicutes${TAB}Lactobacillus${TAB}0.99
OTU_2${TAB}NA${TAB}NA${TAB}NA${TAB}NA
OTU_3${TAB}NA${TAB}NA${TAB}NA${TAB}0.5
OTU_4${TAB}Archaea${TAB}NA${TAB}NA${TAB}1" "$MOXI" export "$T/qiime.moxi" --metadata features
create columns $PLAIN --metadata features.csv --hierarchy Phylum Genus --clean-names
has "columns" "<hierarchy: Phylum, Genus>" "$T/columns.info"
same "columns" "id${TAB}Phylum${TAB}Genus${TAB}Genus_prob${TAB}seq
OTU_1${TAB}Firmicutes${TAB}NA${TAB}0.5${TAB}ACGT
OTU_2${TAB}Bacteroidota${TAB}Bacteroides${TAB}NA${TAB}TTTT
OTU_3${TAB}NA${TAB}NA${TAB}NA${TAB}NA
OTU_4${TAB}NA${TAB}NA${TAB}1${TAB}NA" "$MOXI" export "$T/columns.moxi" --metadata features

# ---- metadata ------------------------------------------------------------------

printf 'id\ns1\ns2\ns3\ns5\n' > "$T/all.tsv" # neither the metadata nor the counts have all
create meta --metadata "$T/all.tsv" --metadata qiime_metadata.tsv $PLAIN
same "metadata" "id${TAB}age${TAB}zip${TAB}ph${TAB}control${TAB}day${TAB}seen${TAB}note
s1${TAB}34${TAB}77030${TAB}6.5${TAB}true${TAB}2020-02-29${TAB}2020-02-29T12:30:00Z${TAB}padded
s2${TAB}NA${TAB}NA${TAB}7${TAB}false${TAB}1969-12-31${TAB}1969-12-31T23:59:59.500000Z${TAB}\"  kept  \"
s3${TAB}NA${TAB}NA${TAB}NA${TAB}NA${TAB}NA${TAB}NA${TAB}NA
s5${TAB}-3${TAB}02139${TAB}NaN${TAB}NA${TAB}NA${TAB}NA${TAB}NA" "$MOXI" export "$T/meta.moxi" --metadata samples
for x in "age <int8: 2 missing>" "zip <string: 2 missing>" "control <bool: 2" \
    "day <date: 2" "seen <datetime: 2" "ph <float64: 1"; do
    has "metadata types" "$x" "$T/meta.info"
done
"$MOXI" export "$T/meta.moxi" --metadata samples --to "$T/meta.tsv"
create meta2 --metadata "$T/meta.tsv" $PLAIN
if cmp -s "$T/meta.moxi" "$T/meta2.moxi"; then good; else bad "metadata: the round trip changed the file"; fi
create map --metadata qiime1_map.tsv
has "map: no matrix, 007 is text" "Plate <string>" "$T/map.info"
"$MOXI" export "$T/map.moxi" --metadata samples --sep comma --to "$T/map.csv"
create map2 --metadata "$T/map.csv"
if cmp -s "$T/map.moxi" "$T/map2.moxi"; then good; else bad "map: the round trip changed the file"; fi
create types --metadata types.tsv
for x in "int <int8>" "big <uint64>" "whole <float64>" "float <float64>" \
    "neg_zero <float64>" "bool <bool>" "date <date>" "bad_date <string>" \
    "text <string>" "none <string: 2 missing>" "s1 <float64>"; do
    has "types" "$x" "$T/types.info"
done
# asking for a number gives the same types, and asking for integers other ones
create types2 --metadata types.tsv --type int number --type whole number --type s1 integer
for x in "int <int8>" "whole <float64>" "s1 <uint32>"; do
    has "types asked for" "$x" "$T/types2.info"
done
if grep -F "quoted <string>" "$T/types.info" | grep -q missing; then bad "types: quoted NA"; else good; fi
create ident --metadata ident.tsv
has "ident: integers beyond int64 are text" "number <string>" "$T/ident.info"
create short --metadata short_rows.tsv
has "short rows" "b <uint8: 2 missing>" "$T/short.info"
create quotes --metadata bad_after_quote.csv --no-quotes
same "no quotes" "id${TAB}a
x${TAB}\"\"\"one\"\" two\"" "$MOXI" export "$T/quotes.moxi" --metadata samples
create sep --metadata "$(printf 'id|a,b\nx|1\n' > "$T/bar.txt"; echo "$T/bar.txt")" --sep '|'
has "sep" "a,b <uint8>" "$T/sep.info"

# ---- trees ---------------------------------------------------------------------

create tree $B --tree tree.nwk
same "tree" "(('OTU_1':0.1,'OTU_2':0.25)0.95:0.05,('OTU_3':0.001,'OTU_4')'Clade_A')'the root':0.01;" \
    "$MOXI" export "$T/tree.moxi" tree
says "tree" "tree.nwk: a tree \`tree\` over \`features\`, with 4 of its 4 entries as tips" tree
"$MOXI" export "$T/tree.moxi" tree --to "$T/tree.nwk"
create tree2 $B --tree "$T/tree.nwk"
if cmp -s "$T/tree.moxi" "$T/tree2.moxi"; then good; else bad "tree: the round trip changed the file"; fi
has "tree: internal nodes" "tree <tree: rooted, 3 internal nodes, branch lengths, node labels, support values>" <("$MOXI" info --verbose "$T/tree.moxi")
has "tree: rooted" "tree <tree: rooted, branch lengths, node labels, support values>" "$T/tree.info"
create poly $B --tree tree_poly.nwk --tree tree_poly_rooted.nwk --name second --on features
has "poly" "tree_poly <tree: unrooted>" "$T/poly.info"
has "poly, marked" "second <tree: rooted>" "$T/poly.info"
same "poly, marked" "[&R] ('OTU_1','OTU_2',('OTU_3','OTU_4'));" "$MOXI" export "$T/poly.moxi" second
create subset $B --tree tree_subset.nwk
same "subset" "('OTU_2':3,('OTU_1':1,'OTU_4':2)'it''s':1);" "$MOXI" export "$T/subset.moxi" tree_subset
create prune $B --tree tree_extra.nwk --prune
same "prune" "((('OTU_1':1)0.9:1)0.7:1,('OTU_2':2):1);" "$MOXI" export "$T/prune.moxi" tree_extra
says "prune" "tree_extra.nwk: a tree \`tree_extra\` over \`features\`, with 2 of its 4 entries as tips; 4 other tips are left out" prune
create blanks --features blanks.tsv --cols samples --tree tree_blanks.nwk --underscores-as-blanks
refuses 1 "--underscores-as-blanks lets" create $N --features blanks.tsv --cols samples --tree tree_blanks.nwk
same "blanks" "('a b':1,('c d':2,'e_f':3):1);" "$MOXI" export "$T/blanks.moxi" tree_blanks

# ---- attributes ------------------------------------------------------------------

create attrs $B --attr title T --attr description "D e" --attr identifier I --attr data_license CC0-1.0 --attr data_owner A B \
    --attr data_citation C --attr file_author F --attr comment x=y --attr lab:run_no 7 --attr Project P --attr 'pH (water)' 6.5 --attr 'cost/run [EUR]=' a \
    --attr depth 1 --attr lab:Run:no 7 --as uint8 --attr one x --sequence --attr two x y --attr days 2020-01-01 2020-01-02 --as date \
    --attr tags 'a;b' --as 'list(string)' --attr empty ""
for x in "@title T" "@description D e" "@identifier I" "@data_license CC0-1.0" \
    "@data_owner A; B" "@data_citation C" "@file_author F" "@comment x=y" \
    "@lab:run_no 7" "@Project P" "@pH (water) 6.5" "@cost/run [EUR]= a" "@depth 1" \
    "@lab:Run:no 7"; do
    has "attributes" "$x" "$T/attrs.info"
done
# what nobody chose is shown with --verbose only
for x in "format                 moxi 0." "sha256                 " "storage                zstd, " "file_writer            moxi-cli" "file_written           2026-01-02T03:04:05Z"; do
    has "attributes: --verbose" "  $x" "$T/attrs.verbose"
    if grep -q "${x%% *}" "$T/attrs.info"; then bad "attributes: '${x%% *}' without --verbose"; else good; fi
done
if [ "$(sed 's/, dense>/>/; s/, sparse .*%)>/>/; s/, features>/>/' "$T/attrs.verbose" | grep -v '^  [a-z]')" = "$(cat "$T/attrs.info")" ]; then good; else bad "info: --verbose does not only add"; fi
if [ "$(sed -n 2p "$T/attrs.info" | cut -c 1-3)" != "$(sed -n 2p "$T/attrs.info")" ] && [ "$(sed -n 1p "$T/biom.info")" = biom.moxi ] && [ "$(sed -n 3p "$T/biom.info")" = axes ]; then good; else bad "info: the first lines: $(head -4 "$T/biom.info")"; fi
for x in "${TAB}lab:run_no${TAB}string${TAB}7" "${TAB}lab:Run:no${TAB}uint8${TAB}7" "${TAB}one${TAB}string[]${TAB}[x]" "${TAB}two${TAB}string[]${TAB}[x;y]" \
    "${TAB}days${TAB}date[]${TAB}[2020-01-01;2020-01-02]" "${TAB}tags${TAB}list(string)${TAB}[a;b]" "${TAB}data_owner${TAB}string[]${TAB}[A;B]"; do
    has "attributes: types" "$x" <("$MOXI" export "$T/attrs.moxi" --attr)
done

# What an attribute is for. All objects have names of their own, and a field can have the name of an
# object or of a field of another owner: `same` is a matrix and a field of the samples, `twice` a field of
# two axes, `side` one of both axes of the matrix `same` and of both sides of `d`, and `only` one of `d`.
printf 'id\tone\ttwice\tsame\ns1\t1\t2\t3\n' > "$D/s.tsv"
printf 'id\ttwice\tlow\nsame1\tx\ty\n' > "$D/f.tsv"
printf 'x\tsame1\ns1\t1\n' > "$D/same.tsv"
printf 'x\ts1\ns1\t1\n' > "$D/d.tsv"
printf 'id\tside\tonly\ns1\t1\t2\n' > "$D/side.tsv"
printf 'id\tside\tcol\nsame1\t1\t2\n' > "$D/side2.tsv"
printf '(same1);' > "$D/t1.nwk"
printf '(s1);' > "$D/t2.nwk"
THINGS="--metadata $D/s.tsv --type same string --type twice string --features $D/same.tsv --cols f --metadata $D/f.tsv --features $D/d.tsv
    --tree $D/t1.nwk --tree $D/t2.nwk --on samples --name alone --hierarchy low --on f --hierarchy twice --on samples --name kind
    --metadata $D/side.tsv --on same --metadata $D/side2.tsv --on same"
targets() { # LABEL OWNER OPTION...: an attribute with these options is for this owner, in a new file and in one that has the things
    local label=$1 owner=$2
    shift 2
    rm -f "$T/x.moxi"
    if ! "$MOXI" create "$T/x.moxi" $THINGS --attr k v "$@" 2> "$T/err"; then bad "$label: $(tail -n 1 "$T/err")"; return; fi
    has "$label: in create" "$owner${TAB}k${TAB}string${TAB}v" <("$MOXI" export "$T/x.moxi" --attr)
    cp "$T/things.moxi" "$T/x.moxi"
    if ! "$MOXI" add "$T/x.moxi" --attr k v "$@" 2> "$T/err"; then bad "$label: add: $(tail -n 1 "$T/err")"; return; fi
    has "$label: in add" "$owner${TAB}k${TAB}string${TAB}v" <("$MOXI" export "$T/x.moxi" --attr)
    if "$MOXI" validate "$T/x.moxi" > /dev/null 2> "$T/err"; then good; else bad "$label: $(cat "$T/err")"; fi
}
create things $THINGS
targets "--on: a matrix" "matrix${TAB}d${TAB}NA" --on d
targets "--on: a matrix, and not a field of that name" "matrix${TAB}same${TAB}NA" --on same
targets "--on: an axis" "axis${TAB}samples${TAB}NA" --on Sample
targets "--on: a field" "axis${TAB}samples${TAB}one" --on one
targets "--on: a field of one side of a matrix" "attached_cols${TAB}same${TAB}col" --on col
targets "--on: a tree" "tree${TAB}alone${TAB}NA" --on alone
targets "--on: a tree that is called after its file" "tree${TAB}t1${TAB}NA" --on t1
targets "--on: a hierarchy" "hierarchy${TAB}kind${TAB}NA" --on kind
targets "--on: a hierarchy without a name of the user's" "hierarchy${TAB}hierarchy1${TAB}NA" --on hierarchy1
targets "--on: a field of an axis" "axis${TAB}f${TAB}twice" --on f twice
targets "--on: a field of the samples" "axis${TAB}samples${TAB}twice" --on SAMPLES twice
targets "--on: a field that has the name of a matrix" "axis${TAB}samples${TAB}same" --on samples same
targets "--on: a field of a matrix" "attached_rows${TAB}same${TAB}only" --on same only
A="create $N $THINGS --attr k v"
refuses 2 "--on: 2 things have a field 'twice'; say which one is meant: --on samples twice, or --on f twice" $A --on twice
refuses 2 "--on: the rows and the columns of the matrix \`same\` both have a field 'side', which this option cannot tell apart; the packages for R and Python can" $A --on side
refuses 2 "--on: the rows and the columns of the matrix \`same\` both have a field 'side'" $A --on same side
refuses 2 "--on: nothing is called 'none': no axis, matrix, tree, hierarchy or field" $A --on none
refuses 2 "--on: nothing is called 'D'" $A --on D
refuses 2 "--on: the axis \`samples\` has no field 'low'" $A --on samples low
refuses 2 "--on: the matrix \`d\` has no field 'low'" $A --on d low
refuses 2 "--on: there is no axis or matrix \`x\`" $A --on x low
refuses 2 "--on: \`alone\` is a tree, and only axes and matrices have fields" $A --on alone low
refuses 2 "--on: \`kind\` is a hierarchy, and only axes and matrices have fields" $A --on kind low
refuses 2 "--on and --on-history both say what it is for; give one" $A --on d --on-history tool
refuses 2 "--on-history: no table of this command gives the history a column 'tool'" $A --on-history tool
refuses 2 "--on takes two values, and 'x' is one too many" $A --on samples one x
refuses 2 "--on takes one value, and 'one' is one too many" create $N $THINGS --hierarchy same --on samples one
for v in --on-matrix --on-axis --on-field --on-tree --on-hierarchy --on-axis-field --on-matrix-side; do refuses 2 "unknown option '$v'" $A $v d; done

# ---- types of columns --------------------------------------------------------------

printf 'id\ts\na\t1\nb\t2\nc\t3\nd\t4\n' > "$T/four.tsv"
FOUR="--features $T/four.tsv --cols samples $X"
create typed --metadata typed.csv --type site enum --type why 'reason(age;enum(not_collected;not_provided))' \
    --ordered grade a b --type tags 'list(string)' --ref twin samples --type age float32 --type n int16 --type Taxon string
same "typed" "id${TAB}site${TAB}age${TAB}age (reason)${TAB}grade${TAB}tags${TAB}twin${TAB}when${TAB}n${TAB}Taxon
a${TAB}gut${TAB}34${TAB}NA${TAB}b${TAB}[x;y]${TAB}b${TAB}2020-01-01${TAB}300${TAB}k__A
b${TAB}skin${TAB}NA${TAB}not_collected${TAB}a${TAB}[]${TAB}a${TAB}NA${TAB}2${TAB}k__B
c${TAB}gut${TAB}NA${TAB}NA${TAB}NA${TAB}[NA;\"\";\\NA]${TAB}NA${TAB}1999-12-31${TAB}7${TAB}NA" "$MOXI" export "$T/typed.moxi" --metadata samples
has "typed: info" "2 missing, 1 with a reason>" "$T/typed.info"
"$MOXI" export "$T/typed.moxi" --all --to "$T/typed"
create typed2 --from "$T/typed" --reencode
if cmp -s "$T/typed.moxi" "$T/typed2.moxi"; then good; else bad "typed: the round trip changed the file"; fi
create typed3 --metadata typed.csv --reason why age --enum site gut skin "a; b" --type Taxon string
has "types: a reason" "age <uint8: 2 missing, 1 with a reason>" "$T/typed3.info"
has "types: levels that no sample has" "site <enum: 3 levels>" "$T/typed3.info"
create reflist --metadata "$(printf 'id\tfrom\ns1\ta;b\ns2\tb\n' > "$T/from.tsv"; echo "$T/from.tsv")" --metadata "$(printf 'id\na\nb\n' > "$T/swabs.tsv"; echo "$T/swabs.tsv")" \
    --metadata "$(printf 'id\tparents\ns1\ta;b\ns2\tb\n' > "$T/par.tsv"; echo "$T/par.tsv")" --ref-list parents swabs
has "types: a list of refs" "parents <list of ref → swabs>" "$T/reflist.info"
create typed_row --metadata typed_row.csv --type age uint8
"$MOXI" export "$T/typed_row.moxi" --to "$T/typed_row"
same "a row of types, and an option that wins" "enum(oral;gut;skin) uint8 reason(age;enum(not_collected)) " sh -c 'grep "^samples.tsv" "$1" | sed 1d | cut -f 5 | tr "\n" " "; echo' sh "$T/typed_row/moxi.tsv"
create untyped --metadata typed.csv
has "text is not turned into an enum" "site <string>" "$T/untyped.info"

# ---- matrices of every kind ---------------------------------------------------------

create big --from big.tsv --store float64
printf 'id\ts1\nf1\t18446744073709551615\nf2\t9007199254740993\n' > "$T/big.tsv"
create exact --features "$T/big.tsv" --cols samples $X
same "integers keep all digits" "$(sed "s/^id/features/" "$T/big.tsv")" "$MOXI" export "$T/exact.moxi" matrix --cols samples
create distance --features distance.csv --keep-nan
has "distance" "<float64: 3 samples × 3 samples, symmetric>" "$T/distance.info"
same "distance: NaN and missing" "samples,a,b,c
a,0,0.5,NA
b,0.5,0,NaN
c,NA,NaN,0" "$MOXI" export "$T/distance.moxi" distance --sep comma
create full --features distance.csv --store full sparse float32
has "full" "distance <float32: 3 samples × 3 samples>" "$T/full.info"
stored "full" "sparse implicit-missing, 5 cells stored" "$T/full.moxi" distance
create lopsided --features lopsided.csv
has "not symmetric" "<float64: 3 samples × 3 samples>" "$T/lopsided.info"
ONE="--metadata $T/samples.tsv" # samples that the matrix has nothing to do with
create member $ONE --results member.tsv --rows genes --cols terms --store bool sparse
has "member" "<bool: 3 genes × 2 terms>" "$T/member.info"
stored "member" "sparse implicit-zero, 3 cells stored" "$T/member.moxi" member
has "member: no features" "terms <n = 2>" "$T/member.verbose"
# sparse, and what is not stored is missing: zeros are stored
printf 'id\ts1\ts2\ts3\nP1\t0\tNA\t2.5\nP2\tNA\tNA\tNA\nP3\t0\t0\tNA\n' > "$T/lfq.tsv"
create lfq --features "$T/lfq.tsv" --cols samples $X --store sparse implicit-missing
has "implicit missing" "<float64: 3 samples × 3 features>" "$T/lfq.info"
stored "implicit missing" "sparse implicit-missing, 4 cells stored" "$T/lfq.moxi" matrix
same "implicit missing: every cell comes back" "$(sed "s/^id/features/" "$T/lfq.tsv")" "$MOXI" export "$T/lfq.moxi" matrix --cols samples
create lfqd --features distance.csv --store sparse implicit-missing --keep-nan
has "implicit missing and symmetric" ", symmetric>" "$T/lfqd.info"
stored "implicit missing and symmetric" "sparse implicit-missing, 5 cells stored" "$T/lfqd.moxi" distance
create lfqb $ONE --features member.tsv --rows genes --cols terms --store bool sparse implicit-missing
stored "implicit missing: false is stored, too" "sparse implicit-missing, 5 cells stored" "$T/lfqb.moxi" member
"$MOXI" export "$T/lfq.moxi" --all --to "$T/lfq.dir"
has "implicit missing in the manifest" "sparse implicit-missing" "$T/lfq.dir/moxi.tsv"
"$MOXI" export "$T/lfq.moxi" --format biom --to "$T/lfq.biom.tsv"
has "implicit missing as a BIOM table" "P1${TAB}0${TAB}NA${TAB}2.5" "$T/lfq.biom.tsv"
"$MOXI" export "$T/lfq.moxi" --format biom json --to "$T/lfq.json"
has "implicit missing as BIOM in JSON, where only zeros can be left out" '"matrix_type": "dense"' "$T/lfq.json"
has "implicit missing as BIOM in JSON" "[0,null,2.5]" "$T/lfq.json"
# the program chooses the smallest: a table of mostly NA, of mostly 0, and one of neither
for v in NA 0; do
    awk -v most=$v 'BEGIN { OFS = "\t"; other = most == "NA" ? "0" : "NA"; h = "id"; for (j = 1; j <= 20; j++) h = h OFS "s" j; print h
        for (i = 1; i <= 20; i++) { r = "P" i
            for (j = 1; j <= 20; j++) r = r OFS ((i + j) % 9 == 0 ? i * j ".5" : (i * j) % 7 == 0 ? other : most)
            print r } }' > "$T/most$v.tsv"
    create "most$v" --features "$T/most$v.tsv" --cols samples $X
done
MOST=$(awk 'BEGIN { for (i = 1; i <= 20; i++) for (j = 1; j <= 20; j++) n += (i + j) % 9 == 0 || (i * j) % 7 == 0; print n }')
stored "mostly missing" "sparse implicit-missing, $MOST cells stored" "$T/mostNA.moxi" matrix
stored "mostly zero" "sparse implicit-zero, $MOST cells stored" "$T/most0.moxi" matrix
for v in dense "sparse implicit-zero" "sparse implicit-missing"; do # and the cells are the same in every way
    create "way_${v##* }" --features "$T/mostNA.tsv" --cols samples $X --store $v
    same "one table, stored as $v" "$(sed "s/^id/features/" "$T/mostNA.tsv")" "$MOXI" export "$T/way_${v##* }.moxi" matrix --cols samples
done
"$MOXI" export "$T/mostNA.moxi" --format biom json --to "$T/mostNA.json"
create mostNA2 --from "$T/mostNA.json" --name matrix --cols features
if cmp -s "$T/mostNA.moxi" "$T/mostNA2.moxi"; then good; else "$MOXI" info "$T/mostNA2.moxi"; bad "implicit missing: from BIOM in JSON"; fi
# BIOM in JSON with a zero that is listed, which is a zero, and a cell that is null
printf '%s' '{"id": null, "format": "Biological Observation Matrix 1.0.0", "format_url": "http://biom-format.org", "type": "OTU table",
"generated_by": "x", "date": "2020-01-01T00:00:00", "matrix_type": "sparse", "matrix_element_type": "float", "shape": [2, 9], "data": [[0,0,0],[0,1,null],[1,3,2.5],[1,4,0]],
"rows": [{"id": "a", "metadata": null}, {"id": "b", "metadata": null}], "columns": [{"id": "s0", "metadata": null}, {"id": "s1", "metadata": null},
{"id": "s2", "metadata": null}, {"id": "s3", "metadata": null}, {"id": "s4", "metadata": null}, {"id": "s5", "metadata": null}, {"id": "s6", "metadata": null},
{"id": "s7", "metadata": null}, {"id": "s8", "metadata": null}]}' > "$T/zeros.json"
create zeros --from "$T/zeros.json" --store sparse implicit-zero
stored "a listed zero is not stored" "sparse implicit-zero, 2 cells stored" "$T/zeros.moxi" zeros
same "a listed zero is not missing" "samples,a,b
s0,0,0
s1,NA,0
s2,0,0
s3,0,2.5
s4,0,0" sh -c "'$MOXI' export '$T/zeros.moxi' zeros --sep comma | head -6"
create chunks $B --chunk-cells 3 --compression none
has "no compression" "storage                not compressed" <("$MOXI" info --verbose "$T/chunks.moxi")
create level $B --compression zstd 19
create level2 --compression zstd $B
create empty $ONE --metadata "$(printf 'id\n' > "$T/nothing.tsv"; echo "$T/nothing.tsv")"
has "an axis without entries" "nothing <n = 0>" "$T/empty.info"

# ---- related tables, and links --------------------------------------------------------

create related --metadata rel_samples.tsv --metadata rel_subjects.tsv --name subjects --metadata rel_drug.tsv --name drugs \
    --metadata rel_medication.tsv --name medications --ref drug drugs --metadata rel_biopsy.tsv --name biopsies --ref of samples \
    --link subject --on samples --to subjects --link subject --on medications --to subjects
has "related: a ref to the samples" "of <ref → samples>" "$T/related.info"
if [ "$(grep -c "subject <ref → subjects" "$T/related.info")" = 2 ]; then good; else bad "related: two links"; fi
if grep -q "^note" "$T/related.said"; then bad "related: a note on what is linked: $(cat "$T/related.said")"; else good; fi
"$MOXI" export "$T/related.moxi" --all --to "$T/related"
create related2 --from "$T/related" --reencode
if [ "$("$MOXI" dump "$T/related.moxi" | grep -v sha256)" = "$("$MOXI" dump "$T/related2.moxi" | grep -v sha256)" ]; then good; else bad "related: the folder changed the file"; fi
# with --no-refs the text stays, and notes say what could be linked, in words that can be run
create hints --metadata rel_samples.tsv --no-refs --metadata rel_subjects.tsv --name subjects --metadata rel_medication.tsv --name medications --no-refs
says "a note" "note: every value of \`samples.subject\` is an identifier of \`subjects\`. To link them: moxi add $T/hints.moxi --link subject --on samples --to subjects" hints
says "a note" "note: every value of \`medications.subject\` is an identifier of \`subjects\`. To link them: moxi add $T/hints.moxi --link subject --on medications --to subjects" hints
has "--no-refs leaves text" "subject <string>" "$T/hints.info"
"$MOXI" add "$T/hints.moxi" --verbose --metadata rel_drug.tsv --name "drugs, all" --no-refs 2> "$T/hints.said" || bad "notes: add: $(cat "$T/hints.said")"
says "a note about a field that the file had" "note: every value of \`medications.drug\` is an identifier of \`drugs, all\`. To link them: moxi add $T/hints.moxi --link drug --to 'drugs, all'" hints
if [ "$(grep -c ^note "$T/hints.said")" = 1 ]; then good; else bad "notes: only what is new: $(cat "$T/hints.said")"; fi
Z=rel_subjects.tsv
refuses 2 "--link: 2 axes have a field 'subject'; say which with one of: --on samples, --on medications" create $N --metadata rel_samples.tsv --metadata $Z --name subjects --metadata rel_medication.tsv --name medications --link subject --to subjects
refuses 2 "--link: no axis has a field 'who'" create $N --metadata rel_samples.tsv --metadata $Z --link who --to rel_subjects
refuses 2 "--link: \`samples\` has no field 'sex'" create $N --metadata rel_samples.tsv --metadata $Z --link sex --on samples --to rel_subjects
refuses 2 "--link subject needs --to AXIS" create $N --metadata rel_samples.tsv --metadata $Z --link subject
refuses 2 "--link: the field \`samples.date\` is neither text nor an enum" create $N --metadata rel_samples.tsv --type date date --metadata $Z --link date --to rel_subjects
refuses 2 "--link: the field \`samples.subject\` refers to the axis \`rel_subjects\` already" create $N --metadata rel_samples.tsv --metadata $Z --link subject --to rel_subjects --link subject --to samples
refuses 1 "rel_samples.tsv:2: --link: 'anna', a value of \`samples.subject\`, is not on the axis \`rel_drug\`" create $N --metadata rel_samples.tsv --metadata rel_drug.tsv --link subject --to rel_drug
create numbers --metadata "$(printf 'id\twho\ns1\t7\ns2\t8\n' > "$T/n.tsv"; echo "$T/n.tsv")" --metadata "$(printf 'id\tx\n7\t1\n8\t2\n' > "$T/people.tsv"; echo "$T/people.tsv")" --link who --to people
has "identifiers that are numbers can be linked while the table is read" "who <ref → people>" "$T/numbers.info"

# ---- adding to a file ------------------------------------------------------------------

printf 'id,ph\ns1,7\ns2,6.5\ns3,7\n' > tmp_in2.txt
create grow --metadata rel_samples.tsv $B --store integer --metadata tmp_in2.txt
cp "$T/grow.moxi" "$T/one.moxi"
hash=$("$MOXI" info --verbose "$T/one.moxi" | awk '$1 == "sha256" { print $2 }')
printf 'id,weight\ns1,60\ns3,80.5\n' > tmp_in3.txt
printf '((OTU_1,OTU_2)x,OTU_3);' > tmp_in4.txt
printf 'id\ts1\ts3\ni1\t1.5\t2\ni2\t0\t1\n' > tmp_in5.txt
"$MOXI" add "$T/one.moxi" --features tmp_in5.txt --name its --metadata rel_drug.tsv --name drugs \
    --metadata rel_medication.tsv --name medications --ref drug drugs --attr value_type intensity --on its --metadata tmp_in3.txt \
    --tree tmp_in4.txt --name second --on features --attr method hand --on second --file-written 2026-01-03T00:00:00Z 2> "$T/err" || bad "add: $(cat "$T/err")"
"$MOXI" validate "$T/one.moxi" > /dev/null && "$MOXI" info "$T/one.moxi" > "$T/one.info"
if [ -n "$PY" ]; then "$PY" "$REF" check --canonical "$T/one.moxi" > /dev/null 2> "$T/err" || bad "add: moxiref check: $(cat "$T/err")"; fi
has "add: from the older file" "derived_from           $hash" <("$MOXI" info --verbose "$T/one.moxi")
has "add: a matrix" "its <float64: 2 samples × 2 its_rows>" "$T/one.info"
stored "add: a matrix" "dense, part of 4 × 2>" "$T/one.moxi" its
has "add: its attribute" "@value_type intensity" "$T/one.info"
has "add: a tree" "second" "$T/one.info"
"$MOXI" export "$T/one.moxi" --history > "$T/one.steps"
has "add: one step, with its actions" '{"actions":[{"features":"its","as":"matrix","rows":"samples","cols":"its_rows"},{"metadata":"drugs","as":"axis","fields":["name"]},{"metadata":"medications","as":"axis","fields":["subject","drug","date","dose"]},{"attr":"value_type","on":"its","value":["intensity"]},{"metadata":"samples","as":"fields","fields":["weight"]},{"tree":"second","as":"tree","on":"features"},{"attr":"method","on":["features","second"],"value":["hand"]}]}' "$T/one.steps"
if [ "$(wc -l < "$T/one.steps")" -eq 2 ]; then good; else bad "add: one row in the history"; fi
has "add: a column" "weight <float64: 2 missing>" "$T/one.info"
same "add: what was there" "$("$MOXI" export "$T/grow.moxi" matrix)" "$MOXI" export "$T/one.moxi" matrix
printf 'id,label\nD1,a\nD2,b\n' > tmp_in6.txt
"$MOXI" add "$T/one.moxi" --from biom.tsv --name again --store integer --metadata tmp_in6.txt --hierarchy label --on drugs --name kind \
    --metadata rel_drug.tsv --name more 2> "$T/err" || bad "add: a second time: $(cat "$T/err")"
has "add: the taxonomy that is there stays" "are left out, because \`features\` has the field 'Kingdom' already" "$T/err"
"$MOXI" info "$T/one.moxi" > "$T/two.info"
has "add: a second time, over an axis that was there" "again <uint16: 3 samples × 4 features" "$T/two.info"
if [ "$("$MOXI" export "$T/one.moxi" --history | wc -l)" -eq 3 ]; then good; else bad "add: two rows in the history"; fi
hash=$("$MOXI" info --verbose "$T/one.moxi" | awk '$1 == "sha256" { print $2 }')
O=$T/one.moxi
refuses 2 "moxi: add: --features tmp_in5.txt: there is a matrix \`its\` already" add "$O" --features tmp_in5.txt --name its
refuses 2 "moxi: add: --file-written: 'today' is not a time" add "$O" --features tmp_in5.txt --file-written today
refuses 2 "moxi: add: --type zz: rel_drug.tsv has no column 'zz' (see \`moxi help add\`)" add "$O" --metadata rel_drug.tsv --type zz string
refuses 2 "there is an axis \`drugs\` already; --on adds fields to it, and --name gives a new one another name" add "$O" --metadata rel_drug.tsv --name drugs
printf 'id,x\ns9,1\n' > tmp_in7.txt
refuses 1 "tmp_in7.txt: 1 of its 1 identifiers is not on the axis \`samples\`: 's9' (line 2)" add "$O" --metadata tmp_in7.txt --on samples
refuses 2 "there is a tree \`second\` already; give this one another name with --name" add "$O" --tree tmp_in4.txt --name second --on features
refuses 2 "there is a hierarchy \`kind\` already" add "$O" --hierarchy label --on drugs --name kind
refuses 2 "--tree tmp_in4.txt: there are several feature axes, \`features\`, \`its_rows\`; say which with --on" add "$O" --tree tmp_in4.txt --name third
refuses 2 "the file has the matrix \`its\` already; its rows and columns can get fields only in the command that adds it" add "$O" --metadata tmp_in3.txt --on its
refuses 2 "--clean-names: the file has the field 'label' already, and it stays as it is" add "$O" --hierarchy label --on drugs --name kind2 --clean-names
refuses 2 "--derived-from is for \`moxi create\`" add "$O" --features tmp_in5.txt --name x --derived-from "$O"
refuses 2 "--history is for \`moxi create\`" add "$O" --history history.csv
if "$MOXI" info --verbose "$O" | grep -q "$hash"; then good; else bad "add: a failure changed the file"; fi
# an attribute of something that the file has, new or in place of another
"$MOXI" add "$O" --attr value_type other --on its --attr unit kg --on weight --attr method "by eye" --on second --attr title T 2> "$T/err" || bad "add: attributes: $(cat "$T/err")"
"$MOXI" validate "$O" > /dev/null 2> "$T/err" || bad "add: attributes: $(cat "$T/err")"
"$MOXI" export "$O" --attr > "$T/attrs.tsv"
for x in "matrix${TAB}its${TAB}NA${TAB}value_type${TAB}string${TAB}other" "axis${TAB}samples${TAB}weight${TAB}unit${TAB}string${TAB}kg" "tree${TAB}second${TAB}NA${TAB}method${TAB}string${TAB}by eye" "${TAB}title${TAB}string${TAB}T"; do
    has "add: attributes" "$x" "$T/attrs.tsv"
done
if grep -q "intensity\|hand" "$T/attrs.tsv"; then bad "add: the older value of an attribute stayed"; else good; fi
# a folder, and what the file has of it
"$MOXI" export "$T/related.moxi" --all --to "$T/more-folder"
sed -i.bak "s/${TAB}biopsies/${TAB}probes/g" "$T/more-folder/moxi.tsv"
cp "$T/related.moxi" "$T/merged.moxi"
create bare --metadata "$T/samples.tsv" --attr title mine
"$MOXI" add "$T/bare.moxi" --from "$T/more-folder" 2> "$T/err" || bad "add --from: $(cat "$T/err")"
"$MOXI" validate "$T/bare.moxi" > /dev/null && "$MOXI" info "$T/bare.moxi" > "$T/bare.info"
has "add --from a folder: an axis that was there" "samples <n = 4>" "$T/bare.info"
has "add --from a folder: its fields" "subject <ref → subjects: 1 missing>" "$T/bare.info"
has "add --from a folder: new axes" "probes " "$T/bare.info"
has "add --from a folder: what was read" "$("$MOXI" info --verbose "$T/related.moxi" | sed -n 's/^  sha256 *//p')" <("$MOXI" export "$T/bare.moxi" --history)
has "add --from a folder: the title stays" "@title mine" "$T/bare.info"
create beside $ONE --from "$T/related" --features "$D/mean.tsv" --cols x
has "--from a folder beside other actions" "medications <n = 3>" "$T/beside.info"

# a column that the file has as text becomes a ref
printf 'id\twho\tsite\tn\nS1\tanna\tgut\t1\nS2\t\tskin\t2\nS3\tben\tgut\t3\n' > tmp_in15.txt
printf 'id\theight\nben\t180\nanna\t170\ncarla\t165\n' > tmp_in16.txt
create text --metadata tmp_in15.txt --enum site oral gut skin --attr lab:note x --on who
# adds LABEL ARGS...: adds to a copy of that file, $T/linked.moxi, and has it checked.
adds() {
    local label=$1
    shift
    cp "$T/text.moxi" "$T/linked.moxi"
    if ! "$MOXI" add "$T/linked.moxi" "$@" 2> "$T/err" || ! "$MOXI" validate "$T/linked.moxi" > /dev/null 2> "$T/err"; then
        bad "$label: $(cat "$T/err")"
        return
    fi
    if [ -n "$PY" ] && ! "$PY" "$REF" check --canonical "$T/linked.moxi" > /dev/null 2> "$T/err"; then bad "$label: moxiref check: $(cat "$T/err")"; fi
    "$MOXI" info "$T/linked.moxi" > "$T/linked.info"
    "$MOXI" export "$T/linked.moxi" --history > "$T/linked.tsv"
}
adds "link" --metadata tmp_in16.txt --name people --link who --to people
has "link" "who <ref → people: 1 missing>" "$T/linked.info"
has "link: the attributes of the field stay" "@lab:note x" "$T/linked.info"
has "link: the step" '{"actions":[{"metadata":"people","as":"axis","fields":["height"]},{"link":"who","on":"samples","to":"people"}]}' "$T/linked.tsv"
same "link: the values" "id${TAB}who${TAB}site${TAB}n
S1${TAB}anna${TAB}gut${TAB}1
S2${TAB}NA${TAB}skin${TAB}2
S3${TAB}ben${TAB}gut${TAB}3" "$MOXI" export "$T/linked.moxi" --metadata samples
refuses 2 "--link: the field \`samples.who\` refers to the axis \`people\` already" add "$T/linked.moxi" --link who --to people
# an enum, whose level `oral` no sample has, and an axis that the file has already
printf 'id\tcm\ngut\t700\nskin\t0.2\n' > tmp_in17.txt
adds "link: before" --metadata tmp_in17.txt --name places
"$MOXI" add "$T/linked.moxi" --link site --to places 2> "$T/err" || bad "link: an enum: $(cat "$T/err")"
has "link: an enum" "site <ref → places>" <("$MOXI" info "$T/linked.moxi")
# what cannot be linked changes nothing
L=$T/text.moxi
cp "$L" "$T/same.moxi"
printf 'id\nanna\n' > tmp_in19.txt
refuses 1 "moxi: 'ben', a value of the field 'samples.who', is not on the axis 'people'" add "$L" --metadata tmp_in19.txt --name people --link who --to people
refuses 2 "--link: the field \`samples.n\` is neither text nor an enum" add "$L" --metadata tmp_in16.txt --name people --link n --to people
if cmp -s "$L" "$T/same.moxi"; then good; else bad "link: a failure changed the file"; fi
create level3 --metadata tmp_in15.txt --metadata tmp_in17.txt --name sites --hierarchy site --on samples --name place
refuses 1 "a level must be a string or enum field" add "$T/level3.moxi" --link site --to sites
refuses 2 "the field \`samples.site\` is a level of a hierarchy, and stays text" create $N --metadata tmp_in15.txt --metadata tmp_in17.txt --name sites --hierarchy site --on samples --link site --to sites

# the default matrix: of the file, of the same step, and another one in its place
cp "$T/grow.moxi" "$T/default.moxi"
"$MOXI" add "$T/default.moxi" --attr default matrix 2> "$T/err" || bad "default: $(cat "$T/err")"
has "default: alone" "default${TAB}string${TAB}matrix" <("$MOXI" export "$T/default.moxi" --attr) # (`info` marks it among several)
"$MOXI" add "$T/default.moxi" --features tmp_in5.txt --name its 2> "$T/err" || bad "default: $(cat "$T/err")"
has "default: a step that does not set it leaves it" ", default>" <("$MOXI" info "$T/default.moxi" | grep "── matrix <")
"$MOXI" add "$T/default.moxi" --attr default its 2> "$T/err" || bad "default: another one: $(cat "$T/err")"
"$MOXI" validate "$T/default.moxi" > /dev/null 2> "$T/err" || bad "default: another one: $(cat "$T/err")"
if [ -n "$PY" ]; then "$PY" "$REF" check --canonical "$T/default.moxi" > /dev/null 2> "$T/err" || bad "default: moxiref check: $(cat "$T/err")"; fi
"$MOXI" info "$T/default.moxi" > "$T/default.info"
has "default: a new one" "its <float64: 2 samples × 2 its_rows, default>" "$T/default.info"
if [ "$(grep -c ", default>$" "$T/default.info")" = 1 ]; then good; else bad "default: the older one has gone"; fi
same "BIOM: the matrix that the attribute names" "$("$MOXI" export "$T/default.moxi" its --format biom)" "$MOXI" export "$T/default.moxi" --format biom
same "BIOM: no default: the first matrix" "$("$MOXI" export "$T/shared.moxi" a --format biom)" "$MOXI" export "$T/shared.moxi" --format biom
hash=$("$MOXI" info --verbose "$T/default.moxi" | awk '$1 == "sha256" { print $2 }')
refuses 2 "moxi: --attr: default: there is no matrix \`x\`" add "$T/default.moxi" --attr default x
refuses 2 "there is no matrix \`c\`" create $N $B --attr default c
if "$MOXI" info --verbose "$T/default.moxi" | grep -q "$hash"; then good; else bad "default: a failure changed the file"; fi

# what the command line says about the step
M="--features tmp_in5.txt"
cp "$T/grow.moxi" "$T/four.moxi"
"$MOXI" add "$T/four.moxi" $M --file-written 2026-01-03T00:00:00Z 2> "$T/err" || bad "add: a step without details: $(cat "$T/err")"
same "add: no details, and of their columns only the inputs" "step${TAB}time${TAB}tool${TAB}version${TAB}action${TAB}parameters${TAB}inputs" sh -c '"$1" export "$2" --history | sed -n 1p' sh "$MOXI" "$T/four.moxi"
hash=$("$MOXI" info --verbose "$T/four.moxi" | awk '$1 == "sha256" { print $2 }')
first=$("$MOXI" info --verbose "$T/grow.moxi" | awk '$1 == "sha256" { print $2 }')
cp "$T/four.moxi" "$T/before.moxi"
"$MOXI" add "$T/four.moxi" --metadata rel_drug.tsv --step-citation 10.1/x --step-citation "A. Person; 2025" --step-input "$T/four.moxi" \
    --step-input "$T/grow.moxi" --step-environment '{"os":"linux"}' --step-duration 0.5 2> "$T/err" || bad "add: details of a step: $(cat "$T/err")"
# (the file itself is there once, also when the caller names it); the reference implementation adds the same row
if [ -n "$PY" ]; then
    "$PY" - "$(dirname "$REF")" "$T/before.moxi" "$T/four.moxi" "$hash" "$first" <<'END' 2> "$T/err" && good || bad "add: the row of moxiref: $(cat "$T/err")"
import sys
sys.path.insert(0, sys.argv[1])
import moxiref as mx
old, new = mx.read(sys.argv[2]), mx.read(sys.argv[3])
steps = lambda m: [f for f in m["fields"] if f["owner_type"] == "history"]
same = {f["name"] for f in steps(old)} - {"inputs"}
said = {f["name"]: f["values"]["data"][-1] for f in steps(new) if f["name"] in same}
want = mx.add_step(old, **said, citations=["10.1/x", "A. Person; 2025"], inputs=sys.argv[4:], environment='{"os":"linux"}', duration=0.5)
assert steps(want) == steps(new), (steps(want), steps(new))
END
fi
third=$("$MOXI" info --verbose "$T/four.moxi" | awk '$1 == "sha256" { print $2 }')
"$MOXI" add "$T/four.moxi" --metadata rel_drug.tsv --name more --step-duration 0 2> "$T/err" || bad "add: a duration of 0: $(cat "$T/err")"
if [ -n "$PY" ]; then "$PY" "$REF" check --canonical "$T/four.moxi" > /dev/null 2> "$T/err" || bad "add: details of a step: moxiref check: $(cat "$T/err")"; fi
same "add: details of a step" "inputs${TAB}citations${TAB}environment${TAB}duration
[$first]${TAB}NA${TAB}NA${TAB}NA
[$hash;$first]${TAB}[10.1/x;A. Person\\; 2025]${TAB}{\"os\":\"linux\"}${TAB}0.5
[$third]${TAB}NA${TAB}NA${TAB}0" sh -c '"$1" export "$2" --history | cut -f 7-' sh "$MOXI" "$T/four.moxi"
O=$T/four.moxi
refuses 2 "--step-duration needs a number of seconds, not 'fast'" add "$O" $M --name x --step-duration fast
refuses 2 "--step-duration needs a number of seconds, not '-1'" add "$O" $M --name x --step-duration -1
refuses 2 "--step-duration is given twice" add "$O" $M --name x --step-duration 1 --step-duration 2
refuses 2 "--step-environment is given twice" add "$O" $M --name x --step-environment a --step-environment b
refuses 1 "cannot open" add "$O" $M --name x --step-input "$T/none.moxi"
refuses 1 "biom.tsv" add "$O" $M --name x --step-input biom.tsv
# `create` writes no step, unless an option says something about one
if "$MOXI" info "$T/grow.moxi" | grep -q "^history"; then bad "create: a step that nobody asked for"; else good; fi
create step $B --step-citation 10.1/x --step-citation "B; 2" --step-duration 2.5 --step-input "$T/grow.moxi"
same "create: a step" "step${TAB}time${TAB}tool${TAB}version${TAB}action${TAB}parameters${TAB}citations${TAB}inputs${TAB}duration
1${TAB}2026-01-02T03:04:05Z${TAB}moxi-cli${TAB}$("$MOXI" --version | cut -d' ' -f2)${TAB}create${TAB}{\"actions\":[{\"from\":\"matrix\",\"as\":\"matrix\",\"rows\":\"samples\",\"cols\":\"features\"}]}${TAB}[10.1/x;B\\; 2]${TAB}[$first]${TAB}2.5" "$MOXI" export "$T/step.moxi" --history
create step2 $B --history history.csv --step-environment here
"$MOXI" export "$T/step2.moxi" --history --sep comma > "$T/step2.csv"
has "create: a step after those of a table" "3,2026-01-02T03:04:05Z,moxi-cli,create," "$T/step2.csv"
has "create: the steps of the table" "1,2020-01-01T00:00:00Z,dada2,denoise,NA,NA" "$T/step2.csv"

# hashes that are none, which another program has left in a file, are no reason to refuse it
if [ -n "$PY" ]; then
    "$PY" - "$(dirname "$REF")" "$T/grow.moxi" "$T/odd.moxi" <<'END' 2> "$T/err" || bad "add: making a file with odd hashes: $(cat "$T/err")"
import sys
sys.path.insert(0, sys.argv[1])
import moxiref as mx
m = mx.read(sys.argv[2])
del m["sha256"]
mx._set_file_attribute(m["attributes"], "derived_from", mx.array("string", ["x.moxi"]), scalar=False)
m["fields"].append({"name": "inputs", "owner_type": "history", "owner": 0, "values": mx.array("list", [0, 1], child=mx.array("string", ["y.moxi"])), "reason": None})
open(sys.argv[3], "wb").write(mx._build(m, codec="zstd", level=9))
END
    "$MOXI" validate "$T/odd.moxi" > /dev/null 2> "$T/err" || bad "odd hashes: $(cat "$T/err")"
    hash=$("$MOXI" info --verbose "$T/odd.moxi" | awk '$1 == "sha256" { print $2 }')
    "$MOXI" add "$T/odd.moxi" $M --step-input "$T/grow.moxi" 2> "$T/err" || bad "add: to a file with odd hashes: $(cat "$T/err")"
    has "add: odd hashes stay" "[y.moxi]" <("$MOXI" export "$T/odd.moxi" --history)
    has "add: and the new one is there, after that of the file" "[$hash;$first]" <("$MOXI" export "$T/odd.moxi" --history)
    "$MOXI" export "$T/odd.moxi" --all --to "$T/odd" 2> "$T/err" || bad "odd hashes: export: $(cat "$T/err")"
    refuses 1 "\`inputs\` lists the SHA-256 of files" create $N --from "$T/odd" # but who writes them anew is told
    refuses 1 "\`inputs\` lists the SHA-256 of files" create $N --from "$T/odd" --reencode
    rm -r "$T/odd.moxi" "$T/odd"
fi

# ---- what a file is for ----------------------------------------------------------------

P=$T/purpose
mkdir "$P"
printf 'sample\ta1\ta2\ta3\ns1\t1\t2\t3\ns2\t4\t5\t6\ns3\t7\t8\t9\n' > "$P/counts.tsv"
printf 'sample\tsubject\tday\ns1\tanna\t0\ns2\tanna\t14\ns3\t\t0\n' > "$P/samples.tsv"
printf 'subject\tsex\tmother\nanna\tf\t\nben\tm\tanna\n' > "$P/subjects.tsv"
printf 'subject\tcity\nanna\tUtrecht\nben\tGhent\ncarl\tLyon\n' > "$P/people.tsv"
printf 'gene\tlength\ng1\t900\ng2\t1200\n' > "$P/genes.tsv"
printf 'sample\tg1\tg2\ns1\t1\t2\ns2\t3\t4\n' > "$P/expression.tsv"
printf 'gene\tr1\tr2\ng1\t1\t2\ng2\t3\t4\n' > "$P/by_run.tsv"
printf 'run\tsample\nr1\ts1\nr2\ts2\n' > "$P/runs.tsv"
printf 'sample\tPC1\tPC2\ns1\t0.5\t1\ns2\t-0.5\t2\ns3\t0\t-3\n' > "$P/pcoa.tsv"
printf 'x\ts1\ts2\ts3\ns1\t0\t1\t2\ns2\t1\t0\t3\ns3\t2\t3\t0\n' > "$P/bray.tsv"
printf 'asv\tlfc\tp\na1\t1.5\t0.01\na3\t-2\t0.5\n' > "$P/tests.tsv"
printf 'asv\tterm\tp\na1\tday\t0.1\na1\tdrug\t0.2\na2\tday\t0.3\n' > "$P/terms.tsv"
printf 'term\tR2\nday\t0.1\ndrug\t0.2\n' > "$P/model.tsv"
printf 'pair\tfirst\tsecond\tdistance\nx\ts1\ts2\t0.5\ny\ts2\ts3\t0.1\n' > "$P/pairs.tsv"
printf 'sample\tshannon\nS\t1\ns1\t1.5\ns2\t2\ns3\t3\n' | sed 2d > "$P/alpha.tsv"
printf '((s1:1,s2:1):2,s3:3);' > "$P/clusters.nwk"
K="--features $P/counts.tsv --cols asvs"

# the options that name shapes are not there
for v in "--matrix x" "--axis x" "--fields x" --feature --not-feature --samples-in-rows --samples-in-columns; do
    refuses 2 "create: unknown option '${v%% *}'" create $N $K $v
    refuses 2 "add: unknown option '${v%% *}'" add "$T/counts.moxi" $v
done

# --features
# (no paths in what is expected: Windows writes them in its own form, and long ones are cut)
refuses 2 ": this is a tree; read it with --tree, or with --results" create $N --features "$P/clusters.nwk"
refuses 1 "subjects.tsv:2: 'f' is not a number (column 'sex'); --features reads numbers, and --metadata a table with columns of text" create $N $K --features "$P/subjects.tsv"
# an axis that --metadata made is not one of features until --features uses it, in the same command or later
create turned $K --metadata "$P/genes.tsv" --features "$P/expression.tsv"
says "--metadata: a new axis" "$P/genes.tsv: a new axis \`genes\` (2)" turned
says "--features turns an axis" "$P/expression.tsv: a matrix \`expression\`; rows are the samples (2 of 3), columns are the axis \`genes\` (2 of 2), a feature axis from now on" turned
has "--features turns an axis" "genes <n = 2, features>" "$T/turned.verbose"
create unturned $K --metadata "$P/genes.tsv"
has "--metadata: an axis that is not one of features" "genes <n = 2>" "$T/unturned.verbose"
# addto NAME ARGS...: adds to $T/NAME.moxi, and has it checked.
addto() {
    local name=$1 f=$T/$1.moxi
    shift
    if ! "$MOXI" add "$f" --verbose "$@" 2> "$T/$name.said" || ! "$MOXI" validate "$f" > /dev/null 2> "$T/err"; then bad "$name: add: $(cat "$T/$name.said")"; return; fi
    "$MOXI" info "$f" > "$T/$name.info"
    "$MOXI" info --verbose "$f" > "$T/$name.verbose"
    if [ -n "$PY" ] && ! "$PY" "$REF" check --canonical "$f" > /dev/null 2> "$T/err"; then bad "$name: moxiref check: $(cat "$T/err")"; else good; fi
}
addto unturned --features "$P/expression.tsv"
says "--features turns an axis of the file" "$P/expression.tsv: a matrix \`expression\`; rows are the samples (2 of 3), columns are the axis \`genes\` (2 of 2), a feature axis from now on" unturned
has "--features turns an axis of the file" "genes <n = 2, features>" "$T/unturned.verbose"
addto unturned --features "$P/expression.tsv" --name again --results "$P/expression.tsv" --name fitted
says "and then it is one" "$P/expression.tsv: a matrix \`again\`; rows are the samples (2 of 3), columns are the feature axis \`genes\` (2 of 2)" unturned
has "and stays one" "genes <n = 2, features>" "$T/unturned.verbose"
# neither side is the samples: the columns turn, unless they belong to samples
create byrun $K --metadata "$P/runs.tsv" --metadata "$P/genes.tsv" --features "$P/by_run.tsv"
says "runs do not become features" "$P/by_run.tsv: a matrix \`by_run\`; rows are the axis \`genes\` (2 of 2), a feature axis from now on, columns are the axis \`runs\` (2 of 2)" byrun
create byrun2 $K --metadata "$P/runs.tsv" --type sample string --no-refs --metadata "$P/genes.tsv" --features "$P/by_run.tsv"
says "the columns turn" "$P/by_run.tsv: a matrix \`by_run\`; rows are the axis \`genes\` (2 of 2), columns are the axis \`runs\` (2 of 2), a feature axis from now on" byrun2
# the table of a BIOM file lists features
create biomturn --metadata "$(cut -f 1,2 biom.tsv | sed '1d;s/#OTU ID/otu/' > "$P/otus.tsv"; printf 'id\ns1\ns2\ns3\n' > "$P/three.tsv"; echo "$P/three.tsv")" --metadata "$P/otus.tsv" --from biom.tsv
says "--from turns an axis" "biom.tsv: a BIOM table, which becomes the matrix \`biom\`; its columns are the samples (3 of 3), its rows are the axis \`otus\` (4 of 4), a feature axis from now on" biomturn

# --metadata
create about $K --metadata "$P/samples.tsv" --metadata "$P/genes.tsv" --metadata "$P/genes.tsv" --name genes2 --metadata "$P/samples.tsv" --name visits --no-refs
says "--metadata: fields" "$P/samples.tsv: fields of the samples (3 of 3)" about
says "--name makes an axis" "$P/genes.tsv: a new axis \`genes2\` (2)" about
says "--name makes an axis, also when one matches" "$P/samples.tsv: a new axis \`visits\` (3)" about
refuses 1 "people.tsv: 1 of its 3 identifiers is not on the axis \`subjects\`: 'carl' (line 4); --prune leaves these rows out, and --name makes a new axis of the table" create $N $K --metadata "$P/subjects.tsv" --metadata "$P/people.tsv"
refuses 2 "--on: there is no axis or matrix \`genes\`" create $N $K --metadata "$P/genes.tsv" --on genes
refuses 1 "2 of its 2 identifiers are not on the axis \`asvs\`: 'g1' (line 2), 'g2' (line 3); --prune leaves these rows out" create $N $K --metadata "$P/genes.tsv" --on asvs
refuses 2 "--on names an axis that is there, and --name a new one; give one of them" create $N $K --metadata "$P/genes.tsv" --on asvs --name genes
refuses 2 "--on names a matrix that is there, and --name a new axis; give one of them" create $N $K --metadata "$P/alpha.tsv" --on counts --name x
refuses 2 "--prune leaves out rows about entries that are not there, and --name makes a new axis of all rows" create $N $K --metadata "$P/genes.tsv" --prune --name genes
refuses 2 "and no identifier of this table ('g1' ...) is on an axis" create $N $K --metadata "$P/genes.tsv" --prune
refuses 2 "there are no samples yet, so this table is about them, and --name says otherwise" create $N --metadata "$P/genes.tsv" --name genes
refuses 2 "there are no samples yet, so this table is about them, and --on says otherwise" create $N --metadata "$P/genes.tsv" --on genes
refuses 2 "there is an axis \`asvs\` already; --on adds fields to it, and --name gives a new one another name" create $N $K --metadata "$(cp "$P/genes.tsv" "$P/asvs.tsv"; echo "$P/asvs.tsv")"
refuses 2 "and none of its identifiers is one of them; --on samples says that it is about them" create $N $K --metadata "$(mkdir "$P/x"; cp "$P/genes.tsv" "$P/x/samples.tsv"; echo "$P/x/samples.tsv")"
refuses 2 ": this is a tree" create $N $K --metadata "$P/clusters.nwk"
"$MOXI" create "$T/piped.moxi" --verbose $K --metadata - --name genes < "$P/genes.tsv" 2> "$T/piped.said" || bad "--metadata -: $(cat "$T/piped.said")"
says "--metadata -" "standard input: a new axis \`genes\` (2)" piped
"$MOXI" create "$N" $K --metadata - < "$P/clusters.nwk" > /dev/null 2> "$T/err"
if tail -n 1 "$T/err" | grep -qF "standard input: this is a tree" && [ ! -e "$N" ]; then good; else bad "a tree from a pipe: $(cat "$T/err")"; fi

# --results: a matrix, when each side has an axis
create matrices $K --results "$P/pcoa.tsv" --cols pcs --results "$P/bray.tsv" --results "$P/counts.tsv" --name clr --store float32 --results "$P/model.tsv" --name odd --rows rows --cols cols
says "results: an ordination" "$P/pcoa.tsv: a matrix \`pcoa\`; rows are the samples (3 of 3), columns are a new axis \`pcs\` (2)" matrices
has "results: components are not features" "pcs <n = 2>" "$T/matrices.verbose"
has "results: the matrix" "pcoa <float64: 3 samples × 2 pcs>" "$T/matrices.info"
says "results: distances" "$P/bray.tsv: a matrix \`bray\`; rows are the samples (3 of 3), columns are the samples (3 of 3)" matrices
says "results: both axes are found" "$P/counts.tsv: a matrix \`clr\`; rows are the samples (3 of 3), columns are the feature axis \`asvs\` (3 of 3)" matrices
has "results: options of a matrix" "clr <float32: 3 samples × 3 asvs" "$T/matrices.info"
says "results: --rows and --cols" "$P/model.tsv: a matrix \`odd\`; rows are a new axis \`rows\` (2), columns are a new axis \`cols\` (1)" matrices
create turnedresult $K --results "$D/turned.tsv" --rows loadings
says "results: the samples are in the columns" "$D/turned.tsv: a matrix \`turned\`; rows are a new axis \`loadings\` (2), columns are the samples (2 of 3)" turnedresult
has "results: and are stored in the rows" "turned <uint8: 2 samples × 2 loadings>" "$T/turnedresult.info"
refuses 2 ": its rows ('day' ...) are on no axis; say what they are with --rows" create $N $K --results "$P/model.tsv" --cols x
refuses 1 "partly.tsv: 1 of its 2 rows is not on the axis \`samples\`: 's9' (line 3). For a new axis, give its name with --rows" create $N $K --results "$D/partly.tsv" --cols x
refuses 1 "'day' is not a number (column 'term'); each side of this table has an axis, so it is read as a matrix" create $N $K --results "$P/terms.tsv" --rows r --cols c
refuses 2 "this is a matrix, since its rows and its columns each have an axis, and --prefix is not an option for one" create $N $K --results "$P/pcoa.tsv" --cols pcs --prefix x
refuses 2 "there is a matrix \`counts\` already; give this one another name with --name" create $N $K --results "$P/counts.tsv"

# a table, which becomes an axis of its own
create tables $K --metadata "$P/samples.tsv" --results "$P/tests.tsv" --results "$P/terms.tsv" --results "$P/model.tsv" --results "$P/pairs.tsv" --results "$P/pcoa.tsv"
says "results: a table" "$P/tests.tsv: a table; a new axis \`tests\` (2); \`tests.asv\` refers to \`asvs\`" tables
has "results: not one of features" "tests <n = 2>" "$T/tables.verbose"
same "results: the identifiers are those of the first column" "id${TAB}asv${TAB}lfc${TAB}p
a1${TAB}a1${TAB}1.5${TAB}0.01
a3${TAB}a3${TAB}-2${TAB}0.5" "$MOXI" export "$T/tables.moxi" --metadata tests
same "results: or the numbers of the rows" "id${TAB}asv${TAB}term${TAB}p
1${TAB}a1${TAB}day${TAB}0.1
2${TAB}a1${TAB}drug${TAB}0.2
3${TAB}a2${TAB}day${TAB}0.3" "$MOXI" export "$T/tables.moxi" --metadata terms
same "results: a first column that is on no axis" "id${TAB}R2
day${TAB}0.1
drug${TAB}0.2" "$MOXI" export "$T/tables.moxi" --metadata model
says "results: a comparison of two samples" "$P/pairs.tsv: a table; a new axis \`pairs\` (2); \`pairs.first\` refers to \`samples\`, \`pairs.second\` to \`samples\`" tables
says "results: scores without --cols" "$P/pcoa.tsv: a table; a new axis \`pcoa\` (3); \`pcoa.sample\` refers to \`samples\`" tables
create numbered $K --results "$P/terms.tsv" --name "my tests" --results "$(printf 'what\tp\nx\t1\nx\t2\n' > "$P/twice.tsv"; echo "$P/twice.tsv")"
same "results: a first column that is on no axis and repeats itself is kept" "id${TAB}what${TAB}p
1${TAB}x${TAB}1
2${TAB}x${TAB}2" "$MOXI" export "$T/numbered.moxi" --metadata twice
has "results: --name" "my tests <n = 3>" "$T/numbered.info"
# what R writes: names of rows without a name of their own, or numbers
printf '"","lfc"\n"a1",1\n"a2",2\n' > "$P/r_names.csv"
printf '"","asv","lfc"\n"1","a1",1\n"2","a2",2\n"3","a2",4\n' > "$P/r_numbers.csv"
create fromr $K --results "$P/r_names.csv" --results "$P/r_numbers.csv"
says "results: names of rows" "$P/r_names.csv: a table; a new axis \`r_names\` (2); \`r_names.asvs\` refers to \`asvs\`" fromr
same "results: numbers of rows" "id${TAB}asv${TAB}lfc
1${TAB}a1${TAB}1
2${TAB}a2${TAB}2
3${TAB}a2${TAB}4" "$MOXI" export "$T/fromr.moxi" --metadata r_numbers
refuses 2 "the first column has no name; give it one in the header" create $N $K --results "$(printf ',lfc\nz,1\nz,2\n' > "$P/noname.csv"; echo "$P/noname.csv")"
# identifiers that are numbers
create numeric --features "$(printf 'sample\t101\t102\ns1\t1\t2\n' > "$P/taxids.tsv"; echo "$P/taxids.tsv")" --results "$(printf 'taxon\tlfc\n101\t1\n102\t2\n' > "$P/taxtest.tsv"; echo "$P/taxtest.tsv")"
says "results: names that are numbers, in a column called taxon" "$P/taxtest.tsv: a table; a new axis \`taxtest\` (2); \`taxtest.taxon\` refers to \`taxids_cols\`" numeric
refuses 2 "its columns ('lfc' ...) are on no axis, so this is a table, and --rows is for a matrix. --ref COLUMN AXIS says what a column refers to" create $N $K --results "$P/tests.tsv" --rows asvs
refuses 2 "results in a table get an axis of their own, and add no fields to another one; for that, use --metadata " create $N $K --results "$P/alpha.tsv" --on samples
refuses 2 "this is a table, and --store is not an option for one" create $N $K --results "$P/tests.tsv" --store dense
refuses 2 "this is a table, and --prune is not an option for one" create $N $K --results "$P/tests.tsv" --prune
refuses 2 "there is an axis \`asvs\` already; give this one another name with --name" create $N $K --results "$P/tests.tsv" --name asvs
refuses 2 "results get an axis of their own, and \`samples\` is that of the samples" create $N $K --results "$P/samples.tsv"
refuses 2 "--results biom_rich.json: this is a BIOM table" create $N $K --results biom_rich.json
refuses 2 ": its 3 rows and its 2 columns are both on the axis \`samples\`; say what they are with --rows and --cols" create $N $K --results "$D/both.tsv"
create partlymatrix $K --results "$(printf 'x\ts1\ts9\ns1\t0\t1\ns9\t1\t0\n' > "$P/partly.tsv"; echo "$P/partly.tsv")" --name b
has "results: a table that looks like a matrix" ": some of its rows and of its columns are identifiers of axes, but not all, so it is read as a table" "$T/partlymatrix.said"
"$MOXI" create "$T/pipedtests.moxi" --verbose $K --results - --name tests < "$P/tests.tsv" 2> "$T/pipedtests.said" || bad "--results -: $(cat "$T/pipedtests.said")"
says "results: from a pipe" "standard input: a table; a new axis \`tests\` (2); \`tests.asv\` refers to \`asvs\`" pipedtests

# a tree, over the axis that its tips are on
create trees $K --results "$P/clusters.nwk" --results "$P/clusters.nwk" --name second --unrooted
says "results: a tree" "$P/clusters.nwk: a tree \`clusters\` over \`samples\`, with 3 of its 3 entries as tips" trees
has "results: a tree has the name of its file" "clusters <tree: rooted" "$T/trees.info"
has "results: options of a tree" "second <tree: unrooted" "$T/trees.info"
printf '(a1,a2,zz);' > "$P/some.nwk"
refuses 1 "some.nwk: 1 of the 3 tips are not on the axis \`asvs\`, the first is 'zz'; --prune drops them" create $N $K --results "$P/some.nwk"
create prunedtree $K --results "$P/some.nwk" --prune
says "results: --prune" "$P/some.nwk: a tree \`some\` over \`asvs\`, with 2 of its 3 entries as tips; 1 other tips are left out" prunedtree
refuses 2 "no tip of the tree ('x' ...) is on an axis" create $N $K --results "$(echo '(x,y);' > "$P/none.nwk"; echo "$P/none.nwk")"
refuses 2 "the tips of the tree are on several axes, \`genes\` and \`twins\`; say which one is meant with --on" create $N $K --metadata "$P/genes.tsv" --metadata "$P/genes.tsv" --name twins --results "$(echo '(g1,g2);' > "$P/gtree.nwk"; echo "$P/gtree.nwk")"
create treeon $K --metadata "$P/genes.tsv" --metadata "$P/genes.tsv" --name twins --results "$P/gtree.nwk" --on twins
says "results: --on for a tree" "$P/gtree.nwk: a tree \`gtree\` over \`twins\`, with 2 of its 2 entries as tips" treeon
create treeblanks --features blanks.tsv --cols samples --results tree_blanks.nwk --underscores-as-blanks
has "results: underscores as blanks" "tree_blanks <tree: rooted, branch lengths>" "$T/treeblanks.info"
refuses 2 "there is a tree \`clusters\` already" create $N $K --results "$P/clusters.nwk" --results "$P/clusters.nwk"

# ---- refs that are made by themselves ------------------------------------------------------

# in any order, and the same as with --link
create anyorder $K --metadata "$P/samples.tsv" --metadata "$P/subjects.tsv" --metadata "$P/runs.tsv"
says "refs: to an axis that comes later" "$P/samples.tsv: fields of the samples (3 of 3); \`samples.subject\` refers to \`subjects\`" anyorder
says "refs: within an axis" "$P/subjects.tsv: a new axis \`subjects\` (2); \`subjects.mother\` refers to \`subjects\`" anyorder
says "refs: to the samples" "$P/runs.tsv: a new axis \`runs\` (2); \`runs.sample\` refers to \`samples\`" anyorder
has "refs: missing values stay" "subject <ref → subjects: 1 missing>" "$T/anyorder.info"
if grep -q ^note "$T/anyorder.said"; then bad "refs: a note on what is linked"; else good; fi
create anyorder2 $K --metadata "$P/subjects.tsv" --metadata "$P/samples.tsv" --metadata "$P/runs.tsv" --ref sample samples
says "refs: to an axis that came before" "$P/samples.tsv: fields of the samples (3 of 3); \`samples.subject\` refers to \`subjects\`" anyorder2
says "refs: --ref is printed, too" "$P/runs.tsv: a new axis \`runs\` (2); \`runs.sample\` refers to \`samples\`" anyorder2
create related3 --metadata rel_samples.tsv --metadata rel_subjects.tsv --name subjects --metadata rel_drug.tsv --name drugs --metadata rel_medication.tsv --name medications --metadata rel_biopsy.tsv --name biopsies
if [ "$("$MOXI" dump "$T/related.moxi" | grep -v sha256)" = "$("$MOXI" dump "$T/related3.moxi" | grep -v sha256)" ]; then good; else bad "refs: not what --ref and --link make"; fi
# several axes, and --ref, which can name an axis that comes later
refuses 2 "samples.tsv: every value of the column 'subject' is on the axis \`subjects\`, and also on \`people\`; say which one is meant, as in --ref subject subjects" create $N $K --metadata "$P/samples.tsv" --metadata "$P/subjects.tsv" --metadata "$P/people.tsv" --name people
create several $K --metadata "$P/samples.tsv" --ref subject people --metadata "$P/subjects.tsv" --no-refs --metadata "$P/people.tsv" --name people
says "refs: --ref" "$P/samples.tsv: fields of the samples (3 of 3); \`samples.subject\` refers to \`people\`" several
# the samples win
create win $K --metadata "$P/runs.tsv" --metadata "$P/alpha.tsv" --name twins
says "refs: the samples win" "$P/runs.tsv: a new axis \`runs\` (2); \`runs.sample\` refers to \`samples\`" win
# --no-refs: for the columns of an action
create norefs $K --metadata "$P/samples.tsv" --no-refs --metadata "$P/subjects.tsv" --metadata "$P/runs.tsv" --no-refs --ref sample samples --results "$P/tests.tsv" --no-refs
has "--no-refs: text" "subject <string: 1 missing>" "$T/norefs.info"
says "--no-refs: and --ref" "$P/runs.tsv: a new axis \`runs\` (2); \`runs.sample\` refers to \`samples\`" norefs
says "--no-refs: results" "$P/tests.tsv: a table; a new axis \`tests\` (2)" norefs
has "--no-refs: the first column stays text" "asv <string>" "$T/norefs.info"
says "--no-refs: a note" "note: every value of \`tests.asv\` is an identifier of \`asvs\`. To link them: moxi add $T/norefs.moxi --link asv --to asvs" norefs
# an enum and a level of a hierarchy stay; so does a column that repeats the identifiers
create stay $K --metadata "$P/samples.tsv" --enum subject anna ben --metadata "$P/subjects.tsv" --metadata "$(printf 'id\tname\tin\na1\ta1\tanna\na2\ta2\tben\n' > "$P/stay.tsv"; echo "$P/stay.tsv")" --hierarchy in
has "refs: an enum stays one" "subject <enum: 2 levels, 1 missing>" "$T/stay.info"
says "refs: an enum has a note" "note: every value of \`samples.subject\` is an identifier of \`subjects\`. To link them: moxi add $T/stay.moxi --link subject --to subjects" stay
says "refs: neither for a level nor for the identifiers themselves" "$P/stay.tsv: fields of the feature axis \`asvs\` (2 of 3)" stay
if [ "$(grep -c ^note "$T/stay.said")" = 1 ]; then good; else bad "refs: notes: $(cat "$T/stay.said")"; fi
# a field of the file, when the command makes the axis
create base $K --metadata "$P/samples.tsv" --metadata "$P/runs.tsv" --no-refs --metadata "$(printf 'id\tsubject\ns1\tanna\n' > "$P/side.tsv"; echo "$P/side.tsv")" --on counts
cp "$T/base.moxi" "$T/later.moxi"
addto later --metadata "$P/subjects.tsv"
says "refs: fields of the file" "$P/subjects.tsv: a new axis \`subjects\` (2); \`subjects.mother\` refers to \`subjects\`, \`samples.subject\` to \`subjects\`, \`counts.samples.subject\` to \`subjects\`" later
has "refs: a field of the file" "subject <ref → subjects: 1 missing>" "$T/later.info"
has "refs: and never one to an axis that it had" "sample <string>" "$T/later.info"
has "refs: in the history" '{"actions":[{"metadata":"subjects","as":"axis","fields":["sex","mother"]},{"link":"mother","on":"subjects","to":"subjects"},{"link":"subject","on":"samples","to":"subjects"},{"link":"subject","on":["counts","rows"],"to":"subjects"}]}' <("$MOXI" export "$T/later.moxi" --history)
addto later --metadata "$P/people.tsv" --name people
says "refs: what is a ref stays one" "$P/people.tsv: a new axis \`people\` (3)" later
cp "$T/base.moxi" "$T/later2.moxi"
addto later2 --metadata "$P/subjects.tsv" --no-refs
says "--no-refs: for an axis" "$P/subjects.tsv: a new axis \`subjects\` (2)" later2
has "--no-refs: no field of the file is linked" "subject <string: 1 missing>" "$T/later2.info"
has "--no-refs: a note" "note: every value of \`samples.subject\` is an identifier of \`subjects\`." "$T/later2.said"
addto later2 --metadata "$P/people.tsv" --name people --metadata "$P/alpha.tsv"
says "refs: one that is new, and not the one that was there" "$P/people.tsv: a new axis \`people\` (3); \`samples.subject\` refers to \`people\`, \`subjects.mother\` to \`people\`, \`counts.samples.subject\` to \`people\`" later2
cp "$T/base.moxi" "$T/later3.moxi"
addto later3 --metadata "$P/subjects.tsv" --no-refs --metadata "$P/people.tsv" --name people
says "refs: a field of the file on several new axes" "note: every value of \`samples.subject\` is an identifier of \`subjects\`, and of \`people\`. To link them to one: moxi add $T/later3.moxi --link subject --to subjects, or --to people" later3
has "refs: and it stays as it is" "subject <string: 1 missing>" "$T/later3.info"
# a matrix can bring the axis, too
create early --metadata "$P/three.tsv" --results "$P/tests.tsv" --type asv string
addto early $K
says "refs: to the axis of a matrix" "$P/counts.tsv: a matrix \`counts\`; rows are the samples (3 of 3), columns are a new feature axis \`asvs\` (3); \`tests.asv\` refers to \`asvs\`" early
create early2 --metadata "$P/three.tsv" --results "$P/tests.tsv" --type asv string
addto early2 $K --no-refs
says "--no-refs for a matrix" "$P/counts.tsv: a matrix \`counts\`; rows are the samples (3 of 3), columns are a new feature axis \`asvs\` (3)" early2
# a level of a hierarchy of the file stays text
create levels --metadata "$P/samples.tsv" --hierarchy subject --on samples
addto levels --metadata "$P/subjects.tsv"
has "refs: a level of the file stays" "subject <string: 1 missing>" "$T/levels.info"
# fields of a side of a new matrix
create sideref $K --metadata "$P/side.tsv" --on counts --metadata "$P/subjects.tsv"
says "refs: of a side of a matrix" "$P/side.tsv: fields of the rows of the matrix \`counts\`; \`counts.samples.subject\` refers to \`subjects\`" sideref
# An axis of results repeats identifiers of another axis, or numbers its rows. Neither is what a table or a field is about.
create shadow $K --results "$(printf 'asv\tp\na1\t1\na2\t1\na3\t1\n' > "$P/all.tsv"; echo "$P/all.tsv")" --results "$P/terms.tsv" --results "$P/tests.tsv"
says "refs: to the features, and not to results about them" "$P/tests.tsv: a table; a new axis \`tests\` (2); \`tests.asv\` refers to \`asvs\`" shadow
addto shadow --metadata "$(printf 'asv\tx\na1\t1\na2\t2\n' > "$P/more.tsv"; echo "$P/more.tsv")" --features "$P/counts.tsv" --name counts2 --results "$P/all.tsv" --name ancom \
    --metadata "$(printf 'plate\trow\n1\tA\n2\tB\n' > "$P/plates.tsv"; echo "$P/plates.tsv")"
says "a table about features, and not about results" "$P/more.tsv: fields of the feature axis \`asvs\` (2 of 3)" shadow
says "a matrix of features, and not of results" "$P/counts.tsv: a matrix \`counts2\`; rows are the samples (3 of 3), columns are the feature axis \`asvs\` (3 of 3)" shadow
says "refs: results again" "$P/all.tsv: a table; a new axis \`ancom\` (3); \`ancom.asv\` refers to \`asvs\`" shadow
says "numbers of rows are not identifiers of anything" "$P/plates.tsv: a new axis \`plates\` (2)" shadow

# ---- --tag and --prefix ----------------------------------------------------------------------

create tagged $K --metadata "$P/alpha.tsv" --tag result --tag "my key" "a=b, c" --tag unit nats --results "$P/tests.tsv" --tag result \
    --metadata "$P/side.tsv" --on counts --tag from "a list" --metadata typed.csv --name typed --reason why age --type tags 'list(string)' --type Taxon string --no-refs --tag t \
    --attr result no --on p
"$MOXI" export "$T/tagged.moxi" --attr > "$T/tagged.attrs"
for x in "axis${TAB}samples${TAB}shannon${TAB}result${TAB}bool${TAB}true" "axis${TAB}samples${TAB}shannon${TAB}my key${TAB}string${TAB}a=b, c" "axis${TAB}samples${TAB}shannon${TAB}unit${TAB}string${TAB}nats" \
    "axis${TAB}tests${TAB}asv${TAB}result${TAB}bool${TAB}true" "axis${TAB}tests${TAB}lfc${TAB}result${TAB}bool${TAB}true" "axis${TAB}tests${TAB}p${TAB}result${TAB}string${TAB}no" \
    "attached_rows${TAB}counts${TAB}subject${TAB}from${TAB}string${TAB}a list" "axis${TAB}typed${TAB}age${TAB}t${TAB}bool${TAB}true"; do
    has "--tag" "$x" "$T/tagged.attrs"
done
if grep -q "typed/why" "$T/tagged.attrs"; then bad "--tag: a column of reasons is no field"; else good; fi
has "--tag: in the history" '"as":"fields","fields":["shannon"],"tag":{"result":true,"my key":"a=b, c"}}' <("$MOXI" create - $K --metadata "$P/alpha.tsv" --tag result --tag "my key" "a=b, c" --step-duration 1 2> /dev/null > "$T/taglog.moxi"; "$MOXI" export "$T/taglog.moxi" --history)
refuses 2 "the attribute 'unit' of a field must be one string" create $N $K --metadata "$P/alpha.tsv" --tag unit
refuses 2 "--tag result is given twice" create $N $K --metadata "$P/alpha.tsv" --tag result --tag result no
refuses 2 "--tag takes two values, and 'c' is one too many" create $N $K --metadata "$P/alpha.tsv" --tag a b c
refuses 2 "--tag is not an option of --attr but of --features, --metadata, --tree, --results, --hierarchy, --from, and" create $N $K --attr x y --tag x
# the first column of a table, when it is only its identifiers, is no field that could have a tag
create tagmodel $K --results "$P/model.tsv" --tag result
same "--tag: on the axis and its fields" "kind${TAB}object${TAB}field${TAB}key${TAB}type${TAB}value
axis${TAB}model${TAB}NA${TAB}result${TAB}bool${TAB}true
axis${TAB}model${TAB}R2${TAB}result${TAB}bool${TAB}true" sh -c '"$1" export "$2" --attr | grep -v "^file"' sh "$MOXI" "$T/tagmodel.moxi"

# everything that an action adds, and nothing that was there
create tagall $K --tag counted --metadata "$P/alpha.tsv" --tree "$(echo '(a1,a2);' > "$P/phy.nwk"; echo "$P/phy.nwk")" --tag t yes --results "$P/pcoa.tsv" --cols pcs --tag result --results "$P/clusters.nwk" --tag result \
    --metadata "$P/stay.tsv" --tag s --hierarchy in --tag h --attr result no --on pcs
same "--tag: of every action" "kind${TAB}object${TAB}field${TAB}key${TAB}type${TAB}value
axis${TAB}samples${TAB}NA${TAB}counted${TAB}bool${TAB}true
axis${TAB}asvs${TAB}NA${TAB}counted${TAB}bool${TAB}true
axis${TAB}pcs${TAB}NA${TAB}result${TAB}string${TAB}no
axis${TAB}asvs${TAB}name${TAB}s${TAB}bool${TAB}true
axis${TAB}asvs${TAB}in${TAB}s${TAB}bool${TAB}true
matrix${TAB}counts${TAB}NA${TAB}counted${TAB}bool${TAB}true
matrix${TAB}pcoa${TAB}NA${TAB}result${TAB}bool${TAB}true
tree${TAB}phy${TAB}NA${TAB}t${TAB}string${TAB}yes
tree${TAB}clusters${TAB}NA${TAB}result${TAB}bool${TAB}true
hierarchy${TAB}hierarchy1${TAB}NA${TAB}h${TAB}bool${TAB}true" sh -c '"$1" export "$2" --attr | grep -v "^file"' sh "$MOXI" "$T/tagall.moxi"
create tagbiom --from biom.tsv --tag raw
if [ "$("$MOXI" export "$T/tagbiom.moxi" --attr | grep -c "${TAB}raw${TAB}bool${TAB}true")" = 11 ]; then good; else bad "--tag: a BIOM table with 2 axes, 7 fields, a matrix and a hierarchy"; fi

# options of the action name a column as the file has it, and everything else the field as it is stored
create prefixed $K --metadata typed.csv --name typed --prefix q_ --reason why age --enum site gut skin --type Taxon string --no-refs --hierarchy q_site --on typed --name h \
    --results "$P/tests.tsv" --prefix "deseq2 " --results "$P/r_names.csv" --prefix r. --results "$P/terms.tsv" --prefix t_ --ref asv asvs --attr unit years --on q_age
has "--prefix" "q_age <uint8: 2 missing, 1 with a reason>" "$T/prefixed.info"
has "--prefix: a hierarchy names the field" "<hierarchy: q_site>" "$T/prefixed.info"
says "--prefix: nothing between" "$P/tests.tsv: a table; a new axis \`tests\` (2); \`tests.deseq2 asv\` refers to \`asvs\`" prefixed
says "--prefix: a column without a name" "$P/r_names.csv: a table; a new axis \`r_names\` (2); \`r_names.r.asvs\` refers to \`asvs\`" prefixed
says "--prefix: --ref" "$P/terms.tsv: a table; a new axis \`terms\` (3); \`terms.t_asv\` refers to \`asvs\`" prefixed
refuses 2 "--type q_age: typed.csv has no column 'q_age'" create $N $K --metadata typed.csv --name typed --prefix q_ --type q_age string
refuses 2 "has no field 'site'" create $N $K --metadata typed.csv --name typed --prefix q_ --no-refs --hierarchy site --on typed
# a name that the axis has: the column gets another one, with a warning
printf 'sample\tshannon\tShannon\tx\tx\tshannon_1\ns1\t1\t2\t3\t4\t5\n' > "$P/again.tsv"
create collide $K --metadata "$P/alpha.tsv" --metadata "$P/again.tsv" --type shannon float32 --type x int16 --type shannon_1 string
has "the same name as a field" "again.tsv: the column 'shannon' becomes the field \`shannon_2\`, because \`samples\` has a field 'shannon' already" "$T/collide.said"
has "the same name but for letter case" "again.tsv: the column 'Shannon' becomes the field \`Shannon_3\`, because \`samples\` has a field 'shannon' already" "$T/collide.said"
has "the same name twice in a table" "again.tsv: the column 'x' becomes the field \`x_1\`, because another column has that name" "$T/collide.said"
if [ "$(grep -c "warning" "$T/collide.said")" = 3 ]; then good; else bad "collide: warnings: $(cat "$T/collide.said")"; fi
"$MOXI" export "$T/collide.moxi" samples --to "$T/collide"
same "collide: types go by the names in the file" "shannon float64, shannon_2 float32, Shannon_3 uint8, x int16, x_1 uint8, shannon_1 string, " \
    sh -c 'grep "^samples.tsv" "$1" | awk -F "\t" "NR > 1 { printf \"%s %s, \", \$4, \$5 } END { print \"\" }"' sh "$T/collide/moxi.tsv"
same "collide: the values" "s1${TAB}1.5${TAB}1${TAB}2${TAB}3${TAB}4${TAB}5" sed -n 2p "$T/collide/samples.tsv"
create collidep $K --metadata "$P/alpha.tsv" --prefix a_ --metadata "$P/alpha.tsv" --prefix A_ --tag second --attr unit nats --on A_shannon_1
has "collide: after --prefix" "alpha.tsv: the column 'shannon' becomes the field \`A_shannon_1\`, because \`samples\` has a field 'a_shannon' already" "$T/collidep.said"
create collider $K --metadata "$P/samples.tsv" --no-refs --metadata typed.csv --name t --type why 'reason(age)' --type Taxon string --no-refs --metadata "$(printf 'id,age,why\na,,lost\nb,3,\n' > "$P/why.csv"; echo "$P/why.csv")" --on t --reason why age
has "collide: reasons follow their column" "age_1 <uint8: 2 missing, 1 with a reason>" "$T/collider.info"
create collideh $K --metadata "$P/samples.tsv" --history "$(printf 'step,note,Note\n1,a,b\n' > "$P/h.csv"; echo "$P/h.csv")"
has "collide: in a history" "Note_1 <string>" "$T/collideh.info"
refuses 1 "the history has a column \`Time\`, which is the registered name \`time\` but for letter case" create $N $K --history "$(printf 'step,Time\n1,a\n' > "$P/h2.csv"; echo "$P/h2.csv")"
create unnamed $K --results "$(printf ',asvs,p\na1,1,2\na2,1,3\n' > "$P/unnamed.csv"; echo "$P/unnamed.csv")"
has "collide: a first column without a name" "the first column has no name, and becomes the field \`asvs_1\`, because another column is called 'asvs'" "$T/unnamed.said"
create twice $K --metadata "$P/alpha.tsv" --metadata "$P/alpha.tsv" --prefix its_
has "--prefix: a name that the axis has" "its_shannon <float64>" "$T/twice.info"
# lineages
create lineages2 $PLAIN --metadata qiime_taxonomy.tsv --prune --metadata qiime_taxonomy.tsv --prune
has "collide: lineages" "hierarchy2 <hierarchy: Domain_1, Phylum_1, Genus_1>" "$T/lineages2.info"
create lineages $PLAIN --metadata qiime_taxonomy.tsv --prune --metadata qiime_taxonomy.tsv --prune --prefix gtdb_
has "--prefix: lineages" "hierarchy1 <hierarchy: Domain, Phylum, Genus>" "$T/lineages.info"
has "--prefix: a second taxonomy" "hierarchy2 <hierarchy: gtdb_Domain, gtdb_Phylum, gtdb_Genus>" "$T/lineages.info"
# --from
create biomprefix --from biom_rich.json --name matrix --cols features --prefix b_
same "--prefix: BIOM" "id${TAB}b_Rank1${TAB}b_Rank2${TAB}b_length${TAB}b_tags" sh -c '"$1" export "$2" --metadata features | sed -n 1p' sh "$MOXI" "$T/biomprefix.moxi"
has "--prefix: BIOM, the samples" "b_site" "$T/biomprefix.info"
"$MOXI" add "$T/merged.moxi" --from "$T/more-folder" --prefix two_ 2> "$T/err" || bad "--prefix: a folder: $(cat "$T/err")"
if "$MOXI" validate "$T/merged.moxi" > /dev/null 2> "$T/err"; then good; else bad "--prefix: a folder: $(cat "$T/err")"; fi
has "--prefix: a folder" "two_subject <ref → subjects>" <("$MOXI" info "$T/merged.moxi")
create everyprefix --from everything --prefix e_
has "--prefix: a folder with one of everything" "e_Kingdom (e_Kingdom conf.)" "$T/everyprefix.info"
refuses 2 "--reencode makes the same file again, and --prefix gives its fields other names" create $N --from everything --reencode --prefix e_

# ---- metadata of a matrix, history, hierarchies --------------------------------------

printf 'id,depth\ns3,9\ns1,7\n' > "$T/rows.csv"
printf 'id,drift\nOTU_2,0.5\n' > "$T/cols.csv"
create sides $B --metadata "$T/rows.csv" --on matrix --metadata "$T/cols.csv" --on matrix --type drift float32 \
    --history history.csv --attr unit reads --on depth --attr lab:x y --on-history tool
"$MOXI" export "$T/sides.moxi" matrix --to "$T/sides"
same "rows of a matrix" "id${TAB}depth
s1${TAB}7
s2${TAB}NA
s3${TAB}9" "$MOXI" export "$T/sides.moxi" matrix_attached_rows
has "columns of a matrix" "matrix_attached_cols.tsv${TAB}attached_cols${TAB}matrix${TAB}drift${TAB}float32" "$T/sides/moxi.tsv"
has "an attribute of a field of its rows" "attached_rows${TAB}matrix${TAB}depth${TAB}unit" <("$MOXI" export "$T/sides.moxi" --attr)
has "an attribute of a column of the history" "history${TAB}NA${TAB}tool${TAB}lab:x" <("$MOXI" export "$T/sides.moxi" --attr)
same "history" "step,time,tool,action
1,2020-01-01T00:00:00Z,dada2,denoise
2,NA,moxi,create" "$MOXI" export "$T/sides.moxi" --history --sep comma
has "history: info" "history <table: 2 steps>" "$T/sides.info"
# its columns are shown when one is the user's own or has an attribute, and otherwise with --verbose
has "history: info: a column with an attribute" "@lab:x y" "$T/sides.info"
if [ "$(tail -n 1 "$T/step.info")" = "history <table: 1 step>" ]; then good; else bad "history: info: usual columns: $(tail -n 2 "$T/step.info")"; fi
has "history: info: --verbose" "── tool <string>" "$T/step.verbose"
# the registered columns have their types without being told, also where the text looks like something else
HASH=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
printf 'step\tversion\tcitations\tinputs\tenvironment\tduration\tcost\n1\t1.2\t10.1/x;A. Person (2025) T\\; U\t%s\t{"R":"4.5"}\t0.5\t3\n2\t2\t\t[]\t7\t60\t\n' "$HASH" > "$T/steps.tsv"
create steps $B --history "$T/steps.tsv"
has "history: info: a column of the user's own" "── cost <uint8: 1 missing>" "$T/steps.info"
same "history: types" "step${TAB}version${TAB}citations${TAB}inputs${TAB}environment${TAB}duration${TAB}cost
1${TAB}1.2${TAB}[10.1/x;A. Person \\(2025\\) T\\; U]${TAB}[$HASH]${TAB}{\"R\":\"4.5\"}${TAB}0.5${TAB}3
2${TAB}2${TAB}NA${TAB}[]${TAB}7${TAB}60${TAB}NA" "$MOXI" export "$T/steps.moxi" --history
"$MOXI" export "$T/steps.moxi" --all --to "$T/steps"
has "history: types" "history.tsv${TAB}history${TAB}NA${TAB}duration${TAB}float64" "$T/steps/moxi.tsv"
has "history: types" "history.tsv${TAB}history${TAB}NA${TAB}citations${TAB}list(string)" "$T/steps/moxi.tsv"
create again --from "$T/steps"
same "history: from a folder" "$("$MOXI" export "$T/steps.moxi" --history)" "$MOXI" export "$T/again.moxi" --history
H="$B --history $T/steps.tsv"
refuses 1 "the column 'version' of the history must have the type string" create $N $H --type version number
refuses 1 "the column 'citations' of the history must have the type list(string)" create $N $H --type citations string
refuses 1 "the column 'citations' of the history must have the type list(string)" create $N $H --type citations 'list(enum)'
refuses 1 "the column 'duration' of the history must have the type number" create $N $H --type duration datetime
refuses 1 "'fast' is not a number" create $N $B --history "$(sed 's/0\.5/fast/' "$T/steps.tsv" > "$T/h.tsv"; echo "$T/h.tsv")"
refuses 1 "h.tsv:3: \`inputs\` lists the SHA-256 of files" create $N $B --history "$(sed 's/\[\]/x.moxi/' "$T/steps.tsv" > "$T/h.tsv"; echo "$T/h.tsv")"
refuses 2 "the history is given twice" create $N $H --history history.csv
create hierarchy $PLAIN --metadata features.csv --hierarchy Phylum --clean-names --hierarchy Phylum Genus --name tax --level-confidence Genus Genus_prob \
    --metadata "$(printf 'id,site\ns1,gut\ns2,skin\n' > "$T/site.csv"; echo "$T/site.csv")" --hierarchy site --on samples --name place --attr source SILVA --on tax --attr version 1 --on hierarchy1
has "hierarchy" "tax <hierarchy: Phylum, Genus (Genus_prob)>" "$T/hierarchy.info"
has "hierarchy of samples" "place <hierarchy: site>" "$T/hierarchy.info"

# ---- labels of internal nodes ---------------------------------------------------------

# inner_nodes FILE: label;support of the internal nodes of the tree `in`, as they come in a table of nodes.
inner_nodes() {
    "$MOXI" export "$1" in --nodes --sep "|" | tr -d '\r' | awk -F '|' '
        NR == 1 { for (i = 4; i <= NF; i++) column[$i] = i; next }
        $3 == "NA" {
            label = support = ""
            if ("label" in column) label = $(column["label"])
            if ("support" in column) support = $(column["support"])
            if (label == "NA") label = ""
            if (support == "NA") support = ""
            line = line sep label ";" support
            sep = " "
        }
        END { print line }'
}

# inner LABEL TREE EXPECTED [ARGS]: the internal nodes as label|support, and the
# tree must come back the same from Newick text.
inner() {
    local label=$1 want=$3 name=inner
    printf '%s\n' "$2" > "$T/in.nwk"
    shift 3
    rm -f "$T/again.moxi"
    create $name $FOUR --tree "$T/in.nwk" "$@"
    same "inner: $label" "$want" inner_nodes "$T/$name.moxi"
    "$MOXI" export "$T/$name.moxi" in --to "$T/out.nwk" --force
    create again $FOUR --tree "$T/out.nwk" --name in
    if cmp -s "$T/$name.moxi" "$T/again.moxi"; then good; else bad "inner: $label: changed by the round trip: $(cat "$T/out.nwk")"; fi
}
inner "FastTree" "((a:0.1,b:0.2)0.987:0.05,(c:0.1,d:0.3)1.000:0.02);" ";0.987 ;1 ;"
inner "the root has no support" "((a,b)95,(c,d)'90:x')'100:Root';" ";95 x;90 Root;"
inner "bootstrap and a name" "((a,b)95,(c,d)Clade_A)Root;" ";95 Clade_A; Root;"
inner "SILVA" "((a:0.1,b:0.2)57387:0.05,(c:0.1,d:0.3)2375:0.02)3;" "57387; 2375; 3;"
inner "one number out of range" "((a,b)95,(c,d)57387);" "95; 57387; ;"
inner "numbers as support" "((a,b)950,(c,d)'1000')x;" ";950 ;1000 x;" --node-labels support
inner "numbers as names" "((a,b)95,(c,d)'99');" "95; 99; ;" --node-labels name
inner "a number in quotes is a name" "((a,b)'95',(c,d)96);" "95; ;96 ;"
inner "negative, NaN and inf" "((a,b)nan,(c,d)inf)-;" "nan; inf; -;"
inner "GTDB" "((a:0.1,b:0.2)'94.0:g__Azomonas':0.05,(c,d)'100.0:p__X; c__Y:z':0.2)'200:n':1;" "g__Azomonas;94 p__X; c__Y:z;100 200:n;"
inner "IQ-TREE" "((a:0.1,b:0.2)85.2/97:0.05,(c:0.1,d:0.3)100/0.98/99:0.02,(e/f));" "85.2/97;97 100/0.98/99;99 ;" --prune
inner "RAxML" "((a:0.1[1],b:0.2):0.05[95],(c:0.1,d:0.3):0.02[100]):0[7];" ";95 ;100 ;"
inner "NHX" "((a:0.1[&&NHX:S=x:B=3],b:0.2):0.05[&&NHX:S=human:D=N:B=100],(c,d)n[&&NHX:B=7]);" ";100 n;7 ;"
inner "FigTree and MrBayes" "((a[&bootstrap=2]:1,b:2)[&height_range={1,2},bootstrap=75.0,!color=#fff]:0.5,(c,d):1[&prob=1.0e+00,prob_stddev=0])[&posterior=\"0.98\"];" \
    ";75 ;1 ;"
inner "BEAST, [&support]" "((a,b)[&rate=1,support=-5]:0.5,(c,d)x[&posterior=0.5,support=99]);" ";-5 x;99 ;"
inner "Rich Newick" "((a:1:2:3,b::5):0.5:95,(c,d)n:1::0.7,(e::1:2));" ";95 n; ;" --prune
inner "a label that says the same" "((a,b)95:1[&bootstrap=95],(c,d)96:1[95]);" ";95 96;95 ;"
inner "other comments" "[tree] ((a[x],b)[no support]95[9]:1[label],(c,d)[95]:1);" ";95 ; ;"
printf '((a,b)57387:1,(c,d)95:1);\n' > "$T/mixed.nwk"
create mixedlabels $FOUR --tree "$T/mixed.nwk"
has "a mix of numbers gives a note" "taken for names, since 57387 is not from 0 to 100" "$T/mixedlabels.said"
printf '((a,b)57387:1,(c,d)2375:1);\n' > "$T/ids.nwk"
create rooted $FOUR --tree "$T/ids.nwk" --tree "$T/ids.nwk" --name two --unrooted
if grep -q "taken for" "$T/rooted.said"; then bad "identifiers alone need no note"; else good; fi
has "rooted by its shape" "ids <tree: rooted, branch lengths, node labels>" "$T/rooted.info"
has "unrooted by option" "two <tree: unrooted, branch lengths, node labels>" "$T/rooted.info"
refuses 2 "give --rooted or --unrooted, not both" create $N $FOUR --tree "$T/ids.nwk" --unrooted --rooted
printf 'node,parent,length\na,y,1\nb,y,2\ny,z,\nc,z,3\nz,,\n' > "$T/nodes.csv"
create nodes $FOUR --tree "$T/nodes.csv"
same "a table of nodes" "(c:3,(a:1,b:2));" "$MOXI" export "$T/nodes.moxi" nodes

# ---- a whole dataset as text --------------------------------------------------------------

# The folder holds one of everything. It must come back as it is, but for the
# hash of the file.
hashless() { sed 's/sha256=[0-9a-f]*/sha256=/' "$1"; }
if "$MOXI" create "$T/all.moxi" --from everything --reencode 2> "$T/err" && "$MOXI" validate "$T/all.moxi" > /dev/null &&
    "$MOXI" export "$T/all.moxi" --all --to "$T/all" 2>> "$T/err"; then
    hashless everything/moxi.tsv > "$T/want"
    hashless "$T/all/moxi.tsv" > "$T/got"
    cp "$T/all/moxi.tsv" "$T/moxi.tsv"
    cp everything/moxi.tsv "$T/all/moxi.tsv"
    if cmp -s "$T/want" "$T/got" && diff -r everything "$T/all" > "$T/diff"; then good; else bad "everything: $(head -5 "$T/diff")"; fi
    cp "$T/moxi.tsv" "$T/all/moxi.tsv"
else
    bad "everything: $(cat "$T/err")"
fi
# written by hand: the columns that say nothing, and the types that are found anyway, can be left out
cp -r everything "$T/byhand" && grep -v "${TAB}=odd${TAB}int64" everything/moxi.tsv > "$T/byhand/moxi.tsv"
"$MOXI" create "$T/byhand.moxi" --from "$T/byhand" --reencode 2> "$T/err" || bad "by hand: $(cat "$T/err")"
if cmp -s "$T/byhand.moxi" "$T/all.moxi"; then good; else bad "by hand: a column that is not listed"; fi
# Without --reencode it is a new file, made from the old one.
"$MOXI" create "$T/new.moxi" --from "$T/all" --file-written 2026-01-02T03:04:05Z --attr title New --derived-from "$T/biom.moxi" 2> "$T/err" || bad "a folder: $(cat "$T/err")"
"$MOXI" info "$T/new.moxi" --verbose > "$T/new.info"
has "derived from both" "$("$MOXI" info --verbose "$T/all.moxi" | sed -n 's/^  sha256 *//p')" "$T/new.info"
has "derived from both" "$("$MOXI" info --verbose "$T/biom.moxi" | sed -n 's/^  sha256 *//p')" "$T/new.info"
has "a new writer" "file_writer            moxi-cli" "$T/new.info"
has "an option wins over the folder" "@title New" "$T/new.info"
if grep -q file_author "$T/new.info"; then bad "file_author was carried over"; else good; fi

# Every file made so far, and the studies: the dump is the same but for the hash.
roundtrip() {
    local f=$1 n=$2
    rm -rf "$T/folder"
    if "$MOXI" export "$f" --all --to "$T/folder" 2> "$T/err" && rm -f "$T/back.moxi" && "$MOXI" create "$T/back.moxi" --from "$T/folder" --reencode 2>> "$T/err"; then
        "$MOXI" dump "$f" | grep -v '^  "sha256": ' > "$T/one.json"
        "$MOXI" dump "$T/back.moxi" | grep -v '^  "sha256": ' > "$T/two.json"
        if cmp -s "$T/one.json" "$T/two.json"; then good; else bad "round trip: $n: $(diff "$T/one.json" "$T/two.json" | head -4 | cut -c 1-200)"; fi
    else
        bad "round trip: $n: $(cat "$T/err")"
    fi
}
for f in "$T"/*.moxi; do
    case "$f" in */back.moxi) continue ;; esac
    roundtrip "$f" "$(basename "$f")"
done
for f in "$HERE"/../../../testdata/moxi/*.moxi; do roundtrip "$f" "$(basename "$f")"; done

# ---- refusals --------------------------------------------------------------------

refuses 1 "bad_number.tsv:3: 'abc' is not a number (column 's2')" create $N --from bad_number.tsv
refuses 1 "bad_hex.tsv:2: '0x10' is not a number" create $N --from bad_hex.tsv
refuses 1 "bad_range.tsv:2: 1e999 is too large" create $N --from bad_range.tsv
refuses 1 "bad_big.tsv:2: 123456789012345678901234 is too large an integer" create $N --from bad_big.tsv
refuses 1 "bad_short.tsv:2: the row has 2 cells, but the header has 3" create $N --from bad_short.tsv
refuses 1 "bad_long.tsv:3: the row has 4 cells, but the header has 3" create $N --from bad_long.tsv
refuses 1 "bad_dup_row.tsv:4: the identifier 'f1' occurs twice" create $N --from bad_dup_row.tsv
refuses 1 "bad_dup_col.tsv:1: two columns are called 's1'" create $N --from bad_dup_col.tsv
refuses 1 "bad_no_name.tsv:1: column 3 has no name" create $N --features bad_no_name.tsv --cols samples
refuses 1 "bad_no_id.tsv:3: an identifier is empty" create $N --from bad_no_id.tsv
refuses 1 "the header has one cell" create $N --from bad_no_samples.tsv
head -2 biom.tsv > "$T/header.tsv"
refuses 1 "the table has no numbers" create $N --from "$T/header.tsv"
refuses 1 "bad_open_quote.csv:2: a quoted cell is never closed" create $N --metadata bad_open_quote.csv
refuses 1 "bad_after_quote.csv:2: text follows a quoted cell" create $N --metadata bad_after_quote.csv
refuses 1 "bad_lineage_list.tsv:2: the lineage is a Python list" create $N --from bad_lineage_list.tsv
refuses 1 "bad_type.tsv:3: 'x' is not a number" create $N --metadata bad_type.tsv
refuses 1 "bad_type_name.tsv:2: 'float' is not a column type of QIIME 2" create $N --metadata bad_type_name.tsv
refuses 1 "bad_empty.tsv: the file has no header line" create $N --features bad_empty.tsv --cols samples
if [ "$(uname -s)" = Linux ] && command -v flock > /dev/null; then # another writer
    exec 9> "$T/none.moxi.lock"
    flock 9
    refuses 1 "another writer is at" create $N --no-wait $B
    exec 9>&-
fi
refuses 1 "biom1.json: the BIOM table has no list of" create $N --from biom1.json
printf '\211HDF\r\n\032\n rest' > "$T/x.biom"
refuses 1 'convert it with `biom convert --to-json`' create $N --from "$T/x.biom"
printf '\037\213\010' > "$T/x.gz"
refuses 1 "compressed with gzip" create $N --features "$T/x.gz"
printf '\377\376i\0d\0' > "$T/utf16.txt"
refuses 1 "UTF-16" create $N --metadata "$T/utf16.txt"
refuses 1 "this is a moxi file" create $N --features "$T/biom.moxi"
printf 'id\ta\nx\tcaf\351\n' > "$T/latin1.tsv"
refuses 1 "latin1.tsv:2: the text is not valid UTF-8" create $N --metadata "$T/latin1.tsv"
printf 'id\ta\nx\ta\0b\n' > "$T/zero.tsv"
refuses 1 "zero.tsv:2: a cell holds a zero byte" create $N --metadata "$T/zero.tsv"
refuses 1 "nothing.tsv: cannot open" create $N --features nothing.tsv --cols samples
create collideb $B --metadata features.csv
has "collide: with the taxonomy of a BIOM table" "features.csv: the column 'Phylum' becomes the field \`Phylum_1\`, because \`features\` has a field 'Phylum' already" "$T/collideb.said"
refuses 2 "--hierarchy: \`features\` has no field 'Family'" create $N $PLAIN --metadata features.csv --hierarchy Phylum Family
refuses 2 "--hierarchy names the field 'Phylum' twice" create $N $PLAIN --metadata features.csv --hierarchy Phylum Phylum
refuses 2 "--level-confidence: 'Genus' is not a level of this hierarchy" create $N $PLAIN --metadata features.csv --hierarchy Phylum --level-confidence Genus Genus_prob
refuses 2 "--level-confidence: \`features\` has no field 'x'" create $N $PLAIN --metadata features.csv --hierarchy Genus --level-confidence Genus x
refuses 2 "--ranks: features.csv has no column of lineages" create $N $PLAIN --metadata features.csv --ranks A B
refuses 1 "there are names for 2 levels" create $N $B --ranks A B
refuses 1 "lacks 1 of the 4 identifiers of the axis \`samples\`, the first is 's2'" create $N --metadata "$T/samples.tsv" --from its.tsv --strict
refuses 1 "lacks 1 of the 4 identifiers of the axis \`features\`, the first is 'OTU_3'" create $N $B --tree tree_subset.nwk --strict

refuses 1 "bad_open.nwk:1: a '(' is never closed" create $N $B --tree bad_open.nwk
refuses 1 "a ')' has no matching '(' (at character 14)" create $N $B --tree bad_close.nwk
refuses 1 "bad_length.nwk:2: 'abc' is not a branch length (at character 7)" create $N $B --tree bad_length.nwk
refuses 1 "a branch length is missing" create $N $B --tree bad_no_length.nwk
refuses 1 "a quoted label is never closed" create $N $B --tree bad_quote.nwk
refuses 1 "comment is never closed" create $N $B --tree bad_comment.nwk
refuses 1 "is missing before '('" create $N $B --tree bad_no_comma.nwk
refuses 1 "a tip has no name" create $N $B --tree bad_tip.nwk
refuses 1 "there must be one tree" create $N $B --tree bad_two_trees.nwk
refuses 1 "the tip 'OTU_1' occurs twice" create $N $B --tree bad_twice.nwk
refuses 1 "more than a length, a bootstrap value and a probability" create $N $B --tree bad_two_lengths.nwk
refuses 1 "no tip of the tree is on the axis \`features\`" create $N $B --tree bad_none.nwk
refuses 1 "NEXUS" create $N $B --tree bad_nexus.nwk
refuses 1 "must begin with '('" create $N $B --tree bad_no_parens.nwk
refuses 1 "there is no tree in the text" create $N $B --tree bad_empty.nwk
refuses 1 "4 of the 6 tips are not on the axis \`features\`, the first is 'x1'; --prune drops them" create $N $B --tree tree_extra.nwk

refuses 2 "--tree tree.nwk: there are several feature axes, \`features\`, \`its_cols\`; say which with --on" create $N --metadata "$T/samples.tsv" $B --from its.tsv --tree tree.nwk
refuses 2 "--tree tree.nwk: --on: there is no axis \`c\`" create $N $B --tree tree.nwk --on c
refuses 2 "--tree tree.nwk: there is no feature axis; name the axis with --on" create $N --metadata typed.csv --tree tree.nwk
refuses 2 "there is a tree \`tree\` already; give this one another name with --name" create $N $B --tree tree.nwk --tree tree.nwk
refuses 2 "there is a hierarchy \`h\` already; give this one another name with --name" create $N --metadata typed.csv --hierarchy site --on samples --name h --hierarchy site --on samples --name h
refuses 2 "the attribute 'title' of the file must be one string" create $N $B --attr title 1 --as uint8
refuses 2 "the attribute 'title' of the file must be one string" create $N $B --attr title a b
refuses 2 "the attribute 'title' of the file must be one string" create $N $B --attr title a --sequence
refuses 2 "the attribute 'data_owner' of the file must be a sequence of strings" create $N $B --attr data_owner 1 --as integer
refuses 2 "the attribute 'feature_type' of an axis must be one string" create $N $B --attr feature_type true --as bool --on features
refuses 2 "the attribute 'unit' of a field must be one string" create $N --metadata typed.csv --attr unit years --as enum --on age
refuses 2 "the attribute 'run_date' of a matrix must be one date or datetime" create $N $B --attr run_date today --as string --on matrix
refuses 2 "--as: 'foo' is not a type" create $N $B --attr x y --as foo
refuses 2 "has no key" create $N $B --attr "" 1
refuses 2 "has a control character" create $N $B --attr "a${TAB}b" 1
refuses 2 "the attribute 'title' is given twice" create $N $B --attr title a --attr title b
refuses 2 "use --file-written" create $N $B --attr file_written 1
refuses 2 "names this program and cannot be set" create $N $B --attr file_writer me
refuses 2 "--file-written: 'yesterday' is not a time" create $N $B --file-written yesterday
refuses 2 "--sep: 'ab' is not a separator" create $N $B --sep ab
refuses 2 "there is no command 'foo'" foo
refuses 2 "there is no command 'foo'" help foo

# types, stores, attributes and other options
refuses 1 "typed.csv:2: 'gut' is not one of the 1 levels" create $N --metadata typed.csv --type site 'enum(oral)'
refuses 1 "typed.csv:2: 300 does not fit the type uint8" create $N --metadata typed.csv --type n uint8
refuses 1 "'gut' is not an integer" create $N --metadata typed.csv --type site int8
refuses 1 "'gut' is neither true nor false" create $N --metadata typed.csv --type site bool
refuses 1 "'gut' is not a date" create $N --metadata typed.csv --type site date
refuses 1 "'gut' is not on the axis \`samples\`" create $N --metadata typed.csv --type site 'ref(samples)'
refuses 1 "typed.csv: the column 'site' refers to the axis \`x\`, and there is none" create $N --metadata typed.csv --type site 'ref(x)'
refuses 1 "'[a' is never closed" create $N --metadata "$(printf 'id,l\nx,[a\n' > "$T/l.csv"; echo "$T/l.csv")" --type l 'list(string)'
refuses 1 "text follows the list" create $N --metadata "$(printf 'id,l\nx,[a]b\n' > "$T/l.csv"; echo "$T/l.csv")" --type l 'list(string)'
refuses 1 "gives reasons for the column 'x', which does not exist" create $N --metadata typed.csv --type why 'reason(x)'
refuses 1 "there is a reason for a missing value, 'gut', but the value is '34'" create $N --metadata typed.csv --type site 'reason(age)'
refuses 2 "'foo' is not a type" create $N --metadata typed.csv --type site foo
refuses 2 "needs its levels" create $N --metadata typed.csv --type site ordered
refuses 2 "the level 'a' is given twice" create $N --metadata typed.csv --type site 'enum(a;a)'
refuses 2 "never closed" create $N --metadata typed.csv --type site 'list(string'
refuses 2 "--type nope: typed.csv has no column 'nope'" create $N --metadata typed.csv --type nope string
refuses 2 "--ordered site: the level 'a' is given twice" create $N --metadata typed.csv --ordered site a b a
refuses 1 "'TRUE' is not a number (column 'T1'); for a matrix of true and false use --store bool" create $N $ONE --features member.tsv
refuses 2 "a list cannot hold lists" create $N --metadata typed.csv --type tags 'list(list(string))'
refuses 1 "1.5 (row 's3', column 'its1') is not an integer" create $N --from its.tsv --store integer
refuses 1 "lopsided.csv: the matrix is not symmetric" create $N --features lopsided.csv --store symmetric
refuses 1 "needs the same identifiers" create $N $B --store symmetric
refuses 1 "does not fit the type uint8" create $N $B --store uint8
refuses 1 "cannot be kept exactly" create $N --from big.tsv
refuses 2 "'odd' is not one of dense" create $N $B --store odd
refuses 2 "a dense matrix stores every cell" create $N $B --store dense implicit-missing
refuses 2 "--compression needs \`none\`, \`zstd\`, or" create $N $B --compression gzip
refuses 2 "--compression needs \`none\`, \`zstd\`, or" create $N $B --compression zstd 99
refuses 2 "--compression needs \`none\`, \`zstd\`, or" create $N $B --compression none 3
refuses 2 "needs a number of cells" create $N $B --chunk-cells 0
refuses 2 "needs auto, name or support" create $N $B --tree tree.nwk --node-labels x
refuses 1 "s4.csv:3: 's4' is not a row of the matrix \`matrix\`; --prune leaves such rows out" create $N --metadata "$T/samples.tsv" $B --metadata "$(printf 'id,x\ns1,1\ns4,1\n' > "$T/s4.csv"; echo "$T/s4.csv")" --on matrix
create sideprune --metadata "$T/samples.tsv" $B --metadata "$T/s4.csv" --on matrix --prune
says "fields of a side: --prune" "$T/s4.csv: fields of the rows of the matrix \`matrix\`; 1 row is left out" sideprune
refuses 1 "zz.csv:2: 'zz' is neither a row nor a column of the matrix \`matrix\`" create $N $B --metadata "$(printf 'id,x\nzz,1\n' > "$T/zz.csv"; echo "$T/zz.csv")" --on matrix
refuses 2 "--on: there is no axis or matrix \`x\`" create $N $B --metadata "$T/zz.csv" --on x
refuses 2 "its identifiers are those of rows and of columns of the matrix \`dist\`, so they do not say which of the two the table is about; the packages for R and Python can add such fields" create $N --features "$D/dist.tsv" --metadata "$D/ages.tsv" --on dist
refuses 1 "must number the steps" create $N $B --history "$(printf 'tool,version\nx,1\n' > "$T/h.csv"; echo "$T/h.csv")"
refuses 1 "cannot be an empty text" create $N --metadata "$(printf 'id,l\nx,""\ny,b\n' > "$T/l.csv"; echo "$T/l.csv")" --hierarchy l --on samples
refuses 2 "must be one number" create $N $B --attr depth 1 --as string --on matrix
refuses 2 "'x' is not a number" create $N $B --attr depth x --on matrix
refuses 2 "the hash of a file is computed" create $N $B --attr sha256 x
refuses 2 "lists the SHA-256 of files" create $N $B --attr derived_from x
refuses 2 "the identifier is empty" create $N $B --attr identifier ""
refuses 1 "is not a branch length; a label such as 95:name must stand in single quotes" create $N --features "$T/four.tsv" --cols samples $X --tree "$(echo '((a,b)0.98:g__X:0.3,(c,d));' > "$T/bad.nwk"; echo "$T/bad.nwk")"
refuses 1 "the parent 'q' is not in the table" create $N --features "$T/four.tsv" --cols samples $X --tree "$(printf 'node,parent\na,q\n' > "$T/bad.csv"; echo "$T/bad.csv")"
refuses 1 "has no column 'colour'" create $N --features "$T/four.tsv" --cols samples $X --tree "$(printf 'node,colour\na,q\n' > "$T/bad.csv"; echo "$T/bad.csv")"
refuses 1 "children come first" create $N --features "$T/four.tsv" --cols samples $X --tree "$(printf 'node,parent,tip\nr,x,\nx,r,\ny,,\na,x,a\nb,r,b\nc,y,c\n' > "$T/bad.csv"; echo "$T/bad.csv")"

# folders
refuses 1 "typed.csv: 3 of its 3 identifiers are not on the axis" create $N --from everything --metadata typed.csv --on samples
refuses 2 "--name is for a BIOM table, and this is a folder" create $N --from everything --name x
refuses 2 "--from must be the only action of \`moxi create\`" create $N --from everything --reencode --attr a b
refuses 2 "--reencode goes with a folder" create $N $B --reencode
refuses 1 "..: " create $N --from ..
refuses 1 "there is a file or a folder of this name already; --force writes over it" export "$T/biom.moxi" --all --to "$T/folder"
refuses 1 "there is a file or a folder of this name already; --force writes over it" export "$T/biom.moxi" --all --to "$T/biom.moxi"
refuses 1 "this is a file, and tables go into a folder" export "$T/biom.moxi" --all --to "$T/biom.moxi" --force
refuses 2 "--sep is for one table" export "$T/biom.moxi" --all --to "$T/f" --sep comma
# spoil TEXT SED-SCRIPT [FILE]: a change to the folder that must be refused.
spoil() {
    rm -rf "$T/spoilt"
    cp -r everything "$T/spoilt"
    sed "$2" "everything/${3:-moxi.tsv}" > "$T/spoilt/${3:-moxi.tsv}"
    refuses 1 "$1" create $N --from "$T/spoilt"
}
spoil "this is not the list of a folder that moxi has written: it has a column 'moxi.tsv'" 1d
spoil "its first row must be about the folder" 2d
spoil "version=2 of such a folder is not known" 's/version=1/version=2/'
spoil "version= of such a folder is not known" 's/version=1 //'
spoil "moxi.tsv:3: the row of axis \`\` needs something in the column 'name'" "3s/axis${TAB}samples/axis${TAB}NA/; /^samples.tsv${TAB}axis${TAB}samples${TAB}[^N]/d"
spoil "the first axis holds the samples, so it cannot be one of features" '3s/NA$/features/'
spoil "two axes are called \`samples\`" "s/axis${TAB}nothing/axis${TAB}Sample/"
spoil "the first axis holds the samples, so its name is \`samples\`, and not \`swabs\`" "s/axis${TAB}samples/axis${TAB}swabs/"
spoil "'colour' is not one of folder, axis" "s/${TAB}tree${TAB}/${TAB}colour${TAB}/"
spoil "tree has no option 'colour'" 's/unrooted/colour/'
spoil "or it is given twice" 's/implicit-zero/sparse/'
spoil "there is no axis \`x\`" "s/int8${TAB}nothing/int8${TAB}x/"
spoil "the column 'age' does not stand below its object" 3d
spoil "samples.tsv has no column 'aeg'" "s/${TAB}age${TAB}/${TAB}aeg${TAB}/"
spoil "is not the name of a file in the folder" 's/^history.tsv/..\/history.tsv/'
spoil "is not the name of a file in the folder" 's/^history.tsv/\/etc\/passwd/'
spoil "does not add up to the 3 rows" 's/chunk-rows=1;2/chunk-rows=1;1/'
spoil "chunk-rows= must be numbers" 's/chunk-rows=1;2/chunk-rows=x/'
spoil "a matrix is dense or sparse, and not both" 's/implicit-zero/dense/'
spoil "cannot have the option implicit-missing" "s/dense full/dense implicit-missing/"
spoil "a matrix cannot have the type string" "s/NA${TAB}bool/NA${TAB}string/"
spoil "does not fit the type uint8" 's/uint64/uint8/'
spoil "a confidence must follow" "/${TAB}Kingdom${TAB}level/d"
spoil "has the type level or confidence, and not 'x'" "s/${TAB}confidence${TAB}/${TAB}x${TAB}/"
spoil "the hierarchy \`place\` has no level" "/${TAB}site${TAB}level/d"
spoil "a second row 'history'" '$s/attributes/history/g'
spoil "sha256= must be 64 digits" 's/sha256=0/sha256=x/'
spoil "'s9' is not on the axis \`samples\`" 's/^s4/s9/' counts.tsv
spoil "the attribute 'title' of the file must be one string" 's/	title	string	/	title	uint8	5/' attributes.tsv
spoil "the column 'tool' of the history must have the type string" "s/tool${TAB}string/tool${TAB}enum/"
spoil "is not one of the 5 levels" 's/	gut	/	elbow	/' samples.tsv
# a file that cannot be built leaves nothing behind, and an older one as it was
mkdir "$T/atomic"
cp "$T/biom.moxi" "$T/atomic/x.moxi"
printf 'id,run_date\ns1,2026-01-01\ns2,2026-01-01\ns3,2026-01-01\n' > "$T/run.csv"
for v in "--from big.tsv --name b" "--from biom.tsv --name b --store uint8" "--metadata $T/s4.csv --type x date" \
    "--from biom.tsv --name b --attr run_date 2026-01-01 --on b --metadata $T/run.csv --on b"; do
    for command in add create; do
        out=$T/atomic/x.moxi
        if [ $command = create ]; then out=$T/atomic/y.moxi; fi
        if "$MOXI" $command "$out" $(if [ $command = create ]; then echo "--metadata $T/samples.tsv"; fi) $v 2> /dev/null; then bad "atomic: $command: '$v' was accepted"
        elif [ "$(ls -A "$T/atomic" | grep -v '[.]lock$')" != x.moxi ]; then bad "atomic: $command: '$v' left $(ls -A "$T/atomic")"
        elif ! cmp -s "$T/biom.moxi" "$T/atomic/x.moxi"; then bad "atomic: $command: '$v' changed the old file"
        else good; fi
    done
done
refuses 1 "cannot create" create "$T/no/such/folder.moxi" $B

spoil "nothing here is the axis \`x\`" 's/^axis	samples/axis	x/' attributes.tsv
spoil "nothing here is the tree \`counts\`" 's/^matrix/tree/' attributes.tsv
spoil "with the field aeg" 's/	age	/	aeg	/' attributes.tsv
spoil "an attribute of matrix has not a name in the column 'field'" 's/^matrix	counts	NA/matrix	counts	run/' attributes.tsv
spoil "an attribute of history needs a name in the column 'field'" 's/^history	NA	time/history	NA	NA/' attributes.tsv
spoil "the column 'kind' has one of file" 's/^matrix/thing/' attributes.tsv
spoil "is given twice" 's/title/default/' attributes.tsv

# ---- what export writes, and where to -----------------------------------------------

# A study with samples s1 to s4; two matrices, one of them without features; a tree and a hierarchy; tags
# on a matrix, on fields and on a tree; and names that are moxi's own, or that no system takes for a file.
E=$T/E
mkdir "$E"
printf 'id\tage\tsite\tshannon\ns1\t30\tgut\t1.5\ns2\t\tskin\t2\ns3\t41\tgut\t2.5\ns4\t8\tskin\t3\n' > "$E/s.tsv"
printf 'id\ts1\ts2\ts4\na1\t5\t0\t1\na2\t0\t0\t0\na3\t0\t7\t0\n' > "$E/16s.tsv"
printf 'id\tPC1\tPC2\ns1\t0.5\t1\ns2\t-1\t0\ns3\t0\t0.25\ns4\t1\t1\n' > "$E/pcoa.tsv"
printf 'id\tGenus\tSpecies\na1\tA\tx\na2\tB\t\na3\tB\ty\n' > "$E/tax.tsv"
printf 'id\tdepth\ns1\t10\ns2\t20\ns4\t30\n' > "$E/depth.tsv"
printf '((a1,a2),a3);' > "$E/phylo.nwk"
create study --metadata "$E/s.tsv" --features "$E/16s.tsv" --rows asvs --tag raw --metadata "$E/tax.tsv" --on asvs --hierarchy Genus Species --on asvs --name tax \
    --tree "$E/phylo.nwk" --tag who me --results "$E/pcoa.tsv" --cols pcs --tag result --metadata "$E/depth.tsv" --on 16s --tag result no --attr result true --as bool --on shannon \
    --attr result true --as bool --on Species
X=$T/study.moxi
out() { "$MOXI" export "$X" "$@" 2> "$T/err" || { echo "status $?"; cat "$T/err"; }; }
# the files of the folder, in the order of their bytes in every locale
list_dir() { (export LC_ALL=C; cd "$T/dir" && printf '%s ' *); }
# files LABEL NAMES ARGS...: the folder has these files, and moxi.tsv
files() {
    local label=$1 want=$2 got
    shift 2
    rm -rf "$T/dir"
    "$MOXI" export "$X" "$@" --to "$T/dir" 2> "$T/err" || { bad "$label: $(cat "$T/err")"; return; }
    if [ -s "$T/err" ]; then bad "$label: it said $(cat "$T/err")"; fi
    got=$(list_dir)
    if [ "$got" = "$want " ]; then good; else bad "$label: $got"; fi
}
REST="asvs.tsv attributes.tsv moxi.tsv"
files "export: everything but matrices" "$REST pcs.tsv phylo.nwk samples.tsv"
files "export: --all" "16s.tsv 16s_attached_rows.tsv $REST pcoa.tsv pcs.tsv phylo.nwk samples.tsv" --all
files "export: names" "16s.tsv 16s_attached_rows.tsv moxi.tsv samples.tsv" Sample 16s
files "export: a hierarchy and a tree" "asvs.tsv moxi.tsv phylo.nwk" tax phylo
files "export: --metadata" "asvs.tsv moxi.tsv pcs.tsv samples.tsv" --metadata
files "export: --metadata AXIS..." "asvs.tsv moxi.tsv samples.tsv" --metadata samples asvs
files "export: --features" "16s.tsv 16s_attached_rows.tsv moxi.tsv" --features
files "export: --tagged" "asvs.tsv moxi.tsv pcoa.tsv pcs.tsv samples.tsv" --tagged result
files "export: --tagged, true in words" "asvs.tsv moxi.tsv pcoa.tsv pcs.tsv samples.tsv" --tagged result true
files "export: --tagged, a field of one side of a matrix" "16s_attached_rows.tsv moxi.tsv" --tagged result no
files "export: --tagged, twice" "16s.tsv 16s_attached_rows.tsv asvs.tsv moxi.tsv phylo.nwk" --tagged raw --tagged who me
files "export: --long names a matrix" "16s.tsv 16s_attached_rows.tsv $REST pcs.tsv phylo.nwk samples.tsv" --long 16s
files "export: --long and --wide" "moxi.tsv pcoa.tsv pcs.tsv" pcs --long --wide pcoa
has "export: --wide" "samples${TAB}pcs${TAB}dense" "$T/dir/moxi.tsv"
same "export: of one that is tagged" "id${TAB}shannon
s1${TAB}1.5
s2${TAB}2
s3${TAB}2.5
s4${TAB}3" sh -c '"$1" export "$2" --tagged result --to "$3" --force && cat "$3/samples.tsv"' sh "$MOXI" "$X" "$T/dir"
same "export: one matrix, long" "samples${TAB}pcs${TAB}value
s1${TAB}PC1${TAB}0.5
s1${TAB}PC2${TAB}1
s2${TAB}PC1${TAB}-1
s2${TAB}PC2${TAB}0
s3${TAB}PC1${TAB}0
s3${TAB}PC2${TAB}0.25
s4${TAB}PC1${TAB}1
s4${TAB}PC2${TAB}1" out pcoa --long
same "export: --cols samples" "asvs${TAB}s1${TAB}s2${TAB}s4
a1${TAB}5${TAB}0${TAB}1
a2${TAB}0${TAB}0${TAB}0
a3${TAB}0${TAB}7${TAB}0" out 16s --cols samples
same "export: --rows samples" "$(out 16s)" out 16s --rows samples
same "export: --fields" "id,shannon,age
s1,1.5,30
s2,2,NA
s3,2.5,41
s4,3,8" sh -c '"$1" export "$2" --metadata samples --fields shannon age --sep comma | awk -F, "{ print \$1 \",\" \$3 \",\" \$2 }"' sh "$MOXI" "$X"
same "export: a hierarchy is its levels" "id${TAB}Genus${TAB}Species
a1${TAB}A${TAB}x
a2${TAB}B${TAB}NA
a3${TAB}B${TAB}y" out tax
same "export: --nodes" "node${TAB}parent${TAB}tip
0${TAB}3${TAB}a1
1${TAB}3${TAB}a2
2${TAB}4${TAB}a3
3${TAB}4${TAB}NA
4${TAB}NA${TAB}NA" out phylo --nodes
# --force takes the files of an older export away, and nothing else
rm -rf "$T/dir"
"$MOXI" export "$X" --all --to "$T/dir" 2> "$T/err" && echo mine > "$T/dir/notes.txt"
"$MOXI" export "$X" samples --to "$T/dir" --force --verbose 2> "$T/said" || bad "export: --force: $(cat "$T/said")"
if [ "$(list_dir)" = "moxi.tsv notes.txt samples.tsv " ]; then good; else bad "export: --force: $(list_dir)"; fi
if [ "$(plain < "$T/said" | tr '\\' / | tr '\n' ' ')" = "T/dir/samples.tsv T/dir/moxi.tsv " ]; then good; else bad "export: --verbose: $(cat "$T/said")"; fi
refuses 1 "there is a file of this name already" export "$X" samples --to "$T/dir/samples.tsv"
"$MOXI" export "$X" samples --to "$T/dir/samples.csv" && "$MOXI" export "$X" pcoa --to "$T/dir/samples.csv" --force
if [ "$(head -1 "$T/dir/samples.csv" | tr -d '\r')" = samples,PC1,PC2 ]; then good; else bad "export: a .csv file has commas: $(head -1 "$T/dir/samples.csv")"; fi
# a part of a file makes a file of its own, without what is said about the rest
for what in "--metadata" "samples 16s asvs" "samples asvs --features" "" "samples --tagged result" "asvs --attr" "samples pcs --history --attr"; do
    case "$what" in *history*) "$MOXI" add "$T/study.moxi" --attr title T; X=$T/study.moxi ;; esac
    rm -rf "$T/dir" "$T/part.moxi"
    "$MOXI" export "$X" $what --to "$T/dir" 2> "$T/err" && case "$what" in *samples*|--metadata|"") "$MOXI" create "$T/part.moxi" --from "$T/dir" 2>> "$T/err" && "$MOXI" validate "$T/part.moxi" > /dev/null 2>> "$T/err" ;; esac
    if [ $? = 0 ] && [ ! -s "$T/err" ]; then good; else bad "export: a part, '$what': $(cat "$T/err")"; fi
done
# a long table of a folder gives the same matrix
"$MOXI" export "$X" --all --long --to "$T/longer" 2> "$T/err" || bad "export: --all --long: $(cat "$T/err")"
has "export: --all --long" "samples${TAB}asvs${TAB}long dense row-map" "$T/longer/moxi.tsv"
"$MOXI" create "$T/longer.moxi" --from "$T/longer" --reencode 2> "$T/err" || bad "a folder with long tables: $(cat "$T/err")"
if cmp -s <("$MOXI" dump "$X" | grep -v '"sha256"') <("$MOXI" dump "$T/longer.moxi" | grep -v '"sha256"'); then good; else bad "a folder with long tables: another file"; fi
sed -i.bak '2p' "$T/longer/16s.tsv"
refuses 1 "a second line for the row 's1' and the column 'a1'" create $N --from "$T/longer"
# names that are moxi's own or that no system takes, and two that some systems cannot tell apart
set --
for x in moxi History attributes 'a/b\c*?"<>|%' .hidden con.1 LPT1; do printf 'id\nx\n' > "$E/x.tsv"; set -- "$@" --metadata "$E/x.tsv" --name "$x"; done
create names --metadata "$E/s.tsv" "$@" --tree "$(printf '(x,x2);' > "$E/x.nwk"; echo "$E/x.nwk")" --on moxi --name "$(printf 'n%.0s' $(seq 1 200))" --prune
set --
files2=$(rm -rf "$T/dir"; "$MOXI" export "$T/names.moxi" --all --to "$T/dir" && cd "$T/dir" && LC_ALL=C ls -A | cut -c 1-40 | tr '\n' ' ')
if [ "$files2" = "%2Ehidden.tsv %4CPT1.tsv %63on.1.tsv %History.tsv %attributes.tsv %moxi.tsv a%2Fb%5Cc%2A%3F%22%3C%3E%7C%25.tsv attributes.tsv moxi.tsv nnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnn samples.tsv " ]; then good; else bad "export: names that cannot be those of files: $files2"; fi
# ---- SQL (check_sql.py loads it into databases) ----------------------------------------

"$MOXI" export "$X" --format sql --all --to "$T/study.sql" || bad "sql: an error"
for x in '  "id" TEXT NOT NULL PRIMARY KEY,' '  "age" BIGINT,' '  "shannon" DOUBLE PRECISION' "('s2', NULL, 'skin', 2)," '  "samples" TEXT NOT NULL REFERENCES "samples" ("id"),' "('s2', 'a3', 7)," \
    'CREATE TABLE "16s_attached_rows" (' '  "parent" BIGINT,' '  "tip" TEXT REFERENCES "asvs" ("id")' "('hierarchy', 'tax', 'Species', 'moxi:level', 'uint32', '2')" 'COMMIT;'; do
    has "sql" "$x" "$T/study.sql"
done
same "sql: on standard output" "$(cat "$T/study.sql")" "$MOXI" export "$X" --all --format sql
if [ "$("$MOXI" export "$X" --format sql | grep "^CREATE" | tr -d '\r' | tr '\n' ' ')" = 'CREATE TABLE "samples" ( CREATE TABLE "asvs" ( CREATE TABLE "pcs" ( CREATE TABLE "phylo" ( CREATE TABLE "moxi_history" ( CREATE TABLE "moxi_attributes" ( ' ]; then good; else bad "sql: no WHAT"; fi
same "sql: --wide --cols samples" "CREATE TABLE \"16s\" (
  \"asvs\" TEXT NOT NULL PRIMARY KEY REFERENCES \"asvs\" (\"id\"),
  \"s1\" BIGINT,
  \"s2\" BIGINT,
  \"s4\" BIGINT
);
INSERT INTO \"16s\" VALUES
('a1', 5, 0, 1),
('a2', 0, 0, 0),
('a3', 0, 7, 0);
COMMIT;" sh -c '"$1" export "$2" --wide 16s --tagged raw --cols samples --format sql | sed -n "/16s\" (/,/COMMIT/p" | grep -v attached | sed "/^CREATE TABLE .moxi/,/^);/d; /^  .id/,/^(.s4., 30);/d; /^  .kind/d"' sh "$MOXI" "$X"
awk 'BEGIN { printf "id"; for (i = 1; i <= 1000; i++) printf "\tf%d", i; print ""; for (r = 1; r <= 2; r++) { printf "s%d", r; for (i = 1; i <= 1000; i++) printf "\t%d", i % 7; print "" } }' > "$T/wide.tsv"
create toowide --features "$T/wide.tsv"
refuses 1 "the matrix \`wide\` would be a table with 1001 columns. PostgreSQL takes 1600, and no more than 1000 numbers in a row, and SQLite takes 2000 columns. Use --long" export "$T/toowide.moxi" --wide --all --format sql
if "$MOXI" export "$T/toowide.moxi" wide --format sql > /dev/null 2> "$T/err" && "$MOXI" export "$T/toowide.moxi" wide --wide --cols samples --format sql > /dev/null 2>> "$T/err"; then good; else bad "sql: long, or the other way: $(cat "$T/err")"; fi
printf 'id\ta\tA\ns1\t1\t2\n' > "$T/case.tsv"
create case --features "$T/case.tsv"
refuses 1 "since there is another one like 'A' but for letter case. Use --long" export "$T/case.moxi" --wide --all --format sql
refuses 2 "--sep is not for --format sql" export "$X" samples --format sql --sep comma
refuses 2 "--nodes is not for --format sql" export "$X" phylo --format sql --nodes

# a table that is exported is read back without options
"$MOXI" export "$T/shared.moxi" a --to "$T/a.tsv"
create shared2 --features "$T/a.tsv" --cols otus
same "export and create" "$(cat "$T/a.tsv")" "$MOXI" export "$T/shared2.moxi" a

refuses 1 "there is no axis, matrix, tree or hierarchy \`x\`" export "$T/biom.moxi" x
refuses 1 "there is one that differs in letter case" export "$T/biom.moxi" MATRIX
refuses 1 "there is no axis, matrix, tree or hierarchy \`x\`" export "$T/biom.moxi" --metadata x
refuses 1 "--metadata: \`matrix\` is not an axis" export "$T/biom.moxi" --metadata matrix
refuses 1 "--long: \`features\` is not a matrix" export "$T/biom.moxi" --long features
refuses 1 "the rows of this matrix have no fields of their own" export "$T/biom.moxi" matrix_attached_rows
refuses 1 "nothing has the attribute 'x' with the value true" export "$T/biom.moxi" --tagged x
refuses 1 "the file has no history" export "$T/biom.moxi" --history
refuses 1 "has no field 'x'" export "$T/biom.moxi" --metadata samples --fields x
refuses 1 "no matrix has a feature axis" export "$T/map.moxi" --features
refuses 2 "--fields is for the table of one axis" export "$T/biom.moxi" --metadata --fields x
refuses 2 "--fields is for the table of one axis" export "$T/biom.moxi" matrix --fields x
refuses 2 "here are 2 tables, which go into a folder; name it with --to" export "$T/biom.moxi" matrix samples
refuses 2 "--format takes tsv, sql or biom, not 'csv'" export "$T/biom.moxi" matrix --format csv
refuses 2 "only biom has two" export "$T/biom.moxi" matrix --format tsv json
refuses 2 "--force is about the file or the folder of --to" export "$T/biom.moxi" matrix --force
refuses 2 "and not in both" export "$T/biom.moxi" matrix --rows samples --cols samples
refuses 2 "--rows takes \`samples\`, and not 'features'" export "$T/biom.moxi" matrix --rows features
refuses 2 "are both about every matrix" export "$T/biom.moxi" --long --wide
refuses 2 "--all is given twice" export "$T/biom.moxi" --all --all
refuses 2 "no file given; it comes first" export --all
refuses 2 "no file given" export
refuses 2 "unknown option '--samples'" export "$T/biom.moxi" matrix --samples
refuses 1 "cannot open" info nothing.moxi

# ---- validate and dump -------------------------------------------------------------

refuses 1 "biom.tsv: " validate biom.tsv
head -c 1000 "$T/biom.moxi" > "$T/cut.moxi"
refuses 1 "cut.moxi: " validate "$T/cut.moxi"
size=$(wc -c < "$T/biom.moxi")
{ head -c 9 "$T/biom.moxi"; printf '\0\1\0\7'; tail -c $((size - 13)) "$T/biom.moxi"; } > "$T/flip.moxi"
refuses 1 "flip.moxi: " validate "$T/flip.moxi"
refuses 2 "no file given" validate
"$MOXI" validate "$T/cut.moxi" "$T/biom.moxi" > "$T/out" 2> /dev/null
if [ $? -eq 1 ] && grep -q "biom.moxi: valid" "$T/out"; then good; else bad "validate goes on after a bad file"; fi
"$MOXI" info --json "$T/biom.moxi" > "$T/a.json"
"$MOXI" dump "$T/biom.moxi" > "$T/b.json"
if cmp -s "$T/a.json" "$T/b.json"; then good; else bad "info --json"; fi
for c in "" create add actions export info validate dump types keys; do
    if "$MOXI" help $c | grep -Eq '^(usage: moxi|Types of columns|Attributes that|The actions of)'; then good; else bad "help $c"; fi
done
if [ "$("$MOXI" help keys | grep -v '^  moxi ' | grep -c '^  [a-z]')" -eq 53 ]; then good; else bad "help keys lists 44 keys and 9 columns"; fi
if "$MOXI" --version | grep -q '^moxi [0-9]'; then good; else bad "--version"; fi

# ---- the example of the README ---------------------------------------------------------

# The README, docs/example/build.sh and the program agree: the commands are the same, every
# input file is shown as it is, and every line of output is one that the program prints.
cp -r "$HERE/../../../docs/example" "$T/example"
mkdir "$T/bin"
cp "$MOXI" "$T/bin/"
tr -d '\r' < "$HERE/../../../README.md" | sed -n '/^### 1\. /,/^## What else/p' > "$T/readme"
if (cd "$T/example" && PATH="$T/bin:$PATH" sh build.sh > "$T/example.out" 2>&1); then good; else bad "docs/example/build.sh: $(tail -n 1 "$T/example.out")"; fi
if [ "$(grep -c '^moxi: ' "$T/example.out")" = 0 ]; then good; else bad "the example: $(grep '^moxi: ' "$T/example.out")"; fi
# and what the commands say with --verbose, of which the README shows a line
cp -r "$HERE/../../../docs/example" "$T/verbose"
sed -E 's/^moxi (create|add) study2?[.]moxi/& --verbose/' "$T/verbose/build.sh" > "$T/verbose/v.sh"
if (cd "$T/verbose" && PATH="$T/bin:$PATH" sh v.sh > "$T/verbose.out" 2>&1); then good; else bad "docs/example/build.sh with --verbose: $(tail -n 1 "$T/verbose.out")"; fi
for f in study study2; do # one piece at a time, and all in one command: the same but for what is about the file and its steps
    "$MOXI" info "$T/example/$f.moxi" 2> "$T/err" | sed '1,/^axes$/d;/^history/,$d;/^$/d' > "$T/$f.parts"
done
if [ -s "$T/study.parts" ] && cmp -s "$T/study.parts" "$T/study2.parts"; then good; else bad "the single command of the README makes another file: $(diff "$T/study.parts" "$T/study2.parts" | head -5)"; fi
sed -n '/^```sh$/,/^```$/p' "$T/readme" | grep -v '^```' > "$T/a.txt"
grep -Ev '^#|^$|^set -e|^moxi info' "$T/example/build.sh" > "$T/b.txt"
if [ -s "$T/a.txt" ] && diff "$T/a.txt" "$T/b.txt" > "$T/diff"; then good; else bad "the commands of the README are not those of docs/example/build.sh: $(head -5 "$T/diff")"; fi

# shown FILE FOLDER: runs each cat, head and expand that a Markdown file shows, in the folder, and
# compares what it prints with what is shown. Tabs count as a terminal shows them, with a stop at
# every eighth column. Prints the commands that were run.
shown() {
    local md=$1 dir=$2 command line
    tr -d '\r' < "$md" | awk -v to="$T/shown" '
        /^```console$/ { open = 1; next }
        /^```$/ { open = 0; out = ""; next }
        open && /^[$] / { out = ""; if ($2 ~ /^(cat|head|expand)$/) { out = to "." ++n; print substr($0, 3) > (to ".commands"); printf "" > out } next }
        open && out != "" { print > out }
        BEGIN { printf "" > (to ".commands") }'
    line=0
    while IFS= read -r command; do
        line=$((line + 1))
        case "$command" in *[\;\|\&\`\$\<\>/]*) bad "$md: '$command' is not run"; continue ;; esac
        (cd "$dir" && $command) 2> "$T/err" | tr -d '\r' | expand > "$T/want"
        if [ -s "$T/want" ] && diff "$T/want" "$T/shown.$line" > "$T/diff"; then good; else bad "$md: '$command' prints something else: $(cat "$T/err"; head -5 "$T/diff")"; fi
    done < "$T/shown.commands"
    cat "$T/shown.commands" > "$T/shown.all"
}
shown "$T/readme" "$T/example"
for f in "$T"/example/*.tsv "$T"/example/*.nwk; do
    if grep -q " $(basename "$f")\$" "$T/shown.all"; then good; else bad "the README does not show $(basename "$f")"; fi
done
if grep -q '^|' "$T/readme"; then bad "the README shows a file as a Markdown table"; else good; fi

# what `moxi info` prints: the blocks without the files
awk '/^```console$/ { open = 1; next } /^```$/ { open = file = 0; next } open && /^[$] / { file = $2 != "moxi"; next } open && !file' "$T/readme" > "$T/info.txt"
grep -Ev '^(│| )*[.][.][.]$|^$' "$T/info.txt" > "$T/a.txt"
cat "$T/example.out" "$T/verbose.out" | tr -d '\r' > "$T/b.txt"
if [ -s "$T/a.txt" ] && ! grep -vxFf "$T/b.txt" "$T/a.txt" > "$T/diff"; then good; else bad "the README shows what moxi does not print: $(head -5 "$T/diff")"; fi
# the whole of the finished file is there, in order
sed -n '/^### The finished file/,$p' "$T/readme" | sed -n '/^```console$/,/^```$/p' | grep -v '^```\|^[$]' > "$T/a.txt"
tr -d '\r' < "$T/example.out" | sed -n '/^study.moxi$/h;/^study.moxi$/!H;${x;p;}' > "$T/want"
if cmp -s "$T/a.txt" "$T/want"; then good; else bad "the finished file of the README: $(diff "$T/a.txt" "$T/want" | head -5)"; fi

echo "$pass passed, $fail failed"
[ $fail -eq 0 ]
