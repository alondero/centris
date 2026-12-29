# 9. Recognise PowerPC linker glue and get-PC idioms

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

PowerPC programs reach other functions through linker-made stubs and transition vectors, and read the program counter with a branch-and-link to the next instruction.

## Decision

The analysis matches the exact stub sequences below. Instructions that only manage caches, translation or branch hints do nothing.

- `_find_glue_stubs` (`centris/ppc/analyze.py`): Regular stubs are six instructions: `lwz r12,disp(r2); stw r2,20(r1); lwz r0,0(r12); lwz r2,4(r12); mtctr r0; bctr`.
- `_find_glue_stubs` (`centris/ppc/analyze.py`): The generic transition vector stub is `lwz r0,0(r12); stw r2,20(r1); mtctr r0; lwz r2,4(r12); bctr`.
- `_find_glue_stubs` (`centris/ppc/analyze.py`): The linker puts its glue after the program's own functions.
- `_find_functions` (`centris/ppc/analyze.py`): `bcl`/`bcla 20,31,$+4` is the get-PC idiom, not a call.
- `_find_functions` (`centris/ppc/analyze.py`): Offset 0 always starts a function. Code before the first function that anything refers to is unused, but it is kept, so the functions stay a partition of the code.
- `_analyse_switches` (`centris/ppc/analyze.py`): The table's address is either r2 plus a constant or a pointer loaded from the TOC. Without a `cmplwi` the table ends at the first word that is no relocated pointer into the function. That form needs an `lwzx` before the `bctr`, which tells it from a tail call.
- `_X_NONE` (`centris/ppc/decode.py`): Cache/TLB control treated as no-ops by the runtime (dcbz is emitted separately).
- `emit_insn` (`centris/ppc/emit.py`): `bl`/`b $+4` and `bcl 20,31,$+4` set LR and fall through.
- `ppc_call_tvector` (`runtime/core_ppc.c`): A call through the transition vector in r12 (the linker's pointer-call glue): a transition vector is the pair [code address, TOC value for r2].
- `ppc_arg` (`runtime/core_ppc.c`): Argument i of the import being called: the first eight are in r3..r10, later ones are in the caller's stack frame, after its 24-byte linkage area and the slots reserved for the first eight.
- `guest_init_registers` (`runtime/core_ppc.c`): Trap handlers take their arguments from a 68k stack; it only ever holds bridge frames.
- `rt_poll_counter` (`runtime/core_ppc.c`): Recompiled PowerPC code does not poll: the game reaches the event loop through imports.
- `ppc_branch_cond` (`runtime/ppc.h`): Evaluate a bc/bclr/bcctr BO field (hint bits are ignored).
- `ppc_custom_NewRoutineDescriptor` (`runtime/ppc_custom.c`): Every ProcPtr in this PPC image is already a transition vector.

## Consequences

A get-PC branch is never treated as a call. Caches do not exist here, so ignoring their control instructions is correct rather than approximate.
