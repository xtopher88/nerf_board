# Status and where to pick up

Updated 2026-11-29. This page covers **revision B, the small board**, on the branch `minimal_v2`. Start here, then read
[rev-b.md](rev-b.md) for the decisions and numbers, and [TODO.md](TODO.md) for what is left.

**Revision A** (30 x 46 mm) is on the branch `order-files-rev-a`, with its order files. Its notes are in [rev-a/](rev-a/).

## In short

- **20 x 30 mm, 4 layers, fully routed.** 86 parts, 57 of them on the back. **The owner has not reviewed it.**
- **Not ready to order.** `checks.release` is off and there are no JLC order files. Revision A's files were removed from this branch,
  because they would build the wrong board.
- **Existing signals kept their module pins.** `LED_CLK` (GPIO7) and `LED_DATA` (GPIO15) use pins freed by revision A's LED outputs.
- **For the owner to confirm:** the choices in [rev-b.md](rev-b.md#choices-to-confirm), especially the 3-pin battery
  connector, the new buttons and the thermistor that measures the board instead of the cell.

## Results

| Check | Result |
|---|---|
| ERC, and the schematic against the board | 0 violations, 0 differences |
| KiCad's netlist against `design.py` | All 278 pins match |
| DRC | **0 errors, 0 open connections.** 22 silkscreen warnings: 14 where it is clipped at the board edge, and 8 where it overlaps |
| Project checks, with release off | 17 passed, 15 skipped, none failed. Skipped: 3 need JLC order files, 2 are release-only, 6 have no limit set, 1 needs an approved placement, and 3 do not apply |
| `tools/route_audit.py` | Everything passes. In1 has no tracks, and the ground and 3.3 V planes are each one piece |
| `tools/power_check.py` | At most 18 mV lost on any single path ([rev-b.md](rev-b.md#supply-copper)) |
| Power latch simulations | No run with revision B's values failed, and the margins are wider than revision A's |

`build/route/small30/` holds the routed board and the files it was made from. It is not in git.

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

- **Shared parts library** (`C:\Projects\KiCad\parts`): the 4-way Micro-Lock Plus footprint (505567-0471), a simplified 3D model of it, the TPS61023
  symbol, and their records. `parts.yaml` already had uncommitted servo_driver changes.
- **Datasheets** (`C:\Projects\AI_Design\datasheets`): TPS61023, SN74LVC2T45, Omron B3U, Littelfuse 467, BAT54CWT1G, PESD5V0S1BL,
  USBLC6-2P6, 2N7002W and the inductor's. Not all of them have been read fully.
- **kicad_builder:** new entries in `docs/lessons.md`, which already had uncommitted changes. The engine's code has not changed.
