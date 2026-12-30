#ifndef _WIN32
#define SDL_MAIN_HANDLED 1
#include <SDL.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runtime.h"
#include "wm.h"

static int failures;
#define CHECK(cond) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)
#define CHECK_EQ(a, b) do { \
    long long _a = (long long)(a), _b = (long long)(b); \
    if (_a != _b) { fprintf(stderr, "FAIL %s:%d: %s = %lld, expected %lld\n", __FILE__, __LINE__, #a, _a, _b); failures++; } \
} while (0)

enum { SHUTDOWN_PROCS = 0x400000 };
#define SHUTDOWN_PROC(name) static void shutdown_##name(void) { shutdown_proc_called(#name); }
static void shutdown_proc_called(const char *name);
SHUTDOWN_PROC(power)
SHUTDOWN_PROC(restart)
SHUTDOWN_PROC(unmount)
SHUTDOWN_PROC(drivers)
SHUTDOWN_PROC(either)
SHUTDOWN_PROC(drivers_at_restart)
SHUTDOWN_PROC(unmount_at_power)
SHUTDOWN_PROC(removed)
const FuncEntry rt_functions[] = {
    {SHUTDOWN_PROCS, shutdown_power}, {SHUTDOWN_PROCS + 1, shutdown_restart}, {SHUTDOWN_PROCS + 2, shutdown_unmount},
    {SHUTDOWN_PROCS + 3, shutdown_drivers}, {SHUTDOWN_PROCS + 4, shutdown_either},
    {SHUTDOWN_PROCS + 5, shutdown_drivers_at_restart}, {SHUTDOWN_PROCS + 6, shutdown_unmount_at_power},
    {SHUTDOWN_PROCS + 7, shutdown_removed}};
const int rt_function_count = (int)(sizeof rt_functions / sizeof rt_functions[0]);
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
const char *const rt_import_names[] = {"KeyTranslate", "Microseconds", "DateToSeconds", "UpperString", "ReadPartialResource",
                                      "ProtectEntry", "RGB2HSL", "HSL2RGB", "Fix2SmallFract", "GetColor"};
const int rt_import_count = (int)(sizeof rt_import_names / sizeof rt_import_names[0]);
const CodeFragment rt_fragment = {0};
#else
const CodeModule rt_modules[] = {{0}};
const int rt_module_count = 0;
const uint32_t rt_jump_table_offset = 0, rt_jump_table_size = 0;
const uint32_t rt_below_a5 = 0x20000, rt_above_a5 = 0x20000;
#endif

const RtGame rt_game = {
    .name = "toolbox test",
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

static uint32_t os_trap(uint32_t op, uint32_t a0, uint32_t d0) {
    A(0) = a0;
    D(0) = d0;
    TRAP(op);
    return D(0);
}

static uint32_t pstring(const char *text) {
    uint32_t p = mm_new_ptr(256);
    c_to_pstr(text, p);
    return p;
}

static int text_is(uint32_t at, const char *text) { return !memcmp(mem + at, text, strlen(text)); }

enum { TYPE_ONE = FOURCC('T', 'S', 'T', '1'), TYPE_TWO = FOURCC('T', 'S', 'T', '2') };
enum { resourceInMemory = -188, writingPastEnd = -189, inputOutOfBounds = -190, resFNotFound = -193, resAttrErr = -198 };
enum { mapReadOnly = 0x80, mapChanged = 0x20 };

static int res_error(void) { return (int16_t)call_trap(0xA9AF, 'W', ""); }

static void add_resource(uint32_t type, int id, const char *data) {
    call_trap(0xA9AB, 'V', "LLWL", mm_new_handle_from(data, (uint32_t)strlen(data)), type, id, 0);
}

static uint32_t open_test_file(const char *name) { return call_trap(0xA997, 'W', "L", pstring(name)); }

static void test_resource_types_and_ids(void) {
    uint32_t out = mm_new_ptr(4), file = pstring("types");
    call_trap(0xA9B1, 'V', "L", file);
    uint32_t ref = call_trap(0xA997, 'W', "L", file);
    CHECK((int16_t)ref > 1);
    CHECK_EQ(call_trap(0xA81C, 'W', ""), 0);
    uint32_t types_before = call_trap(0xA99E, 'W', "");
    add_resource(TYPE_ONE, 128, "a");
    add_resource(TYPE_ONE, 130, "b");
    add_resource(TYPE_TWO, 5, "c");
    CHECK_EQ(call_trap(0xA81C, 'W', ""), 2);
    CHECK_EQ(call_trap(0xA99E, 'W', ""), types_before + 2);
    call_trap(0xA80F, 'V', "LW", out, 1);
    CHECK_EQ(RD32(out), TYPE_ONE);
    call_trap(0xA80F, 'V', "LW", out, 2);
    CHECK_EQ(RD32(out), TYPE_TWO);
    call_trap(0xA80F, 'V', "LW", out, 3);
    CHECK_EQ(RD32(out), 0);
    CHECK_EQ(call_trap(0xA810, 'W', "L", TYPE_ONE), 129);
    CHECK_EQ(call_trap(0xA9C1, 'W', "L", TYPE_ONE), 129);
    CHECK_EQ(call_trap(0xA9C1, 'W', "L", TYPE_TWO), 128);
    CHECK(call_trap(0xA80C, 'L', "LW", TYPE_TWO, 5) != 0);
    call_trap(0xA99A, 'V', "W", ref);
    CHECK_EQ(call_trap(0xA81C, 'W', ""), 0);
}

static void resource_dispatch(int selector, const char *sig, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    D(0) = (uint32_t)selector;
    call_trap(0xA822, 'V', sig, a, b, c, d);
}

static void test_resource_file_attributes(void) {
    uint32_t file = pstring("attrs");
    call_trap(0xA9B1, 'V', "L", file);
    uint32_t ref = call_trap(0xA997, 'W', "L", file);
    CHECK_EQ(call_trap(0xA9F6, 'W', "W", ref), 0);
    add_resource(TYPE_ONE, 128, "kept");
    CHECK_EQ(call_trap(0xA9F6, 'W', "W", ref), mapChanged);
    call_trap(0xA999, 'V', "W", ref);
    CHECK_EQ(call_trap(0xA9F6, 'W', "W", ref), 0);
    call_trap(0xA9F7, 'V', "WW", ref, mapReadOnly);
    add_resource(TYPE_ONE, 129, "lost");
    CHECK_EQ(call_trap(0xA9F6, 'W', "W", ref), mapReadOnly | mapChanged);
    call_trap(0xA99A, 'V', "W", ref);
    ref = open_test_file("attrs");
    CHECK(call_trap(0xA81F, 'L', "LW", TYPE_ONE, 128) != 0);
    CHECK_EQ(call_trap(0xA81F, 'L', "LW", TYPE_ONE, 129), 0);
    call_trap(0xA99A, 'V', "W", ref);
    call_trap(0xA9F6, 'W', "W", 77);
    CHECK_EQ(res_error(), resFNotFound);
}

static int file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (f) fclose(f);
    return f != NULL;
}

static void test_read_only_resource_file(void) {
    uint32_t file = pstring("locked"), buffer = mm_new_ptr(4);
    memcpy(mem + buffer, "WXYZ", 4);
    call_trap(0xA9B1, 'V', "L", file);
    uint32_t ref = open_test_file("locked");
    add_resource(TYPE_ONE, 128, "kept");
    call_trap(0xA999, 'V', "W", ref);
    call_trap(0xA9F7, 'V', "WW", ref, mapReadOnly);
    uint32_t h = call_trap(0xA81F, 'L', "LW", TYPE_ONE, 128);
    resource_dispatch(2, "LLLL", h, 0, buffer, 4);
    CHECK_EQ(res_error(), resAttrErr);
    resource_dispatch(3, "LL", h, 2, 0, 0);
    CHECK_EQ(res_error(), resAttrErr);
    CHECK_EQ(mm_handle_size(h), 4);
    memcpy(mem + deref(h), "lost", 4);
    call_trap(0xA9AA, 'V', "L", h);
    call_trap(0xA9B0, 'V', "L", h);
    CHECK_EQ(res_error(), resAttrErr);
    call_trap(0xA999, 'V', "W", ref);
    CHECK_EQ(res_error(), resAttrErr);
    call_trap(0xA99A, 'V', "W", ref);
    ref = open_test_file("locked");
    h = call_trap(0xA81F, 'L', "LW", TYPE_ONE, 128);
    CHECK(text_is(deref(h), "kept"));
    memcpy(mem + deref(h), "seen", 4);
    call_trap(0xA9AA, 'V', "L", h);
    call_trap(0xA9B0, 'V', "L", h);
    CHECK_EQ(res_error(), noErr);
    call_trap(0xA99A, 'V', "W", ref);
    ref = open_test_file("locked");
    CHECK(text_is(deref(call_trap(0xA81F, 'L', "LW", TYPE_ONE, 128)), "seen"));
    call_trap(0xA99A, 'V', "W", ref);
}

static void test_read_only_application_file(const char *data_dir) {
    enum { APPLICATION_FILE = 1 };
    char data[RT_PATH_MAX], overlay[RT_PATH_MAX + 64];
    snprintf(data, sizeof data, "%s%c%s", data_dir, RT_PATH_SEP, rt_game.name);
    host_resource_sidecar_path(data, overlay, sizeof overlay);
    CHECK_EQ(call_trap(0xA994, 'W', ""), APPLICATION_FILE);
    call_trap(0xA9F7, 'V', "WW", APPLICATION_FILE, mapReadOnly);
    add_resource(TYPE_TWO, 900, "own");
    uint32_t h = call_trap(0xA81F, 'L', "LW", TYPE_TWO, 900);
    call_trap(0xA9B0, 'V', "L", h);
    CHECK_EQ(res_error(), resAttrErr);
    call_trap(0xA999, 'V', "W", APPLICATION_FILE);
    CHECK_EQ(res_error(), resAttrErr);
    rsrc_keep_app_changes();
    CHECK(!file_exists(overlay));
    call_trap(0xA9F7, 'V', "WW", APPLICATION_FILE, 0);
    rsrc_keep_app_changes();
    CHECK(file_exists(overlay));
    call_trap(0xA9AD, 'V', "L", h);
}

static void test_partial_resources(void) {
    uint32_t file = pstring("partial"), buffer = mm_new_ptr(16);
    call_trap(0xA9B1, 'V', "L", file);
    uint32_t ref = call_trap(0xA997, 'W', "L", file);
    add_resource(TYPE_ONE, 128, "0123456789");
    call_trap(0xA99A, 'V', "W", ref);
    ref = open_test_file("partial");
    call_trap(0xA99B, 'V', "B", 0);
    uint32_t h = call_trap(0xA81F, 'L', "LW", TYPE_ONE, 128);
    CHECK_EQ(deref(h), 0);
    CHECK_EQ(call_trap(0xA9A5, 'L', "L", h), 10);
    CHECK_EQ(call_trap(0xA821, 'L', "L", h), 10);
    resource_dispatch(1, "LLLL", h, 3, buffer, 4);
    CHECK_EQ(res_error(), noErr);
    CHECK(text_is(buffer, "3456"));
    resource_dispatch(1, "LLLL", h, 8, buffer, 4);
    CHECK_EQ(res_error(), inputOutOfBounds);
    memcpy(mem + buffer, "WXYZ", 4);
    resource_dispatch(2, "LLLL", h, 8, buffer, 4);
    CHECK_EQ(res_error(), writingPastEnd);
    CHECK_EQ(call_trap(0xA821, 'L', "L", h), 12);
    resource_dispatch(3, "LL", h, 11, 0, 0);
    CHECK_EQ(res_error(), noErr);
    call_trap(0xA99B, 'V', "B", 1);
    call_trap(0xA9A2, 'V', "L", h);
    CHECK(text_is(deref(h), "01234567WXY"));
    resource_dispatch(1, "LLLL", h, 0, buffer, 2);
    CHECK_EQ(res_error(), resourceInMemory);
    CHECK(text_is(buffer, "01"));
    call_trap(0xA99A, 'V', "W", ref);
    ref = open_test_file("partial");
    h = call_trap(0xA81F, 'L', "LW", TYPE_ONE, 128);
    CHECK_EQ(mm_handle_size(h), 11);
    CHECK(text_is(deref(h), "01234567WXY"));
    call_trap(0xA99A, 'V', "W", ref);
}

static void test_dates(void) {
    uint32_t rec = mm_new_ptr(14);
    static const uint32_t moments[] = { 0, 86399, 5097600, 2082844800u, 3029529600u, 3034627199u, 4000000000u };
    for (size_t i = 0; i < sizeof moments / sizeof moments[0]; i++) {
        os_trap(0xA9C6, rec, moments[i]);
        CHECK_EQ(os_trap(0xA9C7, rec, 0), moments[i]);
    }
    static const uint16_t leap_day[] = { 1996, 2, 29, 12, 30, 15 };
    for (int i = 0; i < 6; i++) WR16(rec + 2 * i, leap_day[i]);
    CHECK_EQ(os_trap(0xA9C7, rec, 0), 2908441815u);
}

static void test_strings(void) {
    uint32_t s = pstring("pixel"), longer = pstring("a longer string");
    uint32_t h = call_trap(0xA906, 'L', "L", s);
    CHECK_EQ(mm_handle_size(h), 6);
    CHECK(text_is(deref(h), "\005pixel"));
    call_trap(0xA907, 'V', "LL", h, longer);
    CHECK_EQ(mm_handle_size(h), 16);
    CHECK(text_is(deref(h) + 1, "a longer string"));
    uint32_t text = mm_new_ptr(8);
    memcpy(mem + text, "aZ\x8E\x83\xD8!", 6);
    os_trap(0xA054, text, 6);
    CHECK(text_is(text, "AZ\x83\x83\xD9!"));
    memcpy(mem + text, "aZ\x8E\x83", 4);
    CHECK_EQ(os_trap(0xA056, text, 4), noErr);
    CHECK(text_is(text, "az\x8E\x8E"));
    memcpy(mem + text, "aZ\x8E\x83", 4);
    os_trap(0xA256, text, 4);
    CHECK(text_is(text, "aZeE"));
    memcpy(mem + text, "aZ\x8E\x83", 4);
    os_trap(0xA656, text, 4);
    CHECK(text_is(text, "AZEE"));
}

enum { KCHR_BYTES = 260 + 2 * 128 + 2 + 4 + 2 * 2 + 2, SHIFT_MODIFIER = 2, KEY_A = 0, KEY_ACUTE = 7, KEY_X = 9 };

static uint32_t make_kchr(void) {
    static const uint8_t acute[] = { 0, 1, 0, KEY_ACUTE, 0, 2, 'a', 0x87, 'e', 0x8E, 0, 0xAB };
    uint32_t k = mm_new_ptr(KCHR_BYTES);
    memset(mem + k, 0, KCHR_BYTES);
    WR8(k + 2 + SHIFT_MODIFIER, 1);
    WR16(k + 258, 2);
    WR8(k + 260 + KEY_A, 'a');
    WR8(k + 260 + KEY_X, 'x');
    WR8(k + 260 + 128 + KEY_A, 'A');
    memcpy(mem + k + 260 + 256, acute, sizeof acute);
    return k;
}

static uint32_t key(uint32_t kchr, int code, uint32_t state) { return call_trap(0xA9C3, 'L', "LWL", kchr, code, state); }

static void test_key_translation(void) {
    uint32_t kchr = make_kchr(), state = mm_new_ptr(4);
    WR32(state, 0);
    CHECK_EQ(key(kchr, KEY_A, state), 'a');
    CHECK_EQ(key(kchr, KEY_A | SHIFT_MODIFIER << 8, state), 'A');
    CHECK_EQ(key(kchr, KEY_ACUTE, state), 0);
    CHECK(RD32(state) != 0);
    CHECK_EQ(key(kchr, KEY_ACUTE | 0x80, state), 0);
    CHECK(RD32(state) != 0);
    CHECK_EQ(key(kchr, KEY_A, state), 0x87);
    CHECK_EQ(RD32(state), 0);
    key(kchr, KEY_ACUTE, state);
    CHECK_EQ(key(kchr, KEY_X, state), 0xAB0000 | 'x');
    CHECK_EQ(key(0, KEY_A, state), 0);
}

static uint32_t test_window(void) {
    uint32_t r = mm_new_ptr(8);
    wr_rect(r, mkrect(100, 100, 300, 400));
    uint32_t w = call_trap(0xA913, 'L', "LLLBWLBL", 0, r, pstring("w"), 1, 0, 0xFFFFFFFFu, 0, 0);
    call_trap(0xA873, 'V', "L", w);
    return w;
}

static void test_text_measures(void) {
    test_window();
    uint32_t text = pstring("Wide i") + 1, at = mm_new_ptr(14), info = mm_new_ptr(8), metrics = mm_new_ptr(20);
    call_trap(0xA837, 'V', "WLL", 6, text, at);
    for (int n = 0; n <= 6; n++) CHECK_EQ(RD16(at + 2 * n), call_trap(0xA886, 'W', "LWW", text, 0, n));
    CHECK(RD16(at + 12) > 0);
    call_trap(0xA88B, 'V', "L", info);
    call_trap(0xA835, 'V', "L", metrics);
    CHECK_EQ(RD32(metrics), (uint32_t)RD16(info) << 16);
    CHECK_EQ(RD32(metrics + 4), (uint32_t)RD16(info + 2) << 16);
    CHECK_EQ(RD32(metrics + 8), (uint32_t)RD16(info + 6) << 16);
    CHECK_EQ(RD32(metrics + 12), (uint32_t)RD16(info + 4) << 16);
    CHECK_EQ(RD32(deref(RD32(metrics + 16)) + 4 * 'W'), call_trap(0xA88D, 'W', "W", 'W') << 16);
}

enum { FONT_FAMILY = 321, FOND_ID = 77, STRIKE_ID = 9001, STRIKE_SIZE = 14, REQUESTED_SIZE = 15, BOLD = 1 };
enum { TAB_FONT = 1024, SPACE_EXTRA = 1028, STYLE_EXTRA = 1032, FAMILY_ID = 1036, FONT_SIZE = 1038, FACE = 1040,
       DEVICE = 1042, IN_NUMER = 1044, IN_DENOM = 1048, ACTUAL_FAMILY = 1052, FAMILY_HANDLE = 1054, USED_FAMILY = 1058,
       ACTUAL_FACE = 1059, V_OUTPUT = 1060, H_OUTPUT = 1062, V_FACTOR = 1064, H_FACTOR = 1066, ACTUAL_SIZE = 1068,
       TABLE_SIZE = 1070, WIDTH_TABLE_BYTES = 1072 };

static void add_font(uint32_t *family, uint32_t *strike) {
    static const uint8_t two_letters[] = {
        0x90, 0, 0, 'A', 0, 'B', 0, 7, 0, 0, 0, 0, 0, 1, 0, 2, 0, 11, 0, 2, 0, 0, 0, 1, 0, 1,
        0xE0, 0, 0xE0, 0, 0, 0, 0, 1, 0, 2, 0, 3, 0, 5, 0, 7, 0, 3, 0xFF, 0xFF };
    uint8_t fond[60] = { [2] = FONT_FAMILY >> 8, [3] = FONT_FAMILY & 0xFF, [55] = STRIKE_SIZE,
                         [58] = STRIKE_ID >> 8, [59] = STRIKE_ID & 0xFF };
    *strike = mm_new_handle_from(two_letters, sizeof two_letters);
    *family = mm_new_handle_from(fond, sizeof fond);
    call_trap(0xA9AB, 'V', "LLWL", *strike, FOURCC('N', 'F', 'N', 'T'), STRIKE_ID, 0);
    call_trap(0xA9AB, 'V', "LLWL", *family, FOURCC('F', 'O', 'N', 'D'), FOND_ID, 0);
}

static void test_width_table(void) {
    const uint32_t one = 0x00010001, fixed_one = 0x10000, metrics = mm_new_ptr(20), text = pstring("A B") + 1;
    uint32_t family, strike, w = test_window();
    add_font(&family, &strike);
    WR16(w, 6);
    call_trap(0xA887, 'V', "W", FONT_FAMILY);
    call_trap(0xA88A, 'V', "W", REQUESTED_SIZE);
    call_trap(0xA888, 'V', "W", BOLD);
    call_trap(0xA88E, 'V', "L", 2 * fixed_one);
    call_trap(0xA835, 'V', "L", metrics);
    uint32_t t = deref(RD32(metrics + 16));
    CHECK_EQ(mm_handle_size(RD32(metrics + 16)), WIDTH_TABLE_BYTES);
    CHECK_EQ(RD32(t + 4 * 'A'), 6 * fixed_one);
    CHECK_EQ(RD32(t + 4 * 'B'), 8 * fixed_one);
    CHECK_EQ(RD32(t + 4 * 'A') + RD32(t + 4 * ' ') + RD32(t + 4 * 'B'),
             call_trap(0xA886, 'W', "LWW", text, 0, 3) << 16);
    CHECK_EQ(RD32(t + TAB_FONT), strike);
    CHECK_EQ(RD32(t + SPACE_EXTRA), 2 * fixed_one);
    CHECK_EQ(RD32(t + STYLE_EXTRA), fixed_one);
    CHECK_EQ(RD16(t + FAMILY_ID), FONT_FAMILY);
    CHECK_EQ(RD16(t + FONT_SIZE), REQUESTED_SIZE);
    CHECK_EQ(RD16(t + FACE), BOLD);
    CHECK_EQ(RD16(t + DEVICE), 6);
    CHECK_EQ(RD32(t + IN_NUMER), one);
    CHECK_EQ(RD32(t + IN_DENOM), one);
    CHECK_EQ(RD16(t + ACTUAL_FAMILY), FONT_FAMILY);
    CHECK_EQ(RD32(t + FAMILY_HANDLE), family);
    CHECK_EQ(RD8(t + USED_FAMILY), 0);
    CHECK_EQ(RD8(t + ACTUAL_FACE), BOLD);
    for (int factor = V_OUTPUT; factor <= H_FACTOR; factor += 2) CHECK_EQ(RD16(t + (uint32_t)factor), 0x0100);
    CHECK_EQ(RD16(t + ACTUAL_SIZE), STRIKE_SIZE);
    CHECK_EQ(RD16(t + TABLE_SIZE), WIDTH_TABLE_BYTES);
    call_trap(0xA887, 'V', "W", 1);
    call_trap(0xA88A, 'V', "W", 0);
    call_trap(0xA888, 'V', "W", 0);
    call_trap(0xA835, 'V', "L", metrics);
    t = deref(RD32(metrics + 16));
    CHECK_EQ(RD32(t + TAB_FONT), 0);
    CHECK_EQ(RD32(t + FAMILY_HANDLE), 0);
    CHECK_EQ(RD32(t + STYLE_EXTRA), 0);
    CHECK_EQ(RD16(t + FAMILY_ID), 1);
    CHECK_EQ(RD16(t + ACTUAL_FAMILY), 3);
    CHECK_EQ(RD16(t + FONT_SIZE), 0);
    CHECK_EQ(RD16(t + ACTUAL_SIZE), 12);
    call_trap(0xA9AD, 'V', "L", family);
    call_trap(0xA9AD, 'V', "L", strike);
}

enum { TE_DEST_TOP = 0, TE_LINE_HEIGHT = 24, TE_JUSTIFICATION = 58, FLUSH_RIGHT = 0xFFFF, CENTRED = 1 };

static int dest_top(uint32_t te) { return (int16_t)RD16(deref(te) + TE_DEST_TOP); }

static uint32_t point_of(uint32_t te, int offset) { return call_trap(0xA83D, 'L', "WLW", offset, te, 8); }

static void test_text_edit(void) {
    uint32_t w = test_window(), box = mm_new_ptr(8), text = pstring("one\rtwo\rthree\rfour\rfive\rsix") + 1;
    wr_rect(box, mkrect(0, 0, 40, 200));
    uint32_t te = call_trap(0xA9D2, 'L', "LL", box, box);
    call_trap(0xA9CF, 'V', "LLL", text, 27, te);
    int line = (int16_t)RD16(deref(te) + TE_LINE_HEIGHT), lowest = 40 - 6 * line;
    CHECK_EQ(call_trap(0xA83D, 'L', "LLLW", 1, 1, te, 9), line);
    CHECK_EQ(call_trap(0xA83D, 'L', "LLLW", 6, 1, te, 9), 6 * line);
    call_trap(0xA9D1, 'V', "LLL", 27, 27, te);
    call_trap(0xA811, 'V', "L", te);
    CHECK_EQ(dest_top(te), 0);
    call_trap(0xA813, 'V', "BL", 1, te);
    call_trap(0xA811, 'V', "L", te);
    CHECK_EQ(dest_top(te), lowest);
    call_trap(0xA812, 'V', "WWL", 0, 1000, te);
    CHECK_EQ(dest_top(te), 0);
    call_trap(0xA812, 'V', "WWL", 0, (uint32_t)-1000, te);
    CHECK_EQ(dest_top(te), lowest);
    call_trap(0xA812, 'V', "WWL", 0, 3, te);
    CHECK_EQ(dest_top(te), lowest + 3);
    call_trap(0xA9DC, 'V', "WL", 'x', te);
    CHECK_EQ(dest_top(te), lowest);

    call_trap(0xA9D1, 'V', "LLL", 0, 0, te);
    call_trap(0xA811, 'V', "L", te);
    CHECK_EQ(dest_top(te), 0);
    call_trap(0xA812, 'V', "WWL", 0, (uint32_t)-1000, te);
    call_trap(0xA9D1, 'V', "LLL", 4, 27, te);
    CHECK_EQ(dest_top(te), lowest);
    call_trap(0xA811, 'V', "L", te);
    CHECK_EQ(dest_top(te), -line);
    call_trap(0xA812, 'V', "WWL", 0, (uint32_t)-1000, te);
    call_trap(0xA9D1, 'V', "LLL", 27, 4, te);
    call_trap(0xA811, 'V', "L", te);
    CHECK_EQ(dest_top(te), -line);
    call_trap(0xA9D1, 'V', "LLL", 0, 27, te);
    call_trap(0xA811, 'V', "L", te);
    CHECK_EQ(dest_top(te), 0);
    uint32_t second_line = (uint32_t)(line + 2) << 16;
    CHECK_EQ(call_trap(0xA83C, 'W', "LL", second_line, te), 4);
    CHECK_EQ(call_trap(0xA83C, 'W', "LL", second_line | 199, te), 7);
    int width = (int)call_trap(0xA886, 'W', "LWW", text, 0, 3);
    call_trap(0xA9DF, 'V', "WL", FLUSH_RIGHT, te);
    CHECK_EQ(point_of(te, 0) & 0xFFFF, 200 - width);
    CHECK_EQ(call_trap(0xA83C, 'W', "LL", (uint32_t)(200 - width), te), 0);
    call_trap(0xA9DF, 'V', "WL", CENTRED, te);
    CHECK_EQ(point_of(te, 0) & 0xFFFF, (200 - width) / 2);
    call_trap(0xA9CD, 'V', "L", te);
    call_trap(0xA914, 'V', "L", w);
}

enum { DO_FONT = 1, DO_FACE = 2, DO_SIZE = 4, DO_ALL = 15, ADD_SIZE = 16, DO_TOGGLE = 32 };
enum { DEFAULT_SIZE = 12, MONACO = 4, GENEVA = 3, ITALIC = 2, TE_STYLES = 74, TE_TEXT_SIZE = 80, STYLE_RUNS = 0, STYLE_COUNT = 2, FIRST_RUN = 20 };
enum { RED_COLOUR = 0xFFFF0000u };

static uint32_t text_style(int font, int face, int size, uint32_t red_green) {
    static uint32_t style;
    if (!style) style = mm_new_ptr(12);
    memset(mem + style, 0, 12);
    WR16(style, (uint32_t)font);
    WR8(style + 2, (uint32_t)face);
    WR16(style + 4, (uint32_t)size);
    WR32(style + 6, red_green);
    return style;
}

static uint32_t styled_text(const char *text) {
    uint32_t box = mm_new_ptr(8);
    wr_rect(box, mkrect(0, 0, 150, 250));
    uint32_t te = call_trap(0xA83E, 'L', "LL", box, box), bytes = pstring(text) + 1;
    call_trap(0xA9CF, 'V', "LLL", bytes, (uint32_t)strlen(text), te);
    mm_dispose_ptr(box);
    return te;
}

static void select_text(uint32_t te, int from, int to) { call_trap(0xA9D1, 'V', "LLL", from, to, te); }
static void set_style(uint32_t te, int mode, uint32_t style) { call_trap(0xA83D, 'V', "WLBLW", mode, style, 1, te, 1); }

static uint32_t style_of(uint32_t te, int offset) {
    static uint32_t style, height, ascent;
    if (!style) { style = mm_new_ptr(12); height = mm_new_ptr(2); ascent = mm_new_ptr(2); }
    call_trap(0xA83D, 'V', "WLLLLW", offset, style, height, ascent, te, 3);
    return style;
}

static int face_of(uint32_t te, int offset) { return (int)RD8(style_of(te, offset) + 2); }
static int size_of(uint32_t te, int offset) { return (int)RD16(style_of(te, offset) + 4); }
static uint32_t style_record(uint32_t te) { return deref(call_trap(0xA83D, 'L', "LW", te, 4)); }
static int run_count(uint32_t te) { return (int)RD16(style_record(te) + STYLE_RUNS); }
static int run_start(uint32_t te, int run) { return (int)RD16(style_record(te) + FIRST_RUN + 4 * (uint32_t)run); }
static int text_height(uint32_t te, int first, int last) { return (int)call_trap(0xA83D, 'L', "LLLW", last, first, te, 9); }

static void test_styled_text_keeps_a_style_per_run(void) {
    uint32_t w = test_window(), te = styled_text("one two three");
    CHECK_EQ(RD16(deref(te) + TE_TEXT_SIZE), 0xFFFF);
    CHECK_EQ(RD16(deref(te) + TE_LINE_HEIGHT), 0xFFFF);
    CHECK_EQ(call_trap(0xA83D, 'L', "LW", te, 4), RD32(deref(te) + TE_STYLES));
    CHECK_EQ(run_count(te), 1);
    CHECK_EQ(run_start(te, 1), 14);

    int plain = text_height(te, 1, 1), end = (int)(point_of(te, 13) & 0xFFFF);
    select_text(te, 4, 7);
    set_style(te, DO_ALL, text_style(GENEVA, BOLD, 24, RED_COLOUR));
    CHECK_EQ(run_count(te), 3);
    CHECK_EQ(RD16(style_record(te) + STYLE_COUNT), 2);
    CHECK_EQ(run_start(te, 1), 4);
    CHECK_EQ(run_start(te, 2), 7);
    CHECK_EQ(face_of(te, 3), 0);
    CHECK_EQ(face_of(te, 4), BOLD);
    CHECK_EQ(size_of(te, 6), 24);
    CHECK_EQ(RD32(style_of(te, 6) + 6), RED_COLOUR);
    CHECK_EQ(face_of(te, 7), 0);
    CHECK_EQ(call_trap(0xA83D, 'L', "LLLW", 0, 13, te, 13), 3);
    CHECK_EQ(call_trap(0xA83D, 'L', "LLLW", 4, 7, te, 13), 1);
    CHECK(text_height(te, 1, 1) > plain);
    CHECK((int)(point_of(te, 13) & 0xFFFF) > end);
    CHECK_EQ(call_trap(0xA83C, 'W', "LL", (uint32_t)(plain + 2) << 16 | (point_of(te, 7) & 0xFFFF), te), 7);

    call_trap(0xA9D7, 'V', "L", te);
    CHECK_EQ(run_count(te), 1);
    CHECK_EQ(run_start(te, 1), 11);
    CHECK_EQ(text_height(te, 1, 1), plain);
    call_trap(0xA9CD, 'V', "L", te);
    call_trap(0xA914, 'V', "L", w);
}

static void test_styles_follow_typing(void) {
    uint32_t w = test_window(), te = styled_text("ab");
    select_text(te, 1, 2);
    set_style(te, DO_FACE, text_style(0, BOLD, 0, 0));
    select_text(te, 2, 2);
    call_trap(0xA9DC, 'V', "WL", 'c', te);
    CHECK_EQ(face_of(te, 2), BOLD);
    select_text(te, 1, 1);
    call_trap(0xA9DC, 'V', "WL", 'x', te);
    CHECK_EQ(face_of(te, 1), 0);
    CHECK_EQ(face_of(te, 2), BOLD);
    set_style(te, DO_FACE, text_style(0, ITALIC, 0, 0));
    CHECK_EQ(face_of(te, 1), 0);
    call_trap(0xA9DC, 'V', "WL", 'y', te);
    call_trap(0xA9DC, 'V', "WL", 'z', te);
    CHECK_EQ(face_of(te, 1), 0);
    CHECK_EQ(face_of(te, 2), ITALIC);
    CHECK_EQ(face_of(te, 3), ITALIC);
    CHECK_EQ(face_of(te, 4), BOLD);
    select_text(te, 0, 1);
    set_style(te, DO_FACE, text_style(0, ITALIC, 0, 0));
    select_text(te, 1, 1);
    set_style(te, DO_FACE, text_style(0, BOLD, 0, 0));
    select_text(te, 0, 0);
    select_text(te, 1, 1);
    call_trap(0xA9DC, 'V', "WL", 'q', te);
    CHECK_EQ(face_of(te, 1), ITALIC);
    call_trap(0xA9CD, 'V', "L", te);
    call_trap(0xA914, 'V', "L", w);
}

static void test_style_changes(void) {
    uint32_t w = test_window(), te = styled_text("abcdef"), mode = mm_new_ptr(2), shared = mm_new_ptr(12), old = mm_new_ptr(12);
    int size = size_of(te, 0);
    select_text(te, 0, 3);
    set_style(te, DO_FACE, text_style(0, BOLD | ITALIC, 0, 0));
    select_text(te, 2, 6);
    set_style(te, DO_FACE | DO_TOGGLE, text_style(0, BOLD, 0, 0));
    CHECK_EQ(face_of(te, 2), BOLD | ITALIC);
    CHECK_EQ(face_of(te, 5), BOLD);
    set_style(te, DO_FACE | DO_TOGGLE, text_style(0, BOLD, 0, 0));
    CHECK_EQ(face_of(te, 2), ITALIC);
    CHECK_EQ(face_of(te, 5), 0);
    set_style(te, ADD_SIZE, text_style(0, 0, 3, 0));
    CHECK_EQ(size_of(te, 1), size);
    CHECK_EQ(size_of(te, 2), DEFAULT_SIZE + 3);

    select_text(te, 0, 3);
    WR16(mode, DO_FACE | DO_SIZE | DO_FONT);
    CHECK_EQ(call_trap(0xA83D, 'B', "LLLW", mode, shared, te, 10), 0);
    CHECK_EQ(RD16(mode), DO_FACE | DO_FONT);
    CHECK_EQ(RD8(shared + 2), ITALIC);
    WR16(mode, DO_FONT);
    CHECK_EQ(call_trap(0xA83D, 'B', "LLLW", mode, shared, te, 10), 1);

    memcpy(mem + old, mem + text_style(0, 0, DEFAULT_SIZE + 3, 0), 12);
    select_text(te, 0, 6);
    call_trap(0xA83D, 'V', "WLLBLW", DO_SIZE, old, text_style(0, 0, 9, 0), 1, te, 2);
    CHECK_EQ(size_of(te, 1), size);
    CHECK_EQ(size_of(te, 2), 9);
    CHECK_EQ(size_of(te, 5), 9);
    call_trap(0xA9CD, 'V', "L", te);
    call_trap(0xA914, 'V', "L", w);
}

static void test_default_size_grows(void) {
    uint32_t w = test_window(), te = styled_text("ab");
    select_text(te, 0, 2);
    set_style(te, DO_FONT | DO_SIZE, text_style(GENEVA, 0, 0, 0));
    CHECK_EQ(size_of(te, 0), 0);
    set_style(te, ADD_SIZE, text_style(0, 0, 3, 0));
    CHECK_EQ(size_of(te, 0), DEFAULT_SIZE + 3);
    call_trap(0xA9CD, 'V', "L", te);
    call_trap(0xA914, 'V', "L", w);
}

typedef struct { int ascent, below; } LineSpace;

static LineSpace space_of(int font, int size) {
    int ascent, descent, widest, leading;
    font_info(font, size, 0, &ascent, &descent, &widest, &leading);
    return (LineSpace){ascent, descent + leading};
}

static bool need_more_together(LineSpace a, LineSpace b) {
    return (a.ascent > b.ascent && a.below < b.below) || (a.ascent < b.ascent && a.below > b.below);
}

static void test_mixed_line_has_room_for_every_run(void) {
    enum { SMALLEST = 9, LARGEST = 48 };
    int monaco = SMALLEST, geneva = SMALLEST;
    while (monaco <= LARGEST && !need_more_together(space_of(MONACO, monaco), space_of(GENEVA, geneva)))
        if (++geneva > LARGEST) { geneva = SMALLEST; monaco++; }
    CHECK(monaco <= LARGEST);
    LineSpace a = space_of(MONACO, monaco), b = space_of(GENEVA, geneva);
    uint32_t w = test_window(), te = styled_text("gggg");
    select_text(te, 0, 2);
    set_style(te, DO_FONT | DO_SIZE, text_style(MONACO, 0, monaco, 0));
    select_text(te, 2, 4);
    set_style(te, DO_FONT | DO_SIZE, text_style(GENEVA, 0, geneva, 0));
    CHECK_EQ(text_height(te, 1, 1), (a.ascent > b.ascent ? a.ascent : b.ascent) + (a.below > b.below ? a.below : b.below));
    call_trap(0xA9CD, 'V', "L", te);
    call_trap(0xA914, 'V', "L", w);
}

static uint32_t line_heights(uint32_t te) { return deref(RD32(style_record(te) + 8)); }

static void test_fixed_line_height_stays(void) {
    enum { FIXED = 0x8000, HEIGHT = 40, MIDDLE = 1 };
    uint32_t w = test_window(), te = styled_text("one\rtwo\rthree");
    int plain = text_height(te, 1, 1);
    WR16(line_heights(te) + 4 * MIDDLE, FIXED | HEIGHT);
    CHECK_EQ(text_height(te, 2, 2), HEIGHT);
    CHECK_EQ(text_height(te, 1, 3), 2 * plain + HEIGHT);
    call_trap(0xA9D0, 'V', "L", te);
    CHECK_EQ(RD16(line_heights(te) + 4 * MIDDLE), FIXED | HEIGHT);

    select_text(te, 5, 5);
    call_trap(0xA9DC, 'V', "WL", 'x', te);
    CHECK_EQ(text_height(te, 2, 2), HEIGHT);
    select_text(te, 0, 0);
    call_trap(0xA9DC, 'V', "WL", '\r', te);
    CHECK_EQ(text_height(te, 2, 2), plain);
    CHECK_EQ(text_height(te, 3, 3), HEIGHT);
    CHECK_EQ(text_height(te, 4, 4), plain);
    select_text(te, 7, 7);
    call_trap(0xA9DC, 'V', "WL", '\r', te);
    CHECK_EQ(text_height(te, 1, 5), 5 * plain);

    call_trap(0xA9CF, 'V', "LLL", pstring("one\rtwo\rthree") + 1, 13, te);
    WR16(line_heights(te) + 4 * MIDDLE, FIXED | HEIGHT);
    select_text(te, 4, 4);
    call_trap(0xA9DE, 'V', "LLL", pstring("new\r") + 1, 4, te);
    CHECK_EQ(text_height(te, 2, 2), plain);
    CHECK_EQ(text_height(te, 3, 3), HEIGHT);
    select_text(te, 4, 8);
    call_trap(0xA9D7, 'V', "L", te);
    CHECK_EQ(text_height(te, 2, 2), HEIGHT);
    CHECK_EQ(text_height(te, 1, 3), 2 * plain + HEIGHT);

    WR16(line_heights(te), FIXED | HEIGHT);
    call_trap(0xA9CF, 'V', "LLL", pstring("one") + 1, 3, te);
    CHECK_EQ(text_height(te, 1, 1), plain);
    call_trap(0xA9CD, 'V', "L", te);
    call_trap(0xA914, 'V', "L", w);
}

static void put_scrap_text(uint32_t text, int length) {
    call_trap(0xA9FC, 'L', "");
    call_trap(0xA9FE, 'L', "LLL", length, FOURCC('T', 'E', 'X', 'T'), text);
}

static int text_length(uint32_t te) { return (int)mm_handle_size(call_trap(0xA9CB, 'L', "L", te)); }

static void test_text_stops_at_the_limit(void) {
    enum { LIMIT = 32767, TOO_MUCH = 40000 };
    uint32_t w = test_window(), te = styled_text(""), text = mm_new_ptr(TOO_MUCH);
    memset(mem + text, 'm', TOO_MUCH);
    put_scrap_text(text, TOO_MUCH);
    call_trap(0xA83D, 'V', "LW", te, 0);
    CHECK_EQ(text_length(te), LIMIT);
    CHECK_EQ(RD16(deref(te) + 32), LIMIT);
    CHECK_EQ(RD16(deref(te) + 34), LIMIT);
    call_trap(0xA9DC, 'V', "WL", 'x', te);
    CHECK_EQ(text_length(te), LIMIT);
    select_text(te, 0, 10);
    call_trap(0xA9DC, 'V', "WL", 'x', te);
    CHECK_EQ(text_length(te), LIMIT - 9);
    call_trap(0xA9DE, 'V', "LLL", text, TOO_MUCH, te);
    CHECK_EQ(text_length(te), LIMIT);
    call_trap(0xA9CF, 'V', "LLL", text, TOO_MUCH, te);
    CHECK_EQ(text_length(te), LIMIT);
    call_trap(0xA9FC, 'L', "");
    mm_dispose_ptr(text);
    call_trap(0xA9CD, 'V', "L", te);
    call_trap(0xA914, 'V', "L", w);
}

#ifndef _WIN32
static void paste_after_copying_bold(uint32_t from, uint32_t to) {
    call_trap(0xA9D5, 'V', "L", from);
    plat_clipboard_set("wxyz", 4);
    select_text(to, 0, text_length(to));
    call_trap(0xA83D, 'V', "LW", to, 0);
    CHECK_EQ(text_length(to), 4);
}

static void test_styles_stay_with_their_own_text(void) {
    SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
    CHECK_EQ(SDL_VideoInit("dummy"), 0);
    uint32_t w = test_window(), from = styled_text("abCD"), to = styled_text("");
    select_text(from, 2, 4);
    set_style(from, DO_FACE, text_style(0, BOLD, 0, 0));
    select_text(from, 0, 4);
    plat_headless = false;
    call_trap(0xA9D5, 'V', "L", from);
    call_trap(0xA83D, 'V', "LW", to, 0);
    CHECK_EQ(face_of(to, 1), 0);
    CHECK_EQ(face_of(to, 3), BOLD);
    paste_after_copying_bold(from, to);
    CHECK_EQ(memcmp(mem + deref(call_trap(0xA9CB, 'L', "L", to)), "wxyz", 4), 0);
    CHECK_EQ(face_of(to, 3), face_of(to, 1));
    plat_headless = true;
    call_trap(0xA9FC, 'L', "");
    call_trap(0xA9CD, 'V', "L", to);
    call_trap(0xA9CD, 'V', "L", from);
    call_trap(0xA914, 'V', "L", w);
    SDL_VideoQuit();
}
#endif

static void test_styles_travel_with_text(void) {
    uint32_t w = test_window(), from = styled_text("plainBOLD"), to = styled_text("[]");
    select_text(from, 5, 9);
    set_style(from, DO_FACE, text_style(0, BOLD, 0, 0));
    select_text(from, 3, 7);
    uint32_t scrap = call_trap(0xA83D, 'L', "LW", from, 6);
    CHECK_EQ(RD16(deref(scrap)), 2);
    CHECK_EQ(RD32(deref(scrap) + 2 + 20), 2);
    CHECK_EQ(RD8(deref(scrap) + 2 + 20 + 10), BOLD);

    select_text(to, 1, 1);
    call_trap(0xA83D, 'V', "LLLLW", pstring("inBO") + 1, 4, scrap, to, 7);
    CHECK_EQ(face_of(to, 2), 0);
    CHECK_EQ(face_of(to, 3), BOLD);
    CHECK_EQ(face_of(to, 4), BOLD);
    CHECK_EQ(face_of(to, 5), 0);
    CHECK_EQ(run_count(to), 3);

    call_trap(0xA9D5, 'V', "L", from);
    select_text(to, 0, 6);
    call_trap(0xA83D, 'V', "LW", to, 0);
    CHECK_EQ(mm_handle_size(call_trap(0xA9CB, 'L', "L", to)), 4);
    CHECK_EQ(face_of(to, 1), 0);
    CHECK_EQ(face_of(to, 2), BOLD);
    select_text(to, 4, 4);
    call_trap(0xA9DB, 'V', "L", to);
    CHECK_EQ(mm_handle_size(call_trap(0xA9CB, 'L', "L", to)), 8);
    CHECK_EQ(face_of(to, 4), BOLD);

    uint32_t third = styled_text("abcdefgh");
    call_trap(0xA83D, 'V', "LLLBLW", 2, 6, scrap, 1, third, 11);
    CHECK_EQ(face_of(third, 3), 0);
    CHECK_EQ(face_of(third, 4), BOLD);
    CHECK_EQ(face_of(third, 5), BOLD);
    CHECK_EQ(face_of(third, 6), 0);
    call_trap(0xA9CD, 'V', "L", third);
    call_trap(0xA9CD, 'V', "L", to);
    call_trap(0xA9CD, 'V', "L", from);
    call_trap(0xA914, 'V', "L", w);
}

static int dark_in(uint32_t w, Rect r);
static int red_in(uint32_t w, Rect r) {
    Point o = port_origin(w);
    int n = 0;
    for (int y = r.top; y < r.bottom; y++)
        for (int x = r.left; x < r.right; x++) {
            uint32_t rgb = wm_screen_pixel(x - o.h, y - o.v);
            n += (rgb >> 16 & 0xFF) > 0xC0 && (rgb >> 8 & 0xFF) < 0x40 && (rgb & 0xFF) < 0x40;
        }
    return n;
}

static void test_styled_text_is_drawn_in_its_styles(void) {
    uint32_t w = test_window(), te = styled_text("MMMM\rMMMM"), r = mm_new_ptr(8);
    select_text(te, 5, 9);
    set_style(te, DO_ALL, text_style(GENEVA, 0, 24, RED_COLOUR));
    select_text(te, 0, 0);
    wr_rect(r, mkrect(0, 0, 150, 250));
    call_trap(0xA9D3, 'V', "LL", r, te);
    int first = text_height(te, 1, 1), second = text_height(te, 2, 2);
    CHECK_EQ(text_height(te, 1, 2), first + second);
    CHECK_EQ(text_height(te, 1, 99), first + second);
    CHECK_EQ(text_height(te, 0, 1), first);
    CHECK_EQ(text_height(te, 2, 1), 0);
    CHECK(second > first);
    CHECK(dark_in(w, mkrect(0, 0, first, 250)) > 0);
    CHECK_EQ(red_in(w, mkrect(0, 0, first, 250)), 0);
    CHECK(red_in(w, mkrect(first, 0, first + second, 250)) > 0);
    CHECK_EQ(point_of(te, 5) & 0xFFFF, 0);
    CHECK((int)(point_of(te, 5) >> 16) > first);
    call_trap(0xA9CD, 'V', "L", te);
    call_trap(0xA914, 'V', "L", w);
}

static void test_menu_items(void) {
    uint32_t menu = call_trap(0xA931, 'L', "WL", 128, pstring("M")), out = mm_new_ptr(2);
    call_trap(0xA933, 'V', "LL", menu, pstring("One;Two"));
    call_trap(0xA940, 'V', "LWW", menu, 2, 7);
    call_trap(0xA93F, 'V', "LWL", menu, 2, out);
    CHECK_EQ(RD16(out), 7);
    call_trap(0xA93F, 'V', "LWL", menu, 1, out);
    CHECK_EQ(RD16(out), 0);
    call_trap(0xA942, 'V', "LWW", menu, 1, 3);
    WR16(out, 0xFFEE);
    call_trap(0xA941, 'V', "LWL", menu, 1, out);
    CHECK_EQ(RD16(out), 0x03EE);
    call_trap(0xA94A, 'V', "W", 0);
    CHECK_EQ(call_trap(0xAA66, 'L', ""), 0);
}

static int dark_in(uint32_t w, Rect r) {
    Point o = port_origin(w);
    int n = 0;
    for (int y = r.top; y < r.bottom; y++)
        for (int x = r.left; x < r.right; x++)
            if ((wm_screen_pixel(x - o.h, y - o.v) & 0xFF) < 0x80) n++;
    return n;
}

static uint32_t text_items(void) {
    static const char *const labels[] = { "MMMM", "WWWW" };
    uint32_t h = mm_new_handle(2 + 2 * 18), p = deref(h);
    WR16(p, 1);
    for (int i = 0; i < 2; i++) {
        uint32_t q = p + 2 + 18 * (uint32_t)i;
        WR32(q, 0);
        wr_rect(q + 4, mkrect(10 + 40 * i, 10, 30 + 40 * i, 100));
        WR8(q + 12, 4);
        WR8(q + 13, 4);
        memcpy(mem + q + 14, labels[i], 4);
    }
    return h;
}

static uint32_t dialog_dispatch(int selector, char ret, const char *sig, uint32_t a, uint32_t b, uint32_t c) {
    D(0) = (uint32_t)selector;
    return call_trap(0xAA68, ret, sig, a, b, c);
}

static void test_dialogs(void) {
    uint32_t bounds = mm_new_ptr(8), ev = mm_new_ptr(16), item = mm_new_ptr(2);
    wr_rect(bounds, mkrect(50, 50, 200, 250));
    uint32_t d = call_trap(0xA97D, 'L', "LLLBWLBLL", 0, bounds, pstring(""), 1, 2, 0xFFFFFFFFu, 0, 0, text_items());
    call_trap(0xA873, 'V', "L", d);
    uint32_t all = mm_new_ptr(8), region = call_trap(0xA8D8, 'L', "");
    wr_rect(all, mkrect(0, 0, 150, 200));
    call_trap(0xA8A3, 'V', "L", all);
    call_trap(0xA8DE, 'V', "LWWWW", region, 0, 40, 200, 100);
    call_trap(0xA978, 'V', "LL", d, region);
    CHECK_EQ(dark_in(d, mkrect(10, 10, 30, 100)), 0);
    CHECK(dark_in(d, mkrect(50, 10, 70, 100)) > 0);
    call_trap(0xA981, 'V', "L", d);
    CHECK(dark_in(d, mkrect(10, 10, 30, 100)) > 0);

    memset(mem + ev, 0, 16);
    WR16(ev, evKeyDown);
    WR32(ev + 2, 0x1B);
    CHECK_EQ(dialog_dispatch(0x0603, 'B', "LLL", d, ev, item), 0);
    CHECK_EQ(dialog_dispatch(0x0305, 'W', "LW", d, 2, 0), noErr);
    CHECK_EQ(dialog_dispatch(0x0304, 'W', "LW", d, 1, 0), noErr);
    CHECK_EQ(dialog_dispatch(0x0603, 'B', "LLL", d, ev, item), 1);
    CHECK_EQ(RD16(item), 2);
    WR32(ev + 2, '\r');
    CHECK_EQ(dialog_dispatch(0x0603, 'B', "LLL", d, ev, item), 1);
    CHECK_EQ(RD16(item), 1);
    CHECK_EQ((int16_t)dialog_dispatch(0x0203, 'W', "L", item, 0, 0), paramErr);
    call_trap(0xA983, 'V', "L", d);
}

static void test_drawing_helpers(void) {
    uint32_t w = test_window(), bits = mm_new_ptr(14);
    call_trap(0xA872, 'V', "W", 5);
    CHECK_EQ(RD16(w), 5);
    call_trap(0xA833, 'V', "L", bits);
    CHECK_EQ(RD16(bits + 10), screen_h);
    CHECK_EQ(RD16(bits + 12), screen_w);
    CHECK_EQ(call_trap(0xA8BC, 'L', "W", 45), (uint32_t)-65536);
    CHECK_EQ(call_trap(0xA8BC, 'L', "W", 135), 65536);
    CHECK_EQ(call_trap(0xA8BC, 'L', "W", 0), 0);
    CHECK((int32_t)call_trap(0xA8BC, 'L', "W", 89) < -57 * 65536);
    CHECK((int32_t)call_trap(0xA8BC, 'L', "W", 90) < (int32_t)call_trap(0xA8BC, 'L', "W", 89));
    CHECK((int32_t)call_trap(0xA8BC, 'L', "W", 91) > 57 * 65536);
    CHECK_EQ(call_trap(0xA8BC, 'L', "W", (uint32_t)-90), call_trap(0xA8BC, 'L', "W", 90));
    for (uint32_t angle = 1; angle < 180; angle++)
        CHECK_EQ(call_trap(0xA8C4, 'W', "L", call_trap(0xA8BC, 'L', "W", angle)), angle);
    call_trap(0xA814, 'V', "B", 1);
}

static void test_copy_palette(void) {
    uint32_t from = call_trap(0xAA91, 'L', "WLWW", 4, 0, 2, 0), to = call_trap(0xAA91, 'L', "WLWW", 2, 0, 0, 0);
    uint32_t rgb = mm_new_ptr(6);
    memset(mem + rgb, 0x5A, 6);
    call_trap(0xAA9C, 'V', "LWL", from, 3, rgb);
    call_trap(0xAAA1, 'V', "LLWWW", from, to, 2, 5, 9);
    CHECK_EQ(RD16(deref(to)), 7);
    memset(mem + rgb, 0, 6);
    call_trap(0xAA9B, 'V', "LWL", to, 6, rgb);
    CHECK_EQ(RD32(rgb), 0x5A5A5A5A);
}

static uint32_t notification(uint32_t response) {
    uint32_t request = mm_new_ptr(36);
    memset(mem + request, 0, 36);
    WR16(request + 4, 8);
    WR32(request + 28, response);
    return request;
}

enum { cmyToRgb = 3, rgbToCmy, hslToRgb, rgbToHsl, hsvToRgb, rgbToHsv, getColor };

static uint32_t new_color(uint16_t a, uint16_t b, uint16_t c) {
    uint32_t p = mm_new_ptr(6);
    WR16(p, a);
    WR16(p + 2, b);
    WR16(p + 4, c);
    return p;
}

static void check_color(int line, uint32_t p, int a, int b, int c) {
    int expected[] = { a, b, c };
    for (int i = 0; i < 3; i++) {
        int off = abs((int)RD16(p + 2 * i) - expected[i]);
        if (off <= 1) continue;
        fprintf(stderr, "FAIL line %d: part %d is %04X, expected %04X\n", line, i, RD16(p + 2 * i), expected[i]);
        failures++;
    }
}
#define CHECK_COLOR(p, a, b, c) check_color(__LINE__, p, a, b, c)

static void convert_color(int selector, uint32_t from, uint32_t to) { call_trap(0xA82E, 'V', "LLW", from, to, selector); }

static void test_color_picker_package(void) {
    uint32_t out = new_color(0, 0, 0), pure_blue = new_color(0, 0, 0xFFFF), grey = new_color(0x8000, 0x8000, 0x8000);
    convert_color(rgbToHsl, pure_blue, out);
    CHECK_COLOR(out, 0xAAAA, 0xFFFF, 0x7FFF);
    convert_color(rgbToHsv, pure_blue, out);
    CHECK_COLOR(out, 0xAAAA, 0xFFFF, 0xFFFF);
    convert_color(rgbToHsl, grey, out);
    CHECK_COLOR(out, 0, 0, 0x8000);
    convert_color(rgbToCmy, new_color(0xFFFF, 0x1234, 0), out);
    CHECK_COLOR(out, 0, 0xEDCB, 0xFFFF);
    convert_color(cmyToRgb, out, out);
    CHECK_COLOR(out, 0xFFFF, 0x1234, 0);
    static const uint16_t samples[][3] = {
        { 0xFFFF, 0, 0 }, { 0, 0xFFFF, 0 }, { 0xFFFF, 0x2000, 0x3000 }, { 0x1000, 0x9000, 0x4000 },
        { 0x1234, 0x1234, 0x9999 }, { 0, 0, 0 }, { 0xFFFF, 0xFFFF, 0xFFFF },
    };
    for (unsigned i = 0; i < sizeof samples / sizeof samples[0]; i++) {
        uint32_t rgb = new_color(samples[i][0], samples[i][1], samples[i][2]);
        for (int to = rgbToHsl; to <= rgbToHsv; to += rgbToHsv - rgbToHsl) {
            convert_color(to, rgb, out);
            convert_color(to - 1, out, out);
            for (int part = 0; part < 3; part++) CHECK(abs((int)RD16(out + 2 * part) - samples[i][part]) <= 8);
        }
    }
    CHECK_EQ(call_trap(0xA82E, 'W', "LW", 0x8000, 1), 0x8000);
    CHECK_EQ(call_trap(0xA82E, 'W', "LW", 0x10000, 1), 0xFFFF);
    CHECK_EQ(call_trap(0xA82E, 'L', "WW", 0xC000, 2), 0xC000);
    CHECK_EQ(call_trap(0xA82E, 'B', "LLLLW", 0, pstring("Pick"), grey, out, getColor), 0);
    CHECK_COLOR(out, 0x8000, 0x8000, 0x8000);
}

static void test_protect_entry(void) {
    call_trap(0xAA3D, 'V', "WB", 3, 1);
    call_trap(0xAA3D, 'V', "WB", 3, 0);
}

static void test_notifications(void) {
    uint32_t brief = notification(0xFFFFFFFFu), kept = notification(0), ev = mm_new_ptr(16);
    CHECK_EQ((int16_t)os_trap(0xA05E, kept, 0), noErr);
    CHECK_EQ((int16_t)os_trap(0xA05E, brief, 0), noErr);
    CHECK_EQ(RD32(kept), brief);
    for (int i = 0; i < 4; i++) call_trap(0xA970, 'B', "WL", 0xFFFF, ev);
    CHECK_EQ((int16_t)os_trap(0xA05F, brief, 0), -1);
    CHECK_EQ((int16_t)os_trap(0xA05F, kept, 0), noErr);
    CHECK_EQ((int16_t)os_trap(0xA05F, kept, 0), -1);
    WR16(brief + 4, 0);
    CHECK_EQ((int16_t)os_trap(0xA05E, brief, 0), -299);
}

static void test_system_calls(void) {
    uint64_t before = plat_microseconds();
    uint32_t low = os_trap(0xA193, 0, 0);
    CHECK(((uint64_t)A(0) << 32 | low) >= before);
    CHECK_EQ((int16_t)os_trap(0xA06E, 0, 0), -300);
    CHECK_EQ(os_trap(0xA077, 0, 9), 0);
    CHECK_EQ((int16_t)os_trap(0xA07C, 0, 0), -1);
    uint32_t launch = mm_new_ptr(48);
    memset(mem + launch, 0, 48);
    WR16(launch + 6, 0x4C43);
    WR16(launch + 14, 0x4000);
    CHECK_EQ((int16_t)os_trap(0xA9F2, launch, 0), fnfErr);
    uint32_t task = mm_new_ptr(14);
    memset(mem + task, 0, 14);
    WR16(task + 4, 1);
    WR16(task + 10, 30000);
    CHECK_EQ((int16_t)os_trap(0xA06F, task, 9), noErr);
    CHECK_EQ((int16_t)os_trap(0xA070, task, 9), noErr);
    call_trap(0xA895, 'V', "LWW", 0x1234, 1, 3);
    call_trap(0xA895, 'V', "LW", 0x1234, 4);
    call_trap(0xA9E5, 'V', "W", 6);
    call_trap(0xA9E6, 'V', "");
    call_trap(0xA9B5, 'V', "L", 0);
}

#if RT_CPU_PPC
static uint32_t import(const char *name, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    int at = -1;
    for (int i = 0; i < rt_import_count; i++)
        if (!strcmp(rt_import_names[i], name)) at = i;
    ppc.r[3] = a;
    ppc.r[4] = b;
    ppc.r[5] = c;
    ppc.r[6] = d;
    ppc_call_import((unsigned)at);
    return ppc.r[3];
}

static void test_imports(void) {
    uint32_t out = mm_new_ptr(16), name = pstring("caf\x8E");
    WR32(out, 0);
    CHECK_EQ(import("KeyTranslate", make_kchr(), KEY_A | SHIFT_MODIFIER << 8, out, 0), 'A');
    static const uint16_t start_of_1905[] = { 1905, 1, 1, 0, 0, 0 };
    for (int i = 0; i < 6; i++) WR16(out + 2 * i, start_of_1905[i]);
    uint32_t seconds = mm_new_ptr(8);
    import("DateToSeconds", out, seconds, 0, 0);
    CHECK_EQ(RD32(seconds), 366u * 86400u);
    import("Microseconds", seconds, 0, 0, 0);
    CHECK_EQ(RD32(seconds), 0);
    import("UpperString", name, 1, 0, 0);
    CHECK(text_is(name, "\004CAF\x83"));
    uint32_t red = new_color(0xFFFF, 0, 0);
    import("RGB2HSL", red, out, 0, 0);
    CHECK_COLOR(out, 0, 0xFFFF, 0x7FFF);
    import("HSL2RGB", out, out, 0, 0);
    CHECK_COLOR(out, 0xFFFF, 0, 0);
    CHECK_EQ(import("Fix2SmallFract", 0x9000, 0, 0, 0), 0x9000);
    CHECK_EQ(import("GetColor", 0, name, red, out), 0);
    import("ProtectEntry", 3, 1, 0, 0);
    import("ReadPartialResource", 0, 0, out, 1);
    CHECK_EQ(res_error(), resNotFound);
}
#endif

static void shutdown_proc_called(const char *name) {
#if RT_CPU_PPC
    printf("%s %u\n", name, ppc.r[3]);
#else
    printf("%s %u\n", name, D(0));
    cpu.pc = POP32();
#endif
}

static uint32_t shutdown_proc(uint32_t index) {
#if RT_CPU_PPC
    uint32_t vector = mm_new_ptr(8);
    WR32(vector, SHUTDOWN_PROCS + index);
    WR32(vector + 4, 0);
    return vector;
#else
    return SHUTDOWN_PROCS + index;
#endif
}

static void shut_down(int selector) {
    static const uint8_t flags[] = { 1, 2, 4, 8, 1 + 2, 8 + 2, 4 + 1, 1 + 2 + 4 + 8 };
    enum { INSTALL = 3, REMOVE = 4, INSTALLED = sizeof flags };
    uint32_t last = 0;
    for (uint32_t i = 0; i < INSTALLED; i++) call_trap(0xA895, 'V', "LWW", last = shutdown_proc(i), flags[i], INSTALL);
    call_trap(0xA895, 'V', "LW", last, REMOVE);
    call_trap(0xA895, 'V', "W", selector);
}

int main(int argc, char **argv) {
    if (argc != 2 && argc != 3) return 2;
    plat_set_data_dir(argv[1]);
    screen_w = 800;
    screen_h = 600;
    screen_fixed = true;
    rt_init(true, 1, NULL);
    call_trap(0xA86E, 'V', "L", mm_new_ptr(512) + 256);
    call_trap(0xA912, 'V', "");
    call_trap(0xA930, 'V', "");
    call_trap(0xA97B, 'V', "L", 0);
    if (argc == 3) {
        shut_down(atoi(argv[2]));
        return 3;
    }
    test_resource_types_and_ids();
    test_resource_file_attributes();
    test_read_only_resource_file();
    test_read_only_application_file(argv[1]);
    test_partial_resources();
    test_dates();
    test_strings();
    test_key_translation();
    test_text_measures();
    test_width_table();
    test_text_edit();
    test_styled_text_keeps_a_style_per_run();
    test_styles_follow_typing();
    test_style_changes();
    test_default_size_grows();
    test_mixed_line_has_room_for_every_run();
    test_fixed_line_height_stays();
    test_text_stops_at_the_limit();
    test_styles_travel_with_text();
#ifndef _WIN32
    test_styles_stay_with_their_own_text();
#endif
    test_styled_text_is_drawn_in_its_styles();
    test_menu_items();
    test_dialogs();
    test_drawing_helpers();
    test_copy_palette();
    test_color_picker_package();
    test_protect_entry();
    test_notifications();
    test_system_calls();
#if RT_CPU_PPC
    test_imports();
#endif
    if (failures)
        fprintf(stderr, "toolbox tests: %d failure(s)\n", failures);
    else
        printf("toolbox tests: ok\n");
    return failures ? 1 : 0;
}
