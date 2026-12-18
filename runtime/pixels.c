/* First-fit allocator for the runtime's pixel buffers (screen pages and window contents). */
#include "runtime.h"

typedef struct { uint32_t addr, size; } PxBlock;
#define MAXPX 256
static PxBlock px_used[MAXPX];
static int npx_used;

uint32_t px_alloc(uint32_t size) {
    if (!size) size = 1;
    size = (size + 0xFFFu) & ~0xFFFu;
    uint32_t at = LAYOUT_PIXELS_START;
    for (;;) {
        int clash = -1;
        for (int i = 0; i < npx_used; i++)
            if (at < px_used[i].addr + px_used[i].size && px_used[i].addr < at + size) { clash = i; break; }
        if (clash < 0) break;
        at = px_used[clash].addr + px_used[clash].size;
    }
    if (at + size > LAYOUT_PIXELS_END || npx_used == MAXPX) return 0;
    px_used[npx_used++] = (PxBlock){at, size};
    return at;
}

void px_free(uint32_t addr) {
    for (int i = 0; i < npx_used; i++)
        if (px_used[i].addr == addr) { px_used[i] = px_used[--npx_used]; return; }
}
