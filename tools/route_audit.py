"""Extra checks on a routed board that DRC does not make. Runs under KiCad's Python, from the project folder:

    & "C:\\Program Files\\KiCad\\10.0\\bin\\python.exe" -B tools\\route_audit.py <routed.kicad_pcb> [<board to compare with>]

Checks that the parts, pads and nets match the other board (pcb/ by default), In1 and the 3.3 V plane, the USB lines,
signals that use In2, copper under USB-C's metal shell, vias in pads, through-holes against the pads on the other side (the engine does not check fixed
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
check("no USB data, speaker or switching net on In2", not set(use) & {"USB_DP", "USB_DM", "ESD_DP", "ESD_DM", "MCU_DP", "MCU_DM", "SPK_P", "SPK_N", "BST_SW"})
for nets in (("USB_DP", "ESD_DP", "MCU_DP"), ("USB_DM", "ESD_DM", "MCU_DM")):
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
                inpad.append((f.GetReference(), q.GetNumber(), v.GetNetname(), f.GetValue().startswith("WROOM") and q.GetNumber() == "41"))
epad = [q for q in inpad if q[3]]
check("no via holes in surface pads, except the module's centre pad", len(epad) == len(inpad), [q for q in inpad if not q[3]] or "")
mod = next(f for f in b.GetFootprints() if f.GetValue().startswith("WROOM"))
ep = next(box(q) for q in mod.Pads() if q.GetNumber() == "41" and T(q.GetSize().x) > 1)
close = sum(0 < gap((T(v.GetPosition().x), T(v.GetPosition().y)) * 2, ep) < 1.5 for v in vias if v.GetNetname() == "GND")
print("       ground vias within 1.5 mm outside the module's centre pad:", close)
check("the module's centre pad has at least 4 ground vias", len(epad) >= 4 and all(q[2] == "GND" for q in epad), len(epad))

# USB-C's grounded shell may touch the solder mask, so only ground copper may be under it, on its side
usb = next(f for f in b.GetFootprints() if f.GetValue().startswith("TYPE-C"))
fab, cu = (pcbnew.B_Fab, BK) if usb.IsFlipped() else (pcbnew.F_Fab, F)
r = [box(g) for g in usb.GraphicalItems() if g.GetLayer() == fab and g.GetClass() != "PCB_TEXT"]
x0, y0, x1, y1 = min(q[0] for q in r), min(q[1] for q in r), max(q[2] for q in r), max(q[3] for q in r)
row = [box(q) for q in usb.Pads() if q.GetAttribute() == pcbnew.PAD_ATTRIB_SMD]
r0, r1 = min(q[1] for q in row), max(q[3] for q in row)
y0, y1 = (r1 + 1.0, y1) if r0 < (y0 + y1) / 2 else (y0, r0 - 1.0)         # tracks may pass just behind the row of pins
shell = (x0, y0, x1, y1)
under = [(t.GetNetname(), t.GetClass(), round(T(t.GetPosition().x), 1), round(T(t.GetPosition().y), 1)) for t in b.GetTracks()
         if t.GetNetname() != "GND" and (t.GetClass() == "PCB_VIA" or t.GetLayer() == cu) and gap(box(t), shell) <= 0]
poly = pcbnew.SHAPE_POLY_SET()
poly.NewOutline()
for x, y in ((x0, y0), (x1, y0), (x1, y1), (x0, y1)):
    poly.Append(pcbnew.FromMM(x), pcbnew.FromMM(y))
for z in b.Zones():
    if z.IsOnLayer(cu) and not z.GetIsRuleArea() and z.GetNetname() != "GND":
        q = pcbnew.SHAPE_POLY_SET(z.GetFilledPolysList(cu))
        q.BooleanIntersection(poly)
        if q.OutlineCount() and q.Area() > 0:
            under.append((z.GetNetname(), "pour", round(q.Area() / 1e12, 2)))
check("only ground copper under USB-C's shell", not under, under or f"{x1 - x0:.1f} x {y1 - y0:.1f} mm")

# Room to take a plug out, on the contact side. It was set for Hirose's DF57H plugs, which are levered out there. How Molex's
# Pico-EZmate plugs come out is not known yet, so the same area is kept. Parts over 0.65 mm high there get in the way
LOW = ("R_0402", "C_0402", "D_SOD-882", "SOT-563", "SOT-666", "R_0603", "Fuse_0603", "TestPoint")
near = []
for f in b.GetFootprints():
    if "Pico-EZmate" in f.GetFPIDAsString():
        pins = [box(q) for q in f.Pads() if q.GetNumber() != "MP"]
        side = 1 if T(f.GetPosition().x) < (T(b.GetBoardEdgesBoundingBox().GetLeft()) + T(b.GetBoardEdgesBoundingBox().GetRight())) / 2 else -1
        xs = sorted((T(f.GetPosition().x) + side * 2.525, T(f.GetPosition().x) + side * 3.55))       # the DF57H plug's overhang, then 1 mm
        zone = (xs[0], min(q[1] for q in pins) - 0.3, xs[1], max(q[3] for q in pins) + 0.3)
        for g in b.GetFootprints():
            if g is not f and g.IsFlipped() == f.IsFlipped() and not any(k in g.GetFPIDAsString() for k in LOW):
                r = [box(i) for i in g.GraphicalItems() if i.GetLayer() in (pcbnew.F_Fab, pcbnew.B_Fab) and i.GetClass() != "PCB_TEXT"]
                body = (min(q[0] for q in r), min(q[1] for q in r), max(q[2] for q in r), max(q[3] for q in r))
                if gap(body, zone) <= 0:
                    near.append((f.GetValue(), g.GetReference(), g.GetValue()))
check("no tall part within 1 mm of where a plug is taken out", not near, near or "")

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
