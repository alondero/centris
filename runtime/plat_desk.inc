enum {
    DESK_MENU_ROW = 20,
    DESK_MENU_TEXT = 11,
    DESK_MENU_KEY_GAP = 24,
    DESK_MENU_INDENT = 24,
    DOCK_HEADER = 14,
    DOCK_GAP = 1,
    LEAST_CAPTION = 12,
    SHADOW_BLUR = 9,
    CORNER = 5,
    BAR_REVEAL_ROWS = 2,
    DOCK_TRIES = 4,
    DOCK_RETRY_MS = 700,
    CLOSE_AGAIN_MS = 8000,
    WINDOWED_SHARE_PERCENT = 80,
};

typedef enum { FILTER_SHARP, FILTER_SMOOTH, FILTER_PIXEL_PERFECT } Filter;

static const char *const filter_names[] = {"Sharp", "Smooth", "Whole pixels"};
static const char *const interface_sizes[] = {"Automatic", "100%", "125%", "150%", "200%", "250%", "300%", "400%"};
static const double interface_factors[] = {0, 1, 1.25, 1.5, 2, 2.5, 3, 4};

static int desk_requested_w, desk_requested_h, desk_requested;
static int desk_last_w, desk_last_h;
static int bar_revealed, bar_hover = -1, gear_hover;
static uint32_t close_hover;
static int prefs_wanted;

static int desk_themed(void) { return desk_open && rt_game.modern_controls; }

static int desk_px(double mac) {
    int px = pixel_of(mac * view.scale);
    return px < 1 ? 1 : px;
}

static double choose_desk_factor(int w, int h) {
    double chosen = interface_factors[setting_value("video.interface_size")];
    if (chosen > 0) return chosen;
    double fit_w = (double)w / COMFORTABLE_W, fit_h = (double)h / COMFORTABLE_H, fit = fit_w < fit_h ? fit_w : fit_h;
    if (fit >= 2) return (int)fit;
    fit = (int)(fit * 4) / 4.0;
    return fit < 1 ? 1 : fit;
}

static void desk_screen_size(int *w, int *h) {
    SDL_DisplayMode mode;
    int display = SDL_GetWindowDisplayIndex(stage.window);
    int across = 1280, down = 720, units = 0;
    if (desk_requested_w > 0) {
        across = desk_requested_w;
        down = desk_requested_h;
    } else if (SDL_GetDesktopDisplayMode(display < 0 ? 0 : display, &mode) == 0 && mode.w > 0 && mode.h > 0) {
        int out_w = 0;
        SDL_GetWindowSize(stage.window, &units, NULL);
        SDL_GetRendererOutputSize(stage.renderer, &out_w, NULL);
        double density = units > 0 && out_w > units ? (double)out_w / units : 1;
        across = pixel_of(mode.w * density);
        down = pixel_of(mode.h * density);
    }
    double factor = choose_desk_factor(across, down);
    *w = (int)(across / factor);
    *h = (int)(down / factor);
}

static void desk_layout(int mac_w, int mac_h) {
    int w = 0, h = 0;
    stage.content = mkrect(MBAR_H, 0, mac_h, mac_w);
    stage.pw = mac_w;
    stage.ph = mac_h - MBAR_H;
    SDL_GetRendererOutputSize(stage.renderer, &w, &h);
    if (w < 1 || h < 1) return;
    double sx = (double)w / mac_w, sy = (double)h / mac_h, fit = sx < sy ? sx : sy;
    if (setting_value("video.filter") == FILTER_PIXEL_PERFECT && fit > 1) fit = (int)fit;
    if (fit != view.scale || w != desk_last_w || h != desk_last_h) menu_dirty = 1;
    desk_last_w = w;
    desk_last_h = h;
    view.area = (SDL_Rect){0, 0, w, h};
    view.fit = view.scale = fit;
    view.x = (int)((w - mac_w * fit) / 2);
    view.y = (int)((h - mac_h * fit) / 2);
}

static void canvas_to_screen(const Canvas *c, const SDL_Rect *dst) {
    SDL_Texture *t = stage_texture(c->px, c->w, c->h);
    if (!t) return;
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_RenderCopy(stage.renderer, t, NULL, dst);
    SDL_DestroyTexture(t);
}

static void fill_pixels(SDL_Rect r, uint32_t rgb, int alpha) {
    SDL_SetRenderDrawBlendMode(stage.renderer, alpha < ALPHA_SOLID ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(stage.renderer, (Uint8)(rgb >> 16), (Uint8)(rgb >> 8), (Uint8)rgb, (Uint8)alpha);
    SDL_RenderFillRect(stage.renderer, &r);
    SDL_SetRenderDrawBlendMode(stage.renderer, SDL_BLENDMODE_NONE);
}

typedef struct {
    SDL_Texture *texture;
    int w, h, extra;
} KeptTexture;

static KeptTexture kept_backdrop, kept_shadow, kept_bar;

static void drop_kept(KeptTexture *k) {
    if (k->texture) SDL_DestroyTexture(k->texture);
    memset(k, 0, sizeof *k);
}

static int keep_ready(KeptTexture *k, int w, int h, int extra) {
    if (k->texture && k->w == w && k->h == h && k->extra == extra) return 1;
    drop_kept(k);
    k->w = w;
    k->h = h;
    k->extra = extra;
    return 0;
}

static void keep_canvas(KeptTexture *k, Canvas *c) {
    k->texture = c->px ? stage_texture(c->px, c->w, c->h) : NULL;
    if (k->texture) SDL_SetTextureBlendMode(k->texture, SDL_BLENDMODE_BLEND);
    canvas_free(c);
}

static void draw_backdrop(void) {
    int h = view.area.h;
    if (!keep_ready(&kept_backdrop, 1, h, 0)) {
        Canvas c = canvas_new(1, h);
        for (int y = 0; y < c.h; y++)
            c.px[y] = ui_colour(ui_mix(ui_theme.backdrop_top, ui_theme.backdrop_bottom, (double)y / h), ALPHA_SOLID);
        keep_canvas(&kept_backdrop, &c);
    }
    SDL_RenderCopy(stage.renderer, kept_backdrop.texture, NULL, &view.area);
}

static void draw_shadow(SDL_Rect body) {
    int blur = desk_px(SHADOW_BLUR), radius = desk_px(CORNER), corner = 2 * blur + radius, side = 2 * corner + 1;
    if (!keep_ready(&kept_shadow, side, blur, radius)) {
        Canvas c = canvas_new(side, side);
        if (c.px) canvas_shadow(&c, blur, blur, side - 2 * blur, side - 2 * blur, radius, blur, 150);
        keep_canvas(&kept_shadow, &c);
        kept_shadow.w = side;
    }
    int x0 = body.x - blur, y0 = body.y - blur + blur / 4, w = body.w + 2 * blur, h = body.h + 2 * blur;
    if (w < 2 * corner) corner = w / 2;
    if (h < 2 * corner) corner = h / 2;
    int from[4] = {0, corner, side - corner, side};
    int across[4] = {x0, x0 + corner, x0 + w - corner, x0 + w}, down[4] = {y0, y0 + corner, y0 + h - corner, y0 + h};
    for (int i = 0; i < 9; i++) {
        int col = i % 3, row = i / 3;
        SDL_Rect src = {from[col], from[row], from[col + 1] - from[col], from[row + 1] - from[row]};
        SDL_Rect dst = {across[col], down[row], across[col + 1] - across[col], down[row + 1] - down[row]};
        if (dst.w > 0 && dst.h > 0) SDL_RenderCopy(stage.renderer, kept_shadow.texture, &src, &dst);
    }
}

typedef struct { int w, h, asked; Uint32 asked_ms; } DockRequest;
static DockRequest dock_request;

static HostWin *dock_host(const RtDock *dock) {
    for (int i = 0; i < MAXHOST; i++) {
        char title[1024];
        if (!hosts[i].window || !hosts[i].visible || hosts[i].pw <= 0) continue;
        mac_to_utf8(hosts[i].title, title, sizeof title);
        if (!strcmp(title, dock->title)) return &hosts[i];
    }
    return NULL;
}

static const RtDock *dock_of(const HostWin *hw) {
    if (!docking) return NULL;
    for (int i = 0; i < rt_game.dock_count; i++)
        if (dock_host(&rt_game.docks[i]) == hw) return &rt_game.docks[i];
    return NULL;
}

static HostWin *docked_fill(void) {
    for (int i = 0; i < rt_game.dock_count; i++)
        if (rt_game.docks[i].edge == DOCK_FILL) return dock_host(&rt_game.docks[i]);
    return NULL;
}

static int dock_column_width(DockEdge edge) {
    int widest = 0;
    for (int i = 0; i < rt_game.dock_count; i++) {
        HostWin *hw = rt_game.docks[i].edge == edge ? dock_host(&rt_game.docks[i]) : NULL;
        if (hw && hw->pw > widest) widest = hw->pw;
    }
    return widest;
}

static void move_docked(HostWin *hw, int left, int top) {
    if (hw->content.left == left && hw->content.top == top) return;
    wm_move_window_to(hw->macw, left, top);
}

static void stack_column(DockEdge edge, int left) {
    int top = MBAR_H;
    for (int i = 0; i < rt_game.dock_count; i++) {
        HostWin *hw = rt_game.docks[i].edge == edge ? dock_host(&rt_game.docks[i]) : NULL;
        if (!hw) continue;
        top += DOCK_HEADER;
        move_docked(hw, left, top);
        top += hw->ph + DOCK_GAP;
    }
}

static void resize_docked(HostWin *hw, int w, int h) {
    if (hw->pw == w && hw->ph == h) return;
    if (dock_request.w != w || dock_request.h != h) dock_request = (DockRequest){w, h, 0, 0};
    uint32_t front = wm_front();
    if (front && dialog_is(front)) return;
    if (qhead != qtail || button || dock_request.asked >= DOCK_TRIES) return;
    if (dock_request.asked && SDL_GetTicks() - dock_request.asked_ms < DOCK_RETRY_MS) return;
    dock_request.asked++;
    dock_request.asked_ms = SDL_GetTicks();
    plat_post_mouse_down((Point){hw->content.top, hw->content.left}, hw->macw, inGrow, (uint32_t)h << 16 | (uint32_t)w);
}

static void release_fill(HostWin *fill) {
    int top = MBAR_H + CAPTION_H + 1, left = fill->content.left, w = fill->pw;
    int h = stage.content.bottom - top - 2;
    if (!left) {
        left = 2;
        w -= 4;
    }
    wm_move_window_to(fill->macw, left, top);
    dock_request = (DockRequest){w, h, 0, 0};
}

static int dock_edge_space(DockEdge edge) {
    int width = dock_column_width(edge);
    return width ? width + DOCK_GAP : 0;
}

static void arrange_docks(void) {
    HostWin *fill = desk_open && rt_game.dock_count ? docked_fill() : NULL;
    int wanted = fill && setting_value("video.dock_panels");
    if (docking != wanted) stage.dirty = 1;
    if (docking && !wanted && fill) release_fill(fill);
    docking = wanted;
    if (!docking) {
        if (fill && dock_request.w) resize_docked(fill, dock_request.w, dock_request.h);
        if (!fill || (fill->pw == dock_request.w && fill->ph == dock_request.h)) dock_request = (DockRequest){0};
        return;
    }
    int mac_w = stage.content.right, mac_h = stage.content.bottom;
    int left = dock_edge_space(DOCK_LEFT), right = dock_edge_space(DOCK_RIGHT);
    stack_column(DOCK_LEFT, 0);
    stack_column(DOCK_RIGHT, mac_w - right + DOCK_GAP);
    move_docked(fill, left, MBAR_H);
    resize_docked(fill, mac_w - left - right, mac_h - MBAR_H);
}

static void draw_dock_columns(void) {
    int mac_w = stage.content.right, mac_h = stage.content.bottom;
    int left = dock_edge_space(DOCK_LEFT), right = dock_edge_space(DOCK_RIGHT);
    if (left) fill_pixels(stage_pixels(mkrect(MBAR_H, 0, mac_h, left)), ui_theme.surface, ALPHA_SOLID);
    if (right) fill_pixels(stage_pixels(mkrect(MBAR_H, mac_w - right, mac_h, mac_w)), ui_theme.surface, ALPHA_SOLID);
}

static int desk_caption_height(const HostWin *hw) {
    const RtDock *dock = dock_of(hw);
    if (dock) return dock->edge == DOCK_FILL ? 0 : DOCK_HEADER;
    uint32_t structure = RD32(hw->macw + W_STRUC), content = RD32(hw->macw + W_CONT);
    if (!structure || !content) return CAPTION_H;
    int height = rd_rect(deref(content) + 2).top - rd_rect(deref(structure) + 2).top;
    return height < LEAST_CAPTION ? LEAST_CAPTION : height > CAPTION_H ? CAPTION_H : height;
}

static void draw_cross(Canvas *c, double x, double y, double reach, double width, uint32_t rgb) {
    canvas_stroke(c, x - reach, y - reach, x + reach, y + reach, width, ui_colour(rgb, ALPHA_SOLID));
    canvas_stroke(c, x - reach, y + reach, x + reach, y - reach, width, ui_colour(rgb, ALPHA_SOLID));
}

static void draw_desk_caption(HostWin *hw, int active, int docked) {
    SDL_Rect dst = stage_pixels(caption_rect(hw));
    int state = active | (close_hover == hw->macw) << 1 | docked << 2;
    if (dst.w <= 0 || dst.h <= 0) return;
    if (hw->caption && (hw->caption_w != dst.w || hw->caption_h != dst.h || hw->caption_active != state ||
                        strcmp(hw->caption_title, hw->title))) {
        SDL_DestroyTexture(hw->caption);
        hw->caption = NULL;
    }
    if (!hw->caption) {
        Canvas c = canvas_new(dst.w, dst.h);
        if (!c.px) return;
        char title[1024], shown[256];
        int size = docked ? dst.h * 62 / 100 : dst.h * 60 / 100, pad = desk_px(6), close = hw->go_away ? dst.h : 0;
        uint32_t face = docked ? ui_mix(ui_theme.surface, 0x000000, 0.18) : active ? ui_theme.surface_raised : ui_theme.surface;
        canvas_round_top(&c, 0, 0, dst.w, dst.h, docked ? 0 : desk_px(CORNER), ui_colour(face, ALPHA_SOLID));
        if (docked) canvas_fill(&c, 0, 0, desk_px(2), dst.h, ui_colour(ui_theme.accent, ALPHA_SOLID));
        mac_to_utf8(hw->title, title, sizeof title);
        ui_text_fit(title, size, 1, dst.w - 2 * pad - close, shown, sizeof shown);
        canvas_text_middle(&c, pad, 0, dst.h, shown, size, 1, ui_colour(active || docked ? ui_theme.text : ui_theme.text_muted, ALPHA_SOLID));
        if (close) {
            double x = dst.w - close / 2.0 - pad / 4.0, y = dst.h / 2.0;
            if (state & 2) canvas_round(&c, x - close * 0.38, y - close * 0.38, close * 0.76, close * 0.76, close * 0.2, ui_colour(0xC8443C, ALPHA_SOLID));
            draw_cross(&c, x, y, close * 0.16, view.scale * 0.8, state & 2 ? 0xFFFFFF : active ? ui_theme.text : ui_theme.text_muted);
        }
        hw->caption = stage_texture(c.px, c.w, c.h);
        if (hw->caption) SDL_SetTextureBlendMode(hw->caption, SDL_BLENDMODE_BLEND);
        canvas_free(&c);
        hw->caption_w = dst.w;
        hw->caption_h = dst.h;
        hw->caption_active = state;
        snprintf(hw->caption_title, sizeof hw->caption_title, "%s", hw->title);
    }
    if (hw->caption) SDL_RenderCopy(stage.renderer, hw->caption, NULL, &dst);
}

static void draw_desk_frame(HostWin *hw, int active) {
    const RtDock *dock = dock_of(hw);
    FrameStyle style = frame_style(hw);
    if (style == FRAME_NONE || (dock && dock->edge == DOCK_FILL)) return;
    if (dock) {
        draw_desk_caption(hw, active, 1);
        return;
    }
    Rect whole = hw->content;
    if (style == FRAME_TITLED) whole.top = caption_rect(hw).top;
    SDL_Rect body = stage_pixels(whole);
    int edge = desk_px(0.5);
    draw_shadow(body);
    SDL_Rect content = stage_pixels(hw->content);
    SDL_Rect border = {content.x - edge, content.y - (style == FRAME_TITLED ? 0 : edge), content.w + 2 * edge,
                       content.h + (style == FRAME_TITLED ? edge : 2 * edge)};
    fill_pixels(border, active ? ui_mix(ui_theme.line, ui_theme.accent, 0.35) : ui_theme.line, ALPHA_SOLID);
    if (style == FRAME_TITLED) draw_desk_caption(hw, active, 0);
}

static int desk_bar_shown(void) { return !stage_menu_bar_covered() || bar_revealed || highlight_bar >= 0; }

static SDL_Rect gear_rect(void) {
    int side = desk_px(MBAR_H);
    return (SDL_Rect){view.area.w - side - desk_px(4), pixel_of(view.y), side, side};
}

static int in_pixels(SDL_Rect r, int x, int y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

static void draw_gear(Canvas *c, SDL_Rect r, uint32_t rgb) {
    double left = r.x + r.w * 0.27, right = r.x + r.w * 0.73, knob = r.w * 0.085, width = r.w * 0.055;
    static const double knob_at[] = {0.66, 0.32, 0.55};
    for (int i = 0; i < 3; i++) {
        double y = r.h * (0.3 + 0.2 * i), x = left + (right - left) * knob_at[i];
        canvas_stroke(c, left, y, right, y, width, ui_colour(rgb, ALPHA_SOLID));
        canvas_round(c, x - knob, y - knob, 2 * knob, 2 * knob, knob, ui_colour(rgb, ALPHA_SOLID));
    }
}

static void draw_desk_bar(void) {
    if (menu_dirty) rebuild_menubar();
    SDL_Rect dst = {0, pixel_of(view.y), view.area.w, desk_px(MBAR_H)};
    int state = (highlight_bar + 1) | (bar_hover + 1) << 8 | gear_hover << 16;
    if (!keep_ready(&kept_bar, dst.w, dst.h, state ^ bar_serial << 17)) {
        Canvas c = canvas_new(dst.w, dst.h);
        if (!c.px) return;
        canvas_clear(&c, ui_colour(ui_theme.surface, ALPHA_SOLID));
        int size = desk_px(DESK_MENU_TEXT);
        for (int i = 0; i < nbar_entries; i++) {
            const BarEntry *e = &bar_entries[i];
            char label[1024];
            double x = view.x + e->x * view.scale, w = e->w * view.scale, inset = view.scale * 2;
            mac_to_utf8(e->label, label, sizeof label);
            if (i == highlight_bar) canvas_round(&c, x, inset, w, dst.h - 2 * inset, view.scale * 4, ui_colour(ui_theme.accent, ALPHA_SOLID));
            else if (i == bar_hover && e->enabled) canvas_round(&c, x, inset, w, dst.h - 2 * inset, view.scale * 4, ui_colour(ui_theme.surface_hover, ALPHA_SOLID));
            uint32_t ink = i == highlight_bar ? ui_theme.accent_text : e->enabled ? ui_theme.text : ui_theme.text_disabled;
            canvas_text_middle(&c, x + view.scale * 8, 0, dst.h, label, size, 0, ui_colour(ink, ALPHA_SOLID));
        }
        SDL_Rect gear = gear_rect();
        if (gear_hover) canvas_round(&c, gear.x + view.scale, view.scale * 2, gear.w - 2 * view.scale, dst.h - 4 * view.scale, view.scale * 4, ui_colour(ui_theme.surface_hover, ALPHA_SOLID));
        draw_gear(&c, gear, gear_hover ? ui_theme.accent : ui_theme.text_muted);
        canvas_fill(&c, 0, dst.h - 1, dst.w, 1, ui_colour(ui_theme.line, ALPHA_SOLID));
        keep_canvas(&kept_bar, &c);
    }
    if (kept_bar.texture) SDL_RenderCopy(stage.renderer, kept_bar.texture, NULL, &dst);
}

static void menu_key_label(int key, char out[16]) {
    char upper = (char)(key >= 'a' && key <= 'z' ? key - 32 : key);
    snprintf(out, 16, "Ctrl+%c", upper);
}

static int desk_text_width(const char *mac_text) {
    char text[1024];
    mac_to_utf8(mac_text, text, sizeof text);
    return (int)(ui_text_width(text, desk_px(DESK_MENU_TEXT), 0) / view.scale) + 1;
}

static int desk_menu_row(const MenuList *ml) {
    int fit = ml->n > 0 ? (stage.ph - 2 * MENU_PAD) / ml->n : DESK_MENU_ROW;
    return fit < MENU_ROW ? MENU_ROW : fit > DESK_MENU_ROW ? DESK_MENU_ROW : fit;
}

static int desk_menu_width(const MenuList *ml) {
    int widest = 96;
    for (int i = 0; i < ml->n; i++) {
        if (ml->separator[i]) continue;
        int w = DESK_MENU_INDENT + desk_text_width(ml->text[i]) + 12;
        if (ml->key[i] >= 32) {
            char key[16];
            menu_key_label(ml->key[i], key);
            w += DESK_MENU_KEY_GAP + desk_text_width(key);
        }
        if (ml->submenu[i]) w += 20;
        if (w > widest) widest = w;
    }
    return widest;
}

static void draw_desk_menu(const MenuTrack *mt, int hover) {
    const MenuList *ml = mt->ml;
    double s = mt->sx;
    SDL_Rect dst = {mt->offx + pixel_of(mt->list_x * s), mt->offy + pixel_of((mt->bar + mt->list_y) * s), pixel_of(mt->list_w * s), pixel_of(mt->list_h * s)};
    Canvas c = canvas_new(dst.w, dst.h);
    if (!c.px) return;
    double row_h = menu_row_height(ml) * s;
    int size = desk_px(DESK_MENU_TEXT);
    canvas_round(&c, 0, 0, dst.w, dst.h, s * CORNER, ui_colour(ui_theme.surface_raised, ALPHA_SOLID));
    canvas_ring(&c, 0, 0, dst.w, dst.h, s * CORNER, 1, ui_colour(ui_theme.line, ALPHA_SOLID));
    for (int i = 0; i < ml->n; i++) {
        double top = (MENU_PAD + i * menu_row_height(ml)) * s, middle = top + row_h / 2;
        if (ml->separator[i]) {
            canvas_fill(&c, s * 8, floor(middle), dst.w - s * 16, 1, ui_colour(ui_theme.line, ALPHA_SOLID));
            continue;
        }
        int lit = i + 1 == hover && ml->enabled[i];
        uint32_t ink = lit ? ui_theme.accent_text : ml->enabled[i] ? ui_theme.text : ui_theme.text_disabled;
        char text[1024];
        if (lit) canvas_round(&c, s * 4, top, dst.w - s * 8, row_h, s * 4, ui_colour(ui_theme.accent, ALPHA_SOLID));
        mac_to_utf8(ml->text[i], text, sizeof text);
        canvas_text_middle(&c, s * DESK_MENU_INDENT, top, row_h, text, size, 0, ui_colour(ink, ALPHA_SOLID));
        if (ml->checked[i]) {
            double x = s * 11;
            canvas_stroke(&c, x, middle, x + s * 2.5, middle + s * 2.5, s * 1.3, ui_colour(lit ? ink : ui_theme.accent, ALPHA_SOLID));
            canvas_stroke(&c, x + s * 2.5, middle + s * 2.5, x + s * 7, middle - s * 3, s * 1.3, ui_colour(lit ? ink : ui_theme.accent, ALPHA_SOLID));
        }
        if (ml->submenu[i]) {
            double x = dst.w - s * 12;
            canvas_stroke(&c, x - s * 3, middle - s * 3, x, middle, s * 1.2, ui_colour(ink, ALPHA_SOLID));
            canvas_stroke(&c, x, middle, x - s * 3, middle + s * 3, s * 1.2, ui_colour(ink, ALPHA_SOLID));
        }
        if (ml->key[i] >= 32) {
            char key[16], shown[64];
            menu_key_label(ml->key[i], key);
            mac_to_utf8(key, shown, sizeof shown);
            canvas_text_middle(&c, dst.w - s * 12 - ui_text_width(shown, size, 0), top, row_h, shown, size, 0, ui_colour(lit ? ink : ui_theme.text_muted, ALPHA_SOLID));
        }
    }
    draw_shadow(dst);
    canvas_to_screen(&c, &dst);
    canvas_free(&c);
}

static void forget_desk_textures(void) {
    drop_kept(&kept_backdrop);
    drop_kept(&kept_shadow);
    drop_kept(&kept_bar);
}

static void desk_remember_window(void) {
    int x = 0, y = 0, w = 0, h = 0;
    if (desk_requested_w > 0 || setting_value("video.fullscreen")) return;
    if (SDL_GetWindowFlags(stage.window) & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED)) return;
    SDL_GetWindowSize(stage.window, &w, &h);
    SDL_GetWindowPosition(stage.window, &x, &y);
    setting_set("video.window_w", w);
    setting_set("video.window_h", h);
    setting_set("video.window_x", x);
    setting_set("video.window_y", y);
}

static void fullscreen_changed(int on) {
    if (!stage.window || !desk_open) return;
    SDL_SetWindowFullscreen(stage.window, on ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    surface_changed();
}

static void vsync_changed(int on) {
#if SDL_VERSION_ATLEAST(2, 0, 18)
    if (stage.renderer) SDL_RenderSetVSync(stage.renderer, on);
#endif
}

static void picture_changed(int unused) {
    stage.dirty = 1;
    for (int i = 0; i < MAXHOST; i++) hosts[i].dirty = hosts[i].redo = 1;
    drop_kept(&kept_bar);
}

static int near_a_display(SDL_Rect r) {
    for (int i = 0; i < SDL_GetNumVideoDisplays(); i++) {
        SDL_Rect bounds;
        if (SDL_GetDisplayBounds(i, &bounds) == 0 && SDL_HasIntersection(&r, &bounds)) return 1;
    }
    return 0;
}

static SDL_Rect windowed_bounds(void) {
    SDL_Rect r = {setting_value("video.window_x"), setting_value("video.window_y"), setting_value("video.window_w"),
                  setting_value("video.window_h")}, room;
    if (desk_requested_w > 0) return (SDL_Rect){SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, desk_requested_w, desk_requested_h};
    if (r.w > 0 && r.h > 0 && near_a_display(r)) return r;
    if (SDL_GetDisplayUsableBounds(0, &room) != 0 || room.w <= 0) room = (SDL_Rect){0, 0, 1280, 720};
    r.w = room.w * WINDOWED_SHARE_PERCENT / 100;
    r.h = room.h * WINDOWED_SHARE_PERCENT / 100;
    r.x = r.y = SDL_WINDOWPOS_CENTERED;
    return r;
}

static void desk_open_stage(void) {
    enum { LEAST_WINDOW_W = 480, LEAST_WINDOW_H = 320 };
    char title[1024];
    mac_to_utf8(rt_game.name, title, sizeof title);
    SDL_Rect r = windowed_bounds();
    Uint32 flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_SHOWN | SDL_WINDOW_ALLOW_HIGHDPI;
    int fullscreen = setting_value("video.fullscreen") && desk_requested_w <= 0;
    if (fullscreen) flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    stage.window = SDL_CreateWindow(title, r.x, r.y, r.w, r.h, flags);
    if (!stage.window) rt_fatal("cannot create an SDL window: %s", SDL_GetError());
    SDL_SetWindowMinimumSize(stage.window, LEAST_WINDOW_W, LEAST_WINDOW_H);
    Uint32 wanted = SDL_RENDERER_ACCELERATED | SDL_RENDERER_TARGETTEXTURE;
    if (setting_value("video.vsync")) stage.renderer = SDL_CreateRenderer(stage.window, -1, wanted | SDL_RENDERER_PRESENTVSYNC);
    if (!stage.renderer) stage.renderer = SDL_CreateRenderer(stage.window, -1, wanted);
    if (!stage.renderer) stage.renderer = SDL_CreateRenderer(stage.window, -1, 0);
    if (!stage.renderer) rt_fatal("cannot create an SDL renderer: %s", SDL_GetError());
    desk_open = stage.enabled = stage.visible = stage.dirty = 1;
    if (desk_requested_w > 0) setting_follow("video.fullscreen", 0);
}

static void sharp_scale(HostWin *hw) {
#if SDL_VERSION_ATLEAST(2, 0, 12)
    Filter filter = (Filter)setting_value("video.filter");
    int whole = (int)view.scale, times = view.scale > whole ? whole + 1 : whole;
    int exact = view.scale == whole;
    if (times < 1) times = 1;
    if (exact || filter != FILTER_SHARP) {
        SDL_SetTextureScaleMode(hw->texture, exact || filter == FILTER_PIXEL_PERFECT ? SDL_ScaleModeNearest : SDL_ScaleModeLinear);
        hw->drawn = hw->texture;
        return;
    }
    int w = hw->texw * times, h = hw->texh * times;
    SDL_SetTextureScaleMode(hw->texture, SDL_ScaleModeNearest);
    if (!hw->sharp || hw->sharp_w != w || hw->sharp_h != h) {
        if (hw->sharp) SDL_DestroyTexture(hw->sharp);
        hw->sharp = SDL_CreateTexture(stage.renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, w, h);
        hw->sharp_w = w;
        hw->sharp_h = h;
        hw->sharp_stale = 1;
        if (hw->sharp) SDL_SetTextureScaleMode(hw->sharp, SDL_ScaleModeLinear);
    }
    hw->drawn = hw->texture;
    if (!hw->sharp) return;
    if (hw->sharp_stale && SDL_SetRenderTarget(stage.renderer, hw->sharp) == 0) {
        SDL_RenderCopy(stage.renderer, hw->texture, NULL, NULL);
        SDL_SetRenderTarget(stage.renderer, NULL);
        hw->sharp_stale = 0;
    }
    hw->drawn = hw->sharp;
#else
    hw->drawn = hw->texture;
#endif
}

static void toggle_fullscreen(void) {
    if (!desk_open) return;
    if (!setting_value("video.fullscreen")) desk_remember_window();
    setting_set("video.fullscreen", !setting_value("video.fullscreen"));
}

static int desk_shortcut(const SDL_Event *ev) {
    static SDL_Scancode swallowed;
    if (ev->type == SDL_KEYUP && swallowed && ev->key.keysym.scancode == swallowed) {
        swallowed = SDL_SCANCODE_UNKNOWN;
        return 1;
    }
    if (ev->type != SDL_KEYDOWN) return 0;
    SDL_Scancode sc = ev->key.keysym.scancode;
    int alt = ev->key.keysym.mod & KMOD_ALT, control = ev->key.keysym.mod & (KMOD_CTRL | KMOD_GUI);
    int screen = desk_open && (sc == SDL_SCANCODE_F11 || (sc == SDL_SCANCODE_RETURN && alt));
    int preferences = (desk_open && sc == SDL_SCANCODE_F10) || (sc == SDL_SCANCODE_COMMA && control);
    if (!screen && !preferences) return 0;
    swallowed = sc;
    if (ev->key.repeat) return 1;
    if (screen) toggle_fullscreen();
    else prefs_wanted = 1;
    return 1;
}

static void desk_scale_event(SDL_Event *ev) {
    int *x, *y;
    if (ev->type == SDL_MOUSEMOTION) {
        x = &ev->motion.x;
        y = &ev->motion.y;
    } else if (ev->type == SDL_MOUSEBUTTONDOWN || ev->type == SDL_MOUSEBUTTONUP) {
        x = &ev->button.x;
        y = &ev->button.y;
    } else {
        return;
    }
    int w = 0, h = 0, out_w = 0, out_h = 0;
    SDL_GetWindowSize(stage.window, &w, &h);
    SDL_GetRendererOutputSize(stage.renderer, &out_w, &out_h);
    if (w > 0 && h > 0 && (w != out_w || h != out_h)) {
        *x = *x * out_w / w;
        *y = *y * out_h / h;
    }
    pointer_x = *x;
    pointer_y = *y;
}

static void desk_hover(int x, int y) {
    double row = (y - view.y) / view.scale;
    int covered = stage_menu_bar_covered(), revealed = covered && row < (bar_revealed ? MBAR_H : BAR_REVEAL_ROWS);
    int on_bar = row >= 0 && row < MBAR_H && (!covered || revealed), entry = -1, on_caption = 0;
    if (on_bar) entry = menu_bar_entry_at_x(floor_d((x - view.x) / view.scale));
    int gear = on_bar && in_pixels(gear_rect(), x, y);
    Point p = {(int16_t)floor_d(row), (int16_t)floor_d((x - view.x) / view.scale)};
    HostWin *hw = on_bar ? NULL : stage_window_at(p, &on_caption);
    uint32_t closing = hw && on_caption && hw->enabled && close_box_at(hw, p) ? hw->macw : 0;
    if (revealed == bar_revealed && entry == bar_hover && gear == gear_hover && closing == close_hover) return;
    bar_revealed = revealed;
    bar_hover = entry;
    gear_hover = gear;
    close_hover = closing;
    stage.dirty = 1;
}

static int desk_bar_press(int px, int py) {
    if (!desk_bar_shown()) return 0;
    if (!in_pixels(gear_rect(), px, py)) return 0;
    prefs_wanted = 1;
    return 1;
}

void plat_use_stage(int width, int height) {
    desk_requested = 1;
    desk_requested_w = width;
    desk_requested_h = height;
}

static void quit_if_wanted(void) {
    static const char *const answers[] = {"Quit", "Cancel"};
    char question[512];
    snprintf(question, sizeof question, "Quit %s? Anything you have not saved will be lost.", rt_game.name);
    if (plat_alert(2, rt_game.name, question, answers, 2, 2) != 1) return;
    plat_shutdown();
    exit(0);
}

static void desk_close_asked(void) {
    static Uint32 asked_ms;
    Uint32 now = SDL_GetTicks();
    uint32_t choice = game_menu_choice("Quit");
    int again = asked_ms && now - asked_ms < CLOSE_AGAIN_MS;
    asked_ms = now;
    if (!choice || again) quit_if_wanted();
    else plat_post_mouse_down((Point){0, 0}, 0, inMenuBar, choice);
}

typedef struct {
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Rect panel;
    double scale;
    double density;
} PrefsView;

static void prefs_place(PrefsView *pv) {
    int w = 0, h = 0, units = 0;
    SDL_GetRendererOutputSize(pv->renderer, &w, &h);
    SDL_GetWindowSize(pv->window, &units, NULL);
    pv->density = units > 0 ? (double)w / units : 1;
    pv->scale = pv->window == stage.window ? prefs_scale_for(w, h) : (double)w / PREFS_WIDTH;
    pv->panel.w = (int)(PREFS_WIDTH * pv->scale);
    pv->panel.h = (int)(PREFS_HEIGHT * pv->scale);
    pv->panel.x = (w - pv->panel.w) / 2;
    pv->panel.y = (h - pv->panel.h) / 2;
}

static void prefs_paint(PrefsView *pv) {
    Canvas c = canvas_new(pv->panel.w, pv->panel.h);
    if (!c.px) return;
    prefs_draw(&c, pv->scale);
    if (pv->window == stage.window) {
        draw_stage();
        fill_pixels(view.area, 0x000000, 130);
        if (desk_open) draw_shadow(pv->panel);
    } else {
        uint32_t behind = ui_theme.surface;
        SDL_SetRenderDrawColor(pv->renderer, (Uint8)(behind >> 16), (Uint8)(behind >> 8), (Uint8)behind, 255);
        SDL_RenderClear(pv->renderer);
    }
    SDL_Texture *t = SDL_CreateTexture(pv->renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, c.w, c.h);
    if (t) {
        SDL_UpdateTexture(t, NULL, c.px, c.w * 4);
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
        SDL_RenderCopy(pv->renderer, t, NULL, &pv->panel);
        SDL_DestroyTexture(t);
    }
    canvas_free(&c);
    save_hostshot(pv->renderer);
    SDL_RenderPresent(pv->renderer);
}

static int prefs_take_key(const SDL_Event *ev) {
    int shift = ev->key.keysym.mod & KMOD_SHIFT;
    switch (ev->key.keysym.scancode) {
    case SDL_SCANCODE_UP: return prefs_key(PREFS_KEY_UP);
    case SDL_SCANCODE_DOWN: return prefs_key(PREFS_KEY_DOWN);
    case SDL_SCANCODE_LEFT: return prefs_key(PREFS_KEY_LEFT);
    case SDL_SCANCODE_RIGHT: return prefs_key(PREFS_KEY_RIGHT);
    case SDL_SCANCODE_TAB: return prefs_key(shift ? PREFS_KEY_PREVIOUS_PAGE : PREFS_KEY_NEXT_PAGE);
    case SDL_SCANCODE_SPACE:
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER: return prefs_key(PREFS_KEY_PRESS);
    case SDL_SCANCODE_ESCAPE: return prefs_key(PREFS_KEY_CLOSE);
    default: return 0;
    }
}

static int prefs_take_event(const PrefsView *pv, const SDL_Event *ev) {
    double density = pv->window == stage.window ? 1 : pv->density;
    Uint32 id = SDL_GetWindowID(pv->window);
    switch (ev->type) {
    case SDL_MOUSEMOTION:
        if (ev->motion.windowID != id) return 0;
        return prefs_pointer(POINTER_MOVED, (ev->motion.x * density - pv->panel.x) / pv->scale, (ev->motion.y * density - pv->panel.y) / pv->scale);
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP:
        if (ev->button.button != SDL_BUTTON_LEFT || ev->button.windowID != id) return 0;
        return prefs_pointer(ev->type == SDL_MOUSEBUTTONDOWN ? POINTER_PRESSED : POINTER_RELEASED,
                             (ev->button.x * density - pv->panel.x) / pv->scale, (ev->button.y * density - pv->panel.y) / pv->scale);
    case SDL_MOUSEWHEEL: return prefs_wheel(-ev->wheel.y);
    case SDL_KEYDOWN: return prefs_take_key(ev);
    case SDL_WINDOWEVENT:
        if (ev->window.event == SDL_WINDOWEVENT_CLOSE && ev->window.windowID == id) prefs_close();
        note_window_focus(ev);
        if (desk_open) desk_remember_window();
        return 1;
    case SDL_QUIT:
    case SDL_APP_DIDENTERBACKGROUND:
        prefs_close();
        return 1;
    default:
        return 0;
    }
}

static int prefs_open_view(PrefsView *pv) {
    memset(pv, 0, sizeof *pv);
    if (stage.window) {
        pv->window = stage.window;
        pv->renderer = stage.renderer;
        return 1;
    }
    char title[1024], name[512];
    mac_to_utf8(rt_game.name, name, sizeof name);
    snprintf(title, sizeof title, "%s Preferences", name);
    double size = scale >= 3 ? 1.5 : 1;
    pv->window = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, (int)(PREFS_WIDTH * size), (int)(PREFS_HEIGHT * size), SDL_WINDOW_ALLOW_HIGHDPI);
    if (pv->window) pv->renderer = SDL_CreateRenderer(pv->window, -1, 0);
    return pv->renderer != NULL;
}

static void prefs_show(void) {
    PrefsView pv;
    prefs_wanted = 0;
    if (prefs_is_open() || settings_count() == 0) return;
    if (prefs_open_view(&pv)) {
        program_prefs_read();
        prefs_open();
        show_system_pointer();
        for (int redraw = 1; prefs_is_open();) {
            if (redraw || stage.dirty || hostshot_path[0]) {
                stage.dirty = 0;
                prefs_place(&pv);
                prefs_paint(&pv);
            }
            redraw = 0;
            SDL_Event ev;
            for (int wait = 50; prefs_is_open() && tracking_event(&ev, wait); wait = 0) redraw |= prefs_take_event(&pv, &ev);
            sound_idle();
        }
    }
    if (!stage.window) {
        if (pv.renderer) SDL_DestroyRenderer(pv.renderer);
        if (pv.window) SDL_DestroyWindow(pv.window);
    }
    program_prefs_apply();
    prefs_wanted = 0;
    button = 0;
    stage.dirty = 1;
}
