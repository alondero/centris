#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include "redraw.h"

enum { REACH = 2, CORNERS = 4, GRID = 5, ALIKE = 24, FULL_WEIGHT = 256 };
typedef enum { SLOPE_EVEN, SLOPE_FLAT, SLOPE_STEEP, SLOPES } Slope;

typedef struct { uint16_t share[REDRAW_MOST * REDRAW_MOST]; } Mask;

int redraw_times_for(double scale) {
    int times = (int)ceil(scale - 0.01);
    return times < REDRAW_LEAST ? REDRAW_LEAST : times > REDRAW_MOST ? REDRAW_MOST : times;
}

static int larger(int a, int b) { return a > b ? a : b; }
static int smaller(int a, int b) { return a < b ? a : b; }

RedrawPart redraw_reach(RedrawPart r, int w, int h) {
    return (RedrawPart){larger(r.left - REACH, 0), larger(r.top - REACH, 0), smaller(r.right + REACH, w), smaller(r.bottom + REACH, h)};
}

static double beyond_line(Slope slope, double x, double y) {
    switch (slope) {
    case SLOPE_FLAT: return (0.5 * x + y - 1) / 1.118;
    case SLOPE_STEEP: return (x + 0.5 * y - 1) / 1.118;
    default: return (x + y - 1.5) / 1.414;
    }
}

static const Mask *masks_for(int times) {
    enum { SAMPLES = 8 };
    static Mask masks[REDRAW_MOST + 1][SLOPES];
    static bool made[REDRAW_MOST + 1];
    if (made[times]) return masks[times];
    for (int s = 0; s < SLOPES; s++)
        for (int y = 0; y < times; y++)
            for (int x = 0; x < times; x++) {
                int inside = 0;
                for (int sy = 0; sy < SAMPLES; sy++)
                    for (int sx = 0; sx < SAMPLES; sx++)
                        inside += beyond_line((Slope)s, (x + (sx + 0.5) / SAMPLES) / times, (y + (sy + 0.5) / SAMPLES) / times) > 0;
                masks[times][s].share[y * times + x] = (uint16_t)(inside * FULL_WEIGHT / (SAMPLES * SAMPLES));
            }
    made[times] = true;
    return masks[times];
}

static int unlike(uint32_t a, uint32_t b) {
    if (a == b) return 0;
    int r = (int)((a >> 16) & 0xFF) - (int)((b >> 16) & 0xFF), g = (int)((a >> 8) & 0xFF) - (int)((b >> 8) & 0xFF);
    int blue = (int)(a & 0xFF) - (int)(b & 0xFF);
    int y = (77 * r + 150 * g + 29 * blue) / 256, u = (blue - y) / 2, v = (r - y) * 3 / 4;
    return 3 * abs(y) + 2 * abs(u) + 2 * abs(v);
}

static bool alike(uint32_t a, uint32_t b) { return unlike(a, b) < ALIKE; }

static uint32_t mixed(uint32_t under, uint32_t over, int share) {
    uint32_t rb = ((under & 0xFF00FF) * (uint32_t)(FULL_WEIGHT - share) + (over & 0xFF00FF) * (uint32_t)share) >> 8 & 0xFF00FF;
    uint32_t g = ((under & 0x00FF00) * (uint32_t)(FULL_WEIGHT - share) + (over & 0x00FF00) * (uint32_t)share) >> 8 & 0x00FF00;
    return 0xFF000000u | rb | g;
}

typedef struct { const uint32_t *px; int w, h, x, y; } Spot;

static void around(const Spot *s, uint32_t around_it[GRID * GRID]) {
    for (int dy = -REACH; dy <= REACH; dy++) {
        int y = s->y + dy < 0 ? 0 : s->y + dy >= s->h ? s->h - 1 : s->y + dy;
        const uint32_t *row = s->px + (size_t)y * (size_t)s->w;
        for (int dx = -REACH; dx <= REACH; dx++) {
            int x = s->x + dx < 0 ? 0 : s->x + dx >= s->w ? s->w - 1 : s->x + dx;
            around_it[(dy + REACH) * GRID + dx + REACH] = row[x];
        }
    }
}

static int turned(int corner, int dx, int dy) {
    static const int turn[CORNERS][4] = {{1, 0, 0, 1}, {0, -1, 1, 0}, {-1, 0, 0, -1}, {0, 1, -1, 0}};
    const int *t = turn[corner];
    return (t[2] * dx + t[3] * dy + REACH) * GRID + t[0] * dx + t[1] * dy + REACH;
}

static size_t turned_back(int corner, int times, int x, int y) {
    int last = times - 1;
    switch (corner) {
    case 1: return (size_t)(x * times + last - y);
    case 2: return (size_t)((last - y) * times + last - x);
    case 3: return (size_t)((last - x) * times + y);
    default: return (size_t)(y * times + x);
    }
}

typedef struct { bool cut; Slope slope; uint32_t colour; } Cut;

static Cut cut_corner(const uint32_t around_it[GRID * GRID], int corner) {
#define AT(dx, dy) around_it[turned(corner, dx, dy)]
    Cut none = {false, SLOPE_EVEN, 0};
    uint32_t e = AT(0, 0), f = AT(1, 0), h = AT(0, 1);
    if (alike(e, f) || alike(e, h)) return none;
    uint32_t b = AT(0, -1), c = AT(1, -1), d = AT(-1, 0), g = AT(-1, 1), i = AT(1, 1);
    uint32_t f4 = AT(2, 0), i4 = AT(2, 1), h5 = AT(0, 2), i5 = AT(1, 2);
    int along = unlike(e, c) + unlike(e, g) + unlike(i, h5) + unlike(i, f4) + 4 * unlike(h, f);
    int across = unlike(h, d) + unlike(h, i5) + unlike(f, i4) + unlike(f, b) + 4 * unlike(e, i);
    if (along >= across) return none;
    bool line = (!alike(f, b) && !alike(f, c)) || (!alike(h, d) && !alike(h, g)) ||
                (alike(e, i) && ((!alike(f, f4) && !alike(f, i4)) || (!alike(h, h5) && !alike(h, i5)))) || alike(e, g) || alike(e, c);
    if (!line) return none;
    Cut cut = {true, SLOPE_EVEN, unlike(e, f) <= unlike(e, h) ? f : h};
    int flat = unlike(f, g), steep = unlike(h, c);
    bool can_be_flat = !alike(e, g) && !alike(d, g), can_be_steep = !alike(e, c) && !alike(b, c);
    if (can_be_flat && 2 * flat <= steep) cut.slope = SLOPE_FLAT;
    else if (can_be_steep && 2 * steep <= flat) cut.slope = SLOPE_STEEP;
    return cut;
#undef AT
}

static bool plain(const Spot *s) {
    if (s->x < 1 || s->y < 1 || s->x + 1 >= s->w || s->y + 1 >= s->h) return false;
    const uint32_t *e = s->px + (size_t)s->y * (size_t)s->w + s->x;
    return e[0] == e[1] && e[0] == e[-1] && e[0] == e[s->w] && e[0] == e[-s->w];
}

static void redraw_pixel(const Spot *s, int times, const Mask *masks, uint32_t *out, int out_row) {
    uint32_t centre = s->px[(size_t)s->y * (size_t)s->w + s->x] | 0xFF000000u;
    uint32_t cell[REDRAW_MOST * REDRAW_MOST];
    for (int i = 0; i < times * times; i++) cell[i] = centre;
    if (!plain(s)) {
        uint32_t around_it[GRID * GRID];
        around(s, around_it);
        for (int corner = 0; corner < CORNERS; corner++) {
            Cut cut = cut_corner(around_it, corner);
            if (!cut.cut) continue;
            for (int y = 0; y < times; y++)
                for (int x = 0; x < times; x++) {
                    int share = masks[cut.slope].share[y * times + x];
                    uint32_t *p = &cell[turned_back(corner, times, x, y)];
                    if (share) *p = mixed(*p, cut.colour, share);
                }
        }
    }
    for (int y = 0; y < times; y++)
        for (int x = 0; x < times; x++) out[(size_t)y * (size_t)out_row + (size_t)x] = cell[y * times + x];
}

void redraw_part(const uint32_t *from, int w, int h, int times, RedrawPart part, uint32_t *out) {
    const Mask *masks = masks_for(times);
    int out_row = (part.right - part.left) * times;
    for (int y = part.top; y < part.bottom; y++)
        for (int x = part.left; x < part.right; x++) {
            Spot s = {from, w, h, x, y};
            redraw_pixel(&s, times, masks, out + (size_t)((y - part.top) * times) * (size_t)out_row + (size_t)((x - part.left) * times), out_row);
        }
}

static uint8_t clamped(double v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v + 0.5); }

static uint32_t vivid(uint32_t rgb) {
    enum { BOOST_PERCENT = 22 };
    double r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
    double most = fmax(r, fmax(g, b)), least = fmin(r, fmin(g, b)), grey = 0.299 * r + 0.587 * g + 0.114 * b;
    double boost = 1 + BOOST_PERCENT / 100.0 * (1 - (most - least) / 255);
    return (uint32_t)clamped(grey + (r - grey) * boost) << 16 | (uint32_t)clamped(grey + (g - grey) * boost) << 8 | clamped(grey + (b - grey) * boost);
}

static const uint8_t *macintosh_curve(void) {
    static uint8_t curve[256];
    static bool made;
    for (int i = 0; !made && i < 256; i++) curve[i] = clamped(pow(i / 255.0, 1.8 / 2.2) * 255);
    made = true;
    return curve;
}

void tone_apply(Tone tone, uint32_t *argb, int count) {
    if (tone == TONE_ORIGINAL) return;
    const uint8_t *curve = macintosh_curve();
    uint32_t seen = 0, shown = 0;
    bool any = false;
    for (int i = 0; i < count; i++) {
        uint32_t in = argb[i];
        if (!any || in != seen) {
            any = true;
            seen = in;
            shown = tone == TONE_VIVID ? vivid(in)
                                       : (uint32_t)curve[(in >> 16) & 0xFF] << 16 | (uint32_t)curve[(in >> 8) & 0xFF] << 8 | curve[in & 0xFF];
            shown |= in & 0xFF000000u;
        }
        argb[i] = shown;
    }
}
