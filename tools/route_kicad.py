"""Runs under KiCad's Python, on the copy that tools/route.py makes.

  route_kicad.py prep <dir>      planes and power areas, the engine's fan-out, this board's locked copper, board.dsn
  route_kicad.py finish <dir>    import board.ses, add GND pours on both outer layers, write routed.kicad_pcb
  route_kicad.py report <dir>    print a summary of the routed copper as JSON

Layers: F.Cu signals, In1 solid GND, In2 +3V3 with the VLED and VSYS areas cut out of it, B.Cu signals.
Positions are (x, z) in mm from the board centre, X right and Z up, as in board.yaml. They go with the placement in
board.yaml: if parts move, check them. `tools/route.py --prep-only` runs DRC on the locked copper.
"""
import json
import math
import sys
from collections import defaultdict
from pathlib import Path

import pcbnew

MM, TO = pcbnew.FromMM, pcbnew.ToMM

# ---- power copper --------------------------------------------------------------------------------------------------
AREA_GAP = 0.4
AREAS = {      # In2: right-angled outlines, and how many vias each pad gets (pads not listed are left to the router)
    # LED switch and LED1/LED2 on the left, then a 1.9 mm strip across to LED3
    "VLED": ([(-12.8, 12.3), (-6.8, 12.3), (-6.8, 5.0), (-2.4, 5.0), (-2.4, -1.0), (12.8, -1.0), (12.8, -10.9),
              (8.0, -10.9), (8.0, -2.9), (-12.8, -2.9)],
             {("U_LEDSW", 6): 1, ("C_VLED", 1): 2, ("J_LED1", 1): 1, ("J_LED2", 1): 1, ("J_LED3", 1): 1,
              ("U_LED1", 5): 1, ("U_LED2", 5): 1, ("U_LED3", 5): 1, ("C_LED1", 1): 1, ("C_LED2", 1): 1, ("C_LED3", 1): 1}),
    # Q1 and the bulk capacitors (joined in TRUNKS) to the amplifier. The LDO's branch is routed as a track.
    "VSYS": ([(-10.4, -3.8), (-3.6, -3.8), (-3.6, -6.4), (3.0, -6.4), (3.0, -18.8), (12.8, -18.8), (12.8, -23.2),
              (-6.6, -23.2), (-6.6, -9.2), (-10.4, -9.2)],
             {("Q_PWR", 3): 2, ("C17", 1): 2, ("U_AMP", 8): 1}),
}
# No vias here, so the power copper on In2 keeps its full width: x0, x1, z0, z1
NO_VIAS = {"VLED_STRIP": (-2.3, 8.3, -2.9, -1.0)}
# No tracks or vias under the M2 screw heads, only the ground pour: hole tags, and the radius (a 4 mm head needs 2.0)
SCREWS, SCREW_R = ("H_USB", "H_TOP"), 2.25
# Wide locked tracks: net, steps. A step is ("F" or "B", width, [points]) or ("via", point). A point is (x, z) or (tag, pad).
TRUNKS = [
    ("CHG_OUT", [("F", 0.5, [("C_CHG_OUT", 1), (4.0, -14.4)]), ("F", 0.5, [("C_CHG_OUT", 1), (4.8, -14.4)]),
                 ("via", (4.0, -14.4)), ("via", (4.8, -14.4)),
                 ("B", 1.0, [(4.0, -14.4), (4.8, -14.4), (4.8, -19.2), (2.25, -21.75), (2.25, -22.55)]),
                 ("via", (2.25, -21.75)), ("via", (2.25, -22.55)),
                 ("F", 0.5, [(2.25, -21.75), ("Q_PWR", 2)]), ("F", 0.5, [(2.25, -22.55), ("Q_PWR", 2)])]),
    # fuse to charger, then on B.Cu to the LED switch
    ("VBAT", [("F", 0.8, [("F_BAT", 2), (-2.4, -16.9), (-2.4, -15.8), (-2.4, -15.0), (-2.4, -14.2), ("C_CHG_BAT", 1)]),
              ("via", (-2.4, -15.8)), ("via", (-2.4, -15.0)),
              ("B", 0.8, [(-2.4, -15.8), (-2.4, -15.0), (-2.4, -0.1), (-1.9, 0.4), (-1.1, 0.4)]),
              ("via", (-1.9, 0.4)), ("via", (-1.1, 0.4)),
              ("F", 0.5, [(-1.9, 0.4), ("C_LEDSW_IN", 1)]), ("F", 0.5, [(-1.1, 0.4), ("C_LEDSW_IN", 1)]),
              ("F", 0.5, [("C_LEDSW_IN", 1), ("U_LEDSW", 1)]),
              ("F", 0.25, [("R5", 1), (-2.4, -16.9)])]),                # battery sense
    # USB-C ground pads to the rear shell legs: tracks round the legs cut off the pour's own spokes
    ("GND", [("F", 0.4, [("J_USB", "A1"), (-4.32, -26.72)]), ("F", 0.4, [("J_USB", "B1"), (4.32, -26.72)])]),
    # the three bulk capacitors: their VSYS pads joined, with three vias between the pads of the lower pair
    ("VSYS", [("F", 1.0, [("C_VSYS", 1), (11.6, -18.525), ("C_VSYS2", 1)]), ("F", 1.0, [(11.6, -18.525), ("C_VSYS3", 1)]),
              ("F", 1.0, [("C_VSYS", 1), (10.35, -20.0)]), ("F", 0.8, [("C_VSYS2", 1), (12.2, -20.0)]),
              ("F", 0.8, [(10.35, -20.0), (11.28, -20.0), (12.2, -20.0)]),
              ("via", (10.35, -20.0)), ("via", (11.28, -20.0)), ("via", (12.2, -20.0))]),
    # the VSYS area to the LDO
    ("VSYS", [("via", (2.0, -8.25)), ("B", 0.5, [(2.0, -8.25), (2.95, -7.3), (2.95, 10.75)]), ("via", (2.95, 10.75)),
              ("F", 0.4, [(2.95, 10.75), (3.65, 10.75), (5.5, 10.75)]), ("F", 0.4, [(3.65, 10.75), ("U_LDO", 3)]),
              ("F", 0.4, [(5.5, 10.75), ("U_LDO", 1)]), ("F", 0.4, [(5.5, 10.75), ("C_LDO_IN", 1)])]),
]
# Short 0.25 mm links from the chips' 0.25 mm power pads to their capacitors, so the rest of each net can be wider.
LINKS = [
    [("U_CHG", 2), ("U_CHG", 3), ("C_CHG_BAT", 1)],                     # VBAT
    [("U_CHG", 10), ("U_CHG", 11), ("C_CHG_OUT", 1)],                   # CHG_OUT
    [("U_CHG", 13), ("C_CHG_IN", 1)],                                   # VBUS
    [("U_AMP", 8), ("U_AMP", 7), (-8.14, -4.60), ("C18", 1)],           # VSYS; the corner clears pin 6
    [("U_AMP", 9), ("J_SPK", 1)],                                       # SPK_P
    [("U_AMP", 10), ("J_SPK", 2)],                                      # SPK_N
    [("U_MCU", 3), ("C_EN", 1), ("R_EN", 2)],                           # EN: the reset filter at the module's pin
]
# Ground pins that go straight to the pad under their own chip, which has its own thermal vias. A via for each pin would
# block the signal pins beside it.
TO_EP = {"U_AMP": (3, 11, 15), "U_CHG": (4, 5, 8)}
EP = "17"
LINK_W, EP_W, STUB_W = 0.25, 0.2, 0.25
VIA_D, VIA_DRILL, CLR = 0.6, 0.3, 0.16
GND_ONLY, NO_COPPER = "MLP_GND_ONLY", "SKRT_NO_COPPER"                  # rule areas in the connector and button footprints
F, BK = pcbnew.F_Cu, pcbnew.B_Cu


# ---- geometry ------------------------------------------------------------------------------------------------------
def vec(p):
    return pcbnew.VECTOR2I(MM(p[0]), MM(p[1]))


def xy(item):
    p = item.GetPosition()
    return TO(p.x), TO(p.y)


def ends(t):
    return (TO(t.GetStart().x), TO(t.GetStart().y)), (TO(t.GetEnd().x), TO(t.GetEnd().y))


def same(p, q):
    return math.dist(p, q) < 0.001


def along(a, b, n=20):
    return [(a[0] + (b[0] - a[0]) * i / n, a[1] + (b[1] - a[1]) * i / n) for i in range(n + 1)]


def seg_dist(p, a, b):
    dx, dy = b[0] - a[0], b[1] - a[1]
    n = dx * dx + dy * dy
    k = max(0.0, min(1.0, ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / n)) if n else 0.0
    return math.hypot(p[0] - a[0] - k * dx, p[1] - a[1] - k * dy)


def inside(pts, p):
    hit = False
    for (ax, ay), (bx, by) in zip(pts, pts[1:] + pts[:1]):
        if (ay > p[1]) != (by > p[1]) and p[0] < ax + (p[1] - ay) * (bx - ax) / (by - ay):
            hit = not hit
    return hit


def edge_dist(pts, p):
    return min(seg_dist(p, a, b) for a, b in zip(pts, pts[1:] + pts[:1]))


def grow(pts, g):
    """A right-angled outline moved outward by g on every side."""
    area = sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(pts, pts[1:] + pts[:1]))
    s = 1 if area > 0 else -1
    out = []
    for i, p in enumerate(pts):
        x = y = 0.0
        for a, b in ((pts[i - 1], p), (p, pts[(i + 1) % len(pts)])):
            n = math.hypot(b[0] - a[0], b[1] - a[1])
            x += s * (b[1] - a[1]) / n * g
            y -= s * (b[0] - a[0]) / n * g
        out.append((p[0] + x, p[1] + y))
    return out


def plane_outline(spec):
    ox, oy = spec["origin"]
    hw, hh = spec["w"] / 2 - 0.5, spec["h"] / 2 - 0.5
    c = max(1.0, spec["r"] - 0.5)
    return [(ox - hw + c, oy - hh), (ox + hw - c, oy - hh), (ox + hw, oy - hh + c), (ox + hw, oy + hh - c),
            (ox + hw - c, oy + hh), (ox - hw + c, oy + hh), (ox - hw, oy + hh - c), (ox - hw, oy - hh + c)]


class Copper:
    """The copy being prepared: adds locked copper, and tests new vias and stubs against what is already there."""

    def __init__(self, b, spec):
        self.b, self.spec = b, spec
        self.ox, self.oy = spec["origin"]
        self.areas = {n: [self.k(p) for p in pts] for n, (pts, _) in AREAS.items()}
        self.no = {GND_ONLY: [], NO_COPPER: []}
        self.pads, self.tracks = [], None
        self.screws = [xy(b.FindFootprintByReference(spec["refs"][t])) for t in SCREWS]
        for fp in b.GetFootprints():
            for z in fp.Zones():
                if z.GetZoneName() in self.no:
                    o = z.Outline().Outline(0)
                    self.no[z.GetZoneName()].append([(TO(o.CPoint(i).x), TO(o.CPoint(i).y)) for i in range(o.PointCount())])
            for p in fp.Pads():
                self.pads.append(self.entry(p, p.GetDrillSize().x > 0))
        assert all(self.no.values()), "a footprint's rule areas are missing"

    @staticmethod
    def entry(item, hole=False):
        r = item.GetBoundingBox()
        return (item, item.GetNetCode(), [la for la in (F, BK) if item.IsOnLayer(la)],
                (TO(r.GetLeft()), TO(r.GetTop()), TO(r.GetRight()), TO(r.GetBottom())), hole)

    def all_tracks(self):
        if self.tracks is None:
            self.tracks = [self.entry(t) for t in self.b.GetTracks()]
        return self.tracks

    def k(self, p):
        return self.ox + p[0], self.oy - p[1]

    def pad(self, tag, num):
        """The surface pad with this number (an exposed pad also has plated thermal-via pads of the same number)."""
        fp = self.b.FindFootprintByReference(self.spec["refs"][tag])
        return next(p for p in fp.Pads() if p.GetNumber() == str(num) and p.GetAttribute() == pcbnew.PAD_ATTRIB_SMD
                    and p.IsOnLayer(F))

    def point(self, s):
        return xy(self.pad(*s)) if isinstance(s[0], str) else self.k(s)

    def add(self, item, net):
        item.SetNet(net)
        item.SetLocked(True)
        self.b.Add(item)
        self.tracks = None
        return item

    def track(self, net, p, q, w, layer=F):
        t = pcbnew.PCB_TRACK(self.b)
        t.SetStart(vec(p)); t.SetEnd(vec(q)); t.SetWidth(MM(w)); t.SetLayer(layer)
        return self.add(t, net)

    def via(self, net, p):
        v = pcbnew.PCB_VIA(self.b)
        v.SetPosition(vec(p)); v.SetViaType(pcbnew.VIATYPE_THROUGH); v.SetLayerPair(F, BK)
        v.SetWidth(MM(VIA_D)); v.SetDrill(MM(VIA_DRILL))
        return self.add(v, net)

    def forbidden(self, net, p, r):
        if any(math.dist(p, s) < SCREW_R + r + 0.05 for s in self.screws):
            return True
        names = [NO_COPPER] + ([] if net == self.spec["ground"] else [GND_ONLY])
        return any(inside(a, p) or edge_dist(a, p) < r + 0.02 for n in names for a in self.no[n])

    @staticmethod
    def close(box, pts, reach):
        x0, x1 = min(p[0] for p in pts) - reach, max(p[0] for p in pts) + reach
        y0, y1 = min(p[1] for p in pts) - reach, max(p[1] for p in pts) + reach
        return box[0] <= x1 and box[2] >= x0 and box[1] <= y1 and box[3] >= y0

    def collides(self, shape, pts, r, layer, net):
        """Copper of another net within CLR of a shape that reaches r from the points pts."""
        for item, code, layers, box, _ in self.all_tracks() + self.pads:
            if code != net and layer in layers and self.close(box, pts, r + CLR) \
                    and item.GetEffectiveShape(layer).Collide(shape, MM(CLR)):
                return True
        return False

    def via_ok(self, net, p):
        name, r = net.GetNetname(), VIA_D / 2
        if abs(p[0] - self.ox) > self.spec["w"] / 2 - 0.85 or abs(p[1] - self.oy) > self.spec["h"] / 2 - 0.85 \
                or self.forbidden(name, p, r):
            return False
        for n, pts in self.areas.items():                              # on In2 it must land in its own copper
            if n == name:
                if not inside(pts, p) or edge_dist(pts, p) < r + 0.2:
                    return False
            elif name == self.spec["planes"]["In2.Cu"] and (inside(pts, p) or edge_dist(pts, p) < r + 0.2 + AREA_GAP):
                return False
        for x0, x1, z0, z1 in NO_VIAS.values():
            if self.ox + x0 - r < p[0] < self.ox + x1 + r and self.oy - z1 - r < p[1] < self.oy - z0 + r:
                return False
        shape = pcbnew.SHAPE_CIRCLE(vec(p), MM(r))
        for item, _, _, box, _ in self.all_tracks():                   # vias of any net
            if item.GetClass() == "PCB_VIA" and self.close(box, [p], r + CLR) and math.dist(xy(item), p) < VIA_D + CLR:
                return False
        for item, _, layers, box, hole in self.pads:                   # no via in or touching a pad of any net, or by a hole
            gap = 0.3 if hole else CLR
            if self.close(box, [p], r + gap) and any(item.GetEffectiveShape(la).Collide(shape, MM(gap)) for la in layers or [F]):
                return False
        return not any(self.collides(shape, [p], r, la, net.GetNetCode()) for la in (F, BK))

    def safe_via(self, pad, count=1):
        """Up to `count` vias beside the pad, each on its own straight stub. Returns how many were placed."""
        net, c = pad.GetNet(), xy(pad)
        size = pad.GetBoundingBox()
        w = min(0.5 if net.GetNetname() in AREAS else STUB_W, TO(min(size.GetWidth(), size.GetHeight())))
        done = 0
        for k in range(60):
            r = 0.5 + 0.05 * k
            for i in range(72):
                p = (c[0] + r * math.cos(math.radians(5 * i)), c[1] + r * math.sin(math.radians(5 * i)))
                if not self.via_ok(net, p) or any(self.forbidden(net.GetNetname(), q, w / 2 - 0.02) for q in along(c, p)):
                    continue
                if self.collides(pcbnew.SHAPE_SEGMENT(vec(c), vec(p), MM(w)), [c, p], w / 2, F, net.GetNetCode()):
                    continue
                self.track(net, c, p, w)
                self.via(net, p)
                done += 1
                if done == count:
                    return done
        return done


# ---- steps ---------------------------------------------------------------------------------------------------------
def planes(route_pcb, b, spec):
    """The engine's inner planes, with the power areas cut out of In2 and filled with their own nets."""
    ox, oy = spec["origin"]
    b.SetCopperLayerCount(spec["copper_layers"])
    areas = {n: [(ox + x, oy - z) for x, z in pts] for n, (pts, _) in AREAS.items()}
    for name, net in spec["planes"].items():
        layer = b.GetLayerID(name)
        b.SetLayerType(layer, pcbnew.LT_POWER)
        z = route_pcb.plane(b, net, layer, plane_outline(spec))
        cuts = []
        for pts in areas.values() if name == "In2.Cu" else ():
            g = grow(pts, AREA_GAP)
            o = z.Outline()
            h = o.NewHole()
            for p in g:
                o.Append(MM(p[0]), MM(p[1]), -1, h)
            ys = sorted({round(p[1], 6) for p in g})                    # the same outline as rectangles, for the engine's fan-out
            for y0, y1 in zip(ys, ys[1:]):
                xs = sorted(a[0] for a, e in zip(g, g[1:] + g[:1]) if min(a[1], e[1]) < (y0 + y1) / 2 < max(a[1], e[1]))
                cuts += [(x0, y0, x1, y1) for x0, x1 in zip(xs[::2], xs[1::2])]
        route_pcb.REGIONS[net] = [(None, cuts)]
    for net, pts in areas.items():
        route_pcb.plane(b, net, b.GetLayerID("In2.Cu"), pts, prio=1)
    route_pcb.PLANES = tuple(spec["planes"].values())


def no_go_areas(b, spec):
    """Rule areas that the engine's fan-out, the router and DRC all respect."""
    ox, oy = spec["origin"]
    todo = [(n, [(ox + x, oy - z) for x, z in ((x0, z0), (x1, z0), (x1, z1), (x0, z1))], True)
            for n, (x0, x1, z0, z1) in NO_VIAS.items()]
    for tag in SCREWS:
        cx, cy = xy(b.FindFootprintByReference(spec["refs"][tag]))
        q = SCREW_R / math.cos(math.pi / 24)                            # the 24-sided outline stays outside the circle
        todo.append((f"SCREW_{tag}", [(cx + q * math.cos(math.pi * i / 12), cy + q * math.sin(math.pi * i / 12))
                                      for i in range(24)], False))
    for name, pts, tracks_ok in todo:
        k = pcbnew.ZONE(b)
        k.SetIsRuleArea(True)
        layers = pcbnew.LSET()
        for la in (F, pcbnew.In1_Cu, pcbnew.In2_Cu, BK):
            layers.AddLayer(la)
        k.SetLayerSet(layers)
        k.SetDoNotAllowVias(True)
        k.SetDoNotAllowTracks(not tracks_ok)
        k.SetDoNotAllowZoneFills(False)
        k.SetDoNotAllowPads(False)
        k.SetDoNotAllowFootprints(False)
        k.SetZoneName(name)
        o = k.Outline()
        o.NewOutline()
        for x, y in pts:
            o.Append(MM(x), MM(y))
        b.Add(k)


def fanout_groups(b):
    """Each fan-out via with its stubs, and the pad each stub starts from."""
    items = list(b.GetTracks())
    pads = [(xy(p), p.GetNetCode(), p) for fp in b.GetFootprints() for p in fp.Pads() if p.GetAttribute() == pcbnew.PAD_ATTRIB_SMD]
    tracks = [(t, *ends(t)) for t in items if t.GetClass() == "PCB_TRACK"]
    groups = []
    for v in [t for t in items if t.GetClass() == "PCB_VIA"]:
        c = xy(v)
        stubs = []
        for t, s, e in tracks:
            if same(s, c) or same(e, c):
                far = e if same(s, c) else s
                stubs.append((t, next((p for q, n, p in pads if n == t.GetNetCode() and same(q, far)), None)))
        groups.append((v, stubs))
    return groups


def prep(d):
    spec = json.loads((d / "spec.json").read_text())
    assert spec["planes"] == {"In1.Cu": spec["ground"], "In2.Cu": "+3V3"}, "this script needs board.yaml's 4-layer planes"
    sys.path.insert(0, spec["engine_routing"])
    import route_pcb
    path = str(d / "board.kicad_pcb")
    b = pcbnew.LoadBoard(path)
    planes(route_pcb, b, spec)
    no_go_areas(b, spec)
    route_pcb.fan_planes(b, spec)
    groups = fanout_groups(b)
    cu = Copper(b, spec)
    mine = []

    # this board's copper
    for tag, pins in TO_EP.items():
        ep = cu.pad(tag, EP)
        cx, cy = xy(ep)
        half = TO(ep.GetSize().x) / 2 - 0.1
        for pin in pins:
            p = cu.pad(tag, pin)
            assert p.GetNetname() == ep.GetNetname() == spec["ground"], (tag, pin, p.GetNetname())
            px, py = xy(p)
            # straight in along the pin, then to the middle: the corner is on the exposed pad
            m = (cx + math.copysign(half, px - cx), py) if abs(px - cx) > abs(py - cy) else (px, cy + math.copysign(half, py - cy))
            mine += [cu.track(p.GetNet(), (px, py), m, EP_W), cu.track(p.GetNet(), m, (cx, cy), EP_W)]
    for steps in LINKS:
        nets = {cu.pad(*s).GetNetname() for s in steps if isinstance(s[0], str)}
        assert len(nets) == 1, (steps, nets)
        pts = [cu.point(s) for s in steps]
        mine += [cu.track(cu.pad(*steps[0]).GetNet(), p, q, LINK_W) for p, q in zip(pts, pts[1:])]
    for name, steps in TRUNKS:
        net = b.FindNet(name)
        for s in steps:
            if s[0] == "via":
                mine.append(cu.via(net, cu.k(s[1])))
                continue
            assert all(cu.pad(*q).GetNetname() == name for q in s[2] if isinstance(q[0], str)), (name, s)
            pts = [cu.point(q) for q in s[2]]
            mine += [cu.track(net, p, q, s[1], F if s[0] == "F" else BK) for p, q in zip(pts, pts[1:])]

    # Remove fan-out that is not wanted, is in the way of that copper, or is in a ground-only area. Give those pads a new via.
    own = {cu.pad(t, n).m_Uuid.AsString() for t, pins in TO_EP.items() for n in pins}

    def clash(t):
        is_via = t.GetClass() == "PCB_VIA"
        pts = [xy(t)] if is_via else along(*ends(t))
        if any(cu.forbidden(t.GetNetname(), p, VIA_D / 2 if is_via else TO(t.GetWidth()) / 2 - 0.02) for p in pts):
            return True
        return any(m.GetNetCode() != t.GetNetCode() and m.IsOnLayer(la) and t.IsOnLayer(la)
                   and m.GetEffectiveShape(la).Collide(t.GetEffectiveShape(la), MM(CLR)) for la in (F, BK) for m in mine)

    redo, removed = [], 0
    for v, stubs in groups:
        drop = stubs if clash(v) or any(clash(t) for t, _ in stubs) else \
            [(t, p) for t, p in stubs if p is not None and p.m_Uuid.AsString() in own]
        if not drop:
            continue
        assert all(p is not None for _, p in drop), "a fan-out stub does not start at a pad"
        redo += [p for _, p in drop if p.m_Uuid.AsString() not in own]
        whole = len(drop) == len(stubs)
        for t, _ in drop:
            b.Delete(t)
        if whole:
            b.Delete(v)
        removed += len(drop)
    cu.tracks = None
    failed = [f"{p.GetParentFootprint().GetReference()}.{p.GetNumber()}:{p.GetNetname()}" for p in redo if not cu.safe_via(p)]
    print(f"fan-out stubs removed: {removed}; pads needing a new via: {len(redo)}, no room for {failed or 'none'}")
    for net, (_, pads) in AREAS.items():
        got = []
        for (tag, num), want in pads.items():
            p = cu.pad(tag, num)
            assert p.GetNetname() == net, (tag, num, p.GetNetname())
            got.append((f"{tag}.{num}", cu.safe_via(p, want), want))
        short = [f"{n} {g} of {w}" for n, g, w in got if g < w]
        print(f"{net} area: {sum(g for _, g, _ in got)} of {sum(w for *_, w in got)} vias placed; short: {short or 'none'}")
    b.SynchronizeNetsAndNetClasses(True)
    pcbnew.SaveBoard(path, b)
    if not pcbnew.ExportSpecctraDSN(pcbnew.LoadBoard(path), str(d / "board.dsn")):
        raise SystemExit("DSN export failed")


def finish(d):
    spec = json.loads((d / "spec.json").read_text())
    sys.path.insert(0, spec["engine_routing"])
    import route_pcb
    out = str(d / "routed.kicad_pcb")
    route_pcb.do_import(d, d / "board.ses", out)
    b = pcbnew.LoadBoard(out)
    for layer in (F, BK):
        z = pcbnew.ZONE(b)
        z.SetLayer(layer)
        z.SetNet(b.FindNet(spec["ground"]))
        z.SetLocalClearance(MM(0.2))
        z.SetMinThickness(MM(0.2))
        z.SetThermalReliefGap(MM(0.25))
        z.SetThermalReliefSpokeWidth(MM(0.25))
        z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
        o = z.Outline()
        o.NewOutline()
        for x, y in plane_outline(spec):
            o.Append(MM(x), MM(y))
        b.Add(z)
    for tag in TO_EP:                                                  # heat: solid copper on the exposed pads
        for p in b.FindFootprintByReference(spec["refs"][tag]).Pads():
            if p.GetNumber() == EP:
                p.SetLocalZoneConnection(pcbnew.ZONE_CONNECTION_FULL)
    pcbnew.ZONE_FILLER(b).Fill(b.Zones())
    pcbnew.SaveBoard(out, b)


def neck(b, spec, net, layer, a, c):
    """Narrowest width (mm) of a net's poured copper on one layer, on the best path from pad a to pad c's nearest vias."""
    def via_near(s):
        p = xy(next(q for q in b.FindFootprintByReference(spec["refs"][s[0]]).Pads() if q.GetNumber() == str(s[1])))
        vs = [xy(t) for t in b.GetTracks() if t.GetClass() == "PCB_VIA" and t.GetNetname() == net]
        return min(vs, key=lambda v: math.dist(v, p))
    va, vc = via_near(a), via_near(c)
    lo, hi = 0.0, 6.0
    while hi - lo > 0.02:
        w = (lo + hi) / 2
        ok = False
        for z in b.Zones():
            if z.GetNetname() != net or z.GetIsRuleArea() or not z.IsOnLayer(layer):
                continue
            s = pcbnew.SHAPE_POLY_SET(z.GetFilledPolysList(layer))
            s.Unfracture()             # fills are stored with zero-width cuts from each hole to the outline: Deflate opens them
            s.Deflate(MM(w / 2), pcbnew.CORNER_STRATEGY_CHAMFER_ALL_CORNERS, MM(0.005))
            for i in range(s.OutlineCount()):
                one = pcbnew.SHAPE_POLY_SET(s.Outline(i))
                for h in range(s.HoleCount(i)):
                    one.AddHole(s.Hole(i, h))
                reach = MM(w / 2 + 0.35)                                # back out to the via's edge
                ok |= all(one.Collide(vec(p), reach) for p in (va, vc))
        lo, hi = (w, hi) if ok else (lo, w)
    return round(lo, 2)


NECKS = [("VLED", ("C_VLED", 1), ("J_LED1", 1)), ("VLED", ("C_VLED", 1), ("J_LED2", 1)), ("VLED", ("C_VLED", 1), ("J_LED3", 1)),
         ("VSYS", ("Q_PWR", 3), ("C_VSYS", 1)), ("VSYS", ("Q_PWR", 3), ("C17", 1)),
         ("+3V3", ("C_LDO_OUT", 1), ("C_MCU_BULK", 1))]


def report(d):
    b = pcbnew.LoadBoard(str(d / "routed.kicad_pcb"))
    spec = json.loads((d / "spec.json").read_text())
    necks = [(n, f"{a[0]} to {c[0]}", neck(b, spec, n, pcbnew.In2_Cu, a, c)) for n, a, c in NECKS]
    length, widths, vias = defaultdict(lambda: defaultdict(float)), defaultdict(lambda: defaultdict(float)), defaultdict(int)
    for t in b.GetTracks():
        n = t.GetNetname()
        if t.GetClass() == "PCB_VIA":
            vias[n] += 1
        else:
            length[n][t.GetLayerName()] += TO(t.GetLength())
            widths[n][round(TO(t.GetWidth()), 3)] += TO(t.GetLength())
    print("REPORT " + json.dumps({"necks": necks, "nets": {n: {"mm": {k: round(v, 1) for k, v in length[n].items()},
                                              "widths": {str(k): round(v, 1) for k, v in sorted(widths[n].items())},
                                              "vias": vias.get(n, 0)} for n in sorted(set(length) | set(vias))}}))


if __name__ == "__main__":
    {"prep": prep, "finish": finish, "report": report}[sys.argv[1]](Path(sys.argv[2]))
