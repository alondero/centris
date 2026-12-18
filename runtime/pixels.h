/* The pixel arena: screen pages and window buffers, outside the 24-bit address space. */
#pragma once
#include "runtime.h"

/* Allocate/free a block in LAYOUT_PIXELS_START..LAYOUT_PIXELS_END; returns 0 when full. */
uint32_t px_alloc(uint32_t size);
void px_free(uint32_t addr);
