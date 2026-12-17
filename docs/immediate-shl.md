# Reproduce immediate SHL and the next demo stop

The original [SHL witness cartridge](../fixtures/shl-witness.h) boots through
the normal Virtual Boy reset vector. The guest checks each flag before
comparing the complete register value. After all checks pass it writes a
WRAM signature and halts. The expected values come from the
[NEC V810 architecture manual, printed p. 92](https://files.virtual-boy.com/download/978644/u10082ej1v0um00.pdf#page=101).

| Initial register | Count | Result | CY | OV | S | Z |
| --- | --- | --- | --- | --- | --- | --- |
| `e0000001` | 1 | `c0000002` | 1 | 0 | 1 | 0 |
| `80000000` | 0 | `80000000` | 0 | 0 | 1 | 0 |
| `00000001` | 31 | `80000000` | 0 | 0 | 1 | 0 |
| `00000002` | 31 | `00000000` | 1 | 0 | 0 | 1 |

Run `tools/check.sh` to verify the original witness within 200 guest
clocks. The source gate uses only project-authored cartridges. Its
negative control changes the first count from 1 to 2, yielding
`80000004` with the same flags. The guest must halt specifically at
the result assertion, before writing the pass signature.

## Replay the pinned demo

A homebrew cartridge held locally, and not distributed with this project,
was run on the v0.2 core and the corrected source. Both runs used normal
cartridge reset, `tools/replay-shl-demo.c`, a 4,000,000-guest-clock budget
and a five-second host watchdog. That probe is the one that existed at
revision `19a0a98`; `tools/replay.c` replaces it.

| Core | First stop | PC | Instruction | Guest clocks |
| --- | --- | --- | --- | ---: |
| v0.2 | Unsupported opcode (immediate SHL) | `07000040` | `5085` | 263,262 |
| Corrected | Unmapped guest bus access (halfword store) | `07000050` | `d485` | 263,269 |

The corrected core retired beyond the original SHL. The next stop
was a halfword store to VIP address `0003dbe0` while display control was
still zero. This replay establishes instruction progress before display
setup.
