# 48. Show prompts, notices and questions in the interface

Status: accepted. Recorded 2027-01-02.

## Context

A program with its menu bar hidden often draws prompts in the bar's rows. The stage covers those rows with its own bar, and a cropped
view does not show them at all. Questions opened the host system's message box in front of a full-screen game, and notices
stopped the program for no reason.

## Decision

- `notice_text_drawn` (`runtime/notice.c`): With a playfield, text drawn on the screen in the menu bar's rows is remembered. It is shown in the menu bar, or over the bottom of the picture in full screen.
- `notice_prompt` (`runtime/notice.c`): A prompt ends when the pixels under it change, whatever drew over it. No program has to announce it.
- `plat_toast` (`runtime/runtime.h`): A short message that needs no answer. It slides in, leaves by itself and never takes input. It returns false where there is no stage, so the caller can choose another way.
- `ask_on_stage` (`runtime/plat_notice.inc`): With themed controls a question is a panel over the stage, answered with the pointer, Enter, Escape, the arrow keys or a first letter. The keyboard focus is drawn once a key was pressed.
- `plat_draws_dialogs` (`runtime/runtime.h`): A project's hooks can send a message box that the program draws itself to `plat_alert`, and leave the original alone when this is false.
- `desk_themed` (`runtime/plat_desk.inc`): The player can go back to System 7 menus and messages at any time. Then a program's own message boxes return too.

## Consequences

A dialog that a program draws with the Dialog Manager keeps its own look: programs paint black text on those, which a dark background
would hide.
