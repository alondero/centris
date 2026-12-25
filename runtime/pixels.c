/* First-fit allocator for the runtime's pixel buffers (screen pages and window contents). */
#include "runtime.h"

typedef struct { uint32_t addr, size; } PxBlock;
#define MAXPX 256
static PxBlock px_used[MAXPX];
static int npx_used;

static uint32_t first_fit(uint32_t size, uint32_t start, uint32_t end) {
    if (!size) size = 1;
    size = (size + 0xFFFu) & ~0xFFFu;
    uint32_t at = start;
    for (;;) {
        int clash = -1;
        for (int i = 0; i < npx_used; i++)
            if (at < px_used[i].addr + px_used[i].size && px_used[i].addr < at + size) { clash = i; break; }
        if (clash < 0) break;
        at = px_used[clash].addr + px_used[clash].size;
    }
    if (at + size > end || npx_used == MAXPX) return 0;
    px_used[npx_used++] = (PxBlock){at, size};
    return at;
}

uint32_t px_alloc(uint32_t size) {
    return first_fit(size, LAYOUT_PIXELS_START, LAYOUT_PIXELS_END);
}

/* A display page. Programs that write to the screen themselves often do so with 24-bit addresses,
 * as they could on a Mac, so a page goes into the screen area below 16 MB while it fits there. */
uint32_t px_alloc_screen(uint32_t size) {
    uint32_t at = first_fit(size, LAYOUT_SCREEN_BASE, LAYOUT_HEAP_START);
    return at ? at : px_alloc(size);
}

const uint8_t *px_span(uint32_t addr, uint64_t size) {
    int in_screen = addr >= LAYOUT_SCREEN_BASE && addr < LAYOUT_HEAP_START;
    int in_arena = addr >= LAYOUT_PIXELS_START && addr < LAYOUT_PIXELS_END;
    if (!in_screen && !in_arena) return NULL;
    /* These addresses are used as they are: masking one with ADDR_MASK would move it into low memory. */
    return size <= (in_screen ? LAYOUT_HEAP_START : LAYOUT_PIXELS_END) - addr ? mem + addr : NULL;
}

void px_free(uint32_t addr) {
    for (int i = 0; i < npx_used; i++)
        if (px_used[i].addr == addr) { px_used[i] = px_used[--npx_used]; return; }
}
