"""Deterministic headless runtime tests for File Manager breadth (issue #13), compiled for both
68k and PowerPC CPU modes.

    python -m unittest discover -s tests -v
"""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TESTS = os.path.dirname(os.path.abspath(__file__))
for path in (ROOT, TESTS):
    if path not in sys.path:
        sys.path.insert(0, path)

from test_runtime_display import build_test

from centris.build import WINDOWS, BuildError, find_gcc
from centris.layout import Layout

TEST_SRC = os.path.join(ROOT, "tests", "runtime_file_test.c")
ADDRESS_SANITIZER = ("-fsanitize=address", "-fsanitize-address-use-after-scope")
HOST_FAULTS = ("-Wl,--wrap=fflush,--wrap=fclose",)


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
            cls.exe = {cpu: build_test(cpu, tmp, TEST_SRC, link_flags=HOST_FAULTS) for cpu in (0, 1)}
        except (BuildError, AssertionError) as e:
            cls._tmp.cleanup()
            raise unittest.SkipTest(str(e)) from e

    @classmethod
    def tearDownClass(cls):
        if getattr(cls, "_tmp", None):
            cls._tmp.cleanup()

    def _run(self, cpu, exe=None, **env):
        data_dir = tempfile.mkdtemp(prefix=f"centris-fs-cpu{cpu}-", dir=self._tmp.name)
        r = subprocess.run([exe or self.exe[cpu], data_dir], capture_output=True, text=True, timeout=120,
                           env={**os.environ, **env})
        self.assertEqual(r.returncode, 0, f"cpu={cpu}\nstdout:\n{r.stdout}\nstderr:\n{r.stderr}")
        self.assertIn("file tests: ok", r.stdout)
        self.assertEqual(r.stderr.count("Level has no resource fork, but its data looks like one"), 1)

    def test_68k_file_manager(self):
        self._run(0)

    def test_ppc_file_manager(self):
        self._run(1)

    @unittest.skipIf(WINDOWS, "MinGW has no AddressSanitizer")
    def test_file_manager_uses_no_invalid_memory(self):
        tmp = os.path.join(self._tmp.name, "sanitized")
        os.mkdir(tmp)
        shutil.copy(os.path.join(self._tmp.name, "layout.h"), tmp)
        exe = build_test(1, tmp, TEST_SRC, extra_flags=ADDRESS_SANITIZER,
                         link_flags=ADDRESS_SANITIZER + HOST_FAULTS)
        self._run(1, exe, ASAN_OPTIONS="detect_leaks=0")


if __name__ == "__main__":
    unittest.main()
