# Display and drawing timing

This records the display timing model of the shared core. Times are guest
clocks at 20 MHz, counted from a display frame boundary. **Sourced** means a
reference states the value. **Chosen** means the references do not, and the
model picks one. A nominal or approximate source value does not fix an edge.

The frame period is 400,000 guest clocks, which is 20 ms or 50 Hz. The
earlier value of 397,824 had no recorded source.

| Value | Model | Label | Basis |
| --- | --- | --- | --- |
| Display frame | 400,000 | Sourced | 20 ms, 50 Hz. Scroll "Frame Types"; manual 5-3-1 |
| First boundary after reset | 400,000 | Chosen | servo phase is not specified |
| SCANRDY | set from the first boundary, then stays set | Chosen | the time to stable mirrors is unknown |
| FCLK high | 0 to 200,000 | Sourced, nominal | Scroll: 10 ms. The manual figures 5-3-1 and 5-21-1 draw it differently |
| Left eye busy, then LFBEND | 60,000 to 160,000 | Sourced, nominal; edges chosen | Scroll: 3 to 8 ms |
| Right eye busy, then RFBEND | 260,000 to 360,000 | Sourced, nominal; edges chosen | Scroll: 13 to 18 ms |
| Drawing busy | 0 to 56,000 of a game frame | Sourced, approximate; edges chosen | Scroll: about 2.8 ms to erase only |
| Drawing start | at the game-frame boundary | Sourced; zero latency chosen | manual 5-20 and 5-21 |
| Game frame length | FRMCYC + 1 display frames | Sourced; phase of the first chosen | manual 5-22; Scroll "FRMCYC" |
| DISP and SYNCE take effect | latched at the boundary | Sourced | manual 5-18-1: valid from the next FCLK rising edge |
| DPSTTS reads a new control value | at once | Chosen | |
| Clear of the drawn buffer | when drawing ends | Chosen | hardware writes it progressively |
| Picture published | at the boundary | Chosen | hardware scans during the busy windows |
| First drawn buffer | FB1, with FB0 shown after reset | Chosen | the Scroll notes it as unknown |
| New BKCOL in rows 0 to 7 | one drawing late | Sourced | Scroll only |
| XPRST and XPEN in one write | XPRST wins | Chosen | |
| Busy time after XPRST while idle | none | Chosen | the manual describes 20 to 30 clocks |

## What gates what

FCLK, frame start, game start and drawing run regardless of DISP and SYNCE.
Drawing needs XPEN. The eye busy bits, LFBEND, RFBEND and the picture need
both DISP and SYNCE, latched at the boundary. With either clear at that
point, the picture is black for that frame.

## Where the references disagree or are silent

- The manual describes FB0 and FB1 alternating each game frame without
  naming XPEN. No swap without XPEN is an inference, and the bundled
  diagnostic depends on it.
- The manual latches FRAMESTART and GAMESTART on the FCLK and GCLK rising
  edges. The Scroll's wording, that the display and drawing procedures have
  begun, could suggest that they need the display enabled. The model follows
  the manual.
- No source says when within a game frame the buffers swap or are cleared.

## Limits

- Worlds are not rendered. A world that would show stops the guest.
- SBHIT, SBCOUNT, SBOUT, TIMEERR and drawing overrun are not modelled.
- Interrupts are not delivered. An enabled, unmasked pending interrupt stops
  the guest.
- Tests check the order of the display states, not the edges of the busy
  windows.
- The frontend option that averages the two displayed buffers blends moving
  content into two dim positions. The clear leaves no trail in the raw
  buffers only.
- Whether a program that draws into one buffer looks steady on hardware has
  not been observed.
- The evidence is authored guests and tests. No hardware comparison was made.

## Sources

- Nintendo Virtual Boy Development Manual, sections 5-3, 5-17 to 5-22.
- [Virtual Boy Sacred Tech Scroll](https://files.virtual-boy.com/download/978651/stsvb.html#vip):
  display and drawing procedures, VIP registers and frame types.
