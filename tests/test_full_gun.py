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
    """The gun is one VPK of our own in a DLC folder of our own; nothing else is touched."""

    BUILT = {".mdl": b"m" * 40, ".vvd": b"v" * 30, ".vtx": b"x" * 20, ".dx90.vtx": b"x" * 20}

    def setUp(self):
        patch = mock.patch.object(fg, "build_for_game", self._fake_build)
        patch.start()
        self.addCleanup(patch.stop)
        temporary = TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)

    def _fake_build(self, root):
        return fg.load_recipe(fg.RECIPE_DIR / "portal2.json"), dict(self.BUILT)

    def _dlc(self, number, game=games.PORTAL2, cache=None):
        folder = self.root / f"{game.game_folder}_dlc{number}"
        folder.mkdir()
        (folder / "pak01_dir.vpk").write_bytes(b"official")
        if cache is not None:
            (folder / "maps" / "soundcache").mkdir(parents=True)
            (folder / "maps" / "soundcache" / "_master.cache").write_bytes(cache)
        return folder

    def test_install_update_and_remove(self):
        game = games.PORTAL2
        self.assertIn("built", install.sync(self.root, game, True))
        folder = self.root / "portal2_dlc1"
        self.assertEqual(install.find(self.root, game), folder)
        vpk = folder / "pak01_dir.vpk"
        self.assertEqual(set(sm.Vpk(vpk).entries), {"models/weapons/v_portalgun" + s for s in self.BUILT})
        self.assertEqual(sm.Vpk(vpk).read("models/weapons/v_portalgun.mdl"), self.BUILT[".mdl"])
        self.assertTrue((folder / install.MARKER).is_file())
        self.assertEqual(install.sync(self.root, game, True), "", "an unchanged gun is not rewritten")
        # the engine writes its sound cache and map manifests into the newest DLC folder
        (folder / "maps" / "soundcache").mkdir(parents=True)
        (folder / "maps" / "soundcache" / "_master.cache").write_bytes(b"cache")
        (folder / "maps" / "soundcache" / "sp_a1_intro1.manifest").write_bytes(b"manifest")
        self.assertIn("removed", install.sync(self.root, game, False))
        self.assertFalse(folder.exists(), "our folder goes, engine cache and all")
        self.assertEqual(list(self.root.iterdir()), [])

    def test_goes_above_existing_dlc_and_copies_the_sound_cache(self):
        game = games.PORTAL2
        official = [self._dlc(1), self._dlc(2), self._dlc(3, cache=b"hd cache")]
        install.sync(self.root, game, True)
        folder = self.root / "portal2_dlc4"
        self.assertTrue(sm.Vpk(folder / "pak01_dir.vpk").entries)
        self.assertEqual((folder / "maps" / "soundcache" / "_master.cache").read_bytes(), b"hd cache")
        self.assertTrue(install.remove(self.root, game))
        self.assertFalse(folder.exists())
        for dlc in official:
            self.assertEqual((dlc / "pak01_dir.vpk").read_bytes(), b"official")
        self.assertEqual((official[2] / "maps" / "soundcache" / "_master.cache").read_bytes(), b"hd cache")

    def test_mod_folders_use_the_mod_name_and_its_cache(self):
        game = games.PORTAL_RELOADED
        (self.root / "portal2_dlc1").mkdir()  # Valve's DLC inside the mod's install: not the mod's chain
        cache = self.root / "portalreloaded" / "maps" / "soundcache"
        cache.mkdir(parents=True)
        (cache / "_master.cache").write_bytes(b"mod cache")
        install.sync(self.root, game, True)
        folder = self.root / "portalreloaded_dlc1"
        self.assertEqual(install.find(self.root, game), folder)
        self.assertEqual((folder / "maps" / "soundcache" / "_master.cache").read_bytes(), b"mod cache")

    def test_a_newer_dlc_folder_keeps_ours_in_place(self):
        game = games.PORTAL2
        install.sync(self.root, game, True)
        newer = self._dlc(2)  # someone installs a pack after us
        self.assertTrue(install.remove(self.root, game))
        ours = self.root / "portal2_dlc1"
        self.assertTrue(ours.is_dir(), "a gap would stop the newer folder from loading")
        self.assertFalse((ours / "pak01_dir.vpk").exists())
        self.assertEqual((newer / "pak01_dir.vpk").read_bytes(), b"official")
        self.assertIn("built", install.sync(self.root, game, True))
        self.assertEqual(install.find(self.root, game), ours, "the kept folder is reused")

    def test_someone_elses_files_in_our_folder_are_never_touched(self):
        game = games.PORTAL2
        install.sync(self.root, game, True)
        ours = self.root / "portal2_dlc1"
        theirs = sm.write_vpk({"materials/x.vmt": b"theirs"})
        (ours / "pak01_dir.vpk").write_bytes(theirs)  # an HD pack copied over our folder
        (ours / "pak02_dir.vpk").write_bytes(b"theirs too")
        self.assertIn("built", install.sync(self.root, game, True))
        self.assertEqual((ours / "pak01_dir.vpk").read_bytes(), theirs)
        self.assertEqual((ours / "pak02_dir.vpk").read_bytes(), b"theirs too")
        self.assertFalse((ours / install.MARKER).exists(), "the folder is theirs now")
        self.assertEqual(install.find(self.root, game), self.root / "portal2_dlc2")
        self.assertTrue(install.remove(self.root, game))
        self.assertEqual((ours / "pak01_dir.vpk").read_bytes(), theirs)
        self.assertFalse((self.root / "portal2_dlc2").exists())

    def test_an_unknown_file_keeps_our_folder(self):
        game = games.PORTAL2
        install.sync(self.root, game, True)
        ours = self.root / "portal2_dlc1"
        (ours / "notes.txt").write_bytes(b"user's")
        self.assertTrue(install.remove(self.root, game))
        self.assertEqual((ours / "notes.txt").read_bytes(), b"user's")
        self.assertFalse((ours / "pak01_dir.vpk").exists())

    def test_mel_and_unknown_guns_are_left_alone(self):
        self.assertEqual(install.sync(self.root, games.PORTAL_STORIES_MEL, True), "")
        self.assertEqual(list(self.root.iterdir()), [])
        with mock.patch.object(fg, "build_for_game", lambda root: None):
            self.assertIn("keeps its own gun", install.sync(self.root, games.PORTAL2, True))
        self.assertEqual(list(self.root.iterdir()), [])


if __name__ == "__main__":
    unittest.main()
