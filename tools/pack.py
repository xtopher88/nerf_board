"""Pack the parts that are not product anchors onto a very full board, by simulated annealing.

    C:\\Projects\\AI_Design\\kicad_builder\\.venv\\Scripts\\python.exe -B tools\\pack.py [--runs 8] [--steps 40] [--keep TAG ...]

kicad_builder's own placer cannot fill a board this tightly. This one reads the product anchors from board.yaml, asks the engine for
every other part's real courtyard and pads on both sides (by probing two scratch copies, so pcb/ is never touched), and
moves, turns, swaps and flips the parts until no courtyards overlap and the links below are short. Through-hole pads block the
other side too. It writes build/pack/anchors.yaml, to paste into board.yaml after "# From here on". Nothing is
applied by itself. Check the result with `build` on a copy, KiCad's DRC and tools/route.py.

numba and numpy come from uv, so kicad_builder's environment is not changed.
"""
import argparse
import json
import math
import os
import re
import shutil
import subprocess
import sys
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ENGINE = Path(r"C:\Projects\AI_Design\kicad_builder")
OUT = ROOT / "build" / "pack"
MARK = "    # From here on"                   # everything in `anchors:` after this line was written by this script

# ---- what the board needs (tags). Edit these, not the positions ------------------------------------------------------
# Where a part may go: the sides, and a box x0, x1, z0, z1 for its courtyard. Anything else: both sides, whole board.
BACK = ("B",)
FRONT = ("F",)
SIDES = {"U_AMP": BACK, "C_AMP": BACK, "C_AMP_BULK": BACK,
         "D_SW_TRIG": BACK, "D_SW_MODE": BACK, "D_CLK": BACK, "D_DATA": BACK, "U_LS": BACK, "R_CLK": BACK, "R_DATA": BACK,
         "C_LS_A": BACK, "C_LS_B": BACK, "C_MCU_HF": BACK, "C_MCU_BULK": BACK, "C_EN": BACK, "D_STATUS": FRONT}
# Parts that must be on the same side as the first one
TOGETHER = [("U_CHG", "C_CHG_IN", "C_CHG_OUT", "C_CHG_BAT", "R_ISET", "R_TMR", "R_CHG_ILIM"),
            ("U_BOOST", "L_BOOST", "C_BST_IN", "C_BST_OUT1", "C_BST_OUT2", "R_FB_TOP", "R_FB_BOT"),
            ("U_LDO", "C_LDO_IN", "C_LDO_OUT"), ("U_IMU", "C_IMU_VDD", "C_IMU_VDDIO"), ("R_STATUS", "D_STATUS"),
            ("Q_PWR", "C_VSYS", "C_SOFT")]
# Short links: weight, (tag, pad), (tag, pad). The cost is weight x the Manhattan distance between the pads.
LINKS = [
    # boost converter: the hot loop is VOUT, its capacitor and GND. SW as small as possible, and feedback at the FB pin
    (9, ("C_BST_OUT1", 1), ("U_BOOST", 6)), (9, ("C_BST_OUT1", 2), ("U_BOOST", 4)), (9, ("L_BOOST", 2), ("U_BOOST", 5)),
    (6, ("C_BST_IN", 1), ("U_BOOST", 3)), (6, ("C_BST_IN", 2), ("U_BOOST", 4)), (3, ("L_BOOST", 1), ("C_BST_IN", 1)),
    (5, ("R_FB_TOP", 2), ("U_BOOST", 1)), (5, ("R_FB_BOT", 1), ("U_BOOST", 1)), (4, ("C_BST_OUT2", 1), ("C_BST_OUT1", 1)),
    (4, ("C_BST_OUT2", 2), ("C_BST_OUT1", 2)),
    # charger
    (6, ("C_CHG_IN", 1), ("U_CHG", 13)), (6, ("C_CHG_OUT", 1), ("U_CHG", 10)), (6, ("C_CHG_BAT", 1), ("U_CHG", 3)),
    (3, ("R_ISET", 1), ("U_CHG", 16)), (3, ("R_TMR", 1), ("U_CHG", 14)), (3, ("R_CHG_ILIM", 1), ("U_CHG", 12)),
    (3, ("Q_PWR", 2), ("C_CHG_OUT", 1)), (3, ("F_BAT", 2), ("C_CHG_BAT", 1)), (6, ("F_BAT", 1), ("J_BAT", 1)),
    (3, ("C_VSYS", 1), ("Q_PWR", 3)), (2, ("C_SOFT", 2), ("Q_PWR", 1)), (2, ("C_SOFT", 1), ("Q_PWR", 2)),
    # regulator, amplifier, IMU, level shifter
    (5, ("C_LDO_IN", 1), ("U_LDO", 1)), (5, ("C_LDO_OUT", 1), ("U_LDO", 5)), (2, ("C_LDO_IN", 2), ("U_LDO", 2)),
    (7, ("C_AMP", 1), ("U_AMP", 8)), (4, ("C_AMP_BULK", 1), ("U_AMP", 7)), (4, ("U_AMP", 9), ("J_SPK", 1)),
    (4, ("U_AMP", 10), ("J_SPK", 2)), (2, ("R_AMP_SD", 2), ("U_AMP", 4)),
    (5, ("C_IMU_VDD", 1), ("U_IMU", 8)), (5, ("C_IMU_VDDIO", 1), ("U_IMU", 5)),
    (5, ("C_LS_A", 1), ("U_LS", 1)), (5, ("C_LS_B", 1), ("U_LS", 8)),
    # ESD protection at the connectors, series resistors at what drives them
    (6, ("D_CLK", 1), ("J_LED", 2)), (6, ("D_DATA", 1), ("J_LED", 3)), (3, ("R_CLK", 1), ("U_LS", 7)), (3, ("R_DATA", 1), ("U_LS", 6)),
    (6, ("D_SW_TRIG", 1), ("J_TRIG", 1)), (6, ("D_SW_MODE", 1), ("J_MODE", 1)), (2, ("C_MODE", 1), ("U_MCU", 33)),
    # module: decoupling and reset filter at pins 2 and 3, sense capacitor at its ADC pin
    (8, ("C_MCU_HF", 1), ("U_MCU", 2)), (6, ("C_MCU_BULK", 1), ("U_MCU", 2)), (5, ("C_EN", 1), ("U_MCU", 3)),
    (3, ("C_VS", 1), ("U_MCU", 17)), (2, ("R_VS_BOT", 1), ("R_VS_TOP", 2)), (1, ("TH_BOARD", 1), ("J_BAT", 3)),
]
# Keep apart: weight, tag, distance between centres (either side of the board), tags
APART = [(6, "TH_BOARD", 7.0, ("U_CHG", "U_BOOST", "L_BOOST", "U_LDO", "Q_PWR")), (3, "U_IMU", 4.0, ("L_BOOST", "U_CHG")),
         (4, "U_AMP", 4.5, ("L_BOOST",))]
# Keep away from the antenna: shortest distance from the part's origin to the top edge
FROM_TOP = {"U_BOOST": 4.5, "L_BOOST": 5.0, "U_AMP": 3.0}
NET_W = {"VSYS": 1.2, "CHG_OUT": 1.2, "VBAT": 1.5, "VBUS": 1.2, "VLED": 1.2, "BST_SW": 6.0, "BST_FB": 3.0, "USB_DP": 2.0,
         "USB_DM": 2.0, "VBAT_IN": 4.0, "CHG_ISET": 2.0, "CHG_TMR": 2.0, "CHG_ILIM": 2.0}
PLANES = ("GND", "+3V3")
FLIP = 1.5                                  # mm of link added when a link's ends are on different sides: it needs vias
GAP = 0.05                                  # courtyard to courtyard
EDGE = 0.08                                 # courtyard to board edge
CORNER = 0.4                                # square kept clear at each corner, for the 1 mm radius
GRID = 0.05
HOLE_OK = ("U_MCU", "J_USB")                # ground thermal vias may come out under these parts' bodies, but not their pads


def probe(side):
    """place_input.json from a scratch copy of the project in which every region is on this side."""
    d = OUT / f"probe_{side}"
    shutil.rmtree(d, ignore_errors=True)
    (d / "pcb").mkdir(parents=True)
    for f in ("design.py", "mcu.py", "sch_layout.py"):
        shutil.copy(ROOT / f, d)
    t = (ROOT / "board.yaml").read_text(encoding="utf-8")
    if MARK in t:
        a = t.index(MARK)
        t = t[:a] + t[t.index("\n  #", a + 5) + 1 if "\n  # " in t[a + 5:] else len(t):]
    t = re.sub(r"(?m)^(    [a-z_]+: +\[)[FB],", rf"\g<1>{side},", t)
    (d / "board.yaml").write_text(t, encoding="utf-8")
    r = subprocess.run([sys.executable, "-B", "-m", "kicad_builder", str(d), "build"], cwd=ENGINE, capture_output=True, text=True,
                       env={**os.environ, "PYTHONIOENCODING": "utf-8"}, encoding="utf-8")
    f = d / "build" / "place_input.json"
    if not f.exists():
        raise SystemExit(r.stdout[-2000:] + r.stderr[-2000:])
    return json.loads(f.read_text())


def anneal(args):
    """One run. Returns (score, overlap, {tag: (side, x, z, rot)})."""
    data_f, data_b, seed, steps = args
    import numpy as np
    from numba import njit

    inp = {"F": data_f, "B": data_b}
    refs = [r for r in data_f["design_order"] if r in data_f["free"]]
    tag = {r: data_f["free"][r]["tag"] for r in refs}
    ref_of = {t: r for r, t in tag.items()}
    idx = {t: i for i, t in enumerate(tag[r] for r in refs)}
    n = len(refs)
    ex0, ez0, ex1, ez1 = data_f["edge"]

    # geometry: side (0 F, 1 B) x rotation
    box = np.zeros((n, 2, 4, 4))
    tail = np.full((n, 2, 4, 4), np.nan)
    npad = max(len(data_f["free"][r]["geo"]["0"]["pads"]) for r in refs)
    px = np.zeros((n, 2, 4, npad, 2))
    padkey = []
    for i, r in enumerate(refs):
        for s, side in enumerate("FB"):
            for k, rot in enumerate((0, 90, 180, 270)):
                g = inp[side]["free"][r]["geo"][str(rot)]
                box[i, s, k] = g["box"]
                for j, p in enumerate(g["pads"]):
                    px[i, s, k, j] = p[2], p[3]
                th = [p for p in g["pads"] if len(p) > 6 and p[6]]
                if th:
                    tail[i, s, k] = [min(p[2] - p[4] / 2 for p in th) - .25, min(p[3] - p[5] / 2 for p in th) - .25,
                                     max(p[2] + p[4] / 2 for p in th) + .25, max(p[3] + p[5] / 2 for p in th) + .25]
        padkey.append([(p[0], p[1]) for p in data_f["free"][r]["geo"]["0"]["pads"]])

    # fixed obstacles: side, box, whether it also stops holes from the other side
    obs = []
    skip = {tuple(round(v, 3) for v in f["box"]) for f in data_f["fixed"].values() if f["tag"] in HOLE_OK}
    for s, side in enumerate("FB"):
        for b in inp[side]["occ"][side]:
            obs.append((s, *b, 0.0 if tuple(round(v, 3) for v in b) in skip or b[3] - b[1] > 20 else 1.0))
    for s in (0, 1):                        # the rounded corners
        for cx, cz in ((ex0, ez0), (ex1 - CORNER, ez0), (ex0, ez1 - CORNER), (ex1 - CORNER, ez1 - CORNER)):
            obs.append((s, cx, cz, cx + CORNER, cz + CORNER, 0.0))
    for f in data_f["fixed"].values():      # the module's pads, for holes only
        if f["tag"] in HOLE_OK:
            for p in f["pads"]:
                obs.append((2.0 + (0 if f["side"] == "F" else 1), p[2] - p[4] / 2 - .25, p[3] - p[5] / 2 - .25,
                            p[2] + p[4] / 2 + .25, p[3] + p[5] / 2 + .25, 1.0))
    obs = np.array(obs, float)

    # pads by key, as (part, pad index) or a fixed point
    fixed_pts = {(f["tag"], str(p[0])): (p[2], p[3], 0.0 if f["side"] == "F" else 1.0) for f in data_f["fixed"].values() for p in f["pads"]}

    def end(t, num):
        if t in idx:
            i = idx[t]
            return i, next(j for j, (a, _) in enumerate(padkey[i]) if a == str(num)), (0.0, 0.0, 0.0)
        return -1, 0, fixed_pts[(t, str(num))]
    la, lf = [], []
    for w, a, b in LINKS:
        ia, ja, fa = end(*a)
        ib, jb, fb = end(*b)
        if ia < 0:
            ia, ja, fa, ib, jb, fb = ib, jb, fb, ia, ja, fa
        la.append((ia, ja, ib, jb))
        lf.append((w, *fb))
    la, lf = np.array(la, np.int64), np.array(lf, float)

    nets = {}
    for i in range(n):
        for j, (_, net) in enumerate(padkey[i]):
            if net and net not in PLANES and not net.startswith("unconnected-"):
                nets.setdefault(net, [[], []])[0].append((i, j))
    for f in data_f["fixed"].values():
        for p in f["pads"]:
            if p[1] in nets:
                nets[p[1]][1].append((p[2], p[3], 0.0 if f["side"] == "F" else 1.0))
    names = sorted(m for m, (a, b) in nets.items() if len(a) + len(b) > 1)
    start, pins, pf = [0], [], []
    for m in names:
        for i, j in nets[m][0]:
            pins.append((i, j))
            pf.append((0, 0, 0))
        for q in nets[m][1]:
            pins.append((-1, 0))
            pf.append(q)
        start.append(len(pins))
    start, pins, pf = np.array(start), np.array(pins, np.int64), np.array(pf, float)
    nw = np.array([NET_W.get(m, 1.0) for m in names])
    of = [[] for _ in range(n)]
    for k, m in enumerate(names):
        for i in {i for i, _ in nets[m][0]}:
            of[i].append(k)
    mo = max(map(len, of))
    ofn = np.array([o + [-1] * (mo - len(o)) for o in of])
    ap = np.array([(w, idx[a], d, idx[b] if b in idx else -1) for w, a, d, bs in APART for b in bs], float)

    zmax = np.full(n, 1e9)
    for t, gap in FROM_TOP.items():
        zmax[idx[t]] = ez1 - gap

    # sides
    lead = np.arange(n)
    for g in TOGETHER:
        for t in g[1:]:
            lead[idx[t]] = idx[g[0]]
    may = np.ones((n, 2), np.int64)
    for t, s in SIDES.items():
        i = idx[t]
        may[i] = (1 if "F" in s else 0, 1 if "B" in s else 0)
    for i in range(n):
        for k in (0, 1):
            may[lead[i], k] &= may[i, k]
    rng = np.random.default_rng(seed)
    pos = np.zeros((n, 2))
    rot = np.zeros(n, np.int64)
    side = np.zeros(n, np.int64)
    for i in range(n):
        if lead[i] == i:
            opts = [k for k in (0, 1) if may[i, k]]
            side[i] = opts[rng.integers(len(opts))]
    side = side[lead]
    for i in range(n):
        pos[i] = rng.uniform(ex0 + 1, ex1 - 1), rng.uniform(ez0 + 1, ez1 - 1 if side[i] else ez1 - 20.5)

    @njit(cache=False)
    def ov(a0, a1, a2, a3, b0, b1, b2, b3, gap):
        dx = min(a2, b2) - max(a0, b0) + gap
        dz = min(a3, b3) - max(a1, b1) + gap
        if dx <= 1e-9 or dz <= 1e-9:
            return 0.0
        return dx * dz + 0.6 * min(dx, dz)

    @njit(cache=False)
    def overlap(i, pos, rot, side, box, tail, obs, n, e, GAP, EDGE):
        s = side[i]
        b = box[i, s, rot[i]]
        x0, z0, x1, z1 = b[0] + pos[i, 0], b[1] + pos[i, 1], b[2] + pos[i, 0], b[3] + pos[i, 1]
        c = 0.0
        for q in (e[0] + EDGE - x0, e[1] + EDGE - z0, x1 - e[2] + EDGE, z1 - e[3] + EDGE):
            if q > 1e-9:
                c += 2 * q
        t = tail[i, s, rot[i]]
        ht = not np.isnan(t[0])
        for k in range(obs.shape[0]):
            if obs[k, 0] == s:
                c += ov(x0, z0, x1, z1, obs[k, 1], obs[k, 2], obs[k, 3], obs[k, 4], GAP)
            elif ht and obs[k, 5] > 0 and (obs[k, 0] == 1 - s or obs[k, 0] == 3 - s):
                c += ov(t[0] + pos[i, 0], t[1] + pos[i, 1], t[2] + pos[i, 0], t[3] + pos[i, 1],
                        obs[k, 1], obs[k, 2], obs[k, 3], obs[k, 4], 0.0)
        for j in range(n):
            if j == i:
                continue
            sj = side[j]
            bj = box[j, sj, rot[j]]
            if sj == s:
                c += ov(x0, z0, x1, z1, bj[0] + pos[j, 0], bj[1] + pos[j, 1], bj[2] + pos[j, 0], bj[3] + pos[j, 1], GAP)
            else:
                if ht:
                    c += ov(t[0] + pos[i, 0], t[1] + pos[i, 1], t[2] + pos[i, 0], t[3] + pos[i, 1],
                            bj[0] + pos[j, 0], bj[1] + pos[j, 1], bj[2] + pos[j, 0], bj[3] + pos[j, 1], 0.0)
                tj = tail[j, sj, rot[j]]
                if not np.isnan(tj[0]):
                    c += ov(x0, z0, x1, z1, tj[0] + pos[j, 0], tj[1] + pos[j, 1], tj[2] + pos[j, 0], tj[3] + pos[j, 1], 0.0)
        return c

    @njit(cache=False)
    def wire(i, pos, rot, side, px, ofn, start, pins, pf, nw, la, lf, ap, FLIP, zmax):
        c = 20.0 * max(0.0, pos[i, 1] - zmax[i])
        for q in range(ofn.shape[1]):
            k = ofn[i, q]
            if k < 0:
                break
            x0, x1, z0, z1, s0, s1 = 1e9, -1e9, 1e9, -1e9, 2.0, -1.0
            for m in range(start[k], start[k + 1]):
                a = pins[m, 0]
                if a >= 0:
                    x = pos[a, 0] + px[a, side[a], rot[a], pins[m, 1], 0]
                    z = pos[a, 1] + px[a, side[a], rot[a], pins[m, 1], 1]
                    s = float(side[a])
                else:
                    x, z, s = pf[m, 0], pf[m, 1], pf[m, 2]
                x0, x1, z0, z1, s0, s1 = min(x0, x), max(x1, x), min(z0, z), max(z1, z), min(s0, s), max(s1, s)
            c += nw[k] * (x1 - x0 + z1 - z0 + (1.0 if s1 != s0 else 0.0))
        for k in range(la.shape[0]):
            a, ja, b, jb = la[k]
            if a != i and b != i:
                continue
            xa, za = pos[a, 0] + px[a, side[a], rot[a], ja, 0], pos[a, 1] + px[a, side[a], rot[a], ja, 1]
            if b >= 0:
                xb, zb, sb = pos[b, 0] + px[b, side[b], rot[b], jb, 0], pos[b, 1] + px[b, side[b], rot[b], jb, 1], float(side[b])
            else:
                xb, zb, sb = lf[k, 1], lf[k, 2], lf[k, 3]
            c += lf[k, 0] * (abs(xa - xb) + abs(za - zb) + (FLIP if sb != side[a] else 0.0))
        for k in range(ap.shape[0]):
            a, b = int(ap[k, 1]), int(ap[k, 3])
            if b < 0 or (a != i and b != i):
                continue
            d = np.hypot(pos[a, 0] - pos[b, 0], pos[a, 1] - pos[b, 1])
            if d < ap[k, 2]:
                c += ap[k, 0] * (ap[k, 2] - d)
        return c

    @njit(cache=False)
    def run(seed, total, pos, rot, side, lead, may, box, tail, obs, px, ofn, start, pins, pf, nw, la, lf, ap, e, GAP, EDGE, FLIP, GRID, zmax):
        np.random.seed(seed)
        n = pos.shape[0]
        op, orr, os_ = pos.copy(), rot.copy(), side.copy()
        ch = np.zeros(n, np.int64)
        for it in range(total):
            f = it / total
            T = 25.0 * (0.012 / 25.0) ** f
            K = 1.5 * (6000.0 / 1.5) ** min(1.0, f / 0.9)
            reach = 0.1 + 12.0 * (1 - f) ** 2
            u = np.random.random()
            m = 0
            i = np.random.randint(n)
            j = -1
            if u < 0.62 or (u >= 0.97 and f > 0.75):
                ch[0] = i
                m = 1
            elif u < 0.78:
                ch[0] = i
                m = 1
            elif u < 0.92:
                j = np.random.randint(n)
                if j == i or side[i] != side[j]:
                    continue
                ch[0], ch[1] = i, j
                m = 2
            else:                                              # flip a part and everything that must be on its side
                i = lead[i]
                ns = 1 - side[i]
                if not may[i, ns]:
                    continue
                for k in range(n):
                    if lead[k] == i:
                        ch[m] = k
                        m += 1
                if m > 1 and f > 0.6:
                    continue
            old = 0.0
            for q in range(m):
                k = ch[q]
                old += K * overlap(k, pos, rot, side, box, tail, obs, n, e, GAP, EDGE) + \
                    wire(k, pos, rot, side, px, ofn, start, pins, pf, nw, la, lf, ap, FLIP, zmax)
            for q in range(m):
                k = ch[q]
                op[k, 0], op[k, 1], orr[k], os_[k] = pos[k, 0], pos[k, 1], rot[k], side[k]
            if u < 0.62 or (u >= 0.97 and f > 0.75):
                dx, dz = np.random.normal() * reach * 0.4, np.random.normal() * reach * 0.4
                if np.random.random() < 0.5:
                    if np.random.random() < 0.5:
                        dx = 0.0
                    else:
                        dz = 0.0
                pos[i, 0] = np.round((pos[i, 0] + dx) / GRID) * GRID
                pos[i, 1] = np.round((pos[i, 1] + dz) / GRID) * GRID
            elif u < 0.78:
                rot[i] = np.random.randint(4)
            elif u < 0.92:
                for c in range(2):
                    v = pos[i, c]
                    pos[i, c] = pos[j, c]
                    pos[j, c] = v
            else:
                for q in range(m):
                    k = ch[q]
                    side[k] = 1 - side[k]
                if side[i] == 0:                               # the front only has room below the module
                    dz = np.random.uniform(e[1] + 2.0, e[3] - 21.0) - pos[i, 1]
                    for q in range(m):
                        pos[ch[q], 1] = np.round((pos[ch[q], 1] + dz) / GRID) * GRID
            new = 0.0
            for q in range(m):
                k = ch[q]
                new += K * overlap(k, pos, rot, side, box, tail, obs, n, e, GAP, EDGE) + \
                    wire(k, pos, rot, side, px, ofn, start, pins, pf, nw, la, lf, ap, FLIP, zmax)
            if new > old and np.random.random() >= np.exp((old - new) / T):
                for q in range(m):
                    k = ch[q]
                    pos[k, 0], pos[k, 1], rot[k], side[k] = op[k, 0], op[k, 1], orr[k], os_[k]
        o = 0.0
        w = 0.0
        for k in range(n):
            o += overlap(k, pos, rot, side, box, tail, obs, n, e, GAP, EDGE)
            w += wire(k, pos, rot, side, px, ofn, start, pins, pf, nw, la, lf, ap, FLIP, zmax)
        return o, w

    e = np.array([ex0, ez0, ex1, ez1])
    o, w = run(seed, steps * 1_000_000, pos, rot, side, lead, may, box, tail, obs, px, ofn, start, pins, pf, nw, la, lf, ap,
               e, GAP, EDGE, FLIP, GRID, zmax)
    bad = [tag[refs[i]] for i in range(n) if overlap(i, pos, rot, side, box, tail, obs, n, e, GAP, EDGE) > 1e-6]
    out = {tag[refs[i]]: ("FB"[side[i]], round(pos[i, 0], 3), round(pos[i, 1], 3), int(rot[i]) * 90) for i in range(n)}
    links = []
    for k, (wt, a, b) in enumerate(LINKS):
        ia, ja, ib, jb = la[k]
        pa = pos[ia] + px[ia, side[ia], rot[ia], ja]
        pb = pos[ib] + px[ib, side[ib], rot[ib], jb] if ib >= 0 else lf[k, 1:3]
        sb = side[ib] if ib >= 0 else int(lf[k, 3])
        links.append((round(float(abs(pa - pb).sum()), 2), "same side" if sb == side[ia] else "FLIPPED", a, b))
    return float(w), float(o), bad, out, links


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--runs", type=int, default=8)
    ap.add_argument("--steps", type=int, default=40, help="millions of moves in each run")
    ap.add_argument("--seed", type=int, default=0)
    ap.add_argument("--inputs", nargs=2, help="(used by this script itself)")
    a = ap.parse_args()
    if not a.inputs:
        OUT.mkdir(parents=True, exist_ok=True)
        for s in "FB":
            (OUT / f"input_{s}.json").write_text(json.dumps(probe(s)))
        uv = shutil.which("uv")
        if not uv:
            raise SystemExit("needs uv on the PATH (it supplies numba)")
        raise SystemExit(subprocess.call([uv, "run", "--no-project", "--python", "3.12", "--with", "numba", "--with", "numpy", "python", "-B",
                                          __file__, "--runs", str(a.runs), "--steps", str(a.steps), "--seed", str(a.seed),
                                          "--inputs", str(OUT / "input_F.json"), str(OUT / "input_B.json")], cwd=OUT,
                                         env={**os.environ, "OPENBLAS_NUM_THREADS": "1", "NUMBA_NUM_THREADS": "1"}))
    f, b = (json.loads(Path(p).read_text()) for p in a.inputs)
    with ProcessPoolExecutor(max_workers=min(a.runs, 20, max(1, (os.cpu_count() or 4) * 2 // 3))) as ex:
        res = list(ex.map(anneal, [(f, b, a.seed + k, a.steps) for k in range(a.runs)]))
    res.sort(key=lambda r: (len(r[2]), r[0]))
    for k, (w, o, bad, _, _) in enumerate(res):
        print(f"run {k}: cost {w:.0f}, overlap {o:.3f}, parts overlapping: {bad or 'none'}")
    (OUT / "runs.json").write_text(json.dumps([{"cost": w, "overlap": o, "bad": bad, "pos": p} for w, o, bad, p, _ in res]))
    w, o, bad, out, links = res[0]
    lines = [MARK + ": written by tools/pack.py. Change what it is told, not these numbers.\n"]
    for t, (s, x, z, r) in out.items():
        lines.append(f"    {t + ':':<13} {{side: {s}, x: {x:.2f}, z: {z:.2f}, rot: {r}, mode: origin}}\n")
    (OUT / "anchors.yaml").write_text("".join(lines), encoding="utf-8")
    print("longest links:")
    for d, s, p, q in sorted(links, reverse=True, key=lambda v: v[0])[:14]:
        print(f"   {d:5.2f} mm  {s:<9} {p} - {q}")
    print("links that change side:", [f"{p[0]}-{q[0]}" for d, s, p, q in links if s == "FLIPPED"])
    print("->", OUT / "anchors.yaml")


if __name__ == "__main__":
    main()
