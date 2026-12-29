# 21. Keep text as wide as on a Mac

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Dialogs and line breaks were laid out for Mac font metrics.

## Decision

Fonts from the program are used first. Host fonts are chosen for matching widths rather than looks.

- `strike_from_nfnt` (`runtime/qd_text.c`): A missing space is a gap, not the missing symbol.
- `ft_locate_font` (`runtime/qd_text.c`): Let fontconfig resolve the family and style; fall back to common font paths. Times, Courier and Helvetica ask for the fonts the Windows host uses. Most systems answer with metric-compatible ones (Liberation), so text laid out for the Mac's fonts keeps its width.
- `ctx_draw_text` (`runtime/qd_text.c`): srcCopy / notSrcCopy paint the whole character cell.
- `synthetic_bold` (`runtime/qd.h`): A font from the program has no bold glyphs of its own, so bold smears it one pixel to the right. The strike remembers this: finding out searches every font family, and TextEdit measures once per character.
- `set_line_height` (`runtime/qd_text.c`): Programs space lines by `GetFontInfo`, and the host fonts that stand in for Geneva and Courier have other heights. These two report the ascent, descent and leading of the Mac fonts. Fonts from the program keep their own.
- `text_line_break` (`runtime/qd_text.c`): Where the line that starts at from has to end so as to fit in \*width pixels. A word that does not fit is split only at the start of a line. Text that all fits takes its width from \*width.
- `text_line_break` (`runtime/qd_text.c`): Spaces may hang over the edge of a line.
- `test_font_without_a_space` (`tests/runtime_quickdraw_test.c`): A font that has no space, as many display fonts do: the space is as wide as the missing symbol but shows nothing, while any other missing character shows the symbol.
- `t_SetFractEnable` (`runtime/qd_text.c`): The choice is recorded in low memory, but characters keep whole-pixel widths, so `MeasureText`, `FontMetrics` and `TextWidth` agree with what is drawn.
- `port_width_table` (`runtime/qd_text.c`): There is one width table, refilled for the current port by each `FontMetrics`. That is what a Mac has: Inside Macintosh calls it the global width table and keeps its handle in `WidthTabHandle`. `tabData` holds the widths that are drawn, so the space already includes `sExtra` and a bold letter the extra pixel in `style`; neither is to be added again. Text is never stretched, so every scale factor is 1. The font handles are 0 when a host font stands in.

## Consequences

System text can still differ between hosts, so golden images need ignored areas or one image per platform.
