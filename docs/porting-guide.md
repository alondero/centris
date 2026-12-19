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
ahead. An empty one means the game will at least link and start.

## 4. Build and run

```powershell
.venv\Scripts\python -m centris build D:\src\crystalquest
D:\src\crystalquest\crystalquest.exe --headless --script D:\src\crystalquest\tests\scripts\smoke.txt
```

Recompiler errors at this stage are about code it could not follow:

| Message | What to do |
| --- | --- |
| `call to unknown code address` at run time | A function reached only through a pointer. Add its address to `[m68k] extra_entries` |
| 68k: the code after a `switch` runs wild | A compiler `switch` helper followed by an inline table. Add it to `[m68k.switch_helpers]` |
| PowerPC: `cannot resolve switch at …` | A jump-table shape the analysis does not know yet; extend `_analyse_switches` in `centris/ppc/analyze.py` |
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
| `cmd C` | Command-key shortcut |
| `menu MENUID ITEM` | choose a menu item by the game's own menu id and item number |
| `screenshot FILE.bmp` | save the Mac screen |
| `dumpwindows FILE.txt` | describe the native and Mac windows (windowed runs) |
| `waitpixel X Y RRGGBB [TIMEOUT]`, `waitdialog W H [TIMEOUT]` | wait for something to appear |
| `trace N` | switch the trap trace on (1) or off (0) from here |
| `quit` | end the run |

In `--headless` mode time is virtual and fully deterministic, so the same script always produces
the same screenshot. Use that: the project's `tests/test_game.py` takes screenshots and checks
colours, regions or whole-image hashes through the helpers in `centris/testing.py`.

`--trace-traps` logs every Toolbox call the game makes, which is the main debugging tool: the
last lines before a wrong picture or a `FATAL` say what the game was trying to do.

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

and otherwise a native function in `runtime/ppc_custom.c` plus `IMPORT_NATIVE(Name)`.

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

## 9. Keep it green

In the library checkout:

```powershell
.venv\Scripts\python -m unittest discover -s tests -v
.venv\Scripts\python -m ruff check .
```

On Linux use `.venv/bin/python` (or `python3`) for the same commands.

In the game project, run its own tests. A change to the runtime is a library change, so run both:
the library tests, then the tests of every game project that uses the runtime. A fix for one game
can break another.
