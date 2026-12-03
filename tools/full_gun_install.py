"""Put the launcher-built full portal gun into a game, or take it out again.

The gun is built from the game's own models (full_gun.py) and written as loose files under
VR/full_gun/ in the game's folder, beside the mod's other files. When the game starts, the mod's DLL
mounts that folder at the head of the GAME search path, so the gun overrides the game's own one.

The game's folders cannot do that. Every supported engine mounts only portal2_dlc<N> folders (the
name is fixed in filesystem_stdio.dll), below the mod's own folder, and Alive & Kicking keeps its gun
in that mod folder. A mod's addons folder is not mounted for content either. Checked in all four
games on 2026-12-03.

No game file is overwritten: removing the gun deletes our own files again. Mel is never touched:
its gun is already whole.
"""
from __future__ import annotations

from pathlib import Path
import os
import tempfile

try:
    from . import full_gun, games
except ImportError:  # python -m tools.full_gun_install
    from tools import full_gun, games


SUPPORTED = frozenset({games.PORTAL2.key, games.ALIVE_AND_KICKING.key, games.PORTAL_RELOADED.key,
                       games.THINKING_WITH_TIME_MACHINE.key})
# The DLL mounts this folder; keep it in step with FullGunMount::kFolder in L4D2VR/full_gun_mount.h.
FOLDER = Path("VR") / "full_gun"
MARKER = "portal2vr_full_gun.txt"
MARKER_TEXT = ("This folder holds the full 3D portal gun of Portal 2 VR Enriched. The launcher built it from\n"
               "this game's own models, and the mod loads it in place of the game's own gun. Turn off\n"
               "\"Full 3D portal gun\" in the launcher, or use Restore original files, to remove it.\n")
ENTRY_STEM = full_gun.MODEL_DIR + "v_portalgun"
SUFFIXES = full_gun.OUTPUT_SUFFIXES


def folder(game_root: Path) -> Path:
    return Path(game_root) / FOLDER


def _gun_file(game_root: Path, suffix: str) -> Path:
    return folder(game_root) / (ENTRY_STEM + suffix)


def installed(game_root: Path) -> bool:
    return (folder(game_root) / MARKER).is_file()


def _write(path: Path, payload: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(prefix=path.name + ".", suffix=".tmp", dir=path.parent, delete=False) as stream:
        temporary = Path(stream.name)
    try:
        with temporary.open("wb") as stream:
            stream.write(payload)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, path)
    finally:
        temporary.unlink(missing_ok=True)


def _own_files(game_root: Path) -> list[Path]:
    """Our gun files and marker, and the temporary files an interrupted write of them leaves."""
    base = folder(game_root)
    names = {(ENTRY_STEM + suffix).rsplit("/", 1)[1] for suffix in SUFFIXES}
    found = [_gun_file(game_root, suffix) for suffix in SUFFIXES] + [base / MARKER]
    for directory, stems in ((_gun_file(game_root, ".mdl").parent, names), (base, {MARKER})):
        if directory.is_dir():
            found += [item for item in directory.iterdir()
                      if item.suffix == ".tmp" and any(item.name.startswith(stem + ".") for stem in stems)]
    return [item for item in found if item.is_file()]


def remove(game_root: Path, game: games.Game | None = None) -> bool:
    """Delete our gun from the game; True when there was one. Files of anyone else are left, and
    so are the folders holding them."""
    del game  # every game keeps the gun in the same place
    had_gun = installed(game_root) or _gun_file(game_root, ".mdl").is_file()
    for item in _own_files(game_root):
        item.unlink()
    weapons = _gun_file(game_root, ".mdl").parent
    # VR/ itself goes only when nothing is left in it (Restore takes the mod's own files first).
    for empty in (weapons, weapons.parent, folder(game_root), folder(game_root).parent):
        try:
            empty.rmdir()
        except OSError:
            pass  # missing, or holds something that is not ours
    return had_gun


def sync(game_root: Path, game: games.Game, enabled: bool) -> str:
    """Make the game's gun follow the setting and say what happened, for the status line."""
    if game.key not in SUPPORTED or not enabled:
        removed = remove(game_root, game)
        return "Full 3D portal gun removed." if removed else ""
    result = full_gun.build_for_game(game_root)
    if result is None:
        removed = remove(game_root, game)
        return ("This game's portal gun is not one the launcher knows, so it keeps its own gun." +
                (" The full gun was removed." if removed else ""))
    _recipe, built = result
    changed = not installed(game_root)
    for suffix in SUFFIXES:
        path = _gun_file(game_root, suffix)
        payload = built[suffix]
        if not path.is_file() or path.read_bytes() != payload:
            _write(path, payload)
            changed = True
    if not installed(game_root):
        _write(folder(game_root) / MARKER, MARKER_TEXT.encode("utf-8"))
    return "Full 3D portal gun built from the game's own models." if changed else ""
