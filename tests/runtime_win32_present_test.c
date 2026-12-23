/* Windows integration test for the legacy Win32 presentation backend: blit() must not clear the
 * presented pixels before StretchDIBits, and must still paint the surrounding margins. The build
 * redirects FillRect/StretchDIBits to recording stand-ins in this translation unit. */
#include <stdio.h>
#include <string.h>
#include <windows.h>
#undef FillRect
#undef StretchDIBits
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
#else
const CodeModule rt_modules[] = {{0}};
const int rt_module_count = 0;
const uint32_t rt_jump_table_offset = 0, rt_jump_table_size = 0;
const uint32_t rt_below_a5 = 0x20000, rt_above_a5 = 0x20000;
#endif

const RtGame rt_game = {
    .name = "win32 present test",
    .data_dir = ".",
    .default_save = "save.dat",
    .default_scale = 1,
    .modern_controls = 0,
    .enhancements_menu = 0,
    .screen_depth = 32,
    .init = NULL,
};

static RECT fill_calls[16];
static int nfill;
static RECT stretch_calls[8];
static int nstretch;

int WINAPI test_FillRect(HDC dc, const RECT *r, HBRUSH br) {
    (void)dc;
    (void)br;
    if (r && nfill < (int)(sizeof fill_calls / sizeof fill_calls[0])) fill_calls[nfill++] = *r;
    return 1;
}

int WINAPI test_StretchDIBits(HDC dc, int x, int y, int w, int h, int sx, int sy, int sw, int sh,
                              const void *bits, const BITMAPINFO *bmi, UINT usage, DWORD rop) {
    (void)dc; (void)sx; (void)sy; (void)sw; (void)sh; (void)bits; (void)bmi; (void)usage; (void)rop;
    if (nstretch < (int)(sizeof stretch_calls / sizeof stretch_calls[0])) {
        RECT r = {x, y, x + w, y + h};
        stretch_calls[nstretch++] = r;
    }
    return h;
}

static const char window_title[] = "centris-win32-present-test";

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

static void clear_capture(void) {
    nfill = 0;
    nstretch = 0;
}

static long long rect_area(RECT r) {
    long long w = (long long)r.right - r.left, h = (long long)r.bottom - r.top;
    return w > 0 && h > 0 ? w * h : 0;
}

static RECT rect_intersect(RECT a, RECT b) {
    RECT r = {a.left > b.left ? a.left : b.left, a.top > b.top ? a.top : b.top,
              a.right < b.right ? a.right : b.right, a.bottom < b.bottom ? a.bottom : b.bottom};
    return r;
}

static int rects_overlap(RECT a, RECT b) {
    return rect_area(rect_intersect(a, b)) > 0;
}

static int fills_overlap(const RECT *content) {
    for (int i = 0; i < nfill; i++)
        if (rects_overlap(fill_calls[i], *content)) return 1;
    return 0;
}

static long long clipped_fill_area(const RECT *clip) {
    long long total = 0;
    for (int i = 0; i < nfill; i++) total += rect_area(rect_intersect(fill_calls[i], *clip));
    return total;
}

int main(void) {
    screen_w = 800;
    screen_h = 600;
    screen_fixed = true;
    rt_init(false, 2, NULL);

    uint32_t pixels = LAYOUT_PIXELS_START;
    for (int i = 0; i < 100 * 50; i++) {
        mem[pixels + i * 4 + 1] = 0x20;
        mem[pixels + i * 4 + 2] = 0x40;
        mem[pixels + i * 4 + 3] = 0x60;
    }

    int id = plat_win_create(0, 0, 0, window_title);
    CHECK(id > 0);
    plat_win_set_frame(id, mkrect(0, 0, 50, 100), pixels, 100, 50, 32, 0);
    plat_win_show(id, 1, 1);
    pump_frames(4);

    HWND hwnd = find_test_window();
    CHECK(hwnd != NULL);

    /* With the client exactly covered by the frame, nothing outside it should be cleared. */
    clear_capture();
    plat_win_dirty(id);
    plat_present();
    RECT client = {0};
    if (hwnd) CHECK(GetClientRect(hwnd, &client));
    CHECK_EQ(nstretch, 1);
    RECT content = {0};
    if (nstretch > 0) content = stretch_calls[0];
    CHECK(!fills_overlap(&content));
    CHECK_EQ(clipped_fill_area(&client), rect_area(client) - rect_area(rect_intersect(client, content)));

    /* Enlarged clients paint only margins around the unchanged content rectangle. */
    if (hwnd) {
        RECT outer;
        CHECK(GetWindowRect(hwnd, &outer));
        CHECK(SetWindowPos(hwnd, NULL, 0, 0, outer.right - outer.left + 40, outer.bottom - outer.top + 30,
                           SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE));
    }
    plat_flush_events();
    RECT enlarged = {0};
    if (hwnd) CHECK(GetClientRect(hwnd, &enlarged));
    CHECK(enlarged.right > client.right && enlarged.bottom > client.bottom);

    clear_capture();
    plat_win_dirty(id);
    plat_present();
    CHECK_EQ(nstretch, 1);
    content = (RECT){0, 0, 0, 0};
    if (nstretch > 0) content = stretch_calls[0];
    CHECK(!fills_overlap(&content));
    CHECK(nfill > 0);
    CHECK_EQ(clipped_fill_area(&enlarged),
             rect_area(enlarged) - rect_area(rect_intersect(enlarged, content)));

    /* A frame that cannot be presented still gets the whole client background. */
    plat_win_set_frame(id, mkrect(0, 0, 50, 100), 0, 100, 50, 32, 0);
    clear_capture();
    plat_win_dirty(id);
    plat_present();
    CHECK_EQ(nstretch, 0);
    RECT failed = {0};
    if (hwnd) CHECK(GetClientRect(hwnd, &failed));
    CHECK_EQ(clipped_fill_area(&failed), rect_area(failed));

    plat_shutdown();
    if (failures)
        fprintf(stderr, "win32 present tests: %d failure(s)\n", failures);
    else
        printf("win32 present tests: ok\n");
    return failures ? 1 : 0;
}
