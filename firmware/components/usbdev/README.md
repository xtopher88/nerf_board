# USB: the drive, the serial console and firmware update

Three components work together:

- `storage`: the FAT volume on the `storage` partition (wear levelling), mounted at `/data`. It decides who owns the
  volume: the firmware or the PC.
- `usbdev`: the USB port. A USB drive (MSC) and a USB serial port (CDC) through TinyUSB, the test console on that
  serial port, and the restart into the ROM bootloader for esptool.
- `fwupdate`: firmware update by copying `firmware.bin` to the drive, and the rollback check after an update.

**Runs on the revision B board:** the USB drive, the USB serial console and firmware update by file are used with it. The
list of things to check is at the end.

## The two USB modes

The ESP32-S3 has one USB port. Either the firmware uses it, or the chip's built-in USB-Serial/JTAG keeps it.

| | Normal (TinyUSB) | Development (USB-Serial/JTAG) |
|---|---|---|
| USB drive | Yes | No |
| Test console | USB serial port (and UART0) | USB-Serial/JTAG port (and UART0) |
| Log output | UART0 only | UART0 and the USB-Serial/JTAG port |
| `idf.py flash` | Two steps, below | As usual |
| `idf.py monitor` | Use the UART0 pads, or a terminal on the console port | As usual |
| JTAG debugging over USB | No | Yes |
| Kconfig | `CONFIG_NERF_USB_MODE_TINYUSB` (default) | `CONFIG_NERF_USB_MODE_JTAG` |

### Building each mode

Normal mode is the default: `idf.py build`.

Development mode is the overlay `config/usb_jtag.defaults`. Build it in its own folder so the two builds do not mix.
The top-level `CMakeLists.txt` adds the files named in `NERF_EXTRA_DEFAULTS` after the usual ones:

```powershell
idf.py -B build_jtag -D SDKCONFIG=build_jtag/sdkconfig -D NERF_EXTRA_DEFAULTS=config/usb_jtag.defaults build
idf.py -B build_jtag -D SDKCONFIG=build_jtag/sdkconfig -p COMy flash monitor
```

On the dev kit, add `config/devkit.defaults` too (quote the list in PowerShell):
`-D "NERF_EXTRA_DEFAULTS=config/devkit.defaults;config/usb_jtag.defaults"`.

`idf.py menuconfig` also works: "Nerf board USB" > "What the USB port is used for".

## Flashing over USB

### Normal mode

The firmware owns the USB port, so esptool cannot talk to the chip directly. The board restarts into the chip's
ROM bootloader, and the ROM shows up as **a different serial port**: the USB-Serial/JTAG, "USB JTAG/serial debug
unit", VID 303A PID 1001. Flash on that port.

1. Restart into the bootloader, any of these:
   - type `usb.bootloader` in the USB console (or on UART0);
   - a "1200-baud touch" on the console port: open it at 1200 baud and close it.
     PowerShell: `$p = New-Object System.IO.Ports.SerialPort COMx,1200; $p.Open(); $p.Close()`.
     Python: `python -c "import serial; serial.Serial('COMx', 1200).close()"`;
   - run esptool or `idf.py -p COMx flash` on the console port. Its reset sequence is recognised and the board
     restarts into the bootloader, **but esptool then fails on COMx**, because the bootloader is on the other port.
     Run it again on that port.
2. A new port appears (Device Manager: "USB Serial Device (COMy)"). The console port COMx disappears.
3. `idf.py -p COMy flash`. When it finishes, esptool resets the board. The new firmware starts and the drive and
   COMx come back.

Plain `idf.py -p COMx flash` in one step is not possible: the bootloader cannot appear on the same port, because
the port belongs to the firmware's USB device, not to the ROM.

**Recovery always works:** hold BOOT, tap RESET, release BOOT. The ROM bootloader starts whatever the firmware
does. It appears on the USB-Serial/JTAG port as above.

### Development mode

`idf.py -p COMy flash monitor` as usual. esptool resets the chip through the USB-Serial/JTAG itself.

### By file, no tools

Copy `build/nerf_fw.bin` to `system/firmware.bin` on the drive. See "Firmware update by file" below.

## The drive: who has it when

FAT cannot have two writers. The volume has one owner at a time:

- **the firmware**: mounted at `/data`. The PC sees the drive with no medium in it ("Insert a disk").
- **the PC**: a USB drive. The firmware cannot open files. Sounds already in RAM keep playing.

| When | What happens |
|---|---|
| Start-up, no PC | The firmware has the drive. First boot, or a volume that cannot be read: it is formatted (label `NERF`) and the folders are made |
| A PC sets the board up (USB attach) | Once no firmware task holds a file, the PC gets the drive. The firmware waits up to 2 s, then retries every 200 ms |
| The PC writes, then stops for 1.5 s (`CONFIG_NERF_USB_IDLE_MS`) | The firmware takes the drive back, runs the reload hooks (config, profiles, `system/firmware.bin`), then gives it back (`CONFIG_NERF_USB_GIVE_BACK`). The PC sees the drive vanish for a moment and come back |
| The PC ejects the drive | The firmware takes it back and runs the reload hooks. It keeps the drive until the next USB attach or `usb.drive pc` |
| The cable is unplugged | The firmware takes the drive back and runs the reload hooks. Seen three ways: TinyUSB's detach, USB_PGOOD going high, or the PC no longer having the board set up |
| The firmware must write while the PC has the drive (console `fs.write`, `fs.rm`, the log, later the web page) | It borrows the drive for the write (the PC sees no medium), then gives it back (rule 3 of the plan) |
| The firmware wants to read while the PC has the drive | It cannot. `storage::Access` fails and the reader waits for the PC to finish (rule 1) |

Details:

- **Giving the drive back to the PC** reports "medium may have changed" (SCSI UNIT ATTENTION, 28h) on the next
  TEST UNIT READY, so the PC reads the volume again instead of trusting its cache.
- **The PC's own housekeeping is not a reason to reload.** Windows writes a few files right after it gets a drive
  (`System Volume Information`). Writes in the first 3 s after a hand-over, up to 32 KB in total, do not start a
  reload on their own. Otherwise every hand-back would cause the next one.
- **Every write from the PC pauses sound and LEDs** through `flash_pause::ping()` (500 ms after the last one). The
  owner agreed on 2026-12-03 that sound and LEDs may pause while flash is written.
- **Reload hooks** (`storage::add_reload_hook`) run in the usbdev task with the drive mounted for the firmware. The
  config and profile loaders should register one. fwupdate registers one.

### Why the firmware does not read while the PC has the drive

The plan's rule 1 allows reading. It is not done because it would need a second FAT mount of the same volume while
the PC writes to it. The firmware's FAT cache would go stale, and the wear-levelling layer has no lock for one reader
and one writer at once. Holding the volume in one place at a time is the safe version. Sounds the active profile
needs should be in PSRAM anyway (plan section 4).

### How it is built on esp_tinyusb 2.4

esp_tinyusb has its own MSC storage layer. It mounts and unmounts the FAT volume itself and gives the drive to the
PC on every USB attach. That does not fit these rules, so the firmware does not create an esp_tinyusb storage
object. esp_tinyusb defines TinyUSB's MSC callbacks for its storage layer, so four of them (test unit ready,
capacity, read, write) are replaced at link time with `-Wl,--wrap` (see `CMakeLists.txt`). The replacements in
`tusb.cpp` go through `storage::host`. The drive's SCSI names come from `tud_msc_inquiry2_cb` ("NERF", "Blaster
drive").

Eject (START STOP UNIT) cannot be wrapped: TinyUSB defines a weak default for it in the same file that calls it,
and `--wrap` does not reach calls inside one object file. esp_tinyusb's version still runs and does nothing, because
there is no esp_tinyusb storage. The firmware sees the eject in `tud_msc_scsi_complete_cb`, which TinyUSB calls after
the command has finished. The build was checked for this: the ELF holds the four `__wrap_` callbacks and the
firmware's own `tud_msc_scsi_complete_cb` and `tud_msc_inquiry2_cb`.

If esp_tinyusb is updated, check that these names still match and that the MSC callbacks it defines are the same
ones.

Writes from the PC are done directly in the TinyUSB task. esp_tinyusb defers them, but then a hand-over could happen
with a write still queued.

### USB power sensing (VBUS)

`USB_PGOOD` (GPIO14) is low while USB power is present. With `CONFIG_NERF_USB_VBUS_SENSE` (on for the board, off
for the dev kit), the USB controller runs as a self-powered device and watches GPIO14 as its "B-session valid"
input, **inverted in the GPIO matrix** because the controller wants high for "present". esp_tinyusb cannot invert
it, so `tusb.cpp` sets up the USB PHY itself. Without this, a board kept running by its battery would never see the
cable go.

The usbdev task also polls the pin every 100 ms. If USB power is gone while the PC has the drive, the firmware takes
it back.

**Dev kit:** nothing is wired to GPIO14, so sensing is off by default. The kit is normally powered by the same USB
cable, so unplugging turns it off and there is nothing to detect. To test the sensing on the kit, turn
`CONFIG_NERF_USB_VBUS_SENSE` on (the firmware enables the internal pull-up there) and tie GPIO14 to GND while the
cable is in. Removing the wire looks like unplugging the cable.

The power module also reads `USB_PGOOD`. Reading the pin from both is fine; neither may reconfigure it as an output.

## The USB serial console

The USB serial port is a full test console, the same as UART0: every `hwtest` command runs there. Line editing is
simple: echo, backspace, Ctrl-C to drop the line. Arrow keys are ignored. Output uses `\r\n`. Long output is sent
as it is written.

- A banner and the `nerf>` prompt appear when a terminal opens the port (DTR set). Nothing is sent while no terminal
  has it open.
- Any terminal works: PuTTY, Tera Term, `python -m serial.tools.miniterm COMx`, the VS Code serial monitor. The baud
  rate does not matter, except that **1200 baud restarts the board into the bootloader** when the port is closed.
- Windows 10 and 11 need no driver.
- Later the config protocol (plan section 10) uses this port. Telling frames apart from typed lines is left for then.

## Commands

A = runs in `all`, D = destructive (changes stored data or restarts).

| Command | | What it does |
|---|---|---|
| `fs.ls [path]` | | List a folder on the drive |
| `fs.df` | A | Owner, size and free space |
| `fs.cat <path> [max]` | | Print a file (first 16 KB by default) |
| `fs.write <path> <text...>` | D | Write text to a file, replacing it. Borrows the drive from the PC |
| `fs.rm <path>` | D | Delete a file or an empty folder. Borrows the drive from the PC |
| `fs.format` | D | Erase the drive and make the folders again |
| `fs.bench [kb] [force]` | A | Write a temporary file (256 KB by default), read it back, delete it; prints KB/s. Skipped while the PC has the drive unless `force` |
| `fw.info` | A | Running slot, version, update state, last update result |
| `fw.update [path]` | D | Install a firmware file from the drive (default `system/firmware.bin`) and restart |
| `usb.status` | A | Mode, PC connection, serial port, USB power, drive owner, hand-overs |
| `usb.drive [pc\|fw]` | | Show the drive's owner, or move it |
| `usb.bootloader` | D | Restart into the ROM bootloader (new serial port, see above) |

Status keys (`status` command): `storage`, `usb`, `fw`.

## Firmware update by file

1. Copy `firmware.bin` (from `build/nerf_fw.bin`) into `system/` on the drive.
2. Stop copying. About 1.5 s later (or at once on eject) the firmware takes the drive and checks the file:
   - the ESP image header (magic byte, chip is ESP32-S3, segment count);
   - the image length from its segments: **a file shorter than that is left alone** (the copy may not be finished);
   - the app description: same project name (`nerf_fw`);
   - the length fits the free app slot;
   - not the firmware already running (then the file is just deleted).
3. It is written to the other OTA slot while sound and LEDs pause (`flash_pause::Scope`). ESP-IDF checks the whole
   image when it is written (checksum, SHA-256, chip revision).
4. The file is deleted, a line goes to `system/log.txt`, and the board restarts into the new firmware.
5. A file that fails a check is renamed `firmware.bin.bad`, with the reason in `system/log.txt`.

The same check runs at start-up, so a file copied just before a reset is installed on the next boot.

### Rollback

`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` is on. New firmware starts "on probation". `main` must call
`fwupdate::confirm_running()` once start-up has finished. It runs the health checks: the drive is mounted
(`storage`) and the USB stack is running (`usb`). If they pass, the firmware is marked good. If one fails, the board
goes back to the previous firmware and restarts. **If the new firmware crashes or resets before that call, the
bootloader goes back to the previous firmware on its own.** The next start writes one line about it to
`system/log.txt`.

Without the `confirm_running()` call in `main`, every update would be undone at the next reset.

Firmware flashed with esptool is not on probation, so the call does nothing then.

## Windows notes

- The drive is "removable", so Windows uses quick removal: no write cache, files are on the drive when the copy
  dialog closes.
- After the board takes the drive back, Explorer windows on it close or show "Insert a disk into drive E:". They
  come back when the board gives the drive back.
- Windows may show an AutoPlay prompt each time the drive comes back. Turn it off per device in Settings > Bluetooth
  & devices > AutoPlay if it is annoying.
- **Format the drive with `fs.format`, not from Windows.** The board formats with 4 KB clusters aligned to the flash
  sectors, which is what makes copies fast. A Windows format may not align them.
- The volume is small (about 9.8 MB), so it is FAT12. Windows, macOS and Linux all read it.
- The serial number is the chip's MAC, so each board keeps its own COM port number.
- VID 303A (Espressif), PID 0x4003 (esp_tinyusb's default for CDC + MSC). Espressif gives out free PIDs for products
  on its chips; get one before shipping boards.

## To check on hardware

The drive, the console and firmware update by file work on the revision B board (December 2026). This list was written before the boards were built. Which of its detailed measurements have been done is not recorded here.

1. **The drive appears** on Windows (and macOS or Linux if at hand) with the label `NERF` and the three folders.
   First boot formats it: check the log line and the time it takes.
2. **Write speed:** copy a 1 MB WAV from Windows and time it (plan section 14). Then `fs.bench`. This answers
   whether 512-byte drive sectors over 4 KB flash sectors are usable. If it is slow, try `CONFIG_WL_SECTOR_MODE_PERF`
   (faster partial-sector writes, less safe on power loss) before anything else.
3. **The hand-over:** copy a file, wait 1.5 s: the drive vanishes for a moment and comes back, `usb.status` shows
   one hand-over each way, and no loop starts (the housekeeping grace). Check what Windows shows.
4. **Eject** in Explorer: the firmware takes the drive (`usb.status`), and `fs.ls` works.
5. **Unplug with the battery in** (board only): the drive comes back to the firmware. This checks the inverted
   USB_PGOOD sense. Check the controller still connects when the cable goes back in.
6. **Borrowing:** `fs.write test.txt hello` while the PC has the drive: the PC sees it go and come back with the
   file.
7. **Console:** echo, backspace, a long command (`help`, `all`) arrives complete; closing and reopening the terminal
   shows the banner.
8. **Bootloader:** `usb.bootloader`, the 1200-baud touch, and `idf.py -p COMx flash` (expect the first try to fail
   and the board to appear on COMy). Then `idf.py -p COMy flash` and check the board returns to normal mode. Note
   the COM port numbers Windows gives.
9. **Firmware update by file:** a good image installs and restarts; a truncated one is left alone; a file from
   another project is renamed `.bad`; a build that never calls `confirm_running()` goes back to the old firmware
   after a reset, and `system/log.txt` says so.
10. **Sound and LEDs during writes:** they pause and resume cleanly (needs the audio and LED modules).
11. **Development mode:** `idf.py flash monitor`, the console on the USB-Serial/JTAG port, and the log showing in
    the monitor at the same time.
