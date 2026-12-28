# 34. Compose the Mac screen in one window for touch

Status: accepted. Recorded 2026-12-28.

## Context

Android gives a program one surface and no window manager, while each Mac window is otherwise a native window (ADR 14). Mac programs
expect a mouse with a button, and many expect a keyboard.

## Decision

The SDL host has a second way to show windows, the stage: one SDL window that holds the whole Mac screen. `--touch` selects it on
Linux, so everything but the Java half is tested without a device.

- `stage_layout` (`runtime/plat_stage.inc`): The Mac screen is 640x480 unless `[runtime] screen` says otherwise, because 1990s programs were laid out for it and a larger one would make every target smaller. The keys take the space the screen leaves: columns at the sides in landscape, below it in portrait.
- `stage_menu_bar_covered` (`runtime/plat_stage.inc`): The menu bar normally lies on the Mac's top 20 rows. When a visible window reaches into them, the bar gets 20 rows of its own above the screen, so neither hides the other.
- `draw_frame` (`runtime/plat_stage.inc`): Windows get System 7 frames drawn here. A window definition the program supplies is not called for them, just as native frames replace it on the desktop.
- `finger_down`, `finger_up`, `touch_timers` (`runtime/plat_touch.inc`): A press waits 60 ms for a second finger, so that a pinch never clicks. A tap holds the button for at least 60 ms, since programs that poll `Button` would miss a shorter one.
- `make_button` (`runtime/plat_touch.inc`): Gestures become SDL mouse events, not Mac events, so menus, window dragging and pop-ups have one implementation. The position is rounded down: a finger inside a pixel is on that pixel.
- `pointer_mode` (`runtime/plat_touch.inc`): Direct touch cannot hover or hit small targets, so the Pointer key turns the screen into a trackpad with a visible pointer.
- `set_brief_key` (`runtime/plat_host_posix.inc`): On-screen keyboards report a key's press and release together. The key stays in `GetKeys` for at least 60 ms so that games that poll it see it.
- `press_chord` (`runtime/plat_host_posix.inc`): While the on-screen keyboard is up, letters are taken from SDL's text events, since it also makes up key presses for them. SDL for Android sends no text for a letter pressed with Control on a real keyboard, and an empty one with other modifiers. A key pressed with Command or Option is therefore typed by itself if no text comes within 60 ms.
- `plat_text_field` (`runtime/runtime.h`): A click in a TextEdit record or a dialog's text item raises the keyboard, and disposing of or deactivating the field lowers it. The call comes from the user's click and not from `TEActivate`, because many programs keep a field active while nobody means to type.
- `keyboard_up` (`runtime/plat_touch.inc`): SDL reports text input as active from the start on desktops, so the stage keeps its own record, and notices a keyboard dismissed by the system from SDL's event state.
- `tracking_event` (`runtime/plat_touch.inc`): Scripts go on while a menu is open or a window is dragged, since a scripted finger has to release what it holds.
- `surface_changed` (`runtime/plat_stage.inc`): Frames drawn while Android swaps the surface, on a turn of the device or a return to the app, are lost without an error. The stage redraws for 1.5 s after any window event, since a still Mac screen would otherwise stay black.
- `rest_in_background` (`runtime/plat_stage.inc`): The Mac's clock stops while the app is in the background. Android may end the app there without notice, so the program's changes to its own resource file are saved first.

## Consequences

Programs that draw their own text fields need the Keyboard key. The Win32 host has no stage. Headless runs do not use it.
