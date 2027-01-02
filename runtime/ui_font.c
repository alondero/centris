#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_SYNTHESIS_H
#endif
#include <math.h>
#include "qd.h"
#include "ui_canvas.h"

enum { GLYPH_SLOTS = 4096, GLYPHS_BEFORE_CLEARING = 3072 };

typedef struct {
    uint32_t key;
    int w, h, left, top;
    double advance;
    uint8_t *coverage;
} Glyph;

static Glyph glyphs[GLYPH_SLOTS];
static int nglyphs;

static uint32_t next_character(const char **text) {
    const unsigned char *s = (const unsigned char *)*text;
    int more = s[0] >= 0xF0 ? 3 : s[0] >= 0xE0 ? 2 : s[0] >= 0xC0 ? 1 : 0;
    uint32_t c = more == 3 ? s[0] & 0x07u : more == 2 ? s[0] & 0x0Fu : more == 1 ? s[0] & 0x1Fu : s[0];
    s++;
    for (; more > 0 && (*s & 0xC0) == 0x80; more--) c = c << 6 | (*s++ & 0x3Fu);
    *text = (const char *)s;
    return c;
}

static void forget_glyphs(void) {
    for (int i = 0; i < GLYPH_SLOTS; i++) free(glyphs[i].coverage);
    memset(glyphs, 0, sizeof glyphs);
    nglyphs = 0;
}

#ifdef _WIN32
static const MAT2 upright = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};

static HDC font_dc(int px, int bold) {
    static HDC dc;
    static HFONT font;
    static int font_px, font_bold;
    if (!dc) dc = CreateCompatibleDC(NULL);
    if (font && font_px == px && font_bold == bold) return dc;
    HFONT made = CreateFontW(-px, 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    SelectObject(dc, made);
    if (font) DeleteObject(font);
    font = made;
    font_px = px;
    font_bold = bold;
    return dc;
}

static void rasterise(Glyph *g, uint32_t character, int px, int bold) {
    enum { GREY_LEVELS = 64 };
    HDC dc = font_dc(px, bold);
    GLYPHMETRICS m;
    WCHAR wide = character < 0x10000 ? (WCHAR)character : L'?';
    DWORD size = GetGlyphOutlineW(dc, wide, GGO_GRAY8_BITMAP, &m, 0, NULL, &upright);
    if (size == GDI_ERROR) return;
    g->advance = m.gmCellIncX;
    if (!size) return;
    uint8_t *grey = (uint8_t *)malloc(size);
    g->coverage = (uint8_t *)malloc((size_t)m.gmBlackBoxX * m.gmBlackBoxY);
    if (grey && g->coverage && GetGlyphOutlineW(dc, wide, GGO_GRAY8_BITMAP, &m, size, grey, &upright) != GDI_ERROR) {
        g->w = (int)m.gmBlackBoxX;
        g->h = (int)m.gmBlackBoxY;
        g->left = m.gmptGlyphOrigin.x;
        g->top = m.gmptGlyphOrigin.y;
        int pitch = (g->w + 3) & ~3;
        for (int y = 0; y < g->h; y++)
            for (int x = 0; x < g->w; x++) {
                int level = grey[y * pitch + x] * 255 / GREY_LEVELS;
                g->coverage[y * g->w + x] = (uint8_t)(level > 255 ? 255 : level);
            }
    }
    free(grey);
}
#else
static FT_Face ui_face(int bold) {
    static FT_Library library;
    static FT_Face faces[2];
    static int tried[2];
    if (!tried[bold]) {
        tried[bold] = 1;
        const char *file = font_host_file(FONT_UI, bold);
        if (!library && FT_Init_FreeType(&library) != 0) library = NULL;
        if (library && file && FT_New_Face(library, file, 0, &faces[bold]) != 0) faces[bold] = NULL;
    }
    return faces[bold];
}

static void rasterise(Glyph *g, uint32_t character, int px, int bold) {
    FT_Face face = ui_face(bold);
    if (!face) return;
    FT_Set_Pixel_Sizes(face, 0, (FT_UInt)px);
    if (FT_Load_Char(face, character, FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT) != 0) return;
    if (bold && !(face->style_flags & FT_STYLE_FLAG_BOLD)) FT_GlyphSlot_Embolden(face->glyph);
    g->advance = face->glyph->advance.x / 64.0;
    if (FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL) != 0) return;
    const FT_Bitmap *bitmap = &face->glyph->bitmap;
    size_t size = (size_t)bitmap->width * bitmap->rows;
    if (!size || bitmap->pixel_mode != FT_PIXEL_MODE_GRAY) return;
    g->coverage = (uint8_t *)malloc(size);
    if (!g->coverage) return;
    g->w = (int)bitmap->width;
    g->h = (int)bitmap->rows;
    g->left = face->glyph->bitmap_left;
    g->top = face->glyph->bitmap_top;
    for (int y = 0; y < g->h; y++) memcpy(g->coverage + y * g->w, bitmap->buffer + y * bitmap->pitch, (size_t)g->w);
}
#endif

static const Glyph *glyph_of(uint32_t character, int px, int bold) {
    uint32_t key = (character & 0xFFFFF) << 11 | (uint32_t)(px & 0x3FF) << 1 | (uint32_t)bold;
    uint32_t at = key * 2654435761u >> 20;
    while (glyphs[at].key && glyphs[at].key != key) at = (at + 1) % GLYPH_SLOTS;
    if (glyphs[at].key) return &glyphs[at];
    if (nglyphs >= GLYPHS_BEFORE_CLEARING) {
        forget_glyphs();
        at = key * 2654435761u >> 20;
    }
    nglyphs++;
    glyphs[at].key = key;
    rasterise(&glyphs[at], character, px, bold);
    return &glyphs[at];
}

int ui_text_width(const char *utf8, int px, int bold) {
    double w = 0;
    while (*utf8) w += glyph_of(next_character(&utf8), px, bold)->advance;
    return (int)ceil(w);
}

static void blend_glyph(Canvas *c, const Glyph *g, int x, int y, uint32_t argb) {
    for (int gy = 0; gy < g->h; gy++) {
        if (y + gy < 0 || y + gy >= c->h) continue;
        for (int gx = 0; gx < g->w; gx++) {
            if (x + gx < 0 || x + gx >= c->w || !g->coverage[gy * g->w + gx]) continue;
            uint32_t *dst = &c->px[(y + gy) * c->w + x + gx];
            uint32_t a = (argb >> 24) * g->coverage[gy * g->w + gx] / 255, under = (*dst >> 24) * (255 - a) / 255, total = a + under;
            uint32_t out = total << 24;
            for (int shift = 0; total && shift <= 16; shift += 8)
                out |= ((((argb >> shift) & 0xFF) * a + ((*dst >> shift) & 0xFF) * under) / total) << shift;
            *dst = out;
        }
    }
}

void canvas_text(Canvas *c, double x, double baseline, const char *utf8, int px, int bold, uint32_t argb) {
    while (*utf8) {
        const Glyph *g = glyph_of(next_character(&utf8), px, bold);
        if (g->coverage) blend_glyph(c, g, (int)floor(x + 0.5) + g->left, (int)baseline - g->top, argb);
        x += g->advance;
    }
}
