enum {
    SNUG_MARGIN = 8,
    AMBIENT_MARGIN_PERCENT = 6,
    GLOW_STEPS = 7,
    GLOW_BRIGHTNESS = 150,
    PICTURE_SHADOW_ALPHA = 190,
    PICTURE_SHADOW_BLUR = 16,
    BLOOM_ALPHA = 78,
    ALT_ALONE_MS = 400,
};

static const char *const framing_names[] = {"Fill the screen", "Ambient frame", "Whole Mac screen"};
static const char *const tone_names[] = {"Original", "Macintosh display", "Vivid"};
static const char *const look_names[] = {"Modern", "System 7"};


static int has_playfield(void) { return desk_open && rt_game.playfield.right > 0; }

static int desk_choice(const char *key) { return desk_open && setting_is_known(key) ? setting_value(key) : 0; }

static int desk_bar_hides(void) { return stage_menu_bar_covered() || (has_playfield() && setting_value("video.fullscreen")); }

static int bar_px(double units) {
    int px = pixel_of(units * bar_at.scale);
    return px < 1 ? 1 : px;
}

static SDL_Rect bar_rect(void) {
    return (SDL_Rect){has_playfield() ? 0 : pixel_of(bar_at.x), pixel_of(bar_at.y),
                      has_playfield() ? view.area.w : pixel_of(stage.pw * bar_at.scale), bar_px(MBAR_H)};
}

static double bar_scale_for(int h) {
    enum { COMFORTABLE_ROWS = 720, QUARTERS = 4 };
    double chosen = interface_factors[setting_value("video.interface_size")];
    if (chosen > 0) return chosen;
    double fit = floor((double)h / COMFORTABLE_ROWS * QUARTERS + 0.1) / QUARTERS;
    return fit < 1 ? 1 : fit;
}

static Rect joined(Rect a, Rect b) {
    return mkrect(a.top < b.top ? a.top : b.top, a.left < b.left ? a.left : b.left, a.bottom > b.bottom ? a.bottom : b.bottom,
                  a.right > b.right ? a.right : b.right);
}

static Rect overlap(Rect a, Rect b) {
    Rect r = mkrect(a.top > b.top ? a.top : b.top, a.left > b.left ? a.left : b.left, a.bottom < b.bottom ? a.bottom : b.bottom,
                    a.right < b.right ? a.right : b.right);
    return r.right > r.left && r.bottom > r.top ? r : mkrect(0, 0, 0, 0);
}

static int covers(Rect outer, Rect r) {
    return r.top >= outer.top && r.left >= outer.left && r.bottom <= outer.bottom && r.right <= outer.right;
}

static Rect part_to_show(void) {
    const RtPlayfield *p = &rt_game.playfield;
    if (setting_value("video.framing") == FRAMING_SCREEN) return stage.content;
    const Rect playfield = mkrect(p->top, p->left, p->bottom, p->right);
    Rect part = playfield;
    for (int i = 0; i < MAXHOST; i++) {
        HostWin *hw = &hosts[i];
        if (!hw->window || !hw->visible || hw->fullscreen || hw->pw <= 0 || covers(hw->content, playfield)) continue;
        Rect whole = hw->content;
        if (frame_style(hw) == FRAME_TITLED) whole.top = caption_rect(hw).top;
        if (covers(playfield, whole)) continue;
        part = joined(part, rect_around(whole, SNUG_MARGIN));
    }
    return overlap(part, stage.content);
}

static void playfield_layout(int mac_w, int mac_h) {
    int w = 0, h = 0;
    SDL_GetRendererOutputSize(stage.renderer, &w, &h);
    if (w < 1 || h < 1) return;
    double ui = bar_scale_for(h);
    if (ui != bar_at.scale || w != desk_last_w || h != desk_last_h) menu_dirty = 1;
    desk_last_w = w;
    desk_last_h = h;
    bar_at = (BarView){ui, 0, 0};
    stage.content = mkrect(MBAR_H, 0, mac_h, mac_w);
    stage.pw = (int)(w / ui);
    stage.ph = (int)(h / ui) - MBAR_H;
    picture_part = part_to_show();
    int top = desk_bar_hides() ? 0 : bar_px(MBAR_H), room_w = w, room_h = h - top;
    if (setting_value("video.framing") == FRAMING_AMBIENT) {
        room_h -= 2 * (room_h * AMBIENT_MARGIN_PERCENT / 100);
        room_w -= 2 * (room_h * AMBIENT_MARGIN_PERCENT / 100);
    }
    int part_w = picture_part.right - picture_part.left, part_h = picture_part.bottom - picture_part.top;
    double sx = (double)room_w / part_w, sy = (double)room_h / part_h, fit = sx < sy ? sx : sy;
    if (setting_value("video.filter") == FILTER_PIXEL_PERFECT && fit > 1) fit = (int)fit;
    view.area = (SDL_Rect){0, 0, w, h};
    view.fit = view.scale = fit;
    view.x = (int)((w - part_w * fit) / 2) - picture_part.left * fit;
    view.y = top + (int)((h - top - part_h * fit) / 2) - picture_part.top * fit;
}

static int bar_metrics(WindowMetrics *m) {
    m->bar = MBAR_H;
    m->tw = stage.pw;
    m->th = stage.ph + MBAR_H;
    m->sx = m->sy = bar_at.scale;
    m->offx = pixel_of(bar_at.x);
    m->offy = pixel_of(bar_at.y);
    m->dw = pixel_of(m->tw * bar_at.scale);
    m->dh = pixel_of(m->th * bar_at.scale);
    return 1;
}

static void mouse_from_view(int px, int py) {
    Rect limits = has_playfield() ? picture_part : mkrect(0, 0, stage.content.bottom, stage.content.right);
    int x = floor_d((px - view.x) / view.scale), y = floor_d((py - view.y) / view.scale);
    if (x < limits.left) x = limits.left;
    if (x >= limits.right) x = limits.right - 1;
    if (y < limits.top) y = limits.top;
    if (y >= limits.bottom) y = limits.bottom - 1;
    mouse.h = (int16_t)x;
    mouse.v = (int16_t)y;
}

static SDL_Rect snug_window(SDL_Rect room) {
    const RtPlayfield *p = &rt_game.playfield;
    double bar = MBAR_H * bar_scale_for(room.h), aspect = (double)(p->right - p->left) / (p->bottom - p->top);
    double picture_h = room.h - bar;
    if (picture_h * aspect > room.w) picture_h = room.w / aspect;
    return (SDL_Rect){SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, pixel_of(picture_h * aspect), pixel_of(picture_h + bar)};
}

static int keeps_plain(void) { return desk_choice("video.filter") == FILTER_REDRAWN; }

static void keep_plain(HostWin *hw, Rect band, const uint32_t *argb) {
    if (!keeps_plain()) return;
    int size = hw->pw * hw->ph, width = band.right - band.left;
    if (size > hw->plain_cap) {
        free(hw->plain);
        hw->plain = (uint32_t *)calloc((size_t)size, sizeof *hw->plain);
        hw->plain_cap = hw->plain ? size : 0;
    }
    if (!hw->plain) return;
    for (int y = band.top; y < band.bottom; y++)
        memcpy(hw->plain + (size_t)y * (size_t)hw->pw + band.left, argb + (size_t)(y - band.top) * (size_t)width, (size_t)width * 4);
    hw->stale_part = hw->stale_part.right ? joined(hw->stale_part, band) : band;
}

static int largest_texture_side(void) {
    enum { SAFE_SIDE = 4096 };
    SDL_RendererInfo info;
    if (SDL_GetRendererInfo(stage.renderer, &info) != 0 || info.max_texture_width <= 0) return SAFE_SIDE;
    return info.max_texture_width < info.max_texture_height ? info.max_texture_width : info.max_texture_height;
}

static int same_rect(Rect a, Rect b) { return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom; }

static int redrawn_texture(HostWin *hw) {
#if SDL_VERSION_ATLEAST(2, 0, 12)
    Rect whole = mkrect(0, 0, hw->ph, hw->pw), area = whole;
    if (has_playfield()) area = overlap(whole, rect_offset(picture_part, -hw->content.left, -hw->content.top));
    int w = area.right - area.left, h = area.bottom - area.top, times = redraw_times_for(view.scale);
    while (times > REDRAW_LEAST && (w > h ? w : h) * times > largest_texture_side()) times--;
    if (!hw->plain || w <= 0 || h <= 0 || (w > h ? w : h) * times > largest_texture_side()) return 0;
    if (!hw->redrawn || hw->redrawn_times != times || !same_rect(hw->redrawn_area, area)) {
        if (hw->redrawn) SDL_DestroyTexture(hw->redrawn);
        hw->redrawn = SDL_CreateTexture(stage.renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w * times, h * times);
        if (!hw->redrawn) return 0;
        SDL_SetTextureBlendMode(hw->redrawn, SDL_BLENDMODE_NONE);
        hw->redrawn_times = times;
        hw->redrawn_area = area;
        hw->stale_part = whole;
    }
    SDL_SetTextureScaleMode(hw->redrawn, view.scale == times ? SDL_ScaleModeNearest : SDL_ScaleModeLinear);
    if (hw->stale_part.right) {
        RedrawPart reach = redraw_reach((RedrawPart){hw->stale_part.left, hw->stale_part.top, hw->stale_part.right, hw->stale_part.bottom}, hw->pw, hw->ph);
        Rect part = overlap(mkrect(reach.top, reach.left, reach.bottom, reach.right), area);
        int part_w = part.right - part.left, part_h = part.bottom - part.top;
        uint32_t *out = part_w > 0 ? (uint32_t *)malloc((size_t)(part_w * times) * (size_t)(part_h * times) * 4) : NULL;
        if (part_w > 0 && !out) return 0;
        if (out) {
            SDL_Rect dst = {(part.left - area.left) * times, (part.top - area.top) * times, part_w * times, part_h * times};
            redraw_part(hw->plain, hw->pw, hw->ph, times, (RedrawPart){part.left, part.top, part.right, part.bottom}, out);
            SDL_UpdateTexture(hw->redrawn, &dst, out, dst.w * 4);
            free(out);
        }
        hw->stale_part = mkrect(0, 0, 0, 0);
    }
    hw->drawn = hw->redrawn;
    return 1;
#else
    (void)hw;
    return 0;
#endif
}

static void copy_to_stage(HostWin *hw, SDL_Rect dst) {
    if (hw->drawn == hw->redrawn && hw->redrawn) dst = stage_pixels(rect_offset(hw->redrawn_area, hw->content.left, hw->content.top));
    SDL_RenderCopy(stage.renderer, desk_open ? hw->drawn : hw->texture, NULL, &dst);
}

static SDL_Texture *glow_chain[GLOW_STEPS];
static SDL_Texture *glow, *bloom;

static void drop_glow(void) {
    for (int i = 0; i < GLOW_STEPS; i++) {
        if (glow_chain[i]) SDL_DestroyTexture(glow_chain[i]);
        glow_chain[i] = NULL;
    }
    glow = bloom = NULL;
}

static HostWin *picture_window(void) {
    for (uint32_t w = next_mac_window(0); w; w = next_mac_window(w)) {
        HostWin *hw = stage_shown_host(w);
        if (hw && hw->fullscreen && hw->texture) return hw;
    }
    return NULL;
}

static void make_glow(void) {
    glow = bloom = NULL;
#if SDL_VERSION_ATLEAST(2, 0, 12)
    static const int sides[GLOW_STEPS] = {256, 128, 64, 32, 16, 32, 64};
    enum { BLOOM_STEP = 1 };
    HostWin *hw = picture_window();
    if (!hw) return;
    Rect part = overlap(has_playfield() ? picture_part : stage.content, hw->content);
    SDL_Rect src = {part.left - hw->content.left, part.top - hw->content.top, part.right - part.left, part.bottom - part.top};
    if (src.w <= 0) return;
    SDL_ScaleMode before = SDL_ScaleModeNearest;
    SDL_GetTextureScaleMode(hw->texture, &before);
    SDL_SetTextureScaleMode(hw->texture, SDL_ScaleModeLinear);
    SDL_Texture *from = hw->texture;
    for (int i = 0; i < GLOW_STEPS; i++) {
        if (!glow_chain[i]) {
            glow_chain[i] = SDL_CreateTexture(stage.renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, sides[i], sides[i] * 5 / 8);
            if (glow_chain[i]) SDL_SetTextureScaleMode(glow_chain[i], SDL_ScaleModeLinear);
        }
        if (!glow_chain[i] || SDL_SetRenderTarget(stage.renderer, glow_chain[i]) != 0) break;
        SDL_SetTextureBlendMode(from, SDL_BLENDMODE_NONE);
        SDL_SetTextureColorMod(from, 255, 255, 255);
        SDL_RenderCopy(stage.renderer, from, from == hw->texture ? &src : NULL, NULL);
        from = glow_chain[i];
        if (i == BLOOM_STEP) bloom = from;
        if (i == GLOW_STEPS - 1) glow = from;
    }
    SDL_SetRenderTarget(stage.renderer, NULL);
    SDL_SetTextureScaleMode(hw->texture, before);
#endif
}

static SDL_Rect picture_rect(void) {
    return stage_pixels(has_playfield() ? picture_part : mkrect(0, 0, stage.content.bottom, stage.content.right));
}

static void draw_picture_surround(void) {
    SDL_Rect body = picture_rect();
    if (glow && setting_value("video.glow")) {
        SDL_SetTextureBlendMode(glow, SDL_BLENDMODE_NONE);
        SDL_SetTextureColorMod(glow, GLOW_BRIGHTNESS, GLOW_BRIGHTNESS, GLOW_BRIGHTNESS);
        SDL_RenderCopy(stage.renderer, glow, NULL, &view.area);
    }
    draw_shadow_of(&kept_picture_shadow, body, bar_px(PICTURE_SHADOW_BLUR), 0, PICTURE_SHADOW_ALPHA);
}

static double ripple(double at) { return 0.5 + 0.5 * cos(at * 2 * 3.14159265358979); }

static Canvas vintage_canvas(int w, int h) {
    enum { LINE_DARK = 50, COLUMN_DARK = 16, EDGE_DARK = 74, DARKEST = 235 };
    Canvas c = canvas_new(w, h);
    if (!c.px) return c;
    double strength = view.scale >= 3 ? 1 : view.scale <= 1.5 ? 0 : (view.scale - 1.5) / 1.5, radius = h * 0.022;
    for (int y = 0; y < h; y++) {
        double line = LINE_DARK * strength * ripple((y + 0.5) / view.scale), down = 2.0 * (y + 0.5) / h - 1;
        for (int x = 0; x < w; x++) {
            double across = 2.0 * (x + 0.5) / w - 1, outward = (across * across + down * down) / 2;
            double dark = line + COLUMN_DARK * strength * ripple((x + 0.5) / view.scale) + EDGE_DARK * outward * outward;
            double cx = radius - (x + 0.5 < w / 2.0 ? x + 0.5 : w - x - 0.5), cy = radius - (y + 0.5 < h / 2.0 ? y + 0.5 : h - y - 0.5);
            double beyond = cx > 0 && cy > 0 ? hypot(cx, cy) - radius + 0.5 : 0;
            if (dark > DARKEST) dark = DARKEST;
            if (beyond > 0) dark += (ALPHA_SOLID - dark) * (beyond > 1 ? 1 : beyond);
            c.px[(size_t)y * (size_t)w + (size_t)x] = (uint32_t)dark << 24;
        }
    }
    return c;
}

static void draw_vintage(void) {
    SDL_Rect r = picture_rect();
    if (setting_value("video.filter") != FILTER_VINTAGE || r.w <= 0 || r.h <= 0) return;
    if (bloom) {
        SDL_SetTextureBlendMode(bloom, SDL_BLENDMODE_ADD);
        SDL_SetTextureAlphaMod(bloom, BLOOM_ALPHA);
        SDL_RenderCopy(stage.renderer, bloom, NULL, &r);
        SDL_SetTextureAlphaMod(bloom, 255);
    }
    SDL_SetRenderDrawBlendMode(stage.renderer, SDL_BLENDMODE_MOD);
    SDL_SetRenderDrawColor(stage.renderer, 255, 246, 228, 255);
    SDL_RenderFillRect(stage.renderer, &r);
    SDL_SetRenderDrawBlendMode(stage.renderer, SDL_BLENDMODE_NONE);
    if (!keep_ready(&kept_vintage, r.w, r.h, (int)(view.scale * 1000))) {
        Canvas c = vintage_canvas(r.w, r.h);
        keep_canvas(&kept_vintage, &c);
        kept_vintage.w = r.w;
        kept_vintage.h = r.h;
    }
    if (kept_vintage.texture) SDL_RenderCopy(stage.renderer, kept_vintage.texture, NULL, &r);
}

static int needs_glow(void) {
    return (has_playfield() && setting_value("video.glow")) || desk_choice("video.filter") == FILTER_VINTAGE;
}

static void interface_changed(int unused) {
    (void)unused;
    menu_dirty = stage.dirty = 1;
    dress_window(stage.window);
    forget_desk_textures();
}

static void announce(const char *what, const char *which) {
    char text[NOTICE_MAX];
    snprintf(text, sizeof text, "%s: %s", what, which);
    plat_toast(text);
}

static void next_choice(const char *key, int count, const char *what, const char *const *names) {
    setting_set(key, (setting_value(key) + 1) % count);
    announce(what, names[setting_value(key)]);
}

static int playfield_shortcut(SDL_Scancode sc) {
    if (!has_playfield() || (sc != SDL_SCANCODE_F8 && sc != SDL_SCANCODE_F9)) return 0;
    if (sc == SDL_SCANCODE_F8) next_choice("video.framing", FRAMING_SCREEN + 1, "Framing", framing_names);
    else next_choice("video.filter", FILTER_VINTAGE + 1, "Picture", filter_names);
    return 1;
}

static void watch_lone_alt(const SDL_Event *ev) {
    static Uint32 pressed_ms;
    int alt = (ev->type == SDL_KEYDOWN || ev->type == SDL_KEYUP) && ev->key.keysym.scancode == SDL_SCANCODE_LALT;
    if (ev->type == SDL_KEYDOWN && alt && !ev->key.repeat) pressed_ms = SDL_GetTicks() | 1;
    else if (ev->type == SDL_KEYUP && alt && pressed_ms && SDL_GetTicks() - pressed_ms < ALT_ALONE_MS && has_playfield() && desk_bar_hides()) {
        bar_pinned = bar_revealed = !bar_revealed;
        stage.dirty = 1;
        pressed_ms = 0;
    } else if ((ev->type == SDL_KEYDOWN && !alt) || ev->type == SDL_MOUSEBUTTONDOWN) {
        pressed_ms = 0;
    }
}

static void register_playfield_settings(void) {
    settings_register(&(Setting){.key = "video.framing", .kind = SETTING_CHOICE, .label = "Framing", .hint = "Also F8",
                                 .fallback = rt_game.framing, .most = FRAMING_SCREEN, .choices = framing_names, .changed = picture_changed});
    settings_register(&(Setting){.key = "video.glow", .kind = SETTING_TOGGLE, .label = "Ambient light",
                                 .hint = "Colours of the picture around its edges", .fallback = 1, .changed = picture_changed});
    settings_register(&(Setting){.key = "video.interface_size", .kind = SETTING_CHOICE, .label = "Interface size",
                                 .hint = "Menus, messages and questions", .most = 7, .choices = interface_sizes, .changed = interface_changed});
}

static int view_menu_count(void) { return 3 + (FRAMING_SCREEN + 1) + 1 + (FILTER_VINTAGE + 1); }

static Enhancement view_menu_at(int index) {
    enum { FULL_SCREEN_ITEM = 1, FIRST_FRAMING = 3, FIRST_PICTURE = FIRST_FRAMING + FRAMING_SCREEN + 2 };
    Enhancement e = {ENHANCE_NOTHING, 0, 0, ""};
    if (index == 0) {
        e.action = ENHANCE_PREFERENCES;
        snprintf(e.label, sizeof e.label, "Preferences\xC9");
    } else if (index == FULL_SCREEN_ITEM) {
        e.action = ENHANCE_FULLSCREEN;
        e.checked = setting_value("video.fullscreen");
        snprintf(e.label, sizeof e.label, "Full Screen");
    } else if (index >= FIRST_FRAMING && index <= FIRST_FRAMING + FRAMING_SCREEN) {
        e.action = ENHANCE_FRAMING;
        e.value = index - FIRST_FRAMING;
        e.checked = setting_value("video.framing") == e.value;
        snprintf(e.label, sizeof e.label, "%s", framing_names[e.value]);
    } else if (index >= FIRST_PICTURE) {
        e.action = ENHANCE_PICTURE;
        e.value = index - FIRST_PICTURE;
        e.checked = setting_value("video.filter") == e.value;
        snprintf(e.label, sizeof e.label, "%s", filter_names[e.value]);
    }
    return e;
}

static void welcome(void) {
    if (!has_playfield() || !setting_value("video.fullscreen") || setting_value("video.welcomed")) return;
    setting_set("video.welcomed", 1);
    plat_toast("F11 leaves full screen. Menus are at the top edge.");
}
