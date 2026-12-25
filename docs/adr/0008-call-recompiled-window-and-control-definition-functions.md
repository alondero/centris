# 8. Call recompiled window and control definition functions

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Programs ship their own `WDEF`, `CDEF` and `MDEF` code, written for 24-bit pointers and black-and-white ports.

## Decision

Definition functions are recompiled and called with the original messages and record layouts. Built-in definitions are used only for the standard resource IDs.

- `load` (`centris/m68k/gen.py`): A definition resource of zeros is a placeholder: the program writes a jump into it when it runs.
- `custom_cdef_value` (`runtime/control.c`): The high byte of contrlDefProc holds the variation on a 24-bit Macintosh; the low three bytes hold the definition code address.
- `cdef_entry_for_proc` (`runtime/control.c`): Resource IDs 0 and 1 are the built-in button and scroll bar definitions.
- `cdef_calc_region` (`runtime/control.c`): The 24-bit Control Manager passes calcCRgns; the high bit selects the indicator region.
- `rt_def_code` (`runtime/core_m68k.c`): Where to call a definition function whose resource was recompiled at `entry`. Some programs keep only a placeholder in the resource and write a jump to one of their own routines over its start once it is loaded; then that copy is the definition function.
- `custom_wdef_value` (`runtime/wm.c`): As on a 24-bit Macintosh, the high byte of windowDefProc carries the variation and the low three bytes the recompiled WDEF entry point.
- `wdef_entry_for_proc` (`runtime/wm.c`): Resource ids 0 and 1 are the built-in WDEFs.
- `calc_regions` (`runtime/wm.c`): A definition written for black-and-white ports finds the window through portBits.bounds. A colour port has grafVars, chExtra and pnLocHFrac there; the call only computes regions, so they can lend their place to the pixel map's bounds, where newer definitions look.
- `t_DragWindow` (`runtime/wm.c`): Native title bars move standard windows (wm_host_moved); a custom WDEF owns its drag region.
- `wm_drag` (`runtime/wm.c`): Standard desk-accessory windows still use native frames; custom definition windows own theirs.
- `test_custom_wdef` (`tests/runtime_def_test.c`): Resizing recalculates custom regions from the stable port rectangle, not from the previous content-region inset.

## Consequences

Windows with a custom definition own their frame and dragging; all others use native frames.
