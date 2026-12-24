#!/usr/bin/env bash
# Packs the vendored Zstandard decompressor into an archive next to it:
#
#   c/vendor/zstd/zstd-decoder.tar.gz   zstddeclib.c, zstd.h, zstd_errors.h
#
#   tools/pack-zstd.sh           write the archive when it is out of date
#   tools/pack-zstd.sh --check   fail when it differs from the files
#
# The R package mieco copies this archive, which nothing here uses. The fixed
# dates and owners make it the same bytes whenever its files are the same.
# tools/vendor-zstd.sh runs this. Needs GNU tar.
set -euo pipefail
cd "$(dirname "$0")/../c/vendor/zstd"

check=0
case "${1:-}" in
  "") ;;
  --check) check=1 ;;
  *) echo "usage: tools/pack-zstd.sh [--check]" >&2; exit 2 ;;
esac

status=0
pack() { # pack ARCHIVE FILE...
  local archive=$1 same=1 f work
  shift
  for f in "$@"; do
    if ! { [ -f "$archive" ] && tar -xzOf "$archive" "$f" 2>/dev/null | cmp -s - "$f"; }; then
      same=0
    fi
  done
  if [ $same -eq 1 ] && [ "$(tar -tzf "$archive" | tr -d '\r' | tr '\n' ' ')" = "$* " ]; then return; fi
  if [ $check -eq 1 ]; then
    echo "differs: c/vendor/zstd/$archive" >&2
    status=1
    return
  fi
  work=$(mktemp -d)
  tar --mtime='1970-01-01 00:00:00Z' --owner=0 --group=0 --numeric-owner --mode=644 \
      -cf "$work/a.tar" "$@"
  gzip -9n "$work/a.tar"
  cp "$work/a.tar.gz" "$archive"
  rm -rf "$work"
  echo "packed c/vendor/zstd/$archive"
}

pack zstd-decoder.tar.gz zstddeclib.c zstd.h zstd_errors.h
exit $status
