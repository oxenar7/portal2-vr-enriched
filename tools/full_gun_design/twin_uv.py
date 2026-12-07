"""Give the back sides that would show a coloured stripe (Reloaded's green, the co-op blue/orange
skins) their own texture coordinates in a plain white area of the gun texture, so the inside of a
shell is plain white in every game and skin.
- twins (flipped copies of stock faces): recipe["twin_uvs"] {stock vertex: [u, v, tx, ty, tz, tw]}
- flipped part vertices: parts uvs/tangents overrides
Each connected patch (faces sharing vertices) that has a stripe anywhere gets a planar projection
(its two main directions) into the plain area.
usage: python twin_uv.py <repo> <game root> <recipe in> <recipe out> <tex dir> [<tex dir>...]"""
import json, sys
from collections import defaultdict
from pathlib import Path
import numpy as np
sys.path.insert(0, sys.argv[1])
from PIL import Image
from tools import full_gun as fg, source_model as sm

root, rin, rout = Path(sys.argv[2]), Path(sys.argv[3]), Path(sys.argv[4])
PLAIN = (0.342, 0.293, 0.586, 0.488)   # plain white in every skin of P2, Reloaded and the HD pack
MAX_DENSITY = 0.033                     # texture units per model unit (our own pieces use the same)
texs = []
for d in sys.argv[5:]:
    for s in ("v_portalgun", "v_portalgun_blue", "v_portalgun_orange"):
        im = Image.open(Path(d) / f"{s}.png").convert("RGB")
        texs.append((im.size, im.load()))


def colored(uv):
    for (w, h), px in texs:
        x = min(w - 1, max(0, int((uv[0] % 1.0) * w)))
        y = min(h - 1, max(0, int((uv[1] % 1.0) * h)))
        r, g, b = px[x, y]
        if max(r, g, b) - min(r, g, b) > 70:
            return True
    return False


def tri_hit(uvs):
    pts = list(uvs) + [tuple(sum(u[k] for u in uvs) / 3 for k in range(2))]
    pts += [tuple((uvs[i][k] + uvs[(i + 1) % 3][k]) / 2 for k in range(2)) for i in range(3)]
    return any(colored(p) for p in pts)


raw = json.loads(rin.read_text(encoding="utf-8"))
recipe = fg.load_recipe(rin)
files = fg.GameFiles(root)
data = {r: files.find(tuple(fg.MODEL_DIR + n for n in s["names"]), s["sha256"]) for r, s in recipe.sources.items()}
mdl, vvd, vtx = sm.parse_mdl(data["v_mdl"]), sm.parse_vvd(data["v_vvd"]), sm.parse_vtx(data["v_vtx"])
stock = fg.mesh_triangles(mdl, vtx, 0, 0, 0)
parts = raw["parts"]
verts = fg.part_vertices(recipe, mdl, vvd)


def components(faces):
    """faces: list of vertex triples -> list of lists of face indices (connected by shared vertices)."""
    parent = {}

    def find(x):
        while parent.setdefault(x, x) != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x
    for f in faces:
        for v in f[1:]:
            parent[find(v)] = find(f[0])
    groups = defaultdict(list)
    for i, f in enumerate(faces):
        groups[find(f[0])].append(i)
    return list(groups.values())


def project(positions, normals):
    """Planar projection of one patch into PLAIN: uvs and tangents (Source convention w = +-1)."""
    P = np.array(positions, float)
    c = P.mean(0)
    _, _, vt = np.linalg.svd(P - c)
    a, b = vt[0], vt[1]
    s, t = (P - c) @ a, (P - c) @ b
    u0, v0, u1, v1 = PLAIN
    margin_u, margin_v = (u1 - u0) * 0.06, (v1 - v0) * 0.06
    span_s, span_t = max(s.max() - s.min(), 1e-6), max(t.max() - t.min(), 1e-6)
    k = min(MAX_DENSITY, (u1 - u0 - 2 * margin_u) / span_s, (v1 - v0 - 2 * margin_v) / span_t)
    uv = np.stack([u0 + margin_u + (s - s.min()) * k, v0 + margin_v + (t - t.min()) * k], 1)
    out = []
    for n, (uu, vv) in zip(normals, uv):
        n = np.array(n, float)
        tan = a - n * np.dot(n, a)
        if np.linalg.norm(tan) < 1e-6:
            tan = b - n * np.dot(n, b)
        tan /= np.linalg.norm(tan)
        w = -1.0 if np.dot(np.cross(n, tan), b) < 0 else 1.0
        out.append([round(float(uu), 5), round(float(vv), 5)] + [round(float(x), 4) for x in tan] + [w])
    return out


# --- twins ---
twin_faces = [stock[ti] for ti in recipe.twins]
twin_uvs = {}
hit_faces = 0
for comp in components(twin_faces):
    if not any(tri_hit([vvd.vertex(v).uv for v in twin_faces[i]]) for i in comp):
        continue
    hit_faces += len(comp)
    vs = sorted({v for i in comp for v in twin_faces[i]})
    res = project([vvd.vertex(v).position for v in vs], [[-x for x in vvd.vertex(v).normal] for v in vs])
    for v, r in zip(vs, res):
        twin_uvs[str(v)] = r
print("twin patches with a stripe:", hit_faces, "faces,", len(twin_uvs), "vertices re-mapped")

# --- flipped part vertices ---
flipped = set(parts.get("flipped", []))
ftris = [(k, t) for k, t in enumerate(parts["triangles"]) if all(v in flipped for v in t)]
faces = [t for _, t in ftris]
changed = 0
for comp in components(faces):
    if not any(tri_hit([verts[v].uv for v in faces[i]]) for i in comp):
        continue
    vs = sorted({v for i in comp for v in faces[i]})
    res = project([verts[v].position for v in vs], [verts[v].normal for v in vs])
    for v, r in zip(vs, res):
        parts["uvs"][v] = r[:2]
        parts["tangents"][v] = r[2:]
        changed += 1
mixed = [k for k, t in enumerate(parts["triangles"]) if any(v in flipped for v in t) and not all(v in flipped for v in t)]
print("flipped part vertices re-mapped:", changed, "| part triangles mixing flipped and not:", len(mixed))
raw["twin_uvs"] = twin_uvs
raw["outputs"] = {}
rout.write_text(json.dumps(raw, separators=(",", ":")), encoding="utf-8")
