"""Read Valve VPK archives and read/write the parts of Source studio models (v49 .mdl with
.vvd and .vtx version 7) that the full-gun builder changes. Pure Python, so the launcher can
run it on the player's own game files.

Only single-LOD models without VVD fixups or VTX material replacements are handled; anything
else raises UnsupportedModel and the caller keeps the game's model as it is.
"""
from __future__ import annotations

from dataclasses import dataclass, field
from pathlib import Path
import struct
import zlib


class UnsupportedModel(ValueError):
    pass


# --- VPK -----------------------------------------------------------------------------------

VPK_SIGNATURE = 0x55AA1234
VPK_IN_DIRECTORY = 0x7FFF


@dataclass(frozen=True)
class VpkEntry:
    crc: int
    preload: bytes
    archive: int
    offset: int
    length: int


class Vpk:
    """The directory of a pak01_dir.vpk; file data stays on disk until read."""

    def __init__(self, path: Path):
        self.path = Path(path)
        self.entries: dict[str, VpkEntry] = {}
        with self.path.open("rb") as stream:
            signature, version, tree_size = struct.unpack("<III", stream.read(12))
            if signature != VPK_SIGNATURE or version not in (1, 2):
                raise UnsupportedModel(f"Not a VPK version 1 or 2: {self.path}")
            header = 12
            if version == 2:
                stream.read(16)
                header = 28
            tree = stream.read(tree_size)
        self._data_start = header + tree_size
        position = 0

        def text() -> str:
            nonlocal position
            end = tree.index(b"\0", position)
            value = tree[position:end].decode("latin-1")
            position = end + 1
            return value

        while extension := text():
            while directory := text():
                while name := text():
                    crc, preload_size, archive, offset, length, terminator = struct.unpack_from(
                        "<IHHIIH", tree, position)
                    position += 18
                    preload = tree[position:position + preload_size]
                    position += preload_size
                    folder = "" if directory == " " else directory + "/"
                    suffix = "" if extension == " " else "." + extension
                    self.entries[(folder + name + suffix).lower()] = VpkEntry(
                        crc, preload, archive, offset, length)

    def read(self, name: str) -> bytes | None:
        entry = self.entries.get(name.lower())
        if entry is None:
            return None
        data = entry.preload
        if entry.length:
            if entry.archive == VPK_IN_DIRECTORY:
                source, position = self.path, self._data_start + entry.offset
            else:
                stem = self.path.name[:-len("_dir.vpk")]
                source, position = self.path.with_name(f"{stem}_{entry.archive:03d}.vpk"), entry.offset
            with source.open("rb") as stream:
                stream.seek(position)
                data += stream.read(entry.length)
        if len(data) != len(entry.preload) + entry.length:
            raise UnsupportedModel(f"Truncated VPK entry {name} in {self.path}")
        return data


def write_vpk(files: dict[str, bytes]) -> bytes:
    """A single-file version 1 VPK (data stored after the directory tree, as addon VPKs are)."""
    tree: dict[str, dict[str, list[tuple[str, bytes]]]] = {}
    for full, payload in sorted(files.items()):
        path = full.replace("\\", "/").lower()
        folder, _, filename = path.rpartition("/")
        stem, dot, extension = filename.rpartition(".")
        if not dot:
            stem, extension = filename, ""
        if not stem or "\0" in path:
            raise ValueError(f"Invalid VPK path: {full}")
        tree.setdefault(extension or " ", {}).setdefault(folder or " ", []).append((stem, payload))
    directory = bytearray()
    data = bytearray()
    for extension, folders in tree.items():
        directory += extension.encode("latin-1") + b"\0"
        for folder, entries in folders.items():
            directory += folder.encode("latin-1") + b"\0"
            for stem, payload in entries:
                directory += stem.encode("latin-1") + b"\0"
                directory += struct.pack("<IHHIIH", zlib.crc32(payload) & 0xFFFFFFFF, 0, VPK_IN_DIRECTORY,
                                         len(data), len(payload), 0xFFFF)
                data += payload
            directory += b"\0"
        directory += b"\0"
    directory += b"\0"
    return struct.pack("<III", VPK_SIGNATURE, 1, len(directory)) + bytes(directory) + bytes(data)


# --- MDL -----------------------------------------------------------------------------------

STUDIO_ID = b"IDST"
BONE_SIZE = 216
BODYPART_SIZE = 16
MODEL_SIZE = 148
MESH_SIZE = 116
TEXTURE_SIZE = 64
MAX_LODS = 8


def _cstring(data: bytes, offset: int) -> str:
    return data[offset:data.index(b"\0", offset)].decode("latin-1")


@dataclass
class MdlMesh:
    offset: int          # file offset of the mstudiomesh_t
    material: int
    num_vertices: int
    vertex_offset: int   # first vertex, counted from the model's first


@dataclass
class MdlModel:
    offset: int          # file offset of the mstudiomodel_t
    name: str
    num_vertices: int
    vertex_index: int    # byte offset of its first vertex in the VVD vertex data
    tangents_index: int  # byte offset of its first tangent in the VVD tangent data
    meshes: list[MdlMesh]


@dataclass
class Mdl:
    data: bytes
    checksum: int
    bones: list[str]
    textures: list[str]
    skin_families: list[list[int]]
    body_parts: list[tuple[str, list[MdlModel]]]


def parse_mdl(data: bytes) -> Mdl:
    if data[:4] != STUDIO_ID:
        raise UnsupportedModel("Not a studio model")
    version, checksum = struct.unpack_from("<ii", data, 4)
    if version != 49:
        raise UnsupportedModel(f"Studio model version {version}, expected 49")
    if struct.unpack_from("<i", data, 76)[0] != len(data):
        raise UnsupportedModel("Studio model length does not match the file")
    num_bones, bone_index = struct.unpack_from("<ii", data, 156)
    bones = []
    for i in range(num_bones):
        base = bone_index + i * BONE_SIZE
        bones.append(_cstring(data, base + struct.unpack_from("<i", data, base)[0]))
    num_textures, texture_index = struct.unpack_from("<ii", data, 204)
    textures = []
    for i in range(num_textures):
        base = texture_index + i * TEXTURE_SIZE
        textures.append(_cstring(data, base + struct.unpack_from("<i", data, base)[0]))
    num_skin_refs, num_families, skin_index = struct.unpack_from("<3i", data, 220)
    families = [list(struct.unpack_from(f"<{num_skin_refs}h", data, skin_index + 2 * num_skin_refs * f))
                for f in range(num_families)]
    num_body, body_index = struct.unpack_from("<ii", data, 232)
    body_parts = []
    for b in range(num_body):
        part = body_index + BODYPART_SIZE * b
        name = _cstring(data, part + struct.unpack_from("<i", data, part)[0])
        num_models, _, model_index = struct.unpack_from("<3i", data, part + 4)
        models = []
        for m in range(num_models):
            base = part + model_index + MODEL_SIZE * m
            model_name = data[base:base + 64].split(b"\0")[0].decode("latin-1")
            num_meshes, mesh_index, num_vertices, vertex_index, tangents_index = struct.unpack_from(
                "<5i", data, base + 72)
            meshes = []
            for k in range(num_meshes):
                mesh = base + mesh_index + MESH_SIZE * k
                material, _, mesh_vertices, vertex_offset = struct.unpack_from("<4i", data, mesh)
                meshes.append(MdlMesh(mesh, material, mesh_vertices, vertex_offset))
            models.append(MdlModel(base, model_name, num_vertices, vertex_index, tangents_index, meshes))
        body_parts.append((name, models))
    return Mdl(data, checksum, bones, textures, families, body_parts)


# --- VVD -----------------------------------------------------------------------------------

VVD_ID = b"IDSV"
VVD_HEADER_SIZE = 64
VVD_VERTEX_SIZE = 48
VVD_TANGENT_SIZE = 16


@dataclass(frozen=True)
class Vertex:
    weights: tuple[float, float, float]
    bones: tuple[int, int, int]
    num_bones: int
    position: tuple[float, float, float]
    normal: tuple[float, float, float]
    uv: tuple[float, float]
    tangent: tuple[float, float, float, float]

    def pack(self) -> tuple[bytes, bytes]:
        vertex = struct.pack("<3f3bB3f3f2f", *self.weights, *self.bones, self.num_bones,
                             *self.position, *self.normal, *self.uv)
        return vertex, struct.pack("<4f", *self.tangent)


@dataclass
class Vvd:
    version: int
    checksum: int
    vertices: list[bytes]   # 48 bytes each, LOD 0 order
    tangents: list[bytes]   # 16 bytes each

    def vertex(self, index: int) -> Vertex:
        values = struct.unpack("<3f3bB3f3f2f", self.vertices[index])
        tangent = struct.unpack("<4f", self.tangents[index])
        return Vertex(values[0:3], values[3:6], values[6], values[7:10], values[10:13], values[13:15], tangent)


def parse_vvd(data: bytes) -> Vvd:
    ident, version, checksum, num_lods = struct.unpack_from("<4siii", data, 0)
    if ident != VVD_ID or version != 4:
        raise UnsupportedModel("Not a version 4 VVD")
    lod_vertices = struct.unpack_from(f"<{MAX_LODS}i", data, 16)
    num_fixups, _, vertex_start, tangent_start = struct.unpack_from("<4i", data, 48)
    if num_lods != 1 or num_fixups:
        raise UnsupportedModel("Only single-LOD VVDs without fixups are handled")
    count = lod_vertices[0]
    if vertex_start != VVD_HEADER_SIZE or tangent_start != vertex_start + count * VVD_VERTEX_SIZE:
        raise UnsupportedModel("Unexpected VVD layout")
    if len(data) != tangent_start + count * VVD_TANGENT_SIZE:
        raise UnsupportedModel("Unexpected VVD size")
    vertices = [data[vertex_start + i * VVD_VERTEX_SIZE:vertex_start + (i + 1) * VVD_VERTEX_SIZE]
                for i in range(count)]
    tangents = [data[tangent_start + i * VVD_TANGENT_SIZE:tangent_start + (i + 1) * VVD_TANGENT_SIZE]
                for i in range(count)]
    return Vvd(version, checksum, vertices, tangents)


def write_vvd(vvd: Vvd) -> bytes:
    count = len(vvd.vertices)
    tangent_start = VVD_HEADER_SIZE + count * VVD_VERTEX_SIZE
    header = struct.pack(f"<4siii{MAX_LODS}i4i", VVD_ID, vvd.version, vvd.checksum, 1,
                         *([count] * MAX_LODS), 0, VVD_HEADER_SIZE, VVD_HEADER_SIZE, tangent_start)
    return header + b"".join(vvd.vertices) + b"".join(vvd.tangents)


# --- VTX -----------------------------------------------------------------------------------

VTX_HEADER = struct.Struct("<iiHHiiiiii")       # 36 bytes
VTX_BODYPART = struct.Struct("<ii")
VTX_MODEL = struct.Struct("<ii")
VTX_LOD = struct.Struct("<iif")
VTX_MESH = struct.Struct("<iiB")                # 9 bytes
VTX_STRIPGROUP = struct.Struct("<iiiiiiBii")    # 33 bytes (with topology)
VTX_STRIP = struct.Struct("<iiiihBiiii")        # 35 bytes (with topology)
VTX_VERTEX = struct.Struct("<3BBH3b")           # 9 bytes
VTX_BONE_STATE = struct.Struct("<ii")


@dataclass
class VtxStrip:
    index_offset: int
    num_indices: int
    vert_offset: int
    num_verts: int
    num_bones: int
    flags: int
    bone_states: list[tuple[int, int]]   # (hardware id, bone index)


@dataclass
class VtxStripGroup:
    vertices: list[tuple]   # (w0, w1, w2, num_bones, orig_mesh_vertex, b0, b1, b2)
    indices: list[int]
    strips: list[VtxStrip]
    flags: int


@dataclass
class VtxMesh:
    strip_groups: list[VtxStripGroup]
    flags: int


@dataclass
class VtxLod:
    meshes: list[VtxMesh]
    switch_point: float


@dataclass
class Vtx:
    version: int
    vertex_cache_size: int
    max_bones_per_strip: int
    max_bones_per_triangle: int
    max_bones_per_vertex: int
    checksum: int
    body_parts: list[list[list[VtxLod]]] = field(default_factory=list)  # body part -> model -> LODs


def parse_vtx(data: bytes) -> Vtx:
    (version, cache, per_strip, per_triangle, per_vertex, checksum, num_lods, replacements,
     num_body, body_offset) = VTX_HEADER.unpack_from(data, 0)
    if version != 7 or num_lods != 1:
        raise UnsupportedModel("Only single-LOD version 7 VTX files are handled")
    count, _ = struct.unpack_from("<ii", data, replacements)
    if count:
        raise UnsupportedModel("VTX material replacements are not handled")
    vtx = Vtx(version, cache, per_strip, per_triangle, per_vertex, checksum)
    for b in range(num_body):
        part = body_offset + VTX_BODYPART.size * b
        num_models, model_offset = VTX_BODYPART.unpack_from(data, part)
        models = []
        for m in range(num_models):
            model = part + model_offset + VTX_MODEL.size * m
            num_model_lods, lod_offset = VTX_MODEL.unpack_from(data, model)
            lods = []
            for lod_number in range(num_model_lods):
                lod = model + lod_offset + VTX_LOD.size * lod_number
                num_meshes, mesh_offset, switch_point = VTX_LOD.unpack_from(data, lod)
                meshes = []
                for k in range(num_meshes):
                    mesh = lod + mesh_offset + VTX_MESH.size * k
                    num_groups, group_offset, mesh_flags = VTX_MESH.unpack_from(data, mesh)
                    groups = []
                    for g in range(num_groups):
                        group = mesh + group_offset + VTX_STRIPGROUP.size * g
                        (num_verts, vert_offset, num_indices, index_offset, num_strips, strip_offset,
                         group_flags, num_topology, _) = VTX_STRIPGROUP.unpack_from(data, group)
                        if num_topology:
                            raise UnsupportedModel("VTX topology data is not handled")
                        vertices = [VTX_VERTEX.unpack_from(data, group + vert_offset + VTX_VERTEX.size * i)
                                    for i in range(num_verts)]
                        indices = list(struct.unpack_from(f"<{num_indices}H", data, group + index_offset))
                        strips = []
                        for s in range(num_strips):
                            strip = group + strip_offset + VTX_STRIP.size * s
                            (s_num_indices, s_index_offset, s_num_verts, s_vert_offset, s_bones, s_flags,
                             num_states, state_offset, s_topology, _) = VTX_STRIP.unpack_from(data, strip)
                            if s_topology:
                                raise UnsupportedModel("VTX topology data is not handled")
                            states = [VTX_BONE_STATE.unpack_from(data, strip + state_offset + VTX_BONE_STATE.size * i)
                                      for i in range(num_states)]
                            strips.append(VtxStrip(s_index_offset, s_num_indices, s_vert_offset, s_num_verts,
                                                   s_bones, s_flags, states))
                        groups.append(VtxStripGroup(vertices, indices, strips, group_flags))
                    meshes.append(VtxMesh(groups, mesh_flags))
                lods.append(VtxLod(meshes, switch_point))
            models.append(lods)
        vtx.body_parts.append(models)
    return vtx


def add_to_mesh(mdl_data: bytes, vvd: Vvd, vtx: Vtx, body: int, model: int, mesh: int,
                vertices: list[Vertex], triangles: list[tuple[int, int, int]],
                checksum: int) -> tuple[bytes, bytes, bytes]:
    """Append vertices and triangles (indices into `vertices`) to one mesh and return the new
    .mdl, .vvd and .vtx. The mesh keeps its material, so skins swap the new faces with it. Every
    bone a new vertex uses must already be in that mesh's strip, and the MDL keeps its size: only
    vertex counts, offsets and the checksum change."""
    mdl = parse_mdl(mdl_data)
    target_model = mdl.body_parts[body][1][model]
    target_mesh = target_model.meshes[mesh]
    added = len(vertices)
    group_list = vtx.body_parts[body][model][0].meshes[mesh].strip_groups
    if len(group_list) != 1 or len(group_list[0].strips) != 1:
        raise UnsupportedModel("Only a mesh with one strip group and one strip is handled")
    group = group_list[0]
    strip = group.strips[0]
    if strip.index_offset or strip.vert_offset or strip.num_verts != len(group.vertices) \
            or strip.num_indices != len(group.indices) or not strip.flags & 1:
        raise UnsupportedModel("Only a single triangle-list strip is handled")
    if target_mesh.num_vertices + added > 0xFFFF or len(group.vertices) + added > 0xFFFF:
        raise UnsupportedModel("Too many vertices for one mesh")
    hardware = {bone: hw for hw, bone in strip.bone_states}

    # VVD: the new vertices go right after the mesh's last one.
    insert_at = target_model.vertex_index // VVD_VERTEX_SIZE + target_mesh.vertex_offset + target_mesh.num_vertices
    packed = [vertex.pack() for vertex in vertices]
    vvd = Vvd(vvd.version, checksum,
              vvd.vertices[:insert_at] + [p[0] for p in packed] + vvd.vertices[insert_at:],
              vvd.tangents[:insert_at] + [p[1] for p in packed] + vvd.tangents[insert_at:])

    # VTX: extend the strip group's vertex and index lists.
    first_new = len(group.vertices)
    for i, vertex in enumerate(vertices):
        ids = []
        for k in range(vertex.num_bones):
            if vertex.bones[k] not in hardware:
                raise UnsupportedModel(f"Bone {vertex.bones[k]} is not in the mesh's strip")
            ids.append(hardware[vertex.bones[k]])
        ids += [0] * (3 - len(ids))
        group.vertices.append((0, 1, 2, vertex.num_bones, target_mesh.num_vertices + i, *ids))
    for triangle in triangles:
        if any(not 0 <= corner < added for corner in triangle):
            raise ValueError("Triangle corner out of range")
        group.indices.extend(first_new + corner for corner in triangle)
    strip.num_verts = len(group.vertices)
    strip.num_indices = len(group.indices)
    vtx.checksum = checksum

    # MDL: counts and offsets in place.
    out = bytearray(mdl_data)
    struct.pack_into("<i", out, 8, checksum)
    struct.pack_into("<i", out, target_mesh.offset + 8, target_mesh.num_vertices + added)
    lod_counts = struct.unpack_from(f"<{MAX_LODS}i", out, target_mesh.offset + 52)
    struct.pack_into(f"<{MAX_LODS}i", out, target_mesh.offset + 52, *(count + added for count in lod_counts))
    for later in target_model.meshes[mesh + 1:]:
        struct.pack_into("<i", out, later.offset + 12, later.vertex_offset + added)
    struct.pack_into("<i", out, target_model.offset + 80, target_model.num_vertices + added)
    model_end = target_model.vertex_index + target_model.num_vertices * VVD_VERTEX_SIZE
    for _, models in mdl.body_parts:
        for other in models:
            if other is not target_model and other.vertex_index >= model_end:
                struct.pack_into("<ii", out, other.offset + 84,
                                 other.vertex_index + added * VVD_VERTEX_SIZE,
                                 other.tangents_index + added * VVD_TANGENT_SIZE)
    return bytes(out), write_vvd(vvd), write_vtx(vtx)


def add_mesh(mdl_data: bytes, vvd: Vvd, vtx: Vtx, body: int, model: int,
             vertices: list[Vertex], triangles: list[tuple[int, int, int]],
             family_textures: list[str], checksum: int) -> tuple[bytes, bytes, bytes]:
    """Add a mesh with a material of its own to one model and return the new .mdl, .vvd and
    .vtx. `family_textures` names the new material for each skin family (full material paths,
    which the empty material folder every model carries resolves). The model's mesh array, the
    texture array and the skin table move to the end of the .mdl; their old copies stay in place
    unreferenced, so no other offset in the file changes."""
    mdl = parse_mdl(mdl_data)
    target_model = mdl.body_parts[body][1][model]
    added = len(vertices)
    if len(family_textures) != len(mdl.skin_families):
        raise ValueError("One texture per skin family is needed")
    if not added or added > 0xFFFF or not triangles:
        raise UnsupportedModel("The new mesh must have between 1 and 65535 vertices and a triangle")
    if any(not 0 <= corner < added for triangle in triangles for corner in triangle):
        raise ValueError("Triangle corner out of range")
    lods = vtx.body_parts[body][model]
    if len(lods) != 1 or len(lods[0].meshes) != len(target_model.meshes):
        raise UnsupportedModel("The VTX model does not match the MDL model")
    for mesh in target_model.meshes:
        if struct.unpack_from("<i", mdl_data, mesh.offset + 16)[0]:
            raise UnsupportedModel("Meshes with flexes are not handled")
    cd_count, cd_index = struct.unpack_from("<ii", mdl_data, 212)
    cd_offsets = [struct.unpack_from("<i", mdl_data, cd_index + 4 * i)[0] for i in range(cd_count)]
    needs_empty_folder = "" not in [_cstring(mdl_data, offset) for offset in cd_offsets]

    # VVD: the new mesh's vertices follow the model's last vertex.
    insert_at = target_model.vertex_index // VVD_VERTEX_SIZE + target_model.num_vertices
    packed = [vertex.pack() for vertex in vertices]
    vvd = Vvd(vvd.version, checksum,
              vvd.vertices[:insert_at] + [p[0] for p in packed] + vvd.vertices[insert_at:],
              vvd.tangents[:insert_at] + [p[1] for p in packed] + vvd.tangents[insert_at:])

    # VTX: one strip group with one triangle-list strip; its bone table lists the bones used.
    template = lods[0].meshes[0].strip_groups[0]
    hardware: dict[int, int] = {}
    group_vertices = []
    for i, vertex in enumerate(vertices):
        ids = [hardware.setdefault(vertex.bones[k], len(hardware)) for k in range(vertex.num_bones)]
        group_vertices.append((0, 1, 2, vertex.num_bones, i, *(ids + [0] * (3 - len(ids)))))
    if len(hardware) > vtx.max_bones_per_strip:
        raise UnsupportedModel("The new mesh uses more bones than one strip may")
    indices = [corner for triangle in triangles for corner in triangle]
    # a strip's bone count is the most bones any of its vertices blends, as studiomdl writes it
    strip = VtxStrip(0, len(indices), 0, len(group_vertices), max(v.num_bones for v in vertices), 1,
                     [(hw, bone) for bone, hw in hardware.items()])
    lods[0].meshes.append(VtxMesh([VtxStripGroup(group_vertices, indices, [strip], template.flags)], 0))
    vtx.checksum = checksum

    # MDL: append the moved arrays and the new names, then point the header and model at them.
    out = bytearray(mdl_data)

    def align() -> None:
        out.extend(b"\0" * (-len(out) % 4))

    align()
    names_at = []
    for name in family_textures:
        names_at.append(len(out))
        out.extend(name.encode("latin-1") + b"\0")
    if needs_empty_folder:
        # full material paths resolve through an empty material folder: add one to the list
        empty_at = len(out)
        out.append(0)
        align()
        new_cd_index = len(out)
        out.extend(struct.pack(f"<{cd_count + 1}i", *cd_offsets, empty_at))
        struct.pack_into("<ii", out, 212, cd_count + 1, new_cd_index)
    align()
    num_textures, texture_index = struct.unpack_from("<ii", mdl_data, 204)
    new_texture_index = len(out)
    for i in range(num_textures):
        old = texture_index + TEXTURE_SIZE * i
        record = bytearray(mdl_data[old:old + TEXTURE_SIZE])
        name_at = old + struct.unpack_from("<i", record, 0)[0]
        struct.pack_into("<i", record, 0, name_at - (new_texture_index + TEXTURE_SIZE * i))
        out.extend(record)
    texture_ids = []
    for name_at in names_at:
        record = bytearray(TEXTURE_SIZE)
        here = len(out)
        struct.pack_into("<i", record, 0, name_at - here)
        texture_ids.append(num_textures + len(texture_ids))
        out.extend(record)
    num_refs, num_families, _ = struct.unpack_from("<3i", mdl_data, 220)
    new_skin_index = len(out)
    for family, texture in zip(mdl.skin_families, texture_ids):
        out.extend(struct.pack(f"<{num_refs + 1}h", *family, texture))
    align()
    new_mesh_index = len(out)
    mesh_ids = [struct.unpack_from("<i", mdl_data, m.offset + 32)[0]
                for _, models in mdl.body_parts for other in models for m in other.meshes]
    for k, mesh in enumerate(target_model.meshes):
        record = bytearray(mdl_data[mesh.offset:mesh.offset + MESH_SIZE])
        struct.pack_into("<i", record, 4, target_model.offset - (new_mesh_index + MESH_SIZE * k))
        out.extend(record)
    record = bytearray(MESH_SIZE)
    here = len(out)
    struct.pack_into("<9i", record, 0, num_refs, target_model.offset - here, added,
                     target_model.num_vertices, 0, 0, 0, 0, max(mesh_ids, default=-1) + 1)
    struct.pack_into(f"<{MAX_LODS}i", record, 52, *([added] * MAX_LODS))
    out.extend(record)

    struct.pack_into("<i", out, 8, checksum)
    struct.pack_into("<ii", out, 204, num_textures + len(texture_ids), new_texture_index)
    struct.pack_into("<3i", out, 220, num_refs + 1, num_families, new_skin_index)
    struct.pack_into("<iii", out, target_model.offset + 72, len(target_model.meshes) + 1,
                     new_mesh_index - target_model.offset, target_model.num_vertices + added)
    model_end = target_model.vertex_index + target_model.num_vertices * VVD_VERTEX_SIZE
    for _, models in mdl.body_parts:
        for other in models:
            if other is not target_model and other.vertex_index >= model_end:
                struct.pack_into("<ii", out, other.offset + 84,
                                 other.vertex_index + added * VVD_VERTEX_SIZE,
                                 other.tangents_index + added * VVD_TANGENT_SIZE)
    struct.pack_into("<i", out, 76, len(out))
    return bytes(out), write_vvd(vvd), write_vtx(vtx)


def write_vtx(vtx: Vtx) -> bytes:
    """Lay the file out as studiomdl does: headers by level, then all strips, vertices, indices,
    bone state changes, the (empty) material replacement list and the topology end marker."""
    models = [(b, m) for b, part in enumerate(vtx.body_parts) for m in range(len(part))]
    lods = [(b, m, l) for b, m in models for l in range(len(vtx.body_parts[b][m]))]
    meshes = [(b, m, l, k) for b, m, l in lods for k in range(len(vtx.body_parts[b][m][l].meshes))]
    groups = [(b, m, l, k, g) for b, m, l, k in meshes
              for g in range(len(vtx.body_parts[b][m][l].meshes[k].strip_groups))]

    def group_of(key):
        b, m, l, k, g = key
        return vtx.body_parts[b][m][l].meshes[k].strip_groups[g]

    position = VTX_HEADER.size
    body_at = position
    position += VTX_BODYPART.size * len(vtx.body_parts)
    model_at = {}
    for b, part in enumerate(vtx.body_parts):
        model_at[b] = position
        position += VTX_MODEL.size * len(part)
    lod_at = {}
    for b, m in models:
        lod_at[(b, m)] = position
        position += VTX_LOD.size * len(vtx.body_parts[b][m])
    mesh_at = {}
    for b, m, l in lods:
        mesh_at[(b, m, l)] = position
        position += VTX_MESH.size * len(vtx.body_parts[b][m][l].meshes)
    group_at = {}
    for b, m, l, k in meshes:
        group_at[(b, m, l, k)] = position
        position += VTX_STRIPGROUP.size * len(vtx.body_parts[b][m][l].meshes[k].strip_groups)
    strip_at = {}
    for key in groups:
        strip_at[key] = position
        position += VTX_STRIP.size * len(group_of(key).strips)
    vert_at = {}
    for key in groups:
        vert_at[key] = position
        position += VTX_VERTEX.size * len(group_of(key).vertices)
    index_at = {}
    for key in groups:
        index_at[key] = position
        position += 2 * len(group_of(key).indices)
    state_at = {}
    for key in groups:
        for s, strip in enumerate(group_of(key).strips):
            state_at[key + (s,)] = position
            position += VTX_BONE_STATE.size * len(strip.bone_states)
    replacements_at = position
    position += 8
    end = position

    out = bytearray(end)
    VTX_HEADER.pack_into(out, 0, vtx.version, vtx.vertex_cache_size, vtx.max_bones_per_strip,
                         vtx.max_bones_per_triangle, vtx.max_bones_per_vertex, vtx.checksum, 1,
                         replacements_at, len(vtx.body_parts), body_at)
    for b, part in enumerate(vtx.body_parts):
        at = body_at + VTX_BODYPART.size * b
        VTX_BODYPART.pack_into(out, at, len(part), model_at[b] - at)
        for m, model_lods in enumerate(part):
            at = model_at[b] + VTX_MODEL.size * m
            VTX_MODEL.pack_into(out, at, len(model_lods), (lod_at[(b, m)] - at) if model_lods else 0)
            for l, lod in enumerate(model_lods):
                at = lod_at[(b, m)] + VTX_LOD.size * l
                VTX_LOD.pack_into(out, at, len(lod.meshes), mesh_at[(b, m, l)] - at, lod.switch_point)
                for k, mesh in enumerate(lod.meshes):
                    at = mesh_at[(b, m, l)] + VTX_MESH.size * k
                    VTX_MESH.pack_into(out, at, len(mesh.strip_groups), group_at[(b, m, l, k)] - at, mesh.flags)
                    for g, group in enumerate(mesh.strip_groups):
                        key = (b, m, l, k, g)
                        at = group_at[(b, m, l, k)] + VTX_STRIPGROUP.size * g
                        VTX_STRIPGROUP.pack_into(out, at, len(group.vertices), vert_at[key] - at,
                                                 len(group.indices), index_at[key] - at,
                                                 len(group.strips), strip_at[key] - at, group.flags,
                                                 0, end - at)
                        for s, strip in enumerate(group.strips):
                            s_at = strip_at[key] + VTX_STRIP.size * s
                            VTX_STRIP.pack_into(out, s_at, strip.num_indices, strip.index_offset,
                                                strip.num_verts, strip.vert_offset, strip.num_bones,
                                                strip.flags, len(strip.bone_states),
                                                state_at[key + (s,)] - s_at, 0, 0)
                            for i, state in enumerate(strip.bone_states):
                                VTX_BONE_STATE.pack_into(out, state_at[key + (s,)] + VTX_BONE_STATE.size * i, *state)
                        for i, vertex in enumerate(group.vertices):
                            VTX_VERTEX.pack_into(out, vert_at[key] + VTX_VERTEX.size * i, *vertex)
                        struct.pack_into(f"<{len(group.indices)}H", out, index_at[key], *group.indices)
    return bytes(out)
