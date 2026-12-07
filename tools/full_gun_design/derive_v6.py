"""Derive a recipe for a first-person model that is Portal 2's gun recompiled in another vertex and
triangle order (Alive & Kicking): stock vertices map by exact position, normal and texture
coordinate, stock triangles by their mapped corners. Our own pieces stay as they are.
usage: python derive_v6.py <base recipe> <base game root> <new game root> <old new-game recipe (sources)> <out recipe>"""
import hashlib, json, sys
from pathlib import Path
import numpy as np
sys.path.insert(0, str(__import__("pathlib").Path(__file__).resolve().parents[2]))
from tools import source_model as sm  # noqa: E402
from tools import full_gun as fg  # noqa: E402

base_path, base_root, new_root, old_new, out_path = sys.argv[1:6]
base = json.loads(Path(base_path).read_text(encoding="utf-8"))
new_sources = {k: v for k, v in json.loads(Path(old_new).read_text(encoding="utf-8"))["sources"].items() if k.startswith("v_")}


def load(root, sources):
    files = fg.GameFiles(Path(root))
    data = {r: files.find(tuple(fg.MODEL_DIR + n for n in s["names"]), s["sha256"]) for r, s in sources.items()}
    return sm.parse_mdl(data["v_mdl"]), sm.parse_vvd(data["v_vvd"]), sm.parse_vtx(data["v_vtx"])


bm, bv, bx = load(base_root, base["sources"])
nm, nv, nx = load(new_root, new_sources)
print("bones equal", bm.bones == nm.bones, len(bm.bones), len(nm.bones))


def arrays(vvd):
    v = [vvd.vertex(i) for i in range(len(vvd.vertices))]
    return np.array([x.position for x in v]), np.array([x.normal for x in v]), np.array([x.uv for x in v]), v


bp, bn, bu, bverts = arrays(bv)
np_, nn, nu, nverts = arrays(nv)
# only mesh 0 of model 0 matters; map every base vertex of that mesh
bt = fg.mesh_triangles(bm, bx, 0, 0, 0)
nt = fg.mesh_triangles(nm, nx, 0, 0, 0)
print("triangles", len(bt), len(nt))
needed = set()
parts = base["parts"]
for k in ("copies",):
    needed |= set(parts[k].values())
for v in parts["turned"].values():
    needed.add(v[0]); needed |= {v[2]} if v[2] >= 0 else set()
for v in parts["mirrored"].values():
    needed.add(v[0])
for t in base["twins"] + base.get("hidden", []):
    needed |= set(bt[t])
needed |= {int(k) for k in base.get("twin_uvs", {})}
needed |= {int(k) for k in (base.get("shell") or {}).get("directions", {})}
needed |= {v[0] for v in parts.get("sunk", {}).values()}
mapping = {}; worst = 0.0
for v in sorted(needed):
    d = np.linalg.norm(np_ - bp[v], axis=1)
    close = np.nonzero(d < 1e-4)[0]
    if not len(close):
        sys.exit(f"vertex {v} has no twin (nearest {d.min():.5f})")
    duv = nu[close] - bu[v]; duv = duv - np.round(duv)   # the recompile moved some texture coordinates by whole tiles
    score = np.linalg.norm(nn[close] - bn[v], axis=1) + np.linalg.norm(duv, axis=1)
    best = int(close[score.argmin()]); worst = max(worst, float(score.min()))
    # weights and bones must match too
    a, b = bverts[v], nverts[best]
    if [bm.bones[i] for i in a.bones[:a.num_bones]] != [nm.bones[i] for i in b.bones[:b.num_bones]] or             max(abs(x - y) for x, y in zip(a.weights, b.weights)) > 1e-5:
        sys.exit(f"vertex {v} maps to {best} with other bones or weights")
    mapping[v] = best
print("mapped", len(mapping), "worst normal+uv", worst)
tri_index = {}
for i, t in enumerate(nt):
    tri_index.setdefault(frozenset(t), []).append((i, t))
def map_tri(t):
    a, b, c = (mapping[x] for x in bt[t])
    cands = tri_index.get(frozenset((a, b, c)), [])
    # same winding: one of the rotations
    hit = [i for i, tt in cands if tt in ((a, b, c), (b, c, a), (c, a, b))]
    if len(hit) != 1:
        sys.exit(f"triangle {t}: {len(hit)} matches")
    return hit[0]


twins = [map_tri(t) for t in base["twins"]]
hidden = [map_tri(t) for t in base.get("hidden", [])]
twin_uvs = {str(mapping[int(k)]): v for k, v in base.get("twin_uvs", {}).items()}
new_parts = dict(parts)
new_parts["copies"] = {k: mapping[v] for k, v in parts["copies"].items()}
new_parts["turned"] = {k: [mapping[v[0]], v[1], mapping[v[2]] if v[2] >= 0 else -1] for k, v in parts["turned"].items()}
new_parts["mirrored"] = {k: [mapping[v[0]], v[1], v[2]] for k, v in parts["mirrored"].items()}
if "sunk" in parts:
    new_parts["sunk"] = {k: [mapping[v[0]], v[1]] for k, v in parts["sunk"].items()}
# taken vertices whose texture coordinate the recompile moved by whole tiles keep Portal 2's value,
# so each triangle mixes no tiles
uvs = list(parts["uvs"]); moved = 0
for key in ("copies", "turned", "mirrored"):
    for k, v in parts[key].items():
        src = v if key == "copies" else v[0]
        i = int(k)
        if uvs[i] is None and np.any(np.abs(nu[mapping[src]] - bu[src]) > 1e-4):
            uvs[i] = [float(x) for x in bverts[src].uv]; moved += 1
new_parts["uvs"] = uvs
print("taken vertices given Portal 2's texture tile", moved)
recipe = {"name": json.loads(Path(old_new).read_text(encoding="utf-8"))["name"],
          "about": base["about"] + " Derived from " + Path(base_path).name + " by vertex correspondence (the same gun recompiled).",
          "sources": new_sources, "twins": sorted(twins), "parts": new_parts, "outputs": {}}
if twin_uvs:
    recipe["twin_uvs"] = twin_uvs
if hidden:
    recipe["hidden"] = sorted(hidden)
if base.get("shell"):
    recipe["shell"] = {"depth": base["shell"]["depth"],
                       "directions": {str(mapping[int(k)]): v for k, v in base["shell"]["directions"].items()}}
Path(out_path).write_text(json.dumps(recipe, separators=(",", ":")), encoding="utf-8")
print("twins", len(twins), "written", out_path)
