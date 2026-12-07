"""v9 underside: replace the old flat-bottomed core under the bulb with our own body after the
world model's design (rounded body hanging ~1 unit below the shell rim, a gap to the rim on both
sides, a seam along the bottom, a bent handle behind it), and give the dark pieces a real dark
texture area instead of a flat black spot.
All positions are built here from a few design numbers in the bulb's symmetry frame.
usage: python core9.py <recipe in> <recipe out> [params.json]"""
import json, math, sys
import numpy as np

rin, rout = sys.argv[1:3]
prm = json.load(open(sys.argv[3])) if len(sys.argv) > 3 else {}
G = lambda k, d: prm.get(k, d)
F = json.load(open("body_frame.json"))
W, EY, EZ, O = (np.array(F[k]) for k in ("w", "ey", "ez", "o"))
R = np.stack([W, EY, EZ], 1)           # local (X, Y, Z) -> model
to_model = lambda p: O + R @ p
DARK = G("dark_rect", [0.160, 0.935, 0.300, 0.990])   # plain dark metal, same in every skin
DU, DV = G("dens_u", 0.014), G("dens_v", 0.011)      # texture units per model unit

r = json.load(open(rin))
p = r["parts"]
n0 = len(p["positions"])


def dark_uv(along, across):
    u = DARK[0] + min(max(along, 0.0) * DU, DARK[2] - DARK[0])
    v = DARK[1] + min(abs(across) * DV, DARK[3] - DARK[1])
    return [u, v]


# --- remove the old core (own Base vertices in the old dark spot), its caps and back sides --------
old = [0.92, 0.733, 0.965, 0.78]
drop = set()
for i in range(n0):
    if p["positions"][i] is None or p["skins"][i] is None:
        continue
    uv = p["uvs"][i]
    in_old = old[0] - 1e-6 <= uv[0] <= old[2] + 1e-6 and old[1] - 1e-6 <= uv[1] <= old[3] + 1e-6
    if p["skins"][i] == [["ValveBiped.Base", 1.0]] and in_old:
        drop.add(i)
    # the old plate under the neck (both sides and caps); the inner wall at the front opening stays
    zl = float(np.dot(np.array(p["positions"][i]) - O, EZ))
    if p["skins"][i][0][0] == "ValveBiped.Front_Cover" and in_old and zl < 16.0:
        drop.add(i)
keep = [i for i in range(n0) if i not in drop]
remap = {o: n for n, o in enumerate(keep)}
tris = [t for t in p["triangles"] if not any(v in drop for v in t)]
print("dropped vertices", len(drop), "triangles", len(p["triangles"]) - len(tris))
for k in ("copies", "turned", "mirrored"):
    assert not any(int(i) in drop for i in p.get(k, {}))
assert not any(i in drop for i in p.get("flipped", []))
newp = {k: [p[k][i] for i in keep] for k in ("positions", "normals", "uvs", "tangents", "skins")}
newp["copies"] = {str(remap[int(i)]): v for i, v in p["copies"].items()}
newp["turned"] = {str(remap[int(i)]): v for i, v in p["turned"].items()}
newp["mirrored"] = {str(remap[int(i)]): v for i, v in p["mirrored"].items()}
newp["flipped"] = sorted(remap[i] for i in p["flipped"])
newp["transforms"] = p["transforms"]
newp["triangles"] = [[remap[v] for v in t] for t in tris]


def tangents(P, N, UV, T):
    tan = np.zeros_like(P); bit = np.zeros_like(P)
    for a, b, c in T:
        e1, e2 = P[b] - P[a], P[c] - P[a]
        d1, d2 = UV[b] - UV[a], UV[c] - UV[a]
        den = d1[0] * d2[1] - d2[0] * d1[1]
        if abs(den) < 1e-12:
            continue
        rr = 1.0 / den
        sd = (e1 * d2[1] - e2 * d1[1]) * rr; td = (e2 * d1[0] - e1 * d2[0]) * rr
        for v in (a, b, c):
            tan[v] += sd; bit[v] += td
    out = []
    for n, t, bt in zip(N, tan, bit):
        t = t - n * np.dot(n, t)
        if np.linalg.norm(t) < 1e-9:
            t = np.cross(n, [0, 0, 1.0]) if abs(n[2]) < 0.9 else np.cross(n, [1.0, 0, 0])
        t /= np.linalg.norm(t)
        w = -1.0 if np.dot(np.cross(n, t), bt) < 0 else 1.0
        out.append([round(float(x), 4) for x in t] + [w])
    return out


def add_piece(PL, UV, T, bone, outward_hint):
    """PL local positions, T outward counter-clockwise; writes model-space vertices (Source winding)."""
    PL = np.array(PL, float); UV = np.array(UV, float); T = np.array(T, int)
    P = np.array([to_model(q) for q in PL])
    N = np.zeros_like(P)
    for t in T:
        a, b, c = P[t]
        g = np.cross(b - a, c - a)
        for v in t:
            N[v] += g
    # check orientation against the hint (a function of local position giving an outward direction)
    s = sum(np.dot(N[i], R @ outward_hint(PL[i])) for i in range(len(P)))
    if s < 0:
        T = T[:, [0, 2, 1]]; N = -N
    N /= np.maximum(np.linalg.norm(N, axis=1)[:, None], 1e-12)
    TG = tangents(P, N, UV, T)
    base = len(newp["positions"])
    for q, n, uv, tg in zip(P, N, UV, TG):
        newp["positions"].append([round(float(x), 4) for x in q])
        newp["normals"].append([round(float(x), 4) for x in n])
        newp["uvs"].append([round(float(x), 5) for x in uv])
        newp["tangents"].append(tg)
        newp["skins"].append([[bone, 1.0]])
    for t in T:   # Source front faces are clockwise
        newp["triangles"].append([base + int(t[0]), base + int(t[2]), base + int(t[1])])
    return base, len(P), len(T)


# --- body --------------------------------------------------------------------------------------
A, B, NE = G("a", 3.05), G("b", 3.1), G("ne", 2.5)
YB = G("y_bottom", -2.9)
YC = YB + B
ZR0, ZR1 = G("z_rear", 0.6), G("z_rear_full", 2.6)
ZF1, ZF0 = G("z_front_full", 9.4), G("z_front", 10.6)
GROOVE, GW = G("groove", 0.06), G("groove_half", 0.12)


def scale(z):
    if z < ZR1:
        return math.sqrt(max(0.0, 1 - ((ZR1 - z) / (ZR1 - ZR0)) ** 2))
    if z > ZF1:
        return math.sqrt(max(0.0, 1 - ((z - ZF1) / (ZF0 - ZF1)) ** 2))
    return 1.0


# ring angles measured from the bottom (0) both ways, dense at the seam
d1 = math.asin(min(1.0, (GW / A) ** (NE / 2)))
d2 = math.asin(min(1.0, (2.8 * GW / A) ** (NE / 2)))
steps = G("ring_steps", 24)
side = [d1, d2] + [math.pi * k / steps for k in range(1, steps)]
offs = [0.0] + side + [math.pi] + [-x for x in reversed(side)]    # closed ring, bottom first
ring_n = len(offs)


def ring(z, s):
    pts, arcs = [], []
    for o in offs:
        th = -math.pi / 2 + o
        c, sn = math.cos(th), math.sin(th)
        X = A * s * math.copysign(abs(c) ** (2 / NE), c)
        Y = YC + B * s * math.copysign(abs(sn) ** (2 / NE), sn)
        if o == 0.0:
            Y += GROOVE * s
        pts.append([X, Y, z])
    pts = np.array(pts)
    # arc length from the bottom, signed (+ one way, - the other)
    half = len(side) + 1
    arc = np.zeros(ring_n)
    for k in range(1, half + 1):
        arc[k] = arc[k - 1] + np.linalg.norm(pts[k] - pts[k - 1])
    for k in range(ring_n - 1, half, -1):
        nxt = (k + 1) % ring_n
        arc[k] = arc[nxt] - np.linalg.norm(pts[k] - pts[nxt])
    return pts, arc


zs = [ZR0 + (ZR1 - ZR0) * (1 - math.cos(math.pi / 2 * k / 9)) for k in range(1, 10)]
zs += list(np.arange(ZR1, ZF1, 0.4)) + [ZF1]
zs += [ZF1 + (ZF0 - ZF1) * math.sin(math.pi / 2 * k / 6) for k in range(1, 6)]
zs = sorted(set(round(z, 4) for z in zs))
PL, UV, T = [], [], []
rows = []
for z in zs:
    s = scale(z)
    pts, arc = ring(z, s)
    ids = []
    for q, a_ in zip(pts, arc):
        PL.append(q.tolist()); UV.append(dark_uv(z - ZR0, a_)); ids.append(len(PL) - 1)
    rows.append(ids)
for r0, r1 in zip(rows, rows[1:]):
    for j in range(ring_n):
        k = (j + 1) % ring_n
        T.append([r0[j], r0[k], r1[k]]); T.append([r0[j], r1[k], r1[j]])
for which, row, zpole in (("rear", rows[0], ZR0), ("front", rows[-1], ZF0)):
    PL.append([0.0, YC, zpole]); UV.append(dark_uv(zpole - ZR0, 0.0)); c = len(PL) - 1
    for j in range(ring_n):
        k = (j + 1) % ring_n
        T.append([c, row[k], row[j]] if which == "rear" else [c, row[j], row[k]])
body = add_piece(PL, UV, T, "ValveBiped.Base", lambda q: np.array([q[0], q[1] - YC, 0.0]) +
                 np.array([0, 0, -1.0 if q[2] < ZR1 else (1.0 if q[2] > ZF1 else 0.0)]))
print("body vertices", body[1], "triangles", body[2])

# --- handle: a bent bar behind the body ---------------------------------------------------------
HY0, HY1 = G("handle_y_low", -2.45), G("handle_y_high", 0.8)
HZB, HZ0, HZ1 = G("handle_z_back", -0.25), G("handle_z_low_in", 3.0), G("handle_z_high_in", 1.8)
HR, HX, HT = G("handle_bend", 0.5), G("handle_half_x", 0.4), G("handle_half_t", 0.24)
path = []


def line(a, b, n):
    for k in range(n):
        t = k / n
        path.append((a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t))


def arc(center, r_, a0, a1, n):
    for k in range(n):
        t = a0 + (a1 - a0) * k / n
        path.append((center[0] + r_ * math.cos(t), center[1] + r_ * math.sin(t)))


# (Z, Y) points: low bar from inside the body backward, bend up, vertical bar, bend forward, high bar
line((HZ0, HY0), (HZB + HR, HY0), 8)
arc((HZB + HR, HY0 + HR), HR, -math.pi / 2, -math.pi, 6)
line((HZB, HY0 + HR), (HZB, HY1 - HR), 6)
arc((HZB + HR, HY1 - HR), HR, math.pi, math.pi / 2, 6)
line((HZB + HR, HY1), (HZ1, HY1), 5)
path.append((HZ1, HY1))
path = np.array(path)
sec_n = 20
sec = []
for k in range(sec_n):
    t = 2 * math.pi * k / sec_n
    c, s_ = math.cos(t), math.sin(t)
    sec.append((HX * math.copysign(abs(c) ** 0.5, c), HT * math.copysign(abs(s_) ** 0.5, s_)))
PL, UV, T, rows = [], [], [], []
length = 0.0
for i, (z, y) in enumerate(path):
    tz, ty = (path[min(i + 1, len(path) - 1)] - path[max(i - 1, 0)])
    tl = math.hypot(tz, ty); tz, ty = tz / tl, ty / tl
    nz, ny = -ty, tz          # in-plane normal
    if i:
        length += float(np.linalg.norm(path[i] - path[i - 1]))
    ids = []
    for k, (sx, sn) in enumerate(sec):
        PL.append([sx, y + ny * sn, z + nz * sn])
        per = 2 * (HX + HT) * (k / sec_n)
        UV.append(dark_uv(length, per - (HX + HT)))
        ids.append(len(PL) - 1)
    rows.append(ids)
for r0, r1 in zip(rows, rows[1:]):
    for j in range(sec_n):
        k = (j + 1) % sec_n
        T.append([r0[j], r0[k], r1[k]]); T.append([r0[j], r1[k], r1[j]])
for row, end in ((rows[0], path[0]), (rows[-1], path[-1])):
    PL.append([0.0, end[1], end[0]]); UV.append(dark_uv(0, 0)); c = len(PL) - 1
    for j in range(sec_n):
        k = (j + 1) % sec_n
        T.append([c, row[j], row[k]])
centre_of = {}
pathc = path


def handle_out(q):
    d = np.linalg.norm(pathc - np.array([q[2], q[1]]), axis=1)
    z, y = pathc[int(np.argmin(d))]
    return np.array([q[0], q[1] - y, q[2] - z])


handle = add_piece(PL, UV, T, "ValveBiped.Base", handle_out)
print("handle vertices", handle[1], "triangles", handle[2])

# --- housing under the neck: the stock box's walls carried down and closed with a rounded bottom --
NW, NTOP, NWALL, NBOT = G("neck_half", 2.42), G("neck_top", 0.3), G("neck_wall_low", -1.0), G("neck_bottom", -1.9)
NZ0, NZ1 = G("neck_z0", 9.8), G("neck_z1", 14.6)
NE2 = G("neck_ne", 2.4)
prof = []
k_b = 10
for k in range(k_b + 1):                       # bottom quarter, centre -> right wall
    t = (math.pi / 2) * k / k_b
    prof.append((NW * math.sin(t) ** (2 / NE2), NWALL - (NWALL - NBOT) * math.cos(t) ** (2 / NE2)))
for k in range(1, 5):                          # right wall up
    prof.append((NW, NWALL + (NTOP - NWALL) * k / 4))
for k in range(1, 6):                          # across the hidden top
    prof.append((NW - 2 * NW * k / 6, NTOP))
prof.append((-NW, NTOP))
for k in range(1, 4):                          # left wall down
    prof.append((-NW, NTOP - (NTOP - NWALL) * k / 4))
for k in range(k_b, 0, -1):                    # bottom quarter, left wall -> centre
    t = (math.pi / 2) * k / k_b
    prof.append((-NW * math.sin(t) ** (2 / NE2), NWALL - (NWALL - NBOT) * math.cos(t) ** (2 / NE2)))
prof = np.array(prof)
m_ = len(prof)
arcs = np.zeros(m_)
for k in range(1, m_):
    arcs[k] = arcs[k - 1] + np.linalg.norm(prof[k] - prof[k - 1])
total = arcs[-1] + np.linalg.norm(prof[0] - prof[-1])
arcs = np.minimum(arcs, total - arcs)          # distance from the bottom middle either way
PL, UV, T, rows = [], [], [], []
for z in np.linspace(NZ0, NZ1, 17):
    ids = []
    for (x, y), a_ in zip(prof, arcs):
        PL.append([x, y, z]); UV.append(dark_uv(z - ZR0, a_)); ids.append(len(PL) - 1)
    rows.append(ids)
for r0, r1 in zip(rows, rows[1:]):
    for j in range(m_):
        k = (j + 1) % m_
        T.append([r0[j], r0[k], r1[k]]); T.append([r0[j], r1[k], r1[j]])
for which, row, z in (("rear", rows[0], NZ0), ("front", rows[-1], NZ1)):
    cy = (NTOP + NBOT) / 2
    PL.append([0.0, cy, z]); UV.append(dark_uv(z - ZR0, 0.0)); c = len(PL) - 1
    for j in range(m_):
        k = (j + 1) % m_
        T.append([c, row[k], row[j]] if which == "rear" else [c, row[j], row[k]])
NCY = (NTOP + NWALL) / 2
neck = add_piece(PL, UV, T, "ValveBiped.Front_Cover",
                 lambda q: np.array([q[0], q[1] - NCY, 0.0]) + np.array([0, 0, -1.0 if q[2] <= NZ0 + 1e-6 else (1.0 if q[2] >= NZ1 - 1e-6 else 0.0)]))
print("neck housing vertices", neck[1], "triangles", neck[2])

# --- neck plate and inner front wall: dark texture instead of a flat spot -----------------------
n_kept = len(keep)
retex = 0
P_all = newp["positions"]
groups = {}
for i in range(n_kept):
    q = P_all[i]
    if q is None or newp["skins"][i] is None:
        continue
    uv = newp["uvs"][i]
    if newp["skins"][i][0][0] == "ValveBiped.Front_Cover" and old[0] - 1e-6 <= uv[0] <= old[2] + 1e-6 \
            and old[1] - 1e-6 <= uv[1] <= old[3] + 1e-6 and not (abs(uv[0] - 0.942) < 1e-6 and abs(uv[1] - 0.756) < 1e-6):
        groups.setdefault("lit", []).append(i)
for i in groups.get("lit", []):
    q = np.array(P_all[i]); L = R.T @ (q - O)
    if L[2] > 16.5:   # inner wall of the front opening: flat, project across it
        newp["uvs"][i] = [round(float(x), 5) for x in dark_uv(L[0] + 4.5, L[1] + 1.0)]
    else:             # plate under the neck: along the barrel and across from the middle
        newp["uvs"][i] = [round(float(x), 5) for x in dark_uv(L[2] - 8.5, L[0])]
    retex += 1
# recompute tangents of the retextured vertices from their faces
idx = set(groups.get("lit", []))
if idx:
    sub = [t for t in newp["triangles"] if any(v in idx for v in t)]
    verts = sorted({v for t in sub for v in t if newp["positions"][v] is not None})
    loc = {v: k for k, v in enumerate(verts)}
    TT = [[loc[v] for v in t] for t in sub if all(v in loc for v in t)]
    TG = tangents(np.array([newp["positions"][v] for v in verts]), np.array([newp["normals"][v] for v in verts]),
                  np.array([newp["uvs"][v] for v in verts]), TT)
    for v, tg in zip(verts, TG):
        if v in idx:
            newp["tangents"][v] = tg
print("retextured dark vertices", retex)

r["parts"] = newp
r["outputs"] = {}
json.dump(r, open(rout, "w"), separators=(",", ":"))
print("parts vertices", len(newp["positions"]), "triangles", len(newp["triangles"]))
