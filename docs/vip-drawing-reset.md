# VIP idle drawing reset

An aligned halfword `0x0001` write to XPCTRL at `0x0005f842` clears
TIMEERR, XPEND and SBHIT in both INTENB and INTPND. The other interrupt
bits retain their values. A zero write leaves the existing idle state
alone. The shared core accepts these two command values and keeps the
register write-only.

Nintendo describes the write on scan page 106, lists the three cleared
bits in the reset table on page 114, and repeats them in the reset
status table on page 130. The surrounding prose names TIMEERR and XPEND.
The register tables and the Sacred Tech Scroll also identify SBHIT.
Page 106 describes a short busy interval after the strobe. The current
implementation covers the interrupt effects in the idle drawing model.
XPSTTS, transient busy timing, drawing enable and rendering require
separate verification.
[Nintendo Virtual Boy Development Manual, Revision C](https://cdn3.guidessimo.com/view/1144/1144575-virtual_boy.pdf) ·
[Sacred Tech Scroll](https://files.virtual-boy.com/download/978651/stsvb.html#vip)

`tools/check.sh` runs an original cartridge from normal reset. It
checks a seed of drawing and display interrupt enables before the
store and verifies that only display enables survive. A control writes
zero to the same register and reaches the failed guest comparison. The
device test covers pending flags the guest cannot generate, refused
accesses and handling of the low halfword of the input value.

## Replay the pinned demo

Follow the [pinned replay procedure](vip-store.md#replay-the-pinned-demo)
with clean v0.6 revision `d2004fd34f1af73f377f502342a10a2a39278d97` as
the baseline. It verifies the original author's cartridge digest and
uses normal reset, 4,000,000 guest clocks and a five-second host alarm.

| Core | First unmapped halfword store | PC | Instruction | Guest clocks |
| --- | --- | --- | --- | --- |
| v0.6 | `0005f842` ← `0001` (XPCTRL) | `07000094` | `d483 0042` | 787,586 |
| With the drawing reset | `0005f82a` ← `0000` (REST) | `0700009c` | `d403 002a` | 787,592 |

Both stores use base r3=`0005f800`. On the corrected core, split the
probe's `cl_run` into 787,585 clocks, one clock, and the remaining
3,212,414 clocks under the same alarm. The first two results should be
`CL_RUN_BUDGET`, with PC moving from `07000094` to `07000098`.
Continuing reaches the same REST write as the uninterrupted run.
Display control reads zero at the stop. Nintendo identifies REST on
scan page 116. This is a startup boundary before display setup.
