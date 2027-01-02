enum {
    TOASTS_MOST = 3,
    TOAST_IN_MS = 220,
    TOAST_STAY_MS = 3400,
    TOAST_OUT_MS = 260,
    PROMPT_IN_MS = 180,
    NOTICE_TEXT = 12,
    TOAST_TEXT = 13,
    ASK_TEXT = 15,
    ASK_LINE = 21,
    ASK_LINES_MOST = 12,
    ASK_WIDEST = 460,
    ASK_LEAST_W = 300,
    ASK_PAD = 26,
    ASK_BUTTON_H = 32,
    ASK_BUTTON_W = 96,
    ASK_BUTTON_GAP = 10,
};

typedef struct { char text[2 * NOTICE_MAX]; Uint32 shown_ms; } Toast;
static Toast toasts[TOASTS_MOST];
static int ntoasts;
static char prompt_shown[2 * NOTICE_MAX];
static Uint32 prompt_since_ms;

static double eased(double t) {
    double left = 1 - (t < 0 ? 0 : t > 1 ? 1 : t);
    return 1 - left * left * left;
}

static Uint32 toast_age(const Toast *t) { return SDL_GetTicks() - t->shown_ms; }

static int notices_moving(void) {
    if (prompt_shown[0] && SDL_GetTicks() - prompt_since_ms < PROMPT_IN_MS + 50) return 1;
    for (int i = 0; i < ntoasts; i++)
        if (toast_age(&toasts[i]) < TOAST_IN_MS + 50 || toast_age(&toasts[i]) >= TOAST_IN_MS + TOAST_STAY_MS) return 1;
    return 0;
}

static void update_notices(void) {
    if (!desk_open) return;
    char now[sizeof prompt_shown];
    mac_to_utf8(notice_prompt(), now, sizeof now);
    if (strcmp(now, prompt_shown)) {
        if (!prompt_shown[0]) prompt_since_ms = SDL_GetTicks();
        snprintf(prompt_shown, sizeof prompt_shown, "%s", now);
        stage.dirty = 1;
    }
    if (notices_moving()) stage.dirty = 1;
    while (ntoasts && toast_age(&toasts[0]) >= TOAST_IN_MS + TOAST_STAY_MS + TOAST_OUT_MS) {
        memmove(&toasts[0], &toasts[1], sizeof toasts[0] * (size_t)--ntoasts);
        stage.dirty = 1;
    }
}

bool plat_toast(const char *mac_text) {
    if (!desk_open || !mac_text || !*mac_text) return false;
    if (ntoasts == TOASTS_MOST) memmove(&toasts[0], &toasts[1], sizeof toasts[0] * (size_t)--ntoasts);
    Toast *t = &toasts[ntoasts++];
    mac_to_utf8(mac_text, t->text, sizeof t->text);
    t->shown_ms = SDL_GetTicks();
    stage.dirty = 1;
    return true;
}

static void canvas_at_alpha(const Canvas *c, SDL_Rect dst, int alpha) {
    SDL_Texture *t = stage_texture(c->px, c->w, c->h);
    if (!t) return;
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureAlphaMod(t, (Uint8)alpha);
    SDL_RenderCopy(stage.renderer, t, NULL, &dst);
    SDL_DestroyTexture(t);
}

static void draw_prompt(void) {
    if (!prompt_shown[0]) return;
    int docked = !desk_bar_hides(), size = bar_px(NOTICE_TEXT), pad = bar_px(docked ? 10 : 14);
    int w = ui_text_width(prompt_shown, size, 1) + 2 * pad, h = bar_px(docked ? 16 : 24), last = 0;
    if (nbar_entries) last = pixel_of((bar_entries[nbar_entries - 1].x + bar_entries[nbar_entries - 1].w + 8) * bar_at.scale);
    SDL_Rect dst = {(view.area.w - w) / 2, 0, w, h};
    if (docked && dst.x < last) dst.x = last;
    dst.y = docked ? (bar_px(MBAR_H) - h) / 2 : view.area.h - h - bar_px(14);
    Canvas c = canvas_new(w, h);
    if (!c.px) return;
    uint32_t face = docked ? ui_theme.accent : ui_theme.surface, ink = docked ? ui_theme.accent_text : ui_theme.text;
    canvas_round(&c, 0, 0, w, h, h / 2.0, ui_colour(face, docked ? ALPHA_SOLID : 225));
    if (!docked) canvas_ring(&c, 0, 0, w, h, h / 2.0, bar_px(1), ui_colour(ui_theme.accent, 200));
    canvas_text_middle(&c, pad, 0, h, prompt_shown, size, 1, ui_colour(ink, ALPHA_SOLID));
    canvas_at_alpha(&c, dst, (int)(255 * eased((SDL_GetTicks() - prompt_since_ms) / (double)PROMPT_IN_MS)));
    canvas_free(&c);
}

static void draw_toasts(void) {
    int size = bar_px(TOAST_TEXT), pad = bar_px(16), h = bar_px(38), gap = bar_px(8), edge = bar_px(14);
    int top = edge + (desk_bar_shown() ? bar_px(MBAR_H) : 0), widest = view.area.w - 2 * edge - 2 * pad;
    for (int i = ntoasts - 1; i >= 0; i--) {
        char text[sizeof toasts[i].text];
        ui_text_fit(toasts[i].text, size, 0, widest, text, sizeof text);
        int w = ui_text_width(text, size, 0) + 2 * pad;
        Uint32 age = toast_age(&toasts[i]);
        double in = eased(age / (double)TOAST_IN_MS);
        double out = age > TOAST_IN_MS + TOAST_STAY_MS ? (age - TOAST_IN_MS - TOAST_STAY_MS) / (double)TOAST_OUT_MS : 0;
        double away = (1 - in) + (out > 1 ? 1 : out);
        SDL_Rect dst = {view.area.w - edge - w + (int)(away * bar_px(60)), top, w, h};
        int alpha = (int)(255 * (away > 1 ? 0 : 1 - away));
        Canvas c = canvas_new(w, h);
        if (!c.px) return;
        canvas_round(&c, 0, 0, w, h, bar_px(8), ui_colour(ui_theme.surface_raised, 244));
        canvas_ring(&c, 0, 0, w, h, bar_px(8), 1, ui_colour(ui_theme.line, ALPHA_SOLID));
        canvas_round(&c, bar_px(5), h * 0.26, bar_px(3), h * 0.48, bar_px(1.5), ui_colour(ui_theme.accent, ALPHA_SOLID));
        canvas_text_middle(&c, pad, 0, h, text, size, 0, ui_colour(ui_theme.text, ALPHA_SOLID));
        canvas_at_alpha(&c, dst, alpha);
        canvas_free(&c);
        top += (int)((h + gap) * (out > 0 ? 1 - eased(out) : 1));
    }
}

static void draw_notices(void) {
    if (!desk_open) return;
    draw_prompt();
    draw_toasts();
}

typedef struct {
    char lines[ASK_LINES_MOST][256];
    int nlines, nlabels, focus, hover, keys;
    const char *const *labels;
    double scale;
    SDL_Rect panel, buttons[ALERT_BUTTONS];
} Question;

static int asking, scripted_answer;

static void add_line(Question *q, const char *text, size_t length) {
    if (q->nlines == ASK_LINES_MOST) return;
    snprintf(q->lines[q->nlines++], sizeof q->lines[0], "%.*s", (int)length, text);
}

static void wrap_question(Question *q, const char *text) {
    while (*text) {
        size_t paragraph = strcspn(text, "\n"), fits = 0;
        for (size_t end = 0; end <= paragraph; end++) {
            if (end < paragraph && text[end] != ' ') continue;
            char part[256];
            snprintf(part, sizeof part, "%.*s", (int)end, text);
            if (fits && ui_text_width(part, ASK_TEXT, 0) > ASK_WIDEST) break;
            fits = end;
        }
        add_line(q, text, fits);
        text += fits;
        while (*text == ' ') text++;
        if (fits == paragraph && *text == '\n') text++;
    }
}

static int question_px(const Question *q, double units) { return pixel_of(units * q->scale); }

static int ask_button_width(const Question *q, int i) {
    int w = ui_text_width(q->labels[i], question_px(q, TOAST_TEXT), 1) + question_px(q, 32), least = question_px(q, ASK_BUTTON_W);
    return w > least ? w : least;
}

static void place_question(Question *q) {
    q->scale = prefs_scale_for(view.area.w, view.area.h);
    int widest = question_px(q, ASK_LEAST_W - 2 * ASK_PAD), row = (q->nlabels - 1) * question_px(q, ASK_BUTTON_GAP);
    for (int i = 0; i < q->nlines; i++) {
        int w = ui_text_width(q->lines[i], question_px(q, ASK_TEXT), 0);
        if (w > widest) widest = w;
    }
    for (int i = 0; i < q->nlabels; i++) row += ask_button_width(q, i);
    if (row > widest) widest = row;
    q->panel.w = widest + 2 * question_px(q, ASK_PAD);
    q->panel.h = question_px(q, 3 * ASK_PAD - 4 + q->nlines * ASK_LINE + ASK_BUTTON_H);
    q->panel.x = (view.area.w - q->panel.w) / 2;
    q->panel.y = (view.area.h - q->panel.h) / 2;
    int x = (q->panel.w - row) / 2, y = q->panel.h - question_px(q, ASK_PAD + ASK_BUTTON_H);
    for (int i = 0; i < q->nlabels; i++) {
        q->buttons[i] = (SDL_Rect){x, y, ask_button_width(q, i), question_px(q, ASK_BUTTON_H)};
        x += q->buttons[i].w + question_px(q, ASK_BUTTON_GAP);
    }
}

static void paint_question(const Question *q, int default_button) {
    Canvas c = canvas_new(q->panel.w, q->panel.h);
    if (!c.px) return;
    int size = question_px(q, ASK_TEXT), label = question_px(q, TOAST_TEXT);
    canvas_round(&c, 0, 0, c.w, c.h, question_px(q, 10), ui_colour(ui_theme.surface, ALPHA_SOLID));
    canvas_ring(&c, 0, 0, c.w, c.h, question_px(q, 10), 1, ui_colour(ui_theme.line, ALPHA_SOLID));
    for (int i = 0; i < q->nlines; i++)
        canvas_text_middle(&c, (c.w - ui_text_width(q->lines[i], size, 0)) / 2.0, question_px(q, ASK_PAD - 2 + i * ASK_LINE), question_px(q, ASK_LINE),
                           q->lines[i], size, 0, ui_colour(ui_theme.text, ALPHA_SOLID));
    for (int i = 0; i < q->nlabels; i++) {
        SDL_Rect b = q->buttons[i];
        int main = i + 1 == default_button;
        uint32_t face = main ? ui_theme.accent : ui_theme.surface_raised, ink = main ? ui_theme.accent_text : ui_theme.text;
        if (q->hover == i) face = ui_mix(face, 0xFFFFFF, 0.14);
        canvas_round(&c, b.x, b.y, b.w, b.h, question_px(q, 6), ui_colour(face, ALPHA_SOLID));
        if (!main) canvas_ring(&c, b.x, b.y, b.w, b.h, question_px(q, 6), 1, ui_colour(ui_theme.line, ALPHA_SOLID));
        if (q->focus == i && q->keys) {
            int out = question_px(q, 3);
            canvas_ring(&c, b.x - out, b.y - out, b.w + 2 * out, b.h + 2 * out, question_px(q, 8), question_px(q, 1.6), ui_colour(ui_theme.text, ALPHA_SOLID));
        }
        canvas_text_middle(&c, b.x + (b.w - ui_text_width(q->labels[i], label, 1)) / 2.0, b.y, b.h, q->labels[i], label, 1, ui_colour(ink, ALPHA_SOLID));
    }
    draw_stage();
    fill_pixels(view.area, 0x000000, 120);
    draw_shadow(q->panel, q->scale);
    canvas_to_screen(&c, &q->panel);
    canvas_free(&c);
    save_hostshot(stage.renderer);
    SDL_RenderPresent(stage.renderer);
}

static int question_button_at(const Question *q, int x, int y) {
    for (int i = 0; i < q->nlabels; i++)
        if (in_pixels(q->buttons[i], x - q->panel.x, y - q->panel.y)) return i;
    return -1;
}

static int question_key(Question *q, const SDL_Event *ev) {
    int shift = ev->key.keysym.mod & KMOD_SHIFT, sym = (int)ev->key.keysym.sym;
    if (ev->key.repeat) return 0;
    q->keys = 1;
    switch (ev->key.keysym.scancode) {
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER:
    case SDL_SCANCODE_SPACE: return q->focus + 1;
    case SDL_SCANCODE_ESCAPE: return q->nlabels;
    case SDL_SCANCODE_LEFT: q->focus = (q->focus + q->nlabels - 1) % q->nlabels; return 0;
    case SDL_SCANCODE_RIGHT: q->focus = (q->focus + 1) % q->nlabels; return 0;
    case SDL_SCANCODE_TAB: q->focus = (q->focus + (shift ? q->nlabels - 1 : 1)) % q->nlabels; return 0;
    default: break;
    }
    for (int i = 0; i < q->nlabels; i++)
        if (sym == SDL_tolower((unsigned char)q->labels[i][0])) return i + 1;
    return 0;
}

static int question_event(Question *q, const SDL_Event *ev, int *pressed) {
    switch (ev->type) {
    case SDL_MOUSEMOTION:
        q->hover = question_button_at(q, ev->motion.x, ev->motion.y);
        return 0;
    case SDL_MOUSEBUTTONDOWN:
        *pressed = question_button_at(q, ev->button.x, ev->button.y);
        return 0;
    case SDL_MOUSEBUTTONUP: {
        int at = question_button_at(q, ev->button.x, ev->button.y), was = *pressed;
        *pressed = -1;
        return at >= 0 && at == was ? at + 1 : 0;
    }
    case SDL_KEYDOWN: return question_key(q, ev);
    case SDL_WINDOWEVENT:
        note_window_focus(ev);
        surface_changed();
        desk_remember_window();
        return 0;
    case SDL_QUIT: return q->nlabels;
    default: return 0;
    }
}

static int ask_on_stage(const char *text, const char *const *labels, int nlabels, int default_button) {
    Question q = {.nlabels = nlabels, .labels = labels, .focus = default_button - 1, .hover = -1};
    int answer = 0, pressed = -1;
    wrap_question(&q, text);
    asking = 1;
    scripted_answer = 0;
    show_system_pointer();
    for (int redraw = 1; !answer;) {
        update_notices();
        if (redraw || stage.dirty || hostshot_path[0]) {
            stage.dirty = 0;
            stage_layout();
            place_question(&q);
            paint_question(&q, default_button);
        }
        redraw = 0;
        SDL_Event ev;
        for (int wait = 30; !answer && tracking_event(&ev, wait); wait = 0) {
            answer = question_event(&q, &ev, &pressed);
            redraw = 1;
        }
        if (scripted_answer) answer = scripted_answer > nlabels ? nlabels : scripted_answer;
        sound_idle();
    }
    asking = button = 0;
    stage.dirty = 1;
    return answer;
}

bool plat_draws_dialogs(void) { return desk_themed(); }
