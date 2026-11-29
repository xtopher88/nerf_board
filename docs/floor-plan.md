# Floor plan: placement from the board edges

The board edges decide the placement. Everything on an edge is an **anchor** in `board.yaml`. `kicad_builder` places the
rest around the anchors.

**State on 2026-11-28: first placement done, 30 x 66 mm, not yet accepted by the owner.** It has been trial-routed, not
routed. See [First placement](#first-placement).

## Edges

**Decided 2026-11-28 (owner):**

| Edge | What goes there |
|---|---|
| 1 | USB-C, and the right-angle bootloader buttons (BOOT and RESET) |
| 2 | Antenna, kept clear |
| 3 | Battery, thermistor, speaker and some of the LED outputs |
| 4 | The four switches and the rest of the LED outputs |

**Proposed:**

- **The antenna edge is opposite the USB edge.** That keeps the antenna away from the USB plug and cable.
- **LED1 and LED2 go on the battery edge, and LED3 on the switch edge.** This gives the shortest board:

  | LED outputs on edge 3 / edge 4 | Length needed on edge 3 / edge 4 | Longest edge |
  |---|---:|---:|
  | **2 / 1** | 43 / 38 mm | **43 mm** |
  | 1 / 2 | 34 / 47 mm | 47 mm |
  | 3 / 0 | 52 / 29 mm | 52 mm |
  | 0 / 3 | 25 / 56 mm | 56 mm |

- **The speaker, thermistor and switches use the same 2-pin plug.** That is accepted (owner, 2026-11-28): each board is
  wired once, tested and left alone.

```
                     antenna (past the board edge)
                        +--------------+
   +--------------------|--------------|--------------------+   EDGE 2: antenna, kept clear
   |   (M2)             |   WROOM-1    |        TRIGGER (2) |
   |                    +--------------+           MODE (2) |
   | LED1 (3)               IMU, LDO               AUX1 (2) |
   | LED2 (3)      LED switch, soft power          AUX2 (2) |
   | SPEAKER (2)   amp                             LED3 (3) |
   | THERMISTOR (2)         charger                  C_VSYS |
   | BATTERY (PH 2)             Q1                     (M2) |
   |     [BOOT]             [USB-C]            [RESET]      |
   +--------------------------------------------------------+   EDGE 1: USB-C and buttons
 EDGE 3: battery edge                     EDGE 4: switch edge
```

Not to scale. Pin counts are in brackets. Plugs on edges 3 and 4 go in from the sides. The board NTC is not drawn (see
Parts inside the board).

## Order along each edge

| Edge | From the antenna end to the USB end | Why |
|---|---|---|
| 3 | LED1, LED2, speaker, thermistor, **battery** | The battery is near the charger and USB, with the thermistor beside it, where its lead goes. LED1 and LED2 are on the same edge as the battery, so their supply stays short |
| 4 | Trigger, MODE, AUX1, AUX2, **LED3** | The low-current switches are nearest the antenna. LED3, with its higher current and fast data, is furthest away |

Route all cables away from the antenna end. Keep the speaker's magnet away from the antenna too.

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

| Item | KiCad courtyard | Body |
|---|---:|---:|
| USB-C (HRO TYPE-C-31-M-12) | 10.6 mm wide, 9.4 mm deep | about 9 mm wide |
| Each button (Alps SKRTLAE010) | 5.7 mm wide, 4.35 mm deep | 4.5 mm wide |

- USB-C goes in the middle, with one button on each side and a 2 mm gap between courtyards. The button bodies then start
  about 7.9 mm from the USB centre. A USB-C plug body can be up to about 6.2 mm from its centre (USB-C specification
  figure, not checked here), so there is room. Check it with a real cable.
- The button actuators must reach the board edge, or a little past it. Set this from the Alps drawing, together with the
  openings in the prop.
- **This edge needs a board at least about 28 mm wide.** The M2 hole on this side sits above RESET.
- The USB-C legs go through the board, and each button has two unplated holes for locating pegs. Keep this end off the
  battery if the board is stuck to the cell.
- The buttons are labelled BOOT and RESET on the back. JP1 must be closed for them to work (part-selection.md, section 3.14).

## Side edges

| Connector | Space along the edge | Source |
|---|---:|---|
| Battery, PH 2-pin | 9.2 mm (10.2 mm deep) | KiCad courtyard |
| Micro-Lock Plus, 2-pin | 6.86 mm (body 5.75 mm) | Courtyard of our footprint, drawn from Molex drawing 5055670000-SD rev D3 |
| Micro-Lock Plus, 3-pin | 8.1 mm (body 7.0 mm) | Same |

The Micro-Lock mating faces are flush with the board edge, as on Molex's drawing. A mated plug then sticks out about 3.2 mm,
before its wires. The courtyards are only about 0.2 to 0.3 mm apart, and the connector bodies about 1.3 to 1.4 mm. **Check
that you can grip and release each plug** with a printed board and real plugs.

## First placement

| | |
|---|---|
| Board | **30 x 66 mm**, plus 6 mm for the antenna. 1.6 mm thick. Every fitted part is on the front |
| Tallest part | J2, the battery connector: 5.5 mm. It was the 470 uF capacitor, at 7.7 mm |
| Back | No parts. Each connector's name is printed on it, with + and - beside the battery connector (`placement.texts` in `board.yaml`) |
| Mounting | **Two M2 holes** (2.2 mm, not plated), 24.6 x 46.5 mm apart on a diagonal, each 2.7 mm in from its side edge |
| Layers | **4**, test-routed completely (below) |

**What sets the size:**

- **Width:** the 18 mm module with a column of Micro-Lock connectors on each side.
- **Length:** the parts below the module, and the left edge, where the connectors run up to the module's USB resistors.
- **64 mm did not work** with this floor plan: 3 parts had no room and others overlapped. Other floor plans were not tried.

**Holes:**

- **H1 (`H_USB`)** is above RESET, at the lower right.
- **H2 (`H_TOP`)** is beside the module, 12.4 mm below the antenna edge. A nylon screw is safest there, to keep metal away
  from the antenna.
- KiCad keeps parts 2.45 mm from each hole's centre, which is 4.9 mm across. Use screw heads no wider than about 4 mm, and
  keep tracks out from under them.

**4-layer test route** (2026-11-28). The result is `build/route/4layer/routed.kicad_pcb`, with pictures in `layers.png` and
`board_3d.png` beside it. It shows that the placement can be routed. **It is not a finished layout.** `pcb/` has no tracks.

| Layer | Use |
|---|---|
| F.Cu | Parts and signals, with ground poured in the gaps |
| In1 | Ground only, no tracks |
| In2 | 3V3, with areas cut out for VLED and VSYS |
| B.Cu | Signals and the wide VBAT and CHG_OUT tracks, with ground poured in the gaps |

| Check on the chosen route | Result |
|---|---|
| Connections left open | **0** |
| DRC errors, with the board's own rules and the zones refilled | **0**. The 4 warnings are silkscreen past the board edge, under the module and USB-C. Library warnings on the copy are not counted |
| Vias | 95 on signal and power nets, 116 on ground and 3V3 |
| Nearest track or via to a hole's centre | 3.01 mm at H1, 2.44 mm at H2. A 4 mm screw head needs 2.0 mm |
| USB D+ and D- | About 50 mm each with 2 vias each, and side by side for 87 % of their length on B.Cu |

**The capacitors were changed after routing** (owner, 2026-11-28). Three 100 uF capacitors (C6, C24 and C25) replaced the
470 uF one. Only the copper at the old C6 changed. The other 956 tracks and vias are exactly where they were, and DRC
still shows 0 errors and 0 open connections. No other part moved or was renumbered.

**One route is one sample.** Eight routes were run with this setup, two at each of four via costs. **4 were complete, and the other
4 had 2 or 3 connections open. None had a DRC error.** The chosen route is the complete one with the widest In2 copper to the LEDs.
Freerouting can give a different result each time, so another run may not be complete.

Narrowest In2 copper in the chosen route:

| Path | Narrowest point |
|---|---:|
| VLED to LED1 and LED2 | 1.12 mm |
| VLED to LED3 | 1.77 mm |
| VSYS to the bulk capacitors | 3.59 mm |
| VSYS to the amplifier | 1.15 mm |
| 3V3 to the module | 1.36 mm |

JLC's inner copper is thin (0.5 oz, about 0.6 mil or 15 um). By the IPC-2221 estimate, the full 1.16 A LED limit through LED1's narrowest point
would heat it by about 30 C. That estimate is conservative, but **add VLED copper on an outer layer in the real layout.**

**How the test route handles power** (`tools/route_kicad.py`):

- **Routed as plain tracks, the power nets did not fit.** With tracks at least 0.5 mm wide on VBAT, CHG_OUT, VSYS and VLED, 18 to 21
  connections were left open, nearly all of them power. Earlier routes that looked 98 to 99 % complete used 0.25 mm tracks for
  VBAT, VSYS and CHG_OUT.
- **VLED and VSYS are copper areas on In2.** No vias are allowed in the VLED strip to LED3.
- **VBAT, CHG_OUT and the LDO's VSYS supply are pre-placed tracks:** VBAT at 0.8 mm (0.5 mm at the LED switch), CHG_OUT at 0.5 to 1.0 mm, and
  the LDO supply at 0.4 to 0.5 mm. VBAT and CHG_OUT have two vias at each layer change. The LDO supply has one. Only short 0.25 mm links
  join the small pads on U2 and U6.
- **Ground pins on U2 and U6 go straight to the pad under each chip.** Both footprints now have thermal vias (0.2 mm hole and
  0.5 mm pad, at no extra cost).

**Real rules now, checked by DRC:**

| Rule | Where it is set |
|---|---|
| No copper in the 2 x 1.2 mm area under each button (Alps) | `SKRT_NO_COPPER` in the footprint. Also applies in the real layout |
| Only ground tracks and vias in Molex's areas beside the Micro-Lock solder tabs | `MLP_GND_ONLY` in the footprints, and a rule in `board.yaml`. Also applies in the real layout |
| No tracks or vias within 2.25 mm of a hole's centre | **Test route only** (`tools/route_kicad.py`). Add it to the real layout: an earlier route had two signals under H2's screw head |

**To run it again** (close KiCad first), from `C:\Projects\AI_Design\nerf_board` in PowerShell:

```powershell
C:\Projects\AI_Design\kicad_builder\.venv\Scripts\python.exe tools\route.py --tag test1
```

It works on a copy and never changes `pcb/`. Run it several times with different `--tag` names, and compare the results. `--tag 4layer`
would replace the saved result. The locked copper uses fixed positions: if parts move, check it with `--prep-only`. The
older `build/route/first` was made before USB-C moved and has thinner power tracks, so do not use it.

**2 layers are not practical at this size.** The earlier 2-layer run left 19 connections open, even with thin power tracks.

**When routing for real:**

- Start from the test route's power layout, with a second layer of copper for VLED and more vias at the connectors. Each LED connector
  has only one VLED via.
- **Ground path on the back.** B.Cu signals run over In2, not over the solid ground on In1. 16 nets on B.Cu cross the gaps between the In2 areas, including
  USB, I2S, BOOT and LED_DATA3. Route USB and I2S on F.Cu above In1 where possible, or keep them off the gaps. Add ground vias beside
  signal vias.
- Route USB D+ and D- as a proper pair.
- Keep solid ground under the module, up to the antenna edge.

**Placement numbers:** 137 signal crossings and 924 mm of signal airwires, not counting ground or 3V3. The first
trial placement that fitted everything had 283 and 1064 mm, but that counted 3V3, so **the two cannot be compared directly**. The fair
comparison is the first pin change. With the same anchors, regions and plane list, 283 crossings fell to 168. The
placer also moved some free parts to suit the new pins.

**Fixed positions:** 55 parts have set positions in `board.yaml`. 16 are product anchors: the module, connectors, buttons and
holes. The other 39 are chips, and parts that must stay close to one. The placer had put some of these
too far away or left no room for others. The placer positions the remaining 52.

**Nearest capacitor to each main supply pin:** 2.1 mm or less on every chip except U1 (below). On the LDO and IMU, some other
pins on the same supply are up to 2.6 mm away. U1, the USB ESD chip, has no VBUS capacitor near it. The nearest is 11.2 mm away. Compare
this with ST's datasheet.

## Parts inside the board

| Part or block | Where | Why |
|---|---|---|
| USB ESD and CC resistors | ESD right behind USB-C, CC resistors beside it | Protects the lines where they enter the board |
| BQ24074 charger | Between USB-C and the battery connector, near the corner of edges 1 and 3 | Short IN and BAT paths. It is also the hottest part, so keep it away from the board NTC |
| Battery fuse | Right beside the battery connector | Before the battery current splits |
| TPS2553 and VLED capacitors | Near edge 3, between the battery feed and LED1 and LED2 | Short battery feed. VLED then crosses the board to LED3 |
| LED level shifters, 330 ohm resistors and ESD | One set behind each LED connector, drawn the same way and in order | Short, matching data lines. ESD goes next to the connector |
| MAX98357A amplifier | Behind the speaker connector, and not right beside the charger | Short class-D outputs, and the two warm parts stay apart |
| Q1, latch, LDO and VSYS capacitors | Q1 beside the three bulk capacitors, in the lower right corner. The latch parts in the middle, and the LDO below the module | Power flows from USB and the battery towards the module. Keep their heat away from the board NTC |
| 3V3 capacitors | At the module's 3V3 pin | Espressif's guidance, and they help when the LDO is in dropout |
| IMU | Near the middle, away from the buttons, connectors, mounting holes and hot parts | Pressing buttons or plugging in cables bends the board, which disturbs it |
| Board NTC (not fitted) | Over the cell area, as far from the charger, Q1, LDO, TPS2553, amplifier and module as possible, with routed slots | It must measure the cell, not the board (part-selection.md, section 3.12) |
| Thermistor link and ESD | Beside the thermistor connector | Easy to reach when changing to the board NTC |
| R_ISET | In an open area, away from tall parts | Easy to change by hand |

- **Copper:** carry up to 2 A on wide, short pours for BAT+ and GND. The battery, charger and LED switch are
  all on the edge 3 side, so the full battery current stays there. Only VLED (up to 1.16 A) crosses the board, to LED3, so
  reserve a wide path for it first, clear of the antenna end. Keep an unbroken ground area under the module, up to the edge by the antenna,
  with plenty of vias.
- **If the board will be stuck to the cell:** keep the whole bottom side free of parts, and leave the USB edge off the
  cell.
- **MCU pins:** chosen with `pinmap` for this placement. The rules are in `mcu.py`.

## For the owner to check

1. Does 30 x 66 mm, plus 6 mm for the antenna, fit the prop? Allow for the plugs, cable bends and the 5.5 mm battery connector.
2. Are the two hole positions right, or is one enough?
3. Can the plugs be gripped at this spacing? A printed board will show this.
4. How far should the buttons stick out? Their tips are about 0.25 mm past the edge. USB-C is 0.50 mm past it (owner,
   2026-11-28; HRO's drawing has 0.49 mm). The battery connector's face is 0.55 mm inside the edge.
