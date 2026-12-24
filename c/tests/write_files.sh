#!/usr/bin/env bash
# Writes files with the programs in ../../build, for comparing two machines.
#
#   write_files.sh OUT [BUILD]
#
# The same sources must write the same bytes on every machine, so that
# `diff -r` finds no difference between two OUT folders. Every file has a
# fixed `file_written` time. OUT must not exist.
set -euo pipefail

[ $# -ge 1 ] || { echo "usage: write_files.sh OUT [BUILD]" >&2; exit 2; }
root=$(cd "$(dirname "$0")/../.." && pwd)
out=$1
b=${2:-$root/build}
exe=""
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) exe=".exe" ;; esac
mkdir "$out"

"$b/moxi_example$exe" "$out/example.moxi"
"$b/moxi_example$exe" "$out/example-none.moxi" --none
for f in "$out/example.moxi" "$root"/testdata/moxi/*.moxi; do
    n=$out/$(basename "$f" .moxi)
    # types, layout and chunks chosen afresh, by the library and by the program
    "$b/moxi_recode$exe" "$f" "$n-recode.moxi" > /dev/null
    "$b/moxi_recode$exe" --raw --none "$f" "$n-raw.moxi" > /dev/null
    "$b/moxi$exe" export "$f" --all "$n-text"
    "$b/moxi$exe" dump "$f" > "$n.json"
    "$b/moxi$exe" create --from "$n-text" --reencode -o "$n-create.moxi"
    "$b/moxi$exe" create --from "$n-text" --reencode --compression none --chunk-cells 1000 -o "$n-chunks.moxi"
done
echo "$(ls "$out"/*.moxi | wc -l) files written"
