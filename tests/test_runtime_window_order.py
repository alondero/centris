"""Native windows are stacked in the order of the Mac window list.

On SDL's dummy display the order comes from the recorded show and raise calls, and under Xvfb from
the X server. On Windows it comes from the desktop, for both presentation backends.
"""

import os
import shutil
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

TEST_SRC = os.path.join(ROOT, "tests", "runtime_window_order_test.c")

RECORDING_HEADER = """#ifndef CENTRIS_WINDOW_ORDER_RECORDING_H
#define CENTRIS_WINDOW_ORDER_RECORDING_H
#define SDL_MAIN_HANDLED 1
#include <SDL.h>
void test_ShowWindow(SDL_Window *);
void test_RaiseWindow(SDL_Window *);
#define SDL_ShowWindow test_ShowWindow
#define SDL_RaiseWindow test_RaiseWindow
#endif
"""


class RuntimeWindowOrderTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            find_gcc()
            if not WINDOWS:
                find_sdl2()
        except BuildError as e:
            raise unittest.SkipTest(str(e)) from e
        cls._tmp = tempfile.TemporaryDirectory(prefix="centris-window-order-test-")
        cls.addClassCleanup(cls._tmp.cleanup)

    def build(self, backend):
        tmp = os.path.join(self._tmp.name, backend)
        os.makedirs(tmp, exist_ok=True)
        with open(os.path.join(tmp, "layout.h"), "w", encoding="utf-8") as f:
            f.write(Layout().c_header())
        flags = ()
        if not WINDOWS:
            header = os.path.join(tmp, "window_order_recording.h")
            with open(header, "w", encoding="utf-8") as f:
                f.write(RECORDING_HEADER)
            flags = ("-include", header)
        return build_test(0, tmp, TEST_SRC, backend=backend, extra_flags=flags)

    def run_exe(self, command, **variables):
        env = os.environ.copy()
        env.update(SDL_AUDIODRIVER="dummy", **variables)
        r = subprocess.run(command, capture_output=True, text=True, timeout=120, env=env)
        self.assertEqual(r.returncode, 0, f"stdout:\n{r.stdout}\nstderr:\n{r.stderr}")
        self.assertIn("window order tests: ok", r.stdout)

    @unittest.skipIf(WINDOWS, "the dummy display is for the POSIX host")
    def test_sdl_calls_follow_the_mac_window_list(self):
        self.run_exe([self.build("sdl2")], SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software")

    @unittest.skipIf(WINDOWS or not shutil.which("xvfb-run"), "needs Xvfb")
    def test_x_server_stacking_follows_the_mac_window_list(self):
        self.run_exe(["xvfb-run", "-a", self.build("sdl2")], SDL_VIDEODRIVER="x11", SDL_RENDER_DRIVER="software")

    @unittest.skipUnless(WINDOWS, "needs the Windows desktop")
    def test_windows_stacking_follows_the_mac_window_list(self):
        self.run_exe([self.build("win32")])

    @unittest.skipUnless(WINDOWS, "needs the Windows desktop")
    def test_windows_stacking_with_the_sdl_backend(self):
        try:
            find_sdl2()
        except BuildError as e:
            self.skipTest(str(e))
        self.run_exe([self.build("sdl2")])


if __name__ == "__main__":
    unittest.main()
