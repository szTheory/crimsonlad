#!/bin/sh
set -eu
cd "$(git rev-parse --show-toplevel)"
tools/check-public-tree.sh --index
tools/check-public-tree.sh --history HEAD

compiler=${CC:-cc}
case $("$compiler" --version) in
    *clang*) analyzer=clang ;;
    *GCC*|*'Free Software Foundation'*) analyzer=gcc ;;
    *) printf '%s\n' 'unsupported compiler' >&2; exit 1 ;;
esac

scratch=$(mktemp -d "${TMPDIR:-/tmp}/crimsonlad-check.XXXXXX")
trap 'rm -rf -- "$scratch"' EXIT HUP INT TERM
set -- -std=c11 -Werror -Wall -Wextra -Wpedantic -Wconversion -Wshadow \
    -Wstrict-prototypes -Isrc -Ifixtures -isystem third_party

# Build and run every test with the given compiler flags.
run_tests() {
    "$compiler" "$@" src/machine.c src/devices.c tests/witness.c -o "$scratch/witness"
    "$scratch/witness"
    "$compiler" "$@" src/machine.c src/devices.c tests/shr.c -o "$scratch/shr"
    "$scratch/shr"
    "$compiler" "$@" src/machine.c src/devices.c tests/shl.c -o "$scratch/shl"
    "$scratch/shl"
    "$compiler" "$@" src/machine.c src/devices.c tests/cpu.c -o "$scratch/cpu"
    "$scratch/cpu"
    "$compiler" "$@" src/machine.c src/devices.c fixtures/diagnostic.c tests/devices.c -o "$scratch/devices"
    "$scratch/devices"
    "$compiler" "$@" src/machine.c src/devices.c src/libretro.c fixtures/diagnostic.c tests/libretro.c -o "$scratch/libretro"
    "$scratch/libretro"
}
run_tests "$@" -O2
# UBSan reports and exits 0 unless recovery is off.
sanitize='-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all'
# shellcheck disable=SC2086 # The flags are separate words.
run_tests "$@" $sanitize

# A sanitizer that reports nothing would pass any test. Each authored fault must fail.
# shellcheck disable=SC2086
"$compiler" "$@" $sanitize tests/canary.c -o "$scratch/canary"
expect_report() {
    # The subshell keeps the shell's abort notice in the log.
    if ("$scratch/canary" "$1"; exit "$?") >"$scratch/canary.log" 2>&1; then
        printf '%s\n' "Sanitizer canary $1 did not fail" >&2
        exit 1
    fi
    if ! grep -q "$2" "$scratch/canary.log"; then
        cat "$scratch/canary.log" >&2
        printf '%s\n' "Sanitizer canary $1 failed without its report" >&2
        exit 1
    fi
}
expect_report heap heap-buffer-overflow
expect_report overflow 'signed integer overflow'
printf '%s\n' 'Sanitizer canaries failed as required'

for source in src/machine.c src/devices.c src/libretro.c fixtures/diagnostic.c; do
    case $analyzer in
        clang) "$compiler" "$@" --analyze -Xanalyzer -analyzer-werror \
                   "$source" -o "$scratch/analysis.plist" ;;
        gcc) "$compiler" "$@" -fanalyzer -c "$source" -o "$scratch/analysis.o" ;;
    esac
done
