#include <stdio.h>
#include <string.h>
#include <windows.h>
#include "runtime.h"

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
const char *const rt_import_names[] = {NULL};
const int rt_import_count = 0;
const CodeFragment rt_fragment = {0};
#else
const CodeModule rt_modules[] = {{0}};
const int rt_module_count = 0;
const uint32_t rt_jump_table_offset = 0, rt_jump_table_size = 0;
const uint32_t rt_below_a5 = 0x20000, rt_above_a5 = 0x20000;
#endif

const RtGame rt_game = {
    .name = "sdl resize test",
    .data_dir = ".",
    .default_save = "save.dat",
    .default_scale = 1,
    .modern_controls = 0,
    .enhancements_menu = 0,
    .screen_depth = 32,
    .init = NULL,
};

static const char window_title[] = "centris-sdl-resize-gutter-test";

struct find_window_ctx {
    HWND hwnd;
};

static BOOL CALLBACK find_window_proc(HWND hwnd, LPARAM lp) {
    char title[256];
    struct find_window_ctx *ctx = (struct find_window_ctx *)lp;
    if (GetWindowTextA(hwnd, title, sizeof title) && !strcmp(title, window_title)) {
        ctx->hwnd = hwnd;
        return FALSE;
    }
    return TRUE;
}

static HWND find_test_window(void) {
    struct find_window_ctx ctx = {NULL};
    EnumThreadWindows(GetCurrentThreadId(), find_window_proc, (LPARAM)&ctx);
    return ctx.hwnd;
}

static void pump_frames(int count) {
    for (int i = 0; i < count; i++) plat_pump(0);
}

int main(void) {
    screen_w = 800;
    screen_h = 600;
    screen_fixed = true;
    rt_init(false, 2, NULL);

    uint32_t pixels = LAYOUT_PIXELS_START;
    for (int i = 0; i < 200 * 60; i++) {
        mem[pixels + i * 4 + 1] = 0x20;
        mem[pixels + i * 4 + 2] = 0x40;
        mem[pixels + i * 4 + 3] = 0x60;
    }

    int id = plat_win_create(0, 0, 0, window_title);
    CHECK(id > 0);
    plat_win_set_frame(id, mkrect(0, 0, 60, 200), pixels, 200, 60, 32, 0);
    plat_win_show(id, 1, 1);
    pump_frames(4);
    plat_win_dirty(id);
    plat_present();

    HWND hwnd = find_test_window();
    CHECK(hwnd != NULL);
    RECT before = {0};
    if (hwnd) CHECK(GetClientRect(hwnd, &before));

    int x = before.right + 5;
    int y = before.bottom / 2;
    if (hwnd) {
        RECT outer;
        CHECK(GetWindowRect(hwnd, &outer));
        CHECK(SetWindowPos(hwnd, NULL, 0, 0, outer.right - outer.left + 20, outer.bottom - outer.top,
                           SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE));
    }
    plat_flush_events();

    uint32_t unpresented = 0;
    CHECK(!plat_win_read_pixel(id, x, y, &unpresented));

    plat_win_dirty(id);
    plat_present();

    RECT after = {0};
    if (hwnd) CHECK(GetClientRect(hwnd, &after));
    uint32_t gutter = 0, content = 0;
    CHECK(after.right > before.right);
    CHECK(x < after.right);
    CHECK(plat_win_read_pixel(id, x, y, &gutter));
    CHECK_EQ(gutter, 0xF0F0F0);
    CHECK(plat_win_read_pixel(id, 0, 0, &content));
    CHECK_EQ(content, 0x204060);

    for (int i = 0; i < 200 * 60; i++) {
        mem[pixels + i * 4 + 1] = 0x80;
        mem[pixels + i * 4 + 2] = 0x00;
        mem[pixels + i * 4 + 3] = 0x00;
    }
    CHECK(plat_win_read_pixel(id, x, y, &gutter));
    CHECK_EQ(gutter, 0xF0F0F0);
    CHECK(plat_win_read_pixel(id, 0, 0, &content));
    CHECK_EQ(content, 0x204060);

    plat_shutdown();
    if (failures)
        fprintf(stderr, "sdl resize tests: %d failure(s)\n", failures);
    else
        printf("sdl resize tests: ok\n");
    return failures ? 1 : 0;
}
