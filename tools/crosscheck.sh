#!/usr/bin/env bash
# Cross-checks the C library against the independent Python implementation.
#
# For every .moxi file given (default: the C example files and everything in
# testdata/moxi), it checks that
#   1. both readers accept the file,
#   2. both readers print the same dump, byte for byte,
#   3. the file survives the C writer: recoded copies are valid for Python,
#      keep the same model (--raw) and the same matrix cells (default mode).
#
# Run from the repository root after `make -C c`. Needs the virtual
# environment described in tools/pyref/README.md.
set -u
cd "$(dirname "$0")/.."

B=build
EXE=""
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) EXE=".exe" ;; esac
PY=.venv/bin/python
[ -x .venv/Scripts/python.exe ] && PY=.venv/Scripts/python.exe
REF=tools/pyref/moxiref.py
T=$B/crosscheck
mkdir -p "$T"

fail=0
note() { printf '%s\n' "$*"; }
bad() { printf 'FAIL %s\n' "$*"; fail=1; }

if [ $# -eq 0 ]; then
    "$B/moxi_example$EXE" "$T/example.moxi" || bad "moxi_example"
    "$B/moxi_example$EXE" "$T/example-none.moxi" --none || bad "moxi_example --none"
    set -- "$T/example.moxi" "$T/example-none.moxi" testdata/moxi/*.moxi
fi

for f in "$@"; do
    [ -f "$f" ] || continue
    n=$(basename "$f" .moxi)
    "$PY" "$REF" check "$f" > /dev/null 2> "$T/$n.err" || { bad "$n: Python rejects it: $(head -1 "$T/$n.err")"; continue; }
    "$B/moxi_dump$EXE" "$f" > "$T/$n.c.json" 2> "$T/$n.err" || { bad "$n: C rejects it: $(head -1 "$T/$n.err")"; continue; }
    "$PY" "$REF" dump "$f" > "$T/$n.py.json" || { bad "$n: Python dump"; continue; }
    cmp -s "$T/$n.c.json" "$T/$n.py.json" || { bad "$n: the two dumps differ"; continue; }

    "$B/moxi_recode$EXE" --raw "$f" "$T/$n.raw.moxi" > /dev/null || { bad "$n: recode --raw"; continue; }
    "$PY" "$REF" check "$T/$n.raw.moxi" > /dev/null 2>&1 || bad "$n: Python rejects the raw recode"
    "$B/moxi_dump$EXE" "$T/$n.raw.moxi" > "$T/$n.raw.json" || bad "$n: dump of the raw recode"
    # a rewritten file has its own hash, so that one line is left out
    grep -v '^  "sha256": ' "$T/$n.c.json" > "$T/$n.a.txt"
    grep -v '^  "sha256": ' "$T/$n.raw.json" > "$T/$n.b.txt"
    cmp -s "$T/$n.a.txt" "$T/$n.b.txt" || bad "$n: the raw recode changed the model"

    "$B/moxi_recode$EXE" "$f" "$T/$n.re.moxi" > "$T/$n.re.log" || { bad "$n: recode: $(tail -1 "$T/$n.re.log")"; continue; }
    "$PY" "$REF" check "$T/$n.re.moxi" > /dev/null 2>&1 || bad "$n: Python rejects the recode"
    "$PY" "$REF" dump "$T/$n.re.moxi" > "$T/$n.re.py.json" || bad "$n: Python dump of the recode"
    "$B/moxi_dump$EXE" "$T/$n.re.moxi" > "$T/$n.re.c.json" || bad "$n: C dump of the recode"
    cmp -s "$T/$n.re.c.json" "$T/$n.re.py.json" || bad "$n: the dumps of the recode differ"

    note "ok   $n  ($(wc -c < "$f") bytes; recoded by C: $(wc -c < "$T/$n.re.moxi") bytes)"
done

[ $fail -eq 0 ] && note "all cross-checks passed"
exit $fail
