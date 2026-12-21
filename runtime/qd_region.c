/* QuickDraw regions: conversion between the Mac inversion-point format and
 * per-row span lists, plus boolean operations. */
#include "qd.h"

void hr_init(HRgn *r) { memset(r, 0, sizeof *r); }

void hr_free(HRgn *r) {
    free(r->start);
    free(r->xs);
    hr_init(r);
}

static void hr_reserve_rows(HRgn *r, int top, int bottom) {
    free(r->start);
    r->top = top;
    r->bottom = bottom < top ? top : bottom;
    r->start = (int *)calloc((size_t)(r->bottom - r->top + 1), sizeof(int));
    r->nxs = 0;
}

static void hr_trim(HRgn *r);

static void hr_push_x(HRgn *r, int16_t x) {
    if (r->nxs == r->capxs) {
        r->capxs = r->capxs ? r->capxs * 2 : 64;
        r->xs = (int16_t *)realloc(r->xs, sizeof(int16_t) * r->capxs);
    }
    r->xs[r->nxs++] = x;
}

void hr_copy(HRgn *dst, const HRgn *src) {
    hr_free(dst);
    if (!src->start) {
        hr_reserve_rows(dst, 0, 0);
        return;
    }
    hr_reserve_rows(dst, src->top, src->bottom);
    memcpy(dst->start, src->start, sizeof(int) * (src->bottom - src->top + 1));
    for (int i = 0; i < src->nxs; i++) hr_push_x(dst, src->xs[i]);
}

void hr_from_rect(HRgn *r, Rect rc) {
    hr_free(r);
    if (rect_empty(rc)) { hr_reserve_rows(r, 0, 0); return; }
    hr_reserve_rows(r, rc.top, rc.bottom);
    for (int y = rc.top; y < rc.bottom; y++) {
        r->start[y - rc.top] = r->nxs;
        hr_push_x(r, rc.left);
        hr_push_x(r, rc.right);
    }
    r->start[rc.bottom - rc.top] = r->nxs;
}

/* Fill r with the 1-bits of a 1-bit bitmap (base pointer, rowBytes and bounds in
 * Mac bitmap coordinates); used by BitMapToRegion. */
void hr_from_bitmap(HRgn *r, uint32_t base, int row_bytes, Rect bounds) {
    hr_free(r);
    if (base == 0 || row_bytes <= 0 || rect_empty(bounds)) {
        hr_reserve_rows(r, 0, 0);
        return;
    }
    hr_reserve_rows(r, bounds.top, bounds.bottom);
    uint32_t width = (uint32_t)(bounds.right - bounds.left);
    for (int y = bounds.top; y < bounds.bottom; y++) {
        r->start[y - bounds.top] = r->nxs;
        uint32_t row = base + (uint32_t)(y - bounds.top) * (uint32_t)row_bytes;
        uint32_t x = 0;
        while (x < width) {
            while (x < width && !((PX_RD8(row + (x >> 3)) >> (7 - (x & 7))) & 1)) x++;
            uint32_t x0 = x;
            while (x < width && ((PX_RD8(row + (x >> 3)) >> (7 - (x & 7))) & 1)) x++;
            if (x > x0) {
                hr_push_x(r, (int16_t)(bounds.left + (int)x0));
                hr_push_x(r, (int16_t)(bounds.left + (int)x));
            }
        }
    }
    r->start[bounds.bottom - bounds.top] = r->nxs;
    hr_trim(r);
}

int hr_row(const HRgn *r, int y, const int16_t **xs) {
    if (y < r->top || y >= r->bottom) return 0;
    int i = y - r->top;
    *xs = r->xs + r->start[i];
    return r->start[i + 1] - r->start[i];
}

int hr_is_empty(const HRgn *r) { return r->nxs == 0; }

Rect hr_bbox(const HRgn *r) {
    if (hr_is_empty(r)) return mkrect(0, 0, 0, 0);
    int top = 32767, bottom = -32768, left = 32767, right = -32768;
    for (int y = r->top; y < r->bottom; y++) {
        const int16_t *xs;
        int n = hr_row(r, y, &xs);
        if (!n) continue;
        if (y < top) top = y;
        bottom = y + 1;
        if (xs[0] < left) left = xs[0];
        if (xs[n - 1] > right) right = xs[n - 1];
    }
    return mkrect(top, left, bottom, right);
}

int hr_contains(const HRgn *r, int h, int v) {
    const int16_t *xs;
    int n = hr_row(r, v, &xs);
    for (int i = 0; i + 1 < n; i += 2)
        if (h >= xs[i] && h < xs[i + 1]) return 1;
    return 0;
}

/* combine two sorted boundary lists with a boolean predicate */
static int combine(const int16_t *a, int na, const int16_t *b, int nb, int op, int16_t *out) {
    int ia = 0, ib = 0, ina = 0, inb = 0, inr = 0, no = 0;
    while (ia < na || ib < nb) {
        int x;
        if (ib >= nb || (ia < na && a[ia] <= b[ib])) x = a[ia];
        else x = b[ib];
        while (ia < na && a[ia] == x) { ina ^= 1; ia++; }
        while (ib < nb && b[ib] == x) { inb ^= 1; ib++; }
        int r;
        switch (op) {
        case HR_SECT: r = ina && inb; break;
        case HR_UNION: r = ina || inb; break;
        case HR_DIFF: r = ina && !inb; break;
        default: r = ina ^ inb; break;
        }
        if (r != inr) { out[no++] = (int16_t)x; inr = r; }
    }
    return no;
}

static void hr_trim(HRgn *r) {
    int t = r->top, b = r->bottom;
    while (t < b && r->start[t - r->top + 1] == r->start[t - r->top]) t++;
    while (b > t && r->start[b - r->top] == r->start[b - 1 - r->top]) b--;
    if (t == r->top && b == r->bottom) return;
    if (t >= b) { hr_free(r); hr_reserve_rows(r, 0, 0); return; }
    int base = r->start[t - r->top];
    int n = r->start[b - r->top] - base;
    int *ns = (int *)calloc((size_t)(b - t + 1), sizeof(int));
    for (int y = t; y <= b; y++) ns[y - t] = r->start[y - r->top] - base;
    memmove(r->xs, r->xs + base, sizeof(int16_t) * n);
    free(r->start);
    r->start = ns;
    r->nxs = n;
    r->top = t;
    r->bottom = b;
}

void hr_op(HRgn *out, const HRgn *a, const HRgn *b, int op) {
    HRgn res;
    hr_init(&res);
    int top, bottom;
    if (op == HR_SECT) { top = a->top > b->top ? a->top : b->top; bottom = a->bottom < b->bottom ? a->bottom : b->bottom; }
    else if (op == HR_DIFF) { top = a->top; bottom = a->bottom; }
    else {
        if (hr_is_empty(a)) { top = b->top; bottom = b->bottom; }
        else if (hr_is_empty(b)) { top = a->top; bottom = a->bottom; }
        else { top = a->top < b->top ? a->top : b->top; bottom = a->bottom > b->bottom ? a->bottom : b->bottom; }
    }
    if (bottom < top) bottom = top;
    hr_reserve_rows(&res, top, bottom);
    int16_t *tmp = NULL;
    int tcap = 0;
    for (int y = top; y < bottom; y++) {
        const int16_t *xa = NULL, *xb = NULL;
        int na = hr_row(a, y, &xa), nb = hr_row(b, y, &xb);
        if (na + nb > tcap) { tcap = (na + nb) * 2 + 8; tmp = (int16_t *)realloc(tmp, sizeof(int16_t) * tcap); }
        int n = combine(xa, na, xb, nb, op, tmp);
        res.start[y - top] = res.nxs;
        for (int i = 0; i < n; i++) hr_push_x(&res, tmp[i]);
    }
    res.start[bottom - top] = res.nxs;
    free(tmp);
    hr_trim(&res);
    hr_free(out);
    *out = res;
}

void hr_offset(HRgn *r, int dh, int dv) {
    r->top += dv;
    r->bottom += dv;
    for (int i = 0; i < r->nxs; i++) r->xs[i] = (int16_t)(r->xs[i] + dh);
}

void hr_sect_rect(HRgn *r, Rect rc) {
    HRgn t;
    hr_init(&t);
    hr_from_rect(&t, rc);
    hr_op(r, r, &t, HR_SECT);
    hr_free(&t);
}

/* Along one axis, (h, v) being its unit vector: shrinking by n keeps the points that all copies
 * shifted by -n..n share, and growing takes every point of any copy. r always covers the shifts
 * -k..k, so each step can move it by up to 2k + 1. */
static void hr_inset_axis(HRgn *r, int n, int h, int v) {
    int op = n < 0 ? HR_UNION : HR_SECT;
    if (n < 0) n = -n;
    for (int k = 0, step; k < n && !hr_is_empty(r); k += step) {
        step = n - k < 2 * k + 1 ? n - k : 2 * k + 1;
        HRgn a, b;
        hr_init(&a);
        hr_init(&b);
        hr_copy(&a, r);
        hr_copy(&b, r);
        hr_offset(&a, step * h, step * v);
        hr_offset(&b, -step * h, -step * v);
        hr_op(r, r, &a, op);
        hr_op(r, r, &b, op);
        hr_free(&a);
        hr_free(&b);
    }
}

/* InsetRgn: move every boundary point inward by (dh, dv), or outward where negative. */
void hr_inset(HRgn *r, int dh, int dv) {
    Rect b = hr_bbox(r);
    if (2 * dh >= b.right - b.left || 2 * dv >= b.bottom - b.top) {
        hr_free(r);
        hr_init(r);
        return;
    }
    hr_inset_axis(r, dh, 1, 0);
    hr_inset_axis(r, dv, 0, 1);
}

static long long hr_floor_div(long long n, long long d) {
    long long q = n / d, r = n % d;
    if (r != 0 && n < 0) q--;
    return q;
}

static long long hr_ceil_div(long long n, long long d) {
    long long q = n / d, r = n % d;
    if (r != 0 && n > 0) q++;
    return q;
}

static int hr_clamp_coord(long long v) {
    if (v < -32768) return -32768;
    if (v > 32767) return 32767;
    return (int)v;
}

/* Map a region pointwise from srcRect to dstRect. Destination pixels are inverse mapped so
 * shrinking and enlarging a region agrees with quickdraw's MapRgn/MapPoly (a mapped pixel is
 * covered when the source coordinate it samples lies inside the source region). The output
 * range is derived from the input bounding box mapped through the transform, so parts of the
 * region outside srcRect are mapped proportionally instead of being clipped to dstRect. */
void hr_map(HRgn *out, const HRgn *in, Rect src, Rect dst) {
    hr_free(out);
    int sw = src.right - src.left, sh = src.bottom - src.top;
    int dw = dst.right - dst.left, dh = dst.bottom - dst.top;
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0 || hr_is_empty(in)) {
        hr_reserve_rows(out, 0, 0);
        return;
    }
    Rect bb = hr_bbox(in);
    long long y0 = (long long)dst.top + hr_ceil_div((long long)(bb.top - src.top) * dh, sh);
    long long y1 = (long long)dst.top + hr_ceil_div((long long)(bb.bottom - src.top) * dh, sh);
    long long x0 = (long long)dst.left + hr_ceil_div((long long)(bb.left - src.left) * dw, sw);
    long long x1 = (long long)dst.left + hr_ceil_div((long long)(bb.right - src.left) * dw, sw);
    int top = hr_clamp_coord(y0), bottom = hr_clamp_coord(y1);
    int left = hr_clamp_coord(x0), right = hr_clamp_coord(x1);
    if (bottom <= top || right <= left) {
        hr_reserve_rows(out, 0, 0);
        return;
    }
    hr_reserve_rows(out, top, bottom);
    for (int y = top; y < bottom; y++) {
        out->start[y - top] = out->nxs;
        long long sy = (long long)src.top + hr_floor_div((long long)(y - dst.top) * sh, dh);
        if (sy < in->top || sy >= in->bottom) continue;
        const int16_t *xs;
        int n = hr_row(in, (int)sy, &xs);
        if (!n) continue;
        int row_start = out->nxs;
        for (int i = 0; i + 1 < n; i += 2) {
            int a = hr_clamp_coord((long long)dst.left +
                                   hr_ceil_div((long long)(xs[i] - src.left) * dw, sw));
            int b = hr_clamp_coord((long long)dst.left +
                                   hr_ceil_div((long long)(xs[i + 1] - src.left) * dw, sw));
            if (a < left) a = left;
            if (b > right) b = right;
            if (b <= a) continue;
            if (out->nxs > row_start && out->xs[out->nxs - 1] >= a) {
                if (b > out->xs[out->nxs - 1]) out->xs[out->nxs - 1] = (int16_t)b;
            } else {
                hr_push_x(out, (int16_t)a);
                hr_push_x(out, (int16_t)b);
            }
        }
    }
    out->start[bottom - top] = out->nxs;
    hr_trim(out);
}

void hr_from_mac(HRgn *r, uint32_t rgnh) {
    hr_free(r);
    uint32_t p = deref(rgnh);
    if (!p) { hr_reserve_rows(r, 0, 0); return; }
    int size = RD16(p);
    Rect bb = rd_rect(p + 2);
    if (size <= 10 || rect_empty(bb)) {
        hr_from_rect(r, bb);
        return;
    }
    hr_reserve_rows(r, bb.top, bb.bottom);
    int16_t state[2048], line[2048], merged[2048];
    int ns = 0;
    uint32_t q = p + 10, end = p + size;
    int y_prev = bb.top;
    while (q + 2 <= end) {
        int y = (int16_t)RD16(q);
        q += 2;
        if (y == 0x7FFF) break;
        int nl = 0;
        while (q + 2 <= end) {
            int x = (int16_t)RD16(q);
            q += 2;
            if (x == 0x7FFF) break;
            if (nl < 2048) line[nl++] = (int16_t)x;
        }
        if (y > bb.bottom) y = bb.bottom;
        for (int yy = y_prev; yy < y; yy++) {
            r->start[yy - bb.top] = r->nxs;
            for (int i = 0; i < ns; i++) hr_push_x(r, state[i]);
        }
        if (y > y_prev) y_prev = y;
        /* symmetric difference of sorted lists */
        int i = 0, j = 0, nm = 0;
        while (i < ns || j < nl) {
            if (j >= nl || (i < ns && state[i] < line[j])) merged[nm++] = state[i++];
            else if (i >= ns || line[j] < state[i]) merged[nm++] = line[j++];
            else { i++; j++; }
        }
        memcpy(state, merged, sizeof(int16_t) * nm);
        ns = nm;
    }
    for (int yy = y_prev; yy < bb.bottom; yy++) {
        r->start[yy - bb.top] = r->nxs;
        for (int i = 0; i < ns; i++) hr_push_x(r, state[i]);
    }
    r->start[bb.bottom - bb.top] = r->nxs;
    hr_trim(r);
}

static int rows_equal(const int16_t *a, int na, const int16_t *b, int nb) {
    return na == nb && (na == 0 || !memcmp(a, b, sizeof(int16_t) * na));
}

static int hr_to_mac_impl(const HRgn *r, uint32_t rgnh, int limit) {
    Rect bb = hr_bbox(r);
    int rect = 1;
    for (int y = r->top; y < r->bottom && rect; y++) {
        const int16_t *xs;
        int n = hr_row(r, y, &xs);
        if (n != 2 || xs[0] != bb.left || xs[1] != bb.right) rect = 0;
    }
    if (hr_is_empty(r)) bb = mkrect(0, 0, 0, 0);
    if (rect || hr_is_empty(r)) {
        mm_set_handle_size(rgnh, 10);
        uint32_t p = deref(rgnh);
        WR16(p, 10);
        wr_rect(p + 2, bb);
        return 1;
    }
    /* encode */
    int cap = 64, n = 0;
    int16_t *buf = (int16_t *)malloc(sizeof(int16_t) * cap);
#define EMIT(v) do { if (n == cap) { cap *= 2; buf = (int16_t *)realloc(buf, sizeof(int16_t) * cap); } buf[n++] = (int16_t)(v); } while (0)
    const int16_t *prev = NULL;
    int nprev = 0;
    int16_t diff[4096];
    for (int y = r->top; y <= r->bottom; y++) {
        const int16_t *cur = NULL;
        int ncur = y < r->bottom ? hr_row(r, y, &cur) : 0;
        if (rows_equal(prev, nprev, cur, ncur)) continue;
        /* inversion points are the symmetric difference of the two rows' boundary sets */
        int i = 0, j = 0, nd = 0;
        while (i < nprev || j < ncur) {
            if (j >= ncur || (i < nprev && prev[i] < cur[j])) diff[nd++] = prev[i++];
            else if (i >= nprev || cur[j] < prev[i]) diff[nd++] = cur[j++];
            else { i++; j++; }
        }
        EMIT(y);
        for (int k = 0; k < nd; k++) EMIT(diff[k]);
        EMIT(0x7FFF);
        prev = cur;
        nprev = ncur;
    }
    EMIT(0x7FFF);
#undef EMIT
    uint32_t size = 10 + (uint32_t)n * 2;
    if (limit && size > 32767u) {
        free(buf);
        return 0;
    }
    mm_set_handle_size(rgnh, size);
    uint32_t p = deref(rgnh);
    WR16(p, size);
    wr_rect(p + 2, bb);
    for (int i = 0; i < n; i++) WR16(p + 10 + i * 2, (uint16_t)buf[i]);
    free(buf);
    return 1;
}

void hr_to_mac(const HRgn *r, uint32_t rgnh) { (void)hr_to_mac_impl(r, rgnh, 0); }

/* Encode a region like hr_to_mac, but fail without touching the handle when the encoded
 * region would exceed the 32767-byte Mac region limit (rgnTooBigErr in BitMapToRegion). */
int hr_to_mac_checked(const HRgn *r, uint32_t rgnh) { return hr_to_mac_impl(r, rgnh, 1); }

/* ---- region handle helpers --------------------------------------------------------- */
uint32_t rgn_new(void) {
    uint32_t h = mm_new_handle(10);
    WR16(deref(h), 10);
    return h;
}

void rgn_dispose(uint32_t h) { mm_dispose_handle(h); }

void rgn_set_rect(uint32_t h, Rect r) {
    if (rect_empty(r)) r = mkrect(0, 0, 0, 0);
    mm_set_handle_size(h, 10);
    uint32_t p = deref(h);
    WR16(p, 10);
    wr_rect(p + 2, r);
}

Rect rgn_bbox(uint32_t h) {
    uint32_t p = deref(h);
    return p ? rd_rect(p + 2) : mkrect(0, 0, 0, 0);
}

void rgn_copy(uint32_t src, uint32_t dst) {
    if (src == dst) return;
    uint32_t n = RD16(deref(src));
    mm_set_handle_size(dst, n);
    memmove(mem + deref(dst), mem + deref(src), n);
}

void rgn_op(uint32_t a, uint32_t b, uint32_t dst, int op) {
    HRgn ha, hb, hc;
    hr_init(&ha); hr_init(&hb); hr_init(&hc);
    hr_from_mac(&ha, a);
    hr_from_mac(&hb, b);
    hr_op(&hc, &ha, &hb, op);
    hr_to_mac(&hc, dst);
    hr_free(&ha); hr_free(&hb); hr_free(&hc);
}

void rgn_offset(uint32_t h, int dh, int dv) {
    uint32_t p = deref(h);
    int size = RD16(p);
    Rect bb = rd_rect(p + 2);
    if (rect_empty(bb)) return;
    wr_rect(p + 2, rect_offset(bb, dh, dv));
    if (size <= 10) return;
    uint32_t q = p + 10, end = p + size;
    while (q + 2 <= end) {
        int y = (int16_t)RD16(q);
        if (y == 0x7FFF) break;
        WR16(q, (uint16_t)(y + dv));
        q += 2;
        while (q + 2 <= end) {
            int x = (int16_t)RD16(q);
            if (x == 0x7FFF) { q += 2; break; }
            WR16(q, (uint16_t)(x + dh));
            q += 2;
        }
    }
}

int rgn_is_empty(uint32_t h) { return rect_empty(rgn_bbox(h)); }

int rgn_pt_in(uint32_t h, Point p) {
    HRgn r;
    hr_init(&r);
    hr_from_mac(&r, h);
    int in = hr_contains(&r, p.h, p.v);
    hr_free(&r);
    return in;
}
