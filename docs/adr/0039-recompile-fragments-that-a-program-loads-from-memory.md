# 39. Recompile fragments that a program loads from memory

Status: accepted. Recorded 2026-12-29.

## Context

Some PowerPC programs keep small PEF containers in resources, load them with `GetMemFragment` and call them through the transition vector it returns. The recompiler sees only the program's own container, so these calls stopped the run.

## Decision

A project names the resource type in `[[ppc.fragment]]`. Its containers are recompiled with the program and matched to loaded bytes, as [ADR 7](0007-recognise-code-that-appears-only-at-run-time.md) does for 68k modules.

- `load_fragments` (`centris/ppc/gen.py`): The code of a fragment has a fixed guest address after the program's data, because recompiled functions are named and found by address. Its data has none: it is analysed at address 0, so every address in it is an offset. Its imports are numbered after the program's.
- `_find_toc` (`centris/ppc/analyze.py`): A fragment may have no main and only export symbols, so the TOC pointer comes from the first transition vector that can be reached from outside. The program itself still needs a main.
- `fragment_loaded_at` (`runtime/ppc_fragments.c`): The whole container must match, unlike a 68k module, whose data the program may change. Bytes after the last section are ignored.
- `new_data` (`runtime/ppc_fragments.c`): Each new connection gets its own data in the heap, freed when the connection closes.
- `connect` (`runtime/ppc_fragments.c`): A private copy (load flag 4) always makes a new connection, which no later load or find sees. Otherwise an open shared connection to the same container at the same address is used again and counted; the find flag does not count it.
- `connect` (`runtime/ppc_fragments.c`): Bytes that match nothing give `cfragFragmentFormatErr` and one warning, not a stop, so that the program can take whatever path it has for a fragment that does not load. An initialisation routine that fails gives `cfragInitFunctionErr` for the same reason.
- `ppc_close_all_connections` (`runtime/ppc_fragments.c`): When the program ends, the termination routines of open fragments run before the program's own.
- `PEF.exports` (`centris/formats/pef.py`): Only read for loaded fragments, so an export table it cannot read cannot stop the build of a program that never needed it. A re-exported import gives the address of the import itself.

## Consequences

A container that the program unpacks or changes before loading it is not recognised. A fragment that imports from the program or from another fragment is not bound to it: such an import counts as missing, and stops the program when it is called.
