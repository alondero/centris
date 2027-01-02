# Porting a new game

A game project is a folder of its own, separate from this library, with a `game.toml`, optional
C hooks and its own tests. It builds against a checkout of Centris. The loop is: **inspect →
new → survey → build → run with a script → fix what is missing → repeat**.

The commands below assume this library is checked out at `D:\src\centris` and the new project
sits beside it at `D:\src\crystalquest`. Adjust the paths to suit. On Linux, use `.venv/bin/python`
(or `python3`) and POSIX paths instead; on Linux the build needs gcc/clang, `pkg-config`, SDL2 and
FreeType development files and `unar` for StuffIt extraction; the executable has no `.exe` suffix.

## 1. Look inside your copy

```powershell
.venv\Scripts\python -m centris inspect D:\mac\CrystalQuest.sit
```

This lists every file with its type and fork sizes and names the recompilable applications:
`68k CODE resources` or `PowerPC PEF`. Note the path of the application and of any data files
the game ships with (levels, maps, sounds in separate files).

## 2. Create the project

```powershell
.venv\Scripts\python -m centris new D:\src\crystalquest --name "Crystal Quest" --source D:\mac\CrystalQuest.sit
```

You get:

```
crystalquest/
  game.toml             settings, with the application path filled in
  game.local.toml       the path of your copy (keep it out of version control)
  tests/test_game.py    recompiler checks + a smoke test
  tests/scripts/smoke.txt
```

Add `[[source.files]]` entries for the data files you noted. See the [game.toml reference](game-toml.md).

Put `game.local.toml` and the built files in `.gitignore`. Never commit the original game or
anything extracted from it.

## 3. Survey

```powershell
.venv\Scripts\python -m centris survey D:\src\crystalquest
```

This recompiles nothing; it reads the code and reports which Toolbox calls the game uses and
which of them the runtime does not implement. A short `MISSING` list is the amount of runtime work
ahead. An empty one means the game will at least link and start. A `weak` line is a PowerPC import that
the program itself says may be absent: it finds a null address there and goes without the call.

Two further lists point at trouble that otherwise shows up only while playing: calls whose handler
exists but does nothing, and computed jumps the 68k analysis cannot follow, which stop the game when
reached.

## 4. Build and run

```powershell
.venv\Scripts\python -m centris build D:\src\crystalquest
D:\src\crystalquest\crystalquest.exe --headless --script D:\src\crystalquest\tests\scripts\smoke.txt
```

Recompiler errors at this stage are about code it could not follow:

| Message | What to do |
| --- | --- |
| `the program continued at …, which was not recompiled` at run time | A computed jump the analysis could not follow; `centris survey` lists them. Extend the jump-table recognition in `centris/m68k/analyze.py`, or add the address to `[m68k] extra_entries` |
| `call to unknown code address` at run time | A function reached only through a pointer. Add its address to `[m68k] extra_entries` |
| `call to unknown code address …, offset … of a …-byte memory block` | Code the program loaded or unpacked into the heap itself, such as a sound driver. The run saved the block; keep that file in the project and name it, with the offset as an entry, in a `[[m68k.module]]` (or name the resource type if the code is a plain resource) |
| Animation, messages or a demo race in a window but not in scripts | The program counts passes of its event loop. Set `[runtime] null_event_ms` |
| Pictures appear at the top left of the screen and the window stays blank | The program writes to the screen itself and expects a compact Mac's. Set `[runtime] screen = "512x342"` |
| 68k: the code after a `switch` runs wild | A compiler `switch` helper followed by an inline table. Add it to `[m68k.switch_helpers]` |
| PowerPC: `cannot resolve switch at …` | A jump-table shape the analysis does not know yet; extend `_analyse_switches` in `centris/ppc/analyze.py` |
| `GetMemFragment: no recompiled fragment matches …` in the log | The program loads a PowerPC code fragment itself. Name the resource type in a `[[ppc.fragment]]`. A container that the program unpacks or changes first is not supported |
| `unimplemented toolbox trap A9xx (Name)` / `unimplemented import Name` | Implement it (step 6) |
| `no emitter for op …` | An instruction the recompiler has not met yet. Add it to `decode.py` and `emit.py` of that CPU; the decoder tests compare against capstone |

## 5. Drive it with scripts

A script is a text file, one command per line. Times are in ticks (1/60 s) of the game's clock.

| Command | Effect |
| --- | --- |
| `wait N` | let the game run for N ticks |
| `click X Y` | mouse click at Mac screen coordinates |
| `mousedown X Y`, `mousemove X Y`, `mouseup` | a drag |
| `type text` | type characters |
| `key NAME`, `keydown NAME`, `keyup NAME` | a key: a character or `return`, `escape`, `space`, `tab`, `left`, `right`, `up`, `down`, … |
| `keydown option`, `keyup option` | hold or release `command`, `shift`, `option`, `control` or `capslock` for the clicks and keys that follow |
| `cmd C` | Command-key shortcut |
| `menu MENUID ITEM` | choose a menu item by the game's own menu id and item number |
| `screenshot FILE.bmp` | save the Mac screen |
| `dumpwindows FILE.txt` | describe the native and Mac windows (windowed runs) |
| `hostshot FILE.bmp` | save what the SDL host's window really shows, with frames, menus and Preferences (windowed runs) |
| `preferences open`, `preferences close` | open or close Preferences (windowed runs) |
| `setting KEY VALUE` | change a setting, for example `setting audio.volume 40` |
| `answer N` | press button N of the question on the stage, waiting for one to appear (windowed runs) |
| `hostmove X Y`, `hostclick X Y` | move or click the host's pointer, in pixels of the stage (windowed runs) |
| `hostkey NAME` | press a key in the host's window, for example `F11` or `Escape` (windowed runs) |
| `dumpmenus FILE.txt` | list the menu bar: every menu id, item number, title, state and key, for the `menu` command (works headless) |
| `waitpixel X Y RRGGBB [TIMEOUT]`, `waitdialog W H [TIMEOUT]` | wait for something to appear |
| `pace MICROSECONDS` | virtual time one Toolbox call takes in a headless run (default 1000); lower it, to 20 for example, when a program makes thousands of calls a frame and lags behind its events |
| `watchpixel X Y`, `watchpixel off` | log every system call that changes this screen pixel, and whether it drew it or only changed its colour table entry |
| `trace N` | switch the trap trace on (1) or off (0) from here |
| `tap X Y` | a finger taps at Mac screen coordinates (this and the next two need `--touch` or Android) |
| `finger down ID X Y`, `finger move ID X Y`, `finger up ID X Y` | one finger of a gesture |
| `padkey NAME`, `padkeydown NAME`, `padkeyup NAME` | an on-screen key: `keyboard`, `pointer`, `more`, `command`, `option`, `shift`, `escape`, `tab`, `return`, `space`, `up`, `down`, `left`, `right` |
| `quit` | end the run |

In `--headless` mode time is virtual and fully deterministic, so the same script always produces
the same screenshot. Use that: the project's `tests/test_game.py` takes screenshots and checks
colours, regions or whole-image hashes through the helpers in `centris/testing.py`.

`--trace-traps` logs every Toolbox call the game makes, which is the main debugging tool: the
last lines before a wrong picture or a `FATAL` say what the game was trying to do.

### Golden screenshot scenes

For visual regressions there is a lighter-weight suite than `test_game.py`: one script per scene
under `tests/render/`, run by

```powershell
.venv\Scripts\python -m centris render D:\src\crystalquest
```

A scene script is an ordinary headless script, except that `{out}` expands to the scene's output
folder `build/render/<scene>`:

```
wait 1200
cmd n
wait 600
screenshot {out}/game.bmp
quit
```

`centris render` builds the project incrementally against this Centris checkout, runs every
`tests/render/*.txt` script in its own fresh data folder, and converts each BMP it writes to
`tests/render/golden/<scene>/<name>.png`. It compares each screenshot with that golden image. On a
mismatch it reports the changed-pixel count, bounding box and first differing pixel, and writes
`build/render/<scene>/<name>.diff.png` with the differences highlighted. A scene takes about a
second once the project is built.

| Option | Effect |
| --- | --- |
| `--update` | replace the goldens with the screenshots just produced |
| `--only SCENE` | run one scene (repeatable) |
| `--no-build` | use the existing executable |
| `--platform` | with `--update`, save goldens as `<name>.<platform>.png`; the runner prefers them over shared goldens |
| `--skip-missing` | skip projects whose original game archive is not available |
| `--source PATH` | supply the original archive for a single project |

Several project folders can be passed in one command. The command exits non-zero if any scene
fails.

Comparisons are exact by default. Host-rasterised system fonts can differ between Windows and
Linux, so ignore those rectangles in an optional `tests/render.toml`:

```toml
[defaults]
tolerance = 0                  # allowed differing pixels outside ignored rectangles
max_delta = 0                  # per-channel difference treated as identical (0 = exact)

[scenes.options]
ignore = [[0, 0, 640, 20]]     # [left, top, right, bottom] in Mac screen coordinates
tolerance = 40
max_delta = 2
timeout = 60
extra_args = ["--screen", "640x480"]
```

Prefer scenes that use the game's own bitmap fonts (or mask only the system text), so the exact
comparison stays strict everywhere. Commit the scene scripts and golden PNGs with the project;
never commit the original game.

**A regression corpus.** Because this repository is generic, programs, their scenes and their
goldens live outside it. A useful corpus is small and chosen for coverage rather than size: start
with the projects already being ported (at least one 68k and one PowerPC title), then add a handful
of small freeware or shareware applications covering 1-bit QuickDraw, indexed 4/8-bit palettes,
16/32-bit colour, PICT/QuickDraw pictures, bitmap and system fonts, windows, menus, dialogs and
controls. Put each added application in its own Centris project folder, keep its original archive
in a local, git-ignored source folder (acquired by the user; do not redistribute originals), and
keep that project's `tests/render/` scenes and goldens next to its `game.toml`. Running
`centris render` over all of those project folders is the quick end-to-end render check for a
runtime change.

## 6. Implement what is missing

**A 68k trap** is a function that takes its arguments from the emulated stack in Pascal order
(pop the last argument first) and writes its result where the caller left room:

```c
/* PROCEDURE InsetRect(VAR r: Rect; dh, dv: INTEGER); */
void t_InsetRect(uint32_t op) {
    int dv = pop_w(), dh = pop_w();
    uint32_t r = pop_l();
    ...
}
/* in the file's register function: */
TB(0xA8A9, t_InsetRect);
```

Put it in the runtime file for its manager. Traps whose behaviour is specific to one program
(a stubbed copy-protection check, say) are registered from that project's init hook instead, with
`trap_register`.

**A PowerPC import** needs one line in `runtime/ppc_imports.inc` when a trap handler of the same
name exists:

```c
IMPORT_BRIDGE(InsetRect, "LWW", 'V')     /* pointer, two 16-bit values; no result */
```

`IMPORT_SELECTOR` does the same for one routine of a dispatcher trap and `IMPORT_PARAM_BLOCK_PAIR` for the
`Sync` and `Async` names of a File or Device Manager trap (ADR 0010). Anything else, such as a trap that takes
its arguments in registers, needs a native function in `runtime/ppc_custom.c` plus `IMPORT_NATIVE(Name)`.
A new trap handler also needs one of these lines; `tests/test_trap_coverage.py` fails without it.

Implementing a general Toolbox call serves every game on both CPUs, so it belongs in the library.
Write a test first: a script that reaches the feature and checks the screenshot, or a C unit test
that calls the trap directly. `Harness.build_unit` in `centris/testing.py` links one against a game.

## 7. Game-specific code

When the game needs something the runtime cannot know, add a hook file to the project:

```toml
[runtime]
hooks = ["hooks.c"]
init = "crystalquest_init"
```

```c
#include "runtime.h"
void crystalquest_init(void) { /* set hook variables, register traps or imports */ }
```

The available hooks are listed in [architecture.md](architecture.md). A hook is the right place for
a program's own behaviour: its method dispatch, its choice of menu window, its file picker in
scripted runs. Anything that is a general Mac behaviour belongs in the library instead.

To change the original code itself (skip a wait, a check for a specific Mac model), use a byte
patch in `game.toml`.

## 8. Unusual packaging

Most programs need only `[source] archive`. Installers and nested archives need an `extract`
script, named in `game.toml`:

```python
# extract.py
def extract(source_path):
    with open(source_path, "rb") as f:
        raw = f.read()
    return {
        "rsrc": load_application_fork(raw),       # required: the application's resource fork
        "data": None,                             # optional: the data fork
        "files": {"Maps/level1.dat": map_bytes},  # optional: documents to place in the data folder
    }
```

To pin the release you verified against, build once, hash the extracted application forks, and
commit the values in `game.toml` under `[source]` as `rsrc_sha256` and, when present,
`data_sha256`. Later builds stop with a `SourceError` if extraction or a cached `build/` copy
does not match:

```powershell
Get-FileHash build\app.rsrc -Algorithm SHA256
Get-FileHash build\app.data -Algorithm SHA256
```

## 9. Share a build

An ordinary build holds the original's resources and data: keep it to yourself. To let other people play with their own copy, run

```powershell
.venv\Scripts\python -m pip install pyinstaller
.venv\Scripts\python -m centris package D:\src\crystalquest v1.0.0
```

This writes `dist/crystalquest-v1.0.0-windows-x64.zip` (`.tar.gz` on Linux) with an executable that leaves the original out and an
importer. The player puts their copy, named as `[source] archive` says, beside the executable; the first start reads it. The
command checks that no block of the original is in the executable and that the completed package draws what the ordinary build
draws. The executable does contain the translated code, so consider whether you may publish it.

`centris android` always leaves the original out: the app asks for the player's copy on its first start and unpacks it itself. It
reads zip, StuffIt and StuffIt 5 (stored, or with compression methods 13 and 15), HFS disk images, plain, in Disk Copy files or
partitioned, MacBinary, and installer archives split over several floppies. The build runs the app's importer on your copy and stops if it cannot read it. A `[[m68k.module]]` whose
code is in a project `file`, or is stored `packing`-compressed in the original, cannot be found in the player's copy as it is; the
build says so, and the app then holds that code.

The app has Android's default icon unless `[android] icon` in `game.toml` names a square PNG file. `icon = "original"` uses the
original's Finder icon. That is the original's artwork and every copy of the app then holds it, so consider whether you may publish it.

### Try it with touch

Run `somegame --touch 1600x900` on Linux before building the app: it shows the same display. Check that each window fits the
640x480 screen (or set `[runtime] screen`), that what the program expects from the keyboard is among the on-screen keys, and that
tapping its text fields raises the keyboard. A program that draws its own text fields, without TextEdit or a dialog, needs the
Keyboard key. On a device, `adb logcat -s centris` shows the log, and a `--debug` build takes options:

```sh
adb shell am start -n org.centris.somegame/org.centris.CentrisActivity --es args "--trace-traps"
```

## 10. Keep it green

In the library checkout:

```powershell
.venv\Scripts\python -m unittest discover -s tests -v
.venv\Scripts\python -m ruff check .
.venv\Scripts\python scripts\lint_comments.py
```

On Linux use `.venv/bin/python` (or `python3`) for the same commands.

In the game project, run its own tests. A change to the runtime is a library change, so run both:
the library tests, then the tests of every game project that uses the runtime. A fix for one game
can break another.

For a quick visual check after a rendering change, run `centris render` over the project folders
whose scenes cover the affected area; it is much faster than the full project test suites.
