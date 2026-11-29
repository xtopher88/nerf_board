"""Test-route a copy of the board. Never changes pcb/.

    C:\\Projects\\AI_Design\\kicad_builder\\.venv\\Scripts\\python.exe tools\\route.py [--minutes 8] [--passes 60] [--via 50] [--tag test]
    ... --maze 24        route with tools/maze.py instead of Freerouting: 24 tries, keeps the best complete one
    ... --prep-only      stop after the locked copper and run DRC on that copy

Uses pcb/ as last built, the layers and planes in board.yaml `route`, and the links in tools/route_kicad.py. The result is
build/route/<tag>/routed.kicad_pcb, checked by KiCad's DRC with the board's own rules. It is a test of the placement, not a
finished layout.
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


def drc(d, name):
    out = d / f"{name}_drc.json"
    out.unlink(missing_ok=True)
    shutil.copy(B.pcb_dir / f"{B.project}.kicad_dru", d / f"{name}.kicad_dru")
    if name != "board":
        shutil.copy(d / "board.kicad_pro", d / f"{name}.kicad_pro")
    kicad.cli("pcb", "drc", "--format", "json", "--severity-all", "-o", out, d / f"{name}.kicad_pcb", quiet=True)
    r = json.loads(out.read_text(encoding="utf-8"))
    # the copy has no library table beside it, so every footprint reports a library issue: not a board fault
    bad = [v for v in r["violations"] if not v["type"].startswith("lib_footprint")]
    return bad, r["unconnected_items"]


def where(item):
    ox, oy = B.outline["kicad_origin"]
    return f"{item['description'][:70]} ({item['pos']['x'] - ox:.1f}, {oy - item['pos']['y']:.1f})"


def show(title, items, limit):
    print(f"{title}: {len(items)}")
    for v in items[:limit]:
        print(f"   [{v['type']}] " + "  <->  ".join(where(i) for i in v["items"]))


def maze(d, tries):
    """Several runs of tools/maze.py with different seeds and via costs. Keeps the complete one with the least track and
    vias (a via counts as 3 mm). uv supplies numba and numpy in its own environment, so the engine's is not changed."""
    if kicad.python(SCRIPT, "dump", d):
        raise SystemExit("could not read the prepared board")
    uv = shutil.which("uv")
    if not uv:
        raise SystemExit("--maze needs uv on the PATH (it supplies numba)")

    def run(k):
        r = subprocess.run([uv, "run", "--no-project", "--python", "3.12", "--with", "numba", "--with", "numpy", "python", "-B",
                            str(ROOT / "tools" / "maze.py"), str(d), "--seed", str(k), "--via", str((8, 12, 20, 30)[k % 4]),
                            "--out", f"maze_{k}.json"], capture_output=True, text=True, cwd=d)
        (d / f"maze_{k}.log").write_text(r.stdout + r.stderr, encoding="utf-8")
        out = d / f"maze_{k}.json"
        if not out.exists():
            return (99, 0.0, k)
        m = json.loads(out.read_text())
        size = sum(math.dist(t["a"], t["b"]) for t in m["tracks"]) + 3 * len(m["vias"])
        return (len(m["left"]), size, k)
    first = run(0)                                  # alone, so numba compiles once
    with ThreadPoolExecutor(max_workers=8) as ex:
        res = sorted([first, *ex.map(run, range(1, tries))])
    print(f"maze: {sum(r[0] == 0 for r in res)} of {tries} tries complete; best: try {res[0][2]}, {res[0][0]} nets left, "
          f"track plus vias {res[0][1]:.0f}")
    if res[0][0] == 99:
        raise SystemExit(f"every try failed: see {d / 'maze_0.log'}")
    shutil.copy(d / f"maze_{res[0][2]}.json", d / "maze.json")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--minutes", type=float, default=8)
    ap.add_argument("--passes", type=int, default=60)
    ap.add_argument("--via", type=int, default=50)
    ap.add_argument("--neck-um", type=int, default=500,
                    help="narrowest track Freerouting may retry with, even with its neck-down off (the log says "
                         "'Necked retry'). 500 keeps the power nets at their 0.5 mm, or leaves them open")
    ap.add_argument("--tag", default="test")
    ap.add_argument("--maze", type=int, default=0, metavar="TRIES")
    ap.add_argument("--prep-only", action="store_true")
    a = ap.parse_args()
    a.no_fanout = False                             # as the engine's trial
    if not re.fullmatch(r"[\w-]+", a.tag):
        raise SystemExit("--tag: letters, digits, - and _ only")
    d = B.build / "route" / a.tag
    shutil.rmtree(d, ignore_errors=True)
    spec = trial.setup(d)
    parts = json.loads(B.report.read_text(encoding="utf-8"))["parts"]
    spec["refs"] = {p["tag"]: ref for ref, p in parts.items()}
    spec["ground"] = B.ground
    spec["engine_routing"] = str(ENGINE / "kicad_builder" / "routing")
    (d / "spec.json").write_text(json.dumps(spec), encoding="utf-8")
    if kicad.python(SCRIPT, "prep", d):
        raise SystemExit("prep failed")
    bad, _ = drc(d, "board")
    show("DRC before routing, errors", [v for v in bad if v["severity"] == "error"], 12)
    if a.prep_only:
        return
    if a.maze:
        maze(d, a.maze)
        if kicad.python(SCRIPT, "finish_maze", d):
            raise SystemExit("could not add the routed tracks")
    else:
        minutes = trial.freeroute(d, a)
        if not (d / "board.ses").exists():
            raise SystemExit(f"Freerouting produced no session file after {minutes:.1f} min: see {d / 'stderr.log'}")
        if kicad.python(SCRIPT, "finish", d):
            raise SystemExit("session import failed")
        print(f"Freerouting: {minutes:.1f} min")
    bad, opens = drc(d, "routed")
    show("DRC errors", [v for v in bad if v["severity"] == "error"], 15)
    print("DRC warnings:", dict(Counter(v["type"] for v in bad if v["severity"] == "warning")))
    show("connections left open", opens, 15)
    r = subprocess.run([str(kicad.PYTHON), str(SCRIPT), "report", str(d)], env=kicad.env(), capture_output=True, text=True)
    line = next((x for x in r.stdout.splitlines() if x.startswith("REPORT ")), None)
    if not line:
        print("no report:", r.stderr[-600:])
    else:
        data = json.loads(line[7:])
        nets = data["nets"]
        print("In2 power copper, narrowest point between two parts (mm):")
        for n, path, w in data["necks"]:
            print(f"   {n:<5} {path:<28} {w}")
        (d / "copper.json").write_text(json.dumps(data, indent=1), encoding="utf-8")
        sig = {n: v for n, v in nets.items() if n not in spec["planes"].values()}
        layers = Counter()
        for v in sig.values():
            layers.update(v["mm"])
        print("track length, not counting plane nets:", {k: round(x) for k, x in layers.items()},
              "| vias:", sum(v["vias"] for v in sig.values()), "| plane-net vias:", sum(v["vias"] for n, v in nets.items() if n not in sig))
        for n in ("VBAT_IN", "VBAT", "CHG_OUT", "VSYS", "VLED", "VBUS", "SPK_P", "SPK_N", "USB_DP", "USB_DM"):
            if n in nets:
                print(f"   {n:<8} {nets[n]}")
    print("routed copy:", d / "routed.kicad_pcb")


if __name__ == "__main__":
    main()
