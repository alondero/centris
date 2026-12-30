#include "wm.h"

#define L_RVIEW 0
#define L_PORT 8
#define L_INDENT 12
#define L_CELLSIZE 16
#define L_VISIBLE 20
#define L_VSCROLL 28
#define L_HSCROLL 32
#define L_SELFLAGS 36
#define L_ACTIVE 37
#define L_RESERVED 38
#define L_LISTFLAGS 39
#define L_CLIKTIME 40
#define L_CLIKLOC 44
#define L_MOUSELOC 48
#define L_LASTCLICK 56
#define L_REFCON 60
#define L_DEFPROC 64
#define L_USERH 68
#define L_DATABOUNDS 72
#define L_CELLS 80
#define L_MAXINDEX 84
#define L_CELLARRAY 86
#define CONTRL_VIS 16
#define CONTRL_VALUE 18
#define CONTRL_MIN 20
#define CONTRL_MAX 22

enum { LIST_DRAWS = 1, LIST_HAS_GROW = 2 };
enum { BAR_WIDTH = 16, GROW_BOX = 15 };
enum { inUpButton = 20, inDownButton = 21, inPageUp = 22, inThumb = 129 };
typedef enum { DOWN, ACROSS } Axis;

static uint32_t lp(uint32_t h) { return deref(h); }
static Rect bounds(uint32_t h) { return rd_rect(lp(h) + L_DATABOUNDS); }
static int nrows(uint32_t h) { Rect b = bounds(h); return b.bottom - b.top; }
static int ncols(uint32_t h) { Rect b = bounds(h); return b.right - b.left; }
static int ncells(uint32_t h) { return nrows(h) * ncols(h); }
static int cell_index(uint32_t h, Point c) {
    Rect b = bounds(h);
    if (c.v < b.top || c.v >= b.bottom || c.h < b.left || c.h >= b.right) return -1;
    return (c.v - b.top) * ncols(h) + (c.h - b.left);
}
static uint32_t off_raw(uint32_t h, int i) { return RD16(lp(h) + L_CELLARRAY + 2 * i); }
static uint32_t off_of(uint32_t h, int i) { return off_raw(h, i) & 0x7FFF; }
static void set_off(uint32_t h, int i, uint32_t v) { WR16(lp(h) + L_CELLARRAY + 2 * i, (uint16_t)v); }
static int selected(uint32_t h, int i) { return (off_raw(h, i) & 0x8000) != 0; }
static void set_selected(uint32_t h, int i, int on) {
    uint32_t v = off_raw(h, i);
    set_off(h, i, on ? v | 0x8000 : v & 0x7FFF);
}
static void resize_record(uint32_t h, int cells) { mm_set_handle_size(h, L_CELLARRAY + 2 * (cells + 1)); }

static int cell_h(uint32_t h) { return (int16_t)RD16(lp(h) + L_CELLSIZE); }
static int cell_w(uint32_t h) { return (int16_t)RD16(lp(h) + L_CELLSIZE + 2); }

static int draws(uint32_t h) { return RD8(lp(h) + L_RESERVED) & LIST_DRAWS; }
static uint32_t bar_of(uint32_t h, Axis axis) { return RD32(lp(h) + (axis == DOWN ? L_VSCROLL : L_HSCROLL)); }

static int whole_cells(uint32_t h, Axis axis) {
    Rect v = rd_rect(lp(h) + L_RVIEW);
    int size = axis == DOWN ? cell_h(h) : cell_w(h);
    return size > 0 ? (axis == DOWN ? v.bottom - v.top : v.right - v.left) / size : 0;
}

static Rect bar_rect(uint32_t h, Axis axis) {
    Rect v = rd_rect(lp(h) + L_RVIEW);
    int other_bar = bar_of(h, axis == DOWN ? ACROSS : DOWN) != 0;
    int room = !other_bar && RD8(lp(h) + L_RESERVED) & LIST_HAS_GROW ? GROW_BOX : 0;
    return axis == DOWN ? mkrect(v.top - 1, v.right, v.bottom + 1 - room, v.right + BAR_WIDTH)
                        : mkrect(v.bottom, v.left - 1, v.bottom + BAR_WIDTH, v.right + 1 - room);
}

static void set_bar(uint32_t h, Axis axis, int hidden_before, int cells) {
    uint32_t bar = bar_of(h, axis);
    if (!bar) return;
    int max = cells - whole_cells(h, axis);
    if (max < 0) max = 0;
    uint32_t c = deref(bar);
    WR16(c + CONTRL_MIN, 0);
    WR16(c + CONTRL_MAX, (uint16_t)max);
    WR16(c + CONTRL_VALUE, (uint16_t)(hidden_before > max ? max : hidden_before));
}

static void calc_visible(uint32_t h) {
    Rect v = rd_rect(lp(h) + L_RVIEW);
    Rect b = bounds(h);
    Rect vis = rd_rect(lp(h) + L_VISIBLE);
    int rows = cell_h(h) > 0 ? (v.bottom - v.top + cell_h(h) - 1) / cell_h(h) : 0;
    int cols = cell_w(h) > 0 ? (v.right - v.left + cell_w(h) - 1) / cell_w(h) : 0;
    int top = vis.top, left = vis.left;
    if (top < b.top) top = b.top;
    if (left < b.left) left = b.left;
    wr_rect(lp(h) + L_VISIBLE, mkrect(top, left, top + rows, left + cols));
    set_bar(h, DOWN, top - b.top, nrows(h));
    set_bar(h, ACROSS, left - b.left, ncols(h));
}

static Rect cell_rect(uint32_t h, Point c) {
    Rect v = rd_rect(lp(h) + L_RVIEW), vis = rd_rect(lp(h) + L_VISIBLE);
    int y = v.top + (c.v - vis.top) * cell_h(h), x = v.left + (c.h - vis.left) * cell_w(h);
    return mkrect(y, x, y + cell_h(h), x + cell_w(h));
}

static void draw_cell(uint32_t h, Point c) {
    int i = cell_index(h, c);
    if (i < 0 || !draws(h)) return;
    uint32_t port = RD32(lp(h) + L_PORT);
    Rect v = rd_rect(lp(h) + L_RVIEW);
    Rect r = cell_rect(h, c);
    Rect vis = rect_sect(r, v);
    if (rect_empty(vis)) return;
    DrawCtx d;
    ctx_from_port(&d, port);
    hr_sect_rect(&d.clip, vis);
    Pat bk = port_bk_pat(port);
    ctx_fill_rect(&d, r, &bk, 8);
    pat_free(&bk);
    uint32_t a = off_of(h, i), b = off_of(h, i + 1);
    uint32_t data = deref(RD32(lp(h) + L_CELLS));
    int font = (int16_t)RD16(port + PORT_TXFONT), size = (int16_t)RD16(port + PORT_TXSIZE);
    int face = RD8(port + PORT_TXFACE);
    Point ind = rd_pt(lp(h) + L_INDENT);
    if (b > a) ctx_draw_text(&d, r.left + ind.h, r.top + ind.v, mem + data + a, (int)(b - a), font, size, face, 1);
    if (selected(h, i) && RD8(lp(h) + L_ACTIVE)) ctx_invert_rect(&d, r);
    ctx_free(&d);
}

static void draw_all(uint32_t h) {
    if (!draws(h)) return;
    Rect vis = rd_rect(lp(h) + L_VISIBLE), b = bounds(h);
    uint32_t port = RD32(lp(h) + L_PORT);
    DrawCtx d;
    ctx_from_port(&d, port);
    Pat bk = port_bk_pat(port);
    ctx_fill_rect(&d, rd_rect(lp(h) + L_RVIEW), &bk, 8);
    pat_free(&bk);
    ctx_free(&d);
    for (int r = vis.top; r < vis.bottom && r < b.bottom; r++)
        for (int c = vis.left; c < vis.right && c < b.right; c++) draw_cell(h, (Point){(int16_t)r, (int16_t)c});
    for (Axis axis = DOWN; axis <= ACROSS; axis++)
        if (bar_of(h, axis)) ctl_redraw(bar_of(h, axis), 0);
}

static int clamp_first(int first, int start, int end, int whole) {
    if (first > end - whole) first = end - whole;
    return first < start ? start : first;
}

static void scroll_to(uint32_t h, Point first) {
    Rect b = bounds(h), vis = rd_rect(lp(h) + L_VISIBLE);
    int top = clamp_first(first.v, b.top, b.bottom, whole_cells(h, DOWN));
    int left = clamp_first(first.h, b.left, b.right, whole_cells(h, ACROSS));
    if (top == vis.top && left == vis.left) return;
    wr_rect(lp(h) + L_VISIBLE, rect_offset(vis, left - vis.left, top - vis.top));
    calc_visible(h);
    draw_all(h);
}

static void scroll_by(uint32_t h, int rows, int cols) {
    Rect vis = rd_rect(lp(h) + L_VISIBLE);
    scroll_to(h, (Point){(int16_t)(vis.top + rows), (int16_t)(vis.left + cols)});
}

static uint32_t cells_size(uint32_t h) { return mm_handle_size(RD32(lp(h) + L_CELLS)); }

static void replace_cell_data(uint32_t h, int i, const uint8_t *src, int n) {
    uint32_t ch = RD32(lp(h) + L_CELLS);
    uint32_t a = off_of(h, i), b = off_of(h, i + 1), total = cells_size(h);
    int delta = n - (int)(b - a);
    uint8_t *tmp = (uint8_t *)malloc(total + (n > 0 ? n : 0) + 1);
    memcpy(tmp, mem + deref(ch), total);
    memmove(tmp + a + n, tmp + b, total - b);
    if (n) memcpy(tmp + a, src, n);
    mm_set_handle_size(ch, total + delta);
    memcpy(mem + deref(ch), tmp, total + delta);
    free(tmp);
    int cells = ncells(h);
    for (int k = i + 1; k <= cells; k++) set_off(h, k, (off_raw(h, k) & 0x8000) | (off_of(h, k) + delta));
}

static void add_rows(uint32_t h, int count, int row) {
    Rect b = bounds(h);
    if (row < b.top) row = b.top;
    if (row > b.bottom) row = b.bottom;
    int cols = ncols(h), old = ncells(h);
    if (cols <= 0) return;
    resize_record(h, old + count * cols);
    int at = (row - b.top) * cols;
    uint32_t base = lp(h) + L_CELLARRAY;
    memmove(mem + base + 2 * (at + count * cols), mem + base + 2 * at, 2 * (old + 1 - at));
    uint32_t off = off_of(h, at + count * cols);
    for (int k = 0; k < count * cols; k++) set_off(h, at + k, off);
    b.bottom = (int16_t)(b.bottom + count);
    wr_rect(lp(h) + L_DATABOUNDS, b);
    WR16(lp(h) + L_MAXINDEX, (uint16_t)(2 * ncells(h)));
}

static void del_rows(uint32_t h, int count, int row) {
    Rect b = bounds(h);
    int cols = ncols(h);
    if (count == 0) {
        count = nrows(h);
        row = b.top;
    }
    if (row < b.top || row >= b.bottom || cols <= 0) return;
    if (row + count > b.bottom) count = b.bottom - row;
    int at = (row - b.top) * cols, n = count * cols, old = ncells(h);
    for (int k = 0; k < n; k++) replace_cell_data(h, at, NULL, 0), (void)k;
    uint32_t base = lp(h) + L_CELLARRAY;
    memmove(mem + base + 2 * at, mem + base + 2 * (at + n), 2 * (old + 1 - at - n));
    b.bottom = (int16_t)(b.bottom - count);
    wr_rect(lp(h) + L_DATABOUNDS, b);
    resize_record(h, ncells(h));
    WR16(lp(h) + L_MAXINDEX, (uint16_t)(2 * ncells(h)));
}

static void place_bars(uint32_t h) {
    for (Axis axis = DOWN; axis <= ACROSS; axis++)
        if (bar_of(h, axis)) ctl_set_rect(bar_of(h, axis), bar_rect(h, axis));
}

static void l_new(void) {
    int vert = pop_bool(), horiz = pop_bool(), grow = pop_bool(), draw = pop_bool();
    uint32_t w = pop_l();
    pop_w();
    Point csize = pt_from_l(pop_l());
    Rect db = rd_rect(pop_l()), view = rd_rect(pop_l());
    uint32_t h = mm_new_handle(L_CELLARRAY + 2);
    memset(mem + lp(h), 0, L_CELLARRAY + 2);
    uint32_t p = lp(h);
    wr_rect(p + L_RVIEW, view);
    WR32(p + L_PORT, w);
    int font = (int16_t)RD16(w + PORT_TXFONT), size = (int16_t)RD16(w + PORT_TXSIZE);
    int asc, desc, wid, lead;
    font_info(font, size, RD8(w + PORT_TXFACE), &asc, &desc, &wid, &lead);
    wr_pt(p + L_INDENT, (Point){(int16_t)asc, 5});
    int cw = csize.h ? csize.h : (db.right - db.left > 0 ? (view.right - view.left) / (db.right - db.left) : view.right - view.left);
    int ch = csize.v ? csize.v : asc + desc + lead;
    wr_pt(p + L_CELLSIZE, (Point){(int16_t)ch, (int16_t)cw});
    WR8(p + L_ACTIVE, 1);
    WR8(p + L_RESERVED, (draw ? LIST_DRAWS : 0) | (grow ? LIST_HAS_GROW : 0));
    wr_rect(p + L_DATABOUNDS, mkrect(db.top, db.left, db.top, db.right));
    wr_rect(p + L_VISIBLE, mkrect(db.top, db.left, db.top, db.left));
    WR32(p + L_CELLS, mm_new_handle(0));
    WR16(p + L_LASTCLICK, 0xFFFF);
    WR16(p + L_LASTCLICK + 2, 0xFFFF);
    for (Axis axis = DOWN; axis <= ACROSS; axis++) {
        if (!(axis == DOWN ? vert : horiz)) continue;
        uint32_t bar = ctl_new(w, bar_rect(h, axis), "", draw, 0, 0, 0, 16, 0);
        WR32(lp(h) + (axis == DOWN ? L_VSCROLL : L_HSCROLL), bar);
    }
    place_bars(h);
    if (db.bottom > db.top) add_rows(h, db.bottom - db.top, db.top);
    calc_visible(h);
    draw_all(h);
    ret_l(h);
}

static void l_dispose(void) {
    uint32_t h = pop_l();
    if (!h) return;
    for (Axis axis = DOWN; axis <= ACROSS; axis++) {
        if (!bar_of(h, axis)) continue;
        PUSH32(bar_of(h, axis));
        TRAP(0xA955);
    }
    mm_dispose_handle(RD32(lp(h) + L_CELLS));
    mm_dispose_handle(h);
}

static void l_addrow(void) {
    uint32_t h = pop_l();
    int16_t row = pop_w(), count = pop_w();
    Rect b = bounds(h);
    if (row > b.bottom || row < b.top) row = b.bottom;
    add_rows(h, count, row);
    calc_visible(h);
    draw_all(h);
    ret_w((uint16_t)row);
}

static void l_delrow(void) {
    uint32_t h = pop_l();
    int16_t row = pop_w(), count = pop_w();
    del_rows(h, count, row);
    calc_visible(h);
    draw_all(h);
}

static void l_draw(void) {
    uint32_t h = pop_l();
    Point c = pt_from_l(pop_l());
    draw_cell(h, c);
}

static void l_find(void) {
    uint32_t h = pop_l();
    Point c = pt_from_l(pop_l());
    uint32_t len = pop_l(), off = pop_l();
    int i = cell_index(h, c);
    if (i < 0) {
        WR16(off, 0xFFFF);
        WR16(len, 0xFFFF);
        return;
    }
    WR16(off, (uint16_t)off_of(h, i));
    WR16(len, (uint16_t)(off_of(h, i + 1) - off_of(h, i)));
}

static void l_setcell(void) {
    uint32_t h = pop_l();
    Point c = pt_from_l(pop_l());
    int16_t n = pop_w();
    uint32_t src = pop_l();
    int i = cell_index(h, c);
    if (i < 0) return;
    uint8_t *tmp = (uint8_t *)malloc(n > 0 ? n : 1);
    if (n > 0) memcpy(tmp, mem + src, n);
    replace_cell_data(h, i, tmp, n > 0 ? n : 0);
    free(tmp);
    draw_cell(h, c);
}

static void l_getcell(void) {
    uint32_t h = pop_l();
    Point c = pt_from_l(pop_l());
    uint32_t lenp = pop_l(), dst = pop_l();
    int i = cell_index(h, c);
    if (i < 0) {
        WR16(lenp, 0);
        return;
    }
    int n = (int)(off_of(h, i + 1) - off_of(h, i)), max = (int16_t)RD16(lenp);
    if (n > max) n = max;
    memcpy(mem + dst, mem + deref(RD32(lp(h) + L_CELLS)) + off_of(h, i), n);
    WR16(lenp, (uint16_t)n);
}

static void l_getselect(void) {
    uint32_t h = pop_l(), cellp = pop_l();
    int next = pop_bool();
    Point c = rd_pt(cellp);
    Rect b = bounds(h);
    if (!next) {
        int i = cell_index(h, c);
        ret_bool(i >= 0 && selected(h, i));
        return;
    }
    int i = cell_index(h, c);
    if (i < 0) i = (c.v < b.top) ? 0 : ncells(h);
    for (; i < ncells(h); i++)
        if (selected(h, i)) {
            int cols = ncols(h);
            wr_pt(cellp, (Point){(int16_t)(b.top + i / cols), (int16_t)(b.left + i % cols)});
            ret_bool(1);
            return;
        }
    ret_bool(0);
}

static void l_setselect(void) {
    uint32_t h = pop_l();
    Point c = pt_from_l(pop_l());
    int on = pop_bool();
    int i = cell_index(h, c);
    if (i < 0 || selected(h, i) == on) return;
    set_selected(h, i, on);
    draw_cell(h, c);
}

static void select_only(uint32_t h, int keep) {
    Rect b = bounds(h);
    int cols = ncols(h);
    for (int i = 0; i < ncells(h); i++) {
        int want = i == keep;
        if (selected(h, i) != want) {
            set_selected(h, i, want);
            draw_cell(h, (Point){(int16_t)(b.top + i / cols), (int16_t)(b.left + i % cols)});
        }
    }
}

static void track_bar(uint32_t h, Axis axis, Point pt) {
    uint32_t bar = bar_of(h, axis);
    int part = ctl_test(bar, pt);
    if (part == inThumb) {
        ctl_track(bar, pt);
        int cells = (int16_t)RD16(deref(bar) + CONTRL_VALUE);
        Rect b = bounds(h), vis = rd_rect(lp(h) + L_VISIBLE);
        scroll_to(h, axis == DOWN ? (Point){(int16_t)(b.top + cells), vis.left} : (Point){vis.top, (int16_t)(b.left + cells)});
        return;
    }
    int page = whole_cells(h, axis) - 1;
    if (page < 1) page = 1;
    int step = part == inUpButton ? -1 : part == inDownButton ? 1 : part == inPageUp ? -page : page;
    uint32_t next = 0;
    while (1) {
        if (plat_ticks() >= next) {
            scroll_by(h, axis == DOWN ? step : 0, axis == ACROSS ? step : 0);
            next = plat_ticks() + 4;
        }
        if (!plat_button()) break;
        wm_track_pump();
    }
}

static void l_click(void) {
    uint32_t h = pop_l();
    pop_uw();
    Point pt = pt_from_l(pop_l());
    for (Axis axis = DOWN; axis <= ACROSS; axis++) {
        if (!bar_of(h, axis) || !ctl_test(bar_of(h, axis), pt)) continue;
        track_bar(h, axis, pt);
        ret_bool(0);
        return;
    }
    Rect v = rd_rect(lp(h) + L_RVIEW);
    if (!pt_in_rect(pt, v)) {
        ret_bool(0);
        return;
    }
    Rect vis = rd_rect(lp(h) + L_VISIBLE);
    Point c = {(int16_t)(vis.top + (pt.v - v.top) / (cell_h(h) ? cell_h(h) : 1)),
               (int16_t)(vis.left + (pt.h - v.left) / (cell_w(h) ? cell_w(h) : 1))};
    int i = cell_index(h, c);
    uint32_t now = plat_ticks();
    Point last = rd_pt(lp(h) + L_LASTCLICK);
    int dbl = i >= 0 && last.v == c.v && last.h == c.h && now - RD32(lp(h) + L_CLIKTIME) < 30;
    if (i >= 0) select_only(h, i);
    while (plat_button()) wm_track_pump();
    wr_pt(lp(h) + L_LASTCLICK, c);
    WR32(lp(h) + L_CLIKTIME, now);
    ret_bool(dbl);
}

static void l_size(void) {
    uint32_t h = pop_l();
    int16_t hgt = pop_w(), wid = pop_w();
    Rect v = rd_rect(lp(h) + L_RVIEW);
    v.right = (int16_t)(v.left + wid);
    v.bottom = (int16_t)(v.top + hgt);
    wr_rect(lp(h) + L_RVIEW, v);
    place_bars(h);
    calc_visible(h);
    draw_all(h);
}

static void l_update(void) {
    uint32_t h = pop_l();
    pop_l();
    draw_all(h);
}

static void l_dodraw(void) {
    uint32_t h = pop_l();
    int on = pop_bool();
    uint32_t flags = RD8(lp(h) + L_RESERVED) & ~(uint32_t)LIST_DRAWS;
    WR8(lp(h) + L_RESERVED, flags | (on ? LIST_DRAWS : 0));
    for (Axis axis = DOWN; axis <= ACROSS; axis++) {
        uint32_t bar = bar_of(h, axis);
        if (!on || !bar || RD8(deref(bar) + CONTRL_VIS)) continue;
        WR8(deref(bar) + CONTRL_VIS, 255);
        ctl_redraw(bar, 0);
    }
}

static void l_activate(void) {
    uint32_t h = pop_l();
    WR8(lp(h) + L_ACTIVE, pop_bool());
    draw_all(h);
}

static void l_scroll(void) {
    uint32_t h = pop_l();
    int16_t rows = pop_w(), cols = pop_w();
    scroll_by(h, rows, cols);
}

static void l_autoscroll(void) {
    uint32_t h = pop_l();
    for (int i = 0; i < ncells(h); i++)
        if (selected(h, i)) {
            Rect b = bounds(h);
            scroll_to(h, (Point){(int16_t)(b.top + i / ncols(h)), (int16_t)(b.left + i % ncols(h))});
            return;
        }
}

static void l_cellsize(void) {
    uint32_t h = pop_l();
    Point size = pt_from_l(pop_l());
    if (size.v > 0) WR16(lp(h) + L_CELLSIZE, (uint16_t)size.v);
    if (size.h > 0) WR16(lp(h) + L_CELLSIZE + 2, (uint16_t)size.h);
    calc_visible(h);
    draw_all(h);
}

static void l_clrcell(void) {
    uint32_t h = pop_l();
    Point c = pt_from_l(pop_l());
    int i = cell_index(h, c);
    if (i < 0) return;
    replace_cell_data(h, i, NULL, 0);
    draw_cell(h, c);
}

static void l_addtocell(void) {
    uint32_t h = pop_l();
    Point c = pt_from_l(pop_l());
    int16_t n = pop_w();
    uint32_t src = pop_l();
    int i = cell_index(h, c);
    if (i < 0 || n <= 0) return;
    int old = (int)(off_of(h, i + 1) - off_of(h, i));
    uint8_t *tmp = (uint8_t *)malloc((size_t)(old + n));
    if (!tmp) return;
    memcpy(tmp, mem + deref(RD32(lp(h) + L_CELLS)) + off_of(h, i), (size_t)old);
    memcpy(tmp + old, mem + src, (size_t)n);
    replace_cell_data(h, i, tmp, old + n);
    free(tmp);
    draw_cell(h, c);
}

static void set_columns(uint32_t h, const uint16_t *offs, int cells, int cols) {
    Rect b = bounds(h);
    b.right = (int16_t)(b.left + cols);
    resize_record(h, cells);
    for (int i = 0; i <= cells; i++) set_off(h, i, offs[i]);
    wr_rect(lp(h) + L_DATABOUNDS, b);
    WR16(lp(h) + L_MAXINDEX, (uint16_t)(2 * cells));
    calc_visible(h);
    draw_all(h);
}

static void l_addcolumn(void) {
    uint32_t h = pop_l();
    int16_t col = pop_w(), count = pop_w();
    Rect b = bounds(h);
    int rows = nrows(h), cols = ncols(h);
    if (col < b.left || col > b.right) col = b.right;
    ret_w((uint16_t)col);
    if (count <= 0) return;
    int cells = rows * (cols + count), n = 0;
    uint16_t *offs = (uint16_t *)malloc(sizeof(uint16_t) * (size_t)(cells + 1));
    if (!offs) return;
    for (int r = 0; r < rows; r++)
        for (int k = 0; k <= cols; k++) {
            if (k == col - b.left)
                for (int j = 0; j < count; j++) offs[n++] = (uint16_t)off_of(h, r * cols + k);
            if (k < cols) offs[n++] = (uint16_t)off_raw(h, r * cols + k);
        }
    offs[n] = (uint16_t)off_of(h, rows * cols);
    set_columns(h, offs, cells, cols + count);
    free(offs);
}

static void l_delcolumn(void) {
    uint32_t h = pop_l();
    int16_t col = pop_w(), count = pop_w();
    Rect b = bounds(h);
    int rows = nrows(h), cols = ncols(h);
    if (count == 0) {
        col = b.left;
        count = (int16_t)cols;
    }
    if (count < 0 || col < b.left || col >= b.right) return;
    if (col + count > b.right) count = (int16_t)(b.right - col);
    int first = col - b.left, cells = rows * (cols - count), n = 0;
    for (int r = 0; r < rows; r++)
        for (int k = first; k < first + count; k++) replace_cell_data(h, r * cols + k, NULL, 0);
    uint16_t *offs = (uint16_t *)malloc(sizeof(uint16_t) * (size_t)(cells + 1));
    if (!offs) return;
    for (int i = 0; i < rows * cols; i++)
        if (i % cols < first || i % cols >= first + count) offs[n++] = (uint16_t)off_raw(h, i);
    offs[n] = (uint16_t)off_of(h, rows * cols);
    set_columns(h, offs, cells, cols - count);
    free(offs);
}

static int next_cell(uint32_t h, int hnext, int vnext, Point *cell) {
    Rect b = bounds(h);
    Point c = *cell;
    if (hnext) c.h++;
    else if (vnext) c.v++;
    if (hnext && vnext && c.h >= b.right) {
        c.h = b.left;
        c.v++;
    }
    if (cell_index(h, c) < 0) return 0;
    *cell = c;
    return 1;
}

static void l_nextcell(void) {
    uint32_t h = pop_l(), cellp = pop_l();
    int vnext = pop_bool(), hnext = pop_bool();
    Point c = rd_pt(cellp);
    int found = next_cell(h, hnext, vnext, &c);
    if (found) wr_pt(cellp, c);
    ret_bool(found);
}

static void l_rect(void) {
    uint32_t h = pop_l();
    Point c = pt_from_l(pop_l());
    uint32_t out = pop_l();
    wr_rect(out, cell_index(h, c) < 0 ? mkrect(0, 0, 0, 0)
                                      : rect_sect(cell_rect(h, c), rd_rect(lp(h) + L_RVIEW)));
}

static int cell_matches(uint32_t h, int i, uint32_t text, int16_t len, uint32_t proc) {
    uint32_t cell = deref(RD32(lp(h) + L_CELLS)) + off_of(h, i);
    int n = (int)(off_of(h, i + 1) - off_of(h, i));
    if (proc) return (guest_call(proc, 'W', "LLWW", cell, text, (uint32_t)n, (uint32_t)(uint16_t)len) & 0xFFFF) == 0;
    if (n != len) return 0;
    for (int k = 0; k < n; k++) {
        int a = RD8(cell + k), b = RD8(text + k);
        if (a >= 'a' && a <= 'z') a -= 32;
        if (b >= 'a' && b <= 'z') b -= 32;
        if (a != b) return 0;
    }
    return 1;
}

static void l_search(void) {
    uint32_t h = pop_l(), cellp = pop_l(), proc = pop_l();
    int16_t len = pop_w();
    uint32_t text = pop_l();
    Rect b = bounds(h);
    int i = cell_index(h, rd_pt(cellp));
    for (; i >= 0 && i < ncells(h); i++)
        if (cell_matches(h, i, text, len, proc)) {
            wr_pt(cellp, (Point){(int16_t)(b.top + i / ncols(h)), (int16_t)(b.left + i % ncols(h))});
            ret_bool(1);
            return;
        }
    ret_bool(0);
}

static void l_lastclick(void) { uint32_t h = pop_l(); ret_l(RD32(lp(h) + L_LASTCLICK)); }

void t_Pack0(uint32_t op) {
    (void)op;
    uint16_t sel = (uint16_t)pop_w();
    switch (sel) {
    case 0x00: l_activate(); break;
    case 0x04: l_addcolumn(); break;
    case 0x08: l_addrow(); break;
    case 0x0C: l_addtocell(); break;
    case 0x10: l_autoscroll(); break;
    case 0x14: l_cellsize(); break;
    case 0x18: l_click(); break;
    case 0x1C: l_clrcell(); break;
    case 0x20: l_delcolumn(); break;
    case 0x24: l_delrow(); break;
    case 0x28: l_dispose(); break;
    case 0x2C: l_dodraw(); break;
    case 0x30: l_draw(); break;
    case 0x34: l_find(); break;
    case 0x38: l_getcell(); break;
    case 0x3C: l_getselect(); break;
    case 0x40: l_lastclick(); break;
    case 0x44: l_new(); break;
    case 0x48: l_nextcell(); break;
    case 0x4C: l_rect(); break;
    case 0x50: l_scroll(); break;
    case 0x54: l_search(); break;
    case 0x58: l_setcell(); break;
    case 0x5C: l_setselect(); break;
    case 0x60: l_size(); break;
    case 0x64: l_update(); break;
    default: rt_fatal("List Manager selector %04X: the size of its arguments is not known", sel);
    }
}

void list_register(void) { TB(0xA9E7, t_Pack0); }
