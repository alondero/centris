# Centris

A static recompiler and runtime library: it turns a classic Macintosh program into a native
Windows program, without an emulator.

A static recompiler translates a program's machine code, once, into C source code that is then
compiled into an ordinary Windows executable. Nothing runs the original code through an emulator
at play time.

- The **recompiler** (Python, `centris/`) reads the original program and writes C, one C function
  for each original function. It handles the two processor families used by 1990s Macs: the
  Motorola 68000 series (68k) and the PowerPC.
- The **runtime** (C, `runtime/`) reimplements the parts of the Macintosh "Toolbox", the system
  library that programs call for graphics (QuickDraw), windows, menus, dialogs, resources, files
  and sound. The translated code calls into it, and it draws through real Windows windows and menus.

Centris contains no programs and no game files. Each program you port is a **project** of its
own, a folder with a `game.toml` configuration file, optional C hooks and its own tests. The
projects build against a checkout of this library. See the [porting guide](docs/porting-guide.md).

## Status

Version 0.2. The library runs 68000/68020 programs built from near-model `CODE` resources, and
PowerPC programs in PEF containers. The runtime implements over 400 Toolbox calls and over 250
PowerPC library functions. It has been exercised through real programs, which live in their own
repositories.

Not yet supported: hosts other than Windows, 32-bit "far model" 68k code segments, and 68k
floating-point instructions. See [docs/architecture.md](docs/architecture.md) for the design.

## Quick start

You need Windows, Python 3.11 or later, and MinGW-w64 gcc (a free C compiler). Put gcc on your
`PATH`, or set the `CC` environment variable to its path. SDL2 is optional; it is needed only for
the `sdl2` window backend.

```powershell
git clone https://github.com/alondero/centris
cd centris
python -m venv .venv
.venv\Scripts\pip install -e ".[dev]"

# What is inside my copy of a program?
.venv\Scripts\python -m centris inspect D:\mac\SomeGame.sit

# Start a project folder for it, beside this checkout
.venv\Scripts\python -m centris new ..\somegame --name "Some Game" --source D:\mac\SomeGame.sit

# Which Toolbox calls does it use that the runtime does not have yet?
.venv\Scripts\python -m centris survey ..\somegame

# Recompile, compile and link: writes ..\somegame\somegame.exe
.venv\Scripts\python -m centris build ..\somegame
```

Install with `-e` (editable): the build compiles the runtime from this checkout, so the runtime
folder must stay in place.

Every built program accepts these options:

| Option | Effect |
| --- | --- |
| `--scale N` | Screen pixels per Mac pixel |
| `--data-dir DIR` | Where saves and preferences are kept |
| `--screen WxH` | Size of the simulated screen |
| `--headless --script FILE` | Run without a window, driven by a text script, with screenshots |
| `--trace-traps` | Log every Toolbox call the program makes (the main debugging tool) |
| `--list-traps` | List the Toolbox calls the runtime implements |

## Testing

```powershell
.venv\Scripts\python -m unittest discover -s tests -v   # the library's own tests
.venv\Scripts\python -m ruff check .                    # lint
.venv\Scripts\python -m centris check-runtime           # compile the runtime for both CPUs
```

These tests need no program. Tests of a particular program belong to its project, and a change to
the runtime should be checked against every project that uses it.

## Documentation

- [Porting guide](docs/porting-guide.md): bringing up a new program, step by step
- [game.toml reference](docs/game-toml.md): every configuration key
- [Architecture](docs/architecture.md): how the recompiler and the runtime fit together
- [Prior art](docs/prior-art.md): how N64Recomp, XenonRecomp and snesrecomp are organised, and
  what Centris took from each

## Contributing

Bug reports and fixes are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md).

## Licence

Centris is released under the MIT licence. See [LICENSE](LICENSE).

## Trademarks

Centris is not affiliated with or endorsed by Apple Inc. Macintosh, Apple, QuickDraw and Toolbox
are trademarks of Apple Inc. Centris includes no Apple software and no programs from any publisher.
