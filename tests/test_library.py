"""Tests of the library itself that need no game: configuration, formats, layout, scaffolding.

    python -m unittest discover -s tests -v
"""
import contextlib
import hashlib
import io
import os
import re
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from unittest import mock

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

from centris import build, config, extract, gen, png, scaffold, survey, traps
from centris.formats import archive, rsrc
from centris.formats.pef import PEF
from centris.layout import Layout
from centris.m68k import decode as m68k
from centris.m68k import gen as m68k_gen
from centris.m68k.analyze import THINK_SWITCH_HELPERS, Analysis, Function
from centris.m68k.emit import emit_function
from centris.m68k.program import Program
from centris.m68k.unpack import ciphered_lzss
from centris.ppc.decode import decode as ppc_decode
from centris.ppc.emit import emit_function as ppc_emit_function
from centris.ppc.emit import fname as ppc_fname

PLAYFIELD_TOML = """
[runtime]
stage = "desktop"
screen = "640x480"
picture = "redrawn"
[runtime.playfield]
rect = [64, 88, 576, 410]
framing = "ambient"
"""
MINIMAL = '[game]\nname = "Test Game"\nexe = "testgame"\n'


def game_dir(tmp, text=MINIMAL, local=None):
    with open(os.path.join(tmp, "game.toml"), "w", encoding="utf-8") as f:
        f.write(text)
    if local:
        with open(os.path.join(tmp, "game.local.toml"), "w", encoding="utf-8") as f:
            f.write(local)
    return tmp


def resource_fork(resources):
    """Build a resource fork from [(type, id, data)], the inverse of formats.rsrc.parse."""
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


def compile_and_run_c(source):
    from centris.build import find_gcc

    gcc = find_gcc()
    with tempfile.TemporaryDirectory() as tmp:
        with open(os.path.join(tmp, "layout.h"), "w", encoding="utf-8") as f:
            f.write(Layout().c_header())
        harness = os.path.join(tmp, "harness.c")
        with open(harness, "w", encoding="utf-8") as f:
            f.write(source)
        exe = os.path.join(tmp, "harness.exe" if os.name == "nt" else "harness")
        cmd = [gcc, "-std=gnu11", "-Wall", "-Wextra", "-Wno-unused-label", "-Werror", "-I", os.path.join(ROOT, "runtime"),
               "-I", tmp, harness, os.path.join(ROOT, "runtime", "fpu.c"), "-o", exe, "-lm"]
        built = subprocess.run(cmd, capture_output=True, text=True)
        if built.returncode:
            raise AssertionError(built.stderr)
        run = subprocess.run([exe], capture_output=True, text=True)
        if run.returncode:
            raise AssertionError("%s%s (exit code %d)" % (run.stdout, run.stderr, run.returncode))
        return run.stdout


class ConfigTest(unittest.TestCase):
    def test_minimal_game_gets_defaults(self):
        with tempfile.TemporaryDirectory() as tmp:
            g = config.load(game_dir(tmp))
        self.assertEqual((g.name, g.exe, g.scale), ("Test Game", "testgame", 2))
        self.assertEqual((g.controls, g.backend, g.screen_depth), ("classic", "auto", 32))
        self.assertIsNone(g.cpu)
        self.assertEqual(g.m68k.patches, [])

    def test_code_modules(self):
        with tempfile.TemporaryDirectory() as tmp:
            g = config.load(game_dir(tmp, MINIMAL + '[[m68k.module]]\nresource = "DRVR"\nids = [5]\nentries = [0, 8]\n'
                                                    '[[m68k.module]]\nfile = "driver.bin"\n'))
            by_type, by_file = g.m68k.modules
            self.assertEqual((by_type.resource, by_type.ids, by_type.entries), ("DRVR", [5], [0, 8]))
            self.assertEqual((by_file.file, by_file.entries), (os.path.join(tmp, "driver.bin"), [0]))
        for bad in ('entries = [0]', 'file = "a"\nresource = "DRVR"', 'file = "a"\nids = [1]', 'resource = "DRIVER"',
                    'resource = "DRVR"\npacking = "zip"', 'file = "a"\npacking = "ciphered-lzss"'):
            with self.subTest(bad), tempfile.TemporaryDirectory() as tmp, self.assertRaises(config.ConfigError):
                config.load(game_dir(tmp, MINIMAL + f"[[m68k.module]]\n{bad}\n"))

    def test_packed_code_module(self):
        code = b"\x4e\x71\x4e\x71" * 5 + b"\x4e\x75"
        # four literals, a run of 16 from four bytes back, two literals
        plain = bytes([0b01101111]) + code[:4] + struct.pack(">H", 13 << 12 | 0xFFC) + b"\x4e\x75"
        packed, key = bytearray(plain[:3]), 56549
        for p in plain[3:]:
            packed.append(p ^ key >> 8)
            key = (key + packed[-1]) * 52845 + 22719 & 0xFFFF
        packed = struct.pack(">I", len(code)) + packed
        self.assertEqual(ciphered_lzss(packed), code)
        with self.assertRaises(ValueError):
            ciphered_lzss(packed[:-1])

    def test_powerpc_fragments(self):
        with tempfile.TemporaryDirectory() as tmp:
            g = config.load(game_dir(tmp, MINIMAL + '[[ppc.fragment]]\nresource = "PFRG"\nids = [5]\n'
                                                    '[[ppc.fragment]]\nresource = "Plug"\n'))
        self.assertEqual([(f.resource, f.ids) for f in g.ppc.fragments], [("PFRG", [5]), ("Plug", None)])
        for bad in ('ids = [1]', 'resource = "LONGER"', 'file = "a"'):
            with self.subTest(bad), tempfile.TemporaryDirectory() as tmp, self.assertRaises(config.ConfigError):
                config.load(game_dir(tmp, MINIMAL + f"[[ppc.fragment]]\n{bad}\n"))

    def test_null_event_interval(self):
        for value in (0, 33, 1000):
            with self.subTest(value), tempfile.TemporaryDirectory() as tmp:
                self.assertEqual(config.load(game_dir(tmp, MINIMAL + f"[runtime]\nnull_event_ms = {value}\n")).null_event_ms,
                                 value)
        with tempfile.TemporaryDirectory() as tmp, self.assertRaises(config.ConfigError):
            config.load(game_dir(tmp, MINIMAL + "[runtime]\nnull_event_ms = 1001\n"))

    def test_exe_path_matches_the_host_platform(self):
        with tempfile.TemporaryDirectory() as tmp:
            g = config.load(game_dir(tmp))
        suffix = ".exe" if os.name == "nt" else ""
        self.assertEqual(g.exe_path, os.path.join(tmp, "testgame" + suffix))

    def test_backend_choices(self):
        for backend in ("auto", "win32", "sdl2"):
            with self.subTest(backend=backend), tempfile.TemporaryDirectory() as tmp:
                g = config.load(game_dir(tmp, MINIMAL + f'[runtime]\nbackend = "{backend}"\n'))
                self.assertEqual(g.backend, backend)
        with tempfile.TemporaryDirectory() as tmp, self.assertRaises(config.ConfigError):
            config.load(game_dir(tmp, MINIMAL + '[runtime]\nbackend = "quartz"\n'))

    def test_local_file_overrides_the_source(self):
        with tempfile.TemporaryDirectory() as tmp:
            g = config.load(game_dir(tmp, MINIMAL + '[source]\narchive = "game.sit"\napp = "App"\n',
                                     local='[source]\narchive = "D:/mine/game.sit"\n'))
        self.assertEqual((g.source.archive, g.source.app), ("D:/mine/game.sit", "App"))

    def test_unknown_key_is_reported_with_its_table(self):
        with tempfile.TemporaryDirectory() as tmp, self.assertRaises(config.ConfigError) as cm:
            config.load(game_dir(tmp, MINIMAL + '[runtime]\nscal = 3\n'))
        self.assertIn("scal", str(cm.exception))
        self.assertIn("[runtime]", str(cm.exception))

    def test_patch_bytes_must_match_in_length(self):
        text = MINIMAL + '[[m68k.patch]]\naddress = 0x20000\nexpect = "4e75"\nreplace = "4e714e71"\n'
        with tempfile.TemporaryDirectory() as tmp, self.assertRaises((config.ConfigError, ValueError)):
            config.load(game_dir(tmp, text))

    def test_source_fingerprints_are_accepted_and_lower_cased(self):
        pins = (
            "6dd9804d893668f86ad69275a19b96fb12be3fd2416440ddee036a16c94ad2b8",
            "c519a738653bb2c3b714423ffb2451957acc05873ce1168585ddbd5c41594166",
        )
        text = (MINIMAL + '[source]\narchive = "game.sit"\n'
                f'rsrc_sha256 = "{pins[0].upper()}"\ndata_sha256 = "{pins[1].upper()}"\n')
        with tempfile.TemporaryDirectory() as tmp:
            g = config.load(game_dir(tmp, text))
        self.assertEqual((g.source.rsrc_sha256, g.source.data_sha256), pins)

    def test_source_fingerprints_must_be_64_hex_characters(self):
        bad_values = ("0" * 63, "g" * 64, 1234)
        for key in ("rsrc_sha256", "data_sha256"):
            for value in bad_values:
                with self.subTest(key=key, value=value), tempfile.TemporaryDirectory() as tmp:
                    text = MINIMAL + f"[source]\n{key} = {value!r}\n"
                    with self.assertRaises(config.ConfigError) as cm:
                        config.load(game_dir(tmp, text))
                    self.assertIn(key, str(cm.exception))

    def test_screen_depth_is_validated(self):
        with tempfile.TemporaryDirectory() as tmp, self.assertRaises(config.ConfigError):
            config.load(game_dir(tmp, MINIMAL + '[runtime]\nscreen_depth = 5\n'))

    def test_fixed_screen_size_is_parsed(self):
        with tempfile.TemporaryDirectory() as tmp:
            default = config.load(game_dir(tmp))
            fixed = config.load(game_dir(tmp, MINIMAL + '[runtime]\nscreen = "640x480"\n'))
        self.assertIsNone(default.screen)
        self.assertEqual(fixed.screen, (640, 480))

    def test_fixed_screen_size_is_validated(self):
        bad = ('"640"', '"640x"', '"x480"', '"320x240"', '"4096x480"', '"640x4096"', '"640*480"', '640')
        for value in bad:
            with self.subTest(value=value), tempfile.TemporaryDirectory() as tmp:
                with self.assertRaises(config.ConfigError) as cm:
                    config.load(game_dir(tmp, MINIMAL + f'[runtime]\nscreen = {value}\n'))
                self.assertIn("screen", str(cm.exception))

    def test_fixed_screen_size_reaches_generated_rt_game(self):
        for text, expected in ((MINIMAL, (0, 0)), (MINIMAL + '[runtime]\nscreen = "800x600"\n', (800, 600))):
            with self.subTest(expected=expected), tempfile.TemporaryDirectory() as tmp:
                g = config.load(game_dir(tmp, text))
                out = os.path.join(tmp, "gen")
                gen.write_common(gen.Writer(out), g, Layout(), [], os.path.join(tmp, "app.rsrc"))
                with open(os.path.join(out, "game.c"), encoding="utf-8") as f:
                    c = f.read()
            self.assertIn(f".screen_w = {expected[0]},", c)
            self.assertIn(f".screen_h = {expected[1]},", c)

    def test_presentation_keys_are_parsed(self):
        with tempfile.TemporaryDirectory() as tmp:
            g = config.load(game_dir(tmp, MINIMAL + """
[runtime]
stage = "desktop"
accent = "#C9A24B"
[[runtime.dock]]
window = "Map"
edge = "fill"
[[runtime.cursor]]
id = 130
image = "art/cross.png"
hotspot = [7.5, 8]
[[runtime.preference]]
menu = "Options"
item = "Instant Advice"
default = true
"""))
        self.assertEqual((g.stage, g.accent, g.docks), ("desktop", 0xC9A24B, [config.Dock("Map", "fill")]))
        self.assertEqual(g.cursors, [config.Cursor(130, os.path.join(tmp, "art/cross.png"), (7.5, 8))])
        self.assertEqual(g.preferences, [config.Preference("Options", "Instant Advice", "Instant Advice", None, True)])

    def test_playfield_is_parsed_and_reaches_the_runtime(self):
        with tempfile.TemporaryDirectory() as tmp:
            g = config.load(game_dir(tmp, MINIMAL + PLAYFIELD_TOML))
            out = os.path.join(tmp, "gen")
            gen.write_common(gen.Writer(out), g, Layout(), [], os.path.join(tmp, "app.rsrc"))
            with open(os.path.join(out, "game.c"), encoding="utf-8") as f:
                c = f.read()
        self.assertEqual((g.playfield, g.picture), (config.Playfield((64, 88, 576, 410), "ambient"), "redrawn"))
        for field in (".playfield = { 64, 88, 576, 410 },", ".framing = 1,", ".picture = 3,"):
            self.assertIn(field, c)

    def test_playfield_mistakes_are_named(self):
        changes = {
            ('stage = "desktop"', 'stage = "windows"'): "desktop",
            ('screen = "640x480"\n', ""): "screen",
            ("[64, 88, 576, 410]", "[64, 88, 576]"): "rect",
            ("[64, 88, 576, 410]", "[64, 8, 576, 410]"): "rect",
            ("[64, 88, 576, 410]", "[64, 88, 700, 410]"): "rect",
            ('"ambient"', '"tv"'): "framing",
            ('"redrawn"', '"crt"'): "picture",
        }
        for (old, new), complaint in changes.items():
            with self.subTest(new=new), tempfile.TemporaryDirectory() as tmp, self.assertRaisesRegex(config.ConfigError, complaint):
                self.assertIn(old, PLAYFIELD_TOML)
                config.load(game_dir(tmp, MINIMAL + PLAYFIELD_TOML.replace(old, new)))

    def test_preference_keys_differ_between_menus_and_similar_names(self):
        names = [("Options", "Sound"), ("World", "Sound"), ("Options", "Sound!"), ("Options", "x" * 80), ("Options", "x" * 81)]
        keys = gen.preference_keys([config.Preference(menu, item, item, None, None) for menu, item in names])
        self.assertEqual(keys[:3], ["gameplay.options_sound", "gameplay.world_sound", "gameplay.options_sound_2"])
        self.assertEqual(len(set(keys)), len(names))
        self.assertLess(max(map(len, keys)), 64)

    def test_presentation_mistakes_are_named(self):
        bad = {
            '[runtime]\nstage = "one"\n': "stage",
            '[runtime]\nstage = "desktop"\nbackend = "win32"\n': "sdl2",
            '[runtime]\naccent = "gold"\n': "accent",
            '[[runtime.dock]]\nwindow = "Map"\nedge = "top"\n': "edge",
            '[[runtime.dock]]\nwindow = "Map"\nedge = "left"\n': "fill",
            '[[runtime.cursor]]\nid = 1\nimage = "a.png"\nhotspot = [1]\n': "hotspot",
            '[[runtime.cursor]]\nid = 1\nhotspot = [1, 1]\n': "image",
            '[[runtime.preference]]\nmenu = "Options"\n': "item",
            '[[runtime.preference]]\nmenu = "Options"\nitem = "\u6f22"\n': "characters",
            '[[runtime.preference]]\nmenu = "A"\nitem = "B"\n[[runtime.preference]]\nmenu = "a"\nitem = "b"\n': "twice",
        }
        for text, complaint in bad.items():
            with self.subTest(text=text), tempfile.TemporaryDirectory() as tmp, \
                    self.assertRaisesRegex(config.ConfigError, complaint):
                config.load(game_dir(tmp, MINIMAL + text))

    def test_cursor_art_is_keyed_by_the_original_pointer(self):
        record = bytes(range(68))
        fork = resource_fork([(b"CURS", 130, record), (b"crsr", 130, b"\1" * 20 + record + b"\2" * 40), (b"crsr", 131, b"\3" * 120)])
        self.assertEqual(gen.cursor_keys(fork, 130), [zlib.crc32(record)])
        self.assertEqual(gen.cursor_keys(fork, 131), [zlib.crc32(b"\3" * 68)])
        self.assertEqual(gen.cursor_keys(fork, 132), [])

    def test_png_filters_are_undone(self):
        rows = [b"\1\x0a\x14\x1e\xff\1\1\1\0", b"\2\1\1\1\0\1\1\1\0"]
        header = struct.pack(">IIBBBBB", 2, 2, 8, 6, 0, 0, 0)
        data = b"\x89PNG\r\n\x1a\n"
        for tag, body in ((b"IHDR", header), (b"IDAT", zlib.compress(b"".join(rows))), (b"IEND", b"")):
            data += struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "a.png")
            with open(path, "wb") as f:
                f.write(data)
            width, height, rgba = png.read_rgba(path)
            with open(path, "wb") as f:
                f.write(data[:40])
            with self.assertRaises(png.PngError):
                png.read_rgba(path)
        self.assertEqual((width, height), (2, 2))
        self.assertEqual(rgba, bytes([10, 20, 30, 255, 11, 21, 31, 255, 11, 21, 31, 255, 12, 22, 32, 255]))

    def test_an_empty_png_is_refused(self):
        for size in ((0, 2), (2, 0)):
            body = b"IHDR" + struct.pack(">IIBBBBB", *size, 8, 6, 0, 0, 0)
            data = b"\x89PNG\r\n\x1a\n" + struct.pack(">I", 13) + body + struct.pack(">I", zlib.crc32(body))
            with self.subTest(size=size), tempfile.TemporaryDirectory() as tmp:
                path = os.path.join(tmp, "a.png")
                with open(path, "wb") as f:
                    f.write(data)
                with self.assertRaisesRegex(png.PngError, "empty"):
                    png.read(path)

    def test_missing_source_explains_what_to_provide(self):
        with tempfile.TemporaryDirectory() as tmp, mock.patch.dict(os.environ):
            os.environ.pop("CENTRIS_SOURCE", None)
            g = config.load(game_dir(tmp, MINIMAL + '[source]\narchive = "nope.sit"\n'))
            with self.assertRaises(extract.SourceError) as cm:
                extract.ensure_inputs(g)
        self.assertIn("nope.sit", str(cm.exception))
        self.assertIn("--source", str(cm.exception))
        self.assertIn("game.local.toml", str(cm.exception))


PIN_RSRC = b"resource fork bytes for pinning"
PIN_DATA = b"powerpc data fork bytes"
PIN_RSRC_SHA256 = "6dd9804d893668f86ad69275a19b96fb12be3fd2416440ddee036a16c94ad2b8"
PIN_DATA_SHA256 = "c519a738653bb2c3b714423ffb2451957acc05873ce1168585ddbd5c41594166"
PIN_EXTRACT = """import os


def extract(source_path):
    here = os.path.dirname(__file__)
    with open(os.path.join(here, "rsrc.bin"), "rb") as f:
        out = {"rsrc": f.read()}
    data = os.path.join(here, "data.bin")
    if os.path.exists(data):
        with open(data, "rb") as f:
            out["data"] = f.read()
    return out
"""


def write_pin_config(tmp, rsrc_sha256=None, data_sha256=None):
    lines = [
        "[game]",
        'name = "Test Game"',
        'exe = "testgame"',
        "",
        "[source]",
        'archive = "original.sit"',
        'extract = "extract.py"',
    ]
    if rsrc_sha256 is not None:
        lines.append(f'rsrc_sha256 = "{rsrc_sha256}"')
    if data_sha256 is not None:
        lines.append(f'data_sha256 = "{data_sha256}"')
    with open(os.path.join(tmp, "game.toml"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


def pinned_project(tmp, rsrc=PIN_RSRC, data=PIN_DATA, rsrc_sha256=PIN_RSRC_SHA256,
                   data_sha256=PIN_DATA_SHA256):
    with open(os.path.join(tmp, "original.sit"), "wb") as f:
        f.write(b"placeholder source")
    with open(os.path.join(tmp, "rsrc.bin"), "wb") as f:
        f.write(rsrc)
    if data is not None:
        with open(os.path.join(tmp, "data.bin"), "wb") as f:
            f.write(data)
    with open(os.path.join(tmp, "extract.py"), "w", encoding="utf-8") as f:
        f.write(PIN_EXTRACT)
    write_pin_config(tmp, rsrc_sha256, data_sha256)


class SourcePinTest(unittest.TestCase):
    def test_correct_pins_pass_and_write_both_forks(self):
        with tempfile.TemporaryDirectory() as tmp:
            pinned_project(tmp)
            rsrc_path, data_path = extract.ensure_inputs(config.load(tmp))
            with open(rsrc_path, "rb") as f:
                self.assertEqual(f.read(), PIN_RSRC)
            with open(data_path, "rb") as f:
                self.assertEqual(f.read(), PIN_DATA)

    def test_wrong_resource_pin_reports_expected_and_actual(self):
        with tempfile.TemporaryDirectory() as tmp:
            pinned_project(tmp, rsrc_sha256="0" * 64)
            with self.assertRaises(extract.SourceError) as cm:
                extract.ensure_inputs(config.load(tmp))
            self.assertFalse(os.path.exists(os.path.join(tmp, "build", "app.rsrc")))
        message = str(cm.exception)
        self.assertIn("0" * 64, message)
        self.assertIn(PIN_RSRC_SHA256, message)
        self.assertIn("resource fork", message)
        self.assertIn("original.sit", message)

    def test_wrong_data_pin_reports_expected_and_actual(self):
        with tempfile.TemporaryDirectory() as tmp:
            pinned_project(tmp, data_sha256="1" * 64)
            with self.assertRaises(extract.SourceError) as cm:
                extract.ensure_inputs(config.load(tmp))
        message = str(cm.exception)
        self.assertIn("1" * 64, message)
        self.assertIn(PIN_DATA_SHA256, message)
        self.assertIn("data fork", message)
        self.assertIn("original.sit", message)

    def test_pinned_data_fork_must_exist(self):
        with tempfile.TemporaryDirectory() as tmp:
            pinned_project(tmp, data=None)
            with self.assertRaises(extract.SourceError) as cm:
                extract.ensure_inputs(config.load(tmp))
        self.assertIn("data", str(cm.exception).lower())

    def test_mismatch_keeps_previously_good_cache(self):
        with tempfile.TemporaryDirectory() as tmp:
            pinned_project(tmp)
            g = config.load(tmp)
            extract.ensure_inputs(g)
            with open(os.path.join(tmp, "rsrc.bin"), "wb") as f:
                f.write(b"tampered resource fork bytes")
            with self.assertRaises(extract.SourceError):
                extract.ensure_inputs(g, force=True)
            with open(os.path.join(tmp, "build", "app.rsrc"), "rb") as f:
                self.assertEqual(f.read(), PIN_RSRC)

    def test_corrupted_cached_resource_fork_is_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            pinned_project(tmp)
            g = config.load(tmp)
            extract.ensure_inputs(g)
            corrupted = b"corrupted cached resource fork"
            with open(os.path.join(tmp, "build", "app.rsrc"), "wb") as f:
                f.write(corrupted)
            with self.assertRaises(extract.SourceError) as cm:
                extract.ensure_inputs(g)
        message = str(cm.exception)
        self.assertIn(PIN_RSRC_SHA256, message)
        self.assertIn(hashlib.sha256(corrupted).hexdigest(), message)
        self.assertIn("resource fork", message)

    def test_corrupted_cached_data_fork_is_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            pinned_project(tmp)
            g = config.load(tmp)
            extract.ensure_inputs(g)
            corrupted = b"corrupted cached data fork"
            with open(os.path.join(tmp, "build", "app.data"), "wb") as f:
                f.write(corrupted)
            with self.assertRaises(extract.SourceError) as cm:
                extract.ensure_inputs(g)
        message = str(cm.exception)
        self.assertIn(PIN_DATA_SHA256, message)
        self.assertIn(hashlib.sha256(corrupted).hexdigest(), message)
        self.assertIn("data fork", message)

    def test_adding_a_pin_refreshes_extraction(self):
        with tempfile.TemporaryDirectory() as tmp:
            pinned_project(tmp, rsrc_sha256=None, data_sha256=None)
            g = config.load(tmp)
            extract.ensure_inputs(g)
            replacement = b"second resource fork bytes"
            with open(os.path.join(tmp, "rsrc.bin"), "wb") as f:
                f.write(replacement)
            write_pin_config(tmp, hashlib.sha256(replacement).hexdigest(), None)
            rsrc_path, _ = extract.ensure_inputs(config.load(tmp))
            with open(rsrc_path, "rb") as f:
                self.assertEqual(f.read(), replacement)

    def test_removing_a_pin_refreshes_extraction(self):
        with tempfile.TemporaryDirectory() as tmp:
            pinned_project(tmp, data_sha256=None)
            g = config.load(tmp)
            extract.ensure_inputs(g)
            replacement = b"second resource fork bytes"
            with open(os.path.join(tmp, "rsrc.bin"), "wb") as f:
                f.write(replacement)
            write_pin_config(tmp)
            rsrc_path, _ = extract.ensure_inputs(config.load(tmp))
            with open(rsrc_path, "rb") as f:
                self.assertEqual(f.read(), replacement)


class FormatTest(unittest.TestCase):
    def test_resource_fork_round_trip(self):
        fork = resource_fork([(b"CODE", 0, b"\x00" * 16), (b"CODE", 1, b"\x4e\x75"), (b"STR ", 128, b"\x02hi")])
        found = {(r.type, r.id): bytes(r.data) for r in rsrc.parse(fork)}
        self.assertEqual(found[(b"CODE", 1)], b"\x4e\x75")
        self.assertEqual(found[(b"STR ", 128)], b"\x02hi")
        self.assertEqual(len(found), 3)

    def test_apple_double_fork_is_unwrapped(self):
        payload = b"resource-fork-bytes"
        wrapped = (b"\x00\x05\x16\x07" + b"\x00\x02\x00\x00" + b"\0" * 16 + struct.pack(">H", 1)
                   + struct.pack(">III", 2, 38, len(payload)) + payload)
        self.assertEqual(archive.apple_double_fork(wrapped), payload)
        self.assertEqual(archive.apple_double_fork(payload), payload)

    def test_application_kinds(self):
        m68k_app = archive.MacFile("Disk:Game", b"", resource_fork([(b"CODE", 0, b"\0" * 16)]), b"APPL", b"????")
        ppc_app = archive.MacFile("Disk:Fast", b"Joy!peffpwpc" + b"\0" * 32, b"", b"APPL", b"????")
        doc = archive.MacFile("Disk:Read Me", b"hello", b"", b"TEXT", b"ttxt")
        self.assertEqual((m68k_app.kind, ppc_app.kind, doc.kind), ("m68k", "ppc", ""))
        self.assertIs(archive.find_app([doc, m68k_app]), m68k_app)
        self.assertIs(archive.find_app([doc, m68k_app, ppc_app], "fast"), ppc_app)
        with self.assertRaises(LookupError) as cm:
            archive.find_app([m68k_app, ppc_app])
        self.assertIn("Disk:Fast", str(cm.exception))

    def test_raw_hfs_images_unpack_directly_and_inside_archives(self):
        import machfs

        volume = machfs.Volume()
        volume.name = "Test Disk"
        app = machfs.File()
        app.type, app.creator = b"APPL", b"TEST"
        app.rsrc = resource_fork([(b"CODE", 0, b"\0" * 16), (b"CODE", 1, b"\x4e\x75")])
        volume["Game"] = app
        image = volume.write(size=400 * 1024, desktopdb=False, bootable=False)

        with tempfile.TemporaryDirectory() as tmp:
            direct = os.path.join(tmp, "game.img")
            with open(direct, "wb") as f:
                f.write(image)
            self.assertEqual([f.path for f in archive.unpack(direct)], ["Game"])

            folder = os.path.join(tmp, "unpacked")
            os.mkdir(folder)
            with open(os.path.join(folder, "game.img"), "wb") as f:
                f.write(image)
            self.assertEqual([f.path for f in archive.unpack(folder)], ["game.img:Game"])

    def test_partitioned_cd_images_unpack_in_either_block_size(self):
        import machfs

        volume = machfs.Volume()
        volume.name = "Test Disc"
        app = machfs.File()
        app.type, app.creator = b"APPL", b"TEST"
        app.rsrc = resource_fork([(b"CODE", 0, b"\0" * 16), (b"CODE", 1, b"\x4e\x75")])
        volume["Game"] = app
        hfs = volume.write(size=400 * 1024, desktopdb=False, bootable=False)

        def entry(start, count, kind):
            return (b"PM\0\0" + struct.pack(">III", 2, start, count) + b"part".ljust(32, b"\0")
                    + kind.ljust(32, b"\0"))

        for unit in (512, 2048):
            blocks = [b"ER\x02\x00", entry(1, 2, b"Apple_partition_map"), entry(8, len(hfs) // unit, b"Apple_HFS")]
            image = b"".join(b.ljust(unit, b"\0") for b in blocks).ljust(8 * unit, b"\0") + hfs
            with self.subTest(unit=unit), tempfile.TemporaryDirectory() as tmp:
                direct = os.path.join(tmp, "game.iso")
                with open(direct, "wb") as f:
                    f.write(image)
                self.assertEqual([f.path for f in archive.unpack(direct)], ["Game"])
                self.assertEqual([f.path for f in archive.unpack(tmp)], ["game.iso:Game"])

    def test_raw_cd_sectors_unpack_up_to_the_first_audio_track(self):
        import machfs

        volume = machfs.Volume()
        volume.name = "Test Disc"
        volume["Game"] = machfs.File()
        volume["Game"].data = b"level data " * 500
        hfs = volume.write(size=400 * 1024, desktopdb=False, bootable=False)
        entry = b"PM\0\0" + struct.pack(">III", 1, 4, len(hfs) // 512) + bytes(32) + b"Apple_HFS".ljust(32, b"\0")
        cooked = (b"ER".ljust(512, b"\0") + entry).ljust(2048, b"\0") + hfs
        audio = b"\x12\x34" * (archive.RAW_SECTOR_SIZE // 2) * 3
        for mode, start in archive.RAW_SECTOR_DATA_AT.items():
            head = (archive.RAW_SECTOR_SYNC + bytes((0, 2, 0, mode))).ljust(start, b"\0")
            raw = b"".join((head + cooked[at:at + 2048]).ljust(archive.RAW_SECTOR_SIZE, b"\xaa")
                           for at in range(0, len(cooked), 2048))
            with self.subTest(mode=mode), tempfile.TemporaryDirectory() as tmp:
                direct = os.path.join(tmp, "track.bin")
                with open(direct, "wb") as f:
                    f.write(raw + audio)
                self.assertEqual([(f.path, f.data) for f in archive.unpack(direct)], [("Game", b"level data " * 500)])

    def test_containers_open_at_any_depth_and_stay_files_when_unreadable(self):
        import io
        import zipfile

        import machfs

        def disk(name, data):
            volume = machfs.Volume()
            volume.name = "Test"
            volume[name] = machfs.File()
            volume[name].data = data
            return volume.write(size=400 * 1024, desktopdb=False, bootable=False)

        packed = io.BytesIO()
        with zipfile.ZipFile(packed, "w", zipfile.ZIP_DEFLATED) as z:
            z.writestr("inner.img", disk("Game", b"found"))
        broken = b"SIT!" + bytes(6) + b"rLau" + b"not an archive"
        with tempfile.TemporaryDirectory() as tmp:
            for name, data in (("outer.img", disk("files.zip", packed.getvalue())), ("broken.sit", broken)):
                with open(os.path.join(tmp, name), "wb") as f:
                    f.write(data)
            self.assertEqual({f.path: f.data for f in archive.unpack(tmp)},
                             {"outer.img:files.zip:inner.img:Game": b"found", "broken.sit": broken})

    def test_segmented_stuffit_archives_are_joined(self):
        whole = b"SIT!" + struct.pack(">HI", 1, 40) + b"rLau" + bytes(range(26))

        def segment(number, part):
            head = b"\x21\xcf" + struct.pack(">HB", number, 5) + b"Setup"
            return head.ljust(archive.SEGMENT_HEADER, b"\0") + part

        first = archive.MacFile("Disc:Setup", segment(1, whole[:15]), resource_fork([(b"CODE", 0, b"\0" * 16)]), b"APPL")
        second = archive.MacFile("Disc:Setup.2", segment(2, whole[15:]), b"", b"Seg2")
        other = archive.MacFile("Disc:Read Me", b"hello", b"")
        seen = []

        def fake_unar(path, dest):
            with open(path, "rb") as f:
                seen.append(f.read())
            os.makedirs(dest)
            with open(os.path.join(dest, "Game"), "wb") as f:
                f.write(b"program")

        with mock.patch.object(archive, "unar_extract", fake_unar):
            joined = archive._join_stuffit_segments([second, first, other])
            incomplete = archive._join_stuffit_segments([first, other])
        self.assertEqual(seen, [whole])
        self.assertEqual([(f.path, f.data) for f in joined],
                         [("Disc:Read Me", b"hello"), ("Disc:Setup contents:Game", b"program")])
        self.assertEqual(incomplete, [first, other])

    def test_extracted_source_files_keep_resource_forks_and_finder_info(self):
        import machfs

        volume = machfs.Volume()
        volume.name = "Test Disk"
        app = machfs.File()
        app.type, app.creator = b"APPL", b"TEST"
        app.rsrc = resource_fork([(b"CODE", 0, b"\x00" * 16), (b"CODE", 1, b"\x4e\x75")])
        doc = machfs.File()
        doc.type, doc.creator = b"3<>3", b"TEST"
        doc.data = b"document data"
        doc.rsrc = resource_fork([(b"STR ", 128, b"\x02hi")])
        volume["Game"] = app
        volume["doc"] = doc
        art = machfs.File()
        art.type, art.creator = b"3<>4", b"TEST"
        art.rsrc = resource_fork([(b"PICT", 128, b"\x00" * 10)])
        volume["art"] = art
        image = volume.write(size=400 * 1024, desktopdb=False, bootable=False)

        with tempfile.TemporaryDirectory() as tmp:
            with open(os.path.join(tmp, "game.img"), "wb") as f:
                f.write(image)
            text = (MINIMAL + '[source]\narchive = "game.img"\napp = "Game"\n'
                    '[[source.files]]\nfrom = "doc"\n'
                    '[[source.files]]\nfrom = "art"\n')
            game = config.load(game_dir(tmp, text))
            extract.ensure_inputs(game, force=True)

            files = os.path.join(tmp, "build", "files")
            with open(os.path.join(files, "doc"), "rb") as f:
                self.assertEqual(f.read(), b"document data")
            with open(os.path.join(files, ".doc.rsrc"), "rb") as f:
                self.assertEqual(f.read(), bytes(doc.rsrc))
            with open(os.path.join(files, ".doc.macfinder"), "rb") as f:
                self.assertEqual(f.read()[:8], b"3<>3TEST")
            self.assertEqual(os.path.getsize(os.path.join(files, "art")), 0)
            with open(os.path.join(files, ".art.rsrc"), "rb") as f:
                self.assertEqual(f.read(), bytes(art.rsrc))


class PefRelocationTest(unittest.TestCase):
    CODE, DATA = 0, 1
    ONE_CODE_WORD, ONE_DATA_WORD, SKIP_ONE_WORD = 0x4000, 0x4200, 0x8003

    def pointers(self, *instructions):
        pointers, _ = PEF.decode_relocations(None, struct.pack(f">{len(instructions)}H", *instructions))
        return pointers

    def test_routine_descriptors_with_a_spare_word(self):
        self.assertEqual(self.pointers(0x4401, self.ONE_DATA_WORD),
                         [(0, self.CODE), (4, self.DATA), (12, self.CODE), (16, self.DATA), (24, self.DATA)])

    def test_small_repeat_runs_the_block_again(self):
        repeat_two_chunks_three_times = 0x9000 | (2 - 1) << 8 | (3 - 1)
        self.assertEqual(self.pointers(self.ONE_DATA_WORD, self.SKIP_ONE_WORD, repeat_two_chunks_three_times,
                                       self.ONE_CODE_WORD),
                         [(0, self.DATA), (8, self.DATA), (16, self.DATA), (24, self.DATA), (32, self.CODE)])

    def test_large_repeat_runs_the_block_again(self):
        repeat_two_chunks = 0xB000 | (2 - 1) << 6
        self.assertEqual(self.pointers(self.ONE_CODE_WORD, self.ONE_DATA_WORD, self.SKIP_ONE_WORD, repeat_two_chunks, 2,
                                       self.ONE_CODE_WORD),
                         [(0, self.CODE), (4, self.DATA), (12, self.DATA), (20, self.DATA), (28, self.CODE)])

    def test_repeats_nest(self):
        repeat_one_chunk_once, repeat_two_chunks_once = 0x9000, 0x9100
        self.assertEqual(self.pointers(self.ONE_DATA_WORD, repeat_one_chunk_once, repeat_two_chunks_once),
                         [(at, self.DATA) for at in range(0, 16, 4)])


class LayoutTest(unittest.TestCase):
    def test_header_lists_every_area(self):
        header = Layout().c_header()
        for name in ("CODE_BASE", "SCREEN_BASE", "HEAP_START", "A5", "PIXELS_END", "IMP_BASE"):
            self.assertIn(f"#define LAYOUT_{name} 0x", header)

    def test_small_program_keeps_the_default_layout(self):
        a, b = Layout(), Layout().fit_code(0x20000 + 0x30000)
        self.assertEqual(a, b)

    def test_large_program_moves_the_areas_after_the_code(self):
        base = Layout()
        big = Layout().fit_code(base.CODE_BASE + 0x100000)
        self.assertGreaterEqual(big.SYS_BASE, base.CODE_BASE + 0x100000)
        self.assertEqual(big.SYS_END - big.SYS_BASE, base.SYS_END - base.SYS_BASE)
        self.assertEqual(big.HEAP_START - big.SCREEN_BASE, base.HEAP_START - base.SCREEN_BASE)
        self.assertEqual(big.A5, base.A5)

    def test_powerpc_data_follows_the_code(self):
        lay = Layout().fit_code(0x20000 + 0x58000, data_size=0x9000)
        self.assertGreaterEqual(lay.DATA_BASE, 0x78000)
        self.assertGreaterEqual(lay.SYS_BASE, lay.DATA_BASE + 0x9000)

    def test_program_too_large_is_refused(self):
        with self.assertRaises(ValueError):
            Layout().fit_code(0x00C00000)


class DecoderTest(unittest.TestCase):
    def decode68k(self, hexbytes, base=0x20000):
        code = bytes.fromhex(hexbytes) + b"\0" * 16
        return m68k.Decoder(lambda a, code=code: struct.unpack_from(">H", code, a - base)[0]).decode(base)

    def test_m68k_instruction_lengths(self):
        cases = {"4e75": ("rts", 2), "4e71": ("nop", 2), "7001": ("moveq", 2), "4eb900012345": ("jsr", 6),
                 "2f3c00000001": ("move", 6), "a9f4": ("aline", 2)}
        for hexbytes, (op, length) in cases.items():
            ins = self.decode68k(hexbytes)
            self.assertEqual((ins.op, ins.length), (op, length), hexbytes)

    def test_m68k_fpu_instruction_decode(self):
        cases = {
            # fadd.d (a0),fp0 and fadd.x fp1,fp0
            "f2105422": ("fadd", 4, None, None),
            "f2000422": ("fadd", 4, None, None),
            # fmove.x fp3,-(a7) and fmove.x (a0)+,fp0
            "f2276980": ("fmove", 4, None, None),
            "f2184800": ("fmove", 4, None, None),
            # fmove.x #imm,fp0: the extended-precision immediate is six extension words
            "f23c4800000000000000000000000000": ("fmove", 16, None, None),
            # fmovecr.x #$00,fp3 (pi)
            "f2005d80": ("fmovecr", 4, None, None),
            # fbne.w *+4 and fdbeq d1,*+4
            "f28e0004": ("fbcc", 4, "ne", 0x20006),
            "f24900010004": ("fdbcc", 6, "eq", 0x20008),
        }
        for hexbytes, (op, length, cond, target) in cases.items():
            with self.subTest(hexbytes=hexbytes):
                ins = self.decode68k(hexbytes)
                self.assertEqual((ins.op, ins.length), (op, length))
                if cond is not None:
                    self.assertEqual((ins.cond, ins.target), (cond, target))

    def test_m68k_control_register_fmove_decode(self):
        ins = self.decode68k("f23c900040000000")  # fmove.l #$40000000,fpcr
        self.assertEqual((ins.op, ins.length), ("fmovectl", 8))

        self.assertEqual(self.decode68k("f2009000").op, "fmovectl")  # fmove.l d0,fpcr
        self.assertEqual(self.decode68k("f200b000").op, "fmovectl")  # fmove.l fpcr,d0
        self.assertEqual(self.decode68k("f2088400").op, "fmovectl")  # fmove.l a0,fpiar

        ins = self.decode68k("f23c9c00" + "00000001" + "00000002" + "00000003")
        self.assertEqual((ins.op, ins.length), ("fmovectl", 16))

    def test_m68k_fpu_decode_rejects_invalid_forms(self):
        with self.assertRaises(m68k.DecodeError):
            self.decode68k("f220c000ff")
        with self.assertRaises(m68k.DecodeError):
            self.decode68k("f210c000")
        with self.assertRaises(m68k.DecodeError):
            self.decode68k("f2009400")  # two control registers to d0
        with self.assertRaises(m68k.DecodeError):
            self.decode68k("f2089000")  # FPCR to a0
        with self.assertRaises(m68k.DecodeError):
            self.decode68k("f318")  # fsave (a0)+
        with self.assertRaises(m68k.DecodeError):
            self.decode68k("f360")  # frestore -(a0)
        with self.assertRaises(m68k.DecodeError):
            self.decode68k("f2a00004")
        with self.assertRaises(m68k.DecodeError):
            self.decode68k("f2400020")

    def test_m68k_fscc_ea_bits_are_not_a_condition(self):
        ins = self.decode68k("f2600001")  # fseq.b -(a0)
        self.assertEqual((ins.op, ins.cond, ins.length), ("fscc", "eq", 4))

    def test_m68k_fmovem_load_allows_pc_relative_source(self):
        ins = self.decode68k("f23ad0800000")  # fmovem.x 0(pc),fp0
        self.assertEqual((ins.op, ins.length), ("fmovemfp", 6))
        self.assertEqual(ins.src.mode, "pcd")

    def test_m68k_ftrapcc_operand_sizes(self):
        word = self.decode68k("f27a00011234")  # ftrapcc.w eq #$1234
        long = self.decode68k("f27b000100000002")  # ftrapcc.l eq #2
        bare = self.decode68k("f27c0001")  # ftrapcc eq
        self.assertEqual((word.op, word.cond, word.extra, word.length), ("ftrapcc", "eq", 0x1234, 6))
        self.assertEqual((long.op, long.cond, long.extra, long.length), ("ftrapcc", "eq", 2, 8))
        self.assertEqual((bare.op, bare.cond, bare.extra, bare.length), ("ftrapcc", "eq", None, 4))

    def test_m68k_fmod_decode(self):
        ins = self.decode68k("f2000421")  # fmod.x fp1,fp0
        self.assertEqual((ins.op, ins.length), ("fmod", 4))

    def test_m68k_bitfield_decode(self):
        ins = self.decode68k("e9c23108")
        self.assertEqual((ins.op, ins.length, ins.dst.mode, ins.dst.reg), ("bfextu", 4, "dn", 2))
        self.assertEqual(ins.extra, (3, 0, 4, 0, 8))

        ins = self.decode68k("eed00108")
        self.assertEqual((ins.op, ins.length, ins.dst.mode, ins.dst.reg), ("bfset", 4, "ind", 0))
        self.assertEqual(ins.extra, (0, 0, 4, 0, 8))

        ins = self.decode68k("edd03862")
        self.assertEqual((ins.op, ins.length, ins.dst.mode), ("bfffo", 4, "ind"))
        self.assertEqual(ins.extra, (3, 1, 1, 1, 2))

        ins = self.decode68k("ecf9001000001000")
        self.assertEqual((ins.op, ins.length, ins.dst.mode, ins.dst.addr), ("bfclr", 8, "al", 0x1000))
        self.assertEqual(ins.extra, (0, 0, 0, 0, 16))

    def test_m68k_cas_cmp2_decode(self):
        ins = self.decode68k("0ed20040")
        self.assertEqual((ins.op, ins.sz, ins.length, ins.dst.mode, ins.dst.reg), ("cas", 4, 4, "ind", 2))
        self.assertEqual(ins.extra, (0, 1))

        ins = self.decode68k("0ef9004000001000")
        self.assertEqual((ins.op, ins.sz, ins.length, ins.dst.mode, ins.dst.addr), ("cas", 4, 8, "al", 0x1000))
        self.assertEqual(ins.extra, (0, 1))

        ins = self.decode68k("0cfc808090c1")
        self.assertEqual((ins.op, ins.sz, ins.length), ("cas2", 2, 6))
        self.assertEqual(ins.extra, (0, 2, 8, 1, 3, 9))

        ins = self.decode68k("02d01000")
        self.assertEqual((ins.op, ins.sz, ins.length, ins.src.mode), ("cmp2", 2, 4, "ind"))
        self.assertEqual(ins.extra, (0, 1))

        ins = self.decode68k("04e8a8000004")
        self.assertEqual((ins.op, ins.sz, ins.length, ins.src.mode, ins.src.disp), ("chk2", 4, 6, "d16", 4))
        self.assertEqual(ins.extra, (1, 2))

    def test_m68k_pack_unpk_decode(self):
        ins = self.decode68k("85413030")
        self.assertEqual((ins.op, ins.length), ("pack", 4))
        self.assertEqual(ins.extra, (1, 2, 0, 0x3030))

        ins = self.decode68k("85893030")
        self.assertEqual((ins.op, ins.length), ("unpk", 4))
        self.assertEqual(ins.extra, (1, 2, 1, 0x3030))

    def test_unar_uses_the_system_tool_off_windows(self):
        from centris import fetch_unar

        with mock.patch.object(fetch_unar, "WINDOWS", False), \
                mock.patch("shutil.which", return_value="/usr/bin/unar") as which:
            self.assertEqual(fetch_unar.ensure_unar(), "/usr/bin/unar")
        which.assert_called_with("unar")

        with mock.patch.object(fetch_unar, "WINDOWS", False), \
                mock.patch("shutil.which", return_value=None), self.assertRaises(LookupError):
            fetch_unar.ensure_unar()

    def test_powerpc_fields(self):
        self.assertEqual(ppc_decode(0, 0x7C0802A6).op, "mflr")
        ins = ppc_decode(0x100, 0x4BFFFFF1)      # bl -16
        self.assertEqual((ins.op, ins.lk, ins.li), ("b", 1, -16))
        with self.assertRaises(ValueError):
            ppc_decode(0, 0x00000000)


class PowerPcIsaTest(unittest.TestCase):
    PRELUDE = r'''
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
void rt_fatal_at(uint32_t pc, const char *msg);
#include "ppc.h"
PPC ppc;
CPU cpu;
static uint8_t backing[1u << 24];
uint8_t *mem = backing;
#if !RT_CPU_PPC
uint32_t rt_addr_mask = ADDR_MASK_24;
#endif
uint32_t ppc_time_base(void) { return 0x11223344u; }
uint32_t ppc_last_call;
void ppc_call_code(uint32_t a) { ppc_last_call = a; }
void ppc_call_import(unsigned i) { (void)i; }
void ppc_call_tvector(void) {}
void rt_fatal_at(uint32_t pc, const char *msg) { fprintf(stderr, "fatal %06X %s\n", pc, msg); exit(1); }
'''

    class AnalysisStub:
        def __init__(self):
            self.layout = Layout()
            self.switches = {}
            self.glue = {}
            self.tvector_stub = None
            self.entry_set = set()
            self.labels = set()

        def labels_for(self, func):
            return self.labels

        def leaving_target(self, ins, func):
            return None

    @staticmethod
    def X(op, rd=1, ra=2, rb=3, xo=0, rc=0):
        return (op << 26) | (rd << 21) | (ra << 16) | (rb << 11) | (xo << 1) | rc

    @staticmethod
    def D(op, rt=1, ra=3, imm=4):
        return (op << 26) | (rt << 21) | (ra << 16) | (imm & 0xFFFF)

    @staticmethod
    def A(op, frt=1, fra=2, frb=3, frc=4, xo=0, rc=0):
        return (op << 26) | (frt << 21) | (fra << 16) | (frb << 11) | (frc << 6) | (xo << 1) | rc

    @classmethod
    def run_case(cls, words, body, declarations="", analysis=None):
        an = analysis if analysis is not None else cls.AnalysisStub()
        insns = [ppc_decode(i * 4, w) for i, w in enumerate(words)]
        func = {"entry": 0, "end": len(words) * 4, "insns": insns}
        generated = ppc_emit_function(an, func)
        source = cls.PRELUDE + declarations + "\n" + generated + r'''
int main(void) {
''' + body + "\n    return 0;\n}\n"
        compile_and_run_c(source)

    @staticmethod
    def assert_close(c_expr, want):
        return "if (fabs(%s - (%s)) > 1e-5) return __LINE__;" % (c_expr, want)

    def test_powerpc_extended_instruction_decode(self):
        X, D, A = self.X, self.D, self.A
        ins = ppc_decode(0, D(48, 1, 3, 4))
        self.assertEqual((ins.op, ins.frt, ins.ra, ins.simm), ("lfs", 1, 3, 4))
        self.assertEqual(ppc_decode(0, D(49, 1, 3, 4)).op, "lfsu")
        self.assertEqual(ppc_decode(0, D(51, 1, 3, 4)).op, "lfdu")
        self.assertEqual(ppc_decode(0, D(52, 1, 3, 4)).op, "stfs")
        self.assertEqual(ppc_decode(0, D(53, 1, 3, 4)).op, "stfsu")
        self.assertEqual(ppc_decode(0, D(55, 1, 3, 4)).op, "stfdu")
        self.assertEqual(ppc_decode(0, D(41, 1, 3, 4)).op, "lhzu")
        self.assertEqual(ppc_decode(0, D(43, 1, 3, 4)).op, "lhau")
        self.assertEqual(ppc_decode(0, D(45, 1, 3, 4)).op, "sthu")
        ins = ppc_decode(0, A(59, 1, 2, 3, 0, 21))
        self.assertEqual((ins.op, ins.frt, ins.fra, ins.frb), ("fadds", 1, 2, 3))
        ins = ppc_decode(0, A(59, 1, 2, 3, 4, 29, 1))
        self.assertEqual((ins.op, ins.frc, ins.rc), ("fmadds", 4, 1))
        ins = ppc_decode(0, A(63, 1, 2, 3, 4, 23))
        self.assertEqual((ins.op, ins.frc), ("fsel", 4))
        ins = ppc_decode(0, (59 << 26) | (1 << 21) | (3 << 11) | (24 << 1))
        self.assertEqual((ins.op, ins.frt, ins.frb), ("fres", 1, 3))
        ins = ppc_decode(0, (63 << 26) | (1 << 21) | (3 << 11) | (26 << 1))
        self.assertEqual(ins.op, "frsqrte")
        ins = ppc_decode(0, (63 << 26) | (1 << 21) | (13 << 11) | (264 << 1))
        self.assertEqual((ins.op, ins.frt, ins.frb), ("fabs", 1, 13))
        ins = ppc_decode(0, (63 << 26) | (1 << 21) | (583 << 1))
        self.assertEqual(ins.op, "mffs")
        ins = ppc_decode(0, (63 << 26) | (0xFF << 17) | (711 << 1))
        self.assertEqual((ins.op, ins.flm), ("mtfsf", 0xFF))
        self.assertEqual(ppc_decode(0, (63 << 26) | (1 << 21) | (70 << 1)).op, "mtfsb0")
        self.assertEqual(ppc_decode(0, (63 << 26) | (1 << 21) | (38 << 1)).op, "mtfsb1")
        ins = ppc_decode(0, (20 << 26) | (1 << 21) | (2 << 16) | (3 << 11) | (4 << 6) | (5 << 1) | 1)
        self.assertEqual((ins.op, ins.rs, ins.ra, ins.sh, ins.mb, ins.me, ins.rc),
                         ("rlwimi", 1, 2, 3, 4, 5, 1))
        ins = ppc_decode(0, (23 << 26) | (1 << 21) | (2 << 16) | (3 << 11) | (4 << 6) | (5 << 1))
        self.assertEqual((ins.op, ins.rb, ins.mb, ins.me), ("rlwnm", 3, 4, 5))
        for xo, op in ((24, "slw"), (536, "srw"), (10, "addc"), (136, "subfe"), (234, "addme"),
                       (200, "subfze"), (232, "subfme"), (75, "mulhw"), (11, "mulhwu"),
                       (150, "stwcx."), (20, "lwarx"), (534, "lwbrx"), (662, "stwbrx"),
                       (533, "lswx"), (661, "stswx"), (1014, "dcbz"), (598, "sync"), (854, "eieio"),
                       (86, "dcbf"), (982, "icbi")):
            rc = 1 if op == "stwcx." else 0
            self.assertEqual(ppc_decode(0, X(31, xo=xo, rc=rc)).op, op)
        self.assertEqual(ppc_decode(0, X(31, xo=284)).op, "eqv")
        self.assertEqual(ppc_decode(0, X(31, ra=6, rb=7, xo=306)).op, "tlbie")
        self.assertEqual(ppc_decode(0, X(31, xo=370)).op, "tlbia")
        self.assertEqual(ppc_decode(0, X(31, xo=566)).op, "tlbsync")
        ins = ppc_decode(0, (63 << 26) | (3 << 23) | (5 << 18) | (64 << 1))
        self.assertEqual((ins.op, ins.bf, ins.bfa), ("mcrfs", 3, 5))
        ins = ppc_decode(0, (63 << 26) | (1 << 23) | (9 << 12) | (134 << 1))
        self.assertEqual((ins.op, ins.bf, ins.uimm), ("mtfsfi", 1, 9))
        ins = ppc_decode(0, X(31, ra=20, rb=21, xo=1014))
        self.assertEqual((ins.op, ins.ra, ins.rb), ("dcbz", 20, 21))
        ins = ppc_decode(0, X(31, rd=1, ra=2, rb=12, xo=597))
        self.assertEqual((ins.op, ins.rd, ins.rb), ("lswi", 1, 12))
        ins = ppc_decode(0, X(31, rd=1, ra=2, rb=12, xo=725))
        self.assertEqual((ins.op, ins.rs, ins.rb), ("stswi", 1, 12))
        ins = ppc_decode(0, (31 << 26) | (1 << 21) | (0xFF << 12) | (144 << 1))
        self.assertEqual((ins.op, ins.rs, ins.crm), ("mtcrf", 1, 0xFF))
        self.assertEqual(ppc_decode(0, (31 << 26) | (1 << 21) | (19 << 1)).op, "mfcr")
        self.assertEqual(ppc_decode(0, (31 << 26) | (1 << 21) | (9 << 16) | (339 << 1)).op, "mfctr")
        ins = ppc_decode(0, (31 << 26) | (1 << 21) | (1 << 16) | (339 << 1))
        self.assertEqual((ins.op, ins.spr), ("mfspr", 1))
        ins = ppc_decode(0, (31 << 26) | (1 << 21) | (12 << 16) | (8 << 11) | (371 << 1))
        self.assertEqual((ins.op, ins.tbr), ("mftb", 268))
        ins = ppc_decode(0, (19 << 26) | (1 << 21) | (2 << 16) | (3 << 11) | (449 << 1))
        self.assertEqual((ins.op, ins.bt, ins.ba, ins.bb), ("cror", 1, 2, 3))
        ins = ppc_decode(0, (19 << 26) | (1 << 23) | (2 << 18))
        self.assertEqual((ins.op, ins.bf, ins.bfa), ("mcrf", 1, 2))
        self.assertEqual(ppc_decode(0, (19 << 26) | (8 << 21) | (2 << 16) | (16 << 1)).bo, 8)
        ins = ppc_decode(0, (16 << 26) | (22 << 21) | (2 << 16) | (8 << 2))
        self.assertEqual((ins.op, ins.bo, ins.bi), ("bc", 22, 2))
        ins = ppc_decode(0, (3 << 26) | (1 << 21) | (2 << 16) | 4)
        self.assertEqual((ins.op, ins.to, ins.ra, ins.simm), ("twi", 1, 2, 4))
        self.assertEqual(ppc_decode(0, 0x44000002).op, "sc")
        self.assertEqual(ppc_decode(0, X(31, ra=6, rb=7, xo=470)).op, "dcbi")
        ins = ppc_decode(0, X(31, rd=4, ra=2, rb=3, xo=310))
        self.assertEqual((ins.op, ins.rd, ins.ra, ins.rb), ("eciwx", 4, 2, 3))
        self.assertEqual(ppc_decode(0, X(31, rd=4, ra=2, rb=3, xo=438)).op, "ecowx")
        ins = ppc_decode(0, X(31, rd=4, ra=2, rb=3, xo=659))
        self.assertEqual((ins.op, ins.rd, ins.rb), ("mfsrin", 4, 3))
        ins = ppc_decode(0, X(31, rd=4, ra=2, rb=3, xo=242))
        self.assertEqual((ins.op, ins.rs, ins.rb), ("mtsrin", 4, 3))
        ins = ppc_decode(0, (31 << 26) | (4 << 21) | (2 << 16) | (595 << 1))
        self.assertEqual((ins.op, ins.rd, ins.sr), ("mfsr", 4, 2))
        ins = ppc_decode(0, (31 << 26) | (4 << 21) | (2 << 16) | (210 << 1))
        self.assertEqual((ins.op, ins.rs, ins.sr), ("mtsr", 4, 2))
        ins = ppc_decode(0, X(31, rd=4, ra=2, rb=3, xo=983))
        self.assertEqual((ins.op, ins.frt, ins.ra, ins.rb), ("stfiwx", 4, 2, 3))
        ins = ppc_decode(0, (63 << 26) | (25 << 21) | (2 << 11) | (22 << 1))
        self.assertEqual((ins.op, ins.frt, ins.frb), ("fsqrt", 25, 2))
        ins = ppc_decode(0, (59 << 26) | (25 << 21) | (2 << 11) | (22 << 1))
        self.assertEqual((ins.op, ins.frt, ins.frb), ("fsqrts", 25, 2))

    def test_powerpc_alu_emit_executes(self):
        X = self.X
        words = [
            X(31, rd=4, ra=3, rb=5, xo=10),                  # addc r4, r3, r5
            X(31, rd=6, ra=4, rb=7, xo=138),                 # adde r6, r4, r7
            (20 << 26) | (9 << 21) | (8 << 16) | (4 << 11) | (28 << 6) | (3 << 1),     # rlwimi r8,r9,4,28,3
            (23 << 26) | (11 << 21) | (10 << 16) | (12 << 11) | (0 << 6) | (31 << 1),  # rlwnm r10,r11,r12,0,31
            (21 << 26) | (14 << 21) | (13 << 16) | (28 << 6) | (3 << 1),               # rlwinm r13,r14,0,28,3
            X(31, rd=16, ra=15, rb=17, xo=24),               # slw r15, r16, r17
            X(31, rd=20, ra=19, rb=17, xo=536),              # srw r19, r20, r17
            X(31, rd=21, ra=22, rb=23, xo=75),               # mulhw r21, r22, r23
            X(31, rd=24, ra=22, rb=23, xo=11),               # mulhwu r24, r22, r23
            X(31, rd=25, ra=22, xo=234, rc=1),               # addme. r25, r22
            X(31, rd=26, ra=22, xo=200),                     # subfze r26, r22
            X(31, rd=27, ra=22, xo=232),                     # subfme r27, r22
            X(31, rd=28, ra=22, rb=23, xo=136),              # subfe r28, r22, r23
            (31 << 26) | (29 << 21) | (9 << 16) | (339 << 1),      # mfctr r29
            (31 << 26) | (30 << 21) | (12 << 16) | (8 << 11) | (371 << 1),  # mftb r30
            (31 << 26) | (0 << 21) | (1 << 16) | (339 << 1),       # mfspr r0, XER
            (19 << 26) | (0 << 21) | (1 << 16) | (2 << 11) | (449 << 1),   # cror 0,1,2
            (19 << 26) | (2 << 21) | (2 << 16) | (2 << 11) | (193 << 1),   # crxor 2,2,2
            (31 << 26) | (31 << 21) | (19 << 1),                   # mfcr r31
            (19 << 26) | (2 << 23) | (1 << 18),                    # mcrf cr2, cr1
            (31 << 26) | (31 << 21) | (0x40 << 12) | (144 << 1),   # mtcrf cr1, r31 (0x40)
            (31 << 26) | (23 << 21) | (0x01 << 12) | (144 << 1),   # mtcrf cr7, r23 (0x01)
            (31 << 26) | (3 << 23) | (512 << 1),                   # mcrxr cr3
            (31 << 26) | (8 << 21) | (2 << 16) | (9 << 11) | (284 << 1),  # eqv r2, r8, r9
        ]
        body = r'''
    memset(&ppc, 0, sizeof ppc);
    ppc.r[3] = 0x7FFFFFFFu; ppc.r[5] = 1u; ppc.r[7] = 5u;
    ppc.r[8] = 0x12345678u; ppc.r[9] = 0xDEADBEEFu;
    ppc.r[11] = 0x80000001u; ppc.r[12] = 1u;
    ppc.r[14] = 0xFFFFFFFFu;
    ppc.r[16] = 1u; ppc.r[17] = 33u;
    ppc.r[20] = 0x80000001u;
    ppc.r[22] = 0x80000000u; ppc.r[23] = 2u;
    ppc.ctr = 0xDEADBEEFu;
    ppc.cr[0] = 0x6u; ppc.cr[1] = 0x3u;
    ppc.xer_so = 1u; ppc.xer_ov = 1u; ppc.xer_ca = 0u; ppc.xer_bc = 77u;
''' + "    %s();\n" % ppc_fname(self.AnalysisStub(), 0) + r'''
    if (ppc.r[4] != 0x80000000u) return 1;
    if (ppc.r[6] != 0x80000005u) return 2;
    if (ppc.r[8] != 0xE234567Du) return 3;
    if (ppc.r[10] != 3u) return 4;
    if (ppc.r[13] != 0xF000000Fu) return 5;
    if (ppc.r[15] != 0u) return 6;              /* 1 << 33 == 0 */
    if (ppc.r[19] != 0u) return 7;              /* 0x80000001 >> 33 == 0 */
    if (ppc.r[21] != 0xFFFFFFFFu) return 8;     /* mulhw(-2^31, 2) == -1 */
    if (ppc.r[24] != 1u) return 9;              /* mulhwu(0x80000000, 2) == 1 */
    if (ppc.r[25] != 0x7FFFFFFFu) return 10;    /* addme 0x80000000, CA=0 */
    if (ppc.r[26] != 0x80000000u) return 11;    /* subfze with CA=1 */
    if (ppc.r[27] != 0x7FFFFFFEu) return 12;    /* subfme with CA=0 */
    if (ppc.r[28] != 0x80000002u) return 13;    /* subfe with CA=1 */
    if (ppc.r[29] != 0xDEADBEEFu) return 14;
    if (ppc.r[30] != 0x11223344u) return 15;
    if (ppc.r[0] != 0xC000004Du) return 16;     /* XER: SO|OV|bytecount 77 */
    if (ppc.r[31] != 0xD3000000u) return 17;    /* CR after addme./cror/crxor */
    if (ppc.cr[2] != 0x3u) return 18;           /* mcrf cr2,cr1 */
    if (ppc.cr[7] != 2u) return 19;             /* mtcrf cr7 from r23 */
    if (ppc.cr[1] != 0x3u) return 20;           /* mtcrf cr1 from r31 (same value) */
    if (ppc.cr[3] != 0xCu) return 21;           /* mcrxr: SO,OV in cr3 */
    if (ppc.xer_so || ppc.xer_ov || ppc.xer_ca) return 22;
    if (ppc.r[2] != 0xC366176Du) return 31;     /* eqv r2, r8, r9 */
    /* second call: shift amount 31 and clean CR arithmetic */
    memset(&ppc, 0, sizeof ppc);
    ppc.r[16] = 1u; ppc.r[17] = 31u; ppc.r[20] = 0x80000001u;
    %s();
    if (ppc.r[15] != 0x80000000u) return 23;
    if (ppc.r[19] != 1u) return 24;
    /* branch condition helper */
    ppc.ctr = 2u; if (!ppc_branch_cond(16, 0)) return 25;
    if (ppc_branch_cond(16, 0)) return 26;
    ppc.ctr = 1u; if (!ppc_branch_cond(18, 0)) return 27;
    ppc.cr[0] = 0x8u;
    if (!ppc_branch_cond(12, 0)) return 28;
    if (ppc_branch_cond(4, 0)) return 29;
    if (!ppc_branch_cond(20, 5)) return 30;
''' % ppc_fname(self.AnalysisStub(), 0)
        self.run_case(words, body)

    def test_powerpc_memory_emit_executes(self):
        X, D = self.X, self.D
        name = ppc_fname(self.AnalysisStub(), 0)
        words = [
            X(31, rd=4, ra=3, rb=5, xo=534),                  # lwbrx r4, r3, r5
            X(31, rd=23, ra=3, rb=5, xo=918),                 # sthbrx r23, r3, r5
            X(31, rd=7, ra=3, rb=17, xo=662),                 # stwbrx r7, r3, r17
            X(31, rd=8, ra=3, rb=17, xo=534),                 # lwbrx r8, r3, r17
            X(31, rd=10, ra=9, rb=12, xo=725),                # stswi r10, r9, 12
            X(31, rd=13, ra=9, rb=12, xo=597),                # lswi r13, r9, 12
            X(31, rd=16, ra=9, rb=12 - 7, xo=597),            # lswi r16, r9, 5
            X(31, rd=18, ra=9, rb=5, xo=20),                  # lwarx r18, r9, r5
            X(31, rd=19, ra=9, rb=5, xo=150, rc=1),           # stwcx. r19, r9, r5
            X(31, ra=20, rb=21, xo=1014),                     # dcbz r20, r21
            D(41, 27, 24, 0),                                 # lhzu r27, 0(r24)
            D(43, 28, 24, 2),                                 # lhau r28, 2(r24)
            D(45, 26, 24, 2),                                 # sthu r26, 2(r24)
            D(48, 1, 30, 0),                                  # lfs f1, 0(r30)
            D(52, 1, 30, 4),                                  # stfs f1, 4(r30)
            D(49, 2, 30, 0),                                  # lfsu f2, 0(r30)
            D(55, 2, 2, -8),                                  # stfdu f2, -8(r2)
            X(31, rd=3, ra=6, rb=0, xo=535),                  # lfsx f3, r6, r0
            X(31, rd=3, ra=6, rb=29, xo=663),                 # stfsx f3, r6, r29
            X(31, rd=4, ra=6, rb=25, xo=631),                 # lfdux f4, r6, r25
            D(14, 0, 22, 0x1234),                             # addi r0, r22, 0x1234
            X(31, rd=31, ra=22, rb=8, xo=725),                # stswi r31, r22, 8 (wraps r31->r0)
            X(31, rd=31, ra=1, rb=8, xo=597),                 # lswi r31, r1, 8 (wraps r31->r0)
        ]
        body = r'''
    memset(&ppc, 0, sizeof ppc);
    memset(mem + 0x200000, 0, 0x1000);
    WR32(0x200000u, 0x11223344u);
    ppc.r[3] = 0x200000u; ppc.r[5] = 0u;
    ppc.r[23] = 0xAABBu; ppc.r[7] = 0x11223344u;
    ppc.r[9] = 0x200100u;
    ppc.r[10] = 0x11223344u; ppc.r[11] = 0x55667788u; ppc.r[12] = 0xAABBCCDDu;
    ppc.r[19] = 0xCAFEBABEu;
    for (int i = 0; i < 0x40; i++) mem[0x2001F0 + i] = 0xFF;
    ppc.r[20] = 0x200200u; ppc.r[21] = 0x1Fu;
    mem[0x200300] = 0x80; mem[0x200301] = 0x01;
    mem[0x200302] = 0xF2; mem[0x200303] = 0x34;
    ppc.r[24] = 0x200300u; ppc.r[26] = 0x1234u;
    WR32(0x200400u, 0x3FC00000u);   /* 1.5f */
    ppc.r[30] = 0x200400u; ppc.r[2] = 0x200410u;
    ppc.r[6] = 0x200400u; ppc.r[25] = 8u;
    ppc.r[17] = 4u; ppc.r[29] = 4u;
    ppc.r[22] = 0x200600u; ppc.r[1] = 0x200620u;
    ppc.r[31] = 0x11223344u;
    WR32(0x200604u, 0xDEADBEEFu);
    WR32(0x200620u, 0x11223344u); WR32(0x200624u, 0x55667788u);
    ppc.xer_so = 0u;
''' + "    %s();\n" % name + r'''
    if (ppc.r[4] != 0x44332211u) return 1;
    if (RD16(0x200000u) != 0xBBAAu) return 2;
    if (RD32(0x200004u) != 0x44332211u) return 3;
    if (ppc.r[8] != 0x11223344u) return 4;
    if (RD32(0x20010Cu) != 0u) return 5;        /* stswi writes exactly 12 bytes */
    if (RD32(0x200104u) != 0x55667788u) return 6;
    if (RD32(0x200108u) != 0xAABBCCDDu) return 7;
    if (ppc.r[13] != 0x11223344u || ppc.r[14] != 0x55667788u || ppc.r[15] != 0xAABBCCDDu) return 8;
    if (ppc.r[16] != 0x11223344u || ppc.r[17] != 0x55000000u) return 9;
    if (ppc.r[18] != 0xCAFEBABEu) return 10;    /* lwarx before stwcx overwrite? checked below */
    if (RD32(0x200100u) != 0xCAFEBABEu) return 11;
    if (ppc.cr[0] != 2u) return 12;              /* stwcx. succeeded */
    for (int i = 0; i < 32; i++) if (mem[0x200200 + i] != 0) return 13;
    if (mem[0x2001FF] != 0xFF || mem[0x200220] != 0xFF) return 14;
    if (ppc.r[27] != 0x8001u) return 15;
    if (ppc.r[28] != 0xFFFFF234u) return 16;
    if (ppc.r[24] != 0x200304u) return 17;
    if (mem[0x200304] != 0x12 || mem[0x200305] != 0x34) return 18;
    if (ppc_fd(1) != 1.5 || ppc_fd(2) != 1.5) return 19;
    if (RD32(0x200400u) != 0x3FC00000u || RD32(0x200404u) != 0x3FC00000u) return 20;
    if (RD32(0x200408u) != 0x3FF80000u || RD32(0x20040Cu) != 0u) return 21;
    if (ppc_fd(3) != 1.5 || ppc_fd(4) != 1.5) return 22;
    if (ppc.r[30] != 0x200400u) return 23;      /* lfsu updated r30 (unchanged value) */
    if (ppc.r[2] != 0x200408u) return 24;       /* stfdu updated r2 */
    if (ppc.r[6] != 0x200408u) return 25;       /* lfdux updated r6 */
    if (RD32(0x200600u) != 0x11223344u) return 26;
    if (RD32(0x200604u) != 0x201834u) return 27; /* stswi wrapped r31->r0 */
    if (ppc.r[31] != 0x11223344u) return 28;
    if (ppc.r[0] != 0x55667788u) return 29;      /* lswi wrapped r31->r0 */
    return 0;
'''
        body = body.replace("if (ppc.r[18] != 0xCAFEBABEu) return 10;    /* lwarx before stwcx overwrite? checked below */",
                            "if (ppc.r[18] != 0x11223344u) return 10;")
        self.run_case(words, body)

    def test_powerpc_multiply_add_rounds_once(self):
        A = self.A
        words = [A(op, frt, 1, 2, 1, xo) for op, frt, xo in ((63, 3, 29), (63, 4, 28), (63, 5, 31), (63, 6, 30))]
        words += [A(op, frt, 7, 8, 7, xo) for op, frt, xo in ((59, 9, 29), (59, 10, 28), (59, 11, 31), (59, 12, 30))]
        self.run_case(words, r'''
    const double step = 0x1p-30, single_step = 0x1p-12;
    ppc_fs(1, 1 + step); ppc_fs(2, -(1 + 2 * step));
    ppc_fs(7, 1 + single_step); ppc_fs(8, -(1 + 2 * single_step));
    %(name)s();
    if (ppc_fd(3) != step * step || ppc_fd(5) != -step * step) return 1;
    if (ppc_fd(9) != single_step * single_step || ppc_fd(11) != -single_step * single_step) return 2;
    ppc_fs(2, -ppc_fd(2)); ppc_fs(8, -ppc_fd(8));
    %(name)s();
    if (ppc_fd(4) != step * step || ppc_fd(6) != -step * step) return 3;
    if (ppc_fd(10) != single_step * single_step || ppc_fd(12) != -single_step * single_step) return 4;
''' % {"name": ppc_fname(self.AnalysisStub(), 0)})

    def test_powerpc_undefined_quotients_do_not_stop_the_program(self):
        X, overflow_form = self.X, 0x400
        words = [X(31, 5, 3, 4, 491), X(31, 6, 3, 4, 491) | overflow_form, X(31, 7, 3, 8, 491) | overflow_form,
                 X(31, 9, 3, 8, 459) | overflow_form]
        self.run_case(words, r'''
    ppc.r[3] = 0x80000000u; ppc.r[4] = 0xFFFFFFFFu; ppc.r[8] = 0;
    %s();
    if (ppc.r[5] != 0x80000000u) return 1;
    if (!ppc.xer_ov || !ppc.xer_so) return 2;
''' % ppc_fname(self.AnalysisStub(), 0))

    def test_powerpc_branch_emit_executes(self):
        name = ppc_fname(self.AnalysisStub(), 0)
        mtctr = (31 << 26) | (5 << 21) | (9 << 16) | (467 << 1)
        bctrl = (19 << 26) | (20 << 21) | (528 << 1) | 1
        bctr = (19 << 26) | (20 << 21) | (528 << 1)
        bclrl = (19 << 26) | (20 << 21) | (16 << 1) | 1
        addi = (14 << 26) | (4 << 21) | (4 << 16) | 7
        ret = (19 << 26) | (20 << 21) | (16 << 1)
        body = r'''
    memset(&ppc, 0, sizeof ppc);
    ppc_last_call = 0u;
    ppc.r[5] = 0x00012345u;
''' + "    %s();\n" % name + r'''
    if (ppc_last_call != 0x00012345u) return 1;
    if (ppc.r[4] != 7u) return 2;
    if (ppc.lr != 0x00020008u) return 3;
    return 0;
'''
        self.run_case([mtctr, bctrl, addi, ret], body)
        body2 = r'''
    memset(&ppc, 0, sizeof ppc);
    ppc_last_call = 0u;
    ppc.r[5] = 0x00012345u;
    ppc.lr = 0x00099999u;
''' + "    %s();\n" % name + r'''
    if (ppc_last_call != 0x00012345u) return 1;
    if (ppc.r[4] != 0u) return 2;
    if (ppc.lr != 0x00099999u) return 3;
    return 0;
'''
        self.run_case([mtctr, bctr, addi, ret], body2)
        body3 = r'''
    memset(&ppc, 0, sizeof ppc);
    ppc_last_call = 0u;
    ppc.lr = 0x00012345u;
''' + "    %s();\n" % name + r'''
    if (ppc_last_call != 0x00012345u) return 1;
    if (ppc.r[4] != 7u) return 2;
    if (ppc.lr != 0x00020004u) return 3;
    return 0;
'''
        self.run_case([bclrl, addi, ret], body3)

        def bc_word(bo, bi, bd, aa=0, lk=0):
            return (16 << 26) | (bo << 21) | (bi << 16) | (bd & 0xFFFC) | (aa << 1) | lk

        def b_word(li, aa=0, lk=0):
            return (18 << 26) | (li & 0x03FFFFFC) | (aa << 1) | lk

        bcl_fn = bc_word(12, 0, 8, lk=1)
        an_bcl = self.AnalysisStub()
        an_bcl.entry_set = {8}
        decl_bcl = "static int called;\nvoid fn_020008(void) { called++; }\n"
        body4 = r'''
    memset(&ppc, 0, sizeof ppc);
    called = 0;
    ppc.lr = 0x11112222u;
    ppc.r[4] = 5u;
    ppc.cr[0] = 0u;
''' + "    %s();\n" % name + r'''
    if (ppc.r[4] != 12u) return 1;
    if (ppc.lr != 0x11112222u) return 2;
    if (called != 0) return 3;
    ppc.lr = 0x11112222u;
    ppc.r[4] = 5u;
    ppc.cr[0] = 8u;
''' + "    %s();\n" % name + r'''
    if (ppc.r[4] != 12u) return 4;
    if (ppc.lr != 0x00020004u) return 5;
    if (called != 1) return 6;
    return 0;
'''
        self.run_case([bcl_fn, addi, ret], body4, declarations=decl_bcl, analysis=an_bcl)

        getpc = bc_word(20, 31, 4, lk=1)
        body5 = r'''
    memset(&ppc, 0, sizeof ppc);
    ppc.lr = 0x11112222u;
    ppc.r[4] = 5u;
''' + "    %s();\n" % name + r'''
    if (ppc.lr != 0x00020004u) return 1;
    if (ppc.r[4] != 12u) return 2;
    return 0;
'''
        self.run_case([getpc, addi, ret], body5)

        ba = b_word(0x00020008, aa=1)
        bla = b_word(0x00020008, aa=1, lk=1)
        an_abs = self.AnalysisStub()
        an_abs.labels = {8}
        an_abs.entry_set = {8}
        decl_abs = "void fn_020008(void) { ppc.r[7] = 99u; }\n"
        body6 = r'''
    memset(&ppc, 0, sizeof ppc);
    ppc.r[4] = 5u;
''' + "    %s();\n" % name + r'''
    if (ppc.r[4] != 5u) return 1;
    return 0;
'''
        self.run_case([ba, addi, ret], body6, declarations=decl_abs, analysis=an_abs)
        body7 = r'''
    memset(&ppc, 0, sizeof ppc);
    ppc.r[4] = 5u;
''' + "    %s();\n" % name + r'''
    if (ppc.lr != 0x00020004u) return 1;
    if (ppc.r[7] != 99u) return 2;
    if (ppc.r[4] != 12u) return 3;
    return 0;
'''
        self.run_case([bla, addi, ret], body7, declarations=decl_abs, analysis=an_abs)

        an_low = self.AnalysisStub()
        an_low.layout = Layout(CODE_BASE=0x1000)
        an_low.entry_set = {8}
        name_low = ppc_fname(an_low, 0)
        bcla_fn = bc_word(12, 0, 0x1008, aa=1, lk=1)
        decl_low = "static int called;\nvoid fn_001008(void) { called++; }\n"
        body8 = r'''
    memset(&ppc, 0, sizeof ppc);
    called = 0;
    ppc.lr = 0x11112222u;
    ppc.r[4] = 5u;
    ppc.cr[0] = 0u;
''' + "    %s();\n" % name_low + r'''
    if (ppc.r[4] != 12u) return 1;
    if (ppc.lr != 0x11112222u) return 2;
    if (called != 0) return 3;
    ppc.lr = 0x11112222u;
    ppc.r[4] = 5u;
    ppc.cr[0] = 8u;
''' + "    %s();\n" % name_low + r'''
    if (ppc.r[4] != 12u) return 4;
    if (ppc.lr != 0x00001004u) return 5;
    if (called != 1) return 6;
    return 0;
'''
        self.run_case([bcla_fn, addi, ret], body8, declarations=decl_low, analysis=an_low)
        bcla_getpc = bc_word(20, 31, 0x1004, aa=1, lk=1)
        body9 = r'''
    memset(&ppc, 0, sizeof ppc);
    ppc.lr = 0x11112222u;
    ppc.r[4] = 5u;
''' + "    %s();\n" % name_low + r'''
    if (ppc.lr != 0x00001004u) return 1;
    if (ppc.r[4] != 12u) return 2;
    return 0;
'''
        self.run_case([bcla_getpc, addi, ret], body9, analysis=an_low)

    def test_powerpc_bcl_targets_are_functions(self):
        from centris.ppc.analyze import Analysis

        blr = (19 << 26) | (20 << 21) | (16 << 1)

        def run_analysis(words, layout):
            code = struct.pack(">%dI" % len(words), *words)
            data = bytes(8)

            class PefStub:
                main_vector = 0
                init_vector = term_vector = None
                symbols = ()
                loader_data = b""
                reloc_instr_offset = 0
                loader_strings_offset = 0

                @staticmethod
                def section_bytes(index):
                    return code if index == 0 else data

                @staticmethod
                def decode_relocations(blob):
                    return [(0, 0), (4, 1)], []

            return Analysis(PefStub(), layout)

        words = [
            (16 << 26) | (12 << 21) | (0 << 16) | 16 | 1,      # bcl 12,0,+16
            (16 << 26) | (20 << 21) | (31 << 16) | 4 | 1,      # bcl 20,31,$+4
            blr, blr, blr,
        ]
        an = run_analysis(words, Layout())
        self.assertEqual(an.entry_set, {0, 16})
        self.assertEqual([f["entry"] for f in an.functions], [0, 16])
        self.assertEqual([len(f["insns"]) for f in an.functions], [4, 1])

        low = Layout(CODE_BASE=0x1000)
        words = [
            (16 << 26) | (12 << 21) | (0 << 16) | 0x1010 | (1 << 1) | 1,   # bcla 12,0,0x1010,+16
            (16 << 26) | (20 << 21) | (31 << 16) | 0x1008 | (1 << 1) | 1,  # bcla 20,31,0x1008,$+4
            blr, blr, blr,
        ]
        an = run_analysis(words, low)
        self.assertEqual(an.entry_set, {0, 16})
        self.assertEqual([f["entry"] for f in an.functions], [0, 16])

    @staticmethod
    def analyse_pef(words, cases=(), libraries=(), relocations=(), init=None, **options):
        """An analysis of the words, with r2 at main's transition vector and the switch table after it."""
        from centris.formats.pef import PEF
        from centris.ppc.analyze import Analysis
        from tests.sample_programs import RELOCATE_CODE, RELOCATE_VECTORS, pef, relocate

        data = struct.pack(">II", options.pop("main_code", 0), 0) + struct.pack(f">{len(cases)}I", *cases) + bytes(16)
        relocs = [relocate(RELOCATE_VECTORS)] + ([relocate(RELOCATE_CODE, len(cases))] if cases else []) + list(relocations)
        return Analysis(PEF(pef(struct.pack(f">{len(words)}I", *words), data, libraries, relocs, init=init)), Layout())

    BLR, BCTR, NOP = 0x4E800020, 0x4E800420, 0x60000000
    LOAD_CASE, TABLE_TO_CTR = 0x7C84182E, 0x7C8903A6
    TABLE_AT_R4 = 0x38820008

    def test_powerpc_switch_without_a_bound_takes_the_cases_inside_its_function(self):
        call_next_function = 0x48000011
        words = [call_next_function, self.TABLE_AT_R4, self.LOAD_CASE, self.TABLE_TO_CTR, self.BCTR, self.NOP, self.BLR]
        words[0] = 0x48000001 | 4 * len(words)
        next_function = 4 * len(words)
        an = self.analyse_pef([*words, self.BLR], cases=(20, 24, next_function))
        self.assertEqual(an.switches, {16: [20, 24]})

    def test_powerpc_switch_without_a_bound_may_have_a_case_at_the_function_entry(self):
        words = [self.TABLE_AT_R4, self.LOAD_CASE, self.TABLE_TO_CTR, self.BCTR, self.NOP, self.BLR]
        outside = 0x7000
        an = self.analyse_pef(words, cases=(16, 0, 20, outside))
        self.assertEqual(an.switches, {12: [16, 0, 20]})
        self.assertIn('default: rt_fatal("bad switch target', ppc_emit_function(an, an.functions[0]))

    def test_powerpc_jump_through_ctr_without_a_table_is_no_switch(self):
        an = self.analyse_pef([self.TABLE_AT_R4, self.TABLE_TO_CTR, self.BCTR, self.NOP, self.BLR], cases=(12, 16))
        self.assertEqual(an.switches, {})

    def test_powerpc_code_before_the_first_known_function_is_kept_as_a_function(self):
        an = self.analyse_pef([self.NOP, self.BLR, self.BLR], main_code=8)
        self.assertEqual([(f["entry"], f["end"]) for f in an.functions], [(0, 8), (8, an.code_end)])

    IMPORT_GLUE = (0x81820010, 0x90410014, 0x800C0000, 0x804C0004, 0x7C0903A6, 0x4E800420)
    VECTOR_GLUE = (0x800C0000, 0x90410014, 0x7C0903A6, 0x804C0004, 0x4E800420)

    def analyse_with_glue(self, words, main_code):
        """An analysis of code whose IMPORT_GLUE calls the one import, through the TOC slot at 16."""
        from tests.sample_programs import RELOCATE_IMPORTS, ImportLibrary, ImportSymbol, relocate
        skip_two_words = 2 << 6
        return self.analyse_pef(words, main_code=main_code,
                                libraries=[ImportLibrary("InterfaceLib", [ImportSymbol("SysBeep")])],
                                relocations=[skip_two_words, relocate(RELOCATE_IMPORTS)])

    def test_powerpc_glue_may_come_before_the_program(self):
        first = 4 * len(self.IMPORT_GLUE)
        an = self.analyse_with_glue([*self.IMPORT_GLUE, self.NOP, self.BLR, *self.VECTOR_GLUE], first)
        self.assertEqual((an.glue, an.tvector_stub), ({0: 0}, first + 8))
        self.assertEqual([(f["entry"], [i.addr for i in f["insns"]]) for f in an.functions], [(first, [first, first + 4])])
        self.assertEqual(an.gaps, [])

    def test_powerpc_branches_out_of_a_function(self):
        call_1c, branch_28, branch_24, call_3c, branch_glue = 0x4800001D, 0x48000024, 0x48000008, 0x48000009, 0x48000004
        compare_10, back_to_20_if_less = 0x2C03000A, 0x4180FFF0
        compare_100, to_the_start_if_more = 0x2C030064, 0x4181FFBC
        add_3, add_4, subtract_1 = (0x38630000 | n & 0xFFFF for n in (3, 4, -1))
        caller = [call_1c, branch_28, *[self.NOP] * 4, self.BLR]
        loop = [branch_24, add_4, self.NOP, subtract_1, compare_10, back_to_20_if_less, call_3c, self.NOP]
        main = [*caller, *loop, add_3, compare_100, to_the_start_if_more, branch_glue]
        an = self.analyse_with_glue([*main, *self.IMPORT_GLUE], 0)
        self.assertEqual([f["entry"] for f in an.functions], [0, 0x1C, 0x28, 0x3C])
        functions = "\n".join(ppc_emit_function(an, f) for f in an.functions)
        prototypes = "\n".join(f"void fn_{an.layout.CODE_BASE + f['entry']:06X}(void);" for f in an.functions)
        prelude = self.PRELUDE.replace("void ppc_call_import(unsigned i) { (void)i; }",
                                       "static int imports; void ppc_call_import(unsigned i) { imports += i + 1; }")
        self.assertNotEqual(prelude, self.PRELUDE)
        compile_and_run_c(prelude + prototypes + functions + r'''
int main(void) {
    ppc.r[1] = 0x1000u;
    fn_020000();
    return imports == 4 && ppc.r[3] == 22u ? 0 : 1;
}
''')

    CALL_12_AHEAD, CALL_16_AHEAD, BRANCH_FAR_BACK, NO_OPCODE = 0x4800000D, 0x48000011, 0x4BFF0000, 0x00000000
    TRACEBACK_TABLE = (NO_OPCODE, 0x00092041, 0x80010000, 0x00000010, 0x00044A4B, 0x4C4D4142)

    def test_powerpc_words_between_functions_that_are_no_instructions_are_left_out(self):
        an = self.analyse_pef([self.CALL_12_AHEAD, self.BLR, self.NO_OPCODE, self.BLR, self.NO_OPCODE])
        self.assertEqual([(f["entry"], [i.addr for i in f["insns"]]) for f in an.functions], [(0, [0, 4]), (12, [12])])
        self.assertEqual(an.gaps[0], (8, 12))
        self.assertEqual(an.gaps[1][0], 16)

    def test_powerpc_unused_function_between_traceback_tables_is_left_out_with_them(self):
        unused = (self.CALL_12_AHEAD, self.BRANCH_FAR_BACK, self.BLR)
        words = [0, self.BLR, *self.TRACEBACK_TABLE, *unused, *self.TRACEBACK_TABLE, self.BLR, self.NOP]
        last = 4 * (len(words) - 2)
        words[0] = 0x48000001 | last
        an = self.analyse_pef(words)
        self.assertEqual(an.entry_set, {0, last})
        self.assertEqual(an.gaps, [(8, last)])

    def test_powerpc_unused_code_that_branches_nowhere_is_left_out(self):
        an = self.analyse_pef([self.CALL_12_AHEAD, self.BLR, self.BRANCH_FAR_BACK, self.BLR, self.NOP, self.BLR])
        self.assertEqual([f["entry"] for f in an.functions], [0, 12])
        self.assertEqual(an.gaps, [(8, 12)])

    def test_powerpc_section_may_begin_with_words_that_are_no_instructions(self):
        an = self.analyse_pef([self.NO_OPCODE, self.BLR, self.BLR], main_code=8)
        self.assertEqual([f["entry"] for f in an.functions], [8])
        self.assertEqual(an.gaps, [(0, 8)])

    def test_powerpc_unknown_instruction_that_can_be_reached_is_an_error(self):
        for words in ([self.NOP, self.NO_OPCODE], [self.CALL_12_AHEAD, self.BLR, self.BLR, self.NO_OPCODE],
                      [0x41820008, self.BLR, self.NO_OPCODE]):
            with self.subTest(words=words), self.assertRaisesRegex(ValueError, "unknown opcode 0 at"):
                self.analyse_pef(words)

    def test_powerpc_unknown_instruction_in_a_switch_case_is_an_error(self):
        words = [self.TABLE_AT_R4, self.LOAD_CASE, self.TABLE_TO_CTR, self.BCTR, self.BLR, self.NOP, self.NO_OPCODE]
        bounded = [0x28030001, *words]
        for name, code, cases in (("unbounded", words, (16, 20)), ("bounded", bounded, (20, 24))):
            with self.subTest(name), self.assertRaisesRegex(ValueError, "switch.*unknown opcode 0 at"):
                self.analyse_pef(code, cases=cases)

    def test_pef_weak_imports_by_symbol_and_by_library(self):
        from tests.sample_programs import (
            RELOCATE_IMPORTS,
            ImportLibrary,
            ImportSymbol,
            relocate,
        )
        function, weak_function, weak_library_options_byte = 0x02, 0x82, 0x40000000
        initialise_first_options_byte = 0x80000000
        libraries = (ImportLibrary("One", (ImportSymbol("Same", function), ImportSymbol("Perhaps", weak_function)),
                                   initialise_first_options_byte),
                     ImportLibrary("Two", (ImportSymbol("Same", function),), weak_library_options_byte))
        an = self.analyse_pef([self.BLR], libraries=libraries, relocations=[relocate(RELOCATE_IMPORTS, 3)])
        self.assertEqual([(s["library"], s["name"], s["weak"]) for s in an.pef.symbols],
                         [("One", "Same", False), ("One", "Perhaps", True), ("Two", "Same", True)])
        self.assertEqual(an.weak_import_slots, [(1, Layout().DATA_BASE + 12), (2, Layout().DATA_BASE + 16)])

    def test_powerpc_routines_outside_the_data_section_are_refused(self):
        from centris.formats.pef import PEF
        from tests.sample_programs import RELOCATE_VECTORS, pef, relocate
        container = bytearray(pef(struct.pack(">I", self.BLR), bytes(16), (), [relocate(RELOCATE_VECTORS)], init=8))
        loader_at = PEF(bytes(container)).loader_section["container_off"]
        struct.pack_into(">i", container, loader_at + 8, 0)
        with self.assertRaisesRegex(ValueError, "initialisation"):
            PEF(bytes(container))

    @staticmethod
    def load_fragments(resources, spec=None, layout=None):
        from centris.ppc.gen import load_fragments
        fragments = [spec or config.PpcFragment("PFRG")]
        return load_fragments(resource_fork(resources), layout or Layout(), config.PpcConfig(fragments=fragments), 0x60010, 7)

    def test_powerpc_fragments_get_their_own_code_addresses_and_import_numbers(self):
        from tests.sample_programs import LOADABLE_LIBRARIES, loadable_fragment
        container = loadable_fragment()
        first, second = self.load_fragments([(b"PFRG", 128, container), (b"PFRG", 129, container), (b"OTHR", 1, b"else")])
        self.assertEqual(first.analysis.layout.CODE_BASE, 0x60010)
        self.assertGreaterEqual(second.analysis.layout.CODE_BASE, first.analysis.layout.CODE_BASE + len(first.analysis.code))
        imports = len(LOADABLE_LIBRARIES[0].symbols)
        self.assertEqual(sorted(first.analysis.import_slots.values()), list(range(7, 7 + imports)))
        self.assertEqual(sorted(second.analysis.import_slots.values()), list(range(7 + imports, 7 + 2 * imports)))
        self.assertEqual([(e.name, e.symbol_class) for e in first.exports], [("WeakAddress", 2), ("Counter", 1), ("Negate", 2)])

    def test_powerpc_fragment_ids_select_resources(self):
        from tests.sample_programs import loadable_fragment
        resources = [(b"PFRG", 128, b"not a container"), (b"PFRG", 129, loadable_fragment())]
        self.assertEqual([f.name for f in self.load_fragments(resources, config.PpcFragment("PFRG", [129]))], ["PFRG 129"])
        with self.assertRaisesRegex(ValueError, "PFRG 128.*not a PowerPC PEF container"):
            self.load_fragments(resources)
        with self.assertRaisesRegex(ValueError, "no matching 'Plug' resource"):
            self.load_fragments(resources, config.PpcFragment("Plug"))

    def test_powerpc_fragment_that_only_exports_needs_no_main(self):
        from tests.sample_programs import (
            FUNCTION_SYMBOL,
            RELOCATE_VECTORS,
            ExportedSymbol,
            pef,
            relocate,
        )
        container = pef(struct.pack(">I", self.BLR), bytes(8), (), [relocate(RELOCATE_VECTORS)], main=None,
                        exports=[ExportedSymbol("Draw", FUNCTION_SYMBOL, 0)])
        fragment, = self.load_fragments([(b"PFRG", 1, container)])
        self.assertIsNone(fragment.analysis.pef.main_vector)
        self.assertEqual([f["entry"] for f in fragment.analysis.functions], [0])

    def test_pef_container_ends_with_its_last_section(self):
        from tests.sample_programs import loadable_fragment
        container = loadable_fragment()
        self.assertEqual(PEF(container + b"padding").container, PEF(container).container)
        self.assertLessEqual(len(container) - len(PEF(container).container), 15)

    def test_powerpc_exported_data_is_not_taken_for_a_transition_vector(self):
        from tests.sample_programs import (
            FUNCTION_SYMBOL,
            LOADABLE_DATA_SYMBOL,
            RELOCATE_VECTORS,
            ExportedSymbol,
            pef,
            relocate,
        )
        callback_and_context, draw = struct.pack(">II", 0, 4), struct.pack(">II", 0, 0)
        container = pef(struct.pack(">I", self.BLR), callback_and_context + draw, (), [relocate(RELOCATE_VECTORS, 2)], main=None,
                        exports=[ExportedSymbol("Callback", LOADABLE_DATA_SYMBOL, 0), ExportedSymbol("Draw", FUNCTION_SYMBOL, 8)])
        fragment, = self.load_fragments([(b"PFRG", 1, container)])
        self.assertEqual(fragment.analysis.toc, 0)

    def test_powerpc_fragment_code_moves_the_areas_after_it(self):
        from tests.sample_programs import RELOCATE_VECTORS, pef, relocate
        layout = Layout()
        container = pef(struct.pack(">I", self.BLR) * 0x10000, bytes(8), (), [relocate(RELOCATE_VECTORS)])
        fragment, = self.load_fragments([(b"PFRG", 1, container)], layout=layout)
        self.assertGreaterEqual(layout.SYS_BASE, fragment.analysis.layout.CODE_BASE + 0x40000)

    def test_powerpc_float_emit_executes(self):
        A = self.A
        name = ppc_fname(self.AnalysisStub(), 0)
        words = [
            A(59, 5, 1, 2, 0, 21, 1),          # fadds. f5, f1, f2
            A(59, 6, 1, 0, 2, 25),             # fmuls f6, f1, f2
            A(59, 7, 1, 2, 4, 28),             # fmsubs f7, f1, f2, f4
            A(59, 8, 1, 2, 4, 30),             # fnmsubs f8, f1, f2, f4
            A(59, 9, 1, 2, 0, 20),             # fsubs f9, f1, f2
            A(59, 10, 1, 2, 0, 18),            # fdivs f10, f1, f2
            A(63, 11, 1, 2, 0, 21),            # fadd f11, f1, f2
            A(63, 12, 1, 2, 4, 25),            # fmul f12, f1, f4
            (63 << 26) | (13 << 21) | (1 << 11) | (40 << 1),    # fneg f13, f1
            (63 << 26) | (14 << 21) | (3 << 11) | (264 << 1),   # fabs f14, f3
            (63 << 26) | (15 << 21) | (1 << 11) | (136 << 1),   # fnabs f15, f1
            (63 << 26) | (16 << 21) | (2 << 11) | (12 << 1),    # frsp f16, f2
            A(63, 17, 1, 2, 4, 23),            # fsel f17, f1, f2, f4
            A(63, 18, 3, 2, 4, 23),            # fsel f18, f3, f2, f4
            (59 << 26) | (19 << 21) | (2 << 11) | (24 << 1),    # fres f19, f2
            (63 << 26) | (20 << 21) | (4 << 11) | (26 << 1),    # frsqrte f20, f4
            (63 << 26) | (21 << 21) | (3 << 11) | (15 << 1),    # fctiwz f21, f3
            (63 << 26) | (22 << 21) | (2 << 11) | (14 << 1),    # fctiw f22, f2
            (63 << 26) | (25 << 21) | (1 << 11) | (15 << 1),    # fctiwz f25, f1
            (63 << 26) | (26 << 21) | (1 << 11) | (14 << 1),    # fctiw f26, f1
            (63 << 26) | (2 << 23) | (1 << 16) | (2 << 11),     # fcmpu cr2, f1, f2
            (63 << 26) | (1 << 21) | (38 << 1),                 # mtfsb1 1
            (63 << 26) | (1 << 21) | (70 << 1),                 # mtfsb0 1
            (63 << 26) | (2 << 21) | (38 << 1),                 # mtfsb1 2
            (63 << 26) | (23 << 21) | (583 << 1),               # mffs f23
            (63 << 26) | (0xFF << 17) | (24 << 11) | (711 << 1),  # mtfsf 0xff, f24
            (63 << 26) | (1 << 23) | (9 << 12) | (134 << 1),      # mtfsfi cr1, 9
            (63 << 26) | (3 << 23) | (1 << 18) | (64 << 1),       # mcrfs cr3, cr1
        ]
        body = r'''
    memset(&ppc, 0, sizeof ppc);
    ppc_fs(1, 1.5); ppc_fs(2, 2.25); ppc_fs(3, -3.0); ppc_fs(4, 4.0);
    { uint64_t bits = 0x0000000000001234ULL; memcpy(&ppc.f[24], &bits, 8); }
''' + "    %s();\n" % name + r'''
    if (fabs(ppc_fd(5) - 3.75) > 1e-5) return 1;
    if ((ppc.cr[1] & 7u) != 4u) return 2;          /* fadds. set CR1 GT */
    if (fabs(ppc_fd(6) - 3.375) > 1e-5) return 3;
    if (fabs(ppc_fd(7) - 3.75) > 1e-5) return 4;
    if (fabs(ppc_fd(8) + 3.75) > 1e-5) return 5;
    if (fabs(ppc_fd(9) + 0.75) > 1e-5) return 6;
    if (fabs(ppc_fd(10) - 1.5/2.25) > 1e-5) return 7;
    if (fabs(ppc_fd(11) - 3.75) > 1e-6) return 8;
    if (fabs(ppc_fd(12) - 6.0) > 1e-6) return 9;
    if (ppc_fd(13) != -1.5) return 10;
    if (ppc_fd(14) != 3.0) return 11;
    if (ppc_fd(15) != -1.5) return 12;
    if (ppc_fd(16) != 2.25) return 13;
    if (ppc_fd(17) != 4.0) return 14;
    if (ppc_fd(18) != 2.25) return 15;
    if (fabs(ppc_fd(19) - 1.0f/2.25f) > 1e-5) return 16;
    if (fabs(ppc_fd(20) - 0.5) > 1e-5) return 17;
    if ((uint32_t)ppc.f[21] != 0xFFFFFFFDu) return 18;
    if ((uint32_t)ppc.f[22] != 2u) return 19;
    if (ppc.cr[2] != 8u) return 20;                 /* fcmpu 1.5 < 2.25: LT */
    if ((uint32_t)ppc.f[23] != 0x20000000u) return 21; /* fpscr bit 2 set */
    if ((uint32_t)(ppc.f[23] >> 32) != 0xFFF80000u) return 22;
    if (ppc.fpscr != 0x00001234u) return 23;        /* mtfsf/mtfsfi/mcrfs */
    if (ppc.cr[3] != 9u) return 24;                 /* mcrfs cr3, cr1 */
    ppc_fs(1, NAN);
    ''' + "    %s();\n" % name + r'''
    if ((uint32_t)ppc.f[25] != 0x80000000u) return 25;
    if ((uint32_t)ppc.f[26] != 0x80000000u) return 26;
    ppc_fs(1, 1e30);
    ''' + "    %s();\n" % name + r'''
    if ((uint32_t)ppc.f[25] != 0x7FFFFFFFu) return 27;
    if ((uint32_t)ppc.f[26] != 0x7FFFFFFFu) return 28;
    ppc_fs(1, -1e30);
    ''' + "    %s();\n" % name + r'''
    if ((uint32_t)ppc.f[25] != 0x80000000u) return 29;
    if ((uint32_t)ppc.f[26] != 0x80000000u) return 30;
    return 0;
'''
        self.run_case(words, body)

    def test_powerpc_extra_emit_executes(self):
        X = self.X
        name = ppc_fname(self.AnalysisStub(), 0)
        words = [
            (63 << 26) | (5 << 21) | (2 << 11) | (22 << 1),      # fsqrt f5, f2
            (59 << 26) | (6 << 21) | (2 << 11) | (22 << 1),      # fsqrts f6, f2
            (31 << 26) | (1 << 21) | (2 << 16) | (595 << 1),     # mfsr r1, sr2
            (31 << 26) | (7 << 21) | (2 << 16) | (210 << 1),     # mtsr sr2, r7
            (31 << 26) | (1 << 21) | (2 << 16) | (595 << 1),     # mfsr r1, sr2
            X(31, rd=8, ra=2, rb=9, xo=242),                     # mtsrin r8, r9
            X(31, rd=10, ra=2, rb=9, xo=659),                    # mfsrin r10, r9
            X(31, rd=11, ra=3, rb=12, xo=983),                   # stfiwx f11, r3, r12
            X(31, ra=3, rb=12, xo=470),                          # dcbi r3, r12
        ]
        body = r'''
    memset(&ppc, 0, sizeof ppc);
    memset(mem + 0x200000, 0, 0x1000);
    ppc_fs(2, 9.0);
    ppc.r[7] = 0x12345678u;
    ppc.r[8] = 0xCAFEBABEu;
    ppc.r[9] = 0x50000000u;
    ppc.r[3] = 0x200500u; ppc.r[12] = 0x10u;
    { uint64_t bits = 0x3FF8000012345678ULL; memcpy(&ppc.f[11], &bits, 8); }
''' + "    %s();\n" % name + r'''
    if (fabs(ppc_fd(5) - 3.0) > 1e-9) return 1;
    if (fabs(ppc_fd(6) - 3.0) > 1e-6) return 2;
    if (ppc.r[1] != 0x12345678u) return 3;
    if (ppc.sr[2] != 0x12345678u || ppc.sr[5] != 0xCAFEBABEu) return 4;
    if (ppc.r[10] != 0xCAFEBABEu) return 5;
    if (RD32(0x200510u) != 0x12345678u) return 6;
    return 0;
'''
        self.run_case(words, body)


class MdefTest(unittest.TestCase):
    def test_mdef_resources_are_recompiled_and_registered(self):
        code0 = struct.pack(">IIII", 0, 0, 8, 0) + struct.pack(">HHHH", 0, 0, 1, 0)
        code1 = b"\0\0\0\0\x4e\x75"             # four-byte segment header, rts
        mdef = b"\x4e\x75"                       # rts
        fork = resource_fork([(b"CODE", 0, code0), (b"CODE", 1, code1), (b"MDEF", 128, mdef)])
        with tempfile.TemporaryDirectory() as tmp:
            game = config.load(game_dir(tmp))
            fork_path = os.path.join(tmp, "app.rsrc")
            with open(fork_path, "wb") as f:
                f.write(fork)
            out = os.path.join(tmp, "gen")
            prog, an, funcs = m68k_gen.generate(game, fork, fork_path, out, Layout())
            self.assertEqual(list(prog.mdefs), [128])
            seg = prog.mdefs[128]
            self.assertEqual((seg.num, seg.mdef_id), (None, 128))
            self.assertEqual(seg.base, prog.segments[1].base + 0x100)
            self.assertIs(prog.segment_at(seg.base), seg)
            self.assertIn(seg.base, funcs)
            with open(os.path.join(out, "image.c"), encoding="utf-8") as f:
                image = f.read()
            self.assertIn(f"{{ 128, 0x{seg.base:08X}u }},", image)
            self.assertIn("const int rt_mdef_count = 1;", image)
            self.assertTrue(os.path.exists(os.path.join(out, "mdef_0128.c")))
            self.assertTrue(os.path.exists(os.path.join(out, "mdef0128.bin")))
            with open(os.path.join(out, "blobs.c"), encoding="utf-8") as f:
                blobs = f.read()
            self.assertIn("rt_blob_mdef0128", blobs)

    def test_wdef_and_cdef_resources_are_recompiled_and_registered(self):
        code0 = struct.pack(">IIII", 0, 0, 8, 0) + struct.pack(">HHHH", 0, 0, 1, 0)
        code1 = b"\x00\x00\x00\x00\x4e\x75"             # four-byte segment header, rts
        wdef = b"\x4e\x75"                       # rts
        cdef = b"\x4e\x75"                       # rts
        fork = resource_fork([(b"CODE", 0, code0), (b"CODE", 1, code1),
                              (b"WDEF", 128, wdef), (b"CDEF", 129, cdef)])
        with tempfile.TemporaryDirectory() as tmp:
            game = config.load(game_dir(tmp))
            fork_path = os.path.join(tmp, "app.rsrc")
            with open(fork_path, "wb") as f:
                f.write(fork)
            out = os.path.join(tmp, "gen")
            prog, an, funcs = m68k_gen.generate(game, fork, fork_path, out, Layout())
            self.assertEqual(prog.defs[(b"WDEF", 128)].def_id, 128)
            self.assertEqual(prog.defs[(b"CDEF", 129)].def_id, 129)
            for typ, rid in ((b"WDEF", 128), (b"CDEF", 129)):
                seg = prog.defs[(typ, rid)]
                self.assertIs(prog.segment_at(seg.base), seg)
                self.assertIn(seg.base, funcs)
            with open(os.path.join(out, "image.c"), encoding="utf-8") as f:
                image = f.read()
            wseg = prog.defs[(b"WDEF", 128)]
            cseg = prog.defs[(b"CDEF", 129)]
            self.assertIn(f"{{ 0x57444546u, 128, 0x{wseg.base:08X}u }},", image)
            self.assertIn(f"{{ 0x43444546u, 129, 0x{cseg.base:08X}u }},", image)
            self.assertIn("const int rt_def_count = 2;", image)
            self.assertTrue(os.path.exists(os.path.join(out, "wdef_0128.c")))
            self.assertTrue(os.path.exists(os.path.join(out, "cdef_0129.c")))
            self.assertTrue(os.path.exists(os.path.join(out, "wdef0128.bin")))
            self.assertTrue(os.path.exists(os.path.join(out, "cdef0129.bin")))


class FpuEmitTest(unittest.TestCase):
    class AnalysisStub:
        @staticmethod
        def static_target(ea, at):
            return None, None

        @staticmethod
        def module_at(addr):
            return None

    @staticmethod
    def emit68k(hexbytes, branch_target=False, base=0x20000):
        code = bytes.fromhex(hexbytes) + b"\0" * 16
        dec = m68k.Decoder(lambda a, code=code: struct.unpack_from(">H", code, a - base)[0])
        first = dec.decode(base)
        tail = []
        pos = base + first.length
        while True:
            ins = dec.decode(pos)
            tail.append(ins)
            if ins.op == "rts":
                break
            pos += ins.length
        func = Function(base, False)
        func.insns[base] = first
        for ins in tail:
            func.insns[ins.addr] = ins
            if ins.op in ("bcc", "dbcc", "fbcc", "fdbcc", "bra"):
                func.branch_targets.add(ins.target)
        if branch_target:
            func.branch_targets.add(first.target)
        return emit_function(FpuEmitTest.AnalysisStub(), func, {})

    def test_fpu_arithmetic_and_moves_emit_runtime_calls(self):
        generated = self.emit68k("f21054224e75")  # fadd.d (a0),fp0 ; rts
        self.assertIn("rt_fpu_load(5,", generated)
        self.assertIn("rt_fpu_op(34,", generated)
        self.assertIn("rt_fpu_put(0,", generated)

        generated = self.emit68k("f20004004e75")  # fmove.x fp1,fp0 ; rts
        self.assertIn("rt_fpu_put(0, rt_fpu_op(0, cpu.fp[1], cpu.fp[0]));", generated)

        generated = self.emit68k("f20004624e75")  # fsadd.x fp1,fp0 ; rts
        self.assertIn("rt_fpu_put_forced(0, rt_fpu_op(98, cpu.fp[1], cpu.fp[0]));", generated)

        generated = self.emit68k("f22769804e75")  # fmove.x fp3,-(a7) ; rts
        self.assertIn("A(7) -= 12;", generated)
        self.assertIn("rt_fpu_store(2,", generated)
        self.assertNotIn("rt_fpu_test(cpu.fp[3]);", generated)

    def test_fpu_constants_control_and_branches_emit_runtime_calls(self):
        generated = self.emit68k("f2005d804e75")  # fmovecr.x #$00,fp3 ; rts
        self.assertIn("rt_fpu_rom(0)", generated)
        self.assertIn("rt_fpu_put(3, rt_fpu_rom(0));", generated)

        generated = self.emit68k("f23c9000400000004e75")  # fmove.l #$40000000,fpcr ; rts
        self.assertIn("rt_fpu_ctl_imm(4, 0x40000000u, 0x0u, 0x0u);", generated)

        generated = self.emit68k("f20090004e75")  # fmove.l d0,fpcr ; rts
        self.assertIn("rt_fpu_ctl_write(4, D(0));", generated)
        generated = self.emit68k("f200b0004e75")  # fmove.l fpcr,d0 ; rts
        self.assertIn("D(0) = rt_fpu_ctl_value(4);", generated)

        generated = self.emit68k("f21054224e75")  # fadd.d (a0),fp0 ; rts
        self.assertIn("cpu.fpiar = 0x20000u;", generated)

        generated = self.emit68k("f28e00044e714e75", branch_target=True)  # fbne.w *+4
        self.assertIn("rt_fpu_cond(14)", generated)
        self.assertIn("goto L_020006;", generated)

    def test_fnop_emits_no_branch(self):
        generated = self.emit68k("f28000004e75")  # fnop ; rts
        self.assertNotIn("rt_fpu_cond", generated)

    def test_generated_fnop_compiles_and_executes(self):
        generated = FpuEmitTest.emit68k("f2800000702a4e75")  # fnop ; moveq #42,d0 ; rts
        source = r'''
#include <stdio.h>
#include <stdint.h>
#include "cpu.h"

CPU cpu;
static uint8_t backing[1u << 24];
uint8_t *mem = backing;
#if !RT_CPU_PPC
uint32_t rt_addr_mask = ADDR_MASK_24;
#endif
void rt_fatal_at(uint32_t pc, const char *msg) { (void)pc; (void)msg; }
void rt_tail_jump(uint32_t addr) { (void)addr; }
''' + generated + r'''
int main(void) {
    cpu.d[0] = 99;
    f_020000();
    if (cpu.d[0] != 42) return 1;
    puts("generated fnop ok");
    return 0;
}
'''
        compile_and_run_c(source)


class BitfieldEmitTest(unittest.TestCase):
    def test_generated_bitfield_code_compiles_and_executes(self):
        sequence = "".join((
            "e9c01708",
            "efc02608",
            "e9d06948",
            "edd04108",
            "ecd00004",
            "eed00104",
            "ead00008",
            "efd07008",
            "4e75",
        ))
        generated = FpuEmitTest.emit68k(sequence)
        source = r'''
#include <stdio.h>
#include <stdint.h>
#include "cpu.h"

CPU cpu;
static uint8_t backing[1u << 24];
uint8_t *mem = backing;
#if !RT_CPU_PPC
uint32_t rt_addr_mask = ADDR_MASK_24;
#endif
void rt_fatal_at(uint32_t pc, const char *msg) { (void)pc; (void)msg; }
void rt_tail_jump(uint32_t addr) { (void)addr; }
''' + generated + r'''
int main(void) {
    cpu.d[0] = 0x12345678u;
    cpu.d[2] = 0xA5u;
    cpu.d[5] = 0xFFFFFFFCu;
    cpu.d[7] = 0xA5u;
    cpu.a[0] = 0x5000;
    mem[0x4FFF] = 0x3C;
    mem[0x5000] = 0xF0;
    mem[0x5001] = 0x80;
    cpu.x = 1;
    f_020000();
    if (cpu.d[1] != 0x81u) { printf("bfextu wrap %08X\n", cpu.d[1]); return 1; }
    if (cpu.d[0] != 0x123456A5u) { printf("bfins reg %08X\n", cpu.d[0]); return 2; }
    if (cpu.d[6] != 0xCFu) { printf("bfextu mem %08X\n", cpu.d[6]); return 3; }
    if (cpu.d[4] != 8u) { printf("bfffo %08X\n", cpu.d[4]); return 4; }
    if (mem[0x5000] != 0xA5) { printf("bf memory %02X\n", mem[0x5000]); return 5; }
    if (!(cpu.x && cpu.n && !cpu.z && !cpu.v && !cpu.c)) {
        printf("flags X%u N%u Z%u V%u C%u\n", cpu.x, cpu.n, cpu.z, cpu.v, cpu.c);
        return 6;
    }
    puts("generated bitfields ok");
    return 0;
}
'''
        compile_and_run_c(source)

    def test_generated_bitfield_extract_sign_test_and_dynamic_width(self):
        generated = FpuEmitTest.emit68k("ebc01008e9c03022e8c001044e75")
        source = r'''
#include <stdio.h>
#include <stdint.h>
#include "cpu.h"

CPU cpu;
static uint8_t backing[1u << 24];
uint8_t *mem = backing;
#if !RT_CPU_PPC
uint32_t rt_addr_mask = ADDR_MASK_24;
#endif
void rt_fatal_at(uint32_t pc, const char *msg) { (void)pc; (void)msg; }
void rt_tail_jump(uint32_t addr) { (void)addr; }
''' + generated + r'''
int main(void) {
    cpu.x = 1;
    cpu.d[0] = 0x88000000u;
    cpu.d[2] = 0;
    f_020000();
    if (cpu.d[1] != 0xFFFFFF88u || cpu.d[3] != 0x88000000u) return 1;
    if (!(cpu.x && cpu.n && !cpu.z && !cpu.v && !cpu.c)) return 2;
    cpu.d[0] = 0;
    cpu.d[2] = 8;
    cpu.z = 0;
    f_020000();
    if (cpu.d[1] != 0 || cpu.d[3] != 0) return 3;
    if (!(cpu.x && !cpu.n && cpu.z && !cpu.v && !cpu.c)) return 4;
    puts("generated bitfield variants ok");
    return 0;
}
'''
        compile_and_run_c(source)


class BitfieldFullIndexEmitTest(unittest.TestCase):
    def test_full_format_index_without_memory_indirection(self):
        generated = FpuEmitTest.emit68k("e9f031081930000000044e75")
        source = r'''
#include <stdio.h>
#include <stdint.h>
#include "cpu.h"

CPU cpu;
static uint8_t backing[1u << 24];
uint8_t *mem = backing;
#if !RT_CPU_PPC
uint32_t rt_addr_mask = ADDR_MASK_24;
#endif
void rt_fatal_at(uint32_t pc, const char *msg) { (void)pc; (void)msg; }
void rt_tail_jump(uint32_t addr) { (void)addr; }
''' + generated + r'''
int main(void) {
    cpu.a[0] = 0x5000;
    cpu.d[1] = 2;
    mem[0x5006] = 0x12;
    mem[0x5007] = 0x34;
    f_020000();
    if (cpu.d[3] != 0x23) return 1;
    puts("generated full-format indexed bitfield ok");
    return 0;
}
'''
        compile_and_run_c(source)

    def test_full_format_preindexed_memory_indirection(self):
        generated = FpuEmitTest.emit68k("e9f0310819320000000400044e75")
        source = r'''
#include <stdio.h>
#include <stdint.h>
#include "cpu.h"

CPU cpu;
static uint8_t backing[1u << 24];
uint8_t *mem = backing;
#if !RT_CPU_PPC
uint32_t rt_addr_mask = ADDR_MASK_24;
#endif
void rt_fatal_at(uint32_t pc, const char *msg) { (void)pc; (void)msg; }
void rt_tail_jump(uint32_t addr) { (void)addr; }
''' + generated + r'''
int main(void) {
    cpu.a[0] = 0x5000;
    cpu.d[1] = 2;
    WR32(0x5006, 0x6000);
    mem[0x6004] = 0x12;
    mem[0x6005] = 0x34;
    f_020000();
    if (cpu.d[3] != 0x23) return 1;
    puts("generated memory-indirect bitfield ok");
    return 0;
}
'''
        compile_and_run_c(source)


class CasBoundsEmitTest(unittest.TestCase):
    PRELUDE = r'''
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "cpu.h"

CPU cpu;
static uint8_t backing[1u << 24];
uint8_t *mem = backing;
#if !RT_CPU_PPC
uint32_t rt_addr_mask = ADDR_MASK_24;
#endif
static unsigned fatals;
static const char *last_msg;
void rt_fatal_at(uint32_t pc, const char *msg) { (void)pc; fatals++; last_msg = msg; }
void rt_tail_jump(uint32_t addr) { (void)addr; }
'''

    def run_generated(self, hexbytes, body):
        generated = FpuEmitTest.emit68k(hexbytes + "4e75")
        source = (self.PRELUDE + generated + chr(10) + "int main(void) {" + chr(10) + body + chr(10) +
                  "    return 0;" + chr(10) + "}" + chr(10))
        compile_and_run_c(source)

    def test_cas_success_and_failure(self):
        self.run_generated("0ed00040", r'''
    cpu.x = 1;
    cpu.a[0] = 0x5000;
    WR32(0x5000, 10);
    cpu.d[0] = 10;
    cpu.d[1] = 20;
    f_020000();
    if (RD32(0x5000) != 20 || cpu.d[0] != 10) return 1;
    if (!(cpu.x && !cpu.n && cpu.z && !cpu.v && !cpu.c)) return 2;
    WR32(0x5000, 15);
    cpu.d[0] = 10;
    cpu.d[1] = 20;
    f_020000();
    if (RD32(0x5000) != 15 || cpu.d[0] != 15) return 3;
    if (!(!cpu.n && !cpu.z && !cpu.v && !cpu.c)) return 4;
    WR32(0x5000, 5);
    cpu.d[0] = 10;
    f_020000();
    if (!(cpu.n && !cpu.z && !cpu.v && cpu.c)) return 5;
    puts("generated cas ok");
''')

    def test_cas2_success_and_failure(self):
        self.run_generated("0cfc808090c1", r'''
    cpu.x = 1;
    cpu.a[0] = 0x5000;
    cpu.a[1] = 0x5002;
    WR16(0x5000, 100);
    WR16(0x5002, 200);
    cpu.d[0] = 100;
    cpu.d[1] = 200;
    cpu.d[2] = 101;
    cpu.d[3] = 201;
    f_020000();
    if (RD16(0x5000) != 101 || RD16(0x5002) != 201) return 1;
    if (!(cpu.x && !cpu.n && cpu.z && !cpu.v && !cpu.c)) return 2;
    WR16(0x5000, 100);
    WR16(0x5002, 202);
    cpu.d[0] = 0xAAAA0000u | 100;
    cpu.d[1] = 0xBBBB0000u | 200;
    cpu.d[2] = 101;
    cpu.d[3] = 201;
    f_020000();
    if (RD16(0x5000) != 100 || RD16(0x5002) != 202) return 3;
    if ((cpu.d[0] & 0xFFFFu) != 100 || (cpu.d[1] & 0xFFFFu) != 202) return 4;
    if ((cpu.d[0] & 0xFFFF0000u) != 0xAAAA0000u || (cpu.d[1] & 0xFFFF0000u) != 0xBBBB0000u) return 5;
    if (cpu.z) return 6;
    puts("generated cas2 ok");
''')

    def test_cas2_shared_compare_register_keeps_first_operand(self):
        self.run_generated("0cfc804290c2", r'''
    cpu.a[0] = 0x5000;
    cpu.a[1] = 0x5002;
    WR16(0x5000, 0x2222);
    WR16(0x5002, 0x3333);
    cpu.d[1] = 0x1111;
    cpu.d[2] = 0xAAAA1111u;
    cpu.d[3] = 0x4444;
    f_020000();
    if (cpu.d[2] != 0xAAAA2222u) return 1;
    if (RD16(0x5000) != 0x2222 || RD16(0x5002) != 0x3333) return 2;
    puts("generated cas2 shared compare register ok");
''')
        self.run_generated("0efc804290c2", r'''
    cpu.a[0] = 0x5000;
    cpu.a[1] = 0x5004;
    WR32(0x5000, 0x22222222u);
    WR32(0x5004, 0x33333333u);
    cpu.d[1] = 0x11111111u;
    cpu.d[2] = 0xAAAA1111u;
    cpu.d[3] = 0x44444444u;
    f_020000();
    if (cpu.d[2] != 0x22222222u) return 3;
    puts("generated cas2 long shared compare register ok");
''')

    def test_cmp2_bounds_flags(self):
        self.run_generated("00d00000", r'''
    cpu.a[0] = 0x5000;
    mem[0x5000] = 10;
    mem[0x5001] = 20;
    cpu.x = 1;
    cpu.d[0] = 15;
    f_020000();
    if (!cpu.x || cpu.z || cpu.c) return 1;
    cpu.d[0] = 10;
    f_020000();
    if (!cpu.z || cpu.c) return 2;
    cpu.d[0] = 21;
    f_020000();
    if (cpu.z || !cpu.c) return 3;
    mem[0x5000] = 16;
    mem[0x5001] = 240;
    cpu.d[0] = 0xECu;
    f_020000();
    if (cpu.z || cpu.c) return 4;
    cpu.d[0] = 0;
    f_020000();
    if (cpu.z || !cpu.c) return 5;
    puts("generated cmp2 ok");
''')

    def test_chk2_traps_only_out_of_bounds(self):
        self.run_generated("02d00800", r'''
    cpu.a[0] = 0x5000;
    WR16(0x5000, 10);
    WR16(0x5002, 20);
    fatals = 0;
    cpu.d[0] = 15;
    f_020000();
    if (fatals != 0) return 1;
    cpu.d[0] = 30;
    f_020000();
    if (fatals != 1 || strcmp(last_msg, "CHK2")) return 2;
    puts("generated chk2 ok");
''')


class PackEmitTest(unittest.TestCase):
    PRELUDE = r'''
#include <stdio.h>
#include <stdint.h>
#include "cpu.h"

CPU cpu;
static uint8_t backing[1u << 24];
uint8_t *mem = backing;
#if !RT_CPU_PPC
uint32_t rt_addr_mask = ADDR_MASK_24;
#endif
void rt_fatal_at(uint32_t pc, const char *msg) { (void)pc; (void)msg; }
void rt_tail_jump(uint32_t addr) { (void)addr; }
'''

    def run_generated(self, hexbytes, body):
        generated = FpuEmitTest.emit68k(hexbytes + "4e75")
        source = (self.PRELUDE + generated + chr(10) + "int main(void) {" + chr(10) + body + chr(10) +
                  "    return 0;" + chr(10) + "}" + chr(10))
        compile_and_run_c(source)

    def test_pack_unpk_registers(self):
        self.run_generated("8541000089833030", r'''
    cpu.x = cpu.n = cpu.z = cpu.v = cpu.c = 1;
    cpu.d[1] = 0x11113432u;
    cpu.d[2] = 0x22222200u;
    cpu.d[3] = 0x00000042u;
    cpu.d[4] = 0x44440000u;
    f_020000();
    if (cpu.d[2] != 0x22222242u) return 1;
    if (cpu.d[4] != 0x44443432u) return 2;
    if (!(cpu.x && cpu.n && cpu.z && cpu.v && cpu.c)) return 3;
    puts("generated pack registers ok");
''')

    def test_pack_unpk_predecrement_memory(self):
        self.run_generated("85490000", r'''
    cpu.x = cpu.n = cpu.z = cpu.v = cpu.c = 1;
    cpu.a[1] = 0x5002;
    cpu.a[2] = 0x5101;
    mem[0x5000] = 0x33;
    mem[0x5001] = 0x34;
    mem[0x5100] = 0;
    f_020000();
    if (mem[0x5100] != 0x34) return 1;
    if (cpu.a[1] != 0x5000 || cpu.a[2] != 0x5100) return 2;
    if (!(cpu.x && cpu.n && cpu.z && cpu.v && cpu.c)) return 3;
    puts("generated pack memory ok");
''')
        self.run_generated("85893030", r'''
    cpu.a[1] = 0x5001;
    cpu.a[2] = 0x5102;
    mem[0x5000] = 0x42;
    f_020000();
    if (mem[0x5100] != 0x34 || mem[0x5101] != 0x32) return 4;
    if (cpu.a[1] != 0x5000 || cpu.a[2] != 0x5100) return 5;
    puts("generated unpk memory ok");
''')

    def test_pack_unpk_stack_predecrement_widths(self):
        self.run_generated("8d4f0000", r'''
    cpu.a[7] = 0x5004;
    cpu.a[6] = 0x5101;
    mem[0x5002] = 0x34;
    mem[0x5003] = 0x32;
    f_020000();
    if (cpu.a[7] != 0x5006) return 1;
    if (cpu.a[6] != 0x5100 || mem[0x5100] != 0x42) return 2;
    puts("generated pack stack source ok");
''')
        self.run_generated("8f8e3030", r'''
    cpu.a[6] = 0x5001;
    cpu.a[7] = 0x5104;
    mem[0x5000] = 0x42;
    f_020000();
    if (cpu.a[6] != 0x5000) return 3;
    if (cpu.a[7] != 0x5106) return 4;
    if (mem[0x5102] != 0x34 || mem[0x5103] != 0x32) return 5;
    puts("generated unpk stack destination ok");
''')


class BcdEmitTest(unittest.TestCase):
    PRELUDE = r'''
#include <stdio.h>
#include <stdint.h>
#include "cpu.h"

CPU cpu;
static uint8_t backing[1u << 24];
uint8_t *mem = backing;
#if !RT_CPU_PPC
uint32_t rt_addr_mask = ADDR_MASK_24;
#endif
void rt_fatal_at(uint32_t pc, const char *msg) { (void)pc; (void)msg; }
void rt_tail_jump(uint32_t addr) { (void)addr; }
'''

    def run_generated(self, hexbytes, body):
        generated = FpuEmitTest.emit68k(hexbytes + "4e75")
        source = (self.PRELUDE + generated + chr(10) + "int main(void) {" + chr(10) + body + chr(10) +
                  "    return 0;" + chr(10) + "}" + chr(10))
        compile_and_run_c(source)

    def test_abcd_registers(self):
        self.run_generated("c101", r'''
    cpu.z = 1;
    cpu.x = cpu.c = 0;
    cpu.d[0] = 0x12345609u;
    cpu.d[1] = 0x76543209u;
    f_020000();
    if (cpu.d[0] != 0x12345618u) return 1;
    if (cpu.x || cpu.c || cpu.z) return 2;
    cpu.z = 0;
    cpu.d[0] = 0x99;
    cpu.d[1] = 0x01;
    f_020000();
    if ((cpu.d[0] & 0xFFu) != 0) return 3;
    if (!cpu.x || !cpu.c || cpu.z) return 4;
    cpu.d[0] = 9;
    cpu.d[1] = 9;
    cpu.x = 1;
    cpu.z = 1;
    f_020000();
    if ((cpu.d[0] & 0xFFu) != 0x19) return 5;
    if (cpu.x || cpu.c || cpu.z) return 6;
    puts("generated abcd registers ok");
''')

    def test_abcd_predecrement_memory(self):
        self.run_generated("c109", r'''
    cpu.a[1] = 0x5001;
    cpu.a[0] = 0x5101;
    mem[0x5000] = 0x09;
    mem[0x5100] = 0x09;
    f_020000();
    if (mem[0x5100] != 0x18) return 1;
    if (cpu.a[1] != 0x5000 || cpu.a[0] != 0x5100) return 2;
    if (cpu.x || cpu.c || cpu.z) return 3;
    puts("generated abcd memory ok");
''')

    def test_sbcd_registers(self):
        self.run_generated("8101", r'''
    cpu.z = 1;
    cpu.x = cpu.c = 0;
    cpu.d[0] = 0x12345618u;
    cpu.d[1] = 0x76543209u;
    f_020000();
    if (cpu.d[0] != 0x12345609u) return 1;
    if (cpu.x || cpu.c || cpu.z) return 2;
    cpu.z = 0;
    cpu.d[0] = 0;
    cpu.d[1] = 1;
    f_020000();
    if ((cpu.d[0] & 0xFFu) != 0x99) return 3;
    if (!cpu.x || !cpu.c || cpu.z) return 4;
    cpu.d[0] = 0x10;
    cpu.d[1] = 0;
    cpu.x = 1;
    cpu.z = 1;
    f_020000();
    if ((cpu.d[0] & 0xFFu) != 0x09) return 5;
    if (cpu.x || cpu.c || cpu.z) return 6;
    puts("generated sbcd registers ok");
''')

    def test_nbcd_register_and_memory(self):
        self.run_generated("4800", r'''
    cpu.z = 1;
    cpu.x = cpu.c = 0;
    cpu.d[0] = 0x12345619u;
    f_020000();
    if (cpu.d[0] != 0x12345681u) return 1;
    if (!cpu.x || !cpu.c || cpu.z) return 2;
    cpu.d[0] = 0;
    cpu.z = 1;
    cpu.x = cpu.c = 1;
    f_020000();
    if ((cpu.d[0] & 0xFFu) != 0x99) return 3;
    if (!cpu.x || !cpu.c || cpu.z) return 4;
    cpu.d[0] = 0;
    cpu.x = cpu.c = 0;
    cpu.z = 1;
    f_020000();
    if ((cpu.d[0] & 0xFFu) != 0) return 5;
    if (cpu.x || cpu.c || !cpu.z) return 6;
    puts("generated nbcd register ok");
''')
        self.run_generated("4810", r'''
    cpu.a[0] = 0x5000;
    mem[0x5000] = 0x19;
    cpu.z = 1;
    cpu.x = cpu.c = 0;
    f_020000();
    if (mem[0x5000] != 0x81) return 1;
    if (!cpu.x || !cpu.c || cpu.z) return 2;
    puts("generated nbcd memory ok");
''')


class MovepEmitTest(unittest.TestCase):
    PRELUDE = r'''
#include <stdio.h>
#include <stdint.h>
#include "cpu.h"

CPU cpu;
static uint8_t backing[1u << 24];
uint8_t *mem = backing;
#if !RT_CPU_PPC
uint32_t rt_addr_mask = ADDR_MASK_24;
#endif
void rt_fatal_at(uint32_t pc, const char *msg) { (void)pc; (void)msg; }
void rt_tail_jump(uint32_t addr) { (void)addr; }
'''

    def run_generated(self, hexbytes, body):
        generated = FpuEmitTest.emit68k(hexbytes + "4e75")
        source = (self.PRELUDE + generated + chr(10) + "int main(void) {" + chr(10) + body + chr(10) +
                  "    return 0;" + chr(10) + "}" + chr(10))
        compile_and_run_c(source)

    def test_movep_memory_to_register(self):
        self.run_generated("0308000405480008", r'''
    cpu.x = cpu.n = cpu.z = cpu.v = cpu.c = 1;
    cpu.a[0] = 0x5000;
    cpu.d[1] = 0xAAAA0000u;
    cpu.d[2] = 0;
    mem[0x5004] = 0x12;
    mem[0x5006] = 0x34;
    mem[0x5008] = 0x11;
    mem[0x500A] = 0x22;
    mem[0x500C] = 0x33;
    mem[0x500E] = 0x44;
    f_020000();
    if (cpu.d[1] != 0xAAAA1234u) return 1;
    if (cpu.d[2] != 0x11223344u) return 2;
    if (!(cpu.x && cpu.n && cpu.z && cpu.v && cpu.c)) return 3;
    puts("generated movep loads ok");
''')

    def test_movep_register_to_memory(self):
        self.run_generated("0388000405c90008", r'''
    cpu.x = cpu.n = cpu.z = cpu.v = cpu.c = 1;
    cpu.a[0] = 0x5000;
    cpu.a[1] = 0x5000;
    cpu.d[1] = 0xAAAA5678u;
    cpu.d[2] = 0x11223344u;
    mem[0x5004] = mem[0x5006] = mem[0x5008] = mem[0x500A] = mem[0x500C] = mem[0x500E] = 0;
    f_020000();
    if (mem[0x5004] != 0x56 || mem[0x5006] != 0x78) return 1;
    if (mem[0x5008] != 0x11 || mem[0x500A] != 0x22 || mem[0x500C] != 0x33 || mem[0x500E] != 0x44) return 2;
    if (!(cpu.x && cpu.n && cpu.z && cpu.v && cpu.c)) return 3;
    puts("generated movep store ok");
''')


class TrapEmitTest(unittest.TestCase):
    PRELUDE = r'''
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "cpu.h"

CPU cpu;
static uint8_t backing[1u << 24];
uint8_t *mem = backing;
#if !RT_CPU_PPC
uint32_t rt_addr_mask = ADDR_MASK_24;
#endif
static unsigned fatals;
static const char *last_msg;
void rt_fatal_at(uint32_t pc, const char *msg) { (void)pc; fatals++; last_msg = msg; }
void rt_tail_jump(uint32_t addr) { (void)addr; }
'''

    def run_generated(self, hexbytes, body):
        generated = FpuEmitTest.emit68k(hexbytes + "4e75")
        source = (self.PRELUDE + generated + chr(10) + "int main(void) {" + chr(10) + body + chr(10) +
                  "    return 0;" + chr(10) + "}" + chr(10))
        compile_and_run_c(source)

    def test_trap_reports_vector(self):
        self.run_generated("4e43", r'''
    fatals = 0;
    last_msg = 0;
    f_020000();
    if (fatals != 1 || !last_msg || strcmp(last_msg, "TRAP #3")) return 1;
    puts("generated trap ok");
''')

    def test_trapv_only_on_overflow(self):
        self.run_generated("4e76", r'''
    fatals = 0;
    cpu.v = 0;
    f_020000();
    if (fatals != 0) return 1;
    cpu.v = 1;
    f_020000();
    if (fatals != 1 || strcmp(last_msg, "TRAPV")) return 2;
    puts("generated trapv ok");
''')

    def test_trapcc_uses_condition(self):
        self.run_generated("57fa1234", r'''
    fatals = 0;
    cpu.z = 0;
    f_020000();
    if (fatals != 0) return 1;
    cpu.z = 1;
    f_020000();
    if (fatals != 1 || strcmp(last_msg, "TRAPcc eq")) return 2;
    puts("generated trapcc ok");
''')


class FpuRuntimeTest(unittest.TestCase):
    HARNESS = r'''
#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include "cpu.h"

CPU cpu;
static uint8_t backing[1u << 24];
uint8_t *mem = backing;
#if !RT_CPU_PPC
uint32_t rt_addr_mask = ADDR_MASK_24;
#endif
static int failures;

#define CHECK(expr) do { \
    if (!(expr)) { \
        printf("FAIL %d: %s\n", __LINE__, #expr); \
        failures++; \
    } \
} while (0)

int main(void) {
    cpu.fp[0] = 1.0L;
    cpu.fpcr = 0x1234;
    cpu.fpsr = 0x5678;
    rt_fpu_reset();
    CHECK(isnan(cpu.fp[0]));
    CHECK(cpu.fpcr == 0 && cpu.fpsr == 0 && cpu.fpiar == 0);
    CHECK(!cpu.fp_n && !cpu.fp_z && !cpu.fp_i && !cpu.fp_nan);

    cpu.fp[0] = 1.5L;
    rt_fpu_put(0, rt_fpu_op(0x22, 2.25L, cpu.fp[0]));
    CHECK(fabsl(cpu.fp[0] - 3.75L) < 1e-18L);
    CHECK(!cpu.fp_n && !cpu.fp_z && !cpu.fp_i && !cpu.fp_nan);
    rt_fpu_put(0, rt_fpu_op(0x28, 2.25L, 1.5L));
    CHECK(cpu.fp[0] == -0.75L);
    CHECK(cpu.fp_n && !cpu.fp_z);

    cpu.fpsr = 0;
    CHECK(rt_fpu_op(0x21, 2.0L, -5.0L) == -1.0L);
    CHECK((cpu.fpsr & 0xFF0000u) == 0x820000u);
    cpu.fpsr = 0;
    CHECK(rt_fpu_op(0x25, 2.0L, -5.0L) == -1.0L);
    CHECK((cpu.fpsr & 0xFF0000u) == 0x820000u);

    rt_fpu_sincos(acosl(-1.0L) / 2.0L, 0, 1);
    CHECK(fabsl(cpu.fp[0] - 1.0L) < 1e-15L);
    CHECK(fabsl(cpu.fp[1]) < 1e-15L);

    cpu.fpcr = 0;
    CHECK(rt_fpu_op(0x63, 1.0L + 0x1p-30L, 1.0L) == 1.0L);  /* fsmul forces single precision */

    cpu.fpcr = 1u << 6;
    rt_fpu_put(0, 1.0L + 0x1p-30L);
    CHECK(cpu.fp[0] == 1.0L);  /* fmove/arithmetic results round to the precision selected in fpcr */
    rt_fpu_put_forced(1, 1.0L + 0x1p-30L);
    CHECK(cpu.fp[1] == 1.0L + 0x1p-30L);  /* forced-precision fs/fd results round regardless of fpcr */
    cpu.fpcr = 0;

    rt_fpu_compare(1.0L, 2.0L);
    CHECK(cpu.fp_n && !cpu.fp_z && !cpu.fp_nan);
    CHECK(rt_fpu_cond(4));
    rt_fpu_compare(2.0L, 2.0L);
    CHECK(!cpu.fp_n && cpu.fp_z && rt_fpu_cond(1));
    rt_fpu_compare(-0.0L, 0.0L);
    CHECK(cpu.fp_n && cpu.fp_z && !cpu.fp_i && !cpu.fp_nan);
    rt_fpu_compare(NAN, 2.0L);
    CHECK(cpu.fp_nan && rt_fpu_cond(8));

    rt_fpu_store(2, 0x1000, 1.25L, 0);
    CHECK(mem[0x1000] == 0x3F && mem[0x1001] == 0xFF);
    CHECK(mem[0x1004] == 0xA0 && mem[0x1005] == 0);
    CHECK(rt_fpu_load(2, 0x1000) == 1.25L);

    mem[0x1100] = 0x3F; mem[0x1101] = 0xF0;
    for (int i = 2; i < 8; i++) mem[0x1100 + i] = 0;
    CHECK(rt_fpu_load(5, 0x1100) == 1.0L);
    rt_fpu_store(5, 0x1110, 1.0L, 0);
    CHECK(mem[0x1110] == 0x3F && mem[0x1111] == 0xF0);

    rt_fpu_store(3, 0x1200, 123.456L, 0);
    CHECK(mem[0x1200] == 0 && mem[0x1201] == 2 && mem[0x1202] == 0 && mem[0x1203] == 1);
    CHECK(mem[0x1204] == 0x23 && mem[0x1205] == 0 && mem[0x1208] == 0);
    CHECK(fabsl(rt_fpu_load(3, 0x1200) - 123.0L) < 1e-15L);
    rt_fpu_store(3, 0x1200, 123.456L, -1);
    CHECK(mem[0x1204] == 0x23 && mem[0x1205] == 0x50);
    CHECK(fabsl(rt_fpu_load(3, 0x1200) - 123.5L) < 1e-15L);

    cpu.fpcr = 3u << 4;  /* round toward plus infinity */
    rt_fpu_store(3, 0x1300, 0.001L, 0);
    CHECK(rt_fpu_load(3, 0x1300) == 1.0L);
    cpu.fpcr = 2u << 4;  /* round toward minus infinity */
    rt_fpu_store(3, 0x1300, -0.001L, 0);
    CHECK(rt_fpu_load(3, 0x1300) == -1.0L);
    cpu.fpcr = 0;

    CHECK(rt_fpu_reg_value(6, 0xFEu) == -2.0L);
    CHECK((rt_fpu_reg_store_value(4, -2.7L) & 0xFFFFu) == 0xFFFDu);
    CHECK((int32_t)rt_fpu_reg_store_value(0, NAN) == INT32_MAX);
    CHECK((int32_t)rt_fpu_reg_store_value(0, -NAN) == INT32_MIN);

    cpu.fp[0] = 11.0L;
    cpu.fp[7] = 77.0L;
    rt_fpu_movem_data(0x2000, 0x80, 1, 1, 0);
    cpu.fp[0] = cpu.fp[7] = 0.0L;
    rt_fpu_movem_data(0x2000, 0x80, 0, 1, 0);
    CHECK(cpu.fp[0] == 11.0L && cpu.fp[7] == 0.0L);
    cpu.fp[0] = 11.0L;
    cpu.fp[7] = 77.0L;
    rt_fpu_movem_data(0x2100, 0x01, 1, 0, 0);
    cpu.fp[0] = cpu.fp[7] = 0.0L;
    rt_fpu_movem_data(0x2100, 0x01, 0, 0, 0);
    CHECK(cpu.fp[0] == 11.0L && cpu.fp[7] == 0.0L);

    cpu.fpcr = 0x1234;
    cpu.fpsr = 0x01000000u;
    cpu.fpiar = 0x23456u;
    rt_fpu_movem_ctl(0x3000, 7, 1, 0);
    cpu.fpcr = cpu.fpsr = cpu.fpiar = 0;
    rt_fpu_movem_ctl(0x3000, 7, 0, 0);
    CHECK(cpu.fpcr == 0x1230);
    CHECK((cpu.fpsr & 0xFF000000u) == 0x01000000u);
    CHECK(cpu.fpiar == 0x23456u);

    rt_fpu_ctl_write(4, 0xFFFFFFFFu);
    CHECK(cpu.fpcr == 0xFFF0u);
    rt_fpu_ctl_write(2, 0xFFFFFFFFu);
    CHECK(cpu.fpsr == 0x0FFFFFF8u);
    rt_fpu_ctl_imm(7, 0x10u, 0x01000000u, 0x23456u);
    CHECK(cpu.fpcr == 0x10u);
    CHECK((cpu.fpsr & 0xFF000000u) == 0x01000000u);
    CHECK(cpu.fpiar == 0x23456u);
    CHECK(rt_fpu_ctl_value(4) == 0x10u);

    CHECK(rt_fpu_save(0x4000) == 28);
    CHECK((mem[0x4000] << 8 | mem[0x4001]) == 0x3F18);
    WR32(0x4000, 0);
    cpu.fp[0] = 1.0L;
    CHECK(rt_fpu_restore(0x4000) == 4);
    CHECK(isnan(cpu.fp[0]));

    if (failures) {
        printf("%d failures\n", failures);
        return 1;
    }
    puts("fpu harness ok");
    return 0;
}
'''

    def compile_and_run(self, source):
        compile_and_run_c(source)

    def test_fpu_runtime_helpers(self):
        self.compile_and_run(self.HARNESS)

    def test_generated_fpu_code_compiles_and_executes(self):
        one_point_five = "3fff0000c000000000000000"
        quarter = "3ffd00008000000000000000"
        sequence = "f23c4800" + one_point_five + "f23c4822" + quarter + "f21068004e75"
        generated = FpuEmitTest.emit68k(sequence)
        source = r'''
#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include "cpu.h"

CPU cpu;
static uint8_t backing[1u << 24];
uint8_t *mem = backing;
#if !RT_CPU_PPC
uint32_t rt_addr_mask = ADDR_MASK_24;
#endif
void rt_fatal_at(uint32_t pc, const char *msg) { (void)pc; (void)msg; }
void rt_tail_jump(uint32_t addr) { (void)addr; }
''' + generated + r'''
int main(void) {
    static const uint8_t expected[12] = { 0x3F, 0xFF, 0, 0, 0xE0, 0, 0, 0, 0, 0, 0, 0 };
    rt_fpu_reset();
    cpu.a[0] = 0x5000;
    cpu.a[7] = 0x8000;
    f_020000();
    if (cpu.fp[0] != 1.75L) {
        printf("bad fp0 %.17Lg\n", cpu.fp[0]);
        return 1;
    }
    for (int i = 0; i < 12; i++) {
        if (mem[0x5000 + i] != expected[i]) {
            printf("bad extended byte %d: %02x\n", i, mem[0x5000 + i]);
            return 1;
        }
    }
    puts("generated fpu ok");
    return 0;
}
'''
        self.compile_and_run(source)

    def test_generated_fpu_branch_compiles_and_executes(self):
        sequence = "f281000670006002702a4e75"  # fbeq target; moveq #0; bra merge; target: moveq #42; rts
        generated = FpuEmitTest.emit68k(sequence, branch_target=True)
        source = r'''
#include <stdio.h>
#include <stdint.h>
#include "cpu.h"

CPU cpu;
static uint8_t backing[1u << 24];
uint8_t *mem = backing;
#if !RT_CPU_PPC
uint32_t rt_addr_mask = ADDR_MASK_24;
#endif
void rt_fatal_at(uint32_t pc, const char *msg) { (void)pc; (void)msg; }
void rt_tail_jump(uint32_t addr) { (void)addr; }
''' + generated + r'''
int main(void) {
    cpu.fp_z = 1;
    cpu.d[0] = 99;
    f_020000();
    if (cpu.d[0] != 42) return 1;
    cpu.fp_z = 0;
    cpu.d[0] = 99;
    f_020000();
    if (cpu.d[0] != 0) return 2;
    puts("generated fpu branch ok");
    return 0;
}
'''
        self.compile_and_run(source)

    def test_generated_fpu_instruction_matrix_compiles_and_executes(self):
        sequence = "".join((
            "f23c4800" + "3fff00008000000000000000",       # fmove.x #1,fp0
            "f2106800",                                   # fmove.x fp0,(a0)
            "f23c9c00" + "000000010000000200000003",       # fmove.l #...,fpcr/fpsr/fpiar
            "f210f0c0",                                   # fmovem.x fp0/fp1,(a0)
            "f227e0c0",                                   # fmovem.x fp0/fp1,-(a7)
            "f218d0c0",                                   # fmovem.x (a0)+,fp0/fp1
            "f23ad0800000",                               # fmovem.x 0(pc),fp0
            "f2600001",                                   # fseq.b -(a0)
            "f327", "f35f",                               # fsave -(a7); frestore (a7)+
            "f27a00001234",                               # ftrapf.w #$1234
            "f27b000000000000",                           # ftrapf.l #0
            "f27c0000",                                   # ftrapf
            "4e75",
        ))
        generated = FpuEmitTest.emit68k(sequence)
        source = r'''
#include <stdio.h>
#include <stdint.h>
#include "cpu.h"

CPU cpu;
static uint8_t backing[1u << 24];
uint8_t *mem = backing;
#if !RT_CPU_PPC
uint32_t rt_addr_mask = ADDR_MASK_24;
#endif
void rt_fatal_at(uint32_t pc, const char *msg) { (void)pc; (void)msg; }
void rt_tail_jump(uint32_t addr) { (void)addr; }
''' + generated + r'''
int main(void) {
    rt_fpu_reset();
    cpu.a[0] = 0x5000;
    cpu.a[7] = 0x8000;
    f_020000();
    puts("generated fpu matrix ok");
    return 0;
}
'''
        self.compile_and_run(source)


class FarModelProgramTest(unittest.TestCase):
    def far_resources(self):
        seg = bytearray(0x70)
        seg[:2] = b"\xff\xff"
        # 40-byte far-model header: A5 relocation stream at 0x58, PC stream at 0x5E.
        struct.pack_into(">I", seg, 0x14, 0x58)
        struct.pack_into(">I", seg, 0x1C, 0x5E)
        seg[0x28:0x2A] = b"\x4e\x75"  # rts at the first byte after the far header
        struct.pack_into(">i", seg, 0x30, -0x24)  # A5-relative reference
        struct.pack_into(">I", seg, 0x34, 0)  # the first routine, counted from the end of the header
        seg[0x58:0x5B] = bytes((0x18, 0, 0))     # first relocated longword at 0x30
        seg[0x5E:0x61] = bytes((0x1A, 0, 0))     # first relocated longword at 0x34

        code0 = struct.pack(">IIII", 0, 0, 16, 0x20)
        code0 += bytes.fromhex("0000ffff00000000")          # switch to 32-bit entries
        code0 += struct.pack(">HHI", 1, 0xA9F0, 0x28)       # segment 1, offset from segment start
        return [(b"CODE", 0, code0), (b"CODE", 1, bytes(seg))]

    def test_far_model_segments_are_relocated_and_linked(self):
        layout = Layout()
        prog = Program(resource_fork(self.far_resources()), layout)
        target = layout.CODE_BASE + 0x28
        self.assertEqual(prog.entry_point, target)
        self.assertEqual(struct.unpack(">I", prog.segments[1].data[0x30:0x34])[0], layout.A5 - 0x24)
        self.assertEqual(struct.unpack(">I", prog.segments[1].data[0x34:0x38])[0], target)
        entry = prog.jt_table_bytes()[8:16]
        self.assertEqual(entry, struct.pack(">HHI", 1, 0x4EF9, target))
        self.assertEqual(prog.resolve_jt(prog.a5 + prog.jt_off + 8 + 2), target)

    def test_far_model_relocation_stream_encodes_wide_deltas(self):
        layout = Layout()
        seg = bytearray(0x10080)
        seg[:2] = b"\xff\xff"
        struct.pack_into(">I", seg, 0x14, 0x10030)
        struct.pack_into(">I", seg, 0x1C, 0x10040)
        # A5 stream: relocate 0x40, then use the two-byte form for the 0x1C0-byte gap to 0x200.
        struct.pack_into(">i", seg, 0x40, -4)
        struct.pack_into(">i", seg, 0x200, -8)
        seg[0x10030:0x10035] = bytes((0x20, 0x80, 0xE0, 0, 0))
        # PC stream: use the five-byte form for a first relocation at 0x10000.
        struct.pack_into(">I", seg, 0x10000, 0)
        seg[0x10040:0x10047] = bytes((0, 0x80, 0x00, 0x80, 0x00, 0, 0))
        code0 = struct.pack(">IIII", 0, 0, 8, 0x20) + struct.pack(">HHI", 1, 0xA9F0, 0x28)
        fork = resource_fork([(b"CODE", 0, code0), (b"CODE", 1, bytes(seg))])
        prog = Program(fork, layout)
        self.assertEqual(struct.unpack(">I", prog.segments[1].data[0x40:0x44])[0], layout.A5 - 4)
        self.assertEqual(struct.unpack(">I", prog.segments[1].data[0x200:0x204])[0], layout.A5 - 8)
        self.assertEqual(struct.unpack(">I", prog.segments[1].data[0x10000:0x10004])[0], layout.CODE_BASE + 0x28)

    def test_far_model_a5_relocations_add_a5_to_code_and_data_references(self):
        layout = Layout()
        seg = bytearray(0x100)
        seg[:2] = b"\xff\xff"
        struct.pack_into(">I", seg, 0x14, 0x80)
        struct.pack_into(">I", seg, 0x1C, 0x90)
        seg[0x28:0x2A] = b"\x4e\xb9"
        struct.pack_into(">I", seg, 0x2A, 0x2A)
        struct.pack_into(">i", seg, 0x34, -4)
        seg[0x80:0x84] = bytes((0x15, 0x05, 0, 0))  # relocate 0x2A, then 0x34
        seg[0x90:0x92] = b"\0\0"
        code0 = struct.pack(">IIII", 0, 0, 16, 0x20)
        code0 += bytes.fromhex("0000ffff00000000")
        code0 += struct.pack(">HHI", 1, 0xA9F0, 0x28)
        fork = resource_fork([(b"CODE", 0, code0), (b"CODE", 1, bytes(seg))])
        prog = Program(fork, layout)
        self.assertEqual(struct.unpack(">I", prog.segments[1].data[0x2A:0x2E])[0], layout.A5 + 0x2A)
        self.assertEqual(struct.unpack(">I", prog.segments[1].data[0x34:0x38])[0], layout.A5 - 4)

    def test_far_model_relocated_callback_address_is_recompiled(self):
        layout = Layout()
        seg = bytearray(0x60)
        seg[:2] = b"\xff\xff"
        struct.pack_into(">I", seg, 0x1C, 0x50)
        seg[0x28:0x30] = bytes.fromhex("41f900000008 4e75")      # lea callback,a0; rts
        seg[0x30:0x38] = bytes.fromhex("4e560000 4e5e 4e75")     # link a6,#0; unlk a6; rts
        seg[0x50:0x53] = bytes((0x15, 0, 0))                     # relocate 0x2A
        code0 = struct.pack(">IIII", 0, 0, 8, 0x20) + struct.pack(">HHI", 1, 0xA9F0, 0x28)
        prog = Program(resource_fork([(b"CODE", 0, code0), (b"CODE", 1, bytes(seg))]), layout)
        functions = Analysis(prog, switch_helpers={}).run()
        self.assertIn(prog.segments[1].base + 0x30, functions)

    def test_far_model_bootstrap_segment_is_skipped(self):
        layout = Layout()
        far = bytearray(0x30)
        far[:2] = b"\xff\xff"
        far[0x28:0x2A] = b"\x4e\x75"
        near = b"\0\0\0\1" + bytes.fromhex("d0f809344ea800124e75")
        code0 = struct.pack(">IIII", 0, 0, 24, 0x20)
        code0 += struct.pack(">HHHH", 0, 0x3F3C, 2, 0xA9F0)
        code0 += bytes.fromhex("0000ffff00000000")
        code0 += struct.pack(">HHI", 1, 0xA9F0, 0x28)
        fork = resource_fork([(b"CODE", 0, code0), (b"CODE", 1, bytes(far)), (b"CODE", 2, near)])
        prog = Program(fork, layout)
        self.assertEqual(prog.entry_point, prog.segments[1].base + 0x28)

    def test_far_model_a5_relocations_treat_jmp_tail_calls_as_code_references(self):
        layout = Layout()
        seg = bytearray(0x100)
        seg[:2] = b"\xff\xff"
        struct.pack_into(">I", seg, 0x14, 0x80)
        struct.pack_into(">I", seg, 0x1C, 0x90)
        # A far tail call is JMP absolute-long; like JSR its operand is relocated by adding A5.
        seg[0x28:0x2A] = b"\x4e\xf9"
        struct.pack_into(">I", seg, 0x2A, 0x2A)
        seg[0x80:0x83] = bytes((0x15, 0, 0))  # relocate 0x2A
        seg[0x90:0x92] = b"\0\0"
        code0 = struct.pack(">IIII", 0, 0, 16, 0x20)
        code0 += bytes.fromhex("0000ffff00000000")
        code0 += struct.pack(">HHI", 1, 0xA9F0, 0x28)
        fork = resource_fork([(b"CODE", 0, code0), (b"CODE", 1, bytes(seg))])
        prog = Program(fork, layout)
        self.assertEqual(struct.unpack(">I", prog.segments[1].data[0x2A:0x2E])[0], layout.A5 + 0x2A)

    def test_fnop_analyzes_as_fall_through_without_mid_instruction_target(self):
        layout = Layout()
        seg = bytearray(0x100)
        seg[:2] = b"\xff\xff"
        struct.pack_into(">I", seg, 0x14, 0x80)
        struct.pack_into(">I", seg, 0x1C, 0x90)
        seg[0x28:0x2E] = bytes.fromhex("f28000004e75")  # fnop ; rts
        seg[0x80:0x82] = b"\0\0"
        seg[0x90:0x92] = b"\0\0"
        code0 = struct.pack(">IIII", 0, 0, 16, 0x20)
        code0 += bytes.fromhex("0000ffff00000000")
        code0 += struct.pack(">HHI", 1, 0xA9F0, 0x28)
        fork = resource_fork([(b"CODE", 0, code0), (b"CODE", 1, bytes(seg))])
        prog = Program(fork, layout)
        an = Analysis(prog)
        funcs = an.run()
        self.assertEqual({a: e for f in funcs.values() for a, e in f.errors.items()}, {})
        main = layout.CODE_BASE + 0x28
        self.assertIn(main, funcs)
        self.assertNotIn(main + 2, funcs[main].branch_targets)
        self.assertNotIn(main + 2, funcs[main].insns)

    def test_terminal_jump_table_call_at_far_segment_end_has_no_analysis_error(self):
        layout = Layout()
        seg = bytearray(0x32)
        seg[:2] = b"\xff\xff"
        seg[0x28:0x32] = bytes.fromhex(
            "6002"      # bra.s main
            "a9f4"      # callee: ExitToShell
            "4e5e"      # main: unlk a6
            "4ead0032"  # jsr jump_table_slot(a5); final bytes of the segment
        )
        code0 = struct.pack(">IIII", 0, 0, 24, 0x20)
        code0 += bytes.fromhex("0000ffff00000000")
        code0 += struct.pack(">HHI", 1, 0xA9F0, 0x2C)
        code0 += struct.pack(">HHI", 1, 0xA9F0, 0x2A)
        fork = resource_fork([(b"CODE", 0, code0), (b"CODE", 1, bytes(seg))])
        prog = Program(fork, layout)
        an = Analysis(prog)
        funcs = an.run()

        self.assertEqual({a: e for f in funcs.values() for a, e in f.errors.items()}, {})
        main = prog.segments[1].base + 0x2C
        generated = emit_function(an, funcs[main], funcs)
        self.assertNotIn("fell off decoded code", generated)
        self.assertNotIn("jump outside code", generated)

    def test_far_model_relocation_stream_can_move_backwards(self):
        layout = Layout()
        seg = bytearray(0x200)
        seg[:2] = b"\xff\xff"
        struct.pack_into(">I", seg, 0x14, 0x100)
        struct.pack_into(">I", seg, 0x1C, 0x110)
        struct.pack_into(">i", seg, 0x80, -4)
        struct.pack_into(">i", seg, 0x40, -8)
        # First relocation at 0x80, then a five-byte delta of -0x40 back to 0x40.
        seg[0x100:0x108] = bytes((0x40, 0, 0xFF, 0xFF, 0xFF, 0xE0, 0, 0))
        seg[0x110:0x112] = b"\0\0"
        code0 = struct.pack(">IIII", 0, 0, 8, 0x20) + struct.pack(">HHI", 1, 0xA9F0, 0x28)
        fork = resource_fork([(b"CODE", 0, code0), (b"CODE", 1, bytes(seg))])
        prog = Program(fork, layout)
        self.assertEqual(struct.unpack(">I", prog.segments[1].data[0x80:0x84])[0], layout.A5 - 4)
        self.assertEqual(struct.unpack(">I", prog.segments[1].data[0x40:0x44])[0], layout.A5 - 8)

    def test_far_model_jump_table_can_mix_near_and_far_entries(self):
        layout = Layout()
        far = bytearray(0x30)
        far[:2] = b"\xff\xff"
        far[0x28:0x2A] = b"\x4e\x75"
        near = b"\0\0\0\0" + b"\x4e\x75"
        code0 = struct.pack(">IIII", 0, 0, 24, 0x20)
        code0 += struct.pack(">HHHH", 0, 0x3F3C, 2, 0xA9F0)   # near entry for CODE 2
        code0 += bytes.fromhex("0000ffff00000000")             # far-model marker
        code0 += struct.pack(">HHI", 1, 0xA9F0, 0x28)          # far entry for CODE 1
        fork = resource_fork([(b"CODE", 0, code0), (b"CODE", 1, bytes(far)), (b"CODE", 2, near)])
        prog = Program(fork, layout)
        near_target = prog.segments[2].base + 4
        far_target = prog.segments[1].base + 0x28
        self.assertEqual(prog.entry_point, near_target)
        self.assertEqual(prog.resolve_jt(prog.a5 + prog.jt_off + 2), near_target)
        self.assertEqual(prog.resolve_jt(prog.a5 + prog.jt_off + 16 + 2), far_target)
        self.assertEqual(prog.jt_table_bytes()[8:16], bytes.fromhex("0000ffff00000000"))

    def test_near_jump_table_entry_in_far_segment_uses_near_header_offset(self):
        layout = Layout()
        far = bytearray(0x30)
        far[:2] = b"\xff\xff"
        far[0x28:0x2A] = b"\x4e\x75"
        code0 = struct.pack(">IIII", 0, 0, 24, 0x20)
        code0 += struct.pack(">HHHH", 0x24, 0x3F3C, 1, 0xA9F0)  # raw target 0x28 after the four-byte base
        code0 += bytes.fromhex("0000ffff00000000")
        code0 += struct.pack(">HHI", 1, 0xA9F0, 0x28)
        prog = Program(resource_fork([(b"CODE", 0, code0), (b"CODE", 1, bytes(far))]), layout)
        target = prog.segments[1].base + 0x28
        self.assertEqual(prog.resolve_jt(prog.a5 + prog.jt_off + 2), target)
        self.assertEqual(prog.resolve_jt(prog.a5 + prog.jt_off + 16 + 2), target)

    def test_generated_far_model_jump_table_call_compiles_and_executes(self):
        layout = Layout()
        seg = bytearray(0x100)
        seg[:2] = b"\xff\xff"
        struct.pack_into(">I", seg, 0x14, 0x80)
        struct.pack_into(">I", seg, 0x1C, 0x90)
        seg[0x28:0x30] = bytes.fromhex("4eb9000000324e75")
        seg[0x30:0x34] = bytes.fromhex("702a4e75")
        seg[0x80:0x83] = bytes((0x15, 0, 0))  # relocate the JSR operand at 0x2A
        seg[0x90:0x92] = b"\0\0"
        code0 = struct.pack(">IIII", 0, 0, 24, 0x20)
        code0 += bytes.fromhex("0000ffff00000000")
        code0 += struct.pack(">HHI", 1, 0xA9F0, 0x28)
        code0 += struct.pack(">HHI", 1, 0xA9F0, 0x30)
        fork = resource_fork([(b"CODE", 0, code0), (b"CODE", 1, bytes(seg))])
        prog = Program(fork, layout)
        an = Analysis(prog)
        funcs = an.run()
        self.assertEqual({a: e for f in funcs.values() for a, e in f.errors.items()}, {})
        main = layout.CODE_BASE + 0x28
        callee = layout.CODE_BASE + 0x30
        self.assertEqual((main in funcs, callee in funcs), (True, True))
        generated = emit_function(an, funcs[callee], funcs) + "\n" + emit_function(an, funcs[main], funcs)
        source = r'''
#include <stdio.h>
#include <stdint.h>
#include "cpu.h"

CPU cpu;
static uint8_t backing[1u << 24];
uint8_t *mem = backing;
#if !RT_CPU_PPC
uint32_t rt_addr_mask = ADDR_MASK_24;
#endif
void rt_fatal_at(uint32_t pc, const char *msg) { (void)pc; (void)msg; }
void rt_tail_jump(uint32_t addr) { (void)addr; }
''' + generated + r'''
int main(void) {
    cpu.a[7] = 0x8000;
    f_020028();
    if (cpu.d[0] != 42) {
        printf("bad d0 %u\n", cpu.d[0]);
        return 1;
    }
    puts("generated far model ok");
    return 0;
}
'''
        compile_and_run_c(source)


class LongDivideTest(unittest.TestCase):
    def test_long_divides_and_multiplies(self):
        source = r'''
#include <stdio.h>
#include <stdint.h>
#include "cpu.h"

CPU cpu;
static uint8_t backing[64];
uint8_t *mem = backing;
#if !RT_CPU_PPC
uint32_t rt_addr_mask = ADDR_MASK_24;
#endif
void rt_fatal_at(uint32_t pc, const char *msg) { printf("%X %s", pc, msg); }

static int failures;
static void check(int line, uint32_t d0, uint32_t d1, int n, int z, int v) {
    if (cpu.d[0] == d0 && cpu.d[1] == d1 && !!cpu.n == n && !!cpu.z == z && !!cpu.v == v && !cpu.c) return;
    printf("line %d: d0 %X d1 %X n%d z%d v%d", line, cpu.d[0], cpu.d[1], cpu.n, cpu.z, cpu.v);
    failures++;
}
#define SET(a, b) (cpu.d[0] = (uint32_t)(a), cpu.d[1] = (uint32_t)(b), cpu.c = 1)

int main(void) {
    /* divsl.l #10,d1:d0 leaves the remainder in d1 */
    SET(-57, 9);          div_long(0, 0x0801, 10);      check(__LINE__, (uint32_t)-5, (uint32_t)-7, 1, 0, 0);
    /* divu.l #10,d0 */
    SET(0xFFFFFFFF, 9);   div_long(0, 0x0000, 10);      check(__LINE__, 0x19999999, 9, 0, 0, 0);
    /* divu.l #16,d1:d0 divides 64 bits, and leaves both registers alone when the quotient does not fit */
    SET(0x23, 1);         div_long(0, 0x0401, 16);      check(__LINE__, 0x10000002, 3, 0, 0, 0);
    SET(0x23, 16);        div_long(0, 0x0401, 16);      check(__LINE__, 0x23, 16, 0, 0, 1);
    SET(0x80000000, 5);   div_long(0, 0x0800, 0xFFFFFFFF); check(__LINE__, 0x80000000, 5, 0, 0, 1);
    SET(0, 5);            div_long(0, 0x0801, 0xFFFFFFFF); check(__LINE__, 0, 0, 0, 1, 0);
    /* muls.l #-2,d0 and mulu.l #-2,d1:d0 */
    SET(3, 9);            mul_long(0x0800, 0xFFFFFFFE); check(__LINE__, (uint32_t)-6, 9, 1, 0, 0);
    SET(0x10000, 9);      mul_long(0x0000, 0x10000);    check(__LINE__, 0, 9, 0, 1, 1);
    SET(3, 9);            mul_long(0x0401, 0xFFFFFFFE); check(__LINE__, 0xFFFFFFFA, 2, 0, 0, 0);
    SET(3, 9);            mul_long(0x0C01, 0xFFFFFFFE); check(__LINE__, 0xFFFFFFFA, 0xFFFFFFFF, 1, 0, 0);
    return failures;
}
'''
        compile_and_run_c(source)


class AutoPopTrapTest(unittest.TestCase):
    """A Toolbox trap word with bit 10 set returns to the caller of the glue routine that holds it."""

    BASE = 0x20000

    def analyse(self, code):
        return Analysis(M68kAnalysisTest.FlatProgram(self.BASE, bytes.fromhex(code)), switch_helpers={})

    def test_the_word_after_an_auto_pop_trap_is_not_reached(self):
        functions = self.analyse("adea 4e71 4e75").run()   # _Pack3 (auto-pop); nop; rts
        self.assertEqual(sorted(functions[self.BASE].insns), [self.BASE])

    def test_an_os_trap_with_bit_10_set_continues(self):
        functions = self.analyse("a458 4e75").run()        # _InsXTime; rts
        self.assertIn(self.BASE + 2, functions[self.BASE].insns)

    def test_calling_auto_pop_glue_returns(self):
        # bsr.s glue; moveq #7,d3; rts; glue: _Pack3 (auto-pop)
        functions = self.analyse("6104 7607 4e75 adea").run()
        self.assertIn(self.BASE + 2, functions[self.BASE].insns)

    def test_generated_glue_passes_its_arguments_and_returns_to_its_caller(self):
        an = self.analyse(
            "2f3c12345678"   # main: move.l #$12345678,-(a7)
            "6104"           # bsr.s glue
            "7607"           # moveq #7,d3
            "4e75"           # rts
            "7401"           # glue: moveq #1,d2
            "205f"           # movea.l (a7)+,a0
            "3f02"           # move.w d2,-(a7)
            "2f08"           # move.l a0,-(a7)
            "adea"           # _Pack3 (auto-pop)
            "7663")          # moveq #99,d3: belongs to the next routine
        functions = an.run()
        source = r'''
#include <stdio.h>
#include <stdint.h>
#include "cpu.h"

CPU cpu;
static uint8_t backing[1u << 24];
uint8_t *mem = backing;
#if !RT_CPU_PPC
uint32_t rt_addr_mask = ADDR_MASK_24;
#endif
static unsigned selector, argument, traps;
void rt_fatal_at(uint32_t pc, const char *msg) { (void)pc; (void)msg; }
void rt_tail_jump(uint32_t addr) { (void)addr; }
void TRAP(uint32_t op) {
    if (op == 0xA9EA) traps++;
    selector = POP16();
    argument = POP32();
    cpu.pc = 0x999999;   /* a handler may run program code through a callback */
}
''' + "\n".join(emit_function(an, functions[a], functions) for a in sorted(functions, reverse=True)) + r'''
int main(void) {
    cpu.a[7] = 0x8000;
    PUSH32(0x4444);
    f_020000();
    printf("traps %u selector %u argument %X d3 %u a7 %X pc %X\n", traps, selector, argument, cpu.d[3], cpu.a[7], cpu.pc);
    return !(traps == 1 && selector == 1 && argument == 0x12345678 && cpu.d[3] == 7 && cpu.a[7] == 0x8000
             && cpu.pc == 0x4444);
}
'''
        compile_and_run_c(source)


class SurveyTest(unittest.TestCase):
    def test_trap_numbers_are_normalised_like_the_dispatcher(self):
        self.assertEqual(survey.normalise(0xA9F4), 0xA9F4)
        self.assertEqual(survey.normalise(0xADF4), 0xA9F4)
        self.assertEqual(survey.normalise(0xA31E), 0xA01E)
        self.assertEqual(survey.normalise(0xA458), 0xA058)
        self.assertEqual(traps.trap_name(0xA458), "InsXTime")

    def test_runtime_registrations_are_found_in_the_sources(self):
        with tempfile.TemporaryDirectory() as tmp:
            g = config.load(game_dir(tmp))
            traps, imports = survey.implemented_traps(g), survey.implemented_imports(g)
        self.assertIn(0xA9F4, traps)
        self.assertIn(0xA873, traps)
        self.assertGreater(len(traps), 300)
        self.assertIn("WaitNextEvent", imports)
        self.assertIn("NewPtr", imports)
        self.assertGreater(len(imports), 200)

    def test_standard_alert_resource_menu_and_text_traps_are_registered(self):
        with tempfile.TemporaryDirectory() as tmp:
            g = config.load(game_dir(tmp))
            found = survey.implemented_traps(g)
        standard = {
            0xA985: "Alert", 0xA986: "StopAlert", 0xA987: "NoteAlert",
            0xA988: "CautionAlert", 0xA995: "InitResources", 0xA9BA: "GetString",
            0xA9C0: "GetNewMBar", 0xA9D6: "TECut",
            0xA800: "SoundDispatch", 0xA802: "SndAddModifier", 0xA806: "SndControl",
            0xA89F: "Unimplemented", 0xA9E8: "Pack1", 0xA9E9: "Pack2", 0xA9EC: "Pack5",
            0xA9F0: "LoadSeg", 0xA9F1: "UnloadSeg", 0xA9F5: "GetAppParms",
        }
        for op, name in standard.items():
            with self.subTest(op=f"{op:04X}", name=name):
                self.assertIn(op, found)
                self.assertEqual(traps.trap_name(op), name)

    def test_every_registered_trap_has_a_specific_name(self):
        with tempfile.TemporaryDirectory() as tmp:
            g = config.load(game_dir(tmp))
            found = survey.implemented_traps(g)
        unnamed = sorted(op for op in found
                         if traps.trap_name(op).startswith(("Toolbox_", "OS_")))
        self.assertEqual(unnamed, [])

    def test_trap_name_tables_cover_network_and_quicktime_dispatches(self):
        for op, name in ((0xAAAA, "QuickTime"), (0xAAA3, "CodecDispatch"),
                         (0xAAA4, "ALMDispatch"), (0xA08B, "CommToolboxDispatch"),
                         (0xA06E, "SlotManager"), (0xA9C0, "GetNewMBar")):
            with self.subTest(op=f"{op:04X}"):
                self.assertEqual(traps.trap_name(op), name)
        self.assertEqual(traps.selector_name(0xAAAA, 1), "EnterMovies")
        self.assertEqual(traps.selector_name(0xAAA3, 0), "CodecManagerVersion")

    def test_quickdraw_gworld_coverage_is_registered_for_both_cpus(self):
        with tempfile.TemporaryDirectory() as tmp:
            g = config.load(game_dir(tmp))
            found_traps, found_imports = survey.implemented_traps(g), survey.implemented_imports(g)
        for op in (0xA836, 0xA838, 0xA839, 0xA864, 0xA8B4, 0xA8BB, 0xA8BE, 0xA8C2,
                   0xA8C9, 0xA8CB, 0xA8DA, 0xA8F3, 0xA8F8, 0xA8F9, 0xAA01, 0xAA20, 0xAA2F,
                   0xAA34, 0xAA4F, 0xAA50, 0xAA51, 0xAB1D):
            self.assertIn(op, found_traps)
        for name in ("NewGWorld", "UpdateGWorld", "DisposeGWorld", "GetGWorld",
                     "GetGWorldDevice", "GetGWorldPixMap", "GetPixBaseAddr", "LockPixels",
                     "UnlockPixels", "AllowPurgePixels", "GetPixelsState", "PixMap32Bit",
                     "NewScreenBuffer", "DisposeScreenBuffer", "FillCRect", "FillRoundRect",
                     "FillPoly", "InvertPoly", "Index2Color", "GetMaskTable", "OpenCPicture",
                     "ClosePicture", "SeedCFill", "CalcCMask",
                     "CopyDeepMask", "MapRect", "MapRgn", "Gestalt"):
            self.assertIn(name, found_imports)
        self.assertEqual(traps.trap_name(0xA8B4), "FillRoundRect")
        self.assertEqual(traps.trap_name(0xAB1D), "QDExtensions")

    def test_survey_reports_68k_analysis_errors_before_runtime(self):
        f = Function(0x20000, weak=False)
        f.errors[0x20004] = "unsupported coprocessor 2 in line F f000"
        funcs = {0x20000: f}
        details = ("m68k", {}, [], funcs)
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp, mock.patch.object(survey, "analyse_details", return_value=details):
            g = config.load(game_dir(tmp))
            with contextlib.redirect_stdout(out):
                rc = survey.report(g)
        self.assertEqual(rc, 1)
        self.assertIn("68k analysis errors", out.getvalue())
        self.assertIn("020004", out.getvalue())
        self.assertIn("unsupported coprocessor 2", out.getvalue())

    def test_survey_reports_computed_jumps_it_cannot_follow(self):
        # move.w (a0),d0 ; jmp 2(pc,d0.w): the index comes from memory, so no table can be sized.
        base = 0x20000
        funcs = Analysis(M68kAnalysisTest.FlatProgram(base, bytes.fromhex("3010 4efb0002 4e75 4e75")),
                         switch_helpers={}).run()
        self.assertEqual(survey.unresolved_jumps(funcs), [(base, base + 2, base + 6)])
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(survey, "analyse_details", return_value=("m68k", {}, [], funcs)):
            g = config.load(game_dir(tmp))
            with contextlib.redirect_stdout(out):
                survey.report(g)
        self.assertIn("1 computed jump", out.getvalue())
        self.assertIn("020002 (function 020000)", out.getvalue())
        self.assertIn("table at 020006", out.getvalue())

    def test_survey_does_not_report_a_resolved_jump_table(self):
        base = 0x20000
        code = bytearray(0x50)
        code[0x00:0x16] = bytes.fromhex("0c400002 6210 d040 303b0006 4efb0002 0010 0020 0030")
        for off in (0x16, 0x20, 0x30, 0x40):
            code[off:off + 2] = bytes.fromhex("4e75")
        funcs = Analysis(M68kAnalysisTest.FlatProgram(base, code), switch_helpers={}).run()
        self.assertEqual(survey.unresolved_jumps(funcs), [])

    def test_do_nothing_handlers_are_told_apart_from_working_ones(self):
        source = '''
void t_Nothing(uint32_t op) { (void)op; pop_l(); pop_w(); }
void t_Fixed(uint32_t op) {
    (void)op;
    (void)pop_l(); /* the device */
    ret_w(0);
}
void t_Works(uint32_t op) { (void)op; draw(pop_l()); }
void t_Computes(uint32_t op) { (void)op; ret_w(pop_w() + 1); }
void r(void) { TB(0xA801, t_Nothing); TB(0xA802, t_Fixed); TB(0xA803, t_Works); TB(0xA804, t_Computes); }
'''
        self.assertEqual(survey.do_nothing_traps(source), {0xA801, 0xA802})

    def test_survey_lists_the_do_nothing_handlers_a_game_uses(self):
        out = io.StringIO()
        details = ("m68k", {0xA94C: set(), 0xA873: set()}, [], {})
        with tempfile.TemporaryDirectory() as tmp, mock.patch.object(survey, "analyse_details", return_value=details):
            g = config.load(game_dir(tmp))
            with contextlib.redirect_stdout(out):
                rc = survey.report(g)
        self.assertEqual(rc, 0)
        self.assertIn("A94C FlashMenuBar", out.getvalue())
        self.assertNotIn("SetPort", out.getvalue())


class ProgramExitTest(unittest.TestCase):
    HARNESS = r'''
#include <stdio.h>
#include "core_m68k.c"
CPU cpu;
static uint8_t backing[1u << 24];
uint8_t *mem = backing;
bool plat_headless = true;
int rt_trace_traps;
void plat_sleep_ms(int ms) { (void)ms; }
void ticks_update(void) {}
void rt_log(const char *fmt, ...) { (void)fmt; }
void rt_fatal(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    exit(%(fatal)d);
}
const uint32_t rt_jump_table_offset = 0, rt_jump_table_size = 0;
const uint32_t rt_below_a5 = 0x20000, rt_above_a5 = 0x20000;
const uint32_t rt_entry_point = 0x20000;
const DefEntry rt_defs[] = {{0, 0, 0}};
const int rt_def_count = 0;
const CodeModule rt_modules[] = {{0}};
const int rt_module_count = 0;
const char *plat_data_dir(void) { return "."; }
uint32_t mm_new_ptr(uint32_t size) { (void)size; return 0; }
int mm_block_at(uint32_t addr, uint32_t *start, uint32_t *size) { (void)addr; (void)start; (void)size; return 0; }
uint32_t rsrc_loaded_data(uint32_t type, int16_t id) { (void)type; (void)id; return 0; }
int rt_poll_suspended(void) { return 0; }
/* the program: a computed jump to an address the recompiler never saw, or a plain return */
static void program(void) { %(body)s }
const FuncEntry rt_functions[] = {{0x20000, program}};
const int rt_function_count = 1;
int main(void) {
    guest_init_registers();
    guest_start();
    printf("the program ended normally");
    return %(ended)d;
}
'''

    def test_running_into_code_that_was_not_recompiled_is_fatal(self):
        compile_and_run_c(self.HARNESS % {"fatal": 0, "ended": 1,
                                          "body": "cpu.pc = 0x201DA; rt_tail_jump(cpu.pc);"})

    def test_returning_from_the_main_program_is_a_normal_end(self):
        compile_and_run_c(self.HARNESS % {"fatal": 1, "ended": 0, "body": "cpu.pc = POP32();"})


class DependencyFileTest(unittest.TestCase):
    def test_object_is_rebuilt_only_when_a_file_it_includes_changes(self):
        with tempfile.TemporaryDirectory() as tmp:
            src, obj, used, unused = (os.path.join(tmp, n) for n in ("a.c", "a.o", "my used.h", "unused.h"))
            for p in (src, obj, used, unused):
                with open(p, "w") as f:
                    f.write("")
                os.utime(p, (1000, 1000))
            self.assertFalse(build._up_to_date(src, obj, []))
            with open(os.path.join(tmp, "a.d"), "w") as f:
                f.write("{}: {} \\\n {}\n".format(obj, src, used.replace(" ", "\\ ")))
            self.assertEqual(build._included_files(os.path.join(tmp, "a.d")), [src, used])
            self.assertTrue(build._up_to_date(src, obj, []))
            os.utime(unused, (2000, 2000))
            self.assertTrue(build._up_to_date(src, obj, []))
            self.assertFalse(build._up_to_date(src, obj, [unused]))
            os.utime(used, (2000, 2000))
            self.assertFalse(build._up_to_date(src, obj, []))
            os.remove(used)
            self.assertFalse(build._up_to_date(src, obj, []))


class CompileCommandTest(unittest.TestCase):
    def test_object_is_rebuilt_when_the_command_changes(self):
        """A project built from one checkout must not reuse its objects with another: the other
        checkout's sources and headers can be older than the objects."""
        with tempfile.TemporaryDirectory() as tmp:
            obj = os.path.join(tmp, "a.o")
            src = os.path.join(tmp, "a.c")
            with open(src, "w") as f:
                f.write('#include "value.h"\nint value = VALUE;\n')
            flags = {}
            for name in ("one", "two"):
                include = os.path.join(tmp, name)
                os.mkdir(include)
                header = os.path.join(include, "value.h")
                with open(header, "w") as f:
                    f.write(f"#define VALUE {len(name)}\n")
                os.utime(header, (1000, 1000))
                flags[name] = ["-I", include]
            os.utime(src, (1000, 1000))
            gcc = build.find_gcc()
            with mock.patch.object(build.subprocess, "run", wraps=subprocess.run) as run:
                for name, compiles in (("one", 1), ("one", 1), ("two", 2), ("two", 2), ("one", 3)):
                    self.assertIsNone(build._compile([gcc], src, obj, flags[name], []))
                    self.assertEqual(run.call_count, compiles, name)


class BuildBackendTest(unittest.TestCase):
    def test_backend_resolution(self):
        from centris import build
        if os.name == "nt":
            expected = ("win32", "win32", "sdl2")
        else:
            expected = ("sdl2", "sdl2", "sdl2")
        self.assertEqual((build.resolve_backend("auto"), build.resolve_backend("win32"),
                          build.resolve_backend("sdl2")), expected)


class RuntimeCheckTest(unittest.TestCase):
    def runtime_sources(self):
        runtime = os.path.join(ROOT, "runtime")
        excluded = {"plat_sdl.c"}
        if os.name != "nt":
            excluded.add("plat_win32.c")
        return {f for f in os.listdir(runtime) if f.endswith(".c") and f not in excluded}

    def test_every_runtime_source_is_compiled_for_both_cpus(self):
        from centris import build as build_mod
        from centris import runtime_check

        calls = []

        def fake_run(cmd, capture_output, text):
            self.assertTrue(capture_output)
            self.assertTrue(text)
            calls.append(cmd)
            includes = [cmd[i + 1] for i in range(len(cmd) - 1) if cmd[i] == "-I"]
            with open(os.path.join(includes[1], "layout.h"), encoding="utf-8") as f:
                self.assertIn("LAYOUT_CODE_BASE", f.read())
            return subprocess.CompletedProcess(cmd, 0, "", "")

        sdl = {"include": "sdl-include", "lib": "sdl-lib", "dll": "sdl-dll"}
        freetype = {"include": "freetype-include", "cflags": [], "libs": ["-lfreetype"]}
        if os.name == "nt":
            sdl_ctx = mock.patch.object(runtime_check, "find_sdl2", side_effect=build_mod.BuildError("no SDL"))
            expected = self.runtime_sources()
        else:
            sdl_ctx = mock.patch.object(runtime_check, "find_sdl2", return_value=sdl)
            expected = self.runtime_sources() | {"plat_sdl.c"}
        with mock.patch.object(runtime_check, "find_gcc", return_value="gcc"), \
                sdl_ctx, \
                mock.patch.object(runtime_check, "find_freetype", return_value=freetype), \
                mock.patch.object(build_mod.subprocess, "run", side_effect=fake_run):
            checked = runtime_check.check()

        self.assertEqual(checked, len(expected) * 2)
        seen = {}
        for cmd in calls:
            source = os.path.basename(cmd[-3])
            cpu = next(x.rsplit("=", 1)[1] for x in cmd if x.startswith("-DRT_CPU_PPC="))
            seen.setdefault(source, set()).add(cpu)
        self.assertEqual(seen, {source: {"0", "1"} for source in expected})

    def test_sdl_backend_is_compiled_when_sdl2_is_available(self):
        from centris import build as build_mod
        from centris import runtime_check

        calls = []

        def fake_run(cmd, capture_output, text):
            calls.append(cmd)
            return subprocess.CompletedProcess(cmd, 0, "", "")

        sdl = {"include": "sdl-include", "lib": "sdl-lib", "dll": "sdl-dll"}
        freetype = {"include": "freetype-include", "cflags": [], "libs": ["-lfreetype"]}
        with mock.patch.object(runtime_check, "find_gcc", return_value="gcc"), \
                mock.patch.object(runtime_check, "find_sdl2", return_value=sdl), \
                mock.patch.object(runtime_check, "find_freetype", return_value=freetype), \
                mock.patch.object(build_mod.subprocess, "run", side_effect=fake_run):
            checked = runtime_check.check()

        sdl_calls = [cmd for cmd in calls if os.path.basename(cmd[-3]) == "plat_sdl.c"]
        hosts = 2 if build_mod.WINDOWS else 1
        self.assertEqual(checked, (len(self.runtime_sources()) + hosts) * 2)
        self.assertEqual(len(sdl_calls), 2 * hosts)
        self.assertEqual(sum(build_mod.STAGE_HOST in cmd for cmd in sdl_calls), 2 * (hosts - 1))
        self.assertEqual({next(x.rsplit("=", 1)[1] for x in cmd if x.startswith("-DRT_CPU_PPC="))
                          for cmd in sdl_calls}, {"0", "1"})
        for cmd in sdl_calls:
            include = cmd[cmd.index("sdl-include") - 1]
            self.assertEqual(include, "-I")

    def test_compile_failure_is_reported_as_a_build_error(self):
        from centris import build as build_mod
        from centris import runtime_check

        def fake_run(cmd, capture_output, text):
            return subprocess.CompletedProcess(cmd, 1, "", "boom")

        sdl = {"include": "sdl-include", "lib": "sdl-lib", "dll": "sdl-dll"}
        freetype = {"include": "freetype-include", "cflags": [], "libs": ["-lfreetype"]}
        if os.name == "nt":
            sdl_ctx = mock.patch.object(runtime_check, "find_sdl2", side_effect=build_mod.BuildError("no SDL"))
        else:
            sdl_ctx = mock.patch.object(runtime_check, "find_sdl2", return_value=sdl)
        with mock.patch.object(runtime_check, "find_gcc", return_value="gcc"), \
                sdl_ctx, \
                mock.patch.object(runtime_check, "find_freetype", return_value=freetype), \
                mock.patch.object(build_mod.subprocess, "run", side_effect=fake_run), \
                self.assertRaises(build_mod.BuildError) as cm:
            runtime_check.check()
        self.assertIn("compile failed", str(cm.exception))
        self.assertIn("boom", str(cm.exception))

    def test_platform_pumps_present_dirty_windows_without_waiting(self):
        for name in ("plat_host_win32.inc", "plat_host_sdl.inc"):
            with self.subTest(host=name):
                with open(os.path.join(ROOT, "runtime", name), encoding="utf-8") as f:
                    text = f.read()
                start = text.index("void plat_pump(int wait_ms)")
                body = text[start:start + 900]
                self.assertIn("\n    plat_maybe_present();\n", body,
                              "plat_pump must present dirty windows for zero-wait polls too")
                self.assertNotIn("if (wait_ms > 0) plat_maybe_present()", body)

    def test_command_line_runs_the_check(self):
        from centris import cli, runtime_check

        with mock.patch.object(runtime_check, "check", return_value=2) as check, \
                mock.patch("builtins.print"):
            self.assertEqual(cli.main(["check-runtime"]), 0)
        check.assert_called_once_with()


class TestHarnessTest(unittest.TestCase):
    def test_script_run_copies_extracted_files_into_the_isolated_data_dir(self):
        from centris import testing

        with tempfile.TemporaryDirectory() as tmp:
            game = game_dir(tmp)
            files = os.path.join(game, "build", "files")
            os.makedirs(files)
            with open(os.path.join(files, "asset.dat"), "wb") as f:
                f.write(b"asset")

            h = testing.Harness(game)
            done = subprocess.CompletedProcess([], 0, "", "")
            with mock.patch.object(testing.subprocess, "run", return_value=done):
                h.run_game("script.txt")

            with open(os.path.join(game, "build", "test_data", "asset.dat"), "rb") as f:
                self.assertEqual(f.read(), b"asset")


class RuntimeSaneTest(unittest.TestCase):
    def test_test_exception_reports_the_selected_flag_in_the_high_byte(self):
        source = r'''
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include "runtime.h"
#include "sane.c"

CPU cpu;
static uint8_t backing[1u << 24];
uint8_t *mem = backing;
#if !RT_CPU_PPC
uint32_t rt_addr_mask = ADDR_MASK_24;
#endif

void rt_fatal(const char *fmt, ...) {
    (void)fmt;
    exit(3);
}

void trap_register(uint32_t op, TrapFn fn) {
    (void)op;
    (void)fn;
}

void c_to_pstr(const char *s, uint32_t p) {
    int n = 0;
    while (s[n] && n < 255) n++;
    WR8(p, n);
    for (int i = 0; i < n; i++) WR8(p + 1 + i, (uint8_t)s[i]);
}

static void sane0(uint16_t opword, uint32_t operand) {
    PUSH32(operand);
    PUSH16(opword);
    t_FP68K(0xA9EB);
}

int main(void) {
    cpu.a[7] = 0x8000;
    WR16(0x100, 0x1000);             /* inexact exception flag in the environment word */
    sane0(0x0001, 0x100);            /* FSETENV */

    WR16(0x110, 4);                  /* bit index 4: inexact */
    sane0(0x001B, 0x110);            /* FTESTXCP */
    if (RD8(0x110) != 1 || RD8(0x111) != 4) {
        printf("bad set result %02x %02x\n", RD8(0x110), RD8(0x111));
        return 1;
    }

    WR16(0x110, 0);                  /* bit index 0: invalid */
    sane0(0x001B, 0x110);            /* FTESTXCP */
    if (RD8(0x110) != 0 || RD8(0x111) != 0) {
        printf("bad clear result %02x %02x\n", RD8(0x110), RD8(0x111));
        return 1;
    }
    puts("sane test-exception ok");
    return 0;
}
'''
        compile_and_run_c(source)

    def test_procedure_exit_restores_the_environment_but_keeps_new_exception_flags(self):
        source = r'''
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include "runtime.h"
#include "sane.c"

CPU cpu;
static uint8_t backing[1u << 24];
uint8_t *mem = backing;
#if !RT_CPU_PPC
uint32_t rt_addr_mask = ADDR_MASK_24;
#endif

void rt_fatal(const char *fmt, ...) {
    (void)fmt;
    exit(3);
}

void trap_register(uint32_t op, TrapFn fn) {
    (void)op;
    (void)fn;
}

void c_to_pstr(const char *s, uint32_t p) {
    int n = 0;
    while (s[n] && n < 255) n++;
    WR8(p, n);
    for (int i = 0; i < n; i++) WR8(p + 1 + i, (uint8_t)s[i]);
}

static void sane0(uint16_t opword, uint32_t operand) {
    PUSH32(operand);
    PUSH16(opword);
    t_FP68K(0xA9EB);
}

int main(void) {
    cpu.a[7] = 0x8000;
    WR16(0x100, 0x5000);             /* downward rounding, inexact already set */
    sane0(0x0001, 0x100);            /* FSETENV */
    sane0(0x0017, 0x120);            /* FPROCENTRY: save and clear */

    WR16(0x100, 0x2400);             /* upward rounding, overflow raised inside the procedure */
    sane0(0x0001, 0x100);            /* FSETENV */
    sane0(0x0019, 0x120);            /* FPROCEXIT */

    sane0(0x0003, 0x130);            /* FGETENV */
    if (RD16(0x130) != 0x5400) {
        printf("bad exit environment %04x\n", RD16(0x130));
        return 1;
    }
    puts("sane procedure-exit ok");
    return 0;
}
'''
        compile_and_run_c(source)


class M68kAnalysisTest(unittest.TestCase):
    class FlatProgram:
        def __init__(self, base, data, jump_table=None):
            from centris.m68k.program import Segment

            self.a5 = 0xF00000
            self.aztec = False
            self.segments = {1: Segment(1, base, bytearray(data))}
            self.entry_point = base
            self.jt = []
            self.jt_map = jump_table or {}

        def segment_at(self, addr):
            seg = self.segments[1]
            return seg if seg.base <= addr < seg.end else None

        def read16(self, addr):
            seg = self.segment_at(addr)
            if seg is None or addr + 2 > seg.end:
                return None
            off = addr - seg.base
            return (seg.data[off] << 8) | seg.data[off + 1]

        def is_jt_region(self, addr):
            return addr in self.jt_map

        def resolve_jt(self, addr):
            return self.jt_map.get(addr)

    def test_trap_is_terminal_for_analysis(self):
        base = 0x20000
        prog = self.FlatProgram(base, bytes.fromhex("4e40ffff"))
        functions = Analysis(prog, switch_helpers={}).run()

        self.assertEqual({a: e for f in functions.values() for a, e in f.errors.items()}, {})
        self.assertNotIn(base + 2, functions[base].insns)

    def test_direct_call_to_nonreturning_callee_has_no_segment_end_fallthrough(self):
        base = 0x20000
        code = bytes.fromhex(
            "6002"          # bra.s main
            "a9f4"          # callee: ExitToShell
            "4e5e"          # main: unlk a6
            "4eb900020002"  # jsr callee; final bytes of the segment
        )
        prog = self.FlatProgram(base, code)
        an = Analysis(prog, switch_helpers={})
        functions = an.run()

        self.assertEqual({a: e for f in functions.values() for a, e in f.errors.items()}, {})
        generated = emit_function(an, functions[base], functions)
        self.assertNotIn("fell off decoded code", generated)
        self.assertNotIn("jump outside code", generated)

    def test_bsr_to_nonreturning_callee_has_no_segment_end_fallthrough(self):
        base = 0x20000
        code = bytes.fromhex(
            "6002"  # bra.s main
            "a9f4"  # callee: ExitToShell
            "4e5e"  # main: unlk a6
            "61fa"  # bsr.s callee; final bytes of the segment
        )
        prog = self.FlatProgram(base, code)
        functions = Analysis(prog, switch_helpers={}).run()

        self.assertEqual({a: e for f in functions.values() for a, e in f.errors.items()}, {})

    def test_jump_table_call_to_nonreturning_callee_has_no_segment_end_fallthrough(self):
        base = 0x20000
        slot = 0xF00000 + 0x22
        code = bytes.fromhex(
            "6002"      # bra.s main
            "a9f4"      # callee: ExitToShell
            "4e5e"      # main: unlk a6
            "4ead0022"  # jsr 0x22(a5); final bytes of the segment
        )
        prog = self.FlatProgram(base, code, {slot: base + 2})
        an = Analysis(prog, switch_helpers={})
        functions = an.run()

        self.assertEqual({a: e for f in functions.values() for a, e in f.errors.items()}, {})
        generated = emit_function(an, functions[base], functions)
        self.assertNotIn("fell off decoded code", generated)
        self.assertNotIn("jump outside code", generated)

    def test_optional_indirect_hook_does_not_block_nonreturning_exit_path(self):
        base = 0x20000
        code = bytes.fromhex(
            "600a"          # bra.s main
            "206dfffc"      # callee: movea.l -4(a5),a0
            "6702"          # beq.s exit
            "4e90"          # jsr (a0)
            "a9f4"          # exit: ExitToShell
            "4e5e"          # main: unlk a6
            "4eb900020002"  # jsr callee; final bytes of the segment
        )
        prog = self.FlatProgram(base, code)
        functions = Analysis(prog, switch_helpers={}).run()

        self.assertEqual({a: e for f in functions.values() for a, e in f.errors.items()}, {})

    def test_nonreturn_propagates_through_a_direct_tail_call_chain(self):
        base = 0x20000
        code = bytes.fromhex(
            "6008"          # bra.s main
            "a9f4"          # exit: ExitToShell
            "4ef900020002"  # callee: jmp exit
            "4e5e"          # main: unlk a6
            "4eb900020004"  # jsr callee; final bytes of the segment
        )
        prog = self.FlatProgram(base, code)
        an = Analysis(prog, switch_helpers={})
        functions = an.run()

        self.assertEqual({a: e for f in functions.values() for a, e in f.errors.items()}, {})

    def test_conditionally_returning_callee_keeps_the_fallthrough_error(self):
        base = 0x20000
        code = bytes.fromhex(
            "6006"          # bra.s main
            "6602"          # callee: bne.s exit
            "4e75"          # rts
            "a9f4"          # exit: ExitToShell
            "4e5e"          # main: unlk a6
            "4eb900020002"  # jsr callee; final bytes of the segment
        )
        prog = self.FlatProgram(base, code)
        functions = Analysis(prog, switch_helpers={}).run()

        self.assertEqual({a: e for f in functions.values() for a, e in f.errors.items()},
                         {base + 0x10: "jump outside code"})

    def test_nonreturning_callee_can_be_a_loop(self):
        base = 0x20000
        code = bytes.fromhex(
            "6002"          # bra.s main
            "60fe"          # callee: bra.s callee
            "4e5e"          # main: unlk a6
            "4eb900020002"  # jsr callee; final bytes of the segment
        )
        prog = self.FlatProgram(base, code)
        an = Analysis(prog, switch_helpers={})
        functions = an.run()

        self.assertEqual({a: e for f in functions.values() for a, e in f.errors.items()}, {})

    def test_unresolved_indirect_jump_callee_is_not_nonreturning(self):
        base = 0x20000
        code = bytes.fromhex(
            "6004"          # bra.s main
            "4e71"          # callee: nop
            "4ed0"          # jmp (a0)
            "4e5e"          # main: unlk a6
            "4eb900020002"  # jsr callee; final bytes of the segment
        )
        prog = self.FlatProgram(base, code)
        functions = Analysis(prog, switch_helpers={}).run()

        self.assertEqual({a: e for f in functions.values() for a, e in f.errors.items()},
                         {base + 0x0E: "jump outside code"})

    def test_popped_return_callee_is_not_nonreturning(self):
        base = 0x20000
        code = bytes.fromhex(
            "6004"          # bra.s main
            "205f"          # callee: movea.l (a7)+,a0
            "4ed0"          # jmp (a0)
            "4e5e"          # main: unlk a6
            "4eb900020002"  # jsr callee; final bytes of the segment
        )
        prog = self.FlatProgram(base, code)
        an = Analysis(prog, switch_helpers={})
        functions = an.run()

        self.assertEqual({a: e for f in functions.values() for a, e in f.errors.items()},
                         {base + 0x0E: "jump outside code"})

    def test_pc_indexed_word_offset_jump_table(self):
        # cmp.w #2,d0; bhi default; add.w d0,d0;
        # move.w table(pc,d0),d0; jmp table(pc,d0)
        base = 0x20000
        code = bytearray(0x80)
        code[0x00:0x10] = bytes.fromhex("0c400002 6210 d040 303b0006 4efb0002")
        code[0x10:0x16] = bytes.fromhex("0010 0020 0030")
        code[0x16:0x18] = bytes.fromhex("4e75")
        for off in (0x20, 0x30, 0x40):
            code[off:off + 2] = bytes.fromhex("4e75")

        from centris.m68k.analyze import Analysis
        prog = self.FlatProgram(base, code)
        functions = Analysis(prog, switch_helpers={}).run()

        f = functions[base]
        self.assertEqual(f.jump_tables.get(base + 0x0C), [base + 0x20, base + 0x30, base + 0x40])
        for target in (base + 0x20, base + 0x30, base + 0x40):
            self.assertIn(target, f.branch_targets)

    def test_pc_indexed_word_offset_jump_table_with_carry_clear_bound(self):
        base = 0x20000
        code = bytearray(0x80)
        code[0x00:0x10] = bytes.fromhex("0c400003 6410 d040 303b0006 4efb0002")
        code[0x10:0x16] = bytes.fromhex("0010 0020 0030")
        code[0x16:0x18] = bytes.fromhex("4e75")
        for off in (0x20, 0x30, 0x40):
            code[off:off + 2] = bytes.fromhex("4e75")

        from centris.m68k.analyze import Analysis
        prog = self.FlatProgram(base, code)
        functions = Analysis(prog, switch_helpers={}).run()

        f = functions[base]
        self.assertEqual(f.jump_tables.get(base + 0x0C), [base + 0x20, base + 0x30, base + 0x40])
        for target in (base + 0x20, base + 0x30, base + 0x40):
            self.assertIn(target, f.branch_targets)

    def unbounded_jump_table(self, words, size=0x80):
        # add.w d0,d0; move.w table(pc,d0),d0; jmp table(pc,d0): no compare, so the table sizes itself.
        base = 0x20000
        code = bytearray(b"\x4e\x75" * (size // 2))
        code[0x00:0x0A] = bytes.fromhex("d040 303b0006 4efb0002")
        code[0x0A:0x0A + 2 * len(words)] = b"".join(struct.pack(">H", w) for w in words)
        functions = Analysis(self.FlatProgram(base, code), switch_helpers={}).run()
        return functions[base].jump_tables.get(base + 0x06), base + 0x0A, functions[base]

    def test_long_jump_table_placed_after_the_jump(self):
        # cmpi.l #2,d0; bgt default; add.l d0,d0; move.w table(pc,d0.l),d0; jmp base(pc,d0.w)
        # with the entries counted from base, two bytes before the table.
        base = 0x20000
        code = bytearray(b"\x4e\x75" * 0x40)
        code[0x00:0x12] = bytes.fromhex("0c8000000002 6e20 d080 303b0806 4efb0000")
        code[0x12:0x18] = struct.pack(">HHH", 0x08, 0x10, 0x18)
        functions = Analysis(self.FlatProgram(base, code), switch_helpers={}).run()
        targets = [base + 0x10 + n for n in (0x08, 0x10, 0x18)]
        self.assertEqual(functions[base].jump_tables, {base + 0x0E: targets})

    def test_switch_helpers_are_found_by_their_code(self):
        # move.w 4(a7),d0; jsr stub(pc); count 1: case 7, default.  stub: jmp helper(pc)
        helper = THINK_SWITCH_HELPERS["swtw"]
        code = bytes.fromhex("302f0004 4eba0016 0001 0008 0007 0006 0000 4e75 4e75 4e75 4e71 4e71")
        code += bytes.fromhex("4efa0004 4e71") + helper
        code0 = struct.pack(">IIII", 0, 0, 8, 0x20) + struct.pack(">HHHH", 0, 0x3F3C, 1, 0xA9F0)
        prog = Program(resource_fork([(b"CODE", 0, code0), (b"CODE", 1, b"\0\0\0\1" + code)]), Layout())
        an = Analysis(prog)
        base = prog.segments[1].base + 4
        self.assertEqual(an.switch_helpers, {base + 28: "swtw", base + 34: "swtw"})
        f = an.run()[base]
        self.assertEqual(f.switches[base + 4], ("swtw", [(7, base + 18)], base + 20, None))

    def test_jump_with_a_constant_scaled_index_tells_the_processor(self):
        # lea table(pc),a0; movea.w #2,a1; jmp -2(a0,a1.w*2): a 68020 lands on table + 2.
        base = 0x20000
        code = bytearray(b"\x4e\x75" * 0x20)
        code[0x00:0x0C] = bytes.fromhex("41fa000a 327c0002 4ef092fe")
        functions = Analysis(self.FlatProgram(base, code), switch_helpers={}).run()
        self.assertEqual(functions[base].jump_tables, {base + 0x08: [base + 0x0E]})

    def test_pc_indexed_jump_table_without_a_bound_ends_at_its_first_case(self):
        targets, table, f = self.unbounded_jump_table([0x0C, 0x0C, 0, 0, 0x1E, 0x2E])
        self.assertEqual(targets, [table + 0x0C, table + 0x0C, table + 0x1E, table + 0x2E])
        for target in targets:
            self.assertIn(target, f.branch_targets)
            self.assertIn(target, f.insns)

    def test_jump_through_a_case_address_loaded_earlier(self):
        # move.w table(pc,d1),d1; lea table(pc,d1),a0; moveq #0,d4; tst.w d2; beq +2; nop; jmp (a0)
        base = 0x20000
        code = bytearray(b"\x4e\x75" * 0x40)
        code[0x00:0x12] = bytes.fromhex("323b1010 41fb100c 7800 4a42 6702 4e71 4ed0")
        code[0x12:0x18] = struct.pack(">HHH", 0x20, 0x06, 0x10)
        functions = Analysis(self.FlatProgram(base, code), switch_helpers={}).run()
        self.assertEqual(functions[base].jump_tables, {base + 0x10: [base + 0x32, base + 0x18, base + 0x22]})
        # the same register loaded again in between hides the table: movea.l d4,a0 for tst.w/beq
        code[0x0A:0x0E] = bytes.fromhex("2044 4e71")
        functions = Analysis(self.FlatProgram(base, code), switch_helpers={}).run()
        self.assertEqual(functions[base].jump_tables, {})

    def test_pc_indexed_jump_table_without_a_bound_rejects_implausible_entries(self):
        for name, words in {
            "odd offset": [0x08, 0x0B, 0x10, 0x12],
            "case before the table": [0x08, 0xFFF0, 0x10, 0x12],
            "case outside the segment": [0x08, 0x4000, 0x10, 0x12],
            "case inside the entries already read": [0x08, 0x10, 0x02, 0x12],
            "no case at all": [0] * 0x3B,
        }.items():
            with self.subTest(name):
                self.assertIsNone(self.unbounded_jump_table(words)[0])

    def test_loaded_module_code_is_relative_to_its_load_address(self):
        from centris.m68k.emit import FuncEmitter
        from centris.m68k.gen import _module_tables, code_ranges
        from centris.m68k.program import Module

        # lea data(pc),a0; move.l (a0),d0; bsr.s sub; rts; data: dc.l 0; sub: rts
        module = Module(0, "driver", bytes.fromhex("41fa0008 2010 6108 4e75 0000 00000000 4e75"))
        prog = self.FlatProgram(0x20000, b"\x4e\x75")
        flat = prog.segment_at
        prog.modules = [module]
        prog.segment_at = lambda addr: module if module.base <= addr < module.end else flat(addr)
        analysis = Analysis(prog, switch_helpers={})
        functions = analysis.run(module.entries)
        self.assertIn(module.base + 0x10, functions)
        self.assertEqual([(a - module.base, end - module.base) for a, end in code_ranges(functions[a] for a in module.entries)],
                         [(0, 10)])
        text = FuncEmitter(analysis, functions[module.base], functions).emit()
        self.assertIn("rt_module_base", text)
        self.assertIn("A(0) = (mb + 0xAu);", text)
        tables, original = _module_tables(prog, functions)
        self.assertIn("const int rt_module_count = 1;", tables)
        self.assertIn("extern const uint8_t rt_module0_code[];", tables)
        self.assertEqual(original, [("rt_module0_code", bytes(module.data[0:10]) + bytes(module.data[0x10:0x12]))])
        with self.assertRaises(ValueError):
            Module(0, "driver", b"\x4e\x75", [2])

    def test_constant_pc_indexed_jump_is_a_branch_target(self):
        base = 0x20000
        code = bytearray(0x20)
        code[0x00:0x0A] = bytes.fromhex("48e73000 7402 4efb2200")
        code[0x0C:0x0E] = bytes.fromhex("4e75")

        from centris.m68k.analyze import Analysis
        prog = self.FlatProgram(base, code)
        functions = Analysis(prog, switch_helpers={}).run()

        self.assertIn(base + 0x0C, functions[base].branch_targets)

    def test_weak_inline_string_data_is_not_emitted_but_framed_function_is(self):
        # pea data(pc) ; pea func(pc) ; rts
        # data: length-prefixed printable string (16 spaces) + pad, which decodes as legal
        #       instructions and would otherwise fall through into func's link prologue.
        base = 0x20000
        code = bytearray(0x80)
        data = base + 0x0A
        func = base + 0x1C
        code[0x00:0x0A] = bytes.fromhex("487a0008 487a0016 4e75")
        payload = bytes([0x10]) + b" " * 16 + b"\x00"
        self.assertEqual(len(payload), 18)
        code[0x0A:0x0A + len(payload)] = payload
        code[0x1C:0x22] = bytes.fromhex("4e560000 4e75")

        from centris.m68k.analyze import Analysis
        prog = self.FlatProgram(base, code)
        functions = Analysis(prog, switch_helpers={}).run()

        self.assertNotIn(data, functions)
        self.assertIn(func, functions)
        self.assertTrue(functions[func].weak)

    def test_weak_fallthrough_does_not_duplicate_a_strong_function(self):
        base = 0x20000
        code = bytearray(0x60)
        data = base + 0x06
        func = base + 0x0A
        code[0x00:0x06] = bytes.fromhex("487a0004 4e75")
        code[0x06:0x0A] = bytes.fromhex("2f00 4e71")  # move.l d0,-(sp) ; nop
        code[0x0A:0x10] = bytes.fromhex("4e560000 4e75")

        from centris.m68k.analyze import Analysis
        prog = self.FlatProgram(base, code)
        functions = Analysis(prog, switch_helpers={}).run(extra_entries=[func])

        self.assertNotIn(data, functions)
        self.assertIn(func, functions)
        self.assertFalse(functions[func].weak)
        for f in functions.values():
            self.assertNotIn(func, f.insns if f.entry != func else ())

    def test_weak_fallthrough_preserves_target_weak_function(self):
        base = 0x20000
        code = bytearray(0x60)
        data = base + 0x0A
        func = base + 0x0E
        code[0x00:0x0A] = bytes.fromhex("487a0008 487a0008 4e75")
        code[0x0A:0x0E] = bytes.fromhex("2f00 4e71")  # move.l d0,-(sp) ; nop
        code[0x0E:0x14] = bytes.fromhex("4e560000 4e75")

        from centris.m68k.analyze import Analysis
        prog = self.FlatProgram(base, code)
        functions = Analysis(prog, switch_helpers={}).run()

        self.assertNotIn(data, functions)
        self.assertIn(func, functions)
        self.assertTrue(functions[func].weak)

    def test_weak_function_discovers_frameless_helpers_through_direct_calls(self):
        base = 0x20000
        code = bytearray(0x40)
        func = base + 0x06
        bsr_helper = base + 0x14
        jsr_helper = base + 0x18
        code[0x00:0x06] = bytes.fromhex("487a0004 4e75")
        code[0x06:0x14] = bytes.fromhex(
            "4e560000"      # link.w #0,a6
            "61000008"      # bsr.w bsr_helper
            "4eba0008"      # jsr jsr_helper(pc)
            "4e75"          # rts
        )
        code[0x14:0x18] = bytes.fromhex("7000 4e75")  # moveq #0,d0 ; rts
        code[0x18:0x1C] = bytes.fromhex("7001 4e75")  # moveq #1,d0 ; rts

        from centris.m68k.analyze import Analysis
        prog = self.FlatProgram(base, code)
        functions = Analysis(prog, switch_helpers={}).run()

        self.assertIn(func, functions)
        self.assertTrue(functions[func].weak)
        self.assertIn(bsr_helper, functions)
        self.assertIn(jsr_helper, functions)
        self.assertTrue(functions[bsr_helper].weak)
        self.assertTrue(functions[jsr_helper].weak)

    def test_weak_candidate_inside_strong_function_is_rejected(self):
        base = 0x20000
        code = bytearray(0x20)
        target = base + 0x08
        code[0x00:0x04] = bytes.fromhex("41fa0006")  # lea target(pc),a0
        code[0x04:0x08] = bytes.fromhex("4e714e71")
        code[0x08:0x0C] = bytes.fromhex("4e560000")
        code[0x0C:0x0E] = bytes.fromhex("4e75")

        from centris.m68k.analyze import Analysis
        prog = self.FlatProgram(base, code)
        functions = Analysis(prog, switch_helpers={}).run()

        self.assertIn(base, functions)
        self.assertNotIn(target, functions)

    def test_length_prefixed_printable_data_that_decodes_as_link_is_rejected(self):
        base = 0x20000
        code = bytearray(0x80)
        data = base + 0x06
        code[0x00:0x06] = bytes.fromhex("487a0004 4e75")
        payload = bytes([0x4E]) + b"V" + b" " * 77 + b"\x00"
        code[0x06:0x06 + len(payload)] = payload
        code[0x56:0x5C] = bytes.fromhex("4e560000 4e75")

        from centris.m68k.analyze import Analysis
        prog = self.FlatProgram(base, code)
        functions = Analysis(prog, switch_helpers={}).run()

        self.assertNotIn(data, functions)

    def test_weak_register_save_prologue_is_accepted(self):
        base = 0x20000
        code = bytearray(0x20)
        func = base + 0x06
        code[0x00:0x06] = bytes.fromhex("487a0004 4e75")
        code[0x06:0x0C] = bytes.fromhex("48e7c000 4e75")  # movem.l d0-d1,-(sp) ; rts

        from centris.m68k.analyze import Analysis
        prog = self.FlatProgram(base, code)
        functions = Analysis(prog, switch_helpers={}).run()

        self.assertIn(func, functions)
        self.assertTrue(functions[func].weak)

    def test_frameless_weak_callback_needs_extra_entries(self):
        base = 0x20000
        code = bytearray(0x20)
        func = base + 0x06
        code[0x00:0x06] = bytes.fromhex("487a0004 4e75")
        code[0x06:0x0A] = bytes.fromhex("7000 4e75")  # moveq #0,d0 ; rts

        from centris.m68k.analyze import Analysis
        prog = self.FlatProgram(base, code)
        self.assertNotIn(func, Analysis(prog, switch_helpers={}).run())
        functions = Analysis(prog, switch_helpers={}).run(extra_entries=[func])
        self.assertIn(func, functions)
        self.assertFalse(functions[func].weak)


class RuntimeSemanticsTest(unittest.TestCase):
    def test_sysenvirons_clears_only_the_classic_record_size(self):
        """The 68k SysEnvRec is 16 bytes: over-clearing it corrupts adjacent caller memory."""
        with open(os.path.join(ROOT, "runtime", "extras.c"), encoding="utf-8") as f:
            source = f.read()
        match = re.search(r"memset\(mem \+ r, 0, (\d+)\)", source)
        self.assertIsNotNone(match, "SysEnvirons should initialise the whole SysEnvRec")
        self.assertEqual(int(match.group(1)), 16)

    def test_posix_file_backend_provides_volume_resource_paths(self):
        """rsrc.c is platform-neutral, so both File Manager backends need host_mac_path_vref."""
        with open(os.path.join(ROOT, "runtime", "file_posix.inc"), encoding="utf-8") as f:
            source = f.read()
        self.assertIn("void host_mac_path_vref(int16_t vref", source)


class RepositoryHygieneTest(unittest.TestCase):
    def test_setuptools_editable_metadata_is_ignored(self):
        with open(os.path.join(ROOT, ".gitignore"), encoding="utf-8") as f:
            lines = [line.strip() for line in f]
        self.assertIn("*.egg-info/", lines)

    def test_devin_session_hooks_are_ignored(self):
        with open(os.path.join(ROOT, ".gitignore"), encoding="utf-8") as f:
            lines = [line.strip() for line in f]
        self.assertIn(".devin/hooks.v1.json", lines)


class ScaffoldTest(unittest.TestCase):
    def test_new_project_loads_and_refuses_to_overwrite(self):
        with tempfile.TemporaryDirectory() as tmp:
            target = os.path.join(tmp, "crystal")
            scaffold.create(target, "Crystal Quest")
            g = config.load(target)
            self.assertEqual((g.name, g.exe, g.data_dir), ("Crystal Quest", "crystalquest", "CrystalQuestData"))
            self.assertTrue(os.path.exists(os.path.join(target, "tests", "scripts", "smoke.txt")))
            with open(os.path.join(target, "tests", "test_game.py"), encoding="utf-8") as f:
                compile(f.read(), "test_game.py", "exec")
            with self.assertRaises(LookupError):
                scaffold.create(target, "Crystal Quest")


class GenericRepositoryTest(unittest.TestCase):
    """Centris is a generic library: game projects live in their own repositories, so this one must
    not hold a game folder or name any game."""

    GAME_NAMES = ("rogue", "monopoly", "gopher", "macplay", "macrogue", "gophergolf", "catan", "civilization",
                  "billygoesbowling", "billy goes bowling", "galactictrader", "galactic trader", "atrain", "a-train",
                  "3inthree", "3 in three")
    SCANNED = ("centris", "runtime", "docs", "tests", ".github", ".claude/skills")
    SCANNED_FILES = ("README.md", "CONTRIBUTING.md", "CLAUDE.md", "pyproject.toml", "requirements.txt", ".gitignore")

    def test_no_game_folder(self):
        self.assertFalse(os.path.exists(os.path.join(ROOT, "games")), "games/ must live in the game projects, not here")

    def test_no_game_names_in_library_files(self):
        here = os.path.abspath(__file__)
        paths = [os.path.join(ROOT, name) for name in self.SCANNED_FILES]
        for top in self.SCANNED:
            for dirpath, dirnames, filenames in os.walk(os.path.join(ROOT, top)):
                dirnames[:] = [d for d in dirnames if d not in ("__pycache__", "build")]
                paths += [os.path.join(dirpath, f) for f in filenames]
        hits = []
        for path in paths:
            if os.path.abspath(path) == here or not os.path.isfile(path):
                continue
            try:
                with open(path, encoding="utf-8") as f:
                    text = f.read().lower()
            except (UnicodeDecodeError, OSError):
                continue
            hits += [f"{os.path.relpath(path, ROOT)}: {name}" for name in self.GAME_NAMES if name in text]
        self.assertEqual(hits, [], "game-specific names found in the generic library")


class FlatLoadTest(unittest.TestCase):
    def compressed_fork(self, code1, code3):
        chunk0 = struct.pack(">i", 0x20) + bytes([0x87]) + bytes(8) + b"\0"
        chunk1 = struct.pack(">i", 0) + b"\0"
        chunk2 = struct.pack(">i", 0) + b"\0"
        reloc = 4 + len(chunk0) + len(chunk1) + len(chunk2)
        data0 = struct.pack(">I", reloc) + chunk0 + chunk1 + chunk2 + bytes(12)
        code0 = struct.pack(">IIII", 0x40, 0x100, 8, 0x20)
        return resource_fork([(b"CODE", 0, code0), (b"CODE", 1, code1),
                              (b"CODE", 3, code3), (b"DATA", 0, data0)])

    def compressed_segment(self):
        seg = bytearray(24)
        struct.pack_into(">I", seg, 4, 0x20)   # jump table starts at A5 + 0x20
        struct.pack_into(">I", seg, 8, 12)     # three empty relocation streams follow
        return bytes(seg)

    def test_flat_loader_derives_code1_base_global_from_the_loader(self):
        # lea -2(pc),a0 (loads CODE 1 base); move.l a0,-0x20(a5); rts
        code1 = bytes.fromhex("00000000 41fafffa 2b48ffe0 4e75")
        prog = Program(self.compressed_fork(code1, self.compressed_segment()), Layout())
        layout = Layout()
        self.assertEqual(prog.a5_image[0x100 - 0x20:0x100 - 0x1C], struct.pack(">I", layout.CODE_BASE))
        self.assertEqual(prog.entry_point, prog.segments[3].base)
        self.assertEqual(prog.jt[0][2], prog.segments[3].base)
        self.assertEqual(prog.resolve_jt(prog.jt[0][1]), prog.segments[3].base)

    def test_flat_loader_rejects_corrupt_segment_relocations(self):
        code1 = bytes.fromhex("00000000 41fafffa 2b48ffe0 4e75")
        bad = bytearray(12)
        struct.pack_into(">I", bad, 8, 12)  # relocation stream starts at EOF
        with self.assertRaisesRegex(ValueError, "relocation offset"):
            Program(self.compressed_fork(code1, bytes(bad)), Layout())

    def test_unpacks_compressed_chunks_and_zero_count_relocations(self):
        compressed = (
            struct.pack(">i", -4) + bytes([0x83]) + b"abcd" + b"\0"
            + struct.pack(">i", 0) + b"\0"
            + struct.pack(">i", 0x28) + bytes([3, 0x12, 0x34, 2, 0])
        )
        reloc = 4 + len(compressed)
        data = struct.pack(">I", reloc) + compressed + b"\0" * 12

        from centris.m68k import flatload
        image = flatload.unpack_data(data)

        self.assertEqual(image.end, reloc)
        self.assertEqual(image.chunks[0], (-4, b"abcd"))
        self.assertEqual(image.chunks[1], (0, b""))
        self.assertEqual(image.chunks[2], (0x28, b"\xa9\xf0\0\0\x12\x34\0\x02"))
        self.assertEqual(image.relocations, [[], [], []])

    def test_repeated_byte_run_includes_the_encoded_count_and_first_copy(self):
        compressed = (
            struct.pack(">i", -8) + bytes([0x21, 0x5A, 0])
            + struct.pack(">i", 0) + b"\0"
            + struct.pack(">i", 0) + b"\0"
        )
        reloc = 4 + len(compressed)
        data = struct.pack(">I", reloc) + compressed + b"\0" * 12

        from centris.m68k import flatload
        image = flatload.unpack_data(data)

        self.assertEqual(image.chunks[0], (-8, b"ZZZ"))

    def test_decodes_all_relocation_delta_widths(self):
        from centris.m68k import flatload
        encoded = (
            struct.pack(">I", 3)
            + bytes([0x82])              # +4, cumulative position 4
            + bytes([0x40, 0x02])        # +4, cumulative position 8
            + bytes([0, 0, 0, 0x80])     # absolute position 0x100
        )
        positions, end = flatload.decode_relocation_stream(encoded, 0)

        self.assertEqual(positions, [4, 8, 0x100])
        self.assertEqual(end, len(encoded))


class PowerPcMathHeaderTest(unittest.TestCase):
    def test_fused_multiply_add_is_declared(self):
        compile_and_run_c(r'''
#include <stdio.h>
#include <stdint.h>
#include "ppc.h"
CPU cpu;
uint8_t *mem;
uint32_t rt_addr_mask;
int main(void) {
    volatile double a = 1.5, b = 2.0, c = 0.25;
    volatile float x = 1.5f, y = 2.0f, z = 0.25f;
    return fma(a, b, c) == 3.25 && fmaf(x, y, z) == 3.25f ? 0 : 1;
}
''')


if __name__ == "__main__":
    unittest.main()
