"""Resistance, voltage drop and current density of the main supply paths on a routed board.

    C:\\Projects\\AI_Design\\kicad_builder\\.venv\\Scripts\\python.exe -B tools\\power_check.py <routed.kicad_pcb>

KiCad's Python turns each net's real copper (pads, tracks, vias and filled pours) into a 0.1 mm grid on each layer. The grid is then
solved as a resistor network (numpy and scipy, supplied by uv). Copper is 35 um on the outer layers and 15.2 um inside, at
25 C. Each via is a 20 um thick barrel through the board. Pads and parts have no resistance, and heating is not modelled.
The peak density leaves out cells within 0.3 mm of a path's own end pads, where the current enters.
"""
import json
import math
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
G = 0.1
# net, from (tag, pads), to (tag, pads), amps. The worst steady current each path should see (docs/rev-b.md).
PATHS = [
    ("VBAT_IN", ("J_BAT", "1"), ("F_BAT", "1"), 1.5), ("VBAT", ("F_BAT", "2"), ("U_CHG", "2 3"), 1.5),
    ("CHG_OUT", ("U_CHG", "10 11"), ("Q_PWR", "2"), 1.5), ("VSYS", ("Q_PWR", "3"), ("L_BOOST", "1"), 1.0),
    ("VSYS", ("Q_PWR", "3"), ("U_LDO", "1"), 0.5), ("VSYS", ("Q_PWR", "3"), ("U_AMP", "7 8"), 0.5),
    ("BST_SW", ("L_BOOST", "2"), ("U_BOOST", "5"), 1.0), ("VLED", ("U_BOOST", "6"), ("J_LED", "1"), 0.6),
    ("VBUS", ("J_USB", "A4 A9 B4 B9"), ("U_CHG", "13"), 0.5), ("+3V3", ("U_LDO", "5"), ("U_MCU", "2"), 0.5),
    ("SPK_P", ("U_AMP", "9"), ("J_SPK", "1"), 0.5), ("SPK_N", ("U_AMP", "10"), ("J_SPK", "2"), 0.5),
]


def extract(pcb, refs_file, out):
    """Runs under KiCad's Python."""
    import pcbnew
    MM, TO = pcbnew.FromMM, pcbnew.ToMM
    layers = [pcbnew.F_Cu, pcbnew.In1_Cu, pcbnew.In2_Cu, pcbnew.B_Cu]
    refs = json.loads(Path(refs_file).read_text())
    b = pcbnew.LoadBoard(pcb)
    bb = b.GetBoardEdgesBoundingBox()
    x0, y0 = TO(bb.GetLeft()), TO(bb.GetTop())
    nx, ny = int(TO(bb.GetWidth()) / G) + 2, int(TO(bb.GetHeight()) / G) + 2
    data = {"nx": nx, "ny": ny, "nets": {}, "pads": {}}

    def cells(shape, rect):
        for j in range(max(0, int((TO(rect.GetTop()) - y0) / G) - 1), min(ny, int((TO(rect.GetBottom()) - y0) / G) + 2)):
            for i in range(max(0, int((TO(rect.GetLeft()) - x0) / G) - 1), min(nx, int((TO(rect.GetRight()) - x0) / G) + 2)):
                if shape(pcbnew.VECTOR2I(MM(x0 + (i + 0.5) * G), MM(y0 + (j + 0.5) * G))):
                    yield j * nx + i

    for net in sorted({p[0] for p in PATHS}):
        grid, vias = [set() for _ in layers], []
        items = [p for f in b.GetFootprints() for p in f.Pads() if p.GetNetname() == net] + \
                [t for t in b.GetTracks() if t.GetNetname() == net]
        for it in items:
            for k, la in enumerate(layers):
                if it.IsOnLayer(la):
                    s = it.GetEffectiveShape(la)
                    grid[k].update(cells(lambda p, s=s: s.Collide(p, 0), it.GetBoundingBox()))
            if it.GetClass() == "PCB_VIA":
                p = it.GetPosition()
                vias.append([int((TO(p.y) - y0) / G) * nx + int((TO(p.x) - x0) / G), TO(it.GetDrill())])
        for z in b.Zones():
            if z.GetNetname() == net and not z.GetIsRuleArea():
                for k, la in enumerate(layers):
                    if z.IsOnLayer(la):
                        poly = z.GetFilledPolysList(la)
                        grid[k].update(cells(lambda p, q=poly: q.Contains(p), poly.BBox()))
        data["nets"][net] = {"grid": [sorted(g) for g in grid], "vias": vias}
    for net, a, c, _ in PATHS:
        for tag, nums in (a, c):
            got = []
            for p in b.FindFootprintByReference(refs[tag]).Pads():
                if p.GetNumber() in nums.split():
                    assert p.GetNetname() == net, (tag, p.GetNumber(), p.GetNetname())
                    k = next(k for k, la in enumerate(layers) if p.IsOnLayer(la))
                    s = p.GetEffectiveShape(layers[k])
                    got += [[k, q] for q in cells(lambda v, s=s: s.Collide(v, 0), p.GetBoundingBox())]
            assert got, (tag, nums)
            data["pads"][f"{tag}:{nums}"] = got
    Path(out).write_text(json.dumps(data))


def solve(path):
    """Runs under uv's Python."""
    import numpy as np
    from scipy.sparse import coo_matrix
    from scipy.sparse.csgraph import connected_components
    from scipy.sparse.linalg import spsolve
    d = json.loads(Path(path).read_text())
    nx, rho = d["nx"], 1.72e-5                                          # ohm mm
    thick = [0.035, 0.0152, 0.0152, 0.035]
    names = ["F.Cu", "In1", "In2", "B.Cu"]
    depth = [0.0, 0.21, 1.39, 1.6]
    rows, bad = [], 0
    for net, a, c, amps in PATHS:
        n = d["nets"][net]
        idx, nodes = {}, []
        for k, g in enumerate(n["grid"]):
            for q in g:
                idx[k, q] = len(nodes)
                nodes.append((k, q))
        I, J, C = [], [], []
        for (k, q), i in idx.items():
            for r in (q + 1, q + nx):
                j = idx.get((k, r))
                if j is not None and not (r == q + 1 and r % nx == 0):
                    I.append(i), J.append(j), C.append(thick[k] / rho)
        for q, drill in n["vias"]:
            on = [k for k in range(4) if (k, q) in idx]
            for u, v in zip(on, on[1:]):
                area = math.pi * ((drill / 2 + 0.02) ** 2 - (drill / 2) ** 2)
                I.append(idx[u, q]), J.append(idx[v, q]), C.append(area / (rho * (depth[v] - depth[u])))
        I, J, C = np.array(I), np.array(J), np.array(C)
        N = len(nodes)
        src = np.array([idx[k, q] for k, q in d["pads"][f"{a[0]}:{a[1]}"] if (k, q) in idx])
        dst = np.array([idx[k, q] for k, q in d["pads"][f"{c[0]}:{c[1]}"] if (k, q) in idx])
        _, lab = connected_components(coo_matrix((C, (I, J)), shape=(N, N)), directed=False)
        label = f"{net:<8} {a[0]} to {c[0]}"
        if not set(lab[src]) & set(lab[dst]):
            rows.append(f"{label:<32} NOT CONNECTED")
            bad += 1
            continue
        comp = (set(lab[src]) & set(lab[dst])).pop()
        V = np.full(N, np.nan)
        V[src], V[dst] = 1.0, 0.0
        free = np.array([i for i in np.flatnonzero(lab == comp) if np.isnan(V[i])])
        L = coo_matrix((np.r_[C, C, -C, -C], (np.r_[I, J, I, J], np.r_[I, J, J, I])), shape=(N, N)).tocsr()
        fixed = np.flatnonzero(~np.isnan(V) & (lab == comp))
        V[free] = spsolve(L[free][:, free].tocsc(), -(L[free][:, fixed] @ V[fixed]))
        V = np.nan_to_num(V)
        cur = C * (V[I] - V[J])
        total = abs((L @ V)[src].sum())
        cur *= amps / total
        near = {(k, q + dj * nx + di) for e in (a, c) for k, q in d["pads"][f"{e[0]}:{e[1]}"] for dj in range(-3, 4) for di in range(-3, 4)}
        peak, where = 0.0, None
        for i, j, x in zip(I, J, cur):
            ki, qi = nodes[i]
            if ki != nodes[j][0] or (ki, qi) in near or nodes[j] in near:
                continue
            dens = abs(x) / (G * thick[ki])
            if dens > peak:
                peak, where = dens, (names[ki], round((qi % nx) * G - (nx - 2) * G / 2, 1), round((d["ny"] - 2) * G / 2 - (qi // nx) * G, 1))
        vmax = max((abs(x) for i, j, x in zip(I, J, cur) if nodes[i][0] != nodes[j][0]), default=0.0)
        rows.append(f"{label:<32} {amps:.1f} A  {1000 / total:6.1f} mohm  {1000 * amps / total:6.1f} mV   peak {peak:5.0f} A/mm2 {str(where):<24} busiest via {vmax:.2f} A")
    print("\n".join(rows))
    return bad


def main():
    if sys.argv[1] == "--extract":
        return extract(*sys.argv[2:])
    if sys.argv[1] == "--solve":
        return sys.exit(solve(sys.argv[2]))
    os.environ["KICAD_BOARD"] = str(ROOT)
    sys.path.insert(0, r"C:\Projects\AI_Design\kicad_builder")
    from kicad_builder import kicad
    from kicad_builder.board import active
    pcb = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as t:
        refs, out = Path(t) / "refs.json", Path(t) / "grid.json"
        refs.write_text(json.dumps({p.tag: p.ref for p in active().design.build().parts}))
        r = subprocess.run([str(kicad.PYTHON), "-B", __file__, "--extract", str(pcb), str(refs), str(out)], env=kicad.env())
        if r.returncode or not out.exists():
            raise SystemExit("could not read the board's copper")
        return sys.exit(subprocess.call([shutil.which("uv"), "run", "--no-project", "--python", "3.12", "--with", "numpy", "--with", "scipy",
                                         "python", "-B", __file__, "--solve", str(out)], cwd=t))


if __name__ == "__main__":
    main()
