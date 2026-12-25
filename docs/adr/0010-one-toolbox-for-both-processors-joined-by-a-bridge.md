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
  - `IMPORT_NATIVE(Name)` calls `ppc_custom_Name`, which reads its arguments from `ppc.r[3..]` and leaves its result in `ppc.r[3]`.
  - A game binds further imports from its init hook with `ppc_import_bridge` or `ppc_import_register`.
- `guest_call` (`runtime/runtime.h`): Call a Pascal-convention routine of the game (a ProcPtr the game handed to the Toolbox). args has one letter per argument, in declaration order: L = 32 bits, W = 16 bits, B = Boolean; ret is V (none), L, W or B. Works for 68k and PowerPC programs.
- `guest_call_c` (`runtime/runtime.h`): The same for a C-convention routine: the caller removes the arguments and the result is in D0.
- `guest_state_save` (`runtime/runtime.h`): Calls made from "interrupt" context (sound completion, timers) must not disturb the registers of the code they interrupt.
- `ppc_import_register` (`runtime/runtime.h`): Bind an InterfaceLib/MathLib import to a native function taking its arguments in ppc.r[3..].
- `ppc_import_bridge` (`runtime/runtime.h`): Bind an import to a Toolbox trap handler; args/ret as for guest_call.
- `param` (`tests/runtime_def_test.c`): The simulated definition functions use the same Pascal stack layout as a recompiled 68k resource. On entry the stack holds the return address, param, message, object, variation and then the caller's long result slot. They finish as compiled Pascal does, by removing the arguments and leaving the stack at the result slot.

## Consequences

The 68k register file exists in PowerPC builds too. Callbacks must save and restore the state of the code they interrupt.
