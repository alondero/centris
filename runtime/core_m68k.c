/* 68k programs: the A5 world, dynamic dispatch of indirect calls and calls back into the game. */
#include "runtime.h"
#if !RT_CPU_PPC

uint32_t (*rt_resolve_hook)(uint32_t addr);

void rt_dump_cpu(void) {
    fprintf(stderr, "  D: %08X %08X %08X %08X %08X %08X %08X %08X\n", D(0), D(1), D(2), D(3), D(4), D(5), D(6), D(7));
    fprintf(stderr, "  A: %08X %08X %08X %08X %08X %08X %08X %08X\n", A(0), A(1), A(2), A(3), A(4), A(5), A(6), A(7));
    fprintf(stderr, "  stack:");
    for (int i = 0; i < 12; i++) fprintf(stderr, " %08X", RD32(A(7) + 4 * i));
    fprintf(stderr, "\n");
}

GuestFn rt_lookup(uint32_t addr) {
    addr &= ADDR_MASK;
    if (rt_resolve_hook) addr = rt_resolve_hook(addr) & ADDR_MASK;
    uint32_t jt = LAYOUT_A5 + rt_jump_table_offset;
    if (addr >= jt && addr < jt + rt_jump_table_size && RD16(addr) == 0x4EF9) addr = RD32(addr + 2) & ADDR_MASK;
    int lo = 0, hi = rt_function_count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (rt_functions[mid].addr == addr) return rt_functions[mid].fn;
        if (rt_functions[mid].addr < addr) lo = mid + 1; else hi = mid - 1;
    }
    return NULL;
}

uint32_t rt_def_entry(uint32_t type, int id) {
    for (int i = 0; i < rt_def_count; i++)
        if (rt_defs[i].type == type && rt_defs[i].id == id) return rt_defs[i].base;
    return 0;
}

void rt_call(uint32_t addr) {
    GuestFn fn = rt_lookup(addr);
    if (!fn) rt_fatal("call to unknown code address %06X", addr);
    fn();
}

/* Indirect JMP leaving the current function: a tail call when the target is a
 * known function, otherwise a return into some caller's continuation. */
void rt_tail_jump(uint32_t addr) {
    GuestFn fn = rt_lookup(addr);
    if (fn) fn();
}

int rt_poll_counter = 4096;
uint32_t rt_poll_pc;
static int in_poll;

void rt_poll(void) {
    if (in_poll || rt_poll_suspended()) return;
    rt_poll_counter = 4096;
    in_poll = 1;
    CPU saved = cpu;
    if (rt_trace_traps > 1) rt_log("poll at %06X", rt_poll_pc);
    if (plat_headless) plat_sleep_ms(1);
    ticks_update();
    cpu = saved;
    in_poll = 0;
}

void call68k(uint32_t addr) {
    uint32_t saved_pc = cpu.pc;
    PUSH32(LAYOUT_CALLBACK_RET);
    rt_call(addr);
    if (cpu.pc != LAYOUT_CALLBACK_RET) rt_fatal("callback %06X returned to %06X", addr, cpu.pc);
    cpu.pc = saved_pc;
}

#define MAX_ARGS 12

static int collect(const char *args, va_list ap, uint32_t *v) {
    int n = (int)strlen(args);
    if (n > MAX_ARGS) rt_fatal("guest_call with too many arguments");
    for (int i = 0; i < n; i++) v[i] = va_arg(ap, uint32_t);
    return n;
}

static void push_arg(char kind, uint32_t v) {
    if (kind == 'L') PUSH32(v);
    else if (kind == 'B') PUSH16(v ? 0x0100u : 0u);
    else PUSH16(v);
}

uint32_t guest_call(uint32_t proc, char ret, const char *args, ...) {
    uint32_t v[MAX_ARGS];
    va_list ap;
    va_start(ap, args);
    int n = collect(args, ap, v);
    va_end(ap);
    if (ret == 'L') PUSH32(0);
    else if (ret != 'V') PUSH16(0);
    for (int i = 0; i < n; i++) push_arg(args[i], v[i]);
    call68k(proc);
    if (ret == 'L') return POP32();
    if (ret == 'W') return POP16();
    if (ret == 'B') return (POP16() >> 8) != 0;
    return 0;
}

uint32_t guest_call_c(uint32_t proc, char ret, const char *args, ...) {
    uint32_t v[MAX_ARGS];
    va_list ap;
    va_start(ap, args);
    int n = collect(args, ap, v);
    va_end(ap);
    uint32_t sp = A(7);
    for (int i = n - 1; i >= 0; i--) push_arg(args[i], v[i]);
    call68k(proc);
    A(7) = sp;
    if (ret == 'L') return D(0);
    if (ret == 'W') return D(0) & 0xFFFFu;
    if (ret == 'B') return (D(0) & 0xFFu) != 0;
    return 0;
}

struct GuestState { CPU cpu; int used; };
static struct GuestState saved_states[8];

GuestState *guest_state_save(void) {
    for (int i = 0; i < 8; i++)
        if (!saved_states[i].used) {
            saved_states[i].used = 1;
            saved_states[i].cpu = cpu;
            return &saved_states[i];
        }
    rt_fatal("guest_state_save nested too deeply");
    return NULL;
}

void guest_state_restore(GuestState *s) {
    cpu = s->cpu;
    s->used = 0;
}

void guest_init_registers(void) {
    WR32(LM_CurStackBase, LAYOUT_A5 - rt_below_a5);
    WR32(LM_ApplLimit, LAYOUT_A5 - rt_below_a5 - 0x80000);
    WR32(LM_BufPtr, LAYOUT_A5 + rt_above_a5);
    A(5) = LAYOUT_A5;
    A(7) = LAYOUT_A5 - rt_below_a5;
    A(6) = 0;
}

void guest_start(void) {
    PUSH32(LAYOUT_CALLBACK_RET);
    rt_call(rt_entry_point);
    /* An address no recompiled function owns unwinds every caller and arrives here. */
    if (cpu.pc != LAYOUT_CALLBACK_RET)
        rt_fatal("the program continued at %06X, which was not recompiled: usually a computed jump the "
                 "analysis could not follow (see centris survey) or a missing [m68k] extra_entries address",
                 cpu.pc);
}

#endif
