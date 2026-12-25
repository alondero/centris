# 15. Offer the desktop geometry and the standard Mac modes

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Programs enumerate display modes, and many insist on a standard Macintosh resolution or depth.

## Decision

The mode list holds the native geometry and every standard resolution that fits inside it, at every QuickDraw depth.

- `display_init` (`runtime/display.c`): The host's native geometry, with standard Macintosh resolutions that fit inside it.
- `display_set_mode` (`runtime/display.h`): The initial mode has the host's native screen geometry at `rt_game.screen_depth`. That is the work area in a desktop run, 640x480 headless, `rt_game.screen_w` x `screen_h` when fixed, or `--screen WxH`. The mode list adds the standard Macintosh resolutions that fit within it, at every QuickDraw depth (1, 2, 4, 8, 16 and 32 bits). Games and hooks enumerate modes with `display_mode_count` and `display_mode_info`, and switch with `display_set_mode` or `display_set_mode_index`. They double-buffer with `display_set_double_buffer`, `display_flip` and `display_flip_now`. A queued flip swaps the pages on the next 60 Hz tick while vblank locking is enabled, which is the default.
- `display_mode_id_for` (`runtime/display.h`): HasDepth returns mode identifiers of 0x100 and above.
- `qd_has_depth` (`runtime/qd.c`): A device set to monochrome goes only up to 8 bits.
- `screen_w` (`runtime/runtime.h`): The Mac screen covers the host desktop's work area (640x480 headless, or --screen WxH).
- `test_devices_and_gray` (`tests/runtime_quickdraw_test.c`): GetMaxDevice picks the largest intersection and favours the main device on ties.

## Consequences

Mode identifiers start at 0x100 so that they cannot be confused with a depth.
