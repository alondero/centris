# 42. Compose the Mac screen in one window on the desktop

Status: accepted. Recorded 2027-01-02.

## Context

One native window for each Mac window (ADR 14) suits a tool, but a game with three floating windows looks like three programs. It
cannot go full screen, and the desktop shows between its parts. The stage that touch screens use (ADR 34) already holds the whole
Mac screen in one SDL window.

## Decision

`[runtime] stage = "desktop"` uses that stage with a mouse and a keyboard. Separate native windows stay the default of the library,
and a player can go back to them in Preferences.

- `resolve_backend` (`centris/build.py`): The stage needs the SDL host. On Windows such a program is built with `plat_host_sdl.inc` (`RT_STAGE_HOST`); without SDL2 for MinGW the build says so and falls back to the Win32 host and native windows.
- `wants_desk` (`runtime/plat_host_sdl.inc`): Headless runs never have a stage, so pictures and scripts do not depend on it. Changing between the stage and separate windows takes a restart: windows, textures and the size of the Mac screen all follow from it.
- `desk_screen_size` (`runtime/plat_desk.inc`): The Mac screen is as large as the window at the chosen interface size, so a program lays itself out for the real display and no border is left. The automatic size keeps at least 800x500 Mac pixels visible. With a fixed `[runtime] screen` the picture is fitted instead and the backdrop fills the rest.
- `sharp_scale` (`runtime/plat_desk.inc`): At a fractional size, nearest-neighbour scaling makes uneven pixels and linear scaling blurs. The picture is enlarged by a whole factor first and then reduced linearly, which keeps edges sharp and pixels even.
- `desk_themed` (`runtime/plat_desk.inc`): Captions, menu bar and menus are drawn in the theme only with `controls = "modern"`; classic controls keep System 7 frames.
- `arrange_docks` (`runtime/plat_desk.inc`): A program is not told where its windows are docked: they are moved as if the user had dragged them, and the window that fills the rest gets an `inGrow` click result with its new size, so its own code resizes it. A program may refuse a size, so after a few tries the layout settles for what it has.
- `release_fill` (`runtime/plat_desk.inc`): Undocking leaves the windows where they were, less the room for a caption.
- `plat_use_stage` (`runtime/plat_desk.inc`): `--stage WIDTHxHEIGHT` opens a stage of an exact size whatever the settings say, for tests and screenshots.
- `request_close` (`runtime/plat_host_sdl.inc`): Closing the one window chooses the program's own Quit, which may ask about unsaved work. A program without Quit in its menus, or one that is closed a second time within a few seconds, gets a question from the host instead (`desk_close_asked`).

## Consequences

Text and pictures of the program keep their original pixels; only what surrounds them is new. The Win32 host has no stage.
