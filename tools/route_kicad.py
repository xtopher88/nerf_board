"""Runs under KiCad's Python, on the copy that tools/route.py makes.

  route_kicad.py prep <dir>      planes and power areas, the engine's fan-out, this board's locked copper, board.dsn
  route_kicad.py finish <dir>    import board.ses, add GND pours on both outer layers, write routed.kicad_pcb
  route_kicad.py dump <dir>      write items.json for tools/maze.py
  route_kicad.py finish_maze <dir>   add maze.json's tracks and vias instead of board.ses, then as finish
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
F, BK = pcbnew.F_Cu, pcbnew.B_Cu

# ---- power copper --------------------------------------------------------------------------------------------------
AREA_GAP = 0.4
AREAS = {      # In2: right-angled outlines, and how many vias each pad gets (pads not listed are left to the router)
    # LED switch, up the left edge to LED1/LED2, and down to a strip that crosses to LED3 between the USB-C shell legs
    "VLED": ([(-13.4, 16.2), (-8.4, 16.2), (-8.4, 19.1), (-6.8, 19.1), (-6.8, 8.6), (-9.2, 8.6), (-9.2, 3.4), (-10.5, 3.4),
              (-10.5, -3.8), (-10.0, -3.8), (-10.0, -15.9), (7.8, -15.9), (7.8, -14.5), (13.4, -14.5), (13.4, -19.9),
              (-13.4, -19.9)],
             {("C_VLED", 1): 3, ("J_LED1", 1): 1, ("J_LED2", 1): 1}),
    # The USB pair is at x -2.9 and -2.5 on B.Cu: no area edge may run along it.
    # The middle of the board, from Q1 and the bulk capacitors (joined in TRUNKS) to the amplifier
    "VSYS": ([(-6.0, -3.1), (-3.6, -3.1), (-3.6, -4.9), (4.6, -4.9), (4.6, -10.3), (7.4, -10.3), (7.4, -15.4),
              (-9.5, -15.4), (-9.5, -7.4), (-6.0, -7.4)], {}),
}
MORE_VIAS = {("C_LDO_OUT", 1): 2, ("C_MCU_BULK", 1): 1}     # on top of the fan-out's own, for the 3V3 current
# No vias here, so the power copper on In2 keeps its full width: x0, x1, z0, z1
NO_VIAS = {"VLED_STRIP": (-6.5, 4.8, -19.9, -18.0), "VLED_UP": (-12.3, -10.4, -4.5, 12.6),
           "VLED_DOWN": (-12.6, -10.3, -15.2, -8.0), "VSYS_NECK": (-5.95, -3.5, -8.0, -4.95)}
# tools/maze.py puts no signal vias here either (ground vias are allowed): the rest of the VLED column, and the VSYS path to the amplifier
NO_SIGNAL_VIAS = [(-13.4, -9.2, 3.4, 16.2), (-13.4, -10.0, -15.9, 3.4), (-7.4, -4.3, -11.5, -4.95)]
# Poured on an outer layer too: net, layer, outline. It stays clear of the rear USB-C legs, which need the ground pour.
SECOND_LAYER = [("VLED", F, [(-13.4, 16.2), (-9.2, 16.2), (-9.2, 3.4), (-10.5, 3.4), (-10.5, -3.8), (-10.0, -3.8),
                             (-10.0, -18.0), (7.8, -18.0), (7.8, -14.5), (13.4, -14.5), (13.4, -19.9), (-13.4, -19.9)])]
# No tracks or vias under the M2 screw head, only the ground pour: hole tags, and the radius (a 4 mm head needs 2.0)
SCREWS, SCREW_R = ("H_MID",), 2.25
# Wide locked tracks: net, steps. A step is ("F" or "B", width, [points]) or ("via", point). A point is (x, z) or (tag, pad).
TRUNKS = [
    # battery connector (back), through four vias, to the fuse (front)
    ("VBAT_IN", [("B", 1.0, [("J_BAT", 1), (-7.8, -10.7), (-8.6, -10.7), (-8.6, -11.5), (-7.8, -11.5), (-7.8, -10.7)]),
                 ("via", (-7.8, -10.7)), ("via", (-8.6, -10.7)), ("via", (-8.6, -11.5)), ("via", (-7.8, -11.5)),
                 ("F", 1.0, [(-7.8, -10.7), (-8.6, -10.7), (-8.6, -11.5), ("F_BAT", 1)]),
                 ("F", 1.0, [(-7.8, -10.7), (-7.8, -11.5), (-8.6, -11.5)])]),
    # fuse to the charger and to the LED switch, all on the front
    ("VBAT", [("F", 1.0, [("F_BAT", 2), (-5.55, -12.75), (-2.95, -12.75), (-2.58, -12.38), ("C_CHG_BAT", 1)]),
              ("F", 0.8, [("F_BAT", 2), (-6.35, -12.0), (-6.4, -8.3), ("C_LEDSW_IN", 1)]),
              ("F", 0.6, [("C_LEDSW_IN", 1), ("U_LEDSW", 1)]),
              ("F", 0.25, [("R5", 1), (-6.4, -8.3)])]),                 # battery sense
    ("CHG_OUT", [("F", 0.8, [("C_CHG_OUT", 1), (3.47, -10.4), ("Q_PWR", 2)]), ("F", 0.25, [("R_PGOOD", 1), ("Q_PWR", 2)])]),
    # Q1 to the three bulk capacitors, and four vias down to the VSYS area
    ("VSYS", [("F", 0.6, [("Q_PWR", 3), (5.6, -13.58)]),
              ("F", 1.0, [(5.6, -13.58), (6.6, -13.58), ("C_VSYS", 1), ("C_VSYS2", 1), ("C_VSYS3", 1)]),
              ("F", 0.8, [(5.6, -13.58), (5.7, -14.6), (6.6, -14.6), (6.6, -13.58)]), ("F", 0.6, [(4.8, -14.6), (5.7, -14.6)]),
              ("via", (5.6, -13.58)), ("via", (4.8, -14.6)), ("via", (5.7, -14.6)), ("via", (6.6, -14.6))]),
    # bulk capacitors to the LDO
    ("VSYS", [("F", 0.6, [("C_VSYS3", 1), ("C_LDO_IN", 1)]),
              ("F", 0.4, [("C_LDO_IN", 1), (13.55, -10.81), ("U_LDO", 3)]),
              ("F", 0.4, [(13.55, -10.81), (11.65, -10.81), ("U_LDO", 1)])]),
    # the VSYS area to the amplifier (back)
    ("VSYS", [("B", 0.4, [("U_AMP", 8), ("C18", 1)]), ("B", 0.6, [("C18", 1), (-8.63, -3.4), (-6.28, -3.4), ("C17", 1)])]),
    ("VSYS", [("B", 0.6, [("C17", 1), (-6.28, -3.4), (-6.28, -3.65), (-5.25, -3.75), (-5.25, -4.55)]),
              ("via", (-5.25, -3.75)), ("via", (-5.25, -4.55))]),
    ("VLED", [("F", 0.6, [("U_LEDSW", 6), ("C_VLED", 1)]),
              # each LED connector's supply pad also has a via under the connector, past Molex's ground-only area
              ("B", 0.35, [("J_LED1", 1), (-11.5, 15.17), (-12.0, 15.17), (-12.6, 15.27)]), ("via", (-12.6, 15.27)),
              ("B", 0.35, [("J_LED2", 1), (-11.5, 6.82), (-12.0, 6.82), (-12.6, 6.92)]), ("via", (-12.6, 6.92)),
              ("B", 0.35, [("J_LED3", 1), (11.5, -15.32), (12.0, -15.32), (12.6, -15.42)]), ("via", (12.6, -15.42)),
              ("B", 0.5, [("J_LED3", 1), (9.95, -15.1)]), ("via", (9.95, -15.1)),
              # each LED buffer's supply pin, with a via under the chip
              ("B", 0.5, [("U_LED1", 5), (-7.46, 18.41)]), ("via", (-7.46, 18.41)),
              ("B", 0.5, [("U_LED2", 5), (-7.46, 10.06)]), ("via", (-7.46, 10.06)),
              ("B", 0.5, [("U_LED3", 5), (7.46, -18.05)]), ("via", (7.46, -18.05)),
              # both ends of the front-layer strip down to In2
              ("via", (-7.2, -18.9)), ("via", (5.2, -19.1))]),
    # USB power: both connector pads joined under the shell, then on the front to EN1's resistor and the ESD chip
    ("VBUS", [("B", 0.3, [("J_USB", "A9"), (-2.25, -16.7), (-1.5, -17.6), (-0.7, -17.6), (1.5, -17.6), (2.25, -16.7), ("J_USB", "A4")]),
              ("via", (-1.5, -17.6)), ("via", (-0.7, -17.6)),
              ("F", 0.5, [(-1.5, -17.6), (-0.7, -17.6), (0.4, -16.5), (0.4, -12.95), (0.4, -12.1)]),
              # round the USB pair to the charger
              ("F", 0.4, [(0.4, -12.95), (2.9, -12.95)]), ("via", (2.9, -12.95)),
              ("B", 0.4, [(2.9, -12.95), (3.4, -12.45), (3.4, -8.48), (1.72, -6.8)]), ("via", (1.72, -6.8)), ("F", 0.4, [(1.72, -6.8), ("C_CHG_IN", 1)]),
              ("F", 0.3, [(0.4, -12.1), ("R_EN1_TOP", 1)]), ("via", (0.4, -12.1)),
              ("B", 0.4, [(0.4, -12.1), (0.0, -11.7), ("U_ESD", 5)])]),
    # USB data, side by side on the back from the ESD chip to the series resistors, then to the module's pins on the front
    # at the connector, with no vias: A6 joins B6 above the pad row and A7 joins B7 below it
    ("USB_DP", [("B", 0.2, [("J_USB", "B6"), (-0.75, -15.06), (-0.95, -14.85), ("U_ESD", 3), ("U_ESD", 4)]),
                ("B", 0.15, [("J_USB", "A6"), (0.25, -14.85), (-0.95, -14.85)])]),
    ("USB_DM", [("B", 0.2, [("J_USB", "B7"), (0.75, -15.06), (0.95, -14.85), ("U_ESD", 1), ("U_ESD", 6)]),
                ("B", 0.2, [("J_USB", "A7"), (-0.25, -16.86), (0.75, -16.86), ("J_USB", "B7")])]),
    ("USB_DP", [("B", 0.2, [("U_ESD", 4), (-1.45, -10.46), (-2.5, -10.46), (-2.9, -10.06), (-2.9, 4.6), (-3.3, 5.0), ("R_DP", 1)])]),
    ("USB_DM", [("B", 0.2, [("U_ESD", 6), (0.95, -10.2), (0.8, -10.05), (-2.3, -10.05), (-2.5, -9.85), (-2.5, 5.87), (-2.9, 6.27),
                            ("R_DM", 1)])]),
    ("MCU_DP", [("B", 0.2, [("R_DP", 2), (-5.5, 5.0)]), ("via", (-5.5, 5.0)), ("F", 0.2, [(-5.5, 5.0), ("U_MCU", 14)])]),
    ("MCU_DM", [("B", 0.2, [("R_DM", 2), (-5.5, 6.27)]), ("via", (-5.5, 6.27)), ("F", 0.2, [(-5.5, 6.27), ("U_MCU", 13)])]),
    # each button straight up its own edge of the board on the front (SW_PADS: the two pads of each button)
    ("EN", [("F", 0.2, [(-8.925, -20.3), (-8.9, -19.0), (-9.55, -18.35), (-10.75, -18.35), (-11.4, -19.0), (-11.375, -20.3)]),
            ("F", 0.2, [(-10.75, -18.35), (-13.9, -18.35), (-14.55, -17.7), (-14.55, 17.95), (-14.11, 18.39), (-10.86, 18.39)])]),
    ("BOOT", [("F", 0.2, [(8.925, -20.3), (8.9, -19.0), (9.55, -18.35), (10.75, -18.35), (11.4, -19.0), (11.375, -20.3)]),
              ("F", 0.2, [(10.75, -18.35), (13.9, -18.35), (14.55, -17.7), (14.55, 4.35), (13.9, 5.0), (11.69, 5.0), ("U_MCU", 27)]),
              ("F", 0.2, [(11.69, 5.0), ("R_BOOT", 2)])]),
    ("+3V3", [("F", 0.6, [("U_LDO", 5), ("C_LDO_OUT", 1)])]),
    # ground side of the bulk capacitors
    ("GND", [("F", 1.0, [("C_VSYS", 2), (9.9, -16.53), ("C_VSYS2", 2), (12.3, -16.53), ("C_VSYS3", 2)]),
             ("F", 0.5, [(9.9, -16.53), (9.9, -17.65)]), ("via", (9.9, -17.65)),
             ("F", 0.5, [(12.3, -16.53), (12.3, -17.65)]), ("via", (12.3, -17.65)),
             ("F", 0.5, [("C_VSYS3", 2), (13.2, -17.65)]), ("via", (13.2, -17.65))]),
    # the ESD chip's ground, shared with EN1's resistor
    ("GND", [("B", 0.3, [("U_ESD", 2), (-0.35, -14.32)]), ("via", (-0.35, -14.32)),
             ("F", 0.25, [("R_EN1_BOT", 2), (-0.35, -14.32)])]),
    ("GND", [("F", 0.25, [("R6", 2), (-7.6, -6.4)]), ("via", (-7.6, -6.4))]),
    # 3V3 vias between J5's ground-only areas
    ("+3V3", [("F", 0.25, [("R_BOOT", 1), (12.5, 7.0)]), ("via", (12.5, 7.0)),
              ("F", 0.25, [("R26", 2), (13.41, 7.0)]), ("via", (13.41, 7.0))]),
    ("CHG_ISET", [("F", 0.2, [("U_CHG", 16), (-0.53, -7.38), ("R_ISET", 1)])]),
    # USB-C ground pads to the rear shell legs: tracks round the legs cut off the pour's own spokes
    ("GND", [("B", 0.4, [("J_USB", "A1"), (4.32, -16.72)]), ("B", 0.4, [("J_USB", "B1"), (-4.32, -16.72)])]),
]
# Short 0.25 mm links from the chips' 0.25 mm power pads to their capacitors, so the rest of each net can be wider.
LINKS = [
    [("U_CHG", 2), ("U_CHG", 3), ("C_CHG_BAT", 1)],                     # VBAT
    [("U_CHG", 10), ("U_CHG", 11), ("C_CHG_OUT", 1)],                   # CHG_OUT
    [("U_CHG", 13), ("C_CHG_IN", 1)],                                   # VBUS
    [("U_AMP", 7), ("U_AMP", 8)],                                       # VSYS
    [("U_AMP", 9), ("J_SPK", 1)],                                       # SPK_P
    [("U_AMP", 10), ("J_SPK", 2)],                                      # SPK_N
    [("U_LED1", 5), ("C_LED1", 1)], [("U_LED2", 5), ("C_LED2", 1)], [("U_LED3", 5), ("C_LED3", 1)],      # VLED
    [("R_EN", 1), ("C_MCU_BULK", 1)],                                   # +3V3
    [("U_MCU", 3), ("C_EN", 1), (-10.86, 18.39), ("R_EN", 2)],                           # EN: the reset filter at the module's pin
]
# Ground pins that go straight to the pad under their own chip, which has its own thermal vias. A via for each pin would
# block the signal pins beside it.
TO_EP = {"U_AMP": (3, 11, 15), "U_CHG": (4, 5, 8)}
EP = "17"
LINK_W, EP_W, STUB_W = 0.25, 0.2, 0.25
VIA_D, VIA_DRILL, CLR = 0.6, 0.3, 0.16
GND_ONLY, NO_COPPER = "MLP_GND_ONLY", "SKRT_NO_COPPER"                  # rule areas in the connector and button footprints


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
        self.no = {GND_ONLY: [], NO_COPPER: []}                        # name -> [(layer, outline)]
        self.pads, self.tracks = [], None
        self.screws = [xy(b.FindFootprintByReference(spec["refs"][t])) for t in SCREWS]
        for fp in b.GetFootprints():
            for z in fp.Zones():
                if z.GetZoneName() in self.no:
                    o = z.Outline().Outline(0)
                    pts = [(TO(o.CPoint(i).x), TO(o.CPoint(i).y)) for i in range(o.PointCount())]
                    self.no[z.GetZoneName()] += [(la, pts) for la in (F, BK) if z.GetLayerSet().Contains(la)]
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
        side = BK if fp.IsFlipped() else F
        return next(p for p in fp.Pads() if p.GetNumber() == str(num) and p.GetAttribute() == pcbnew.PAD_ATTRIB_SMD
                    and p.IsOnLayer(side))

    @staticmethod
    def side(pad):
        return F if pad.IsOnLayer(F) else BK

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

    def forbidden(self, net, p, r, layers=(F, BK)):
        if any(math.dist(p, s) < SCREW_R + r + 0.05 for s in self.screws):
            return True
        names = [NO_COPPER] + ([] if net == self.spec["ground"] else [GND_ONLY])
        return any(inside(a, p) or edge_dist(a, p) < r + 0.02 for n in names for la, a in self.no[n] if la in layers)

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
        net, c, layer = pad.GetNet(), xy(pad), self.side(pad)
        size = pad.GetBoundingBox()
        w = min(0.5 if net.GetNetname() in AREAS else STUB_W, TO(min(size.GetWidth(), size.GetHeight())))
        done = 0
        for k in range(60):
            r = 0.5 + 0.05 * k
            for i in range(72):
                p = (c[0] + r * math.cos(math.radians(5 * i)), c[1] + r * math.sin(math.radians(5 * i)))
                if not self.via_ok(net, p) or any(self.forbidden(net.GetNetname(), q, w / 2 - 0.02, (layer,))
                                                  for q in along(c, p)):
                    continue
                if self.collides(pcbnew.SHAPE_SEGMENT(vec(c), vec(p), MM(w)), [c, p], w / 2, layer, net.GetNetCode()):
                    continue
                self.track(net, c, p, w, layer)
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
    used = {t.m_Uuid.AsString() for _, stubs in groups for t, _ in stubs}
    for t, s, e in tracks:
        if t.m_Uuid.AsString() not in used:                             # a link to another pad's via
            groups.append((None, [(t, next((p for q, n, p in pads if n == t.GetNetCode() and (same(q, s) or same(q, e))), None))]))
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
            mine += [cu.track(p.GetNet(), (px, py), m, EP_W, cu.side(p)), cu.track(p.GetNet(), m, (cx, cy), EP_W, cu.side(p))]
    for steps in LINKS:
        nets = {cu.pad(*s).GetNetname() for s in steps if isinstance(s[0], str)}
        assert len(nets) == 1, (steps, nets)
        pts = [cu.point(s) for s in steps]
        la = cu.side(cu.pad(*steps[0]))
        assert all(cu.side(cu.pad(*q)) == la for q in steps if isinstance(q[0], str)), steps
        mine += [cu.track(cu.pad(*steps[0]).GetNet(), p, q, LINK_W, la) for p, q in zip(pts, pts[1:])]
    for name, steps in TRUNKS:
        net = b.FindNet(name)
        for s in steps:
            if s[0] == "via":
                mine.append(cu.via(net, cu.k(s[1])))
                continue
            assert all(cu.pad(*q).GetNetname() == name for q in s[2] if isinstance(q[0], str)), (name, s)
            la = F if s[0] == "F" else BK
            assert all(cu.side(cu.pad(*q)) == la for q in s[2] if isinstance(q[0], str)), (name, s)
            pts = [cu.point(q) for q in s[2]]
            mine += [cu.track(net, p, q, s[1], la) for p, q in zip(pts, pts[1:])]

    # Remove fan-out that is not wanted, is in the way of that copper, or is in a ground-only area. Give those pads a new via.
    own = {cu.pad(t, n).m_Uuid.AsString() for t, pins in TO_EP.items() for n in pins}

    def clash(t):
        is_via = t.GetClass() == "PCB_VIA"
        pts = [xy(t)] if is_via else along(*ends(t))
        on = (F, BK) if is_via else (t.GetLayer(),)
        if any(cu.forbidden(t.GetNetname(), p, VIA_D / 2 if is_via else TO(t.GetWidth()) / 2 - 0.02, on) for p in pts):
            return True
        if is_via and any(m.GetClass() == "PCB_VIA" and math.dist(xy(m), xy(t)) < VIA_D + CLR for m in mine):
            return True
        return any(m.GetNetCode() != t.GetNetCode() and m.IsOnLayer(la) and t.IsOnLayer(la)
                   and m.GetEffectiveShape(la).Collide(t.GetEffectiveShape(la), MM(CLR)) for la in (F, BK) for m in mine)

    redo, removed = [], 0
    for v, stubs in groups:
        drop = stubs if (v is not None and clash(v)) or any(clash(t) for t, _ in stubs) else \
            [(t, p) for t, p in stubs if p is not None and p.m_Uuid.AsString() in own]
        if not drop:
            continue
        assert all(p is not None for _, p in drop), "a fan-out stub does not start at a pad"
        redo += [p for _, p in drop if p.m_Uuid.AsString() not in own]
        whole = v is not None and len(drop) == len(stubs)
        for t, _ in drop:
            b.Delete(t)
        if whole:
            b.Delete(v)
        removed += len(drop)
    cu.tracks = None
    done = [q for m in mine if m.GetClass() == "PCB_TRACK" for q in ends(m)]
    redo = [p for p in redo if not any(same(xy(p), q) for q in done)]   # already joined by this board's copper
    joined = [q for t in b.GetTracks() if t.GetClass() == "PCB_TRACK" for q in ends(t)]
    seen = {p.m_Uuid.AsString() for p in redo} | own
    for f in b.GetFootprints():
        plated = {p.GetNumber() for p in f.Pads() if p.GetAttribute() == pcbnew.PAD_ATTRIB_PTH}
        for p in f.Pads():
            if p.GetNetname() in spec["planes"].values() and p.GetAttribute() == pcbnew.PAD_ATTRIB_SMD and p.GetNumber() not in plated \
                    and p.m_Uuid.AsString() not in seen and not any(same(xy(p), q) for q in joined):
                redo.append(p)
    failed = [f"{p.GetParentFootprint().GetReference()}.{p.GetNumber()}:{p.GetNetname()}" for p in redo if not cu.safe_via(p)]
    print(f"fan-out stubs removed: {removed}; pads needing a new via: {len(redo)}, no room for {failed or 'none'}")
    for (tag, num), want in MORE_VIAS.items():
        print(f"extra vias at {tag}.{num}: {cu.safe_via(cu.pad(tag, num), want)} of {want}")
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
    pours(b, spec)
    pcbnew.SaveBoard(out, b)


def pours(b, spec):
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
    for net, layer, outline in SECOND_LAYER:
        z = pcbnew.ZONE(b)
        z.SetLayer(layer)
        z.SetNet(b.FindNet(net))
        z.SetAssignedPriority(2)
        z.SetLocalClearance(MM(0.2))
        z.SetMinThickness(MM(0.3))
        z.SetPadConnection(pcbnew.ZONE_CONNECTION_THERMAL)
        z.SetThermalReliefGap(MM(0.25))
        z.SetThermalReliefSpokeWidth(MM(0.5))
        z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
        o = z.Outline()
        o.NewOutline()
        for x, y in outline:
            o.Append(MM(spec["origin"][0] + x), MM(spec["origin"][1] - y))
        b.Add(z)
    for tag in TO_EP:                                                  # heat: solid copper on the exposed pads
        for p in b.FindFootprintByReference(spec["refs"][tag]).Pads():
            if p.GetNumber() == EP:
                p.SetLocalZoneConnection(pcbnew.ZONE_CONNECTION_FULL)
    pcbnew.ZONE_FILLER(b).Fill(b.Zones())


def dump(d):
    """items.json for maze.py: everything that is fixed, and what is already joined on each net. Coordinates are KiCad mm."""
    spec = json.loads((d / "spec.json").read_text())
    b = pcbnew.LoadBoard(str(d / "board.kicad_pcb"))
    ox, oy = spec["origin"]
    planes = set(spec["planes"].values())
    b.BuildConnectivity()
    conn = b.GetConnectivity()
    items = {"edge": [ox - spec["w"] / 2, oy - spec["h"] / 2, ox + spec["w"] / 2, oy + spec["h"] / 2], "corner": spec["r"],
             "pads": [], "tracks": [], "vias": [], "areas": [], "groups": {}}
    nodes = defaultdict(list)
    for f in b.GetFootprints():
        for p in f.Pads():
            r = p.GetBoundingBox()
            rect = [TO(r.GetLeft()), TO(r.GetTop()), TO(r.GetRight()), TO(r.GetBottom())]
            on = [i for i, la in enumerate((F, BK)) if p.IsOnLayer(la)]
            if p.GetAttribute() == pcbnew.PAD_ATTRIB_NPTH:
                on = []
            hole = p.GetDrillSize().x > 0
            if not on and not hole:
                continue
            items["pads"].append({"net": p.GetNetname(), "layers": on, "rect": rect, "hole": hole})
            if p.GetNetname() and p.GetNetname() not in planes and not p.GetNetname().startswith("unconnected-"):
                nodes[p.GetNetname()].append((p, rect, on, None))
    for t in b.GetTracks():
        net = t.GetNetname()
        if t.GetClass() == "PCB_VIA":
            items["vias"].append({"net": net, "at": xy(t)})
            pts = [(0, *xy(t)), (1, *xy(t))]
        else:
            la = 0 if t.GetLayer() == F else 1
            items["tracks"].append({"net": net, "layer": la, "a": ends(t)[0], "b": ends(t)[1], "w": TO(t.GetWidth())})
            pts = [(la, *q) for q in ends(t)]
        if net not in planes:
            nodes[net].append((t, None, None, pts))
    for net, lst in nodes.items():
        parent = list(range(len(lst)))

        def find(i):
            while parent[i] != i:
                i = parent[i]
            return i
        index = {n[0].m_Uuid.AsString(): i for i, n in enumerate(lst)}
        for i, n in enumerate(lst):
            for c in conn.GetConnectedItems(n[0]):
                j = index.get(c.m_Uuid.AsString())
                if j is not None:
                    parent[find(i)] = find(j)
        if net in AREAS:                                               # vias that land in the net's own In2 copper are joined
            via = [i for i, n in enumerate(lst) if n[0].GetClass() == "PCB_VIA"]
            for i in via[1:]:
                parent[find(i)] = find(via[0])
        groups = defaultdict(lambda: {"pads": [], "points": []})
        for i, (_, rect, on, pts) in enumerate(lst):
            if rect:
                groups[find(i)]["pads"].append([rect, on])
            else:
                groups[find(i)]["points"] += pts
        items["groups"][net] = list(groups.values())
    rule = [z for z in b.Zones() if z.GetIsRuleArea()] + [z for f in b.GetFootprints() for z in f.Zones() if z.GetIsRuleArea()]
    for z in rule:
        o = z.Outline().Outline(0)
        only_gnd = z.GetZoneName() == GND_ONLY                         # every net routed here is not ground
        items["areas"].append({"pts": [(TO(o.CPoint(i).x), TO(o.CPoint(i).y)) for i in range(o.PointCount())],
                               "layers": [i for i, la in enumerate((F, BK)) if z.GetLayerSet().Contains(la)],
                               "tracks": only_gnd or z.GetDoNotAllowTracks(), "vias": only_gnd or z.GetDoNotAllowVias()})
    for x0, x1, z0, z1 in NO_SIGNAL_VIAS:
        items["areas"].append({"pts": [(ox + x, oy - z) for x, z in ((x0, z0), (x1, z0), (x1, z1), (x0, z1))],
                               "layers": [], "tracks": False, "vias": True})
    (d / "items.json").write_text(json.dumps(items))
    print("items.json:", {k: len(v) for k, v in items.items() if k not in ("edge", "corner")})


def prune(b):
    """Remove short pieces (under 0.5 mm) with a free end, left where the router joined a track."""
    removed = 0
    while True:
        b.BuildConnectivity()
        c = b.GetConnectivity()
        free = [t for t in b.GetTracks() if t.GetClass() == "PCB_TRACK" and t.GetLength() < MM(0.5)
                and t.GetNetname() not in AREAS and c.TestTrackEndpointDangling(t, False)]
        if not free:
            break
        for t in free:
            b.Delete(t)
            removed += 1
    print("short dangling pieces removed:", removed)


STITCH_STEP, STITCH_NEAR = 0.5, 2.2


def stitch(b, spec):
    """Extra ground vias joining the outer pours to In1, about every 2.2 mm, outside the VLED and VSYS copper."""
    cu = Copper(b, spec)
    net = b.FindNet(spec["ground"])
    have = [xy(t) for t in b.GetTracks() if t.GetClass() == "PCB_VIA" and t.GetNetname() == spec["ground"]]
    n = 0
    for j in range(int(spec["h"] / STITCH_STEP)):
        for i in range(int(spec["w"] / STITCH_STEP)):
            p = (cu.ox - spec["w"] / 2 + i * STITCH_STEP, cu.oy - spec["h"] / 2 + j * STITCH_STEP)
            if any(math.dist(p, q) < STITCH_NEAR for q in have):
                continue
            if any(inside(a, p) or edge_dist(a, p) < 1.0 for a in cu.areas.values()) or not cu.via_ok(net, p):
                continue
            v = cu.via(net, p)
            v.SetLocked(False)
            have.append(p)
            n += 1
    print("ground stitching vias:", n)


def finish_maze(d):
    spec = json.loads((d / "spec.json").read_text())
    m = json.loads((d / "maze.json").read_text())
    b = pcbnew.LoadBoard(str(d / "board.kicad_pcb"))
    for t in b.GetTracks():
        t.SetLocked(False)
    for s in m["tracks"]:
        t = pcbnew.PCB_TRACK(b)
        t.SetStart(vec(s["a"])); t.SetEnd(vec(s["b"])); t.SetWidth(MM(m["w"])); t.SetLayer((F, BK)[s["layer"]])
        t.SetNet(b.FindNet(s["net"]))
        b.Add(t)
    for s in m["vias"]:
        v = pcbnew.PCB_VIA(b)
        v.SetPosition(vec(s["at"])); v.SetViaType(pcbnew.VIATYPE_THROUGH); v.SetLayerPair(F, BK)
        v.SetWidth(MM(VIA_D)); v.SetDrill(MM(VIA_DRILL)); v.SetNet(b.FindNet(s["net"]))
        b.Add(v)
    prune(b)
    stitch(b, spec)
    pours(b, spec)
    pcbnew.SaveBoard(str(d / "routed.kicad_pcb"), b)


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
         ("VSYS", ("Q_PWR", 3), ("C17", 1)), ("+3V3", ("C_LDO_OUT", 1), ("C_MCU_BULK", 1))]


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
    {"prep": prep, "finish": finish, "dump": dump, "finish_maze": finish_maze, "report": report}[sys.argv[1]](Path(sys.argv[2]))
