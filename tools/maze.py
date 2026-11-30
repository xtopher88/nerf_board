"""Negotiated-congestion router for the whole board (the PathFinder method). Needs numba and numpy, not KiCad.

    python maze.py <dir> [--via 10] [--iters 150] [--seed 0] [--out maze.json]

Reads <dir>/items.json (written by `route_kicad.py dump`) and writes the tracks and vias for `route_kicad.py finish`.
Every net is routed as if the others were not there, then rerouted again and again while shared cells get more expensive,
until no two nets are too close. Ground and 3.3 V pads are routed the same way: each one needs a path to a via of its own,
or to copper that already has one. So their vias compete for space with the signals instead of being placed first.

Layers: 0 F.Cu, 1 B.Cu, 2 In2.Cu. In2 is the 3.3 V plane, so using it costs more: a little more for the power nets, and
much more for signals. In1 is ground and is never routed on. A wide net may narrow, at a cost, to reach small pins. KiCad's DRC afterwards is the real check.
"""
import argparse
import json
import math
import random
import sys
import time
from pathlib import Path

import numpy as np
from numba import njit

G = 0.1                                     # grid, mm
CLR = 0.15                                  # copper to copper, the board's rule
EDGE_CLR, NPTH_CLR = 0.31, 0.25
OWN_PAD_GAP = 0.05                          # a via may be this close to a surface pad of its own net, but never in it
HALF = np.array([0.075, 0.15, 0.3])         # half widths: signals, medium, power
NARROW = np.array([8.0, 2.0, 1.0])          # cost of a wide net's cell at each width
VIA_R = np.array([0.225, 0.3])              # small vias (0.45/0.2), and the wide nets' (0.6/0.3)
NW, NV, NL = len(HALF), len(VIA_R), 3
IN2_POWER, IN2_SIGNAL = 1.3, 2.5            # cost of a cell on In2


@njit(cache=True)
def search(own, ownv, occ, occv, hist, histv, soft, softv, net, want, vcls, use2, isplane, novia, starts, goal, pres, via_cost, NARROW,
           IN2):
    """Dijkstra from the start cells to any goal cell. Cell = layer * ny * nx + y * nx + x. A plane net may also end at a
    via: those cells are layer 3. `want` is the widest class the net may use."""
    ny, nx = own.shape[2], own.shape[3]
    plane = ny * nx
    n = 4 * plane
    dist = np.full(n, 1e18)
    prev = np.full(n, -1, np.int64)
    done = np.zeros(n, np.uint8)
    cap = 1 << 16
    hk = np.empty(cap, np.float64)
    hv = np.empty(cap, np.int64)
    m = 0
    for s in starts:
        dist[s] = 0.0
        if m >= cap:
            break
        hk[m] = 0.0
        hv[m] = s
        m += 1                              # all keys are 0: any order is a heap
    dx = (1, -1, 0, 0, 1, 1, -1, -1)
    dy = (0, 0, 1, -1, 1, -1, 1, -1)
    while m > 0:
        key = hk[0]
        u = hv[0]
        m -= 1
        lk, lv = hk[m], hv[m]
        i = 0
        while True:
            c = 2 * i + 1
            if c >= m:
                break
            if c + 1 < m and hk[c + 1] < hk[c]:
                c += 1
            if hk[c] >= lk:
                break
            hk[i] = hk[c]
            hv[i] = hv[c]
            i = c
        hk[i] = lk
        hv[i] = lv
        if done[u]:
            continue
        done[u] = 1
        if goal[u] or u >= 3 * plane:
            return u, prev
        la = u // plane
        r = u - la * plane
        y = r // nx
        x = r - y * nx
        for k in range(12):
            if k < 8:
                xx, yy, ll = x + dx[k], y + dy[k], la
                if xx < 0 or yy < 0 or xx >= nx or yy >= ny:
                    continue
                best = 1e18
                for w in range(1 if ll == 2 and want > 0 else 0, want + 1):      # In2 is thin: never narrow a wide net there
                    o = own[w, ll, yy, xx]
                    if o != 0 and o != net:
                        continue
                    f = (NARROW[w] / NARROW[want]) * (1.0 + pres * occ[w, ll, yy, xx])
                    if f < best:
                        best = f
                if best > 1e17:
                    continue
                step = (10.0 if k < 4 else 14.15) * (1.0 + hist[ll, yy, xx]) * best * soft[ll, yy, xx]
                if ll == 2:
                    step *= IN2
            else:
                ll = k - 8
                if ll == la or (ll == 2 and not use2) or (ll == 3 and not isplane):
                    continue
                xx, yy = x, y
                if novia[y * nx + x]:
                    continue
                o = ownv[vcls, y, x]
                if o != 0 and o != net:
                    continue
                if ll < 3:
                    o = own[0, ll, y, x]
                    if o != 0 and o != net:
                        continue
                step = via_cost * 10.0 * (1.0 + histv[y, x]) * (1.0 + pres * occv[vcls, y, x]) * softv[y, x]
            v = ll * plane + yy * nx + xx
            nd = key + step
            if nd < dist[v] - 1e-9:
                dist[v] = nd
                prev[v] = u
                if m >= cap:
                    cap *= 2
                    a = np.empty(cap, np.float64)
                    a[:m] = hk[:m]
                    hk = a
                    b = np.empty(cap, np.int64)
                    b[:m] = hv[:m]
                    hv = b
                i = m
                m += 1
                while i > 0:
                    p = (i - 1) // 2
                    if hk[p] <= nd:
                        break
                    hk[i] = hk[p]
                    hv[i] = hv[p]
                    i = p
                hk[i] = nd
                hv[i] = v
    return -1, prev


@njit(cache=True)
def grow(mark, cells, off, ny, nx, out, m):
    """Append to out every grid cell within the offsets of any cell, once (mark remembers)."""
    for q in range(cells.shape[0]):
        y, x = cells[q] // nx, cells[q] % nx
        for k in range(off.shape[0]):
            yy, xx = y + off[k, 0], x + off[k, 1]
            if yy < 0 or xx < 0 or yy >= ny or xx >= nx:
                continue
            c = yy * nx + xx
            if mark[c] == 0:
                mark[c] = 1
                out[m] = c
                m += 1
    return m


def disc(r):
    k = int(r / G) + 1
    return np.array([(j, i) for j in range(-k, k + 1) for i in range(-k, k + 1) if math.hypot(i, j) * G < r - 1e-6], np.int64)


HOLES = [tuple(q) for q in disc(0.5)]       # hole to hole: two 0.3 mm holes, 0.2 mm apart


class Router:
    def __init__(self, d, via_cost, seed):
        self.it = it = json.loads((d / "items.json").read_text())
        self.via_cost, self.rnd = via_cost, random.Random(seed)
        self.planes, self.wide, self.outer = set(it["planes"]), it["wide"], set(it["outer_only"])
        self.no_via = set(it.get("no_via", ()))
        self.x0, self.y0 = it["edge"][0], it["edge"][1]
        self.nx = int(round((it["edge"][2] - self.x0) / G)) + 1
        self.ny = int(round((it["edge"][3] - self.y0) / G)) + 1
        self.n = self.nx * self.ny
        self.X = self.x0 + np.arange(self.nx) * G
        self.Y = self.y0 + np.arange(self.ny) * G
        self.ids = {n: i + 1 for i, n in enumerate(sorted({p["net"] for p in it["pads"] if p["net"]}))}
        shape = (self.ny, self.nx)
        self.own = np.zeros((NW, NL, *shape), np.int32)
        self.ownv = np.zeros((NV, *shape), np.int32)
        self.soft = np.ones((NL, *shape))
        self.softv = np.ones(shape)
        self.static()
        self.occ = np.zeros((NW, NL, *shape), np.int32)
        self.occv = np.zeros((NV, *shape), np.int32)
        self.hist = np.zeros((NL, *shape))
        self.histv = np.zeros(shape)
        self.TT = [[disc(HALF[a] + HALF[b] + CLR) for b in range(NW)] for a in range(NW)]
        self.TV = [[disc(HALF[a] + VIA_R[b] + CLR) for b in range(NV)] for a in range(NW)]
        self.VV = [[disc(VIA_R[a] + VIA_R[b] + CLR) for b in range(NV)] for a in range(NV)]
        self.mark, self.buf = np.zeros(self.n, np.uint8), np.empty(self.n, np.int64)
        self.routes, self.stuck = {}, {}

    # ---- fixed copper ------------------------------------------------------------------------------------------------
    def window(self, x0, y0, x1, y1, m):
        a = max(0, int((x0 - m - self.x0) / G) - 1), max(0, int((y0 - m - self.y0) / G) - 1)
        b = min(self.nx, int((x1 + m - self.x0) / G) + 3), min(self.ny, int((y1 + m - self.y0) / G) + 3)
        return slice(a[1], max(a[1], b[1])), slice(a[0], max(a[0], b[0]))

    @staticmethod
    def claim(a, mask, net):
        """Cells in the mask belong to this net. Cells that two nets claim, or with net -1, are closed to all."""
        a[mask & (a != 0) & (a != net)] = -1
        a[mask & (a == 0)] = net

    def rect(self, arr, r, m, net):
        w = self.window(*r, m)
        xs, ys = self.X[w[1]][None, :], self.Y[w[0]][:, None]
        dx = np.maximum(np.maximum(r[0] - xs, xs - r[2]), 0)
        dy = np.maximum(np.maximum(r[1] - ys, ys - r[3]), 0)
        self.claim(arr[w], np.hypot(dx, dy) < m - 1e-6, net)

    def poly(self, pts, m):
        """Mask: inside the outline, or nearer than m to it."""
        xs, ys = np.meshgrid(self.X, self.Y)
        hit, near = np.zeros(xs.shape, bool), np.zeros(xs.shape, bool)
        for (ax, ay), (bx, by) in zip(pts, pts[1:] + pts[:1]):
            if ay != by:
                hit ^= ((ay > ys) != (by > ys)) & (xs < ax + (ys - ay) * (bx - ax) / (by - ay))
            vx, vy = bx - ax, by - ay
            t = np.clip(((xs - ax) * vx + (ys - ay) * vy) / max(vx * vx + vy * vy, 1e-12), 0, 1)
            near |= np.hypot(xs - ax - t * vx, ys - ay - t * vy) < m
        return hit | near

    def static(self):
        it = self.it
        x0, y0, x1, y1 = it["edge"]
        xs, ys = np.meshgrid(self.X, self.Y)
        inner = np.minimum(np.minimum(xs - x0, x1 - xs), np.minimum(ys - y0, y1 - ys))
        rad = it["corner"]
        cx, cy = np.clip(xs, x0 + rad, x1 - rad), np.clip(ys, y0 + rad, y1 - rad)
        corner = (xs != cx) & (ys != cy)
        inner = np.where(corner, np.minimum(inner, rad - np.hypot(xs - cx, ys - cy)), inner)
        for w in range(NW):
            for la in range(NL):
                self.claim(self.own[w, la], inner < EDGE_CLR + HALF[w], -1)
        for v in range(NV):
            self.claim(self.ownv[v], inner < EDGE_CLR + VIA_R[v], -1)
        for p in it["pads"]:
            net = self.ids.get(p["net"], -1)
            gap = NPTH_CLR if p["npth"] else CLR
            for la in range(NL):
                if la in p["layers"] or p["npth"]:
                    for w in range(NW):
                        self.rect(self.own[w, la], p["rect"], HALF[w] + gap, net)
            for v in range(NV):
                self.rect(self.ownv[v], p["rect"], VIA_R[v] + gap, net)
                self.rect(self.ownv[v], p["rect"], VIA_R[v] + OWN_PAD_GAP, -1)
        gnd = self.ids[it["ground"]]
        for a in it["areas"]:
            net = gnd if a["ground_only"] else -1
            for la in a["layers"]:
                if a["tracks"] and la < NL:
                    for w in range(NW):
                        self.claim(self.own[w, la], self.poly(a["pts"], HALF[w] + 0.02), net)
            if a["vias"]:
                for v in range(NV):
                    self.claim(self.ownv[v], self.poly(a["pts"], VIA_R[v] + 0.02), net)
        for s in it["soft"]:                                            # allowed, but expensive
            m = self.poly(s["pts"], 0)
            for la in s["layers"]:
                self.soft[la][m] = s["cost"]
            if s["vias"]:
                self.softv[m] = s["cost"]

    # ---- nets --------------------------------------------------------------------------------------------------------
    def cell(self, la, x, y):
        i, j = int(round((x - self.x0) / G)), int(round((y - self.y0) / G))
        return la * self.n + min(max(j, 0), self.ny - 1) * self.nx + min(max(i, 0), self.nx - 1)

    def xy(self, c):
        la, r = divmod(int(c), self.n)
        j, i = divmod(r, self.nx)
        return la, self.x0 + i * G, self.y0 + j * G

    def components(self):
        """net -> list of (cells, main, joined). Cells: cell -> exact point to join (None: inside a pad). Main parts carry the
        net's current, so only they are routed wide. Joined parts already reach their plane."""
        out = {}
        for net, groups in self.it["groups"].items():
            parts = []
            for g in groups:
                cells = {}
                for r, layers in g["pads"]:
                    cx, cy = (r[0] + r[2]) / 2, (r[1] + r[3]) / 2
                    for la in layers:
                        cells[self.cell(la, cx, cy)] = (cx, cy)
                        for j in range(int((r[1] - self.y0) / G), int((r[3] - self.y0) / G) + 2):
                            for i in range(int((r[0] - self.x0) / G), int((r[2] - self.x0) / G) + 2):
                                x, y = self.x0 + i * G, self.y0 + j * G
                                if r[0] + 0.08 <= x <= r[2] - 0.08 and r[1] + 0.08 <= y <= r[3] - 0.08:
                                    cells.setdefault(self.cell(la, x, y), None)
                ok = {c: p for c, p in cells.items() if self.own0(c) in (0, self.ids[net])}
                if net not in self.planes:
                    ok = {c: p for c, p in ok.items() if c < 2 * self.n}
                assert ok, (net, g["name"], "a pad has no open grid cell")
                parts.append((ok, g["main"], g["hole"] and net in self.planes))
            if len(parts) > 1 or net in self.planes:
                out[net] = parts
        return out

    def own0(self, c):
        la, r = divmod(c, self.n)
        return self.own[0, la, r // self.nx, r % self.nx]

    def stamp(self, net, d):
        for arr, idx in self.routes[net]["stamp"]:
            arr.ravel()[idx] += d                                       # ravel of a contiguous slice is a view

    def make_stamp(self, t, v):
        """t: (width, layer) -> cells. v: {via class: cells}. Which grid cells this copper makes too close, for each class."""
        out = []
        t = {k: np.array(sorted(c), np.int64) for k, c in t.items() if c}
        v = {k: np.array(sorted(c), np.int64) for k, c in v.items() if c}

        def collect(arr, jobs):
            m = 0
            for cells, off in jobs:
                m = grow(self.mark, cells, off, self.ny, self.nx, self.buf, m)
            if m:
                idx = self.buf[:m].copy()
                self.mark[idx] = 0
                out.append((arr, idx))
        for w in range(NW):
            for la in range(NL):
                collect(self.occ[w, la], [(c, self.TT[a][w]) for (a, l), c in t.items() if l == la]
                        + [(c, self.TV[w][k]) for k, c in v.items()])
        for k in range(NV):
            collect(self.occv[k], [(c, self.TV[a][k]) for (a, _), c in t.items()] + [(c, self.VV[q][k]) for q, c in v.items()])
        return out

    def width(self, net, want, c, pres):
        """The width search() would have used at this cell."""
        la, r = divmod(int(c), self.n)
        j, i = divmod(r, self.nx)
        best, bw = 1e18, 0
        for w in range(1 if la == 2 and want > 0 else 0, want + 1):
            o = self.own[w, la, j, i]
            if o in (0, net):
                f = (NARROW[w] / NARROW[want]) * (1.0 + pres * self.occ[w, la, j, i])
                if f < best:
                    best, bw = f, w
        return bw

    def route(self, net, pres):
        if net in self.routes:
            self.stamp(net, -1)
            del self.routes[net]
        nid, isplane = self.ids[net], net in self.planes
        cls = self.wide.get(net, 0)
        vcls = 1 if cls == 2 else 0
        parts = [(dict(c), main, joined) for c, main, joined in self.parts[net]]
        self.rnd.shuffle(parts)
        parts.sort(key=lambda p: not p[1])                             # main parts first
        tree, todo, paths = {}, parts, []
        if not isplane:
            tree, todo = dict(parts[0][0]), parts[1:]
        else:
            for c, _, joined in parts:
                if joined:
                    tree.update(c)
            todo = [p for p in parts if not p[2]]
        novia = np.full(self.n, 1 if net in self.no_via else 0, np.uint8)                              # too close to this net's own vias: their holes
        while todo:
            goal = np.zeros(4 * self.n, np.uint8)
            main_left = [p for p in todo if p[1]]
            group = main_left or todo
            want = cls if main_left else 0
            if isplane:                                                 # one part at a time: to a via, or to joined copper
                part = todo[0]
                group, want, start = [part], (cls if part[1] else 0), part[0]
                if tree:
                    goal[list(tree)] = 1
            else:
                start = tree
                for p in group:
                    goal[list(p[0])] = 1
            end, prev = search(self.own, self.ownv, self.occ, self.occv, self.hist, self.histv, self.soft, self.softv, nid, want,
                               vcls, not isplane and net not in self.outer and (cls == 2 or self.in2 < 99), isplane, novia, np.array(sorted(start), np.int64), goal, pres, self.via_cost,
                               NARROW, IN2_POWER if want == 2 else self.in2)
            if end < 0:
                cells = group[0][0]                                     # for the message: where the part that is cut off is
                self.stuck[net] = tuple(round(float(v), 1) for v in self.xy(next(iter(cells))))
                return False
            path = [int(end)]
            while prev[path[-1]] >= 0:
                path.append(int(prev[path[-1]]))
            if isplane:
                hit = group[0]
                todo.remove(hit)
                e1, e0 = start.get(path[-1]), tree.get(path[0])
            else:
                hit = next(p for p in group if int(end) in p[0])
                todo.remove(hit)
                e0, e1 = hit[0][int(end)], tree.get(path[-1])
            ws = [self.width(nid, want, c, pres) if c < 3 * self.n else 0 for c in path]
            for k in range(1, len(ws) - 1):                             # no single wide cells
                if ws[k] > max(ws[k - 1], ws[k + 1]):
                    ws[k] = max(ws[k - 1], ws[k + 1])
            paths.append([path, ws, e0, e1])
            for a, b in zip(path, path[1:]):
                if a // self.n != b // self.n:
                    j, i = divmod(a % self.n, self.nx)
                    for dj, di in HOLES:
                        if 0 <= j + dj < self.ny and 0 <= i + di < self.nx:
                            novia[(j + dj) * self.nx + i + di] = 1
            tree.update({c: None for c in path if c < 3 * self.n and c not in tree})
            tree.update({c: p for c, p in hit[0].items() if c not in tree or p})
        self.store(net, paths, vcls)
        self.stamp(net, 1)
        return True

    def store(self, net, paths, vcls):
        t, v = {}, {}
        for path, ws, _, _ in paths:
            for k, c in enumerate(path):
                la, r = divmod(c, self.n)
                if la < 3:
                    t.setdefault((ws[k], la), set()).add(r)
            for a, b in zip(path, path[1:]):
                if a // self.n != b // self.n:
                    v.setdefault(vcls, set()).add(a % self.n)
        self.routes[net] = {"paths": paths, "t": t, "v": v, "vcls": vcls, "stamp": self.make_stamp(t, v)}

    def conflicts(self, net):
        """Cells of this net's tracks and vias that are too close to another net's. Its own stamp counts once."""
        r, bad, badv = self.routes[net], [], []
        for (w, la), cells in r["t"].items():
            idx = np.fromiter(cells, np.int64)
            bad += [(la, int(c)) for c in idx[self.occ[w, la].ravel()[idx] > 1]]
        for k, cells in r["v"].items():
            idx = np.fromiter(cells, np.int64)
            badv += [int(c) for c in idx[self.occv[k].ravel()[idx] > 1]]
        return bad, badv

    def lock(self, nets):
        """Route these nets by themselves and make them fixed copper. Two lines that weave round the same pins can settle in an
        order that has to cross, and the passes in run() never undo that. Alone, with a few different orders, they find the right one."""
        best = None
        for _ in range(12 if nets else 0):
            for n in nets:
                if n in self.routes:
                    self.stamp(n, -1)
                    del self.routes[n]
            self.hist[:], self.histv[:] = 0, 0
            pres, bad = 0.3, nets
            for _ in range(60):
                self.rnd.shuffle(bad)
                if not all([self.route(n, pres) for n in bad]):
                    break
                bad = [n for n in nets if any(self.conflicts(n))]
                if not bad:
                    length = sum(len(path) for n in nets for path, *_ in self.routes[n]["paths"])
                    if best is None or length < best[0]:
                        best = (length, {n: self.routes[n] for n in nets})
                    break
                for n in bad:
                    for la, c in self.conflicts(n)[0]:
                        self.hist[la].ravel()[c] += 0.4
                pres = min(pres * 1.2, 60.0)
        for n in nets:
            if n in self.routes:
                self.stamp(n, -1)
                del self.routes[n]
        self.hist[:], self.histv[:] = 0, 0
        self.locked = set()
        if best is None:
            if nets:
                print("could not route these first, so they are not locked:", nets)
            return
        for n, r in best[1].items():
            self.routes[n] = r
            self.stamp(n, 1)
        self.left, self.locked = [], set(nets)
        self.straighten()
        for n in nets:
            for w in range(NW):                                         # nothing else may come near
                for la in range(NL):
                    self.block(self.own[w, la], self.occ[w, la], n)
            for v in range(NV):
                self.block(self.ownv[v], self.occv[v], n)
        print("routed first and locked:", nets, best[0], "cells")

    def block(self, own, occ, net):
        nid = self.ids[net]
        for arr, idx in self.routes[net]["stamp"]:
            if np.shares_memory(arr, occ):
                cells = own.ravel()
                old = cells[idx]
                cells[idx] = np.where((old == 0) | (old == nid), nid, -1)

    def run(self, iters):
        self.parts = self.components()
        nets = sorted(self.parts)
        self.lock([n for n in nets if n in self.no_via])
        nets = [n for n in nets if n not in self.locked]
        print(f"grid {self.nx} x {self.ny}, {len(nets)} nets, {sum(len(p) - (n not in self.planes) for n, p in self.parts.items())} connections")
        blocked, pres, t0 = set(), 0.3, time.time()
        todo, bad = list(nets), {}
        for k in range(iters):
            self.rnd.shuffle(todo)
            for net in todo:
                if not self.route(net, pres):
                    blocked.add(net)
            if k == 0 and blocked:
                print("NO PATH even without the other nets (layer, x, y of one pad):", {n: self.stuck.get(n) for n in sorted(blocked)})
                nets = [n for n in nets if n not in blocked]
            bad = {}
            for net in nets:
                if net not in self.routes:
                    continue
                b, bv = self.conflicts(net)
                if b or bv:
                    bad[net] = len(b) + len(bv)
                    for la, c in b:
                        self.hist[la].ravel()[c] += 0.4
                    for c in bv:
                        self.histv.ravel()[c] += 0.4
            if k % 10 == 0 or not bad:
                print(f"pass {k}: {len(bad)} nets in conflict, {sum(bad.values())} cells, {time.time() - t0:.0f} s", flush=True)
            if not bad:
                break
            todo = sorted(bad) if k % 8 else list(nets)               # now and then move everything
            pres = min(pres * 1.2, 60.0)
        self.left, self.cells = sorted(set(bad) | blocked), sum(bad.values()) + 100 * len(blocked)
        print("still in conflict:", bad or "none", "| no path:", sorted(blocked) or "none")
        if bad:
            spots = {}
            for net in bad:
                for la, c in self.conflicts(net)[0]:
                    x, y = self.xy(c)[1:]
                    spots.setdefault((la, round(x * 2) / 2, round(y * 2) / 2), set()).add(net)
            print("where (layer, x, y):", {str(k): sorted(v) for k, v in sorted(spots.items())})
        return not self.left

    def straighten(self):
        """Replace stepped runs of one width by one or two straight pieces where nothing else is in the way."""
        def pieces(a, c):
            (j0, i0), (j1, i1) = a, c
            dj, di = j1 - j0, i1 - i0
            sj, si, k = np.sign(dj), np.sign(di), min(abs(dj), abs(di))
            diag = [(sj, si)] * k
            rest = [(sj, 0)] * (abs(dj) - k) + [(0, si)] * (abs(di) - k)
            for steps in (diag + rest, rest + diag):
                cells, (j, i) = [a], a
                for y, x in steps:
                    j, i = j + int(y), i + int(x)
                    cells.append((j, i))
                yield cells
        for net in sorted(self.routes):
            if net in self.left:
                continue
            self.stamp(net, -1)
            nid, r = self.ids[net], self.routes[net]
            joints = {c for path, *_ in r["paths"] for c in (path[0], path[-1])}        # where another branch joins
            new = []
            for path, ws, e0, e1 in r["paths"]:
                out, ow, i = [path[0]], [ws[0]], 0
                while i < len(path) - 1:
                    la = path[i] // self.n
                    best, j = None, i + 1
                    while la < 3 and j < len(path) and path[j] // self.n == la and ws[j] == ws[i]:
                        if j > i + 2:
                            for cells in pieces(divmod(path[i] % self.n, self.nx), divmod(path[j] % self.n, self.nx)):
                                if len(cells) <= j - i + 1 and all(self.own[ws[i], la, y, x] in (0, nid)
                                                                   and self.occ[ws[i], la, y, x] == 0 for y, x in cells):
                                    best = (j, cells)
                                    break
                        if path[j] in joints:
                            break
                        j += 1
                    if best:
                        out += [la * self.n + y * self.nx + x for y, x in best[1][1:]]
                        ow += [ws[i]] * (len(best[1]) - 1)
                        i = best[0]
                    else:
                        i += 1
                        out.append(path[i])
                        ow.append(ws[i])
                new.append([out, ow, e0, e1])
            self.store(net, new, r["vcls"])
            self.stamp(net, 1)

    def result(self):
        """Tracks and vias, with straight runs merged. Nets still in conflict are left out."""
        tracks, vias = [], []
        for net, r in self.routes.items():
            if net in self.left:
                continue
            for k, cells in r["v"].items():
                for c in sorted(cells):
                    _, x, y = self.xy(c)
                    vias.append({"net": net, "at": [x, y], "d": round(2 * VIA_R[k], 3)})
            for path, ws, e0, e1 in r["paths"]:
                pts = [self.xy(c) for c in path]
                for end, exact in ((0, e0), (-1, e1)):                # a short piece from the grid to the exact point
                    if exact and pts[end][0] < 3:
                        la, x, y = pts[end]
                        if math.hypot(x - exact[0], y - exact[1]) > 0.0005:
                            tracks.append({"net": net, "layer": la, "a": [x, y], "b": list(exact), "w": round(2 * HALF[0], 3)})
                seg = lambda k: min(ws[k], ws[k + 1])                   # noqa: E731
                i = 0
                while i < len(pts) - 1:
                    if pts[i][0] != pts[i + 1][0]:
                        i += 1
                        continue
                    j = i + 1
                    d = (round(pts[j][1] - pts[i][1], 3), round(pts[j][2] - pts[i][2], 3))
                    while j + 1 < len(pts) and pts[j + 1][0] == pts[j][0] and seg(j) == seg(i) and \
                            (round(pts[j + 1][1] - pts[j][1], 3), round(pts[j + 1][2] - pts[j][2], 3)) == d:
                        j += 1
                    tracks.append({"net": net, "layer": pts[i][0], "a": list(pts[i][1:]), "b": list(pts[j][1:]),
                                   "w": round(2 * HALF[seg(i)], 3)})
                    i = j
        return {"tracks": tracks, "vias": vias, "left": self.left}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dir")
    ap.add_argument("--via", type=float, default=10)
    ap.add_argument("--iters", type=int, default=150)
    ap.add_argument("--seed", type=int, default=0)
    ap.add_argument("--in2", type=float, default=IN2_SIGNAL, help="cost of a signal on In2. 99 or more: never")
    ap.add_argument("--out", default="maze.json")
    a = ap.parse_args()
    d = Path(a.dir)
    r = Router(d, a.via, a.seed)
    r.in2 = a.in2
    ok = r.run(a.iters)
    if ok:
        r.straighten()
        clash = [n for n in r.routes if any(r.conflicts(n))]
        assert not clash, clash
    res = r.result()
    res["complete"], res["cells"] = ok, r.cells
    (d / a.out).write_text(json.dumps(res))
    length = sum(math.dist(t["a"], t["b"]) for t in res["tracks"])
    print(f"RESULT {'complete' if ok else 'INCOMPLETE ' + str(res['left'])}: {length:.0f} mm, {len(res['vias'])} vias")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
