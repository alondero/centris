#include "wm.h"

#define TE_DEST 0
#define TE_VIEW 8
#define TE_SELRECT 16
#define TE_LINEH 24
#define TE_ASCENT 26
#define TE_SELPOINT 28
#define TE_SELSTART 32
#define TE_SELEND 34
#define TE_ACTIVE 36
#define TE_WORDBREAK 38
#define TE_CLIKLOOP 42
#define TE_CLICKTIME 46
#define TE_CARETSTATE 56
#define TE_JUST 58
#define TE_DISPATCH 66
#define TE_LENGTH 60
#define TE_HTEXT 62
#define TE_CRONLY 72
#define TE_TXFONT 74
#define TE_TXFACE 76
#define TE_TXMODE 78
#define TE_TXSIZE 80
#define TE_INPORT 82
#define TE_NLINES 94
#define TE_LINESTARTS 96
#define TE_RESERVE_LINES 1024
#define CARET_WIDTH 1

#define LM_TEScrpLength 0xAB0
#define LM_TEScrpHandle 0xAB4

enum { teFlushRight = -1, teCenter = 1 };

static uint32_t tp(uint32_t h) { return deref(h); }
static int g16(uint32_t h, int off) { return (int16_t)RD16(tp(h) + off); }
static void s16(uint32_t h, int off, int v) { WR16(tp(h) + off, (uint16_t)v); }
static int te_len(uint32_t h) { return (int)RD16(tp(h) + TE_LENGTH); }
static uint32_t te_text(uint32_t h) { return deref(RD32(tp(h) + TE_HTEXT)); }
static int line_start(uint32_t h, int k) { return (int)RD16(tp(h) + TE_LINESTARTS + 2 * k); }

static int width_of(uint32_t h, uint32_t text, int n) {
    if (n <= 0) return 0;
    return text_width(g16(h, TE_TXFONT), g16(h, TE_TXSIZE), RD8(tp(h) + TE_TXFACE), mem + text, n);
}

static void ensure_line_capacity(uint32_t h, int nlines) {
    uint32_t need = TE_LINESTARTS + 2 * (nlines + 1);
    if (mm_handle_size(h) < need) mm_set_handle_size(h, need + 2 * TE_RESERVE_LINES);
}

static void calc_text(uint32_t h) {
    int len = (int)mm_handle_size(RD32(tp(h) + TE_HTEXT));
    s16(h, TE_LENGTH, len);
    int cronly = g16(h, TE_CRONLY) < 0;
    Rect dest = rd_rect(tp(h) + TE_DEST);
    int maxw = dest.right - dest.left;
    int n = 0, i = 0;
    while (i < len) {
        ensure_line_capacity(h, n + 1);
        WR16(tp(h) + TE_LINESTARTS + 2 * n, (uint16_t)i);
        n++;
        uint32_t t = te_text(h);
        int j = i, last_space = -1;
        while (j < len && RD8(t + j) != '\r') {
            if (!cronly && j > i && width_of(h, t + i, j - i + 1) > maxw) break;
            if (RD8(t + j) == ' ') last_space = j;
            j++;
        }
        if (j < len && RD8(t + j) == '\r') i = j + 1;
        else if (j < len) i = last_space > i ? last_space + 1 : j;
        else i = j;
    }
    if (!n) {
        ensure_line_capacity(h, 1);
        WR16(tp(h) + TE_LINESTARTS, 0);
        n = 1;
    }
    ensure_line_capacity(h, n);
    WR16(tp(h) + TE_LINESTARTS + 2 * n, (uint16_t)len);
    s16(h, TE_NLINES, n);
}

static int line_of(uint32_t h, int pos) {
    int n = g16(h, TE_NLINES);
    for (int k = 0; k < n; k++)
        if (pos < line_start(h, k + 1)) return k;
    return n > 0 ? n - 1 : 0;
}

static int line_left(uint32_t h, int k) {
    Rect dest = rd_rect(tp(h) + TE_DEST);
    int just = g16(h, TE_JUST);
    if ((just != teCenter && just != teFlushRight) || k >= g16(h, TE_NLINES)) return dest.left;
    int a = line_start(h, k), b = line_start(h, k + 1);
    uint32_t t = te_text(h);
    if (b > a && RD8(t + b - 1) == '\r') b--;
    int slack = dest.right - dest.left - width_of(h, t + a, b - a);
    return dest.left + (just == teCenter ? slack / 2 : slack);
}

static void prep_ctx(uint32_t h, DrawCtx *c, const Rect *update) {
    uint32_t port = RD32(tp(h) + TE_INPORT);
    ctx_from_port(c, port);
    Rect view = rd_rect(tp(h) + TE_VIEW);
    hr_sect_rect(&c->clip, update ? rect_sect(view, *update) : view);
}

static void draw_line(uint32_t h, DrawCtx *c, int k) {
    uint32_t port = RD32(tp(h) + TE_INPORT);
    Rect dest = rd_rect(tp(h) + TE_DEST), view = rd_rect(tp(h) + TE_VIEW);
    int lh = g16(h, TE_LINEH), asc = g16(h, TE_ASCENT);
    int top = dest.top + k * lh;
    Rect lr = mkrect(top, view.left < dest.left ? view.left : dest.left, top + lh,
                     view.right > dest.right ? view.right : dest.right);
    Pat bk = port_bk_pat(port);
    ctx_fill_rect(c, lr, &bk, 8);
    pat_free(&bk);
    int n = g16(h, TE_NLINES);
    if (k >= n) return;
    int a = line_start(h, k), b = line_start(h, k + 1);
    uint32_t t = te_text(h);
    int e = b;
    if (e > a && RD8(t + e - 1) == '\r') e--;
    int font = g16(h, TE_TXFONT), size = g16(h, TE_TXSIZE), face = RD8(tp(h) + TE_TXFACE);
    int mode = g16(h, TE_TXMODE);
    if (e > a) {
        uint8_t buf[1024];
        int len = e - a < (int)sizeof buf ? e - a : (int)sizeof buf;
        memcpy(buf, mem + t + a, len);
        ctx_draw_text(c, line_left(h, k), top + asc, buf, len, font, size, face, mode);
    }
    int ss = g16(h, TE_SELSTART), se = g16(h, TE_SELEND);
    if (g16(h, TE_ACTIVE) && ss < se && se > a && ss < b) {
        int left = line_left(h, k);
        int x0 = left + width_of(h, t + a, (ss > a ? ss : a) - a);
        int x1 = left + width_of(h, t + a, (se < e ? se : e) - a);
        if (se >= b) x1 = lr.right;
        ctx_invert_rect(c, mkrect(top, x0, top + lh, x1));
    }
}

static void draw_lines(uint32_t h, int from, int to, const Rect *update) {
    if (dialog_draw_te(h)) return;
    DrawCtx c;
    prep_ctx(h, &c, update);
    for (int k = from; k <= to; k++) draw_line(h, &c, k);
    ctx_free(&c);
}

static int visible_lines(uint32_t h) {
    Rect dest = rd_rect(tp(h) + TE_DEST), view = rd_rect(tp(h) + TE_VIEW);
    int lh = g16(h, TE_LINEH);
    if (lh <= 0) return 0;
    return (view.bottom - dest.top + lh - 1) / lh;
}

static void te_redraw_all(uint32_t h, const Rect *update) {
    int last = visible_lines(h);
    if (last < g16(h, TE_NLINES)) last = g16(h, TE_NLINES);
    draw_lines(h, 0, last, update);
}

static void replace_range(uint32_t h, int a, int b, const uint8_t *ins, int n) {
    uint32_t th = RD32(tp(h) + TE_HTEXT);
    int len = (int)mm_handle_size(th);
    if (a < 0) a = 0;
    if (b > len) b = len;
    if (a > b) a = b;
    int nlen = len - (b - a) + n;
    int old_lines = g16(h, TE_NLINES);
    uint16_t old_starts[TE_RESERVE_LINES + 2];
    int keep = old_lines + 1 < TE_RESERVE_LINES ? old_lines + 1 : TE_RESERVE_LINES;
    for (int k = 0; k < keep; k++) old_starts[k] = (uint16_t)line_start(h, k);
    uint8_t *tmp = (uint8_t *)malloc(len + n + 1);
    memcpy(tmp, mem + deref(th), len);
    memmove(tmp + a + n, tmp + b, len - b);
    if (n) memcpy(tmp + a, ins, n);
    mm_set_handle_size(th, nlen);
    memcpy(mem + deref(th), tmp, nlen);
    free(tmp);
    calc_text(h);
    s16(h, TE_SELSTART, a + n);
    s16(h, TE_SELEND, a + n);
    int first = line_of(h, a > 0 ? a - 1 : 0);
    int nl = g16(h, TE_NLINES), delta = n - (b - a);
    int last = first;
    if (nl != old_lines) {
        last = nl > old_lines ? nl : old_lines;
    } else {
        for (int k = first + 1; k < nl && k < keep - 1; k++) {
            int os = old_starts[k] + (old_starts[k] >= b ? delta : 0);
            int oe = old_starts[k + 1] + (old_starts[k + 1] >= b ? delta : 0);
            if (line_start(h, k) != os || line_start(h, k + 1) != oe || (os <= a + n && oe >= a)) last = k;
        }
    }
    draw_lines(h, first, last, NULL);
}

static void sel_bounds(uint32_t h, int *a, int *b) {
    int s = g16(h, TE_SELSTART), e = g16(h, TE_SELEND), len = te_len(h);
    if (s > e) { int t = s; s = e; e = t; }
    if (s < 0) s = 0;
    if (e > len) e = len;
    *a = s;
    *b = e;
}

static int pos_from_point(uint32_t h, Point p) {
    Rect dest = rd_rect(tp(h) + TE_DEST);
    int lh = g16(h, TE_LINEH), n = g16(h, TE_NLINES);
    if (n == 0) return 0;
    int k = lh > 0 ? (p.v - dest.top) / lh : 0;
    if (k < 0) return 0;
    if (k >= n) return te_len(h);
    int a = line_start(h, k), b = line_start(h, k + 1);
    uint32_t t = te_text(h);
    if (b > a && RD8(t + b - 1) == '\r') b--;
    int left = line_left(h, k);
    for (int i = a; i < b; i++) {
        int x0 = left + width_of(h, t + a, i - a), x1 = left + width_of(h, t + a, i + 1 - a);
        if (p.h < (x0 + x1) / 2) return i;
    }
    return b;
}

void t_TEInit(uint32_t op) {
    (void)op;
    if (!RD32(LM_TEScrpHandle)) WR32(LM_TEScrpHandle, mm_new_handle(0));
    WR16(LM_TEScrpLength, 0);
}

static uint32_t new_record(uint32_t port, Rect dest, Rect view, uint32_t text) {
    uint32_t h = mm_new_handle(TE_LINESTARTS + 2 * TE_RESERVE_LINES);
    memset(mem + tp(h), 0, TE_LINESTARTS + 2 * TE_RESERVE_LINES);
    uint32_t p = tp(h);
    wr_rect(p + TE_DEST, dest);
    wr_rect(p + TE_VIEW, view);
    int font = (int16_t)RD16(port + PORT_TXFONT), size = (int16_t)RD16(port + PORT_TXSIZE);
    int face = RD8(port + PORT_TXFACE);
    int asc, desc, wid, lead;
    font_info(font, size, face, &asc, &desc, &wid, &lead);
    WR16(p + TE_LINEH, (uint16_t)(asc + desc + lead));
    WR16(p + TE_ASCENT, (uint16_t)asc);
    WR16(p + TE_TXFONT, (uint16_t)font);
    WR8(p + TE_TXFACE, face);
    WR16(p + TE_TXMODE, RD16(port + PORT_TXMODE));
    WR16(p + TE_TXSIZE, (uint16_t)size);
    WR32(p + TE_INPORT, port);
    WR32(p + TE_HTEXT, text);
    return h;
}

void t_TENew(uint32_t op) {
    (void)op;
    Rect view = rd_rect(pop_l()), dest = rd_rect(pop_l());
    ret_l(new_record(qd_port(), dest, view, mm_new_handle(0)));
}

uint32_t te_new_shared(uint32_t port, Rect box, uint32_t text) {
    uint32_t h = new_record(port, box, box, text);
    s16(h, TE_ACTIVE, 1);
    calc_text(h);
    return h;
}

void te_share(uint32_t h, Rect box, uint32_t text) {
    wr_rect(tp(h) + TE_DEST, box);
    wr_rect(tp(h) + TE_VIEW, box);
    WR32(tp(h) + TE_HTEXT, text);
    calc_text(h);
}

void te_set_selection(uint32_t h, int start, int end) {
    s16(h, TE_SELSTART, start);
    s16(h, TE_SELEND, end);
}

void te_selection(uint32_t h, int *start, int *end) { sel_bounds(h, start, end); }

static uint32_t clicked_te;

static void show_text_field(uint32_t h) {
    uint32_t port = RD32(tp(h) + TE_INPORT);
    Point o = port_origin(port);
    Rect field = rect_offset(rect_sect(rd_rect(tp(h) + TE_VIEW), rd_rect(port + PORT_RECT)), -o.h, -o.v);
    clicked_te = h;
    plat_text_field(port, &field);
}

static void hide_text_field(uint32_t h) {
    if (h != clicked_te) return;
    clicked_te = 0;
    plat_text_field(0, NULL);
}

void t_TEDispose(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    hide_text_field(h);
    if (RD32(tp(h) + TE_DISPATCH)) mm_dispose_handle(RD32(tp(h) + TE_DISPATCH));
    mm_dispose_handle(RD32(tp(h) + TE_HTEXT));
    mm_dispose_handle(h);
}

void t_TECalText(uint32_t op) { (void)op; calc_text(pop_l()); }

void t_TESetSelect(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    int32_t e = (int32_t)pop_l(), s = (int32_t)pop_l();
    int len = te_len(h);
    if (s < 0) s = 0;
    if (e < 0) e = 0;
    if (s > len) s = len;
    if (e > len) e = len;
    int ps, pe;
    sel_bounds(h, &ps, &pe);
    s16(h, TE_SELSTART, s);
    s16(h, TE_SELEND, e);
    if (g16(h, TE_ACTIVE) && (ps != pe || s != e)) te_redraw_all(h, NULL);
    else dialog_draw_te(h);
}

void t_TEUpdate(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    Rect r = rd_rect(pop_l());
    te_redraw_all(h, &r);
}

static void scroll_text(uint32_t h, int dh, int dv) {
    if (!dh && !dv) return;
    uint32_t p = tp(h);
    wr_rect(p + TE_DEST, rect_offset(rd_rect(p + TE_DEST), dh, dv));
    te_redraw_all(h, NULL);
}

void t_TEScroll(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    int16_t dv = pop_w(), dh = pop_w();
    if (!dh && !dv) return;
    scroll_text(h, dh, dv);
}

static int clamp_scroll(int d, int text_start, int text_end, int view_start, int view_end) {
    if (d < 0) {
        int most = view_end - text_end;
        return most > 0 ? 0 : d < most ? most : d;
    }
    int most = view_start - text_start;
    return most < 0 ? 0 : d > most ? most : d;
}

void t_TEPinScroll(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    int16_t dv = pop_w(), dh = pop_w();
    Rect dest = rd_rect(tp(h) + TE_DEST), view = rd_rect(tp(h) + TE_VIEW);
    int bottom = dest.top + g16(h, TE_NLINES) * g16(h, TE_LINEH);
    scroll_text(h, clamp_scroll(dh, dest.left, dest.right, view.left, view.right),
                clamp_scroll(dv, dest.top, bottom, view.top, view.bottom));
}

static int auto_scrolls(uint32_t h) {
    uint32_t state = RD32(tp(h) + TE_DISPATCH);
    return state && RD16(deref(state));
}

static int scroll_into(int start, int end, int view_start, int view_end) {
    return start < view_start ? view_start - start : end > view_end ? view_end - end : 0;
}

static void show_selection(uint32_t h) {
    if (!auto_scrolls(h)) return;
    Rect dest = rd_rect(tp(h) + TE_DEST), view = rd_rect(tp(h) + TE_VIEW);
    int first, last;
    sel_bounds(h, &first, &last);
    int lh = g16(h, TE_LINEH), k = line_of(h, first), a = line_start(h, k);
    int x = line_left(h, k) + width_of(h, te_text(h) + a, first - a), y = dest.top + k * lh;
    scroll_text(h, scroll_into(x, x + CARET_WIDTH, view.left, view.right),
                scroll_into(y, y + lh, view.top, view.bottom));
}

void t_TESelView(uint32_t op) { (void)op; show_selection(pop_l()); }

void t_TEAutoView(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    int on = pop_bool();
    if (!RD32(tp(h) + TE_DISPATCH)) {
        uint32_t state = mm_new_handle(2);
        WR32(tp(h) + TE_DISPATCH, state);
    }
    WR16(deref(RD32(tp(h) + TE_DISPATCH)), (uint16_t)on);
}

void t_TESetJust(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    s16(h, TE_JUST, pop_w());
}

void t_TEGetOffset(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    ret_w((uint16_t)pos_from_point(h, pt_from_l(pop_l())));
}

void t_TEKey(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    int ch = pop_char();
    int a, b;
    sel_bounds(h, &a, &b);
    if (ch == 0x08) {
        if (a == b && a > 0) a--;
        replace_range(h, a, b, NULL, 0);
    } else if (ch >= 0x1C && ch <= 0x1F) {
        int pos = ch == 0x1C ? (a == b && a > 0 ? a - 1 : a) : ch == 0x1D ? (a == b && b < te_len(h) ? b + 1 : b) : a;
        s16(h, TE_SELSTART, pos);
        s16(h, TE_SELEND, pos);
        if (a != b) te_redraw_all(h, NULL);
    } else {
        uint8_t c = (uint8_t)ch;
        replace_range(h, a, b, &c, 1);
    }
    show_selection(h);
}

void t_TEDelete(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    int a, b;
    sel_bounds(h, &a, &b);
    if (a != b) replace_range(h, a, b, NULL, 0);
}

static void copy_to_scrap(uint32_t h) {
    int a, b;
    sel_bounds(h, &a, &b);
    uint32_t sh = RD32(LM_TEScrpHandle);
    if (!sh) {
        sh = mm_new_handle(0);
        WR32(LM_TEScrpHandle, sh);
    }
    mm_set_handle_size(sh, b - a);
    memcpy(mem + deref(sh), mem + te_text(h) + a, b - a);
    WR16(LM_TEScrpLength, (uint16_t)(b - a));
}

void t_TECopy(uint32_t op) {
    (void)op;
    copy_to_scrap(pop_l());
}

void t_TECut(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    copy_to_scrap(h);
    int a, b;
    sel_bounds(h, &a, &b);
    if (a != b) replace_range(h, a, b, NULL, 0);
}

void t_TEPaste(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    uint32_t sh = RD32(LM_TEScrpHandle);
    int n = sh ? (int16_t)RD16(LM_TEScrpLength) : 0;
    int a, b;
    sel_bounds(h, &a, &b);
    uint8_t *buf = (uint8_t *)malloc(n + 1);
    if (n > 0) memcpy(buf, mem + deref(sh), n);
    replace_range(h, a, b, buf, n > 0 ? n : 0);
    free(buf);
    show_selection(h);
}

void t_TEActivate(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    s16(h, TE_ACTIVE, 1);
    if (g16(h, TE_SELSTART) != g16(h, TE_SELEND)) te_redraw_all(h, NULL);
}

void t_TEDeactivate(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    int was = g16(h, TE_ACTIVE);
    hide_text_field(h);
    s16(h, TE_ACTIVE, 0);
    if (was && g16(h, TE_SELSTART) != g16(h, TE_SELEND)) te_redraw_all(h, NULL);
}

void t_TEIdle(uint32_t op) { (void)op; pop_l(); }

static void scroll_towards_mouse(uint32_t h, Point p) {
    if (!auto_scrolls(h)) return;
    Rect view = rd_rect(tp(h) + TE_VIEW), dest = rd_rect(tp(h) + TE_DEST);
    int lh = g16(h, TE_LINEH), dv = p.v < view.top ? lh : p.v > view.bottom ? -lh : 0;
    int bottom = dest.top + g16(h, TE_NLINES) * lh;
    scroll_text(h, 0, clamp_scroll(dv, dest.top, bottom, view.top, view.bottom));
}

void t_TEClick(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    int extend = pop_bool();
    Point p = pt_from_l(pop_l());
    uint32_t port = RD32(tp(h) + TE_INPORT);
    int anchor = extend ? g16(h, TE_SELSTART) : pos_from_point(h, p);
    int cur = pos_from_point(h, p);
    for (;;) {
        int s = anchor < cur ? anchor : cur, e = anchor < cur ? cur : anchor;
        if (s != g16(h, TE_SELSTART) || e != g16(h, TE_SELEND)) {
            s16(h, TE_SELSTART, s);
            s16(h, TE_SELEND, e);
            te_redraw_all(h, NULL);
        }
        if (!plat_button()) break;
        scroll_towards_mouse(h, wm_to_local(port, plat_mouse()));
        wm_track_pump();
        cur = pos_from_point(h, wm_to_local(port, plat_mouse()));
    }
    show_text_field(h);
}

void t_TESetText(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    int32_t len = (int32_t)pop_l();
    uint32_t text = pop_l();
    uint32_t th = RD32(tp(h) + TE_HTEXT);
    mm_set_handle_size(th, len);
    memcpy(mem + deref(th), mem + text, len);
    calc_text(h);
    s16(h, TE_SELSTART, len);
    s16(h, TE_SELEND, len);
}

void t_TEGetText(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    ret_l(RD32(tp(h) + TE_HTEXT));
}

static void insert_before_selection(uint32_t h, uint32_t text, int32_t len) {
    int a, b;
    sel_bounds(h, &a, &b);
    uint8_t *buf = (uint8_t *)malloc(len + 1);
    memcpy(buf, mem + text, len);
    replace_range(h, a, a, buf, len);
    free(buf);
}

void t_TEInsert(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    int32_t len = (int32_t)pop_l();
    uint32_t text = pop_l();
    insert_before_selection(h, text, len);
}

void t_TEStyleInsert(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    pop_l();
    int32_t len = (int32_t)pop_l();
    uint32_t text = pop_l();
    if (len > 0 && text) insert_before_selection(h, text, len);
}

enum { doFont = 1, doFace = 2, doSize = 4 };

static void replace_style(uint32_t h, int mode, uint32_t old, uint32_t style) {
    uint32_t p = tp(h);
    if ((mode & doFont && RD16(old) != RD16(p + TE_TXFONT)) || (mode & doFace && RD8(old + 2) != RD8(p + TE_TXFACE)) ||
        (mode & doSize && RD16(old + 4) != RD16(p + TE_TXSIZE))) return;
    if (mode & doFont) WR16(p + TE_TXFONT, RD16(style));
    if (mode & doFace) WR8(p + TE_TXFACE, RD8(style + 2));
    if (mode & doSize) WR16(p + TE_TXSIZE, RD16(style + 4));
    calc_text(h);
}

void t_TEDispatch(uint32_t op) {
    (void)op;
    uint16_t sel = pop_uw();
    switch (sel) {
    case 0: t_TEPaste(op); break;
    case 2: {
        uint32_t h = pop_l();
        pop_bool();
        uint32_t style = pop_l(), old = pop_l();
        replace_style(h, pop_w(), old, style);
        break;
    }
    case 1: {
        uint32_t h = pop_l();
        pop_bool();
        uint32_t style = pop_l();
        int mode = (int16_t)pop_w();
        if (style) {
            if (mode & 1) s16(h, TE_TXFONT, (int16_t)RD16(style));
            if (mode & 2) WR8(tp(h) + TE_TXFACE, RD8(style + 2));
            if (mode & 4) s16(h, TE_TXSIZE, (int16_t)RD16(style + 4));
        }
        calc_text(h);
        break;
    }
    case 3: { /* TEGetStyle */
        uint32_t h = pop_l();
        uint32_t ascentp = pop_l(), linehp = pop_l(), stylep = pop_l();
        pop_w();
        if (stylep) {
            WR16(stylep, RD16(tp(h) + TE_TXFONT));
            WR8(stylep + 2, RD8(tp(h) + TE_TXFACE));
            WR8(stylep + 3, 0);
            WR16(stylep + 4, RD16(tp(h) + TE_TXSIZE));
            WR16(stylep + 6, 0);
            WR16(stylep + 8, 0);
            WR16(stylep + 10, 0);
        }
        if (linehp) WR16(linehp, RD16(tp(h) + TE_LINEH));
        if (ascentp) WR16(ascentp, RD16(tp(h) + TE_ASCENT));
        break;
    }
    case 4:
        pop_l();
        ret_l(0);
        break;
    case 5: /* TESetStyleHandle */
        pop_l();
        pop_l();
        break;
    case 6: { /* TEGetStyleScrapHandle */
        pop_l();
        uint32_t scrap = mm_new_handle(2);
        WR16(deref(scrap), 0);
        ret_l(scrap);
        break;
    }
    case 7: t_TEStyleInsert(op); break;
    case 8: { /* TEGetPoint */
        uint32_t h = pop_l();
        int pos = (int16_t)pop_w();
        Rect dest = rd_rect(tp(h) + TE_DEST);
        int line = line_of(h, pos), a = line_start(h, line);
        int x = line_left(h, line) + width_of(h, te_text(h) + a, pos - a);
        int y = dest.top + line * g16(h, TE_LINEH) + g16(h, TE_ASCENT);
        ret_l(((uint32_t)(uint16_t)y << 16) | (uint16_t)x);
        break;
    }
    case 9: { /* TEGetHeight */
        uint32_t h = pop_l();
        int32_t start = (int32_t)pop_l(), end = (int32_t)pop_l();
        int n = g16(h, TE_NLINES), lh = g16(h, TE_LINEH);
        if (lh <= 0) lh = 1;
        if (start < 0) start = 0;
        if (end > n) end = n;
        if (end < start) end = start;
        ret_l((uint32_t)((end - start) * lh));
        break;
    }
    case 10: { /* TEContinuousStyle */
        uint32_t h = pop_l();
        uint32_t stylep = pop_l(), modep = pop_l();
        (void)modep;
        if (stylep) {
            WR16(stylep, RD16(tp(h) + TE_TXFONT));
            WR8(stylep + 2, RD8(tp(h) + TE_TXFACE));
            WR8(stylep + 3, 0);
            WR16(stylep + 4, RD16(tp(h) + TE_TXSIZE));
            WR16(stylep + 6, 0);
            WR16(stylep + 8, 0);
            WR16(stylep + 10, 0);
        }
        ret_bool(1);
        break;
    }
    case 11:
        pop_l();
        pop_bool();
        pop_l();
        pop_l();
        pop_l();
        break;
    case 13: /* TENumStyles */
        pop_l();
        pop_l();
        pop_l();
        ret_l(1);
        break;
    case 12: {
        pop_l();
        uint32_t address = pop_l();
        pop_w();
        rt_warn_once("TECustomHook", "TECustomHook: the hook will not be called");
        WR32(address, 0);
        break;
    }
    case 14:
        pop_l();
        pop_w();
        pop_w();
        ret_w(0);
        break;
    default:
        rt_fatal("TEDispatch selector %u: the size of its arguments is not known", sel);
    }
}

void te_text_box(uint32_t port, uint32_t text, int len, Rect box, int just) {
    if (!port || !text || len <= 0) return;
    DrawCtx c;
    ctx_from_port(&c, port);
    hr_sect_rect(&c.clip, box);
    Pat bk = port_bk_pat(port);
    ctx_fill_rect(&c, box, &bk, 8);
    pat_free(&bk);
    int font = (int16_t)RD16(port + PORT_TXFONT), size = (int16_t)RD16(port + PORT_TXSIZE);
    int face = RD8(port + PORT_TXFACE);
    int asc, desc, wid, lead;
    font_info(font, size, face, &asc, &desc, &wid, &lead);
    int lh = asc + desc + lead;
    if (lh <= 0) lh = size + 2;
    int maxw = box.right - box.left;
    int y = box.top + asc;
    for (int i = 0; i < len && y - asc < box.bottom;) {
        int end, next;
        text_wrap_line(font, size, face, mem + text, i, len, maxw, &end, &next);
        int n = end - i;
        int x = box.left;
        if (just == 1 || just == -1) {
            int w = text_width(font, size, face, mem + text + i, n);
            x = just == 1 ? (box.left + box.right - w) / 2 : box.right - w;
        }
        if (n > 0) ctx_draw_text(&c, x, y, mem + text + i, n, font, size, face, RD16(port + PORT_TXMODE));
        i = next;
        y += lh;
    }
    ctx_free(&c);
}

void t_TETextBox(uint32_t op) {
    (void)op;
    int16_t just = pop_w();
    uint32_t boxp = pop_l();
    int32_t len = (int32_t)pop_l();
    uint32_t text = pop_l();
    if (!boxp) return;
    te_text_box(qd_port(), text, (int)len, rd_rect(boxp), just);
}

void te_register(void) {
    TB(0xA9CC, t_TEInit);
    TB(0xA9D2, t_TENew);
    TB(0xA9CD, t_TEDispose);
    TB(0xA9D0, t_TECalText);
    TB(0xA9D1, t_TESetSelect);
    TB(0xA9D3, t_TEUpdate);
    TB(0xA9DD, t_TEScroll);
    TB(0xA811, t_TESelView);
    TB(0xA812, t_TEPinScroll);
    TB(0xA813, t_TEAutoView);
    TB(0xA83C, t_TEGetOffset);
    TB(0xA9DF, t_TESetJust);
    TB(0xA9DC, t_TEKey);
    TB(0xA9D7, t_TEDelete);
    TB(0xA9D5, t_TECopy);
    TB(0xA9D6, t_TECut);
    TB(0xA9DB, t_TEPaste);
    TB(0xA9D8, t_TEActivate);
    TB(0xA9D9, t_TEDeactivate);
    TB(0xA9DA, t_TEIdle);
    TB(0xA9D4, t_TEClick);
    TB(0xA9CF, t_TESetText);
    TB(0xA9CB, t_TEGetText);
    TB(0xA9DE, t_TEInsert);
    TB(0xA83D, t_TEDispatch);
    TB(0xA9CE, t_TETextBox);
}
