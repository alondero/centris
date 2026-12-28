"""Plays finger events to the one-window touch display on SDL's dummy display.

Only the SDL host has a touch display: Android uses it, and `--touch` shows it on Linux.
"""

import os
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

from centris.build import WINDOWS, BuildError, find_gcc, find_sdl2
from centris.layout import Layout
from tests.test_runtime_display import build_test

TEST_SRC = os.path.join(ROOT, "tests", "runtime_sdl_touch_test.c")


class RuntimeSdlTouchTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if WINDOWS:
            raise unittest.SkipTest("the Win32 host has no touch display")
        try:
            find_gcc()
            find_sdl2()
        except BuildError as e:
            raise unittest.SkipTest(str(e)) from e
        cls._tmp = tempfile.TemporaryDirectory(prefix="centris-sdl-touch-test-")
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

    def test_fingers_work_the_windows_menus_and_keyboard(self):
        env = os.environ.copy()
        env.update(SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy", SDL_RENDER_DRIVER="software")
        r = subprocess.run([self.exe, os.path.join(self._tmp.name, "script.txt"), os.path.join(self._tmp.name, "state.txt")],
                           capture_output=True, text=True, timeout=120, env=env)
        self.assertEqual(r.returncode, 0, f"stdout:\n{r.stdout}\nstderr:\n{r.stderr}")
        self.assertIn("sdl touch tests: ok", r.stdout)


if __name__ == "__main__":
    unittest.main()
