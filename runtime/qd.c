/* QuickDraw / Color QuickDraw reimplementation drawing into emulated memory. */
#include <math.h>
#include "qd.h"

static uint32_t g_screen_pixmap_h;   /* PixMapHandle for the main screen */
static uint32_t g_main_gdevice_h;    /* GDHandle */
static uint32_t g_cur_gdevice_h;
static uint32_t g_default_ctab[9];   /* CTabHandle per depth */

/* ---- colour tables ----------------------------------------------------------------- */
static const uint32_t clut4[16] = {
    0xFFFFFF, 0xFCF305, 0xFF6402, 0xDD0806, 0xF20884, 0x4600A5, 0x0000D4, 0x02ABEA,
    0x1FB714, 0x006411, 0x562C05, 0x90713A, 0xC0C0C0, 0x808080, 0x404040, 0x000000};

static uint32_t clut8_rgb(int i) {
    if (i < 215) {
        int r = 5 - i / 36, g = 5 - (i / 6) % 6, b = 5 - i % 6;
        return (uint32_t)(r * 0x33) << 16 | (uint32_t)(g * 0x33) << 8 | (uint32_t)(b * 0x33);
    }
    if (i == 255) return 0;
    static const uint8_t ramp[10] = {0xEE, 0xDD, 0xBB, 0xAA, 0x88, 0x77, 0x55, 0x44, 0x22, 0x11};
    int k = (i - 215) / 10, v = ramp[(i - 215) % 10];
    if (k == 0) return (uint32_t)v << 16;
    if (k == 1) return (uint32_t)v << 8;
    if (k == 2) return (uint32_t)v;
    return (uint32_t)v * 0x010101u;
}

static uint32_t make_ctab(int depth) {
    int n = 1 << depth;
    uint32_t h = mm_new_handle(8 + 8 * n);
    uint32_t p = deref(h);
    WR32(p, 8 + depth);
    WR16(p + 4, 0x8000);
    WR16(p + 6, n - 1);
    for (int i = 0; i < n; i++) {
        uint32_t rgb;
        if (depth == 1) rgb = i ? 0 : 0xFFFFFF;
        else if (depth == 2) rgb = (uint32_t[]){0xFFFFFF, 0xAAAAAA, 0x555555, 0}[i];
        else if (depth == 4) rgb = clut4[i];
        else rgb = clut8_rgb(i);
        WR16(p + 8 + i * 8, i);
        rgb_to_mac(rgb, p + 8 + i * 8 + 2);
    }
    return h;
}

uint32_t rgb_from_mac(uint32_t a) {
    return ((RD16(a) >> 8) << 16) | ((RD16(a + 2) >> 8) << 8) | (RD16(a + 4) >> 8);
}

void rgb_to_mac(uint32_t rgb, uint32_t a) {
    uint32_t r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
    WR16(a, r * 0x101);
    WR16(a + 2, g * 0x101);
    WR16(a + 4, b * 0x101);
}

typedef struct { uint32_t h, seed; int n; uint32_t rgb[256]; } CtabCache;
static CtabCache ctcache[16];
static int ctcache_next;

static const CtabCache *ctab_load(uint32_t ctab, int depth) {
    if (!ctab || !deref(ctab)) {
        if (depth > 8) depth = 8;
        if (!g_default_ctab[depth]) g_default_ctab[depth] = make_ctab(depth);
        ctab = g_default_ctab[depth];
    }
    uint32_t p = deref(ctab);
    uint32_t seed = RD32(p) ^ (RD16(p + 6) << 20);
    for (int i = 0; i < 16; i++)
        if (ctcache[i].h == ctab && ctcache[i].seed == seed) return &ctcache[i];
    CtabCache *c = &ctcache[ctcache_next];
    ctcache_next = (ctcache_next + 1) % 16;
    c->h = ctab;
    c->seed = seed;
    int n = (int16_t)RD16(p + 6) + 1;
    if (n > 256) n = 256;
    if (n < 0) n = 0;
    c->n = n;
    int device = (RD16(p + 4) & 0x8000) != 0;
    for (int i = 0; i < 256; i++) c->rgb[i] = (i & 1) ? 0 : 0xFFFFFF;
    for (int i = 0; i < n; i++) {
        int v = device ? i : (RD16(p + 8 + i * 8) & 0xFF);
        c->rgb[v] = rgb_from_mac(p + 8 + i * 8 + 2);
    }
    return c;
}

uint32_t ctab_rgb(uint32_t ctab, int depth, int index) { return ctab_load(ctab, depth)->rgb[index & 0xFF]; }

static int ctab_index(uint32_t ctab, int depth, uint32_t rgb) {
    const CtabCache *c = ctab_load(ctab, depth);
    int n = 1 << depth, best = 0;
    int r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
    int bd = 1 << 30;
    for (int i = 0; i < n; i++) {
        uint32_t e = c->rgb[i];
        int dr = r - (int)((e >> 16) & 0xFF), dg = g - (int)((e >> 8) & 0xFF), db = b - (int)(e & 0xFF);
        int d = dr * dr + dg * dg + db * db;
        if (d < bd) { bd = d; best = i; if (!d) break; }
    }
    return best;
}

uint32_t classic_color(int32_t c) {
    switch (c) {
    case 33: return 0x000000;
    case 30: return 0xFFFFFF;
    case 205: return 0xDD0806;
    case 341: return 0x1FB714;
    case 409: return 0x0000D4;
    case 273: return 0x02ABEA;
    case 137: return 0xF20884;
    case 69: return 0xFCF305;
    default: return 0x000000;
    }
}

/* ---- surfaces ---------------------------------------------------------------------- */
static Surface screen_surface(void) {
    Surface s = {LAYOUT_SCREEN_BASE, SCREEN_BUF_W * 4, 32, mkrect(0, 0, SCREEN_BUF_H, SCREEN_BUF_W), 0};
    return s;
}

static Surface surface_from_bits(uint32_t bm) {
    Surface s;
    uint32_t rb = RD16(bm + 4);
    if ((rb & 0xC000) == 0xC000) return surface_from_bits(deref(RD32(bm)));
    s.base = RD32(bm) & ADDR_MASK;
    s.bounds = rd_rect(bm + 6);
    if (rb & 0x8000) {
        s.rowBytes = rb & 0x3FFF;
        s.depth = RD16(bm + 32);
        s.ctab = RD32(bm + 42);
    } else {
        s.rowBytes = rb;
        s.depth = 1;
        s.ctab = 0;
    }
    if (s.base == LAYOUT_SCREEN_BASE) {
        if (wm_window_surface(bm, &s)) return s;
        Rect b = s.bounds;
        s = screen_surface();
        s.bounds = mkrect(b.top, b.left, b.top + (b.bottom - b.top < SCREEN_BUF_H ? b.bottom - b.top : SCREEN_BUF_H),
                          b.left + (b.right - b.left < SCREEN_BUF_W ? b.right - b.left : SCREEN_BUF_W));
    }
    if (s.depth != 1 && s.depth != 2 && s.depth != 4 && s.depth != 8 && s.depth != 16 && s.depth != 32) s.depth = 8;
    return s;
}

int port_is_color(uint32_t port) { return port && (RD16(port + CPORT_VERSION) & 0xC000) == 0xC000; }

Surface port_surface(uint32_t port) {
    if (port_is_color(port)) return surface_from_bits(deref(RD32(port + CPORT_PIXMAP)));
    return surface_from_bits(port + 2);
}

Rect port_rect(uint32_t port) { return rd_rect(port + PORT_RECT); }

/* From the Mac bitmap's own bounds: a window's surface is its private pixels, but local and
 * global coordinates still relate through the screen-shaped bounds the Mac sees. */
Point port_origin(uint32_t port) {
    uint32_t bm = port_is_color(port) ? deref(RD32(port + CPORT_PIXMAP)) : port + 2;
    Rect b = rd_rect(bm + 6);
    Point p = {b.top, b.left};
    return p;
}

static inline uint32_t px_addr(const Surface *s, int px, int py) {
    return s->base + (uint32_t)(py * s->rowBytes) + (uint32_t)((px * s->depth) >> 3);
}

static uint32_t surf_get_raw(const Surface *s, int px, int py) {
    uint32_t a = px_addr(s, px, py);
    switch (s->depth) {
    case 1: return (PX_RD8(a) >> (7 - (px & 7))) & 1;
    case 2: return (PX_RD8(a) >> (6 - 2 * (px & 3))) & 3;
    case 4: return (PX_RD8(a) >> ((px & 1) ? 0 : 4)) & 15;
    case 8: return PX_RD8(a);
    case 16: return PX_RD16(a);
    default: return PX_RD32(a) & 0xFFFFFF;
    }
}

static uint32_t raw_to_rgb(const Surface *s, uint32_t v) {
    if (s->depth == 32) return v & 0xFFFFFF;
    if (s->depth == 16) {
        uint32_t r = (v >> 10) & 31, g = (v >> 5) & 31, b = v & 31;
        return ((r * 255 / 31) << 16) | ((g * 255 / 31) << 8) | (b * 255 / 31);
    }
    if (s->depth == 1) return v ? 0 : 0xFFFFFF;
    return ctab_rgb(s->ctab, s->depth, (int)v);
}

static uint32_t rgb_to_raw(const Surface *s, uint32_t rgb) {
    if (s->depth == 32) return rgb & 0xFFFFFF;
    if (s->depth == 16) return (((rgb >> 19) & 31) << 10) | (((rgb >> 11) & 31) << 5) | ((rgb >> 3) & 31);
    if (s->depth == 1) {
        int l = (int)(((rgb >> 16) & 0xFF) * 3 + ((rgb >> 8) & 0xFF) * 6 + (rgb & 0xFF));
        return l < 128 * 10 ? 1 : 0;
    }
    return (uint32_t)ctab_index(s->ctab, s->depth, rgb);
}

static void surf_put_raw(const Surface *s, int px, int py, uint32_t v) {
    uint32_t a = px_addr(s, px, py);
    switch (s->depth) {
    case 1: { int sh = 7 - (px & 7); PX_WR8(a, (PX_RD8(a) & ~(1u << sh)) | ((v & 1) << sh)); break; }
    case 2: { int sh = 6 - 2 * (px & 3); PX_WR8(a, (PX_RD8(a) & ~(3u << sh)) | ((v & 3) << sh)); break; }
    case 4: { int sh = (px & 1) ? 0 : 4; PX_WR8(a, (PX_RD8(a) & ~(15u << sh)) | ((v & 15) << sh)); break; }
    case 8: PX_WR8(a, v); break;
    case 16: PX_WR16(a, v); break;
    default: PX_WR32(a, v & 0xFFFFFF); break;
    }
}

static inline int surf_inside(const Surface *s, int x, int y) {
    return x >= s->bounds.left && x < s->bounds.right && y >= s->bounds.top && y < s->bounds.bottom;
}

uint32_t surf_get_rgb(const Surface *s, int px, int py) { return raw_to_rgb(s, surf_get_raw(s, px, py)); }

static void surf_invert(const Surface *s, int px, int py) {
    uint32_t v = surf_get_raw(s, px, py);
    uint32_t m = s->depth >= 16 ? (s->depth == 16 ? 0x7FFF : 0xFFFFFF) : ((1u << s->depth) - 1);
    surf_put_raw(s, px, py, v ^ m);
}

void ctx_put_rgb(DrawCtx *c, int x, int y, uint32_t rgb, int mode) {
    const Surface *s = &c->s;
    if (!surf_inside(s, x, y)) return;
    int px = x - s->bounds.left, py = y - s->bounds.top;
    int m = mode & 0x7F;
    if (m >= 8 && m < 16) m -= 8;
    switch (m) {
    case 1: case 5: if (rgb != 0xFFFFFF) surf_put_raw(s, px, py, rgb_to_raw(s, rgb)); break;
    case 2: case 6:
        if (s->depth >= 16) surf_put_raw(s, px, py, rgb_to_raw(s, raw_to_rgb(s, surf_get_raw(s, px, py)) ^ (~rgb & 0xFFFFFF)));
        else if (rgb != 0xFFFFFF) surf_invert(s, px, py);
        break;
    case 3: case 7: if (rgb != 0xFFFFFF) surf_put_raw(s, px, py, rgb_to_raw(s, c->bk)); break;
    case 4: surf_put_raw(s, px, py, rgb_to_raw(s, ~rgb & 0xFFFFFF)); break;
    case 36: if (rgb != c->bk) surf_put_raw(s, px, py, rgb_to_raw(s, rgb)); break;
    case 50: surf_invert(s, px, py); break;
    default: surf_put_raw(s, px, py, rgb_to_raw(s, rgb)); break;
    }
}

void ctx_put_bit(DrawCtx *c, int x, int y, int bit, int mode) {
    const Surface *s = &c->s;
    if (!surf_inside(s, x, y)) return;
    int px = x - s->bounds.left, py = y - s->bounds.top;
    int m = mode & 0x7F;
    if (m == 36) { if (bit) surf_put_raw(s, px, py, rgb_to_raw(s, c->fg)); return; }
    if (m == 50) { if (bit) surf_invert(s, px, py); return; }
    if (m >= 32) m = 0;
    m &= 7;
    if (m >= 4) { bit = !bit; m -= 4; }
    switch (m) {
    case 0: surf_put_raw(s, px, py, rgb_to_raw(s, bit ? c->fg : c->bk)); break;
    case 1: if (bit) surf_put_raw(s, px, py, rgb_to_raw(s, c->fg)); break;
    case 2: if (bit) surf_invert(s, px, py); break;
    case 3: if (bit) surf_put_raw(s, px, py, rgb_to_raw(s, c->bk)); break;
    }
}

/* ---- patterns ---------------------------------------------------------------------- */
Pat pat_solid_black(void) {
    Pat p;
    memset(&p, 0, sizeof p);
    memset(p.bits, 0xFF, 8);
    return p;
}

Pat pat_from_bits(uint32_t addr) {
    Pat p;
    memset(&p, 0, sizeof p);
    for (int i = 0; i < 8; i++) p.bits[i] = (uint8_t)RD8(addr + i);
    return p;
}

void pat_free(Pat *p) {
    free(p->rgb);
    p->rgb = NULL;
}

/* PixPat: patType(0) patMap(2) patData(6) patXData(10) patXValid(14) patXMap(16) pat1Data(20) */
Pat pat_from_pixpat(uint32_t pp) {
    Pat p;
    memset(&p, 0, sizeof p);
    uint32_t r = deref(pp);
    if (!r) { memset(p.bits, 0xFF, 8); return p; }
    for (int i = 0; i < 8; i++) p.bits[i] = (uint8_t)RD8(r + 20 + i);
    int type = RD16(r);
    if (type == 1) {
        uint32_t pm = deref(RD32(r + 2)), data = deref(RD32(r + 6));
        if (pm && data) {
            Surface s;
            s.base = data;
            s.rowBytes = RD16(pm + 4) & 0x3FFF;
            s.bounds = rd_rect(pm + 6);
            s.depth = RD16(pm + 32);
            s.ctab = RD32(pm + 42);
            int w = s.bounds.right - s.bounds.left, h = s.bounds.bottom - s.bounds.top;
            if (w > 0 && h > 0 && w <= 256 && h <= 256) {
                p.type = 1;
                p.w = w;
                p.h = h;
                p.rgb = (uint32_t *)malloc(sizeof(uint32_t) * w * h);
                for (int y = 0; y < h; y++)
                    for (int x = 0; x < w; x++) p.rgb[y * w + x] = surf_get_rgb(&s, x, y);
            }
        }
    } else if (type == 2) {
        p.type = 1;
        p.w = p.h = 1;
        p.rgb = (uint32_t *)malloc(sizeof(uint32_t));
        p.rgb[0] = rgb_from_mac(deref(RD32(r + 2)));
    }
    return p;
}

Pat port_pen_pat(uint32_t port) {
    if (port_is_color(port)) return pat_from_pixpat(RD32(port + CPORT_PNPIXPAT));
    return pat_from_bits(port + PORT_PNPAT);
}

Pat port_bk_pat(uint32_t port) {
    if (port_is_color(port)) return pat_from_pixpat(RD32(port + CPORT_BKPIXPAT));
    return pat_from_bits(port + PORT_BKPAT);
}

static Pat port_fill_pat(uint32_t port) {
    if (port_is_color(port)) return pat_from_pixpat(RD32(port + CPORT_FILLPIXPAT));
    return pat_from_bits(port + PORT_FILLPAT);
}

static uint32_t new_pixpat_bw(const uint8_t bits[8]) {
    uint32_t h = mm_new_handle(28);
    uint32_t p = deref(h);
    WR16(p, 0);
    for (int i = 0; i < 8; i++) WR8(p + 20 + i, bits[i]);
    return h;
}

static void set_pixpat_bw(uint32_t pph, uint32_t patAddr) {
    uint32_t p = deref(pph);
    if (!p) return;
    WR16(p, 0);
    for (int i = 0; i < 8; i++) WR8(p + 20 + i, RD8(patAddr + i));
}

/* ---- ports --------------------------------------------------------------------------- */
uint32_t qd_globals(void) { return RD32(LAYOUT_A5); }

uint32_t qd_port(void) {
    uint32_t g = qd_globals();
    return g ? RD32(g) : 0;
}

void qd_set_port(uint32_t p) {
    uint32_t g = qd_globals();
    if (g) WR32(g, p);
}

uint32_t screen_pixmap(void) { return g_screen_pixmap_h; }
uint32_t main_gdevice(void) { return g_main_gdevice_h; }

static void write_pixmap(uint32_t pm, uint32_t base, int rowBytes, Rect bounds, int depth, uint32_t ctab) {
    WR32(pm, base);
    WR16(pm + 4, 0x8000 | rowBytes);
    wr_rect(pm + 6, bounds);
    WR16(pm + 14, 0);
    WR16(pm + 16, 0);
    WR32(pm + 18, 0);
    WR32(pm + 22, 72 << 16);
    WR32(pm + 26, 72 << 16);
    WR16(pm + 30, depth >= 16 ? 16 : 0);
    WR16(pm + 32, depth);
    WR16(pm + 34, depth >= 16 ? 3 : 1);
    WR16(pm + 36, depth == 32 ? 8 : depth == 16 ? 5 : depth);
    WR32(pm + 38, 0);
    WR32(pm + 42, ctab);
    WR32(pm + 46, 0);
}

static void qd_init_screen(void) {
    if (g_screen_pixmap_h) return;
    g_screen_pixmap_h = mm_new_handle(50);
    /* The screen the game is told about: windows always hold 32-bit pixels, but games written
     * for 256 colours check the main device and want to see an indexed 8-bit screen. */
    int indexed = rt_game.screen_depth == 8;
    uint32_t ct;
    if (indexed) {
        ct = make_ctab(8);
    } else {
        ct = mm_new_handle(8);
        WR16(deref(ct) + 6, 0xFFFF);
    }
    write_pixmap(deref(g_screen_pixmap_h), LAYOUT_SCREEN_BASE, SCREEN_W * 4, mkrect(0, 0, SCREEN_H, SCREEN_W), indexed ? 8 : 32, ct);
    g_main_gdevice_h = mm_new_handle(62);
    uint32_t gd = deref(g_main_gdevice_h);
    WR16(gd + 4, indexed ? 0 : 2); /* clutType or directType */
    WR16(gd + 20, 0x8000 | 0x2000 | 0x0400 | 0x0001); /* gdDevType|mainScreen|screenDevice|noDriver */
    WR32(gd + 22, g_screen_pixmap_h);
    wr_rect(gd + 34, mkrect(0, 0, SCREEN_H, SCREEN_W));
    WR32(gd + 42, 0x84);
    g_cur_gdevice_h = g_main_gdevice_h;
    WR32(LM_MainDevice, g_main_gdevice_h);
    WR32(LM_DeviceList, g_main_gdevice_h);
    WR32(LM_TheGDevice, g_main_gdevice_h);
    /* desktop background */
    for (uint32_t i = 0; i < SCREEN_BUF_W * SCREEN_BUF_H; i++) WR32(LAYOUT_SCREEN_BASE + i * 4, 0x808080);
}

void port_init(uint32_t port, int color) {
    qd_init_screen();
    memset(mem + port, 0, PORT_SIZE);
    Rect scr = mkrect(0, 0, SCREEN_H, SCREEN_W);
    if (color) {
        uint32_t pmh = mm_new_handle(50);
        memcpy(mem + deref(pmh), mem + deref(g_screen_pixmap_h), 50);
        WR32(port + CPORT_PIXMAP, pmh);
        WR16(port + CPORT_VERSION, 0xC000);
        WR32(port + 8, mm_new_handle(36));
        static const uint8_t white[8] = {0}, black[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
        WR32(port + CPORT_BKPIXPAT, new_pixpat_bw(white));
        WR32(port + CPORT_PNPIXPAT, new_pixpat_bw(black));
        WR32(port + CPORT_FILLPIXPAT, new_pixpat_bw(black));
        rgb_to_mac(0x000000, port + CPORT_RGBFG);
        rgb_to_mac(0xFFFFFF, port + CPORT_RGBBK);
    } else {
        WR32(port + 2, LAYOUT_SCREEN_BASE);
        WR16(port + 6, SCREEN_W * 4 & 0x3FFF);
        wr_rect(port + 8, scr);
        for (int i = 0; i < 8; i++) {
            WR8(port + PORT_BKPAT + i, 0);
            WR8(port + PORT_PNPAT + i, 0xFF);
            WR8(port + PORT_FILLPAT + i, 0xFF);
        }
    }
    wr_rect(port + PORT_RECT, scr);
    uint32_t vis = rgn_new(), clip = rgn_new();
    rgn_set_rect(vis, scr);
    rgn_set_rect(clip, mkrect(-32767, -32767, 32767, 32767));
    WR32(port + PORT_VIS, vis);
    WR32(port + PORT_CLIP, clip);
    WR32(port + PORT_PNSIZE, 0x00010001);
    WR16(port + PORT_PNMODE, 8);
    WR16(port + PORT_TXMODE, 1);
    WR32(port + PORT_FGCOLOR, 33);
    WR32(port + PORT_BKCOLOR, 30);
}

void port_set_rgb_fg(uint32_t port, uint32_t rgb) {
    if (port_is_color(port)) rgb_to_mac(rgb, port + CPORT_RGBFG);
}
void port_set_rgb_bk(uint32_t port, uint32_t rgb) {
    if (port_is_color(port)) rgb_to_mac(rgb, port + CPORT_RGBBK);
}

uint32_t port_fg(uint32_t port) {
    if (port_is_color(port)) return rgb_from_mac(port + CPORT_RGBFG);
    return classic_color((int32_t)RD32(port + PORT_FGCOLOR));
}

uint32_t port_bk(uint32_t port) {
    if (port_is_color(port)) return rgb_from_mac(port + CPORT_RGBBK);
    return classic_color((int32_t)RD32(port + PORT_BKCOLOR));
}

/* ---- draw contexts ------------------------------------------------------------------- */
void ctx_from_port(DrawCtx *c, uint32_t port) {
    c->s = port_surface(port);
    hr_init(&c->clip);
    HRgn t;
    hr_init(&t);
    hr_from_rect(&c->clip, port_rect(port));
    hr_from_mac(&t, RD32(port + PORT_VIS));
    hr_op(&c->clip, &c->clip, &t, HR_SECT);
    hr_from_mac(&t, RD32(port + PORT_CLIP));
    hr_op(&c->clip, &c->clip, &t, HR_SECT);
    hr_free(&t);
    c->fg = port_fg(port);
    c->bk = port_bk(port);
    wm_note_draw(port);
}

void ctx_screen(DrawCtx *c, const HRgn *clip) {
    qd_init_screen();
    c->s = screen_surface();
    hr_init(&c->clip);
    if (clip) hr_copy(&c->clip, clip);
    else hr_from_rect(&c->clip, mkrect(0, 0, SCREEN_H, SCREEN_W));
    c->fg = 0;
    c->bk = 0xFFFFFF;
}

void ctx_free(DrawCtx *c) {
    rt_measure_draw();
    hr_free(&c->clip);
}

void ctx_fill(DrawCtx *c, const HRgn *shape, const Pat *p, int mode) {
    HRgn r;
    hr_init(&r);
    hr_op(&r, shape, &c->clip, HR_SECT);
    int m = mode & 0x7F;
    if (m < 8) m += 8;
    for (int y = r.top; y < r.bottom; y++) {
        const int16_t *xs;
        int n = hr_row(&r, y, &xs);
        int py = y - c->s.bounds.top;
        for (int i = 0; i + 1 < n; i += 2) {
            for (int x = xs[i]; x < xs[i + 1]; x++) {
                int px = x - c->s.bounds.left;
                if (p->type == 1) {
                    uint32_t rgb = p->rgb[((py % p->h + p->h) % p->h) * p->w + ((px % p->w + p->w) % p->w)];
                    if (m == 8 || m == 12) ctx_put_rgb(c, x, y, m == 12 ? ~rgb & 0xFFFFFF : rgb, 0);
                    else ctx_put_rgb(c, x, y, rgb, m);
                } else {
                    int bit = (p->bits[py & 7] >> (7 - (px & 7))) & 1;
                    ctx_put_bit(c, x, y, bit, m);
                }
            }
        }
    }
    hr_free(&r);
}

void ctx_fill_rect(DrawCtx *c, Rect rc, const Pat *p, int mode) {
    HRgn r;
    hr_init(&r);
    hr_from_rect(&r, rc);
    ctx_fill(c, &r, p, mode);
    hr_free(&r);
}

void ctx_solid_rect(DrawCtx *c, Rect rc, uint32_t rgb) {
    uint32_t fg = c->fg;
    c->fg = rgb;
    Pat p = pat_solid_black();
    ctx_fill_rect(c, rc, &p, 8);
    c->fg = fg;
}

void ctx_frame_rect(DrawCtx *c, Rect r, int pw, int ph, uint32_t rgb) {
    if (rect_empty(r)) return;
    HRgn a, b;
    hr_init(&a);
    hr_init(&b);
    hr_from_rect(&a, r);
    hr_from_rect(&b, mkrect(r.top + ph, r.left + pw, r.bottom - ph, r.right - pw));
    hr_op(&a, &a, &b, HR_DIFF);
    uint32_t fg = c->fg;
    c->fg = rgb;
    Pat p = pat_solid_black();
    ctx_fill(c, &a, &p, 8);
    c->fg = fg;
    hr_free(&a);
    hr_free(&b);
}

void ctx_invert_rect(DrawCtx *c, Rect rc) {
    Pat p = pat_solid_black();
    ctx_fill_rect(c, rc, &p, 10);
}

static void hr_add_rect(HRgn *acc, Rect r) {
    HRgn t;
    hr_init(&t);
    hr_from_rect(&t, r);
    hr_op(acc, acc, &t, HR_UNION);
    hr_free(&t);
}

void ctx_line(DrawCtx *c, int h0, int v0, int h1, int v1, int pw, int ph, const Pat *p, int mode) {
    if (pw <= 0 || ph <= 0) return;
    HRgn acc;
    hr_init(&acc);
    if (h0 == h1 || v0 == v1) {
        hr_add_rect(&acc, mkrect(v0 < v1 ? v0 : v1, h0 < h1 ? h0 : h1, (v0 > v1 ? v0 : v1) + ph, (h0 > h1 ? h0 : h1) + pw));
    } else {
        int dx = abs(h1 - h0), dy = abs(v1 - v0), sx = h0 < h1 ? 1 : -1, sy = v0 < v1 ? 1 : -1;
        int err = dx - dy, x = h0, y = v0;
        for (;;) {
            hr_add_rect(&acc, mkrect(y, x, y + ph, x + pw));
            if (x == h1 && y == v1) break;
            int e2 = 2 * err;
            if (e2 > -dy) { err -= dy; x += sx; }
            if (e2 < dx) { err += dx; y += sy; }
        }
    }
    ctx_fill(c, &acc, p, mode);
    hr_free(&acc);
}

void hr_round_rect(HRgn *r, Rect rc, int ow, int oh) {
    hr_free(r);
    if (rect_empty(rc)) { hr_from_rect(r, rc); return; }
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (ow > w) ow = w;
    if (oh > h) oh = h;
    HRgn acc;
    hr_init(&acc);
    double a = ow / 2.0, b = oh / 2.0;
    for (int y = rc.top; y < rc.bottom; y++) {
        int inset = 0;
        double yy = -1;
        if (b > 0) {
            if (y - rc.top < b) yy = b - (y - rc.top) - 0.5;
            else if (rc.bottom - 1 - y < b) yy = b - (rc.bottom - 1 - y) - 0.5;
        }
        if (yy >= 0 && a > 0) {
            double t = 1.0 - (yy * yy) / (b * b);
            if (t < 0) t = 0;
            double xx = a * sqrt(t);
            inset = (int)(a - xx + 0.5);
        }
        if (rc.left + inset < rc.right - inset) hr_add_rect(&acc, mkrect(y, rc.left + inset, y + 1, rc.right - inset));
    }
    *r = acc;
}

void hr_oval(HRgn *r, Rect rc) { hr_round_rect(r, rc, rc.right - rc.left, rc.bottom - rc.top); }

static void ctx_shape_frame(DrawCtx *c, HRgn *outer, HRgn *inner, const Pat *p, int mode) {
    hr_op(outer, outer, inner, HR_DIFF);
    ctx_fill(c, outer, p, mode);
}

void ctx_oval(DrawCtx *c, Rect r, const Pat *p, int mode, int frame, int pw) {
    HRgn o, i;
    hr_init(&o);
    hr_init(&i);
    hr_oval(&o, r);
    if (frame) {
        hr_oval(&i, mkrect(r.top + pw, r.left + pw, r.bottom - pw, r.right - pw));
        ctx_shape_frame(c, &o, &i, p, mode);
    } else {
        ctx_fill(c, &o, p, mode);
    }
    hr_free(&o);
    hr_free(&i);
}

void ctx_round_rect(DrawCtx *c, Rect r, int ow, int oh, const Pat *p, int mode, int frame, int pw) {
    HRgn o, i;
    hr_init(&o);
    hr_init(&i);
    hr_round_rect(&o, r, ow, oh);
    if (frame) {
        hr_round_rect(&i, mkrect(r.top + pw, r.left + pw, r.bottom - pw, r.right - pw), ow - 2 * pw, oh - 2 * pw);
        ctx_shape_frame(c, &o, &i, p, mode);
    } else {
        ctx_fill(c, &o, p, mode);
    }
    hr_free(&o);
    hr_free(&i);
}

/* ---- CopyBits ------------------------------------------------------------------------- */
void draw_bits_from_surface(DrawCtx *dst, const Surface *src, Rect sr, Rect dr, int mode, const HRgn *mask) {
    if (rect_empty(sr) || rect_empty(dr)) return;
    HRgn area;
    hr_init(&area);
    hr_from_rect(&area, dr);
    hr_op(&area, &area, &dst->clip, HR_SECT);
    if (mask) hr_op(&area, &area, mask, HR_SECT);
    int sw = sr.right - sr.left, sh = sr.bottom - sr.top, dw = dr.right - dr.left, dh = dr.bottom - dr.top;
    /* reading and writing the same surface (scrolling) needs a snapshot */
    uint32_t *snap = NULL;
    if (src->base == dst->s.base) {
        snap = (uint32_t *)malloc(sizeof(uint32_t) * sw * sh);
        for (int y = 0; y < sh; y++)
            for (int x = 0; x < sw; x++) {
                int sx = sr.left + x, sy = sr.top + y;
                snap[y * sw + x] = surf_inside(src, sx, sy) ? surf_get_raw(src, sx - src->bounds.left, sy - src->bounds.top) : 0;
            }
    }
    int m = mode & 0x7F;
    for (int y = area.top; y < area.bottom; y++) {
        const int16_t *xs;
        int n = hr_row(&area, y, &xs);
        int sy = sr.top + (y - dr.top) * sh / dh;
        for (int i = 0; i + 1 < n; i += 2) {
            for (int x = xs[i]; x < xs[i + 1]; x++) {
                int sx = sr.left + (x - dr.left) * sw / dw;
                uint32_t raw;
                if (snap) raw = snap[(sy - sr.top) * sw + (sx - sr.left)];
                else {
                    if (!surf_inside(src, sx, sy)) continue;
                    raw = surf_get_raw(src, sx - src->bounds.left, sy - src->bounds.top);
                }
                if (src->depth == 1) ctx_put_bit(dst, x, y, (int)raw, m == 64 ? 0 : m);
                else ctx_put_rgb(dst, x, y, raw_to_rgb(src, raw), m == 64 ? 0 : m);
            }
        }
    }
    free(snap);
    hr_free(&area);
}

void draw_mask_bits(DrawCtx *dst, const Surface *src, const Surface *mask, Rect sr, Rect mr, Rect dr) {
    int sw = sr.right - sr.left, sh = sr.bottom - sr.top, dw = dr.right - dr.left, dh = dr.bottom - dr.top;
    int mw = mr.right - mr.left, mh = mr.bottom - mr.top;
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0 || mw <= 0 || mh <= 0) return;
    HRgn area;
    hr_init(&area);
    hr_from_rect(&area, dr);
    hr_op(&area, &area, &dst->clip, HR_SECT);
    hr_sect_rect(&area, dst->s.bounds);

    uint32_t lut[256];
    int fast = dst->s.depth == 32 && sw == dw && sh == dh && src->depth <= 8;
    if (fast) {
        int n = 1 << src->depth;
        for (int i = 0; i < n; i++) lut[i] = src->depth == 1 ? (i ? dst->fg : dst->bk) : raw_to_rgb(src, i);
    }
    int fast4 = fast && src->depth == 4 && mask && mask->depth == 1 &&
                sr.left >= src->bounds.left && sr.right <= src->bounds.right &&
                sr.top >= src->bounds.top && sr.bottom <= src->bounds.bottom &&
                mask->bounds.left + sw <= mask->bounds.right && mask->bounds.top + sh <= mask->bounds.bottom &&
                mr.left == mask->bounds.left && mr.top == mask->bounds.top && mw == sw && mh == sh;

    for (int y = area.top; y < area.bottom; y++) {
        const int16_t *xs;
        int n = hr_row(&area, y, &xs);
        int sy = sr.top + (y - dr.top) * sh / dh;
        for (int i = 0; i + 1 < n; i += 2) {
            if (fast4) {
                int x0 = xs[i], x1 = xs[i + 1];
                int sx0 = sr.left + x0 - dr.left - src->bounds.left;
                int syrel = sy - src->bounds.top;
                int mx0 = x0 - dr.left;
                int myrel = sy - sr.top;
                if (syrel >= 0 && syrel < src->bounds.bottom - src->bounds.top && myrel >= 0 && myrel < mask->bounds.bottom - mask->bounds.top) {
                    uint8_t *srow = mem + px_addr(src, 0, syrel);
                    const uint8_t *mrow = mem + px_addr(mask, 0, myrel);
                    uint8_t *drow = mem + px_addr(&dst->s, x0 - dst->s.bounds.left, y - dst->s.bounds.top);
                    int sx = sx0, mx = mx0;
                    for (int x = x0; x < x1; x++, sx++, mx++) {
                        uint32_t mb = mrow[(uint32_t)mx >> 3];
                        if (!(mb & (0x80 >> (mx & 7)))) { drow += 4; continue; }
                        uint32_t sb = srow[(uint32_t)sx >> 1];
                        uint32_t rgb = lut[(sx & 1) ? (sb & 15) : (sb >> 4)];
                        drow[0] = (uint8_t)(rgb >> 24);
                        drow[1] = (uint8_t)(rgb >> 16);
                        drow[2] = (uint8_t)(rgb >> 8);
                        drow[3] = (uint8_t)rgb;
                        drow += 4;
                    }
                    continue;
                }
            }
            for (int x = xs[i]; x < xs[i + 1]; x++) {
                int sx = sr.left + (x - dr.left) * sw / dw;
                if (mask) {
                    int mx = mr.left + (sx - sr.left) * mw / sw;
                    int my = mr.top + (sy - sr.top) * mh / sh;
                    if (!surf_inside(mask, mx, my)) continue;
                    if (!surf_get_raw(mask, mx - mask->bounds.left, my - mask->bounds.top)) continue;
                }
                if (!surf_inside(src, sx, sy)) continue;
                if (fast) {
                    if (!surf_inside(&dst->s, x, y)) continue;
                    uint32_t raw = surf_get_raw(src, sx - src->bounds.left, sy - src->bounds.top);
                    int px = x - dst->s.bounds.left, py = y - dst->s.bounds.top;
                    PX_WR32(px_addr(&dst->s, px, py), lut[raw]);
                    continue;
                }
                uint32_t raw = surf_get_raw(src, sx - src->bounds.left, sy - src->bounds.top);
                if (src->depth == 1) ctx_put_bit(dst, x, y, (int)raw, 0);
                else ctx_put_rgb(dst, x, y, raw_to_rgb(src, raw), 0);
            }
        }
    }
    hr_free(&area);
}

/* ---- colour icons (cicn) ------------------------------------------------------------- */
/* CIcon: iconPMap(0,50) iconMask(50,14) iconBMap(64,14) iconData(78,4) iconMaskData(82..) */
static uint32_t make_cicn(const uint8_t *d, uint32_t len) {
    uint32_t h = mm_new_handle_from(d, len);
    uint32_t p = deref(h);
    int maskRB = RD16(p + 54), maskH = (int16_t)RD16(p + 60) - (int16_t)RD16(p + 56);
    int bmRB = RD16(p + 68), bmH = (int16_t)RD16(p + 74) - (int16_t)RD16(p + 70);
    uint32_t q = p + 82 + maskRB * maskH + bmRB * bmH;
    int ctSize = (int16_t)RD16(q + 6) + 1;
    uint32_t ctlen = 8 + ctSize * 8;
    uint32_t ct = mm_new_handle(ctlen);
    p = deref(h);
    memcpy(mem + deref(ct), mem + q, ctlen);
    q += ctlen;
    int pmRB = RD16(p + 4) & 0x3FFF;
    int pmH = (int16_t)RD16(p + 10) - (int16_t)RD16(p + 6);
    uint32_t pixlen = (uint32_t)(pmRB * pmH);
    uint32_t data = mm_new_handle(pixlen);
    p = deref(h);
    q = p + 82 + maskRB * maskH + bmRB * bmH + ctlen;
    if (q + pixlen <= p + mm_handle_size(h)) memcpy(mem + deref(data), mem + q, pixlen);
    WR32(p + 42, ct);
    WR32(p + 78, data);
    WR32(p + 50, p + 82);
    WR32(p + 64, p + 82 + maskRB * maskH);
    return h;
}


static int mac_rgn_as_rect(uint32_t rgnh, Rect *out) {
    uint32_t p = deref(rgnh);
    if (!p || RD16(p) != 10) return 0;
    *out = rd_rect(p + 2);
    return 1;
}

static int simple_port_clip(uint32_t port, Rect *out) {
    Rect vis, clip;
    if (!mac_rgn_as_rect(RD32(port + PORT_VIS), &vis) || !mac_rgn_as_rect(RD32(port + PORT_CLIP), &clip)) return 0;
    *out = rect_sect(rect_sect(port_rect(port), vis), clip);
    return 1;
}

static void plot_cicn_fast(Surface *dstsurf, const Surface *src, const Surface *mask, Rect sr, Rect dr, Rect clip) {
    Rect area = rect_sect(rect_sect(dr, clip), dstsurf->bounds);
    uint32_t lut[16];
    for (int i = 0; i < 16; i++) lut[i] = raw_to_rgb(src, i);
    for (int y = area.top; y < area.bottom; y++) {
        int sy = sr.top + y - dr.top;
        int syrel = sy - src->bounds.top;
        int myrel = sy - sr.top;
        const uint8_t *srow = mem + px_addr(src, 0, syrel);
        const uint8_t *mrow = mem + px_addr(mask, 0, myrel);
        int x0 = area.left, x1 = area.right;
        int sx0 = sr.left + x0 - dr.left - src->bounds.left;
        int mx0 = x0 - dr.left;
        uint8_t *drow = mem + px_addr(dstsurf, x0 - dstsurf->bounds.left, y - dstsurf->bounds.top);
        int sx = sx0, mx = mx0;
        for (int x = x0; x < x1; x++, sx++, mx++) {
            if (mrow[(uint32_t)mx >> 3] & (0x80 >> (mx & 7))) {
                uint32_t sb = srow[(uint32_t)sx >> 1];
                uint32_t rgb = lut[(sx & 1) ? (sb & 15) : (sb >> 4)];
                drow[0] = (uint8_t)(rgb >> 24);
                drow[1] = (uint8_t)(rgb >> 16);
                drow[2] = (uint8_t)(rgb >> 8);
                drow[3] = (uint8_t)rgb;
            }
            drow += 4;
        }
    }
}

void qd_plot_cicn(uint32_t h, Rect dst) {
    uint32_t p0 = deref(h);
    rt_lag("PlotCIcon depth=%d rb=%d", p0 ? RD16(p0 + 32) : -1, p0 ? RD16(p0 + 4) & 0x3FFF : -1);
    uint32_t p = p0;
    if (!p) return;
    Surface pix, mask;
    pix.base = deref(RD32(p + 78));
    pix.rowBytes = RD16(p + 4) & 0x3FFF;
    pix.bounds = rd_rect(p + 6);
    pix.depth = RD16(p + 32);
    pix.ctab = RD32(p + 42);
    mask.base = p + 82;
    mask.rowBytes = RD16(p + 54);
    mask.bounds = rd_rect(p + 56);
    mask.depth = 1;
    mask.ctab = 0;
    uint32_t port = qd_port();
    Rect clip;
    int sw = pix.bounds.right - pix.bounds.left, sh = pix.bounds.bottom - pix.bounds.top;
    Surface ds = port_surface(port);
    if (pix.depth == 4 && mask.depth == 1 && mask.rowBytes > 0 && ds.depth == 32 &&
        dst.right - dst.left == sw && dst.bottom - dst.top == sh &&
        simple_port_clip(port, &clip) &&
        mask.bounds.left + sw <= mask.bounds.right && mask.bounds.top + sh <= mask.bounds.bottom) {
        plot_cicn_fast(&ds, &pix, &mask, pix.bounds, dst, clip);
        wm_note_draw(port);
        rt_measure_draw();
        return;
    }
    DrawCtx c;
    ctx_from_port(&c, port);
    draw_mask_bits(&c, &pix, mask.rowBytes ? &mask : NULL, pix.bounds, mask.rowBytes ? mask.bounds : pix.bounds, dst);
    ctx_free(&c);
}

/* ---- pixel patterns (ppat) ------------------------------------------------------------- */
uint32_t qd_get_pixpat(int16_t id) {
    uint32_t len;
    const uint8_t *d = rsrc_raw(FOURCC('p', 'p', 'a', 't'), id, &len);
    if (!d) return 0;
    uint32_t tmp = mm_new_handle_from(d, len);
    uint32_t t = deref(tmp);
    uint32_t pmOff = RD32(t + 2), dataOff = RD32(t + 6);
    uint32_t pp = mm_new_handle(28);
    t = deref(tmp);
    memcpy(mem + deref(pp), mem + t, 28);
    uint32_t pm = mm_new_handle(50);
    t = deref(tmp);
    memcpy(mem + deref(pm), mem + t + pmOff, 50);
    uint32_t pmp = deref(pm);
    uint32_t ctOff = RD32(pmp + 42);
    int rb = RD16(pmp + 4) & 0x3FFF, hgt = (int16_t)RD16(pmp + 10) - (int16_t)RD16(pmp + 6);
    uint32_t datalen = (uint32_t)(rb * hgt);
    uint32_t data = mm_new_handle(datalen);
    t = deref(tmp);
    memcpy(mem + deref(data), mem + t + dataOff, datalen);
    uint32_t ctp = t + ctOff;
    int ctn = (int16_t)RD16(ctp + 6) + 1;
    uint32_t ct = mm_new_handle(8 + 8 * ctn);
    t = deref(tmp);
    memcpy(mem + deref(ct), mem + t + ctOff, 8 + 8 * ctn);
    WR32(deref(pm) + 42, ct);
    uint32_t ppp = deref(pp);
    WR32(ppp + 2, pm);
    WR32(ppp + 6, data);
    mm_dispose_handle(tmp);
    return pp;
}

static void dispose_pixpat(uint32_t pp) {
    uint32_t p = deref(pp);
    if (!p) return;
    uint32_t pm = RD32(p + 2), data = RD32(p + 6);
    if (pm && mm_is_handle(pm)) {
        uint32_t ct = RD32(deref(pm) + 42);
        if (ct && mm_is_handle(ct)) mm_dispose_handle(ct);
        mm_dispose_handle(pm);
    }
    if (data && mm_is_handle(data)) mm_dispose_handle(data);
    mm_dispose_handle(pp);
}

/* ---- pictures ---------------------------------------------------------------------------- */
static int unpack_bits(uint32_t *src, uint8_t *dst, int n) {
    int o = 0;
    while (o < n) {
        int8_t c = (int8_t)RD8((*src)++);
        if (c >= 0) {
            for (int i = 0; i <= c && o < n; i++) dst[o++] = (uint8_t)RD8((*src)++);
        } else if (c != -128) {
            uint8_t v = (uint8_t)RD8((*src)++);
            for (int i = 0; i < 1 - c && o < n; i++) dst[o++] = v;
        }
    }
    return o;
}

static int unpack_bits16(uint32_t *src, uint8_t *dst, int n) {
    int o = 0;
    while (o < n) {
        int8_t c = (int8_t)RD8((*src)++);
        if (c >= 0) {
            for (int i = 0; i <= c && o + 1 < n; i++) {
                dst[o++] = (uint8_t)RD8((*src)++);
                dst[o++] = (uint8_t)RD8((*src)++);
            }
        } else if (c != -128) {
            uint8_t hi = (uint8_t)RD8((*src)++);
            uint8_t lo = (uint8_t)RD8((*src)++);
            for (int i = 0; i < 1 - c && o + 1 < n; i++) {
                dst[o++] = hi;
                dst[o++] = lo;
            }
        }
    }
    return o;
}

static void pict_scale_mask(HRgn *out, const HRgn *mask, Rect dr, Rect mapped) {
    hr_free(out);
    int sw = dr.right - dr.left, sh = dr.bottom - dr.top;
    int dw = mapped.right - mapped.left, dh = mapped.bottom - mapped.top;
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) {
        hr_from_rect(out, mkrect(0, 0, 0, 0));
        return;
    }
    out->top = mapped.top;
    out->bottom = mapped.bottom;
    out->start = (int *)calloc((size_t)(mapped.bottom - mapped.top + 1), sizeof(int));
    out->xs = NULL;
    out->nxs = out->capxs = 0;
    for (int y = mapped.top; y < mapped.bottom; y++) {
        out->start[y - mapped.top] = out->nxs;
        int sy = dr.top + (y - mapped.top) * sh / dh;
        const int16_t *xs;
        int n = hr_row(mask, sy, &xs);
        if (!n) continue;
        int open = 0;
        for (int x = mapped.left; x < mapped.right; x++) {
            int sx = dr.left + (x - mapped.left) * sw / dw;
            int inside = 0;
            for (int i = 0; i + 1 < n; i += 2)
                if (sx >= xs[i] && sx < xs[i + 1]) { inside = 1; break; }
            if (inside && !open) {
                if (out->nxs == out->capxs) {
                    out->capxs = out->capxs ? out->capxs * 2 : 64;
                    out->xs = (int16_t *)realloc(out->xs, sizeof(int16_t) * out->capxs);
                }
                out->xs[out->nxs++] = (int16_t)x;
                open = 1;
            } else if (!inside && open) {
                if (out->nxs == out->capxs) {
                    out->capxs = out->capxs ? out->capxs * 2 : 64;
                    out->xs = (int16_t *)realloc(out->xs, sizeof(int16_t) * out->capxs);
                }
                out->xs[out->nxs++] = (int16_t)x;
                open = 0;
            }
        }
        if (open) {
            if (out->nxs == out->capxs) {
                out->capxs = out->capxs ? out->capxs * 2 : 64;
                out->xs = (int16_t *)realloc(out->xs, sizeof(int16_t) * out->capxs);
            }
            out->xs[out->nxs++] = (int16_t)mapped.right;
        }
    }
    out->start[mapped.bottom - mapped.top] = out->nxs;
}

static void pict_bits(DrawCtx *c, uint32_t *pp, int op, Rect picFrame, Rect dst) {
    uint32_t p = *pp;
    if (op == 0x9A || op == 0x9B) p += 4;
    int rb = RD16(p);
    int is_pm = (rb & 0x8000) != 0;
    rb &= 0x3FFF;
    Rect bounds = rd_rect(p + 2);
    int depth = 1, packType = 0, cmpCount = 1;
    uint32_t ctab = 0;
    if (is_pm) {
        packType = RD16(p + 12);
        depth = RD16(p + 28);
        cmpCount = RD16(p + 30);
        p += 46;
        if (op != 0x9A && op != 0x9B) {
            int n = (int16_t)RD16(p + 6) + 1;
            ctab = mm_new_handle(8 + 8 * n);
            memcpy(mem + deref(ctab), mem + p, 8 + 8 * n);
            p += 8 + 8 * n;
        }
    } else {
        p += 10;
    }
    Rect sr = rd_rect(p), dr = rd_rect(p + 8);
    int mode = RD16(p + 16);
    p += 18;
    HRgn mask;
    hr_init(&mask);
    int have_mask = op == 0x91 || op == 0x99 || op == 0x9B;
    if (have_mask) {
        int rgn_size = RD16(p);
        uint32_t tmp_rgn = mm_new_handle_from(mem + p, (uint32_t)rgn_size);
        hr_from_mac(&mask, tmp_rgn);
        mm_dispose_handle(tmp_rgn);
        p += rgn_size;
    }
    int h = bounds.bottom - bounds.top;
    int rowlen = rb;
    if (depth == 32 && packType == 4) rowlen = (bounds.right - bounds.left) * cmpCount;
    uint8_t *pix = (uint8_t *)calloc((size_t)rb * h + 16, 1);
    uint8_t *row = (uint8_t *)malloc((size_t)rowlen + 16);
    for (int y = 0; y < h; y++) {
        if (rb < 8 || op == 0x90 || op == 0x91) {
            for (int i = 0; i < rb; i++) pix[y * rb + i] = (uint8_t)RD8(p++);
            continue;
        }
        int bc = rb > 250 ? (int)RD16(p) : (int)RD8(p);
        p += rb > 250 ? 2 : 1;
        uint32_t q = p;
        if (packType == 4 && depth == 32) {
            unpack_bits(&q, row, rowlen);
            int w = bounds.right - bounds.left, off = cmpCount == 4 ? w : 0;
            for (int x = 0; x < w; x++) {
                uint32_t o = (uint32_t)(y * rb + x * 4);
                pix[o] = 0;
                pix[o + 1] = row[off + x];
                pix[o + 2] = row[off + w + x];
                pix[o + 3] = row[off + 2 * w + x];
            }
        } else if (packType == 3 && depth == 16) {
            unpack_bits16(&q, pix + y * rb, rb);
        } else {
            unpack_bits(&q, pix + y * rb, rb);
        }
        p += bc;
    }
    *pp = p;
    /* stage the pixels in emulated memory so the generic surface code can read them */
    uint32_t tmp = mm_new_handle((uint32_t)rb * h);
    memcpy(mem + deref(tmp), pix, (size_t)rb * h);
    Surface s = {deref(tmp), rb, depth, bounds, ctab};
    int pw = picFrame.right - picFrame.left, ph = picFrame.bottom - picFrame.top;
    int dw = dst.right - dst.left, dh = dst.bottom - dst.top;
    Rect mapped = dr;
    if (pw > 0 && ph > 0) {
        mapped.left = (int16_t)(dst.left + (dr.left - picFrame.left) * dw / pw);
        mapped.right = (int16_t)(dst.left + (dr.right - picFrame.left) * dw / pw);
        mapped.top = (int16_t)(dst.top + (dr.top - picFrame.top) * dh / ph);
        mapped.bottom = (int16_t)(dst.top + (dr.bottom - picFrame.top) * dh / ph);
    }
    HRgn scaled_mask;
    hr_init(&scaled_mask);
    if (have_mask) pict_scale_mask(&scaled_mask, &mask, dr, mapped);
    draw_bits_from_surface(c, &s, sr, mapped, mode & 7, have_mask ? &scaled_mask : NULL);
    hr_free(&scaled_mask);
    hr_free(&mask);
    mm_dispose_handle(tmp);
    if (ctab) mm_dispose_handle(ctab);
    free(pix);
    free(row);
}

static int pict_map_h(Rect frame, Rect dst, int h) {
    int fw = frame.right - frame.left, dw = dst.right - dst.left;
    if (fw <= 0) return dst.left;
    return dst.left + (h - frame.left) * dw / fw;
}
static int pict_map_v(Rect frame, Rect dst, int v) {
    int fh = frame.bottom - frame.top, dh = dst.bottom - dst.top;
    if (fh <= 0) return dst.top;
    return dst.top + (v - frame.top) * dh / fh;
}

void qd_draw_picture(uint32_t pich, Rect dst) {
    uint32_t base = deref(pich);
    if (!base) return;
    uint32_t size = mm_handle_size(pich);
    Rect frame = rd_rect(base + 2);
    uint32_t p = base + 10, end = base + size;
    DrawCtx c;
    ctx_from_port(&c, qd_port());
    int v1 = RD16(p) == 0x1101;
    int v2 = RD16(p) == 0x0011;
    if (!v1 && !v2) { rt_warn_once("pictv", "PICT has unknown version %04X", RD16(p)); ctx_free(&c); return; }
    if (v1) p += 2;
    Pat penpat = pat_solid_black();
    int penw = 1, penh = 1, penmode = 8;
    while (p < end) {
        int op;
        if (v1) {
            op = RD8(p++);
        } else {
            if ((p - base) & 1) p++;
            if (p + 2 > end) break;
            op = RD16(p); p += 2;
        }
        switch (op) {
        case 0x0000: break;
        case 0x0011: p += v1 ? 0 : 2; break;
        case 0x0C00: p += 24; break;
        case 0x001E: case 0x001D: break;
        case 0x0001: p += RD16(p); break;
        case 0x0002: p += 8; break;
        case 0x0003: p += 2; break;
        case 0x0004: p += 1; break;
        case 0x0005: p += 2; break;
        case 0x0006: p += 4; break;
        case 0x0007: penh = (int16_t)RD16(p); penw = (int16_t)RD16(p + 2); p += 4; break;
        case 0x0008: penmode = RD16(p); p += 2; break;
        case 0x0009: for (int i = 0; i < 8; i++) penpat.bits[i] = (uint8_t)RD8(p + i); p += 8; break;
        case 0x000A: p += 8; break;
        case 0x000B: p += 4; break;
        case 0x000C: p += 4; break;
        case 0x000D: p += 8; break;
        case 0x001A: c.fg = rgb_from_mac(p); p += 6; break;
        case 0x001B: c.bk = rgb_from_mac(p); p += 6; break;
        case 0x001C: p += 6; break;
        case 0x0020: {
            int v0 = (int16_t)RD16(p), h0 = (int16_t)RD16(p + 2);
            int v1p = (int16_t)RD16(p + 4), h1p = (int16_t)RD16(p + 6);
            p += 8;
            ctx_line(&c, pict_map_h(frame, dst, h0), pict_map_v(frame, dst, v0),
                     pict_map_h(frame, dst, h1p), pict_map_v(frame, dst, v1p),
                     penw, penh, &penpat, penmode);
            break;
        }
        case 0x0090: case 0x0091: case 0x0098: case 0x0099: case 0x009A: case 0x009B:
            pict_bits(&c, &p, op, frame, dst);
            break;
        case 0x00A0: p += 2; break;
        case 0x00A1: p += 2; p += 2 + RD16(p); break;
        case 0x00FF: ctx_free(&c); return;
        default:
            if (rt_trace_traps) rt_log("  unsupported PICT opcode %04X at offset %u", op, p - base - (v1 ? 1 : 2));
            rt_warn_once("pictop", "unsupported PICT opcode %04X", op);
            ctx_free(&c);
            return;
        }
    }
    ctx_free(&c);
}

/* ---- open region capture (OpenRgn / CloseRgn) --------------------------------------- */
static int rgn_open_flag;
static HRgn rgn_open_shape;
static Point rgn_open_pts[4096];
static int rgn_open_npts;
static int rgn_open_have_pt;

static void rgn_open_init(void) {
    hr_init(&rgn_open_shape);
    rgn_open_npts = 0;
    rgn_open_have_pt = 0;
}

static void rgn_open_add(HRgn *s) {
    if (hr_is_empty(&rgn_open_shape)) hr_copy(&rgn_open_shape, s);
    else {
        HRgn u;
        hr_init(&u);
        hr_op(&u, &rgn_open_shape, s, HR_UNION);
        hr_free(&rgn_open_shape);
        rgn_open_shape = u;
    }
}

static void hr_polygon(HRgn *r, const Point *pts, int n) {
    hr_free(r);
    if (n < 3) { r->top = r->bottom = 0; r->start = (int *)calloc(1, sizeof(int)); return; }
    int top = pts[0].v, bottom = pts[0].v;
    for (int i = 1; i < n; i++) {
        if (pts[i].v < top) top = pts[i].v;
        if (pts[i].v > bottom) bottom = pts[i].v;
    }
    r->top = top;
    r->bottom = bottom;
    r->start = (int *)calloc((size_t)(bottom - top + 1), sizeof(int));
    r->nxs = 0;
    r->xs = NULL;
    r->capxs = 0;
#define RGN_PUSH_X(xv) do { \
        if (r->nxs == r->capxs) { \
            r->capxs = r->capxs ? r->capxs * 2 : 64; \
            r->xs = (int16_t *)realloc(r->xs, sizeof(int16_t) * (size_t)r->capxs); \
        } \
        r->xs[r->nxs++] = (int16_t)(xv); \
    } while (0)
    for (int y = top; y < bottom; y++) {
        r->start[y - top] = r->nxs;
        double yc = y + 0.5;
        int xs[512];
        int nx = 0;
        for (int i = 0; i < n; i++) {
            Point a = pts[i], b = pts[(i + 1) % n];
            if ((a.v <= yc && b.v > yc) || (b.v <= yc && a.v > yc)) {
                double t = (yc - a.v) / (double)(b.v - a.v);
                int x = (int)(a.h + t * (b.h - a.h));
                if (nx < 512) xs[nx++] = x;
            }
        }
        for (int i = 0; i < nx; i++)
            for (int j = i + 1; j < nx; j++)
                if (xs[j] < xs[i]) { int t = xs[i]; xs[i] = xs[j]; xs[j] = t; }
        for (int i = 0; i + 1 < nx; i += 2) {
            if (xs[i + 1] > xs[i]) { RGN_PUSH_X(xs[i]); RGN_PUSH_X(xs[i + 1]); }
        }
    }
    r->start[bottom - top] = r->nxs;
#undef RGN_PUSH_X
}

static void rgn_open_flush_poly(void) {
    if (rgn_open_npts >= 3) {
        HRgn s;
        hr_init(&s);
        hr_polygon(&s, rgn_open_pts, rgn_open_npts);
        if (!hr_is_empty(&s)) rgn_open_add(&s);
        hr_free(&s);
    }
    rgn_open_npts = 0;
    rgn_open_have_pt = 0;
}

void qd_rgn_open(void) {
    if (!rgn_open_flag) {
        rgn_open_flag = 1;
        rgn_open_init();
    }
}

void qd_rgn_close(uint32_t dest) {
    rgn_open_flush_poly();
    if (dest) hr_to_mac(&rgn_open_shape, dest);
    hr_free(&rgn_open_shape);
    rgn_open_flag = 0;
}

int qd_rgn_is_open(void) { return rgn_open_flag; }

/* ---- trap helpers --------------------------------------------------------------------- */
static uint32_t cur_port_checked(void) {
    uint32_t p = qd_port();
    if (!p) rt_fatal("QuickDraw call with no current port");
    return p;
}

static void port_fill_shape(const HRgn *shape, int kind) {
    /* kind: 0 paint (pen pat/mode), 1 erase (bk pat), 2 invert, 3 fill (fill pat, copy) */
    uint32_t port = cur_port_checked();
    if ((int16_t)RD16(port + PORT_PNVIS) < 0 && kind == 0) return;
    DrawCtx c;
    ctx_from_port(&c, port);
    Pat p;
    int mode;
    switch (kind) {
    case 0: p = port_pen_pat(port); mode = RD16(port + PORT_PNMODE); break;
    case 1: p = port_bk_pat(port); mode = 8; break;
    case 2: p = pat_solid_black(); mode = 10; break;
    default: p = port_fill_pat(port); mode = 8; break;
    }
    ctx_fill(&c, shape, &p, mode);
    pat_free(&p);
    ctx_free(&c);
}

static void rect_shape(Rect r, int kind) {
    HRgn s;
    hr_init(&s);
    hr_from_rect(&s, r);
    port_fill_shape(&s, kind);
    hr_free(&s);
}

static void frame_rect_port(Rect r) {
    uint32_t port = cur_port_checked();
    if ((int16_t)RD16(port + PORT_PNVIS) < 0) return;
    int ph = (int16_t)RD16(port + PORT_PNSIZE), pw = (int16_t)RD16(port + PORT_PNSIZE + 2);
    HRgn a, b;
    hr_init(&a);
    hr_init(&b);
    hr_from_rect(&a, r);
    if (r.bottom - r.top > 2 * ph && r.right - r.left > 2 * pw)
        hr_from_rect(&b, mkrect(r.top + ph, r.left + pw, r.bottom - ph, r.right - pw));
    hr_op(&a, &a, &b, HR_DIFF);
    port_fill_shape(&a, 0);
    hr_free(&a);
    hr_free(&b);
}

/* ---- traps: ports and globals ------------------------------------------------------------ */
void t_InitGraf(uint32_t op) {
    (void)op;
    uint32_t g = pop_l();
    qd_init_screen();
    WR32(LAYOUT_A5, g);
    WR32(g, 0);
    static const uint8_t pats[5][8] = {
        {0, 0, 0, 0, 0, 0, 0, 0},
        {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
        {0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55},
        {0x88, 0x22, 0x88, 0x22, 0x88, 0x22, 0x88, 0x22},
        {0x77, 0xDD, 0x77, 0xDD, 0x77, 0xDD, 0x77, 0xDD}};
    for (int k = 0; k < 5; k++)
        for (int i = 0; i < 8; i++) WR8(g - 8 * (k + 1) + i, pats[k][i]);
    /* arrow cursor at g-108 (68 bytes) left zero except hotspot */
    WR32(g - 122, LAYOUT_SCREEN_BASE);
    WR16(g - 118, SCREEN_W * 4 & 0x3FFF);
    wr_rect(g - 116, mkrect(0, 0, SCREEN_H, SCREEN_W));
    WR32(g - 126, 1);
}

void t_OpenPort(uint32_t op) {
    (void)op;
    uint32_t p = pop_l();
    port_init(p, 0);
    qd_set_port(p);
}
void t_InitPort(uint32_t op) { (void)op; port_init(pop_l(), 0); }
void t_OpenCPort(uint32_t op) {
    (void)op;
    uint32_t p = pop_l();
    port_init(p, 1);
    qd_set_port(p);
}
void t_ClosePort(uint32_t op) {
    (void)op;
    uint32_t p = pop_l();
    rgn_dispose(RD32(p + PORT_VIS));
    rgn_dispose(RD32(p + PORT_CLIP));
}
void t_SetPort(uint32_t op) { (void)op; qd_set_port(pop_l()); }
void t_GetPort(uint32_t op) { (void)op; WR32(pop_l(), qd_port()); }

void t_LocalToGlobal(uint32_t op) {
    (void)op;
    uint32_t a = pop_l();
    Point o = port_origin(cur_port_checked());
    Point p = rd_pt(a);
    p.h = (int16_t)(p.h - o.h);
    p.v = (int16_t)(p.v - o.v);
    wr_pt(a, p);
}
void t_GlobalToLocal(uint32_t op) {
    (void)op;
    uint32_t a = pop_l();
    Point o = port_origin(cur_port_checked());
    Point p = rd_pt(a);
    p.h = (int16_t)(p.h + o.h);
    p.v = (int16_t)(p.v + o.v);
    wr_pt(a, p);
}

void t_SetOrigin(uint32_t op) {
    (void)op;
    int16_t v = pop_w(), h = pop_w();
    uint32_t port = cur_port_checked();
    Rect pr = port_rect(port);
    int dh = h - pr.left, dv = v - pr.top;
    wr_rect(port + PORT_RECT, rect_offset(pr, dh, dv));
    uint32_t bm = port_is_color(port) ? deref(RD32(port + CPORT_PIXMAP)) : port + 2;
    wr_rect(bm + 6, rect_offset(rd_rect(bm + 6), dh, dv));
    rgn_offset(RD32(port + PORT_VIS), dh, dv);
}

void t_ClipRect(uint32_t op) { (void)op; rgn_set_rect(RD32(cur_port_checked() + PORT_CLIP), rd_rect(pop_l())); }
void t_SetClip(uint32_t op) { (void)op; rgn_copy(pop_l(), RD32(cur_port_checked() + PORT_CLIP)); }
void t_GetClip(uint32_t op) { (void)op; rgn_copy(RD32(cur_port_checked() + PORT_CLIP), pop_l()); }

void t_ForeColor(uint32_t op) {
    (void)op;
    int32_t c = (int32_t)pop_l();
    uint32_t p = cur_port_checked();
    WR32(p + PORT_FGCOLOR, (uint32_t)c);
    port_set_rgb_fg(p, classic_color(c));
}
void t_BackColor(uint32_t op) {
    (void)op;
    int32_t c = (int32_t)pop_l();
    uint32_t p = cur_port_checked();
    WR32(p + PORT_BKCOLOR, (uint32_t)c);
    port_set_rgb_bk(p, classic_color(c));
}
void t_RGBForeColor(uint32_t op) {
    (void)op;
    uint32_t c = pop_l(), p = cur_port_checked();
    if (port_is_color(p)) memcpy(mem + p + CPORT_RGBFG, mem + c, 6);
}
void t_RGBBackColor(uint32_t op) {
    (void)op;
    uint32_t c = pop_l(), p = cur_port_checked();
    if (port_is_color(p)) memcpy(mem + p + CPORT_RGBBK, mem + c, 6);
}
void t_GetForeColor(uint32_t op) { (void)op; rgb_to_mac(port_fg(cur_port_checked()), pop_l()); }
void t_GetBackColor(uint32_t op) { (void)op; rgb_to_mac(port_bk(cur_port_checked()), pop_l()); }

/* pen */
void t_PenPat(uint32_t op) {
    (void)op;
    uint32_t pat = pop_l(), p = cur_port_checked();
    if (port_is_color(p)) set_pixpat_bw(RD32(p + CPORT_PNPIXPAT), pat);
    else for (int i = 0; i < 8; i++) WR8(p + PORT_PNPAT + i, RD8(pat + i));
}
void t_BackPat(uint32_t op) {
    (void)op;
    uint32_t pat = pop_l(), p = cur_port_checked();
    if (port_is_color(p)) set_pixpat_bw(RD32(p + CPORT_BKPIXPAT), pat);
    else for (int i = 0; i < 8; i++) WR8(p + PORT_BKPAT + i, RD8(pat + i));
}
void t_PenPixPat(uint32_t op) {
    (void)op;
    uint32_t pp = pop_l(), p = cur_port_checked();
    if (port_is_color(p)) WR32(p + CPORT_PNPIXPAT, pp);
}
void t_BackPixPat(uint32_t op) {
    (void)op;
    uint32_t pp = pop_l(), p = cur_port_checked();
    if (port_is_color(p)) WR32(p + CPORT_BKPIXPAT, pp);
    else {
        Pat x = pat_from_pixpat(pp);
        for (int i = 0; i < 8; i++) WR8(p + PORT_BKPAT + i, x.bits[i]);
        pat_free(&x);
    }
}
void t_PenMode(uint32_t op) { (void)op; WR16(cur_port_checked() + PORT_PNMODE, (uint16_t)pop_w()); }
void t_PenSize(uint32_t op) {
    (void)op;
    int16_t v = pop_w(), h = pop_w();
    uint32_t p = cur_port_checked();
    WR16(p + PORT_PNSIZE, (uint16_t)v);
    WR16(p + PORT_PNSIZE + 2, (uint16_t)h);
}
void t_PenNormal(uint32_t op) {
    (void)op;
    uint32_t p = cur_port_checked();
    WR32(p + PORT_PNSIZE, 0x00010001);
    WR16(p + PORT_PNMODE, 8);
    static const uint8_t black[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    if (port_is_color(p)) { uint32_t pp = RD32(p + CPORT_PNPIXPAT); if (deref(pp)) { WR16(deref(pp), 0); for (int i = 0; i < 8; i++) WR8(deref(pp) + 20 + i, 0xFF); } }
    else for (int i = 0; i < 8; i++) WR8(p + PORT_PNPAT + i, black[i]);
}
void t_HidePen(uint32_t op) { (void)op; uint32_t p = cur_port_checked(); WR16(p + PORT_PNVIS, RD16(p + PORT_PNVIS) - 1); }
void t_ShowPen(uint32_t op) { (void)op; uint32_t p = cur_port_checked(); WR16(p + PORT_PNVIS, RD16(p + PORT_PNVIS) + 1); }
void t_MoveTo(uint32_t op) {
    (void)op;
    int16_t v = pop_w(), h = pop_w();
    uint32_t p = cur_port_checked();
    WR16(p + PORT_PNLOC, (uint16_t)v);
    WR16(p + PORT_PNLOC + 2, (uint16_t)h);
    if (rgn_open_flag) {
        if (rgn_open_npts > 0) rgn_open_flush_poly();
        rgn_open_pts[0].h = h; rgn_open_pts[0].v = v;
        rgn_open_npts = 1; rgn_open_have_pt = 1;
    }
}
void t_Move(uint32_t op) {
    (void)op;
    int16_t v = pop_w(), h = pop_w();
    uint32_t p = cur_port_checked();
    WR16(p + PORT_PNLOC, RD16(p + PORT_PNLOC) + v);
    WR16(p + PORT_PNLOC + 2, RD16(p + PORT_PNLOC + 2) + h);
}
static void line_to(int h, int v) {
    uint32_t p = cur_port_checked();
    int v0 = (int16_t)RD16(p + PORT_PNLOC), h0 = (int16_t)RD16(p + PORT_PNLOC + 2);
    if (rgn_open_flag) {
        if (!rgn_open_have_pt) {
            rgn_open_pts[0].h = (int16_t)h0; rgn_open_pts[0].v = (int16_t)v0;
            rgn_open_npts = 1; rgn_open_have_pt = 1;
        }
        if (rgn_open_npts < 4096) {
            rgn_open_pts[rgn_open_npts].h = (int16_t)h;
            rgn_open_pts[rgn_open_npts].v = (int16_t)v;
            rgn_open_npts++;
        }
        WR16(p + PORT_PNLOC, (uint16_t)v);
        WR16(p + PORT_PNLOC + 2, (uint16_t)h);
        return;
    }
    if ((int16_t)RD16(p + PORT_PNVIS) >= 0) {
        DrawCtx c;
        ctx_from_port(&c, p);
        Pat pat = port_pen_pat(p);
        ctx_line(&c, h0, v0, h, v, (int16_t)RD16(p + PORT_PNSIZE + 2), (int16_t)RD16(p + PORT_PNSIZE), &pat, RD16(p + PORT_PNMODE));
        pat_free(&pat);
        ctx_free(&c);
    }
    WR16(p + PORT_PNLOC, (uint16_t)v);
    WR16(p + PORT_PNLOC + 2, (uint16_t)h);
}
void t_LineTo(uint32_t op) { (void)op; int16_t v = pop_w(), h = pop_w(); line_to(h, v); }
void t_Line(uint32_t op) {
    (void)op;
    int16_t dv = pop_w(), dh = pop_w();
    uint32_t p = cur_port_checked();
    line_to((int16_t)RD16(p + PORT_PNLOC + 2) + dh, (int16_t)RD16(p + PORT_PNLOC) + dv);
}
void t_GetPen(uint32_t op) { (void)op; uint32_t a = pop_l(); WR32(a, RD32(cur_port_checked() + PORT_PNLOC)); }
void t_GetPenState(uint32_t op) {
    (void)op;
    uint32_t a = pop_l(), p = cur_port_checked();
    WR32(a, RD32(p + PORT_PNLOC));
    WR32(a + 4, RD32(p + PORT_PNSIZE));
    WR16(a + 8, RD16(p + PORT_PNMODE));
    if (port_is_color(p)) { uint32_t pp = deref(RD32(p + CPORT_PNPIXPAT)); for (int i = 0; i < 8; i++) WR8(a + 10 + i, pp ? RD8(pp + 20 + i) : 0xFF); }
    else memcpy(mem + a + 10, mem + p + PORT_PNPAT, 8);
}
void t_SetPenState(uint32_t op) {
    (void)op;
    uint32_t a = pop_l(), p = cur_port_checked();
    WR32(p + PORT_PNLOC, RD32(a));
    WR32(p + PORT_PNSIZE, RD32(a + 4));
    WR16(p + PORT_PNMODE, RD16(a + 8));
    if (port_is_color(p)) set_pixpat_bw(RD32(p + CPORT_PNPIXPAT), a + 10);
    else memcpy(mem + p + PORT_PNPAT, mem + a + 10, 8);
}

/* rect maths */
void t_SetRect(uint32_t op) {
    (void)op;
    int16_t b = pop_w(), r = pop_w(), t = pop_w(), l = pop_w();
    wr_rect(pop_l(), mkrect(t, l, b, r));
}
void t_OffsetRect(uint32_t op) {
    (void)op;
    int16_t dv = pop_w(), dh = pop_w();
    uint32_t a = pop_l();
    wr_rect(a, rect_offset(rd_rect(a), dh, dv));
}
void t_InsetRect(uint32_t op) {
    (void)op;
    int16_t dv = pop_w(), dh = pop_w();
    uint32_t a = pop_l();
    Rect r = rd_rect(a);
    r = mkrect(r.top + dv, r.left + dh, r.bottom - dv, r.right - dh);
    if (rect_empty(r)) r = mkrect(0, 0, 0, 0);
    wr_rect(a, r);
}
void t_SectRect(uint32_t op) {
    (void)op;
    uint32_t d = pop_l(), b = pop_l(), a = pop_l();
    Rect r = rect_sect(rd_rect(a), rd_rect(b));
    wr_rect(d, r);
    ret_bool(!rect_empty(r));
}
void t_UnionRect(uint32_t op) {
    (void)op;
    uint32_t d = pop_l(), b = pop_l(), a = pop_l();
    Rect x = rd_rect(a), y = rd_rect(b);
    Rect r = mkrect(x.top < y.top ? x.top : y.top, x.left < y.left ? x.left : y.left,
                    x.bottom > y.bottom ? x.bottom : y.bottom, x.right > y.right ? x.right : y.right);
    wr_rect(d, r);
}
void t_PtInRect(uint32_t op) {
    (void)op;
    uint32_t r = pop_l();
    Point p = pt_from_l(pop_l());
    ret_bool(pt_in_rect(p, rd_rect(r)));
}
void t_EqualRect(uint32_t op) {
    (void)op;
    uint32_t b = pop_l(), a = pop_l();
    ret_bool(!memcmp(mem + a, mem + b, 8));
}
void t_EmptyRect(uint32_t op) { (void)op; ret_bool(rect_empty(rd_rect(pop_l()))); }
void t_Pt2Rect(uint32_t op) {
    (void)op;
    uint32_t d = pop_l();
    Point b = pt_from_l(pop_l()), a = pt_from_l(pop_l());
    wr_rect(d, mkrect(a.v < b.v ? a.v : b.v, a.h < b.h ? a.h : b.h, a.v > b.v ? a.v : b.v, a.h > b.h ? a.h : b.h));
}
void t_SetPt(uint32_t op) {
    (void)op;
    int16_t v = pop_w(), h = pop_w();
    uint32_t a = pop_l();
    WR16(a, (uint16_t)v);
    WR16(a + 2, (uint16_t)h);
}
void t_EqualPt(uint32_t op) { (void)op; uint32_t b = pop_l(), a = pop_l(); ret_bool(a == b); }
void t_AddPt(uint32_t op) {
    (void)op;
    uint32_t d = pop_l();
    Point s = pt_from_l(pop_l()), p = rd_pt(d);
    p.h = (int16_t)(p.h + s.h);
    p.v = (int16_t)(p.v + s.v);
    wr_pt(d, p);
}
void t_SubPt(uint32_t op) {
    (void)op;
    uint32_t d = pop_l();
    Point s = pt_from_l(pop_l()), p = rd_pt(d);
    p.h = (int16_t)(p.h - s.h);
    p.v = (int16_t)(p.v - s.v);
    wr_pt(d, p);
}

/* shapes */
void t_FrameRect(uint32_t op) {
    (void)op;
    Rect r = rd_rect(pop_l());
    if (rgn_open_flag) {
        HRgn s; hr_init(&s); hr_from_rect(&s, r); rgn_open_add(&s); hr_free(&s);
        return;
    }
    frame_rect_port(r);
}
void t_PaintRect(uint32_t op) { (void)op; rect_shape(rd_rect(pop_l()), 0); }
void t_EraseRect(uint32_t op) { (void)op; rect_shape(rd_rect(pop_l()), 1); }
void t_InvertRect(uint32_t op) { (void)op; rect_shape(rd_rect(pop_l()), 2); }
void t_FillRect(uint32_t op) {
    (void)op;
    uint32_t pat = pop_l();
    Rect r = rd_rect(pop_l());
    uint32_t port = cur_port_checked();
    DrawCtx c;
    ctx_from_port(&c, port);
    Pat p = pat_from_bits(pat);
    ctx_fill_rect(&c, r, &p, 8);
    ctx_free(&c);
}
void t_FillCRect(uint32_t op) {
    (void)op;
    uint32_t pp = pop_l();
    Rect r = rd_rect(pop_l());
    DrawCtx c;
    ctx_from_port(&c, cur_port_checked());
    Pat p = pat_from_pixpat(pp);
    ctx_fill_rect(&c, r, &p, 8);
    pat_free(&p);
    ctx_free(&c);
}
static void oval_shape(Rect r, int kind) {
    HRgn s;
    hr_init(&s);
    hr_oval(&s, r);
    port_fill_shape(&s, kind);
    hr_free(&s);
}
void t_FrameOval(uint32_t op) {
    (void)op;
    Rect r = rd_rect(pop_l());
    if (rgn_open_flag) {
        HRgn s; hr_init(&s); hr_oval(&s, r); rgn_open_add(&s); hr_free(&s);
        return;
    }
    uint32_t p = cur_port_checked();
    int pw = (int16_t)RD16(p + PORT_PNSIZE + 2);
    HRgn o, i;
    hr_init(&o);
    hr_init(&i);
    hr_oval(&o, r);
    hr_oval(&i, mkrect(r.top + pw, r.left + pw, r.bottom - pw, r.right - pw));
    hr_op(&o, &o, &i, HR_DIFF);
    port_fill_shape(&o, 0);
    hr_free(&o);
    hr_free(&i);
}
void t_PaintOval(uint32_t op) { (void)op; oval_shape(rd_rect(pop_l()), 0); }
void t_EraseOval(uint32_t op) { (void)op; oval_shape(rd_rect(pop_l()), 1); }
void t_InvertOval(uint32_t op) { (void)op; oval_shape(rd_rect(pop_l()), 2); }
static void rrect_shape(int kind) {
    int16_t oh = pop_w(), ow = pop_w();
    Rect r = rd_rect(pop_l());
    if (rgn_open_flag && kind == 4) {
        HRgn s; hr_init(&s); hr_round_rect(&s, r, ow, oh); rgn_open_add(&s); hr_free(&s);
        return;
    }
    HRgn s;
    hr_init(&s);
    if (kind == 4) {
        uint32_t p = cur_port_checked();
        int pw = (int16_t)RD16(p + PORT_PNSIZE + 2);
        HRgn i;
        hr_init(&i);
        hr_round_rect(&s, r, ow, oh);
        hr_round_rect(&i, mkrect(r.top + pw, r.left + pw, r.bottom - pw, r.right - pw), ow - 2 * pw, oh - 2 * pw);
        hr_op(&s, &s, &i, HR_DIFF);
        hr_free(&i);
        kind = 0;
    } else {
        hr_round_rect(&s, r, ow, oh);
    }
    port_fill_shape(&s, kind);
    hr_free(&s);
}
void t_FrameRoundRect(uint32_t op) { (void)op; rrect_shape(4); }
void t_PaintRoundRect(uint32_t op) { (void)op; rrect_shape(0); }
void t_EraseRoundRect(uint32_t op) { (void)op; rrect_shape(1); }
void t_InvertRoundRect(uint32_t op) { (void)op; rrect_shape(2); }
static void rgn_shape(int kind) {
    uint32_t h = pop_l();
    HRgn s;
    hr_init(&s);
    hr_from_mac(&s, h);
    port_fill_shape(&s, kind);
    hr_free(&s);
}
void t_PaintRgn(uint32_t op) { (void)op; rgn_shape(0); }
void t_EraseRgn(uint32_t op) { (void)op; rgn_shape(1); }
void t_InvertRgn(uint32_t op) { (void)op; rgn_shape(2); }
void t_FillRgn(uint32_t op) {
    (void)op;
    uint32_t pat = pop_l(), h = pop_l();
    HRgn s;
    hr_init(&s);
    hr_from_mac(&s, h);
    DrawCtx c;
    ctx_from_port(&c, cur_port_checked());
    Pat p = pat_from_bits(pat);
    ctx_fill(&c, &s, &p, 8);
    ctx_free(&c);
    hr_free(&s);
}
void t_FrameRgn(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    HRgn s, i;
    hr_init(&s);
    hr_init(&i);
    hr_from_mac(&s, h);
    hr_copy(&i, &s);
    /* inner = s shrunk by 1 pixel: intersection of 4 one-pixel shifts */
    HRgn t;
    hr_init(&t);
    int d[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    for (int k = 0; k < 4; k++) {
        hr_copy(&t, &s);
        hr_offset(&t, d[k][0], d[k][1]);
        hr_op(&i, &i, &t, HR_SECT);
    }
    hr_op(&s, &s, &i, HR_DIFF);
    port_fill_shape(&s, 0);
    hr_free(&s);
    hr_free(&i);
    hr_free(&t);
}

/* regions */
void t_NewRgn(uint32_t op) { (void)op; ret_l(rgn_new()); }
void t_DisposeRgn(uint32_t op) { (void)op; rgn_dispose(pop_l()); }
void t_CopyRgn(uint32_t op) { (void)op; uint32_t d = pop_l(), s = pop_l(); rgn_copy(s, d); }
void t_SetEmptyRgn(uint32_t op) { (void)op; rgn_set_rect(pop_l(), mkrect(0, 0, 0, 0)); }
void t_SetRectRgn(uint32_t op) {
    (void)op;
    int16_t b = pop_w(), r = pop_w(), t = pop_w(), l = pop_w();
    rgn_set_rect(pop_l(), mkrect(t, l, b, r));
}
void t_RectRgn(uint32_t op) { (void)op; uint32_t r = pop_l(), h = pop_l(); rgn_set_rect(h, rd_rect(r)); }
void t_OffsetRgn(uint32_t op) { (void)op; int16_t dv = pop_w(), dh = pop_w(); rgn_offset(pop_l(), dh, dv); }
void t_InsetRgn(uint32_t op) {
    (void)op;
    int16_t dv = pop_w(), dh = pop_w();
    uint32_t h = pop_l();
    Rect b = rgn_bbox(h);
    rgn_set_rect(h, mkrect(b.top + dv, b.left + dh, b.bottom - dv, b.right - dh));
}
void t_EmptyRgn(uint32_t op) { (void)op; ret_bool(rgn_is_empty(pop_l())); }
void t_SectRgn(uint32_t op) { (void)op; uint32_t d = pop_l(), b = pop_l(), a = pop_l(); rgn_op(a, b, d, HR_SECT); }
void t_UnionRgn(uint32_t op) { (void)op; uint32_t d = pop_l(), b = pop_l(), a = pop_l(); rgn_op(a, b, d, HR_UNION); }
void t_DiffRgn(uint32_t op) { (void)op; uint32_t d = pop_l(), b = pop_l(), a = pop_l(); rgn_op(a, b, d, HR_DIFF); }
void t_XorRgn(uint32_t op) { (void)op; uint32_t d = pop_l(), b = pop_l(), a = pop_l(); rgn_op(a, b, d, HR_XOR); }
void t_PtInRgn(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    Point p = pt_from_l(pop_l());
    ret_bool(rgn_pt_in(h, p));
}
void t_RectInRgn(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    Rect r = rd_rect(pop_l());
    HRgn a, b;
    hr_init(&a);
    hr_init(&b);
    hr_from_mac(&a, h);
    hr_from_rect(&b, r);
    hr_op(&a, &a, &b, HR_SECT);
    ret_bool(!hr_is_empty(&a));
    hr_free(&a);
    hr_free(&b);
}
void t_EqualRgn(uint32_t op) {
    (void)op;
    uint32_t b = pop_l(), a = pop_l();
    HRgn x, y;
    hr_init(&x);
    hr_init(&y);
    hr_from_mac(&x, a);
    hr_from_mac(&y, b);
    hr_op(&x, &x, &y, HR_XOR);
    ret_bool(hr_is_empty(&x));
    hr_free(&x);
    hr_free(&y);
}

/* bits */
void t_CopyBits(uint32_t op) {
    (void)op;
    uint32_t maskRgn = pop_l();
    int16_t mode = pop_w();
    uint32_t dstR = pop_l(), srcR = pop_l(), dstBits = pop_l(), srcBits = pop_l();
    Surface src = surface_from_bits(srcBits);
    uint32_t port = cur_port_checked();
    DrawCtx c;
    ctx_from_port(&c, port);
    Surface dst = surface_from_bits(dstBits);
    Surface ps = c.s;
    if (dst.base != ps.base || dst.rowBytes != ps.rowBytes) {
        /* drawing into a bitmap that is not the current port's: clip only to its bounds */
        hr_free(&c.clip);
        hr_from_rect(&c.clip, dst.bounds);
        c.s = dst;
    }
    HRgn mask;
    hr_init(&mask);
    if (maskRgn) hr_from_mac(&mask, maskRgn);
    draw_bits_from_surface(&c, &src, rd_rect(srcR), rd_rect(dstR), mode, maskRgn ? &mask : NULL);
    hr_free(&mask);
    ctx_free(&c);
}

void t_CopyMask(uint32_t op) {
    (void)op;
    uint32_t dstR = pop_l(), maskR = pop_l(), srcR = pop_l(), dstBits = pop_l(), maskBits = pop_l(), srcBits = pop_l();
    Surface src = surface_from_bits(srcBits), mask = surface_from_bits(maskBits);
    Rect sr = rd_rect(srcR), mr = rd_rect(maskR), dr = rd_rect(dstR);
    uint32_t port = cur_port_checked();
    DrawCtx c;
    ctx_from_port(&c, port);
    Surface dst = surface_from_bits(dstBits);
    Surface ps = c.s;
    if (dst.base != ps.base || dst.rowBytes != ps.rowBytes) {
        hr_free(&c.clip);
        hr_from_rect(&c.clip, dst.bounds);
        c.s = dst;
    }
    draw_mask_bits(&c, &src, &mask, sr, mr, dr);
    ctx_free(&c);
}

void t_ScrollRect(uint32_t op) {
    (void)op;
    uint32_t updRgn = pop_l();
    int16_t dv = pop_w(), dh = pop_w();
    Rect r = rd_rect(pop_l());
    uint32_t port = cur_port_checked();
    DrawCtx c;
    ctx_from_port(&c, port);
    hr_sect_rect(&c.clip, r);
    Surface s = c.s;
    draw_bits_from_surface(&c, &s, r, rect_offset(r, dh, dv), 0, NULL);
    /* exposed area */
    HRgn a, b;
    hr_init(&a);
    hr_init(&b);
    hr_from_rect(&a, r);
    hr_from_rect(&b, rect_sect(r, rect_offset(r, dh, dv)));
    hr_op(&a, &a, &b, HR_DIFF);
    Pat bk = port_bk_pat(port);
    ctx_fill(&c, &a, &bk, 8);
    pat_free(&bk);
    if (updRgn) hr_to_mac(&a, updRgn);
    hr_free(&a);
    hr_free(&b);
    ctx_free(&c);
}

void t_GetPixel(uint32_t op) {
    (void)op;
    int16_t v = pop_w(), h = pop_w();
    uint32_t port = cur_port_checked();
    Surface s = port_surface(port);
    int bit = 0;
    if (surf_inside(&s, h, v)) {
        uint32_t rgb = surf_get_rgb(&s, h - s.bounds.left, v - s.bounds.top);
        bit = rgb != 0xFFFFFF;
    }
    ret_bool(bit);
}

/* pictures and icons */
void t_GetPicture(uint32_t op) { (void)op; int16_t id = pop_w(); ret_l(rsrc_get(FOURCC('P', 'I', 'C', 'T'), id)); }
void t_DrawPicture(uint32_t op) {
    (void)op;
    Rect r = rd_rect(pop_l());
    qd_draw_picture(pop_l(), r);
}
void t_KillPicture(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    if (!rsrc_info_by_handle(h, NULL, NULL)) mm_dispose_handle(h);
}
uint32_t qd_get_cicn(int16_t id) {
    uint32_t len;
    const uint8_t *d = rsrc_raw(FOURCC('c', 'i', 'c', 'n'), id, &len);
    return d ? make_cicn(d, len) : 0;
}

void t_GetCIcon(uint32_t op) {
    (void)op;
    int16_t id = pop_w();
    uint32_t len;
    const uint8_t *d = rsrc_raw(FOURCC('c', 'i', 'c', 'n'), id, &len);
    ret_l(d ? make_cicn(d, len) : 0);
}
void t_PlotCIcon(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    Rect r = rd_rect(pop_l());
    qd_plot_cicn(h, r);
}
void t_DisposeCIcon(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    uint32_t p = deref(h);
    if (p) {
        if (RD32(p + 78)) mm_dispose_handle(RD32(p + 78));
        if (RD32(p + 42)) mm_dispose_handle(RD32(p + 42));
    }
    mm_dispose_handle(h);
}
void t_PlotIcon(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    Rect r = rd_rect(pop_l());
    uint32_t p = deref(h);
    if (!p) return;
    Surface s = {p, 4, 1, mkrect(0, 0, 32, 32), 0};
    DrawCtx c;
    ctx_from_port(&c, cur_port_checked());
    draw_bits_from_surface(&c, &s, s.bounds, r, 0, NULL);
    ctx_free(&c);
}
void t_GetIcon(uint32_t op) { (void)op; int16_t id = pop_w(); ret_l(rsrc_get(FOURCC('I', 'C', 'O', 'N'), id)); }
void t_GetPixPat(uint32_t op) { (void)op; int16_t id = pop_w(); ret_l(qd_get_pixpat(id)); }
void t_DisposePixPat(uint32_t op) { (void)op; dispose_pixpat(pop_l()); }
void t_NewPixPat(uint32_t op) {
    (void)op;
    static const uint8_t black[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    ret_l(new_pixpat_bw(black));
}
void t_GetPattern(uint32_t op) { (void)op; int16_t id = pop_w(); ret_l(rsrc_get(FOURCC('P', 'A', 'T', ' '), id)); }

/* devices */
void t_GetMainDevice(uint32_t op) { (void)op; qd_init_screen(); ret_l(g_main_gdevice_h); }
void t_GetGDevice(uint32_t op) { (void)op; qd_init_screen(); ret_l(g_cur_gdevice_h); }
void t_SetGDevice(uint32_t op) { (void)op; g_cur_gdevice_h = pop_l(); WR32(LM_TheGDevice, g_cur_gdevice_h); }
void t_GetDeviceList(uint32_t op) { (void)op; qd_init_screen(); ret_l(g_main_gdevice_h); }
void t_GetNextDevice(uint32_t op) { (void)op; pop_l(); ret_l(0); }
void t_GetMaxDevice(uint32_t op) { (void)op; pop_l(); qd_init_screen(); ret_l(g_main_gdevice_h); }
void t_GetCTable(uint32_t op) { (void)op; int16_t id = pop_w(); ret_l(make_ctab(id >= 8 ? 8 : id >= 4 ? 4 : id >= 2 ? 2 : 1)); }
void t_DisposeCTable(uint32_t op) { (void)op; mm_dispose_handle(pop_l()); }

/* ---- offscreen GWorlds (QDExtensions) --------------------------------------------------- */
static void gworld_new(void) {
    /* NewGWorld(VAR offscreenGWorld; pixelDepth; boundsRect; cTable; aGDevice; flags): QDErr */
    uint32_t flags = pop_l(), gdh = pop_l(), ctab = pop_l(), bounds = pop_l();
    int16_t depth = pop_w();
    uint32_t out = pop_l();
    (void)flags;
    (void)gdh;
    if (depth == 0) depth = 32;
    Rect r = rd_rect(bounds);
    int w = r.right - r.left, h = r.bottom - r.top;
    int rb = ((w * depth + 31) / 32) * 4;
    uint32_t pixels = mm_new_ptr((uint32_t)(rb * h + 4));
    if (!pixels) { ret_w((uint16_t)memFullErr); return; }
    uint32_t port = mm_new_ptr(PORT_SIZE + 8);
    port_init(port, 1);
    uint32_t pm = deref(RD32(port + CPORT_PIXMAP));
    uint32_t ct = ctab;
    if (!ct && depth <= 8) ct = make_ctab(depth);
    if (depth > 8) { ct = mm_new_handle(8); WR16(deref(ct) + 6, 0xFFFF); }
    write_pixmap(pm, pixels, rb, r, depth, ct);
    wr_rect(port + PORT_RECT, r);
    rgn_set_rect(RD32(port + PORT_VIS), r);
    WR32(port + PORT_SIZE, g_main_gdevice_h);
    /* erase to white */
    Surface s = port_surface(port);
    uint32_t white = rgb_to_raw(&s, 0xFFFFFF);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) surf_put_raw(&s, x, y, white);
    WR32(out, port);
    ret_w(0);
}

void t_QDExtensions(uint32_t op) {
    (void)op;
    int sel = D(0) & 0xFFFF;
    switch (sel) {
    case 0: gworld_new(); break;
    case 1: pop_l(); ret_bool(1); break;                       /* LockPixels */
    case 2: pop_l(); break;                                    /* UnlockPixels */
    case 4: {                                                  /* DisposeGWorld */
        uint32_t port = pop_l();
        if (port) {
            uint32_t pm = deref(RD32(port + CPORT_PIXMAP));
            if (pm) mm_dispose_ptr(RD32(pm));
            rgn_dispose(RD32(port + PORT_VIS));
            rgn_dispose(RD32(port + PORT_CLIP));
            mm_dispose_ptr(port);
        }
        break;
    }
    case 5: {                                                  /* GetGWorld(VAR port; VAR gdh) */
        uint32_t gdh = pop_l(), port = pop_l();
        WR32(port, qd_port());
        WR32(gdh, g_cur_gdevice_h);
        break;
    }
    case 6: {                                                  /* SetGWorld(port, gdh) */
        uint32_t gdh = pop_l(), port = pop_l();
        qd_set_port(port);
        if (gdh) g_cur_gdevice_h = gdh;
        break;
    }
    case 0x0D: { uint32_t port = pop_l(); ret_l(port ? RD32(port + PORT_SIZE) : 0); break; } /* GetGWorldDevice */
    case 0x16: { uint32_t port = pop_l(); ret_l(RD32(port + CPORT_PIXMAP)); break; }        /* GetGWorldPixMap */
    case 0x0E: { uint32_t pm = pop_l(); ret_l(RD32(deref(pm))); break; }                    /* GetPixBaseAddr */
    case 0x0B: pop_l(); ret_l(0); break;                       /* GetPixelsState */
    case 0x0C: pop_l(); pop_l(); break;                        /* SetPixelsState */
    default: rt_fatal("unsupported QDExtensions selector %X", D(0));
    }
}

void t_Random(uint32_t op) {
    (void)op;
    uint32_t g = qd_globals();
    uint32_t seed = g ? RD32(g - 126) : RD32(LM_RndSeed);
    if (!seed) seed = 1;
    uint64_t next = ((uint64_t)seed * 16807u) % 0x7FFFFFFFu;
    if (g) WR32(g - 126, (uint32_t)next);
    uint16_t r = (uint16_t)next;
    if (r == 0x8000) r = 0;
    ret_w(r);
}

void t_SetStdProcs(uint32_t op) { (void)op; uint32_t p = pop_l(); memset(mem + p, 0, 52); }
void t_StuffHex(uint32_t op) {
    (void)op;
    uint32_t s = pop_l(), d = pop_l();
    int n = RD8(s);
    for (int i = 0; i + 1 < n; i += 2) {
        char hx[3] = {(char)RD8(s + 1 + i), (char)RD8(s + 2 + i), 0};
        WR8(d + i / 2, (uint32_t)strtol(hx, NULL, 16));
    }
}

void qd_register(void) {
    TB(0xA86E, t_InitGraf);
    TB(0xA86F, t_OpenPort);
    TB(0xA86D, t_InitPort);
    TB(0xAA00, t_OpenCPort);
    TB(0xA87D, t_ClosePort);
    TB(0xA873, t_SetPort);
    TB(0xA874, t_GetPort);
    TB(0xA870, t_LocalToGlobal);
    TB(0xA871, t_GlobalToLocal);
    TB(0xA878, t_SetOrigin);
    TB(0xA87B, t_ClipRect);
    TB(0xA879, t_SetClip);
    TB(0xA87A, t_GetClip);
    TB(0xA862, t_ForeColor);
    TB(0xA863, t_BackColor);
    TB(0xAA14, t_RGBForeColor);
    TB(0xAA15, t_RGBBackColor);
    TB(0xAA19, t_GetForeColor);
    TB(0xAA1A, t_GetBackColor);
    TB(0xA89D, t_PenPat);
    TB(0xA87C, t_BackPat);
    TB(0xAA0A, t_PenPixPat);
    TB(0xAA0B, t_BackPixPat);
    TB(0xA89C, t_PenMode);
    TB(0xA89B, t_PenSize);
    TB(0xA89E, t_PenNormal);
    TB(0xA896, t_HidePen);
    TB(0xA897, t_ShowPen);
    TB(0xA893, t_MoveTo);
    TB(0xA894, t_Move);
    TB(0xA891, t_LineTo);
    TB(0xA892, t_Line);
    TB(0xA89A, t_GetPen);
    TB(0xA898, t_GetPenState);
    TB(0xA899, t_SetPenState);
    TB(0xA8A7, t_SetRect);
    TB(0xA8A8, t_OffsetRect);
    TB(0xA8A9, t_InsetRect);
    TB(0xA8AA, t_SectRect);
    TB(0xA8AB, t_UnionRect);
    TB(0xA8AD, t_PtInRect);
    TB(0xA8A6, t_EqualRect);
    TB(0xA8AE, t_EmptyRect);
    TB(0xA8AC, t_Pt2Rect);
    TB(0xA880, t_SetPt);
    TB(0xA881, t_EqualPt);
    TB(0xA87E, t_AddPt);
    TB(0xA87F, t_SubPt);
    TB(0xA8A1, t_FrameRect);
    TB(0xA8A2, t_PaintRect);
    TB(0xA8A3, t_EraseRect);
    TB(0xA8A4, t_InvertRect);
    TB(0xA8A5, t_FillRect);
    TB(0xAA0E, t_FillCRect);
    TB(0xA8B7, t_FrameOval);
    TB(0xA8B8, t_PaintOval);
    TB(0xA8B9, t_EraseOval);
    TB(0xA8BA, t_InvertOval);
    TB(0xA8B0, t_FrameRoundRect);
    TB(0xA8B1, t_PaintRoundRect);
    TB(0xA8B2, t_EraseRoundRect);
    TB(0xA8B3, t_InvertRoundRect);
    TB(0xA8D2, t_FrameRgn);
    TB(0xA8D3, t_PaintRgn);
    TB(0xA8D4, t_EraseRgn);
    TB(0xA8D5, t_InvertRgn);
    TB(0xA8D6, t_FillRgn);
    TB(0xA8D8, t_NewRgn);
    TB(0xA8D9, t_DisposeRgn);
    TB(0xA8DC, t_CopyRgn);
    TB(0xA8DD, t_SetEmptyRgn);
    TB(0xA8DE, t_SetRectRgn);
    TB(0xA8DF, t_RectRgn);
    TB(0xA8E0, t_OffsetRgn);
    TB(0xA8E1, t_InsetRgn);
    TB(0xA8E2, t_EmptyRgn);
    TB(0xA8E4, t_SectRgn);
    TB(0xA8E5, t_UnionRgn);
    TB(0xA8E6, t_DiffRgn);
    TB(0xA8E7, t_XorRgn);
    TB(0xA8E8, t_PtInRgn);
    TB(0xA8E9, t_RectInRgn);
    TB(0xA8E3, t_EqualRgn);
    TB(0xA8EC, t_CopyBits);
    TB(0xA817, t_CopyMask);
    TB(0xA8EF, t_ScrollRect);
    TB(0xA865, t_GetPixel);
    TB(0xA9BC, t_GetPicture);
    TB(0xA8F6, t_DrawPicture);
    TB(0xA8F5, t_KillPicture);
    TB(0xAA1E, t_GetCIcon);
    TB(0xAA1F, t_PlotCIcon);
    TB(0xAA25, t_DisposeCIcon);
    TB(0xA94B, t_PlotIcon);
    TB(0xA9BB, t_GetIcon);
    TB(0xAA0C, t_GetPixPat);
    TB(0xAA08, t_DisposePixPat);
    TB(0xAA07, t_NewPixPat);
    TB(0xA9B8, t_GetPattern);
    TB(0xAA2A, t_GetMainDevice);
    TB(0xAA32, t_GetGDevice);
    TB(0xAA31, t_SetGDevice);
    TB(0xAA29, t_GetDeviceList);
    TB(0xAA2B, t_GetNextDevice);
    TB(0xAA27, t_GetMaxDevice);
    TB(0xAA18, t_GetCTable);
    TB(0xAA24, t_DisposeCTable);
    TB(0xAB1D, t_QDExtensions);
    TB(0xA861, t_Random);
    TB(0xA8EA, t_SetStdProcs);
    TB(0xA866, t_StuffHex);
}
