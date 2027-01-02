# 45. Send only what changed and rest when nothing happens

Status: accepted. Recorded 2027-01-02.

## Context

Every dirty window was decoded and uploaded whole, and a program whose event loop never sleeps kept a processor core busy while
the player was thinking. Programs of the time called `WaitNextEvent` with no sleep, or `GetNextEvent`, thousands of times a second.

## Decision

- `damage_take` (`runtime/damage.c`): Drawing reaches the pixels by many ways, some of them raw writes, so the changed part is found by comparing with the last pixels shown instead of being reported by each drawing call. A comparison costs far less than decoding and uploading. Rows that changed are joined into at most eight bands. A changed colour table means everything changed.
- `present_window` (`runtime/plat_host_sdl.inc`): A window that is marked but has not changed is not presented.
- `frame_gap_ms` (`runtime/plat_host_sdl.inc`): Frames follow the display's refresh rate or the lower cap in Preferences. On the stage, vertical sync does the exact timing, and the gap is a little shorter so that no refresh is missed. When drawing a frame is slow, at least half of the time is left to the program.
- `rest_after_null_event` (`runtime/event.c`): From the eighth null event in a row with nothing drawn and hardly any time spent between them, the program waits for the next tick or the next input, whichever is first. A loop that computes between its events is never slowed, and neither is one that draws.
- `rest_if_spinning` (`runtime/event.c`): A loop on `TickCount`, `Button` or `EventAvail` may be timing something, so it gives up a millisecond at a time, and only from the 200th call in a row that follows the last one directly.
- `local_utc_offset` (`runtime/event.c`): Asked from the system once a second, since it was most of the cost of a polling loop.

Headless runs take none of these paths (ADR 11).

## Consequences

A program that counts passes of its event loop to keep time runs its idle loop at 60 passes a second while nothing moves;
`null_event_ms` sets such a program's pace exactly.
