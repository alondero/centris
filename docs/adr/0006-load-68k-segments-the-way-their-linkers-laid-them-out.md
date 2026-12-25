# 6. Load 68k segments the way their linkers laid them out

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

68k programs use near and far `CODE` segments, compressed flat images and separate definition resources. Offsets are measured differently in each.

## Decision

The loader reproduces the final memory image at build time and starts the program after its own loading code has finished.

- `__init__` (`centris/m68k/program.py`): Custom definition functions are standalone 68k code resources. Recompile every MDEF, WDEF and CDEF in the application's resource fork, placing the segments in the code area after the CODE segments so the managers can call them like the Toolbox does.
- `__init__` (`centris/m68k/program.py`): Near-format jump-table offsets skip the four-byte header, even when they refer into a far-model segment. Far-format offsets are measured from the start of the segment (the first routine is normally at offset 0x28, immediately after the 40-byte header).
- `_load_flat` (`centris/m68k/program.py`): CODE 1's startup stores its own base at an A5 global before running the program.
- `_load_flat` (`centris/m68k/program.py`): The first relocated helper call in CODE 1 is the point where the original startup has finished loading and enters normal program initialization. Start there: the memory image above already contains everything the earlier decompression and relocation steps produce.
- `_apply_far_relocations` (`centris/m68k/program.py`): Both streams hold offsets the loader adds the base to; the linker leaves references below A5 (global data) negative and references above it (the jump table) positive. References into the segment itself count from the end of the header.
- `test_far_model_a5_relocations_add_a5_to_code_and_data_references` (`tests/test_library.py`): A far intersegment call is JSR absolute-long. Its operand is relocated by adding A5.
- `test_far_model_a5_relocations_add_a5_to_code_and_data_references` (`tests/test_library.py`): Global data lies below A5: the operand is a negative offset, relocated the same way.

## Consequences

The original loader is not run. Definition resources are recompiled together with the segments and called like Toolbox code.
