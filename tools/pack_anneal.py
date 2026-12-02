"""The search behind tools/pack.py: simulated annealing of blocks, single parts and edge connectors. Needs numba and numpy."""
import numpy as np
from numba import njit

import pack_blocks as P


def make_block(name, rows, geo):
    """{tag: (x, z, rot)} as seen from the part's own side, with the host at 0, 0. geo[tag][rot]: (box, pads)."""
    def snap(v):
        return round(v / P.GRID) * P.GRID
    at = {rows[0][0]: (0.0, 0.0, rows[0][1])}
    for tag, rot, num, by, bnum, side, shift in rows[1:]:
        box, pads = geo[tag][rot]
        px, pz = (0.0, 0.0) if num is None else next((p[2], p[3]) for p in pads if p[0] == str(num))
        bx, bz, br = at[by]
        bb, bpads = geo[by][br]
        dx, dz = (0.0, 0.0) if bnum is None else next((p[2], p[3]) for p in bpads if p[0] == str(bnum))
        if side in "LR":
            z = snap(bz + dz - pz + shift)
            x = snap(bx + bb[2] + P.BLOCK_GAP - box[0] if side == "R" else bx + bb[0] - P.BLOCK_GAP - box[2])
        else:
            x = snap(bx + dx - px + shift)
            z = snap(bz + bb[3] + P.BLOCK_GAP - box[1] if side == "U" else bz + bb[1] - P.BLOCK_GAP - box[3])
        at[tag] = (x, z, rot)
    tags = list(at)
    for i, a in enumerate(tags):
        for b in tags[i + 1:]:
            p, q = [[v + at[t][k % 2] for k, v in enumerate(geo[t][at[t][2]][0])] for t in (a, b)]
            if min(p[2], q[2]) - max(p[0], q[0]) > 0.005 and min(p[3], q[3]) - max(p[1], q[1]) > 0.005:
                raise SystemExit(f"block {name}: {a} {[round(v, 2) for v in p]} and {b} {[round(v, 2) for v in q]} overlap")
    return at


@njit(cache=True)
def put(q, bpos, brot, bside, mem, rel, prot, pos, rot, side):
    for m in range(mem.shape[1]):
        i = mem[q, m]
        if i < 0:
            break
        s, k = bside[q], brot[q]
        pos[i, 0] = bpos[q, 0] + rel[i, s, k, 0]
        pos[i, 1] = bpos[q, 1] + rel[i, s, k, 1]
        rot[i] = prot[i, k]
        side[i] = s


@njit(cache=True)
def ov(a0, a1, a2, a3, b0, b1, b2, b3, gap):
    dx = min(a2, b2) - max(a0, b0) + gap
    dz = min(a3, b3) - max(a1, b1) + gap
    if dx <= 1e-9 or dz <= 1e-9:
        return 0.0
    return dx * dz + 0.6 * min(dx, dz)


@njit(cache=True)
def lever(i, j, pos, box, rot, side, access):
    """Tall part j in front of connector i, where its plug is taken out."""
    b = box[i, side[i], rot[i]]
    if pos[i, 0] < 0:
        x0, x1 = pos[i, 0] + b[2], pos[i, 0] + b[2] + access
    else:
        x0, x1 = pos[i, 0] + b[0] - access, pos[i, 0] + b[0]
    bj = box[j, side[j], rot[j]]
    dx = min(x1, pos[j, 0] + bj[2]) - max(x0, pos[j, 0] + bj[0])
    dz = min(pos[i, 1] + b[3] - 0.5, pos[j, 1] + bj[3]) - max(pos[i, 1] + b[1] + 0.5, pos[j, 1] + bj[1])
    return 6.0 * dx * dz if dx > 0 and dz > 0 else 0.0


# C: gap, edge, flip, grid, soft gap, soft weight, align reward, align reach, access depth, shell half width, shell top, pad cost
@njit(cache=True)
def overlap(i, pos, rot, side, body, box, tail, obs, e, isconn, tall, px, live, C):
    """(hard overlap, soft cost: crowding, lining up and plug access) of one part against everything outside its block."""
    n = pos.shape[0]
    s = side[i]
    b = box[i, s, rot[i]]
    x0, z0, x1, z1 = b[0] + pos[i, 0], b[1] + pos[i, 1], b[2] + pos[i, 0], b[3] + pos[i, 1]
    c, f = 0.0, 0.0
    if not isconn[i]:
        c += 2 * max(0.0, e[0] + C[1] - x0) + 2 * max(0.0, x1 - e[2] + C[1])
    c += 2 * max(0.0, e[1] + C[1] - z0) + 2 * max(0.0, z1 - e[3] + C[1])
    if s == 1 and z0 < C[10] and x0 < C[9] and x1 > -C[9]:
        for j in range(px.shape[3]):
            if live[i, j] and abs(pos[i, 0] + px[i, s, rot[i], j, 0]) < C[9] and pos[i, 1] + px[i, s, rot[i], j, 1] < C[10]:
                f += C[11]
    t = tail[i, s, rot[i]]
    ht = not np.isnan(t[0])
    for k in range(obs.shape[0]):
        if obs[k, 0] == s:
            c += ov(x0, z0, x1, z1, obs[k, 1], obs[k, 2], obs[k, 3], obs[k, 4], C[0])
        elif ht and obs[k, 5] > 0 and (obs[k, 0] == 1 - s or obs[k, 0] == 3 - s):
            c += ov(t[0] + pos[i, 0], t[1] + pos[i, 1], t[2] + pos[i, 0], t[3] + pos[i, 1],
                    obs[k, 1], obs[k, 2], obs[k, 3], obs[k, 4], 0.0)
    for j in range(n):
        if body[j] == body[i]:
            continue
        sj = side[j]
        bj = box[j, sj, rot[j]]
        y0, w0, y1, w1 = bj[0] + pos[j, 0], bj[1] + pos[j, 1], bj[2] + pos[j, 0], bj[3] + pos[j, 1]
        if sj == s:
            g = max(max(x0, y0) - min(x1, y1), max(z0, w0) - min(z1, w1))
            if g < C[7]:
                if g < C[0]:
                    c += ov(x0, z0, x1, z1, y0, w0, y1, w1, C[0])
                if g < C[4]:
                    f += C[5] * (C[4] - max(g, 0.0))
                if g >= 0 and (abs(pos[i, 0] - pos[j, 0]) < 1e-6 or abs(pos[i, 1] - pos[j, 1]) < 1e-6):
                    f -= C[6]
                if isconn[i] and tall[j]:
                    f += lever(i, j, pos, box, rot, side, C[8])
                elif isconn[j] and tall[i]:
                    f += lever(j, i, pos, box, rot, side, C[8])
        else:
            if ht:
                c += ov(t[0] + pos[i, 0], t[1] + pos[i, 1], t[2] + pos[i, 0], t[3] + pos[i, 1], y0, w0, y1, w1, 0.0)
            tj = tail[j, sj, rot[j]]
            if not np.isnan(tj[0]):
                c += ov(x0, z0, x1, z1, tj[0] + pos[j, 0], tj[1] + pos[j, 1], tj[2] + pos[j, 0], tj[3] + pos[j, 1], 0.0)
    return c, f


@njit(cache=True)
def wire(q, mem, pos, rot, side, body, px, ofn, start, pins, pf, nw, la, lf, ap, zmax, C):
    c = 0.0
    for m in range(mem.shape[1]):
        i = mem[q, m]
        if i < 0:
            break
        c += 20.0 * max(0.0, pos[i, 1] - zmax[i])
    for u in range(ofn.shape[1]):
        k = ofn[q, u]
        if k < 0:
            break
        x0, x1, z0, z1, s0, s1 = 1e9, -1e9, 1e9, -1e9, 2.0, -1.0
        for m in range(start[k], start[k + 1]):
            a = pins[m, 0]
            if a >= 0:
                x = pos[a, 0] + px[a, side[a], rot[a], pins[m, 1], 0]
                z = pos[a, 1] + px[a, side[a], rot[a], pins[m, 1], 1]
                s = float(side[a])
            else:
                x, z, s = pf[m, 0], pf[m, 1], pf[m, 2]
            x0, x1, z0, z1, s0, s1 = min(x0, x), max(x1, x), min(z0, z), max(z1, z), min(s0, s), max(s1, s)
        c += nw[k] * (x1 - x0 + z1 - z0 + (1.0 if s1 != s0 else 0.0))
    for k in range(la.shape[0]):
        a, ja, b, jb = la[k, 0], la[k, 1], la[k, 2], la[k, 3]
        bb = body[b] if b >= 0 else -1
        if body[a] != q and bb != q:
            continue
        xa, za = pos[a, 0] + px[a, side[a], rot[a], ja, 0], pos[a, 1] + px[a, side[a], rot[a], ja, 1]
        if b >= 0:
            xb, zb, sb = pos[b, 0] + px[b, side[b], rot[b], jb, 0], pos[b, 1] + px[b, side[b], rot[b], jb, 1], float(side[b])
        else:
            xb, zb, sb = lf[k, 1], lf[k, 2], lf[k, 3]
        c += lf[k, 0] * (abs(xa - xb) + abs(za - zb) + (C[2] if sb != side[a] else 0.0))
    for k in range(ap.shape[0]):
        a, b = int(ap[k, 1]), int(ap[k, 3])
        if body[a] != q and body[b] != q:
            continue
        d = np.hypot(pos[a, 0] - pos[b, 0], pos[a, 1] - pos[b, 1])
        if d < ap[k, 2]:
            c += ap[k, 0] * (ap[k, 2] - d)
    return c


@njit(cache=True)
def cost(q, K, mem, pos, rot, side, body, box, tail, obs, e, isconn, tall, px, live, ofn, start, pins, pf, nw, la, lf, ap, zmax, C):
    c = wire(q, mem, pos, rot, side, body, px, ofn, start, pins, pf, nw, la, lf, ap, zmax, C)
    for m in range(mem.shape[1]):
        i = mem[q, m]
        if i < 0:
            break
        h, f = overlap(i, pos, rot, side, body, box, tail, obs, e, isconn, tall, px, live, C)
        c += K * h + f
    return c


@njit(cache=True)
def run(seed, total, bpos, brot, bside, pos, rot, side, body, mem, rel, prot, conn, isconn, tall, lead, may, box, tail, obs, px, live, ofn,
        start, pins, pf, nw, la, lf, ap, e, zmax, zmin, C, T0, K0, R0):
    np.random.seed(seed)
    nb, n = bpos.shape[0], pos.shape[0]
    grid = C[3]
    for q in range(nb):
        if conn[q]:
            bpos[q, 1] = max(bpos[q, 1], zmin[q])
        put(q, bpos, brot, bside, mem, rel, prot, pos, rot, side)
    op, orr, os_ = bpos.copy(), brot.copy(), bside.copy()
    ch = np.zeros(nb, np.int64)
    for it in range(total):
        f = it / total
        T = T0 * (0.012 / T0) ** f
        K = K0 * (6000.0 / K0) ** min(1.0, f / 0.9)
        reach = 0.1 + R0 * (1 - f) ** 2
        u = np.random.random()
        i = np.random.randint(nb)
        j = i
        ch[0] = i
        m = 1
        if u < 0.50:
            kind = 0                                           # move
        elif u < 0.64:
            kind = 1                                           # turn. A connector changes edge
        elif u < 0.78:
            kind = 2                                           # swap
            j = np.random.randint(nb)
            if j == i or bside[i] != bside[j] or conn[i] != conn[j]:
                continue
            ch[1] = j
            m = 2
        elif u < 0.84:
            if R0 < 5.0:                                       # polishing: every part stays on its side
                continue
            kind = 3                                           # flip a body and everything that must be on its side
            i = lead[i]
            if may[i, 1 - bside[i]] == 0:
                continue
            m = 0
            for k in range(nb):
                if lead[k] == i:
                    ch[m] = k
                    m += 1
            if m > 1 and f > 0.6:
                continue
        else:
            kind = 4                                           # line up with a neighbour
            j = np.random.randint(nb)
            if j == i or bside[i] != bside[j] or abs(bpos[i, 0] - bpos[j, 0]) + abs(bpos[i, 1] - bpos[j, 1]) > 9.0:
                continue
        old = 0.0
        for r in range(m):
            k = ch[r]
            old += cost(k, K, mem, pos, rot, side, body, box, tail, obs, e, isconn, tall, px, live, ofn, start, pins, pf, nw, la, lf, ap, zmax, C)
            op[k, 0], op[k, 1], orr[k], os_[k] = bpos[k, 0], bpos[k, 1], brot[k], bside[k]
        if kind == 0:
            dx, dz = np.random.normal() * reach * 0.4, np.random.normal() * reach * 0.4
            if np.random.random() < 0.5:
                if np.random.random() < 0.5:
                    dx = 0.0
                else:
                    dz = 0.0
            if not conn[i]:
                bpos[i, 0] = np.round((bpos[i, 0] + dx) / grid) * grid
            bpos[i, 1] = np.round((bpos[i, 1] + dz) / grid) * grid
        elif kind == 1:
            if conn[i]:
                brot[i] = 4 - brot[i]
                bpos[i, 0] = -bpos[i, 0]
            else:
                brot[i] = np.random.randint(4)
        elif kind == 2:
            for c in range(2):
                v = bpos[i, c]
                bpos[i, c] = bpos[j, c]
                bpos[j, c] = v
            if conn[i]:
                v2 = brot[i]
                brot[i] = brot[j]
                brot[j] = v2
        elif kind == 3:
            for r in range(m):
                bside[ch[r]] = 1 - bside[ch[r]]
            if bside[i] == 0:                                  # the front only has room below the module
                dz = np.random.uniform(e[1] + 2.0, e[3] - 21.0) - bpos[i, 1]
                for r in range(m):
                    bpos[ch[r], 1] = np.round((bpos[ch[r], 1] + dz) / grid) * grid
        else:
            a, b = mem[i, 0], mem[j, np.random.randint(mem.shape[1])]
            if b < 0:
                b = mem[j, 0]
            if conn[i] or np.random.random() < 0.5:
                bpos[i, 1] = np.round((bpos[i, 1] + pos[b, 1] - pos[a, 1]) / grid) * grid
            else:
                bpos[i, 0] = np.round((bpos[i, 0] + pos[b, 0] - pos[a, 0]) / grid) * grid
        for r in range(m):
            if conn[ch[r]]:                                    # never beside the USB-C legs
                bpos[ch[r], 1] = max(bpos[ch[r], 1], zmin[ch[r]])
            put(ch[r], bpos, brot, bside, mem, rel, prot, pos, rot, side)
        new = 0.0
        for r in range(m):
            new += cost(ch[r], K, mem, pos, rot, side, body, box, tail, obs, e, isconn, tall, px, live, ofn, start, pins, pf, nw, la, lf, ap, zmax, C)
        if new > old and np.random.random() >= np.exp((old - new) / T):
            for r in range(m):
                k = ch[r]
                bpos[k, 0], bpos[k, 1], brot[k], bside[k] = op[k, 0], op[k, 1], orr[k], os_[k]
                put(k, bpos, brot, bside, mem, rel, prot, pos, rot, side)
    hard, soft, w = 0.0, 0.0, 0.0
    for i in range(n):
        h, g = overlap(i, pos, rot, side, body, box, tail, obs, e, isconn, tall, px, live, C)
        hard += h
        soft += g
    for q in range(nb):
        w += wire(q, mem, pos, rot, side, body, px, ofn, start, pins, pf, nw, la, lf, ap, zmax, C)
    return hard, soft / 2, w


def anneal(args):
    """One run. Returns (score, overlap, parts that overlap, {tag: (side, x, z, rot)}, links)."""
    data_f, data_b, seed, steps, first, loose = args                  # first: {tag: (side, x, z, rot)} to polish, or None
    inp = {"F": data_f, "B": data_b}
    refs = [r for r in data_f["design_order"] if r in data_f["free"]]
    tag = [data_f["free"][r]["tag"] for r in refs]
    idx = {t: i for i, t in enumerate(tag)}
    n = len(refs)
    ex0, ez0, ex1, ez1 = data_f["edge"]
    conn_x = round(ex1 - P.CONN_EDGE, 3)

    # geometry: side (0 F, 1 B) x rotation
    box = np.zeros((n, 2, 4, 4))
    tail = np.full((n, 2, 4, 4), np.nan)
    npad = max(len(data_f["free"][r]["geo"]["0"]["pads"]) for r in refs)
    px = np.zeros((n, 2, 4, npad, 2))
    padkey = []
    for i, r in enumerate(refs):
        for s, sd in enumerate("FB"):
            for k, rt in enumerate((0, 90, 180, 270)):
                g = inp[sd]["free"][r]["geo"][str(rt)]
                box[i, s, k] = g["box"]
                for j, p in enumerate(g["pads"]):
                    px[i, s, k, j] = p[2], p[3]
                th = [p for p in g["pads"] if len(p) > 6 and p[6]]
                if th:
                    tail[i, s, k] = [min(p[2] - p[4] / 2 for p in th) - .25, min(p[3] - p[5] / 2 for p in th) - .25,
                                     max(p[2] + p[4] / 2 for p in th) + .25, max(p[3] + p[5] / 2 for p in th) + .25]
        padkey.append([(p[0], p[1]) for p in data_f["free"][r]["geo"]["0"]["pads"]])

    # bodies: a block, or one part. rel[part, side, body rotation] is the part's offset, prot its own rotation
    geo = {t: {rt: (data_f["free"][refs[idx[t]]]["geo"][str(rt)]["box"], data_f["free"][refs[idx[t]]]["geo"][str(rt)]["pads"])
               for rt in (0, 90, 180, 270)} for t in tag}
    bodies, used = [], set()
    for name, rows in P.BLOCKS.items():
        at = make_block(name, rows, geo)
        bodies.append([(t, *v) for t, v in at.items()])
        used |= set(at)
    bodies += [[(t, 0.0, 0.0, 0)] for t in tag if t not in used]
    nb = len(bodies)
    mem = np.full((nb, max(map(len, bodies))), -1)
    body = np.zeros(n, np.int64)
    rel = np.zeros((n, 2, 4, 2))
    prot = np.zeros((n, 4), np.int64)
    for q, parts in enumerate(bodies):
        for j, (t, x, z, r) in enumerate(parts):
            i = idx[t]
            mem[q, j], body[i] = i, q
            for k in range(4):
                xx, zz = [(x, z), (-z, x), (-x, -z), (z, -x)][k]
                rel[i, 0, k], rel[i, 1, k] = (xx, zz), (-xx, zz)
                prot[i, k] = (r // 90 + k) % 4
    live = np.zeros((n, npad), np.int64)     # pads that a track has to reach: not ground, and not open
    for i in range(n):
        for j, (num, net) in enumerate(padkey[i]):
            live[i, j] = bool(net) and net != "GND" and not net.startswith("unconnected-")
    conn = np.array([len(p) == 1 and p[0][0] in P.CONNECTORS for p in bodies])
    isconn = np.array([t in P.CONNECTORS for t in tag])
    tall = np.array([t in P.TALL for t in tag])

    # fixed obstacles: side, box, whether it also stops holes from the other side
    obs = []
    skip = {tuple(round(v, 3) for v in f["box"]) for f in data_f["fixed"].values() if f["tag"] in P.HOLE_OK}
    for s, sd in enumerate("FB"):
        for b in inp[sd]["occ"][sd]:
            obs.append((s, *b, 0.0 if tuple(round(v, 3) for v in b) in skip or b[3] - b[1] > 20 else 1.0))
    c = P.CORNER
    for s in (0, 1):                        # the rounded corners
        for cx, cz in ((ex0, ez0), (ex1 - c, ez0), (ex0, ez1 - c), (ex1 - c, ez1 - c)):
            obs.append((s, cx, cz, cx + c, cz + c, 0.0))
    for f in data_f["fixed"].values():      # the module's and USB-C's pads, for holes only
        if f["tag"] in P.HOLE_OK:
            for p in f["pads"]:
                obs.append((2.0 + (0 if f["side"] == "F" else 1), p[2] - p[4] / 2 - .25, p[3] - p[5] / 2 - .25,
                            p[2] + p[4] / 2 + .25, p[3] + p[5] / 2 + .25, 1.0))
    host = next(f for f in data_f["fixed"].values() if f["tag"] == P.LANE_HOST)
    top = max(q[3] + q[5] / 2 for q in host["pads"] if not q[6])
    for sd, kx0, kx1, kz0, kz1 in P.KEEP:
        obs.append(("FB".index(sd), kx0, kz0, kx1, kz1, 0.0))
    for tg, num, dx, dz in P.ESCAPES:       # nothing on the back over a fixed via (STUBS have none)
        q = next(q for f in data_f["fixed"].values() if f["tag"] == tg for q in f["pads"] if q[0] == num)
        obs.append((1, q[2] + dx - 0.3, q[3] + dz - 0.3, q[2] + dx + 0.3, q[3] + dz + 0.3, 0.0))
    for q in P.LANES:
        obs.append((0, q[0], top + q[2], q[1], top + q[3], 0.0))
    obs = np.array(obs, float)

    # pads by key, as (part, pad index) or a fixed point
    fixed_pts = {(f["tag"], str(p[0])): (p[2], p[3], 0.0 if f["side"] == "F" else 1.0)
                 for f in data_f["fixed"].values() for p in f["pads"]}

    def end(t, num):
        if t in idx:
            return idx[t], next(j for j, (a, _) in enumerate(padkey[idx[t]]) if a == str(num)), (0.0, 0.0, 0.0)
        return -1, 0, fixed_pts[(t, str(num))]
    la, lf = [], []
    for w, a, b in P.LINKS:
        ia, ja, fa = end(*a)
        ib, jb, fb = end(*b)
        if ia < 0:
            ia, ja, fa, ib, jb, fb = ib, jb, fb, ia, ja, fa
        la.append((ia, ja, ib, jb))
        lf.append((w, *fb))
    la, lf = np.array(la, np.int64), np.array(lf, float)

    nets = {}
    for i in range(n):
        for j, (_, net) in enumerate(padkey[i]):
            if net and net not in P.PLANES and not net.startswith("unconnected-"):
                nets.setdefault(net, [[], []])[0].append((i, j))
    for f in data_f["fixed"].values():
        for p in f["pads"]:
            if p[1] in nets:
                nets[p[1]][1].append((p[2], p[3], 0.0 if f["side"] == "F" else 1.0))
    names = sorted(m for m, (a, b) in nets.items() if len(a) + len(b) > 1)
    start, pins, pf = [0], [], []
    for m in names:
        for i, j in nets[m][0]:
            pins.append((i, j))
            pf.append((0, 0, 0))
        for q in nets[m][1]:
            pins.append((-1, 0))
            pf.append(q)
        start.append(len(pins))
    start, pins, pf = np.array(start), np.array(pins, np.int64), np.array(pf, float)
    nw = np.array([P.NET_W.get(m, 1.0) for m in names])
    of = [sorted({k for k, m in enumerate(names) for i, _ in nets[m][0] if body[i] == q}) for q in range(nb)]
    ofn = np.array([o + [-1] * (max(map(len, of)) - len(o)) for o in of])
    ap = np.array([(w, idx[a], d, idx[b]) for w, a, d, bs in P.APART for b in bs], float)
    zmax = np.full(n, 1e9)
    for t, gap in P.FROM_TOP.items():
        zmax[idx[t]] = ez1 - gap

    zmin = np.full(nb, -1e9)
    for q in range(nb):
        if conn[q]:
            zmin[q] = np.ceil((ez0 + P.CONN_BOTTOM - box[mem[q, 0], 1, 1, 1]) / P.GRID) * P.GRID

    # sides, for each body. `lead` joins bodies that must share a side
    lead = np.arange(nb)
    for g in P.TOGETHER:
        for t in g[1:]:
            lead[body[idx[t]]] = body[idx[g[0]]]
    may = np.ones((nb, 2), np.int64)
    for t, s in P.SIDES.items():
        q = lead[body[idx[t]]]
        may[q, 0] &= int("F" in s)
        may[q, 1] &= int("B" in s)
    may = may[lead]
    rng = np.random.default_rng(seed)
    bpos, brot, bside = np.zeros((nb, 2)), np.zeros(nb, np.int64), np.zeros(nb, np.int64)
    for q in range(nb):
        if lead[q] == q:
            opts = [k for k in (0, 1) if may[q, k]]
            assert opts, bodies[q]
            bside[q] = opts[rng.integers(len(opts))]
    bside = bside[lead]
    for q in range(nb):
        bpos[q] = rng.uniform(ex0 + 1, ex1 - 1), rng.uniform(ez0 + 1, ez1 - 1 if bside[q] else ez1 - 20.5)
        brot[q] = rng.integers(4)
        if conn[q]:
            brot[q] = (1, 3)[rng.integers(2)]
            bpos[q] = (-conn_x if brot[q] == 1 else conn_x), rng.uniform(ez0 + 5, ez1 - 5)
    bpos = np.round(bpos / P.GRID) * P.GRID
    T0, K0, R0 = 30.0, 1.5, 12.0
    if first:                               # small moves from this placement
        T0, K0, R0 = (8.0, 15.0, 6.0) if loose else (1.5, 300.0, 0.6)      # loose: parts may also change side
        for q, parts in enumerate(bodies):
            t, x, z, r = parts[0]
            sd, px0, pz0, rt = first[t]
            s, k = "FB".index(sd), ((rt - r) // 90) % 4
            bside[q], brot[q] = s, k
            bpos[q] = px0 - rel[idx[t], s, k, 0], pz0 - rel[idx[t], s, k, 1]
    pos, rot, side = np.zeros((n, 2)), np.zeros(n, np.int64), np.zeros(n, np.int64)
    C = (P.GAP, P.EDGE, P.FLIP, P.GRID, P.SOFT_GAP, P.SOFT_W, P.ALIGN, P.ALIGN_REACH, P.ACCESS,
         P.SHELL_X, ez0 + P.SHELL_TOP, P.SHELL_PAD)
    e = np.array([ex0, ez0, ex1, ez1])
    hard, soft, w = run(seed, steps * 1_000_000, bpos, brot, bside, pos, rot, side, body, mem, rel, prot, conn, isconn, tall, lead, may,
                        box, tail, obs, px, live, ofn, start, pins, pf, nw, la, lf, ap, e, zmax, zmin, C, T0, K0, R0)
    bad = [tag[i] for i in range(n) if overlap(i, pos, rot, side, body, box, tail, obs, e, isconn, tall, px, live, C)[0] > 1e-6]
    out = {tag[i]: ("FB"[side[i]], round(float(pos[i, 0]), 3), round(float(pos[i, 1]), 3), int(rot[i]) * 90) for i in range(n)}
    links = []
    for k, (_, a, b) in enumerate(P.LINKS):
        ia, ja, ib, jb = la[k]
        pa = pos[ia] + px[ia, side[ia], rot[ia], ja]
        pb = pos[ib] + px[ib, side[ib], rot[ib], jb] if ib >= 0 else lf[k, 1:3]
        sb = side[ib] if ib >= 0 else int(lf[k, 3])
        links.append((round(float(abs(pa - pb).sum()), 2), "same side" if sb == side[ia] else "FLIPPED", a, b))
    return float(w + soft), float(hard), bad, out, links
