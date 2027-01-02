"""Whole programs through the recompiler, the compiler and the runtime: `centris new`, `survey`,
`build` and a scripted headless run, for both CPUs, with exact pictures.

    python -m unittest discover -s tests -v
"""
import contextlib
import dataclasses
import io
import os
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

import capstone

from centris import build, cli, config, package
from centris.render import read_bmp
from tests import sample_programs

SCRIPT = """wait 60
screenshot before.bmp
click 300 225
wait 30
screenshot after.bmp
key return
wait 600
screenshot still_running.bmp
quit
"""


STAGE_SCRIPT = """wait 60
hostshot playing.bmp
wait 20
dumpwindows windows.txt
preferences open
wait 20
hostshot preferences.bmp
wait 20
setting audio.volume 40
preferences close
wait 20
hostshot played_on.bmp
wait 20
quit
"""
STAGE_SIZE = (960, 640)
ACCENT = 0xC9A24B


class EndToEnd:
    """The steps for one CPU; the subclasses say which program."""

    @classmethod
    def setUpClass(cls):
        try:
            build.find_gcc()
        except build.BuildError as e:
            raise unittest.SkipTest(str(e)) from e
        tmp = tempfile.TemporaryDirectory(prefix="centris-end-to-end-")
        cls.addClassCleanup(tmp.cleanup)
        cls.dir = os.path.join(tmp.name, "sample")
        source = os.path.join(tmp.name, "sample.dsk")
        with open(source, "wb") as f:
            f.write(cls.program())
        cls.log = io.StringIO()
        with contextlib.redirect_stdout(cls.log), contextlib.redirect_stderr(cls.log):
            for command in (["new", cls.dir, "--name", "Sample", "--source", source], ["survey", cls.dir], ["build", cls.dir]):
                if cli.main(command):
                    raise AssertionError(f"centris {command[0]} failed\n{cls.log.getvalue()}")
        with open(os.path.join(cls.dir, "script.txt"), "w", encoding="utf-8") as f:
            f.write(SCRIPT)
        cls.run_result = subprocess.run(
            [config.load(cls.dir).exe_path, "--headless", "--script", "script.txt", "--screen", "640x480", "--data-dir", "data"],
            cwd=cls.dir, capture_output=True, text=True, timeout=60)

    def run_bare(self, *arguments):
        return subprocess.run([self.bare_exe, "--headless", *arguments], cwd=os.path.dirname(self.bare_exe),
                              capture_output=True, text=True, timeout=60)

    def test_a_build_without_the_original_needs_it_and_then_draws_the_same(self):
        player = os.path.join(self.dir, "player")
        os.makedirs(player)
        with open(os.path.join(self.dir, "game.toml"), encoding="utf-8") as f, \
                open(os.path.join(player, "game.toml"), "w", encoding="utf-8") as copy:
            copy.write(f.read())
        game = dataclasses.replace(config.load(self.dir), embed_original=False, work_dir=os.path.join(self.dir, "bare"))
        self.bare_exe = os.path.join(player, os.path.basename(game.exe_path))
        build.build(game, exe=self.bare_exe, quiet=True)

        original = package.original_files(game)
        package.assert_without_original(self.bare_exe, original)
        with self.assertRaisesRegex(package.PackageError, "holds"):
            package.assert_without_original(game.exe_path, original)

        refused = self.run_bare()
        self.assertEqual(refused.returncode, 4)
        self.assertIn("needs your own copy", refused.stderr)

        source = config.load(self.dir).source.archive
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(cli.main(["import-original", player, source]), 0)
        shot = os.path.join(player, "shot.bmp")
        with open(os.path.join(player, "script.txt"), "w", encoding="utf-8") as f:
            f.write("wait 60\nscreenshot shot.bmp\nquit\n")
        ran = self.run_bare("--script", "script.txt", "--screen", "640x480", "--data-dir", "data")
        self.assertEqual(ran.returncode, 0, ran.stderr[-3000:])
        self.assert_picture(shot, sample_programs.expected_rgb())

        with open(os.path.join(player, "original.dat"), "r+b") as f:
            f.seek(300)
            f.write(b"another release")
        self.assertEqual(self.run_bare().returncode, 4)

    def run_on_stage(self, exe):
        """The pictures of a 960x640 stage while playing, in Preferences and after, and the dumped window lines."""
        folder = tempfile.mkdtemp(dir=self.dir)
        with open(os.path.join(folder, "script.txt"), "w", encoding="utf-8") as f:
            f.write(STAGE_SCRIPT)
        env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy", SDL_RENDER_DRIVER="software")
        ran = subprocess.run([exe, "--stage", "960x640", "--script", "script.txt", "--data-dir", "data"],
                             cwd=folder, capture_output=True, text=True, timeout=60, env=env)
        self.assertEqual(ran.returncode, 0, ran.stderr[-3000:])
        with open(os.path.join(folder, "data", "settings.ini"), encoding="utf-8") as f:
            self.assertEqual(f.read(), "[audio]\nvolume=40\n")
        pictures = [read_bmp(os.path.join(folder, name + ".bmp")) for name in ("playing", "preferences", "played_on")]
        for picture in pictures:
            self.assertEqual((picture.width, picture.height), STAGE_SIZE)
        with open(os.path.join(folder, "windows.txt"), encoding="utf-8") as f:
            return pictures, f.read()

    @unittest.skipIf(build.WINDOWS, "the sample is built for the win32 host there")
    def test_one_window_holds_the_program_and_its_preferences(self):
        (playing, preferences, played_on), windows = self.run_on_stage(config.load(self.dir).exe_path)
        self.assertIn("content=20,50,400,300", windows)
        x, y, right, bottom = sample_programs.WINDOW
        expected, across = sample_programs.expected_rgb(), sample_programs.SCREEN[0]
        for row in range(y, bottom):
            at = (row * STAGE_SIZE[0] + x) * 3, (row * across + x) * 3
            self.assertEqual(playing.rgb[at[0]:at[0] + (right - x) * 3], expected[at[1]:at[1] + (right - x) * 3], f"row {row}")
        self.assertNotEqual(playing.rgb, preferences.rgb)
        self.assertEqual(playing.rgb, played_on.rgb)

    @unittest.skipIf(build.WINDOWS, "the sample is built for the win32 host there")
    def test_a_docked_window_moves_to_the_corner_and_the_accent_colours_preferences(self):
        game = dataclasses.replace(config.load(self.dir), controls="modern", stage="desktop", accent=ACCENT,
                                   docks=[config.Dock("Sample", "fill")], work_dir=os.path.join(self.dir, "docked"))
        exe = os.path.join(self.dir, "docked_sample")
        build.build(game, exe=exe, quiet=True)
        (_, preferences, _), windows = self.run_on_stage(exe)
        self.assertIn("content=0,20,", windows)
        pixels = [preferences.rgb[i:i + 3] for i in range(0, len(preferences.rgb), 3)]
        self.assertGreater(pixels.count(ACCENT.to_bytes(3, "big")), 1000)

    def assert_picture(self, name, expected):
        image = read_bmp(os.path.join(self.dir, name))
        self.assertEqual((image.width, image.height), sample_programs.SCREEN)
        wrong = [i // 3 for i in range(0, len(expected), 3) if image.rgb[i:i + 3] != expected[i:i + 3]]
        if wrong:
            y, x = divmod(wrong[0], image.width)
            self.fail(f"{name}: {len(wrong)} wrong pixels, the first at ({x},{y}): "
                      f"{image.rgb[wrong[0] * 3:wrong[0] * 3 + 3].hex()}, expected {expected[wrong[0] * 3:wrong[0] * 3 + 3].hex()}")

    def test_survey_finds_nothing_missing(self):
        self.assertIn(f"Sample: {self.cpu}", self.log.getvalue())
        self.assertIn("0 not implemented", self.log.getvalue())

    def test_draws_the_window(self):
        self.assert_picture("before.bmp", sample_programs.expected_rgb())

    def test_click_reaches_the_program(self):
        self.assert_picture("after.bmp", sample_programs.expected_rgb(inverted=True))

    def test_key_ends_the_program(self):
        self.assertEqual(self.run_result.returncode, 0, self.run_result.stderr[-3000:])
        self.assertFalse(os.path.exists(os.path.join(self.dir, "still_running.bmp")))


class SampleListingTest(unittest.TestCase):
    def test_68k_words_are_the_instructions_they_are_listed_as(self):
        code = sample_programs.m68k_code()
        disassembler = capstone.Cs(capstone.CS_ARCH_M68K, capstone.CS_MODE_M68K_020 | capstone.CS_MODE_BIG_ENDIAN)
        labels = {name: f"${offset:x}" for name, offset in code.labels.items()}
        for offset, text in code.listing:
            found = next(disassembler.disasm(bytes(code.out[offset:]), offset))
            self.assertEqual(f"{found.mnemonic} {found.op_str}", text.format(**labels), f"at {offset:#x}")


class M68kEndToEndTest(EndToEnd, unittest.TestCase):
    cpu = "68k"
    program = staticmethod(sample_programs.m68k_program)


class PpcEndToEndTest(EndToEnd, unittest.TestCase):
    cpu = "PowerPC"
    program = staticmethod(sample_programs.ppc_program)


class PpcFragmentTest(unittest.TestCase):
    """What the Code Fragment Manager does around main, seen in the trace of the program's calls."""

    @classmethod
    def setUpClass(cls):
        try:
            build.find_gcc()
        except build.BuildError as e:
            raise unittest.SkipTest(str(e)) from e
        tmp = tempfile.TemporaryDirectory(prefix="centris-fragment-")
        cls.addClassCleanup(tmp.cleanup)
        cls.dir = os.path.join(tmp.name, "sample")
        source = os.path.join(tmp.name, "sample.dsk")
        with open(source, "wb") as f:
            f.write(sample_programs.ppc_fragment_program())
        cls.log = io.StringIO()
        with contextlib.redirect_stdout(cls.log), contextlib.redirect_stderr(cls.log):
            for command in (["new", cls.dir, "--name", "Sample", "--source", source], ["survey", cls.dir], ["build", cls.dir]):
                if cli.main(command):
                    raise AssertionError(f"centris {command[0]} failed\n{cls.log.getvalue()}")

    def calls_until_ended_by(self, action):
        script = os.path.join(self.dir, "script.txt")
        with open(script, "w", encoding="utf-8") as f:
            f.write(f"wait 60\n{action}\nwait 600\nscreenshot still_running.bmp\nquit\n")
        ran = subprocess.run(
            [config.load(self.dir).exe_path, "--headless", "--trace-traps", "--script", "script.txt", "--data-dir", "data"],
            cwd=self.dir, capture_output=True, text=True, timeout=60)
        self.assertEqual(ran.returncode, 0, ran.stderr[-3000:])
        self.assertFalse(os.path.exists(os.path.join(self.dir, "still_running.bmp")))
        calls = re.findall(r"import \d+ (\w+)", ran.stderr)
        return [name for name in calls if name != "GetNextEvent"]

    BEFORE_THE_EVENT_LOOP = ("InitCursor", "TickCount", "TickCount", "ObscureCursor", "ShowCursor")

    def test_termination_runs_when_main_returns(self):
        self.assertEqual(self.calls_until_ended_by("key return"), [*self.BEFORE_THE_EVENT_LOOP, "Button"])

    def test_termination_runs_at_exit_to_shell(self):
        self.assertEqual(self.calls_until_ended_by("click 300 225"), [*self.BEFORE_THE_EVENT_LOOP, "ExitToShell", "Button"])

    def test_build_reports_the_words_it_leaves_out(self):
        self.assertRegex(self.log.getvalue(), r"left out 3 ranges \(72 bytes\).* at 020[0-9A-F]{3}-020[0-9A-F]{3}, ")

    def test_survey_does_not_count_absent_weak_imports_as_missing(self):
        text = self.log.getvalue()
        self.assertIn("0 not implemented", text)
        self.assertRegex(text, r"weak +NoSuchSymbol +InterfaceLib")
        self.assertRegex(text, r"weak +NoSuchCall +AbsentLib")


class PpcMemoryFragmentTest(unittest.TestCase):
    """A program that loads recompiled fragments from its resources with GetMemFragment."""

    @classmethod
    def setUpClass(cls):
        try:
            build.find_gcc()
        except build.BuildError as e:
            raise unittest.SkipTest(str(e)) from e
        tmp = tempfile.TemporaryDirectory(prefix="centris-memory-fragment-")
        cls.addClassCleanup(tmp.cleanup)
        cls.dir = os.path.join(tmp.name, "sample")
        source = os.path.join(tmp.name, "sample.dsk")
        image, cls.expected = sample_programs.ppc_fragment_loader_program()
        with open(source, "wb") as f:
            f.write(image)
        log = io.StringIO()
        with contextlib.redirect_stdout(log), contextlib.redirect_stderr(log):
            created = cli.main(["new", cls.dir, "--name", "Sample", "--source", source])
            with open(os.path.join(cls.dir, "game.toml"), "a", encoding="utf-8") as f:
                f.write(f'\n[[ppc.fragment]]\nresource = "{sample_programs.FRAGMENT_TYPE.decode()}"\n')
            if created or cli.main(["survey", cls.dir]) or cli.main(["build", cls.dir]):
                raise AssertionError(log.getvalue())
        cls.survey = log.getvalue()
        with open(os.path.join(cls.dir, "script.txt"), "w", encoding="utf-8") as f:
            f.write("wait 60\nquit\n")
        cls.ran = subprocess.run(
            [config.load(cls.dir).exe_path, "--headless", "--trace-traps", "--script", "script.txt", "--data-dir", "data"],
            cwd=cls.dir, capture_output=True, text=True, timeout=60)

    def test_results_of_loading_calling_finding_and_closing(self):
        self.assertEqual(self.ran.returncode, 0, self.ran.stderr[-3000:])
        reported = [int(value, 16) for value in re.findall(r"import \d+ BitNot lr=\w+ r3=(\w+)", self.ran.stderr)]
        self.assertEqual(reported, self.expected)

    def test_termination_runs_once_for_each_connection(self):
        calls = re.findall(r"import \d+ (\w+)", self.ran.stderr)
        self.assertEqual(calls.count("Button"), 3)
        self.assertEqual(calls[-2:], ["ExitToShell", "Button"])

    def test_the_log_names_the_missing_configuration(self):
        self.assertRegex(self.ran.stderr, r"GetMemFragment.*ppc\.fragment")

    def test_survey_includes_what_the_fragments_import(self):
        self.assertRegex(self.survey, r"weak +NoSuchSymbol")


if __name__ == "__main__":
    unittest.main()
