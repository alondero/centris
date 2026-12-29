# 10. One Toolbox for both processors, joined by a bridge

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

68k code passes arguments on the stack in Pascal order, PowerPC code in registers. Writing every Toolbox call twice would let the two drift apart.

## Decision

Handlers take 68k stack arguments. A PowerPC import either reads registers natively or is bridged onto a 68k-style frame. Calls back into the program use one function for both processors.

- `track_control` (`runtime/control.c`): Button action procedures take no parameters.
- `call_va` (`runtime/core_ppc.c`): PowerPC has one calling convention: arguments in r3..r10, result in r3.
- `guest_state_save` (`runtime/core_ppc.c`): The interrupted code may be using the stack below r1 (the "red zone"), so a callback starts 512 bytes lower.
- `ppc_import_bridge` (`runtime/core_ppc.c`): A PowerPC program names the system functions it calls (from InterfaceLib, MathLib and others). Each name is bound to a native function that takes its arguments in `ppc.r[3..]` or, through a bridge, to the 68k Toolbox trap handler. The bridge moves the register arguments onto a 68k-style stack in Pascal order. `ppc_imports.inc` lists the library's bindings; a game adds or overrides bindings from its init hook.
- `ppc_bridge` (`runtime/core_ppc.c`): The bridge calls a trap handler with the arguments from r3 up laid out as the Pascal stack frame it expects: a result slot, then the arguments left to right, the last one on top. Argument letters: `L` 32 bits, `W` 16 bits, `B` Boolean, `C` a character. The result is `V`, `L`, `W`, `B` or `C`.
- `runtime/ppc_imports.inc`: The file is included twice by `core_ppc.c`: once to declare the functions, once to build the lookup table.
  - `IMPORT_BRIDGE(Name, "args", 'ret')` calls the trap handler `t_Name` through the bridge. Argument letters: `L` 32 bits (pointers, handles, longs), `W` 16 bits, `B` Boolean, `C` a character. Result: `V` none, `L`, `W`, `B` or `C`.
  - `IMPORT_BRIDGE_AS(Name, Trap, ...)` does the same when the handler is named `t_Trap`.
  - `IMPORT_SELECTOR(Name, Trap, place, selector, "args", 'ret')` calls one routine of a dispatcher trap. On 68k the selector is part of the call's glue; a PowerPC program imports each routine by name. `SELECTOR_WORD` and `SELECTOR_LONG` push the selector above the arguments, `SELECTOR_D0` puts it in D0.
  - `IMPORT_PARAM_BLOCK(Name, Trap, op)` calls a File or Device Manager trap that takes a parameter block in A0 and returns its result in D0. `IMPORT_PARAM_BLOCK_PAIR(Name, Trap, op, selector)` binds `NameSync` and `NameAsync`. The operation finishes at once in both; the asynchronous one then queues its completion routine (ADR 0028), because a program may wait for it.
  - `IMPORT_NATIVE(Name)` calls `ppc_custom_Name`, which reads its arguments from `ppc.r[3..]` and leaves its result in `ppc.r[3]`.
  - A game binds further imports from its init hook with `ppc_import_bridge` or `ppc_import_register`.
- `LLastClick`, `TEGetPoint` (`runtime/ppc_imports.inc`): A 4-byte structure such as a `Point` is returned in r3, like `NumVersion` from `SndSoundManagerVersion`, and not through a hidden pointer.
- `ppc_custom_NGetTrapAddress` (`runtime/ppc_custom.c`): The trap table does exist for PowerPC programs, which compare a trap's address with that of `_Unimplemented` before they use it.
- `call_universal_trap` (`runtime/ppc_custom.c`): A PowerPC program may pass a trap's address to `CallUniversalProc`. The address stands for no transition vector, so the registered trap is called, with a frame or 68k registers laid out from the procedure information. A trap has no C calling convention; asking for one stops the program.
- `universal_parameter_count` (`runtime/ppc_custom.c`): A native routine gets its parameters in order whatever the convention says, a dispatched routine's selector first. The special cases do not describe their parameters, so all eight registers are passed on.
- `ppc_custom_Status` (`runtime/ppc_custom.c`): `Control` and `Status` copy 22 bytes, all of `csParam`, to the parameter block; `Status` copies them back.
- `IMPORTS_STANDING_FOR_A_TRAP`, `NOT_CALLED_FROM_POWERPC` (`tests/test_trap_coverage.py`): Every implemented trap has a PowerPC import of its name, a list of the imports that stand for it, or the reason why PowerPC code never calls it. A new handler must be put in one of the three.
- `guest_call` (`runtime/runtime.h`): Call a Pascal-convention routine of the game (a ProcPtr the game handed to the Toolbox). args has one letter per argument, in declaration order: L = 32 bits, W = 16 bits, B = Boolean; ret is V (none), L, W or B. Works for 68k and PowerPC programs.
- `guest_call_c` (`runtime/runtime.h`): The same for a C-convention routine: the caller removes the arguments and the result is in D0.
- `guest_state_save` (`runtime/runtime.h`): Calls made from "interrupt" context (sound completion, timers) must not disturb the registers of the code they interrupt.
- `ppc_import_register` (`runtime/runtime.h`): Bind an InterfaceLib/MathLib import to a native function taking its arguments in ppc.r[3..].
- `ppc_import_bridge` (`runtime/runtime.h`): Bind an import to a Toolbox trap handler; args/ret as for guest_call.
- `param` (`tests/runtime_def_test.c`): The simulated definition functions use the same Pascal stack layout as a recompiled 68k resource. On entry the stack holds the return address, param, message, object, variation and then the caller's long result slot. They finish as compiled Pascal does, by removing the arguments and leaving the stack at the result slot.

## Consequences

The 68k register file exists in PowerPC builds too. Callbacks must save and restore the state of the code they interrupt.
