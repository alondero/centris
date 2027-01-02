# Architecture

```
your copy of the game (.sit, disk image, ...)
        │  centris/extract.py, formats/        unpack, find the application
        ▼
<game>/build/app.rsrc, app.data, files/
        │  centris/m68k/  or  centris/ppc/   decode → analyse → emit C
        ▼
<game>/build/gen/*.c, layout.h, game.c     one C function per original function
        │  gcc, together with runtime/*.c and the game's hooks
        ▼
<game>/<game>.exe (Windows) or <game>/<game> (Linux)   a native program; no emulator inside
```

## The two halves

**The recompiler (`centris/`, Python)** runs at build time.

| Module | Job |
| --- | --- |
| `config.py` | reads `game.toml` (+ `game.local.toml`) into a `Game` object |
| `formats/archive.py` | opens StuffIt/Compact Pro archives (through `unar`), DiskCopy and HFS disk images, AppleDouble files; finds applications |
| `formats/rsrc.py`, `formats/pef.py` | parse a resource fork; parse a PEF container (the PowerPC executable format) |
| `extract.py` | puts the application's forks and data files into `build/` |
| `layout.py` | the emulated address space, shared with the runtime through the generated `layout.h` |
| `m68k/` | 68000/68020: `program` (segments, jump table, A5 world), `decode`, `analyze` (functions, jump tables), `emit` |
| `ppc/` | PowerPC: `decode`, `analyze` (relocations, import glue, transition vectors, switches), `emit` |
| `icon.py` | extracts the application's Finder icon (the `BNDL` → `FREF` icon family, or an `icns` resource) from the resource fork |
| `gen.py` | files common to both CPUs: embedded images, the application icon, trap names, the `rt_game` settings |
| `build.py` | drives extract → generate → compile → link |
| `android.py`, `android_app/` | `centris android`: builds SDL2, FreeType and the game for Android and packs them with a small Java activity |
| `android_icon.py` | the launcher icon made from the original's Finder icon, for projects that set `[android] icon = "original"` |
| `android_import.py` | the recipe with which an Android app makes the game's files from the player's copy (`OriginalImporter.java`) |
| `runtime_check.py` | compiles the runtime without a game, for both CPU modes |
| `survey.py` | which Toolbox calls a game uses, and which the runtime lacks |
| `scaffold.py` | `centris new` |
| `testing.py` | test harness: build a game, run scripts, inspect screenshots |
| `render.py` | golden-screenshot scenes: run scripts, compare PNG goldens, write pixel diffs |

**The runtime (`runtime/`, C)** is compiled into every game.

| Files | Job |
| --- | --- |
| `core.c` | start-up, command line, trap dispatch, logging |
| `ppc_fragments.c` | code fragments that a PowerPC program loads from memory: `GetMemFragment`, `CloseConnection`, `FindSymbol` |
| `core_m68k.c` / `core_ppc.c` | the CPU-specific part: register state, indirect calls, calls back into the game, PowerPC import binding |
| `cpu.h`, `ppc.h` | what the generated C is written in: register macros, big-endian memory access, flag helpers |
| `mm.c`, `rsrc.c`, `file.c`, `file_posix.inc`, `file_win32.inc` | Memory, Resource and File Managers (platform-neutral over `plat_fs_*` host primitives; resource forks in hidden sidecars) |
| `qd.c`, `qd_region.c`, `qd_text.c` | QuickDraw: ports, pixel maps, GDevices, regions, pictures, text |
| `display.c`, `palette.c`, `pixels.c` | display modes and pages, page flips, Palette Manager, pixel buffer arena |
| `wm.c`, `menu.c`, `dialog.c`, `control.c`, `te.c`, `te_style.c`, `list.c`, `event.c`, `tasks.c` | windows, menus, dialogs, controls, text editing, lists, events, deferred timer and retrace callbacks |
| `sound.c`, `sound_format.c`, `sane.c`, `misc.c`, `extras.c` | Sound Manager, numerics, the long tail of small traps |
| `plat_stage.inc`, `plat_touch.inc` | the one-window display of touch screens: composing the Mac screen, window frames, on-screen keys, gestures |
| `plat_desk.inc` | the one-window display on a desktop: size and scale, themed frames and menus, docking, full screen |
| `plat_playfield.inc` | the desktop stage for a program with a playfield: crop, framing, ambient light, picture looks, the View menu |
| `plat_notice.inc`, `notice.c` | prompts that the program draws in the menu bar's rows, short notices, questions over the stage |
| `redraw.c` | edge-directed enlargement and colour adjustment, without any host code |
| `plat_sdl_prefs.inc` | Preferences in the SDL host: a layer over the stage or a window of its own |
| `settings.c`, `prefs.c`, `program_prefs.c` | the settings registry and `settings.ini`, the Preferences panel, the program's own options in it |
| `ui_canvas.c`, `ui_font.c` | shapes and text for the panel and the themed stage |
| `damage.c`, `cursor.c` | the part of a window that changed since it was shown, and the program's pointer as a picture |
| `ppc_imports.inc`, `ppc_custom.c` | PowerPC: the system library functions by name |
| `plat_host_win32.inc`, `plat_win32.c`, `plat_host_sdl.inc`, `plat_desktop.inc`, `plat_android.inc`, `plat_sdl.c`, `plat_os_posix.inc`, `plat_os_win32.inc`, `plat_windows.inc`, `plat_win32_pointer.inc`, `plat_win32_prefs.inc`, `os_compat.h` | the host: native windows/menus or SDL2 windows, input, sound output, file dialogs, the script driver, small OS differences |

The runtime is compiled per game rather than shipped as a prebuilt library, because two things
are fixed at compile time: the CPU (`-DRT_CPU_PPC=0/1`) and the game's memory layout (`layout.h`).

## How recompiled code works

The original code is translated instruction by instruction into C that operates on an emulated
CPU state and an emulated, big-endian memory image:

```c
void f_0285A2(void) {              /* the function that was at address 0x285A2 */
    D(0) = RD16(A(5) - 0x1234);    /* move.w -$1234(a5),d0 */
    ...
    f_021F00();                    /* jsr: a direct C call */
    if (...) goto L_0285CC;        /* branches inside a function are gotos */
    TRAP(0xA9A0);                  /* an A-line trap: a call into the runtime */
}
```

- **Direct calls** become C calls. **Indirect calls** (function pointers, jump tables the analysis
  could not resolve) go through `rt_call(address)`, a binary search over the table of all
  recompiled functions.
- **68k programs call the system through A-line traps** (opcodes `0xA000`–`0xAFFF`). `TRAP(op)`
  looks up a handler `t_Name(op)`, which takes its arguments from the emulated 68k stack exactly
  as the Pascal calling convention put them there.
- **68k code the program loads into the heap itself** (`[[m68k.module]]`) is recompiled with a base
  above all guest memory. When a call reaches an address outside the linked functions, `rt_lookup`
  compares the instructions there with each module; on a match the generated code computes its
  PC-relative addresses from `rt_module_base`, the place this copy was loaded at.
- **PowerPC programs import named functions** from shared libraries. Each import is bound by
  name, either to a native function that reads its arguments from registers `r3…`, or through a
  *bridge* to the same `t_Name` handler the 68k side uses: the bridge lays the register arguments
  out as a Pascal stack frame. That is why one Toolbox implementation serves both CPUs.
- **PowerPC containers the program loads from its own resources** (`[[ppc.fragment]]`) are recompiled
  with the program. Their code is placed after the program's data. `GetMemFragment` compares the bytes it
  is given with each container; on a match it makes a new copy of the fragment's data in the heap and
  relocates that. The code finds its data through `r2`, so several copies can exist.
- **Calls back into the game** (a dialog's filter procedure, a control's action procedure, a
  sound completion routine) use `guest_call(proc, ret, "LW", a, b)`, which hides the difference
  between the 68k stack convention and PowerPC registers.

## The address space

Recompiled code contains absolute addresses, so recompiler and runtime must agree on where
everything is. `centris/layout.py` is the single source; it writes `layout.h`.

| Area | Default address | Contents |
| --- | --- | --- |
| low memory | `0x000000` | the Mac's system globals that games read directly |
| code | `0x020000` | 68k `CODE` segments, or the PowerPC code then data sections, then the code of `[[ppc.fragment]]` containers |
| SYS | `0x080000` | structures the runtime owns (fonts, the Window Manager port) |
| screen | `0x100000` | the default 640×480 32-bit screen pixels |
| heap | `0x240000` | the application heap (`NewHandle`, `NewPtr`) |
| stack, A5 world | `0xEFFF00`, `0xF00000` | the stack; 68k globals below A5 and the jump table above it |
| pixel arena | `0x1000000`+ | per-window pixel buffers, and display pages too large for the screen area, outside the 24-bit space |

A program with more code than fits before SYS gets the later areas moved up automatically
(`Layout.fit_code`).

## Drawing and the host interface

QuickDraw is implemented in software. Every window owns a pixel buffer at the current display
depth (1, 2, 4, 8, 16 or 32 bits); drawing calls write into it and mark it dirty. The display
model (`display.c`) has a mode list — the host's native geometry plus the standard Macintosh
resolutions that fit inside it, at every depth — with short mode identifiers starting at `0x100`
returned by `HasDepth`. `SetDepth` accepts a mode identifier or a plain depth (with the
monochrome attribute respected), and the QuickDraw GDevice list exposes the modes. Changing mode
or depth reallocates the display pages and resamples existing windows' buffers into the new
depth.

Display pages live in the screen area below 16 MB while they fit there, since programs that draw on
the screen themselves often use 24-bit addresses, and otherwise in the pixel arena (`pixels.c`).
Double buffering keeps a front page and a draw page. `display_flip()` queues a swap that runs on the next 60 Hz tick while vblank locking
is on (the default); `display_flip_now()` swaps immediately, and disabling double buffering
copies the draw page to the front. A game can fix the simulated Mac screen size with
`[runtime] screen = "640x480"`; otherwise the screen fills the desktop work area at the chosen
scale. A visible frontmost window whose content fills the display, or fills it below the
20-pixel Macintosh menu bar, is presented full-screen: it shares the display draw page rather
than owning a separate buffer, and the host shows it borderless, scaled to fit the work area,
keeping the native menu bar reachable. The whole page is shown, so a window that starts below the
menu bar has the page's top rows above its content. Before each present the host compares
the page with what it last showed (`wm_screen_written`), so a program that writes to screen memory
without calling QuickDraw is seen too. QuickDraw notes what a program draws on the page through a
port of its own (`wm_note_pixels_drawn`), which also covers pages above 16 MB.

The menus themselves are native, so the Mac menu bar's strip on the page carries no titles.
`DrawMenuBar` and `InvalMenuBar` paint it white with a black line along the bottom, over anything
the program drew there, as tall as `MBarHeight` says and not at all when that is 0. Windows with
their own buffers are left alone: on a Mac their pixels never reach the menu bar.

Indexed surfaces decode through the device colour table, so installing or animating a palette
changes the displayed colours without a redraw. The Palette Manager (`palette.c`) implements
`NewPalette`, `SetPalette`, `GetPalette`, `ActivatePalette`, `AnimateEntry`, `AnimatePalette`,
entry colours and the 68k Palette Manager traps; `PaletteDispatch` covers `SetDepth` and
`HasDepth`. `GetNewCWindow` attaches the `'pltt'` resource with the template's id, and colour
windows without a palette use the default one: that of window -1, else `'pltt'` 0.

The host layer shows each Mac window as a real native window, scaled by an integer factor, and
the Mac menu bar as a real native menu bar (in-window on Linux), kept reachable while the main
window is full-screen. Native window chrome does not move a Mac window frame: the host keeps the
Mac screen origin at the main window's client origin after chrome, so secondary windows (dialogs,
HUD panels) stay aligned with the main window's content. An untitled `plainDBox` (proc 2) window
with no close box is presented as a borderless tool window rather than a captioned dialog. The
application's Finder icon is extracted from its resource fork at build time and becomes each
native window's taskbar and title-bar icon.

Everything the runtime needs from the operating system goes through the `plat_*` functions
declared in `runtime.h` (create/move/show a window, present its pixels, present full-screen
pages, post an event, play samples, show a file dialog, the clock). `plat_host_win32.inc`
implements them for Win32, with an SDL2 variant for window contents. `plat_host_sdl.inc`
implements them for Linux with SDL2: each Mac window is an SDL window, the main window reserves
the top rows of its client area for an in-window menu bar, and drop-down/pop-up menus are drawn
as overlays so they do not depend on native popup positioning on X11 or Wayland. System text is
rasterised with FreeType when a program has no `NFNT`/`FONT` resources, sound uses SDL2 audio,
and file dialogs use `zenity` or `kdialog` when available (falling back to the data folder in
scripted runs). Both File Manager backends mirror Mac names case-insensitively over `plat_fs_*`
host primitives: data forks are host files, resource forks live in hidden `.<name>.rsrc` sidecars,
and Finder info, dates and lock bits live in `.<name>.macfinder` sidecars. Volumes and working
directories map onto host directories so headless tests can exercise a deterministic directory
tree.

Android gives a program one surface, so there `plat_stage.inc` composes the whole Mac screen in one SDL window: the desktop, each
Mac window with a frame drawn for it, the menu bar and the on-screen keys. `plat_touch.inc` turns fingers into the mouse and key
events that the rest of the SDL host already understands. `--touch` selects the same display on Linux, where the tests run it.
What differs between the two systems (dialogs, alerts, folders, the log) is in `plat_desktop.inc` and `plat_android.inc`.

With `[runtime] stage = "desktop"`, `plat_desk.inc` uses the same composition on Linux and Windows for a mouse and a keyboard. The
Mac screen then has the size of the window, divided by the interface size. `--stage 1280x800` opens one of an exact size.

Settings are registered by the part that owns them (`settings_register`), kept in `settings.ini` and shown by `prefs.c`; hooks can add
their own. Headless runs neither read nor write them.

A port to another host, or a different presenter (filtering, GPU upscaling), replaces only this layer. See `docs/prior-art.md`
for why the renderer is not a separate library.

## Where game-specific behaviour goes

The runtime has one default for each policy and lets a game override it. In order of preference:

1. **`game.toml`**: name, look of the controls, reported screen depth, byte patches, extra
   function entry points.
2. **An init hook** (`[runtime] hooks` and `init`): a C function that sets runtime hook
   variables. The existing ones:

   | Hook | Purpose |
   | --- | --- |
   | `rt_resolve_hook` | redirect indirect calls, for example to dispatch a program's own method tables |
   | `wm_main_rank_hook` | choose which window carries the menu bar |
   | `wm_fullscreen_hook` | choose whether a window is presented full-screen (`<0` = default rule) |
   | `wm_all_dialogs_modal` | make every dialog block the other windows |
   | `rt_button_breaks_waits` | let a pending close or menu choice end a `while (!Button())` loop |
   | `rt_headless_open_hook` | choose the file an Open dialog returns in scripted runs |
   | `trap_register`, `ppc_import_register`, `ppc_import_bridge` | add or replace a system call |

3. **A change to the runtime**, when the behaviour is simply what a real Mac did.

A program that relied on `MovePortTo` moving a window, which it does not do on a Mac, gets that back by
registering its own handler for trap `0xA877` that calls `wm_move_window_to`.

A new `if (game == …)` in the runtime is never the answer; add a hook instead.

## State kept in guest memory

Programs that bypass the Toolbox read and write system structures directly, so these hold real data:

- **The screen.** Windows have their own off-screen buffers. Between `SwapMMUMode` to 32-bit
  addressing and back, the screen page shows the composed windows, and what the program writes there
  is carried back into the window under each pixel (`wm_screen_open`, `wm_screen_close`).
- **The vertical retrace queue** is linked in low memory. If a program relinks it, the runtime
  follows the new order as long as the chain holds exactly the installed tasks.
- **The program's own resource file.** The recompiled fork is embedded and cannot change. Resources
  the program adds, changes or removes go to an overlay in the data folder, which is merged over the
  embedded fork at the next start.

## What is trusted

- **Never published:** programs, anything extracted from them, and `game.local.toml`. The repository and
  its issues, logs and CI output are public; `.gitignore` is only a safety net.
- **Trusted:** a project folder. Its `extract.py` and `hooks.c` run with the user's permissions, so review a
  stranger's project like any other code before building it.
- **Not trusted to be well formed:** archives, disk images and resource forks. The parsers should stop with an
  error on bad input rather than read or write outside their buffers or folders.
- **Not contained:** a program that is itself malicious. The original code reaches memory through masked
  guest addresses and the host only through Toolbox calls, which limits accidents, but this has not been
  audited as a security boundary: a built program is an ordinary native program. Containing one is wanted,
  not urgent. Until then, prefer fixes that keep file access inside the data folder and check guest lengths.

## Determinism

In `--headless` runs time is virtual: it advances only when the game waits for an event, sleeps,
or polls the clock (one millisecond per poll). The wall clock is never read, so a scripted run
produces the same screenshots on any machine, which lets tests compare images exactly. Both the
Win32 and POSIX hosts share the same script driver, input queue, virtual clock and BMP screenshot
writer, so headless behaviour matches across Windows and Linux (system-font glyphs can differ
because Windows uses GDI and Linux uses the system FreeType fonts). `centris render` uses this for
golden-screenshot regression scenes; per-platform goldens or ignored rectangles cover system text.
