"""Put the launcher-built full portal gun into a game, or take it out again.

The gun is built from the game's own models (full_gun.py) and stored as one VPK of our own that
the game mounts ahead of its own content. No game file is overwritten, so nothing needs a backup:
removing the gun deletes that one file. Mel is never touched: its gun is already whole.
"""
from __future__ import annotations

from pathlib import Path
import hashlib
import os
import tempfile

try:
    from . import full_gun, games, source_model as sm
except ImportError:  # python -m tools.full_gun_install
    from tools import full_gun, games, source_model as sm


SUPPORTED = frozenset({games.PORTAL2.key, games.ALIVE_AND_KICKING.key, games.PORTAL_RELOADED.key,
                       games.THINKING_WITH_TIME_MACHINE.key})
VPK_NAME = "portal2vr_full_gun.vpk"
ENTRY_STEM = full_gun.MODEL_DIR + "v_portalgun"


def target(game_root: Path, game: games.Game) -> Path:
    return Path(game_root) / game.game_folder / "addons" / VPK_NAME


def _ours(path: Path) -> bool:
    """A file at our path is ours when it is a VPK holding only gun files we write."""
    try:
        entries = sm.Vpk(path).entries
    except (OSError, ValueError):
        return False
    return bool(entries) and all(name.startswith(ENTRY_STEM) for name in entries)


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


def remove(game_root: Path, game: games.Game) -> bool:
    """Delete our gun from the game; True when there was one."""
    path = target(game_root, game)
    if path.is_symlink() or (path.exists() and not path.is_file()):
        raise RuntimeError(f"Unexpected item at the full gun's place: {path}")
    if not path.exists():
        return False
    if not _ours(path):
        raise RuntimeError(f"{path} is not the launcher's full gun; it was left in place")
    path.unlink()
    try:
        path.parent.rmdir()  # only when empty
    except OSError:
        pass
    return True


def sync(game_root: Path, game: games.Game, enabled: bool) -> str:
    """Make the game's gun follow the setting and say what happened, for the status line."""
    if game.key not in SUPPORTED or not enabled:
        removed = remove(game_root, game)
        return "Full 3D portal gun removed." if removed else ""
    path = target(game_root, game)
    if path.is_symlink() or (path.exists() and not (path.is_file() and _ours(path))):
        raise RuntimeError(f"{path} is not the launcher's full gun; the full gun was not installed")
    result = full_gun.build_for_game(game_root)
    if result is None:
        removed = remove(game_root, game)
        return ("This game's portal gun is not one the launcher knows, so it keeps its own gun." +
                (" The full gun was removed." if removed else ""))
    recipe, built = result
    payload = sm.write_vpk({ENTRY_STEM + suffix: data for suffix, data in built.items()})
    if path.is_file() and hashlib.sha256(path.read_bytes()).digest() == hashlib.sha256(payload).digest():
        return ""
    _write(path, payload)
    return "Full 3D portal gun built from the game's own models."
