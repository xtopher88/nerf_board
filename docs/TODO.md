# TODO: revision B

Read [STATUS.md](STATUS.md) first. Revision A's list is in [rev-a/TODO.md](rev-a/TODO.md). Many of its prototype tests still apply.

## Safety: before connecting a battery

- [ ] **Check the new battery plug's polarity with a meter.** It is a different connector from revision A's, so the earlier polarity check does
  not cover it. J2 pin 1 is +, pin 2 is unused and pin 3 is -. **There is no reverse-battery protection.**
- [ ] **Test which plugs fit where.** Try the 2-pin, 3-pin and 4-pin plugs in each size of connector, with no battery connected.
- [ ] **Use 28 AWG battery wire,** and crimp contacts and sockets made for it. Hirose's catalogue then rates the 3-pin DF57H at 2 A per
  contact. Thinner wire lowers the rating.
- [ ] **Choose the battery pack.** It must allow at least 275 mA charging and supply 1.5 A. Check that it cannot deliver more than 35 A
  into a short, which is the most F1 can safely break.
- [ ] **Compare TH1 with a thermocouple on the cell** while charging, both hot and cold.

## Owner decisions

- [ ] Confirm or change the nine choices in [rev-b.md](rev-b.md#choices-to-confirm).
- [x] Choose the layout (2026-11-30).
- [ ] Print it at 1:1 and go through "For the owner to check" in [floor-plan.md](floor-plan.md).
- [ ] Decide whether to try any of the smaller options in [rev-b.md](rev-b.md#how-small-could-it-go).
- [ ] Optional: let `pinmap --optimize` choose module pins for this layout. It would change the firmware's pins.
- [ ] USB-C pads (carried over from revision A): accept KiCad's, or change them to match HRO's drawing.

## Parts to check

- [ ] **Try real DF57H plugs:** fit and remove each one, with its neighbours plugged in.
- [ ] **DF57H footprints:** check the 4-pin footprint against its own drawing. It was only checked against the series catalogue. Hirose's
  pattern is for a 1.0 mm board and a 0.1 mm stencil. This board is 1.6 mm.
- [ ] **Module footprint:** compare its pads with Espressif's Figure 11-1. It has 5 ground vias in its centre pad instead of 12, so check the
  module's temperature too.
- [ ] **Compare land patterns:** the stock footprints for the TPS61023, SN74LVC2T45, USBLC6-2P6, inductor, PESD5V0S1BL,
  2N7002W, BAT54CW and fuse have not been compared with the makers' drawings. The B3U-3000P was compared with Omron's: its pads are
  0.1 mm wider in total than the nominal drawing, which is within the tolerance.
- [ ] **Inductor:** check the saturation limit in cjiang's datasheet, not JLC's listing.
- [ ] **Output capacitors:** read the 22 uF 25 V curve at 5 V. TI needs at least 4 uF in total after its losses.
- [ ] **APA102 limits:** the values used came from LED sellers' copies of the datasheet. Check them for the LEDs you buy.

## Simulate or measure

- [ ] The VSYS dip when the LEDs, sound and radio draw current together. There is much less bulk capacitance than in revision A.
- [ ] The LED converter: 5 V at 0.4 A and 0.6 A on a low battery, its ripple, start-up, overload and short circuit, and the heat.
- [ ] Temperatures of the charger, boost converter and regulator, and how much they warm TH1.
- [ ] Clock and data at the far end of the LED cable, at the intended speed.
- [ ] Bluetooth range in the prop.

## Before ordering

- [ ] **Look at the battery marks again.** The - is level with pin 3, but the charger's pin 1 triangle is close to it. There is no other clear space,
  so moving it further away means moving parts.
- [ ] **Work out JLC's placement corrections** for the parts listed as not worked out, including the DF57H connectors, in `board.yaml` under `export`. Use the method in
  `kicad_builder/docs/jlc.md`, then check every part in JLC's placement preview, especially on the back.
- [ ] Ask JLC about **the board's size (20 x 30 mm, with the module past the edge), panel rails, and parts close to the edges**. Revision A's notes
  list a 70 x 70 mm minimum for Standard assembly and 2.5 mm from parts to the edge ([rev-a/ordering.md](rev-a/ordering.md)).
- [ ] Check live stock. On 2026-11-29 the lowest were the BQ24074 (1,620), 2N7002W (5,376), TPS61023 (10,092) and B3U-3000P (13,548).
- [ ] Turn on `checks.release`, run every check, and export the order files.

## Firmware

- [ ] **Limit the LED current.** Start at 0.4 A in total ([rev-b.md](rev-b.md#how-much-led-current)).
- [ ] Use SPI for the LEDs: `LED_CLK` on GPIO7 and `LED_DATA` on GPIO15. Set `LED_EN` (GPIO11) high to turn on the 5 V, and
  **hold clock and data low before turning it off.**
- [ ] Map the motion sensor's axes. It is on the back, and its position and angle have changed since revision A.
- [ ] Follow revision A's rules for `PWR_HOLD` ([rev-a/STATUS.md](rev-a/STATUS.md), "For the firmware").
