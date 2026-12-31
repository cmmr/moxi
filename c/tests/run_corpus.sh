#!/usr/bin/env bash
# Runs the `moxi` program on the test files in ../../testdata (section D20 of the
# specification): it must accept the valid ones and print the expected content,
# and say of the others whether they are invalid or unsupported, and why.
#
#   run_corpus.sh MOXI
set -u
[ $# -eq 1 ] || { echo "usage: run_corpus.sh MOXI" >&2; exit 2; }
case "$1" in /*|?:*) MOXI=$1 ;; *) MOXI=$PWD/$1 ;; esac
cd "$(dirname "$0")/../../testdata" || exit 2
out=$(mktemp)
trap 'rm -f "$out"' EXIT
pass=0
fail=0
good() { pass=$((pass + 1)); }
bad() { printf 'FAIL %s\n' "$*"; fail=$((fail + 1)); }

while IFS=$'\t' read -r file result section shows; do
    [ "$file" = file ] && continue
    said=$("$MOXI" validate "$file" 2>&1)
    status=$?
    if [ "$result" = valid ]; then
        [ $status -eq 0 ] || { bad "$file ($shows): $said"; continue; }
        "$MOXI" dump "$file" > "$out"
        if cmp -s "$out" "${file%.moxi}.json"; then good; else bad "$file ($shows): another content"; fi
    else
        case "$status $said" in # sections stand in parentheses, as in (D7.1) or (D8.1, D9.3)
            "1 "*": $result: "*[\(\ ]"$section"[,\)]*) good ;;
            *) bad "$file ($shows): not '$result' for section $section: $said" ;;
        esac
    fi
done < manifest.tsv
[ "$(ls valid/*.moxi invalid/*.moxi | wc -l)" -eq $((pass + fail)) ] || bad "manifest.tsv does not list all files"
printf 'test files: %d passed, %d failed\n' "$pass" "$fail"
[ $fail -eq 0 ]
