# Modes, profiles and the simulator

> [!NOTE]
> **2026-12-15: the modes and rules here (profile format 1) are superseded by [blocks.md](blocks.md)** (format 2: pages of blocks, start
> blocks, state and background pages). The parts that carry over unchanged are the simulator, the light effects and layers, the motions,
> `config.json` and the mounting. The rest is kept as the record of format 1.

Started 2026-12-07. **This is a proposal with a working prototype, [`web/index.html`](../web/index.html).** Only what
[Decisions](#decisions-for-the-owner) marks as decided is settled. It makes [firmware-plan.md](firmware-plan.md) section 5 (behaviour) concrete.

**2026-12-08:** the rules engine is now the firmware's own C++ ([`firmware/components/engine`](../firmware/components/engine/README.md)), and the
page runs it compiled to WebAssembly (`web/engine.js`). Profiles name LED groups from the board's `config.json`, and the board's mounting in the
prop is calibrated.

## In short

- **A mode** says what the blaster does. It is a list of rules: *when* an event happens, *if* a condition holds, *do* these actions. Events come
  from the trigger, the mode button, motions, power and time, and the ammo count. Actions play sounds, run light effects, change the ammo count
  and change mode.
- **A profile** is what you build and share: one or more modes, the motions they use, shared sequences of actions, and the sound files. It is one
  folder, or one `.zip`, like a lightsaber "sound font". The mode button steps through a profile's modes, if a rule says so.
- **The simulator** runs a profile on a PC with no hardware: the keyboard is the trigger and mode button, the LEDs are drawn on screen, the sounds
  play through the PC, and motion comes from gesture buttons, a phone's sensors or a recording.
- **It is the same web page as the planned configuration page** ([firmware-plan.md](firmware-plan.md) section 10). Connecting it to the board
  over USB or Bluetooth is the next step, not a separate tool.

## Using the simulator

Open `web/index.html` in Chrome or Edge. It needs no server and no network, only `engine.js` and `format.js` in the same folder. Firefox works too, except
that it cannot do Bluetooth later.

1. **Pull the trigger to turn it on:** press Space, or hold the TRIGGER button with the mouse. M is the mode button. As on the board, the pull
   that turns it on is not a shot.
2. **Load an example:** *Rifle* (single, burst and auto modes; rack to reload; aim up to scan; spin for a rainbow) or *Charge pistol* (tap to fire,
   hold to charge; flick to reload; shake for sparkles).
3. **Edit on the left; the change applies at once.** A rule's card lights up when it runs, and the event list on the right says which rules ran for
   each event. The *Problems* line under the tabs checks the profile as you type.
4. **Motion:** the gesture buttons make a recoil, rack, flick, spin or shake, and *Strength* scales them, so you can see how much margin a threshold
   has. The pitch and roll sliders tilt the blaster. The graph shows the motion with each motion's threshold as a dashed line, and marks every
   motion it detects. The *Motions* tab's cards light up too.
5. **Sounds:** drop WAV files on the page. Until a sound has a file, a made-up placeholder plays, chosen from its name (fire, reload, hum, boot,
   and so on), so a profile can be tried before it has any sounds. The *Sounds* tab lists every sound the profile names, which have files, and
   anything the board would not play.
6. **Save:** *Save profile.json*, or *Export pack (.zip)* with the sounds. The page also keeps the profile in the browser between visits, but not the
   sounds.
7. **The board:** the *Board* tab holds the board's own settings, which are not part of a profile: the LED count, the named LED groups, and how
   the board sits in the prop. *Save config.json* writes the file for the board's drive; opening a `config.json` loads one.

The rules, the light effects, the button timing, the motion filter and detectors, and the LED current limit (0.4 A, or 0.15 A on USB) are the
firmware's own code, so they behave as on the board. The page supplies what is hardware: the sound mixer (4 sounds at once, the oldest
replaced), the LEDs on screen, and the motion.

## The profile format

*Format 1, superseded: see [blocks.md](blocks.md#the-format) for format 2.*

JSON, with comments allowed. The examples in the page are complete profiles, from [`firmware/examples`](../firmware/examples). Use *JSON* to see
one. [`schema/profile.schema.json`](../schema/profile.schema.json) lets an editor such as VS Code complete and check a profile; the engine's own
checks, shown under *Problems*, are the reference.

```jsonc
{
  "format": "blaster-fx-profile/1",
  "name": "Rifle",
  "ammo":    { "capacity": 30, "low": 6 },            // capacity 0: no ammo counting
  "timing":  { "hold_ms": 800, "double_ms": 300, "repeat_ms": 250 },
  "motions": { "rack": { "type": "rack", "axis": "x", "g": 1.2, "within_ms": 500 } },
  "sequences": { "reload": [ { "sound": "reload.wav" }, { "wait": 350 }, { "ammo": "refill" } ] },
  "rules": [                                           // in every mode
    { "when": "mode.click",  "do": [ { "mode": "next" } ] },
    { "when": "motion.rack", "do": [ { "run": "reload" } ] }
  ],
  "modes": [
    { "name": "Auto", "idle_after_s": 30, "rules": [
      { "when": "trigger.press", "if": "ammo > 0", "repeat": { "every_ms": 100, "while_held": true },
        "do": [ { "sound": ["fire1.wav", "fire2.wav"] },
                { "light": "muzzle", "color": "#ff6000", "leds": "muzzle", "ms": 150 },
                { "ammo": -1 } ] } ] }
  ]
}
```

### Rules

- **Every matching rule runs:** the profile's own rules, then the active mode's. Conditions decide between them, for example `ammo > 0` and
  `ammo == 0`.
- **`if`** compares `ammo`, `capacity`, `held_ms`, `repeat`, `pitch`, `roll` or `battery` with a number, joined by `and` or `or`. For example
  `held_ms >= 800 and ammo >= 3`.
- **`repeat`** runs the actions `times` times, `every_ms` apart. With `while_held`, it goes on until the button is released. The condition is checked
  before each repeat, so auto fire stops when the ammo runs out. Bursts and auto fire need nothing else.

### Events

| Source | Events |
|---|---|
| Trigger, mode button | `press`, `release`, `click`, `double`, `hold`, `repeat`, as `trigger.press`, `mode.hold` and so on |
| Motion | `motion.<name>`, for each motion the profile defines. A tilt also gives `motion.<name>.end` when it leaves |
| Power and time | `boot`, `shutdown`, `mode.enter`, `idle`, `wake`, `battery.low`, `usb.in`, `usb.out` |
| Ammo | `ammo.empty`, `ammo.low`, `ammo.full` |

`idle` comes after the mode's `idle_after_s` with no button and no motion. `wake` comes before the event that ends it.

### Actions

| Action | Example | Notes |
|---|---|---|
| `sound` | `{ "sound": ["a.wav", "b.wav"], "gain": 0.5, "loop": true, "channel": "hum" }` | A list picks one at random. A new sound on a `channel` replaces the old one |
| `stop` | `{ "stop": "hum" }` | A channel, a file, or `all` |
| `light` | `{ "light": "pulse", "color": "#0040ff", "leds": "muzzle", "period_ms": 2000 }` | Effects below. `leds` is `all`, numbers such as `0-2,7`, or group names |
| `ammo` | `{ "ammo": -1 }`, `{ "ammo": "refill" }` | |
| `mode` | `{ "mode": "next" }`, `"prev"` or a mode's name | |
| `wait` | `{ "wait": 350 }` | Delays the rest of the list |
| `run` | `{ "run": "reload" }` | Starts a sequence. It runs alongside, so a `wait` in it does not delay the caller |
| `power` | `{ "power": "off" }` | The usual turn-off order |

### Lights

There are two layers:

- **Base** effects stay until another base effect replaces them on the same LEDs.
- **Top** effects play over the base for `ms`, then end. Where layers overlap, the brighter value wins on each colour channel.

Each effect has a default layer, and `"layer"` changes it.

| Base | Top |
|---|---|
| `solid`, `pulse`, `chase`, `sparkle`, `flicker`, `rainbow`, `ramp` (brightens, then holds), `bar` (shows ammo or battery), `off` | `flash`, `fade`, `muzzle` (white-hot, then fades through the colour), `sweep` |

### Motions

Axes are the blaster's: **x down the barrel, y to the left, z up.** Pitch is positive nose up, and roll is positive rolling right.

| Type | Detects | Settings |
|---|---|---|
| `spike` | A sharp push along one axis: recoil (`-x`), a bump | `axis`, `g`, `cooldown_ms` |
| `rack` | A pull back, then a push forward, within a time | `axis`, `g`, `within_ms` |
| `turn` | Turning faster than a rate for a time: a flick, a spin | `axis` (signed for one direction only), `dps`, `min_ms` |
| `tilt` | Held above or below an angle | `angle` (pitch or roll), `op`, `deg`, `hold_ms` |
| `shake` | Several sharp moves in any direction in a short time | `g`, `count`, `within_ms` |

The detectors work on the acceleration with gravity removed, which the orientation filter provides. Each has hysteresis and a cooldown, so one
movement gives one event. The gestures in the simulator are guesses. **Real thresholds need recordings of a real blaster:**

- *Record* saves the motion stream as CSV, in the same columns as the firmware's `imu.stream`.
- *Load recording* replays a CSV through the detectors.
- A phone's sensors can stand in for the board now: open the page on the phone, and choose *This phone's sensors*.

## The web page over Bluetooth and USB

**Yes, the profile builder is the web page.** The plan already has one page that connects over Web Serial (the USB cable) or Web Bluetooth and edits the
board's files with the config protocol ([firmware-plan.md](firmware-plan.md) section 10). This page adds a *Connect* button to that plan:

1. **Read and write profiles.** Read `profiles/` from the board and edit a profile here, trying it in the simulator first. Then send it with
   `file.write` and `file.commit`, and `reload`.
2. **Live view.** The board streams its events and motion. The graph and the event list show the real blaster, so motion thresholds are tuned
   against real recoil and racking, not guesses.
3. **Try on the blaster.** The simulator's buttons send `sound.play` and `led.test` to the board.

**What limits it:**

- **Bluetooth from a browser is slow for sounds.** A 300 KB sound could take 10 to 60 s to send. Settings and profiles are small, so they are
  fine. Large sound sets go over the USB drive, or USB serial.
- **iPhone Safari has no Web Bluetooth.** The Bluefy browser works. Firefox has neither Web Bluetooth nor Web Serial.
- **Bluetooth and the phone's sensors need the page served over https.** GitHub Pages from this repository would do. Opening the file locally is
  fine for everything else.

## Sharing profiles

| Way | What travels | Use |
|---|---|---|
| **Pack (.zip)** | `<name>/profile.json` and its sounds | The whole thing. Copy the folder into `profiles/` on the board's drive, or open the `.zip` in the page |
| **Link** | The profile only, compressed into the link (the Rifle is about 1.3 KB) | Quick sharing of lights, rules and motions. Missing sounds play placeholders until you add your own |
| **Gallery** (later) | A folder of packs and an `index.json`, in this repository or a separate one | Browse and import from the page. Add a pack by pull request |

**Sounds are the hard part of sharing.** The repository and the page are public. A gallery should hold only sounds that may be shared, such as
your own recordings or CC0 sound libraries, never effects taken from films or games. A profile can still name sounds that are not in its pack,
and each user supplies their own.

**LED layouts differ between builds.** The LED type, count, colour order and named groups belong to the board's `config.json`, not the profile.
A profile that uses group names such as `muzzle` and `bar` fits any build that defines them. Numbers such as `"3-9"` still work, but only fit a
build with the same layout. A group the board does not define lights every LED, with a warning under *Problems*.

## What it means for the firmware

- **The rules replace most of the "built-in behaviours"** (F3 in the plan). Fire modes become modes, the ammo counter is part of the format, and
  bursts and auto fire are `repeat`. Lua scripts (F4) are still there for what rules cannot express, later.
- **The engine is plain C++ with no ESP-IDF** (`firmware/components/engine`), like `leds/effects.cpp` and `audio/wav.cpp`. It runs in three places:
  - on the board (not yet connected to the drivers);
  - in host tests (`tools/host_test.py`);
  - in this page, compiled to WebAssembly (`tools/web_engine.py`), so the simulator runs exactly the firmware's logic.
- **Mixer:** add sound channels (a sound replaces the one on its channel, and `stop` ends one) to the 4-voice mixer.
- **LEDs:** two layers, the effects listed above, and the current limit already in the driver.
- **Motion:** the detectors above, on the FIFO data, with recorded CSVs as test data. The idle timer also counts the BMI270's own no-motion detector.
- **Found while building this: the firmware's pitch sign.** `imu.cpp` gives *positive pitch nose down*: `atan2(-ax, ...)`, and the rate is `+gy`.
  The imu README's own check ("nose up 45 degrees: pitch reads about 45") expects the opposite. The engine uses nose up = positive, and
  `imu.cpp` is to use the engine's mounting and filter instead of its own, which fixes it.
- **Found while building this: the turn-on pull.** `inputs.cpp` sends a release for the trigger pull that turned the board on, which would fire
  the Charge pistol's release shot. The engine's `ButtonFsm` does not; `inputs.cpp` is to use it.

## The board's settings: config.json

One per build, at the top of the board's drive. [`schema/config.schema.json`](../schema/config.schema.json) describes it, and
[`firmware/examples/config.json`](../firmware/examples/config.json) is an example.

```jsonc
{
  "leds": { "type": "apa102", "count": 10, "order": "BGR", "max_ma": 400, "groups": { "muzzle": "0-2", "bar": "3-9" } },
  "imu": { "mount": { "forward": "+x", "up": "+z" }, "gyro_bias_dps": [0, 0, 0] },
  "profile": "rifle"
}
```

**The mounting.** Profiles use the prop's axes, but the board can sit at any angle. `imu.mount` turns the sensor's readings into the prop's axes:

- **Calibrate** on the *Board* tab: hold the prop level and still, then tip its nose up (30 degrees is plenty) and hold it still. That writes the
  mounting as three rows of numbers, and the gyro's resting offset. Gravity alone cannot tell a nose-up tilt from a roll, so check the result:
  tip the nose up and the pitch should rise.
- **Or name the axes** when the board sits square: which sensor axis points down the barrel and which points up.

The simulator can fit its made-up board at an angle too (*The simulated board* on the *Board* tab), to try calibrating. A phone has its own
mounting, kept apart from the board's. Only the angle is corrected, not where the board sits along the prop: that only matters during fast
turns, and recordings will show whether it is worth adding.

## Building the page

`web/index.html` is edited by hand. The format tables the editor is built from (effects, actions, motion types) are in
`web/format.js`, shared with the phone page, `web/phone.html`. Two parts of the page are generated:

```powershell
py -3 tools/web_engine.py --test   # compile the engine to web/engine.js (needs emsdk), then run its Node test
py -3 tools/web_embed.py           # copy firmware/examples into the page; --check fails if they differ
```

## Decisions for the owner

M1 and M2 (modes and rules) are replaced by [blocks.md](blocks.md#decisions) B1 to B7. M3 to M7 still stand.

| # | Decision | Recommendation |
|---|---|---|
| M1 | Names | **Mode** for a set of rules, and **profile** for the shareable bundle of modes and sounds. The MODE button steps through modes. "Fire mode" is not a separate idea any more |
| M2 | Rules instead of the plan's built-in behaviours (F3) | Yes, with ammo and repeat in the format, and Lua later for the rest |
| M3 | LED layouts | **Decided (owner, 2026-12-08):** named LED groups in the board's `config.json` (for example `"muzzle": "0-2"`, `"bar": "3-9"`), which profiles use instead of numbers. Numbers still work |
| M4 | Pitch sign and mounting | **Replaced (owner, 2026-12-08):** the board will not sit square in the prop, so its mounting is calibrated (hold level, then tip the nose up) and every sample is turned into the prop's axes. Nose up = positive. `imu.cpp` is to use the engine's code |
| M5 | One engine or two | **Decided (owner, 2026-12-08): one,** the C++ engine, compiled to WebAssembly for the page. Done: the JavaScript engine is gone |
| M6 | Hosting the page | GitHub Pages from this repository. Bluetooth and the phone's sensors need https |
| M7 | Sounds in shared packs | A gallery takes only sounds that may be shared. Profiles may name sounds that users supply themselves |

## Limits of the prototype

- **Sounds are kept only until the page is reloaded.** The profile itself is kept in the browser.
- **Timing comes from browser timers.** It is good to a few milliseconds, but it says nothing about the board's sound latency.
- **The simulated gestures are shapes made up to look plausible.** Only recordings can set real thresholds.
- **The phone's sensors assume one way of holding it** (flat, screen up, its top pointing down the barrel) until it is calibrated on the *Board*
  tab. Some iPhones need *Invert phone axes*.
- **It does not connect to the board yet.**
