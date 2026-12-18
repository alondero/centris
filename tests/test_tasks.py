"""Behavioral tests for the runtime's deferred task pump.

The harness is C because the public seam is the runtime ABI used by both processor modes: the
68k traps manipulate registers, while the PowerPC imports manipulate ppc.r[]. It contains no game
code or game-specific behavior.
"""
import os
import subprocess
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

from centris.build import find_gcc  # noqa: E402
from centris.layout import Layout  # noqa: E402


class RuntimeTasksTest(unittest.TestCase):
    def compile_harness(self, tmp, cpu):
        with open(os.path.join(tmp, "layout.h"), "w", encoding="utf-8") as f:
            f.write(Layout().c_header())
        exe = os.path.join(tmp, f"tasks_cpu{cpu}.exe")
        cmd = [
            find_gcc(),
            "-std=gnu11",
            "-Wall",
            "-Wextra",
            "-Wno-unused-parameter",
            "-Wno-missing-field-initializers",
            "-Wno-sign-compare",
            "-Wno-format-truncation",
            "-Werror",
            "-I", os.path.join(ROOT, "runtime"),
            "-I", tmp,
            f"-DRT_CPU_PPC={cpu}",
            os.path.join(ROOT, "tests", "runtime_tasks_harness.c"),
            os.path.join(ROOT, "runtime", "tasks.c"),
            os.path.join(ROOT, "runtime", "event.c"),
            "-o", exe,
        ]
        built = subprocess.run(cmd, capture_output=True, text=True)
        self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
        return exe

    def run_harness(self, cpu):
        with tempfile.TemporaryDirectory() as tmp:
            exe = self.compile_harness(tmp, cpu)
            ran = subprocess.run([exe], capture_output=True, text=True)
        self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
        self.assertIn("ok", ran.stdout)

    def test_deferred_task_pump_68k(self):
        self.run_harness(0)

    def test_deferred_task_pump_powerpc(self):
        self.run_harness(1)


if __name__ == "__main__":
    unittest.main()
