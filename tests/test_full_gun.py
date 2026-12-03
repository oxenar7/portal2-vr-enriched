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
ROLES = {"v_mdl", "v_vvd", "v_vtx", "w_mdl", "w_vvd", "w_vtx"}


class RecipeTests(unittest.TestCase):
    def test_recipes_are_complete_and_hold_no_model_data(self):
        self.assertEqual({p.name for p in fg.recipes()}, set(RECIPE_GAMES))
        for path in fg.recipes():
            with self.subTest(recipe=path.name):
                raw = json.loads(path.read_text(encoding="utf-8"))
                recipe = fg.load_recipe(path)
                self.assertEqual(set(recipe.sources), ROLES)
                for spec in recipe.sources.values():
                    self.assertRegex(spec["sha256"], r"^[0-9a-f]{64}$")
                self.assertEqual(set(recipe.outputs), set(fg.OUTPUT_SUFFIXES))
                self.assertEqual(recipe.outputs[".vtx"], recipe.outputs[".dx90.vtx"])
                self.assertEqual(len(recipe.textures), 3)
                self.assertEqual(len(set(recipe.fill_triangles)), len(recipe.fill_triangles))
                self.assertTrue(recipe.fill_triangles and recipe.rim_edges)
                for a, b in recipe.rim_edges:
                    self.assertIn(a, recipe.rim_offsets)
                    self.assertIn(b, recipe.rim_offsets)
                # positions are offsets from the player's own models, never coordinates of them
                for offset in list(recipe.fill_offsets.values()) + list(recipe.rim_offsets.values()):
                    self.assertEqual(len(offset), 3)
                    self.assertTrue(all(abs(c) < 4.0 for c in offset), offset)
                self.assertNotIn("positions", raw)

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
                self.assertEqual(mdl.textures[:len(stock.textures)], stock.textures)
                self.assertEqual(mdl.textures[len(stock.textures):], recipe.textures)
                n = len(stock.textures)
                self.assertEqual([f[-1] for f in mdl.skin_families], [n, n + 1, n + 2])
                self.assertEqual([f[:-1] for f in mdl.skin_families], stock.skin_families)
                gun, stock_gun = mdl.body_parts[0][1][0], stock.body_parts[0][1][0]
                self.assertEqual(len(gun.meshes), len(stock_gun.meshes) + 1)
                self.assertEqual(sum(m.num_vertices for m in gun.meshes), gun.num_vertices)
                self.assertEqual(sum(m.num_vertices for _, ms in mdl.body_parts for x in ms for m in x.meshes),
                                 len(vvd.vertices))
                added = len(vvd.vertices) - len(stock_vvd.vertices)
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
                # the potato and the rest of the stock model keep their vertices
                potato_first = mdl.body_parts[1][1][1].vertex_index // sm.VVD_VERTEX_SIZE
                stock_potato = stock.body_parts[1][1][1].vertex_index // sm.VVD_VERTEX_SIZE
                self.assertEqual(vvd.vertices[potato_first:], stock_vvd.vertices[stock_potato:])

    def test_the_body_and_the_fill_also_face_inward(self):
        """The engine never draws a face from behind: every face of the gun body and of the fill has
        a twin turned inward, so a gap between them shows the gun, not the world behind it."""
        for recipe_name, game_names in RECIPE_GAMES.items():
            with self.subTest(recipe=recipe_name):
                try:
                    recipe, sources, built = self._built(recipe_name, game_names[0])
                except unittest.SkipTest:
                    continue
                self.assertTrue(recipe.both_sides_bones and recipe.fill_both_sides)
                stock, stock_vvd = sm.parse_mdl(sources["v_mdl"]), sm.parse_vvd(sources["v_vvd"])
                mdl, vvd, vtx = sm.parse_mdl(built[".mdl"]), sm.parse_vvd(built[".vvd"]), sm.parse_vtx(built[".vtx"])

                def faces(model_mdl, model_vvd, model_vtx, mesh):
                    out = set()
                    for tri in fg.mesh_triangles(model_mdl, model_vtx, 0, 0, mesh):
                        corners = [model_vvd.vertex(v) for v in tri]
                        out.add(tuple((c.position, c.normal) for c in corners))
                    return out

                def turned(face):
                    a, b, c = ((p, tuple(-x for x in n)) for p, n in face)
                    return {(a, c, b), (c, b, a), (b, a, c)}

                body = {i for i, bone in enumerate(stock.bones) if bone in recipe.both_sides_bones}
                stock_faces = set()
                for tri in fg.mesh_triangles(stock, sm.parse_vtx(sources["v_vtx"]), 0, 0, 0):
                    corners = [stock_vvd.vertex(v) for v in tri]
                    if any(c.bones[k] in body for c in corners for k in range(c.num_bones)):
                        stock_faces.add(tuple((c.position, c.normal) for c in corners))
                gun = faces(mdl, vvd, vtx, 0)
                self.assertGreater(len(stock_faces), 4000)
                self.assertTrue(all(turned(face) & gun for face in stock_faces))
                fill = faces(mdl, vvd, vtx, len(mdl.body_parts[0][1][0].meshes) - 1)
                self.assertEqual(len(fill), 2 * len(recipe.fill_triangles))
                self.assertTrue(all(turned(face) & fill for face in fill))

    def test_vtx_round_trip_is_exact(self):
        root = _game("Portal 2")
        if root is None:
            self.skipTest("Portal 2 is not installed")
        recipe = fg.load_recipe(fg.RECIPE_DIR / "portal2.json")
        files = fg.GameFiles(root)
        for role in ("v_vtx", "w_vtx", "v_vvd", "w_vvd"):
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
