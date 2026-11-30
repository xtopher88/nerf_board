"""Route the layouts that tools/pack.py found, and rank them by how well they route. Never changes pcb/.

    C:\\Projects\\AI_Design\\kicad_builder\\.venv\\Scripts\\python.exe -B tools\\explore.py [--top 12] [--tries 4] [--iters 120] [--in2 6]
    ... tools\\explore.py --apply 5                write run 5's positions into board.yaml (then `build` this copy)

pcb/ must hold an unrouted build of this copy (any positions, but the same outline and parts). Each layout is made by moving that
board's parts. The result is build/explore/results.json, best first: tries that finished, then track length + 3 mm for each via.
"""
import argparse
import json
import math
import os
import re
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ENGINE = Path(r"C:\Projects\AI_Design\kicad_builder")
os.environ["KICAD_BOARD"] = str(ROOT)
sys.path[:0] = [str(ENGINE), str(Path(__file__).parent)]
import pack                                         # noqa: E402

OUT = ROOT / "build" / "explore"
VIA_COSTS = (10, 16, 24, 6)


def apply(n):
    """Run n's positions, in place of everything that pack.py wrote before and of the connectors' anchors."""
    run = json.loads((pack.OUT / "runs.json").read_text())[n]
    if run["bad"]:
        raise SystemExit(f"run {n} has overlapping parts: {run['bad']}")
    p = ROOT / "board.yaml"
    t = p.read_text(encoding="utf-8")
    a = t.index(pack.MARK)
    b = t.index("\n\n", a) + 1
    t = t[:a] + pack.anchors_text(run["pos"]) + t[b:]
    head = t[:t.index(pack.MARK)]
    cut = re.sub(r"(?m)^    (# (DF57H connectors on the back|levered out|.*shell would block that).*|(%s): .*)\n" % "|".join(pack.P.CONNECTORS),
                 "", head)
    p.write_text(cut + t[len(head):], encoding="utf-8")
    print(f"run {n} written to board.yaml")


def maze(d, k, iters, in2):
    env = {**os.environ, "OPENBLAS_NUM_THREADS": "1", "NUMBA_NUM_THREADS": "1"}
    r = subprocess.run([shutil.which("uv"), "run", "--no-project", "--python", "3.12", "--with", "numba", "--with", "numpy", "python", "-B",
                        str(ROOT / "tools" / "maze.py"), str(d), "--seed", str(k), "--via", str(VIA_COSTS[k % len(VIA_COSTS)]),
                        "--iters", str(iters), "--in2", str(in2), "--out", f"maze_{k}.json"], capture_output=True, text=True, cwd=d, env=env)
    (d / f"maze_{k}.log").write_text(r.stdout + r.stderr, encoding="utf-8")
    f = d / f"maze_{k}.json"
    if not f.exists():
        return {"left": ["FAILED"], "cells": 9999, "length": 0, "vias": 0, "in2": 0, "seed": k}
    m = json.loads(f.read_text())
    length = {la: sum(math.dist(t["a"], t["b"]) for t in m["tracks"] if t["layer"] == la and t["net"] not in ("GND", "+3V3")) for la in range(3)}
    return {"left": m["left"], "cells": m["cells"], "length": round(sum(length.values())), "in2": round(length[2]), "vias": len(m["vias"]), "seed": k}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--top", type=int, default=12)
    ap.add_argument("--only", type=int, nargs="*", help="run numbers")
    ap.add_argument("--keep", type=int, default=8, help="how many to route properly, after a short try of each")
    ap.add_argument("--quick", type=int, default=40, help="passes in the short try")
    ap.add_argument("--tries", type=int, default=4)
    ap.add_argument("--iters", type=int, default=120)
    ap.add_argument("--in2", type=float, default=6.0, help="cost of a signal on In2, the 3.3 V plane")
    ap.add_argument("--apply", type=int)
    a = ap.parse_args()
    if a.apply is not None:
        return apply(a.apply)
    from kicad_builder import kicad
    from kicad_builder.board import active
    from kicad_builder.routing import trial
    B = active()
    shutil.rmtree(OUT, ignore_errors=True)
    base = OUT / "base"
    spec = trial.setup(base)
    spec["refs"] = {p["tag"]: ref for ref, p in json.loads(B.report.read_text(encoding="utf-8"))["parts"].items()}
    spec["ground"] = B.ground
    runs = json.loads((pack.OUT / "runs.json").read_text())
    pick = a.only or [k for k, r in enumerate(runs) if not r["bad"]][:a.top]
    script = ROOT / "tools" / "route_kicad.py"
    for n in pick:
        d = OUT / f"run_{n}"
        shutil.copytree(base, d)
        (d / "spec.json").write_text(json.dumps(spec), encoding="utf-8")
        (d / "pos.json").write_text(json.dumps(runs[n]["pos"]), encoding="utf-8")
        if kicad.python(script, "place", d) or kicad.python(script, "dump", d):
            raise SystemExit(f"run {n}: could not move the parts")
    workers = max(1, (os.cpu_count() or 4) * 5 // 8)
    maze(OUT / f"run_{pick[0]}", 0, 1, a.in2)                                    # alone, so numba compiles once
    if len(pick) > a.keep:                                                       # a short try of each, to drop the hopeless ones
        with ThreadPoolExecutor(max_workers=workers) as ex:
            quick = list(ex.map(lambda n: maze(OUT / f"run_{n}", 1, a.quick, a.in2), pick))
        order = sorted(zip(quick, pick), key=lambda q: (q[0]["cells"], q[1]))
        print("conflicts after the short try:", {n: q["cells"] for q, n in order})
        pick = [n for _, n in order[:a.keep]]
    jobs = [(n, k) for k in range(a.tries) for n in pick]
    with ThreadPoolExecutor(max_workers=workers) as ex:
        got = list(ex.map(lambda j: maze(OUT / f"run_{j[0]}", j[1], a.iters, a.in2), jobs))
    res = {}
    for (n, _), r in zip(jobs, got):
        res.setdefault(n, []).append(r)
    rows = []
    for n, tries in res.items():
        tries.sort(key=lambda r: (len(r["left"]), r["length"] + 3 * r["vias"] + 3 * r["in2"]))
        rows.append({"run": n, "cost": runs[n]["cost"], "complete": sum(not r["left"] for r in tries), "tries": tries})
    rows.sort(key=lambda r: (len(r["tries"][0]["left"]), r["tries"][0]["length"] + 3 * r["tries"][0]["vias"] + 3 * r["tries"][0]["in2"]))
    (OUT / "results.json").write_text(json.dumps(rows, indent=1))
    for r in rows:
        t = r["tries"][0]
        print(f"run {r['run']:<3} cost {r['cost']:.0f}: {r['complete']} of {a.tries} complete. Best: seed {t['seed']}, {len(t['left'])} nets left "
              f"{t['left'][:4] if t['left'] else ''}, {t['length']} mm of track ({t['in2']} on In2), {t['vias']} vias")


if __name__ == "__main__":
    main()
