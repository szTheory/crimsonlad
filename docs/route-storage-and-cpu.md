# Storage, idle registers and CPU instructions

This records what the shared core accepts and refuses for column table and
VRAM storage, idle hardware registers and four CPU instructions. A refused
access or value stops the guest and keeps the faulting PC until reset.

## Storage and bus

| Target | Accepted | Refused |
| --- | --- | --- |
| Column table, `0x0003dc00`–`0x0003dfff` | aligned halfword read and write | byte, word, odd address |
| Direct VRAM, below `0x00020000` | aligned byte, halfword and word read and write | unaligned direct device calls |
| Character RAM mirror at `0x00078000` | none | every access |
| ROM region writes | accepted with no effect | none |

The CPU aligns word and halfword addresses before the access. No display
timing reads the column table yet.

## Idle link, timer and sound registers

These are byte writes. No link peer, running timer or second sound channel
is modelled. Reads of these registers are refused.

| Register | Accepted | Refused |
| --- | --- | --- |
| CCR, `0x02000000` | a transfer start with the external clock; other values while nothing is pending | a start with the internal clock; selecting the internal clock while a transfer is pending |
| CCSR, `0x02000004` and CDTR, `0x02000008` | any value | none |
| TCR, `0x02000020` | values with the enable bit clear | values with the enable bit set |
| Sound channels 2 to 6, INT | values with output disabled (bit 7 clear) | values with bit 7 set |
| Sound channels 2 to 6, LRV | zero | any other value |

Timer reload registers and the other registers of sound channels 2 to 6
stay unmapped. Channels 2 to 6 produce no sound.

### Why CCSR accepts any value

CCSR (`0x02000004`) has CC-Int-Inh in bit 7, CC-Int-Lev in bit 4, CC-Sig in
bit 3, CC-Smp (read only) in bit 2, CC-Wr in bit 1 and CC-Rd (read only) in
bit 0. Its interrupt needs more than a write. The Scroll says it "occurs when
a communication operation completes and the `CC-Int-Lev` and `CC-Smp` bits
match", and that CC-Smp is "Automatically configured when communication
operations via CCR complete". With no second unit, CC-Rd and CC-Smp behave as
though the peer had the same CCSR, so a lone guest can choose the sampled
level, but it still needs a completed operation.

Without a peer, only an internal-clock operation completes, and the core
refuses both ways to start one (see CCR above). An external-clock transfer
waits forever. So no CCSR value can raise an interrupt here. Accepting an
internal-clock start would end this argument: CCSR would then need a rule.
This rests on the Scroll alone; no hardware comparison was made.

## CPU instructions

| Instruction | Result and flags | Clocks |
| --- | --- | ---: |
| `SHL reg1, reg2` | shift by the low five bits of reg1; CY is the last bit out, clear for count 0; OV clear | 1 |
| `SAR imm5, reg2` | arithmetic right shift; CY is the last bit out, clear for count 0; OV clear | 1 |
| `MUL reg1, reg2` | signed 64-bit product; r30 takes the high word, then reg2 the low word; S and Z follow the low word; OV is set when the product does not fit in 32 bits; CY unchanged | 13 |
| `LDSR reg2, 5` (PSW) | stores the value masked with `0x000ff3ff` | 8 |
| `LDSR reg2, 24` (CHCW) | clear and enable bits are accepted and keep no state | 8 |

Cache dump and restore requests (CHCW bits `0x30`) and every other system
register ID report an unsupported opcode after the 8 clocks.
`tools/check.sh` checks these rows in [tests/cpu.c](../tests/cpu.c),
including two deliberately wrong expectations that the checker must reject.

## Sources

- [NEC V810 Family architecture manual](https://files.virtual-boy.com/download/978644/u10082ej1v0um00.pdf):
  instruction operation, flags, system registers and clock counts except
  `LDSR`.
- [Nintendo Virtual Boy Development Manual](https://cdn3.guidessimo.com/view/1144/1144575-virtual_boy.pdf):
  memory map, column table, link, timer and sound registers.
- [Virtual Boy Sacred Tech Scroll](https://files.virtual-boy.com/download/978651/stsvb.html):
  register bits, link behavior and CPU clock counts.

## Inferences and limits

- Direct VRAM is modelled only as aligned access below `0x00020000`. The
  character RAM mirror at `0x00078000` is refused.
- Ignoring ROM region writes is an inference. The references do not describe
  them.
- `MUL` with reg2 = r0 reads zero. Writing r30 and setting flags from that
  zero product is an assumption.
- The `LDSR` clock count rests on the Sacred Tech Scroll alone.
- The PSW address-trap bit is stored as documented. No address trap is
  modelled.
- PSW can enable interrupts, but no interrupt is delivered. An enabled,
  unmasked pending one stops the guest. Display and drawing status timing is
  recorded in [display-timing.md](display-timing.md).
- Refused register values report the existing unmapped bus stop.
- The evidence is authored guests and tests of the shared source. No
  installed package, frontend or hardware was observed.
