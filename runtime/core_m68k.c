/* 68k programs: the A5 world, dynamic dispatch of indirect calls and calls back into the game. */
#include "runtime.h"
#if !RT_CPU_PPC

uint32_t rt_addr_mask = ADDR_MASK_24;
uint32_t (*rt_resolve_hook)(uint32_t addr);

void rt_dump_cpu(void) {
    fprintf(stderr, "  D: %08X %08X %08X %08X %08X %08X %08X %08X\n", D(0), D(1), D(2), D(3), D(4), D(5), D(6), D(7));
    fprintf(stderr, "  A: %08X %08X %08X %08X %08X %08X %08X %08X\n", A(0), A(1), A(2), A(3), A(4), A(5), A(6), A(7));
    fprintf(stderr, "  stack:");
    for (int i = 0; i < 12; i++) fprintf(stderr, " %08X", RD32(A(7) + 4 * i));
    fprintf(stderr, "\n");
}

uint32_t rt_module_base;

static int module_loaded_at(const CodeModule *m, uint32_t base) {
    if (base + m->size > LAYOUT_MEM_SIZE) return 0;
    const uint8_t *code = m->code;
    for (int i = 0; i < m->range_count; code += m->ranges[i++].size)
        if (memcmp(mem + base + m->ranges[i].offset, code, m->ranges[i].size) != 0) return 0;
    return 1;
}

/* The function at `addr` in a copy of a recompiled module, wherever the program loaded it. Only a
 * function whose first instruction is there is worth comparing, so a miss costs little. */
static GuestFn module_lookup(uint32_t addr) {
    for (int i = 0; i < rt_module_count; i++) {
        const CodeModule *m = &rt_modules[i];
        for (int k = 0; k < m->function_count; k++) {
            uint32_t offset = m->functions[k].addr;
            if (offset > addr || !module_loaded_at(m, addr - offset)) continue;
            rt_module_base = addr - offset;
            return m->functions[k].fn;
        }
    }
    return NULL;
}

/* A program that unpacks its own code leaves nothing for the recompiler to find beforehand. Save
 * the block it called so the project can name it as an [[m68k.module]]. */
static void unknown_code(uint32_t addr) {
    uint32_t start, size;
    if (mm_block_at(addr, &start, &size)) {
        char path[1024];
        snprintf(path, sizeof path, "%s/code-%05X-%X.bin", plat_data_dir(), size, addr - start);
        FILE *f = fopen(path, "wb");
        if (f) {
            fwrite(mem + start, 1, size, f);
            fclose(f);
            rt_fatal("call to unknown code address %06X, offset 0x%X of a %u-byte memory block. The block was "
                     "saved as %s; name it as an [[m68k.module]] in game.toml to recompile it",
                     addr, addr - start, size, path);
        }
    }
    rt_fatal("call to unknown code address %06X", addr);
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
    return module_lookup(addr);
}

uint32_t rt_def_entry(uint32_t type, int id) {
    for (int i = 0; i < rt_def_count; i++)
        if (rt_defs[i].type == type && rt_defs[i].id == id) return rt_defs[i].base;
    return 0;
}

/* Where to call a definition function whose resource was recompiled at `entry`. Some programs keep
 * only a placeholder in the resource and write a jump to one of their own routines over its start
 * once it is loaded; then that copy is the definition function. */
uint32_t rt_def_code(uint32_t entry) {
    for (int i = 0; i < rt_def_count; i++) {
        if (rt_defs[i].base != entry) continue;
        uint32_t loaded = rsrc_loaded_data(rt_defs[i].type, (int16_t)rt_defs[i].id);
        if (loaded && RD16(loaded) == 0x4EF9 && RD32(loaded) != RD32(entry)) return loaded;
    }
    return entry;
}

/* Glue: a few instructions that a program or its libraries write into data while they run, only to
 * reach real code, so the recompiler never sees them. Two common kinds:
 *
 * - THINK C sends an object message with `jsr -n(a5)`: the address holds a branch to
 *   `jsr resolver(a5); jmp (a0)`, and the resolver, ordinary recompiled code, reads the selector
 *   from the caller's jsr instruction and leaves the method's address in A0;
 * - a callback or trap patch in the heap, `bsr.s past; dc.l routine; past: movea.l (a7)+,a1;
 *   movea.l (a1),a1; jmp (a1)`, or an address pushed and reached with rts.
 *
 * Follow glue from `pc`. With `run` clear only check that all of it is of these forms. */
static int glue(uint32_t pc, int run) {
    int pushed = 0;     /* longs this glue put on the stack and has not taken back */
    for (int steps = 0; steps < 12; steps++) {
        pc &= ADDR_MASK;
        if (pc & 1) return 0;
        uint32_t op = RD16(pc), reg = op & 7, dst = (op >> 9) & 7;
        if (((op & 0xFF00) == 0x6000 || (op & 0xFF00) == 0x6100) && (op & 0xFF) != 0 && (op & 0xFF) != 0xFF) {
            if (op & 0x0100) {                                          /* bsr.s */
                if (run) PUSH32(pc + 2);
                pushed++;
            }
            pc += 2 + (uint32_t)(int8_t)op;                             /* bra.s */
        } else if (op == 0x4E71) {                                      /* nop */
            pc += 2;
        } else if (op == 0x4EAD) {                                      /* jsr d16(a5) */
            if (run) {
                PUSH32(pc + 4);
                rt_call(A(5) + (uint32_t)(int16_t)RD16(pc + 2));
                if (cpu.pc != pc + 4) return 1;                         /* unwinding past this call */
            }
            pc += 4;
        } else if ((op & 0xF1FF) == 0x205F && dst != 7) {               /* movea.l (a7)+,An */
            if (run) A(dst) = POP32();
            pushed--;
            pc += 2;
        } else if ((op & 0xF1F8) == 0x2050 && dst != 7 && reg != 7) {   /* movea.l (Am),An */
            if (run) A(dst) = RD32(A(reg));
            pc += 2;
        } else if ((op & 0xF1FF) == 0x207C && dst != 7) {               /* movea.l #address,An */
            if (run) A(dst) = RD32(pc + 2);
            pc += 6;
        } else if (op == 0x2F3C) {                                      /* move.l #value,-(a7) */
            if (run) PUSH32(RD32(pc + 2));
            pushed++;
            pc += 6;
        } else if (op == 0x4E75 && pushed > 0) {                        /* rts, to the address pushed */
            if (run) rt_call(POP32());
            return 1;
        } else if ((op & 0xFFF8) == 0x4ED0 || op == 0x4EED || op == 0x4EF9) { /* jmp (An), d16(a5), address */
            if (run)
                rt_call((op & 0xFFF8) == 0x4ED0 ? A(reg) : op == 0x4EF9 ? RD32(pc + 2)
                                                         : A(5) + (uint32_t)(int16_t)RD16(pc + 2));
            return 1;
        } else {
            return 0;
        }
    }
    return 0;
}

void rt_call(uint32_t addr) {
    GuestFn fn = rt_lookup(addr);
    if (fn) fn();
    else if (glue(addr, 0)) glue(addr, 1);
    else unknown_code(addr & ADDR_MASK);
}

/* Indirect JMP leaving the current function: a tail call when the target is a
 * known function, otherwise a return into some caller's continuation. */
void rt_tail_jump(uint32_t addr) {
    GuestFn fn = rt_lookup(addr);
    if (fn) fn();
    else if (glue(addr, 0)) glue(addr, 1);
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
    WR16(LM_CurJTOffset, rt_jump_table_offset);
    rt_call(rt_entry_point);
    /* An address no recompiled function owns unwinds every caller and arrives here. */
    if (cpu.pc != LAYOUT_CALLBACK_RET)
        rt_fatal("the program continued at %06X, which was not recompiled: usually a computed jump the "
                 "analysis could not follow (see centris survey) or a missing [m68k] extra_entries address",
                 cpu.pc);
}

#endif
