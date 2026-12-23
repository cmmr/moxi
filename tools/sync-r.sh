#!/usr/bin/env bash
# Copies the C library and zstd, unmodified, into the R package.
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

# Zstandard goes in as an archive, which r/src/Makevars unpacks when the
# package is built. tools/pack-zstd.sh makes it.
if [ $check -eq 1 ]; then
  tools/pack-zstd.sh --check || status=1
else
  tools/pack-zstd.sh
fi
mkdir -p r/src/vendor
sync c/vendor/zstd/zstd.tar.gz r/src/vendor/zstd.tar.gz
sync c/vendor/zstd/LICENSE r/inst/zstd-LICENSE
sync testdata/moxi/hmp50.moxi r/inst/extdata/hmp50.moxi
exit $status
