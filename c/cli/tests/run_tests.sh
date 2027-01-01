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
    if ! "$MOXI" create -o "$f" --file-written 2026-01-02T03:04:05Z "$@" 2> "$T/err"; then
        bad "$name: create: $(cat "$T/err")"
        return
    fi
    "$MOXI" validate "$f" > /dev/null 2> "$T/err" || { bad "$name: validate: $(cat "$T/err")"; return; }
    "$MOXI" info "$f" > "$T/$name.info" 2> "$T/err" || { bad "$name: info: $(cat "$T/err")"; return; }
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

# refuses STATUS TEXT ARGS...: the program must fail with this status and with
# one line on standard error that contains TEXT, and must write no file.
refuses() {
    local status=$1 text=$2 got
    shift 2
    rm -f "$T/none.moxi"
    "$MOXI" "$@" > "$T/out" 2> "$T/err"
    got=$?
    if [ $got -ne "$status" ]; then bad "'$*': status $got, not $status: $(head -2 "$T/err")"
    elif [ "$(wc -l < "$T/err")" -ne 1 ]; then bad "'$*': not one line: $(cat "$T/err")"
    elif ! grep -qF -- "$text" "$T/err"; then bad "'$*': no '$text' in: $(cat "$T/err")"
    elif [ -e "$T/none.moxi" ]; then bad "'$*': left a file"
    else good; fi
}
N="-o $T/none.moxi"
TAB=$(printf '\t')

# ---- tables ----------------------------------------------------------------

# `biom convert` writes every number with a decimal point.
create biom biom.tsv --store integer
same "biom: the matrix" "feature${TAB}s1${TAB}s2${TAB}s3
OTU_1${TAB}0${TAB}5${TAB}2
OTU_2${TAB}1${TAB}0${TAB}0
OTU_3${TAB}300${TAB}0${TAB}0
OTU_4${TAB}0${TAB}0${TAB}7" "$MOXI" export "$T/biom.moxi"
same "biom: samples in rows" "sample,OTU_1,OTU_2,OTU_3,OTU_4
s1,0,1,300,0
s2,5,0,0,0
s3,2,0,0,7" "$MOXI" export "$T/biom.moxi" --samples-in-rows --sep comma
same "biom: the taxonomy" "feature-id${TAB}Kingdom${TAB}Phylum${TAB}Class${TAB}Order${TAB}Family${TAB}Genus${TAB}Species
OTU_1${TAB}Bacteria${TAB}Firmicutes${TAB}Bacilli${TAB}Lactobacillales${TAB}${TAB}${TAB}
OTU_2${TAB}Bacteria${TAB}Bacteroidota${TAB}${TAB}${TAB}${TAB}${TAB}
OTU_3${TAB}${TAB}${TAB}${TAB}${TAB}${TAB}${TAB}
OTU_4${TAB}Archaea${TAB}${TAB}${TAB}${TAB}${TAB}${TAB}" "$MOXI" export "$T/biom.moxi" --features feature
has "biom: uint16" "3 x 4 (sample x feature), uint16" "$T/biom.info"
create biomreal biom.tsv
has "a decimal point makes it floating point" "3 x 4 (sample x feature), float64" "$T/biomreal.info"
"$MOXI" create -o "$T/x.moxi" biom.tsv 2> "$T/hint"
has "a hint at integers" "--store matrix=integer" "$T/hint"

# BIOM text and back: the second file has the same bytes, so the same content.
"$MOXI" export "$T/biom.moxi" --biom -o "$T/again.tsv"
create biom2 "$T/again.tsv"
if cmp -s "$T/biom.moxi" "$T/biom2.moxi"; then good; else bad "biom: the round trip changed the file"; fi

# BIOM in JSON. biom_format.json is what `biom convert --to-json` makes of biom.tsv.
create biomjson biom_format.json --store integer
if cmp -s "$T/biom.moxi" "$T/biomjson.moxi"; then good; else bad "biom json: not the file that the table makes"; fi
"$MOXI" export "$T/biom.moxi" --biom=json -o "$T/again.json"
create biomjson2 "$T/again.json"
if cmp -s "$T/biom.moxi" "$T/biomjson2.moxi"; then good; else bad "biom json: the round trip changed the file"; fi
"$MOXI" create -o - --file-written 2026-01-02T03:04:05Z --store integer - < biom_format.json > "$T/pipe.moxi"
if cmp -s "$T/biom.moxi" "$T/pipe.moxi"; then good; else bad "biom json: not the same file from a pipe"; fi
create rich biom_rich.json
same "biom json: the matrix" "feature${TAB}s1${TAB}s$(printf '\303\251')2
g1${TAB}0${TAB}1.5
g2${TAB}2${TAB}0
g\"3\"${TAB}NA${TAB}-0.001" "$MOXI" export "$T/rich.moxi"
same "biom json: types of metadata" "sample-id${TAB}site${TAB}ph${TAB}fresh${TAB}note${TAB}both
#moxi:types${TAB}string${TAB}float64${TAB}bool${TAB}string${TAB}string
s1${TAB}gut${TAB}7${TAB}true${TAB}\"NA\"${TAB}1
s$(printf '\303\251')2${TAB}\"\"${TAB}6.25${TAB}false${TAB}${TAB}one" "$MOXI" export "$T/rich.moxi" --samples --types
same "biom json: lineages without prefixes" "feature-id${TAB}Rank1${TAB}Rank2${TAB}length${TAB}tags
g1${TAB}Bacteria${TAB}Bacilli${TAB}900${TAB}[x;y\\;z]
g2${TAB}Bacteria${TAB}${TAB}${TAB}[]
g\"3\"${TAB}${TAB}${TAB}1200${TAB}" "$MOXI" export "$T/rich.moxi" --features feature
has "biom json: its comment" "one of every kind of metadata" "$T/rich.info"
has "biom json: its type" "feature_type         gene" "$T/rich.info"
"$MOXI" export "$T/rich.moxi" --biom=json -o "$T/rich.json"
create rich2 "$T/rich.json"
if cmp -s "$T/rich.moxi" "$T/rich2.moxi"; then good; else bad "biom json: the round trip changed the rich table"; fi
create richer biom_rich.json --identifier mine --ranks Kingdom,Class --matrix-rows "$(printf 'id\tdepth\ns1\t3\n' > "$T/depth.tsv"; echo "$T/depth.tsv")"
has "biom json: the command line has the last word" "identifier             mine" "$T/richer.info"
has "biom json: names for the levels" "over feature: Kingdom, Class" "$T/richer.info"
same "biom json: two rows" "# Constructed from biom file
#OTU ID${TAB}s2${TAB}s3${TAB}taxonomy
OTU_1${TAB}5${TAB}2${TAB}k__Bacteria; p__Firmicutes; c__Bacilli; o__Lactobacillales; f__; g__; s__
OTU_2${TAB}0${TAB}0${TAB}k__Bacteria; p__Bacteroidota; c__; o__; f__; g__; s__
OTU_3${TAB}0${TAB}0${TAB}k__; p__; c__; o__; f__; g__; s__
OTU_4${TAB}0${TAB}7${TAB}k__Archaea; p__; c__; o__; f__; g__; s__" "$MOXI" export "$T/biom.moxi" --biom --rows 2-3
refuses 2 "says itself which are the samples" create $N biom_rich.json --samples-in-rows
refuses 1 "which can only be given as a matrix" create $N biom.tsv --samples biom_rich.json
refuses 2 "--biom can be --biom" export "$T/biom.moxi" --biom=hdf5
refuses 2 "has no meaning for JSON" export "$T/biom.moxi" --biom=json --sep comma

# The same table with CR LF, with CR, with a byte order mark and no final
# line end, and from standard input.
sed 's/$/\r/' biom.tsv > "$T/crlf.tsv"
tr '\n' '\r' < biom.tsv > "$T/cr.tsv"
{ printf '\357\273\277'; printf '%s' "$(cat biom.tsv)"; } > "$T/bom.tsv"
for v in crlf cr bom; do
    create "$v" "$T/$v.tsv" --store integer
    if cmp -s "$T/biom.moxi" "$T/$v.moxi"; then good; else bad "$v: not the same file"; fi
done
"$MOXI" create -o - --file-written 2026-01-02T03:04:05Z --store integer - < biom.tsv > "$T/pipe.moxi"
if cmp -s "$T/biom.moxi" "$T/pipe.moxi"; then good; else bad "pipe: not the same file"; fi

create union --matrix 16s=biom.tsv --matrix its=its.tsv --default its
same "union: the second table keeps its samples, in axis order" "its${TAB}s1${TAB}s3${TAB}s4
its1${TAB}NA${TAB}1.5${TAB}0
its2${TAB}NA${TAB}0${TAB}-2
its3${TAB}NA${TAB}0${TAB}0.001" "$MOXI" export "$T/union.moxi"
has "union: samples" "4 samples" "$T/union.info"
has "union: default" "3 x 3 (sample x its), float64, dense, part of 4 x 3, default" "$T/union.info"
create shared --matrix a:otu=biom.tsv --matrix b:otu=biom.tsv
has "shared: one axis" "3 x 4 (sample x otu)" "$T/shared.info"
create rows --samples-in-rows by_sample.csv
same "rows" "feature${TAB}s1${TAB}s2
f1${TAB}1${TAB}0
f,2${TAB}2${TAB}0
f3${TAB}3${TAB}4" "$MOXI" export "$T/rows.moxi"
create mixed --matrix x=by_sample.csv --matrix y=r_table.tsv --samples-in-rows=x --strict
same "mixed" "y${TAB}s1${TAB}s2
f1${TAB}1${TAB}2
f2${TAB}3${TAB}4" "$MOXI" export "$T/mixed.moxi" --matrix y
create comments comments.csv
same "comments" "feature${TAB}s1${TAB}s2
f1${TAB}1${TAB}2
f2${TAB}3${TAB}4" "$MOXI" export "$T/comments.moxi"
create hash no_header_comment.tsv
same "hash: an identifier with # is quoted" "feature${TAB}s1
\"#f1\"${TAB}1
f2${TAB}2" "$MOXI" export "$T/hash.moxi"

# ---- lineages ----------------------------------------------------------------

levels() { # NAME LEVELS: creates NAME from NAME.tsv and checks its taxonomy
    create "$1" "$1.tsv"
    has "$1" "over feature: $2" "$T/$1.info"
}
levels lineage7 "Kingdom, Phylum, Class, Order, Family, Genus, Species"
levels lineage3 "Rank1, Rank2, Rank3"
levels lineage8 "Rank1, Rank2, Rank3, Rank4, Rank5, Rank6, Rank7, Rank8"
levels lineage_silva "Rank1, Rank2"
levels lineage_gaps "Domain, Phylum, Genus, Strain"
levels lineage_mixed "Kingdom, Phylum"
same "lineage3: placeholders" "feature-id${TAB}Rank1${TAB}Rank2${TAB}Rank3
a${TAB}Bacteria${TAB}Firmicutes${TAB}unclassified Bacilli
b${TAB}Bacteria${TAB}${TAB}" "$MOXI" export "$T/lineage3.moxi" -f feature
same "lineage_gaps: the prefix decides" "feature-id${TAB}Domain${TAB}Phylum${TAB}Genus${TAB}Strain
a${TAB}Bacteria${TAB}${TAB}Foo${TAB}
b${TAB}Bacteria${TAB}Bar${TAB}Baz${TAB}X1" "$MOXI" export "$T/lineage_gaps.moxi" -f feature
create ranks lineage8.tsv --ranks Domain,Supergroup,Division,Class,Order,Family,Genus,Species
has "ranks" "over feature: Domain, Supergroup, Division, Class" "$T/ranks.info"
same "lineage3: as BIOM" "# Constructed from biom file
#OTU ID${TAB}s1${TAB}taxonomy
a${TAB}1${TAB}Bacteria; Firmicutes; unclassified Bacilli
b${TAB}2${TAB}Bacteria" "$MOXI" export "$T/lineage3.moxi" --biom

cut -f 1-4 biom.tsv | sed 1d > "$T/plain.tsv"
create qiime "$T/plain.tsv" --features qiime_taxonomy.tsv
same "qiime taxonomy" "feature-id${TAB}Domain${TAB}Phylum${TAB}Genus${TAB}Confidence
OTU_1${TAB}Bacteria${TAB}Firmicutes${TAB}Lactobacillus${TAB}0.99
OTU_2${TAB}${TAB}${TAB}${TAB}
OTU_3${TAB}${TAB}${TAB}${TAB}0.5
OTU_4${TAB}Archaea${TAB}${TAB}${TAB}1
OTU_9${TAB}Bacteria${TAB}Extra${TAB}${TAB}0.75" "$MOXI" export "$T/qiime.moxi" -f feature
has "qiime: a feature without data" "3 x 4 (sample x feature)" "$T/qiime.info"
create columns "$T/plain.tsv" --features feature=features.csv --taxonomy Phylum,Genus
has "columns" "over feature: Phylum, Genus" "$T/columns.info"
same "columns" "feature-id${TAB}Phylum${TAB}Genus${TAB}Genus_prob${TAB}seq
OTU_1${TAB}Firmicutes${TAB}${TAB}0.5${TAB}ACGT
OTU_2${TAB}Bacteroidota${TAB}Bacteroides${TAB}${TAB}TTTT
OTU_3${TAB}${TAB}${TAB}${TAB}
OTU_4${TAB}${TAB}${TAB}1${TAB}" "$MOXI" export "$T/columns.moxi" -f feature

# ---- metadata ------------------------------------------------------------------

create meta "$T/plain.tsv" --samples qiime_metadata.tsv
same "metadata" "sample-id${TAB}age${TAB}zip${TAB}ph${TAB}control${TAB}day${TAB}seen${TAB}note
s1${TAB}34${TAB}77030${TAB}6.5${TAB}true${TAB}2020-02-29${TAB}2020-02-29T12:30:00Z${TAB}padded
s2${TAB}${TAB}${TAB}7${TAB}false${TAB}1969-12-31${TAB}1969-12-31T23:59:59.500000Z${TAB}\"  kept  \"
s3${TAB}${TAB}${TAB}${TAB}${TAB}${TAB}${TAB}
s5${TAB}-3${TAB}02139${TAB}NaN${TAB}${TAB}${TAB}${TAB}" "$MOXI" export "$T/meta.moxi" --samples
for x in "age                    int8, 2 missing" "zip                    string, 2 missing" "control                bool, 2" \
    "day                    date, 2" "seen                   datetime, 2" "ph                     float64, 1"; do
    has "metadata types" "$x" "$T/meta.info"
done
"$MOXI" export "$T/meta.moxi" --samples --types -o "$T/meta.tsv"
create meta2 "$T/plain.tsv" --samples "$T/meta.tsv"
if cmp -s "$T/meta.moxi" "$T/meta2.moxi"; then good; else bad "metadata: the round trip changed the file"; fi
create map --samples qiime1_map.tsv
has "map: no matrix, 007 is text" "Plate                  string" "$T/map.info"
"$MOXI" export "$T/map.moxi" --samples --types --sep comma -o "$T/map.csv"
create map2 --samples "$T/map.csv"
if cmp -s "$T/map.moxi" "$T/map2.moxi"; then good; else bad "map: the round trip changed the file"; fi
create types --samples types.tsv
for x in "int                    int8" "big                    uint64" "whole                  float64" "float                  float64" \
    "neg_zero               float64" "bool                   bool" "date                   date" "bad_date               string" \
    "text                   string" "none                   string, 2 missing" "s1                     float64"; do
    has "types" "$x" "$T/types.info"
done
# asking for a number gives the same types, and asking for integers other ones
create types2 --samples types.tsv --type int=number --type whole=number --type s1=integer
for x in "int                    int8" "whole                  float64" "s1                     uint32"; do
    has "types asked for" "$x" "$T/types2.info"
done
if grep -F "quoted                 string" "$T/types.info" | grep -q missing; then bad "types: quoted NA"; else good; fi
create ident --samples ident.tsv
has "ident: integers beyond int64 are text" "number                 string" "$T/ident.info"
create short --samples short_rows.tsv
has "short rows" "b                      uint8, 2 missing" "$T/short.info"
create quotes --samples bad_after_quote.csv --no-quotes
same "no quotes" "sample-id${TAB}a
x${TAB}\"\"\"one\"\" two\"" "$MOXI" export "$T/quotes.moxi" --samples

# ---- trees ---------------------------------------------------------------------

create tree biom.tsv --tree tree.nwk
same "tree" "(('OTU_1':0.1,'OTU_2':0.25)0.95:0.05,('OTU_3':0.001,'OTU_4')'Clade_A')'the root':0.01;" \
    "$MOXI" export "$T/tree.moxi" --tree feature
"$MOXI" export "$T/tree.moxi" -t feature:phylogeny -o "$T/tree.nwk"
create tree2 biom.tsv --tree "$T/tree.nwk"
if cmp -s "$T/tree.moxi" "$T/tree2.moxi"; then good; else bad "tree: the round trip changed the file"; fi
has "tree: rooted" "rooted, 3 internal nodes, branch lengths, node labels, support values" "$T/tree.info"
create poly biom.tsv --tree feature=tree_poly.nwk --tree feature:second=tree_poly_rooted.nwk
has "poly" "phylogeny              over feature, unrooted, 2 internal nodes" "$T/poly.info"
has "poly, marked" "second                 over feature, rooted, 2 internal nodes" "$T/poly.info"
same "poly, marked" "[&R] ('OTU_1','OTU_2',('OTU_3','OTU_4'));" "$MOXI" export "$T/poly.moxi" -t feature:second
create subset biom.tsv --tree tree_subset.nwk
same "subset" "('OTU_2':3,('OTU_1':1,'OTU_4':2)'it''s':1);" "$MOXI" export "$T/subset.moxi" -t feature
create prune biom.tsv --tree tree_extra.nwk --prune-trees
same "prune" "((('OTU_1':1)0.9:1)0.7:1,('OTU_2':2):1);" "$MOXI" export "$T/prune.moxi" -t feature
create blanks blanks.tsv --tree tree_blanks.nwk --underscores-as-blanks
refuses 1 "--underscores-as-blanks lets" create $N blanks.tsv --tree tree_blanks.nwk
same "blanks" "('a b':1,('c d':2,'e_f':3):1);" "$MOXI" export "$T/blanks.moxi" -t feature

# ---- attributes ------------------------------------------------------------------

create attrs biom.tsv --title "T" --description "D" --identifier I --data-license CC0-1.0 --data-owner A --data-owner B \
    --data-citation C --file-author F --attr comment=x=y --attr lab:run_no=7 --attr Project=P --attr 'pH \(water\)=6.5' --attr 'cost\/run \[EUR\]\==a' \
    --attr depth=1 --attr 'lab:Run:no(uint8)=7'
for x in "title                  T" "description            D" "identifier             I" "data_license           CC0-1.0" \
    "data_owner             A; B" "data_citation          C" "file_author            F" "comment                x=y" \
    "lab:run_no             7" "Project                P" "pH (water)             6.5" "cost/run [EUR]=        a" "depth                  1" \
    "lab:Run:no             7" "file_writer            moxi-cli" "file_written           2026-01-02T03:04:05Z"; do
    has "attributes" "$x" "$T/attrs.info"
done

# ---- types of columns --------------------------------------------------------------

plain4() { printf 'id\ts\na\t1\nb\t2\nc\t3\nd\t4\n' > "$T/four.tsv"; }
plain4
create typed --samples typed.csv --type site=enum --type 'why=reason(age;enum(not_collected;not_provided))' \
    --type 'field/sample/grade=ordered(a;b)' --type 'tags=list(string)' --type 'twin=ref(sample)' --type age=float32 \
    --type n=int16 --type Taxon=string
same "typed" "sample-id${TAB}site${TAB}age${TAB}age (reason)${TAB}grade${TAB}tags${TAB}twin${TAB}when${TAB}n${TAB}Taxon
#moxi:types${TAB}enum(gut;skin)${TAB}float32${TAB}reason(age;enum(not_collected;not_provided))${TAB}ordered(a;b)${TAB}list(string)${TAB}ref(sample)${TAB}date${TAB}int16${TAB}string
a${TAB}gut${TAB}34${TAB}${TAB}b${TAB}[x;y]${TAB}b${TAB}2020-01-01${TAB}300${TAB}k__A
b${TAB}skin${TAB}${TAB}not_collected${TAB}a${TAB}[]${TAB}a${TAB}${TAB}2${TAB}k__B
c${TAB}gut${TAB}${TAB}${TAB}${TAB}[NA;\"\";\\NA]${TAB}${TAB}1999-12-31${TAB}7${TAB}" "$MOXI" export "$T/typed.moxi" --samples --types
has "typed: info" "2 missing, 1 of them with a reason" "$T/typed.info"
"$MOXI" export "$T/typed.moxi" --samples --types --sep comma -o "$T/typed.csv"
create typed2 --samples "$T/typed.csv"
if cmp -s "$T/typed.moxi" "$T/typed2.moxi"; then good; else bad "typed: the round trip changed the file"; fi
same "typed: for QIIME 2" "#q2:types${TAB}categorical${TAB}numeric${TAB}categorical${TAB}categorical${TAB}categorical${TAB}${TAB}numeric${TAB}categorical" \
    sh -c '"$1" export "$2" -s --types=q2 2> /dev/null | sed -n 2p' sh "$MOXI" "$T/typed.moxi"
create typed_row --samples typed_row.csv --type age=uint8
same "a row of types, and an option that wins" "#moxi:types${TAB}enum(oral;gut;skin)${TAB}uint8${TAB}reason(age;enum(not_collected))" \
    sh -c '"$1" export "$2" -s --types | sed -n 2p' sh "$MOXI" "$T/typed_row.moxi"
has "text is not turned into an enum" "site                   string" <("$MOXI" create -s typed.csv -o - | cat > "$T/x.moxi"; "$MOXI" info "$T/x.moxi")

# ---- matrices of every kind ---------------------------------------------------------

create big big.tsv --store float64
printf 'id\ts1\nf1\t18446744073709551615\nf2\t9007199254740993\n' > "$T/big.tsv"
create exact "$T/big.tsv"
same "integers keep all digits" "$(sed "s/^id/feature/" "$T/big.tsv")" "$MOXI" export "$T/exact.moxi"
create distance -m d:sample,sample=distance.csv --keep-nan
has "distance" "3 x 3 (sample x sample), float64, symmetric, dense" "$T/distance.info"
same "distance: NaN and missing" "sample,a,b,c
a,0,0.5,NA
b,0.5,0,NaN
c,NA,NaN,0" "$MOXI" export "$T/distance.moxi" --sep comma
create full -m d:sample,sample=distance.csv --store d=full,sparse,float32
has "full" "float32, sparse with 5 cells stored (55.6%), the others missing" "$T/full.info"
create lopsided -m d:sample,sample=lopsided.csv
has "not symmetric" "3 x 3 (sample x sample), float64, dense" "$T/lopsided.info"
create member --axis term:other -m go:gene,term=member.tsv --store bool,sparse
has "member" "3 x 2 (gene x term), bool, sparse with 3 cells stored" "$T/member.info"
has "member: no features" "term                   2 entries" "$T/member.info"
has "member: features" "gene                   3 features" "$T/member.info"
# sparse, and what is not stored is missing: zeros are stored
printf 'id\ts1\ts2\ts3\nP1\t0\tNA\t2.5\nP2\tNA\tNA\tNA\nP3\t0\t0\tNA\n' > "$T/lfq.tsv"
create lfq "$T/lfq.tsv" --store sparse,implicit-missing
has "implicit missing" "3 x 3 (sample x feature), float64, sparse with 4 cells stored (44.4%), the others missing" "$T/lfq.info"
same "implicit missing: every cell comes back" "$(sed "s/^id/feature/" "$T/lfq.tsv")" "$MOXI" export "$T/lfq.moxi"
same "implicit missing: some rows, samples in rows" "sample,P1,P2,P3
s2,NA,NA,0
s3,2.5,NA,NA" "$MOXI" export "$T/lfq.moxi" --samples-in-rows --rows 2-3 --sep comma
create lfqd -m d:sample,sample=distance.csv --store d=sparse,implicit-missing --keep-nan
has "implicit missing and symmetric" "symmetric, sparse with 5 cells stored (83.3%), the others missing" "$T/lfqd.info"
create lfqb --axis term:other -m go:gene,term=member.tsv --store bool,sparse,implicit-missing
has "implicit missing: false is stored, too" "3 x 2 (gene x term), bool, sparse with 5 cells stored (83.3%), the others missing" "$T/lfqb.info"
"$MOXI" export "$T/lfq.moxi" --all "$T/lfq.dir"
has "implicit missing in the manifest" "layout=sparse${TAB}implicit=missing" "$T/lfq.dir/manifest.tsv"
"$MOXI" export "$T/lfq.moxi" --biom -o "$T/lfq.biom.tsv"
has "implicit missing as a BIOM table" "P1${TAB}0${TAB}NA${TAB}2.5" "$T/lfq.biom.tsv"
"$MOXI" export "$T/lfq.moxi" --biom=json -o "$T/lfq.json"
has "implicit missing as BIOM in JSON, where only zeros can be left out" '"matrix_type": "dense"' "$T/lfq.json"
has "implicit missing as BIOM in JSON" "[0,null,2.5]" "$T/lfq.json"
# the program chooses the smallest: a table of mostly NA, of mostly 0, and one of neither
for v in NA 0; do
    awk -v most=$v 'BEGIN { OFS = "\t"; other = most == "NA" ? "0" : "NA"; h = "id"; for (j = 1; j <= 20; j++) h = h OFS "s" j; print h
        for (i = 1; i <= 20; i++) { r = "P" i
            for (j = 1; j <= 20; j++) r = r OFS ((i + j) % 9 == 0 ? i * j ".5" : (i * j) % 7 == 0 ? other : most)
            print r } }' > "$T/most$v.tsv"
    create "most$v" "$T/most$v.tsv"
    grep -F "sparse with" "$T/most$v.info" > "$T/most$v.how"
done
same "mostly missing" "x" sh -c "grep -q ', the others missing' '$T/mostNA.how' && echo x"
same "mostly zero" "x" sh -c "grep -q ', the others missing' '$T/most0.how' || echo x"
if [ "$(cut -d, -f2 "$T/mostNA.how")" = "$(cut -d, -f2 "$T/most0.how")" ]; then good; else bad "mostly zero or missing: not as many cells"; fi
for v in dense sparse,implicit-zero sparse,implicit-missing; do # and the cells are the same in every way
    create "way_$v" "$T/mostNA.tsv" --store "$v"
    same "one table, stored as $v" "$(sed "s/^id/feature/" "$T/mostNA.tsv")" "$MOXI" export "$T/way_$v.moxi"
done
"$MOXI" export "$T/mostNA.moxi" --biom=json -o "$T/mostNA.json"
create mostNA2 "$T/mostNA.json"
if cmp -s "$T/mostNA.moxi" "$T/mostNA2.moxi"; then good; else "$MOXI" info "$T/mostNA2.moxi"; bad "implicit missing: from BIOM in JSON"; fi
# BIOM in JSON with a zero that is listed, which is a zero, and a cell that is null
printf '%s' '{"id": null, "format": "Biological Observation Matrix 1.0.0", "format_url": "http://biom-format.org", "type": "OTU table",
"generated_by": "x", "date": "2020-01-01T00:00:00", "matrix_type": "sparse", "matrix_element_type": "float", "shape": [2, 9], "data": [[0,0,0],[0,1,null],[1,3,2.5],[1,4,0]],
"rows": [{"id": "a", "metadata": null}, {"id": "b", "metadata": null}], "columns": [{"id": "s0", "metadata": null}, {"id": "s1", "metadata": null},
{"id": "s2", "metadata": null}, {"id": "s3", "metadata": null}, {"id": "s4", "metadata": null}, {"id": "s5", "metadata": null}, {"id": "s6", "metadata": null},
{"id": "s7", "metadata": null}, {"id": "s8", "metadata": null}]}' > "$T/zeros.json"
create zeros "$T/zeros.json" --store sparse,implicit-zero
has "a listed zero is not stored" "sparse with 2 cells stored" "$T/zeros.info"
same "a listed zero is not missing" "sample,a,b
s0,0,0
s1,NA,0
s2,0,0
s3,0,2.5
s4,0,0" sh -c "'$MOXI' export '$T/zeros.moxi' --samples-in-rows --sep comma | head -6"
create chunks biom.tsv --chunk-cells 3 --compression none
has "no compression" "storage                not compressed" "$T/chunks.info"
create level biom.tsv --compression zstd:19
create axes --axis patient:sample=typed.csv -m "x:patient,sample=lopsided.csv" --axis empty:other
has "axes: another name for the samples" "patient                3 samples" "$T/axes.info"
has "axes: an axis without entries" "empty                  0 entries" "$T/axes.info"

# ---- related tables and structural keys ----------------------------------------------

create related --samples rel_samples.tsv --subjects rel_subjects.tsv --table medication=rel_medication.tsv \
    --table biopsy=rel_biopsy.tsv --table drug=rel_drug.tsv --type 'field/medication/drug=ref(drug)' --type 'of=ref(sample)' \
    --subject-key subject --time-key date --time-key biopsy=day
has "related: subjects" "subject                3 entries" "$T/related.info"
has "related: a table" "medication             3 entries" "$T/related.info"
has "related: a key of the file" "subject_key            subject" "$T/related.info"
has "related: a key of an axis" "    time_key             day" "$T/related.info"
has "related: the subject" "subject                entries of axis 'subject', 1 missing, the \`subject_key\`" "$T/related.info"
has "related: a ref to the samples" "of                     entries of axis 'sample'" "$T/related.info"
has "related: the time" "day                    uint16, the \`time_key\`" "$T/related.info"
same "related: the medications" "id${TAB}subject${TAB}drug${TAB}date${TAB}dose
#moxi:types${TAB}ref(subject)${TAB}ref(drug)${TAB}date${TAB}float64
M1${TAB}anna${TAB}D1${TAB}2024-01-01${TAB}0.5
M2${TAB}anna${TAB}D2${TAB}2024-01-20${TAB}250
M3${TAB}ben${TAB}D1${TAB}2020-01-01${TAB}1" "$MOXI" export "$T/related.moxi" -f medication --types
"$MOXI" export "$T/related.moxi" --all "$T/related"
has "related: the manifest" "name=subject${TAB}feature=no" "$T/related/manifest.tsv"
create related2 --from "$T/related" --reencode
if [ "$("$MOXI" dump "$T/related.moxi" | grep -v sha256)" = "$("$MOXI" dump "$T/related2.moxi" | grep -v sha256)" ]; then good; else bad "related: the folder changed the file"; fi
# without a table of the subjects, the samples and then the other tables name them
create whose --samples rel_samples.tsv --table medication=rel_medication.tsv --subject-key subject
same "whose: subjects from the tables" "id
anna
ben" "$MOXI" export "$T/whose.moxi" -f subject
# with features, whose options need no axis still
printf 'id,day\nv1,1\nv2,2.5\n' > tmp_in1.txt
create relfeat its.tsv --taxonomy Phylum --features features.csv --table visit=tmp_in1.txt --time-key day
has "relfeat: a time that is a number" "day                    float64, the \`time_key\`" "$T/relfeat.info"
create sites --samples rel_samples.tsv --table site=rel_drug.tsv --table person=rel_subjects.tsv \
    --type 'field/sample/subject=ref(person)' --subject-key subject --table medication=rel_medication.tsv
has "sites: the type says which subjects" "entries of axis 'person', 1 missing, the \`subject_key\`" "$T/sites.info"
has "sites: and the column of another table follows it" "subject                entries of axis 'person', the \`subject_key\`" "$T/sites.info"
if grep -q "^  subject  " "$T/sites.info"; then bad "sites: an axis of subjects was made"; else good; fi
# and when tables are added to the file
printf 'id,subject\nv1,ben\n' > tmp_in13.txt
printf 'id,height\nanna,170\n' > tmp_in14.txt
cp "$T/sites.moxi" "$T/sites2.moxi"
"$MOXI" add "$T/sites2.moxi" --table visit=tmp_in13.txt --subjects tmp_in14.txt 2> "$T/err" || bad "sites: add: $(cat "$T/err")"
"$MOXI" validate "$T/sites2.moxi" > /dev/null && "$MOXI" info "$T/sites2.moxi" > "$T/sites2.info"
if [ "$(grep -c "entries of axis 'person'" "$T/sites2.info")" = 3 ] && ! grep -q "^  subject  " "$T/sites2.info"; then good; else bad "sites: added"; fi
has "sites: --subjects is for the axis that the file refers to" "height                 uint8" "$T/sites2.info"
create stage --samples rel_samples.tsv --time-key subject --type 'subject=ordered(ben;anna)'
has "stage: a time that is an enum" "ordered enum of 2 levels, 1 missing, the \`time_key\`" "$T/stage.info"
# batches are names, also when these are numbers
printf 'id,run,plate\ns1,1,p1\ns2,1,p2\ns3,2,p1\n' > tmp_in11.txt
printf 'id,plate\np1,front\np2,back\n' > tmp_in12.txt
create runs --samples tmp_in11.txt --batch-key run
has "runs: a key" "batch_key              run" "$T/runs.info"
has "runs: numbers are text" "run                    string, the \`batch_key\`" "$T/runs.info"
create runs2 --samples tmp_in11.txt --batch-key run --type 'run=enum(2;1)' --table plate=tmp_in12.txt
has "runs: an enum" "enum of 2 levels, the \`batch_key\`" "$T/runs2.info"
create runs3 --samples tmp_in11.txt --table plate=tmp_in12.txt --type 'field/sample/plate=ref(plate)' --batch-key plate --batch-key plate=
has "runs: a table of them" "plate                  entries of axis 'plate', the \`batch_key\`" "$T/runs3.info"
refuses 1 "is not an enum, a string or a ref" create $N --samples tmp_in11.txt --batch-key run --type run=integer
refuses 1 "no table has such a column" create $N --samples tmp_in11.txt --batch-key lane
# a table whose column of that name is something else
printf 'id,subject,date\nR1,knee,1928\nR2,,x\n' > tmp_in9.txt
create parts --samples rel_samples.tsv --subjects rel_subjects.tsv --table result=tmp_in9.txt \
    --subject-key subject --time-key date --subject-key result= --time-key result=
has "parts: no key" "    subject_key          NA" "$T/parts.info"
has "parts: a column of text" "subject                string, 1 missing" "$T/parts.info"
has "parts: and one that could not be a time" "date                   string" "$T/parts.info"
has "parts: the samples have both" "missing, the \`time_key\`" "$T/parts.info"
printf 'owner,key,value\n,subject_key,subject\naxis/result,subject_key,NA\n' > "$T/parts.csv"
create parts3 --samples rel_samples.tsv --subjects rel_subjects.tsv --table result=tmp_in9.txt --attributes "$T/parts.csv"
has "parts: NA in a table of attributes" "    subject_key          NA" "$T/parts3.info"
has "parts: and what it does" "subject                string, 1 missing" "$T/parts3.info"
"$MOXI" export "$T/parts.moxi" --all "$T/parts"
create parts2 --from "$T/parts" --reencode
if [ "$("$MOXI" dump "$T/parts.moxi" | grep -v sha256)" = "$("$MOXI" dump "$T/parts2.moxi" | grep -v sha256)" ]; then good; else bad "parts: the folder changed the file"; fi
R="--samples rel_samples.tsv"
refuses 2 "needs the name of a column" create $N $R --subject-key ''
refuses 1 "not on the axis 'subject'" create $N $R --subjects rel_subjects.tsv --table result=tmp_in9.txt --subject-key subject
refuses 1 "holds times" create $N $R --table result=tmp_in9.txt --time-key date
refuses 1 "no table has such a column" create $N $R --subject-key who
refuses 1 "no table of that axis has such a column" create $N $R --subject-key sample=who
refuses 1 "holds times" create $N $R --time-key subject
refuses 1 "its type must be ref(AXIS), enum or string" create $N $R --subject-key subject --type subject=integer
# Declared a string or an enum, the subjects stay that: no axis is made of them.
create subject_text $R --subject-key subject --type subject=string
create subject_enum $R --subject-key subject --type subject=enum
if grep -q "subject" "$T/subject_text.info" && ! grep -qE "^ *axis.*subject|subjects" "$T/subject_enum.info"; then good; else bad "subjects that are no axis: $(cat "$T/subject_enum.info")"; fi
refuses 1 "'anna' is not on the axis 'subject'" create $N $R --subject-key subject --subjects rel_drug.tsv
refuses 2 "several axes of subjects" create $N $R --subject-key subject --subjects rel_subjects.tsv --table a=rel_subjects.tsv \
    --table m=rel_medication.tsv --type 'field/m/subject=ref(a)'
refuses 2 "the axis \`subject\` is that of the samples or of features" create $N $R --subject-key subject --axis subject:feature
refuses 2 "the axis \`subject\` is that of the samples or of features" create $N $R --subjects rel_subjects.tsv --axis subject
refuses 2 "--table needs NAME=FILE" create $N $R --table medication
refuses 2 "is not one of feature, other and sample" create $N $R --axis medication:subject
refuses 2 "two axes are called 'x'" create $N $R --table x=rel_drug.tsv --table x=rel_drug.tsv
refuses 2 "given twice" create $N $R --time-key date --time-key date
refuses 2 "does not go with --subjects" create $N --from data --subjects rel_subjects.tsv

# ---- adding to a file ------------------------------------------------------------------

printf 'id,ph\ns1,7\ns2,6.5\ns3,7\n' > tmp_in2.txt
create grow biom.tsv --store integer --samples rel_samples.tsv --samples tmp_in2.txt  --subject-key subject --time-key date
cp "$T/grow.moxi" "$T/one.moxi"
hash=$("$MOXI" info "$T/one.moxi" | awk '$1 == "sha256" { print $2 }')
printf 'id,weight\ns1,60\ns3,80.5\n' > tmp_in3.txt
printf '((OTU_1,OTU_2)x,OTU_3);' > tmp_in4.txt
"$MOXI" add "$T/one.moxi" -m its:its=its.tsv --table medication=rel_medication.tsv \
    --table drug=rel_drug.tsv --type 'field/medication/drug=ref(drug)' --attr matrix/its/value_type=intensity --samples tmp_in3.txt \
    -t feature:second=tmp_in4.txt --attr tree/feature/second/method=hand --file-written 2026-01-03T00:00:00Z 2> "$T/err" || bad "add: $(cat "$T/err")"
"$MOXI" validate "$T/one.moxi" > /dev/null && "$MOXI" info "$T/one.moxi" > "$T/one.info"
if [ -n "$PY" ]; then "$PY" "$REF" check --canonical "$T/one.moxi" > /dev/null 2> "$T/err" || bad "add: moxiref check: $(cat "$T/err")"; fi
has "add: from the older file" "derived_from           $hash" "$T/one.info"
has "add: a matrix" "3 x 3 (sample x its), float64, dense, part of 4 x 3" "$T/one.info"
has "add: its attribute" "value_type           intensity" "$T/one.info"
has "add: the key of the file holds" "subject                entries of axis 'subject', the \`subject_key\`" "$T/one.info"
has "add: both keys" "date                   date, the \`time_key\`" "$T/one.info"
has "add: a tree" "second" "$T/one.info"
has "add: the history" '{"added":["its","medication","drug","its","second"]}' <("$MOXI" export "$T/one.moxi" --history)
has "add: a column" "weight                 float64, 2 missing" "$T/one.info"
same "add: what was there" "$("$MOXI" export "$T/grow.moxi" -m matrix)" "$MOXI" export "$T/one.moxi" -m matrix
printf 'id,label\nD1,a\nD2,b\n' > tmp_in5.txt
"$MOXI" add "$T/one.moxi" -m again:feature=biom.tsv --store integer --hierarchy "drug:kind=label" --features drug=tmp_in5.txt \
    --table more=rel_drug.tsv 2> "$T/err" || bad "add: a second time: $(cat "$T/err")"
has "add: the taxonomy that is there stays" "are left out, because 'feature' has the column 'Kingdom' already" "$T/err"
"$MOXI" info "$T/one.moxi" > "$T/two.info"
has "add: a second time, over an axis that was there" "again                  3 x 4 (sample x feature), uint16" "$T/two.info"
if [ "$("$MOXI" export "$T/one.moxi" --history | wc -l)" -eq 3 ]; then good; else bad "add: two rows in the history"; fi
hash=$("$MOXI" info "$T/one.moxi" | awk '$1 == "sha256" { print $2 }')
O=$T/one.moxi
refuses 2 "nothing to add" add "$O"
refuses 2 "no file given" add -m x=its.tsv
refuses 2 "is for \`moxi create\`" add "$O" -m x=its.tsv -o "$T/none.moxi"
refuses 2 "one file at a time" add "$O" biom.tsv
refuses 1 "cannot open" add "$T/none.moxi" -m x=its.tsv
refuses 2 "moxi: add: two matrices are called 'its'" add "$O" -m its=its.tsv
refuses 2 "moxi: add: unknown option '--nothing' (see \`moxi help add\`)" add "$O" --nothing
refuses 2 "moxi: add: 'today' is not a time" add "$O" -m x=its.tsv --file-written today
refuses 2 "moxi: add: --type: no table has the column 'zz' (see \`moxi help add\`)" add "$O" --table t=rel_drug.tsv --type zz=text
refuses 2 "moxi: create: unknown option '--nothing' (see \`moxi help create\`)" create biom.tsv -o "$T/none.moxi" --nothing
refuses 2 "two axes are called 'drug'" add "$O" --table drug=rel_drug.tsv
refuses 1 "exists already" add "$O" --samples rel_samples.tsv
printf 'id,x\ns9,1\n' > tmp_in6.txt
refuses 1 "'s9' is not on the axis 'sample'" add "$O" --samples tmp_in6.txt
printf 'id,subject\ne1,dora\n' > tmp_in7.txt
refuses 1 "'dora' is not on the axis 'subject'" add "$O" --table e=tmp_in7.txt
printf 'id,x\ns1,1\n' > tmp_in8.txt
refuses 2 "has the attribute 'time_key' already" add "$O" --samples tmp_in8.txt --time-key x
# a new table that says so, and that the file goes on saying it
cp "$T/one.moxi" "$T/three.moxi"
"$MOXI" add "$T/three.moxi" --table result=tmp_in9.txt --subject-key result= --time-key result= 2> "$T/err" || bad "add: no key: $(cat "$T/err")"
printf 'id,p\nR1,0.5\nR2,1\n' > tmp_in10.txt
"$MOXI" add "$T/three.moxi" --features result=tmp_in10.txt 2> "$T/err" || bad "add: to a table without the keys: $(cat "$T/err")"
"$MOXI" validate "$T/three.moxi" > /dev/null && "$MOXI" info "$T/three.moxi" > "$T/three.info"
has "add: no key" "    subject_key          NA" "$T/three.info"
has "add: more columns for it" "p                      float64" "$T/three.info"
refuses 2 "there is no new matrix 'matrix'" add "$O" --table t=rel_drug.tsv --attr matrix/matrix/unit=x
refuses 2 "keeps its name" add "$O" --axis x:sample
if "$MOXI" info "$O" | grep -q "$hash"; then good; else bad "add: a failure changed the file"; fi

# a column that the file has as text becomes a ref
printf 'id\twho\tsite\tn\nS1\tanna\tgut\t1\nS2\t\tskin\t2\nS3\tben\tgut\t3\n' > tmp_in15.txt
printf 'id\theight\nben\t180\nanna\t170\ncarla\t165\n' > tmp_in16.txt
create text --samples tmp_in15.txt --type 'site=enum(oral;gut;skin)' --attr field/sample/who/lab:note=x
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
adds "link: subjects" --subjects tmp_in16.txt --subject-key who
has "link: subjects" "who                    entries of axis 'subject', 1 missing, the \`subject_key\`" "$T/linked.info"
has "link: the attributes of the field stay" "lab:note         x" "$T/linked.info"
has "link: the step" '{"added":["subject"],"linked":{"sample.who":"subject"}}' "$T/linked.tsv"
same "link: the values" "sample-id${TAB}who${TAB}site${TAB}n
S1${TAB}anna${TAB}gut${TAB}1
S2${TAB}${TAB}skin${TAB}2
S3${TAB}ben${TAB}gut${TAB}3" "$MOXI" export "$T/linked.moxi" --samples
adds "link: by --type" --axis person:other=tmp_in16.txt --type 'field/sample/who=ref(person)' --subject-key who
has "link: by --type" "who                    entries of axis 'person', 1 missing, the \`subject_key\`" "$T/linked.info"
"$MOXI" add "$T/linked.moxi" --table visit=tmp_in13.txt --subject-key visit=subject 2> "$T/err" || bad "link: a visit later: $(cat "$T/err")"
if [ "$("$MOXI" info "$T/linked.moxi" | grep -c "entries of axis 'person'")" = 2 ]; then good; else bad "link: a new table follows the key of the file"; fi
# an enum, whose level `oral` no sample has, and an axis that the file has already
printf 'id\tcm\ngut\t700\nskin\t0.2\n' > tmp_in17.txt
adds "link: before" --table place=tmp_in17.txt
"$MOXI" add "$T/linked.moxi" --type 'site=ref(place)' 2> "$T/err" || bad "link: an enum: $(cat "$T/err")"
has "link: an enum" "site                   entries of axis 'place'" <("$MOXI" info "$T/linked.moxi")
has "link: an enum: the step" '{"added":[],"linked":{"sample.site":"place"}}' <("$MOXI" export "$T/linked.moxi" --history)
# the key alone leaves text as it is, and a table of subjects later does not
adds "link: the key alone" --subject-key who
has "link: the key alone" "who                    string, 1 missing, the \`subject_key\`" "$T/linked.info"
has "link: the key alone: the step" '{"added":[],"not_linked":["sample.who"]}' "$T/linked.tsv"
if grep -q "^  subject  " "$T/linked.info"; then bad "link: the key alone made an axis"; else good; fi
"$MOXI" add "$T/linked.moxi" --table other=tmp_in17.txt 2> "$T/err" || bad "link: something else: $(cat "$T/err")"
if "$MOXI" export "$T/linked.moxi" --history | tail -1 | grep -q '{"added":\["other"\]}'; then good; else bad "link: a step that does not set the key says nothing of it"; fi
"$MOXI" add "$T/linked.moxi" --subjects tmp_in16.txt 2> "$T/err" || bad "link: subjects after the key: $(cat "$T/err")"
has "link: subjects after the key" "who                    entries of axis 'subject', 1 missing, the \`subject_key\`" <("$MOXI" info "$T/linked.moxi")
# an axis with no such key keeps its column
adds "link: no key" --subjects tmp_in16.txt --subject-key who --subject-key sample= --table visit="$(printf 'id\twho\nv1\tben\n' > tmp_in18.txt; echo tmp_in18.txt)"
has "link: no key" "who                    string, 1 missing" "$T/linked.info"
# without a table, a new column makes the axis, and the older column is part of it, first
printf 'id\twho\nv1\tdora\nv2\tanna\n' > tmp_in18.txt
adds "link: the axis is made" --table visit=tmp_in18.txt --subject-key who
if [ "$(grep -c "entries of axis 'subject'" "$T/linked.info")" = 2 ]; then good; else bad "link: the axis is made"; fi
same "link: the axis that is made" "id
anna
ben
dora" "$MOXI" export "$T/linked.moxi" -f subject
# what cannot be linked changes nothing
L=$T/text.moxi
cp "$L" "$T/same.moxi"
printf 'id\nanna\n' > tmp_in19.txt
refuses 1 "moxi: 'ben', a value of the field 'sample.who', is not on the axis 'subject'" add "$L" --subjects tmp_in19.txt --subject-key who
refuses 1 "'gut', a value of the field 'sample.site', is not on the axis 'person'" add "$L" --table person=tmp_in16.txt --type 'field/sample/site=ref(person)'
refuses 1 "the field 'sample.n' is neither text nor an enum" add "$L" --subjects tmp_in16.txt --type 'n=ref(subject)'
refuses 2 "ref(person) names an axis that does not exist" add "$L" --type 'who=ref(person)'
refuses 2 "the only type that it can still get is ref(AXIS)" add "$L" --type 'who=enum'
refuses 2 "no table has the column 'whom'" add "$L" --type 'field/sample/whom=ref(sample)'
refuses 2 "no table has the column 'who'" add "$L" --type 'field/feature/who=ref(sample)'
if cmp -s "$L" "$T/same.moxi"; then good; else bad "link: a failure changed the file"; fi
adds "link: twice" --subjects tmp_in16.txt --type 'who=ref(subject)'
refuses 2 "the column 'who' of 'sample' refers to the axis 'subject' already" add "$T/linked.moxi" --type 'who=ref(subject)'
create level --samples tmp_in15.txt --table site=tmp_in17.txt --hierarchy sample:place=site
refuses 1 "a level must be a string or enum field" add "$T/level.moxi" --type 'field/sample/site=ref(site)'

# the default matrix: of the file, of the same step, and another one in its place
cp "$T/grow.moxi" "$T/default.moxi"
"$MOXI" add "$T/default.moxi" --default matrix 2> "$T/err" || bad "default: $(cat "$T/err")"
has "default: alone" "default${TAB}string${TAB}matrix" <("$MOXI" export "$T/default.moxi" --attributes) # (`info` marks it among several)
has "default: the step" '{"added":[],"default":"matrix"}' <("$MOXI" export "$T/default.moxi" --history)
"$MOXI" add "$T/default.moxi" -m its:its=its.tsv --default its 2> "$T/err" || bad "default: another one: $(cat "$T/err")"
"$MOXI" validate "$T/default.moxi" > /dev/null 2> "$T/err" || bad "default: another one: $(cat "$T/err")"
if [ -n "$PY" ]; then "$PY" "$REF" check --canonical "$T/default.moxi" > /dev/null 2> "$T/err" || bad "default: moxiref check: $(cat "$T/err")"; fi
"$MOXI" info "$T/default.moxi" > "$T/default.info"
has "default: a new one" "its                    3 x 3 (sample x its), float64, dense, part of 4 x 3, default" "$T/default.info"
if [ "$(grep -c ", default$" "$T/default.info")" = 1 ] && grep -q "^  subject_key  " "$T/default.info"; then good; else bad "default: the older one has gone, and the keys stay"; fi
"$MOXI" add "$T/default.moxi" --table drug=rel_drug.tsv 2> "$T/err" || bad "default: a step that does not set it: $(cat "$T/err")"
has "default: it stays" "part of 4 x 3, default" <("$MOXI" info "$T/default.moxi")
hash=$("$MOXI" info "$T/default.moxi" | awk '$1 == "sha256" { print $2 }')
refuses 2 "moxi: add: --default: there is no matrix 'x'" add "$T/default.moxi" --default x
refuses 2 "--default: there is no matrix 'x'" add "$T/default.moxi" -m y=its.tsv --default x
if "$MOXI" info "$T/default.moxi" | grep -q "$hash"; then good; else bad "default: a failure changed the file"; fi

# what the command line says about the step
cp "$T/grow.moxi" "$T/four.moxi"
"$MOXI" add "$T/four.moxi" -m its:its=its.tsv --file-written 2026-01-03T00:00:00Z 2> "$T/err" || bad "add: a step without details: $(cat "$T/err")"
same "add: no details, and of their columns only the inputs" "step${TAB}time${TAB}tool${TAB}version${TAB}action${TAB}parameters${TAB}inputs" sh -c '"$1" export "$2" --history | sed -n 1p' sh "$MOXI" "$T/four.moxi"
hash=$("$MOXI" info "$T/four.moxi" | awk '$1 == "sha256" { print $2 }')
first=$("$MOXI" info "$T/grow.moxi" | awk '$1 == "sha256" { print $2 }')
cp "$T/four.moxi" "$T/before.moxi"
"$MOXI" add "$T/four.moxi" --table drug=rel_drug.tsv --step-citation 10.1/x --step-citation "A. Person; 2025" --step-input "$T/four.moxi" \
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
third=$("$MOXI" info "$T/four.moxi" | awk '$1 == "sha256" { print $2 }')
"$MOXI" add "$T/four.moxi" --table more=rel_drug.tsv --step-duration=0 2> "$T/err" || bad "add: a duration of 0: $(cat "$T/err")"
if [ -n "$PY" ]; then "$PY" "$REF" check --canonical "$T/four.moxi" > /dev/null 2> "$T/err" || bad "add: details of a step: moxiref check: $(cat "$T/err")"; fi
same "add: details of a step" "inputs${TAB}citations${TAB}environment${TAB}duration
[$first]${TAB}${TAB}${TAB}
[$hash;$first]${TAB}[10.1/x;A. Person\\; 2025]${TAB}{\"os\":\"linux\"}${TAB}0.5
[$third]${TAB}${TAB}${TAB}0" sh -c '"$1" export "$2" --history | cut -f 7-' sh "$MOXI" "$T/four.moxi"
O=$T/four.moxi
refuses 2 "--step-duration needs a number of seconds, not 'fast'" add "$O" -m x=its.tsv --step-duration fast
refuses 2 "--step-duration needs a number of seconds, not '-1'" add "$O" -m x=its.tsv --step-duration -1
refuses 2 "--step-duration is given twice" add "$O" -m x=its.tsv --step-duration 1 --step-duration 2
refuses 2 "--step-environment is given twice" add "$O" -m x=its.tsv --step-environment a --step-environment b
refuses 1 "cannot open" add "$O" -m x=its.tsv --step-input "$T/none.moxi"
refuses 1 "biom.tsv" add "$O" -m x=its.tsv --step-input biom.tsv
refuses 2 "nothing to add" add "$O" --step-duration 1
refuses 2 "--step-citation is for \`moxi add\`" create $N biom.tsv --step-citation x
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
    hash=$("$MOXI" info "$T/odd.moxi" | awk '$1 == "sha256" { print $2 }')
    "$MOXI" add "$T/odd.moxi" -m its:its=its.tsv --step-input "$T/grow.moxi" 2> "$T/err" || bad "add: to a file with odd hashes: $(cat "$T/err")"
    has "add: odd hashes stay" "[y.moxi]" <("$MOXI" export "$T/odd.moxi" --history)
    has "add: and the new one is there, after that of the file" "[$hash;$first]" <("$MOXI" export "$T/odd.moxi" --history)
    "$MOXI" export "$T/odd.moxi" --all "$T/odd" 2> "$T/err" || bad "odd hashes: export: $(cat "$T/err")"
    refuses 1 "\`inputs\` lists the SHA-256 of files" create --from "$T/odd" $N # but who writes them anew is told
    refuses 1 "\`inputs\` lists the SHA-256 of files" create --from "$T/odd" --reencode $N
    rm -r "$T/odd.moxi" "$T/odd"
fi

# ---- metadata of a matrix, history, hierarchies --------------------------------------

printf 'id,depth\ns3,9\ns1,7\n' > "$T/rows.csv"
printf 'id,drift\nOTU_2,0.5\n' > "$T/cols.csv"
create sides biom.tsv --matrix-rows "$T/rows.csv" --matrix-cols matrix="$T/cols.csv" --history history.csv \
    --type col-field/matrix/drift=float32 --attr row-field/matrix/depth/unit=reads --attr history-field/tool/lab:x=y
same "rows of a matrix" "sample-id${TAB}depth
s1${TAB}7
s2${TAB}
s3${TAB}9" "$MOXI" export "$T/sides.moxi" --matrix-rows matrix
same "columns of a matrix" "#moxi:types${TAB}float32" sh -c '"$1" export "$2" --matrix-cols matrix --types | sed -n 2p' sh "$MOXI" "$T/sides.moxi"
same "history" "step,time,tool,action
1,2020-01-01T00:00:00Z,dada2,denoise
2,,moxi,create" "$MOXI" export "$T/sides.moxi" --history --sep comma
has "history: info" "history (2 steps)" "$T/sides.info"
# the registered columns have their types without being told, also where the text looks like something else
HASH=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
printf 'step\tversion\tcitations\tinputs\tenvironment\tduration\tcost\n1\t1.2\t10.1/x;A. Person (2025) T\\; U\t%s\t{"R":"4.5"}\t0.5\t3\n2\t2\t\t[]\t7\t60\t\n' "$HASH" > "$T/steps.tsv"
create steps biom.tsv --history "$T/steps.tsv"
same "history: types" "step${TAB}version${TAB}citations${TAB}inputs${TAB}environment${TAB}duration${TAB}cost
#moxi:types${TAB}string${TAB}list(string)${TAB}list(string)${TAB}string${TAB}float64${TAB}uint8
1${TAB}1.2${TAB}[10.1/x;A. Person \\(2025\\) T\\; U]${TAB}[$HASH]${TAB}{\"R\":\"4.5\"}${TAB}0.5${TAB}3
2${TAB}2${TAB}${TAB}[]${TAB}7${TAB}60${TAB}" "$MOXI" export "$T/steps.moxi" --history --types
"$MOXI" export "$T/steps.moxi" --all "$T/steps"
create again --from "$T/steps"
same "history: from a folder" "$("$MOXI" export "$T/steps.moxi" --history --types)" "$MOXI" export "$T/again.moxi" --history --types
refuses 1 "the column 'version' of the history must have the type string" create $N biom.tsv --history "$T/steps.tsv" --type history-field/version=number
refuses 1 "the column 'citations' of the history must have the type list(string)" create $N biom.tsv --history "$T/steps.tsv" --type 'history-field/citations=string'
refuses 1 "the column 'citations' of the history must have the type list(string)" create $N biom.tsv --history "$T/steps.tsv" --type 'history-field/citations=list(enum)'
refuses 1 "the column 'duration' of the history must have the type number" create $N biom.tsv --history "$T/steps.tsv" --type history-field/duration=datetime
refuses 1 "'fast' is not a number" create $N biom.tsv --history "$(sed 's/0\.5/fast/' "$T/steps.tsv" > "$T/h.tsv"; echo "$T/h.tsv")"
refuses 1 "h.tsv:3: \`inputs\` lists the SHA-256 of files" create $N biom.tsv --history "$(sed 's/\[\]/x.moxi/' "$T/steps.tsv" > "$T/h.tsv"; echo "$T/h.tsv")"
create hierarchy "$T/plain.tsv" -f features.csv -s typed.csv --taxonomy Phylum --hierarchy "feature:tax=Phylum,Genus(Genus_prob)" \
    --hierarchy sample:place=site --attr hierarchy/feature/tax/source=SILVA --attr hierarchy/feature/taxonomy/version=1
has "hierarchy" "tax                    over feature: Phylum, Genus (Genus_prob)" "$T/hierarchy.info"
has "hierarchy of samples" "place                  over sample: site" "$T/hierarchy.info"

# ---- labels of internal nodes ---------------------------------------------------------

# inner LABEL TREE EXPECTED [ARGS]: the internal nodes as label|support, and the
# tree must come back the same from Newick text.
inner() {
    local label=$1 want=$3 name=inner
    printf '%s\n' "$2" > "$T/in.nwk"
    shift 3
    rm -f "$T/again.moxi"
    create $name "$T/four.tsv" -t "$T/in.nwk" "$@"
    same "inner: $label" "$want" sh -c \
        '"$1" export "$2" -t feature --nodes --sep "|" | awk -F "|" "BEGIN { l = s = 0 } NR == 1 { for (i = 1; i <= NF; i++) { if (\$i == \"label\") l = i; if (\$i == \"support\") s = i } next } NR > 2 && \$3 == \"\" { printf \"%s%s;%s\", sep, l ? \$l : \"\", s ? \$s : \"\"; sep = \" \" } END { print \"\" }"' \
        sh "$MOXI" "$T/$name.moxi"
    "$MOXI" export "$T/$name.moxi" -t feature -o "$T/out.nwk"
    create again "$T/four.tsv" -t "$T/out.nwk"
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
inner "IQ-TREE" "((a:0.1,b:0.2)85.2/97:0.05,(c:0.1,d:0.3)100/0.98/99:0.02,(e/f));" "85.2/97;97 100/0.98/99;99 ;" --prune-trees
inner "RAxML" "((a:0.1[1],b:0.2):0.05[95],(c:0.1,d:0.3):0.02[100]):0[7];" ";95 ;100 ;"
inner "NHX" "((a:0.1[&&NHX:S=x:B=3],b:0.2):0.05[&&NHX:S=human:D=N:B=100],(c,d)n[&&NHX:B=7]);" ";100 n;7 ;"
inner "FigTree and MrBayes" "((a[&bootstrap=2]:1,b:2)[&height_range={1,2},bootstrap=75.0,!color=#fff]:0.5,(c,d):1[&prob=1.0e+00,prob_stddev=0])[&posterior=\"0.98\"];" \
    ";75 ;1 ;"
inner "BEAST, [&support]" "((a,b)[&rate=1,support=-5]:0.5,(c,d)x[&posterior=0.5,support=99]);" ";-5 x;99 ;"
inner "Rich Newick" "((a:1:2:3,b::5):0.5:95,(c,d)n:1::0.7,(e::1:2));" ";95 n; ;" --prune-trees
inner "a label that says the same" "((a,b)95:1[&bootstrap=95],(c,d)96:1[95]);" ";95 96;95 ;"
inner "other comments" "[tree] ((a[x],b)[no support]95[9]:1[label],(c,d)[95]:1);" ";95 ; ;"
printf '((a,b)57387:1,(c,d)95:1);\n' > "$T/mixed.nwk"
"$MOXI" create "$T/four.tsv" -t "$T/mixed.nwk" -o "$T/x.moxi" 2> "$T/err"
has "a mix of numbers gives a note" "taken for names, since 57387 is not from 0 to 100" "$T/err"
printf '((a,b)57387:1,(c,d)2375:1);\n' > "$T/ids.nwk"
"$MOXI" create "$T/four.tsv" -t "$T/ids.nwk" -o "$T/x.moxi" 2> "$T/err"
if [ -s "$T/err" ]; then bad "identifiers alone need no note"; else good; fi
create rooted "$T/four.tsv" -t "$T/ids.nwk" -t feature:two="$T/ids.nwk" --unrooted=feature:two
has "rooted by its shape" "phylogeny              over feature, rooted" "$T/rooted.info"
has "unrooted by option" "two                    over feature, unrooted" "$T/rooted.info"
create rooted2 "$T/four.tsv" -t "$T/ids.nwk" --unrooted --rooted=feature
has "the last option wins" "phylogeny              over feature, rooted" "$T/rooted2.info"
printf 'node,parent,length\na,y,1\nb,y,2\ny,z,\nc,z,3\nz,,\n' > "$T/nodes.csv"
create nodes "$T/four.tsv" -t "$T/nodes.csv"
same "a table of nodes" "(c:3,(a:1,b:2));" "$MOXI" export "$T/nodes.moxi" -t feature

# ---- attributes of everything -----------------------------------------------------------

create owners biom.tsv --samples typed.csv --tree tree.nwk --attr matrix/matrix/value_type=count --attr matrix/matrix/run_date=2020-01-01 \
    --attr matrix/matrix/depth=1000 --attr axis/feature/feature_type=otu --attr field/sample/age/unit=years \
    --attr tree/feature/phylogeny/method=fasttree --attr hierarchy/feature/taxonomy/source=SILVA --attr 'lab:n(uint16)=7' \
    --attr 'lab:days[](date)=2020-01-01' --attr 'lab:days[](date)=2020-01-02' --attr 'lab:tags(list(string))=a;b' --attr lab:url=http://x/y=z \
    --default matrix
same "attributes" "owner${TAB}key${TAB}type${TAB}value
${TAB}default${TAB}string${TAB}matrix
${TAB}lab:days${TAB}date[]${TAB}[2020-01-01;2020-01-02]
${TAB}lab:n${TAB}uint16${TAB}7
${TAB}lab:tags${TAB}list(string)${TAB}[a;b]
${TAB}lab:url${TAB}string${TAB}http://x/y=z
axis/feature${TAB}feature_type${TAB}string${TAB}otu
field/sample/age${TAB}unit${TAB}string${TAB}years
matrix/matrix${TAB}depth${TAB}uint16${TAB}1000
matrix/matrix${TAB}run_date${TAB}date${TAB}2020-01-01
matrix/matrix${TAB}value_type${TAB}string${TAB}count
tree/feature/phylogeny${TAB}method${TAB}string${TAB}fasttree
hierarchy/feature/taxonomy${TAB}source${TAB}string${TAB}SILVA" "$MOXI" export "$T/owners.moxi" --attributes
create attr_table biom.tsv -s typed.csv --attributes attributes.csv --title U --derived-from "$T/owners.moxi"
for x in "title                  U" "data_owner             A; B" "run_date             2020-01-01" "lab:limits       0; 120" \
    "derived_from           $("$MOXI" info "$T/owners.moxi" | sed -n 's/^  sha256 *//p')"; do
    has "a table of attributes" "$x" "$T/attr_table.info"
done

# ---- a whole dataset as text --------------------------------------------------------------

# The folder holds one of everything. It must come back as it is, but for the
# hash of the file.
hashless() { sed 's/sha256=[0-9a-f]*/sha256=/' "$1"; }
if "$MOXI" create --from everything --reencode -o "$T/all.moxi" 2> "$T/err" && "$MOXI" validate "$T/all.moxi" > /dev/null &&
    "$MOXI" export "$T/all.moxi" --all "$T/all" 2>> "$T/err"; then
    hashless everything/manifest.tsv > "$T/want"
    hashless "$T/all/manifest.tsv" > "$T/got"
    cp "$T/all/manifest.tsv" "$T/manifest.tsv"
    cp everything/manifest.tsv "$T/all/manifest.tsv"
    if cmp -s "$T/want" "$T/got" && diff -r everything "$T/all" > "$T/diff"; then good; else bad "everything: $(head -5 "$T/diff")"; fi
    cp "$T/manifest.tsv" "$T/all/manifest.tsv"
else
    bad "everything: $(cat "$T/err")"
fi
# written by hand: an axis that does not say it has features has none
cp -r everything "$T/byhand" && sed "s/${TAB}feature=no//" everything/manifest.tsv > "$T/byhand/manifest.tsv"
"$MOXI" create --from "$T/byhand" --reencode -o "$T/byhand.moxi" 2> "$T/err" || bad "by hand: $(cat "$T/err")"
if cmp -s "$T/byhand.moxi" "$T/all.moxi"; then good; else bad "by hand: feature=no left out"; fi
# Without --reencode it is a new file, made from the old one.
"$MOXI" create --from "$T/all" -o "$T/new.moxi" --file-written 2026-01-02T03:04:05Z --title New
"$MOXI" info "$T/new.moxi" > "$T/new.info"
has "derived from" "derived_from           $("$MOXI" info "$T/all.moxi" | sed -n 's/^  sha256 *//p')" "$T/new.info"
has "a new writer" "file_writer            moxi-cli" "$T/new.info"
has "an option wins over the folder" "title                  New" "$T/new.info"
if grep -q file_author "$T/new.info"; then bad "file_author was carried over"; else good; fi

# Every file made so far, and the studies: the dump is the same but for the hash.
roundtrip() {
    local f=$1 n=$2
    rm -rf "$T/folder"
    if "$MOXI" export "$f" --all "$T/folder" 2> "$T/err" && "$MOXI" create --from "$T/folder" --reencode -o "$T/back.moxi" 2>> "$T/err"; then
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

refuses 1 "bad_number.tsv:3: 'abc' is not a number (column 's2')" create $N bad_number.tsv
refuses 1 "bad_hex.tsv:2: '0x10' is not a number" create $N bad_hex.tsv
refuses 1 "bad_range.tsv:2: 1e999 is too large" create $N bad_range.tsv
refuses 1 "bad_big.tsv:2: 123456789012345678901234 is too large an integer" create $N bad_big.tsv
refuses 1 "bad_short.tsv:2: the row has 2 cells, but the header has 3" create $N bad_short.tsv
refuses 1 "bad_long.tsv:3: the row has 4 cells, but the header has 3" create $N bad_long.tsv
refuses 1 "bad_dup_row.tsv:4: the identifier 'f1' occurs twice" create $N bad_dup_row.tsv
refuses 1 "bad_dup_col.tsv:1: two columns are called 's1'" create $N bad_dup_col.tsv
refuses 1 "bad_no_name.tsv:1: column 3 has no name" create $N bad_no_name.tsv
refuses 1 "bad_no_id.tsv:3: an identifier is empty" create $N bad_no_id.tsv
refuses 1 "the header has one cell" create $N bad_no_samples.tsv
head -2 biom.tsv > "$T/header.tsv"
refuses 1 "the table has no numbers" create $N "$T/header.tsv"
refuses 1 "bad_open_quote.csv:2: a quoted cell is never closed" create $N -s bad_open_quote.csv
refuses 1 "bad_after_quote.csv:2: text follows a quoted cell" create $N -s bad_after_quote.csv
refuses 1 "bad_lineage_list.tsv:2: the lineage is a Python list" create $N bad_lineage_list.tsv
refuses 1 "bad_lineage_conflict.tsv:2: 'OTU_1' has another lineage" create $N biom.tsv -f bad_lineage_conflict.tsv
refuses 1 "bad_type.tsv:3: 'x' is not a number" create $N -s bad_type.tsv
refuses 1 "bad_type_name.tsv:2: 'float' is not a column type of QIIME 2" create $N -s bad_type_name.tsv
refuses 1 "bad_empty.tsv: the file has no header line" create $N bad_empty.tsv
if [ "$(uname -s)" = Linux ] && command -v flock > /dev/null; then # another writer
    exec 9> "$T/none.moxi.lock"
    flock 9
    refuses 1 "another writer is at" create $N --no-wait biom.tsv
    exec 9>&-
fi
refuses 1 "biom1.json: the BIOM table has no list of" create $N biom1.json
printf '\211HDF\r\n\032\n rest' > "$T/x.biom"
refuses 1 'convert it with `biom convert --to-json`' create $N "$T/x.biom"
printf '\037\213\010' > "$T/x.gz"
refuses 1 "compressed with gzip" create $N "$T/x.gz"
printf '\377\376i\0d\0' > "$T/utf16.txt"
refuses 1 "UTF-16" create $N -s "$T/utf16.txt"
refuses 1 "this is a moxi file" create $N "$T/biom.moxi"
printf 'id\ta\nx\tcaf\351\n' > "$T/latin1.tsv"
refuses 1 "latin1.tsv:2: the text is not valid UTF-8" create $N -s "$T/latin1.tsv"
printf 'id\ta\nx\ta\0b\n' > "$T/zero.tsv"
refuses 1 "zero.tsv:2: a cell holds a zero byte" create $N -s "$T/zero.tsv"
refuses 1 "nothing.tsv: cannot open" create $N nothing.tsv
refuses 1 "the column 'Phylum' exists already" create $N biom.tsv -f features.csv
refuses 1 "has no column 'Family'" create $N "$T/plain.tsv" -f features.csv --taxonomy Phylum,Family
refuses 1 "no file has lineages" create $N "$T/plain.tsv" --ranks A,B
refuses 1 "there are names for 2 levels" create $N biom.tsv --ranks A,B
refuses 1 "lacks 1 of the 4 identifiers of the axis 'sample', the first is 's4'" create $N -m a=biom.tsv -m b=its.tsv --strict
refuses 1 "lacks 1 of the 4 identifiers of the axis 'feature', the first is 'OTU_3'" create $N biom.tsv -t tree_subset.nwk --strict

refuses 1 "bad_open.nwk:1: a '(' is never closed" create $N biom.tsv -t bad_open.nwk
refuses 1 "a ')' has no matching '(' (at character 14)" create $N biom.tsv -t bad_close.nwk
refuses 1 "bad_length.nwk:2: 'abc' is not a branch length (at character 7)" create $N biom.tsv -t bad_length.nwk
refuses 1 "a branch length is missing" create $N biom.tsv -t bad_no_length.nwk
refuses 1 "a quoted label is never closed" create $N biom.tsv -t bad_quote.nwk
refuses 1 "comment is never closed" create $N biom.tsv -t bad_comment.nwk
refuses 1 "is missing before '('" create $N biom.tsv -t bad_no_comma.nwk
refuses 1 "a tip has no name" create $N biom.tsv -t bad_tip.nwk
refuses 1 "the file must hold one tree" create $N biom.tsv -t bad_two_trees.nwk
refuses 1 "the tip 'OTU_1' occurs twice" create $N biom.tsv -t bad_twice.nwk
refuses 1 "more than a length, a bootstrap value and a probability" create $N biom.tsv -t bad_two_lengths.nwk
refuses 1 "no tip of the tree is on the axis 'feature'" create $N biom.tsv -t bad_none.nwk
refuses 1 "NEXUS" create $N biom.tsv -t bad_nexus.nwk
refuses 1 "must begin with '('" create $N biom.tsv -t bad_no_parens.nwk
refuses 1 "the file holds no tree" create $N biom.tsv -t bad_empty.nwk
refuses 1 "4 of the 6 tips are not on the axis 'feature', the first is 'x1'" create $N biom.tsv -t tree_extra.nwk

refuses 2 "no output file" create biom.tsv
refuses 2 "no input" create $N
refuses 2 "unknown option '--foo'" create $N --foo
refuses 2 "option --title needs a value" create $N biom.tsv --title
refuses 2 "option --strict takes no value" create $N --strict=yes biom.tsv
refuses 2 "--matrix needs NAME=FILE" create $N --matrix biom.tsv
refuses 2 "two matrices are called 'a'" create $N -m a=biom.tsv -m a=its.tsv
refuses 2 "either a plain TABLE or --matrix" create $N -m a=biom.tsv its.tsv
refuses 2 "several feature axes" create $N -m a=biom.tsv -m b=its.tsv -t tree.nwk
refuses 2 "there is no axis 'c'" create $N -m a=biom.tsv -m b=its.tsv -t c=tree.nwk
refuses 2 "two trees over 'feature' are called 'phylogeny'" create $N biom.tsv -t tree.nwk -t tree_poly.nwk
refuses 2 "there is no matrix 'c'" create $N biom.tsv --default c
refuses 2 "must be one string" create $N biom.tsv --attr 'title(uint8)=1'
refuses 2 "the attribute 'title' of the file must be one string" create $N biom.tsv --attr 'title[]=a'
refuses 2 "the attribute 'data_owner' of the file must be a sequence of strings" create $N biom.tsv --attr 'data_owner[](integer)=1'
refuses 2 "the attribute 'feature_type' of an axis must be one string" create $N biom.tsv --attr 'axis/feature/feature_type(bool)=true'
refuses 2 "the attribute 'unit' of a field must be one string" create $N -s typed.csv --attr 'field/sample/age/unit(enum)=years'
refuses 2 "the attribute 'run_date' of a matrix must be one date or datetime" create $N biom.tsv --attr 'matrix/matrix/run_date(string)=today'
refuses 1 "wrong.tsv:2: the attribute 'title' of the file must be one string" create $N biom.tsv \
    --attributes "$(printf 'key\ttype\tvalue\ntitle\tinteger\t5\n' > "$T/wrong.tsv"; echo "$T/wrong.tsv")"
refuses 2 "has no key" create $N biom.tsv --attr =1
refuses 2 "has a control character" create $N biom.tsv --attr "a${TAB}b=1"
refuses 2 "KEY=VALUE is needed" create $N biom.tsv --attr 'a\=1'
refuses 2 "is given twice" create $N biom.tsv --title a --title b
refuses 2 "use --file-written" create $N biom.tsv --attr file_written=1
refuses 2 "is not a time" create $N biom.tsv --file-written yesterday
refuses 2 "is not a separator" create $N biom.tsv --sep ab
refuses 2 "there is no command 'foo'" foo
refuses 2 "there is no command 'foo'" help foo

# types, stores, attributes and other options
refuses 1 "typed.csv:2: 'gut' is not one of the 1 levels" create $N -s typed.csv --type 'site=enum(oral)'
refuses 1 "typed.csv:2: 300 does not fit the type uint8" create $N -s typed.csv --type n=uint8
refuses 1 "'gut' is not an integer" create $N -s typed.csv --type site=int8
refuses 1 "'gut' is neither true nor false" create $N -s typed.csv --type site=bool
refuses 1 "'gut' is not a date" create $N -s typed.csv --type site=date
refuses 1 "'gut' is not on the axis 'sample'" create $N -s typed.csv --type 'site=ref(sample)'
refuses 1 "names an axis that does not exist" create $N -s typed.csv --type 'site=ref(x)'
refuses 1 "'[a' is never closed" create $N -s "$(printf 'id,l\nx,[a\n' > "$T/l.csv"; echo "$T/l.csv")" --type 'l=list(string)'
refuses 1 "text follows the list" create $N -s "$(printf 'id,l\nx,[a]b\n' > "$T/l.csv"; echo "$T/l.csv")" --type 'l=list(string)'
refuses 1 "gives reasons for the column 'x', which does not exist" create $N -s typed.csv --type 'why=reason(x)'
refuses 1 "there is a reason for a missing value, 'gut', but the value is '34'" create $N -s typed.csv --type 'site=reason(age)'
refuses 2 "'foo' is not a type" create $N -s typed.csv --type site=foo
refuses 2 "needs its levels" create $N -s typed.csv --type site=ordered
refuses 2 "the level 'a' is given twice" create $N -s typed.csv --type 'site=enum(a;a)'
refuses 2 "never closed" create $N -s typed.csv --type 'site=list(string'
refuses 2 "no table has the column 'nope'" create $N -s typed.csv --type nope=string
refuses 2 "COLUMN=TYPE is needed" create $N -s typed.csv --type site
refuses 1 "'TRUE' is not a number (column 'T1'); for a matrix of true and false use --store m=bool" create $N -m m:gene,term=member.tsv
refuses 2 "a list cannot hold lists" create $N -s typed.csv --type 'tags=list(list(string))'
refuses 1 "1.5 (row 's3', column 'its1') is not an integer" create $N its.tsv --store integer
refuses 1 "lopsided.csv: the matrix is not symmetric" create $N -m d:sample,sample=lopsided.csv --store symmetric
refuses 1 "needs the same identifiers" create $N biom.tsv --store symmetric
refuses 1 "does not fit the type uint8" create $N biom.tsv --store uint8
refuses 1 "cannot be kept exactly" create $N big.tsv
refuses 2 "'odd' is not one of dense" create $N biom.tsv --store odd
refuses 2 "there is no matrix 'x'" create $N biom.tsv --store x=dense
refuses 2 "a dense matrix stores every cell" create $N biom.tsv --store dense,implicit-missing
refuses 2 "is not a compression" create $N biom.tsv --compression gzip
refuses 2 "is not a compression" create $N biom.tsv --compression zstd:99
refuses 2 "needs a number of cells" create $N biom.tsv --chunk-cells 0
refuses 2 "is not one of feature, other and sample" create $N biom.tsv --axis x:y
refuses 2 "two axes are called" create $N biom.tsv --axis x --axis x
refuses 2 "needs auto, name or support" create $N biom.tsv --node-labels x
refuses 2 "there is no tree" create $N biom.tsv --rooted
refuses 2 "there is no tree 'x'" create $N biom.tsv -t tree.nwk --rooted=x
refuses 1 "is not a row of the matrix 'matrix'" create $N -m matrix=biom.tsv -m its.tsv=its.tsv \
    --matrix-rows matrix="$(printf 'id,x\ns1,1\ns4,1\n' > "$T/s4.csv"; echo "$T/s4.csv")"
refuses 1 "'zz' is not on the axis 'sample'" create $N biom.tsv --matrix-rows "$(printf 'id,x\nzz,1\n' > "$T/zz.csv"; echo "$T/zz.csv")"
refuses 1 "must number the steps" create $N biom.tsv --history "$(printf 'tool,version\nx,1\n' > "$T/h.csv"; echo "$T/h.csv")"
refuses 1 "names the column 'x', which the metadata of 'feature' lacks" create $N biom.tsv --hierarchy h=x
refuses 2 "two hierarchies over 'sample' are called 'h'" create $N -s typed.csv -m x=biom.tsv --hierarchy sample:h=site --hierarchy sample:h=site
refuses 1 "cannot be an empty text" create $N -s "$(printf 'id,l\nx,""\ny,b\n' > "$T/l.csv"; echo "$T/l.csv")" -m x=biom.tsv --hierarchy sample:h=l
refuses 2 "there is no field 'x'" create $N biom.tsv --attr field/sample/x/unit=1
refuses 2 "there is no axis 'x'" create $N biom.tsv --attr axis/x/lab:a=1
refuses 2 "is not an owner" create $N biom.tsv --attr foo/x/lab:a=1
refuses 2 "must be one number" create $N biom.tsv --attr 'matrix/matrix/depth(string)=1'
refuses 2 "'x' is not a number" create $N biom.tsv --attr matrix/matrix/depth=x
refuses 2 "the hash of a file is computed" create $N biom.tsv --attr sha256=x
refuses 2 "lists the SHA-256 of files" create $N biom.tsv --attr derived_from=x
refuses 2 "the identifier is empty" create $N biom.tsv --identifier ""
refuses 1 "has the columns owner, key, type and value" create $N biom.tsv --attributes biom.tsv
refuses 1 "is not a branch length; a label such as 95:name must stand in single quotes" create $N "$T/four.tsv" \
    -t "$(echo '((a,b)0.98:g__X:0.3,(c,d));' > "$T/bad.nwk"; echo "$T/bad.nwk")"
refuses 1 "the parent 'q' is not in the table" create $N "$T/four.tsv" -t "$(printf 'node,parent\na,q\n' > "$T/bad.csv"; echo "$T/bad.csv")"
refuses 1 "has no column 'colour'" create $N "$T/four.tsv" -t "$(printf 'node,colour\na,q\n' > "$T/bad.csv"; echo "$T/bad.csv")"
refuses 1 "children come first" create $N "$T/four.tsv" \
    -t "$(printf 'node,parent,tip\nr,x,\nx,r,\ny,,\na,x,a\nb,r,b\nc,y,c\n' > "$T/bad.csv"; echo "$T/bad.csv")"

# folders
refuses 2 "does not go with --samples" create $N --from everything -s typed.csv
refuses 2 "--reencode goes with --from" create $N biom.tsv --reencode
refuses 1 "manifest.tsv: cannot open" create $N --from ..
refuses 1 "the folder is not empty" export "$T/biom.moxi" --all "$T/folder"
refuses 1 "a file has this name" export "$T/biom.moxi" --all "$T/biom.moxi"
refuses 2 "takes neither --output nor --sep" export "$T/biom.moxi" --all "$T/f" -o x
# spoil TEXT SED-SCRIPT [FILE]: a change to the folder that must be refused.
spoil() {
    rm -rf "$T/spoilt"
    cp -r everything "$T/spoilt"
    sed "$2" "everything/${3:-manifest.tsv}" > "$T/spoilt/${3:-manifest.tsv}"
    refuses 1 "$1" create $N --from "$T/spoilt"
}
spoil "this is not a manifest" 1d
spoil "version=2 of the text form is not known" 's/version=1/version=2/'
spoil "manifest.tsv:3: the row 'axis' needs name=..." '3s/name=sample//'
spoil "the first axis holds the samples" '3s/feature=no/feature=yes/'
spoil "feature= must be yes or no" '4s/feature=yes/feature=x/'
spoil "two axes are called 'sample'" '4s/name=asv/name=sample/'
spoil "'colour' is not one of axis" '4s/^axis/colour/'
spoil "has no key 'colour'" "4s/\$/${TAB}colour=red/"
spoil "is not of the form key=value" "4s/\$/${TAB}red/"
spoil "there is no axis 'x'" 's/rows=nothing/rows=x/'
spoil "is not the name of a file in the folder" 's/file=history.tsv/file=..\/history.tsv/'
spoil "is not the name of a file in the folder" 's/file=history.tsv/file=\/etc\/passwd/'
spoil "does not add up to the 3 rows" 's/chunk_rows=1;2/chunk_rows=1;1/'
spoil "chunk_rows= must be numbers" 's/chunk_rows=1;2/chunk_rows=x/'
spoil "layout= must be dense or sparse" 's/layout=dense/layout=x/'
spoil "implicit= must be zero or missing" "s/layout=dense/implicit=x/"
spoil "cannot have implicit=missing" "s/layout=dense/layout=dense${TAB}implicit=missing/"
spoil "symmetric= must be yes or no" 's/symmetric=no/symmetric=x/'
spoil "a matrix cannot have type=string" 's/type=bool/type=string/'
spoil "does not fit the type uint8" 's/type=uint64/type=uint8/'
spoil "a confidence= must follow" 's/level=Kingdom//'
spoil "a second row 'history'" '$s/attributes/history/'
spoil "sha256= must be 64 digits" 's/sha256=0/sha256=x/'
spoil "'s9' is not on the axis 'sample'" 's/^s4/s9/' matrix_counts.tsv
spoil "the attribute 'title' of the file must be one string" 's/	title	string	/	title	uint8	5/' attributes.tsv
spoil "the column 'tool' of the history must have the type string" '2s/datetime	string/datetime	enum/' history.tsv
spoil "is not one of the 5 levels" 's/	gut	/	elbow	/' axis_sample.tsv
# a file that cannot be built leaves nothing behind, and an older one as it was
mkdir "$T/atomic"
cp "$T/biom.moxi" "$T/atomic/x.moxi"
for v in "big.tsv" "biom.tsv --store uint8" "biom.tsv --features feature=biom.tsv --type field/feature/s1=date" \
    "biom.tsv --attr matrix/matrix/run_date=2026-01-01 --matrix-rows $T/run.csv"; do
    printf 'id,run_date\ns1,2026-01-01\ns2,2026-01-01\ns3,2026-01-01\n' > "$T/run.csv"
    if "$MOXI" create -o "$T/atomic/x.moxi" $v 2> /dev/null; then bad "atomic: '$v' was accepted"
    elif [ "$(ls -A "$T/atomic")" != x.moxi ]; then bad "atomic: '$v' left $(ls -A "$T/atomic")"
    elif ! cmp -s "$T/biom.moxi" "$T/atomic/x.moxi"; then bad "atomic: '$v' changed the old file"
    else good; fi
done
refuses 1 "cannot create" create -o "$T/no/such/folder.moxi" biom.tsv

spoil "every new file has its own" 's/title/file_writer/' attributes.tsv
spoil "is given twice" 's/title/default/' attributes.tsv

# some rows of a matrix: samples, in rows or in columns of the text
same "rows: in columns" "feature${TAB}s2${TAB}s3
OTU_1${TAB}5${TAB}2
OTU_2${TAB}0${TAB}0
OTU_3${TAB}0${TAB}0
OTU_4${TAB}0${TAB}7" "$MOXI" export "$T/biom.moxi" --rows 2-3
same "rows: one, in a row" "sample,OTU_1,OTU_2,OTU_3,OTU_4
s3,2,0,0,7" "$MOXI" export "$T/biom.moxi" --samples-in-rows --sep comma --rows 3
same "rows: of a matrix that lacks some samples" "its${TAB}s3
its1${TAB}1.5
its2${TAB}0
its3${TAB}0" "$MOXI" export "$T/union.moxi" -m its --rows=2
"$MOXI" export "$T/chunks.moxi" --samples-in-rows > "$T/all.tsv"
rows=$(($(wc -l < "$T/all.tsv") - 1))
"$MOXI" export "$T/chunks.moxi" --samples-in-rows --rows "2-$rows" > "$T/some.tsv"
if cmp -s <(sed 2d "$T/all.tsv") "$T/some.tsv"; then good; else bad "rows: all but the first"; fi
refuses 1 "the matrix has only 3 rows" export "$T/biom.moxi" --rows 3-4
refuses 2 "--rows needs numbers" export "$T/biom.moxi" --rows 0-1
refuses 2 "--rows needs numbers" export "$T/biom.moxi" --rows 3-2
refuses 2 "--rows is for a matrix" export "$T/biom.moxi" -s --rows 1

refuses 1 "2 matrices and no default" export "$T/shared.moxi"
refuses 1 "there is no matrix 'x'" export "$T/biom.moxi" -m x
refuses 1 "there is no axis 'x'" export "$T/biom.moxi" -f x
refuses 1 "there is no tree 'feature'" export "$T/biom.moxi" -t feature
refuses 1 "has 2 trees" export "$T/poly.moxi" -t feature
refuses 1 "the file has no matrix" export "$T/map.moxi"
refuses 2 "at a time" export "$T/biom.moxi" -m matrix -s
refuses 2 "no file given" export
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
for c in "" create add export info validate dump types keys; do
    if "$MOXI" help $c | grep -Eq '^(usage: moxi|Types of columns|Attributes that)'; then good; else bad "help $c"; fi
done
if [ "$("$MOXI" help keys | grep -c '^  [a-z]')" -eq 59 ]; then good; else bad "help keys lists 50 keys and 9 columns"; fi
if "$MOXI" --version | grep -q '^moxi [0-9]'; then good; else bad "--version"; fi

# ---- the example of the README ---------------------------------------------------------

# The README, docs/example/build.sh and the program agree: the commands are the same, every
# input file is shown as it is, and every line of output is one that the program prints, but for
# those that differ from run to run.
cp -r "$HERE/../../../docs/example" "$T/example"
mkdir "$T/bin"
cp "$MOXI" "$T/bin/"
tr -d '\r' < "$HERE/../../../README.md" | sed -n '/^### 1\. /,/^## What else/p' > "$T/readme"
if (cd "$T/example" && PATH="$T/bin:$PATH" sh build.sh > "$T/example.out" 2> "$T/err"); then good; else bad "docs/example/build.sh: $(cat "$T/err")"; fi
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
varies='^  (format|sha256|storage|derived_from|file_writer|file_written)  '
grep -Ev '^ *[.][.][.]$|^$' "$T/info.txt" | grep -Ev "$varies" > "$T/a.txt"
tr -d '\r' < "$T/example.out" > "$T/b.txt"
if [ -s "$T/a.txt" ] && ! grep -vxFf "$T/b.txt" "$T/a.txt" > "$T/diff"; then good; else bad "the README shows what moxi does not print: $(head -5 "$T/diff")"; fi
# the whole of the finished file is there, in order
sed -n '/^### The finished file/,$p' "$T/readme" | sed -n '/^```console$/,/^```$/p' | grep -Ev '^```|^[$]' | grep -Ev "$varies" > "$T/a.txt"
sed -n '/^study.moxi$/h;/^study.moxi$/!H;${x;p;}' "$T/b.txt" | grep -Ev "$varies" > "$T/diff"
if cmp -s "$T/a.txt" "$T/diff"; then good; else bad "the finished file of the README: $(diff "$T/a.txt" "$T/diff" | head -5)"; fi

echo "$pass passed, $fail failed"
[ $fail -eq 0 ]
