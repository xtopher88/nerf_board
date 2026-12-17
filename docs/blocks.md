# Blocks: the phone workflow and behaviour model v2

Started 2026-12-15. **This replaces the modes and rules of [modes.md](modes.md)** (profile format 1) with pages of blocks (profile format
2). The decisions the owner made are marked as decided in [Decisions](#decisions). The rest is a proposal.

## Status

| Stage | What | Status |
|---|---|---|
| 0 | This document | **Done 2026-12-15** |
| 1 | Sensors tab on the phone, and the `sense` event from the board | **Done 2026-12-15.** Host tests, `link_test.js`, `phone_test.html` (demo board) pass. On the board, `nerf_link.py test` passes 26 of 26, including `sense.stream`'s reply; its events on a real button press are not checked yet (needs a person) |
| 2 | Sounds tab on the phone: list, play, rename, delete, convert and upload | **Done 2026-12-15.** `file.rename` in the firmware; uploads with two chunks in flight. Host tests, `link_test.js` and `phone_test.html` pass. On the board, `nerf_link.py test` passes 30 of 30 (rename, and two chunks in flight: 25 to 27 KB/s one at a time against 30 to 36 KB/s, nothing dropped). The Sounds tab itself has run only against the demo board, not a real board from Edge |
| 3 | Format 2, the engine as an interpreter, the block editor in both pages | **Done 2026-12-15** (the engine on the board: stage 6). The engine reads format 2 only and runs pages as threads; 64 host tests pass; `web/engine.js` rebuilt with emsdk, its smoke test passes. Blockly 13.5.1 is in `web/vendor/blockly`. The block editor is the Blocks tab of `index.html` and the Profile tab of `phone.html`; every example comes back the same from blocks (`blocks_test.js`, 20 checks; `blocks_test.html`, 17). `index_sim_test.html` (28) runs the examples in the simulator, renames, "wait until done"; `phone_test.html` (53) edits blocks against the demo board. Audio has sound ids and loops: `snd.ids` passes on the rev B board, and `nerf_link.py test` 30 of 30 after the update. Not done: the engine on the board's drivers ([Firmware changes](#firmware-changes)); the Profile tab not yet tried on a real phone |
| 4 | Tap LEDs to put them in a group | **Done 2026-12-15.** Setup on the phone has a picture of the strip: pick a group, tap LEDs to add or take them out (the group is written as ranges, `0-2,5`); dots show the other groups an LED is in. "Show the group on the board as I tap" lights each tap on the board (`led.set`). "Try it" runs an effect on the group in the picture, with a second copy of engine.js. `phone_test.html` (61 checks, demo board) covers it. Not tried on the real board or a real phone. The board itself cannot run an effect on a group until the engine runs there |
| 5 | Sounds go with the profile: Send sends every sound the profile names, converted; placeholders for names with no file; files the board has unchanged are skipped (`file.stat`); loaded sounds kept in the browser; the Sounds tab shows the board | **Done 2026-12-15.** `web/sound.js` holds the converter and the placeholder sounds for both pages. `file.stat` in the firmware, `link.js`, `nerf_link.py`, the shared vectors (9) and `demo.js`. `link_test.js` 156 checks, `index_board_test.html` 11 (Send with placeholders, the board's own sounds kept, a second Send sends nothing, a 44.1 kHz stereo file goes as 22050 Hz mono, the Board column), `index_sim_test.html` 30 (IndexedDB), `phone_test.html` 64 (Send placeholders). On the rev B board `nerf_link.py stat` gives the size and CRC-32 of the owner's `profile.json` (matches the PC's), "no such file", and a folder. Send from the desktop page to the real board over Web Bluetooth not tried yet |
| 6 | The engine runs on the board | **Done 2026-12-15.** `main/player.cpp`: loads `config.json` and the active profile (issues to `system/log.txt` and the `engine` status key), preloads its sounds into PSRAM (`audio::load_clip`), buttons through `ButtonFsm` (the turn-on pull is not a press), every IMU sample, LED frames through the limiter, battery and USB, a reload 400 ms after a file of the active profile is saved or the PC gives the drive back, and `eng.*` console commands. On the rev B board with the owner's Rifle profile: it loads (14 pages, 0 errors, 20 warnings: no `muzzle` and `bar` LED groups in this board's `config.json`, and no sound files); `eng.event trigger.press` runs Fire (ammo 30 to 29); with the 11 placeholder sounds sent over Bluetooth, each save reloaded it, all 11 went into PSRAM (293 KB, the load took 58 ms), and a trigger played `fire2.wav` from memory (its `done` 230 ms later, the clip's length). `nerf_link.py test` 35 of 35, upload speeds as before (7.0 KB/s for 20 KB, 11.5 KB/s with 2 in flight). The first build crashed at boot and was rolled back by the firmware update's check: reading the profile overflowed the main task's 8 KB stack (it needs about 10 KB); the loading now runs in its own task with 16 KB (6.3 KB left after loading the rifle). Not tried: a real trigger pull (nobody at the bench), a profile with a turn-off block, battery and USB events from the engine's side |
| 7 | Run parts of a profile on the board from the pages | **Done 2026-12-15.** Link: `engine.state`, `engine.run`, `engine.stop`, `engine.event`, `engine.fire` (one start block), `engine.button` (the simulator's buttons press the board's), `engine.set`, `engine.reload`, in the firmware, `link.js`, `nerf_link.py` (`engine` command), the shared vectors (13) and `demo.js`, which runs a copy of `engine.js` as the board. The block editor: **▶ Run on board**, **Fire** (bar, or right-click a start block), **■ Stop all**, variable chips, **Live**, in both pages. `index_board_test.html` 23 checks against the demo board; `phone_test.html` 66. On the real board from Edge over Web Bluetooth (driven through DevTools): Fire's start record came back in 100 to 500 ms, Run on board, the page's TRIGGER held in full auto fired on the board (ammo 30 to 22), and a Live edit (ammo's max to 45) reached the board 2.4 s after the edit and was running 1 s later. Not tried on a phone |
| 8 | Watch the profile running on the board | **Done 2026-12-15.** `engine/trace.h`: records and snapshots, the same from the board (`trace.stream`, at most 10 a second, 2 while files are being sent) and the simulator (`bfx_trace`). Each thread's block as a path into the compiled JSON; `blocks.js` maps it to its blocks (`pathIds`, `startIds`). Watch: simulator or board outlines the running block in the thread's colour with "waiting 350 ms" or "waiting for sound", flashes start blocks green or red (refused), and shows the LEDs, variables, threads and an event timeline. Host tests (70), the engine smoke test, `blocks_test.js` (58: every path lands on its block, and the engine's own path lands on the burst's wait), `index_sim_test.html` 35, `index_board_test.html`, `phone_test.html`. On the real board: snapshots and records arrive, Reload's wait block is outlined with "waiting 304 ms", Fire in full auto shows its thread; the IMU stream kept 202 Hz with nothing lost while the trace ran. Pause and step: not done ([open question 18](#decisions)) |
| 9 | Preparing sounds in both pages: decode anything the browser plays, trim the silence (threshold) or by hand on a waveform, level to a peak or loudness (RMS) target, size and Bluetooth time before and after | **Done 2026-12-16.** `web/soundprep.js` (the card) on `web/sound.js` (`findTrim`, `prepare`, `levels`, `size`). The phone: every sound added gets the card. The desktop: ✂ on a loaded sound, then Apply. `sound_test.js` (trim, level, limits), `phone_test.html` (77: the card, trimming half a second each side, the size line), `index_sim_test.html` (45: ✂ and Apply). Not tried on a real phone |
| 10 | IMA ADPCM, 4:1: the board decodes it as it loads a sound (`play_file`, `snd.play`, and the engine's preloading); the pages send ADPCM by default, 16-bit PCM as a setting; the simulator decodes it | **Done 2026-12-16.** `wav.cpp` decodes format 0x0011, mono and stereo (downmixed), short last blocks and the `fact` length; the "not supported yet" error is gone. Host tests (76): a block worked by hand, ffmpeg's own mono and stereo files against ffmpeg's decoding, sample for sample, and `sound.js`'s encoder output, also against ffmpeg. `sound_test.js` checks the page's decoder against the same files. On the rev B board: `snd.selfcheck` passes (an ADPCM block decoded on the board); a 5 s ADPCM file loads in 61 ms against 67 ms for the same sound as 16-bit (55 KB against 221 KB); the Rifle with its 11 placeholder sounds as ADPCM (78 KB against 301 KB) preloads all 11 into PSRAM (293 KB, 46 ms), and `eng.event trigger.press` fires (ammo 30 to 29) with no underruns; `snd.ids` reports an ADPCM sound's end after 224 ms. **Not done: listening** (nobody at the bench: the owner should listen to `snd.play` of an ADPCM sound and its PCM twin) |
| 11 | A shared sound library: the `blaster-fx-sounds` repository, and a Library panel in both pages | **Scaffolded 2026-12-16** in `C:\Projects\AI_Design\blaster-fx-sounds` (git initialised, nothing committed, not on GitHub). `index.json`, 18 generated sounds (CC0) and the two example profiles as packs, `tools/build_index.py` (checks format, length, licence fields; writes the index), a GitHub Action, `CONTRIBUTING.md`. `web/library.js`: the Library panel on the Sounds tabs: an address (default the repository on raw.githubusercontent.com) or a local folder, search by name and tag, ▶ in the browser, Add (as its own name or one the profile plays), Install a pack. Files kept in IndexedDB. `phone_test.html` and `index_sim_test.html` check it from a folder; loading the real folder over http and installing the Rifle pack was checked once by hand in headless Edge. Not done: the optional sound designer |

## In short

- **The phone page has one tab per job:** the LEDs (Setup), the sounds, the sensors, and the profile. Each tab works on the board's
  files straight away, over Bluetooth.
- **A profile is a set of pages of blocks,** as in Scratch or Blockly. The **Main** page holds *start blocks*: "when the trigger is pressed,
  start the page Fire". Every other page is a list of blocks that run in order: play a sound, run a light effect, wait, set a variable.
- **Buttons have no built-in meaning.** There are two, with names you choose (for example Trigger and Side). "Mode" is not built in any
  more: it is a variable, checked in conditions like any other.
- **Pages run as threads on the board.** A *state* page is what the blaster is doing now (ready, firing, reloading); only one runs at a time.
  A *background* page runs alongside (a muzzle flash, a low-battery beep). Priorities decide what may interrupt what.
- **The editor is Blockly,** in both pages, with no network needed. Blockly's own save format stays in the browser. The page compiles the
  blocks to compact JSON for the board (`blaster-fx-profile/2`), and can turn that JSON back into blocks.
- **The engine stays the firmware's own C++,** now a small interpreter. The same code runs on the board, in the host tests and in the
  simulator (WebAssembly).

## The phone workflow

`web/phone.html` connects to one board over Bluetooth and changes its files. Nothing is written until **Save**, except where a tab says so
(sounds are uploaded at once).

| Tab | What it is for | Files |
|---|---|---|
| **Board** | Status, restart, a test command | none |
| **Setup** | The LEDs: count, colour order, current limits, groups (tap the LEDs of a picture of the strip to make a group). The mounting and calibration | `config.json` |
| **Sensors** | Live: the accelerometer and gyro as graphs, pitch and roll, both buttons, battery voltage and percent, USB and charging. For checking the wiring and tuning motion thresholds | none |
| **Sounds** | The overall volume (in `config.json`). The sounds on the board: play on the board, rename, delete, space used. Add sounds from the phone or the Library: they are converted on the phone to what the board plays (mono, 22050 Hz, IMA ADPCM or 16-bit WAV), trimmed and levelled, before they are sent. Install a pack from the Library | `config.json`, `sounds/`, `profiles/<name>/*.wav` |
| **Profile** | The blocks: the Main page and the named pages, one canvas at a time. Settings: name, button names, timing | `profiles/<name>/profile.json` |

**Why one canvas per page:** a phone screen fits about a dozen blocks. Small pages keep each canvas short enough to drag blocks with a finger,
and a page's name says what it is for.

**Sounds are big for Bluetooth.** Uploads run at about 16 KB/s. One second of sound at 22050 Hz mono is 43 KB as 16-bit, so about 3 s to
send, and 11 KB as IMA ADPCM, under 1 s. The pages send ADPCM unless told otherwise (a 44.1 kHz stereo file is 16 times larger), and
trimming the silence at the ends cuts more. Each sound's card shows the size and time before and after.

## The behaviour model

### Buttons

Two buttons, `trigger` and `side`. `trigger` is the TRIG connector, which also turns the board on. `side` is the connector the hardware calls
MODE. A profile gives each a name for the editor (`"buttons": { "trigger": "Trigger", "side": "Pump" }`); the name does not change what it
does.

Each button gives:

| Event | When |
|---|---|
| `press` | The moment it goes down |
| `release` | The moment it comes up |
| `click` | Pressed and released once, after the double-click window has passed |
| `double` | Two quick presses |
| `held` | Held down for a time the start block gives (`"ms": 800`). Different start blocks may use different times |

The pull that turns the board on gives no events until it is released.

### Variables

A profile declares its variables, each with a starting value and optional limits:

```jsonc
"vars": { "ammo": { "init": 30, "min": 0, "max": 30 }, "mode": { "init": 0, "min": 0, "max": 2 } }
```

Setting or changing a variable keeps it within its limits. A change may wrap round instead (`"wrap": true`): the usual way to step through
modes. Variables are whole numbers. They start again at their `init` when the board turns on.

**Readings** can be used in conditions too: `pitch`, `roll` (degrees), `battery` (percent), `usb` (1 or 0), `trigger.down`, `side.down`
(1 or 0), `trigger.held_ms`, `side.held_ms` (how long it has been down, or how long the last press was), `page_ms` (how long this page has
run), and `<var>.min`, `<var>.max`.

### Start blocks

The Main page holds the start blocks. Each names an event, an optional condition, and the page to start:

| Start | Event names |
|---|---|
| A button | `trigger.press`, `trigger.release`, `trigger.click`, `trigger.double`, `trigger.held` (with `ms`), and the same for `side` |
| A motion | `motion.<name>`, and `motion.<name>.end` when a tilt ends. The motions are named on the Main page (spike, rack, turn, tilt, shake, with their axes and thresholds, as in format 1) |
| No input | `idle`, after `s` seconds with no button and no motion |
| Power | `boot` (turned on), `shutdown` (turning off: 1.5 s for sounds and lights), `battery.low`, `usb.in`, `usb.out` |
| A condition | `becomes`: the moment its condition turns true. "Ammo is empty" is `becomes ammo == 0` |

The Main page also names the **Idle page**: the state page the blaster goes back to when a state page ends.

### Pages and blocks

A page is a list of blocks. Its settings:

| Setting | Values | Meaning |
|---|---|---|
| `kind` | `state` or `background` | Only one state page runs at a time. Background pages run alongside it and each other |
| `priority` | 1 to 5 | What may interrupt it (below) |
| `stopped` | blocks | Optional. Runs, all at once, when the page is interrupted, before the new page starts |

The blocks:

| Block | JSON | Notes |
|---|---|---|
| Play a sound | `{ "sound": "fire.wav", "gain": 0.8, "loop": false, "channel": "hum", "wait": true }` | A list picks one at random. A new sound on a channel replaces the old one, except that a loop already playing the same file there keeps going. `wait`: wait until it is done |
| Stop sounds | `{ "stop": "hum" }` | `all`, a channel or a file |
| Light effect | `{ "light": "pulse", "color": "#0040ff", "leds": "muzzle", "period_ms": 2000, "for_ms": 3000 }` | The effects and layers of format 1. `for_ms`: the effect ends after that long |
| Wait | `{ "wait": 350 }` | Milliseconds |
| Wait for an event | `{ "wait_for": "trigger.release", "ms": 2000 }` | Any start event name. `ms`: give up after that long (optional) |
| Wait until | `{ "wait_until": [">=", "page_ms", 800] }` | A condition. `ms` as above |
| Set a variable | `{ "set": "ammo", "to": "ammo.max" }` | |
| Change a variable | `{ "change": "mode", "by": 1, "wrap": true }` | |
| If | `{ "if": [">", "ammo", 0], "then": [ ... ], "else": [ ... ] }` | `else` is optional |
| Repeat | `{ "repeat": 3, "do": [ ... ] }`, `{ "repeat_while": ["==", "trigger.down", 1], "do": [ ... ] }` | |
| Do together | `{ "together": [[ ... ], [ ... ]], "until": "all" }` | Branches run side by side. `until`: `all` waits for every branch, `any` stops the rest when the first ends |
| Go to a page | `{ "goto": "Reload" }` | This page stops (without its `stopped` blocks) and the other runs in its place |
| Start a page | `{ "start": "Flash", "restart": false }` | As a start block would: the same rules |
| Back to idle | `{ "end": true }` | Ends this page. A state page hands over to the Idle page |
| Turn off | `{ "power": "off" }` | The usual order: `shutdown` start blocks, then off |

**Conditions and values** are small expressions, written as lists: `[">", "ammo", 0]`, `["and", [">=", "trigger.held_ms", 800], [">=",
"ammo", 3]]`, `["not", ["==", "mode", 2]]`. A value is a number, a variable or reading by name, or `["+", a, b]` (also `-`, `*`, `/`, `%`,
`min`, `max`, `random` from a to b). Comparisons: `==`, `!=`, `<`, `<=`, `>`, `>=`. Logic: `and`, `or`, `not`. True is not 0.

### Interruption

| Starting | What happens |
|---|---|
| A state page, no state page running | It starts |
| A state page, priority higher than the running state's | The running state's `stopped` blocks run, then the new page replaces it |
| A state page, priority equal | Only if the start block says `"restart": true`; then as above. This is also how a page restarts itself (fire again while still firing) |
| A state page, priority lower | Nothing happens |
| A background page that is not running | It starts alongside |
| A background page already running | Restarts if `"restart": true` (its `stopped` blocks run first); otherwise nothing happens |

- **The end of a state page** (or `end`) starts the Idle page. When the Idle page itself ends, it stays the state, with its priority, until
  something interrupts it.
- **At boot** the `boot` start blocks run first. If none of them started a state page, the Idle page starts.
- **Turning off** stops every page (no `stopped` blocks), then runs the `shutdown` start blocks, and turns off 1.5 s later.
- **Sounds and lights belong to no page.** Stopping a page does not stop its sounds or lights; its `stopped` blocks can.
- **Limits:** at most 8 threads (pages and `together` branches). A page that would go past that is not started, and the log says so. A
  thread runs at most 256 blocks before it lets the others run, so a loop without a wait cannot hang the board.

### Timing rules

As format 1: time is passed in, never read from a clock, so the same inputs give the same result on the board, in the tests and in the page.
Within one event, start blocks run in their order on the Main page. A page's blocks run at once up to the first block that waits. Events that
blocks cause (`becomes`, a variable changing) are handled after the current step, at most 64 in a row.

## The format

`blaster-fx-profile/2`, JSON with comments allowed, one `profile.json` per folder under `profiles/` as before.
[`schema/profile.schema.json`](../schema/profile.schema.json) describes it. The engine's own checks are the reference.

```jsonc
{
  "format": "blaster-fx-profile/2",
  "name": "Rifle",
  "buttons": { "trigger": "Trigger", "side": "Side" },
  "timing": { "double_ms": 300 },
  "vars": { "ammo": { "init": 30, "min": 0, "max": 30 }, "mode": { "init": 0, "min": 0, "max": 2 } },
  "motions": { "rack": { "type": "rack", "axis": "x", "g": 1.2, "within_ms": 500, "cooldown_ms": 600 } },
  "main": {
    "idle": "Ready",
    "starts": [
      { "on": "boot", "page": "Boot" },
      { "on": "trigger.press", "if": [">", "ammo", 0], "page": "Fire", "restart": true },
      { "on": "side.click", "page": "Next mode" },
      { "on": "motion.rack", "page": "Reload" }
    ]
  },
  "pages": {
    "Ready": { "kind": "state", "priority": 1, "do": [
      { "light": "pulse", "color": "#0040ff", "leds": "muzzle", "period_ms": 2500 },
      { "sound": "hum.wav", "loop": true, "gain": 0.25, "channel": "hum" } ] },
    "Fire": { "kind": "state", "priority": 3, "do": [
      { "repeat_while": ["and", ["==", "mode", 2], ["==", "trigger.down", 1], [">", "ammo", 0]], "do": [
        { "sound": ["fire1.wav", "fire2.wav"] }, { "change": "ammo", "by": -1 }, { "wait": 100 } ] } ] }
  }
}
```

The whole examples are [`firmware/examples/profiles`](../firmware/examples/profiles): the Rifle (three fire modes on the side button, rack to
reload, aim up to scan) and the Charge pistol (tap to fire, hold to charge).

**Blockly's own JSON stays on the phone or PC.** The board gets only this format. Loading a profile builds the blocks from it, so a profile
written by hand, or by another tool, opens in the editor too. Block positions on the canvas are not kept in the board's file: the editor lays
the blocks out again.

## The block editor

`web/blocks.js`, used by both pages, on Blockly 13.5.1 (Apache 2.0, in `web/vendor/blockly`: the compressed library, English messages and
its media; no network needed). The phone uses Blockly's touch renderer (Zelos), the desktop the classic one.

- **One canvas at a time:** a list picks the Main page or a page. **+ Page**, **Rename** and **Delete** are beside it, and on the Main page
  the Idle page. Renaming a page renames every block that names it. In the simulator, **▶** starts the page shown.
- **Main page:** the start blocks, one per row: "when *event* *time* if *condition* start *page* restart". The time is ms for "is held"
  and seconds for "no input". Their order in the file is their order on the canvas, top to bottom.
- **A page:** one "page" block with its kind and priority, holding its blocks, and a "when stopped" slot. Toolbox: Sound, Light, Wait,
  Variables, Control, Pages and Values (numbers, variables, readings, comparisons, and/or/not, arithmetic, random).
- **Lists come from the profile:** sounds (the files the profile names, and those beside it), variables, pages, motions, the button names.
  A value typed by hand that is not in a list is kept.
- **Anything the editor cannot show as blocks** (a key it does not know, a block from a newer format) is kept as a block holding its JSON,
  so loading and saving never loses it.
- **Compile and decompile** are plain functions on Blockly's save JSON, so `node web/test/blocks_test.js` tests them without a browser.
- **The layout** (where blocks sit) is kept in the browser, per profile name, and used again only while it still compiles to the profile
  being opened. Otherwise the editor lays the blocks out itself.
- **Renames elsewhere follow into the blocks:** a motion (Motions), a variable (Profile), an LED group (Board or Setup), a sound file (the
  phone's Sounds tab).
- **Running on the board:** with a board connected, a page has **▶ Run on board**; **Fire** runs one start block (select it, or
  right-click it); **■ Stop all**. Fire, Stop all and the variable chips go to the board while one is connected, unless the simulator
  is being watched; the phone has no simulator, so everything goes to the board.
- **Watch: simulator / board:** the block each running page is at is outlined, a colour per thread, with a label ("waiting 350 ms",
  "waiting for sound", "waiting for motion.rack"). Start blocks flash green when they fire and red when the priority rules refuse them.
  A panel above the canvas shows the LEDs, the variables (tap one to set it), the threads (tap one to open its page) and the last
  60 events. The engine names a block by its path in the compiled JSON (`do.3.then.0`); `pathIds` turns that into Blockly's ids.
- **Live:** each edit goes to the board as `profile.json` about a second after the last one, and the board reloads it if it is the
  active profile, keeping its variables. Sounds and `config.json` still go with Send (the phone: Save).

## Firmware changes

| Where | Change | Stage |
|---|---|---|
| `components/link` | `sense.stream {on}` and the `sense` event: both buttons, battery mV and percent, USB and charging, sent when one changes | 1 |
| `components/link` | `file.rename {path, to}`, so renaming a sound does not send it again | 2 |
| `components/audio` | Each sound gets an id. `take_finished()` lists the ids that ended (played out, stopped, or replaced), for "wait until done". `loop`, and `stop_id()` for one sound. `snd.ids` checks it | 3, done |
| `components/engine` | Format 2: the loader, and the interpreter in place of the rules. Lights, motion, button timing and `config.json` stay | 3, done |
| `components/engine` | The `Sink` returns a sound id from `play()`, and the board tells the engine `sound_done(id)` | 3, done |
| `main` | Running the engine on the board (`player.cpp`): the steps in [the engine's README](../firmware/components/engine/README.md#using-it-on-the-board) | 6, done |
| `components/audio` | Clips loaded in advance: `load_clip`, `play_clip`, `release_clip` (counted, safe to release while playing); `new_id`, `play_file_as` | 6, done |
| `components/leds` | `set_engine_frame` (the engine's frame, through brightness and the limiter); a test command's LEDs win for 10 s | 6, done |
| `components/power` | Turn-off reason `profile` | 6, done |
| `components/link` | `file.stat {path}`: size and CRC-32, so Send skips files the board has | 5, done |
| `components/link` | `add_command`, `set_pump`, `send_event`, `files_busy` for other components; `engine.*` and `trace.stream` from `main` | 7, 8, done |
| `components/audio` | IMA ADPCM WAV (0x0011, mono and stereo) decoded to 16-bit as a sound loads (`wav::ima_decode_block`), so `play_file`, `snd.play` and the engine's preloaded clips take it | 10, done |
| `components/engine` | `inject`, `fire_start`, `halt_page`, `stop_all`, `set_var`, `snapshot` (each thread's block path), `Sink::start` and `Sink::var`, `trace.h` | 7, 8, done |

The engine needs no heap growth while running: the threads are a fixed table of 8, and a page's blocks are a tree loaded once.

## Decisions

| # | Decision | Status |
|---|---|---|
| B1 | Drop format 1 (modes and rules). No backward compatibility for now; rewrite the examples in format 2 | **Decided (owner, 2026-12-15)** |
| B2 | Buttons have no built-in meaning: two buttons with names you choose, with press, release, click, double and held for N ms. "Mode" is a variable | **Decided (owner, 2026-12-15)** |
| B3 | Start blocks (buttons, motions, no input, boot, battery, USB, conditions such as ammo empty), each with an optional condition, naming a page | **Decided (owner, 2026-12-15)** |
| B4 | Named pages of blocks; a Main page with the start blocks and the Idle page; the blocks listed [above](#pages-and-blocks) | **Decided (owner, 2026-12-15)** |
| B5 | Pages are `state` or `background`, with priority 1 to 5; interrupting as [above](#interruption); `stopped` blocks run before the new page | **Decided (owner, 2026-12-15)** |
| B6 | The engine is an interpreter with a thread per running page, at most about 8, and the same C++ runs in the simulator | **Decided (owner, 2026-12-15)** |
| B7 | Blockly, vendored into `web/vendor/` so the pages work offline. Its save JSON stays in the browser; the board gets format 2 | **Decided (owner, 2026-12-15)** |
| B8 | A sound the profile names with no file may be sent as the simulator's placeholder, rendered to WAV, so the examples make sound on the board. The page asks first, and never replaces a file the board has | **Decided (owner, 2026-12-15)** |
| B9 | Live sends `profile.json` only. Sounds go with Send | **Decided (owner, 2026-12-15)** |
| B10 | Pause and step are left for later ([question 18](#decisions)) | **Decided (owner, 2026-12-15)** |

**Open questions** (the proposal's answer first):

1. **The second button's id is `side`,** because `mode` would read like the old built-in mode. The hardware still calls the connector MODE.
2. **Equal priority with `restart`** replaces the running state whichever page it is, not only the same page. "Restart" then reads as "may
   replace a page of equal priority".
3. **The `stopped` blocks run all at once:** waits in them are skipped. Otherwise a stopped page could hold up the page that interrupted it.
4. **A loop already playing the same file on the same channel keeps going** when a page plays it again. Without this, the hum would restart
   every time the blaster goes back to its Ready page.
5. **Motions are named and set on the Main page,** and start blocks and "wait for" pick them by name. The other way, settings inside each start
   block, cannot say which tilt a "wait for the tilt to end" means.
6. **Per-sound gain** is applied when the sound is converted on the phone (and "Level" re-sends a sound with a new gain). The alternative is a
   gain table in the profile, applied by the engine.
7. **The block canvas positions** are not kept in the board's file. A file opened elsewhere gets the editor's own layout.

Made while building stage 3 (2026-12-15), to confirm:

8. **Start blocks run in their order on the Main canvas,** top to bottom, then left to right. Moving a block changes the order.
9. **`timing.hold_ms`** is the time for an "is held" start block that gives none (800 ms). `repeat_ms` is still read but nothing uses it.
10. **A light's `ms` is the effect's own length** (a flash, a sweep), as in format 1; `for_ms` is how long the effect stays before it ends.
11. **`wait_until` is checked after every step and every 10 ms,** so a condition on a reading (`page_ms`, `trigger.held_ms`, `pitch`) is seen
    within 10 ms.
12. **`wait_for` takes the events a start block takes, except** `held`, `idle`, `boot`, `shutdown` and `becomes`: for a button held, wait
    until `trigger.held_ms` is past the time.
13. **Blocks nest at most 10 deep;** the loader refuses deeper.
14. **"▶" in the simulator starts a page whatever its priority,** so any page can be tried. Start blocks and blocks keep the rules above.
15. **Opening another profile in the simulator stops every sound,** since nothing in the new profile may stop them. Editing the same
    profile does not.
16. **A format 1 file is refused** with a message, by the engine and both pages, rather than converted.
17. **"Try an effect on this group" runs in the picture on the phone,** not on the board: the board's own test effects (`led.rainbow`,
    `led.chase`) cover the whole strip, and its engine was not running yet. It runs there now (stage 6); the same button could start the
    effect on the board (not done).

Made while building stages 5 to 8 (2026-12-15), to confirm:

18. **Pause and step (deferred).** The engine could stop its clock (`advance` not called, sounds paused) and run one block at a time;
    the trace already says where each thread is. Open: whether sounds and LED effects pause too, and what a start block does while
    paused.
19. **Fire, Stop all and the variable chips go to the board** while one is connected, unless "Watch: simulator" is chosen. Run on board
    is always the board, ▶ always the simulator.
20. **Fire runs that one start block** (`engine.fire`), not its event: another start block on the same event does not run. "As if it
    happened" for a whole event is `engine.event` (console `eng.event`, `nerf_link.py engine event`).
21. **The simulator's TRIGGER and SIDE press the board's too** while connected (a box under them, on by default): `engine.button`
    goes through the board's own button timing, so click, double and held come out as on the blaster, give or take the Bluetooth
    delay (about 30 ms).
22. **Live does not make the profile active.** If the board runs another profile, the page says so once; Send (or the phone's Setup)
    makes it active.
23. **Live sends 1 s after the last edit,** and only if `profile.json` changed (`file.stat`). The board reloads 400 ms after it.
24. **The trace sends at most 10 events a second,** 2 while a file request came in the last 300 ms, a snapshot only when something but
    the time left changed, and at most 24 records an event; the board keeps the last 64 and counts the rest as dropped.
25. **Sounds are preloaded while they fit:** at least 4 MB, or all free PSRAM but 1 MB. The rest load from the drive when played,
    in a loader task, so the engine never waits.
26. **A test command's LEDs win for 10 s** over the engine's frames (`led.fill` and the like), so LED tests still work while a profile
    runs.
27. **A reload logs its problems only when they change;** otherwise one line says they are the same. A Live session would otherwise fill
    `system/log.txt`.

Made while building stages 9 to 11 (2026-12-16), to confirm:

28. **Sounds go to the board as IMA ADPCM by default,** in both pages (Send, the phone's Sounds tab, placeholders, packs), with
    "Send sounds as: 16-bit PCM" as a setting kept in the browser. ADPCM is lossy (about 4 bits a sample: some hiss on quiet tails);
    the owner should listen before this stays the default. A file already ADPCM at 22050 Hz mono is sent as it is, also when PCM is
    chosen: making it 16-bit again would only make it bigger.
29. **ADPCM blocks are 512 bytes** (1017 frames, 46 ms), with a `fact` chunk giving the real length; the last block is filled out by
    holding the last sample. The board's decoder also takes other block sizes, short last blocks and stereo (ffmpeg's 256 and 512).
30. **The board decodes ADPCM as it loads, into the 16-bit buffer in PSRAM,** so playing costs nothing more and the mixer is unchanged.
    The 2 MB clip limit is on the decoded sound (about 47 s), whatever the file's format.
31. **A new sound's card trims the silence below -45 dB at both ends (10 ms kept), and leaves the level as it is** (gain 0 dB). Peak
    (default -1 dB) and loudness (RMS, default -16 dB, held back so the peak stays under -0.1 dB) are a choice per sound. The last
    threshold and level used are kept as the next sound's. A 3 ms fade goes where a sound was cut.
32. **The desktop page's ✂ works on the file as it was loaded in this visit,** and Apply keeps the result in place of it (in IndexedDB
    too). After a reload of the page the original is gone; load it again to start over.
33. **The library is a separate repository,** `blaster-fx-sounds`, read from
    `https://raw.githubusercontent.com/xtopher88/blaster-fx-sounds/main/index.json` (no GitHub Pages needed), or a folder on the PC.
    Sounds are stored once; a pack names library sounds for the file names its profile plays. Sounds must be 22050 Hz mono, PCM or
    ADPCM, at most 20 s and 1 MB; licences CC0-1.0, CC-BY-4.0 or CC-BY-3.0 (CC-BY with author and source URL). The seed is the
    placeholder synthesiser's sounds, CC0, marked generated; nothing downloaded.
34. **"Add" from the Library** on the desktop puts the sound in the page under its own name or as one the profile plays (then Send
    sends it); on the phone it goes into the Sounds tab's list, to trim and send. **"Install"** opens the pack on the desktop, and on
    the phone sends it to `profiles/<pack name>/` on the board (not made active).
