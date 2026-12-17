# Prior art: how other static recompilation projects are organised

This project was shaped by three existing ones. The table shows how each splits its work, and the
notes below say what was borrowed and what was deliberately done differently.

| | N64Recomp | XenonRecomp | snesrecomp | centris |
| --- | --- | --- | --- | --- |
| Target | Nintendo 64 (MIPS) | Xbox 360 (PowerPC) | Super Nintendo (65816) | Macintosh (68k, PowerPC) |
| Recompiler | C++ tool | C++ tools (`XenonAnalyse`, `XenonRecomp`) | Python | Python |
| Per-game input | one TOML file | TOML files (config, switch tables) | config files | one TOML file |
| Output | C, one function per function | C++, one function per function | C | C, one function per function |
| Shared runtime | N64ModernRuntime (separate repository) | none: each game project writes its own | one runtime library + SDL2 | `runtime/` in this repository |
| Renderer | RT64 (separate library) | per game | in the runtime | in the runtime |
| Game-specific code | patches and hooks in the game project | mid-function hooks declared in TOML | per-game config | byte patches in TOML, C hooks |

## What they have in common

All three settled on the same shape, and so does this project:

1. **A generic recompiler that knows nothing about any one game.**
2. **A per-game configuration file** that carries everything the tool cannot work out alone:
   where the input is, which functions to stub or patch, where jump tables are.
3. **A shared runtime** that stands in for the original machine: it provides the memory, the
   calls the game makes into the system, and input/output.
4. **A thin game project** on top: the config file, a few patches, packaging.

The game's own files are never redistributed; every project builds from the user's copy.

## What was borrowed

- **From N64Recomp: one TOML file per game**, with byte patches guarded by the bytes expected at
  the address (so a patch for one release cannot silently corrupt another), and the split between
  a reusable runtime and a small game project. `game.toml` is modelled on it.
- **From XenonRecomp: a separate analysis step whose results can be overridden.** Its
  `XenonAnalyse` finds switch tables and writes them to a file the user may correct. Here the
  analysis is automatic, and `game.toml` can add what it misses (`extra_entries`,
  `switch_helpers`). XenonRecomp's lesson in the other direction was also taken: it ships no
  runtime, and every game port has to rebuild one; that is exactly the duplication the three
  original Mac ports suffered from.
- **From snesrecomp: a recompiler written in Python** and a single shared runtime linked into each
  game. The recompiler is not performance-critical (a game recompiles in seconds), and Python keeps
  the instruction decoders and C emitters short and easy to change while bringing up a new game.

## One library or two? (the RT64 question)

N64Recomp keeps its renderer, RT64, as a separate library. That works because the N64 has a hard
hardware boundary: the game hands the graphics chip a list of drawing commands, and anything that
understands that list can draw it, at any resolution.

A Macintosh game has no such boundary. It draws by calling QuickDraw, which is part of the same
Toolbox as windows, menus and dialogs, and QuickDraw's state (ports, regions, pixel maps, colour
tables) lives in the game's own memory where the game reads and writes it directly. Games also
draw straight into off-screen pixel maps and copy them to the screen. A renderer split off as a
separate library would need the whole Toolbox on its side of the line.

So this is **one library**. The boundary that RT64 gives N64Recomp is provided here inside the
runtime, one level lower: QuickDraw draws into plain 32-bit pixel buffers, one per window, and a
narrow host interface (`plat_*`, about forty functions) puts those buffers on screen and delivers
input. Two implementations of that interface exist, Win32 and SDL2. A future accelerated or
upscaling presenter would be a third, and would not touch QuickDraw.

## Sources

- N64Recomp: https://github.com/N64Recomp/N64Recomp
- N64ModernRuntime: https://github.com/N64Recomp/N64ModernRuntime
- RT64: https://github.com/rt64/rt64
- XenonRecomp: https://github.com/hedge-dev/XenonRecomp
- snesrecomp: https://github.com/mstan/snesrecomp
