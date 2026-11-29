"""Worst-case turn-on inrush for pairs of R15 and C5 values, over the 36 combinations in power_on.corners().

From nerf_board:  C:\\Projects\\AI_Design\\kicad_builder\\.venv\\Scripts\\python.exe -B -m tools.sim.sweep 10k/22nF 100k/100nF

Each worst figure may come from a different combination. Simulations that fail are counted and shown, never left out.
"""
import sys
import time

from tools.sim import power_on as P

def worst(parts,label):
    t0=time.time(); ms=[]; fail=[]
    for c in P.corners(parts):
        try: ms.append((P.inrush(c)[1],c))
        except P.SimError as e: fail.append((c,str(e)[:120]))
    for c,e in fail[:2]: print('     FAILED',c,e)
    if not ms: print(f"{label}: every run failed"); return
    pk=max(ms,key=lambda x:x[0]['q1_peak_a']); dr=max(ms,key=lambda x:x[0]['drop_peak_mv']-x[0]['limit_mv']); ov=max(ms,key=lambda x:x[0]['over_us'])
    print(f"{label:24} runs {len(ms)} fail {len(fail)} | Q1 peak {min(m['q1_peak_a'] for m,_ in ms):5.2f}..{pk[0]['q1_peak_a']:5.2f} A | worst drop {dr[0]['drop_peak_mv']:4.0f} mV of {dr[0]['limit_mv']:.0f} | over limit {ov[0]['over_us']:4.0f} us | VBAT min {min(m['vbat_min'] for m,_ in ms):.2f} V | up in {min(m['up_ms'] for m,_ in ms):.1f}..{max(m['up_ms'] for m,_ in ms):.1f} ms | Q1 heats {max(m['q1_rise_c'] for m,_ in ms):.0f} C | {time.time()-t0:.0f}s")
P.selftest()
for a in sys.argv[1:]:
    r,c=a.split('/')
    worst((("R_SOFT",r),("C_SOFT",c)),f"R15 {r}, C5 {c}")
