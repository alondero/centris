#pragma once
#include <stdint.h>

enum { REDRAW_LEAST = 2, REDRAW_MOST = 6 };

typedef struct { int left, top, right, bottom; } RedrawPart;

int redraw_times_for(double scale);
RedrawPart redraw_reach(RedrawPart changed, int w, int h);
void redraw_part(const uint32_t *from, int w, int h, int times, RedrawPart part, uint32_t *out);

typedef enum { TONE_ORIGINAL, TONE_MACINTOSH, TONE_VIVID } Tone;
void tone_apply(Tone tone, uint32_t *argb, int count);
