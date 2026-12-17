# link: the config protocol over Bluetooth LE

The web page and `tools/nerf_link.py` talk to the board through this module (firmware-plan.md section 10). Bluetooth
is used only for this. Wi-Fi is off by default (`components/net`).

**Tested on the rev B board on 2026-12-11**, from a Windows 11 PC (MediaTek adapter) with `tools/nerf_link.py test`:
19 of 19 checks pass. See [Measured](#measured). **2026-12-15:** 26 of 26 with `sense.stream` (on a third board,
NERF-2426, on USB with no battery). Its events on a button press were not checked on hardware: nobody pressed them.

## Wire format

```text
frame:  COBS( [type:1][seq:1][MessagePack body][crc16:2, big-endian] ) 0x00
        type 1 request, 2 reply, 3 event; CRC-16/CCITT-FALSE over type, seq and body
```

- The body is one MessagePack map. Whole numbers are written as integers, file data as `bin`.
- A reply has its request's `seq`. The client sends one request and waits for its reply before the next. The one
  exception: an upload may send the next `file.write` before the last reply is back (two in flight, no more). The
  board handles requests in order from its 20 KB receive buffer, which holds two 4 KB chunks with room to spare.
- Frames are at most 8 KB before COBS (`kMaxFrame`). File data goes in 4 KB chunks (`kChunk`), one flash sector of
  the drive.
- Three implementations: `codec.cpp` (C++), `web/link.js` (the page) and `tools/nerf_link.py` (Python). They are
  checked against the same vectors, `firmware/test/host/link_vectors.json`, written by `nerf_link.py --vectors`.

## Requests

| op | Arguments | Reply (besides `ok`) |
|---|---|---|
| `hello` | | `fw`, `built`, `proto` (1), `max_frame`, `chunk`, `mtu`, `transport`, `name`, `hw` |
| `status` | | `status`: every module's status, as `status` on the console |
| `exec` | `line` | `result` (PASS, FAIL, SKIP, INFO), `text` (up to 3200 characters), `truncated` |
| `file.list` | `path` | `entries`: `[{name, size, dir}]`, at most 100 |
| `file.read` | `path`, `at`, `len` | `data`, `size`, `eof` |
| `file.write` | `path`, `at`, `data` | `size`, `board_ms`. Appends to `<path>.part`. `at` 0 starts the file and makes its folders |
| `file.commit` | `path`, `size`, `crc32` | `size`. Checks `<path>.part`, then renames it to `<path>` |
| `file.delete` | `path` | Removes a file or an empty folder |
| `file.rename` | `path`, `to` | Renames a file or folder, also into another folder (made if needed). Refuses if `to` exists |
| `file.stat` | `path` | `size`, `crc32` of the whole file (read through once), or `dir` true and `size` 0 for a folder. `stat <path>: no such file` if there is none. Since 2026-12-15 |
| `reboot` | | Restarts after the reply |
| `power.off` | | `profile`, `usb`, `after_ms`. Turns the board off after the reply, in order (`power::shutdown`, reason `remote`): with a profile running, its `shutdown` start blocks first (1.5 s), otherwise 300 ms later. On USB the board cannot cut its power: it stays in standby (`usb` true) until USB goes or the trigger is pressed. The pages' **Turn off** button. Since 2026-12-16 |
| `imu.stream` | `hz`: 1 to 200 starts, 0 stops | `hz`, `every_ms`. Then `imu` events until `hz` 0 or the client goes (below) |
| `sense.stream` | `on`: true starts, false stops | `on`, and the state now as in the `sense` event. Then `sense` events on each change (below) |
| `engine.state` | | `on`, `profile`, `state` (the state page), `snap`: a trace snapshot (below). Since 2026-12-15, as the rest of `engine.*` |
| `engine.run` | `page` | Starts the page whatever its priority (as ▶ in the simulator). Fails for a page the profile has not, or while off. Replies as `engine.state` |
| `engine.stop` | `page` or `"all"` | Stops a page as an interruption does (its stopped blocks run), or every page and sound |
| `engine.event` | `name` | An event as if it happened: `trigger.press`, `side.click`, `trigger.held 1200` (ms after the name), `motion.rack`, `idle`, `usb.in` ... Not `shutdown` or `becomes` |
| `engine.fire` | `start` | One start block alone, by its place in `main.starts` (from 0): its condition and the priority rules apply. Fails with the reason |
| `engine.button` | `button` (`trigger`, `side`), `down` | A press or release, as the real button, through the board's own button timing (click, double, held) |
| `engine.set` | `var`, `value` | Sets a variable, within its limits |
| `engine.reload` | | Reads `config.json`, the profile and its sounds again. `summary`, `issues`, and the state |
| `trace.stream` | `on` | `on`, `t`, `profile`, `snap`. Then `trace` events (below) until off or the client goes |

**The motion stream.** Every 40 ms the board sends an event with the samples since the last one, in the sensor's own
axes: `{"ev": "imu", "t": [us, ...], "a": [x, y, z, ...] in mg, "g": [x, y, z, ...] in 0.1 deg/s, "lost": n}`. At
200 Hz that is 8 samples, about 4 KB/s. The IMU keeps its last 64 samples (320 ms), so a slow request, such as a
file write, delays the stream without losing samples; past that, `lost` counts the samples skipped. The web page
plays them into its engine as the motion source "The board's sensor", for the live angle, the calibration and the
motion detectors.

**The sensors stream.** `sense.stream` sends `{"ev": "sense", "t": ms, "trigger": bool, "side": bool, "mv": n, "pct": n,
"usb": bool, "charge": "no_usb"}` whenever a button, USB power or the charger changes, and when the battery moves by
10 mV (at most once a second). `side` is the button on the MODE connector. `pct` is the rough figure of the Battery
Service (3.3 V is 0 %, 4.15 V is 100 %). `charge` is `no_usb`, `charging`, `charged` or `fault`. The link task looks
every 10 ms while it streams; a press is at least two 10 ms debounce times long, so none is missed. The rules are in
`sense.cpp` (portable, host-tested). The phone page's Sensors tab uses it.

**The trace.** `trace.stream` sends `{"ev": "trace", "t": ms, "rec": [records], "drop": n, "snap": {...}}` at most 10 times a
second (2 while a file request came in the last 300 ms), and only when there is something new. Records, each with its board
`t` in ms and `k`: `event` (`name`), `start` (`i` in `main.starts`, `page`, `ok`: false when the priority rules refused it),
`page` (`page`, `what`: `start`, `end`, `stop`, `refused`, `no room`), `sound` (`file`, `id`, 0 if not played), `done` (`id`),
`var` (`name`, `v`). At most 24 records an event; the board keeps 64, and `drop` counts those lost since the stream started.
`snap` is there when something but the time left changed: `threads` (`n` slot, `page`, `path`, `wait`: `ready`, `time`,
`event`, `until`, `sound` or `together`, and `left` ms, `sound` id, `event` name, `parent` slot when they apply), `state`,
`vars` and `leds` (hex RGB of the last frame). The path is the block's place in the compiled profile, as the engine
README says; the block editor maps it to its blocks. The simulator's engine gives the same JSON (`bfx_trace`). With the
trace on, the IMU stream still runs at 200 Hz with nothing lost (measured: 806 samples in 4 s, 37 trace events), and
uploads keep their speed.

Events have no `ok` (since 2026-12-15; before that every event also carried `"ok": true`).

A failed request replies `{"ok": false, "error": "..."}`. Paths are relative to the top of the drive. A leading `/`
is allowed. `..`, `.`, `\` and `:` are not.

**Uploads are atomic.** Chunks go to `<path>.part`, and `file.commit` sends the size and CRC-32 of the whole file.
If they do not match, the old file is kept. A half-sent profile never replaces a good one.

**The drive.** While file requests come, the link holds the drive and the PC sees no medium. The link gives the
drive back 3 s after the last file request, or when the client disconnects.

**Changed files.** After a successful `file.commit`, `file.delete` or `file.rename` (both names), the link calls the listener set with
`nerf_link::set_file_listener()`, with the path from the drive's top. `main.cpp` sets it so the board applies a
saved `config.json` (the sound volume) at once, and the engine reloads the active profile 400 ms after the last of its
files. The reply waits for the listener.

**Other components' requests and events.** `nerf_link::add_command(op, handler)` adds a request (the engine's
`engine.*` and `trace.stream` come from `main/player.cpp`); handlers run in the link task. `set_pump(fn)` is called every
loop (every 10 ms while it says it has more to send) to send events with `send_event`; `files_busy()` says a file
transfer is going on.

## Bluetooth

| | |
|---|---|
| Name | `NERF-XXXX`, from the last two bytes of the Bluetooth MAC (this board: NERF-6EFE) |
| Service | `b1a57e40-0001-4f58-9a2b-6e6572660001`, in the scan response |
| rx characteristic | `b1a57e40-0002-...`: write, write without response. Request bytes, cut anywhere |
| tx characteristic | `b1a57e40-0003-...`: notify. Replies and events, in pieces of up to MTU - 3 bytes |
| Battery Service | 0x180F, level 0x2A19 (read): a rough percentage from the cell voltage |

On connect, the board asks for a 517-byte MTU, 251-byte link-layer packets, the 2M PHY and a 7.5 to 15 ms
connection interval. The PC may refuse or adjust any of them. **The 2M PHY made the biggest difference:** a 3 KB
reply took 930 ms without it and 90 ms with it. The MTU exchange needs NimBLE's GATT client, which needs the central
role (`config/ble.defaults`).

**There is no pairing yet.** Anyone in range can connect while the board advertises, and `exec` runs any test
command, including `fs.format`. firmware-plan.md D8 (a pairing window opened on the blaster) comes next.

## Testing

```powershell
py -3 -m pip install bleak            # once
py -3 tools/nerf_link.py scan
py -3 tools/nerf_link.py hello
py -3 tools/nerf_link.py exec "led.fill 0 0 40"
py -3 tools/nerf_link.py imu 5 200    # the motion stream as CSV (5 s at 200 Hz), as the console's imu.stream
py -3 tools/nerf_link.py sense 30     # the buttons, battery, USB and charger on each change, for 30 s
py -3 tools/nerf_link.py engine state # the profile running: threads, variables, LEDs; also run, stop, event, fire, set, reload
py -3 tools/nerf_link.py trace 10     # what the profile does, as it runs, for 10 s
py -3 tools/nerf_link.py test         # the whole suite; report in build/link_test_report.md
py -3 tools/host_test.py link         # codec and request handling on the PC, no board
py -3 tools/nerf_link.py --selftest   # the Python codec against the shared vectors
node web/test/link_test.js            # the page's codec and client: shared vectors, then a fake board
```

On the board, `link.status` (console) and the `link` status key show the name, the connection, MTU, interval, PHY
and counters: requests, errors, bad frames, bytes, dropped bytes and notification retries.

## The web page

`web/index.html` connects with **Connect board** in its header. The simulator works the same with or without a board.

- `web/link.js`: the codec and a request client, with no transport. Node loads it for the tests.
- `web/ble.js`: Web Bluetooth. It writes 20-byte pieces until `hello` gives the MTU, then MTU - 3 (512 here).
- Connecting switches the page's motion source to **The board's sensor** (`imu.stream`), unless a phone or a
  recording is in use. The Board tab's live angle and **Calibrate** then follow the real board.
- `web/board.js`: the **Board** panel. It shows status every 5 s and has a file browser and a console for test commands.
  - **Send to board** writes every sound the profile names to `profiles/<name>/`, then `profile.json`. A loaded
    file goes as mono 22050 Hz 16-bit WAV, converted in the browser (`web/sound.js`, shared with the phone page). For
    a name with no file, it offers the simulator's placeholder sound, rendered to WAV, unless the board already has a
    file of that name (kept). A file the board already has with the same size and CRC-32 (`file.stat`) is skipped,
    so a second Send sends only what changed. With firmware that has no `file.stat`, everything goes.
  - The Sounds tab has a column for the board: on the board, placeholder, differs, the board's own, or not on it.
  - Loaded sounds are kept in the browser (IndexedDB) under the profile's folder name, and come back when that
    profile is opened again or the page is reloaded.
  - It can also set `"profile"` in `config.json`. The file's comments and layout are kept. If the change cannot be
    checked, it is refused.
  - **Open the board's profile** reads the active profile and its sounds into the page, and the LEDs and mounting
    from `config.json`.
- The block editor (Blocks tab) runs and watches the profile on the board while one is connected:
  - **▶ Run on board** on a page (`engine.run`). **Fire** (the bar, or right-click a start block) runs one start block
    (`engine.fire`); **■ Stop all** (`engine.stop`); a variable's chip in the watch panel sets it (`engine.set`). Fire, Stop
    all and the chips go to the board while one is connected, unless the simulator is being watched.
  - **Watch: simulator / board** outlines the block each running page is at, a colour per thread, with what it waits for
    ("waiting 350 ms", "waiting for sound"); start blocks flash green when they fire, red when refused. A panel shows the
    LEDs, the variables, the threads and the last events. From the board this is `trace.stream`; from the simulator,
    the same records from its engine.
  - **Live** sends `profile.json` about a second after each edit (only if it changed). The board reloads it if it is
    the active profile; if not, the page says so once. Sounds and `config.json` still go with **Send**.
  - **The buttons press the board's too** (under the simulator's buttons, while connected): TRIGGER and SIDE send
    `engine.button`, so the board's own button timing makes click, double and held.

**The phone page,** `web/phone.html` (https://xtopher88.github.io/nerf_board/phone.html), is for changing a board
from a phone: no simulator, and it works on the board's files directly.

- **Board:** status, restart and a test command. After a restart it reconnects to the same board by itself.
- **Sensors:** both buttons, battery voltage and percent, USB and charging (`sense.stream`), pitch and roll, and graphs
  of the last 5 s of acceleration and rotation (`imu.stream`), in the sensor's axes or the prop's. With firmware that
  has no `sense.stream`, it reads the status once a second instead.
- **Setup** (`config.json`): the active profile, the LEDs (count, colour order, current limits, groups) and the
  mounting. (The volume is on the Sounds tab.) **Red, Green, Blue** and each group's **Light** run `led.type`, `led.fill` and `led.set` with the
  settings as edited, before they are saved. **Calibrate** uses the board's own sensor (`imu.stream`), as on the
  computer page. When only `"profile"` changes, `config.json` keeps its comments; any other change writes it whole.
- **Sounds:** the overall volume (`config.json` `sound.volume`, and live with `snd.vol` while the slider moves), and the `.wav` files in `sounds/` or a profile's folder, with their
  length and format and the space used. **▶** plays one on the board; **Rename** (`file.rename`; older firmware
  copies), **Level** and **Delete**. Renaming a sound of the open profile renames its uses in the profile too, to
  save. **Add sounds** converts files on the phone to 22050 Hz mono 16-bit WAV (the browser decodes the file, an
  `OfflineAudioContext` resamples and mixes it to mono), with a gain or normalize, a preview on the phone, and the
  time to send. **Level** reads a sound back into the converter to send it again with a new gain.
- **Profile:** any profile under `profiles/` on the board: its modes, rules, motions, sequences and ammo, with the
  profile's sounds against the files in its folder. **▶** plays a sound on the board (`snd.play`). Sounds can be
  added from the Sounds tab. **Send placeholders** sends the simulator's made-up sound for each missing name. The
  block editor has **▶ Run on board**, **Fire**, **■ Stop all**, **Watch: board** and **Live** as on the computer page
  (no simulator: everything goes to the board). Live saves `profile.json` only; the save bar's Save does the rest.
- Nothing is written until **Save**, except sounds, which go when **Send** is pressed. The engine (`engine.js`) checks every change against the setup first.
  Unsaved changes stay on the page if the board disconnects, until it reconnects.
- `phone.html?demo` runs it against a pretend board (`web/demo.js`), with no Bluetooth. `web/test/phone_test.html`
  drives the page against that board in a browser (edit, save, read back, calibrate, the Sensors and Sounds tabs,
  restart). `py -3 tools/web_test.py` runs every `web/test/*_test.html` in headless Edge or Chrome.

Web Bluetooth needs https or localhost, and Chrome or Edge (Chrome on Android too). **The page is published at
https://xtopher88.github.io/nerf_board/** by `.github/workflows/pages.yml` whenever `web/` changes on `main`, after
`web/test/link_test.js` and the engine smoke test pass. To try local changes:

```powershell
py -3 -m http.server 8000 -d web      # then open http://localhost:8000 in Chrome or Edge
```

## Measured

From the rev B board to a Windows 11 PC with a MediaTek adapter, on 2026-12-11:

| | Python (bleak) | Edge (Web Bluetooth) |
|---|---|---|
| Connect, then `hello` | 1.2 s | 1.0 s, plus 2 s in the chooser |
| Round trip (`hello`) | 30 ms | 30 ms |
| Download (`file.read`, 4 KB chunks) | 35 KB/s | 35 KB/s |
| Upload (`file.write`, 4 KB chunks) | 11.5 KB/s | 16 KB/s |
| Negotiated | MTU 517, 2M PHY, 15 ms | the same |

- The board spends 25 to 30 ms on each 4 KB chunk it writes. The rest of the time is the radio.
- **Two chunks in flight** (2026-12-15, NERF-2426, Python): 96 KB went at 22.7 KB/s one at a time and 31.6 KB/s with
  two in flight; 400 KB twice over, 24.6 and 27.0 KB/s against 35.8 and 29.9 KB/s. The files read back the same and
  `rx_dropped` stayed 0. The phone page sends sounds this way (`put(..., {depth: 2})`); that has run against the
  demo board, not yet against a real board from Edge.
- The Python figures are from one run (`build/link_test_report.md`). The Edge figures are from a test that drove the
  page through DevTools, including the device chooser (`DeviceAccess`): 23 of 23 checks passed.
- **Chrome on this PC did not connect in that test.** `navigator.bluetooth.getAvailability()` never answered, even
  headless. Edge on the same PC worked. Try Chrome by hand before relying on it.

## Files

| File | |
|---|---|
| `include/link/codec.h`, `codec.cpp` | CRC-16, CRC-32, COBS, MessagePack, frames. Portable: also in the host tests |
| `include/link/server.h`, `server.cpp` | The command table and replies. Portable |
| `include/link/sense.h`, `sense.cpp` | The sensors stream: when to send, and the event's members. Portable |
| `include/link/link.h`, `link.cpp` | `nerf_link::init()`, the link task, `link.status` |
| `commands.cpp` | The board's requests |
| `ble.cpp` | NimBLE: GATT service, advertising, notifications |
| `../../config/ble.defaults` | NimBLE settings |
| `web/link.js`, `web/ble.js`, `web/board.js` | The page's side (see [The web page](#the-web-page)) |
| `web/phone.html`, `web/demo.js` | The phone page, and its pretend board |
