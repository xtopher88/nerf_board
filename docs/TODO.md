# TODO

**Picking this up again? Read [STATUS.md](STATUS.md) first.** It has the current state, the simulation results so far and the
next steps.

Part numbers (J2, R11 and so on) are as drawn on the schematic of 2026-11-28. They can change when it is regenerated. The
names in brackets are the tags in `design.py`, which stay the same.

## Safety: before any battery is connected

- [ ] **VERIFY THE BATTERY POLARITY.** No battery was available when this was drawn. J2 (`J_BAT`) starts with SparkFun's
  polarity, and **there is no reverse-battery protection**, so a reversed pack can damage the board.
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
    wired for, not the polarity of any pack. This check is still needed.**
- [ ] Choose the battery fuse F1 (`F_BAT`): its rating, part and footprint. It depends on the pack, the 2 A connector and
  the wiring.
- [ ] Check that with no thermistor connected, the board does not charge.
- [ ] Check the thermistor limits against the cell's datasheet, then test them hot and cold (part-selection.md, 3.12). Use
  the external thermistor or the board NTC, **never both**.

## Before ordering boards

- [ ] Choose R11 (`R_ISET`), which sets the charge current. It is marked TBD. Choose it with the pack (part-selection.md,
  3.13).
- [ ] Decide the USB input limit. The schematic uses the charger's 500 mA USB mode.
- [x] Draw the Micro-Lock Plus footprints (505567-0271 and -0371). Done 2026-11-28 from Molex's drawing 5055670000-SD
  rev D3. Molex's 3D models line up with the pads and the board edge. They are in the shared library.
- [ ] Print the board at 1:1 and try real Micro-Lock plugs: fit, grip and release.
- [ ] Read Molex's current rating for Micro-Lock Plus. The drawing names the product specification 5055650000-PS.
- [x] Compare the USB-C, PH battery connector and button footprints with the makers' drawings. Done 2026-11-28. The
  battery connector and buttons match. USB-C has small differences, listed in its library record
  (`parts:HRO_TYPE-C-31-M-12`). All three now have 3D models.
- [ ] Compare the module footprint with the maker's drawing, and check the land patterns of the ICs and the 1206 capacitors.
- [x] USB-C connector: HRO TYPE-C-31-M-12 (owner, 2026-11-28). Its legs reach about 63 % through the 1.6 mm board. Molex
  217179-0001's reach about 38 %.
- [x] USB-C sticks out 0.50 mm past the board edge (owner, 2026-11-28).
- [ ] **Owner:** accept the USB-C pad differences, or change the footprint to match HRO. KiCad's pads are used for now. The main ones: the front leg slots are
  1.2 mm long (HRO 1.4, for 0.8 mm legs), and the contact pads end 0.53 mm further back.
- [ ] Allow for USB-C's 0.50 mm in the prop's opening.
- [ ] SN74LV1T125: confirm that its input may be driven while it is unpowered. The absolute maximum table has no input
  clamp to VCC, but nothing says outright that it is allowed.
- [ ] PESD5V0S1BA: check its clamping voltage, leakage and capacitance. No figures could be read from its datasheet.
- [ ] Check each part, and parts past the board edge, on JLC's site or in the order preview.

## Simulate before routing

- [ ] The soft-power latch with the JP1 fix: it must turn on, stay on, turn off and **stay off**, with USB both connected and
  disconnected.
- [ ] **IN PROGRESS ([STATUS.md](STATUS.md)): the present R15 and C5 are too fast.** Q1 peaks at 5.1 to 10.6 A, and in the worst
  case the charger could trip. New values have not been simulated yet.
- [ ] **Possible problem, not simulated: BAT54C leakage may stop the board staying off when hot** ([STATUS.md](STATUS.md)).
- [ ] The turn-on current: sizes R15 (`R_SOFT`) and C5 (`C_SOFT`) with C6, C24 and C25. It must not trip the charger. Use
  capacitance that falls with voltage (part-selection.md, 3.6), not a fixed 300 uF.
- [ ] LED switch-on into C20 (`C_VLED`) and the LED strips' own capacitors.

## Measure on the prototype

- [ ] VSYS dip at full volume with a low battery. C6, C24 and C25 give only about 135 to 160 uF (part-selection.md, 3.6).
- [ ] Off current. The estimate is 6.5 to 8.4 uA typical, and up to 11.5 uA plus small leakage.
- [ ] The battery cutoffs, with the real pack and LED cables.
- [ ] Reset, the bootloader buttons and the watchdog, on both USB and battery.
- [ ] Bluetooth range in the finished prop, at 8 to 10 ft.

## Layout

- [x] First placement: 30 x 66 mm with two M2 holes. `board.yaml` has the outline, anchors and regions.
- [x] Choose the movable MCU pins for that placement (`pinmap`, rules in `mcu.py`).
- [ ] **Owner:** accept or change the placement ([floor-plan.md](floor-plan.md), "For the owner to check"). Run `golden` only
  after that. Changing a chip or connector position can change the best pins.
- [x] Most part numbers stay off the printed board (owner, 2026-11-28). 86 of 105 are only on the assembly drawing, and the
  check allows up to 86.
- [x] Connector names, BOOT and RESET on the back (owner, 2026-11-28).
- [ ] Decide whether U1 (USB ESD) needs its own VBUS capacitor. The nearest is 11.2 mm away. Check ST's datasheet.
- [x] Make the no-track areas under SW1 and SW2, and the ground-only areas beside the Micro-Lock connectors, real rules that
  DRC checks.
- [x] 4-layer test route: complete, with no DRC errors ([floor-plan.md](floor-plan.md)). 4 of 8 runs were complete.
- [ ] Add a rule to the real board that keeps tracks and vias out from under the M2 screw heads. Only the test route has it now.
- [ ] Add VLED copper on a second layer and more VLED vias. At the 1.16 A limit, LED1's narrowest In2 copper could warm
  by about 30 C (IPC-2221 estimate).
- [ ] Decide how USB, I2S and the other B.Cu signals return to ground where they cross the gaps on In2.
- [ ] Set the placement limits in `checks.placement` once the placement is accepted. Until then those checks are skipped.
- [ ] Route the board, following "When routing for real" in [floor-plan.md](floor-plan.md). **Do not run `build` after that:** it
  replaces the board file.

## Documents

- [x] Rewrite README.md for the real design (2026-11-28). The original is now [original-concept.md](original-concept.md).
- [ ] Update README.md when its open items change: the status note, soft start, F1, R11, the battery polarity and the final
  routing. If connectors move, run `tools/readme_image.py` again. It uses the test route unless given another board.
