"""ngspice model of the soft-power latch, and its turn-on inrush test.

IN PROGRESS: docs/STATUS.md has the results, the assumptions and what is left. Only inrush() on battery power has been
run. The options usb, plug_in, v33="dead" and bulk="470u" have never been run.

The resistors, capacitors, diodes and transistors, and how they connect, come from design.py. The component models are
built from datasheets (see each function): they are not the makers' SPICE models. Revision B uses the SOT-323 versions of
the diodes and Q2 (onsemi BAT54CWT1G and JSCJ 2N7002W). The models are still those of the SOT-23 parts. selftest() compares them with the
datasheet points they were built from. Run it before trusting a result.

This file has no command of its own. Run tools/sim/sweep.py, which runs selftest() first.
"""
from __future__ import annotations

import math
import os
import re
import sys
from dataclasses import dataclass, replace
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
ENGINE = Path(r"C:\Projects\AI_Design\kicad_builder")
os.environ["KICAD_BOARD"] = str(ROOT)
sys.path[:0] = [str(ROOT), str(ENGINE)]
from kicad_builder.board import active                      # noqa: E402
from tools.sim.ngspice import SimError, engine                        # noqa: E402

NETS = {"VBAT", "CHG_OUT", "PG_N", "LATCH_GATE", "VSYS", "TRIG", "TRIG_SENSE", "USB_PGOOD", "CHG_PGOOD",
        "PWR_HOLD", "+3V3", "GND"}
NODE = {"GND": "0", "+3V3": "v33"}

# BQ24074 (TI SLUS810N, 8.5 and 9.3.4.2): battery-only overload. OUT more than VO(SC2) below BAT for tDGL(SC2) turns OUT off.
SC2_MIN, SC2_TYP, SC2_DEGLITCH = 0.200, 0.250, 250e-6
R_BAT_OUT_TYP, R_BAT_OUT_MAX = 0.050, 0.100                 # VDO(BAT-OUT) at 1 A


def node(net):
    return NODE.get(net, net.lower())


def value(text):
    m = re.match(r"([\d.]+)\s*(k|M|uF|nF|pF)?", text)
    return float(m[1]) * {None: 1.0, "k": 1e3, "M": 1e6, "uF": 1e-6, "nF": 1e-9, "pF": 1e-12}[m[2]]


# ---- component models ----------------------------------------------------------------------------------------------
# DMP2035U (Diodes DS31830 rev 4-2). Saturation current against -VGS at 25 C: 0.71 V and 0.79 V from Fig. 7 (250 uA, 1 mA),
# 1.07 to 2.1 V read from Fig. 2. Points outside that range extend it.
Q1_ISAT = [(0.0, 1.2e-9), (0.40, 1.2e-6), (0.71, 250e-6), (0.79, 1e-3), (1.07, 0.25), (1.10, 0.45), (1.17, 0.80), (1.24, 1.6),
           (1.34, 3.2), (1.46, 5.3), (1.58, 7.5), (1.70, 10.2), (2.10, 19.7), (2.50, 28.5), (4.50, 70.0), (8.0, 120.0)]
# Saturation knee against -VGS. Isat / knee is the on-resistance, set to Fig. 3 at 1.8, 2.5 and 4.5 V; 1.5 V is from Fig. 1.
Q1_KNEE = [(0.0, 0.10), (0.71, 0.10), (1.0, 0.20), (1.2, 0.30), (1.5, 0.45), (1.8, 0.53), (2.5, 0.93), (4.5, 1.82), (8.0, 3.0)]
Q1_VTH_SPREAD = {"min": -0.3, "typ": 0.0, "max": 0.3}        # VGS(th) 0.4 / 0.7 / 1.0 V
Q1_VTH_PER_C = -2.6e-3                                       # Fig. 7, 25 to 100 C, 250 uA
Q1_RTH, Q1_RT = 158.0, [(1e-5, 0.0020), (1e-4, 0.0025), (1e-3, 0.0085), (3e-3, 0.02), (1e-2, 0.05), (3e-2, 0.095),
                        (0.1, 0.13), (1.0, 0.27), (10.0, 0.65)]          # Fig. 14, single pulse
# Gate leakage in nA against -VGS (Fig. 11, typical). The table allows 10 uA at 8 V and 25 C, where Fig. 11 shows 1.5 uA, so the
# worst case multiplies the whole curve by 10 / 1.5. Below 1 V it falls in a straight line to zero.
Q1_IGSS = {25: [(1, 1.3), (2, 6), (3, 29), (4, 80), (5, 185), (6, 390), (8, 1500)],
           85: [(1, 5.2), (2, 33), (3, 97), (4, 230), (5, 480), (6, 880), (8, 2900)]}
Q1_IGSS_WORST = 10 / 1.5


def q1_igss(temp, worst=False):
    """Gate leakage points (V, A) at temp. Its logarithm is a straight line in temperature, through 25 and 85 C."""
    v = np.arange(1, 8.01, 0.25)
    a, b = (np.interp(v, *zip(*[(x, math.log(y)) for x, y in Q1_IGSS[t]])) for t in (25, 85))
    i = np.exp(a + (b - a) * (temp - 25) / 60) * 1e-9 * (Q1_IGSS_WORST if worst else 1.0)
    return [(-1.0, 0.0), (0.0, 0.0), *zip(v, i)]


def pwl(x, pts):
    return f"pwl({x}, " + ", ".join(f"{a:.6g},{b:.6g}" for a, b in pts) + ")"


def pfet(name, d, g, s, dv, igss=None):
    """dv moves the whole turn-on curve: positive needs more gate drive. igss: gate leakage points, from q1_igss()."""
    vsg = f"(V({s},{g})-({dv:.5g}))"
    ln = [(a, math.log(i)) for a, i in Q1_ISAT]
    return [f"B{name} {s} {d} I=exp({pwl(vsg, [(-5.0, ln[0][1] - 5)] + ln)})*tanh(V({s},{d})/{pwl(vsg, [(-5.0, 0.1)] + Q1_KNEE)})",
            f"Cgs{name} {g} {s} 1500p",
            # Crss, Fig. 9: about 600 pF at 0 V, 240 at 2 V and 190 at 4 V. The lowest makes the inrush slightly worse.
            f"Cgd{name} {d} {g} 190p",
            f"D{name} {d} {s} body",
            *([f"Bg{name} {s} {g} I={pwl(f'V({s},{g})', igss)}"] if igss else [])]


def nfet(name, d, g, s, vth):
    """JSCJ 2N7002: VGS(th) 1.0 / 1.6 / 2.5 V, about 1.1 ohm on at 5 V."""
    return [f"M{name} {d} {g} {s} {s} nf{name} L=1u W=1u", f".model nf{name} NMOS(LEVEL=1 VTO={vth} KP=0.27 CGSO=0 CGDO=0)",
            f"Cgs{name} {g} {s} 45p", f"Cgd{name} {g} {d} 5p"]


def schottky(temp_c, worst):
    """BAT54C (Nexperia, July 2022), one diode. Typical reverse current at about 4 V (Fig. 2) is 0.4 uA at 25 C and 25 uA at
    85 C. Between them it follows one activation energy, and the same current as IS also gives Fig. 1's forward curve.
    The worst case is the 25 C maximum over its typical at 25 V: 2 / 1.5."""
    t, t0, t1 = temp_c + 273.15, 298.15, 358.15
    ea = math.log(25 / 0.4) / (1 / t0 - 1 / t1)
    i = 0.4e-6 * math.exp(ea * (1 / t0 - 1 / t)) * (2 / 1.5 if worst else 1.0)
    return i


def x5r_c(v):
    """Samsung CL31A107MQHNNN DC-bias curve (-5, -23, -40, -55, -64 % at 1 to 5 V), as a fraction of nominal."""
    return 1 / (1 + (np.abs(v) / 3.65) ** 2.1)


def x5r_100u(name, a, scale):
    """100 uF x scale. Its charge is the state, and its voltage follows from the charge, so no charge is lost. ngspice's own
    C='formula' capacitors stopped with "timestep too small" once the board had settled."""
    v = np.linspace(0, 8, 161)
    q = np.concatenate([[0], np.cumsum((x5r_c(v[1:]) + x5r_c(v[:-1])) / 2 * np.diff(v))])      # volts x fraction of nominal
    c = 100e-6 * scale
    pts = [(-q[-1], -8.0)] + list(zip(q[::4], v[::4]))
    return [f"Resr{name} {a} {name}x 0.002", f"V{name} {name}x {name}y 0", f"B{name} {name}y 0 V={pwl(f'V({name}q)', pts)}",
            f"F{name} 0 {name}q V{name} 1", f"C{name} {name}q 0 {c:.6g}", f"R{name} {name}q 0 1e9"]


@dataclass(frozen=True)
class Case:
    """One set of conditions."""
    vbat: float = 4.2
    r_src: float = 0.15             # cell, its protection, connector and 100 mm of wire. Assumed: no pack is chosen
    r_fuse: float = 0.028           # F1, Littelfuse 0467002: nominal cold resistance (467 series datasheet)
    l_src: float = 0.3e-6           # assumed: battery lead inductance
    r_bat_out: float = R_BAT_OUT_TYP
    q1: str = "typ"                 # Q1 threshold: min, typ or max
    temp: float = 25.0
    diode_worst: bool = False
    diode_x: float = 1.0            # multiplies the BAT54C leakage further, to find the margin
    igss_worst: bool = False        # Q1 gate leakage at its maximum
    leak_trig: float = 0.0          # A, extra leakage from TRIG to ground (the PESD5V0 and the trigger wiring)
    leak_pg: float = 0.0            # A, extra leakage from PG_N to ground (Q2 when it is off)
    usb_off: float = 1e3            # s, when USB power is removed
    cap: float = 1.0                # the large VSYS capacitors, as a fraction of nominal
    bulk: str = "design"            # "design", or "470u" for the old polymer capacitor
    usb: bool = False
    n2_vth: float = 1.6
    load_3v3: float = 0.10          # A on 3V3 once it is up
    v33: str = "ldo"                # "ldo", or "dead" to hold 3V3 at 0 V (the worst case for staying off)
    parts: tuple = ()               # values to try: (("R_SOFT", "100k"), ...)


def circuit(c: Case, trig="0", hold="0", extra=()):
    """Netlist lines. trig and hold are expressions: trig > 0.5 closes the trigger switch, and hold > 0.5 makes the
    firmware drive PWR_HOLD high (only while 3V3 is up)."""
    over = dict(c.parts)
    design = active().design.build()
    unknown = set(over) - {p.tag for p in design.parts}
    assert not unknown, unknown
    out, seen, bulk = ["soft power latch"], set(), 0
    for p in design.parts:
        n = [v for v in p.pins.values() if v != "NC"]
        if not set(n) <= NETS or len(set(n)) < 2 or p.dnp:
            continue
        val = over.get(p.tag, p.value)
        k = {i: node(v) for i, v in p.pins.items() if v != "NC"}
        if p.ref[0] == "R":
            out.append(f"R{p.ref} {k['1']} {k['2']} {value(val):.6g}")
        elif p.ref[0] == "C":
            if val.startswith("100uF"):
                assert k["2"] == "0", p.ref
                bulk += 1
                if c.bulk == "design":
                    assert k["1"] == "vsys", p.ref        # joined into one below
                elif k["1"] == "vsys" and "poly" not in seen:
                    seen.add("poly")
                    out += [f"Cpoly vsys xp {470e-6 * c.cap:.6g}", "Rpoly xp 0 0.020"]
            else:
                out.append(f"C{p.ref} {k['1']} {k['2']} {value(val):.6g}")     # no DC-bias loss: more inrush, not less
        elif p.value == "DMP2035U":
            dv = Q1_VTH_SPREAD[c.q1] + Q1_VTH_PER_C * (c.temp - 25)
            out += pfet(p.ref, "q1d", k["1"], k["2"], dv, q1_igss(c.temp, c.igss_worst)) + [f"Vq1 q1d {k['3']} 0"]
        elif p.value == "2N7002W":
            out += nfet(p.ref, k["3"], k["1"], k["2"], c.n2_vth)
        elif p.value == "BAT54CW":
            for a in ("1", "2"):
                out += [f"D{p.ref}{a} {k[a]} {k['3']} bat54"]
        elif p.ref[0] in "DJFU":
            continue                # TRIG's ESD diode does not conduct here. Connectors and the fuse are in the source
        else:
            raise AssertionError((p.ref, p.value))
        seen.add(p.tag)
    need = {"Q_PWR", "Q_HOLD", "D_TRIG", "D_USB", "R_OFF", "R_SOFT", "C_SOFT", "R_TRIG", "R_PGOOD", "C_VSYS"}
    assert need <= seen, need - seen

    if c.bulk == "design" and bulk:         # revision B has no 100 uF capacitors. Its ceramics are modelled with no DC-bias loss
        out += x5r_100u("bulk", "vsys", bulk * c.cap)
    i_s, n = schottky(c.temp, c.diode_worst) * c.diode_x, 1.05
    t = c.temp
    tol = "abstol=1e-13 vntol=1e-7 gmin=1e-14" if c.v33 == "dead" else "abstol=1e-9 vntol=1e-6 gmin=1e-12"
    # IS is already the value at this temperature, so TNOM is set to the simulation temperature. The breakdown is far away.
    out += [f".options temp={t} tnom={t} reltol=1e-3 {tol} method=gear itl4=200",
            f".model bat54 D(IS={i_s:.5g} N={n} RS=2.0 CJO=10p BV=100)", ".model body D(IS=1e-12 N=1.0 RS=0.01)",
            f"Vcell cell 0 {c.vbat}", f"Lsrc cell c1 {c.l_src}", f"Rsrc c1 c2 {c.r_src + c.r_fuse}", "Vbatt c2 vbat 0"]
    # the charger's power path
    if c.usb:      # 4.4 V, input limited to 475 mA (500 mA USB mode), battery helps when OUT is 40 mV below BAT
        out += [f"Busb 0 chg_out I=time<{c.usb_off} ? min(0.475, max(0, (4.4-V(chg_out))/0.1)) : 0",
                f"Bsup vbat chg_out I=max(0, (V(vbat)-V(chg_out)-0.04)/{c.r_bat_out})",
                "Spg chg_pgood 0 ctl_usb 0 sw", f"Vusb ctl_usb 0 PULSE(0 1 1m 1u 1u {c.usb_off - 1e-3} 1e4)"]
    else:
        out += [f"Rq2 vbat chg_out {c.r_bat_out}"]
    # trigger switch and the firmware's PWR_HOLD output
    out += [f"Btrig ctl_t 0 V={trig}", "Rct ctl_t 0 1k", "Strig trig 0 ctl_t 0 sw", ".model sw SW(VT=0.5 VH=0.1 RON=0.1 ROFF=1e11)",
            f"Bhold 0 pwr_hold I=(({hold})>0.5 && V(v33)>2.7) ? (V(v33)-V(pwr_hold))/50 : 0"]
    # TLV75733P (TI SBVS322C): starts above 1.4 V, with 0.2 ms delay and a 0.3 ms ramp (start-up waveform, page 1), 0.3 ohm
    # in dropout, and a 1.2 A limit. Not included: foldback below 1.3 V out, and the output discharge when off.
    if c.v33 == "dead":
        out += ["Rdead v33 0 0.01"]
    else:
        out += ["Css ss 0 1u",          # rests at -2.2 V, then ramps at 11 V/ms: 0.2 ms to 0 V, and 0.3 ms more to 3.3 V
                "Bss 0 ss I=max(-0.05, min(0.011, (V(vsys)>1.4 ? 3.3-V(ss) : -2.2-V(ss))))",
                "Bldo vsys v33 I=max(0, min(1.2, min((max(0,min(3.3,V(ss)))-V(v33))*20, (V(vsys)-V(v33))/0.3)))",
                # The ESP32's load ramps in between 2.6 and 2.7 V. As a jump at 2.7 V it stopped the solver during a slow
                # turn-off: each time the load dropped out, 3V3 recovered through Q1 and the load came back.
                f"Bmcu v33 0 I=max(V(v33)/2000, {c.load_3v3}*max(0, min(1, (V(v33)-2.6)/0.1)))",
                ]
    # ESP32-S3 inputs: 2 pF (WROOM-1 datasheet, Table 6-3) and the pin's clamp to GND. The clamp's IS and RS are assumed. Without
    # it, the BAT54C's 10 pF pulls TRIG_SENSE to about -3.4 V for 0.2 us when the trigger closes. Q1's peak is the same either way.
    for pin in ("trig_sense", "usb_pgood"):
        out += [f"Cpin_{pin} {pin} 0 2p", f"Dpin_{pin} 0 {pin} esd"]
    out += [".model esd D(IS=1e-14 RS=5)"]
    # Extra leakage to ground. It falls to zero with the node voltage, so it cannot pull a node below ground.
    out += [f"Bl{n} {n} 0 I={x:.6g}*max(0, min(1, V({n})/0.1))" for n, x in (("trig", c.leak_trig), ("pg_n", c.leak_pg)) if x]
    out += ["Rq vsys 0 150k"]       # idle current of the LDO and the amplifier, about 25 uA
    return "\n".join([*out, *extra, ".end"])


VEC = ["time", "vbat", "chg_out", "vsys", "v33", "latch_gate", "pg_n", "trig", "trig_sense", "usb_pgood", "pwr_hold",
       "vq1#branch", "vbatt#branch"]


def tran(c, stop, step, plug_in=False, t0=0.9e-3, **kw):
    """Starts with the board off: CHG_OUT and everything pulled up to it at the battery voltage, VSYS and 3V3 at 0 V. Or
    (plug_in) with every node at 0 V: the battery being connected. Off-state nodes must have settled by t0."""
    v = 4.4 if c.usb else c.vbat
    up = {"vbat": c.vbat, "c1": c.vbat, "c2": c.vbat, "cell": c.vbat, **{k: v for k in
          ("chg_out", "latch_gate", "pg_n", "usb_wake", "trig", "chg_pgood")}, "ss": -2.2}
    ic = [".ic " + " ".join(f"v({k})={x}" for k, x in ({"ss": -2.2} if plug_in else up).items())]
    r = engine().run(circuit(c, extra=[*kw.pop("extra", ()), *ic], **kw), f"tran {step} {stop} 0 {step} uic", VEC)
    r = {k.replace("#branch", "_i"): x for k, x in r.items()}
    # ngspice can return a meaningless or unfinished answer without calling it an error
    if r["time"][-1] < 0.999 * stop:
        raise SimError(f"stopped at {r['time'][-1]:.6g} s of {stop:.6g} s")
    for k, x in r.items():
        if not np.all(np.isfinite(x)) or (k != "time" and not k.endswith("_i") and (x.min() < -1.0 or x.max() > 6.0)):
            raise SimError(f"impossible result: {k} from {x.min():.4g} to {x.max():.4g}")
    if not plug_in and t0:
        a, b = (int(np.searchsorted(r["time"], q * t0)) for q in (0.7, 1.0))
        for k in ("latch_gate", "pg_n", "chg_out"):
            if abs(r[k][b] - r[k][a]) > 0.01:
                raise SimError(f"{k} has not settled: {r[k][a]:.4f} to {r[k][b]:.4f} V")
    return r


# ---- checks on the models ------------------------------------------------------------------------------------------
def selftest():
    """Simulated value against the datasheet point, for every model. Raises if one is out."""
    rows = []

    def check(what, got, want, tol):
        rows.append((what, got, want, abs(got / want - 1) <= tol))

    e = engine()
    for vgs, want in ((0.71, 250e-6), (0.79, 1e-3), (1.10, 0.45), (1.24, 1.6), (1.46, 5.3), (1.70, 10.2), (2.10, 19.7)):
        r = e.run("\n".join(["t", "Vs s 0 5", "Vd d 0 0", f"Vg g 0 {5 - vgs}", *pfet("x", "d", "g", "s", 0.0),
                             ".model body D(IS=1e-12)", ".end"]), "op", ["vd#branch"])
        check(f"Q1 drain current at VGS -{vgs} V, VDS -5 V (A)", float(r["vd#branch"][-1]), want, 0.05)
    for vgs, i, want in ((4.5, 1.0, 0.0267), (2.5, 1.0, 0.0335), (1.8, 1.0, 0.0445)):
        r = e.run("\n".join(["t", "Vs s 0 5", f"Id d 0 {i}", f"Vg g 0 {5 - vgs}", *pfet("x", "d", "g", "s", 0.0),
                             ".model body D(IS=1e-12)", ".nodeset v(d)=4.9", ".end"]), "op", ["d"])
        check(f"Q1 on-resistance at VGS -{vgs} V (ohm)", (5 - float(r["d"][-1])) / i, want, 0.08)
    for temp, vf, want in ((25, 0.155, 1e-4), (85, 0.055, 1e-4)):
        for v, w, what, tol in ((vf, want, "forward", 0.35), (-4.0, schottky(temp, False), "reverse", 0.05)):
            r = e.run("\n".join(["t", f"V1 a 0 {v}", "D1 a 0 m", f".model m D(IS={schottky(temp, False):.5g} N=1.05 RS=2 BV=100)",
                                 f".options temp={temp} tnom={temp} gmin=1e-14", ".end"]), "op", ["v1#branch"])
            check(f"BAT54C {what} current at {v} V, {temp} C (A)", abs(float(r["v1#branch"][-1])), w, tol)
    for temp, worst, v, want in ((25, False, 2, 6e-9), (25, False, 4, 80e-9), (85, False, 4, 230e-9), (25, True, 8, 10e-6)):
        r = e.run("\n".join(["t", "Vs s 0 8", "Vd d 0 8", f"Vg g 0 {8 - v}", *pfet("x", "d", "g", "s", 0.0, q1_igss(temp, worst)),
                             ".model body D(IS=1e-14)", ".options gmin=1e-15 abstol=1e-14", ".end"]), "op", ["vg#branch"])
        check(f"Q1 gate leakage at VGS -{v} V, {temp} C{', maximum' if worst else ''} (A)", float(r["vg#branch"][-1]), want, 0.03)
    # charge the capacitor model at a constant current and compare its slope with the curve
    r = e.run("\n".join(["t", "I1 0 a 0.1", *x5r_100u("x", "a", 1.0), "Rx1 a 0 1e9", ".end"]),
              "tran 1u 6m 0 1u uic", ["time", "a"])
    for v, loss in ((1.0, 0.05), (2.0, 0.23), (3.0, 0.40), (4.0, 0.55), (5.0, 0.64)):
        i = int(np.searchsorted(r["a"], v))
        c = 0.1 * (r["time"][i + 20] - r["time"][i - 20]) / (r["a"][i + 20] - r["a"][i - 20])
        check(f"100 uF capacitor at {v:.0f} V (uF)", c * 1e6, 100 * (1 - loss), 0.06)
    bad = [x for x in rows if not x[3]]
    for what, got, want, ok in rows:
        print(f"   {'ok ' if ok else 'BAD'} {what}: model {got:.4g}, datasheet {want:.4g}")
    if bad:
        raise SystemExit(f"{len(bad)} model check(s) failed")
    return rows


# ---- measurements --------------------------------------------------------------------------------------------------
def longest_above(t, x, limit):
    """Longest unbroken time x stays above limit. Crossings are interpolated, so the result does not depend on the samples."""
    best, start = 0.0, (t[0] if x[0] > limit else None)
    for k in range(1, len(t)):
        a, b = x[k - 1], x[k]
        if (a > limit) != (b > limit):
            cross = t[k - 1] + (limit - a) / (b - a) * (t[k] - t[k - 1])
            if b > limit:
                start = cross
            else:
                best, start = max(best, cross - start), None
    return best if start is None else max(best, t[-1] - start)


def junction_rise(t, p):
    """Upper estimate of Q1's heating: its whole energy as a square pulse at the peak power."""
    pk = float(np.max(p))
    if pk <= 0:
        return 0.0
    w = max(1e-5, float(np.trapezoid(np.clip(p, 0, None), t)) / pk)
    r = np.exp(np.interp(math.log(w), [math.log(a) for a, _ in Q1_RT], [math.log(b) for _, b in Q1_RT]))
    return pk * r * Q1_RTH


def inrush(c, max_step=None, **kw):
    """Trigger pressed at 1 ms and held, until VSYS is up. max_step limits the time step (default: 2 to 20 us, by R15 x C5)."""
    vals = {**{p.tag: p.value for p in active().design.build().parts}, **dict(c.parts)}
    tau = value(vals["R_SOFT"]) * value(vals["C_SOFT"])
    stop = max(8e-3, 1e-3 + 4 * tau)
    max_step = max_step or min(20e-6, max(2e-6, tau / 500))
    r = tran(c, stop, max_step, trig="time>1m ? 1 : 0", **kw)
    t, i = r["time"], r["vq1_i"]
    drop = r["vbat"] - r["chg_out"]
    top = r["vsys"][-1]
    t10, t90 = (t[int(np.argmax(r["vsys"] > k * top))] for k in (0.1, 0.9))
    on = r["chg_out"] - r["vsys"]
    limit = SC2_MIN if c.r_bat_out >= R_BAT_OUT_MAX else SC2_TYP
    after = t > 0.9e-3
    return r, {"q1_peak_a": float(i.max()), "bat_peak_a": float(r["vbatt_i"][after].max()),
               "drop_peak_mv": float(drop[after].max() * 1e3), "limit_mv": limit * 1e3,
               "over_us": longest_above(t[after], drop[after], limit) * 1e6,
               "rise_ms": float((t90 - t10) * 1e3), "up_ms": float((t90 - 1e-3) * 1e3), "vsys": float(top),
               "vbat_min": float(r["vbat"][after].min()), "v33": float(r["v33"][-1]),
               "q1_rise_c": float(junction_rise(t, on * i))}


NOW = ()                                                   # the values in design.py


def corners(parts):
    """Conditions that could each be the worst for inrush: a strong battery, either charger resistance, Q1's spread."""
    for q1 in ("min", "typ", "max"):
        for r_src in (0.08, 0.15, 0.30):
            for rb in (R_BAT_OUT_TYP, R_BAT_OUT_MAX):
                for cap in (0.8, 1.2):
                    yield Case(parts=parts, q1=q1, r_src=r_src, r_bat_out=rb, cap=cap)
