# 7. Recognise code that appears only at run time

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Some programs unpack code into the heap, and some write small stubs that jump to real code. The recompiler cannot see either.

## Decision

Declared modules are recompiled once and matched to loaded copies by their instructions. Short glue is interpreted, but only in the known forms below. Anything else stops the run and saves the block so that the project can declare it.

- `module_lookup` (`runtime/core_m68k.c`): The function at `addr` in a copy of a recompiled module, wherever the program loaded it. Only a function whose first instruction is there is worth comparing, so a miss costs little.
- `unknown_code` (`runtime/core_m68k.c`): A program that unpacks its own code leaves nothing for the recompiler to find beforehand. Save the block it called so the project can name it as an [[m68k.module]].
- `glue` (`runtime/core_m68k.c`): Glue is a few instructions that a program or its libraries write into data while they run, only to reach real code. With `run` clear, `glue` only checks that every instruction from `pc` has one of these forms:
  - THINK C sends an object message with `jsr -n(a5)`. The address holds a branch to `jsr resolver(a5); jmp (a0)`. The resolver, ordinary recompiled code, reads the selector from the caller's `jsr` and leaves the method's address in A0.
  - A callback or trap patch in the heap is `bsr.s past; dc.l routine; past: movea.l (a7)+,a1; movea.l (a1),a1; jmp (a1)`, or an address pushed and reached with `rts`.
- `rt_tail_jump` (`runtime/core_m68k.c`): Indirect JMP leaving the current function: a tail call when the target is a known function, otherwise a return into some caller's continuation.
- `guest_start` (`runtime/core_m68k.c`): An address no recompiled function owns unwinds every caller and arrives here.
- `rt_module_base` (`runtime/cpu.h`): `rt_module_base` is the load address of the code module being entered.
- `rt_module_base` (`runtime/runtime.h`): Recompiled position-independent code that the program loads into the heap itself. The program's copy is recognised by its instructions (`code` holds the bytes of `ranges` one after another); offsets are from the start of the module.
- `module_code` (`tests/runtime_system_test.c`): A module whose bytes 4 to 7 the program changes after loading it: only the rest identifies it.

## Consequences

There is no general 68k interpreter. New glue forms are added one at a time.
