#include <math.h>
#include <fenv.h>
#include "runtime.h"

#ifdef _WIN32
#define format_long_double __mingw_snprintf
#else
#define format_long_double snprintf
#endif

enum { FFEXT = 0, FFDBL = 1, FFSGL = 2, FFINT = 4, FFLNG = 5, FFCOMP = 6 };

static uint16_t env;
static uint32_t halt_vector;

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
        long double f = frexpl(fabsl(v), &e);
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
    case FFCOMP: {
        int64_t v = (int64_t)(((uint64_t)RD32(a) << 32) | RD32(a + 4));
        return v == INT64_MIN ? NAN : (long double)v;
    }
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

static bool is_fixed_style(uint32_t form) { return RD8(form) == 1 || RD16(form) == 1; }

/* Binary to decimal record: sgn byte, pad, exp word, sig Pascal string (<= 20 digits). */
static void b2d(uint32_t form, long double v, uint32_t dst) {
    int digits = (int16_t)RD16(form + 2);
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
    } else if (is_fixed_style(form)) {
        if (digits < 0) digits = 0;
        format_long_double(sig, sizeof sig, "%.0Lf", v * powl(10.0L, digits));
        exp = -digits;
        if (strlen(sig) > 19) strcpy(sig, "?");
    } else {
        if (digits < 1) digits = 1;
        if (digits > 19) digits = 19;
        char buf[64];
        format_long_double(buf, sizeof buf, "%.*Le", digits - 1, v);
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

enum { SIGNIFICANT_DIGITS = 20, DECIMAL_TEXT = 81 };

static long double d2b(uint32_t rec) {
    char number[SIGNIFICANT_DIGITS + 16];
    int n = RD8(rec + 4);
    if (n > SIGNIFICANT_DIGITS) n = SIGNIFICANT_DIGITS;
    long double v;
    if (n && RD8(rec + 5) == 'I') v = INFINITY;
    else if (n && RD8(rec + 5) == 'N') v = NAN;
    else {
        memcpy(number, mem + rec + 5, (size_t)n);
        snprintf(number + n, sizeof number - (size_t)n, "e%d", (int16_t)RD16(rec + 2));
        v = n && RD8(rec + 5) >= '0' && RD8(rec + 5) <= '9' ? strtold(number, NULL) : 0.0L;
    }
    return RD8(rec) ? -v : v;
}

enum { CLASS_SIGNALLING_NAN = 1, CLASS_QUIET_NAN, CLASS_INFINITE, CLASS_ZERO, CLASS_NORMAL, CLASS_DENORMAL };

static int classify(int fmt, uint32_t a) {
    long double v = load(fmt, a);
    int quiet = fmt == FFEXT ? RD8(a + 2) & 0x40 : fmt == FFDBL ? RD8(a + 1) & 0x08
              : fmt == FFSGL ? RD8(a + 1) & 0x40 : 1;
    int subnormal = fmt == FFEXT ? !(RD16(a) & 0x7FFF) || !(RD8(a + 2) & 0x80)
                  : fmt == FFDBL ? fabsl(v) < 0x1p-1022L : fmt == FFSGL && fabsl(v) < 0x1p-126L;
    int kind = isnan(v) ? (quiet ? CLASS_QUIET_NAN : CLASS_SIGNALLING_NAN)
             : isinf(v) ? CLASS_INFINITE : v == 0 ? CLASS_ZERO : subnormal ? CLASS_DENORMAL : CLASS_NORMAL;
    return signbit(v) ? -kind : kind;
}

static long double next_after(int fmt, long double from, long double towards) {
    if (fmt == FFDBL) return nextafter((double)from, (double)towards);
    if (fmt == FFSGL) return nextafterf((float)from, (float)towards);
    return nextafterl(from, towards);
}

static int low_quotient_bits(long double d, long double r, long double s) {
    long double q = rintl((d - r) / s);
    return isfinite(q) ? (int)fmodl(q, 128) : 0;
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
        else {
            r = remainderl(d, s);
            D(0) = (D(0) & 0xFFFF0000u) | (uint16_t)low_quotient_bits(d, r, s);
        }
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
    case 0x05: src = pop_l(); halt_vector = RD32(src); break;
    case 0x07: dst = pop_l(); WR32(dst, halt_vector); break;
    case 0x09:
        dst = pop_l();
        src = pop_l();
        store(fmt, dst, d2b(src));
        break;
    case 0x11:
        dst = pop_l();
        src = pop_l();
        WR8(src, (RD8(src) & 0x7F) | (RD8(dst) & 0x80));
        break;
    case 0x13:
        if (fmt > FFSGL) rt_fatal("SANE: no next value in operand format %d", fmt);
        dst = pop_l();
        src = pop_l();
        store(fmt, src, next_after(fmt, load(fmt, src), load(fmt, dst)));
        break;
    case 0x15: {
        src = pop_l();
        uint16_t index = (uint16_t)RD16(src);
        if (index < 5) env |= (uint16_t)(0x0100 << index);
        break;
    }
    case 0x1A: dst = pop_l(); wr_ext(dst, logbl(rd_ext(dst))); break;
    case 0x1C:
        dst = pop_l();
        src = pop_l();
        WR16(dst, (uint16_t)classify(fmt, src));
        break;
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
        rt_fatal("SANE operation %04X does not exist", opw);
    }
    cpu.x = cpu.n = cpu.z = cpu.v = cpu.c = 0;
}

static long double compound(long double rate, long double periods) {
    return expl(periods * log1pl(rate));
}

static long double annuity(long double rate, long double periods) {
    return rate == 0 ? periods : -expm1l(-periods * log1pl(rate)) / rate;
}

void t_Elems68K(uint32_t op) {
    (void)op;
    uint16_t function = pop_uw();
    uint32_t dst = pop_l();
    long double x = rd_ext(dst), r;
    switch (function) {
    case 0x0000: r = logl(x); break;
    case 0x0002: r = log2l(x); break;
    case 0x0004: r = log1pl(x); break;
    case 0x0006: r = log1pl(x) / logl(2); break;
    case 0x0008: r = expl(x); break;
    case 0x000A: r = exp2l(x); break;
    case 0x000C: r = expm1l(x); break;
    case 0x000E: r = expm1l(x * logl(2)); break;
    case 0x8010: r = powl(x, (int16_t)RD16(pop_l())); break;
    case 0x8012: r = powl(x, rd_ext(pop_l())); break;
    case 0xC014: case 0xC016: {
        long double periods = rd_ext(pop_l()), rate = rd_ext(pop_l());
        r = function == 0xC014 ? compound(rate, periods) : annuity(rate, periods);
        break;
    }
    case 0x0018: r = sinl(x); break;
    case 0x001A: r = cosl(x); break;
    case 0x001C: r = tanl(x); break;
    case 0x001E: r = atanl(x); break;
    case 0x0020: r = fmodl(x * 16807, 2147483647); break;
    default: rt_fatal("SANE elementary function %04X does not exist", function); return;
    }
    wr_ext(dst, r);
}

static bool is_digit(int c) { return c >= '0' && c <= '9'; }

enum { SPECIAL_LETTERS = 3 };

static int letters_matched(const uint8_t *s, int n, const char *word) {
    int i = 0;
    while (i < n && i < SPECIAL_LETTERS && (s[i] & ~0x20) == word[i]) i++;
    return i;
}

static int nan_code_length(const uint8_t *s, int n, bool *unfinished) {
    int i = 1;
    *unfinished = false;
    if (!n || s[0] != '(') return 0;
    while (i < n && is_digit(s[i])) i++;
    *unfinished = i == n;
    return i < n && s[i] == ')' ? i + 1 : 0;
}

typedef struct { int used, exponent; bool negative, complete; char digits[SIGNIFICANT_DIGITS + 1]; } ScannedNumber;

static ScannedNumber scan_number(const uint8_t *s, int n) {
    ScannedNumber r = { .digits = "N0011" };
    int at = 0, count = 0, seen = 0, point = 0;
    while (at < n && (s[at] == ' ' || s[at] == '\t')) at++;
    if (at < n && (s[at] == '-' || s[at] == '+')) r.negative = s[at++] == '-';
    int inf = letters_matched(s + at, n - at, "INF"), nan = letters_matched(s + at, n - at, "NAN");
    if (inf == SPECIAL_LETTERS || nan == SPECIAL_LETTERS) {
        bool unfinished = false;
        r.used = at + SPECIAL_LETTERS;
        if (nan == SPECIAL_LETTERS) r.used += nan_code_length(s + r.used, n - r.used, &unfinished);
        r.complete = r.used == n || unfinished;
        snprintf(r.digits, sizeof r.digits, inf == SPECIAL_LETTERS ? "I" : "N");
        return r;
    }
    if (inf || nan) {
        r.complete = at + inf + nan == n;
        return r;
    }
    char digits[SIGNIFICANT_DIGITS + 1];
    for (; at < n && (is_digit(s[at]) || (s[at] == '.' && !point)); at++) {
        if (s[at] == '.') {
            point = 1;
            continue;
        }
        seen = 1;
        if (count == SIGNIFICANT_DIGITS) {
            r.exponent += !point;
            continue;
        }
        if (count || s[at] != '0') digits[count++] = (char)s[at];
        r.exponent -= point;
    }
    r.complete = at == n;
    if (!seen) return r;
    r.used = at;
    if (!count) digits[count++] = '0';
    digits[count] = 0;
    memcpy(r.digits, digits, (size_t)count + 1);
    if (at < n && (s[at] | 0x20) == 'e') {
        int e = 0, negative = 0;
        at++;
        if (at < n && (s[at] == '-' || s[at] == '+')) negative = s[at++] == '-';
        int first = at;
        for (; at < n && is_digit(s[at]); at++) if (e < 100000) e = e * 10 + s[at] - '0';
        if (at > first) {
            r.used = at;
            r.exponent += negative ? -e : e;
        }
        r.complete = at == n;
    }
    if (r.digits[0] == '0') r.exponent = 0;
    if (r.exponent > INT16_MAX) r.exponent = INT16_MAX;
    if (r.exponent < INT16_MIN) r.exponent = INT16_MIN;
    return r;
}

void sane_text_to_decimal(bool pascal_string) {
    uint32_t valid = pop_l(), rec = pop_l(), index = pop_l(), text = pop_l();
    int n = pascal_string ? (int)RD8(text) + 1 : (int)strlen((const char *)mem + (text & ADDR_MASK));
    int first = pascal_string, from = (int16_t)RD16(index);
    if (from < first) from = first;
    if (from > n) from = n;
    ScannedNumber r = scan_number(mem + (text & ADDR_MASK) + from, n - from);
    WR8(rec, r.negative);
    WR8(rec + 1, 0);
    WR16(rec + 2, (uint16_t)r.exponent);
    c_to_pstr(r.digits, rec + 4);
    if (r.used) WR16(index, (uint16_t)(from + r.used));
    WR8(valid, r.complete);
}

void sane_decimal_to_text(void) {
    uint32_t out = pop_l(), rec = pop_l(), form = pop_l();
    char digits[SIGNIFICANT_DIGITS + 1], text[2 * DECIMAL_TEXT + SIGNIFICANT_DIGITS];
    int n = RD8(rec + 4), exponent = (int16_t)RD16(rec + 2), wanted = (int16_t)RD16(form + 2), at = 0;
    if (n > SIGNIFICANT_DIGITS) n = SIGNIFICANT_DIGITS;
    memcpy(digits, mem + rec + 5, (size_t)n);
    digits[n] = 0;
    bool fixed = is_fixed_style(form);
    if (RD8(rec)) text[at++] = '-';
    else if (!fixed) text[at++] = ' ';
    if (!n || digits[0] == '?') at = snprintf(text, sizeof text, "?");
    else if (digits[0] == 'I') at += snprintf(text + at, sizeof text - (size_t)at, "INF");
    else if (digits[0] == 'N') at += snprintf(text + at, sizeof text - (size_t)at, "NAN");
    else if (!fixed) {
        text[at++] = digits[0];
        if (wanted > DECIMAL_TEXT / 2) wanted = DECIMAL_TEXT / 2;
        int places = wanted > n ? wanted - 1 : n - 1;
        if (places > 0) text[at++] = '.';
        for (int i = 1; i <= places; i++) text[at++] = i < n ? digits[i] : '0';
        int e = digits[0] == '0' ? 0 : exponent + n - 1;
        at += snprintf(text + at, sizeof text - (size_t)at, "e%+d", e);
    } else {
        int whole = n + exponent, places = wanted > -exponent ? wanted : -exponent;
        if (places < 0) places = 0;
        if (whole > DECIMAL_TEXT || places > DECIMAL_TEXT) at = snprintf(text, sizeof text, "?");
        else {
            if (whole <= 0) text[at++] = '0';
            for (int i = 0; i < whole; i++) text[at++] = i < n ? digits[i] : '0';
            if (places) text[at++] = '.';
            for (int i = whole; i < whole + places; i++) text[at++] = i >= 0 && i < n ? digits[i] : '0';
        }
    }
    text[at] = 0;
    if (at >= DECIMAL_TEXT) snprintf(text, sizeof text, "?");
    c_to_pstr(text, out);
}

void sane_register(void) {
    TB(0xA9EB, t_FP68K);
    TB(0xA9EC, t_Elems68K);
}
