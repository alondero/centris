"""What a PowerPC program's initialisation routine is given, and what its error does to the launch."""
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

TEST_SRC = os.path.join(ROOT, "tests", "runtime_fragment_test.c")
POWERPC = 1


class RuntimeFragmentTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            find_gcc()
        except BuildError as e:
            raise unittest.SkipTest(str(e)) from e
        tmp = tempfile.TemporaryDirectory(prefix="centris-fragment-test-")
        cls.addClassCleanup(tmp.cleanup)
        with open(os.path.join(tmp.name, "layout.h"), "w", encoding="utf-8") as f:
            f.write(Layout().c_header())
        cls.exe = build_test(POWERPC, tmp.name, TEST_SRC)

    def run_program(self, *arguments):
        return subprocess.run([self.exe, *arguments], capture_output=True, text=True, timeout=120)

    def test_the_init_block_names_the_programs_file(self):
        ran = self.run_program()
        self.assertEqual(ran.returncode, 0, ran.stderr)
        self.assertIn("fragment tests: ok", ran.stdout)

    def test_an_error_of_the_initialisation_routine_stops_the_launch(self):
        ran = self.run_program("fail")
        self.assertEqual(ran.returncode, 3, ran.stderr)
        self.assertIn("initialisation routine failed with error -43", ran.stderr)
        self.assertNotIn("fragment tests: ok", ran.stdout)


if __name__ == "__main__":
    unittest.main()
