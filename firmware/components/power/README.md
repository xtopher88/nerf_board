# Power, inputs and status LED

This file covers four pieces:

- the bootloader hook, in `bootloader_components/power_latch/`
- `components/power/`
- `components/inputs/`
- `components/status_led/`

The rules come from [firmware-plan.md](../../../docs/firmware-plan.md), section 9, and from
[rev-a/STATUS.md](../../../docs/rev-a/STATUS.md), "For the firmware".

## The power latch

The board stays on only while `PWR_HOLD` (GPIO47) is high, the trigger is pressed, or USB power is present.

### Who sets PWR_HOLD

1. **The bootloader hook** runs first, in `bootloader_before_init()`. That is before the bootloader's own start-up,
   and before the app is loaded from flash. It reads the reset reason, the trigger (`TRIG_SENSE`), USB power
   (`USB_PGOOD`) and the "shutting down" flag. Then it drives `PWR_HOLD` high or low. Each input is read 5 times,
   100 us apart, and the majority wins.
2. **`power::init()`** runs first in `app_main`. It reads what the hook decided and confirms it. If the hook left
   no record from this boot, `init()` applies the same table itself, later. `pwr.boot` then fails, to show it.

### The table

| Reset reason | Hold when | Rule name |
|---|---|---|
| Power-on, RESET button, unknown | trigger pressed or USB present | `power_on` |
| Software restart, panic, any watchdog, USB/JTAG reset | always | `normal_reset` |
| Brownout, power glitch, clock glitch | USB present | `brownout` |
| Any reset except power-on/RESET while the flag is set | USB present | `shutting_down` |

**One change from the plan's table.** With the flag set, a power-on or RESET reset still uses the `power_on` row
(trigger or USB). RTC memory can outlive a turn-off, because 3V3 decays slowly and VSYS sits near 1.35 V for
seconds. With the plan's strict row, a user who turns the board off and presses the trigger again a few seconds
later would find that it does not stay on. This is safe because the turn-off waits for the trigger to be released,
so a power-on reset during a turn-off sees the trigger released and does not hold. The flag still blocks the resets
that would otherwise always hold: software restart, panic and watchdog. The rule is `nerf_latch_rule()` in
`latch_shared.h`. **The owner should confirm this.**

### After the hook

On the real board, `power::init()` does not return in these cases:

- **The hook did not hold.** The board is losing power. `init()` sets the flag, forces the loads off and waits.
- **Standby.** The flag was set and the hook held only because of USB. The board was turned off while on USB.

In both cases the firmware sits in the **off state**:

- `PWR_HOLD` is low and the flag is set.
- The LED clock and data, `LED_EN` and `AMP_SD` are driven low.
- With USB, the status LED shows the charge state. Without USB, the power goes within about 100 ms.
- A **fresh trigger press** turns the board back on. It must see the trigger released for 200 ms, then pressed for
  50 ms. It then clears the flag, sets `PWR_HOLD` and restarts. The restart is a software reset, so the hook holds.

No other module starts in the off state, so no console commands work there.

On the **dev kit**, `init()` always continues. It logs what the real board would have done.

### The "shutting down" flag

The flag lives in RTC FAST memory, in the custom part of ESP-IDF's bootloader-reserved area
(`CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC`, 32 bytes, set in `config/power.defaults`).

- **The address is fixed and shared.** The bootloader computes it as the top of RTC FAST memory minus the size of
  `rtc_retain_mem_t`. The app's linker script places the same structure in the `.rtc_reserved` section at the same
  place. `pwr.boot` checks that the two addresses agree.
- **Nothing else uses it.** In ESP-IDF 6.0.2 only `bootloader_support` touches `rtc_retain_mem_t`, and only its own
  fields. The heap excludes `.rtc_reserved`, and the section is `NOLOAD`, so the app's start-up does not clear it.
- **It survives every reset except a loss of power.** That includes brownout. A brownout on the S3 is a system
  reset, which also resets the RTC registers (`RTC_CNTL_STORE*`), so those registers were not used.
- **Random memory reads as "clear".** The flag is set only when two words hold a fixed value and its inverse.
- **IDF's CRC.** IDF keeps a CRC over its own part of the area, not over ours
  (`CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC_IN_CRC` off). When the CRC is wrong (after power-up), IDF clears the whole
  area, ours included. The hook runs before that. It treats the flag as clear, starts the area afresh and makes
  the CRC valid, so the bootloader keeps the hook's record.

### PWR_HOLD through the hand-over

- GPIO47's IO MUX function 0 is `SPICLK_P_DIFF`. The hook selects the GPIO function (1) and sets the output level
  before it enables the output, so the pin never shows the other level.
- The hook then turns on the **pad hold** (`RTC_CNTL_DIG_PAD_HOLD_REG`). The pad keeps its state while other code
  changes its configuration, and through a core reset such as a watchdog reset. A software restart resets only the
  CPUs, so the GPIO stays high anyway. The app keeps the pad hold on while the board is on. It releases the hold
  only to turn off (`pwr.off`, `pwr.hold 0`).
- In ESP-IDF 6.0.2, nothing between the hook and `app_main` touches GPIO47. The bootloader only sets up the UART
  and flash pins. The octal PSRAM uses GPIO33 to 37, and the differential SPI clock on GPIO47/48 is not used.
  `rtc_init()` clears `DG_PAD_FORCE_UNHOLD`, which makes the pad hold take effect.

### Turning off: `power::shutdown(reason)`

The order follows firmware-plan.md section 9:

1. The shutdown hooks run in stages: `Sound`, then `Lights`, then `Files`, then `Other`. Modules add them with
   `power::add_shutdown_hook(fn, stage)`. The net module should add one that stops Bluetooth.
2. A safety net: LED clock and data are driven low, then `LED_EN`, then `AMP_SD`.
3. For a low battery, the status LED shows blink code 2. For a critical battery, it shows code 3.
4. The firmware waits until the trigger has been released for 50 ms. For a critical battery it waits at most 5 s.
5. The firmware sets the flag, then drops `PWR_HOLD`.
6. The board enters the off state described above. It never restarts by itself.

**On USB the board cannot turn off.** USB power keeps Q1 on, so "off" is standby. Removing USB then turns the
board off.

### Battery, charger and USB

- **Battery:** ADC1 channel 8 (GPIO9), 12 dB attenuation, curve-fitting calibration from eFuse. 32 samples are
  averaged, then multiplied by `NERF_VBAT_DIVIDER`.
- **Charger:** `CHG_STAT` low means charging. With USB present and `CHG_STAT` high, the battery is charged (or
  there is no battery). If `CHG_STAT` changes 4 or more times in 2 s, the state is `fault`.
- **USB:** `USB_PGOOD` low means present. It is polled every 20 ms and must be steady for 3 samples (60 ms).
  `power::add_usb_listener()` reports changes. The LED current ceiling (D7) should use it.
- **Low-battery monitor:** it reads the battery every 10 s.
  - Resting thresholds (warn 3.50 V, off 3.30 V) are compared only when every load probe
    (`power::add_load_probe()`) says idle. After 60 s without a quiet moment, it reads under load and compares
    only the critical threshold (3.10 V).
  - Turning off needs 3 readings in a row below the threshold. For critical, the 3 readings are 200 ms apart.
  - **It is disabled on the dev kit, and it never turns the board off while USB is present.**
  - Below 2.0 V on battery power, the reading must be wrong, so it never turns off on it.
- **At start-up,** before any load is on, `init()` reads the battery. Below 3.30 V without USB, it shows blink
  code 2, waits for the trigger to be released and turns off.

Profiles may raise the thresholds with `power::raise_thresholds()`, never lower them.

## Inputs

- Trigger (GPIO21), mode (GPIO40) and BOOT (GPIO0). All three read low when pressed.
- A task on core 1 samples them every 2 ms. A level must be steady for 10 ms (the debounce time).
- **Events:** `press`, `release`, `click`, `double`, `hold`, `repeat`.
  - `press` and `release` are immediate. Use `press` for firing.
  - `click` comes after the double-click window (300 ms) has passed with no second press.
  - `double` comes on the second release.
  - `hold` comes after 800 ms, then `repeat` every 250 ms while the button is still down.
- **A button already down at start-up** (the trigger held to turn the board on) gives no `press` and no `click`.
  Its `release` is reported.
- `inputs::add_listener(fn)` adds a listener (up to 8). Listeners run in the input task and must be quick.
- `inputs::set_timing()` changes the timing (for profiles).
- **Pull-ups:** on the dev kit, internal pull-ups on all three buttons. On the board, only BOOT gets the internal
  pull-up, added to its own.

## Status LED

GPIO38, high lights it. `set(on)`, `blink_code(n, repeat)` and `pattern(Off | On | Slow | Fast)`. Patterns run on
a 50 ms esp_timer, which runs only while a pattern is active.

| Code or pattern | Meaning |
|---|---|
| 2 flashes | Battery low: turning off |
| 3 flashes | Battery critical: turning off |
| 4 flashes | Power latch fault (reserved) |
| Slow (1 s on, 1 s off) | Off on USB: charging |
| On | Off on USB: charged |
| Fast | Off on USB: charger fault |

On the DevKitC-1 v1.1, GPIO38 is the on-board RGB LED's data line, so that LED flickers.

## Test commands

The flags are A (in `all`), I (needs a person) and D (destructive).

| Command | Flags | What it does |
|---|---|---|
| `pwr.boot` | A | Reset reason, the hook's decision and inputs, and when it drove `PWR_HOLD` (ms after power-on). Also when the app confirmed it, the pad level and pad hold, the flag, and the RTC address check. Passes if the hook left a record this boot, the addresses agree and (on the board) the pad is high and held |
| `pwr.status` | A | State, battery (cached), thresholds, USB, charger, `PWR_HOLD`, how many hooks and listeners |
| `bat.read [samples]` | A | Reads the battery now. Passes from 2.5 to 4.4 V. Skips on the dev kit when the reading is outside that range (no divider) |
| `chg.status` | A | `USB_PGOOD` and `CHG_STAT` levels, and the charge state |
| `pwr.hold <0\|1>` | I | Drives `PWR_HOLD` directly, to measure GPIO47. Works only on USB or the dev kit: on battery alone, low would turn the board off without the turn-off order. `0` also sets the flag, and `1` clears it. Asks whether the meter agrees |
| `pwr.off` | D | `shutdown(Test)`. Never returns. Standby on USB. A fresh trigger press turns the board back on |
| `in.state` | A | Each button's pin level, pressed state and event counts |
| `in.wait <trigger\|mode\|boot> [timeout_s]` | I | "Press it now". Passes when the press is seen, and shows the release. Fails on timeout (15 s by default) |
| `in.log [seconds]` | I | Prints every button event for 10 s by default |
| `sled.set <0\|1>` | I | LED on or off, then asks whether it is |
| `sled.blink <1..9> [repeat]` | I | A blink code once (and waits), or repeating. Then asks what was seen |

Status keys: `power`, `inputs`, `status_led`.

## To check on hardware

The latch, the turn-off order, the battery and charger readings, the switches and the status LED work on the revision B board
(December 2026). This list was written before the boards were built. Which of its detailed measurements have been done is not recorded here.

**Dev kit (ESP32-S3-DevKitC-1, N16R8):**

1. **GPIO47 and GPIO48 voltage** (VDD_SPI). Use `pwr.hold 1` and measure GPIO47. It should be about 3.3 V. At
   1.8 V, Q2 might not turn on.
2. **EN to `PWR_HOLD` time.** Put a logic analyser on EN and GPIO47, then power-cycle and press RESET. The target is
   under 50 ms. Compare it with `pwr.boot`'s "driven at ... ms after power-on". That figure assumes the RTC timer
   starts at power-on. Check that, and check that the RC slow clock conversion is within a few percent.
3. **GPIO47 stays high from the hook to `app_main`,** with no glitch. Use the logic analyser across a power-on with
   the trigger held (a wire to ground on GPIO21), then `sys.reboot`, then a panic or watchdog reset.
4. **The pad hold survives a watchdog reset** (core reset): GPIO47 must not dip. Check also how long it is low
   across a brownout reset (it should be low, and stay low, without USB).
5. **The flag survives** `sys.reboot` and a watchdog reset, and reads as clear after a power cycle. Use `pwr.hold 0`,
   `sys.reboot`, then `pwr.boot`: the rule should be `shutting_down`.
6. **Internal pull-ups** on the dev kit: `in.state` should show all buttons released with nothing connected.
7. **Debounce and events** with real microswitches: `in.log`, then `in.wait trigger`.
8. **ADC calibration:** compare `bat.read` with a meter at 3.0, 3.7 and 4.2 V through a 1:1 divider.
9. **`CHG_STAT` and `USB_PGOOD`** with the BQ24074 breakout: charging, charged, no USB. Check whether the charger
   blinks `CHG_STAT` on a fault, and whether 4 changes in 2 s is the right test.
10. **The turn-off order** with the breadboard latch (AO3401A and 2N7002), using `pwr.off`: the trigger wait, the
    standby on USB, and waking with the trigger.

**Revision B board:**

1. The latch timing with the real Q1. Press the trigger briefly: how short a press still turns the board on?
2. A brownout or watchdog during a slow turn-off must not turn the board back on (rev-a/STATUS.md).
3. RESET on battery power turns the board off. RESET on USB keeps it on.
4. The start-up battery check, and the monitor's thresholds against real cells.
5. The standby charge display.
