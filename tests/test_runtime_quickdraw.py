"""Deterministic headless runtime tests for QuickDraw ports, GWorlds, pictures and
seed/mask routines, compiled for both 68k and PowerPC CPU modes.

    python -m unittest discover -s tests -v
"""
import os
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

from centris.build import BuildError, find_gcc
from centris.layout import Layout
from tests.test_runtime_display import build_test

TEST_SRC = os.path.join(ROOT, "tests", "runtime_quickdraw_test.c")


class RuntimeQuickDrawTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            cls.gcc = find_gcc()
        except BuildError as e:
            raise unittest.SkipTest(str(e)) from e
        cls._tmp = tempfile.TemporaryDirectory(prefix="centris-quickdraw-test-")
        tmp = cls._tmp.name
        with open(os.path.join(tmp, "layout.h"), "w", encoding="utf-8") as f:
            f.write(Layout().c_header())
        try:
            cls.exe = {cpu: build_test(cpu, tmp, TEST_SRC) for cpu in (0, 1)}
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
        self.assertIn("quickdraw tests: ok", r.stdout)
        self.assertIn("PICT opcode 0017 has no documented size", r.stderr)

    def test_68k_quickdraw_runtime(self):
        self._run(0)

    def test_ppc_quickdraw_runtime(self):
        self._run(1)


if __name__ == "__main__":
    unittest.main()
