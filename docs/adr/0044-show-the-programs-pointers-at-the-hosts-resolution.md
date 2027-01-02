# 44. Show the program's pointers at the host's resolution

Status: accepted. Recorded 2027-01-02.

## Context

The runtime kept the Mac cursor's state but the hosts always showed an arrow, so a program that says "wait" or "you can go there"
with its pointer said nothing.

## Decision

- `pointer_now` (`runtime/cursor.c`): Both hosts ask for the pointer that belongs on the screen now, with a serial number that changes only when the picture does. The hosts only turn it into an `SDL_Cursor` or `HCURSOR`.
- `native_shape` (`runtime/cursor.c`): The system's arrow, I-beam, cross and watch become the host's own pointers. Any other is the program's picture, enlarged by the same factor as the rest, in the colours of a `crsr` when there is one.
- `cursor_keys` (`centris/gen.py`): `[[runtime.cursor]]` replaces a pointer by resource ID. At run time a program passes a pointer to 68 bytes and not an ID, and may have copied them, so the build turns the ID into a checksum of the one-bit record that `CURS` and `crsr` both contain.
- `use_original` (`runtime/cursor.c`): The hot spot of an enlarged pointer is the middle of the enlarged pixel.
- `show_pointer` (`runtime/plat_host_sdl.inc`): Over the menu bar, a close button or Preferences the host's arrow is shown, whatever the program has set.

## Consequences

Pointers are not in screenshots, because they are not part of the Mac screen.
