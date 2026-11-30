# Schematic

Open `pcb/nerf_board.kicad_pro` in KiCad, or read `pcb/export/nerf_board.pdf`.

| Sheet | Blocks |
|---|---|
| USB-C, battery and charging | USB-C port, LiPo charger, battery input and voltage sense |
| Soft power and 3.3 V | Soft-power latch, 3.3 V regulator |
| ESP32-S3 module, buttons, status LED and IMU | Module, RESET and BOOT buttons, IMU, status LED, UART test pads |
| Switch inputs and audio | Trigger and switch inputs, speaker amplifier |
| LED 5 V supply and output | 5 V boost converter, LED output (clock and data) |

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
`build` or `all` on this project. To change the layout, see [floor-plan.md](floor-plan.md), "Making the layout again".

## State on 2026-11-30 (revision B)

86 parts, all drawn. ERC has no violations, and all 278 pins match `design.py`. Every part that gets fitted has a JLC part
number. See [STATUS.md](STATUS.md). The latch values and the reasons for them are in [rev-a/STATUS.md](rev-a/STATUS.md), and
revision B's simulation results are in [rev-b.md](rev-b.md#simulated-power-latch).

## Module pins

Chosen for the placement on 2026-11-28, using Espressif's ESP32-S3 datasheet v2.2. **Firmware must use these pins.** `MCU_PINS` in
`design.py` is the master copy.

| Signal | GPIO | Signal | GPIO | Signal | GPIO |
|---|---:|---|---:|---|---:|
| VBAT_SENSE | 9 | I2S_BCLK | 17 | MODE | 40 |
| LED_EN | 11 | I2S_LRCLK | 8 | STATUS_LED | 38 |
| IMU_INT | 12 | I2S_DOUT | 16 | USB_PGOOD | 14 |
| I2C_SCL | 13 | AMP_SD | 6 | TRIG_SENSE | 21 |
| I2C_SDA | 1 | **LED_CLK** | 7 | CHG_STAT | 48 |
| PWR_HOLD | 47 | **LED_DATA** | 15 | | |

- **Compared with revision A:** every signal that remains is on the same pin. LED_CLK and LED_DATA are new, and use the pins that had
  LED_DATA1 and LED_DATA2. AUX1, AUX2, LED_DATA3 and LED_FAULT are gone. The pins were not chosen again for this layout.
- Fixed pins: BOOT is GPIO0, USB is GPIO19 and 20, and UART0 is GPIO43 and 44. The spare pins are GPIO2, 4, 5, 10, 18, 39, 41 and 42.
- **GPIO39 to 42 are JTAG pads.** JTAG uses the USB connection by default, which frees them. Do not switch JTAG to these pads,
  or the MODE switch, on GPIO40, will interfere with it. Only inputs may use these pads.
- GPIO18 can glitch high at power-up, so only an input may use it.

## Details added while drawing the schematic

| Detail | Why |
|---|---|
| Charger EN1 is fed from VBUS through 100k / 100k | It selects the 500 mA USB mode. Feeding it from CHG_OUT would draw battery current through the pin all the time |
| 3.3k on the charger's ILIM | Leaving ILIM open disables charging, even when the 500 mA mode sets the limit |
| 10k pull-down on LED_EN, not 100k | Holds the LED boost converter off more firmly during reset. LED_EN is now on GPIO11. Its only listed power-up glitch is low, which keeps the LEDs off |
| 10k pull-up on BOOT (GPIO0), and 10k with 1 uF on EN | Espressif's schematic checklist |
| 22 ohm in series on USB D+ and D- | Espressif suggests starting with 22 or 33 ohm. Its optional capacitors are left out |
| 2k in series with the amplifier's SD_MODE | Limits the pin current if the control signal is ever above the amplifier's supply |
| 10k pull-up, 1k and 100 nF on MODE | Filters noise on the switch wires |
| UART0 test pads | In the [original concept](original-concept.md)'s pin plan |
| One 2-pin connector per switch (pin 1 = signal, pin 2 = ground) | Owner's request: each switch gets its own ground |

## Symbols

- **TPS61023:** added to the shared library as `parts:TPS61023DRL`, and checked against TI's pin table (SLVSF14B, section 5).
- **SN74LVC2T45:** uses KiCad's own symbol. Its pin numbers match TI's table. Its two channels are the same. Data uses pins 2
  and 7, and clock uses pins 3 and 6, so that the lines do not cross on the board. The module and connector pins are unchanged.
- **Module footprint:** `parts:Espressif_ESP32-S3-WROOM-1_NoVias` is KiCad's footprint without the 12 vias in its centre pad, so that
  parts fit behind it. The router adds its own ground vias there. The pads have not been compared with Espressif's drawing.
- **BMI270:** `parts:BMI270` in the shared library, copied from KiCad's BMI160 symbol. All 14 pin numbers and names match Bosch's Table 22
  (BST-BMI270-DS000-08). Four pin types were corrected. It is for I2C use only: SDO is an input, because it selects the address.
  Its footprint is `parts:Bosch_BMI270_LGA-14_3x2.5mm_P0.5mm`. KiCad's Bosch footprint has pads 0.2 mm longer than Bosch recommends, so
  this one uses Bosch's exact pads (section 8.3). Its 3D model is KiCad's, which has not been compared with Bosch's drawing.
- **MAX98357AETE+T:** now `parts:MAX98357AETE`, copied from KiCad's MAX98357A symbol. The pins match the datasheet. The exposed
  pad's pin type was corrected.
- **DMP2035U:** uses KiCad's generic P-FET symbol, with pins 1 = gate, 2 = source and 3 = drain. The datasheet's top view
  shows the same positions, but the pin numbers come from the standard SOT-23 layout.
