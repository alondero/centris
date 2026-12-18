/* Less common Toolbox and OS calls: OS utilities, Palette Manager, extra Dialog, TextEdit,
 * Scrap and package calls. */
#include <math.h>
#include "wm.h"
#include "qd.h"

static void no_stack_result(void) { D(0) = 0; }

static void t_ResrvMem(uint32_t op) { (void)op; D(0) = 0; }

static int lower_mac(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

static void t_CmpString(uint32_t op) {
    uint32_t a = A(0), b = A(1);
    int na = a ? RD8(a) : 0, nb = b ? RD8(b) : 0;
    int insensitive = (op & 0x0600) != 0;
    int n = na < nb ? na : nb, cmp = 0;
    for (int i = 0; i < n; i++) {
        int ca = RD8(a + 1 + i), cb = RD8(b + 1 + i);
        if (insensitive) { ca = lower_mac(ca); cb = lower_mac(cb); }
        if (ca != cb) { cmp = ca < cb ? -1 : 1; break; }
    }
    if (!cmp && na != nb) cmp = na < nb ? -1 : 1;
    D(0) = (uint32_t)(int32_t)cmp;
}

static void t_SysEnvirons(uint32_t op) {
    (void)op;
    uint32_t r = A(0);
    if (!r) { D(0) = (uint32_t)-50; return; }
    memset(mem + r, 0, 32);
    WR16(r, 2);
    WR16(r + 2, 9);
    WR16(r + 4, 0x0700);
    WR16(r + 6, 4);
    WR8(r + 8, 1);
    WR8(r + 9, 1);
    WR16(r + 10, 0);
    WR16(r + 12, 0);
    WR16(r + 14, (uint16_t)-1);
    D(0) = 0;
}

int gestalt_query(uint32_t selector, uint32_t *value) {
    uint32_t v = 0;
    switch (selector) {
    case FOURCC('q', 'd', ' ', ' '): v = 0x00000230; break;
    case FOURCC('q', 'd', 'r', 'w'): v = 0x00000007; break; /* Color, DeepGWorlds, DirectPixMaps */
    case FOURCC('s', 'y', 's', 'v'): v = 0x00000700; break;
    case FOURCC('m', 'a', 'c', 'h'): v = 5; break;
    case FOURCC('p', 'r', 'o', 'c'): v = 2; break;
    case FOURCC('s', 'n', 'd', ' '): v = 1; break;
    case FOURCC('c', 'l', 'u', 't'): v = 1; break;
    default:
        if (value) *value = 0;
        return -5551; /* gestaltUndefSelectorErr */
    }
    if (value) *value = v;
    return 0;
}

static void t_Gestalt(uint32_t op) {
    (void)op;
    uint32_t value = 0;
    int err = gestalt_query(D(0), &value);
    A(0) = value;
    D(0) = (uint32_t)(int32_t)err;
}

static void t_GetVol(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    WR16(pb + 22, (uint16_t)-1);
    WR16(pb + 16, 0);
    D(0) = 0;
}
static void t_SetVol(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    file_set_volume((int16_t)RD16(pb + 22));
    WR16(pb + 16, 0);
    D(0) = 0;
}
static void t_GetVolInfo(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    WR16(pb + 22, (uint16_t)-1);
    WR32(pb + 30, 512);
    WR32(pb + 34, 2048);
    WR32(pb + 38, 2048);
    WR32(pb + 42, 1024);
    WR32(pb + 46, 0);
    WR16(pb + 16, 0);
    D(0) = 0;
}

static void t_FixRatio(uint32_t op) {
    (void)op;
    int16_t den = pop_w(), num = pop_w();
    ret_l(den ? (uint32_t)(((int32_t)num << 16) / den) : 0);
}
static void t_HiWord(uint32_t op) { (void)op; ret_w(pop_l() >> 16); }
static void t_LoWord(uint32_t op) { (void)op; ret_w(pop_l() & 0xFFFF); }

static void t_MovePortTo(uint32_t op) {
    (void)op;
    int16_t v = pop_w(), h = pop_w();
    uint32_t port = qd_port();
    if (wm_is_window(port)) {
        /* For a window's port, MovePortTo places the port rectangle at global (h, v), which is
         * how this game repositions its windows (the Window Manager does the same internally). */
        wm_move_window_to(port, h, v);
        return;
    }
    Rect pr = rd_rect(port + PORT_RECT);
    int dh = h - pr.left, dv = v - pr.top;
    wr_rect(port + PORT_RECT, rect_offset(pr, dh, dv));
    rgn_offset(RD32(port + PORT_VIS), dh, dv);
}

static long double rd_ext80(uint32_t a) {
    uint16_t se = (uint16_t)RD16(a);
    uint64_t m = ((uint64_t)RD32(a + 2) << 32) | RD32(a + 6);
    int sign = se >> 15, e = se & 0x7FFF;
    long double v;
    if (e == 0x7FFF) v = (m << 1) ? NAN : INFINITY;
    else if (e == 0 && m == 0) v = 0.0L;
    else v = ldexpl((long double)m, e - 16383 - 63);
    return sign ? -v : v;
}

static void scriptutil_string_to_format_rec(void) {
    uint32_t out = pop_l();
    (void)pop_l();
    uint32_t in = pop_l();
    int n = in ? RD8(in) : 0;
    if (n > 253) n = 253;
    WR8(out, (uint32_t)n);
    WR8(out + 1, 0);
    for (int i = 0; i < n; i++) WR8(out + 2 + i, RD8(in + 1 + i));
    ret_w(0);
}

static void scriptutil_extended_to_string(void) {
    uint32_t out = pop_l();
    (void)pop_l();
    uint32_t format = pop_l();
    uint32_t xaddr = pop_l();
    long double x = rd_ext80(xaddr);
    long long v = llrintl(x);
    int negative = v < 0;
    unsigned long long mag = negative ? (unsigned long long)(-v) : (unsigned long long)v;

    char digits[32], grouped[48];
    snprintf(digits, sizeof digits, "%llu", mag);
    int nd = (int)strlen(digits);
    int use_grouping = 0, decimals = 0, dollar = 0;
    if (format) {
        int n = RD8(format);
        int after_point = 0;
        for (int i = 0; i < n; i++) {
            int c = RD8(format + 2 + i);
            if (c == ',') use_grouping = 1;
            else if (c == '.') after_point = 1;
            else if (c == '0' && after_point) decimals++;
            else if (c == '$') dollar = 1;
            else if (c == ';') break;
        }
    }
    int pos = 0;
    if (negative) grouped[pos++] = '-';
    if (dollar) grouped[pos++] = '$';
    for (int i = 0; i < nd; i++) {
        if (use_grouping && i && (nd - i) % 3 == 0) grouped[pos++] = ',';
        grouped[pos++] = digits[i];
    }
    if (decimals) {
        grouped[pos++] = '.';
        for (int i = 0; i < decimals; i++) grouped[pos++] = '0';
    }
    grouped[pos] = 0;
    c_to_pstr(grouped, out);
    ret_w(0);
}

static void t_TextDispatch(uint32_t op) {
    (void)op;
    uint32_t sel = pop_l();
    if (sel == 0x820CFFECu) scriptutil_string_to_format_rec();
    else if (sel == 0x8210FFE8u) scriptutil_extended_to_string();
    else rt_fatal("unimplemented ScriptUtil selector %08X", sel);
}

static void t_GetCCursor(uint32_t op) {
    (void)op;
    int16_t id = pop_w();
    uint32_t h = rsrc_get(FOURCC('c', 'r', 's', 'r'), id);
    if (!h) h = rsrc_get(FOURCC('C', 'U', 'R', 'S'), id);
    ret_l(h);
}
static void t_SetCCursor(uint32_t op) { (void)op; pop_l(); }
static void t_HiliteColor(uint32_t op) { (void)op; pop_l(); }

/* Palette Manager: 'pltt' resources are 16-byte header + 16 bytes per entry; the first two
 * bytes of the resource hold the entry count, and each entry starts with an RGBColor (three
 * 16-bit components). Windows remember the palette last set with SetPalette, and PmForeColor /
 * PmBackColor pick an entry from the current port's palette. */
#define MAX_WIN_PALETTES 32
static struct { uint32_t win, palette; } win_palettes[MAX_WIN_PALETTES];
static int n_win_palettes;
static uint32_t last_palette;

static int palette_entry(uint32_t palette, int index, uint16_t rgb[3]) {
    uint32_t p = palette ? deref(palette) : 0;
    if (!p) return 0;
    int n = (int16_t)RD16(p);
    if (index < 0 || index >= n) return 0;
    uint32_t e = p + 16 + (uint32_t)index * 16;
    rgb[0] = RD16(e);
    rgb[1] = RD16(e + 2);
    rgb[2] = RD16(e + 4);
    return 1;
}

static uint32_t port_palette(uint32_t port) {
    for (int i = n_win_palettes - 1; i >= 0; i--)
        if (win_palettes[i].win == port) return win_palettes[i].palette;
    return last_palette;
}

static void t_GetNewPalette(uint32_t op) {
    (void)op;
    int16_t id = pop_w();
    ret_l(rsrc_get(FOURCC('p', 'l', 't', 't'), id));
}
static void t_DisposePalette(uint32_t op) { (void)op; pop_l(); }
static void t_SetPalette(uint32_t op) {
    (void)op;
    pop_uw();
    uint32_t pal = pop_l(), win = pop_l();
    if (!pal) return;
    for (int i = 0; i < n_win_palettes; i++)
        if (win_palettes[i].win == win) { win_palettes[i].palette = pal; last_palette = pal; return; }
    if (n_win_palettes < MAX_WIN_PALETTES) win_palettes[n_win_palettes++] = (typeof(win_palettes[0])){win, pal};
    last_palette = pal;
}
static void t_PmColor(uint32_t op) {
    (void)op;
    int16_t index = pop_w();
    uint32_t port = qd_port();
    if (!port_is_color(port)) return;
    uint16_t rgb[3];
    if (!palette_entry(port_palette(port), index, rgb)) return;
    uint32_t at = port + (op == 0xAA97 ? CPORT_RGBFG : CPORT_RGBBK);
    WR16(at, rgb[0]);
    WR16(at + 2, rgb[1]);
    WR16(at + 4, rgb[2]);
}
static void t_AnimateEntry(uint32_t op) { (void)op; pop_l(); pop_w(); pop_l(); }
static void t_AnimatePalette(uint32_t op) { (void)op; pop_w(); pop_w(); pop_w(); pop_l(); pop_l(); }
static void t_GetEntryColor(uint32_t op) {
    (void)op;
    uint32_t rgb = pop_l();
    int16_t index = pop_w();
    uint32_t pal = pop_l();
    uint16_t c[3] = {0, 0, 0};
    palette_entry(pal, index, c);
    if (rgb) { WR16(rgb, c[0]); WR16(rgb + 2, c[1]); WR16(rgb + 4, c[2]); }
}

#define D_ITEMS 156
static uint32_t mono_item_at(uint32_t d, int item) {
    uint32_t q = deref(RD32(d + D_ITEMS)) + 2;
    for (int i = 1; i < item; i++) {
        int len = RD8(q + 13);
        q += 14 + len + (len & 1);
    }
    return q;
}
static void t_HideDialogItem(uint32_t op) {
    (void)op;
    int16_t item = pop_w();
    uint32_t d = pop_l();
    if (item > 0) WR8(mono_item_at(d, item) + 12, RD8(mono_item_at(d, item) + 12) | 0x80);
}
static void t_ShowDialogItem(uint32_t op) {
    (void)op;
    int16_t item = pop_w();
    uint32_t d = pop_l();
    if (item > 0) WR8(mono_item_at(d, item) + 12, RD8(mono_item_at(d, item) + 12) & 0x7F);
}
static void t_FindDialogItem(uint32_t op) {
    (void)op;
    Point p = pt_from_l(pop_l());
    uint32_t d = pop_l();
    int count = (int16_t)RD16(deref(RD32(d + D_ITEMS))) + 1;
    int found = 0;
    for (int i = 1; i <= count; i++) {
        Rect r = rd_rect(mono_item_at(d, i) + 4);
        if (pt_in_rect(p, r)) { found = i - 1; break; }
    }
    ret_w((uint16_t)found);
}
static void t_DialogSelect(uint32_t op) {
    (void)op;
    uint32_t itemp = pop_l();
    uint32_t dlg = pop_l();
    uint32_t ev = pop_l();
    if (itemp) WR16(itemp, 0);
    int what = (int16_t)RD16(ev);
    if (rt_trace_traps) rt_log("DialogSelect what %d dlgptr %08X msg %08X", what, dlg, RD32(ev + 2));
    if (what == evUpdate) {
        uint32_t w = RD32(ev + 2);
        if (dialog_is(w)) {
            if (dlg) WR32(dlg, w);
            PUSH32(w);
            TRAP(0xA922);
            dialog_draw(w);
            PUSH32(w);
            TRAP(0xA923);
            plat_present();
        }
    }
    ret_bool(0);
}

#define TE_DEST 0
#define TE_VIEW 8
static void t_TEScroll(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    int16_t dv = pop_w(), dh = pop_w();
    uint32_t p = deref(h);
    wr_rect(p + TE_DEST, rect_offset(rd_rect(p + TE_DEST), dh, dv));
}
extern void t_TENew(uint32_t op);
static void t_TEStylNew(uint32_t op) { t_TENew(op); }

static void t_Dequeue(uint32_t op) { (void)op; D(0) = 0; }
static void t_Enqueue(uint32_t op) { (void)op; D(0) = 0; }

static void t_InfoScrap(uint32_t op) { (void)op; ret_l(0x960); }
static void t_UnloadScrap(uint32_t op) { (void)op; }

static void t_Pack6(uint32_t op) {
    (void)op;
    uint16_t sel = pop_uw();
    if (sel == 0x0002 || sel == 0x000E || sel == 0x0010) D(0) = 0;
    else if (sel == 0x0006) A(0) = 0;
    else D(0) = 0;
}

static void t_Pack7(uint32_t op) {
    (void)op;
    uint16_t sel = pop_uw();
    if (sel == 0) {
        char buf[32];
        snprintf(buf, sizeof buf, "%ld", (long)(int32_t)D(0));
        c_to_pstr(buf, A(0));
    } else if (sel == 1) {
        uint32_t p = A(0);
        int n = RD8(p), v = 0, sign = 1, i = 0;
        if (n && RD8(p + 1) == '-') { sign = -1; i = 1; }
        for (; i < n; i++) {
            int c = RD8(p + 1 + i);
            if (c < '0' || c > '9') break;
            v = v * 10 + c - '0';
        }
        D(0) = (uint32_t)(int32_t)(v * sign);
    }
}

static void t_PopUpMenuSelect(uint32_t op) {
    (void)op;
    pop_w();
    int16_t left = pop_w(), top = pop_w();
    pop_l();
    Point p = {top, left};
    ret_l(wm_take_menu_choice(p));
}

static void t_SetItemCmd(uint32_t op) {
    (void)op;
    int key = pop_char();
    int16_t item = pop_w();
    uint32_t menu = pop_l();
    uint32_t mp = deref(menu);
    uint32_t p = mp + 14;
    p += RD8(p) + 1;
    for (int i = 1; RD8(p); i++) {
        if (i == item) {
            WR8(p + RD8(p) + 2, (uint32_t)key);
            break;
        }
        p += RD8(p) + 1 + 4;
    }
}

void extras_register(void) {
    TB(0xA040, t_ResrvMem);
    TB(0xA03C, t_CmpString);
    TB(0xA090, t_SysEnvirons);
    TB(0xA1AD, t_Gestalt);
    TB(0xA014, t_GetVol);
    TB(0xA015, t_SetVol);
    TB(0xA007, t_GetVolInfo);
    TB(0xA869, t_FixRatio);
    TB(0xA86A, t_HiWord);
    TB(0xA86B, t_LoWord);
    TB(0xA877, t_MovePortTo);
    TB(0xA8B5, t_TextDispatch);
    TB(0xAA1B, t_GetCCursor);
    TB(0xAA1C, t_SetCCursor);
    TB(0xAA22, t_HiliteColor);
    TB(0xAA92, t_GetNewPalette);
    TB(0xAA93, t_DisposePalette);
    TB(0xAA95, t_SetPalette);
    TB(0xAA97, t_PmColor);
    TB(0xAA98, t_PmColor);
    TB(0xAA99, t_AnimateEntry);
    TB(0xAA9A, t_AnimatePalette);
    TB(0xAA9B, t_GetEntryColor);
    TB(0xA827, t_HideDialogItem);
    TB(0xA828, t_ShowDialogItem);
    TB(0xA984, t_FindDialogItem);
    TB(0xA980, t_DialogSelect);
    TB(0xA9DD, t_TEScroll);
    TB(0xA83E, t_TEStylNew);
    TB(0xA96E, t_Dequeue);
    TB(0xA96F, t_Enqueue);
    TB(0xA9F9, t_InfoScrap);
    TB(0xA9FA, t_UnloadScrap);
    TB(0xA9ED, t_Pack6);
    TB(0xA9EE, t_Pack7);
    TB(0xA80B, t_PopUpMenuSelect);
    TB(0xA84F, t_SetItemCmd);
    (void)no_stack_result;
}
