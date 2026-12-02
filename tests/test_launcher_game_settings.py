"""Each game keeps its own launcher settings; the single shared file of older launchers stays readable."""

import json
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

from tools import games, launcher_settings as settings, launcher_update as update
from tools import test_launcher_core as core
from tests.test_launcher_update import make_package
from tests.test_user_launcher import complete_fixture, config_values

# Every field a launcher since v1.0 accepts in its preferences file; any other field makes it refuse to start.
OLD_FIELDS = {"version", "game_dir", "steam_exe", "values", "game_dirs", "ingame_taken"}


def make_game(root, game):
    """An install folder that games.detect recognises as this game."""
    folder = root / game.install_dir
    (folder / "bin").mkdir(parents=True)
    (folder / "portal2.exe").write_bytes(b"fixture")
    (folder / game.game_folder).mkdir(exist_ok=True)
    (folder / game.game_folder / "gameinfo.txt").write_text('"GameInfo" {}', encoding="utf-8")
    return folder


def old_preferences(game_dir, steam_exe, **changes):
    """A preferences file as v1.3.0 and earlier wrote it: one set of values for every game."""
    return {"version": 1, "game_dir": str(game_dir), "steam_exe": str(steam_exe),
            "values": {**settings.recommended_settings(), **changes}}


class GameSettingsFileTests(unittest.TestCase):
    def setUp(self):
        temporary = TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.folder = Path(temporary.name)
        self.prefs_path = self.folder / ".user-launcher-settings.json"
        self.path = settings.game_settings_path(self.prefs_path)
        self.portal2 = make_game(self.folder, games.PORTAL2)
        self.mel = make_game(self.folder, games.PORTAL_STORIES_MEL)

    def write_old(self, **changes):
        self.prefs_path.write_text(json.dumps(old_preferences(self.portal2, self.folder / "steam.exe", **changes)),
                                   encoding="utf-8")
        return settings.load_preferences(self.prefs_path, {})

    def test_game_settings_sit_beside_the_shared_preferences(self):
        self.assertEqual(settings.game_settings_path(Path("tools/.user-launcher-settings.json")),
                         Path("tools/.user-launcher-games.json"))

    def test_the_single_file_gives_its_values_to_every_game(self):
        prefs = self.write_old(AntiAliasing="4", LeftHanded="true", SnapTurning="true")
        before = self.prefs_path.read_bytes()
        values = settings.load_game_settings(self.path, prefs)
        self.assertEqual(set(values), {game.key for game in games.KNOWN})
        for key, game_values in values.items():
            with self.subTest(game=key):
                self.assertEqual(game_values, prefs["values"])
                self.assertEqual((game_values["AntiAliasing"], game_values["LeftHanded"]), ("4", "true"))
        self.assertFalse(self.path.exists(), "loading writes nothing")
        self.assertEqual(self.prefs_path.read_bytes(), before)

    def test_a_new_player_starts_every_game_from_the_recommended_settings(self):
        prefs = settings.load_preferences(self.prefs_path, core.load_state(self.folder / "state.json"))
        values = settings.load_game_settings(self.path, prefs)
        for key, game_values in values.items():
            with self.subTest(game=key):
                self.assertEqual(game_values, settings.recommended_settings())
                self.assertEqual(game_values["RoomscaleMode"], "ActiveExperimental", "physical walking on")

    def test_each_game_keeps_its_own_values(self):
        prefs = self.write_old()
        values = settings.load_game_settings(self.path, prefs)
        values["portal2"] = {**values["portal2"], "AntiAliasing": "4"}
        values["mel"] = {**values["mel"], "AntiAliasing": "0", "SnapTurning": "true"}
        prefs = {**prefs, "values": values["portal2"]}
        settings.save_preferences(self.prefs_path, prefs)
        settings.save_game_settings(self.path, "portal2", prefs["game_dir"], values)
        loaded = settings.load_game_settings(self.path, settings.load_preferences(self.prefs_path, {}))
        self.assertEqual(loaded, values)
        self.assertEqual((loaded["portal2"]["AntiAliasing"], loaded["mel"]["AntiAliasing"]), ("4", "0"))
        saved = json.loads(self.path.read_text(encoding="utf-8"))
        self.assertEqual((saved["version"], saved["game"], saved["game_dir"]), (1, "portal2", str(self.portal2)))

    def save_both(self, owner, folder, **mel):
        prefs = self.write_old()
        values = settings.load_game_settings(self.path, prefs)
        values["mel"] = {**values["mel"], **mel}
        prefs = {**prefs, "game_dir": str(folder), "values": values[owner]}
        settings.save_preferences(self.prefs_path, prefs)
        settings.save_game_settings(self.path, owner, prefs["game_dir"], values)
        return values

    def test_an_older_launchers_change_wins_for_the_game_it_launches(self):
        values = self.save_both("portal2", self.portal2, AntiAliasing="0")
        # An older launcher reads and writes only the shared file.
        older = settings.load_preferences(self.prefs_path, {})
        older["values"]["SnapTurning"] = "true"
        settings.save_preferences(self.prefs_path, older)
        loaded = settings.load_game_settings(self.path, settings.load_preferences(self.prefs_path, {}))
        self.assertEqual(loaded["portal2"]["SnapTurning"], "true")
        self.assertEqual(loaded["mel"], values["mel"], "the other games keep theirs")

    def test_an_older_launcher_switching_game_gives_that_game_its_values(self):
        values = self.save_both("portal2", self.portal2, AntiAliasing="0")
        older = settings.load_preferences(self.prefs_path, {})
        older.update(game_dir=str(self.mel))
        older["values"]["LeftHanded"] = "true"
        settings.save_preferences(self.prefs_path, older)
        loaded = settings.load_game_settings(self.path, settings.load_preferences(self.prefs_path, {}))
        self.assertEqual(loaded["mel"], older["values"])
        self.assertEqual(loaded["portal2"], values["portal2"])

    def test_a_game_that_left_its_folder_keeps_the_values_written_for_it(self):
        # Mel's values were written to the shared file; then its folder stops being Mel's.
        values = self.save_both("mel", self.mel, AntiAliasing="0", SnapTurning="true")
        (self.mel / "portal_stories/gameinfo.txt").unlink()
        loaded = settings.load_game_settings(self.path, settings.load_preferences(self.prefs_path, {}))
        self.assertEqual(loaded["mel"]["SnapTurning"], "true")
        self.assertEqual(loaded["portal2"], values["portal2"], "Portal 2 does not take Mel's values")

    def test_defaults_of_a_missing_preferences_file_override_no_game(self):
        values = self.save_both("portal2", self.portal2, AntiAliasing="0")
        values["portal2"] = {**values["portal2"], "AntiAliasing": "4"}
        settings.save_game_settings(self.path, "portal2", str(self.portal2), values)
        self.prefs_path.unlink()
        defaults = settings.load_preferences(self.prefs_path, {"game_dir": str(self.portal2), "steam_exe": "steam.exe"})
        loaded = settings.load_game_settings(self.path, defaults, from_file=False)
        self.assertEqual(loaded["portal2"]["AntiAliasing"], "4")

    def test_a_damaged_file_is_refused_and_never_overwritten(self):
        prefs = self.write_old()
        self.path.write_bytes(b"broken json")
        with self.assertRaisesRegex(ValueError, "game settings"):
            settings.load_game_settings(self.path, prefs)
        values = {game.key: prefs["values"] for game in games.KNOWN}
        with self.assertRaisesRegex(ValueError, "game settings"):
            settings.save_game_settings(self.path, "portal2", prefs["game_dir"], values)
        self.assertEqual(self.path.read_bytes(), b"broken json")
        for bad in ({"portal2": {**prefs["values"], "TurnSpeed": "nan"}}, {}, {"": prefs["values"]}):
            with self.subTest(bad=list(bad)), self.assertRaises(ValueError):
                settings.save_game_settings(self.path.with_name("other.json"), "portal2", prefs["game_dir"], bad)

    def test_values_saved_before_newer_settings_get_their_defaults(self):
        prefs = self.write_old()
        zoom = ("BinocularZoom", "ZoomMagnification", "ZoomWindowWidthMeters", "ZoomDistanceMeters")
        older = {key: value for key, value in prefs["values"].items() if key not in zoom}
        self.path.write_text(json.dumps({"version": 1, "game": "portal2", "game_dir": prefs["game_dir"],
                                         "values": {"mel": {**older, "AntiAliasing": "2"}}}), encoding="utf-8")
        loaded = settings.load_game_settings(self.path, prefs)
        self.assertEqual(loaded["mel"]["AntiAliasing"], "2")
        self.assertEqual(loaded["mel"]["BinocularZoom"], "true")

    def test_a_game_this_launcher_does_not_know_is_kept(self):
        prefs = self.write_old()
        values = {**settings.load_game_settings(self.path, prefs), "future": {**prefs["values"], "AntiAliasing": "8"}}
        settings.save_game_settings(self.path, "portal2", prefs["game_dir"], values)
        self.assertEqual(settings.load_game_settings(self.path, prefs)["future"]["AntiAliasing"], "8")


class LauncherPerGameTests(unittest.TestCase):
    def setUp(self):
        import tkinter as tk
        from tools import launcher
        self.launcher = launcher
        temporary = TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.folder = Path(temporary.name)
        self.repo, self.game, self.steam = complete_fixture(self.folder)
        self.mel = make_game(self.folder, games.PORTAL_STORIES_MEL)
        self.state_path = self.folder / "state.json"
        self.prefs_path = self.folder / "prefs.json"
        self.games_path = settings.game_settings_path(self.prefs_path)
        legacy = core.load_state(self.state_path)
        legacy.update(game_dir=str(self.game), steam_exe=str(self.steam))
        core.save_state(self.state_path, legacy)
        self.root = tk.Tk()
        self.root.withdraw()
        self.callback_errors = []
        self.root.report_callback_exception = lambda *error: self.callback_errors.append(error)

        def close_root():
            self.root.update_idletasks()
            self.root.destroy()
            self.assertEqual(self.callback_errors, [], "Unexpected Tk callback errors")
        self.addCleanup(close_root)
        self.addCleanup(patch.stopall)
        patch.object(launcher, "game_is_running", return_value=False).start()
        patch.object(launcher.messagebox, "askyesno", return_value=True).start()
        patch.object(launcher.messagebox, "showerror").start()
        self.launches = []
        patch.object(launcher.subprocess, "Popen", side_effect=lambda command, **_: self.launches.append(command)).start()

    def open(self, repo=None, prefs_path=None):
        app = self.launcher.Launcher(self.root, repo or self.repo, prefs_path or self.prefs_path, self.state_path)
        app.folders["mel"] = str(self.mel)
        return app

    def installed_values(self, folder):
        return config_values((folder / "VR/config.txt").read_text(encoding="utf-8"))

    def test_each_game_plays_with_its_own_settings(self):
        app = self.open()
        app.show_game(games.PORTAL2)
        app.vars["AntiAliasing"].set("4")
        app.show_game(games.PORTAL_STORIES_MEL)
        self.assertEqual(app.vars["AntiAliasing"].get(), "0", "Mel keeps its own value")
        app.vars["SnapTurning"].set("true")
        app.launch()
        self.assertEqual(self.launches, [core.build_steam_command(self.steam, games.PORTAL_STORIES_MEL.app_id)])
        mel = self.installed_values(self.mel)
        self.assertEqual((mel["AntiAliasing"], mel["SnapTurning"]), ("0", "true"))
        self.assertFalse((self.game / "VR").exists(), "Portal 2 is untouched")
        app.show_games()
        app.show_game(games.PORTAL2)
        self.assertEqual((app.vars["AntiAliasing"].get(), app.vars["SnapTurning"].get()), ("4", "false"))
        app.launch()
        portal2 = self.installed_values(self.game)
        self.assertEqual((portal2["AntiAliasing"], portal2["SnapTurning"]), ("4", "false"))
        self.assertEqual(self.installed_values(self.mel)["AntiAliasing"], "0")
        # A new window finds both, and the shared file holds the game it names.
        again = self.open()
        self.assertEqual(again.game_values["portal2"]["AntiAliasing"], "4")
        self.assertEqual(again.game_values["mel"]["AntiAliasing"], "0")
        shared = json.loads(self.prefs_path.read_text(encoding="utf-8"))
        self.assertLessEqual(shared.keys(), OLD_FIELDS, "an older launcher still reads it")
        self.assertEqual((shared["game_dir"], shared["values"]["AntiAliasing"]), (str(self.game), "4"))
        self.assertEqual(settings.load_preferences(self.prefs_path, {})["values"], again.game_values["portal2"])

    def test_changes_save_to_the_open_game_only(self):
        app = self.open()
        app.show_game(games.PORTAL_STORIES_MEL)
        with patch.object(self.launcher, "SAVE_DELAY_MS", 1):
            app.vars["AntiAliasing"].set("2")
        self.root.after(30)
        self.root.update()
        self.assertIn("Settings saved for Portal Stories: Mel", app.status_var.get())
        saved = json.loads(self.games_path.read_text(encoding="utf-8"))["values"]
        self.assertEqual((saved["mel"]["AntiAliasing"], saved["portal2"]["AntiAliasing"]), ("2", "0"))
        shared = json.loads(self.prefs_path.read_text(encoding="utf-8"))
        self.assertEqual((shared["game_dir"], shared["values"]["AntiAliasing"]), (str(self.mel), "2"))

    def test_a_change_still_waiting_is_saved_under_its_own_game(self):
        app = self.open()
        app.show_game(games.PORTAL2)
        app.vars["AntiAliasing"].set("8")
        self.assertIsNotNone(app._save_job)
        app.show_game(games.PORTAL_STORIES_MEL)
        self.assertIn("Settings saved for Portal 2.", app.status_var.get())
        self.assertEqual(json.loads(self.games_path.read_text(encoding="utf-8"))["values"]["portal2"]["AntiAliasing"],
                         "8")
        self.root.after(self.launcher.SAVE_DELAY_MS + 50)
        self.root.update()
        self.assertIsNone(app._save_job)
        self.assertIn("Settings saved for Portal 2.", app.status_var.get(), "the switch saves quietly")

    def test_an_update_from_the_single_file_keeps_every_value_in_every_game(self):
        self.prefs_path.write_text(json.dumps(old_preferences(self.game, self.steam, AntiAliasing="4",
                                                              LeftHanded="true", TurnSpeed="0.3")), encoding="utf-8")
        before = self.prefs_path.read_bytes()
        app = self.open()
        self.assertFalse(self.games_path.exists(), "opening writes nothing")
        self.assertEqual(self.prefs_path.read_bytes(), before)
        for game in (games.PORTAL2, games.PORTAL_STORIES_MEL, games.ALIVE_AND_KICKING):
            with self.subTest(game=game.key):
                app.show_game(game)
                self.assertEqual([app.vars[key].get() for key in ("AntiAliasing", "LeftHanded", "TurnSpeed")],
                                 ["4", "true", "0.3"])
        app.show_game(games.PORTAL_STORIES_MEL)
        app.vars["AntiAliasing"].set("0")
        app.save()
        values = json.loads(self.games_path.read_text(encoding="utf-8"))["values"]
        self.assertEqual({key: values[key]["AntiAliasing"] for key in ("portal2", "aak", "mel")},
                         {"portal2": "4", "aak": "4", "mel": "0"})

    def test_an_older_launchers_change_shows_in_its_game(self):
        app = self.open()
        app.show_game(games.PORTAL_STORIES_MEL)
        app.vars["AntiAliasing"].set("2")
        app.show_game(games.PORTAL2)
        app.save()
        older = settings.load_preferences(self.prefs_path, {})
        older["values"]["SwapSticks"] = "true"
        settings.save_preferences(self.prefs_path, older)
        again = self.open()
        self.assertEqual(again.game_values["portal2"]["SwapSticks"], "true")
        self.assertEqual(again.game_values["mel"]["SwapSticks"], "false")
        self.assertEqual(again.game_values["mel"]["AntiAliasing"], "2")

    def test_leaving_a_game_with_an_invalid_value_puts_back_the_saved_one(self):
        app = self.open()
        app.show_game(games.PORTAL2)
        app.vars["SnapTurning"].set("true")
        app.vars["SnapTurnAngle"].set("999")
        self.assertTrue(app.invalid)
        app.show_games()
        self.assertFalse(app.invalid)
        self.assertEqual(app.vars["SnapTurnAngle"].get(), "45")
        self.assertIn("Snap angle (degrees) in Portal 2 went back to the saved value", app.status_var.get())
        app.show_game(games.PORTAL_STORIES_MEL)
        app.show_game(games.PORTAL2)
        self.assertEqual(app.vars["SnapTurning"].get(), "true", "the valid change stays")
        app.save()
        self.assertEqual(json.loads(self.games_path.read_text(encoding="utf-8"))["values"]["portal2"]["SnapTurning"],
                         "true")

    def test_restore_recommended_changes_only_the_open_game(self):
        app = self.open()
        app.show_game(games.PORTAL_STORIES_MEL)
        app.vars["SnapTurning"].set("true")
        app.show_game(games.PORTAL2)
        app.vars["SnapTurning"].set("true")
        app.reset_recommended()
        self.assertEqual(app.vars["SnapTurning"].get(), "false")
        self.assertEqual(app.game_values["mel"]["SnapTurning"], "true")
        self.assertIn("for Portal 2", app.status_var.get())

    def test_copy_to_all_games_asks_then_gives_every_game_the_open_ones_settings(self):
        app = self.open()
        app.show_game(games.PORTAL_STORIES_MEL)
        app.vars["AntiAliasing"].set("0")
        app.show_game(games.PORTAL2)
        app.vars["LeftHanded"].set("true")
        app.vars["AntiAliasing"].set("4")
        self.assertIs(app.copy_button.canvas, app.canvas)
        # Every other listed game is named, whichever games the picker lists.
        others = [game.name for game in games.GAMES if game is not games.PORTAL2]
        listed = others[0] if len(others) == 1 else ", ".join(others[:-1]) + " and " + others[-1]
        with patch.object(self.launcher.messagebox, "askyesno", return_value=False) as ask:
            app.copy_to_all_games()
        self.assertIn(f"Give {listed} the same settings as Portal 2?", ask.call_args.args[1])
        self.assertEqual(app.game_values["mel"]["LeftHanded"], "false", "a refusal changes nothing")
        app.copy_to_all_games()
        self.assertIn(f"Portal 2's settings copied to {listed}", app.status_var.get())
        saved = json.loads(self.games_path.read_text(encoding="utf-8"))["values"]
        for key in saved:
            with self.subTest(game=key):
                self.assertEqual(saved[key], saved["portal2"])
        self.assertEqual((saved["mel"]["LeftHanded"], saved["mel"]["AntiAliasing"]), ("true", "4"))
        app.show_game(games.PORTAL_STORIES_MEL)
        self.assertEqual(app.vars["LeftHanded"].get(), "true")
        # An invalid value is not copied anywhere.
        app.vars["SnapTurning"].set("true")
        app.vars["SnapTurnAngle"].set("999")
        app.copy_to_all_games()
        self.assertIn("Snap angle (degrees)", app.status_var.get())
        self.assertEqual(app.game_values["portal2"]["SnapTurnAngle"], "45")

    def test_ingame_changes_go_to_the_game_they_were_made_in(self):
        (self.mel / "VR").mkdir()
        (self.mel / "VR/ingame_settings.txt").write_text("SnapTurning=true\n", encoding="utf-8")
        with patch.object(self.launcher, "find_game", side_effect=lambda steam, game: self.mel
                          if game == games.PORTAL_STORIES_MEL else None):
            app = self.launcher.Launcher(self.root, self.repo, self.prefs_path, self.state_path)
        self.assertEqual(app.game_values["mel"]["SnapTurning"], "true")
        self.assertEqual(app.game_values["portal2"]["SnapTurning"], "false")
        self.assertIn("Took 1 setting you changed in Portal Stories: Mel", app.status_var.get())
        saved = json.loads(self.prefs_path.read_text(encoding="utf-8"))
        self.assertEqual(saved["ingame_taken"], {"mel": {"SnapTurning": "true"}})
        app.show_game(games.PORTAL_STORIES_MEL)
        app.apply()
        self.assertEqual(self.installed_values(self.mel)["SnapTurning"], "true")
        self.assertFalse((self.mel / "VR/ingame_settings.txt").exists())

    def card_texts(self, app, game):
        canvas = app.pages["Games"].canvas
        return [canvas.itemcget(item, "text") for item in canvas.find_withtag(f"card:{game.key}")
                if canvas.type(item) == "text"]

    def test_cards_show_found_installed_and_update(self):
        (self.repo / "manifest.json").write_text(json.dumps({"schema": 1, "version": "v1.3.0"}), encoding="utf-8")
        app = self.open()
        app.show_game(games.PORTAL2)
        app.apply()
        app.show_games()
        self.assertEqual(app.current, "Games")
        # One package installs every game: the version shows once, in the header, not on each card.
        self.assertIn("✓  Installed", self.card_texts(app, games.PORTAL2))
        self.assertFalse([text for text in self.card_texts(app, games.PORTAL2) if "1.3.0" in text])
        self.assertIn("Version 1.3.0", [app.canvas.itemcget(item, "text") for item in app.canvas.find_withtag(
            "screen:games") if app.canvas.type(item) == "text"])
        self.assertIn("Not installed", self.card_texts(app, games.PORTAL_STORIES_MEL))
        app.folders["aak"] = ""
        app.pages["Games"].relayout()
        self.assertIn("Not found on this PC", self.card_texts(app, games.ALIVE_AND_KICKING))
        # A newer launcher copy of the mod: the game gets it at the next Play in VR.
        (self.repo / "Release/d3d9.dll").write_bytes(b"newer d3d9")
        app._refresh_install()
        self.assertIn("Play in VR updates the mod files", self.card_texts(app, games.PORTAL2))
        self.assertIn("✓  Installed", self.card_texts(app, games.PORTAL2))
        # A release on GitHub.
        app._update_checked({"version": "v1.4.0", "package": "", "sums": "", "page": ""}, None)
        self.assertIn("Update v1.4.0", self.card_texts(app, games.PORTAL2))
        app.show_game(games.PORTAL2)
        setup = app.pages["Setup"].canvas
        texts = [setup.itemcget(item, "text") for item in setup.find_all() if setup.type(item) == "text"]
        self.assertIn("Portal 2 VR Enriched v1.4.0", texts)
        self.assertIn("Update  ›", texts)

    def test_a_launcher_update_keeps_every_games_settings(self):
        # The release package folder: the launcher, its manifest and the settings files beside them.
        package = self.folder / "package"
        tools = package / "tools"
        tools.mkdir(parents=True)
        prefs_path = tools / ".user-launcher-settings.json"
        prefs_path.write_text(json.dumps(old_preferences(self.game, self.steam, AntiAliasing="4", LeftHanded="true")),
                              encoding="utf-8")
        (package / "manifest.json").write_text(json.dumps({"schema": 1, "version": "v1.3.0"}), encoding="utf-8")
        old_file = prefs_path.read_bytes()
        files = {"Portal 2 VR Enriched Launcher.exe": b"launcher v1.4.0", "tools/assets/x.png": b"art"}
        payload, sums = make_package("v1.4.0", files)
        update.install_update(update.verify_package(payload, sums, "v1.4.0"), package)
        self.assertEqual(prefs_path.read_bytes(), old_file)
        app = self.open(package, prefs_path)
        self.assertEqual(app.version, "v1.4.0")
        for key in ("portal2", "aak", "mel"):
            self.assertEqual((app.game_values[key]["AntiAliasing"], app.game_values[key]["LeftHanded"]), ("4", "true"))
        app.show_game(games.PORTAL_STORIES_MEL)
        app.vars["AntiAliasing"].set("0")
        app.save()
        saved = {path: path.read_bytes() for path in (prefs_path, tools / settings.GAME_SETTINGS_NAME)}
        payload, sums = make_package("v1.4.1", {**files, "Portal 2 VR Enriched Launcher.exe": b"launcher v1.4.1"})
        update.install_update(update.verify_package(payload, sums, "v1.4.1"), package)
        self.assertEqual({path: path.read_bytes() for path in saved}, saved)
        again = self.open(package, prefs_path)
        self.assertEqual(again.version, "v1.4.1")
        self.assertEqual((again.game_values["portal2"]["AntiAliasing"], again.game_values["mel"]["AntiAliasing"]),
                         ("4", "0"))
        self.assertEqual(again.game_values["mel"]["LeftHanded"], "true")


if __name__ == "__main__":
    unittest.main()
