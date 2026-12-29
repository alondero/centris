# 18. Follow QuickDraw's transfer mode and pattern rules

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Programs depend on corner cases of transfer modes, highlighting and masks.

## Decision

The drawing code follows the documented QuickDraw behaviour below.

- `HILITE_OFF` (`runtime/qd.c`): Bit 7 of HiliteMode (hiliteBit; BitClr, which counts from the top, calls it pHiliteBit 0). Clear makes the next inversion a highlight, which sets the bit again.
- `rgb_dark` (`runtime/qd.c`): Transfer mode decoding. Modes 0..7 are source modes, 8..15 are the matching pattern modes (for a 1-bit source or pattern both select the same action). 32..39 are the arithmetic modes, 49 is grayishTextOr, 50..63 are hilite added to a source/pattern mode, and 64 (ditherCopy) is a flag.
- `ctx_put_rgb` and `ctx_put_bit` (`runtime/qd.c`): grayishTextOr draws through a 50% checker mask with srcOr, at every depth.
- `ctx_put_bit` (`runtime/qd.c`): On a bitmap/1-bit pixel map the arithmetic modes revert to Boolean source modes; hilite likewise becomes an inversion.
- `new_pixpat_color` (`runtime/qd.c`): NewPixPat: a colour (patType 1) PixPat measuring 8x8 is described by patMap (initialised from the current GDevice's gdPMap) and patData. The data, expanded data, expanded map and colour table handles are allocated but only the pat1Data fallback is initialised (50% gray).
- `ctx_fill` (`runtime/qd.c`): A source mode used as a pattern mode acts as its pat counterpart.
- `ctx_fill` (`runtime/qd.c`): A pixel pattern already carries colour, so Color QuickDraw ignores the port's foreground and background colours when filling with one.
- `qd_draw_picture` (`runtime/qd.c`): The HiliteMode opcode arms highlighting, and the next drawing operation consumes it.
- `copy_bits_common` (`runtime/qd.c`): Drawing into a bitmap that is not the current port's clips only to that bitmap's bounds.
- `t_CopyMask` (`runtime/qd.c`): Color QuickDraw takes no mask as all of the source.
- `t_ScrollRect` (`runtime/qd.c`): Shift raw pixels directly: scrolling preserves colours regardless of fg/bk.
- `qd_pixpat_changed` (`runtime/qd.c`): Pixel patterns are read from their handles at drawing time; nothing is cached.
- `qd_port_changed` (`runtime/qd.c`): Port surfaces are derived from the current port/PixMap records on each draw.
- `colour_mask_common` (`runtime/qd.c`): Technical Note QD515: the temporary bitmap width is rounded down to a whole number of words.
- `test_seed_colour` (`tests/runtime_quickdraw_test.c`): Seed colour is sampled from the current port at (seedH, seedV). With both the source and the seed red, every source pixel matches the seed and is fillable. SeedCFill rounds the temporary bitmap width down to a whole number of words.
- `ppc_test_colour_and_shapes` (`tests/runtime_quickdraw_test.c`): PenMode 0 acts as patCopy, and a pixel pattern ignores fg/bk.
- `test_1bit_transparent` (`tests/runtime_quickdraw_test.c`): Transparent mode on a 1-bit surface: pixels equal to the back colour leave the destination alone; other dark colours draw foreground bits.

## Consequences

State such as the highlight bit is consumed by the next drawing operation and must be restored by it.
