"""Deterministic headless runtime tests for File Manager breadth (issue #13), compiled for both
68k and PowerPC CPU modes.

    python -m unittest discover -s tests -v
"""
import os
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TESTS = os.path.dirname(os.path.abspath(__file__))
for path in (ROOT, TESTS):
    if path not in sys.path:
        sys.path.insert(0, path)

from test_runtime_display import build_test  # noqa: E402

from centris.build import BuildError, find_gcc  # noqa: E402
from centris.layout import Layout  # noqa: E402

TEST_SRC = os.path.join(ROOT, "tests", "runtime_file_test.c")


class RuntimeFileManagerTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            find_gcc()
        except BuildError as e:
            raise unittest.SkipTest(str(e)) from e
        cls._tmp = tempfile.TemporaryDirectory(prefix="centris-file-test-")
        tmp = cls._tmp.name
        with open(os.path.join(tmp, "layout.h"), "w", encoding="utf-8") as f:
            f.write(Layout().c_header())
        try:
            cls.exe = {cpu: build_test(cpu, tmp, TEST_SRC) for cpu in (0, 1)}
        except (BuildError, AssertionError) as e:
            cls._tmp.cleanup()
            raise unittest.SkipTest(str(e)) from e

    @classmethod
    def tearDownClass(cls):
        if getattr(cls, "_tmp", None):
            cls._tmp.cleanup()

    def _run(self, cpu):
        data_dir = tempfile.mkdtemp(prefix=f"centris-fs-cpu{cpu}-", dir=self._tmp.name)
        r = subprocess.run([self.exe[cpu], data_dir], capture_output=True, text=True, timeout=120)
        self.assertEqual(r.returncode, 0, f"cpu={cpu}\nstdout:\n{r.stdout}\nstderr:\n{r.stderr}")
        self.assertIn("file tests: ok", r.stdout)

    def test_68k_file_manager(self):
        self._run(0)

    def test_ppc_file_manager(self):
        self._run(1)


if __name__ == "__main__":
    unittest.main()
