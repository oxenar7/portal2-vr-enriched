"""Build a first-person portal gun with its underside from the game's own model files.

The stock first-person model (v_portalgun) is only the half of the gun a flat screen shows. In VR
the player turns the gun over, so the launcher closes it on the player's PC: the world model
(w_portalgun) carries the whole shape, and a recipe of our own numbers says which of its triangles
fill the open side, where to move them so they sit just beneath the first-person model's skin,
which open rims get a strip down to the fill, and which bones' faces also get a face turned inward
(the engine never draws a face from behind, so without them any gap left between the shell and the
fill would show the world through the gun). No Valve geometry or texture is stored here: the
builder reads both models from the game's VPKs, checks them by hash and writes the new model.

Pure Python (the frozen launcher has no numpy); only +, -, *, / are used on floats, so every PC
produces the same bytes, which the recipe's output hashes confirm.
"""
from __future__ import annotations

from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import sys

try:
    from . import source_model as sm
except ImportError:  # run as python -m tools.full_gun from the repository
    from tools import source_model as sm


# Bundled with the launcher's other assets (PyInstaller unpacks them under _MEIPASS).
RECIPE_DIR = Path(getattr(sys, "_MEIPASS", Path(__file__).resolve().parent.parent)) / "tools/assets/full_gun"
CHECKSUM_TAG = 0x4C4C5546  # "FULL"; the mod tells the generated gun apart by checksum ^ tag
MODEL_DIR = "models/weapons/"
OUTPUT_SUFFIXES = (".mdl", ".vvd", ".vtx", ".dx90.vtx")


class GunSourceMissing(RuntimeError):
    pass


def tagged_checksum(checksum: int) -> int:
    value = (checksum & 0xFFFFFFFF) ^ CHECKSUM_TAG
    return value - (1 << 32) if value & 0x80000000 else value


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


# --- sources ---------------------------------------------------------------------------------

class GameFiles:
    """Every VPK and loose file in the game's content folders, searched for a file with a known
    hash, so a mounted replacement (an HD pack, a mod) never becomes the builder's input."""

    def __init__(self, game_root: Path):
        self.root = Path(game_root)
        self.folders = sorted(p for p in self.root.iterdir() if p.is_dir()) if self.root.is_dir() else []
        self._vpks: list[sm.Vpk] | None = None

    def _archives(self) -> list[sm.Vpk]:
        if self._vpks is None:
            self._vpks = []
            for folder in self.folders:
                for path in sorted(folder.glob("pak*_dir.vpk")):
                    try:
                        self._vpks.append(sm.Vpk(path))
                    except (OSError, sm.UnsupportedModel):
                        continue
        return self._vpks

    def find(self, names: tuple[str, ...], digest: str) -> bytes:
        for name in names:
            for folder in self.folders:
                loose = folder / name
                if loose.is_file():
                    data = loose.read_bytes()
                    if sha256(data) == digest:
                        return data
            for vpk in self._archives():
                if name.lower() in vpk.entries:
                    data = vpk.read(name)
                    if data is not None and sha256(data) == digest:
                        return data
        raise GunSourceMissing(f"{names[0]} with the expected content was not found")


# --- recipe ----------------------------------------------------------------------------------

@dataclass(frozen=True)
class Recipe:
    name: str
    sources: dict          # role -> {"names": [...], "sha256": "..."}
    scale: float
    rotation: list         # 3x3, world model -> first-person model
    translation: list
    fill_triangles: list   # indices into the world model's triangle list
    fill_offsets: dict     # world vertex -> [dx, dy, dz] added after the fit
    bone_source: dict      # world vertex -> first-person vertex whose bone weights it takes
    rim_edges: list        # [a, b] first-person vertices, wound as their own triangle
    rim_offsets: dict      # first-person vertex -> [dx, dy, dz] to where its strip ends
    textures: list         # material per skin family for the new mesh
    outputs: dict          # suffix -> sha256 of the built file
    both_sides_bones: list = ()  # first-person faces on these bones also get a face turned inward
    fill_both_sides: bool = False


def load_recipe(path: Path) -> Recipe:
    raw = json.loads(Path(path).read_text(encoding="utf-8"))
    return Recipe(raw["name"], raw["sources"], raw["scale"], raw["rotation"], raw["translation"],
                  raw["fill_triangles"], {int(k): v for k, v in raw["fill_offsets"].items()},
                  {int(k): v for k, v in raw["bone_source"].items()}, raw["rim_edges"],
                  {int(k): v for k, v in raw["rim_offsets"].items()}, raw["textures"], raw.get("outputs", {}),
                  list(raw.get("both_sides_bones", [])), bool(raw.get("fill_both_sides", False)))


def recipes() -> list[Path]:
    return sorted(RECIPE_DIR.glob("*.json")) if RECIPE_DIR.is_dir() else []


# --- geometry --------------------------------------------------------------------------------

def triangles(mdl: sm.Mdl, vtx: sm.Vtx) -> list[tuple[int, int, int]]:
    """All LOD 0 triangles in file order, as VVD vertex indices."""
    out = []
    for b, (_, models) in enumerate(mdl.body_parts):
        for m, model in enumerate(models):
            lods = vtx.body_parts[b][m]
            if not lods:
                continue
            for k, mesh in enumerate(model.meshes):
                first = model.vertex_index // sm.VVD_VERTEX_SIZE + mesh.vertex_offset
                for group in lods[0].meshes[k].strip_groups:
                    ids = [v[4] for v in group.vertices]
                    for i in range(0, len(group.indices) - 2, 3):
                        out.append(tuple(first + ids[group.indices[i + c]] for c in range(3)))
    return out


def mesh_triangles(mdl: sm.Mdl, vtx: sm.Vtx, body: int, model: int, mesh: int) -> list[tuple[int, int, int]]:
    """One mesh's LOD 0 triangles in file order, as VVD vertex indices."""
    target = mdl.body_parts[body][1][model]
    first = target.vertex_index // sm.VVD_VERTEX_SIZE + target.meshes[mesh].vertex_offset
    out = []
    for group in vtx.body_parts[body][model][0].meshes[mesh].strip_groups:
        ids = [v[4] for v in group.vertices]
        for i in range(0, len(group.indices) - 2, 3):
            out.append(tuple(first + ids[group.indices[i + c]] for c in range(3)))
    return out


def _flipped(vertex: sm.Vertex) -> sm.Vertex:
    """The same vertex facing the other way (negation is exact, so every PC gets the same bytes)."""
    return sm.Vertex(vertex.weights, vertex.bones, vertex.num_bones, vertex.position,
                     tuple(-c for c in vertex.normal), vertex.uv, (*(-c for c in vertex.tangent[:3]), vertex.tangent[3]))


def _rotate(r: list, v) -> tuple[float, float, float]:
    return (r[0][0] * v[0] + r[0][1] * v[1] + r[0][2] * v[2],
            r[1][0] * v[0] + r[1][1] * v[1] + r[1][2] * v[2],
            r[2][0] * v[0] + r[2][1] * v[1] + r[2][2] * v[2])


def build(recipe: Recipe, files: GameFiles) -> dict[str, bytes]:
    """Return {suffix: bytes} for the new first-person model."""
    data = {role: files.find(tuple(MODEL_DIR + n for n in spec["names"]), spec["sha256"])
            for role, spec in recipe.sources.items()}
    v_mdl, v_vvd, v_vtx = sm.parse_mdl(data["v_mdl"]), sm.parse_vvd(data["v_vvd"]), sm.parse_vtx(data["v_vtx"])
    w_mdl, w_vvd, w_vtx = sm.parse_mdl(data["w_mdl"]), sm.parse_vvd(data["w_vvd"]), sm.parse_vtx(data["w_vtx"])
    checksum = tagged_checksum(v_mdl.checksum)

    # Rim strips first: they extend the first-person gun's own mesh and keep its material.
    rim_vertices: list[sm.Vertex] = []
    rim_triangles: list[tuple[int, int, int]] = []
    slot: dict[tuple[int, bool], int] = {}

    def rim_vertex(v: int, end: bool, flip: bool) -> int:
        key = (v * 2 + end, flip)
        if key not in slot:
            src = v_vvd.vertex(v)
            pos = src.position
            if end:
                d = recipe.rim_offsets[v]
                pos = (pos[0] + d[0], pos[1] + d[1], pos[2] + d[2])
            vertex = sm.Vertex(src.weights, src.bones, src.num_bones, pos, src.normal, src.uv, src.tangent)
            slot[key] = len(rim_vertices)
            rim_vertices.append(_flipped(vertex) if flip else vertex)
        return slot[key]

    for a, b in recipe.rim_edges:
        for flip in (False, True):
            a0, b0 = rim_vertex(a, False, flip), rim_vertex(b, False, flip)
            a1, b1 = rim_vertex(a, True, flip), rim_vertex(b, True, flip)
            quad = [(b0, a0, a1), (b0, a1, b1)]
            rim_triangles += [(t[0], t[2], t[1]) for t in quad] if flip else quad
    mesh_body, mesh_model, mesh_index = 0, 0, 0
    # The shell's inside: the gun body's faces once more, turned inward. The engine never draws a
    # face from behind, so wherever the fill leaves a gap the player would look through the gun;
    # with these the gap shows the gun's own surface instead.
    if recipe.both_sides_bones:
        inward = {i for i, bone in enumerate(v_mdl.bones) if bone in set(recipe.both_sides_bones)}
        for a, b, c in mesh_triangles(v_mdl, v_vtx, mesh_body, mesh_model, mesh_index):
            if any(v_vvd.vertex(v).bones[k] in inward for v in (a, b, c) for k in range(v_vvd.vertex(v).num_bones)):
                rim_triangles.append((rim_vertex(a, False, True), rim_vertex(c, False, True), rim_vertex(b, False, True)))
    mdl_bytes, vvd_bytes, vtx_bytes = data["v_mdl"], v_vvd, v_vtx
    if rim_triangles:
        mdl_bytes, vvd_out, vtx_out = sm.add_to_mesh(mdl_bytes, v_vvd, v_vtx, mesh_body, mesh_model, mesh_index,
                                                     rim_vertices, rim_triangles, checksum)
        vvd_bytes, vtx_bytes = sm.parse_vvd(vvd_out), sm.parse_vtx(vtx_out)

    # The fill: world-model triangles moved onto the first-person model, with the world material.
    world_tris = triangles(w_mdl, w_vtx)
    used = sorted({v for t in recipe.fill_triangles for v in world_tris[t]})
    local = {v: i for i, v in enumerate(used)}
    r, s, t0 = recipe.rotation, recipe.scale, recipe.translation
    fill_vertices = []
    for v in used:
        src = w_vvd.vertex(v)
        p = _rotate(r, src.position)
        d = recipe.fill_offsets.get(v, (0.0, 0.0, 0.0))
        pos = (s * p[0] + t0[0] + d[0], s * p[1] + t0[1] + d[1], s * p[2] + t0[2] + d[2])
        bones = v_vvd.vertex(recipe.bone_source[v])
        tangent = (*_rotate(r, src.tangent[:3]), src.tangent[3])
        fill_vertices.append(sm.Vertex(bones.weights, bones.bones, bones.num_bones, pos,
                                       _rotate(r, src.normal), src.uv, tangent))
    fill_tris = [tuple(local[v] for v in world_tris[t]) for t in recipe.fill_triangles]
    if recipe.fill_both_sides:  # seen through a gap from inside the gun, the fill is still there
        count = len(fill_vertices)
        fill_vertices += [_flipped(vertex) for vertex in fill_vertices]
        fill_tris += [(a + count, c + count, b + count) for a, b, c in fill_tris]
    mdl_out, vvd_out, vtx_out = sm.add_mesh(mdl_bytes, vvd_bytes, vtx_bytes, mesh_body, mesh_model,
                                            fill_vertices, fill_tris, recipe.textures, checksum)
    return {".mdl": mdl_out, ".vvd": vvd_out, ".vtx": vtx_out, ".dx90.vtx": vtx_out}


def build_checked(recipe: Recipe, files: GameFiles) -> dict[str, bytes]:
    built = build(recipe, files)
    for suffix, digest in recipe.outputs.items():
        if sha256(built[suffix]) != digest:
            raise RuntimeError(f"The built gun ({suffix}) differs from the recipe's; it is not installed")
    return built


def build_for_game(game_root: Path) -> tuple[Recipe, dict[str, bytes]] | None:
    """The first recipe whose source files the game has, built; None when none matches."""
    files = GameFiles(game_root)
    for path in recipes():
        recipe = load_recipe(path)
        try:
            return recipe, build_checked(recipe, files)
        except GunSourceMissing:
            continue
    return None


if __name__ == "__main__":
    root, out = Path(sys.argv[1]), Path(sys.argv[2])
    result = build_for_game(root)
    if result is None:
        sys.exit("No recipe matches this game's gun")
    recipe, built = result
    out.mkdir(parents=True, exist_ok=True)
    for suffix, payload in built.items():
        (out / ("v_portalgun" + suffix)).write_bytes(payload)
        print(recipe.name, suffix, len(payload), sha256(payload)[:12])
