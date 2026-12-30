# 25. Show menus natively and keep the Mac records

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Native menus work better on a desktop, but programs read and change Mac menu records.

## Decision

The Mac records are the source. The native bar and pop-ups are built from them, and a native choice is reported as a click in the menu bar.

- `t_InsertMenu` (`runtime/menu.c`): Menus inserted with beforeID -1 are not in the bar, but are opened by an item of another menu.
- `HMENU_CMD` (`runtime/menu.c`): A key equivalent of $1B marks a hierarchical item, whose mark is then the submenu's ID; $1C..$1F say something about the item's script or icon.
- `menu_select` (`runtime/menu.c`): A choice from the native menu bar reaches the game as a click in the menu bar.
- `menu_load` (`runtime/menu.c`): A menu from a 'MENU' resource is that resource's handle: loading it again finds the same menu, so a program may fetch a menu that is already in the bar and change it.
- `menu_bar_handle` (`runtime/menu.c`): The menu bar handle holds the menus of the bar and then, if there are submenus, a zero and the submenus.
- `t_InvalMenuBar` (`runtime/menu.c`): A Mac redraws the bar at the next event; here it is redrawn at once.
- `menu_popup_select` (`runtime/menu.c`): A pop-up menu drops down from its control as a Windows list does, never covering it. Releasing the press on an item picks it; releasing anywhere else leaves the list open for a click, which picks the item under it, or nothing if it lands elsewhere or Escape is pressed. Headless runs lay the list out below the control with ITEM_H rows.
- `mDrawMsg` (`runtime/menu.c`): A pop-up menu is shown on a screen-sized overlay copied from the current screen. Standard menus are drawn by the runtime; custom 68k 'MDEF' resources are recompiled and called with the Menu Manager messages (mSizeMsg, mPopUpMsg, mDrawMsg, mChooseMsg).
- `warn_missing_mdef` (`runtime/menu.c`): A pop-up menu whose 'MDEF' was not recompiled, such as any 68k one in a PowerPC program, is drawn as a standard menu if it has items. Without items there is nothing to choose, so it does not open. Both are reported once in the log.
- `popup_track` (`runtime/menu.c`): A scripted click delivers its mouse-down and mouse-up together: if the release that belongs to the click is still queued, it ends the menu as soon as it opens.
- `popup_track` (`runtime/menu.c`): A menu opened without a press in progress stays up until the next click or Escape.
- `plat_popup_menu` (`runtime/plat_host_win32.inc`): The list drops down below the control (above it near the bottom of the desktop) and never covers it, with the current item ticked. Released where it was pressed, it stays open for a click.
- `test_menu_bar_strip` (`tests/runtime_display_test.c`): The bar is as tall as MBarHeight says, and hidden when that is 0.
- `test_menu_bar_keeps_ports` (`tests/runtime_display_test.c`): The current port, the Window Manager port and their clips belong to the program: none of it changes, and none of it limits where the bar is painted.
- `test_menu_bar_keeps_window_content` (`tests/runtime_display_test.c`): A window that starts below the menu bar keeps its first rows, and so does a window with pixels of its own that the user has dragged up into the bar's rows.
- `t_InsertResMenu` (`runtime/menu.c`): The names of all open files' resources of the type go in alphabetical order after the item, except names that start with a period or a percent sign. They are literal text: `;`, `(` and `/` mean nothing in them.

## Consequences

The Mac menu bar strip on the screen carries no titles.
