# 43. Keep settings in one registry and draw Preferences ourselves

Status: accepted. Recorded 2027-01-02.

## Context

The only setting was the UI scale, in a one-line file that each host read and wrote for itself. Full screen, volume, pacing and
pointers all need the same things: a default, limits, a place in the file, a control, and a way to apply at once.

## Decision

- `settings_register` (`runtime/settings.c`): Whoever owns a setting registers it with its page, kind, limits and a function to call when it changes. The Preferences window is built from the registry, so a new setting needs no interface work. A project's hooks can register their own.
- `settings_load` (`runtime/settings.c`): `settings.ini` in the data folder has a section for each group. The file is kept as lines and only the changed ones are rewritten. Unknown lines and comments stay, so an older build does not lose what a newer one wrote, and values out of range are clamped. The old `ui_scale` line is read as `video.window_scale`. The file is written beside the old one and renamed.
- `settings_load` is not called in headless runs: a player's settings must not change a test's picture.
- `setting_stored` (`runtime/settings.c`): The choice between the stage and separate windows decides which settings exist, so it is read before anything is registered.
- `prefs_draw` (`runtime/prefs.c`): The panel is drawn on a canvas in memory and knows nothing about SDL or Win32. Each host shows the picture and passes on keys and the pointer: as a layer over the stage, or in a window of its own.
- `prefs_show` (`runtime/plat_desk.inc`, `runtime/plat_win32_prefs.inc`): The program waits while Preferences is open, as it did for a modal dialog.
- `program_prefs_apply` (`runtime/program_prefs.c`): `[[runtime.preference]]` shows check-marked menu items of the program in Preferences. The menu stays the truth: its marks are read on opening, and a change chooses the item on closing. The program keeps and saves the option itself, so it is not written to `settings.ini`.
- `setting_available` (`runtime/settings.c`): Such an item cannot be chosen while its menu is disabled, for example before a game starts. It is then shown greyed.

## Consequences

Escape is left to the program; Preferences opens with F10 or Ctrl+comma in every host, the button at the right of the themed menu bar or
the Enhancements menu.
