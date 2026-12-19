#!/bin/sh
set -eu
export LC_ALL=C
[ "$#" -eq 1 ] || { echo 'usage: tools/package-linux.sh OUTPUT_DIR' >&2; exit 1; }
[ "$(uname -s):$(uname -m)" = Linux:x86_64 ] || { echo 'requires Linux x86-64' >&2; exit 1; }
mkdir -p "$1"
output=$(CDPATH='' cd "$1" && pwd)
cd "$(git rev-parse --show-toplevel)"
scratch=$(mktemp -d "${TMPDIR:-/tmp}/crimsonlad-package.XXXXXX")
trap 'rm -rf -- "$scratch"' EXIT HUP INT TERM
stage="$scratch/package"
mkdir "$stage"

compiler=${CC:-cc}
set -- -std=c11 -Werror -Wall -Wextra -Wpedantic -Wconversion -Wshadow \
    -Wstrict-prototypes -O2 -Isrc -Ifixtures -isystem third_party
"$compiler" "$@" -fPIC -fvisibility=hidden -shared -Wl,--no-undefined \
    src/machine.c src/devices.c src/libretro.c -o "$stage/crimsonlad_libretro.so"
"$compiler" "$@" fixtures/diagnostic.c tools/make-diagnostic.c -o "$scratch/make-diagnostic"
"$scratch/make-diagnostic" "$stage/crimsonlad-diagnostic.vb"
cp retroarch/crimsonlad_libretro.info "$stage/"
cp esde/es_systems.xml "$stage/"
cp esde/CrimsonLad.cfg "$stage/"
cp LICENSE "$stage/"
cp docs/preview.md "$stage/README.md"
sed -n '1,/^ \*\//p' third_party/libretro.h > "$stage/LIBRETRO-LICENSE.txt"
test -s "$stage/LIBRETRO-LICENSE.txt"
{
    printf 'Source revision: %s\n' "$(git rev-parse HEAD)"
    if [ -n "$(git status --porcelain)" ]; then
        printf '%s\n' 'Source checkout has working-tree changes'
    fi
    printf '%s\n' 'Platform: Linux x86-64'
    "$compiler" --version | sed -n '1p'
} > "$stage/BUILD.txt"
(
    cd "$stage"
    sha256sum BUILD.txt CrimsonLad.cfg LIBRETRO-LICENSE.txt LICENSE README.md \
        crimsonlad-diagnostic.vb crimsonlad_libretro.info crimsonlad_libretro.so \
        es_systems.xml > FILES.sha256
    tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner -cf "$scratch/archive.tar" \
        BUILD.txt CrimsonLad.cfg FILES.sha256 LIBRETRO-LICENSE.txt LICENSE README.md \
        crimsonlad-diagnostic.vb crimsonlad_libretro.info crimsonlad_libretro.so \
        es_systems.xml
)
archive=crimsonlad-linux-x86_64.tar.gz
gzip -n -c "$scratch/archive.tar" > "$scratch/$archive"
mv "$scratch/$archive" "$output/$archive"
(
    cd "$output"
    sha256sum "$archive" > "$archive.sha256"
)
