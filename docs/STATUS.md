# Status and where to pick up

Updated 2026-11-30. This page covers **revision B, the small board**, which has been the main version, on the branch `main`,
since 2026-11-30. It was made on `minimal_v2`. Start here, then read
[rev-b.md](rev-b.md) for the decisions and numbers, and [TODO.md](TODO.md) for what is left.

**Revision A** (30 x 46 mm) is on the branch `order-files-rev-a`, with its order files. Its notes are in [rev-a/](rev-a/).

## In short

- **20 x 30 mm, 4 layers, about 6.5 mm thick, fully routed.** 86 parts, 69 of them on the back.
- **Connectors: Molex Pico-EZmate, chosen by the owner on 2026-11-30** to replace the Hirose DF57H, because ready-made cables are sold
  for them. Nothing was moved or re-routed ([connector change](rev-b.md#connector-change-2026-11-30)). **The footprints match
  Molex's drawing, including which end is pin 1.** The board has copper under the connectors where Molex does not recommend it, and the
  owner has not decided about that. The DF57H board is commit `a71b942`.
- **The owner chose this layout on 2026-11-30,** when it had Hirose DF57H connectors: USB-C on the front, and a cleaner layout
  ([what changed](rev-b.md#layout-change-2026-11-30)). The first revision B layout is in commit `ac84d10`.
- **Not ready to order.** `checks.release` is off. With it on, in a copy, every check passes (22 passed, 10 skipped, 2026-11-30). Other
  checks and decisions are still open ([TODO.md](TODO.md)). Draft JLC files can be made for checking JLC's quote and placement preview
  ([ordering.md](ordering.md)). They are not in git until the preview has been checked. Revision A's files were removed, because they would
  build the wrong board.
- **Existing signals kept their module pins.** `LED_CLK` (GPIO7) and `LED_DATA` (GPIO15) use pins freed by revision A's LED outputs.
- **For the owner to confirm:** the choices in [rev-b.md](rev-b.md#choices-to-confirm), especially the 3-pin battery
  connector, the new buttons (now on the back), the module's fewer ground vias, and the thermistor that measures the board instead of the cell.

## Results

| Check | Result |
|---|---|
| ERC, and the schematic against the board | 0 violations, 0 differences |
| KiCad's netlist against `design.py` | All 278 pins match |
| DRC | **0 errors, 0 open connections.** 16 silkscreen warnings: 15 near the board edge, and 1 over bare copper |
| Project checks, with release off | With the draft JLC files: 20 passed, 12 skipped, none failed. Without them: 17 passed, 15 skipped. The other skips: 2 are release-only, 6 have no limit set, 1 needs an approved placement, and 3 do not apply |
| `tools/route_audit.py` | Everything passes. In1 has no tracks, and the ground and 3.3 V planes are each one piece |
| `tools/power_check.py` | At most 14.5 mV lost on any single path ([rev-b.md](rev-b.md#supply-copper)) |
| Power latch simulations | Run on 2026-11-29, and not again for this layout, because the latch parts have not changed. No run with revision B's values failed, and the margins are wider than revision A's |

`build/route/final/` holds the routed board and the files it was made from. `build/accepted_check/` is a clean, unrouted build of the final
design. Its parts, nets and printed text match the routed board, and the project checks use its placement report. The DF57H layout's
trial is in `build/df57_clean/`, and its clean build is in `build/accepted_check_df57h/`. **`build/route/final/` still has the DF57H
connectors.** The connector change was tested in `build/ezmate_trial/`, from the clean build in `build/ezmate_clean/`.
None of these are in git.

## Rules to keep

- **Never run `build` on this project.** It would erase the routing. Use `sync` for part numbers and notes, as in
  [rev-a/STATUS.md](rev-a/STATUS.md), "Changing a value on the routed board".
- **To change the layout,** follow "Making the layout again" in [floor-plan.md](floor-plan.md). It uses a copy.
- **A pin change needs the owner's agreement,** then `pinmap --apply`.
- **Do not change `checks.labels.unplaced_max` (90)** without the owner. No part numbers fit on the silkscreen.
- **This repository is public on GitHub.** The shared parts library is not, and must stay unpublished for now
  ([rev-a/STATUS.md](rev-a/STATUS.md), "Good to know").

## Changes outside this repository

None of these are committed:

- **Shared parts library** (`C:\Projects\KiCad\parts`): the Pico-EZmate footprints (checked against Molex's drawing), their
  records and their 3D models. The footprints and the routed board use Molex's models. EasyEDA's are still there but not used (neither licence is recorded, so
  do not publish them). Also there: the DF57H footprints and 3D models (no longer used here), the module footprint without vias, the 4-way
  Micro-Lock Plus footprint (505567-0471) and its simplified 3D model (no longer used here), the TPS61023 symbol, and their records. Copies of the
  footprints this board uses are in `pcb/nerf_board.pretty`, but the 3D models are not. Hirose's model licence is not recorded. `parts.yaml` already had uncommitted servo_driver changes.
- **Datasheets** (`C:\Projects\AI_Design\datasheets`): Molex's 781710000-SD drawing (three copies, `78171000N_sd.pdf`) and 3D models, its 78171-0002 and 36920-0506 part sheets, Hirose DF57, TPS61023, SN74LVC2T45, Omron B3U, Littelfuse 467, BAT54CWT1G, PESD5V0S1BL,
  USBLC6-2P6, 2N7002W and the inductor's. Not all of them have been read fully.
- **kicad_builder:** new entries in `docs/lessons.md`, which already had uncommitted changes. The engine's code has not changed.
