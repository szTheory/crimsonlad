#!/bin/sh
# Windows portability check: build the core as a DLL and run the headless tests.
# tools/check.sh remains the canonical gate.
set -eu
cd "$(git rev-parse --show-toplevel)"
scratch=$(mktemp -d "${TMPDIR:-/tmp}/crimsonlad-windows.XXXXXX")
# The directory holds only the flat build outputs, so no recursion is needed.
trap 'rm -f -- "$scratch"/*; rmdir -- "$scratch"' EXIT HUP INT TERM
compiler=${CC:-gcc}
set -- -std=c11 -Werror -Wall -Wextra -Wpedantic -Wconversion -Wshadow \
    -Wstrict-prototypes -O2 -Isrc -Ifixtures -isystem third_party \
    -include tests/compat/windows-watchdog.h
"$compiler" "$@" -shared src/machine.c src/devices.c src/libretro.c \
    -o "$scratch/crimsonlad_libretro.dll"
ran=0
for test in tests/*.c; do
    # The canary holds authored faults for the sanitizers.
    [ "$test" != tests/canary.c ] || continue
    name=${test##*/}
    "$compiler" "$@" src/machine.c src/devices.c src/libretro.c fixtures/*.c "$test" \
        -o "$scratch/${name%.c}"
    # A make-*.c program writes a cartridge and needs arguments: build it only.
    case $name in make-*) continue ;; esac
    "$scratch/${name%.c}"
    ran=$((ran + 1))
done
[ "$ran" -gt 0 ] || { echo 'no tests ran' >&2; exit 1; }
printf '%s\n' "Windows core build and $ran test programs passed"
