# Schematic

Open `pcb/nerf_board.kicad_pro` in KiCad, or read `pcb/export/nerf_board.pdf`.

| Sheet | Blocks |
|---|---|
| USB-C, battery and charging | USB-C port, LiPo charger, battery input and voltage sense, battery thermistor |
| Soft power and 3.3 V | Soft-power latch, 3.3 V regulator |
| ESP32-S3 module, buttons, status LED and IMU | Module, RESET and BOOT buttons, IMU, status LED, UART test pads, M2 mounting holes |
| Switch inputs and audio | Trigger and switch inputs, speaker amplifier |
| LED power and outputs | Switched LED power, LED outputs 1 to 3 |

Parts in each block are wired together. A label either carries a signal to another block or names a wire. Power rails use
power symbols. The small "Power flags" blocks are only there for KiCad's electrical check.

## Changing it

**Do not edit the files in `pcb/` by hand: they are generated.** Change these instead:

- `design.py`: the circuit. `{TAG}` in a note is replaced with that part's number on the drawing.
- `sch_layout.py`: how each block is drawn.
- `mcu.py`: the rules for which module pin each signal may use. Move signals only with `pinmap --apply`, which rewrites
  `MCU_PINS` in `design.py`.

Close KiCad, then regenerate and check from `C:\Projects\AI_Design\kicad_builder` in PowerShell:

```powershell
$env:KICAD_BOARD = "C:\Projects\AI_Design\nerf_board"
.venv\Scripts\python.exe -c "from kicad_builder import schematic; schematic.main()"
.venv\Scripts\python.exe -m kicad_builder $env:KICAD_BOARD export erc netlist pdf bom
.venv\Scripts\python.exe -m kicad_builder $env:KICAD_BOARD jlc
```

These commands do not change the board layout. `build` regenerates the schematic **and replaces the board layout**, so never run
`build` or `all` once the board has been routed by hand.

## State on 2026-11-28

| Check | Result |
|---|---|
| Drawing self-check | 110 parts, all drawn. No wiring errors. No signals inside a block joined only by labels |
| All checks, with release on | **22 passed and 10 skipped.** None failed |
| KiCad electrical check (ERC) | 0 errors, 0 warnings |
| KiCad's netlist against `design.py` | All 334 pins in the design match. No net has only one pin |
| JLC parts against footprints | No footprint changes needed. Parts whose names cannot be compared need checking against drawings (TODO.md) |
| Without a JLC part | None. F1 (2.5 A) and R11 (3.6k) were chosen on 2026-11-29 |
| Not fitted | TH1, the board NTC |

The earlier three ERC warnings came from two KiCad symbols whose pin types did not suit this design. They were fixed in the
symbols (see Symbols), not hidden.

**The latch values changed on 2026-11-28:** R15 100k, C5 470 nF, and R14, R16 and R18 10k. The reasons and the simulations are in [STATUS.md](STATUS.md).

These checks show that the drawing matches the design. They do not prove that the design works: see
[TODO.md](TODO.md) for what still needs simulating, measuring and checking.

## Module pins

Chosen for the placement on 2026-11-28, using Espressif's ESP32-S3 datasheet v2.2. **Firmware must use these pins.** `MCU_PINS` in
`design.py` is the master copy.

| Signal | GPIO | Signal | GPIO | Signal | GPIO |
|---|---:|---|---:|---|---:|
| VBAT_SENSE | 9 | I2S_BCLK | 17 | AUX1 | 39 |
| LED_FAULT | 10 | I2S_LRCLK | 8 | MODE | 40 |
| LED_EN | 11 | I2S_DOUT | 16 | AUX2 | 41 |
| IMU_INT | 12 | AMP_SD | 6 | STATUS_LED | 38 |
| I2C_SCL | 13 | LED_DATA1 | 7 | USB_PGOOD | 14 |
| I2C_SDA | 1 | LED_DATA2 | 15 | TRIG_SENSE | 21 |
| PWR_HOLD | 47 | LED_DATA3 | 2 | CHG_STAT | 48 |

- Fixed pins: BOOT is GPIO0, USB is GPIO19 and 20, and UART0 is GPIO43 and 44. The spare pins are GPIO4, 5, 18 and 42.
- **GPIO39 to 41 are JTAG pads.** JTAG uses the USB connection by default, which frees them. Do not switch JTAG to these pads,
  or the MODE, AUX1 and AUX2 switches will interfere with it. Only inputs may use these pads.
- GPIO18 can glitch high at power-up, so only an input may use it.

## Details added while drawing the schematic

| Detail | Why |
|---|---|
| Charger EN1 is fed from VBUS through 100k / 100k | It selects the 500 mA USB mode. Feeding it from CHG_OUT would draw battery current through the pin all the time |
| 3.3k on the charger's ILIM | Leaving ILIM open disables charging, even when the 500 mA mode sets the limit |
| 10k pull-down on LED_EN, not 100k | Holds the LED switch off more firmly during reset. LED_EN is now on GPIO11. Its only listed power-up glitch is low, which keeps the LEDs off |
| 10k pull-up on BOOT (GPIO0), and 10k with 1 uF on EN | Espressif's schematic checklist |
| 22 ohm in series on USB D+ and D- | Espressif suggests starting with 22 or 33 ohm. Its optional capacitors are left out |
| 2k in series with the amplifier's SD_MODE | Limits the pin current if the control signal is ever above the amplifier's supply |
| 10k pull-up, 1k and 100 nF on MODE, AUX1 and AUX2 | Filters noise on the switch wires |
| UART0 test pads | In the [original concept](original-concept.md)'s pin plan |
| One 2-pin connector per switch (pin 1 = signal, pin 2 = ground) | Owner's request: each switch gets its own ground |

## Symbols

- **TPS2553:** added to the shared library as `parts:TPS2553DBV`, and checked against TI's pin table.
- **BMI270:** `parts:BMI270` in the shared library, copied from KiCad's BMI160 symbol. All 14 pin numbers and names match Bosch's Table 22
  (BST-BMI270-DS000-08). Four pin types were corrected. It is for I2C use only: SDO is an input, because it selects the address.
  Its footprint is `parts:Bosch_BMI270_LGA-14_3x2.5mm_P0.5mm`. KiCad's Bosch footprint has pads 0.2 mm longer than Bosch recommends, so
  this one uses Bosch's exact pads (section 8.3). Its 3D model is KiCad's, which has not been compared with Bosch's drawing.
- **MAX98357AETE+T:** now `parts:MAX98357AETE`, copied from KiCad's MAX98357A symbol. The pins match the datasheet. The exposed
  pad's pin type was corrected.
- **SN74LV1T125:** uses KiCad's 74AHCT1G125 symbol. The pin numbers and functions match TI's table.
- **DMP2035U:** uses KiCad's generic P-FET symbol, with pins 1 = gate, 2 = source and 3 = drain. The datasheet's top view
  shows the same positions, but the pin numbers come from the standard SOT-23 layout.
