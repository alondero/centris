/* SANE floating point (Pack 4, FP68K) on host 80-bit long doubles. */
#include <math.h>
#include <fenv.h>
#include "runtime.h"

enum { FFEXT = 0, FFDBL = 1, FFSGL = 2, FFINT = 4, FFLNG = 5, FFCOMP = 6 };

static uint16_t env;

static long double rd_ext(uint32_t a) {
    uint16_t se = (uint16_t)RD16(a);
    uint64_t m = ((uint64_t)RD32(a + 2) << 32) | RD32(a + 6);
    int sign = se >> 15, e = se & 0x7FFF;
    long double v;
    if (e == 0x7FFF) v = (m << 1) ? NAN : INFINITY;
    else if (e == 0 && m == 0) v = 0.0L;
    else v = ldexpl((long double)m, e - 16383 - 63);
    return sign ? -v : v;
}

static void wr_ext(uint32_t a, long double v) {
    uint16_t sign = signbit(v) ? 0x8000 : 0;
    uint16_t se;
    uint64_t m;
    if (isnan(v)) {
        se = 0x7FFF;
        m = 0xC000000000000000ULL;
    } else if (isinf(v)) {
        se = 0x7FFF;
        m = 0x8000000000000000ULL;
    } else if (v == 0) {
        se = 0;
        m = 0;
    } else {
        int e;
        long double f = frexpl(fabsl(v), &e); /* f in [0.5,1) */
        m = (uint64_t)ldexpl(f, 64);
        int be = e - 1 + 16383;
        if (be <= 0) {
            m >>= (1 - be);
            be = 0;
        }
        se = (uint16_t)be;
    }
    WR16(a, se | sign);
    WR32(a + 2, (uint32_t)(m >> 32));
    WR32(a + 6, (uint32_t)m);
}

static long double load(int fmt, uint32_t a) {
    switch (fmt) {
    case FFEXT: return rd_ext(a);
    case FFDBL: {
        uint64_t b = ((uint64_t)RD32(a) << 32) | RD32(a + 4);
        double d;
        memcpy(&d, &b, 8);
        return d;
    }
    case FFSGL: {
        uint32_t b = RD32(a);
        float f;
        memcpy(&f, &b, 4);
        return f;
    }
    case FFINT: return (int16_t)RD16(a);
    case FFLNG: return (int32_t)RD32(a);
    case FFCOMP: return (long double)(int64_t)(((uint64_t)RD32(a) << 32) | RD32(a + 4));
    }
    rt_fatal("SANE: bad operand format %d", fmt);
    return 0;
}

static void store(int fmt, uint32_t a, long double v) {
    switch (fmt) {
    case FFEXT: wr_ext(a, v); return;
    case FFDBL: {
        double d = (double)v;
        uint64_t b;
        memcpy(&b, &d, 8);
        WR32(a, (uint32_t)(b >> 32));
        WR32(a + 4, (uint32_t)b);
        return;
    }
    case FFSGL: {
        float f = (float)v;
        uint32_t b;
        memcpy(&b, &f, 4);
        WR32(a, b);
        return;
    }
    case FFINT: {
        long long r = isnan(v) ? -32768 : llrintl(v);
        if (r > 32767 || r < -32768) r = -32768;
        WR16(a, (uint16_t)r);
        return;
    }
    case FFLNG: {
        long long r = isnan(v) ? INT32_MIN : llrintl(v);
        if (r > INT32_MAX || r < INT32_MIN) r = INT32_MIN;
        WR32(a, (uint32_t)r);
        return;
    }
    case FFCOMP: {
        int64_t r = isnan(v) ? INT64_MIN : (int64_t)llrintl(v);
        WR32(a, (uint32_t)((uint64_t)r >> 32));
        WR32(a + 4, (uint32_t)r);
        return;
    }
    }
    rt_fatal("SANE: bad destination format %d", fmt);
}

static void compare(long double d, long double s) {
    cpu.x = cpu.n = cpu.z = cpu.v = cpu.c = 0;
    if (isnan(d) || isnan(s)) cpu.v = 1;
    else if (d < s) cpu.x = cpu.n = cpu.c = 1;
    else if (d == s) cpu.z = 1;
}

/* Binary to decimal record: sgn byte, pad, exp word, sig Pascal string (<= 20 digits). */
static void b2d(uint32_t form, long double v, uint32_t dst) {
    int style = (int16_t)RD16(form), digits = (int16_t)RD16(form + 2);
    char sig[64];
    int exp = 0;
    WR8(dst, signbit(v) ? 1 : 0);
    WR8(dst + 1, 0);
    v = fabsl(v);
    if (isnan(v)) {
        strcpy(sig, "N4000000000000000");
    } else if (isinf(v)) {
        strcpy(sig, "I");
    } else if (v == 0) {
        strcpy(sig, "0");
    } else if (style == 1) {
        if (digits < 0) digits = 0;
        snprintf(sig, sizeof sig, "%.0Lf", v * powl(10.0L, digits));
        exp = -digits;
        if (strlen(sig) > 19) strcpy(sig, "?");
    } else {
        if (digits < 1) digits = 1;
        if (digits > 19) digits = 19;
        char buf[64];
        snprintf(buf, sizeof buf, "%.*Le", digits - 1, v);
        int k = 0;
        const char *p = buf;
        for (; *p && *p != 'e'; p++)
            if (*p >= '0' && *p <= '9') sig[k++] = *p;
        sig[k] = 0;
        exp = (*p == 'e' ? atoi(p + 1) : 0) - (digits - 1);
    }
    WR16(dst + 2, (uint16_t)exp);
    c_to_pstr(sig, dst + 4);
}

void t_FP68K(uint32_t op) {
    (void)op;
    uint16_t opw = (uint16_t)pop_uw();
    int fmt = (opw >> 11) & 7, code = opw & 0xFF;
    uint32_t dst, src;
    switch (code) {
    case 0x00: case 0x02: case 0x04: case 0x06: case 0x0C: {
        dst = pop_l();
        src = pop_l();
        long double s = load(fmt, src), d = rd_ext(dst), r;
        if (code == 0x00) r = d + s;
        else if (code == 0x02) r = d - s;
        else if (code == 0x04) r = d * s;
        else if (code == 0x06) r = d / s;
        else r = remainderl(d, s);
        wr_ext(dst, r);
        break;
    }
    case 0x08: case 0x0A:
        dst = pop_l();
        src = pop_l();
        compare(rd_ext(dst), load(fmt, src));
        return;
    case 0x0E: /* FZ2X: convert to extended */
        dst = pop_l();
        src = pop_l();
        wr_ext(dst, load(fmt, src));
        break;
    case 0x10: /* FX2Z: convert from extended */
        dst = pop_l();
        src = pop_l();
        store(fmt, dst, rd_ext(src));
        break;
    case 0x12: dst = pop_l(); wr_ext(dst, sqrtl(rd_ext(dst))); break;
    case 0x14: {
        dst = pop_l();
        long double v = rd_ext(dst);
        switch (env & 0x6000) {
        case 0x2000: v = ceill(v); break;
        case 0x4000: v = floorl(v); break;
        case 0x6000: v = truncl(v); break;
        default: v = rintl(v); break;
        }
        wr_ext(dst, v);
        break;
    }
    case 0x16: dst = pop_l(); wr_ext(dst, truncl(rd_ext(dst))); break;
    case 0x17:
        dst = pop_l();
        WR16(dst, env);
        env = 0;
        break;
    case 0x19: /* FPROCEXIT: restore the saved environment, accumulating new exception flags */
        src = pop_l();
        env = (uint16_t)(RD16(src) | (env & 0x1F00));
        break;
    case 0x0D: dst = pop_l(); wr_ext(dst, -rd_ext(dst)); break;
    case 0x0F: dst = pop_l(); wr_ext(dst, fabsl(rd_ext(dst))); break;
    case 0x18: dst = pop_l(); src = pop_l(); wr_ext(dst, ldexpl(rd_ext(dst), (int16_t)RD16(src))); break;
    case 0x01: src = pop_l(); env = (uint16_t)RD16(src); break;
    case 0x03: dst = pop_l(); WR16(dst, env); break;
    case 0x1B: { /* FTESTXCP: test exception bit index 0..4, answer in the high byte */
        static const uint16_t bits[5] = { 0x0100, 0x0200, 0x0400, 0x0800, 0x1000 };
        dst = pop_l();
        uint16_t index = (uint16_t)RD16(dst);
        WR8(dst, index < 5 && (env & bits[index]) ? 1 : 0);
        break;
    }
    case 0x0B: { /* FB2D */
        dst = pop_l();
        src = pop_l();
        uint32_t form = pop_l();
        b2d(form, load(fmt, src), dst);
        break;
    }
    default:
        rt_fatal("SANE operation %04X not implemented", opw);
    }
    cpu.x = cpu.n = cpu.z = cpu.v = cpu.c = 0;
}

void sane_register(void) { TB(0xA9EB, t_FP68K); }
