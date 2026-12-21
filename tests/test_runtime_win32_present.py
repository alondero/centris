"""Windows integration test for the legacy Win32 presentation backend.

The test redirects FillRect and StretchDIBits to recording stand-ins so it can assert that a
presented frame never clears the pixels it is about to draw, while still filling the margins around
them and all of a client that has no presentable frame.
"""

import os
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

from centris.build import WINDOWS, BuildError, find_gcc  # noqa: E402
from centris.layout import Layout  # noqa: E402
from tests.test_runtime_display import build_test  # noqa: E402

TEST_SRC = os.path.join(ROOT, "tests", "runtime_win32_present_test.c")

CAPTURE_HEADER = """#ifndef CENTRIS_WIN32_PAINT_CAPTURE_H
#define CENTRIS_WIN32_PAINT_CAPTURE_H
#include <windows.h>
int WINAPI test_FillRect(HDC, const RECT *, HBRUSH);
int WINAPI test_StretchDIBits(HDC, int, int, int, int, int, int, int, int,
                              const void *, const BITMAPINFO *, UINT, DWORD);
#define FillRect test_FillRect
#define StretchDIBits test_StretchDIBits
#endif
"""


class RuntimeWin32PresentTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not WINDOWS:
            raise unittest.SkipTest("the Win32 presentation regression is Windows-specific")
        try:
            find_gcc()
        except BuildError as e:
            raise unittest.SkipTest(str(e)) from e
        cls._tmp = tempfile.TemporaryDirectory(prefix="centris-win32-present-test-")
        tmp = cls._tmp.name
        with open(os.path.join(tmp, "layout.h"), "w", encoding="utf-8") as f:
            f.write(Layout().c_header())
        header = os.path.join(tmp, "win32_paint_capture.h")
        with open(header, "w", encoding="utf-8") as f:
            f.write(CAPTURE_HEADER)
        try:
            cls.exe = build_test(0, tmp, TEST_SRC, backend="win32", extra_flags=("-include", header))
        except BuildError as e:
            cls._tmp.cleanup()
            raise unittest.SkipTest(str(e)) from e

    @classmethod
    def tearDownClass(cls):
        if getattr(cls, "_tmp", None):
            cls._tmp.cleanup()

    def test_presentation_paints_only_background_gutters(self):
        r = subprocess.run([self.exe], capture_output=True, text=True, timeout=120)
        self.assertEqual(r.returncode, 0, f"stdout:\n{r.stdout}\nstderr:\n{r.stderr}")
        self.assertIn("win32 present tests: ok", r.stdout)


if __name__ == "__main__":
    unittest.main()
