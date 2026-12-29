#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "runtime.h"
#include "palette.h"
#include "wm.h"

static int failures;
#define CHECK(cond) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)
#define CHECK_EQ(a, b) do { \
    long long _a = (long long)(a), _b = (long long)(b); \
    if (_a != _b) { fprintf(stderr, "FAIL %s:%d: %s = %lld, expected %lld\n", __FILE__, __LINE__, #a, _a, _b); failures++; } \
} while (0)

const FuncEntry rt_functions[] = {{0, NULL}};
const int rt_function_count = 0;
const ImageBlob rt_blobs[] = {{0, 0, NULL}};
const int rt_blob_count = 0;
const MdefEntry rt_mdefs[] = {{0, 0}};
const int rt_mdef_count = 0;
const DefEntry rt_defs[] = {{0, 0, 0}};
const int rt_def_count = 0;
const uint32_t rt_entry_point = 0;

#define EMPTY_RSRC_FORK_BYTES \
    0,0,0,16, 0,0,0,16, 0,0,0,0, 0,0,0,30, \
    0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, \
    0,0,0,0, 0,0,0,0, \
    0,28, 0,30, 0xFF, 0xFF
const uint8_t rt_rsrc_fork[] = {EMPTY_RSRC_FORK_BYTES};
const uint8_t rt_rsrc_fork_end[] = {0};

#if RT_CPU_PPC
const uint32_t rt_toc_base = 0;
const char *const rt_import_names[] = {"Button"};
const int rt_import_count = (int)(sizeof rt_import_names / sizeof rt_import_names[0]);
const CodeFragment rt_fragment = {0};
#else
const CodeModule rt_modules[] = {{0}};
const int rt_module_count = 0;
const uint32_t rt_jump_table_offset = 0, rt_jump_table_size = 0;
const uint32_t rt_below_a5 = 0x20000, rt_above_a5 = 0x20000;
#endif

const RtGame rt_game = {
    .name = "dispatch test",
    .data_dir = ".",
    .default_save = "save.dat",
    .default_scale = 1,
    .modern_controls = 0,
    .enhancements_menu = 0,
    .screen_depth = 8,
    .init = NULL,
};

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
    else if (ret == 'B') r = ((POP16() >> 8) & 1) ? 1u : 0u;
    if (cpu.a[7] != save) {
        fprintf(stderr, "FAIL trap %04X leaves the stack %d bytes off\n", op, (int)(cpu.a[7] - save));
        failures++;
    }
    cpu.a[7] = save;
    return r;
}

static uint32_t pstring(const char *text) {
    uint32_t p = mm_new_ptr(256);
    c_to_pstr(text, p);
    return p;
}

static int text_is(uint32_t at, const char *text) { return !memcmp(mem + at, text, strlen(text)); }

static void check_text(int line, uint32_t p, const char *expected) {
    char text[256];
    pstr_to_c(p, text, sizeof text);
    if (strcmp(text, expected)) {
        fprintf(stderr, "FAIL line %d: \"%s\", expected \"%s\"\n", line, text, expected);
        failures++;
    }
}
#define CHECK_TEXT(p, expected) check_text(__LINE__, p, expected)

enum { EXTENDED = 0, DOUBLE = 0x0800, SINGLE = 0x1000, INTEGER = 0x2000, COMP = 0x3000 };
static uint32_t real_a, real_b, real_c;

static void sane(uint32_t trap, int operation, int operands, uint32_t a, uint32_t b, uint32_t c) {
    call_trap(trap, 'V', operands == 1 ? "LW" : operands == 2 ? "LLW" : "LLLW", a,
              operands > 1 ? b : (uint32_t)operation, operands > 2 ? c : (uint32_t)operation, operation);
}

static void write_double(uint32_t at, double v) {
    uint64_t bits;
    memcpy(&bits, &v, 8);
    WR32(at, (uint32_t)(bits >> 32));
    WR32(at + 4, (uint32_t)bits);
}

static double read_double(uint32_t at) {
    uint64_t bits = (uint64_t)RD32(at) << 32 | RD32(at + 4);
    double v;
    memcpy(&v, &bits, 8);
    return v;
}

static void set_real(uint32_t at, double v) {
    static uint32_t scratch;
    if (!scratch) scratch = mm_new_ptr(8);
    write_double(scratch, v);
    sane(0xA9EB, 0x0E | DOUBLE, 2, scratch, at, 0);
}

static double real(uint32_t at) {
    static uint32_t scratch;
    if (!scratch) scratch = mm_new_ptr(8);
    sane(0xA9EB, 0x10 | DOUBLE, 2, at, scratch, 0);
    return read_double(scratch);
}

static void check_near(int line, double got, double expected) {
    if (!(fabs(got - expected) <= 1e-12 * (1 + fabs(expected)))) {
        fprintf(stderr, "FAIL line %d: %.17g, expected %.17g\n", line, got, expected);
        failures++;
    }
}
#define CHECK_NEAR(got, expected) check_near(__LINE__, got, expected)

static void test_sane_operations(void) {
    uint32_t word = mm_new_ptr(8);
    set_real(real_a, 5);
    set_real(real_b, 17);
    D(0) = 0;
    sane(0xA9EB, 0x0C, 2, real_a, real_b, 0);
    CHECK_NEAR(real(real_b), 2);
    CHECK_EQ(D(0) & 0xFFFF, 3);
    set_real(real_b, -40);
    sane(0xA9EB, 0x1A, 1, real_b, 0, 0);
    CHECK_NEAR(real(real_b), 5);

    set_real(real_a, 3);
    set_real(real_b, -8);
    sane(0xA9EB, 0x11, 2, real_a, real_b, 0);
    CHECK_NEAR(real(real_a), -3);
    CHECK_NEAR(real(real_b), -8);
    write_double(word, 1);
    write_double(real_c, 2);
    sane(0xA9EB, 0x13 | DOUBLE, 2, word, real_c, 0);
    CHECK_EQ(RD32(word), 0x3FF00000);
    CHECK_EQ(RD32(word + 4), 1);
    CHECK_NEAR(read_double(real_c), 2);

    static const struct { double value; int kind; } classes[] = {
        { 0.0, 4 }, { -0.0, -4 }, { 1.5, 5 }, { -1.5, -5 }, { 1e-310, 6 }, { INFINITY, 3 }, { -INFINITY, -3 }
    };
    for (size_t i = 0; i < sizeof classes / sizeof classes[0]; i++) {
        write_double(word, classes[i].value);
        sane(0xA9EB, 0x1C | DOUBLE, 2, word, real_c, 0);
        CHECK_EQ((int16_t)RD16(real_c), classes[i].kind);
    }
    WR32(word, 0x7F800001);
    sane(0xA9EB, 0x1C | SINGLE, 2, word, real_c, 0);
    CHECK_EQ(RD16(real_c), 1);
    WR32(word, 0x7FC00000);
    sane(0xA9EB, 0x1C | SINGLE, 2, word, real_c, 0);
    CHECK_EQ(RD16(real_c), 2);

    WR32(word, 0x12345678);
    sane(0xA9EB, 0x05, 1, word, 0, 0);
    WR32(word, 0);
    sane(0xA9EB, 0x07, 1, word, 0, 0);
    CHECK_EQ(RD32(word), 0x12345678);
    WR16(word, 0);
    sane(0xA9EB, 0x01, 1, word, 0, 0);
    WR16(word, 3);
    sane(0xA9EB, 0x15, 1, word, 0, 0);
    sane(0xA9EB, 0x03, 1, word, 0, 0);
    CHECK_EQ(RD16(word), 0x0800);
    WR16(word, 0);
    sane(0xA9EB, 0x01, 1, word, 0, 0);
}

static double elementary(int function, double x) {
    set_real(real_a, x);
    sane(0xA9EC, function, 1, real_a, 0, 0);
    return real(real_a);
}

static void test_elementary_functions(void) {
    CHECK_NEAR(elementary(0x00, 10), log(10));
    CHECK_NEAR(elementary(0x02, 8), 3);
    CHECK_NEAR(elementary(0x04, 1e-20) * 1e20, 1);
    CHECK_NEAR(elementary(0x06, 7), 3);
    CHECK_NEAR(elementary(0x08, 1), exp(1));
    CHECK_NEAR(elementary(0x0A, 10), 1024);
    CHECK_NEAR(elementary(0x0C, 1e-20) * 1e20, 1);
    CHECK_NEAR(elementary(0x0E, 3), 7);
    CHECK_NEAR(elementary(0x18, 1), sin(1));
    CHECK_NEAR(elementary(0x1A, 1), cos(1));
    CHECK_NEAR(elementary(0x1C, 1), tan(1));
    CHECK_NEAR(elementary(0x1E, 1), atan(1));
    CHECK_NEAR(elementary(0x20, 1), 16807);
    CHECK_NEAR(elementary(0x20, 16807), 282475249);
    uint32_t power = mm_new_ptr(2);
    WR16(power, (uint16_t)-2);
    set_real(real_a, 4);
    sane(0xA9EC, 0x8010, 2, power, real_a, 0);
    CHECK_NEAR(real(real_a), 0.0625);
    set_real(real_a, 2);
    set_real(real_b, 0.5);
    sane(0xA9EC, 0x8012, 2, real_b, real_a, 0);
    CHECK_NEAR(real(real_a), sqrt(2));
    set_real(real_a, 0.1);
    set_real(real_b, 2);
    sane(0xA9EC, 0xC014, 3, real_a, real_b, real_c);
    CHECK_NEAR(real(real_c), 1.21);
    sane(0xA9EC, 0xC016, 3, real_a, real_b, real_c);
    CHECK_NEAR(real(real_c), (1 - 1 / 1.21) / 0.1);
}

enum { PASCAL_TEXT = 2, C_TEXT = 4, GUARD = 0x5A };

static uint32_t scanned(int kind, const char *text, int from, int *used, int *complete) {
    static uint32_t rec, index, valid;
    if (!rec) {
        rec = mm_new_ptr(26);
        index = mm_new_ptr(2);
        valid = mm_new_ptr(2);
    }
    uint32_t string = pstring(text);
    WR8(string + 1 + strlen(text), 0);
    WR16(index, (uint16_t)from);
    WR8(valid, GUARD);
    WR8(valid + 1, GUARD);
    call_trap(0xA9EE, 'V', "LLLLW", string + (kind == C_TEXT), index, rec, valid, kind);
    *used = (int16_t)RD16(index);
    *complete = RD8(valid);
    CHECK_EQ(RD8(valid + 1), GUARD);
    return rec;
}

static uint32_t decimal_of(const char *text, int from, int *used, int *complete) {
    return scanned(PASCAL_TEXT, text, from, used, complete);
}

static void test_scanned_prefixes(void) {
    static const struct { const char *text; int from, index, valid; const char *digits; int exponent; } cases[] = {
        { "12", 0, 2, 1, "12", 0 }, { "12E", 0, 2, 1, "12", 0 }, { "12E-", 0, 2, 1, "12", 0 },
        { "12E-3", 0, 5, 1, "12", -3 }, { "12E-X", 0, 2, 0, "12", 0 }, { "12E-3X", 0, 5, 0, "12", -3 },
        { "x12E-3", 1, 6, 1, "12", -3 }, { "IN", 0, 0, 1, "N", 0 }, { "INF", 0, 3, 1, "I", 0 },
        { "-i", 0, 0, 1, "N", 0 }, { "INX", 0, 0, 0, "N", 0 }, { "na", 0, 0, 1, "N", 0 }, { "nan", 0, 3, 1, "N", 0 },
        { "NAN(12)", 0, 7, 1, "N", 0 }, { "-NaN()", 0, 6, 1, "N", 0 }, { "NAN(12", 0, 3, 1, "N", 0 },
        { "NAN(1x)", 0, 3, 0, "N", 0 }, { "NAN(12)x", 0, 7, 0, "N", 0 }, { "x", 0, 0, 0, "N", 0 },
        { "", 0, 0, 1, "N", 0 }, { "12", -5, 2, 1, "12", 0 }, { "12", 9, 9, 1, "N", 0 }
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++)
        for (int kind = PASCAL_TEXT; kind <= C_TEXT; kind += C_TEXT - PASCAL_TEXT) {
            int first = kind == PASCAL_TEXT, index, valid, before = failures;
            uint32_t rec = scanned(kind, cases[i].text, cases[i].from + first, &index, &valid);
            CHECK_EQ(index, cases[i].index + first);
            CHECK_EQ(valid, cases[i].valid);
            CHECK_EQ((int16_t)RD16(rec + 2), cases[i].exponent);
            CHECK(text_is(rec + 5, cases[i].digits));
            if (failures != before) fprintf(stderr, "  scanning \"%s\" with selector %d\n", cases[i].text, kind);
        }
}

static void test_decimal_text(void) {
    int used, complete;
    uint32_t rec = decimal_of("-12.50e3 left", 1, &used, &complete);
    CHECK_EQ(RD8(rec), 1);
    CHECK_EQ((int16_t)RD16(rec + 2), 1);
    CHECK_TEXT(rec + 4, "1250");
    CHECK_EQ(used, 9);
    CHECK_EQ(complete, 0);
    sane(0xA9EB, 0x09, 2, rec, real_a, 0);
    CHECK_NEAR(real(real_a), -12500);
    sane(0xA9EB, 0x09 | INTEGER, 2, rec, real_b, 0);
    CHECK_EQ((int16_t)RD16(real_b), -12500);
    decimal_of("7", 1, &used, &complete);
    CHECK_EQ(complete, 1);
    CHECK_EQ(used, 2);
    rec = decimal_of("word", 1, &used, &complete);
    CHECK_EQ(used, 1);
    CHECK_EQ(complete, 0);
    CHECK_EQ(RD8(rec + 5), 'N');
    rec = decimal_of("0.00", 1, &used, &complete);
    CHECK_TEXT(rec + 4, "0");

    uint32_t form = mm_new_ptr(4), out = mm_new_ptr(256);
    rec = decimal_of("-3.14159", 1, &used, &complete);
    WR16(form, 0x0100);
    WR16(form + 2, 2);
    call_trap(0xA9EE, 'V', "LLLW", form, rec, out, 3);
    CHECK_TEXT(out, "-3.14159");
    rec = decimal_of("12e2", 1, &used, &complete);
    call_trap(0xA9EE, 'V', "LLLW", form, rec, out, 3);
    CHECK_TEXT(out, "1200.00");
    rec = decimal_of(".05", 1, &used, &complete);
    call_trap(0xA9EE, 'V', "LLLW", form, rec, out, 3);
    CHECK_TEXT(out, "0.05");
    WR16(form, 0);
    rec = decimal_of("1250", 1, &used, &complete);
    call_trap(0xA9EE, 'V', "LLLW", form, rec, out, 3);
    CHECK_TEXT(out, " 1.250e+3");
    set_real(real_a, 2.5);
    WR16(form, 0x0100);
    WR16(form + 2, 1);
    call_trap(0xA9EB, 'V', "LLLW", form, real_a, rec, 0x0B);
    CHECK_EQ((int16_t)RD16(rec + 2), -1);
    CHECK_TEXT(rec + 4, "25");
}

static uint32_t script(uint32_t selector, char ret, const char *sig, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                       uint32_t e, uint32_t f) {
    char full[10];
    uint32_t v[8] = { a, b, c, d, e, f, 0, 0 };
    snprintf(full, sizeof full, "%sL", sig);
    v[strlen(sig)] = selector;
    return call_trap(0xA8B5, ret, full, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
}

static uint32_t french_number_parts(void) {
    enum { VERSION = 1, THOUSANDS = 10, DECIMAL_POINT = 14, MINUS_SIGN = 9, PARTS_BYTES = 172 };
    uint32_t parts = mm_new_ptr(PARTS_BYTES);
    memset(mem + parts, 0, PARTS_BYTES);
    WR16(parts, VERSION);
    WR16(parts + 2 * MINUS_SIGN, '-');
    WR16(parts + 2 * THOUSANDS, '.');
    WR16(parts + 2 * DECIMAL_POINT, ',');
    return parts;
}

static void test_string_to_extended(void) {
    enum { fFormatOK = 0, fSpuriousChars = 3, fExtraDecimal = 5 };
    static const struct { const char *text; bool french; int status; double value; } cases[] = {
        { "($1,234.5)", false, fFormatOK, -1234.5 }, { "1.234,5", true, fFormatOK, 1234.5 },
        { "-7", true, fFormatOK, -7 }, { "12.5%", false, fFormatOK, 0.125 },
        { "1.5E-3", false, fFormatOK, 0.0015 }, { "12 each", false, fSpuriousChars, 12 },
        { "1.2.5", false, fExtraDecimal, 1.25 }, { "none", false, fSpuriousChars, 0 }, { "", false, fSpuriousChars, 0 }
    };
    uint32_t parts = french_number_parts();
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        int before = failures;
        set_real(real_a, 99);
        CHECK_EQ(script(0x8210FFE6, 'W', "LLLL", pstring(cases[i].text), 0, cases[i].french ? parts : 0, real_a, 0, 0),
                 cases[i].status);
        CHECK_NEAR(real(real_a), cases[i].value);
        if (failures != before) fprintf(stderr, "  reading \"%s\"\n", cases[i].text);
    }
}

static void test_script_text(void) {
    uint32_t text = pstring("It's 12 o'clock") + 1, out = mm_new_ptr(64);
    script(0x8012001A, 'V', "LWWBLL", text, 15, 1, 1, 0, out);
    CHECK_EQ(RD32(out), 4);
    script(0x8012001A, 'V', "LWWBLL", text, 15, 7, 0, 0, out);
    CHECK_EQ(RD32(out), 5u << 16 | 7);
    CHECK_EQ(RD32(out + 4), 0);
    script(0x8012001A, 'V', "LWWBLL", text, 15, 15, 1, 0, out);
    CHECK_EQ(RD32(out), 15u << 16 | 15);
    script(0x800E001C, 'V', "LWWWL", text, 15, 9, 3, out, 0);
    CHECK_EQ(RD32(out), 3u << 16 | 9);
    CHECK_EQ(script(0x82060012, 'W', "LW", text, 1, 0, 0, 0, 0), 1);
    CHECK_EQ(script(0x82060012, 'W', "LW", text, 0, 0, 0, 0, 0), 0x4001);
    CHECK_EQ(script(0x82060012, 'W', "LW", text, 5, 0, 0, 0, 0), 0x0100);
    CHECK_EQ(script(0x82060012, 'W', "LW", text, 4, 0, 0, 0, 0), 0x0300);

    int plain = (int)call_trap(0xA886, 'W', "LWW", text, 0, 15), first = (int)call_trap(0xA886, 'W', "LWW", text, 0, 1);
    CHECK_EQ(script(0x820C0016, 'W', "LWWWW", text, 15, 10, 15, 0, 0), plain + 10);
    script(0x800C0020, 'V', "LWWL", text, 15, 10, out, 0, 0);
    CHECK_EQ(RD16(out), 0);
    CHECK_EQ(RD16(out + 2), first);
    CHECK_EQ(RD16(out + 30), plain + 10);
    CHECK_EQ(script(0x820E0014, 'W', "LWWWL", text, 15, 0, 0, out, 0), 0);
    CHECK_EQ(RD8(out), 1);
    CHECK_EQ(script(0x820E0014, 'W', "LWWWL", text, 15, 0, (uint32_t)(first - 1), out, 0), 1);
    CHECK_EQ(RD8(out), 0);
    CHECK_EQ(script(0x820E0014, 'W', "LWWWL", text, 15, 0, 5000, out, 0), 15);
    CHECK_EQ(script(0x84080024, 'L', "LL", text, 15, 0, 0, 0, 0), 2u << 16);
    CHECK_EQ(script(0x820C0026, 'W', "LLL", text, 15, out, 0, 0, 0), 0);
    CHECK_EQ(RD32(out), 15);
    script(0x8210FFE6, 'W', "LLLL", pstring("($1,234.5)"), 0, 0, real_a, 0, 0);
    CHECK_NEAR(real(real_a), -1234.5);
    test_string_to_extended();

    uint32_t when = mm_new_ptr(8), back = mm_new_ptr(8);
    static const struct { int64_t seconds; int year, month, day, hour, weekday; } dates[] = {
        { 0, 1904, 1, 1, 0, 6 }, { 2082844800, 1970, 1, 1, 0, 5 }, { 2908441815, 1996, 2, 29, 12, 5 },
        { 6311433600 + 3600, 2104, 1, 1, 1, 3 }, { -1, 1903, 12, 31, 23, 5 }
    };
    for (size_t i = 0; i < sizeof dates / sizeof dates[0]; i++) {
        WR32(when, (uint32_t)((uint64_t)dates[i].seconds >> 32));
        WR32(when + 4, (uint32_t)dates[i].seconds);
        script(0x8008FFF0, 'V', "LL", when, out, 0, 0, 0, 0);
        CHECK_EQ(RD16(out + 2), dates[i].year);
        CHECK_EQ(RD16(out + 4), dates[i].month);
        CHECK_EQ(RD16(out + 6), dates[i].day);
        CHECK_EQ(RD16(out + 8), dates[i].hour);
        CHECK_EQ(RD16(out + 14), dates[i].weekday);
        script(0x8008FFF2, 'V', "LL", out, back, 0, 0, 0, 0);
        CHECK(!memcmp(mem + when, mem + back, 8));
    }
    CHECK_EQ(script(0xC2060012, 'W', "LWW", text, 5, 0, 0, 0, 0), 0x0100);
    script(0xC012001A, 'V', "LWWBLLW", text, 15, 7, 0, 0, out);
    CHECK_EQ(RD32(out), 5u << 16 | 7);
    CHECK_EQ((int16_t)script(0xC20E0018, 'W', "LLWLW", text, out, 0, 0, 0, 0), paramErr);
    CHECK_EQ((int16_t)script(0x820EFFEE, 'W', "LWWWL", out, 1, 1, 1, out, 0), paramErr);
    CHECK_EQ(script(0x8404FFF0, 'L', "L", 0, 0, 0, 0, 0, 0), 0);
}

static void test_international_text(void) {
    uint32_t out = mm_new_ptr(256), afternoon = 2908441815u;
    call_trap(0xA9ED, 'V', "LWLW", afternoon, 0, out, 0);
    CHECK_TEXT(out, "2/29/96");
    call_trap(0xA9ED, 'V', "LWLW", afternoon, 0x0100, out, 0);
    CHECK_TEXT(out, "Thursday, February 29, 1996");
    call_trap(0xA9ED, 'V', "LWLLW", afternoon, 0x0200, out, 0, 0x0E);
    CHECK_TEXT(out, "Thu, Feb 29, 1996");
    call_trap(0xA9ED, 'V', "LBLW", afternoon, 1, out, 2);
    CHECK_TEXT(out, "12:30:15 PM");
    call_trap(0xA9ED, 'V', "LBLLW", 0, 0, out, 0, 0x10);
    CHECK_TEXT(out, "12:00 AM");
    CHECK_EQ(call_trap(0xA9ED, 'B', "W", 4), 0);
    uint32_t a = pstring("Apple"), b = pstring("apricot");
    CHECK_EQ((int16_t)call_trap(0xA9ED, 'W', "LLWWW", a + 1, b + 1, 5, 7, 0x0A), -1);
    CHECK_EQ(call_trap(0xA9ED, 'W', "LLWWW", a + 1, b + 1, 2, 2, 0x0C), 0);
    CHECK_EQ(call_trap(0xA9ED, 'W', "LLWWW", a + 1, b + 1, 3, 3, 0x0C), 1);
    CHECK_EQ(call_trap(0xA9ED, 'L', "WW", 9, 6), 0);
}

static uint32_t alias_call(int selector, const char *sig, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    D(0) = (uint32_t)selector;
    return (uint32_t)(int16_t)call_trap(0xA823, 'W', sig, a, b, c, d);
}

static uint32_t spec_of(const char *name) {
    uint32_t spec = mm_new_ptr(70);
    ppc_FSMakeFSSpec(0, 0, pstring(name), spec);
    return spec;
}

static uint32_t alias_of_path(const char *path, uint32_t alias_out) {
    D(0) = 9;
    CHECK_EQ(call_trap(0xA823, 'W', "WLLLL", (uint32_t)strlen(path), pstring(path) + 1, 0, 0, alias_out), noErr);
    return RD32(alias_out);
}

static void test_aliases(void) {
    uint32_t created = mm_new_ptr(4), out = mm_new_ptr(4), flag = mm_new_ptr(2), alias_out = mm_new_ptr(4);
    uint32_t folder = spec_of("saved"), found = mm_new_ptr(70), text = mm_new_ptr(256);
    CHECK_EQ(ppc_FSpDirCreate(folder, 0, created), noErr);
    uint32_t file = spec_of(":saved:game one");
    CHECK_EQ(alias_call(8, "LL", file, alias_out, 0, 0), (uint32_t)fnfErr);
    CHECK_EQ(RD32(alias_out), 0);
    CHECK_EQ(ppc_FSpCreate(file, FOURCC('T', 'E', 'S', 'T'), FOURCC('S', 'A', 'V', 'E'), 0), noErr);
    CHECK_EQ(alias_call(2, "LLL", 0, file, alias_out, 0), noErr);
    uint32_t alias = RD32(alias_out);
    CHECK_EQ(RD16(deref(alias) + 4), mm_handle_size(alias));
    CHECK_EQ(alias_call(3, "LLLL", 0, alias, found, flag), noErr);
    CHECK(!memcmp(mem + found, mem + file, 6 + 9));
    CHECK_EQ(RD8(flag), 0);
    CHECK_EQ(alias_call(7, "LWL", alias, 0, text, 0), noErr);
    CHECK_TEXT(text, "game one");
    CHECK_EQ(alias_call(7, "LWL", alias, 1, text, 0), noErr);
    CHECK_TEXT(text, "saved");
    CHECK_EQ(alias_call(6, "LLLL", 0, folder, alias, flag), noErr);
    CHECK_EQ(RD8(flag), 1);
    CHECK_EQ(alias_call(3, "LLLL", 0, alias, found, flag), noErr);
    CHECK(text_is(found + 6, "\005saved"));
    CHECK_EQ(alias_call(6, "LLLL", 0, file, alias, flag), noErr);

    uint32_t beside = spec_of("game one");
    CHECK_EQ(ppc_FSpDelete(file), noErr);
    CHECK_EQ(alias_call(3, "LLLL", 0, alias, found, flag), (uint32_t)fnfErr);
    CHECK_EQ(ppc_FSpCreate(beside, FOURCC('T', 'E', 'S', 'T'), FOURCC('S', 'A', 'V', 'E'), 0), noErr);
    CHECK_EQ(alias_call(3, "LLLL", spec_of("other"), alias, found, flag), noErr);
    CHECK_EQ(RD8(flag), 1);
    CHECK_EQ(alias_call(3, "LLLL", 0, alias, found, flag), noErr);
    CHECK(!memcmp(mem + found, mem + beside, 6 + 9));

    CHECK_EQ(alias_call(0x2A, "LLL", folder, flag, out, 0), noErr);
    CHECK_EQ(RD8(flag), 0);
    CHECK_EQ(RD8(out), 1);
    CHECK_EQ(alias_call(0x0C, "LBLL", beside, 1, out, flag), noErr);
    CHECK_EQ(RD8(out), 0);
    CHECK_EQ(RD8(flag), 0);

    uint32_t link = spec_of("link"), info = mm_new_ptr(16);
    CHECK_EQ(ppc_FSpCreateResFile(link, FOURCC('T', 'E', 'S', 'T'), FOURCC('S', 'A', 'V', 'E'), 0), noErr);
    uint32_t ref = (uint16_t)ppc_FSpOpenResFile(link, 3);
    call_trap(0xA9AB, 'V', "LLWL", alias, FOURCC('a', 'l', 'i', 's'), 0, 0);
    call_trap(0xA99A, 'V', "W", ref);
    CHECK_EQ(ppc_FSpGetFInfo(link, info), noErr);
    WR16(info + 8, RD16(info + 8) | 0x8000);
    CHECK_EQ(ppc_FSpSetFInfo(link, info), noErr);
    CHECK_EQ(alias_call(0x2A, "LLL", link, flag, out, 0), noErr);
    CHECK_EQ(RD8(flag), 1);
    CHECK_EQ(alias_call(0x0C, "LBLL", link, 1, out, flag), noErr);
    CHECK_EQ(RD8(flag), 1);
    CHECK(!memcmp(mem + link, mem + beside, 6 + 9));

    D(0) = 9;
    CHECK_EQ(call_trap(0xA823, 'W', "WLLLL", 14, pstring("Elsewhere:file") + 1, 0, 0, alias_out), noErr);
    CHECK_EQ(alias_call(7, "LWL", RD32(alias_out), (uint32_t)-1, text, 0), noErr);
    CHECK_TEXT(text, "Elsewhere");
    CHECK_EQ(alias_call(3, "LLLL", 0, RD32(alias_out), found, flag), (uint32_t)dirNFErr);

    alias = alias_of_path("Elsewhere:outer:inner:", alias_out);
    CHECK_EQ(alias_call(7, "LWL", alias, 0, text, 0), noErr);
    CHECK_TEXT(text, "inner");
    CHECK_EQ(alias_call(7, "LWL", alias, 1, text, 0), noErr);
    CHECK_TEXT(text, "outer");
    CHECK_EQ(alias_call(7, "LWL", alias, 2, text, 0), noErr);
    CHECK_TEXT(text, "Elsewhere");
    alias = alias_of_path("Elsewhere:", alias_out);
    CHECK_EQ(alias_call(7, "LWL", alias, 0, text, 0), noErr);
    CHECK_TEXT(text, "Elsewhere");
    CHECK_EQ(alias_call(2, "LLL", 0, folder, alias_out, 0), noErr);
    CHECK_EQ(alias_call(7, "LWL", RD32(alias_out), (uint32_t)-1, text, 0), noErr);
    char volume[28], path[64];
    pstr_to_c(text, volume, sizeof volume);
    snprintf(path, sizeof path, "%s:saved:", volume);
    alias = alias_of_path(path, alias_out);
    memset(mem + found, 0, 70);
    CHECK_EQ(alias_call(3, "LLLL", 0, alias, found, flag), noErr);
    CHECK(text_is(found + 6, "\005saved"));
    alias = alias_of_path("Elsewhere:saved:", alias_out);
    CHECK_EQ(alias_call(3, "LLLL", spec_of("other"), alias, found, flag), noErr);
    CHECK(text_is(found + 6, "\005saved"));
}

static int os_dispatch(int selector, const char *sig, uint32_t a, uint32_t b) {
    char full[8];
    uint32_t v[3] = { a, b, 0 };
    snprintf(full, sizeof full, "%sW", sig);
    v[strlen(sig)] = (uint32_t)selector;
    return (int16_t)call_trap(0xA88F, 'W', full, v[0], v[1], v[2]);
}

enum { noOutstandingHLE = -608 };

static void test_unavailable_services_answer_with_errors(void) {
    uint32_t out = mm_new_ptr(8), pb = mm_new_ptr(128);
    CHECK_EQ((int16_t)call_trap(0xA88F, 'W', "LLLLW", out, out, 0, out, 0x33), noOutstandingHLE);
    CHECK_EQ((int16_t)call_trap(0xA88F, 'W', "LLLLLLW", 0, 0, 0, 0, 0, 0, 0x34), -609);
    CHECK_EQ(call_trap(0xA88F, 'B', "LLLW", 0, 0, out, 0x45), 0);
    CHECK_EQ((int16_t)RD16(out), noOutstandingHLE);
    CHECK_EQ(os_dispatch(0x46, "LL", 0, out), -903);
    CHECK_EQ(os_dispatch(0x36, "LL", 0, out), fnfErr);
    memset(mem + pb, 0, 128);
    A(0) = pb;
    D(0) = 0x7E;
    TRAP(0xA260);
    CHECK_EQ((int16_t)D(0), paramErr);
    CHECK_EQ((int16_t)RD16(pb + 16), paramErr);
    D(0) = 0x0507;
    CHECK_EQ((int16_t)call_trap(0xA831, 'W', "LLW", 0, 0, 0), paramErr);
    CHECK_EQ((int16_t)call_trap(0xA9E9, 'W', "WW", 1, 6), -56);
    CHECK_EQ((int16_t)call_trap(0xA9E9, 'W', "WLW", 1, out, 0x0A), -56);
    CHECK_EQ((int16_t)call_trap(0xA9E9, 'W', "WBLLW", 1, 0, 0, out, 0x0C), -56);
    D(0) = 0x14;
    CHECK(call_trap(0xAB1D, 'L', "") >= 0x100);
}

static uint32_t palette_call(uint32_t selector, char ret, const char *sig, uint32_t a, uint32_t b) {
    D(0) = selector;
    return call_trap(0xAAA2, ret, sig, a, b);
}

static void test_palette_calls(void) {
    uint32_t r = mm_new_ptr(8), rgb = mm_new_ptr(6);
    wr_rect(r, mkrect(100, 100, 300, 400));
    uint32_t w = call_trap(0xAA45, 'L', "LLLBWLBL", 0, r, pstring("w"), 1, 0, 0xFFFFFFFFu, 0, 0);
    call_trap(0xA873, 'V', "L", w);
    uint32_t pal = call_trap(0xAA91, 'L', "WLWW", 4, 0, 2, 0);
    memset(mem + rgb, 0, 6);
    WR16(rgb, 0x1234);
    call_trap(0xAA9C, 'V', "LWL", pal, 2, rgb);
    call_trap(0xAA95, 'V', "LLW", w, pal, 0xA000);
    CHECK_EQ(palette_call(0x0417, 'W', "L", pal, 0), 0xA000);
    palette_call(0x0616, 'V', "LW", pal, 0xC000);
    CHECK_EQ(palette_call(0x0417, 'W', "L", pal, 0), 0xC000);
    call_trap(0xAA94, 'V', "L", w);
    uint32_t index = palette_call(0, 'L', "W", 2, 0), ct = qd_display_ctab();
    CHECK_EQ(RD16(deref(ct) + 8 + 8 * index + 2), 0x1234);
    palette_call(2, 'V', "L", 0, 0);
    CHECK(RD16(deref(ct) + 8 + 8 * index + 2) != 0x1234);
    palette_call(3, 'V', "LW", pal, 6);
    CHECK_EQ(RD16(deref(pal)), 6);
    CHECK_EQ(mm_handle_size(pal), 16 + 6 * 16);
    CHECK_EQ(RD32(deref(pal) + 16 + 4 * 16), 0);
    CHECK(palette_call(0x15, 'W', "", 0, 0) >= 0x200);
}

static void test_text_edit_calls(void) {
    uint32_t box = mm_new_ptr(8), old = mm_new_ptr(12), fresh = mm_new_ptr(12), hook = mm_new_ptr(4);
    wr_rect(box, mkrect(0, 0, 40, 200));
    uint32_t te = call_trap(0xA9D2, 'L', "LL", box, box), record = deref(te);
    memset(mem + old, 0, 12);
    memset(mem + fresh, 0, 12);
    WR16(old + 4, RD16(record + 80) + 1);
    WR16(fresh + 4, 24);
    call_trap(0xA83D, 'V', "WLLBLW", 4, old, fresh, 0, te, 2);
    CHECK_EQ(RD16(deref(te) + 80), RD16(old + 4) - 1);
    WR16(old + 4, RD16(record + 80));
    call_trap(0xA83D, 'V', "WLLBLW", 4, old, fresh, 0, te, 2);
    CHECK_EQ(RD16(deref(te) + 80), 24);
    call_trap(0xA83D, 'V', "LW", te, 0);
    CHECK_EQ(call_trap(0xA83D, 'W', "WWLW", 0, 1, te, 14), 0);
    CHECK_EQ(call_trap(0xA83D, 'W', "WWLW", 0, 0xFFFF, te, 14), 0);
    WR32(hook, 0x1234);
    call_trap(0xA83D, 'V', "WLLW", 0, hook, te, 12);
    CHECK_EQ(RD32(hook), 0);
}

static void test_custom_file_dialogs(void) {
    uint32_t reply = mm_new_ptr(88);
    memset(mem + reply, 0xFF, 88);
    call_trap(0xA9EA, 'V', "LWLLWLLLLLLW", 0, 0xFFFF, 0, reply, 0, 0, 0, 0, 0, 0, 0, 8);
    CHECK_EQ(RD8(reply), 0);
    memset(mem + reply, 0xFF, 88);
    call_trap(0xA9EA, 'V', "LLLWLLLLLLW", pstring("Save as"), pstring("game"), reply, 0, 0, 0, 0, 0, 0, 0, 7);
    CHECK(RD8(reply) <= 1);
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    plat_set_data_dir(argv[1]);
    screen_w = 800;
    screen_h = 600;
    screen_fixed = true;
    rt_init(true, 1, NULL);
    call_trap(0xA86E, 'V', "L", mm_new_ptr(512) + 256);
    call_trap(0xA912, 'V', "");
    call_trap(0xA930, 'V', "");
    if (argc == 5) {
        D(0) = (uint32_t)strtoul(argv[4], NULL, 16);
        call_trap((uint32_t)strtoul(argv[2], NULL, 16), 'V', argv[3], D(0));
        return 0;
    }
    real_a = mm_new_ptr(10);
    real_b = mm_new_ptr(10);
    real_c = mm_new_ptr(10);
    test_sane_operations();
    test_elementary_functions();
    test_decimal_text();
    test_scanned_prefixes();
    test_palette_calls();
    test_script_text();
    test_international_text();
    test_aliases();
    test_unavailable_services_answer_with_errors();
    test_text_edit_calls();
    test_custom_file_dialogs();
    if (failures)
        fprintf(stderr, "dispatch tests: %d failure(s)\n", failures);
    else
        printf("dispatch tests: ok\n");
    return failures ? 1 : 0;
}
