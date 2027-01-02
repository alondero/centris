# 47. Enlarge the picture without shaders

Status: accepted. Recorded 2027-01-02.

## Context

Players expect a choice between crisp pixels, a smoothed redrawing and the look of an old display. Ready-made filters are mostly GPL
or are shaders for one graphics interface. SDL's renderer uses Direct3D, OpenGL, OpenGL ES, Metal or software, and has no portable
shaders.

## Decision

- `redraw_part` (`runtime/redraw.c`): "Redrawn" is this project's own edge-directed enlargement by a whole factor, written for it and not derived from a published filter. It runs on the processor and its result is a texture, so it works with every renderer.
- `keep_plain` (`runtime/plat_playfield.inc`): Only the part that changed, and the few pixels around it that the filter reads, is enlarged again. ADR 45 finds that part.
- `redrawn_texture` (`runtime/plat_playfield.inc`): The factor is the next whole number above the scale, and smaller if the texture would pass the renderer's limit. If no texture can be made the picture is drawn sharp.
- `draw_vintage` (`runtime/plat_playfield.inc`): "Vintage display" is the sharp picture under one prepared overlay with lines, soft corners and shade, plus a blurred copy of the picture added for bloom. The lines fade out below three screen pixels for each Mac pixel, where they would make moiré patterns.
- `tone_apply` (`runtime/redraw.c`): Colours are adjusted once, when pixels are decoded, for every filter alike.

## Consequences

Headless pictures use none of this. A new look needs a texture or a processor pass, not a shader.
