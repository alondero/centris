"""Runtime tests for programs that work close to the machine: their own sound driver, code loaded
at run time, 32-bit addressing, device palettes and changes to their own resource file."""
import os
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

from centris.build import WINDOWS, BuildError, find_gcc
from centris.layout import Layout
from tests.test_runtime_display import build_test

TEST_SRC = os.path.join(ROOT, "tests", "runtime_system_test.c")


class RuntimeSystemTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            cls.gcc = find_gcc()
        except BuildError as e:
            raise unittest.SkipTest(str(e)) from e
        cls._tmp = tempfile.TemporaryDirectory(prefix="centris-system-test-")
        tmp = cls._tmp.name
        with open(os.path.join(tmp, "layout.h"), "w", encoding="utf-8") as f:
            f.write(Layout().c_header())
        try:
            cls.exe = build_test(0, tmp, TEST_SRC)
        except BuildError as e:
            cls._tmp.cleanup()
            raise unittest.SkipTest(str(e)) from e

    @classmethod
    def tearDownClass(cls):
        if getattr(cls, "_tmp", None):
            cls._tmp.cleanup()

    def _run(self, *args, **env):
        r = subprocess.run([self.exe, *args], capture_output=True, text=True, timeout=120, cwd=self._tmp.name,
                           env={**os.environ, **env})
        self.assertEqual(r.returncode, 0, f"stdout:\n{r.stdout}\nstderr:\n{r.stderr}")
        self.assertIn("system tests: ok", r.stdout)

    def test_system_services_and_resources_kept_between_runs(self):
        self._run()
        self._run("second")

    @unittest.skipIf(WINDOWS, "waveOut cannot record to a file")
    def test_buffer_command_plays_the_samples_its_header_names(self):
        for where, first in (("play-following-samples", 1), ("play-samples-elsewhere", 151)):
            with self.subTest(where):
                recording = os.path.join(self._tmp.name, where + ".raw")
                self._run(where, SDL_AUDIODRIVER="disk", SDL_DISKAUDIOFILE=recording)
                with open(recording, "rb") as f:
                    played = f.read()
                self.assertIn(bytes(first + i % 100 for i in range(1000)), played)


if __name__ == "__main__":
    unittest.main()
