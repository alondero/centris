#pragma once
#include <stdint.h>

typedef struct {
    uint32_t *px;
    int w, h;
} Canvas;

typedef struct {
    uint32_t backdrop_top, backdrop_bottom;
    uint32_t surface, surface_raised, surface_hover;
    uint32_t line, text, text_muted, text_disabled;
    uint32_t accent, accent_text;
} UiTheme;

extern UiTheme ui_theme;
void ui_theme_set_accent(uint32_t rgb);

enum { ALPHA_SOLID = 255 };
static inline uint32_t ui_colour(uint32_t rgb, int alpha) { return (uint32_t)alpha << 24 | (rgb & 0xFFFFFF); }
uint32_t ui_mix(uint32_t a, uint32_t b, double share_of_b);

Canvas canvas_new(int w, int h);
void canvas_free(Canvas *c);
void canvas_clear(Canvas *c, uint32_t argb);
void canvas_fill(Canvas *c, double x, double y, double w, double h, uint32_t argb);
void canvas_round(Canvas *c, double x, double y, double w, double h, double radius, uint32_t argb);
void canvas_round_top(Canvas *c, double x, double y, double w, double h, double radius, uint32_t argb);
void canvas_ring(Canvas *c, double x, double y, double w, double h, double radius, double width, uint32_t argb);
void canvas_stroke(Canvas *c, double x0, double y0, double x1, double y1, double width, uint32_t argb);
void canvas_shadow(Canvas *c, double x, double y, double w, double h, double radius, double blur, int alpha);

int ui_text_width(const char *utf8, int px, int bold);
void canvas_text(Canvas *c, double x, double baseline, const char *utf8, int px, int bold, uint32_t argb);
void canvas_text_middle(Canvas *c, double x, double y, double h, const char *utf8, int px, int bold, uint32_t argb);
void ui_text_fit(const char *utf8, int px, int bold, int width, char *out, int cap);
