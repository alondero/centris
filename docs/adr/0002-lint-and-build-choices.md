# 2. Lint and build choices

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Dense instruction tables and generated C do not fit the usual style limits, and generated files are large.

## Decision

Ruff exceptions are narrow and each has a reason. Generated code is split so that it can be compiled in parallel.

- `build` (`centris/build.py`): The game opens no console window; unit tests do.
- `_compile` (`centris/build.py`): The compile command is kept beside each object and compared. File times alone cannot tell
  that an object came from another Centris checkout or from other flags.
- `CHUNKS` (`centris/ppc/gen.py`): Generated code is split into this many files, so the C compiler can work on them in parallel.
- `pyproject.toml`: `E741` is off because single-letter names mirror the CPU manuals (`l`, `O` and `I` registers and fields).
- `pyproject.toml`: `SIM108` is off because ternaries are not always clearer in the instruction emitters.
- `pyproject.toml`: `RUF005` is off because list concatenation reads better than unpacking for command lines.
- `pyproject.toml`: `RUF059` is off because `struct.unpack` results are named for documentation even when unused.
- `pyproject.toml`: `E701` and `E702` are off in the instruction decoders. They are dense tables, where one opcode per line reads better than one statement per line.

## Consequences

Revisit an exception when the code it covers is rewritten.
