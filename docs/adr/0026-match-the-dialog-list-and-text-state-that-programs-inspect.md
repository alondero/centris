# 26. Match the dialog, list and text state that programs inspect

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Programs reach into dialog and TextEdit records and call the lower-level managers on them.

## Decision

The records are real and shared rather than private copies.

- `edit_attach` (`runtime/dialog.c`): TextH is a TextEdit record on the active edit item; its selection is the dialog's selection.
- `hiddenBeyond` (`runtime/dialog.c`): A hidden item keeps its place in the list with a rectangle far off to the right.
- `draw_item` (`runtime/dialog.c`): Static text uses the font, size, style and mode of the dialog's port, which the program may have changed.
- `new_dialog` (`runtime/dialog.c`): NewDialog and GetNewDialog make a basic port, and only NewCDialog or a `dctb` resource makes a colour port. Programs write the pattern fields of a basic port directly, and at those offsets a colour port keeps other fields.
- `wm_position_from_resource` (`runtime/wm.c`): A `DLOG` or `WIND` can end in a word that places the window, and its rectangle then only gives the size. The frame is centred, or for the alert position a fifth of the unused height is left above it, as the Human Interface Guidelines ask, and it is kept on the screen below the menu bar. The parent window is the front one. No document was found that gives the step of staggered windows: they start at the top left corner of the screen, or of the parent, and move 20 pixels down and right until no visible window has that corner. An unknown word leaves the rectangle as it is.
- `dispose_dialog` (`runtime/dialog.c`): CloseDialog leaves the item list to the program, which may open another dialog with the same handle. Only DisposeDialog frees it.
- `item_extent` (`runtime/dialog.c`): What an item covers: the frame around editable text lies outside its rectangle.
- `alert_common` (`runtime/dialog.c`): An unset or zeroed alert stage shows the default alert.
- `l_dodraw` (`runtime/list.c`): A list made with drawing off has a hidden scroll bar until drawing is turned on.
- `bar_rect` (`runtime/list.c`): The bars lie outside the list's view, so with both of them the corner is free for a grow box already. A list with one bar and a grow box gets a shorter bar. Apple does not document which bars LNew shortens.
- `te_new_shared` (`runtime/te.c`): The record a dialog's textH points to. It holds no text of its own: its text handle is the handle of the edit item it is on, so programs that call TextEdit on it change the item.
- `t_TEScroll` (`runtime/te.c`): TEScroll moves the text within the view rectangle and draws what comes into view.
- `dark_pixels` (`tests/runtime_dialog_test.c`): TEScroll moves the text on the screen at once: programs with a scroll bar or rolling credits rely on it and do not call TEUpdate afterwards.
- `auto_scrolls` (`runtime/te.c`): Automatic scrolling is off until TEAutoView turns it on, and TESelView does nothing while it is off. The setting lives in a handle at the record's `hDispatchRec`, as on a Mac, so the visible fields keep their meaning.
- `show_selection` (`runtime/te.c`): TESelView brings the start of the selection into view, not its end. TESetSelect and TEDelete do not scroll: Inside Macintosh leaves that to TESelView, also when automatic scrolling is on.
- `t_DialogDispatch` (`runtime/dialog.c`): The high byte of the selector counts the words of arguments, so a call that is not supported takes them off the stack and returns `paramErr`.
- `t_TEDispatch` (`runtime/te.c`): TEFeatureFlag reports every optional feature as off, also after a request to turn it on, and TECustomHook installs nothing. A record made by TENew has one style, so there TESetStyle and TEReplaceStyle change all of the text. TEGetHeight counts lines from 1 and includes both the first and the last.
- `styles_write` (`runtime/te_style.c`): The style runs live in the record's `TEStyleRec`, where programs read them, and nowhere else. They are written back with neighbours of the same style joined and unused styles dropped, so a style's index can change with any edit.
- `insertion_style` (`runtime/te_style.c`): Typed text takes the style that TESetStyle left for an empty selection, else that of the first character it replaces, else that of the character before it.
- `copy_to_scrap` (`runtime/te.c`): Copying from a styled record also puts `TEXT` and `styl` on the desk scrap, and only TEStylePaste reads the styles back. Copying from a record with one style leaves the desk scrap alone, as Inside Macintosh says, so TEStylePaste then still pastes what the desk scrap holds.
- `clipboard_replaced` (`runtime/misc.c`): `styl` is not found while the host's clipboard holds text that another application put there, because its offsets describe the program's own text.
- `fitting` (`runtime/te.c`): Text that would take a record past 32767 bytes, the most its 16-bit selection can describe, is cut off at the end.
- `keep_fixed_lines` (`runtime/te.c`): A program can fix a line's height by setting bit 15 of its `lhHeight`; the height then stays until the line's breaks change or TESetText replaces the text, and the ascent is still measured. Inside Macintosh: Text does not mention the bit. A reviewer quoted it from a transcription of another Apple reference that could not be opened here.
- `measure_lines` (`runtime/te.c`): A line is as high as its largest ascent and its largest descent with leading together, which can be more than any one of its styles needs.

## Consequences

Calling TextEdit on a dialog's record edits the dialog item.
