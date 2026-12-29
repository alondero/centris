# 14. Give each Mac window its own pixels and a native window

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

On a Mac all windows share one screen and hide one another. On a modern desktop each should be a native window that can be moved and covered freely.

## Decision

Every window owns a pixel buffer, except the front full-screen window, which shares the display page. The coordinate records keep the screen-shaped values that programs expect.

- `ctl_new` (`runtime/control.c`): New controls are the frontmost hit target: the Macintosh control list is newest-first.
- `dialog_register` (`runtime/dialog.c`): NewCDialog is NewDialog: every window here has a colour port.
- `surface_from_bits` (`runtime/qd.c`): A window's port bitmap record is a copy of the screen's; drawing reaches the window's own pixels through wm_window_surface(), which also knows its depth and colour table.
- `port_origin` (`runtime/qd.c`): The origin comes from the Mac bitmap's own bounds. A window's surface is its private pixels, but local and global coordinates still relate through the screen-shaped bounds the Mac sees.
- `wm_window_surface` (`runtime/qd.h`): A window's bitmap draws into that window's own pixels (wm.c)
- `plat_win_create` (`runtime/runtime.h`): Native windows: one per Mac window, each showing that window's own pixels. Ids are 0 when headless. The main window carries the menu bar and, on Win32, owns those in front of it.
- `runtime/wm.c`: Each Mac window is a native window with a native frame, so the Mac frames, the desktop and window dragging are left to the host system. Native actions reach the game as clicks.
- `alloc_pixels` (`runtime/wm.c`): (Re)size a window's pixels, keeping what overlaps (converted by RGB) and making the rest white.
- `wm_screen_pixel_raw` (`runtime/wm.c`): A full-screen window is shown as the whole page, over every window behind it.
- `wm_draw_menu_bar` (`runtime/wm.c`): Paint the menu bar strip on the screen: white with a black line along the bottom, the titles being in the native menu bar. MBarHeight is 0 while a program hides its menu bar. It draws on the screen itself, so no port changes and windows with their own pixels are left alone.
- `drag_region` (`runtime/wm.c`): `DragGrayRgn` and `DragTheRgn` take their coordinates, clipping and result from the current port, as on a Mac. The outline is laid over what the windows show and never drawn into their pixels, so nothing is left behind, and an action procedure can draw while it is up. Where the pattern has a black pixel the outline inverts what is under it. The offset is pinned like `PinRect`, one pixel short of the right and bottom edges. Letting go outside the slop rectangle, not outside the limit rectangle, returns 0x80008000.
- `pick_fullscreen` (`runtime/wm.c`): Only the frontmost screen-covering window shares the display pages; any window behind it uses its own buffer at the display depth.
- `host_frame` (`runtime/wm.c`): The whole display page is shown, including any rows above the content.
- `wm_main_rank_hook` (`runtime/wm.c`): The main window carries the menu bar. By default that is the zoomable document window once there is one, before that the oldest visible window with a close box, and only failing those a panel. A game whose windows do not fit that pattern ranks them itself with wm_main_rank_hook (higher wins, 0 excludes the window, negative keeps the default).
- `layout` (`runtime/wm.c`): Windows never hide one another's pixels: a window sees its whole content while it is shown. Content that becomes visible (shown, or grown) is erased and added to the update region.
- `set_port_bounds` (`runtime/wm.c`): The port's bitmap keeps the Mac's screen-shaped bounds (local and global coordinates relate through them); drawing reaches the window's own pixels through wm_window_surface.
- `t_CalcVis` (`runtime/wm.c`): The routines a program calls after changing the window order itself. Windows here never cover one another's pixels, so there is no newly exposed content: only frames are drawn again.
- `default_aux_win` (`runtime/wm.c`): The auxiliary window record every window shares while it has no colours of its own: the standard content, frame, text, hilite and title bar colours.
- `wm_borderless_panel` (`runtime/wm.h`): An untitled `plainDBox` (proc 2) with no close box is a borderless overlay panel, not a dialog. It has no native title bar; other windows keep theirs.
- `test_fullscreen_and_flips` (`tests/runtime_display_test.c`): A full-screen window stops being full-screen when the mode no longer matches its bounds, and shares the new display page again when the mode returns.
- `test_fullscreen_and_flips` (`tests/runtime_display_test.c`): A maximized window starts below the menu bar but still uses the screen as its backing store. Games drawing directly through the screen PixMap must remain visible through it.

## Consequences

A window sees its whole content while it is shown, so covering and uncovering never cause updates. Local and global coordinates must be related through port bounds, not through the pixel buffer.
