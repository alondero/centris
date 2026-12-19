#include <math.h>
#include <stdint.h>
#include <string.h>
#include "cpu.h"

static float f32bits(uint32_t v) {
    union { uint32_t u; float f; } x;
    x.u = v;
    return x.f;
}

static uint32_t f32bitsout(float v) {
    union { uint32_t u; float f; } x;
    x.f = v;
    return x.u;
}

static double f64bits(uint64_t v) {
    union { uint64_t u; double d; } x;
    x.u = v;
    return x.d;
}

static uint64_t f64bitsout(double v) {
    union { uint64_t u; double d; } x;
    x.d = v;
    return x.u;
}

static void rdbytes(uint32_t addr, uint8_t *out, int n) {
    for (int i = 0; i < n; i++) out[i] = (uint8_t)RD8(addr + (uint32_t)i);
}

static void wrbytes(uint32_t addr, const uint8_t *in, int n) {
    for (int i = 0; i < n; i++) WR8(addr + (uint32_t)i, in[i]);
}

static uint32_t be32(const uint8_t *b) {
    return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3];
}

static void putbe32(uint8_t *b, uint32_t v) {
    b[0] = (uint8_t)(v >> 24);
    b[1] = (uint8_t)(v >> 16);
    b[2] = (uint8_t)(v >> 8);
    b[3] = (uint8_t)v;
}

static long double x80_from_bytes(const uint8_t *b) {
    uint32_t se = ((uint32_t)b[0] << 8) | b[1];
    uint64_t mant = 0;
    for (int i = 4; i < 12; i++) mant = (mant << 8) | b[i];
    int sign = se & 0x8000;
    int exp = se & 0x7FFF;
    if (exp == 0x7FFF) {
        if ((mant << 1) == 0) return sign ? -INFINITY : INFINITY;
        return NAN;
    }
    if (!mant) return sign ? -0.0L : 0.0L;
    int unbiased = exp ? exp - 16383 : -16382;
    long double v = ldexpl((long double)mant, unbiased - 63);
    return sign ? -v : v;
}

static void x80_to_bytes(uint8_t *b, long double v) {
    memset(b, 0, 12);
    int sign = signbit(v) != 0;
    if (isnan(v)) {
        b[0] = (uint8_t)(sign ? 0xFF : 0x7F);
        b[1] = 0xFF;
        b[4] = 0xC0;
        return;
    }
    if (isinf(v)) {
        b[0] = (uint8_t)(sign ? 0xFF : 0x7F);
        b[1] = 0xFF;
        b[4] = 0x80;
        return;
    }
    if (v == 0) {
        b[0] = (uint8_t)(sign ? 0x80 : 0);
        return;
    }
    int e;
    long double f = frexpl(fabsl(v), &e);
    int unbiased = e - 1;
    int biased = unbiased + 16383;
    uint64_t mant;
    if (biased <= 0) {
        mant = (uint64_t)ldexpl(f, 64 + biased - 1);
        biased = 0;
    } else {
        if (biased > 0x7FFE) biased = 0x7FFE;
        mant = (uint64_t)ldexpl(f, 64);
    }
    uint32_t se = (uint32_t)(sign ? 0x8000 : 0) | (uint32_t)biased;
    b[0] = (uint8_t)(se >> 8);
    b[1] = (uint8_t)se;
    for (int i = 11; i >= 4; i--) {
        b[i] = (uint8_t)mant;
        mant >>= 8;
    }
}

static long double packed_from_bytes(const uint8_t *b) {
    uint32_t w0 = be32(b), w1 = be32(b + 4), w2 = be32(b + 8);
    int sm = (w0 >> 31) & 1, se = (w0 >> 30) & 1;
    if (((w0 >> 16) & 0x7FFF) == 0x7FFF) {
        uint64_t mant = ((uint64_t)w1 << 32) | w2;
        if (!mant) return sm ? -INFINITY : INFINITY;
        return NAN;
    }
    int exp = (int)(((w0 >> 24) & 0xF) * 100 + ((w0 >> 20) & 0xF) * 10 + ((w0 >> 16) & 0xF));
    if (se) exp = -exp;
    uint64_t m = w0 & 0xF;
    for (int shift = 28; shift >= 0; shift -= 4) m = m * 10 + ((w1 >> shift) & 0xF);
    for (int shift = 28; shift >= 0; shift -= 4) m = m * 10 + ((w2 >> shift) & 0xF);
    if (!m) return sm ? -0.0L : 0.0L;
    long double v = (long double)m * powl(10.0L, (long double)(exp - 16));
    return sm ? -v : v;
}

static uint64_t pow10_u64(int n) {
    uint64_t v = 1;
    for (int i = 0; i < n; i++) v *= 10;
    return v;
}

static long double round_magnitude(long double v, int negative) {
    switch ((cpu.fpcr >> 4) & 3) {
    case 1: return truncl(v);
    case 2: return negative ? ceill(v) : floorl(v);
    case 3: return negative ? floorl(v) : ceill(v);
    default: return rintl(v);
    }
}

static int digits_u64(uint64_t v) {
    int n = 1;
    while (v >= 10) {
        v /= 10;
        n++;
    }
    return n;
}

static void packed_to_bytes(uint8_t *b, long double v, int kfactor) {
    memset(b, 0, 12);
    int sm = signbit(v) != 0;
    if (isnan(v)) {
        b[0] = (uint8_t)(sm ? 0xFF : 0x7F);
        b[1] = 0xFF;
        b[4] = 1;
        return;
    }
    if (isinf(v)) {
        b[0] = (uint8_t)(sm ? 0xFF : 0x7F);
        b[1] = 0xFF;
        return;
    }
    if (v == 0) {
        b[0] = (uint8_t)(sm ? 0x80 : 0);
        return;
    }
    if (kfactor > 17) kfactor = 17;

    long double av = fabsl(v);
    int exp = (int)floorl(log10l(av));
    while (av < powl(10.0L, (long double)exp)) exp--;
    while (av >= powl(10.0L, (long double)exp + 1.0L)) exp++;

    uint64_t quot = 0;
    int ndigits = 0;
    for (int tries = 0; tries < 4; tries++) {
        int lsd = kfactor > 0 ? exp - kfactor + 1 : kfactor;
        ndigits = exp - lsd + 1;
        if (ndigits > 17) {
            ndigits = 17;
            lsd = exp - 16;
        }
        long double scaled = av / powl(10.0L, (long double)lsd);
        scaled = round_magnitude(scaled, sm);
        quot = scaled < 18446744073709551615.0L ? (uint64_t)scaled : UINT64_MAX;
        int qdigits = quot ? digits_u64(quot) : 0;
        if (qdigits <= ndigits) break;
        exp += qdigits - ndigits;
    }
    if (!quot) {
        b[0] = (uint8_t)(sm ? 0x80 : 0);
        return;
    }

    uint64_t digits = quot;
    if (ndigits < 17) digits *= pow10_u64(17 - ndigits);
    int negative_exp = 0;
    if (exp < 0) {
        negative_exp = 1;
        exp = -exp;
    }
    if (exp > 999) exp = 999;
    uint8_t digit[17];
    for (int i = 16; i >= 0; i--) {
        digit[i] = (uint8_t)(digits % 10);
        digits /= 10;
    }
    uint32_t w0 = ((uint32_t)sm << 31) | ((uint32_t)negative_exp << 30)
                | ((uint32_t)(exp / 100) << 24) | ((uint32_t)((exp / 10) % 10) << 20)
                | ((uint32_t)(exp % 10) << 16) | digit[0];
    uint32_t w1 = 0, w2 = 0;
    for (int i = 1; i <= 8; i++) w1 |= (uint32_t)digit[i] << ((8 - i) * 4);
    for (int i = 9; i <= 16; i++) w2 |= (uint32_t)digit[i] << ((16 - i) * 4);
    putbe32(b, w0);
    putbe32(b + 4, w1);
    putbe32(b + 8, w2);
}

static long double precision(long double v) {
    switch ((cpu.fpcr >> 6) & 3) {
    case 1: return (long double)(float)v;
    case 2: return (long double)(double)v;
    default: return v;
    }
}

static long double round_integer(long double v) {
    switch ((cpu.fpcr >> 4) & 3) {
    case 1: return truncl(v);
    case 2: return floorl(v);
    case 3: return ceill(v);
    default: return rintl(v);
    }
}

static void fp_flags(long double v) {
    cpu.fp_n = signbit(v) != 0;
    cpu.fp_z = v == 0;
    cpu.fp_i = isinf(v) != 0;
    cpu.fp_nan = isnan(v) != 0;
    cpu.fpsr = (cpu.fpsr & 0xF0FFFFFFu) | (cpu.fp_n << 27) | (cpu.fp_z << 26) | (cpu.fp_i << 25) | (cpu.fp_nan << 24);
}

void rt_fpu_reset(void) {
    for (int i = 0; i < 8; i++) cpu.fp[i] = NAN;
    cpu.fpcr = cpu.fpsr = cpu.fpiar = 0;
    cpu.fp_n = cpu.fp_z = cpu.fp_i = cpu.fp_nan = 0;
}

void rt_fpu_put(int reg, long double v) {
    v = precision(v);
    cpu.fp[reg] = v;
    fp_flags(v);
}

void rt_fpu_put_forced(int reg, long double v) {
    cpu.fp[reg] = v;
    fp_flags(v);
}

static long double rsingle(long double v) { return (long double)(float)v; }
static long double rdouble(long double v) { return (long double)(double)v; }

static void fp_quotient(long double d, long double s, int nearest) {
    long double q = d / s;
    q = nearest ? rintl(q) : truncl(q);
    uint32_t low = isfinite(q) ? (uint32_t)fmodl(fabsl(q), 128.0L) : 0;
    uint32_t bits = low << 16;
    if ((signbit(d) != 0) != (signbit(s) != 0)) bits |= 0x800000u;
    cpu.fpsr = (cpu.fpsr & 0xFF00FFFFu) | bits;
}

long double rt_fpu_op(uint32_t op, long double s, long double d) {
    switch (op) {
    case 0x00: return s;
    case 0x01: return round_integer(s);
    case 0x02: return sinhl(s);
    case 0x03: return truncl(s);
    case 0x04: return sqrtl(s);
    case 0x06: return log1pl(s);
    case 0x08: return expm1l(s);
    case 0x09: return tanhl(s);
    case 0x0A: return atanl(s);
    case 0x0C: return asinl(s);
    case 0x0D: return atanhl(s);
    case 0x0E: return sinl(s);
    case 0x0F: return tanl(s);
    case 0x10: return expl(s);
    case 0x11: return exp2l(s);
    case 0x12: return powl(10.0L, s);
    case 0x14: return logl(s);
    case 0x15: return log10l(s);
    case 0x16: return log2l(s);
    case 0x18: return fabsl(s);
    case 0x19: return coshl(s);
    case 0x1A: return -s;
    case 0x1C: return acosl(s);
    case 0x1D: return cosl(s);
    case 0x1E: return s == 0 ? 0.0L : (long double)ilogbl(s);
    case 0x1F: {
        int e;
        long double f = frexpl(s, &e);
        return s == 0 ? 0.0L : f * 2.0L;
    }
    case 0x20: return d / s;
    case 0x21: fp_quotient(d, s, 0); return fmodl(d, s);
    case 0x22: return d + s;
    case 0x23: return d * s;
    case 0x24: return rsingle((long double)(float)d / (float)s);
    case 0x25: fp_quotient(d, s, 1); return remainderl(d, s);
    case 0x26: return ldexpl(d, (int)s);
    case 0x27: return rsingle((long double)(float)d * (float)s);
    case 0x28: case 0x29: case 0x2A: case 0x2B:
    case 0x2C: case 0x2D: case 0x2E: case 0x2F: return d - s;
    case 0x40: return rsingle(s);
    case 0x41: return rsingle(sqrtl(s));
    case 0x44: return rdouble(s);
    case 0x45: return rdouble(sqrtl(s));
    case 0x58: return rsingle(fabsl(s));
    case 0x5A: return rsingle(-s);
    case 0x5C: return rdouble(fabsl(s));
    case 0x5E: return rdouble(-s);
    case 0x60: return rsingle(d / s);
    case 0x62: return rsingle(d + s);
    case 0x63: return rsingle(d * s);
    case 0x64: return rdouble(d / s);
    case 0x66: return rdouble(d + s);
    case 0x67: return rdouble(d * s);
    case 0x68: return rsingle(d - s);
    case 0x6C: return rdouble(d - s);
    default: return NAN;
    }
}

void rt_fpu_compare(long double dst, long double src) {
    if (isnan(dst) || isnan(src)) {
        cpu.fp_n = cpu.fp_z = cpu.fp_i = 0;
        cpu.fp_nan = 1;
    } else {
        cpu.fp_z = dst == src;
        cpu.fp_n = cpu.fp_z ? signbit(dst) != 0 : dst < src;
        cpu.fp_i = 0;
        cpu.fp_nan = 0;
    }
    cpu.fpsr = (cpu.fpsr & 0xF0FFFFFFu) | (cpu.fp_n << 27) | (cpu.fp_z << 26) | (cpu.fp_i << 25) | (cpu.fp_nan << 24);
}

void rt_fpu_test(long double v) {
    fp_flags(v);
}

void rt_fpu_sincos(long double s, int dst, int cosrc) {
    rt_fpu_put(cosrc, cosl(s));
    rt_fpu_put(dst, sinl(s));
}

int rt_fpu_cond(int cond) {
    int n = cpu.fp_n != 0, z = cpu.fp_z != 0, q = cpu.fp_nan != 0;
    switch (cond & 31) {
    case 0: case 16: return 0;
    case 1: case 17: return z;
    case 2: case 18: return !(q || n || z);
    case 3: case 19: return z || !(q || n);
    case 4: case 20: return n && !(q || z);
    case 5: case 21: return z || (n && !q);
    case 6: case 22: return !(q || z);
    case 7: case 23: return !q;
    case 8: case 24: return q;
    case 9: case 25: return q || z;
    case 10: return q || !(n || z);
    case 11: return q || !n || z;
    case 12: return q || (n && !z);
    case 13: return q || n || z;
    case 14: case 30: return !z;
    case 15: case 31: return 1;
    case 26: return q || !(n || z);
    case 27: return q || !n || z;
    case 28: return q || (n && !z);
    case 29: return q || n || z;
    default: return 0;
    }
}

long double rt_fpu_rom(uint32_t off) {
    switch (off & 0x7F) {
    case 0x00: return acosl(-1.0L);
    case 0x0B: return log10l(2.0L);
    case 0x0C: return expl(1.0L);
    case 0x0D: return log2l(expl(1.0L));
    case 0x0E: return log10l(expl(1.0L));
    case 0x0F: return 0.0L;
    case 0x30: return logl(2.0L);
    case 0x31: return logl(10.0L);
    case 0x32: return 1.0L;
    case 0x33: return 10.0L;
    case 0x34: return 100.0L;
    case 0x35: return 1e4L;
    case 0x36: return 1e8L;
    case 0x37: return 1e16L;
    case 0x38: return 1e32L;
    case 0x39: return 1e64L;
    case 0x3A: return 1e128L;
    case 0x3B: return 1e256L;
    case 0x3C: return 1e512L;
    case 0x3D: return 1e1024L;
    case 0x3E: return 1e2048L;
    case 0x3F: return 1e4096L;
    default: return NAN;
    }
}

static long double int_value(uint32_t v, int bytes) {
    if (bytes == 1) return (long double)(int8_t)v;
    if (bytes == 2) return (long double)(int16_t)v;
    return (long double)(int32_t)v;
}

long double rt_fpu_reg_value(int fmt, uint32_t v) {
    if (fmt == 1) return (long double)f32bits(v);
    return int_value(v, fmt == 6 ? 1 : fmt == 4 ? 2 : 4);
}

long double rt_fpu_load(int fmt, uint32_t addr) {
    uint8_t b[12];
    switch (fmt) {
    case 0: return (long double)(int32_t)RD32(addr);
    case 1: return (long double)f32bits(RD32(addr));
    case 4: return (long double)(int16_t)RD16(addr);
    case 6: return (long double)(int8_t)RD8(addr);
    case 5:
        rdbytes(addr, b, 8);
        return (long double)f64bits(((uint64_t)be32(b) << 32) | be32(b + 4));
    case 2:
        rdbytes(addr, b, 12);
        return x80_from_bytes(b);
    case 3: case 7:
        rdbytes(addr, b, 12);
        return packed_from_bytes(b);
    default: return NAN;
    }
}

static uint32_t integer_out(long double v, int bytes) {
    v = round_integer(v);
    long double min = bytes == 1 ? -128.0L : bytes == 2 ? -32768.0L : -2147483648.0L;
    long double max = bytes == 1 ? 127.0L : bytes == 2 ? 32767.0L : 2147483647.0L;
    if (isnan(v)) v = signbit(v) ? min : max;
    if (v < min) v = min;
    if (v > max) v = max;
    if (bytes == 1) return (uint8_t)(int8_t)v;
    if (bytes == 2) return (uint16_t)(int16_t)v;
    return (uint32_t)(int32_t)v;
}

uint32_t rt_fpu_reg_store_value(int fmt, long double v) {
    if (fmt == 1) return f32bitsout((float)v);
    return integer_out(v, fmt == 6 ? 1 : fmt == 4 ? 2 : 4);
}

int rt_fpu_kfactor(uint32_t v) {
    v &= 0x7F;
    return v & 0x40 ? (int)v - 0x80 : (int)v;
}

void rt_fpu_store(int fmt, uint32_t addr, long double v, int kfactor) {
    uint8_t b[12];
    switch (fmt) {
    case 0: WR32(addr, integer_out(v, 4)); break;
    case 1: WR32(addr, f32bitsout((float)v)); break;
    case 4: WR16(addr, integer_out(v, 2)); break;
    case 6: WR8(addr, integer_out(v, 1)); break;
    case 5: {
        uint64_t bits = f64bitsout((double)v);
        WR32(addr, (uint32_t)(bits >> 32));
        WR32(addr + 4, (uint32_t)bits);
        break;
    }
    case 2:
        x80_to_bytes(b, v);
        wrbytes(addr, b, 12);
        break;
    case 3: case 7:
        packed_to_bytes(b, v, kfactor);
        wrbytes(addr, b, 12);
        break;
    default: break;
    }
}

long double rt_fpu_imm(int fmt, uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3, uint32_t w4, uint32_t w5) {
    uint8_t b[12];
    uint32_t words[6] = { w0, w1, w2, w3, w4, w5 };
    for (int i = 0; i < 6; i++) {
        b[i * 2] = (uint8_t)(words[i] >> 8);
        b[i * 2 + 1] = (uint8_t)words[i];
    }
    switch (fmt) {
    case 0: return (long double)(int32_t)((w0 << 16) | w1);
    case 1: return (long double)f32bits((w0 << 16) | w1);
    case 4: return (long double)(int16_t)w0;
    case 6: return (long double)(int8_t)w0;
    case 5: return (long double)f64bits(((uint64_t)be32(b) << 32) | be32(b + 4));
    case 2: return x80_from_bytes(b);
    case 3: case 7: return packed_from_bytes(b);
    default: return NAN;
    }
}

static uint32_t ctl_value(int bit) {
    if (bit == 4) return cpu.fpcr;
    if (bit == 2) return cpu.fpsr;
    return cpu.fpiar;
}

static void ctl_write(int bit, uint32_t v) {
    if (bit == 4) {
        cpu.fpcr = v & 0xFFF0u;
    } else if (bit == 2) {
        cpu.fpsr = v & 0x0FFFFFF8u;
        cpu.fp_n = (cpu.fpsr >> 27) & 1;
        cpu.fp_z = (cpu.fpsr >> 26) & 1;
        cpu.fp_i = (cpu.fpsr >> 25) & 1;
        cpu.fp_nan = (cpu.fpsr >> 24) & 1;
    } else {
        cpu.fpiar = v;
    }
}

uint32_t rt_fpu_ctl_value(uint32_t mask) {
    if (mask & 4) return ctl_value(4);
    if (mask & 2) return ctl_value(2);
    return ctl_value(1);
}

void rt_fpu_ctl_write(uint32_t mask, uint32_t v) {
    if (mask & 4) ctl_write(4, v);
    if (mask & 2) ctl_write(2, v);
    if (mask & 1) ctl_write(1, v);
}

void rt_fpu_ctl_imm(uint32_t mask, uint32_t v0, uint32_t v1, uint32_t v2) {
    if (mask & 4) ctl_write(4, v0);
    if (mask & 2) ctl_write(2, v1);
    if (mask & 1) ctl_write(1, v2);
}

static int popcount(uint32_t v) {
    int n = 0;
    while (v) {
        n += v & 1;
        v >>= 1;
    }
    return n;
}

uint32_t rt_fpu_movem_ctl(uint32_t addr, uint32_t mask, int store, int adjust) {
    static const int order[3] = { 4, 2, 1 };
    uint32_t original = addr;
    int count = popcount(mask & 7);
    if (adjust == 2) addr -= (uint32_t)count * 4;
    uint32_t at = addr;
    for (int i = 0; i < 3; i++) {
        int bit = order[i];
        if (!(mask & bit)) continue;
        if (store) WR32(at, ctl_value(bit));
        else ctl_write(bit, RD32(at));
        at += 4;
    }
    if (adjust == 1) return original + (uint32_t)count * 4;
    return addr;
}

uint32_t rt_fpu_movem_data(uint32_t addr, uint32_t mask, int store, int postorder, int adjust) {
    uint32_t original = addr;
    int count = popcount(mask & 0xFF);
    if (adjust == 2) addr -= (uint32_t)count * 12;
    uint32_t at = addr;
    for (int i = 0; i < 8; i++) {
        uint32_t bit = postorder ? 1u << (7 - i) : 1u << i;
        if (!(mask & bit)) continue;
        if (store) rt_fpu_store(2, at, cpu.fp[i], 0);
        else cpu.fp[i] = rt_fpu_load(2, at);
        at += 12;
    }
    if (adjust == 1) return original + (uint32_t)count * 12;
    return addr;
}

uint32_t rt_fpu_save(uint32_t addr) {
    for (int i = 0; i < 28; i++) WR8(addr + (uint32_t)i, 0);
    WR16(addr, 0x3F18);
    return 28;
}

uint32_t rt_fpu_restore(uint32_t addr) {
    uint32_t format = RD16(addr);
    if (!format) {
        rt_fpu_reset();
        return 4;
    }
    return (format & 0xFF) + 4;
}
