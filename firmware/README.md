# Nerf board firmware

ESP-IDF 6.0, C++, for the ESP32-S3-WROOM-1-N16R8 on revision B and on the ESP32-S3-DevKitC-1 (N16R8) test rig.
The plan, the feature list and the decisions are in [docs/firmware-plan.md](../docs/firmware-plan.md).

**Started 2026-12-03. Runs on the revision B boards since 2026-12-10.** It has the drivers, the hardware test commands, the
Bluetooth link for the web pages, and the profile engine (on the board since 2026-12-15). Every feature of the board has been
checked with it. LEDs: 4-wire APA102 is the default, and 3-wire WS2812B LEDs work too (first run 2026-12-17). config.json `leds.type` picks
`"3-wire"`, `"4-wire"` or a part number ([leds](components/leds/README.md#choosing-the-type-configjson)).
Each component's README lists the detailed checks and measurements, written before the boards were built.

## What is here

Each device is its own component. A driver depends only on `board` (pins and design limits) and `nerf_core` (the test
registry). `main/main.cpp` starts the components in order and connects them to each other.

| Component | What it does | README |
|---|---|---|
| `bootloader_components/power_latch` | Sets `PWR_HOLD` within milliseconds of power-on, using the reset-reason table | [power](components/power/README.md) |
| `power` | Latch, ordered turn-off, battery voltage, charger and USB power, low-battery monitor | [power](components/power/README.md) |
| `inputs` | Trigger, mode and BOOT: debouncing; press, release, click, double, hold and repeat | [power](components/power/README.md) |
| `status_led` | The red LED: on, off and blink codes | [power](components/power/README.md) |
| `storage` | The FAT drive on the `storage` partition, at `/data` | [usbdev](components/usbdev/README.md) |
| `usbdev` | USB drive, USB serial console, reboot to the ROM bootloader | [usbdev](components/usbdev/README.md) |
| `leds` | LED 5 V order, APA102-type over SPI, WS2812-type over RMT, current estimate and limit | [leds](components/leds/README.md) |
| `audio` | I2S to the MAX98357A, amplifier order, tones and WAV files | [audio](components/audio/README.md) |
| `imu` | BMI270 through Bosch's SensorAPI (vendored, BSD-3) | [imu](components/imu/README.md) |
| `link` | The config protocol over Bluetooth LE, for the web page and `tools/nerf_link.py`: status, test commands and files | [link](components/link/README.md) |
| `net` | Wi-Fi setup through a sign-in page, and the hardware test web page. **Off by default** (`config/wifi.defaults` turns it on) | [net](components/net/README.md) |
| `engine` | Profiles, rules, LED effects, button timing, mounting and motion detection. Plain C++, also built for host tests and the web page. Runs on the board through `main/player.cpp` (since 2026-12-15) | [engine](components/engine/README.md) |
| `board` | Pins generated from `design.py`, design limits, the hardware choice (board or dev kit) | |
| `nerf_core` | The test registry, the console, a JSON writer, the flash-write pause | |

**Pins come from `design.py`.** `components/board/include/board/pins.h` is generated:

```powershell
python tools/fw_pins.py          # write it
python tools/fw_pins.py --check  # fails if design.py changed and the header did not
```

## Build

```powershell
Set-ExecutionPolicy -Scope Process Bypass
& 'C:\Espressif\tools\Microsoft.v6.0.2.PowerShell_profile.ps1'
cd firmware
idf.py build
```

- Settings are `sdkconfig.defaults` plus one file per subsystem in `config/`. After changing any of them, delete
  `sdkconfig` so they are read again.
- **Dev kit,** with USB left on the built-in USB-Serial/JTAG so `idf.py flash monitor` works as usual (no USB drive
  in this mode). The dev kit setting turns on internal pull-ups and turns off the latch and battery rules:

  ```powershell
  idf.py -B build_devkit -D SDKCONFIG=build_devkit/sdkconfig -D "NERF_EXTRA_DEFAULTS=config/devkit.defaults;config/usb_jtag.defaults" build
  idf.py -B build_devkit -D SDKCONFIG=build_devkit/sdkconfig -p COMx flash monitor
  ```

  Leave out `config/usb_jtag.defaults` to test the USB drive and the USB console on the dev kit's USB port.
- **Wi-Fi is off** unless the build adds `config/wifi.defaults` (the setup page and the test web page). Bluetooth,
  for the web page's config link, does not need it:

  ```powershell
  idf.py -B build_wifi -D SDKCONFIG=build_wifi/sdkconfig -D NERF_EXTRA_DEFAULTS=config/wifi.defaults build
  ```

- The first build downloads the managed components (`esp_tinyusb`, `mdns`).

## Tests with no hardware

```powershell
py -3 tools/host_test.py           # the engine and the portable driver code, on the PC (clang++ or g++, cmake, ninja)
py -3 tools/web_engine.py --test   # the engine compiled to WebAssembly for web/index.html (emsdk)
py -3 tools/web_embed.py --check   # the page's copy of the examples matches examples/
```

`examples/` holds a `config.json` and example profiles. The host tests load them, and `tools/web_embed.py` copies them into the web page.
`schema/` at the top of the repository describes both files for editors.

## Testing the hardware

Every driver registers its test commands in one registry (`components/nerf_core/include/nerf_core/hwtest.h`). The
same commands run from four places:

| Where | How |
|---|---|
| UART0 test pads (TXD0, RXD0), 115200 | Type `help`, then any command, e.g. `led.fill 0 0 40` |
| The USB serial port | The same console, over the USB-C cable |
| The test web page | Only in a build with Wi-Fi (`config/wifi.defaults`). Set up Wi-Fi, then open `http://nerf.local/` or the board's IP |
| `tools/fw_test.py` | Runs every automatic test, then asks you about the interactive ones, and writes a report |

- **Command names** are `group.action`: `pwr`, `bat`, `chg`, `in`, `sled`, `fs`, `usb`, `fw`, `led`, `snd`, `i2c`,
  `imu`, `net`, `sys`. `help` lists them with flags: **A** runs in `all` (safe, no person needed), **I** needs a
  person, **D** is destructive (turns the board off, erases files).
- `status` prints every module's state as JSON, including `init`: which modules started and the error of any that
  did not.
- `all` runs every **A** test and prints a summary.
- Each command ends with `@result <name> PASS|FAIL|SKIP|INFO`. A test that needs your judgement prints
  `ask: <question>` and returns INFO; the web page and `fw_test.py` ask you and record the answer.

```powershell
# ESP-IDF's Python has pyserial
C:\Espressif\tools\python\v6.0.2\venv\Scripts\python.exe tools/fw_test.py --port COM7 --interactive
```

The report goes to `build/fw_test_report.md` (in the repository's `build/`, not committed).

## Bring-up order on a new board

1. The safety items in [TODO.md](../docs/TODO.md#safety-before-connecting-a-battery), before a battery.
2. The first time: hold BOOT, tap RESET, release BOOT, then `idf.py -p COMy flash`. After that, `usb.bootloader` (or a
   1200-baud touch on the console port) restarts into the ROM bootloader, which appears as **a different COM port**
   ([usbdev](components/usbdev/README.md#flashing-over-usb)). Always flash the bootloader too: it holds the latch hook.
   Copying `nerf_fw.bin` to `system/firmware.bin` on the drive also works, for the app only.
3. On USB power, with no battery: `status`, then `all`. Check `pwr.boot`, `sys.info` (PSRAM), `i2c.scan`, `imu.id`,
   `fs.df`.
4. Interactive tests: `in.wait trigger`, `sled.blink 3`, `snd.test`, `led.test`.
5. With a battery: `bat.read` against a meter, `chg.status`, then the latch: turn on with the trigger, `pwr.off`.
