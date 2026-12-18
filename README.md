# Blaster FX Board

## Overview

The Blaster FX Board adds sound, lights and Bluetooth to a Nerf-style blaster, for cosplay and props. It fits inside the
blaster, runs from a single-cell LiPo battery and charges over USB-C. Pull the trigger to turn it on. The firmware can turn it off.

The board only senses the trigger and other switches. It does not drive flywheel or pusher motors.

| Feature | Details |
|---|---|
| **Processor** | ESP32-S3 module with Bluetooth LE and Wi-Fi, 16 MB of flash and 8 MB of PSRAM |
| **Sound** | Digital (I2S) mono amplifier for one speaker. Sounds are stored in the module's flash |
| **Lights** | One LED output with its own 5 V supply, for 4-wire APA102-type LEDs (clock and data). 3-wire WS2812B LEDs (data only) work too |
| **Switches** | Trigger and mode, each with its own connector |
| **Motion** | 3-axis accelerometer and 3-axis gyroscope |
| **Power** | 1S LiPo battery, USB-C charging, and trigger power-on |
| **Size** | **20 x 30 mm**, or 20 x 36 mm with the antenna. About 6.5 mm thick with parts. 4 layers, no mounting holes. USB-C is on the front and the other connectors are on the back |

## Status

**Revision B, the small board in this repository, has been built, and every feature of the board has been checked on it:**
power on and off, charging, sound, the LED output, the trigger and mode switches, the motion sensor, USB and Bluetooth.

> [!NOTE]
> **4-wire APA102-type LEDs (clock and data) are the default.** 3-wire WS2812B LEDs (data only) were first run on the board on
> 2026-12-17 and work. Their pulse timings have not been measured yet.

- **Firmware:** [firmware/](firmware/) (ESP-IDF). It has the drivers, the USB drive and console, firmware update by file, the
  Bluetooth link for the web pages, and the profile engine that runs the lights and sounds.
- **Measurements:** most figures below, such as currents, charge times and temperature limits, come from datasheets and
  calculations, not from measurements on the board.
- **Revision A** (30 x 46 mm) is on the `order-files-rev-a` branch, and [docs/rev-b.md](docs/rev-b.md) lists what changed.

## Web pages

Both pages are published on GitHub Pages. Scan a code with a phone's camera to open the page.

<table>
  <tr>
    <td align="center" width="50%">
      <a href="https://xtopher88.github.io/nerf_board/"><img src="docs/images/qr-desktop.png" width="200"
         alt="QR code for the desktop page, https://xtopher88.github.io/nerf_board/"></a><br>
      <b>Desktop page</b><br>
      Profile builder and simulator<br>
      <a href="https://xtopher88.github.io/nerf_board/">xtopher88.github.io/nerf_board</a>
    </td>
    <td align="center" width="50%">
      <a href="https://xtopher88.github.io/nerf_board/phone.html"><img src="docs/images/qr-phone.png" width="200"
         alt="QR code for the phone page, https://xtopher88.github.io/nerf_board/phone.html"></a><br>
      <b>Phone page</b><br>
      Setup, sounds, profiles and sensors<br>
      <a href="https://xtopher88.github.io/nerf_board/phone.html">xtopher88.github.io/nerf_board/phone.html</a>
    </td>
  </tr>
</table>

The pages connect to the board over Web Bluetooth. This works in Chrome and Edge on a computer and in Chrome on Android. It
does not work in Firefox or in Safari on an iPhone or iPad ([browsers](docs/firmware-plan.md#browsers)). The phone page has a
demo board, so you can try it without a board. [Design files](#design-files) describes what each page does.

## Board and connectors

### Front

<p align="center">
  <img src="docs/images/board-front.png" width="760"
       alt="Front of the board. The processor module fills most of it, with its antenna past the top edge. Below the module: USB-C in the middle of the bottom edge, and the status LED at the bottom right. The RESET (left) and BOOT (right) buttons are on the back, and their tips show past the bottom edge.">
</p>

*Computer render of the front, with the processor module and USB-C.*

### Back and connectors

<p align="center">
  <img src="docs/images/board-connectors.png" width="760"
       alt="Back of the board, with the antenna at the top. Left edge, top to bottom: LED, trigger. Right edge, top to bottom: speaker, mode, battery, with + BAT printed below the battery connector, a minus sign to its left, and the thermistor further down. The charger and the battery fuse are between the two edges. Bottom edge, left to right: BOOT button, USB-C (on the front), RESET button.">
</p>

*Computer render of the back, with every connector except USB-C. Left and right are swapped compared with the front. The
pale blue of the connectors comes from Molex's 3D models. The real ones are black.*

| Connector | Ref. | Pin 1 | Pin 2 | Pin 3 | Pin 4 | Connects to |
|---|---|---|---|---|---|---|
| **LED** | J6 | 5 V | Clock (CI) | Data (DI) | Ground | APA102-type LEDs. 3-wire WS2812-type LEDs: see [LED output](#led-output) |
| **SPEAKER** | J5 | Speaker + | Speaker - | | | Speaker. **Never connect either wire to ground** |
| **BATTERY** | J2 | Battery + | Not used | Battery - | | Protected 1S LiPo battery |
| **TRIGGER** | J3 | Signal | Ground | | | Trigger switch |
| **MODE** | J4 | Signal | Ground | | | Mode switch |
| **USB-C** | J1 | | | | | 5 V for charging, and USB data |

- **Finding pin 1:** with the board as pictured above (back view), pin 1 is at the antenna end of each left-edge connector and at
  the USB end of each right-edge connector. The [close-ups below](#pins-of-each-connector) number every pin.
- **Plugs:** Molex Pico-EZmate (78172 series), 1.2 mm pitch. They go on from above, with the cable leaving over the board's edge.
  Molex rates the 2-pin header for only **10 matings**, so do not unplug them often. How to remove them has not been checked.
- **Ready-made cables:** Molex's 36920 series has a plug at each end, so no crimping is needed. Cut one in half to make two leads.
  **The two halves may be wired in opposite order,** so check every lead with a meter from its plug contacts.
- **Wire:** use 28 AWG for the battery. Molex rates these connectors at 1.5 A per contact, and the board's limit is also 1.5 A, so
  **there is no margin.**
- **The speaker, trigger and mode plugs are identical.** The board has no room for their names, so use the pictures here and label
  your cables. The battery has 3 pins and the LEDs have 4.

> [!CAUTION]
> **Check the battery plug's polarity with a meter before connecting it.** The board has **no reverse-battery protection**, so a
> reversed battery can damage it. On the back, the **+** below the battery connector and the **-** beside it, level with
> pin 3, show how the board is wired, not how your plug is wired. The small triangle near the **-** is only the charger's pin 1
> mark.

### Pins of each connector

Close-ups of the back, seen the same way as the picture above, with the antenna at the top. The left column shows the
connectors on the left edge, and the right column shows those on the right edge. The small picture beside each close-up
shows where it is on the board.

<table>
  <tr>
    <td width="50%"><img src="docs/images/pins-led.png" width="400"
         alt="LED connector J6 on the left edge, top. From the antenna end down: pin 1 5 V, pin 2 CI (clock, or a second 3-wire strip), pin 3 DI (data), pin 4 ground."></td>
    <td width="50%"><img src="docs/images/pins-speaker.png" width="400"
         alt="Speaker connector J5 on the right edge, top. From the antenna end down: pin 2 speaker minus, pin 1 speaker plus."></td>
  </tr>
  <tr>
    <td><img src="docs/images/pins-trigger.png" width="400"
         alt="Trigger connector J3 on the left edge, below the LED connector. From the antenna end down: pin 1 signal, pin 2 ground."></td>
    <td><img src="docs/images/pins-mode.png" width="400"
         alt="Mode connector J4 on the right edge, middle. From the antenna end down: pin 2 ground, pin 1 signal."></td>
  </tr>
  <tr>
    <td valign="top">
      <b>Colours</b><br>
      Red: power (5 V, battery +)<br>
      Black: ground<br>
      Blue: signal or speaker<br>
      Grey: not connected
    </td>
    <td><img src="docs/images/pins-battery.png" width="400"
         alt="Battery connector J2 on the right edge, bottom. From the antenna end down: pin 3 battery minus, pin 2 not connected, pin 1 battery plus."></td>
  </tr>
</table>

The dots are on the board's solder pads, from the board file. The pins are numbered as on the board. A plug's own markings
may differ.

## How the board works

### Turning on and off

The board uses a *soft-power latch*: a transistor (Q1) that connects power to the main circuits.

1. **Off:** Q1 is off, so the processor, sound and lights have no power. The estimated battery drain is typically 6.5 to 8.4 uA.
2. **Turning on:** pulling the trigger turns on Q1, and the ESP32-S3 starts.
3. **Staying on:** the firmware sets its `PWR_HOLD` signal high. After that, the trigger can be released and used as a normal
   input. Until then, the trigger must stay pulled.
4. **Turning off:** the firmware waits for the trigger to be released, then sets `PWR_HOLD` low. It can do this after a
   period of inactivity, when the battery is low, or when the user asks.

USB power also turns the board on. **The board cannot turn off while USB is connected.**

Simulations set the latch's component values, so that turning on does not draw too much current and the board stays off
when it should, up to about 65 C. The latch works on the built boards. The 65 C limit and the off current come from the
simulations, not from measurements.

### Power

Everything, including the LEDs, runs from VSYS, after the power latch.

```text
USB-C ---> BQ24074 charger ---> Q1 (soft-power latch) ---> VSYS ---+---> 3.3 V regulator ---> ESP32-S3, motion sensor
              ^                                                    |
              | charges / supplies power                           +---> amplifier ---> speaker
              v                                                    |
Battery ---> F1 (fuse)                                             +---> 5 V boost converter ---> VLED ---> LEDs
```

| Supply | Voltage | Powers | On when |
|---|---|---|---|
| **VSYS** | Slightly below the battery voltage, or up to about 4.5 V on USB | 3.3 V regulator, amplifier and boost converter | The board is on |
| **3.3 V** | 3.3 V. It can fall when the battery is low | ESP32-S3, motion sensor and input pull-ups | The board is on |
| **VLED** | About 5 V (4.95 V nominal) | The LED output | The firmware turns on `LED_EN` |

A TLV75733P provides the 3.3 V supply. It is rated for up to 1 A, but its actual limit depends on battery voltage and heat.

**Choosing a battery:** use a protected pack that can supply 1.5 A continuously. That is also the most the fuse should carry
continuously, so the firmware must limit the total current used by the sound and LEDs. The pack must not be able to
deliver more than 35 A into a short, the most F1 can safely break.

**Fuse:** F1 is a 2 A, very fast, one-time fuse. At 25 C it must open within 5 seconds at 4 A, but **it may not open for
smaller overloads.** If it blows, find the fault, then fit the same type. Never use a larger or slower fuse.

### Charging and battery monitoring

The BQ24074 charges the battery and can power the processor and sound from USB at the same time.

- **USB current:** limited to 500 mA, shared between charging and the running board. Using the board slows charging.
- **Charge current:** about 250 mA (219 to 274 mA), set by R11 (3.6k) and limited by the USB current available. **The
  battery must allow at least 275 mA.** Batteries of about 380 to 760 mAh take an estimated 2 to 4 hours. Above about
  940 mAh, the charge timer could stop charging early.
- **Temperature:** the charger pauses when the on-board thermistor (TH1) reads too hot or too cold. The calculated range is
  about 3.5 to 47 C. **TH1 measures the board, not the battery,** and the actual limits vary. Many LiPo cells must not be
  charged above 45 C. Check the battery's datasheet.
- **Charge timer:** about 7.5 hours. It can run longer if the charger has to reduce its current.
- **Battery level:** the processor measures half the battery voltage with its analog-to-digital converter (ADC). It can also
  read the charging and USB power signals.

> [!CAUTION]
> **A warm board can let a cold battery charge, which can damage it.** Keep the battery close to the board, and do not charge it
> near or below freezing. **Never replace TH1 with a fixed resistor,** because that would remove the temperature check.

### Processor and Bluetooth

The ESP32-S3-WROOM-1-N16R8 module runs the sound, lights, switches and wireless connection. It supports Bluetooth LE and
2.4 GHz Wi-Fi. It does not support Bluetooth Classic, so it cannot work as a standard Bluetooth speaker (A2DP).

- **Antenna:** it is built into the module and extends 6 mm past the board. Leave room for it in the blaster, and keep
  the battery, wiring, speaker magnet and other metal away. Aim for 15 mm of clear space around it. The intended Bluetooth range is 2 to 4 ft.
- **Status LED:** one red LED, controlled by the firmware.
- **Test pads:** TXD0, RXD0 and GND give access to the startup log and can be used for recovery.

The [GPIO table](docs/schematic.md#module-pins) lists the pins that the firmware must use.

### Sound

The processor sends digital audio over I2S to a MAX98357A class-D amplifier, which drives one speaker.

- The amplifier plays the **left channel**, so the firmware must put its mono sound there. Its gain is 9 dB.
- The amplifier stays off until the firmware turns on `AMP_SD`, including during startup and reset.
- It runs from VSYS, so its maximum volume falls with the battery voltage. Its datasheet gives 0.93 W into 8 ohms at 3.7 V,
  with 10 % distortion (THD+N). A 4 ohm, 3 W speaker is planned, but the output with it has not been measured.
- **Both speaker wires are driven.** Keep them twisted together.
- There is no microSD card slot.

### LED output

The output is for **4-wire APA102-type LEDs** (APA102, SK9822, HD107S), which use separate clock and data wires. It is planned
for 5 to 10 LEDs. They are the default.

**3-wire WS2812-type LEDs** (WS2812B, WS2813, WS2811, SK6812, SK6812 RGBW) work too: 10 WS2812B LEDs were run on the board on
2026-12-17. Their pulse timings after the level shifter have not been measured yet. Connect 5 V to pin 1, the strip's data in to
pin 3 (DI) and ground to pin 4. Pin 2 (CI) can drive a second 3-wire strip. Choose the type in config.json, or on the phone page's
Setup tab: `"leds": { "type": "3-wire" }`. The type can be `"3-wire"` (WS2812B), `"4-wire"` (APA102) or a part number
([firmware/components/leds](firmware/components/leds/README.md#choosing-the-type-configjson)).

- **Power:** a TPS61023 boost converter makes about 5 V. Setting `LED_EN` low disconnects the LEDs' power, so there is no separate
  LED switch. LED power stays off during startup and reset.
- **Clock and data:** an SN74LVC2T45 raises both signals from 3.3 V to 5 V, because 5 V LEDs need a high level of at least about
  3.5 V. Each line also has a 100 ohm series resistor and ESD protection.
- **Turning off:** firmware should hold clock and data low before turning off LED power.
- **Limits:** a dead short on the 5 V output is limited to about 0.35 A, but **a smaller overload is not limited to a safe
  current.** The firmware must control the brightness.

Each LED uses about 60 mA at full white. **Start with a limit of 0.4 A for all the LEDs together,** which is 10 LEDs at about
two-thirds of full white. This leaves about 0.9 A of the 1.5 A limit for everything else. On USB without a battery, use
less: the charger takes at most 500 mA from USB, for the whole board.

### Switch inputs

Connect each switch between its signal and ground pins, so that it **closes when pressed**. Leave unused connectors empty.
Every input has ESD protection.

- **TRIGGER** turns the board on directly. Once the board is running, the firmware reads it as `TRIG_SENSE`.
- **MODE** goes to the processor. It has a 10k pull-up and a filter (1k and 100 nF) to reduce electrical noise. Its
  function is set by the firmware, and it cannot turn the board on.

### Motion sensing

A Bosch BMI270 combines a 3-axis accelerometer and a 3-axis gyroscope. The firmware uses it to detect movements such as
recoil, racking or holstering, and the phone page can show its readings. It connects over I2C at address `0x68`, and it can alert the processor through `IMU_INT`.
After every power-up or soft reset, the firmware must load Bosch's 8 KB configuration file into it.

### USB and programming

USB-C connects directly to the ESP32-S3 for programming and data. The data lines have ESD protection. The firmware shows
the board as a USB drive, for sounds and profiles, and as a USB serial console. To update the firmware, copy `firmware.bin` to
the drive's `system` folder ([firmware/components/usbdev](firmware/components/usbdev/README.md)).

To put the ESP32-S3 into bootloader mode, use either method:

- **USB already connected:** hold **BOOT**, tap **RESET**, then release **BOOT**.
- **Board off and USB disconnected:** hold **BOOT** while plugging in USB, then release **BOOT**.

**On battery power, pressing RESET turns the board off** unless the trigger is held.

## Design files

| Location | Contents |
|---|---|
| [Schematic PDF](pcb/export/nerf_board.pdf) | The complete schematic |
| [pcb/](pcb/) | KiCad 10 project. Its schematic and board files are generated, so [do not edit them by hand](docs/schematic.md#changing-it) |
| [design.py](design.py) and [board.yaml](board.yaml) | The circuit, and the board's size, placement and design rules |
| [docs/schematic.md](docs/schematic.md) | Schematic guide and GPIO table |
| [web/index.html](web/index.html) and [docs/blocks.md](docs/blocks.md) | [Published](https://xtopher88.github.io/nerf_board/). Profile builder (pages of blocks, in Blockly) and PC simulator (prototype): what the lights and sounds do for each button and motion. With a board connected over Bluetooth it sends the profile and its sounds, runs pages and start blocks on the board, shows which block each running page is at, and can send each edit live. Sounds are trimmed, levelled and sent as IMA ADPCM (a quarter of the size), and a Library panel adds shared sounds and profile packs ([blaster-fx-sounds](https://github.com/xtopher88/blaster-fx-sounds), not published yet). [docs/modes.md](docs/modes.md) is the earlier format, modes and rules |
| [web/phone.html](web/phone.html) | Phone page: connect to a board over Bluetooth and change its setup (LEDs, mounting), sounds and profiles, watch its sensors, and run and watch the profile on it. Its Sounds tab trims, levels and converts sounds, and has the same Library. [Published](https://xtopher88.github.io/nerf_board/phone.html); `?demo` runs it with no board |
| [docs/rev-b.md](docs/rev-b.md) | What changed for the small board, and how small it can go |
| [docs/part-selection.md](docs/part-selection.md) | Revision A's part choices. They still apply to the parts both revisions use |
| [docs/rev-a/](docs/rev-a/) | Revision A's status, layout, ordering and to-do notes |
| [docs/floor-plan.md](docs/floor-plan.md) | Placement and routing notes |
| [docs/STATUS.md](docs/STATUS.md) and [docs/TODO.md](docs/TODO.md) | Status and open work. Most of STATUS.md is from before the boards were built (2026-12-01): see [Status](#status) for where the board is now |
| [docs/original-concept.md](docs/original-concept.md) | The first concept, which is out of date but kept for reference |

The board is built with a separate tool, `kicad_builder`, and a shared KiCad parts library. Neither is included here, so
the files in this repository are not enough to regenerate the board. Some 3D models may also be missing when you open the project in KiCad.
