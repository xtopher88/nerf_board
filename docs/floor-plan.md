# Floor plan and routing: revision B

**20 x 30 mm, routed on 2026-11-29. The owner has not accepted it yet.** Revision A's floor plan is in
[rev-a/floor-plan.md](rev-a/floor-plan.md). Directions are **as seen from the front**, as in `board.yaml`. From the back, left and right swap.

## Edges

| Edge | What goes there |
|---|---|
| USB end (bottom) | USB-C on the back. RESET (left) and BOOT (right) on the front. The buttons stick out 0.6 mm, and USB-C 0.5 mm |
| Top | Antenna, 6 mm past the edge. Keep it clear |
| Left | On the back, antenna end first: speaker, LED, battery |
| Right | On the back, antenna end first: mode, trigger |

- **About 9 mm thick with parts:** about 4 mm of connectors on the back, the 1.6 mm board, and the 3.1 mm module on the front. Mated plugs are 4.2 mm high.
- **There are no mounting holes.** The prop has to hold the board by its edges without touching parts. Its plugs also need support.
- **There is no room for connector names.** Only **+** and **-** are printed, on the front edge above the battery connector's pins. The README
  picture names the connectors. **The speaker, mode and trigger use the same 2-pin plug.**
- **Keep metal, the battery and wires away from the antenna.** Aim for 15 mm. The boost converter chip is 4.8 mm below the antenna edge and its
  inductor 5.6 mm. They are on the back, under the module. Check the Bluetooth range.

## Where the parts are

| Part or block | Where | Why |
|---|---|---|
| Module | Front, top | Its antenna goes past the edge |
| Charger, fuse, thermistor and status LED | Front, below the module | The charger is near USB-C, and the thermistor is at the battery end |
| USB ESD and USB resistors | Back, behind USB-C, at **fixed positions** | The D+ link runs between the connector and the ESD chip, and the D- link just behind the connector's pins. The resistors are in the order of the module's pins |
| Boost converter | Back, top middle | Its capacitors are beside it, and its switching track is under 1 mm long |
| Amplifier | Back, top left | Near the speaker connector |
| Level shifter | Back, beside the LED connector | Short 5 V signals. ESD diodes are at the connector |
| Regulator and motion sensor | Back, middle | |
| Q1, its capacitor and most of the latch | Back, bottom right | Next to the charger, on the other side |

The positions are in `board.yaml`. Everything after "From here on" came from `tools/pack.py`, except that `C_VSYS` was then moved 0.4 mm away from
the rounded corner. `pack.py` now allows for the corners.

## Copper

| Layer | Use |
|---|---|
| F.Cu | Parts, signals, power and ground pour |
| In1 | Solid ground, no tracks |
| In2 | The 3.3 V plane, still in one piece. It also carries power and some signal tracks, where the outer layers were full |
| B.Cu | Parts, signals, power and ground pour |

- **Sizes:** signal tracks are 0.15 mm wide with 0.15 mm spacing. Vias are 0.45 mm with a 0.2 mm hole. Main power tracks are 0.6 mm with wider pours
  along them, and narrow only to reach small pins. Their vias are 0.6 mm with a 0.3 mm hole. These meet the JLC limits in `board.yaml`. The small
  vias are exactly at its 0.45 mm limit for no extra cost.
- **USB:** D+ is 22 mm and D- is 15 mm, counting both sides of the resistors. Each has one via, after its resistor. At
  USB full speed (12 Mbit/s) the difference should not matter. Impedance was not calculated.
- **Return paths:** B.Cu signals run over In2, which has cuts for its tracks. This was not simulated.
- **Ground pads:** high-current ones join the pours solidly. The others need only one spoke (`min_resolved_spokes: 1`), because the
  router also gives each one a track to a via or to grounded copper.

## Making the layout again

Work on a copy of the project folder, **without its `pcb` and `build` folders,** because `build` replaces the board. If the board in KiCad is open,
close it first. In PowerShell, from the copy:

```powershell
$py = "C:\Projects\AI_Design\kicad_builder\.venv\Scripts\python.exe"
& $py -B tools\pack.py --runs 40 --steps 120                # about 20 minutes: finds layouts. Paste build\pack\anchors.yaml into board.yaml
Push-Location C:\Projects\AI_Design\kicad_builder; & $py -m kicad_builder <path to the copy> build; Pop-Location
& $py -B tools\route.py --tries 24 --iters 250              # about 3 minutes: routes it, and stops at the first clean result
& $py -B tools\power_check.py build\route\test\routed.kicad_pcb
& "C:\Program Files\KiCad\10.0\bin\python.exe" -B tools\route_audit.py build\route\test\routed.kicad_pcb
```

- **`pack.py` scores layouts mainly on wiring length. A shorter layout is not always easier to route.** Route several: every
  run's positions are in `build/pack/runs.json`. Here, the fourth-best layout was the only one of the best 12 that routed completely.
- **The router cannot see a 3.3 V plane that has been cut in two.** `route.py` runs DRC on each complete try, best first, and stops at the first
  clean one. For this board, 9 of the 15 complete tries had 1 or 2 open connections.
- **Fixing the USB parts in place helped.** 14 of 40 packing runs then fitted, against 3 of 10 before. That run also used a more relaxed antenna rule.

## For the owner to check

1. Does 20 x 30 mm, plus 6 mm for the antenna and about 9 mm of thickness, fit the prop? How will it be held?
2. Print it at 1:1. Can you grip every plug, press both buttons with a USB cable plugged in, and tell the connectors apart?
3. Are the choices in [rev-b.md](rev-b.md#choices-to-confirm) OK?
4. Review the copper in KiCad, especially the boost converter and charger.
