# Firmware plan

Started 2026-12-03. **The firmware is in [`firmware/`](../firmware/README.md)** (started 2026-12-03). It runs on the revision B boards since
2026-12-10, and every feature of the board has been checked with it. Only 4-wire APA102-type LEDs have been used; 3-wire
WS2812-type LEDs have not been tested. The rest of this page is a proposal: the feature set, how the firmware could be built, and the order in which
to build it while the board is designed, ordered and assembled. Nothing here is decided until it is in [Decisions](#13-decisions-for-the-owner).

The pin numbers come from `MCU_PINS` in `design.py` ([schematic.md](schematic.md#module-pins)). The hardware rules for the firmware come from
[rev-b.md](rev-b.md), [TODO.md](TODO.md#firmware) and [rev-a/STATUS.md](rev-a/STATUS.md) ("For the firmware").

## 1. Feature set (proposed)

| # | Feature | First version | Later |
|---|---|:---:|:---:|
| F1 | Shows up as a **USB drive** on a PC. Sounds, profiles and scripts are plain files on it | ✓ | |
| F2 | **Profiles** say what the trigger, mode button and motions do. Several are stored, and one is active | ✓ | |
| F3 | **Built-in behaviours** a profile turns on and sets up: ammo counter and reload, fire modes (single, burst, auto), idle loop, boot and shutdown, low-battery warning | ✓ | |
| F4 | **Scripts** for anything the profile format cannot express | | ✓ |
| F5 | **LEDs:** the LED type, count and colour order are set in a file, and the firmware limits their current | ✓ | |
| F6 | **Motion events:** recoil, rack, tilt up or down, holster, shake and spin, with thresholds you can tune | ✓ (basic) | ✓ (tuning tool) |
| F7 | **Configuration from a phone or PC without a cable:** a web page that connects over Bluetooth | | ✓ |
| F8 | The same web page over the USB cable (Web Serial), for status, testing and editing | ✓ | |
| F9 | **Power:** the trigger turns it on, it turns itself off when idle or when the battery is low, and it shows when it is charging | ✓ | |
| F10 | **Firmware update** by copying a file to the drive, or from the web page | ✓ (file) | ✓ (web) |
| F11 | Wi-Fi setup mode: the board serves the web page itself, for iPhones and faster uploads | | ✓ |

**The files on the drive are the only stored copy** of profiles, sounds, scripts and settings. The PC edits them through the drive, and the
web page edits the same files through the board, so the two always agree.

## 2. What the hardware gives the firmware

| Signal | GPIO | Firmware's job |
|---|---:|---|
| `PWR_HOLD` | 47 | High as early as possible after power-on to keep the board on. Low turns the board off, **but only after the trigger is released** |
| `TRIG_SENSE` | 21 | Trigger. Low when pressed (10k pull-up, through D2). The trigger also turns the board on |
| `MODE` | 40 | Mode switch. Low when pressed (10k pull-up, 1k and 100 nF filter). It cannot turn the board on. JTAG pad: never move JTAG onto these pads |
| `BOOT` | 0 | Button on the back. After start-up it can be read as a service button |
| `USB_PGOOD` | 14 | Low when USB power is present (10k pull-up). The USB stack's VBUS sense. **The board cannot turn off while it is low** |
| `CHG_STAT` | 48 | Low while charging (10k pull-up) |
| `VBAT_SENSE` | 9 | Half the battery voltage, on ADC1 |
| `LED_EN` | 11 | Turns on the LEDs' 5 V. Before turning it off, **hold clock and data low** |
| `LED_CLK`, `LED_DATA` | 7, 15 | Through a one-way 3.3 V to 5 V level shifter. Clock and data for APA102-type LEDs, or two separate data wires for WS2812-type LEDs |
| `AMP_SD` | 6 | High turns the amplifier on and plays the left channel. Low is off |
| `I2S_BCLK`, `I2S_LRCLK`, `I2S_DOUT` | 17, 8, 16 | Sound to the MAX98357A. No master clock |
| `I2C_SDA`, `I2C_SCL` | 1, 13 | BMI270 at `0x68` (4.7k pull-ups) |
| `IMU_INT` | 12 | Interrupt from the BMI270 |
| `STATUS_LED` | 38 | Red LED. High lights it |
| UART0 TX, RX | 43, 44 | Test pads: start-up log and console |
| USB D-, D+ | 19, 20 | Native USB to USB-C |

**Limits the firmware works within:**

- **No current measurement.** LED current is worked out from the colours sent, and amplifier current from the volume. Both limits are
  estimates until they are measured on a real board.
- **The processor cannot read the battery's temperature.** TH1 is wired only to the charger. The ESP32-S3's internal temperature sensor
  gives a rough board temperature.
- **One USB connection, two uses.** The ESP32-S3 has one USB port, shared by its built-in serial and JTAG port and the TinyUSB device stack. Once the firmware
  shows a USB drive, the built-in serial port and USB JTAG are gone. The firmware then gives its console over TinyUSB serial and UART0. **Recovery is always
  possible:** hold BOOT and tap RESET to reach the ROM bootloader.
- **GPIO47 and GPIO48 are powered from the module's VDD_SPI** (to verify). On the N16R8 that should be 3.3 V. If it were 1.8 V, `PWR_HOLD` might not
  turn on Q2. Measure it on the dev kit, which has the same module.

## 3. Platform

**Decided (owner, 2026-12-03): ESP-IDF 6.0, in C++.**

**Why ESP-IDF:** you already use it for the kiln bridge, and this firmware needs four things that are hard elsewhere:

- **A bootloader hook** to set `PWR_HOLD` within milliseconds of power-on.
- **Control of the USB drive**, to hand it between the PC and the firmware.
- **NimBLE** for Bluetooth.
- **Low-latency sound.**

**Why C++:** it matches the kiln controller's firmware, so its patterns and small pieces carry over ([below](#what-carries-over-from-the-kiln-projects)).

- ESP-IDF's own APIs are C. They are called directly, and the drivers wrap them in classes.
- Keep ESP-IDF's defaults: no exceptions and no RTTI.
- Lua is C and builds alongside.

ESP-IDF 6.0.2 is installed, but only with the RISC-V tools. Add the `esp32s3` target.

| Part | Source |
|---|---|
| USB drive and serial port | `esp_tinyusb` (MSC + CDC), with `fatfs` and `wear_levelling` |
| Bluetooth | NimBLE (in ESP-IDF) |
| Sound | `i2s_std` driver. Own mixer. WAV first. A decoder only if MP3 is wanted ([D5](#13-decisions-for-the-owner)) |
| LEDs | `spi_master` for clock-and-data types, `rmt` for one-wire types. Own encoders |
| Motion | Bosch BMI270 SensorAPI (BSD-3) on the `i2c_master` driver |
| Battery | `adc_oneshot` with `adc_cali` curve fitting |
| Profiles and settings | **Own JSON reader** in the engine component (`engine/value.h`, 2026-12-08), not ArduinoJson: it allows comments, gives the line and column of a mistake, and feeds the same checks that the web page shows. The protocol's MessagePack will read into the same `Value`. JSON Schemas in `schema/` help editors |
| Config protocol | MessagePack messages in the kiln link's framing (section 10) |
| Scripts | Lua 5.4 (MIT), if chosen ([D3](#13-decisions-for-the-owner)) |

**Alternatives considered:**

- **CircuitPython** already does a USB drive, I2S sound, APA102 LEDs and BLE file transfer, so it would get to a demo fastest. Its weaknesses
  are the ones that matter here:
  - Start-up is slow for the power latch.
  - Garbage-collection pauses in sound and LEDs.
  - User code could break the safety limits.
  - The firmware cannot write to the drive while a PC has it.
- **Arduino:** it adds nothing that ESP-IDF lacks and hides the USB and bootloader control.

### What carries over from the kiln projects

Reviewed 2026-12-03: the STM32 firmware (`C:\Projects\kiln_controller`) and the ESP32-C6 bridge (`C:\Projects\esp32_c6\kiln_interface`).

| Take | From | Use here |
|---|---|---|
| **Code:** `cobs`, `crc16` | `Framework/` | Framing for the config protocol (section 10) |
| **Code, adapted:** `packet_link` | `Framework/` | The frame reader and writer, with a byte-stream interface in place of `UartDriver`, larger frames, and MessagePack bodies |
| **Code, as a template:** `tools/kiln_link.py` | kiln controller | `tools/nerf_link.py`, the Python client for tools and hardware tests |
| **Code, nearly as it is:** `wifi_manager`, `captive_dns`, `http_portal` | kiln bridge | The later Wi-Fi setup mode (F11) |
| **Pattern:** `safety_supervisor` | `Framework/` | The safety governor: a pure function of readings and settings decides what is allowed, and a separate step latches it |
| **Pattern:** `watchdog_supervisor` | `Framework/` | Each task reports its own progress, and the watchdog is fed in one place only when all of them moved. Built on ESP-IDF's task watchdog |
| **Pattern:** `eeprom_store`'s four results | `Framework/` | Loading `config.json` and profiles: ok, absent, corrupt, read error. A corrupt file runs on defaults in RAM and is never rewritten silently. A file from older firmware loads with defaults for the fields it lacks |
| **Pattern:** `config_validate`, `profile_validate` | `Framework/` | Checking kept apart from loading |
| **Pattern:** `debug_commands` | `Framework/` | Each link has its own command table, so commands meant only for USB never answer over Bluetooth |
| **Pattern:** host tests in the Makefile, and the Python layout cross-check | `tests/` | Host tests for the parts with no hardware, and the check that the pin header matches `design.py` |

**Not taken:**

- **`Task` and `ApplicationManager`:** a 1 ms cooperative loop. Sound needs a preemptive task fed by DMA, and two scheduling models side by side
  would cost more than they save.
- **`CppDrivers/`:** written for the STM32's hardware. ESP-IDF's drivers replace them.
- **`Devices/`, the EEPROM map, the firing-profile runner and the UI screens:** written for the kiln's own parts and job.
- **The kiln link's fixed-width binary payloads:** see section 10.

**This repository is public.** Code copied from the kiln repositories is published with it.

### How the parts fit together

```text
   USB drive (MSC)     USB serial (CDC)  ──┐
          │                                ├── config protocol (one format for both)
     FAT drive  ◄──── single writer ───────┤
          │                       BLE GATT ┘
          ▼
   config.json, profiles, scripts ──► behaviour engine (profiles + Lua) ◄── events: buttons, motion, battery, USB, timers
                                              │ commands
                              safety governor (limits no profile or script can raise)
              ┌──────────────┬───────────────┼──────────────────┐
         sound mixer     LED renderer   power manager       status LED
              │              │               │
          I2S, AMP_SD   SPI or RMT,     PWR_HOLD, ADC,
                        LED_EN          CHG_STAT, USB_PGOOD
```

- **Core 1:** sound (highest priority), LED frames at 100 Hz, and input and motion sampling.
- **Core 0:** USB, Bluetooth, file access, the script VM and the config protocol.
- **Events** travel on one queue into the behaviour engine. Commands leave it through the safety governor, which clamps brightness and volume and
  puts `LED_EN` and `AMP_SD` changes in the right order.
- **Board pins come from one header generated from `design.py`'s `MCU_PINS`.** A check fails if the two disagree. A second header holds the dev
  kit's pins ([Phase 1](#phase-1-project-and-tooling)).

## 4. Storage and the USB drive

### Flash (16 MB)

| Partition | Size | Use |
|---|---:|---|
| nvs, otadata, phy_init | 36 KB | Settings that are not files: Bluetooth bonds, the last profile, the reset flags |
| coredump | 64 KB | The last crash, for bug reports |
| ota_0, ota_1 | 3 MB each | Two firmware slots, so a failed update falls back |
| storage | about 10 MB | The FAT drive, with wear levelling |

How much sound fits in about 10 MB, mono:

| Format | Time |
|---|---:|
| WAV, 16-bit, 44.1 kHz | about 2 min |
| WAV, 16-bit, 22.05 kHz | about 3.7 min |
| IMA ADPCM, 22.05 kHz | about 15 min |
| MP3, 96 kbit/s | about 14 min |

The MAX98357A drives a small speaker, so **22.05 kHz is likely enough.** The 8 MB of PSRAM can hold every sound of the active profile, decoded,
so a shot plays without waiting for flash.

### Drive layout

```text
config.json                 board settings: LED type, count and named groups, current limits, the mounting (calibration), active profile
profiles/<name>/profile.json
profiles/<name>/*.wav       the profile's own sounds
profiles/<name>/*.lua       optional scripts
sounds/                     sounds any profile can use
system/                     firmware update file goes here; logs; README.txt
```

A profile folder works like a lightsaber "sound font": copy one folder to share a whole setup.

### Sharing the drive between the PC and the firmware

FAT cannot have two writers. These are the rules:

1. **While the PC has the drive, the firmware only reads it.** Sounds already in PSRAM keep playing.
2. **About 1.5 s after the PC's last write,** the firmware remounts the drive, reloads `config.json` and the active profile, and plays a short
   "loaded" sound. If a file has an error, it plays an error sound and writes the reason to `system/log.txt`. Windows often does not eject drives,
   so the firmware cannot wait for that.
3. **When the web page writes files over USB serial or Bluetooth,** the firmware reports the drive to the PC as "no medium" for that time, then
   gives it back.
4. **Wear:** the firmware writes to flash only when asked, never on a timer. Ammo counts and the last profile go in NVS, and only when they change.
5. **Writing flash can stall sound.** While the ESP32-S3 erases or writes flash, any code or data it reads through the cache waits, including
   anything in PSRAM. Erasing one sector can take tens of milliseconds, which is longer than the sound buffer. The ways around it:
   - Run code from PSRAM. ESP-IDF has an option for this on the S3. Whether it removes the stall is to be verified.
   - Keep the sound task's code and buffers in internal RAM.
   - Pause sound and LED effects while files are written. You are configuring then, not playing.

   **Decided (owner, 2026-12-03): sound and LEDs may pause while the flash is written.** Writers announce it through
   `flash_pause` (firmware/components/nerf_core), and sound fades out and the LEDs hold their last frame until the write ends.
   Measuring the stall is still worth doing in Phase 3, but avoiding it is no longer required.

### Firmware update

- Copy `firmware.bin` into `system/`. The firmware checks it, writes it to the other slot, deletes the file and restarts. If the new firmware fails its
  start-up check, the board returns to the old slot. The same path serves the web page later.
- **Recovery:** hold BOOT and tap RESET, then use `esptool` or Espressif's web flasher. This works whatever the firmware's state.

## 5. Behaviour: profiles and scripts

> **2026-12-07: a concrete proposal is in [modes.md](modes.md)**, with a working profile builder and PC simulator in
> [`web/index.html`](../web/index.html). It replaces most of the built-in behaviours below with rules, and keeps Lua for later.
>
> **2026-12-08: the rules engine is written,** as plain C++ with no ESP-IDF in
> [`firmware/components/engine`](../firmware/components/engine/README.md). The same code builds into the firmware, into the host tests, and into
> the web page as WebAssembly, so the simulator runs exactly what the board will.

**Recommendation: two layers on one engine.**

- **Profiles** are data, edited in a form on the web page or by hand. They turn on built-in behaviours and give them sounds, lights and
  settings. This covers the usual blaster props with no programming.
- **Scripts** are optional and are for everything else, such as a charge-up shot, a secret combo or a sound that depends on the aim.

A profile can name a script. A script's handler can take an event before the profile's behaviour sees it.

### Events

| Source | Events |
|---|---|
| Trigger, mode, BOOT | `press`, `release`, `click`, `double`, `hold` (after a set time), `repeat` while held, combinations such as `mode+trigger` |
| Motion | `recoil`, `rack`, `tilt_up`, `tilt_down`, `holster`, `aim` (level and steady), `shake`, `spin`, `still` (no motion for a set time) |
| Power | `boot`, `shutdown`, `battery_low`, `usb_in`, `usb_out`, `charging`, `charged` |
| Behaviours | `fire`, `empty`, `reload`, `mode_changed` and others |
| Other | timers, `profile_loaded`, `connected` (web page) |

### Profile example

The file format is JSON, with comments allowed, because people will edit it by hand. Trailing commas are not allowed, because most other tools
do not accept them. The engine's own checks (`load_profile`) are the reference, in the firmware and in the web page alike;
[`schema/profile.schema.json`](../schema/profile.schema.json) lets editors such as VS Code complete and flag the file.

```jsonc
{
  "name": "Pulse rifle",
  "ammo":  { "capacity": 30, "reload_on": ["motion.rack", "mode.hold"] },
  "fire":  { "modes": ["single", "burst3", "auto"], "rate_per_s": 10 },
  "sounds": {
    "boot":   "powerup.wav",
    "idle":   { "file": "hum.wav", "loop": true, "gain": 0.3 },
    "fire":   ["fire1.wav", "fire2.wav", "fire3.wav"],   // picked at random
    "empty":  "click.wav",
    "reload": "reload.wav"
  },
  "lights": {
    "boot":   { "effect": "sweep", "color": "#00a0ff", "ms": 400 },
    "fire":   { "effect": "flash", "color": "#ffffff", "ms": 40, "leds": "0-2" },
    "ammo":   { "effect": "bar",   "color": "#00ff40", "leds": "3-9" }   // shows the ammo left
  },
  "buttons": { "mode.click": "next_fire_mode", "mode.double": "next_profile" },
  "script":  "extras.lua"
}
```

### Script example (Lua)

Each handler runs as a coroutine, so `wait` and `wait_for` do not block anything else.

```lua
-- extras.lua: hold the trigger for 1 s for a charged shot
on("trigger.press", function()
  sound.play("charge.wav")
  led.effect("ramp", { color = "#ff4000", ms = 1000 })
  if wait_for("trigger.release", 1000) then
    fire()                                   -- released early: the profile's normal shot
  else
    wait_for("trigger.release")
    sound.play("big_shot.wav")
    led.effect("flash", { color = "#ffffff", ms = 120 })
    ammo.take(5)
  end
  return true                                -- the profile's fire behaviour does not see this press
end)
```

**Script API (draft):**

| Group | Calls |
|---|---|
| Events and time | `on`, `wait`, `wait_for`, `every`, `after` |
| Sound | `play`, `loop`, `stop`, `volume` |
| LEDs | `set`, `fill`, `effect`, `layer`, `show` |
| Motion | `motion.pitch`, `motion.roll`, `motion.accel()`, `motion.gyro()` |
| Behaviours | `ammo.*`, `fire()`, `fire_mode.*` |
| Board state | `battery.level()`, `usb.present()`, `profile.select`, `power.off` |
| Other | `store.get` and `store.set` (saved, with a write limit), `log` |

**Scripts never touch pins.** They act only through this API, and every call goes through the safety governor.

**The sandbox:**

- **Memory:** each script gets a memory limit in PSRAM (for example 256 KB).
- **Time:** a handler that runs for more than a few milliseconds without waiting is stopped.
- **Errors:** an error stops only the script. It goes to `system/log.txt` and the web page's console, the status LED blinks a code, and the
  profile carries on without the script.

### Which script language

| | Lua 5.4 | Berry | MicroPython | JavaScript (Elk, mJS, QuickJS) |
|---|---|---|---|---|
| Size | Small | Small | Large | Small (limited) to medium |
| Made to be built into C firmware | Yes | Yes | No: it expects to be the whole firmware | Varies |
| Who already knows it | Game modders (Roblox's Luau, PICO-8) | Tasmota users | Most hobbyists | Web developers |
| Waits written as plain code (coroutines) | Yes | No | With asyncio | Varies |
| Stopping a runaway script | Built in (instruction count hook) | Possible | Harder | Varies |

**Recommendation: Lua 5.4.** It is small, mature, made to be embedded, easy to sandbox, and its coroutines make timed sequences read naturally. A
block editor (Blockly) on the web page that writes Lua could come later, for people who do not program.

## 6. LEDs

| Type | Wires | Driver | Notes |
|---|---|---|---|
| APA102, APA102C | Clock and data | SPI | 5-bit global brightness. Up to about 4 to 8 MHz on a cable, to be measured |
| SK9822 | Clock and data | SPI | APA102 clone. Different end frame, and its brightness field sets current, not PWM |
| HD107S | Clock and data | SPI | APA102 format, faster clock |
| WS2812B, WS2813, 5 V WS2811 pixels | Data only | RMT | 800 kHz. GRB order is usual |
| SK6812 RGB and RGBW | Data only | RMT | RGBW needs 4 bytes per LED |
| Other one-wire types | Data only | RMT | Timings set in `config.json` |

- **The level shifter's two outputs are both plain outputs,** so one-wire LEDs can use `LED_DATA` alone, or **two separate chains** on `LED_DATA` and
  `LED_CLK`. Clocked LEDs use both wires for one chain.
- **12 V types (WS2815, TM1814) are not supported.** The LED supply is 5 V.

```jsonc
"leds": {
  "type": "apa102",       // apa102, sk9822, hd107s, ws2812b, ws2813, sk6812, sk6812_rgbw, custom
  "count": 10,
  "order": "BGR",
  "clock_hz": 4000000,    // clocked types only
  "ma_per_channel": 20,   // for the current estimate. Check the LED's datasheet
  "max_ma": 400,          // can be set lower than the firmware's ceiling, never higher
  "chain2": { "type": "ws2812b", "count": 4, "order": "GRB" }   // one-wire types only, on the clock wire
}
```

### Current limit

- **Estimate:** each frame's current is worked out as the idle current per LED plus, for each channel, (value / 255) x `ma_per_channel` x
  global brightness. If the total is over the ceiling, the whole frame is scaled down, smoothly, so that it does not flicker.
- **Ceilings:** **0.4 A on battery** ([rev-b.md](rev-b.md#how-much-led-current)). A lower ceiling applies whenever USB is present, because
  without a battery the whole board has 500 mA ([D7](#13-decisions-for-the-owner)). A profile can lower them, never raise them.
- **Order of switching:** turn on `LED_EN`, wait for 5 V, then send. To turn off, send black, hold clock and data low, then turn off `LED_EN`.

### Effects

- solid, flash, fade, pulse
- sweep and chase
- bar: shows a value, such as ammo or battery
- sparkle, and a fire flicker
- muzzle flash: a burst, then a decay
- rainbow
- **sound-reactive:** follows the loudness of the sound that is playing

Effects stack in layers, such as a background, a bar, and a flash on top.

## 7. Sound

- **Formats:** mono WAV, 8 or 16-bit PCM, any common rate, resampled to the output rate (22.05 kHz proposed). IMA ADPCM WAV if more storage time is
  needed. MP3 only if [D5](#13-decisions-for-the-owner) asks for it. The web page can instead convert any file the browser can play to WAV before
  uploading it.
- **Mixer:** 6 voices, each with gain, loop and fade, and a group (`idle`, `fire`, `voice` and so on). A full group steals its oldest voice.
  Output is on the left channel only.
- **Latency target: under 15 ms from trigger to sound,** with small DMA buffers and the profile's sounds in PSRAM. Measure it on the dev kit.
- **Amplifier sequencing:** start I2S sending silence, then raise `AMP_SD`. To turn it off, fade out, lower `AMP_SD`, then stop I2S. The
  amplifier stays off when no sound has played for a few seconds, to save current.
- **Volume ceiling:** fixed in firmware until the amplifier's current with the real speaker is measured, because the battery limit (1.5 A) covers
  sound and LEDs together.

## 8. Motion

- **Start-up:** load Bosch's 8 KB configuration file into the BMI270 after every power-up. Do it after `PWR_HOLD` and the boot sound, so it does not
  delay them.
- **Sampling:** accelerometer and gyroscope at 200 to 400 Hz through the FIFO, read when `IMU_INT` fires. Ranges: ±8 g (to be checked
  against real recoil) and ±2000 deg/s.
- **Mounting in `config.json`** (`imu.mount`): the board can sit at any angle in the prop, so every sample is turned from the sensor's axes into
  the prop's (x down the barrel, y left, z up) by a rotation. Two ways to set it:
  - **Calibration:** hold the prop level and still for 1.5 s (this also measures the gyro bias), then tip the nose up 15 degrees or more and hold
    it still. Up when level gives z; the tilted up, less its z part, gives x; y = z x x. Gravity cannot tell a nose-up tilt from a roll, so the
    user checks the result: tipping the nose up must raise the pitch. It writes `"mount": [[...], [...], [...]]` and `gyro_bias_dps`.
  - **By axes,** when the board sits square: `"mount": { "forward": "+x", "up": "-z" }`.

  Only the rotation is corrected. Where the board sits along the prop (its lever arm) adds only the centripetal and angular acceleration of fast
  turns, which are small next to recoil at the grip; it can be added if recordings show it matters. The code is `engine/motion.h`
  (`Mount`, `MountCalibration`, `Attitude`), and the web page's Board tab runs the same calibration.
- **Orientation:** a simple filter gives pitch and roll, so tilting up or down, holstering and aiming need no tuning.
- **Gestures:** recoil is a spike along the barrel. Rack is a back-and-forward pair along the barrel. Spin is a turn about the barrel. Shake is
  repeated spikes. Each has thresholds in `config.json`.
- **Idle:** the BMI270's own no-motion detector counts toward the idle turn-off.
- **Tuning data:** record real motion with the dev rig taped to a blaster, and keep those recordings in the repository as test data for the
  gesture detectors.

## 9. Power and safety rules

These are fixed in the firmware. No profile, script or web page can change them.

### Start-up

1. **The bootloader hook decides whether to set `PWR_HOLD`,** using the reset reason (table below) and the trigger and USB pins. Target:
   under 50 ms from power-on, measured on the dev kit. Also skip the image check on power-up, and keep start-up logging quiet.
2. Before turning on any load, the app checks the battery. If it is below the cut-off, it blinks the status LED, waits for the trigger to be
   released and turns off.
3. Boot sound and lights. Target: under 300 ms from the trigger pull. Then load the BMI270, start Bluetooth and mount the drive.

| Reset reason | Trigger held or USB present | Otherwise |
|---|---|---|
| Power-on, RESET button | Hold | Do not hold |
| Software restart, crash, watchdog | Hold | Hold: this is normal use |
| Brownout | Hold only if USB is present | Do not hold |
| Any reset while the "shutting down" flag is set | Hold only if USB is present | Do not hold |

The "shutting down" flag is kept in RTC memory. It covers the case in [rev-a/STATUS.md](rev-a/STATUS.md): 3V3 recovers during a slow turn-off
and the processor restarts.

### Turning off

- **Why:** the mode button held, idle time (default 10 min with no input and no motion), a low battery, or a request from the web page.
- **Order:**
  1. Shutdown sound, then fade out and lower `AMP_SD`.
  2. Send black to the LEDs, hold clock and data low, then lower `LED_EN`.
  3. Close files.
  4. **Wait for the trigger to be released.**
  5. Set the "shutting down" flag, then lower `PWR_HOLD`.
  6. Keep every load off and do not restart.
- **On USB the board cannot turn off.** "Off" means standby: sound and LEDs off, Bluetooth off, and the charge state shown on the status LED.

### Battery

These are resting voltages, from the [original concept](original-concept.md#suggested-thresholds-tune-per-cell). Profiles can raise them, never lower them.

| | Voltage |
|---|---:|
| Warning | 3.50 V |
| Turn off | 3.30 V |
| Turn off immediately, under load | 3.10 V |

- **Reading:** ADC1 on GPIO9, calibrated, averaged, and read when sound and LEDs are quiet.
- **Charging:** `CHG_STAT` and `USB_PGOOD` give charging, charged and no-USB.

## 10. Wireless and the web page

### The config protocol

Evaluated on 2026-12-03. The owner asked for what suits this project, rather than following the kiln link.

**What it has to carry:**

- **Clients:** mainly the web page (JavaScript), and also Python tools and tests.
- **Links:** USB serial (Web Serial) and Bluetooth (Web Bluetooth), and later Wi-Fi (WebSocket).
- **Messages:**
  - Commands and their replies.
  - Events at any time.
  - Motion streamed at about 200 Hz while tuning.
  - Files from a few hundred bytes up to about 1 MB.
- **Profiles and settings are already JSON documents.**

| | Kiln link as it is | JSON, one message per line | **MessagePack in a frame** | Protocol Buffers (nanopb) |
|---|---|---|---|---|
| Code for each message | Hand-written in C++, JavaScript and Python | None | None | Generated from a schema |
| Profiles and settings | Need a second, binary layout | Same as the files | Same data model as the files | Need a second schema next to the JSON Schema |
| File data and motion samples | Compact | Base64: a third larger, on a slow Bluetooth link | Compact (binary type) | Compact |
| Adding a field | Append to the end of the struct only | Add a key | Add a key | Add a numbered field |
| Readable in a plain terminal | No | Yes | No: use the web page or `nerf_link.py` | No |
| Extra build tools | None | None | None | `protoc` in the firmware and web builds |
| Libraries | Own code | Everywhere | Own code into the engine's `Value` (board), `@msgpack/msgpack` (web), `msgpack` (Python) | nanopb, protobuf-es, protobuf |

**Chosen: MessagePack messages inside the kiln link's framing.**

- **MessagePack is JSON's data model in binary.** The settings a `config.get` returns have the same shape as `config.json`, so the board
  needs no layer to translate between them. Both read into the engine's `Value`, and file data and motion samples travel as raw bytes.
- **The kiln link's fixed-width structs** suit a fixed set of numbers between two firmwares. Here every new message would need three
  hand-written encoders and decoders, and the profiles would need a second, binary layout.
- **JSON text** is the simplest, but base64 would waste a third of Bluetooth's limited speed on sound files.
- **Protocol Buffers** check types best, but its schema would duplicate the JSON Schema the profiles need anyway.

**Kept from the kiln link:**

- **COBS framing with a 0x00 between frames.** A web page that opens the port in the middle of a frame finds the next one.
- **CRC-16/CCITT on each frame.** USB and Bluetooth check their own packets, so this is not for line noise. It catches a frame cut off when a port opens
  mid-frame, and mistakes in splitting and joining frames for Bluetooth. It costs 2 bytes.
- **Request, reply and event types with a sequence number,** so an event can arrive between a request and its reply.
- **A command table for each link,** so commands meant only for USB are never reachable over Bluetooth.

**Changed:**

- The largest frame is 4 KB, not 133 bytes.
- The body is a MessagePack map instead of a fixed struct.
- Commands are named, not numbered. Names are easier to read in captures, for a few bytes more.

```text
frame:  COBS( [type:1][seq:1][MessagePack body][crc16:2] ) 0x00        type: 1 request, 2 reply, 3 event

request {"op": "file.read", "path": "profiles/rifle/profile.json", "at": 0, "len": 4096}
reply   {"ok": true, "data": <812 bytes>, "eof": true}
event   {"ev": "input", "src": "trigger", "kind": "press", "t": 183220}
event   {"ev": "imu", "t0": 183200, "hz": 200, "samples": <n x 6 int16>}
```

| Link | How frames travel |
|---|---|
| USB serial | As a byte stream. The port carries only frames: firmware logs go out as `log` events, and a plain-text console stays on UART0 |
| Bluetooth | As a byte stream cut into writes and notifications of up to MTU - 3 bytes. Frames are joined again at the 0x00 |
| Wi-Fi (later) | One frame per binary WebSocket message, with the same framing so the code is shared |

- **Flow control:** the client waits for each reply before sending the next request. File chunks therefore never overrun the board. Events still flow
  at any time.
- **Atomic file writes:**
  1. Chunks go to `<path>.part`.
  2. `file.commit` sends a CRC-32 of the whole file.
  3. The board checks it and renames the file.

  A half-sent profile never replaces a good one.
- **`hello`** returns the firmware version, the protocol version, the largest frame and the chunk size for that link. Adding keys does not change the
  protocol version.
- **First commands:**
  - `hello`, `status`, `subscribe` (events and streams)
  - `file.list`, `file.read`, `file.write`, `file.commit`, `file.delete`
  - `reload`
  - `sound.play`, `led.test`
  - `reboot`
  - `update.begin`, `update.data`, `update.end`
  - later `script.run` and `pair.*`
- **Pacing:** the protocol runs in its own low-priority task on core 0, so a flood of requests cannot starve sound or LEDs. The kiln link's limit on
  commands per poll is not needed for that reason. Requests are still handled one at a time.

### Bluetooth

- **One custom GATT service** with a write characteristic and a notify characteristic that carry the protocol.
- **The standard Battery Service,** so phones show the charge.
- **Speed:** tens of KB/s at best through a browser, to be measured. That is fine for settings and scripts, but slow for sounds: a 300 KB sound
  could take 10 to 60 s. Large sound sets go through the USB drive.
- **Pairing:** a prop at a convention should not be open to everyone nearby. Pairing is allowed only in a window the user opens on the blaster
  (for example, hold mode and trigger together for 3 s). After that, only bonded devices connect.

### Browsers

| Browser | Web Bluetooth | Web Serial |
|---|---|---|
| Chrome and Edge on Windows, macOS, ChromeOS | Yes | Yes |
| Chrome on Android | Yes | To check |
| Firefox | No | No |
| Safari on iPhone and iPad | **No.** The Bluefy browser works | No |

The web page must be served over HTTPS. The repository is on GitHub, so GitHub Pages fits.

**Wi-Fi (later, F11):** an access point and captive portal on the board, as on the kiln bridge (`http_portal.c`, `captive_dns.c`). It works in any
browser, including on an iPhone, and is much faster for uploads. It costs battery while on, so it is turned on only when asked.

### What the web page does, in build order

1. Connect, and show status: battery, charging, the active profile, and events as they happen.
2. Test buttons: play a sound, run an LED effect.
3. Edit a profile, in a form built from the JSON Schema.
4. Manage files: upload sounds, converting and normalising them in the browser.
5. Plot motion live, and tune the gesture thresholds against it.
6. Edit scripts, with a console.
7. Update the firmware.

## 11. Development plan

Every phase up to the last needs only a dev kit and breakout boards. **The real board is needed only for Phase 7.**

### Phase 0: define the feature set (now)

- Answer the [decisions](#13-decisions-for-the-owner).
- Write two or three profiles, on paper, for real props you want to build. They test the profile format and the event list more than any review.
- **List the motions you want detected,** and how the board will sit in the blaster.
- Choose the first version's features from section 1.

**Done when** the decisions are in this page and the example profiles are in `firmware/examples/`.

### Phase 1: project and tooling

- Add the `esp32s3` target to the ESP-IDF 6.0 install.
- Create `firmware/` with the partition table above.
- Add a `board` component with two pin headers:
  - **The board header is generated from `MCU_PINS`** (`tools/fw_pins.py`), and a check fails if it is out of date.
  - **The dev kit header** has the same GPIOs wherever the dev kit allows.
- A GitHub Actions build, using Espressif's Docker image.
- Host unit tests for the parts with no hardware, built like the kiln controller's `make test`:
  - profile parsing
  - the event engine
  - LED encoders and the current estimate
  - the mixer
  - the gesture detectors
  - protocol framing: `cobs`, `crc16` and the frame reader, with frames cut at every byte

**Done when** CI builds, the host tests run, and the dev kit starts and prints its pin map on the UART console.

### Phase 2: drivers on the dev rig

This is the main work while waiting for the board. Each driver gets a console command to exercise it (`led test`, `snd play`,
`imu dump` and so on), listed in `firmware/README.md`.

1. **Power:**
   - the bootloader hook, the reset-reason table and the turn-off order;
   - measure the time from EN to `PWR_HOLD` with a logic analyser;
   - measure the GPIO47 voltage.
2. **Inputs:** debouncing, then click, double, hold, repeat and combinations.
3. **Battery and charger:** calibrated ADC, `CHG_STAT`, `USB_PGOOD`.
4. **Sound:** I2S, amplifier order with no pop, a WAV from flash and from PSRAM. Measure trigger-to-sound latency.
5. **LEDs:**
   - SPI for APA102 and SK9822, RMT for WS2812 and SK6812, through a 5 V level shifter;
   - `LED_EN` order;
   - the current estimate, checked against a USB power meter.
6. **Motion:** the BMI270 SensorAPI, its config load, the FIFO, the interrupt and the axis mapping.
7. **Status LED:** blink codes.

**Done when** each driver works on the rig and its console command is written down.

### Phase 3: the USB drive and files

- Wear-levelled FAT, and TinyUSB with a drive and a serial port.
- VBUS sense from `USB_PGOOD`.
- The sharing rules and the reload after the PC's writes.
- Update by `firmware.bin`, and the ROM recovery steps written down.

**Done when**:

- a WAV copied from Windows plays without a restart;
- a bad `profile.json` gives a clear message in `system/log.txt`;
- a firmware update by file works and falls back on failure.

### Phase 4: engines

- The sound mixer, the LED effects and layers, and the power manager.
- **Gesture detectors,** tested on host against motion recorded with the rig in a real blaster.

**Done when** the latency target is met, the LED ceiling holds under a full-white test, and the gestures pass on the recorded data.

### Phase 5: behaviour

- The profile schema and the built-in behaviours: ammo, fire modes, idle, boot and shutdown, low battery, and profile switching.
- Then Lua: the API, the coroutine handlers and the sandbox.

**Done when** the Phase 0 profiles run on the rig, and a runaway script is stopped without affecting the profile.

### Phase 6: protocol, Bluetooth and the web page

- The protocol over USB serial first, so it can be tested from Python.
- Then Bluetooth and pairing.
- Then the web page, in the order in section 10.
- A pytest suite drives the protocol against the rig through `tools/nerf_link.py`, which is modelled on `kiln_link.py`. It sends button events and
  reads back the sound and LED commands.

**Done when** a profile can be edited and a sound uploaded from Chrome, over USB and over Bluetooth.

### Phase 7: bring-up on the real board

**Started 2026-12-10.** Every feature of the board works. 3-wire WS2812-type LEDs have not been tested. The measurements below
are not recorded as done.

1. First, the safety items in [TODO.md](TODO.md#safety-before-connecting-a-battery).
2. Then the firmware's measurements:
   - the latch timing with the real Q1;
   - the VSYS dip with LEDs, sound and radio together;
   - the LED current at the ceiling, measured with a meter, to correct the estimate;
   - the amplifier current against volume;
   - the axis mapping;
   - Bluetooth range in the prop;
   - the charging display.
3. **The measured limits replace the cautious ones, with your agreement.**

## 12. Dev rig

| Item | Why |
|---|---|
| **ESP32-S3-DevKitC-1 with the N16R8 module** | **The same module as the board.** Its native USB port matches the board's USB-C, and its UART port matches the test pads |
| MAX98357A breakout and a 4 ohm, 3 W speaker | The board's amplifier and speaker |
| BMI270 breakout | The board's motion sensor (address 0x68) |
| A short APA102 or SK9822 strip and a short WS2812B or SK6812 strip | Both LED families |
| SN74LVC2T45 or 74AHCT125 breakout, and a 5 V supply for the LEDs | Matches the board's 5 V LED signals |
| BQ24074 charger breakout and a small 1S LiPo | Charger pins and battery readings, with a 1:1 divider on GPIO9 |
| Two microswitches, with 10k pull-ups and the MODE filter | Trigger and mode |
| 8-channel logic analyser and a USB power meter | Latency, LED timing and current |
| Optional: an AO3401A and 2N7002 latch on a breadboard | To test the turn-on and turn-off order before the board exists |

- **On DevKitC-1 v1.1 the on-board RGB LED is on GPIO38** (GPIO48 on v1.0), which the board uses for `STATUS_LED` (and `CHG_STAT`). This is harmless, but
  the dev kit's LED will flicker.

## 13. Decisions for the owner

| # | Decision | Status, or recommendation |
|---|---|---|
| D1 | Platform | **Decided (owner, 2026-12-03): ESP-IDF 6.0 in C++** (section 3) |
| D11 | Config protocol | **Chosen 2026-12-03:** MessagePack messages in the kiln link's framing (section 10). The owner asked for whatever suits this project best, rather than the kiln link as it is. Open to change |
| D2 | How behaviour is set | Profiles (data) plus optional scripts, on one engine |
| D3 | Script language | Lua 5.4, after the profiles work |
| D4 | Wireless | Bluetooth and a web page first. A Wi-Fi setup mode later. **For testing now (owner, 2026-12-03):** Wi-Fi set up over Bluetooth, with the kiln bridge's captive portal as well, and a hardware test page served by the board. The owner said this is not the final design. **Changed (owner, 2026-12-10):** Bluetooth is used only for the config protocol (the web page over Web Bluetooth). Wi-Fi setup over Bluetooth was removed, and **Wi-Fi is off by default** (`CONFIG_NERF_NET_WIFI`; the overlay `config/wifi.defaults` turns on the setup page and the test page) |
| D12 | Sound and LEDs during flash writes | **Decided (owner, 2026-12-03):** they may pause (section 4) |
| D13 | Latch: power-on while the "shutting down" flag is set | **Open.** The firmware holds if the trigger or USB is present (the table above says USB only), because the flag can outlive a turn-off by a few seconds and a fresh trigger pull would otherwise be ignored. One line in `firmware/bootloader_components/power_latch/include/power_latch/latch_shared.h` |
| D14 | Turning back on from standby on USB | **Open.** The firmware wakes from the off state on a fresh trigger press (released 200 ms, pressed 50 ms) and restarts. Section 9 says "do not restart". `kWakeOnTrigger` in `firmware/components/power/power_config.h` turns it off |
| D5 | Sound formats on the drive | WAV (PCM and IMA ADPCM). No MP3 decoder, because the web page converts files. Add MP3 only if you want to copy MP3s straight to the drive |
| D6 | Where the firmware lives | `firmware/` in this repository, so the pin header stays tied to `design.py`. The repository is public |
| D7 | LED ceiling on USB | 0.15 A whenever USB is present, because a missing battery cannot be detected reliably |
| D8 | Bluetooth access | A pairing window opened on the blaster, then bonded devices only |
| D9 | File format | JSON with comments allowed. YAML is the other option, but the board would then need a second parser |
| D10 | First version's features | F1, F2, F3, F5, F6 (basic), F8, F9, F10 (file) |

## 14. To verify

- GPIO47 and GPIO48 are at 3.3 V on the N16R8 (VDD_SPI). Measure on the dev kit.
- Whether `esp_tinyusb`'s drive (512-byte sectors) and the wear levelling layer (4 KB sectors) work together at a usable write speed. Measure copying
  a 1 MB WAV from Windows.
- Web Bluetooth's real speed with the ESP32-S3, from Chrome on Windows and Android.
- Whether Web Serial works in Chrome on Android with USB.
- The APA102 clock that works over the real LED cable (TODO.md, "Clock and data at the far end").
- Whether the BMI270 config load can run in the background without delaying the boot sound.
- **Sound during flash writes:** whether running code from PSRAM removes the stall, or sound must pause while files are written (section 4).
- **The engine on the board:** its memory use with the example profiles (the JSON `Value` tree is freed after loading), and the time a profile
  takes to load.
- **Whether the lever arm matters** (section 8): compare recoil recorded with the board near the grip and near the muzzle.
