# 17. Match colours exactly and keep white and black at the ends

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Programs invert indexes, reassign entries and compare colour table seeds.

## Decision

Matching uses all 16 bits per channel, prefers the last entry for black, and trusts seeds as the identity of a table.

- `ctab_index` (`runtime/qd.c`): Compare all 16 bits: an entry that only looks the same at 8 bits must not win over the exact one, because the program may give it another colour later.
- `ctab_index` (`runtime/qd.c`): Black is the last entry when that is black, even if an earlier one is too, so that inverting black gives white.
- `rgb_to_raw` (`runtime/qd.c`): A program's search procedures come before the default match, newest first, for the current device's colour table. One that declines may still have changed the colour, and the next one gets the changed colour. Each colour is asked about once per drawing call. Colours that a search procedure draws itself are matched without searching.
- `ctab_index` (`runtime/qd.c`): A reserved entry matches no colour. On a Mac it is kept from other clients of the device, and here there are none, so the program's own drawing leaves it alone too. Reserving an entry twice is a protection error (`cProtectErr`). That follows a summary of the Color Manager chapter: its own text could not be read.
- `same_ctab` (`runtime/qd.c`): Colour tables with the same seed count as the same table, whatever they hold. QuickDraw then copies the pixel values as they are, which is how a program puts a picture on the screen before (or while) it gives the palette the picture's colours.
- `t_GetCTable` (`runtime/qd.c`): GetCTable returns a new table each time. A `'clut'` resource comes first, then the tables every Mac has: depth (or 64 + depth) for the standard colours, 32 + depth for greys.
- `qd_new_ctab_seed` (`runtime/qd.c`): A value no other colour table has. Those of the system's own tables are all below 1024.
- `test_palette_allocation` (`tests/runtime_display_test.c`): Indexed inversion pairs raw 0 and raw 255, so black text on a black selection strip becomes white.
- `test_palettes` (`tests/runtime_display_test.c`): SetEntries(start, count, table): count is the zero-based number of entries, so (10, 1, table) replaces entries 10 and 11 rather than entries 1 and 2.
- `test_palettes` (`tests/runtime_display_test.c`): SetEntries(-1, ...) selects entries by ColorSpec.value; negative counts are ignored.
- `test_copybits_between_matching_seeds` (`tests/runtime_quickdraw_test.c`): Two pixel maps whose colour tables have the same seed hold the same colours, whatever the tables say: CopyBits copies their values as they are. Otherwise it looks each colour up.

## Consequences

Two tables with equal seeds are treated as equal even when their contents differ, as QuickDraw does.
