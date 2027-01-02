# game.toml reference

One file per game, in the game's folder. Unknown keys are rejected with the list of allowed ones.
A `game.local.toml` next to it is merged on top; use it for machine-specific values (where your
copy of the game is). It is ignored by git.

## `[game]`

| Key | Default | Meaning |
| --- | --- | --- |
| `name` | required | Display name: window title fallback and the name the game sees as its own |
| `exe` | name in lower case, letters and digits only | `<exe>` (`<exe>.exe` on Windows) is written into the game folder |
| `data_dir` | name without spaces + `Data` | Folder next to the executable for saves, preferences and data files |
| `default_save` | name without spaces + `.save` | File name offered when the game suggests none |
| `cpu` | detected | `"m68k"` or `"ppc"`; only needed for a "fat" application holding both |

## `[source]`

| Key | Meaning |
| --- | --- |
| `archive` | Your copy of the original: a StuffIt or Compact Pro archive, a DiskCopy or raw HFS disk image, a CD image with an HFS partition (`.iso`, `.toast`, `.cdr`, or `.bin`/`.img` with raw 2352-byte sectors), a MacBinary or AppleDouble file. Relative to the game folder. Overridden by `--source` and by the `CENTRIS_SOURCE` environment variable. |
| `app` | The application inside it, as a colon path (`"Example App 1.0:Example App"`) or just its last part. Needed only when there are several; `centris inspect` lists them. |
| `extract` | A Python script for unusual packaging (installers, nested archives). It defines `extract(source_path)` returning `{"rsrc": bytes, "data": bytes or None, "files": {relative_path: bytes}}`. See the `extract` section of the [porting guide](porting-guide.md). |
| `rsrc_sha256` | Optional SHA-256 fingerprint (64 hexadecimal characters) of the extracted application resource fork, `build/app.rsrc`. The build stops if the extracted bytes differ. |
| `data_sha256` | Optional SHA-256 fingerprint (64 hexadecimal characters) of the extracted application data fork, `build/app.data`. The build stops if the application has no data fork or the bytes differ. |

`[[source.files]]` (repeatable) copies documents the game opens at run time into the data folder:

```toml
[[source.files]]
from = "Maps:*"         # colon path inside the source, * and ? wildcards, case-insensitive
to = "maps"           # folder inside the data folder
```

## `[runtime]`

| Key | Default | Meaning |
| --- | --- | --- |
| `scale` | `2` | Screen pixels per Mac pixel. `0` picks the largest whole number that fits the desktop on the first run and keeps what the player chooses later |
| `controls` | `"classic"` | `"classic"`: black-and-white System 7 buttons, check boxes and scroll bars. `"modern"`: flat desktop-style controls and grey dialog backgrounds |
| `backend` | `"auto"` | `"auto"` picks `win32` on Windows (`sdl2` with `stage = "desktop"`) and `sdl2` on Linux. `"win32"` (Windows only) or `"sdl2"` (needs SDL2 for MinGW-w64 on Windows; Linux always uses SDL2 and also needs FreeType) |
| `screen_depth` | `32` | Bits per pixel the Mac screen starts at: 1, 2, 4, 8, 16 or 32. For games that insist on a 16- or 256-colour screen (`4` or `8`); a game can still change it with `SetDepth` |
| `null_event_ms` | `0` | Least time from one null event to the next. A game that counts passes of its event loop to pace animation, timeouts or a demo races on a modern computer; 33 gives it the 30 or so passes a second of a Mac of its day. Real events are never held back |
| `screen` | none | Fixed simulated Mac screen size as `"WIDTHxHEIGHT"`, for example `"640x480"`; `"512x342"`, the screen of the compact Macs, is the smallest. A window that covers the whole screen shares its pixels, so a game that writes to the screen memory itself can be given the size of its window. By default the screen fills the desktop work area at the chosen scale |
| `enhancements_menu` | `false` | Add an Enhancements menu (Preferences, and full screen or UI scale 2x/3x/4x/5x) to the menu bar |
| `stage` | `"windows"` | `"windows"`: each Mac window is a native window. `"desktop"`: the whole Mac screen is in one window, full screen or not (Alt+Enter, F11), and the player can choose separate windows in Preferences. Needs SDL2 on Windows too. With `controls = "modern"` the window frames, menu bar and menus are themed |
| `accent` | blue | Colour of selections and buttons in Preferences and the themed stage, as `"#RRGGBB"` |
| `picture` | `"sharp"` | How a new player sees the pixels enlarged on the desktop stage: `"sharp"`, `"smooth"`, `"whole"` (whole multiples only), `"redrawn"` (smooth outlines) or `"vintage"` (an old display). Changed in Preferences |
| `hooks` | `[]` | C files compiled into the game, relative to the game folder |
| `init` | none | Function in the hooks, called once after the runtime registered its traps |

### `[[runtime.dock]]`

Keeps windows side by side on the desktop stage until the player turns "Dock panels" off. Windows that are not listed float.

| Key | Meaning |
| --- | --- |
| `window` | Title of the Mac window |
| `edge` | `"left"` or `"right"`: stacked there in the order of the file, at their own size. `"fill"`: takes the rest of the screen; exactly one window must, and it should have a grow box |

### `[runtime.playfield]`

For a game that draws its picture in one part of a fixed screen and leaves the rest empty. Needs `stage = "desktop"` and a
fixed `screen`. The stage then shows only that part, with the menu bar above it or hidden in full screen, and adds a View menu (F8
changes the framing, F9 the picture).

| Key | Default | Meaning |
| --- | --- | --- |
| `rect` | required | `[left, top, right, bottom]` of the picture in Mac screen pixels, below the menu bar |
| `framing` | `"fill"` | What a new player sees: `"fill"`, `"ambient"` (a margin lit by the picture) or `"screen"` (the whole Mac screen). Changed in Preferences |

### `[[runtime.cursor]]`

| Key | Meaning |
| --- | --- |
| `id` | Resource ID of the program's `CURS` or `crsr` |
| `image` | RGB or RGBA PNG, relative to the game folder, shown at the size of the original. 96x96 is enough for a 6x display |
| `hotspot` | `[x, y]` in pixels of the image |

### `[[runtime.preference]]`

Offers a check-marked menu item of the program on the Gameplay page of Preferences. The program still keeps the option.

| Key | Default | Meaning |
| --- | --- | --- |
| `menu`, `item` | | Title of the menu (a submenu's own title) and text of the item |
| `label` | the item | Name in Preferences |
| `hint` | none | A line of explanation |
| `default` | none | `true` or `false` for "Reset to defaults"; without it a reset leaves the option alone |

## `[android]`

Read by `centris android` only.

| Key | Default | Meaning |
| --- | --- | --- |
| `package` | `org.centris.` + `exe` default | The app's identity on the device. Changing it makes a separate app with its own saves |
| `version_name` | `"1.0"` | Version shown to the user |
| `version_code` | `1` | Whole number; Android refuses to install a lower one over a higher one |
| `icon` | Android's default | A PNG in the project folder. The original's own icon is not used, because the app does not include the original |

Without other settings the app is signed with Android's debug key (`~/.android/debug.keystore`). To use your own, set
`CENTRIS_KEYSTORE`, `CENTRIS_KEYSTORE_PASSWORD` and, if it holds several keys, `CENTRIS_KEY_ALIAS`.

## `[m68k]`

| Key | Meaning |
| --- | --- |
| `extra_entries` | Addresses of functions the analysis cannot discover (reached only through computed pointers), e.g. `[0x23C54]` |
| `switch_helpers` | Compiler `switch` helper routines that are followed by an inline jump table: `{ "0x2A8" = "swtw" }` maps an offset in `CODE 1` to the table kind (`swtw`, `swtl`, `swtr`). Aztec C programs are detected and need nothing here |

## `[[m68k.module]]`

Recompiles position-independent 68k code that the program loads into the heap itself and then calls:
sound drivers, plug-ins, code it keeps compressed. The runtime recognises a loaded copy by its
instructions, wherever it is, so the program may change the data between them.

```toml
[[m68k.module]]
resource = "SMOD"           # every resource of this type is a module
ids = [1, 2]                # optional: only these
entries = [0, 0x1C]         # optional: offsets the program calls (default [0])
packing = "ciphered-lzss"   # optional: the resource is packed this way (see centris/m68k/unpack.py)

[[m68k.module]]
file = "driver.bin"         # code exactly as it is in memory, relative to the game folder
```

A program that unpacks its code in a way `packing` does not know leaves no resource to name. Run it once: the runtime stops with `call
to unknown code address`, saves the memory block in the data folder and prints the entry offset. Copy
that file into the project. It is part of the original program, so do not publish it.

## `[[ppc.fragment]]`

Recompiles PowerPC code fragments (PEF containers) that the program keeps in its resources and loads with
`GetMemFragment`: drawing routines, plug-ins. The runtime recognises a loaded container by its bytes, which
must be the resource's own.

```toml
[[ppc.fragment]]
resource = "PLUG"           # every resource of this type is a container
ids = [1, 2]                # optional: only these, when others of the type are something else
```

Without a match `GetMemFragment` returns `cfragFragmentFormatErr` (-2806) and the log says so.

## `[[m68k.patch]]` and `[[ppc.patch]]`

Replace bytes of the original code before it is recompiled.

```toml
[[m68k.patch]]
address = 0x285CC                 # address in the recompiler's layout (shown in generated C and traces)
expect = "4eb900f007b2"           # what must be there now; the build stops if it is not
replace = "4e714e714e71"          # same length
comment = "do not wait for the intro sound"
```

`expect` protects against applying a patch to a different release of the game.
