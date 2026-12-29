"""The smaller Toolbox and OS calls, compiled for both 68k and PowerPC CPU modes."""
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

TEST_SRC = os.path.join(ROOT, "tests", "runtime_toolbox_test.c")


class RuntimeToolboxTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            find_gcc()
        except BuildError as e:
            raise unittest.SkipTest(str(e)) from e
        cls._tmp = tempfile.TemporaryDirectory(prefix="centris-toolbox-test-")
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
        with tempfile.TemporaryDirectory(dir=self._tmp.name) as work:
            r = subprocess.run([self.exe[cpu], work], capture_output=True, text=True, timeout=120)
        self.assertEqual(r.returncode, 0, f"cpu={cpu}\nstdout:\n{r.stdout}\nstderr:\n{r.stderr}")
        self.assertIn("toolbox tests: ok", r.stdout)

    def test_68k_toolbox_calls(self):
        self._run(0)

    def test_ppc_toolbox_calls(self):
        self._run(1)


if __name__ == "__main__":
    unittest.main()
