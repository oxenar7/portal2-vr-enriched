"""v9 shell thickness for the bulb: every face of the bulb shell gets a back side (twins), the back
sides sit DEPTH inside the shell (recipe["shell"]), and the shell's open edges get a closing strip
(parts: outer corners are copies of stock vertices, inner corners are sunk stock vertices; our own
normals, texture coordinates in the plain white area, tangents).
usage: python rim9.py <repo> <game root> <recipe in> <recipe out> [depth]"""
import json, math, sys
from collections import defaultdict, Counter
from pathlib import Path
import numpy as np
sys.path.insert(0, sys.argv[1])
from tools import full_gun as fg, source_model as sm

root, rin, rout = Path(sys.argv[2]), Path(sys.argv[3]), Path(sys.argv[4])
DEPTH = float(sys.argv[5]) if len(sys.argv) > 5 else 0.3
PLAIN = (0.342, 0.293, 0.586, 0.488)
DENS = 0.033

raw = json.loads(rin.read_text(encoding="utf-8"))
recipe = fg.load_recipe(rin)
files = fg.GameFiles(root)
data = {r: files.find(tuple(fg.MODEL_DIR + n for n in s["names"]), s["sha256"]) for r, s in recipe.sources.items()}
mdl, vvd, vtx = sm.parse_mdl(data["v_mdl"]), sm.parse_vvd(data["v_vvd"]), sm.parse_vtx(data["v_vtx"])
stock = fg.mesh_triangles(mdl, vtx, 0, 0, 0)
V = [vvd.vertex(i) for i in range(len(vvd.vertices))]
P = np.array([v.position for v in V]); N = np.array([v.normal for v in V])
bone = [mdl.bones[v.bones[0]] for v in V]

# weld by exact position
wid = {}
W = np.array([wid.setdefault(tuple(v.position), len(wid)) for v in V])
members = defaultdict(list)
for i, w in enumerate(W):
    members[w].append(i)
edge_faces = defaultdict(list)
for fi, t in enumerate(stock):
    for a, b in ((t[0], t[1]), (t[1], t[2]), (t[2], t[0])):
        edge_faces[tuple(sorted((W[a], W[b])))].append(fi)
open_edges = {e for e, f in edge_faces.items() if len(f) == 1}

# bulb shell: Base faces connected (welded) to the long open loop that runs under the bulb
base_faces = [fi for fi, t in enumerate(stock) if all(bone[v] == "ValveBiped.Base" for v in t)]
par = {}


def find(x):
    while par.setdefault(x, x) != x:
        par[x] = par[par[x]]
        x = par[x]
    return x


for fi in base_faces:
    a, b, c = (W[v] for v in stock[fi])
    par[find(b)] = find(a); par[find(c)] = find(a)
groups = defaultdict(list)
for fi in base_faces:
    groups[find(W[stock[fi][0]])].append(fi)
# the group holding the lowest open edge under the bulb (y < 44, z 2..6)
target = None
for e in open_edges:
    pa, pb = P[members[e[0]][0]], P[members[e[1]][0]]
    m = (pa + pb) / 2
    if m[1] < 44 and 2 < m[2] < 6 and bone[members[e[0]][0]] == "ValveBiped.Base":
        target = find(e[0]); break
shell = sorted(groups[target])
shell_set = set(shell)
print("shell faces", len(shell), "of", len(base_faces), "Base faces")
sv = sorted({v for fi in shell for v in stock[fi]})
# smoothed outward direction per welded position: area-weighted shell face normals within RAD,
# with a linear falloff, so grooves and hard edges do not tilt the inner surface
RAD = 0.7
FP = np.array([P[list(stock[fi])] for fi in shell])
FC = FP.mean(1)
FN = np.cross(FP[:, 1] - FP[:, 0], FP[:, 2] - FP[:, 0])
orient = np.array([N[list(stock[fi])].sum(0) for fi in shell])
FN[(FN * orient).sum(1) < 0] *= -1          # outward like the vertex normals
direction = {}
touch = defaultdict(list)
for k_, fi in enumerate(shell):
    for v in stock[fi]:
        touch[W[v]].append(k_)
for w in {W[v] for v in sv}:
    q = P[members[w][0]]
    d = np.linalg.norm(FC - q, axis=1)
    k = np.clip(1 - d / RAD, 0, None)
    k[touch[w]] = np.maximum(k[touch[w]], 1.0)     # its own faces always count
    s_ = (FN * k[:, None]).sum(0)
    assert np.linalg.norm(s_) > 1e-6, q
    direction[w] = s_ / np.linalg.norm(s_)
dirs = {str(v): [round(float(x), 4) for x in direction[W[v]]] for v in sv}

# open edges of the shell, chained into loops (welded ids)
sedges = [e for e in open_edges if edge_faces[e][0] in shell_set]
adj = defaultdict(list)
for a, b in sedges:
    adj[a].append(b); adj[b].append(a)
assert all(len(v) == 2 for v in adj.values()), "open edges do not form simple loops"
loops, seen = [], set()
for s in adj:
    if s in seen:
        continue
    loop, prev, cur = [s], None, s
    seen.add(s)
    while True:
        nxt = [x for x in adj[cur] if x != prev]
        n = nxt[0] if nxt[0] != prev else nxt[1]
        if n == s:
            break
        loop.append(n); seen.add(n); prev, cur = cur, n
    loops.append(loop)
print("rim loops", [len(l) for l in loops])

parts = raw["parts"]
base_index = len(parts["positions"])
copies, sunk = parts.setdefault("copies", {}), parts.setdefault("sunk", {})
new_tris = []
PU = PLAIN[2] - PLAIN[0] - 0.02


def pingpong(x):
    x = x % (2 * PU)
    return x if x <= PU else 2 * PU - x


for loop in loops:
    n = len(loop)
    pts = np.array([P[members[w][0]] for w in loop])
    # mean surface normal at each point (same as the builder's sink direction)
    nrm = np.array([dirs[str(members[w][0])] for w in loop])
    # rim normal: across the edge, in the surface, away from the shell's own face
    rim_n = []
    for i in range(n):
        e = pts[(i + 1) % n] - pts[i - 1]; e /= np.linalg.norm(e)
        r = np.cross(e, nrm[i]); r /= np.linalg.norm(r)
        # the face on the edge (i, i+1) lies on the inner side
        fi = edge_faces[tuple(sorted((loop[i], loop[(i + 1) % n])))][0]
        c = P[list(stock[fi])].mean(0)
        if np.dot(r, pts[i] - c) < 0:
            r = -r
        rim_n.append(r)
    rim_n = np.array(rim_n)
    arc = np.r_[0, np.cumsum(np.linalg.norm(np.diff(np.vstack([pts, pts[:1]]), axis=0), axis=1))]
    outer, inner = [], []
    for i, w in enumerate(loop):
        v = members[w][0]
        u = PLAIN[0] + 0.01 + pingpong(arc[i] * DENS)
        for kind, lst in (("outer", outer), ("inner", inner)):
            k = len(parts["positions"])
            parts["positions"].append(None); parts["normals"].append([round(float(x), 4) for x in rim_n[i]])
            parts["uvs"].append([round(u, 5), round(PLAIN[1] + 0.01 + (DEPTH * DENS if kind == "inner" else 0.0), 5)])
            parts["tangents"].append(None); parts["skins"].append(None)
            if kind == "outer":
                copies[str(k)] = int(v)
            else:
                sunk[str(k)] = [int(v), DEPTH]
            lst.append(k)
    # quads, Source winding: geometric normal opposite to the vertex normal
    for i in range(n):
        j = (i + 1) % n
        a, b = pts[i], pts[j]
        a2, b2 = a - nrm[i] * DEPTH, b - nrm[j] * DEPTH
        g = np.cross(b - a, b2 - a)
        quad = [(outer[i], outer[j], inner[j]), (outer[i], inner[j], inner[i])]
        if np.dot(g, rim_n[i] + rim_n[j]) > 0:     # counter-clockwise from outside -> reverse
            quad = [(t[0], t[2], t[1]) for t in quad]
        new_tris += [list(t) for t in quad]
parts["triangles"] += new_tris

# tangents of the rim from its own texture layout
rim_vs = list(range(base_index, len(parts["positions"])))
pos = {k: (np.array(P[copies[str(k)]]) if str(k) in copies else P[sunk[str(k)][0]] - np.array(dirs[str(sunk[str(k)][0])]) * DEPTH) for k in rim_vs}
tan = {k: np.zeros(3) for k in rim_vs}; bit = {k: np.zeros(3) for k in rim_vs}
for t in new_tris:
    a, b, c = t
    e1, e2 = pos[b] - pos[a], pos[c] - pos[a]
    d1 = np.array(parts["uvs"][b]) - parts["uvs"][a]; d2 = np.array(parts["uvs"][c]) - parts["uvs"][a]
    den = d1[0] * d2[1] - d2[0] * d1[1]
    if abs(den) < 1e-12:
        continue
    rr = 1 / den
    for v in t:
        tan[v] += (e1 * d2[1] - e2 * d1[1]) * rr; bit[v] += (e2 * d1[0] - e1 * d2[0]) * rr
for k in rim_vs:
    n_ = np.array(parts["normals"][k]); t_ = tan[k] - n_ * np.dot(n_, tan[k])
    if np.linalg.norm(t_) < 1e-9:
        t_ = np.cross(n_, [0, 0, 1.0])
    t_ /= np.linalg.norm(t_)
    w = -1.0 if np.dot(np.cross(n_, t_), bit[k]) < 0 else 1.0
    parts["tangents"][k] = [round(float(x), 4) for x in t_] + [w]

twins = set(raw["twins"]) | shell_set
print("twins", len(raw["twins"]), "->", len(twins))
raw["twins"] = sorted(twins)
raw["shell"] = {"depth": DEPTH, "directions": dirs}
raw["outputs"] = {}
rout.write_text(json.dumps(raw, separators=(",", ":")), encoding="utf-8")
print("rim vertices", len(rim_vs), "triangles", len(new_tris), "shell vertices", len(sv))
