/* Runtime behaviour of recompiled custom WDEF/CDEF definition functions. */
#include <stdio.h>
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

/* ---- generated program stubs -------------------------------------------------------- */
#define CUSTOM_WDEF_ENTRY 0x00031000u
#define CUSTOM_CDEF_ENTRY 0x00031100u
#define PICTURE_DRAWPROC_ENTRY 0x00031200u

static void fake_wdef(void);
static void fake_cdef(void);
static void fake_picture_drawproc(void);
const FuncEntry rt_functions[] = {
    { CUSTOM_WDEF_ENTRY, fake_wdef },
    { CUSTOM_WDEF_ENTRY + 0x40, fake_wdef },
    { CUSTOM_CDEF_ENTRY, fake_cdef },
    { CUSTOM_CDEF_ENTRY + 0x40, fake_cdef },
    { PICTURE_DRAWPROC_ENTRY, fake_picture_drawproc },
};
const int rt_function_count = 5;
const ImageBlob rt_blobs[] = {{0, 0, NULL}};
const int rt_blob_count = 0;
const MdefEntry rt_mdefs[] = {{0, 0}};
const int rt_mdef_count = 0;
const DefEntry rt_defs[] = {
    { FOURCC('W', 'D', 'E', 'F'), 128, CUSTOM_WDEF_ENTRY },
    { FOURCC('C', 'D', 'E', 'F'), 129, CUSTOM_CDEF_ENTRY },
    { FOURCC('W', 'D', 'E', 'F'), 2048, CUSTOM_WDEF_ENTRY + 0x40 },
    { FOURCC('C', 'D', 'E', 'F'), 2049, CUSTOM_CDEF_ENTRY + 0x40 },
};
const int rt_def_count = 4;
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
const char *const rt_import_names[] = {"NewWindow", "NewControl"};
const int rt_import_count = (int)(sizeof rt_import_names / sizeof rt_import_names[0]);
#else
const CodeModule rt_modules[] = {{0}};
const int rt_module_count = 0;
const uint32_t rt_jump_table_offset = 0, rt_jump_table_size = 0;
const uint32_t rt_below_a5 = 0x20000, rt_above_a5 = 0x20000;
#endif

const RtGame rt_game = {
    .name = "definition test",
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

/* ---- simulated recompiled definition functions ----------------------------------------
 * These use the same Pascal stack layout as a recompiled 68k resource: on entry the stack
 * is return address, param, message, object, variation and then the caller's long result
 * slot. They finish the way compiled Pascal does, by removing the arguments and leaving
 * the stack at the result slot. */
typedef struct {
    uint32_t param;
    uint16_t message;
    uint32_t object;
    uint16_t variation;
} DefArgs;

static DefArgs def_args(void) {
    uint32_t sp = cpu.a[7];
    DefArgs a;
    a.param = RD32(sp + 4);
    a.message = RD16(sp + 8);
    a.object = RD32(sp + 10);
    a.variation = RD16(sp + 14);
    return a;
}

static void def_return(uint32_t result) {
    uint32_t sp = cpu.a[7];
    uint32_t ret = RD32(sp);
    WR32(sp + 16, result);
    cpu.a[7] = sp + 16;
    cpu.pc = ret;
}

static void set_rect_rgn_trap(uint32_t rgn, Rect r) {
    PUSH32(rgn);
    PUSH16((uint16_t)r.left);
    PUSH16((uint16_t)r.top);
    PUSH16((uint16_t)r.right);
    PUSH16((uint16_t)r.bottom);
    TRAP(0xA8DE); /* SetRectRgn */
}

static void paint_rect_trap(uint32_t rect) {
    PUSH32(rect);
    TRAP(0xA8A2); /* PaintRect */
}

static uint32_t tick_count_trap(void) {
    PUSH32(0);
    TRAP(0xA975); /* TickCount */
    return POP32();
}

enum { WDRAW = 0, WHIT = 1, WCALCRGNS = 2, WNEW = 3, WDISPOSE = 4, WGROW = 5, WDRAWGICON = 6 };
enum { CDEF_DRAW = 0, CDEF_TEST = 1, CDEF_CALC = 2, CDEF_INIT = 3, CDEF_DISPOSE = 4,
       CDEF_POS = 5, CDEF_THUMB = 6, CDEF_DRAG = 7, CDEF_AUTO = 8 };
enum { WINCONTENT = 1, WINDRAG = 2, WINGROW = 3, WINGOAWAY = 4, WINZOOMOUT = 6 };

/* ControlRecord offsets; control.c keeps these private, so the test names them here. */
#define TEST_C_NEXT 0
#define TEST_C_RECT 8
#define TEST_C_VIS 16
#define TEST_C_TITLE 40
#define TEST_C_DEFPROC 24
#define TEST_C_DATA 28
#define TEST_C_ACTION 32
#define TEST_C_REFCON 36
#define RESIZE_INIT_REFCON 0xC0DE1234u

static int wdef_calls[16], cdef_calls[16];
static uint32_t wdef_params[16], cdef_params[16];
static uint16_t wdef_variations[16], cdef_variations[16];
static uint32_t wdef_draw_port, cdef_draw_port;
static uint32_t wdef_draw_windows[32];
static int wdef_draw_window_count;
static uint32_t resize_initial_record, resize_resized_record;
static Rect last_wgrow_rect;

/* The synthetic WDEF gives the window a twenty-pixel title bar and four-pixel side and
 * bottom frame, then insets the content region by three pixels from the port rectangle. */
static Rect basic_port_global_rect(uint32_t w) {
    Rect pr = rd_rect(w + PORT_RECT);
    Rect pb = rd_rect(w + 8);
    return mkrect(pr.top - pb.top, pr.left - pb.left, pr.bottom - pb.top, pr.right - pb.left);
}

static Rect custom_outer_rect(uint32_t w) { return basic_port_global_rect(w); }
static Rect custom_content_rect(uint32_t w) {
    Rect r = custom_outer_rect(w);
    return mkrect(r.top + 3, r.left + 3, r.bottom - 3, r.right - 3);
}
static Rect custom_structure_rect(uint32_t w) {
    Rect r = custom_outer_rect(w);
    return mkrect(r.top - 20, r.left - 4, r.bottom + 4, r.right + 4);
}

static void fake_wdef(void) {
    DefArgs a = def_args();
    if (a.message < 16) {
        wdef_calls[a.message]++;
        wdef_params[a.message] = a.param;
        wdef_variations[a.message] = a.variation;
    }
    uint32_t result = 0;
    switch (a.message) {
    case WDRAW:
        wdef_draw_port = qd_port();
        if (wdef_draw_window_count < (int)(sizeof wdef_draw_windows / sizeof wdef_draw_windows[0]))
            wdef_draw_windows[wdef_draw_window_count++] = a.object;
        paint_rect_trap(deref(RD32(a.object + W_STRUC)) + 2);
        break;
    case WHIT: {
        Point pt = pt_from_l(a.param);
        uint32_t cont = RD32(a.object + W_CONT);
        uint32_t struc = RD32(a.object + W_STRUC);
        Rect cr = rgn_bbox(cont);
        if (rgn_pt_in(cont, pt)) result = WINCONTENT;
        else if (rgn_pt_in(struc, pt) && pt.v < cr.top) {
            if (pt.h < cr.left + 21 && RD8(a.object + W_HILITED)) result = WINGOAWAY;
            else if (pt.h >= cr.right - 21) result = WINZOOMOUT;
            else result = WINDRAG;
        } else if (rgn_pt_in(struc, pt) && pt.v >= cr.bottom && pt.h >= cr.right - 21) result = WINGROW;
        break;
    }
    case WCALCRGNS:
        set_rect_rgn_trap(RD32(a.object + W_CONT), custom_content_rect(a.object));
        set_rect_rgn_trap(RD32(a.object + W_STRUC), custom_structure_rect(a.object));
        break;
    case WNEW:
        WR32(a.object + W_DATA, 0xA5A51234u);
        break;
    case WGROW:
        last_wgrow_rect = rd_rect(a.param);
        break;
    case WDISPOSE:
    case WDRAWGICON:
        break;
    }
    def_return(result);
}

static void fake_cdef(void) {
    DefArgs a = def_args();
    if (a.message < 16) {
        cdef_calls[a.message]++;
        cdef_params[a.message] = a.param;
        cdef_variations[a.message] = a.variation;
    }
    uint32_t result = 0;
    uint32_t rec = deref(a.object);
    switch (a.message) {
    case CDEF_DRAW:
        cdef_draw_port = qd_port();
        paint_rect_trap(rec + TEST_C_RECT);
        break;
    case CDEF_TEST: {
        Point pt = pt_from_l(a.param);
        Rect r = rd_rect(rec + TEST_C_RECT);
        int mid = (r.left + r.right) / 2;
        if (a.variation == 5 && pt_in_rect(pt, r)) {
            int part = 42 + (int)RD8(rec + 39); /* low byte of contrlRefCon */
            if (pt.v >= r.bottom - 10) result = 129;
            else if (pt.h >= mid) result = part;
        }
        break;
    }
    case CDEF_CALC: {
        uint32_t rgn = a.param & 0x00FFFFFFu;
        Rect r = rd_rect(rec + TEST_C_RECT);
        if (a.param & 0x80000000u) {
            r.left = (int16_t)((r.left + r.right) / 2);
            r.top = (int16_t)(r.bottom - 10);
        }
        set_rect_rgn_trap(rgn, r);
        break;
    }
    case CDEF_INIT:
        if (RD32(rec + TEST_C_REFCON) == RESIZE_INIT_REFCON) {
            resize_initial_record = rec;
            mm_set_handle_size(a.object, 512);
            rec = deref(a.object);
            resize_resized_record = rec;
        }
        /* A recompiled definition function can contain enough backward branches to reach the
         * runtime's cooperative polling hook. It is still executing inside one Toolbox call. */
        for (int i = 0; i < 5000; i++) POLL(0);
        for (int i = 0; i < 100; i++) (void)tick_count_trap();
        for (int i = 0; i < 20; i++) paint_rect_trap(rec + TEST_C_RECT);
        WR32(rec + TEST_C_DATA, 0x12345678u);
        WR32(rec + TEST_C_ACTION, 0xFFFFFFFFu);
        break;
    case CDEF_POS: {
        int dx = (int16_t)(a.param & 0xFFFFu);
        int v = (int16_t)RD16(rec + 18);
        v += dx > 0 ? 1 : dx < 0 ? -1 : 0;
        WR16(rec + 18, (uint16_t)v);
        break;
    }
    case CDEF_THUMB: {
        Rect r = rd_rect(rec + TEST_C_RECT);
        wr_rect(a.param, r);
        wr_rect(a.param + 8, rect_offset(r, -20, -20));
        WR16(a.param + 16, 1);
        break;
    }
    case CDEF_DRAG:
    case CDEF_AUTO:
    case CDEF_DISPOSE:
        break;
    }
    def_return(result);
}

/* A stand-in for a picture-button draw procedure compiled into the game. It uses the same
 * cooperative polling hook as recompiled code with backward branches. */
static void fake_picture_drawproc(void) {
    for (int i = 0; i < 5000; i++) POLL(0);
#if !RT_CPU_PPC
    cpu.pc = RD32(cpu.a[7]);
#endif
}

/* ---- test helpers --------------------------------------------------------------------- */
static void check_rect(Rect got, Rect want, const char *what, int line) {
    if (got.top != want.top || got.left != want.left || got.bottom != want.bottom || got.right != want.right) {
        fprintf(stderr, "FAIL %s:%d: %s = (%d,%d)-(%d,%d), expected (%d,%d)-(%d,%d)\n",
                __FILE__, line, what, got.left, got.top, got.right, got.bottom,
                want.left, want.top, want.right, want.bottom);
        failures++;
    }
}
#define CHECK_RECT(got, want) check_rect((got), (want), #got, __LINE__)

static Point mkpt(int v, int h) { Point p = { (int16_t)v, (int16_t)h }; return p; }

static int find_window_part(Point pt, uint32_t *hit) {
    uint32_t out = mm_new_ptr(4);
    WR32(out, 0);
    int part = (int)(int16_t)call_trap(0xA92C, 'W', "LL", pt_to_l(pt), out);
    *hit = RD32(out);
    mm_dispose_ptr(out);
    return part;
}

static uint32_t wmgr_port(void) {
    uint32_t out = mm_new_ptr(4);
    PUSH32(out);
    TRAP(0xA910); /* GetWMgrPort */
    uint32_t port = RD32(out);
    mm_dispose_ptr(out);
    return port;
}

static uint32_t new_string(const char *s) {
    uint32_t p = mm_new_ptr(256);
    c_to_pstr(s, p);
    return p;
}

static void load_input_script(const char *text) {
    const char *dir = getenv("TEMP");
    if (!dir || !*dir) dir = getenv("TMPDIR");
    if (!dir || !*dir) dir = ".";
    char path[512];
#if RT_CPU_PPC
    snprintf(path, sizeof path, "%s/centris_def_ppc_script.txt", dir);
#else
    snprintf(path, sizeof path, "%s/centris_def_m68k_script.txt", dir);
#endif
    FILE *f = fopen(path, "w");
    CHECK(f != NULL);
    if (!f) return;
    fputs(text, f);
    fclose(f);
    script_load(path);
    script_tick();
}

/* ---- tests ---------------------------------------------------------------------------- */
static void test_custom_wdef(void) {
    enum { WT = 100, WL = 120, WB = 220, WR = 360 };
    uint32_t bounds = mm_new_ptr(8), title = new_string("custom window");
    wr_rect(bounds, mkrect(180, 180, 260, 300));
    uint32_t rear = call_trap(0xA913, 'L', "LLLBWLBL", 0, bounds, title, 1, 4,
                              0xFFFFFFFFu, 0, 0);
    CHECK(rear != 0);
    wr_rect(bounds, mkrect(WT, WL, WB, WR));
    int proc = (128 << 4) | 5;
    uint32_t w = call_trap(0xA913, 'L', "LLLBWLBL", 0, bounds, title, 1, (uint32_t)proc,
                           0xFFFFFFFFu, 1, 0x7777u);
    mm_dispose_ptr(bounds);
    mm_dispose_ptr(title);
    CHECK(w != 0);
    CHECK_EQ(wdef_calls[WNEW], 1);
    CHECK_EQ(wdef_variations[WNEW], 5);
    CHECK_EQ(RD32(w + W_DATA), 0xA5A51234u);
    CHECK_EQ(RD32(w + W_DEFPROC) & 0x00FFFFFFu, CUSTOM_WDEF_ENTRY);
    CHECK_EQ(RD32(w + W_DEFPROC) >> 24, 5);
    CHECK_EQ(call_trap(0xA80A, 'W', "L", w), 5);                         /* GetWVariant */

    CHECK(wdef_calls[WCALCRGNS] >= 1);
    CHECK_RECT(rgn_bbox(RD32(w + W_CONT)), mkrect(WT + 3, WL + 3, WB - 3, WR - 3));
    CHECK_RECT(rgn_bbox(RD32(w + W_STRUC)), mkrect(WT - 20, WL - 4, WB + 4, WR + 4));
    CHECK_RECT(rgn_bbox(RD32(w + PORT_VIS)), mkrect(3, 3, WB - WT - 3, WR - WL - 3));

    uint32_t hit = 0;
    CHECK_EQ(find_window_part(mkpt(WT + 40, WL + 100), &hit), 3);      /* inContent */
    CHECK_EQ(hit, w);
    CHECK_EQ(find_window_part(mkpt(WT - 10, WL + 100), &hit), 4);     /* inDrag */
    CHECK_EQ(hit, w);
    CHECK_EQ(find_window_part(mkpt(WT - 10, WL + 5), &hit), 6);       /* inGoAway */
    CHECK_EQ(hit, w);
    CHECK_EQ(find_window_part(mkpt(WT - 10, WR - 10), &hit), 8);      /* inZoomOut */
    CHECK_EQ(hit, w);
    CHECK_EQ(find_window_part(mkpt(WB + 2, WR - 5), &hit), 5);        /* inGrow */
    CHECK_EQ(hit, w);
    CHECK_EQ(find_window_part(mkpt(WB + 2, WL + 100), &hit), 3);     /* wNoHit falls through */
    CHECK_EQ(hit, rear);

    /* DragWindow follows the custom drag region and moves the window by the mouse delta. */
    uint32_t draglimits = mm_new_ptr(8);
    wr_rect(draglimits, mkrect(20, 0, 600, 800));
    load_input_script("mousedown 220 90\nwait 1\nmousemove 250 120\nwait 1\nmouseup\n");
    call_trap(0xA925, 'V', "LLL", w, pt_to_l(mkpt(WT - 10, WL + 100)), draglimits); /* DragWindow */
    mm_dispose_ptr(draglimits);
    plat_flush_events();
    CHECK_RECT(rgn_bbox(RD32(w + W_CONT)), mkrect(WT + 33, WL + 33, WB - 3 + 30, WR - 3 + 30));

    /* Releasing outside DragWindow's bounds rect cancels the move. */
    Rect before_cancelled_drag = rgn_bbox(RD32(w + W_CONT));
    uint32_t cancel_limits = mm_new_ptr(8);
    wr_rect(cancel_limits, mkrect(0, 0, 500, 500));
    load_input_script("mousedown 253 123\nwait 1\nmousemove 590 590\nwait 1\nmouseup\n");
    call_trap(0xA925, 'V', "LLL", w, pt_to_l(mkpt(WT + 23, WL + 133)), cancel_limits);
    plat_flush_events();
    mm_dispose_ptr(cancel_limits);
    CHECK_RECT(rgn_bbox(RD32(w + W_CONT)), before_cancelled_drag);

    /* TrackGoAway and TrackBox highlight through wDraw while the button is down. */
    int frame_draws = wdef_calls[WDRAW];
    load_input_script("mousedown 155 120\nwait 1\nmouseup\n");
    CHECK_EQ(call_trap(0xA91E, 'B', "LL", w, pt_to_l(mkpt(WT + 20, WL + 35))), 1); /* TrackGoAway */
    plat_flush_events();
    CHECK(wdef_calls[WDRAW] > frame_draws);

    frame_draws = wdef_calls[WDRAW];
    load_input_script("mousedown 380 120\nwait 1\nmouseup\n");
    CHECK_EQ(call_trap(0xA83B, 'B', "LLW", w, pt_to_l(mkpt(WT + 20, WL + 250)), 8), 1); /* TrackBox/inZoomOut */
    plat_flush_events();
    CHECK(wdef_calls[WDRAW] > frame_draws);

    /* GrowWindow repeatedly sends wGrow and reports the new port width/height. */
    uint32_t growlimits = mm_new_ptr(8);
    wr_rect(growlimits, mkrect(40, 40, 400, 400));
    int wgrows = wdef_calls[WGROW];
    load_input_script("mousedown 385 252\nwait 1\nmousemove 415 292\nwait 1\nmouseup\n");
    uint32_t grown = call_trap(0xA92B, 'L', "LLL", w, pt_to_l(mkpt(WB + 32, WR - 5 + 30)), growlimits);
    mm_dispose_ptr(growlimits);
    plat_flush_events();
    CHECK(wdef_calls[WGROW] > wgrows);
    CHECK_EQ(grown & 0xFFFFu, 270);
    CHECK_EQ(grown >> 16, 160);
    CHECK_EQ(last_wgrow_rect.right - last_wgrow_rect.left, 270);
    CHECK_EQ(last_wgrow_rect.bottom - last_wgrow_rect.top, 160);

    /* Resizing recalculates custom regions from the stable port rectangle, not from the
     * previous content-region inset. */
    int calcs = wdef_calls[WCALCRGNS];
    call_trap(0xA91D, 'V', "LWWB", w, 200, 100, 0);                    /* SizeWindow */
    CHECK_EQ(wdef_calls[WCALCRGNS], calcs + 1);
    CHECK_RECT(rgn_bbox(RD32(w + W_CONT)), mkrect(WT + 33, WL + 33, WT + 127, WL + 227));
    CHECK_RECT(rgn_bbox(RD32(w + W_STRUC)), mkrect(WT + 10, WL + 26, WT + 134, WL + 234));

    CHECK(wdef_calls[WDRAW] >= 1);
    CHECK_EQ(wdef_draw_port, wmgr_port());
    int grow_calls = wdef_calls[WDRAWGICON];
    call_trap(0xA904, 'V', "L", w);                                    /* DrawGrowIcon */
    CHECK_EQ(wdef_calls[WDRAWGICON], grow_calls + 1);

    int disposals = wdef_calls[WDISPOSE];
    call_trap(0xA914, 'V', "L", w);                                    /* DisposeWindow */
    CHECK_EQ(wdef_calls[WDISPOSE], disposals + 1);
    call_trap(0xA914, 'V', "L", rear);
}

/* A definition written for black-and-white ports reads portBits.bounds, which a colour port lacks. */
static void test_custom_wdef_in_colour_window(void) {
    uint32_t bounds = mm_new_ptr(8), title = new_string("colour wdef");
    wr_rect(bounds, mkrect(100, 120, 200, 300));
    uint32_t w = call_trap(0xAA45, 'L', "LLLBWLBL", 0, bounds, title, 1, 128u << 4, 0xFFFFFFFFu, 0, 0); /* NewCWindow */
    CHECK(w != 0);
    CHECK(port_is_color(w));
    CHECK_RECT(rgn_bbox(RD32(w + W_STRUC)), mkrect(80, 116, 204, 304));
    uint32_t vars = RD32(w + 8);
    call_trap(0xA91B, 'V', "LWWB", w, 140u, 110u, 1);          /* MoveWindow */
    CHECK_RECT(rgn_bbox(RD32(w + W_STRUC)), mkrect(87, 133, 211, 321));
    CHECK_EQ(RD32(w + 8), vars);
    call_trap(0xA914, 'V', "L", w);
    mm_dispose_ptr(bounds);
    mm_dispose_ptr(title);
}

static void test_custom_wdef_draw_order(void) {
    uint32_t bounds = mm_new_ptr(8), title = new_string("draw order");
    int proc = (128 << 4) | 5;
    wr_rect(bounds, mkrect(100, 100, 180, 260));
    uint32_t first = call_trap(0xA913, 'L', "LLLBWLBL", 0, bounds, title, 1, (uint32_t)proc,
                               0xFFFFFFFFu, 0, 0);
    wr_rect(bounds, mkrect(140, 140, 220, 300));
    uint32_t second = call_trap(0xA913, 'L', "LLLBWLBL", 0, bounds, title, 1, (uint32_t)proc,
                                0xFFFFFFFFu, 0, 0);
    CHECK(first != 0);
    CHECK(second != 0);

    /* Window list order is front-to-back, so after first is selected the correct frame
     * drawing order is second (behind) and then first (front). */
    wdef_draw_window_count = 0;
    call_trap(0xA91F, 'V', "L", first);                               /* SelectWindow */
    CHECK_EQ(wdef_draw_window_count, 2);
    CHECK_EQ(wdef_draw_windows[0], second);
    CHECK_EQ(wdef_draw_windows[1], first);

    call_trap(0xA914, 'V', "L", first);
    call_trap(0xA914, 'V', "L", second);
    mm_dispose_ptr(bounds);
    mm_dispose_ptr(title);
}

static void test_custom_cdef_init_resize(void) {
#if !RT_CPU_PPC
    uint32_t bounds = mm_new_ptr(8), title = new_string("resize owner");
    wr_rect(bounds, mkrect(100, 100, 200, 320));
    uint32_t w = call_trap(0xA913, 'L', "LLLBWLBL", 0, bounds, title, 0, 4,
                           0xFFFFFFFFu, 0, 0);
    CHECK(w != 0);

    uint32_t crect = mm_new_ptr(8), ctitle = new_string("resize control");
    wr_rect(crect, mkrect(10, 10, 30, 90));
    uint32_t existing = call_trap(0xA954, 'L', "LLLBWWWWL", w, crect, ctitle, 0, 0, 0, 1,
                                  0, 0x1111u);
    CHECK(existing != 0);

    /* Give the control handle a control-sized free hole bounded by live blocks. When the
     * synthetic CDEF enlarges the handle during initCntl, the Memory Manager must move it. */
    uint32_t warm[32] = {0};
    for (int i = 0; i < 32; i++) warm[i] = mm_new_ptr(TEST_C_TITLE + 256);
    uint32_t before = mm_new_ptr(64);
    uint32_t hole = mm_new_ptr(TEST_C_TITLE + 256);
    uint32_t after = mm_new_ptr(64);
    CHECK(before != 0);
    CHECK(hole != 0);
    CHECK(after != 0);
    mm_dispose_ptr(hole);

    resize_initial_record = resize_resized_record = 0;
    wr_rect(crect, mkrect(40, 10, 60, 90));
    int proc = (129 << 4) | 5;
    uint32_t c = call_trap(0xA954, 'L', "LLLBWWWWL", w, crect, ctitle, 0, 0, 0, 100,
                           (uint32_t)proc, RESIZE_INIT_REFCON);
    CHECK(c != 0);
    CHECK_EQ(resize_initial_record, hole);
    CHECK(resize_resized_record != 0);
    CHECK(resize_resized_record != hole);
    if (c) {
        uint32_t rec = deref(c);
        CHECK_EQ(RD32(rec + TEST_C_NEXT), existing);
        /* Keep cleanup independent of whether the regression occurred. */
        WR32(rec + TEST_C_NEXT, existing);
        call_trap(0xA955, 'V', "L", c);
    }

    call_trap(0xA955, 'V', "L", existing);
    call_trap(0xA914, 'V', "L", w);
    mm_dispose_ptr(after);
    mm_dispose_ptr(before);
    for (int i = 0; i < 32; i++)
        if (warm[i]) mm_dispose_ptr(warm[i]);
    mm_dispose_ptr(crect);
    mm_dispose_ptr(ctitle);
    mm_dispose_ptr(bounds);
    mm_dispose_ptr(title);
#endif
}

static void test_custom_cdef(void) {
    int init_calls_before = cdef_calls[CDEF_INIT];
    enum { WT = 120, WL = 140, WB = 240, WR = 380 };
    uint32_t bounds = mm_new_ptr(8), title = new_string("control owner");
    wr_rect(bounds, mkrect(WT, WL, WB, WR));
    uint32_t w = call_trap(0xA913, 'L', "LLLBWLBL", 0, bounds, title, 1, 4,
                           0xFFFFFFFFu, 0, 0);
    CHECK(w != 0);

    Rect cr = mkrect(20, 20, 60, 140);
    uint32_t crect = mm_new_ptr(8), ctitle = new_string("custom control");
    wr_rect(crect, cr);
    int proc = (129 << 4) | 5;
    uint32_t ticks_before_create = plat_ticks();
    rt_poll_counter = 1234;
    uint32_t c = call_trap(0xA954, 'L', "LLLBWWWWL", w, crect, ctitle, 1, 0, 0, 100,
                           (uint32_t)proc, 0xABCDEF00u);
    CHECK_EQ(plat_ticks(), ticks_before_create);
    CHECK_EQ(rt_poll_counter, 1234);
    mm_dispose_ptr(crect);
    mm_dispose_ptr(ctitle);
    CHECK(c != 0);
    uint32_t rec = deref(c);
    CHECK_EQ(cdef_calls[CDEF_INIT], init_calls_before + 1);
    CHECK_EQ(cdef_variations[CDEF_INIT], 5);
    CHECK_EQ(RD32(rec + TEST_C_DATA), 0x12345678u);
    CHECK_EQ(RD32(rec + TEST_C_DEFPROC) & 0x00FFFFFFu, CUSTOM_CDEF_ENTRY);
    CHECK_EQ(RD32(rec + TEST_C_DEFPROC) >> 24, 5);
    CHECK_EQ(call_trap(0xA809, 'W', "L", c), 5);                         /* GetCVariant */
    CHECK(cdef_calls[CDEF_DRAW] >= 1);
    CHECK_EQ(cdef_draw_port, w);

    int mid = (cr.left + cr.right) / 2;
    CHECK_EQ(call_trap(0xA966, 'W', "LL", c, pt_to_l(mkpt(40, mid + 10))), 42);
    CHECK_EQ(call_trap(0xA966, 'W', "LL", c, pt_to_l(mkpt(40, cr.left + 5))), 0);
    CHECK_EQ(call_trap(0xA966, 'W', "LL", c, pt_to_l(mkpt(55, mid + 10))), 129);
    CHECK_EQ(cdef_variations[CDEF_TEST], 5);

    /* Dragging an indicator asks for drag constraints, then reports the mouse-up offset. */
    int thumbs = cdef_calls[CDEF_THUMB], positions = cdef_calls[CDEF_POS], drags = cdef_calls[CDEF_DRAG];
    load_input_script("mousedown 230 175\nwait 1\nmousemove 242 179\nwait 1\nmouseup\n");
    CHECK_EQ(call_trap(0xA968, 'W', "LLL", c, pt_to_l(mkpt(55, mid + 10)), 0), 129); /* TrackControl */
    plat_flush_events();
    CHECK_EQ(cdef_calls[CDEF_THUMB], thumbs + 1);
    CHECK_EQ(cdef_calls[CDEF_POS], positions + 1);
    CHECK_EQ(cdef_calls[CDEF_DRAG], drags + 1);
    CHECK_EQ(cdef_params[CDEF_POS] & 0xFFFFu, 12);
    CHECK_EQ((cdef_params[CDEF_POS] >> 16) & 0xFFFFu, 0);                /* thumb axis: horizontal only */
    CHECK_EQ(call_trap(0xA960, 'W', "L", c), 1);                         /* GetCtlValue */

    /* Releasing outside the indicator cancels the drag and does not send posCntl. */
    positions = cdef_calls[CDEF_POS];
    load_input_script("mousedown 230 175\nwait 1\nmousemove 100 100\nwait 1\nmouseup\n");
    CHECK_EQ(call_trap(0xA968, 'W', "LLL", c, pt_to_l(mkpt(55, mid + 10)), 0), 0);
    plat_flush_events();
    CHECK_EQ(cdef_calls[CDEF_POS], positions);

    /* With contrlAction set to -1, TrackControl delegates repeated action to autoTrack. */
    int autos = cdef_calls[CDEF_AUTO];
    load_input_script("mousedown 230 160\nwait 1\nmouseup\n");
    CHECK_EQ(call_trap(0xA968, 'W', "LLL", c, pt_to_l(mkpt(40, mid + 10)), 0xFFFFFFFFu), 42);
    plat_flush_events();
    CHECK(cdef_calls[CDEF_AUTO] > autos);

    /* If the CDEF declines custom dragging, DragControl uses the default move behaviour. */
    Rect before_drag = rd_rect(rec + TEST_C_RECT);
    uint32_t limit = mm_new_ptr(8), slop = mm_new_ptr(8);
    wr_rect(limit, mkrect(0, 0, 120, 240));
    wr_rect(slop, mkrect(-20, -20, 140, 260));
    load_input_script("mousedown 160 150\nwait 1\nmousemove 170 155\nwait 1\nmouseup\n");
    drags = cdef_calls[CDEF_DRAG];
    call_trap(0xA967, 'V', "LLLLW", c, pt_to_l(mkpt(30, 20)), limit, slop, 0); /* DragControl */
    plat_flush_events();
    mm_dispose_ptr(limit);
    mm_dispose_ptr(slop);
    CHECK_EQ(cdef_calls[CDEF_DRAG], drags + 1);
    Rect after_drag = rd_rect(rec + TEST_C_RECT);
    CHECK_EQ(after_drag.left - before_drag.left, 10);
    CHECK_EQ(after_drag.top - before_drag.top, 5);

    /* Hiding uses the CDEF-calculated control region before erasing the control. */
    int calcs = cdef_calls[CDEF_CALC];
    call_trap(0xA958, 'V', "L", c);                                      /* HideControl */
    CHECK_EQ(cdef_calls[CDEF_CALC], calcs + 1);
    int draws = cdef_calls[CDEF_DRAW];
    call_trap(0xA963, 'V', "LW", c, 7);                                /* SetCtlValue while hidden */
    CHECK_EQ(cdef_calls[CDEF_DRAW], draws);
    call_trap(0xA957, 'V', "L", c);                                      /* ShowControl */

    draws = cdef_calls[CDEF_DRAW];
    call_trap(0xA963, 'V', "LW", c, 7);                                /* SetCtlValue */
    CHECK_EQ(cdef_calls[CDEF_DRAW], draws + 1);
    CHECK_EQ(cdef_params[CDEF_DRAW] & 0xFFFFu, 129u);

    /* DrawControls only draws visible controls. */
    uint32_t iw = call_trap(0xA913, 'L', "LLLBWLBL", 0, bounds, title, 1, 4,
                            0xFFFFFFFFu, 0, 0);
    CHECK(iw != 0);
    uint32_t invisrect = mm_new_ptr(8);
    wr_rect(invisrect, mkrect(10, 150, 40, 220));
    uint32_t invisible = call_trap(0xA954, 'L', "LLLBWWWWL", iw, invisrect, ctitle, 0, 0, 0, 100,
                                   (uint32_t)proc, 0);
    CHECK(invisible != 0);
    draws = cdef_calls[CDEF_DRAW];
    call_trap(0xA969, 'V', "L", iw);                                   /* DrawControls */
    CHECK_EQ(cdef_calls[CDEF_DRAW], draws);
    call_trap(0xA955, 'V', "L", invisible);
    call_trap(0xA914, 'V', "L", iw);
    mm_dispose_ptr(invisrect);

    int inits = cdef_calls[CDEF_INIT];
    uint32_t standard = call_trap(0xA954, 'L', "LLLBWWWWL", w, crect, ctitle, 1, 0, 0, 1,
                                  0, 0x1234u);
    CHECK(standard != 0);
    CHECK_EQ(cdef_calls[CDEF_INIT], inits);

    /* Controls are inserted at the front of the window's control list, so the control
     * created later wins a hit in an overlapping rectangle. */
    uint32_t orect = mm_new_ptr(8);
    wr_rect(orect, mkrect(70, 20, 100, 100));
    uint32_t first = call_trap(0xA954, 'L', "LLLBWWWWL", w, orect, ctitle, 1, 0, 0, 100,
                               (uint32_t)proc, 1);
    wr_rect(orect, mkrect(80, 50, 110, 120));
    uint32_t second = call_trap(0xA954, 'L', "LLLBWWWWL", w, orect, ctitle, 1, 0, 0, 100,
                                (uint32_t)proc, 2);
    CHECK(first != 0);
    CHECK(second != 0);
    uint32_t hitctl = mm_new_ptr(4);
    WR32(hitctl, 0);
    CHECK_EQ(call_trap(0xA96C, 'W', "LLL", pt_to_l(mkpt(85, 90)), w, hitctl), 44); /* FindControl */
    CHECK_EQ(RD32(hitctl), second);
    mm_dispose_ptr(hitctl);
    call_trap(0xA955, 'V', "L", second);
    call_trap(0xA955, 'V', "L", first);
    mm_dispose_ptr(orect);

    int disposals = cdef_calls[CDEF_DISPOSE];
    call_trap(0xA955, 'V', "L", c);                                    /* DisposeControl */
    CHECK_EQ(cdef_calls[CDEF_DISPOSE], disposals + 1);
    call_trap(0xA955, 'V', "L", standard);
    call_trap(0xA914, 'V', "L", w);
    mm_dispose_ptr(bounds);
    mm_dispose_ptr(title);
}

static void test_high_definition_ids(void) {
#if !RT_CPU_PPC
    /* Definition IDs above 32767 reach NewWindow/NewControl as negative int16 bit patterns. */
    int wcalls = wdef_calls[WNEW], ccalls = cdef_calls[CDEF_INIT];
    uint32_t bounds = mm_new_ptr(8), title = new_string("high wdef id");
    wr_rect(bounds, mkrect(300, 420, 380, 560));
    uint32_t wproc = ((uint32_t)2048 << 4) | 5;
    uint32_t w = call_trap(0xA913, 'L', "LLLBWLBL", 0, bounds, title, 0, wproc,
                           0xFFFFFFFFu, 0, 0);
    CHECK(w != 0);
    CHECK_EQ(RD32(w + W_DEFPROC) & 0x00FFFFFFu, CUSTOM_WDEF_ENTRY + 0x40);
    CHECK_EQ(RD32(w + W_DEFPROC) >> 24, 5);
    CHECK_EQ(wdef_calls[WNEW], wcalls + 1);
    CHECK_EQ(wdef_variations[WNEW], 5);

    uint32_t crect = mm_new_ptr(8), ctitle = new_string("high cdef id");
    wr_rect(crect, mkrect(10, 10, 30, 90));
    uint32_t cproc = ((uint32_t)2049 << 4) | 5;
    uint32_t c = call_trap(0xA954, 'L', "LLLBWWWWL", w, crect, ctitle, 0, 0, 0, 100,
                           cproc, 0);
    CHECK(c != 0);
    CHECK_EQ(RD32(deref(c) + TEST_C_DEFPROC) & 0x00FFFFFFu, CUSTOM_CDEF_ENTRY + 0x40);
    CHECK_EQ(RD32(deref(c) + TEST_C_DEFPROC) >> 24, 5);
    CHECK_EQ(cdef_calls[CDEF_INIT], ccalls + 1);
    CHECK_EQ(cdef_variations[CDEF_INIT], 5);
    call_trap(0xA955, 'V', "L", c);
    call_trap(0xA914, 'V', "L", w);
    mm_dispose_ptr(crect);
    mm_dispose_ptr(ctitle);
    mm_dispose_ptr(bounds);
    mm_dispose_ptr(title);
#endif
}

static void test_missing_definitions_fall_back(void) {
#if !RT_CPU_PPC
    int wcalls = wdef_calls[WNEW], ccalls = cdef_calls[CDEF_INIT];
    uint32_t bounds = mm_new_ptr(8), title = new_string("missing wdef");
    wr_rect(bounds, mkrect(300, 420, 380, 560));
    int proc = (130 << 4) | 2;
    uint32_t w = call_trap(0xA913, 'L', "LLLBWLBL", 0, bounds, title, 1, (uint32_t)proc,
                           0xFFFFFFFFu, 0, 0);
    CHECK(w != 0);
    CHECK_EQ(RD32(w + W_DEFPROC), (uint32_t)proc);
    CHECK_EQ(wdef_calls[WNEW], wcalls);

    uint32_t crect = mm_new_ptr(8), ctitle = new_string("missing cdef");
    wr_rect(crect, mkrect(10, 10, 30, 90));
    proc = (131 << 4) | 3;
    uint32_t c = call_trap(0xA954, 'L', "LLLBWWWWL", w, crect, ctitle, 1, 0, 0, 100,
                           (uint32_t)proc, 0);
    CHECK(c != 0);
    CHECK_EQ(RD32(deref(c) + TEST_C_DEFPROC), (uint32_t)proc);
    CHECK_EQ(cdef_calls[CDEF_INIT], ccalls);
    call_trap(0xA955, 'V', "L", c);
    call_trap(0xA914, 'V', "L", w);
    mm_dispose_ptr(crect);
    mm_dispose_ptr(ctitle);
    mm_dispose_ptr(bounds);
    mm_dispose_ptr(title);
#endif
}

static void test_builtin_picture_drawproc_is_atomic(void) {
#if !RT_CPU_PPC
    uint32_t bounds = mm_new_ptr(8), title = new_string("picture owner");
    wr_rect(bounds, mkrect(100, 100, 200, 300));
    uint32_t w = call_trap(0xA913, 'L', "LLLBWLBL", 0, bounds, title, 1, 4,
                           0xFFFFFFFFu, 0, 0);
    CHECK(w != 0);

    uint32_t c = mm_new_handle(TEST_C_TITLE + 256);
    uint32_t rec = deref(c);
    memset(mem + rec, 0, TEST_C_TITLE + 256);
    WR32(rec + 0, 0);
    WR32(rec + 4, w);
    wr_rect(rec + TEST_C_RECT, mkrect(20, 20, 60, 100));
    WR8(rec + TEST_C_VIS, 0);
    WR32(rec + TEST_C_DEFPROC, 2048);       /* built-in picture-button fallback */
    uint32_t state = mm_new_ptr(50);
    memset(mem + state, 0, 50);
    WR32(state + 12, c);
    WR32(state + 42, PICTURE_DRAWPROC_ENTRY);
    WR32(rec + TEST_C_DATA, state);

    uint32_t ticks_before = plat_ticks();
    rt_poll_counter = 1234;
    call_trap(0xA957, 'V', "L", c);          /* ShowControl */
    CHECK_EQ(plat_ticks(), ticks_before);
    CHECK_EQ(rt_poll_counter, 1234);

    mm_dispose_ptr(state);
    mm_dispose_handle(c);
    call_trap(0xA914, 'V', "L", w);
    mm_dispose_ptr(bounds);
    mm_dispose_ptr(title);
#endif
}

#if RT_CPU_PPC
static void test_ppc_custom_ids_use_builtin_path(void) {
    uint32_t bounds = mm_new_ptr(8), title = new_string("ppc fallback");
    wr_rect(bounds, mkrect(100, 100, 180, 300));
    int proc = (128 << 4) | 5;
    uint32_t w = call_trap(0xA913, 'L', "LLLBWLBL", 0, bounds, title, 1, (uint32_t)proc,
                           0xFFFFFFFFu, 1, 0);
    CHECK(w != 0);
    CHECK_EQ(RD32(w + W_DEFPROC), (uint32_t)proc);
    uint32_t crect = mm_new_ptr(8), ctitle = new_string("ppc control");
    wr_rect(crect, mkrect(10, 10, 30, 90));
    uint32_t c = call_trap(0xA954, 'L', "LLLBWWWWL", w, crect, ctitle, 1, 0, 0, 100,
                           (uint32_t)((129 << 4) | 5), 0);
    CHECK(c != 0);
    CHECK_EQ(RD32(deref(c) + TEST_C_DEFPROC), (uint32_t)((129 << 4) | 5));
    call_trap(0xA955, 'V', "L", c);
    call_trap(0xA914, 'V', "L", w);
    mm_dispose_ptr(crect);
    mm_dispose_ptr(ctitle);
    mm_dispose_ptr(bounds);
    mm_dispose_ptr(title);
}
#endif

int main(void) {
    screen_w = 800;
    screen_h = 600;
    screen_fixed = true;
    rt_init(true, 1, NULL);
    uint32_t globals = mm_new_ptr(512) + 256;
    call_trap(0xA86E, 'V', "L", globals); /* InitGraf */
    call_trap(0xA912, 'V', "");           /* InitWindows */
#if RT_CPU_PPC
    (void)test_custom_wdef;
    (void)test_custom_wdef_draw_order;
    (void)test_custom_wdef_in_colour_window;
    (void)test_custom_cdef_init_resize;
    (void)test_custom_cdef;
    (void)test_high_definition_ids;
    (void)test_missing_definitions_fall_back;
    (void)test_builtin_picture_drawproc_is_atomic;
    test_ppc_custom_ids_use_builtin_path();
#else
    test_custom_cdef_init_resize();
    test_custom_wdef();
    test_custom_wdef_draw_order();
    test_custom_wdef_in_colour_window();
    test_custom_cdef();
    test_high_definition_ids();
    test_missing_definitions_fall_back();
    test_builtin_picture_drawproc_is_atomic();
#endif
    if (failures)
        fprintf(stderr, "definition tests: %d failure(s)\n", failures);
    else
        printf("definition tests: ok\n");
    return failures ? 1 : 0;
}
