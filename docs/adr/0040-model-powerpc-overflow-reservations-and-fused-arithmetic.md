# 40. Model PowerPC overflow, reservations and fused arithmetic

Status: accepted. Recorded 2026-12-30.

## Context

Hand-written PowerPC code uses the overflow-recording forms of the integer instructions and the `lwarx`/`stwcx.` pair. Floating-point code relies on multiply-add rounding once. What the manuals leave undefined must still not stop a program.

## Decision

- `_XO_WITH_OE` (`centris/ppc/decode.py`): The overflow-recording form of an instruction decodes to the same name with `oe` set. The bit belongs to the opcode only for these instructions.
- `ppc_set_add_overflow` (`runtime/ppc.h`): Every addition and subtraction is a sum of two terms and a carry, so one rule covers all of them.
- `ppc_divwo` (`runtime/ppc.h`): A program that asks for the overflow bit tests for a zero divisor afterwards, so the quotient is 0 and the program goes on. Without that form a zero divisor stops the program, because the undefined quotient would be used unseen.
- `ppc_signed_quotient` (`runtime/ppc.h`): 0x80000000 / -1 gives 0x80000000. The processor leaves it undefined, but the host's own division would crash.
- `ppc_stwcx` (`runtime/ppc.h`): The store happens only while a reservation for the same address is held, and always ends it. Programs run as one thread, so other stores do not end a reservation.
- `guest_state_restore` (`runtime/core_ppc.c`): A callback run between the two instructions may have changed the word, so the reservation is dropped and the program's loop tries again.
- `_FP_SINGLE`, `_FP_DOUBLE` (`centris/ppc/emit.py`): The multiply-add family uses `fma` and `fmaf`, which round once as the processor does.

## Consequences

These remain approximate:

- Floating-point arithmetic does not set the FPSCR's status bits or follow its rounding mode. FPSCR moves only store the value.
- An unknown special register reads as 0, `mfmsr` gives a constant and `mtmsr` does nothing.
- `sc`, `rfi`, `eciwx` and `ecowx` stop the program, and the POWER instructions that only the 601 kept do not decode.
- `fres` and `frsqrte` return the full-precision result rather than the processor's estimate.
