/* Deterministic coverage of what programs built closer to the machine rely on: the sound driver
 * calls and low memory, posted events, 32-bit addressing, code loaded at run time, palettes that
 * name device indices, printing and changes to the program's own resource file. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runtime.h"
#include "display.h"
#include "qd.h"
#include "wm.h"

static int failures;
#define CHECK(cond) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)
#define CHECK_EQ(a, b) do { \
    long long _a = (long long)(a), _b = (long long)(b); \
    if (_a != _b) { fprintf(stderr, "FAIL %s:%d: %s = %lld, expected %lld\n", __FILE__, __LINE__, #a, _a, _b); failures++; } \
} while (0)

/* ---- generated program stubs --------------------------------------------------------- */
#define REFILL 0x20000u
static int refills, module_calls;
static uint32_t refill_channel, module_base;

/* PROCEDURE doubleBack(chan: SndChannelPtr; exhausted: SndDoubleBufferPtr); the third refill is the last */
static void refill(void) {
    uint32_t back = POP32(), buffer = POP32();
    refill_channel = POP32();
    refills++;
    WR32(buffer, 370);
    WR32(buffer + 4, RD32(buffer + 4) | 1u | (refills == 3 ? 4u : 0u));
    cpu.pc = back;
}
static void module_entry(void) {
    module_calls++;
    module_base = rt_module_base;
    cpu.pc = POP32();
}

const FuncEntry rt_functions[] = {{REFILL, refill}};
const int rt_function_count = 1;
const ImageBlob rt_blobs[] = {{0, 0, NULL}};
const int rt_blob_count = 0;
const MdefEntry rt_mdefs[] = {{0, 0}};
const int rt_mdef_count = 0;
const DefEntry rt_defs[] = {{0, 0, 0}};
const int rt_def_count = 0;
const uint32_t rt_entry_point = 0;

/* A module whose bytes 4 to 7 the program changes after loading it: only the rest identifies it. */
static const uint8_t module_code[] = {0x70, 0x2A, 0x4E, 0x71, 0x4E, 0x75};
static const FuncEntry module_functions[] = {{0, module_entry}};
static const CodeRange module_ranges[] = {{0, 4}, {8, 2}};
const CodeModule rt_modules[] = {{"test module", 10, module_functions, 1, module_ranges, 2, module_code}};
const int rt_module_count = 1;

#define EMPTY_RSRC_FORK_BYTES \
    0,0,0,16, 0,0,0,16, 0,0,0,0, 0,0,0,30, \
    0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, \
    0,0,0,0, 0,0,0,0, \
    0,28, 0,30, 0xFF, 0xFF
const uint8_t rt_rsrc_fork[] = {EMPTY_RSRC_FORK_BYTES};
const uint8_t rt_rsrc_fork_end[] = {0};
const uint32_t rt_jump_table_offset = 0, rt_jump_table_size = 0;
const uint32_t rt_below_a5 = 0x20000, rt_above_a5 = 0x20000;

const RtGame rt_game = {
    .name = "system test",
    .data_dir = ".",
    .default_save = "save.dat",
    .default_scale = 1,
    .screen_depth = 8,
    .null_event_ms = 50,
};

/* ---- trap helpers -------------------------------------------------------------------- */
static uint32_t call_trap(uint32_t op, char ret, const char *sig, ...) {
    uint32_t save = cpu.a[7];
    va_list ap;
    va_start(ap, sig);
    if (ret == 'L') PUSH32(0);
    else if (ret != 'V') PUSH16(0);
    for (int i = 0; sig[i]; i++) {
        uint32_t v = va_arg(ap, uint32_t);
        if (sig[i] == 'L') PUSH32(v);
        else if (sig[i] == 'B') PUSH16(v ? 0x0100u : 0u);
        else PUSH16(v & 0xFFFFu);
    }
    va_end(ap);
    TRAP(op);
    uint32_t r = 0;
    if (ret == 'L') r = POP32();
    else if (ret == 'W') r = POP16();
    else if (ret == 'B') r = (POP16() >> 8) & 1;
    CHECK_EQ(cpu.a[7], save);       /* every argument taken, nothing more */
    cpu.a[7] = save;
    return r;
}

/* ---- tests --------------------------------------------------------------------------- */
static void test_sound_versions_and_status(void) {
    static const uint32_t selectors[] = {0x000C0008, 0x00000010, 0x00000014};
    for (int i = 0; i < 3; i++) {
        D(0) = selectors[i];
        CHECK_EQ(call_trap(0xA800, 'L', "") >> 24, 3);           /* the major version comes first */
    }
    uint32_t chanp = mm_new_ptr(4), status = mm_new_ptr(24);
    WR32(chanp, 0);
    CHECK_EQ(call_trap(0xA807, 'W', "LWLL", chanp, 5, 0, 0), 0);
    D(0) = 0x00100008;                                           /* SndChannelStatus, older interfaces */
    CHECK_EQ(call_trap(0xA800, 'W', "LWL", RD32(chanp), 24, status), 0);
    CHECK_EQ(RD8(status + 12), 0);
    D(0) = 0x05100008;                                           /* and with the argument size */
    CHECK_EQ(call_trap(0xA800, 'W', "LWL", RD32(chanp), 24, status), 0);
    D(0) = 0x03140008;                                           /* SndManagerStatus */
    CHECK_EQ(call_trap(0xA800, 'W', "WL", 6, status), 0);
    CHECK_EQ(RD16(status + 2), 1);
    D(0) = 0x0D000008;                                           /* SndStartFilePlay: refused, but cleanly */
    CHECK_EQ((int16_t)call_trap(0xA800, 'W', "LWWLLLLB", 0, 0, 0, 0, 0, 0, 0, 0), -4);
    CHECK_EQ(call_trap(0xA801, 'W', "LB", RD32(chanp), 1), 0);
    mm_dispose_ptr(status);
    mm_dispose_ptr(chanp);
}

static void test_double_buffered_sound(void) {
    uint32_t chanp = mm_new_ptr(4), header = mm_new_ptr(24), buffers[2], status = mm_new_ptr(24);
    WR32(chanp, 0);
    CHECK_EQ(call_trap(0xA807, 'W', "LWLL", chanp, 5, 0, 0), 0);
    uint32_t chan = RD32(chanp);
    memset(mem + header, 0, 24);
    WR16(header, 1);                    /* channels */
    WR16(header + 2, 8);                /* bits */
    WR32(header + 8, 22254u << 16);
    WR32(header + 20, REFILL);
    for (int i = 0; i < 2; i++) {
        buffers[i] = mm_new_ptr(16 + 370);
        memset(mem + buffers[i], 0x80, 16 + 370);
        WR32(buffers[i], 370);
        WR32(buffers[i] + 4, 1);
        WR32(header + 12 + 4 * i, buffers[i]);
    }
    refills = 0;
    D(0) = 0x00200008;                  /* SndPlayDoubleBuffer */
    CHECK_EQ(call_trap(0xA800, 'W', "LL", chan, header), 0);
    D(0) = 0x00100008;
    CHECK_EQ(call_trap(0xA800, 'W', "LWL", chan, 24, status), 0);
    CHECK_EQ(RD8(status + 12), 1);      /* busy */
    uint32_t start = plat_ticks();
    while (refills < 4 && plat_ticks() - start < 60) TRAP(0xA9B4);      /* SystemTask */
    CHECK_EQ(refills, 4);
    CHECK_EQ(refill_channel, chan);
    CHECK(plat_ticks() - start <= 8);   /* a buffer lasts one tick, and playing one asks for the next */
    while (plat_ticks() - start < 60) TRAP(0xA9B4);
    CHECK_EQ(refills, 4);               /* the buffer filled third was marked as the last */
    D(0) = 0x00100008;
    CHECK_EQ(call_trap(0xA800, 'W', "LWL", chan, 24, status), 0);
    CHECK_EQ(RD8(status + 12), 0);
    CHECK_EQ(call_trap(0xA801, 'W', "LB", chan, 1), 0);
    WR16(header + 4, 3);                /* a compressed format */
    D(0) = 0x04200008;
    CHECK((int16_t)call_trap(0xA800, 'W', "LL", chan, header) < 0);
}

static void test_sound_low_memory(void) {
    uint32_t base = RD32(0x266);
    CHECK(base >= LAYOUT_HEAP_START || base > 0x1000);
    uint16_t mask = (uint16_t)RD16(LM_SysEvtMask);
    for (int i = 0; i < 370; i++) WR16(base + 2 * i, 0x8000);   /* what a driver for the hardware does */
    CHECK_EQ(RD16(LM_SysEvtMask), mask);
    CHECK(RD8(0x260) != 0);
}

static void test_posted_event_is_rewritten_in_place(void) {
    uint32_t ev = mm_new_ptr(16);
    uint32_t save = cpu.a[7];
    A(0) = 12;                          /* app1Evt */
    D(0) = 0x1234;
    TRAP(0xA12F);                       /* PPostEvent */
    CHECK_EQ(D(0), 0);
    uint32_t element = A(0);
    CHECK(element != 0);
    WR16(element + 16, 77);             /* evtQWhere */
    WR16(element + 18, 99);
    cpu.a[7] = save;
    CHECK_EQ(call_trap(0xA970, 'B', "WL", 0xFFFF, ev), 1);      /* GetNextEvent */
    CHECK_EQ(RD16(ev), 12);
    CHECK_EQ(RD32(ev + 2), 0x1234);
    CHECK_EQ(RD16(ev + 10), 77);
    CHECK_EQ(RD16(ev + 12), 99);
    uint16_t mask = (uint16_t)RD16(LM_SysEvtMask);
    WR16(LM_SysEvtMask, 0);
    A(0) = 12;
    TRAP(0xA12F);
    CHECK_EQ(D(0), 1);                  /* evtNotEnb */
    WR16(LM_SysEvtMask, mask);
    cpu.a[7] = save;

    /* null_event_ms: empty passes of an event loop come no closer together than that */
    call_trap(0xA860, 'B', "WLLL", 0, ev, 0, 0);
    uint64_t start = plat_microseconds();
    for (int i = 0; i < 10; i++) CHECK_EQ(call_trap(0xA860, 'B', "WLLL", 0, ev, 0, 0), 0);
    CHECK(plat_microseconds() - start >= 450000);
    CHECK(plat_microseconds() - start < 700000);
    mm_dispose_ptr(ev);
}

static void test_loaded_module(void) {
    uint32_t block = mm_new_ptr(64);
    memset(mem + block, 0, 64);
    memcpy(mem + block + 6, module_code, 4);
    memcpy(mem + block + 14, module_code + 4, 2);
    WR32(block + 10, 0xDEADBEEF);       /* the module's own data */
    uint32_t save = cpu.a[7];
    PUSH32(0x1234);
    rt_call(block + 6);
    CHECK_EQ(module_calls, 1);
    CHECK_EQ(module_base, block + 6);
    CHECK_EQ(cpu.a[7], save);
    CHECK(rt_lookup(block + 8) == NULL);
    WR8(block + 15, 0);                 /* other code is not the module */
    CHECK(rt_lookup(block + 6) == NULL);
    cpu.a[7] = save;
    mm_dispose_ptr(block);
}

static void test_addressing_mode(void) {
    D(0) = 1;
    TRAP(0xA05D);                       /* SwapMMUMode */
    CHECK_EQ(D(0) & 0xFF, 0);
    CHECK_EQ(rt_addr_mask, ADDR_MASK_32);
    D(0) = 0;
    TRAP(0xA05D);
    CHECK_EQ(D(0) & 0xFF, 1);
    CHECK_EQ(rt_addr_mask, ADDR_MASK_24);
}

static void test_explicit_palette_entries(void) {
    Rect bounds = display_bounds();
    uint32_t win = wm_new_window(0, bounds, "explicit", 1, 0, 0xFFFFFFFFu, 0, 0, 1);
    CHECK(win != 0);
    qd_set_port(win);
    uint32_t pal = call_trap(0xAA91, 'L', "WLWW", 40, 0, 0x000A, 0);     /* pmTolerant + pmExplicit */
    uint32_t c = mm_new_ptr(8), usage = mm_new_ptr(4);
    WR16(c, 0x1200); WR16(c + 2, 0x3400); WR16(c + 4, 0x5600);
    call_trap(0xAA9C, 'V', "LWL", pal, 37, c);                  /* SetEntryColor */
    call_trap(0xAA95, 'V', "LLB", win, pal, 1);                 /* SetPalette */
    call_trap(0xAA94, 'V', "L", win);                           /* ActivatePalette */
    CHECK_EQ(qd_raw_to_rgb(8, qd_display_ctab(), 37), 0x123456); /* at device index 37 */
    CHECK_EQ(qd_raw_to_rgb(8, qd_display_ctab(), 0), 0xFFFFFF); /* white and black stay */
    CHECK_EQ(qd_raw_to_rgb(8, qd_display_ctab(), 255), 0x000000);

    call_trap(0xAA9E, 'V', "LWWW", pal, 5, 4, (uint32_t)-1);    /* SetEntryUsage */
    call_trap(0xAA9D, 'V', "LWLL", pal, 5, usage, usage + 2);   /* GetEntryUsage */
    CHECK_EQ(RD16(usage), 4);
    CHECK_EQ(RD16(usage + 2), 0);

    /* SaveFore, change the colour, RestoreFore */
    uint32_t spec = mm_new_ptr(8);
    qd_set_port(win);
    call_trap(0xAA14, 'V', "L", c);                             /* RGBForeColor */
    D(0) = 0x040D;
    call_trap(0xAAA2, 'V', "L", spec);
    WR16(c, 0);
    call_trap(0xAA14, 'V', "L", c);
    D(0) = 0x040F;
    call_trap(0xAAA2, 'V', "L", spec);
    call_trap(0xAA19, 'V', "L", c);                             /* GetForeColor */
    CHECK_EQ(RD16(c) >> 8, 0x12);
    call_trap(0xAA93, 'V', "L", pal);
    wm_dispose(win, 1);
}

static void test_script_line_layout(void) {
    static const char text[] = "one two three  ";
    uint32_t t = mm_new_ptr(32), width = mm_new_ptr(4), offset = mm_new_ptr(4);
    uint32_t win = wm_new_window(0, display_bounds(), "text", 1, 0, 0xFFFFFFFFu, 0, 0, 1);
    qd_set_port(win);
    memcpy(mem + t, text, sizeof text);
    D(0) = 0;
    CHECK_EQ(call_trap(0xA8B5, 'L', "LLL", t, 15, 0x84080028), 13);     /* VisibleLength */
    int one_two = (int16_t)call_trap(0xA886, 'W', "LWW", t, 0, 7);      /* TextWidth */
    WR32(width, (uint32_t)(one_two + 3) << 16);
    WR32(offset, 1);
    uint32_t save = cpu.a[7];
    PUSH16(0);                                                  /* StyledLineBreak: a byte result */
    PUSH32(t); PUSH32(15); PUSH32(0); PUSH32(15); PUSH32(0); PUSH32(width); PUSH32(offset);
    PUSH32(0x821CFFFE);
    TRAP(0xA8B5);
    CHECK_EQ(RD8(A(7)), 0);                                     /* smBreakWord */
    CHECK_EQ(cpu.a[7], save - 2);
    cpu.a[7] = save;
    CHECK_EQ(RD32(offset), 8);                                  /* after "one two " */
    wm_dispose(win, 1);
}

static void test_printing_is_cancelled(void) {
    uint32_t record = mm_new_handle(120);
    memset(mem + RD32(record), 0, 120);
    call_trap(0xA8FD, 'V', "LL", record, 0x20040480);           /* PrintDefault */
    CHECK_EQ(RD16(RD32(record)), 3);
    CHECK(RD16(RD32(record) + 12) > 0);
    CHECK_EQ(call_trap(0xA8FD, 'B', "LL", record, 0x32040488), 0);      /* PrJobDialog */
    mm_dispose_handle(record);
}

/* What the program changes in its own file is there again at the next start. */
#define TYPE FOURCC('T', 'e', 's', 't')
static void test_own_resources(int second) {
    uint32_t h = call_trap(0xA9A0, 'L', "LW", TYPE, 128);
    if (second) {
        CHECK(h != 0);
        if (h) CHECK_EQ(RD32(RD32(h)), 0xCAFEF00D);
        call_trap(0xA9AD, 'V', "L", h);                         /* RmveResource */
        CHECK(call_trap(0xA9A0, 'L', "LW", TYPE, 128) == 0);
        return;
    }
    CHECK(h == 0);
    h = mm_new_handle(4);
    WR32(RD32(h), 0x12345678);
    uint32_t name = mm_new_ptr(2);
    WR8(name, 0);
    call_trap(0xA9AB, 'V', "LLWL", h, TYPE, 128, name);         /* AddResource */
    WR32(RD32(h), 0xCAFEF00D);
    call_trap(0xA9AA, 'V', "L", h);                             /* ChangedResource */
    call_trap(0xA9B0, 'V', "L", h);                             /* WriteResource */
    CHECK_EQ(RD16(LM_ResErr), 0);
}

int main(int argc, char **argv) {
    int second = argc > 1 && !strcmp(argv[1], "second");
    rt_init(true, 1, NULL);
    call_trap(0xA86E, 'V', "L", mm_new_ptr(512) + 256);         /* InitGraf */
    test_own_resources(second);
    if (!second) {
        test_sound_versions_and_status();
        test_double_buffered_sound();
        test_sound_low_memory();
        test_posted_event_is_rewritten_in_place();
        test_loaded_module();
        test_addressing_mode();
        test_explicit_palette_entries();
        test_script_line_layout();
        test_printing_is_cancelled();
    }
    if (failures)
        fprintf(stderr, "system tests: %d failure(s)\n", failures);
    else
        printf("system tests: ok\n");
    return failures ? 1 : 0;
}
