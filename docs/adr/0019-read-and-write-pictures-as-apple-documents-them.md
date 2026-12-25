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

## Consequences

A picture draws the same whatever colours the destination port has.
