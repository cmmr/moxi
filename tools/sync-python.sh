#!/usr/bin/env bash
# Copies the C library and zstd, unmodified, into the Python package.
#
#   tools/sync-python.sh           copy
#   tools/sync-python.sh --check   fail when a copy differs from its source
set -euo pipefail
cd "$(dirname "$0")/.."

check=0
case "${1:-}" in
  "") ;;
  --check) check=1 ;;
  *) echo "usage: tools/sync-python.sh [--check]" >&2; exit 2 ;;
esac

status=0
sync() { # sync SOURCE COPY
  if cmp -s "$1" "$2"; then return; fi
  if [ $check -eq 1 ]; then
    echo "differs: $2 (from $1)" >&2
    status=1
  else
    mkdir -p "$(dirname "$2")"
    cp "$1" "$2"
    echo "copied $1 -> $2"
  fi
}

for f in moxi.c moxi.h; do
  sync "c/$f" "python/c/$f"
done
for f in zstd.c zstd.h zstd_errors.h LICENSE; do
  sync "c/vendor/zstd/$f" "python/c/zstd/$f"
done
sync LICENSE python/LICENSE
exit $status
