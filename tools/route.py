"""Route a copy of an unrouted board with tools/maze.py. Never changes pcb/.

    C:\\Projects\\AI_Design\\kicad_builder\\.venv\\Scripts\\python.exe tools\\route.py [--tries 24] [--iters 150] [--tag test]

Uses pcb/ as last built, the layers and planes in board.yaml `route`, and the net widths in tools/route_kicad.py. The
board must be unrouted: to route again, build a copy of the project folder and run that copy's tools/route.py (docs/floor-plan.md).
The result is build/route/<tag>/routed.kicad_pcb, checked by KiCad's DRC with the board's own rules.
"""
import argparse
import json
import math
import os
import re
import shutil
import subprocess
import sys
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ENGINE = Path(r"C:\Projects\AI_Design\kicad_builder")
os.environ["KICAD_BOARD"] = str(ROOT)
sys.path.insert(0, str(ENGINE))
from kicad_builder import kicad                     # noqa: E402
from kicad_builder.board import active              # noqa: E402
from kicad_builder.routing import trial             # noqa: E402

B = active()
SCRIPT = ROOT / "tools" / "route_kicad.py"
VIA_COSTS = (6, 10, 16, 24)


def drc(d, name):
    out = d / f"{name}_drc.json"
    out.unlink(missing_ok=True)
    shutil.copy(B.pcb_dir / f"{B.project}.kicad_dru", d / f"{name}.kicad_dru")
    shutil.copy(B.pcb_dir / f"{B.project}.kicad_pro", d / f"{name}.kicad_pro")
    kicad.cli("pcb", "drc", "--format", "json", "--severity-all", "-o", out, d / f"{name}.kicad_pcb", quiet=True)
    r = json.loads(out.read_text(encoding="utf-8"))
    # the copy has no library table beside it, so every footprint reports a library issue: not a board fault
    bad = [v for v in r["violations"] if not v["type"].startswith("lib_footprint")]
    return bad, r["unconnected_items"]


def where(item):
    ox, oy = B.outline["kicad_origin"]
    return f"{item['description'][:70]} ({item['pos']['x'] - ox:.2f}, {oy - item['pos']['y']:.2f})"


def show(title, items, limit):
    print(f"{title}: {len(items)}")
    for v in items[:limit]:
        print(f"   [{v['type']}] " + "  <->  ".join(where(i) for i in v["items"]))


def maze(d, tries, iters, first_seed, in2):
    """Several runs with different seeds and via costs. Returns them, fewest nets left first, then the least track and vias
    (a via counts as 3 mm, and signals on In2, the 3.3 V plane, count three times). uv supplies numba and numpy in its own environment, so the engine's is not changed."""
    uv = shutil.which("uv")
    if not uv:
        raise SystemExit("needs uv on the PATH (it supplies numba)")
    env = {**os.environ, "OPENBLAS_NUM_THREADS": "1", "NUMBA_NUM_THREADS": "1"}

    wide = json.loads((d / "items.json").read_text())["wide"]

    def run(k):
        r = subprocess.run([uv, "run", "--no-project", "--python", "3.12", "--with", "numba", "--with", "numpy", "python", "-B",
                            str(ROOT / "tools" / "maze.py"), str(d), "--seed", str(k), "--via", str(VIA_COSTS[k % len(VIA_COSTS)]),
                            "--iters", str(iters), "--in2", str(in2), "--out", f"maze_{k}.json"], capture_output=True, text=True, cwd=d, env=env)
        (d / f"maze_{k}.log").write_text(r.stdout + r.stderr, encoding="utf-8")
        out = d / f"maze_{k}.json"
        if not out.exists():
            return (99, 0.0, k)
        m = json.loads(out.read_text())
        on_in2 = sum(math.dist(t["a"], t["b"]) for t in m["tracks"] if t["layer"] == 2 and wide.get(t["net"]) != 2)
        return (len(m["left"]), sum(math.dist(t["a"], t["b"]) for t in m["tracks"]) + 3 * len(m["vias"]) + 2 * on_in2, k)
    res = [run(first_seed)]                         # alone, so numba compiles once
    if res[0][0] == 99:
        raise SystemExit(f"the first try failed: see {d / f'maze_{first_seed}.log'}")
    with ThreadPoolExecutor(max_workers=min(12, (os.cpu_count() or 4) // 2)) as ex:
        res = sorted([*res, *ex.map(run, range(first_seed + 1, first_seed + tries))])
    print(f"maze: {sum(r[0] == 0 for r in res)} of {tries} tries complete; nets left in each: {[r[0] for r in res]}")
    print(f"best: try {res[0][2]}, {res[0][0]} nets left, track plus vias {res[0][1]:.0f}")
    left = Counter(n for r in res if r[0] < 99 for n in json.loads((d / f"maze_{r[2]}.json").read_text())["left"])
    print("nets left most often:", left.most_common(12))
    return res


def add_copper(d):
    if kicad.python(SCRIPT, "finish", d):
        raise SystemExit("could not add the routed tracks")
    bad, opens = drc(d, "routed")
    return [v for v in bad if v["severity"] == "error"], [v for v in bad if v["severity"] == "warning"], opens


def choose(d, res):
    """The router cannot see a 3.3 V plane cut in two. So every complete try gets its pours and a DRC, best first, until
    one has no errors and nothing open. Otherwise the one with the fewest is kept."""
    best = None
    for left, _, k in res:
        if left and best:
            break
        shutil.copy(d / f"maze_{k}.json", d / "maze.json")
        errors, _, opens = add_copper(d)
        print(f"try {k}: {left} nets left, {len(errors)} DRC errors, {len(opens)} open")
        n = len(errors) + len(opens)
        if best is None or n < best[0]:
            best = (n, k)
        if not n or left:
            break
    shutil.copy(d / f"maze_{best[1]}.json", d / "maze.json")
    print("kept: try", best[1])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tries", type=int, default=24)
    ap.add_argument("--iters", type=int, default=150)
    ap.add_argument("--seed", type=int, default=0)
    ap.add_argument("--in2", type=float, default=8.0, help="cost of a signal on In2, the 3.3 V plane. 99 or more: never")
    ap.add_argument("--tag", default="test")
    ap.add_argument("--finish-only", action="store_true", help="use the maze.json already in the folder")
    a = ap.parse_args()
    if not re.fullmatch(r"[\w-]+", a.tag):
        raise SystemExit("--tag: letters, digits, - and _ only")
    d = B.build / "route" / a.tag
    if not a.finish_only:
        shutil.rmtree(d, ignore_errors=True)
        spec = trial.setup(d)
        parts = json.loads(B.report.read_text(encoding="utf-8"))["parts"]
        spec["refs"] = {p["tag"]: ref for ref, p in parts.items()}
        spec["ground"] = B.ground
        (d / "spec.json").write_text(json.dumps(spec), encoding="utf-8")
        if kicad.python(SCRIPT, "dump", d):
            raise SystemExit("could not read the board")
        choose(d, maze(d, a.tries, a.iters, a.seed, a.in2))
    errors, warnings, opens = add_copper(d)
    show("DRC errors", errors, 25)
    print("DRC warnings:", dict(Counter(v["type"] for v in warnings)))
    show("connections left open", opens, 25)
    r = subprocess.run([str(kicad.PYTHON), str(SCRIPT), "report", str(d)], env=kicad.env(), capture_output=True, text=True)
    line = next((x for x in r.stdout.splitlines() if x.startswith("REPORT ")), None)
    if not line:
        print("no report:", r.stderr[-600:])
    else:
        data = json.loads(line[7:])
        nets, planes = data["nets"], set(B.cfg["route"]["planes"].values())
        sig = {n: v for n, v in nets.items() if n not in planes}
        layers = Counter()
        for v in sig.values():
            layers.update(v["mm"])
        print("track length, not counting GND and 3V3:", {k: round(x) for k, x in layers.items()}, "| vias:",
              sum(v["vias"] for v in sig.values()), "| GND and 3V3 vias:", sum(v["vias"] for n, v in nets.items() if n not in sig))
        for n in ("VBAT_IN", "VBAT", "CHG_OUT", "VSYS", "VLED", "BST_SW", "VBUS", "SPK_P", "SPK_N", "USB_DP", "USB_DM", "ESD_DP", "ESD_DM", "MCU_DP", "MCU_DM"):
            if n in nets:
                print(f"   {n:<8} {nets[n]}")
        print("pours (pieces, mm2):", data["fills"])
        (d / "copper.json").write_text(json.dumps(data, indent=1), encoding="utf-8")
    print("routed copy:", d / "routed.kicad_pcb")


if __name__ == "__main__":
    main()
