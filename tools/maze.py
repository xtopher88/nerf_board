"""Negotiated-congestion router for the signals (the PathFinder method). Needs numba and numpy, not KiCad.

    python maze.py <dir> [--via 12] [--iters 120] [--seed 0]

Reads <dir>/items.json (written by `route_kicad.py dump`) and writes <dir>/maze.json for `route_kicad.py finish_maze`.
Locked copper never moves. Every net is routed as if the others were not there, then rerouted again and again while shared
cells get more expensive, until no two nets are too close. All new tracks are TRACK_W wide. DRC afterwards is the real check.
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
TRACK_W, VIA_D = 0.2, 0.6
CLR = 0.16                                  # the rule is 0.15
HOLE_CLR = 0.30                             # plated and unplated pad holes to new copper
H = TRACK_W / 2
R = VIA_D / 2


@njit(cache=True)
def search(own, ownv, occ, occv, hist, histv, net, starts, goal, pres, via_cost, ny, nx):
    """Dijkstra from the start cells to any goal cell. Cell index = layer * ny * nx + y * nx + x."""
    n = 2 * ny * nx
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
    plane = ny * nx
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
        if goal[u]:
            return u, prev
        la = u // plane
        r = u - la * plane
        y = r // nx
        x = r - y * nx
        for k in range(9):
            if k < 8:
                xx, yy, ll = x + dx[k], y + dy[k], la
                if xx < 0 or yy < 0 or xx >= nx or yy >= ny:
                    continue
                o = own[ll, yy, xx]
                if o != 0 and o != net:
                    continue
                step = (10.0 if k < 4 else 14.15) * (1.0 + hist[ll, yy, xx]) * (1.0 + pres * occ[ll, yy, xx])
            else:
                xx, yy, ll = x, y, 1 - la
                o = ownv[y, x]
                if o != 0 and o != net:
                    continue
                o = own[ll, y, x]
                if o != 0 and o != net:
                    continue
                step = via_cost * 10.0 * (1.0 + histv[y, x]) * (1.0 + pres * occv[y, x])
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


def disc(r):
    k = int(r / G) + 1
    return [(j, i) for j in range(-k, k + 1) for i in range(-k, k + 1) if math.hypot(i, j) * G < r - 1e-6]


class Router:
    def __init__(self, d, via_cost, seed):
        self.it = it = json.loads((d / "items.json").read_text())
        self.via_cost, self.rnd = via_cost, random.Random(seed)
        self.x0, self.y0 = it["edge"][0], it["edge"][1]
        self.nx = int(round((it["edge"][2] - self.x0) / G)) + 1
        self.ny = int(round((it["edge"][3] - self.y0) / G)) + 1
        self.X = self.x0 + np.arange(self.nx) * G
        self.Y = self.y0 + np.arange(self.ny) * G
        self.ids = {n: i + 1 for i, n in enumerate(sorted({p["net"] for p in it["pads"] + it["tracks"] + it["vias"] if p["net"]}))}
        self.names = {i: n for n, i in self.ids.items()}
        self.own = np.zeros((2, self.ny, self.nx), np.int32)
        self.ownv = np.zeros((self.ny, self.nx), np.int32)
        self.static()
        self.occ = np.zeros((2, self.ny, self.nx), np.int32)
        self.occv = np.zeros((self.ny, self.nx), np.int32)
        self.hist = np.zeros((2, self.ny, self.nx))
        self.histv = np.zeros((self.ny, self.nx))
        self.TT, self.TV, self.VV = disc(TRACK_W + CLR), disc(H + R + CLR), disc(2 * R + CLR)
        self.routes = {}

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

    def seg(self, arr, a, b, m, net):
        w = self.window(min(a[0], b[0]), min(a[1], b[1]), max(a[0], b[0]), max(a[1], b[1]), m)
        xs, ys = self.X[w[1]][None, :], self.Y[w[0]][:, None]
        vx, vy = b[0] - a[0], b[1] - a[1]
        n = vx * vx + vy * vy
        t = np.clip(((xs - a[0]) * vx + (ys - a[1]) * vy) / n, 0, 1) if n > 0 else 0 * xs * ys
        self.claim(arr[w], np.hypot(xs - a[0] - t * vx, ys - a[1] - t * vy) < m - 1e-6, net)

    def poly(self, arr, pts, m):
        """Closed area: inside the outline, or nearer than m to it."""
        xs, ys = np.meshgrid(self.X, self.Y)
        hit = np.zeros(xs.shape, bool)
        for (ax, ay), (bx, by) in zip(pts, pts[1:] + pts[:1]):
            if ay != by:
                hit ^= ((ay > ys) != (by > ys)) & (xs < ax + (ys - ay) * (bx - ax) / (by - ay))
        self.claim(arr, hit, -1)
        for a, b in zip(pts, pts[1:] + pts[:1]):
            self.seg(arr, a, b, m, -1)

    def static(self):
        it = self.it
        x0, y0, x1, y1 = it["edge"]
        xs, ys = np.meshgrid(self.X, self.Y)
        inner = np.minimum(np.minimum(xs - x0, x1 - xs), np.minimum(ys - y0, y1 - ys))
        rad = it["corner"]
        cx, cy = np.clip(xs, x0 + rad, x1 - rad), np.clip(ys, y0 + rad, y1 - rad)
        corner = (xs != cx) & (ys != cy)
        inner = np.where(corner, np.minimum(inner, rad - np.hypot(xs - cx, ys - cy)), inner)
        for la in (0, 1):
            self.claim(self.own[la], inner < 0.31 + H, -1)
        self.claim(self.ownv, inner < 0.31 + R, -1)
        for p in it["pads"]:
            net = self.ids.get(p["net"], -1)
            for la in p["layers"]:
                self.rect(self.own[la], p["rect"], H + CLR, net)
                self.rect(self.ownv, p["rect"], R + CLR, -1)          # no via in or against a pad, even of its own net
            if p["hole"]:
                for la in (0, 1):
                    self.rect(self.own[la], p["rect"], H + HOLE_CLR, net if p["layers"] else -1)
                self.rect(self.ownv, p["rect"], R + HOLE_CLR, -1)
        for t in it["tracks"]:
            net = self.ids[t["net"]]
            self.seg(self.own[t["layer"]], t["a"], t["b"], H + t["w"] / 2 + CLR, net)
            self.seg(self.ownv, t["a"], t["b"], R + t["w"] / 2 + CLR, net)
        for v in it["vias"]:
            for la in (0, 1):
                self.seg(self.own[la], v["at"], v["at"], H + R + CLR, self.ids[v["net"]])
            self.seg(self.ownv, v["at"], v["at"], 2 * R + CLR, -1)
        for a in it["areas"]:
            for la in a["layers"]:
                if a["tracks"]:
                    self.poly(self.own[la], a["pts"], H + 0.02)
            if a["vias"]:
                self.poly(self.ownv, a["pts"], R + 0.02)

    # ---- nets --------------------------------------------------------------------------------------------------------
    def cell(self, la, x, y):
        i, j = int(round((x - self.x0) / G)), int(round((y - self.y0) / G))
        return la * self.ny * self.nx + min(max(j, 0), self.ny - 1) * self.nx + min(max(i, 0), self.nx - 1)

    def xy(self, c):
        la, r = divmod(int(c), self.ny * self.nx)
        j, i = divmod(r, self.nx)
        return la, self.x0 + i * G, self.y0 + j * G

    def components(self):
        """net -> list of parts already joined, each a dict of cell -> exact point to join (None: inside a pad)."""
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
                for la, x, y in g["points"]:
                    cells[self.cell(la, x, y)] = (x, y)
                parts.append({c: p for c, p in cells.items() if self.own_at(c) in (0, self.ids[net])})
            if len(parts) > 1:
                assert all(parts), (net, "a pad has no open grid cell")
                out[net] = parts
        return out

    def own_at(self, c):
        la, r = divmod(c, self.ny * self.nx)
        return self.own[la, r // self.nx, r % self.nx]

    def stamp(self, net, d):
        for arr, cells in zip((self.occ, self.occv), self.routes[net]["stamp"]):
            arr[cells] += d

    def route(self, net, pres):
        if net in self.routes:
            self.stamp(net, -1)
            del self.routes[net]
        parts = [dict(p) for p in self.parts[net]]
        self.rnd.shuffle(parts)
        tree, todo, paths = dict(parts[0]), parts[1:], []
        while todo:
            goal = np.zeros(2 * self.ny * self.nx, np.uint8)
            for p in todo:
                goal[list(p)] = 1
            end, prev = search(self.own, self.ownv, self.occ, self.occv, self.hist, self.histv, self.ids[net],
                               np.array(sorted(tree), np.int64), goal, pres, self.via_cost, self.ny, self.nx)
            if end < 0:
                return False
            path = [int(end)]
            while prev[path[-1]] >= 0:
                path.append(int(prev[path[-1]]))
            hit = next(p for p in todo if int(end) in p)
            paths.append((path, hit[int(end)], tree.get(path[-1])))
            todo.remove(hit)
            tree.update({c: None for c in path if c not in tree})
            tree.update(hit)
        t, v = [set(), set()], set()
        for path, _, _ in paths:
            for c in path:
                la, r = divmod(c, self.ny * self.nx)
                t[la].add(divmod(r, self.nx))
            for a, b in zip(path, path[1:]):
                if a // (self.ny * self.nx) != b // (self.ny * self.nx):
                    v.add(divmod(a % (self.ny * self.nx), self.nx))
        near = [self.grow(t[la], self.TT) | self.grow(v, self.TV) for la in (0, 1)]
        nearv = self.grow(t[0] | t[1], self.TV) | self.grow(v, self.VV)
        idx = [(la, j, i) for la in (0, 1) for j, i in near[la]]
        self.routes[net] = {"paths": paths, "t": t, "v": v, "stamp": (
            tuple(np.array(a) for a in zip(*idx)), tuple(np.array(a) for a in zip(*nearv)))}
        self.stamp(net, 1)
        return True

    def grow(self, cells, d):
        return {(j + a, i + b) for j, i in cells for a, b in d if 0 <= j + a < self.ny and 0 <= i + b < self.nx}

    def conflicts(self, net):
        """Cells of this net's tracks and vias that are too close to another net's. Its own stamp counts once."""
        r = self.routes[net]
        bad = [(la, j, i) for la in (0, 1) for j, i in r["t"][la] if self.occ[la, j, i] > 1]
        badv = [(j, i) for j, i in r["v"] if self.occv[j, i] > 1]
        return bad, badv

    def run(self, iters):
        self.parts = self.components()
        nets = sorted(self.parts)
        print(f"grid {self.nx} x {self.ny}, {len(nets)} nets to route, {sum(len(p) - 1 for p in self.parts.values())} connections")
        blocked, pres, t0, best = set(), 0.3, time.time(), None
        todo = list(nets)
        for k in range(iters):
            self.rnd.shuffle(todo)
            for net in todo:
                if not self.route(net, pres):
                    blocked.add(net)
            if k == 0 and blocked:
                print("NO PATH even without the other signals:", sorted(blocked))
                nets = [n for n in nets if n not in blocked]
            bad = {}
            for net in nets:
                if net not in self.routes:
                    continue
                b, bv = self.conflicts(net)
                if b or bv:
                    bad[net] = len(b) + len(bv)
                    for c in b:
                        self.hist[c] += 0.4
                    for c in bv:
                        self.histv[c] += 0.4
            if k % 5 == 0 or not bad:
                print(f"pass {k}: {len(bad)} nets in conflict, {sum(bad.values())} cells, {time.time() - t0:.0f} s", flush=True)
            if best is None or len(bad) < best:
                best = len(bad)
            if not bad:
                break
            todo = sorted(bad) if k % 8 else list(nets)               # now and then move everything
            pres = min(pres * 1.25, 60.0)
        self.left = sorted(bad) + sorted(blocked)
        print("still in conflict:", {n: bad[n] for n in bad} or "none", "| no path:", sorted(blocked) or "none")
        return not self.left

    def straighten(self):
        """Replace stepped runs by one or two straight pieces where nothing else is in the way."""
        plane = self.ny * self.nx

        def free(net, la, j, i):
            return self.own[la, j, i] in (0, net) and self.occ[la, j, i] == 0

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
            k, r = self.ids[net], self.routes[net]
            joints = {c for path, _, _ in r["paths"] for c in (path[0], path[-1])}      # where another branch joins
            new = []
            for path, e0, e1 in r["paths"]:
                out, i = [path[0]], 0
                while i < len(path) - 1:
                    la = path[i] // plane
                    best = None
                    j = i + 1
                    while j < len(path) and path[j] // plane == la:
                        if j > i + 2:
                            for cells in pieces(divmod(path[i] % plane, self.nx), divmod(path[j] % plane, self.nx)):
                                if len(cells) <= j - i + 1 and all(free(k, la, y, x) for y, x in cells):
                                    best = (j, cells)
                                    break
                        if path[j] in joints:
                            break
                        j += 1
                    if best:
                        out += [la * plane + y * self.nx + x for y, x in best[1][1:]]
                        i = best[0]
                    else:
                        i += 1
                        out.append(path[i])
                new.append((out, e0, e1))
            t = [set(), set()]
            for path, _, _ in new:
                for c in path:
                    t[c // plane].add(divmod(c % plane, self.nx))
            r["paths"], r["t"] = new, t
            near = [self.grow(t[la], self.TT) | self.grow(r["v"], self.TV) for la in (0, 1)]
            idx = [(la, j, i) for la in (0, 1) for j, i in near[la]]
            nearv = self.grow(t[0] | t[1], self.TV) | self.grow(r["v"], self.VV)
            r["stamp"] = (tuple(np.array(x) for x in zip(*idx)), tuple(np.array(x) for x in zip(*nearv)))
            self.stamp(net, 1)

    def result(self):
        """Tracks and vias, with straight runs merged. Nets still in conflict are left out."""
        tracks, vias = [], []
        for net, r in self.routes.items():
            if net in self.left:
                continue
            vias += [{"net": net, "at": [self.x0 + i * G, self.y0 + j * G]} for j, i in r["v"]]
            for path, e0, e1 in r["paths"]:
                pts = [self.xy(c) for c in path]
                for end, exact in ((0, e0), (-1, e1)):                # a short piece from the grid to the exact point
                    if exact:
                        la, x, y = pts[end]
                        if math.hypot(x - exact[0], y - exact[1]) > 0.0005:
                            tracks.append({"net": net, "layer": la, "a": [x, y], "b": list(exact)})
                i = 0
                while i < len(pts) - 1:
                    if pts[i][0] != pts[i + 1][0]:
                        i += 1
                        continue
                    j = i + 1
                    d = (round(pts[j][1] - pts[i][1], 3), round(pts[j][2] - pts[i][2], 3))
                    while j + 1 < len(pts) and pts[j + 1][0] == pts[j][0] and \
                            (round(pts[j + 1][1] - pts[j][1], 3), round(pts[j + 1][2] - pts[j][2], 3)) == d:
                        j += 1
                    tracks.append({"net": net, "layer": pts[i][0], "a": list(pts[i][1:]), "b": list(pts[j][1:])})
                    i = j
        return {"tracks": tracks, "vias": vias, "w": TRACK_W, "left": self.left}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dir")
    ap.add_argument("--via", type=float, default=12)
    ap.add_argument("--iters", type=int, default=120)
    ap.add_argument("--seed", type=int, default=0)
    ap.add_argument("--out", default="maze.json")
    a = ap.parse_args()
    d = Path(a.dir)
    r = Router(d, a.via, a.seed)
    ok = r.run(a.iters)
    if ok:
        r.straighten()
        clash = [n for n in r.routes if any(r.conflicts(n))]
        assert not clash, clash
    res = r.result()
    (d / a.out).write_text(json.dumps(res))
    length = sum(math.dist(t["a"], t["b"]) for t in res["tracks"])
    print(f"RESULT {'complete' if ok else 'INCOMPLETE ' + str(res['left'])}: {length:.0f} mm, {len(res['vias'])} vias")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
