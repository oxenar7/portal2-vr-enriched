"""The menu logo fallback for a game Steam has no library logo for (Thinking with Time Machine)."""
import struct
import tempfile
import unittest
import zlib
from pathlib import Path

from tools import game_logo, source_model as sm


def vtf(fmt, width, height, top, smaller=(), low=b"", low_fmt=-1, low_size=(0, 0), minor=2):
    """A VTF with the given largest mip and smaller mips (largest first, as the format counts)."""
    mips = 1 + len(smaller)
    header = 80
    image = b"".join(reversed(smaller)) + top
    data = bytearray(header)
    data[:4] = b"VTF\0"
    struct.pack_into("<III", data, 4, 7, minor, header)
    struct.pack_into("<HHIHH", data, 16, width, height, 0, 1, 0)
    struct.pack_into("<iBiBB", data, 52, fmt, mips, low_fmt, *low_size)
    struct.pack_into("<H", data, 63, 1)
    if minor >= 3:
        data = bytearray(data) + bytes(16)
        start = len(data)
        struct.pack_into("<I", data, 68, 2)
        struct.pack_into("<3sBI", data, 80, b"\x01\x00\x00", 0, 80 + 16)  # low-res resource
        struct.pack_into("<3sBI", data, 88, game_logo.IMAGE_DATA_RESOURCE, 0, start + len(low))
        struct.pack_into("<I", data, 12, start)
        return bytes(data) + low + image
    return bytes(data) + low + image


def png_pixels(data):
    """RGBA rows of a PNG written by game_logo.png (filter 0, one IDAT)."""
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    width, height = struct.unpack(">II", data[16:24])
    length = struct.unpack(">I", data[33:37])[0]
    raw = zlib.decompress(data[41:41 + length])
    stride = width * 4 + 1
    return width, height, b"".join(raw[y * stride + 1:(y + 1) * stride] for y in range(height))


# One DXT5 block: alpha 255 -> 0 ramp, colour red (index 0) and blue (index 1).
RED, BLUE = 0xF800, 0x001F
DXT5_ALPHA = bytes((255, 0)) + (1 << 3 | 1 << 45).to_bytes(6, "little")  # texels 1 and 15: 0, others 255
DXT5_COLOUR = struct.pack("<HHI", RED, BLUE, 0b01 << 30)  # texel 15 is blue, the rest red
DXT5_BLOCK = DXT5_ALPHA + DXT5_COLOUR


class VtfTests(unittest.TestCase):
    def test_dxt5_block(self):
        width, height, rgba = game_logo.vtf_rgba(vtf(15, 4, 4, DXT5_BLOCK))
        self.assertEqual((width, height), (4, 4))
        self.assertEqual(bytes(rgba[0:4]), bytes((255, 0, 0, 255)))
        self.assertEqual(bytes(rgba[60:64]), bytes((0, 0, 255, 0)))
        self.assertEqual(rgba[4 * 1 + 3], 0)  # texel 1 uses alpha index 1 (0)

    def test_dxt1_transparent_only_with_one_bit_alpha(self):
        block = struct.pack("<HHI", BLUE, RED, 0xFFFFFFFF)  # c0 <= c1: index 3 is the black/clear one
        for fmt, alpha in ((13, 255), (20, 0)):
            _, _, rgba = game_logo.vtf_rgba(vtf(fmt, 4, 4, block))
            self.assertEqual(bytes(rgba[0:4]), bytes((0, 0, 0, alpha)), fmt)

    def test_dxt3_alpha(self):
        block = (15).to_bytes(8, "little") + struct.pack("<HHI", RED, BLUE, 0)
        _, _, rgba = game_logo.vtf_rgba(vtf(14, 4, 4, block))
        self.assertEqual(rgba[3], 255)
        self.assertEqual(rgba[7], 0)

    def test_bgra_and_partial_blocks(self):
        pixels = bytes((10, 20, 30, 40)) * 6
        _, _, rgba = game_logo.vtf_rgba(vtf(12, 3, 2, pixels))
        self.assertEqual(bytes(rgba[:4]), bytes((30, 20, 10, 40)))
        # A 2x2 DXT5 image still takes one 4x4 block; texels outside are dropped.
        width, height, rgba = game_logo.vtf_rgba(vtf(15, 2, 2, DXT5_BLOCK))
        self.assertEqual((width, height, len(rgba)), (2, 2, 16))

    def test_largest_mip_comes_last(self):
        # 4x4, 2x2 and 1x1 mips (one block each) after a 4x4 DXT1 thumbnail (8 bytes).
        data = vtf(15, 4, 4, DXT5_BLOCK, smaller=[bytes(16), bytes(16)], low=bytes(8), low_fmt=13,
                   low_size=(4, 4))
        _, _, rgba = game_logo.vtf_rgba(data)
        self.assertEqual(bytes(rgba[0:4]), bytes((255, 0, 0, 255)))

    def test_resource_dictionary(self):
        low = bytes(8)
        _, _, rgba = game_logo.vtf_rgba(vtf(15, 4, 4, DXT5_BLOCK, low=low, minor=3))
        self.assertEqual(bytes(rgba[0:4]), bytes((255, 0, 0, 255)))

    def test_rejects(self):
        cases = {
            "not a vtf": b"PNG" + bytes(100),
            "format": vtf(24, 4, 4, bytes(64)),
            "truncated": vtf(15, 8, 8, DXT5_BLOCK),
            "too big": vtf(15, 8192, 4, b""),
        }
        for name, data in cases.items():
            with self.subTest(name), self.assertRaises(game_logo.UnsupportedTexture):
                game_logo.vtf_rgba(data)

    def test_png_round_trip(self):
        rgba = bytes(range(2 * 3 * 4))
        self.assertEqual(png_pixels(game_logo.png(2, 3, rgba)), (2, 3, rgba))


class MenuLogoTests(unittest.TestCase):
    def setUp(self):
        game_logo._menu_logo.cache_clear()
        self.addCleanup(game_logo._menu_logo.cache_clear)
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.install = Path(self.temp.name)
        self.content = self.install / "TWTM"
        self.content.mkdir()

    def test_from_the_game_vpk(self):
        (self.content / "pak01_dir.vpk").write_bytes(sm.write_vpk({game_logo.MENU_LOGO: vtf(15, 4, 4, DXT5_BLOCK)}))
        width, height, rgba = png_pixels(game_logo.menu_logo_png(self.install, "TWTM"))
        self.assertEqual((width, height), (4, 4))
        self.assertEqual(rgba[:4], bytes((255, 0, 0, 255)))

    def test_loose_file_wins(self):
        (self.content / "pak01_dir.vpk").write_bytes(sm.write_vpk({game_logo.MENU_LOGO: vtf(15, 4, 4, DXT5_BLOCK)}))
        loose = self.content / game_logo.MENU_LOGO
        loose.parent.mkdir(parents=True)
        loose.write_bytes(vtf(12, 1, 1, bytes((1, 2, 3, 4))))
        self.assertEqual(png_pixels(game_logo.menu_logo_png(self.install, "TWTM")), (1, 1, bytes((3, 2, 1, 4))))

    def test_none_without_a_readable_logo(self):
        self.assertIsNone(game_logo.menu_logo_png(self.install, "TWTM"))
        self.assertIsNone(game_logo.menu_logo_png(self.install, "missing"))
        (self.content / "pak01_dir.vpk").write_bytes(b"not a vpk")
        (self.content / "pak02_dir.vpk").write_bytes(sm.write_vpk({game_logo.MENU_LOGO: b"VTF\0broken"}))
        game_logo._menu_logo.cache_clear()
        self.assertIsNone(game_logo.menu_logo_png(self.install, "TWTM"))


if __name__ == "__main__":
    unittest.main()
