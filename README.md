# Blaster FX Board

## Overview

The Blaster FX Board adds sound, lights and Bluetooth to a Nerf-style blaster, for cosplay and props. It fits inside the
blaster, runs from a single-cell LiPo battery and charges over USB-C. Pull the trigger to turn it on. The firmware can turn it off.

The board only senses the trigger and other switches. It does not drive flywheel or pusher motors.

| Feature | Details |
|---|---|
| **Processor** | ESP32-S3 module with Bluetooth LE and Wi-Fi, 16 MB of flash and 8 MB of PSRAM |
| **Sound** | Digital (I2S) mono amplifier for one speaker. Sounds are stored in the module's flash |
| **Lights** | Three outputs for addressable LEDs, with shared power that can be switched off |
| **Switches** | Trigger, mode and two extra inputs, each with its own connector |
| **Motion** | 3-axis accelerometer and 3-axis gyroscope |
| **Power** | 1S LiPo battery, USB-C charging, and trigger power-on |
| **Size** | 30 x 46 mm, or 30 x 52 mm with the antenna. 4 layers, one M2 mounting hole. Connectors are on the back, 5.5 mm tall at most |

> [!WARNING]
> **This is a revision A design that has not been built or tested.** The schematic is complete, the board is routed, and
> the JLCPCB order files are ready, but a person has not reviewed the layout yet. **Before ordering, follow
> [docs/ordering.md](docs/ordering.md),** which includes checking every part in JLC's placement preview.
> **There is no firmware in this repository yet.** Figures below come from datasheets and calculations, not measurements.
> See [docs/STATUS.md](docs/STATUS.md) for progress.

## Board and connectors

### Front

<p align="center">
  <img src="docs/images/board-front.png" width="760"
       alt="Front of the board, with the processor module at the top and its antenna past the top edge. Right of the module, top to bottom: test pads, status LED. Below the module, on the left: USB wake jumper, LED power switch, fuse and the empty pads for the optional thermistor. In the middle: the mounting hole, with the charger below it. On the right: 3.3 V regulator and soft-power transistor. Bottom edge, left to right: RESET button, USB-C (on the back), BOOT button.">
</p>

*Computer render of the front, with the processor module, the two buttons and most of the power parts.*

### Back and connectors

<p align="center">
  <img src="docs/images/board-connectors.png" width="760"
       alt="Back of the board, with the connectors, and the antenna at the top. Left edge, top to bottom: trigger, mode, AUX1, AUX2, LED3. Right edge, top to bottom: LED1, LED2, speaker, battery, thermistor. Bottom edge, left to right: BOOT button, USB-C, RESET button. The mounting hole is near the middle.">
</p>

*Computer render of the back, where all the connectors are. Left and right are swapped compared with the front.*

| Connector | Ref. | Pin 1 | Pin 2 | Pin 3 | Connects to |
|---|---|---|---|---|---|
| **LED1** | J9 | LED power | Data | Ground | Addressable LEDs |
| **LED2** | J10 | LED power | Data | Ground | Addressable LEDs |
| **LED3** | J11 | LED power | Data | Ground | Addressable LEDs |
| **SPEAKER** | J8 | Speaker + | Speaker - | | Speaker. **Never connect either wire to ground** |
| **THERMISTOR** | J3 | Sensor | Ground | | 10k B3950 thermistor, touching the battery. **Needed for charging** |
| **BATTERY** | J2 | Battery + | Battery - | | Protected 1S LiPo battery |
| **TRIGGER** | J4 | Signal | Ground | | Trigger switch |
| **MODE** | J5 | Signal | Ground | | Mode switch |
| **AUX1** | J6 | Signal | Ground | | Extra switch, such as a magazine release |
| **AUX2** | J7 | Signal | Ground | | Extra switch, such as a slide |
| **USB-C** | J1 | | | | 5 V for charging, and USB data |

- **Finding pin 1:** with the board as pictured above (back view), pin 1 is at the antenna end of each left-edge connector and at
  the USB end of each right-edge connector.
- **Battery plug:** 2-pin JST PH, 2.0 mm pitch. JST rates it at 2 A with 24 AWG wire.
- **LED, speaker, thermistor and switch plugs:** Molex Micro-Lock Plus, 1.25 mm pitch. The LED outputs have 3 pins and the
  others have 2. **All the 2-pin plugs fit each other's connectors,** so check the labels before plugging anything in.
  Connector names are printed beside them. BOOT and RESET are named on the front, beside the buttons.

> [!CAUTION]
> **Check the battery's polarity with a meter before connecting it.** JST PH batteries do not all use the same polarity, and
> the board has **no reverse-battery protection**. A reversed battery can damage it. The **+** and **-** marks beside the
> battery connector show how the board is wired, not how your battery is wired. The board's wiring was
> checked against SparkFun and Adafruit batteries. Other brands may be wired the other way round.

## How the board works

### Turning on and off

The board uses a *soft-power latch*: a transistor (Q1) that connects power to the main circuits.

1. **Off:** Q1 is off, so the processor, sound and lights have no power. The estimated battery drain is typically 6.5 to 8.4 uA.
2. **Turning on:** pulling the trigger turns on Q1, and the ESP32-S3 starts.
3. **Staying on:** the firmware sets its `PWR_HOLD` signal high. After that, the trigger can be released and used as a normal
   input. Until then, the trigger must stay pulled.
4. **Turning off:** the firmware waits for the trigger to be released, then sets `PWR_HOLD` low. It can do this after a
   period of inactivity, when the battery is low, or when the user asks.

USB power also turns the board on, through solder jumper JP1. **The board cannot turn off while USB is connected** unless
JP1 is cut. Cutting it also stops the [bootloader buttons](#usb-and-programming) from working as described below.

Simulations set the latch's component values, so that turning on does not draw too much current and the board stays off
when it should, up to about 65 C. The results still need checking on a real board ([docs/STATUS.md](docs/STATUS.md)).

### Power

The LEDs have their own supply, separate from the processor and sound. Their current therefore does not pass through the
charger or Q1.

```text
USB-C ---> BQ24074 charger ---> Q1 (soft-power latch) ---> VSYS ---+---> 3.3 V regulator ---> ESP32-S3, motion sensor
              ^                                                    |
              | charges / supplies power                           +---> amplifier ---> speaker
              v
Battery ---> F1 (fuse) --- VBAT ---> LED power switch ---> VLED ---> LED1, LED2 and LED3
```

| Supply | Voltage | Powers | On when |
|---|---|---|---|
| **VSYS** | Slightly below the battery voltage, or up to about 4.5 V on USB | 3.3 V regulator and amplifier | The board is on |
| **3.3 V** | 3.3 V. It can fall when the battery is low | ESP32-S3, motion sensor and input pull-ups | The board is on |
| **VLED** | Slightly below the battery voltage. **It is not a 5 V supply** | All three LED outputs | The firmware turns on `LED_EN` |

A TLV75733P provides the 3.3 V supply. It is rated for up to 1 A, but its actual limit depends on battery voltage and heat.

**Choosing a battery:** use a protected pack that can supply 2 A continuously. That is also the limit of the battery
connector, so the firmware must limit the total current used by the sound and LEDs. The LED power switch limits only the
LEDs.

**Fuse:** F1 is a 2.5 A, very fast, one-time fuse. At room temperature it must open within 5 seconds at 5 A. **It does not
protect the 2 A connector from smaller overloads, and it cannot protect the chips from every short.** If it blows, find the
fault, then fit the same type. Never use a larger or slower fuse.

### Charging and battery monitoring

The BQ24074 charges the battery and can power the processor and sound from USB at the same time.

- **USB current:** limited to 500 mA, shared between charging and the running board. Using the board slows charging.
- **Charge current:** about 250 mA (219 to 274 mA), set by R11 (3.6k) and limited by the USB current available. **The
  battery must allow at least 275 mA.** Batteries of about 380 to 760 mAh take an estimated 2 to 4 hours. Above about
  940 mAh, the charge timer could stop charging early.
- **Battery temperature:** the charger pauses when the thermistor reads too hot or too cold. The calculated range is about
  3.5 to 47 C. **The actual limits vary, and many LiPo cells must not be charged above 45 C.** Check the battery's
  datasheet.
- **Charge timer:** about 7.5 hours. It can run longer if the charger has to reduce its current.
- **Battery level:** the processor measures half the battery voltage with its analog-to-digital converter (ADC). It can also
  read the charging and USB power signals.

> [!CAUTION]
> **The board is designed not to charge without a thermistor. Never use a fixed resistor to get around this,** because it
> would remove the temperature protection. Use either the external thermistor on J3 or the optional on-board
> thermistor (TH1), **never both**. Together, they could allow charging well below freezing. TH1 is not fitted. It is only
> for boards fixed to the battery, and **R13 must be removed before TH1 is fitted**. See section 3.12 of
> [docs/part-selection.md](docs/part-selection.md).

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

### LED outputs

The three outputs can run separate effects, such as muzzle, body and ammo-counter lights. They are designed for
**WS2812B-V6** LEDs, which work down to 3.3 V. **Many other LEDs and strips need more voltage,** so check before
buying. SK6812 LEDs, for example, need at least 3.7 V.

- **Data:** each output has an SN74LV1T125 buffer, a 330 ohm series resistor and ESD protection.
- **Power:** one TPS2553 switch powers all three outputs. It limits their **combined** current to about 1.0 to 1.16 A.
- **Faults:** a short circuit on one output can turn off all three. The switch reports faults to the processor through `LED_FAULT`,
  but cannot show which output caused one.
- **When it is off:** LED power is off when the board is off, and during startup and reset. Firmware must hold the
  data signals low before it turns off LED power. It can also turn the LEDs off early on a low battery while the rest
  of the board keeps running.
- **On USB:** LED power comes from the battery side of the charger, so it can interfere with charging. Firmware must keep it
  off while USB is connected, or if there is no battery.

Each LED uses about 36 mA at full white. To stay within the planned 2 A total, the starting limits for **all three outputs
combined** are:

| Sound | LED current | LEDs at full white |
|---|---:|---:|
| Loud | 0.5 A | 13 |
| Quiet or off | 1.0 A | 27 |

More LEDs can be used if the firmware limits their brightness. These limits assume a 2 A battery. Smaller
batteries need lower limits.

### Switch inputs

Connect each switch between its signal and ground pins, so that it **closes when pressed**. Leave unused connectors empty.
Every input has ESD protection.

- **TRIGGER** turns the board on directly. Once the board is running, the firmware reads it as `TRIG_SENSE`.
- **MODE, AUX1 and AUX2** go to the processor. Each has a 10k pull-up and a filter (1k and 100 nF) to reduce electrical
  noise. Their functions are set by the firmware, and they cannot turn the board on.

### Motion sensing

A Bosch BMI270 combines a 3-axis accelerometer and a 3-axis gyroscope. The firmware could use it to detect movements such as
recoil, racking or holstering. It connects over I2C at address `0x68`, and it can alert the processor through `IMU_INT`.
After every power-up or soft reset, the firmware must load Bosch's 8 KB configuration file into it.

### USB and programming

USB-C connects directly to the ESP32-S3 for programming and data. The data lines have ESD protection. Firmware
could also use USB to let users copy sound files onto the board.

To put the ESP32-S3 into bootloader mode, with **JP1 closed (as built)**, use either method:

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
| [docs/part-selection.md](docs/part-selection.md) | Part choices, calculations and limits |
| [docs/floor-plan.md](docs/floor-plan.md) | Placement and routing notes |
| [docs/STATUS.md](docs/STATUS.md) and [docs/TODO.md](docs/TODO.md) | Current progress and open work |
| [docs/original-concept.md](docs/original-concept.md) | The first concept, which is out of date but kept for reference |

The board is built with a separate tool, `kicad_builder`, and a shared KiCad parts library. Neither is included here, so
the files in this repository are not enough to regenerate the board. Some 3D models may also be missing when you open the project in KiCad.
