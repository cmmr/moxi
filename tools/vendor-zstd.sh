#!/usr/bin/env bash
#
# Vendor Zstandard as a single C file into c/vendor/zstd/.
#
#   tools/vendor-zstd.sh 1.6.0
#
# Downloads the official release tarball, checks it against the sha256 file
# published with the release, and runs upstream's combine.py. The one change
# to upstream's template is that ZSTD_MULTITHREAD is not defined, so zstd.c
# needs no thread library. README.md in the output directory is written by
# hand: update its version and sha256 after running this.
#
# Needs: bash, curl, tar, sha256sum (or shasum), Python 3.8 or later.
# Set PYTHON to choose the interpreter.

set -euo pipefail

version=${1:?usage: tools/vendor-zstd.sh VERSION (for example 1.6.0)}
name=zstd-$version
url=https://github.com/facebook/zstd/releases/download/v$version/$name.tar.gz
dest=$(cd "$(dirname "$0")/.." && pwd)/c/vendor/zstd

# On Windows "python3" can be a Microsoft Store stub, so test that it runs.
python=${PYTHON:-}
for p in python3 python; do
  if [ -z "$python" ] && "$p" -c 'import sys; assert sys.version_info >= (3, 8)' 2>/dev/null; then
    python=$p
  fi
done
[ -n "$python" ] || { echo "Python 3.8 or later not found" >&2; exit 1; }

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

# Download and verify.
curl -fsSL -o "$name.tar.gz" "$url"
curl -fsSL -o "$name.tar.gz.sha256" "$url.sha256"
if command -v sha256sum >/dev/null; then
  sha256sum -c "$name.tar.gz.sha256"
else
  shasum -a 256 -c "$name.tar.gz.sha256"
fi

# Only these parts are needed (the tests contain symlinks that fail on Windows).
tar -xzf "$name.tar.gz" "$name/LICENSE" "$name/lib" "$name/build/single_file_libs"

# Generate, with the "#ifndef __EMSCRIPTEN__ / #define ZSTD_MULTITHREAD" block
# removed. "-X utf8" and "tr" make the output the same on every platform.
libs=$name/build/single_file_libs
sed -e '/^#ifndef __EMSCRIPTEN__/,/^#endif/d' \
    -e 's/^ \* Note: multithreading is enabled.*/ * Note: moxi removed the ZSTD_MULTITHREAD define (see README.md)./' \
    "$libs/zstd-in.c" > "$libs/zstd-moxi-in.c"
if grep -q 'define ZSTD_MULTITHREAD' "$libs/zstd-moxi-in.c"; then
  echo "zstd-in.c changed upstream: ZSTD_MULTITHREAD is still defined" >&2
  exit 1
fi
"$python" -I -X utf8 "$libs/combine.py" -r "$name/lib" \
  -x legacy/zstd_legacy.h -o zstd.c "$libs/zstd-moxi-in.c" 2> combine.log
if grep -E 'Error|Warning' combine.log; then
  exit 1
fi

# Copy.
mkdir -p "$dest"
tr -d '\r' < zstd.c > "$dest/zstd.c"
cp "$name/lib/zstd.h" "$name/lib/zstd_errors.h" "$name/LICENSE" "$dest/"
echo "Vendored zstd $version into $dest"
