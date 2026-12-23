/* PowerPC programs: CPU state, calls between recompiled functions, calls back into the game
 * and the imports the game makes from the system's shared libraries. */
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

/* ---- calls between recompiled functions ------------------------------------------------ */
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

/* A call through the transition vector in r12 (the linker's pointer-call glue): a transition
 * vector is the pair [code address, TOC value for r2]. */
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

/* ---- calls from the runtime into the game ----------------------------------------------- */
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

/* PowerPC has one calling convention: arguments in r3..r10, result in r3. */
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
            /* the interrupted code may be using the stack below r1 ("red zone") */
            ppc.r[1] -= 512;
            return &saved_states[i];
        }
    rt_fatal("guest_state_save: nested too deeply");
    return NULL;
}

void guest_state_restore(GuestState *s) {
    ppc = s->ppc;
    cpu = s->cpu;
    s->used = 0;
}

/* ---- imports ------------------------------------------------------------------------------
 * A PowerPC program names the system functions it calls (from InterfaceLib, MathLib, ...).
 * Each name is bound either to a native function that takes its arguments in ppc.r[3..] or,
 * through a bridge, to the Toolbox trap handler the 68k runtime already has: the bridge moves
 * the register arguments onto a 68k-style stack in Pascal order. ppc_imports.inc lists the
 * library's bindings; a game adds or overrides bindings from its init hook. */
typedef struct {
    const char *name;
    void (*native)(void);
    TrapFn trap;
    const char *args;
    char ret;
} Import;

#define IMPORT_BRIDGE(name, args, ret) void t_##name(uint32_t);
#define IMPORT_BRIDGE_AS(name, trap, args, ret) void t_##trap(uint32_t);
#define IMPORT_NATIVE(name) void ppc_custom_##name(void);
#include "ppc_imports.inc"
#undef IMPORT_BRIDGE
#undef IMPORT_BRIDGE_AS
#undef IMPORT_NATIVE

#define IMPORT_BRIDGE(name, args, ret) { #name, NULL, t_##name, args, ret },
#define IMPORT_BRIDGE_AS(name, trap, args, ret) { #name, NULL, t_##trap, args, ret },
#define IMPORT_NATIVE(name) { #name, ppc_custom_##name, NULL, NULL, 0 },
static const Import library_imports[] = {
#include "ppc_imports.inc"
};
#undef IMPORT_BRIDGE
#undef IMPORT_BRIDGE_AS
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

/* Argument i of the import being called: the first eight are in r3..r10, later ones are in the
 * caller's stack frame, after its 24-byte linkage area and the slots reserved for the first eight. */
uint32_t ppc_arg(int i) { return i < 8 ? ppc.r[3 + i] : RD32(ppc.r[1] + 24 + 4 * (uint32_t)i); }

/* Call a Toolbox trap handler with the register arguments r3.. laid out as the Pascal stack
 * frame it expects: a result slot, then the arguments left to right, the last one on top.
 * args letters: L 32 bits, W 16 bits, B Boolean, C a character; ret: V, L, W, B or C. */
void ppc_bridge(void (*fn)(uint32_t), const char *sig, char ret) {
    int n = (int)strlen(sig);
    if (n > 16) rt_fatal("ppc_bridge: more than 16 arguments");
    uint32_t saved_a7 = cpu.a[7];
    uint32_t base = (saved_a7 - 96) & ~3u;
    uint32_t total = 0;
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
    cpu.a[7] = base;
    fn(0);
    if (ret == 'L') ppc.r[3] = RD32(cpu.a[7]);
    else if (ret == 'W') ppc.r[3] = (uint32_t)(int32_t)(int16_t)RD16(cpu.a[7]);
    else if (ret == 'B') ppc.r[3] = (RD16(cpu.a[7]) >> 8) ? 1u : 0u;
    else if (ret == 'C') ppc.r[3] = RD8(cpu.a[7]);
    cpu.a[7] = saved_a7;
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
    else ppc_bridge(im->trap, im->args, im->ret);
    if (rt_watch_active) rt_watch_check(rt_import_names[idx], 1);
}

/* For --list-traps: the imports of this program, each marked bound or missing. */
void ppc_list_imports(FILE *f) {
    if (!bound) bind_imports();
    for (int i = 0; i < rt_import_count; i++) fprintf(f, "%s %s\n", bound[i] ? "ok" : "MISSING", rt_import_names[i]);
}

/* ---- startup ------------------------------------------------------------------------------ */
#define BRIDGE_STACK_SIZE 0x4000u

void guest_init_registers(void) {
    memset(&ppc, 0, sizeof ppc);
    ppc.r[1] = LAYOUT_STACK_TOP;
    ppc.r[2] = rt_toc_base;
    /* Trap handlers take their arguments from a 68k stack; it only ever holds bridge frames. */
    cpu.a[5] = LAYOUT_A5;
    cpu.a[7] = sys_alloc(BRIDGE_STACK_SIZE) + BRIDGE_STACK_SIZE - 16;
    bind_imports();
}

void guest_start(void) { ppc_call_code(rt_entry_point); }

/* Recompiled PowerPC code does not poll: the game reaches the event loop through imports. */
int rt_poll_counter = 4096;
uint32_t rt_poll_pc;
void rt_poll(void) {}

#endif
