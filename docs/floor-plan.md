# Floor plan and routing: revision B

**20 x 30 mm, routed and chosen by the owner on 2026-11-30.** It replaces the first revision B layout, which had Micro-Lock
connectors ([what changed](rev-b.md#layout-change-2026-11-30)). Revision A's floor plan is in
[rev-a/floor-plan.md](rev-a/floor-plan.md). Directions are **as seen from the front**, as in `board.yaml`. From the back, left and right swap.

## Edges

| Edge | What goes there |
|---|---|
| USB end (bottom) | USB-C on the front. RESET (left) and BOOT (right) on the back. The buttons stick out 0.6 mm, and USB-C 0.5 mm |
| Top | Antenna, 6 mm past the edge. Keep it clear |
| Left | On the back, antenna end first: speaker, mode, battery |
| Right | On the back, antenna end first: LED, trigger |

- **About 6.5 mm thick with parts** in the 3D model. USB-C and the module are the only tall parts, and both are on the front. The board is 1.6 mm.
  Mated Pico-EZmate plugs are 1.55 mm high.
- **Plugs:** Molex Pico-EZmate plugs go on from above. How they come out has not been checked. The layout keeps the space that the DF57H's
  plugs needed for levering, on the inner side of each connector: no tall part is within 1 mm of it (`route_audit.py`). The connectors are
  all above USB-C's legs. Try this with real plugs.
- **The connector bodies are 0.14 mm inside the left and right edges.** A holder there must not press on them.
- **There are no mounting holes.** The prop has to hold the board by its edges without touching parts. Its plugs also need support.
- **There is no room for connector names.** Only the battery connector is marked, on the back: **+ BAT** below it, with the + at the
  pin 1 end, and **-** level with pin 3. The - is close to the charger's pin 1 triangle. The only clear space beside pin 3 is the
  gap between them. The README picture names the connectors. **The speaker, mode and trigger use the same 2-pin plug.**
- **Keep metal, the battery and wires away from the antenna.** Aim for 15 mm. On the back, under the module, the middle of the boost
  converter's inductor is 7.1 mm below the antenna edge, and the nearest connector's is 7.4 mm. Check the Bluetooth range.

## Where the parts are

| Part or block | Where | Why |
|---|---|---|
| Module and USB-C | Front | The only tall parts. The antenna goes past the top edge |
| USB ESD and USB resistors | Front, left of USB-C, at **fixed positions** | The USB pair stays on the front with no vias. Its lines have to cross once, so D+ passes between the pads of D-'s resistor |
| Status LED, Q2, the trigger diode and a few small parts | Front, either side of USB-C | |
| Battery connector, fuse, charger and Q1 | Back, left to right across the lower middle | The battery current goes almost straight across, with no vias |
| Boost converter | Back, middle | Its output capacitor is between the chip and the inductor. The LED connector is beside it |
| Amplifier | Back, top left | Next to the speaker connector |
| Level shifter | Back, top right | Above the LED connector. ESD diodes are beside it |
| Motion sensor | Back, top middle | |
| Regulator | Back, behind USB-C | |
| Thermistor (TH1) | Back, below the battery connector | Below the module, and away from the charger |

The positions are in `board.yaml`. Everything after "From here on", and nothing before it, came from `tools/pack.py`. Its settings are in
`tools/pack_blocks.py`: the blocks that move together, short links, sides, keep-clear areas and fixed vias.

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
- **USB:** D+ is 15.4 mm and D- is 17.7 mm, counting both sides of the resistors. Both stay on the front, with no vias. The router
  does this pair first, then locks it. At USB full speed (12 Mbit/s) the difference should not matter. Impedance was not calculated.
- **USB-C's shell:** on the front, only ground copper is under the 9.0 x 6.0 mm checked area. That leaves out a 1 mm strip behind the
  pins, where D-'s short link runs. The first layout had power vias under the shell.
- **Fixed vias:** eight positions are reserved in `pack_blocks.py` (`ESCAPES`), for pins that the USB pair closes in and for the module's centre
  pad. The one at USB-C pin A4 was not needed, so it is left out. The centre pad ended up with 5 ground vias.
- **Return paths:** B.Cu signals run over In2, which has cuts for its tracks. This was not simulated.
- **Ground pads:** high-current ones join the pours solidly. The others need only one spoke (`min_resolved_spokes: 1`), because the
  router also gives each one a track to a via or to grounded copper.

## Making the layout again

**The saved routing in `build/route/final/` still has the DF57H connectors.** `route.py --tag final --finish-only` would bring them
back, so start from a new build instead. The main board in `pcb/` is the routed one with Pico-EZmate.

Work on a copy of the project folder, **without its `pcb` and `build` folders,** because `build` replaces the board. If the board in KiCad is open,
close it first. In PowerShell, from the copy:

```powershell
$py = "C:\Projects\AI_Design\kicad_builder\.venv\Scripts\python.exe"
& $py -B tools\pack.py --runs 120 --steps 80               # finds layouts, saved in build\pack\runs.json
& $py -B tools\explore.py --apply 0                        # writes the best one into board.yaml
Push-Location C:\Projects\AI_Design\kicad_builder; & $py -m kicad_builder <path to the copy> build; Pop-Location
& $py -B tools\explore.py --top 60 --keep 12 --tries 6 --iters 200 --in2 5   # routes many layouts and ranks them
& $py -B tools\explore.py --apply <N>                      # the layout you choose. Then run the build line again
& $py -B tools\route.py --tag final --tries 40             # routes it, and stops at the first clean result
& $py -B tools\power_check.py build\route\final\routed.kicad_pcb
& "C:\Program Files\KiCad\10.0\bin\python.exe" -B tools\route_audit.py build\route\final\routed.kicad_pcb
```

- After the first `pack.py` run, `tools/search.sh` (Git Bash) can do another search, up to the ranking. It reuses the first run's part sizes, and
  takes about half an hour. It only runs in a folder under `build/`.
- `pack.py --polish <N>` makes small improvements to one layout. Add `--loose` after changing a rule. `tools/pack_view.py` draws layouts before they are built.
- **Placement scores alone do not choose the layout.** Compare how the layouts route, the voltage drops and the pictures.
- **The router cannot see a 3.3 V plane that has been cut in two.** `route.py` runs DRC on each complete try, best first, and stops at the first
  clean one. Here, 38 of 40 tries were complete. The best-ranked one had 1 open connection, and the next was clean.
- `route.py --tag final --finish-only` makes the pours and stitching again from the saved tracks and unrouted board in `build/route/final/`.
- **Changing only printed text:** build the new `board.yaml` in an empty copy, and check that it reports no text problems. Then copy that text's
  position into the routed board, and check that nothing else in the file changed. This is how the - mark was moved on 2026-11-30.
- **Keeping all signals off In2 did not work:** 0 of 48 tries finished, on an earlier version of this layout.

## For the owner to check

1. Does 20 x 30 mm, plus 6 mm for the antenna and about 6.5 mm of thickness, fit the prop? How will it be held?
2. Print it at 1:1. With a USB cable plugged in, can you press both buttons? Can you fit and remove every plug, and tell the connectors apart?
3. Are the choices in [rev-b.md](rev-b.md#choices-to-confirm) OK?
4. Before ordering, review the copper in KiCad, especially the boost converter and charger.
