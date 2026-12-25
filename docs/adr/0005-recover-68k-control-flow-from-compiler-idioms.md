# 5. Recover 68k control flow from compiler idioms

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Machine code does not mark functions, switch tables or data. Compilers of the period left recognisable patterns.

## Decision

The analysis recognises known idioms and emits exact C for them, and treats what it only suspects to be code as weak.

- `AZTEC_SWITCH_HELPERS` (`centris/m68k/analyze.py`): Aztec C runtime helpers in CODE 1 that read an inline case table after the JSR (offset in CODE 1 -> table kind). Used when the program was built with Aztec C.
- `__init__` (`centris/m68k/analyze.py`): Relocated references include callbacks whose address the code only stores.
- `inline_jump_table` (`centris/m68k/analyze.py`): The 68000 form doubles the index explicitly: `lea table(pc),An; add.w Dn,Dn; adda.w 0(An,Dn.w),An; jmp (An)`. The 68020 form scales it: `lea table(pc),An; adda.w 0(An,Dn.w*2),An; jmp (An)`.
- `inline_jump_table` (`centris/m68k/analyze.py`): BHI/BGT branch out when index > bound, making bound itself valid; BCC/BGE branch out when index >= bound, so bound is one past the end.
- `build_function` (`centris/m68k/analyze.py`): FBcc with a never-true condition (canonically FNOP) falls through; its nominal target lands inside the instruction itself.
- `emit` (`centris/m68k/emit.py`): The resync labels handle a callee that returned somewhere other than its call site, as `longjmp` does.
- `emit_function` (`centris/m68k/emit.py`): A goto added for a non-contiguous fallthrough may target an address that wasn't labelled during the first pass; a second pass with the final label set fixes it.
- `div_long` (`runtime/cpu.h`): 68020 DIVx.L and MULx.L. The extension word names the quotient or low register (bits 14-12) and the remainder or high register (bits 2-0); bit 11 is set for signed, bit 10 for a 64-bit dividend or product. On overflow the registers keep their values.
- `test_pc_indexed_word_offset_jump_table_with_carry_clear_bound` (`tests/test_library.py`): cmp.w #3,d0; bcc default means unsigned d0 >= 3, so the table has exactly entries 0..2 (unlike bhi, where the comparison value itself is valid).
- `test_length_prefixed_printable_data_that_decodes_as_link_is_rejected` (`tests/test_library.py`): 0x4e 'V' decodes as link.w #$5656,a6, but is really a 78-byte printable string.

## Consequences

A new compiler or idiom needs a new pattern. A wrong bound or a wrongly accepted data block corrupts the output, so each pattern has a test.
