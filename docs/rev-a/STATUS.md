# Status and where to pick up

> **Revision A (30 x 46 mm), kept as it was on 2026-11-29.** Its files are on the branch `order-files-rev-a`. For the current board, see [STATUS.md](../STATUS.md).

Updated 2026-11-29, after the JLCPCB order files were made. Start here, then use [TODO.md](TODO.md) for the
full list.

## In short

- **The board is now 30 x 46 mm (was 66 mm) and fully routed** (owner's request, 2026-11-29). All 11 connectors are on the back, and
  one M2 hole near the middle replaces two. `pcb/nerf_board.kicad_pcb` has the routing: 0 DRC errors, 0 open
  connections and 0 parity issues. **The owner has not reviewed it yet.**
- **The circuit is the same except for the hole.** H2 was removed, and H1 is now tagged `H_MID`. No other part was renumbered, and **no MCU pin
  changed**. Firmware must still account for the IMU being on the back (below).
- **For the owner to confirm:** the battery and thermistor connectors swapped places, and so did BOOT and RESET. The board and parts
  are about 10.5 mm thick (was about 7.1 mm). LED1's connector is now 3 mm below the antenna edge (was about 19 mm). See
  "For the owner to check" in [floor-plan.md](floor-plan.md).
- **Latch values, agreed by the owner on 2026-11-28:** R15 100k, C5 470 nF, and R14, R16 and R18 10k. The old values let too much
  current through at turn-on, and the board might not have stayed off when hot.
- **Staying off above 65 C is not required** (owner, 2026-11-28).
- **100k pull-downs R39 to R41 are on the LED data lines** (owner, 2026-11-29). The limit on labels that do not fit on the silkscreen
  is 90 (owner, 2026-11-29). Now 61 do not fit.
- **The LED_DATA3 and STATUS_LED pin swap was tried on the 66 mm board and not applied** (see "LED data pin swap"). It has not been tried
  on the 46 mm board.
- **The IMU is the Bosch BMI270 (C2836813),** and only that part is supported (owner, 2026-11-29). Its pins 2 and 3 are left open,
  because Bosch says never to connect them to ground. Its I2C address is 0x68. **It is now on the back, which changes its axis
  directions.** Firmware must load Bosch's 8 KB configuration file after every power-up or soft reset.
- **F1 is a 2.5 A very fast fuse** (Littelfuse 046602.5NRHF, C187599). The owner's rule is to choose it from the most current
  the board can take (2026-11-29). It must open within 5 s at 5 A, the charger's absolute maximum. **It cannot protect the
  chips from every short** (part-selection.md, 3.15).
- **R11 is 3.6k** (C22980), for the owner's 250 mA starting charge rate: 247 mA typical, 219 to 274 mA (part-selection.md,
  3.13).
- **F1 and R11 are now in `pcb/` too.** On the board, only those two parts' values, notes and part numbers changed.
- **The JLCPCB order files are in `pcb/export/jlc/`,** and [ordering.md](ordering.md) has the settings and steps. **Do not pay until
  JLC's placement preview has been checked.** The angles for parts on the back follow a rule that JLC does not document. Ask JLC
  about the rails and the parts at the edges: Standard assembly needs at least 70 x 70 mm, and its terms ask for 2.5 mm from part to edge.
- **`checks.release` is on,** because the owner asked to get the board ready to order (2026-11-29).
- **Next:** the owner's review, the JLC preview, the VSYS dip and LED switch-on simulations, and the questions below.

## The board

| Item | State |
|---|---|
| Size | 30 x 46 mm, plus 6 mm for the antenna. 4 layers, 1.6 mm. 109 parts, 45 of them on the back |
| Schematic | ERC clean. All 334 pins match the design |
| Real board, `pcb/nerf_board.kicad_pcb` | **Routed.** 844 tracks and vias, 0 DRC errors, 0 open connections, 0 parity issues. 4 silkscreen warnings, where the module and USB-C hang over the edge |
| Project checks, with release on | 22 passed, 10 skipped, none failed. Skipped: 6 placement limits that are not set, the golden placement (needs the owner's approval), and 3 optional checks that do not apply |
| Order files, `pcb/export/jlc/` | Gerbers (4 copper layers, 30 x 46 mm), BOM (40 lines) and CPL (103 parts, 45 on the back). The saved copper fills match a fresh refill. Every BOM line was in stock on 2026-11-29 |
| `build/route/compact46/` | The same routed board, with the files it was made from. Not in git |
| Other saved routes (`bmi8`, `4layer`, `pd2`) | **Out of date:** all three are the 66 mm board. Do not use them |

**`build` now refuses to run,** because it would erase the routing. Do not use `--overwrite-copper` on the real board.

Owner decisions on 2026-11-28, still in force:

- USB-C is the HRO TYPE-C-31-M-12, with its front 0.50 mm past the board edge.
- C6, C24 and C25 (3 x 100 uF, CL31A107MQHNNNE) replace the 470 uF capacitor. **Together they give about 135 uF at 4 V, not
  300** (part-selection.md, 3.6).
- Most part numbers are only on the assembly drawing. The connector names are on the back, beside the connectors. BOOT and RESET are now named on the front,
  with the buttons. **+** and **-** beside the battery connector show how the board is wired, **not** the polarity of any
  battery pack. Flipping J2 swapped the marks' positions. `tools/route_audit.py` checks that they line up with its pads.

More detail: [floor-plan.md](floor-plan.md) (placement and routing), [schematic.md](../schematic.md) (the GPIO table, which firmware
must use) and [part-selection.md](../part-selection.md) (parts and the reasons for them).

## Changing a value on the routed board

F1 and R11 were updated this way on 2026-11-29. Never use `build`.

1. Close KiCad. Check whether it saved any changes. On 2026-11-29 it only added schematic-editor defaults to
   `nerf_board.kicad_pro`.
2. Change `design.py`. From `C:\Projects\AI_Design\kicad_builder`, run
   `.venv\Scripts\python.exe -m kicad_builder C:\Projects\AI_Design\nerf_board sync`. It regenerates the schematic and
   copies the part numbers and notes to the board. **It does not copy values.**
3. Set the same Value on the board's part, and change nothing else. Otherwise DRC's parity check gives a
   `footprint_symbol_mismatch` warning. **`check` does not compare values,** so read the DRC report.
4. Run `export erc drc netlist pdf bom jlc`, `check`, `tools\netcheck.py` and `tools\route_audit.py`. If a name or a place
   in the README pictures changed, run `tools\readme_image.py` too.

## The simulations

The code is in `tools/sim/`. It runs on the `ngspice.dll` that comes with KiCad, so there is nothing to install.

| File | What it does |
|---|---|
| `ngspice.py` | Runs ngspice from Python. Copied from the kiln project, which was not changed |
| `power_on.py` | Builds the circuit from `design.py`, and holds the component models, their checks (`selftest()`) and the turn-on test (`inrush()`) |
| `sweep.py` | Runs `inrush()` in all 36 combinations for each R15/C5 pair |
| `latch.py` | The other latch tests: `off` (staying off), `cycle` (on, hold, off), `usb`, `plug` (connecting the battery) and `spread` (inrush over voltage, temperature and tolerance) |

**Models.** They are built from datasheets and are not the makers' SPICE models. The datasheets are in `C:\Projects\AI_Design\datasheets`:
`DMP2035U.pdf`, `BAT54C.pdf`, `2N7002.pdf`, `BQ2407x.pdf`, `TLV757P.pdf` and `CL31A107MQHNNN.pdf`.

- **All 23 checks in `selftest()` pass.** They cover Q1 (including its gate leakage), the BAT54C and the 100 uF capacitor. Most compare a model with the points it
  was built from, so they catch typing mistakes but are not independent evidence. The capacitor check is stronger: it charges the
  model and compares the result with Samsung's curve. The 2N7002, charger and LDO models have no checks.
- **Do not use a SPICE file without reading it.** A file downloaded as "DMP2035U" held a BZX84C3V3T Zener diode. Its address was a guess.
  It was never used. Diodes and Nexperia both refused automated access (HTTP 403), so do not try to get around that. If
  the owner downloads their DMP2035U and BAT54C models by hand, compare them with ours.
- **Fuse resistance:** 23 mohm since 2026-11-29, F1's nominal cold value. Before that it was an assumed 30 mohm. With 23 mohm,
  the final design's 36 combinations, `plug` and `spread` were rerun, with no failed runs. The 36 combinations still peak at 0.61
  to 0.90 A with a largest drop of 89 mV, and 470 nF still uses at most 61 % of the limit in `spread`. The 220 nF peak
  went from 1.97 to 1.98 A. Results that were not rerun used 30 mohm.
- **Assumed, not from datasheets:** 80, 150 or 300 mohm for the pack and its wiring (no pack is chosen yet), and 0.3 uH for
  the battery leads. The charger's protection is measured from its voltage drop but not simulated:
  its output never turns off. The pack's own protection is not modelled.
- **Simplifications:** Q1's gate-drain capacitance is fixed at 190 pF, its lowest value in this range. The 10 uF ceramics have no DC-bias
  loss. Both tend to make the inrush slightly worse. The LDO model leaves out its foldback limit below 1.3 V and its output discharge.

### Old values (R15 10k, C5 22 nF): trigger pressed at 4.2 V and 25 C

| | Typical case | All 36 combinations |
|---|---:|---:|
| Q1 peak current | 8.1 A | **5.1 to 10.6 A** |
| Largest drop from the battery pin to the charger output | 404 mV (limit 250) | **936 mV (limit 200)** |
| Longest time over the limit | 94 us | **253 us** |
| Lowest voltage at the charger's battery pin | 2.75 V | **2.06 V** |
| Time from trigger to 90 % of VSYS | 0.3 ms | 0.2 to 0.5 ms |
| Estimated rise in Q1's junction temperature | 6 C | 7 C at most |

The 36 combinations cover Q1's threshold (3 values), source resistance (3), charger resistance (2) and capacitance (2).
They are all at 4.2 V, 25 C and on battery power. Each worst figure may come from a different combination.

- **What this means:** on battery, the BQ24074 turns its output off for about 60 ms if OUT stays more than 200 to 300 mV below BAT for
  about 250 us (TI SLUS810N, 8.5 and 9.3.4.2). TI gives only a typical time, so a worst case of 250 us leaves no margin. TI also recommends
  no more than 4.5 A from the battery through this charger, and even the lowest Q1 peak is above that (C3 supplies part of it). The low
  battery voltage could also trip a pack's own protection.
- **Cause:** Q1's current rises steeply once its gate drive passes about 1.1 V, and the old 220 us gate timing passed
  that point too quickly.
- **Why these results are believable:** in the typical case, the charge through Q1 (1.029 mC) matches the VSYS capacitors (1.016 mC) plus
  3V3 (0.014 mC) to 0.1 %. An earlier capacitor model gave an 8.07 A peak, against 8.11 A now. All 36 runs finished. In two
  high-current cases, steps from 2 us down to 0.2 us gave the same peak to 0.1 %.

### Choosing R15 and C5

Nominal values, all 36 combinations at 4.2 V and 25 C, no failed runs. R14, R16 and R18 were at their old 100k:

| R15 / C5 | Q1 peak (A) | Largest drop (limit 200 mV in that case) | Longest time over the limit | Trigger to 90 % of VSYS |
|---|---:|---:|---:|---:|
| 10k / 22 nF (old) | 5.10 to 10.62 | 936 mV | 253 us | 0.2 to 0.5 ms |
| 10k / 100 nF | 3.79 to 6.95 | 634 mV | 276 us | 0.5 to 0.9 ms |
| 100k / 22 nF | 2.84 to 4.90 | 458 mV | 279 us | 0.9 to 1.6 ms |
| 10k / 1 uF | 1.52 to 2.48 | 238 mV | 173 us | 2.9 to 5.3 ms |
| 100k / 100 nF | 1.49 to 2.42 | 234 mV | 165 us | 2.9 to 5.4 ms |
| 100k / 220 nF | 0.96 to 1.61 | 157 mV | 0 | 5.8 to 10.7 ms |
| 100k / 330 nF | 0.74 to 1.19 | 117 mV | 0 | 8.3 to 15.5 ms |
| **100k / 470 nF (chosen)** | **0.61 to 0.91** | **90 mV** | **0** | 11.4 to 21.5 ms |
| 100k / 1 uF | 0.44 to 0.58 | 57 mV | 0 | 22.5 to 43.4 ms |
| 1M / 100 nF | 0.42 to 0.56 | 55 mV | 0 | 22.9 to 44.0 ms |

These runs came before the ESP32 load was smoothed (see "Changes to the model"). Afterwards, 10k / 22 nF gave the same result to
the digits shown. 100k / 470 nF gave 0.62 to 0.91 A, and nothing else changed. The other pairs were not rerun.

**The final design** (470 nF, with R14, R16 and R18 at 10k), all 36 combinations: Q1 peaks at 0.61 to 0.90 A, the largest drop is
89 mV and it never goes over the limit.

**Low R15 and C5** (`latch spread`): R15 1 % low, C5 at 0.7 of nominal, and R14, R16 and R18 at 10k. Each pair had 324 runs: the
36 combinations at 3.3, 3.7 and 4.2 V and at -10, 25 and 65 C. None failed or went over the limit. Every highest peak was at
4.2 V and 65 C, with a low-threshold Q1:

| R15 100k and C5 | Highest Q1 peak | Most of the charger limit used | Slowest to 90 % of VSYS |
|---|---:|---:|---:|
| 220 nF | 1.97 A | **96 %** | 11.6 ms |
| 330 nF | 1.61 A | 79 % | 16.8 ms |
| **470 nF** | **1.24 A** | **61 %** | 23.1 ms |
| 1 uF | 0.72 A | 36 % | 46.8 ms |

- **Why 470 nF:** 220 nF passes but leaves almost no room for error in these models. 1 uF has more room, but turns off more slowly.
- **C5 is C92361:** Samsung CL05A474KA5NNNC, 470 nF 25 V X5R, 10 %, 0402. JLC had 124,089 in stock on 2026-11-28, checked live. It is an
  Extended part: JLC's local catalogue showed no Basic 470 nF 0402. **No DC-bias curve was found for it.** There is
  plenty of room: the 220 nF test used 154 nF and still passed (96 %), so C5 could lose about two-thirds of its
  capacitance. That margin includes its tolerance and temperature change.
- **Avoid 1M for R15.** Q1's gate leakage is 0.08 uA typical at 4 V and 25 C, but the maximum is 10 uA at 8 V. Each 1 uA through
  1M takes 1 V from the gate drive.

### Staying off when hot

Method (`latch off`): a DC simulation at 4.2 V with 3V3 held at 0 V, the worst case. "On" means that Q1 passes more than 9.3 uA. That would lift
VSYS to 1.4 V, where the LDO model starts, against the modelled 25 uA idle load. **The limit depends on that load, which was not
checked below 1.4 V.** Less load would make the limit lower. Hand check at 85 C: 1.67 V of gate drive expected, 1.660 V simulated.

"Worst" means a low-threshold Q1, BAT54C leakage at 4/3 of typical, 80 nA in Q2 at 25 C (assumed to double every 10 C) and 1 uA from
TRIG (assumed). The PESD5V0 datasheet, read later, gives 0.1 uA maximum at 25 C. Doubling every 10 C (also assumed), that is 1.6 uA
at 65 C. For the chosen values, that raises the 65 C worst case from 4.18 to 4.31 uA. Each cell shows the gate drive and Q1's current:

| | 25 C | 45 C | 65 C | 85 C |
|---|---:|---:|---:|---:|
| Old values, typical | 22 mV, 0.002 uA | 121 mV, 0.02 uA | 488 mV, **33 uA, ON** | 1660 mV, **fully ON** |
| Old values, worst | 66 mV, 0.7 uA | 206 mV, **18 uA, ON** | 730 mV, **fully ON** | 2418 mV, **fully ON** |
| R16 and R18 10k, worst | 10 mV, 0.25 uA | 30 mV, 0.9 uA | 105 mV, 7.9 uA, off | 347 mV, **1301 uA, ON** |
| **R14, R16 and R18 10k (chosen), worst** | 3 mV, 0.23 uA | 17 mV, 0.7 uA | **68 mV, 4.2 uA, off** | 237 mV, **187 uA, ON** |

- **65 C is the ESP32 module's ambient limit.** With all three at 10k, worst-case diode leakage could be 1.7 times higher at 65 C
  before Q1 passes 9.3 uA (1.1 times with only R16 and R18). The datasheet gives no maximum leakage when hot.
- **The worst case still fails at 85 C,** and at 70 C it is close to the limit (8.2 uA). A typical board stays off at 85 C
  (0.28 uA). **The owner accepts this (2026-11-28):** the board does not have to prevent turn-on at 65 C or above.
- **Optional, not required:** firmware could go into a low-power mode if the board is on and the battery is above 60 C. **The ESP32
  cannot read the battery temperature on this board:** the thermistor is connected only to the charger's TS pin. The ESP32's own sensor or
  the BMI270's would give a board temperature, not the battery's. Reading the battery's would need a hardware change that
  does not disturb the charger's TS input. Low power is not the same as off: Q1 stays on.
- **Cost:** with each at 10k, R14 draws about 0.4 mA while the board is on, R16 while the trigger is pressed and R18 while USB is
  connected. None of them adds a path to ground when the board is off. The footprints stay 0402.

### On, hold and off; USB; connecting the battery

The chosen values passed all three. They used nominal R15 and C5, the typical battery resistance (0.15 ohm), and 100 mA on 3V3.

- **On, hold and off** (`latch cycle`), in four cases: typical at 4.2 V and 25 C, and worst-case leakage at 3.3 V and 25 C, at 4.2 V and 65 C,
  and at 4.2 V and -10 C. With the trigger released, 3V3 stayed at 3.24 V or more and gate drive at 3.07 V or more. After
  `PWR_HOLD` went low, 3V3 fell below 2.7 V in **48 to 102 ms** (1 uF: 100 to 212 ms) and did not come back. VSYS fell
  below 1.4 V in 412 to 495 ms, then more slowly. It was still about 1.35 V after 2.4 s, because the LDO's output discharge is not modelled.
  **With the old values, the 65 C worst case never switched off:** VSYS was still 4.12 V after 2.4 s.
- **USB** (`latch usb`), at 25 C, typical, with the battery at 4.2 and 3.3 V. USB wakes the board with Q1 peaks of 0.77 A and 0.62 A, and
  it never goes over the limit. After USB is removed with `PWR_HOLD` low, it switches off. The old values peak at 8.3 A and go over
  the 200 mV limit for up to 127 us. The charger's start-up is not modelled, USB and removal while the firmware holds the board on was not run,
  and the charger model is simple: at 3.3 V with slow pairs, it feeds the board without help from the battery.
- **Connecting the battery** (`latch plug`), 20 ms, three cases. It does not turn the board on: gate drive stays at or below 24 mV and VSYS
  below 1 mV. That is too short for the gate to settle when hot, so use the stay-off results for that. **With the old values, the 65 C worst case
  turned on.** The battery current peaks at about 17 A with every set of values, because it is charging the ceramic capacitors,
  not going through Q1. It depends on the assumed wiring and leaves out contact resistance. It is at most about 1 % of F1's
  melting I2t, even with a 50 mohm source (part-selection.md, 3.15). **Check it against the pack's protection once a pack is chosen.**

**For the firmware:** turn-off is now slower. If the ESP32 resets from low voltage while Q1 is still partly on, its current drops
and 3V3 can recover. If it then starts and sets `PWR_HOLD` high, the board comes back on. The simulation does not model a reset or a restart.
After a reset, firmware should set `PWR_HOLD` high only if the trigger is pressed or USB is present, or if the reset happened in normal use
(for example a watchdog). **This needs a firmware design that also keeps the board on after a normal reset.** After setting `PWR_HOLD` low,
firmware should keep the load low and not restart.

### Changes to the model

- **Time step:** `inrush()` now uses 2 to 20 us, depending on R15 x C5. For the chosen soft start, smaller steps were not checked.
  For 100k / 220 nF with R14, R16 and R18 at 10k, steps from 20 us down to 1 us changed the peak by 0.1 %. Cycle times did not change
  between 100 us and 20 us.
- **ESP32 inputs:** steps of 1 us or less showed TRIG_SENSE dipping as low as -3.4 V for about 0.2 us when the trigger closes. D2's
  capacitance causes this. The model had no ESP32 pin. It now has the datasheet's 2 pF, plus a clamp diode with assumed values, and
  the dip is about -0.7 V. It did not affect Q1's peak.
- **ESP32 load:** it now ramps in between 2.6 and 2.7 V. As a jump at 2.7 V, it made slow turn-offs hang. The
  10k / 22 nF result did not change.
- **Time over the limit** is now interpolated, so it no longer depends on the step. The worst case changed from 250 to 253 us.
- **Q1's gate leakage** has been added (Fig. 11, with the table's maximum as the worst case).

### LED data pin swap (tried on a copy, 2026-11-29)

Swapping LED_DATA3 (pin 38) and STATUS_LED (pin 31) was tried with the pull-downs fitted and every part in the same place.
The status LED and its resistor had to be held there: if they moved with their pin, there was no room for TP3. Each version
was routed four times with the same settings:

| | Present pins | Swapped |
|---|---:|---:|
| Complete routes | **2 of 4** | **0 of 4** |
| Connections left open in each run | 0, 0, 1, 2 | 1, 5, 1, 3 |
| LED_DATA3 track length in the first three runs | 43 to 46 mm | 33 to 34 mm |
| MCU escape crossings | 10 | 15 |
| All signal crossings | 141 | 144 |
| Pin map score (lower is better) | 41.7 | 44.5 |

Four runs each is a small sample, but the crossing counts and the pin map score are worse too. The pins stay as they are.

### Not done yet

| Test | State |
|---|---|
| VSYS dip under a sudden load, now that bulk capacitance is lower | Not built. `bulk="470u"` gives the old capacitor for comparison. It has never been run |
| LED switch-on into C20 and the LED strips | Not built. The TPS2553 has no model |
| USB connected and removed while `PWR_HOLD` is high | Not run |
| ESP32 reset during turn-off | Not modelled (see "For the firmware") |
| Charts | None made. Use the dataviz skill. Node.js is not installed, so its colour checker cannot run |

## Next steps

1. **Build the VSYS dip and LED switch-on tests.** Check each one against a simple case worked out by hand. To rerun the existing
   tests, in PowerShell from `C:\Projects\AI_Design\nerf_board`:

   ```powershell
   C:\Projects\AI_Design\kicad_builder\.venv\Scripts\python.exe -B -m tools.sim.sweep 100k/470nF
   C:\Projects\AI_Design\kicad_builder\.venv\Scripts\python.exe -B -m tools.sim.latch off cycle usb plug spread
   ```

   `spread` takes a few minutes. ngspice can hang without giving an error, so run the tests with a time limit.
   Anything a test does not set comes from `design.py`. `latch.py` keeps the old values as `OLD`, for comparison. `sweep` changes
   only R15 and C5, so `sweep 10k/22nF` now uses 10k for R14, R16 and R18, not the old 100k.
2. **If a value changes again:** do not run `build`, because it would erase the routing. Follow "Changing a value on the routed board", and try it on a copy
   first. Then run `export erc drc netlist pdf bom`, `check` and `python tools\netcheck.py`.
3. **Write up the results** and tick off the simulation items in [TODO.md](TODO.md).
4. **Review the routed board** in KiCad, then go through "Still open in the routing" in [floor-plan.md](floor-plan.md).

## Questions for the owner

1. **Is the new layout OK,** including the two swaps, the hole, the thickness, LED1's distance from the antenna and the space
   between plugs? Do not run `golden` until it is approved. A 1:1 print would show whether the plugs can be gripped.
2. **Is it OK to keep KiCad's USB-C pads?** They differ slightly from HRO's drawing. They are kept for now, but the owner has not confirmed this.
3. **Which battery pack?** Check it against F1, R11 and the charge timer (part-selection.md, 3.13 and 3.15). The USB input limit
   is also open.

**Battery polarity:** checked by the owner against SparkFun and Adafruit batteries (2026-11-29). There is no reverse-battery
protection, so check any other pack with a meter.

## Good to know

- **nerf_board is on GitHub, and the repository is public** (checked 2026-11-29). Never commit anything private. Never add
  SnapMagic's button model (`SKRTLAE010.step`), because SnapMagic does not allow sharing it by itself.
- **`C:\Projects\AI_Design\kicad_builder` and `C:\Projects\KiCad\parts` have no remote.** This board needs both. Their
  changes for this board were committed locally on 2026-11-29, on the branches `profile-pin-functions` and
  `xt60-usbc-models`. The parts library has SnapMagic's model, and the licences of some other 3D models are not recorded,
  so **do not publish it before sorting that out.**
- **Close KiCad before building.** If it was open, check whether it saved any changes before replacing its files. The engine refuses to
  build while KiCad's lock files exist. Never delete a lock file while KiCad may be running.
- **Never run `build` on the routed board.** It replaces the board file. It refuses to run unless given `--overwrite-copper`.
- **`pinmap --apply` changes the firmware pins.** Get the owner's agreement first.
- `tools/route.py` makes test routes on copies. Use `--maze 96` for the router that completed this board (`tools/maze.py`). It needs an
  unrouted board (floor-plan.md, "Routing"). Do not reuse `--tag compact46`, because that would replace the saved result. The fixed positions
  in `tools/route_kicad.py` match the current placement. If parts move, check with `--prep-only`.
- `tools/route_audit.py <routed.kicad_pcb>` runs extra checks that DRC does not. Use KiCad's Python:
  `& "C:\Program Files\KiCad\10.0\bin\python.exe" -B tools\route_audit.py pcb\nerf_board.kicad_pcb`
- `tools/netcheck.py` compares KiCad's exported netlist with `design.py`. Run `export netlist` first, then use kicad_builder's Python. Both scripts
  were run from here on 2026-11-29.
- Git Bash prints an error about `~/.bashrc` line 1 each time it starts. That file starts with a UTF-16 byte-order mark. It has not affected
  any work, and it was not changed.
