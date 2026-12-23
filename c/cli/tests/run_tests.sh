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
trap 'rm -rf "$T"' EXIT
cd "$HERE/data" || exit 2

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

create biom biom.tsv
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

# BIOM text and back: the second file has the same bytes, so the same content.
"$MOXI" export "$T/biom.moxi" --biom -o "$T/again.tsv"
create biom2 "$T/again.tsv"
if cmp -s "$T/biom.moxi" "$T/biom2.moxi"; then good; else bad "biom: the round trip changed the file"; fi

# The same table with CR LF, with CR, with a byte order mark and no final
# line end, and from standard input.
sed 's/$/\r/' biom.tsv > "$T/crlf.tsv"
tr '\n' '\r' < biom.tsv > "$T/cr.tsv"
{ printf '\357\273\277'; printf '%s' "$(cat biom.tsv)"; } > "$T/bom.tsv"
for v in crlf cr bom; do
    create "$v" "$T/$v.tsv"
    if cmp -s "$T/biom.moxi" "$T/$v.moxi"; then good; else bad "$v: not the same file"; fi
done
"$MOXI" create -o - --file-written 2026-01-02T03:04:05Z - < biom.tsv > "$T/pipe.moxi"
if cmp -s "$T/biom.moxi" "$T/pipe.moxi"; then good; else bad "pipe: not the same file"; fi

create union --matrix 16s=biom.tsv --matrix its=its.tsv --default its
same "union: the second table keeps its samples, in axis order" "its${TAB}s1${TAB}s3${TAB}s4
its1${TAB}NA${TAB}1.5${TAB}0
its2${TAB}NA${TAB}0${TAB}-2
its3${TAB}NA${TAB}0${TAB}0.001" "$MOXI" export "$T/union.moxi"
has "union: samples" "4 samples" "$T/union.info"
has "union: default" "3 x 3 (sample x its), float64, dense, default" "$T/union.info"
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
for x in "int                    int8" "big                    uint64" "whole                  uint8" "float                  float64" \
    "neg_zero               float64" "bool                   bool" "date                   date" "bad_date               string" \
    "text                   string" "none                   string, 2 missing" "s1                     uint32"; do
    has "types" "$x" "$T/types.info"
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
same "tree" "(('OTU_1':0.1,'OTU_2':0.25)0.95:0.05,('OTU_3':0.001,'OTU_4')'Clade_A')'0.5:the root':0.01;" \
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
create blanks blanks.tsv --tree tree_blanks.nwk
same "blanks" "('a b':1,('c d':2,'e_f':3):1);" "$MOXI" export "$T/blanks.moxi" -t feature

# ---- attributes ------------------------------------------------------------------

create attrs biom.tsv --title "T" --description "D" --identifier I --data-license CC0-1.0 --data-owner A --data-owner B \
    --data-citation C --file-author F --attr comment=x=y --attr lab:run_no=7
for x in "title                  T" "description            D" "identifier             I" "data_license           CC0-1.0" \
    "data_owner             A; B" "data_citation          C" "file_author            F" "comment                x=y" \
    "lab:run_no             7" "file_writer            moxi-cli" "file_written           2026-01-02T03:04:05Z"; do
    has "attributes" "$x" "$T/attrs.info"
done

# ---- refusals --------------------------------------------------------------------

refuses 1 "bad_number.tsv:3: 'abc' is not a number (column 's2')" create $N bad_number.tsv
refuses 1 "bad_hex.tsv:2: '0x10' is not a number" create $N bad_hex.tsv
refuses 1 "bad_range.tsv:2: 1e999 is too large" create $N bad_range.tsv
refuses 1 "bad_big.tsv:2: 9007199254740993 is too large an integer" create $N bad_big.tsv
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
refuses 1 "bad_type_name.tsv:2: 'float' is not a column type" create $N -s bad_type_name.tsv
refuses 1 "bad_empty.tsv: the file has no header line" create $N bad_empty.tsv
refuses 1 "biom1.json: this is JSON" create $N biom1.json
printf '\211HDF\r\n\032\n rest' > "$T/x.biom"
refuses 1 "this is an HDF5 file" create $N "$T/x.biom"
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
refuses 1 "--ranks names 2 levels" create $N biom.tsv --ranks A,B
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
refuses 1 "two branch lengths" create $N biom.tsv -t bad_two_lengths.nwk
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
refuses 2 "no text attribute 'depth'" create $N biom.tsv --attr depth=1
refuses 2 "is not a key" create $N biom.tsv --attr Lab:x=1
refuses 2 "is not a key" create $N biom.tsv --attr lab:=1
refuses 2 "is given twice" create $N biom.tsv --title a --title b
refuses 2 "use --file-written" create $N biom.tsv --attr file_written=1
refuses 2 "is not a time" create $N biom.tsv --file-written yesterday
refuses 2 "is not a separator" create $N biom.tsv --sep ab
refuses 2 "there is no command 'foo'" foo
refuses 2 "there is no command 'foo'" help foo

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
for c in "" create export info validate dump; do
    if "$MOXI" help $c | grep -q '^usage: moxi'; then good; else bad "help $c"; fi
done
if "$MOXI" --version | grep -q '^moxi [0-9]'; then good; else bad "--version"; fi

echo "$pass passed, $fail failed"
[ $fail -eq 0 ]
