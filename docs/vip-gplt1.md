# VIP background palette 1

The shared VIP supports aligned halfword reads and writes at
`0x0005f862` while idle. Bits 3:2, 5:4 and 7:6 contain the mappings for
character pixel codes 1, 2 and 3. Test explicitly written values with mask
`0x00fc` because the remaining bits are undefined on hardware.
[Nintendo Development Manual, Revision C §12.2](https://cdn3.guidessimo.com/view/1144/1144575-virtual_boy.pdf#page=90) ·
[Virtual Boy Sacred Tech Scroll](https://files.virtual-boy.com/download/978651/stsvb.html#vip_palettes)

Run `tools/check.sh` for the [original reset guest](../tests/devices.c).
It writes distinct GPLT0 and GPLT1 values, checks both, then clears GPLT1
and checks both again. The same check verifies that interrupt enable,
interrupt pending and display control retain their expected values.

To reproduce the negative control, extract revision
`b9e62a93076020473b8fc81e862835c0479cab5c` with `git archive` into a
temporary directory. In its `src/devices.c`, make the `VIP_GPLT1` write
case return `true` immediately when `(value & 0xffffu) == 0`. Build the
device witness with the same inputs as that revision's `tools/check.sh`.
The zero store retires, then the guest halts at the failed comparison at
`fffffc50` with stale masked readback `00000078`.

## Replay the pinned demo

Follow the [pinned replay
procedure](vip-store.md#replay-the-pinned-demo) with clean v0.9 revision
`cadcee2e0a975828c6b71b05a882876f86559b08` as the baseline. For the
corrected core and probe, use revision
`b9e62a93076020473b8fc81e862835c0479cab5c` extracted with `git archive`
in place of the current source. Use the same digest, normal reset,
4,000,000 guest-clock budget and five-second watchdog for each run.

| Core | First unmapped halfword store | PC | Instruction | Guest clocks |
| --- | --- | --- | --- | ---: |
| v0.9 | `0005f862` ← `00e4` (GPLT1) | `070000c0` | `d483 0062` | 787,611 |
| With GPLT1 support | `0005f864` ← `00e4` (GPLT2) | `070000c4` | `d483 0064` | 787,614 |

Both stops used base r3=`0005f800`, source r4=`000000e4` and display
control zero. For the split run, add `#include <assert.h>` in a temporary
copy of the probe. Build with assertions enabled and replace the single
`cl_run` call with the following sequence under the same watchdog.

```c
uint32_t palette;
assert(cl_run(&machine, 787610) == CL_RUN_BUDGET);
assert(machine.cpu.pc == 0x070000c0 && machine.cpu.cycles_left == 1);
assert(machine.cpu.instruction == 0xd483 && machine.cpu.operand == 0x0062);
assert(machine.cpu.regs[3] == 0x0005f800 && machine.cpu.regs[4] == 0x00e4);
assert(machine.devices.vip.control == 0);
assert(cl_run(&machine, 1) == CL_RUN_BUDGET);
assert(machine.cpu.pc == 0x070000c4 && machine.clock == 787611);
assert(machine.cpu.cycles_left == 0);
assert(cl_devices_read(&machine.devices, 0x5f862, 2, &palette));
assert((palette & 0x00fc) == 0x00e4);
const cl_run_result stop = cl_run(&machine, GUEST_BUDGET - 787611);
```

The split confirms GPLT1 retirement and masked readback. Both corrected
runs reached the same GPLT2 store before display setup.
