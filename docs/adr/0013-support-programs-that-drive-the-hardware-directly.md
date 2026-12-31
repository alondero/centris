# 13. Support programs that drive the hardware directly

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Some programs bypass the Toolbox: they write to screen memory, fill the sound buffer or relink system queues.

## Decision

Low memory and the screen hold real data. Screen pages stay below 16 MB while they fit, and the runtime compares pages to notice writes made without a QuickDraw call.

- `init_lowmem` (`runtime/core.c`): The sound hardware's buffer is allocated although nothing plays it, because drivers written to the hardware fill it.
- `init_lowmem` (`runtime/core.c`): The volume starts at 7: programs that mix their own sound are silent at volume 0.
- `t_SwapMMUMode` (`runtime/extras.c`): There is no memory management unit, cache or power manager to manage; the calls only report.
- `t_SwapMMUMode` (`runtime/extras.c`): A program switches to 32-bit addressing to reach the screen itself.
- `px_alloc_screen` (`runtime/pixels.c`): A display page. Programs that write to the screen themselves often do so with 24-bit addresses, as they could on a Mac, so a page goes into the screen area below 16 MB while it fits there.
- `note_screen_writes` (`runtime/plat_host_posix.inc`): Drawing done straight into screen memory is looked for at most once a frame.
- `note_screen_writes` (`runtime/plat_host_win32.inc`): Look for drawing done straight into screen memory, at most once a frame.
- `vbl_sync_links` (`runtime/tasks.c`): The queue is also visible to programs: the header at LM_VBLQueue (flags, head, tail) and the link in each task name the installed tasks in order.
- `wm_screen_open` (`runtime/wm.c`): Windows own their pixels here, but a Mac program may take the screen's address from the main GDevice and draw there.
- `wm_screen_close` (`runtime/wm.c`): When a mode change or flip has replaced the page since it was opened, nothing is carried back: the new page was drawn afresh.
- `wm_screen_written` (`runtime/wm.c`): Whether the page a full-screen window shares has changed since the last call. A program that writes to screen memory makes no call that would mark the window as drawn, so the page is compared. Only pages below 16 MB are: those are the ones such programs can write to with 24-bit addresses, and comparing the page of a large deep screen takes most of a frame.
- `wm_note_pixels_drawn` (`runtime/wm.c`): QuickDraw reaches the page wherever it lies. A program that draws through its own port or pixel map on the screen marks no window, so the drawing itself is noted and `wm_screen_written` reports it.
- `wm_screen_open` (`runtime/wm.h`): A program that writes to the screen itself: between open and close the display draw page holds the whole screen, and what the program changes in it goes to the windows it is in.

## Consequences

The comparison costs time, so it runs at most once a frame. Above 16 MB only drawing through QuickDraw is seen, not writes a program makes itself.
