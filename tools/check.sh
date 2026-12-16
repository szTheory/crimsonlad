#!/bin/sh
set -eu
cd "$(git rev-parse --show-toplevel)"
tools/check-public-tree.sh --index
tools/check-public-tree.sh --history HEAD

scratch=$(mktemp -d "${TMPDIR:-/tmp}/crimsonlad-check.XXXXXX")
trap 'rm -rf -- "$scratch"' EXIT HUP INT TERM
compiler=${CC:-cc}
set -- -std=c11 -Werror -Wall -Wextra -Wpedantic -Wconversion -Wshadow \
    -Wstrict-prototypes -Isrc
"$compiler" "$@" src/machine.c tests/witness.c -o "$scratch/witness"
if command -v timeout >/dev/null 2>&1; then
    timeout 15 "$scratch/witness"
else
    "$scratch/witness"
fi
case $("$compiler" --version) in
    *clang*) "$compiler" "$@" --analyze -Xanalyzer -analyzer-werror \
                 src/machine.c -o "$scratch/machine.plist" ;;
    *GCC*|*'Free Software Foundation'*)
        "$compiler" "$@" -fanalyzer -c src/machine.c -o "$scratch/machine.o" ;;
esac
