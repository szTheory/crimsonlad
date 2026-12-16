# Character RAM halfword access

The shared core supports aligned CPU halfword reads and writes to the first
VIP character RAM bank, `0x00006000–0x00007fff`. Nintendo maps that window to
an 8 KiB block of VRM and documents two-byte software VRM reads and writes
through the VIP. At hardware reset, display, sync, refresh and drawing are
disabled. The verified behavior is immediate storage and readback before
display or drawing setup. The hardware map and idle-access rules are on scan
pages 76–79 and 130–132.
[Nintendo Virtual Boy Development Manual, Revision C](https://cdn3.guidessimo.com/view/1144/1144575-virtual_boy.pdf)

`tools/check.sh` runs an authored cartridge from normal reset. It writes
`0x5aa5`, reads it back, stores zero to the same address and verifies the
clear. A second run redirects the clear to the next halfword and checks
that the guest halts at the failed comparison. The device test also checks
the last halfword, the framebuffers on both sides and rejected accesses
outside this slice.

## Replay the pinned demo

Use the download and SHA-256 check in [VIP world table access](vip-store.md).
In that procedure, use v0.4 revision `79f2079e480d33827203fd052e2c8e6477d7d547`
as the archived baseline instead of v0.3, and compile the same replay probe
against the baseline and current sources. It starts at cartridge reset and
uses at most 4,000,000 guest clocks and a five-second process watchdog.

| Core | First unmapped halfword store | PC | Instruction | Guest clocks |
| --- | --- | --- | --- | ---: |
| v0.4 | `00006000` ← `0000` | `07000062` | `d404 0000` | 361,586 |
| With first bank | `0000e000` ← `0000` | `07000062` | `d404 0000` | 492,658 |

At both stops, r4 supplies the effective address, r0 supplies zero, the
displacement is zero and VIP display control is zero. Inspect these values
after `cl_run` returns. To observe retirement directly, run the corrected
core for 361,586 clocks and check PC `07000066` and a successful halfword
read of zero at `00006000`. Resume with the remaining 3,638,414 clocks
under the same process watchdog. The next stop agrees with uninterrupted
replay, at the start of the second character RAM bank.
