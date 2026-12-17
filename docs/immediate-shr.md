# Reproduce the immediate SHR compatibility case

The original cartridge in [shr-witness.h](../fixtures/shr-witness.h) boots
through the normal Virtual Boy reset vector. It checks the full register
value and the carry, overflow, sign and zero flags in the guest before it
writes its success markers. The expected behavior comes from the
[NEC V810 architecture manual, printed p. 93](https://files.virtual-boy.com/download/978644/u10082ej1v0um00.pdf#page=102).

| Initial register | Shift count | Result | CY | OV | S | Z |
| --- | --- | --- | --- | --- | --- | --- |
| `80000003` | 1 | `40000001` | 1 | 0 | 0 | 0 |
| `80000000` | 0 | `80000000` | 0 | 0 | 1 | 0 |
| `80000000` | 31 | `00000001` | 0 | 0 | 0 | 0 |
| `7fffffff` | 31 | `00000000` | 1 | 0 | 0 | 1 |

From the current source tree, compile the same witness against a clean
snapshot of the v0.1.0 release revision:

```sh
(
    set -eu
    scratch=$(mktemp -d "${TMPDIR:-/tmp}/crimsonlad-shr-baseline.XXXXXX")
    trap 'rm -rf -- "$scratch"' EXIT
    git archive d5206c840287a22509f56512bff3d58c86a8bb63 | tar -xf - -C "$scratch"
    "${CC:-cc}" -std=c11 -I"$scratch/src" -Ifixtures \
        "$scratch/src/machine.c" "$scratch/src/devices.c" tests/shr.c -o "$scratch/shr"
    "$scratch/shr" --baseline
)
```

The baseline reports `unsupported guest opcode at PC=fffffc12
instruction=5461 guest clocks=9`. The probe accepts this outcome only in
baseline mode.

Run `tools/check.sh` on the corrected tree. Within 200 guest clocks, the
cartridge must halt after writing the WRAM signature. The gate then reruns
the cartridge with the first shift count changed to 2. The flags still
match and the guest halts at the first result comparison without writing
the signature.

## Verify the installed Linux x86-64 module

Run `tools/smoke-linux.sh PATH_TO_ARCHIVE` on Linux x86-64 with the
dependencies used by the installed CI job. It checks the archive's
members, then links the ABI probe directly against the extracted module.
The probe loads the same SHR cartridge and checks its guest-written pass
pattern through the video callback. The smoke separately launches
RetroArch with the diagnostic from the archive and observes the rendered
locator and the input cell before, during and after a key press.
