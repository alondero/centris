#include <math.h>
#include "palette.h"
#include "wm.h"

#define MAX_WIN_PALETTES 64
static struct { uint32_t win, palette; int updates; } win_palettes[MAX_WIN_PALETTES];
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

static int palette_entry_info(uint32_t pal, int index, uint16_t rgb[3], uint16_t *usage,
                              uint16_t *tolerance) {
    uint32_t e = palette_entry_ptr(pal, index);
    if (!e) {
        rgb[0] = rgb[1] = rgb[2] = 0;
        if (usage) *usage = 0;
        if (tolerance) *tolerance = 0;
        return 0;
    }
    rgb[0] = (uint16_t)RD16(e);
    rgb[1] = (uint16_t)RD16(e + 2);
    rgb[2] = (uint16_t)RD16(e + 4);
    if (usage) *usage = (uint16_t)RD16(e + 6);
    if (tolerance) *tolerance = (uint16_t)RD16(e + 8);
    return 1;
}

static void palette_write_entry_rgb(uint32_t pal, int index, const uint16_t rgb[3]) {
    uint32_t e = palette_entry_ptr(pal, index);
    if (!e) return;
    WR16(e, rgb[0]);
    WR16(e + 2, rgb[1]);
    WR16(e + 4, rgb[2]);
}

#define DEFAULT_PALETTE_WINDOW 0xFFFFFFFFu

static uint32_t ctab_entry_count(uint32_t ctab) {
    uint32_t p = palette_ptr(ctab);
    if (!p) return 0;
    int n = (int16_t)RD16(p + 6) + 1;
    if (n < 0 || n > 256) return 0;
    return (uint32_t)n;
}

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
    WR32(p, qd_new_ctab_seed());
}

static int ctab_get_rgb(uint32_t ctab, int index, uint16_t rgb[3]) {
    uint32_t p = palette_ptr(ctab);
    if (!p) return 0;
    uint32_t n = ctab_entry_count(ctab);
    if (index < 0 || (uint32_t)index >= n) return 0;
    uint32_t e = p + 8 + (uint32_t)index * 8;
    rgb[0] = (uint16_t)RD16(e + 2);
    rgb[1] = (uint16_t)RD16(e + 4);
    rgb[2] = (uint16_t)RD16(e + 6);
    return 1;
}

#define PM_TOLERANT 0x0002
#define PM_ANIMATED 0x0004
#define PM_EXPLICIT 0x0008
#define PAL_MAX_ENTRIES 256
#define PM_BK_UPDATES 0x2000
#define PM_FG_UPDATES 0x4000

typedef struct {
    uint32_t pal, ctab;
    int valid, count, cn;
    int16_t map[PAL_MAX_ENTRIES];      /* palette entry -> device CLUT index, -1 if unmapped */
    uint8_t used[PAL_MAX_ENTRIES];     /* device CLUT index referenced by the palette */
    uint8_t owned[PAL_MAX_ENTRIES];    /* device CLUT index overwritten by the palette */
    uint8_t animated[PAL_MAX_ENTRIES]; /* device CLUT index reserved for an animated entry */
    int16_t owner[PAL_MAX_ENTRIES];    /* palette entry owning an overwritten index, -1 if shared */
    uint16_t saved[PAL_MAX_ENTRIES][3]; /* original device CLUT colour for owned indexes */
} PaletteMap;
static PaletteMap pmap;

static uint32_t rgb_distance(const uint16_t a[3], const uint16_t b[3]) {
    uint32_t dr = a[0] > b[0] ? (uint32_t)(a[0] - b[0]) : (uint32_t)(b[0] - a[0]);
    uint32_t dg = a[1] > b[1] ? (uint32_t)(a[1] - b[1]) : (uint32_t)(b[1] - a[1]);
    uint32_t db = a[2] > b[2] ? (uint32_t)(a[2] - b[2]) : (uint32_t)(b[2] - a[2]);
    uint32_t d = dr > dg ? dr : dg;
    return d > db ? d : db;
}

static int ctab_nearest(uint32_t ct, int cn, const uint16_t rgb[3], int skip_private,
                        uint32_t *distance) {
    int best = 0;
    uint32_t bd = 0xFFFFFFFFu;
    for (int i = 0; i < cn; i++) {
        if (skip_private && (pmap.owned[i] || pmap.animated[i])) continue;
        uint16_t c[3];
        if (!ctab_get_rgb(ct, i, c)) continue;
        uint32_t d = rgb_distance(rgb, c);
        if (d < bd) {
            bd = d;
            best = i;
            if (!d) break;
        }
    }
    if (distance) *distance = bd;
    return best;
}

static int map_alloc_slot(int cn) {
    for (int i = 1; i < cn - 1; i++)
        if (!pmap.used[i]) return i;
    return -1;
}

static int map_claim_slot(uint32_t ct, int slot, const uint16_t rgb[3], int entry) {
    pmap.used[slot] = 1;
    if (!pmap.owned[slot]) {
        if (!ctab_get_rgb(ct, slot, pmap.saved[slot])) return 0;
        pmap.owned[slot] = 1;
    }
    pmap.owner[slot] = (int16_t)entry;
    return ctab_set_rgb(ct, slot, rgb);
}

static void map_recount_used(void) {
    memset(pmap.used, 0, sizeof pmap.used);
    for (int i = 0; i < pmap.count; i++) {
        int slot = pmap.map[i];
        if (slot >= 0 && slot < pmap.cn) pmap.used[slot] = 1;
    }
}

static int map_restore(uint32_t ct) {
    int changed = 0;
    if (pmap.valid && pmap.ctab == ct && ct && palette_ptr(ct)) {
        for (int i = 0; i < pmap.cn; i++)
            if (pmap.owned[i] && ctab_set_rgb(ct, i, pmap.saved[i])) changed = 1;
    }
    memset(&pmap, 0, sizeof pmap);
    for (int i = 0; i < PAL_MAX_ENTRIES; i++) {
        pmap.map[i] = -1;
        pmap.owner[i] = -1;
    }
    return changed;
}

static int palette_priority(uint16_t usage) {
    int animated = (usage & PM_ANIMATED) != 0;
    int explicit_ = (usage & PM_EXPLICIT) != 0;
    int tolerant = (usage & PM_TOLERANT) != 0;
    if (animated && explicit_) return 0;
    if (tolerant && explicit_) return 1;
    if (animated) return 2;
    if (explicit_) return 1;
    if (tolerant) return 3;
    return 4; /* courteous */
}

static void update_palette_windows(void) {
    uint32_t front = wm_front();
    for (int i = 0; i < n_win_palettes; i++) {
        uint32_t w = win_palettes[i].win;
        if (!wm_is_window(w) || !RD8(w + W_VISIBLE)) continue;
        if (!(win_palettes[i].updates & (w == front ? PM_FG_UPDATES : PM_BK_UPDATES))) continue;
        HRgn all;
        hr_init(&all);
        hr_from_rect(&all, wm_content_global(w));
        wm_invalidate_global(w, &all);
        hr_free(&all);
    }
}

static void install_entries(uint32_t pal);

static void palette_install(uint32_t pal) {
    static uint16_t before[PAL_MAX_ENTRIES][3];
    uint32_t ct = qd_display_ctab();
    int n = ct ? (int)ctab_entry_count(ct) : 0;
    for (int i = 0; i < n; i++) ctab_get_rgb(ct, i, before[i]);
    install_entries(pal);
    for (int i = 0; i < n; i++) {
        uint16_t now[3];
        if (ctab_get_rgb(ct, i, now) && memcmp(now, before[i], sizeof now)) {
            update_palette_windows();
            return;
        }
    }
}

static void install_entries(uint32_t pal) {
    uint32_t ct = qd_display_ctab();
    if (!pal || !palette_ptr(pal) || !ct || !palette_ptr(ct)) return;
    int n = palette_count(pal);
    int cn = (int)ctab_entry_count(ct);
    int changed = map_restore(ct);
    if (cn < 2) {
        if (changed) {
            ctab_bump_seed(ct);
            wm_palette_changed();
        }
        return;
    }
    pmap.pal = pal;
    pmap.ctab = ct;
    pmap.valid = 1;
    pmap.count = n;
    pmap.cn = cn;
    for (int prio = 0; prio < 5; prio++) {
        for (int i = 0; i < n; i++) {
            uint16_t rgb[3], usage = 0, tolerance = 0;
            if (!palette_entry_info(pal, i, rgb, &usage, &tolerance)) continue;
            if (palette_priority(usage) != prio) continue;
            if (usage & PM_EXPLICIT) {
                int slot = i % cn;
                pmap.map[i] = (int16_t)slot;
                pmap.used[slot] = 1;
                if (!(usage & (PM_ANIMATED | PM_TOLERANT)) || slot == 0 || slot == cn - 1 ||
                    pmap.owned[slot]) continue;
                if (map_claim_slot(ct, slot, rgb, i)) changed = 1;
                if (usage & PM_ANIMATED) pmap.animated[slot] = 1;
                continue;
            }
            if (usage & PM_ANIMATED) {
                int slot = map_alloc_slot(cn);
                if (slot >= 0) {
                    if (map_claim_slot(ct, slot, rgb, i)) changed = 1;
                    pmap.animated[slot] = 1;
                    pmap.map[i] = (int16_t)slot;
                } else {
                    uint32_t dist = 0;
                    int nearest = ctab_nearest(ct, cn, rgb, 0, &dist);
                    pmap.map[i] = (int16_t)nearest;
                    pmap.used[nearest] = 1;
                    pmap.animated[nearest] = 1;
                }
                continue;
            }
            uint32_t dist = 0;
            int nearest = ctab_nearest(ct, cn, rgb, 1, &dist);
            if (dist <= tolerance) {
                pmap.map[i] = (int16_t)nearest;
                pmap.used[nearest] = 1;
                continue;
            }
            int slot = map_alloc_slot(cn);
            if (slot >= 0) {
                if (map_claim_slot(ct, slot, rgb, i)) changed = 1;
                pmap.map[i] = (int16_t)slot;
            } else {
                pmap.map[i] = (int16_t)nearest;
                pmap.used[nearest] = 1;
            }
        }
    }
    if (changed) {
        ctab_bump_seed(ct);
        wm_palette_changed();
    }
}

static int map_update_entry(uint32_t ct, uint32_t pal, int entry, const uint16_t rgb[3]) {
    if (!pmap.valid || pmap.pal != pal || pmap.ctab != ct) return 0;
    if (entry < 0 || entry >= pmap.count) return 0;
    int slot = pmap.map[entry];
    if (slot >= 0 && pmap.owned[slot] && pmap.owner[slot] == entry)
        return ctab_set_rgb(ct, slot, rgb);
    int free_slot = map_alloc_slot(pmap.cn);
    if (free_slot >= 0) {
        pmap.map[entry] = (int16_t)free_slot;
        int ok = map_claim_slot(ct, free_slot, rgb, entry);
        map_recount_used();
        return ok;
    }
    if (slot < 0 || slot == 0 || slot == pmap.cn - 1) return 0;
    if (pmap.animated[slot] && pmap.owner[slot] != entry) return 0;
    if (pmap.owned[slot] && pmap.owner[slot] >= 0 && pmap.owner[slot] != entry) return 0;
    pmap.used[slot] = 1;
    if (!pmap.owned[slot]) {
        if (!ctab_get_rgb(ct, slot, pmap.saved[slot])) return 0;
        pmap.owned[slot] = 1;
        pmap.owner[slot] = (int16_t)entry;
    }
    return ctab_set_rgb(ct, slot, rgb);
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
    if (pmap.valid && pmap.pal == pal) {
        uint32_t ct = qd_display_ctab();
        if (map_restore(ct)) {
            ctab_bump_seed(ct);
            wm_palette_changed();
        }
    }
    if (mm_is_handle(pal)) mm_dispose_handle(pal);
}

static uint32_t default_palette(void) {
    static uint32_t from_resource;
    for (int i = n_win_palettes - 1; i >= 0; i--)
        if (win_palettes[i].win == DEFAULT_PALETTE_WINDOW) return win_palettes[i].palette;
    if (!from_resource || !palette_ptr(from_resource)) from_resource = palette_get_new(0);
    return from_resource;
}

uint32_t palette_for_window(uint32_t win) {
    for (int i = n_win_palettes - 1; i >= 0; i--)
        if (win_palettes[i].win == win) return win_palettes[i].palette;
    if (win == DEFAULT_PALETTE_WINDOW || (wm_is_window(win) && port_is_color(win))) {
        uint32_t pal = default_palette();
        if (pal) return pal;
    }
    if (active_palette && palette_ptr(active_palette)) return active_palette;
    if (last_palette && palette_ptr(last_palette)) return last_palette;
    return 0;
}

uint32_t palette_get(uint32_t win) { return palette_for_window(win); }

int palette_set(uint32_t win, uint32_t pal, int update) {
    int updates = update & 0x8000 ? update & (PM_BK_UPDATES | PM_FG_UPDATES)
                                  : PM_FG_UPDATES | (update ? PM_BK_UPDATES : 0);
    if (!pal || !palette_ptr(pal)) return paramErr;
    for (int i = 0; i < n_win_palettes; i++)
        if (win_palettes[i].win == win) {
            win_palettes[i].palette = pal;
            win_palettes[i].updates = updates;
            last_palette = pal;
            if (win && win == wm_front()) {
                active_palette = pal;
                palette_install(pal);
            }
            return 0;
        }
    if (n_win_palettes < MAX_WIN_PALETTES)
        win_palettes[n_win_palettes++] = (typeof(win_palettes[0])){win, pal, updates};
    last_palette = pal;
    if (win && win == wm_front()) {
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
    if (ct && map_update_entry(ct, pal, dst_entry, rgb)) {
        ctab_bump_seed(ct);
        wm_palette_changed();
    }
}

void palette_animate_palette(uint32_t win, uint32_t src_ctab, int src_index, int dst_entry, int dst_len) {
    uint32_t sp = palette_ptr(src_ctab);
    if (!sp || dst_len <= 0) return;
    int sn = (int)((int16_t)RD16(sp + 6) + 1);
    if (rt_trace_traps)
        rt_log("  window %08X colours %d..%d of %d to entry %d", win, src_index, src_index + dst_len - 1, sn, dst_entry);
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
        if (ct && map_update_entry(ct, pal, dst_entry + i, rgb)) changed = 1;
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
    if (rt_trace_traps) rt_log("  entry %d colour %04X %04X %04X", index, rgb[0], rgb[1], rgb[2]);
    if (pal && palette_ptr(pal)) palette_write_entry_rgb(pal, index, rgb);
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

void t_InitPalettes(uint32_t op) { (void)op; }
void t_NewPalette(uint32_t op) {
    (void)op;
    int tolerance = pop_w();
    int usage = pop_w();
    uint32_t src = pop_l();
    int entries = pop_w();
    if (rt_trace_traps) rt_log("  %d entries usage %04X tolerance %04X", entries, (uint16_t)usage, (uint16_t)tolerance);
    ret_l(palette_new(entries, src, usage, tolerance));
}
void t_GetNewPalette(uint32_t op) { (void)op; int16_t id = pop_w(); ret_l(palette_get_new(id)); }
void t_DisposePalette(uint32_t op) { (void)op; palette_dispose(pop_l()); }
void t_ActivatePalette(uint32_t op) { (void)op; palette_activate(pop_l()); }
void t_SetPalette(uint32_t op) {
    (void)op;
    int update = (int)pop_uw();
    uint32_t pal = pop_l(), win = pop_l();
    palette_set(win, pal, update & 0x8000 ? update : update >> 8);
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
void t_GetEntryUsage(uint32_t op) {
    (void)op;
    uint32_t tolerance = pop_l(), usage = pop_l();
    int index = pop_w();
    uint32_t e = palette_entry_ptr(pop_l(), index);
    if (!e) return;
    if (usage) WR16(usage, RD16(e + 6));
    if (tolerance) WR16(tolerance, RD16(e + 8));
}
void t_SetEntryUsage(uint32_t op) {
    (void)op;
    int tolerance = pop_w(), usage = pop_w(), index = pop_w();
    uint32_t e = palette_entry_ptr(pop_l(), index);
    if (!e) return;
    if (rt_trace_traps) rt_log("  entry %d usage %04X tolerance %04X", index, (uint16_t)usage, (uint16_t)tolerance);
    if (usage != -1) WR16(e + 6, (uint16_t)usage);
    if (tolerance != -1) WR16(e + 8, (uint16_t)tolerance);
}
void t_CTab2Palette(uint32_t op) {
    (void)op;
    int tolerance = pop_w(), usage = pop_w();
    uint32_t pal = pop_l(), ctab = pop_l();
    if (!palette_ptr(pal) || !palette_ptr(ctab)) return;
    int n = (int)ctab_entry_count(ctab);
    if (palette_count(pal) != n) {
        mm_set_handle_size(pal, (uint32_t)(16 + 16 * n));
        WR16(palette_ptr(pal), (uint16_t)n);
    }
    for (int i = 0; i < n; i++) {
        uint16_t rgb[3];
        uint32_t e = palette_entry_ptr(pal, i);
        ctab_get_rgb(ctab, i, rgb);
        palette_write_entry_rgb(pal, i, rgb);
        WR16(e + 6, (uint16_t)usage);
        WR16(e + 8, (uint16_t)tolerance);
        memset(mem + e + 10, 0, 6);
    }
}
void t_CopyPalette(uint32_t op) {
    (void)op;
    int count = pop_w(), to = pop_w(), from = pop_w();
    uint32_t dst = pop_l(), src = pop_l();
    if (!palette_ptr(src) || !palette_ptr(dst) || from < 0 || to < 0 || count <= 0) return;
    if (count > palette_count(src) - from) count = palette_count(src) - from;
    if (count <= 0) return;
    if (to + count > palette_count(dst)) {
        uint32_t old_size = mm_handle_size(dst), size = (uint32_t)(16 + 16 * (to + count));
        if (mm_set_handle_size(dst, size) != noErr) return;
        if (size > old_size) memset(mem + palette_ptr(dst) + old_size, 0, size - old_size);
        WR16(palette_ptr(dst), (uint16_t)(to + count));
    }
    memmove(mem + palette_entry_ptr(dst, to), mem + palette_entry_ptr(src, from), (size_t)count * 16);
}
void t_Palette2CTab(uint32_t op) {
    (void)op;
    uint32_t ctab = pop_l(), pal = pop_l();
    if (!palette_ptr(pal) || !palette_ptr(ctab)) return;
    int n = palette_count(pal);
    if ((int)ctab_entry_count(ctab) != n) {
        mm_set_handle_size(ctab, (uint32_t)(8 + 8 * n));
        WR16(palette_ptr(ctab) + 6, (uint16_t)(n - 1));
    }
    for (int i = 0; i < n; i++) {
        uint16_t rgb[3];
        palette_entry(pal, i, rgb);
        ctab_set_rgb(ctab, i, rgb);
        WR16(palette_ptr(ctab) + 8 + (uint32_t)i * 8, (uint16_t)i);
    }
    ctab_bump_seed(ctab);
}
enum { PALETTE_MANAGER_VERSION = 0x0202, PM_UPDATES_GIVEN = 0x8000, PM_UPDATES_BYTE_SHIFT = 8 };

static int palette_device_index(int entry) {
    uint32_t pal = palette_for_window(qd_port()), ct = qd_display_ctab();
    uint16_t rgb[3];
    if (pmap.valid && pmap.pal == pal && pmap.ctab == ct && entry >= 0 && entry < pmap.count &&
        pmap.map[entry] >= 0) return pmap.map[entry];
    if (!ct || !palette_ptr(ct) || !palette_entry(pal, entry, rgb)) return 0;
    return ctab_nearest(ct, (int)ctab_entry_count(ct), rgb, 0, NULL);
}

static void palette_restore_device(void) {
    uint32_t ct = qd_display_ctab();
    if (!ct || !map_restore(ct)) return;
    ctab_bump_seed(ct);
    wm_palette_changed();
}

static void palette_resize(uint32_t pal, int entries) {
    int old = palette_count(pal);
    if (!palette_ptr(pal) || entries < 0 || entries > PAL_MAX_ENTRIES) return;
    mm_set_handle_size(pal, (uint32_t)(16 + 16 * entries));
    if (mm_handle_size(pal) != (uint32_t)(16 + 16 * entries)) return;
    WR16(palette_ptr(pal), (uint16_t)entries);
    if (entries > old) memset(mem + palette_entry_ptr(pal, old), 0, (size_t)(16 * (entries - old)));
}

static void palette_set_updates(uint32_t pal, int updates) {
    if (!(updates & PM_UPDATES_GIVEN)) updates = PM_FG_UPDATES | (updates >> PM_UPDATES_BYTE_SHIFT ? PM_BK_UPDATES : 0);
    for (int i = 0; i < n_win_palettes; i++)
        if (win_palettes[i].palette == pal) win_palettes[i].updates = updates & (PM_BK_UPDATES | PM_FG_UPDATES);
}

static int palette_get_updates(uint32_t pal) {
    for (int i = 0; i < n_win_palettes; i++)
        if (win_palettes[i].palette == pal) return PM_UPDATES_GIVEN | win_palettes[i].updates;
    return PM_UPDATES_GIVEN | PM_BK_UPDATES | PM_FG_UPDATES;
}

void t_PaletteDispatch(uint32_t op) {
    (void)op;
    uint32_t sel = D(0);
    uint32_t short_sel = sel & 0xFFFFu;
    if (sel == 0x000A0C19u || short_sel == 0x0C19u) {
        uint32_t fg = pop_l(), bg = pop_l(), gdh = pop_l();
        ret_bool(qd_get_gray(gdh, bg, fg));
        return;
    }
    if (short_sel >= 0x040Du && short_sel <= 0x0410u) {
        uint32_t spec = pop_l(), port = qd_port();
        if (!spec || !port || !port_is_color(port)) return;
        uint32_t colour = port + (short_sel & 1 ? CPORT_RGBFG : CPORT_RGBBK);
        if (short_sel <= 0x040Eu) {
            WR16(spec, 0);
            memcpy(mem + spec + 2, mem + colour, 6);
        } else {
            memcpy(mem + colour, mem + spec + 2, 6);
        }
        return;
    }
    switch (short_sel) {
    case 0x0000: ret_l((uint32_t)palette_device_index(pop_w())); return;
    case 0x0002: pop_l(); palette_restore_device(); return;
    case 0x0003: {
        int entries = pop_w();
        palette_resize(pop_l(), entries);
        return;
    }
    case 0x0015: ret_w(PALETTE_MANAGER_VERSION); return;
    case 0x0616: {
        int updates = pop_uw();
        palette_set_updates(pop_l(), updates);
        return;
    }
    case 0x0417: ret_w((uint16_t)palette_get_updates(pop_l())); return;
    case 0x0013: case 0x0014: case 0x0A13: case 0x0A14: break;
    default: rt_fatal("PaletteDispatch selector %08X: the size of its result is not known", sel);
    }
    int new_flags = pop_w();
    int which_flags = pop_w();
    int new_depth = pop_w();
    uint32_t gdh = pop_l();
    int is_set = sel == 0x000A0013u || short_sel == 0x0A13u || short_sel == 0x0013u;
    if (is_set)
        ret_w((uint16_t)qd_set_depth(gdh, new_depth, which_flags, new_flags));
    else
        ret_w((uint16_t)qd_has_depth(gdh, new_depth, which_flags, new_flags));
}

enum { MAX_SMALL_FRACT = 0xFFFF, WHOLE_TURN = 0x10000 };
typedef struct { double a, b, c; } ColorParts;

static ColorParts read_color(uint32_t p) {
    return (ColorParts){ RD16(p) / (double)MAX_SMALL_FRACT, RD16(p + 2) / (double)MAX_SMALL_FRACT,
                         RD16(p + 4) / (double)MAX_SMALL_FRACT };
}
static void write_fract(uint32_t p, double v) { WR16(p, (uint16_t)(v * MAX_SMALL_FRACT + 0.5)); }
static void write_color(uint32_t p, double a, double b, double c) {
    write_fract(p, a);
    write_fract(p + 2, b);
    write_fract(p + 4, c);
}
static double read_hue(uint32_t p) { return RD16(p) / (double)WHOLE_TURN; }
static void write_hue(uint32_t p, double turn) { WR16(p, (uint16_t)(uint32_t)(turn * WHOLE_TURN)); }

static double hue_of(ColorParts rgb, double most, double spread) {
    if (spread <= 0) return 0;
    double sixths = most == rgb.a   ? (rgb.b - rgb.c) / spread
                    : most == rgb.b ? 2 + (rgb.c - rgb.a) / spread
                                    : 4 + (rgb.a - rgb.b) / spread;
    return (sixths < 0 ? sixths + 6 : sixths) / 6;
}

static double part_at_hue(double turn, double least, double most) {
    if (turn < 0) turn += 1;
    if (turn >= 1) turn -= 1;
    double sixths = turn * 6;
    if (sixths < 1) return least + (most - least) * sixths;
    if (sixths < 3) return most;
    if (sixths < 4) return least + (most - least) * (4 - sixths);
    return least;
}
static void write_rgb_at_hue(uint32_t p, double turn, double least, double most) {
    write_color(p, part_at_hue(turn + 1.0 / 3, least, most), part_at_hue(turn, least, most),
                part_at_hue(turn - 1.0 / 3, least, most));
}

static uint32_t complement_of_color(void) {
    uint32_t to = pop_l(), from = pop_l();
    for (uint32_t i = 0; i < 6; i += 2) WR16(to + i, (uint16_t)~RD16(from + i));
    return to;
}
void t_CMY2RGB(uint32_t op) { (void)op; complement_of_color(); }
void t_RGB2CMY(uint32_t op) { (void)op; complement_of_color(); }

void t_HSL2RGB(uint32_t op) {
    (void)op;
    uint32_t to = pop_l(), from = pop_l();
    ColorParts hsl = read_color(from);
    double half = hsl.b * (hsl.c < 0.5 ? hsl.c : 1 - hsl.c);
    write_rgb_at_hue(to, read_hue(from), hsl.c - half, hsl.c + half);
}

void t_RGB2HSL(uint32_t op) {
    (void)op;
    uint32_t to = pop_l();
    ColorParts rgb = read_color(pop_l());
    double most = fmax(rgb.a, fmax(rgb.b, rgb.c)), least = fmin(rgb.a, fmin(rgb.b, rgb.c)), sum = most + least;
    double spread = most - least, room = sum < 1 ? sum : 2 - sum;
    write_color(to, 0, spread > 0 ? spread / room : 0, sum / 2);
    write_hue(to, hue_of(rgb, most, spread));
}

void t_HSV2RGB(uint32_t op) {
    (void)op;
    uint32_t to = pop_l(), from = pop_l();
    ColorParts hsv = read_color(from);
    write_rgb_at_hue(to, read_hue(from), hsv.c * (1 - hsv.b), hsv.c);
}

void t_RGB2HSV(uint32_t op) {
    (void)op;
    uint32_t to = pop_l();
    ColorParts rgb = read_color(pop_l());
    double most = fmax(rgb.a, fmax(rgb.b, rgb.c)), spread = most - fmin(rgb.a, fmin(rgb.b, rgb.c));
    write_color(to, 0, most > 0 ? spread / most : 0, most);
    write_hue(to, hue_of(rgb, most, spread));
}

uint16_t fix_to_small_fract(uint32_t fixed) { return fixed > MAX_SMALL_FRACT ? MAX_SMALL_FRACT : (uint16_t)fixed; }

void t_GetColor(uint32_t op) {
    (void)op;
    uint32_t out = pop_l(), in = pop_l();
    pop_l();
    pop_l();
    rt_warn_once("GetColor", "there is no colour picker; GetColor answers as if it had been cancelled");
    memmove(mem + out, mem + in, 6);
    ret_bool(0);
}

void t_Pack12(uint32_t op) {
    int selector = pop_w();
    switch (selector) {
    case 1: ret_w(fix_to_small_fract(pop_l())); break;
    case 2: ret_l(pop_uw()); break;
    case 3: t_CMY2RGB(op); break;
    case 4: t_RGB2CMY(op); break;
    case 5: t_HSL2RGB(op); break;
    case 6: t_RGB2HSL(op); break;
    case 7: t_HSV2RGB(op); break;
    case 8: t_RGB2HSV(op); break;
    case 9: t_GetColor(op); break;
    default: rt_fatal("Pack12 selector %d: the size of its arguments is not known", selector);
    }
}

void palette_register(void) {
    TB(0xA82E, t_Pack12);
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
    TB(0xAA9D, t_GetEntryUsage);
    TB(0xAA9E, t_SetEntryUsage);
    TB(0xAA9F, t_CTab2Palette);
    TB(0xAAA0, t_Palette2CTab);
    TB(0xAAA1, t_CopyPalette);
    TB(0xAAA2, t_PaletteDispatch);
}
