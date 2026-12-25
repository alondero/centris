# 4. One guest address space, with pixels above 24 bits

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Recompiled code holds absolute addresses, and 68k programs of the time kept flags in the high byte of a pointer. Modern displays need more pixel memory than fits below 16 MB.

## Decision

`centris/layout.py` is the only source of addresses. Ordinary 68k accesses are masked to 24 bits; pixel accesses go through separate helpers that are not, so the pixel arena can lie above 16 MB.

- `STRS_BASE` (`centris/layout.py`): `STRS_BASE` holds the Aztec C string pool (`STRS` resource).
- `CALLBACK_RET` (`centris/layout.py`): `CALLBACK_RET` is the sentinel return address for calls from the host into the guest.
- `IMP_BASE` (`centris/layout.py`): Imported PowerPC symbols get pseudo transition vectors from `IMP_BASE` up.
- `ADDR_MASK_24` (`runtime/cpu.h`): 68k programs run on a 24-bit Macintosh, whose pointers may carry flags in the high byte. While one has switched to 32-bit addressing (SwapMMUMode) it also reaches the pixels past 16 MB.
- `PX_RD8` (`runtime/cpu.h`): Pixel accesses also reach window pixels past the 24-bit space.
- `px_span` (`runtime/pixels.c`): Pixel addresses are used as they are: masking one with `ADDR_MASK` would move it into low memory.
- `guest_addr` (`runtime/qd.c`): Window, display and offscreen-GDevice pixels live in the pixel arena past the 24-bit Mac address space, so keep those addresses whole. Other guest addresses are masked like RD/WR.
- `test_pixel_arena_surfaces` (`tests/runtime_display_test.c`): Pixel arena addresses (LAYOUT_PIXELS_START and above) must survive the BitMap/PixMap and host-blitter paths; ADDR_MASK would truncate them into low memory.

## Consequences

Code that handles a pixel base address must use the pixel helpers. Masking one silently redirects it into low memory.
