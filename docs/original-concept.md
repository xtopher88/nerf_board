# Blaster FX Board — Bluetooth Light & Sound Board for Nerf Cosplay Props

A small, hobbyist-friendly board that turns a Nerf blaster into a cosplay prop with
sound effects, addressable LEDs, and Bluetooth configuration. It runs from a
single-cell LiPo pouch battery, charges over USB-C, and powers on from the trigger.

> **Out of date, kept for reference.** This was the project's first README, written before the schematic. The
> [current README](../README.md) describes the real design. Where `design.py`, the schematic and the other documents say
> "README" (for example "README R1"), they mean this document.

> **Status:** Concept / pre-schematic. Part numbers and values are starting points.
> Anything marked **(verify)** must be checked against the current datasheet and JLCPCB stock before layout.

---

## 1. Goals

- **Hobbyist friendly:** drag-and-drop sound files over USB, config by phone over BLE, no toolchain required for end users.
- **Simple power UX:** pull the trigger to wake. The board turns itself off (idle timeout, long-press, low battery).
- **Near-zero off current:** the battery should survive months on a shelf.
- **Assembled at JLCPCB:** prefer Basic/Preferred parts, single-sided SMT, 2-layer if possible.
- **Certification-friendly:** use an unmodified, pre-certified ESP32-S3 module. Only Part 15B (unintentional radiator) testing is needed for the product.

### Non-goals (v1)
- Driving the blaster's flywheel or pusher motors. The board only *listens* to the trigger.
- Bluetooth Classic / A2DP audio streaming (would require a classic ESP32).
- Switched LED power. The LEDs sit on the latched system rail, so they are fully off when the board is off.

---

## 2. Block Diagram

```
 USB-C ──► ESD ──► Charger (power-path) ──OUT──► Soft-power latch (P-FET) ──► VSYS
             │          │  ▲                         ▲      ▲      ▲            │
             │          │  └── BAT ── 1S LiPo pouch  │      │      │            ├─► 3V3 regulator ─► ESP32-S3 module
             │          │       │                    │      │      │            ├─► I2S amp (MAX98357A) ─► speaker
             │          │       └─► VBAT divider ─► ADC   │      │            └─► WS2812 LEDs (via level shifter)
             │          └─ PGOOD ─(jumper)──────────┘      │      │
             └─ D+/D- ─────────────────────────────────────┼──────┼────────────► ESP32-S3 native USB
                                       Trigger switch ─────┘      │
                                       MCU PWR_HOLD (N-FET) ──────┘
```

---

## 3. Key Component Choices

| Function | Part (starting point) | Notes |
|---|---|---|
| MCU / radio | **ESP32-S3-MINI-1-N8** or **ESP32-S3-WROOM-1-N16R8** | MINI for space. WROOM N16R8 for 16 MB flash + 8 MB PSRAM (more sounds, RAM-cached SFX). The octal PSRAM in N16R8 uses GPIO33–37. |
| Charger | **TI BQ24074** (power-path, 1.5 A) **(verify JLC stock)** | Power-path keeps the system running from USB while charging. It has a TS pin for the pouch NTC plus PGOOD/CHG outputs. |
| 3V3 regulator | **TPS63802** buck-boost (preferred) or **AP2112K-3.3 / ME6211** LDO | A buck-boost uses the full 4.2 → 3.0 V range. An LDO is simpler but browns out around 3.5 V under load. |
| Latch P-FET | **AO3401A** (JLC Basic) | Choose for low R<sub>DS(on)</sub> at V<sub>GS</sub> = −2.5 V. Must turn on fully at a 3.0 V battery. |
| Latch N-FET | **2N7002** | Driven by the MCU PWR_HOLD pin. |
| Steering diodes | **BAT54C** (dual Schottky, common cathode) | One package handles the trigger → gate path and the trigger → MCU sense path. |
| Audio amp | **MAX98357A** I2S class-D | Powered from VSYS. Use SD_MODE for shutdown/channel select. Expect ~1–1.5 W into 4 Ω at LiPo voltage. |
| LED level shift | **SN74AHCT1G125** powered from VSYS | WS2812 V<sub>IH</sub> ≈ 0.7·VDD. 3.3 V data is marginal at 4.2 V. |
| LEDs | WS2812B / SK6812, 5–10 pcs | On an off-board strip or a muzzle/ammo-counter daughterboard. |
| IMU (optional) | **LSM6DS3TR-C** (JLC Basic) | For recoil, rack, and holster gestures. |
| Storage | Internal flash FAT partition via USB MSC. Optional microSD (SDMMC 1-bit) | Flash is simpler and has no card to lose. Add SD only if users want large sound fonts. |
| USB | USB-C 16-pin receptacle, **USBLC6-2SC6** ESD | **Separate 5.1 kΩ pull-downs on CC1 and CC2** (a classic mistake is sharing one resistor). |
| Battery protection | Cell PCM, or onboard **DW01A + FS8205A** | Many pouch cells include a PCM. Decide based on the cell you specify. |
| Battery connector | JST-PH 2.0 (2- or 3-pin with NTC) | **Polarity is not standardized** across vendors. Silkscreen + and − clearly. |

---

## 4. Soft Power Latch

### Behavior
1. **Off:** the P-FET gate is pulled to its source. VSYS is dead and the only drain is charger leakage plus the battery divider (target < 10 µA).
2. **Trigger pressed:** the trigger pulls the gate node low through a diode. VSYS comes up and the ESP32-S3 boots.
3. **Firmware latches:** early in boot, the firmware drives `PWR_HOLD` high. The 2N7002 then holds the gate low after the trigger is released.
4. **Firmware turns off:** it plays the shutdown sound, waits for the trigger to be **released**, and drives `PWR_HOLD` low. VSYS collapses.
5. **USB plugged in (optional, jumper JP1):** charger PGOOD pulls the gate node low, so the board is powered for flashing and charge indication.

### Circuit

```
CHG_OUT (VIN) ───────┬──────────┬───────────┬──────────────── S ┐
                     │          │           │                   │ Q1 AO3401A (P)
                  R1 100k    C1 22nF     R3 100k                │
                     │          │           │             G ────┤
                     │          └───────────┼──── GATE ──┘      D ──► VSYS
                     │                      │      │
                   PG_N ──── R2 10k ────────┼──────┘
                     │                      │
                     │                    TRIG ───────────── SW1 (trigger) ──── GND
                     │                      ▲
        ┌────────────┼──────────┐           │  (BAT54C common cathode on TRIG)
        │            │          │           │
     Q2 2N7002    D3 (JP1)     D1 A ────────┤ K
     D=PG_N       A=PG_N                    │
     S=GND        K=CHG_PGOOD  D2 A ────────┘ K
     G=PWR_HOLD                 │
     (R4 100k G→GND)            └── TRIG_SENSE (GPIO, R5 10k pull-up to 3V3)
```

**How the parts interact:**
- **R1 / R2 / C1:** R1 pulls PG_N (and so the gate) to VIN, which keeps the FET off. R2 + C1 give a gate RC soft-start (τ ≈ 220 µs) to limit inrush into the VSYS bulk capacitors. Without it, a cell PCM can trip its short-circuit detection at power-on. **Tune C1 after measuring inrush.**
- **R3:** pulls TRIG up to VIN when the switch is open. This keeps D1 from forward-biasing toward the 3.3 V sense pull-up. It only draws current (~42 µA) while the trigger is pressed.
- **D1:** trigger press → PG_N ≈ 0.3 V → FET on.
- **D2:** the MCU reads the trigger. When open, TRIG sits at VIN, so D2 is reverse-biased and the GPIO reads high (no over-voltage on the GPIO). When pressed, the GPIO is pulled to ~0.3 V and reads low.
- **Q2 + R4:** firmware hold. R4 keeps Q2 off during reset and boot, when the GPIO is high-Z.
- **D3 + JP1:** optional USB wake from charger PGOOD (open-drain, active low).
- **Alternative:** the BQ24074 `SYSOFF` pin can also disconnect the battery from OUT. It's worth evaluating as a latch element, but the discrete P-FET keeps behavior obvious and charger-independent.

### Firmware rules for the latch
- Assert `PWR_HOLD` **as early as possible** (early app init, before Wi-Fi/BLE). Users must hold the trigger until the boot sound plays (~0.3–0.5 s). Measure the real boot time.
- **Never drop `PWR_HOLD` while the trigger is pressed.** The board would stay on, and the user experiences it as a failed shutdown.
- **With USB present and JP1 fitted,** the board cannot turn off. Enter a "charging" display mode instead.
- **Power-off triggers:** mode-button long-press, idle timeout (configurable, default ~10 min), and low-battery cutoff.

---

## 5. Battery & Charging

- **Cell:** 1S LiPo pouch, 3.7 V nominal, 4.2 V max. 500–1500 mAh depending on blaster space. Prefer cells with a PCM and a 10 k NTC lead.
- **Charge current:** set via ISET. Target ≤ 0.5 C for pouch cells (e.g. 500 mA for a 1000 mAh cell).
  - BQ2407x: `R_ISET = K_ISET / I_CHG` (K_ISET ≈ 890 AΩ, so 500 mA → ~1.78 kΩ) **(verify)**
  - Input current limit via ILIM: `R_ILIM = K_ILIM / I_LIM` (K_ILIM ≈ 1550 AΩ) **(verify)**
- **TS pin:** wire it to the cell NTC if it's a 3-wire pack. Otherwise fit the datasheet's fixed resistor and document that there is no thermal protection.
- **Status:** route `CHG` and `PGOOD` (open-drain) to GPIOs with pull-ups to 3V3. Also add a status LED or show the state on the WS2812s.

### Battery voltage sense
- The divider goes from **BAT** (not VSYS) to ADC1: **1 MΩ / 1 MΩ + 100 nF** to GND at the ADC pin.
  - 4.2 V → 2.1 V at the ADC, within the ESP32-S3 range at 12 dB attenuation.
  - Constant drain is ~2 µA, which is acceptable. The 100 nF cap supplies the ADC sampling charge.
- **Use ADC1 only.** ADC2 conflicts with Wi-Fi.
- Use `esp_adc_cali` (curve fitting) and average several samples.
- **Read during quiet periods** (no audio/LED burst) for a resting voltage. Also log the sag under load. That's useful for estimating cell internal resistance.

### Suggested thresholds (tune per cell)
| Event | Voltage (resting) |
|---|---|
| Low-battery warning sound/LED | 3.50 V |
| Firmware shutdown | 3.30 V (or 3.1 V under load) |
| PCM hard cutoff (cell) | ~2.5–3.0 V (last resort) |

---

## 6. Power Budget & Rails

| Load | Typical | Peak |
|---|---|---|
| ESP32-S3 (BLE connected, active) | 40–80 mA | ~350 mA (RF + CPU burst) |
| MAX98357A + 4 Ω speaker at ~3.7 V | 2–3 mA idle | 0.5–1 A |
| WS2812 × 10 | ~5–10 mA (dark) | ~600 mA (full white) |
| **Total** | | **~1.5–2 A bursts** |

- **VSYS bulk:** ≥ 470 µF low-ESR (polymer/tantalum) plus several 10–22 µF ceramics near the amp and the LED connector.
- **Traces:** keep the battery → charger → latch → amp/LED paths wide and short. Treat this as the high-current loop.
- **3V3 rail:** dedicated regulator with local ceramics at the module (see the Espressif hardware design guidelines).

---

## 7. ESP32-S3 Pin Plan (provisional)

**Avoid:** strapping pins **GPIO0, 3, 45, 46**; USB **GPIO19/20**; flash/PSRAM **GPIO26–32** (and **33–37** on octal-PSRAM modules).

| GPIO | Function | Notes |
|---|---|---|
| 0 | BOOT button | Strapping; button to GND for download mode |
| EN | Reset | RC delay (10 k / 1 µF) + optional reset button |
| 1 | VBAT_SENSE | ADC1_CH0 |
| 2 | CHG_STAT | Charger CHG, pull-up |
| 4 | USB_PGOOD | Charger PGOOD, pull-up |
| 5 | PWR_HOLD | To Q2 gate |
| 6 | TRIG_SENSE | Via D2, 10 k pull-up |
| 7 | MODE button | To GND, internal pull-up; long-press = off |
| 8 / 9 | I2C SDA / SCL | IMU, expansion header |
| 10 | IMU_INT | |
| 11 / 12 / 13 | I2S BCLK / LRCLK / DOUT | To MAX98357A |
| 14 | AMP_SD | Amp shutdown/enable |
| 15 | LED_DATA | → 74AHCT1G125 → 330 Ω → strip |
| 16 | LED_DATA2 | Optional second chain (ammo counter) |
| 17 / 18 | AUX_IN1 / AUX_IN2 | Mag-release, prime/slide switch, etc. |
| 21 | Status LED | |
| 38–42 | microSD (SDMMC 1-bit: CLK/CMD/D0) or spare | Optional |
| 43 / 44 | UART0 TX / RX | Test pads only |
| 19 / 20 | USB D− / D+ | Native USB to USB-C |

---

## 8. Connectors & Mechanical

- **Board size target:** fits a typical Nerf grip or magazine well. Measure the target blasters first.
- **Antenna:** place it at a board edge with the full Espressif keep-out (no copper on any layer). Keep the battery, speaker magnet, and screws away from that end.
- **Wire-to-board connectors (JST-PH or JST-SH):**
  - Battery (2/3-pin)
  - Speaker (2-pin)
  - Trigger switch (2-pin)
  - LED chain(s) (3-pin: VSYS, DATA, GND)
  - Aux inputs / mode button (n-pin)
  - I2C expansion (4-pin, Qwiic/STEMMA QT pinout for hobbyist add-ons)
- **Trigger switch:** a microswitch actuated by the blaster's trigger linkage. Keep wiring short. Consider a TVS on long trigger/aux leads.
- **Mounting:** 2× M2 holes, or design for a snug pocket plus foam tape.

---

## 9. Firmware Architecture (starting point)

- **Framework:** ESP-IDF (or Arduino-ESP32 v3 for community contributions). Use NimBLE for BLE and TinyUSB for USB.
- **Tasks:**
  - **Core 1:** audio mixer (4 voices, 22.05 or 44.1 kHz, 16-bit mono) → I2S DMA.
  - **Core 0:** BLE, input handling, LED effects, power manager.
- **USB:** composite CDC (logs/console) + MSC (FAT partition on flash, or SD). Users drag sounds and `config.json` onto the "BLASTER" drive.
- **BLE:** GATT config service: select sound font, LED colors/brightness, volume, fire mode, idle timeout. Pair it with a Web Bluetooth config page (no app install).
- **Sound font layout (Proffie-inspired):**
  ```
  /fonts/<name>/boot.wav  fire*.wav  empty.wav  reload.wav  mode.wav  lowbatt.wav  off.wav
  /config.json
  ```
- **Input events:** trigger press/release, auto-fire hold, mode short/long press, aux switch events, IMU gestures.
- **Power manager:** latch hold, idle timer, battery monitor, charge mode, safe shutdown sequence (fade LEDs → off sound → wait for trigger release → drop PWR_HOLD).
- **OTA:** optional over BLE/Wi-Fi. USB is enough for v1.

---

## 10. Certification Notes

- Use the module unmodified with its integral antenna, so its modular FCC grant applies. Label the product **"Contains FCC ID: 2AC7Z-…"** (look up the exact ID for the chosen module).
- The final product still needs **Part 15B** unintentional-radiator testing (SDoC). Watch the edge rates on the LED data line and the class-D amp. Keep speaker leads twisted.
- **(verify)** If selling outside the US, check ISED (Canada) and CE RED requirements for the module.

---

## 11. Bring-up Checklist

- [ ] Off-state battery current < 10 µA
- [ ] Trigger press powers on at a 3.0 V and a 4.2 V battery
- [ ] Measure inrush at turn-on with full bulk capacitance; confirm the PCM does not trip
- [ ] Boot-to-`PWR_HOLD` time measured; release trigger → board stays on
- [ ] Firmware shutdown works, including with the trigger held at shutdown request
- [ ] USB plug-in powers the board (JP1) and enumerates as CDC + MSC
- [ ] Charge current matches ISET; CHG/PGOOD read correctly; TS behavior verified
- [ ] VBAT ADC calibrated against a DMM across 3.0–4.2 V
- [ ] Full-volume audio + full-white LEDs at a 3.3 V battery: no brownout or reset
- [ ] BLE range test inside the assembled blaster shell
- [ ] LED data integrity at 4.2 V VSYS with the level shifter

---

## 12. Open Questions

- [ ] MINI-1 vs WROOM-1 (space vs flash/PSRAM)
- [ ] Buck-boost vs LDO for 3V3
- [ ] Onboard battery protection, or require cells with PCM?
- [ ] Ship with microSD, or internal flash only?
- [ ] Should USB plug-in always wake the board (JP1 default fitted or open)?
- [ ] Target cell sizes and connector polarity standard to document
- [ ] Ammo-counter / display daughterboard over I2C?
- [ ] Open-source license for hardware (CERN-OHL-S/P?) and firmware (MIT/GPL?)

---

## 13. References

- Espressif **ESP32-S3 Hardware Design Guidelines** and module datasheets
- TI **BQ2407x** datasheet (power-path charger)
- Analog Devices / Maxim **MAX98357A** datasheet
- **ProffieOS** (open-source prop firmware with a blaster mode): sound font and event model inspiration
- JLCPCB parts library: check Basic vs Extended status before finalizing the BOM
