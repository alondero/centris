# 28. Run timer and retrace callbacks from polling points

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Time Manager, retrace and I/O callbacks ran at interrupt time on a Mac.

## Decision

They run from the runtime's ordinary polling points, with the interrupted register state saved.

- `rt_queue_io_completion` (`runtime/runtime.h`): Queue an asynchronous I/O completion after ioResult has been written. The completion routine runs from tasks_pump, not on a hardware interrupt or a host worker thread. The interrupted guest registers are saved and restored. On 68k the callback receives the parameter block in A0 and the sign-extended result in D0; on PowerPC it uses the standard one-parameter UPP form, so r3 contains the parameter block and the result is read from ioResult. The routine may inspect or re-prime I/O, but should stay short and must not allocate memory or wait for the event loop.
- `TM_MAX_MS` (`runtime/tasks.c`): The limit is 24 hours 22 minutes in milliseconds: the range of the revised Time Manager's hardware counter.
- `vbl_adopt_order` (`runtime/tasks.c`): Some drivers move their task to the front by relinking the queue themselves. Take over the new order, but only of a chain that holds exactly the installed tasks: following anything else could lead through memory that has been reused.
- `call_guest_task` (`runtime/tasks.c`): Revised Time Manager tasks receive their record in A1 on 68k; VBL tasks receive it in A0. PowerPC tasks receive it as the first explicit parameter.
- `vbl_advance_one_tick` (`runtime/tasks.c`): Decrement one VBL entry across a single tick boundary. Returns the procedure when the guest count has just reached zero; the count has already been written back so a repeating task can reset it from its callback.
- `vbl_dispatch_due` (`runtime/tasks.c`): The task stays in the queue only if its callback reloaded vblCount.
- `tasks_pump` (`runtime/tasks.c`): Run callbacks whose time has arrived. This is a deferred callback context, not a hardware interrupt: the interrupted guest register state is saved and restored around every callback.
- `nm_dispatch` (`runtime/tasks.c`): Notifications are given from the same polling points: the sound as a beep, the string as a host alert, then the response procedure. There is no process menu to mark, and a request stays queued until it is removed.
- `t_VInstall` (`runtime/tasks.c`): SlotVInstall is the same call, because all screens share one retrace.

## Consequences

Callbacks can be late by one polling interval, but never run in the middle of a Toolbox call or on another thread.
