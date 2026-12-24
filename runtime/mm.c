/* Memory Manager: pointers and relocatable handles inside the emulated heap.
 * Bookkeeping lives on the host side; master pointers live in emulated memory
 * so 68k code can dereference handles normally. */
#include "runtime.h"

typedef struct {
    uint32_t addr, cap, size;
    uint32_t handle;  /* master pointer address, 0 for plain pointers */
    uint8_t used, flags;
} Block;

#define MP_COUNT 32768u
#define MP_BASE LAYOUT_HEAP_START
#define POOL_START (MP_BASE + MP_COUNT * 4u)
#define ALIGN 8u
#define FLAG_LOCKED 0x80
#define FLAG_PURGE 0x40
#define FLAG_RSRC 0x20

static uint32_t max_free_block(void);
static Block *blocks;
static int nblocks, capblocks;
static uint32_t mp_free_head;

void mm_set_err(int e) { WR16(LM_MemErr, (uint16_t)e); }

static void insert_block(int at, Block b) {
    if (nblocks == capblocks) {
        capblocks = capblocks ? capblocks * 2 : 1024;
        blocks = (Block *)realloc(blocks, sizeof(Block) * capblocks);
    }
    memmove(blocks + at + 1, blocks + at, sizeof(Block) * (nblocks - at));
    blocks[at] = b;
    nblocks++;
}

static void remove_block(int at) {
    memmove(blocks + at, blocks + at + 1, sizeof(Block) * (nblocks - at - 1));
    nblocks--;
}

static int find_block(uint32_t addr) {
    int lo = 0, hi = nblocks - 1;
    addr &= ADDR_MASK;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (blocks[mid].addr == addr) return mid;
        if (blocks[mid].addr < addr) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}

int mm_block_at(uint32_t addr, uint32_t *start, uint32_t *size) {
    for (int i = 0; i < nblocks; i++) {
        if (!blocks[i].used || addr < blocks[i].addr || addr >= blocks[i].addr + blocks[i].size) continue;
        *start = blocks[i].addr;
        *size = blocks[i].size;
        return 1;
    }
    return 0;
}

void mm_init(void) {
    Block b = { POOL_START, LAYOUT_HEAP_END - POOL_START, 0, 0, 0, 0 };
    insert_block(0, b);
    /* thread the free master pointers */
    mp_free_head = 0;
    for (uint32_t i = MP_COUNT; i-- > 0;) {
        WR32(MP_BASE + i * 4, mp_free_head);
        mp_free_head = MP_BASE + i * 4;
    }
    WR32(LM_ApplZone, LAYOUT_HEAP_START);
    WR32(LM_TheZone, LAYOUT_HEAP_START);
    WR32(LM_SysZone, LAYOUT_HEAP_START);
}

static uint32_t alloc_block(uint32_t size, uint32_t handle) {
    uint32_t need = (size + ALIGN - 1) & ~(ALIGN - 1);
    if (need == 0) need = ALIGN;
    for (int i = 0; i < nblocks; i++) {
        Block *b = &blocks[i];
        if (b->used || b->cap < need) continue;
        uint32_t addr = b->addr;
        if (b->cap > need) {
            Block rest = { addr + need, b->cap - need, 0, 0, 0, 0 };
            b->cap = need;
            insert_block(i + 1, rest);
            b = &blocks[i];
        }
        b->used = 1;
        b->size = size;
        b->handle = handle;
        b->flags = 0;
        memset(mem + addr, 0, need);
        return addr;
    }
    if (rt_trace_traps) rt_log("memory allocation failed size=%u free=%u maxfree=%u", size, mm_free_bytes(), max_free_block());
    return 0;
}

static void free_block(int i) {
    blocks[i].used = 0;
    blocks[i].handle = 0;
    blocks[i].size = 0;
    if (i + 1 < nblocks && !blocks[i + 1].used && blocks[i].addr + blocks[i].cap == blocks[i + 1].addr) {
        blocks[i].cap += blocks[i + 1].cap;
        remove_block(i + 1);
    }
    if (i > 0 && !blocks[i - 1].used && blocks[i - 1].addr + blocks[i - 1].cap == blocks[i].addr) {
        blocks[i - 1].cap += blocks[i].cap;
        remove_block(i);
    }
}

uint32_t mm_new_ptr(uint32_t size) {
    uint32_t p = alloc_block(size, 0);
    mm_set_err(p ? noErr : memFullErr);
    return p;
}

static uint32_t new_master(void) {
    uint32_t h = mp_free_head;
    if (!h) rt_fatal("out of master pointers");
    mp_free_head = RD32(h);
    WR32(h, 0);
    return h;
}

uint32_t mm_new_handle(uint32_t size) {
    uint32_t h = new_master();
    uint32_t p = alloc_block(size, h);
    if (!p) {
        WR32(h, mp_free_head);
        mp_free_head = h;
        mm_set_err(memFullErr);
        return 0;
    }
    WR32(h, p);
    mm_set_err(noErr);
    return h;
}

uint32_t mm_new_handle_from(const void *data, uint32_t size) {
    uint32_t h = mm_new_handle(size);
    if (h && size) memcpy(mem + RD32(h), data, size);
    return h;
}

uint32_t mm_new_empty_handle(void) {
    uint32_t h = new_master();
    mm_set_err(noErr);
    return h;
}

void mm_dispose_ptr(uint32_t p) {
    int i = find_block(p);
    if (i < 0 || !blocks[i].used) { mm_set_err(noErr); return; }
    free_block(i);
    mm_set_err(noErr);
}

int mm_is_handle(uint32_t h) {
    h &= ADDR_MASK;
    return h >= MP_BASE && h < POOL_START && !(h & 3);
}

void mm_dispose_handle(uint32_t h) {
    if (!h || !mm_is_handle(h)) { mm_set_err(nilHandleErr); return; }
    uint32_t p = RD32(h);
    if (mm_is_handle(p)) { mm_set_err(memWZErr); return; } /* already free: it links to the next one */
    if (p) {
        int i = find_block(p);
        if (i >= 0 && blocks[i].used) free_block(i);
    }
    WR32(h, mp_free_head);
    mp_free_head = h;
    mm_set_err(noErr);
}

uint32_t mm_ptr_size(uint32_t p) {
    int i = find_block(p);
    return (i >= 0 && blocks[i].used) ? blocks[i].size : 0;
}

uint32_t mm_handle_size(uint32_t h) {
    if (!h) return 0;
    uint32_t p = RD32(h);
    if (!p) return 0;
    return mm_ptr_size(p);
}

static int grow_in_place(int i, uint32_t size) {
    uint32_t need = (size + ALIGN - 1) & ~(ALIGN - 1);
    Block *b = &blocks[i];
    if (b->cap >= need) {
        if (size > b->size) memset(mem + b->addr + b->size, 0, size - b->size);
        b->size = size;
        return 1;
    }
    if (i + 1 < nblocks && !blocks[i + 1].used && b->addr + b->cap == blocks[i + 1].addr &&
        b->cap + blocks[i + 1].cap >= need) {
        uint32_t extra = need - b->cap;
        Block *n = &blocks[i + 1];
        memset(mem + b->addr + b->size, 0, need - b->size);
        if (n->cap == extra) {
            b->cap = need;
            remove_block(i + 1);
        } else {
            n->addr += extra;
            n->cap -= extra;
            b->cap = need;
        }
        blocks[i].size = size;
        return 1;
    }
    return 0;
}

int mm_set_handle_size(uint32_t h, uint32_t size) {
    if (!h) { mm_set_err(nilHandleErr); return nilHandleErr; }
    uint32_t p = RD32(h);
    if (!p) {
        uint32_t np = alloc_block(size, h);
        if (!np) { mm_set_err(memFullErr); return memFullErr; }
        WR32(h, np);
        mm_set_err(noErr);
        return noErr;
    }
    int i = find_block(p);
    if (i < 0) { mm_set_err(nilHandleErr); return nilHandleErr; }
    if (grow_in_place(i, size)) { mm_set_err(noErr); return noErr; }
    uint32_t old = blocks[i].size;
    uint8_t flags = blocks[i].flags;
    uint32_t np = alloc_block(size, h);
    if (!np) { mm_set_err(memFullErr); return memFullErr; }
    memcpy(mem + np, mem + p, old < size ? old : size);
    i = find_block(p);
    free_block(i);
    WR32(h, np);
    i = find_block(np);
    blocks[i].flags = flags;
    mm_set_err(noErr);
    return noErr;
}

int mm_set_ptr_size(uint32_t p, uint32_t size) {
    int i = find_block(p);
    if (i < 0) { mm_set_err(memFullErr); return memFullErr; }
    if (!grow_in_place(i, size)) { mm_set_err(memFullErr); return memFullErr; }
    mm_set_err(noErr);
    return noErr;
}

uint32_t mm_recover_handle(uint32_t p) {
    int i = find_block(p);
    return i >= 0 ? blocks[i].handle : 0;
}

static Block *handle_block(uint32_t h) {
    if (!h || !mm_is_handle(h)) return NULL;
    uint32_t p = RD32(h);
    int i = p ? find_block(p) : -1;
    return i >= 0 ? &blocks[i] : NULL;
}

uint8_t mm_get_state(uint32_t h) {
    Block *b = handle_block(h);
    return b ? b->flags : 0;
}

void mm_set_state(uint32_t h, uint8_t s) {
    Block *b = handle_block(h);
    if (b) b->flags = s;
}

uint32_t mm_free_bytes(void) {
    uint32_t t = 0;
    for (int i = 0; i < nblocks; i++)
        if (!blocks[i].used) t += blocks[i].cap;
    return t;
}

static uint32_t max_free_block(void) {
    uint32_t m = 0;
    for (int i = 0; i < nblocks; i++)
        if (!blocks[i].used && blocks[i].cap > m) m = blocks[i].cap;
    return m;
}

/* ---- traps ------------------------------------------------------------------------- */
void t_NewPtr(uint32_t op) { (void)op; A(0) = mm_new_ptr(D(0)); D(0) = SX16(RD16(LM_MemErr)); }
void t_NewHandle(uint32_t op) { (void)op; A(0) = mm_new_handle(D(0)); D(0) = SX16(RD16(LM_MemErr)); }
void t_DisposePtr(uint32_t op) { (void)op; mm_dispose_ptr(A(0)); D(0) = 0; }
void t_DisposeHandle(uint32_t op) { (void)op; mm_dispose_handle(A(0)); D(0) = SX16(RD16(LM_MemErr)); }
void t_GetHandleSize(uint32_t op) {
    (void)op;
    if (!A(0)) { mm_set_err(nilHandleErr); D(0) = (uint32_t)nilHandleErr; return; }
    D(0) = mm_handle_size(A(0));
    mm_set_err(noErr);
}
void t_SetHandleSize(uint32_t op) { (void)op; D(0) = SX16((uint32_t)mm_set_handle_size(A(0), D(0))); }
void t_GetPtrSize(uint32_t op) { (void)op; D(0) = mm_ptr_size(A(0)); mm_set_err(noErr); }
void t_SetPtrSize(uint32_t op) { (void)op; D(0) = SX16((uint32_t)mm_set_ptr_size(A(0), D(0))); }
void t_HLock(uint32_t op) { (void)op; mm_set_state(A(0), mm_get_state(A(0)) | FLAG_LOCKED); D(0) = 0; mm_set_err(0); }
void t_HUnlock(uint32_t op) { (void)op; mm_set_state(A(0), mm_get_state(A(0)) & ~FLAG_LOCKED); D(0) = 0; mm_set_err(0); }
void t_HPurge(uint32_t op) { (void)op; mm_set_state(A(0), mm_get_state(A(0)) | FLAG_PURGE); D(0) = 0; mm_set_err(0); }
void t_HNoPurge(uint32_t op) { (void)op; mm_set_state(A(0), mm_get_state(A(0)) & ~FLAG_PURGE); D(0) = 0; mm_set_err(0); }
void t_HGetState(uint32_t op) { (void)op; D(0) = mm_get_state(A(0)); mm_set_err(0); }
void t_HSetState(uint32_t op) { (void)op; mm_set_state(A(0), (uint8_t)D(0)); D(0) = 0; mm_set_err(0); }
void t_RecoverHandle(uint32_t op) { (void)op; A(0) = mm_recover_handle(A(0)); mm_set_err(0); }
void t_BlockMove(uint32_t op) {
    (void)op;
    uint32_t n = D(0);
    if ((int32_t)n > 0) memmove(mem + (A(1) & ADDR_MASK), mem + (A(0) & ADDR_MASK), n);
    D(0) = 0;
}
void t_MoreMasters(uint32_t op) { (void)op; D(0) = 0; }
void t_MaxApplZone(uint32_t op) { (void)op; D(0) = 0; }
void t_CompactMem(uint32_t op) { (void)op; D(0) = max_free_block(); }
void t_FreeMem(uint32_t op) { (void)op; D(0) = mm_free_bytes(); }
void t_MaxMem(uint32_t op) { (void)op; D(0) = max_free_block(); A(0) = 0; }
void t_MaxBlock(uint32_t op) { (void)op; D(0) = max_free_block(); }
void t_MoveHHi(uint32_t op) { (void)op; D(0) = 0; mm_set_err(0); }
void t_EmptyHandle(uint32_t op) {
    (void)op;
    uint32_t p = RD32(A(0));
    if (p) { int i = find_block(p); if (i >= 0) free_block(i); }
    WR32(A(0), 0);
    D(0) = 0;
}
void t_NewEmptyHandle(uint32_t op) { (void)op; A(0) = mm_new_empty_handle(); D(0) = 0; }
void t_ReallocHandle(uint32_t op) {
    (void)op;
    uint32_t h = A(0), p = RD32(h);
    if (p) { int i = find_block(p); if (i >= 0) free_block(i); WR32(h, 0); }
    D(0) = SX16((uint32_t)mm_set_handle_size(h, D(0)));
}
void t_ZoneStub(uint32_t op) { (void)op; A(0) = LAYOUT_HEAP_START; D(0) = 0; }
void t_StackSpace(uint32_t op) { (void)op; D(0) = A(7) - LAYOUT_HEAP_END; }
void t_PurgeSpace(uint32_t op) { (void)op; D(0) = mm_free_bytes(); A(0) = max_free_block(); }
void t_SetApplLimit(uint32_t op) { (void)op; D(0) = 0; }

/* Toolbox utility handle helpers */
void t_HandToHand(uint32_t op) {
    (void)op;
    uint32_t src = A(0), n = mm_handle_size(src);
    uint32_t h = mm_new_handle(n);
    if (h) memcpy(mem + RD32(h), mem + RD32(src), n);
    A(0) = h;
    D(0) = h ? 0 : (uint32_t)memFullErr;
}
void t_PtrToHand(uint32_t op) {
    (void)op;
    uint32_t h = mm_new_handle(D(0));
    if (h) memcpy(mem + RD32(h), mem + (A(0) & ADDR_MASK), D(0));
    A(0) = h;
    D(0) = h ? 0 : (uint32_t)memFullErr;
}
void t_PtrToXHand(uint32_t op) {
    (void)op;
    uint32_t h = A(1);
    int e = mm_set_handle_size(h, D(0));
    if (!e) memcpy(mem + RD32(h), mem + (A(0) & ADDR_MASK), D(0));
    A(0) = h;
    D(0) = SX16((uint32_t)e);
}
void t_HandAndHand(uint32_t op) {
    (void)op;
    uint32_t a = A(0), b = A(1), na = mm_handle_size(a), nb = mm_handle_size(b);
    int e = mm_set_handle_size(b, na + nb);
    if (!e) memcpy(mem + RD32(b) + nb, mem + RD32(a), na);
    A(0) = b;
    D(0) = SX16((uint32_t)e);
}
void t_PtrAndHand(uint32_t op) {
    (void)op;
    uint32_t h = A(1), n = mm_handle_size(h);
    int e = mm_set_handle_size(h, n + D(0));
    if (!e) memcpy(mem + RD32(h) + n, mem + (A(0) & ADDR_MASK), D(0));
    A(0) = h;
    D(0) = SX16((uint32_t)e);
}

/* Munger(h, offset, ptr1, len1, ptr2, len2): LONGINT */
void t_Munger(uint32_t op) {
    (void)op;
    int32_t len2 = (int32_t)pop_l();
    uint32_t ptr2 = pop_l();
    int32_t len1 = (int32_t)pop_l();
    uint32_t ptr1 = pop_l();
    int32_t offset = (int32_t)pop_l();
    uint32_t h = pop_l();
    uint32_t size = mm_handle_size(h);
    uint8_t *base = mem + RD32(h);
    int32_t pos = offset;
    if (ptr1) {
        pos = -1;
        for (int32_t i = offset; i + len1 <= (int32_t)size; i++)
            if (!memcmp(base + i, mem + ptr1, len1)) { pos = i; break; }
        if (pos < 0) { ret_l((uint32_t)-1); return; }
    } else if (len1 < 0 || pos + len1 > (int32_t)size) {
        len1 = (int32_t)size - pos;
    }
    if (!ptr2) { ret_l((uint32_t)(pos + len1)); return; }
    int32_t delta = len2 - len1;
    if (delta > 0) mm_set_handle_size(h, size + delta);
    base = mem + RD32(h);
    memmove(base + pos + len2, base + pos + len1, size - pos - len1);
    memcpy(base + pos, mem + ptr2, len2);
    if (delta < 0) mm_set_handle_size(h, size + delta);
    ret_l((uint32_t)(pos + len2));
}

void mmtraps_register(void) {
    TB(0xA11E, t_NewPtr);
    TB(0xA122, t_NewHandle);
    TB(0xA01F, t_DisposePtr);
    TB(0xA023, t_DisposeHandle);
    TB(0xA025, t_GetHandleSize);
    TB(0xA024, t_SetHandleSize);
    TB(0xA021, t_GetPtrSize);
    TB(0xA020, t_SetPtrSize);
    TB(0xA029, t_HLock);
    TB(0xA02A, t_HUnlock);
    TB(0xA049, t_HPurge);
    TB(0xA04A, t_HNoPurge);
    TB(0xA069, t_HGetState);
    TB(0xA06A, t_HSetState);
    TB(0xA028, t_RecoverHandle);
    TB(0xA02E, t_BlockMove);
    TB(0xA036, t_MoreMasters);
    TB(0xA063, t_MaxApplZone);
    TB(0xA04C, t_CompactMem);
    TB(0xA01C, t_FreeMem);
    TB(0xA01D, t_MaxMem);
    TB(0xA061, t_MaxBlock);
    TB(0xA064, t_MoveHHi);
    TB(0xA02B, t_EmptyHandle);
    TB(0xA066, t_NewEmptyHandle);
    TB(0xA027, t_ReallocHandle);
    TB(0xA01A, t_ZoneStub);
    TB(0xA01B, t_ZoneStub);
    TB(0xA026, t_ZoneStub);
    TB(0xA048, t_ZoneStub);
    TB(0xA065, t_StackSpace);
    TB(0xA062, t_PurgeSpace);
    TB(0xA02D, t_SetApplLimit);
    TB(0xA9E1, t_HandToHand);
    TB(0xA9E3, t_PtrToHand);
    TB(0xA9E2, t_PtrToXHand);
    TB(0xA9E4, t_HandAndHand);
    TB(0xA9EF, t_PtrAndHand);
    TB(0xA9E0, t_Munger);
}
