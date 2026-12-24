/* QuickDraw / Color QuickDraw reimplementation drawing into emulated memory. */
#include <math.h>
#include "qd.h"
#include "pixels.h"
#include "palette.h"

static uint32_t g_screen_pixmap_h;   /* PixMapHandle for the main screen */
static uint32_t g_main_gdevice_h;    /* GDHandle */
static uint32_t g_cur_gdevice_h;
static uint32_t g_device_ctab_h;      /* the main display's CTabHandle */
static uint32_t g_default_ctab[9];   /* CTabHandle per depth */
static int g_next_gd_id = 1;
static uint32_t make_empty_ctab(void);
static uint32_t make_ctab(int depth);
static int ctab_index(uint32_t ctab, int depth, uint32_t rgb);

/* Bit 7 of HiliteMode (hiliteBit; BitClr, which counts from the top, calls it pHiliteBit 0). Clear
 * makes the next inversion a highlight, which sets the bit again. */
#define HILITE_OFF 0x80

typedef struct {
    uint32_t gdh;
    uint32_t pm;
    uint32_t pixels;
    uint32_t ctab_owned;
    int main_device;
} GdInfo;
#define MAX_GDEVICES 32
static GdInfo gdevices[MAX_GDEVICES];
static int n_gdevices;

static GdInfo *gdinfo(uint32_t gdh) {
    for (int i = 0; i < n_gdevices; i++)
        if (gdevices[i].gdh == gdh) return &gdevices[i];
    return NULL;
}

static uint32_t host_ctab_for_depth(int depth) {
    if (depth <= 8) return make_ctab(depth);
    return make_empty_ctab();
}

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

uint32_t qd_raw_to_rgb(int depth, uint32_t ctab, uint32_t v) {
    if (depth == 32) return v & 0xFFFFFF;
    if (depth == 16) {
        uint32_t r = (v >> 10) & 31, g = (v >> 5) & 31, b = v & 31;
        return ((r * 255 / 31) << 16) | ((g * 255 / 31) << 8) | (b * 255 / 31);
    }
    if (depth == 1) return v ? 0 : 0xFFFFFF;
    return ctab_rgb(ctab, depth, (int)v);
}

uint32_t qd_rgb_to_raw(int depth, uint32_t ctab, uint32_t rgb) {
    if (depth == 32) return rgb & 0xFFFFFF;
    if (depth == 16) return (((rgb >> 19) & 31) << 10) | (((rgb >> 11) & 31) << 5) | ((rgb >> 3) & 31);
    if (depth == 1) {
        int l = (int)(((rgb >> 16) & 0xFF) * 3 + ((rgb >> 8) & 0xFF) * 6 + (rgb & 0xFF));
        return l < 128 * 10 ? 1 : 0;
    }
    return (uint32_t)ctab_index(ctab, depth, rgb);
}

void qd_decode_rows(int depth, uint32_t ctab, const uint8_t *base, int row_bytes, int width, int height,
                    uint32_t *out_rgb) {
    uint32_t pal[256];
    if (depth <= 8) {
        int n = (depth == 1) ? 2 : (1 << depth);
        for (int i = 0; i < n; i++) pal[i] = qd_raw_to_rgb(depth, ctab, (uint32_t)i);
    }
    for (int y = 0; y < height; y++) {
        const uint8_t *row = base + (long long)y * row_bytes;
        uint32_t *dst = out_rgb + (long long)y * width;
        switch (depth) {
        case 32:
            for (int x = 0; x < width; x++)
                dst[x] = ((uint32_t)row[x * 4 + 1] << 16) | ((uint32_t)row[x * 4 + 2] << 8) | row[x * 4 + 3];
            break;
        case 16:
            for (int x = 0; x < width; x++)
                dst[x] = qd_raw_to_rgb(16, ctab, ((uint32_t)row[x * 2] << 8) | row[x * 2 + 1]);
            break;
        case 8:
            for (int x = 0; x < width; x++) dst[x] = pal[row[x] & 0xFF];
            break;
        case 4:
            for (int x = 0; x < width; x++) {
                uint8_t b = row[x >> 1];
                dst[x] = pal[(x & 1) ? (b & 15) : (b >> 4)];
            }
            break;
        case 2:
            for (int x = 0; x < width; x++) {
                uint8_t b = row[x >> 2];
                dst[x] = pal[(b >> (6 - 2 * (x & 3))) & 3];
            }
            break;
        default:
            for (int x = 0; x < width; x++) {
                uint8_t b = row[x >> 3];
                dst[x] = pal[(b >> (7 - (x & 7))) & 1];
            }
            break;
        }
    }
}

enum { CTAB_RECENT = 256 };
typedef struct {
    uint32_t h, seed;
    int n;
    uint32_t rgb[256];
    uint16_t rgb16[256][3];              /* full precision, for matching */
    uint32_t recent_key[CTAB_RECENT];    /* answers of ctab_index: depth << 24 | rgb */
    uint8_t recent_index[CTAB_RECENT];
} CtabCache;
static CtabCache ctcache[16];
static int ctcache_next;

static CtabCache *ctab_load(uint32_t ctab, int depth) {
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
    memset(c->recent_key, 0, sizeof c->recent_key);
    for (int i = 0; i < 256; i++) {
        c->rgb[i] = (i & 1) ? 0 : 0xFFFFFF;
        for (int k = 0; k < 3; k++) c->rgb16[i][k] = (i & 1) ? 0 : 0xFFFF;
    }
    for (int i = 0; i < n; i++) {
        int v = device ? i : (RD16(p + 8 + i * 8) & 0xFF);
        c->rgb[v] = rgb_from_mac(p + 8 + i * 8 + 2);
        for (int k = 0; k < 3; k++) c->rgb16[v][k] = (uint16_t)RD16(p + 8 + i * 8 + 2 + k * 2);
    }
    return c;
}

uint32_t ctab_rgb(uint32_t ctab, int depth, int index) { return ctab_load(ctab, depth)->rgb[index & 0xFF]; }

static int ctab_index(uint32_t ctab, int depth, uint32_t rgb) {
    CtabCache *c = ctab_load(ctab, depth);
    uint32_t key = (uint32_t)depth << 24 | (rgb & 0xFFFFFF);
    uint32_t slot = (rgb ^ rgb >> 7 ^ rgb >> 15) % CTAB_RECENT;
    if (c->recent_key[slot] == key) return c->recent_index[slot];
    /* Compare all 16 bits: an entry that only looks the same at 8 bits must not win over the
     * exact one, because the program may give it another colour later. */
    int n = 1 << depth, best = 0;
    int r = (int)((rgb >> 16) & 0xFF) * 0x101, g = (int)((rgb >> 8) & 0xFF) * 0x101, b = (int)(rgb & 0xFF) * 0x101;
    int64_t bd = INT64_MAX;
    /* Black is the last entry when that is black, even if an earlier one is too, so that inverting
     * black gives white. */
    if (!(rgb & 0xFFFFFF) && !(c->rgb16[n - 1][0] | c->rgb16[n - 1][1] | c->rgb16[n - 1][2])) best = n - 1, bd = 0;
    for (int i = 0; bd && i < n; i++) {
        int64_t dr = r - c->rgb16[i][0], dg = g - c->rgb16[i][1], db = b - c->rgb16[i][2];
        int64_t d = dr * dr + dg * dg + db * db;
        if (d < bd) { bd = d; best = i; if (!d) break; }
    }
    c->recent_key[slot] = key;
    c->recent_index[slot] = (uint8_t)best;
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
static void qd_init_screen(void);

/* Window, display and offscreen-GDevice pixels live in the pixel arena past the 24-bit
 * Mac address space, so keep those addresses whole. Other guest addresses are masked like
 * RD/WR. */
static uint32_t guest_addr(uint32_t a) {
    return (a >= LAYOUT_PIXELS_START && a < LAYOUT_PIXELS_END) ? a : (a & ADDR_MASK);
}

static Surface screen_surface(void) {
    qd_init_screen();
    Surface s;
    s.base = display_draw_page();
    s.rowBytes = display_row_bytes();
    s.depth = display_depth();
    s.ctab = g_device_ctab_h;
    s.bounds = display_bounds();
    return s;
}

static Surface surface_from_bits(uint32_t bm) {
    Surface s;
    uint32_t rb = RD16(bm + 4);
    if ((rb & 0xC000) == 0xC000) return surface_from_bits(deref(RD32(bm)));
    s.base = guest_addr(RD32(bm));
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
    /* A window's port bitmap record is a copy of the screen's; drawing reaches the window's
     * own pixels through wm_window_surface(), which also knows its depth and colour table. */
    if (wm_window_surface(bm, &s)) return s;
    qd_init_screen();
    if (s.base == display_draw_page() || s.base == display_front_page()) {
        Rect b = s.bounds;
        s = screen_surface();
        int w = display_width(), h = display_height();
        int bw = b.right - b.left, bh = b.bottom - b.top;
        if (bw > w) bw = w;
        if (bh > h) bh = h;
        if (bw > 0 && bh > 0) s.bounds = mkrect(b.top, b.left, b.top + bh, b.left + bw);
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
    return qd_raw_to_rgb(s->depth, s->ctab, v);
}

static uint32_t rgb_to_raw(const Surface *s, uint32_t rgb) {
    return qd_rgb_to_raw(s->depth, s->ctab, rgb);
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

uint32_t qd_surface_get_raw(const Surface *s, int px, int py) { return surf_get_raw(s, px, py); }
void qd_surface_put_raw(const Surface *s, int px, int py, uint32_t raw) { surf_put_raw(s, px, py, raw); }

static inline int surf_inside(const Surface *s, int x, int y) {
    return x >= s->bounds.left && x < s->bounds.right && y >= s->bounds.top && y < s->bounds.bottom;
}

uint32_t surf_get_rgb(const Surface *s, int px, int py) { return raw_to_rgb(s, surf_get_raw(s, px, py)); }

static void surf_invert(const Surface *s, int px, int py) {
    uint32_t v = surf_get_raw(s, px, py);
    uint32_t m = s->depth >= 16 ? (s->depth == 16 ? 0x7FFF : 0xFFFFFF) : ((1u << s->depth) - 1);
    surf_put_raw(s, px, py, v ^ m);
}

/* Transfer mode decoding. Modes 0..7 are source modes, 8..15 are the matching
 * pattern modes (for a 1-bit source or pattern both select the same action).
 * 32..39 are the arithmetic modes, 49 is grayishTextOr, 50..63 are hilite added
 * to a source/pattern mode, and 64 (ditherCopy) is a flag. */
static int rgb_dark(uint32_t rgb) {
    int l = (int)(((rgb >> 16) & 0xFF) * 3 + ((rgb >> 8) & 0xFF) * 6 + (rgb & 0xFF));
    return l < 128 * 10;
}

static uint32_t rgb_mix8(int a, int b, int t) {
    if (t <= 0) return (uint32_t)a;
    if (t >= 255) return (uint32_t)b;
    return (uint32_t)((a * (255 - t) + b * t) / 255);
}

static void swap_hilite(DrawCtx *c, int px, int py) {
    if (c->s.depth <= 1) { surf_invert(&c->s, px, py); return; }
    uint32_t d = raw_to_rgb(&c->s, surf_get_raw(&c->s, px, py));
    if (d == c->bk) surf_put_raw(&c->s, px, py, rgb_to_raw(&c->s, c->hilite));
    else if (d == c->hilite) surf_put_raw(&c->s, px, py, rgb_to_raw(&c->s, c->bk));
}

static uint32_t ctx_arith(DrawCtx *c, int m, uint32_t src, uint32_t dst) {
    int sc[3] = {(int)((src >> 16) & 255), (int)((src >> 8) & 255), (int)(src & 255)};
    int dc[3] = {(int)((dst >> 16) & 255), (int)((dst >> 8) & 255), (int)(dst & 255)};
    uint32_t out = 0;
    for (int i = 0; i < 3; i++) {
        uint32_t s16 = (uint32_t)sc[i] * 0x101u, d16 = (uint32_t)dc[i] * 0x101u, v;
        uint32_t op = c->op[i];
        switch (m) {
        case 32: { /* blend */
            uint32_t w = c->basic ? 0x8000u : op;
            v = (uint32_t)(((uint64_t)s16 * w + (uint64_t)d16 * (65535u - w)) / 65535u);
            break;
        }
        case 33: /* addPin */
            v = s16 + d16;
            if (v > (c->basic ? 65535u : op)) v = c->basic ? 65535u : op;
            break;
        case 34: /* addOver */
            v = (s16 + d16) & 0xFFFFu;
            break;
        case 35: { /* subPin */
            int diff = (int)s16 - (int)d16;
            int floorv = c->basic ? 0 : (int)op;
            if (diff < floorv) diff = floorv;
            if (diff < 0) diff = 0;
            if (diff > 65535) diff = 65535;
            v = (uint32_t)diff;
            break;
        }
        case 37: /* addMax */
            v = s16 > d16 ? s16 : d16;
            break;
        case 38: /* subOver */
            v = (uint32_t)((int32_t)s16 - (int32_t)d16) & 0xFFFFu;
            break;
        case 39: /* adMin */
            v = s16 < d16 ? s16 : d16;
            break;
        default:
            v = d16;
            break;
        }
        uint32_t b = (v >> 8) & 0xFFu;
        out |= b << (i == 0 ? 16 : i == 1 ? 8 : 0);
    }
    return out;
}

static int arith_revert_1bit(int m) {
    switch (m) {
    case 32: return 0;                 /* blend -> srcCopy */
    case 34: case 38: return 2;        /* addOver, subOver -> srcXor */
    case 33: case 37: return 3;        /* addPin, addMax -> srcBic */
    case 35: case 36: case 39: return 1; /* subPin, transparent, adMin -> srcOr */
    default: return 0;
    }
}

static int decode_mode(int mode, int *dither, int *hilite) {
    int full = mode;
    *dither = (full & 0x40) != 0;
    int m = full & 0x3F;
    *hilite = 0;
    if (m >= 50 && m <= 63) {
        *hilite = 1;
        m -= 50;
    }
    return m;
}

static int source_mode_comp(int base, int s, int d, int fg, int bk) {
    switch (base & 7) {
    case 0: return (int)rgb_mix8(fg, bk, s);
    case 1: return (int)rgb_mix8(d, fg, 255 - s);
    case 2: return d;
    case 3: return (int)rgb_mix8(d, bk, 255 - s);
    case 4: return (int)rgb_mix8(bk, fg, s);
    case 5: return (int)rgb_mix8(d, fg, s);
    case 6: return d;
    case 7: return (int)rgb_mix8(d, bk, s);
    default: return d;
    }
}

static uint32_t source_mode_rgb(DrawCtx *c, int base, uint32_t src, uint32_t dst) {
    int s[3] = {(int)((src >> 16) & 255), (int)((src >> 8) & 255), (int)(src & 255)};
    int d[3] = {(int)((dst >> 16) & 255), (int)((dst >> 8) & 255), (int)(dst & 255)};
    int f[3] = {(int)((c->fg >> 16) & 255), (int)((c->fg >> 8) & 255), (int)(c->fg & 255)};
    int b[3] = {(int)((c->bk >> 16) & 255), (int)((c->bk >> 8) & 255), (int)(c->bk & 255)};
    if ((base & 7) == 2) return src == 0 ? (~dst & 0xFFFFFF) : dst;
    if ((base & 7) == 6) return src == 0xFFFFFF ? (~dst & 0xFFFFFF) : dst;
    uint32_t out = 0;
    for (int i = 0; i < 3; i++) {
        uint32_t v = (uint32_t)source_mode_comp(base, s[i], d[i], f[i], b[i]);
        out |= (v & 0xFF) << (i == 0 ? 16 : i == 1 ? 8 : 0);
    }
    return out;
}

static void put_rgb_raw(DrawCtx *c, int px, int py, uint32_t rgb) {
    surf_put_raw(&c->s, px, py, rgb_to_raw(&c->s, rgb));
}

void ctx_put_rgb(DrawCtx *c, int x, int y, uint32_t rgb, int mode) {
    const Surface *s = &c->s;
    if (!surf_inside(s, x, y)) return;
    int px = x - s->bounds.left, py = y - s->bounds.top;
    int dither = 0, hilite = 0;
    int m = decode_mode(mode, &dither, &hilite);
    (void)dither;
    if (hilite) {
        if (rgb_dark(rgb)) {
            if (s->depth <= 1) surf_invert(s, px, py);
            else swap_hilite(c, px, py);
        }
        return;
    }
    if (m == 49) { /* grayishTextOr: draw through a 50% checker mask with srcOr */
        if (rgb_dark(rgb) && (((x + y) & 1) == 0)) {
            uint32_t d = raw_to_rgb(s, surf_get_raw(s, px, py));
            put_rgb_raw(c, px, py, source_mode_rgb(c, 1, rgb, d));
        }
        return;
    }
    if (s->depth == 1) {
        if (m == 36) { if (rgb != c->bk) ctx_put_bit(c, x, y, rgb_dark(rgb), 1); return; }
        if (m >= 32 && m <= 39) m = arith_revert_1bit(m);
        if (m >= 8 && m <= 15) m -= 8;
        ctx_put_bit(c, x, y, rgb_dark(rgb), m);
        return;
    }
    if (m == 36) { if (rgb != c->bk) put_rgb_raw(c, px, py, rgb); return; }
    if (m >= 32 && m <= 39) {
        uint32_t d = raw_to_rgb(s, surf_get_raw(s, px, py));
        put_rgb_raw(c, px, py, ctx_arith(c, m, rgb, d));
        return;
    }
    if (m >= 8 && m <= 15) m -= 8;
    if (m >= 8) m &= 7;
    if (m == 2 || m == 6) {
        int invert = (m == 2) ? (rgb == 0) : (rgb == 0xFFFFFF);
        if (invert) {
            if ((RD8(LM_HiliteMode) & HILITE_OFF) == 0) {
                swap_hilite(c, px, py);
                c->hilite_used = 1;
            } else {
                surf_invert(s, px, py);
            }
        }
        return;
    }
    uint32_t d = raw_to_rgb(s, surf_get_raw(s, px, py));
    put_rgb_raw(c, px, py, source_mode_rgb(c, m, rgb, d));
}

void ctx_put_bit(DrawCtx *c, int x, int y, int bit, int mode) {
    const Surface *s = &c->s;
    if (!surf_inside(s, x, y)) return;
    int px = x - s->bounds.left, py = y - s->bounds.top;
    int dither = 0, hilite = 0;
    int m = decode_mode(mode, &dither, &hilite);
    (void)dither;
    if (s->depth <= 1) {
        /* On a bitmap/1-bit pixel map the arithmetic modes revert to Boolean
         * source modes; hilite likewise becomes an inversion. */
        if (hilite || m == 49) m = 2;
        else if (m >= 32 && m <= 39) m = arith_revert_1bit(m);
        if (m >= 8 && m <= 15) m -= 8;
        switch (m & 7) {
        case 0: surf_put_raw(s, px, py, rgb_to_raw(s, bit ? c->fg : c->bk)); break;
        case 1: if (bit) surf_put_raw(s, px, py, rgb_to_raw(s, c->fg)); break;
        case 2: if (bit) surf_invert(s, px, py); break;
        case 3: if (bit) surf_put_raw(s, px, py, rgb_to_raw(s, c->bk)); break;
        case 4: surf_put_raw(s, px, py, rgb_to_raw(s, bit ? c->bk : c->fg)); break;
        case 5: if (!bit) surf_put_raw(s, px, py, rgb_to_raw(s, c->fg)); break;
        case 6: if (!bit) surf_invert(s, px, py); break;
        case 7: if (!bit) surf_put_raw(s, px, py, rgb_to_raw(s, c->bk)); break;
        }
        return;
    }
    if (hilite) {
        if (bit) swap_hilite(c, px, py);
        return;
    }
    if (m == 49) {
        if (bit && (((x + y) & 1) == 0)) {
            uint32_t d = raw_to_rgb(s, surf_get_raw(s, px, py));
            put_rgb_raw(c, px, py, source_mode_rgb(c, 1, c->fg, d));
        }
        return;
    }
    if (m == 36) { if (bit && c->fg != c->bk) put_rgb_raw(c, px, py, c->fg); return; }
    if (m >= 32 && m <= 39) {
        if (bit) {
            uint32_t d = raw_to_rgb(s, surf_get_raw(s, px, py));
            put_rgb_raw(c, px, py, ctx_arith(c, m, c->fg, d));
        }
        return;
    }
    if (m >= 8 && m <= 15) m -= 8;
    int base = m & 7;
    int inv = base >= 4;
    int b = inv ? !bit : bit;
    switch (base & 3) {
    case 0: put_rgb_raw(c, px, py, b ? c->fg : c->bk); break;
    case 1: if (b) put_rgb_raw(c, px, py, c->fg); break;
    case 2:
        if (b) {
            if ((RD8(LM_HiliteMode) & HILITE_OFF) == 0) {
                swap_hilite(c, px, py);
                c->hilite_used = 1;
            } else {
                surf_invert(s, px, py);
            }
        }
        break;
    case 3: if (b) put_rgb_raw(c, px, py, c->bk); break;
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
        uint32_t pm = deref(RD32(r + 2)), datap = RD32(r + 6);
        uint32_t data = datap ? deref(datap) : 0;
        if (pm && data && mm_is_handle(datap)) {
            Surface s;
            s.base = data;
            s.rowBytes = RD16(pm + 4) & 0x3FFF;
            s.bounds = rd_rect(pm + 6);
            s.depth = RD16(pm + 32);
            s.ctab = RD32(pm + 42);
            int w = s.bounds.right - s.bounds.left, h = s.bounds.bottom - s.bounds.top;
            uint64_t need = (uint64_t)s.rowBytes * (uint64_t)(h > 0 ? h : 0);
            if (w > 0 && h > 0 && w <= 256 && h <= 256 && s.rowBytes > 0 &&
                need <= mm_handle_size(datap) && s.depth >= 1 && s.depth <= 32) {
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
    if (p) {
        memset(mem + p, 0, 28);
        WR16(p, 0);
        for (int i = 0; i < 8; i++) WR8(p + 20 + i, bits[i]);
    }
    return h;
}

/* NewPixPat: a colour (patType 1) PixPat measuring 8x8 is described by patMap
 * (initialised from the current GDevice's gdPMap) and patData. The data,
 * expanded data, expanded map and colour table handles are allocated but only
 * the pat1Data fallback is initialised (50% gray). */
static uint32_t new_pixpat_color(void) {
    qd_init_screen();
    uint32_t gd = deref(g_cur_gdevice_h ? g_cur_gdevice_h : g_main_gdevice_h);
    uint32_t gdpm = gd ? RD32(gd + 22) : 0;
    uint32_t gdpmp = gdpm ? deref(gdpm) : 0;
    uint32_t pp = mm_new_handle(28);
    uint32_t p = deref(pp);
    if (!p) return pp;
    memset(mem + p, 0, 28);
    WR16(p, 1);
    static const uint8_t gray[8] = {0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55};
    memcpy(mem + p + 20, gray, 8);
    uint32_t pm = mm_new_handle(50);
    uint32_t pmp = deref(pm);
    if (pmp) {
        if (gdpmp) memcpy(mem + pmp, mem + gdpmp, 50);
        else memset(mem + pmp, 0, 50);
        WR32(pmp, 0); /* baseAddr ignored for pixel patterns */
        uint32_t ct = mm_new_handle(8);
        if (ct) {
            uint32_t ctp = deref(ct);
            if (ctp) memset(mem + ctp, 0, 8);
            WR32(pmp + 42, ct);
        }
    }
    WR32(p + 2, pm);
    uint32_t data = mm_new_handle(8);
    if (data && deref(data)) memset(mem + deref(data), 0, 8);
    WR32(p + 6, data);
    uint32_t xd = mm_new_handle(8);
    if (xd && deref(xd)) memset(mem + deref(xd), 0, 8);
    WR32(p + 10, xd);
    WR16(p + 14, 0);
    uint32_t xm = mm_new_handle(8);
    if (xm && deref(xm)) memset(mem + deref(xm), 0, 8);
    WR32(p + 16, xm);
    return pp;
}

static void pixpat_free_resources(uint32_t p);

static void set_pixpat_bw(uint32_t pph, uint32_t patAddr) {
    uint32_t p = deref(pph);
    if (!p) return;
    pixpat_free_resources(p);
    memset(mem + p, 0, 28);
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

uint32_t qd_make_device_ctab(int depth) { return host_ctab_for_depth(depth); }

void qd_pixmap_set(uint32_t pm, uint32_t base, int rowBytes, Rect bounds, int depth, uint32_t ctab) {
    if (!pm || !deref(pm)) return;
    write_pixmap(pm, base, rowBytes, bounds, depth, ctab);
}

uint32_t qd_display_ctab(void) {
    qd_init_screen();
    return g_device_ctab_h;
}

static void fill_display_pages(uint32_t rgb) {
    int w = display_width(), h = display_height(), depth = display_depth();
    uint32_t raw = qd_rgb_to_raw(depth, g_device_ctab_h, rgb);
    int rb = display_row_bytes();
    uint32_t bases[2] = {display_draw_page(), display_front_page()};
    for (int k = 0; k < 2; k++) {
        if (!bases[k] || (k == 1 && bases[1] == bases[0])) continue;
        Surface s = {bases[k], rb, depth, display_bounds(), g_device_ctab_h};
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) surf_put_raw(&s, x, y, raw);
    }
}

static void qd_init_lowmem_colors(void) {
    static int done;
    if (done) return;
    done = 1;
    if (!(RD16(LM_HiliteRGB) | RD16(LM_HiliteRGB + 2) | RD16(LM_HiliteRGB + 4))) {
        WR16(LM_HiliteRGB, 0xFFFF);
        WR16(LM_HiliteRGB + 2, 0xFFFF);
        WR16(LM_HiliteRGB + 4, 0x0000);
    }
    if (!RD8(LM_HiliteMode)) WR8(LM_HiliteMode, 0xFF);
}

/* The main GDevice's pixel map and the ScrnBase global: the display page that is drawn to. */
static void write_screen_pixmap(void) {
    write_pixmap(deref(g_screen_pixmap_h), display_draw_page(), display_row_bytes(), display_bounds(),
                 display_depth(), g_device_ctab_h);
    WR32(LM_ScrnBase, display_draw_page());
}

static void qd_init_screen(void) {
    if (g_screen_pixmap_h) return;
    qd_init_lowmem_colors();
    int depth = rt_game.screen_depth ? rt_game.screen_depth : 32;
    uint32_t err = 0;
    if (display_init(SCREEN_W, SCREEN_H, depth, &err) != 0)
        rt_fatal("no room for the display buffer");
    g_screen_pixmap_h = mm_new_handle(50);
    g_device_ctab_h = host_ctab_for_depth(display_depth());
    write_screen_pixmap();
    g_main_gdevice_h = mm_new_handle(62);
    uint32_t gd = deref(g_main_gdevice_h);
    memset(mem + gd, 0, 62);
    WR16(gd + 2, (uint16_t)g_next_gd_id++);
    WR16(gd + 4, display_depth() <= 8 ? 0 : 2); /* clutType or directType */
    /* gdDevType|ext32Device|noDriver|allInit|mainScreen|ramInit|screenDevice|screenActive */
    WR16(gd + 20, 0x8000 | 0x4000 | 0x2000 | 0x1000 | 0x0800 | 0x0400 | 0x0100 | 0x0001);
    WR32(gd + 22, g_screen_pixmap_h);
    wr_rect(gd + 34, display_bounds());
    WR32(gd + 42, display_current_mode_id());
    g_cur_gdevice_h = g_main_gdevice_h;
    WR32(LM_MainDevice, g_main_gdevice_h);
    WR32(LM_DeviceList, g_main_gdevice_h);
    WR32(LM_TheGDevice, g_main_gdevice_h);
    n_gdevices = 0;
    gdevices[n_gdevices++] = (GdInfo){g_main_gdevice_h, g_screen_pixmap_h, 0, g_device_ctab_h, 1};
    fill_display_pages(0x808080);
}

static void qd_write_screen_bits(uint32_t g) {
    if (!g) return;
    WR32(g - 122, display_draw_page());
    WR16(g - 118, (uint16_t)(display_row_bytes() & 0x3FFF));
    wr_rect(g - 116, display_bounds());
}

static uint32_t g_retired_ctab_h;

void qd_release_display_ctab(void) {
    if (g_retired_ctab_h) qd_ctab_changed(g_retired_ctab_h);
    if (g_retired_ctab_h && mm_is_handle(g_retired_ctab_h)) mm_dispose_handle(g_retired_ctab_h);
    g_retired_ctab_h = 0;
}

void qd_on_display_mode_changed(void) {
    if (!g_screen_pixmap_h || !g_main_gdevice_h) return;
    int depth = display_depth();
    uint32_t nct = host_ctab_for_depth(depth);
    if (!nct) return;
    qd_release_display_ctab();
    if (g_device_ctab_h && g_device_ctab_h != nct && mm_is_handle(g_device_ctab_h))
        g_retired_ctab_h = g_device_ctab_h;
    g_device_ctab_h = nct;
    write_screen_pixmap();
    uint32_t gd = deref(g_main_gdevice_h);
    if (gd) {
        short flags = (short)RD16(gd + 20);
        if (!flags)
            flags = (short)(0x8000 | 0x4000 | 0x2000 | 0x1000 | 0x0800 | 0x0400 | 0x0100 | 0x0001);
        WR16(gd + 20, (uint16_t)flags);
        WR16(gd + 4, depth <= 8 ? 0 : 2);
        WR32(gd + 22, g_screen_pixmap_h);
        wr_rect(gd + 34, display_bounds());
        WR32(gd + 42, display_current_mode_id());
    }
    if (n_gdevices && gdevices[0].gdh == g_main_gdevice_h) {
        gdevices[0].pm = g_screen_pixmap_h;
        gdevices[0].ctab_owned = g_device_ctab_h;
    }
    qd_write_screen_bits(qd_globals());
    fill_display_pages(0x808080);
}

void qd_on_display_page_changed(void) {
    if (!g_screen_pixmap_h) return;
    write_screen_pixmap();
    qd_write_screen_bits(qd_globals());
}

void port_init(uint32_t port, int color) {
    qd_init_screen();
    memset(mem + port, 0, PORT_SIZE);
    Rect scr = display_bounds();
    if (color) {
        uint32_t pmh = mm_new_handle(50);
        memcpy(mem + deref(pmh), mem + deref(g_screen_pixmap_h), 50);
        WR32(port + CPORT_PIXMAP, pmh);
        WR16(port + CPORT_VERSION, 0xC000);
        uint32_t gvh = mm_new_handle(36);
        WR32(port + 8, gvh);
        uint32_t gv = gvh ? deref(gvh) : 0;
        if (gv) {
            memset(mem + gv, 0, 36);
            /* rgbOpColor starts black; rgbHiliteColor comes from HiliteRGB */
            for (int i = 0; i < 6; i++) WR8(gv + 6 + (uint32_t)i, RD8(LM_HiliteRGB + (uint32_t)i));
        }
        WR16(port + CPORT_CHEXTRA, 0);
        WR16(port + CPORT_PNLOCFRAC, 0x8000);
        static const uint8_t white[8] = {0}, black[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
        WR32(port + CPORT_BKPIXPAT, new_pixpat_bw(white));
        WR32(port + CPORT_PNPIXPAT, new_pixpat_bw(black));
        WR32(port + CPORT_FILLPIXPAT, new_pixpat_bw(black));
        rgb_to_mac(0x000000, port + CPORT_RGBFG);
        rgb_to_mac(0xFFFFFF, port + CPORT_RGBBK);
    } else {
        WR32(port + 2, display_draw_page());
        WR16(port + 6, (uint16_t)(display_row_bytes() & 0x3FFF));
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
static uint32_t hilite_rgb_default(void) {
    if (RD16(LM_HiliteRGB) | RD16(LM_HiliteRGB + 2) | RD16(LM_HiliteRGB + 4))
        return rgb_from_mac(LM_HiliteRGB);
    return 0xFFFF00u; /* default highlight colour: yellow */
}

static void ctx_defaults(DrawCtx *c, uint32_t port, int basic) {
    c->hilite_used = 0;
    c->basic = basic;
    c->op[0] = c->op[1] = c->op[2] = 0;
    c->hilite = hilite_rgb_default();
    if (port && port_is_color(port)) {
        uint32_t gv = deref(RD32(port + 8));
        if (gv) {
            c->op[0] = (uint16_t)RD16(gv);
            c->op[1] = (uint16_t)RD16(gv + 2);
            c->op[2] = (uint16_t)RD16(gv + 4);
            if (RD16(gv + 6) | RD16(gv + 8) | RD16(gv + 10)) c->hilite = rgb_from_mac(gv + 6);
        }
    }
}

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
    ctx_defaults(c, port, !port_is_color(port));
    wm_note_draw(port);
}

void ctx_screen(DrawCtx *c, const HRgn *clip) {
    qd_init_screen();
    c->s = screen_surface();
    hr_init(&c->clip);
    if (clip) hr_copy(&c->clip, clip);
    else hr_from_rect(&c->clip, display_bounds());
    c->fg = 0;
    c->bk = 0xFFFFFF;
    ctx_defaults(c, 0, 1);
}

void ctx_free(DrawCtx *c) {
    if (c->hilite_used) {
        WR8(LM_HiliteMode, RD8(LM_HiliteMode) | HILITE_OFF);
        c->hilite_used = 0;
    }
    rt_measure_draw();
    hr_free(&c->clip);
}

void ctx_fill(DrawCtx *c, const HRgn *shape, const Pat *p, int mode) {
    HRgn r;
    hr_init(&r);
    hr_op(&r, shape, &c->clip, HR_SECT);
    int dither = 0, hilite = 0;
    int base = decode_mode(mode, &dither, &hilite);
    (void)dither;
    if (base < 8) base += 8; /* a source mode used as a pattern mode acts as its pat counterpart */
    for (int y = r.top; y < r.bottom; y++) {
        const int16_t *xs;
        int n = hr_row(&r, y, &xs);
        int py = y - c->s.bounds.top;
        for (int i = 0; i + 1 < n; i += 2) {
            for (int x = xs[i]; x < xs[i + 1]; x++) {
                int px = x - c->s.bounds.left;
                if (p->type == 1) {
                    uint32_t rgb = p->rgb[((py % p->h + p->h) % p->h) * p->w + ((px % p->w + p->w) % p->w)];
                    /* A pixel pattern already carries colour, so Color QuickDraw ignores the
                     * port's foreground and background colours when filling with one. */
                    if (hilite || (base >= 32 && base <= 39) || base == 36 || base == 49 || c->s.depth <= 1) {
                        ctx_put_rgb(c, x, y, rgb, mode);
                    } else {
                        int m = base;
                        if (m >= 8 && m <= 15) m -= 8;
                        uint32_t d = raw_to_rgb(&c->s, surf_get_raw(&c->s, px, py));
                        uint32_t inv = ~rgb & 0xFFFFFF, out;
                        switch (m & 7) {
                        case 0: out = rgb; break;
                        case 1: out = rgb | d; break;
                        case 2: out = rgb ^ d; break;
                        case 3: out = rgb & ~d & 0xFFFFFF; break;
                        case 4: out = inv; break;
                        case 5: out = inv | d; break;
                        case 6: out = inv ^ d; break;
                        default: out = inv & ~d & 0xFFFFFF; break;
                        }
                        put_rgb_raw(c, px, py, out);
                    }
                } else {
                    int bit = (p->bits[py & 7] >> (7 - (px & 7))) & 1;
                    ctx_put_bit(c, x, y, bit, mode);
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
/* Colour tables with the same seed count as the same table, whatever they hold. QuickDraw then copies
 * the pixel values as they are, which is how a program puts a picture on the screen before (or while)
 * it gives the palette the picture's colours. */
static int same_ctab(const Surface *src, const Surface *dst) {
    if (src->depth != dst->depth || src->depth < 2 || src->depth > 8) return 0;
    if (src->ctab == dst->ctab) return 1;
    uint32_t a = src->ctab ? deref(src->ctab) : 0, b = dst->ctab ? deref(dst->ctab) : 0;
    return a && b && RD32(a) == RD32(b);
}

/* Whether a transfer moves pixel values unchanged between surfaces that share a colour table. */
static int copies_raw(const DrawCtx *dst, const Surface *src, int mode) {
    int m = mode & ~64;
    return (m == 0 || (m == 36 && dst->s.depth > 1)) && same_ctab(src, &dst->s) &&
           (m == 36 || ((dst->fg & 0xFFFFFF) == 0 && (dst->bk & 0xFFFFFF) == 0xFFFFFF));
}

static void ctx_put_raw(DrawCtx *c, const Surface *src, int x, int y, uint32_t raw, int mode) {
    if (!surf_inside(&c->s, x, y)) return;
    if ((mode & ~64) == 36 && raw_to_rgb(src, raw) == c->bk) return;
    surf_put_raw(&c->s, x - c->s.bounds.left, y - c->s.bounds.top, raw);
}

void draw_bits_from_surface(DrawCtx *dst, const Surface *src, Rect sr, Rect dr, int mode, const HRgn *mask) {
    if (rect_empty(sr) || rect_empty(dr)) return;
    HRgn area;
    hr_init(&area);
    hr_from_rect(&area, dr);
    hr_op(&area, &area, &dst->clip, HR_SECT);
    if (mask) hr_op(&area, &area, mask, HR_SECT);
    int raw_copy = copies_raw(dst, src, mode);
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
                if (raw_copy) ctx_put_raw(dst, src, x, y, raw, mode);
                else if (src->depth == 1) ctx_put_bit(dst, x, y, (int)raw, mode);
                else ctx_put_rgb(dst, x, y, raw_to_rgb(src, raw), mode);
            }
        }
    }
    free(snap);
    hr_free(&area);
}

void draw_mask_bits(DrawCtx *dst, const Surface *src, const Surface *mask, Rect sr, Rect mr, Rect dr) {
    draw_mask_bits_mode(dst, src, mask, sr, mr, dr, 0);
}

void draw_mask_bits_mode(DrawCtx *dst, const Surface *src, const Surface *mask, Rect sr, Rect mr, Rect dr, int mode) {
    int sw = sr.right - sr.left, sh = sr.bottom - sr.top, dw = dr.right - dr.left, dh = dr.bottom - dr.top;
    int mw = mr.right - mr.left, mh = mr.bottom - mr.top;
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0 || mw <= 0 || mh <= 0) return;
    HRgn area;
    hr_init(&area);
    hr_from_rect(&area, dr);
    hr_op(&area, &area, &dst->clip, HR_SECT);
    hr_sect_rect(&area, dst->s.bounds);

    int raw_copy = copies_raw(dst, src, mode);
    uint32_t lut[256];
    int fast = (mode & 0x7F) == 0 && dst->s.depth == 32 && sw == dw && sh == dh && src->depth <= 8;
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
                if (raw_copy) ctx_put_raw(dst, src, x, y, raw, mode);
                else if (src->depth == 1) ctx_put_bit(dst, x, y, (int)raw, mode);
                else ctx_put_rgb(dst, x, y, raw_to_rgb(src, raw), mode);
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

static void pixpat_free_resources(uint32_t p) {
    if (!p) return;
    int type = RD16(p);
    if (type == 1) {
        uint32_t pm = RD32(p + 2), data = RD32(p + 6);
        if (pm && mm_is_handle(pm)) {
            uint32_t pmd = deref(pm);
            uint32_t ct = pmd ? RD32(pmd + 42) : 0;
            if (ct && mm_is_handle(ct)) mm_dispose_handle(ct);
            mm_dispose_handle(pm);
        }
        if (data && mm_is_handle(data)) mm_dispose_handle(data);
        uint32_t xd = RD32(p + 10);
        if (xd && mm_is_handle(xd)) mm_dispose_handle(xd);
        uint32_t xm = RD32(p + 16);
        if (xm && mm_is_handle(xm)) mm_dispose_handle(xm);
    } else if (type == 2) {
        uint32_t map = RD32(p + 2);
        if (map && mm_is_handle(map)) mm_dispose_handle(map);
    }
}

static void dispose_pixpat(uint32_t pp) {
    uint32_t p = deref(pp);
    if (!p) return;
    pixpat_free_resources(p);
    mm_dispose_handle(pp);
}

/* A pattern the port made for itself, unlike one the program set with PenPixPat or BackPixPat. */
static void dispose_own_pixpat(uint32_t pp) {
    if (!mm_is_handle(pp) || !deref(pp) || RD16(deref(pp)) != 0) return;
    if (rsrc_info_by_handle(pp, NULL, NULL)) return;
    dispose_pixpat(pp);
}

/* Frees what port_init allocated: everything but the port record and the pixels. */
void port_close(uint32_t p) {
    rgn_dispose(RD32(p + PORT_VIS));
    rgn_dispose(RD32(p + PORT_CLIP));
    if (!port_is_color(p)) return;
    uint32_t pm = RD32(p + CPORT_PIXMAP), vars = RD32(p + 8);
    dispose_own_pixpat(RD32(p + CPORT_BKPIXPAT));
    dispose_own_pixpat(RD32(p + CPORT_PNPIXPAT));
    dispose_own_pixpat(RD32(p + CPORT_FILLPIXPAT));
    if (mm_is_handle(vars)) mm_dispose_handle(vars);
    if (mm_is_handle(pm)) mm_dispose_handle(pm);
}

static int unpack_bits_lim(uint32_t *src, uint32_t limit, uint8_t *dst, int n) {
    int o = 0;
    while (o < n && *src < limit) {
        int8_t c = (int8_t)RD8((*src)++);
        if (c >= 0) {
            for (int i = 0; i <= c && o < n && *src < limit; i++) dst[o++] = (uint8_t)RD8((*src)++);
        } else if (c != -128) {
            if (*src >= limit) break;
            uint8_t v = (uint8_t)RD8((*src)++);
            for (int i = 0; i < 1 - c && o < n; i++) dst[o++] = v;
        }
    }
    return o;
}

static int unpack_bits16_lim(uint32_t *src, uint32_t limit, uint8_t *dst, int n) {
    int o = 0;
    while (o + 1 < n && *src < limit) {
        int8_t c = (int8_t)RD8((*src)++);
        if (c >= 0) {
            for (int i = 0; i <= c && o + 1 < n && *src + 1 < limit; i++) {
                dst[o++] = (uint8_t)RD8((*src)++);
                dst[o++] = (uint8_t)RD8((*src)++);
            }
        } else if (c != -128) {
            if (*src + 1 >= limit) break;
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

static void pict_pat_clear(Pat *p) {
    pat_free(p);
    memset(p, 0, sizeof *p);
    p->type = 0;
    p->w = p->h = 8;
}

static void pict_pat_set_bits(Pat *p, uint32_t addr) {
    pict_pat_clear(p);
    for (int i = 0; i < 8; i++) p->bits[i] = (uint8_t)RD8(addr + (uint32_t)i);
}

/* Read BkPixPat/PnPixPat/FillPixPat data per Inside Macintosh Appendix A Listing A-1. */
static int pict_read_pixpat(Pat *out, uint32_t p, uint32_t end, uint32_t *next) {
    pict_pat_clear(out);
    if (p + 2 > end) { *next = end; return 0; }
    int type = (int16_t)RD16(p);
    p += 2;
    if (p + 8 > end) { *next = end; return 0; }
    for (int i = 0; i < 8; i++) out->bits[i] = (uint8_t)RD8(p + (uint32_t)i);
    p += 8;
    if (type == 2) { /* ditherPat */
        if (p + 6 > end) { *next = end; return 0; }
        uint32_t rgb = rgb_from_mac(p);
        p += 6;
        out->type = 1;
        out->w = out->h = 1;
        out->rgb = (uint32_t *)malloc(sizeof(uint32_t));
        if (!out->rgb) { *next = p; return 0; }
        out->rgb[0] = rgb;
        *next = p;
        return 1;
    }
    /* patType 1: PixMap without baseAddr (46 bytes), then ColorTable, then PixData */
    if (p + 46 > end) { *next = end; return 0; }
    uint32_t pm = p;
    int rb = RD16(pm) & 0x3FFF;
    Rect bounds = rd_rect(pm + 2);
    int packType = (int16_t)RD16(pm + 12);
    int depth = (int16_t)RD16(pm + 28);
    int cmpCount = (int16_t)RD16(pm + 30);
    p += 46;
    uint32_t ctab = 0;
    if (p + 8 > end) { *next = end; return 0; }
    int nent = (int16_t)RD16(p + 6) + 1;
    if (nent < 0) nent = 0;
    if (nent > 256) nent = 256;
    uint32_t ctbytes = 8 + 8 * (uint32_t)nent;
    if (p + ctbytes > end) { *next = end; return 0; }
    if (nent > 0) ctab = mm_new_handle_from(mem + p, ctbytes);
    p += ctbytes;
    int w = bounds.right - bounds.left, h = bounds.bottom - bounds.top;
    if (w <= 0 || h <= 0 || w > 256 || h > 256 || rb <= 0 || rb > 4096 || depth < 1 || depth > 32 ||
        cmpCount < 1 || cmpCount > 4) {
        if (ctab) mm_dispose_handle(ctab);
        *next = end;
        return 0;
    }
    size_t total = (size_t)rb * (size_t)h;
    uint8_t *pix = (uint8_t *)calloc(total + 16, 1);
    if (!pix) { if (ctab) mm_dispose_handle(ctab); *next = end; return 0; }
    int pack = packType;
    if (pack == 0) pack = depth == 32 ? 4 : 3;
    int ok = 1;
    if (rb < 8 || pack == 1) {
        if (p + total > end) ok = 0;
        else { memcpy(pix, mem + p, total); p += (uint32_t)total; }
    } else if (pack == 2 && depth == 32) {
        int b3 = (rb / 4) * 3;
        size_t need = (size_t)b3 * (size_t)h;
        if (p + need > end || b3 < 3) ok = 0;
        else {
            for (int y = 0; y < h; y++) {
                const uint8_t *src = mem + p + (uint32_t)y * (uint32_t)b3;
                uint8_t *dst = pix + (size_t)y * (size_t)rb;
                for (int x = 0; x < w && x * 4 + 3 < rb; x++) {
                    dst[x * 4 + 0] = 0;
                    dst[x * 4 + 1] = src[x * 3 + 0];
                    dst[x * 4 + 2] = src[x * 3 + 1];
                    dst[x * 4 + 3] = src[x * 3 + 2];
                }
            }
            p += (uint32_t)need;
        }
    } else {
        uint8_t *row = (uint8_t *)malloc((size_t)rb * 2 + 64);
        if (!row) ok = 0;
        for (int y = 0; y < h && ok; y++) {
            int bc;
            if (rb > 250) {
                if (p + 2 > end) { ok = 0; break; }
                bc = (int16_t)RD16(p); p += 2;
            } else {
                if (p >= end) { ok = 0; break; }
                bc = RD8(p); p += 1;
            }
            if (bc < 0 || p + (uint32_t)bc > end) { ok = 0; break; }
            uint32_t q = p, qlim = p + (uint32_t)bc;
            if (pack == 4 && depth == 32) {
                int comps = cmpCount == 4 ? 4 : 3;
                int rowlen = w * comps;
                memset(row, 0, (size_t)rowlen + 16);
                unpack_bits_lim(&q, qlim, row, rowlen);
                uint8_t *dst = pix + (size_t)y * (size_t)rb;
                int off = cmpCount == 4 ? w : 0;
                for (int x = 0; x < w && x * 4 + 3 < rb; x++) {
                    dst[x * 4 + 0] = 0;
                    dst[x * 4 + 1] = row[off + x];
                    dst[x * 4 + 2] = row[off + w + x];
                    dst[x * 4 + 3] = row[off + 2 * w + x];
                }
            } else if (pack == 3 && depth == 16) {
                unpack_bits16_lim(&q, qlim, pix + (size_t)y * (size_t)rb, rb);
            } else {
                unpack_bits_lim(&q, qlim, pix + (size_t)y * (size_t)rb, rb);
            }
            p += (uint32_t)bc;
        }
        free(row);
    }
    if (ok) {
        uint32_t tmp = mm_new_handle((uint32_t)total);
        if (tmp) {
            memcpy(mem + deref(tmp), pix, total);
            Surface s = {deref(tmp), rb, depth, mkrect(0, 0, h, w), ctab};
            out->type = 1;
            out->w = w;
            out->h = h;
            out->rgb = (uint32_t *)malloc(sizeof(uint32_t) * (size_t)w * (size_t)h);
            if (out->rgb) {
                for (int y = 0; y < h; y++)
                    for (int x = 0; x < w; x++) out->rgb[y * w + x] = surf_get_rgb(&s, x, y);
            } else ok = 0;
            mm_dispose_handle(tmp);
        } else ok = 0;
    }
    free(pix);
    if (ctab) mm_dispose_handle(ctab);
    if (!ok) { pict_pat_clear(out); *next = end; return 0; }
    *next = p;
    return 1;
}

/* ---- Picture Utilities survey state ------------------------------------------------- */
typedef struct {
    int16_t pict_id;
    int16_t sys_id;
    uint32_t size[4];
    int style;
    char name[64];
    int have_name;
} PUFontEntry;

typedef struct {
    int text, line, rect, rrect, oval, arc, poly, rgn, bitmap, pixmap, comment;
    uint32_t hRes, vRes;
    Rect sourceRect;
    int depth;
    uint32_t *col_in;      /* every observed colour, one entry per unit of weight */
    size_t ncol, capcol;
    int16_t *comment_ids;
    int ncomment_ids, capcomment_ids;
    PUFontEntry *fonts;
    int nfonts, capfonts;
    struct { int16_t id; char name[64]; } *font_names;
    int nfont_names, capfont_names;
} PUSurvey;

static void pu_add_color(PUSurvey *s, uint32_t rgb) {
    if (!s) return;
    if (s->ncol == s->capcol) {
        size_t cap = s->capcol ? s->capcol * 2 : 256;
        uint32_t *n = (uint32_t *)realloc(s->col_in, cap * sizeof(uint32_t));
        if (!n) return;
        s->col_in = n;
        s->capcol = cap;
    }
    s->col_in[s->ncol++] = rgb & 0xFFFFFFu;
}

static void pu_add_comment(PUSurvey *s, int16_t id) {
    if (!s) return;
    s->comment++;
    if (s->ncomment_ids == s->capcomment_ids) {
        int cap = s->capcomment_ids ? s->capcomment_ids * 2 : 8;
        int16_t *n = (int16_t *)realloc(s->comment_ids, sizeof(int16_t) * (size_t)cap);
        if (!n) return;
        s->comment_ids = n;
        s->capcomment_ids = cap;
    }
    s->comment_ids[s->ncomment_ids++] = id;
}

static PUFontEntry *pu_font(PUSurvey *s, int16_t id) {
    for (int i = 0; i < s->nfonts; i++)
        if (s->fonts[i].pict_id == id) return &s->fonts[i];
    if (s->nfonts == s->capfonts) {
        int cap = s->capfonts ? s->capfonts * 2 : 8;
        PUFontEntry *n = (PUFontEntry *)realloc(s->fonts, sizeof(PUFontEntry) * (size_t)cap);
        if (!n) return NULL;
        s->fonts = n;
        s->capfonts = cap;
    }
    PUFontEntry *f = &s->fonts[s->nfonts++];
    memset(f, 0, sizeof *f);
    f->pict_id = id;
    f->sys_id = id;
    for (int i = 0; i < s->nfont_names; i++)
        if (s->font_names[i].id == id) {
            memcpy(f->name, s->font_names[i].name, sizeof f->name);
            f->have_name = 1;
        }
    return f;
}

static void pu_font_name(PUSurvey *s, int16_t id, const char *name, int len) {
    if (len > 63) len = 63;
    if (len < 0) len = 0;
    if (s->nfont_names == s->capfont_names) {
        int cap = s->capfont_names ? s->capfont_names * 2 : 8;
        void *n = realloc(s->font_names, sizeof *s->font_names * (size_t)cap);
        if (!n) return;
        s->font_names = n;
        s->capfont_names = cap;
    }
    s->font_names[s->nfont_names].id = id;
    memset(s->font_names[s->nfont_names].name, 0, sizeof s->font_names[s->nfont_names].name);
    memcpy(s->font_names[s->nfont_names].name, name, (size_t)len);
    s->nfont_names++;
    for (int i = 0; i < s->nfonts; i++)
        if (s->fonts[i].pict_id == id) {
            memset(s->fonts[i].name, 0, sizeof s->fonts[i].name);
            memcpy(s->fonts[i].name, name, (size_t)len);
            s->fonts[i].have_name = 1;
        }
}

static int pict_bits(DrawCtx *c, uint32_t *pp, uint32_t end, int op, Rect picFrame, Rect dst, PUSurvey *ps) {
    uint32_t p = *pp;
    if (op == 0x9A || op == 0x9B) {
        if (p + 4 > end) return 0;
        p += 4;
    }
    if (p + 2 > end) return 0;
    int rb = RD16(p);
    int is_pm = (rb & 0x8000) != 0 || op == 0x9A || op == 0x9B;
    rb &= 0x3FFF;
    Rect bounds = rd_rect(p + 2);
    int depth = 1, packType = 0, cmpCount = 1;
    uint32_t ctab = 0;
    if (is_pm) {
        if (p + 46 > end) return 0;
        bounds = rd_rect(p + 2);
        packType = (int16_t)RD16(p + 12);
        depth = (int16_t)RD16(p + 28);
        cmpCount = (int16_t)RD16(p + 30);
        p += 46;
        if (op != 0x9A && op != 0x9B) {
            if (p + 8 > end) return 0;
            int n = (int16_t)RD16(p + 6) + 1;
            if (n < 0) n = 0;
            if (n > 256) n = 256;
            uint32_t ctbytes = 8 + 8 * (uint32_t)n;
            if (p + ctbytes > end) return 0;
            if (n > 0) ctab = mm_new_handle_from(mem + p, ctbytes);
            p += ctbytes;
        }
    } else {
        if (p + 10 > end) return 0;
        bounds = rd_rect(p + 2);
        p += 10;
    }
    if (p + 18 > end) { if (ctab) mm_dispose_handle(ctab); return 0; }
    Rect sr = rd_rect(p), dr = rd_rect(p + 8);
    int mode = RD16(p + 16);
    p += 18;
    HRgn mask;
    hr_init(&mask);
    int have_mask = op == 0x91 || op == 0x99 || op == 0x9B;
    if (have_mask) {
        if (p + 2 > end) { if (ctab) mm_dispose_handle(ctab); hr_free(&mask); return 0; }
        int rgn_size = (int16_t)RD16(p);
        if (rgn_size < 10) {
            hr_from_rect(&mask, mkrect(0, 0, 0, 0));
            p += 2;
        } else {
            if (p + (uint32_t)rgn_size > end) {
                if (ctab) mm_dispose_handle(ctab);
                hr_free(&mask);
                return 0;
            }
            uint32_t tmp_rgn = mm_new_handle_from(mem + p, (uint32_t)rgn_size);
            if (tmp_rgn) {
                hr_from_mac(&mask, tmp_rgn);
                mm_dispose_handle(tmp_rgn);
            } else hr_from_rect(&mask, mkrect(0, 0, 0, 0));
            p += (uint32_t)rgn_size;
        }
    }
    int w = bounds.right - bounds.left, h = bounds.bottom - bounds.top;
    uint64_t alloc = (uint64_t)(rb > 0 ? rb : 0) * (uint64_t)(h > 0 ? h : 0);
    if (w <= 0 || h <= 0 || rb <= 0 || depth < 1 || depth > 32 || cmpCount < 1 || cmpCount > 4 ||
        alloc > 64u * 1024u * 1024u) {
        if (ctab) mm_dispose_handle(ctab);
        hr_free(&mask);
        return 0;
    }
    int pack = packType;
    if (op == 0x90 || op == 0x91) pack = 1; /* BitsRect/BitsRgn are always unpacked */
    else if (!is_pm) pack = 3;              /* bitmap PackBits scanlines */
    else if (pack == 0) pack = depth == 32 ? 4 : 3;
    uint8_t *pix = (uint8_t *)calloc((size_t)alloc + 16, 1);
    if (!pix) {
        if (ctab) mm_dispose_handle(ctab);
        hr_free(&mask);
        return 0;
    }
    int ok = 1;
    int raw = rb < 8 || pack == 1;
    if (raw) {
        if (p + (uint32_t)alloc > end) ok = 0;
        else { memcpy(pix, mem + p, (size_t)alloc); p += (uint32_t)alloc; }
    } else if (pack == 2 && depth == 32) {
        int b3 = (rb / 4) * 3;
        size_t need = (size_t)b3 * (size_t)h;
        if (b3 < 3 || p + need > end) ok = 0;
        else {
            for (int y = 0; y < h; y++) {
                const uint8_t *src = mem + p + (uint32_t)y * (uint32_t)b3;
                uint8_t *dst = pix + (size_t)y * (size_t)rb;
                for (int x = 0; x < w && x * 4 + 3 < rb; x++) {
                    dst[x * 4 + 0] = 0;
                    dst[x * 4 + 1] = src[x * 3 + 0];
                    dst[x * 4 + 2] = src[x * 3 + 1];
                    dst[x * 4 + 3] = src[x * 3 + 2];
                }
            }
            p += (uint32_t)need;
        }
    } else {
        uint8_t *row = NULL;
        if (pack == 4 && depth == 32) {
            int rowlen = w * (cmpCount == 4 ? 4 : 3);
            row = (uint8_t *)malloc((size_t)rowlen + 16);
            if (!row) ok = 0;
        }
        for (int y = 0; y < h && ok; y++) {
            int bc;
            if (rb > 250) {
                if (p + 2 > end) { ok = 0; break; }
                bc = (int16_t)RD16(p); p += 2;
            } else {
                if (p >= end) { ok = 0; break; }
                bc = RD8(p); p += 1;
            }
            if (bc < 0 || p + (uint32_t)bc > end) { ok = 0; break; }
            uint32_t q = p, qlim = p + (uint32_t)bc;
            if (pack == 4 && depth == 32) {
                int rowlen = w * (cmpCount == 4 ? 4 : 3);
                memset(row, 0, (size_t)rowlen + 16);
                unpack_bits_lim(&q, qlim, row, rowlen);
                uint8_t *dst = pix + (size_t)y * (size_t)rb;
                int off = cmpCount == 4 ? w : 0;
                for (int x = 0; x < w && x * 4 + 3 < rb; x++) {
                    dst[x * 4 + 0] = 0;
                    dst[x * 4 + 1] = row[off + x];
                    dst[x * 4 + 2] = row[off + w + x];
                    dst[x * 4 + 3] = row[off + 2 * w + x];
                }
            } else if (pack == 3 && depth == 16) {
                unpack_bits16_lim(&q, qlim, pix + (size_t)y * (size_t)rb, rb);
            } else {
                unpack_bits_lim(&q, qlim, pix + (size_t)y * (size_t)rb, rb);
            }
            p += (uint32_t)bc;
        }
        free(row);
    }
    if (!ok) {
        free(pix);
        if (ctab) mm_dispose_handle(ctab);
        hr_free(&mask);
        return 0;
    }
    *pp = p;
    /* stage the pixels in emulated memory so the generic surface code can read them */
    uint32_t tmp = mm_new_handle((uint32_t)alloc);
    if (!tmp) {
        free(pix);
        if (ctab) mm_dispose_handle(ctab);
        hr_free(&mask);
        return 0;
    }
    memcpy(mem + deref(tmp), pix, (size_t)alloc);
    Surface s = {deref(tmp), rb, depth, bounds, ctab};
    if (ps) {
        if (is_pm) {
            ps->pixmap++;
            if (depth > ps->depth) ps->depth = depth;
        } else {
            ps->bitmap++;
        }
        for (int yy = 0; yy < h; yy++)
            for (int xx = 0; xx < w; xx++) pu_add_color(ps, surf_get_rgb(&s, xx, yy));
        hr_free(&mask);
        mm_dispose_handle(tmp);
        if (ctab) mm_dispose_handle(ctab);
        free(pix);
        return 1;
    }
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
    draw_bits_from_surface(c, &s, sr, mapped, mode, have_mask ? &scaled_mask : NULL);
    hr_free(&scaled_mask);
    hr_free(&mask);
    mm_dispose_handle(tmp);
    if (ctab) mm_dispose_handle(ctab);
    free(pix);
    return 1;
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
static Rect pict_map_rect(Rect frame, Rect dst, Rect r) {
    Rect m;
    m.left = (int16_t)pict_map_h(frame, dst, r.left);
    m.right = (int16_t)pict_map_h(frame, dst, r.right);
    m.top = (int16_t)pict_map_v(frame, dst, r.top);
    m.bottom = (int16_t)pict_map_v(frame, dst, r.bottom);
    return m;
}

static void hr_polygon(HRgn *r, const Point *pts, int n);
static void hr_arc(HRgn *out, Rect r, int startAngle, int arcAngle);
static int arc_sample(Rect r, int startAngle, int arcAngle, Point *pts, int maxpts);

static void pict_frame_rect(DrawCtx *c, Rect r, int pw, int ph, const Pat *p, int mode) {
    if (rect_empty(r)) return;
    if (pw < 1) pw = 1;
    if (ph < 1) ph = 1;
    HRgn a, b;
    hr_init(&a);
    hr_init(&b);
    hr_from_rect(&a, r);
    Rect inner = mkrect(r.top + ph, r.left + pw, r.bottom - ph, r.right - pw);
    if (inner.bottom > inner.top && inner.right > inner.left) hr_from_rect(&b, inner);
    hr_op(&a, &a, &b, HR_DIFF);
    ctx_fill(c, &a, p, mode);
    hr_free(&a);
    hr_free(&b);
}

static void pict_rect_act(DrawCtx *c, Rect m, int kind, const Pat *penp, const Pat *bkp,
                          const Pat *fillp, int pw, int ph, int penmode) {
    switch (kind) {
    case 0: pict_frame_rect(c, m, pw, ph, penp, penmode); break;
    case 1: ctx_fill_rect(c, m, penp, penmode); break;
    case 2: ctx_fill_rect(c, m, bkp, 8); break;
    case 3: ctx_invert_rect(c, m); break;
    default: ctx_fill_rect(c, m, fillp, 8); break;
    }
}

static void pict_rrect_act(DrawCtx *c, Rect m, int ow, int oh, int kind, const Pat *penp,
                           const Pat *bkp, const Pat *fillp, int pw, int ph, int penmode) {
    if (kind == 0) {
        HRgn o, i;
        hr_init(&o);
        hr_init(&i);
        hr_round_rect(&o, m, ow, oh);
        Rect inner = mkrect(m.top + ph, m.left + pw, m.bottom - ph, m.right - pw);
        if (inner.bottom > inner.top && inner.right > inner.left)
            hr_round_rect(&i, inner, ow - 2 * pw, oh - 2 * ph);
        hr_op(&o, &o, &i, HR_DIFF);
        ctx_fill(c, &o, penp, penmode);
        hr_free(&o);
        hr_free(&i);
        return;
    }
    HRgn s;
    hr_init(&s);
    hr_round_rect(&s, m, ow, oh);
    if (kind == 1) ctx_fill(c, &s, penp, penmode);
    else if (kind == 2) ctx_fill(c, &s, bkp, 8);
    else if (kind == 3) { Pat blk = pat_solid_black(); ctx_fill(c, &s, &blk, 10); }
    else ctx_fill(c, &s, fillp, 8);
    hr_free(&s);
}

static void pict_oval_act(DrawCtx *c, Rect m, int kind, const Pat *penp, const Pat *bkp,
                          const Pat *fillp, int pw, int ph, int penmode) {
    if (kind == 0) {
        HRgn o, i;
        hr_init(&o);
        hr_init(&i);
        hr_oval(&o, m);
        Rect inner = mkrect(m.top + ph, m.left + pw, m.bottom - ph, m.right - pw);
        if (inner.bottom > inner.top && inner.right > inner.left) hr_oval(&i, inner);
        hr_op(&o, &o, &i, HR_DIFF);
        ctx_fill(c, &o, penp, penmode);
        hr_free(&o);
        hr_free(&i);
        return;
    }
    HRgn s;
    hr_init(&s);
    hr_oval(&s, m);
    if (kind == 1) ctx_fill(c, &s, penp, penmode);
    else if (kind == 2) ctx_fill(c, &s, bkp, 8);
    else if (kind == 3) { Pat blk = pat_solid_black(); ctx_fill(c, &s, &blk, 10); }
    else ctx_fill(c, &s, fillp, 8);
    hr_free(&s);
}

static void pict_arc_act(DrawCtx *c, Rect m, int start, int arc, int kind, const Pat *penp,
                         const Pat *bkp, const Pat *fillp, int pw, int ph, int penmode) {
    if (kind == 0) {
        int sweep = arc;
        if (sweep > 360) sweep = 360;
        if (sweep < -360) sweep = -360;
        if (sweep == 0) return;
        Point pts[726];
        int n = arc_sample(m, start, sweep, pts, 722);
        for (int i = 0; i + 1 < n; i++)
            ctx_line(c, pts[i].h, pts[i].v, pts[i + 1].h, pts[i + 1].v, pw, ph, penp, penmode);
        if (abs(sweep) >= 360 && n > 2)
            ctx_line(c, pts[n - 1].h, pts[n - 1].v, pts[0].h, pts[0].v, pw, ph, penp, penmode);
        return;
    }
    HRgn s;
    hr_init(&s);
    hr_arc(&s, m, start, arc);
    if (kind == 1) ctx_fill(c, &s, penp, penmode);
    else if (kind == 2) ctx_fill(c, &s, bkp, 8);
    else if (kind == 3) { Pat blk = pat_solid_black(); ctx_fill(c, &s, &blk, 10); }
    else ctx_fill(c, &s, fillp, 8);
    hr_free(&s);
}

static void pict_poly_act(DrawCtx *c, const Point *pts, int n, int kind, const Pat *penp,
                          const Pat *bkp, const Pat *fillp, int pw, int ph, int penmode) {
    if (n < 2) return;
    if (kind == 0) {
        for (int i = 0; i + 1 < n; i++)
            ctx_line(c, pts[i].h, pts[i].v, pts[i + 1].h, pts[i + 1].v, pw, ph, penp, penmode);
        return;
    }
    HRgn s;
    hr_init(&s);
    hr_polygon(&s, pts, n);
    if (kind == 1) ctx_fill(c, &s, penp, penmode);
    else if (kind == 2) ctx_fill(c, &s, bkp, 8);
    else if (kind == 3) { Pat blk = pat_solid_black(); ctx_fill(c, &s, &blk, 10); }
    else ctx_fill(c, &s, fillp, 8);
    hr_free(&s);
}

static void pict_rgn_act(DrawCtx *c, const HRgn *s, int kind, const Pat *penp, const Pat *bkp,
                         const Pat *fillp, int pw, int ph, int penmode) {
    if (kind == 0) {
        int sx = pw > 0 ? pw : 1, sy = ph > 0 ? ph : 1;
        HRgn inner, t, outline;
        hr_init(&inner);
        hr_init(&t);
        hr_init(&outline);
        hr_copy(&inner, s);
        int d[4][2] = {{sx, 0}, {-sx, 0}, {0, sy}, {0, -sy}};
        for (int k = 0; k < 4; k++) {
            hr_copy(&t, s);
            hr_offset(&t, d[k][0], d[k][1]);
            hr_op(&inner, &inner, &t, HR_SECT);
        }
        hr_op(&outline, s, &inner, HR_DIFF);
        ctx_fill(c, &outline, penp, penmode);
        hr_free(&inner);
        hr_free(&t);
        hr_free(&outline);
        return;
    }
    if (kind == 1) ctx_fill(c, s, penp, penmode);
    else if (kind == 2) ctx_fill(c, s, bkp, 8);
    else if (kind == 3) { Pat blk = pat_solid_black(); ctx_fill(c, s, &blk, 10); }
    else ctx_fill(c, s, fillp, 8);
}

static int pict_read_poly(uint32_t p, Rect frame, Rect dst, Point **out, int *out_n) {
    int size = RD16(p);
    *out = NULL;
    *out_n = 0;
    if (size < 10) return size < 2 ? 2 : size;
    int n = (size - 10) / 4;
    if (n > 0) {
        Point *pts = (Point *)malloc(sizeof(Point) * (size_t)n);
        if (pts) {
            for (int i = 0; i < n; i++) {
                Point q = rd_pt(p + 10 + (uint32_t)i * 4);
                q.h = (int16_t)pict_map_h(frame, dst, q.h);
                q.v = (int16_t)pict_map_v(frame, dst, q.v);
                pts[i] = q;
            }
            *out = pts;
            *out_n = n;
        }
    }
    return size;
}

void qd_draw_picture(uint32_t pich, Rect dst) {
    uint32_t base = deref(pich);
    if (!base) return;
    uint32_t size = mm_handle_size(pich);
    if (size < 12) return;
    Rect frame = rd_rect(base + 2);
    uint32_t p = base + 10, end = base + size;
    DrawCtx c;
    ctx_from_port(&c, qd_port());
    c.fg = 0;               /* a picture starts in black on white, whatever the port's colours are */
    c.bk = 0xFFFFFF;
    int v1 = RD16(p) == 0x1101;
    int v2 = RD16(p) == 0x0011;
    if (!v1 && !v2) { rt_warn_once("pictv", "PICT has unknown version %04X", RD16(p)); ctx_free(&c); return; }
    if (v1) p += 2;
    Pat penpat = {0}, bkpat = {0}, fillpat = {0};
    pict_pat_clear(&penpat);
    pict_pat_clear(&bkpat);
    pict_pat_clear(&fillpat);
    memset(penpat.bits, 0xFF, 8);
    memset(fillpat.bits, 0xFF, 8);
    int penw = 1, penh = 1, penmode = 8;
    int txfont = 0, txsize = 12, txface = 0, txmode = 1;
    int32_t spextra = 0;
    int chExtra = 0;
    Point penloc = {0, 0};
    int ov_v = 0, ov_h = 0; /* OvSize Point: vertical (height), horizontal (width) */
    Rect last_rect = mkrect(0, 0, 0, 0);
    int last_start = 0, last_arc = 0;
    Point *last_poly = NULL;
    int last_poly_n = 0;
    HRgn last_rgn;
    hr_init(&last_rgn);
    int have_last_rgn = 0;
    (void)spextra;
    (void)chExtra;
    while (p < end) {
        int op;
        if (v1) {
            op = RD8(p++);
        } else {
            if ((p - base) & 1) {
                if (p >= end) break;
                p++;
            }
            if (p + 2 > end) break;
            op = RD16(p);
            p += 2;
        }
        switch (op) {
        case 0x0000: break;
        case 0x0011: if (p + 2 > end) goto done; p += 2; break;
        case 0x02FF: break;
        case 0x0C00: if (p + 24 > end) goto done; p += 24; break;
        case 0x001E:
            c.hilite = hilite_rgb_default();
            c.hilite_used = 0;
            break;
        case 0x001D: if (p + 6 > end) goto done; c.hilite = rgb_from_mac(p); p += 6; break;
        case 0x001C: WR8(LM_HiliteMode, (uint8_t)(RD8(LM_HiliteMode) & ~HILITE_OFF)); break;
        case 0x001F:
            if (p + 6 > end) goto done;
            c.op[0] = (uint16_t)RD16(p);
            c.op[1] = (uint16_t)RD16(p + 2);
            c.op[2] = (uint16_t)RD16(p + 4);
            p += 6;
            break;
        case 0x0001: { /* Clip region */
            if (p + 2 > end) goto done;
            int rsize = (int16_t)RD16(p);
            if (rsize < 2) rsize = 2;
            if (p + (uint32_t)rsize > end) goto done;
            if (rsize >= 10) {
                uint32_t tmp = mm_new_handle_from(mem + p, (uint32_t)rsize);
                if (tmp) {
                    HRgn in, mapped;
                    hr_init(&in);
                    hr_init(&mapped);
                    hr_from_mac(&in, tmp);
                    mm_dispose_handle(tmp);
                    hr_map(&mapped, &in, frame, dst);
                    hr_op(&c.clip, &c.clip, &mapped, HR_SECT);
                    hr_free(&in);
                    hr_free(&mapped);
                }
            }
            p += (uint32_t)rsize;
            break;
        }
        case 0x0002: if (p + 8 > end) goto done; pict_pat_set_bits(&bkpat, p); p += 8; break;
        case 0x0003: if (p + 2 > end) goto done; txfont = (int16_t)RD16(p); p += 2; break;
        case 0x0004: if (p + 1 > end) goto done; txface = RD8(p); p += 1; break;
        case 0x0005: if (p + 2 > end) goto done; txmode = RD16(p); p += 2; break;
        case 0x0006: if (p + 4 > end) goto done; spextra = (int32_t)RD32(p); p += 4; break;
        case 0x0007:
            if (p + 4 > end) goto done;
            penh = (int16_t)RD16(p);
            penw = (int16_t)RD16(p + 2);
            p += 4;
            break;
        case 0x0008: if (p + 2 > end) goto done; penmode = RD16(p); p += 2; break;
        case 0x0009: if (p + 8 > end) goto done; pict_pat_set_bits(&penpat, p); p += 8; break;
        case 0x000A: if (p + 8 > end) goto done; pict_pat_set_bits(&fillpat, p); p += 8; break;
        case 0x000B:
            if (p + 4 > end) goto done;
            ov_v = (int16_t)RD16(p);
            ov_h = (int16_t)RD16(p + 2);
            p += 4;
            break;
        case 0x000C: if (p + 4 > end) goto done; p += 4; break;
        case 0x000D: if (p + 2 > end) goto done; txsize = (int16_t)RD16(p); p += 2; break;
        case 0x000E: if (p + 4 > end) goto done; c.fg = classic_color((int32_t)RD32(p)); p += 4; break;
        case 0x000F: if (p + 4 > end) goto done; c.bk = classic_color((int32_t)RD32(p)); p += 4; break;
        case 0x0010: if (p + 8 > end) goto done; p += 8; break;
        case 0x0012: {
            uint32_t nxt = p;
            if (!pict_read_pixpat(&bkpat, p, end, &nxt)) goto done;
            p = nxt;
            break;
        }
        case 0x0013: {
            uint32_t nxt = p;
            if (!pict_read_pixpat(&penpat, p, end, &nxt)) goto done;
            p = nxt;
            break;
        }
        case 0x0014: {
            uint32_t nxt = p;
            if (!pict_read_pixpat(&fillpat, p, end, &nxt)) goto done;
            p = nxt;
            break;
        }
        case 0x0015: if (p + 2 > end) goto done; p += 2; break; /* PnLocHFrac */
        case 0x0016: if (p + 2 > end) goto done; chExtra = (int16_t)RD16(p); p += 2; break;
        case 0x0017: case 0x0018: case 0x0019: goto done;
        case 0x001A: if (p + 6 > end) goto done; c.fg = rgb_from_mac(p); p += 6; break;
        case 0x001B: if (p + 6 > end) goto done; c.bk = rgb_from_mac(p); p += 6; break;
        case 0x0020: {
            if (p + 8 > end) goto done;
            int v0 = (int16_t)RD16(p), h0 = (int16_t)RD16(p + 2);
            int v1p = (int16_t)RD16(p + 4), h1p = (int16_t)RD16(p + 6);
            p += 8;
            ctx_line(&c, pict_map_h(frame, dst, h0), pict_map_v(frame, dst, v0),
                     pict_map_h(frame, dst, h1p), pict_map_v(frame, dst, v1p),
                     penw, penh, &penpat, penmode);
            penloc.v = (int16_t)v1p;
            penloc.h = (int16_t)h1p;
            break;
        }
        case 0x0021: {
            if (p + 4 > end) goto done;
            int v1p = (int16_t)RD16(p), h1p = (int16_t)RD16(p + 2);
            p += 4;
            ctx_line(&c, pict_map_h(frame, dst, penloc.h), pict_map_v(frame, dst, penloc.v),
                     pict_map_h(frame, dst, h1p), pict_map_v(frame, dst, v1p),
                     penw, penh, &penpat, penmode);
            penloc.v = (int16_t)v1p;
            penloc.h = (int16_t)h1p;
            break;
        }
        case 0x0022: {
            if (p + 6 > end) goto done;
            Point ps = {(int16_t)RD16(p), (int16_t)RD16(p + 2)};
            int8_t dh = (int8_t)RD8(p + 4), dv = (int8_t)RD8(p + 5);
            p += 6;
            Point np = {(int16_t)(ps.v + dv), (int16_t)(ps.h + dh)};
            ctx_line(&c, pict_map_h(frame, dst, ps.h), pict_map_v(frame, dst, ps.v),
                     pict_map_h(frame, dst, np.h), pict_map_v(frame, dst, np.v),
                     penw, penh, &penpat, penmode);
            penloc = np;
            break;
        }
        case 0x0023: {
            if (p + 2 > end) goto done;
            int8_t dh = (int8_t)RD8(p), dv = (int8_t)RD8(p + 1);
            p += 2;
            Point np = {(int16_t)(penloc.v + dv), (int16_t)(penloc.h + dh)};
            ctx_line(&c, pict_map_h(frame, dst, penloc.h), pict_map_v(frame, dst, penloc.v),
                     pict_map_h(frame, dst, np.h), pict_map_v(frame, dst, np.v),
                     penw, penh, &penpat, penmode);
            penloc = np;
            break;
        }
        case 0x0028: {
            if (p + 5 > end) goto done;
            int16_t v0 = (int16_t)RD16(p), h0 = (int16_t)RD16(p + 2);
            int len = RD8(p + 4);
            if (p + 5 + (uint32_t)len > end) goto done;
            int adv = 0;
            if (len > 0) {
                ctx_draw_text(&c, pict_map_h(frame, dst, h0), pict_map_v(frame, dst, v0),
                              mem + p + 5, len, txfont, txsize, txface, txmode);
                adv = text_width(txfont, txsize, txface, mem + p + 5, len);
            }
            penloc.v = v0;
            penloc.h = (int16_t)(h0 + adv);
            p += 5 + (uint32_t)len;
            break;
        }
        case 0x0029: {
            if (p + 2 > end) goto done;
            int dh = RD8(p), len = RD8(p + 1);
            if (p + 2 + (uint32_t)len > end) goto done;
            int h0 = penloc.h + dh, v0 = penloc.v, adv = 0;
            if (len > 0) {
                ctx_draw_text(&c, pict_map_h(frame, dst, h0), pict_map_v(frame, dst, v0),
                              mem + p + 2, len, txfont, txsize, txface, txmode);
                adv = text_width(txfont, txsize, txface, mem + p + 2, len);
            }
            penloc.h = (int16_t)(h0 + adv);
            p += 2 + (uint32_t)len;
            break;
        }
        case 0x002A: {
            if (p + 2 > end) goto done;
            int dv = RD8(p), len = RD8(p + 1);
            if (p + 2 + (uint32_t)len > end) goto done;
            int h0 = penloc.h, v0 = penloc.v + dv, adv = 0;
            if (len > 0) {
                ctx_draw_text(&c, pict_map_h(frame, dst, h0), pict_map_v(frame, dst, v0),
                              mem + p + 2, len, txfont, txsize, txface, txmode);
                adv = text_width(txfont, txsize, txface, mem + p + 2, len);
            }
            penloc.v = (int16_t)v0;
            penloc.h = (int16_t)(h0 + adv);
            p += 2 + (uint32_t)len;
            break;
        }
        case 0x002B: {
            if (p + 3 > end) goto done;
            int dh = RD8(p), dv = RD8(p + 1), len = RD8(p + 2);
            if (p + 3 + (uint32_t)len > end) goto done;
            int h0 = penloc.h + dh, v0 = penloc.v + dv, adv = 0;
            if (len > 0) {
                ctx_draw_text(&c, pict_map_h(frame, dst, h0), pict_map_v(frame, dst, v0),
                              mem + p + 3, len, txfont, txsize, txface, txmode);
                adv = text_width(txfont, txsize, txface, mem + p + 3, len);
            }
            penloc.v = (int16_t)v0;
            penloc.h = (int16_t)(h0 + adv);
            p += 3 + (uint32_t)len;
            break;
        }
        case 0x002C: {
            if (p + 5 > end) goto done;
            int dl = (int16_t)RD16(p);
            if (dl >= 3 && p + 2 + (uint32_t)dl <= end) p += 2 + (uint32_t)dl;
            else {
                int nl = RD8(p + 4);
                if (p + 5 + (uint32_t)nl > end) goto done;
                p += 5 + (uint32_t)nl;
            }
            break;
        }
        case 0x002D: case 0x002E: case 0x0024: case 0x0025: case 0x0026: case 0x0027: case 0x002F: {
            if (p + 2 > end) goto done;
            int dl = (int16_t)RD16(p);
            if (dl < 0 || p + 2 + (uint32_t)dl > end) goto done;
            p += 2 + (uint32_t)dl;
            break;
        }
        case 0x0030: case 0x0031: case 0x0032: case 0x0033: case 0x0034: {
            if (p + 8 > end) goto done;
            last_rect = rd_rect(p);
            p += 8;
            pict_rect_act(&c, pict_map_rect(frame, dst, last_rect), op - 0x0030, &penpat,
                          &bkpat, &fillpat, penw, penh, penmode);
            break;
        }
        case 0x0035: case 0x0036: case 0x0037:
            if (p + 8 > end) goto done;
            p += 8;
            break;
        case 0x0038: case 0x0039: case 0x003A: case 0x003B: case 0x003C:
            pict_rect_act(&c, pict_map_rect(frame, dst, last_rect), op - 0x0038, &penpat,
                          &bkpat, &fillpat, penw, penh, penmode);
            break;
        case 0x003D: case 0x003E: case 0x003F: break;
        case 0x0040: case 0x0041: case 0x0042: case 0x0043: case 0x0044: {
            if (p + 8 > end) goto done;
            last_rect = rd_rect(p);
            p += 8;
            pict_rrect_act(&c, pict_map_rect(frame, dst, last_rect), ov_h, ov_v,
                           op - 0x0040, &penpat, &bkpat, &fillpat, penw, penh, penmode);
            break;
        }
        case 0x0045: case 0x0046: case 0x0047:
            if (p + 8 > end) goto done;
            p += 8;
            break;
        case 0x0048: case 0x0049: case 0x004A: case 0x004B: case 0x004C:
            pict_rrect_act(&c, pict_map_rect(frame, dst, last_rect), ov_h, ov_v,
                           op - 0x0048, &penpat, &bkpat, &fillpat, penw, penh, penmode);
            break;
        case 0x004D: case 0x004E: case 0x004F: break;
        case 0x0050: case 0x0051: case 0x0052: case 0x0053: case 0x0054: {
            if (p + 8 > end) goto done;
            last_rect = rd_rect(p);
            p += 8;
            pict_oval_act(&c, pict_map_rect(frame, dst, last_rect), op - 0x0050, &penpat,
                          &bkpat, &fillpat, penw, penh, penmode);
            break;
        }
        case 0x0055: case 0x0056: case 0x0057:
            if (p + 8 > end) goto done;
            p += 8;
            break;
        case 0x0058: case 0x0059: case 0x005A: case 0x005B: case 0x005C:
            pict_oval_act(&c, pict_map_rect(frame, dst, last_rect), op - 0x0058, &penpat,
                          &bkpat, &fillpat, penw, penh, penmode);
            break;
        case 0x005D: case 0x005E: case 0x005F: break;
        case 0x0060: case 0x0061: case 0x0062: case 0x0063: case 0x0064: {
            if (p + 12 > end) goto done;
            last_rect = rd_rect(p);
            last_start = (int16_t)RD16(p + 8);
            last_arc = (int16_t)RD16(p + 10);
            p += 12;
            pict_arc_act(&c, pict_map_rect(frame, dst, last_rect), last_start, last_arc,
                         op - 0x0060, &penpat, &bkpat, &fillpat, penw, penh, penmode);
            break;
        }
        case 0x0065: case 0x0066: case 0x0067:
            if (p + 12 > end) goto done;
            p += 12;
            break;
        case 0x0068: case 0x0069: case 0x006A: case 0x006B: case 0x006C: {
            if (p + 4 > end) goto done;
            last_start = (int16_t)RD16(p);
            last_arc = (int16_t)RD16(p + 2);
            p += 4;
            pict_arc_act(&c, pict_map_rect(frame, dst, last_rect), last_start, last_arc,
                         op - 0x0068, &penpat, &bkpat, &fillpat, penw, penh, penmode);
            break;
        }
        case 0x006D: case 0x006E: case 0x006F:
            if (p + 4 > end) goto done;
            p += 4;
            break;
        case 0x0070: case 0x0071: case 0x0072: case 0x0073: case 0x0074: {
            if (p + 2 > end) goto done;
            int psize = (int16_t)RD16(p);
            if (psize < 2) psize = 2;
            if (p + (uint32_t)psize > end) goto done;
            Point *pts = NULL;
            int n = 0;
            if (psize >= 10) {
                int got = pict_read_poly(p, frame, dst, &pts, &n);
                (void)got;
                free(last_poly);
                last_poly = pts;
                last_poly_n = n;
                pts = NULL;
            } else {
                free(last_poly);
                last_poly = NULL;
                last_poly_n = 0;
            }
            if (last_poly && last_poly_n >= 2) {
                /* reusable copy is passed to the action; the action only reads it */
                pict_poly_act(&c, last_poly, last_poly_n, op - 0x0070, &penpat, &bkpat,
                              &fillpat, penw, penh, penmode);
            }
            p += (uint32_t)psize;
            break;
        }
        case 0x0075: case 0x0076: case 0x0077: {
            if (p + 2 > end) goto done;
            int psize = (int16_t)RD16(p);
            if (psize < 2) psize = 2;
            if (p + (uint32_t)psize > end) goto done;
            p += (uint32_t)psize;
            break;
        }
        case 0x0078: case 0x0079: case 0x007A: case 0x007B: case 0x007C:
            if (last_poly && last_poly_n >= 2)
                pict_poly_act(&c, last_poly, last_poly_n, op - 0x0078, &penpat, &bkpat,
                              &fillpat, penw, penh, penmode);
            break;
        case 0x007D: case 0x007E: case 0x007F: break;
        case 0x0080: case 0x0081: case 0x0082: case 0x0083: case 0x0084: {
            if (p + 2 > end) goto done;
            int rsize = (int16_t)RD16(p);
            if (rsize < 10) rsize = rsize < 2 ? 2 : rsize;
            if (p + (uint32_t)rsize > end) goto done;
            HRgn in, mapped;
            hr_init(&in);
            hr_init(&mapped);
            if (rsize >= 10) {
                uint32_t tmp = mm_new_handle_from(mem + p, (uint32_t)rsize);
                if (tmp) {
                    hr_from_mac(&in, tmp);
                    mm_dispose_handle(tmp);
                } else hr_from_rect(&in, mkrect(0, 0, 0, 0));
                hr_map(&mapped, &in, frame, dst);
                hr_copy(&last_rgn, &mapped);
                have_last_rgn = 1;
                pict_rgn_act(&c, &mapped, op - 0x0080, &penpat, &bkpat, &fillpat, penw, penh,
                             penmode);
            }
            hr_free(&in);
            hr_free(&mapped);
            p += (uint32_t)rsize;
            break;
        }
        case 0x0085: case 0x0086: case 0x0087: {
            if (p + 2 > end) goto done;
            int rsize = (int16_t)RD16(p);
            if (rsize < 2) rsize = 2;
            if (p + (uint32_t)rsize > end) goto done;
            p += (uint32_t)rsize;
            break;
        }
        case 0x0088: case 0x0089: case 0x008A: case 0x008B: case 0x008C:
            if (have_last_rgn)
                pict_rgn_act(&c, &last_rgn, op - 0x0088, &penpat, &bkpat, &fillpat, penw, penh,
                             penmode);
            break;
        case 0x008D: case 0x008E: case 0x008F: break;
        case 0x0090: case 0x0091: case 0x0098: case 0x0099: case 0x009A: case 0x009B:
            if (!pict_bits(&c, &p, end, op, frame, dst, NULL)) goto done;
            break;
        case 0x0092: case 0x0093: case 0x0094: case 0x0095: case 0x0096: case 0x0097:
        case 0x009C: case 0x009D: case 0x009E: case 0x009F: {
            if (p + 2 > end) goto done;
            int dl = (int16_t)RD16(p);
            if (dl < 0 || p + 2 + (uint32_t)dl > end) goto done;
            p += 2 + (uint32_t)dl;
            break;
        }
        case 0x00A0: if (p + 2 > end) goto done; p += 2; break;
        case 0x00A1: {
            if (p + 4 > end) goto done;
            int sz = (int16_t)RD16(p + 2);
            if (sz < 0 || p + 4 + (uint32_t)sz > end) goto done;
            p += 4 + (uint32_t)sz;
            break;
        }
        case 0x00A2: case 0x00A3: case 0x00A4: case 0x00A5: case 0x00A6: case 0x00A7:
        case 0x00A8: case 0x00A9: case 0x00AA: case 0x00AB: case 0x00AC: case 0x00AD:
        case 0x00AE: case 0x00AF: {
            if (p + 2 > end) goto done;
            int dl = (int16_t)RD16(p);
            if (dl < 0 || p + 2 + (uint32_t)dl > end) goto done;
            p += 2 + (uint32_t)dl;
            break;
        }
        case 0x00FF: goto done;
        default:
            if (op >= 0x00B0 && op <= 0x00CF) break;
            if (op >= 0x00D0 && op <= 0x00FE) {
                if (p + 4 > end) goto done;
                uint32_t dl = RD32(p);
                if (dl > end - p - 4) goto done;
                p += 4 + dl;
                break;
            }
            if (op >= 0x0100 && op <= 0x7FFF) {
                uint32_t dl = (uint32_t)(op >> 8) * 2u;
                if (dl > end - p) goto done;
                p += dl;
                break;
            }
            if (op >= 0x8000 && op <= 0x80FF) break;
            if (op >= 0x8100) {
                if (p + 4 > end) goto done;
                uint32_t dl = RD32(p);
                if (dl > end - p - 4) goto done;
                p += 4 + dl;
                break;
            }
            if (rt_trace_traps) rt_log("  unsupported PICT opcode %04X at offset %u", op, p - base - (v1 ? 1 : 2));
            rt_warn_once("pictop", "unsupported PICT opcode %04X", op);
            goto done;
        }
        if (op == 0x001C) {
            /* armed by the HiliteMode opcode; the next drawing operation consumes it */
        } else if ((RD8(LM_HiliteMode) & HILITE_OFF) == 0) {
            /* a drawing operation consumed the armed highlight mode */
            WR8(LM_HiliteMode, (uint8_t)(RD8(LM_HiliteMode) | HILITE_OFF));
            c.hilite_used = 0;
        }
    }
done:
    free(last_poly);
    hr_free(&last_rgn);
    pat_free(&penpat);
    pat_free(&bkpat);
    pat_free(&fillpat);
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

static int picrec_active;
static void picrec_rect(int op, Rect r);
static void picrec_pattern_state(int mono_op, int pix_op, uint32_t port, int which);
static void frame_rect_port(Rect r);

static void rect_shape(Rect r, int kind) {
    /* kind: 0 paint, 1 erase, 2 invert, 3 fill, 4 frame */
    static const int ops[5] = {0x0031, 0x0032, 0x0033, 0x0034, 0x0030};
    if (kind < 0 || kind > 4) return;
    if (picrec_active) {
        if (kind == 3) picrec_pattern_state(0x000A, 0x0014, qd_port(), 2);
        picrec_rect(ops[kind], r);
    }
    if (kind == 4) { frame_rect_port(r); return; }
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


/* ---- extended QuickDraw helpers ------------------------------------------------------- */

/* Polygon being defined by OpenPoly/MoveTo/LineTo. */
static int poly_building;
static uint32_t poly_building_h;
static Point poly_pts[4096];
static int poly_npts;

static int poly_read(uint32_t polyh, Point **out_pts, int *out_n) {
    *out_pts = NULL;
    *out_n = 0;
    uint32_t p = polyh ? deref(polyh) : 0;
    if (!p) return 0;
    int size = RD16(p);
    if (size < 10) return 0;
    int n = (size - 10) / 4;
    if (n <= 0) return 0;
    Point *pts = (Point *)malloc(sizeof(Point) * (size_t)n);
    if (!pts) return 0;
    for (int i = 0; i < n; i++) pts[i] = rd_pt(p + 10 + (uint32_t)i * 4);
    *out_pts = pts;
    *out_n = n;
    return n;
}

static void poly_write_points(uint32_t polyh, const Point *pts, int n) {
    if (!polyh) return;
    uint32_t size = 10 + 4 * (uint32_t)n;
    if (mm_set_handle_size(polyh, size) != noErr) return;
    uint32_t p = deref(polyh);
    if (!p) return;
    WR16(p, (uint16_t)size);
    Rect b = mkrect(0, 0, 0, 0);
    if (n > 0) {
        int top = pts[0].v, left = pts[0].h, bottom = pts[0].v, right = pts[0].h;
        for (int i = 1; i < n; i++) {
            if (pts[i].v < top) top = pts[i].v;
            if (pts[i].v > bottom) bottom = pts[i].v;
            if (pts[i].h < left) left = pts[i].h;
            if (pts[i].h > right) right = pts[i].h;
        }
        b = mkrect(top, left, bottom, right);
    }
    wr_rect(p + 2, b);
    for (int i = 0; i < n; i++) wr_pt(p + 10 + (uint32_t)i * 4, pts[i]);
}

static int arc_sample(Rect r, int startAngle, int arcAngle, Point *pts, int maxpts) {
    int cx2 = r.left + r.right, cy2 = r.top + r.bottom;
    int rx2 = r.right - r.left, ry2 = r.bottom - r.top;
    if (rx2 <= 0 || ry2 <= 0 || maxpts < 2) return 0;
    int sweep = arcAngle;
    if (sweep > 360 || sweep < -360) sweep = sweep > 0 ? 360 : -360;
    int nseg = (abs(sweep) + 1) / 2;
    if (abs(sweep) >= 360) nseg = 180;
    if (nseg < 2) nseg = 2;
    if (nseg > maxpts - 1) nseg = maxpts - 1;
    for (int i = 0; i <= nseg; i++) {
        double deg = (double)startAngle + (double)sweep * (double)i / (double)nseg;
        double rad = deg * 3.14159265358979323846 / 180.0;
        pts[i].h = (int16_t)(cx2 / 2.0 + (rx2 / 2.0) * sin(rad));
        pts[i].v = (int16_t)(cy2 / 2.0 - (ry2 / 2.0) * cos(rad));
    }
    return nseg + 1;
}

static void hr_arc(HRgn *out, Rect r, int startAngle, int arcAngle) {
    hr_free(out);
    if (rect_empty(r) || arcAngle == 0) { hr_from_rect(out, mkrect(0, 0, 0, 0)); return; }
    if (abs(arcAngle) >= 360) { hr_oval(out, r); return; }
    Point pts[723];
    pts[0].h = (int16_t)((r.left + r.right) / 2);
    pts[0].v = (int16_t)((r.top + r.bottom) / 2);
    int n = arc_sample(r, startAngle, arcAngle, pts + 1, 721);
    if (n <= 0) { hr_from_rect(out, mkrect(0, 0, 0, 0)); return; }
    hr_polygon(out, pts, n + 1);
}

static void frame_arc_port(Rect r, int startAngle, int arcAngle) {
    uint32_t p = cur_port_checked();
    if ((int16_t)RD16(p + PORT_PNVIS) < 0) return;
    Point pts[723];
    int sweep = abs(arcAngle) >= 360 ? 360 : arcAngle;
    if (sweep == 0) return;
    int n = arc_sample(r, startAngle, sweep, pts, 722);
    if (n < 2) return;
    int pw = (int16_t)RD16(p + PORT_PNSIZE + 2), ph = (int16_t)RD16(p + PORT_PNSIZE);
    DrawCtx c;
    ctx_from_port(&c, p);
    Pat pat = port_pen_pat(p);
    int mode = RD16(p + PORT_PNMODE);
    for (int i = 0; i + 1 < n; i++) ctx_line(&c, pts[i].h, pts[i].v, pts[i + 1].h, pts[i + 1].v, pw, ph, &pat, mode);
    if (abs(arcAngle) >= 360) ctx_line(&c, pts[n - 1].h, pts[n - 1].v, pts[0].h, pts[0].v, pw, ph, &pat, mode);
    pat_free(&pat);
    ctx_free(&c);
}

static void shape_fill_pat(const HRgn *shape, const Pat *pat, int mode) {
    DrawCtx c;
    ctx_from_port(&c, cur_port_checked());
    ctx_fill(&c, shape, pat, mode);
    ctx_free(&c);
}

static void shape_fill_bits(const HRgn *shape, uint32_t pataddr) {
    Pat p = pat_from_bits(pataddr);
    shape_fill_pat(shape, &p, 8);
}

static void shape_fill_pixpat(const HRgn *shape, uint32_t pp) {
    Pat p = pat_from_pixpat(pp);
    shape_fill_pat(shape, &p, 8);
    pat_free(&p);
}

static Point map_point(Point p, Rect src, Rect dst) {
    int sw = src.right - src.left, sh = src.bottom - src.top;
    int dw = dst.right - dst.left, dh = dst.bottom - dst.top;
    Point out = p;
    if (sw) out.h = (int16_t)(dst.left + (int)(((long long)(p.h - src.left) * dw) / sw));
    if (sh) out.v = (int16_t)(dst.top + (int)(((long long)(p.v - src.top) * dh) / sh));
    return out;
}

static Point scale_point(Point p, Rect src, Rect dst) {
    int sw = src.right - src.left, sh = src.bottom - src.top;
    int dw = dst.right - dst.left, dh = dst.bottom - dst.top;
    int w = sw ? (int)(((long long)p.h * dw) / sw) : p.h;
    int h = sh ? (int)(((long long)p.v * dh) / sh) : p.v;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    Point out = {(int16_t)h, (int16_t)w};
    return out;
}

/* ---- seed fills and masks ------------------------------------------------------------ */
static uint8_t bm_get_bit(uint32_t base, int rowBytes, int x, int y) {
    return (uint8_t)((RD8(base + (uint32_t)(y * rowBytes) + (uint32_t)(x >> 3)) >> (7 - (x & 7))) & 1);
}

static void bm_put_bit(uint32_t base, int rowBytes, int x, int y, int bit) {
    uint32_t a = base + (uint32_t)(y * rowBytes) + (uint32_t)(x >> 3);
    int sh = 7 - (x & 7);
    uint8_t v = RD8(a);
    v = (uint8_t)((v & ~(1u << sh)) | ((bit ? 1u : 0u) << sh));
    WR8(a, v);
}

static uint8_t *bm_read_grid(uint32_t base, int rowBytes, int x0, int y0, int w, int h) {
    uint8_t *g = (uint8_t *)malloc((size_t)w * (size_t)h);
    if (!g) return NULL;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) g[y * w + x] = bm_get_bit(base, rowBytes, x0 + x, y0 + y);
    return g;
}

/* SeedFill fills the connected region of white (0) pixels containing the seed. */
static void seed_fill_region(const uint8_t *src, int w, int h, int sx, int sy, uint8_t *out) {
    memset(out, 0, (size_t)w * (size_t)h);
    if (sx < 0 || sx >= w || sy < 0 || sy >= h) return;
    if (src[sy * w + sx] != 0) return;
    const uint8_t target = 0;
    int *queue = (int *)malloc(sizeof(int) * (size_t)w * (size_t)h);
    if (!queue) return;
    int head = 0, tail = 0;
    queue[tail++] = sy * w + sx;
    out[sy * w + sx] = 1;
    while (head < tail) {
        int idx = queue[head++];
        int x = idx % w, y = idx / w;
        static const int dx[4] = {1, -1, 0, 0}, dy[4] = {0, 0, 1, -1};
        for (int k = 0; k < 4; k++) {
            int nx = x + dx[k], ny = y + dy[k];
            if (nx < 0 || nx >= w || ny < 0 || ny >= h) continue;
            int ni = ny * w + nx;
            if (out[ni] || src[ni] != target) continue;
            out[ni] = 1;
            queue[tail++] = ni;
        }
    }
    free(queue);
}

/* CalcMask: 1 where paint could not reach from the border through white (0) pixels. */
static void calc_mask_grid(const uint8_t *src, int w, int h, uint8_t *out) {
    uint8_t *reach = (uint8_t *)calloc((size_t)w * (size_t)h, 1);
    int *queue = (int *)malloc(sizeof(int) * (size_t)w * (size_t)h);
    if (!reach || !queue) { free(reach); free(queue); for (int i = 0; i < w * h; i++) out[i] = 1; return; }
    int head = 0, tail = 0;
#define PUSH_REACH(ix, iy) do { int _i = (iy) * w + (ix); if (!reach[_i] && !src[_i]) { reach[_i] = 1; queue[tail++] = _i; } } while (0)
    for (int x = 0; x < w; x++) { PUSH_REACH(x, 0); PUSH_REACH(x, h - 1); }
    for (int y = 0; y < h; y++) { PUSH_REACH(0, y); PUSH_REACH(w - 1, y); }
    while (head < tail) {
        int idx = queue[head++];
        int x = idx % w, y = idx / w;
        if (x + 1 < w) PUSH_REACH(x + 1, y);
        if (x > 0) PUSH_REACH(x - 1, y);
        if (y + 1 < h) PUSH_REACH(x, y + 1);
        if (y > 0) PUSH_REACH(x, y - 1);
    }
#undef PUSH_REACH
    for (int i = 0; i < w * h; i++) out[i] = reach[i] ? 0 : 1;
    free(reach);
    free(queue);
}

/* ---- picture recording --------------------------------------------------------------- */
#define PICREC_OK 1
static uint32_t picrec_handle;
static uint8_t *picrec_buf;
static size_t picrec_len, picrec_cap;
static size_t picrec_readpos;

static void picrec_reserve(size_t extra) {
    if (picrec_len + extra <= picrec_cap) return;
    size_t cap = picrec_cap ? picrec_cap : 4096;
    while (cap < picrec_len + extra) cap *= 2;
    uint8_t *b = (uint8_t *)realloc(picrec_buf, cap);
    if (!b) { rt_fatal("picture recording out of memory"); return; }
    picrec_buf = b;
    picrec_cap = cap;
}

static void picrec_bytes(const void *d, size_t n) {
    if (!n) return;
    picrec_reserve(n);
    memcpy(picrec_buf + picrec_len, d, n);
    picrec_len += n;
}

static void picrec_u8(uint8_t v) { picrec_bytes(&v, 1); }
static void picrec_u16(uint16_t v) {
    uint8_t b[2] = {(uint8_t)(v >> 8), (uint8_t)v};
    picrec_bytes(b, 2);
}
static void picrec_u32(uint32_t v) {
    uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
    picrec_bytes(b, 4);
}
static void picrec_align(void) { if (picrec_len & 1) picrec_u8(0); }
static void picrec_op(int op) { picrec_align(); picrec_u16((uint16_t)op); }
static void picrec_word(int op, int v) { picrec_op(op); picrec_u16((uint16_t)v); }
static void picrec_byte(int op, int v) { picrec_op(op); picrec_u8((uint8_t)v); }
static void picrec_long(int op, uint32_t v) { picrec_op(op); picrec_u32(v); }

static void picrec_rect_data(Rect r) {
    picrec_u16((uint16_t)r.top); picrec_u16((uint16_t)r.left);
    picrec_u16((uint16_t)r.bottom); picrec_u16((uint16_t)r.right);
}
static void picrec_rect(int op, Rect r) { picrec_op(op); picrec_rect_data(r); }
static void picrec_rrect(int op, Rect r, int ow, int oh) {
    /* RRect opcodes carry only a Rect; the oval size comes from the OvSize state opcode. */
    picrec_op(0x000B);
    picrec_u16((uint16_t)oh);
    picrec_u16((uint16_t)ow);
    picrec_op(op);
    picrec_rect_data(r);
}
static void picrec_oval(int op, Rect r) { picrec_op(op); picrec_rect_data(r); }
static void picrec_arc(int op, Rect r, int startAngle, int arcAngle) {
    picrec_op(op);
    picrec_rect_data(r);
    picrec_u16((uint16_t)startAngle);
    picrec_u16((uint16_t)arcAngle);
}
static void picrec_handle_data(int op, uint32_t h) {
    picrec_op(op);
    uint32_t p = h ? deref(h) : 0;
    if (p) {
        int size = RD16(p);
        if (size > 10) picrec_bytes(mem + p, (size_t)size);
        else picrec_u16(10);
    } else {
        picrec_u16(10);
    }
}
static void picrec_text(int h, int v, const uint8_t *s, int n) {
    if (!picrec_active) return;
    for (int i = 0; i < n;) {
        int c = n - i;
        if (c > 255) c = 255;
        picrec_op(0x0028);
        picrec_u16((uint16_t)v); picrec_u16((uint16_t)h);
        picrec_u8((uint8_t)c);
        picrec_bytes(s + i, (size_t)c);
        int adv = port_text_width(qd_port(), s + i, c);
        i += c;
        if (i < n) h += adv;
    }
}

static void port_pattern_bits(uint32_t port, int which, uint8_t bits[8]) {
    if (port_is_color(port)) {
        uint32_t pp = RD32(port + (which == 0 ? CPORT_PNPIXPAT : which == 1 ? CPORT_BKPIXPAT : CPORT_FILLPIXPAT));
        uint32_t r = deref(pp);
        if (r) { memcpy(bits, mem + r + 20, 8); return; }
        memset(bits, which == 1 ? 0 : 0xFF, 8);
        return;
    }
    uint32_t a = port + (which == 0 ? PORT_PNPAT : which == 1 ? PORT_BKPAT : PORT_FILLPAT);
    for (int i = 0; i < 8; i++) bits[i] = RD8(a + (uint32_t)i);
}

static uint32_t port_pattern_pixpat(uint32_t port, int which) {
    if (!port_is_color(port)) return 0;
    return RD32(port + (which == 0 ? CPORT_PNPIXPAT : which == 1 ? CPORT_BKPIXPAT : CPORT_FILLPIXPAT));
}

/* Serialize a PixPat as a PICT pixel-pattern opcode (Listing A-1). Monochrome
 * patterns fall back to the matching old-style pattern opcode. */
static void picrec_pixpat_op(int mono_op, int pix_op, uint32_t pp) {
    uint32_t r = pp ? deref(pp) : 0;
    int type = r ? (int16_t)RD16(r) : 0;
    if (r && type == 1) {
        uint32_t pmh = RD32(r + 2), datah = RD32(r + 6);
        uint32_t pm = pmh ? deref(pmh) : 0;
        uint32_t datap = datah ? deref(datah) : 0;
        int rb = pm ? (RD16(pm + 4) & 0x3FFF) : 0;
        Rect bounds = pm ? rd_rect(pm + 6) : mkrect(0, 0, 0, 0);
        int w = bounds.right - bounds.left, h = bounds.bottom - bounds.top;
        if (pm && datap && mm_is_handle(datah) && rb > 0 && w > 0 && h > 0 && w <= 256 && h <= 256 &&
            (uint64_t)rb * (uint64_t)h <= mm_handle_size(datah)) {
            uint8_t pmi[46];
            memcpy(pmi, mem + pm + 4, 46);
            pmi[12] = 0; pmi[13] = 1;             /* packType 1: no packing */
            pmi[14] = pmi[15] = pmi[16] = pmi[17] = 0; /* packSize */
            pmi[38] = pmi[39] = pmi[40] = pmi[41] = 0; /* pmTable follows as a ColorTable */
            picrec_op(pix_op);
            picrec_u16(1);
            for (int i = 0; i < 8; i++) picrec_u8(RD8(r + 20 + (uint32_t)i));
            picrec_bytes(pmi, 46);
            uint32_t cth = RD32(pm + 42);
            uint32_t ctp = cth ? deref(cth) : 0;
            uint32_t csz = cth ? mm_handle_size(cth) : 0;
            uint8_t ct[8 + 8 * 256];
            memset(ct, 0, sizeof ct);
            ct[6] = ct[7] = 0xFF; /* empty ColorTable: size field -1 */
            uint32_t ctwrite = 8;
            if (ctp && csz >= 8) {
                int n = (int16_t)RD16(ctp + 6);
                if (n >= 0 && n < 256 && csz >= 8 + 8u * (uint32_t)(n + 1)) {
                    ctwrite = 8 + 8u * (uint32_t)(n + 1);
                    memcpy(ct, mem + ctp, ctwrite);
                }
            }
            picrec_bytes(ct, ctwrite);
            size_t total = (size_t)rb * (size_t)h;
            picrec_bytes(mem + datap, total);
            return;
        }
    } else if (r && type == 2) {
        uint32_t maph = RD32(r + 2);
        uint32_t map = maph ? deref(maph) : 0;
        picrec_op(pix_op);
        picrec_u16(2);
        for (int i = 0; i < 8; i++) picrec_u8(RD8(r + 20 + (uint32_t)i));
        if (map) for (int i = 0; i < 6; i++) picrec_u8(RD8(map + (uint32_t)i));
        else for (int i = 0; i < 6; i++) picrec_u8(0);
        return;
    }
    picrec_op(mono_op);
    for (int i = 0; i < 8; i++) picrec_u8(r ? RD8(r + 20 + (uint32_t)i) : 0);
}

static void picrec_pattern_state(int mono_op, int pix_op, uint32_t port, int which) {
    if (port_is_color(port)) {
        picrec_pixpat_op(mono_op, pix_op, port_pattern_pixpat(port, which));
    } else {
        uint8_t bits[8];
        port_pattern_bits(port, which, bits);
        picrec_op(mono_op);
        picrec_bytes(bits, 8);
    }
}

static void rgb_mac_bytes(uint32_t rgb, uint8_t out[6]) {
    out[0] = out[1] = (uint8_t)(rgb >> 16);
    out[2] = out[3] = (uint8_t)(rgb >> 8);
    out[4] = out[5] = (uint8_t)rgb;
}

static void picrec_emit_initial_state(void) {
    uint32_t port = qd_port();
    if (!port) return;
    uint8_t rgb[6];
    picrec_op(0x0007);
    picrec_u16(RD16(port + PORT_PNSIZE)); picrec_u16(RD16(port + PORT_PNSIZE + 2));
    picrec_word(0x0008, RD16(port + PORT_PNMODE));
    picrec_pattern_state(0x0009, 0x0013, port, 0);
    picrec_pattern_state(0x0002, 0x0012, port, 1);
    picrec_pattern_state(0x000A, 0x0014, port, 2);
    rgb_mac_bytes(port_fg(port), rgb); picrec_op(0x001A); picrec_bytes(rgb, 6);
    rgb_mac_bytes(port_bk(port), rgb); picrec_op(0x001B); picrec_bytes(rgb, 6);
    picrec_word(0x0003, RD16(port + PORT_TXFONT));
    picrec_byte(0x0004, RD8(port + PORT_TXFACE));
    picrec_word(0x000D, RD16(port + PORT_TXSIZE));
    picrec_word(0x0005, RD16(port + PORT_TXMODE));
    picrec_long(0x0006, RD32(port + PORT_SPEXTRA));
    picrec_word(0x0015, port_is_color(port) ? RD16(port + CPORT_PNLOCFRAC) : 0x8000);
    picrec_word(0x0016, port_is_color(port) ? RD16(port + CPORT_CHEXTRA) : 0);
    /* HiliteColor */
    picrec_op(0x001D);
    int have_hilite = 0;
    if (port_is_color(port)) {
        uint32_t gv = deref(RD32(port + 8));
        if (gv && (RD16(gv + 6) | RD16(gv + 8) | RD16(gv + 10))) {
            for (int i = 0; i < 6; i++) picrec_u8(RD8(gv + 6 + (uint32_t)i));
            have_hilite = 1;
        }
    }
    if (!have_hilite) {
        rgb_mac_bytes(hilite_rgb_default(), rgb);
        picrec_bytes(rgb, 6);
    }
    /* OpColor */
    picrec_op(0x001F);
    int have_op = 0;
    if (port_is_color(port)) {
        uint32_t gv = deref(RD32(port + 8));
        if (gv) {
            for (int i = 0; i < 6; i++) picrec_u8(RD8(gv + (uint32_t)i));
            have_op = 1;
        }
    }
    if (!have_op) for (int i = 0; i < 6; i++) picrec_u8(0);
}

static uint32_t picrec_begin(Rect frame, int extended, uint32_t hRes, uint32_t vRes) {
    free(picrec_buf);
    picrec_buf = NULL;
    picrec_len = picrec_cap = 0;
    picrec_readpos = 0;
    picrec_reserve(4096);
    memset(picrec_buf, 0, 10);
    picrec_len = 10;
    uint8_t fb[8];
    fb[0] = (uint8_t)(frame.top >> 8); fb[1] = (uint8_t)frame.top;
    fb[2] = (uint8_t)(frame.left >> 8); fb[3] = (uint8_t)frame.left;
    fb[4] = (uint8_t)(frame.bottom >> 8); fb[5] = (uint8_t)frame.bottom;
    fb[6] = (uint8_t)(frame.right >> 8); fb[7] = (uint8_t)frame.right;
    memcpy(picrec_buf + 2, fb, 8);
    picrec_handle = mm_new_handle(10);
    picrec_active = 1;
    picrec_op(0x0011); picrec_u16(0x02FF);
    picrec_op(0x0C00);
    picrec_u16(extended ? 0xFFFE : 0xFFFF);
    picrec_u16(0);
    if (extended) {
        picrec_u32(hRes); picrec_u32(vRes);
        picrec_bytes(fb, 8);
    } else {
        /* version 2 header: fixed-point bounding box at 72 dpi */
        picrec_u32((uint32_t)(uint16_t)frame.top << 16);
        picrec_u32((uint32_t)(uint16_t)frame.left << 16);
        picrec_u32((uint32_t)(uint16_t)frame.bottom << 16);
        picrec_u32((uint32_t)(uint16_t)frame.right << 16);
    }
    picrec_u32(0);
    picrec_op(0x001E); /* DefHilite */
    picrec_emit_initial_state();
    return picrec_handle;
}

static void picrec_end(void) {
    if (!picrec_active) return;
    picrec_op(0x00FF);
    if (mm_set_handle_size(picrec_handle, (uint32_t)picrec_len) == noErr) {
        uint32_t p = deref(picrec_handle);
        if (p) {
            memcpy(mem + p, picrec_buf, picrec_len);
            WR16(p, (uint16_t)picrec_len);
        }
    }
    picrec_active = 0;
    free(picrec_buf);
    picrec_buf = NULL;
    picrec_len = picrec_cap = 0;
}

int qd_pict_recording(void) { return picrec_active; }
void qd_pict_text(int h, int v, const uint8_t *s, int n) {
    if (picrec_active) picrec_text(h, v, s, n);
}
void qd_pict_text_word(int op, int value) { if (picrec_active) picrec_word(op, value); }
void qd_pict_text_byte(int op, int value) { if (picrec_active) picrec_byte(op, value); }
void qd_pict_text_long(int op, uint32_t value) { if (picrec_active) picrec_long(op, value); }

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
    qd_init_lowmem_colors();
    if (!(RD16(LM_HiliteRGB) | RD16(LM_HiliteRGB + 2) | RD16(LM_HiliteRGB + 4))) {
        WR16(LM_HiliteRGB, 0xFFFF);
        WR16(LM_HiliteRGB + 2, 0xFFFF);
        WR16(LM_HiliteRGB + 4, 0x0000);
    }
    WR8(LM_HiliteMode, 0xFF);
    /* arrow cursor at g-108 (68 bytes) left zero except hotspot */
    qd_write_screen_bits(g);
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
    if (p) port_close(p);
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

/* SetPortBits(bm: BitMap): copy a caller's BitMap record into the current port. */
void t_SetPortBits(uint32_t op) {
    (void)op;
    uint32_t bm = pop_l();
    uint32_t port = cur_port_checked();
    if (!bm) return;
    uint32_t bp = bm & ADDR_MASK;
    if (port_is_color(port)) {
        uint32_t pm = deref(RD32(port + CPORT_PIXMAP));
        if (pm) memcpy(mem + (pm & ADDR_MASK), mem + bp, 14);
    } else {
        memcpy(mem + ((port + 2) & ADDR_MASK), mem + bp, 14);
    }
}

/* PortSize(width, height): resize the current port rectangle keeping its top-left corner. */
void t_PortSize(uint32_t op) {
    (void)op;
    int16_t height = pop_w(), width = pop_w();
    uint32_t port = cur_port_checked();
    Rect pr = port_rect(port);
    wr_rect(port + PORT_RECT, mkrect(pr.top, pr.left, (int16_t)(pr.top + height), (int16_t)(pr.left + width)));
}

static void picrec_rgn_data(uint32_t rgnh) {
    uint32_t p = rgnh ? deref(rgnh) : 0;
    if (p) {
        int size = RD16(p);
        if (size < 10) size = 10;
        picrec_bytes(mem + p, (size_t)size);
    } else {
        uint8_t empty[10] = {0, 10, 0, 0, 0, 0, 0, 0, 0, 0};
        picrec_bytes(empty, 10);
    }
}
void t_ClipRect(uint32_t op) {
    (void)op;
    uint32_t p = cur_port_checked();
    rgn_set_rect(RD32(p + PORT_CLIP), rd_rect(pop_l()));
    if (picrec_active) { picrec_op(0x0001); picrec_rgn_data(RD32(p + PORT_CLIP)); }
}
void t_SetClip(uint32_t op) {
    (void)op;
    uint32_t p = cur_port_checked();
    rgn_copy(pop_l(), RD32(p + PORT_CLIP));
    if (picrec_active) { picrec_op(0x0001); picrec_rgn_data(RD32(p + PORT_CLIP)); }
}
void t_GetClip(uint32_t op) { (void)op; rgn_copy(RD32(cur_port_checked() + PORT_CLIP), pop_l()); }

void t_ForeColor(uint32_t op) {
    (void)op;
    int32_t c = (int32_t)pop_l();
    uint32_t p = cur_port_checked();
    WR32(p + PORT_FGCOLOR, (uint32_t)c);
    port_set_rgb_fg(p, classic_color(c));
    if (picrec_active) {
        uint8_t rgb[6];
        rgb_mac_bytes(classic_color(c), rgb);
        picrec_op(0x001A);
        picrec_bytes(rgb, 6);
    }
}
void t_BackColor(uint32_t op) {
    (void)op;
    int32_t c = (int32_t)pop_l();
    uint32_t p = cur_port_checked();
    WR32(p + PORT_BKCOLOR, (uint32_t)c);
    port_set_rgb_bk(p, classic_color(c));
    if (picrec_active) {
        uint8_t rgb[6];
        rgb_mac_bytes(classic_color(c), rgb);
        picrec_op(0x001B);
        picrec_bytes(rgb, 6);
    }
}
void t_RGBForeColor(uint32_t op) {
    (void)op;
    uint32_t c = pop_l(), p = cur_port_checked();
    if (port_is_color(p)) memcpy(mem + p + CPORT_RGBFG, mem + c, 6);
    if (picrec_active && c) { picrec_op(0x001A); for (int i = 0; i < 6; i++) picrec_u8(RD8(c + (uint32_t)i)); }
}
void t_RGBBackColor(uint32_t op) {
    (void)op;
    uint32_t c = pop_l(), p = cur_port_checked();
    if (port_is_color(p)) memcpy(mem + p + CPORT_RGBBK, mem + c, 6);
    if (picrec_active && c) { picrec_op(0x001B); for (int i = 0; i < 6; i++) picrec_u8(RD8(c + (uint32_t)i)); }
}
void t_GetForeColor(uint32_t op) { (void)op; rgb_to_mac(port_fg(cur_port_checked()), pop_l()); }
void t_GetBackColor(uint32_t op) { (void)op; rgb_to_mac(port_bk(cur_port_checked()), pop_l()); }

/* pen */
void t_PenPat(uint32_t op) {
    (void)op;
    uint32_t pat = pop_l(), p = cur_port_checked();
    if (port_is_color(p)) set_pixpat_bw(RD32(p + CPORT_PNPIXPAT), pat);
    else for (int i = 0; i < 8; i++) WR8(p + PORT_PNPAT + i, RD8(pat + i));
    if (picrec_active) { picrec_op(0x0009); for (int i = 0; i < 8; i++) picrec_u8(RD8(pat + (uint32_t)i)); }
}
void t_BackPat(uint32_t op) {
    (void)op;
    uint32_t pat = pop_l(), p = cur_port_checked();
    if (port_is_color(p)) set_pixpat_bw(RD32(p + CPORT_BKPIXPAT), pat);
    else for (int i = 0; i < 8; i++) WR8(p + PORT_BKPAT + i, RD8(pat + i));
    if (picrec_active) { picrec_op(0x0002); for (int i = 0; i < 8; i++) picrec_u8(RD8(pat + (uint32_t)i)); }
}
void t_PenPixPat(uint32_t op) {
    (void)op;
    uint32_t pp = pop_l(), p = cur_port_checked();
    if (port_is_color(p)) WR32(p + CPORT_PNPIXPAT, pp);
    else {
        Pat x = pat_from_pixpat(pp);
        for (int i = 0; i < 8; i++) WR8(p + PORT_PNPAT + i, x.bits[i]);
        pat_free(&x);
    }
    if (picrec_active) picrec_pixpat_op(0x0009, 0x0013, pp);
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
    if (picrec_active) picrec_pixpat_op(0x0002, 0x0012, pp);
}
void t_PenMode(uint32_t op) {
    (void)op;
    int16_t v = pop_w();
    WR16(cur_port_checked() + PORT_PNMODE, (uint16_t)v);
    if (picrec_active) picrec_word(0x0008, v);
}
void t_PenSize(uint32_t op) {
    (void)op;
    int16_t v = pop_w(), h = pop_w();
    uint32_t p = cur_port_checked();
    WR16(p + PORT_PNSIZE, (uint16_t)v);
    WR16(p + PORT_PNSIZE + 2, (uint16_t)h);
    if (picrec_active) {
        picrec_op(0x0007);
        picrec_u16((uint16_t)v);
        picrec_u16((uint16_t)h);
    }
}
void t_PenNormal(uint32_t op) {
    (void)op;
    uint32_t p = cur_port_checked();
    WR32(p + PORT_PNSIZE, 0x00010001);
    WR16(p + PORT_PNMODE, 8);
    static const uint8_t black[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    if (port_is_color(p)) { uint32_t pp = RD32(p + CPORT_PNPIXPAT); if (deref(pp)) { WR16(deref(pp), 0); for (int i = 0; i < 8; i++) WR8(deref(pp) + 20 + i, 0xFF); } }
    else for (int i = 0; i < 8; i++) WR8(p + PORT_PNPAT + i, black[i]);
    if (picrec_active) {
        picrec_op(0x0007); picrec_u16(1); picrec_u16(1);
        picrec_word(0x0008, 8);
        picrec_op(0x0009); picrec_bytes(black, 8);
    }
}
void t_HidePen(uint32_t op) { (void)op; uint32_t p = cur_port_checked(); WR16(p + PORT_PNVIS, RD16(p + PORT_PNVIS) - 1); }
void t_ShowPen(uint32_t op) { (void)op; uint32_t p = cur_port_checked(); WR16(p + PORT_PNVIS, RD16(p + PORT_PNVIS) + 1); }
void t_MoveTo(uint32_t op) {
    (void)op;
    int16_t v = pop_w(), h = pop_w();
    uint32_t p = cur_port_checked();
    WR16(p + PORT_PNLOC, (uint16_t)v);
    WR16(p + PORT_PNLOC + 2, (uint16_t)h);
    if (poly_building) {
        poly_pts[0] = (Point){(int16_t)v, (int16_t)h};
        poly_npts = 1;
    } else if (rgn_open_flag) {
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
    if (poly_building) {
        if (poly_npts == 0) {
            poly_pts[0].h = (int16_t)h0; poly_pts[0].v = (int16_t)v0;
            poly_npts = 1;
        }
        if (poly_npts < 4096) {
            poly_pts[poly_npts].h = (int16_t)h;
            poly_pts[poly_npts].v = (int16_t)v;
            poly_npts++;
        }
        WR16(p + PORT_PNLOC, (uint16_t)v);
        WR16(p + PORT_PNLOC + 2, (uint16_t)h);
        return;
    }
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
    if (picrec_active) {
        picrec_op(0x0020);
        picrec_u16((uint16_t)v0); picrec_u16((uint16_t)h0);
        picrec_u16((uint16_t)v); picrec_u16((uint16_t)h);
        WR16(p + PORT_PNLOC, (uint16_t)v);
        WR16(p + PORT_PNLOC + 2, (uint16_t)h);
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

/* DeltaPoint(ptA, ptB) returns ptA - ptB packed as a Point (vertical high word, horizontal low word). */
void t_DeltaPoint(uint32_t op) {
    (void)op;
    Point b = pt_from_l(pop_l()), a = pt_from_l(pop_l());
    Point d = {(int16_t)(a.v - b.v), (int16_t)(a.h - b.h)};
    ret_l(pt_to_l(d));
}

/* shapes */
void t_FrameRect(uint32_t op) {
    (void)op;
    Rect r = rd_rect(pop_l());
    if (picrec_active) { picrec_rect(0x0030, r); }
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
    if (picrec_active) {
        picrec_op(0x000A);
        for (int i = 0; i < 8; i++) picrec_u8(RD8(pat + (uint32_t)i));
        picrec_rect(0x0034, r);
    }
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
    if (picrec_active) {
        picrec_pixpat_op(0x000A, 0x0014, pp);
        picrec_rect(0x0034, r);
    }
    Pat p = pat_from_pixpat(pp);
    DrawCtx c;
    ctx_from_port(&c, cur_port_checked());
    ctx_fill_rect(&c, r, &p, 8);
    pat_free(&p);
    ctx_free(&c);
}
static void frame_oval_port(Rect r) {
    uint32_t p = cur_port_checked();
    int pw = (int16_t)RD16(p + PORT_PNSIZE + 2), ph = (int16_t)RD16(p + PORT_PNSIZE);
    if (pw <= 0 || ph <= 0) return;
    HRgn o, i;
    hr_init(&o);
    hr_init(&i);
    hr_oval(&o, r);
    hr_oval(&i, mkrect(r.top + ph, r.left + pw, r.bottom - ph, r.right - pw));
    hr_op(&o, &o, &i, HR_DIFF);
    port_fill_shape(&o, 0);
    hr_free(&o);
    hr_free(&i);
}
static void oval_shape(Rect r, int kind) {
    static const int ops[5] = {0x0051, 0x0052, 0x0053, 0x0054, 0x0050};
    if (kind < 0 || kind > 4) return;
    if (picrec_active) {
        if (kind == 3) picrec_pattern_state(0x000A, 0x0014, qd_port(), 2);
        picrec_oval(ops[kind], r);
    }
    if (kind == 4) {
        if (rgn_open_flag) {
            HRgn s; hr_init(&s); hr_oval(&s, r); rgn_open_add(&s); hr_free(&s);
            return;
        }
        frame_oval_port(r);
        return;
    }
    HRgn s;
    hr_init(&s);
    hr_oval(&s, r);
    port_fill_shape(&s, kind);
    hr_free(&s);
}
void t_FrameOval(uint32_t op) { (void)op; oval_shape(rd_rect(pop_l()), 4); }
void t_PaintOval(uint32_t op) { (void)op; oval_shape(rd_rect(pop_l()), 0); }
void t_EraseOval(uint32_t op) { (void)op; oval_shape(rd_rect(pop_l()), 1); }
void t_InvertOval(uint32_t op) { (void)op; oval_shape(rd_rect(pop_l()), 2); }
static void rrect_apply(Rect r, int ow, int oh, int kind) {
    if (kind < 0 || kind > 4) return;
    if (picrec_active) {
        static const int ops[5] = {0x0041, 0x0042, 0x0043, 0x0044, 0x0040};
        if (kind == 3) picrec_pattern_state(0x000A, 0x0014, qd_port(), 2);
        picrec_rrect(ops[kind], r, ow, oh);
    }
    if (rgn_open_flag && kind == 4) {
        HRgn s; hr_init(&s); hr_round_rect(&s, r, ow, oh); rgn_open_add(&s); hr_free(&s);
        return;
    }
    HRgn s;
    hr_init(&s);
    hr_round_rect(&s, r, ow, oh);
    if (kind == 4) {
        uint32_t p = cur_port_checked();
        int pw = (int16_t)RD16(p + PORT_PNSIZE + 2), ph = (int16_t)RD16(p + PORT_PNSIZE);
        if (pw > 0 && ph > 0) {
            HRgn i;
            hr_init(&i);
            hr_round_rect(&i, mkrect(r.top + ph, r.left + pw, r.bottom - ph, r.right - pw), ow - 2 * pw, oh - 2 * ph);
            hr_op(&s, &s, &i, HR_DIFF);
            hr_free(&i);
            port_fill_shape(&s, 0);
        }
    } else {
        port_fill_shape(&s, kind);
    }
    hr_free(&s);
}
static void rrect_shape(int kind) {
    int16_t oh = pop_w(), ow = pop_w();
    Rect r = rd_rect(pop_l());
    rrect_apply(r, ow, oh, kind);
}
void t_FrameRoundRect(uint32_t op) { (void)op; rrect_shape(4); }
void t_PaintRoundRect(uint32_t op) { (void)op; rrect_shape(0); }
void t_EraseRoundRect(uint32_t op) { (void)op; rrect_shape(1); }
void t_InvertRoundRect(uint32_t op) { (void)op; rrect_shape(2); }
static void rgn_apply(uint32_t h, int kind) {
    if (kind < 0 || kind > 4) return;
    if (picrec_active) {
        static const int ops[5] = {0x0081, 0x0082, 0x0083, 0x0084, 0x0080};
        if (kind == 3) picrec_pattern_state(0x000A, 0x0014, qd_port(), 2);
        picrec_handle_data(ops[kind], h);
    }
    if (kind == 4) {
        HRgn s;
        hr_init(&s);
        hr_from_mac(&s, h);
        if (rgn_open_flag) {
            rgn_open_add(&s);
        } else {
            uint32_t p = cur_port_checked();
            int pw = (int16_t)RD16(p + PORT_PNSIZE + 2), ph = (int16_t)RD16(p + PORT_PNSIZE);
            if (pw > 0 && ph > 0) {
                HRgn i;
                hr_init(&i);
                hr_copy(&i, &s);
                hr_inset(&i, pw, ph);
                hr_op(&s, &s, &i, HR_DIFF);
                port_fill_shape(&s, 0);
                hr_free(&i);
            }
        }
        hr_free(&s);
        return;
    }
    HRgn s;
    hr_init(&s);
    hr_from_mac(&s, h);
    port_fill_shape(&s, kind);
    hr_free(&s);
}
static void rgn_shape(int kind) {
    uint32_t h = pop_l();
    rgn_apply(h, kind);
}
void t_PaintRgn(uint32_t op) { (void)op; rgn_shape(0); }
void t_EraseRgn(uint32_t op) { (void)op; rgn_shape(1); }
void t_InvertRgn(uint32_t op) { (void)op; rgn_shape(2); }
void t_FillRgn(uint32_t op) {
    (void)op;
    uint32_t pat = pop_l(), h = pop_l();
    if (picrec_active) {
        picrec_op(0x000A);
        for (int i = 0; i < 8; i++) picrec_u8(RD8(pat + (uint32_t)i));
        picrec_handle_data(0x0084, h);
    }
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
    rgn_shape(4);
}

static int graf_verb_kind(int16_t verb) {
    switch (verb) {
    case 0: return 4; /* frame */
    case 1: return 0; /* paint */
    case 2: return 1; /* erase */
    case 3: return 2; /* invert */
    case 4: return 3; /* fill */
    default: return -1;
    }
}
void t_StdLine(uint32_t op) {
    (void)op;
    Point p = pt_from_l(pop_l());
    line_to(p.h, p.v);
}
void t_StdRect(uint32_t op) {
    (void)op;
    Rect r = rd_rect(pop_l());
    int verb = pop_w();
    int k = graf_verb_kind((int16_t)verb);
    if (k >= 0) rect_shape(r, k);
}
void t_StdRRect(uint32_t op) {
    (void)op;
    int16_t oh = pop_w(), ow = pop_w();
    Rect r = rd_rect(pop_l());
    int verb = pop_w();
    int k = graf_verb_kind((int16_t)verb);
    if (k >= 0) rrect_apply(r, ow, oh, k);
}
void t_StdOval(uint32_t op) {
    (void)op;
    Rect r = rd_rect(pop_l());
    int verb = pop_w();
    int k = graf_verb_kind((int16_t)verb);
    if (k >= 0) oval_shape(r, k);
}
void t_StdRgn(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    int verb = pop_w();
    int k = graf_verb_kind((int16_t)verb);
    if (k >= 0) rgn_apply(h, k);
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
    HRgn r;
    hr_init(&r);
    hr_from_mac(&r, h);
    hr_inset(&r, dh, dv);
    hr_to_mac(&r, h);
    hr_free(&r);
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

/* BitMapToRegion(region, bMap): convert the 1-bits of a BitMap (or 1-bit PixMap) to a region. */
int qd_bitmap_to_region(uint32_t rgnh, uint32_t bm) {
    if (!rgnh || !deref(rgnh) || !bm) return paramErr;
    uint32_t rec = bm;
    uint32_t rb = RD16(rec + 4);
    if ((rb & 0xC000) == 0xC000) {
        rec = deref(RD32(rec));
        if (!rec) return paramErr;
        rb = RD16(rec + 4);
    }
    if (rb & 0x8000) {
        if ((int16_t)RD16(rec + 32) != 1) return pixMapTooDeepErr;
        rb &= 0x3FFF;
    } else {
        rb &= 0x3FFF;
    }
    uint32_t base = guest_addr(RD32(rec));
    Rect bounds = rd_rect(rec + 6);
    HRgn hr;
    hr_init(&hr);
    hr_from_bitmap(&hr, base, (int)rb, bounds);
    if (!hr_to_mac_checked(&hr, rgnh)) {
        hr_free(&hr);
        return rgnTooBigErr;
    }
    hr_free(&hr);
    return 0;
}

void t_BitMapToRegion(uint32_t op) {
    (void)op;
    uint32_t bmap = pop_l(), rgn = pop_l();
    ret_w((uint16_t)qd_bitmap_to_region(rgn, bmap));
}

/* bits */
static void copy_bits_common(uint32_t srcBits, uint32_t srcR, uint32_t dstBits, uint32_t dstR,
                             int mode, uint32_t maskRgn) {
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

void t_CopyBits(uint32_t op) {
    (void)op;
    uint32_t maskRgn = pop_l();
    int16_t mode = pop_w();
    uint32_t dstR = pop_l(), srcR = pop_l(), dstBits = pop_l(), srcBits = pop_l();
    copy_bits_common(srcBits, srcR, dstBits, dstR, mode, maskRgn);
}

void t_StdBits(uint32_t op) {
    (void)op;
    uint32_t maskRgn = pop_l();
    int16_t mode = pop_w();
    uint32_t dstR = pop_l(), srcR = pop_l(), srcBits = pop_l();
    uint32_t port = cur_port_checked();
    uint32_t dstBits = port_is_color(port) ? deref(RD32(port + CPORT_PIXMAP)) : port + 2;
    copy_bits_common(srcBits, srcR, dstBits, dstR, mode, maskRgn);
}

void t_CopyMask(uint32_t op) {
    (void)op;
    uint32_t dstR = pop_l(), maskR = pop_l(), srcR = pop_l(), dstBits = pop_l(), maskBits = pop_l(), srcBits = pop_l();
    if (!maskBits) {                    /* Color QuickDraw takes no mask as all of the source */
        copy_bits_common(srcBits, srcR, dstBits, dstR, 0, 0);
        return;
    }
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
    /* Shift raw pixels directly: scrolling preserves colours regardless of fg/bk. */
    Rect sr = rect_sect(r, s.bounds);
    int sw = sr.right - sr.left, sh = sr.bottom - sr.top;
    uint32_t *snap = NULL;
    if (sw > 0 && sh > 0) {
        snap = (uint32_t *)malloc(sizeof(uint32_t) * (size_t)sw * (size_t)sh);
        if (snap)
            for (int y = 0; y < sh; y++)
                for (int x = 0; x < sw; x++)
                    snap[y * sw + x] = surf_get_raw(&s, sr.left + x - s.bounds.left, sr.top + y - s.bounds.top);
    }
    Rect dr = rect_offset(r, dh, dv);
    HRgn area;
    hr_init(&area);
    hr_from_rect(&area, dr);
    hr_op(&area, &area, &c.clip, HR_SECT);
    hr_sect_rect(&area, s.bounds);
    if (snap) {
        for (int y = area.top; y < area.bottom; y++) {
            const int16_t *xs;
            int n = hr_row(&area, y, &xs);
            int sy = y - dv;
            for (int i = 0; i + 1 < n; i += 2)
                for (int x = xs[i]; x < xs[i + 1]; x++) {
                    int sx = x - dh;
                    if (sx < sr.left || sx >= sr.right || sy < sr.top || sy >= sr.bottom) continue;
                    surf_put_raw(&s, x - s.bounds.left, y - s.bounds.top,
                                 snap[(sy - sr.top) * sw + (sx - sr.left)]);
                }
        }
    }
    free(snap);
    hr_free(&area);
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
    ret_l(new_pixpat_color());
}
void t_GetPattern(uint32_t op) { (void)op; int16_t id = pop_w(); ret_l(rsrc_get(FOURCC('P', 'A', 'T', ' '), id)); }

/* devices */
static int depth_valid(int d) { return d == 1 || d == 2 || d == 4 || d == 8 || d == 16 || d == 32; }

uint32_t qd_get_device_list(void) {
    qd_init_screen();
    return g_main_gdevice_h;
}

uint32_t qd_get_next_device(uint32_t gdh) {
    qd_init_screen();
    uint32_t gd = gdh ? deref(gdh) : 0;
    return gd ? RD32(gd + 30) : 0;
}

uint32_t qd_get_max_device(uint32_t rectp) {
    qd_init_screen();
    Rect want = rectp ? rd_rect(rectp) : display_bounds();
    uint32_t best = g_main_gdevice_h;
    long best_area = -1;
    for (uint32_t gdh = g_main_gdevice_h; gdh; gdh = qd_get_next_device(gdh)) {
        uint32_t gd = deref(gdh);
        if (!gd) continue;
        Rect r = rd_rect(gd + 34);
        Rect s = rect_sect(r, want);
        long area = rect_empty(s) ? 0 : (long)(s.bottom - s.top) * (s.right - s.left);
        if (area > best_area || (area == best_area && gdh == g_main_gdevice_h)) {
            best_area = area;
            best = gdh;
        }
    }
    return best ? best : g_main_gdevice_h;
}

/* ---- device colour helpers, GetGray and DeviceLoop ------------------------------------ */

static uint16_t expand5(int v) {
    v &= 31;
    return (uint16_t)((v << 11) | (v << 6) | (v << 1) | (v >> 4));
}

static int nearest5_16(int v) {
    int best = 0, bd = 1 << 30;
    for (int k = 0; k < 32; k++) {
        int d = abs((int)expand5(k) - v);
        if (d < bd) { bd = d; best = k; if (!d) break; }
    }
    return best;
}

static int nearest8_16(int v) {
    int q = (v * 255 + 32767) / 65535;
    if (q < 0) q = 0;
    if (q > 255) q = 255;
    return q;
}

static uint32_t gray_device_info(uint32_t gdh, int *depth, uint32_t *ctab) {
    qd_init_screen();
    if (!gdh) gdh = g_cur_gdevice_h ? g_cur_gdevice_h : g_main_gdevice_h;
    uint32_t gd = gdh ? deref(gdh) : 0;
    uint32_t pm = gd ? deref(RD32(gd + 22)) : 0;
    int d = pm ? (int)RD16(pm + 32) : 32;
    if (d != 1 && d != 2 && d != 4 && d != 8 && d != 16 && d != 32) d = 32;
    *depth = d;
    *ctab = pm ? RD32(pm + 42) : 0;
    return gd;
}

int qd_get_gray(uint32_t gdh, uint32_t bg_ptr, uint32_t fg_ptr) {
    if (!fg_ptr) return 0;
    uint16_t bg[3], fg[3], tgt[3];
    for (int i = 0; i < 3; i++) {
        bg[i] = bg_ptr ? (uint16_t)RD16(bg_ptr + (uint32_t)i * 2u) : 0;
        fg[i] = (uint16_t)RD16(fg_ptr + (uint32_t)i * 2u);
        tgt[i] = (uint16_t)(((uint32_t)bg[i] + fg[i]) / 2u);
    }
    int depth;
    uint32_t ctab;
    gray_device_info(gdh, &depth, &ctab);
    uint16_t best[3] = {0, 0, 0};
    int found = 0;
    if (depth <= 8) {
        if (!ctab || !deref(ctab)) {
            if (!g_default_ctab[depth]) g_default_ctab[depth] = make_ctab(depth);
            ctab = g_default_ctab[depth];
        }
        uint32_t p = ctab ? deref(ctab) : 0;
        int n = p ? (int16_t)RD16(p + 6) + 1 : 0;
        if (n > 256) n = 256;
        if (n > 0) {
            int device = (RD16(p + 4) & 0x8000) != 0;
            uint16_t rgb[256][3];
            for (int i = 0; i < n; i++) {
                uint32_t entry = p + 8 + (uint32_t)i * 8;
                if (!device) {
                    int matched = 0;
                    for (int e = 0; e < n; e++) {
                        if ((RD16(p + 8 + (uint32_t)e * 8) & 0xFF) == i) {
                            entry = p + 8 + (uint32_t)e * 8;
                            matched = 1;
                            break;
                        }
                    }
                    if (!matched) entry = p + 8 + (uint32_t)i * 8;
                }
                rgb[i][0] = (uint16_t)RD16(entry + 2);
                rgb[i][1] = (uint16_t)RD16(entry + 4);
                rgb[i][2] = (uint16_t)RD16(entry + 6);
            }
            /* Map the background and foreground to the table entries they appear as on this device. */
            long long bd = -1, fd = -1;
            int bi = 0, fi = 0;
            for (int i = 0; i < n; i++) {
                long long d1 = 0, d2 = 0;
                for (int c = 0; c < 3; c++) {
                    long long x = (long long)rgb[i][c] - bg[c];
                    long long y = (long long)rgb[i][c] - fg[c];
                    d1 += x * x;
                    d2 += y * y;
                }
                if (bd < 0 || d1 < bd) { bd = d1; bi = i; }
                if (fd < 0 || d2 < fd) { fd = d2; fi = i; }
            }
            long long bestd = -1;
            for (int i = 0; i < n; i++) {
                if (i == bi || i == fi) continue;
                long long d = 0;
                for (int c = 0; c < 3; c++) {
                    long long x = (long long)rgb[i][c] - tgt[c];
                    d += x * x;
                }
                if (bestd < 0 || d < bestd) {
                    bestd = d;
                    for (int c = 0; c < 3; c++) best[c] = rgb[i][c];
                    found = 1;
                }
            }
        }
    } else if (depth == 16) {
        int bg5[3], fg5[3];
        for (int c = 0; c < 3; c++) { bg5[c] = nearest5_16(bg[c]); fg5[c] = nearest5_16(fg[c]); }
        long long bestd = -1;
        for (int r = 0; r < 32; r++) {
            for (int g = 0; g < 32; g++) {
                for (int b = 0; b < 32; b++) {
                    if ((r == bg5[0] && g == bg5[1] && b == bg5[2]) ||
                        (r == fg5[0] && g == fg5[1] && b == fg5[2]))
                        continue;
                    uint16_t cand[3] = {expand5(r), expand5(g), expand5(b)};
                    long long d = 0;
                    for (int c = 0; c < 3; c++) {
                        long long x = (long long)cand[c] - tgt[c];
                        d += x * x;
                    }
                    if (bestd < 0 || d < bestd) {
                        bestd = d;
                        for (int c = 0; c < 3; c++) best[c] = cand[c];
                        found = 1;
                    }
                }
            }
        }
    } else {
        int bg8[3], fg8[3], base8[3];
        for (int c = 0; c < 3; c++) {
            bg8[c] = nearest8_16(bg[c]);
            fg8[c] = nearest8_16(fg[c]);
            base8[c] = nearest8_16(tgt[c]);
        }
        long long bestd = -1;
        for (int dr = -1; dr <= 1; dr++) {
            for (int dg = -1; dg <= 1; dg++) {
                for (int db = -1; db <= 1; db++) {
                    int c8[3] = {base8[0] + dr, base8[1] + dg, base8[2] + db};
                    for (int c = 0; c < 3; c++) {
                        if (c8[c] < 0) c8[c] = 0;
                        if (c8[c] > 255) c8[c] = 255;
                    }
                    if ((c8[0] == bg8[0] && c8[1] == bg8[1] && c8[2] == bg8[2]) ||
                        (c8[0] == fg8[0] && c8[1] == fg8[1] && c8[2] == fg8[2]))
                        continue;
                    long long d = 0;
                    for (int c = 0; c < 3; c++) {
                        long long x = (long long)(c8[c] * 0x101) - tgt[c];
                        d += x * x;
                    }
                    if (bestd < 0 || d < bestd) {
                        bestd = d;
                        for (int c = 0; c < 3; c++) best[c] = (uint16_t)(c8[c] * 0x101);
                        found = 1;
                    }
                }
            }
        }
    }
    if (!found) return 0;
    for (int c = 0; c < 3; c++) WR16(fg_ptr + (uint32_t)c * 2u, best[c]);
    return 1;
}

/* DeviceLoop(drawingRgn, drawingProc, userData, flags) */
void qd_device_loop(uint32_t drawing_rgn, uint32_t proc, uint32_t user_data, uint32_t flags) {
    if (!proc) return;
    qd_init_screen();
    int single = (flags & 1u) != 0;
    int dont_match = (flags & 2u) != 0;
    int all = (flags & 4u) != 0;
    Rect want = mkrect(0, 0, 0, 0);
    int have_want = all;
    if (!all && drawing_rgn) {
        HRgn hr;
        hr_init(&hr);
        hr_from_mac(&hr, drawing_rgn);
        want = hr_bbox(&hr);
        hr_free(&hr);
        Point o = port_origin(qd_port());
        want = rect_offset(want, -o.h, -o.v);
        have_want = !rect_empty(want);
    }
    if (!have_want) return;
    struct { int depth, gd_type; uint32_t seed; } groups[64];
    int ngroups = 0;
    for (uint32_t gdh = qd_get_device_list(); gdh; gdh = qd_get_next_device(gdh)) {
        uint32_t gd = deref(gdh);
        if (!gd) continue;
        Rect gr = rd_rect(gd + 34);
        if (!all) {
            Rect s = rect_sect(gr, want);
            if (rect_empty(s)) continue;
        }
        uint32_t pmh = RD32(gd + 22);
        uint32_t pm = pmh ? deref(pmh) : 0;
        int depth = pm ? (int)RD16(pm + 32) : 1;
        int gd_type = (int)RD16(gd + 4);
        uint32_t ctab = pm ? RD32(pm + 42) : 0;
        uint32_t ctp = ctab ? deref(ctab) : 0;
        uint32_t seed = dont_match ? 0u : (ctp ? RD32(ctp) : 0u);
        if (!single) {
            int seen = 0;
            for (int i = 0; i < ngroups; i++) {
                if (groups[i].depth == depth && groups[i].gd_type == gd_type &&
                    (dont_match || groups[i].seed == seed)) {
                    seen = 1;
                    break;
                }
            }
            if (seen) continue;
            if (ngroups < 64) {
                groups[ngroups].depth = depth;
                groups[ngroups].gd_type = gd_type;
                groups[ngroups].seed = seed;
                ngroups++;
            }
        }
        uint32_t gd_flags = RD16(gd + 20);
        guest_call(proc, 'V', "WWLL", (uint32_t)(uint16_t)depth, gd_flags, gdh, user_data);
    }
}

void t_DeviceLoop(uint32_t op) {
    (void)op;
    uint32_t flags = pop_l(), user_data = pop_l(), proc = pop_l(), drawing_rgn = pop_l();
    qd_device_loop(drawing_rgn, proc, user_data, flags);
}

/* Colour QuickDraw data-structure change notifications. */
void qd_ctab_changed(uint32_t ctab) {
    for (int i = 0; i < 16; i++) {
        if (!ctab || ctcache[i].h == ctab) {
            ctcache[i].h = 0;
            ctcache[i].seed = 0;
        }
    }
}

void qd_pixpat_changed(uint32_t pixpat) {
    /* Pixel patterns are read from their handles at drawing time; nothing is cached. */
    (void)pixpat;
}

void qd_port_changed(uint32_t port) {
    /* Port surfaces are derived from the current port/PixMap records on each draw. */
    (void)port;
}

void qd_gdevice_changed(uint32_t gdh) {
    qd_init_screen();
    uint32_t gd = gdh ? deref(gdh) : 0;
    if (!gd) return;
    uint32_t pm = deref(RD32(gd + 22));
    uint32_t ct = pm ? RD32(pm + 42) : 0;
    if (ct) qd_ctab_changed(ct);
    if (gdh == g_main_gdevice_h && ct) {
        g_device_ctab_h = ct;
        if (g_screen_pixmap_h && deref(g_screen_pixmap_h)) WR32(deref(g_screen_pixmap_h) + 42, ct);
    }
}

int qd_test_device_attribute(uint32_t gdh, int attribute) {
    qd_init_screen();
    uint32_t gd = gdh ? deref(gdh) : 0;
    if (!gd || attribute < 0 || attribute > 15) return 0;
    return (int)((RD16(gd + 20) >> attribute) & 1);
}

void qd_set_device_attribute(uint32_t gdh, int attribute, int value) {
    qd_init_screen();
    uint32_t gd = gdh ? deref(gdh) : 0;
    if (!gd || attribute < 0 || attribute > 15) return;
    uint16_t flags = (uint16_t)RD16(gd + 20);
    if (value) flags |= (uint16_t)(1u << attribute);
    else flags &= (uint16_t)~(1u << attribute);
    WR16(gd + 20, flags);
}

short qd_has_depth(uint32_t gdh, int depth, int which_flags, int flags) {
    qd_init_screen();
    uint32_t gd = gdh ? deref(gdh) : 0;
    if (!gd) return 0;
    int is_main = gdh == g_main_gdevice_h;
    int width = display_width(), height = display_height(), d = depth;
    if (depth >= DISPLAY_MODE_ID_BASE) {
        int found = 0;
        for (int i = 0; i < display_mode_count(); i++) {
            DisplayMode m;
            if (display_mode_info(i, &m) && m.id == depth) {
                width = m.width;
                height = m.height;
                d = m.depth;
                found = 1;
                break;
            }
        }
        if (!found) return 0;
    } else if (!depth_valid(depth)) {
        return 0;
    }
    if (!is_main) {
        Rect r = rd_rect(gd + 34);
        width = r.right - r.left;
        height = r.bottom - r.top;
        if (width <= 0 || height <= 0) return 0;
    }
    uint16_t cur = (uint16_t)RD16(gd + 20);
    int mask = which_flags & 0xFFFF;
    if (mask & ~1) {
        if ((int)(cur & (uint16_t)(mask & ~1)) != (flags & mask & ~1)) return 0;
    }
    if ((mask & 1) && !(flags & 1) && d > 8) return 0; /* monochrome only up to 8 bits */
    if (is_main) {
        short mode = display_mode_id_for(width, height, d);
        if (!mode) return 0;
        return mode;
    }
    short mode = display_mode_id_for(width, height, d);
    return mode ? mode : (short)d;
}

static void offscreen_set_layout(GdInfo *gi, int width, int height, int depth, uint32_t mode) {
    if (!gi) return;
    uint32_t gd = deref(gi->gdh);
    uint32_t pm = gi->pm ? gi->pm : mm_new_handle(50);
    if (!pm) return;
    uint32_t bytes = (uint32_t)display_pixmap_row_bytes(width, depth) * (uint32_t)height;
    uint32_t pixels = px_alloc(bytes);
    if (!pixels) return;
    uint32_t ct = host_ctab_for_depth(depth);
    if (!ct) { px_free(pixels); return; }
    if (gi->pixels) px_free(gi->pixels);
    if (gi->ctab_owned && mm_is_handle(gi->ctab_owned)) mm_dispose_handle(gi->ctab_owned);
    gi->pixels = pixels;
    gi->pm = pm;
    gi->ctab_owned = ct;
    write_pixmap(deref(pm), pixels, display_pixmap_row_bytes(width, depth), mkrect(0, 0, height, width), depth, ct);
    Surface s = {pixels, display_pixmap_row_bytes(width, depth), depth, mkrect(0, 0, height, width), ct};
    for (int y = 0; y < height; y++)
        for (int x = 0; x < width; x++) surf_put_raw(&s, x, y, qd_rgb_to_raw(depth, ct, 0x000000));
    if (gd) {
        WR16(gd + 4, depth <= 8 ? 0 : 2);
        WR32(gd + 22, pm);
        wr_rect(gd + 34, mkrect(0, 0, height, width));
        WR32(gd + 42, mode);
    }
}

short qd_set_depth(uint32_t gdh, int depth, int which_flags, int flags) {
    qd_init_screen();
    uint32_t gd = gdh ? deref(gdh) : 0;
    if (!gd) return paramErr;
    short mode = qd_has_depth(gdh, depth, which_flags, flags);
    if (!mode) return cDepthErr;
    int width = display_width(), height = display_height(), d = depth;
    if (mode >= DISPLAY_MODE_ID_BASE) {
        for (int i = 0; i < display_mode_count(); i++) {
            DisplayMode m;
            if (display_mode_info(i, &m) && m.id == mode) {
                width = m.width;
                height = m.height;
                d = m.depth;
                break;
            }
        }
    } else {
        d = mode;
    }
    int mask = which_flags & 0xFFFF;
    if (gdh == g_main_gdevice_h) {
        int err = (mode >= DISPLAY_MODE_ID_BASE) ? display_set_mode_id(mode)
                                                 : display_set_mode(display_width(), display_height(), mode);
        if (err) return (short)err;
        gd = deref(g_main_gdevice_h);
        if (gd && (mask & 1)) {
            uint16_t fl = (uint16_t)RD16(gd + 20);
            fl = (uint16_t)((fl & ~1u) | (flags & 1 & mask));
            WR16(gd + 20, fl);
        }
        return 0;
    }
    GdInfo *gi = gdinfo(gdh);
    if (!gi) return paramErr;
    offscreen_set_layout(gi, width, height, d, (uint32_t)(uint16_t)mode);
    if (gd && (mask & 1)) {
        uint16_t fl = (uint16_t)RD16(gd + 20);
        fl = (uint16_t)((fl & ~1u) | (flags & 1 & mask));
        WR16(gd + 20, fl);
    }
    return 0;
}

static void resolve_gdevice_mode(uint32_t mode, int *w, int *h, int *d, uint32_t *mode_id) {
    *w = display_width();
    *h = display_height();
    *d = display_depth();
    *mode_id = 0;
    if (mode >= DISPLAY_MODE_ID_BASE && mode <= 0x7FFF) {
        for (int i = 0; i < display_mode_count(); i++) {
            DisplayMode m;
            if (display_mode_info(i, &m) && m.id == (short)mode) {
                *w = m.width;
                *h = m.height;
                *d = m.depth;
                *mode_id = (uint32_t)(uint16_t)m.id;
                return;
            }
        }
    }
    int dep = (int)(mode & 0xFFFF);
    if (!depth_valid(dep)) dep = display_depth();
    *d = dep;
    short id = display_mode_id_for(*w, *h, dep);
    *mode_id = id ? (uint32_t)(uint16_t)id : (uint32_t)dep;
}

uint32_t qd_new_gdevice(int16_t ref_num, uint32_t mode) {
    qd_init_screen();
    if (n_gdevices >= MAX_GDEVICES) return 0;
    uint32_t gdh = mm_new_handle(62);
    if (!gdh) return 0;
    uint32_t gd = deref(gdh);
    if (!gd) { mm_dispose_handle(gdh); return 0; }
    memset(mem + gd, 0, 62);
    int w, h, d;
    uint32_t mode_id;
    resolve_gdevice_mode(mode, &w, &h, &d, &mode_id);
    uint32_t pm = mm_new_handle(50);
    if (!pm) { mm_dispose_handle(gdh); return 0; }
    WR16(gd + 0, (uint16_t)ref_num);
    WR16(gd + 2, (uint16_t)g_next_gd_id++);
    WR16(gd + 20, (uint16_t)(0x5401 | (d == 32 ? 0x0100 : 0)));
    GdInfo *gi = &gdevices[n_gdevices++];
    *gi = (GdInfo){gdh, pm, 0, 0, 0};
    offscreen_set_layout(gi, w, h, d, mode_id);
    if (!gi->pixels) {
        n_gdevices--;
        mm_dispose_handle(pm);
        mm_dispose_handle(gdh);
        return 0;
    }
    /* append to the main display's device list */
    uint32_t tail = g_main_gdevice_h;
    while (tail) {
        uint32_t tg = deref(tail);
        if (!tg) break;
        uint32_t nx = RD32(tg + 30);
        if (!nx) { WR32(tg + 30, gdh); break; }
        tail = nx;
    }
    return gdh;
}

void qd_init_gdevice(uint32_t gdh, int16_t ref_num, uint32_t mode) {
    qd_init_screen();
    if (!gdh) return;
    uint32_t gd = deref(gdh);
    if (!gd) {
        if (!mm_is_handle(gdh)) return;
        /* an empty handle: allocate a record if the handle has room */
        if (mm_set_handle_size(gdh, 62) == noErr) gd = deref(gdh);
        if (!gd) return;
    }
    if (gdh == g_main_gdevice_h) {
        qd_set_depth(gdh, (int)mode, 1, 1);
        WR16(gd + 0, (uint16_t)ref_num);
        return;
    }
    GdInfo *gi = gdinfo(gdh);
    if (!gi) {
        if (n_gdevices >= MAX_GDEVICES) return;
        gi = &gdevices[n_gdevices++];
        *gi = (GdInfo){gdh, 0, 0, 0, 0};
    }
    memset(mem + gd, 0, 62);
    WR16(gd + 0, (uint16_t)ref_num);
    WR16(gd + 2, (uint16_t)g_next_gd_id++);
    WR16(gd + 20, 0x5401);
    int w, h, d;
    uint32_t mode_id;
    resolve_gdevice_mode(mode, &w, &h, &d, &mode_id);
    offscreen_set_layout(gi, w, h, d, mode_id);
    /* make sure it is reachable from the device list exactly once */
    int listed = 0;
    for (uint32_t x = g_main_gdevice_h; x; x = qd_get_next_device(x))
        if (x == gdh) { listed = 1; break; }
    if (!listed) {
        uint32_t tail = g_main_gdevice_h;
        while (tail) {
            uint32_t tg = deref(tail);
            uint32_t nx = tg ? RD32(tg + 30) : 0;
            if (!nx) { if (tg) WR32(tg + 30, gdh); break; }
            tail = nx;
        }
    }
}

void qd_dispose_gdevice(uint32_t gdh) {
    qd_init_screen();
    if (!gdh || gdh == g_main_gdevice_h) return;
    /* unlink from the device list */
    uint32_t prev = 0;
    for (uint32_t x = g_main_gdevice_h; x; x = qd_get_next_device(x)) {
        uint32_t xd = deref(x);
        if (x == gdh) {
            uint32_t nx = xd ? RD32(xd + 30) : 0;
            uint32_t pd = prev ? deref(prev) : 0;
            if (pd) WR32(pd + 30, nx);
            else if (xd) WR32(xd + 30, 0);
            break;
        }
        prev = x;
    }
    GdInfo *gi = gdinfo(gdh);
    if (gi) {
        if (gi->pixels) px_free(gi->pixels);
        if (gi->pm && mm_is_handle(gi->pm)) mm_dispose_handle(gi->pm);
        if (gi->ctab_owned && mm_is_handle(gi->ctab_owned)) mm_dispose_handle(gi->ctab_owned);
        int idx = (int)(gi - gdevices);
        gdevices[idx] = gdevices[--n_gdevices];
    } else {
        uint32_t gd = deref(gdh);
        if (gd) {
            uint32_t pm = RD32(gd + 22);
            if (pm && mm_is_handle(pm)) mm_dispose_handle(pm);
        }
    }
    if (g_cur_gdevice_h == gdh) g_cur_gdevice_h = g_main_gdevice_h;
    if (mm_is_handle(gdh)) mm_dispose_handle(gdh);
    WR32(LM_TheGDevice, g_cur_gdevice_h);
}

void t_GetMainDevice(uint32_t op) { (void)op; qd_init_screen(); ret_l(g_main_gdevice_h); }
void t_GetGDevice(uint32_t op) { (void)op; qd_init_screen(); ret_l(g_cur_gdevice_h); }
void t_SetGDevice(uint32_t op) { (void)op; g_cur_gdevice_h = pop_l(); WR32(LM_TheGDevice, g_cur_gdevice_h); }
void t_GetDeviceList(uint32_t op) { (void)op; ret_l(qd_get_device_list()); }
void t_GetNextDevice(uint32_t op) { (void)op; ret_l(qd_get_next_device(pop_l())); }
void t_GetMaxDevice(uint32_t op) { (void)op; ret_l(qd_get_max_device(pop_l())); }
void t_SetEntries(uint32_t op) {
    (void)op;
    uint32_t table = pop_l();
    int16_t count = pop_w(), start = pop_w();
    qd_init_screen();
    uint32_t gd = deref(g_cur_gdevice_h ? g_cur_gdevice_h : g_main_gdevice_h);
    uint32_t pmh = gd ? RD32(gd + 22) : 0;
    uint32_t pm = pmh ? deref(pmh) : 0;
    uint32_t ct = pm ? RD32(pm + 42) : 0;
    uint32_t cp = ct ? deref(ct) : 0;
    if (!cp || !table || count < 0 || start < -1) return;
    int n = (int16_t)RD16(cp + 6) + 1;
    for (int i = 0; i <= count; i++) {
        uint32_t src = table + (uint32_t)i * 8;
        int index;
        if (start == -1) {
            index = (int16_t)RD16(src);
            if (index < 0 || index >= n) continue;
        } else {
            index = start + i;
            if (index >= n) break;
        }
        uint32_t dst = cp + 8 + (uint32_t)index * 8;
        WR16(dst, (uint16_t)index);
        WR16(dst + 2, RD16(src + 2));
        WR16(dst + 4, RD16(src + 4));
        WR16(dst + 6, RD16(src + 6));
    }
    WR32(cp, qd_new_ctab_seed());
}

/* FUNCTION GetCTable(ctID: INTEGER): CTabHandle; a new table each time. A 'clut' resource comes first,
 * then the tables every Mac has: depth (or 64 + depth) for the standard colours, 32 + depth for greys. */
void t_GetCTable(uint32_t op) {
    (void)op;
    int16_t id = pop_w();
    uint32_t len = 0;
    const uint8_t *d = rsrc_raw(FOURCC('c', 'l', 'u', 't'), id, &len);
    if (d && len >= 8) {
        uint32_t h = mm_new_handle_from(d, len);
        if (h) WR32(deref(h), (uint32_t)(uint16_t)id);
        ret_l(h);
        return;
    }
    int depth = id & ~(32 | 64);
    if (id < 0 || id >= 96 || (depth != 1 && depth != 2 && depth != 4 && depth != 8)) {
        ret_l(0);
        return;
    }
    uint32_t h = make_ctab(depth);
    if ((id & 32) && h) {
        uint32_t p = deref(h);
        int n = 1 << depth;
        WR32(p, (uint32_t)id);
        for (int i = 0; i < n; i++) rgb_to_mac((uint32_t)(255 - 255 * i / (n - 1)) * 0x010101u, p + 8 + (uint32_t)i * 8 + 2);
    }
    ret_l(h);
}
void t_DisposeCTable(uint32_t op) { (void)op; mm_dispose_handle(pop_l()); }


/* ---- extended QuickDraw / Color QuickDraw traps ---------------------------------------- */

static void write_mask_surface(const Surface *dst, Rect dr, int w, int h, const uint8_t *mask) {
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int dx = dr.left + x, dy = dr.top + y;
            if (dx >= dr.right || dy >= dr.bottom) continue;
            if (!surf_inside(dst, dx, dy)) continue;
            surf_put_raw(dst, dx - dst->bounds.left, dy - dst->bounds.top, mask[y * w + x] ? 1u : 0u);
        }
}

/* arc traps */
void t_FillRoundRect(uint32_t op) {
    (void)op;
    uint32_t pat = pop_l();
    int16_t oh = pop_w(), ow = pop_w();
    Rect r = rd_rect(pop_l());
    if (picrec_active) {
        picrec_op(0x000A);
        for (int i = 0; i < 8; i++) picrec_u8(RD8(pat + (uint32_t)i));
        picrec_rrect(0x0044, r, ow, oh);
    }
    HRgn s;
    hr_init(&s);
    hr_round_rect(&s, r, ow, oh);
    shape_fill_bits(&s, pat);
    hr_free(&s);
}

void t_FillOval(uint32_t op) {
    (void)op;
    uint32_t pat = pop_l();
    Rect r = rd_rect(pop_l());
    if (picrec_active) {
        picrec_op(0x000A);
        for (int i = 0; i < 8; i++) picrec_u8(RD8(pat + (uint32_t)i));
        picrec_oval(0x0054, r);
    }
    HRgn s;
    hr_init(&s);
    hr_oval(&s, r);
    shape_fill_bits(&s, pat);
    hr_free(&s);
}

static void arc_args(Rect *r, int *start, int *arc) {
    *arc = pop_w();
    *start = pop_w();
    *r = rd_rect(pop_l());
}

static void arc_apply(Rect r, int start, int arc, int kind) {
    if (kind < 0 || kind > 4) return;
    if (picrec_active) {
        static const int ops[5] = {0x0061, 0x0062, 0x0063, 0x0064, 0x0060};
        if (kind == 3) picrec_pattern_state(0x000A, 0x0014, qd_port(), 2);
        picrec_arc(ops[kind], r, start, arc);
    }
    if (kind == 4) { frame_arc_port(r, start, arc); return; }
    HRgn s;
    hr_init(&s);
    hr_arc(&s, r, start, arc);
    port_fill_shape(&s, kind);
    hr_free(&s);
}
void t_FrameArc(uint32_t op) {
    (void)op;
    Rect r;
    int start, arc;
    arc_args(&r, &start, &arc);
    arc_apply(r, start, arc, 4);
}

static void arc_fill_shape(int kind) {
    Rect r;
    int start, arc;
    arc_args(&r, &start, &arc);
    arc_apply(r, start, arc, kind);
}
void t_PaintArc(uint32_t op) { (void)op; arc_fill_shape(0); }
void t_EraseArc(uint32_t op) { (void)op; arc_fill_shape(1); }
void t_InvertArc(uint32_t op) { (void)op; arc_fill_shape(2); }

void t_FillArc(uint32_t op) {
    (void)op;
    uint32_t pat = pop_l();
    int arc = pop_w(), start = pop_w();
    Rect r = rd_rect(pop_l());
    if (picrec_active) {
        picrec_op(0x000A);
        for (int i = 0; i < 8; i++) picrec_u8(RD8(pat + (uint32_t)i));
        picrec_arc(0x0064, r, start, arc);
    }
    HRgn s;
    hr_init(&s);
    hr_arc(&s, r, start, arc);
    shape_fill_bits(&s, pat);
    hr_free(&s);
}

void t_FillCArc(uint32_t op) {
    (void)op;
    uint32_t pp = pop_l();
    int arc = pop_w(), start = pop_w();
    Rect r = rd_rect(pop_l());
    if (picrec_active) { picrec_pixpat_op(0x000A, 0x0014, pp); picrec_arc(0x0064, r, start, arc); }
    HRgn s;
    hr_init(&s);
    hr_arc(&s, r, start, arc);
    shape_fill_pixpat(&s, pp);
    hr_free(&s);
}

void t_StdArc(uint32_t op) {
    (void)op;
    int arc = pop_w(), start = pop_w();
    Rect r = rd_rect(pop_l());
    int verb = pop_w();
    int k = graf_verb_kind((int16_t)verb);
    if (k >= 0) arc_apply(r, start, arc, k);
}

void t_PtToAngle(uint32_t op) {
    (void)op;
    uint32_t anglep = pop_l();
    Point pt = pt_from_l(pop_l());
    Rect r = rd_rect(pop_l());
    int w = r.right - r.left, h = r.bottom - r.top;
    double nx = w ? (2.0 * pt.h - (r.left + r.right)) / w : 0.0;
    double ny = h ? (2.0 * pt.v - (r.top + r.bottom)) / h : 0.0;
    double deg = atan2(nx, -ny) * 180.0 / 3.14159265358979323846;
    int a = (int)floor(deg + 0.5);
    a %= 360;
    if (a < 0) a += 360;
    WR16(anglep, (uint16_t)a);
}

void t_AngleFromSlope(uint32_t op) {
    (void)op;
    int32_t slope = (int32_t)pop_l();
    double s = (double)slope / 65536.0;
    double deg = atan(-s) * 180.0 / 3.14159265358979323846;
    int a = (int)floor(deg + 0.5);
    if (a <= 0) a += 180;
    if (a > 180) a -= 180;
    if (a <= 0) a = 180;
    ret_w((uint16_t)a);
}

/* polygons */
void t_OpenPoly(uint32_t op) {
    (void)op;
    uint32_t h = mm_new_handle(10);
    if (h) {
        uint32_t p = deref(h);
        WR16(p, 10);
        wr_rect(p + 2, mkrect(0, 0, 0, 0));
    }
    poly_building = 1;
    poly_building_h = h;
    poly_npts = 0;
    ret_l(h);
}

void t_ClosePoly(uint32_t op) {
    (void)op;
    if (!poly_building) return;
    if (poly_building_h) poly_write_points(poly_building_h, poly_pts, poly_npts);
    poly_building = 0;
    poly_building_h = 0;
    poly_npts = 0;
}

void t_KillPoly(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    if (poly_building && poly_building_h == h) {
        poly_building = 0;
        poly_building_h = 0;
        poly_npts = 0;
    }
    if (h && mm_is_handle(h)) mm_dispose_handle(h);
}

void t_OffsetPoly(uint32_t op) {
    (void)op;
    int16_t dv = pop_w(), dh = pop_w();
    uint32_t h = pop_l();
    Point *pts;
    int n = poly_read(h, &pts, &n);
    if (n <= 0) { free(pts); return; }
    for (int i = 0; i < n; i++) {
        pts[i].h = (int16_t)(pts[i].h + dh);
        pts[i].v = (int16_t)(pts[i].v + dv);
    }
    poly_write_points(h, pts, n);
    free(pts);
}

static int poly_region_of(uint32_t h, HRgn *out) {
    Point *pts;
    int n = poly_read(h, &pts, &n);
    if (n <= 0) { free(pts); hr_from_rect(out, mkrect(0, 0, 0, 0)); return 0; }
    hr_polygon(out, pts, n);
    free(pts);
    return 1;
}

static void frame_poly_port(uint32_t h) {
    Point *pts;
    int n = poly_read(h, &pts, &n);
    if (n < 2) { free(pts); return; }
    uint32_t port = cur_port_checked();
    if ((int16_t)RD16(port + PORT_PNVIS) >= 0) {
        int pw = (int16_t)RD16(port + PORT_PNSIZE + 2), ph = (int16_t)RD16(port + PORT_PNSIZE);
        DrawCtx c;
        ctx_from_port(&c, port);
        Pat pat = port_pen_pat(port);
        int mode = RD16(port + PORT_PNMODE);
        for (int i = 0; i + 1 < n; i++) ctx_line(&c, pts[i].h, pts[i].v, pts[i + 1].h, pts[i + 1].v, pw, ph, &pat, mode);
        pat_free(&pat);
        ctx_free(&c);
    }
    free(pts);
}
void t_FramePoly(uint32_t op) {
    (void)op;
    frame_poly_port(pop_l());
}

static void poly_apply(uint32_t h, int kind) {
    if (kind < 0 || kind > 4) return;
    if (picrec_active) {
        static const int ops[5] = {0x0071, 0x0072, 0x0073, 0x0074, 0x0070};
        if (kind == 3) picrec_pattern_state(0x000A, 0x0014, qd_port(), 2);
        picrec_handle_data(ops[kind], h);
    }
    if (kind == 4) { frame_poly_port(h); return; }
    HRgn s;
    hr_init(&s);
    if (!poly_region_of(h, &s)) { hr_free(&s); return; }
    port_fill_shape(&s, kind);
    hr_free(&s);
}
static void poly_shape(int kind) {
    uint32_t h = pop_l();
    poly_apply(h, kind);
}
void t_StdPoly(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    int verb = pop_w();
    int k = graf_verb_kind((int16_t)verb);
    if (k >= 0) poly_apply(h, k);
}
void t_PaintPoly(uint32_t op) { (void)op; poly_shape(0); }
void t_ErasePoly(uint32_t op) { (void)op; poly_shape(1); }
void t_InvertPoly(uint32_t op) { (void)op; poly_shape(2); }

void t_FillPoly(uint32_t op) {
    (void)op;
    uint32_t pat = pop_l(), h = pop_l();
    if (picrec_active) {
        picrec_op(0x000A);
        for (int i = 0; i < 8; i++) picrec_u8(RD8(pat + (uint32_t)i));
        picrec_handle_data(0x0074, h);
    }
    HRgn s;
    hr_init(&s);
    if (!poly_region_of(h, &s)) { hr_free(&s); return; }
    shape_fill_bits(&s, pat);
    hr_free(&s);
}

void t_FillCPoly(uint32_t op) {
    (void)op;
    uint32_t pp = pop_l(), h = pop_l();
    if (picrec_active) { picrec_pixpat_op(0x000A, 0x0014, pp); picrec_handle_data(0x0074, h); }
    HRgn s;
    hr_init(&s);
    if (!poly_region_of(h, &s)) { hr_free(&s); return; }
    shape_fill_pixpat(&s, pp);
    hr_free(&s);
}

/* OpenRgn / CloseRgn (the region itself is captured by MoveTo/LineTo/Frame*) */
void t_OpenRgn(uint32_t op) { (void)op; qd_rgn_open(); }
void t_CloseRgn(uint32_t op) { (void)op; qd_rgn_close(pop_l()); }

/* mapping and scaling */
void t_ScalePt(uint32_t op) {
    (void)op;
    uint32_t dstp = pop_l(), srcp = pop_l(), ptp = pop_l();
    Point p = rd_pt(ptp);
    wr_pt(ptp, scale_point(p, rd_rect(srcp), rd_rect(dstp)));
}
void t_MapPt(uint32_t op) {
    (void)op;
    uint32_t dstp = pop_l(), srcp = pop_l(), ptp = pop_l();
    Point p = rd_pt(ptp);
    wr_pt(ptp, map_point(p, rd_rect(srcp), rd_rect(dstp)));
}
void t_MapRect(uint32_t op) {
    (void)op;
    uint32_t dstp = pop_l(), srcp = pop_l(), rp = pop_l();
    Rect src = rd_rect(srcp), dst = rd_rect(dstp), r = rd_rect(rp);
    Point tl = map_point((Point){r.top, r.left}, src, dst);
    Point br = map_point((Point){r.bottom, r.right}, src, dst);
    wr_rect(rp, mkrect(tl.v, tl.h, br.v, br.h));
}
void t_MapRgn(uint32_t op) {
    (void)op;
    uint32_t dstp = pop_l(), srcp = pop_l(), h = pop_l();
    Rect src = rd_rect(srcp), dst = rd_rect(dstp);
    HRgn in, out;
    hr_init(&in);
    hr_init(&out);
    hr_from_mac(&in, h);
    hr_map(&out, &in, src, dst);
    hr_to_mac(&out, h);
    hr_free(&in);
    hr_free(&out);
}
void t_MapPoly(uint32_t op) {
    (void)op;
    uint32_t dstp = pop_l(), srcp = pop_l(), h = pop_l();
    Rect src = rd_rect(srcp), dst = rd_rect(dstp);
    Point *pts;
    int n = poly_read(h, &pts, &n);
    if (n <= 0) { free(pts); return; }
    for (int i = 0; i < n; i++) pts[i] = map_point(pts[i], src, dst);
    poly_write_points(h, pts, n);
    free(pts);
}

/* black-and-white seed fills / masks */
void t_SeedFill(uint32_t op) {
    (void)op;
    int16_t seedV = pop_w(), seedH = pop_w();
    int16_t words = pop_w(), height = pop_w();
    int16_t dstRow = pop_w(), srcRow = pop_w();
    uint32_t dstPtr = pop_l(), srcPtr = pop_l();
    int w = words * 16, h = height;
    if (w <= 0 || h <= 0 || !srcPtr || !dstPtr) return;
    uint8_t *src = bm_read_grid(srcPtr, srcRow, 0, 0, w, h);
    if (!src) return;
    uint8_t *mask = (uint8_t *)malloc((size_t)w * (size_t)h);
    if (mask) {
        seed_fill_region(src, w, h, seedH, seedV, mask);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) bm_put_bit(dstPtr, dstRow, x, y, mask[y * w + x]);
        free(mask);
    }
    free(src);
}

void t_CalcMask(uint32_t op) {
    (void)op;
    int16_t words = pop_w(), height = pop_w();
    int16_t dstRow = pop_w(), srcRow = pop_w();
    uint32_t dstPtr = pop_l(), srcPtr = pop_l();
    int w = words * 16, h = height;
    if (w <= 0 || h <= 0 || !srcPtr || !dstPtr) return;
    uint8_t *src = bm_read_grid(srcPtr, srcRow, 0, 0, w, h);
    if (!src) return;
    uint8_t *mask = (uint8_t *)malloc((size_t)w * (size_t)h);
    if (mask) {
        calc_mask_grid(src, w, h, mask);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) bm_put_bit(dstPtr, dstRow, x, y, mask[y * w + x]);
        free(mask);
    }
    free(src);
}

void t_GetMaskTable(uint32_t op) {
    (void)op;
    static uint32_t table;
    if (!table) {
        table = mm_new_ptr(256);
        if (table) memset(mem + table, 0, 256);
    }
    ret_l(table);
}

void t_ColorBit(uint32_t op) { (void)op; pop_w(); }

/* colour seed fills / masks */
typedef struct {
    uint32_t key;
    uint8_t bit;
} SeedCacheEntry;

static uint32_t seed_default_port_colour(int h, int v) {
    uint32_t port = qd_port();
    if (!port) return 0xFFFFFF;
    Surface s = port_surface(port);
    if (surf_inside(&s, h, v)) return surf_get_rgb(&s, h - s.bounds.left, v - s.bounds.top);
    return 0xFFFFFF;
}

static uint32_t *seed_rgb_grid(const Surface *src, Rect sr, Rect dr, int w, int h) {
    int sw = sr.right - sr.left, sh = sr.bottom - sr.top;
    int dw = dr.right - dr.left, dh = dr.bottom - dr.top;
    if (w <= 0 || h <= 0 || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return NULL;
    uint32_t *g = (uint32_t *)malloc(sizeof(uint32_t) * (size_t)w * (size_t)h);
    if (!g) return NULL;
    for (int y = 0; y < h; y++) {
        int sy = sr.top + (y * sh) / dh;
        for (int x = 0; x < w; x++) {
            int sx = sr.left + (x * sw) / dw;
            g[y * w + x] = surf_inside(src, sx, sy)
                               ? surf_get_rgb(src, sx - src->bounds.left, sy - src->bounds.top)
                               : 0xFFFFFF;
        }
    }
    return g;
}

static uint8_t seed_default_bit(uint32_t rgb, uint32_t seed_rgb, int seed_fill) {
    int same = rgb == seed_rgb;
    return (uint8_t)(seed_fill ? (same ? 0 : 1) : (same ? 1 : 0));
}

static uint8_t seed_call_search(uint32_t proc, uint32_t rgb, uint32_t rgb_buf, uint32_t res_buf,
                                uint32_t seed_rgb, int seed_fill) {
    if (!proc) return seed_default_bit(rgb, seed_rgb, seed_fill);
    uint32_t r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
    WR16(rgb_buf, (uint16_t)(r * 0x101));
    WR16(rgb_buf + 2, (uint16_t)(g * 0x101));
    WR16(rgb_buf + 4, (uint16_t)(b * 0x101));
    WR32(res_buf, 0);
    uint32_t handled = guest_call(proc, 'B', "LL", rgb_buf, res_buf);
    if (handled) return RD32(res_buf) ? 1 : 0;
    uint32_t mod = ((uint32_t)(RD16(rgb_buf) >> 8) << 16) |
                   ((uint32_t)(RD16(rgb_buf + 2) >> 8) << 8) |
                   (uint32_t)(RD16(rgb_buf + 4) >> 8);
    if ((mod & 0xFFFFFFu) != rgb) return seed_default_bit(mod, seed_rgb, seed_fill);
    return seed_default_bit(rgb, seed_rgb, seed_fill);
}

static void colour_mask_common(uint32_t srcBits, uint32_t dstBits, uint32_t srcrp, uint32_t dstrp,
                               int seedH, int seedV, int seed_fill, uint32_t seedRGBp,
                               uint32_t matchProc, uint32_t matchData) {
    Surface src = surface_from_bits(srcBits), dst = surface_from_bits(dstBits);
    Rect sr = rd_rect(srcrp), dr = rd_rect(dstrp);
    int dw = dr.right - dr.left, dh = dr.bottom - dr.top;
    if (dw <= 0 || dh <= 0) return;
    /* QD515: the temporary bitmap width is rounded down to a whole number of words. */
    int w = (dw / 16) * 16;
    int h = dh;
    if (w <= 0) return;
    uint32_t *rgb = seed_rgb_grid(&src, sr, dr, w, h);
    if (!rgb) return;
    uint32_t seed_rgb;
    uint16_t seed16[3];
    if (seed_fill) {
        seed_rgb = seed_default_port_colour(seedH, seedV);
        seed16[0] = (uint16_t)(((seed_rgb >> 16) & 0xFF) * 0x101);
        seed16[1] = (uint16_t)(((seed_rgb >> 8) & 0xFF) * 0x101);
        seed16[2] = (uint16_t)((seed_rgb & 0xFF) * 0x101);
    } else {
        seed16[0] = seedRGBp ? (uint16_t)RD16(seedRGBp) : 0;
        seed16[1] = seedRGBp ? (uint16_t)RD16(seedRGBp + 2) : 0;
        seed16[2] = seedRGBp ? (uint16_t)RD16(seedRGBp + 4) : 0;
        seed_rgb = ((uint32_t)(seed16[0] >> 8) << 16) | ((uint32_t)(seed16[1] >> 8) << 8) |
                   (uint32_t)(seed16[2] >> 8);
    }
    uint8_t *tmp = (uint8_t *)malloc((size_t)w * (size_t)h);
    if (!tmp) { free(rgb); return; }
    uint32_t gdh = RD32(LM_TheGDevice);
    if (!gdh) gdh = g_cur_gdevice_h ? g_cur_gdevice_h : g_main_gdevice_h;
    uint32_t gd = deref(gdh);
    uint32_t old_ref = gd ? RD32(gd + 26) : 0;
    uint32_t rec = 0, rgb_buf = 0, res_buf = 0;
    if (matchProc) {
        rec = mm_new_ptr(10);
        if (rec) {
            WR16(rec, seed16[0]);
            WR16(rec + 2, seed16[1]);
            WR16(rec + 4, seed16[2]);
            WR32(rec + 6, matchData);
            if (gd) WR32(gd + 26, rec);
        }
        rgb_buf = mm_new_ptr(6);
        res_buf = mm_new_ptr(4);
    }
    int cap = 64;
    while (cap < w * h * 2 && cap < (1 << 20)) cap <<= 1;
    SeedCacheEntry *cache = (SeedCacheEntry *)malloc(sizeof(SeedCacheEntry) * (size_t)cap);
    if (cache) {
        for (int i = 0; i < cap; i++) cache[i].key = 0xFFFFFFFFu;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                uint32_t c = rgb[y * w + x] & 0xFFFFFFu;
                uint32_t slot = (c * 2654435761u) & (uint32_t)(cap - 1);
                uint8_t bit;
                int found = 0;
                for (int probe = 0; probe < cap; probe++) {
                    SeedCacheEntry *e = &cache[slot];
                    if (e->key == c) { bit = e->bit; found = 1; break; }
                    if (e->key == 0xFFFFFFFFu) {
                        bit = (matchProc && rgb_buf && res_buf)
                                  ? seed_call_search(matchProc, c, rgb_buf, res_buf, seed_rgb, seed_fill)
                                  : seed_default_bit(c, seed_rgb, seed_fill);
                        e->key = c;
                        e->bit = bit;
                        found = 1;
                        break;
                    }
                    slot = (slot + 1) & (uint32_t)(cap - 1);
                }
                if (!found)
                    bit = (matchProc && rgb_buf && res_buf)
                              ? seed_call_search(matchProc, c, rgb_buf, res_buf, seed_rgb, seed_fill)
                              : seed_default_bit(c, seed_rgb, seed_fill);
                tmp[y * w + x] = bit;
            }
        }
    } else {
        for (int i = 0; i < w * h; i++)
            tmp[i] = (matchProc && rgb_buf && res_buf)
                         ? seed_call_search(matchProc, rgb[i], rgb_buf, res_buf, seed_rgb, seed_fill)
                         : seed_default_bit(rgb[i], seed_rgb, seed_fill);
    }
    if (matchProc) {
        if (gd) WR32(gd + 26, old_ref);
        if (rec) mm_dispose_ptr(rec);
        if (rgb_buf) mm_dispose_ptr(rgb_buf);
        if (res_buf) mm_dispose_ptr(res_buf);
    }
    free(cache);
    free(rgb);
    uint8_t *mask = (uint8_t *)malloc((size_t)w * (size_t)h);
    if (!mask) { free(tmp); return; }
    if (seed_fill)
        seed_fill_region(tmp, w, h, seedH - dr.left, seedV - dr.top, mask);
    else
        calc_mask_grid(tmp, w, h, mask);
    write_mask_surface(&dst, dr, w, h, mask);
    free(mask);
    free(tmp);
}

void t_SeedCFill(uint32_t op) {
    (void)op;
    uint32_t matchData = pop_l(), matchProc = pop_l();
    int16_t seedV = pop_w(), seedH = pop_w();
    uint32_t dstr = pop_l(), srcr = pop_l();
    uint32_t dstBits = pop_l(), srcBits = pop_l();
    colour_mask_common(srcBits, dstBits, srcr, dstr, seedH, seedV, 1, 0, matchProc, matchData);
}

void t_CalcCMask(uint32_t op) {
    (void)op;
    uint32_t matchData = pop_l(), matchProc = pop_l();
    uint32_t seedRGBp = pop_l();
    uint32_t dstr = pop_l(), srcr = pop_l();
    uint32_t dstBits = pop_l(), srcBits = pop_l();
    colour_mask_common(srcBits, dstBits, srcr, dstr, 0, 0, 0, seedRGBp, matchProc, matchData);
}


void t_CopyDeepMask(uint32_t op) {
    (void)op;
    uint32_t maskRgn = pop_l();
    int16_t mode = pop_w();
    uint32_t dstR = pop_l(), maskR = pop_l(), srcR = pop_l();
    uint32_t dstBits = pop_l(), maskBits = pop_l(), srcBits = pop_l();
    if (!maskBits) {
        copy_bits_common(srcBits, srcR, dstBits, dstR, mode, maskRgn);
        return;
    }
    Surface src = surface_from_bits(srcBits), mask = surface_from_bits(maskBits);
    Rect sr = rd_rect(srcR), mr = rd_rect(maskR), dr = rd_rect(dstR);
    uint32_t port = cur_port_checked();
    DrawCtx c;
    ctx_from_port(&c, port);
    Surface dst = surface_from_bits(dstBits);
    if (dst.base != c.s.base || dst.rowBytes != c.s.rowBytes) {
        hr_free(&c.clip);
        hr_from_rect(&c.clip, dst.bounds);
        c.s = dst;
    }
    if (maskRgn) {
        HRgn rm;
        hr_init(&rm);
        hr_from_mac(&rm, maskRgn);
        hr_op(&c.clip, &c.clip, &rm, HR_SECT);
        hr_free(&rm);
    }
    draw_mask_bits_mode(&c, &src, &mask, sr, mr, dr, mode);
    ctx_free(&c);
}

/* pictures */
void t_OpenPicture(uint32_t op) {
    (void)op;
    uint32_t rp = pop_l();
    Rect frame = rp ? rd_rect(rp) : port_rect(cur_port_checked());
    ret_l(picrec_begin(frame, 0, 0x00480000u, 0x00480000u));
}

void t_OpenCPicture(uint32_t op) {
    (void)op;
    uint32_t hp = pop_l();
    Rect frame = port_rect(cur_port_checked());
    uint32_t hRes = 0x00480000u, vRes = 0x00480000u;
    if (hp) {
        frame = rd_rect(hp);
        hRes = RD32(hp + 8);
        vRes = RD32(hp + 12);
    }
    ret_l(picrec_begin(frame, 1, hRes, vRes));
}

void t_ClosePicture(uint32_t op) { (void)op; picrec_end(); }

static void picrec_comment(int kind, int dataSize, uint32_t handle) {
    if (!picrec_active) return;
    if (dataSize > 0 && handle && deref(handle)) {
        picrec_op(0x00A1);
        picrec_u16((uint16_t)kind);
        picrec_u16((uint16_t)dataSize);
        uint32_t p = deref(handle);
        for (int i = 0; i < dataSize; i++) picrec_u8(RD8(p + (uint32_t)i));
    } else {
        picrec_op(0x00A0);
        picrec_u16((uint16_t)kind);
    }
}

void t_PicComment(uint32_t op) {
    (void)op;
    uint32_t handle = pop_l();
    int16_t dataSize = pop_w(), kind = pop_w();
    picrec_comment(kind, dataSize, handle);
}

void t_StdComment(uint32_t op) {
    (void)op;
    uint32_t handle = pop_l();
    int16_t dataSize = pop_w(), kind = pop_w();
    picrec_comment(kind, dataSize, handle);
}

/* StdGetPic reads sequentially from the definition of the currently open picture. */
void t_StdGetPic(uint32_t op) {
    (void)op;
    int16_t byteCount = pop_w();
    uint32_t dataPtr = pop_l();
    if (!dataPtr) return;
    for (int i = 0; i < (int)byteCount; i++) {
        uint8_t v = 0;
        if (picrec_active && picrec_readpos < picrec_len) v = picrec_buf[picrec_readpos++];
        WR8(dataPtr + (uint32_t)i, v);
    }
}

/* StdPutPic appends raw picture definition bytes to the currently open picture. */
void t_StdPutPic(uint32_t op) {
    (void)op;
    int16_t byteCount = pop_w();
    uint32_t dataPtr = pop_l();
    if (!picrec_active || byteCount <= 0 || !dataPtr) return;
    for (int i = 0; i < (int)byteCount; i++) picrec_u8((uint8_t)RD8(dataPtr + (uint32_t)i));
}

void t_StdTxMeas(uint32_t op) {
    (void)op;
    uint32_t info = pop_l(), denomp = pop_l(), numerp = pop_l(), textp = pop_l();
    int16_t byteCount = (int16_t)pop_w();
    uint32_t port = cur_port_checked();
    int family = (int16_t)RD16(port + PORT_TXFONT);
    int size = (int16_t)RD16(port + PORT_TXSIZE);
    int face = RD8(port + PORT_TXFACE);
    Point numer = numerp ? rd_pt(numerp) : (Point){1, 1};
    Point denom = denomp ? rd_pt(denomp) : (Point){1, 1};
    int num_h = numer.h ? numer.h : 1, den_h = denom.h ? denom.h : 1;
    int num_v = numer.v ? numer.v : 1, den_v = denom.v ? denom.v : 1;
    int width = 0;
    if (byteCount > 0 && textp) {
        uint32_t addr = guest_addr(textp);
        int count = byteCount;
        if ((uint64_t)addr + (uint64_t)count > LAYOUT_PIXELS_END)
            count = (int)(LAYOUT_PIXELS_END - addr);
        width = text_width(family, size, face, mem + addr, count);
    }
    width = width * num_h / den_h;
    int ascent = 0, descent = 0, widMax = 0, leading = 0;
    font_info(family, size, face, &ascent, &descent, &widMax, &leading);
    ascent = ascent * num_v / den_v;
    descent = descent * num_v / den_v;
    widMax = widMax * num_v / den_v;
    leading = leading * num_v / den_v;
    if (info) {
        WR16(info + 0, (uint16_t)(int16_t)ascent);
        WR16(info + 2, (uint16_t)(int16_t)descent);
        WR16(info + 4, (uint16_t)(int16_t)widMax);
        WR16(info + 6, (uint16_t)(int16_t)leading);
    }
    ret_w((uint16_t)(int16_t)width);
}

/* colour ports / pixmaps / patterns */
void t_InitCPort(uint32_t op) {
    (void)op;
    port_init(pop_l(), 1);
}
void t_CloseCPort(uint32_t op) {
    (void)op;
    uint32_t p = pop_l();
    if (p) port_close(p);
}
void t_NewPixMap(uint32_t op) {
    (void)op;
    uint32_t h = mm_new_handle(50);
    if (h) {
        uint32_t p = deref(h);
        memset(mem + p, 0, 50);
        WR32(p + 22, 72u << 16);
        WR32(p + 26, 72u << 16);
    }
    ret_l(h);
}
void t_DisposePixMap(uint32_t op) {
    (void)op;
    uint32_t pm = pop_l();
    if (pm && mm_is_handle(pm)) mm_dispose_handle(pm);
}
void t_CopyPixMap(uint32_t op) {
    (void)op;
    uint32_t dst = pop_l(), src = pop_l();
    if (!src || !dst || src == dst || !deref(src) || !deref(dst)) return;
    mm_set_handle_size(dst, 50);
    uint32_t sp = deref(src), dp = deref(dst);
    if (dp) memcpy(mem + dp, mem + sp, 50);
}
void t_SetPortPix(uint32_t op) {
    (void)op;
    uint32_t pm = pop_l();
    uint32_t port = cur_port_checked();
    if (port_is_color(port)) WR32(port + CPORT_PIXMAP, pm);
}
void t_CopyPixPat(uint32_t op) {
    (void)op;
    uint32_t dst = pop_l(), src = pop_l();
    if (!src || !dst || src == dst) return;
    uint32_t sp = deref(src), dp = deref(dst);
    if (!sp || !dp) return;
    pixpat_free_resources(dp);
    memset(mem + dp, 0, 28);
    int type = RD16(sp);
    WR16(dp, (uint16_t)type);
    if (type == 0) {
        memcpy(mem + dp, mem + sp, 28);
        return;
    }
    for (int i = 20; i < 28; i++) WR8(dp + (uint32_t)i, RD8(sp + (uint32_t)i));
    uint32_t map = RD32(sp + 2), data = RD32(sp + 6);
    if (type == 1 && map && deref(map)) {
        uint32_t npm = mm_new_handle_from(mem + deref(map), 50);
        if (npm) {
            uint32_t smp = deref(map), npmp = deref(npm);
            uint32_t sct = RD32(smp + 42);
            if (sct && mm_is_handle(sct)) {
                uint32_t sz = mm_handle_size(sct);
                uint32_t nct = mm_new_handle(sz);
                if (nct) {
                    memcpy(mem + deref(nct), mem + deref(sct), sz);
                    WR32(npmp + 42, nct);
                }
            }
            WR32(dp + 2, npm);
        }
    } else if (map && mm_is_handle(map)) {
        uint32_t sz = mm_handle_size(map);
        uint32_t nm = mm_new_handle(sz);
        if (nm) {
            memcpy(mem + deref(nm), mem + deref(map), sz);
            WR32(dp + 2, nm);
        }
    }
    if (data && mm_is_handle(data)) {
        uint32_t sz = mm_handle_size(data);
        uint32_t nd = mm_new_handle(sz);
        if (nd) {
            memcpy(mem + deref(nd), mem + deref(data), sz);
            WR32(dp + 6, nd);
        }
    }
    uint32_t xd = RD32(sp + 10);
    if (xd && mm_is_handle(xd)) {
        uint32_t sz = mm_handle_size(xd);
        uint32_t nxd = mm_new_handle(sz);
        if (nxd) { memcpy(mem + deref(nxd), mem + deref(xd), sz); WR32(dp + 10, nxd); }
    }
    uint32_t xm = RD32(sp + 16);
    if (xm && mm_is_handle(xm)) {
        uint32_t sz = mm_handle_size(xm);
        uint32_t nxm = mm_new_handle(sz);
        if (nxm) { memcpy(mem + deref(nxm), mem + deref(xm), sz); WR32(dp + 16, nxm); }
    }
}
void t_MakeRGBPat(uint32_t op) {
    (void)op;
    uint32_t color = pop_l(), pp = pop_l();
    uint32_t p = pp ? deref(pp) : 0;
    if (!p) return;
    pixpat_free_resources(p);
    memset(mem + p, 0, 28);
    WR16(p, 2);
    uint32_t rgbh = mm_new_handle(6);
    if (rgbh) {
        uint32_t rp = deref(rgbh);
        if (color) memcpy(mem + rp, mem + color, 6);
        else memset(mem + rp, 0, 6);
        WR32(p + 2, rgbh);
    }
}
void t_FillCOval(uint32_t op) {
    (void)op;
    uint32_t pp = pop_l();
    Rect r = rd_rect(pop_l());
    if (picrec_active) { picrec_pixpat_op(0x000A, 0x0014, pp); picrec_oval(0x0054, r); }
    HRgn s;
    hr_init(&s);
    hr_oval(&s, r);
    shape_fill_pixpat(&s, pp);
    hr_free(&s);
}
void t_FillCRoundRect(uint32_t op) {
    (void)op;
    uint32_t pp = pop_l();
    int16_t oh = pop_w(), ow = pop_w();
    Rect r = rd_rect(pop_l());
    if (picrec_active) { picrec_pixpat_op(0x000A, 0x0014, pp); picrec_rrect(0x0044, r, ow, oh); }
    HRgn s;
    hr_init(&s);
    hr_round_rect(&s, r, ow, oh);
    shape_fill_pixpat(&s, pp);
    hr_free(&s);
}
void t_FillCRgn(uint32_t op) {
    (void)op;
    uint32_t pp = pop_l(), h = pop_l();
    if (picrec_active) { picrec_pixpat_op(0x000A, 0x0014, pp); picrec_handle_data(0x0084, h); }
    HRgn s;
    hr_init(&s);
    hr_from_mac(&s, h);
    shape_fill_pixpat(&s, pp);
    hr_free(&s);
}

void t_SetCPixel(uint32_t op) {
    (void)op;
    uint32_t cpix = pop_l();
    int16_t v = pop_w(), h = pop_w();
    uint32_t port = cur_port_checked();
    Surface s = port_surface(port);
    uint32_t rgb = cpix ? rgb_from_mac(cpix) : 0;
    if (surf_inside(&s, h, v)) surf_put_raw(&s, h - s.bounds.left, v - s.bounds.top, rgb_to_raw(&s, rgb));
    wm_note_draw(port);
}
void t_GetCPixel(uint32_t op) {
    (void)op;
    uint32_t cpix = pop_l();
    int16_t v = pop_w(), h = pop_w();
    Surface s = port_surface(cur_port_checked());
    uint32_t rgb = surf_inside(&s, h, v) ? surf_get_rgb(&s, h - s.bounds.left, v - s.bounds.top) : 0xFFFFFF;
    if (cpix) rgb_to_mac(rgb, cpix);
}

void t_OpColor(uint32_t op) {
    (void)op;
    uint32_t cp = pop_l();
    uint32_t port = cur_port_checked();
    if (cp && port_is_color(port)) {
        uint32_t gvh = RD32(port + 8);
        uint32_t gv = gvh ? deref(gvh) : 0;
        if (gv) {
            WR16(gv, RD16(cp));
            WR16(gv + 2, RD16(cp + 2));
            WR16(gv + 4, RD16(cp + 4));
        }
    }
    if (picrec_active && cp) {
        picrec_op(0x001F);
        for (int i = 0; i < 6; i++) picrec_u8(RD8(cp + (uint32_t)i));
    }
}

void t_HiliteColor(uint32_t op) {
    (void)op;
    uint32_t cp = pop_l();
    uint32_t port = cur_port_checked();
    if (cp && port_is_color(port)) {
        uint32_t gvh = RD32(port + 8);
        uint32_t gv = gvh ? deref(gvh) : 0;
        if (gv) {
            for (int i = 0; i < 6; i++) WR8(gv + 6 + (uint32_t)i, RD8(cp + (uint32_t)i));
        }
    }
    if (picrec_active && cp) {
        picrec_op(0x001D);
        for (int i = 0; i < 6; i++) picrec_u8(RD8(cp + (uint32_t)i));
    }
}

/* A value no other colour table has. Those of the system's own tables are all below 1024. */
uint32_t qd_new_ctab_seed(void) {
    static uint32_t last = 1023;
    return ++last;
}

/* FUNCTION GetCTSeed: LONGINT; */
void t_GetCTSeed(uint32_t op) {
    (void)op;
    ret_l(qd_new_ctab_seed());
}

void t_TestDeviceAttribute(uint32_t op) {
    (void)op;
    int attr = pop_w();
    uint32_t gdh = pop_l();
    ret_bool(qd_test_device_attribute(gdh, attr));
}
void t_SetDeviceAttribute(uint32_t op) {
    (void)op;
    int value = pop_bool();
    int attr = pop_w();
    uint32_t gdh = pop_l();
    qd_set_device_attribute(gdh, attr, value);
}
void t_InitGDevice(uint32_t op) {
    (void)op;
    uint32_t gdh = pop_l();
    uint32_t mode = pop_l();
    int16_t refNum = pop_w();
    qd_init_gdevice(gdh, refNum, mode);
}
void t_NewGDevice(uint32_t op) {
    (void)op;
    uint32_t mode = pop_l();
    int16_t refNum = pop_w();
    ret_l(qd_new_gdevice(refNum, mode));
}
void t_DisposeGDevice(uint32_t op) { (void)op; qd_dispose_gdevice(pop_l()); }

void t_Color2Index(uint32_t op) {
    (void)op;
    uint32_t cp = pop_l();
    Surface s = port_surface(cur_port_checked());
    uint32_t rgb = cp ? rgb_from_mac(cp) : 0;
    ret_l(rgb_to_raw(&s, rgb));
}
/* Colours are always matched to the nearest table entry, so a program's own search procedures are
 * not called and no entry is ever kept out of the match. */
void t_AddSearch(uint32_t op) { (void)op; pop_l(); }
void t_DelSearch(uint32_t op) { (void)op; pop_l(); }
void t_ReserveEntry(uint32_t op) { (void)op; pop_w(); pop_w(); }
void t_Index2Color(uint32_t op) {
    (void)op;
    uint32_t cp = pop_l();
    uint32_t index = pop_l();
    Surface s = port_surface(cur_port_checked());
    uint32_t maskv = s.depth >= 16 ? (s.depth == 16 ? 0x7FFF : 0xFFFFFF) : ((1u << s.depth) - 1);
    uint32_t rgb = raw_to_rgb(&s, index & maskv);
    if (cp) rgb_to_mac(rgb, cp);
}
void t_InvertColor(uint32_t op) {
    (void)op;
    uint32_t cp = pop_l();
    if (!cp) return;
    uint32_t rgb = (~rgb_from_mac(cp)) & 0xFFFFFF;
    rgb_to_mac(rgb, cp);
}
void t_RealColor(uint32_t op) {
    (void)op;
    uint32_t cp = pop_l();
    Surface s = port_surface(cur_port_checked());
    uint32_t rgb = cp ? rgb_from_mac(cp) : 0;
    int found = 0;
    if (s.depth == 1) {
        found = 1;
    } else if (s.depth == 16) {
        found = raw_to_rgb(&s, rgb_to_raw(&s, rgb)) == rgb;
    } else if (s.depth == 32) {
        found = 1;
    } else {
        uint32_t ct = s.ctab;
        int n = 1 << s.depth;
        if (!ct || !deref(ct)) {
            if (!g_default_ctab[s.depth]) g_default_ctab[s.depth] = make_ctab(s.depth);
            ct = g_default_ctab[s.depth];
        }
        for (int i = 0; i < n && ct; i++)
            if (ctab_rgb(ct, s.depth, i) == rgb) { found = 1; break; }
    }
    ret_bool(found);
}
#define cMatchErr (-150)
#define cTempMemErr (-151)
/* PROCEDURE MakeITable(cTabH: CTabHandle; iTabH: ITabHandle; res: INTEGER);
 * An inverse table gives the nearest colour table index for every colour of `res` bits a channel. */
void t_MakeITable(uint32_t op) {
    (void)op;
    int res = pop_w();
    uint32_t itab = pop_l(), ctab = pop_l();
    uint32_t gd = deref(g_cur_gdevice_h ? g_cur_gdevice_h : g_main_gdevice_h);
    if (!res && gd) res = (int16_t)RD16(gd + 10);
    if (!itab && gd) itab = RD32(gd + 6);
    if (!ctab && gd && RD32(gd + 22)) ctab = RD32(deref(RD32(gd + 22)) + 42);
    if (res < 3 || res > 5 || !itab || !ctab || !deref(ctab)) {
        WR16(LM_QDErr, (uint16_t)cMatchErr);
        return;
    }
    uint32_t size = 1u << (3 * res);
    mm_set_handle_size(itab, 6 + size);
    uint32_t tab = deref(itab), ct = deref(ctab);
    if (mm_handle_size(itab) < 6 + size || !tab) {
        WR16(LM_QDErr, (uint16_t)cTempMemErr);
        return;
    }
    int n = (int16_t)RD16(ct + 6) + 1, device = (RD16(ct + 4) & 0x8000) != 0;
    if (n > 256) n = 256;
    WR32(tab, RD32(ct));
    WR16(tab + 4, (uint16_t)res);
    int max = (1 << res) - 1;
    for (uint32_t i = 0; i < size; i++) {
        int want[3] = {(int)(i >> (2 * res)) & max, (int)(i >> res) & max, (int)i & max};
        int best = 0;
        int64_t best_d = INT64_MAX;
        for (int k = 0; k < n && best_d; k++) {
            uint32_t e = ct + 8 + 8 * (uint32_t)k;
            int64_t d = 0;
            for (int c = 0; c < 3; c++) {
                int64_t delta = (int64_t)RD16(e + 2 + 2 * (uint32_t)c) - want[c] * 65535 / max;
                d += delta * delta;
            }
            if (d < best_d) {
                best_d = d;
                best = device ? k : RD16(e) & 0xFF;
            }
        }
        WR8(tab + 6 + i, best);
    }
    WR16(LM_QDErr, noErr);
}
void t_GetSubTable(uint32_t op) {
    (void)op;
    uint32_t targetTbl = pop_l();
    pop_w(); /* iTabRes */
    uint32_t myColors = pop_l();
    uint32_t mp = myColors ? deref(myColors) : 0;
    if (!mp) return;
    uint32_t tp = targetTbl ? deref(targetTbl) : 0;
    if (!tp) {
        Surface s = port_surface(cur_port_checked());
        uint32_t ct = s.ctab;
        if ((!ct || !deref(ct)) && s.depth <= 8) {
            if (!g_default_ctab[s.depth]) g_default_ctab[s.depth] = make_ctab(s.depth);
            ct = g_default_ctab[s.depth];
        }
        tp = ct ? deref(ct) : 0;
    }
    if (!tp) return;
    int ns = (int16_t)RD16(mp + 6) + 1;
    int nt = (int16_t)RD16(tp + 6) + 1;
    if (ns < 0) ns = 0;
    if (nt <= 0) return;
    for (int i = 0; i < ns; i++) {
        uint32_t rgb = rgb_from_mac(mp + 8 + (uint32_t)i * 8 + 2);
        int best = 0, bd = 1 << 30;
        for (int j = 0; j < nt; j++) {
            uint32_t e = rgb_from_mac(tp + 8 + (uint32_t)j * 8 + 2);
            int dr = (int)((rgb >> 16) & 0xFF) - (int)((e >> 16) & 0xFF);
            int dg = (int)((rgb >> 8) & 0xFF) - (int)((e >> 8) & 0xFF);
            int db = (int)(rgb & 0xFF) - (int)(e & 0xFF);
            int d = dr * dr + dg * dg + db * db;
            if (d < bd) { bd = d; best = j; if (!d) break; }
        }
        WR16(mp + 8 + (uint32_t)i * 8, (uint16_t)best);
    }
}
void t_UpdatePixMap(uint32_t op) { (void)op; pop_l(); }
/* Few calls here can fail, so few set the error: report it once rather than after every later call. */
void t_QDError(uint32_t op) {
    (void)op;
    ret_w(RD16(LM_QDErr));
    WR16(LM_QDErr, noErr);
}
void t_SetStdCProcs(uint32_t op) {
    (void)op;
    uint32_t p = pop_l();
    /* CQDProcs: the 13 QDProcs fields plus opcodeProc and newProc1..newProc6 (20 pointers). */
    if (p) memset(mem + p, 0, 80);
}

/* ---- offscreen GWorlds (QDExtensions) --------------------------------------------------- */

typedef struct GWorldInfo {
    uint32_t port;
    uint32_t pm;
    uint32_t pixels;
    uint32_t ctab_owned;
    uint32_t gdev;
    uint32_t state;
    struct GWorldInfo *next;
} GWorldInfo;

static GWorldInfo *gworld_list;

static GWorldInfo *gworld_find_port(uint32_t port) {
    if (!port) return NULL;
    for (GWorldInfo *g = gworld_list; g; g = g->next)
        if (g->port == port) return g;
    return NULL;
}

static GWorldInfo *gworld_find_pm(uint32_t pm) {
    if (!pm) return NULL;
    for (GWorldInfo *g = gworld_list; g; g = g->next)
        if (g->pm == pm) return g;
    return NULL;
}

static void gworld_unlink(GWorldInfo *target) {
    GWorldInfo **pp = &gworld_list;
    while (*pp) {
        if (*pp == target) { *pp = target->next; return; }
        pp = &(*pp)->next;
    }
}

static uint32_t gworld_rowbytes(int w, int depth) {
    return (uint32_t)(((w * depth + 31) / 32) * 4);
}

static int gworld_valid_depth(int depth) {
    return depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16 || depth == 32;
}

static int gworld_default_depth(void) { qd_init_screen(); return display_depth(); }

static uint32_t ctab_clone(uint32_t src, int depth) {
    if (src && deref(src)) {
        uint32_t sp = deref(src);
        int n = (int16_t)RD16(sp + 6) + 1;
        if (n < 1 || n > 256) n = 1 << depth;
        uint32_t h = mm_new_handle((uint32_t)(8 + 8 * n));
        if (!h) return 0;
        memcpy(mem + deref(h), mem + sp, (size_t)(8 + 8 * n));
        WR16(deref(h) + 6, (uint16_t)(n - 1));
        return h;
    }
    return make_ctab(depth);
}

static uint32_t make_empty_ctab(void) {
    uint32_t h = mm_new_handle(8);
    if (!h) return 0;
    uint32_t p = deref(h);
    WR32(p, 0);
    WR16(p + 4, 0x8000);
    WR16(p + 6, 0xFFFF);
    return h;
}

static void surface_clear_raw(Surface *s, uint32_t raw) {
    int w = s->bounds.right - s->bounds.left;
    int h = s->bounds.bottom - s->bounds.top;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) surf_put_raw(s, x, y, raw);
}

static int gworld_build(int depth, Rect r, uint32_t ctab_src, uint32_t gdev, uint32_t state,
                        uint32_t *out_port) {
    if (!gworld_valid_depth(depth)) return -157; /* cDepthErr */
    int w = r.right - r.left, h = r.bottom - r.top;
    if (w <= 0 || h <= 0) return paramErr;
    uint32_t rb = gworld_rowbytes(w, depth);
    long long bytes = (long long)rb * h;
    if (bytes > 64LL * 1024 * 1024) return memFullErr;
    uint32_t ct;
    if (depth > 8) ct = make_empty_ctab();
    else if (ctab_src && deref(ctab_src)) ct = ctab_clone(ctab_src, depth);
    else ct = make_ctab(depth);
    if (!ct) return memFullErr;
    uint32_t pixels = mm_new_ptr((uint32_t)bytes + 4);
    if (!pixels) { mm_dispose_handle(ct); return memFullErr; }
    uint32_t port = mm_new_ptr(PORT_SIZE + 8);
    if (!port) { mm_dispose_ptr(pixels); mm_dispose_handle(ct); return memFullErr; }
    qd_init_screen();
    port_init(port, 1);
    WR32(port + PORT_SIZE, gdev ? gdev : g_main_gdevice_h);
    uint32_t pm = deref(RD32(port + CPORT_PIXMAP));
    write_pixmap(pm, pixels, (int)rb, r, depth, ct);
    wr_rect(port + PORT_RECT, r);
    rgn_set_rect(RD32(port + PORT_VIS), r);
    Surface s = port_surface(port);
    surface_clear_raw(&s, rgb_to_raw(&s, 0xFFFFFF));
    GWorldInfo *gi = (GWorldInfo *)calloc(1, sizeof *gi);
    if (!gi) {
        dispose_pixpat(RD32(port + CPORT_BKPIXPAT));
        dispose_pixpat(RD32(port + CPORT_PNPIXPAT));
        dispose_pixpat(RD32(port + CPORT_FILLPIXPAT));
        uint32_t extra = RD32(port + 8);
        if (extra && mm_is_handle(extra)) mm_dispose_handle(extra);
        rgn_dispose(RD32(port + PORT_VIS));
        rgn_dispose(RD32(port + PORT_CLIP));
        mm_dispose_handle(RD32(port + CPORT_PIXMAP));
        mm_dispose_ptr(port);
        mm_dispose_ptr(pixels);
        mm_dispose_handle(ct);
        return memFullErr;
    }
    gi->port = port;
    gi->pm = RD32(port + CPORT_PIXMAP);
    gi->pixels = pixels;
    gi->ctab_owned = ct;
    gi->gdev = RD32(port + PORT_SIZE);
    gi->state = ((state & (GW_PURGEABLE | GW_PIXPURGE)) ? GW_PURGEABLE : 0u) |
                ((state & GW_LOCKED) ? GW_LOCKED : 0u);
    gi->next = gworld_list;
    gworld_list = gi;
    *out_port = port;
    return 0;
}

int16_t qd_new_gworld(uint32_t out, int depth, uint32_t bounds, uint32_t ctab, uint32_t gdev,
                      uint32_t flags) {
    if (!out) return paramErr;
    WR32(out, 0);
    qd_init_screen();
    if (depth == 0) depth = gworld_default_depth();
    Rect r;
    if (bounds) r = rd_rect(bounds);
    else r = mkrect(0, 0, SCREEN_H, SCREEN_W);
    if (!gworld_valid_depth(depth)) return -157; /* cDepthErr */
    if (r.right <= r.left || r.bottom <= r.top) return paramErr;
    uint32_t port = 0;
    int err = gworld_build(depth, r, ctab, gdev, flags, &port);
    if (err) return (int16_t)err;
    WR32(out, port);
    return 0;
}

static int ctab_equal(uint32_t a, uint32_t b) {
    if (a == b) return a != 0;
    if (!a || !b || !deref(a) || !deref(b)) return 0;
    uint32_t pa = deref(a), pb = deref(b);
    int na = (int16_t)RD16(pa + 6) + 1, nb = (int16_t)RD16(pb + 6) + 1;
    if (na != nb || na < 1) return 0;
    for (int i = 0; i < na; i++) {
        if (RD16(pa + 8 + (uint32_t)i * 8) != RD16(pb + 8 + (uint32_t)i * 8)) return 0;
        if (rgb_from_mac(pa + 8 + (uint32_t)i * 8 + 2) != rgb_from_mac(pb + 8 + (uint32_t)i * 8 + 2))
            return 0;
    }
    return 1;
}

uint32_t qd_update_gworld(uint32_t out, int depth, uint32_t bounds, uint32_t ctab, uint32_t gdev,
                          uint32_t flags) {
    if (!out) return GW_FLAG_ERR;
    qd_init_screen();
    uint32_t oldport = RD32(out);
    if (!oldport) {
        int e = qd_new_gworld(out, depth, bounds, ctab, gdev, flags);
        return e ? GW_FLAG_ERR : 0u;
    }
    uint32_t old_pm = RD32(oldport + CPORT_PIXMAP);
    uint32_t oldpmp = old_pm ? deref(old_pm) : 0;
    if (!oldpmp) return GW_FLAG_ERR;
    Rect old_r = rd_rect(oldpmp + 6);
    int olddepth = (int)RD16(oldpmp + 32);
    int oldrb = (int)(RD16(oldpmp + 4) & 0x3FFF);
    Rect new_r = bounds ? rd_rect(bounds) : old_r;
    if (depth == 0) depth = olddepth;
    if (!gworld_valid_depth(depth)) return GW_FLAG_ERR;
    int ow = old_r.right - old_r.left, oh = old_r.bottom - old_r.top;
    int nw = new_r.right - new_r.left, nh = new_r.bottom - new_r.top;
    if (nw <= 0 || nh <= 0) return GW_FLAG_ERR;
    uint32_t newrb = gworld_rowbytes(nw, depth);
    GWorldInfo *gi = gworld_find_port(oldport);
    uint32_t old_ct = RD32(oldpmp + 42);
    int old_ct_valid = old_ct && mm_is_handle(old_ct) && deref(old_ct) != 0;
    int depth_changed = depth != olddepth;
    int size_changed = nw != ow || nh != oh;
    int rb_changed = (int)newrb != oldrb;
    int same_size_move = !size_changed && (new_r.left != old_r.left || new_r.top != old_r.top ||
                                           new_r.right != old_r.right || new_r.bottom != old_r.bottom);
    int reallocpix = depth_changed || size_changed || rb_changed;
    uint32_t new_ct = old_ct;
    int new_ct_fresh = 0;
    int ctab_changed = 0;
    if (depth > 8) {
        if (depth_changed || !old_ct_valid || olddepth <= 8) {
            new_ct = make_empty_ctab();
            new_ct_fresh = 1;
            ctab_changed = 1;
        }
    } else if (ctab && deref(ctab)) {
        if (olddepth <= 8 && old_ct_valid && ctab_equal(old_ct, ctab)) {
            new_ct = old_ct;
        } else {
            new_ct = ctab_clone(ctab, depth);
            new_ct_fresh = 1;
            ctab_changed = !old_ct_valid || !ctab_equal(old_ct, new_ct);
        }
    } else if (depth_changed || !old_ct_valid || olddepth > 8) {
        new_ct = make_ctab(depth);
        new_ct_fresh = 1;
        ctab_changed = !old_ct_valid || !ctab_equal(old_ct, new_ct);
    }
    if (!new_ct) return GW_FLAG_ERR;
    if (old_ct_valid && !ctab_equal(old_ct, new_ct)) ctab_changed = 1;

    uint32_t old_pixels = RD32(oldpmp);
    uint32_t new_pixels = old_pixels;
    uint32_t result = 0;
    uint32_t old_gdev = gi ? gi->gdev : RD32(oldport + PORT_SIZE);
    uint32_t new_gdev = gdev ? gdev : old_gdev;

    if (reallocpix) {
        long long bytes = (long long)newrb * nh;
        if (bytes > 64LL * 1024 * 1024) {
            if (new_ct_fresh && new_ct != old_ct) mm_dispose_handle(new_ct);
            return GW_FLAG_ERR;
        }
        new_pixels = mm_new_ptr((uint32_t)bytes + 4);
        if (!new_pixels) {
            if (new_ct_fresh && new_ct != old_ct) mm_dispose_handle(new_ct);
            return GW_FLAG_ERR;
        }
        Surface os = { old_pixels, oldrb, olddepth, old_r, old_ct };
        Surface ns = { new_pixels, (int)newrb, depth, new_r, new_ct };
        surface_clear_raw(&ns, rgb_to_raw(&ns, 0xFFFFFF));
        int stretch = (flags & GW_STRETCH_PIX) != 0;
        if (stretch && size_changed) {
            for (int y = 0; y < nh; y++) {
                int sy = (int)(((long long)y * oh) / nh);
                for (int x = 0; x < nw; x++) {
                    int sx = (int)(((long long)x * ow) / nw);
                    if (sx >= ow || sy >= oh) continue;
                    uint32_t rgb = surf_inside(&os, old_r.left + sx, old_r.top + sy)
                                       ? surf_get_rgb(&os, sx, sy) : 0xFFFFFF;
                    surf_put_raw(&ns, x, y, rgb_to_raw(&ns, rgb));
                }
            }
        } else {
            int dx = old_r.left - new_r.left, dy = old_r.top - new_r.top;
            for (int y = 0; y < oh; y++) {
                int ny = y + dy;
                if (ny < 0 || ny >= nh) continue;
                for (int x = 0; x < ow; x++) {
                    int nx = x + dx;
                    if (nx < 0 || nx >= nw) continue;
                    if (!surf_inside(&os, old_r.left + x, old_r.top + y)) continue;
                    uint32_t rgb = surf_get_rgb(&os, x, y);
                    surf_put_raw(&ns, nx, ny, rgb_to_raw(&ns, rgb));
                }
            }
        }
    } else if (ctab_changed && old_ct_valid && new_ct != old_ct) {
        /* Remap the existing pixels in place to the new colour table. */
        Surface os = { old_pixels, oldrb, olddepth, old_r, old_ct };
        Surface ns = { old_pixels, oldrb, depth, new_r, new_ct };
        for (int y = 0; y < oh; y++) {
            for (int x = 0; x < ow; x++) {
                uint32_t rgb = surf_get_rgb(&os, x, y);
                surf_put_raw(&ns, x, y, rgb_to_raw(&ns, rgb));
            }
        }
    }

    /* Commit to the existing PixMap and port records. */
    oldpmp = deref(old_pm);
    if (!oldpmp) {
        if (reallocpix && new_pixels != old_pixels) mm_dispose_ptr(new_pixels);
        if (new_ct_fresh && new_ct != old_ct) mm_dispose_handle(new_ct);
        return GW_FLAG_ERR;
    }
    write_pixmap(oldpmp, new_pixels, (int)newrb, new_r, depth, new_ct);
    wr_rect(oldport + PORT_RECT, new_r);
    rgn_set_rect(RD32(oldport + PORT_VIS), new_r);
    WR32(oldport + PORT_SIZE, new_gdev);

    if (reallocpix && old_pixels && old_pixels != new_pixels) mm_dispose_ptr(old_pixels);
    if (new_ct != old_ct) {
        if (gi && gi->ctab_owned == old_ct && old_ct && mm_is_handle(old_ct))
            mm_dispose_handle(old_ct);
        else if (!gi && old_ct && mm_is_handle(old_ct))
            mm_dispose_handle(old_ct);
    }
    if (gi) {
        gi->pm = RD32(oldport + CPORT_PIXMAP);
        gi->pixels = new_pixels;
        if (new_ct != old_ct || new_ct_fresh) gi->ctab_owned = new_ct;
        gi->gdev = new_gdev;
        if (flags & (GW_PURGEABLE | GW_PIXPURGE)) gi->state |= GW_PURGEABLE;
        if (flags & GW_LOCKED) gi->state |= GW_LOCKED;
    }

    if (reallocpix) result |= GW_REALLOC_PIX;
    if (depth_changed) result |= GW_NEW_DEPTH;
    if (rb_changed) result |= GW_NEW_ROWBYTES;
    if (ctab_changed) result |= GW_MAP_PIX;
    if (size_changed) {
        if (flags & GW_STRETCH_PIX) result |= GW_STRETCH_PIX;
        else result |= GW_CLIP_PIX;
    }
    if (same_size_move) result |= GW_ALIGN_PIX;
    return result;
}

void qd_dispose_gworld(uint32_t port) {
    if (!port) return;
    uint32_t pm = RD32(port + CPORT_PIXMAP);
    GWorldInfo *gi = gworld_find_port(port);
    uint32_t pixels = gi ? gi->pixels : 0;
    uint32_t ct = gi ? gi->ctab_owned : 0;
    if (!pixels && pm && mm_is_handle(pm) && deref(pm)) pixels = RD32(deref(pm));
    if (!ct && gi && pm && mm_is_handle(pm) && deref(pm)) ct = RD32(deref(pm) + 42);
    if (pixels) mm_dispose_ptr(pixels);
    if (ct && mm_is_handle(ct)) mm_dispose_handle(ct);
    if (pm && mm_is_handle(pm)) mm_dispose_handle(pm);
    dispose_pixpat(RD32(port + CPORT_BKPIXPAT));
    dispose_pixpat(RD32(port + CPORT_PNPIXPAT));
    dispose_pixpat(RD32(port + CPORT_FILLPIXPAT));
    uint32_t extra = RD32(port + 8);
    if (extra && mm_is_handle(extra)) mm_dispose_handle(extra);
    rgn_dispose(RD32(port + PORT_VIS));
    rgn_dispose(RD32(port + PORT_CLIP));
    if (gi) { gworld_unlink(gi); free(gi); }
    mm_dispose_ptr(port);
}

uint32_t qd_current_gdevice(void) {
    qd_init_screen();
    return g_cur_gdevice_h;
}

void qd_set_gdevice(uint32_t gdh) {
    if (!gdh) return;
    qd_init_screen();
    g_cur_gdevice_h = gdh;
    WR32(LM_TheGDevice, gdh);
}

int qd_lock_pixels(uint32_t pm) {
    if (!pm || !deref(pm)) return 0;
    GWorldInfo *gi = gworld_find_pm(pm);
    if (gi) {
        gi->state &= ~GW_PURGEABLE;
        gi->state |= GW_LOCKED;
    }
    return 1;
}

void qd_unlock_pixels(uint32_t pm) {
    GWorldInfo *gi = gworld_find_pm(pm);
    if (gi) gi->state &= ~GW_LOCKED;
}

uint32_t qd_get_pixels_state(uint32_t pm) {
    GWorldInfo *gi = gworld_find_pm(pm);
    return gi ? gi->state : 0;
}

void qd_set_pixels_state(uint32_t pm, uint32_t state) {
    GWorldInfo *gi = gworld_find_pm(pm);
    if (gi) gi->state = state & (GW_PURGEABLE | GW_LOCKED);
}

uint32_t qd_get_pix_base_addr(uint32_t pm) {
    uint32_t p = (pm && deref(pm)) ? deref(pm) : 0;
    return p ? RD32(p) : 0;
}

int qd_pixmap_32bit(uint32_t pm) {
    uint32_t p = (pm && deref(pm)) ? deref(pm) : 0;
    if (!p) return 0;
    return RD16(p + 32) == 32;
}

uint32_t qd_gworld_device(uint32_t port) {
    GWorldInfo *gi = gworld_find_port(port);
    if (gi) return gi->gdev;
    qd_init_screen();
    return g_main_gdevice_h;
}

uint32_t qd_gworld_pixmap(uint32_t port) {
    if (!port || !port_is_color(port)) return 0;
    return RD32(port + CPORT_PIXMAP);
}

int16_t qd_new_screen_buffer(uint32_t rectp, int purgeable, uint32_t gdh_out, uint32_t pm_out) {
    qd_init_screen();
    Rect r = rectp ? rd_rect(rectp) : mkrect(0, 0, SCREEN_H, SCREEN_W);
    if (r.right <= r.left || r.bottom <= r.top) return paramErr;
    int depth = gworld_default_depth();
    uint32_t rb = gworld_rowbytes(r.right - r.left, depth);
    long long bytes = (long long)rb * (r.bottom - r.top);
    if (bytes > 64LL * 1024 * 1024) return memFullErr;
    uint32_t ct = depth > 8 ? make_empty_ctab() : make_ctab(depth);
    if (!ct) return memFullErr;
    uint32_t pixels = mm_new_ptr((uint32_t)bytes + 4);
    if (!pixels) { mm_dispose_handle(ct); return memFullErr; }
    uint32_t pmh = mm_new_handle(50);
    if (!pmh) { mm_dispose_ptr(pixels); mm_dispose_handle(ct); return memFullErr; }
    write_pixmap(deref(pmh), pixels, (int)rb, r, depth, ct);
    Surface s = surface_from_bits(deref(pmh));
    surface_clear_raw(&s, rgb_to_raw(&s, 0xFFFFFF));
    GWorldInfo *gi = (GWorldInfo *)calloc(1, sizeof *gi);
    if (gi) {
        gi->pm = pmh;
        gi->pixels = pixels;
        gi->ctab_owned = ct;
        gi->gdev = g_main_gdevice_h;
        gi->state = purgeable ? GW_PURGEABLE : 0;
        gi->next = gworld_list;
        gworld_list = gi;
    }
    if (gdh_out) WR32(gdh_out, g_main_gdevice_h);
    if (pm_out) WR32(pm_out, pmh);
    return 0;
}

void qd_dispose_screen_buffer(uint32_t pm) {
    if (!pm) return;
    GWorldInfo *gi = gworld_find_pm(pm);
    if (gi) {
        if (gi->pixels) mm_dispose_ptr(gi->pixels);
        gi->pixels = 0;
        if (gi->ctab_owned && mm_is_handle(gi->ctab_owned)) mm_dispose_handle(gi->ctab_owned);
        gi->ctab_owned = 0;
        if (mm_is_handle(pm) && deref(pm)) {
            WR32(deref(pm), 0);
            WR32(deref(pm) + 42, 0);
        }
        if (!gi->port) {
            gworld_unlink(gi);
            free(gi);
            if (mm_is_handle(pm)) mm_dispose_handle(pm);
        }
    } else if (mm_is_handle(pm) && deref(pm)) {
        uint32_t pixels = RD32(deref(pm));
        if (pixels) { mm_dispose_ptr(pixels); WR32(deref(pm), 0); }
        mm_dispose_handle(pm);
    }
}

void t_QDExtensions(uint32_t op) {
    (void)op;
    int sel = D(0) & 0xFFFF;
    switch (sel) {
    case 0x00: { /* NewGWorld(VAR offscreenGWorld; pixelDepth; boundsRect; cTable; aGDevice; flags) */
        uint32_t flags = pop_l(), gdh = pop_l(), ctab = pop_l(), bounds = pop_l();
        int16_t depth = pop_w();
        uint32_t out = pop_l();
        ret_w((uint16_t)qd_new_gworld(out, depth, bounds, ctab, gdh, flags));
        break;
    }
    case 0x01: { uint32_t pm = pop_l(); ret_bool(qd_lock_pixels(pm)); break; }   /* LockPixels */
    case 0x02: { uint32_t pm = pop_l(); qd_unlock_pixels(pm); break; }           /* UnlockPixels */
    case 0x03: { /* UpdateGWorld(VAR offscreenGWorld; pixelDepth; boundsRect; cTable; aGDevice; flags) */
        uint32_t flags = pop_l(), gdh = pop_l(), ctab = pop_l(), bounds = pop_l();
        int16_t depth = pop_w();
        uint32_t out = pop_l();
        ret_l(qd_update_gworld(out, depth, bounds, ctab, gdh, flags));
        break;
    }
    case 0x04: { uint32_t port = pop_l(); qd_dispose_gworld(port); break; }       /* DisposeGWorld */
    case 0x05: { /* GetGWorld(VAR port; VAR gdh) */
        uint32_t gdh = pop_l(), portp = pop_l();
        if (portp) WR32(portp, qd_port());
        if (gdh) WR32(gdh, qd_current_gdevice());
        break;
    }
    case 0x06: { /* SetGWorld(port; gdh) */
        uint32_t gdh = pop_l(), port = pop_l();
        if (port) qd_set_port(port);
        if (gdh) qd_set_gdevice(gdh);
        break;
    }
    case 0x07: { uint32_t ct = pop_l(); qd_ctab_changed(ct); break; }          /* CTabChanged */
    case 0x08: { uint32_t pp = pop_l(); qd_pixpat_changed(pp); break; }      /* PixPatChanged */
    case 0x09: { uint32_t port = pop_l(); qd_port_changed(port); break; }    /* PortChanged */
    case 0x0A: { uint32_t gdh = pop_l(); qd_gdevice_changed(gdh); break; }   /* GDeviceChanged */
    case 0x0B: { /* AllowPurgePixels(pm) */
        uint32_t pm = pop_l();
        GWorldInfo *gi = gworld_find_pm(pm);
        if (gi) gi->state = (gi->state & ~GW_LOCKED) | GW_PURGEABLE;
        break;
    }
    case 0x0C: { /* NoPurgePixels(pm) */
        uint32_t pm = pop_l();
        GWorldInfo *gi = gworld_find_pm(pm);
        if (gi) gi->state &= ~GW_PURGEABLE;
        break;
    }
    case 0x0D: { uint32_t pm = pop_l(); ret_l(qd_get_pixels_state(pm)); break; } /* GetPixelsState */
    case 0x0E: { /* SetPixelsState(pm; state) */
        uint32_t state = pop_l(), pm = pop_l();
        qd_set_pixels_state(pm, state);
        break;
    }
    case 0x0F: { uint32_t pm = pop_l(); ret_l(qd_get_pix_base_addr(pm)); break; } /* GetPixBaseAddr */
    case 0x10: case 0x15: { /* NewScreenBuffer / NewTempScreenBuffer(globalRect; purgeable; VAR gdh; VAR pm) */
        uint32_t pm_out = pop_l(), gdh_out = pop_l();
        int purge = pop_bool();
        uint32_t rectp = pop_l();
        ret_w((uint16_t)qd_new_screen_buffer(rectp, purge, gdh_out, pm_out));
        break;
    }
    case 0x11: { uint32_t pm = pop_l(); qd_dispose_screen_buffer(pm); break; }   /* DisposeScreenBuffer */
    case 0x12: { uint32_t port = pop_l(); ret_l(qd_gworld_device(port)); break; }/* GetGWorldDevice */
    case 0x13: { pop_l(); ret_bool(1); break; }                               /* QDDone */
    case 0x16: { uint32_t pm = pop_l(); ret_bool(qd_pixmap_32bit(pm)); break; }  /* PixMap32Bit */
    case 0x17: { uint32_t port = pop_l(); ret_l(qd_gworld_pixmap(port)); break; }/* GetGWorldPixMap */
    default: rt_fatal("unsupported QDExtensions selector %X", D(0));
    }
}

/* ---- Picture Utilities (Pack15, trap 0xA831) ----------------------------------------- */

static void pu_init(PUSurvey *s, Rect frame) {
    memset(s, 0, sizeof *s);
    s->hRes = 0x00480000u;
    s->vRes = 0x00480000u;
    s->sourceRect = frame;
    s->depth = 1;
}

static void pu_free(PUSurvey *s) {
    if (!s) return;
    free(s->col_in);
    free(s->comment_ids);
    free(s->fonts);
    free(s->font_names);
    memset(s, 0, sizeof *s);
}

static const char *pu_family_name(int id) {
    switch (id) {
    case 0: return "Chicago";
    case 1: case 3: return "Geneva";
    case 2: return "New York";
    case 4: return "Monaco";
    case 5: return "Venice";
    case 6: return "London";
    case 7: return "Athens";
    case 8: return "San Francisco";
    case 9: return "Toronto";
    case 11: return "Cairo";
    case 12: return "Los Angeles";
    case 20: return "Times";
    case 21: return "Helvetica";
    case 22: return "Courier";
    case 23: return "Symbol";
    default: return "";
    }
}

static void pu_note_shape(PUSurvey *s, uint32_t fg, uint32_t bk) {
    pu_add_color(s, fg);
    pu_add_color(s, bk);
}

static void pu_note_font(PUSurvey *s, int txfont, int txsize, int txface) {
    PUFontEntry *f = pu_font(s, (int16_t)txfont);
    if (!f) return;
    if (txsize >= 1 && txsize <= 127) f->size[txsize >> 5] |= 1u << (txsize & 31);
    else f->size[0] |= 1u;
    f->style |= (txface & 0xFF);
}

static int pu_note_pixpat(PUSurvey *s, uint32_t p, uint32_t end, uint32_t *next, uint32_t fg,
                          uint32_t bk) {
    Pat pat;
    memset(&pat, 0, sizeof pat);
    uint32_t nxt = p;
    if (!pict_read_pixpat(&pat, p, end, &nxt)) return 0;
    if (pat.type == 1 && pat.rgb) {
        for (int i = 0; i < pat.w * pat.h; i++) pu_add_color(s, pat.rgb[i]);
    } else {
        pu_note_shape(s, fg, bk);
    }
    pat_free(&pat);
    *next = nxt;
    return 1;
}

/* Scan a PICT definition (version 1, 2 or extended version 2) into a survey. */
static int pu_scan_pict(PUSurvey *s, uint32_t base, uint32_t size) {
    if (!base || size < 12) return 0;
    Rect frame = rd_rect(base + 2);
    pu_init(s, frame);
    uint32_t p = base + 10, end = base + size;
    int v1 = RD16(p) == 0x1101;
    int v2 = RD16(p) == 0x0011;
    if (!v1 && !v2) return 0;
    if (v1) p += 2;
    uint32_t fg = 0x000000u, bk = 0xFFFFFFu;
    int txfont = 0, txsize = 12, txface = 0;
    int found_end = 0;
    while (p < end) {
        int op;
        if (v1) {
            op = RD8(p++);
        } else {
            if ((p - base) & 1) {
                if (p >= end) break;
                p++;
            }
            if (p + 2 > end) break;
            op = RD16(p);
            p += 2;
        }
        if (op == 0x00FF) { found_end = 1; break; }
        switch (op) {
        case 0x0000: break;
        case 0x0011:
            if (p + 2 > end) goto fail;
            p += 2;
            break;
        case 0x02FF: break;
        case 0x0C00: {
            if (p + 24 > end) goto fail;
            int pv = (int16_t)RD16(p);
            if (pv == (int16_t)0xFFFE) {
                s->hRes = RD32(p + 4);
                s->vRes = RD32(p + 8);
                s->sourceRect = rd_rect(p + 12);
            } else if (pv == (int16_t)0xFFFF) {
                Rect r;
                r.top = (int16_t)(RD32(p + 4) >> 16);
                r.left = (int16_t)(RD32(p + 8) >> 16);
                r.bottom = (int16_t)(RD32(p + 12) >> 16);
                r.right = (int16_t)(RD32(p + 16) >> 16);
                s->sourceRect = r;
            } else {
                s->hRes = RD32(p + 4);
                s->vRes = RD32(p + 8);
                s->sourceRect = rd_rect(p + 12);
            }
            p += 24;
            break;
        }
        case 0x001C: break;
        case 0x001D: case 0x001F:
            if (p + 6 > end) goto fail;
            p += 6;
            break;
        case 0x001E: break;
        case 0x0001: {
            if (p + 2 > end) goto fail;
            int rsize = (int16_t)RD16(p);
            if (rsize < 2) rsize = 2;
            if (p + (uint32_t)rsize > end) goto fail;
            p += (uint32_t)rsize;
            break;
        }
        case 0x0002: case 0x0009: case 0x000A:
        case 0x0010: /* TxRatio */
            if (op == 0x0010) {
                if (p + 8 > end) goto fail;
                p += 8;
            } else {
                if (p + 8 > end) goto fail;
                p += 8;
            }
            break;
        case 0x0003:
            if (p + 2 > end) goto fail;
            txfont = (int16_t)RD16(p);
            p += 2;
            break;
        case 0x0004:
            if (p + 1 > end) goto fail;
            txface = RD8(p);
            p += 1;
            break;
        case 0x0005: case 0x0008: case 0x000D:
            if (p + 2 > end) goto fail;
            if (op == 0x000D) txsize = (int16_t)RD16(p);
            p += 2;
            break;
        case 0x0006: case 0x000B: case 0x000C:
            if (p + 4 > end) goto fail;
            p += 4;
            break;
        case 0x0007:
            if (p + 4 > end) goto fail;
            p += 4;
            break;
        case 0x000E:
            if (p + 4 > end) goto fail;
            fg = classic_color((int32_t)RD32(p));
            p += 4;
            break;
        case 0x000F:
            if (p + 4 > end) goto fail;
            bk = classic_color((int32_t)RD32(p));
            p += 4;
            break;
        case 0x0012: case 0x0013: case 0x0014: {
            uint32_t nxt = p;
            if (!pu_note_pixpat(s, p, end, &nxt, fg, bk)) goto fail;
            p = nxt;
            break;
        }
        case 0x0015: case 0x0016:
            if (p + 2 > end) goto fail;
            p += 2;
            break;
        case 0x0017: case 0x0018: case 0x0019: goto fail;
        case 0x001A:
            if (p + 6 > end) goto fail;
            fg = rgb_from_mac(p);
            p += 6;
            break;
        case 0x001B:
            if (p + 6 > end) goto fail;
            bk = rgb_from_mac(p);
            p += 6;
            break;
        case 0x0020: case 0x0021: {
            int dln = op == 0x0020 ? 8 : 4;
            if (p + (uint32_t)dln > end) goto fail;
            p += (uint32_t)dln;
            s->line++;
            pu_note_shape(s, fg, bk);
            break;
        }
        case 0x0022:
            if (p + 6 > end) goto fail;
            p += 6;
            s->line++;
            pu_note_shape(s, fg, bk);
            break;
        case 0x0023:
            if (p + 2 > end) goto fail;
            p += 2;
            s->line++;
            pu_note_shape(s, fg, bk);
            break;
        case 0x0024: case 0x0025: case 0x0026: case 0x0027:
        case 0x002D: case 0x002E: case 0x002F: {
            if (p + 2 > end) goto fail;
            int dl = (int16_t)RD16(p);
            if (dl < 0 || p + 2 + (uint32_t)dl > end) goto fail;
            p += 2 + (uint32_t)dl;
            break;
        }
        case 0x0028: {
            if (p + 5 > end) goto fail;
            int len = RD8(p + 4);
            if (p + 5 + (uint32_t)len > end) goto fail;
            p += 5 + (uint32_t)len;
            s->text++;
            pu_note_font(s, txfont, txsize, txface);
            pu_note_shape(s, fg, bk);
            break;
        }
        case 0x0029: case 0x002A: {
            if (p + 2 > end) goto fail;
            int len = RD8(p + 1);
            if (p + 2 + (uint32_t)len > end) goto fail;
            p += 2 + (uint32_t)len;
            s->text++;
            pu_note_font(s, txfont, txsize, txface);
            pu_note_shape(s, fg, bk);
            break;
        }
        case 0x002B: {
            if (p + 3 > end) goto fail;
            int len = RD8(p + 2);
            if (p + 3 + (uint32_t)len > end) goto fail;
            p += 3 + (uint32_t)len;
            s->text++;
            pu_note_font(s, txfont, txsize, txface);
            pu_note_shape(s, fg, bk);
            break;
        }
        case 0x002C: {
            if (p + 5 > end) goto fail;
            int dl = (int16_t)RD16(p);
            int nl = RD8(p + 4);
            int adv;
            if (dl >= 3 && p + 2 + (uint32_t)dl <= end) adv = 2 + dl;
            else {
                if (p + 5 + (uint32_t)nl > end) goto fail;
                adv = 5 + nl;
            }
            int nlen = nl;
            if (nlen > adv - 5) nlen = adv - 5;
            if (nlen < 0) nlen = 0;
            char name[64];
            memset(name, 0, sizeof name);
            for (int i = 0; i < nlen && i < 63; i++) name[i] = (char)RD8(p + 5 + (uint32_t)i);
            pu_font_name(s, (int16_t)RD16(p + 2), name, nlen < 63 ? nlen : 63);
            p += (uint32_t)adv;
            break;
        }
        case 0x0030: case 0x0031: case 0x0032: case 0x0033: case 0x0034:
            if (p + 8 > end) goto fail;
            p += 8;
            s->rect++;
            pu_note_shape(s, fg, bk);
            break;
        case 0x0035: case 0x0036: case 0x0037:
            if (p + 8 > end) goto fail;
            p += 8;
            break;
        case 0x0038: case 0x0039: case 0x003A: case 0x003B: case 0x003C:
            s->rect++;
            pu_note_shape(s, fg, bk);
            break;
        case 0x003D: case 0x003E: case 0x003F: break;
        case 0x0040: case 0x0041: case 0x0042: case 0x0043: case 0x0044:
            if (p + 8 > end) goto fail;
            p += 8;
            s->rrect++;
            pu_note_shape(s, fg, bk);
            break;
        case 0x0045: case 0x0046: case 0x0047:
            if (p + 8 > end) goto fail;
            p += 8;
            break;
        case 0x0048: case 0x0049: case 0x004A: case 0x004B: case 0x004C:
            s->rrect++;
            pu_note_shape(s, fg, bk);
            break;
        case 0x004D: case 0x004E: case 0x004F: break;
        case 0x0050: case 0x0051: case 0x0052: case 0x0053: case 0x0054:
            if (p + 8 > end) goto fail;
            p += 8;
            s->oval++;
            pu_note_shape(s, fg, bk);
            break;
        case 0x0055: case 0x0056: case 0x0057:
            if (p + 8 > end) goto fail;
            p += 8;
            break;
        case 0x0058: case 0x0059: case 0x005A: case 0x005B: case 0x005C:
            s->oval++;
            pu_note_shape(s, fg, bk);
            break;
        case 0x005D: case 0x005E: case 0x005F: break;
        case 0x0060: case 0x0061: case 0x0062: case 0x0063: case 0x0064:
            if (p + 12 > end) goto fail;
            p += 12;
            s->arc++;
            pu_note_shape(s, fg, bk);
            break;
        case 0x0065: case 0x0066: case 0x0067:
            if (p + 12 > end) goto fail;
            p += 12;
            break;
        case 0x0068: case 0x0069: case 0x006A: case 0x006B: case 0x006C:
            if (p + 4 > end) goto fail;
            p += 4;
            s->arc++;
            pu_note_shape(s, fg, bk);
            break;
        case 0x006D: case 0x006E: case 0x006F:
            if (p + 4 > end) goto fail;
            p += 4;
            break;
        case 0x0070: case 0x0071: case 0x0072: case 0x0073: case 0x0074: {
            if (p + 2 > end) goto fail;
            int psize = (int16_t)RD16(p);
            if (psize < 2) psize = 2;
            if (p + (uint32_t)psize > end) goto fail;
            p += (uint32_t)psize;
            s->poly++;
            pu_note_shape(s, fg, bk);
            break;
        }
        case 0x0075: case 0x0076: case 0x0077: {
            if (p + 2 > end) goto fail;
            int psize = (int16_t)RD16(p);
            if (psize < 2) psize = 2;
            if (p + (uint32_t)psize > end) goto fail;
            p += (uint32_t)psize;
            break;
        }
        case 0x0078: case 0x0079: case 0x007A: case 0x007B: case 0x007C:
            s->poly++;
            pu_note_shape(s, fg, bk);
            break;
        case 0x007D: case 0x007E: case 0x007F: break;
        case 0x0080: case 0x0081: case 0x0082: case 0x0083: case 0x0084: {
            if (p + 2 > end) goto fail;
            int rsize = (int16_t)RD16(p);
            if (rsize < 2) rsize = 2;
            if (p + (uint32_t)rsize > end) goto fail;
            p += (uint32_t)rsize;
            s->rgn++;
            pu_note_shape(s, fg, bk);
            break;
        }
        case 0x0085: case 0x0086: case 0x0087: {
            if (p + 2 > end) goto fail;
            int rsize = (int16_t)RD16(p);
            if (rsize < 2) rsize = 2;
            if (p + (uint32_t)rsize > end) goto fail;
            p += (uint32_t)rsize;
            break;
        }
        case 0x0088: case 0x0089: case 0x008A: case 0x008B: case 0x008C:
            s->rgn++;
            pu_note_shape(s, fg, bk);
            break;
        case 0x008D: case 0x008E: case 0x008F: break;
        case 0x0090: case 0x0091: case 0x0098: case 0x0099: case 0x009A: case 0x009B:
            if (!pict_bits(NULL, &p, end, op, frame, frame, s)) goto fail;
            break;
        case 0x0092: case 0x0093: case 0x0094: case 0x0095: case 0x0096: case 0x0097:
        case 0x009C: case 0x009D: case 0x009E: case 0x009F:
        case 0x00A2: case 0x00A3: case 0x00A4: case 0x00A5: case 0x00A6: case 0x00A7:
        case 0x00A8: case 0x00A9: case 0x00AA: case 0x00AB: case 0x00AC: case 0x00AD:
        case 0x00AE: case 0x00AF: {
            if (p + 2 > end) goto fail;
            int dl = (int16_t)RD16(p);
            if (dl < 0 || p + 2 + (uint32_t)dl > end) goto fail;
            p += 2 + (uint32_t)dl;
            break;
        }
        case 0x00A0:
            if (p + 2 > end) goto fail;
            pu_add_comment(s, (int16_t)RD16(p));
            p += 2;
            break;
        case 0x00A1: {
            if (p + 4 > end) goto fail;
            int16_t kind = (int16_t)RD16(p);
            int sz = (int16_t)RD16(p + 2);
            if (sz < 0 || p + 4 + (uint32_t)sz > end) goto fail;
            pu_add_comment(s, kind);
            p += 4 + (uint32_t)sz;
            break;
        }
        default:
            if (op >= 0x00B0 && op <= 0x00CF) break;
            if (op >= 0x00D0 && op <= 0x00FE) {
                if (p + 4 > end) goto fail;
                uint32_t dl = RD32(p);
                if (dl > end - p - 4) goto fail;
                p += 4 + dl;
                break;
            }
            if (op >= 0x0100 && op <= 0x7FFF) {
                uint32_t dl = (uint32_t)(op >> 8) * 2u;
                if (dl > end - p) goto fail;
                p += dl;
                break;
            }
            if (op >= 0x8000 && op <= 0x80FF) break;
            if (op >= 0x8100) {
                if (p + 4 > end) goto fail;
                uint32_t dl = RD32(p);
                if (dl > end - p - 4) goto fail;
                p += 4 + dl;
                break;
            }
            goto fail;
        }
    }
    if (!found_end) return 0;
    return 1;
fail:
    return 0;
}

static int pu_scan_pixmap(PUSurvey *s, uint32_t pmh) {
    uint32_t pmp = pmh ? deref(pmh) : 0;
    if (!pmp) return 0;
    Surface surf = surface_from_bits(pmp);
    Rect b = rd_rect(pmp + 6);
    int w = b.right - b.left, h = b.bottom - b.top;
    memset(s, 0, sizeof *s);
    s->hRes = RD32(pmp + 22);
    s->vRes = RD32(pmp + 26);
    s->depth = (int16_t)RD16(pmp + 32);
    s->sourceRect = b;
    s->pixmap = 1;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) pu_add_color(s, surf_get_rgb(&surf, x, y));
    return 1;
}

typedef struct { uint32_t rgb; uint32_t count; } PUColorCount;

static int pu_cmp_u32(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

static int pu_cmp_i16(const void *a, const void *b) {
    int x = *(const int16_t *)a, y = *(const int16_t *)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

static PUColorCount *pu_color_counts(const PUSurvey *s, int *out_n) {
    *out_n = 0;
    if (!s || s->ncol == 0) return NULL;
    uint32_t *v = (uint32_t *)malloc(s->ncol * sizeof(uint32_t));
    if (!v) return NULL;
    memcpy(v, s->col_in, s->ncol * sizeof(uint32_t));
    qsort(v, s->ncol, sizeof(uint32_t), pu_cmp_u32);
    size_t cap = 16, n = 0;
    PUColorCount *out = (PUColorCount *)malloc(cap * sizeof *out);
    if (!out) { free(v); return NULL; }
    size_t i = 0;
    while (i < s->ncol) {
        size_t j = i;
        while (j < s->ncol && v[j] == v[i]) j++;
        if (n == cap) {
            cap *= 2;
            PUColorCount *nn = (PUColorCount *)realloc(out, cap * sizeof *out);
            if (!nn) { free(out); free(v); return NULL; }
            out = nn;
        }
        out[n].rgb = v[i];
        out[n].count = (uint32_t)(j - i);
        n++;
        i = j;
    }
    free(v);
    *out_n = (int)n;
    return out;
}

static int pu_cmp_popular(const void *a, const void *b) {
    const PUColorCount *x = (const PUColorCount *)a, *y = (const PUColorCount *)b;
    if (x->count != y->count) return x->count > y->count ? -1 : 1;
    return x->rgb < y->rgb ? -1 : x->rgb > y->rgb ? 1 : 0;
}

static uint32_t pu_luma(uint32_t rgb) {
    uint32_t r = (rgb >> 16) & 0xFFu, g = (rgb >> 8) & 0xFFu, b = rgb & 0xFFu;
    return r * 3u + g * 6u + b;
}

static int pu_cmp_median(const void *a, const void *b) {
    const PUColorCount *x = (const PUColorCount *)a, *y = (const PUColorCount *)b;
    uint32_t lx = pu_luma(x->rgb), ly = pu_luma(y->rgb);
    if (lx != ly) return lx < ly ? -1 : 1;
    return x->rgb < y->rgb ? -1 : x->rgb > y->rgb ? 1 : 0;
}

static int pu_is_bw(uint32_t rgb) { return rgb == 0x000000u || rgb == 0xFFFFFFu; }

static int pu_select_colors(const PUSurvey *s, int suppress_bw, int pick, int requested,
                            uint32_t *chosen) {
    int n = 0;
    PUColorCount *all = pu_color_counts(s, &n);
    if (!all) return 0;
    PUColorCount *cand = (PUColorCount *)malloc(sizeof(PUColorCount) * (size_t)(n > 0 ? n : 1));
    if (!cand) { free(all); return 0; }
    int nc = 0;
    for (int i = 0; i < n; i++)
        if (!(suppress_bw && pu_is_bw(all[i].rgb))) cand[nc++] = all[i];
    free(all);
    int want = requested;
    if (want > nc) want = nc;
    if (want < 0) want = 0;
    if (want > 0) {
        int median = pick == 2;
        qsort(cand, (size_t)nc, sizeof *cand, median ? pu_cmp_median : pu_cmp_popular);
        if (!median || nc <= want) {
            for (int i = 0; i < want; i++) chosen[i] = cand[i].rgb;
        } else {
            uint64_t total = 0;
            for (int i = 0; i < nc; i++) total += cand[i].count;
            if (total == 0) {
                for (int i = 0; i < want; i++) chosen[i] = cand[i].rgb;
            } else {
                int j = 0;
                uint64_t cum = 0;
                for (int k = 0; k < want && j < nc; k++) {
                    uint64_t target = ((uint64_t)(2 * k + 1) * total) / (uint64_t)(2 * want);
                    while (j + 1 < nc && cum + cand[j].count <= target) {
                        cum += cand[j].count;
                        j++;
                    }
                    chosen[k] = cand[j].rgb;
                    cum += cand[j].count;
                    j++;
                }
            }
        }
    }
    free(cand);
    return want;
}

static int pu_check_params(int version, int verb, int colors_req, int pick, int is_pixmap) {
    if (version != 0) return pictInfoVersionErr;
    int allowed = is_pixmap ? 0x13 : 0x1F;
    if (verb & ~allowed) return pictInfoVerbErr;
    if (verb & 3) {
        if (colors_req < 1 || colors_req > 256) return colorsRequestedErr;
    } else if (colors_req < 0 || colors_req > 256) {
        return colorsRequestedErr;
    }
    if (pick < 0) return cantLoadPickMethodErr;
    if (pick > 2) {
        if (pick < 128) return cantLoadPickMethodErr;
        uint32_t len = 0;
        if (!rsrc_raw(FOURCC('c', 'p', 'm', 't'), (int16_t)pick, &len)) return cantLoadPickMethodErr;
    }
    return 0;
}

static const char *pu_font_display_name(const PUFontEntry *f) {
    if (f->have_name) return f->name;
    return pu_family_name(f->pict_id);
}

static int pu_build_info(const PUSurvey *s, uint32_t info, int verb, int colors_req, int pick) {
    if (!info) return paramErr;
    int nall = 0;
    PUColorCount *all = pu_color_counts(s, &nall);
    free(all);
    uint32_t chosen[256];
    int ns = 0;
    if (verb & 3) ns = pu_select_colors(s, (verb & 16) != 0, pick, colors_req, chosen);
    for (int i = 0; i < 104; i++) WR8(info + (uint32_t)i, 0);
    WR16(info + 0, 0);
    WR32(info + 2, (uint32_t)nall);
    if (verb & 1) {
        uint32_t cth = mm_new_handle(8u + 8u * (uint32_t)colors_req);
        if (!cth) return memFullErr;
        uint32_t p = deref(cth);
        memset(mem + p, 0, 8 + 8 * (size_t)colors_req);
        WR32(p, 0);
        WR16(p + 4, 0x8000);
        WR16(p + 6, (uint16_t)(colors_req - 1));
        for (int i = 0; i < colors_req; i++) {
            uint32_t e = p + 8 + (uint32_t)i * 8;
            WR16(e, (uint16_t)i);
            rgb_to_mac(i < ns ? chosen[i] : 0u, e + 2);
        }
        WR32(info + 10, cth);
    }
    if (verb & 2) {
        uint32_t pal[256];
        int np = ns;
        for (int i = 0; i < ns; i++) pal[i] = chosen[i];
        if (!(verb & 16)) {
            static const uint32_t bw[2] = {0x000000u, 0xFFFFFFu};
            for (int k = 0; k < 2; k++) {
                int have = 0;
                for (int i = 0; i < np; i++)
                    if (pal[i] == bw[k]) { have = 1; break; }
                if (!have && np < colors_req) pal[np++] = bw[k];
            }
        }
        uint32_t ph = mm_new_handle(16u + 16u * (uint32_t)np);
        if (!ph) return memFullErr;
        uint32_t pp = deref(ph);
        memset(mem + pp, 0, 16 + 16 * (size_t)np);
        WR16(pp, (uint16_t)np);
        for (int i = 0; i < np; i++) {
            uint32_t e = pp + 16 + (uint32_t)i * 16;
            rgb_to_mac(pal[i], e);
            WR16(e + 6, 0);
            WR16(e + 8, 0);
        }
        WR32(info + 6, ph);
    }
    WR32(info + 14, s->hRes);
    WR32(info + 18, s->vRes);
    WR16(info + 22, (uint16_t)(int16_t)s->depth);
    wr_rect(info + 24, s->sourceRect);
    WR32(info + 32, (uint32_t)s->text);
    WR32(info + 36, (uint32_t)s->line);
    WR32(info + 40, (uint32_t)s->rect);
    WR32(info + 44, (uint32_t)s->rrect);
    WR32(info + 48, (uint32_t)s->oval);
    WR32(info + 52, (uint32_t)s->arc);
    WR32(info + 56, (uint32_t)s->poly);
    WR32(info + 60, (uint32_t)s->rgn);
    WR32(info + 64, (uint32_t)s->bitmap);
    WR32(info + 68, (uint32_t)s->pixmap);
    if (verb & 4) {
        WR32(info + 72, (uint32_t)s->comment);
        if (s->ncomment_ids > 0) {
            int n = s->ncomment_ids;
            int16_t *ids = (int16_t *)malloc(sizeof(int16_t) * (size_t)n);
            if (!ids) return memFullErr;
            memcpy(ids, s->comment_ids, sizeof(int16_t) * (size_t)n);
            qsort(ids, (size_t)n, sizeof(int16_t), pu_cmp_i16);
            int uniq = 0;
            for (int i = 0; i < n; ) {
                int j = i;
                while (j < n && ids[j] == ids[i]) j++;
                uniq++;
                i = j;
            }
            uint32_t ch = mm_new_handle(4u * (uint32_t)uniq);
            if (!ch) { free(ids); return memFullErr; }
            uint32_t cp = deref(ch);
            memset(mem + cp, 0, 4 * (size_t)uniq);
            int out_i = 0;
            for (int i = 0; i < n; ) {
                int j = i;
                while (j < n && ids[j] == ids[i]) j++;
                WR16(cp + (uint32_t)out_i * 4u, (uint16_t)(j - i));
                WR16(cp + (uint32_t)out_i * 4u + 2u, (uint16_t)ids[i]);
                out_i++;
                i = j;
            }
            free(ids);
            WR32(info + 76, (uint32_t)uniq);
            WR32(info + 80, ch);
        }
    }
    if (verb & 8) {
        WR32(info + 84, (uint32_t)s->nfonts);
        if (s->nfonts > 0) {
            size_t nameslen = 0;
            for (int i = 0; i < s->nfonts; i++) {
                const char *nm = pu_font_display_name(&s->fonts[i]);
                size_t l = strlen(nm);
                if (l > 63) l = 63;
                nameslen += 1 + l;
            }
            uint32_t nh = mm_new_handle((uint32_t)nameslen);
            uint32_t fh = mm_new_handle(26u * (uint32_t)s->nfonts);
            if (!nh || !fh) {
                if (nh) mm_dispose_handle(nh);
                if (fh) mm_dispose_handle(fh);
                return memFullErr;
            }
            uint32_t np = deref(nh), fp = deref(fh);
            memset(mem + np, 0, nameslen);
            memset(mem + fp, 0, 26 * (size_t)s->nfonts);
            uint32_t nameoff = 0;
            for (int i = 0; i < s->nfonts; i++) {
                const PUFontEntry *f = &s->fonts[i];
                const char *nm = pu_font_display_name(f);
                size_t l = strlen(nm);
                if (l > 63) l = 63;
                WR8(np + nameoff, (uint32_t)l);
                for (size_t k = 0; k < l; k++) WR8(np + nameoff + 1u + (uint32_t)k, (uint8_t)nm[k]);
                uint32_t sp = fp + (uint32_t)i * 26u;
                int sys = font_family_from_name(nm);
                if (sys < 0) sys = f->pict_id;
                WR16(sp + 0, (uint16_t)f->pict_id);
                WR16(sp + 2, (uint16_t)sys);
                for (int k = 0; k < 4; k++) WR32(sp + 4u + (uint32_t)k * 4u, f->size[k]);
                WR16(sp + 20, (uint16_t)f->style);
                WR32(sp + 22, nameoff);
                nameoff += 1u + (uint32_t)l;
            }
            WR32(info + 88, fh);
            WR32(info + 92, nh);
        }
    }
    return 0;
}

static void pu_merge(PUSurvey *dst, PUSurvey *src) {
    int empty = dst->ncol == 0 && dst->text == 0 && dst->line == 0 && dst->rect == 0 &&
                dst->rrect == 0 && dst->oval == 0 && dst->arc == 0 && dst->poly == 0 &&
                dst->rgn == 0 && dst->bitmap == 0 && dst->pixmap == 0;
    if (empty) {
        dst->hRes = src->hRes;
        dst->vRes = src->vRes;
        dst->sourceRect = src->sourceRect;
        dst->depth = src->depth;
    } else {
        if (src->hRes > dst->hRes) dst->hRes = src->hRes;
        if (src->vRes > dst->vRes) dst->vRes = src->vRes;
        if (src->depth > dst->depth) dst->depth = src->depth;
        Rect a = dst->sourceRect, b = src->sourceRect;
        dst->sourceRect = mkrect(a.top < b.top ? a.top : b.top, a.left < b.left ? a.left : b.left,
                                 a.bottom > b.bottom ? a.bottom : b.bottom,
                                 a.right > b.right ? a.right : b.right);
    }
    dst->text += src->text;
    dst->line += src->line;
    dst->rect += src->rect;
    dst->rrect += src->rrect;
    dst->oval += src->oval;
    dst->arc += src->arc;
    dst->poly += src->poly;
    dst->rgn += src->rgn;
    dst->bitmap += src->bitmap;
    dst->pixmap += src->pixmap;
    dst->comment += src->comment;
    if (src->ncol > 0) {
        if (dst->ncol + src->ncol > dst->capcol) {
            size_t cap = dst->capcol ? dst->capcol : 256;
            while (cap < dst->ncol + src->ncol) cap *= 2;
            uint32_t *n = (uint32_t *)realloc(dst->col_in, cap * sizeof(uint32_t));
            if (n) { dst->col_in = n; dst->capcol = cap; }
        }
        if (dst->ncol + src->ncol <= dst->capcol) {
            memcpy(dst->col_in + dst->ncol, src->col_in, src->ncol * sizeof(uint32_t));
            dst->ncol += src->ncol;
        }
    }
    for (int i = 0; i < src->ncomment_ids; i++) pu_add_comment(dst, src->comment_ids[i]);
    /* pu_add_comment also increments comment; undo the duplicate total */
    dst->comment -= src->comment;
    if (dst->comment < 0) dst->comment = 0;
    for (int i = 0; i < src->nfont_names; i++)
        pu_font_name(dst, src->font_names[i].id, src->font_names[i].name,
                     (int)strlen(src->font_names[i].name));
    for (int i = 0; i < src->nfonts; i++) {
        const PUFontEntry *sf = &src->fonts[i];
        PUFontEntry *df = pu_font(dst, sf->pict_id);
        if (!df) continue;
        for (int k = 0; k < 4; k++) df->size[k] |= sf->size[k];
        df->style |= sf->style;
        if (sf->have_name) {
            memset(df->name, 0, sizeof df->name);
            memcpy(df->name, sf->name, sizeof df->name);
            df->have_name = 1;
        }
    }
}

#define MAX_PICT_INFO_IDS 8
typedef struct {
    int in_use;
    uint32_t id;
    int verb, colors_req, pick;
    PUSurvey survey;
} PictInfoSlot;

static PictInfoSlot pict_info_slots[MAX_PICT_INFO_IDS];
static uint32_t pict_info_next_id = 1;

static PictInfoSlot *pict_info_find(uint32_t id) {
    if (!id) return NULL;
    for (int i = 0; i < MAX_PICT_INFO_IDS; i++)
        if (pict_info_slots[i].in_use && pict_info_slots[i].id == id) return &pict_info_slots[i];
    return NULL;
}

int qd_get_pict_info(uint32_t pich, uint32_t info, int verb, int colors_req, int pick, int version) {
    int err = pu_check_params(version, verb, colors_req, pick, 0);
    if (err) return err;
    if (!info) return paramErr;
    uint32_t base = pich ? deref(pich) : 0;
    if (!base) return pictureDataErr;
    PUSurvey sv;
    if (!pu_scan_pict(&sv, base, mm_handle_size(pich))) { pu_free(&sv); return pictureDataErr; }
    err = pu_build_info(&sv, info, verb, colors_req, pick);
    pu_free(&sv);
    return err;
}

int qd_get_pixmap_info(uint32_t pmh, uint32_t info, int verb, int colors_req, int pick, int version) {
    int err = pu_check_params(version, verb, colors_req, pick, 1);
    if (err) return err;
    if (!info) return paramErr;
    if (!pmh || !deref(pmh)) return pictureDataErr;
    PUSurvey sv;
    if (!pu_scan_pixmap(&sv, pmh)) { pu_free(&sv); return pictureDataErr; }
    err = pu_build_info(&sv, info, verb, colors_req, pick);
    pu_free(&sv);
    return err;
}

int qd_new_pict_info(uint32_t idp, int verb, int colors_req, int pick, int version) {
    int err = pu_check_params(version, verb, colors_req, pick, 0);
    if (err) return err;
    if (!idp) return paramErr;
    PictInfoSlot *slot = NULL;
    for (int i = 0; i < MAX_PICT_INFO_IDS; i++)
        if (!pict_info_slots[i].in_use) { slot = &pict_info_slots[i]; break; }
    if (!slot) return memFullErr;
    uint32_t id = pict_info_next_id++;
    if (!id) id = pict_info_next_id++;
    memset(slot, 0, sizeof *slot);
    slot->in_use = 1;
    slot->id = id;
    slot->verb = verb;
    slot->colors_req = colors_req;
    slot->pick = pick;
    WR32(idp, id);
    return 0;
}

int qd_record_pict_info(uint32_t id, uint32_t pich) {
    PictInfoSlot *slot = pict_info_find(id);
    if (!slot) return pictInfoIDErr;
    uint32_t base = pich ? deref(pich) : 0;
    if (!base) return pictureDataErr;
    PUSurvey tmp;
    if (!pu_scan_pict(&tmp, base, mm_handle_size(pich))) { pu_free(&tmp); return pictureDataErr; }
    pu_merge(&slot->survey, &tmp);
    pu_free(&tmp);
    return 0;
}

int qd_record_pixmap_info(uint32_t id, uint32_t pmh) {
    PictInfoSlot *slot = pict_info_find(id);
    if (!slot) return pictInfoIDErr;
    if (!pmh || !deref(pmh)) return pictureDataErr;
    PUSurvey tmp;
    if (!pu_scan_pixmap(&tmp, pmh)) { pu_free(&tmp); return pictureDataErr; }
    pu_merge(&slot->survey, &tmp);
    pu_free(&tmp);
    return 0;
}

int qd_retrieve_pict_info(uint32_t id, uint32_t info, int colors_req) {
    PictInfoSlot *slot = pict_info_find(id);
    if (!slot) return pictInfoIDErr;
    if (!info) return paramErr;
    if (colors_req < 0 || colors_req > slot->colors_req) return colorsRequestedErr;
    if ((slot->verb & 3) && colors_req < 1) return colorsRequestedErr;
    return pu_build_info(&slot->survey, info, slot->verb, colors_req, slot->pick);
}

int qd_dispose_pict_info(uint32_t id) {
    PictInfoSlot *slot = pict_info_find(id);
    if (!slot) return pictInfoIDErr;
    pu_free(&slot->survey);
    slot->in_use = 0;
    slot->id = 0;
    return 0;
}

void t_Pack15(uint32_t op) {
    (void)op;
    uint32_t sel = D(0) & 0xFFFFu;
    switch (sel) {
    case 0x0800: { /* GetPictInfo(pich; VAR info; verb; colors; pick; version) */
        int16_t version = (int16_t)pop_w(), pick = (int16_t)pop_w(), colors = (int16_t)pop_w();
        int16_t verb = (int16_t)pop_w();
        uint32_t info = pop_l(), pich = pop_l();
        ret_w((uint16_t)qd_get_pict_info(pich, info, verb, colors, pick, version));
        break;
    }
    case 0x0801: { /* GetPixMapInfo(pmh; VAR info; verb; colors; pick; version) */
        int16_t version = (int16_t)pop_w(), pick = (int16_t)pop_w(), colors = (int16_t)pop_w();
        int16_t verb = (int16_t)pop_w();
        uint32_t info = pop_l(), pmh = pop_l();
        ret_w((uint16_t)qd_get_pixmap_info(pmh, info, verb, colors, pick, version));
        break;
    }
    case 0x0602: { /* NewPictInfo(VAR id; verb; colors; pick; version) */
        int16_t version = (int16_t)pop_w(), pick = (int16_t)pop_w(), colors = (int16_t)pop_w();
        int16_t verb = (int16_t)pop_w();
        uint32_t idp = pop_l();
        ret_w((uint16_t)qd_new_pict_info(idp, verb, colors, pick, version));
        break;
    }
    case 0x0403: { /* RecordPictInfo(id; pich) */
        uint32_t pich = pop_l(), id = pop_l();
        ret_w((uint16_t)qd_record_pict_info(id, pich));
        break;
    }
    case 0x0404: { /* RecordPixMapInfo(id; pmh) */
        uint32_t pmh = pop_l(), id = pop_l();
        ret_w((uint16_t)qd_record_pixmap_info(id, pmh));
        break;
    }
    case 0x0505: { /* RetrievePictInfo(id; VAR info; colors) */
        int16_t colors = (int16_t)pop_w();
        uint32_t info = pop_l(), id = pop_l();
        ret_w((uint16_t)qd_retrieve_pict_info(id, info, colors));
        break;
    }
    case 0x0206: { /* DisposPictInfo(id) */
        uint32_t id = pop_l();
        ret_w((uint16_t)qd_dispose_pict_info(id));
        break;
    }
    default: rt_fatal("unsupported Pack15 selector %X", sel);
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
    TB(0xA836, t_GetMaskTable);
    TB(0xA831, t_Pack15);
    TB(0xA875, t_SetPortBits);
    TB(0xA876, t_PortSize);
    TB(0xA890, t_StdLine);
    TB(0xA8A0, t_StdRect);
    TB(0xA8AF, t_StdRRect);
    TB(0xA8B6, t_StdOval);
    TB(0xA8BD, t_StdArc);
    TB(0xA8C5, t_StdPoly);
    TB(0xA8D1, t_StdRgn);
    TB(0xA8D7, t_BitMapToRegion);
    TB(0xA8EB, t_StdBits);
    TB(0xA94F, t_DeltaPoint);
    TB(0xABCA, t_DeviceLoop);
    TB(0xA838, t_CalcMask);
    TB(0xA839, t_SeedFill);
    TB(0xA864, t_ColorBit);
    TB(0xA8B4, t_FillRoundRect);
    TB(0xA8BB, t_FillOval);
    TB(0xA8BE, t_FrameArc);
    TB(0xA8BF, t_PaintArc);
    TB(0xA8C0, t_EraseArc);
    TB(0xA8C1, t_InvertArc);
    TB(0xA8C2, t_FillArc);
    TB(0xA8C3, t_PtToAngle);
    TB(0xA8C4, t_AngleFromSlope);
    TB(0xA8C6, t_FramePoly);
    TB(0xA8C7, t_PaintPoly);
    TB(0xA8C8, t_ErasePoly);
    TB(0xA8C9, t_InvertPoly);
    TB(0xA8CA, t_FillPoly);
    TB(0xA8CB, t_OpenPoly);
    TB(0xA8CC, t_ClosePoly);
    TB(0xA8CD, t_KillPoly);
    TB(0xA8CE, t_OffsetPoly);
    TB(0xA8DA, t_OpenRgn);
    TB(0xA8DB, t_CloseRgn);
    TB(0xA8F1, t_StdComment);
    TB(0xA8F2, t_PicComment);
    TB(0xA8F3, t_OpenPicture);
    TB(0xA8ED, t_StdTxMeas);
    TB(0xA8EE, t_StdGetPic);
    TB(0xA8F0, t_StdPutPic);
    TB(0xA8F4, t_ClosePicture);
    TB(0xA8F8, t_ScalePt);
    TB(0xA8F9, t_MapPt);
    TB(0xA8FA, t_MapRect);
    TB(0xA8FB, t_MapRgn);
    TB(0xA8FC, t_MapPoly);
    TB(0xAA01, t_InitCPort);
    TB(0xAA02, t_CloseCPort);
    TB(0xAA03, t_NewPixMap);
    TB(0xAA04, t_DisposePixMap);
    TB(0xAA05, t_CopyPixMap);
    TB(0xAA06, t_SetPortPix);
    TB(0xAA09, t_CopyPixPat);
    TB(0xAA0D, t_MakeRGBPat);
    TB(0xAA0F, t_FillCOval);
    TB(0xAA10, t_FillCRoundRect);
    TB(0xAA11, t_FillCArc);
    TB(0xAA12, t_FillCRgn);
    TB(0xAA13, t_FillCPoly);
    TB(0xAA16, t_SetCPixel);
    TB(0xAA17, t_GetCPixel);
    TB(0xAA20, t_OpenCPicture);
    TB(0xAA21, t_OpColor);
    TB(0xAA22, t_HiliteColor);
    TB(0xAA28, t_GetCTSeed);
    TB(0xAA2C, t_TestDeviceAttribute);
    TB(0xAA2D, t_SetDeviceAttribute);
    TB(0xAA2E, t_InitGDevice);
    TB(0xAA2F, t_NewGDevice);
    TB(0xAA30, t_DisposeGDevice);
    TB(0xAA33, t_Color2Index);
    TB(0xAA34, t_Index2Color);
    TB(0xAA35, t_InvertColor);
    TB(0xAA36, t_RealColor);
    TB(0xAA37, t_GetSubTable);
    TB(0xAA39, t_MakeITable);
    TB(0xAA38, t_UpdatePixMap);
    TB(0xAA3A, t_AddSearch);
    TB(0xAA4C, t_DelSearch);
    TB(0xAA3E, t_ReserveEntry);
    TB(0xAA3F, t_SetEntries);
    TB(0xAA40, t_QDError);
    TB(0xAA4E, t_SetStdCProcs);
    TB(0xAA4F, t_CalcCMask);
    TB(0xAA50, t_SeedCFill);
    TB(0xAA51, t_CopyDeepMask);
    TB(0xAB1D, t_QDExtensions);
    TB(0xA861, t_Random);
    TB(0xA8EA, t_SetStdProcs);
    TB(0xA866, t_StuffHex);
}
