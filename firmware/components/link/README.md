# link: the config protocol over Bluetooth LE

The web page and `tools/nerf_link.py` talk to the board through this module (firmware-plan.md section 10). Bluetooth
is used only for this. Wi-Fi is off by default (`components/net`).

**Tested on the rev B board on 2026-12-11**, from a Windows 11 PC (MediaTek adapter) with `tools/nerf_link.py test`:
19 of 19 checks pass. See [Measured](#measured).

## Wire format

```text
frame:  COBS( [type:1][seq:1][MessagePack body][crc16:2, big-endian] ) 0x00
        type 1 request, 2 reply, 3 event; CRC-16/CCITT-FALSE over type, seq and body
```

- The body is one MessagePack map. Whole numbers are written as integers, file data as `bin`.
- A reply has its request's `seq`. The client sends one request and waits for its reply before the next.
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
| `reboot` | | Restarts after the reply |

A failed request replies `{"ok": false, "error": "..."}`. Paths are relative to the top of the drive. A leading `/`
is allowed. `..`, `.`, `\` and `:` are not.

**Uploads are atomic.** Chunks go to `<path>.part`, and `file.commit` sends the size and CRC-32 of the whole file.
If they do not match, the old file is kept. A half-sent profile never replaces a good one.

**The drive.** While file requests come, the link holds the drive and the PC sees no medium. The link gives the
drive back 3 s after the last file request, or when the client disconnects.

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
py -3 tools/nerf_link.py test         # the whole suite; report in build/link_test_report.md
py -3 tools/host_test.py link         # codec and request handling on the PC, no board
py -3 tools/nerf_link.py --selftest   # the Python codec against the shared vectors
```

On the board, `link.status` (console) and the `link` status key show the name, the connection, MTU, interval, PHY
and counters: requests, errors, bad frames, bytes, dropped bytes and notification retries.

## Measured

From the rev B board to a Windows 11 PC with a MediaTek adapter, on 2026-12-11:

| | |
|---|---|
| Connect, then `hello` | 1.2 s |
| Round trip (`hello`) | 30 ms |
| Download (`file.read`, 4 KB chunks) | 35 KB/s |
| Upload (`file.write`, 4 KB chunks) | about 11.5 KB/s. The board spends 25 to 30 ms per chunk; the rest is the radio |
| Negotiated | MTU 517, 2M PHY, 15 ms interval |

These are from one run (`build/link_test_report.md`). The radio, not the board, now sets the speed: sending the next
chunk before the last reply comes back would be the next step.

## Files

| File | |
|---|---|
| `include/link/codec.h`, `codec.cpp` | CRC-16, CRC-32, COBS, MessagePack, frames. Portable: also in the host tests |
| `include/link/server.h`, `server.cpp` | The command table and replies. Portable |
| `include/link/link.h`, `link.cpp` | `nerf_link::init()`, the link task, `link.status` |
| `commands.cpp` | The board's requests |
| `ble.cpp` | NimBLE: GATT service, advertising, notifications |
| `../../config/ble.defaults` | NimBLE settings |
