# 31. Diagnostics that tell drawing from recolouring

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

On an indexed screen a pixel can change because it was drawn or because its colour table entry changed.

## Decision

The pixel watch compares raw values around every system call. Logs are plain ASCII.

- `log_sanitized` (`runtime/core.c`): Mac Roman text reaches the log from window titles and file names, so the log is kept to ASCII.
- `rt_watch_check` (`runtime/core.c`): A pixel whose raw value moved was drawn; one that kept it was recoloured through the colour table. A change found before a call was made by the program itself since the previous one.
- `t_QDError` (`runtime/qd.c`): Few calls here can fail, so few set the error: report it once rather than after every later call.
- `rt_watch_active` (`runtime/runtime.h`): Watch one Mac screen pixel and log the call that changes it (script command `watchpixel`). rt_watch_check runs before (after = 0) and after (after = 1) every system call.
- `test_watch_pixel` (`tests/runtime_display_test.c`): The pixel watch names the call that changed a screen pixel, and tells a draw from a colour table change and from a direct write by the program.

## Consequences

Changes made directly by the program are reported at its next system call.
