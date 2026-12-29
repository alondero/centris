#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runtime.h"
#include "wm.h"
#include "qd.h"

static int failures;
#define CHECK(cond) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)
#define CHECK_EQ(a, b) do { \
    long long _a = (long long)(a), _b = (long long)(b); \
    if (_a != _b) { fprintf(stderr, "FAIL %s:%d: %s = %lld, expected %lld\n", __FILE__, __LINE__, #a, _a, _b); failures++; } \
} while (0)

#if RT_CPU_PPC
#define COMPLETION_CODE 0x00010000u
static uint32_t completed_param_block;
static int16_t received_words[2];
static void io_completed(void) { completed_param_block = ppc.r[3]; }
static void sum_of_two_words(void) {
    received_words[0] = (int16_t)ppc.r[3];
    received_words[1] = (int16_t)ppc.r[4];
    ppc.r[3] = (uint32_t)(received_words[0] + received_words[1]);
}
static void ninth_parameter(void) { ppc.r[3] = ppc_arg(8); }
#define SUM_CODE 0x00010010u
#define NINTH_CODE 0x00010020u
const FuncEntry rt_functions[] = {
    {COMPLETION_CODE, io_completed}, {SUM_CODE, sum_of_two_words}, {NINTH_CODE, ninth_parameter},
};
const int rt_function_count = 3;
#else
const FuncEntry rt_functions[] = {{0, NULL}};
const int rt_function_count = 0;
#endif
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
const char *const rt_import_names[] = {
    "BitShift", "LongMul", "FixDiv", "FixRound", "Fix2X", "X2Fix",
    "Frac2X", "X2Frac", "PackBits", "UnpackBits",
    "NewHandleClear", "GetHandleSize", "SetHandleSize", "GetPtrSize", "RecoverHandle", "PtrToHand", "PtrAndHand",
    "HandAndHand", "Munger", "EqualString", "RelString", "SysEnvirons", "SwapMMUMode", "StripAddress",
    "GetOSEvent", "PostEvent", "SecondsToDate", "NewWindow", "GetWRefCon", "SetWTitle", "GetWTitle",
    "GetCWMgrPort", "PinRect", "TrackBox", "CloseWindow", "NewMenu", "AppendMenu", "CountMenuItems", "SetItemMark",
    "GetItemMark", "DisposeMenu", "TENew", "TEKey", "TEInsert", "TEGetText", "TEGetHeight", "LNew", "LAddRow",
    "LSetCell", "LGetCell", "LGetSelect", "LSetSelect", "LDispose", "FontToScript", "GetScriptVariable",
    "FlushFonts", "GetPreserveGlyph", "SetPreserveGlyph", "SndManagerStatus", "TempNewHandle", "SameProcess",
    "GetCurrentProcess", "PBControlSync", "PBControlAsync", "Control", "c2pstr", "p2cstr", "UpperString",
    "NGetTrapAddress", "CallUniversalProc", "GetTime", "GetResourceSizeOnDisk",
    "GetToolboxTrapAddress", "GetToolTrapAddress", "GetOSTrapAddress", "GetTrapAddress", "Status", "InsertResMenu",
    "Gestalt", "LowercaseText", "UppercaseText", "StripDiacritics", "UppercaseStripDiacritics", "LaunchApplication",
    "DateString", "TimeString", "NewAliasMinimalFromFullPath", "GetAliasInfo",
};
const int rt_import_count = (int)(sizeof rt_import_names / sizeof rt_import_names[0]);
const CodeFragment rt_fragment = {0};
#else
const CodeModule rt_modules[] = {{0}};
const int rt_module_count = 0;
const uint32_t rt_jump_table_offset = 0, rt_jump_table_size = 0;
const uint32_t rt_below_a5 = 0x20000, rt_above_a5 = 0x20000;
#endif

const RtGame rt_game = {
    .name = "utility test",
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
    if (ret == 'L' || ret == 'V') PUSH32(0);
    else PUSH16(0);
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
    cpu.a[7] = save;
    return r;
}

static void test_bit_operations(void) {
    CHECK_EQ(call_trap(0xA858, 'L', "LL", 0xF0F0u, 0x0FF0u), 0x00F0u);
    CHECK_EQ(call_trap(0xA859, 'L', "LL", 0xFF00u, 0x0FF0u), 0xF0F0u);
    CHECK_EQ(call_trap(0xA85A, 'L', "L", 0x0F0F0F0Fu), 0xF0F0F0F0u);
    CHECK_EQ(call_trap(0xA85B, 'L', "LL", 0xF000u, 0x000Fu), 0xF00Fu);
    CHECK_EQ(call_trap(0xA85C, 'L', "LW", 1u, 4u), 0x10u);
    CHECK_EQ(call_trap(0xA85C, 'L', "LW", 0x100u, (uint32_t)-4), 0x10u);
    CHECK_EQ(call_trap(0xA85C, 'L', "LW", 0x80000000u, (uint32_t)-1), 0x40000000u);
    CHECK_EQ(call_trap(0xA85C, 'L', "LW", 0x12345678u, 32u), 0x12345678u);
    CHECK_EQ(call_trap(0xA85C, 'L', "LW", 0x40u, (uint32_t)-35), 0x8u);
}

static void call_xout_trap(uint32_t op, uint32_t out, const char *sig, ...) {
    uint32_t save = cpu.a[7];
    va_list ap;
    va_start(ap, sig);
    PUSH32(out);
    for (int i = 0; sig[i]; i++) {
        uint32_t v = va_arg(ap, uint32_t);
        if (sig[i] == 'L') PUSH32(v);
        else PUSH16(v & 0xFFFFu);
    }
    va_end(ap);
    TRAP(op);
    cpu.a[7] = save;
}

static void test_long_mul(void) {
    uint32_t out = mm_new_ptr(8);
    memset(mem + out, 0, 8);
    call_trap(0xA867, 'V', "LLL", (uint32_t)-3, 7u, out);
    CHECK_EQ(RD32(out), 0xFFFFFFFFu);
    CHECK_EQ(RD32(out + 4), 0xFFFFFFEBu);
    call_trap(0xA867, 'V', "LLL", 0x40000000u, 4u, out);
    CHECK_EQ(RD32(out), 1u);
    CHECK_EQ(RD32(out + 4), 0u);
    mm_dispose_ptr(out);
}

static void test_fixed_conversions(void) {
    CHECK_EQ(call_trap(0xA83F, 'L', "L", 7u), 0x00070000u);
    CHECK_EQ(call_trap(0xA83F, 'L', "L", (uint32_t)-7), 0xFFF90000u);
    CHECK_EQ(call_trap(0xA83F, 'L', "L", 32768u), 0x7FFFFFFFu);
    CHECK_EQ(call_trap(0xA83F, 'L', "L", (uint32_t)-32769), 0x80000000u);

    CHECK_EQ((int32_t)call_trap(0xA840, 'L', "L", 0x00028000u), 3);
    CHECK_EQ((int32_t)call_trap(0xA840, 'L', "L", 0xFFFD8000u), -3);
    CHECK_EQ((int32_t)call_trap(0xA840, 'L', "L", 0x00027FFFu), 2);
    CHECK_EQ((int32_t)call_trap(0xA840, 'L', "L", 0xFFFD8001u), -2);

    CHECK_EQ((int16_t)call_trap(0xA86C, 'W', "L", 0x00048000u), 5);
    CHECK_EQ((int16_t)call_trap(0xA86C, 'W', "L", 0xFFFC8000u), -3);
    CHECK_EQ((int16_t)call_trap(0xA86C, 'W', "L", 0x7FFFFFFFu), 32767);
    CHECK_EQ((int16_t)call_trap(0xA86C, 'W', "L", 0x80000000u), -32768);

    CHECK_EQ(call_trap(0xA841, 'L', "L", 0x00010000u), 0x40000000u);
    CHECK_EQ(call_trap(0xA841, 'L', "L", 0x00018000u), 0x60000000u);
    CHECK_EQ(call_trap(0xA841, 'L', "L", 0xFFFF0000u), 0xC0000000u);
    CHECK_EQ(call_trap(0xA841, 'L', "L", 0x00020000u), 0x7FFFFFFFu);
    CHECK_EQ(call_trap(0xA841, 'L', "L", 0xFFFE0000u), 0x80000000u);

    CHECK_EQ(call_trap(0xA842, 'L', "L", 0x40000000u), 0x00010000u);
    CHECK_EQ(call_trap(0xA842, 'L', "L", 0x20000000u), 0x00008000u);
    CHECK_EQ(call_trap(0xA842, 'L', "L", 0xC0000000u), 0xFFFF0000u);
    CHECK_EQ(call_trap(0xA842, 'L', "L", 0x7FFFFFFFu), 0x00020000u);
    CHECK_EQ(call_trap(0xA842, 'L', "L", 0x00001FFFu), 0u);
    CHECK_EQ(call_trap(0xA842, 'L', "L", 0x00002000u), 1u);
}

static void test_fixed_arithmetic(void) {
    CHECK_EQ(call_trap(0xA869, 'L', "WW", 1u, 2u), 0x00008000u);
    CHECK_EQ(call_trap(0xA869, 'L', "WW", 2u, 3u), 0x0000AAABu);
    CHECK_EQ(call_trap(0xA869, 'L', "WW", (uint32_t)-1, 4u), 0xFFFFC000u);
    CHECK_EQ(call_trap(0xA869, 'L', "WW", 1u, 0u), 0x7FFFFFFFu);
    CHECK_EQ(call_trap(0xA869, 'L', "WW", (uint32_t)-1, 0u), 0x80000000u);
    CHECK_EQ(call_trap(0xA869, 'L', "WW", 0u, 0u), 0x7FFFFFFFu);

    CHECK_EQ(call_trap(0xA868, 'L', "LL", 0x00018000u, 0x00020000u), 0x00030000u);
    CHECK_EQ(call_trap(0xA868, 'L', "LL", 0x00010000u, 0x12345678u), 0x12345678u);
    CHECK_EQ(call_trap(0xA868, 'L', "LL", 0x7FFFFFFFu, 0x7FFFFFFFu), 0x7FFFFFFFu);
    CHECK_EQ(call_trap(0xA868, 'L', "LL", 0x7FFFFFFFu, 0x80000000u), 0x80000000u);
    CHECK_EQ(call_trap(0xA868, 'L', "LL", 1u, 0x8000u), 1u);
    CHECK_EQ(call_trap(0xA868, 'L', "LL", 1u, 0x7FFFu), 0u);
#if RT_CPU_PPC
    CHECK_EQ((int32_t)call_trap(0xA868, 'L', "LL", (uint32_t)-3, 0x8000u), -1);
#else
    CHECK_EQ((int32_t)call_trap(0xA868, 'L', "LL", (uint32_t)-3, 0x8000u), -2);
#endif

    CHECK_EQ(call_trap(0xA84D, 'L', "LL", 0x00030000u, 0x00020000u), 0x00018000u);
    CHECK_EQ(call_trap(0xA84D, 'L', "LL", 0x00010000u, 0x00030000u), 0x00005555u);
    CHECK_EQ(call_trap(0xA84D, 'L', "LL", 0x00020000u, 0x00030000u), 0x0000AAABu);
    CHECK_EQ(call_trap(0xA84D, 'L', "LL", 0xFFFF0000u, 0x00020000u), 0xFFFF8000u);
    CHECK_EQ(call_trap(0xA84D, 'L', "LL", 0x7FFFFFFFu, 0x00008000u), 0x7FFFFFFFu);
    CHECK_EQ(call_trap(0xA84D, 'L', "LL", 0x00010000u, 0u), 0x7FFFFFFFu);
    CHECK_EQ(call_trap(0xA84D, 'L', "LL", 0xFFFF0000u, 0u), 0x80000000u);
    CHECK_EQ(call_trap(0xA84D, 'L', "LL", 0u, 0u), 0x7FFFFFFFu);

    CHECK_EQ(call_trap(0xA84A, 'L', "LL", 0x40000000u, 0x20000000u), 0x20000000u);
    CHECK_EQ(call_trap(0xA84A, 'L', "LL", 0x7FFFFFFFu, 0x7FFFFFFFu), 0x7FFFFFFFu);
    CHECK_EQ(call_trap(0xA84A, 'L', "LL", 0x80000000u, 0x80000000u), 0x7FFFFFFFu);
    CHECK_EQ(call_trap(0xA84A, 'L', "LL", 0x80000000u, 0x7FFFFFFFu), 0x80000000u);

    CHECK_EQ(call_trap(0xA84B, 'L', "LL", 0x40000000u, 0x20000000u), 0x7FFFFFFFu);
    CHECK_EQ(call_trap(0xA84B, 'L', "LL", 0x20000000u, 0x40000000u), 0x20000000u);
    CHECK_EQ(call_trap(0xA84B, 'L', "LL", 0x40000000u, 0u), 0x7FFFFFFFu);
}

static void test_fract_sqrt_trig_and_atan(void) {
    CHECK_EQ(call_trap(0xA849, 'L', "L", 0x40000000u), 0x40000000u);
    CHECK_EQ(call_trap(0xA849, 'L', "L", 0x10000000u), 0x20000000u);
    CHECK_EQ(call_trap(0xA849, 'L', "L", 0u), 0u);
    CHECK_EQ(call_trap(0xA849, 'L', "L", 0x80000000u), 0x5A82799Au);
    CHECK_EQ(call_trap(0xA849, 'L', "L", 0xFFFFFFFFu), 0x80000000u);

    CHECK_EQ(call_trap(0xA848, 'L', "L", 0u), 0u);
    CHECK_EQ(call_trap(0xA847, 'L', "L", 0u), 0x40000000u);
    {
        uint32_t s = call_trap(0xA848, 'L', "L", 0x0001921Fu);              /* near pi/2 */
        uint32_t c = call_trap(0xA847, 'L', "L", 0x0003243Fu);              /* near pi */
        CHECK(s > 0x3FFFE000u && s <= 0x40000000u);
        CHECK((int32_t)c < (int32_t)0xC0000800u && (int32_t)c >= (int32_t)0xBFFFE000u);
    }

    CHECK_EQ(call_trap(0xA818, 'L', "LL", 1u, 1u), 0x0000C910u);
    CHECK_EQ(call_trap(0xA818, 'L', "LL", 1u, 0u), 0u);
    CHECK(call_trap(0xA818, 'L', "LL", 0u, 1u) > 0x00019000u);
    CHECK_EQ(call_trap(0xA818, 'L', "LL", (uint32_t)-1, 0u), 0x00032440u);
    CHECK_EQ(call_trap(0xA818, 'L', "LL", 0x80000000u, 0u), 234019u);
}

static void wr_ext80(uint32_t p, uint16_t se, uint64_t mantissa) {
    WR16(p, se);
    WR32(p + 2, (uint32_t)(mantissa >> 32));
    WR32(p + 6, (uint32_t)mantissa);
}

static void check_ext80(uint32_t p, uint16_t se, uint64_t mantissa) {
    CHECK_EQ(RD16(p), se);
    CHECK_EQ(RD32(p + 2), (uint32_t)(mantissa >> 32));
    CHECK_EQ(RD32(p + 6), (uint32_t)mantissa);
}

static void test_extended_conversions(void) {
    uint32_t x = mm_new_ptr(16);
    memset(mem + x, 0, 16);

    call_xout_trap(0xA843, x, "L", 0x00018000u);
    check_ext80(x, 0x3FFF, 0xC000000000000000ULL);
    CHECK_EQ(call_trap(0xA844, 'L', "L", x), 0x00018000u);

    call_xout_trap(0xA845, x, "L", 0x20000000u);
    check_ext80(x, 0x3FFE, 0x8000000000000000ULL);
    CHECK_EQ(call_trap(0xA846, 'L', "L", x), 0x20000000u);

    wr_ext80(x, 0x400E, 0x8000000000000000ULL);                              /* 32768.0 */
    CHECK_EQ(call_trap(0xA844, 'L', "L", x), 0x7FFFFFFFu);
    wr_ext80(x, 0xC000, 0x8000000000000000ULL);                              /* -2.0 */
    CHECK_EQ(call_trap(0xA846, 'L', "L", x), 0x80000000u);

    mm_dispose_ptr(x);
}

static void test_packbits(void) {
    uint32_t src = mm_new_ptr(512), dst = mm_new_ptr(512);
    uint32_t srcvar = mm_new_ptr(4), dstvar = mm_new_ptr(4);

    memcpy(mem + src, "abcdef", 6);
    memset(mem + dst, 0, 32);
    WR32(srcvar, src);
    WR32(dstvar, dst);
    call_trap(0xA8CF, 'V', "LLW", srcvar, dstvar, 6u);
    CHECK_EQ(RD32(srcvar), src + 6);
    CHECK_EQ(RD32(dstvar), dst + 7);
    CHECK_EQ(RD8(dst), 5u);
    CHECK(memcmp(mem + dst + 1, "abcdef", 6) == 0);

    memcpy(mem + src, "AAAA", 4);
    memset(mem + dst, 0, 32);
    WR32(srcvar, src);
    WR32(dstvar, dst);
    call_trap(0xA8CF, 'V', "LLW", srcvar, dstvar, 4u);
    CHECK_EQ(RD32(srcvar), src + 4);
    CHECK_EQ(RD32(dstvar), dst + 2);
    CHECK_EQ(RD8(dst), 253u);
    CHECK_EQ(RD8(dst + 1), 'A');

    memcpy(mem + src, "abccccd", 7);
    memset(mem + dst, 0, 32);
    WR32(srcvar, src);
    WR32(dstvar, dst);
    call_trap(0xA8CF, 'V', "LLW", srcvar, dstvar, 7u);
    CHECK_EQ(RD32(dstvar), dst + 7);
    CHECK_EQ(RD8(dst), 1u);
    CHECK_EQ(RD8(dst + 1), 'a');
    CHECK_EQ(RD8(dst + 2), 'b');
    CHECK_EQ(RD8(dst + 3), 253u);
    CHECK_EQ(RD8(dst + 4), 'c');
    CHECK_EQ(RD8(dst + 5), 0u);
    CHECK_EQ(RD8(dst + 6), 'd');

    memcpy(mem + src, "aabb", 4);
    memset(mem + dst, 0, 32);
    WR32(srcvar, src);
    WR32(dstvar, dst);
    call_trap(0xA8CF, 'V', "LLW", srcvar, dstvar, 4u);
    CHECK_EQ(RD32(dstvar), dst + 5);
    CHECK_EQ(RD8(dst), 3u);
    CHECK(memcmp(mem + dst + 1, "aabb", 4) == 0);

    for (int i = 0; i < 129; i++) WR8(src + i, (uint32_t)(i + 1));
    memset(mem + dst, 0, 160);
    WR32(srcvar, src);
    WR32(dstvar, dst);
    call_trap(0xA8CF, 'V', "LLW", srcvar, dstvar, 129u);
    CHECK_EQ(RD32(srcvar), src + 129);
    CHECK_EQ(RD32(dstvar), dst + 131);
    CHECK_EQ(RD8(dst), 127u);
    CHECK_EQ(RD8(dst + 1), 1u);
    CHECK_EQ(RD8(dst + 128), 128u);
    CHECK_EQ(RD8(dst + 129), 0u);
    CHECK_EQ(RD8(dst + 130), 129u);

    mm_dispose_ptr(src);
    mm_dispose_ptr(dst);
    mm_dispose_ptr(srcvar);
    mm_dispose_ptr(dstvar);
}

static void test_unpackbits(void) {
    static const uint8_t packed[] = {
        2, 'a', 'b', 'c',
        254, 'Z',
        128,
        0, 'd',
        255, 'Q'
    };
    uint32_t src = mm_new_ptr(64), dst = mm_new_ptr(64);
    uint32_t srcvar = mm_new_ptr(4), dstvar = mm_new_ptr(4);
    memcpy(mem + src, packed, sizeof packed);
    memset(mem + dst, 0, 32);
    WR32(srcvar, src);
    WR32(dstvar, dst);
    call_trap(0xA8D0, 'V', "LLW", srcvar, dstvar, 9u);
    CHECK_EQ(RD32(srcvar), src + sizeof packed);
    CHECK_EQ(RD32(dstvar), dst + 9);
    CHECK(memcmp(mem + dst, "abcZZZdQQ", 9) == 0);
    mm_dispose_ptr(src);
    mm_dispose_ptr(dst);
    mm_dispose_ptr(srcvar);
    mm_dispose_ptr(dstvar);
}

enum { QUEUE_HEAD = 2, QUEUE_TAIL = 6, QUEUE_HEADER_BYTES = 10, QUEUE_ELEMENTS = 3 };

static int16_t call_queue_trap(uint32_t op, uint32_t element, uint32_t queue) {
    A(0) = element;
    A(1) = queue;
    D(0) = 0x5555;
    TRAP(op);
    return (int16_t)D(0);
}
static int16_t enqueue(uint32_t element, uint32_t queue) { return call_queue_trap(0xA96F, element, queue); }
static int16_t dequeue(uint32_t element, uint32_t queue) { return call_queue_trap(0xA96E, element, queue); }

static uint32_t new_queue(void) {
    uint32_t queue = mm_new_ptr(QUEUE_HEADER_BYTES);
    WR16(queue, 0x1234);
    WR32(queue + QUEUE_HEAD, 0);
    WR32(queue + QUEUE_TAIL, 0);
    return queue;
}

static void new_elements(uint32_t *element) {
    for (int i = 0; i < QUEUE_ELEMENTS; i++) {
        element[i] = mm_new_ptr(8);
        WR32(element[i], 0xDEADBEEFu);
        WR32(element[i] + 4, 0xA0u + (uint32_t)i);
    }
}

static void check_queue(uint32_t queue, const uint32_t *expected, int count) {
    uint32_t at = RD32(queue + QUEUE_HEAD);
    for (int i = 0; i < count; i++) {
        CHECK_EQ(at, expected[i]);
        if (at != expected[i]) return;
        at = RD32(at);
    }
    CHECK_EQ(at, 0u);
    CHECK_EQ(RD32(queue + QUEUE_TAIL), count ? expected[count - 1] : 0u);
    CHECK_EQ(RD16(queue), 0x1234u);
}

static void test_enqueue(void) {
    uint32_t queue = new_queue(), e[QUEUE_ELEMENTS];
    new_elements(e);
    for (int i = 0; i < QUEUE_ELEMENTS; i++) {
        CHECK_EQ(enqueue(e[i], queue), 0);
        check_queue(queue, e, i + 1);
    }
    for (int i = 0; i < QUEUE_ELEMENTS; i++) {
        CHECK_EQ(RD32(e[i] + 4), 0xA0u + (uint32_t)i);
        mm_dispose_ptr(e[i]);
    }
    mm_dispose_ptr(queue);
}

static void test_dequeue(void) {
    for (int removed = 0; removed < QUEUE_ELEMENTS; removed++) {
        uint32_t queue = new_queue(), e[QUEUE_ELEMENTS], left[QUEUE_ELEMENTS];
        int count = 0;
        new_elements(e);
        for (int i = 0; i < QUEUE_ELEMENTS; i++) {
            enqueue(e[i], queue);
            if (i != removed) left[count++] = e[i];
        }
        CHECK_EQ(dequeue(e[removed], queue), 0);
        check_queue(queue, left, count);

        CHECK_EQ(dequeue(e[removed], queue), -1); /* qErr: no longer in the queue */
        check_queue(queue, left, count);

        CHECK_EQ(enqueue(e[removed], queue), 0);
        left[count++] = e[removed];
        check_queue(queue, left, count);

        for (int i = 0; i < QUEUE_ELEMENTS; i++) mm_dispose_ptr(e[i]);
        mm_dispose_ptr(queue);
    }
}

static void test_dequeue_only_element(void) {
    uint32_t queue = new_queue(), e[QUEUE_ELEMENTS];
    new_elements(e);
    CHECK_EQ(dequeue(e[0], queue), -1);
    check_queue(queue, NULL, 0);
    enqueue(e[0], queue);
    CHECK_EQ(dequeue(e[0], queue), 0);
    check_queue(queue, NULL, 0);
    for (int i = 0; i < QUEUE_ELEMENTS; i++) mm_dispose_ptr(e[i]);
    mm_dispose_ptr(queue);
}

static void test_dequeue_while_walking(void) {
    uint32_t queue = new_queue(), e[QUEUE_ELEMENTS];
    int visited = 0;
    new_elements(e);
    for (int i = 0; i < QUEUE_ELEMENTS; i++) enqueue(e[i], queue);
    for (uint32_t at = RD32(queue + QUEUE_HEAD); at && visited < QUEUE_ELEMENTS; at = RD32(at)) {
        CHECK_EQ(at, e[visited]);
        visited++;
        CHECK_EQ(dequeue(at, queue), 0);
    }
    CHECK_EQ(visited, QUEUE_ELEMENTS);
    check_queue(queue, NULL, 0);
    for (int i = 0; i < QUEUE_ELEMENTS; i++) mm_dispose_ptr(e[i]);
    mm_dispose_ptr(queue);
}

enum {
    cmpString = 0xA03C,
    ignoreMarks = 0x0200,
    caseSensitive = 0x0400,
    getToolTrapAddress = 0xA746,
    waitNextEvent = 0xA860,
    newWindow = 0xA913,
    unimplemented = 0xA89F,
    noSuchToolTrap = 0xABFE,
};

static uint32_t compare_strings(uint32_t op, const char *a, const char *b) {
    uint32_t pa = mm_new_ptr(64), pb = mm_new_ptr(64);
    memcpy(mem + pa, a, strlen(a));
    memcpy(mem + pb, b, strlen(b));
    cpu.a[0] = pa;
    cpu.a[1] = pb;
    cpu.d[0] = (uint32_t)strlen(a) << 16 | (uint32_t)strlen(b);
    TRAP(op);
    mm_dispose_ptr(pa);
    mm_dispose_ptr(pb);
    return cpu.d[0];
}

static void test_compare_strings(void) {
    static const uint32_t marks[] = {0, ignoreMarks};
    for (int i = 0; i < 2; i++) {
        uint32_t loose = cmpString | marks[i], strict = loose | caseSensitive;
        CHECK_EQ(compare_strings(loose, "Hello", "hELLO"), 0);
        CHECK_EQ(compare_strings(strict, "Hello", "hELLO"), 1);
        CHECK_EQ(compare_strings(strict, "Hello", "Hello"), 0);
        CHECK_EQ(compare_strings(loose, "abc", "abd"), 1);
        CHECK_EQ(compare_strings(loose, "abd", "abc"), 1);
        CHECK_EQ(compare_strings(loose, "abc", "abcd"), 1);
        CHECK_EQ(compare_strings(loose, "", ""), 0);
    }
}

#if RT_CPU_PPC
static int import_index(const char *name) {
    for (int i = 0; i < rt_import_count; i++)
        if (!strcmp(rt_import_names[i], name)) return i;
    return -1;
}

static void test_ppc_imports(void) {
    CHECK(import_index("BitShift") >= 0);
    ppc.r[3] = 0x100;
    ppc.r[4] = (uint32_t)-4;
    ppc_call_import((unsigned)import_index("BitShift"));
    CHECK_EQ(ppc.r[3], 0x10u);

    uint32_t out = mm_new_ptr(16);
    memset(mem + out, 0, 16);
    ppc.r[3] = (uint32_t)-3;
    ppc.r[4] = 7;
    ppc.r[5] = out;
    ppc_call_import((unsigned)import_index("LongMul"));
    CHECK_EQ(RD32(out), 0xFFFFFFFFu);
    CHECK_EQ(RD32(out + 4), 0xFFFFFFEBu);

    ppc.r[3] = 0x00030000u;
    ppc.r[4] = 0x00020000u;
    ppc_call_import((unsigned)import_index("FixDiv"));
    CHECK_EQ(ppc.r[3], 0x00018000u);

    ppc.r[3] = 0xFFFC8000u;
    ppc_call_import((unsigned)import_index("FixRound"));
    CHECK_EQ((int32_t)ppc.r[3], -3);

    ppc.r[3] = 0x00018000u;
    ppc_call_import((unsigned)import_index("Fix2X"));
    CHECK(ppc_fd(1) == 1.5);
    ppc_call_import((unsigned)import_index("X2Fix"));
    CHECK_EQ(ppc.r[3], 0x00018000u);

    ppc.r[3] = 0x20000000u;
    ppc_call_import((unsigned)import_index("Frac2X"));
    CHECK(ppc_fd(1) == 0.5);
    ppc_call_import((unsigned)import_index("X2Frac"));
    CHECK_EQ(ppc.r[3], 0x20000000u);

    uint32_t src = mm_new_ptr(64), dst = mm_new_ptr(64);
    uint32_t srcvar = mm_new_ptr(4), dstvar = mm_new_ptr(4);
    memcpy(mem + src, "AAAA", 4);
    memset(mem + dst, 0, 32);
    WR32(srcvar, src);
    WR32(dstvar, dst);
    ppc.r[3] = srcvar;
    ppc.r[4] = dstvar;
    ppc.r[5] = 4;
    ppc_call_import((unsigned)import_index("PackBits"));
    CHECK_EQ(RD32(dstvar), dst + 2);
    CHECK_EQ(RD8(dst), 253u);
    CHECK_EQ(RD8(dst + 1), 'A');

    memset(mem + src, 0, 16);
    WR32(srcvar, dst);
    WR32(dstvar, src);
    ppc.r[3] = srcvar;
    ppc.r[4] = dstvar;
    ppc.r[5] = 4;
    ppc_call_import((unsigned)import_index("UnpackBits"));
    CHECK_EQ(RD32(dstvar), src + 4);
    CHECK(memcmp(mem + src, "AAAA", 4) == 0);

    mm_dispose_ptr(src);
    mm_dispose_ptr(dst);
    mm_dispose_ptr(srcvar);
    mm_dispose_ptr(dstvar);
    mm_dispose_ptr(out);
}
#endif

#if RT_CPU_PPC
static uint32_t call_import(const char *name, int count, ...) {
    int index = import_index(name);
    CHECK(index >= 0);
    if (index < 0 || !ppc_import_is_bound(name)) {
        fprintf(stderr, "FAIL: import %s is not bound\n", name);
        failures++;
        return 0xDEADBEEFu;
    }
    va_list ap;
    va_start(ap, count);
    for (int i = 0; i < count; i++) {
        uint32_t v = va_arg(ap, uint32_t);
        if (i < 8) ppc.r[3 + i] = v;
        else WR32(ppc.r[1] + 24 + 4 * (uint32_t)i, v);
    }
    va_end(ap);
    ppc_call_import((unsigned)index);
    return ppc.r[3];
}
#define CALL0(name) call_import(name, 0)
#define CALL(name, ...) call_import(name, (int)(sizeof((uint32_t[]){__VA_ARGS__}) / sizeof(uint32_t)), __VA_ARGS__)

static uint32_t new_pstring(const char *text) {
    uint32_t p = mm_new_ptr(256);
    c_to_pstr(text, p);
    return p;
}

static void test_memory_imports(void) {
    uint32_t h = CALL("NewHandleClear", 10u);
    CHECK_EQ(CALL("GetHandleSize", h), 10);
    CHECK_EQ(CALL("GetHandleSize", 0u), 0);
    CALL("SetHandleSize", h, 6u);
    CHECK_EQ(CALL("GetHandleSize", h), 6);
    CHECK_EQ(CALL("RecoverHandle", deref(h)), h);

    uint32_t text = mm_new_ptr(8), out = mm_new_ptr(4);
    memcpy(mem + text, "abcdefgh", 8);
    CHECK_EQ(CALL("GetPtrSize", text), 8);
    CHECK_EQ(CALL("PtrToHand", text, out, 3u), 0);
    uint32_t copy = RD32(out);
    CHECK_EQ(mm_handle_size(copy), 3);
    CHECK_EQ(CALL("PtrAndHand", text, copy, 2u), 0);
    CHECK(!memcmp(mem + deref(copy), "abcab", 5));
    CHECK_EQ(CALL("HandAndHand", copy, h), 0);
    CHECK_EQ(mm_handle_size(h), 11);
    CHECK_EQ(CALL("Munger", copy, 0u, text + 1, 2u, text + 4, 3u), 4);
    CHECK_EQ(mm_handle_size(copy), 6);
    CHECK(!memcmp(mem + deref(copy), "aefgab", 6));
    CALL("TempNewHandle", 20u, out);
    CHECK_EQ(mm_handle_size(ppc.r[3]), 20);
    WR16(LM_ResErr, 0);
    CHECK_EQ((int32_t)CALL("GetResourceSizeOnDisk", h), -1);
    CHECK_EQ((int16_t)RD16(LM_ResErr), -192);
}

static void test_system_imports(void) {
    uint32_t lower = new_pstring("abc"), upper = new_pstring("ABC"), out = mm_new_ptr(32);
    CHECK_EQ(CALL("EqualString", lower, upper, 0u, 1u), 1);
    CHECK_EQ(CALL("EqualString", lower, upper, 1u, 1u), 0);
    CHECK_EQ((int32_t)CALL("RelString", upper, lower, 1u, 1u), -1);
    CALL("UpperString", lower, 0u);
    CHECK_EQ(CALL("EqualString", lower, upper, 1u, 1u), 1);
    CHECK_EQ(CALL("p2cstr", lower), lower);
    CHECK(!strcmp((char *)mem + lower, "ABC"));
    CHECK_EQ(CALL("c2pstr", lower), lower);
    CHECK_EQ(RD8(lower), 3);

    CHECK_EQ(CALL("SysEnvirons", 1u, out), 0);
    CHECK_EQ(RD16(out + 4), 0x0700);
    CHECK_EQ(CALL("StripAddress", 0x12345678u), 0x12345678);
    CALL("SecondsToDate", 0u, out);
    CHECK_EQ(RD16(out), 1904);
    CALL("GetTime", out);
    CHECK(RD16(out) >= 1904);

    enum { WaitNextEventTrap = 0xA860, UnimplementedTrap = 0xA89F, ToolTrap = 1 };
    uint32_t absent = CALL("NGetTrapAddress", UnimplementedTrap, ToolTrap);
    CHECK(CALL("NGetTrapAddress", WaitNextEventTrap, ToolTrap) != absent);
    CHECK_EQ(CALL("NGetTrapAddress", 0xAAFFu, ToolTrap), absent);
    CHECK_EQ(CALL("GetToolTrapAddress", WaitNextEventTrap), CALL("GetToolboxTrapAddress", WaitNextEventTrap));
    CHECK_EQ(CALL("GetOSTrapAddress", 0xA0FFu), absent);

    CHECK_EQ(CALL("PostEvent", (uint32_t)evKeyDown, 0x1234u), 0);
    CHECK_EQ(CALL("GetOSEvent", 1u << evKeyDown, out), 1);
    CHECK_EQ(RD32(out + 2), 0x1234);
    CHECK_EQ(CALL("GetOSEvent", 1u << evKeyDown, out), 0);
}

static void test_text_case_imports(void) {
    static const char *const names[] = {"LowercaseText", "UppercaseText", "StripDiacritics", "UppercaseStripDiacritics"};
    static const char *const expected[] = {"a\x8E" "b", "A\x83" "B", "aEB", "AEB"};
    uint32_t text = mm_new_ptr(8);
    for (int i = 0; i < 4; i++) {
        memcpy(mem + text, "a\x83" "B", 3);
        CALL(names[i], text, 3u, 0u);
        CHECK(!memcmp(mem + text, expected[i], 3));
    }
}

static void test_launch_import(void) {
    enum { launchBlockID = 6, launchControlFlags = 14, extendedBlock = 0x4C43, launchContinue = 0x4000 };
    uint32_t block = mm_new_ptr(64);
    memset(mem + block, 0, 64);
    WR16(block + launchBlockID, extendedBlock);
    WR16(block + launchControlFlags, launchContinue);
    CHECK_EQ((int32_t)CALL("LaunchApplication", block), -43);
}

static void test_date_and_alias_imports(void) {
    enum { asiVolumeName = -1, longDate = 1 };
    uint32_t out = mm_new_ptr(256), alias = mm_new_ptr(4);
    CALL("DateString", 0u, (uint32_t)longDate, out, 0u);
    CHECK_EQ(memcmp(mem + out, "\x17" "Friday, January 1, 1904", 24), 0);
    CALL("TimeString", 0u, 0u, out, 0u);
    CHECK_EQ(memcmp(mem + out, "\x08" "12:00 AM", 9), 0);
    CHECK_EQ(CALL("NewAliasMinimalFromFullPath", 14u, new_pstring("Elsewhere:file") + 1, 0u, 0u, alias), 0);
    CHECK_EQ(CALL("GetAliasInfo", RD32(alias), (uint32_t)asiVolumeName, out), 0);
    CHECK_EQ(memcmp(mem + out, "\x09" "Elsewhere", 10), 0);
}

static void test_window_and_menu_imports(void) {
    enum { documentProc = 0, FRONT = -1 };
    uint32_t bounds = mm_new_ptr(8), title = new_pstring("bridge"), out = mm_new_ptr(256);
    wr_rect(bounds, mkrect(60, 20, 160, 220));
    uint32_t w = CALL("NewWindow", 0u, bounds, title, 1u, documentProc, (uint32_t)FRONT, 1u, 0xCAFEu);
    CHECK_EQ(CALL("GetWRefCon", w), 0xCAFE);
    CHECK(RD8(w + W_VISIBLE) != 0);
    CALL("GetWTitle", w, out);
    CHECK(pstr_eq_ci(out, "bridge"));
    CALL("GetCWMgrPort", out);
    CHECK(RD32(out) != 0);
    CHECK_EQ(CALL("PinRect", bounds, 0u), 60u << 16 | 20u);

    uint32_t menu = CALL("NewMenu", 200u, title);
    CALL("AppendMenu", menu, new_pstring("One;Two"));
    CHECK_EQ(CALL("CountMenuItems", menu), 2);
    CALL("SetItemMark", menu, 2u, 0x12u);
    CALL("GetItemMark", menu, 2u, out);
    CHECK_EQ(RD16(out), 0x12);
    CALL("DisposeMenu", menu);

}

static void test_selector_imports(void) {
    uint32_t window = wm_front(), view = mm_new_ptr(8), data = mm_new_ptr(8), text = mm_new_ptr(8), out = mm_new_ptr(16);
    qd_set_port(window);
    wr_rect(view, mkrect(0, 0, 40, 100));
    wr_rect(data, mkrect(0, 0, 0, 1));
    memcpy(mem + text, "row text", 8);
    uint32_t list = CALL("LNew", view, data, 0u, 0u, window, 0u, 0u, 0u, 1u);
    CHECK(list != 0);
    CHECK_EQ(CALL("LAddRow", 3u, 0u, list), 0);
    CHECK_EQ(CALL("LAddRow", 1u, 3u, list), 3);
    uint32_t cell = 2u << 16;
    CALL("LSetCell", text, 8u, cell, list);
    WR16(out, 8);
    CALL("LGetCell", out + 4, out, cell, list);
    CHECK_EQ(RD16(out), 8);
    CHECK(!memcmp(mem + out + 4, "row text", 8));
    WR32(out, cell);
    CHECK_EQ(CALL("LGetSelect", 0u, out, list), 0);
    CALL("LSetSelect", 1u, cell, list);
    CHECK_EQ(CALL("LGetSelect", 0u, out, list), 1);
    CALL("LDispose", list);

    uint32_t te = CALL("TENew", view, view);
    CALL("TEInsert", text, 8u, te);
    CALL("TEKey", (uint32_t)'!', te);
    CHECK_EQ(mm_handle_size(CALL("TEGetText", te)), 9);
    CHECK(CALL("TEGetHeight", 1u, 0u, te) > 0);

    CHECK_EQ(CALL("FontToScript", 3u), 0);
    CHECK_EQ(CALL("GetScriptVariable", 0u, 14u), 3);
    CHECK_EQ(CALL0("FlushFonts"), 0);
    CALL("SetPreserveGlyph", 1u);
    CHECK_EQ(CALL0("GetPreserveGlyph"), 1);
    CHECK_EQ(CALL("SndManagerStatus", 6u, out), 0);
    CHECK_EQ(RD16(out), 100);

    CHECK_EQ(CALL("GetCurrentProcess", out), 0);
    CHECK_EQ(CALL("SameProcess", out, out, out + 8), 0);
    CHECK_EQ(RD8(out + 8), 1);
}

static uint32_t routine_descriptor(uint32_t code) {
    uint32_t descriptor = mm_new_ptr(8);
    WR32(descriptor, code);
    WR32(descriptor + 4, 0);
    return descriptor;
}

static void test_param_block_imports(void) {
    enum { controlErr = -17, ioCompletion = 12, ioResult = 16 };
    uint32_t pb = mm_new_ptr(80);
    memset(mem + pb, 0, 80);
    WR32(pb + ioCompletion, routine_descriptor(COMPLETION_CODE));
    CHECK_EQ((int32_t)CALL("PBControlSync", pb), controlErr);
    CHECK_EQ((int16_t)RD16(pb + ioResult), controlErr);
    tasks_pump();
    CHECK_EQ(completed_param_block, 0);
    CHECK_EQ((int32_t)CALL("PBControlAsync", pb), controlErr);
    CHECK_EQ(completed_param_block, 0);
    tasks_pump();
    CHECK_EQ(completed_param_block, pb);
    CHECK_EQ((int32_t)CALL("Control", 5u, 1u, 0u), controlErr);

    enum { statusErr = -18, ioRefNum = 24, csCode = 26, csParam = 28, CS_PARAM_BYTES = 22 };
    uint32_t parameters = mm_new_ptr(CS_PARAM_BYTES);
    for (uint32_t i = 0; i < CS_PARAM_BYTES; i++) WR8(parameters + i, 0x40 + i);
    CHECK_EQ((int32_t)CALL("Control", (uint32_t)-6, 0x21u, parameters), controlErr);
    CHECK_EQ((int16_t)RD16(cpu.a[0] + ioRefNum), -6);
    CHECK_EQ(RD16(cpu.a[0] + csCode), 0x21);
    CHECK(!memcmp(mem + cpu.a[0] + csParam, mem + parameters, CS_PARAM_BYTES));
    CHECK_EQ((int32_t)CALL("Status", (uint32_t)-7, 0x22u, parameters), statusErr);
    CHECK_EQ((int16_t)RD16(cpu.a[0] + ioRefNum), -7);
    CHECK_EQ(RD16(cpu.a[0] + csCode), 0x22);
    CHECK_EQ(RD8(parameters + CS_PARAM_BYTES - 1), 0x40 + CS_PARAM_BYTES - 1);

    enum { TWO_WORDS_TO_LONG = 3 << 4 | 2 << 6 | 2 << 8 };
    CHECK_EQ(CALL("CallUniversalProc", routine_descriptor(SUM_CODE), TWO_WORDS_TO_LONG, 30u, 12u), 42);
    CHECK_EQ(received_words[0], 30);
    CHECK_EQ(received_words[1], 12);

    enum { WORDS_IN_D0_AND_D1_TO_LONG = 0x00061032, NINE_LONGS_THINK_C = 0x00FFFFF5 };
    CHECK_EQ(CALL("CallUniversalProc", routine_descriptor(SUM_CODE), WORDS_IN_D0_AND_D1_TO_LONG, 7u, 8u), 15);
    CHECK_EQ(CALL("CallUniversalProc", routine_descriptor(NINTH_CODE), NINE_LONGS_THINK_C, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u), 9);
}

static void test_universal_calls_to_traps(void) {
    enum {
        BitAndTrap = 0xA858, BitShiftTrap = 0xA85C, EqualPtTrap = 0xA881, SetResLoadTrap = 0xA99B, Pack0Trap = 0xA9E7,
        SoundDispatchTrap = 0xA800, GetHandleSizeTrap = 0xA025, RecoverHandleTrap = 0xA128,
        PASCAL_LONG_LONG_TO_LONG = 0x3F0, PASCAL_LONG_WORD_TO_LONG = 0x2F0, PASCAL_LONG_LONG_TO_BYTE = 0x3D0, PASCAL_BYTE = 0x40,
        STACK_WORD_SELECTOR_WORD_WORD_LONG_TO_WORD = 0x3AAE, D0_LONG_SELECTOR_TO_LONG = 0xF8,
        REGISTER_A0_TO_D0 = 0x9832, REGISTER_A0_TO_A0 = 0x9932,
        ADD_ROW = 8, SOUND_MANAGER_VERSION = 0x000C0008,
    };
    uint32_t saved_lr = ppc.lr = 0x1234u, saved_toc = ppc.r[2], saved_a7 = cpu.a[7];
    CHECK_EQ(CALL("CallUniversalProc", CALL("GetToolboxTrapAddress", BitAndTrap), PASCAL_LONG_LONG_TO_LONG, 0xF0F0u, 0x0FF0u), 0x00F0);
    uint32_t shift = CALL("NGetTrapAddress", BitShiftTrap, 1u);
    CHECK_EQ(CALL("CallUniversalProc", shift, PASCAL_LONG_WORD_TO_LONG, 0x100u, (uint32_t)-4), 0x10);
    uint32_t equal_points = CALL("GetToolTrapAddress", EqualPtTrap);
    CHECK_EQ(CALL("CallUniversalProc", equal_points, PASCAL_LONG_LONG_TO_BYTE, 0x00030004u, 0x00030004u), 1);
    CHECK_EQ(CALL("CallUniversalProc", equal_points, PASCAL_LONG_LONG_TO_BYTE, 0x00030004u, 0x00040003u), 0);
    uint32_t set_res_load = CALL("GetToolboxTrapAddress", SetResLoadTrap);
    CALL("CallUniversalProc", set_res_load, PASCAL_BYTE, 0u);
    CHECK_EQ(RD8(LM_ResLoad), 0);
    CALL("CallUniversalProc", set_res_load, PASCAL_BYTE, 1u);
    CHECK_EQ(RD8(LM_ResLoad), 1);

    uint32_t view = mm_new_ptr(8), data = mm_new_ptr(8);
    wr_rect(view, mkrect(0, 0, 40, 100));
    wr_rect(data, mkrect(0, 0, 0, 1));
    uint32_t list = CALL("LNew", view, data, 0u, 0u, wm_front(), 0u, 0u, 0u, 1u), pack0 = CALL("GetToolboxTrapAddress", Pack0Trap);
    CHECK_EQ(CALL("CallUniversalProc", pack0, STACK_WORD_SELECTOR_WORD_WORD_LONG_TO_WORD, ADD_ROW, 3u, 0u, list), 0);
    CHECK_EQ(CALL("CallUniversalProc", pack0, STACK_WORD_SELECTOR_WORD_WORD_LONG_TO_WORD, ADD_ROW, 1u, 3u, list), 3);
    CALL("LDispose", list);
    uint32_t sound_dispatch = CALL("GetToolboxTrapAddress", SoundDispatchTrap);
    CHECK_EQ(CALL("CallUniversalProc", sound_dispatch, D0_LONG_SELECTOR_TO_LONG, SOUND_MANAGER_VERSION), SOUND_VERSION);

    uint32_t h = mm_new_handle(6);
    CHECK_EQ(CALL("CallUniversalProc", CALL("GetOSTrapAddress", GetHandleSizeTrap), REGISTER_A0_TO_D0, h), 6);
    CHECK_EQ(CALL("CallUniversalProc", CALL("GetOSTrapAddress", RecoverHandleTrap), REGISTER_A0_TO_A0, deref(h)), h);
    CHECK_EQ(ppc.lr, saved_lr);
    CHECK_EQ(ppc.r[2], saved_toc);
    CHECK_EQ(cpu.a[7], saved_a7);
}
#endif

static uint32_t trap_table_address(uint32_t op, uint32_t trap) {
    cpu.d[0] = trap;
    TRAP(op);
    return cpu.a[0];
}

static void test_absent_traps_share_one_address(void) {
    enum { NGetToolTrap = 0xA746, NGetOSTrap = 0xA346, UnimplementedTrap = 0xA89F };
    uint32_t absent = trap_table_address(NGetToolTrap, UnimplementedTrap);
    CHECK_EQ(trap_table_address(NGetToolTrap, 0xAAFF), absent);
    CHECK_EQ(trap_table_address(NGetOSTrap, 0xA0FF), absent);
    CHECK(trap_table_address(NGetOSTrap, 0xA025) != absent);
    CHECK(trap_table_address(NGetOSTrap, 0xA260) != absent);
}

static uint32_t new_named_resource(uint32_t type, int id, const char *name) {
    uint32_t h = mm_new_handle(4), pname = mm_new_ptr(64);
    c_to_pstr(name, pname);
    call_trap(0xA9AB, 'V', "LLWL", h, type, (uint32_t)id, pname);
    return h;
}

static void test_resource_size_reports_an_unknown_handle(void) {
    uint32_t known = new_named_resource(FOURCC('T', 'e', 's', 't'), 1, "size");
    WR16(LM_ResErr, 0);
    CHECK_EQ((int32_t)call_trap(0xA9A5, 'L', "L", mm_new_handle(4)), -1);
    CHECK_EQ((int16_t)RD16(LM_ResErr), -192);
    CHECK_EQ(call_trap(0xA9A5, 'L', "L", known), 4);
    CHECK_EQ(RD16(LM_ResErr), 0);
}

static void insert_resources(uint32_t menu, uint32_t type, int after) {
#if RT_CPU_PPC
    CALL("InsertResMenu", menu, type, (uint32_t)after);
#else
    uint32_t before = cpu.a[7];
    PUSH32(menu);
    PUSH32(type);
    PUSH16((uint16_t)after);
    TRAP(0xA951);
    CHECK_EQ(cpu.a[7], before);
    cpu.a[7] = before;
#endif
}

static void check_items(uint32_t menu, int count, const char *const *expected) {
    CHECK_EQ(menu_count_items(menu), count);
    for (int i = 0; i < count; i++) {
        char text[256];
        menu_item_text(menu, i + 1, text, sizeof text);
        if (strcmp(text, expected[i])) { fprintf(stderr, "FAIL: item %d is %s, expected %s\n", i + 1, text, expected[i]); failures++; }
    }
}

static void test_insert_resource_names_into_a_menu(void) {
    uint32_t type = FOURCC('L', 'e', 'v', 'l'), title = mm_new_ptr(16), items = mm_new_ptr(32);
    const char *const names[] = {"cellar", "Attic/A;(B", ".driver", "%hidden", "", "Bridge"};
    for (int i = 0; i < 6; i++) new_named_resource(type, 128 + i, names[i]);
    c_to_pstr("Levels", title);
    c_to_pstr("One;(Two;Three", items);
    uint32_t menu = call_trap(0xA931, 'L', "WL", 300u, title);
    call_trap(0xA933, 'V', "LL", menu, items);

    insert_resources(menu, type, 1);
    check_items(menu, 6, (const char *const[]){"One", "Attic/A;(B", "Bridge", "cellar", "Two", "Three"});
    CHECK_EQ(RD32(deref(menu) + 10) & 0x7F, 0x5F);

    insert_resources(menu, type, 99);
    CHECK_EQ(menu_count_items(menu), 9);
    insert_resources(menu, FOURCC('N', 'o', 'n', 'e'), 0);
    CHECK_EQ(menu_count_items(menu), 9);
    insert_resources(menu, type, 0);
    CHECK_EQ(menu_count_items(menu), 12);
    char text[256];
    menu_item_text(menu, 1, text, sizeof text);
    CHECK(!strcmp(text, "Attic/A;(B"));
    menu_item_text(menu, 12, text, sizeof text);
    CHECK(!strcmp(text, "cellar"));
}

static void test_insert_more_resources_than_enable_flags(void) {
    uint32_t type = FOURCC('M', 'a', 'n', 'y'), title = mm_new_ptr(16), items = mm_new_ptr(32);
    for (int i = 0; i < 40; i++) {
        char name[16];
        snprintf(name, sizeof name, "Item %02d", i);
        new_named_resource(type, 128 + i, name);
    }
    c_to_pstr("Many", title);
    c_to_pstr("(Off", items);
    uint32_t menu = call_trap(0xA931, 'L', "WL", 301u, title);
    call_trap(0xA933, 'V', "LL", menu, items);
    insert_resources(menu, type, 1);
    CHECK_EQ(menu_count_items(menu), 41);
    CHECK_EQ(RD32(deref(menu) + 10), 0xFFFFFFFDu);
    insert_resources(menu, type, 35);
    CHECK_EQ(menu_count_items(menu), 81);
    CHECK_EQ(RD32(deref(menu) + 10), 0xFFFFFFFDu);
}

typedef struct { char selector[5]; uint32_t value; } GestaltAnswer;

static const GestaltAnswer model_answers[] = {
#if RT_CPU_PPC
    {"mach", 75}, {"proc", 5}, {"sysa", 2}, {"cput", 0x101}, {"fpu ", 0},
    {"addr", 7},
#else
    {"mach", 11}, {"proc", 4}, {"sysa", 1}, {"fpu ", 2},
    {"addr", 4},
#endif
    {"snd ", 0xC01}, {"vers", 1}, {"sysv", 0x0700}, {"kbd ", 4}, {"mmu ", 0}, {"vm  ", 0}, {"hdwr", 0},
    {"pgsz", 4096}, {"ram ", LAYOUT_MEM_SIZE}, {"lram", LAYOUT_MEM_SIZE}, {"rom ", 0x80000},
    {"qd  ", 0x230}, {"qdrw", 0xF}, {"clut", 1}, {"tmgr", 3}, {"te  ", 1}, {"font", 0},
    {"scri", 0x0710}, {"scr#", 1}, {"os  ", 0x70}, {"fs  ", 2}, {"fold", 1}, {"stdf", 1}, {"popu", 1}, {"rsrc", 0},
};

static uint32_t selector_code(const char *s) {
    return ((uint32_t)(uint8_t)s[0] << 24) | ((uint32_t)(uint8_t)s[1] << 16) | ((uint32_t)(uint8_t)s[2] << 8) | (uint8_t)s[3];
}

static int gestalt(const char *selector, uint32_t *value) {
#if RT_CPU_PPC
    static uint32_t response;
    if (!response) response = mm_new_ptr(4);
    ppc.r[3] = selector_code(selector);
    ppc.r[4] = response;
    ppc_call_import((unsigned)import_index("Gestalt"));
    *value = RD32(response);
    return (int32_t)ppc.r[3];
#else
    D(0) = selector_code(selector);
    TRAP(0xA1AD);
    *value = A(0);
    return (int32_t)D(0);
#endif
}

static uint32_t gestalt_value(const char *selector) {
    uint32_t value;
    CHECK_EQ(gestalt(selector, &value), 0);
    return value;
}

static void test_gestalt_describes_the_modelled_machine(void) {
    for (size_t i = 0; i < sizeof model_answers / sizeof model_answers[0]; i++) {
        uint32_t value;
        int err = gestalt(model_answers[i].selector, &value);
        if (err || value != model_answers[i].value) {
            fprintf(stderr, "FAIL Gestalt '%s' -> %d, %X, expected %X\n", model_answers[i].selector, err, value,
                    model_answers[i].value);
            failures++;
        }
    }
}

static void test_gestalt_hides_what_the_runtime_lacks(void) {
    static const char *const absent[] = {"qtim", "drag", "thds", "evnt", "icon", "help", "ppc ", "powr", "zzzz"};
    for (size_t i = 0; i < sizeof absent / sizeof absent[0]; i++) {
        uint32_t value;
        CHECK_EQ(gestalt(absent[i], &value), -5551);
        CHECK_EQ(value, 0);
    }
}

static void test_low_memory_and_sysenvirons_agree_with_gestalt(void) {
    uint32_t record = mm_new_ptr(16), system = gestalt_value("sysv");
    A(0) = record;
    D(0) = 2;
    TRAP(0xA090);
    CHECK_EQ(D(0), 0);
#if RT_CPU_PPC
    enum { machineType = 73 };
#else
    enum { envMacIIci = 9, machineType = envMacIIci };
#endif
    CHECK_EQ(RD16(record + 2), machineType);
    CHECK_EQ(RD16(record + 4), system);
    CHECK_EQ(RD16(record + 6), gestalt_value("proc"));
    CHECK_EQ(RD8(record + 8), gestalt_value("fpu ") != 0);
    CHECK_EQ(RD16(record + 12), gestalt_value("kbd "));
    CHECK_EQ(RD16(LM_SysVersion), system);
    CHECK_EQ(RD8(LM_CPUFlag), gestalt_value("proc") - 1);
    CHECK_EQ(RD32(LM_MemTop), gestalt_value("lram"));
    CHECK_EQ(RD32(LM_ROMBase) + gestalt_value("rom "), LAYOUT_MEM_SIZE);
    mm_dispose_ptr(record);
}

#if RT_CPU_PPC
static uint32_t imported_tool_trap_address(uint32_t trap) {
    ppc.r[3] = trap;
    ppc_call_import((unsigned)import_index("GetToolTrapAddress"));
    return ppc.r[3];
}

static uint32_t tool_trap_address(uint32_t trap) {
    cpu.d[0] = trap;
    TRAP(getToolTrapAddress);
    return cpu.a[0];
}

static void test_tool_trap_addresses(void) {
    uint32_t absent = imported_tool_trap_address(unimplemented);
    CHECK_EQ(imported_tool_trap_address(noSuchToolTrap), absent);
    CHECK(imported_tool_trap_address(waitNextEvent) != absent);
    CHECK(imported_tool_trap_address(newWindow) != imported_tool_trap_address(waitNextEvent));
    CHECK_EQ(imported_tool_trap_address(newWindow), tool_trap_address(newWindow));
}
#endif

static void test_script_manager(void) {
    CHECK_EQ(call_trap(0xA8B5, 'W', "L", 0x82000000u), 0);                    /* FontScript */
    CHECK_EQ(call_trap(0xA8B5, 'W', "WL", 3u, 0x82020006u), 0);               /* Font2Script */
    CHECK_EQ(call_trap(0xA8B5, 'L', "WL", 4u, 0x84020008u), 1);               /* GetEnvirons(smEnabled) */
    CHECK_EQ(call_trap(0xA8B5, 'W', "WLL", 8u, 1u, 0x8206000Au), 0);          /* SetEnvirons(smFontForce) */
    CHECK_EQ(call_trap(0xA8B5, 'L', "WL", 8u, 0x84020008u), 1);
    CHECK_EQ(call_trap(0xA8B5, 'W', "WLL", 8u, 0u, 0x8206000Au), 0);
    CHECK_EQ(call_trap(0xA8B5, 'L', "WWL", 0u, 14u, 0x8404000Cu), 3);         /* GetScript(smRoman, smScriptAppFond) */
    CHECK_EQ(call_trap(0xA8B5, 'L', "WWL", 1u, 4u, 0x8404000Cu), 0);
    CHECK_EQ(call_trap(0xA8B5, 'W', "LWL", 0u, 0u, 0x82060010u), 0);          /* CharByte */
}

int main(void) {
    rt_init(true, 1, NULL);
    test_bit_operations();
    test_long_mul();
    test_fixed_conversions();
    test_fixed_arithmetic();
    test_fract_sqrt_trig_and_atan();
    test_extended_conversions();
    test_packbits();
    test_unpackbits();
    test_enqueue();
    test_dequeue();
    test_dequeue_only_element();
    test_dequeue_while_walking();
    test_gestalt_describes_the_modelled_machine();
    test_gestalt_hides_what_the_runtime_lacks();
    test_low_memory_and_sysenvirons_agree_with_gestalt();
    test_script_manager();
    test_absent_traps_share_one_address();
    test_resource_size_reports_an_unknown_handle();
    test_insert_resource_names_into_a_menu();
    test_insert_more_resources_than_enable_flags();
    test_compare_strings();
#if RT_CPU_PPC
    test_tool_trap_addresses();
    test_ppc_imports();
    test_memory_imports();
    test_system_imports();
    test_text_case_imports();
    test_launch_import();
    test_date_and_alias_imports();
    test_window_and_menu_imports();
    test_selector_imports();
    test_param_block_imports();
    test_universal_calls_to_traps();
#endif
    if (failures)
        fprintf(stderr, "utility tests: %d failure(s)\n", failures);
    else
        printf("utility tests: ok\n");
    return failures ? 1 : 0;
}
