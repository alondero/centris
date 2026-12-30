"""Deterministic headless runtime tests for display modes, full-screen windows, page flips and
Palette Manager colour cycling, compiled for both 68k and PowerPC CPU modes.

    python -m unittest discover -s tests -v
"""
import concurrent.futures
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

from centris import traps
from centris.build import (
    COMMON,
    LIBS,
    RUNTIME,
    RUNTIME_FLAGS,
    WINDOWS,
    BuildError,
    _compile,
    find_freetype,
    find_gcc,
    find_sdl2,
)
from centris.layout import Layout

TEST_SRC = os.path.join(ROOT, "tests", "runtime_display_test.c")


def _runtime_sources(backend="win32"):
    if WINDOWS:
        excluded = {"main.c", "plat_win32.c" if backend == "sdl2" else "plat_sdl.c"}
    else:
        excluded = {"main.c", "plat_win32.c"}
    return [os.path.join(RUNTIME, f) for f in sorted(os.listdir(RUNTIME))
            if f.endswith(".c") and f not in excluded]


def build_test(cpu, tmp, test_src=TEST_SRC, backend="win32", extra_flags=(), link_flags=()):
    gcc = find_gcc()
    rsrc = os.path.join(tmp, f"trapnames_cpu{cpu}.c")
    with open(rsrc, "w", encoding="utf-8") as f:
        f.write(traps.c_table())
    sdl = find_sdl2() if not WINDOWS or backend == "sdl2" else None
    freetype = None if WINDOWS else find_freetype()
    base_flags = RUNTIME_FLAGS + ([] if WINDOWS else ["-pthread"])
    base_flags += ["-I", RUNTIME, "-I", tmp, f"-DRT_CPU_PPC={cpu}"] + list(extra_flags)
    if sdl:
        base_flags += ["-I", sdl["include"]] + sdl.get("cflags", [])
    if freetype:
        base_flags += ["-I", freetype["include"]] + freetype.get("cflags", [])
    objs = []
    jobs = []
    for src in _runtime_sources(backend) + [rsrc, test_src]:
        name = os.path.splitext(os.path.basename(src))[0]
        obj = os.path.join(tmp, f"{name}_cpu{cpu}.o")
        objs.append(obj)
        jobs.append((src, obj, list(base_flags), []))
    errors = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
        for err in ex.map(lambda j: _compile([gcc], *j), jobs):
            if err:
                errors.append(err)
    if errors:
        raise AssertionError("compile failed\n" + "\n".join(errors))
    test_name = os.path.splitext(os.path.basename(test_src))[0]
    exe = os.path.join(tmp, f"{test_name}_cpu{cpu}" + (".exe" if WINDOWS else ""))
    if WINDOWS:
        libs = []
        if sdl:
            libs += ["-L", sdl["lib"], "-lmingw32", "-lSDL2main", "-lSDL2"]
        libs += LIBS
    else:
        libs = (sdl.get("libs") or ["-lSDL2"]) if sdl else []
        if freetype:
            libs += freetype.get("libs") or ["-lfreetype"]
        libs += ["-pthread", "-lm"]
    r = subprocess.run([gcc] + COMMON + list(link_flags) + ["-o", exe] + objs + libs, capture_output=True, text=True)
    if r.returncode != 0:
        raise AssertionError("link failed\n" + r.stdout + r.stderr)
    if WINDOWS and sdl and os.path.exists(sdl.get("dll", "")):
        shutil.copyfile(sdl["dll"], os.path.join(os.path.dirname(exe), "SDL2.dll"))
    return exe


class RuntimeDisplayTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            cls.gcc = find_gcc()
        except BuildError as e:
            raise unittest.SkipTest(str(e)) from e
        cls._tmp = tempfile.TemporaryDirectory(prefix="centris-display-test-")
        tmp = cls._tmp.name
        with open(os.path.join(tmp, "layout.h"), "w", encoding="utf-8") as f:
            f.write(Layout().c_header())
        try:
            cls.exe = {cpu: build_test(cpu, tmp) for cpu in (0, 1)}
        except BuildError as e:
            cls._tmp.cleanup()
            raise unittest.SkipTest(str(e)) from e

    @classmethod
    def tearDownClass(cls):
        if getattr(cls, "_tmp", None):
            cls._tmp.cleanup()

    def _run(self, cpu):
        r = subprocess.run([self.exe[cpu]], capture_output=True, text=True, timeout=120)
        self.assertEqual(r.returncode, 0, f"cpu={cpu}\nstdout:\n{r.stdout}\nstderr:\n{r.stderr}")
        self.assertIn("display tests: ok", r.stdout)
        self.assertIn("menu 292 is drawn by 'MDEF' 77, which was not recompiled: it is drawn as a standard menu", r.stderr)
        self.assertIn("menu 293 is drawn by 'MDEF' 77, which was not recompiled: it has no standard items", r.stderr)

    def test_68k_display_model(self):
        self._run(0)

    def test_ppc_display_model(self):
        self._run(1)


if __name__ == "__main__":
    unittest.main()
