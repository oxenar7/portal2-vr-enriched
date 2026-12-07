"""v11 hood: the small hood on top of the bulb's front, where the top wire ends, is an open shell on the
stock gun. Its painted texture also fades to black along its lower edges (they were hidden in the stock
view). This replaces it with our own copy of the same surface and adds:
- texture coordinates pulled off the black at its edges (same island, same density);
- a skirt that carries the hood's surface on down into the bulb: same normals, the edge strip's own
  texture mirrored, so the hood seems to grow out of the body;
- a front face across the mouth in the hood's own texture, with a soft chamfered edge, down to the bulb;
- the wire from the ferrule (whose open back gets a face) into that face through a small collar shaped
  and textured like the ferrule.
usage: python hood14.py <repo> <game root> <recipe in (without any hood pieces)> <recipe out> [texture png]"""
import json, math, sys
from collections import defaultdict, Counter
from pathlib import Path
import numpy as np
from PIL import Image
sys.path.insert(0, sys.argv[1])
from tools import full_gun as fg, source_model as sm

root, rin, rout = Path(sys.argv[2]), Path(sys.argv[3]), Path(sys.argv[4])
TEX = Path(sys.argv[5]) if len(sys.argv) > 5 else Path(__file__).resolve().parent / "tex/p2/v_portalgun.png"
raw = json.loads(rin.read_text(encoding="utf-8"))
recipe = fg.load_recipe(rin)
files = fg.GameFiles(root)
data = {r: files.find(tuple(fg.MODEL_DIR + n for n in s["names"]), s["sha256"]) for r, s in recipe.sources.items()}
mdl, vvd, vtx = sm.parse_mdl(data["v_mdl"]), sm.parse_vvd(data["v_vvd"]), sm.parse_vtx(data["v_vtx"])
stock = fg.mesh_triangles(mdl, vtx, 0, 0, 0)
V = [vvd.vertex(i) for i in range(len(vvd.vertices))]
P = np.array([v.position for v in V]); N = np.array([v.normal for v in V]); UV = np.array([v.uv for v in V])
bone = [mdl.bones[v.bones[0]] for v in V]
wid = {}
W = np.array([wid.setdefault(tuple(v.position), len(wid)) for v in V])
rep = {}
for i, w in enumerate(W):
    rep.setdefault(w, i)
gray = np.asarray(Image.open(TEX).convert("L")).astype(float)
TH, TW = gray.shape
# the darkest of every skin the model is drawn with (Portal 2 and its co-op skins, Reloaded's, AAK's,
# Time Machine's), so texture choices hold in all of them
for t in sorted(TEX.parent.parent.glob("*/v_portalgun*.png")):
    if "glass" in t.name or t.parent.name == "grid":
        continue
    g = Image.open(t).convert("L")
    gray = np.minimum(gray, np.asarray(g.resize((TW, TH), Image.BILINEAR) if g.size != (TW, TH) else g).astype(float))


def bright(uv):
    """darkest texel of the 3x3 block under uv (the engine filters, so neighbours count)"""
    x, y = int(uv[0] * TW), int(uv[1] * TH)
    return float(gray[max(y - 1, 0):y + 2, max(x - 1, 0):x + 2].min())


# --- the hood and the bulb shell (weld-connected Base components)
par = {}


def find(x):
    while par.setdefault(x, x) != x:
        par[x] = par[par[x]]
        x = par[x]
    return x


base = [k for k, t in enumerate(stock) if all(bone[v] == "ValveBiped.Base" for v in t)]
for k in base:
    a, b, c = W[list(stock[k])]
    par[find(b)] = find(a); par[find(c)] = find(a)
comps = defaultdict(list)
for k in base:
    comps[find(W[stock[k][0]])].append(k)
seed = np.array([-8.2, 49.9, 9.0])
hood = min((fs for fs in comps.values()
            if np.min(np.linalg.norm(P[np.array([stock[k] for k in fs]).ravel()] - seed, axis=1)) < 1.0), key=len)
bulb = max(comps.values(), key=len)
assert len(hood) == 96 and len(bulb) == 706, (len(hood), len(bulb))
hood_v = sorted(set(np.array([stock[k] for k in hood]).ravel()))

# the hood's open boundary: one loop (mouth, right lower edge, back tip, left lower edge)
ec = Counter()
for k in hood:
    w = W[list(stock[k])]
    for a, b in ((w[0], w[1]), (w[1], w[2]), (w[2], w[0])):
        ec[tuple(sorted((a, b)))] += 1
adj = defaultdict(list)
for (a, b), n in ec.items():
    if n == 1:
        adj[a].append(b); adj[b].append(a)
assert all(len(v) == 2 for v in adj.values())
boundary_w = set(adj)
start = min(adj, key=lambda w: (P[rep[w]][1] if P[rep[w]][2] > 10.0 else 99, -P[rep[w]][0]))  # mouth's left bottom
loop, prev = [start], None
while True:
    n_ = [x for x in adj[loop[-1]] if x != prev][0]
    if n_ == start:
        break
    prev = loop[-1]
    loop.append(n_)
if P[rep[loop[1]]][2] < 9.95:
    loop = [loop[0]] + loop[1:][::-1]
mouth_end = max(i for i, w in enumerate(loop) if P[rep[w]][2] > 9.95 and all(P[rep[u]][2] > 9.95 for u in loop[:i + 1]))
mouth_w = loop[:mouth_end + 1]                    # left bottom -> top -> right bottom
rest_w = loop[mouth_end:] + [loop[0]]             # right bottom -> right edge -> back tip -> left edge -> left bottom
assert len(mouth_w) == 11, len(mouth_w)

# --- faces and neighbours inside the hood (actual stock vertices, so per texture island)
nbr = defaultdict(set)
for k in hood:
    for a in stock[k]:
        nbr[a] |= set(stock[k]) - {a}
edge_face = {}
for k in hood:
    t = stock[k]
    for a, b in ((t[0], t[1]), (t[1], t[2]), (t[2], t[0])):
        edge_face[tuple(sorted((W[a], W[b])))] = (k, a, b)

# --- texture coordinates pulled off the black at the island's edge
LIGHT = 150.0
uvfix = {}
for v in hood_v:
    uv = UV[v].copy()
    if bright(uv) < LIGHT:
        good = [u for u in nbr[v] if bright(UV[u]) >= LIGHT] or \
               [u2 for u in nbr[v] for u2 in nbr[u] if bright(UV[u2]) >= LIGHT]
        if not good:     # deep in the dark: toward the nearest light hood texel in the texture
            good = [min((u for u in hood_v if bright(UV[u]) >= LIGHT), key=lambda u: np.linalg.norm(UV[u] - UV[v]))]
        target = np.mean([UV[u] for u in good], axis=0)
        for s in np.linspace(0.05, 1.0, 20):
            cand = UV[v] + (target - UV[v]) * s
            if bright(cand) >= LIGHT:
                break
        uv = cand
    uvfix[v] = uv
moved = [v for v in hood_v if np.linalg.norm(uvfix[v] - UV[v]) > 1e-6]
print("hood uvs moved off the black:", len(moved))


def tri_min(uvs, n=12):
    lo = 255.0
    for i in range(n + 1):
        for j in range(n + 1 - i):
            a, b = i / n, j / n
            lo = min(lo, bright(uvs[0] * (1 - a - b) + uvs[1] * a + uvs[2] * b))
    return lo


dark_faces = [k for k in hood if tri_min([uvfix[v] for v in stock[k]]) < 110]
print("hood faces still reaching dark texels:", len(dark_faces))

# --- distance down to the bulb's outer surface, and the bulb's front rim
A = P[[stock[k][0] for k in bulb]]; B_ = P[[stock[k][1] for k in bulb]]; C = P[[stock[k][2] for k in bulb]]


def cast(o, dvec):
    e1, e2 = B_ - A, C - A
    pv = np.cross(dvec, e2); det = (e1 * pv).sum(1)
    ok = np.abs(det) > 1e-9
    inv = np.where(ok, 1 / np.where(ok, det, 1), 0)
    tv = o - A; u = (tv * pv).sum(1) * inv
    qv = np.cross(tv, e1); v = (dvec * qv).sum(1) * inv
    t = (e2 * qv).sum(1) * inv
    hit = ok & (u >= -1e-6) & (v >= -1e-6) & (u + v <= 1 + 1e-6) & (t > 0)
    return float(t[hit].min()) if hit.any() else None


def down_gap(p):
    t = cast(p + np.array([0, 0.5, 0]), np.array([0, -1.0, 0]))
    return None if t is None else t - 0.5


RIM = [np.array(p) for p in ((-9.293, 48.241, 9.747), (-8.526, 48.864, 10.152), (-7.832, 49.216, 10.347),
                              (-7.0, 49.472, 10.449))]
for p in RIM:   # the bulb's front rim edge near the hood (stock vertices 821, 823, 614, 554)
    assert min(np.linalg.norm(P - p, axis=1)) < 2e-3


def rim_at(x):
    for a, b in zip(RIM, RIM[1:]):
        if a[0] <= x <= b[0]:
            f = (x - a[0]) / (b[0] - a[0])
            return a + (b - a) * f
    raise ValueError(x)


INTO = 0.08          # how far the new surfaces reach into the bulb

for k in dark_faces:
    cen = P[list(stock[k])].mean(0); g = down_gap(cen)
    print("  dark-reaching hood face", k, "min %.0f" % tri_min([uvfix[v] for v in stock[k]]),
          "centre above the bulb by", None if g is None else round(g, 3))
# --- recipe parts
parts = raw["parts"]
copies = parts.setdefault("copies", {})
first_new = len(parts["positions"])
tris = []
FERRULE_UV = [round(float(x), 5) for x in V[3850].uv]
pos_of = {}            # recipe vertex -> position (for winding and tangents)
keep_tangent = set()   # copies whose stock tangent stays


def add(position=None, normal=None, uv=None, skin=None, copy=None, tangent_from_stock=False):
    k = len(parts["positions"])
    if copy is not None:
        copies[str(k)] = int(copy)
        parts["positions"].append(None)
        parts["skins"].append(None)
        pos_of[k] = P[copy].copy()
    else:
        parts["positions"].append([round(float(x), 5) for x in position])
        parts["skins"].append(skin or [["ValveBiped.Base", 1.0]])
        pos_of[k] = np.array(position, float)
    parts["normals"].append([round(float(x), 4) for x in normal / np.linalg.norm(normal)])
    parts["uvs"].append([round(float(x), 5) for x in uv])
    parts["tangents"].append(None)
    if tangent_from_stock:
        keep_tangent.add(k)
    return k


def face(a, b, c, outward):
    """Source winding: the geometric normal is opposite to the vertex normal."""
    g = np.cross(pos_of[b] - pos_of[a], pos_of[c] - pos_of[a])
    if np.linalg.norm(g) < 1e-12:
        return
    tris.append([a, c, b] if np.dot(g, outward) > 0 else [a, b, c])


# 1. our hood: the stock surface, stock normals and tangents, texture off the black
cp = {v: add(copy=v, normal=N[v], uv=uvfix[v], tangent_from_stock=True) for v in hood_v}
for k in hood:
    a, b, c = stock[k]
    tris.append([cp[a], cp[b], cp[c]])
hood_set = set(hood)
raw["hidden"] = sorted(set(raw.get("hidden", [])) | hood_set)
raw["twins"] = [t for t in raw["twins"] if t not in hood_set]

# 2. the mouth's front face: plane, corners, bottom outline (down to the bulb or the rim)
mouth_pts = np.array([P[rep[w]] for w in mouth_w])
ctr = mouth_pts.mean(0)
_, _, vt = np.linalg.svd(mouth_pts - ctr)
n_face = vt[2] if vt[2][2] > 0 else -vt[2]
ax_u = np.cross([0, 1.0, 0], n_face); ax_u /= np.linalg.norm(ax_u)
ax_v = np.cross(n_face, ax_u)
lt, rt = P[rep[mouth_w[0]]], P[rep[mouth_w[-1]]]
SAMPLES = 9
bottom = []
for f in np.linspace(0, 1, SAMPLES):
    p = lt + (rt - lt) * f
    g = down_gap(p)
    r = rim_at(p[0])
    if g is not None and p[1] - g > r[1] + 0.02:
        q = p - np.array([0, g + INTO, 0])
    else:          # past the rim: down to the rim's edge, kept just behind it
        q = np.array([p[0], r[1], min(p[2], r[2] - 0.02)])
    bottom.append(q)
print("front face bottom drop along the chord:", [round(float(p[1] - q[1]), 3) for p, q in
                                                  zip([lt + (rt - lt) * f for f in np.linspace(0, 1, SAMPLES)], bottom)])

# 3. skirt along the lower edges: the hood's surface carried down into the bulb
gaps = {w: down_gap(P[rep[w]]) for w in rest_w}
seq_gaps = [gaps[w] for w in rest_w]
for i, g in enumerate(seq_gaps):
    if g is None:
        seq_gaps[i] = next(seq_gaps[j] for j in sorted(range(len(seq_gaps)), key=lambda j: abs(j - i))
                           if seq_gaps[j] is not None)
print("lower edge gaps (right corner -> back -> left corner):", [round(g, 2) for g in seq_gaps])
down = np.array([0, -1.0, 0])
up = -down
skirt_bot = {}         # our hood vertex -> its skirt bottom vertex
bot_pos = {}           # welded id -> bottom position


def bottom_of(i):
    w = rest_w[i]
    if i == 0:
        return bottom[-1]           # right corner: the front face's own bottom corner
    if i == len(rest_w) - 1:
        return bottom[0]            # left corner
    return P[rep[w]] + down * (max(seq_gaps[i], 0.0) + INTO)


def mirror_uv(v, drop):
    inner = [u for u in nbr[v] if W[u] not in boundary_w] or list(nbr[v])
    u = max(inner, key=lambda u: np.dot((P[u] - P[v]) / np.linalg.norm(P[u] - P[v]), up))
    s = min(drop / np.linalg.norm(P[u] - P[v]), 1.0)
    return uvfix[v] + (uvfix[u] - uvfix[v]) * s


skirt_faces = 0
for i in range(len(rest_w) - 1):
    wa, wb = rest_w[i], rest_w[i + 1]
    if max(seq_gaps[i], seq_gaps[i + 1]) < -0.03:
        continue                     # this stretch of the edge is already inside the bulb
    k, va, vb = edge_face[tuple(sorted((wa, wb)))]
    if W[va] != wa:
        va, vb = vb, va
    pa, pb = bottom_of(i), bottom_of(i + 1)
    for v, p in ((va, pa), (vb, pb)):
        if cp[v] not in skirt_bot:
            drop = float(np.linalg.norm(P[v] - p))
            skirt_bot[cp[v]] = add(position=p, normal=N[v], uv=mirror_uv(v, drop))
    out = N[va] + N[vb]
    face(cp[va], cp[vb], skirt_bot[cp[vb]], out)
    face(cp[va], skirt_bot[cp[vb]], skirt_bot[cp[va]], out)
    skirt_faces += 2
print("skirt faces", skirt_faces)

# 4. the front face's texture: the hood's own light area, at the hood's density where it fits
q2 = lambda p: np.array([np.dot(p - ctr, ax_u), np.dot(p - ctr, ax_v)])
outline = np.array([q2(P[rep[w]]) for w in mouth_w] + [q2(p) for p in bottom[::-1]])


def inside(pt, poly):
    c = False
    for i in range(len(poly)):
        a, b = poly[i], poly[(i + 1) % len(poly)]
        if (a[1] > pt[1]) != (b[1] > pt[1]) and pt[0] < (b[0] - a[0]) * (pt[1] - a[1]) / (b[1] - a[1]) + a[0]:
            c = not c
    return c


lo, hi = outline.min(0), outline.max(0)
samples = np.array([(x, y) for x in np.arange(lo[0], hi[0] + 1e-9, 0.1) for y in np.arange(lo[1], hi[1] + 1e-9, 0.1)
                    if inside((x, y), outline)] + list(outline))
# plain in every skin the model is drawn with (Portal 2 and its co-op skins, Reloaded's, AAK's, Time
# Machine's): light and colourless, also one texel around; and only in the hood's own island
def plain_mask(path):
    im = Image.open(path).convert("RGB")
    if im.size != (TW, TH):
        im = im.resize((TW, TH), Image.BILINEAR)
    a = np.asarray(im).astype(float)
    g = a.mean(2); sat = (a.max(2) - a.min(2)) / np.maximum(a.max(2), 1)
    return (g >= 165) & (sat < 0.15)


variants = [t for t in sorted(TEX.parent.parent.glob("*/v_portalgun*.png"))
            if "glass" not in t.name and t.parent.name != "grid"]
base_mask = np.ones_like(gray, bool)
for t in variants:
    base_mask &= plain_mask(t)
print("plain mask from", len(variants), "skins")
lightmap = base_mask.copy()
for dy in (-1, 0, 1):
    for dx in (-1, 0, 1):
        lightmap &= np.roll(np.roll(base_mask, dy, 0), dx, 1)
u0, u1, v0, v1 = int(0.915 * TW), int(0.995 * TW), int(0.09 * TH), int(0.215 * TH)
PAD = 200
padded = np.zeros((TH + 2 * PAD, TW + 2 * PAD), bool); padded[PAD:-PAD, PAD:-PAD] = lightmap
best = None
for scale in np.arange(0.052, 0.015, -0.002):
    for mirror in (False, True):
        for ang in range(0, 360, 10):
            a = math.radians(ang)
            R = np.array([[math.cos(a), -math.sin(a)], [math.sin(a), math.cos(a)]])
            pts = samples * ([-1, 1] if mirror else [1, 1]) @ R.T * scale
            off = np.unique(np.round(pts * [TW, TH]).astype(int), axis=0)
            valid = lightmap[v0:v1, u0:u1].copy()
            for dx, dy in off:
                valid &= padded[PAD + v0 + dy:PAD + v1 + dy, PAD + u0 + dx:PAD + u1 + dx]
                if not valid.any():
                    break
            if valid.any():
                ys, xs = np.nonzero(valid)
                m = np.array([xs.mean(), ys.mean()])
                i = int(np.argmin((xs - m[0]) ** 2 + (ys - m[1]) ** 2))
                cand = (scale, mirror, ang, (xs[i] + u0, ys[i] + v0), R, len(xs))
                if best is None or cand[5] > best[5]:
                    best = cand
    if best:
        break
scale, mirror, ang, (cx, cy), R, _ = best
print("front face texture: %.3f uv/unit (hood 0.052), angle %d, mirror %s, centre %.3f %.3f" % (
    scale, ang, mirror, cx / TW, cy / TH))


def face_uv(p):
    q = q2(p) * ([-1, 1] if mirror else [1, 1]) @ R.T * scale
    return (cx / TW + q[0], cy / TH + q[1])


# 5. the front face: flat (its lower part meets the bulb), with a soft chamfer along the arch and
# rounded shading (below)
CHAMFER = 0.05
DOME_GEOMETRY = 0.0
plane = lambda p: p - n_face * np.dot(p - ctr, n_face)
centre2 = np.array([0.0, (outline[:, 1].min() + outline[:, 1].max()) / 2])
inset_pos = []
for w in mouth_w:
    p = P[rep[w]]
    dq = centre2 - q2(p); dq /= np.linalg.norm(dq)
    inset_pos.append(plane(p + (ax_u * dq[0] + ax_v * dq[1]) * CHAMFER))
ring_pos = [plane(lt)] + inset_pos + [plane(rt)] + [plane(p) for p in bottom[::-1]]
mid = np.mean(ring_pos, axis=0)


# the dome's tilt only toward the arch: along the bottom the face goes straight down into the bulb
tilt_of = {}
for i, e in enumerate(ring_pos):
    tilt_of[tuple(np.round(e, 6))] = 1.0 if i <= len(mouth_w) + 1 else 0.0
tilt_of[tuple(np.round(ring_pos[0], 6))] = tilt_of[tuple(np.round(ring_pos[len(mouth_w) + 1], 6))] = 0.5


# rounded shading: each ring point's normal turns from the face's own normal (centre) toward the hood's
# normal at the matching edge point, more the nearer it is to the arch, so under any light the face
# reads as the hood's surface rolling over instead of a flat plate with a hard edge
ROUND_EDGE = 0.82          # share of the hood's normal at the inset ring (1 = no crease at all)
ROUND_ARCH = 0.93          # share at the arch itself (the chamfer's outer edge)
ROUND_POW = 1.6
RING_TS = (0.85, 0.7, 0.55, 0.4, 0.22)
unit = lambda v: v / np.linalg.norm(v)
edge_hood_n = [unit(N[rep[mouth_w[0]]])] + [unit(N[rep[w]]) for w in mouth_w] + [unit(N[rep[mouth_w[-1]]])] +     [n_face for _ in bottom]


def ring_normal(i, t, share):
    w = tilt_of.get(tuple(np.round(ring_pos[i], 6)), 1.0)
    g = w * share * t ** ROUND_POW
    return unit(n_face * (1 - g) + edge_hood_n[i] * g)


def dome_point(e, t):
    return mid + (e - mid) * t + n_face * DOME_GEOMETRY * (1 - t * t)


edge_n = [ring_normal(i, 1.0, ROUND_EDGE) for i in range(len(ring_pos))]
arch_face = [add(copy=rep[w], normal=unit(n_face * (1 - ROUND_ARCH) + unit(N[rep[w]]) * ROUND_ARCH),
                 uv=face_uv(P[rep[w]])) for i, w in enumerate(mouth_w)]
corner_l = add(copy=rep[mouth_w[0]], normal=edge_n[0], uv=face_uv(lt))
inset = [add(position=p, normal=edge_n[1 + i], uv=face_uv(p)) for i, p in enumerate(inset_pos)]
corner_r = add(copy=rep[mouth_w[-1]], normal=edge_n[len(mouth_w) + 1], uv=face_uv(rt))
bot_face = [add(position=p, normal=edge_n[len(ring_pos) - 1 - i], uv=face_uv(p)) for i, p in enumerate(bottom)]
for i in range(len(mouth_w) - 1):
    face(arch_face[i], arch_face[i + 1], inset[i + 1], n_face)
    face(arch_face[i], inset[i + 1], inset[i], n_face)
rings = [[corner_l] + inset + [corner_r] + bot_face[::-1]]
for t in RING_TS:
    rings.append([add(position=dome_point(e, t), normal=ring_normal(i, t, ROUND_EDGE),
                      uv=face_uv(dome_point(e, t))) for i, e in enumerate(ring_pos)])
apex = dome_point(mid, 0.0)
fc = add(position=apex, normal=n_face, uv=face_uv(apex))
for r0, r1 in zip(rings, rings[1:]):
    for i in range(len(r0)):
        j = (i + 1) % len(r0)
        face(r0[i], r0[j], r1[j], n_face)
        face(r0[i], r1[j], r1[i], n_face)
for i in range(len(rings[-1])):
    face(fc, rings[-1][i], rings[-1][(i + 1) % len(rings[-1])], n_face)


def dome_height_at(p):
    """height of the dome over the plane point p: t from where the ray mid->p leaves the outline"""
    q = q2(p) - q2(mid); best_t = None
    poly = [q2(e) - q2(mid) for e in ring_pos]
    for i in range(len(poly)):
        a, b = poly[i], poly[(i + 1) % len(poly)]
        M = np.array([[q[0], a[0] - b[0]], [q[1], a[1] - b[1]]])
        if abs(np.linalg.det(M)) < 1e-12:
            continue
        lam, mu = np.linalg.solve(M, a)
        if lam > 0 and 0 <= mu <= 1:
            best_t = 1 / lam if best_t is None else max(best_t, 1 / lam)
    return DOME_GEOMETRY * (1 - best_t ** 2)


FLOOR = False   # the skirts and the front face reach into the bulb, so nothing shows under the hood
if FLOOR:
    # 6. floor under the hood: the front face's bottom and the skirts' bottoms (only seen past the rim)
    FLOOR_UV = face_uv(mid)
    loop_bots = []
    for w in rest_w[1:-1]:
        vs = [cp[v] for v in hood_v if W[v] == w and cp[v] in skirt_bot]
        if vs:
            loop_bots.append(pos_of[skirt_bot[vs[0]]])
    floor_ring = [add(position=p, normal=down, uv=FLOOR_UV) for p in list(bottom) + loop_bots]
    fmid = np.mean([pos_of[k] for k in floor_ring], axis=0)
    fcen = add(position=fmid, normal=down, uv=FLOOR_UV)
    for i in range(len(floor_ring)):
        face(fcen, floor_ring[i], floor_ring[(i + 1) % len(floor_ring)], down)


# 7. the top wire's ferrule (stock: a sleeve on the body bone round the wire's end, its back open just
# in front of the mouth) runs on at its own size into the front face, so the thick black part starts
# right out of the hood and the wire stays one cable
fer_back = [3896, 3897, 3882, 3883, 3886, 3887, 3889, 3891, 3893]     # around the sleeve, seam first/last
fer_front = [3864, 3865, 3868, 3869, 3871, 3873, 3875, 3878, 3880]
assert all(bone[v] == "ValveBiped.Base" for v in fer_back) and np.allclose(P[3893], P[3896])
cb, cf = P[fer_back[:-1]].mean(0), P[fer_front].mean(0)
fax = (cb - cf) / np.linalg.norm(cb - cf)                  # along the sleeve, toward the hood
V_RATE = (float(V[3864].uv[1]) - float(V[3882].uv[1])) / float(np.linalg.norm(cb - cf))
SINK = 0.06                                                 # how far the sleeve goes on behind the face
ends, worst = [], 9.0
for v in fer_back:
    p = P[v]
    s_ = (-SINK - np.dot(p - ctr, n_face)) / np.dot(fax, n_face)
    q = p + fax * s_
    ends.append((q, s_))
    qq = q2(plane(q))
    for i in range(len(outline)):
        e0, e1 = outline[i], outline[(i + 1) % len(outline)]
        t_ = np.clip(np.dot(qq - e0, e1 - e0) / np.dot(e1 - e0, e1 - e0), 0, 1)
        worst = min(worst, float(np.linalg.norm(qq - (e0 + (e1 - e0) * t_))) * (1 if inside(qq, outline) else -1))
print("ferrule runs on %.3f-%.3f into the face; its rim's least clearance inside the face's outline %.3f" % (
    min(e[1] for e in ends), max(e[1] for e in ends), worst))
assert worst > 0.02, worst
start = [add(copy=v, normal=N[v], uv=V[v].uv, tangent_from_stock=True) for v in fer_back]
end = [add(position=q, normal=N[v], uv=(float(V[v].uv[0]), float(V[v].uv[1]) + s_ * V_RATE))
       for v, (q, s_) in zip(fer_back, ends)]
for i in range(len(fer_back) - 1):
    j = i + 1
    out = (P[fer_back[i]] + P[fer_back[j]]) / 2 - cb
    face(start[i], end[i], end[j], out)
    face(start[i], end[j], start[j], out)

# --- tangents of the new vertices from their texture layout (fallback: across the normal)
new = [k for k in range(first_new, len(parts["positions"])) if k not in keep_tangent]
tan = {k: np.zeros(3) for k in new}; bit = {k: np.zeros(3) for k in new}
for t in tris:
    a, b, c = t
    e1, e2 = pos_of[b] - pos_of[a], pos_of[c] - pos_of[a]
    d1 = np.array(parts["uvs"][b]) - parts["uvs"][a]; d2 = np.array(parts["uvs"][c]) - parts["uvs"][a]
    den = d1[0] * d2[1] - d2[0] * d1[1]
    if abs(den) < 1e-12:
        continue
    rr = 1 / den
    for v in t:
        if v in tan:
            tan[v] += (e1 * d2[1] - e2 * d1[1]) * rr; bit[v] += (e2 * d1[0] - e1 * d2[0]) * rr
for k in new:
    n_ = np.array(parts["normals"][k]); t_ = tan[k] - n_ * np.dot(n_, tan[k])
    if np.linalg.norm(t_) < 1e-9:
        t_ = np.cross(n_, [0, 0, 1.0]) if abs(n_[2]) < 0.9 else np.cross(n_, [1.0, 0, 0])
    t_ /= np.linalg.norm(t_)
    w = -1.0 if np.dot(np.cross(n_, t_), bit[k]) < 0 else 1.0
    parts["tangents"][k] = [round(float(x), 4) for x in t_] + [w]
parts["triangles"] += tris
raw["outputs"] = {}
rout.write_text(json.dumps(raw, separators=(",", ":")), encoding="utf-8")
print("new vertices", len(parts["positions"]) - first_new, "triangles", len(tris))
