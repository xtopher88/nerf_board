"""Extra checks on a routed copy that DRC does not make. Runs under KiCad's Python:

    & "C:\\Program Files\\KiCad\\10.0\\bin\\python.exe" -B tools\\route_audit.py build\\route\\4layer\\routed.kicad_pcb

Checks that the parts match the real board, how wide the power tracks are, B.Cu signals that cross gaps in the In2 areas,
how closely the USB pair runs together, In1, and the space around the M2 holes.
"""
import pcbnew, sys, math
sys.path.insert(0, r'C:\Projects\AI_Design\nerf_board\tools')
import route_kicad as RK
T=pcbnew.ToMM
a=pcbnew.LoadBoard(r'C:\Projects\AI_Design\nerf_board\pcb\nerf_board.kicad_pcb'); b=pcbnew.LoadBoard(sys.argv[1])
def pads(x): return sorted((f.GetReference(),p.GetNumber(),p.GetNetname(),round(p.GetPosition().x,-2),round(p.GetPosition().y,-2),f.GetFPIDAsString().split(':')[-1]) for f in x.GetFootprints() for p in f.Pads())
print('same parts, pads and nets as the real board:', pads(a)==pads(b), len(pads(b)))
P=lambda v:(round(T(v.x)-100,1),round(100-T(v.y),1))
print('power-net tracks under 0.4 mm:')
for n in ('VBAT_IN','VBAT','VSYS','VLED'):
    for t in b.GetTracks():
        if t.GetClass()=='PCB_TRACK' and t.GetNetname()==n and T(t.GetWidth())<0.4 and T(t.GetLength())>0.05: print('  ',n,t.GetLayerName(),round(T(t.GetWidth()),2),'x',round(T(t.GetLength()),1),'mm',P(t.GetStart()),P(t.GetEnd()))
print('vias per power net:',{n:sum(1 for t in b.GetTracks() if t.GetClass()=='PCB_VIA' and t.GetNetname()==n) for n in('VBAT','CHG_OUT','VSYS','VLED','VBUS')})
# B.Cu tracks that cross the edge of an In2 area
edges=[]
for n,(pts,_) in RK.AREAS.items():
    q=[(100+x,100-z) for x,z in pts]; edges+=list(zip(q,q[1:]+q[:1]))
def X(p,q,r,s):
    o=lambda a,b,c:(b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0])
    return o(p,q,r)*o(p,q,s)<0 and o(r,s,p)*o(r,s,q)<0
cr={}
for t in b.GetTracks():
    if t.GetClass()=='PCB_TRACK' and t.GetLayer()==pcbnew.B_Cu and t.GetNetname() not in('GND','+3V3','VBAT','VSYS','VLED','CHG_OUT'):
        s,e=RK.ends(t); k=sum(X(s,e,*g) for g in edges)
        if k: cr[t.GetNetname()]=cr.get(t.GetNetname(),0)+k
print('B.Cu signals crossing an In2 area edge:',dict(sorted(cr.items(),key=lambda x:-x[1])))
for n in('USB_DP','USB_DM'):
    L={}
    for t in b.GetTracks():
        if t.GetClass()=='PCB_TRACK' and t.GetNetname()==n: L[t.GetLayerName()]=L.get(t.GetLayerName(),0)+T(t.GetLength())
    print(n,{k:round(v,1) for k,v in L.items()},'vias',sum(1 for t in b.GetTracks() if t.GetClass()=='PCB_VIA' and t.GetNetname()==n))
# USB pair spacing: for points along DP on B.Cu, distance to nearest DM track on the same layer
dm=[RK.ends(t) for t in b.GetTracks() if t.GetClass()=='PCB_TRACK' and t.GetNetname()=='USB_DM' and t.GetLayer()==pcbnew.B_Cu]
d=[]
for t in b.GetTracks():
    if t.GetClass()=='PCB_TRACK' and t.GetNetname()=='USB_DP' and t.GetLayer()==pcbnew.B_Cu:
        s,e=RK.ends(t); n=max(1,int(math.dist(s,e)/0.2))
        d+=[min((RK.seg_dist(p,*g) for g in dm),default=99) for p in RK.along(s,e,n)]
if d: print('USB pair on B.Cu: DP within 0.6 mm of DM for %d %% of its length, furthest apart %.1f mm'%(100*sum(x<0.6 for x in d)/len(d),max(d)))
for nm in ('In1.Cu',):
    z=[z for z in b.Zones() if z.IsOnLayer(b.GetLayerID(nm)) and not z.GetIsRuleArea()]
    print(nm,[(q.GetNetname(),q.GetFilledPolysList(b.GetLayerID(nm)).OutlineCount()) for q in z],'tracks on In1/In2:',sum(1 for t in b.GetTracks() if t.GetClass()=='PCB_TRACK' and t.GetLayer() in(pcbnew.In1_Cu,pcbnew.In2_Cu)))
for r in('H1','H2'):
    q=b.FindFootprintByReference(r).GetPosition(); h=(T(q.x),T(q.y))
    d=min((math.dist(h,RK.xy(t))-0.3 if t.GetClass()=='PCB_VIA' else RK.seg_dist(h,*RK.ends(t))-T(t.GetWidth())/2, t.GetNetname()) for t in b.GetTracks())
    print(r,'nearest track or via edge, any net: %.2f mm (%s)'%d)
print('total tracks+vias',len(list(b.GetTracks())),'| signal tracks narrower than 0.2 mm:',round(sum(T(t.GetLength()) for t in b.GetTracks() if t.GetClass()=='PCB_TRACK' and T(t.GetWidth())<0.199),1),'mm')
