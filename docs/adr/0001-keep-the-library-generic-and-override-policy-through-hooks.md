# 1. Keep the library generic and override policy through hooks

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Centris serves many programs, and program-specific behaviour in shared code would make every program pay for one program's needs.

## Decision

The runtime has one default for each policy. A program overrides it in `game.toml` or by setting a hook variable from its init hook. Projects and their tests live in their own repositories. The full hook table is in [architecture.md](../architecture.md#where-game-specific-behaviour-goes).

- `draw_arrow_classic` (`runtime/control.c`): `[runtime] controls` in `game.toml` chooses between two looks. "Classic" is the black-and-white System 7 look the program was drawn for; "modern" is flat and matches the native window frames.
- `rt_button_breaks_waits` (`runtime/event.c`): Some games wait in `while (!Button())` loops that the user could otherwise not leave through the window's close button or the menu bar; such a game sets this from its init hook.
- `rt_resolve_hook` (`runtime/runtime.h`): A game hook may redirect an indirect call or jump before the function lookup.
- `rt_button_breaks_waits` (`runtime/runtime.h`): 1: Button() also reports true while a close or menu choice is waiting (see event.c).
- `rt_headless_open_hook` (`runtime/runtime.h`): Headless runs have no file dialog: a game hook chooses the file an Open dialog returns.
- `wm_fullscreen_hook` (`runtime/wm.c`): A game hook may choose which windows get borderless full-screen presentation: 1 forces it, 0 refuses it, negative keeps the default (a non-dialog window covering the whole screen).

## Consequences

A new special case becomes a hook with a default, never a check for a program.
