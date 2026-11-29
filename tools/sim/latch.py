"""Latch tests beyond turn-on inrush: staying off (hot), the on / hold / off cycle, USB, and connecting the battery.

From nerf_board:  C:\\Projects\\AI_Design\\kicad_builder\\.venv\\Scripts\\python.exe -B -m tools.sim.latch off cycle usb plug spread

Name one or more tests. See power_on.py for the models. Simulations that fail are shown, never left out.
"""
import sys
from dataclasses import replace

import numpy as np

from tools.sim import power_on as P

LDO_ON_V = 1.4                       # the LDO model starts above this VSYS
OFF_LIMIT = LDO_ON_V / 150e3         # A: more than this through Q1 lifts VSYS to LDO_ON_V against the modelled idle load


def soft(r, c):
    return (("R_SOFT", r), ("C_SOFT", c))


# Values to try. () is design.py as it stands, and anything not named comes from design.py. OLD is every latch value before
# 2026-11-28, kept as the comparison.
OLD = soft("10k", "22nF") + (("R_OFF", "100k"), ("R_TRIG", "100k"), ("R_PGOOD", "100k"))
PAIRS = (("as designed", ()), ("old values", OLD), ("100k/220nF", soft("100k", "220nF")), ("100k/1uF", soft("100k", "1uF")))


def worst_leaks(temp):
    """Q2: 80 nA maximum at 25 C, assumed to double every 10 C. TRIG: 1 uA assumed (the PESD5V0 datasheet gave no figure)."""
    return dict(diode_worst=True, leak_pg=80e-9 * 2 ** ((temp - 25) / 10), leak_trig=1e-6)


# ---- staying off ---------------------------------------------------------------------------------------------------
def off_state(c):
    """DC, board off: 3V3 held at 0 V (the worst case), and VSYS to ground through 1k. Returns Q1's gate drive and current.
    1k keeps VSYS near 0 V at the microamps that matter, and limits the current to about 4 mA once Q1 is fully on.
    Q1's gate leakage helps it stay off, so it is left at typical."""
    r = P.engine().run(P.circuit(replace(c, v33="dead"), extra=["Roff vsys 0 1k"]), "op",
                       ["chg_out", "latch_gate", "pg_n", "trig", "chg_pgood", "vq1#branch"])
    r = {k: float(x[-1]) for k, x in r.items()}
    if not np.all(np.isfinite(list(r.values()))) or not -0.1 < r["pg_n"] < 5 or not 3 < r["chg_out"] < 5:
        raise P.SimError(f"impossible result: {r}")
    return r["chg_out"] - r["latch_gate"], r["vq1#branch"]


def run_off():
    # Hand check, typical diodes at 85 C. Both leak 25 uA. R14, R16 and R18 share it through the other half of each diode, so the
    # gate drive is 50 uA x (R14 || R16 || R18), less a little for the forward drops.
    for label, parts in (("as designed", ()), ("old values", OLD)):
        vals = {**{p.tag: p.value for p in P.active().design.build().parts}, **dict(parts)}
        want = 50e-6 / sum(1 / P.value(vals[k]) for k in ("R_OFF", "R_TRIG", "R_PGOOD"))
        v, _ = off_state(P.Case(temp=85, parts=parts))
        print(f"hand check, {label}, 85 C, typical diodes: gate drive {v:.3f} V, about {want:.3f} V expected")
        if abs(v / want - 1) > 0.05:
            raise SystemExit("the hand check does not agree with the simulation")
    print(f"'on' means Q1 passes more than {OFF_LIMIT * 1e6:.1f} uA")
    for label, parts in (("as designed", ()), ("old values", OLD), ("R14 100k", (("R_OFF", "100k"),))):
        for temp in (25, 45, 55, 60, 65, 70, 85):
            row = []
            for q1, w in (("typ", False), ("min", False), ("min", True)):
                v, i = off_state(P.Case(temp=temp, q1=q1, parts=parts, **(worst_leaks(temp) if w else {})))
                name = "worst leakage, low-threshold Q1" if w else f"typical leakage, {q1} Q1"
                row.append(f"{name}: {v * 1e3:5.0f} mV {i * 1e6:10.3f} uA {'ON' if i > OFF_LIMIT else 'off'}")
            print(f"{label:18} {temp:3} C | " + " | ".join(row))
    # Q1's own leakage, which no resistor value changes
    for temp in (25, 65, 85):
        i = [off_state(P.Case(temp=temp, q1=q, diode_x=1e-6))[1] * 1e6 for q in ("typ", "min")]
        print(f"almost no diode leakage, {temp} C: Q1 typ {i[0]:.3f} uA, min {i[1]:.3f} uA")


# ---- on, hold, off -------------------------------------------------------------------------------------------------
def cycle(c, t_hold=0.10, t_rel=0.15, t_off=0.60, tail=2.4, max_step=100e-6):
    """Trigger pressed at 1 ms, PWR_HOLD high at t_hold, trigger released at t_rel, PWR_HOLD low at t_off.
    t0=0: it does not need to start settled, and when hot the gate does not rest at the battery voltage."""
    r = P.tran(c, t_off + tail, max_step, t0=0, trig=f"(time>1m && time<{t_rel}) ? 1 : 0",
               hold=f"(time>{t_hold} && time<{t_off}) ? 1 : 0")
    t = r["time"]
    held, after = (t > t_rel) & (t < t_off), t > t_off
    drive = r["chg_out"] - r["latch_gate"]
    power = (r["chg_out"] - r["vsys"]) * r["vq1_i"]

    def fell(name, level):
        k = np.flatnonzero(after & (r[name] < level))
        return (int(k[0]), float((t[k[0]] - t_off) * 1e3)) if len(k) else (None, float("inf"))

    k33, off_ms = fell("v33", 2.7)
    _, vsys_ms = fell("vsys", LDO_ON_V)
    return r, {"hold_v33": float(r["v33"][held].min()), "hold_drive": float(drive[held].min()), "off_ms": off_ms,
               "vsys_ms": vsys_ms, "back": float(r["v33"][k33:].max()) if k33 is not None else float("nan"),
               "end_vsys": float(r["vsys"][-1]), "end_drive": float(drive[-1]),
               "heat": P.junction_rise(t[after], power[after])}


def run_cycle():
    for label, parts in PAIRS:
        for vbat, temp, q1, w in ((4.2, 25, "typ", False), (3.3, 25, "max", True), (4.2, 65, "min", True), (4.2, -10, "max", True)):
            c = P.Case(vbat=vbat, temp=temp, q1=q1, parts=parts, **(dict(worst_leaks(temp), igss_worst=True) if w else {}))
            head = f"{label:20} {vbat} V {temp:3} C Q1 {q1}"
            try:
                m = cycle(c)[1]
            except P.SimError as e:
                print(f"{head} | FAILED {str(e)[:150]}", flush=True)
                continue
            print(f"{head} | held: 3V3 min {m['hold_v33']:.2f} V, gate drive min {m['hold_drive']:.2f} V | off: 3V3 < 2.7 V at "
                  f"{m['off_ms']:.0f} ms, then max {m['back']:.2f} V; VSYS < {LDO_ON_V} V at {m['vsys_ms']:.0f} ms | end: VSYS "
                  f"{m['end_vsys']:.2f} V, gate drive {m['end_drive'] * 1e3:.0f} mV | Q1 heats {m['heat']:.1f} C", flush=True)


# ---- USB, and connecting the battery -------------------------------------------------------------------------------
def run_usb():
    """USB wake: PGOOD goes low at 1 ms. Then USB is removed at 0.3 s with PWR_HOLD low, and the board must switch off.
    CHG_OUT starts at 4.4 V: the charger's own start-up is not modelled."""
    for label, parts in PAIRS:
        for vbat in (4.2, 3.3):
            c = P.Case(vbat=vbat, usb=True, usb_off=0.3, parts=parts)
            head = f"{label:20} battery {vbat} V"
            try:
                a, b = P.tran(replace(c, usb_off=1e3), 0.12, 5e-6), P.tran(c, 2.7, 100e-6)
            except P.SimError as e:
                print(f"{head} | FAILED {str(e)[:150]}", flush=True)
                continue
            t, k = a["time"], a["time"] > 0.9e-3
            drop = a["vbat"] - a["chg_out"]
            before = int(np.searchsorted(b["time"], 0.299))
            print(f"{head} | wake: 3V3 {a['v33'][-1]:.2f} V, Q1 peak {a['vq1_i'].max():.2f} A, CHG_OUT min {a['chg_out'][k].min():.2f} V, "
                  f"drop below battery {drop[k].max() * 1e3:.0f} mV, over limit {P.longest_above(t[k], drop[k], P.SC2_MIN) * 1e6:.0f} us | "
                  f"USB removed: 3V3 {b['v33'][before]:.2f} V before, {b['v33'][-1]:.2f} V at the end, VSYS {b['vsys'][-1]:.2f} V", flush=True)


def run_plug():
    """Battery connected with everything at 0 V. The charger's start-up is not modelled: its path is already on."""
    for label, parts in PAIRS:
        for q1, temp in (("typ", 25), ("min", 25), ("min", 65)):
            c = P.Case(q1=q1, temp=temp, parts=parts, **(worst_leaks(temp) if q1 == "min" else {}))
            head = f"{label:20} Q1 {q1} {temp} C"
            try:
                r = P.tran(c, 0.02, 1e-6, plug_in=True)
            except P.SimError as e:
                print(f"{head} | FAILED {str(e)[:200]}", flush=True)
                continue
            print(f"{head} | battery peak {r['vbatt_i'].max():.2f} A, CHG_OUT max {r['chg_out'].max():.2f} V | Q1 gate drive max "
                  f"{(r['chg_out'] - r['latch_gate']).max() * 1e3:.0f} mV, VSYS max {r['vsys'].max() * 1e3:.1f} mV, "
                  f"3V3 max {r['v33'].max() * 1e3:.1f} mV", flush=True)


# ---- inrush over voltage, temperature and tolerance ----------------------------------------------------------------
def run_spread():
    """corners() at three battery voltages and three temperatures, with R15 1 % low and C5 at 0.7 of nominal (an allowance
    for 10 % tolerance, 15 % for temperature, and some DC bias at Q1's threshold)."""
    for r, nf in (("100k", 220), ("100k", 330), ("100k", 470), ("100k", 1000)):
        low = soft(f"{P.value(r) * 0.99 / 1e3:.4g}k", f"{nf * 0.7:.4g}nF")
        worst, fail, n = {}, 0, 0
        for vbat in (3.3, 3.7, 4.2):
            for temp in (-10, 25, 65):
                for c in P.corners(low):
                    try:
                        m = P.inrush(replace(c, vbat=vbat, temp=temp), max_step=20e-6)[1]
                    except P.SimError as e:
                        fail += 1
                        if fail <= 2:
                            print("     FAILED", vbat, temp, c, str(e)[:150])
                        continue
                    n += 1
                    for k, x in (("peak A", m["q1_peak_a"]), ("margin used %", 100 * m["drop_peak_mv"] / m["limit_mv"]),
                                 ("over limit us", m["over_us"]), ("heats C", m["q1_rise_c"]), ("up ms", m["up_ms"])):
                        if k not in worst or x > worst[k][0]:
                            worst[k] = (x, f"{vbat} V, {temp} C, {c.q1}")
        print(f"R15 {r}, C5 {nf} nF x 0.7: runs {n}, fail {fail} | " + " | ".join(f"{k} {v[0]:.2f} ({v[1]})" for k, v in worst.items()), flush=True)


TESTS = {"off": run_off, "cycle": run_cycle, "usb": run_usb, "plug": run_plug, "spread": run_spread}

if __name__ == "__main__":
    names = sys.argv[1:]
    if not names or set(names) - set(TESTS):
        raise SystemExit(f"name one or more of: {' '.join(TESTS)}")
    P.selftest()
    for name in names:
        print(f"--- {name}")
        TESTS[name]()
