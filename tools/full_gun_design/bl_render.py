"""Blender (background) renderer for gun JSON dumps from mesh_export.py.
usage: blender -b --factory-startup -P bl_render.py -- <model.json> <texture dir> <out dir> [options as k=v]
options: views=all|name,name  size=640x480  cull=1  bg=magenta|grey  parts=studio  lens=35  dist=2.3
Gun frame (VVD bind pose): x lateral, y up, z forward. Blender: X=-x, Y=z, Z=y."""
import json
import math
import os
import sys

import bpy
from mathutils import Vector

argv = sys.argv[sys.argv.index("--") + 1:]
model_path, tex_dir, out_dir = (os.path.abspath(a) for a in argv[:3])
opts = dict(a.split("=", 1) for a in argv[3:])
W, H = (int(v) for v in opts.get("size", "640x480").split("x"))
cull = opts.get("cull", "1") == "1"
bg = {"magenta": (1, 0, 1), "grey": (0.35, 0.37, 0.4), "black": (0, 0, 0), "green": (0, 1, 0)}[opts.get("bg", "magenta")]
parts = set(opts.get("parts", "studio,w_portalgun").split(","))
lens = float(opts.get("lens", "35"))
dist_k = float(opts.get("dist", "2.3"))
skin = int(opts.get("skin", "0"))

# (name, azimuth deg around the gun's up axis, 0 = looking from behind toward the muzzle; elevation deg)
ALL_VIEWS = [
    ("back", 0, 10), ("back_high", 0, 50), ("top", 0, 89), ("top_left", 60, 60), ("top_right", -60, 60),
    ("left", 90, 5), ("right", -90, 5), ("front_left", 140, 20), ("front_right", -140, 20), ("front", 180, 5),
    ("under_left", 70, -45), ("under_right", -70, -45), ("bottom", 0, -89), ("under_back", 0, -40),
    ("under_front", 180, -40), ("flat_top_left", 90, 30),
]
def _view(name):
    for v in ALL_VIEWS:
        if v[0] == name:
            return v
    # custom: a<azimuth>e<elevation>, e.g. a150e-30
    az, el = name[1:].split("e")
    return (name, float(az), float(el))


views = ALL_VIEWS if opts.get("views", "all") == "all" else [_view(v) for v in opts["views"].split(",")]

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
scene.render.engine = "BLENDER_WORKBENCH"
scene.render.resolution_x, scene.render.resolution_y = W, H
scene.render.film_transparent = False
shading = scene.display.shading
shading.light = "STUDIO"
shading.color_type = "TEXTURE"
shading.show_backface_culling = cull
shading.show_specular_highlight = True
shading.show_cavity = False
scene.display.render_aa = "8"
world = bpy.data.worlds.new("w")
world.color = bg
scene.world = world
scene.view_settings.view_transform = "Standard"

data = json.load(open(model_path))
images = {}


def material_for(name):
    key = name.replace("/", "_").replace("\\", "_").lower()
    if key in bpy.data.materials:
        return bpy.data.materials[key]
    mat = bpy.data.materials.new(key)
    if key.startswith("debug_"):
        named = {"debug_red": (1, 0, 0, 1), "debug_green": (0, 1, 0, 1), "debug_blue": (0, 0.3, 1, 1)}
        if key in named:
            mat.diffuse_color = named[key]
        else:
            h = key[len("debug_"):]
            mat.diffuse_color = (int(h[0:2], 16) / 255, int(h[2:4], 16) / 255, int(h[4:6], 16) / 255, 1)
        return mat
    mat.use_nodes = True
    path = os.path.join(tex_dir, key + ".png")
    if os.path.exists(path):
        img = images.get(path) or bpy.data.images.load(path)
        images[path] = img
        node = mat.node_tree.nodes.new("ShaderNodeTexImage")
        node.image = img
        mat.node_tree.nodes.active = node
        bsdf = mat.node_tree.nodes.get("Principled BSDF")
        mat.node_tree.links.new(node.outputs["Color"], bsdf.inputs["Base Color"])
    else:
        print("no texture for", name)
    return mat


def to_bl(p):
    return Vector((-p[0], p[2], p[1]))


lo = Vector((1e9, 1e9, 1e9))
hi = -lo
for mesh in data["meshes"]:
    if mesh["part"] not in parts and mesh["material"].split("/")[-1] not in parts:
        continue
    pos = [to_bl(p) for p in mesh["positions"]]
    nrm = [to_bl(n) for n in mesh["normals"]]
    tris = [t for t in mesh["triangles"] if len(set(t)) == 3]   # collapsed (hidden) faces draw nothing
    # Source front faces wind the other way from Blender's when the geometric normal disagrees with the vertex normals
    agree = 0
    for t in tris[:2000]:
        a, b, c = (pos[i] for i in t)
        g = (b - a).cross(c - a)
        agree += 1 if g.dot(nrm[t[0]] + nrm[t[1]] + nrm[t[2]]) > 0 else -1
    if agree < 0:
        tris = [(t[0], t[2], t[1]) for t in tris]
    me = bpy.data.meshes.new(mesh["material"])
    me.from_pydata([tuple(p) for p in pos], [], [tuple(t) for t in tris])
    uv = me.uv_layers.new()
    for poly in me.polygons:
        for li in poly.loop_indices:
            u, v = mesh["uvs"][me.loops[li].vertex_index]
            uv.data[li].uv = (u, 1 - v)
    me.normals_split_custom_set_from_vertices([tuple(n) for n in nrm])
    mats = mesh.get("materials", [mesh["material"]])
    me.materials.append(material_for(mats[min(skin, len(mats) - 1)]))
    ob = bpy.data.objects.new(mesh["material"], me)
    scene.collection.objects.link(ob)
    print("mesh", mesh["material"], len(pos), len(tris), "flipped" if agree < 0 else "kept")
    for p in pos:
        lo = Vector(map(min, lo, p))
        hi = Vector(map(max, hi, p))

if "edges" in opts:
    segs = json.load(open(opts["edges"]))
    cu = bpy.data.curves.new("edges", "CURVE")
    cu.dimensions = "3D"
    cu.bevel_depth = float(opts.get("edge_width", "0.06"))
    for a, b in segs:
        sp = cu.splines.new("POLY")
        sp.points.add(1)
        sp.points[0].co = (*to_bl(a), 1)
        sp.points[1].co = (*to_bl(b), 1)
    red = bpy.data.materials.new("red")
    red.diffuse_color = (1, 0, 0, 1)
    cu.materials.append(red)
    eo = bpy.data.objects.new("edges", cu)
    scene.collection.objects.link(eo)
    shading.color_type = "MATERIAL" if opts.get("edges_only_color") else shading.color_type

center = (lo + hi) / 2
if "center" in opts:
    center = to_bl([float(v) for v in opts["center"].split(",")])
radius = (hi - lo).length / 2
cam_data = bpy.data.cameras.new("cam")
cam_data.lens = lens
cam_data.clip_start = 0.1
cam_data.clip_end = 1000
cam = bpy.data.objects.new("cam", cam_data)
scene.collection.objects.link(cam)
scene.camera = cam
fov = 2 * math.atan(36 / 2 / lens)
dist = radius / math.sin(fov / 2) * dist_k / 2.3
os.makedirs(out_dir, exist_ok=True)
for name, az, el in views:
    a, e = math.radians(az), math.radians(el)
    # azimuth 0 = camera behind the gun (-Y), looking forward (+Y)
    d = Vector((math.sin(a) * math.cos(e), -math.cos(a) * math.cos(e), math.sin(e)))
    cam.location = center + d * dist
    look = (center - cam.location).normalized()
    up = Vector((0, 1, 0)) if abs(look.z) > 0.95 else Vector((0, 0, 1))
    cam.rotation_euler = look.to_track_quat("-Z", "Y").to_euler() if up.z else \
        (look.to_track_quat("-Z", "Y")).to_euler()
    scene.render.filepath = os.path.join(out_dir, f"{name}.png")
    bpy.ops.render.render(write_still=True)
print("rendered", len(views), "views to", out_dir, "center", tuple(center), "radius", radius)
