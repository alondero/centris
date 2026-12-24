"""Deterministic headless runtime tests for modeless dialog event dispatch, compiled for both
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

TEST_SRC = os.path.join(ROOT, "tests", "runtime_dialog_test.c")


class RuntimeDialogTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            cls.gcc = find_gcc()
        except BuildError as e:
            raise unittest.SkipTest(str(e)) from e
        cls._tmp = tempfile.TemporaryDirectory(prefix="centris-dialog-test-")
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
        script = os.path.join(self._tmp.name, f"dialog-input-cpu{cpu}.txt")
        r = subprocess.run([self.exe[cpu], script], capture_output=True, text=True, timeout=120)
        self.assertEqual(r.returncode, 0, f"cpu={cpu}\nstdout:\n{r.stdout}\nstderr:\n{r.stderr}")
        self.assertIn("dialog tests: ok", r.stdout)

    def test_script_from_standard_input(self):
        # The first run writes the script; the second reads the same commands from a pipe.
        script = os.path.join(self._tmp.name, "dialog-input-live.txt")
        subprocess.run([self.exe[0], script], capture_output=True, timeout=120)
        with open(script, "rb") as f:
            commands = f.read()
        r = subprocess.run([self.exe[0], script, "-"], input=commands, capture_output=True, timeout=120)
        self.assertEqual(r.returncode, 0, r.stderr.decode(errors="replace"))
        self.assertIn(b"dialog tests: ok", r.stdout)

    def test_68k_dialog_select_input(self):
        self._run(0)

    def test_ppc_dialog_select_input(self):
        self._run(1)


if __name__ == "__main__":
    unittest.main()
