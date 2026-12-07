"""Dump a Source model's LOD0 triangles (bind pose) to JSON for Blender: per mesh the material
name, and per vertex position, normal, uv, first bone name. usage: python mesh_export.py <dir> <base> <out.json>"""
import json
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools import source_model as sm  # noqa: E402

folder, base, out = Path(sys.argv[1]), sys.argv[2], Path(sys.argv[3])
mdl = sm.parse_mdl((folder / f"{base}.mdl").read_bytes())
vvd = sm.parse_vvd((folder / f"{base}.vvd").read_bytes())
vtx_path = folder / f"{base}.dx90.vtx"
if not vtx_path.exists():
    vtx_path = folder / f"{base}.vtx"
vtx = sm.parse_vtx(vtx_path.read_bytes())
meshes = []
for b, (part_name, models) in enumerate(mdl.body_parts):
    for m, model in enumerate(models):
        lods = vtx.body_parts[b][m]
        if not lods:
            continue
        first = model.vertex_index // sm.VVD_VERTEX_SIZE
        for k, mesh in enumerate(model.meshes):
            group_tris = []
            for group in lods[0].meshes[k].strip_groups:
                for strip in group.strips:
                    idx = group.indices[strip.index_offset:strip.index_offset + strip.num_indices]
                    for t in range(0, len(idx), 3):
                        tri = [first + mesh.vertex_offset + group.vertices[idx[t + j]][4] for j in range(3)]
                        group_tris.append(tri)
            used = sorted({v for tri in group_tris for v in tri})
            remap = {v: i for i, v in enumerate(used)}
            verts = [vvd.vertex(v) for v in used]
            meshes.append({
                "part": part_name, "model": model.name, "mesh": k,
                "material": mdl.textures[mdl.skin_families[0][mesh.material]],
                "materials": [mdl.textures[f[mesh.material]] for f in mdl.skin_families],
                "positions": [list(v.position) for v in verts],
                "normals": [list(v.normal) for v in verts],
                "uvs": [list(v.uv) for v in verts],
                "bones": [mdl.bones[v.bones[0]] for v in verts],
                "source_index": used,
                "triangles": [[remap[v] for v in tri] for tri in group_tris],
            })
out.write_text(json.dumps({"bones": mdl.bones, "meshes": meshes}))
print(out, [(m["part"], m["material"], len(m["positions"]), len(m["triangles"])) for m in meshes])
