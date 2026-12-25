# 27. Deliver events in the Mac's order and limits

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Programs rewrite queued events and rely on which activation events they do not get.

## Decision

The queue keeps guest-visible elements and coalesces activation as the Mac did.

- `refresh_posted` (`runtime/event.c`): The program may have rewritten the element of an event it posted.
- `wait_out_null_event` (`runtime/event.c`): With `null_event_ms` set, a program that paces itself by its event loop is kept to the rate its `game.toml` asks for.
- `t_PostEvent` (`runtime/event.c`): PostEvent and PPostEvent share a handler; PPostEvent also returns the queue element in A0.
- `t_PostEvent` (`runtime/event.c`): When the queue is full, the oldest event gives way.
- `HostEvent` (`runtime/runtime.h`): An event the program posted remembers its queue element, which PPostEvent lets the program change.
- `queue_activation` (`runtime/wm.c`): The Mac keeps one window to activate and one to deactivate, not a queue. A window that loses the front before the program asked for events never gets an activate event, and so no deactivate.
- `wm_note_mouse_down` (`runtime/wm.h`): Every mouse-down handed to the game is noted, so FindWindow can tell which native window it came from and what a native close, resize or menu choice stands for.
- `plain_window` (`tests/runtime_dialog_test.c`): A window that is front only until the program next asks for an event gets no activate event.
- `test_posted_event_is_rewritten_in_place` (`tests/runtime_system_test.c`): null_event_ms: empty passes of an event loop come no closer together than that.

## Consequences

An event may change between being posted and being read.
