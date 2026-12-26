#!/usr/bin/env bash
#
# Vendor Zstandard as single C files into c/vendor/zstd/:
#
#   zstd.c         compressor and decompressor
#   zstddeclib.c   decompressor only
#
# and, with tools/pack-zstd.sh, an archive of the decompressor.
#
#   tools/vendor-zstd.sh 1.6.0
#
# Downloads the official release tarball, checks it against the sha256 file
# published with the release, and runs upstream's combine.py on upstream's two
# templates. zstd.c differs from upstream's in two ways: ZSTD_MULTITHREAD is
# not defined, so it needs no thread library, and the dictionary builder is
# left out, so it does not use stderr, assert, clock or qsort. zstddeclib.c
# differs in one: it keeps the error messages, which upstream's strips. Both
# leave out zstd's marks for the address and memory sanitizers. From these and
# from the headers, the pragmas that only silence warnings are removed, which
# `R CMD check` objects to. README.md in the output directory is written by
# hand: update its version and sha256 after running this, and follow its list
# of what else to do.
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

# amalgamate NAME: turn the template NAME-in.c into NAME.c. The sed command
# removes the "#ifndef __EMSCRIPTEN__ / #define ZSTD_MULTITHREAD" block and the
# dictBuilder includes, which only the full template has, and the line that
# strips the error messages, which only the decoder's has; and it adds the lines
# that turn off zstd's own marks for the sanitizers. "-X utf8" and "tr"
# make the output the same on every platform.
libs=$name/build/single_file_libs
# Removes the pragmas that silence warnings of MSVC, clang and gcc. The others
# (optimize, unroll, vectorize, intrinsic, push_macro) stay: they do something.
quiet() { sed -E '/^[[:blank:]]*#[[:blank:]]*pragma[[:blank:]]+(warning|(clang|GCC)[[:blank:]]+diagnostic)/d'; }
amalgamate() {
  sed -e '/^#ifndef __EMSCRIPTEN__/,/^#endif/d' \
      -e '/^#include "dictBuilder\//d' \
      -e '/^#define ZSTD_STRIP_ERROR_STRINGS/d' \
      -e 's/^ \* Note: multithreading is enabled.*/ * Note: moxi removed ZSTD_MULTITHREAD and dictBuilder (see README.md)./' \
      -e 's|^#define ZSTD_TRACE 0$|&\
/* Added by moxi: no calls into the sanitizers, which fail to link where declarations are hidden (see README.md). */\
#define ZSTD_ASAN_DONT_POISON_WORKSPACE 1\
#define ZSTD_MSAN_DONT_POISON_WORKSPACE 1|' \
      "$libs/$1-in.c" > "$libs/$1-moxi-in.c"
  "$python" -I -X utf8 "$libs/combine.py" -r "$name/lib" \
    -x legacy/zstd_legacy.h -o "$1.crlf" "$libs/$1-moxi-in.c" 2> combine.log
  if grep -E 'Error|Warning' combine.log; then
    exit 1
  fi
  tr -d '\r' < "$1.crlf" | quiet > "$1.c"
  if grep -E '^ *# *define (ZSTD_MULTITHREAD|ZSTD_STRIP_ERROR_STRINGS)|start inlining dictBuilder' "$1.c" ||
     ! grep -q '^#define ZSTD_ASAN_DONT_POISON_WORKSPACE 1$' "$1.c"; then
    echo "$1-in.c changed upstream: update the sed command" >&2
    exit 1
  fi
}
amalgamate zstd
amalgamate zstddeclib

# Copy.
mkdir -p "$dest"
for f in zstd.h zstd_errors.h; do quiet < "$name/lib/$f" > "$f"; done
cp zstd.c zstddeclib.c zstd.h zstd_errors.h "$name/LICENSE" "$dest/"
"$(dirname "$dest")/../../tools/pack-zstd.sh"
echo "Vendored zstd $version into $dest"
