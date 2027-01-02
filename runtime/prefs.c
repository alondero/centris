#include "prefs.h"
#include "settings.h"

enum {
    SIDEBAR_W = 176, PAD = 24,
    TAB_TOP = 72, TAB_H = 36, TAB_GAP = 4, TAB_INSET = 12,
    ROWS_TOP = 68, ROW_H = 50, ROWS_SHOWN = 7,
    FOOTER_H = 62, BUTTON_H = 34, DONE_W = 92, RESET_W = 150,
    TOGGLE_W = 42, TOGGLE_H = 24,
    CHOICE_W = 196, CHOICE_H = 32, ARROW_W = 32,
    SLIDER_W = 150, SLIDER_TEXT_W = 50, KNOB = 16,
    PANEL_RADIUS = 10, TITLE_TEXT = 20, LABEL_TEXT = 14, HINT_TEXT = 12, PAGE_ROWS_MAX = 32,
};

typedef enum { AT_NOTHING, AT_TAB, AT_ROW, AT_RESET, AT_DONE } PlaceKind;
typedef struct { PlaceKind kind; int index; } Place;
typedef struct { double x, y, w, h; } Box;

static const char *const page_names[SETTINGS_PAGES] = {"Video", "Audio", "Controls", "Gameplay"};

static bool open;
static SettingsPage page;
static int first_row;
static Place focus, hover, pressed;
static bool focus_ring;
static double pointer_x, pointer_y;

static int page_rows(SettingsPage which, const Setting *rows[PAGE_ROWS_MAX]) {
    int n = 0;
    for (int i = 0; i < settings_count() && n < PAGE_ROWS_MAX; i++) {
        const Setting *s = settings_at(i);
        if (s->page != which || s->kind == SETTING_HIDDEN) continue;
        if (rows) rows[n] = s;
        n++;
    }
    return n;
}

static bool page_has_rows(SettingsPage which) { return page_rows(which, NULL) > 0; }

static bool same_place(Place a, Place b) { return a.kind == b.kind && a.index == b.index; }
static bool inside(Box b, double x, double y) { return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h; }

static Box tab_box(int visible_index) {
    return (Box){TAB_INSET, TAB_TOP + visible_index * (TAB_H + TAB_GAP), SIDEBAR_W - 2 * TAB_INSET, TAB_H};
}

static Box row_box(int shown_index) {
    return (Box){SIDEBAR_W + PAD - 12, ROWS_TOP + shown_index * ROW_H, PREFS_WIDTH - SIDEBAR_W - 2 * PAD + 24, ROW_H};
}

static Box done_box(void) {
    return (Box){PREFS_WIDTH - PAD - DONE_W, PREFS_HEIGHT - FOOTER_H + (FOOTER_H - BUTTON_H) / 2.0, DONE_W, BUTTON_H};
}

static Box reset_box(void) {
    return (Box){SIDEBAR_W + PAD, PREFS_HEIGHT - FOOTER_H + (FOOTER_H - BUTTON_H) / 2.0, RESET_W, BUTTON_H};
}

static Box right_part(Box row, double w, double h) {
    return (Box){row.x + row.w - 12 - w, row.y + (row.h - h) / 2, w, h};
}

static Box control_box(const Setting *s, Box row) {
    if (s->kind == SETTING_TOGGLE) return right_part(row, TOGGLE_W, TOGGLE_H);
    if (s->kind == SETTING_CHOICE) return right_part(row, CHOICE_W, CHOICE_H);
    return right_part(row, SLIDER_W + SLIDER_TEXT_W, CHOICE_H);
}

static Place place_at(double x, double y) {
    int shown = 0;
    for (int i = 0; i < SETTINGS_PAGES; i++)
        if (page_has_rows((SettingsPage)i) && inside(tab_box(shown++), x, y)) return (Place){AT_TAB, i};
    if (inside(done_box(), x, y)) return (Place){AT_DONE, 0};
    if (inside(reset_box(), x, y)) return (Place){AT_RESET, 0};
    int rows = page_rows(page, NULL);
    for (int i = 0; i < ROWS_SHOWN && first_row + i < rows; i++)
        if (inside(row_box(i), x, y)) return (Place){AT_ROW, first_row + i};
    return (Place){AT_NOTHING, 0};
}

static void keep_focus_in_view(void) {
    int rows = page_rows(page, NULL), last = rows > ROWS_SHOWN ? rows - ROWS_SHOWN : 0;
    if (focus.kind == AT_ROW && focus.index < first_row) first_row = focus.index;
    if (focus.kind == AT_ROW && focus.index >= first_row + ROWS_SHOWN) first_row = focus.index - ROWS_SHOWN + 1;
    if (first_row > last) first_row = last;
    if (first_row < 0) first_row = 0;
}

static void show_page(SettingsPage which) {
    page = which;
    first_row = 0;
    focus = (Place){AT_ROW, 0};
}

static void turn_page(int by) {
    for (int i = 1; i <= SETTINGS_PAGES; i++) {
        SettingsPage next = (SettingsPage)((page + by * i + SETTINGS_PAGES * i) % SETTINGS_PAGES);
        if (!page_has_rows(next)) continue;
        show_page(next);
        return;
    }
}

void prefs_open(void) {
    open = true;
    focus_ring = false;
    hover = pressed = (Place){AT_NOTHING, 0};
    pointer_x = pointer_y = -1;
    show_page(page);
    if (!page_has_rows(page)) turn_page(1);
}

bool prefs_is_open(void) { return open; }

void prefs_close(void) {
    open = false;
    settings_save_if_changed();
}

double prefs_scale_for(int width, int height) {
    enum { COMFORTABLE_HEIGHT = 720 };
    double scale = (double)height / COMFORTABLE_HEIGHT;
    if (scale < 1) scale = 1;
    double fit_w = (double)width / (PREFS_WIDTH + 2 * PAD), fit_h = (double)height / (PREFS_HEIGHT + 2 * PAD);
    if (scale > fit_w) scale = fit_w;
    if (scale > fit_h) scale = fit_h;
    return scale;
}

static void step(const Setting *s, int by) {
    if (!setting_available(s)) return;
    int value = setting_value(s->key) + by * (s->kind == SETTING_SLIDER ? s->step : 1);
    if (s->kind == SETTING_TOGGLE) value = by > 0;
    setting_set(s->key, value);
}

static void slide_to(const Setting *s, double x) {
    const Setting *rows[PAGE_ROWS_MAX];
    page_rows(page, rows);
    Box c = control_box(s, row_box(0));
    double share = (x - c.x - KNOB / 2.0) / (SLIDER_W - KNOB);
    share = share < 0 ? 0 : share > 1 ? 1 : share;
    int steps = (int)(share * (s->most - s->least) / s->step + 0.5);
    setting_set(s->key, s->least + steps * s->step);
}

static void press_place(Place at, double x) {
    const Setting *rows[PAGE_ROWS_MAX];
    int n = page_rows(page, rows);
    switch (at.kind) {
    case AT_TAB:
        show_page((SettingsPage)at.index);
        break;
    case AT_RESET:
        settings_reset_page(page);
        break;
    case AT_DONE:
        prefs_close();
        break;
    case AT_ROW: {
        if (at.index >= n || !setting_available(rows[at.index])) break;
        const Setting *s = rows[at.index];
        if (s->kind == SETTING_TOGGLE) {
            setting_set(s->key, !setting_value(s->key));
        } else if (s->kind == SETTING_CHOICE) {
            Box c = control_box(s, row_box(at.index - first_row));
            if (x < 0) {
                int span = s->most - s->least + 1;
                setting_set(s->key, s->least + (setting_value(s->key) - s->least + 1) % span);
            } else if (x >= c.x) {
                step(s, x < c.x + c.w / 2 ? -1 : 1);
            }
        }
        break;
    }
    case AT_NOTHING:
        break;
    }
}

static const Setting *pressed_slider(void) {
    const Setting *rows[PAGE_ROWS_MAX];
    int n = page_rows(page, rows);
    return pressed.kind == AT_ROW && pressed.index < n && rows[pressed.index]->kind == SETTING_SLIDER ? rows[pressed.index] : NULL;
}

bool prefs_pointer(PrefsPointer what, double x, double y) {
    Place at = place_at(x, y), before = hover;
    pointer_x = x;
    pointer_y = y;
    hover = at;
    if (what == POINTER_MOVED) {
        const Setting *s = pressed_slider();
        if (s) slide_to(s, x);
        return s || !same_place(before, at) || at.kind == AT_ROW;
    }
    if (what == POINTER_PRESSED) {
        pressed = at;
        focus_ring = false;
        if (at.kind != AT_NOTHING) focus = at.kind == AT_TAB ? (Place){AT_ROW, 0} : at;
        const Setting *s = pressed_slider();
        if (s && !setting_available(s)) pressed = (Place){AT_NOTHING, 0};
        else if (s && x >= control_box(s, row_box(0)).x) slide_to(s, x);
        else if (s) pressed = (Place){AT_NOTHING, 0};
        return true;
    }
    Place was = pressed;
    bool slid = pressed_slider() != NULL;
    pressed = (Place){AT_NOTHING, 0};
    if (!slid && same_place(was, at)) press_place(at, x);
    return true;
}

static void move_focus(int by) {
    int rows = page_rows(page, NULL);
    int at = focus.kind == AT_ROW ? focus.index : focus.kind == AT_RESET ? rows : focus.kind == AT_DONE ? rows + 1 : 0;
    int count = rows + 2;
    at = (at + by + count) % count;
    focus = at < rows ? (Place){AT_ROW, at} : (Place){at == rows ? AT_RESET : AT_DONE, 0};
    keep_focus_in_view();
}

bool prefs_key(PrefsKey key) {
    const Setting *rows[PAGE_ROWS_MAX];
    int n = page_rows(page, rows);
    const Setting *s = focus.kind == AT_ROW && focus.index < n ? rows[focus.index] : NULL;
    if (key != PREFS_KEY_CLOSE) focus_ring = true;
    switch (key) {
    case PREFS_KEY_UP: move_focus(-1); break;
    case PREFS_KEY_DOWN: move_focus(1); break;
    case PREFS_KEY_LEFT: if (s) step(s, -1); break;
    case PREFS_KEY_RIGHT: if (s) step(s, 1); break;
    case PREFS_KEY_NEXT_PAGE: turn_page(1); break;
    case PREFS_KEY_PREVIOUS_PAGE: turn_page(-1); break;
    case PREFS_KEY_PRESS: press_place(focus, -1); break;
    case PREFS_KEY_CLOSE: prefs_close(); break;
    }
    return true;
}

bool prefs_wheel(int by) {
    int before = first_row, rows = page_rows(page, NULL), last = rows > ROWS_SHOWN ? rows - ROWS_SHOWN : 0;
    first_row += by;
    if (first_row > last) first_row = last;
    if (first_row < 0) first_row = 0;
    return first_row != before;
}

static double unit = 1;
static int text_px(int size) { return (int)(size * unit + 0.5); }

static void round_box(Canvas *c, Box b, double radius, uint32_t argb) {
    canvas_round(c, b.x * unit, b.y * unit, b.w * unit, b.h * unit, radius * unit, argb);
}

static void ring_box(Canvas *c, Box b, double radius, double width, uint32_t argb) {
    canvas_ring(c, b.x * unit, b.y * unit, b.w * unit, b.h * unit, radius * unit, width * unit, argb);
}

static void text_in(Canvas *c, Box b, const char *s, int size, int bold, uint32_t rgb) {
    char fitted[256];
    ui_text_fit(s, text_px(size), bold, (int)(b.w * unit), fitted, sizeof fitted);
    canvas_text_middle(c, b.x * unit, b.y * unit, b.h * unit, fitted, text_px(size), bold, ui_colour(rgb, ALPHA_SOLID));
}

static void text_centred(Canvas *c, Box b, const char *s, int size, int bold, uint32_t rgb) {
    double w = ui_text_width(s, text_px(size), bold) / unit;
    if (w < b.w) b = (Box){b.x + (b.w - w) / 2, b.y, w + 1, b.h};
    text_in(c, b, s, size, bold, rgb);
}

static void chevron(Canvas *c, Box b, int towards_right, uint32_t rgb) {
    double reach = 4, x = b.x + b.w / 2 + (towards_right ? reach / 2 : -reach / 2), y = b.y + b.h / 2;
    double back = towards_right ? -reach : reach;
    canvas_stroke(c, (x + back) * unit, (y - reach) * unit, x * unit, y * unit, 1.8 * unit, ui_colour(rgb, ALPHA_SOLID));
    canvas_stroke(c, x * unit, y * unit, (x + back) * unit, (y + reach) * unit, 1.8 * unit, ui_colour(rgb, ALPHA_SOLID));
}

static void draw_toggle(Canvas *c, Box b, int on, bool usable) {
    uint32_t track = on ? ui_theme.accent : ui_theme.line;
    double knob = b.h - 6;
    round_box(c, b, b.h / 2, ui_colour(track, usable ? ALPHA_SOLID : 110));
    Box k = {on ? b.x + b.w - knob - 3 : b.x + 3, b.y + 3, knob, knob};
    round_box(c, k, knob / 2, ui_colour(on ? ui_theme.accent_text : ui_theme.text, usable ? ALPHA_SOLID : 140));
}

static void draw_choice(Canvas *c, const Setting *s, Box b, bool usable) {
    int value = setting_value(s->key);
    Box left = {b.x, b.y, ARROW_W, b.h}, right = {b.x + b.w - ARROW_W, b.y, ARROW_W, b.h};
    round_box(c, b, 8, ui_colour(ui_theme.surface_raised, ALPHA_SOLID));
    ring_box(c, b, 8, 1, ui_colour(ui_theme.line, ALPHA_SOLID));
    for (int i = 0; i < 2; i++) {
        Box half = {b.x + i * b.w / 2, b.y, b.w / 2, b.h}, arrow = i ? right : left;
        bool more = usable && (i ? value < s->most : value > s->least);
        if (more && inside(half, pointer_x, pointer_y)) round_box(c, arrow, 8, ui_colour(ui_theme.surface_hover, ALPHA_SOLID));
        chevron(c, arrow, i, more ? ui_theme.text : ui_theme.text_disabled);
    }
    Box middle = {b.x + ARROW_W, b.y, b.w - 2 * ARROW_W, b.h};
    text_centred(c, middle, s->choices[value - s->least], 13, 0, usable ? ui_theme.text : ui_theme.text_disabled);
}

static void draw_slider(Canvas *c, const Setting *s, Box b, bool usable) {
    int value = setting_value(s->key);
    double share = s->most > s->least ? (double)(value - s->least) / (s->most - s->least) : 0;
    double knob_x = b.x + share * (SLIDER_W - KNOB), y = b.y + b.h / 2;
    uint32_t ink = usable ? ui_theme.accent : ui_theme.text_disabled;
    char text[32];
    round_box(c, (Box){b.x, y - 2, SLIDER_W, 4}, 2, ui_colour(ui_theme.line, ALPHA_SOLID));
    round_box(c, (Box){b.x, y - 2, knob_x - b.x + KNOB / 2.0, 4}, 2, ui_colour(ink, ALPHA_SOLID));
    round_box(c, (Box){knob_x, y - KNOB / 2.0, KNOB, KNOB}, KNOB / 2.0, ui_colour(usable ? ui_theme.text : ui_theme.text_disabled, ALPHA_SOLID));
    snprintf(text, sizeof text, "%d%s", value, s->unit ? s->unit : "");
    double w = ui_text_width(text, text_px(13), 0) / unit;
    text_in(c, (Box){b.x + b.w - w, b.y, w + 1, b.h}, text, 13, 0, usable ? ui_theme.text : ui_theme.text_disabled);
}

static void draw_row(Canvas *c, const Setting *s, int index) {
    Box row = row_box(index - first_row), control = control_box(s, row);
    bool usable = setting_available(s), waiting = s->next_start && setting_value(s->key) != setting_started_with(s->key);
    Place me = {AT_ROW, index};
    if (usable && same_place(hover, me)) round_box(c, row, 8, ui_colour(ui_theme.surface_hover, 70));
    if (focus_ring && same_place(focus, me)) ring_box(c, row, 8, 2, ui_colour(ui_theme.accent, ALPHA_SOLID));
    double text_w = control.x - row.x - 24;
    const char *hint = !usable ? "Not available right now" : waiting ? "Takes effect the next time you start" : s->hint;
    Box label = {row.x + 12, row.y + (hint ? 6 : 0), text_w, hint ? 20 : row.h};
    text_in(c, label, s->label, LABEL_TEXT, 0, usable ? ui_theme.text : ui_theme.text_disabled);
    if (hint) text_in(c, (Box){label.x, row.y + 25, text_w, 18}, hint, HINT_TEXT, 0, waiting ? ui_theme.accent : usable ? ui_theme.text_muted : ui_theme.text_disabled);
    if (s->kind == SETTING_TOGGLE) draw_toggle(c, control, setting_value(s->key), usable);
    else if (s->kind == SETTING_CHOICE) draw_choice(c, s, control, usable);
    else draw_slider(c, s, control, usable);
}

static void draw_button(Canvas *c, Box b, const char *label, Place me, bool primary) {
    bool lit = same_place(hover, me);
    uint32_t face = primary ? (lit ? ui_mix(ui_theme.accent, 0xFFFFFF, 0.15) : ui_theme.accent)
                            : (lit ? ui_theme.surface_hover : ui_theme.surface_raised);
    round_box(c, b, 8, ui_colour(face, ALPHA_SOLID));
    if (!primary) ring_box(c, b, 8, 1, ui_colour(ui_theme.line, ALPHA_SOLID));
    text_centred(c, b, label, 13, primary, primary ? ui_theme.accent_text : ui_theme.text);
    Box around = {b.x - 3, b.y - 3, b.w + 6, b.h + 6};
    if (focus_ring && same_place(focus, me)) ring_box(c, around, 11, 2, ui_colour(ui_theme.accent, ALPHA_SOLID));
}

static void draw_sidebar(Canvas *c) {
    uint32_t face = ui_colour(ui_mix(ui_theme.surface, 0x000000, 0.22), ALPHA_SOLID);
    round_box(c, (Box){0, 0, SIDEBAR_W, PREFS_HEIGHT}, PANEL_RADIUS, face);
    round_box(c, (Box){SIDEBAR_W - 2 * PANEL_RADIUS, 0, 2 * PANEL_RADIUS, PREFS_HEIGHT}, 0, face);
    text_in(c, (Box){PAD, 22, SIDEBAR_W - 2 * PAD, 28}, "Preferences", 16, 1, ui_theme.text);
    int shown = 0;
    for (int i = 0; i < SETTINGS_PAGES; i++) {
        if (!page_has_rows((SettingsPage)i)) continue;
        Box b = tab_box(shown++);
        bool current = i == (int)page;
        if (current) {
            round_box(c, b, 8, ui_colour(ui_theme.surface_raised, ALPHA_SOLID));
            round_box(c, (Box){b.x, b.y + 9, 3, b.h - 18}, 1.5, ui_colour(ui_theme.accent, ALPHA_SOLID));
        } else if (same_place(hover, (Place){AT_TAB, i})) {
            round_box(c, b, 8, ui_colour(ui_theme.surface_hover, 90));
        }
        text_in(c, (Box){b.x + 14, b.y, b.w - 20, b.h}, page_names[i], LABEL_TEXT, current, current ? ui_theme.text : ui_theme.text_muted);
    }
}

void prefs_draw(Canvas *c, double scale) {
    const Setting *rows[PAGE_ROWS_MAX];
    int n = page_rows(page, rows);
    unit = scale;
    Box whole_panel = {0, 0, PREFS_WIDTH, PREFS_HEIGHT};
    canvas_clear(c, 0);
    round_box(c, whole_panel, PANEL_RADIUS, ui_colour(ui_theme.surface, ALPHA_SOLID));
    draw_sidebar(c);
    text_in(c, (Box){SIDEBAR_W + PAD, 22, 300, 28}, page_names[page], TITLE_TEXT, 1, ui_theme.text);
    for (int i = first_row; i < n && i < first_row + ROWS_SHOWN; i++) draw_row(c, rows[i], i);
    if (n > ROWS_SHOWN) {
        double whole = ROWS_SHOWN * ROW_H, size = whole * ROWS_SHOWN / n;
        round_box(c, (Box){PREFS_WIDTH - 8, ROWS_TOP + whole * first_row / n, 3, size}, 1.5, ui_colour(ui_theme.line, ALPHA_SOLID));
    }
    round_box(c, (Box){SIDEBAR_W, PREFS_HEIGHT - FOOTER_H, PREFS_WIDTH - SIDEBAR_W, 1}, 0, ui_colour(ui_theme.line, 150));
    draw_button(c, reset_box(), "Reset to defaults", (Place){AT_RESET, 0}, false);
    draw_button(c, done_box(), "Done", (Place){AT_DONE, 0}, true);
}
