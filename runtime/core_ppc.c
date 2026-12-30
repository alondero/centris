#include "runtime.h"
#if RT_CPU_PPC

PPC ppc;

uint32_t ppc_time_base(void) {
    return (uint32_t)plat_microseconds();
}

void rt_dump_cpu(void) {
    fprintf(stderr, "  PPC r0=%08X r1=%08X r2=%08X r3=%08X r4=%08X r5=%08X r6=%08X lr=%08X ctr=%08X\n",
            ppc.r[0], ppc.r[1], ppc.r[2], ppc.r[3], ppc.r[4], ppc.r[5], ppc.r[6], ppc.lr, ppc.ctr);
}

void ppc_call_code(uint32_t addr) {
    int lo = 0, hi = rt_function_count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (rt_functions[mid].addr == addr) {
            rt_functions[mid].fn();
            return;
        }
        if (rt_functions[mid].addr < addr) lo = mid + 1; else hi = mid - 1;
    }
    rt_fatal("call to unknown PowerPC code address %08X", addr);
}

void ppc_call_tvector(void) {
    uint32_t tv = ppc.r[12];
    if (!tv) rt_fatal("call through a null function pointer");
    if (tv >= LAYOUT_IMP_BASE) {
        ppc_call_import((tv - LAYOUT_IMP_BASE) / 8);
        return;
    }
    uint32_t target = RD32(tv), toc = RD32(tv + 4);
    WR32(ppc.r[1] + 20, ppc.r[2]);
    ppc.r[2] = toc;
    ppc_call_code(target);
}

uint32_t rt_def_code(uint32_t entry) { return entry; }

uint32_t ppc_call_proc(uint32_t proc) {
    if (!proc) rt_fatal("callback with a null ProcPtr");
    uint32_t saved_r2 = ppc.r[2], saved_lr = ppc.lr;
    ppc.r[2] = RD32(proc + 4);
    ppc_call_code(RD32(proc));
    ppc.r[2] = saved_r2;
    ppc.lr = saved_lr;
    return ppc.r[3];
}

uint32_t ppc_call_proc_args(uint32_t proc, uint32_t a0, uint32_t a1, uint32_t a2) {
    ppc.r[3] = a0;
    ppc.r[4] = a1;
    ppc.r[5] = a2;
    return ppc_call_proc(proc);
}

static uint32_t call_va(uint32_t proc, char ret, const char *args, va_list ap) {
    int n = (int)strlen(args);
    if (n > 8) rt_fatal("guest_call: more than 8 arguments");
    for (int i = 0; i < n; i++) {
        uint32_t v = va_arg(ap, uint32_t);
        ppc.r[3 + i] = args[i] == 'W' ? (uint32_t)(int32_t)(int16_t)v : args[i] == 'B' ? (v ? 1u : 0u) : v;
    }
    uint32_t r = ppc_call_proc(proc);
    switch (ret) {
    case 'L': return r;
    case 'W': return (uint32_t)(int32_t)(int16_t)r;
    case 'B': return (r & 0xFF) != 0;
    default: return 0;
    }
}

uint32_t guest_call(uint32_t proc, char ret, const char *args, ...) {
    va_list ap;
    va_start(ap, args);
    uint32_t r = call_va(proc, ret, args, ap);
    va_end(ap);
    return r;
}

uint32_t guest_call_c(uint32_t proc, char ret, const char *args, ...) {
    va_list ap;
    va_start(ap, args);
    uint32_t r = call_va(proc, ret, args, ap);
    va_end(ap);
    return r;
}

struct GuestState { PPC ppc; CPU cpu; int used; };
static struct GuestState saved_states[8];

GuestState *guest_state_save(void) {
    for (int i = 0; i < 8; i++)
        if (!saved_states[i].used) {
            saved_states[i].ppc = ppc;
            saved_states[i].cpu = cpu;
            saved_states[i].used = 1;
            ppc.r[1] -= 512;
            return &saved_states[i];
        }
    rt_fatal("guest_state_save: nested too deeply");
    return NULL;
}

void guest_state_restore(GuestState *s) {
    ppc = s->ppc;
    ppc.reserved = 0;
    cpu = s->cpu;
    s->used = 0;
}

#define ASYNC_TRAP_BIT 0x0400u

typedef struct {
    const char *name;
    void (*native)(void);
    TrapFn trap;
    const char *args;
    char ret;
    SelectorPlace selector_place;
    uint32_t selector;
    uint32_t param_block_trap;
} Import;

#define IMPORT_BRIDGE(name, args, ret) void t_##name(uint32_t);
#define IMPORT_BRIDGE_AS(name, trap, args, ret) void t_##trap(uint32_t);
#define IMPORT_SELECTOR(name, trap, place, selector, args, ret) void t_##trap(uint32_t);
#define IMPORT_PARAM_BLOCK(name, trap, op) void t_##trap(uint32_t);
#define IMPORT_PARAM_BLOCK_PAIR(name, trap, op, selector) void t_##trap(uint32_t);
#define IMPORT_NATIVE(name) void ppc_custom_##name(void);
#include "ppc_imports.inc"
#undef IMPORT_BRIDGE
#undef IMPORT_BRIDGE_AS
#undef IMPORT_SELECTOR
#undef IMPORT_PARAM_BLOCK
#undef IMPORT_PARAM_BLOCK_PAIR
#undef IMPORT_NATIVE

#define IMPORT_BRIDGE(import, signature, result) \
    { .name = #import, .trap = t_##import, .args = signature, .ret = result },
#define IMPORT_BRIDGE_AS(import, handler, signature, result) \
    { .name = #import, .trap = t_##handler, .args = signature, .ret = result },
#define IMPORT_SELECTOR(import, handler, place, value, signature, result) \
    { .name = #import, .trap = t_##handler, .args = signature, .ret = result, .selector_place = place, .selector = value },
#define IMPORT_PARAM_BLOCK(import, handler, op) { .name = #import, .trap = t_##handler, .param_block_trap = op },
#define IMPORT_PARAM_BLOCK_PAIR(import, handler, op, value) \
    { .name = #import "Sync", .trap = t_##handler, .param_block_trap = op, .selector = value }, \
    { .name = #import "Async", .trap = t_##handler, .param_block_trap = (op) | ASYNC_TRAP_BIT, .selector = value },
#define IMPORT_NATIVE(import) { .name = #import, .native = ppc_custom_##import },
static const Import library_imports[] = {
#include "ppc_imports.inc"
};
#undef IMPORT_BRIDGE
#undef IMPORT_BRIDGE_AS
#undef IMPORT_SELECTOR
#undef IMPORT_PARAM_BLOCK
#undef IMPORT_PARAM_BLOCK_PAIR
#undef IMPORT_NATIVE

#define MAX_GAME_IMPORTS 256
static Import game_imports[MAX_GAME_IMPORTS];
static int game_import_count;
static const Import **bound;   /* one per import of the program, NULL when unimplemented */

static const Import *find_import(const char *name) {
    for (int i = game_import_count - 1; i >= 0; i--)
        if (!strcmp(game_imports[i].name, name)) return &game_imports[i];
    for (size_t i = 0; i < sizeof library_imports / sizeof library_imports[0]; i++)
        if (!strcmp(library_imports[i].name, name)) return &library_imports[i];
    return NULL;
}

static void bind_imports(void) {
    bound = (const Import **)calloc((size_t)rt_import_count + 1, sizeof *bound);
    for (int i = 0; i < rt_import_count; i++) bound[i] = find_import(rt_import_names[i]);
}

static Import *new_game_import(const char *name) {
    if (game_import_count >= MAX_GAME_IMPORTS) rt_fatal("too many imports registered by the game");
    Import *im = &game_imports[game_import_count++];
    memset(im, 0, sizeof *im);
    im->name = name;
    return im;
}

void ppc_import_register(const char *name, void (*fn)(void)) {
    Import *im = new_game_import(name);
    im->native = fn;
    if (bound) bind_imports();
}

void ppc_import_bridge(const char *name, void (*trap)(uint32_t), const char *args, char ret) {
    Import *im = new_game_import(name);
    im->trap = trap;
    im->args = args;
    im->ret = ret;
    if (bound) bind_imports();
}

int ppc_import_is_bound(const char *name) { return find_import(name) != NULL; }

uint32_t ppc_arg(int i) { return i < 8 ? ppc.r[3 + i] : RD32(ppc.r[1] + 24 + 4 * (uint32_t)i); }

static void bridge(TrapFn fn, uint32_t op, const char *sig, char ret, SelectorPlace place, uint32_t selector) {
    int n = (int)strlen(sig);
    if (n > 16) rt_fatal("ppc_bridge: more than 16 arguments");
    uint32_t saved_a7 = cpu.a[7];
    uint32_t base = (saved_a7 - 96) & ~3u;
    uint32_t selector_size = place == SELECTOR_WORD ? 2u : place == SELECTOR_LONG ? 4u : 0u;
    uint32_t total = selector_size;
    for (int i = 0; i < n; i++) total += sig[i] == 'L' ? 4u : 2u;
    WR32(base + total, 0);
    uint32_t off = total;
    for (int i = 0; i < n; i++) {
        uint32_t v = ppc_arg(i);
        char c = sig[i];
        off -= c == 'L' ? 4u : 2u;
        if (c == 'L') WR32(base + off, v);
        else if (c == 'B') WR16(base + off, v ? 0x0100u : 0u);
        else WR16(base + off, v & 0xFFFFu);
    }
    if (place == SELECTOR_WORD) WR16(base, selector);
    else if (place == SELECTOR_LONG) WR32(base, selector);
    else if (place == SELECTOR_D0) cpu.d[0] = selector;
    cpu.a[7] = base;
    fn(op);
    if (ret == 'L') ppc.r[3] = RD32(cpu.a[7]);
    else if (ret == 'W') ppc.r[3] = (uint32_t)(int32_t)(int16_t)RD16(cpu.a[7]);
    else if (ret == 'B') ppc.r[3] = (RD16(cpu.a[7]) >> 8) ? 1u : 0u;
    else if (ret == 'C') ppc.r[3] = RD8(cpu.a[7]);
    cpu.a[7] = saved_a7;
}

void ppc_bridge(void (*fn)(uint32_t), const char *sig, char ret) { bridge(fn, 0, sig, ret, SELECTOR_NONE, 0); }

void ppc_bridge_trap(uint32_t op, const char *args, char ret, SelectorPlace place, uint32_t selector) {
    bridge(TRAP, op, args, ret, place, selector);
}

static void call_param_block_trap(const Import *im) {
    uint32_t pb = ppc.r[3];
    cpu.a[0] = pb;
    cpu.d[0] = im->selector;
    im->trap(im->param_block_trap);
    if (im->param_block_trap & ASYNC_TRAP_BIT) rt_queue_io_completion(pb);
    ppc.r[3] = (uint32_t)(int32_t)(int16_t)cpu.d[0];
}

void ppc_call_import(unsigned idx) {
    ticks_update();
    if (idx >= (unsigned)rt_import_count) rt_fatal("call to import %u, the program has %d", idx, rt_import_count);
    if (rt_trace_traps)
        rt_log("import %u %s lr=%08X r3=%08X r4=%08X r5=%08X r6=%08X", idx, rt_import_names[idx], ppc.lr,
               ppc.r[3], ppc.r[4], ppc.r[5], ppc.r[6]);
    const Import *im = bound[idx];
    if (!im) rt_fatal("unimplemented import %s (add it to runtime/ppc_imports.inc or register it from the game's hooks)", rt_import_names[idx]);
    if (rt_watch_active) rt_watch_check(rt_import_names[idx], 0);
    if (im->native) im->native();
    else if (im->param_block_trap) call_param_block_trap(im);
    else bridge(im->trap, 0, im->args, im->ret, im->selector_place, im->selector);
    if (rt_watch_active) rt_watch_check(rt_import_names[idx], 1);
}

void ppc_list_imports(FILE *f) {
    if (!bound) bind_imports();
    for (int i = 0; i < rt_import_count; i++) fprintf(f, "%s %s\n", bound[i] ? "ok" : "MISSING", rt_import_names[i]);
}

#define BRIDGE_STACK_SIZE 0x4000u

void guest_init_registers(void) {
    memset(&ppc, 0, sizeof ppc);
    ppc.r[1] = LAYOUT_STACK_TOP;
    ppc.r[2] = rt_toc_base;
    cpu.a[5] = LAYOUT_A5;
    cpu.a[7] = sys_alloc(BRIDGE_STACK_SIZE) + BRIDGE_STACK_SIZE - 16;
    bind_imports();
}

void ppc_clear_absent_weak_imports(const WeakImportSlot *slots, int count, uint32_t base) {
    for (int i = 0; i < count; i++) {
        uint32_t address = base + slots[i].address, placeholder = LAYOUT_IMP_BASE + 8u * (uint32_t)slots[i].import;
        if (!bound[slots[i].import]) WR32(address, RD32(address) - placeholder);
    }
}

enum { FILE_SPEC_SIZE = 70 };

static uint32_t new_init_block(void) {
    uint32_t block = sys_alloc(INIT_BLOCK_SIZE), spec = sys_alloc(FILE_SPEC_SIZE);
    memset(mem + block, 0, INIT_BLOCK_SIZE);
    memset(mem + spec, 0, FILE_SPEC_SIZE);
    ppc_FSMakeFSSpec(0, 0, LM_CurApName, spec);
    WR32(block + INIT_BLOCK_LOCATOR_KIND, DATA_FORK_LOCATOR);
    WR32(block + INIT_BLOCK_FILE_SPEC, spec);
    WR32(block + INIT_BLOCK_FRAGMENT_NAME, LM_CurApName);
    return block;
}

void guest_start(void) {
    ppc_clear_absent_weak_imports(rt_fragment.weak_slots, rt_fragment.weak_slot_count, 0);
    if (rt_fragment.init_vector) {
        int16_t error = (int16_t)guest_call(rt_fragment.init_vector, 'W', "L", new_init_block());
        if (error) rt_fatal("the program's initialisation routine failed with error %d", error);
    }
    ppc_call_code(rt_entry_point);
}

void guest_finish(void) {
    static bool finished;
    if (finished) return;
    finished = true;
    ppc_close_all_connections();
    if (rt_fragment.term_vector) guest_call(rt_fragment.term_vector, 'V', "");
}

int rt_poll_counter = 4096;
uint32_t rt_poll_pc;
void rt_poll(void) {}

#endif
