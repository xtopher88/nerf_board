"""Compare KiCad's exported netlist with design.py, pin by pin. Run the engine's `export netlist` first.

From nerf_board:  C:\\Projects\\AI_Design\\kicad_builder\\.venv\\Scripts\\python.exe tools\\netcheck.py
"""
import os, sys, xml.etree.ElementTree as ET
from pathlib import Path
os.environ["KICAD_BOARD"] = str(Path(__file__).resolve().parents[1])
sys.path.insert(0, r"C:\Projects\AI_Design\kicad_builder")
sys.stdout.reconfigure(encoding="utf-8")
from kicad_builder.board import active
B = active(); d = B.design.build()
t = ET.parse(B.netlist).getroot()
kicad = {}
for net in t.iter("net"):
    for n in net.iter("node"):
        kicad[(n.get("ref"), n.get("pin"))] = net.get("name").lstrip("/")
bad = 0; checked = 0
for p in d.parts:
    for pin, net in p.pins.items():
        got = kicad.pop((p.ref, pin), None)
        checked += 1
        if net == "NC":
            ok = got is None or got.startswith("unconnected")
        else:
            ok = got == net
        if not ok: bad += 1; print("MISMATCH", p.ref, pin, "design", net, "KiCad", got)
extra = {k: v for k, v in kicad.items() if not v.startswith("unconnected")}
print(f"{checked} design pins compared, {bad} mismatches; pins KiCad connects that the design does not list: {extra or 'none'}")
comps = {c.get("ref"): c for c in t.iter("comp")}
print(len(comps), "components in the netlist;", len(d.parts), "in the design")
print("no footprint:", [f"{p.ref} {p.tag}" for p in d.parts if not p.fp])
print("no LCSC:", [f"{p.ref} {p.tag}" for p in d.parts if p.in_bom and not p.lcsc])
print("DNP:", [f"{p.ref} {p.tag}" for p in d.parts if p.dnp])
single = [n for n, c in __import__("collections").Counter(x for p in d.parts for x in p.pins.values() if x != "NC").items() if c == 1]
print("nets with one pin:", single or "none")
