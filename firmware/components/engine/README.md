# engine: profiles, pages of blocks, lights, buttons and motion

Plain C++17 with no ESP-IDF, so the same code runs in three places:

| Where | How it is built |
|---|---|
| The firmware | An ESP-IDF component (`idf_component_register` when `ESP_PLATFORM` is set) |
| Host tests | A static library, built by [`firmware/test/host`](../../test/host) through `tools/host_test.py` |
| The web page | WebAssembly, through [`web/engine/wasm_api.cpp`](../../../web/engine/wasm_api.cpp) and `tools/web_engine.py`, into `web/engine.js` |

**Started 2026-12-08. Rewritten 2026-12-15 for profile format 2 (pages and blocks). Runs on the board since 2026-12-15
([main/player.cpp](../../main/player.cpp), below).** The behaviour it implements is described in [docs/blocks.md](../../../docs/blocks.md). Format 1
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
| `trace.h` | `Trace`: what the engine did, as records (start block fired, page start, end, stop, refused, sound, sound done, variable), and snapshots of where each thread is. The board's `trace.stream` and the simulator's `bfx_trace` send the same JSON |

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
- **By hand** (the console, the link, the web page): `inject("trigger.held 1200")` makes an event as if it happened; `fire_start(i)` runs
  one start block alone (its condition and the priority rules still apply); `start_page`, `halt_page` (its stopped blocks run),
  `stop_all` and `set_var`.
- **Where each thread is:** `snapshot()` gives each thread's page, what it waits on (time and ms left, a sound, an event, a condition, its
  branches) and its block as a path into the compiled JSON: `do.3` is the 4th block of the page's `do`, `do.3.then.0` the first block
  inside it, then `.else.1`, `.do.0` (a repeat) and `.together.1.0` (a branch). The path counts blocks as the file lists them, so a
  block the loader dropped still has its place. `Sink::start` and `Sink::var` report start blocks firing (or refused) and variables
  changing.

## Using it on the board

**Done 2026-12-15:** [`firmware/main/player.cpp`](../../main/player.cpp) does the five steps that were listed here.

| Step | How |
|---|---|
| Load | `config.json`, then `profiles/<name>/profile.json` for its `"profile"`. Every issue goes to `system/log.txt` (the first 12; a reload with the same problems logs one line) and to the status key `engine`. The reading runs in the `eng_load` task: a profile's JSON goes deep, and the 8 KB main task overflowed its stack reading the rifle profile (it needs about 10 KB; the task has 16 KB) |
| Sounds | Each sound the profile names, from the profile's folder, then `sounds/`. Preloaded into PSRAM at load (`audio::load_clip`) while they fit: at least 4 MB, or all free PSRAM but 1 MB. A sound that did not fit plays with `play_file` from the drive, queued to the loader task so the engine never waits on the drive. The log says how many are in memory |
| Sink | `play` returns an id at once (`audio::new_id`), plays a preloaded clip or queues the file; `stop` by `all`, channel or file; ended ids (`take_finished`) go back as `sound_done` each step. `power_off` turns off through `power::shutdown` (reason `profile`), the normal order |
| Buttons | `inputs` presses and releases (with their time) go through `ButtonFsm` to `Engine::button`. A trigger already down at start is the pull that turned the board on: `begin_held`, so it is not a press |
| Motion | Every IMU sample from `imu::since`, in order, with its own time, to `motion_sample` |
| LEDs | The `engine` task (core 1) calls `advance` and, at 50 Hz, `render`; `leds::set_engine_frame` takes the frame, and the LED task applies brightness and the current limit as for any frame. A test command that sets LEDs (`led.*`) has them for 10 s |
| Power | USB and the battery voltage every 500 ms to `set_usb` and `set_battery` |
| Reload | After `file.commit` of `config.json`, a file in the active profile's folder, or a sound it uses from `sounds/`; and when the PC gives the drive back. 400 ms after the last such file, so a profile and its sounds load once. `set_profile` keeps the mode, ammo and other variables where they still fit |

Console: `eng.status`, `eng.run <page>`, `eng.stop [page|all]`, `eng.event <event> [ms]`, `eng.set <var> <value>`, `eng.reload [all]`.
Link: `engine.*` and `trace.stream` ([link README](../link/README.md)).

## Tests

```powershell
py -3 tools/host_test.py            # build and run every host test (clang++ or g++, cmake and ninja)
py -3 tools/host_test.py motion     # only tests whose name contains "motion"
py -3 tools/web_engine.py --test    # rebuild web/engine.js with emsdk and run its Node test (bfx_trace, bfx_inject, bfx_fire_start ...)
node web/test/blocks_test.js        # the block editor's compile and decompile; the compiled examples load in engine.js
py -3 tools/web_test.py             # the pages' browser tests, index_sim_test among them (the simulator runs this engine)
```

The host tests load the real examples in [`firmware/examples`](../../examples), and also run the LED limiter's, the effects' and the WAV
reader's self-tests.
