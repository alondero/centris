# 29. Model a single-process, Roman-script Mac

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

The smaller managers need consistent answers about processes, scripts, memory and sound.

## Decision

The runtime reports one process and one script, and keeps the parts of each record that programs read.

- `PSN_LOW` (`runtime/extras.c`): The program is the only process; its serial number is what a Finder-launched one would have.
- `gestalt_features` (`runtime/extras.c`): 68k programs run on a IIci (68030, 68882) and PowerPC programs on a Power Macintosh 6100 (601, whose emulator reports a 68040 without an FPU), both with System 7.0. SysEnvirons and low memory answer from the same constants, so the three never disagree.
- `gestalt_features` (`runtime/extras.c`): A manager is listed only if a program that finds it can use it. QuickTime, Drag Manager, Thread Manager, Apple events and the like stay undefined, because many programs look only at the result code. `mmu ` and `hdwr` are 0: there is no paged memory unit and no chip to drive.
- `smVersion` (`runtime/extras.c`): The runtime describes a machine with only the Roman script installed.
- `script_variable` (`runtime/extras.c`): The font verbs of GetScript hold a family number in the high word and a size in the low one.
- `Q_HEAD` (`runtime/extras.c`): Operating system queues: element in A0, header in A1, result code in D0. The header holds the first and last elements; each element starts with a link to the next one, 0 for the last.
- `t_Dequeue` (`runtime/extras.c`): The removed element keeps its link: programs remove elements while walking a queue.
- `driver_control` (`runtime/misc.c`): Call a driver's control routine with csCode/csParam, as the Desk Manager does. Drivers are 68k code resources taking their arguments in A0/A1.
- `t_GetCCursor` (`runtime/misc.c`): GetCCursor hands back a handle the application can release with DisposCCursor; copy the resource data so disposing it does not disturb the Resource Manager's cache.
- `t_PrGlue` (`runtime/misc.c`): The selector names the call; its second byte is the size of the arguments, which lie below it on the stack, above the space for the result.
- `mm_new_handle` (`runtime/mm.c`): Memory Manager: pointers and relocatable handles inside the emulated heap. Bookkeeping lives on the host side; master pointers live in emulated memory so 68k code can dereference handles normally.
- `t_FP68K` (`runtime/sane.c`): SANE is computed on host 80-bit long doubles.
- `new_elements` (`tests/runtime_utils_test.c`): Elements start with a stale link, as in a block that has been used before.
- `DBL_QUEUE_MS` (`runtime/sound.c`): How much double-buffered sound to keep queued on the host. The program refills its buffers when the runtime polls, not at interrupt time, so this has to cover the longest gap between polls.
- `acquire_wave_device` (`runtime/sound.c`): Double-buffered sound opens a host device in the program's own rate, channels and sample size, and the host mixes it with the others. The format is read once, when playing starts.
- `start_buffer` (`runtime/sound.c`): Programs that keep samples in their own files build a sound header and queue it with `bufferCmd`. Its `samplePtr` says where the samples are, 0 meaning right behind the header; a command without a header is ignored. The sound plays once: `bufferCmd` ignores the loop points.
- `COMMAND_QUEUE_LENGTH` (`runtime/sound.c`): A channel holds 128 commands, as the Sound Manager's `stdQLength`; a full queue answers `queueFull` or waits, as the caller asked.
- `rt_shut_down` (`runtime/misc.c`): Shutting down or restarting the Mac ends the program, after the shutdown procedures it installed. They run before the drivers close, before the volumes are unmounted and at the end, each only once and with the phase in D0. A procedure that names an earlier phase and also power-off or restart runs in the earlier phase, and only for that ending.
- `t_Launch` (`runtime/misc.c`): No other program can be started. A program that wants to go on afterwards gets `fnfErr`; one that would have been replaced ends.
- `t_SlotManager`, `adb_no_device` (`runtime/misc.c`): There are no slots and no ADB devices to find, and the calls say so.
- `translate_key` (`runtime/misc.c`): The state that KeyTrans keeps between calls is the offset of the pending dead key in the `KCHR`. Programs only compare it with 0. A key-up leaves it alone. The no-match character is a word at the end of the record. The layouts in use hold 0 in its first byte, so the character is taken from the second.
- `t_SlopeFromAngle` (`runtime/qd.c`): Slopes are horizontal over vertical change with v growing downwards, so they fall from 0 to -1 at 45 degrees and on towards minus infinity. 90 degrees answers the most negative number, as the end of that range.
- `t_OSDispatch` (`runtime/extras.c`): No other program can send or receive high-level events, so the calls report that there is none waiting or no connection.
- `t_Pack2` (`runtime/extras.c`): There is no disk drive. Formatting, verifying and erasing a disk answer `nsDrvErr` instead of claiming success.
- `t_Pack6` (`runtime/extras.c`): Dates, times and comparisons follow the United States resources. A program's own `itl0` and `itl1` are handed out by IUGetIntl but do not change the formats.
- `is_fixed_style` (`runtime/sane.c`): Pascal and C store the style of a decimal format in the high byte of its word, assembly programs in the whole word. Both are accepted.
- `t_FP68K` (`runtime/sane.c`): Copy-sign and next-after change their source operand, unlike the other operations with two operands.
- `sane_text_to_decimal` (`runtime/sane.c`): The scanner accepts what the numeric scanner in PowerPC Numerics accepts. The text may be the start of a number that is still being typed: `12E-` and `IN` are valid prefixes, and the index moves only past what was read. The valid flag is one byte for both kinds of string: the trap is taken to answer with a Boolean, as the Pascal string call does. The C library declares a `short` for its own `str2dec`; no document was found that says how it calls the trap. Digits are kept as written, trailing zeros included, since no document asks for a shortest form.
- `scriptutil_string_to_extended` (`runtime/extras.c`): StringToExtended reads the number with the separators of the number parts table, or those of the United States when the table is not a version 1 table, because the runtime has no `itl4` to take one from. It does not compare the text with the format, so a number in another layout than the format asks for still answers `fFormatOK`.

## Consequences

Questions about other processes or scripts get the documented "not found" answers.
