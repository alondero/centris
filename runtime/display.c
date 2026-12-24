/* Display model: mode list, screen pages, double buffering and vblank-locked page flips. */
#include "display.h"
#include "pixels.h"
#include "qd.h"
#include "wm.h"
#include "palette.h"

typedef struct { int w, h; } Geom;
static const Geom standard_geoms[] = {
    {320, 200}, {320, 240}, {400, 300}, {512, 342}, {512, 384}, {640, 480},
    {800, 600}, {832, 624}, {1024, 768}, {1152, 870}, {1280, 1024}, {1600, 1200},
};
static const int all_depths[] = {1, 2, 4, 8, 16, 32};

static int inited;
static int native_w, native_h;
static DisplayMode modes[DISPLAY_MAX_MODES];
static int nmodes, cur_mode;
static int double_buffer, vblank_lock = 1;
static uint32_t pages[2];
static int page_used[2];
static int front_idx, draw_idx;
static int flip_pending;
static uint32_t flip_count, vblank_count, last_tick;

static void add_mode(int w, int h, int depth) {
    if (nmodes >= DISPLAY_MAX_MODES) return;
    modes[nmodes].width = w;
    modes[nmodes].height = h;
    modes[nmodes].depth = depth;
    modes[nmodes].id = (short)(DISPLAY_MODE_ID_BASE + nmodes);
    nmodes++;
}

int display_initialized(void) { return inited; }
int display_mode_count(void) { return nmodes; }

int display_mode_info(int index, DisplayMode *out) {
    if (index < 0 || index >= nmodes) return 0;
    if (out) *out = modes[index];
    return 1;
}

int display_current_mode_index(void) { return cur_mode; }
short display_current_mode_id(void) { return nmodes ? modes[cur_mode].id : 0; }

int display_width(void) { return nmodes ? modes[cur_mode].width : SCREEN_W; }
int display_height(void) { return nmodes ? modes[cur_mode].height : SCREEN_H; }
int display_depth(void) { return nmodes ? modes[cur_mode].depth : 32; }
int display_row_bytes(void) { return display_pixmap_row_bytes(display_width(), display_depth()); }
Rect display_bounds(void) { return mkrect(0, 0, display_height(), display_width()); }

int display_mode_index_for(int width, int height, int depth) {
    for (int i = 0; i < nmodes; i++)
        if (modes[i].width == width && modes[i].height == height && modes[i].depth == depth) return i;
    return -1;
}

short display_mode_id_for(int width, int height, int depth) {
    int i = display_mode_index_for(width, height, depth);
    return i >= 0 ? modes[i].id : 0;
}

int display_mode_supported(int width, int height, int depth) {
    return display_mode_index_for(width, height, depth) >= 0;
}

int display_init(int native_w_, int native_h_, int initial_depth, uint32_t *err) {
    if (err) *err = 0;
    if (inited) return 0;
    native_w = native_w_;
    native_h = native_h_;
    nmodes = 0;
    /* The host's native geometry, with standard Macintosh resolutions that fit inside it. */
    Geom geoms[32];
    int ng = 0;
    for (size_t i = 0; i < sizeof standard_geoms / sizeof standard_geoms[0]; i++) {
        if (standard_geoms[i].w <= native_w && standard_geoms[i].h <= native_h)
            geoms[ng++] = standard_geoms[i];
    }
    int have_native = 0;
    for (int i = 0; i < ng; i++)
        if (geoms[i].w == native_w && geoms[i].h == native_h) have_native = 1;
    if (!have_native && ng < 32) geoms[ng++] = (Geom){native_w, native_h};
    /* sort by width, then height */
    for (int i = 1; i < ng; i++) {
        Geom g = geoms[i];
        int j = i - 1;
        while (j >= 0 && (geoms[j].w > g.w || (geoms[j].w == g.w && geoms[j].h > g.h))) {
            geoms[j + 1] = geoms[j];
            j--;
        }
        geoms[j + 1] = g;
    }
    for (int i = 0; i < ng; i++)
        for (size_t d = 0; d < sizeof all_depths / sizeof all_depths[0]; d++)
            add_mode(geoms[i].w, geoms[i].h, all_depths[d]);
    if (!(initial_depth == 1 || initial_depth == 2 || initial_depth == 4 || initial_depth == 8 ||
          initial_depth == 16 || initial_depth == 32))
        initial_depth = 32;
    int idx = display_mode_index_for(native_w, native_h, initial_depth);
    if (idx < 0) idx = 0;
    cur_mode = idx;
    uint32_t bytes = (uint32_t)display_pixmap_row_bytes(modes[cur_mode].width, modes[cur_mode].depth) *
                     (uint32_t)modes[cur_mode].height;
    pages[0] = px_alloc_screen(bytes);
    if (!pages[0]) {
        if (err) *err = memFullErr;
        nmodes = 0;
        return memFullErr;
    }
    page_used[0] = 1;
    page_used[1] = 0;
    pages[1] = 0;
    front_idx = draw_idx = 0;
    double_buffer = 0;
    vblank_lock = 1;
    flip_pending = 0;
    flip_count = vblank_count = 0;
    last_tick = plat_ticks();
    screen_w = modes[cur_mode].width;
    screen_h = modes[cur_mode].height;
    inited = 1;
    return 0;
}

static int switch_mode(int idx) {
    if (idx < 0 || idx >= nmodes) return cDepthErr;
    if (idx == cur_mode) return 0;
    uint32_t bytes = (uint32_t)display_pixmap_row_bytes(modes[idx].width, modes[idx].depth) *
                     (uint32_t)modes[idx].height;
    uint32_t np0 = px_alloc_screen(bytes);
    if (!np0) return memFullErr;
    uint32_t np1 = 0;
    if (double_buffer) {
        np1 = px_alloc_screen(bytes);
        if (!np1) { px_free(np0); return memFullErr; }
    }
    uint32_t oldp[2] = {pages[0], pages[1]};
    int oldused[2] = {page_used[0], page_used[1]};
    pages[0] = np0;
    pages[1] = np1;
    page_used[0] = 1;
    page_used[1] = double_buffer ? 1 : 0;
    front_idx = 0;
    draw_idx = double_buffer ? 1 : 0;
    flip_pending = 0;
    cur_mode = idx;
    screen_w = modes[cur_mode].width;
    screen_h = modes[cur_mode].height;
    if (screen_pixmap()) qd_on_display_mode_changed();
    palette_reapply_active();
    wm_display_mode_changed();
    qd_release_display_ctab();
    for (int i = 0; i < 2; i++)
        if (oldused[i] && oldp[i]) px_free(oldp[i]);
    return 0;
}

int display_set_mode_index(int index) { return switch_mode(index); }

int display_set_mode(int width, int height, int depth) {
    int idx = display_mode_index_for(width, height, depth);
    if (idx < 0) return cDepthErr;
    return switch_mode(idx);
}

int display_set_mode_id(short mode_id) {
    if (mode_id >= DISPLAY_MODE_ID_BASE) {
        for (int i = 0; i < nmodes; i++)
            if (modes[i].id == mode_id) return switch_mode(i);
    }
    return cDepthErr;
}

uint32_t display_draw_page(void) { return inited ? pages[draw_idx] : 0; }
uint32_t display_front_page(void) { return inited ? pages[front_idx] : 0; }

static uint32_t page_raw_at(uint32_t base, int x, int y) {
    if (!base || x < 0 || y < 0 || x >= display_width() || y >= display_height()) return 0;
    int depth = display_depth();
    uint32_t row = base + (uint32_t)y * (uint32_t)display_row_bytes();
    switch (depth) {
    case 1: return (PX_RD8(row + (uint32_t)(x >> 3)) >> (7 - (x & 7))) & 1;
    case 2: return (PX_RD8(row + (uint32_t)(x >> 2)) >> (6 - 2 * (x & 3))) & 3;
    case 4: return (PX_RD8(row + (uint32_t)(x >> 1)) >> ((x & 1) ? 0 : 4)) & 15;
    case 8: return PX_RD8(row + (uint32_t)x);
    case 16: return PX_RD16(row + (uint32_t)x * 2);
    default: return PX_RD32(row + (uint32_t)x * 4) & 0xFFFFFF;
    }
}

uint32_t display_front_raw(int x, int y) { return page_raw_at(display_front_page(), x, y); }
uint32_t display_draw_raw(int x, int y) { return page_raw_at(display_draw_page(), x, y); }

int display_double_buffered(void) { return double_buffer; }
int display_vblank_locked(void) { return vblank_lock; }
void display_set_vblank_locked(int locked) { vblank_lock = locked ? 1 : 0; }

int display_set_double_buffer(int enable) {
    enable = enable ? 1 : 0;
    if (!inited) return paramErr;
    if (enable == double_buffer) return 0;
    if (enable) {
        uint32_t bytes = (uint32_t)display_row_bytes() * (uint32_t)display_height();
        uint32_t np = px_alloc_screen(bytes);
        if (!np) return memFullErr;
        memcpy(mem + np, mem + pages[front_idx], bytes);
        double_buffer = 1;
        pages[1] = np;
        page_used[1] = 1;
        front_idx = 0;
        draw_idx = 1;
    } else {
        int keep = front_idx;
        uint32_t freep = pages[keep ? 0 : 1];
        uint32_t kept = pages[keep];
        pages[0] = kept;
        pages[1] = 0;
        page_used[0] = 1;
        page_used[1] = 0;
        draw_idx = front_idx = 0;
        double_buffer = 0;
        if (screen_pixmap()) qd_on_display_page_changed();
        wm_display_page_changed();
        if (freep) px_free(freep);
        return 0;
    }
    flip_pending = 0;
    if (screen_pixmap()) qd_on_display_page_changed();
    wm_display_page_changed();
    return 0;
}

static void complete_flip(void) {
    int t = front_idx;
    front_idx = draw_idx;
    draw_idx = t;
    flip_pending = 0;
    flip_count++;
    if (screen_pixmap()) qd_on_display_page_changed();
    wm_display_page_changed();
}

int display_flip_now(void) {
    if (!inited || !double_buffer) return 0;
    complete_flip();
    return 0;
}

int display_flip(void) {
    if (!inited || !double_buffer) return 0;
    if (!vblank_lock) return display_flip_now();
    flip_pending = 1;
    return 0;
}

int display_flip_pending(void) { return flip_pending; }
uint32_t display_flip_count(void) { return flip_count; }
uint32_t display_vblank_count(void) { return vblank_count; }

void display_tick(uint32_t ticks) {
    if (!inited || ticks == last_tick) return;
    last_tick = ticks;
    vblank_count++;
    if (flip_pending && double_buffer) complete_flip();
}
