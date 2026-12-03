"""Put the launcher-built full portal gun into a game, or take it out again.

The gun is built from the game's own models (full_gun.py) and stored as one VPK of our own in a
DLC folder of our own, <mod>_dlc<N> next to the game's folder. The engine mounts <mod>_dlc1,
_dlc2, ... up to the first missing number, the newest one first, so the gun overrides the game's
own gun and any pack installed before it (the HD collection lives in portal2_dlc3). A mod's addons
folder is not mounted for content. Both were checked in all four games on 2026-12-03.

No game file is overwritten: removing the gun deletes our own files again. Mel is never touched:
its gun is already whole.

The engine keeps its sound cache in the newest DLC folder and spends about a minute rebuilding it
when that folder has none, so the cache of the folder below is copied in. Because a missing number
stops the mounting, a folder of ours that has a newer DLC folder above it is emptied but kept.
"""
from __future__ import annotations

from pathlib import Path
import hashlib
import os
import shutil
import tempfile

try:
    from . import full_gun, games, source_model as sm
except ImportError:  # python -m tools.full_gun_install
    from tools import full_gun, games, source_model as sm


SUPPORTED = frozenset({games.PORTAL2.key, games.ALIVE_AND_KICKING.key, games.PORTAL_RELOADED.key,
                       games.THINKING_WITH_TIME_MACHINE.key})
VPK_NAME = "pak01_dir.vpk"
MARKER = "portal2vr_full_gun.txt"
MARKER_TEXT = ("This folder holds the full 3D portal gun of Portal 2 VR Enriched. The launcher built it from\n"
               "this game's own models. Turn off \"Full 3D portal gun\" in the launcher, or use Restore\n"
               "original files, to remove it.\n")
ENTRY_STEM = full_gun.MODEL_DIR + "v_portalgun"
SOUND_CACHE = Path("maps") / "soundcache"
MAX_DLC = 99  # far beyond any real install; ours is looked for past a gap too


def _dlc(game_root: Path, game: games.Game, number: int) -> Path:
    return Path(game_root) / f"{game.game_folder}_dlc{number}"


def mounted_dlc(game_root: Path, game: games.Game) -> list[Path]:
    """The DLC folders the engine mounts, oldest first: _dlc1 up to the first missing number."""
    folders = []
    while _dlc(game_root, game, len(folders) + 1).exists():
        folders.append(_dlc(game_root, game, len(folders) + 1))
    return folders


def find(game_root: Path, game: games.Game) -> Path | None:
    """Our DLC folder: the one holding our marker."""
    for number in range(1, MAX_DLC + 1):
        folder = _dlc(game_root, game, number)
        if (folder / MARKER).is_file():
            return folder
    return None


def _ours(path: Path) -> bool:
    """A file at our VPK's place is ours when it is a VPK holding only gun files we write."""
    try:
        entries = sm.Vpk(path).entries
    except (OSError, ValueError):
        return False
    return bool(entries) and all(name.startswith(ENTRY_STEM) for name in entries)


def _engine_cache(item: Path, folder: Path) -> bool:
    """Files the engine writes into the newest DLC folder: its sound cache and map manifests."""
    try:
        relative = item.relative_to(folder / SOUND_CACHE)
    except ValueError:
        return False
    return item.is_file() and len(relative.parts) == 1 and item.suffix in (".cache", ".manifest")


def _own_file(item: Path, folder: Path) -> bool:
    """Our marker and VPK, and the temporary files an interrupted write of them leaves."""
    if item.parent != folder:
        return False
    return item.name in (MARKER, VPK_NAME) or (item.suffix == ".tmp" and item.name.startswith((MARKER + ".", VPK_NAME + ".")))


def _foreign(folder: Path) -> list[Path]:
    """Files in our folder that neither we nor the engine's sound cache put there."""
    return [item for item in folder.rglob("*")
            if item.is_file() and not _own_file(item, folder) and not _engine_cache(item, folder)]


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


def _copy_sound_cache(game_root: Path, game: games.Game, folder: Path) -> None:
    """Give our folder, when it is the newest, the sound cache of the folder below, so the next
    start skips the rebuild. A cache the engine cannot use is simply rebuilt."""
    mounted = mounted_dlc(game_root, game)
    if not mounted or mounted[-1] != folder:
        return  # the engine keeps its cache in the newest folder, and that is not ours
    target = folder / SOUND_CACHE
    if any(target.glob("_master*.cache")):
        return
    for source in list(reversed(mounted[:-1])) + [Path(game_root) / game.game_folder]:
        caches = sorted((source / SOUND_CACHE).glob("_master*.cache"))
        if caches:
            target.mkdir(parents=True, exist_ok=True)
            for cache in caches:
                shutil.copyfile(cache, target / cache.name)
            return


def _number(folder: Path) -> int:
    return int(folder.name.rsplit("_dlc", 1)[1])


def _release(game_root: Path, game: games.Game, folder: Path) -> None:
    """Take our files out of our folder. The folder goes too, unless that would leave a gap below
    a newer DLC folder or it holds files that are not ours; then it stays, without our marker
    when someone else's files are in it."""
    for item in list(folder.iterdir()):
        if _own_file(item, folder) and item.name != MARKER:
            item.unlink()
    cache = folder / SOUND_CACHE
    if cache.is_dir():
        for item in cache.iterdir():
            if _engine_cache(item, folder):
                item.unlink()
    for empty in (cache, cache.parent):
        try:
            empty.rmdir()
        except OSError:
            pass
    if _foreign(folder):
        (folder / MARKER).unlink(missing_ok=True)
        return
    if _dlc(game_root, game, _number(folder) + 1).exists():
        return  # kept, with our marker, so the next install reuses it
    (folder / MARKER).unlink(missing_ok=True)
    try:
        folder.rmdir()
    except OSError:
        pass  # empty folders someone made inside; harmless


def remove(game_root: Path, game: games.Game) -> bool:
    """Delete our gun from the game; True when there was one. A VPK of someone else's at our
    place (an HD pack copied over our folder, say) is never touched."""
    folder = find(game_root, game)
    if folder is None:
        return False
    vpk = folder / VPK_NAME
    had_gun = vpk.is_file() and _ours(vpk)
    if vpk.exists() and not had_gun:
        (folder / MARKER).unlink()  # the folder is theirs now
        return False
    _release(game_root, game, folder)
    return had_gun


def _folder_for_install(game_root: Path, game: games.Game) -> Path:
    """Our folder when it is still mounted and only ours, otherwise a new one at the next number."""
    folder = find(game_root, game)
    if folder is not None:
        vpk = folder / VPK_NAME
        usable = (folder in mounted_dlc(game_root, game) and not _foreign(folder) and
                  (not vpk.exists() or (vpk.is_file() and _ours(vpk))))
        if usable:
            return folder
        if vpk.exists() and not (vpk.is_file() and _ours(vpk)):
            (folder / MARKER).unlink()
        else:
            _release(game_root, game, folder)
            (folder / MARKER).unlink(missing_ok=True)
    folder = _dlc(game_root, game, len(mounted_dlc(game_root, game)) + 1)
    folder.mkdir()
    _write(folder / MARKER, MARKER_TEXT.encode("utf-8"))
    return folder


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
    recipe, built = result
    payload = sm.write_vpk({ENTRY_STEM + suffix: data for suffix, data in built.items()})
    folder = _folder_for_install(game_root, game)
    vpk = folder / VPK_NAME
    _copy_sound_cache(game_root, game, folder)
    if vpk.is_file() and hashlib.sha256(vpk.read_bytes()).digest() == hashlib.sha256(payload).digest():
        return ""
    _write(vpk, payload)
    return "Full 3D portal gun built from the game's own models."
