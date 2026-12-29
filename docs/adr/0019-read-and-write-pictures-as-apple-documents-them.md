# 19. Read and write pictures as Apple documents them

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Picture opcodes have implicit sizes and state that are easy to get wrong.

## Decision

Playback starts from fixed colours, and recording emits the state opcodes that playback needs.

- `pict_bits` (`runtime/qd.c`): BitsRect and BitsRgn pixel data is always unpacked.
- `qd_draw_picture` (`runtime/qd.c`): A picture starts in black on white, whatever the port's colours are.
- `picrec_rrect` (`runtime/qd.c`): RRect opcodes carry only a Rect; the oval size comes from the OvSize state opcode.
- `picrec_pixpat_op` (`runtime/qd.c`): Serialize a PixPat as a PICT pixel-pattern opcode (Listing A-1). Monochrome patterns fall back to the matching old-style pattern opcode.
- `qd_draw_picture` (`runtime/qd.c`): An opcode that is reserved or not understood is skipped, as Table A-2 of Imaging With QuickDraw gives its size. The exceptions are $0017 to $0019, whose size the table calls not determined. What follows them cannot be found, so drawing ends there with a warning and keeps what was drawn before.

## Consequences

A picture draws the same whatever colours the destination port has.
