# Checking the board in JLCPCB (revision B)

**The first revision B boards have been built, and every feature of the board has been checked on them** ([README](../README.md#status)).
This page was written before that order. Its notes and the open items in [TODO.md](TODO.md#before-ordering-again) still apply to the next
order, and `checks.release` is still off.

## Files

`export jlc` writes three files to `pcb/export/jlc/`. The owner committed them on 2026-12-01. They were made again the same day, after U1 and
U8 got new footprints and the board was re-routed: the CPL is the same byte for byte, the BOM differs only in those two footprint names, and
the Gerbers have the new copper. To make them again, run this from `C:\Projects\AI_Design\kicad_builder`, then run `check`:

```powershell
.venv\Scripts\python.exe -m kicad_builder C:\Projects\AI_Design\nerf_board export erc drc netlist bom jlc
```

| File | Upload as | Contents (2026-12-01) |
|---|---|---|
| `nerf_board_gerbers.zip` | Gerber file | 11 layers (4 of them copper), 2 drill files and 2 drill maps. The outline measures 20.0 x 30.0 mm |
| `nerf_board_bom_jlc.csv` | BOM | 40 different parts, 24 of them extended |
| `nerf_board_cpl_jlc.csv` | CPL (placement) | 83 parts |

## Settings

| Setting | Choose |
|---|---|
| Layers, thickness, outer copper | 4 layers, 1.6 mm, 1 oz |
| Surface finish | ENIG (recommended) |
| Assembly | **Standard, both sides** |
| Confirm production file, and confirm parts placement | Yes, if offered |

**Ask JLC how the board will be held.** On 2026-11-29, Standard assembly needed at least 70 x 70 mm, counting any panel, and JLC asked
for 2.5 mm between parts and the edge. This board is smaller, and many of its parts are closer than that:

- The module (U4) sticks out 6 mm past the top edge. USB-C (J1) sticks out 0.5 mm past the bottom edge, and the buttons 0.6 mm.
- J2 to J6 are **0.14 mm** inside the left and right edges. Keep rails, tabs and V-cuts away from all of these.

## Placement preview

Check every part on both sides. JLC's parts can have a different zero angle or centre from KiCad's, and the corrections are in `board.yaml`
(`export.jlc_corrections`).

**The owner checked the preview on 2026-11-30. D1, D2 and U7 were turned 180 degrees, and every other part looked right.** Both corrections are now in `board.yaml` (C82467 for D1 and
D2, and C919459 for U7), and the CPL was made again. **Do not also turn them by hand with the new CPL,** or they will be backwards again.
The new CPL has not been checked in the preview yet. Check that these three are right without any turning:

| Part | Side | What to check |
|---|---|---|
| **D1** | Top | BAT54CW: the side with one pin must match its pads. It is part of the power latch |
| **D2** | Bottom | The same part and check as D1 |
| **U7**, boost converter | Bottom | Pin 1 |

The tables below are for checking a new order. **These parts were not compared,** because EasyEDA refused more requests (HTTP 403) on
2026-11-30. They looked right in the preview:

| Part | Side | What to check |
|---|---|---|
| **SW1 and SW2**, buttons | Bottom | Plungers face off the bottom edge |
| L1, and D4 to D7 | Bottom | Lined up with their pads. They work either way round |

**And check these:**

| Part | Side | What to check |
|---|---|---|
| **J2, battery** | Bottom | Cable side faces the edge. Which end is pin 1 was checked against Molex's drawing |
| **J6, LED** | Bottom | Cable side faces the edge. Its 90 degree turn is new |
| J3, J4 and J5 | Bottom | Cable side faces the edge |
| **U1, USB protection** | Top | Pin 1. **Backwards, it would swap USB power and ground.** Its 180 degree turn is new |
| U8, level shifter | Bottom | Pin 1. Its 180 degree turn is new |
| Q2 | Top | The side with one pin. Its -90 degree turn is new |
| U2, charger, U3, regulator, and U6, amplifier | Bottom | Pin 1. Not compared again: revision A's results were used, for the same parts and footprints |
| U5, motion sensor | Bottom | Pin 1. Its pads cannot be seen after soldering |
| Q1 | Bottom | The side with one pin |
| **D3, status LED** | Top | **Cathode (-) on pad 1, the ground pad.** JLC numbers its pads the other way round, so it was matched by name |
| J1, USB-C | Top | Opening faces off the board, with its four legs in their slots. Its position comes from the legs. Its contacts differ from JLC's by about 0.15 mm |
| U4, module | Top | Antenna past the top edge, with the pads lined up |

The 0402 capacitors C5 and C11 were not compared either. They have no polarity, and all the other 0402 parts need no correction.

- **Evidence:** JLC's footprints were placed using the finished files for 68 of the 83 parts. Every numbered pad that was compared landed
  on the right one. J1's pads and the connectors' solder tabs are numbered differently, so they were left out. Pin names were compared too for
  Q1, Q2, U1, U5 and U8, and they match. The same method gave the four of revision A's corrections that could be checked again.
- **The angles on the back are not proven,** because JLC does not say how it measures them. **If every back part is wrong in the same way,
  the rule is probably wrong.** Fix it in `kicad_builder/kicad_builder/jlc_cpl.py`, not by turning the parts by hand.
- **If one part is wrong,** note its reference and how far it needs to turn, seen from its own side. Put that in `board.yaml`, run `export jlc` and
  `check`, and upload the new CPL.

## Stock

All 40 parts were in stock on 2026-11-30. **The charger (C54313, BQ24074) is falling fast:** 1,620 on 2026-11-29, then 533. The next
lowest was the BAT54CW (C82467), with 1,053. Check both again before ordering.
