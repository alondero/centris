/* Palette Manager implementation shared by the 68k traps and PowerPC imports. */
#include "palette.h"
#include "wm.h"

#define MAX_WIN_PALETTES 64
static struct { uint32_t win, palette; } win_palettes[MAX_WIN_PALETTES];
static int n_win_palettes;
static uint32_t last_palette;
static uint32_t active_palette;

static uint32_t palette_ptr(uint32_t pal) { return pal ? deref(pal) : 0; }

static int palette_count(uint32_t pal) {
    uint32_t p = palette_ptr(pal);
    if (!p) return 0;
    int n = (int16_t)RD16(p);
    if (n < 0) n = 0;
    if (n > 256) n = 256;
    return n;
}

static uint32_t palette_entry_ptr(uint32_t pal, int index) {
    uint32_t p = palette_ptr(pal);
    if (!p) return 0;
    int n = palette_count(pal);
    if (index < 0 || index >= n) return 0;
    return p + 16 + (uint32_t)index * 16;
}

static int palette_entry(uint32_t pal, int index, uint16_t rgb[3]) {
    uint32_t e = palette_entry_ptr(pal, index);
    if (!e) { rgb[0] = rgb[1] = rgb[2] = 0; return 0; }
    rgb[0] = (uint16_t)RD16(e);
    rgb[1] = (uint16_t)RD16(e + 2);
    rgb[2] = (uint16_t)RD16(e + 4);
    return 1;
}

static void palette_write_entry_rgb(uint32_t pal, int index, const uint16_t rgb[3]) {
    uint32_t e = palette_entry_ptr(pal, index);
    if (!e) return;
    WR16(e, rgb[0]);
    WR16(e + 2, rgb[1]);
    WR16(e + 4, rgb[2]);
}

static uint32_t ctab_entry_count(uint32_t ctab) {
    uint32_t p = palette_ptr(ctab);
    if (!p) return 0;
    int n = (int16_t)RD16(p + 6) + 1;
    if (n < 0 || n > 256) return 0;
    return (uint32_t)n;
}

/* Update one device CTab entry without invalidating the whole cache for every entry of a batch. */
static int ctab_set_rgb(uint32_t ctab, int index, const uint16_t rgb[3]) {
    uint32_t p = palette_ptr(ctab);
    if (!p) return 0;
    uint32_t n = ctab_entry_count(ctab);
    if (index < 0 || (uint32_t)index >= n) return 0;
    uint32_t e = p + 8 + (uint32_t)index * 8;
    WR16(e + 2, rgb[0]);
    WR16(e + 4, rgb[1]);
    WR16(e + 6, rgb[2]);
    return 1;
}

static void ctab_bump_seed(uint32_t ctab) {
    uint32_t p = palette_ptr(ctab);
    if (!p) return;
    uint32_t seed = RD32(p);
    WR32(p, seed + 1);
}

static void palette_install(uint32_t pal) {
    uint32_t ct = qd_display_ctab();
    if (!pal || !palette_ptr(pal) || !ct || !palette_ptr(ct)) return;
    int n = palette_count(pal);
    int cn = (int)ctab_entry_count(ct);
    int changed = 0;
    for (int i = 0; i < n && i < cn; i++) {
        uint16_t rgb[3];
        if (!palette_entry(pal, i, rgb)) continue;
        if (ctab_set_rgb(ct, i, rgb)) changed = 1;
    }
    if (changed) {
        ctab_bump_seed(ct);
        wm_palette_changed();
    }
}

void palette_reapply_active(void) {
    if (active_palette && palette_ptr(active_palette)) palette_install(active_palette);
}

uint32_t palette_get_new(int16_t id) {
    uint32_t len = 0;
    const uint8_t *d = rsrc_raw(FOURCC('p', 'l', 't', 't'), id, &len);
    if (!d || len < 16) return 0;
    uint32_t h = mm_new_handle_from(d, len);
    return h;
}

uint32_t palette_new(int entries, uint32_t src_ctab, int usage, int tolerance) {
    if (entries < 1) entries = 1;
    if (entries > 256) entries = 256;
    uint32_t h = mm_new_handle((uint32_t)(16 + entries * 16));
    if (!h) return 0;
    uint32_t p = deref(h);
    if (!p) { mm_dispose_handle(h); return 0; }
    memset(mem + p, 0, (size_t)(16 + entries * 16));
    WR16(p, (uint16_t)entries);
    uint32_t sp = src_ctab ? deref(src_ctab) : 0;
    int sn = sp ? (int)((int16_t)RD16(sp + 6) + 1) : 0;
    for (int i = 0; i < entries; i++) {
        uint32_t e = p + 16 + (uint32_t)i * 16;
        if (sp && i < sn && i < 256) {
            uint32_t se = sp + 8 + (uint32_t)i * 8;
            WR16(e, RD16(se + 2));
            WR16(e + 2, RD16(se + 4));
            WR16(e + 4, RD16(se + 6));
        } else if (sp && sn > 0) {
            uint32_t se = sp + 8;
            WR16(e, RD16(se + 2));
            WR16(e + 2, RD16(se + 4));
            WR16(e + 4, RD16(se + 6));
        } else {
            uint32_t v = entries > 1 ? (uint32_t)(255 * i / (entries - 1)) : 0;
            WR16(e, (uint16_t)(v * 0x101));
            WR16(e + 2, (uint16_t)(v * 0x101));
            WR16(e + 4, (uint16_t)(v * 0x101));
        }
        WR16(e + 6, (uint16_t)usage);
        WR16(e + 8, (uint16_t)tolerance);
    }
    return h;
}

void palette_forget_window(uint32_t win) {
    for (int i = 0; i < n_win_palettes; i++)
        if (win_palettes[i].win == win) {
            win_palettes[i] = win_palettes[--n_win_palettes];
            i--;
        }
}

void palette_dispose(uint32_t pal) {
    if (!pal) return;
    for (int i = 0; i < n_win_palettes; i++)
        if (win_palettes[i].palette == pal) {
            win_palettes[i] = win_palettes[--n_win_palettes];
            i--;
        }
    if (last_palette == pal) last_palette = 0;
    if (active_palette == pal) active_palette = 0;
    if (mm_is_handle(pal)) mm_dispose_handle(pal);
    /* also drop any window mappings to this palette that were cleaned above */
}

uint32_t palette_for_window(uint32_t win) {
    for (int i = n_win_palettes - 1; i >= 0; i--)
        if (win_palettes[i].win == win) return win_palettes[i].palette;
    if (active_palette && palette_ptr(active_palette)) return active_palette;
    if (last_palette && palette_ptr(last_palette)) return last_palette;
    return 0;
}

uint32_t palette_get(uint32_t win) { return palette_for_window(win); }

int palette_set(uint32_t win, uint32_t pal, int update) {
    if (!pal || !palette_ptr(pal)) return paramErr;
    for (int i = 0; i < n_win_palettes; i++)
        if (win_palettes[i].win == win) {
            win_palettes[i].palette = pal;
            last_palette = pal;
            if (update || (win && win == wm_front())) {
                active_palette = pal;
                palette_install(pal);
            }
            return 0;
        }
    if (n_win_palettes < MAX_WIN_PALETTES)
        win_palettes[n_win_palettes++] = (typeof(win_palettes[0])){win, pal};
    last_palette = pal;
    if (update || (win && win == wm_front())) {
        active_palette = pal;
        palette_install(pal);
    }
    return 0;
}

int palette_activate(uint32_t win) {
    uint32_t pal = palette_for_window(win);
    if (!pal || !palette_ptr(pal)) return 0;
    active_palette = pal;
    last_palette = pal;
    palette_install(pal);
    return 0;
}

void palette_animate_entry(uint32_t win, int dst_entry, uint32_t rgb_ptr) {
    uint16_t rgb[3] = {0, 0, 0};
    if (!rgb_ptr) return;
    rgb[0] = (uint16_t)RD16(rgb_ptr);
    rgb[1] = (uint16_t)RD16(rgb_ptr + 2);
    rgb[2] = (uint16_t)RD16(rgb_ptr + 4);
    uint32_t pal = palette_for_window(win);
    if (pal) palette_write_entry_rgb(pal, dst_entry, rgb);
    uint32_t ct = qd_display_ctab();
    if (ct && ctab_set_rgb(ct, dst_entry, rgb)) {
        ctab_bump_seed(ct);
        wm_palette_changed();
    }
}

void palette_animate_palette(uint32_t win, uint32_t src_ctab, int src_index, int dst_entry, int dst_len) {
    uint32_t sp = palette_ptr(src_ctab);
    if (!sp || dst_len <= 0) return;
    int sn = (int)((int16_t)RD16(sp + 6) + 1);
    if (sn < 0) sn = 0;
    if (sn > 256) sn = 256;
    uint32_t pal = palette_for_window(win);
    uint32_t ct = qd_display_ctab();
    int changed = 0;
    for (int i = 0; i < dst_len; i++) {
        int si = src_index + i;
        if (si < 0 || si >= sn) continue;
        uint32_t se = sp + 8 + (uint32_t)si * 8;
        uint16_t rgb[3] = {(uint16_t)RD16(se + 2), (uint16_t)RD16(se + 4), (uint16_t)RD16(se + 6)};
        if (pal) palette_write_entry_rgb(pal, dst_entry + i, rgb);
        if (ct && ctab_set_rgb(ct, dst_entry + i, rgb)) changed = 1;
    }
    if (changed) {
        ctab_bump_seed(ct);
        wm_palette_changed();
    }
}

void palette_get_entry_color(uint32_t pal, int index, uint32_t rgb_ptr) {
    uint16_t c[3] = {0, 0, 0};
    palette_entry(pal, index, c);
    if (rgb_ptr) {
        WR16(rgb_ptr, c[0]);
        WR16(rgb_ptr + 2, c[1]);
        WR16(rgb_ptr + 4, c[2]);
    }
}

void palette_set_entry_color(uint32_t pal, int index, uint32_t rgb_ptr) {
    if (!rgb_ptr) return;
    uint16_t rgb[3] = {(uint16_t)RD16(rgb_ptr), (uint16_t)RD16(rgb_ptr + 2), (uint16_t)RD16(rgb_ptr + 4)};
    if (pal && palette_ptr(pal)) palette_write_entry_rgb(pal, index, rgb);
    /* Only the palette driving the display may change the device CTab. */
    int affects_display = !pal || pal == active_palette || !active_palette || pal == last_palette;
    uint32_t ct = qd_display_ctab();
    if (ct && affects_display && ctab_set_rgb(ct, index, rgb)) {
        ctab_bump_seed(ct);
        wm_palette_changed();
    }
}

void palette_pm_color(uint32_t port, int index, int foreground) {
    if (!port || !port_is_color(port)) return;
    uint16_t rgb[3];
    uint32_t pal = palette_for_window(port);
    if (!palette_entry(pal, index, rgb)) return;
    uint32_t at = port + (foreground ? CPORT_RGBFG : CPORT_RGBBK);
    WR16(at, rgb[0]);
    WR16(at + 2, rgb[1]);
    WR16(at + 4, rgb[2]);
}

/* ---- 68k traps ------------------------------------------------------------------------- */
void t_InitPalettes(uint32_t op) { (void)op; }
void t_NewPalette(uint32_t op) {
    (void)op;
    int tolerance = pop_w();
    int usage = pop_w();
    uint32_t src = pop_l();
    int entries = pop_w();
    ret_l(palette_new(entries, src, usage, tolerance));
}
void t_GetNewPalette(uint32_t op) { (void)op; int16_t id = pop_w(); ret_l(palette_get_new(id)); }
void t_DisposePalette(uint32_t op) { (void)op; palette_dispose(pop_l()); }
void t_ActivatePalette(uint32_t op) { (void)op; palette_activate(pop_l()); }
void t_SetPalette(uint32_t op) {
    (void)op;
    int update = (int)pop_uw();
    uint32_t pal = pop_l(), win = pop_l();
    palette_set(win, pal, update);
}
void t_GetPalette(uint32_t op) { (void)op; ret_l(palette_get(pop_l())); }
void t_PmColor(uint32_t op) {
    (void)op;
    int index = pop_w();
    palette_pm_color(qd_port(), index, op == 0xAA97);
}
void t_AnimateEntry(uint32_t op) {
    (void)op;
    uint32_t rgb = pop_l();
    int index = pop_w();
    uint32_t win = pop_l();
    palette_animate_entry(win, index, rgb);
}
void t_AnimatePalette(uint32_t op) {
    (void)op;
    int dst_len = pop_w();
    int dst_entry = pop_w();
    int src_index = pop_w();
    uint32_t src_ctab = pop_l();
    uint32_t win = pop_l();
    palette_animate_palette(win, src_ctab, src_index, dst_entry, dst_len);
}
void t_GetEntryColor(uint32_t op) {
    (void)op;
    uint32_t rgb = pop_l();
    int index = pop_w();
    uint32_t pal = pop_l();
    palette_get_entry_color(pal, index, rgb);
}
void t_SetEntryColor(uint32_t op) {
    (void)op;
    uint32_t rgb = pop_l();
    int index = pop_w();
    uint32_t pal = pop_l();
    palette_set_entry_color(pal, index, rgb);
}
/* MPW headers emit the selector in D0 as a 16-bit value (0x0A13/0x0A14); some callers build
 * the full 32-bit dispatch selector instead. Accept both, plus the bare 0x0013/0x0014 form. */
void t_PaletteDispatch(uint32_t op) {
    (void)op;
    uint32_t sel = D(0);
    uint32_t short_sel = sel & 0xFFFFu;
    /* GetGray(device: GDHandle; backGround: RGBColor; VAR foreGround: RGBColor): Boolean */
    if (sel == 0x000A0C19u || short_sel == 0x0C19u) {
        uint32_t fg = pop_l(), bg = pop_l(), gdh = pop_l();
        ret_bool(qd_get_gray(gdh, bg, fg));
        return;
    }
    int new_flags = pop_w();
    int which_flags = pop_w();
    int new_depth = pop_w();
    uint32_t gdh = pop_l();
    int is_set = sel == 0x000A0013u || short_sel == 0x0A13u || short_sel == 0x0013u;
    int is_has = sel == 0x000A0014u || short_sel == 0x0A14u || short_sel == 0x0014u;
    if (is_set)
        ret_w((uint16_t)qd_set_depth(gdh, new_depth, which_flags, new_flags));
    else if (is_has)
        ret_w((uint16_t)qd_has_depth(gdh, new_depth, which_flags, new_flags));
    else
        rt_fatal("unsupported PaletteDispatch selector %08X", sel);
}

void palette_register(void) {
    TB(0xAA90, t_InitPalettes);
    TB(0xAA91, t_NewPalette);
    TB(0xAA92, t_GetNewPalette);
    TB(0xAA93, t_DisposePalette);
    TB(0xAA94, t_ActivatePalette);
    TB(0xAA95, t_SetPalette);
    TB(0xAA96, t_GetPalette);
    TB(0xAA97, t_PmColor);
    TB(0xAA98, t_PmColor);
    TB(0xAA99, t_AnimateEntry);
    TB(0xAA9A, t_AnimatePalette);
    TB(0xAA9B, t_GetEntryColor);
    TB(0xAA9C, t_SetEntryColor);
    TB(0xAAA2, t_PaletteDispatch);
}
