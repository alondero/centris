# 12. Normalise trap numbers before looking them up

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

A trap word carries flag bits as well as a number, and which bits are flags depends on whether it is an OS or a Toolbox trap.

## Decision

The dispatcher, the survey and the name tables use the same rules, given below.

- `HFS_TRAP_NUMBERS` (`centris/survey.py`): File Manager HFS traps (bit 9 set) share a trap number with an MFS trap but are distinct.
- `IDLE_STATEMENT` (`centris/survey.py`): The survey reports a handler as idle when its statements only take the arguments off the stack or answer with a constant.
- `hfs_traps` (`runtime/core.c`): OS traps with the HFS bit (0x0200), such as A200 _HOpen, have names and handlers of their own, distinct from their MFS counterparts.
- `t_GetTrapAddress` (`runtime/misc.c`): An absent trap of either table has the address of `_Unimplemented`, a Toolbox trap. An OS trap number that only has an HFS form, such as 60, counts as present.
- `t_SoundDispatch` (`runtime/sound.c`): Trap A800 finds its routine from D0: the low word names the family (8 = Sound Manager, 0x10 = MACE, 0x14 = sound input), the low byte of the high word the routine, and in most interfaces the byte above that the size of the arguments in words.
- `test_standard_traps` (`tests/runtime_dialog_test.c`): AliasDispatch uses D0.W for the selector; stale high-word bits are ignored.
- `test_bit9_non_hfs_os_trap_fallback` (`tests/runtime_file_test.c`): 0xA31E is NewPtrClear: bit 9 is an OS-trap modifier, not an HFS File Manager trap.
- `test_trap_numbers_are_normalised_like_the_dispatcher` (`tests/test_library.py`): Only the low 10 bits of a Toolbox trap select its handler.
- `test_trap_numbers_are_normalised_like_the_dispatcher` (`tests/test_library.py`): The auto-pop flag of a Toolbox trap is ignored.
- `test_trap_numbers_are_normalised_like_the_dispatcher` (`tests/test_library.py`): Flags above the low 8 bits of an OS trap are ignored, apart from the HFS bit of the traps that have an HFS form.
- `test_trap_numbers_are_normalised_like_the_dispatcher` (`tests/test_library.py`): InsXTime shares the InsTime dispatch slot.
- `TRAPS_WITHOUT_A_HANDLER` (`tests/test_trap_coverage.py`): Every named trap without a handler is listed with the reason. A trap that is missing from both fails the test, so the gap can shrink but not grow unnoticed.
- `t_LwrString` (`runtime/misc.c`): One trap number serves LowerText, StripText, UpperText and StripUpperText; the flag bits of the trap word choose between them.
- `NON_TRAP` (`tests/test_quickdraw_coverage.py`): Routines in the reference that are not Toolbox traps: application callback routines (the My methods) and Cursor Utilities helpers that live in a library rather than a QuickDraw trap.
- `PPC_ONLY` (`tests/test_quickdraw_coverage.py`): GetIndPattern is supplied as a PowerPC import only; the 68k trap is the one documented exception to the 68k trap table.
- `script_call_without_handler` (`runtime/extras.c`): A selector without a handler is answered with an error, not a stop, wherever the call says how much to take off the stack: ScriptUtil selectors hold the size of the arguments and the result (bit 30 adds a script code of two bytes, which is not in that size), `Pack15` selectors the size of the arguments, and File Manager calls have none. Elsewhere the runtime stops and says that the size is not known, because going on would leave the stack wrong. These calls still stop, on purpose:
  - Undocumented selectors of `t_HighLevelFSDispatch`, Standard File, the List Manager and the other dispatchers with a selector on the stack or in D0 that does not give the size. Every selector that Inside Macintosh documents for the List Manager has a handler.
  - `t_Unimplemented` (A89F): the trap that stands for a missing one. Its arguments are those of the missing call, and a Mac stops there with a system error too.
  - SANE operand formats 3 and 7, which do not exist: there is no value to read and no size to write.

## Consequences

Two trap words that differ only in flag bits share a handler unless listed otherwise.
