# VIP world table halfword access

The shared core stores aligned 16-bit CPU writes in the VIP DRAM world
table at `0x0003d800`–`0x0003dbff`. An aligned halfword load can read
the value back. The pinned demo writes `0x0040` at
`0x0003dbe0`, setting END in the first word of world 31.

Nintendo's development manual, Revision C, places the table and world 31
at these addresses on scan pages 76–77 and 99. Page 93 identifies END as
bit 6, and page 97 explains where it terminates the draw list. Page 132
documents CPU DRAM reads and writes and cautions against accessing world
attributes during drawing. Page 130 lists display and drawing as disabled
at hardware reset. This implementation covers the idle CPU access.
Initial physical DRAM contents, reserved-bit values, contention, refresh
retention and drawing are outside the verified behavior.
[Nintendo Virtual Boy Development Manual](https://cdn3.guidessimo.com/view/1144/1144575-virtual_boy.pdf)

Run `tools/check.sh` to exercise the original cartridge in
[the device witness](../tests/devices.c). It boots through the normal reset
vector, initializes two world headers, and checks their defined bits after
reading them back. The wrong-value run clears END in the world 31 store and
halts at the comparison without writing the pass signature. The same gate
checks that byte, word and unaligned direct-device accesses at the tested
addresses are refused. It uses project-authored cartridges.

## Replay the pinned demo

The pinned demo is a homebrew cartridge held locally and not distributed
with this project. It was run on a clean v0.3 archive and the current
source with `tools/replay-shl-demo.c`, normal reset, a 4,000,000-guest-clock
budget and a five-second host watchdog. That probe is the one that existed
at revision `19a0a98`; `tools/replay.c` replaces it and uses a 60-second
host watchdog.

| Core | First unmapped halfword store | PC | Instruction | Guest clocks |
| --- | --- | --- | --- | ---: |
| v0.3 | `0003dbe0` ← `0040` (world attributes) | `07000050` | `d485 0000` | 263,269 |
| Corrected | `00006000` ← `0000` (character RAM) | `07000062` | `d404 0000` | 361,586 |

Both instructions are `ST.H` with a zero displacement. To confirm the
address and payload in a debugger, inspect `machine.cpu.regs` after
`cl_run` returns. The v0.3 stop uses base r5 and source r4. The corrected
stop uses base r4 and source r0. The observed display control was zero at
both stops. Page 79 of the manual places the second address at the start
of a character-data window. The replay establishes guest instruction
progress before display setup.
