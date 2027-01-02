# Centris

A static recompiler and runtime library: it turns a classic Macintosh program into a native
Windows, Linux or Android program, without an emulator.

A static recompiler translates a program's machine code, once, into C source code that is then
compiled into an ordinary native executable. Nothing runs the original code through an emulator
at play time.

- The **recompiler** (Python, `centris/`) reads the original program and writes C, one C function
  for each original function. It handles the two processor families used by 1990s Macs: the
  Motorola 68000 series (68k) and the PowerPC.
- The **runtime** (C, `runtime/`) reimplements the parts of the Macintosh "Toolbox", the system
  library that programs call for graphics (QuickDraw), windows, menus, dialogs, resources, files
  and sound. The translated code calls into it, and it draws through native windows and menus:
  Win32 on Windows, SDL2 on Linux and Android.

Centris contains no programs and no game files. Each program you port is a **project** of its
own, a folder with a `game.toml` configuration file, optional C hooks and its own tests. The
projects build against a checkout of this library. See the [porting guide](docs/porting-guide.md).

## Status

Version 0.2. The library runs 68000/68020 programs built from near-model or Macintosh
Programmer's Workshop (MPW) far-model `CODE` resources, and PowerPC programs in PEF containers.
The runtime implements over 400 Toolbox calls and over 250 PowerPC library functions. It has been
exercised through real programs, which live in their own repositories.

Supported hosts: Windows (Win32, with an optional SDL2 presentation backend) and Linux
(SDL2 + FreeType, including x86_64 Steam Deck / SteamOS). Either can build apps for Android 5.0 and later.
68k floating-point instructions are
recompiled and executed with host floating-point arithmetic; rounding precision control is
honoured, but arithmetic in non-default rounding modes, exception state and busy FPU state
frames are approximations rather than cycle-accurate MC68881 behavior. See
[docs/architecture.md](docs/architecture.md) for the design.

## Quick start

You need Python 3.11 or later and a C compiler. On Windows install MinGW-w64 gcc and put it on
`PATH` (or set `CC`); SDL2 is optional and needed only for the `sdl2` backend. On Linux you need
gcc or clang, `pkg-config`, SDL2 development files and FreeType development files, for example on
Debian/Ubuntu:

```sh
sudo apt install gcc pkg-config libsdl2-dev libfreetype-dev unar
```

A program with `[runtime] stage = "desktop"` needs SDL2 on Windows too. On Linux the runtime uses the SDL2 backend (with an in-window menu bar and FreeType system fonts);
the built program has no `.exe` suffix. StuffIt extraction uses `unar`: Windows downloads a cached
copy verified by SHA-256 automatically, while Linux uses the system package.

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

# Pack a build without the original's data, for people who have their own copy
.venv\Scripts\python -m centris package ..\somegame v1.0.0

# Build an Android app, which asks for the player's copy of the original
.venv\Scripts\python -m centris android ..\somegame

# Run the project's golden-screenshot regression scenes (visual check after runtime changes)
.venv\Scripts\python -m centris render ..\somegame
```

On Linux the same commands use `python3` / `.venv/bin/python` and POSIX paths; the build writes
`../somegame/somegame`. Install with `-e` (editable): the build compiles the runtime from this
checkout, so the runtime folder must stay in place.

### Linux and Steam Deck

The Linux host needs only SDL2 and FreeType at build time, and the standard SDL2 runtime libraries
at play time (`libSDL2-2.0.so.0`, `libfreetype.so.6`). It uses plain SDL2 windows, renderers,
menus and keyboard/mouse events, targeting X11 and Wayland sessions (including gamescope on
SteamOS); Steam Input can map a controller to those keyboard/mouse events. Paths are taken from
the executable's directory and the `--data-dir` option, and saves use a hidden
`.<name>.macfinder` sidecar for Finder type/creator bytes. On SteamOS, which keeps the root
filesystem read-only, build in a container (for example Distrobox) or on another Linux machine
and copy the executable and its data folder, or use Desktop Mode's developer tooling.

### Android

`centris android` builds an `.apk` for a phone or tablet. It needs a JDK (17 or later) and the Android SDK with a platform,
build-tools and an NDK; Gradle is not used. Point `ANDROID_HOME` at the SDK:

```sh
sdkmanager "platforms;android-34" "build-tools;34.0.0" "ndk;27.2.12479018"
.venv/bin/python -m centris android ../somegame      # writes ../somegame/somegame.apk
adb install -r ../somegame/somegame.apk
```

The first build downloads SDL2 and FreeType, checks them against a SHA-256 and compiles them into a cache. `--abi x86_64` builds
for an emulator or a Chromebook, and `--debug` lets `adb` inspect the app.

The app does not include the original. On its first start it asks for your copy: choose the same StuffIt archive, zip or disk image
the project was built from, still packed (a differently packed copy of the same release works too). The app unpacks it on the device
and does not ask again. An update keeps the saves.

The app shows the whole Mac screen, with its windows and menu bar, and keys beside it:

| To | Do |
| --- | --- |
| Click, drag, use a menu | Tap, or put a finger down and move it |
| Point precisely | Tap **Pointer**. The screen is then a trackpad: move the pointer from anywhere, tap to click, and tap then slide to drag |
| Zoom and pan | Pinch and move with two fingers |
| Type | Tap a text field of a dialog or document, or tap **Keyboard** at any time |
| Press Command, Option, Shift, Esc, Tab, Return, Space or an arrow | Tap **Keys** to show them; Command, Option and Shift stay down until tapped again |

A real mouse and keyboard work too, and Back is Escape. `--touch` gives any Linux build the same display.

Every built program accepts these options:

| Option | Effect |
| --- | --- |
| `--scale N` | Screen pixels per Mac pixel |
| `--data-dir DIR` | Where saves and preferences are kept |
| `--screen WxH` | Size of the simulated screen |
| `--touch WxH` | Show the touch display of the Android app in one window of this size (SDL2 on Linux) |
| `--stage WxH` | Show the whole Mac screen in one window of this size (SDL2 host) |
| `--headless --script FILE` | Run without a window, driven by a text script, with screenshots; `-` reads the script from standard input as the program runs |
| `--trace-traps` | Log every Toolbox call the program makes (the main debugging tool) |
| `--list-traps` | List the Toolbox calls the runtime implements |

## Testing

```powershell
.venv\Scripts\python -m unittest discover -s tests -v   # the library's own tests
.venv\Scripts\python -m ruff check .                    # lint
.venv\Scripts\python scripts\lint_comments.py          # reject new code comments
.venv\Scripts\python -m centris check-runtime           # compile the runtime for both CPUs
```

On Linux, replace `.venv\Scripts\python` with `.venv/bin/python` (or `python3`).
These tests need no program. Tests of a particular program belong to its project, and a change to
the runtime should be checked against every project that uses it.

## Documentation

- [Porting guide](docs/porting-guide.md): bringing up a new program, step by step
- [game.toml reference](docs/game-toml.md): every configuration key
- [Architecture](docs/architecture.md): how the recompiler and the runtime fit together
- [Decision records](docs/adr/README.md): why the code is the way it is, by symbol
- [Prior art](docs/prior-art.md): how N64Recomp, XenonRecomp and snesrecomp are organised, and
  what Centris took from each

## Contributing

Bug reports and fixes are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md).

## Licence

Centris is released under the MIT licence. See [LICENSE](LICENSE).

## Trademarks

Centris is not affiliated with or endorsed by Apple Inc. Macintosh, Apple, QuickDraw and Toolbox
are trademarks of Apple Inc. Centris includes no Apple software and no programs from any publisher.
