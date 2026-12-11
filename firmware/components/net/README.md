# net: Wi-Fi setup and the hardware test web page

**Off by default.** The firmware starts this module only when `CONFIG_NERF_NET_WIFI` is on: add the overlay
`config/wifi.defaults` to the build (the firmware README shows how). Without it Wi-Fi never starts and the `net.*`
commands do not exist.

This is a first, temporary version of the wireless side. It sets up Wi-Fi through a sign-in page, as on the kiln
bridge. Then it serves a test page for the hardware test commands. This module is for bring-up and testing.

**Bluetooth is not used here.** It is kept for the config protocol, which the web page uses over Web Bluetooth
(firmware-plan.md section 10). Its settings are in `config/ble.defaults`. Earlier firmware also offered Wi-Fi
setup over Bluetooth with Espressif's provisioning app; that was removed so the config protocol owns Bluetooth.

**Nothing here has run on hardware yet.** It builds. See [To check on hardware](#to-check-on-hardware).

## Setting up Wi-Fi

The board keeps one saved network. At start-up it joins that network. If no network is saved, or the board
cannot join within about 15 s, it opens **setup mode**: an open Wi-Fi network with a sign-in page.

### With the setup Wi-Fi and sign-in page

1. On a phone or laptop, join the open Wi-Fi network **NERF-Setup-XXXX**.
2. The sign-in page should open by itself. If it does not, browse to `http://192.168.4.1/`.
3. Pick your network, type the password and press **Apply & Connect**.
4. The board saves it and restarts. The setup network disappears.

The page cannot check the password first. If the password is wrong, the board fails to join at
the next start and opens setup mode again.

### After setup

The serial console prints the address:

```text
net: joined "HomeWiFi" (-52 dBm). Test page: http://192.168.1.42/  or  http://nerf.local/
```

From a computer or phone on the same network, open `http://nerf.local/` or that IP address. Some Android
phones do not resolve `.local` names: use the IP address there. The router's client list shows the board as
`nerf-XXXX`.

### Commands

| Command | Flags | What it does |
|---|---|---|
| `net.status` | auto | Mode, saved network, IP, signal. Passes when joined. Skips in setup mode or with the radio off. Fails if the module did not start |
| `net.scan` | auto | Scans for Wi-Fi networks, a check of the radio and antenna. Passes if it finds any |
| `net.setup` | | Opens setup mode now. If the test page is running, the board restarts into setup mode once. The saved network is kept and used again at the next start |
| `net.off` | | Turns Wi-Fi off, to save battery or to test the other drivers without radio noise |
| `net.on` | | Turns the radio on again: joins the saved network, or opens setup mode |
| `net.forget` | destructive | Erases the saved network and restarts into setup mode |

The status key is `net`: `mode` (`failed`, `off`, `joining`, `station`, `setup`), `ssid`, `ip`, `rssi`,
`mdns`, `setup_ap` and `ap_clients`.

## The test page

It is one HTML file, `www/test.html`, built into the firmware. It loads nothing from the internet. It shows:

- **Status.** Every module's status from `/api/status`, about 3 times a second, as one table per module. A new
  module appears by itself. The `init` table comes first and turns red for any module that failed to start. The
  header shows how many failed.
- **Commands.** Every registered command from `/api/commands`, grouped by the part before the dot (`led`,
  `snd`, `net`...). Each has an argument box and a **Run** button. Destructive commands ask first. Interactive
  commands are marked "needs a person".
- **Quick buttons** for common lines: `sys.info`, `led.fill 255 0 0`, `led.fill 0 255 0`, `led.off`,
  `snd.tone 440 300 0.3`, `imu.read`, `bat.read`, `net.status`, `help`. A module that is not in this build
  answers "unknown command".
- **A command line** for anything else.
- **Output.** The text of each command appears as it is printed, so an interactive test's prompt shows while it
  waits. `@result` lines are coloured.
- **Run all automatic tests** runs `all`.
- **Questions.** A command that needs a person's judgement prints a line starting with `ask: ` and returns INFO.
  The page shows the question with **Yes** and **No** buttons above the output.
- **Results.** Every result, and every answer, goes into a list kept in this browser only (local storage), so a
  reload or a board restart does not lose it. **Copy results** copies a plain-text summary. The page is plain
  http, where browsers often block the clipboard. The summary then appears in a box to copy by hand.

### The API

| Route | Method | Reply |
|---|---|---|
| `/` | GET | The page |
| `/api/status` | GET | `hwtest::write_status`: `{"init": {...}, "sys": {...}, "net": {...}, ...}` |
| `/api/commands` | GET | `[{"name": "led.fill", "args": "<r> <g> <b>", "help": "...", "flags": ["auto"]}, ...]`. Flags are `auto`, `interactive`, `destructive` |
| `/api/exec` | POST | Body: one command line, at most 256 bytes. Needs the header `X-Nerf: 1`. Reply: the command's text as it is printed (`text/plain`, chunked), ending in `@result <name> <PASS\|FAIL\|SKIP\|INFO>` |
| `/api/exec?format=json` | POST | The same, but one reply at the end: `{"line", "result", "text", "truncated"}` |

From a script:

```sh
curl -H "X-Nerf: 1" --data "led.fill 0 0 255" http://nerf.local/api/exec
curl -H "X-Nerf: 1" --data "all" "http://nerf.local/api/exec?format=json"
```

## Choices made

- **Setup always ends in a restart**, as on the kiln bridge. There is one path into "joined", and it is the one
  every start takes.
- **One store for credentials:** NVS namespace `wifi_cfg`, as on the kiln bridge, with the Wi-Fi driver set to
  keep its copy in RAM. Earlier firmware's Bluetooth provisioning also wrote the driver's own NVS copy. The board
  ignores that copy, and `net.forget` clears both.
- **Kept from the kiln bridge:** 5 join attempts in about 15 s before setup mode opens; after the first IP, a lost
  network is retried every 5 s for ever; the portal page, the scan list and the captive DNS; restart 1.5 s after
  saving. `captive_dns.c` is unchanged. `wifi_manager.c` and `http_portal.c` are nearly unchanged: errors are
  returned instead of aborting, and there are stop functions.
- **Setup mode turns itself off** after 15 minutes if nobody joined the setup Wi-Fi
  (`CONFIG_NERF_NET_SETUP_TIMEOUT_MIN`, 0 = never). Then the board tries the saved network again, or turns the
  radio off if none is saved. `net.setup` opens setup mode again.
- **A long command does not block the page.** Each command runs on its own task (`net_exec`, 8 KB stack, the
  same as the UART console) through the HTTP server's async requests. The server keeps answering `/api/status`
  while an interactive test waits. The page runs one command at a time; a second one gets "busy" at once.
- **Another web site cannot run commands.** `/api/exec` needs the `X-Nerf` header. A browser sends a custom
  header to another site only after asking that site's permission (a CORS preflight), which this server never
  gives. There is no password: anyone on the same network can open the page and run any command, including
  destructive ones. This is a test firmware. Do not leave it on a shared network.
- **`net.setup` restarts the board when the test page is running.** The page holds port 80 for the rest of the
  session, and the portal needs port 80. When the page is not running yet, setup mode opens in place.
- **Core 0** for everything here: Wi-Fi, lwIP, mDNS, both HTTP servers, the `net` task and `net_exec`.
  Core 1 stays free for sound and LEDs (firmware-plan.md section 3).
- **PSRAM** for Wi-Fi and lwIP buffers where they can be, and mDNS. Task stacks stay in
  internal RAM because flash writes turn the PSRAM cache off.

## Files

| File | |
|---|---|
| `include/net/net.h` | Public API: `net::init()` |
| `net.cpp` | Modes, setup mode, commands, status |
| `web.cpp`, `web.h` | The test page server and its API |
| `wifi_manager.c/.h` | Saved credentials, join, setup AP, scan (from the kiln bridge) |
| `captive_dns.c/.h` | DNS that sends every name to 192.168.4.1 (from the kiln bridge) |
| `http_portal.c`, `portal.h` | The sign-in page server (from the kiln bridge) |
| `www/portal.html` | The sign-in page (from the kiln bridge) |
| `www/test.html` | The test page |
| `Kconfig` | `NERF_NET_WIFI` (off by default), `NERF_NET_SETUP_TIMEOUT_MIN` |
| `idf_component.yml` | `espressif/mdns` |
| `../../config/net.defaults` | sdkconfig lines: PSRAM, httpd, lwIP, mDNS |
| `../../config/wifi.defaults` | The overlay that turns Wi-Fi on, with Wi-Fi and Bluetooth coexistence |

## To check on hardware

1. **First start with nothing saved.** The console prints the setup box with NERF-Setup-XXXX, and the network is
   visible from a phone.
2. **The sign-in page** opens by itself on an iPhone, an Android phone and Windows. Scan, save, restart, join.
3. **The saved network is out of range.** After about 15 s setup mode opens. After 15 minutes unused, the board
   tries the network again.
4. **Lost network after joining.** Turn the router off and on. The board rejoins without a restart, and the page
   works again.
5. **The test page:** status updates about 3 times a second; the `init` table is red for a failed module; the
   command list matches `help`; Run, arguments, the destructive confirmation; `all` streams as it runs.
6. **A long interactive command** (one that waits for a button) keeps the status updating while it waits, and its
   prompt shows before it ends. A second Run during it answers "busy".
7. **An `ask:` question** shows Yes and No, the answer goes into the results, and **Copy results** works (or
   shows the text) on a phone and a PC.
8. **`http://nerf.local/`** works from Windows, macOS, an iPhone and Android (Android may need the IP).
9. **`net.off`** stops Wi-Fi: measure the current before and after. `net.on` joins again.
10. **`net.setup` from the page** restarts into setup mode, and the next restart after that joins the saved
    network. **`net.forget`** restarts into setup mode with nothing saved.
11. **Free memory** (`sys.info`, the `sys` status) in station mode and in setup mode, and after an hour on the
    page. The heap must not shrink.
12. **Sound and LEDs while the page polls** and while setup runs: no clicks and no LED glitches from
    radio activity or from flash writes (NVS) during setup.
13. **Two boards on one network:** both ask for `nerf.local`. Check what the second one gets; if the name clashes,
    reach it by IP or as `nerf-XXXX` in the router's list.
