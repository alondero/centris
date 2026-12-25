# 32. Check recompiled code against an emulator

Status: accepted. Recorded 2026-12-25.

## Context

Tests that compare our output with our own earlier output, or with values chosen while writing the emitter, passed with the
operands of 68k `sub` and PowerPC `subf` reversed. PowerPC `srawi`, `sraw` and `addic` also set the wrong carry unnoticed.

## Decision

Expected results come from something independent of this code, and need no copy of a real program.

- `Differential` (`tests/test_instructions.py`): The Unicorn emulator is the reference for instructions. It is a development
  dependency only; nothing we ship links to it.
- `run_one` (`tests/test_instructions.py`): Flags move in and out of Unicorn by instruction, because its register interface
  misses the PowerPC carry and overflow bits and reads 68k flags before they are computed.
- `UNICORN_GETS_WRONG` (`tests/test_instructions.py`): Unicorn 2.1.4 mishandles `asl` and `lsr` of a memory word. The
  hand-worked results in `test_memory_shifts_that_unicorn_gets_wrong` follow the 68k manual.
- `undefined` (`tests/test_instructions.py`): Inputs whose result the architecture leaves undefined never run.
- `expected_rgb` (`tests/sample_programs.py`): The sample programs' pictures are worked out from their drawing calls, not
  saved from a run.
- `_disk_image` (`tests/sample_programs.py`): The samples arrive as HFS images, which need no `unar`; Windows would have to
  download it.

## Consequences

Floating point is not compared yet. When Unicorn and this code disagree, the processor manual decides.
