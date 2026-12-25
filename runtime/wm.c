/* Window Manager: window list, per-window pixels, update regions and the native windows that
 * show them. Each Mac window is a native window with a native frame, so the Mac frames, the
 * desktop and window dragging are left to Windows; native actions reach the game as clicks. */
#include "wm.h"
#include "ui_theme.h"
#include "pixels.h"
#include "palette.h"

typedef struct {
    uint32_t w;
    int owns_storage;
    int seq;           /* creation order */
    HRgn vis_cont;     /* global: the content while visible, empty while hidden */
    Rect user_state;
    int zoomed;
    uint32_t buf;      /* the content's pixels (at the display depth), in the pixel area */
    int bw, bh;
    Point org;         /* where the content starts in buf: its screen position on a display page */
    int depth, row_bytes;
    uint32_t ctab;
    int owns_pixels;   /* 0 while sharing a display page as a full-screen window */
    int fullscreen;
    int host_fullscreen;
    int host;          /* native window, 0 when headless or virtual */
    int host_visible;
    int background;    /* the game's desktop/Background window: virtual, never a native window */
} WinInfo;

/* A game hook may choose which windows get borderless full-screen presentation: 1 forces it,
 * 0 refuses it, negative keeps the default (a non-dialog window covering the whole screen). */
int (*wm_fullscreen_hook)(uint32_t w);

static void set_port_bounds(uint32_t w, Rect content);
static void drag_custom_window(uint32_t w, Point start, const Rect *bounds);
static void sync_window_port(WinInfo *wi);
static void sync_system_port(void);
static uint32_t get_wmgr_port(void);

#define MAXWIN 64
static WinInfo wins[MAXWIN];
static int nwins, next_seq;
static uint32_t wmgr_port;

typedef struct { uint32_t w; int activate; } PendingAct;
static PendingAct pending[16];
static int npending;
static uint32_t last_front;

static uint32_t main_win, host_front;
static int from_host;   /* applying a change the user made to a native window */

/* the mouse-down the game is handling, as noted when it was handed over */
static struct {
    int valid;
    Point where;
    uint32_t win;
    int part;
    uint32_t result;
} click;

/* A screen overlay (open pop-up menu) drawn above every window and the desktop. */
static Surface overlay;
static int overlay_active;

static WinInfo *info(uint32_t w) {
    for (int i = 0; i < nwins; i++)
        if (wins[i].w == w) return &wins[i];
    return NULL;
}

uint32_t wm_front(void) {
    for (uint32_t w = RD32(LM_WindowList); w; w = RD32(w + W_NEXT))
        if (RD8(w + W_VISIBLE)) return w;
    return 0;
}

int wm_is_window(uint32_t w) { return w && info(w) != NULL; }
void wm_move_window_to(uint32_t w, int h, int v);

int wm_proc_id(uint32_t w) {
    uint32_t v = RD32(w + W_DEFPROC);
#if !RT_CPU_PPC
    uint32_t entry = v & 0x00FFFFFFu;
    for (int i = 0; i < rt_def_count; i++)
        if (rt_defs[i].type == FOURCC('W', 'D', 'E', 'F') && rt_defs[i].base == entry)
            return ((rt_defs[i].id & 0xFFF) << 4) | (int)(v >> 24);
#endif
    return (int)(v & 0xFFFF);
}

Rect wm_content_global(uint32_t w) { return rgn_bbox(RD32(w + W_CONT)); }

static Rect struct_rect(int proc, Rect c) {
    switch (proc) {
    case 1: return mkrect(c.top - 8, c.left - 8, c.bottom + 8, c.right + 8);
    case 2: return mkrect(c.top - 1, c.left - 1, c.bottom + 1, c.right + 1);
    case 3: return mkrect(c.top - 1, c.left - 1, c.bottom + 3, c.right + 3);
    case 5: return mkrect(c.top - 22, c.left - 4, c.bottom + 5, c.right + 5);
    default: return mkrect(c.top - 19, c.left - 1, c.bottom + 2, c.right + 2);
    }
}

static int has_grow(int proc) { return proc == 0 || proc == 8; }

/* WDEF messages. */
enum { wDraw = 0, wHit = 1, wCalcRgns = 2, wNew = 3, wDispose = 4, wGrow = 5, wDrawGIcon = 6 };
enum { wInContent = 1, wInDrag = 2, wInGrow = 3, wInGoAway = 4, wInZoomIn = 5, wInZoomOut = 6 };
#define WDEF_ENTRY_MASK 0x00FFFFFFu

/* As on a 24-bit Macintosh, the high byte of windowDefProc carries the variation and the low
 * three bytes the recompiled WDEF entry point. */
static uint32_t custom_wdef_value(uint32_t w) {
#if RT_CPU_PPC
    (void)w;
    return 0;
#else
    uint32_t v = RD32(w + W_DEFPROC);
    uint32_t entry = v & WDEF_ENTRY_MASK;
    for (int i = 0; i < rt_def_count; i++)
        if (rt_defs[i].type == FOURCC('W', 'D', 'E', 'F') && rt_defs[i].base == entry) return v;
    return 0;
#endif
}

static uint32_t wdef_entry_for_proc(int proc, int *variation) {
#if RT_CPU_PPC
    (void)proc;
    (void)variation;
    return 0;
#else
    unsigned bits = (uint16_t)proc;
    int var = (int)(bits & 0xF), id = (int)((bits >> 4) & 0xFFF);
    if (id < 2) return 0;    /* resource ids 0 and 1 are the built-in WDEFs */
    uint32_t entry = rt_def_entry(FOURCC('W', 'D', 'E', 'F'), id);
    if (!entry) return 0;
    *variation = var;
    return entry;
#endif
}

static uint32_t wdef_call(uint32_t w, int message, uint32_t param) {
    uint32_t v = custom_wdef_value(w);
    if (!v) return 0;
    uint32_t saved_port = qd_port();
    if (message == wDraw || message == wGrow) qd_set_port(get_wmgr_port());
    else if (message == wCalcRgns || message == wDrawGIcon) qd_set_port(w);
    rt_poll_suspend();
    uint32_t r = guest_call(rt_def_code(v & WDEF_ENTRY_MASK), 'L', "WLWL", v >> 24, w, (uint32_t)message, param);
    rt_poll_resume();
    qd_set_port(saved_port);
    return r;
}

static int custom_wdef_hit(uint32_t w, Point pt) {
    return (int)(wdef_call(w, wHit, pt_to_l(pt)) & 0xFFFF);
}

/* The global rectangle occupied by the window's port rectangle, as represented by the port's
 * bitmap or pixmap bounds. */
static Rect window_port_global(uint32_t w) {
    Rect pr = rd_rect(w + PORT_RECT);
    Rect pb;
    if (port_is_color(w)) {
        uint32_t pmh = RD32(w + CPORT_PIXMAP);
        pb = pmh ? rd_rect(deref(pmh) + 6) : mkrect(0, 0, 0, 0);
    } else pb = rd_rect(w + 8);
    return mkrect(pr.top - pb.top, pr.left - pb.left, pr.bottom - pb.top, pr.right - pb.left);
}

/* Toggle a close or zoom box while the mouse is tracked through it. */
static int track_custom_box(uint32_t w, int find_part) {
    int raw_part = find_part - 2;
    int shown = 0, inside = 0;
    for (;;) {
        Point m = plat_mouse();
        inside = custom_wdef_hit(w, m) == raw_part;
        if (inside != shown) {
            wdef_call(w, wDraw, (uint32_t)raw_part);
            shown = inside;
        }
        if (!plat_button()) break;
        wm_track_pump();
    }
    if (shown) wdef_call(w, wDraw, (uint32_t)raw_part);
    return inside;
}

static void calc_regions(uint32_t w) {
    if (custom_wdef_value(w)) {
        /* A definition written for black-and-white ports finds the window through portBits.bounds. A
         * colour port has grafVars, chExtra and pnLocHFrac there; the call only computes regions, so
         * they can lend their place to the pixel map's bounds, where newer definitions look. */
        uint8_t saved[8];
        int lend = port_is_color(w) && deref(RD32(w + CPORT_PIXMAP));
        if (lend) {
            memcpy(saved, mem + w + 8, sizeof saved);
            memcpy(mem + w + 8, mem + deref(RD32(w + CPORT_PIXMAP)) + 6, sizeof saved);
        }
        wdef_call(w, wCalcRgns, 0);
        if (lend) memcpy(mem + w + 8, saved, sizeof saved);
        return;
    }
    Rect c = wm_content_global(w);
    rgn_set_rect(RD32(w + W_STRUC), struct_rect(wm_proc_id(w), c));
}

/* ---- window pixels: variable depth, converted across display mode changes --------------- */
static Surface win_raw_surface(uint32_t buf, int row_bytes, int depth, uint32_t ctab, int w, int h) {
    Surface s = {buf, row_bytes, depth, mkrect(0, 0, h, w), ctab};
    return s;
}

/* (Re)size a window's pixels, keeping what overlaps (converted by RGB) and making the rest white. */
static int alloc_pixels(WinInfo *wi, int width, int height) {
    if (width < 1) width = 1;
    if (height < 1) height = 1;
    int depth = display_depth();
    int rb = display_pixmap_row_bytes(width, depth);
    uint32_t ctab = qd_display_ctab();
    uint32_t nb = px_alloc((uint32_t)rb * (uint32_t)height);
    if (!nb) {
        rt_warn_once("pixels", "no room for a %dx%d window", width, height);
        return 0;
    }
    int oldbw = wi->bw, oldbh = wi->bh, olddepth = wi->depth, oldrb = wi->row_bytes;
    uint32_t oldbuf = wi->buf, oldctab = wi->ctab;
    int oldowns = wi->owns_pixels;
    Point oldorg = wi->org;
    Surface os = win_raw_surface(oldbuf, oldrb, olddepth, oldctab, oldbw, oldbh);
    Surface ns = win_raw_surface(nb, rb, depth, ctab, width, height);
    uint32_t white_raw = qd_rgb_to_raw(depth, ctab, 0xFFFFFF);
    for (int y = 0; y < height; y++)
        for (int x = 0; x < width; x++) {
            uint32_t raw = white_raw;
            int ox = x + oldorg.h, oy = y + oldorg.v;
            if (oldbuf && ox >= 0 && oy >= 0 && ox < oldbw && oy < oldbh) {
                uint32_t rgb = qd_raw_to_rgb(olddepth, oldctab, qd_surface_get_raw(&os, ox, oy));
                raw = qd_rgb_to_raw(depth, ctab, rgb);
            }
            qd_surface_put_raw(&ns, x, y, raw);
        }
    if (oldowns && oldbuf) px_free(oldbuf);
    wi->buf = nb;
    wi->bw = width;
    wi->bh = height;
    wi->org = (Point){0, 0};
    wi->depth = depth;
    wi->row_bytes = rb;
    wi->ctab = ctab;
    wi->owns_pixels = 1;
    wi->fullscreen = 0;
    return 1;
}

static int win_pixel_raw(uint32_t buf, int row_bytes, int depth, uint32_t ctab, int w, int h, int x, int y,
                         int *ok, uint32_t *raw_out) {
    if (ok) *ok = 0;
    if (!buf || x < 0 || y < 0 || x >= w || y >= h) return 0;
    Surface s = win_raw_surface(buf, row_bytes, depth, ctab, w, h);
    uint32_t raw = qd_surface_get_raw(&s, x, y);
    if (ok) *ok = 1;
    if (raw_out) *raw_out = raw;
    return qd_raw_to_rgb(depth, ctab, raw);
}

static int win_pixel(uint32_t buf, int row_bytes, int depth, uint32_t ctab, int w, int h, int x, int y,
                     int *ok) {
    return win_pixel_raw(buf, row_bytes, depth, ctab, w, h, x, y, ok, NULL);
}

int wm_window_surface(uint32_t bm, Surface *s) {
    for (int i = 0; i < nwins; i++) {
        uint32_t w = wins[i].w;
        uint32_t wbm = port_is_color(w) ? deref(RD32(w + CPORT_PIXMAP)) : w + 2;
        if (wbm != bm || !wins[i].buf) continue;
        Rect b = rd_rect(bm + 6), c = wm_content_global(w);
        int top = c.top + b.top - wins[i].org.v, left = c.left + b.left - wins[i].org.h;
        s->base = wins[i].buf;
        s->rowBytes = wins[i].row_bytes;
        s->depth = wins[i].depth;
        s->ctab = wins[i].ctab;
        s->bounds = mkrect(top, left, top + wins[i].bh, left + wins[i].bw);
        return 1;
    }
    return 0;
}

uint32_t wm_content_pixel(uint32_t w, int h, int v) {
    WinInfo *wi = info(w);
    if (!wi) return 0xFFFFFFFFu;
    int ok = 0;
    uint32_t rgb = win_pixel(wi->buf, wi->row_bytes, wi->depth, wi->ctab, wi->bw, wi->bh, h + wi->org.h,
                             v + wi->org.v, &ok);
    return ok ? (rgb & 0xFFFFFF) : 0xFFFFFFFFu;
}

static uint32_t front_page_pixel(int h, int v, uint32_t *raw_out) {
    if (!display_initialized()) return 0x808080;
    if (h < 0 || v < 0 || h >= display_width() || v >= display_height()) return 0x808080;
    uint32_t raw = display_front_raw(h, v);
    if (raw_out) *raw_out = raw;
    return qd_raw_to_rgb(display_depth(), qd_display_ctab(), raw) & 0xFFFFFF;
}

int wm_overlay_active(void) { return overlay_active; }

int wm_overlay_pixel(int h, int v, uint32_t *rgb) {
    if (!overlay_active || !overlay.base) return 0;
    Rect b = overlay.bounds;
    if (h < b.left || h >= b.right || v < b.top || v >= b.bottom) return 0;
    uint32_t raw = qd_surface_get_raw(&overlay, h - b.left, v - b.top);
    if (rgb) *rgb = qd_raw_to_rgb(overlay.depth, overlay.ctab, raw) & 0xFFFFFF;
    return 1;
}

void wm_overlay_show(const Surface *s) {
    if (!s || !s->base) return;
    overlay = *s;
    overlay_active = 1;
}

void wm_overlay_hide(void) { overlay_active = 0; }

void wm_overlay_dirty(void) {
    for (int i = 0; i < nwins; i++)
        if (wins[i].host && !wins[i].background && RD8(wins[i].w + W_VISIBLE)) plat_win_dirty(wins[i].host);
}

/* What a Mac screen would show: the frontmost window's content, otherwise the screen itself.
 * *raw receives the stored pixel value, which on an indexed screen is the colour table index. */
uint32_t wm_screen_pixel(int h, int v) { return wm_screen_pixel_raw(h, v, NULL); }

uint32_t wm_screen_pixel_raw(int h, int v, uint32_t *raw) {
    uint32_t ov;
    if (wm_overlay_pixel(h, v, &ov)) return ov;
    for (uint32_t w = RD32(LM_WindowList); w; w = RD32(w + W_NEXT)) {
        WinInfo *wi = info(w);
        if (!wi || wi->background || !RD8(w + W_VISIBLE)) continue;
        /* a full-screen window is shown as the whole page, over every window behind it */
        if (wi->fullscreen) return front_page_pixel(h, v, raw);
        Rect c = wm_content_global(w);
        if (!pt_in_rect((Point){(int16_t)v, (int16_t)h}, c)) continue;
        int ok = 0;
        uint32_t rgb = win_pixel_raw(wi->buf, wi->row_bytes, wi->depth, wi->ctab, wi->bw, wi->bh, h - c.left,
                                     v - c.top, &ok, raw);
        return ok ? (rgb & 0xFFFFFF) : 0xFFFFFFFFu;
    }
    return front_page_pixel(h, v, raw);
}

/* ---- programs that write to the screen themselves ------------------------------------------
 * Windows own their pixels here, but a Mac program may take the screen's address from the main
 * GDevice and draw there. */
static struct { uint32_t page; int size; uint8_t *under, *shown; } direct;

static int direct_size(void) { return display_row_bytes() * display_height(); }

/* The window at a screen pixel, NULL for the desktop or a window that shares the display page. */
static WinInfo *window_on_screen(int h, int v) {
    for (uint32_t w = RD32(LM_WindowList); w; w = RD32(w + W_NEXT)) {
        WinInfo *wi = info(w);
        if (!wi || wi->background || !RD8(w + W_VISIBLE)) continue;
        if (pt_in_rect((Point){(int16_t)v, (int16_t)h}, wm_content_global(w))) return wi;
    }
    return NULL;
}

/* Copy the windows, back to front, over the display page. */
static void compose(uint32_t next) {
    for (uint32_t w = next; w; w = RD32(w + W_NEXT)) {
        WinInfo *wi = info(w);
        if (!wi || wi->background || wi->fullscreen || !wi->buf || !RD8(w + W_VISIBLE)) continue;
        compose(RD32(w + W_NEXT));
        Rect c = wm_content_global(w), s = display_bounds();
        int depth = display_depth(), bytes = depth / 8;
        int top = c.top > s.top ? c.top : s.top, left = c.left > s.left ? c.left : s.left;
        int bottom = c.top + wi->bh < s.bottom ? c.top + wi->bh : s.bottom;
        int right = c.left + wi->bw < s.right ? c.left + wi->bw : s.right;
        if (left >= right || wi->depth != depth) return;
        Surface from = win_raw_surface(wi->buf, wi->row_bytes, depth, wi->ctab, wi->bw, wi->bh);
        Surface to = win_raw_surface(direct.page, display_row_bytes(), depth, wi->ctab, s.right, s.bottom);
        for (int y = top; y < bottom; y++) {
            if (bytes) {
                memcpy(mem + to.base + (uint32_t)(y * to.rowBytes + left * bytes),
                       mem + from.base + (uint32_t)((y - c.top) * from.rowBytes + (left - c.left) * bytes),
                       (size_t)(right - left) * (size_t)bytes);
                continue;
            }
            for (int x = left; x < right; x++)
                qd_surface_put_raw(&to, x, y, qd_surface_get_raw(&from, x - c.left, y - c.top));
        }
        return;
    }
}

void wm_screen_open(void) {
    if (direct.page || !display_initialized()) return;
    int size = direct_size();
    if (size > direct.size) {
        direct.under = (uint8_t *)realloc(direct.under, (size_t)size);
        direct.shown = (uint8_t *)realloc(direct.shown, (size_t)size);
        if (!direct.under || !direct.shown) rt_fatal("out of memory for the screen");
        direct.size = size;
    }
    direct.page = display_draw_page();
    memcpy(direct.under, mem + direct.page, (size_t)size);
    compose(RD32(LM_WindowList));
    memcpy(direct.shown, mem + direct.page, (size_t)size);
}

void wm_screen_close(void) {
    if (!direct.page) return;
    uint32_t page = direct.page;
    direct.page = 0;
    /* a mode change or flip since then has replaced the page and drawn it afresh */
    if (page != display_draw_page() || direct_size() > direct.size) return;
    int width = display_width(), height = display_height(), row = display_row_bytes(), depth = display_depth();
    Surface now = win_raw_surface(page, row, depth, qd_display_ctab(), width, height);
    for (int y = 0; y < height; y++) {
        uint8_t *line = mem + page + y * row, *shown = direct.shown + y * row, *under = direct.under + y * row;
        if (memcmp(line, shown, (size_t)row) != 0)
            for (int x = 0; x < width; x++) {
                int at = x * depth / 8, bytes = depth < 8 ? 1 : depth / 8;
                if (memcmp(line + at, shown + at, (size_t)bytes) == 0) continue;
                WinInfo *wi = window_on_screen(x, y);
                uint32_t raw = qd_surface_get_raw(&now, x, y);
                if (wi && !wi->fullscreen) {
                    Rect c = wm_content_global(wi->w);
                    Surface to = win_raw_surface(wi->buf, wi->row_bytes, wi->depth, wi->ctab, wi->bw, wi->bh);
                    if (wi->depth == depth && x - c.left < wi->bw && y - c.top < wi->bh)
                        qd_surface_put_raw(&to, x - c.left, y - c.top, raw);
                } else if (depth >= 8) {
                    memcpy(under + at, line + at, (size_t)bytes);
                } else {
                    int shift = 8 - depth - (x * depth) % 8, mask = ((1 << depth) - 1) << shift;
                    under[at] = (uint8_t)((under[at] & ~mask) | (line[at] & mask));
                }
                if (wi) wm_note_draw(wi->w);
            }
        memcpy(line, under, (size_t)row);
    }
}

void wm_screen_sync(void) {
    if (!direct.page) return;
    wm_screen_close();
    wm_screen_open();
}

/* Paint the menu bar strip on the screen: white with a black line along the bottom, the titles
 * being in the native menu bar. MBarHeight is 0 while a program hides its menu bar. It draws on
 * the screen itself, so no port changes and windows with their own pixels are left alone. */
void wm_draw_menu_bar(void) {
    int height = (int16_t)RD16(LM_MBarHeight);
    if (height <= 0) return;
    DrawCtx c;
    ctx_screen(&c, NULL);
    Rect s = display_bounds();
    ctx_solid_rect(&c, mkrect(s.top, s.left, s.top + height - 1, s.right), 0xFFFFFF);
    ctx_solid_rect(&c, mkrect(s.top + height - 1, s.left, s.top + height, s.right), 0x000000);
    ctx_free(&c);
    for (int i = 0; i < nwins; i++)
        if (wins[i].fullscreen && wins[i].host) plat_win_dirty(wins[i].host);
}

static void fill_white(WinInfo *wi, const HRgn *global) {
    Rect c = wm_content_global(wi->w);
    uint32_t bg = rt_game.modern_controls && dialog_is(wi->w) ? UI_DIALOG_BG : UI_WINDOW_BG;
    int depth = wi->depth;
    uint32_t ctab = wi->ctab;
    uint32_t raw = qd_rgb_to_raw(depth, ctab, bg);
    Surface s = win_raw_surface(wi->buf, wi->row_bytes, depth, ctab, wi->bw, wi->bh);
    for (int y = global->top; y < global->bottom; y++) {
        const int16_t *xs;
        int n = hr_row(global, y, &xs), py = y - c.top + wi->org.v;
        if (py < 0 || py >= wi->bh) continue;
        for (int i = 0; i + 1 < n; i += 2)
            for (int x = xs[i]; x < xs[i + 1]; x++) {
                int px = x - c.left + wi->org.h;
                if (px >= 0 && px < wi->bw) qd_surface_put_raw(&s, px, py, raw);
            }
    }
}

/* ---- full-screen presentation ------------------------------------------------------------- */
static int fullscreen_eligible(WinInfo *wi) {
    if (!wi || wi->background || !RD8(wi->w + W_VISIBLE) || dialog_is(wi->w)) return 0;
    if (wm_fullscreen_hook) {
        int r = wm_fullscreen_hook(wi->w);
        if (r >= 0) return r;
    }
    Rect c = wm_content_global(wi->w);
    Rect s = display_bounds();
    return (c.top == s.top || c.top == s.top + MBAR_H) &&
           c.left == s.left && c.bottom == s.bottom && c.right == s.right;
}

/* Only the frontmost screen-covering window shares the display pages; any window behind it uses
 * its own buffer at the display depth. */
static uint32_t pick_fullscreen(void) {
    for (uint32_t w = RD32(LM_WindowList); w; w = RD32(w + W_NEXT)) {
        WinInfo *wi = info(w);
        if (!wi || wi->background || !RD8(w + W_VISIBLE)) continue;
        if (fullscreen_eligible(wi)) return w;
    }
    return 0;
}

int wm_is_fullscreen(uint32_t w) {
    WinInfo *wi = info(w);
    return wi ? wi->fullscreen : 0;
}

/* ---- native windows ----------------------------------------------------------------------- */
static void host_frame(WinInfo *wi) {
    if (!wi->host || from_host) return;
    if (wi->fullscreen) {
        /* the whole display page is shown, including any rows above the content */
        plat_win_set_frame(wi->host, display_bounds(), display_front_page(), display_width(),
                           display_height(), display_depth(), qd_display_ctab());
    } else {
        plat_win_set_frame(wi->host, wm_content_global(wi->w), wi->buf, wi->bw, wi->bh, wi->depth, wi->ctab);
    }
}

/* Point a window at the display draw page, where its content sits at its place on the screen. */
static void share_page(WinInfo *wi) {
    if (wi->owns_pixels && wi->buf) px_free(wi->buf);
    Rect c = wm_content_global(wi->w);
    wi->owns_pixels = 0;
    wi->fullscreen = 1;
    wi->buf = display_draw_page();
    wi->bw = display_width();
    wi->bh = display_height();
    wi->org = (Point){c.top, c.left};
    wi->depth = display_depth();
    wi->row_bytes = display_row_bytes();
    wi->ctab = qd_display_ctab();
    sync_window_port(wi);
}

static void own_pixels(WinInfo *wi) {
    Rect c = wm_content_global(wi->w);
    if (alloc_pixels(wi, c.right - c.left, c.bottom - c.top)) sync_window_port(wi);
}

/* Make a window share the display draw page, or give it its own buffer again. */
static void sync_fullscreen(void) {
    uint32_t fs = pick_fullscreen();
    for (int i = 0; i < nwins; i++) {
        WinInfo *wi = &wins[i];
        int want = wi->w == fs;
        if (want && !wi->fullscreen) {
            share_page(wi);
            host_frame(wi);
        } else if (!want && wi->fullscreen) {
            own_pixels(wi);
            host_frame(wi);
        } else if (want && wi->fullscreen) {
            Rect c = wm_content_global(wi->w);
            if (wi->buf != display_draw_page() || wi->depth != display_depth() ||
                wi->row_bytes != display_row_bytes() || wi->org.v != c.top || wi->org.h != c.left)
                share_page(wi);
        }
        if (wi->host && wi->host_fullscreen != wi->fullscreen) {
            wi->host_fullscreen = wi->fullscreen;
            plat_win_set_fullscreen(wi->host, wi->fullscreen);
            host_frame(wi);
        }
    }
}

void wm_display_mode_changed(void) {
    if (!display_initialized()) return;
    uint32_t fs = pick_fullscreen();
    for (int i = 0; i < nwins; i++) {
        WinInfo *wi = &wins[i];
        if (wi->w == fs) {
            share_page(wi);
            host_frame(wi);
        } else {
            own_pixels(wi);
            host_frame(wi);
        }
    }
    sync_fullscreen();
    sync_system_port();
}

void wm_display_page_changed(void) {
    if (!display_initialized()) return;
    sync_system_port();
    for (int i = 0; i < nwins; i++) {
        WinInfo *wi = &wins[i];
        if (!wi->fullscreen) continue;
        share_page(wi);
        host_frame(wi);
    }
    plat_present_fullscreen(display_front_page(), display_width(), display_height(), display_depth(),
                            qd_display_ctab());
}

void wm_palette_changed(void) {
    for (int i = 0; i < nwins; i++)
        if (wins[i].host && !wins[i].background) plat_win_dirty(wins[i].host);
    plat_maybe_present();
}

/* The main window carries the menu bar. By default that is the zoomable document window once
 * there is one, before that the oldest visible window with a close box, and only failing those
 * a panel. A game whose windows do not fit that pattern ranks them itself with
 * wm_main_rank_hook (higher wins, 0 excludes the window, negative keeps the default). */
int (*wm_main_rank_hook)(uint32_t w);
int wm_all_dialogs_modal;

static int main_score(uint32_t w) {
    WinInfo *wi = info(w);
    if (!wi || wi->background || !RD8(w + W_VISIBLE) || dialog_is(w)) return 0;
    if (wm_main_rank_hook) {
        int r = wm_main_rank_hook(w);
        if (r >= 0) return r;
    }
    if (wm_proc_id(w) == 8) return 3;
    return RD8(w + W_GOAWAY) ? 2 : 1;
}

static uint32_t choose_main(void) {
    WinInfo *best = NULL;
    int best_score = 0;
    for (int i = 0; i < nwins; i++) {
        int score = main_score(wins[i].w);
        if (score > best_score || (score && score == best_score && wins[i].seq < best->seq)) {
            best = &wins[i];
            best_score = score;
        }
    }
    int cur = main_score(main_win);
    if (cur && cur >= best_score) return main_win;
    if (best) return best->w;
    uint32_t f = wm_front();
    WinInfo *fi = f ? info(f) : NULL;
    if (fi && fi->host && !fi->background) return f;
    return 0;
}

/* The frontmost real (non-virtual) window, used for native activation and modality. */
static uint32_t native_front(void) {
    for (uint32_t w = RD32(LM_WindowList); w; w = RD32(w + W_NEXT)) {
        WinInfo *wi = info(w);
        if (wi && wi->host && !wi->background && RD8(w + W_VISIBLE)) return w;
    }
    return 0;
}

uint32_t wm_main_window(void) { return main_win; }

void wm_note_draw(uint32_t port) {
    WinInfo *wi = info(port);
    if (wi && wi->host) plat_win_dirty(wi->host);
}

/* Whether the page a full-screen window shares has changed since the last call. A program that
 * writes to screen memory makes no call that would mark the window as drawn. Only pages below
 * 16 MB are compared: those are the ones such programs can write to with 24-bit addresses. */
int wm_screen_written(void) {
    static uint8_t *shown;
    static size_t shown_size;
    if (!pick_fullscreen()) return 0;
    uint32_t page = display_front_page();
    size_t size = (size_t)display_row_bytes() * (size_t)display_height();
    if (page >= LAYOUT_PIXELS_START) return 0;
    if (size == shown_size && memcmp(shown, mem + page, size) == 0) return 0;
    if (size != shown_size) {
        shown = (uint8_t *)realloc(shown, size);
        if (!shown) rt_fatal("out of memory for the screen");
        shown_size = size;
    }
    memcpy(shown, mem + page, size);
    return 1;
}

static void host_sync(void) {
    if (plat_headless) return;
    uint32_t f = native_front();
    uint32_t m = choose_main();
    if (m != main_win) {
        main_win = m;
        plat_win_set_main(m ? info(m)->host : 0);
    }
    /* A front dialog with a modal frame (or any dialog, for games that set wm_all_dialogs_modal)
     * disables the real windows behind it, as native modal dialogs do. Windows are enabled before
     * and disabled after the dialog is shown or hidden, so activation stays with us. */
    int proc = f ? wm_proc_id(f) : 0;
    int modal = f && dialog_is(f) && (wm_all_dialogs_modal || proc == 1 || proc == 2 || proc == 3 || proc == 5);
    for (int i = 0; i < nwins; i++)
        if (!modal || wins[i].w == f) plat_win_enable(wins[i].host, 1);
    for (int i = 0; i < nwins; i++) {
        WinInfo *wi = &wins[i];
        int vis = RD8(wi->w + W_VISIBLE) != 0;
        if (vis != wi->host_visible) {
            wi->host_visible = vis;
            plat_win_show(wi->host, vis, vis && wi->w == f && !from_host);
        }
    }
    if (f != host_front) {
        host_front = f;
        if (f && !from_host) plat_win_activate(info(f)->host);
    }
    for (int i = 0; i < nwins; i++)
        if (modal && wins[i].w != f) plat_win_enable(wins[i].host, 0);
}

/* ---- layout ------------------------------------------------------------------------------- */
static void set_port_vis(uint32_t w, const HRgn *vc) {
    Point o = port_origin(w);
    HRgn local;
    hr_init(&local);
    hr_copy(&local, vc);
    hr_offset(&local, o.h, o.v);
    hr_to_mac(&local, RD32(w + PORT_VIS));
    hr_free(&local);
}

/* The Mac keeps one window to activate and one to deactivate, not a queue. A window that loses the
 * front before the program asked for events never gets an activate event, and so no deactivate. */
static void queue_activation(uint32_t old, uint32_t front) {
    int seen = 1;
    for (int i = 0; i < npending; i++)
        if (pending[i].activate) {
            if (pending[i].w == old) seen = 0;
            memmove(&pending[i], &pending[i + 1], sizeof(PendingAct) * (size_t)(npending - i - 1));
            npending--;
            i--;
        }
    if (old && seen && npending < 16) pending[npending++] = (PendingAct){old, 0};
    if (front && npending < 16) pending[npending++] = (PendingAct){front, 1};
}

/* Windows never hide one another's pixels: a window sees its whole content while it is shown.
 * Content that becomes visible (shown, or grown) is erased and added to the update region. */
static void layout(void) {
    for (int i = 0; i < nwins; i++) {
        WinInfo *wi = &wins[i];
        uint32_t w = wi->w;
        HRgn nvc, exposed;
        hr_init(&nvc);
        hr_init(&exposed);
        if (RD8(w + W_VISIBLE)) hr_from_mac(&nvc, RD32(w + W_CONT));
        hr_op(&exposed, &nvc, &wi->vis_cont, HR_DIFF);
        if (!hr_is_empty(&exposed)) {
            fill_white(wi, &exposed);
            wm_invalidate_global(w, &exposed);
        }
        hr_copy(&wi->vis_cont, &nvc);
        set_port_vis(w, &nvc);
        hr_free(&nvc);
        hr_free(&exposed);
    }
    uint32_t z[MAXWIN];
    int nz = 0;
    for (uint32_t w = RD32(LM_WindowList); w && nz < MAXWIN; w = RD32(w + W_NEXT)) z[nz++] = w;
    for (int i = nz - 1; i >= 0; i--) {
        WinInfo *wi = info(z[i]);
        if (wi && RD8(z[i] + W_VISIBLE) && custom_wdef_value(z[i])) wdef_call(z[i], wDraw, 0);
    }
    sync_fullscreen();
    host_sync();

    uint32_t f = wm_front();
    if (f != last_front) {
        queue_activation(last_front && info(last_front) ? last_front : 0, f);
        last_front = f;
        if (f) palette_activate(f);
    }
}

void wm_redraw_all(void) { layout(); }

void wm_invalidate_global(uint32_t w, const HRgn *global) {
    uint32_t u = RD32(w + W_UPDATE);
    HRgn cur, cont;
    hr_init(&cur);
    hr_init(&cont);
    hr_from_mac(&cur, u);
    hr_from_mac(&cont, RD32(w + W_CONT));
    HRgn add;
    hr_init(&add);
    hr_op(&add, global, &cont, HR_SECT);
    hr_op(&cur, &cur, &add, HR_UNION);
    hr_to_mac(&cur, u);
    hr_free(&cur);
    hr_free(&cont);
    hr_free(&add);
}

/* ---- list management ------------------------------------------------------------------------ */
static void unlink_window(uint32_t w) {
    uint32_t prev = 0;
    for (uint32_t x = RD32(LM_WindowList); x; prev = x, x = RD32(x + W_NEXT)) {
        if (x == w) {
            if (prev) WR32(prev + W_NEXT, RD32(w + W_NEXT));
            else WR32(LM_WindowList, RD32(w + W_NEXT));
            WR32(w + W_NEXT, 0);
            return;
        }
    }
}

static void link_window(uint32_t w, uint32_t behind) {
    if (behind == 0xFFFFFFFFu || !RD32(LM_WindowList)) {
        WR32(w + W_NEXT, RD32(LM_WindowList));
        WR32(LM_WindowList, w);
        return;
    }
    uint32_t x = RD32(LM_WindowList);
    if (behind == 0) {
        while (RD32(x + W_NEXT)) x = RD32(x + W_NEXT);
        WR32(x + W_NEXT, w);
        WR32(w + W_NEXT, 0);
        return;
    }
    WR32(w + W_NEXT, RD32(behind + W_NEXT));
    WR32(behind + W_NEXT, w);
}

static void rehilite(void) {
    uint32_t f = wm_front();
    for (uint32_t w = RD32(LM_WindowList); w; w = RD32(w + W_NEXT)) WR8(w + W_HILITED, w == f);
}

/* The port's bitmap keeps the Mac's screen-shaped bounds (local and global coordinates relate
 * through them); drawing reaches the window's own pixels through wm_window_surface. */
static void set_port_bounds(uint32_t w, Rect content) {
    Rect pr = rd_rect(w + PORT_RECT);
    Rect pb = mkrect(pr.top - content.top, pr.left - content.left, pr.top - content.top + display_height(),
                     pr.left - content.left + display_width());
    if (port_is_color(w)) wr_rect(deref(RD32(w + CPORT_PIXMAP)) + 6, pb);
    else wr_rect(w + 8, pb);
}

static void offset_port_bounds(uint32_t w, int dh, int dv) {
    if (port_is_color(w)) {
        uint32_t pm = deref(RD32(w + CPORT_PIXMAP));
        wr_rect(pm + 6, rect_offset(rd_rect(pm + 6), -dh, -dv));
    } else {
        wr_rect(w + 8, rect_offset(rd_rect(w + 8), -dh, -dv));
    }
}

static void sync_window_port(WinInfo *wi) {
    if (!wi || !wi->buf) return;
    uint32_t w = wi->w;
    if (port_is_color(w)) {
        uint32_t pm = deref(RD32(w + CPORT_PIXMAP));
        if (pm) {
            Rect b = rd_rect(pm + 6);
            qd_pixmap_set(pm, wi->buf, wi->row_bytes, b, wi->depth, wi->ctab);
        }
    } else {
        WR32(w + 2, wi->buf);
        WR16(w + 6, (uint16_t)(wi->row_bytes & 0x3FFF));
    }
    if (!custom_wdef_value(w)) set_port_bounds(w, wm_content_global(w));
}

static void sync_system_port(void) {
    if (!wmgr_port || !display_initialized()) return;
    if (port_is_color(wmgr_port)) {
        uint32_t pm = deref(RD32(wmgr_port + CPORT_PIXMAP));
        if (pm) {
            Rect b = rd_rect(pm + 6);
            qd_pixmap_set(pm, display_draw_page(), display_row_bytes(), b, display_depth(), qd_display_ctab());
        }
    } else {
        WR32(wmgr_port + 2, display_draw_page());
        WR16(wmgr_port + 6, (uint16_t)(display_row_bytes() & 0x3FFF));
    }
}

uint32_t wm_new_window(uint32_t storage, Rect bounds, const char *title, int visible, int procID,
                       uint32_t behind, int goAway, uint32_t refCon, int color) {
    int owns = 0;
    if (!storage) {
        storage = mm_new_ptr(W_SIZE + 16);
        owns = 1;
    }
    if (nwins >= MAXWIN) rt_fatal("too many windows");
    if (rt_trace_traps)
        rt_log("  window '%s' proc %d (%d,%d)-(%d,%d) visible %d goAway %d", title ? title : "", procID, bounds.left,
               bounds.top, bounds.right, bounds.bottom, visible, goAway);
    port_init(storage, color);
    memset(mem + storage + PORT_SIZE, 0, W_SIZE - PORT_SIZE);
    int w = bounds.right - bounds.left, h = bounds.bottom - bounds.top;
    wr_rect(storage + PORT_RECT, mkrect(0, 0, h, w));
    set_port_bounds(storage, bounds);
    WR16(storage + PORT_TXFONT, 0);
    WR16(storage + W_KIND, 8);
    WR8(storage + W_VISIBLE, 0);
    WR8(storage + W_GOAWAY, goAway ? 0xFF : 0);
    WR32(storage + W_STRUC, rgn_new());
    WR32(storage + W_CONT, rgn_new());
    WR32(storage + W_UPDATE, rgn_new());
    int variation = 0;
    uint32_t def_entry = wdef_entry_for_proc(procID, &variation);
    WR32(storage + W_DEFPROC,
         def_entry ? def_entry | ((uint32_t)variation << 24) : (uint32_t)procID & 0xFFFF);
    uint32_t th = mm_new_handle(256);
    c_to_pstr(title ? title : "", deref(th));
    WR32(storage + W_TITLE, th);
    WR16(storage + W_TITLEW, (uint16_t)text_width(0, 12, 0, (const uint8_t *)(title ? title : ""), (int)strlen(title ? title : "")));
    WR32(storage + W_REFCON, refCon);
    rgn_set_rect(RD32(storage + W_CONT), bounds);
    if (def_entry) wdef_call(storage, wNew, 0);
    calc_regions(storage);
    WinInfo *wi = &wins[nwins++];
    memset(wi, 0, sizeof *wi);
    wi->w = storage;
    wi->owns_storage = owns;
    wi->seq = next_seq++;
    wi->background = procID == 2 && !visible && !goAway && rect_empty(bounds);
    hr_init(&wi->vis_cont);
    wi->user_state = bounds;
    if (!alloc_pixels(wi, w, h)) rt_fatal("no room for a %dx%d window", w, h);
    sync_window_port(wi);
    if (!wi->background) {
        wi->host = plat_win_create(storage, procID, goAway, title ? title : "");
        host_frame(wi);
    }
    link_window(storage, behind);
    qd_set_port(storage);
    if (visible) {
        WR8(storage + W_VISIBLE, 1);
        rehilite();
        layout();
    } else {
        set_port_vis(storage, &wi->vis_cont);
    }
    return storage;
}

void wm_dispose(uint32_t w, int free_storage) {
    WinInfo *wi = info(w);
    if (!wi) return;
    wdef_call(w, wDispose, 0);
    ctl_dispose_all(w);
    palette_forget_window(w);
    int was_visible = RD8(w + W_VISIBLE);
    uint32_t ownbuf = wi->owns_pixels ? wi->buf : 0;
    wi->fullscreen = 0;
    wi->owns_pixels = 0;
    wi->buf = 0;
    WR8(w + W_VISIBLE, 0);
    unlink_window(w);
    if (was_visible) {
        rehilite();
        layout();
    }
    if (last_front == w) last_front = 0;
    if (host_front == w) host_front = 0;
    if (main_win == w) {
        main_win = 0;
        plat_win_set_main(0);
    }
    if (click.win == w) click.valid = 0;
    for (int i = 0; i < npending; i++)
        if (pending[i].w == w) { memmove(&pending[i], &pending[i + 1], sizeof(PendingAct) * (npending - i - 1)); npending--; i--; }
    plat_win_destroy(wi->host);
    hr_free(&wi->vis_cont);
    if (ownbuf) px_free(ownbuf);
    int owns = wi->owns_storage;
    *wi = wins[--nwins];
    rgn_dispose(RD32(w + W_STRUC));
    rgn_dispose(RD32(w + W_CONT));
    rgn_dispose(RD32(w + W_UPDATE));
    port_close(w);
    mm_dispose_handle(RD32(w + W_TITLE));
    if (qd_port() == w) qd_set_port(wmgr_port);
    if (free_storage && owns) mm_dispose_ptr(w);
}

void wm_show(uint32_t w, int show) {
    if (!info(w) || (RD8(w + W_VISIBLE) != 0) == (show != 0)) return;
    WR8(w + W_VISIBLE, show ? 1 : 0);
    rehilite();
    layout();
}

static void bring_to_front(uint32_t w) {
    if (RD32(LM_WindowList) != w) {
        unlink_window(w);
        link_window(w, 0xFFFFFFFFu);
    }
    rehilite();
    layout();
}

void wm_select(uint32_t w) {
    if (info(w)) bring_to_front(w);
}

static void move_window(uint32_t w, int h, int v, int front) {
    Rect c = wm_content_global(w);
    int dh = h - c.left, dv = v - c.top;
    if (dh || dv) {
        rgn_offset(RD32(w + W_CONT), dh, dv);
        rgn_offset(RD32(w + W_STRUC), dh, dv);
        rgn_offset(RD32(w + W_UPDATE), dh, dv);
        if (custom_wdef_value(w)) offset_port_bounds(w, dh, dv);
        else set_port_bounds(w, wm_content_global(w));
        hr_offset(&info(w)->vis_cont, dh, dv);
        host_frame(info(w));
    }
    if (front && RD32(LM_WindowList) != w) {
        unlink_window(w);
        link_window(w, 0xFFFFFFFFu);
        rehilite();
    }
    layout();
}

static void size_window(uint32_t w, int width, int height) {
    WinInfo *wi = info(w);
    if (!alloc_pixels(wi, width, height)) {
        host_frame(wi);
        return;
    }
    Rect c = wm_content_global(w);
    rgn_set_rect(RD32(w + W_CONT), mkrect(c.top, c.left, c.top + height, c.left + width));
    Rect pr = rd_rect(w + PORT_RECT);
    wr_rect(w + PORT_RECT, mkrect(pr.top, pr.left, pr.top + height, pr.left + width));
    calc_regions(w);
    sync_window_port(wi);
    host_frame(wi);
    layout();
}

void wm_host_moved(uint32_t w, int h, int v) {
    if (!info(w)) return;
    from_host = 1;
    move_window(w, h, v, 0);
    from_host = 0;
}

void wm_move_window_to(uint32_t w, int h, int v) {
    if (info(w)) move_window(w, h, v, 0);
}

void wm_host_activated(uint32_t w) {
    if (!info(w) || !RD8(w + W_VISIBLE) || wm_front() == w) return;
    from_host = 1;
    bring_to_front(w);
    from_host = 0;
}

uint32_t wm_find_by_title(const char *title) {
    for (int i = 0; i < nwins; i++)
        if (!wins[i].background && pstr_eq_ci(deref(RD32(wins[i].w + W_TITLE)), title)) return wins[i].w;
    return 0;
}

/* Test hook: one line per Mac window, including the virtual background window. */
void wm_debug_dump(FILE *f) {
    uint32_t front = wm_front();
    for (int i = 0; i < nwins; i++) {
        WinInfo *wi = &wins[i];
        char title[256];
        pstr_to_c(deref(RD32(wi->w + W_TITLE)), title, sizeof title);
        Rect c = wm_content_global(wi->w);
        fprintf(f, "mac|title=%s|visible=%d|native=%d|background=%d|main=%d|front=%d|proc=%d|content=%d,%d,%d,%d|depth=%d|fullscreen=%d\n",
                title, RD8(wi->w + W_VISIBLE) ? 1 : 0, wi->host ? 1 : 0, wi->background, wi->w == main_win,
                wi->w == front, wm_proc_id(wi->w), c.left, c.top, c.right, c.bottom, wi->depth, wi->fullscreen);
    }
}

/* ---- hit testing ------------------------------------------------------------------------------ */
void wm_note_mouse_down(const HostEvent *e) {
    click.valid = 1;
    click.where = e->where;
    click.win = e->win;
    click.part = e->part;
    click.result = e->result;
}

static int noted(Point pt) { return click.valid && click.where.h == pt.h && click.where.v == pt.v; }

uint32_t wm_take_menu_choice(Point where) {
    if (!noted(where) || click.part != inMenuBar) return 0;
    click.part = 0;
    return click.result;
}

static int part_in(uint32_t w, Point pt) {
    if (custom_wdef_value(w)) {
        int hit = custom_wdef_hit(w, pt);
        if (hit >= wInContent && hit <= wInZoomOut) return hit + 2;
        return inDesk;
    }
    Rect ct = wm_content_global(w);
    if (!pt_in_rect(pt, ct)) return inDesk;
    if (has_grow(wm_proc_id(w)) && pt.h >= ct.right - 15 && pt.v >= ct.bottom - 15 && RD8(w + W_HILITED)) return inGrow;
    return inContent;
}

static int find_part(Point pt, uint32_t *win) {
    *win = 0;
    if (noted(pt) && click.part == inMenuBar) return inMenuBar;
    if (noted(pt) && click.win && info(click.win) && RD8(click.win + W_VISIBLE)) {
        int part = click.part ? click.part : part_in(click.win, pt);
        if (part != inDesk) *win = click.win;
        return part;
    }
    for (uint32_t w = RD32(LM_WindowList); w; w = RD32(w + W_NEXT)) {
        WinInfo *wi = info(w);
        if (!wi || wi->background || !RD8(w + W_VISIBLE)) continue;
        if (custom_wdef_value(w)) {
            if (!rgn_pt_in(RD32(w + W_STRUC), pt)) continue;
            int part = part_in(w, pt);
            if (part == inDesk) continue;
            *win = w;
            return part;
        }
        if (!pt_in_rect(pt, wm_content_global(w))) continue;
        *win = w;
        return part_in(w, pt);
    }
    return inDesk;
}

int wm_find(Point pt, uint32_t *win) {
    int part = find_part(pt, win);
    if (*win && (int16_t)RD16(*win + W_KIND) < 0 && part >= inContent) return inSysWindow;
    return part;
}

int wm_find_part(Point pt, uint32_t *win) { return find_part(pt, win); }

/* a native close button or zoom: answered once, for the window it was noted for */
static int take_native_part(uint32_t w, int part) {
    if (!click.valid || click.win != w || click.part != part) return 0;
    click.part = 0;
    return 1;
}

int wm_next_update(uint32_t *win) {
    for (uint32_t w = RD32(LM_WindowList); w; w = RD32(w + W_NEXT)) {
        WinInfo *wi = info(w);
        if (!wi || wi->background || !RD8(w + W_VISIBLE)) continue;
        if (!rgn_is_empty(RD32(w + W_UPDATE))) { *win = w; return 1; }
    }
    return 0;
}

int wm_next_activate(uint32_t *win, int *activate) {
    if (!npending) return 0;
    *win = pending[0].w;
    *activate = pending[0].activate;
    memmove(pending, pending + 1, sizeof(PendingAct) * (npending - 1));
    npending--;
    return 1;
}

void wm_track_pump(void) {
    ticks_update();
    plat_pump(10);
    plat_present();
}

/* ---- traps ------------------------------------------------------------------------------------- */
static uint32_t get_wmgr_port(void) {
    if (!wmgr_port) {
        wmgr_port = sys_alloc(PORT_SIZE);
        port_init(wmgr_port, 1);
        WR32(LM_WMgrPort, wmgr_port);
    }
    return wmgr_port;
}

void t_InitWindows(uint32_t op) {
    (void)op;
    get_wmgr_port();
    uint32_t gray = rgn_new();
    rgn_set_rect(gray, mkrect(MBAR_H, 0, SCREEN_H, SCREEN_W));
    WR32(LM_GrayRgn, gray);
    WR32(LM_WindowList, 0);
    wm_redraw_all();
    qd_set_port(wmgr_port);
}

void t_GetWMgrPort(uint32_t op) { (void)op; WR32(pop_l(), get_wmgr_port()); }

static void new_window_common(int color) {
    uint32_t refCon = pop_l();
    int goAway = pop_bool();
    uint32_t behind = pop_l();
    int16_t proc = pop_w();
    int visible = pop_bool();
    uint32_t title = pop_l();
    Rect b = rd_rect(pop_l());
    uint32_t storage = pop_l();
    char t[256];
    pstr_to_c(title, t, sizeof t);
    ret_l(wm_new_window(storage, b, t, visible, proc, behind, goAway, refCon, color));
}
void t_NewWindow(uint32_t op) { (void)op; new_window_common(0); }
void t_NewCWindow(uint32_t op) { (void)op; new_window_common(1); }

static void get_new_window_common(int color) {
    uint32_t behind = pop_l(), storage = pop_l();
    int16_t id = pop_w();
    uint32_t len;
    const uint8_t *d = rsrc_raw(FOURCC('W', 'I', 'N', 'D'), id, &len);
    if (!d) { ret_l(0); return; }
    Rect b = mkrect((int16_t)((d[0] << 8) | d[1]), (int16_t)((d[2] << 8) | d[3]), (int16_t)((d[4] << 8) | d[5]), (int16_t)((d[6] << 8) | d[7]));
    int proc = (int16_t)((d[8] << 8) | d[9]);
    int vis = d[10];
    int goaway = d[12];
    uint32_t refcon = ((uint32_t)d[14] << 24) | ((uint32_t)d[15] << 16) | ((uint32_t)d[16] << 8) | d[17];
    char t[256];
    int n = d[18];
    memcpy(t, d + 19, n);
    t[n] = 0;
    uint32_t w = wm_new_window(storage, b, t, vis, proc, behind, goaway, refcon, color);
    if (color) {                /* a palette with the template's id belongs to the window */
        uint32_t pal = palette_get_new(id);
        if (pal) palette_set(w, pal, 1);
    }
    ret_l(w);
}
void t_GetNewWindow(uint32_t op) { (void)op; get_new_window_common(0); }
void t_GetNewCWindow(uint32_t op) { (void)op; get_new_window_common(1); }

void t_CloseWindow(uint32_t op) { (void)op; wm_dispose(pop_l(), 0); }
void t_DisposeWindow(uint32_t op) { (void)op; wm_dispose(pop_l(), 1); }
void t_ShowWindow(uint32_t op) { (void)op; wm_show(pop_l(), 1); }
void t_HideWindow(uint32_t op) { (void)op; wm_show(pop_l(), 0); }
void t_ShowHide(uint32_t op) { (void)op; int s = pop_bool(); wm_show(pop_l(), s); }
void t_SelectWindow(uint32_t op) { (void)op; wm_select(pop_l()); }
void t_BringToFront(uint32_t op) { (void)op; wm_select(pop_l()); }
void t_SendBehind(uint32_t op) {
    (void)op;
    uint32_t behind = pop_l(), w = pop_l();
    unlink_window(w);
    link_window(w, behind);
    rehilite();
    layout();
}
/* The routines a program calls after changing the window order itself. Windows here never cover one
 * another's pixels, so there is no newly exposed content: only frames are drawn again. */
void t_CalcVis(uint32_t op) { (void)op; pop_l(); }                                 /* (window) */
void t_CalcVisBehind(uint32_t op) { (void)op; pop_l(); pop_l(); }                  /* (startWindow, clobberedRgn) */
void t_PaintOne(uint32_t op) { (void)op; pop_l(); pop_l(); layout(); }             /* (window, clobberedRgn) */
void t_PaintBehind(uint32_t op) { (void)op; pop_l(); pop_l(); layout(); }          /* (startWindow, clobberedRgn) */
void t_HiliteWindow(uint32_t op) {
    (void)op;
    int f = pop_bool();
    uint32_t w = pop_l();
    if (rt_trace_traps) rt_log("  window %08X hilite %d", w, f);
    WR8(w + W_HILITED, f);
}
void t_FrontWindow(uint32_t op) { (void)op; ret_l(wm_front()); }
void t_SetWTitle(uint32_t op) {
    (void)op;
    uint32_t t = pop_l(), w = pop_l();
    uint32_t th = RD32(w + W_TITLE);
    memcpy(mem + deref(th), mem + t, RD8(t) + 1);
    WinInfo *wi = info(w);
    if (wi) {
        char title[256];
        pstr_to_c(t, title, sizeof title);
        plat_win_set_title(wi->host, title);
    }
}
void t_GetWTitle(uint32_t op) {
    (void)op;
    uint32_t t = pop_l(), w = pop_l();
    uint32_t s = deref(RD32(w + W_TITLE));
    memcpy(mem + t, mem + s, RD8(s) + 1);
}
void t_SetWRefCon(uint32_t op) { (void)op; uint32_t v = pop_l(), w = pop_l(); WR32(w + W_REFCON, v); }
void t_GetWRefCon(uint32_t op) { (void)op; uint32_t w = pop_l(); ret_l(RD32(w + W_REFCON)); }
/* The auxiliary window record every window shares while it has no colours of its own: the standard
 * content, frame, text, hilite and title bar colours. */
static uint32_t default_aux_win(void) {
    static uint32_t aux;
    if (!aux) {
        static const uint32_t colors[] = { 0xFFFFFF, 0, 0, 0, 0xFFFFFF };
        enum { PARTS = sizeof colors / sizeof *colors };
        uint32_t table = mm_new_handle(8 + 8 * PARTS), p = deref(table);
        WR32(p, 0); WR16(p + 4, 0); WR16(p + 6, PARTS - 1);
        for (int i = 0; i < PARTS; i++) {
            WR16(p + 8 + i * 8, i);
            rgb_to_mac(colors[i], p + 10 + i * 8);
        }
        aux = mm_new_handle(28);
        memset(mem + deref(aux), 0, 28);
        WR32(deref(aux) + 8, table);                                    /* awCTable */
    }
    return aux;
}

void t_GetAuxWin(uint32_t op) {
    (void)op;
    uint32_t out = pop_l();
    pop_l();
    if (out) WR32(out, default_aux_win());
    ret_bool(0);                                                         /* no record of its own */
}
void t_GetWVariant(uint32_t op) {
    (void)op;
    uint32_t w = pop_l();
    uint32_t v = custom_wdef_value(w);
    ret_w((uint16_t)(v ? v >> 24 : wm_proc_id(w) & 0xF));
}
void t_SetWindowPic(uint32_t op) { (void)op; uint32_t p = pop_l(), w = pop_l(); WR32(w + W_PIC, p); }
void t_GetWindowPic(uint32_t op) { (void)op; uint32_t w = pop_l(); ret_l(RD32(w + W_PIC)); }
void t_MoveWindow(uint32_t op) {
    (void)op;
    int front = pop_bool();
    int16_t v = pop_w(), h = pop_w();
    uint32_t w = pop_l();
    if (info(w)) move_window(w, h, v, front);
}
void t_SizeWindow(uint32_t op) {
    (void)op;
    pop_bool();
    int16_t hgt = pop_w(), wid = pop_w();
    uint32_t w = pop_l();
    if (info(w) && wid > 0 && hgt > 0) size_window(w, wid, hgt);
}

static void port_local_to_global_rgn(uint32_t port, HRgn *r) {
    Point o = port_origin(port);
    hr_offset(r, -o.h, -o.v);
}

static void inval(uint32_t rgnOrRect, int isRect, int valid) {
    uint32_t port = qd_port();
    if (!info(port)) return;
    HRgn r;
    hr_init(&r);
    if (isRect) hr_from_rect(&r, rd_rect(rgnOrRect));
    else hr_from_mac(&r, rgnOrRect);
    port_local_to_global_rgn(port, &r);
    if (valid) {
        uint32_t u = RD32(port + W_UPDATE);
        HRgn cur;
        hr_init(&cur);
        hr_from_mac(&cur, u);
        hr_op(&cur, &cur, &r, HR_DIFF);
        hr_to_mac(&cur, u);
        hr_free(&cur);
    } else {
        wm_invalidate_global(port, &r);
    }
    hr_free(&r);
}
void t_InvalRect(uint32_t op) { (void)op; inval(pop_l(), 1, 0); }
void t_InvalRgn(uint32_t op) { (void)op; inval(pop_l(), 0, 0); }
void t_ValidRect(uint32_t op) { (void)op; inval(pop_l(), 1, 1); }
void t_ValidRgn(uint32_t op) { (void)op; inval(pop_l(), 0, 1); }

void t_BeginUpdate(uint32_t op) {
    (void)op;
    uint32_t w = pop_l();
    WinInfo *wi = info(w);
    if (!wi) return;
    HRgn u;
    hr_init(&u);
    hr_from_mac(&u, RD32(w + W_UPDATE));
    hr_op(&u, &u, &wi->vis_cont, HR_SECT);
    set_port_vis(w, &u);
    hr_free(&u);
    rgn_set_rect(RD32(w + W_UPDATE), mkrect(0, 0, 0, 0));
}
void t_EndUpdate(uint32_t op) {
    (void)op;
    uint32_t w = pop_l();
    WinInfo *wi = info(w);
    if (wi) set_port_vis(w, &wi->vis_cont);
}

void t_DrawGrowIcon(uint32_t op) {
    (void)op;
    uint32_t w = pop_l();
    if (custom_wdef_value(w)) {
        wdef_call(w, wDrawGIcon, 0);
        return;
    }
    if (!has_grow(wm_proc_id(w))) return;
    DrawCtx c;
    ctx_from_port(&c, w);
    Rect pr = port_rect(w);
    ctx_solid_rect(&c, mkrect(pr.top, pr.right - 16, pr.bottom, pr.right - 15), 0);
    ctx_solid_rect(&c, mkrect(pr.bottom - 16, pr.left, pr.bottom - 15, pr.right), 0);
    if (RD8(w + W_HILITED)) {
        Rect g = mkrect(pr.bottom - 15, pr.right - 15, pr.bottom, pr.right);
        ctx_solid_rect(&c, g, 0xFFFFFF);
        ctx_frame_rect(&c, mkrect(g.top + 4, g.left + 4, g.top + 13, g.left + 13), 1, 1, 0);
        ctx_frame_rect(&c, mkrect(g.top + 3, g.left + 3, g.top + 9, g.left + 9), 1, 1, 0);
    }
    ctx_free(&c);
}

void t_FindWindow(uint32_t op) {
    (void)op;
    uint32_t wp = pop_l();
    Point pt = pt_from_l(pop_l());
    uint32_t w;
    int part = wm_find(pt, &w);
    WR32(wp, w);
    ret_w((uint16_t)part);
}

/* Native title bars move standard windows (wm_host_moved); a custom WDEF owns its drag region. */
void t_DragWindow(uint32_t op) {
    (void)op;
    Rect dragrect = rd_rect(pop_l());
    Point start = pt_from_l(pop_l());
    uint32_t w = pop_l();
    if (custom_wdef_value(w)) drag_custom_window(w, start, &dragrect);
    else if (!(plat_modifiers() & modCmdKey) && info(w)) wm_select(w);
}

void t_TrackGoAway(uint32_t op) {
    (void)op;
    Point start = pt_from_l(pop_l());
    uint32_t w = pop_l();
    (void)start;
    if (custom_wdef_value(w)) ret_bool(track_custom_box(w, inGoAway));
    else ret_bool(take_native_part(w, inGoAway));
}

void t_TrackBox(uint32_t op) {
    (void)op;
    int16_t part = pop_w();
    Point start = pt_from_l(pop_l());
    uint32_t w = pop_l();
    (void)start;
    if (custom_wdef_value(w)) ret_bool(track_custom_box(w, part));
    else ret_bool(take_native_part(w, part));
}

void t_ZoomWindow(uint32_t op) {
    (void)op;
    pop_bool();
    int16_t part = pop_w();
    uint32_t w = pop_l();
    WinInfo *wi = info(w);
    if (!wi) return;
    Rect target;
    if (part == inZoomOut) {
        wi->user_state = wm_content_global(w);
        target = mkrect(MBAR_H + 20, 3, SCREEN_H - 4, SCREEN_W - 4);
        wi->zoomed = 1;
    } else {
        target = wi->user_state;
        wi->zoomed = 0;
    }
    Rect c = wm_content_global(w);
    if (target.left != c.left || target.top != c.top) move_window(w, target.left, target.top, 0);
    size_window(w, target.right - target.left, target.bottom - target.top);
}

static void grow_dimensions(uint32_t w, Point start, Point m, Rect limits, int *nw, int *nh) {
    Rect pr = rd_rect(w + PORT_RECT);
    int width = pr.right - pr.left + m.h - start.h;
    int height = pr.bottom - pr.top + m.v - start.v;
    if (width < limits.left) width = limits.left;
    if (height < limits.top) height = limits.top;
    if (width > limits.right) width = limits.right;
    if (height > limits.bottom) height = limits.bottom;
    *nw = width;
    *nh = height;
}

/* A native resize answers at once; a click on the Mac grow box starts a native resize. */
void t_GrowWindow(uint32_t op) {
    (void)op;
    Rect limits = rd_rect(pop_l());
    Point start = pt_from_l(pop_l());
    uint32_t w = pop_l();
    if (rt_trace_traps)
        rt_log("  grow limits min %dx%d max %dx%d", limits.left, limits.top, limits.right, limits.bottom);
    WinInfo *wi = info(w);
    int nw, nh;
    if (click.valid && click.win == w && click.part == inGrow) {
        click.part = 0;
        nw = (int)(click.result & 0xFFFF);
        nh = (int)(click.result >> 16);
    } else if (plat_headless) {
        int custom = custom_wdef_value(w) != 0;
        uint32_t growrect = custom ? mm_new_ptr(8) : 0;
        while (plat_button()) {
            wm_track_pump();
            Point m = plat_mouse();
            grow_dimensions(w, start, m, limits, &nw, &nh);
            if (custom && growrect) {
                Rect pg = window_port_global(w);
                wr_rect(growrect, mkrect(pg.top, pg.left, pg.top + nh, pg.left + nw));
                wdef_call(w, wGrow, growrect);
            }
        }
        if (growrect) mm_dispose_ptr(growrect);
        grow_dimensions(w, start, plat_mouse(), limits, &nw, &nh);
    } else if (!wi || !plat_win_track_grow(wi->host, &nw, &nh)) {
        ret_l(0);
        return;
    }
    if (nw < limits.left) nw = limits.left;
    if (nh < limits.top) nh = limits.top;
    if (nw > limits.right) nw = limits.right;
    if (nh > limits.bottom) nh = limits.bottom;
    Rect pr = rd_rect(w + PORT_RECT);
    if (nw == pr.right - pr.left && nh == pr.bottom - pr.top) {
        if (wi) host_frame(wi);
        ret_l(0);
    } else {
        ret_l(((uint32_t)nh << 16) | (uint32_t)nw);
    }
}

void t_CheckUpdate(uint32_t op) {
    (void)op;
    uint32_t ev = pop_l();
    uint32_t w;
    if (wm_next_update(&w)) {
        WR16(ev, evUpdate);
        WR32(ev + 2, w);
        ret_bool(1);
    } else {
        ret_bool(0);
    }
}

void t_PinRect(uint32_t op) {
    (void)op;
    Point p = pt_from_l(pop_l());
    Rect r = rd_rect(pop_l());
    if (p.h < r.left) p.h = r.left;
    if (p.h >= r.right) p.h = r.right - 1;
    if (p.v < r.top) p.v = r.top;
    if (p.v >= r.bottom) p.v = r.bottom - 1;
    ret_l(pt_to_l(p));
}

/* follows the mouse until it is released; the outline is not drawn */
void t_DragGrayRgn(uint32_t op) {
    (void)op;
    pop_l();
    pop_w();
    pop_l();
    Rect limit = rd_rect(pop_l());
    Point start = pt_from_l(pop_l());
    pop_l();
    while (plat_button()) wm_track_pump();
    Point last = plat_mouse();
    int dh = last.h - start.h, dv = last.v - start.v;
    ret_l(pt_in_rect(last, limit) ? (((uint32_t)(uint16_t)dv << 16) | (uint16_t)dh) : 0x80008000u);
}

void wm_register(void) {
    TB(0xA912, t_InitWindows);
    TB(0xA910, t_GetWMgrPort);
    TB(0xAA48, t_GetWMgrPort);
    TB(0xA913, t_NewWindow);
    TB(0xAA45, t_NewCWindow);
    TB(0xA9BD, t_GetNewWindow);
    TB(0xAA46, t_GetNewCWindow);
    TB(0xA92D, t_CloseWindow);
    TB(0xA914, t_DisposeWindow);
    TB(0xA915, t_ShowWindow);
    TB(0xA916, t_HideWindow);
    TB(0xA908, t_ShowHide);
    TB(0xA91F, t_SelectWindow);
    TB(0xA920, t_BringToFront);
    TB(0xA921, t_SendBehind);
    TB(0xA91C, t_HiliteWindow);
    TB(0xA909, t_CalcVis);
    TB(0xA90A, t_CalcVisBehind);
    TB(0xA90C, t_PaintOne);
    TB(0xA90D, t_PaintBehind);
    TB(0xA924, t_FrontWindow);
    TB(0xA91A, t_SetWTitle);
    TB(0xA919, t_GetWTitle);
    TB(0xA918, t_SetWRefCon);
    TB(0xA917, t_GetWRefCon);
    TB(0xA80A, t_GetWVariant);
    TB(0xAA42, t_GetAuxWin);
    TB(0xA92E, t_SetWindowPic);
    TB(0xA92F, t_GetWindowPic);
    TB(0xA91B, t_MoveWindow);
    TB(0xA91D, t_SizeWindow);
    TB(0xA928, t_InvalRect);
    TB(0xA927, t_InvalRgn);
    TB(0xA92A, t_ValidRect);
    TB(0xA929, t_ValidRgn);
    TB(0xA922, t_BeginUpdate);
    TB(0xA923, t_EndUpdate);
    TB(0xA904, t_DrawGrowIcon);
    TB(0xA92C, t_FindWindow);
    TB(0xA925, t_DragWindow);
    TB(0xA91E, t_TrackGoAway);
    TB(0xA83B, t_TrackBox);
    TB(0xA83A, t_ZoomWindow);
    TB(0xA92B, t_GrowWindow);
    TB(0xA911, t_CheckUpdate);
    TB(0xA94E, t_PinRect);
    TB(0xA905, t_DragGrayRgn);
}

static void drag_custom_window(uint32_t w, Point start, const Rect *bounds) {
    int front = !(plat_modifiers() & modCmdKey);
    while (plat_button()) wm_track_pump();
    Point end = plat_mouse();
    if (bounds && !pt_in_rect(end, *bounds)) return;
    int dh = end.h - start.h, dv = end.v - start.v;
    Rect c = wm_content_global(w);
    move_window(w, c.left + dh, c.top + dv, front);
}

/* Standard desk-accessory windows still use native frames; custom definition windows own theirs. */
void wm_drag(uint32_t w, Point start) {
    WinInfo *wi = info(w);
    if (!wi) return;
    if (!custom_wdef_value(w)) {
        if (RD32(LM_WindowList) != w) wm_select(w);
        return;
    }
    drag_custom_window(w, start, NULL);
}

int wm_track_goaway(uint32_t w) {
    if (custom_wdef_value(w)) return track_custom_box(w, inGoAway);
    return take_native_part(w, inGoAway);
}
