# engine: profiles, rules, lights, buttons and motion

Plain C++17 with no ESP-IDF, so the same code runs in three places:

| Where | How it is built |
|---|---|
| The firmware | An ESP-IDF component (`idf_component_register` when `ESP_PLATFORM` is set) |
| Host tests | A static library, built by [`firmware/test/host`](../../test/host) through `tools/host_test.py` |
| The web page | WebAssembly, through [`web/engine/wasm_api.cpp`](../../../web/engine/wasm_api.cpp) and `tools/web_engine.py`, into `web/engine.js` |

**Started 2026-12-08. Tested on the host and in the page; not yet connected to the firmware's drivers.** The behaviour it implements is
described in [docs/modes.md](../../../docs/modes.md).

## What is here

| Header | What it does |
|---|---|
| `value.h` | A JSON value, a reader (comments allowed, line and column in errors, no trailing commas) and a writer |
| `profile.h` | Loads and checks `profile.json` and `config.json`. Each problem is an `Issue` with a level, a place ("Auto, rule 2, action 1") and a message. LED groups, LED lists, colours, conditions |
| `engine.h` | `Engine`: runs the rules for each event and asks a `Sink` to play and stop sounds and turn off. Draws the LEDs on request |
| `lights.h` | The two LED layers and every effect |
| `buttons.h` | `ButtonFsm`: press, release, click, double, hold and repeat from raw presses, with the profile's timing |
| `motion.h` | `Mount` (sensor axes to the prop's), `MountCalibration`, the `Attitude` filter (pitch, roll, motion without gravity) and the motion `Detectors` |

## Rules it keeps

- **Time is passed in,** in milliseconds, never read from a clock. The same inputs give the same outputs, which the tests depend on. Random
  choices use a seeded generator (`set_seed`).
- **The board calls `advance(now)` often** (each LED frame), and may sleep until `next_due()`. Timers (waits, repeats, idle) run at their due
  time, not when `advance` notices them.
- **Every matching rule runs:** the profile's own rules, then the active mode's. Events that actions cause (`mode.enter`, `ammo.empty`,
  `ammo.low`, `ammo.full`) run after the current event, at most 64 in a row, so a rule that changes mode on `mode.enter` cannot loop forever.
- **`wake` runs before the event that ended idle.** `wait` delays the rest of its list; `run` starts a sequence alongside, at most 8 deep.
  Repeats stop when the mode changes or the board turns off.
- **Turning off** runs the `shutdown` rules, then asks the sink to power off 1.5 s later.
- **Motion:** each sample is corrected by the gyro bias, then turned into the prop's axes by the mounting (x down the barrel, y left, z up;
  pitch positive nose up, roll positive rolling right; the accelerometer reads +1 g up at rest). The filter trusts the accelerometer only
  between 0.7 and 1.3 g.
- **`set_profile` keeps the mode and ammo** where they still fit, so editing a profile in the page does not reset the blaster.

## Using it on the board (to do)

1. Read `config.json` and the active profile with `parse_json`, `load_board_config` and `load_profile`; log every issue.
2. A `Sink` that hands sounds to the mixer and turns off through the power component.
3. `inputs.cpp` feeds `ButtonFsm` (this also stops the turn-on pull sending a release), and its events go to `Engine::button`.
4. `imu.cpp` passes raw samples to `Engine::motion_sample`, dropping its own filter (this also fixes its pitch sign).
5. Each LED frame: `advance`, then `render` into the LED buffer, then the current limiter.

## Tests

```powershell
py -3 tools/host_test.py            # build and run every host test (clang++ or g++, cmake and ninja)
py -3 tools/host_test.py motion     # only tests whose name contains "motion"
py -3 tools/web_engine.py --test    # rebuild web/engine.js with emsdk and run its Node test
```

The host tests load the real examples in [`firmware/examples`](../../examples), and also run the LED limiter's, the effects' and the WAV
reader's self-tests.
