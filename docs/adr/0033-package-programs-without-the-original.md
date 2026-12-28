# 33. Package programs without the original

Status: accepted. Recorded 2026-12-27.

## Context

An ordinary build embeds the original's resource fork, code and data, so it cannot be shared without sharing the original. Players
should be able to download a build and complete it with their own copy.

## Decision

`centris package` makes a build in which every byte string taken from the original is read at start-up from `original.dat`.

- `write_common` (`centris/gen.py`): The same symbols exist in both kinds of build. An ordinary build fills them with `.incbin`; a packaged one reserves zeroed memory in the same order and alignment, so `original.dat` is one block read to `rt_rsrc_fork` and the rest of the runtime cannot tell the difference. The application icon is original artwork, so its pixels are read the same way; the executable file itself has no icon.
- `_module_tables` (`centris/m68k/gen.py`): The instructions that identify a loaded module are the original's, so they go the same way.
- `rt_load_original` (`runtime/original.c`): It runs from `main.c`, before anything reads the memory, and accepts only the image the executable was built with, by size and CRC. A headless run never starts the importer.
- `import_original` (`centris/import_original.py`): The importer repeats the build's own extraction and code loading, so there is one implementation. It is frozen with PyInstaller because players have no Python.
- `assert_without_original`, `assert_plays_like` (`centris/package.py`): Packaging stops if the executable holds a varied 256-byte block of the original (a table that only counts, such as an identity mapping, proves nothing and is skipped), or if the completed package draws something other than the ordinary build.

## Consequences

The executable still contains the program's code translated to native instructions, which derives from the original. Whether to
publish it is the project owner's decision.
