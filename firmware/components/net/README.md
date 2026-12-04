# net: Wi-Fi setup and the hardware test web page

This is a first, temporary version of the wireless side. It sets up Wi-Fi over Bluetooth or through a sign-in
page, as on the kiln bridge. Then it serves a test page for the hardware test commands. The final design is the
config protocol over Bluetooth (firmware-plan.md section 10). This module is for bring-up and testing.

**Nothing here has run on hardware yet.** It builds. See [To check on hardware](#to-check-on-hardware).

## Setting up Wi-Fi

The board keeps one saved network. At start-up it joins that network. If no network is saved, or the board
cannot join within about 15 s, it opens **setup mode**. Setup mode offers two ways in, both at once.

### With the app (Bluetooth)

1. Install Espressif's **ESP BLE Provisioning** app (Android or iPhone).
2. In the app, choose to provision a new device. Choose "I don't have a QR code", then pick **NERF-XXXX**.
   XXXX is the last four hex digits of the board's MAC address.
3. Type the **proof of possession** (PoP). It is printed on the serial console in setup mode, and by
   `net.status` and `net.setup`. Or scan the QR code: the console prints its text and a link that draws it.
4. Pick your network and type its password.
5. The board tries the network. If it works, the board saves it and restarts about 12 s later. If the
   password is wrong, the app says so and you can try again.

The PoP is 8 random characters. It is made once and kept in NVS (namespace `net`, key `pop`), so it can go on
a label later. `net.forget` keeps it.

### Without the app (setup Wi-Fi and sign-in page)

1. On a phone or laptop, join the open Wi-Fi network **NERF-Setup-XXXX**.
2. The sign-in page should open by itself. If it does not, browse to `http://192.168.4.1/`.
3. Pick your network, type the password and press **Apply & Connect**.
4. The board saves it and restarts. The setup network disappears.

Unlike the app, the page cannot check the password first. If the password is wrong, the board fails to join at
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
| `net.off` | | Turns Wi-Fi and Bluetooth off, to save battery or to test the other drivers without radio noise |
| `net.on` | | Turns the radio on again: joins the saved network, or opens setup mode |
| `net.forget` | destructive | Erases the saved network and restarts into setup mode |

The status key is `net`: `mode` (`failed`, `off`, `joining`, `station`, `setup`), `ssid`, `ip`, `rssi`,
`mdns`, `ble` (the BLE name while advertising), `setup_ap` and `ap_clients`.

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

- **Bluetooth setup and the setup Wi-Fi run at the same time.** The phone can use either, and nobody has to know
  which one the board is waiting for. The ESP32-S3 shares its one radio between Wi-Fi and Bluetooth in software
  (`CONFIG_ESP_COEX_SW_COEXIST_ENABLE`). Espressif's coexistence guide covers BLE together with a Wi-Fi
  access point; both get slower, and how well it works must be checked on the board. Setup moves only a few hundred bytes, so slower is fine. If it
  is unreliable on the board, turn off `CONFIG_NERF_NET_SETUP_PORTAL` (menuconfig: "Nerf: Wi-Fi setup and test
  page") to use Bluetooth only.
- **The Bluetooth scheme keeps the access point on.** The provisioning manager's BLE scheme switches Wi-Fi to
  station only when it receives credentials. That would drop a phone on the setup Wi-Fi. The board uses a copy
  of the scheme with `wifi_mode = WIFI_MODE_APSTA`. The setup AP starts after the manager, because starting the
  manager forces station mode.
- **Setup always ends in a restart**, as on the kiln bridge. There is one path into "joined", and it is the one
  every start takes. It also frees the Bluetooth memory.
- **One store for credentials:** NVS namespace `wifi_cfg`, as on the kiln bridge, with the Wi-Fi driver set to
  keep its copy in RAM. The provisioning manager also writes the driver's own NVS copy. The board ignores that
  copy, and `net.forget` clears both.
- **Kept from the kiln bridge:** 5 join attempts in about 15 s before setup mode opens; after the first IP, a lost
  network is retried every 5 s for ever; the portal page, the scan list and the captive DNS; restart 1.5 s after
  saving. `captive_dns.c` is unchanged. `wifi_manager.c` and `http_portal.c` are nearly unchanged: errors are
  returned instead of aborting, and there are stop functions.
- **Setup mode turns itself off** after 15 minutes if nobody joined the setup Wi-Fi and the app sent nothing
  (`CONFIG_NERF_NET_SETUP_TIMEOUT_MIN`, 0 = never). Then the board tries the saved network again, or turns the
  radio off if none is saved. `net.setup` opens setup mode again.
- **Security 1 with a random PoP**, as asked. Espressif now recommends security 2 (SRP6a). Changing it is one
  line in `net.cpp` plus a salt and verifier. The PoP is not made from the MAC address, because Bluetooth
  advertises the MAC.
- **A long command does not block the page.** Each command runs on its own task (`net_exec`, 8 KB stack, the
  same as the UART console) through the HTTP server's async requests. The server keeps answering `/api/status`
  while an interactive test waits. The page runs one command at a time; a second one gets "busy" at once.
- **Another web site cannot run commands.** `/api/exec` needs the `X-Nerf` header. A browser sends a custom
  header to another site only after asking that site's permission (a CORS preflight), which this server never
  gives. There is no password: anyone on the same network can open the page and run any command, including
  destructive ones. This is a test firmware. Do not leave it on a shared network.
- **`net.setup` restarts the board when the test page is running.** The page holds port 80 for the rest of the
  session, and the portal needs port 80. When the page is not running yet, setup mode opens in place.
- **Core 0** for everything here: Wi-Fi, lwIP, NimBLE, mDNS, both HTTP servers, the `net` task and `net_exec`.
  Core 1 stays free for sound and LEDs (firmware-plan.md section 3).
- **PSRAM** for the NimBLE host, Wi-Fi and lwIP buffers where they can be, and mDNS. Task stacks stay in
  internal RAM because flash writes turn the PSRAM cache off.

## Files

| File | |
|---|---|
| `include/net/net.h` | Public API: `net::init()` |
| `net.cpp` | Modes, BLE provisioning, commands, status |
| `web.cpp`, `web.h` | The test page server and its API |
| `wifi_manager.c/.h` | Saved credentials, join, setup AP, scan (from the kiln bridge) |
| `captive_dns.c/.h` | DNS that sends every name to 192.168.4.1 (from the kiln bridge) |
| `http_portal.c`, `portal.h` | The sign-in page server (from the kiln bridge) |
| `www/portal.html` | The sign-in page (from the kiln bridge) |
| `www/test.html` | The test page |
| `Kconfig` | `NERF_NET_SETUP_PORTAL`, `NERF_NET_SETUP_TIMEOUT_MIN` |
| `idf_component.yml` | `espressif/network_provisioning`, `espressif/mdns` |
| `../../config/net.defaults` | sdkconfig lines: NimBLE, coexistence, PSRAM, security 1, httpd, lwIP |

## To check on hardware

1. **First start with nothing saved.** The console prints the setup box with NERF-XXXX, the PoP and the QR text.
   Both NERF-XXXX (Bluetooth) and NERF-Setup-XXXX (Wi-Fi) are visible from a phone.
2. **Bluetooth setup with the app** on Android and on an iPhone, with the PoP typed and with the QR code. The
   app reports success, and the board restarts about 12 s later and joins.
3. **A wrong password in the app.** The app reports the failure and lets you try again. The board does not
   restart.
4. **The sign-in page** opens by itself on an iPhone, an Android phone and Windows. Scan, save, restart, join.
5. **Both at once:** with a phone on the setup Wi-Fi, set up over Bluetooth from a second phone. The first phone's
   page stays usable until the restart. Watch for BLE disconnects or a setup Wi-Fi that drops (coexistence).
6. **The saved network is out of range.** After about 15 s setup mode opens. After 15 minutes unused, the board
   tries the network again.
7. **Lost network after joining.** Turn the router off and on. The board rejoins without a restart, and the page
   works again.
8. **The test page:** status updates about 3 times a second; the `init` table is red for a failed module; the
   command list matches `help`; Run, arguments, the destructive confirmation; `all` streams as it runs.
9. **A long interactive command** (one that waits for a button) keeps the status updating while it waits, and its
   prompt shows before it ends. A second Run during it answers "busy".
10. **An `ask:` question** shows Yes and No, the answer goes into the results, and **Copy results** works (or
    shows the text) on a phone and a PC.
11. **`http://nerf.local/`** works from Windows, macOS, an iPhone and Android (Android may need the IP).
12. **`net.off`** stops Wi-Fi and Bluetooth: measure the current before and after. `net.on` joins again.
13. **`net.setup` from the page** restarts into setup mode, and the next restart after that joins the saved
    network. **`net.forget`** restarts into setup mode with nothing saved.
14. **Free memory** (`sys.info`, the `sys` status) in station mode and in setup mode, and after an hour on the
    page. The heap must not shrink.
15. **Sound and LEDs while the page polls** and while Bluetooth setup runs: no clicks and no LED glitches from
    radio activity or from flash writes (NVS) during setup.
16. **Two boards on one network:** both ask for `nerf.local`. Check what the second one gets; if the name clashes,
    reach it by IP or as `nerf-XXXX` in the router's list.
