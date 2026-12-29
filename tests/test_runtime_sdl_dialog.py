"""Clicks on a window behind a dialog in real SDL windows on SDL's dummy display.

The clicks are SDL events, so this covers the SDL host only.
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

TEST_SRC = os.path.join(ROOT, "tests", "runtime_sdl_dialog_test.c")


class RuntimeSdlDialogTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if WINDOWS:
            raise unittest.SkipTest("the Win32 host has its own input")
        try:
            find_gcc()
            find_sdl2()
        except BuildError as e:
            raise unittest.SkipTest(str(e)) from e
        cls._tmp = tempfile.TemporaryDirectory(prefix="centris-sdl-dialog-test-")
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

    def test_only_a_modal_dialog_keeps_clicks_from_other_windows(self):
        env = os.environ.copy()
        env.update(SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy", SDL_RENDER_DRIVER="software")
        r = subprocess.run([self.exe], capture_output=True, text=True, timeout=120, env=env)
        self.assertEqual(r.returncode, 0, f"stdout:\n{r.stdout}\nstderr:\n{r.stderr}")
        self.assertIn("sdl dialog tests: ok", r.stdout)


if __name__ == "__main__":
    unittest.main()
