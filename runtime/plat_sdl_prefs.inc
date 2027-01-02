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
        if (desk_open) draw_shadow(pv->panel, pv->scale);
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
