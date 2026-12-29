"""Runtime tests for the traps that choose a call by a selector: the calls that programs commonly make,
the errors for calls that are not available, and the message for selectors that cannot be answered."""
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

TEST_SRC = os.path.join(ROOT, "tests", "runtime_dispatch_test.c")

UNANSWERABLE_SELECTORS = (
    ("A823", "", "7E"), ("A83D", "W", "7E"), ("A854", "", "7E"), ("A88F", "W", "7E"), ("A9E7", "W", "7E"),
    ("A9E8", "W", "0"), ("A9E9", "W", "7E"), ("A9EA", "W", "7E"), ("A9EB", "W", "1D"), ("A9ED", "W", "7E"),
    ("A9EE", "W", "7E"), ("AA52", "", "7E"), ("AAA2", "", "7E"), ("AB1D", "", "4007E"),
)


class RuntimeDispatchTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            cls.gcc = find_gcc()
        except BuildError as e:
            raise unittest.SkipTest(str(e)) from e
        cls._tmp = tempfile.TemporaryDirectory(prefix="centris-dispatch-test-")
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

    def run_exe(self, cpu, *args):
        with tempfile.TemporaryDirectory() as work:
            return subprocess.run([self.exe[cpu], work, *args], cwd=work, capture_output=True, text=True, timeout=120)

    def check_cpu(self, cpu):
        r = self.run_exe(cpu)
        self.assertEqual(r.returncode, 0, f"cpu={cpu}\nstdout:\n{r.stdout}\nstderr:\n{r.stderr}")
        self.assertIn("dispatch tests: ok", r.stdout)

    def test_68k_mode(self):
        self.check_cpu(0)

    def test_powerpc_mode(self):
        self.check_cpu(1)

    def test_selectors_that_cannot_be_answered_stop_with_a_reason(self):
        for trap, signature, selector in UNANSWERABLE_SELECTORS:
            with self.subTest(trap=trap):
                r = self.run_exe(0, trap, signature, selector)
                self.assertNotEqual(r.returncode, 0)
                self.assertRegex(r.stderr, "is not known|no documented calls|does not exist")


if __name__ == "__main__":
    unittest.main()
