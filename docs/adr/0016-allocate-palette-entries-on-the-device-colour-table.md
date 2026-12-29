# 16. Allocate palette entries on the device colour table

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Several windows with palettes share one indexed colour table, and careless allocation breaks inverted text or another window's colours.

## Decision

Tolerant entries reuse close colours, animated entries get slots of their own, explicit entries name device indexes, and the first and last indexes stay white and black.

- `PM_TOLERANT` (`runtime/palette.c`): `pmCourteous` is 0. `pmBlack` (0x0020) is a flag, not the animated bit.
- `PM_BK_UPDATES` (`runtime/palette.c`): NSetPalette's update values without pmNoUpdates, the bit that tells them from a Boolean.
- `classic_color_by_high_bits` (`runtime/qd.c`): RGBForeColor and RGBBackColor on a basic port set one of the eight classic colours, since such a port holds no RGB colour. The high bit of each component picks it.
- `ctab_nearest` (`runtime/palette.c`): Find the closest device CLUT colour. When skip_private is set, indexes already overwritten or reserved by another palette entry are ignored so tolerant entries cannot alias them.
- `map_alloc_slot` (`runtime/palette.c`): Indexes 0 and cn-1 hold the protected system white and black.
- `update_palette_windows` (`runtime/palette.c`): Windows whose SetPalette asked for it are redrawn when another palette changes the display's colours: what they drew with a colour that is gone would show the new one.
- `install_entries` (`runtime/palette.c`): An explicit entry n is device index n, which programs that write pixels directly rely on. Alone it only names the index; with tolerant or animated it also sets the colour there.
- `map_update_entry` (`runtime/palette.c`): Update the device CLUT entry mapped to a palette entry. An entry sharing a protected or pre-existing CLUT entry gets a dedicated free index when one is available.
- `default_palette` (`runtime/palette.c`): The default palette is that of "window" -1: one the program has set, else its 'pltt' 0 resource. Colour windows with no palette of their own use it.
- `palette_set` (`runtime/palette.c`): SetPalette and NSetPalette are one trap: `update` is a Boolean or one of the pm...Updates values.
- `palette_set_entry_color` (`runtime/palette.c`): The display follows at the next palette_activate, which reinstalls every entry.
- `t_PaletteDispatch` (`runtime/palette.c`): MPW headers emit the selector in D0 as a 16-bit value (0x0A13/0x0A14); some callers build the full 32-bit dispatch selector instead. Accept both, plus the bare 0x0013/0x0014 form.
- `t_PaletteDispatch` (`runtime/palette.c`): SaveFore, SaveBack, RestoreFore, RestoreBack(VAR c: ColorSpec): PmForeColor leaves an RGB colour in the port, so the record always holds one (value 0).
- `palette_get_new` (`runtime/palette.h`): `'pltt'` resources and NewPalette records are a 16-byte Palette header (entry count at offset 0) followed by 16-byte ColorInfo entries (RGBColor at +0, usage at +6, tolerance at +8).
- `get_new_window_common` (`runtime/wm.c`): A `'pltt'` resource with the template's ID belongs to the window.
- `has_depth` (`tests/runtime_display_test.c`): MPW headers load the selector as a 16-bit value into D0.
- `test_palette_allocation` (`tests/runtime_display_test.c`): Tolerant white at entry 0 and tolerant black at entry 1 must reuse the protected system white (index 0) and black (last index), not overwrite CLUT index 1.
- `test_palette_usage_and_aliasing` (`tests/runtime_display_test.c`): pmBlack (0x0020) is not pmAnimated (0x0004): exact black must still reuse the protected last index rather than being given a dedicated mutable slot.
- `test_palette_usage_and_aliasing` (`tests/runtime_display_test.c`): A tolerant entry with the same colour as an animated entry must not alias the animated entry's dedicated slot, so animating or recolouring one leaves the other untouched.
- `test_palette_prepared_before_activation` (`tests/runtime_display_test.c`): A program that blanks its palette and refills it before activating it shows neither step, so black drawn in between keeps the protected index.
- `test_palette_front_window_activation` (`tests/runtime_display_test.c`): When another window's palette changes the colours, a window that asked for updates gets one.
- `test_palettes` (`tests/runtime_display_test.c`): Animated entries get dedicated CLUT indexes; the palette ordinal is not the device index.

## Consequences

Changing an entry shows nothing until the palette is activated. Entries never alias a slot that another entry may animate.
