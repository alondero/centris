"""Windows integration test for SDL renderer readback after a native resize.

The OpenGL renderer is forced because it exposes SDL's undefined readback after presentation
deterministically instead of depending on the default renderer's buffer reuse.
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

TEST_SRC = os.path.join(ROOT, "tests", "runtime_sdl_resize_test.c")


class RuntimeSdlResizeTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not WINDOWS:
            raise unittest.SkipTest("the Win32 SDL resize regression is Windows-specific")
        try:
            find_gcc()
            find_sdl2()
        except BuildError as e:
            raise unittest.SkipTest(str(e)) from e
        cls._tmp = tempfile.TemporaryDirectory(prefix="centris-sdl-resize-test-")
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

    def test_resized_window_gutter_reads_back_desktop_neutral_colour(self):
        env = os.environ.copy()
        env["SDL_RENDER_DRIVER"] = "opengl"
        r = subprocess.run([self.exe], capture_output=True, text=True, timeout=120, env=env)
        self.assertEqual(r.returncode, 0, f"stdout:\n{r.stdout}\nstderr:\n{r.stderr}")
        self.assertIn("sdl resize tests: ok", r.stdout)


if __name__ == "__main__":
    unittest.main()
