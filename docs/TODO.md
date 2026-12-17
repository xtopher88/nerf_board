# TODO: revision B

Read [STATUS.md](STATUS.md) first. Revision A's list is in [rev-a/TODO.md](rev-a/TODO.md). Many of its prototype tests still apply.

**The first boards have been built (tested since 2026-12-10), and every feature of the board works.** Most of this list was written
before the order. An item still open here is not recorded as done: tick it when it is confirmed.

## Not tested yet

- [ ] **3-wire WS2812-type LEDs.** Only 4-wire APA102-type LEDs have been used. Try a WS2812B or SK6812 strip with its data on J6 pin 3
  (DI), check the pulse timings after the level shifter ([leds README](../firmware/components/leds/README.md#to-measure-on-hardware), item 5),
  then a second strip on pin 2 (CI).
- [ ] Offer the 3-wire types on the phone page's Setup tab. It offers only APA102 for now.

## Safety: before connecting a battery

- [ ] **Check the new battery plug's polarity with a meter.** It is a different connector from revision A's, so the earlier polarity check does
  not cover it. J2 pin 1 is +, pin 2 is unused and pin 3 is -. **There is no reverse-battery protection.**
- [ ] **Test which plugs fit where.** Try the 2-pin, 3-pin and 4-pin plugs in each size of connector, with no battery connected.
- [ ] **Check every lead with a meter from its plug contacts before connecting a battery,** then label + and -. Molex's 36920 cables have
  a plug at each end, and the two halves of a cut cable may be wired in opposite order. Their wire colours are not known.
- [ ] **Use 28 AWG battery wire.** Molex then rates the Pico-EZmate at 1.5 A per contact. The board's limit is also 1.5 A, so there is
  no margin.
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

- [x] Check the Pico-EZmate footprints against Molex's drawing (781710000-SD rev A, 2026-11-30). **Pin 1 and every pad dimension match.**
- [ ] **Decide about the copper under the connectors** ([trials](rev-b.md#copper-under-the-connectors-trials-2026-12-01)). Molex does not recommend it there.
  Molex's pattern is also for a 1.0 mm board and a 0.1 mm stencil. This board is 1.6 mm. Tried on 2026-12-01: no copper at all does not route
  with this placement. No vias there does, but costs the charger path (306 A/mm2). On the prototype, look for tilted connectors and check plug fit.
- [ ] **Try real Pico-EZmate plugs and cables:** fit and remove each one, with its neighbours plugged in. Find out how they are meant to
  come out. Molex's 2-pin header sheet gives only 10 matings.
- [x] 3-pin header plating (C564183): Molex's drawing gives gold contacts for every size. JLC's listing says tin.
- [x] Module footprint: it matches Espressif's Figure 11-1 (datasheet v1.8, 2026-11-30), except that its centre pad is one 3.9 mm square.
  The figure shows nine 0.9 mm squares. The nine paste openings match.
- [ ] **Module temperature:** its centre pad has 5 ground vias. The figure shows 12.
- [x] Compare land patterns with the makers' drawings (2026-11-30). Distances are from the middle of the part, along the leads. Coverage
  is worked out from nominal sizes.
  - **U1 (USBLC6-2P6) and U8 (SN74LVC2T45) now have the makers' land patterns** (2026-12-01, below).
  - F1: covers the terminals. Its pads reach 0.16 mm further in than Littelfuse's and are 0.14 mm narrower.
  - D1, D2 and Q2: cover the leads. The pads are narrower than onsemi's (0.45 mm, not 0.7 mm) and reach 0.15 mm less past the lead tips than JCET's.
  - U7 (TPS61023): within 0.03 mm of TI's along the leads, and 0.05 mm wider. L1: the same as cjiang's along its length, and 0.4 mm wider in total.
    D4 to D7: the same as Nexperia's, including the paste.
  - The B3U-3000P was compared with Omron's earlier: its pads are 0.1 mm wider in total than the nominal drawing, which is within the tolerance.
- [x] **U1's and U8's pads** (owner, 2026-12-01). U1 has ST's pads and the USB pair passes through it, as in ST's Figure 18. U8 has TI's pads.
  The board was re-routed from the same placement ([rev-b.md](rev-b.md#footprint-change-2026-12-01)).
- [ ] **Check U1 in KiCad:** the GND and VBUS tracks in the gap between its pad rows, and the USB pair passing through it.
- [x] Inductor: cjiang gives 5.0 A (Max column) and 5.6 A typical saturation, and 4.8 A heating current. An overload could peak at about 5.1 A.
- [ ] **Output capacitors:** read the 22 uF 25 V curve at 5 V. TI needs at least 4 uF in total after its losses.
- [ ] **APA102 limits:** the values used came from LED sellers' copies of the datasheet. Check them for the LEDs you buy.

## Simulate or measure

- [ ] The VSYS dip when the LEDs, sound and radio draw current together. There is much less bulk capacitance than in revision A.
- [ ] The LED converter: 5 V at 0.4 A and 0.6 A on a low battery, its ripple, start-up, overload and short circuit, and the heat.
- [ ] Temperatures of the charger, boost converter and regulator, and how much they warm TH1.
- [ ] Clock and data at the far end of the LED cable, at the intended speed.
- [ ] Bluetooth range in the prop.

## Before ordering again

These were open before the first order. Check them again before the next one.

- [ ] **Look at the battery marks again.** The - is level with pin 3, but the charger's pin 1 triangle is close to it. There is no other clear space,
  so moving it further away means moving parts.
- [x] Check every part in JLC's placement preview ([ordering.md](ordering.md)). The owner did this on 2026-11-30. D1, D2 and U7 were turned 180
  degrees, and every other part looked right.
- [ ] **In the order itself, check that D1, D2 and U7 are right:** either turned by hand with the old CPL, or not touched with the new CPL. Never both.
- [ ] **Choose the via covering:** epoxy filled and capped (with a note about the 8 holes in U2 and U6, which the drill file calls component
  holes), or tented. Not ink plugged.
- [ ] Ask JLC about **the board's size (20 x 30 mm, with the module past the edge), panel rails, and parts close to the edges**. Revision A's notes
  list a 70 x 70 mm minimum for Standard assembly and 2.5 mm from parts to the edge ([rev-a/ordering.md](rev-a/ordering.md)).
  **The connector bodies are 0.14 mm inside the left and right edges,** so ask about panel tabs and V-cuts beside them.
- [ ] **Check the charger's stock (C54313).** It was 1,620 on 2026-11-29 and 533 on 2026-11-30.
- [ ] Check live stock. On 2026-11-29 the lowest were the BQ24074 (1,620), 2N7002W (5,376), TPS61023 (10,092) and B3U-3000P (13,548).
  On 2026-11-30 the Pico-EZmate headers had 33,789 (2-pin), 13,915 (3-pin) and 13,125 (4-pin).
- [ ] Turn on `checks.release`, run every check, and export the order files.

## Firmware

The proposed feature set, structure and order of work are in [firmware-plan.md](firmware-plan.md). Its decisions are open.

How the lights and sounds react to the buttons and motion is proposed in [modes.md](modes.md) (2026-12-07), with a profile builder and
simulator in [web/index.html](../web/index.html) that runs on a PC with no hardware. M3 (LED groups), M4 (calibrated mounting) and M5 (one
C++ engine) are decided; M1, M2, M6 and M7 are open. The engine is in [firmware/components/engine](../firmware/components/engine/README.md)
(2026-12-08). It is tested on the PC, runs in the pages, and runs on the board since 2026-12-15.

The firmware is in [firmware/](../firmware/README.md) (started 2026-12-03). It runs on the revision B boards since 2026-12-10, and
every feature of the board has been checked with it. Each component's README lists the detailed checks and measurements. Two latch
choices are open (D13, D14 in the plan).

- [x] **Limit the LED current.** Start at 0.4 A in total ([rev-b.md](rev-b.md#how-much-led-current)). The `leds` limiter: 400 mA on battery, 150 mA on USB.
- [x] Use SPI for the LEDs: `LED_CLK` on GPIO7 and `LED_DATA` on GPIO15. Set `LED_EN` (GPIO11) high to turn on the 5 V, and
  **hold clock and data low before turning it off.**
- [ ] Map the motion sensor's axes. It is on the back, and its position and angle have changed since revision A. The calibration
  (`imu.mount` in `config.json`) corrects any angle, but check its result on a real board: tip the nose up and the pitch should rise.
- [x] Connect the engine to the drivers (done 2026-12-15, `main/player.cpp`; [engine README](../firmware/components/engine/README.md#using-it-on-the-board)): load
  `config.json` and the profile, `inputs.cpp` onto `ButtonFsm` (no release for the turn-on pull), `imu.cpp` onto the engine's mounting and
  filter (fixes the pitch sign), and the LED frame loop.
- [ ] CI on GitHub Actions: `host_test.py`, `fw_pins.py --check`, `web_embed.py --check`, and an `idf.py build`.
- [x] Follow revision A's rules for `PWR_HOLD` ([rev-a/STATUS.md](rev-a/STATUS.md), "For the firmware").
