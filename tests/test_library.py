"""Tests of the library itself that need no game: configuration, formats, layout, scaffolding.

    python -m unittest discover -s tests -v
"""
import hashlib
import os
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

from centris import config, extract, scaffold, survey, traps  # noqa: E402
from centris.formats import archive, rsrc  # noqa: E402
from centris.layout import Layout  # noqa: E402
from centris.m68k import decode as m68k  # noqa: E402
from centris.m68k import gen as m68k_gen  # noqa: E402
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
        self.assertEqual((g.controls, g.backend, g.screen_depth), ("classic", "auto", 32))
        self.assertIsNone(g.cpu)
        self.assertEqual(g.m68k.patches, [])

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

class SurveyTest(unittest.TestCase):
    def test_trap_numbers_are_normalised_like_the_dispatcher(self):
        self.assertEqual(survey.normalise(0xA9F4), 0xA9F4)     # Toolbox: low 10 bits
        self.assertEqual(survey.normalise(0xADF4), 0xA9F4)     # auto-pop flag ignored
        self.assertEqual(survey.normalise(0xA31E), 0xA01E)     # OS: flags above the low 8 bits ignored
        self.assertEqual(survey.normalise(0xA458), 0xA058)     # InsXTime shares the InsTime dispatch slot
        self.assertEqual(traps.trap_name(0xA458), "InsXTime")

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
        self.assertEqual(checked, (len(self.runtime_sources()) + 1) * 2)
        self.assertEqual(len(sdl_calls), 2)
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

    def test_command_line_runs_the_check(self):
        from centris import cli, runtime_check

        with mock.patch.object(runtime_check, "check", return_value=2) as check, \
                mock.patch("builtins.print"):
            self.assertEqual(cli.main(["check-runtime"]), 0)
        check.assert_called_once_with()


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
