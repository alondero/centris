"""`centris package`: a build other people can complete with their own copy of the original game.

The archive holds the recompiled executable, without the original's resources, data or documents, and
the importer that reads those from the player's copy. Before packing, the result is searched for bytes
of the original, then completed and run like a player would, and compared with the ordinary build.
"""
import dataclasses
import itertools
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import zipfile

from . import build, extract, import_original
from .gen import ORIGINAL_BIN

WINDOWS = os.name == "nt"
IMPORTER = "import-original" + (".exe" if WINDOWS else "")
LEAK_BLOCK = 256
LEAK_MIN_DISTINCT = 32
PICTURE_SCRIPT = "wait 300\nscreenshot {}\nquit\n"
LICENCES = os.path.join(build.ROOT, "LICENSE")

README = """{name} {version}

This is a native build of the Macintosh program, without the original's pictures, sounds, text and other
data. You need your own copy of the original: {original}

1. Put {original} in this folder, still packed.
2. Start {exe}. The first start reads your copy, which can take a minute.
{notes}
To use a copy that is somewhere else, give its path to {importer}.
Saves and preferences are in {data}.
Options: --scale N (screen pixels per Mac pixel), --data-dir DIR. The Command key is Ctrl.
"""
WINDOWS_NOTES = """
If your copy is a StuffIt archive, the first start downloads The Unarchiver to open it.
"""
LINUX_NOTES = """
Needs SDL 2, FreeType, fontconfig, unar, and zenity or kdialog for the Open and Save dialogs. On Debian and Ubuntu:
    sudo apt-get install libsdl2-2.0-0 libfreetype6 fontconfig unar zenity
"""


class PackageError(Exception):
    pass


def counts_evenly(block):
    """Whether block is a table of 16-bit numbers with a constant step, which unrelated programs share."""
    numbers = [int.from_bytes(block[i:i + 2], "big") for i in range(0, len(block), 2)]
    return len({(b - a) & 0xFFFF for a, b in itertools.pairwise(numbers)}) == 1


def telling_blocks(data):
    """Blocks of data varied enough that finding one elsewhere means it was copied."""
    for i in range(0, len(data) - LEAK_BLOCK + 1, LEAK_BLOCK):
        block = data[i:i + LEAK_BLOCK]
        if len(set(block)) >= LEAK_MIN_DISTINCT and not counts_evenly(block):
            yield block


def assert_without_original(executable, originals):
    with open(executable, "rb") as f:
        built = f.read()
    for path in originals:
        with open(path, "rb") as f:
            leaks = sum(block in built for block in telling_blocks(f.read()))
        if leaks:
            raise PackageError(f"{executable} holds {leaks} block(s) of {os.path.basename(path)}")


def original_files(game):
    found = [os.path.join(game.build_dir, "gen", ORIGINAL_BIN)]
    for folder, _, names in os.walk(os.path.join(game.build_dir, "files")):
        found += [os.path.join(folder, name) for name in names]
    return found


def build_importer(stage, work):
    script = os.path.abspath(import_original.__file__)
    r = subprocess.run([sys.executable, "-m", "PyInstaller", "--onefile", "--console", "--noconfirm", "--log-level", "WARN",
                        "--name", "import-original", "--paths", build.ROOT, "--distpath", stage, "--workpath", work,
                        "--specpath", work, script], capture_output=True, text=True)
    if r.returncode:
        raise PackageError(f"building the importer failed (pip install pyinstaller):\n{r.stdout}{r.stderr}")


def picture(exe, folder, data_dir):
    shot = os.path.join(folder, "shot.bmp")
    script = os.path.join(folder, "script.txt")
    with open(script, "w", encoding="utf-8") as f:
        f.write(PICTURE_SCRIPT.format(shot))
    r = subprocess.run([exe, "--headless", "--script", script, "--screen", "640x480", "--data-dir", data_dir],
                       cwd=folder, capture_output=True, text=True, errors="replace", timeout=300)
    if r.returncode or not os.path.exists(shot):
        raise PackageError(f"{exe} did not run (exit code {r.returncode}):\n{r.stderr[-3000:]}")
    with open(shot, "rb") as f:
        return f.read()


def assert_plays_like(game, ordinary_exe, stage, source):
    with tempfile.TemporaryDirectory(prefix="centris-package-") as tmp:
        player, reference = os.path.join(tmp, "player"), os.path.join(tmp, "reference")
        shutil.copytree(stage, player)
        os.makedirs(reference)
        exe = os.path.join(player, os.path.basename(ordinary_exe))
        r = subprocess.run([exe, "--headless"], capture_output=True, text=True, errors="replace", timeout=60)
        if r.returncode != 4 or "your own copy" not in r.stderr:
            raise PackageError(f"without the original, {exe} should ask for it (exit code {r.returncode}):\n{r.stderr}")
        r = subprocess.run([os.path.join(player, IMPORTER), source], capture_output=True, text=True, errors="replace",
                           stdin=subprocess.DEVNULL, timeout=600)
        if r.returncode:
            raise PackageError(f"importing the original failed:\n{r.stdout}{r.stderr}")
        data = os.path.join(reference, game.data_dir)
        extract.copy_data_files(game, data)
        if picture(exe, player, os.path.join(player, game.data_dir)) != picture(ordinary_exe, reference, data):
            raise PackageError("the completed package does not draw what the ordinary build draws")


def archive(stage, out):
    folder = os.path.basename(stage)
    if WINDOWS:
        with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
            for base, _, names in os.walk(stage):
                for name in sorted(names):
                    path = os.path.join(base, name)
                    z.write(path, os.path.join(folder, os.path.relpath(path, stage)))
    else:
        with tarfile.open(out, "w:gz") as t:
            t.add(stage, folder)
    return out


def package(game, version, source=None):
    if not re.fullmatch(r"v\d+\.\d+\.\d+", version):
        raise PackageError("the version must look like v1.0.0")
    source = extract.resolve_source(game, source)
    ordinary_exe = build.build(game, source=source)
    name = f"{game.exe}-{version}-{'windows' if WINDOWS else 'linux'}-x64"
    stage = os.path.join(game.dir, "dist", name)
    shutil.rmtree(stage, ignore_errors=True)
    os.makedirs(stage)

    bare = dataclasses.replace(game, embed_original=False, work_dir=os.path.join(game.build_dir, "package"))
    exe = build.build(bare, source=source, exe=os.path.join(stage, os.path.basename(ordinary_exe)))
    assert_without_original(exe, original_files(bare))
    build_importer(stage, os.path.join(bare.build_dir, "importer"))

    for path in ["game.toml", game.source.extract, *(m.file for m in game.m68k.modules)]:
        if path:
            target = os.path.join(stage, os.path.relpath(game.path(path), game.dir))
            os.makedirs(os.path.dirname(target), exist_ok=True)
            shutil.copyfile(game.path(path), target)
    for path, target in ((game.path("LICENSE"), "LICENSE.txt"), (LICENCES, "LICENSE-Centris.txt")):
        if os.path.exists(path):
            shutil.copyfile(path, os.path.join(stage, target))
    with open(os.path.join(stage, "README.txt"), "w", encoding="utf-8", newline="\r\n" if WINDOWS else "\n") as f:
        f.write(README.format(name=game.name, version=version, original=os.path.basename(game.source.archive or source),
                              exe=os.path.basename(exe), importer=IMPORTER, data=game.data_dir,
                              notes=WINDOWS_NOTES if WINDOWS else LINUX_NOTES))
    assert_plays_like(game, ordinary_exe, stage, source)
    return archive(stage, stage + (".zip" if WINDOWS else ".tar.gz"))
