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

# zstd.c is in a folder of its own because r/src/moxi_zstd.c includes it; R
# would compile it a second time next to that.
mkdir -p r/src/zstd
sync c/vendor/zstd/zstd.c r/src/zstd/zstd.c
for f in zstd.h zstd_errors.h; do
  sync "c/vendor/zstd/$f" "r/src/$f"
done
sync c/vendor/zstd/LICENSE r/inst/zstd-LICENSE
sync testdata/moxi/hmp50.moxi r/inst/extdata/hmp50.moxi
exit $status
