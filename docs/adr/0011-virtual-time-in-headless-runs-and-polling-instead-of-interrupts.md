# 11. Virtual time in headless runs, and polling instead of interrupts

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Tests compare screenshots exactly, so timing must not depend on the machine. A real Mac delivered ticks and callbacks by interrupt.

## Decision

Headless time advances only when the program waits or polls. Recompiled loops poll at their back edges, and deferred work runs there.

- `rt_poll_counter` (`runtime/cpu.h`): Loop back-edges poll for "interrupt" work: the tick counter, sound completion callbacks and window messages, which a real Mac delivers asynchronously.
- `idle` (`runtime/event.c`): The game is polling for input or time: fast-forward headless runs, yield in windowed ones.
- `now_ms` (`runtime/plat_host_posix.inc`, `runtime/plat_host_win32.inc`): Headless runs use virtual time only: it advances when the game waits or polls, never with the wall clock, so scripted runs behave the same on a fast and a slow machine.
- `plat_init` (`runtime/plat_host_posix.inc`, `runtime/plat_host_win32.inc`): TickCount counts 60 Hz ticks since boot on the Mac; the game seeds its RNG from it. Windowed runs start from system uptime so separate launches get different seeds; headless runs keep virtual time zero-based for repeatable scripted tests.
- `poll_ms` (`runtime/plat_host_posix.inc`, `runtime/plat_host_win32.inc`): What a poll or a Toolbox call costs in a headless run. A millisecond keeps polling loops short; a program that makes thousands of calls a frame needs less (script command "pace").
- `plat_pump` (`runtime/plat_host_posix.inc`, `runtime/plat_host_win32.inc`): Polling loops still consume a little virtual time so delays and scripts progress. A zero-time poll inside an atomic definition call is only a query, though, and must not perturb the outer operation's timing.
- `scripted_file` (`runtime/plat_host_posix.inc`, `runtime/plat_host_win32.inc`): The answer when nobody can be asked: the suggested or default name in the data folder. As in the dialog, only a file that exists can be opened; otherwise it counts as cancelled.
- `plat_file_dialog` (`runtime/plat_host_posix.inc`): No dialog tool available: behave like a scripted/headless save in the data folder.
- `script_load` (`runtime/plat_host_posix.inc`, `runtime/plat_host_win32.inc`): "-" reads the commands from standard input while the program runs. Virtual time stands still until the next line arrives, so typing a session by hand gives the same run as a script file with it.
- `ppc_time_base` (`runtime/ppc.h`): The PowerPC time base for `mftb` is virtual time in headless runs.
- `rt_mactime` (`runtime/runtime.h`): `rt_mactime` gives Mac time in seconds since 1904, and virtual time in headless runs.
- `test_ppc_imports` (`tests/runtime_file_test.c`): GetDateTime follows the headless virtual clock instead of the host wall clock.

## Consequences

Never read the wall clock in a headless path. A loop that neither polls nor calls the system does not see time pass.
