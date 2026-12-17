# Character RAM access

The shared core supports aligned CPU byte, halfword and word reads and writes
in all four direct VIP character RAM windows.

| Bank | Byte range | Last aligned halfword |
| --- | --- | --- |
| 0 | `0x00006000–0x00007fff` | `0x00007ffe` |
| 1 | `0x0000e000–0x0000ffff` | `0x0000fffe` |
| 2 | `0x00016000–0x00017fff` | `0x00017ffe` |
| 3 | `0x0001e000–0x0001ffff` | `0x0001fffe` |

Nintendo maps these windows to four distinct 8 KiB areas of VRM and
documents software reads and writes through the VIP. The verified case is
immediate storage and readback before display or drawing setup. The manual
covers the map on scan pages 76–79 and reset and CPU access on pages
130–132. The character RAM mirror at `0x00078000` is refused. Timing and
retention are outside the verified behavior.
[Nintendo Virtual Boy Development Manual, Revision C](https://cdn3.guidessimo.com/view/1144/1144575-virtual_boy.pdf)

`tools/check.sh` boots an authored cartridge from reset. It writes a
distinct nonzero value to each bank, reads them all back, clears bank 1
and verifies all four again. That guest uses halfword access; the device
test covers byte and word access in bank 0. A second run redirects the
clear to the next halfword. The guest must halt at the failed comparison
before writing the pass signature. The device test also checks both ends
of each bank, neighboring framebuffers and refused accesses.

## Replay the pinned demo

Use the [VIP world table replay procedure](vip-store.md#replay-the-pinned-demo)
with the clean v0.5 revision `17a136951a8b332b2a955b2b5ff13a9b2e2a043e` in
place of the v0.3 revision. The procedure checks the cartridge digest and
builds the same probe against the baseline and current source. Each run
starts from normal reset and is bounded by 4,000,000 guest clocks and a
five-second process watchdog.

| Core | First unmapped halfword store | PC | Instruction | Guest clocks |
| --- | --- | --- | --- | --- |
| v0.5 | `0000e000` ← `0000` (character RAM bank 1) | `07000062` | `d404 0000` | 492,658 |
| With all four direct banks | `0005f842` ← `0001` (XPCTRL) | `07000094` | `d483 0042` | 787,586 |

To inspect the baseline after `cl_run`, check that r4 holds `0000e000`
and r0 is zero. The corrected stop uses r3=`0005f800` plus displacement
`0042` and the low halfword of r4=`0001`. VIP display control reads zero
at both stops.

To observe retirement on the corrected core, split the probe's
`cl_run` call into 492,658 clocks and the remaining 3,507,342 clocks,
under the same watchdog. At the split, expect `CL_RUN_BUDGET`,
PC `07000066` and a successful aligned halfword read of zero at
`0000e000`. After resuming, expect the same XPCTRL stop as in the
uninterrupted run. This establishes guest progress beyond the startup
clear loop, before display setup.
