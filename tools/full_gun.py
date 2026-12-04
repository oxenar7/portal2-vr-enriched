"""Build a first-person portal gun closed on every side from the game's own model file.

The stock first-person model (v_portalgun) is only the half of the gun a flat screen shows. In VR
the player turns the gun over, so the launcher closes it on the player's PC. A recipe of our own
numbers adds pieces we built for it, all in the first-person gun's own material so its skins and
texture stay the same:
  - a rounded body under the bulb with a seam and a bent handle behind it, a housing under the
    neck, the two lower wires led into the body;
  - the missing lower sectors of the barrel rings, as turned copies of their own upper sectors;
  - the missing left half of the white front cover, as a mirror copy of the right half, with a
    narrow keel between them, lips on the open front edges and a dark wall inside the opening;
  - for stock faces the player would see from behind, a copy facing the other way, because the
    engine never draws a face from behind and would show the world through the gun; the copies
    of the bulb shell sit a little inside it and a strip closes its open edge, so it has a
    thickness.
No Valve geometry or texture is stored here: copies, turns and mirrors refer to stock vertices by
index, and the builder reads the model from the game's VPKs, checks it by hash and writes the new
model.

Pure Python (the frozen launcher has no numpy). Floats are copied, negated, packed or put through
a fixed sequence of IEEE multiply-adds and one square root, so every PC produces the same bytes,
which the recipe's output hashes confirm.
"""
from __future__ import annotations

from dataclasses import dataclass
import hashlib
import json
import math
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
    twins: list            # stock mesh-0 triangles (file order) that get a copy facing the other way
    parts: dict            # our own pieces, see part_vertices
    outputs: dict          # suffix -> sha256 of the built file
    twin_uvs: dict = None  # stock vertex -> [u, v, tx, ty, tz, tw] for its twin copy (plain inner side)
    hidden: list = None    # stock mesh-0 triangles (file order) dropped because a part face replaces them
    shell: dict = None     # {"depth": d, "directions": {stock vertex: [x, y, z]}}: their twins sit d inside


def load_recipe(path: Path) -> Recipe:
    raw = json.loads(Path(path).read_text(encoding="utf-8"))
    return Recipe(raw["name"], raw["sources"], raw["twins"], raw["parts"], raw.get("outputs", {}),
                  raw.get("twin_uvs", {}), raw.get("hidden", []), raw.get("shell"))


def recipes() -> list[Path]:
    return sorted(RECIPE_DIR.glob("*.json")) if RECIPE_DIR.is_dir() else []


# --- geometry --------------------------------------------------------------------------------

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
    """The same vertex seen from the other side: the normal turns round, the texture directions
    stay, so the tangent keeps its direction and its handedness flips (negation is exact)."""
    return sm.Vertex(vertex.weights, vertex.bones, vertex.num_bones, vertex.position,
                     tuple(-c for c in vertex.normal), vertex.uv, (*vertex.tangent[:3], -vertex.tangent[3]))


def _skin(spec: list, bones: list[str]) -> tuple[tuple, tuple, int]:
    """[[bone name, weight], ...] (at most 3) as the VVD's weights, bone indices and count."""
    if not 1 <= len(spec) <= 3:
        raise ValueError("A vertex needs one to three bones")
    weights = [float(w) for _, w in spec] + [0.0] * (3 - len(spec))
    indices = [bones.index(name) for name, _ in spec] + [0] * (3 - len(spec))
    return tuple(weights), tuple(indices), len(spec)


def _mul(matrix: list, v) -> tuple[float, float, float]:
    return tuple(matrix[r][0] * v[0] + matrix[r][1] * v[1] + matrix[r][2] * v[2] for r in range(3))


def _moved(vertex: sm.Vertex, transform: dict) -> sm.Vertex:
    """A stock vertex turned (rotation) or mirrored (reflection) by a recipe transform."""
    m, offset = transform["matrix"], transform["offset"]
    p = _mul(m, vertex.position)
    w = -vertex.tangent[3] if transform.get("mirror") else vertex.tangent[3]
    return sm.Vertex(vertex.weights, vertex.bones, vertex.num_bones, tuple(p[k] + offset[k] for k in range(3)),
                     _mul(m, vertex.normal), vertex.uv, (*_mul(m, vertex.tangent[:3]), w))


def _inset(position, transform: dict, amount: float) -> tuple[float, float, float]:
    """Move a point toward the transform's axis line by `amount`."""
    point, axis = transform["point"], transform["axis"]
    q = [position[k] - point[k] for k in range(3)]
    along = q[0] * axis[0] + q[1] * axis[1] + q[2] * axis[2]
    radial = [q[k] - axis[k] * along for k in range(3)]
    length = math.sqrt(radial[0] * radial[0] + radial[1] * radial[1] + radial[2] * radial[2])
    return tuple(position[k] - radial[k] * (amount / length) for k in range(3))


class Sinker:
    """Points moved into a shell: a stock vertex goes `depth` against the recipe's direction for
    it (shell["directions"], a smoothed outward normal; corners the model splits at one position
    share it)."""

    def __init__(self, directions: dict | None):
        self.directions = directions or {}

    def point(self, vertex: sm.Vertex, index: int, depth: float) -> tuple[float, float, float]:
        d = self.directions[str(index)]
        p = vertex.position
        return (p[0] - d[0] * depth, p[1] - d[1] * depth, p[2] - d[2] * depth)


def part_vertices(recipe: Recipe, mdl: sm.Mdl, vvd: sm.Vvd, sinker: Sinker | None = None) -> list[sm.Vertex]:
    """The recipe's part vertices. parts holds lists by vertex (positions, normals, uvs, tangents,
    skins) and, for vertices taken from the stock model, maps by vertex: copies {i: stock vertex},
    turned {i: [stock vertex, transform, stock vertex whose exact position to take or -1]},
    mirrored {i: [stock vertex, transform, inset toward the axis]}, sunk {i: [stock vertex, depth]}
    (see Sinker); flipped lists vertices seen from the other side. A taken vertex keeps the stock
    values its lists leave empty (None)."""
    parts = recipe.parts
    sinker = sinker or Sinker((recipe.shell or {}).get("directions"))
    copies = {int(k): v for k, v in parts.get("copies", {}).items()}
    sunk = {int(k): v for k, v in parts.get("sunk", {}).items()}
    turned = {int(k): v for k, v in parts.get("turned", {}).items()}
    mirrored = {int(k): v for k, v in parts.get("mirrored", {}).items()}
    flipped = set(parts.get("flipped", []))
    transforms = parts.get("transforms", [])
    out = []
    for i, pos in enumerate(parts["positions"]):
        if i in copies:
            base = vvd.vertex(copies[i])
        elif i in sunk:
            source, depth = sunk[i]
            base = vvd.vertex(source)
            base = sm.Vertex(base.weights, base.bones, base.num_bones, sinker.point(base, source, depth),
                             base.normal, base.uv, base.tangent)
        elif i in turned:
            source, t, at = turned[i]
            base = _moved(vvd.vertex(source), transforms[t])
            if at >= 0:
                base = sm.Vertex(base.weights, base.bones, base.num_bones, vvd.vertex(at).position,
                                 base.normal, base.uv, base.tangent)
        elif i in mirrored:
            source, t, amount = mirrored[i]
            base = _moved(vvd.vertex(source), transforms[t])
            if amount:
                base = sm.Vertex(base.weights, base.bones, base.num_bones, _inset(base.position, transforms[t], amount),
                                 base.normal, base.uv, base.tangent)
        else:
            weights, indices, count = _skin(parts["skins"][i], mdl.bones)
            out.append(sm.Vertex(weights, indices, count, tuple(pos), tuple(parts["normals"][i]),
                                 tuple(parts["uvs"][i]), tuple(parts["tangents"][i])))
            continue
        if i in flipped:
            base = _flipped(base)
        normal, uv, tangent = parts["normals"][i], parts["uvs"][i], parts["tangents"][i]
        out.append(sm.Vertex(base.weights, base.bones, base.num_bones, base.position,
                             tuple(normal) if normal is not None else base.normal,
                             tuple(uv) if uv is not None else base.uv,
                             tuple(tangent) if tangent is not None else base.tangent))
    return out


def build(recipe: Recipe, files: GameFiles) -> dict[str, bytes]:
    """Return {suffix: bytes} for the new first-person model."""
    data = {role: files.find(tuple(MODEL_DIR + n for n in spec["names"]), spec["sha256"])
            for role, spec in recipe.sources.items()}
    v_mdl, v_vvd, v_vtx = sm.parse_mdl(data["v_mdl"]), sm.parse_vvd(data["v_vvd"]), sm.parse_vtx(data["v_vtx"])
    checksum = tagged_checksum(v_mdl.checksum)
    body, model, mesh = 0, 0, 0  # the gun itself, with the first-person material

    sinker = Sinker((recipe.shell or {}).get("directions"))
    vertices = part_vertices(recipe, v_mdl, v_vvd, sinker)
    count = len(vertices)
    triangles = [tuple(t) for t in recipe.parts["triangles"]]
    if any(not 0 <= c < count for t in triangles for c in t):
        raise ValueError("A part triangle refers to a vertex the recipe does not have")

    # Stock faces seen from behind: a copy of each, facing the other way, sharing flipped vertices.
    # Where the stock face carries a painted stripe (Reloaded, the co-op skins), the copy takes the
    # recipe's coordinates in a plain area instead, so the inside of a shell stays plain. Twins of
    # the shell's vertices sit inside it, so the shell has a thickness (the parts close its edges).
    stock = mesh_triangles(v_mdl, v_vtx, body, model, mesh)
    flipped: dict[int, int] = {}
    twin_uvs = recipe.twin_uvs or {}
    shell = recipe.shell or {}
    shell_vertices = {int(k) for k in shell.get("directions", {})}

    def flip(v: int) -> int:
        if v not in flipped:
            flipped[v] = len(vertices)
            twin = _flipped(v_vvd.vertex(v))
            if v in shell_vertices:
                twin = sm.Vertex(twin.weights, twin.bones, twin.num_bones, sinker.point(twin, v, shell["depth"]),
                                 twin.normal, twin.uv, twin.tangent)
            plain = twin_uvs.get(str(v))
            if plain is not None:
                twin = sm.Vertex(twin.weights, twin.bones, twin.num_bones, twin.position, twin.normal,
                                 tuple(plain[:2]), tuple(plain[2:]))
            vertices.append(twin)
        return flipped[v]

    for index in recipe.twins:
        a, b, c = stock[index]
        triangles.append((flip(a), flip(c), flip(b)))
    # Stock faces a part face replaces (new texture coordinates on the same corners) collapse to a
    # point, so the list keeps its order and length and nothing draws them.
    hidden = recipe.hidden or []
    if hidden:
        group = v_vtx.body_parts[body][model][0].meshes[mesh].strip_groups[0]
        if len(v_vtx.body_parts[body][model][0].meshes[mesh].strip_groups) != 1 \
                or any(not 0 <= index < len(stock) for index in hidden):
            raise ValueError("The recipe hides a stock face the model does not have")
        for index in hidden:
            group.indices[3 * index + 1] = group.indices[3 * index + 2] = group.indices[3 * index]
    mdl_out, vvd_out, vtx_out = sm.add_to_mesh(data["v_mdl"], v_vvd, v_vtx, body, model, mesh,
                                               vertices, triangles, checksum)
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
