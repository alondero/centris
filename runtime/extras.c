#include <math.h>
#include "wm.h"
#include "qd.h"

static void no_stack_result(void) { D(0) = 0; }

static void t_ResrvMem(uint32_t op) { (void)op; D(0) = 0; }

static int lower_mac(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

static void t_CmpString(uint32_t op) {
    uint32_t a = A(0), b = A(1);
    int na = a ? RD8(a) : 0, nb = b ? RD8(b) : 0;
    int insensitive = (op & 0x0600) != 0;
    int n = na < nb ? na : nb, cmp = 0;
    for (int i = 0; i < n; i++) {
        int ca = RD8(a + 1 + i), cb = RD8(b + 1 + i);
        if (insensitive) { ca = lower_mac(ca); cb = lower_mac(cb); }
        if (ca != cb) { cmp = ca < cb ? -1 : 1; break; }
    }
    if (!cmp && na != nb) cmp = na < nb ? -1 : 1;
    D(0) = (uint32_t)(int32_t)cmp;
}

enum {
    MODEL_SCRIPT_MANAGER_VERSION = 0x0710,
    MODEL_KEYBOARD_EXTENDED_ADB = 4,
    MODEL_PAGE_SIZE = 4096,
    MODEL_ROM_SIZE = (int)(LAYOUT_MEM_SIZE - ROM_START),
};
#if RT_CPU_PPC
enum {
    MODEL_MACHINE_POWER_MACINTOSH_6100 = 75,
    MODEL_MACHINE = MODEL_MACHINE_POWER_MACINTOSH_6100,
    MODEL_FPU = 0,
};
#else
enum {
    MODEL_MACHINE_IICI = 11,
    MODEL_MACHINE = MODEL_MACHINE_IICI,
    MODEL_FPU_68882 = 2,
    MODEL_FPU = MODEL_FPU_68882,
};
#endif
enum { GESTALT_MACHINE_OF_SYSENVIRONS_ZERO = 2 };

static void t_SysEnvirons(uint32_t op) {
    (void)op;
    uint32_t r = A(0);
    if (!r) { D(0) = (uint32_t)-50; return; }
    memset(mem + r, 0, 16);
    WR16(r, 2);
    WR16(r + 2, MODEL_MACHINE - GESTALT_MACHINE_OF_SYSENVIRONS_ZERO);
    WR16(r + 4, MODEL_SYSTEM_VERSION);
    WR16(r + 6, MODEL_CPU_FLAG + 1);
    WR8(r + 8, MODEL_FPU != 0);
    WR8(r + 9, 1);
    WR16(r + 10, 0);
    WR16(r + 12, MODEL_KEYBOARD_EXTENDED_ADB);
    WR16(r + 14, (uint16_t)-1);
    D(0) = 0;
}

enum { gestaltUndefSelectorErr = -5551 };
enum { gestaltHasColor = 1, gestaltHasDeepGWorlds = 2, gestaltHasDirectPixMaps = 4, gestaltHasGrayishTextOr = 8 };
enum { gestaltStereoCapability = 1, gestaltSndPlayDoubleBuffer = 1 << 10, gestaltMultiChannels = 1 << 11 };
enum { gestaltTempMemSupport = 1 << 4, gestaltRealTempMemory = 1 << 5, gestaltTempMemTracked = 1 << 6 };
enum { gestalt32BitAddressing = 1, gestalt32BitSysZone = 2, gestalt32BitCapable = 4 };
enum { gestaltHasFSSpecCalls = 2, gestaltFindFolderPresent = 1, gestaltStandardFile58 = 1, gestaltPopupPresent = 1 };

typedef struct {
    char selector[5];
    uint32_t value;
} GestaltFeature;

static const GestaltFeature gestalt_features[] = {
#if RT_CPU_PPC
    {"sysa", 2},
    {"cput", 0x101},
    {"addr", gestalt32BitAddressing | gestalt32BitSysZone | gestalt32BitCapable},
    {"snd ", gestaltStereoCapability | gestaltMultiChannels},
#else
    {"sysa", 1},
    {"addr", gestalt32BitCapable},
    {"snd ", gestaltStereoCapability | gestaltSndPlayDoubleBuffer | gestaltMultiChannels},
#endif
    {"vers", 1},
    {"mach", MODEL_MACHINE},
    {"proc", MODEL_CPU_FLAG + 1},
    {"fpu ", MODEL_FPU},
    {"mmu ", 0},
    {"hdwr", 0},
    {"kbd ", MODEL_KEYBOARD_EXTENDED_ADB},
    {"sysv", MODEL_SYSTEM_VERSION},
    {"os  ", gestaltTempMemSupport | gestaltRealTempMemory | gestaltTempMemTracked},
    {"vm  ", 0},
    {"pgsz", MODEL_PAGE_SIZE},
    {"ram ", LAYOUT_MEM_SIZE},
    {"lram", LAYOUT_MEM_SIZE},
    {"rom ", MODEL_ROM_SIZE},
    {"qd  ", 0x230},
    {"qdrw", gestaltHasColor | gestaltHasDeepGWorlds | gestaltHasDirectPixMaps | gestaltHasGrayishTextOr},
    {"clut", 1},
    {"tmgr", 3},
    {"te  ", 1},
    {"font", 0},
    {"scri", MODEL_SCRIPT_MANAGER_VERSION},
    {"scr#", 1},
    {"fs  ", gestaltHasFSSpecCalls},
    {"fold", gestaltFindFolderPresent},
    {"stdf", gestaltStandardFile58},
    {"popu", gestaltPopupPresent},
    {"rsrc", 0},
};

int gestalt_query(uint32_t selector, uint32_t *value) {
    for (size_t i = 0; i < sizeof gestalt_features / sizeof gestalt_features[0]; i++) {
        const char *name = gestalt_features[i].selector;
        if (FOURCC((uint8_t)name[0], (uint8_t)name[1], (uint8_t)name[2], (uint8_t)name[3]) != selector) continue;
        if (value) *value = gestalt_features[i].value;
        return 0;
    }
    if (value) *value = 0;
    return gestaltUndefSelectorErr;
}

static void t_Gestalt(uint32_t op) {
    (void)op;
    uint32_t value = 0;
    uint32_t sel = D(0);
    int err = gestalt_query(sel, &value);
    if (rt_trace_traps)
        rt_log("  Gestalt '%c%c%c%c' -> %d value %08X", sel >> 24, (sel >> 16) & 0xFF, (sel >> 8) & 0xFF, sel & 0xFF, err, value);
    A(0) = value;
    D(0) = (uint32_t)(int32_t)err;
}

static void t_SwapMMUMode(uint32_t op) {
    (void)op;
    uint8_t old = RD8(LM_MMU32Bit), mmu_mode = (uint8_t)D(0);
    WR8(LM_MMU32Bit, mmu_mode);
#if !RT_CPU_PPC
    if (!old && mmu_mode) wm_screen_open();
    rt_addr_mask = mmu_mode ? ADDR_MASK_32 : ADDR_MASK_24;
    if (old && !mmu_mode) wm_screen_close();
#endif
    D(0) = (D(0) & 0xFFFFFF00u) | old;
}
static void t_HWPriv(uint32_t op) { (void)op; }
static void t_IdleState(uint32_t op) { (void)op; D(0) = 0; }

#define fontNotOutlineErr (-32615)
static void t_FontDispatch(uint32_t op) {
    static uint8_t outline_preferred, preserve_glyph;
    (void)op;
    switch (D(0) & 0xFFFF) {
    case 0: pop_l(); pop_l(); ret_bool(0); break;               /* IsOutline(numer, denom) */
    case 1: outline_preferred = pop_bool() != 0; break;         /* SetOutlinePreferred */
    case 8:                                                     /* OutlineMetrics */
        for (int i = 0; i < 8; i++) pop_l();
        pop_w();
        ret_w((uint16_t)fontNotOutlineErr);
        break;
    case 9: ret_bool(outline_preferred); break;                 /* GetOutlinePreferred */
    case 10: preserve_glyph = pop_bool() != 0; break;           /* SetPreserveGlyph */
    case 11: ret_bool(preserve_glyph); break;                   /* GetPreserveGlyph */
    case 12: ret_w(noErr); break;                               /* FlushFonts */
    default: rt_fatal("unsupported FontDispatch selector %u", D(0) & 0xFFFF);
    }
}

#define PSN_LOW 0x2001u
#define procNotFound (-600)

static int psn_is_current(uint32_t psn) {
    uint32_t hi = RD32(psn), lo = RD32(psn + 4);
    return !hi && (lo == PSN_LOW || lo == 2 /* kCurrentProcess */);
}
static void process_information(uint32_t info) {
    uint32_t name = RD32(info + 4);
    if (name) memmove(mem + name, mem + LM_CurApName, RD8(LM_CurApName) + 1u);
    WR32(info + 8, 0);
    WR32(info + 12, PSN_LOW);
    WR32(info + 16, FOURCC('A', 'P', 'P', 'L'));
    WR32(info + 20, 0);                       /* signature: not kept with the resource fork */
    WR32(info + 24, 0x000058E0);              /* modes: background, 32-bit and high-level event aware */
    WR32(info + 28, LAYOUT_HEAP_START);
    WR32(info + 32, LAYOUT_HEAP_END - LAYOUT_HEAP_START);
    WR32(info + 36, mm_free_bytes());
    WR32(info + 40, 0);                       /* launched by the Finder, long gone */
    WR32(info + 44, 0);
    WR32(info + 48, 0);
    WR32(info + 52, RD32(LM_Ticks));
}
static void t_OSDispatch(uint32_t op) {
    (void)op;
    int selector = pop_w();
    uint32_t a, b;
    switch (selector) {
    case 0x15:                                                  /* TempMaxMem(VAR grow) */
        a = pop_l();
        if (a) WR32(a, 0);
        ret_l(mm_free_bytes());
        break;
    case 0x16: ret_l(LAYOUT_HEAP_END); break;                          /* TempTopMem */
    case 0x18: ret_l(mm_free_bytes()); break;                   /* TempFreeMem */
    case 0x1D:                                                  /* TempNewHandle(size, VAR result) */
        a = pop_l(); b = pop_l();
        b = mm_new_handle(b);
        if (a) WR16(a, b ? 0 : (uint16_t)memFullErr);
        ret_l(b);
        break;
    case 0x1E: case 0x1F:                                       /* TempHLock, TempHUnlock(h, VAR result) */
        a = pop_l(); b = pop_l();
        mm_set_state(b, (uint8_t)(selector == 0x1E ? mm_get_state(b) | 0x80 : mm_get_state(b) & ~0x80));
        if (a) WR16(a, 0);
        break;
    case 0x20:                                                  /* TempDisposeHandle(h, VAR result) */
        a = pop_l();
        mm_dispose_handle(pop_l());
        if (a) WR16(a, 0);
        break;
    case 0x39:                                                  /* GetFrontProcess(VAR psn; filler) */
        pop_l();
        __attribute__((fallthrough));
    case 0x37:                                                  /* GetCurrentProcess(VAR psn) */
        a = pop_l();
        WR32(a, 0);
        WR32(a + 4, PSN_LOW);
        ret_w(noErr);
        break;
    case 0x38: {                                                /* GetNextProcess(VAR psn) */
        a = pop_l();
        int first = !RD32(a) && !RD32(a + 4);
        WR32(a, 0);
        WR32(a + 4, first ? PSN_LOW : 0);
        ret_w((uint16_t)(first ? noErr : procNotFound));
        break;
    }
    case 0x3A:                                                  /* GetProcessInformation(psn, VAR info) */
        b = pop_l(); a = pop_l();
        if (psn_is_current(a)) process_information(b);
        ret_w((uint16_t)(psn_is_current(a) ? noErr : procNotFound));
        break;
    case 0x3B: case 0x3C:                                       /* SetFrontProcess, WakeUpProcess(psn) */
        a = pop_l();
        ret_w((uint16_t)(psn_is_current(a) ? noErr : procNotFound));
        break;
    case 0x3D: {                                                /* SameProcess(psn1, psn2, VAR result) */
        uint32_t out = pop_l();
        b = pop_l(); a = pop_l();
        int known = psn_is_current(a) && psn_is_current(b);
        WR8(out, known || (RD32(a) == RD32(b) && RD32(a + 4) == RD32(b + 4)));
        ret_w(noErr);
        break;
    }
    default: rt_fatal("unsupported OSDispatch selector %04X", selector);
    }
}

static uint32_t uabs32(int32_t v) {
    return v < 0 ? (uint32_t)(-(int64_t)v) : (uint32_t)v;
}

static uint32_t fixed_saturate(int64_t v) {
    if (v > INT32_MAX) return 0x7FFFFFFFu;
    if (v < INT32_MIN) return 0x80000000u;
    return (uint32_t)v;
}

static uint32_t fixed_saturate_mag(int negative, uint64_t mag) {
    if (!negative) return mag > 0x7FFFFFFFu ? 0x7FFFFFFFu : (uint32_t)mag;
    if (mag >= 0x80000000u) return 0x80000000u;
    return 0u - (uint32_t)mag;
}

static int fixed_round_extra(int negative, uint64_t rem, uint64_t threshold) {
#if RT_CPU_PPC
    return rem > threshold || (rem == threshold && !negative);
#else
    (void)negative;
    return rem >= threshold;
#endif
}

static uint32_t mul_scaled(int32_t a, int32_t b, int bits) {
    int negative = (a < 0) != (b < 0);
    uint64_t product = (uint64_t)uabs32(a) * uabs32(b);
    uint64_t q = product >> bits;
    uint64_t rem = product & ((1ull << bits) - 1);
    if (fixed_round_extra(negative, rem, 1ull << (bits - 1))) q++;
    return fixed_saturate_mag(negative, q);
}

static uint32_t div_scaled(int32_t a, int32_t b, int bits) {
    if (!b) return a < 0 ? 0x80000000u : 0x7FFFFFFFu;
    int negative = (a < 0) != (b < 0);
    uint64_t num = (uint64_t)uabs32(a) << bits;
    uint64_t den = uabs32(b);
    uint64_t q = num / den;
    uint64_t rem = num % den;
    if (fixed_round_extra(negative, 2 * rem, den)) q++;
    return fixed_saturate_mag(negative, q);
}

static uint32_t round_shift_away(int32_t v, int bits) {
    int negative = v < 0;
    uint64_t mag = uabs32(v);
    uint64_t q = (mag + (1ull << (bits - 1))) >> bits;
    return fixed_saturate_mag(negative, q);
}

static int64_t floor_shift_signed(int64_t v, int bits) {
    if (v >= 0) return v >> bits;
    return -(int64_t)(((uint64_t)(-v) + ((1ull << bits) - 1)) >> bits);
}

void t_FixRatio(uint32_t op) {
    (void)op;
    int16_t den = pop_w(), num = pop_w();
    ret_l(div_scaled(num, den, 16));
}

void t_FixMul(uint32_t op) {
    (void)op;
    int32_t b = (int32_t)pop_l(), a = (int32_t)pop_l();
    ret_l(mul_scaled(a, b, 16));
}

void t_FixDiv(uint32_t op) {
    (void)op;
    int32_t b = (int32_t)pop_l(), a = (int32_t)pop_l();
    ret_l(div_scaled(a, b, 16));
}

void t_FixRound(uint32_t op) {
    (void)op;
    int64_t rounded = floor_shift_signed((int64_t)(int32_t)pop_l() + 0x8000, 16);
    if (rounded > INT16_MAX) rounded = INT16_MAX;
    if (rounded < INT16_MIN) rounded = INT16_MIN;
    ret_w((uint32_t)rounded);
}

void t_Long2Fix(uint32_t op) {
    (void)op;
    ret_l(fixed_saturate((int64_t)(int32_t)pop_l() * 65536));
}

void t_Fix2Long(uint32_t op) {
    (void)op;
    ret_l(round_shift_away((int32_t)pop_l(), 16));
}

void t_Fix2Frac(uint32_t op) {
    (void)op;
    ret_l(fixed_saturate((int64_t)(int32_t)pop_l() * 16384));
}

void t_Frac2Fix(uint32_t op) {
    (void)op;
    ret_l(round_shift_away((int32_t)pop_l(), 14));
}

void t_FracMul(uint32_t op) {
    (void)op;
    int32_t b = (int32_t)pop_l(), a = (int32_t)pop_l();
    ret_l(mul_scaled(a, b, 30));
}

void t_FracDiv(uint32_t op) {
    (void)op;
    int32_t b = (int32_t)pop_l(), a = (int32_t)pop_l();
    ret_l(div_scaled(a, b, 30));
}

static uint64_t isqrt64(uint64_t n) {
    uint64_t root = 0, bit = 1ull << 62;
    while (bit > n) bit >>= 2;
    for (; bit; bit >>= 2) {
        if (n >= root + bit) {
            n -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
    }
    return root;
}

void t_FracSqrt(uint32_t op) {
    (void)op;
    uint64_t n = (uint64_t)pop_l() << 30;
    uint64_t root = isqrt64(n);
    if (n - root * root >= root + 1) root++;
    ret_l((uint32_t)root);
}

static uint32_t floating_to_scaled(long double x, int bits) {
    if (isnan(x)) return signbit(x) ? 0x80000000u : 0x7FFFFFFFu;
    long double scaled = ldexpl(x, bits);
    long double rounded = scaled >= 0 ? floorl(scaled + 0.5L) : ceill(scaled - 0.5L);
    if (rounded > 2147483647.0L) return 0x7FFFFFFFu;
    if (rounded < -2147483648.0L) return 0x80000000u;
    return (uint32_t)(int32_t)rounded;
}

void t_FracSin(uint32_t op) {
    (void)op;
    double x = (double)(int32_t)pop_l() / 65536.0;
    ret_l(floating_to_scaled(sin(x), 30));
}

void t_FracCos(uint32_t op) {
    (void)op;
    double x = (double)(int32_t)pop_l() / 65536.0;
    ret_l(floating_to_scaled(cos(x), 30));
}

void t_FixATan2(uint32_t op) {
    (void)op;
    int32_t y = (int32_t)pop_l(), x = (int32_t)pop_l();
    if (!y) {
        if (x < 0) ret_l(x == INT32_MIN ? 234019u : 0x00032440u);
        else ret_l(0);
        return;
    }
    ret_l(floating_to_scaled(atan2((double)y, (double)x), 16));
}

void t_HiWord(uint32_t op) { (void)op; ret_w(pop_l() >> 16); }
void t_LoWord(uint32_t op) { (void)op; ret_w(pop_l() & 0xFFFF); }

void t_MovePortTo(uint32_t op) {
    (void)op;
    int16_t v = pop_w(), h = pop_w();
    uint32_t port = qd_port();
    if (wm_is_window(port)) {
        wm_move_window_to(port, h, v);
        return;
    }
    Rect pr = rd_rect(port + PORT_RECT);
    uint32_t bm = port_is_color(port) ? deref(RD32(port + CPORT_PIXMAP)) : port + 2;
    Rect b = rd_rect(bm + 6);
    int dl = (pr.left - h) - b.left;
    int dt = (pr.top - v) - b.top;
    wr_rect(bm + 6, rect_offset(b, dl, dt));
}

static long double rd_ext80(uint32_t a) {
    uint16_t se = (uint16_t)RD16(a);
    uint64_t m = ((uint64_t)RD32(a + 2) << 32) | RD32(a + 6);
    int sign = se >> 15, e = se & 0x7FFF;
    long double v;
    if (e == 0x7FFF) v = (m << 1) ? NAN : INFINITY;
    else if (e == 0 && m == 0) v = 0.0L;
    else v = ldexpl((long double)m, e - 16383 - 63);
    return sign ? -v : v;
}

static void wr_ext80(uint32_t a, long double x) {
    int sign = signbit(x) != 0;
    if (isnan(x)) {
        WR16(a, (uint16_t)(0x7FFF | (sign << 15)));
        WR32(a + 2, 0xC0000000u);
        WR32(a + 6, 0);
        return;
    }
    if (isinf(x)) {
        WR16(a, (uint16_t)(0x7FFF | (sign << 15)));
        WR32(a + 2, 0x80000000u);
        WR32(a + 6, 0);
        return;
    }
    if (x == 0) {
        WR16(a, (uint16_t)(sign << 15));
        WR32(a + 2, 0);
        WR32(a + 6, 0);
        return;
    }
    int e = 0;
    long double f = frexpl(fabsl(x), &e);
    uint64_t m = (uint64_t)ldexpl(f, 64);
    int exponent = e - 1 + 16383;
    if (exponent >= 0x7FFF) {
        wr_ext80(a, sign ? -INFINITY : INFINITY);
        return;
    }
    WR16(a, (uint16_t)(exponent | (sign << 15)));
    WR32(a + 2, (uint32_t)(m >> 32));
    WR32(a + 6, (uint32_t)m);
}

uint32_t fixmath_x2fix(long double x) { return floating_to_scaled(x, 16); }
uint32_t fixmath_x2frac(long double x) { return floating_to_scaled(x, 30); }

void t_Fix2X(uint32_t op) {
    (void)op;
    int32_t x = (int32_t)pop_l();
    uint32_t out = pop_l();
    wr_ext80(out, (long double)x / 65536.0L);
}

void t_X2Fix(uint32_t op) {
    (void)op;
    ret_l(fixmath_x2fix(rd_ext80(pop_l())));
}

void t_Frac2X(uint32_t op) {
    (void)op;
    int32_t x = (int32_t)pop_l();
    uint32_t out = pop_l();
    wr_ext80(out, (long double)x / 1073741824.0L);
}

void t_X2Frac(uint32_t op) {
    (void)op;
    ret_l(fixmath_x2frac(rd_ext80(pop_l())));
}

void t_PackBits(uint32_t op) {
    (void)op;
    int remaining = pop_w();
    uint32_t dstvar = pop_l(), srcvar = pop_l();
    uint32_t src = RD32(srcvar), dst = RD32(dstvar);
    while (remaining > 0) {
        uint32_t byte = RD8(src);
        int limit = remaining < 128 ? remaining : 128;
        int run = 1;
        while (run < limit && RD8(src + run) == byte) run++;
        if (run >= 3) {
            WR8(dst++, (uint32_t)(257 - run));
            WR8(dst++, byte);
            src += run;
            remaining -= run;
            continue;
        }
        uint32_t literal = src;
        int count = 0;
        while (remaining > 0 && count < 128) {
            byte = RD8(src);
            run = 1;
            while (run < remaining && run < 3 && RD8(src + run) == byte) run++;
            if (run >= 3) break;
            src++;
            remaining--;
            count++;
        }
        WR8(dst++, (uint32_t)(count - 1));
        for (int i = 0; i < count; i++) WR8(dst + i, RD8(literal + i));
        dst += count;
    }
    WR32(srcvar, src);
    WR32(dstvar, dst);
}

void t_UnpackBits(uint32_t op) {
    (void)op;
    int remaining = pop_w();
    uint32_t dstvar = pop_l(), srcvar = pop_l();
    uint32_t src = RD32(srcvar), dst = RD32(dstvar);
    int produced = 0;
    while (produced < remaining) {
        uint32_t control = RD8(src++);
        if (control < 128) {
            int count = (int)control + 1;
            int take = count;
            if (take > remaining - produced) take = remaining - produced;
            for (int i = 0; i < take; i++) WR8(dst + produced + i, RD8(src + i));
            src += count;
            produced += take;
        } else if (control > 128) {
            int count = 257 - (int)control;
            uint32_t byte = RD8(src++);
            int take = count;
            if (take > remaining - produced) take = remaining - produced;
            for (int i = 0; i < take; i++) WR8(dst + produced + i, byte);
            produced += take;
        }
    }
    WR32(srcvar, src);
    WR32(dstvar, dst + produced);
}

static void scriptutil_string_to_format_rec(void) {
    uint32_t out = pop_l();
    (void)pop_l();
    uint32_t in = pop_l();
    int n = in ? RD8(in) : 0;
    if (n > 253) n = 253;
    WR8(out, (uint32_t)n);
    WR8(out + 1, 0);
    for (int i = 0; i < n; i++) WR8(out + 2 + i, RD8(in + 1 + i));
    ret_w(0);
}

static void scriptutil_extended_to_string(void) {
    uint32_t out = pop_l();
    (void)pop_l();
    uint32_t format = pop_l();
    uint32_t xaddr = pop_l();
    long double x = rd_ext80(xaddr);
    long long v = llrintl(x);
    int negative = v < 0;
    unsigned long long mag = negative ? (unsigned long long)(-v) : (unsigned long long)v;

    char digits[32], grouped[48];
    snprintf(digits, sizeof digits, "%llu", mag);
    int nd = (int)strlen(digits);
    int use_grouping = 0, decimals = 0, dollar = 0;
    if (format) {
        int n = RD8(format);
        int after_point = 0;
        for (int i = 0; i < n; i++) {
            int c = RD8(format + 2 + i);
            if (c == ',') use_grouping = 1;
            else if (c == '.') after_point = 1;
            else if (c == '0' && after_point) decimals++;
            else if (c == '$') dollar = 1;
            else if (c == ';') break;
        }
    }
    int pos = 0;
    if (negative) grouped[pos++] = '-';
    if (dollar) grouped[pos++] = '$';
    for (int i = 0; i < nd; i++) {
        if (use_grouping && i && (nd - i) % 3 == 0) grouped[pos++] = ',';
        grouped[pos++] = digits[i];
    }
    if (decimals) {
        grouped[pos++] = '.';
        for (int i = 0; i < decimals; i++) grouped[pos++] = '0';
    }
    grouped[pos] = 0;
    c_to_pstr(grouped, out);
    ret_w(0);
}

static void scriptutil_styled_line_break(void) {
    uint32_t offset = pop_l(), fixed = pop_l();
    pop_l();
    int end = (int)pop_l(), start = (int)pop_l();
    pop_l();
    uint32_t text = pop_l();
    int width = (int32_t)RD32(fixed) >> 16, stop = 0, before = width;
    int code = text_line_break(text, start, end, RD32(offset) != 0, &width, &stop);
    WR32(fixed, RD32(fixed) - ((uint32_t)(before - width) << 16));
    WR32(offset, (uint32_t)stop);
    WR8(A(7), (uint8_t)code);
}

enum { smVersion = 0, smEnabled = 4, smFontForce = 8, smIntlForce = 10, smVariables = 44 };
static uint32_t script_manager_vars[smVariables / 2] = {
    [smVersion / 2] = MODEL_SCRIPT_MANAGER_VERSION, [smEnabled / 2] = 1, [smFontForce / 2] = 0, [smIntlForce / 2] = 0xFF
};

static uint32_t script_variable(int script, int verb) {
    if (script != 0 && script != -1 && script != -2) return 0;      /* smRoman, smSystemScript, smCurrentScript */
    switch (verb) {
    case 0: return MODEL_SCRIPT_MANAGER_VERSION;                      /* smScriptVersion */
    case 4: return 1;                           /* smScriptEnabled */
    case 12: return 0;                          /* smScriptSysFond: Chicago */
    case 14: return 3;                          /* smScriptAppFond: Geneva */
    case 78: return 4u << 16 | 9;               /* smScriptMonoFondSize: Monaco */
    case 80: return 3u << 16 | 12;              /* smScriptPrefFondSize */
    case 82: return 3u << 16 | 9;               /* smScriptSmallFondSize */
    case 84: return 12;                         /* smScriptSysFondSize */
    case 86: return 3u << 16 | 12;              /* smScriptAppFondSize */
    case 88: return 3u << 16 | 9;               /* smScriptHelpFondSize */
    }
    return 0;
}

static bool script_manager_dispatch(uint32_t sel) {
    int verb;
    uint32_t v;
    switch (sel) {
    case 0x82000000u:                           /* FontScript: INTEGER */
    case 0x82000002u:                           /* IntlScript: INTEGER */
        ret_w(0);
        return true;
    case 0x80020004u:                           /* KeyScript(code: INTEGER) */
        pop_w();
        return true;
    case 0x82020006u:                           /* Font2Script(fontNumber: INTEGER): INTEGER */
        pop_w();
        ret_w(0);
        return true;
    case 0x84020008u:                           /* GetEnvirons(verb: INTEGER): LONGINT */
        verb = pop_w();
        ret_l(verb >= 0 && verb < smVariables ? script_manager_vars[verb / 2] : 0);
        return true;
    case 0x8206000Au:                           /* SetEnvirons(verb: INTEGER; param: LONGINT): OSErr */
        v = pop_l();
        verb = pop_w();
        if (verb == smFontForce || verb == smIntlForce) script_manager_vars[verb / 2] = v;
        ret_w(0);
        return true;
    case 0x8404000Cu:                           /* GetScript(script, verb: INTEGER): LONGINT */
        verb = pop_w();
        ret_l(script_variable(pop_w(), verb));
        return true;
    case 0x8208000Eu:                           /* SetScript(script, verb: INTEGER; param: LONGINT): OSErr */
        pop_l();
        pop_l();
        ret_w(0);
        return true;
    case 0x82060010u:                           /* CharByte(textBuf: Ptr; textOffset: INTEGER): INTEGER */
        pop_w();
        pop_l();
        ret_w(0);                               /* smSingleByte */
        return true;
    }
    return false;
}

static void t_TextDispatch(uint32_t op) {
    (void)op;
    uint32_t sel = pop_l();
    if (script_manager_dispatch(sel)) return;
    if (sel == 0x820CFFECu) scriptutil_string_to_format_rec();
    else if (sel == 0x8210FFE8u) scriptutil_extended_to_string();
    else if (sel == 0x821CFFFEu) scriptutil_styled_line_break();
    else if (sel == 0x84080028u) {                              /* VisibleLength(textPtr, textLen) */
        int n = (int)pop_l();
        uint32_t text = pop_l();
        ret_l((uint32_t)text_visible_length(text, n));
    } else if (sel == 0x8008001Eu) {                            /* DrawJust(textPtr, textLength, slop) */
        int slop = pop_w(), n = pop_w();
        text_draw_justified(pop_l(), n, slop);
    } else rt_fatal("unimplemented ScriptUtil selector %08X", sel);
}

static void t_AliasDispatch(uint32_t op) {
    (void)op;
    if ((D(0) & 0xFFFF) == 0) {   /* FindFolder */
        uint32_t dirid = pop_l(), vrefout = pop_l();
        pop_uw();      /* createFolder */
        pop_l();       /* folderType */
        pop_w();       /* vRefNum */
        if (vrefout) WR16(vrefout, 0xFFFF);
        if (dirid) WR32(dirid, 2);
        ret_w(noErr);
        D(0) = 0;
        return;
    }
    rt_fatal("AliasDispatch selector %04X not implemented", D(0) & 0xFFFF);
}


#define D_ITEMS 156
static uint32_t mono_item_at(uint32_t d, int item) {
    uint32_t q = deref(RD32(d + D_ITEMS)) + 2;
    for (int i = 1; i < item; i++) {
        int len = RD8(q + 13);
        q += 14 + len + (len & 1);
    }
    return q;
}
static void t_FindDialogItem(uint32_t op) {
    (void)op;
    Point p = pt_from_l(pop_l());
    uint32_t d = pop_l();
    int count = (int16_t)RD16(deref(RD32(d + D_ITEMS))) + 1;
    int found = 0;
    for (int i = 1; i <= count; i++) {
        Rect r = rd_rect(mono_item_at(d, i) + 4);
        if (pt_in_rect(p, r)) { found = i - 1; break; }
    }
    ret_w((uint16_t)found);
}
#define TE_VIEW 8
extern void t_TENew(uint32_t op);
static void t_TEStylNew(uint32_t op) { t_TENew(op); }

#define Q_HEAD 2
#define Q_TAIL 6
#define Q_ERR 0xFFFFFFFFu
static void t_Enqueue(uint32_t op) {
    (void)op;
    uint32_t element = A(0), queue = A(1), tail = RD32(queue + Q_TAIL);
    WR32(element, 0);
    WR32(tail ? tail : queue + Q_HEAD, element);
    WR32(queue + Q_TAIL, element);
    D(0) = 0;
}
static void t_Dequeue(uint32_t op) {
    (void)op;
    uint32_t element = A(0), queue = A(1), previous = 0;
    uint32_t at = RD32(queue + Q_HEAD);
    while (at && at != element) {
        previous = at;
        at = RD32(at);
    }
    if (!at) {
        D(0) = Q_ERR;
        return;
    }
    WR32(previous ? previous : queue + Q_HEAD, RD32(element));
    if (RD32(queue + Q_TAIL) == element) WR32(queue + Q_TAIL, previous);
    D(0) = 0;
}

static void t_InfoScrap(uint32_t op) { (void)op; ret_l(0x960); }
static void t_UnloadScrap(uint32_t op) { (void)op; }

static void t_Pack1(uint32_t op) {
    (void)op;
    uint16_t sel = pop_uw();
    rt_fatal("Pack1 selector %04X not implemented", sel);
}

static void t_Pack2(uint32_t op) {
    (void)op;
    uint16_t sel = pop_uw();
    if (rt_trace_traps) rt_log("Pack2 selector %04X", sel);
    switch (sel) {
    case 0x0002: /* DILoad */
    case 0x0004: /* DIUnload */
        break;
    case 0x0000: /* DIBadMount(Point pt, LONGINT evtmess) -> INTEGER */
        pop_l();
        pop_l();
        ret_w((uint16_t)-1);
        break;
    case 0x0006: /* DIFormat(INTEGER dn) -> OSErr */
    case 0x0008: /* DIVerify(INTEGER dn) -> OSErr */
        pop_w();
        ret_w(0);
        break;
    case 0x000A: /* DIZero(INTEGER dn, StringPtr vname) -> OSErr */
        pop_l();
        pop_w();
        ret_w(0);
        break;
    default:
        rt_fatal("Pack2 selector %04X not implemented", sel);
    }
}

static void t_Pack5(uint32_t op) {
    (void)op;
    uint16_t sel = pop_uw();
    rt_fatal("Pack5 selector %04X not implemented", sel);
}

static void t_Pack6(uint32_t op) {
    (void)op;
    uint16_t sel = pop_uw();
    if (sel == 0x0002 || sel == 0x000E || sel == 0x0010) D(0) = 0;
    else if (sel == 0x0006) A(0) = 0;
    else D(0) = 0;
}

static void t_Pack7(uint32_t op) {
    (void)op;
    uint16_t sel = pop_uw();
    if (sel == 0) {
        char buf[32];
        snprintf(buf, sizeof buf, "%ld", (long)(int32_t)D(0));
        c_to_pstr(buf, A(0));
    } else if (sel == 1) {
        uint32_t p = A(0);
        int n = RD8(p), v = 0, sign = 1, i = 0;
        if (n && RD8(p + 1) == '-') { sign = -1; i = 1; }
        for (; i < n; i++) {
            int c = RD8(p + 1 + i);
            if (c < '0' || c > '9') break;
            v = v * 10 + c - '0';
        }
        D(0) = (uint32_t)(int32_t)(v * sign);
    }
}

static void t_PopUpMenuSelect(uint32_t op) {
    (void)op;
    int16_t item = pop_w();
    int16_t left = pop_w(), top = pop_w();
    uint32_t menu = pop_l();
    if (!menu || !deref(menu)) {
        ret_l(0);
        return;
    }
    int16_t id = (int16_t)RD16(deref(menu));
    int chosen = menu_popup_select_at(menu, top, left, item);
    if (chosen <= 0) {
        ret_l(0);
        return;
    }
    ret_l(((uint32_t)(uint16_t)id << 16) | (uint32_t)(uint16_t)chosen);
}

void t_SetItemCmd(uint32_t op) {
    (void)op;
    int key = pop_char();
    int16_t item = pop_w();
    uint32_t menu = pop_l();
    uint32_t mp = deref(menu);
    uint32_t p = mp + 14;
    p += RD8(p) + 1;
    for (int i = 1; RD8(p); i++) {
        if (i == item) {
            WR8(p + RD8(p) + 2, (uint32_t)key);
            break;
        }
        p += RD8(p) + 1 + 4;
    }
}

void extras_register(void) {
    TB(0xA040, t_ResrvMem);
    TB(0xA05D, t_SwapMMUMode);
    TB(0xA098, t_HWPriv);
    TB(0xA085, t_IdleState);
    TB(0xA854, t_FontDispatch);
    TB(0xA88F, t_OSDispatch);
    TB(0xA03C, t_CmpString);
    TB(0xA090, t_SysEnvirons);
    TB(0xA1AD, t_Gestalt);
    TB(0xA818, t_FixATan2);
    TB(0xA83F, t_Long2Fix);
    TB(0xA840, t_Fix2Long);
    TB(0xA841, t_Fix2Frac);
    TB(0xA842, t_Frac2Fix);
    TB(0xA843, t_Fix2X);
    TB(0xA844, t_X2Fix);
    TB(0xA845, t_Frac2X);
    TB(0xA846, t_X2Frac);
    TB(0xA847, t_FracCos);
    TB(0xA848, t_FracSin);
    TB(0xA849, t_FracSqrt);
    TB(0xA84A, t_FracMul);
    TB(0xA84B, t_FracDiv);
    TB(0xA84D, t_FixDiv);
    TB(0xA868, t_FixMul);
    TB(0xA869, t_FixRatio);
    TB(0xA86A, t_HiWord);
    TB(0xA86B, t_LoWord);
    TB(0xA86C, t_FixRound);
    TB(0xA877, t_MovePortTo);
    TB(0xA8CF, t_PackBits);
    TB(0xA8D0, t_UnpackBits);
    TB(0xA8B5, t_TextDispatch);
    TB(0xA984, t_FindDialogItem);
    TB(0xA83E, t_TEStylNew);
    TB(0xA96E, t_Dequeue);
    TB(0xA96F, t_Enqueue);
    TB(0xA9F9, t_InfoScrap);
    TB(0xA9FA, t_UnloadScrap);
    TB(0xA9E8, t_Pack1);
    TB(0xA9E9, t_Pack2);
    TB(0xA9EC, t_Pack5);
    TB(0xA9ED, t_Pack6);
    TB(0xA9EE, t_Pack7);
    TB(0xA80B, t_PopUpMenuSelect);
    TB(0xA84F, t_SetItemCmd);
    TB(0xA823, t_AliasDispatch);
    (void)no_stack_result;
}
