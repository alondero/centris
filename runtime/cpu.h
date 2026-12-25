/* 68k CPU state, big-endian memory access and condition-code helpers used by
 * the statically recompiled code. */
#pragma once
#include <stdint.h>
#include "layout.h"

typedef struct CPU {
    uint32_t d[8];
    uint32_t a[8];
    uint32_t pc;
    uint32_t x, n, z, v, c;
    long double fp[8];
    uint32_t fpcr, fpsr, fpiar;
    uint32_t fp_n, fp_z, fp_i, fp_nan;
} CPU;

extern CPU cpu;
extern uint8_t *mem;

#define D(n) cpu.d[n]
#define A(n) cpu.a[n]
/* 68k programs run on a 24-bit Macintosh, whose pointers may carry flags in the high byte. While one
 * has switched to 32-bit addressing (SwapMMUMode) it also reaches the pixels past 16 MB. */
#define ADDR_MASK_24 0x00FFFFFFu
#define ADDR_MASK_32 0x03FFFFFFu
#if RT_CPU_PPC
#define ADDR_MASK ADDR_MASK_24
#else
extern uint32_t rt_addr_mask;
#define ADDR_MASK rt_addr_mask
#endif

static inline uint32_t RD8(uint32_t a) { return mem[a & ADDR_MASK]; }
static inline uint32_t RD16(uint32_t a) {
    a &= ADDR_MASK;
    return ((uint32_t)mem[a] << 8) | mem[a + 1];
}
static inline uint32_t RD32(uint32_t a) {
    a &= ADDR_MASK;
    return ((uint32_t)mem[a] << 24) | ((uint32_t)mem[a + 1] << 16) | ((uint32_t)mem[a + 2] << 8) | mem[a + 3];
}
static inline void WR8(uint32_t a, uint32_t v) { mem[a & ADDR_MASK] = (uint8_t)v; }
static inline void WR16(uint32_t a, uint32_t v) {
    a &= ADDR_MASK;
    mem[a] = (uint8_t)(v >> 8);
    mem[a + 1] = (uint8_t)v;
}
static inline void WR32(uint32_t a, uint32_t v) {
    a &= ADDR_MASK;
    mem[a] = (uint8_t)(v >> 24);
    mem[a + 1] = (uint8_t)(v >> 16);
    mem[a + 2] = (uint8_t)(v >> 8);
    mem[a + 3] = (uint8_t)v;
}

/* Pixel access: like the above, but also reaching window pixels past the 24-bit space. */
static inline uint32_t PX_RD8(uint32_t a) { return a < LAYOUT_PIXELS_END ? mem[a] : 0; }
static inline uint32_t PX_RD16(uint32_t a) { return a < LAYOUT_PIXELS_END ? ((uint32_t)mem[a] << 8) | mem[a + 1] : 0; }
static inline uint32_t PX_RD32(uint32_t a) {
    if (a >= LAYOUT_PIXELS_END) return 0;
    return ((uint32_t)mem[a] << 24) | ((uint32_t)mem[a + 1] << 16) | ((uint32_t)mem[a + 2] << 8) | mem[a + 3];
}
static inline void PX_WR8(uint32_t a, uint32_t v) { if (a < LAYOUT_PIXELS_END) mem[a] = (uint8_t)v; }
static inline void PX_WR16(uint32_t a, uint32_t v) {
    if (a >= LAYOUT_PIXELS_END) return;
    mem[a] = (uint8_t)(v >> 8);
    mem[a + 1] = (uint8_t)v;
}
static inline void PX_WR32(uint32_t a, uint32_t v) {
    if (a >= LAYOUT_PIXELS_END) return;
    mem[a] = (uint8_t)(v >> 24);
    mem[a + 1] = (uint8_t)(v >> 16);
    mem[a + 2] = (uint8_t)(v >> 8);
    mem[a + 3] = (uint8_t)v;
}

#define SX8(v) ((uint32_t)(int32_t)(int8_t)(v))
#define SX16(v) ((uint32_t)(int32_t)(int16_t)(v))

static inline void SETD8(int n, uint32_t v) { cpu.d[n] = (cpu.d[n] & 0xFFFFFF00u) | (v & 0xFFu); }
static inline void SETD16(int n, uint32_t v) { cpu.d[n] = (cpu.d[n] & 0xFFFF0000u) | (v & 0xFFFFu); }

static inline void PUSH16(uint32_t v) { cpu.a[7] -= 2; WR16(cpu.a[7], v); }
static inline void PUSH32(uint32_t v) { cpu.a[7] -= 4; WR32(cpu.a[7], v); }
static inline uint32_t POP16(void) { uint32_t v = RD16(cpu.a[7]); cpu.a[7] += 2; return v; }
static inline uint32_t POP32(void) { uint32_t v = RD32(cpu.a[7]); cpu.a[7] += 4; return v; }


static inline uint32_t bf_width32(uint32_t width) {
    width &= 31;
    return width ? width : 32;
}
static inline uint32_t bf_extu32(uint32_t v, uint32_t off, uint32_t width) {
    uint32_t r = 0;
    width = bf_width32(width);
    for (uint32_t i = 0; i < width; i++)
        r = (r << 1) | ((v >> (31 - ((off + i) & 31))) & 1);
    return r;
}
static inline uint32_t bf_lowbits32(uint32_t v, uint32_t width) {
    width = bf_width32(width);
    return width == 32 ? v : (v & ((1u << width) - 1u));
}
static inline uint32_t bf_insert32(uint32_t v, uint32_t off, uint32_t width, uint32_t insert) {
    width = bf_width32(width);
    insert = bf_lowbits32(insert, width);
    for (uint32_t i = 0; i < width; i++) {
        uint32_t pos = (off + i) & 31;
        uint32_t mask = 1u << (31 - pos);
        if ((insert >> (width - 1 - i)) & 1) v |= mask;
        else v &= ~mask;
    }
    return v;
}
static inline uint32_t bf_sx32(uint32_t field, uint32_t width) {
    width = bf_width32(width);
    if (width == 32) return field;
    uint32_t sign = 1u << (width - 1);
    return (field ^ sign) - sign;
}
static inline uint32_t bf_ffo32(uint32_t field, uint32_t width) {
    width = bf_width32(width);
    for (uint32_t i = 0; i < width; i++)
        if (field & (1u << (width - 1 - i))) return i;
    return width;
}
static inline uint32_t bf_mem_read(uint32_t base, int32_t off, uint32_t width) {
    int32_t byteoff = off / 8;
    int32_t bit = off % 8;
    uint32_t r = 0;
    if (bit < 0) {
        bit += 8;
        byteoff--;
    }
    width = bf_width32(width);
    for (uint32_t i = 0; i < width; i++) {
        uint32_t pos = (uint32_t)bit + i;
        uint32_t addr = base + (uint32_t)byteoff + (pos >> 3);
        r = (r << 1) | ((RD8(addr) >> (7 - (pos & 7))) & 1);
    }
    return r;
}
static inline void bf_mem_write(uint32_t base, int32_t off, uint32_t width, uint32_t v) {
    int32_t byteoff = off / 8;
    int32_t bit = off % 8;
    if (bit < 0) {
        bit += 8;
        byteoff--;
    }
    width = bf_width32(width);
    v = bf_lowbits32(v, width);
    for (uint32_t i = 0; i < width; i++) {
        uint32_t pos = (uint32_t)bit + i;
        uint32_t addr = base + (uint32_t)byteoff + (pos >> 3);
        uint32_t mask = 1u << (7 - (pos & 7));
        if ((v >> (width - 1 - i)) & 1) WR8(addr, RD8(addr) | mask);
        else WR8(addr, RD8(addr) & ~mask);
    }
}

static inline uint32_t bcd_pack(uint32_t v, uint32_t adj) {
    v = (v + adj) & 0xffff;
    return ((v >> 4) & 0xF0) | (v & 0xF);
}

static inline uint32_t bcd_unpk(uint32_t v, uint32_t adj) {
    v = (((v & 0xFF) << 4) & 0xF00) | (v & 0xF);
    return (v + adj) & 0xffff;
}

static inline uint32_t bcd_add8(uint32_t src, uint32_t dst) {
    uint32_t res = (src & 0xF) + (dst & 0xF) + cpu.x;
    uint32_t vstart = ~res;
    if (res > 9) res += 6;
    res += (src & 0xF0) + (dst & 0xF0);
    cpu.x = cpu.c = res > 0x99;
    if (cpu.c) res -= 0xa0;
    res &= 0xFF;
    cpu.n = !!(res & 0x80);
    if (res) cpu.z = 0;
    cpu.v = !!(vstart & res & 0x80);
    return res;
}

static inline uint32_t bcd_sub8(uint32_t src, uint32_t dst) {
    uint32_t res = (dst & 0xF) - (src & 0xF) - cpu.x;
    uint32_t vstart = ~res;
    if (res > 9) res -= 6;
    res += (dst & 0xF0) - (src & 0xF0);
    cpu.x = cpu.c = res > 0x99;
    if (cpu.c) res += 0xa0;
    res &= 0xFF;
    cpu.n = !!(res & 0x80);
    if (res) cpu.z = 0;
    cpu.v = !!(vstart & res & 0x80);
    return res;
}

static inline uint32_t bcd_neg8(uint32_t dst) {
    uint32_t original = dst & 0xFF;
    uint32_t res = (0x9a - original - cpu.x) & 0xFF;
    if (res != 0x9a) {
        uint32_t vstart = ~res;
        if ((res & 0xF) == 0xa) res = (res & 0xF0) + 0x10;
        res &= 0xFF;
        if (res) cpu.z = 0;
        cpu.c = cpu.x = 1;
        cpu.v = !!(vstart & res & 0x80);
        cpu.n = !!(res & 0x80);
        return res;
    }
    cpu.v = cpu.c = cpu.x = 0;
    cpu.n = !!(res & 0x80);
    return original;
}

/* condition codes */
#define CC_HI (!cpu.c && !cpu.z)
#define CC_LS (cpu.c || cpu.z)
#define CC_CC (!cpu.c)
#define CC_CS (cpu.c)
#define CC_NE (!cpu.z)
#define CC_EQ (cpu.z)
#define CC_VC (!cpu.v)
#define CC_VS (cpu.v)
#define CC_PL (!cpu.n)
#define CC_MI (cpu.n)
#define CC_GE (cpu.n == cpu.v)
#define CC_LT (cpu.n != cpu.v)
#define CC_GT (!cpu.z && cpu.n == cpu.v)
#define CC_LE (cpu.z || cpu.n != cpu.v)

static inline uint32_t get_ccr(void) {
    return (cpu.x << 4) | (cpu.n << 3) | (cpu.z << 2) | (cpu.v << 1) | cpu.c;
}
static inline void set_ccr(uint32_t v) {
    cpu.x = (v >> 4) & 1; cpu.n = (v >> 3) & 1; cpu.z = (v >> 2) & 1; cpu.v = (v >> 1) & 1; cpu.c = v & 1;
}
static inline uint32_t get_sr(void) { return 0x2000u | get_ccr(); }
static inline void set_sr(uint32_t v) { set_ccr(v); }

#define DEF_ALU(N, MASK, MSB)                                                                     \
static inline void log##N(uint32_t r) {                                                           \
    r &= MASK; cpu.n = (r & MSB) != 0; cpu.z = r == 0; cpu.v = 0; cpu.c = 0;                      \
}                                                                                                 \
static inline uint32_t add##N(uint32_t s, uint32_t d) {                                          \
    s &= MASK; d &= MASK; uint32_t r = (d + s) & MASK;                                            \
    cpu.n = (r & MSB) != 0; cpu.z = r == 0;                                                       \
    cpu.v = (((s ^ r) & (d ^ r)) & MSB) != 0;                                                     \
    cpu.c = (((s & d) | (~r & (s | d))) & MSB) != 0; cpu.x = cpu.c; return r;                     \
}                                                                                                 \
static inline uint32_t sub##N(uint32_t s, uint32_t d) {                                          \
    s &= MASK; d &= MASK; uint32_t r = (d - s) & MASK;                                            \
    cpu.n = (r & MSB) != 0; cpu.z = r == 0;                                                       \
    cpu.v = (((s ^ d) & (r ^ d)) & MSB) != 0;                                                     \
    cpu.c = (((s & ~d) | (r & ~d) | (s & r)) & MSB) != 0; cpu.x = cpu.c; return r;                \
}                                                                                                 \
static inline void cmp##N(uint32_t s, uint32_t d) {                                              \
    uint32_t x = cpu.x; sub##N(s, d); cpu.x = x;                                                  \
}                                                                                                 \
static inline uint32_t addx##N(uint32_t s, uint32_t d) {                                         \
    s &= MASK; d &= MASK; uint32_t r = (d + s + cpu.x) & MASK;                                    \
    cpu.n = (r & MSB) != 0; if (r) cpu.z = 0;                                                     \
    cpu.v = (((s ^ r) & (d ^ r)) & MSB) != 0;                                                     \
    cpu.c = (((s & d) | (~r & (s | d))) & MSB) != 0; cpu.x = cpu.c; return r;                     \
}                                                                                                 \
static inline uint32_t subx##N(uint32_t s, uint32_t d) {                                         \
    s &= MASK; d &= MASK; uint32_t r = (d - s - cpu.x) & MASK;                                    \
    cpu.n = (r & MSB) != 0; if (r) cpu.z = 0;                                                     \
    cpu.v = (((s ^ d) & (r ^ d)) & MSB) != 0;                                                     \
    cpu.c = (((s & ~d) | (r & ~d) | (s & r)) & MSB) != 0; cpu.x = cpu.c; return r;                \
}                                                                                                 \
static inline uint32_t neg##N(uint32_t d) { return sub##N(d, 0); }                               \
static inline uint32_t negx##N(uint32_t d) { return subx##N(d, 0); }                             \
static inline uint32_t asl##N(uint32_t d, uint32_t cnt) {                                         \
    uint32_t r = d & MASK; int v = 0; cpu.c = 0;                                                  \
    for (uint32_t i = 0; i < cnt; i++) {                                                          \
        uint32_t m = r & MSB; cpu.c = m != 0; r = (r << 1) & MASK;                                \
        if ((r & MSB) != m) v = 1;                                                                \
    }                                                                                             \
    if (cnt) cpu.x = cpu.c;                                                                       \
    cpu.v = v; cpu.n = (r & MSB) != 0; cpu.z = r == 0; return r;                                  \
}                                                                                                 \
static inline uint32_t asr##N(uint32_t d, uint32_t cnt) {                                         \
    uint32_t r = d & MASK; cpu.c = 0;                                                             \
    for (uint32_t i = 0; i < cnt; i++) { cpu.c = r & 1; r = (r >> 1) | (r & MSB); }              \
    if (cnt) cpu.x = cpu.c;                                                                       \
    cpu.v = 0; cpu.n = (r & MSB) != 0; cpu.z = r == 0; return r;                                  \
}                                                                                                 \
static inline uint32_t lsl##N(uint32_t d, uint32_t cnt) {                                         \
    uint32_t r = d & MASK; cpu.c = 0;                                                             \
    for (uint32_t i = 0; i < cnt; i++) { cpu.c = (r & MSB) != 0; r = (r << 1) & MASK; }          \
    if (cnt) cpu.x = cpu.c;                                                                       \
    cpu.v = 0; cpu.n = (r & MSB) != 0; cpu.z = r == 0; return r;                                  \
}                                                                                                 \
static inline uint32_t lsr##N(uint32_t d, uint32_t cnt) {                                         \
    uint32_t r = d & MASK; cpu.c = 0;                                                             \
    for (uint32_t i = 0; i < cnt; i++) { cpu.c = r & 1; r >>= 1; }                                \
    if (cnt) cpu.x = cpu.c;                                                                       \
    cpu.v = 0; cpu.n = (r & MSB) != 0; cpu.z = r == 0; return r;                                  \
}                                                                                                 \
static inline uint32_t rol##N(uint32_t d, uint32_t cnt) {                                         \
    uint32_t r = d & MASK; cpu.c = 0;                                                             \
    for (uint32_t i = 0; i < cnt; i++) {                                                          \
        uint32_t m = (r & MSB) != 0; r = ((r << 1) | m) & MASK; cpu.c = m;                        \
    }                                                                                             \
    cpu.v = 0; cpu.n = (r & MSB) != 0; cpu.z = r == 0; return r;                                  \
}                                                                                                 \
static inline uint32_t ror##N(uint32_t d, uint32_t cnt) {                                         \
    uint32_t r = d & MASK; cpu.c = 0;                                                             \
    for (uint32_t i = 0; i < cnt; i++) {                                                          \
        uint32_t m = r & 1; r = (r >> 1) | (m ? MSB : 0); cpu.c = m;                              \
    }                                                                                             \
    cpu.v = 0; cpu.n = (r & MSB) != 0; cpu.z = r == 0; return r;                                  \
}                                                                                                 \
static inline uint32_t roxl##N(uint32_t d, uint32_t cnt) {                                        \
    uint32_t r = d & MASK;                                                                        \
    for (uint32_t i = 0; i < cnt; i++) {                                                          \
        uint32_t m = (r & MSB) != 0; r = ((r << 1) | cpu.x) & MASK; cpu.x = m;                    \
    }                                                                                             \
    cpu.c = cpu.x; cpu.v = 0; cpu.n = (r & MSB) != 0; cpu.z = r == 0; return r;                   \
}                                                                                                 \
static inline uint32_t roxr##N(uint32_t d, uint32_t cnt) {                                        \
    uint32_t r = d & MASK;                                                                        \
    for (uint32_t i = 0; i < cnt; i++) {                                                          \
        uint32_t m = r & 1; r = (r >> 1) | (cpu.x ? MSB : 0); cpu.x = m;                          \
    }                                                                                             \
    cpu.c = cpu.x; cpu.v = 0; cpu.n = (r & MSB) != 0; cpu.z = r == 0; return r;                   \
}

DEF_ALU(8, 0xFFu, 0x80u)
DEF_ALU(16, 0xFFFFu, 0x8000u)
DEF_ALU(32, 0xFFFFFFFFu, 0x80000000u)

static inline uint32_t mulu16(uint32_t s, uint32_t d) {
    uint32_t r = (s & 0xFFFFu) * (d & 0xFFFFu);
    log32(r);
    return r;
}
static inline uint32_t muls16(uint32_t s, uint32_t d) {
    uint32_t r = (uint32_t)((int32_t)(int16_t)s * (int32_t)(int16_t)d);
    log32(r);
    return r;
}

void rt_fatal_at(uint32_t pc, const char *msg);
/* 68020 DIVx.L and MULx.L. The extension word names the quotient or low register (bits 14-12) and the
 * remainder or high register (bits 2-0); bit 11 is set for signed, bit 10 for a 64-bit dividend or
 * product. On overflow the registers keep their values. */
static inline void div_long(uint32_t pc, uint32_t ext, uint32_t s) {
    int q = (int)(ext >> 12 & 7), r = (int)(ext & 7);
    if (!s) rt_fatal_at(pc, "division by zero");
    uint32_t quot, rem;
    int fits;
    uint64_t wide = (uint64_t)D(r) << 32 | D(q);
    if (ext & 0x800) {
        int64_t a = ext & 0x400 ? (int64_t)wide : (int32_t)D(q);
        int32_t b = (int32_t)s;
        if (b == -1) {
            fits = a > INT32_MIN && a <= (int64_t)INT32_MAX + 1;
            quot = (uint32_t)-(uint64_t)a;
            rem = 0;
        } else {
            int64_t v = a / b;
            fits = v == (int32_t)v;
            quot = (uint32_t)v;
            rem = (uint32_t)(a % b);
        }
    } else {
        uint64_t a = ext & 0x400 ? wide : D(q), v = a / s;
        fits = v <= 0xFFFFFFFFu;
        quot = (uint32_t)v;
        rem = (uint32_t)(a % s);
    }
    cpu.c = 0;
    cpu.v = !fits;
    if (!fits) return;
    D(r) = rem;
    D(q) = quot;
    cpu.n = quot >> 31;
    cpu.z = quot == 0;
}
static inline void mul_long(uint32_t ext, uint32_t s) {
    int l = (int)(ext >> 12 & 7), h = (int)(ext & 7), is_signed = (ext & 0x800) != 0;
    uint64_t m = is_signed ? (uint64_t)((int64_t)(int32_t)D(l) * (int32_t)s) : (uint64_t)D(l) * s;
    if (ext & 0x400) {
        D(h) = (uint32_t)(m >> 32);
        D(l) = (uint32_t)m;
        cpu.n = (int)(m >> 63);
        cpu.z = m == 0;
        cpu.v = 0;
    } else {
        D(l) = (uint32_t)m;
        cpu.n = D(l) >> 31;
        cpu.z = D(l) == 0;
        cpu.v = is_signed ? (int64_t)m != (int32_t)m : m > 0xFFFFFFFFu;
    }
    cpu.c = 0;
}

static inline uint32_t divu16(uint32_t s, uint32_t d, uint32_t pc) {
    s &= 0xFFFFu;
    if (!s) rt_fatal_at(pc, "divide by zero");
    uint32_t q = d / s, r = d % s;
    if (q > 0xFFFFu) { cpu.v = 1; cpu.n = 1; cpu.c = 0; return d; }
    cpu.v = 0; cpu.c = 0; cpu.n = (q & 0x8000u) != 0; cpu.z = q == 0;
    return (r << 16) | q;
}
static inline uint32_t divs16(uint32_t s, uint32_t d, uint32_t pc) {
    int32_t sv = (int16_t)s, dv = (int32_t)d;
    if (!sv) rt_fatal_at(pc, "divide by zero");
    if (dv == INT32_MIN && sv == -1) { cpu.v = 1; cpu.n = 1; cpu.c = 0; return d; }
    int32_t q = dv / sv, r = dv % sv;
    if (q > 32767 || q < -32768) { cpu.v = 1; cpu.n = 1; cpu.c = 0; return d; }
    cpu.v = 0; cpu.c = 0; cpu.n = (q & 0x8000) != 0; cpu.z = (q & 0xFFFF) == 0;
    return ((uint32_t)(r & 0xFFFF) << 16) | ((uint32_t)q & 0xFFFFu);
}

void rt_fpu_reset(void);
void rt_fpu_put(int reg, long double v);
void rt_fpu_put_forced(int reg, long double v);
long double rt_fpu_op(uint32_t op, long double src, long double dst);
void rt_fpu_compare(long double dst, long double src);
void rt_fpu_test(long double v);
void rt_fpu_sincos(long double src, int dst, int cosrc);
int rt_fpu_cond(int cond);
long double rt_fpu_rom(uint32_t off);
long double rt_fpu_reg_value(int fmt, uint32_t v);
long double rt_fpu_load(int fmt, uint32_t addr);
uint32_t rt_fpu_reg_store_value(int fmt, long double v);
int rt_fpu_kfactor(uint32_t v);
uint32_t rt_fpu_ctl_value(uint32_t mask);
void rt_fpu_ctl_write(uint32_t mask, uint32_t v);
void rt_fpu_ctl_imm(uint32_t mask, uint32_t v0, uint32_t v1, uint32_t v2);
void rt_fpu_store(int fmt, uint32_t addr, long double v, int kfactor);
long double rt_fpu_imm(int fmt, uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3, uint32_t w4, uint32_t w5);
uint32_t rt_fpu_movem_ctl(uint32_t addr, uint32_t mask, int store, int adjust);
uint32_t rt_fpu_movem_data(uint32_t addr, uint32_t mask, int store, int postorder, int adjust);
uint32_t rt_fpu_save(uint32_t addr);
uint32_t rt_fpu_restore(uint32_t addr);

/* control transfer & traps provided by the runtime */
void rt_call(uint32_t addr);
void rt_tail_jump(uint32_t addr);

/* Loop back-edges poll for "interrupt" work: the tick counter, sound completion
 * callbacks and window messages, which a real Mac delivers asynchronously. */
extern int rt_poll_counter;
extern int rt_poll_suspend_depth;
extern uint32_t rt_poll_pc;
extern uint32_t rt_module_base;     /* load address of the code module being entered */
void rt_poll(void);
#define POLL(pc) do { if (!rt_poll_suspend_depth && --rt_poll_counter < 0) { rt_poll_pc = (pc); rt_poll(); } } while (0)
void TRAP(uint32_t op);
