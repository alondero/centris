"""Tests for extracting a classic Mac Finder application icon from a resource fork."""
import dataclasses
import os
import struct
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

from centris import config, gen, icon
from centris.layout import Layout


def resource_fork(resources):
    data = b"".join(struct.pack(">I", len(d)) + d for _, _, d in resources)
    types = {}
    offset = 0
    for t, i, d in resources:
        types.setdefault(t, []).append((i, offset))
        offset += 4 + len(d)
    type_list = struct.pack(">H", len(types) - 1)
    refs = b""
    ref_base = 2 + 8 * len(types)
    for t, items in types.items():
        type_list += t + struct.pack(">HH", len(items) - 1, ref_base + len(refs))
        for i, off in items:
            refs += struct.pack(">hHI", i, 0xFFFF, off) + b"\0\0\0\0"
    body = type_list + refs
    map_header = b"\0" * 24 + struct.pack(">HH", 28, 28 + len(body))
    rmap = map_header + body
    return struct.pack(">IIII", 256, 256 + len(data), len(data), len(rmap)) + b"\0" * 240 + data + rmap


def bndl(signature, fref_pairs, icon_pairs):
    out = bytearray(signature + struct.pack(">HH", 0, 1))
    for rtype, pairs in ((b"FREF", fref_pairs), (b"ICN#", icon_pairs)):
        out += rtype + struct.pack(">H", len(pairs) - 1)
        for local_id, resource_id in pairs:
            out += struct.pack(">hh", local_id, resource_id)
    return bytes(out)


def fref(file_type, local_id):
    return file_type + struct.pack(">h", local_id) + b"\0"


def icon_list(width, height, set_pixels=(), mask_clear=(), bitmap_bit=1):
    row_bytes = (width + 7) // 8
    n = row_bytes * height
    bits = bytearray(n)
    mask = bytearray(b"\xFF" * n)
    for x, y in set_pixels:
        if bitmap_bit:
            bits[y * row_bytes + (x >> 3)] |= 0x80 >> (x & 7)
    for x, y in mask_clear:
        mask[y * row_bytes + (x >> 3)] &= ~(0x80 >> (x & 7)) & 0xFF
    return bytes(bits + mask)


def indexed(depth, width, height, pixels):
    data = bytearray()
    for y in range(height):
        if depth == 8:
            data += bytes(pixels[y * width:(y + 1) * width])
        else:
            for x in range(0, width, 2):
                hi = pixels[y * width + x] & 0xF
                lo = pixels[y * width + x + 1] & 0xF
                data.append((hi << 4) | lo)
    return bytes(data)


def rle_literal(data):
    out = bytearray()
    for off in range(0, len(data), 128):
        chunk = data[off:off + 128]
        out.append(len(chunk) - 1)
        out += chunk
    return bytes(out)


def rle_solid(value, count):
    out = bytearray()
    while count:
        n = min(130, count)
        if n >= 3:
            out += bytes((0x80 + n - 3, value))
        else:
            out += bytes((n - 1,)) + bytes((value,)) * n
        count -= n
    return bytes(out)


def icns_element(etype, payload):
    return etype + struct.pack(">I", len(payload) + 8) + payload


class IconExtractTest(unittest.TestCase):
    def test_bundle_selects_application_icon_family(self):
        # BNDL: document FREF 128 -> local 0 -> ICN# 128; APPL FREF 208 -> local 2 -> ICN# 200.
        bundle = bndl(b"TEST", [(0, 128), (2, 208)], [(0, 128), (2, 200)])
        decoy8 = indexed(8, 32, 32, [0] * (32 * 32))
        pixels32 = [0] * (32 * 32)
        pixels32[0] = 5      # yellow in the standard 8-bit palette
        color32 = indexed(8, 32, 32, pixels32)
        pixels16 = [0] * (16 * 16)
        pixels16[1] = 1      # FCF305 in the standard 4-bit palette
        color16 = indexed(4, 16, 16, pixels16)
        fork = resource_fork([
            (b"BNDL", 128, bundle),
            (b"FREF", 128, fref(b"DOCU", 0)),
            (b"FREF", 208, fref(b"APPL", 2)),
            (b"ICN#", 128, icon_list(32, 32)),
            (b"ICN#", 200, icon_list(32, 32, mask_clear={(1, 0)})),
            (b"icl8", 128, decoy8),
            (b"icl8", 200, color32),
            (b"ics#", 200, icon_list(16, 16)),
            (b"ics4", 200, color16),
        ])
        images = icon.application_icon(fork)
        self.assertEqual([(im.width, im.height) for im in images], [(16, 16), (32, 32)])
        im32 = images[1]
        self.assertEqual(tuple(im32.rgba[0:4]), (255, 255, 0, 255))
        self.assertEqual(im32.rgba[7], 0)
        self.assertEqual(tuple(im32.rgba[8:12]), (255, 255, 255, 255))
        im16 = images[0]
        self.assertEqual(tuple(im16.rgba[0:4]), (255, 255, 255, 255))
        self.assertEqual(tuple(im16.rgba[4:8]), (0xFC, 0xF3, 0x05, 255))

    def test_monochrome_icon_uses_bits_and_mask(self):
        bits = bytearray(128)
        bits[0] = 0x80  # (0,0) black
        bits[8] = 0x40  # (1,2) black, mask set
        mask = bytearray(b"\xFF" * 128)
        mask[8] &= 0xBF  # (1,2) transparent
        mono32 = bytes(bits + mask)
        fork = resource_fork([(b"ICN#", 128, mono32)])
        images = icon.application_icon(fork)
        self.assertEqual([(im.width, im.height) for im in images], [(32, 32)])
        rgba = images[0].rgba
        self.assertEqual(tuple(rgba[0:4]), (0, 0, 0, 255))
        self.assertEqual(tuple(rgba[4:8]), (255, 255, 255, 255))
        off = (2 * 32 + 1) * 4
        self.assertEqual(tuple(rgba[off:off + 4]), (0, 0, 0, 0))

    def test_icns_elements_decode_32bit_rle_with_8bit_mask(self):
        n = 32 * 32
        il32 = rle_solid(0x12, n) + rle_solid(0x34, n) + rle_solid(0x56, n)
        l8mk = bytes([128] + [255] * (n - 1))
        payload = (icns_element(b"il32", il32) + icns_element(b"l8mk", l8mk)
                   + icns_element(b"ICN#", icon_list(32, 32)))
        data = b"icns" + struct.pack(">I", len(payload) + 8) + payload
        fork = resource_fork([(b"icns", 128, data)])
        images = icon.application_icon(fork)
        self.assertEqual([(im.width, im.height) for im in images], [(32, 32)])
        rgba = images[0].rgba
        self.assertEqual(tuple(rgba[0:4]), (0x12, 0x34, 0x56, 128))
        self.assertEqual(tuple(rgba[4:8]), (0x12, 0x34, 0x56, 255))

    def test_icns_it32_skips_four_byte_prefix(self):
        width = height = 128
        n = width * height
        it32 = b"\0\0\0\0" + rle_solid(1, n) + rle_solid(2, n) + rle_solid(3, n)
        t8mk = bytes([200]) * n
        payload = icns_element(b"it32", it32) + icns_element(b"t8mk", t8mk)
        data = payload
        fork = resource_fork([(b"icns", 128, data)])
        images = icon.application_icon(fork)
        self.assertEqual([(im.width, im.height) for im in images], [(128, 128)])
        self.assertEqual(tuple(images[0].rgba[0:4]), (1, 2, 3, 200))

    def test_icns_rle_literal_runs(self):
        plane = bytes(range(256)) * 4
        il32 = rle_literal(plane) * 3
        l8mk = bytes([255]) * 1024
        payload = icns_element(b"il32", il32) + icns_element(b"l8mk", l8mk)
        fork = resource_fork([(b"icns", 128, payload)])
        images = icon.application_icon(fork)
        self.assertEqual([(im.width, im.height) for im in images], [(32, 32)])
        self.assertEqual(tuple(images[0].rgba[0:4]), (0, 0, 0, 255))
        self.assertEqual(tuple(images[0].rgba[4:8]), (1, 1, 1, 255))

    def test_icns_rgb_without_8bit_mask_uses_1bit_mask(self):
        n = 32 * 32
        il32 = rle_solid(0x10, n) + rle_solid(0x20, n) + rle_solid(0x30, n)
        payload = icns_element(b"il32", il32) + icns_element(
            b"ICN#", icon_list(32, 32, mask_clear={(0, 0), (3, 4)}))
        data = b"icns" + struct.pack(">I", len(payload) + 8) + payload
        fork = resource_fork([(b"icns", 128, data)])
        images = icon.application_icon(fork)
        self.assertEqual([(im.width, im.height) for im in images], [(32, 32)])
        rgba = images[0].rgba
        self.assertEqual(tuple(rgba[0:4]), (0x10, 0x20, 0x30, 0))
        self.assertEqual(tuple(rgba[4:8]), (0x10, 0x20, 0x30, 255))
        off = (4 * 32 + 3) * 4
        self.assertEqual(rgba[off + 3], 0)

    def test_icns_uncompressed_32bit_argb_pixels(self):
        n = 16 * 16
        payload = icns_element(b"is32", bytes((128, 10, 20, 30)) * n)
        fork = resource_fork([(b"icns", 128, payload)])
        images = icon.application_icon(fork)
        self.assertEqual([(im.width, im.height) for im in images], [(16, 16)])
        self.assertEqual(tuple(images[0].rgba[0:4]), (10, 20, 30, 128))

    def test_icns_uncompressed_32bit_xrgb_pixels_are_opaque(self):
        n = 16 * 16
        payload = icns_element(b"is32", bytes((0, 40, 50, 60)) * n)
        fork = resource_fork([(b"icns", 128, payload)])
        images = icon.application_icon(fork)
        self.assertEqual([(im.width, im.height) for im in images], [(16, 16)])
        self.assertEqual(tuple(images[0].rgba[0:4]), (40, 50, 60, 255))

    def test_custom_icon_is_fallback_without_bundle(self):
        mono = icon_list(32, 32, set_pixels={(31, 31)})
        fork = resource_fork([(b"ICN#", -16455, mono)])
        images = icon.application_icon(fork)
        self.assertEqual(len(images), 1)
        self.assertEqual(tuple(images[0].rgba[(31 * 32 + 31) * 4:][:4]), (0, 0, 0, 255))

    def test_missing_or_malformed_fork_has_no_icon(self):
        self.assertEqual(icon.application_icon(b""), [])
        self.assertEqual(icon.application_icon(b"not a resource fork"), [])
        fork = resource_fork([(b"ICN#", 128, b"too short")])
        self.assertEqual(icon.application_icon(fork), [])

    def test_generated_game_embeds_icon_images(self):
        color = indexed(8, 32, 32, [5] * (32 * 32))
        fork = resource_fork([
            (b"BNDL", 128, bndl(b"TEST", [(0, 128)], [(0, 128)])),
            (b"FREF", 128, fref(b"APPL", 0)),
            (b"ICN#", 128, icon_list(32, 32)),
            (b"icl8", 128, color),
            (b"ics#", 128, icon_list(16, 16)),
        ])
        with tempfile.TemporaryDirectory() as tmp:
            with open(os.path.join(tmp, "game.toml"), "w", encoding="utf-8") as f:
                f.write('[game]\nname = "Test Game"\nexe = "testgame"\n')
            game = config.load(tmp)
            fork_path = os.path.join(tmp, "app.rsrc")
            with open(fork_path, "wb") as f:
                f.write(fork)
            out = os.path.join(tmp, "gen")
            gen.write_common(gen.Writer(out), game, Layout(), [], fork_path)
            with open(os.path.join(out, "game.c"), encoding="utf-8") as f:
                text = f.read()
        self.assertIn("static const RtIcon rt_app_icons[] = {", text)
        self.assertIn("{ 16, 16, rt_app_icon_0 },", text)
        self.assertIn("{ 32, 32, rt_app_icon_1 },", text)
        self.assertIn(".icons = rt_app_icons,", text)
        self.assertIn(".icon_count = 2,", text)

    def test_a_build_without_the_original_takes_its_icon_from_the_players_copy(self):
        fork = resource_fork([(b"ICN#", 128, icon_list(32, 32, [(3, 4)]))])
        rgba = icon.application_icon(fork)[0].rgba
        with tempfile.TemporaryDirectory() as tmp:
            with open(os.path.join(tmp, "game.toml"), "w", encoding="utf-8") as f:
                f.write('[game]\nname = "Test Game"\n')
            fork_path = os.path.join(tmp, "app.rsrc")
            with open(fork_path, "wb") as f:
                f.write(fork)
            for window_icon in (True, False):
                game = dataclasses.replace(config.load(tmp), embed_original=False, window_icon=window_icon)
                gen.write_common(gen.Writer(tmp), game, Layout(), [], fork_path)
                with open(os.path.join(tmp, gen.ORIGINAL_BIN), "rb") as f:
                    self.assertEqual(f.read().endswith(rgba), window_icon)
                with open(os.path.join(tmp, "game.c"), encoding="utf-8") as f:
                    self.assertIn(f".icon_count = {int(window_icon)},", f.read())


if __name__ == "__main__":
    unittest.main()
