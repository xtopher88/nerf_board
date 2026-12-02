"""Runs under KiCad's Python, on the copy that tools/route.py makes.

  route_kicad.py place <dir>     move board.kicad_pcb's parts to pos.json's positions (for tools/explore.py)
  route_kicad.py dump <dir>      write items.json for tools/maze.py from board.kicad_pcb
  route_kicad.py finish <dir>    add maze.json's tracks and vias, the planes and the pours, and write routed.kicad_pcb
  route_kicad.py report <dir>    print a summary of the routed copper as JSON

Layers: F.Cu and B.Cu parts and signals, In1 solid GND, In2 +3V3. In2 also carries wide power tracks, each widened into a
pour. Nothing here depends on where the parts are, so a new placement needs no changes.
"""
import json
import math
import re
import sys
from collections import defaultdict
from pathlib import Path

import pcbnew

sys.path.insert(0, str(Path(__file__).parent))
from pack_blocks import ESCAPES, STUBS                                  # noqa: E402

MM, TO = pcbnew.FromMM, pcbnew.ToMM
F, BK, IN1, IN2 = pcbnew.F_Cu, pcbnew.B_Cu, pcbnew.In1_Cu, pcbnew.In2_Cu
LAYERS = (F, BK, IN2)                                                   # maze.py's layers 0, 1 and 2

# ---- what the board needs ----------------------------------------------------------------------------------------------
# Width class of each net in maze.py: 2 = 0.6 mm (and may use In2), 1 = 0.3 mm. Everything else is 0.15 mm.
WIDE = {"VBAT_IN": 2, "VBAT": 2, "CHG_OUT": 2, "VSYS": 2, "VLED": 2, "BST_SW": 2, "VBUS": 1, "SPK_P": 1, "SPK_N": 1,
        "+3V3": 1, "GND": 1}
OUTER_ONLY = ("BST_SW", "SPK_P", "SPK_N", "USB_DP", "USB_DM", "ESD_DP", "ESD_DM", "MCU_DP", "MCU_DM")       # never on In2
NO_VIA = ("USB_DP", "USB_DM", "ESD_DP", "ESD_DM", "MCU_DP", "MCU_DM")       # the whole USB pair stays on the side its parts are on
MINOR = ("R", "D", "TH", "TP")               # parts that carry little current: reached with signal-width tracks
WIDEN = {"VBAT_IN": 1.4, "VBAT": 1.4, "CHG_OUT": 1.4, "VSYS": 1.6, "VLED": 1.4, "BST_SW": 1.0}     # pour width along their wide tracks
# Allowed under these parts' bodies (their fab outlines), but expensive: tag, cost, whether vias are too
SOFT = [("U_IMU", 4.0, True),                # the motion sensor
        ("L_BOOST", 3.0, False), ("SW_RESET", 3.0, False), ("SW_BOOT", 3.0, False)]
# Only ground copper and ground vias under USB-C's metal shell, on its side. Tracks may pass just behind its row of pins
SHELL, BEHIND_PINS = "J_USB", 1.0
EXPOSED = {"U_CHG": "17", "U_AMP": "17", "U_MCU": "41"}
EPAD_VIAS = ("U_MCU",)                       # its footprint has none, so they go wherever the other side is free
# Ground pads with real current: joined to the ground pours without thermal spokes
SOLID = ("U_BOOST", "C_BST_IN", "C_BST_OUT1", "C_BST_OUT2", "C_VSYS", "C_AMP_BULK", "C_CHG_IN", "C_CHG_OUT", "C_CHG_BAT",
         "U_LDO", "C_LDO_IN", "C_LDO_OUT", "J_BAT", "J_LED")
DRILL = {0.45: 0.2, 0.6: 0.3}
CLR, POUR_CLR = 0.15, 0.15
STITCH_STEP, STITCH_NEAR = 0.2, 1.6
SMALL = 0.45


def vec(p):
    return pcbnew.VECTOR2I(MM(p[0]), MM(p[1]))


def xy(item):
    p = item.GetPosition()
    return TO(p.x), TO(p.y)


def rect_of(item):
    r = item.GetBoundingBox()
    return [TO(r.GetLeft()), TO(r.GetTop()), TO(r.GetRight()), TO(r.GetBottom())]


def layer_of(z):
    """A zone's copper layer. GetLayer() gives F.Cu for every zone once the board has been saved and loaded."""
    return next(la for la in (F, IN1, IN2, BK) if z.IsOnLayer(la))


def join_rect(p):
    """Where a track may end in a pad: its box, less the corners that an oval or round pad does not have."""
    x0, y0, x1, y1 = rect_of(p)
    m = 0.15 * min(x1 - x0, y1 - y0) if p.GetShape() in (pcbnew.PAD_SHAPE_OVAL, pcbnew.PAD_SHAPE_CIRCLE) else 0.0
    return [x0 + m, y0 + m, x1 - m, y1 - m]


def load_spec(d):
    return json.loads((d / "spec.json").read_text())


def part(b, spec, tag):
    return b.FindFootprintByReference(spec["refs"][tag])


def shell_rect(b, spec):
    """The part of USB-C's body that only ground copper may be under: its fab outline, less the strip behind its pins."""
    f = part(b, spec, SHELL)
    fab, cu = (pcbnew.B_Fab, BK) if f.IsFlipped() else (pcbnew.F_Fab, F)
    r = [rect_of(g) for g in f.GraphicalItems() if g.GetLayer() == fab and g.GetClass() != "PCB_TEXT"]
    x0, y0, x1, y1 = min(q[0] for q in r), min(q[1] for q in r), max(q[2] for q in r), max(q[3] for q in r)
    row = [rect_of(p) for p in f.Pads() if p.GetAttribute() == pcbnew.PAD_ATTRIB_SMD and p.IsOnLayer(cu)]
    r0, r1 = min(q[1] for q in row), max(q[3] for q in row)
    if r0 < (y0 + y1) / 2:
        y0 = r1 + BEHIND_PINS
    else:
        y1 = r0 - BEHIND_PINS
    return x0, y0, x1, y1, cu


def shell_poly(b, spec):
    x0, y0, x1, y1, _ = shell_rect(b, spec)
    s = pcbnew.SHAPE_POLY_SET()
    s.NewOutline()
    for x, y in ((x0, y0), (x1, y0), (x1, y1), (x0, y1)):
        s.Append(MM(x), MM(y))
    return s


# ---- moving parts ------------------------------------------------------------------------------------------------------
def place(d):
    spec = load_spec(d)
    b = pcbnew.LoadBoard(str(d / "board.kicad_pcb"))
    ox, oy = spec["origin"]
    for tag, (side, x, z, rot) in json.loads((d / "pos.json").read_text()).items():
        f = part(b, spec, tag)
        if f.IsFlipped():                                               # the same order as the engine's load()
            f.Flip(f.GetPosition(), pcbnew.FLIP_DIRECTION_LEFT_RIGHT)
        f.SetOrientationDegrees(rot)
        if side == "B":
            f.Flip(f.GetPosition(), pcbnew.FLIP_DIRECTION_LEFT_RIGHT)
        f.SetPosition(vec((ox + x, oy - z)))
    pcbnew.SaveBoard(str(d / "board.kicad_pcb"), b)


def escapes(b, spec):
    """(pad, via centre, track width) for each fixed via in pack_blocks.ESCAPES."""
    for tag, num, dx, dz in ESCAPES:
        p = next(p for p in part(b, spec, tag).Pads() if p.GetNumber() == num)
        x, y = xy(p)
        yield p, (round(x + dx, 3), round(y - dz, 3)), 0.3 if tag == SHELL and WIDE.get(p.GetNetname()) else 0.15


def stubs(b, spec):
    """(pad, points in KiCad mm, track width) for each fixed front track in pack_blocks.STUBS."""
    for tag, num, pts in STUBS:
        p = next(p for p in part(b, spec, tag).Pads() if p.GetNumber() == num)
        x, y = xy(p)
        yield p, [(round(x + dx, 3), round(y - dz, 3)) for dx, dz in pts], 0.15


def jumpers(path):
    """{reference: [set of pad numbers]} for every footprint with jumper pad groups: pads joined inside the part."""
    s = path.read_text(encoding="utf-8")
    out = {}
    for m in re.finditer(r'\(jumper_pad_groups((?:\s*\((?:\s*"[^"]*")+\s*\))+)\s*\)', s):
        start = s.rfind('(footprint "', 0, m.start())
        ref = re.search(r'\(property "Reference" "([^"]+)"', s[start:]).group(1)
        out[ref] = [set(re.findall(r'"([^"]*)"', g)) for g in re.findall(r'\(((?:\s*"[^"]*")+)\s*\)', m.group(1))]
    return out


def path_rects(pts, w, step=0.05):
    """Small squares along a path of points, so the router sees a diagonal track as itself, not its bounding box."""
    out = []
    for a, c in zip(pts, pts[1:]):
        n = max(1, math.ceil(math.dist(a, c) / step))
        for i in range(n + 1):
            x, y = a[0] + (c[0] - a[0]) * i / n, a[1] + (c[1] - a[1]) * i / n
            out.append([x - w / 2, y - w / 2, x + w / 2, y + w / 2])
    return out


# ---- to the router -----------------------------------------------------------------------------------------------------
def dump(d):
    spec = load_spec(d)
    b = pcbnew.LoadBoard(str(d / "board.kicad_pcb"))
    ox, oy = spec["origin"]
    planes = sorted(set(spec["planes"].values()))
    items = {"edge": [ox - spec["w"] / 2, oy - spec["h"] / 2, ox + spec["w"] / 2, oy + spec["h"] / 2], "corner": spec["r"],
             "ground": spec["ground"], "planes": planes, "wide": WIDE, "outer_only": OUTER_ONLY, "no_via": NO_VIA, "pads": [], "areas": [], "soft": [], "groups": {}}
    by_net = defaultdict(list)
    for f in b.GetFootprints():
        ref = f.GetReference()
        for p in f.Pads():
            on = [i for i, la in enumerate(LAYERS) if p.IsOnLayer(la)]
            npth = p.GetAttribute() == pcbnew.PAD_ATTRIB_NPTH
            if npth:
                on = []
            if not on and not npth:
                continue                                                # paste only
            net = p.GetNetname()
            items["pads"].append({"net": net, "layers": on, "rect": rect_of(p), "npth": npth})
            if net and not net.startswith("unconnected-"):
                by_net[net].append((ref, p.GetNumber(), join_rect(p), on, p.GetAttribute() == pcbnew.PAD_ATTRIB_PTH))
    for p, (x, y), w in escapes(b, spec):                               # the router sees each fixed via as part of its pad
        r, px, py = [x - SMALL / 2, y - SMALL / 2, x + SMALL / 2, y + SMALL / 2], *xy(p)
        track = [min(x, px) - w / 2, min(y, py) - w / 2, max(x, px) + w / 2, max(y, py) + w / 2]
        net, ref = p.GetNetname(), p.GetParentFootprint().GetReference()
        items["pads"] += [{"net": net, "layers": [0, 1, 2], "rect": r, "npth": False}, {"net": net, "layers": [0], "rect": track, "npth": False}]
        by_net[net] += [(ref, p.GetNumber(), r, [0, 1, 2], True), (ref, p.GetNumber(), track, [0], False)]
    for p, pts, w in stubs(b, spec):                                    # the router sees each fixed track as part of its pad
        net, ref = p.GetNetname(), p.GetParentFootprint().GetReference()
        for r in path_rects([xy(p), *pts], w):
            items["pads"].append({"net": net, "layers": [0], "rect": r, "npth": False})
            by_net[net].append((ref, p.GetNumber(), r, [0], False))
    joined = jumpers(d / "board.kicad_pcb")
    for net, pads in by_net.items():
        groups = []                                                     # pads of one part that overlap are one piece
        for ref, num, r, on, hole in pads:
            g = {"refs": {ref}, "keys": {(ref, num)}, "name": f"{ref}.{num}", "pads": [[r, on]], "hole": hole}
            for h in list(groups):
                inside = any(k[0] == ref and any(num in j and k[1] in j for j in joined.get(ref, ())) for k in h["keys"])
                if inside or ref in h["refs"] and any(set(on) & set(o) and r[0] < q[2] and q[0] < r[2] and r[1] < q[3] and q[1] < r[3]
                                                      for q, o in h["pads"]):
                    groups.remove(h)
                    g = {"refs": g["refs"] | h["refs"], "keys": g["keys"] | h["keys"], "name": h["name"], "pads": h["pads"] + g["pads"],
                         "hole": g["hole"] or h["hole"]}
            groups.append(g)
        items["groups"][net] = [{"name": g["name"], "pads": g["pads"], "hole": g["hole"],
                                 "main": not any(r.rstrip("0123456789") in MINOR for r in g["refs"])} for g in groups]
    rule = [z for z in b.Zones() if z.GetIsRuleArea()] + [z for f in b.GetFootprints() for z in f.Zones() if z.GetIsRuleArea()]
    for z in rule:
        o = z.Outline().Outline(0)
        items["areas"].append({"pts": [(TO(o.CPoint(i).x), TO(o.CPoint(i).y)) for i in range(o.PointCount())],
                               "layers": [i for i, la in enumerate(LAYERS) if z.GetLayerSet().Contains(la)], "ground_only": False,
                               "tracks": z.GetDoNotAllowTracks(), "vias": z.GetDoNotAllowVias()})
    for tag, cost, vias in SOFT:
        f = part(b, spec, tag)
        fab = pcbnew.B_Fab if f.IsFlipped() else pcbnew.F_Fab
        r = [rect_of(g) for g in f.GraphicalItems() if g.GetLayer() == fab and g.GetClass() != "PCB_TEXT"]
        x0, y0, x1, y1 = min(q[0] for q in r), min(q[1] for q in r), max(q[2] for q in r), max(q[3] for q in r)
        items["soft"].append({"pts": [(x0, y0), (x1, y0), (x1, y1), (x0, y1)], "layers": [1 if f.IsFlipped() else 0],
                              "cost": cost, "vias": vias})
    x0, y0, x1, y1, cu = shell_rect(b, spec)
    items["areas"].append({"pts": [(x0, y0), (x1, y0), (x1, y1), (x0, y1)], "layers": [LAYERS.index(cu)], "ground_only": True,
                           "tracks": True, "vias": True})
    (d / "items.json").write_text(json.dumps(items))
    print("items.json:", {k: len(v) for k, v in items.items() if isinstance(v, (list, dict)) and k not in ("edge", "wide")})


# ---- back from the router ----------------------------------------------------------------------------------------------
def outline(spec, inset=0.35):
    ox, oy = spec["origin"]
    hw, hh, c = spec["w"] / 2 - inset, spec["h"] / 2 - inset, max(0.6, spec["r"] - inset)
    return [(ox - hw + c, oy - hh), (ox + hw - c, oy - hh), (ox + hw, oy - hh + c), (ox + hw, oy + hh - c),
            (ox + hw - c, oy + hh), (ox - hw + c, oy + hh), (ox - hw, oy + hh - c), (ox - hw, oy - hh + c)]


def zone(b, net, layer, prio, pts, min_w=0.15, solid=False):
    z = pcbnew.ZONE(b)
    z.SetLayer(layer)
    z.SetNet(b.FindNet(net))
    z.SetAssignedPriority(prio)
    z.SetLocalClearance(MM(POUR_CLR))
    z.SetMinThickness(MM(min_w))
    z.SetThermalReliefGap(MM(0.2))
    z.SetThermalReliefSpokeWidth(MM(0.25))
    if solid:
        z.SetPadConnection(pcbnew.ZONE_CONNECTION_FULL)
    z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
    o = z.Outline()                                                     # SetOutline() would free a Python-owned shape twice
    o.NewOutline()
    for x, y in pts:
        o.Append(MM(x), MM(y))
    b.Add(z)
    return z


def add_via(b, net, p, d):
    v = pcbnew.PCB_VIA(b)
    v.SetPosition(vec(p))
    v.SetViaType(pcbnew.VIATYPE_THROUGH)
    v.SetLayerPair(F, BK)
    v.SetWidth(MM(d))
    v.SetDrill(MM(DRILL[round(d, 3)]))
    v.SetNet(b.FindNet(net))
    b.Add(v)
    return v


def widen(b, spec):
    """A pour along each power net's wide tracks, on the layers they are on, and round its vias (room for a second via)."""
    made = defaultdict(int)
    ends = defaultdict(set)
    for t in b.GetTracks():
        if t.GetClass() == "PCB_TRACK" and t.GetNetname() in WIDEN:
            for p in (t.GetStart(), t.GetEnd()):
                ends[t.GetNetname(), t.GetLayer()].add((p.x, p.y))
    for k, (net, width) in enumerate(sorted(WIDEN.items())):
        for layer in LAYERS:
            poly = pcbnew.SHAPE_POLY_SET()
            for t in b.GetTracks():
                if t.GetClass() == "PCB_TRACK" and t.GetNetname() == net and t.GetLayer() == layer and TO(t.GetWidth()) >= 0.29:
                    t.TransformShapeToPolygon(poly, layer, int((MM(width) - t.GetWidth()) / 2), MM(0.01), pcbnew.ERROR_INSIDE)
            for v in b.GetTracks():
                if v.GetClass() == "PCB_VIA" and v.GetNetname() == net and (v.GetPosition().x, v.GetPosition().y) in ends[net, layer]:
                    c = xy(v)
                    poly.NewOutline()
                    for q in range(16):
                        poly.Append(MM(c[0] + 1.2 * math.cos(q * math.pi / 8)), MM(c[1] + 1.2 * math.sin(q * math.pi / 8)))
            if poly.OutlineCount() == 0:
                continue
            poly.Simplify()
            if layer == shell_rect(b, spec)[4]:
                poly.BooleanSubtract(shell_poly(b, spec))
            for i in range(poly.OutlineCount()):
                o = poly.Outline(i)
                pts = [(TO(o.CPoint(q).x), TO(o.CPoint(q).y)) for q in range(o.PointCount())]
                zone(b, net, layer, 10 + k, pts, min_w=0.2, solid=True)
                made[net] += 1
    print("power pours:", dict(made))


def blockers(b):
    """Every pad and track, with its bounding box, for testing new vias."""
    out = [(p, p.GetNetCode(), rect_of(p), p.GetDrillSize().x > 0) for f in b.GetFootprints() for p in f.Pads()
           if p.GetAttribute() == pcbnew.PAD_ATTRIB_NPTH or any(p.IsOnLayer(la) for la in LAYERS)]
    return out + [(t, t.GetNetCode(), rect_of(t), t.GetClass() == "PCB_VIA") for t in b.GetTracks()]


def via_fits(b, spec, items, areas, code, p, d, avoid_fill=()):
    ox, oy = spec["origin"]
    r = d / 2
    ix, iy = spec["w"] / 2 - abs(p[0] - ox), spec["h"] / 2 - abs(p[1] - oy)
    if min(ix, iy) < r + 0.35 or (ix < spec["r"] and iy < spec["r"] and math.hypot(spec["r"] - ix, spec["r"] - iy) > spec["r"] - r - 0.35):
        return False
    shape = pcbnew.SHAPE_CIRCLE(vec(p), MM(r))
    for item, c, box, hole in items:
        g = r + 0.3
        if box[0] > p[0] + g or box[2] < p[0] - g or box[1] > p[1] + g or box[3] < p[1] - g:
            continue
        if item.GetClass() == "PCB_VIA":
            if math.dist(xy(item), p) < TO(item.GetWidth(F)) / 2 + r + CLR:
                return False
            continue
        if item.GetClass() == "PCB_TRACK" and c == code:
            continue
        gap = 0.25 if hole else (CLR if c != code else 0.05)
        for la in LAYERS:
            if (item.IsOnLayer(la) or (hole and item.GetClass() == "PAD")) and item.GetEffectiveShape(la).Collide(shape, MM(gap)):
                return False
    for z, la, net in avoid_fill:
        if net != code and z.HitTestFilledArea(la, vec(p), MM(r + POUR_CLR + 0.1)):
            return False
    return not any(a.Collide(vec(p), MM(r + 0.02)) for a in areas)


def stitch(b, spec):
    """Extra ground vias joining the outer pours to In1, and a second via beside each power via where one fits."""
    items = blockers(b)
    rules = [pcbnew.SHAPE_POLY_SET(z.Outline()) for f in b.GetFootprints() for z in f.Zones() if z.GetIsRuleArea() and z.GetDoNotAllowVias()]
    only = [*rules, shell_poly(b, spec)]                                # a second power via must stay out of these
    power = [(z, layer_of(z), z.GetNetCode()) for z in b.Zones() if z.GetAssignedPriority() >= 10]
    n2 = 0
    for v in [t for t in b.GetTracks() if t.GetClass() == "PCB_VIA" and t.GetNetname() in WIDEN]:
        net, c, code = v.GetNetname(), xy(v), v.GetNetCode()
        ours = [z for z in b.Zones() if z.GetAssignedPriority() >= 10 and z.GetNetCode() == code]
        best = None
        for k in range(24):
            for r in (0.75, 0.8, 0.9, 1.0):
                p = (c[0] + r * math.cos(k * math.pi / 12), c[1] + r * math.sin(k * math.pi / 12))
                on = sum(any(layer_of(z) == la and z.HitTestFilledArea(la, vec(p), 0) for z in ours) for la in LAYERS)
                if on >= 2 and (best is None or on > best[0]) and via_fits(b, spec, items, only, code, p, 0.6, power):
                    best = (on, p)
        if best:
            t = add_via(b, net, best[1], 0.6)
            items.append((t, code, rect_of(t), True))
            n2 += 1
    net = b.FindNet(spec["ground"])
    n = 0
    for tag in EPAD_VIAS:
        for p in [p for p in part(b, spec, tag).Pads() if p.GetNumber() == EXPOSED[tag] and p.IsOnLayer(F) and TO(p.GetSize().x) > 1]:
            x0, y0, x1, y1 = rect_of(p)
            others = [q for q in items if rect_of(p) != q[2]]
            paste = [rect_of(q) for q in part(b, spec, tag).Pads() if not q.IsOnLayer(F) and q.IsOnLayer(pcbnew.F_Paste)]
            got = [xy(v) for v in b.GetTracks() if v.GetClass() == "PCB_VIA" and p.HitTest(v.GetPosition())]     # holes go between the paste openings, or they draw solder away
            for j in range(int((y1 - y0 - 0.46) / 0.05) + 1):
                for i in range(int((x1 - x0 - 0.46) / 0.05) + 1):
                    c = (x0 + 0.23 + i * 0.05, y0 + 0.23 + j * 0.05)
                    if any(math.hypot(max(q[0] - c[0], c[0] - q[2], 0), max(q[1] - c[1], c[1] - q[3], 0)) < 0.15 for q in paste):
                        continue
                    if all(math.dist(c, g) >= 0.65 for g in got) and via_fits(b, spec, others, rules, net.GetNetCode(), c, SMALL, power):
                        t = add_via(b, spec["ground"], c, SMALL)
                        items.append((t, net.GetNetCode(), rect_of(t), True))
                        others.append(items[-1])
                        got.append(c)
            n += len(got)
    print("ground vias in the module's centre pad:", n)
    have = [xy(t) for t in b.GetTracks() if t.GetClass() == "PCB_VIA" and t.GetNetname() == spec["ground"]]
    n, x0, y0 = 0, spec["origin"][0] - spec["w"] / 2, spec["origin"][1] - spec["h"] / 2
    for j in range(int(spec["h"] / STITCH_STEP)):
        for i in range(int(spec["w"] / STITCH_STEP)):
            p = (x0 + i * STITCH_STEP, y0 + j * STITCH_STEP)
            if any(math.dist(p, q) < STITCH_NEAR for q in have) or not via_fits(b, spec, items, rules, net.GetNetCode(), p, SMALL, power):
                continue
            t = add_via(b, spec["ground"], p, SMALL)
            items.append((t, net.GetNetCode(), rect_of(t), True))
            have.append(p)
            n += 1
    print("second power vias:", n2, "| ground stitching vias:", n)


def prune(b):
    """Remove short pieces (under 0.5 mm) with a free end, left where the router joined a track."""
    removed = 0
    while True:
        b.BuildConnectivity()
        c = b.GetConnectivity()
        free = [t for t in b.GetTracks() if t.GetClass() == "PCB_TRACK" and t.GetLength() < MM(0.5)
                and c.TestTrackEndpointDangling(t, False)]
        if not free:
            break
        for t in free:
            b.Delete(t)
            removed += 1
    print("short dangling pieces removed:", removed)


def finish(d):
    spec = load_spec(d)
    m = json.loads((d / "maze.json").read_text())
    b = pcbnew.LoadBoard(str(d / "board.kicad_pcb"))
    assert not list(b.GetTracks()) and not list(b.Zones()), "start from an unrouted board"
    b.SetCopperLayerCount(spec["copper_layers"])
    for s in m["tracks"]:
        t = pcbnew.PCB_TRACK(b)
        t.SetStart(vec(s["a"]))
        t.SetEnd(vec(s["b"]))
        t.SetWidth(MM(s["w"]))
        t.SetLayer(LAYERS[s["layer"]])
        t.SetNet(b.FindNet(s["net"]))
        b.Add(t)
    for s in m["vias"]:
        add_via(b, s["net"], s["at"], s["d"])
    routed = [t for t in b.GetTracks() if t.GetClass() == "PCB_TRACK"]
    for p, c, w in escapes(b, spec):
        ends = [(q, t.GetLayer()) for t in routed if t.GetNetCode() == p.GetNetCode() for q in (t.GetStart(), t.GetEnd())]
        below = any(la != F and math.dist((TO(q.x), TO(q.y)), c) < SMALL / 2 for q, la in ends)
        stub = pcbnew.SHAPE_SEGMENT(p.GetPosition(), vec(c), MM(w))
        beside = any(la == F and stub.Collide(q, 0) and not p.HitTest(q) for q, la in ends)
        if p.GetNetname() not in spec["planes"].values() and not below:
            print("fixed via not needed:", p.GetParentFootprint().GetValue(), p.GetNumber(), p.GetNetname(), "(its track is)" if beside else "")
            if not beside:
                continue
        else:
            add_via(b, p.GetNetname(), c, SMALL)
        if p.HitTest(vec(c)):                                           # already inside its pad
            continue
        t = pcbnew.PCB_TRACK(b)
        t.SetStart(p.GetPosition())
        t.SetEnd(vec(c))
        t.SetWidth(MM(w))
        t.SetLayer(F)
        t.SetNet(p.GetNet())
        b.Add(t)
    for p, pts, w in stubs(b, spec):
        prev = p.GetPosition()
        for q in pts:
            t = pcbnew.PCB_TRACK(b)
            t.SetStart(prev)
            t.SetEnd(vec(q))
            t.SetWidth(MM(w))
            t.SetLayer(F)
            t.SetNet(p.GetNet())
            b.Add(t)
            prev = vec(q)
    prune(b)                                                            # after the fixed vias, or their tracks look loose
    b.SetLayerType(IN1, pcbnew.LT_POWER)
    b.SetLayerType(IN2, pcbnew.LT_MIXED)
    for name, net in spec["planes"].items():
        zone(b, net, b.GetLayerID(name), 0, outline(spec))
    for layer in (F, BK):
        zone(b, spec["ground"], layer, 0, outline(spec))
    widen(b, spec)
    for tag, num in EXPOSED.items():                                    # heat: solid copper on the exposed pads
        for p in part(b, spec, tag).Pads():
            if p.GetNumber() == num:
                p.SetLocalZoneConnection(pcbnew.ZONE_CONNECTION_FULL)
    for tag in SOLID:
        for p in part(b, spec, tag).Pads():
            if p.GetNetname() == spec["ground"] and p.GetNumber() != "MP":
                p.SetLocalZoneConnection(pcbnew.ZONE_CONNECTION_FULL)
    pcbnew.ZONE_FILLER(b).Fill(b.Zones())
    stitch(b, spec)
    pcbnew.ZONE_FILLER(b).Fill(b.Zones())
    b.SynchronizeNetsAndNetClasses(True)
    pcbnew.SaveBoard(str(d / "routed.kicad_pcb"), b)


# ---- summary -----------------------------------------------------------------------------------------------------------
def report(d):
    b = pcbnew.LoadBoard(str(d / "routed.kicad_pcb"))
    length, widths, vias = defaultdict(lambda: defaultdict(float)), defaultdict(lambda: defaultdict(float)), defaultdict(int)
    for t in b.GetTracks():
        n = t.GetNetname()
        if t.GetClass() == "PCB_VIA":
            vias[n] += 1
        else:
            length[n][t.GetLayerName()] += TO(t.GetLength())
            widths[n][round(TO(t.GetWidth()), 3)] += TO(t.GetLength())
    fills = {}
    for z in b.Zones():
        if not z.GetIsRuleArea():
            la = layer_of(z)
            fills.setdefault(f"{z.GetNetname()} {b.GetLayerName(la)}", []).append(
                (z.GetFilledPolysList(la).OutlineCount(), round(z.GetFilledArea() / 1e12, 1)))
    print("REPORT " + json.dumps({"fills": fills, "nets": {
        n: {"mm": {k: round(v, 1) for k, v in length[n].items()}, "widths": {str(k): round(v, 1) for k, v in sorted(widths[n].items())},
            "vias": vias.get(n, 0)} for n in sorted(set(length) | set(vias))}}))


if __name__ == "__main__":
    {"place": place, "dump": dump, "finish": finish, "report": report}[sys.argv[1]](Path(sys.argv[2]))
