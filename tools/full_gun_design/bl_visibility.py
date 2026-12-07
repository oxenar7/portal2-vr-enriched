"""Blender (background) ray analysis of a gun JSON (mesh_export.py / closures.py format).
For many orthographic view directions, casts a grid of rays and records for every ray the first face
hit (culling off). In Source a back face is culled, so a ray whose first hit is a back face either
shows something behind it or the world (see-through).
usage: blender -b --factory-startup -P bl_visibility.py -- <model.json> <out.json> [dirs=160] [step=0.12] [parts=studio]
Writes per mesh per triangle: front_first, back_first, and per ray class totals:
  front: first hit is a front face; back_then_front: first hit a back face, something front-facing behind;
  through: first hit a back face and nothing front-facing behind it (see-through)."""
import json
import math
import sys

import numpy as np
from mathutils import Vector
from mathutils.bvhtree import BVHTree

argv = sys.argv[sys.argv.index("--") + 1:]
model_path, out_path = argv[:2]
opts = dict(a.split("=", 1) for a in argv[2:])
ndirs = int(opts.get("dirs", "160"))
step = float(opts.get("step", "0.12"))
parts = set(opts.get("parts", "studio").split(","))
skip_glass = True

data = json.load(open(model_path))
verts, polys, owner, normals = [], [], [], []
mesh_ids = []
for mi, mesh in enumerate(data["meshes"]):
    if mesh["part"] not in parts:
        continue
    if skip_glass and "glass" in mesh["material"]:
        continue
    pos = np.array(mesh["positions"])
    nrm = np.array(mesh["normals"])
    base = len(verts)
    verts.extend(map(tuple, pos))
    for ti, t in enumerate(mesh["triangles"]):
        a, b, c = pos[t[0]], pos[t[1]], pos[t[2]]
        g = np.cross(b - a, c - a)
        vn = nrm[t[0]] + nrm[t[1]] + nrm[t[2]]
        # Source front side = side the vertex normals point to (checked per triangle)
        front = vn / (np.linalg.norm(vn) + 1e-12)
        if opts.get("winding") == "1":   # what the engine culls by: clockwise front (normal opposite to the cross product)
            front = -g / (np.linalg.norm(g) + 1e-12)
        polys.append((base + t[0], base + t[1], base + t[2]))
        owner.append((mi, ti))
        normals.append(front)
    mesh_ids.append(mi)
normals = np.array(normals)
bvh = BVHTree.FromPolygons([Vector(v) for v in verts], polys, all_triangles=True, epsilon=0.0)
V = np.array(verts)
lo, hi = V.min(0), V.max(0)
center = (lo + hi) / 2
radius = np.linalg.norm(hi - lo) / 2 + 1.0

front_first = np.zeros(len(polys), int)
back_first = np.zeros(len(polys), int)
through_at = np.zeros(len(polys), int)
totals = {"front": 0, "back_then_front": 0, "through": 0}
golden = math.pi * (3 - math.sqrt(5))
vlist = [Vector(v) for v in verts]
for k in range(ndirs):
    y = 1 - 2 * (k + 0.5) / ndirs
    r = math.sqrt(1 - y * y)
    d = np.array([math.cos(golden * k) * r, y, math.sin(golden * k) * r])
    facing = np.nonzero(normals @ d < 0)[0]
    bvh_front = BVHTree.FromPolygons(vlist, [polys[i] for i in facing], all_triangles=True, epsilon=0.0)
    up = np.array([0, 0, 1.0]) if abs(d[2]) < 0.9 else np.array([1.0, 0, 0])
    u = np.cross(d, up); u /= np.linalg.norm(u)
    v = np.cross(d, u)
    n = int(2 * radius / step)
    direction = Vector(d)
    for i in range(n):
        for j in range(n):
            o = center - d * radius * 1.5 + u * (-radius + i * step) + v * (-radius + j * step)
            origin = Vector(o)
            hit = bvh.ray_cast(origin, direction)
            if hit[0] is None:
                continue
            fhit = bvh_front.ray_cast(origin, direction)
            fi = hit[2]
            if fhit[0] is not None and fhit[3] <= hit[3] + 1e-3:
                front_first[facing[fhit[2]]] += 1
                totals["front"] += 1
                continue
            back_first[fi] += 1
            if fhit[0] is not None:
                totals["back_then_front"] += 1
            else:
                totals["through"] += 1
                through_at[fi] += 1

out = {"totals": totals, "faces": []}
for (mi, ti), f, b, t in zip(owner, front_first, back_first, through_at):
    if f or b:
        out["faces"].append([mi, ti, int(f), int(b), int(t)])
json.dump(out, open(out_path, "w"))
print("totals", totals, "faces seen", len(out["faces"]))
