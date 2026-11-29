# Status and where to pick up

Saved 2026-11-28, partway through the turn-on simulations. Start here, then use [TODO.md](TODO.md) for the full list.

## In short

- **The schematic is done, the parts are placed and a complete 4-layer test route exists.** `pcb/` has no tracks yet. The final
  routing has not started.
- **The turn-on simulation found a problem with the present soft start (R15 10k, C5 22 nF).** Q1 peaks at 5.1 to 10.6 A,
  and in the worst case the charger's overload protection could trip. **No replacement values have been chosen.**
  `design.py` still has the old ones.
- **Next:** rerun the sweep of new R15 and C5 values. It was stopped before it printed any results.

## The board

| Item | State |
|---|---|
| Size | 30 x 66 mm, plus 6 mm for the antenna. 4 layers, 1.6 mm. 107 parts, all fitted parts on the front |
| Schematic | ERC clean. All 328 pins matched the design at the last netlist check |
| Real board, `pcb/nerf_board.kicad_pcb` | Parts placed, no tracks. DRC: only the unrouted connections and 4 silkscreen warnings, where the module and USB-C hang over the edge |
| Project checks | 17 passed, 15 skipped, none failed |
| Test route, `build/route/4layer/routed.kicad_pcb` | Same parts as the real board. 978 tracks and vias, 0 DRC errors, 0 open connections |

**Keep `build/route/4layer`.** It is the only part of `build/` in git. Another routing run may not give the same result, or be complete:
4 of 8 runs were. Also, its capacitor copper and back labels were changed after routing. Do not use the older
`build/route/first`.

Owner decisions on 2026-11-28, the latest ones:

- USB-C is the HRO TYPE-C-31-M-12, with its front 0.50 mm past the board edge.
- C6, C24 and C25 (3 x 100 uF, CL31A107MQHNNNE) replace the 470 uF capacitor. **Together they give about 135 uF at 4 V, not
  300** (part-selection.md, 3.6).
- Most part numbers are only on the assembly drawing. All 11 connectors, BOOT and RESET are named on the back.
  **+** and **-** beside the battery connector show how the board is wired, **not** the polarity of any battery pack.

More detail: [floor-plan.md](floor-plan.md) (placement and routing), [schematic.md](schematic.md) (the GPIO table, which firmware
must use) and [part-selection.md](part-selection.md) (parts and the reasons for them).

## The simulations

The code is in `tools/sim/`. It runs on the `ngspice.dll` that comes with KiCad, so there is nothing to install.

| File | What it does |
|---|---|
| `ngspice.py` | Runs ngspice from Python. Copied from the kiln project, which was not changed |
| `power_on.py` | Builds the circuit from `design.py`, and holds the component models, their checks (`selftest()`) and the turn-on test (`inrush()`) |
| `sweep.py` | Runs `inrush()` in all 36 combinations for each R15/C5 pair. It was copied here from a temporary folder and has not been run from here |

**Models.** They are built from datasheets and are not the makers' SPICE models. The datasheets are in `C:\Projects\AI_Design\datasheets`:
`DMP2035U.pdf`, `BAT54C.pdf`, `2N7002.pdf`, `BQ2407x.pdf`, `TLV757P.pdf` and `CL31A107MQHNNN.pdf`.

- **All 19 checks in `selftest()` pass.** They cover Q1, the BAT54C and the 100 uF capacitor. Most compare a model with the points it
  was built from, so they catch typing mistakes but are not independent evidence. The capacitor check is stronger: it charges the
  model and compares the result with Samsung's curve. The 2N7002, charger and LDO models have no checks.
- **Do not use a SPICE file without reading it.** A file downloaded as "DMP2035U" held a BZX84C3V3T Zener diode. Its address was a guess.
  It was never used. Diodes and Nexperia both refused automated access (HTTP 403), so do not try to get around that. If
  the owner downloads their DMP2035U and BAT54C models by hand, compare them with ours.
- **Assumed, not from datasheets:** 80, 150 or 300 mohm for the pack and its wiring, 30 mohm for the fuse (no pack or fuse is
  chosen yet), and 0.3 uH for the battery leads. The charger's protection is measured from its voltage drop but not simulated:
  its output never turns off. The pack's own protection is not modelled.
- **Simplifications:** Q1's gate-drain capacitance is fixed at 190 pF, its lowest value in this range. The 10 uF ceramics have no DC-bias
  loss. Both tend to make the inrush slightly worse. The LDO model leaves out its foldback limit below 1.3 V and its output discharge.

### Results so far: present values, trigger pressed at 4.2 V and 25 C

| | Typical case | All 36 combinations |
|---|---:|---:|
| Q1 peak current | 8.1 A | **5.1 to 10.6 A** |
| Largest drop from the battery pin to the charger output | 404 mV (limit 250) | **936 mV (limit 200)** |
| Longest time over the limit | 94 us | **250 us** |
| Lowest voltage at the charger's battery pin | 2.75 V | **2.06 V** |
| Time from trigger to 90 % of VSYS | 0.3 ms | 0.2 to 0.5 ms |
| Estimated rise in Q1's junction temperature | 6 C | 7 C at most |

The 36 combinations cover Q1's threshold (3 values), source resistance (3), charger resistance (2) and capacitance (2).
They are all at 4.2 V, 25 C and on battery power. Each worst figure may come from a different combination.

- **What this means:** on battery, the BQ24074 turns its output off for about 60 ms if OUT stays more than 200 to 300 mV below BAT for
  about 250 us (TI SLUS810N, 8.5 and 9.3.4.2). TI gives only a typical time, so a worst case of 250 us leaves no margin. TI also recommends
  no more than 4.5 A from the battery through this charger, and even the lowest Q1 peak is above that (C3 supplies part of it). The low
  battery voltage could also trip a pack's own protection.
- **Cause:** Q1's current rises steeply once its gate drive passes about 1.1 V, and the present 220 us gate timing passes
  that point too quickly.
- **Why these results are believable:** in the typical case, the charge through Q1 (1.029 mC) matches the VSYS capacitors (1.016 mC) plus
  3V3 (0.014 mC) to 0.1 %. An earlier capacitor model gave an 8.07 A peak, against 8.11 A now. All 36 runs finished. **Not checked:**
  whether a smaller time step changes the results.

### Not done yet

| Test | State |
|---|---|
| New R15 and C5 values | **Stopped before it printed any results.** None of the values below has results |
| Turn off, and **stay off when hot** | Not built. **This may be a second problem** (below) |
| Stay on: trigger released while `PWR_HOLD` is high | Not built |
| Turn on from USB, through JP1 and D3 | The model has a `usb=True` option, but it has never been run |
| Connecting the battery must not turn the board on | There is a `plug_in=True` option, but it has never been run |
| VSYS dip under a sudden load, now that bulk capacitance is lower | Not built. `bulk="470u"` gives the old capacitor for comparison. It has never been run |
| Lower battery voltage and other temperatures | Not run |
| LED switch-on into C20 and the LED strips | Not built. The TPS2553 has no model |
| Charts | None made. Use the dataviz skill. Node.js is not installed, so its colour checker cannot run |

The `v33="dead"` option, for the stay-off test, has never been run either.

**Possible second problem: staying off when hot. This is a rough hand estimate, not a simulation.** BAT54C reverse leakage at about 4 V is typically
about 0.4 uA at 25 C and 25 uA at 85 C (read from its datasheet). When the board is off, D2 and D3 leak from TRIG and CHG_PGOOD
into the dead 3V3 rail through R17 and R19. R16 and R18 (100k) must supply that current. Any drop across them can also pull PG_N
down through the other half of each diode, which turns Q1 on slightly. A rough estimate gives Q1 about 0.5 V of gate drive at 60 C and
0.9 V at 70 C (worst diodes), against a typical threshold of about 0.6 V at those temperatures. **If the simulation confirms it,**
try lowering R16 and R18 to 10k. That adds no extra path to ground when the board is off, but draws about 0.4 mA more from CHG_OUT
through R16 while the trigger is pressed, and through R18 while USB is connected.

## Next steps

1. **Compare new R15 and C5 values.** In PowerShell, from `C:\Projects\AI_Design\nerf_board`:

   ```powershell
   C:\Projects\AI_Design\kicad_builder\.venv\Scripts\python.exe -B -m tools.sim.sweep 10k/22nF 10k/100nF 100k/22nF 10k/1uF 100k/100nF 100k/1uF 1M/100nF
   ```

   - **Fix the time step first. It is probably why the stopped run was slow, although this was not timed.** `inrush()` in
     `power_on.py` never uses a step longer than 2 us. The run length grows with R15 x C5, so `100k/1uF` and `1M/100nF`
     need about 200,000 steps in each of their 36 runs. Let the step grow for slow values, but keep it short while Q1 is turning
     on. Then check that a shorter step gives the same peak.
   - `10k/22nF` should match the results above, so check that first. It takes about 2 s for all 36. Try one or two
     pairs at a time, the fastest first, and leave the two slow ones until the step is fixed.
   - These values are already used on the board. Suggested target: never go over the charger's limit. A worst-case peak below 2 A keeps
     the drop under 200 mV even at 100 mohm. Also keep Q1 cool. **1M** makes the gate sensitive to leakage, so use it only with the hot test.
   - Check the chosen pair with a smaller time step. Then run it at lower battery voltages and at hot and cold temperatures.
   - A larger R15 or C5 also slows turn-off, because the gate discharges through R14 and R15. Include that in the choice.
2. **Build the other tests.** Do turning off and staying off when hot first, then staying on, USB, connecting the battery, VSYS dips and LED
   switch-on. Run each new option against a simple case that can be checked by hand.
3. **Show the owner the results and proposed values before changing `design.py`.** R15, C5, R16 and R18 can be changed without
   moving parts if their footprints stay the same (R15, R16, R18 and C5 are all 0402). After a value change:
   - Close KiCad, then run the engine's `build`, `export erc drc netlist pdf bom` and `check`. Run `python tools\netcheck.py` too.
   - Check that nothing moved. **Update the saved test route as well:** changed values do not reach it by themselves.
4. **Write up the results** and tick off the simulation items in [TODO.md](TODO.md).
5. **Start the final routing** once the owner approves the placement and the values are settled. Use the test route's power layout, and
   follow "When routing for real" in [floor-plan.md](floor-plan.md).

## Questions for the owner

1. **Is the placement OK,** including the hole positions and the space between plugs? This was asked several times and is still
   open. Do not run `golden` until it is approved. A 1:1 print would show whether the plugs can be gripped.
2. **Is it OK to keep KiCad's USB-C pads?** They differ slightly from HRO's drawing. They are kept for now, but the owner has not confirmed this.
3. **Which battery pack and fuse (F1)?** Both affect the inrush results. R11 (charge current) and the USB input limit are also open.
4. **Battery polarity: check the real pack before connecting any battery.** There is no reverse-battery protection.

## Good to know

- **nerf_board is a local git repository with no remote** (since 2026-11-28). Two other repositories had uncommitted changes when
  this was saved:
  - `C:\Projects\AI_Design\kicad_builder`: `placement.texts` in `placement.py` and `pcb_build.py`, its check in
    `checks/test_labels.py`, and updates to `docs/board-yaml.md`, `docs/labels.md` and `docs/lessons.md`. `check-all` passed after the code
    changes.
  - `C:\Projects\KiCad\parts`: this project's new parts (Micro-Lock connectors, HRO, JST, Alps, TPS2553, LSM6DS3TR-C and MAX98357A),
    **together with the owner's earlier uncommitted changes** (KEMET A768 and Bourns SRN4018BTA). Before committing, separate
    the two and ask the owner. SnapMagic does not allow sharing its button model by itself. That library has no remote, so keep this in mind
    before publishing it.
- **Close KiCad before building.** If it was open, check whether it saved any changes before replacing its files. The engine refuses to
  build while KiCad's lock files exist. Never delete a lock file while KiCad may be running.
- **Never run `build` once the real board has been routed by hand.** It replaces the board file.
- **`pinmap --apply` changes the firmware pins.** Get the owner's agreement first.
- `tools/route.py` makes test routes on copies. Do not reuse `--tag 4layer`, because it would replace the saved result. The fixed positions
  in `tools/route_kicad.py` match the current placement. If parts move, check with `--prep-only`.
- `tools/route_audit.py <routed.kicad_pcb>` runs extra checks that DRC does not. Use KiCad's Python:
  `& "C:\Program Files\KiCad\10.0\bin\python.exe" -B tools\route_audit.py build\route\4layer\routed.kicad_pcb`
- `tools/netcheck.py` compares KiCad's exported netlist with `design.py`. Run `export netlist` first, then use kicad_builder's Python. Both scripts
  were copied here from a temporary folder and have not been run from here.
- Git Bash prints an error about `~/.bashrc` line 1 each time it starts. That file starts with a UTF-16 byte-order mark. It has not affected
  any work, and it was not changed.
