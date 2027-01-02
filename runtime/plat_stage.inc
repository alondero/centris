enum {
    STAGE_DEFAULT_W = 640,
    STAGE_DEFAULT_H = 480,
    STAGE_GREY = 0x808080,
    CAPTION_H = 18,
    CLOSE_BOX = 11,
    CLOSE_BOX_LEFT = 9,
    CLOSE_REACH = 28,
    PAD_SHORT_SIDE_SHARE = 9,
    PAD_SMALLEST_KEY = 48,
    PAD_LABEL_SHARE = 6,
};

static int stage_requested_w, stage_requested_h;
static Rect grow_outline;
static int growing;

void plat_use_touch_screen(int width, int height) {
    stage_requested_w = width;
    stage_requested_h = height;
}

static int desk_caption_height(const HostWin *hw);
static void desk_layout(int mac_w, int mac_h);
static int desk_bar_shown(void);
static int desk_bar_press(int px, int py);
static void desk_hover(int x, int y);
static void draw_desk_bar(void);
static void draw_desk_frame(HostWin *hw, int active);
static void draw_backdrop(void);
static void draw_dock_columns(void);
static int has_playfield(void);
static SDL_Rect bar_rect(void);
static SDL_Rect picture_rect(void);
static int needs_glow(void);
static void make_glow(void);
static void draw_picture_surround(void);
static void draw_vintage(void);
static void copy_to_stage(HostWin *hw, SDL_Rect dst);
static void draw_notices(void);
static void drop_glow(void);
static void update_notices(void);
static int bar_metrics(WindowMetrics *m);
static void desk_remember_window(void);
static void forget_desk_textures(void);
static void sharp_scale(HostWin *hw);
static const RtDock *dock_of(const HostWin *hw);
static int docking;

static HostWin *host_of(uint32_t macw) {
    for (int i = 0; i < MAXHOST; i++)
        if (hosts[i].window && hosts[i].macw == macw) return &hosts[i];
    return NULL;
}

static uint32_t next_mac_window(uint32_t w) { return w ? RD32(w + W_NEXT) : RD32(LM_WindowList); }

static HostWin *stage_shown_host(uint32_t macw) {
    HostWin *hw = host_of(macw);
    return hw && hw->visible && hw->pw > 0 && hw->ph > 0 ? hw : NULL;
}

static int stage_menu_bar_covered(void) {
    for (int i = 0; i < MAXHOST; i++)
        if (hosts[i].window && hosts[i].visible && wm_content_global(hosts[i].macw).top < MBAR_H) return 1;
    return 0;
}

static int stage_first_row(void) { return stage.content.top - MBAR_H; }

static int pad_shown(const PadKey *k) { return pad_open || k->kind == PAD_KEYBOARD || k->kind == PAD_POINTER || k->kind == PAD_MORE; }

static void place_pad_panel(PadPanel panel, int x, int y, int narrow) {
    int gap = pad_key_size / 12;
    for (int i = 0; i < PAD_KEYS; i++) {
        PadKey *k = &pad_keys[i];
        if (k->panel != panel) continue;
        k->shown = pad_shown(k);
        int col = narrow ? 0 : k->col, row = narrow ? k->narrow_row : k->row, span = narrow ? 1 : k->span;
        k->rect = (SDL_Rect){x + col * pad_key_size + gap, y + row * pad_key_size + gap, span * pad_key_size - 2 * gap,
                             pad_key_size - 2 * gap};
    }
}

static void stage_layout(void) {
    int mac_w = display_initialized() ? display_width() : screen_w, mac_h = display_initialized() ? display_height() : screen_h;
    if (desk_open) {
        desk_layout(mac_w, mac_h);
        return;
    }
    stage.content = mkrect(stage_menu_bar_covered() ? 0 : MBAR_H, 0, mac_h, mac_w);
    stage.pw = mac_w;
    stage.ph = mac_h - stage.content.top;
    int rows = stage.ph + MBAR_H, w = 0, h = 0;
    SDL_GetWindowSize(stage.window, &w, &h);
    if (w < 1 || h < 1) return;
    int short_side = w < h ? w : h;
    pad_key_size = short_side / PAD_SHORT_SIDE_SHARE;
    if (pad_key_size < PAD_SMALLEST_KEY) pad_key_size = PAD_SMALLEST_KEY;
    int wide_panel = PANEL_COLS * pad_key_size;
    if (w >= h) {
        int side = (w - (int)((double)h * mac_w / rows)) / 2;
        int narrow = side < wide_panel, panel = narrow ? pad_key_size : wide_panel;
        int spare = w - (int)((double)h * mac_w / rows);
        int left = pad_open || spare >= 2 * panel ? panel : 0;
        view.area = (SDL_Rect){left, 0, w - left - panel, h};
        place_pad_panel(PANEL_RIGHT, w - panel, 0, narrow);
        place_pad_panel(PANEL_LEFT, 0, h - (narrow ? PANEL_ROWS + 2 : PANEL_ROWS) * pad_key_size, narrow);
    } else {
        int panel = PANEL_ROWS * pad_key_size, stage_h = (int)((double)w * rows / mac_w);
        if (stage_h > h - panel) stage_h = h - panel;
        view.area = (SDL_Rect){0, 0, w, stage_h};
        place_pad_panel(PANEL_RIGHT, w - wide_panel, stage_h, 0);
        place_pad_panel(PANEL_LEFT, 0, stage_h, 0);
    }
    double sx = (double)view.area.w / mac_w, sy = (double)view.area.h / rows;
    view.fit = sx < sy ? sx : sy;
    view.scale = view.fit * view.zoom;
    double room_x = (mac_w * view.scale - view.area.w) / 2, room_y = (rows * view.scale - view.area.h) / 2;
    if (room_x < 0) room_x = 0;
    if (room_y < 0) room_y = 0;
    if (view.pan_x > room_x) view.pan_x = room_x;
    if (view.pan_x < -room_x) view.pan_x = -room_x;
    if (view.pan_y > room_y) view.pan_y = room_y;
    if (view.pan_y < -room_y) view.pan_y = -room_y;
    view.x = view.area.x + (view.area.w - mac_w * view.scale) / 2 + view.pan_x;
    view.y = view.area.y + (view.area.h - rows * view.scale) / 2 + view.pan_y;
}

static int stage_metrics(const HostWin *hw, WindowMetrics *m) {
    stage_layout();
    if (hw->pw <= 0 || hw->ph <= 0 || view.scale <= 0) return 0;
    if (hw == &stage && desk_open) return bar_metrics(m);
    m->bar = hw == &stage ? MBAR_H : 0;
    m->tw = hw->pw;
    m->th = hw->ph + m->bar;
    m->sx = m->sy = view.scale;
    m->offx = pixel_of(view.x + hw->content.left * view.scale);
    m->offy = pixel_of(view.y + (hw->content.top - m->bar - stage_first_row()) * view.scale);
    m->dw = pixel_of(view.x + (hw->content.left + m->tw) * view.scale) - m->offx;
    m->dh = pixel_of(view.y + (hw->content.top + hw->ph - stage_first_row()) * view.scale) - m->offy;
    return 1;
}

static SDL_Rect stage_pixels(Rect r) {
    int x0 = pixel_of(view.x + r.left * view.scale), x1 = pixel_of(view.x + r.right * view.scale);
    int y0 = pixel_of(view.y + (r.top - stage_first_row()) * view.scale);
    int y1 = pixel_of(view.y + (r.bottom - stage_first_row()) * view.scale);
    return (SDL_Rect){x0, y0, x1 - x0, y1 - y0};
}

static void stage_fill(Rect r, uint32_t rgb) {
    SDL_Rect px = stage_pixels(r);
    SDL_SetRenderDrawColor(stage.renderer, (Uint8)(rgb >> 16), (Uint8)(rgb >> 8), (Uint8)rgb, 255);
    SDL_RenderFillRect(stage.renderer, &px);
}

static void stage_outline(Rect r, int width, uint32_t rgb) {
    stage_fill(mkrect(r.top, r.left, r.top + width, r.right), rgb);
    stage_fill(mkrect(r.bottom - width, r.left, r.bottom, r.right), rgb);
    stage_fill(mkrect(r.top, r.left, r.bottom, r.left + width), rgb);
    stage_fill(mkrect(r.top, r.right - width, r.bottom, r.right), rgb);
}

static Rect rect_around(Rect r, int by) { return mkrect(r.top - by, r.left - by, r.bottom + by, r.right + by); }

typedef enum { FRAME_NONE, FRAME_DIALOG, FRAME_PLAIN, FRAME_SHADOW, FRAME_TITLED } FrameStyle;

static FrameStyle frame_style(const HostWin *hw) {
    if (hw->fullscreen) return FRAME_NONE;
    switch (hw->proc) {
    case 1: return FRAME_DIALOG;
    case 2: return FRAME_PLAIN;
    case 3: return FRAME_SHADOW;
    default: return FRAME_TITLED;
    }
}

static Rect caption_rect(const HostWin *hw) {
    Rect c = hw->content;
    return mkrect(c.top - (desk_themed() ? desk_caption_height(hw) : CAPTION_H), c.left, c.top, c.right);
}

static int close_box_at(const HostWin *hw, Point p) {
    if (!hw->go_away) return 0;
    Rect c = caption_rect(hw);
    return desk_themed() ? p.h >= c.right - (c.bottom - c.top) - 2 : p.h < c.left + CLOSE_REACH;
}

static SDL_Texture *stage_texture(const uint32_t *pixels, int w, int h) {
    SDL_Texture *t = SDL_CreateTexture(stage.renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
    if (!t) return NULL;
    SDL_UpdateTexture(t, NULL, pixels, w * 4);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_NONE);
    return t;
}

static void draw_caption(HostWin *hw, int active) {
    int w = hw->content.right - hw->content.left, h = CAPTION_H;
    if (w <= 0) return;
    if (hw->caption && (hw->caption_w != w || hw->caption_active != active || strcmp(hw->caption_title, hw->title))) {
        SDL_DestroyTexture(hw->caption);
        hw->caption = NULL;
    }
    if (!hw->caption) {
        uint32_t *buf = (uint32_t *)malloc(sizeof(uint32_t) * (size_t)w * (size_t)h);
        if (!buf) return;
        buf_fill(buf, w, h, 0, 0, w, h, 0xFFFFFFFFu);
        for (int y = 3; active && y < h - 3; y += 2) buf_fill(buf, w, h, 1, y, w - 1, y + 1, 0xFF000000u);
        if (active && hw->go_away) {
            int x = CLOSE_BOX_LEFT, y = (h - CLOSE_BOX) / 2;
            buf_fill(buf, w, h, x - 1, y, x + CLOSE_BOX + 1, y + CLOSE_BOX, 0xFFFFFFFFu);
            buf_fill(buf, w, h, x, y, x + CLOSE_BOX, y + CLOSE_BOX, 0xFF000000u);
            buf_fill(buf, w, h, x + 1, y + 1, x + CLOSE_BOX - 1, y + CLOSE_BOX - 1, 0xFFFFFFFFu);
        }
        int len = (int)strlen(hw->title), tw = text_width(0, 12, 0, (const uint8_t *)hw->title, len);
        int tx = (w - tw) / 2;
        if (len) buf_fill(buf, w, h, tx - 6, 0, tx + tw + 6, h, 0xFFFFFFFFu);
        buf_draw_text(buf, w, h, tx, 13, (const uint8_t *)hw->title, len, 0, 12, 0, active ? 0xFF000000u : 0xFF808080u);
        hw->caption = stage_texture(buf, w, h);
        free(buf);
        hw->caption_w = w;
        hw->caption_active = active;
        snprintf(hw->caption_title, sizeof hw->caption_title, "%s", hw->title);
    }
    SDL_Rect dst = stage_pixels(caption_rect(hw));
    if (hw->caption) SDL_RenderCopy(stage.renderer, hw->caption, NULL, &dst);
}

static void draw_frame(HostWin *hw, int active) {
    Rect c = hw->content;
    switch (frame_style(hw)) {
    case FRAME_NONE:
        break;
    case FRAME_DIALOG:
        stage_fill(rect_around(c, 8), 0x000000);
        stage_fill(rect_around(c, 7), 0xFFFFFF);
        stage_outline(rect_around(c, 5), 2, 0x000000);
        break;
    case FRAME_SHADOW:
        stage_fill(mkrect(c.top + 2, c.left + 2, c.bottom + 3, c.right + 3), 0x000000);
        stage_fill(rect_around(c, 1), 0x000000);
        break;
    case FRAME_PLAIN:
        stage_fill(rect_around(c, 1), 0x000000);
        break;
    case FRAME_TITLED:
        stage_fill(mkrect(c.top - CAPTION_H, c.left + 1, c.bottom + 2, c.right + 2), 0x000000);
        stage_fill(mkrect(c.top - CAPTION_H - 1, c.left - 1, c.bottom + 1, c.right + 1), 0x000000);
        draw_caption(hw, active);
        stage_fill(mkrect(c.top - 1, c.left, c.top, c.right), 0x000000);
        break;
    }
}

static void draw_bar(void) {
    if (desk_open && !desk_bar_shown()) return;
    if (desk_themed()) {
        draw_desk_bar();
        return;
    }
    WindowMetrics m;
    if (!stage_metrics(&stage, &m) || !ensure_texture(&stage, stage.pw, MBAR_H)) return;
    if (menu_dirty) rebuild_menubar();
    uint32_t *buf = (uint32_t *)malloc(sizeof(uint32_t) * (size_t)stage.pw * MBAR_H);
    if (!buf) return;
    draw_bar_pixels(buf, stage.pw);
    SDL_UpdateTexture(stage.texture, NULL, buf, stage.pw * 4);
    free(buf);
    int top = stage_first_row();
    SDL_Rect dst = desk_open ? bar_rect() : stage_pixels(mkrect(top, 0, top + MBAR_H, stage.pw));
    SDL_RenderCopy(stage.renderer, stage.texture, NULL, &dst);
}

enum { CURSOR_SIDE = 16, CURSOR_BYTES = 68, CURSOR_MASK = 32, CURSOR_HOT = 64 };

static void draw_pointer(void) {
    if (desk_open || !pointer_mode || qd_cursor_level() > 0) return;
    uint32_t h = qd_cursor_handle(), p = h ? deref(h) : 0;
    if (!p || mm_handle_size(h) < CURSOR_BYTES) return;
    Point hot = rd_pt(p + CURSOR_HOT);
    double left = pointer_x - hot.h * view.scale, top = pointer_y - hot.v * view.scale;
    for (int y = 0; y < CURSOR_SIDE; y++) {
        unsigned data = RD16(p + 2 * y), mask = RD16(p + CURSOR_MASK + 2 * y);
        for (int x = 0; x < CURSOR_SIDE; x++) {
            unsigned bit = 0x8000u >> x;
            if (!((data | mask) & bit)) continue;
            int x0 = pixel_of(left + x * view.scale), y0 = pixel_of(top + y * view.scale);
            SDL_Rect px = {x0, y0, pixel_of(left + (x + 1) * view.scale) - x0, pixel_of(top + (y + 1) * view.scale) - y0};
            Uint8 shade = data & bit ? 0 : 255;
            SDL_SetRenderDrawColor(stage.renderer, shade, shade, shade, 255);
            SDL_RenderFillRect(stage.renderer, &px);
        }
    }
}

static void draw_arrow(uint32_t *buf, int w, int h, SDL_Scancode sc, uint32_t argb) {
    int size = (w < h ? w : h) / 2;
    for (int along = 0; along < size; along++) {
        int half = along / 2 + 1, cx = w / 2, cy = h / 2, at = along - size / 2;
        if (sc == SDL_SCANCODE_UP) buf_fill(buf, w, h, cx - half, cy + at, cx + half, cy + at + 1, argb);
        if (sc == SDL_SCANCODE_DOWN) buf_fill(buf, w, h, cx - half, cy - at, cx + half, cy - at + 1, argb);
        if (sc == SDL_SCANCODE_LEFT) buf_fill(buf, w, h, cx + at, cy - half, cx + at + 1, cy + half, argb);
        if (sc == SDL_SCANCODE_RIGHT) buf_fill(buf, w, h, cx - at, cy - half, cx - at + 1, cy + half, argb);
    }
}

static void draw_pad_key(PadKey *k) {
    int w = k->rect.w, h = k->rect.h, lit = pad_key_lit(k);
    if (w <= 0 || h <= 0) return;
    if (k->texture && (k->texture_w != w || k->texture_h != h || k->texture_lit != lit)) {
        SDL_DestroyTexture(k->texture);
        k->texture = NULL;
    }
    if (!k->texture) {
        uint32_t *buf = (uint32_t *)malloc(sizeof(uint32_t) * (size_t)w * (size_t)h);
        if (!buf) return;
        uint32_t ink = lit ? 0xFF101010u : 0xFFE0E0E0u, edge = pad_key_size > 80 ? 3 : 1;
        buf_fill(buf, w, h, 0, 0, w, h, 0xFF808080u);
        buf_fill(buf, w, h, edge, edge, w - edge, h - edge, lit ? 0xFFE0E0E0u : 0xFF303030u);
        if (k->label) {
            int len = (int)strlen(k->label), size = pad_key_size / PAD_LABEL_SHARE;
            int tw = text_width(21, size, 0, (const uint8_t *)k->label, len);
            buf_draw_text(buf, w, h, (w - tw) / 2, h / 2 + size / 3, (const uint8_t *)k->label, len, 21, size, 0, ink);
        } else {
            draw_arrow(buf, w, h, k->sc, ink);
        }
        k->texture = stage_texture(buf, w, h);
        free(buf);
        k->texture_w = w;
        k->texture_h = h;
        k->texture_lit = lit;
    }
    if (k->texture) SDL_RenderCopy(stage.renderer, k->texture, NULL, &k->rect);
}

static void draw_stage(void) {
    if (!stage.renderer) return;
    stage_layout();
    HostWin *shown[MAXHOST];
    int n = 0;
    for (uint32_t w = next_mac_window(0); w && n < MAXHOST; w = next_mac_window(w)) {
        HostWin *hw = stage_shown_host(w);
        if (!hw || ((hw->dirty || !hw->texture) && refresh_window_texture(hw, 0) == TEXTURE_FAILED)) continue;
        hw->dirty = 0;
        if (desk_open) sharp_scale(hw);
        shown[n++] = hw;
    }
    if (needs_glow()) make_glow();
    SDL_RenderSetClipRect(stage.renderer, NULL);
    SDL_SetRenderDrawColor(stage.renderer, 0, 0, 0, 255);
    SDL_RenderClear(stage.renderer);
    int top = stage_first_row();
    Rect whole = mkrect(top, 0, stage.content.bottom, stage.content.right);
    SDL_Rect clip = desk_themed() || has_playfield() ? view.area : stage_pixels(whole);
    SDL_IntersectRect(&clip, &view.area, &clip);
    SDL_RenderSetClipRect(stage.renderer, &clip);
    if (desk_themed() || has_playfield()) {
        draw_backdrop();
        if (docking) draw_dock_columns();
    } else {
        stage_fill(whole, STAGE_GREY);
    }
    if (has_playfield()) {
        draw_picture_surround();
        SDL_Rect picture = picture_rect();
        SDL_IntersectRect(&picture, &clip, &picture);
        SDL_RenderSetClipRect(stage.renderer, &picture);
    }
    for (int i = n - 1; i >= 0; i--) {
        HostWin *hw = shown[i];
        WindowMetrics m;
        if (!stage_metrics(hw, &m)) continue;
        if (desk_themed()) draw_desk_frame(hw, i == 0);
        else draw_frame(hw, i == 0);
        SDL_Rect dst = {m.offx, m.offy, m.dw, m.dh};
        copy_to_stage(hw, dst);
    }
    if (desk_open) draw_vintage();
    SDL_RenderSetClipRect(stage.renderer, &clip);
    if (growing) stage_outline(grow_outline, 1, 0x000000);
    draw_bar();
    draw_notices();
    draw_pointer();
    SDL_RenderSetClipRect(stage.renderer, NULL);
    for (int i = 0; !desk_open && i < PAD_KEYS; i++)
        if (pad_keys[i].shown) draw_pad_key(&pad_keys[i]);
}

enum { SURFACE_SETTLE_MS = 1500, SETTLE_FRAME_MS = 50 };
static Uint32 surface_changed_ms;
static int surface_settling;

static void surface_changed(void) {
    stage.dirty = surface_settling = 1;
    surface_changed_ms = SDL_GetTicks();
}

static int settling_frame_due(void) {
    if (!surface_settling) return 0;
    if (SDL_GetTicks() - surface_changed_ms >= SURFACE_SETTLE_MS) {
        surface_settling = 0;
        return 1;
    }
    return plat_uptime_ms() - last_present_ms >= SETTLE_FRAME_MS;
}

static void present_stage(void) {
    update_notices();
    int changed = stage.dirty || settling_frame_due();
    for (int i = 0; i < MAXHOST; i++) {
        HostWin *hw = &hosts[i];
        if (!hw->window || !hw->visible || !hw->dirty) continue;
        changed |= refresh_window_texture(hw, 0) == TEXTURE_CHANGED;
        hw->dirty = 0;
    }
    if (!changed) return;
    stage.dirty = 0;
    Uint32 started = SDL_GetTicks();
    draw_stage();
    save_hostshot(stage.renderer);
    SDL_RenderFlush(stage.renderer);
    frame_cost_ms = SDL_GetTicks() - started;
    SDL_RenderPresent(stage.renderer);
    last_present_ms = plat_uptime_ms();
}

static void drop_window_textures(HostWin *hw) {
    if (hw->texture) SDL_DestroyTexture(hw->texture);
    if (hw->caption) SDL_DestroyTexture(hw->caption);
    if (hw->sharp) SDL_DestroyTexture(hw->sharp);
    if (hw->redrawn) SDL_DestroyTexture(hw->redrawn);
    hw->texture = hw->caption = hw->sharp = hw->redrawn = hw->drawn = NULL;
    hw->texw = hw->texh = 0;
    hw->dirty = hw->redo = 1;
}

static void drop_stage_textures(void) {
    for (int i = 0; i < MAXHOST; i++)
        if (hosts[i].window) drop_window_textures(&hosts[i]);
    drop_window_textures(&stage);
    forget_desk_textures();
    for (int i = 0; i < PAD_KEYS; i++) {
        if (pad_keys[i].texture) SDL_DestroyTexture(pad_keys[i].texture);
        pad_keys[i].texture = NULL;
    }
}

static int SDLCALL rest_in_background(void *unused, SDL_Event *ev) {
    static double left_ms;
    if (ev->type == SDL_APP_DIDENTERBACKGROUND) {
        left_ms = host_uptime_ms();
        rsrc_keep_app_changes();
    }
    if (ev->type == SDL_APP_DIDENTERFOREGROUND && left_ms > 0) {
        host_t0_ms += host_uptime_ms() - left_ms;
        left_ms = 0;
    }
    return 0;
}

static void stage_hints(void) {
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
}

static void stage_open(void) {
    char title[1024];
    mac_to_utf8(rt_game.name, title, sizeof title);
    Uint32 flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_SHOWN;
#ifdef __ANDROID__
    flags |= SDL_WINDOW_FULLSCREEN;
#endif
    stage.window = SDL_CreateWindow(title, SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, stage_requested_w, stage_requested_h, flags);
    if (!stage.window) rt_fatal("cannot create an SDL window: %s", SDL_GetError());
    stage.renderer = SDL_CreateRenderer(stage.window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!stage.renderer) stage.renderer = SDL_CreateRenderer(stage.window, -1, SDL_RENDERER_ACCELERATED);
    if (!stage.renderer) stage.renderer = SDL_CreateRenderer(stage.window, -1, 0);
    if (!stage.renderer) rt_fatal("cannot create an SDL renderer: %s", SDL_GetError());
    stage.enabled = stage.visible = stage.dirty = 1;
    SDL_AddEventWatch(rest_in_background, NULL);
    raise_keyboard(0);
    stage_layout();
    pointer_to(view.x + stage.pw * view.scale / 2, view.y + stage.ph * view.scale / 2);
}

static void stage_close(void) {
    if (!stage.window) return;
    drop_stage_textures();
    SDL_DestroyRenderer(stage.renderer);
    SDL_DestroyWindow(stage.window);
    memset(&stage, 0, sizeof stage);
    desk_open = 0;
}

static HostWin *stage_window_at(Point p, int *on_caption) {
    for (uint32_t w = next_mac_window(0); w; w = next_mac_window(w)) {
        HostWin *hw = stage_shown_host(w);
        if (!hw) continue;
        *on_caption = frame_style(hw) == FRAME_TITLED && pt_in_rect(p, caption_rect(hw));
        if (*on_caption || pt_in_rect(p, hw->content)) return hw;
    }
    return NULL;
}

static void stage_drag(HostWin *hw) {
    Point start = mouse;
    Rect from = hw->content;
    int done = 0;
    while (!done) {
        SDL_Event ev;
        while (!done && tracking_event(&ev, TOUCH_POLL_MS)) {
            if (ev.type == SDL_MOUSEMOTION) update_mouse_for(&stage, ev.motion.x, ev.motion.y);
            else if (ev.type == SDL_MOUSEBUTTONUP && ev.button.button == SDL_BUTTON_LEFT) done = 1;
            else if (ev.type == SDL_QUIT || ev.type == SDL_APP_DIDENTERBACKGROUND) done = 1;
        }
        int h = from.left + mouse.h - start.h, v = from.top + mouse.v - start.v;
        int highest = MBAR_H + (caption_rect(hw).bottom - caption_rect(hw).top) + 1;
        if (v < highest) v = highest;
        if (h != hw->content.left || v != hw->content.top) {
            hw->content = rect_offset(hw->content, h - hw->content.left, v - hw->content.top);
            wm_host_moved(hw->macw, h, v);
            stage.dirty = 1;
        }
        present_stage();
    }
}

static int stage_track_grow(HostWin *hw, int *width, int *height) {
    Point start = mouse;
    int done = 0, cancelled = 0;
    growing = 1;
    while (!done && !cancelled) {
        SDL_Event ev;
        while (!done && tracking_event(&ev, TOUCH_POLL_MS)) {
            if (ev.type == SDL_MOUSEMOTION) update_mouse_for(&stage, ev.motion.x, ev.motion.y);
            if (ev.type == SDL_MOUSEBUTTONUP && ev.button.button == SDL_BUTTON_LEFT) done = 1;
            if (ev.type == SDL_KEYDOWN && ev.key.keysym.scancode == SDL_SCANCODE_ESCAPE) cancelled = 1;
            if (ev.type == SDL_QUIT) cancelled = 1;
        }
        if (!pointer_held) done = 1;
        grow_outline = hw->content;
        grow_outline.right = (int16_t)(grow_outline.right + mouse.h - start.h);
        grow_outline.bottom = (int16_t)(grow_outline.bottom + mouse.v - start.v);
        stage.dirty = 1;
        present_stage();
    }
    growing = 0;
    button = 0;
    int w = hw->pw + mouse.h - start.h, h = hw->ph + mouse.v - start.v;
    if (cancelled || (w == hw->pw && h == hw->ph)) return 0;
    *width = w < 1 ? 1 : w;
    *height = h < 1 ? 1 : h;
    return 1;
}

static void stage_mouse_down(int px, int py) {
    WindowMetrics m;
    if (!stage_metrics(&stage, &m)) return;
    int row = floor_d((py - m.offy) / m.sy), col = floor_d((px - m.offx) / m.sx);
    if (desk_open && desk_bar_press(px, py)) return;
    if (row >= 0 && row < MBAR_H && (!desk_open || desk_bar_shown())) {
        if (menu_dirty) rebuild_menubar();
        int idx = menu_bar_entry_at_x(col);
        if (idx >= 0) menu_bar_track(&stage, idx, px, py);
        return;
    }
    update_mouse_for(&stage, px, py);
    int on_caption = 0;
    HostWin *hw = stage_window_at(mouse, &on_caption);
    if (hw && !hw->enabled) return;
    if (hw) {
        active_id = host_id(hw);
        wm_host_activated(hw->macw);
        stage.dirty = 1;
    }
    if (on_caption) {
        if (close_box_at(hw, mouse)) request_close(hw);
        else if (!dock_of(hw)) stage_drag(hw);
        return;
    }
    button = 1;
    push_full(evMouseDown, 0, plat_modifiers() & ~modBtnState, mouse, hw ? hw->macw : 0, 0, 0);
}

static int stage_handles(const SDL_Event *ev) {
    switch (ev->type) {
    case SDL_WINDOWEVENT:
        if (desk_open && ev->window.event == SDL_WINDOWEVENT_CLOSE) return 0;
        surface_changed();
        if (desk_open) desk_remember_window();
        return 1;
    case SDL_RENDER_DEVICE_RESET:
        drop_stage_textures();
        return 1;
    case SDL_RENDER_TARGETS_RESET:
        drop_glow();
        for (int i = 0; i < MAXHOST; i++) hosts[i].sharp_stale = 1;
        surface_changed();
        return 1;
    case SDL_MOUSEMOTION:
        update_mouse_for(&stage, ev->motion.x, ev->motion.y);
        if (desk_open) desk_hover(ev->motion.x, ev->motion.y);
        return 1;
    case SDL_MOUSEBUTTONDOWN:
        if (ev->button.button == SDL_BUTTON_LEFT) stage_mouse_down(ev->button.x, ev->button.y);
        return 1;
    case SDL_MOUSEBUTTONUP:
        if (ev->button.button != SDL_BUTTON_LEFT) return 1;
        update_mouse_for(&stage, ev->button.x, ev->button.y);
        if (button) {
            button = 0;
            push_event(evMouseUp, 0, plat_modifiers());
        }
        return 1;
    default:
        return 0;
    }
}
