"""Draw placements from build/pack/runs.json, before any board is built. The back is drawn as seen from the back.

    uv run --no-project --with pillow python tools/pack_view.py [run number, or several] -> build/pack/view_<n>.png
"""
import json
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, str(Path(__file__).parent))
import pack_blocks as P                     # noqa: E402

OUT = Path(__file__).resolve().parents[1] / "build" / "pack"
S = 36
inp = {s: json.loads((OUT / f"input_{s}.json").read_text()) for s in "FB"}
runs = json.loads((OUT / "runs.json").read_text())
ref = {v["tag"]: r for r, v in inp["F"]["free"].items()}
x0, z0, x1, z1 = inp["F"]["edge"]
W, H = int((x1 - x0 + 2) * S), int((z1 - z0 + 8) * S)
font = ImageFont.load_default(11)
SKIP = {"GND", "+3V3", ""}
BLOCK = {r[0]: (90 + 37 * k % 120, 110 + 53 * k % 110, 130 + 71 * k % 110) for k, (n, rows) in enumerate(P.BLOCKS.items()) for r in rows}


def draw(n):
    pos = runs[n]["pos"]
    img = Image.new("RGB", (2 * W + 10, H), "white")
    d = ImageDraw.Draw(img)
    pads = {}
    for k, side in enumerate("FB"):
        def pt(x, z, k=k):
            return (k * (W + 10) + ((x - x0 + 1) if k == 0 else (x1 - x + 1)) * S, (z1 - z + 6.5) * S)

        def rect(b, **kw):
            a, c = pt(b[0], b[1]), pt(b[2], b[3])
            d.rectangle([min(a[0], c[0]), min(a[1], c[1]), max(a[0], c[0]), max(a[1], c[1])], **kw)
        rect((x0, z0, x1, z1), outline="black", width=3)
        for f in inp["F"]["fixed"].values():
            if f["side"] == side:
                rect(f["box"], outline="gray", fill=(238, 238, 238))
            for p in f["pads"]:
                if f["side"] == side or (len(p) > 6 and p[6]):
                    rect((p[2] - p[4] / 2, p[3] - p[5] / 2, p[2] + p[4] / 2, p[3] + p[5] / 2), fill=(205, 160, 60))
                if f["side"] == side:
                    pads.setdefault(p[1], []).append((p[2], p[3], k))
        for t, (s, x, z, r) in pos.items():
            g = inp[s]["free"][ref[t]]["geo"][str(r)]
            if s == side:
                b = g["box"]
                rect((b[0] + x, b[1] + z, b[2] + x, b[3] + z), outline=(60, 60, 60), fill=BLOCK.get(t, (215, 225, 215)))
            for p in g["pads"]:
                if s == side or (len(p) > 6 and p[6]):
                    rect((x + p[2] - p[4] / 2, z + p[3] - p[5] / 2, x + p[2] + p[4] / 2, z + p[3] + p[5] / 2), fill=(200, 80, 60))
                if s == side:
                    pads.setdefault(p[1], []).append((x + p[2], z + p[3], k))
    for net, q in pads.items():                                  # shortest tree over each net; only same-side parts are drawn
        if net in SKIP or net.startswith("unconnected-") or len(q) < 2:
            continue
        done, left = [q[0]], q[1:]
        while left:
            a, b = min(((a, b) for a in done for b in left), key=lambda v: abs(v[0][0] - v[1][0]) + abs(v[0][1] - v[1][1]))
            left.remove(b)
            done.append(b)
            for k in {a[2], b[2]}:
                c = (30, 90, 200) if a[2] == b[2] else (190, 60, 190)
                p = [(k * (W + 10) + ((v[0] - x0 + 1) if k == 0 else (x1 - v[0] + 1)) * S, (z1 - v[1] + 6.5) * S) for v in (a, b)]
                d.line(p, fill=c, width=1)
    for t, (s, x, z, r) in pos.items():
        k = "FB".index(s)
        p = (k * (W + 10) + ((x - x0 + 1) if k == 0 else (x1 - x + 1)) * S, (z1 - z + 6.5) * S)
        d.text(p, t.replace("R_", "r").replace("C_", "c"), fill="black", font=font, anchor="mm")
    d.text((10, 10), f"run {n}: cost {runs[n]['cost']:.0f}, overlapping {runs[n]['bad'] or 'none'}    front | back (seen from the back)",
           fill="black", font=font)
    img.save(OUT / f"view_{n}.png")


for a in sys.argv[1:] or ["0"]:
    draw(int(a))
