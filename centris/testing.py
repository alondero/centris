"""Helpers for testing a recompiled game: build it, drive it with scripts, look at screenshots.

A game's tests/test_*.py starts with:

    from centris.testing import Harness
    H = Harness(__file__)          # the game folder is the parent of tests/

Tests are skipped, not failed, when the user's copy of the game is not available.
"""
import os
import shutil
import struct
import subprocess
import unittest

from . import build as build_mod
from . import config, extract


class Harness:
    def __init__(self, test_file_or_game_dir):
        path = os.path.abspath(test_file_or_game_dir)
        if os.path.isfile(path):
            path = os.path.dirname(os.path.dirname(path))
        self.root = path
        self.game = config.load(path)
        self.exe = self.game.exe_path
        self.build_dir = self.game.build_dir
        self.test_data = os.path.join(self.build_dir, "test_data")
        self.scripts = os.path.join(path, "tests", "scripts")

    # ---- building ------------------------------------------------------------------
    def require_source(self):
        """Skip the calling test class when neither the original nor an extracted copy is around."""
        try:
            return extract.ensure_inputs(self.game)
        except extract.SourceError as e:
            raise unittest.SkipTest(f"{self.game.name}: {str(e).splitlines()[0]}") from None

    def build(self, **kw):
        self.require_source()
        return build_mod.build(self.game, quiet=True, **kw)

    def build_unit(self, main_src, name=None):
        """Link a C test program (it replaces main.c) against the game and the runtime."""
        self.require_source()
        if name is None:
            name = "unit_tests.exe" if os.name == "nt" else "unit_tests"
        exe = os.path.join(self.build_dir, name)
        build_mod.build(self.game, exe=exe, main_src=main_src, quiet=True)
        return exe

    def rsrc(self):
        rsrc_path, _ = self.require_source()
        with open(rsrc_path, "rb") as f:
            return f.read()

    # ---- running -------------------------------------------------------------------
    def out(self, name):
        """A path in the build folder for a test's script, screenshot or dump."""
        return os.path.join(self.build_dir, name)

    def fresh_dir(self, name):
        path = self.out(name)
        shutil.rmtree(path, ignore_errors=True)
        os.makedirs(path)
        return path

    def run_game(self, script, timeout=60, headless=True, data_dir=None, extra_args=()):
        run_data = data_dir or self.test_data
        extract.copy_data_files(self.game, run_data)
        args = [self.exe, "--headless"] if headless else [self.exe]
        args += ["--script", script, "--data-dir", run_data, *extra_args]
        return subprocess.run(args, capture_output=True, text=True, timeout=timeout, cwd=self.root)

    def run_script(self, name, lines, **kw):
        """Write the script lines to build/<name> and run the game with it."""
        path = self.out(name)
        with open(path, "w") as f:
            f.write("\n".join(lines) + "\n")
        return self.run_game(path, **kw)


# ---- screenshots (24-bit bottom-up BMP, written by the script command `screenshot`) ---------
def read_bmp(path):
    with open(path, "rb") as f:
        data = f.read()
    off, w, h = struct.unpack_from("<I", data, 10)[0], *struct.unpack_from("<ii", data, 18)
    return w, abs(h), data[off:]


def pixel_counts(path, left=0, top=0, right=None, bottom=None):
    """Colour histogram (as 0xRRGGBB) of a screen rectangle."""
    w, h, px = read_bmp(path)
    right = w if right is None else right
    bottom = h if bottom is None else bottom
    stride = (w * 3 + 3) & ~3
    counts = {}
    for y in range(top, bottom):
        row = (h - 1 - y) * stride
        for x in range(left, right):
            b, g, r = px[row + x * 3:row + x * 3 + 3]
            c = (r << 16) | (g << 8) | b
            counts[c] = counts.get(c, 0) + 1
    return counts


def pixel_at(path, x, y):
    return pixel_counts(path, x, y, x + 1, y + 1).popitem()[0]


def crop(path, left, top, right, bottom):
    """The pixels of a screen rectangle, row by row, for comparing screenshots."""
    w, h, px = read_bmp(path)
    stride = (w * 3 + 3) & ~3
    return b"".join(px[(h - 1 - y) * stride + left * 3:(h - 1 - y) * stride + right * 3] for y in range(top, bottom))


def read_window_dump(path, kind=None):
    """The lines written by the script command `dumpwindows`, as dicts of their fields.

    Native windows have no kind; pass kind="mac" for the Mac windows or kind="state" for the
    single line of host state. With kind=None only the native windows are returned."""
    rows = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            parts = line.rstrip("\n").split("|")
            row_kind = None
            if parts and "=" not in parts[0]:
                row_kind = parts.pop(0)
            if row_kind != kind:
                continue
            rows.append(dict(p.split("=", 1) for p in parts if "=" in p))
    return rows


# ---- checks every game gets for free ---------------------------------------------------------
class M68kRecompilerChecks:
    """Mix into a unittest.TestCase and set H: checks the recompiler's view of a 68k game.

    The analysed program is available to the game's own tests as cls.prog, cls.an, cls.funcs."""
    H = None
    MIN_INSTRUCTIONS = 20000

    @classmethod
    def setUpClass(cls):
        from .layout import Layout
        from .m68k.gen import load
        cls.prog, cls.an, cls.funcs = load(cls.H.rsrc(), Layout(), cls.H.game.m68k)

    def test_lengths_match_capstone(self):
        """Our decoder and capstone agree on the length of every instruction we recompile."""
        import capstone
        md = capstone.Cs(capstone.CS_ARCH_M68K, capstone.CS_MODE_M68K_020 | capstone.CS_MODE_BIG_ENDIAN)
        mismatches, checked = [], 0
        for f in self.funcs.values():
            for a, ins in f.insns.items():
                if ins.op == "aline":
                    continue
                seg = self.prog.segment_at(a)
                code = bytes(seg.data[a - seg.base:a - seg.base + 10])
                dis = next(md.disasm(code, a), None)
                if dis is None:
                    continue
                checked += 1
                if dis.size != ins.length:
                    mismatches.append(f"{a:06x}: ours {ins.length} capstone {dis.size} {dis.mnemonic} {dis.op_str}")
        self.assertGreater(checked, self.MIN_INSTRUCTIONS)
        self.assertEqual(mismatches[:20], [])

    def test_all_code_decodes(self):
        errors = {hex(a): e for f in self.funcs.values() for a, e in f.errors.items()}
        self.assertEqual(errors, {})

    def test_every_reachable_trap_is_implemented(self):
        from . import survey
        from .traps import trap_name
        used = survey.trap_uses(self.funcs)
        have = survey.implemented_traps(self.H.game)
        missing = sorted(f"{t:04X} {trap_name(t)}" for t in used if survey.normalise(t) not in have)
        self.assertGreater(len(used), 50)
        self.assertEqual(missing, [])


class PpcRecompilerChecks:
    """Mix into a unittest.TestCase and set H: checks the recompiler's view of a PowerPC game.

    The analysis is available to the game's own tests as cls.an."""
    H = None

    @classmethod
    def setUpClass(cls):
        from .layout import Layout
        from .ppc.gen import load
        _, data_path = cls.H.require_source()
        with open(data_path, "rb") as f:
            cls.an = load(f.read(), Layout(), cls.H.game.ppc)

    def test_functions_cover_the_code_section(self):
        """The functions found are a gap-free partition of the program's own code."""
        an = self.an
        self.assertEqual(an.functions[0]["entry"], 0)
        for f, nxt in zip(an.functions, an.functions[1:], strict=False):
            self.assertEqual(f["end"], nxt["entry"])
        self.assertEqual(an.functions[-1]["end"], an.code_end)
        self.assertTrue(all(ins.op for f in an.functions for ins in f["insns"]))

    def test_capstone_agrees_on_decodable_code(self):
        """Every instruction capstone decodes from the start of the code is one we decoded too.
        (Capstone stops at the first word it does not know; our decoder covers the whole section.)"""
        import capstone
        an = self.an
        md = capstone.Cs(capstone.CS_ARCH_PPC, capstone.CS_MODE_32 | capstone.CS_MODE_BIG_ENDIAN)
        dis = list(md.disasm(an.code[:an.code_end], 0))
        self.assertGreater(len(dis), 1000)
        self.assertEqual([i.address for i in dis if i.address not in an.insns][:10], [])
        self.assertTrue(all(i.size == 4 and i.mnemonic != "invalid" for i in dis))

    def test_every_import_is_implemented(self):
        from . import survey
        have = survey.implemented_imports(self.H.game)
        self.assertEqual(sorted(n for n in self.an.import_names if n not in have), [])
