# engine: profiles, pages of blocks, lights, buttons and motion

Plain C++17 with no ESP-IDF, so the same code runs in three places:

| Where | How it is built |
|---|---|
| The firmware | An ESP-IDF component (`idf_component_register` when `ESP_PLATFORM` is set) |
| Host tests | A static library, built by [`firmware/test/host`](../../test/host) through `tools/host_test.py` |
| The web page | WebAssembly, through [`web/engine/wasm_api.cpp`](../../../web/engine/wasm_api.cpp) and `tools/web_engine.py`, into `web/engine.js` |

**Started 2026-12-08. Rewritten 2026-12-15 for profile format 2 (pages and blocks): tested on the host and in the page; not yet
connected to the firmware's drivers.** The behaviour it implements is described in [docs/blocks.md](../../../docs/blocks.md). Format 1
(modes and rules, [docs/modes.md](../../../docs/modes.md)) is no longer read: loading one gives an error that says so.

## What is here

| Header | What it does |
|---|---|
| `value.h` | A JSON value, a reader (comments allowed, line and column in errors, no trailing commas) and a writer |
| `profile.h` | Loads and checks `profile.json` (format 2) and `config.json`. Each problem is an `Issue` with a level, a place ("Page Fire, block 4.else.1", "Main, start 3") and a message. Variables, expressions, events, LED groups, LED lists, colours |
| `engine.h` | `Engine`: the interpreter. Runs the start blocks for each event and the pages as threads, and asks a `Sink` to play and stop sounds and turn off. Draws the LEDs on request |
| `lights.h` | The two LED layers and every effect. A bar shows any variable, or the battery |
| `buttons.h` | `ButtonFsm`: press, release, click, double and hold from raw presses, with the profile's timing |
| `motion.h` | `Mount` (sensor axes to the prop's), `MountCalibration`, the `Attitude` filter (pitch, roll, motion without gravity) and the motion `Detectors` |

## Rules it keeps

- **Time is passed in,** in milliseconds, never read from a clock. The same inputs give the same outputs, which the tests depend on. Random
  choices use a seeded generator (`set_seed`).
- **The board calls `advance(now)` often** (each LED frame, or every 10 ms), and may sleep until `next_due()`. Waits run at their due time,
  not when `advance` notices them.
- **Threads:** a fixed table of `kMaxThreads` = 8, one per running page and one per `together` branch. A page or a `together` that would
  need more is not started, and `Sink::page` says `NoRoom`. Each thread keeps its place in a stack of frames, at most `kMaxNesting` = 10
  blocks deep (the loader refuses deeper). No heap is used while running, except for the profile itself.
- **A thread runs at most `kBudget` = 256 blocks** before it lets the others run, and goes on 1 ms later: a loop without a wait cannot hang
  the board.
- **Start blocks run in their order** for each event. `becomes` start blocks and `wait_until` blocks are checked after every step, and
  `wait_until` also every 10 ms (for readings such as `page_ms` or `trigger.held_ms`), at most `kMaxChained` = 64 rounds after one input.
- **Interruption** as [docs/blocks.md](../../../docs/blocks.md#interruption): one state page, priorities 1 to 5, `restart` for equal
  priority; a stopped page's `stopped` blocks run at once (waits skipped) before the new page starts. `start_page()`, for the web page's
  "try this page", starts a page whatever the priority.
- **Sounds:** `Sink::play` returns an id, and the board calls `sound_done(id)` when that sound ends; "play and wait until done" waits for it.
  A sound played on a channel replaces the one there and releases a thread waiting for it, except that a loop of the same file on the same
  channel keeps going. `stop` ends sounds by `all`, channel or file name (any case).
- **Turning off** stops every page (no `stopped` blocks), runs the `shutdown` start blocks, and asks the sink to power off 1.5 s later.
- **Motion:** each sample is corrected by the gyro bias, then turned into the prop's axes by the mounting (x down the barrel, y left, z up;
  pitch positive nose up, roll positive rolling right; the accelerometer reads +1 g up at rest). The filter trusts the accelerometer only
  between 0.7 and 1.3 g.
- **`set_profile` keeps the variables** of the same name (within the new limits), so editing a profile in the page does not reset the
  blaster. Every page stops, and the Idle page starts again.

## Using it on the board (to do)

1. Read `config.json` and the active profile with `parse_json`, `load_board_config` and `load_profile`; log every issue.
2. A `Sink` whose `play` calls `audio::play_file(path, gain, &why, &id, loop)` and returns the id, whose `stop` ends sounds by channel and
   file (the sink keeps which id is on which channel), and whose `power_off` turns off through the power component. Each step,
   `audio::take_finished()` and `Engine::sound_done(id)` for each id.
3. `inputs.cpp` feeds `ButtonFsm` (this also stops the turn-on pull sending a release), and its events go to `Engine::button`.
4. `imu.cpp` passes raw samples to `Engine::motion_sample`, dropping its own filter (this also fixes its pitch sign).
5. Each LED frame: `advance`, then `render` into the LED buffer, then the current limiter. Battery and USB changes go to `set_battery` and
   `set_usb`.

`play_file` loads the whole file before it plays (tens of ms, and it borrows the drive from the PC), so the sink should not run in the LED
task: a small queue to a sound task, which reports the id back, keeps the frames steady.

## Tests

```powershell
py -3 tools/host_test.py            # build and run every host test (clang++ or g++, cmake and ninja)
py -3 tools/host_test.py motion     # only tests whose name contains "motion"
py -3 tools/web_engine.py --test    # rebuild web/engine.js with emsdk and run its Node test
node web/test/blocks_test.js        # the block editor's compile and decompile; the compiled examples load in engine.js
py -3 tools/web_test.py             # the pages' browser tests, index_sim_test among them (the simulator runs this engine)
```

The host tests load the real examples in [`firmware/examples`](../../examples), and also run the LED limiter's, the effects' and the WAV
reader's self-tests.
