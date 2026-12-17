"""Tests of the library itself that need no game: configuration, formats, layout, scaffolding.

    python -m unittest discover -s tests -v
"""
import os
import struct
import sys
import tempfile
import unittest
from unittest import mock

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

from centris import config, extract, scaffold, survey  # noqa: E402
from centris.formats import archive, rsrc  # noqa: E402
from centris.layout import Layout  # noqa: E402
from centris.m68k import decode as m68k  # noqa: E402
from centris.ppc.decode import decode as ppc_decode  # noqa: E402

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


class ConfigTest(unittest.TestCase):
    def test_minimal_game_gets_defaults(self):
        with tempfile.TemporaryDirectory() as tmp:
            g = config.load(game_dir(tmp))
        self.assertEqual((g.name, g.exe, g.scale), ("Test Game", "testgame", 2))
        self.assertEqual((g.controls, g.backend, g.screen_depth), ("classic", "win32", 32))
        self.assertIsNone(g.cpu)
        self.assertEqual(g.m68k.patches, [])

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

    def test_screen_depth_is_validated(self):
        with tempfile.TemporaryDirectory() as tmp, self.assertRaises(config.ConfigError):
            config.load(game_dir(tmp, MINIMAL + '[runtime]\nscreen_depth = 16\n'))

    def test_missing_source_explains_what_to_provide(self):
        with tempfile.TemporaryDirectory() as tmp, mock.patch.dict(os.environ):
            os.environ.pop("CENTRIS_SOURCE", None)
            g = config.load(game_dir(tmp, MINIMAL + '[source]\narchive = "nope.sit"\n'))
            with self.assertRaises(extract.SourceError) as cm:
                extract.ensure_inputs(g)
        self.assertIn("nope.sit", str(cm.exception))
        self.assertIn("--source", str(cm.exception))
        self.assertIn("game.local.toml", str(cm.exception))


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
    def test_m68k_instruction_lengths(self):
        cases = {"4e75": ("rts", 2), "4e71": ("nop", 2), "7001": ("moveq", 2), "4eb900012345": ("jsr", 6),
                 "2f3c00000001": ("move", 6), "a9f4": ("aline", 2)}
        for hexbytes, (op, length) in cases.items():
            code = bytes.fromhex(hexbytes) + b"\0" * 8
            ins = m68k.Decoder(lambda a, code=code: struct.unpack_from(">H", code, a - 0x20000)[0]).decode(0x20000)
            self.assertEqual((ins.op, ins.length), (op, length), hexbytes)

    def test_powerpc_fields(self):
        self.assertEqual(ppc_decode(0, 0x7C0802A6).op, "mflr")
        ins = ppc_decode(0x100, 0x4BFFFFF1)      # bl -16
        self.assertEqual((ins.op, ins.lk, ins.li), ("b", 1, -16))
        with self.assertRaises(ValueError):
            ppc_decode(0, 0x00000000)


class SurveyTest(unittest.TestCase):
    def test_trap_numbers_are_normalised_like_the_dispatcher(self):
        self.assertEqual(survey.normalise(0xA9F4), 0xA9F4)     # Toolbox: low 10 bits
        self.assertEqual(survey.normalise(0xADF4), 0xA9F4)     # auto-pop flag ignored
        self.assertEqual(survey.normalise(0xA31E), 0xA01E)     # OS: flags above the low 8 bits ignored

    def test_runtime_registrations_are_found_in_the_sources(self):
        with tempfile.TemporaryDirectory() as tmp:
            g = config.load(game_dir(tmp))
            traps, imports = survey.implemented_traps(g), survey.implemented_imports(g)
        self.assertIn(0xA9F4, traps)           # ExitToShell
        self.assertIn(0xA873, traps)           # SetPort
        self.assertGreater(len(traps), 300)
        self.assertIn("WaitNextEvent", imports)
        self.assertIn("NewPtr", imports)
        self.assertGreater(len(imports), 200)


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

    GAME_NAMES = ("rogue", "monopoly", "gopher", "macplay", "macrogue", "gophergolf")
    SCANNED = ("centris", "runtime", "docs", "tests", ".github")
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


if __name__ == "__main__":
    unittest.main()
