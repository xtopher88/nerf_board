"""Extra checks on a routed board that DRC does not make. Runs under KiCad's Python, from the project folder:

    & "C:\\Program Files\\KiCad\\10.0\\bin\\python.exe" -B tools\\route_audit.py <routed.kicad_pcb> [<board to compare with>]

Checks that the parts, pads and nets match the other board (pcb/ by default), In1 and the 3.3 V plane, the USB lines,
signals that use In2, vias in pads, through-holes against the pads on the other side (the engine does not check fixed
parts for this), and the battery marks against the battery connector's pads. tools/power_check.py checks the supply copper.
"""
import math
import sys
from collections import defaultdict
from pathlib import Path

import pcbnew

ROOT = Path(__file__).resolve().parents[1]
T = pcbnew.ToMM
F, IN1, IN2, BK = pcbnew.F_Cu, pcbnew.In1_Cu, pcbnew.In2_Cu, pcbnew.B_Cu
POWER = {"GND", "+3V3", "VBAT_IN", "VBAT", "CHG_OUT", "VSYS", "VLED", "VBUS"}
b = pcbnew.LoadBoard(sys.argv[1])
ref = pcbnew.LoadBoard(sys.argv[2] if len(sys.argv) > 2 else str(ROOT / "pcb" / "nerf_board.kicad_pcb"))
bad = 0


def pads(x):
    return sorted((f.GetReference(), p.GetNumber(), p.GetNetname(), round(p.GetPosition().x, -2), round(p.GetPosition().y, -2),
                   f.GetFPIDAsString().split(":")[-1]) for f in x.GetFootprints() for p in f.Pads())


def box(o):
    r = o.GetBoundingBox()
    return T(r.GetLeft()), T(r.GetTop()), T(r.GetRight()), T(r.GetBottom())


def gap(p, q):
    return math.hypot(max(p[0] - q[2], q[0] - p[2], 0), max(p[1] - q[3], q[1] - p[3], 0))


def check(what, ok, detail=""):
    global bad
    bad += not ok
    print(("ok    " if ok else "FAIL  ") + what, detail)


check("same parts, pads and nets as the other board", pads(b) == pads(ref), f"{len(pads(b))} pads")
tracks = [t for t in b.GetTracks() if t.GetClass() == "PCB_TRACK"]
vias = [t for t in b.GetTracks() if t.GetClass() == "PCB_VIA"]
check("no tracks on In1", not any(t.GetLayer() == IN1 for t in tracks))
for la, net in ((IN1, "GND"), (IN2, "+3V3")):
    z = [z for z in b.Zones() if z.IsOnLayer(la) and z.GetNetname() == net and not z.GetIsRuleArea()]
    n = sum(q.GetFilledPolysList(la).OutlineCount() for q in z)
    area = sum(abs(q.GetFilledPolysList(la).Area()) for q in z) / 1e12
    check(f"{net} on {b.GetLayerName(la)} is one piece", n == 1, f"{n} piece(s), {area:.0f} mm2")

use = defaultdict(float)
for t in tracks:
    if t.GetLayer() == IN2:
        use[t.GetNetname()] += T(t.GetLength())
print("      track on In2, mm:", {n: round(v, 1) for n, v in sorted(use.items(), key=lambda q: -q[1])})
check("no USB data, speaker or switching net on In2", not set(use) & {"USB_DP", "USB_DM", "MCU_DP", "MCU_DM", "SPK_P", "SPK_N", "BST_SW"})
for nets in (("USB_DP", "MCU_DP"), ("USB_DM", "MCU_DM")):
    print("      ", " + ".join(nets), "mm:", round(sum(T(t.GetLength()) for t in tracks if t.GetNetname() in nets), 1),
          "vias:", sum(v.GetNetname() in nets for v in vias))

hit = []
for f in b.GetFootprints():
    for h in f.Pads():
        if h.GetDrillSize().x:
            for g in b.GetFootprints():
                if g.GetReference() != f.GetReference():
                    for q in g.Pads():
                        d = gap(box(h), box(q))
                        if d < 0.2 and not (h.GetNetname() and h.GetNetname() == q.GetNetname()):
                            hit.append((f.GetReference(), h.GetNumber() or "peg", round(d, 2), g.GetReference(), q.GetNumber()))
check("through-holes clear of the pads on the other side", not hit, hit or "")
inpad = []
for v in vias:
    p, r = (T(v.GetPosition().x), T(v.GetPosition().y)), T(v.GetDrill()) / 2
    for f in b.GetFootprints():
        for q in f.Pads():
            if q.GetAttribute() == pcbnew.PAD_ATTRIB_SMD and gap((*p, *p), box(q)) < r:
                inpad.append((f.GetReference(), q.GetNumber(), v.GetNetname()))
check("no via holes in surface pads", not inpad, inpad or "")

bat = next(f for f in b.GetFootprints() if f.GetValue() == "BATTERY")
line = {p.GetNetname(): p.GetPosition() for p in bat.Pads() if p.GetNumber() in ("1", "3")}
marks = {d.GetText(): d for d in b.GetDrawings() if isinstance(d, pcbnew.PCB_TEXT) and d.GetText() in ("+", "-")}
if marks:
    for m, net in (("+", "VBAT_IN"), ("-", "GND")):
        c = marks[m].GetEffectiveTextShape().BBox().Centre()
        mine = math.hypot(T(c.x - line[net].x), T(c.y - line[net].y))
        other = min(math.hypot(T(c.x - q.x), T(c.y - q.y)) for n, q in line.items() if n != net)
        check(f"battery mark {m} is nearest its own pin, {net}", mine < other, f"{mine:.1f} mm, {b.GetLayerName(marks[m].GetLayer())}")
else:
    print("      no + and - marks on the silkscreen")
print(len(tracks), "tracks,", len(vias), "vias;", sum(f.IsFlipped() for f in b.GetFootprints()), "of", len(list(b.GetFootprints())),
      "parts on the back; shortest track width", min(round(T(t.GetWidth()), 3) for t in tracks))
sys.exit(bad)
