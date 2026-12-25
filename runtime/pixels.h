/* Pixel memory: display pages, in the 24-bit address space while they fit, and window buffers. */
#pragma once
#include "runtime.h"

/* Allocate/free a block in LAYOUT_PIXELS_START..LAYOUT_PIXELS_END; returns 0 when full. */
uint32_t px_alloc(uint32_t size);
/* A display page: in LAYOUT_SCREEN_BASE..LAYOUT_HEAP_START when there is room, else as px_alloc. */
uint32_t px_alloc_screen(uint32_t size);
void px_free(uint32_t addr);
/* The host's view of a run of pixel memory, or NULL if it is not wholly inside one of the areas. */
const uint8_t *px_span(uint32_t addr, uint64_t size);
