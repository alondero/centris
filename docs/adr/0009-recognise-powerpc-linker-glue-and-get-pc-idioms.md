# 9. Recognise PowerPC linker glue and get-PC idioms

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

PowerPC programs reach other functions through linker-made stubs and transition vectors, and read the program counter with a branch-and-link to the next instruction.

## Decision

The analysis matches the exact stub sequences below. Instructions that only manage caches, translation or branch hints do nothing.

- `_find_glue_stubs` (`centris/ppc/analyze.py`): Regular stubs are six instructions: `lwz r12,disp(r2); stw r2,20(r1); lwz r0,0(r12); lwz r2,4(r12); mtctr r0; bctr`.
- `_find_glue_stubs` (`centris/ppc/analyze.py`): The generic transition vector stub is `lwz r0,0(r12); stw r2,20(r1); mtctr r0; lwz r2,4(r12); bctr`.
- `_find_glue_stubs` (`centris/ppc/analyze.py`): Some linkers put their glue after the program's own functions, others before them. The code ends at the first stub behind the last relocated code pointer; stubs before that are stepped over.
- `_find_shared_tails` (`centris/ppc/analyze.py`): An optimiser lets a function end by branching into another. A branch to a function's start is a tail call. A branch into its middle gets a function of its own there with all of the other function's code, because splitting that function would turn its loops into recursion.
- `_find_functions` (`centris/ppc/analyze.py`): `bcl`/`bcla 20,31,$+4` is the get-PC idiom, not a call.
- `_find_functions` (`centris/ppc/analyze.py`): Offset 0 starts a function when there is code. Code before the first function that anything refers to is unused, but it is kept.
- `_find_instructions` (`centris/ppc/analyze.py`): Compilers put traceback tables, constants and padding between functions. Words are followed from the main, initialisation and termination routines and the other transition vectors, and an unknown instruction there stops the build. Relocated pointers into the code are followed too, but not all of them point at code, so an unknown instruction behind one is an error only when a switch uses the pointer.
- `_find_instructions` (`centris/ppc/analyze.py`): A range that nothing reaches is kept when all its words decode and its branches lead to code. Otherwise the whole range is left out and the build names it: an unused function beside a traceback table goes with it, because the two cannot be told apart. A jump that the analysis could not follow into such a range stops the program with the address, as a jump to any unknown address does.
- `_analyse_switches` (`centris/ppc/analyze.py`): The table's address is either r2 plus a constant or a pointer loaded from the TOC. Without a `cmplwi` the table ends at the first word that is no relocated pointer into the function, which may be the next function's table or a transition vector. A case beyond that end stops the program with the case's address. That form needs an `lwzx` before the `bctr`, which tells it from a tail call.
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
