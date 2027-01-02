#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "ui_canvas.h"

UiTheme ui_theme = {
    .backdrop_top = 0x20242C,
    .backdrop_bottom = 0x0E1014,
    .surface = 0x1B1F26,
    .surface_raised = 0x262B34,
    .surface_hover = 0x333A46,
    .line = 0x3A414D,
    .text = 0xF1F3F6,
    .text_muted = 0xA3ACBA,
    .text_disabled = 0x69717E,
    .accent = 0x4C9AFF,
    .accent_text = 0x0B1220,
};

static double channel(uint32_t rgb, int shift) {
    double v = ((rgb >> shift) & 0xFF) / 255.0;
    return v <= 0.03928 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
}

static double luminance(uint32_t rgb) {
    return 0.2126 * channel(rgb, 16) + 0.7152 * channel(rgb, 8) + 0.0722 * channel(rgb, 0);
}

static double contrast(uint32_t a, uint32_t b) {
    double la = luminance(a), lb = luminance(b);
    return la > lb ? (la + 0.05) / (lb + 0.05) : (lb + 0.05) / (la + 0.05);
}

void ui_theme_set_accent(uint32_t rgb) {
    enum { DARK_INK = 0x0B1220, LIGHT_INK = 0xFFFFFF };
    ui_theme.accent = rgb;
    ui_theme.accent_text = contrast(rgb, DARK_INK) >= contrast(rgb, LIGHT_INK) ? DARK_INK : LIGHT_INK;
}

uint32_t ui_mix(uint32_t a, uint32_t b, double share_of_b) {
    uint32_t out = 0;
    for (int shift = 0; shift <= 16; shift += 8) {
        double v = ((a >> shift) & 0xFF) * (1 - share_of_b) + ((b >> shift) & 0xFF) * share_of_b;
        out |= (uint32_t)(v + 0.5) << shift;
    }
    return out;
}

Canvas canvas_new(int w, int h) {
    Canvas c = {NULL, 0, 0};
    if (w <= 0 || h <= 0) return c;
    c.px = (uint32_t *)calloc((size_t)w * (size_t)h, sizeof *c.px);
    if (!c.px) return c;
    c.w = w;
    c.h = h;
    return c;
}

void canvas_free(Canvas *c) {
    free(c->px);
    memset(c, 0, sizeof *c);
}

void canvas_clear(Canvas *c, uint32_t argb) {
    for (int i = 0; i < c->w * c->h; i++) c->px[i] = argb;
}

static void blend(uint32_t *dst, uint32_t argb, double coverage) {
    double a = (argb >> 24) / 255.0 * (coverage > 1 ? 1 : coverage);
    if (a <= 0) return;
    if (a >= 1) {
        *dst = argb | 0xFF000000u;
        return;
    }
    double under = (*dst >> 24) / 255.0 * (1 - a), total = a + under;
    uint32_t out = (uint32_t)(total * 255 + 0.5) << 24;
    for (int shift = 0; shift <= 16; shift += 8) {
        double v = (((argb >> shift) & 0xFF) * a + ((*dst >> shift) & 0xFF) * under) / total;
        out |= (uint32_t)(v + 0.5) << shift;
    }
    *dst = out;
}

typedef struct { int x0, y0, x1, y1; } Span;

static Span covered_pixels(const Canvas *c, double x0, double y0, double x1, double y1) {
    Span s = {(int)floor(x0), (int)floor(y0), (int)ceil(x1), (int)ceil(y1)};
    if (s.x0 < 0) s.x0 = 0;
    if (s.y0 < 0) s.y0 = 0;
    if (s.x1 > c->w) s.x1 = c->w;
    if (s.y1 > c->h) s.y1 = c->h;
    return s;
}

static double rounded_distance(double px, double py, double x, double y, double w, double h, double radius) {
    double cx = fabs(px - (x + w / 2)) - (w / 2 - radius), cy = fabs(py - (y + h / 2)) - (h / 2 - radius);
    double ox = cx > 0 ? cx : 0, oy = cy > 0 ? cy : 0, inside = cx > cy ? cx : cy;
    return sqrt(ox * ox + oy * oy) + (inside < 0 ? inside : 0) - radius;
}

static double clamped(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }
static double coverage_at(double distance) { return clamped(0.5 - distance, 0, 1); }

void canvas_round(Canvas *c, double x, double y, double w, double h, double radius, uint32_t argb) {
    radius = clamped(radius, 0, (w < h ? w : h) / 2);
    Span s = covered_pixels(c, x, y, x + w, y + h);
    for (int py = s.y0; py < s.y1; py++)
        for (int px = s.x0; px < s.x1; px++)
            blend(&c->px[py * c->w + px], argb, coverage_at(rounded_distance(px + 0.5, py + 0.5, x, y, w, h, radius)));
}

void canvas_fill(Canvas *c, double x, double y, double w, double h, uint32_t argb) { canvas_round(c, x, y, w, h, 0, argb); }

void canvas_round_top(Canvas *c, double x, double y, double w, double h, double radius, uint32_t argb) {
    Span s = covered_pixels(c, x, y, x + w, y + h);
    for (int py = s.y0; py < s.y1; py++)
        for (int px = s.x0; px < s.x1; px++)
            blend(&c->px[py * c->w + px], argb,
                  coverage_at(rounded_distance(px + 0.5, py + 0.5, x, y, w, h + 2 * radius, radius)));
}

void canvas_ring(Canvas *c, double x, double y, double w, double h, double radius, double width, uint32_t argb) {
    radius = clamped(radius, 0, (w < h ? w : h) / 2);
    Span s = covered_pixels(c, x, y, x + w, y + h);
    for (int py = s.y0; py < s.y1; py++)
        for (int px = s.x0; px < s.x1; px++) {
            double d = rounded_distance(px + 0.5, py + 0.5, x, y, w, h, radius);
            blend(&c->px[py * c->w + px], argb, coverage_at(d) - coverage_at(d + width));
        }
}

void canvas_stroke(Canvas *c, double x0, double y0, double x1, double y1, double width, uint32_t argb) {
    double r = width / 2, dx = x1 - x0, dy = y1 - y0, length2 = dx * dx + dy * dy;
    Span s = covered_pixels(c, (x0 < x1 ? x0 : x1) - r - 1, (y0 < y1 ? y0 : y1) - r - 1, (x0 > x1 ? x0 : x1) + r + 1,
                            (y0 > y1 ? y0 : y1) + r + 1);
    for (int py = s.y0; py < s.y1; py++)
        for (int px = s.x0; px < s.x1; px++) {
            double ax = px + 0.5 - x0, ay = py + 0.5 - y0;
            double along = length2 > 0 ? clamped((ax * dx + ay * dy) / length2, 0, 1) : 0;
            blend(&c->px[py * c->w + px], argb, coverage_at(hypot(ax - along * dx, ay - along * dy) - r));
        }
}

void canvas_shadow(Canvas *c, double x, double y, double w, double h, double radius, double blur, int alpha) {
    Span s = covered_pixels(c, x - blur, y - blur, x + w + blur, y + h + blur);
    for (int py = s.y0; py < s.y1; py++)
        for (int px = s.x0; px < s.x1; px++) {
            double d = rounded_distance(px + 0.5, py + 0.5, x, y, w, h, radius);
            double t = clamped(1 - (d + blur * 0.25) / (blur * 1.25), 0, 1);
            blend(&c->px[py * c->w + px], ui_colour(0x000000, alpha), t * t * (3 - 2 * t));
        }
}

void canvas_text_middle(Canvas *c, double x, double y, double h, const char *utf8, int px, int bold, uint32_t argb) {
    double cap_height = px * 0.72;
    canvas_text(c, x, floor(y + (h + cap_height) / 2 + 0.5), utf8, px, bold, argb);
}

void ui_text_fit(const char *utf8, int px, int bold, int width, char *out, int cap) {
    static const char ellipsis[] = "\xE2\x80\xA6";
    size_t n = strlen(utf8), room = (size_t)cap - sizeof ellipsis;
    if (n < (size_t)cap && ui_text_width(utf8, px, bold) <= width) {
        memcpy(out, utf8, n + 1);
        return;
    }
    if (n > room) n = room;
    for (;;) {
        while (n > 0 && ((unsigned char)utf8[n] & 0xC0) == 0x80) n--;
        memcpy(out, utf8, n);
        memcpy(out + n, ellipsis, sizeof ellipsis);
        if (n == 0 || ui_text_width(out, px, bold) <= width) return;
        n--;
    }
}
