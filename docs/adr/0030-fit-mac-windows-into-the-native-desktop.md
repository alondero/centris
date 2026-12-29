# 30. Fit Mac windows into the native desktop

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Native frames, menu bars and focus rules change where a window's content can be, and a Mac program expects exact positions.

## Decision

Native chrome moves the origin of the Mac screen on the desktop, never the Mac window. User actions reach the program as the matching Mac clicks.

- `rt_main` (`runtime/main.c`): On POSIX the runtime runs on a thread with a large stack, matching the 64 MB stack the Windows executable reserves at link time.
- `runtime/plat_host_posix.inc`: Every Mac window is an SDL window showing that window's own pixels, scaled. The main window reserves `MBAR_H` Mac pixels at the top for the game's menu bar. Drop-down and pop-up menus are drawn over the owning window so that they work on X11 and Wayland alike. Mac global mouse coordinates map onto each window's content directly, so native window placement is only cosmetic.
- `control_char_sc` (`runtime/plat_host_posix.inc`): Control characters delivered as text on the Mac but not through SDL_TEXTINPUT.
- `window_metrics` (`runtime/plat_host_posix.inc`): The texture holds the window content below the main window's menu bar; it is scaled by the integer UI scale when windowed, or fitted to the full-screen window.
- `place` (`runtime/plat_host_posix.inc`): When native chrome or the desktop edge pushes the main window, the Mac screen origin moves.
- `menu_mouse` (`runtime/plat_host_posix.inc`): While the button is down SDL reports the mouse relative to the window with the keyboard focus, which need not be the one with the menu.
- `SUBMENU_LEAVE_MS` (`runtime/plat_host_posix.inc`): The delay is long enough to cross a corner of the parent on the way to the submenu.
- `show_menu_list` (`runtime/plat_host_posix.inc`): When the pointer moves quickly, the last position is not skipped to: a submenu item on the way must not be missed.
- `handle_sdl_event` (`runtime/plat_host_posix.inc`): X can report a size the window had before the program's own resize, late enough to look like the user's. The size expected then follows and settles it.
- `script_modifier` (`runtime/plat_host_posix.inc`, `runtime/plat_host_win32.inc`): A modifier key changes the state later events carry; like on a Mac it is not an event itself.
- `runtime/plat_host_win32.inc`: `plat_sdl.c` or `plat_win32.c` includes this file and selects the presentation backend. Every Mac window is a native window whose client area shows that window's own pixels, scaled. Mac global (h, v) maps from the Mac screen origin on the desktop: the main window's client origin after native chrome, shifted for a main window that does not sit at (0,0). Native chrome never moves the Mac window frame; it moves the screen origin, so secondary windows stay aligned with the main window's content and a screen-covering window still matches the display bounds. The main window carries the game's menus as a native menu bar and owns the windows in front of it in the Mac window list, so panels and dialogs stay above it. Windows keeps an owned window above its owner, so a window that belongs behind the main window has no owner (see `plat_win_order`).
- `panel_window` (`runtime/plat_host_win32.inc`): Native frames for the Mac window kinds: the main window is an application window, whose close button runs the game's own Close or Quit (see sync_close_box and WM_CLOSE); dialog-style windows are captioned popups, with a close button only if the Mac window has a close box; document windows are tool windows, resizable if they have a grow box.
- `apply_title` (`runtime/plat_host_win32.inc`): Mac windows with a dialog-box frame have no title bar, so their title was never shown; natively they get a caption and carry the game's name. A borderless panel has no caption and no title.
- `place` (`runtime/plat_host_win32.inc`): Move and size the native window so its client area covers the Mac content, allowing for the frame, the menu bar (which may wrap) and a scaled position that is off by less than a pixel.
- `place` (`runtime/plat_host_win32.inc`): The Mac window stays where it is; the native frame pushes the screen origin instead.
- `place` (`runtime/plat_host_win32.inc`): For a secondary window whose native frame was kept on the desktop, the Mac window moves with its client area.
- `reposition_after_origin_change` (`runtime/plat_host_win32.inc`): Every window follows the Mac screen origin. Re-place the others when the main window's native chrome or the user moves it; guard against re-entering from one of those placements.
- `game_menu_choice` (`runtime/plat_host_win32.inc`): The close button, Alt+F4 and the window menu's Close follow the Mac close box, except on the main window: it is the application's window, so it can always be closed (see WM_CLOSE).
- `sync_close_box` (`runtime/plat_host_win32.inc`): The native close button works when there is something for it to do: the Mac window has a close box, or it is the main window and the game's Game/File menu offers Close or Quit.
- `sync_renderer_output` (`runtime/plat_host_win32.inc`): Resize notifications can arrive through the Win32 proc while SDL's renderer still has the old output size, so make the renderer track the actual client area before presenting.
- `blit` (`runtime/plat_host_win32.inc`): Paint only the margins around the presented pixels. Filling the whole client first leaves the unbuffered clear visible between FillRect and StretchDIBits, flashing the background colour.
- `fill_popup` (`runtime/plat_host_win32.inc`): DeleteMenu also destroys the submenus, which are filled again with their parent.
- `rebuild_menubar` (`runtime/plat_host_win32.inc`): The Apple menu (titled with the Apple character) becomes Help, at the end as on Windows.
- `rebuild_menubar` (`runtime/plat_host_win32.inc`): The native menu bar stays attached in full-screen too: menu-driven games need it.
- `host_moved` (`runtime/plat_host_win32.inc`): Dragging the main window moves the Mac screen origin and its secondary windows with it.
- `host_resized` (`runtime/plat_host_win32.inc`): The game resizes its windows itself (GrowWindow then SizeWindow), so a native resize is handed over as a click in the grow box.
- `wndproc` (`runtime/plat_host_win32.inc`): No Mac close box to click: close the main window the game's own way, Close in its Game or File menu while a document is open, otherwise Quit.
- `plat_attach_console` (`runtime/plat_host_win32.inc`): A GUI program has no console; started from one, its traces and test output still go there.
- `plat_win_read_pixel` (`runtime/plat_host_win32.inc`): SDL 2.0.20's Direct3D 11 renderer binds a newly selected target only while flushing a draw.
- `HOST_BACKEND_SDL` (`runtime/plat_sdl.c`): On Windows the SDL backend drives native Win32 windows and menus through SDL. On other systems the host implements presentation and input itself with SDL2.
- `HostEvent` (`runtime/runtime.h`): A mouse-down from a native window names that window (win); a native close button, resize or menu choice also names the window part it stands for and its answer (result).
- `host_sync` (`runtime/wm.c`): A front dialog with a modal frame disables the real windows behind it while ModalDialog runs for it (any dialog does so as long as it is in front, for games that set wm_all_dialogs_modal). The frame alone does not, before the call or after it returns: a program may show such a dialog as a message and poll Button and GetMouse for a click in the window behind it, which a Mac delivers. Windows are enabled before and disabled after the dialog is shown or hidden, so activation stays with us.
- `wm_host_activated` (`runtime/wm.c`): A click behind a dialog with a modal frame gives the native window the focus but does not reorder the Mac windows: only the program does that, and one that polls the mouse expects its message to stay in front.
- `order_native_windows` (`runtime/wm.c`): The native windows are stacked like `LM_WindowList`: a program may show its next main window behind the title screen and count on it being covered. The order is applied before windows are shown, so that a new one appears in its place, and again after, because SDL shows a window on top.
- `plat_win_order` (`runtime/plat_host_posix.inc`): SDL can only raise a window, and raising can take the focus. The host remembers the order it left the windows in and raises only those that are out of place, the front one last. When the user's click caused the change, the window manager has already raised the front window.
- `focus_follows_restacking` (`runtime/plat_host_posix.inc`): A window manager may give the focus to a window that is shown or raised behind the front one. That is not the user choosing it, so it does not reorder the Mac windows. A click still does.
- `plat_win_order`, `show_in_place` (`runtime/plat_host_win32.inc`): `ShowWindow` puts a window on top even without activating it, so a window that is not to be activated is shown through `SetWindowPos` with its place in the order kept.
- `follow_main_minimised` (`runtime/plat_host_win32.inc`): Windows hides owned windows with their minimised owner. Windows behind the main window have no owner, so they are hidden here. Restoring the main window can activate it and so change which windows it owns, and Windows then forgets the ones it hid. Every window that should be visible is therefore shown again here.
- `keep_modal_frame_above_main` (`runtime/plat_host_posix.inc`): Dialogs with a modal frame are transient for the main window while they are in front of it, so a click on it does not cover them. Win32 has owned windows for this. SDL cannot undo it, so under a window manager such a dialog stays above the main window if the program later sends it behind.
- `tests/runtime_window_order_test.c`: Wine's X11 driver restacks windows on exposure, so under Wine this test only passes with the null graphics driver.
- `main_window_moved` (`runtime/plat_host_posix.inc`): The twin of the Win32 `host_moved`: when the window manager or the user moves the main window, the Mac screen origin and the other windows follow. The move that frames the main window counts too: the window stays where the window manager put it, since moving it back could push its title bar off the desktop, and the others line up with where its content is.
- `put_back_after_framing` (`runtime/plat_host_posix.inc`): An X window manager adds the frame when a window is shown and pushes its content down and right by the size of the frame. The window is placed once more when that move is reported. A later move is the user's and is kept.
- `SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH` (`runtime/plat_host_posix.inc`): By default SDL drops the click that gives a window the focus. The Mac windows belong to one program, so a click in a window behind a dialog must reach it the first time, as on Win32.
- `tests/runtime_win32_present_test.c`: The Win32 presentation test checks that `blit` does not clear the presented pixels before `StretchDIBits` and still paints the surrounding margins. Its build redirects `FillRect` and `StretchDIBits` to recording stand-ins.

## Consequences

Secondary windows stay aligned with the main one. Workarounds for host libraries stay in the platform files.
