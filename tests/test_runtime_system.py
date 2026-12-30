"""Runtime tests for programs that work close to the machine: their own sound driver, code loaded
at run time, 32-bit addressing, device palettes and changes to their own resource file."""
import os
import struct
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

    @unittest.skipIf(WINDOWS, "waveOut cannot record to a file")
    def test_double_buffered_sound_keeps_its_channels_and_sample_size(self):
        for channels, bits in ((1, 8), (2, 8), (1, 16), (2, 16)):
            with self.subTest(channels=channels, bits=bits):
                recording = os.path.join(self._tmp.name, f"double-{channels}-{bits}.raw")
                self._run("play-double-buffer", str(channels), str(bits),
                          SDL_AUDIODRIVER="disk", SDL_DISKAUDIOFILE=recording)
                with open(recording, "rb") as f:
                    played = f.read()
                samples = [((0x90 if channel else 0x10) + buffer << 8) | frame % 251
                           for buffer in (0, 1) for frame in range(500) for channel in range(channels)]
                expected = (struct.pack(f"={len(samples)}H", *samples) if bits == 16
                            else bytes(sample & 0xFF for sample in samples))
                self.assertIn(expected, played)

    @unittest.skipIf(WINDOWS, "waveOut cannot record to a file")
    def test_sampled_sound_keeps_its_channels_sample_size_and_byte_order(self):
        cases = [("play-extended-header", str(channels), str(bits)) for channels in (1, 2) for bits in (8, 16)]
        cases += [("play-file", kind, *shape) for kind, *shape in (("plain", "1", "8"), ("plain", "2", "16"), ("NONE", "2", "8"),
                                                                 ("twos", "1", "16"), ("sowt", "2", "16"))]
        for case in cases:
            with self.subTest(case):
                recording = os.path.join(self._tmp.name, "-".join(case) + ".raw")
                self._run(*case, SDL_AUDIODRIVER="disk", SDL_DISKAUDIOFILE=recording)
                with open(recording, "rb") as f:
                    played = f.read()
                channels, bits = int(case[-2]), int(case[-1])
                samples = [(0x90 if channel else 0x10) << 8 | frame % 251 for frame in range(1000) for channel in range(channels)]
                expected = (struct.pack(f"={len(samples)}H", *samples) if bits == 16
                            else bytes(sample & 0xFF for sample in samples))
                self.assertIn(expected, played)


if __name__ == "__main__":
    unittest.main()
