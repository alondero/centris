"""`centris new`: start a game project.

Creates the folder with a commented game.toml, a game.local.toml pointing at the user's copy of
the game (kept out of version control), a smoke-test script and a test file. With --source the
archive is opened so the application name and CPU can be filled in.
"""
import os
import re

from .formats import archive

GAME_TOML = '''# {name}. Build with:  python -m centris build {dir}
[game]
name = "{name}"
exe = "{exe}"                  # {exe} (or {exe}.exe on Windows) is written next to this file
data_dir = "{data_dir}"        # saves and preferences live here, next to the executable
default_save = "{name}.save"

[source]
# Your own copy of the original game: a StuffIt/Compact Pro archive, a disk image or a MacBinary
# file. It is not committed; set the real path in game.local.toml or pass --source to the build.
archive = "{archive}"
{app_line}
# Optional release fingerprints: hash build/app.rsrc (and build/app.data when present) after a
# build, then uncomment and commit the values to reject other releases or a corrupted cache.
# rsrc_sha256 = "64 hexadecimal characters"
# data_sha256 = "64 hexadecimal characters"

# Documents the game opens at run time are copied into the data folder:
# [[source.files]]
# from = "Levels:*"
# to = "Levels"

[runtime]
scale = 2                      # screen pixels per Mac pixel; 0 fits the desktop and keeps the player's choice
controls = "classic"           # "classic" System 7 look, or "modern" flat desktop-style controls
backend = "auto"               # auto: win32 on Windows, sdl2 on Linux
# null_event_ms = 33          # for games that count passes of their event loop to keep time
# screen_depth = 8             # for games that insist on a 256-colour screen
# stage = "desktop"           # one window for the whole Mac screen instead of a native window for each
# enhancements_menu = true     # a menu with Preferences
# screen = "640x480"           # fixed Mac screen size; default fills the desktop work area
# hooks = ["hooks.c"]          # C code for what the generic runtime cannot know about this game
# init = "{ident}_init"        # function in hooks.c, run once at startup

# Byte patches to the original code, guarded by the bytes expected there:
# [[{cpu}.patch]]
# address = 0x20000
# expect = "4e75"
# replace = "4e71"
# comment = "why"
'''

TEST_PY = '''"""{name}: recompiler checks and scripted runs of the real game."""
import os
import unittest

from centris.testing import Harness, {checks}, pixel_counts

H = Harness(__file__)


class RecompilerTest({checks}, unittest.TestCase):
    H = H


class GameTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        H.build()

    def test_starts_and_draws(self):
        shot = H.out("smoke.bmp")
        if os.path.exists(shot):
            os.remove(shot)
        r = H.run_game(os.path.join(H.scripts, "smoke.txt"))
        self.assertEqual(r.returncode, 0, r.stderr[-3000:])
        self.assertGreater(len(pixel_counts(shot)), 1, "the screen is blank")


if __name__ == "__main__":
    unittest.main()
'''

SMOKE = "wait 300\nscreenshot build/smoke.bmp\nquit\n"


def _display_path(directory):
    """The folder as the user would type it: relative when it is under the current folder."""
    try:
        rel = os.path.relpath(directory)
    except ValueError:
        rel = directory
    return (directory if rel.startswith("..") else rel).replace("\\", "/")


def create(directory, name, source=None, app=None):
    directory = os.path.abspath(directory)
    toml_path = os.path.join(directory, "game.toml")
    if os.path.exists(toml_path):
        raise LookupError(f"{toml_path} already exists")
    ident = re.sub(r"[^a-z0-9]+", "_", name.lower()).strip("_") or "game"
    exe = ident.replace("_", "")
    cpu = "m68k"
    archive_name = "original.sit"
    app_line = '# app = "Folder:Application"   # needed only when the source holds several applications'
    if source:
        archive_name = os.path.basename(source)
        files = archive.unpack(source)
        found = archive.find_app(files, app)
        cpu = found.kind or "m68k"
        app_line = f'app = "{found.path}"'
    os.makedirs(os.path.join(directory, "tests", "scripts"), exist_ok=True)

    def write(rel, text):
        with open(os.path.join(directory, rel), "w", encoding="utf-8", newline="\n") as f:
            f.write(text)

    write("game.toml", GAME_TOML.format(name=name, dir=_display_path(directory), exe=exe,
                                        data_dir=re.sub(r"[^A-Za-z0-9]+", "", name) + "Data", archive=archive_name,
                                        app_line=app_line, ident=ident, cpu=cpu))
    if source:
        write("game.local.toml", f'[source]\narchive = "{os.path.abspath(source).replace(chr(92), "/")}"\n')
    write(os.path.join("tests", "scripts", "smoke.txt"), SMOKE)
    write(os.path.join("tests", "test_game.py"),
          TEST_PY.format(name=name, checks="PpcRecompilerChecks" if cpu == "ppc" else "M68kRecompilerChecks"))
    return toml_path
