"""The full first-person gun: recipes hold only our own numbers, the model writer keeps the files
consistent, and on a PC with the games installed the builder reproduces the recipe's bytes."""
from pathlib import Path
import hashlib
import json
import os
import unittest

from tempfile import TemporaryDirectory
from unittest import mock

from tools import full_gun as fg
from tools import full_gun_install as install
from tools import games
from tools import source_model as sm

STEAM_COMMON = Path(os.environ.get("PORTAL2VR_STEAM_COMMON",
                                   r"C:\Program Files (x86)\Steam\steamapps\common"))
RECIPE_GAMES = {"portal2.json": ("Portal 2", "Portal Reloaded", "Thinking with Time Machine"),
                "alive_and_kicking.json": ("Alive and Kicking",)}
ROLES = {"v_mdl", "v_vvd", "v_vtx"}
PER_VERTEX = ("positions", "normals", "uvs", "tangents", "skins")


def _det(m):
    return (m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
            + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]))


class RecipeTests(unittest.TestCase):
    def test_recipes_are_complete_and_hold_no_model_data(self):
        self.assertEqual({p.name for p in fg.recipes()}, set(RECIPE_GAMES))
        for path in fg.recipes():
            with self.subTest(recipe=path.name):
                recipe = fg.load_recipe(path)
                self.assertEqual(set(recipe.sources), ROLES)
                for spec in recipe.sources.values():
                    self.assertRegex(spec["sha256"], r"^[0-9a-f]{64}$")
                self.assertEqual(set(recipe.outputs), set(fg.OUTPUT_SUFFIXES))
                self.assertEqual(recipe.outputs[".vtx"], recipe.outputs[".dx90.vtx"])
                self.assertEqual(len(set(recipe.twins)), len(recipe.twins))
                parts = recipe.parts
                count = len(parts["positions"])
                self.assertTrue(all(len(parts[key]) == count for key in PER_VERTEX))
                taken = {key: {int(i) for i in parts.get(key, {})} for key in ("copies", "turned", "mirrored", "sunk")}
                kinds = list(taken.values())
                self.assertFalse(any(a & b for n, a in enumerate(kinds) for b in kinds[n + 1:]))
                every_taken = set().union(*kinds)
                self.assertTrue(set(parts["flipped"]) <= every_taken)
                for i in range(count):
                    if i in every_taken:
                        # a vertex taken from the stock model never stores where it is
                        self.assertIsNone(parts["positions"][i])
                        self.assertIsNone(parts["skins"][i])
                    else:
                        self.assertTrue(all(parts[key][i] is not None for key in PER_VERTEX), i)
                        self.assertIn(len(parts["tangents"][i]), (4,))
                        self.assertIn(parts["tangents"][i][3], (-1.0, 1.0))
                transforms = parts["transforms"]
                used = {v[1] for v in parts["turned"].values()} | {v[1] for v in parts["mirrored"].values()}
                self.assertEqual(used, set(range(len(transforms))))
                for v in parts["turned"].values():
                    self.assertAlmostEqual(_det(transforms[v[1]]["matrix"]), 1.0, places=5)
                    self.assertFalse(transforms[v[1]].get("mirror"))
                for v in parts["mirrored"].values():
                    self.assertAlmostEqual(_det(transforms[v[1]]["matrix"]), -1.0, places=5)
                    self.assertTrue(transforms[v[1]]["mirror"])
                self.assertTrue(all(len(t) == 3 and all(0 <= c < count for c in t) for t in parts["triangles"]))
                # hidden stock faces are listed once (their back side may still have a twin)
                self.assertEqual(len(set(recipe.hidden)), len(recipe.hidden))
                # a twin's own coordinates: two texture coordinates and a unit tangent with handedness
                for key, value in recipe.twin_uvs.items():
                    self.assertGreaterEqual(int(key), 0)
                    self.assertEqual(len(value), 6)
                    self.assertAlmostEqual(sum(c * c for c in value[2:5]), 1.0, places=3)
                    self.assertIn(value[5], (-1.0, 1.0))
                # the shell: a thickness and a unit outward direction per stock vertex; the strip that
                # closes its edge sinks exactly as far, from vertices that have a direction
                shell = recipe.shell
                self.assertTrue(0.05 <= shell["depth"] <= 0.6)
                for key, d in shell["directions"].items():
                    self.assertGreaterEqual(int(key), 0)
                    self.assertAlmostEqual(sum(c * c for c in d), 1.0, places=3)
                for source, depth in parts["sunk"].values():
                    self.assertIn(str(source), shell["directions"])
                    self.assertEqual(depth, shell["depth"])

    def test_checksum_tag_matches_the_mod(self):
        header = (Path(__file__).resolve().parents[1] / "L4D2VR" / "gun_models.h").read_text(encoding="utf-8")
        self.assertEqual(fg.tagged_checksum(-1707162297), -697135103)
        self.assertEqual(fg.tagged_checksum(435277794), 1438489252)
        self.assertIn("kPortal2Full{-697135103,", header)
        self.assertIn("kAliveAndKickingFull{1438489252,", header)
        self.assertEqual(fg.tagged_checksum(fg.tagged_checksum(123456789)), 123456789)


def _game(name: str) -> Path | None:
    root = STEAM_COMMON / name
    return root if root.is_dir() else None


class BuildTests(unittest.TestCase):
    """Run only where the games are installed; they never write to a game folder."""

    def _built(self, recipe_name: str, game_name: str):
        root = _game(game_name)
        if root is None:
            self.skipTest(f"{game_name} is not installed")
        recipe = fg.load_recipe(fg.RECIPE_DIR / recipe_name)
        files = fg.GameFiles(root)
        try:
            sources = {role: files.find(tuple(fg.MODEL_DIR + n for n in spec["names"]), spec["sha256"])
                       for role, spec in recipe.sources.items()}
        except fg.GunSourceMissing:
            self.skipTest(f"{game_name} does not have the recipe's stock models")
        return recipe, sources, fg.build_checked(recipe, files)

    def test_builds_match_the_recipes(self):
        for recipe_name, game_names in RECIPE_GAMES.items():
            for game_name in game_names:
                with self.subTest(recipe=recipe_name, game=game_name):
                    recipe, sources, built = self._built(recipe_name, game_name)
                    for suffix, digest in recipe.outputs.items():
                        self.assertEqual(hashlib.sha256(built[suffix]).hexdigest(), digest)

    def test_built_model_is_consistent(self):
        for recipe_name, game_names in RECIPE_GAMES.items():
            with self.subTest(recipe=recipe_name):
                try:
                    recipe, sources, built = self._built(recipe_name, game_names[0])
                except unittest.SkipTest:
                    continue
                stock = sm.parse_mdl(sources["v_mdl"])
                stock_vvd = sm.parse_vvd(sources["v_vvd"])
                mdl = sm.parse_mdl(built[".mdl"])
                vvd = sm.parse_vvd(built[".vvd"])
                vtx = sm.parse_vtx(built[".vtx"])
                tag = fg.tagged_checksum(stock.checksum)
                self.assertEqual((mdl.checksum, vvd.checksum, vtx.checksum), (tag, tag, tag))
                self.assertEqual(mdl.textures, stock.textures)
                self.assertEqual(mdl.skin_families, stock.skin_families)
                gun, stock_gun = mdl.body_parts[0][1][0], stock.body_parts[0][1][0]
                self.assertEqual(len(gun.meshes), len(stock_gun.meshes))
                self.assertEqual(sum(m.num_vertices for m in gun.meshes), gun.num_vertices)
                self.assertEqual(sum(m.num_vertices for _, ms in mdl.body_parts for x in ms for m in x.meshes),
                                 len(vvd.vertices))
                added = len(vvd.vertices) - len(stock_vvd.vertices)
                self.assertEqual(added, len(recipe.parts["positions"]) + len({v for t in recipe.twins
                                 for v in fg.mesh_triangles(stock, sm.parse_vtx(sources["v_vtx"]), 0, 0, 0)[t]}))
                for (_, models), (_, stock_models) in zip(mdl.body_parts[1:], stock.body_parts[1:]):
                    for model, old in zip(models, stock_models):
                        self.assertEqual(model.vertex_index, old.vertex_index + added * sm.VVD_VERTEX_SIZE)
                        self.assertEqual(model.tangents_index, old.tangents_index + added * sm.VVD_TANGENT_SIZE)
                lod = vtx.body_parts[0][0][0]
                self.assertEqual(len(lod.meshes), len(gun.meshes))
                for mesh, vtx_mesh in zip(gun.meshes, lod.meshes):
                    group = vtx_mesh.strip_groups[0]
                    self.assertEqual(len(group.vertices), mesh.num_vertices)
                    self.assertTrue(all(0 <= v[4] < mesh.num_vertices for v in group.vertices))
                    self.assertTrue(all(0 <= i < len(group.vertices) for i in group.indices))
                    self.assertLessEqual(group.strips[0].num_bones, vtx.max_bones_per_vertex)
                    self.assertLessEqual(len(group.strips[0].bone_states), vtx.max_bones_per_strip)
                # the stock gun keeps its own vertices first, the potato keeps all of its own
                n = stock_gun.meshes[0].num_vertices
                self.assertEqual((stock_gun.vertex_index, stock_gun.meshes[0].vertex_offset), (0, 0))
                self.assertEqual(vvd.vertices[:n], stock_vvd.vertices[:n])
                potato_first = mdl.body_parts[1][1][1].vertex_index // sm.VVD_VERTEX_SIZE
                stock_potato = stock.body_parts[1][1][1].vertex_index // sm.VVD_VERTEX_SIZE
                self.assertEqual(vvd.vertices[potato_first:], stock_vvd.vertices[stock_potato:])

    def test_twins_and_taken_vertices(self):
        """Listed stock faces get a copy facing the other way; copies, turns and mirrors are the
        stock vertices moved by the recipe's transforms, and a welded seam vertex sits exactly on its
        stock vertex; no vertex of our own pieces repeats a stock position."""
        for recipe_name, game_names in RECIPE_GAMES.items():
            with self.subTest(recipe=recipe_name):
                try:
                    recipe, sources, built = self._built(recipe_name, game_names[0])
                except unittest.SkipTest:
                    continue
                stock, stock_vvd = sm.parse_mdl(sources["v_mdl"]), sm.parse_vvd(sources["v_vvd"])
                stock_vtx = sm.parse_vtx(sources["v_vtx"])
                mdl, vvd, vtx = sm.parse_mdl(built[".mdl"]), sm.parse_vvd(built[".vvd"]), sm.parse_vtx(built[".vtx"])
                faces = set()
                for tri in fg.mesh_triangles(mdl, vtx, 0, 0, 0):
                    corners = [vvd.vertex(v) for v in tri]
                    faces.add(tuple((c.position, c.normal) for c in corners))
                stock_tris = fg.mesh_triangles(stock, stock_vtx, 0, 0, 0)
                f32 = lambda xs: tuple(sm.struct.unpack(f"<{len(xs)}f", sm.struct.pack(f"<{len(xs)}f", *xs)))
                sinker = fg.Sinker(recipe.shell["directions"])

                def twin_position(i):   # a twin of a shell vertex sits inside the shell
                    v = stock_vvd.vertex(i)
                    if str(i) in recipe.shell["directions"]:
                        return f32(sinker.point(v, i, recipe.shell["depth"]))
                    return v.position
                for index in recipe.twins:
                    a, b, c = ((twin_position(i), tuple(-x for x in stock_vvd.vertex(i).normal)) for i in stock_tris[index])
                    self.assertTrue({(a, c, b), (c, b, a), (b, a, c)} & faces, index)
                # every stock face stays where it was, except the hidden ones, which collapse to a point
                built_tris = fg.mesh_triangles(mdl, vtx, 0, 0, 0)
                hidden = set(recipe.hidden)
                for index, tri in enumerate(stock_tris):
                    if index in hidden:
                        self.assertEqual(len(set(built_tris[index])), 1, index)
                    else:
                        self.assertEqual(built_tris[index], tri, index)
                # twins with coordinates of their own: same corner, normal turned round, the recipe's uv
                twin_corners = {}
                for tri in built_tris[len(stock_tris):]:
                    for v in tri:
                        twin_corners.setdefault(vvd.vertex(v).position, []).append(vvd.vertex(v))
                for key, value in recipe.twin_uvs.items():
                    source = stock_vvd.vertex(int(key))
                    found = [v for v in twin_corners.get(twin_position(int(key)), [])
                             if v.normal == tuple(-x for x in source.normal) and v.uv == f32(value[:2])]
                    self.assertTrue(found, key)
                parts = recipe.parts
                first = stock.body_parts[0][1][0].meshes[0].num_vertices   # our vertices follow the stock mesh's
                ours = [vvd.vertex(first + i) for i in range(len(parts["positions"]))]
                for key, value in parts["copies"].items():
                    i = int(key)
                    if parts["uvs"][i] is None and parts["normals"][i] is None and i not in parts["flipped"]:
                        self.assertEqual(ours[i], stock_vvd.vertex(value))
                    else:
                        self.assertEqual(ours[i].position, stock_vvd.vertex(value).position)
                for key, (source, t, at) in parts["turned"].items():
                    i = int(key)
                    expect = stock_vvd.vertex(at).position if at >= 0 else fg._moved(stock_vvd.vertex(source), parts["transforms"][t]).position
                    self.assertEqual(ours[i].position, tuple(sm.struct.unpack("<3f", sm.struct.pack("<3f", *expect))))
                    if parts["uvs"][i] is None:
                        self.assertEqual(ours[i].uv, stock_vvd.vertex(source).uv)
                for key, (source, depth) in parts["sunk"].items():
                    expect = sinker.point(stock_vvd.vertex(source), source, depth)
                    self.assertEqual(ours[int(key)].position, f32(expect))
                    self.assertEqual(ours[int(key)].position, twin_position(source), "the strip meets the inner side")
                for key, (source, t, amount) in parts["mirrored"].items():
                    if parts["uvs"][int(key)] is None:
                        self.assertEqual(ours[int(key)].uv, stock_vvd.vertex(source).uv)
                stock_positions = {tuple(round(c, 3) for c in stock_vvd.vertex(i).position) for i in range(len(stock_vvd.vertices))}
                own = [p for p in parts["positions"] if p is not None]
                self.assertGreater(len(own), 3000)
                self.assertFalse([p for p in own if tuple(round(c, 3) for c in p) in stock_positions])

    def test_vtx_round_trip_is_exact(self):
        root = _game("Portal 2")
        if root is None:
            self.skipTest("Portal 2 is not installed")
        recipe = fg.load_recipe(fg.RECIPE_DIR / "portal2.json")
        files = fg.GameFiles(root)
        for role in ("v_vtx", "v_vvd"):
            spec = recipe.sources[role]
            try:
                data = files.find(tuple(fg.MODEL_DIR + n for n in spec["names"]), spec["sha256"])
            except fg.GunSourceMissing:
                self.skipTest("Portal 2 does not have the stock models")
            rewrite = sm.write_vtx(sm.parse_vtx(data)) if role.endswith("vtx") else sm.write_vvd(sm.parse_vvd(data))
            self.assertEqual(rewrite, data, role)


class InstallTests(unittest.TestCase):
    """The gun is one VPK of our own in VR/full_gun, which the DLL mounts; nothing else is touched."""

    BUILT = {".mdl": b"m" * 40, ".vvd": b"v" * 30, ".vtx": b"x" * 20, ".dx90.vtx": b"x" * 20}

    def setUp(self):
        patch = mock.patch.object(fg, "build_for_game", self._fake_build)
        patch.start()
        self.addCleanup(patch.stop)
        temporary = TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.vpk = self.root / "VR" / "full_gun" / "pak01_dir.vpk"

    def _fake_build(self, root):
        return fg.load_recipe(fg.RECIPE_DIR / "portal2.json"), dict(self.BUILT)

    def _tree(self):
        return {p.relative_to(self.root).as_posix(): p.read_bytes() for p in self.root.rglob("*") if p.is_file()}

    def test_install_update_and_remove(self):
        game = games.PORTAL2
        self.assertIn("built", install.sync(self.root, game, True))
        pack = sm.Vpk(self.vpk)
        self.assertEqual(set(pack.entries), {"models/weapons/v_portalgun" + s for s in self.BUILT})
        for suffix, payload in self.BUILT.items():
            self.assertEqual(pack.read("models/weapons/v_portalgun" + suffix), payload, suffix)
        self.assertTrue((self.root / "VR" / "full_gun" / install.MARKER).is_file())
        self.assertTrue(install.installed(self.root))
        self.assertEqual(install.sync(self.root, game, True), "", "an unchanged gun is not rewritten")
        self.BUILT = dict(self.BUILT, **{".vvd": b"w" * 30})
        self.assertIn("built", install.sync(self.root, game, True), "a new build replaces the old")
        self.assertEqual(sm.Vpk(self.vpk).read("models/weapons/v_portalgun.vvd"), b"w" * 30)
        self.assertIn("removed", install.sync(self.root, game, False))
        self.assertEqual(list(self.root.iterdir()), [], "our folders go, VR/ too when it is empty")
        self.assertEqual(install.sync(self.root, game, False), "")

    def test_game_and_mod_files_are_never_touched(self):
        game = games.ALIVE_AND_KICKING
        files = {"AAK/pak01_dir.vpk": b"aak", "portal2_dlc1/pak01_dir.vpk": b"dlc",
                 "VR/config.txt": b"config", "bin/d3d9.dll": b"mod"}
        for name, payload in files.items():
            (self.root / name).parent.mkdir(parents=True, exist_ok=True)
            (self.root / name).write_bytes(payload)
        install.sync(self.root, game, True)
        self.assertTrue(self.vpk.is_file())
        self.assertTrue(install.remove(self.root, game))
        self.assertEqual(self._tree(), files)
        self.assertFalse((self.root / "VR" / "full_gun").exists())

    def test_someone_elses_files_in_our_folder_stay(self):
        game = games.PORTAL_RELOADED
        install.sync(self.root, game, True)
        notes = self.root / "VR" / "full_gun" / "notes.txt"
        notes.write_bytes(b"user's")
        self.assertTrue(install.remove(self.root, game))
        self.assertEqual(notes.read_bytes(), b"user's")
        self.assertFalse(self.vpk.exists())
        self.assertFalse((self.root / "VR" / "full_gun" / install.MARKER).exists())

    def test_a_vpk_of_someone_else_at_our_place_is_never_touched(self):
        game = games.PORTAL2
        theirs = sm.write_vpk({"materials/x.vmt": b"theirs"})
        self.vpk.parent.mkdir(parents=True)
        self.vpk.write_bytes(theirs)
        with self.assertRaises(RuntimeError):
            install.sync(self.root, game, True)
        self.assertFalse(install.remove(self.root, game))
        self.assertEqual(self.vpk.read_bytes(), theirs)

    def test_leftovers_of_an_interrupted_write_are_removed(self):
        game = games.THINKING_WITH_TIME_MACHINE
        install.sync(self.root, game, True)
        (self.root / "VR" / "full_gun" / "pak01_dir.vpk.abc123.tmp").write_bytes(b"half")
        (self.root / "VR" / "full_gun" / (install.MARKER + ".x.tmp")).write_bytes(b"half")
        self.assertTrue(install.remove(self.root, game))
        self.assertEqual(list(self.root.iterdir()), [])

    def test_mel_and_unknown_guns_are_left_alone(self):
        self.assertEqual(install.sync(self.root, games.PORTAL_STORIES_MEL, True), "")
        self.assertEqual(list(self.root.iterdir()), [])
        with mock.patch.object(fg, "build_for_game", lambda root: None):
            self.assertIn("keeps its own gun", install.sync(self.root, games.PORTAL2, True))
        self.assertEqual(list(self.root.iterdir()), [])
        install.sync(self.root, games.PORTAL2, True)
        with mock.patch.object(fg, "build_for_game", lambda root: None):
            self.assertIn("was removed", install.sync(self.root, games.PORTAL2, True))
        self.assertEqual(list(self.root.iterdir()), [])

    def test_the_dll_mounts_the_folder_the_launcher_fills(self):
        header = (Path(__file__).resolve().parents[1] / "L4D2VR" / "full_gun_mount.h").read_text(encoding="utf-8")
        self.assertIn(r'kFolder = "VR\\full_gun"', header)
        self.assertEqual(install.FOLDER, Path("VR") / "full_gun")
        self.assertIn('kPack = "pak01_dir.vpk"', header)
        self.assertEqual(install.VPK_NAME, "pak01_dir.vpk")


if __name__ == "__main__":
    unittest.main()
