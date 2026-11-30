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
| Battery connector in the same series as the rest | Micro-Lock Plus, **3 pins** (below) |
| No mounting holes | None |
| As small as possible | **20 x 30 mm**, plus 6 mm for the antenna. It has 57 % less area than revision A, and 86 parts instead of 109 |

## Choices to confirm

Claude made these choices to save space, or because the request needed them.

1. **The battery connector has 3 pins, with the middle one unused.** With 2 pins, a battery plug would match the speaker and
   switch connectors. The third pin does not make the board longer. Pin 1 is + and pin 3 is -. Test that a 3-pin plug cannot go into the
   4-pin LED connector, and that a 2-pin plug cannot go into the battery connector. Molex's drawing does not settle this.
2. **The buttons are Omron B3U-3000P.** They are still right-angle, but smaller. The Alps buttons' locating pegs would
   hit the USB-C legs on a board this narrow. Nothing holds the new ones except their two solder pads.
3. **The USB wake jumper (JP1) is gone.** It was fitted closed, so the board works as before. USB wake can no longer be disabled by
   cutting it.
4. **The bulk capacitors are smaller:** one 22 uF instead of three 100 uF. This suits lower volume. The effect of sudden loads
   was not simulated.
5. **The fuse is 2 A** (Littelfuse 0467002, 0603), because the battery connector is rated at 1.5 A per contact.
6. **Some parts use smaller packages:** USB ESD (SOT-666), the diodes and Q2 (SOT-323), the wire ESD diodes (DFN1006), and the 0603
   resistors (0402). Q1, the regulator, charger, amplifier, motion sensor and module have not changed.

## LED power

- **Converter:** TPS61023DRLR with a 1 uH inductor, 10 uF in and 2 x 22 uF out. TI's example also uses 732k and 100k feedback
  resistors. With the reference's 580 to 610 mV range, the output is 4.8 to 5.1 V, before resistor tolerance.
- **It runs from VSYS, after the power latch.** Revision A fed its LEDs from the battery, because they could draw up to
  1 A or more. From VSYS, they cannot drain the battery when the board is off, and they can also be used on USB.
- **Off means disconnected.** TI describes a "true disconnection" of the output in shutdown. A 10k pull-down keeps the
  converter off during reset.
- **There is no precise current limit.** A dead short is limited to about 0.35 A (TI 7.3.7). An overload is not: the converter's own
  limit (2.7 A minimum, 3.7 A typical, in the inductor) is above what the battery connector and fuse can carry. **The firmware must limit
  the LED current.**
- **Level shifter:** APA102 needs at least 0.7 x VDD for a high level, about 3.5 V. The processor's 3.3 V is not enough. The
  SN74LVC2T45 shifts both lines. If either of its supplies is off, its outputs turn off, so the processor cannot power the LEDs through their
  data pins.
- **Inductor:** JLC lists 5.6 A saturation, which may be a typical figure. The maker's own limit was not checked. At 0.6 A and 3.0 V in, the
  calculated peak is about 1.9 A. During an overload it could be about 5 A.

### How much LED current?

Each APA102 uses about 60 mA at full white (3 x 20 mA). These are calculated, with 90 % efficiency and a 3.4 V battery:

| LEDs at full white | LED current | Battery current for the LEDs |
|---:|---:|---:|
| 5 | 0.3 A | 0.5 A |
| 7 | 0.4 A | 0.6 A |
| 10 | 0.6 A | 1.0 A |

**Start with a 0.4 A limit for all the LEDs together.** That leaves about 0.9 A for the processor and sound within the battery connector's 1.5 A. With
10 LEDs, that is about two-thirds of full white. Use less on USB without a battery: the charger takes at most 500 mA from USB,
for the whole board. Not measured.

## Battery fuse: 2 A

Revision A's rule still applies: choose the fuse from the most current the board can take. The battery connector is now the
limit, at 1.5 A per contact (JLC's listing, not Molex's specification).

- **Continuous:** 1.5 A, which is 75 % of its rating (Littelfuse). That matches the connector.
- **Overload:** it opens within 5 s at 4 A. **Between about 2 A and 4 A it may take much longer, or never open,** so the
  firmware must limit the current.
- **Melting I2t:** 0.19 A2s nominal. Cold resistance: 28 mohm. Its breaking capacity is 35 A (revision A's was 50 A), so check that the
  pack cannot deliver more into a short.
- **Connecting the battery** is simulated to peak at about 15 A, with the assumed 0.15 ohm source.

## Board thermistor

**TH1 measures the board, not the battery.** It is on the front at the battery end, 7.7 mm from the charger and more than 20 mm
from the boost converter. Nothing on this layout lets it touch the cell, because both sides have parts.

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

From `tools/power_check.py`, which turns the real copper into a resistor network. Heating is not modelled.

| Path | Current | Drop |
|---|---:|---:|
| Battery connector to fuse to charger | 1.5 A | 10 mV |
| Charger to Q1 | 1.5 A | 13 mV |
| Q1 to the boost converter's inductor | 1.0 A | 18 mV |
| Boost converter to the LED connector | 0.6 A | 9 mV |
| Regulator to the module | 0.5 A | 4 mV |

- **The highest current density is 285 A/mm2,** near the 0.15 mm stretch, about 0.9 mm long, where CHG_OUT leaves the charger's pins. Its ends join wide
  copper, so a simple heat-flow estimate gives under 1 C of extra heating at 1.5 A.
- **The battery and charger-to-Q1 paths each have a place where one 0.6 mm via carries the full 1.5 A.** A second via did not fit.

## How small could it go?

| Length (all 20 mm wide) | Result |
|---:|---|
| 26 mm | **Does not fit.** All 12 packing runs left large overlaps |
| 28 mm | **No fit found** in 36 runs. 24 of them let the parts' outlines touch. The closest was nearly legal |
| 29 mm | **No fit found** in 10 runs, the closest nearly legal. Not searched as hard |
| **30 mm** | **Fits and routes.** For this layout, 15 of 24 routing tries finished, and 6 of those passed DRC with nothing open |

This is a search, not a proof. A longer search might find a 28 or 29 mm layout.

**What sets the size:**

- **Width, 20 mm:** the module's pads plus edge clearance need 19.6 mm. A connector on each side of USB-C needs about 20.1 mm by its
  outline, so the plug faces stick out 0.08 mm.
- **Length:** the parts' area. The left side's connectors alone need 25.1 mm.

**To go smaller,** the options are:

| Option | Effect | Cost |
|---|---|---|
| ESP32-S3-MINI-1-N8 module (15.4 x 20.5 mm) | Probably about 17 mm wide. Not tried, and the connectors would need a new arrangement | 8 MB of flash instead of 16, no PSRAM, new footprint, and a new pin map |
| One 3-pin connector for both switches | Saves about 6 mm of edge and 25 mm2 | Trigger and mode share a ground wire |
| Remove the buttons | Saves about 40 mm2 on the front | No manual recovery if USB programming stops working. Test pads could replace them |
| Remove the motion sensor | Saves about 20 mm2 | No recoil or movement detection |
| Choose MCU pins to suit this layout | Easier routing, so a tighter layout is more likely to work | Changes the firmware's pins. Needs the owner's agreement |
