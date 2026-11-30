# TODO

> **Revision A (30 x 46 mm), kept as it was on 2026-11-29.** Its files are on the branch `order-files-rev-a`. For the current board, see [STATUS.md](../STATUS.md).

**Picking this up again? Read [STATUS.md](STATUS.md) first.** It has the current state, the simulation results so far and the
next steps.

Part numbers (J2, R11 and so on) are as drawn on the schematic of 2026-11-28. They can change when it is regenerated. The
names in brackets are the tags in `design.py`, which stay the same.

## Safety: before any battery is connected

- [x] **Battery polarity checked by the owner (2026-11-29)** against SparkFun and Adafruit batteries. Other suppliers' packs can be
  wired the other way round, so **check each new type with a meter.** J2 (`J_BAT`) uses SparkFun's polarity, and **there is no
  reverse-battery protection**, so a reversed pack can damage the board.
  - As drawn: **J2 pad 1 = + and pad 2 = -**, using the pad numbers of KiCad's `JST_PH_S2B-PH-SM4-TB` footprint.
  - **The pad numbers are a trap.** SparkFun's own KiCad footprint numbers these two pads the other way round. Its LiPo
    symbol (`Conn_01x02_JST_P2.0mm_Horizontal_SMD_LiPo`) has pad 1 = - and pad 2 = +. Turned to match KiCad's footprint,
    SparkFun's pad 2 is KiCad's pad 1. SparkFun's
    [battery guide](https://learn.sparkfun.com/tutorials/single-cell-lipo-battery-care/all) agrees: pin 1 is + (red wire).
  - KiCad's pad 1 is JST's circuit 1 (JST's PH catalogue, checked 2026-11-28). JST does not define which circuit is +, so this
    does not settle the polarity.
  - To check: hold the real pack's plug against a bare board, or a 1:1 print of the layout. With a meter on the pack, make
    sure its + contact lines up with J2 pad 1. Check every pack type. SparkFun says one version of its own Thing Plus
    RP2350 board has the connector reversed.
  - The **+** and **-** marks are printed on the back, in line with J2's pads (2026-11-28). **They show the polarity the board is
    wired for, not the polarity of any pack.**
- [x] Battery fuse F1 (`F_BAT`): Littelfuse 046602.5NRHF, 2.5 A very fast, 1206 (2026-11-29). It must open within 5 s at
  5 A, the charger's absolute maximum. **It cannot protect the chips from every short** (part-selection.md, 3.15).
- [ ] Check the pack against F1. A short must stay below 50 A, so the pack, its wiring and J2 must total at least about
  60 mohm.
- [ ] **Firmware:** keep the average battery current at or below 1.8 A (about 1.5 A if it is hot near F1), and peaks at or
  below 2 A. F1 does not protect the 2 A connector from smaller overloads.
- [ ] Check that with no thermistor connected, the board does not charge.
- [ ] Check the thermistor limits against the cell's datasheet, then test them hot and cold (part-selection.md, 3.12). Use
  the external thermistor or the board NTC, **never both**.

## Before ordering boards

- [x] R11 (`R_ISET`): 3.6k, 247 mA typical (owner, 2026-11-29: start at 250 mA).
- [ ] Check the pack against R11. The cell must allow 274 mA. Packs over about 940 mAh need a longer charge timer, so a
  larger R9 (part-selection.md, 3.13).
- [x] F1 and R11 are in `pcb/` (2026-11-29).
- [x] JLCPCB order files made, and `checks.release` turned on (2026-11-29).
- [ ] **Owner:** work through [ordering.md](ordering.md). Check every part in JLC's placement preview, especially on the
  back, and ask JLC about the rails and the parts at the edges. Do both before paying.
- [ ] Decide the USB input limit. The schematic uses the charger's 500 mA USB mode.
- [x] Draw the Micro-Lock Plus footprints (505567-0271 and -0371). Done 2026-11-28 from Molex's drawing 5055670000-SD
  rev D3. Molex's 3D models line up with the pads and the board edge. They are in the shared library.
- [ ] Print the board at 1:1 and try real Micro-Lock plugs: fit, grip and release.
- [ ] Read Molex's current rating for Micro-Lock Plus. The drawing names the product specification 5055650000-PS.
- [x] Compare the USB-C, PH battery connector and button footprints with the makers' drawings. Done 2026-11-28. The
  battery connector and buttons match. USB-C has small differences, listed in its library record
  (`parts:HRO_TYPE-C-31-M-12`). All three now have 3D models.
- [ ] Compare the module footprint with the maker's drawing, and check the land patterns of the ICs and the 1206 capacitors.
  The module and IC pads were compared with **JLC's own footprints** on 2026-11-29. Every numbered pad lands on the right
  one, and the pin names match wherever JLC gives them (not for U1). This is not a check against the makers' drawings.
- [x] USB-C connector: HRO TYPE-C-31-M-12 (owner, 2026-11-28). Its legs reach about 63 % through the 1.6 mm board. Molex
  217179-0001's reach about 38 %.
- [x] USB-C sticks out 0.50 mm past the board edge (owner, 2026-11-28).
- [ ] **Owner:** accept the USB-C pad differences, or change the footprint to match HRO. KiCad's pads are used for now. The main ones: the front leg slots are
  1.2 mm long (HRO 1.4, for 0.8 mm legs), and the contact pads end 0.53 mm further back.
- [ ] Allow for USB-C's 0.50 mm in the prop's opening.
- [x] SN74LV1T125 input while unpowered: read in the datasheet (SCLS745D) on 2026-11-29. Its inputs are rated 0 to 5.5 V and clamp only
  below ground (8.3.1), so there is no clamp path from the input to VCC. TI gives no power-off (Ioff) rating, so keep holding
  DATA low before turning VLED off.
- [x] PESD5V0S1BA (TECH PUBLIC, read from its scanned datasheet on 2026-11-29): 0.1 uA maximum leakage at 5 V, 35 pF typical
  at 0 V, and it clamps at 7.0 V typical at 10 A and 9.0 V at 20 A (8/20 us), all at 25 C. Leakage when hot is not given.
- [ ] Check each part, and parts past the board edge, on JLC's site or in the order preview. **Parts are now on both sides:** check
  the price, and every back-side part's rotation.

## Simulate before routing

- [x] **New latch values, agreed by the owner on 2026-11-28 and now in the design:** R15 100k, C5 470 nF (C92361), and R14, R16 and
  R18 10k ([STATUS.md](STATUS.md)).
- [x] The soft-power latch with the JP1 fix, on battery: the new values turn on, stay on, turn off and stay off, up to 65 C
  in the modelled worst case. They fail at 85 C in the worst case. The owner does not require staying off above 65 C. USB waking the board and then being removed was run at 25 C only.
- [ ] USB connected and removed while the firmware holds the board on: not simulated.
- [x] The turn-on current with capacitance that falls with voltage (part-selection.md, 3.6). With R15 and C5 at their low ends, the
  new values use at most 61 % of the charger's limit.
- [ ] Firmware: decide when it may set `PWR_HOLD` after a reset, so that a low-voltage reset during turn-off cannot switch the board
  back on, but a normal reset does not switch it off ([STATUS.md](STATUS.md)).
- [ ] Optional: a low-power mode when the board is on and hot. The ESP32 cannot read the battery temperature on this board
  ([STATUS.md](STATUS.md)).
- [x] The battery-connection current against F1: about 17 A peak with a 150 mohm source. At most about 1 % of F1's melting
  I2t, even with a 50 mohm source.
- [ ] The battery-connection current against the pack's own protection, once a pack is chosen.
- [x] 100k pull-downs on LED_DATA1 to LED_DATA3 (R39 to R41): added 2026-11-29. They hold the buffer inputs low while the MCU
  is in reset. VLED can stay up then, because this TPS2553 does not discharge its output.
- [x] LED_DATA3 and STATUS_LED pin swap: tried and not applied ([STATUS.md](STATUS.md)).
- [x] The label limit is now 90 (owner, 2026-11-29).
- [x] **IMU: Bosch BMI270 only** (owner, 2026-11-29). Pins 2 and 3 are open, and the address is 0x68.
- [ ] **Firmware: the BMI270 driver.** Load Bosch's 8 KB configuration file after every power-up or soft reset, and check that it
  loaded (INTERNAL_STATUS). Match the sensor's axes to the prop. **The IMU is now on the back,** so its axes are different.
- [ ] VSYS dip under a sudden load.
- [ ] LED switch-on into C20 (`C_VLED`) and the LED strips' own capacitors.

## Measure on the prototype

- [ ] VSYS dip at full volume with a low battery. C6, C24 and C25 give only about 135 to 160 uF (part-selection.md, 3.6).
- [ ] Off current. The estimate is 6.5 to 8.4 uA typical, and up to 11.5 uA plus small leakage.
- [ ] The battery cutoffs, with the real pack and LED cables.
- [ ] Reset, the bootloader buttons and the watchdog, on both USB and battery.
- [ ] Bluetooth range in the finished prop, at 8 to 10 ft. LED1's connector is now 3 mm below the antenna edge, so test it with the
  LED wires connected.

## Layout

- [x] First placement: 30 x 66 mm with two M2 holes (git commit 134e01d).
- [x] **Second placement (owner's request, 2026-11-29):** 30 x 46 mm, all connectors on the back, one M2 hole near the middle.
- [x] Choose the movable MCU pins for the first placement (`pinmap`, rules in `mcu.py`). They did not change for the second one.
- [ ] Optional: run `pinmap --optimize` for the 46 mm board. It would change firmware pins, so the owner must agree first.
- [ ] **Owner:** accept or change the placement ([floor-plan.md](floor-plan.md), "For the owner to check"). Run `golden` only
  after that. Changing a chip or connector position can change the best pins.
- [x] Most part numbers stay off the printed board (owner, 2026-11-28). 90 are only on the assembly drawing, and the check
  allows up to 90 (it was 86 until 2026-11-29).
- [x] Connector names on the back, beside the connectors. BOOT and RESET are now named on the front, with the buttons.
- [ ] Decide whether U1 (USB ESD) needs its own VBUS capacitor. The nearest is 11.2 mm away. Check ST's datasheet.
- [x] Make the no-track areas under SW1 and SW2, and the ground-only areas beside the Micro-Lock connectors, real rules that
  DRC checks.
- [x] Keep tracks and vias out from under the M2 screw head. The rule area is now in the real board (`SCREW_H_MID`).
- [x] VLED copper on a second layer (F.Cu) and more VLED vias. LED1's narrowest In2 copper went from 1.12 to 1.77 mm.
- [ ] Decide how B.Cu signals return to ground where they cross the gaps on In2. The USB pair crosses one gap on its way up the board.
- [ ] Check the charger, LED switch and Q1 for heat on the smaller board.
- [ ] Set the placement limits in `checks.placement` once the placement is accepted. Until then those checks are skipped.
- [x] Route the board (2026-11-29): 0 DRC errors, 0 open connections. **Do not run `build` now:** it would replace the board file.
- [ ] **Owner:** review the routed board in KiCad.

## Documents

- [x] Rewrite README.md for the real design (2026-11-28). The original is now [original-concept.md](../original-concept.md).
- [ ] Update README.md when its open items change: the status note, soft start, the battery polarity and the final
  routing. After any layout change, run `tools/readme_image.py` again. It makes the front and back pictures
  from the real board unless given another one.
