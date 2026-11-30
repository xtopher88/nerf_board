# Floor plan: placement from the board edges

> **Revision A (30 x 46 mm), kept as it was on 2026-11-29.** Its files are on the branch `order-files-rev-a`. For the current board, see [STATUS.md](../STATUS.md).

The board edges decide the placement. Everything on an edge is an **anchor** in `board.yaml`. `kicad_builder` places the
rest around the anchors.

**State on 2026-11-29: second placement, 30 x 46 mm, routed. Not yet accepted by the owner.** All the connectors are on the
back, and there is one mounting hole. The first placement (30 x 66 mm, connectors on the front, two holes) is in git commit
134e01d. Directions here are **as seen from the front**, as in `board.yaml`. From the back, left and right swap.

## Edges

| Edge | What goes there |
|---|---|
| 1 (USB end) | USB-C on the back, and the right-angle BOOT and RESET buttons on the front |
| 2 (top) | Antenna, kept clear |
| 3 (left) | On the back: LED1, LED2, speaker, battery, thermistor (antenna end first) |
| 4 (right) | On the back: trigger, MODE, AUX1, AUX2, LED3 (antenna end first) |

Which connectors go on each edge is the owner's decision of 2026-11-28, and has not changed. On 2026-11-29 the owner asked to move the connectors to
the back, shorten the board at the same width, and use one hole near the middle. That led to two changes **for the owner
to confirm:**

- **The battery and thermistor connectors swapped places.** In the corner, the battery connector's courtyard would overlap USB-C's
  by 0.4 mm. The two are still next to each other.
- **BOOT and RESET swapped sides.** BOOT is now on the right and RESET on the left, each on the side of its module
  pin, so each track runs up its own edge of the board. Seen from the back, BOOT is still on the left.

The speaker, thermistor and switches use the same 2-pin plug. That is accepted (owner, 2026-11-28): each board is wired
once, tested and left alone.

## Antenna

KiCad's ESP32-S3-WROOM-1 footprint includes a **48 x 21 mm rule area** that bans tracks, vias, pads, copper and parts.
It covers the 6 mm deep antenna, plus 15 mm to each side and beyond the end. This is why its courtyard measures
48 x 41 mm.

**Let the antenna hang past the board edge.** Put the board edge on the line between the antenna and the rest of the
module (footprint y = -6.75 mm).

- The module then sticks out 6 mm, and **the whole rule area is off the board,** so it takes no board space. The first pads
  are about 1.5 mm inside the edge.
- This is the placement Espressif recommends.
- The antenna is exposed, so the prop needs a pocket that protects it without touching or covering it. Keep metal and the
  battery out of the space around it. Aim for 15 mm of clearance (part-selection.md, section 3.9).
- Before ordering, check that JLC can assemble a board with parts past its edge. It may need rails or tabs on the panel.

**In `kicad_builder`:**

- anchor the module with `box: fab`, so its body is used instead of the large courtyard
- list the module, and USB-C if it sticks out, in `checks.overhang_allowed`
- record any courtyard overlap with the module in `checks.courtyard_overlap_allowed`, with the reason. DRC may also report
  it, because the stock courtyard reaches 15 mm to each side of the module, up to the board edge.

## USB edge

| Item | KiCad courtyard | Side |
|---|---:|---|
| USB-C (HRO TYPE-C-31-M-12) | 10.7 mm wide, 9.5 mm deep | Back |
| Each button (Alps SKRTLAE010) | 5.7 mm wide, 4.4 mm deep | Front |

- The buttons and USB-C are now on opposite sides. Check that the BOOT and RESET buttons can be reached with a real cable plugged in.
- **Each button has two unplated peg holes, 1.8 mm from the edge.** They also block the back, so the lowest connector on each side
  starts 2.8 mm above the edge.
- The USB-C legs go through the board. On the front, only the two rear legs get in the way, so the LED3 supply runs between
  the front and rear pairs.
- JP1 must be closed for the buttons to work (part-selection.md, section 3.14).

## Side edges

| Connector | Space along the edge | Source |
|---|---:|---|
| Battery, PH 2-pin | 9.25 mm (10.25 mm deep) | KiCad courtyard |
| Micro-Lock Plus, 2-pin | 6.91 mm (body 5.75 mm) | Courtyard of our footprint, drawn from Molex drawing 5055670000-SD rev D3 |
| Micro-Lock Plus, 3-pin | 8.15 mm (body 7.0 mm) | Same |

The Micro-Lock mating faces are flush with the board edge. A mated plug sticks out about 3.2 mm, before its wires.
The courtyards are about 0.2 mm apart on the left and 0.6 mm on the right. **Check that you can grip and release each
plug** with a printed board and real plugs.

## Second placement

| | |
|---|---|
| Board | **30 x 46 mm** (was 66 mm), plus 6 mm for the antenna. 1.6 mm thick, 4 layers |
| Thickness with parts | **About 10.5 mm** (was about 7.1 mm): 5.5 mm on the back (J2), the board, and 3.4 mm on the front (buttons) |
| Back | All 11 connectors with their ESD diodes, USB ESD chip (U1), USB resistors, the 3 LED buffers, the amplifier and the IMU: 45 of the 109 parts |
| Front | The module, buttons, charger, fuse, LED switch, latch, LDO, bulk capacitors and test pads |
| Mounting | **One M2 hole** (2.2 mm, not plated) at x 0, z -2: on the centre line, 2 mm towards USB from the middle |

**What sets the length:** the connectors on the left edge. They take 40.2 mm, plus 2.8 mm at the USB end for the button
pegs. The other 3.0 mm is at the antenna end. With the connectors in these groups, **43.6 mm is the shortest they could fit,** and that
would put LED1's connector and its wires 0.6 mm from the antenna edge. 44 mm was not placed or routed.

**One hole does not stop the board turning.** The plugs or a pocket in the prop must do that. Use screw heads no wider than 4 mm,
**on both sides of the board**. A rule area (`SCREW_H_MID`) keeps tracks and vias 2.25 mm from the hole's centre, and it is in the real board.

**The IMU (U5) moved to the back, under the module.** It is 10 mm from the hole, and away from the buttons and connectors.
**Flipping it changes its axis directions,** so firmware must map them for this board. It is also close to the module's heat,
which has not been measured.

**Assembly needs parts on both sides.** Check JLC's price and process for that. Also check every back-side part's
rotation in JLC's order preview. `kicad_builder` can only correct rotations for the top side.

## Routing

The real board (`pcb/nerf_board.kicad_pcb`) is routed. `build/route/compact46` has the same routed board, with the files it
was made from. It is not in git.

| Check | Result |
|---|---|
| Connections left open | **0** |
| DRC errors, with the board's own rules | **0**. The 4 warnings are silkscreen past the board edge, under the module and USB-C |
| Schematic parity | 0 issues |
| Vias | 68 on signal and power nets, 154 on ground and 3V3. 39 of those are extra ground vias |
| Track length, not counting ground and 3V3 | 681 mm |
| USB D+ and D- | **25.0 and 29.5 mm, all on B.Cu with no vias** (about 50 mm with 2 vias each on the 66 mm board). They are within 0.6 mm of each other for 72 % of their length. The rest is at the connector and where they reach their resistors |
| Nearest track or via edge to the hole's centre | 2.30 mm. A 4 mm screw head needs 2.0 mm |
| Through-holes too close to a pad on the other side | 0 (`tools/route_audit.py`) |

| Layer | Use |
|---|---|
| F.Cu | Parts, signals and the main battery and charger tracks. VLED and ground are poured |
| In1 | Ground only, no tracks |
| In2 | 3V3, with areas cut out for VLED and VSYS |
| B.Cu | Connectors, signals and the USB pair, with ground poured in the gaps |

Narrowest In2 copper on the best single path:

| Path | 46 mm board | 66 mm board |
|---|---:|---:|
| VLED to LED1 and LED2 | 1.77 mm | 1.12 mm |
| VLED to LED3 | 1.59 mm | 1.77 mm |
| VSYS to the amplifier | 1.14 mm | 1.15 mm |
| 3V3 to the module's bulk capacitor | 0.97 mm | 1.36 mm |

VLED is also poured on F.Cu, along the left edge and along the strip to LED3. Tracks break up that pour, so do not count it as the same
width again. The module's 3V3 pin has its own via, so it does not depend on the 0.97 mm path.

**Power layout** (`tools/route_kicad.py`):

- **Battery:** J2 is on the back and the fuse is on the front, joined by four vias. After the fuse, VBAT is all on F.Cu: 1.0 mm
  wide to the charger and 0.8 mm to the LED switch, except for short links to the chips.
- **CHG_OUT** goes straight from the charger's capacitor to Q1 at 0.8 mm, on F.Cu. Its thin branches only feed pull-ups and C5.
- **VSYS** goes from Q1 to the bulk capacitors at 1.0 mm (the first 0.8 mm, at Q1's pin, is 0.6 mm), then to the LDO at 0.4 to 0.6 mm. Four vias feed its In2 area, and two take it
  to the amplifier.
- **VLED** leaves C20 through three vias. Each LED connector's supply pin has two vias.
- **Ground:** the three bulk capacitors share a 1 mm bar with three vias.

**The routing** was made by `tools/maze.py`, not Freerouting. It reroutes each net while shared space gets more expensive, until no two
nets are too close. DRC checks the result. Freerouting had no DRC errors on this board once the fixed copper passed, but none of its runs finished:
**they left 4 to 13 connections open**. With `--maze`, **26 of 96 tries finished**, and each try takes seconds. The complete try with the
least track and fewest vias was kept.

**To route a copy again,** from `C:\Projects\AI_Design\nerf_board` in PowerShell (needs `uv`, which supplies numba):

```powershell
C:\Projects\AI_Design\kicad_builder\.venv\Scripts\python.exe tools\route.py --tag test1 --maze 96
```

This never changes `pcb/`. But it starts from the board in `pcb/`, so **run it on an unrouted board**. To get one, make a copy of the project
folder without its `pcb` lock files, and run `build <copy> --overwrite-copper` with `kicad_builder`. Then run the copy's `tools\route.py`. Do not reuse
`--tag compact46` in this folder, because that would replace the saved result.

**Still open in the routing:**

- **Return paths on the back.** B.Cu signals run over In2, not over the solid ground on In1. The USB pair crosses one gap between
  In2 areas on its way up the board (VSYS to 3V3). The audit also counts the short links at the connector. Full-speed USB should tolerate it, but it
  was not simulated.
- **USB impedance** was not calculated.
- **Heat** was not simulated. The charger, LED switch and Q1 are now closer together.
- A person should review the copper in KiCad before ordering.

## Placement numbers

| | 66 mm | 46 mm |
|---|---:|---:|
| Signal airwires | 924 mm | 626 mm |
| Signal crossings | 137 | 104 |
| MCU escape crossings | 10 | **23** |
| Wrong-side MCU pins | 9 | **12** |
| Worst supply pin to its capacitor, among the parts the metric measures | 2.1 mm | 2.0 mm |

The two MCU numbers are worse because **no MCU pin was changed,** so the firmware's GPIO table is the same. `pinmap --optimize` was not run. It
could improve them, but it would change firmware pins, so it needs the owner's agreement.

## Parts inside the board

| Part or block | Where | Why |
|---|---|---|
| USB ESD and CC resistors | Back, right behind USB-C | Protects the lines on the same layer as the connector, before any via |
| USB series resistors | Back, level with the module's USB pins | Keeps D+ and D- together on one layer. Each then has one via, to the module |
| Battery fuse | Front, just below J2's pins | Before the battery current splits. Four vias join it to J2 |
| BQ24074 charger | Front, near USB-C. Its thermal vias must stay clear of U1's pads on the back | Short IN, BAT and OUT paths. It is also the hottest part |
| TPS2553 and VLED capacitor | Front left | Short battery feed, and close to VLED's In2 area |
| LED buffers | Back, one set behind each LED connector, drawn the same way | Short data lines. ESD is at each connector |
| MAX98357A amplifier | Back, behind the speaker connector | The class-D outputs stay on one layer, with no vias |
| Q1, bulk capacitors and LDO | Front right, in that order | Short VSYS path |
| Latch parts | Around the hole. The USB wake parts are on its left | Low current, so their length matters less |
| MODE, AUX1 and AUX2 filters | Front, on the right | MODE's and AUX1's are beside or just below the module. AUX2's are near its connector |
| IMU | Back, under the module | Away from the hole, buttons and connectors. See "Second placement" |
| Board NTC, TH1 (not fitted) | Front, lower left, near edge 3 | **It cannot touch the cell on this layout:** both sides of the board have parts. Use the external thermistor on J3 |

- **MCU pins:** chosen with `pinmap` for the first placement, and unchanged. The rules are in `mcu.py`.

## For the owner to check

1. Does 30 x 46 mm, plus 6 mm for the antenna, fit the prop? Allow for **about 10.5 mm of thickness**, the plugs and the cable bends.
2. Is one hole enough, and is it in the right place? Something else must stop the board turning.
3. Are the two swaps OK: battery with thermistor, and BOOT with RESET?
4. LED1's connector is 3.0 mm below the antenna edge (it was about 19 mm). Keep its wires away from the antenna, and check the Bluetooth range.
5. Can the plugs be gripped at this spacing? A 1:1 print would show this.
6. How far should the buttons stick out? Their tips are about 0.25 mm past the edge. USB-C is 0.50 mm past it (owner,
   2026-11-28). The battery connector's face is 0.55 mm inside the edge.
