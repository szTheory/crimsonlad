# VIP background palette 0

An aligned CPU halfword access to `0x0005f860` reads or writes GPLT0 in
the shared VIP. Bits 3:2, 5:4 and 7:6 map character pixel codes 1, 2
and 3 to framebuffer pixel values. Nintendo marks the remaining bits
indeterminate on read. The model stores the defined fields, and tests
compare explicitly initialized values with mask `0x00fc`. This slice
covers idle halfword I/O. Other widths, physical power-on values and
palette application during drawing are outside its scope.
[Nintendo Revision C §12.1](https://cdn3.guidessimo.com/view/1144/1144575-virtual_boy.pdf#page=90) ·
[Sacred Tech Scroll](https://files.virtual-boy.com/download/978651/stsvb.html#vip_palettes)

Run `tools/check.sh` for the [original guest
witness](../tests/devices.c). It starts at the normal reset vector and
compares two different mappings before overwriting the second with zero.
The device assertions check that interrupt enable remains at its seeded
value and display control and interrupt pending stay clear. To reproduce
the negative control in a temporary copy of `src/devices.c`, make the
GPLT0 write case return `true` immediately for a zero input. The store
retires and the witness reports the zero comparison failure at
`fffffc50` with stale masked readback `00000018`. The write case exists
in revision `cadcee2e0a975828c6b71b05a882876f86559b08`; extract it with
`git archive` and make the temporary copy there.

## Replay the pinned demo

Follow the [pinned replay
procedure](vip-store.md#replay-the-pinned-demo), using clean v0.8
revision `a7a548ebbce30b006698702754c13aa518ec7dd5` in place of v0.3.
For the corrected core and probe, use revision
`cadcee2e0a975828c6b71b05a882876f86559b08` extracted with `git archive`
in place of the current source. The same digest, normal reset, 4,000,000
guest-clock budget and five-second watchdog apply to each replay.

| Core | First unmapped store | PC | Instruction | Guest clocks |
| --- | --- | --- | --- | ---: |
| v0.8 | `0005f860` ← `00e4` (GPLT0) | `070000bc` | `d483 0060` | 787,608 |
| With GPLT0 support | `0005f862` ← `00e4` (GPLT1) | `070000c0` | `d483 0062` | 787,611 |

In both cases, the instruction uses base r3=`0005f800` and source
r4=`000000e4`. Display control was zero at both stops. For the split
replay, build a temporary copy of the probe with assertions enabled,
include `<assert.h>`, and replace its single `cl_run` call with this
sequence under the same watchdog.

```c
uint32_t palette;
assert(cl_run(&machine, 787607) == CL_RUN_BUDGET);
assert(machine.cpu.pc == 0x070000bc && machine.cpu.cycles_left == 1);
assert(machine.cpu.instruction == 0xd483 && machine.cpu.operand == 0x0060);
assert(machine.cpu.regs[3] == 0x0005f800 && machine.cpu.regs[4] == 0x00e4);
assert(cl_run(&machine, 1) == CL_RUN_BUDGET);
assert(machine.cpu.pc == 0x070000c0 && machine.clock == 787608);
assert(machine.cpu.cycles_left == 0);
assert(cl_devices_read(&machine.devices, 0x5f860, 2, &palette));
assert((palette & 0x00fc) == 0x00e4);
const cl_run_result stop = cl_run(&machine, GUEST_BUDGET - 787608);
```

The split confirms the original store retired and readback held its
mapping. Both corrected runs then stopped at GPLT1 before display setup.
