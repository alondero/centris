"""Complete a package with the player's own copy of the original game.

`centris package` leaves every byte of the original out of the executable. This reads them from the
player's copy and writes original.dat, which the executable loads, and the documents the game opens.
A package carries it as the program `import-original`, which the game starts when it needs it.
"""
import dataclasses
import os
import shutil
import sys
import tempfile

from centris import build, config, extract
from centris.gen import ORIGINAL_BIN

ORIGINAL_DAT = "original.dat"


def import_original(folder, source=None):
    game = config.load(folder)
    source = extract.resolve_source(game, os.path.abspath(source) if source else None)
    print(f"Reading {source} ...", flush=True)
    with tempfile.TemporaryDirectory(prefix="centris-import-") as work:
        game = dataclasses.replace(game, work_dir=work, embed_original=False)
        build.generate(game, source)
        extract.copy_data_files(game, os.path.join(game.dir, game.data_dir))
        target = os.path.join(game.dir, ORIGINAL_DAT)
        shutil.copyfile(os.path.join(work, "gen", ORIGINAL_BIN), target + ".new")
        os.replace(target + ".new", target)
    print(f"{game.name} is ready to play.")


def ask_for_source(folder):
    """The path the player types or drags into the console, or None to use the name in game.toml."""
    game = config.load(folder)
    if os.path.exists(game.path(game.source.archive or "")) and game.source.archive:
        return None
    print(f"{game.name} needs your own copy of the original game, {game.source.archive}.")
    if not sys.stdin or not sys.stdin.isatty():
        return None
    return input("Drag the file into this window and press Enter: ").strip().strip("\"'") or None


def main():
    folder = os.path.dirname(os.path.abspath(sys.executable))
    try:
        import_original(folder, sys.argv[1] if len(sys.argv) > 1 else ask_for_source(folder))
    except Exception as e:
        print(f"error: {e}", file=sys.stderr)
        if sys.stdin and sys.stdin.isatty():
            input("Press Enter to close this window.")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
