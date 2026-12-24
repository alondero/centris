"""Tracks menus and submenus in a real SDL window on SDL's dummy display, with a scripted mouse.

The Win32 host uses native menus, so this covers the SDL host's own menus only.
"""

import os
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

from centris.build import WINDOWS, BuildError, find_gcc, find_sdl2  # noqa: E402
from centris.layout import Layout  # noqa: E402
from tests.test_runtime_display import build_test  # noqa: E402

TEST_SRC = os.path.join(ROOT, "tests", "runtime_sdl_menu_test.c")


class RuntimeSdlMenuTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if WINDOWS:
            raise unittest.SkipTest("Windows has native menus")
        try:
            find_gcc()
            find_sdl2()
        except BuildError as e:
            raise unittest.SkipTest(str(e)) from e
        cls._tmp = tempfile.TemporaryDirectory(prefix="centris-sdl-menu-test-")
        tmp = cls._tmp.name
        with open(os.path.join(tmp, "layout.h"), "w", encoding="utf-8") as f:
            f.write(Layout().c_header())
        try:
            cls.exe = build_test(0, tmp, TEST_SRC, backend="sdl2")
        except BuildError as e:
            cls._tmp.cleanup()
            raise unittest.SkipTest(str(e)) from e

    @classmethod
    def tearDownClass(cls):
        if getattr(cls, "_tmp", None):
            cls._tmp.cleanup()

    def test_submenus_follow_the_mouse(self):
        env = os.environ.copy()
        env.update(SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy", SDL_RENDER_DRIVER="software")
        r = subprocess.run([self.exe], capture_output=True, text=True, timeout=120, env=env)
        self.assertEqual(r.returncode, 0, f"stdout:\n{r.stdout}\nstderr:\n{r.stderr}")
        self.assertIn("sdl menu tests: ok", r.stdout)


if __name__ == "__main__":
    unittest.main()
