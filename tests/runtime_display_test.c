/* Deterministic headless coverage of the display model, full-screen windows, page flips and
 * Palette Manager, built and run against the runtime for both 68k and PowerPC. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runtime.h"
#include "display.h"
#include "qd.h"
#include "wm.h"
#include "palette.h"
#include "pixels.h"

static int failures;
#define CHECK(cond) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)
#define CHECK_EQ(a, b) do { \
    long long _a = (long long)(a), _b = (long long)(b); \
    if (_a != _b) { fprintf(stderr, "FAIL %s:%d: %s = %lld, expected %lld\n", __FILE__, __LINE__, #a, _a, _b); failures++; } \
} while (0)

/* ---- generated program stubs -------------------------------------------------------- */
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
const char *const rt_import_names[] = {
    "HasDepth", "SetDepth", "TestDeviceAttribute", "GetNewPalette", "NewPalette",
    "DisposePalette", "GetPalette", "SetPalette", "ActivatePalette", "AnimateEntry",
    "AnimatePalette", "GetEntryColor", "SetEntryColor", "PmForeColor", "PmBackColor",
    "GetMainDevice", "GetGDevice", "SetGDevice", "GetDeviceList", "GetNextDevice",
    "GetMaxDevice", "InitGDevice", "NewGDevice", "DisposeGDevice", "GetCTable",
    "DisposeCTable", "SetDeviceAttribute", "DrawMenuBar", "InvalMenuBar",
};
const int rt_import_count = (int)(sizeof rt_import_names / sizeof rt_import_names[0]);
#else
const CodeModule rt_modules[] = {{0}};
const int rt_module_count = 0;
const uint32_t rt_jump_table_offset = 0, rt_jump_table_size = 0;
const uint32_t rt_below_a5 = 0x20000, rt_above_a5 = 0x20000;
#endif

const RtGame rt_game = {
    .name = "display test",
    .data_dir = ".",
    .default_save = "save.dat",
    .default_scale = 1,
    .modern_controls = 0,
    .enhancements_menu = 0,
    .screen_depth = 8,
    .init = NULL,
};

/* ---- trap helpers -------------------------------------------------------------------- */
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

static short palette_dispatch(uint32_t selector, uint32_t gdh, int depth, int which, int flags) {
    uint32_t save = cpu.a[7];
    PUSH16(0);
    PUSH32(gdh);
    PUSH16((uint32_t)depth & 0xFFFFu);
    PUSH16((uint32_t)which & 0xFFFFu);
    PUSH16((uint32_t)flags & 0xFFFFu);
    cpu.d[0] = selector;
    TRAP(0xAAA2);
    uint32_t r = POP16();
    cpu.a[7] = save;
    return (int16_t)r;
}

/* MPW headers load the selector as a 16-bit value into D0. */
static short has_depth(uint32_t gdh, int depth, int which, int flags) {
    return palette_dispatch(0x0A14u, gdh, depth, which, flags);
}
static short set_depth(uint32_t gdh, int depth, int which, int flags) {
    return palette_dispatch(0x0A13u, gdh, depth, which, flags);
}

static uint32_t make_src_ctab(const uint32_t *rgbs, int n) {
    uint32_t h = mm_new_handle(8u + 8u * (uint32_t)n);
    uint32_t p = deref(h);
    memset(mem + p, 0, 8 + (size_t)n * 8);
    WR32(p, 8);
    WR16(p + 4, 0x8000);
    WR16(p + 6, (uint16_t)(n - 1));
    for (int i = 0; i < n; i++) {
        WR16(p + 8 + i * 8, (uint16_t)i);
        rgb_to_mac(rgbs[i], p + 8 + i * 8 + 2);
    }
    return h;
}

static void put_raw(int x, int y, uint32_t raw) {
    Surface s = {display_draw_page(), display_row_bytes(), display_depth(), display_bounds(), qd_display_ctab()};
    qd_surface_put_raw(&s, x, y, raw);
}

/* A free-standing PixMap handle (not owned by a window) with the given pixel base. */
static uint32_t make_pixmap_h(uint32_t base, int width, int height, int depth, uint32_t ctab) {
    uint32_t h = mm_new_handle(50);
    uint32_t pm = deref(h);
    if (!pm) return 0;
    memset(mem + pm, 0, 50);
    WR32(pm, 0x100000); /* qd_pixmap_set skips records with a null current base */
    qd_pixmap_set(pm, base, display_pixmap_row_bytes(width, depth), mkrect(0, 0, height, width), depth, ctab);
    return h;
}

/* A 'pltt' resource with two entries: red and blue. */
static const uint8_t pltt_res[] = {
    0x00, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0xFF, 0xFF, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0xFF, 0xFF, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
};

#if RT_CPU_PPC
static int import_index(const char *name) {
    for (int i = 0; i < rt_import_count; i++)
        if (!strcmp(rt_import_names[i], name)) return i;
    return -1;
}
static int call_import(const char *name) {
    int i = import_index(name);
    if (i < 0) {
        fprintf(stderr, "FAIL: import %s is not in the program's import list\n", name);
        failures++;
        return 0;
    }
    ppc_call_import((unsigned)i);
    return 1;
}
#endif

static void test_modes(void) {
    uint32_t main_gd = qd_get_device_list();
    CHECK(main_gd != 0);
    CHECK_EQ(main_gd, RD32(LM_MainDevice));
    CHECK_EQ(main_gd, RD32(LM_DeviceList));
    CHECK(display_initialized());
    CHECK_EQ(display_width(), 800);
    CHECK_EQ(display_height(), 600);
    CHECK_EQ(display_depth(), 8);
    CHECK_EQ(display_row_bytes(), 800);
    CHECK_EQ(SCREEN_W, 800);
    CHECK_EQ(SCREEN_H, 600);
    Rect bounds = display_bounds();
    CHECK(bounds.top == 0 && bounds.left == 0 && bounds.bottom == 600 && bounds.right == 800);
    CHECK_EQ(display_mode_count(), 42);
    DisplayMode m0, mlast;
    CHECK(display_mode_info(0, &m0));
    CHECK(display_mode_info(display_mode_count() - 1, &mlast));
    CHECK_EQ(m0.id, DISPLAY_MODE_ID_BASE);
    CHECK_EQ(mlast.id, DISPLAY_MODE_ID_BASE + 41);
    CHECK(mlast.width == 800 && mlast.height == 600 && mlast.depth == 32);
    CHECK_EQ(display_mode_id_for(800, 600, 8), display_current_mode_id());
    CHECK(display_current_mode_id() >= DISPLAY_MODE_ID_BASE);
    CHECK(display_mode_id_for(999, 999, 8) == 0);
    CHECK(display_mode_index_for(1024, 768, 8) < 0);
    for (int d = 0; d < 6; d++) {
        static const int depths[6] = {1, 2, 4, 8, 16, 32};
        CHECK(display_mode_supported(640, 480, depths[d]));
        CHECK(display_mode_id_for(640, 480, depths[d]) >= DISPLAY_MODE_ID_BASE);
    }
    CHECK(!display_mode_supported(1024, 768, 32));
    CHECK_EQ(display_front_page(), display_draw_page());
    CHECK(!display_double_buffered());
    CHECK(display_vblank_locked());
    CHECK_EQ(display_flip_count(), 0);

    uint32_t pm = deref(RD32(deref(main_gd) + 22));
    CHECK_EQ(RD32(pm), display_draw_page());
    CHECK_EQ(RD16(pm + 32), 8);
    CHECK_EQ(RD32(pm + 42), qd_display_ctab());
    CHECK_EQ(RD32(LM_ScrnBase), display_draw_page());
    CHECK_EQ(RD16(deref(main_gd) + 2) > 0, 1);

    /* HasDepth returns the mode identifier for main-screen modes. */
    short id_800 = display_mode_id_for(800, 600, 8);
    CHECK_EQ(has_depth(main_gd, 8, 0, 0), id_800);
    /* PaletteDispatch also accepts the full 32-bit selector, the bare selector and a
     * 16-bit selector resting in the low half of a dirty D0. */
    CHECK_EQ(palette_dispatch(0x000A0014u, main_gd, 8, 0, 0), id_800);
    CHECK_EQ(palette_dispatch(0x0014u, main_gd, 8, 0, 0), id_800);
    CHECK_EQ(palette_dispatch(0xDEAD0A14u, main_gd, 8, 0, 0), id_800);
    CHECK_EQ(palette_dispatch(0x000A0013u, main_gd, 8, 0, 0), 0);
    CHECK_EQ(palette_dispatch(0x0013u, main_gd, 8, 0, 0), 0);
    CHECK_EQ(has_depth(main_gd, 800, 0, 0), 0);
    CHECK(has_depth(main_gd, 3, 0, 0) == 0);
    CHECK(has_depth(main_gd, 1, 0, 0) != 0);
    CHECK(has_depth(main_gd, 32, 0, 0) != 0);
    /* Monochrome flag (gdDevType bit 0) only allows up to 8 bits. */
    CHECK(has_depth(main_gd, 8, 1, 0) != 0);
    CHECK_EQ(has_depth(main_gd, 16, 1, 0), 0);
    CHECK_EQ(set_depth(main_gd, 16, 1, 1), 0);
    CHECK(qd_test_device_attribute(main_gd, 0) == 1);
    CHECK_EQ(set_depth(main_gd, 16, 1, 0), cDepthErr);
    CHECK_EQ(display_depth(), 16);
    CHECK_EQ(set_depth(main_gd, 8, 1, 0), 0);
    CHECK(qd_test_device_attribute(main_gd, 0) == 0);
    CHECK_EQ(set_depth(main_gd, 16, 1, 0), cDepthErr); /* monochrome only up to 8 bits */
    CHECK_EQ(display_depth(), 8);
    CHECK_EQ(set_depth(main_gd, 8, 1, 1), 0);
    CHECK(qd_test_device_attribute(main_gd, 0) == 1);
    CHECK_EQ(set_depth(main_gd, 32, 1, 1), 0);

    /* SetDepth to another geometry/depth through a mode identifier. */
    short mode_640_4 = display_mode_id_for(640, 480, 4);
    CHECK(mode_640_4 >= DISPLAY_MODE_ID_BASE);
    CHECK_EQ(set_depth(main_gd, mode_640_4, 0, 0), 0);
    CHECK_EQ(display_width(), 640);
    CHECK_EQ(display_height(), 480);
    CHECK_EQ(display_depth(), 4);
    CHECK_EQ(display_row_bytes(), 320);
    CHECK_EQ(display_current_mode_id(), mode_640_4);
    CHECK_EQ(display_mode_id_for(640, 480, 4), mode_640_4);
    CHECK_EQ(SCREEN_W, 640);
    CHECK_EQ(SCREEN_H, 480);
    pm = deref(RD32(deref(main_gd) + 22));
    CHECK_EQ(RD32(pm), display_draw_page());
    CHECK_EQ(RD16(pm + 32), 4);
    Rect gdrect = rd_rect(deref(main_gd) + 34);
    CHECK(gdrect.bottom == 480 && gdrect.right == 640);
    CHECK_EQ(set_depth(main_gd, 0x7FFF, 0, 0), cDepthErr);
    CHECK_EQ(set_depth(main_gd, 3, 0, 0), cDepthErr);
    CHECK_EQ(set_depth(main_gd, display_mode_id_for(1024, 768, 8), 0, 0), cDepthErr);
    (void)qd_set_depth(main_gd, 0, 0, 0);
    CHECK_EQ(display_depth(), 4);

    /* TestDeviceAttribute / SetDeviceAttribute 68k traps. */
    CHECK(call_trap(0xAA2C, 'B', "LW", main_gd, 15) == 1);
    CHECK(call_trap(0xAA2C, 'B', "LW", main_gd, 9) == 0);
    call_trap(0xAA2D, 'V', "LWB", main_gd, 9, 1);
    CHECK(call_trap(0xAA2C, 'B', "LW", main_gd, 9) == 1);
    call_trap(0xAA2D, 'V', "LWB", main_gd, 9, 0);
    CHECK(call_trap(0xAA2C, 'B', "LW", main_gd, 9) == 0);

    /* Back to native geometry/depth. */
    CHECK_EQ(set_depth(main_gd, display_mode_id_for(800, 600, 8), 0, 0), 0);
    CHECK_EQ(display_width(), 800);
    CHECK_EQ(display_height(), 600);
    CHECK_EQ(display_depth(), 8);
    CHECK_EQ(display_row_bytes(), 800);
}

static void test_devices(void) {
    uint32_t main_gd = qd_get_device_list();
    CHECK_EQ(call_trap(0xAA2A, 'L', ""), main_gd);           /* GetMainDevice */
    CHECK_EQ(call_trap(0xAA29, 'L', ""), main_gd);           /* GetDeviceList */
    CHECK_EQ(call_trap(0xAA2B, 'L', "L", main_gd), 0);       /* GetNextDevice */
    uint32_t main_gd_d = deref(main_gd);
    short main_id = (short)RD16(main_gd_d + 2);
    CHECK(main_id > 0);

    short mode_320_8 = display_mode_id_for(320, 200, 8);
    uint32_t gdh = call_trap(0xAA2F, 'L', "WL", 5, mode_320_8); /* NewGDevice */
    CHECK(gdh != 0);
    uint32_t gd = deref(gdh);
    CHECK_EQ(RD16(gd + 0), 5);
    CHECK(RD16(gd + 2) != (uint16_t)main_id);
    CHECK_EQ(RD16(gd + 4), 0); /* clutType */
    CHECK_EQ(RD16(gd + 20) & 1, 1); /* gdDevType */
    CHECK_EQ(call_trap(0xAA2B, 'L', "L", main_gd), gdh);
    CHECK_EQ(call_trap(0xAA2B, 'L', "L", gdh), 0);
    Rect r = rd_rect(gd + 34);
    CHECK(r.bottom == 200 && r.right == 320);
    uint32_t pmh = RD32(gd + 22);
    uint32_t pm = deref(pmh);
    CHECK(pm != 0);
    CHECK_EQ(RD16(pm + 32), 8);
    CHECK_EQ(RD32(pm + 42) != 0, 1);
    uint32_t rectp = mm_new_ptr(8);
    wr_rect(rectp, mkrect(0, 0, 200, 320));
    uint32_t maxgd = call_trap(0xAA27, 'L', "L", rectp); /* GetMaxDevice */
    CHECK(maxgd == main_gd || maxgd == gdh);
    CHECK(maxgd != 0);

    /* SetDepth on an offscreen GDevice changes its depth and pixel map. */
    CHECK_EQ(set_depth(gdh, 16, 0, 0), 0);
    CHECK_EQ(RD16(gd + 4), 2); /* directType */
    CHECK_EQ(RD16(deref(RD32(gd + 22)) + 32), 16);
    CHECK_EQ(set_depth(gdh, 2, 0, 0), 0);
    CHECK_EQ(RD16(gd + 4), 0);
    CHECK_EQ(RD16(deref(RD32(gd + 22)) + 32), 2);
    CHECK_EQ(set_depth(gdh, 3, 0, 0), cDepthErr);

    call_trap(0xAA30, 'V', "L", gdh); /* DisposeGDevice */
    CHECK_EQ(call_trap(0xAA2B, 'L', "L", main_gd), 0);

    /* InitGDevice on an allocated handle registers it once. */
    uint32_t ih = mm_new_handle(62);
    short mode_320_4 = display_mode_id_for(320, 240, 4);
    call_trap(0xAA2E, 'V', "WLL", 9, mode_320_4, ih); /* InitGDevice */
    uint32_t id = deref(ih);
    CHECK_EQ(RD16(id + 0), 9);
    CHECK_EQ(RD16(id + 4), 0);
    Rect ir = rd_rect(id + 34);
    CHECK(ir.bottom == 240 && ir.right == 320);
    CHECK_EQ(call_trap(0xAA2B, 'L', "L", main_gd), ih);
    CHECK_EQ(call_trap(0xAA2B, 'L', "L", ih), 0);
    call_trap(0xAA30, 'V', "L", ih);
    CHECK_EQ(call_trap(0xAA2B, 'L', "L", main_gd), 0);

    /* SetGDevice/GetGDevice currently return the main device. */
    CHECK_EQ(call_trap(0xAA32, 'L', ""), main_gd); /* GetGDevice */
    call_trap(0xAA31, 'V', "L", main_gd);           /* SetGDevice */
    CHECK_EQ(RD32(LM_TheGDevice), main_gd);
    mm_dispose_ptr(rectp);
}

static void test_fullscreen_and_flips(void) {
    uint32_t main_gd = qd_get_device_list();
    Rect bounds = display_bounds();
    uint32_t win = wm_new_window(0, bounds, "full", 1, 0, 0xFFFFFFFFu, 0, 0, 1);
    CHECK(win != 0);
    CHECK_EQ(wm_front(), win);
    CHECK_EQ(wm_is_fullscreen(win), 1);
    uint32_t pmh = RD32(win + CPORT_PIXMAP);
    uint32_t pm = deref(pmh);
    CHECK_EQ(RD32(pm), display_draw_page());

    /* Drawing through the window port writes the shared display page. */
    qd_set_port(win);
    uint32_t rectp = mm_new_ptr(8);
    uint32_t rgbp = mm_new_ptr(8);
    wr_rect(rectp, mkrect(10, 10, 20, 20));
    rgb_to_mac(0x000000, rgbp);
    call_trap(0xAA14, 'V', "L", rgbp); /* RGBForeColor */
    call_trap(0xA8A2, 'V', "L", rectp); /* PaintRect */
    CHECK_EQ(RD32(pm), display_draw_page());
    uint32_t black_raw = qd_rgb_to_raw(8, qd_display_ctab(), 0x000000);
    CHECK_EQ(display_draw_raw(12, 12), black_raw);
    CHECK_EQ(wm_screen_pixel(12, 12), 0x000000);
    CHECK_EQ(wm_content_pixel(win, 12, 12), 0x000000);
    /* Local coordinate 0,0 is inside the full-screen window at the display origin. */
    CHECK_EQ(wm_content_pixel(win, 0, 0) != 0xFFFFFFFFu, 1);

    /* A full-screen window stops being full-screen when the mode no longer matches its bounds,
     * and shares the new display page again when the mode returns. */
    short mode_640_4 = display_mode_id_for(640, 480, 4);
    CHECK_EQ(set_depth(main_gd, mode_640_4, 0, 0), 0);
    CHECK_EQ(wm_is_fullscreen(win), 0);
    CHECK_EQ(display_width(), 640);
    CHECK_EQ(display_height(), 480);
    CHECK_EQ(display_depth(), 4);
    CHECK_EQ(set_depth(main_gd, display_mode_id_for(800, 600, 8), 0, 0), 0);
    CHECK_EQ(wm_is_fullscreen(win), 1);
    CHECK_EQ(RD32(deref(RD32(win + CPORT_PIXMAP))), display_draw_page());

    /* Double buffering: front and draw pages are distinct; a flip waits for a vblank tick. */
    uint32_t idx_white = qd_rgb_to_raw(8, qd_display_ctab(), 0xFFFFFF);
    uint32_t idx_black = qd_rgb_to_raw(8, qd_display_ctab(), 0x000000);
    put_raw(100, 100, idx_white);
    CHECK_EQ(display_set_double_buffer(1), 0);
    CHECK(display_double_buffered());
    uint32_t front = display_front_page(), drawp = display_draw_page();
    CHECK(front != drawp);
    CHECK_EQ(RD32(deref(RD32(win + CPORT_PIXMAP))), drawp);
    CHECK_EQ(wm_screen_pixel(100, 100), 0xFFFFFF);
    put_raw(100, 100, idx_black);
    CHECK_EQ(display_front_raw(100, 100), idx_white);
    CHECK_EQ(display_draw_raw(100, 100), idx_black);
    CHECK_EQ(display_flip(), 0);
    CHECK(display_flip_pending());
    CHECK_EQ(display_flip_count(), 0);
    CHECK_EQ(wm_screen_pixel(100, 100), 0xFFFFFF); /* back buffer is not visible yet */
    uint32_t before = display_vblank_count();
    uint32_t t0 = plat_ticks();
    plat_sleep_ms(100);
    ticks_update();
    CHECK(plat_ticks() > t0);
    CHECK(!display_flip_pending());
    CHECK_EQ(display_flip_count(), 1);
    CHECK(display_vblank_count() > before);
    CHECK_EQ(display_front_page(), drawp);
    CHECK_EQ(display_draw_page(), front);
    CHECK_EQ(wm_screen_pixel(100, 100), 0x000000);
    CHECK_EQ(RD32(deref(RD32(win + CPORT_PIXMAP))), display_draw_page());

    /* With vblank locking off a flip completes immediately. */
    display_set_vblank_locked(0);
    put_raw(100, 100, idx_white);
    CHECK_EQ(display_flip(), 0);
    CHECK(!display_flip_pending());
    CHECK_EQ(display_flip_count(), 2);
    CHECK_EQ(wm_screen_pixel(100, 100), 0xFFFFFF);
    display_set_vblank_locked(1);

    /* flip_now swaps at once even while vblank locked. */
    put_raw(100, 100, idx_black);
    CHECK_EQ(display_flip(), 0);
    CHECK(display_flip_pending());
    CHECK_EQ(display_flip_now(), 0);
    CHECK(!display_flip_pending());
    CHECK_EQ(display_flip_count(), 3);
    CHECK_EQ(wm_screen_pixel(100, 100), 0x000000);

    /* Turning double buffering off keeps the visible page. */
    put_raw(100, 100, idx_white);
    CHECK_EQ(display_flip_now(), 0);
    CHECK_EQ(wm_screen_pixel(100, 100), 0xFFFFFF);
    CHECK_EQ(display_set_double_buffer(0), 0);
    CHECK(!display_double_buffered());
    CHECK_EQ(display_front_page(), display_draw_page());
    CHECK_EQ(wm_screen_pixel(100, 100), 0xFFFFFF);
    CHECK_EQ(RD32(deref(RD32(win + CPORT_PIXMAP))), display_draw_page());

    mm_dispose_ptr(rectp);
    mm_dispose_ptr(rgbp);
    wm_dispose(win, 1);
    CHECK_EQ(wm_front(), 0);

    /* A maximized window starts below the menu bar but still uses the screen as its backing
     * store. Games drawing directly through the screen PixMap must remain visible through it. */
    Rect maximized = bounds;
    maximized.top += MBAR_H;
    win = wm_new_window(0, maximized, "", 1, 2, 0xFFFFFFFFu, 0, 0, 1);
    CHECK(win != 0);
    CHECK_EQ(wm_is_fullscreen(win), 1);
    CHECK_EQ(RD32(deref(RD32(win + CPORT_PIXMAP))), display_draw_page());
    put_raw(100, 100, idx_black);
    CHECK_EQ(wm_screen_pixel(100, 100), 0x000000);
    wm_dispose(win, 1);

    maximized.left += 1;
    win = wm_new_window(0, maximized, "", 1, 2, 0xFFFFFFFFu, 0, 0, 1);
    CHECK(win != 0);
    CHECK_EQ(wm_is_fullscreen(win), 0);
    wm_dispose(win, 1);
    CHECK_EQ(wm_front(), 0);
}

/* Pixel arena addresses (LAYOUT_PIXELS_START and above) must survive the BitMap/PixMap and
 * host-blitter paths; ADDR_MASK would truncate them into low memory. */
static void test_pixel_arena_surfaces(void) {
    CHECK_EQ(display_width(), 800);
    CHECK_EQ(display_height(), 600);
    CHECK_EQ(display_depth(), 8);
    CHECK(!display_double_buffered());
    uint32_t win = wm_new_window(0, display_bounds(), "arena", 1, 0, 0xFFFFFFFFu, 0, 0, 1);
    CHECK(win != 0);
    qd_set_port(win);

    uint32_t ctab = qd_display_ctab();
    uint32_t drawp = display_draw_page();
    CHECK(drawp >= LAYOUT_PIXELS_START && drawp < LAYOUT_PIXELS_END);

    /* A non-window PixMap pointing at the display draw page. */
    uint32_t screen_pm_h = make_pixmap_h(drawp, display_width(), display_height(), 8, ctab);
    uint32_t screen_pm = deref(screen_pm_h);
    CHECK(screen_pm != 0);
    CHECK_EQ(RD32(screen_pm), drawp);

    uint32_t heap_pixels = mm_new_ptr(16 * 16);
    memset(mem + heap_pixels, 0, 16 * 16);
    uint32_t heap_pm_h = make_pixmap_h(heap_pixels, 16, 16, 8, ctab);
    uint32_t heap_pm = deref(heap_pm_h);
    CHECK(heap_pm != 0);
    Surface heap_s = {heap_pixels, 16, 8, mkrect(0, 0, 16, 16), ctab};
    uint32_t rect_src = mm_new_ptr(8);
    uint32_t rect_dst = mm_new_ptr(8);

    /* Reading the draw page through a non-window PixMap. The source pixel sits at byte offset
     * 0x40000 (empty code space), which a masked base would read as zero instead of index 3. */
    put_raw(544, 327, 3);
    put_raw(559, 342, 4);
    wr_rect(rect_src, mkrect(327, 544, 343, 560));
    wr_rect(rect_dst, mkrect(0, 0, 16, 16));
    call_trap(0xA8EC, 'V', "LLLLWL", screen_pm, heap_pm, rect_src, rect_dst, 0, 0); /* CopyBits */
    CHECK_EQ(qd_surface_get_raw(&heap_s, 0, 0), 3);
    CHECK_EQ(qd_surface_get_raw(&heap_s, 15, 15), 4);

    /* Drawing into the draw page through the same non-window PixMap. */
    qd_surface_put_raw(&heap_s, 0, 0, 5);
    qd_surface_put_raw(&heap_s, 3, 3, 7);
    wr_rect(rect_src, mkrect(0, 0, 4, 4));
    wr_rect(rect_dst, mkrect(400, 600, 404, 604));
    call_trap(0xA8EC, 'V', "LLLLWL", heap_pm, screen_pm, rect_src, rect_dst, 0, 0);
    CHECK_EQ(display_draw_raw(600, 400), 5);
    CHECK_EQ(display_draw_raw(603, 403), 7);

    /* An offscreen GDevice's pixmap lives in the pixel arena too. */
    short mode_320_8 = display_mode_id_for(320, 200, 8);
    uint32_t gdh = call_trap(0xAA2F, 'L', "WL", 5, (uint32_t)(int32_t)mode_320_8); /* NewGDevice */
    CHECK(gdh != 0);
    uint32_t gd = deref(gdh);
    uint32_t off_pm = deref(RD32(gd + 22));
    CHECK(off_pm != 0);
    uint32_t off_base = RD32(off_pm);
    CHECK(off_base >= LAYOUT_PIXELS_START && off_base < LAYOUT_PIXELS_END);
    uint32_t off_ctab = RD32(off_pm + 42);
    int off_rb = display_pixmap_row_bytes(320, 8);
    Surface off_s = {off_base, off_rb, 8, mkrect(0, 0, 200, 320), off_ctab};
    uint32_t off_black = qd_rgb_to_raw(8, off_ctab, 0x000000);
    CHECK_EQ(qd_surface_get_raw(&off_s, 10, 10), off_black);

    /* Draw from a heap PixMap into the offscreen GDevice PixMap. */
    qd_surface_put_raw(&heap_s, 0, 0, 5);
    wr_rect(rect_src, mkrect(0, 0, 4, 4));
    wr_rect(rect_dst, mkrect(10, 10, 14, 14));
    call_trap(0xA8EC, 'V', "LLLLWL", heap_pm, off_pm, rect_src, rect_dst, 0, 0);
    CHECK_EQ(qd_surface_get_raw(&off_s, 10, 10), 5);

    /* Read back from the offscreen GDevice PixMap. */
    qd_surface_put_raw(&off_s, 20, 10, 6);
    wr_rect(rect_src, mkrect(10, 20, 14, 24));
    wr_rect(rect_dst, mkrect(4, 4, 8, 8));
    call_trap(0xA8EC, 'V', "LLLLWL", off_pm, heap_pm, rect_src, rect_dst, 0, 0);
    CHECK_EQ(qd_surface_get_raw(&heap_s, 4, 4), 6);
    call_trap(0xAA30, 'V', "L", gdh); /* DisposeGDevice */

    mm_dispose_handle(screen_pm_h);
    mm_dispose_handle(heap_pm_h);
    mm_dispose_ptr(heap_pixels);
    mm_dispose_ptr(rect_src);
    mm_dispose_ptr(rect_dst);
    wm_dispose(win, 1);
    CHECK_EQ(wm_front(), 0);
}

static uint32_t write_popup_script(const char *path)
{
    FILE *f = fopen(path, "w");
    if (!f) return 0;
    fputs("mousedown 110 105\nwait 2\nmousemove 110 140\nwait 2\nmouseup\n", f);
    fclose(f);
    return 1;
}

static uint32_t write_popup_cancel_script(const char *path)
{
    FILE *f = fopen(path, "w");
    if (!f) return 0;
    fputs("mousedown 110 105\nwait 2\nmousemove 300 300\nwait 2\nmouseup\n", f);
    fclose(f);
    return 1;
}

static void test_popup_menu_select(void)
{
    const char *dir = getenv("TEMP");
    if (!dir || !*dir) dir = getenv("TMPDIR");
    if (!dir || !*dir) dir = ".";
    char script[512];
#if RT_CPU_PPC
    snprintf(script, sizeof script, "%s/centris_popup_ppc.txt", dir);
#else
    snprintf(script, sizeof script, "%s/centris_popup_m68k.txt", dir);
#endif

    uint32_t title = mm_new_ptr(32), items = mm_new_ptr(128);
    c_to_pstr("Popup", title);
    c_to_pstr("Alpha;Beta;Gamma", items);
    uint32_t menu = call_trap(0xA931, 'L', "WL", 0x0123u, title); /* NewMenu */
    CHECK(menu != 0);
    call_trap(0xA933, 'V', "LL", menu, items); /* AppendMenu */
    CHECK_EQ(call_trap(0xA950, 'W', "L", menu), 3); /* CountMItems */

    /* Invalid handles return 0 instead of dereferencing them. */
    CHECK_EQ(call_trap(0xA80B, 'L', "LWWW", 0, 100, 100, 1), 0);

    /* Choosing the third item returns (menuID << 16) | item. */
    CHECK(write_popup_script(script));
    script_load(script);
    uint32_t picked = call_trap(0xA80B, 'L', "LWWW", menu, 100, 100, 1);
    CHECK_EQ(picked, (0x0123u << 16) | 3u);
    plat_flush_events();

    /* Releasing outside the menu cancels with 0. */
    CHECK(write_popup_cancel_script(script));
    script_load(script);
    CHECK_EQ(call_trap(0xA80B, 'L', "LWWW", menu, 100, 100, 1), 0);
    plat_flush_events();

    remove(script);
    call_trap(0xA932, 'V', "L", menu); /* DisposeMenu */
    mm_dispose_ptr(items);
    mm_dispose_ptr(title);
}

static void test_panel_rule(void) {
    /* An untitled plainDBox (proc 2) with no close box is a borderless overlay panel. */
    CHECK_EQ(wm_borderless_panel(2, 0, ""), 1);
    CHECK_EQ(wm_borderless_panel(2, 0, NULL), 1);
    CHECK_EQ(wm_borderless_panel(2, 0, "HUD"), 0);
    CHECK_EQ(wm_borderless_panel(2, 1, ""), 0);
    CHECK_EQ(wm_borderless_panel(1, 0, ""), 0);
    CHECK_EQ(wm_borderless_panel(0, 0, ""), 0);
    CHECK_EQ(wm_borderless_panel(3, 0, ""), 0);
    CHECK_EQ(wm_borderless_panel(5, 0, ""), 0);
}

static void test_palette_allocation(void) {
    CHECK_EQ(display_depth(), 8);
    Rect bounds = display_bounds();
    uint32_t win = wm_new_window(0, bounds, "alloc", 1, 0, 0xFFFFFFFFu, 0, 0, 1);
    CHECK(win != 0);
    qd_set_port(win);

    /* Tolerant white at entry 0 and tolerant black at entry 1 must reuse the protected
     * system white (index 0) and black (last index), not overwrite CLUT index 1. */
    uint32_t pal = call_trap(0xAA91, 'L', "WLWW", 2, 0, 0x0002, 0); /* NewPalette(pmTolerant) */
    CHECK(pal != 0);
    uint32_t scratch = mm_new_ptr(16);
    rgb_to_mac(0xFFFFFF, scratch);
    call_trap(0xAA9C, 'V', "LWL", pal, 0, scratch); /* SetEntryColor */
    rgb_to_mac(0x000000, scratch);
    call_trap(0xAA9C, 'V', "LWL", pal, 1, scratch);
    call_trap(0xAA95, 'V', "LLB", win, pal, 1); /* SetPalette */
    call_trap(0xAA94, 'V', "L", win); /* ActivatePalette */

    uint32_t ctab = qd_display_ctab();
    CHECK_EQ(qd_rgb_to_raw(8, ctab, 0x000000), 255);
    CHECK_EQ(qd_rgb_to_raw(8, ctab, 0xFFFFFF), 0);
    CHECK_EQ(qd_raw_to_rgb(8, ctab, 255), 0x000000);
    CHECK_EQ(qd_raw_to_rgb(8, ctab, 0), 0xFFFFFF);
    CHECK(qd_raw_to_rgb(8, ctab, 1) != 0x000000);

    /* Indexed inversion pairs raw 0 and raw 255, so black text on a black selection strip
     * becomes white. */
    put_raw(120, 220, 0);
    put_raw(121, 220, 255);
    uint32_t rectp = mm_new_ptr(8);
    wr_rect(rectp, mkrect(220, 120, 221, 122));
    call_trap(0xA8A4, 'V', "L", rectp); /* InvertRect */
    CHECK_EQ(display_draw_raw(120, 220), 255);
    CHECK_EQ(display_draw_raw(121, 220), 0);
    CHECK_EQ(wm_screen_pixel(120, 220), 0x000000);
    CHECK_EQ(wm_screen_pixel(121, 220), 0xFFFFFF);

    mm_dispose_ptr(rectp);
    mm_dispose_ptr(scratch);
    call_trap(0xAA93, 'V', "L", pal); /* DisposePalette */
    wm_dispose(win, 1);
}

static void test_palette_usage_and_aliasing(void) {
    CHECK_EQ(display_depth(), 8);
    Rect bounds = display_bounds();
    uint32_t win = wm_new_window(0, bounds, "usage", 1, 0, 0xFFFFFFFFu, 0, 0, 1);
    CHECK(win != 0);
    qd_set_port(win);
    uint32_t scratch = mm_new_ptr(16);

    /* pmBlack (0x0020) is not pmAnimated (0x0004): exact black must still reuse the
     * protected last index rather than being given a dedicated mutable slot. */
    uint32_t black_pal = call_trap(0xAA91, 'L', "WLWW", 2, 0, 0x0020, 0);
    CHECK(black_pal != 0);
    rgb_to_mac(0x000000, scratch);
    call_trap(0xAA9C, 'V', "LWL", black_pal, 0, scratch);
    rgb_to_mac(0xFFFFFF, scratch);
    call_trap(0xAA9C, 'V', "LWL", black_pal, 1, scratch);
    call_trap(0xAA95, 'V', "LLB", win, black_pal, 1);
    call_trap(0xAA94, 'V', "L", win);
    uint32_t ctab = qd_display_ctab();
    CHECK_EQ(qd_rgb_to_raw(8, ctab, 0x000000), 255);
    CHECK_EQ(qd_rgb_to_raw(8, ctab, 0xFFFFFF), 0);
    int black_slots = 0, white_slots = 0;
    for (int i = 0; i < 256; i++) {
        if (qd_raw_to_rgb(8, ctab, (uint32_t)i) == 0x000000) black_slots++;
        if (qd_raw_to_rgb(8, ctab, (uint32_t)i) == 0xFFFFFF) white_slots++;
    }
    CHECK_EQ(black_slots, 1);
    CHECK_EQ(white_slots, 1);
    call_trap(0xAA93, 'V', "L", black_pal);

    /* A tolerant entry with the same colour as an animated entry must not alias the animated
     * entry's dedicated slot, so animating or recolouring one leaves the other untouched. */
    uint32_t pal = call_trap(0xAA91, 'L', "WLWW", 2, 0, 0x0002, 0); /* pmTolerant */
    CHECK(pal != 0);
    uint32_t pp = deref(pal);
    WR16(pp + 16 + 6, 0x0004);        /* entry 0: pmAnimated */
    WR16(pp + 16 + 16 + 6, 0x0002);   /* entry 1: pmTolerant */
    WR16(pp + 16 + 8, 0);
    WR16(pp + 16 + 16 + 8, 0);
    rgb_to_mac(0x123456, scratch);
    call_trap(0xAA9C, 'V', "LWL", pal, 0, scratch);
    call_trap(0xAA9C, 'V', "LWL", pal, 1, scratch);
    call_trap(0xAA95, 'V', "LLB", win, pal, 1);
    call_trap(0xAA94, 'V', "L", win);
    ctab = qd_display_ctab();
    int same_slots = 0;
    for (int i = 0; i < 256; i++)
        if (qd_raw_to_rgb(8, ctab, (uint32_t)i) == 0x123456) same_slots++;
    CHECK_EQ(same_slots, 2);

    rgb_to_mac(0xFF8000, scratch);
    call_trap(0xAA99, 'V', "LWL", win, 0, scratch); /* AnimateEntry(win, 0, orange) */
    int orange_slots = 0, color_slots = 0;
    for (int i = 0; i < 256; i++) {
        uint32_t c = qd_raw_to_rgb(8, ctab, (uint32_t)i);
        if (c == 0xFF8000) orange_slots++;
        if (c == 0x123456) color_slots++;
    }
    CHECK_EQ(orange_slots, 1);
    CHECK_EQ(color_slots, 1);
    WR32(scratch, 0);
    call_trap(0xAA9B, 'V', "LWL", pal, 1, scratch);
    CHECK_EQ(rgb_from_mac(scratch), 0x123456);

    rgb_to_mac(0xABCDEF, scratch);
    /* SetEntryColor on the active palette waits for the next ActivatePalette. */
    int at = -1;
    for (int i = 0; i < 256; i++)
        if (qd_raw_to_rgb(8, ctab, (uint32_t)i) == 0x123456) at = i;
    put_raw(130, 230, (uint32_t)at);
    uint32_t seed = RD32(deref(ctab));
    call_trap(0xAA9C, 'V', "LWL", pal, 1, scratch); /* SetEntryColor(active, tolerant, ...) */
    WR32(scratch, 0);
    call_trap(0xAA9B, 'V', "LWL", pal, 1, scratch); /* GetEntryColor */
    CHECK_EQ(rgb_from_mac(scratch), 0xABCDEF);
    CHECK_EQ(wm_screen_pixel(130, 230), 0x123456);
    CHECK_EQ(RD32(deref(ctab)), seed);
    call_trap(0xAA94, 'V', "L", win); /* ActivatePalette */
    CHECK(RD32(deref(ctab)) != seed);
    orange_slots = color_slots = 0;
    int new_slots = 0;
    for (int i = 0; i < 256; i++) {
        uint32_t c = qd_raw_to_rgb(8, ctab, (uint32_t)i);
        if (c == 0xFF8000) orange_slots++;
        if (c == 0x123456) color_slots++;
        if (c == 0xABCDEF) new_slots++;
    }
    CHECK_EQ(orange_slots, 1);
    CHECK_EQ(color_slots, 0);
    CHECK_EQ(new_slots, 1);

    mm_dispose_ptr(scratch);
    call_trap(0xAA93, 'V', "L", pal);
    wm_dispose(win, 1);
}

/* A program that blanks its palette and refills it before activating it shows neither step, so
 * black drawn in between keeps the protected index. */
static void test_palette_prepared_before_activation(void) {
    uint32_t win = wm_new_window(0, display_bounds(), "prepare", 1, 0, 0xFFFFFFFFu, 0, 0, 1);
    qd_set_port(win);
    uint32_t scratch = mm_new_ptr(16);
    uint32_t pal = call_trap(0xAA91, 'L', "WLWW", 256, 0, 0x0002, 0); /* pmTolerant */
    for (int step = 0; step < 3; step++) {
        for (int i = 0; i < 256; i++) {
            uint32_t rgb = i == 255 ? 0x000000 : i == 0 ? 0xFFFFFF : (uint32_t)(0x102040 * (step + 1) + i * 0x010100);
            rgb_to_mac(step == 1 ? 0x000000 : rgb, scratch);
            call_trap(0xAA9C, 'V', "LWL", pal, (uint32_t)i, scratch); /* SetEntryColor */
        }
        if (step == 1) {
            CHECK_EQ(qd_rgb_to_raw(8, qd_display_ctab(), 0x000000), 255);
            CHECK_EQ(qd_raw_to_rgb(8, qd_display_ctab(), 0), 0xFFFFFF);
            continue;
        }
        call_trap(0xAA95, 'V', "LLB", win, pal, 1); /* SetPalette */
        call_trap(0xAA94, 'V', "L", win); /* ActivatePalette */
    }
    CHECK_EQ(qd_rgb_to_raw(8, qd_display_ctab(), 0x000000), 255);
    mm_dispose_ptr(scratch);
    call_trap(0xAA93, 'V', "L", pal);
    wm_dispose(win, 1);
}

static int ctab_color_count(uint32_t ctab, uint32_t rgb) {
    int count = 0;
    for (int i = 0; i < 256; i++)
        if (qd_raw_to_rgb(8, ctab, (uint32_t)i) == rgb) count++;
    return count;
}

static uint32_t new_animated_palette(uint32_t rgb) {
    uint32_t pal = call_trap(0xAA91, 'L', "WLWW", 1, 0, 0x0004, 0);
    uint32_t scratch = mm_new_ptr(8);
    rgb_to_mac(rgb, scratch);
    call_trap(0xAA9C, 'V', "LWL", pal, 0, scratch);
    mm_dispose_ptr(scratch);
    return pal;
}

static void test_palette_front_window_activation(void) {
    CHECK_EQ(display_depth(), 8);
    uint32_t front = wm_new_window(0, mkrect(40, 40, 200, 200), "front palette", 1, 0,
                                   0xFFFFFFFFu, 0, 0, 1);
    uint32_t hidden = wm_new_window(0, mkrect(60, 60, 220, 220), "hidden palette", 0, 0,
                                    0xFFFFFFFFu, 0, 0, 1);
    CHECK(front != 0);
    CHECK(hidden != 0);
    CHECK_EQ(wm_front(), front);

    const uint32_t front_rgb = 0x123456;
    const uint32_t hidden_rgb = 0x654321;
    uint32_t front_pal = new_animated_palette(front_rgb);
    uint32_t hidden_pal = new_animated_palette(hidden_rgb);
    CHECK(front_pal != 0);
    CHECK(hidden_pal != 0);
    uint32_t ctab = qd_display_ctab();

    call_trap(0xAA95, 'V', "LLB", front, front_pal, 1);
    CHECK_EQ(ctab_color_count(ctab, front_rgb), 1);
    CHECK_EQ(ctab_color_count(ctab, hidden_rgb), 0);

    call_trap(0xAA95, 'V', "LLB", hidden, hidden_pal, 1);
    CHECK_EQ(ctab_color_count(ctab, front_rgb), 1);
    CHECK_EQ(ctab_color_count(ctab, hidden_rgb), 0);

    call_trap(0xAA95, 'V', "LLB", front, front_pal, 0);
    CHECK_EQ(ctab_color_count(ctab, front_rgb), 1);
    CHECK_EQ(ctab_color_count(ctab, hidden_rgb), 0);

    wm_show(hidden, 1);
    CHECK_EQ(wm_front(), hidden);
    CHECK_EQ(ctab_color_count(ctab, front_rgb), 0);
    CHECK_EQ(ctab_color_count(ctab, hidden_rgb), 1);

    wm_show(hidden, 0);
    CHECK_EQ(wm_front(), front);
    CHECK_EQ(ctab_color_count(ctab, front_rgb), 1);
    CHECK_EQ(ctab_color_count(ctab, hidden_rgb), 0);

    wm_show(hidden, 1);
    wm_select(front);
    CHECK_EQ(wm_front(), front);
    CHECK_EQ(ctab_color_count(ctab, front_rgb), 1);
    CHECK_EQ(ctab_color_count(ctab, hidden_rgb), 0);

    wm_select(hidden);
    CHECK_EQ(wm_front(), hidden);
    CHECK_EQ(ctab_color_count(ctab, front_rgb), 0);
    CHECK_EQ(ctab_color_count(ctab, hidden_rgb), 1);

    wm_dispose(hidden, 1);
    CHECK_EQ(wm_front(), front);
    CHECK_EQ(ctab_color_count(ctab, front_rgb), 1);
    CHECK_EQ(ctab_color_count(ctab, hidden_rgb), 0);

    /* When another window's palette changes the colours, a window that asked for updates gets one. */
    static const struct { uint32_t update; int redrawn; } cases[] = {{0, 0}, {0x0100, 1}, {0x8000, 0}, {0xA000, 1}, {0xC000, 0}};
    for (int i = 0; i < (int)(sizeof cases / sizeof cases[0]); i++) {
        call_trap(0xAA95, 'V', "LLW", front, front_pal, cases[i].update);
        call_trap(0xA922, 'V', "L", front);         /* BeginUpdate */
        call_trap(0xA923, 'V', "L", front);         /* EndUpdate */
        uint32_t other = wm_new_window(0, mkrect(60, 300, 220, 420), "other palette", 0, 0,
                                       0xFFFFFFFFu, 0, 0, 1);
        call_trap(0xAA95, 'V', "LLB", other, hidden_pal, 0);
        wm_show(other, 1);
        CHECK_EQ(!rect_empty(rgn_bbox(RD32(front + W_UPDATE))), cases[i].redrawn);
        wm_dispose(other, 1);
    }

    call_trap(0xAA93, 'V', "L", front_pal);
    call_trap(0xAA93, 'V', "L", hidden_pal);
    wm_dispose(front, 1);
}

static void test_palettes(void) {
    CHECK_EQ(display_depth(), 8);
    Rect bounds = display_bounds();
    uint32_t win = wm_new_window(0, bounds, "full", 1, 0, 0xFFFFFFFFu, 0, 0, 1);
    CHECK(win != 0);
    CHECK_EQ(wm_is_fullscreen(win), 1);
    qd_set_port(win);

    rsrc_add_system(FOURCC('p', 'l', 't', 't'), 128, pltt_res, sizeof pltt_res);

    static const uint32_t colors[8] = {
        0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0x00FFFF, 0xFF00FF, 0x804020, 0x204080,
    };
    uint32_t scratch = mm_new_ptr(16);
    /* Animated entries get dedicated CLUT indexes; the palette ordinal is not the device index. */
    uint32_t pal = call_trap(0xAA91, 'L', "WLWW", 8, 0, 0x0004, 0); /* NewPalette(pmAnimated) */
    CHECK(pal != 0);
    CHECK_EQ(RD16(deref(pal)), 8);
    for (int i = 0; i < 8; i++) {
        rgb_to_mac(colors[i], scratch);
        call_trap(0xAA9C, 'V', "LWL", pal, (uint32_t)i, scratch); /* SetEntryColor */
        WR32(scratch, 0);
        call_trap(0xAA9B, 'V', "LWL", pal, (uint32_t)i, scratch); /* GetEntryColor */
        CHECK_EQ(rgb_from_mac(scratch), colors[i]);
    }

    call_trap(0xAA95, 'V', "LLB", win, pal, 1); /* SetPalette(win, pal, true) */
    CHECK_EQ(call_trap(0xAA96, 'L', "L", win), pal); /* GetPalette */
    call_trap(0xAA94, 'V', "L", win); /* ActivatePalette */

    uint32_t ctab = qd_display_ctab();
    CHECK_EQ(qd_raw_to_rgb(8, ctab, 0), 0xFFFFFF);
    CHECK_EQ(qd_raw_to_rgb(8, ctab, 255), 0x000000);
    uint32_t raw[8];
    for (int i = 0; i < 8; i++) {
        raw[i] = qd_rgb_to_raw(8, ctab, colors[i]);
        CHECK(raw[i] != 0 && raw[i] != 255);
        CHECK_EQ(qd_raw_to_rgb(8, ctab, raw[i]), colors[i]);
        put_raw(100 + (int)raw[i], 200, raw[i]);
        CHECK_EQ(wm_screen_pixel(100 + (int)raw[i], 200), colors[i]);
    }
    /* FF0000 exists in the default CLUT at index 35; an animated entry still gets its own slot. */
    CHECK(raw[0] != 35);

    /* AnimateEntry changes the displayed pixel without redrawing it. */
    uint32_t orange = 0xFF8000;
    rgb_to_mac(orange, scratch);
    uint32_t seed_before = RD32(deref(ctab));
    call_trap(0xAA99, 'V', "LWL", win, 1, scratch); /* AnimateEntry(win, 1, orange) */
    CHECK_EQ(wm_screen_pixel(100 + (int)raw[1], 200), orange);
    CHECK_EQ(qd_raw_to_rgb(8, qd_display_ctab(), raw[1]), orange);
    CHECK(RD32(deref(ctab)) != seed_before);
    WR32(scratch, 0);
    call_trap(0xAA9B, 'V', "LWL", pal, 1, scratch);
    CHECK_EQ(rgb_from_mac(scratch), orange);

    /* SetEntryColor on an inactive palette updates only that palette, leaving the active
     * device colour table and its seed untouched. */
    uint32_t other = call_trap(0xAA91, 'L', "WLWW", 4, 0, 0, 0); /* NewPalette */
    CHECK(other != 0);
    uint32_t seed_hold = RD32(deref(ctab));
    rgb_to_mac(0x112233, scratch);
    call_trap(0xAA9C, 'V', "LWL", other, 1, scratch); /* SetEntryColor(other, 1, 0x112233) */
    WR32(scratch, 0);
    call_trap(0xAA9B, 'V', "LWL", other, 1, scratch);
    CHECK_EQ(rgb_from_mac(scratch), 0x112233);
    CHECK_EQ(qd_raw_to_rgb(8, qd_display_ctab(), raw[1]), orange);
    CHECK_EQ(RD32(deref(ctab)), seed_hold);
    CHECK_EQ(wm_screen_pixel(100 + (int)raw[1], 200), orange);
    call_trap(0xAA93, 'V', "L", other); /* DisposePalette */

    /* AnimatePalette copies a range from a colour table into the palette entries. */
    static const uint32_t anim[4] = {0x00FF00, 0x0000FF, 0x112233, 0xAABBCC};
    uint32_t src_ctab = make_src_ctab(anim, 4);
    call_trap(0xAA9A, 'V', "LLWWW", win, src_ctab, 0, 4, 4);
    for (int i = 0; i < 4; i++) {
        WR32(scratch, 0);
        call_trap(0xAA9B, 'V', "LWL", pal, (uint32_t)(4 + i), scratch);
        CHECK_EQ(rgb_from_mac(scratch), anim[i]);
        CHECK_EQ(wm_screen_pixel(100 + (int)raw[4 + i], 200), anim[i]);
    }
    mm_dispose_handle(src_ctab);

    /* Palette Manager colours on the current port. */
    call_trap(0xAA97, 'W', "W", 3); /* PmForeColor(3) yellow */
    call_trap(0xAA98, 'W', "W", 0); /* PmBackColor(0) red */
    CHECK_EQ(rgb_from_mac(win + CPORT_RGBFG), 0xFFFF00);
    CHECK_EQ(rgb_from_mac(win + CPORT_RGBBK), 0xFF0000);

    /* GetNewPalette clones a 'pltt' resource into a fresh handle. */
    uint32_t rp = call_trap(0xAA92, 'L', "W", 128);
    CHECK(rp != 0);
    CHECK_EQ(RD16(deref(rp)), 2);
    WR32(scratch, 0);
    call_trap(0xAA9B, 'V', "LWL", rp, 0, scratch);
    CHECK_EQ(rgb_from_mac(scratch), 0xFF0000);
    WR32(scratch, 0);
    call_trap(0xAA9B, 'V', "LWL", rp, 1, scratch);
    CHECK_EQ(rgb_from_mac(scratch), 0x0000FF);
    call_trap(0xAA93, 'V', "L", rp); /* DisposePalette */

    /* Disposing a window's palette removes its mapping and active palette. */
    uint32_t temp = call_trap(0xAA91, 'L', "WLWW", 4, 0, 0, 0);
    CHECK(temp != 0);
    call_trap(0xAA95, 'V', "LLB", win, temp, 1);
    CHECK_EQ(call_trap(0xAA96, 'L', "L", win), temp);
    call_trap(0xAA93, 'V', "L", temp);
    CHECK_EQ(call_trap(0xAA96, 'L', "L", win), 0);
    call_trap(0xAA95, 'V', "LLB", win, pal, 1);
    CHECK_EQ(call_trap(0xAA96, 'L', "L", win), pal);

    /* SetEntries(start, count, table): count is the zero-based number of entries, so
     * (10, 1, table) replaces entries 10 and 11 rather than entries 1 and 2. */
    uint32_t specs = mm_new_ptr(16);
    WR16(specs, 10);
    rgb_to_mac(0x102030, specs + 2);
    WR16(specs + 8, 11);
    rgb_to_mac(0x405060, specs + 10);
    put_raw(110, 200, 10);
    put_raw(111, 200, 11);
    call_trap(0xAA3F, 'V', "WWL", 10, 1, specs);
    CHECK_EQ(qd_raw_to_rgb(8, qd_display_ctab(), 10), 0x102030);
    CHECK_EQ(qd_raw_to_rgb(8, qd_display_ctab(), 11), 0x405060);
    CHECK_EQ(wm_screen_pixel(110, 200), 0x102030);
    CHECK_EQ(wm_screen_pixel(111, 200), 0x405060);
    CHECK_EQ(qd_raw_to_rgb(8, qd_display_ctab(), raw[1]), orange);
    mm_dispose_ptr(specs);

    /* SetEntries(-1, ...) selects entries by ColorSpec.value; negative counts are ignored. */
    uint32_t indexed = mm_new_ptr(16);
    WR16(indexed, 10);
    rgb_to_mac(0x708090, indexed + 2);
    WR16(indexed + 8, 11);
    rgb_to_mac(0xA0B0C0, indexed + 10);
    call_trap(0xAA3F, 'V', "WWL", -1, 1, indexed);
    CHECK_EQ(qd_raw_to_rgb(8, qd_display_ctab(), 10), 0x708090);
    CHECK_EQ(qd_raw_to_rgb(8, qd_display_ctab(), 11), 0xA0B0C0);
    call_trap(0xAA3F, 'V', "WWL", 10, -1, specs);
    CHECK_EQ(qd_raw_to_rgb(8, qd_display_ctab(), 10), 0x708090);
    CHECK_EQ(qd_raw_to_rgb(8, qd_display_ctab(), 11), 0xA0B0C0);
    mm_dispose_ptr(indexed);

    mm_dispose_ptr(scratch);
}

/* ---- the menu bar strip ---------------------------------------------------------------- */
static uint32_t wmgr_port(void) {
    uint32_t out = mm_new_ptr(4);
    call_trap(0xA910, 'V', "L", out); /* GetWMgrPort */
    uint32_t port = RD32(out);
    mm_dispose_ptr(out);
    return port;
}

/* Paint screen rows top..bottom through the Window Manager port, as a program that writes its
 * own messages into the menu bar does. */
static void mark_screen(int top, int bottom, uint32_t rgb) {
    uint32_t saved = qd_port(), rectp = mm_new_ptr(8), rgbp = mm_new_ptr(8);
    qd_set_port(wmgr_port());
    wr_rect(rectp, mkrect(top, 0, bottom, display_width()));
    rgb_to_mac(rgb, rgbp);
    call_trap(0xAA14, 'V', "L", rgbp);  /* RGBForeColor */
    call_trap(0xA8A2, 'V', "L", rectp); /* PaintRect */
    qd_set_port(saved);
    mm_dispose_ptr(rectp);
    mm_dispose_ptr(rgbp);
}

static int rows_are(int top, int bottom, uint32_t rgb) {
    for (int y = top; y < bottom; y++)
        for (int x = 0; x < display_width(); x++)
            if (wm_screen_pixel(x, y) != rgb) return 0;
    return 1;
}

static int strip_shows_bar(int height) {
    return rows_are(0, height - 1, 0xFFFFFF) && rows_are(height - 1, height, 0x000000);
}

static void check_strip_repaint(uint32_t op, uint32_t mark) {
    mark_screen(0, MBAR_H * 2, mark);
    CHECK(rows_are(0, MBAR_H * 2, mark));
    call_trap(op, 'V', "");
    CHECK(strip_shows_bar(MBAR_H));
    CHECK(rows_are(MBAR_H, MBAR_H * 2, mark));
}

static void test_menu_bar_strip(void) {
    static const int depths[] = {1, 2, 4, 16, 32, 8};
    uint32_t main_gd = qd_get_device_list();
    uint32_t win = wm_new_window(0, display_bounds(), "strip", 1, 0, 0xFFFFFFFFu, 0, 0, 1);
    CHECK_EQ(wm_is_fullscreen(win), 1);
    qd_set_port(win);
    for (int i = 0; i < (int)(sizeof depths / sizeof depths[0]); i++) {
        CHECK_EQ(set_depth(main_gd, display_mode_id_for(800, 600, depths[i]), 0, 0), 0);
        CHECK_EQ(display_depth(), depths[i]);
        check_strip_repaint(0xA937, 0x000000); /* DrawMenuBar */
        check_strip_repaint(0xA81D, 0x000000); /* InvalMenuBar */
    }

    /* a program's own palette on an 8-bit screen */
    uint32_t rgbp = mm_new_ptr(8);
    uint32_t pal = palette_new(8, 0, 0x0004, 0); /* pmAnimated */
    for (uint32_t i = 0; i < 8; i++) {
        rgb_to_mac(0x402010u + i * 0x101010u, rgbp);
        call_trap(0xAA9C, 'V', "LWL", pal, i, rgbp); /* SetEntryColor */
    }
    palette_set(win, pal, 1);
    call_trap(0xAA94, 'V', "L", win); /* ActivatePalette */
    check_strip_repaint(0xA937, 0x402010u);
    mm_dispose_ptr(rgbp);

    /* the bar is as tall as MBarHeight says, and hidden when that is 0 */
    mark_screen(0, MBAR_H * 2, 0x000000);
    WR16(LM_MBarHeight, 0);
    call_trap(0xA937, 'V', "");
    call_trap(0xA81D, 'V', "");
    CHECK(rows_are(0, MBAR_H * 2, 0x000000));
    WR16(LM_MBarHeight, 30);
    call_trap(0xA937, 'V', "");
    CHECK(strip_shows_bar(30));
    CHECK(rows_are(30, MBAR_H * 2, 0x000000));
    WR16(LM_MBarHeight, MBAR_H);

    call_trap(0xA914, 'V', "L", win); /* DisposeWindow */
    palette_dispose(pal);
}

/* The current port, the Window Manager port and their clips belong to the program: none of it
 * changes, and none of it limits where the bar is painted. */
static void test_menu_bar_keeps_ports(void) {
    uint32_t win = wm_new_window(0, display_bounds(), "ports", 1, 0, 0xFFFFFFFFu, 0, 0, 1);
    uint32_t ports[2] = {win, wmgr_port()};
    uint32_t rectp = mm_new_ptr(8), rgbp = mm_new_ptr(8);
    uint8_t before[2][PORT_SIZE], clip[2][10];
    uint32_t old_clip = call_trap(0xA8D8, 'L', ""); /* NewRgn */
    mark_screen(0, MBAR_H * 2, 0x000000);
    wr_rect(rectp, mkrect(100, 100, 110, 110));
    rgb_to_mac(0xFF0000, rgbp);
    qd_set_port(ports[1]);
    call_trap(0xA87A, 'V', "L", old_clip); /* GetClip */
    for (int i = 1; i >= 0; i--) {
        qd_set_port(ports[i]);
        call_trap(0xA87B, 'V', "L", rectp);   /* ClipRect */
        call_trap(0xA893, 'V', "WW", 33, 44); /* MoveTo */
        call_trap(0xA89B, 'V', "WW", 3, 5);   /* PenSize */
        call_trap(0xA89C, 'V', "W", 10);      /* PenMode(patXor) */
        call_trap(0xAA14, 'V', "L", rgbp);    /* RGBForeColor */
        call_trap(0xAA15, 'V', "L", rgbp);    /* RGBBackColor */
        memcpy(before[i], mem + ports[i], PORT_SIZE);
        memcpy(clip[i], mem + deref(RD32(ports[i] + PORT_CLIP)), 10);
    }
    call_trap(0xA937, 'V', ""); /* DrawMenuBar */
    CHECK(strip_shows_bar(MBAR_H));
    CHECK_EQ(qd_port(), win);
    for (int i = 0; i < 2; i++) {
        CHECK(!memcmp(before[i], mem + ports[i], PORT_SIZE));
        CHECK(!memcmp(clip[i], mem + deref(RD32(ports[i] + PORT_CLIP)), 10));
    }
    qd_set_port(ports[1]);
    call_trap(0xA879, 'V', "L", old_clip); /* SetClip */
    call_trap(0xA89E, 'V', "");            /* PenNormal */
    qd_set_port(win);
    call_trap(0xA8D9, 'V', "L", old_clip); /* DisposeRgn */
    call_trap(0xA914, 'V', "L", win);
    mm_dispose_ptr(rectp);
    mm_dispose_ptr(rgbp);
}

/* A window that starts below the menu bar keeps its first rows, and so does a window with pixels
 * of its own that the user has dragged up into the bar's rows. */
static void test_menu_bar_keeps_window_content(void) {
    uint32_t rectp = mm_new_ptr(8);
    Rect below = display_bounds();
    below.top += MBAR_H;
    uint32_t covered = wm_new_window(0, display_bounds(), "", 1, 0, 0xFFFFFFFFu, 0, 0, 1);
    uint32_t win = wm_new_window(0, below, "", 1, 2, 0xFFFFFFFFu, 0, 0, 1);
    CHECK_EQ(wm_is_fullscreen(win), 1);
    qd_set_port(win);
    mark_screen(0, MBAR_H * 2, 0xFFFFFF);
    wr_rect(rectp, mkrect(0, 0, 10, display_width()));
    call_trap(0xA8A2, 'V', "L", rectp); /* PaintRect */
    CHECK(rows_are(0, MBAR_H, 0xFFFFFF));
    CHECK(rows_are(MBAR_H, MBAR_H + 10, 0x000000));
    CHECK(rows_are(MBAR_H + 10, MBAR_H * 2, 0xFFFFFF));
    call_trap(0xA937, 'V', "");
    CHECK(strip_shows_bar(MBAR_H));
    CHECK(rows_are(MBAR_H, MBAR_H + 10, 0x000000));
    CHECK(rows_are(MBAR_H + 10, MBAR_H * 2, 0xFFFFFF));
    CHECK_EQ(wm_content_pixel(win, 5, 0), 0x000000);
    CHECK_EQ(wm_content_pixel(win, 5, 10), 0xFFFFFF);
    wm_select(covered); /* win gets pixels of its own, copied from the page */
    CHECK_EQ(wm_is_fullscreen(win), 0);
    CHECK_EQ(wm_content_pixel(win, 5, 0), 0x000000);
    CHECK_EQ(wm_content_pixel(win, 5, 10), 0xFFFFFF);
    call_trap(0xA914, 'V', "L", win);
    call_trap(0xA914, 'V', "L", covered);

    win = wm_new_window(0, mkrect(60, 50, 160, 150), "", 1, 0, 0xFFFFFFFFu, 0, 0, 1);
    CHECK_EQ(wm_is_fullscreen(win), 0);
    wm_host_moved(win, 50, 5);
    qd_set_port(win);
    wr_rect(rectp, mkrect(0, 0, 10, 100));
    call_trap(0xA8A2, 'V', "L", rectp);
    call_trap(0xA937, 'V', "");
    CHECK_EQ(wm_content_pixel(win, 5, 5), 0x000000);
    call_trap(0xA914, 'V', "L", win);
    mm_dispose_ptr(rectp);
}

#if RT_CPU_PPC
static void test_ppc(void) {
    uint32_t main_gd = qd_get_device_list();
    for (int i = 0; i < rt_import_count; i++)
        CHECK(ppc_import_is_bound(rt_import_names[i]));

    static const char *const bar_imports[] = {"DrawMenuBar", "InvalMenuBar"};
    for (int i = 0; i < 2; i++) {
        mark_screen(0, MBAR_H * 2, 0x000000);
        call_import(bar_imports[i]);
        CHECK(strip_shows_bar(MBAR_H));
    }

    ppc.r[3] = 0;
    call_import("GetMainDevice");
    CHECK_EQ(ppc.r[3], main_gd);

    short id_800 = display_mode_id_for(800, 600, 8);
    ppc.r[3] = main_gd; ppc.r[4] = 8; ppc.r[5] = 0; ppc.r[6] = 0;
    call_import("HasDepth");
    CHECK_EQ((short)ppc.r[3], id_800);
    ppc.r[3] = main_gd; ppc.r[4] = 3; ppc.r[5] = 0; ppc.r[6] = 0;
    call_import("HasDepth");
    CHECK_EQ((short)ppc.r[3], 0);

    ppc.r[3] = main_gd; ppc.r[4] = 3; ppc.r[5] = 0; ppc.r[6] = 0;
    call_import("SetDepth");
    CHECK_EQ((int32_t)ppc.r[3], cDepthErr);
    short mode_640_4 = display_mode_id_for(640, 480, 4);
    ppc.r[3] = main_gd; ppc.r[4] = (uint32_t)(int32_t)mode_640_4; ppc.r[5] = 0; ppc.r[6] = 0;
    call_import("SetDepth");
    CHECK_EQ(ppc.r[3], 0);
    CHECK_EQ(display_width(), 640);
    CHECK_EQ(display_height(), 480);
    CHECK_EQ(display_depth(), 4);
    ppc.r[3] = main_gd; ppc.r[4] = (uint32_t)(int32_t)id_800; ppc.r[5] = 0; ppc.r[6] = 0;
    call_import("SetDepth");
    CHECK_EQ(ppc.r[3], 0);
    CHECK_EQ(display_width(), 800);
    CHECK_EQ(display_height(), 600);
    CHECK_EQ(display_depth(), 8);

    ppc.r[3] = main_gd; ppc.r[4] = 15;
    call_import("TestDeviceAttribute");
    CHECK_EQ(ppc.r[3], 1);
    ppc.r[3] = main_gd; ppc.r[4] = 9;
    call_import("TestDeviceAttribute");
    CHECK_EQ(ppc.r[3], 0);
    ppc.r[3] = main_gd; ppc.r[4] = 9; ppc.r[5] = 1;
    call_import("SetDeviceAttribute");
    ppc.r[3] = main_gd; ppc.r[4] = 9;
    call_import("TestDeviceAttribute");
    CHECK_EQ(ppc.r[3], 1);
    ppc.r[3] = main_gd; ppc.r[4] = 9; ppc.r[5] = 0;
    call_import("SetDeviceAttribute");
    ppc.r[3] = main_gd; ppc.r[4] = 9;
    call_import("TestDeviceAttribute");
    CHECK_EQ(ppc.r[3], 0);

    /* Bridge imports for the GDevice list. */
    short mode_320_8 = display_mode_id_for(320, 200, 8);
    ppc.r[3] = 7; ppc.r[4] = (uint32_t)(int32_t)mode_320_8;
    call_import("NewGDevice");
    uint32_t gdh = ppc.r[3];
    CHECK(gdh != 0);
    uint32_t gd = deref(gdh);
    CHECK_EQ(RD16(gd + 0), 7);
    CHECK_EQ(RD16(gd + 4), 0);
    ppc.r[3] = main_gd;
    call_import("GetNextDevice");
    CHECK_EQ(ppc.r[3], gdh);
    ppc.r[3] = gdh;
    call_import("GetNextDevice");
    CHECK_EQ(ppc.r[3], 0);
    ppc.r[3] = gdh;
    call_import("DisposeGDevice");
    ppc.r[3] = main_gd;
    call_import("GetNextDevice");
    CHECK_EQ(ppc.r[3], 0);

    uint32_t ih = mm_new_handle(62);
    short mode_320_4 = display_mode_id_for(320, 240, 4);
    ppc.r[3] = 11; ppc.r[4] = (uint32_t)(int32_t)mode_320_4; ppc.r[5] = ih;
    call_import("InitGDevice");
    uint32_t iid = deref(ih);
    CHECK_EQ(RD16(iid + 0), 11);
    CHECK_EQ(RD16(iid + 4), 0);
    ppc.r[3] = main_gd;
    call_import("GetNextDevice");
    CHECK_EQ(ppc.r[3], ih);
    ppc.r[3] = ih;
    call_import("DisposeGDevice");
    ppc.r[3] = main_gd;
    call_import("GetNextDevice");
    CHECK_EQ(ppc.r[3], 0);

    uint32_t rectp = mm_new_ptr(8);
    wr_rect(rectp, mkrect(0, 0, 200, 320));
    ppc.r[3] = rectp;
    call_import("GetMaxDevice");
    CHECK(ppc.r[3] == main_gd || ppc.r[3] == 0); /* main is the only device again */
    CHECK_EQ(ppc.r[3], main_gd);
    mm_dispose_ptr(rectp);

    /* GetCTable / DisposeCTable bridges. */
    ppc.r[3] = 8;
    call_import("GetCTable");
    uint32_t ct = ppc.r[3];
    CHECK(ct != 0);
    CHECK_EQ(RD16(deref(ct) + 6), 255);
    ppc.r[3] = ct;
    call_import("DisposeCTable");

    /* Palette Manager native imports. */
    uint32_t scratch = mm_new_ptr(16);
    ppc.r[3] = 128;
    call_import("GetNewPalette");
    uint32_t rp = ppc.r[3];
    CHECK(rp != 0);
    CHECK_EQ(RD16(deref(rp)), 2);
    WR32(scratch, 0);
    ppc.r[3] = rp; ppc.r[4] = 0; ppc.r[5] = scratch;
    call_import("GetEntryColor");
    CHECK_EQ(rgb_from_mac(scratch), 0xFF0000);
    WR32(scratch, 0);
    ppc.r[3] = rp; ppc.r[4] = 1; ppc.r[5] = scratch;
    call_import("GetEntryColor");
    CHECK_EQ(rgb_from_mac(scratch), 0x0000FF);
    ppc.r[3] = rp;
    call_import("DisposePalette");

    /* The shared palette tests left a full-screen window with a palette installed. */
    uint32_t win = wm_find_by_title("full");
    CHECK(win != 0);
    CHECK_EQ(wm_is_fullscreen(win), 1);
    uint32_t pal = 0;
    ppc.r[3] = win;
    call_import("GetPalette");
    pal = ppc.r[3];
    CHECK(pal != 0);

    /* Repaint raw indices after the mode changes above. */
    static const uint32_t colors[8] = {
        0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0x00FFFF, 0xFF00FF, 0x804020, 0x204080,
    };
    uint32_t raw[8];
    for (int i = 0; i < 8; i++) {
        WR32(scratch, 0);
        ppc.r[3] = pal; ppc.r[4] = (uint32_t)i; ppc.r[5] = scratch;
        call_import("GetEntryColor");
        uint32_t rgb = rgb_from_mac(scratch);
        raw[i] = qd_rgb_to_raw(8, qd_display_ctab(), rgb);
        put_raw(300 + (int)raw[i], 300, raw[i]);
    }
    CHECK_EQ(wm_screen_pixel(300 + (int)raw[0], 300), colors[0]);

    rgb_to_mac(0x00FF00, scratch);
    ppc.r[3] = win; ppc.r[4] = 2; ppc.r[5] = scratch;
    call_import("SetEntryColor");
    ppc.r[3] = 4; ppc.r[4] = 0; ppc.r[5] = 0; ppc.r[6] = 0;
    call_import("NewPalette");
    uint32_t np = ppc.r[3];
    CHECK(np != 0);
    CHECK_EQ(RD16(deref(np)), 4);
    rgb_to_mac(0x123456, scratch);
    ppc.r[3] = np; ppc.r[4] = 1; ppc.r[5] = scratch;
    call_import("SetEntryColor");
    ppc.r[3] = win; ppc.r[4] = np; ppc.r[5] = 1;
    call_import("SetPalette");
    ppc.r[3] = win;
    call_import("GetPalette");
    CHECK_EQ(ppc.r[3], np);
    uint32_t np_raw = qd_rgb_to_raw(8, qd_display_ctab(), 0x123456);
    CHECK_EQ(qd_raw_to_rgb(8, qd_display_ctab(), np_raw), 0x123456);
    ppc.r[3] = win;
    call_import("ActivatePalette");
    ppc.r[3] = win; ppc.r[4] = pal; ppc.r[5] = 1;
    call_import("SetPalette");
    ppc.r[3] = win;
    call_import("GetPalette");
    CHECK_EQ(ppc.r[3], pal);
    ppc.r[3] = np;
    call_import("DisposePalette");

    /* AnimateEntry and AnimatePalette through the native imports. */
    for (int i = 0; i < 8; i++) {
        WR32(scratch, 0);
        ppc.r[3] = pal; ppc.r[4] = (uint32_t)i; ppc.r[5] = scratch;
        call_import("GetEntryColor");
        raw[i] = qd_rgb_to_raw(8, qd_display_ctab(), rgb_from_mac(scratch));
    }
    rgb_to_mac(0xFF8000, scratch);
    ppc.r[3] = win; ppc.r[4] = 6; ppc.r[5] = scratch;
    call_import("AnimateEntry");
    CHECK_EQ(wm_screen_pixel(300 + (int)raw[6], 300), 0xFF8000);
    WR32(scratch, 0);
    ppc.r[3] = pal; ppc.r[4] = 6; ppc.r[5] = scratch;
    call_import("GetEntryColor");
    CHECK_EQ(rgb_from_mac(scratch), 0xFF8000);
    static const uint32_t anim[2] = {0x123456, 0xABCDEF};
    uint32_t src_ctab = make_src_ctab(anim, 2);
    ppc.r[3] = win; ppc.r[4] = src_ctab; ppc.r[5] = 0; ppc.r[6] = 6; ppc.r[7] = 2;
    call_import("AnimatePalette");
    CHECK_EQ(wm_screen_pixel(300 + (int)raw[6], 300), 0x123456);
    CHECK_EQ(wm_screen_pixel(300 + (int)raw[7], 300), 0xABCDEF);
    mm_dispose_handle(src_ctab);

    /* PmForeColor / PmBackColor through the native imports. */
    qd_set_port(win);
    ppc.r[3] = 3;
    call_import("PmForeColor");
    ppc.r[3] = 0;
    call_import("PmBackColor");
    CHECK_EQ(rgb_from_mac(win + CPORT_RGBFG), 0xFFFF00);
    CHECK_EQ(rgb_from_mac(win + CPORT_RGBBK), 0xFF0000);

    mm_dispose_ptr(scratch);
    wm_dispose(win, 1);
}
#endif

/* The pixel watch names the call that changed a screen pixel, and tells a draw from a colour
 * table change and from a direct write by the program. */
static void test_watch_pixel(void) {
    Rect bounds = display_bounds();
    uint32_t win = wm_new_window(0, bounds, "watch", 1, 0, 0xFFFFFFFFu, 0, 0, 1);
    qd_set_port(win);
    uint32_t rectp = mm_new_ptr(8), rgbp = mm_new_ptr(8);
    wr_rect(rectp, mkrect(10, 10, 20, 20));
    rgb_to_mac(0x000000, rgbp);
    call_trap(0xAA14, 'V', "L", rgbp); /* RGBForeColor */
    put_raw(12, 12, qd_rgb_to_raw(8, qd_display_ctab(), 0xFFFFFF));
    rt_watch_pixel(1, 12, 12);
    CHECK_EQ(rt_watch_changes(), 0);
    call_trap(0xA8A2, 'V', "L", rectp); /* PaintRect */
    CHECK_EQ(rt_watch_changes(), 1);
    CHECK(strstr(rt_watch_report(), "watch (12,12)") != NULL);
    CHECK(strstr(rt_watch_report(), "FFFFFF") != NULL);
    CHECK(strstr(rt_watch_report(), "-> 000000") != NULL);
    CHECK(strstr(rt_watch_report(), "drawn by PaintRect") != NULL);

    /* the same call again, and a call elsewhere, change nothing */
    call_trap(0xA8A2, 'V', "L", rectp);
    wr_rect(rectp, mkrect(30, 30, 40, 40));
    call_trap(0xA8A2, 'V', "L", rectp);
    CHECK_EQ(rt_watch_changes(), 1);

    /* the program writes the pixel itself: noticed at the next call */
    put_raw(12, 12, qd_rgb_to_raw(8, qd_display_ctab(), 0xFFFFFF));
    call_trap(0xA975, 'L', ""); /* TickCount */
    CHECK_EQ(rt_watch_changes(), 2);
    CHECK(strstr(rt_watch_report(), "drawn by the program before TickCount") != NULL);

    /* the index stays, its colour changes */
    uint32_t pal = palette_new(2, 0, 0x0004, 0); /* pmAnimated */
    palette_set(win, pal, 0);
    rgb_to_mac(0x123456, rgbp);
    call_trap(0xAA99, 'V', "LWL", win, 1u, rgbp); /* AnimateEntry */
    uint32_t raw = qd_rgb_to_raw(8, qd_display_ctab(), 0x123456);
    put_raw(12, 12, raw);
    call_trap(0xA975, 'L', "");
    int n = rt_watch_changes();
    rgb_to_mac(0x654321, rgbp);
    call_trap(0xAA99, 'V', "LWL", win, 1u, rgbp);
    CHECK_EQ(rt_watch_changes(), n + 1);
    CHECK(strstr(rt_watch_report(), "123456") != NULL);
    CHECK(strstr(rt_watch_report(), "-> 654321") != NULL);
    CHECK(strstr(rt_watch_report(), "recoloured by AnimateEntry") != NULL);

    rt_watch_pixel(0, 0, 0);
    put_raw(12, 12, qd_rgb_to_raw(8, qd_display_ctab(), 0x000000));
    call_trap(0xA975, 'L', "");
    CHECK_EQ(rt_watch_changes(), 0);
    call_trap(0xA914, 'V', "L", win); /* DisposeWindow */
    palette_dispose(pal);
    mm_dispose_ptr(rectp);
    mm_dispose_ptr(rgbp);
}

/* Display pages go below 16 MB, where 24-bit screen addresses reach, while there is room. */
static void test_display_pages_in_low_memory(uint32_t filler) {
    CHECK_EQ(filler, LAYOUT_SCREEN_BASE);
    uint32_t high = px_alloc_screen(0x1000);
    CHECK(high >= LAYOUT_PIXELS_START && high < LAYOUT_PIXELS_END);
    px_free(filler);
    /* Back in low memory, the page shared by a full-screen window is watched for direct writes. */
    CHECK_EQ(display_set_double_buffer(1), 0);
    display_flip_now();
    CHECK_EQ(display_set_double_buffer(0), 0);
    CHECK(display_front_page() >= LAYOUT_SCREEN_BASE && display_front_page() < LAYOUT_HEAP_START);
    uint32_t shown = display_front_page(), bytes = (uint32_t)(display_row_bytes() * display_height());
    CHECK(px_span(shown, bytes) == mem + shown); /* what the host draws a full-screen window from */
    CHECK(px_span(shown, LAYOUT_HEAP_START - shown + 1) == NULL);
    CHECK(px_span(high, 0x1000) == mem + high);
    CHECK(px_span(LAYOUT_HEAP_START, 1) == NULL);
    uint32_t win = wm_new_window(0, display_bounds(), "direct", 1, 0, 0xFFFFFFFFu, 0, 0, 1);
    wm_screen_written();
    CHECK_EQ(wm_screen_written(), 0);
    WR8(display_front_page() + 100, RD8(display_front_page() + 100) ^ 1);
    CHECK_EQ(wm_screen_written(), 1);
    CHECK_EQ(wm_screen_written(), 0);
    wm_dispose(win, 1);
    CHECK_EQ(display_set_double_buffer(1), 0);
    display_flip_now();
    CHECK_EQ(display_set_double_buffer(0), 0);
    uint32_t low = px_alloc_screen(0x1000);
    CHECK_EQ(low, LAYOUT_SCREEN_BASE);
    uint32_t big = px_alloc_screen(LAYOUT_HEAP_START - LAYOUT_SCREEN_BASE);
    CHECK(big >= LAYOUT_PIXELS_START && big < LAYOUT_PIXELS_END);
    px_free(big);
    px_free(low);
    px_free(high);
}

/* GetNewCWindow gives the window the 'pltt' resource with the template's id, and a colour window
 * with no palette of its own uses the one set for window -1. */
static void test_window_template_and_default_palettes(void) {
    static const uint8_t wind[] = { 0, 40, 0, 40, 0, 90, 0, 90, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    rsrc_add_system(FOURCC('p', 'l', 't', 't'), 200, pltt_res, sizeof pltt_res);
    rsrc_add_system(FOURCC('W', 'I', 'N', 'D'), 200, wind, sizeof wind);
    rsrc_add_system(FOURCC('W', 'I', 'N', 'D'), 201, wind, sizeof wind);
    uint32_t own = call_trap(0xAA46, 'L', "WLL", 200, 0, 0xFFFFFFFFu); /* GetNewCWindow */
    uint32_t bare = call_trap(0xAA46, 'L', "WLL", 201, 0, 0xFFFFFFFFu);
    uint32_t pal = call_trap(0xAA96, 'L', "L", own); /* GetPalette */
    CHECK(pal != 0);
    CHECK_EQ(RD16(deref(pal)), RD16(deref(palette_get_new(200))));

    uint32_t fallback = new_animated_palette(0x336699);
    call_trap(0xAA95, 'V', "LLB", 0xFFFFFFFFu, fallback, 1); /* SetPalette */
    CHECK_EQ(call_trap(0xAA96, 'L', "L", 0xFFFFFFFFu), fallback);
    CHECK_EQ(call_trap(0xAA96, 'L', "L", bare), fallback);
    CHECK_EQ(call_trap(0xAA96, 'L', "L", own), pal);

    /* No window has colours of its own, so every one answers with the shared default record. */
    uint32_t out = mm_new_ptr(8);
    CHECK_EQ(call_trap(0xAA42, 'B', "LL", own, out) & 0xFF, 0); /* GetAuxWin */
    uint32_t table = deref(RD32(deref(RD32(out)) + 8));
    CHECK_EQ(RD16(table + 6), 4);
    CHECK_EQ(rgb_from_mac(table + 10), 0xFFFFFF);
    CHECK_EQ(rgb_from_mac(table + 18), 0x000000);
    mm_dispose_ptr(out);
    call_trap(0xAA93, 'V', "L", fallback); /* DisposePalette */
    wm_dispose(bare, 1);
    wm_dispose(own, 1);
}

int main(void) {
    /* Occupy the low screen area so that the display pages lie past the 24-bit space. */
    uint32_t filler = px_alloc_screen(LAYOUT_HEAP_START - LAYOUT_SCREEN_BASE);
    screen_w = 800;
    screen_h = 600;
    screen_fixed = true;
    rt_init(true, 1, NULL);
    /* InitGraf publishes the QuickDraw globals and the current port. */
    uint32_t globals = mm_new_ptr(512) + 256;
    call_trap(0xA86E, 'V', "L", globals);
    CHECK_EQ(qd_port(), 0);
    test_modes();
    test_devices();
    test_fullscreen_and_flips();
    test_pixel_arena_surfaces();
    test_panel_rule();
    test_palette_allocation();
    test_palette_usage_and_aliasing();
    test_palette_prepared_before_activation();
    test_palette_front_window_activation();
    test_palettes();
    test_window_template_and_default_palettes();
    test_watch_pixel();
    test_popup_menu_select();
    test_menu_bar_strip();
    test_menu_bar_keeps_ports();
    test_menu_bar_keeps_window_content();
#if RT_CPU_PPC
    test_ppc();
#endif
    test_display_pages_in_low_memory(filler);
    if (failures)
        fprintf(stderr, "display tests: %d failure(s)\n", failures);
    else
        printf("display tests: ok\n");
    return failures ? 1 : 0;
}
