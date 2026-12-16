#!/bin/sh
set -eu
cd "$(git rev-parse --show-toplevel)"
tools/check-public-tree.sh --index
tools/check-public-tree.sh --history HEAD

scratch=$(mktemp -d "${TMPDIR:-/tmp}/crimsonlad-check.XXXXXX")
trap 'rm -rf -- "$scratch"' EXIT HUP INT TERM
compiler=${CC:-cc}
set -- -std=c11 -Werror -Wall -Wextra -Wpedantic -Wconversion -Wshadow \
    -Wstrict-prototypes -Isrc -Ifixtures
"$compiler" "$@" -O2 src/machine.c src/devices.c tests/witness.c -o "$scratch/witness"
"$scratch/witness"
"$compiler" "$@" -O2 src/machine.c src/devices.c fixtures/diagnostic.c tests/devices.c -o "$scratch/devices"
"$scratch/devices"
for source in src/machine.c src/devices.c fixtures/diagnostic.c; do
    case $("$compiler" --version) in
        *clang*) "$compiler" "$@" --analyze -Xanalyzer -analyzer-werror \
                     "$source" -o "$scratch/analysis.plist" ;;
        *GCC*|*'Free Software Foundation'*)
            "$compiler" "$@" -fanalyzer -c "$source" -o "$scratch/analysis.o" ;;
    esac
done
