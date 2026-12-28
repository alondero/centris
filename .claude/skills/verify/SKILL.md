---
name: verify
description: Prove that a change to this library works, beyond unit tests passing. Use before calling any change to centris/ or runtime/ done, and when a check fails and you need to see what a program draws.
---

# Verify a change

Pick the checks that could fail if the change were wrong. Replace `.venv/bin/python` with
`.venv\Scripts\python` on Windows.

| Changed | What proves it |
| --- | --- |
| Decoder or emitter (`centris/m68k`, `centris/ppc`, `cpu.h`, `ppc.h`) | `tests.test_instructions`; add the encoding to its case list if it is missing |
| Analysis, build, extraction, layout, start-up, events | `tests.test_end_to_end` |
| A Toolbox call | its `tests/runtime_*_test.c`, which runs for both CPUs; extend `tests/sample_programs.py` when the call is visible |
| Windows, menus, input or scaling on the Linux host | the windowed run below: headless pictures do not show host windows |
| Touch display (`plat_stage.inc`, `plat_touch.inc`) | `tests.test_runtime_sdl_touch`, and the windowed run below with `--touch 1600x900` |
| Android build or `plat_android.inc` | `centris android` on a sample and a start on a device or emulator; CI only builds it. Say so if you had no SDK |
| What an Android app imports (`android_import.py`, `OriginalImporter.java`, `MacContainers.java`) | `tests.test_android_import` (needs a JDK), and a first start on a device or emulator that chooses the file |
| Win32 host | only CI's Windows job; say that you could not run it |

Everything, one process per test module (about two minutes on four cores):

```sh
ls tests/test_*.py | xargs -n1 basename -s .py | xargs -P4 -I{} sh -c \
  '.venv/bin/python -m unittest tests.{} >/tmp/{}.log 2>&1 && echo "ok {}" || { echo "FAILED {}"; tail -30 /tmp/{}.log; }'
.venv/bin/python -m ruff check . && .venv/bin/python scripts/lint_comments.py && .venv/bin/python -m centris check-runtime
```

A test that never failed proves little. For a fix, see the new test fail first. For a new check, break the
code on purpose in a scratch copy, see it fail, and discard the copy.

## See a program run

The sample programs need nobody's copy of anything. Work outside the repository:

```sh
.venv/bin/python -m tests.sample_programs "$WORK"          # sample68k.dsk and sampleppc.dsk
.venv/bin/python -m centris new "$WORK/s" --name Sample --source "$WORK/sampleppc.dsk"
.venv/bin/python -m centris build "$WORK/s"
printf 'wait 60\nscreenshot shot.bmp\ndumpwindows windows.txt\nquit\n' > "$WORK/s/script.txt"
cd "$WORK/s" && ./sample --headless --script script.txt --screen 640x480 --data-dir data
xvfb-run -a -s "-screen 0 1280x1024x24" ./sample --script script.txt --data-dir data   # real SDL windows
```

`dumpwindows` describes the host windows beside the Mac ones. Script commands are in
`docs/porting-guide.md`, step 5; `--trace-traps` logs every Toolbox call. Look at the screenshot, do not
just check that it exists.

## Real programs

Unit tests and samples cannot stand in for a real program after a rendering or event change. Projects
are separate repositories with a `game.toml`; ask which to attach if none is beside this checkout. They
need the owner's original archive (`--source` or `CENTRIS_SOURCE`), which is never in the repository. Do not
script downloads from abandonware sites: check a site's `robots.txt` and terms, and ask for the file. A
project usually pins its own `centris/` submodule, so run this checkout's `python -m centris render <folder>`
and the project's tests with `PYTHONPATH` set to this checkout. Without the archive the
project's tests still end in `OK (skipped=...)`: that means not checked, so report it that way.
