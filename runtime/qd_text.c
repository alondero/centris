#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <unistd.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_SYNTHESIS_H
#endif
#include "qd.h"
#include "display.h"
#include "notice.h"

static const uint16_t mac_roman_hi[128] = {
    0x00C4, 0x00C5, 0x00C7, 0x00C9, 0x00D1, 0x00D6, 0x00DC, 0x00E1, 0x00E0, 0x00E2, 0x00E4, 0x00E3, 0x00E5, 0x00E7, 0x00E9, 0x00E8,
    0x00EA, 0x00EB, 0x00ED, 0x00EC, 0x00EE, 0x00EF, 0x00F1, 0x00F3, 0x00F2, 0x00F4, 0x00F6, 0x00F5, 0x00FA, 0x00F9, 0x00FB, 0x00FC,
    0x2020, 0x00B0, 0x00A2, 0x00A3, 0x00A7, 0x2022, 0x00B6, 0x00DF, 0x00AE, 0x00A9, 0x2122, 0x00B4, 0x00A8, 0x2260, 0x00C6, 0x00D8,
    0x221E, 0x00B1, 0x2264, 0x2265, 0x00A5, 0x00B5, 0x2202, 0x2211, 0x220F, 0x03C0, 0x222B, 0x00AA, 0x00BA, 0x03A9, 0x00E6, 0x00F8,
    0x00BF, 0x00A1, 0x00AC, 0x221A, 0x0192, 0x2248, 0x2206, 0x00AB, 0x00BB, 0x2026, 0x00A0, 0x00C0, 0x00C3, 0x00D5, 0x0152, 0x0153,
    0x2013, 0x2014, 0x201C, 0x201D, 0x2018, 0x2019, 0x00F7, 0x25CA, 0x00FF, 0x0178, 0x2044, 0x20AC, 0x2039, 0x203A, 0xFB01, 0xFB02,
    0x2021, 0x00B7, 0x201A, 0x201E, 0x2030, 0x00C2, 0x00CA, 0x00C1, 0x00CB, 0x00C8, 0x00CD, 0x00CE, 0x00CF, 0x00CC, 0x00D3, 0x00D4,
    0xF8FF, 0x00D2, 0x00DA, 0x00DB, 0x00D9, 0x0131, 0x02C6, 0x02DC, 0x00AF, 0x02D8, 0x02D9, 0x02DA, 0x00B8, 0x02DD, 0x02DB, 0x02C7};

uint32_t mac_roman_unicode(int byte) {
    byte &= 0xFF;
    return byte < 0x80 ? (uint32_t)byte : (uint32_t)mac_roman_hi[byte - 128];
}

int mac_roman_from_unicode(uint32_t cp) {
    if (cp < 0x80) return (int)cp;
    for (int i = 0; i < 128; i++)
        if (mac_roman_hi[i] == cp) return 128 + i;
    return '?';
}

typedef struct { int family, size, face; Strike *s; } StrikeCache;
static StrikeCache cache[64];
static int ncache;
static int fscale_disable;

static uint16_t be16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }

static Strike *strike_from_nfnt(const uint8_t *f) {
    int first = (int16_t)be16(f + 2), last = (int16_t)be16(f + 4);
    int kernMax = (int16_t)be16(f + 8);
    int fh = (int16_t)be16(f + 14);
    int owtloc = (int)be16(f + 16);
    int rowWords = (int16_t)be16(f + 24);
    Strike *s = (Strike *)calloc(1, sizeof(Strike));
    s->ascent = (int16_t)be16(f + 18);
    s->descent = (int16_t)be16(f + 20);
    s->leading = (int16_t)be16(f + 22);
    s->widMax = (int16_t)be16(f + 6);
    s->height = fh;
    const uint8_t *img = f + 26;
    int rowBytes = rowWords * 2;
    const uint8_t *loc = img + rowBytes * fh;
    const uint8_t *ow = f + 16 + owtloc * 2;
    int nglyph = last - first + 2;
    for (int c = 0; c < 256; c++) {
        int gi = (c >= first && c <= last) ? c - first : nglyph - 1;
        uint16_t owv = be16(ow + gi * 2);
        if (owv == 0xFFFF) {
            gi = nglyph - 1;
            owv = be16(ow + gi * 2);
            if (c < 32) { s->width[c] = 0; continue; }
            if (c == ' ') { s->width[c] = (int16_t)(owv & 0xFF); continue; }
        }
        int x0 = be16(loc + gi * 2), x1 = be16(loc + gi * 2 + 2);
        int w = x1 - x0;
        s->width[c] = (int16_t)(owv & 0xFF);
        s->xoff[c] = (int16_t)(kernMax + (owv >> 8));
        s->gw[c] = (int16_t)(w < 0 ? 0 : w);
        if (w > 0) {
            s->bits[c] = (uint8_t *)calloc((size_t)w * fh, 1);
            for (int y = 0; y < fh; y++)
                for (int x = 0; x < w; x++) {
                    int bx = x0 + x;
                    s->bits[c][y * w + x] = (img[y * rowBytes + (bx >> 3)] >> (7 - (bx & 7))) & 1;
                }
        }
    }
    return s;
}

typedef struct { uint32_t type; int16_t family_id, id; int size; } FontResource;

static const uint8_t *app_font(int family, int size, FontResource *found) {
    uint32_t len;
    for (int id = 0; id < 1024; id++) {
        const uint8_t *fond = rsrc_raw(FOURCC('F', 'O', 'N', 'D'), (int16_t)id, &len);
        if (!fond) continue;
        if ((int16_t)be16(fond + 2) != family) continue;
        int n = (int16_t)be16(fond + 52) + 1;
        int best = -1, bestd = 1 << 30, bestsize = 0;
        for (int i = 0; i < n; i++) {
            const uint8_t *a = fond + 54 + i * 6;
            int fs = (int16_t)be16(a), st = (int16_t)be16(a + 2), fid = (int16_t)be16(a + 4);
            if (st != 0) continue;
            int d = abs(fs - size);
            if (d < bestd) { bestd = d; best = fid; bestsize = fs; }
        }
        if (best < 0) return NULL;
        static const uint32_t strike_types[] = { FOURCC('N', 'F', 'N', 'T'), FOURCC('F', 'O', 'N', 'T') };
        for (int i = 0; i < 2; i++) {
            const uint8_t *f = rsrc_raw(strike_types[i], (int16_t)best, &len);
            if (!f) continue;
            *found = (FontResource){ strike_types[i], (int16_t)id, (int16_t)best, bestsize };
            return f;
        }
        return NULL;
    }
    return NULL;
}

#ifdef _WIN32
static Strike *strike_from_system(int family, int size, int face) {
    const char *name = "Tahoma";
    int weight = FW_NORMAL;
    switch (family) {
    case 0: name = "Tahoma"; weight = FW_BOLD; break;
    case 2: case 20: name = "Times New Roman"; break;
    case 4: case 22: name = "Courier New"; break;
    case 21: name = "Arial"; break;
    default: name = "Tahoma"; break;
    }
    if (face & 1) weight = FW_BOLD;
    HDC dc = CreateCompatibleDC(NULL);
    HFONT f = CreateFontA(-size, 0, 0, 0, weight, (face & 2) ? TRUE : FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY, DEFAULT_PITCH, name);
    HGDIOBJ oldf = SelectObject(dc, f);
    TEXTMETRICA tm;
    GetTextMetricsA(dc, &tm);
    Strike *s = (Strike *)calloc(1, sizeof(Strike));
    s->ascent = tm.tmAscent;
    s->descent = tm.tmDescent;
    s->leading = tm.tmExternalLeading;
    s->widMax = tm.tmMaxCharWidth;
    s->height = tm.tmHeight;
    int cw = tm.tmMaxCharWidth * 2 + 16, ch = tm.tmHeight;
    BITMAPINFO bi = {0};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = cw;
    bi.bmiHeader.biHeight = -ch;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void *bits = NULL;
    HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    HGDIOBJ oldb = SelectObject(dc, bm);
    SetTextColor(dc, RGB(0, 0, 0));
    SetBkMode(dc, TRANSPARENT);
    for (int c = 32; c < 256; c++) {
        if (c == 127) continue;
        wchar_t wc = c < 128 ? (wchar_t)c : (wchar_t)mac_roman_hi[c - 128];
        SIZE sz;
        GetTextExtentPoint32W(dc, &wc, 1, &sz);
        s->width[c] = (int16_t)sz.cx;
        memset(bits, 0xFF, (size_t)cw * ch * 4);
        TextOutW(dc, 8, 0, &wc, 1);
        GdiFlush();
        uint32_t *px = (uint32_t *)bits;
        int minx = cw, maxx = -1;
        for (int y = 0; y < ch; y++)
            for (int x = 0; x < cw; x++)
                if ((px[y * cw + x] & 0xFFFFFF) != 0xFFFFFF) {
                    if (x < minx) minx = x;
                    if (x > maxx) maxx = x;
                }
        if (maxx < 0) continue;
        int w = maxx - minx + 1;
        s->gw[c] = (int16_t)w;
        s->xoff[c] = (int16_t)(minx - 8);
        s->bits[c] = (uint8_t *)calloc((size_t)w * ch, 1);
        for (int y = 0; y < ch; y++)
            for (int x = 0; x < w; x++) s->bits[c][y * w + x] = (px[y * cw + minx + x] & 0xFFFFFF) != 0xFFFFFF;
    }
    SelectObject(dc, oldb);
    SelectObject(dc, oldf);
    DeleteObject(bm);
    DeleteObject(f);
    DeleteDC(dc);
    return s;
}

#else
#define FT_FONT_SLOTS 20
static char ft_font_file[FT_FONT_SLOTS][RT_PATH_MAX];
static int ft_font_state[FT_FONT_SLOTS];
static FT_Library ft_lib;
static int ft_lib_state;

static int ft_style_slot(int family, int face) {
    int cls = (family == 2 || family == 20) ? 1 : (family == 4 || family == 22) ? 2 : family == 21 ? 3 : family == FONT_UI ? 4 : 0;
    int style = ((face & 1) ? 1 : 0) | ((face & 2) ? 2 : 0);
    return cls * 4 + style;
}

#ifdef __ANDROID__
static int ft_locate_font(int slot) {
    static const char *const files[5][4] = {
        {"Roboto-Regular", "Roboto-Bold", "Roboto-Italic", "Roboto-BoldItalic"},
        {"NotoSerif-Regular", "NotoSerif-Bold", "NotoSerif-Italic", "NotoSerif-BoldItalic"},
        {"DroidSansMono", "DroidSansMono", "DroidSansMono", "DroidSansMono"},
        {"Roboto-Regular", "Roboto-Bold", "Roboto-Italic", "Roboto-BoldItalic"},
        {"Roboto-Regular", "Roboto-Medium", "Roboto-Italic", "Roboto-MediumItalic"},
    };
    const char *const choices[] = {files[slot / 4][slot % 4], files[slot / 4][0], files[0][0], "DroidSans"};
    for (int i = 0; i < 4; i++) {
        snprintf(ft_font_file[slot], sizeof ft_font_file[slot], "/system/fonts/%s.ttf", choices[i]);
        if (access(ft_font_file[slot], R_OK) == 0) return 1;
    }
    return 0;
}

static void ft_apply_style(FT_Face ft, int face) {
    if ((face & 1) && !(ft->style_flags & FT_STYLE_FLAG_BOLD)) FT_GlyphSlot_Embolden(ft->glyph);
    if ((face & 2) && !(ft->style_flags & FT_STYLE_FLAG_ITALIC)) FT_GlyphSlot_Oblique(ft->glyph);
}
#else
static void ft_apply_style(FT_Face ft, int face) {
    (void)ft;
    (void)face;
}

static int ft_locate_font(int slot) {
    static const char *const generic[5] = {"sans-serif", "Times New Roman,serif", "Courier New,monospace",
                                          "Arial,sans-serif", "Inter,Noto Sans,Open Sans,Cantarell,Ubuntu,Roboto,Arial,sans-serif"};
    static const char *const fallback[5][3] = {
        {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
         "/usr/share/fonts/TTF/DejaVuSans.ttf",
         "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf"},
        {"/usr/share/fonts/truetype/liberation/LiberationSerif-Regular.ttf",
         "/usr/share/fonts/truetype/dejavu/DejaVuSerif.ttf",
         "/usr/share/fonts/TTF/DejaVuSerif.ttf"},
        {"/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
         "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
         "/usr/share/fonts/TTF/DejaVuSansMono.ttf"},
        {"/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
         "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
         "/usr/share/fonts/TTF/DejaVuSans.ttf"},
        {"/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
         "/usr/share/fonts/noto/NotoSans-Regular.ttf",
         "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf"},
    };
    int cls = slot / 4, style = slot % 4;
    const char *attrs = style == 0 ? "" : style == 1 ? ":weight=bold" : style == 2 ? ":slant=italic" : ":weight=bold:slant=italic";
    char cmd[256];
    snprintf(cmd, sizeof cmd, "fc-match -f '%%{file}\\n' '%s%s' 2>/dev/null", generic[cls], attrs);
    FILE *p = popen(cmd, "r");
    if (p) {
        if (fgets(ft_font_file[slot], sizeof ft_font_file[slot], p)) {
            size_t n = strcspn(ft_font_file[slot], "\r\n");
            ft_font_file[slot][n] = 0;
        } else {
            ft_font_file[slot][0] = 0;
        }
        pclose(p);
        if (ft_font_file[slot][0] && access(ft_font_file[slot], R_OK) == 0) return 1;
    }
    ft_font_file[slot][0] = 0;
    for (int i = 0; i < 3; i++)
        if (access(fallback[cls][i], R_OK) == 0) {
            snprintf(ft_font_file[slot], sizeof ft_font_file[slot], "%s", fallback[cls][i]);
            return 1;
        }
    return 0;
}
#endif

const char *font_host_file(int family, int face) {
    int slot = ft_style_slot(family, face);
    if (ft_font_state[slot] == 0) ft_font_state[slot] = ft_locate_font(slot) ? 1 : -1;
    return ft_font_state[slot] > 0 ? ft_font_file[slot] : NULL;
}

static Strike *strike_empty(int size) {
    Strike *s = (Strike *)calloc(1, sizeof *s);
    if (size < 1) size = 12;
    s->ascent = size * 3 / 4;
    if (s->ascent < 1) s->ascent = 1;
    s->descent = size - s->ascent;
    if (s->descent < 0) s->descent = 0;
    s->height = s->ascent + s->descent;
    int adv = size / 2 > 0 ? size / 2 : 1;
    for (int c = 32; c < 256; c++) s->width[c] = (int16_t)adv;
    s->widMax = (int16_t)adv;
    return s;
}

static Strike *strike_from_system(int family, int size, int face) {
    const char *file = font_host_file(family, face);
    if (!file) return strike_empty(size);
    if (!ft_lib_state) ft_lib_state = FT_Init_FreeType(&ft_lib) == 0 ? 1 : -1;
    if (ft_lib_state < 0) return strike_empty(size);
    FT_Face ft;
    if (FT_New_Face(ft_lib, file, 0, &ft) != 0) return strike_empty(size);
    if (FT_Set_Pixel_Sizes(ft, 0, (FT_UInt)(size > 0 ? size : 12)) != 0) {
        FT_Done_Face(ft);
        return strike_empty(size);
    }
    int asc = (int)((ft->size->metrics.ascender + 63) >> 6);
    int desc = (int)((-ft->size->metrics.descender + 63) >> 6);
    if (asc < 1) asc = size * 3 / 4;
    if (asc < 1) asc = 1;
    if (desc < 0) desc = 0;
    Strike *s = (Strike *)calloc(1, sizeof *s);
    s->ascent = asc;
    s->descent = desc;
    s->height = asc + desc > 0 ? asc + desc : 1;
    s->leading = 0;
    int widmax = 0;
    for (int c = 32; c < 256; c++) {
        if (c == 127) continue;
        FT_UInt gi = FT_Get_Char_Index(ft, mac_roman_unicode(c));
        if (!gi) {
            s->width[c] = (int16_t)(size / 2 + 1);
            continue;
        }
        if (FT_Load_Glyph(ft, gi, FT_LOAD_DEFAULT | FT_LOAD_TARGET_MONO) != 0) continue;
        ft_apply_style(ft, face);
        int adv = (int)((ft->glyph->metrics.horiAdvance + 32) >> 6);
        if (adv < 0) adv = 0;
        s->width[c] = (int16_t)adv;
        if (adv > widmax) widmax = adv;
        if (ft->glyph->format != FT_GLYPH_FORMAT_BITMAP &&
            FT_Render_Glyph(ft->glyph, FT_RENDER_MODE_MONO) != 0)
            continue;
        FT_Bitmap *bm = &ft->glyph->bitmap;
        int gw = (int)bm->width, gh = (int)bm->rows;
        s->xoff[c] = (int16_t)ft->glyph->bitmap_left;
        s->gw[c] = (int16_t)gw;
        if (gw <= 0 || gh <= 0) continue;
        s->bits[c] = (uint8_t *)calloc((size_t)gw * (size_t)s->height, 1);
        if (!s->bits[c]) continue;
        int oy = s->ascent - ft->glyph->bitmap_top;
        for (int y = 0; y < gh; y++) {
            int dy = oy + y;
            if (dy < 0 || dy >= s->height) continue;
            for (int x = 0; x < gw; x++) {
                int on = 0;
                if (bm->pixel_mode == FT_PIXEL_MODE_MONO)
                    on = (bm->buffer[y * bm->pitch + (x >> 3)] >> (7 - (x & 7))) & 1;
                else if (bm->pixel_mode == FT_PIXEL_MODE_GRAY)
                    on = bm->buffer[y * bm->pitch + x] >= 128;
                if (on) s->bits[c][dy * gw + x] = 1;
            }
        }
    }
    s->widMax = (int16_t)widmax;
    FT_Done_Face(ft);
    return s;
}
#endif

static void set_line_height(Strike *s, int ascent, int descent, int leading) {
    s->leading = leading;
    if (s->ascent == ascent && s->descent == descent) return;
    int height = ascent + descent, shift = ascent - s->ascent;
    for (int c = 0; c < 256; c++) {
        if (!s->bits[c]) continue;
        size_t w = (size_t)s->gw[c];
        uint8_t *rows = (uint8_t *)calloc(w * (size_t)height + 1, 1);
        if (!rows) rt_fatal("out of memory for a font");
        for (int y = 0; y < s->height; y++)
            if (y + shift >= 0 && y + shift < height) memcpy(rows + (size_t)(y + shift) * w, s->bits[c] + (size_t)y * w, w);
        free(s->bits[c]);
        s->bits[c] = rows;
    }
    s->ascent = ascent;
    s->descent = descent;
    s->height = height;
}

static Strike *strike_with_mac_line_height(int family, int size, int face) {
    enum { geneva = 3, courier = 22, courierAscentPerMille = 754, courierDescentPerMille = 246 };
    Strike *s = strike_from_system(family, size, face);
    if (family == geneva) set_line_height(s, size, size / 4, (size + 6) / 12);
    if (family == courier)
        set_line_height(s, (size * courierAscentPerMille + 500) / 1000, (size * courierDescentPerMille + 500) / 1000, 0);
    return s;
}

static int actual_family(int family) {
    enum { applicationFont = 1, geneva = 3 };
    return family == applicationFont ? geneva : family;
}

int font_actual_size(int family, int size) {
    enum { systemFont = 0, SYSTEM_SIZE = 12 };
    return size <= 0 || family == systemFont ? SYSTEM_SIZE : size;
}

const Strike *font_strike(int family, int size, int face) {
    family = actual_family(family);
    size = font_actual_size(family, size);
    face &= 3;
    for (int i = 0; i < ncache; i++)
        if (cache[i].family == family && cache[i].size == size && cache[i].face == face) return cache[i].s;
    Strike *s = NULL;
    FontResource resource;
    const uint8_t *f = app_font(family, size, &resource);
    if (f) {
        s = strike_from_nfnt(f);
        s->synthetic_bold = face & 1;
    } else s = strike_with_mac_line_height(family, size, face);
    if (ncache < 64) {
        cache[ncache].family = family;
        cache[ncache].size = size;
        cache[ncache].face = face;
        cache[ncache].s = s;
        ncache++;
    }
    return s;
}

int text_width(int family, int size, int face, const uint8_t *s, int n) {
    const Strike *st = font_strike(family, size, face);
    int bold = st->synthetic_bold;
    int w = 0;
    for (int i = 0; i < n; i++) w += st->width[s[i]] + bold;
    return w;
}

void text_wrap_line(int family, int size, int face, const uint8_t *s, int start, int n, int width,
                    int *end, int *next) {
    int j = start, last_space = -1;
    while (j < n && s[j] != '\r') {
        if (j > start && text_width(family, size, face, s + start, j - start + 1) > width) break;
        if (s[j] == ' ') last_space = j;
        j++;
    }
    if (j < n && s[j] == '\r') *end = j;
    else if (j < n && last_space > start) *end = last_space;
    else *end = j;
    *next = *end < n && (s[*end] == '\r' || s[*end] == ' ') ? *end + 1 : *end;
}

void font_info(int family, int size, int face, int *ascent, int *descent, int *widMax, int *leading) {
    const Strike *st = font_strike(family, size, face);
    if (ascent) *ascent = st->ascent;
    if (descent) *descent = st->descent;
    if (widMax) *widMax = st->widMax;
    if (leading) *leading = st->leading;
}

int ctx_draw_text(DrawCtx *c, int h, int v, const uint8_t *s, int n, int family, int size, int face, int mode) {
    const Strike *st = font_strike(family, size, face);
    int bold = st->synthetic_bold;
    int copy = (mode & 3) == 0;
    int x = h;
    for (int i = 0; i < n; i++) {
        int ch = s[i];
        const uint8_t *b = st->bits[ch];
        int w = b ? st->gw[ch] : 0, xoff = st->xoff[ch], adv = st->width[ch] + bold;
        if (copy) {
            int left = xoff < 0 ? xoff : 0, right = xoff + w + bold > adv ? xoff + w + bold : adv;
            for (int y = 0; y < st->height; y++) {
                int yy = v - st->ascent + y;
                for (int cx = left; cx < right; cx++) {
                    int px = x + cx, on = 0;
                    for (int pass = 0; pass <= bold && !on; pass++) {
                        int gx = cx - xoff - pass;
                        on = b && gx >= 0 && gx < w && b[y * w + gx];
                    }
                    if (hr_contains(&c->clip, px, yy)) ctx_put_bit(c, px, yy, on, mode);
                }
            }
        } else if (b) {
            for (int pass = 0; pass <= bold; pass++)
                for (int y = 0; y < st->height; y++) {
                    int yy = v - st->ascent + y;
                    for (int xx = 0; xx < w; xx++) {
                        if (!b[y * w + xx]) continue;
                        int px = x + xoff + xx + pass;
                        if (hr_contains(&c->clip, px, yy)) ctx_put_bit(c, px, yy, 1, mode);
                    }
                }
        }
        x += adv;
    }
    if (face & 4) { /* underline */
        for (int px = h; px < x; px++)
            if (hr_contains(&c->clip, px, v + 1)) ctx_put_bit(c, px, v + 1, 1, mode);
    }
    return x - h;
}

int font_family_from_name(const char *name) {
    static const struct { const char *n; int id; } fams[] = {
        {"Chicago", 0}, {"New York", 2}, {"Geneva", 3}, {"Monaco", 4}, {"Venice", 5}, {"London", 6},
        {"Athens", 7}, {"San Francisco", 8}, {"Toronto", 9}, {"Cairo", 11}, {"Los Angeles", 12},
        {"Times", 20}, {"Helvetica", 21}, {"Courier", 22}, {"Symbol", 23}};
    for (size_t i = 0; i < sizeof fams / sizeof fams[0]; i++)
        if (!rt_stricmp(fams[i].n, name)) return fams[i].id;
    return -1;
}

static int port_extra(uint32_t port, int ch) {
    int e = 0;
    if (ch == ' ') e += (int32_t)RD32(port + PORT_SPEXTRA) >> 16;
    if (port_is_color(port)) e += (int16_t)RD16(port + CPORT_CHEXTRA);
    return e;
}

int port_text_width(uint32_t port, const uint8_t *s, int n) {
    int fam = (int16_t)RD16(port + PORT_TXFONT), size = (int16_t)RD16(port + PORT_TXSIZE), face = RD8(port + PORT_TXFACE);
    int w = text_width(fam, size, face, s, n);
    for (int i = 0; i < n; i++) w += port_extra(port, s[i]);
    return w;
}

void port_draw_text(uint32_t port, const uint8_t *s, int n) {
    int fam = (int16_t)RD16(port + PORT_TXFONT), size = (int16_t)RD16(port + PORT_TXSIZE), face = RD8(port + PORT_TXFACE);
    int mode = RD16(port + PORT_TXMODE);
    int v = (int16_t)RD16(port + PORT_PNLOC), h = (int16_t)RD16(port + PORT_PNLOC + 2);
    int adv = 0;
    if (qd_pict_recording()) qd_pict_text(h, v, s, n);
    if (rt_trace_traps) {
        char t[256];
        int k = n < 255 ? n : 255;
        memcpy(t, s, k);
        t[k] = 0;
        DrawCtx dc;
        ctx_from_port(&dc, port);
        Rect cb = hr_bbox(&dc.clip);
        rt_log("  text \"%s\" at (%d,%d) port %06X font %d size %d face %d mode %d fg %06X clip (%d,%d,%d,%d) "
               "surface %06X depth %d bounds (%d,%d)",
               t, h, v, port, fam, size, face, mode, dc.fg, cb.left, cb.top, cb.right, cb.bottom, dc.s.base,
               dc.s.depth, dc.s.bounds.left, dc.s.bounds.top);
        ctx_free(&dc);
    }
    if ((int16_t)RD16(port + PORT_PNVIS) >= 0) {
        DrawCtx c;
        ctx_from_port(&c, port);
        for (int i = 0; i < n; i++) {
            adv += ctx_draw_text(&c, h + adv, v, s + i, 1, fam, size, face, mode);
            adv += port_extra(port, s[i]);
        }
        if (c.s.base == display_front_page())
            notice_text_drawn(s, n, mkrect(v - size - c.s.bounds.top, h - c.s.bounds.left, v + 1 - c.s.bounds.top, h + adv - c.s.bounds.left));
        ctx_free(&c);
    } else {
        adv = port_text_width(port, s, n);
    }
    WR16(port + PORT_PNLOC + 2, (uint16_t)(h + adv));
}

static uint32_t cur(void) {
    uint32_t p = qd_port();
    if (!p) rt_fatal("text call with no port");
    return p;
}

static void draw_mem_text(uint32_t addr, int n) {
    uint8_t buf[512];
    if (n > 512) n = 512;
    if (n <= 0) return;
    for (int i = 0; i < n; i++) buf[i] = (uint8_t)RD8(addr + i);
    port_draw_text(cur(), buf, n);
}

static int mem_text_width(uint32_t addr, int n) {
    uint8_t buf[512];
    if (n > 512) n = 512;
    if (n <= 0) return 0;
    for (int i = 0; i < n; i++) buf[i] = (uint8_t)RD8(addr + i);
    return port_text_width(cur(), buf, n);
}

int text_visible_length(uint32_t text, int n) {
    while (n > 0 && (RD8(text + n - 1) == ' ' || RD8(text + n - 1) == '\r')) n--;
    return n;
}

void text_draw_justified(uint32_t text, int n, int slop) {
    uint32_t port = cur(), extra = RD32(port + PORT_SPEXTRA);
    int spaces = 0, seen = 0, from = 0;
    for (int i = 0; i < n; i++) spaces += RD8(text + i) == ' ';
    for (int i = 0; i < n; i++) {
        if (RD8(text + i) != ' ') continue;
        int share = slop * (seen + 1) / spaces - slop * seen / spaces;
        seen++;
        WR32(port + PORT_SPEXTRA, extra + ((uint32_t)share << 16));
        draw_mem_text(text + from, i + 1 - from);
        from = i + 1;
    }
    WR32(port + PORT_SPEXTRA, extra);
    draw_mem_text(text + from, n - from);
}

int text_line_break(uint32_t text, int from, int to, int line_start, int *width, int *end) {
    int w = 0, word_end = -1;
    for (int i = from; i < to; i++) {
        int ch = RD8(text + i);
        if (ch == '\r') {
            *end = i + 1;
            return TEXT_BREAK_WORD;
        }
        w += mem_text_width(text + i, 1);
        if (ch == ' ') {
            word_end = i + 1;
        } else if (w > *width) {
            if (word_end < 0 && line_start) {
                *end = i > from ? i : from + 1;
                return TEXT_BREAK_CHAR;
            }
            *end = word_end < 0 ? from : word_end;
            return TEXT_BREAK_WORD;
        }
    }
    *width -= w;
    *end = to;
    return TEXT_BREAK_OVERFLOW;
}

void t_DrawChar(uint32_t op) { (void)op; uint8_t ch = (uint8_t)pop_char(); port_draw_text(cur(), &ch, 1); }
void t_DrawString(uint32_t op) { (void)op; uint32_t s = pop_l(); draw_mem_text(s + 1, RD8(s)); }
void t_DrawText(uint32_t op) {
    (void)op;
    int16_t count = pop_w(), first = pop_w();
    uint32_t buf = pop_l();
    if (rt_trace_traps) {
        char t[40];
        for (int i = 0; i < 32; i++) {
            uint8_t ch = (uint8_t)RD8(buf + i);
            t[i] = ch >= 32 && ch < 127 ? (char)ch : '.';
        }
        t[32] = 0;
        rt_log("  DrawText buf %06X first %d count %d [%s] caller %06X", buf, first, count, t, RD32(A(6) + 4));
    }
    draw_mem_text(buf + first, count);
}
void t_StdText(uint32_t op) {
    (void)op;
    pop_l();
    pop_l();
    uint32_t buf = pop_l();
    int16_t count = pop_w();
    draw_mem_text(buf, count);
}
void t_TextWidth(uint32_t op) {
    (void)op;
    int16_t count = pop_w(), first = pop_w();
    uint32_t buf = pop_l();
    ret_w((uint16_t)mem_text_width(buf + first, count));
}
void t_StringWidth(uint32_t op) { (void)op; uint32_t s = pop_l(); ret_w((uint16_t)mem_text_width(s + 1, RD8(s))); }
void t_CharWidth(uint32_t op) {
    (void)op;
    uint8_t ch = (uint8_t)pop_char();
    ret_w((uint16_t)port_text_width(cur(), &ch, 1));
}
void t_TextFont(uint32_t op) {
    (void)op;
    int16_t v = pop_w();
    WR16(cur() + PORT_TXFONT, (uint16_t)v);
    qd_pict_text_word(0x0003, v);
}
void t_TextFace(uint32_t op) {
    (void)op;
    int v = POP16() & 0xFF;
    WR8(cur() + PORT_TXFACE, (uint8_t)v);
    qd_pict_text_byte(0x0004, v);
}
void t_TextMode(uint32_t op) {
    (void)op;
    int16_t v = pop_w();
    WR16(cur() + PORT_TXMODE, (uint16_t)v);
    qd_pict_text_word(0x0005, v);
}
void t_TextSize(uint32_t op) {
    (void)op;
    int16_t v = pop_w();
    WR16(cur() + PORT_TXSIZE, (uint16_t)v);
    qd_pict_text_word(0x000D, v);
}
void t_SpaceExtra(uint32_t op) {
    (void)op;
    uint32_t v = pop_l();
    WR32(cur() + PORT_SPEXTRA, v);
    qd_pict_text_long(0x0006, v);
}
void t_GetFontInfo(uint32_t op) {
    (void)op;
    uint32_t info = pop_l(), p = cur();
    int a, d, w, l;
    font_info((int16_t)RD16(p + PORT_TXFONT), (int16_t)RD16(p + PORT_TXSIZE), RD8(p + PORT_TXFACE), &a, &d, &w, &l);
    WR16(info, (uint16_t)a);
    WR16(info + 2, (uint16_t)d);
    WR16(info + 4, (uint16_t)w);
    WR16(info + 6, (uint16_t)l);
}
void t_MeasureText(uint32_t op) {
    (void)op;
    uint32_t locations = pop_l(), text = pop_l();
    int16_t count = pop_w();
    int width = 0;
    WR16(locations, 0);
    for (int i = 0; i < count; i++) {
        width += mem_text_width(text + i, 1);
        WR16(locations + 2 * (i + 1), (uint16_t)width);
    }
}

enum { WIDTH_TAB_FONT = 1024, WIDTH_EXTRA = 1028, WIDTH_STYLE = 1032, WIDTH_FONT_ID = 1036, WIDTH_SIZE = 1038,
       WIDTH_FACE = 1040, WIDTH_DEVICE = 1042, WIDTH_IN_NUMER = 1044, WIDTH_IN_DENOM = 1048, WIDTH_ACTUAL_FONT_ID = 1052,
       WIDTH_FAMILY = 1054, WIDTH_ACTUAL_FACE = 1059, WIDTH_V_OUTPUT = 1060, WIDTH_H_OUTPUT = 1062,
       WIDTH_V_FACTOR = 1064, WIDTH_H_FACTOR = 1066, WIDTH_ACTUAL_SIZE = 1068, WIDTH_TABLE_SIZE = 1070,
       WIDTH_TABLE_BYTES = 1072 };
enum { FIXED_ONE = 0x10000, SHORT_FIXED_ONE = 0x0100 };

static void write_font_handles(uint32_t table, const FontResource *font) {
    uint16_t error = (uint16_t)RD16(LM_ResErr);
    uint32_t strike = rsrc_get(font->type, font->id), family = rsrc_get(FOURCC('F', 'O', 'N', 'D'), font->family_id);
    uint32_t p = deref(table);
    WR32(p + WIDTH_TAB_FONT, strike);
    WR32(p + WIDTH_FAMILY, family);
    WR16(LM_ResErr, error);
}

static uint32_t port_width_table(uint32_t port) {
    static uint32_t table;
    if (!table) table = mm_new_handle(WIDTH_TABLE_BYTES);
    uint32_t p = deref(table);
    int family = (int16_t)RD16(port + PORT_TXFONT), size = (int16_t)RD16(port + PORT_TXSIZE), face = RD8(port + PORT_TXFACE);
    int used_family = actual_family(family), used_size = font_actual_size(used_family, size);
    FontResource resource;
    int from_program = app_font(used_family, used_size, &resource) != NULL;
    memset(mem + p, 0, WIDTH_TABLE_BYTES);
    for (int i = 0; i < 256; i++) {
        uint8_t ch = (uint8_t)i;
        WR32(p + 4 * i, (uint32_t)port_text_width(port, &ch, 1) << 16);
    }
    WR32(p + WIDTH_EXTRA, RD32(port + PORT_SPEXTRA));
    WR32(p + WIDTH_STYLE, font_strike(family, size, face)->synthetic_bold ? FIXED_ONE : 0);
    WR16(p + WIDTH_FONT_ID, (uint16_t)family);
    WR16(p + WIDTH_SIZE, (uint16_t)size);
    WR16(p + WIDTH_FACE, (uint16_t)face);
    WR16(p + WIDTH_DEVICE, RD16(port));
    wr_pt(p + WIDTH_IN_NUMER, (Point){ 1, 1 });
    wr_pt(p + WIDTH_IN_DENOM, (Point){ 1, 1 });
    WR16(p + WIDTH_ACTUAL_FONT_ID, (uint16_t)used_family);
    WR8(p + WIDTH_ACTUAL_FACE, (uint8_t)face);
    WR16(p + WIDTH_V_OUTPUT, SHORT_FIXED_ONE);
    WR16(p + WIDTH_H_OUTPUT, SHORT_FIXED_ONE);
    WR16(p + WIDTH_V_FACTOR, SHORT_FIXED_ONE);
    WR16(p + WIDTH_H_FACTOR, SHORT_FIXED_ONE);
    WR16(p + WIDTH_ACTUAL_SIZE, (uint16_t)(from_program ? resource.size : used_size));
    WR16(p + WIDTH_TABLE_SIZE, WIDTH_TABLE_BYTES);
    if (from_program) write_font_handles(table, &resource);
    return table;
}

void t_FontMetrics(uint32_t op) {
    (void)op;
    uint32_t out = pop_l(), p = cur();
    int ascent, descent, widest, leading;
    font_info((int16_t)RD16(p + PORT_TXFONT), (int16_t)RD16(p + PORT_TXSIZE), RD8(p + PORT_TXFACE), &ascent, &descent,
              &widest, &leading);
    WR32(out, (uint32_t)ascent << 16);
    WR32(out + 4, (uint32_t)descent << 16);
    WR32(out + 8, (uint32_t)leading << 16);
    WR32(out + 12, (uint32_t)widest << 16);
    WR32(out + 16, port_width_table(p));
}
void t_SetFractEnable(uint32_t op) { (void)op; WR8(LM_FractEnable, pop_bool() ? 0xFF : 0); }
void t_InitFonts(uint32_t op) { (void)op; }
void t_GetFNum(uint32_t op) {
    (void)op;
    uint32_t num = pop_l(), name = pop_l();
    uint32_t type = 0;
    int16_t fond_id = 0;
    uint32_t fond = rsrc_get_named(FOURCC('F', 'O', 'N', 'D'), name);
    if (fond && rsrc_info_by_handle(fond, &type, &fond_id) && type == FOURCC('F', 'O', 'N', 'D')) {
        WR16(num, (uint16_t)fond_id);
        return;
    }
    char n[256];
    pstr_to_c(name, n, sizeof n);
    int id = font_family_from_name(n);
    WR16(num, (uint16_t)(id < 0 ? 0 : id));
}
void t_GetFontName(uint32_t op) {
    (void)op;
    uint32_t name = pop_l();
    int16_t id = pop_w();
    const char *n = id == 0 ? "Chicago" : id == 3 || id == 1 ? "Geneva" : id == 4 ? "Monaco" : id == 2 ? "New York" : "";
    c_to_pstr(n, name);
}
void t_RealFont(uint32_t op) { (void)op; pop_w(); pop_w(); ret_bool(1); }
void t_SetFScaleDisable(uint32_t op) { (void)op; fscale_disable = pop_bool(); }
void t_SetFontLock(uint32_t op) { (void)op; pop_bool(); }
void t_CharExtra(uint32_t op) {
    (void)op;
    int32_t e = (int32_t)pop_l();
    uint32_t p = cur();
    if (port_is_color(p)) WR16(p + CPORT_CHEXTRA, (uint16_t)(e >> 16));
}

void text_register(void) {
    TB(0xA883, t_DrawChar);
    TB(0xA884, t_DrawString);
    TB(0xA885, t_DrawText);
    TB(0xA882, t_StdText);
    TB(0xA886, t_TextWidth);
    TB(0xA88C, t_StringWidth);
    TB(0xA88D, t_CharWidth);
    TB(0xA837, t_MeasureText);
    TB(0xA835, t_FontMetrics);
    TB(0xA814, t_SetFractEnable);
    TB(0xA887, t_TextFont);
    TB(0xA888, t_TextFace);
    TB(0xA889, t_TextMode);
    TB(0xA88A, t_TextSize);
    TB(0xA88E, t_SpaceExtra);
    TB(0xA88B, t_GetFontInfo);
    TB(0xA8FE, t_InitFonts);
    TB(0xA900, t_GetFNum);
    TB(0xA8FF, t_GetFontName);
    TB(0xA902, t_RealFont);
    TB(0xA834, t_SetFScaleDisable);
    TB(0xA903, t_SetFontLock);
    TB(0xAA23, t_CharExtra);
}
