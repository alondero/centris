# 46. Show the playfield and hide the rest of the Mac screen

Status: accepted. Recorded 2027-01-02.

## Context

Many games were written for one small screen and centre their picture on anything larger, with a border and a black or grey
surround. The desktop stage (ADR 42) enlarged the whole Mac screen, so such a game used about a quarter of a modern display. Nothing
in the program says where its picture is.

## Decision

- `RtPlayfield` (`runtime/runtime.h`): `[runtime.playfield] rect` names the part of a fixed Mac screen that the program plays in. The program still draws its whole screen and is told nothing. Without the table the stage behaves as before.
- `part_to_show` (`runtime/plat_playfield.inc`): The view is the playfield joined with every smaller window of the program that reaches outside it, so a dialog is never cut off.
- `Framing` (`runtime/runtime.h`): The player chooses between filling the window, a margin lit by the picture, and the whole Mac screen. The project only chooses the default.
- `bar_at` (`runtime/plat_desk.inc`): The menu bar, menus and messages have a scale of their own. At the picture's scale they would be three times too large. It follows the height of the window unless the player fixes it.
- `desk_bar_hides` (`runtime/plat_playfield.inc`): In full screen the menu bar leaves and comes back at the top edge or with a tap of Alt. In a window it stays, above the picture and never over it.
- `mouse_from_view` (`runtime/plat_playfield.inc`): One transform maps the pointer in every framing, and it is the inverse of the one that draws. A pointer beside the picture is held at the picture's nearest pixel, because a program from before large displays may not expect one outside its window.
- `make_glow` (`runtime/plat_playfield.inc`): The ambient light is the picture itself, reduced and enlarged again through a chain of small textures. It costs seven small copies on the graphics processor and needs no shader.

## Consequences

The rectangle has to be measured for each program. Menus and prompts that the program draws outside it need ADR 48.
Headless pictures still show the whole Mac screen.
