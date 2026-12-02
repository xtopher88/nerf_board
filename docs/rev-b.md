# Revision B: the small board

Asked for by the owner on 2026-11-29. Revision A (30 x 46 mm) is on the git branch `order-files-rev-a`, and its notes are in
[rev-a/](rev-a/). [part-selection.md](part-selection.md) was written for revision A. It still explains the parts the two share.

## What changed

| Request | Result |
|---|---|
| Only trigger and mode inputs | AUX1 and AUX2 removed |
| One LED output for APA102-type LEDs | One 4-pin connector: 5 V, clock, data, ground |
| Boost converter for the LEDs' 5 V | TPS61023, set to 4.95 V |
| No LED power switch. The processor may control the converter | TPS2553 removed. `LED_EN` turns the converter on and off |
| No thermistor connector. Fit the board thermistor | TH1 fitted. The connector, its ESD diode and its 0 ohm link are removed |
| Battery connector in the same series as the rest | Molex Pico-EZmate, **3 pins** (below). It was Micro-Lock Plus, then Hirose DF57H, until 2026-11-30 |
| No mounting holes | None |
| As small as possible | **20 x 30 mm**, plus 6 mm for the antenna. It has 57 % less area than revision A, and 86 parts instead of 109 |

## Connector change, 2026-11-30

**The owner chose Molex Pico-EZmate connectors to replace the Hirose DF57H ones,** because ready-made cables are sold for them. The
DF57H needs difficult crimping with an expensive tool, and no ready-made DF57 cables were found. JST ACH and Molex Pico-Clasp were
looked at too.

| | Hirose DF57H | Molex Pico-EZmate |
|---|---|---|
| Header | DF57H-2P/3P/4P-1.2V(21) | 78171-0002, -0003 and -0004 (C505023, C564183, C588524) |
| Height with the plug | 1.4 mm | 1.55 mm |
| Current per contact, 28 AWG | 2 A (3-pin) | **1.5 A** |
| Lock | Swing lock | Friction lock |
| Ready-made cables | None found | Molex 36920 series: a plug at each end, 28 AWG on the sheet that was read (5-pin) |
| Body to board edge | 0.47 mm | **0.14 mm** |

- **Nothing was moved or re-routed.** In KiCad's footprints, the pads have the same sizes and positions. All 747 tracks, 150 vias
  and the other 81 parts are the same, and so are the supply copper results. Only the ground pour on the back changed when it was
  refilled: it grew by 0.3 mm2. The connectors' origins are 0.05 mm nearer the middle of the board, because KiCad puts them in a
  different place.
- **Checked against Molex's drawing 781710000-SD rev A on 2026-11-30. Pin 1 and every pad dimension match.** Molex's 3D models agree on
  pin 1 too. KiCad's body outline was 0.06 mm too far towards the cable side. That was corrected on 2026-11-30 in the parts library
  and on the board, where it only affects the drawing layer. The body is 0.14 mm inside the board edge, not 0.08 mm.
- **There is copper where Molex does not recommend it.** Molex's drawing marks nearly the whole area under the connector, and says to check
  that any copper there causes no problem. The board only keeps clear the much smaller area from the DF57H. Every connector has ground copper,
  other tracks and 4 to 6 vias in Molex's area, all covered by solder mask. The contacts and nails hold the body only 0.05 mm (+0.07, -0.03) off the
  board. The risks are the body resting on the mask, so that its pins solder badly, and a short if the mask is damaged. Clearing the area would
  mean a new layout. **The owner has not decided on this.**
- **The bodies almost reach the board's edge,** and a board cut slightly small could put them past it.
- **Molex's sheet for the 2-pin header gives 10 matings.** The drawing gives gold contacts for every size. JLC lists the 3-pin as tin.

The sections below that name the DF57H describe the layout as it was first chosen, with those connectors.

## Footprint change, 2026-12-01

**The owner asked for the footprints that needed attention to be fixed, and the board re-routed. The owner chose this route on 2026-12-01.**
The placement is the same: no part moved. Only the copper changed.

- **U1 (ST USBLC6-2P6) has ST's land pattern** (datasheet Figure 20, `parts:ST_USBLC6-2P6_SOT-666`). KiCad's pads covered only about half of
  each lead. With ST's pads the rows are 0.62 mm apart, so the two vias that were between them no longer fit. The part joins pins 1 and 6,
  and 3 and 4, inside, and ST routes each data line in at one pin and out at the opposite one (DS4260 rev 7, Figures 15 and 17). **The owner
  drew it that way:** USB-C's lines go to pins 1 and 3 (`USB_DM`, `USB_DP`), and pins 6 and 4 go to the 22 ohm resistors on their own nets
  (`ESD_DM`, `ESD_DP`). The routed copper already ran that way, so only those nets' names changed on the board. **The USB pair passes through U1,
  with no copper between its rows.** GND and VBUS
  leave pins 2 and 5 into that gap on fixed tracks (`STUBS` in `tools/pack_blocks.py`). GND then goes about 2 mm to USB-C's shell, and VBUS
  goes up to its via. There is no room for a via at the ends of the gap on the back (the mode pull-up below, the battery marks above).
- **U8 (TI SN74LVC2T45) has TI's land pattern** (DCU0008A, `parts:VSSOP-8_TI_DCU0008A`): 0.20 mm between pads instead of 0.15 mm, and 0.6 times
  the area.
- **Re-routed from the same placement:** 27 of 40 tries finished in each of two runs. The kept one has the least signal track on In2.

| | Routing of 2026-11-30 | Now |
|---|---:|---:|
| DRC errors, open connections | 0, 0 | 0, 0 |
| Tracks, vias | 747, 150 | 729, 147 |
| Signal track on In2, the 3.3 V plane | 20 mm | **18.5 mm**, no clocks |
| USB D+ and D- (both sides of the resistors) | 15.4 and 17.7 mm | **13.7 and 16.0 mm**, still no vias |
| Most voltage lost on one path | 14.5 mV | 15.3 mV |
| In Molex's no-copper areas: pour, tracks, vias | 53 mm2, about 75 mm, 21 | 57 mm2, about 70 mm, 20 |

The draft JLC files were made again. The CPL is the same, byte for byte, so the preview check of 2026-11-30 still holds. The BOM differs only
in the two footprint names, and the Gerbers have the new copper.

### Copper under the connectors: trials, 2026-12-01

Asked for by the owner, in copies under `build/` (not in git). Each kept the placement and was routed 40 times.

| Rule in Molex's areas | Result |
|---|---|
| As now (only the DF57H's small area clear) | Routes (above) |
| No vias, tracks and pour allowed (`build/fpfix_novia/`) | Routes, 6 of 40 tries. No vias under the connectors and 74 mm2 of pour there. But charger to Q1 loses 11.1 mV and peaks at **306 A/mm2**, and Q1 to the regulator 6.0 mV |
| No copper at all, solder tabs on ground (`build/fpfix_clear/`) | Does not route: the tabs are inside the areas, which touch along each edge, so ground cannot reach them |
| No copper at all, solder tabs on no net (`build/fpfix_clear2/`) | Does not route: 0 of 80 tries (150 and 400 router passes). EN, GND and I2S_LRCLK lose their way down the left edge |

**Why Molex asks for it:** the body sits only 0.05 mm (+0.07, -0.03) above the board, and the tails and nails must be level within 0.1 mm. A
track or via under the body is a bump of about that height, which can hold the contacts off the solder or crack the mask when a plug is pushed
in. Flat pour raises the whole area evenly. Tented vias are the most uneven. **Not decided.** Check for tilted connectors and plug fit on
the prototype. The no-via version is the fallback.

## Layout change, 2026-11-30

The owner chose the Hirose DF57H connectors, asked for a clean layout first and a smaller board second, and agreed to USB-C on the
front. **The owner chose this layout on 2026-11-30.** It replaces the first revision B layout, which had Micro-Lock Plus
connectors and is in commit `ac84d10`.

| | First layout | Now |
|---|---:|---:|
| Board | 20 x 30 mm | 20 x 30 mm |
| Thickness with parts | about 9 mm | **about 6.5 mm** (3D model) |
| USB data vias | 1 per line | **0** |
| Signal track on In2, the 3.3 V plane | 42 mm | **20 mm** |
| Parts lined up with a neighbour | 35 of 86 | **66 of 86** |
| Boost output capacitor to the chip's ground pin | 4.2 mm | **1.7 mm** |
| Boost output capacitor to the LED connector's 5 V pin | 17.4 mm | **5.3 mm** |
| Charger to its battery capacitor | 4.6 mm | **1.6 mm** |
| Charger to its output capacitor | 2.5 mm | **1.5 mm** |
| Antenna edge to the boost inductor | 5.6 mm | **7.1 mm** |
| Boost switching pads, inductor to chip | **2.1 mm** | 3.5 mm |
| Battery-sense capacitor to its module pin | **1.4 mm** | 2.9 mm |
| Track length, not counting ground and 3.3 V | **497 mm** | 586 mm |
| Vias | **138** | 150 |
| Routing tries that finished, before DRC | 15 of 24 | **38 of 40** |

Distances are between pad centres, except the inductor's, which is measured from its centre. The longer switching track passes
under the output capacitor, which makes the rest of that current loop smaller.

## Choices to confirm

Claude made these choices to save space, or because the request needed them. Choosing the layout did not settle the
first six. The last three came with the new layout.

1. **The battery connector has 3 pins, with the middle one unused.** With 2 pins, a battery plug would match the speaker and
   switch connectors. Pin 1 is + and pin 3 is -. Test that a 3-pin plug cannot go into the 4-pin LED connector, and that a 2-pin plug cannot
   go into the battery connector.
2. **The buttons are Omron B3U-3000P.** They are still right-angle, but smaller. The Alps buttons' locating pegs would
   have hit the USB-C legs on a board this narrow (checked with the first layout). Nothing holds the new ones except their two solder pads.
3. **The USB wake jumper (JP1) is gone.** It was fitted closed, so the board works as before. USB wake can no longer be disabled by
   cutting it.
4. **The bulk capacitors are smaller:** one 22 uF instead of three 100 uF. This suits lower volume. The effect of sudden loads
   was not simulated.
5. **The fuse is 2 A** (Littelfuse 0467002, 0603), chosen when the battery connector was rated at 1.5 A per contact, as the
   Pico-EZmate is now.
6. **Some parts use smaller packages:** USB ESD (SOT-666), the diodes and Q2 (SOT-323), the wire ESD diodes (DFN1006), and the 0603
   resistors (0402). Q1, the regulator, charger, amplifier, motion sensor and module have not changed.
7. **The buttons are on the back**, on the other side from USB-C. Check that they can be pressed with a cable plugged in.
8. **The module's centre pad has 5 ground vias, not KiCad's 12**, because parts are behind it. Espressif says soldering that pad is optional
   but helps with heat. Its land pattern shows vias there. The module may run a little warmer.
9. **TH1 is on the back, below the battery connector** ([details](#board-thermistor)).

## LED power

- **Converter:** TPS61023DRLR with a 1 uH inductor, 10 uF in and 2 x 22 uF out. TI's example also uses 732k and 100k feedback
  resistors. With the reference's 580 to 610 mV range, the output is 4.8 to 5.1 V, before resistor tolerance.
- **It runs from VSYS, after the power latch.** Revision A fed its LEDs from the battery, because they could draw up to
  1 A or more. From VSYS, they cannot drain the battery when the board is off, and they can also be used on USB.
- **Off means disconnected.** TI describes a "true disconnection" of the output in shutdown. A 10k pull-down keeps the
  converter off during reset.
- **There is no precise current limit.** A dead short is limited to about 0.35 A (TI 7.3.7). An overload is not: the converter's own
  limit (2.7 A minimum, 3.7 A typical, in the inductor) is above what the battery connector and fuse can carry continuously. **The firmware must limit
  the LED current.**
- **Level shifter:** APA102 needs at least 0.7 x VDD for a high level, about 3.5 V. The processor's 3.3 V is not enough. The
  SN74LVC2T45 shifts both lines. If either of its supplies is off, its outputs turn off, so the processor cannot power the LEDs through their
  data pins.
- **Inductor:** cjiang's datasheet (page 22) gives saturation as 5.6 A typical and **5.0 A in its Max column**, and heating current as 5.3 A
  typical and 4.8 A in its Max column. Saturation means about 30 % less inductance, and the heating current is for a rise of about 40 C (page 32). At
  0.6 A and 3.0 V in, the calculated peak is about 1.9 A. At the converter's typical 3.7 A valley limit, with about 1.4 A of ripple, an overload peaks at
  about 5.1 A, just over 5.0 A. TI gives no maximum for that limit. Normal use has plenty of margin, but **an overload does not**.

### How much LED current?

Each APA102 uses about 60 mA at full white (3 x 20 mA). These are calculated, with 90 % efficiency and a 3.4 V battery:

| LEDs at full white | LED current | Battery current for the LEDs |
|---:|---:|---:|
| 5 | 0.3 A | 0.5 A |
| 7 | 0.4 A | 0.6 A |
| 10 | 0.6 A | 1.0 A |

**Start with a 0.4 A limit for all the LEDs together.** That leaves about 0.9 A for the processor and sound within the 1.5 A limit (below). With
10 LEDs, that is about two-thirds of full white. Use less on USB without a battery: the charger takes at most 500 mA from USB,
for the whole board. Not measured.

## Battery fuse: 2 A

Revision A's rule still applies: choose the fuse from the most current the board can take. Molex rates the Pico-EZmate at
1.5 A per contact **with 28 AWG wire**, the same as the board's limit. **That leaves no margin.**

- **Continuous:** 1.5 A, which is 75 % of its rating (Littelfuse). The connector has the same limit.
- **Overload:** it opens within 5 s at 4 A. **Between about 2 A and 4 A it may take much longer, or never open,** so the
  firmware must limit the current.
- **Melting I2t:** 0.19 A2s nominal. Cold resistance: 28 mohm. Its breaking capacity is 35 A (revision A's was 50 A), so check that the
  pack cannot deliver more into a short.
- **Connecting the battery** is simulated to peak at about 15 A, with the assumed 0.15 ohm source.

## Board thermistor

**TH1 measures the board, not the battery.** It is on the back, below the battery connector. It is 11.5 mm from the charger (7.7 mm
in the first layout). It is closer than before to the regulator (9.4 mm, was 17.2 mm) and the boost converter (16.7 mm, was 22.9 mm). It
is kept below the module, so the module's heat is less likely to hide a cold cell.

- **Charging pauses when the board is below about 3.5 C or above about 47 C,** not when the cell is.
- **Cold is the less safe case.** A warm board can let a cold cell charge, which can damage a LiPo. Do not charge it near or below
  freezing. Put the cell close to the board, so that they are at similar temperatures.
- **Never replace it with a fixed resistor,** because that would remove the only temperature check.

## Simulated power latch

Run on 2026-11-29 with revision B's parts (`tools/sim`). The models are still those of the SOT-23 diodes and Q2. At 85 C,
onsemi's typical leakage curve for the new diode is far below the model's: about 0.3 uA against 25 uA at 5 V. But its
datasheet table gives more leakage than that curve at 25 C, so the model was not changed.

| Test | Revision A | Revision B |
|---|---:|---:|
| Turn-on peak through Q1, all 36 combinations | 0.61 to 0.90 A | **0.34 to 0.41 A** |
| Largest drop across the charger (limit 200 mV) | 89 mV | **41 mV** |
| Charger limit used, with low-end R and C values (324 runs) | 61 % | **25 %** |
| 3V3 falls below 2.7 V after `PWR_HOLD` goes low | 48 to 102 ms | 47 to 99 ms |
| Q1 current when off, worst case at 65 C (limit 9.3 uA) | 4.2 uA | 4.2 uA |

No simulation with revision B's values failed. The VSYS dip under a sudden load and the LED converter are not simulated.

## Supply copper

From `tools/power_check.py` on the board re-routed on 2026-12-01 ([footprint change](#footprint-change-2026-12-01)). It turns the real
copper into a resistor network. Heating is not modelled.

| Path | Current | Drop | Routing of 2026-11-30 | First layout |
|---|---:|---:|---:|---:|
| Battery connector to fuse | 1.5 A | 0.7 mV | 1.4 mV | 6.3 mV |
| Fuse to charger | 1.5 A | 2.1 mV | 2.2 mV | 3.4 mV |
| Charger to Q1 | 1.5 A | 7.2 mV | 6.3 mV | 13.3 mV |
| Q1 to the boost converter's inductor | 1.0 A | 15.3 mV | 14.5 mV | 17.9 mV |
| Boost converter's inductor to its chip | 1.0 A | 2.8 mV | 2.7 mV | **0.8 mV** |
| Boost converter to the LED connector | 0.6 A | 4.1 mV | 3.0 mV | 9.1 mV |
| Q1 to the regulator | 0.5 A | 4.1 mV | 4.0 mV | 6.3 mV |
| Q1 to the amplifier | 0.5 A | 8.3 mV | 7.8 mV | 10.8 mV |
| Amplifier to speaker, + / - | 0.5 A | 2.9 / 1.6 mV | 2.9 / 1.6 mV | 6.5 / 7.4 mV |
| Regulator to the module | 0.5 A | 9.7 mV | 9.2 mV | **4.0 mV** |
| USB-C to the charger | 0.5 A | 2.3 mV | 2.2 mV | **1.0 mV** |

- **The highest current density is 193 A/mm2,** on In2 in the track from Q1 to the boost converter (183 A/mm2 before the re-route). The first
  layout's was 285 A/mm2, where the charger's output left its pins. That is now 115 A/mm2 (87 before the re-route).
- **The battery, charger and Q1 path has no vias.** From Q1 to the boost converter, one 0.6 mm via still carries 1 A.

## How small could it go?

| Length (all 20 mm wide) | Result |
|---:|---|
| 26 mm | **Does not fit.** All 12 packing runs left large overlaps |
| 28 mm | **No fit found** in 36 runs. 24 of them let the parts' outlines touch. The closest was nearly legal |
| 29 mm | **No fit found** in 10 runs, the closest nearly legal. Not searched as hard |
| **30 mm** | **Fits and routes.** For the first layout, 15 of 24 routing tries finished, and 6 of those passed DRC with nothing open |

**Those are from the first layout** (Micro-Lock connectors, USB-C on the back). They come from a search, not a proof. With the DF57H floor plan, one
29 mm layout routed completely, but with an older USB arrangement and no DRC. Shorter boards were not tried, so 30 mm was kept.

**What sets the size now:**

- **Width, 20 mm:** the module's pads plus edge clearance need 19.6 mm.
- **Length, 30 mm:** the no-via USB layout needs 1.25 mm between the module's and USB-C's pads, including the pair, VBUS and CC1 vias. At 30 mm
  there is 2.08 mm, and at 29 mm only 1.08 mm. The connectors also have to stay above USB-C's legs.

**To go smaller,** the options are:

| Option | Effect | Cost |
|---|---|---|
| ESP32-S3-MINI-1-N8 module (15.4 x 20.5 mm) | Probably about 17 mm wide. Not tried, and the connectors would need a new arrangement | 8 MB of flash instead of 16, no PSRAM, new footprint, and a new pin map |
| One 3-pin connector for both switches | Saves about 6 mm of edge and 25 mm2 | Trigger and mode share a ground wire |
| Remove the buttons | Saves about 40 mm2 on the front | No manual recovery if USB programming stops working. Test pads could replace them |
| Remove the motion sensor | Saves about 20 mm2 | No recoil or movement detection |
| Choose MCU pins to suit this layout | Easier routing, so a tighter layout is more likely to work | Changes the firmware's pins. Needs the owner's agreement |
