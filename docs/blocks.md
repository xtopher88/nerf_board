# Blocks: the phone workflow and behaviour model v2

Started 2026-12-15. **This replaces the modes and rules of [modes.md](modes.md)** (profile format 1) with pages of blocks (profile format
2). The decisions the owner made are marked as decided in [Decisions](#decisions). The rest is a proposal.

## Status

| Stage | What | Status |
|---|---|---|
| 0 | This document | **Done 2026-12-15** |
| 1 | Sensors tab on the phone, and the `sense` event from the board | **Done 2026-12-15.** Host tests, `link_test.js`, `phone_test.html` (demo board) pass. On the board, `nerf_link.py test` passes 26 of 26, including `sense.stream`'s reply; its events on a real button press are not checked yet (needs a person) |
| 2 | Sounds tab on the phone: list, play, rename, delete, convert and upload | **Done 2026-12-15.** `file.rename` in the firmware; uploads with two chunks in flight. Host tests, `link_test.js` and `phone_test.html` pass. On the board, `nerf_link.py test` passes 30 of 30 (rename, and two chunks in flight: 25 to 27 KB/s one at a time against 30 to 36 KB/s, nothing dropped). The Sounds tab itself has run only against the demo board, not a real board from Edge |
| 3 | Format 2, the engine as an interpreter, the block editor in both pages | **Done 2026-12-15, except running the engine on the board.** The engine reads format 2 only and runs pages as threads; 64 host tests pass; `web/engine.js` rebuilt with emsdk, its smoke test passes. Blockly 13.5.1 is in `web/vendor/blockly`. The block editor is the Blocks tab of `index.html` and the Profile tab of `phone.html`; every example comes back the same from blocks (`blocks_test.js`, 20 checks; `blocks_test.html`, 17). `index_sim_test.html` (28) runs the examples in the simulator, renames, "wait until done"; `phone_test.html` (53) edits blocks against the demo board. Audio has sound ids and loops: `snd.ids` passes on the rev B board, and `nerf_link.py test` 30 of 30 after the update. Not done: the engine on the board's drivers ([Firmware changes](#firmware-changes)); the Profile tab not yet tried on a real phone |
| 4 | Tap LEDs to put them in a group | **Done 2026-12-15.** Setup on the phone has a picture of the strip: pick a group, tap LEDs to add or take them out (the group is written as ranges, `0-2,5`); dots show the other groups an LED is in. "Show the group on the board as I tap" lights each tap on the board (`led.set`). "Try it" runs an effect on the group in the picture, with a second copy of engine.js. `phone_test.html` (61 checks, demo board) covers it. Not tried on the real board or a real phone. The board itself cannot run an effect on a group until the engine runs there |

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
| **Sounds** | The overall volume (in `config.json`). The sounds on the board: play on the board, rename, delete, space used. Add sounds from the phone: they are converted on the phone to what the board plays (mono, 22050 Hz, 16-bit WAV), with a gain, before they are sent | `config.json`, `sounds/`, `profiles/<name>/*.wav` |
| **Profile** | The blocks: the Main page and the named pages, one canvas at a time. Settings: name, button names, timing | `profiles/<name>/profile.json` |

**Why one canvas per page:** a phone screen fits about a dozen blocks. Small pages keep each canvas short enough to drag blocks with a finger,
and a page's name says what it is for.

**Sounds are big for Bluetooth.** Uploads run at about 16 KB/s. One second of sound at 22050 Hz mono is 43 KB, so about 3 s to send. The Sounds
tab shows the estimate before sending, and converting on the phone keeps files as small as the board's own format allows (a 44.1 kHz
stereo file is 4 times larger).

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

## Firmware changes

| Where | Change | Stage |
|---|---|---|
| `components/link` | `sense.stream {on}` and the `sense` event: both buttons, battery mV and percent, USB and charging, sent when one changes | 1 |
| `components/link` | `file.rename {path, to}`, so renaming a sound does not send it again | 2 |
| `components/audio` | Each sound gets an id. `take_finished()` lists the ids that ended (played out, stopped, or replaced), for "wait until done". `loop`, and `stop_id()` for one sound. `snd.ids` checks it | 3, done |
| `components/engine` | Format 2: the loader, and the interpreter in place of the rules. Lights, motion, button timing and `config.json` stay | 3, done |
| `components/engine` | The `Sink` returns a sound id from `play()`, and the board tells the engine `sound_done(id)` | 3, done |
| `main`, `inputs`, `imu` | Running the engine on the board: the five steps in [the engine's README](../firmware/components/engine/README.md#using-it-on-the-board-to-do) | not started |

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
    `led.chase`) cover the whole strip, and its engine is not running yet. Once it is, the same button could start the effect on the board.
