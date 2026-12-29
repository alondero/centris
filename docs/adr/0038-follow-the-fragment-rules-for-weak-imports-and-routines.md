# 38. Follow the fragment rules for weak imports and initialisation

Status: accepted. Recorded 2026-12-29.

## Context

The Code Fragment Manager binds a PowerPC program's imports before it starts, runs the fragment's initialisation routine before main and its termination routine at the end. A program tests a weak import's address before it calls it. Until now every import had a non-null address, the routines never ran, and one name imported from two libraries stopped the build.

## Decision

- `PEF.symbols` (`centris/formats/pef.py`): An import is weak when its own symbol class says so or when its library is a weak import as a whole. Programs use both; a weak library's symbols carry no flag of their own.
- `ppc_clear_absent_weak_imports` (`runtime/core_ppc.c`): A weak import without an implementation gets a null address, also when a real Mac had the library, because the program then takes the path it has for a Mac without it. This happens at start and not in the generated data, because hooks may still bind the name. An import that is not weak still stops the program when it is called.
- `rt_import_names` (`centris/ppc/gen.py`): The same name from two libraries is two imports with one implementation. The runtime looks imports up by name only.
- `guest_start` (`runtime/core_ppc.c`): The initialisation routine gets an init block that names the program's file, with zero for the context, closure and connection. An error result stops the program, as the launch would fail.
- `guest_finish` (`runtime/core_ppc.c`): The termination routine runs once, when main returns or at `ExitToShell`. It does not run when the host stops the program (the end of a script, a fatal error).
- `survey` (`centris/survey.py`): An absent weak import is listed as `weak` and is not counted as missing.

## Consequences

A program with optional libraries starts without stubs for them. Giving such a library's calls an implementation later changes which path the program takes. Fragments that the program loads from memory follow [ADR 39](0039-recompile-fragments-that-a-program-loads-from-memory.md); no other container is loaded.
