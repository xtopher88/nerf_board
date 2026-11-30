"""Place every part that is not a product anchor, by simulated annealing of whole circuit blocks.

    C:\\Projects\\AI_Design\\kicad_builder\\.venv\\Scripts\\python.exe -B tools\\pack.py [--runs 20] [--steps 60]

kicad_builder's own placer cannot fill a board this tightly. This one reads the fixed anchors from board.yaml and asks the engine
for every other part's real courtyard and pads on both sides (by probing two scratch copies, so pcb/ is never touched).
What it places and how it judges the result is in pack_blocks.py. The search is in pack_anneal.py.

Three things keep the result tidy:
  - the support parts round each IC are drawn once, by relation to its pads, and move as one block
  - the connectors slide along the left and right edges. Tall parts stay away from where a plug is levered out
  - neighbours are rewarded for lining up, and charged for being close together

It writes every run to build/pack/runs.json, and the best to build/pack/anchors.yaml, to paste into board.yaml after
"# From here on". Nothing is applied by itself. tools/explore.py routes the runs, which is the only fair comparison.

numba and numpy come from uv, so kicad_builder's environment is not changed.
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ENGINE = Path(r"C:\Projects\AI_Design\kicad_builder")
OUT = ROOT / "build" / "pack"
MARK = "    # From here on"                   # everything in `anchors:` after this line was written by this script

sys.path.insert(0, str(Path(__file__).parent))
import pack_blocks as P                     # noqa: E402


def probe(side):
    """place_input.json from a scratch copy of the project in which every region is on this side."""
    d = OUT / f"probe_{side}"
    shutil.rmtree(d, ignore_errors=True)
    (d / "pcb").mkdir(parents=True)
    for f in ("design.py", "mcu.py", "sch_layout.py"):
        shutil.copy(ROOT / f, d)
    t = (ROOT / "board.yaml").read_text(encoding="utf-8")
    if MARK in t:
        a = t.index(MARK)
        t = t[:a] + t[t.index("\n  #", a + 5) + 1 if "\n  # " in t[a + 5:] else len(t):]
    t = re.sub(r"(?m)^    (%s): .*\n" % "|".join(P.CONNECTORS), "", t)          # the connectors are placed here too
    t = re.sub(r"(?ms)^  texts:\n.*?(?=^  \w)", "", t)                           # printed text may be tied to them
    t = re.sub(r"(?m)^(    [a-z_]+: +\[)[FB],", rf"\g<1>{side},", t)
    (d / "board.yaml").write_text(t, encoding="utf-8")
    r = subprocess.run([sys.executable, "-B", "-m", "kicad_builder", str(d), "build"], cwd=ENGINE, capture_output=True, text=True,
                       env={**os.environ, "PYTHONIOENCODING": "utf-8"}, encoding="utf-8")
    f = d / "build" / "place_input.json"
    if not f.exists():
        raise SystemExit(r.stdout[-2000:] + r.stderr[-2000:])
    return json.loads(f.read_text())


def anchors_text(out):
    lines = [MARK + ": written by tools/pack.py. Change what it is told (tools/pack_blocks.py), not these numbers.\n"]
    for t, (s, x, z, r) in out.items():
        lines.append(f"    {t + ':':<13} {{side: {s}, x: {x:.2f}, z: {z:.2f}, rot: {r}, mode: origin}}\n")
    return "".join(lines)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--runs", type=int, default=20)
    ap.add_argument("--steps", type=int, default=60, help="millions of moves in each run")
    ap.add_argument("--seed", type=int, default=0)
    ap.add_argument("--polish", metavar="RUN", help="improve this run from runs.json with small moves, instead of searching")
    ap.add_argument("--loose", action="store_true", help="with --polish: bigger moves, after a rule has changed")
    ap.add_argument("--add", action="store_true", help="add the new runs to runs.json instead of replacing it")
    ap.add_argument("--reuse", action="store_true", help="use the footprint data from the last run")
    ap.add_argument("--inputs", nargs=2, help="(used by this script itself)")
    a = ap.parse_args()
    if not a.inputs:
        OUT.mkdir(parents=True, exist_ok=True)
        if not a.reuse:
            for s in "FB":
                (OUT / f"input_{s}.json").write_text(json.dumps(probe(s)))
        uv = shutil.which("uv")
        if not uv:
            raise SystemExit("needs uv on the PATH (it supplies numba)")
        raise SystemExit(subprocess.call([uv, "run", "--no-project", "--python", "3.12", "--with", "numba", "--with", "numpy", "python",
                                          __file__, "--runs", str(a.runs), "--steps", str(a.steps), "--seed", str(a.seed),
                                          *(["--polish", a.polish] if a.polish else []),
                                          *(["--loose"] if a.loose else []), *(["--add"] if a.add else []),
                                          "--inputs", str(OUT / "input_F.json"), str(OUT / "input_B.json")], cwd=OUT,
                                         env={**os.environ, "OPENBLAS_NUM_THREADS": "1", "NUMBA_NUM_THREADS": "1",
                                              "NUMBA_CACHE_DIR": str(OUT / "numba")}))
    from pack_anneal import anneal
    f, b = (json.loads(Path(p).read_text()) for p in a.inputs)
    first = None
    if a.polish:
        shutil.copy(OUT / "runs.json", OUT / f"runs_before_polish_{a.polish}.json")
        first = json.loads((OUT / "runs.json").read_text())[int(a.polish)]["pos"]
    anneal((f, b, 0, 0, None, False))                    # compiles once. The other processes load the result
    with ProcessPoolExecutor(max_workers=min(a.runs, max(1, (os.cpu_count() or 4) * 3 // 4))) as ex:
        res = list(ex.map(anneal, [(f, b, a.seed + k, a.steps, first, a.loose) for k in range(a.runs)]))
    res.sort(key=lambda r: (len(r[2]), r[0]))
    links = res[0][4]
    for k, (w, o, bad, _, _) in enumerate(res):
        print(f"run {k}: cost {w:.0f}, overlap {o:.3f}, parts overlapping: {bad or 'none'}")
    rows = [{"cost": w, "overlap": o, "bad": bad, "pos": p} for w, o, bad, p, _ in res]
    if a.add:
        rows += [r for r in json.loads((OUT / "runs.json").read_text()) if not r["bad"]]
        rows.sort(key=lambda r: (len(r["bad"]), r["cost"]))
    (OUT / "runs.json").write_text(json.dumps(rows))
    out = rows[0]["pos"]
    (OUT / "anchors.yaml").write_text(anchors_text(out), encoding="utf-8")
    print("longest links:")
    for d, s, p, q in sorted(links, reverse=True, key=lambda v: v[0])[:14]:
        print(f"   {d:5.2f} mm  {s:<9} {p} - {q}")
    print("links that change side:", [f"{p[0]}-{q[0]}" for d, s, p, q in links if s == "FLIPPED"])
    print("->", OUT / "anchors.yaml")


if __name__ == "__main__":
    main()
