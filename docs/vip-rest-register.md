# VIP REST duration register

An aligned CPU halfword write to `0x0005f82a` sets the VIP REST duration
to bits 7–0 of the payload. The shared device stores that byte separately
from BRTA, BRTB and BRTC. Nintendo lists the writable field in §23.4
(scan page 116) and describes the timing in 50 ns units in §23.5. The
Sacred Tech Scroll gives 5 ns units and describes low-byte readback.
Published measurements show readback on one unit during tests of the
DPRST strobe. This slice verifies explicit writes at the device boundary.
Guest readback, power-on values and LED timing are outside its scope.
[Nintendo Revision C](https://cdn3.guidessimo.com/view/1144/1144575-virtual_boy.pdf#page=116) ·
[Sacred Tech Scroll](https://files.virtual-boy.com/download/978651/stsvb.html#vip) ·
[Hardware measurements](https://www.virtual-boy.com/forums/t/dprst-demystified/)

The original cartridge in [the source gate](../tests/devices.c) sets three
different brightness values, writes `ab95` to REST and then writes zero.
The device assertions check the resulting `95` and `00` and all three
brightness values. A disposable mutation that accepts the zero store
while retaining `95` fails the zero-duration assertion after retirement.

## Replay the pinned demo

Follow the [pinned replay procedure](vip-store.md#replay-the-pinned-demo)
with clean v0.7 revision `38777f5775b48f9aaf5ef7de66c903cfd15e2324`
as the baseline. Both versions use normal reset, at most 4,000,000 guest
clocks and a five-second host alarm.

| Core | First unmapped halfword store | PC | Instruction | Guest clocks |
| --- | --- | --- | --- | ---: |
| v0.7 | `0005f82a` ← `0000` (REST) | `0700009c` | `d403 002a` | 787,592 |
| With REST write support | `0005f860` ← `00e4` (GPLT0) | `070000bc` | `d483 0060` | 787,608 |

Both stores use base r3=`0005f800`. The REST source is r0=0, and the
GPLT0 source is r4=`000000e4`. Inspect the registers and
`machine.devices.vip.control` at the stop. Display control was zero in
both versions. The palette address is identified in the VIP register map.
[Sacred Tech Scroll VIP register map](https://files.virtual-boy.com/download/978651/stsvb.html#vip)

To verify retirement with a temporary copy of the existing probe, replace
its single `cl_run` call with the following sequence under the same alarm.
Include `<assert.h>` and build with assertions enabled.

```c
assert(cl_run(&machine, 787591) == CL_RUN_BUDGET);
assert(machine.cpu.pc == 0x0700009c);
assert(cl_run(&machine, 1) == CL_RUN_BUDGET);
assert(machine.cpu.pc == 0x070000a0);
const cl_run_result stop = cl_run(&machine, GUEST_BUDGET - 787592);
```

The split and uninterrupted runs reach the same GPLT0 store before
display setup.
