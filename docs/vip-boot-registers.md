# VIP boot registers

The shared VIP stores and reads back these registers with aligned
halfword accesses while idle. Compare only the masked bits.

| Address | Register | Access | Mask |
| --- | --- | --- | --- |
| `0005f848`, `4a`, `4c`, `4e` | SPT0 to SPT3, object group end | read/write | `03ff` |
| `0005f860`, `62`, `64`, `66` | GPLT0 to GPLT3, background palettes | read/write | `00fc` |
| `0005f868`, `6a`, `6c`, `6e` | JPLT0 to JPLT3, object palettes | read/write | `00fc` |
| `0005f870` | BKCOL, background color | read/write | `0003` |

Sources are the Nintendo Development Manual, Revision C, for
[addresses and access](https://cdn3.guidessimo.com/view/1144/1144575-virtual_boy.pdf#page=75),
[object groups](https://cdn3.guidessimo.com/view/1144/1144575-virtual_boy.pdf#page=85),
[palettes](https://cdn3.guidessimo.com/view/1144/1144575-virtual_boy.pdf#page=90) and
[background color](https://cdn3.guidessimo.com/view/1144/1144575-virtual_boy.pdf#page=91),
and the Virtual Boy Sacred Tech Scroll for
[object groups](https://files.virtual-boy.com/download/978651/stsvb.html#vip_worlds_object),
[palettes](https://files.virtual-boy.com/download/978651/stsvb.html#vip_palettes) and
[background color](https://files.virtual-boy.com/download/978651/stsvb.html#vip_background_color).

## Guest witness

Run `tools/check.sh` for the [original reset guest](../tests/devices.c).
It seeds INTENB, BRTA, GPLT0 and GPLT1, writes all eleven other registers,
then compares all eleven. It clears all eleven, compares them with zero
and checks the four sentinels. The device assertions cover the masks,
neighboring addresses, odd addresses and byte and word widths.

The same check runs three controls on patched copies of the guest. Each
must halt at its comparison without the pass signature.

| Control | Patch | Failing comparison | Masked read |
| --- | --- | --- | --- |
| Dropped write | SPT2 store becomes two `MOV r0, r0` | SPT2 value | `0000` |
| Dropped overwrite | GPLT3 zero store becomes two `MOV r0, r0` | GPLT3 zero | `002c` |
| Aliased store | JPLT0 store is redirected to GPLT2 | GPLT2 value | `0040` |

A further one-off mutation, not part of the gate, pointed the object
palette row of the core's block table at the background palette array.
The guest halted at the GPLT2 comparison at `fffffc90` with stale masked
readback `00000098`. To reproduce it, make that edit in a temporary copy
of `src/devices.c` and build the device witness with the same inputs as
`tools/check.sh`.

## Replay the pinned demo

Follow the [pinned replay procedure](vip-store.md#replay-the-pinned-demo)
with clean v0.10 revision `b9e62a93076020473b8fc81e862835c0479cab5c` as
the baseline. Use the same cartridge, normal reset, 4,000,000 guest-clock
budget and five-second watchdog for each run. The corrected core is
revision `8d47b68ac90851bb5b058a4aac139dfde2af1af8`. That procedure
builds the checked-out `src`, so check out each revision before building
it. Later VIP changes move the stop.

| Core | First unmapped halfword store | PC | Instruction | Guest clocks |
| --- | --- | --- | --- | ---: |
| v0.10 | `0005f864` ← `00e4` (GPLT2) | `070000c4` | `d483 0064` | 787,614 |
| With boot registers | `0003dc00` ← `00fe` (column table) | `070007e2` | `d56a 0000` | 1,312,001 |

The baseline used base r3=`0005f800`, source r4=`000000e4` and display
control zero. The corrected stop is classified as an unmapped guest bus
access. It uses base r10 and source r11, with display control zero. The
split and uninterrupted runs of the corrected core reported the same
classification, PC, instruction, operand, clock, address and payload.

The stock probe does not print the address, payload or control. After
`cl_run` returns, inspect them in `machine.cpu.regs` and
`machine.devices.vip`. For the split run, include `<assert.h>` in a
temporary copy of the probe, build with assertions enabled and replace
the single `cl_run` call with this sequence under the same watchdog.

```c
static const struct {
    uint16_t instruction, operand;
    uint32_t source, value, mask;
} stores[] = {
    {0xd483, 0x64, 4, 0xe4, 0x00fc}, {0xd483, 0x66, 4, 0xe4, 0x00fc},
    {0xd483, 0x68, 4, 0xe4, 0x00fc}, {0xd483, 0x6a, 4, 0xe4, 0x00fc},
    {0xd483, 0x6c, 4, 0xe4, 0x00fc}, {0xd483, 0x6e, 4, 0xe4, 0x00fc},
    {0xd403, 0x70, 0, 0, 0x0003},
    {0xd403, 0x4e, 0, 0, 0x03ff}, {0xd403, 0x4c, 0, 0, 0x03ff},
    {0xd403, 0x4a, 0, 0, 0x03ff}, {0xd403, 0x48, 0, 0, 0x03ff}
};
assert(cl_run(&machine, 787613) == CL_RUN_BUDGET);
assert(machine.cpu.pc == 0x070000c4 && machine.cpu.cycles_left == 1);
for (unsigned i = 0; i < 11; ++i) {
    const uint32_t pc = 0x070000c4 + 4u * i;
    while (machine.cpu.cycles_left != 1) {
        assert(cl_run(&machine, 1) == CL_RUN_BUDGET);
        assert(machine.cpu.pc == pc);
    }
    assert(machine.cpu.pc == pc);
    assert(machine.cpu.instruction == stores[i].instruction);
    assert(machine.cpu.operand == stores[i].operand);
    assert(machine.cpu.regs[3] == 0x0005f800);
    assert(machine.cpu.regs[stores[i].source] == stores[i].value);
    assert(machine.devices.vip.control == 0);
    assert(cl_run(&machine, 1) == CL_RUN_BUDGET);
    assert(machine.cpu.pc == pc + 4 && machine.cpu.cycles_left == 0);
    assert(machine.clock == 787614 + 3u * i);
    assert(machine.devices.vip.control == 0);
    uint32_t readback;
    assert(cl_devices_read(&machine.devices, 0x0005f800 + stores[i].operand,
                           2, &readback));
    assert((readback & stores[i].mask) == (stores[i].value & stores[i].mask));
}
const cl_run_result stop =
    cl_run(&machine, GUEST_BUDGET - (uint32_t)machine.clock);
```

All eleven stores retired and read back. Both replay modes also completed
under AddressSanitizer and UndefinedBehaviorSanitizer with the same
output.

## Tested scope

- Revision `8d47b68ac90851bb5b058a4aac139dfde2af1af8`.
- macOS 26.6.2, arm64, Apple clang 21.0.0.
- Shared source only. No installed package, frontend or hardware was
  observed.

## Limits

- Undefined bits are indeterminate on hardware. Reading them as zero is a
  model choice.
- Refusing byte and word access is a scope decision. Hardware reads these
  registers at those widths and accepts word writes; byte writes behave
  [anomalously](https://files.virtual-boy.com/download/978651/stsvb.html#vip_io_registers).
- The drawing-busy window after XPRST is not modeled.
- No power-on values or drawing effects are established.
- The demo writes the same value to every palette, so its replay cannot
  detect aliasing. It writes zero to BKCOL and SPT, which reset state
  already holds. The replay shows retirement and progress only. Register
  independence rests on the authored guest.
