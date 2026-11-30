# Ordering from JLCPCB

> **Revision A (30 x 46 mm), kept as it was on 2026-11-29.** Its files are on the branch `order-files-rev-a`. For the current board, see [STATUS.md](../STATUS.md).

Files made 2026-11-29. **Step 4, the placement preview, must pass before you pay.**

## Before ordering

These need the owner. The automatic checks cannot cover them.

- [ ] **Review the layout** ([floor-plan.md](floor-plan.md), "For the owner to check"): the battery and thermistor connectors
  swapped places, and so did BOOT and RESET. The board and parts are about 10.5 mm thick. There is only one mounting hole. LED1's connector is
  3 mm below the antenna edge.
- [ ] **Print the board at 1:1** and try real plugs, including the space between them.
- [ ] **Accept the USB-C pads or change them.** KiCad's pads are in use. Its front leg slots (1.2 mm) are the same length as
  those in JLC's own footprint for this part, and its rear slots (1.7 mm) are longer than JLC's (1.5 mm). HRO's drawing has
  1.4 mm front slots.
- [ ] **Choose the battery pack and check it** against the fuse, the charge current and the charge timer
  (part-selection.md, 3.13 and 3.15). This does not have to hold up a prototype order, but R9 or R11 might need to change.

Two tests have not been simulated: the VSYS dip under a sudden load, and switching on the LEDs. Both can be measured on
the prototype ([TODO.md](TODO.md)).

## Files

All three are in `pcb/export/jlc/`:

| File | Upload as | Contents |
|---|---|---|
| `nerf_board_gerbers.zip` | Gerber file | 11 layers, including 4 copper layers, plus 2 drill files and 2 drill maps |
| `nerf_board_bom_jlc.csv` | BOM | 40 different parts |
| `nerf_board_cpl_jlc.csv` | CPL (placement) | 103 parts: 58 on the top and 45 on the bottom |

TH1 (the optional thermistor) is in neither list. Leave it unfitted (part-selection.md, 3.12).

**If anything changes,** run `export jlc` and then `check` again. Never upload files that are older than the board.

## Order settings

| Setting | Choose | Why |
|---|---|---|
| Layers | 4 | In1 is ground. In2 has 3V3, VLED and VSYS |
| Size | 30 x 46 mm | Measured from the Gerbers |
| Thickness | 1.6 mm | The USB-C legs were checked for 1.6 mm |
| Outer copper | 1 oz | The design assumes it |
| Surface finish | ENIG (recommended) | Flatter pads for the 0.5 mm pitch chips. JLC's pages that were read do not require it |
| Assembly | **Standard, both sides** | Economic assembly covers only one side |
| Edge rails, fiducials and tooling holes | Added by JLC | See step 3 |
| Confirm production file | Yes, if offered | So you can check the rails |
| Confirm parts placement | Yes, if offered | So you can check JLC's placement before assembly |

Smallest holes: 0.2 mm, 20 of them (thermal vias). Check whether the quote charges extra for them. Those under U2 and U6 are in
their solder pads. Ask JLC whether they should be filled, because solder can flow into open holes.

## Steps

1. Upload the Gerbers and check JLC's view: 4 copper layers, four rounded corners and the M2 hole. One free viewer
   (gerbonara) drew one corner as a straight cut. That was the viewer's mistake: the Gerber has four 2 mm arcs.
2. Choose the settings above, then upload the BOM and placement file. Check that all 40 BOM lines match a part and are in stock. **When checked on
   2026-11-29, all were in stock.** The lowest stocks were the fuse (C187599, 1,595) and the charger (C54313, 1,637).
3. **Ask JLC how the board will be held, before paying:**
   - Standard assembly needs at least **70 x 70 mm,** counting any panel, with edge rails. This board is 30 x 46 mm. JLC's terms say that
     for smaller boards it chooses how to make the rails, for example with mouse bites. They do not say who adds them.
   - The terms ask for **at least 2.5 mm** from each part's body to the board edge. Most connectors, the buttons and the module do not meet this.
   - The module sticks out about 6 mm past the antenna edge, and USB-C 0.5 mm past the opposite edge. The buttons also
     reach past that edge. Most side connectors are level with the long edges. **Rails and tabs must stay clear of all of these.**

   A message you can send:

   > This 30 x 46 mm board has parts on both sides, so it needs Standard assembly. Please confirm you can add rails. The ESP32
   > module (U4) overhangs the top edge by 6 mm. The USB-C connector (J1) overhangs the bottom edge by 0.5 mm, and the buttons
   > (SW1, SW2) also extend past it. Connectors J3 to J11 are level with the left and right edges, and J2 is close to the
   > left edge (all as seen from the top). These parts are closer to the edge than 2.5 mm on purpose. Can you assemble
   > the board like this, and where will the rails and tabs go? Please keep them clear of these parts.

4. **Check every part in the placement preview, on both sides.** See below. **Do not pay if any are wrong.**

## Placement preview

JLC's parts can have a different zero angle or centre from KiCad's. The corrections are in `board.yaml`
(`export.jlc_corrections`). They come from comparing each footprint's pads, legs, pegs and pin names with JLC's footprint.

- **Evidence:** the same method gave all three of the rc_usb board's corrections, which were found in JLC's preview.
  As a separate check, each non-passive part's JLC footprint was placed using the finished files. Every pad landed on the right
  one, on both sides. For resistors, capacitors and the fuse, the position and axis were checked instead.
- **Not proven: the angles on the back.** JLC does not say how it measures them. The files use 180 degrees minus KiCad's
  angle, as the kicad-jlcpcb-tools plugin does. KiBot's developers say JLC has changed this at least three times.
  **If every back part is wrong in the same way, the rule is probably wrong.** Do not turn the parts by hand: fix the rule
  in `kicad_builder/kicad_builder/jlc_cpl.py` and export again.

Check these first. Pin 1 must match the silkscreen triangle, where there is one:

| Part | Side | What to check |
|---|---|---|
| U5, IMU | Bottom | Pin 1. Its pads cannot be seen after soldering |
| U6, amplifier | Bottom | Pin 1 |
| U8, U9, U10, LED buffers | Bottom | Pin 1. The side with two pins must match |
| U1, USB protection | Bottom | Pin 1. Backwards swaps ground and USB power. JLC does not name its pins, so only the pin numbers were compared |
| J1, USB-C | Bottom | Opening faces off the board, with its four legs in their slots |
| J2, battery | Bottom | Opening faces the edge. **Its two contacts must be on the pads marked + and -** |
| J3 to J11 | Bottom | Openings face the edge |
| U2, charger | Top | Pin 1 |
| U3, regulator, and U7, LED switch | Top | Pin 1 |
| U4, module | Top | Antenna past the top edge, with the pads lined up |
| Q1, Q2, D2, D3 | Top | The side with one pin must match. Some of their pads are up to 0.3 mm from JLC's, because the shapes differ |
| D4, status LED | Top | **Cathode (-) on the pad connected to ground, pad 1.** JLC numbers its pads the other way round, so this one was set by pin name |
| SW1, SW2 | Top | Plungers face off the board, with the pegs in their holes |

D1 and D5 to D11 are bidirectional, so they work either way round. So do the resistors, capacitors and fuse.

**If a part is wrong,** add or change its entry in `board.yaml` (`rotate` is counter-clockwise, as seen from the part's own
side). Then run `export jlc`, run `check`, upload the new CPL and look again.

## Before connecting a battery

Check each new type of battery with a meter: **there is no reverse-battery protection.** Then follow the safety list in
[TODO.md](TODO.md).
