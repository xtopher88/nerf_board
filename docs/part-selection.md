# Part selection: JLCPCB sourcing

> **This was written for revision A.** Revision B, the small board, uses different LED, battery connector, button, fuse and ESD parts
> and fits the board thermistor: see [rev-b.md](rev-b.md). Sections on those parts do not describe revision B. Links to the floor
> plan and the to-do list now lead to revision B's. Revision A's are in [rev-a/](rev-a/).

Stock and prices are live JLCPCB API values from 2026-11-28 (USD, smallest quantity break). Check them again before
ordering: the local catalogue, one day old, showed 160 of the first IMU choice when the live count was 24,978.

These are proposals. A part is chosen when `design.py` carries its `lcsc=`.

**"README" in this document means the original one,** now [original-concept.md](original-concept.md).

**Decided 2026-11-28 (owner):** ESP32-S3-WROOM-1-N16R8; WS2812B-V6 LEDs, with power that can be switched fully off on low
battery; no buck-boost, so 3V3 comes from an LDO; IMU in v1; no microSD; DMP2035U latch FET; JST PH 2-pin battery
connector, with no reverse-battery protection; a 2-pin Micro-Lock Plus thermistor connector in parallel with the optional
board NTC; Micro-Lock Plus for the LEDs, speaker and switches; charge current set by a resistor, for a 2 to 4 hour
charge (250 mA to start with, 2026-11-29); a sensible antenna layout for 2 to 4 ft of range; right-angle bootloader buttons. The board edges decide the
placement: see [floor-plan.md](floor-plan.md). The schematic is drawn ([schematic.md](schematic.md)), and open items
are in [TODO.md](TODO.md).

**Status**

| Word | Meaning |
|---|---|
| Keep | The README part is in stock and suits the circuit |
| Replace | The README part is in stock but does not suit the circuit |
| Upgrade | The README part works; this one is better |
| New | The README names no exact part |

**Type:** B = JLC basic, E = extended.

## 1. Summary

- Every IC in the README is in stock at JLC. None lacks an equivalent.
- **One part must be replaced:** the SN74AHCT1G125 level shifter (section 3.1).
- **One circuit fault must be fixed:** with JP1 fitted, the board cannot stay off (section 3.2).
- **Not available as parts JLC can fit:** the LiPo cell, LED strip, cable harnesses, speaker and trigger switch
  (section 4).
- **JP1 must be closed for the bootloader buttons to work** (section 3.14), so the JP1 fault has to be fixed first.
- **Loading fees:** the proposed v1 board has 18 different extended parts. At $3.07 each on Economic assembly, that is
  up to **$55.26 per order**. Any that JLC classes as Preferred Extended are free, but the API does not show which.
  Standard assembly charges $1.53 for every different part, basic parts included, and has different setup costs.
- **Part cost:** those extended parts cost about $17.11 per board, with three LED outputs. The optional board NTC and
  the external thermistor are not fitted by JLC, so they are not included.

## 2. Parts JLC stocks

### Core ICs and semiconductors

| Function | Proposed part | LCSC | Type | Stock | Price | Status |
|---|---|---|---|---:|---:|---|
| MCU module | ESP32-S3-WROOM-1-N16R8 | C2913202 | E | 29,310 | 5.31 | Keep; has an on-board PCB antenna (3.9) |
| Charger | BQ24074RGTR | C54313 | E | 1,672 | 2.17 | Keep; lowest stock of the core parts (3.3) |
| 3V3 LDO, 1 A | TLV75733PDBVR | C485517 | E | 30,066 | 0.20 | Replaces the buck-boost (3.5) |
| 3V3 LDO, 500 mA | TLV75533PDBVR | C404027 | E | 62,977 | 0.12 | Alternative; no margin over the module's 500 mA supply requirement |
| IMU | Bosch BMI270 | C2836813 | E | 16,614 | 2.39 | Owner, 2026-11-29 (live that day). Replaces the README's LSM6DS3TR-C. Bosch's page gives no lifecycle status. Checked against BST-BMI270-DS000-08 |
| Latch P-FET | DMP2035U-7 | C110499 | E | 218,682 | 0.13 | Chosen (3.4) |
| Latch N-FET | 2N7002 | C8545 | B | 5,600,180 | 0.02 | Keep |
| Steering diodes, 2 per board | BAT54C,215 (Nexperia) | C37704 | E | 383,543 | 0.01 | Keep; the second one fixes 3.2 |
| Audio amplifier | MAX98357AETE+T | C910544 | E | 19,803 | 1.25 | Keep |
| LED level shifter, 3 per board | SN74LV1T125DBVR | C473338 | E | 84,157 | 0.16 | **Replace** (3.1) |
| LED power switch, 1 shared by all outputs | TPS2553DBVR | C55266 | E | 39,102 | 0.54 | New (3.11) |
| ESD on wires leaving the board, 8 per board | PESD5V0S1BA (TECH PUBLIC) | C2827694 | E | 873,031 | 0.04 | New; check its clamping voltage, leakage and capacitance |
| Board NTC, 10 k, B3950, 1 %, 0603, **not fitted (DNP)** | Sunlord SDNT1608X103F3950FTF | C279936 | E | 80,767 | 0.02 | New; fit by hand instead of an external thermistor (3.12) |
| USB ESD | USBLC6-2SC6 (ST) | C7519 | E | 47,315 | 0.15 | Keep |

The README expects 1 to 1.5 W into 4 ohm at LiPo voltage. The MAX98357A datasheet gives no 4 ohm figure at 3.7 V. Its
nearest figures at 10 % THD+N are 0.93 W into 8 ohm at 3.7 V, and 3.2 W into 4 ohm at 5 V. Measure it on the prototype.

### Passives

| Function | Proposed part | LCSC | Type | Stock | Price | Note |
|---|---|---|---|---:|---:|---|
| VSYS bulk, 3 x 100 uF 6.3 V X5R, 1206 | Samsung CL31A107MQHNNNE (also C20) | C15008 | B | 2,000,918 | 0.09 each | Owner, 2026-11-28, replacing the 470 uF polymer. **About 135 uF in all at 4 V** (3.6) |
| 3V3 bulk at the module, 22 uF 25 V 0805 | CL21A226MAQNNNE | C45783 | B | 4,302,691 | 0.09 | Check the LDO's output capacitor limits |
| 10 uF 10 V 0603, LDO input and amplifier | CL10A106KP8NNNC | C19702 | B | 12,588,483 | 0.01 | |
| 1 uF 25 V 0402 | CL05A105KA5NQNC | C52923 | B | 10,794,428 | <0.01 | EN reset delay |
| 100 nF 16 V 0402 | CL05B104KO5NNNC | C1525 | B | 27,687,919 | <0.01 | |
| 470 nF 25 V X5R 0402 (C5, soft start) | Samsung CL05A474KA5NNNC | C92361 | E | 124,089 | 0.02 | Replaces 22 nF (simulated, STATUS.md). JLC's local catalogue showed no Basic 470 nF 0402 |
| 1 M, 100 k, 10 k, 5.1 k, 330 R, 0402 1 % | UNI-ROYAL | C26083, C25741, C25744, C25905, C25104 | B | over 1.9 M each | <0.01 | |
| LED switch R_ILIM, 24 k 1 %, 0603 | UNI-ROYAL | C23352 | B | 605,579 | <0.01 | 1.00 to 1.16 A limit (TI's equations, resistor tolerance not included) |
| R_ISET, 3.6 k 1 %, 0603 | UNI-ROYAL 0603WAF3601T5E | C22980 | B | 394,976 | <0.01 | About 250 mA charge (3.13). Stock on 2026-11-29 |
| Battery fuse F1, 2.5 A 32 V very fast, 1206 | Littelfuse 046602.5NRHF | C187599 | E | 1,595 | 0.08 | Must open within 5 s at 5 A (3.15). Stock on 2026-11-29 |
| R_TMR, 56 k 1 %, 0603 | UNI-ROYAL | C23206 | B | 555,873 | <0.01 | Charge safety timer (3.13) |
| Thermistor connector link, 0 ohm, 0603 | UNI-ROYAL | C21189 | B | 14,087,901 | <0.01 | Remove it before fitting the board NTC (3.12) |

The charger's R_ILIM depends on the USB input current limit, which is not decided yet.

### Connectors, switches and indicator

| Function | Proposed part | LCSC | Type | Stock | Price |
|---|---|---|---|---:|---:|
| USB-C, 16-pin | HRO TYPE-C-31-M-12 | C165948 | E | 390,938 | 0.19 |
| Speaker, thermistor and four switches, 6 per board: Micro-Lock Plus 1.25 mm, 2-pin | Molex 505567-0271 | C5197296 | E | 20,302 | 0.38 |
| LED output, 3 per board: 3-pin | Molex 505567-0371 | C3015240 | E | 22,706 | 0.33 |
| Battery: JST PH 2.0 mm, 2-pin, right-angle, SMT | JST S2B-PH-SM4-TB | C295747 | E | 11,560 | 0.20 |
| BOOT and RESET, 2 per board, right-angle | Alps SKRTLAE010 | C110293 | E | 62,986 | 0.14 |
| Status LED, red 0603 | KT-0603R | C2286 | B | 8,375,462 | 0.01 |

The Micro-Lock Plus headers are right-angle, surface-mount and tin-plated. Section 3.10 covers these and the battery
connector: pinouts, current limits and mating parts.

### Options

| Function | Part | LCSC | Type | Stock | Price | Note |
|---|---|---|---|---:|---:|---|
| Cell protection IC | DW01A (PUOLOP) | C351410 | E | 79,583 | 0.05 | One of several makers with different limits |
| Cell protection FETs | FS8205A (TECH PUBLIC, SOT-23-6) | C2830320 | E | 156,742 | 0.05 | Fortune's TSSOP-8 parts showed no stock in the local catalogue. Check the pinout |
| LEDs for a daughterboard, 2 x 2 mm | WS2812B-2020-V6 | C52917434 | E | 624,500 | 0.09 | See 3.7 |
| LEDs for a daughterboard, 5 x 5 mm | WS2812B-V6 | C52917433 | E | 149,301 | 0.09 | See 3.7 |

The protection IC and its FETs would add two more loading
fees, up to $6.14. An LED daughterboard would be a separate board.

## 3. Findings that change the design

### 3.1 The level shifter is out of specification on battery

The SN74AHCT1G125 needs a 4.5 to 5.5 V supply. VSYS is about 3.0 to 4.2 V on battery, and 4.3 to 4.5 V before latch
losses on USB, so it never reliably reaches 4.5 V.

The **SN74LV1T125DBVR** works from 1.6 to 5.5 V. It needs a 2.02 V input high even at 4.5 to 5.0 V (25 C), so a 3.3 V
signal is enough. It is also SOT-23-5; compare the pinouts before reusing the symbol. KiCad has a symbol for the related
SN74LV1T34DBVR (C100024, 20,128 in stock, $0.37).

### 3.2 With JP1 fitted, the board cannot stay off

PGOOD drives both D3 and a GPIO that is pulled up to 3V3. When the board is off with no USB, 3V3 is at 0 V and PGOOD is
high-impedance. Current then flows from CHG_OUT through R1, PG_N, D3 and the GPIO pull-up into the dead 3V3 rail. This
pulls the gate low and turns Q1 back on. From a 4.2 V battery, taking 0.3 V across D3:

| GPIO pull-up | PG_N | Q1 V_GS |
|---|---|---|
| 10 k | about 0.65 V | about -3.5 V (on) |
| 100 k | about 2.25 V | about -1.95 V (on) |

R3 already prevents the same problem on the trigger. **Proposed fix:** do the same for PGOOD with a second BAT54C:

- common cathode to PGOOD, with a 100 k pull-up from PGOOD to CHG_OUT (PGOOD is rated to 7 V)
- one anode through JP1 to PG_N, replacing D3
- the other anode to the GPIO, which keeps its pull-up to 3V3

Simulate this before layout. Check the CHG pull-up and every other signal that crosses from the always-on side to 3V3.

### 3.3 Charger: the BQ24074 has no SYSOFF pin

| | BQ24074 | BQ24075 |
|---|---|---|
| Pin 15 | ITERM | SYSOFF |
| OUT on USB | 4.4 V (4.5 V max) | 5.5 V regulation target (5.6 V max); follows USB less dropout below that |
| Input over-voltage cut-off | 10.5 V | 6.6 V |
| Stock / price | 1,672 / $2.17 | 10,392 / $1.06 (C15464) |

- **Keep the BQ24074.** It limits VSYS to 4.5 V. The BQ24075's 5.6 V maximum OUT is above the 5.5 V recommended limit of
  the LDO and MAX98357A if the USB supply runs high.
- The README's SYSOFF latch idea would need the BQ24075. That part is the fallback if stock runs out, but it changes
  pin 15 and VSYS, so it is not a drop-in.
- **Correct the README:** K_ILIM is 1610 A-ohm typical from 500 mA to 1.5 A, and 1525 from 200 to 500 mA, not 1550.
  K_ISET = 890 is right.

### 3.4 Latch P-FET losses

Maximum R_DS(on) at V_GS = -2.5 V and 25 C, with the loss at the README's 2 A peak:

| Part | R_DS(on) max | Drop at 2 A | Heat at 2 A |
|---|---:|---:|---:|
| AO3401A (basic) | 85 mohm | 170 mV | 340 mW |
| AO3415A (C133233, extended) | 53 mohm | 106 mV | 212 mW |
| **DMP2035U-7 (extended)** | **45 mohm** | **90 mV** | **180 mW** |

All three come in SOT-23. **The DMP2035U-7 is chosen.** Its +/-8 V gate limit is enough for a 4.5 V CHG_OUT. Confirm its
pinout. With the LEDs powered separately (3.11), it carries about 1.5 A instead of 2 A: 68 mV and about 0.1 W.

### 3.5 An LDO instead of the buck-boost

A 3V3 regulator is still needed: a full cell is 4.2 V and the module's limit is 3.6 V. An LDO works here because the
LEDs need more voltage than it does:

| Load on VSYS | Lowest VSYS |
|---|---:|
| WS2812B-V6 | 3.30 V |
| ESP32-S3 module through the LDO at 500 mA (3.0 V plus 238 mV dropout) | 3.24 V |
| ESP32-S3 module through the LDO at 355 mA (3.0 V plus 169 mV dropout) | 3.17 V |

The TLV75733PDBVR drops at most 475 mV at 1 A (T_J up to 125 C). TI says dropout scales with current, which gives the
figures above. Below about 3.5 V, 3V3 can follow VSYS down, which the module allows to 3.0 V. A buck-boost would only
help below the voltage where the LEDs are already out of range.

- **Choose the 1 A part.** Espressif asks for a supply that can deliver at least 500 mA, and the IMU
  shares 3V3.
- **Heat:** 150 mA from a 4.5 V VSYS is about 0.18 W, or an 18 C rise at 101 C/W. That is TI's figure for a JEDEC test
  board. Sustained Wi-Fi needs a separate check.
- **Noise:** once the LDO is in dropout, LED and amplifier dips reach 3V3. Keep the 3V3 capacitors at the module and
  measure the worst-case burst.
- **No basic part suits:** the basic AMS1117-3.3 drops 1.1 V at 800 mA, and the XC6206 supplies only 200 mA.

**Raise the battery cutoffs.** With the LED power path in 3.11, the LEDs no longer share the charger and latch FET with
the rest of the board. These estimates are at the board's battery sense point, after the connector:

| Load | Drop after the sense point | Sense voltage needed under load |
|---|---:|---:|
| LEDs, 0.5 A in total | 68 mV (135 mohm switch, maximum over temperature) | 3.37 V |
| LEDs, 1.0 A in total | 135 mV | 3.44 V |
| Module and audio, 1.5 A from VSYS | 218 mV (100 mohm charger, 45 mohm FET) | 3.46 V |

- **LED cable drop comes on top.** 26 AWG wire is about 0.13 ohm per metre, each way. A 1 m lead loses about 0.13 V at
  0.5 A, or 0.27 V at 1.0 A.
- **The battery connector drops up to another 40 mV at 2 A** before the sense point (two contacts at JST's 10 mohm
  initial maximum). Pack wiring and the cell's own resistance come on top of that.

Starting points to tune on the prototype, using the ADC reading under load:

- below 3.7 V, limit LED brightness and volume
- below 3.5 V, turn off the LED power switch, which removes all LED power, and keep the volume limited
- at 3.4 V, play the shutdown sound at low volume and turn off

These replace the README's shutdown at 3.30 V resting or 3.1 V under load. Long LED leads need a higher first threshold.

### 3.6 Turn-on inrush and peak load can trip the charger

TI recommends up to 4.5 A of battery discharge through the BQ24074. But on battery, it also treats a BAT-to-OUT drop of
200 to 300 mV as an overload, with a 250 us deglitch and a 60 ms recovery time. The drop is 50 mV typical and 100 mV
maximum at 1 A. Scaled up, that puts the trip at about 5 A typical, but only **2 A in the worst case**.

- **Peak load:** feeding the LEDs straight from the battery (3.11) takes their current out of this path. The planned 1.5 A
  VSYS limit drops at most 150 mV in the charger, 50 mV below the lowest trip point.
- **Inrush:** charging the three 100 uF capacitors to 4.2 V takes about 0.95 mC (from the curve below). The 470 uF capacitor
  took about 2 mC. Keeping it to 1 A takes at least 1 ms, before the load is added. The README's 220 us gate
  time constant does not show that inrush stays that low. Simulate it, and size R15 and C5 from the result. Include the 10 uF
  capacitors on VSYS.

**The ceramic capacitors lose more than half their value at VSYS voltages.** These are typical values, read from the DC-bias
curve in Samsung's datasheet for CL31A107MQHNNN (120 Hz, 0.5 Vrms). They do not include the +/-20 % tolerance:

| VSYS | Change | Each | All three |
|---|---:|---:|---:|
| 3.5 V | about -47 % | 53 uF | 160 uF |
| 4.0 V | about -55 % | 45 uF | 135 uF |
| 4.2 V | about -57 % | 43 uF | 130 uF |

- **Less stored charge than 470 uF:** VSYS will dip more in the first moments of a sudden load, such as a loud sound. With 1 A
  from the capacitors alone, 135 uF drops about 0.37 V in 50 us, and 470 uF drops about 0.11 V. In practice the battery
  supplies much of that current, so measure the dip at full volume with a low battery.
- **Lower resistance:** a few milliohms, against 20 for the polymer, so better at high frequency.
- Keep them after Q1. Before it, the battery would feed their leakage even when the board is off.
- C20 (`C_VLED`) is the same part, so its 100 uF is also only about 45 uF at 4 V.

### 3.7 LED supply range

| LED | Supply | Input high |
|---|---|---|
| SK6812 (OPSCO, C5378720) | 3.7 to 5.5 V | 0.65 VDD |
| WS2812B-V6 (C52917433) and 2020-V6 | 3.3 to 5.3 V | 0.55 VDD |

Input-high limits are specified at a 5 V supply. The WS2812B-V6 sheet gives its supply range under absolute maximum
ratings.

- SK6812 is out of range for the lower part of the battery's discharge.
- **WS2812B-V6 is chosen.** Dim it, then turn it off, as the battery falls (3.5).
- **Check that a strip really uses V6 LEDs.** A quick search found no strip sold as V6, and other versions can need more
  voltage. Get written confirmation from the seller, or have JLC make small LED boards from C52917433 or C52917434.
- **Keep the level shifters.** The module guarantees 2.64 V for a high output at 3.3 V. With LED power now at most 4.23 V,
  V6 LEDs need 2.33 V (0.55 VDD). They would need 2.54 V if a search summary of a Worldsemi change notice, which gives
  0.6 VDD, is right; the notice itself has not been read. That leaves only 0.1 V, and the shifters also drive the cables.

### 3.8 Off current

| Source | Current |
|---|---|
| BQ24074, battery only | 4.3 uA typical, 6.5 uA maximum (T_J = 85 C) |
| 1 M / 1 M divider | 2.1 uA; up to about 4 uA if the unpowered ADC pin clamps it (estimate, to be measured) |
| TPS2553 LED switch, off | 0.1 uA typical, 1 uA maximum |
| DW01A, if fitted | 3 uA (JLC listing) |

Without the DW01A, the total is about 6.5 to 8.4 uA using typical currents, and 9.6 to 11.5 uA using maximums. **The
10 uA target is met typically, but not always in the worst case.** FET, diode and ESD leakage add more. Even 11.5 uA would
take about 10 years to drain 1000 mAh, so a 15 uA target is reasonable; the cell's own self-discharge is likely to matter
more. A switched
divider would remove the divider current and avoid feeding the unpowered ADC pin. A cell with its own protection has
its own current draw, which also counts towards shelf life.

### 3.9 The module already has an antenna

- **ESP32-S3-WROOM-1-N16R8 (C2913202):** on-board PCB antenna, 18 x 25.5 mm. Nothing else to buy.
- **ESP32-S3-WROOM-1U-N16R8 (C3013946):** connector for an external antenna, 18 x 19.2 mm. Only worth using if the
  blaster's shell or battery blocks the on-board antenna.

Both have 16 MB of flash and 8 MB of PSRAM. Use the WROOM-1, with its antenna at a board edge and Espressif's keep-out
around it. Keep the battery, speaker magnet and wiring away from that end. The N16R8 is rated to 65 C ambient.

**Range needed: 2 to 4 ft.** Free-space loss at 2.44 GHz is only about 36 dB at 2 ft and 42 dB at 4 ft. Sending at 0 dBm, a
phone would receive about -42 dBm at 4 ft, before losses in the antennas, shell and body. Typical BLE receivers work down
to about -90 dBm. That leaves room for some antenna loss, so:

| Rule | Requirement |
|---|---|
| Module at a board edge, with the antenna past the edge ([floor-plan.md](floor-plan.md)) | Must have |
| No copper, traces or parts in Espressif's antenna keep-out, on either layer | Must have |
| No cell, foil, speaker magnet or metal over or under the antenna | Must have |
| 15 mm clear around the antenna in all directions, as Espressif recommends | Aim for it. Less is acceptable if the range test passes |
| Range test in the finished prop | Connects and stays connected at 8 to 10 ft, with a hand or body in the way. That leaves margin over 4 ft |

Start with a low BLE transmit power, such as 0 dBm, and leave Wi-Fi off when it is not needed. That also lowers the 3V3
current peaks. Before selling the product, check that the layout meets the conditions of the module's FCC grant.

### 3.10 Connectors

**Battery: JST PH 2.0 mm, 2-pin, right-angle, SMT (S2B-PH-SM4-TB, C295747).** Common 1S LiPo packs use this plug, and
KiCad has the footprint. Being surface-mount, it has no pins through the board. It does not lock.

- **Current:** JST rates PH at **2 A with 24 AWG wire**, the thickest it takes. Contact resistance is 10 mohm maximum when
  new. Thinner wire may carry less, so check the pack's wire and its supplier's rating. **2.0 A is now the battery limit
  for the whole board.**
- **Pack polarity varies between suppliers, and there is no reverse-battery protection (owner's decision).** The same plug
  can be wired either way round, and a reversed pack can damage the board. The charger's BAT pin is rated to only -0.3 V.
  **The schematic uses SparkFun's polarity (KiCad pad 1 = +). The owner checked it against SparkFun and Adafruit batteries on 2026-11-29.** Print large **+** and **-** marks beside the connector,
  and say in the manual to check every pack with a meter first.
- **The battery plug is a different family from Micro-Lock Plus,** so its live contacts should not fit the other
  connectors. Check that on samples.

**LEDs, speaker, thermistor and switches: Molex Micro-Lock Plus, 1.25 mm**

Micro-Lock Plus has a positive lock, and JLC stocks it. The series is rated for 50 V and **30 mating cycles**.

**Current:** JLC's header listings and the ready-made cable listings give 1.5 A per contact. Molex's series sheet gives
3.6 A for 2 circuits and 2.4 A for 8 circuits, with 26 AWG wire. **Design to 1.5 A** until the exact header, terminal and
wire have been checked against Molex's specification.

| Connector | Pins | Pinout (proposed) |
|---|---:|---|
| Speaker | 2 | OUT+, OUT- |
| Thermistor | 2 | TS, GND |
| LED outputs, 3 identical | 3 | Switched LED power, DATA, GND |
| Switch inputs, 4 separate: TRIGGER, MODE, AUX1, AUX2 | 2 each | Signal, GND |

- **Each switch has its own signal and ground wires.** They can run as a pair to the switch, which makes wiring and
  replacement easier. Leave unused inputs unplugged.
- **The speaker, thermistor and all four switches share the same 2-pin plug,** so one part number covers them all. Plug
  mix-ups are accepted (owner, 2026-11-28), because each board is wired once, tested and left alone.
- **The three LED outputs are interchangeable,** so swapping their plugs only swaps the effects.
- **ESD protection** is fitted on the four switch inputs, three LED data lines and the thermistor line, because those
  wires leave the board. LED power and the battery still need a check.

Mating parts at JLC, supplied loose (stock is live unless marked):

| Part | LCSC | Stock |
|---|---|---:|
| Housing, 2-pin, 505565-0201 | C505365 | 48,523 |
| Housing, 3-pin, 505565-0301 | C3267750 | 3,580 |
| Crimp terminal, 26 to 30 AWG, tin, 505431-1000 | C385112 | 52,557 |

**Ready-made cables are the easier option for hobbyists.** Molex's 45111 series has a plug at both ends and 26 AWG wire.
Cut in half, one cable makes two leads. Check that the 2- and 3-pin versions are in stock
and that their plugs fit these headers.

### 3.11 Three LED outputs with one switched supply

**Three outputs are worth having.** They suit separate zones, such as the muzzle, the body or ammo display, and the
costume. Each zone gets its own effects and shorter leads. The ESP32-S3's RMT peripheral has four transmit channels,
enough to give each output its own. More outputs do not add battery current: all three share the same limit.

**Requirement (owner):** LED power must have its own FET switch or come after the main soft-power FET, so it can be turned
fully off on low battery. **Proposed:** its own switch.

```
Battery connector --+-- BQ24074 -- Q1 latch -- VSYS: LDO, audio
                    |
                    +-- TPS2553 --+-- LED1 power
                        (VLED)    +-- LED2 power
                                  +-- LED3 power
                                  +-- the three LED level shifters
```

The TPS2553 contains a FET and limits the current. How it meets the requirement:

| Situation | LED power |
|---|---|
| Low battery (3.5 V under load) | Firmware turns the switch off. The rest of the board keeps running until 3.4 V |
| Board switched off | Off. The MCU is unpowered, and a 10 k pull-down holds the switch's enable low |
| MCU reset, including by its watchdog | Off. The enable pin floats and the pull-down holds it low. Firmware must enable the watchdog |

When off, the switch draws 0.1 uA typically (1 uA maximum) from the battery.

- **Why one switch, not three:** PH's 2 A limit leaves only about 1 A for all the LEDs. A single 24 k limit caps their
  total at 1.00 to 1.16 A **in hardware**. Three switches could pass over 3 A in total. One also saves about $1.08 and two
  enable pins. The catch is that a short on one lead turns all the LEDs off, and the firmware cannot tell which lead it is.
- **Why not after Q1:** LED current would then also go through the charger and Q1. At 2 A, that could reach the charger's
  worst-case trip point (3.6). It would also drop up to another 290 mV, so the LEDs would reach 3.3 V at a higher battery
  voltage. The catch with the direct supply is that the LEDs cannot run from USB (see below).
- **Control:** one enable GPIO, and one FAULT GPIO pulled up to 3V3. On a fault, firmware turns the LEDs off and reports it.
- **Level shifters:** all three run from VLED, so data and LED power go off together. Their inputs accept 0 to 5.5 V at any
  supply voltage. Confirm in the datasheet that they can be driven while unpowered, and hold DATA low before turning VLED
  off.
- **VLED capacitors:** the switch isolates these from the battery when off and limits their inrush. Size them with the
  soft-start simulation.
- **Extra GPIOs:** three (DATA3, LED enable and LED FAULT). Their pins are in [schematic.md](schematic.md). Do not use GPIO35 to 37, which the
  N16R8's PSRAM uses.

This changes the README's non-goal of "Switched LED power".

**Power budget, from the 2.0 A battery limit:**

| Situation | Allowed for the module and audio | All LEDs together | LEDs at full white |
|---|---:|---:|---:|
| Loud audio | 1.5 A | 0.5 A | 13 |
| Quiet or no audio | 1.0 A | 1.0 A | 27 |

- A V6 LED takes about 36 mA at full white (3 x 12 mA). **The counts are totals across all three outputs.** More can be
  fitted if firmware limits the brightness. One output can use the whole LED budget.
- These allowances are cautious. If the prototype's measured peaks are lower, the LEDs can have more when audio is loud.
  The switch still caps them at about 1 A.
- **Firmware must enforce the total.** It knows the LED count and the colours being sent, so it can estimate the current
  and dim all outputs together, especially during loud audio. Make the limit a setting, so users can lower it.
- **Hardware does not cap the whole board.** The LED limit (1.16 A) plus 1.5 A on VSYS is 2.7 A, which is over PH's rating.
  Add a fuse at the battery connector, now chosen: F1, 2.5 A (3.15). The pack's
  protection is a backup.
- **Packs must supply 2 A continuously,** for example 1000 mAh at 2C or 2000 mAh at 1C. Their protection must not trip on
  normal peaks. Smaller packs need a lower firmware limit.

**While charging,** LED current flows from the charger's BAT node. The charger may then not see the battery current fall
to its end-of-charge level (about 10 % of the charge current by default), and its safety timer (3.13) may expire. Keep VLED
off on USB, and show charging on the on-board status LED. Keep it off with no battery fitted too.

### 3.12 Battery temperature: thermistor connector or board NTC

The BQ24074's TS pin pauses charging when the cell is too hot or too cold. It works even when the MCU is off. It only
protects **charging**: it does not stop the LEDs or audio from discharging a hot cell.

As requested, the 2-pin thermistor connector is wired **in parallel** with the optional board NTC, between TS and GND:

```
TS --+-- 0 ohm link -- thermistor connector -- GND
     |
     +-- board NTC (not fitted) -- GND
```

**Wired in parallel, but use only one 10 k NTC at a time:**

| Setup | 0 ohm link | Board NTC | Thermistor connector |
|---|---|---|---|
| **External thermistor taped to the cell (as built)** | Fitted | Not fitted (`dnp=True` in `design.py`) | Plugged in |
| Board stuck to the cell | **Remove it first** | Fit by hand | Disconnected by removing the link |

- **Why never both:** two 10 k NTCs in parallel read as hotter than they are. Charging would be allowed down to about
  **-9 to -14 C**, which can damage a LiPo and make it unsafe. It would also stop at about 30 C. Two 20 k NTCs would not
  solve this: with one missing, the other would read too cold, so charging could continue when the cell is too hot.
- **Why keep the link:** removing it disconnects the connector, so plugging in a thermistor later cannot put both in
  parallel. Print "EXT **or** BOARD NTC, never both" beside the parts.
- **The board will not charge until one NTC is connected.** Standard 2-pin packs have none, so as built, every user needs
  the external thermistor. Supply one with each board. With TS open, the BQ24074 reads too cold and does not charge. Only
  the BQ24072 and BQ24073 treat an open TS pin as "sensor not used". Test this on the prototype.
- **Never fit a fixed 10 k resistor instead.** It would make the charger work, but with no temperature protection.
- **Each sensor must touch the cell.** Tape the external thermistor flat against the cell and insulate its leads. Do not
  fit the board NTC unless the board is fixed to the cell. Otherwise they measure the air or the board, not the cell.
- **External thermistor:** use a 10 k, B3950, 1 % part, to match the limits below. Candidate: MF52D 103F3950-100 (C394024,
  27,518 in stock, $0.11). Check its lead length and insulation. It needs a Micro-Lock Plus plug, fitted by hand.

**NTC choice.** Calculated charging limits for an ideal NTC, with the spread from the charger's limits:

| NTC (10 k at 25 C) | Cold limit | Hot limit |
|---|---:|---:|
| B3435 (TI's 103AT type) | 0.5 C (-1.4 to 2.5) | 50.8 C (46.7 to 55.2) |
| **B3950 (proposed for both)** | **3.5 C (1.8 to 5.2)** | **47.2 C (43.7 to 51.0)** |

- B3950 is the safer choice at both ends. NTC tolerance, hysteresis and the cell-to-board difference are not included.
- **Many LiPo cells allow charging only up to 45 C, and neither NTC guarantees that.** Check the cell's datasheet. TI says
  resistors can widen the temperature window but not narrow it. A cell rated to at least 55 C while charging covers the
  charger's spread for a B3950 NTC, but not a B3435 one. Allow for NTC tolerance and the cell-to-board difference too.

**Sticking the board to the cell (only needed with the board NTC):**

- **Antenna:** follow section 3.9. The cell must never be over or under the antenna. Aim for 15 mm of clearance.
- **Keep heat away from the NTC.** Put it over the cell, away from the charger, LDO, Q1 and the LED switches. The charger
  can give off 0.3 to 1.1 W, depending on the charge current (3.13). A warm board stops charging early when hot, which is
  safe. But it also makes a cold cell look warm, so **cold charging is the unsafe direction**. Use routed slots and narrow
  copper to isolate the NTC. Compare it with a thermocouple on the cell in both hot and cold tests.
- **VHB is foam, so it conducts heat poorly.** Use VHB to hold the board, and cut a window in it at the NTC for a thin,
  soft, electrically insulating thermal pad. The NTC can stay on top, with vias from its GND pad to a small copper area
  underneath, so it can be fitted by hand without lifting the board off the cell.
- **Fit the NTC before attaching the cell.** Never solder on a board that is stuck or connected to a cell.
- **Protect the cell.** The bonded area must be flat, with no bottom-side parts, through-hole pins or sharp solder. The
  USB-C connector has through-hole legs, so keep it clear of the cell. Cover the board's underside with a tough insulating
  sheet, such as fish paper. Attach one side of the cell only, do not squeeze or bend it, and leave room for swelling.
  Ask the cell maker whether adhesive is allowed.
- **Removing VHB can tear the pouch.** Consider a wrap or carrier around the cell, with the VHB on that. Tell users not to
  peel or pry a stuck cell.

### 3.13 Charge current: 250 mA to start with

**Owner, 2026-11-29: start at 250 mA. R_ISET (R11) is 3.6 k 1 % (C22980, basic).** The exact value would be 3.56 k.

- **Charge current:** 247 mA typical, **219 to 274 mA** with the charger's spread and the resistor's 1 %. The cell must
  allow 274 mA, which is 0.5C for a 550 mAh cell. Pre-charge is about 24 mA, and charging ends at about 25 mA.
- **Pack size:** about 380 to 760 mAh for a 2 to 4 hour charge (1.3 x capacity / current). 1000 mAh takes about 5.3 h.
- **Safety timer:** with R_TMR at 56 k, it is 5.6 h at its shortest. At the lowest charge current, that covers packs up
  to about **940 mAh**. A larger pack could stop early with a timer fault. Raising R_TMR to 68 k (6.8 h at its shortest)
  would cover about 1140 mAh.
- **The 2 A pack rule (3.11) still applies.** A 380 to 760 mAh pack needs a discharge rating of 5.3C to 2.6C to supply
  2 A. A 1000 mAh 2C pack can supply it, but charges slowly and is over the 940 mAh timer limit.
- **Heat:** about 0.4 W, with 5 V USB and a 3.5 V cell. **USB:** of the typical 475 mA input limit, about 230 mA is left
  for the board before charging slows down.

The rest of this section covers other values.

No fast charging: the target is a 2 to 4 hour charge. R_ISET has an 0603 footprint, placed where it is easy to change.
**Check its value against the pack before ordering boards.** Charge current is 890 / R_ISET, from 100 mA to
1.5 A.

These basic 1 % 0603 resistors cover common pack sizes. Charge time is estimated at 1.3 x capacity / current:

| R_ISET | LCSC | Charge current (range) | Pack size for about 2.6 to 3.9 h | Charger heat, 5 V USB and 3.5 V cell |
|---|---|---:|---:|---:|
| 4.7 k | C23162 | 189 mA (170 to 207) | 380 to 570 mAh | 0.3 W |
| 3.0 k | C4211 | 297 mA (266 to 325) | 600 to 890 mAh | 0.4 W |
| 2.2 k | C4190 | 405 mA (362 to 443) | 810 to 1220 mAh | 0.6 W |
| 1.8 k | C4177 | 494 mA (443 to 542) | 990 to 1490 mAh | 0.7 W |
| 1.5 k | C22843 | 593 mA (531 to 650) | 1190 to 1790 mAh | 0.9 W |
| 1.2 k | C22765 | 742 mA (664 to 812) | 1490 to 2240 mAh | 1.1 W |

The range covers the charger's K_ISET spread, not resistor tolerance. These pack sizes mean charging at 0.33C to 0.5C.
**Stay within the cell maker's charge limit, using the top of the range.** To support several pack sizes with one value,
choose it for the smallest pack; larger ones will take longer.

- **USB input limit:** this covers charging and the running board together. The charger's USB500 mode takes at most
  500 mA, so larger charge currents, or using the board while charging, will slow charging. A higher limit needs a USB-C
  source that offers more than 500 mA. Choose EN1, EN2 and R_ILIM together with R_ISET.
- **Safety timer:** with TMR floating, it can stop charging after as little as 4 hours (5 hours typical), which is too
  close to the target. A 56 k R_TMR gives about 7.5 hours (5.6 to 9.3). It slows down when the charger reduces its current.
  Do not connect TMR to ground, because that turns the timer off.
- **Heat:** at the higher currents, the charger may reduce its own current as it heats up. This matters most if the board
  is stuck to the cell.

### 3.14 Bootloader buttons need USB power and JP1

BOOT (GPIO0) and RESET (EN) are right-angle Alps SKRTLAE010 buttons on the USB edge. KiCad has the footprint. They replace
the basic top-press TS-1187A, which adds one loading fee.

**Pressing RESET on battery power turns the board off.** RESET makes the PWR_HOLD pin float. R4 then turns Q2 off, and Q1
follows (the gate time constant is about 0.2 ms), unless the trigger is held. The ESP32's ROM bootloader does not drive
PWR_HOLD either. So something else must hold the power on while downloading: USB, through the charger's PGOOD and JP1.

- **JP1 must be closed as built.** Use KiCad's `SolderJumper-2_P1.3mm_Bridged_RoundedPad1.0x1.5mm`, so it can be cut.
- **The JP1 fix in 3.2 is therefore required.** Without it, closing JP1 stops the board staying off.
- **While USB is connected, the board cannot turn off.** Firmware should show a charging mode, as the README says. This
  answers the README's open question about USB wake.

To enter the bootloader, use either method:

1. Plug in USB. Hold BOOT, tap RESET, then release BOOT.
2. With the board off, hold BOOT while plugging in USB, then release BOOT.

Both need GPIO46 low at reset, its default, so nothing on the board may pull it high.

### 3.15 Battery fuse: 2.5 A, very fast

**Owner, 2026-11-29:** choose the fuse from the most current the board can take. In a short, it should open before other
parts are damaged, where possible. The pack has its own protection.

**F1 is the Littelfuse 046602.5NRHF** (C187599, 466 series, 1206, one-time). The data is from the datasheet revised
10/10/16, which JLC's record links to. It is saved as `C:\Projects\AI_Design\datasheets\Littelfuse-466.pdf`. JLC's
link for the 3 A part gives a 2011 revision with slightly different resistances.

**It is matched to the charger's battery path:** 5 A absolute maximum and 4.5 A recommended, both continuous (TI
SLUS810N, 8.1 and 8.3). TI gives no limit for shorter pulses. Every 466 fuse must open within 5 s at twice its rating, so
**2.5 A is the largest rating that must open at 5 A** (at 25 C).

| Rating | Opens within 5 s | Opens within 0.2 s | Typical time at 5 A | Melting I2t | Cold resistance | Continuous, 25 / 70 C |
|---|---:|---:|---:|---:|---:|---:|
| 2 A | 4 A | 6 A | under 0.1 s | 0.23 A2s | 30 mohm | 1.50 / 1.20 A |
| **2.5 A** | **5 A** | **7.5 A** | **under 0.1 s** | **0.35 A2s** | **23 mohm** | **1.88 / 1.50 A** |
| 3 A | 6 A | 9 A | **over 100 s** | 0.58 A2s | 19 mohm | 2.25 / 1.80 A |

The typical times are read from the average curves at 25 C, so they are approximate and not guaranteed. I2t and
resistance are nominal. The continuous figures are Littelfuse's 75 %, times 80 % at 70 C. At 50 C the curve shows about
90 %, or about 1.7 A for the 2.5 A fuse.

- **Why not 2 A:** 1.5 A continuous is too little for the 2 A budget. The hardware limits allow 2.7 A (3.11), and a 2 A
  fuse typically opens after 100 s at about 3.1 A.
- **Why not 3 A:** at 5 A it typically takes over 100 s and may not open at all. That would leave the charger at its
  absolute maximum.
- **Why not a resettable fuse (PTC):** they are too slow. JLC lists 1.5 s for most of its 2 A 1206 parts.

**What acts first in each fault:**

| Fault | What acts first |
|---|---|
| Short on VBAT, including a charger or LED switch that has failed short | **F1 or the pack's protection.** With a 300 to 80 mohm source, 13 to 41 A flows and F1 takes roughly 3 to 0.2 ms |
| Hard short on CHG_OUT or VSYS | **The charger,** typically after 250 us. It retries every 60 ms (see below) |
| Overload on CHG_OUT or VSYS | The charger trips at a 200 to 300 mV drop: about 5 A typical, 2 to 6 A with its spread. **F1 must also open at 5 A and above** |
| Short on VLED or an LED lead | The LED switch limits the current to 1.00 to 1.16 A. F1 should not open |
| Short on 3V3 or the speaker | The LDO (1.78 A at most) or the amplifier (2.8 A typical) limits the current |
| Short before F1 (J2, its vias and the first track) | **Only the pack's protection** |
| Battery connected backwards | **Not protected,** by design. F1 may open, but parts may already be damaged |

**What it cannot do:**

- **No fuse can be sure of opening before a chip is damaged.** Chips can fail in microseconds, and even in a hard short
  this fuse needs about 0.2 ms or more. The chips' datasheets give no I2t limits, so their survival cannot be proved.
- **In a hard short on CHG_OUT,** about 27 A flows until the charger turns off (80 mohm source, 50 mohm charger). That is
  over its 5 A continuous rating, for about 250 us. F1 does not open in time. One pulse is about 0.19 A2s, or 54 % of
  F1's melting I2t, so repeated retries might open F1. This was not simulated.
- **In a hard short on VSYS,** Q1's resistance lowers that to about 21 to 24 A. **Q1's pulsed limit is 24 A,** and a pack
  with lower resistance could go over it.
- **Between 2 A and about 4 A, F1 may never open.** J2 is rated 2 A, so **firmware must still limit the total current.**
  Keep the long-term average at or below 1.8 A at 25 C, or about 1.5 A if it is hot near the fuse. Short peaks to 2 A are
  fine.
- **In the cold, it takes more current to open.** The curve shows about 110 % at -10 C, so the 5 A point moves to about
  5.5 A.
- **It can safely break up to 50 A.** If the pack, its wiring and J2 total less than about 60 mohm, a short on a full pack
  could exceed that. **Check the pack.** The lowest value in the turn-on simulations is 80 mohm.
- **A blown fuse has to be replaced by soldering.** Find the fault first. Never fit a larger or slower fuse, or a wire.

**Connecting the battery does not stress it.** This was simulated with each fuse's resistance. With F1 and a 50, 80, 150
or 300 mohm source, the surge peaks at 26, 22, 17 or 11 A. It is so short that its I2t is only 0.0036 to 0.0008 A2s, **at
most about 1 % of F1's 0.35 A2s.** By hand, half C x V^2 / R agrees to about 2 %. The capacitors' DC-bias loss is left
out, which makes the surge worse. The turn-on inrush (1.24 A at most) is far below F1's rating.

**The copper after F1 should outlast it in a hard short.** The narrowest part of the main battery path is two 0.25 mm
links at the charger's pins, about 2 mm long together (read from the routed board). With 35 um copper and no heat loss, a
0.25 mm track needs about 1.8 A2s to warm by 150 C, and 6.4 A2s to melt. With 28 um copper, those are about 1.1 and
4.1 A2s. F1's nominal melting I2t is 0.35 A2s, not counting its arcing time or tolerance. Wider tracks have more margin.
At a steady 5 A, a simple heat-flow estimate gives about a 30 C rise in the links, if the wide track keeps one end cool.
The wider tracks' heating was not simulated.

**Footprint:** the routed KiCad 1206 pads are kept. They are 1.25 x 1.75 mm with a 1.55 mm gap. Littelfuse's reflow pads
are 1.14 x 2.03 mm with a 1.52 mm gap. KiCad's are 0.28 mm narrower, but still wider than the 1.52 mm body.

**The cutoffs in 3.5 do not change,** because the battery is measured after F1. F1 drops about 46 mV at 2 A when cold, and
more when warm (77 mV at 2.5 A).

## 4. Parts JLC cannot supply for assembly

| Item | What JLC has | Plan |
|---|---|---|
| 1S LiPo pouch cell: protected, 2-pin JST PH plug, 2 A continuous | No stocked lithium cell found in the battery categories | Buy from a battery supplier; specify the polarity, wire gauge, protection trip current and charging limits (3.10 to 3.13) |
| WS2812B strip | Two strip listings, neither in stock. Individual V6 LEDs are stocked | Buy a strip confirmed as V6, or make LED boards with JLC (3.7) |
| Battery, speaker, trigger and LED harnesses | No matching harness found (limited search). Most housings and the terminals are stocked loose (3.10) | Use packs with a JST PH plug. For the rest, use Molex 45111 cables or custom harnesses |
| External thermistor, 10 k B3950 | Loose only. Example: MF52D 103F3950-100 (C394024), 27,518 in stock, $0.11 | Fit a Micro-Lock Plus plug and tape it to the cell; supply one with each board (3.12) |
| Speaker, 4 ohm 3 W | Loose only. Example: 3525BOX (C49247004), 35 x 25 mm, 330 in stock, $0.81. Its 1.25 mm 2-pin plug is not identified; do not assume it fits Micro-Lock Plus | Choose once the space is measured; fit by hand |
| Trigger microswitch | Loose or through-hole. Example: Omron D2MQ-1L (C2734684), 938 in stock, $1.77 | Choose to suit the trigger linkage; wire by hand |

The last three are in JLC's catalogue, but they mount off the board.

## 5. KiCad library work

The TPS2553 symbol is now in `C:\Projects\KiCad\parts`. The SN74LV1T125 uses a stock symbol with matching
pins, and the BMI270 has its own symbol and footprint there ([schematic.md](schematic.md)). These still need adding, each with a record:

| Part | What is missing |
|---|---|
| Micro-Lock Plus 505567-0271 and -0371 | Done 2026-11-28: footprints from Molex's drawing 5055670000-SD rev D3, with Molex's 3D models, in the shared library. They use generic connector symbols |
| FS8205A (option) | Symbol, drawn for the chosen maker's pinout |

KiCad has symbols for the ESP32-S3-WROOM-1, BQ24074, TLV75733, MAX98357A, 2N7002, BAT54C, USBLC6 and DW01A. It
has footprints for the module, USB-C connector, PH battery connector, SKRTLAE010 button and JP1. The USB-C, battery and button
footprints have been compared with the makers' drawings. They are now in the shared library, with 3D models. The others have
not been compared. The DMP2035U uses KiCad's generic P-FET symbol. The bulk
capacitors use KiCad's 1206 footprint.

## 6. Decisions

**Decided 2026-11-28**

| Decision | Choice |
|---|---|
| Module | ESP32-S3-WROOM-1-N16R8 |
| 3V3 regulator | LDO, no buck-boost. Proposed part: TLV75733PDBVR |
| LEDs | WS2812B-V6, external, with power that can be switched fully off |
| LED power | Plan to the battery connector's limit, now 2 A for the whole board. Proposed: about 1 A for all LEDs |
| IMU | In v1. Bosch BMI270 only (2026-11-29) |
| microSD | Not in v1; sounds go in the module's flash |
| Latch P-FET | DMP2035U-7 |
| Connectors | Micro-Lock Plus for the LEDs, speaker, thermistor and switches |
| Battery connector | JST PH 2.0 mm, 2-pin. Proposed part: S2B-PH-SM4-TB |
| Battery polarity | SparkFun's. Checked by the owner against SparkFun and Adafruit batteries, 2026-11-29. Check any other pack with a meter |
| Reverse-battery protection | None |
| Battery temperature | 2-pin Micro-Lock Plus thermistor connector fitted, in parallel with the board NTC (DNI) |
| LED switch | One shared switch for all the LEDs. Proposed part: TPS2553DBVR |
| Switch connectors | One 2-pin connector per switch (signal and ground) |
| Connector edges | Battery, thermistor and speaker on edge 3; switches on edge 4; LED outputs on both ([floor-plan.md](floor-plan.md)) |
| Plug mix-ups | Accepted: each board is wired once, tested and left alone |
| Qwiic | Not included: only the parts this board needs |
| Buttons | Right-angle, beside USB-C. Proposed part: SKRTLAE010 |
| Placement | Set by the board edges ([floor-plan.md](floor-plan.md)) |
| Charge current | 250 mA to start with: R_ISET 3.6 k (2026-11-29; 3.13). No fast charging |
| Battery fuse | Chosen from the board's limit (2026-11-29). Proposed part: Littelfuse 046602.5NRHF, 2.5 A very fast (3.15) |
| Antenna | Good layout, for 2 to 4 ft of range. 15 mm of clearance is a target, not a requirement |

**Still open**

| # | Decision | Recommendation |
|---|---|---|
| 1 | Board size and mounting | Proposed: 30 x 46 mm, plus 6 mm for the antenna and about 10.5 mm thick, with one M2 hole and 4 layers. Does it fit the prop? ([floor-plan.md](floor-plan.md)) |
| 2 | Target pack | Its size, continuous current, protection trip current, and charging current and temperature limits. Check them against R_ISET (274 mA at most), the charge timer, the fuse and the firmware limit (3.13, 3.15) |
| 3 | USB input current limit | The schematic uses 500 mA. Choose with R_ISET if larger packs need more (3.13) |

## 7. Not verified

- **Whether JLC can fit each part, and on which service.** The API's `assemblyComponentFlag` is `false` even for basic
  resistors, so it cannot answer this. Check the modules, the fine-pitch parts and connectors especially in JLC's parts
  search and order preview.
- **Preferred Extended status.** The API reports only basic or extended. Check on JLC's website.
- **Datasheets.** Datasheet figures were checked for the BQ2407x, TLV755P/757P, SN74LV1T34/125, SN74AHCT1G125, three
  P-FETs, MAX98357A, three LEDs, the ESP32-S3-WROOM-1 (supply, antenna, output high, RMT), the Micro-Lock Plus series
  sheet, the JST PH series sheet, the TPS2553, the SY6280, the polymer capacitor and the BMI270, only for the points above. The rest comes from JLC's listings.
  The BMI270's pinout and land pattern were checked on 2026-11-29. [schematic.md](schematic.md) and the shared library's records
  list the other parts that have been checked.
- **Connectors.** The Micro-Lock Plus header drawing (5055670000-SD rev D3) was read for the footprints only. Ratings
  and mating parts come from the series sheet, JLC listings and search summaries.
- **Micro-Lock Plus rating.** Molex's part listings give 1.5 A per contact. Downloads of its product specification, whose
  section 4.2 covers rated current, failed. Read it before layout.
- **Parts not checked against drawings.** The thermistor's leads and insulation. The S2B-PH-SM4-TB, SKRTLAE010 and
  TYPE-C-31-M-12 footprints were checked on 2026-11-28 (their records are in the shared library).
- **Antenna range.** The loss figures are for free space, and the -90 dBm figure is typical, not from a datasheet.
  The range test decides.
- **Charging.** The charge times are rough estimates. Check them with the chosen pack.
- **Battery temperature and mounting.** The NTC limits are calculated, and the mounting advice is untested. Review both
  with the cell maker.
- **Circuit findings.** 3.2, 3.5, 3.6, 3.8, 3.9 and 3.11 to 3.14 are hand calculations, not simulated or measured.

## Sources

- Battery fuse: Littelfuse 466 series datasheet, revised 10/10/16, from the link in JLC's C187599 record. Littelfuse's
  own site refused automated access.
- Parts data: JLCPCB Open API through `kicad_builder.jlc`. Local catalogue synced 2026-11-27: 7,328,430 parts, 351 basic.
- Datasheets: TI SLUS810N (BQ2407x), SBVS320D (TLV755P), SBVS322C (TLV757P), SCLS743E (SN74LV1T34), SCLS745D (SN74LV1T125) and the
  SN74AHCT1G125; Bosch BST-BMI270-DS000-08 (BMI270). The rest are the makers' datasheets linked from the JLC records.
- Fees, from a web search summary on 2026-11-28 (confirm on a live quote):
  [assembly price](https://jlcpcb.com/help/article/pcb-assembly-price),
  [Basic and Preferred parts](https://jlcpcb.com/help/answers/detail/837-What-is-the-practical-difference-between-Basic-and-Preferred)
- Module: [Espressif WROOM-1/1U datasheet](https://www.espressif.com/sites/default/files/documentation/esp32-s3-wroom-1_wroom-1u_datasheet_en.pdf).
  The module sizes come from JLC's listings.
- Connectors: [Molex Micro-Lock Plus 1.25 mm sheet](https://www.ttieurope.com/content/dam/tti-europe/manufacturers/molex/doc/molex-micro-lock-1-25-pitch-connector-system-datasheet-specifications.pdf),
  [Molex 45111 cables](https://www.molex.com/en-us/products/series-chart/45111) (search summary)
- LEDs: [Worldsemi change notice](https://www.tme.com/Document/b595af8dc60cf69c7a13d19c3f98cb32/WS2812B+PCN.pdf) (search summary)
- Antenna clearance: [Espressif ESP32-S3 PCB layout guidelines](https://docs.espressif.com/projects/esp-hardware-design-guidelines/en/latest/esp32s3/pcb-layout-design.html)
- LED switches: TI SLVS841G (TPS2552/TPS2553). The cheaper Silergy SY6280AAC (C55136, $0.09, 120,144 in stock) was not
  chosen: its datasheet is a "target design specification" with no maximum on-resistance, a +/-25 % current limit and no
  fault output.
- Connector rating: [Molex 505567 part listing](https://datasheet.octopart.com/5055670251-Molex-datasheet-148185530.pdf)
- Battery connector: JST PH series sheet, linked from JLC's C295747 record
