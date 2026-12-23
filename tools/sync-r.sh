#!/usr/bin/env bash
# Copies the C library and zstd, unmodified, into the R package. Needs GNU tar.
#
#   tools/sync-r.sh           copy
#   tools/sync-r.sh --check   fail when a copy differs from its source
set -euo pipefail
cd "$(dirname "$0")/.."

check=0
case "${1:-}" in
  "") ;;
  --check) check=1 ;;
  *) echo "usage: tools/sync-r.sh [--check]" >&2; exit 2 ;;
esac

status=0
sync() { # sync SOURCE COPY
  if cmp -s "$1" "$2"; then return; fi
  if [ $check -eq 1 ]; then
    echo "differs: $2 (from $1)" >&2
    status=1
  else
    cp "$1" "$2"
    echo "copied $1 -> $2"
  fi
}

for f in moxi.c moxi.h; do
  sync "c/$f" "r/src/$f"
done

# Zstandard goes in as r/src/vendor/zstd.tar.gz, which r/src/Makevars unpacks when
# the package is built. The fixed order, dates and owners make the archive the
# same bytes whenever its three files are the same.
zstd_files="zstd.c zstd.h zstd_errors.h"
pack=r/src/vendor/zstd.tar.gz
same=1
for f in $zstd_files; do
  if ! { [ -f "$pack" ] && tar -xzOf "$pack" "$f" 2>/dev/null | cmp -s - "c/vendor/zstd/$f"; }; then
    same=0
  fi
done
if [ $same -eq 0 ]; then
  if [ $check -eq 1 ]; then
    echo "differs: $pack (from c/vendor/zstd)" >&2
    status=1
  else
    work=$(mktemp -d)
    for f in $zstd_files; do cp "c/vendor/zstd/$f" "$work/"; done
    tar -C "$work" --mtime='1970-01-01 00:00:00Z' --owner=0 --group=0 --numeric-owner --mode=644 \
        -cf "$work/zstd.tar" $zstd_files
    mkdir -p "$(dirname "$pack")"
    gzip -9n "$work/zstd.tar"
    cp "$work/zstd.tar.gz" "$pack"
    rm -rf "$work"
    echo "packed c/vendor/zstd -> $pack"
  fi
fi
sync c/vendor/zstd/LICENSE r/inst/zstd-LICENSE
sync testdata/moxi/hmp50.moxi r/inst/extdata/hmp50.moxi
exit $status
