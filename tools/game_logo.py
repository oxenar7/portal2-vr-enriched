"""The logo of a game's own main menu, for a game Steam has no library logo for.

Steam's library cache has no logo.png for Thinking with Time Machine (Valve's CDN has none
either), so its Games page card showed only its name. Every game here draws its menu title from
materials/vgui/portal2logo.vtf, which a mod replaces with its own. This reads that texture from
the player's install (the game folder's loose files, then its VPKs), decodes it in pure Python and
gives it back as PNG bytes that Tk can show. Nothing of the game's is stored or shipped.
"""
from __future__ import annotations

from functools import lru_cache
from pathlib import Path
import struct
import zlib

try:
    from . import source_model as sm
except ImportError:
    from tools import source_model as sm

MENU_LOGO = "materials/vgui/portal2logo.vtf"
MAX_SIDE = 4096
ENVMAP = 0x4000
IMAGE_DATA_RESOURCE = b"\x30\x00\x00"

# Uncompressed formats: bytes per pixel and the order of R, G, B, A (None: opaque).
_PLAIN = {0: (4, (0, 1, 2, 3)), 2: (3, (0, 1, 2, None)), 3: (3, (2, 1, 0, None)),
          12: (4, (2, 1, 0, 3)), 16: (4, (2, 1, 0, None))}
_BLOCK = {13: 8, 14: 16, 15: 16, 20: 8}  # DXT1, DXT3, DXT5, DXT1 with one-bit alpha


class UnsupportedTexture(ValueError):
    pass


def _mip_size(fmt: int, width: int, height: int) -> int:
    if fmt in _BLOCK:
        return max(1, (width + 3) // 4) * max(1, (height + 3) // 4) * _BLOCK[fmt]
    return width * height * _PLAIN[fmt][0]


def _rgb565(value: int) -> tuple[int, int, int]:
    return ((value >> 11 & 31) * 255 // 31, (value >> 5 & 63) * 255 // 63, (value & 31) * 255 // 31)


def _blocks(fmt: int, data: bytes, width: int, height: int) -> bytearray:
    out = bytearray(width * height * 4)
    size, position = _BLOCK[fmt], 0
    for top in range(0, height, 4):
        for left in range(0, width, 4):
            block = data[position:position + size]
            position += size
            colour = block[-8:]
            alpha = None
            if fmt == 15:
                a0, a1 = block[0], block[1]
                bits = int.from_bytes(block[2:8], "little")
                ramp = [a0, a1] + ([((6 - k) * a0 + (k + 1) * a1) // 7 for k in range(6)] if a0 > a1 else
                                   [((4 - k) * a0 + (k + 1) * a1) // 5 for k in range(4)] + [0, 255])
                alpha = [ramp[bits >> (3 * k) & 7] for k in range(16)]
            elif fmt == 14:
                bits = int.from_bytes(block[:8], "little")
                alpha = [(bits >> (4 * k) & 15) * 17 for k in range(16)]
            c0, c1, bits = struct.unpack("<HHI", colour)
            p0, p1 = _rgb565(c0), _rgb565(c1)
            if c0 > c1 or fmt in (14, 15):
                palette = [p0 + (255,), p1 + (255,),
                           tuple((2 * a + b) // 3 for a, b in zip(p0, p1)) + (255,),
                           tuple((a + 2 * b) // 3 for a, b in zip(p0, p1)) + (255,)]
            else:
                palette = [p0 + (255,), p1 + (255,), tuple((a + b) // 2 for a, b in zip(p0, p1)) + (255,),
                           (0, 0, 0, 0 if fmt == 20 else 255)]
            for k in range(16):
                x, y = left + (k & 3), top + (k >> 2)
                if x >= width or y >= height:
                    continue
                r, g, b, a = palette[bits >> (2 * k) & 3]
                offset = (y * width + x) * 4
                out[offset:offset + 4] = bytes((r, g, b, a if alpha is None else alpha[k]))
    return out


def _plain(fmt: int, data: bytes, width: int, height: int) -> bytearray:
    step, (r, g, b, a) = _PLAIN[fmt]
    out = bytearray(width * height * 4)
    for i in range(width * height):
        pixel = data[i * step:(i + 1) * step]
        out[i * 4:i * 4 + 4] = bytes((pixel[r], pixel[g], pixel[b], 255 if a is None else pixel[a]))
    return out


def vtf_rgba(data: bytes) -> tuple[int, int, bytearray]:
    """Width, height and RGBA pixels of the first frame of a 2D VTF's largest mip."""
    if len(data) < 64 or data[:4] != b"VTF\0":
        raise UnsupportedTexture("not a VTF")
    major, minor, header = struct.unpack_from("<III", data, 4)
    width, height, flags, frames = struct.unpack_from("<HHIH", data, 16)
    fmt, mips, low_fmt, low_width, low_height = struct.unpack_from("<iBiBB", data, 52)
    depth = struct.unpack_from("<H", data, 63)[0] if (major, minor) >= (7, 2) else 1
    if major != 7 or not 0 < width <= MAX_SIDE or not 0 < height <= MAX_SIDE or flags & ENVMAP:
        raise UnsupportedTexture("unsupported VTF layout")
    if fmt not in _BLOCK and fmt not in _PLAIN:
        raise UnsupportedTexture(f"unsupported VTF format {fmt}")
    frames, mips, depth = max(1, frames), max(1, mips), max(1, depth)
    if minor >= 3:
        count = struct.unpack_from("<I", data, 68)[0]
        start = None
        for i in range(min(count, 32)):
            tag, _, value = struct.unpack_from("<3sBI", data, 80 + 8 * i)
            if tag == IMAGE_DATA_RESOURCE:
                start = value
        if start is None:
            raise UnsupportedTexture("VTF without image data")
    else:
        start = header + (_mip_size(13, low_width, low_height) if low_fmt == 13 else 0)
    # Mips run from the smallest to the largest; each holds every frame, then every depth slice.
    for level in range(mips - 1, 0, -1):
        start += _mip_size(fmt, max(1, width >> level), max(1, height >> level)) * frames * depth
    end = start + _mip_size(fmt, width, height)
    if end > len(data):
        raise UnsupportedTexture("truncated VTF")
    pixels = data[start:end]
    return width, height, _blocks(fmt, pixels, width, height) if fmt in _BLOCK else _plain(fmt, pixels, width, height)


def png(width: int, height: int, rgba: bytes) -> bytes:
    rows = b"".join(b"\0" + bytes(rgba[y * width * 4:(y + 1) * width * 4]) for y in range(height))

    def chunk(kind: bytes, body: bytes) -> bytes:
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))


def _menu_texture(content: Path) -> bytes | None:
    loose = content / MENU_LOGO
    if loose.is_file():
        return loose.read_bytes()
    for path in sorted(content.glob("pak*_dir.vpk")):
        try:
            data = sm.Vpk(path).read(MENU_LOGO)
        except (OSError, ValueError, struct.error, sm.UnsupportedModel):
            continue
        if data is not None:
            return data
    return None


@lru_cache(maxsize=8)
def _menu_logo(content: str) -> bytes | None:
    try:
        data = _menu_texture(Path(content))
        return png(*vtf_rgba(data)) if data is not None else None
    except (OSError, ValueError, struct.error, IndexError):
        return None


def menu_logo_png(install_dir: Path, game_folder: str) -> bytes | None:
    """PNG bytes of the menu logo in <install_dir>/<game_folder>; None when it has none we can read."""
    return _menu_logo(str(Path(install_dir) / game_folder))
