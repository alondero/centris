#include "wm.h"
#include "ui_theme.h"

#define D_ITEMS 156
#define D_TEXTH 160
#define D_EDITFIELD 164
#define D_EDITOPEN 166
#define D_DEFITEM 168
#define D_SIZE 170

enum { userItem = 0, btnCtrl = 4, chkCtrl = 5, radCtrl = 6, resCtrl = 7, statText = 8, editText = 16,
       iconItem = 32, picItem = 64, itemDisable = 128 };

typedef struct {
    uint32_t w;
    int owns_storage;
    int cancel_item;
} DlgInfo;

#define MAXDLG 16
static DlgInfo dlgs[MAXDLG];
static int ndlgs;
static uint32_t ev_rec;

static DlgInfo *dinfo(uint32_t w) {
    for (int i = 0; i < ndlgs; i++)
        if (dlgs[i].w == w) return &dlgs[i];
    return NULL;
}

int dialog_is(uint32_t w) { return dinfo(w) != NULL; }

static uint32_t modal_now;

int dialog_runs_modally(uint32_t w) { return w && w == modal_now; }

static uint32_t set_modal_now(uint32_t d) {
    uint32_t before = modal_now;
    modal_now = d;
    wm_modal_dialog_changed();
    return before;
}

static int item_count(uint32_t d) { return (int16_t)RD16(deref(RD32(d + D_ITEMS))) + 1; }

static uint32_t item_at(uint32_t d, int item) {
    uint32_t q = deref(RD32(d + D_ITEMS)) + 2;
    for (int i = 1; i < item; i++) {
        int len = RD8(q + 13);
        q += 14 + len + (len & 1);
    }
    return q;
}

static int item_type(uint32_t d, int i) { return RD8(item_at(d, i) + 12); }
static uint32_t item_handle(uint32_t d, int i) { return RD32(item_at(d, i)); }
static Rect item_rect(uint32_t d, int i) { return rd_rect(item_at(d, i) + 4); }

static int handle_text(uint32_t h, char *out, int max) {
    int n = h ? (int)mm_handle_size(h) : 0;
    if (n > max - 1) n = max - 1;
    if (n > 0) memcpy(out, mem + deref(h), n);
    out[n < 0 ? 0 : n] = 0;
    return n;
}

static void param_subst(const char *in, char *out, int max) {
    int o = 0;
    for (const char *s = in; *s && o < max - 1; s++) {
        if (s[0] == '^' && s[1] >= '0' && s[1] <= '3') {
            uint32_t h = RD32(LM_DAStrings + 4 * (s[1] - '0'));
            if (h && deref(h)) {
                uint32_t p = deref(h);
                for (int k = 0; k < RD8(p) && o < max - 1; k++) out[o++] = (char)RD8(p + 1 + k);
            }
            s++;
        } else {
            out[o++] = *s;
        }
    }
    out[o] = 0;
}

static void edit_attach(uint32_t d, int item) {
    uint32_t te = RD32(d + D_TEXTH), h = item_handle(d, item);
    Rect r = item_rect(d, item);
    if (te) te_share(te, r, h);
    else WR32(d + D_TEXTH, te_new_shared(d, r, h));
}

static void edit_select(uint32_t d, int start, int end) {
    uint32_t te = RD32(d + D_TEXTH);
    if (te) te_set_selection(te, start, end);
}

static void edit_selection(uint32_t d, int *start, int *end) {
    uint32_t te = RD32(d + D_TEXTH);
    *start = *end = 0;
    if (te) te_selection(te, start, end);
}

static void text_box(DrawCtx *c, Rect r, const uint8_t *s, int n, int font, int size, int face, int mode) {
    int asc, desc, wid, lead;
    font_info(font, size, face, &asc, &desc, &wid, &lead);
    int lh = asc + desc + lead, y = r.top + asc, w = r.right - r.left;
    int i = 0;
    while (i < n && y - asc < r.bottom) {
        int line_end, next;
        text_wrap_line(font, size, face, s, i, n, w, &line_end, &next);
        ctx_draw_text(c, r.left, y, s + i, line_end - i, font, size, face, mode);
        i = next;
        y += lh;
    }
}

static void erase_rect(uint32_t w, DrawCtx *c, Rect r) {
    if (rt_game.modern_controls) {
        ctx_solid_rect(c, r, UI_DIALOG_BG);
        return;
    }
    Pat bk = port_bk_pat(w);
    ctx_fill_rect(c, r, &bk, 8);
    pat_free(&bk);
}

static uint32_t dialog_cicn(int16_t id) {
    static struct { int16_t id; uint32_t h; } cache[16];
    static int n;
    for (int i = 0; i < n; i++)
        if (cache[i].id == id) return cache[i].h;
    uint32_t h = qd_get_cicn(id);
    if (h && n < 16) {
        cache[n].id = id;
        cache[n++].h = h;
    }
    return h;
}

static int text_x_of(const char *t, int idx) { return text_width(0, 12, 0, (const uint8_t *)t, idx); }

static void draw_item(uint32_t d, int i) {
    int type = item_type(d, i) & 0x7F;
    Rect r = item_rect(d, i);
    uint32_t h = item_handle(d, i);
    DrawCtx c;
    ctx_from_port(&c, d);
    char raw[1024], txt[1024];
    switch (type) {
    case btnCtrl:
    case chkCtrl:
    case radCtrl:
    case resCtrl:
        if (h) ctl_redraw(h, 0);
        break;
    case statText:
        handle_text(h, raw, sizeof raw);
        param_subst(raw, txt, sizeof txt);
        erase_rect(d, &c, r);
        text_box(&c, r, (const uint8_t *)txt, (int)strlen(txt), (int16_t)RD16(d + PORT_TXFONT),
                 (int16_t)RD16(d + PORT_TXSIZE), RD8(d + PORT_TXFACE), RD16(d + PORT_TXMODE));
        break;
    case editText: {
        int n = handle_text(h, txt, sizeof txt);
        Rect f = mkrect(r.top - 3, r.left - 3, r.bottom + 3, r.right + 3);
        erase_rect(d, &c, f);
        if (rt_game.modern_controls) {
            ctx_solid_rect(&c, f, UI_FIELD_BG);
            ctx_frame_rect(&c, f, 1, 1, UI_FIELD_EDGE);
        } else {
            ctx_frame_rect(&c, f, 1, 1, 0);
        }
        DrawCtx inner;
        ctx_from_port(&inner, d);
        hr_sect_rect(&inner.clip, r);
        int asc, desc, wid, lead;
        font_info(0, 12, 0, &asc, &desc, &wid, &lead);
        ctx_draw_text(&inner, r.left, r.top + asc, (const uint8_t *)txt, n, 0, 12, 0, 1);
        if ((int16_t)RD16(d + D_EDITFIELD) == i - 1) {
            int a, b;
            edit_selection(d, &a, &b);
            if (a > n) a = n;
            if (b > n) b = n;
            int xa = r.left + text_x_of(txt, a), xb = r.left + text_x_of(txt, b);
            if (a == b) ctx_solid_rect(&inner, mkrect(r.top, xa, r.top + asc + desc, xa + 1), 0);
            else ctx_invert_rect(&inner, mkrect(r.top, xa, r.top + asc + desc + lead, xb));
        }
        ctx_free(&inner);
        break;
    }
    case iconItem: {
        int16_t id = (int16_t)RD16(item_at(d, i) + 14);
        uint32_t ci = dialog_cicn(id);
        if (ci) {
            ctx_free(&c);
            qd_plot_cicn(ci, r);
            return;
        }
        uint32_t len;
        const uint8_t *ic = rsrc_raw(FOURCC('I', 'C', 'O', 'N'), id, &len);
        if (ic && len >= 128)
            for (int y = 0; y < 32; y++)
                for (int x = 0; x < 32; x++)
                    if (ic[y * 4 + x / 8] & (0x80 >> (x & 7)))
                        ctx_solid_rect(&c, mkrect(r.top + y, r.left + x, r.top + y + 1, r.left + x + 1), 0);
        break;
    }
    case picItem:
        if (h) {
            ctx_free(&c);
            qd_draw_picture(h, r);
            return;
        }
        break;
    case userItem:
        if (h) {
            guest_call(h, 'V', "LW", d, (uint32_t)i);
        }
        break;
    }
    ctx_free(&c);
}

void dialog_draw(uint32_t d) {
    int n = item_count(d);
    for (int i = 1; i <= n; i++) draw_item(d, i);
}

static void redraw_item_handle(uint32_t h) {
    for (int k = 0; k < ndlgs; k++) {
        uint32_t d = dlgs[k].w;
        int n = item_count(d);
        for (int i = 1; i <= n; i++)
            if (item_handle(d, i) == h) {
                draw_item(d, i);
                return;
            }
    }
}

int dialog_draw_te(uint32_t te) {
    for (int k = 0; k < ndlgs; k++) {
        uint32_t d = dlgs[k].w;
        int ef = (int16_t)RD16(d + D_EDITFIELD) + 1;
        if (RD32(d + D_TEXTH) != te) continue;
        if (ef > 0) draw_item(d, ef);
        return 1;
    }
    return 0;
}

static void set_edit_field(uint32_t d, int item, int sel_all) {
    int old = (int16_t)RD16(d + D_EDITFIELD) + 1;
    WR16(d + D_EDITFIELD, (uint16_t)(item - 1));
    if (item > 0) {
        int n = (int)mm_handle_size(item_handle(d, item));
        edit_attach(d, item);
        edit_select(d, sel_all ? 0 : n, n);
    }
    if (old > 0 && old != item) draw_item(d, old);
    if (item > 0) draw_item(d, item);
}

static uint32_t new_dialog(uint32_t storage, Rect bounds, const char *title, int visible, int proc,
                           uint32_t behind, int goaway, uint32_t refcon, uint32_t items, int color) {
    if (ndlgs >= MAXDLG) rt_fatal("too many dialogs");
    int owns = !storage;
    if (owns) storage = mm_new_ptr(D_SIZE);
    uint32_t d = wm_new_window(storage, bounds, title, 0, proc, behind, goaway, refcon, color);
    WR16(d + W_KIND, 2);
    WR32(d + D_ITEMS, items);
    WR32(d + D_TEXTH, 0);
    WR16(d + D_EDITFIELD, 0xFFFF);
    WR16(d + D_EDITOPEN, 0);
    WR16(d + D_DEFITEM, 1);
    DlgInfo *di = &dlgs[ndlgs++];
    memset(di, 0, sizeof *di);
    di->w = d;
    di->owns_storage = owns;
    int n = item_count(d), first_edit = 0;
    for (int i = 1; i <= n; i++) {
        uint32_t q = item_at(d, i);
        int type = RD8(q + 12) & 0x7F, len = RD8(q + 13);
        Rect r = rd_rect(q + 4);
        uint32_t h = 0;
        char t[256];
        int tl = len < 255 ? len : 255;
        memcpy(t, mem + q + 14, tl);
        t[tl] = 0;
        switch (type) {
        case btnCtrl: h = ctl_new(d, r, t, 1, 0, 0, 1, 0, 0); break;
        case chkCtrl: h = ctl_new(d, r, t, 1, 0, 0, 1, 1, 0); break;
        case radCtrl: h = ctl_new(d, r, t, 1, 0, 0, 1, 2, 0); break;
        case resCtrl: {
            int16_t id = (int16_t)RD16(q + 14);
            uint32_t clen;
            const uint8_t *cd = rsrc_raw(FOURCC('C', 'N', 'T', 'L'), id, &clen);
            if (cd) {
#define B16(o) ((int16_t)((cd[o] << 8) | cd[(o) + 1]))
                char ct[256];
                memcpy(ct, cd + 23, cd[22]);
                ct[cd[22]] = 0;
                uint32_t rc = ((uint32_t)cd[18] << 24) | ((uint32_t)cd[19] << 16) | ((uint32_t)cd[20] << 8) | cd[21];
                h = ctl_new(d, r, ct, B16(10) != 0, B16(8), B16(14), B16(12), B16(16), rc);
#undef B16
            }
            break;
        }
        case statText:
        case editText:
            h = mm_new_handle_from(mem + q + 14, len);
            if (rt_trace_traps) rt_log("dialog item %d text \"%s\"", i, t);
            if (type == editText && !first_edit) first_edit = i;
            break;
        case picItem:
            h = rsrc_get(FOURCC('P', 'I', 'C', 'T'), (int16_t)RD16(q + 14));
            break;
        case iconItem:
            h = rsrc_get(FOURCC('I', 'C', 'O', 'N'), (int16_t)RD16(q + 14));
            break;
        }
        WR32(q, h);
    }
    if (first_edit) {
        WR16(d + D_EDITFIELD, (uint16_t)(first_edit - 1));
        edit_attach(d, first_edit);
        edit_select(d, 0, (int)mm_handle_size(item_handle(d, first_edit)));
    }
    if (visible) wm_show(d, 1);
    return d;
}

static void dispose_dialog(uint32_t d, int free_storage) {
    DlgInfo *di = dinfo(d);
    if (!di) return;
    int n = item_count(d);
    for (int i = 1; i <= n; i++) {
        int type = item_type(d, i) & 0x7F;
        uint32_t h = item_handle(d, i);
        if ((type == statText || type == editText) && h) mm_dispose_handle(h);
    }
    if (RD32(d + D_TEXTH)) mm_dispose_handle(RD32(d + D_TEXTH));
    if (free_storage) mm_dispose_handle(RD32(d + D_ITEMS));
    int owns = di->owns_storage;
    *di = dlgs[--ndlgs];
    if (modal_now == d) modal_now = 0;
    wm_dispose(d, free_storage);
    if (free_storage && owns) mm_dispose_ptr(d);
}

enum { hiddenBeyond = 8192, hiddenShift = 16384 };

static Rect item_extent(uint32_t d, int i) {
    Rect r = item_rect(d, i);
    if ((item_type(d, i) & 0x7F) == editText) r = mkrect(r.top - 3, r.left - 3, r.bottom + 3, r.right + 3);
    return r;
}

static void move_item(uint32_t d, int i, int dh) {
    Rect r = item_rect(d, i);
    wr_rect(item_at(d, i) + 4, mkrect(r.top, r.left + dh, r.bottom, r.right + dh));
}

static void invalidate_local(uint32_t d, Rect r) {
    Rect c = wm_content_global(d), port = port_rect(d);
    int dv = c.top - port.top, dh = c.left - port.left;
    HRgn rgn;
    hr_init(&rgn);
    hr_from_rect(&rgn, mkrect(r.top + dv, r.left + dh, r.bottom + dv, r.right + dh));
    wm_invalidate_global(d, &rgn);
    hr_free(&rgn);
}

void t_HideDialogItem(uint32_t op) {
    (void)op;
    int i = pop_w();
    uint32_t d = pop_l();
    if (i < 1 || i > item_count(d) || item_rect(d, i).left >= hiddenBeyond) return;
    Rect r = item_extent(d, i);
    int type = item_type(d, i) & 0x7F;
    if ((type & ~3) == btnCtrl && item_handle(d, i)) {
        PUSH32(item_handle(d, i));
        TRAP(0xA958);
    }
    move_item(d, i, hiddenShift);
    if (type == editText && (int16_t)RD16(d + D_EDITFIELD) == i - 1) edit_attach(d, i);
    DrawCtx c;
    ctx_from_port(&c, d);
    erase_rect(d, &c, r);
    ctx_free(&c);
    invalidate_local(d, r);
}

void t_ShowDialogItem(uint32_t op) {
    (void)op;
    int i = pop_w();
    uint32_t d = pop_l();
    if (i < 1 || i > item_count(d) || item_rect(d, i).left < hiddenBeyond) return;
    move_item(d, i, -hiddenShift);
    int type = item_type(d, i) & 0x7F;
    if ((type & ~3) == btnCtrl && item_handle(d, i)) {
        PUSH32(item_handle(d, i));
        TRAP(0xA957);
    }
    if (type == editText && (int16_t)RD16(d + D_EDITFIELD) == i - 1) edit_attach(d, i);
    invalidate_local(d, item_extent(d, i));
}

static int find_item(uint32_t d, Point local) {
    int n = item_count(d);
    for (int i = 1; i <= n; i++) {
        if (pt_in_rect(local, item_extent(d, i))) return i;
    }
    return 0;
}

static int item_enabled(uint32_t d, int i) { return !(item_type(d, i) & itemDisable); }

static void flash_button(uint32_t d, int i) {
    uint32_t h = item_handle(d, i);
    if (!h) return;
    ctl_redraw(h, 10);
    plat_present();
    plat_sleep_ms(130);
    ctl_redraw(h, 0);
}

static int usable_item(uint32_t d, int i) { return i > 0 && i <= item_count(d) && item_enabled(d, i); }

static int standard_key_item(uint32_t d, uint32_t msg, uint16_t mods) {
    int ch = msg & 0xFF, command = (mods & modCmdKey) != 0;
    int item = 0;
    if ((ch == '\r' || ch == 3) && !command) item = (int16_t)RD16(d + D_DEFITEM);
    else if (ch == 0x1B || (command && ch == '.')) item = dinfo(d)->cancel_item;
    return usable_item(d, item) ? item : 0;
}

static int edit_key(uint32_t d, int item, int ch) {
    uint32_t h = item_handle(d, item);
    int n = (int)mm_handle_size(h);
    int a, b;
    edit_selection(d, &a, &b);
    if (a > n) a = n;
    if (b > n) b = n;
    if (ch == 0x1C) {
        a = b = a > 0 && a == b ? a - 1 : a;
    } else if (ch == 0x1D) {
        a = b = b < n && a == b ? b + 1 : b;
    } else if (ch == 0x08 || ch >= 0x20) {
        if (ch == 0x08 && a == b && a > 0) a--;
        int ins = ch == 0x08 ? 0 : 1;
        if (ins && n - (b - a) >= 255) return 0;
        int nn = n - (b - a) + ins;
        uint8_t buf[512];
        memcpy(buf, mem + deref(h), n);
        memmove(buf + a + ins, buf + b, n - b);
        if (ins) buf[a] = (uint8_t)ch;
        mm_set_handle_size(h, nn);
        memcpy(mem + deref(h), buf, nn);
        a = b = a + ins;
    } else {
        return 0;
    }
    edit_attach(d, item);
    edit_select(d, a, b);
    draw_item(d, item);
    return 1;
}

static int next_edit_item(uint32_t d, int from) {
    int n = item_count(d);
    for (int k = 1; k <= n; k++) {
        int i = (from + k - 1) % n + 1;
        if ((item_type(d, i) & 0x7F) == editText) return i;
    }
    return 0;
}

static void edit_click(uint32_t d, int i, Point local) {
    char txt[256];
    int n = handle_text(item_handle(d, i), txt, sizeof txt), pos = n;
    Rect r = item_rect(d, i);
    for (int k = 0; k <= n; k++)
        if (r.left + text_x_of(txt, k) >= local.h) {
            pos = k;
            break;
        }
    set_edit_field(d, i, 0);
    edit_select(d, pos, pos);
    draw_item(d, i);
    Point o = port_origin(d);
    r = rect_offset(r, -o.h, -o.v);
    plat_text_field(d, &r);
}

static int call_filter(uint32_t filter, uint32_t d, uint32_t ev, uint32_t item_ptr) {
    return (int)guest_call(filter, 'B', "LLL", d, ev, item_ptr);
}

static void update_dialog_window(uint32_t w) {
    PUSH32(w);
    TRAP(0xA922);
    dialog_draw(w);
    PUSH32(w);
    TRAP(0xA923);
}

static int wait_for_item(uint32_t d, uint32_t filter, uint32_t item_ptr) {
    if (!ev_rec) ev_rec = sys_alloc(16);
    for (;;) {
        int got = ev_wait(0xFFFF & ~(1 << evKeyUp), ev_rec, 2);
        if (!got) WR16(ev_rec, evNull);
        if (filter && call_filter(filter, d, ev_rec, item_ptr)) return (int16_t)RD16(item_ptr);
        int what = (int16_t)RD16(ev_rec);
        uint32_t msg = RD32(ev_rec + 2);
        Point where = rd_pt(ev_rec + 10);
        uint16_t mods = (uint16_t)RD16(ev_rec + 14);
        if (what == evUpdate) {
            uint32_t w = msg;
            if (w == d || dialog_is(w)) {
                update_dialog_window(w);
            } else {
                plat_sleep_ms(5);
            }
        } else if (what == evKeyDown || what == evAutoKey) {
            int ch = msg & 0xFF;
            int chosen = standard_key_item(d, msg, mods);
            if (chosen) {
                flash_button(d, chosen);
                WR16(item_ptr, (uint16_t)chosen);
                return chosen;
            }
            if (mods & modCmdKey) continue;
            int ef = (int16_t)RD16(d + D_EDITFIELD) + 1;
            if (ef > 0) {
                if (ch == '\t') {
                    set_edit_field(d, next_edit_item(d, ef), 1);
                    continue;
                }
                edit_key(d, ef, ch);
                if (item_enabled(d, ef)) {
                    WR16(item_ptr, (uint16_t)ef);
                    return ef;
                }
            }
        } else if (what == evMouseDown) {
            uint32_t w;
            int part = wm_find(where, &w);
            if (w != d || part != inContent) {
                if (part == inDrag && w == d) wm_drag(d, where);
                else plat_beep();
                continue;
            }
            Point local = wm_to_local(d, where);
            int i = find_item(d, local);
            if (!i) continue;
            int type = item_type(d, i) & 0x7F;
            if (type == btnCtrl || type == chkCtrl || type == radCtrl || type == resCtrl) {
                uint32_t h = item_handle(d, i);
                if (!h || !ctl_track(h, local)) continue;
            } else if (type == editText) {
                edit_click(d, i, local);
            }
            if (item_enabled(d, i)) {
                WR16(item_ptr, (uint16_t)i);
                return i;
            }
        }
    }
}

static int control_item_type(int type) {
    return type == btnCtrl || type == chkCtrl || type == radCtrl || type == resCtrl;
}

static int dialog_mouse_hit(uint32_t d, Point where) {
    Point local = wm_to_local(d, where);
    int i = find_item(d, local);
    if (!i) return 0;
    int type = item_type(d, i) & 0x7F;
    int enabled = item_enabled(d, i);
    if (type == editText) {
        edit_click(d, i, local);
    } else if (control_item_type(type)) {
        uint32_t h = item_handle(d, i);
        if (!enabled || !h || !ctl_track(h, local)) return 0;
    }
    return enabled ? i : 0;
}

static int dialog_key_hit(uint32_t d, uint32_t msg, uint16_t mods) {
    if (mods & modCmdKey) return 0;
    int ef = (int16_t)RD16(d + D_EDITFIELD) + 1;
    if (ef < 1 || ef > item_count(d) || (item_type(d, ef) & 0x7F) != editText)
        ef = next_edit_item(d, 0);
    if (!ef) return 0;
    int ch = msg & 0xFF;
    if (ch == '\t') {
        ef = next_edit_item(d, ef);
        if (ef) set_edit_field(d, ef, 1);
        return 0;
    }
    int handled = edit_key(d, ef, ch);
    if (!handled || !item_enabled(d, ef)) return 0;
    return ef;
}

void t_DialogSelect(uint32_t op) {
    (void)op;
    uint32_t itemp = pop_l();
    uint32_t dlg = pop_l();
    uint32_t ev = pop_l();
    if (itemp) WR16(itemp, 0);
    int what = (int16_t)RD16(ev);
    uint32_t msg = RD32(ev + 2);
    uint32_t w = 0;
    Point where = {0, 0};
    int part = inContent;
    if (what == evUpdate || what == evActivate) {
        w = msg;
    } else if (what == evMouseDown) {
        where = rd_pt(ev + 10);
        part = wm_find(where, &w);
    } else {
        w = wm_front();
    }
    if (rt_trace_traps) rt_log("DialogSelect what %d dlgptr %08X msg %08X", what, dlg, msg);
    if (!dialog_is(w)) {
        ret_bool(0);
        return;
    }
    if (dlg) WR32(dlg, w);
    qd_set_port(w);
    int hit = 0;
    if (what == evUpdate) {
        update_dialog_window(w);
        plat_present();
    } else if (what == evMouseDown) {
        if (part == inContent) hit = dialog_mouse_hit(w, where);
    } else if (what == evKeyDown || what == evAutoKey) {
        hit = dialog_key_hit(w, msg, (uint16_t)RD16(ev + 14));
    }
    if (hit && itemp) WR16(itemp, (uint16_t)hit);
    ret_bool(hit != 0);
}

void t_InitDialogs(uint32_t op) {
    (void)op;
    pop_l();
    for (int i = 0; i < 4; i++)
        if (!RD32(LM_DAStrings + 4 * i)) WR32(LM_DAStrings + 4 * i, mm_new_handle(256));
}

void t_GetNewDialog(uint32_t op) {
    (void)op;
    uint32_t behind = pop_l(), storage = pop_l();
    int16_t id = pop_w();
    uint32_t len;
    const uint8_t *dl = rsrc_raw(FOURCC('D', 'L', 'O', 'G'), id, &len);
    if (!dl) { ret_l(0); return; }
#define B16(o) ((int16_t)((dl[o] << 8) | dl[(o) + 1]))
    Rect b = mkrect(B16(0), B16(2), B16(4), B16(6));
    int proc = B16(8), vis = dl[10], goaway = dl[12];
    uint32_t refcon = ((uint32_t)dl[14] << 24) | ((uint32_t)dl[15] << 16) | ((uint32_t)dl[16] << 8) | dl[17];
    int16_t items_id = B16(18);
#undef B16
    char t[256];
    memcpy(t, dl + 21, dl[20]);
    t[dl[20]] = 0;
    b = wm_position_from_resource(b, proc, dl, len, 20);
    uint32_t ilen;
    const uint8_t *di = rsrc_raw(FOURCC('D', 'I', 'T', 'L'), items_id, &ilen);
    if (!di) { ret_l(0); return; }
    uint32_t items = mm_new_handle_from(di, ilen);
    uint32_t color_table_len;
    int color = rsrc_raw(FOURCC('d', 'c', 't', 'b'), id, &color_table_len) != NULL;
    ret_l(new_dialog(storage, b, t, vis, proc, behind, goaway, refcon, items, color));
}

static void new_dialog_common(int color) {
    uint32_t items = pop_l(), refcon = pop_l();
    int goaway = pop_bool();
    uint32_t behind = pop_l();
    int16_t proc = pop_w();
    int vis = pop_bool();
    uint32_t title = pop_l();
    Rect b = rd_rect(pop_l());
    uint32_t storage = pop_l();
    char t[256];
    pstr_to_c(title, t, sizeof t);
    ret_l(new_dialog(storage, b, t, vis, proc, behind, goaway, refcon, items, color));
}
void t_NewDialog(uint32_t op) { (void)op; new_dialog_common(0); }
void t_NewCDialog(uint32_t op) { (void)op; new_dialog_common(1); }

void t_CloseDialog(uint32_t op) { (void)op; dispose_dialog(pop_l(), 0); }
void t_DisposeDialog(uint32_t op) { (void)op; dispose_dialog(pop_l(), 1); }

void t_ParamText(uint32_t op) {
    (void)op;
    uint32_t s[4];
    for (int i = 3; i >= 0; i--) s[i] = pop_l();
    for (int i = 0; i < 4; i++) {
        if (rt_trace_traps && s[i]) {
            char pt[256];
            pstr_to_c(s[i], pt, sizeof pt);
            rt_log("ParamText ^%d \"%s\"", i, pt);
        }
        uint32_t h = RD32(LM_DAStrings + 4 * i);
        if (!h) {
            h = mm_new_handle(256);
            WR32(LM_DAStrings + 4 * i, h);
        }
        if (s[i]) memcpy(mem + deref(h), mem + s[i], RD8(s[i]) + 1);
        else WR8(deref(h), 0);
    }
}

void t_GetDItem(uint32_t op) {
    (void)op;
    uint32_t box = pop_l(), item = pop_l(), type = pop_l();
    int16_t i = pop_w();
    uint32_t d = pop_l();
    if (i < 1 || i > item_count(d)) return;
    uint32_t q = item_at(d, i);
    if (rt_trace_traps) rt_log("GetDItem %d -> type %d handle %08X", i, RD8(q + 12), RD32(q));
    if (type) WR16(type, RD8(q + 12));
    if (item) WR32(item, RD32(q));
    if (box) wr_rect(box, rd_rect(q + 4));
}

void t_SetDItem(uint32_t op) {
    (void)op;
    uint32_t box = pop_l(), item = pop_l();
    int16_t type = pop_w(), i = pop_w();
    uint32_t d = pop_l();
    if (i < 1 || i > item_count(d)) return;
    uint32_t q = item_at(d, i);
    WR8(q + 12, (uint8_t)type);
    WR32(q, item);
    wr_rect(q + 4, rd_rect(box));
}

void t_SetIText(uint32_t op) {
    (void)op;
    uint32_t s = pop_l(), h = pop_l();
    if (rt_trace_traps) {
        char t[256];
        pstr_to_c(s, t, sizeof t);
        rt_log("SetIText %08X \"%s\"", h, t);
    }
    if (!h) return;
    int n = RD8(s);
    mm_set_handle_size(h, n);
    memcpy(mem + deref(h), mem + s + 1, n);
    for (int k = 0; k < ndlgs; k++) {
        uint32_t d = dlgs[k].w;
        int ef = (int16_t)RD16(d + D_EDITFIELD) + 1;
        if (ef > 0 && item_handle(d, ef) == h) {
            edit_attach(d, ef);
            edit_select(d, 0, n);
        }
    }
    redraw_item_handle(h);
}

void t_GetIText(uint32_t op) {
    (void)op;
    uint32_t s = pop_l(), h = pop_l();
    int n = h ? (int)mm_handle_size(h) : 0;
    if (n > 255) n = 255;
    WR8(s, n);
    if (n) memcpy(mem + s + 1, mem + deref(h), n);
}

void t_SelIText(uint32_t op) {
    (void)op;
    int16_t end = pop_w(), start = pop_w(), i = pop_w();
    uint32_t d = pop_l();
    if (!dialog_is(d) || i < 1 || i > item_count(d)) return;
    set_edit_field(d, i, 0);
    int n = (int)mm_handle_size(item_handle(d, i));
    edit_select(d, start < 0 ? 0 : start > n ? n : start, end < 0 ? 0 : end > n ? n : end);
    draw_item(d, i);
}

void t_ModalDialog(uint32_t op) {
    (void)op;
    uint32_t item = pop_l(), filter = pop_l(), d = wm_front();
    if (!dialog_is(d)) rt_fatal("ModalDialog with no front dialog");
    uint32_t outer = set_modal_now(d);
    wait_for_item(d, filter, item);
    set_modal_now(outer);
}

void t_UpdtDialog(uint32_t op) {
    (void)op;
    uint32_t region = pop_l(), d = pop_l(), clip = RD32(d + PORT_CLIP);
    HRgn before, update, both;
    hr_init(&before);
    hr_init(&update);
    hr_init(&both);
    hr_from_mac(&before, clip);
    hr_from_mac(&update, region);
    hr_op(&both, &before, &update, HR_SECT);
    hr_to_mac(&both, clip);
    dialog_draw(d);
    hr_to_mac(&before, clip);
    hr_free(&before);
    hr_free(&update);
    hr_free(&both);
}

int16_t dialog_set_default_item(uint32_t d, int16_t item) {
    if (!dialog_is(d)) return paramErr;
    WR16(d + D_DEFITEM, (uint16_t)item);
    return noErr;
}

int16_t dialog_set_cancel_item(uint32_t d, int16_t item) {
    if (!dialog_is(d)) return paramErr;
    dinfo(d)->cancel_item = item;
    return noErr;
}

int dialog_standard_filter(uint32_t d, uint32_t ev, uint32_t item_ptr) {
    int what = (int16_t)RD16(ev);
    if (!dialog_is(d) || (what != evKeyDown && what != evAutoKey)) return 0;
    int item = standard_key_item(d, RD32(ev + 2), (uint16_t)RD16(ev + 14));
    if (!item) return 0;
    flash_button(d, item);
    WR16(item_ptr, (uint16_t)item);
    return 1;
}

enum { selSetDialogDefaultItem = 0x0304, selSetDialogCancelItem = 0x0305, selStdFilterProc = 0x0603 };

void t_DialogDispatch(uint32_t op) {
    (void)op;
    int selector = D(0) & 0xFFFF;
    if (selector == selStdFilterProc) {
        uint32_t item_ptr = pop_l(), ev = pop_l();
        ret_bool(dialog_standard_filter(pop_l(), ev, item_ptr));
    } else if (selector == selSetDialogDefaultItem || selector == selSetDialogCancelItem) {
        int16_t item = pop_w();
        uint32_t d = pop_l();
        ret_w((uint16_t)(selector == selSetDialogDefaultItem ? dialog_set_default_item(d, item)
                                                             : dialog_set_cancel_item(d, item)));
    } else {
        for (int words = selector >> 8; words > 0; words--) pop_w();
        ret_w((uint16_t)paramErr);
    }
}

void t_DrawDialog(uint32_t op) { (void)op; dialog_draw(pop_l()); }

static int be16(const uint8_t *p) { return (p[0] << 8) | p[1]; }

static void alert_append(char *out, int *len, int max, const char *s) {
    if (*len && *len < max - 1) out[(*len)++] = '\n';
    for (; *s && *len < max - 1; s++) out[(*len)++] = *s;
    out[*len] = 0;
}

static int alert_read_ditl(int16_t id, char *text, int textmax, char labels[3][64],
                           int button_items[3], int *nbuttons) {
    uint32_t len;
    const uint8_t *d = rsrc_raw(FOURCC('D', 'I', 'T', 'L'), id, &len);
    int n = (int)(text ? (int)strlen(text) : 0);
    *nbuttons = 0;
    if (!d || len < 2) return 0;
    int count = (int16_t)be16(d) + 1;
    uint32_t off = 2;
    for (int i = 1; i <= count && off + 14 <= len; i++) {
        const uint8_t *q = d + off;
        int type = q[12] & 0x7F, tlen = q[13];
        if (off + 14 + (uint32_t)tlen > len) break;
        if (type == statText) {
            char raw[1024], sub[1024];
            int l = tlen < (int)sizeof raw - 1 ? tlen : (int)sizeof raw - 1;
            memcpy(raw, q + 14, (size_t)l);
            raw[l] = 0;
            param_subst(raw, sub, sizeof sub);
            if (sub[0]) alert_append(text, &n, textmax, sub);
        } else if ((type == btnCtrl || type == chkCtrl || type == radCtrl) && *nbuttons < 3) {
            int l = tlen < 63 ? tlen : 63;
            memcpy(labels[*nbuttons], q + 14, (size_t)l);
            labels[*nbuttons][l] = 0;
            button_items[*nbuttons] = i;
            (*nbuttons)++;
        } else if (type == resCtrl && *nbuttons < 3 && tlen >= 2) {
            int16_t cid = (int16_t)be16(q + 14);
            uint32_t clen;
            const uint8_t *cd = rsrc_raw(FOURCC('C', 'N', 'T', 'L'), cid, &clen);
            if (cd && clen > 23) {
                int l = cd[22];
                if (l > 63) l = 63;
                if ((uint32_t)l + 23 > clen) l = (int)clen - 23;
                memcpy(labels[*nbuttons], cd + 23, (size_t)l);
                labels[*nbuttons][l] = 0;
                button_items[*nbuttons] = i;
                (*nbuttons)++;
            }
        }
        off += 14 + (uint32_t)tlen + (uint32_t)(tlen & 1);
    }
    return 1;
}

static void alert_common(int type) {
    uint32_t filter = pop_l();
    int16_t id = pop_w();
    (void)filter;
    uint32_t len;
    const uint8_t *alt = rsrc_raw(FOURCC('A', 'L', 'R', 'T'), id, &len);
    if (!alt || len < 12) {
        if (rt_trace_traps) rt_log("Alert %d missing ALRT resource", id);
        ret_w((uint16_t)-1);
        return;
    }
    int16_t ditl_id = (int16_t)be16(alt + 8);
    uint16_t stages = (uint16_t)be16(alt + 10);
    int stage = (int16_t)RD16(LM_ACount);
    if (stage < 0) stage = 0;
    if (stage > 3) stage = 3;
    int nib = (stages >> (4 * stage)) & 0xF;
    if (nib == 0) nib = 4;
    stage++;
    if (stage > 3) stage = 3;
    WR16(LM_ACount, (uint16_t)stage);
    if (nib & 3) plat_beep();
    if (!(nib & 4)) {
        ret_w((uint16_t)-1);
        return;
    }
    int def = 1 + ((nib & 8) >> 3);
    char text[2048] = "";
    char labels[3][64] = {{0}};
    int button_items[3] = {0};
    int nbuttons = 0;
    if (!alert_read_ditl(ditl_id, text, (int)sizeof text, labels, button_items, &nbuttons)) {
        if (rt_trace_traps) rt_log("Alert %d missing DITL resource %d", id, ditl_id);
        ret_w((uint16_t)-1);
        return;
    }
    if (nbuttons && def > nbuttons) def = nbuttons;
    int hit_button;
    if (plat_headless) {
        hit_button = nbuttons ? def : 1;
    } else {
        char title[256];
        pstr_to_c(LM_CurApName, title, sizeof title);
        if (!title[0]) snprintf(title, sizeof title, "%s", rt_game.name ? rt_game.name : "Alert");
        const char *bp[3] = {labels[0], labels[1], labels[2]};
        hit_button = plat_alert(type, title, text, bp, nbuttons, def);
        if (hit_button < 1 || (nbuttons && hit_button > nbuttons)) hit_button = def;
    }
    int item = (nbuttons && hit_button >= 1 && hit_button <= nbuttons)
                   ? button_items[hit_button - 1] : hit_button;
    if (rt_trace_traps)
        rt_log("Alert %d (%s)%s -> item %d \"%s\"", id,
               type == 0 ? "stop" : type == 1 ? "note" : type == 2 ? "caution" : "alert",
               plat_headless ? " [headless]" : "", item, text);
    ret_w((uint16_t)item);
}

void t_Alert(uint32_t op) { (void)op; alert_common(3); }
void t_StopAlert(uint32_t op) { (void)op; alert_common(0); }
void t_NoteAlert(uint32_t op) { (void)op; alert_common(1); }
void t_CautionAlert(uint32_t op) { (void)op; alert_common(2); }
void t_CouldAlert(uint32_t op) { (void)op; pop_w(); }
void t_FreeAlert(uint32_t op) { (void)op; pop_w(); }
void t_CouldDialog(uint32_t op) { (void)op; pop_w(); }
void t_FreeDialog(uint32_t op) { (void)op; pop_w(); }
void t_ErrorSound(uint32_t op) { (void)op; pop_l(); }
void t_IsDialogEvent(uint32_t op) {
    (void)op;
    uint32_t ev = pop_l();
    int what = (int16_t)RD16(ev);
    uint32_t w = 0;
    if (what == evUpdate || what == evActivate) w = RD32(ev + 2);
    else if (what == evMouseDown) wm_find(rd_pt(ev + 10), &w);
    else w = wm_front();
    if (rt_trace_traps) rt_log("IsDialogEvent what %d window %08X dialog %d", what, w, dialog_is(w));
    ret_bool(dialog_is(w));
}

void dialog_register(void) {
    TB(0xA97B, t_InitDialogs);
    TB(0xA97C, t_GetNewDialog);
    TB(0xA97D, t_NewDialog);
    TB(0xAA4B, t_NewCDialog);
    TB(0xA982, t_CloseDialog);
    TB(0xA983, t_DisposeDialog);
    TB(0xA98B, t_ParamText);
    TB(0xA98D, t_GetDItem);
    TB(0xA98E, t_SetDItem);
    TB(0xA827, t_HideDialogItem);
    TB(0xA828, t_ShowDialogItem);
    TB(0xA98F, t_SetIText);
    TB(0xA990, t_GetIText);
    TB(0xA97E, t_SelIText);
    TB(0xA991, t_ModalDialog);
    TB(0xA981, t_DrawDialog);
    TB(0xA978, t_UpdtDialog);
    TB(0xAA68, t_DialogDispatch);
    TB(0xA97F, t_IsDialogEvent);
    TB(0xA980, t_DialogSelect);
    TB(0xA985, t_Alert);
    TB(0xA986, t_StopAlert);
    TB(0xA987, t_NoteAlert);
    TB(0xA988, t_CautionAlert);
    TB(0xA989, t_CouldAlert);
    TB(0xA98A, t_FreeAlert);
    TB(0xA98C, t_ErrorSound);
    TB(0xA979, t_CouldDialog);
    TB(0xA97A, t_FreeDialog);
}

int16_t dialog_find_item(uint32_t d, Point local) { return (int16_t)find_item(d, local); }
