enum {
    TAP_HOLD_MS = 60,
    PINCH_GRACE_MS = 60,
    TAP_LIMIT_MS = 250,
    DRAG_LOCK_MS = 180,
    KEY_REPEAT_DELAY_MS = 400,
    KEY_REPEAT_MS = 80,
    TOUCH_POLL_MS = 5,
};
#define POINTER_SPEED 1.5
#define ZOOM_MAX 4.0

typedef enum { GESTURE_NONE, GESTURE_WAITING, GESTURE_PRESSED, GESTURE_STEERING, GESTURE_PINCH, GESTURE_SPENT } GestureState;

typedef struct {
    SDL_FingerID id;
    double x, y;
} Finger;

static struct {
    GestureState state;
    Finger finger[2];
    int fingers_down;
    double start_x, start_y;
    Uint32 started_ms;
    int travelled;
    int drag_lock;
    int release_due;
    Uint32 release_ms;
    double pinch_distance, pinch_zoom, pinch_stage_x, pinch_stage_y;
} gesture;

static int pointer_mode;
static double pointer_x, pointer_y;
static int pointer_held;
static int pad_open;
static int keyboard_up, field_keyboard;
static uint32_t field_window;
static int pad_key_size = 48;

static struct {
    SDL_Rect area;
    double fit, zoom, pan_x, pan_y;
    double scale, x, y;
} view = {.zoom = 1.0};

typedef enum { PAD_KEYBOARD, PAD_POINTER, PAD_MORE, PAD_MODIFIER, PAD_KEY } PadKind;
typedef enum { PANEL_RIGHT, PANEL_LEFT } PadPanel;

typedef struct {
    const char *name, *label;
    PadKind kind;
    PadPanel panel;
    int col, row, span;
    int narrow_row;
    SDL_Scancode sc;
    int mac_key;
    uint16_t mod;
    int shown, held;
    SDL_FingerID finger;
    Uint32 repeat_ms;
    SDL_Rect rect;
    SDL_Texture *texture;
    int texture_w, texture_h, texture_lit;
} PadKey;

static PadKey pad_keys[] = {
    {.name = "keyboard", .label = "Keyboard", .kind = PAD_KEYBOARD, .panel = PANEL_RIGHT, .col = 0, .row = 0, .span = 1, .narrow_row = 0},
    {.name = "pointer", .label = "Pointer", .kind = PAD_POINTER, .panel = PANEL_RIGHT, .col = 1, .row = 0, .span = 1, .narrow_row = 1},
    {.name = "more", .label = "Keys", .kind = PAD_MORE, .panel = PANEL_RIGHT, .col = 2, .row = 0, .span = 1, .narrow_row = 2},
    {.name = "command", .label = "Cmd", .kind = PAD_MODIFIER, .panel = PANEL_RIGHT, .col = 0, .row = 1, .span = 1, .narrow_row = 3,
     .mac_key = 0x37, .mod = modCmdKey},
    {.name = "option", .label = "Option", .kind = PAD_MODIFIER, .panel = PANEL_RIGHT, .col = 1, .row = 1, .span = 1, .narrow_row = 4,
     .mac_key = 0x3A, .mod = modOptionKey},
    {.name = "shift", .label = "Shift", .kind = PAD_MODIFIER, .panel = PANEL_RIGHT, .col = 2, .row = 1, .span = 1, .narrow_row = 5,
     .mac_key = 0x38, .mod = modShiftKey},
    {.name = "escape", .label = "Esc", .kind = PAD_KEY, .panel = PANEL_RIGHT, .col = 0, .row = 2, .span = 1, .narrow_row = 6,
     .sc = SDL_SCANCODE_ESCAPE},
    {.name = "tab", .label = "Tab", .kind = PAD_KEY, .panel = PANEL_RIGHT, .col = 1, .row = 2, .span = 1, .narrow_row = 7,
     .sc = SDL_SCANCODE_TAB},
    {.name = "return", .label = "Return", .kind = PAD_KEY, .panel = PANEL_RIGHT, .col = 2, .row = 2, .span = 1, .narrow_row = 8,
     .sc = SDL_SCANCODE_RETURN},
    {.name = "up", .kind = PAD_KEY, .panel = PANEL_LEFT, .col = 1, .row = 0, .span = 1, .narrow_row = 0, .sc = SDL_SCANCODE_UP},
    {.name = "left", .kind = PAD_KEY, .panel = PANEL_LEFT, .col = 0, .row = 1, .span = 1, .narrow_row = 1, .sc = SDL_SCANCODE_LEFT},
    {.name = "down", .kind = PAD_KEY, .panel = PANEL_LEFT, .col = 1, .row = 1, .span = 1, .narrow_row = 3, .sc = SDL_SCANCODE_DOWN},
    {.name = "right", .kind = PAD_KEY, .panel = PANEL_LEFT, .col = 2, .row = 1, .span = 1, .narrow_row = 2, .sc = SDL_SCANCODE_RIGHT},
    {.name = "space", .label = "Space", .kind = PAD_KEY, .panel = PANEL_LEFT, .col = 0, .row = 2, .span = 3, .narrow_row = 4,
     .sc = SDL_SCANCODE_SPACE},
};
enum { PAD_KEYS = sizeof pad_keys / sizeof pad_keys[0], PANEL_COLS = 3, PANEL_ROWS = 3, NARROW_ROWS = 9 };

#define MADE_MAX 64
static SDL_Event made[MADE_MAX];
static int made_head, made_tail;

static void make_event(const SDL_Event *ev) {
    int next = (made_tail + 1) % MADE_MAX;
    if (next == made_head) return;
    made[made_tail] = *ev;
    made_tail = next;
}

static int take_made_event(SDL_Event *ev) {
    if (made_head == made_tail) return 0;
    *ev = made[made_head];
    made_head = (made_head + 1) % MADE_MAX;
    return 1;
}

static int pixel_of(double v) { return (int)(v < 0 ? v - 0.5 : v + 0.5); }

static void make_motion(double x, double y) {
    SDL_Event ev = {0};
    ev.motion.type = SDL_MOUSEMOTION;
    ev.motion.windowID = SDL_GetWindowID(stage.window);
    ev.motion.state = pointer_held ? SDL_BUTTON_LMASK : 0;
    ev.motion.x = floor_d(x);
    ev.motion.y = floor_d(y);
    make_event(&ev);
}

static void make_button(int down, double x, double y) {
    SDL_Event ev = {0};
    ev.button.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
    ev.button.windowID = SDL_GetWindowID(stage.window);
    ev.button.button = SDL_BUTTON_LEFT;
    ev.button.state = down ? SDL_PRESSED : SDL_RELEASED;
    ev.button.clicks = 1;
    ev.button.x = floor_d(x);
    ev.button.y = floor_d(y);
    make_event(&ev);
}

static void make_key(SDL_Scancode sc, int down, int repeat) {
    SDL_Event ev = {0};
    ev.key.type = down ? SDL_KEYDOWN : SDL_KEYUP;
    ev.key.windowID = SDL_GetWindowID(stage.window);
    ev.key.state = down ? SDL_PRESSED : SDL_RELEASED;
    ev.key.repeat = (Uint8)repeat;
    ev.key.keysym.scancode = sc;
    ev.key.keysym.sym = SDL_GetKeyFromScancode(sc);
    make_event(&ev);
    if (!down || sc != SDL_SCANCODE_SPACE) return;
    SDL_Event text = {0};
    text.text.type = SDL_TEXTINPUT;
    text.text.windowID = ev.key.windowID;
    text.text.text[0] = ' ';
    make_event(&text);
}

static int keyboard_raised(void) { return keyboard_up; }

static void raise_keyboard(int raise) {
    keyboard_up = raise;
    if (raise) {
        SDL_StartTextInput();
    } else {
        SDL_StopTextInput();
        SDL_EventState(SDL_TEXTINPUT, SDL_ENABLE);
        field_keyboard = 0;
    }
    stage.dirty = 1;
}

static void notice_dismissed_keyboard(void) {
    if (keyboard_up && SDL_EventState(SDL_TEXTINPUT, SDL_QUERY) == SDL_IGNORE) raise_keyboard(0);
}

static void touch_text_field(uint32_t win, const Rect *field) {
    if (!field) {
        if (field_keyboard && (!win || win == field_window)) raise_keyboard(0);
        return;
    }
    stage_layout();
    SDL_Rect r = {pixel_of(view.x + field->left * view.scale), pixel_of(view.y + (field->top - stage_first_row()) * view.scale),
                  pixel_of((field->right - field->left) * view.scale), pixel_of((field->bottom - field->top) * view.scale)};
    SDL_SetTextInputRect(&r);
    field_window = win;
    if (keyboard_raised()) return;
    field_keyboard = 1;
    raise_keyboard(1);
}

static PadKey *pad_key_at(double x, double y) {
    for (int i = 0; i < PAD_KEYS; i++) {
        const SDL_Rect *r = &pad_keys[i].rect;
        if (pad_keys[i].shown && x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h) return &pad_keys[i];
    }
    return NULL;
}

static int pad_key_lit(const PadKey *k) {
    switch (k->kind) {
    case PAD_KEYBOARD: return keyboard_raised();
    case PAD_POINTER: return pointer_mode;
    case PAD_MORE: return pad_open;
    case PAD_MODIFIER: return (pad_mods & k->mod) != 0;
    default: return k->held;
    }
}

static void pad_key_press(PadKey *k, SDL_FingerID finger, Uint32 now) {
    k->held = 1;
    k->finger = finger;
    stage.dirty = 1;
    switch (k->kind) {
    case PAD_KEYBOARD:
        raise_keyboard(!keyboard_raised());
        break;
    case PAD_POINTER:
        pointer_mode = !pointer_mode;
        break;
    case PAD_MORE:
        pad_open = !pad_open;
        for (int i = 0; !pad_open && i < PAD_KEYS; i++)
            if (pad_keys[i].kind == PAD_MODIFIER) set_key(pad_keys[i].mac_key, 0);
        if (!pad_open) pad_mods = 0;
        break;
    case PAD_MODIFIER:
        pad_mods ^= k->mod;
        set_key(k->mac_key, (pad_mods & k->mod) != 0);
        break;
    case PAD_KEY:
        make_key(k->sc, 1, 0);
        k->repeat_ms = now + KEY_REPEAT_DELAY_MS;
        break;
    }
}

static int pad_finger_up(SDL_FingerID finger) {
    for (int i = 0; i < PAD_KEYS; i++) {
        PadKey *k = &pad_keys[i];
        if (!k->held || k->finger != finger) continue;
        k->held = 0;
        stage.dirty = 1;
        if (k->kind == PAD_KEY) make_key(k->sc, 0, 0);
        return 1;
    }
    return 0;
}

static int pad_holds_finger(SDL_FingerID finger) {
    for (int i = 0; i < PAD_KEYS; i++)
        if (pad_keys[i].held && pad_keys[i].finger == finger) return 1;
    return 0;
}

static void pointer_to(double x, double y) {
    stage_layout();
    double right = view.x + stage.pw * view.scale - 1, bottom = view.y + (stage.ph + MBAR_H) * view.scale - 1;
    pointer_x = x < view.x ? view.x : x > right ? right : x;
    pointer_y = y < view.y ? view.y : y > bottom ? bottom : y;
    stage.dirty = 1;
}

static void keep_pointer_in_area(void) {
    double dx = 0, dy = 0;
    if (pointer_x < view.area.x) dx = view.area.x - pointer_x;
    if (pointer_x > view.area.x + view.area.w) dx = view.area.x + view.area.w - pointer_x;
    if (pointer_y < view.area.y) dy = view.area.y - pointer_y;
    if (pointer_y > view.area.y + view.area.h) dy = view.area.y + view.area.h - pointer_y;
    if (dx == 0 && dy == 0) return;
    view.pan_x += dx;
    view.pan_y += dy;
    pointer_to(pointer_x + dx, pointer_y + dy);
}

static void finish_release(void) {
    if (!gesture.release_due) return;
    gesture.release_due = 0;
    make_button(0, pointer_x, pointer_y);
}

static void release_after(Uint32 now, Uint32 ms) {
    gesture.release_due = 1;
    gesture.release_ms = now + ms;
}

static void press_at(double x, double y) {
    pointer_to(x, y);
    make_motion(pointer_x, pointer_y);
    make_button(1, pointer_x, pointer_y);
}

static void start_pinch(void) {
    const Finger *a = &gesture.finger[0], *b = &gesture.finger[1];
    gesture.state = GESTURE_PINCH;
    gesture.pinch_distance = SDL_sqrt((a->x - b->x) * (a->x - b->x) + (a->y - b->y) * (a->y - b->y));
    if (gesture.pinch_distance < 1) gesture.pinch_distance = 1;
    gesture.pinch_zoom = view.zoom;
    gesture.pinch_stage_x = ((a->x + b->x) / 2 - view.x) / view.scale;
    gesture.pinch_stage_y = ((a->y + b->y) / 2 - view.y) / view.scale;
}

static void update_pinch(void) {
    const Finger *a = &gesture.finger[0], *b = &gesture.finger[1];
    double pointer_col = (pointer_x - view.x) / view.scale, pointer_row = (pointer_y - view.y) / view.scale;
    double distance = SDL_sqrt((a->x - b->x) * (a->x - b->x) + (a->y - b->y) * (a->y - b->y));
    double zoom = gesture.pinch_zoom * distance / gesture.pinch_distance;
    view.zoom = zoom < 1 ? 1 : zoom > ZOOM_MAX ? ZOOM_MAX : zoom;
    stage_layout();
    view.pan_x += (a->x + b->x) / 2 - (view.x + gesture.pinch_stage_x * view.scale);
    view.pan_y += (a->y + b->y) / 2 - (view.y + gesture.pinch_stage_y * view.scale);
    stage_layout();
    pointer_to(view.x + pointer_col * view.scale, view.y + pointer_row * view.scale);
}

static void finger_down(SDL_FingerID id, double x, double y, Uint32 now) {
    PadKey *k = pad_key_at(x, y);
    if (k && !k->held) {
        pad_key_press(k, id, now);
        return;
    }
    if (k) return;
    if (gesture.fingers_down < 2) gesture.finger[gesture.fingers_down] = (Finger){id, x, y};
    gesture.fingers_down++;
    if (gesture.fingers_down == 2 && !gesture.drag_lock &&
        (gesture.state == GESTURE_WAITING || gesture.state == GESTURE_STEERING)) {
        start_pinch();
        return;
    }
    if (gesture.fingers_down != 1) return;
    gesture.start_x = x;
    gesture.start_y = y;
    gesture.started_ms = now;
    gesture.travelled = 0;
    gesture.drag_lock = 0;
    if (pointer_mode) {
        if (gesture.release_due) {
            gesture.release_due = 0;
            gesture.drag_lock = 1;
        }
        gesture.state = GESTURE_STEERING;
        return;
    }
    finish_release();
    gesture.state = GESTURE_WAITING;
}

static void finger_move(SDL_FingerID id, double x, double y, Uint32 now) {
    int which = gesture.fingers_down > 0 && gesture.finger[0].id == id ? 0 : gesture.fingers_down > 1 && gesture.finger[1].id == id ? 1 : -1;
    if (which < 0) return;
    Finger *f = &gesture.finger[which];
    double dx = x - f->x, dy = y - f->y;
    double slop = pad_key_size / 8.0;
    f->x = x;
    f->y = y;
    if (gesture.state == GESTURE_PINCH) {
        update_pinch();
        return;
    }
    if (which) return;
    if (SDL_fabs(x - gesture.start_x) > slop || SDL_fabs(y - gesture.start_y) > slop) gesture.travelled = 1;
    if (gesture.state == GESTURE_STEERING) {
        if (!gesture.travelled) return;
        pointer_to(pointer_x + dx * POINTER_SPEED, pointer_y + dy * POINTER_SPEED);
        keep_pointer_in_area();
        make_motion(pointer_x, pointer_y);
        return;
    }
    if (gesture.state == GESTURE_WAITING && gesture.travelled) {
        press_at(gesture.start_x, gesture.start_y);
        gesture.state = GESTURE_PRESSED;
        gesture.started_ms = now;
    }
    if (gesture.state == GESTURE_PRESSED) {
        pointer_to(x, y);
        make_motion(pointer_x, pointer_y);
    }
}

static void finger_up(SDL_FingerID id, Uint32 now) {
    if (pad_finger_up(id) || gesture.fingers_down == 0) return;
    int primary = gesture.finger[0].id == id;
    gesture.fingers_down--;
    GestureState state = gesture.state;
    if (state == GESTURE_PINCH) gesture.state = GESTURE_SPENT;
    if (gesture.fingers_down == 0) gesture.state = GESTURE_NONE;
    if (!primary) return;
    if (gesture.fingers_down > 0) {
        gesture.finger[0] = gesture.finger[1];
        gesture.state = GESTURE_SPENT;
    }
    if (state == GESTURE_WAITING) {
        press_at(gesture.start_x, gesture.start_y);
        release_after(now, TAP_HOLD_MS);
    } else if (state == GESTURE_PRESSED) {
        Uint32 held = now - gesture.started_ms;
        release_after(now, held < TAP_HOLD_MS ? TAP_HOLD_MS - held : 0);
    } else if (state == GESTURE_STEERING) {
        int tap = !gesture.travelled && now - gesture.started_ms < TAP_LIMIT_MS;
        if (gesture.drag_lock) make_button(0, pointer_x, pointer_y);
        gesture.drag_lock = 0;
        if (tap) {
            press_at(pointer_x, pointer_y);
            release_after(now, DRAG_LOCK_MS);
        }
    }
}

static void touch_timers(Uint32 now) {
    notice_dismissed_keyboard();
    if (gesture.release_due && (Sint32)(now - gesture.release_ms) >= 0) finish_release();
    if (gesture.state == GESTURE_WAITING && now - gesture.started_ms >= PINCH_GRACE_MS) {
        press_at(gesture.start_x, gesture.start_y);
        gesture.state = GESTURE_PRESSED;
        gesture.started_ms = now;
    }
    for (int i = 0; i < PAD_KEYS; i++) {
        PadKey *k = &pad_keys[i];
        if (!k->held || k->kind != PAD_KEY || (Sint32)(now - k->repeat_ms) < 0) continue;
        make_key(k->sc, 1, 1);
        k->repeat_ms = now + KEY_REPEAT_MS;
    }
    release_due_keys(now);
}

static void touch_cancel(void) {
    if (pointer_held || gesture.release_due) make_button(0, pointer_x, pointer_y);
    memset(&gesture, 0, sizeof gesture);
    for (int i = 0; i < PAD_KEYS; i++)
        if (pad_keys[i].held) pad_finger_up(pad_keys[i].finger);
}

static int touch_consumes(SDL_Event *ev) {
    Uint32 now = SDL_GetTicks();
    switch (ev->type) {
    case SDL_FINGERDOWN:
    case SDL_FINGERMOTION:
    case SDL_FINGERUP: {
        int w = 0, h = 0;
        SDL_GetWindowSize(stage.window, &w, &h);
        stage_layout();
        double x = ev->tfinger.x * w, y = ev->tfinger.y * h;
        if (ev->type == SDL_FINGERDOWN) finger_down(ev->tfinger.fingerId, x, y, now);
        else if (ev->type == SDL_FINGERUP) finger_up(ev->tfinger.fingerId, now);
        else if (!pad_holds_finger(ev->tfinger.fingerId)) finger_move(ev->tfinger.fingerId, x, y, now);
        return 1;
    }
    case SDL_MOUSEMOTION:
        if (ev->motion.which == SDL_TOUCH_MOUSEID) return 1;
        pointer_x = ev->motion.x;
        pointer_y = ev->motion.y;
        return 0;
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP: {
        if (ev->button.which == SDL_TOUCH_MOUSEID) return 1;
        if (ev->button.button != SDL_BUTTON_LEFT) return 0;
        if (ev->type == SDL_MOUSEBUTTONUP) return pad_finger_up(SDL_MOUSE_TOUCHID);
        PadKey *k = pad_key_at(ev->button.x, ev->button.y);
        if (k && !k->held) pad_key_press(k, SDL_MOUSE_TOUCHID, now);
        return k != NULL;
    }
    case SDL_KEYDOWN:
    case SDL_KEYUP:
        if (ev->key.keysym.scancode == SDL_SCANCODE_AC_BACK) ev->key.keysym.scancode = SDL_SCANCODE_ESCAPE;
        return 0;
    case SDL_APP_DIDENTERBACKGROUND:
        touch_cancel();
        return 1;
    default:
        return 0;
    }
}

static void type_unanswered_chord(Uint32 now);

static void desk_scale_event(SDL_Event *ev);
static int desk_shortcut(const SDL_Event *ev);

static int poll_desktop_event(SDL_Event *ev) {
    while (SDL_PollEvent(ev)) {
        if (desk_shortcut(ev)) continue;
        if (!stage.window) return 1;
        desk_scale_event(ev);
        if (ev->type == SDL_MOUSEBUTTONDOWN && ev->button.button == SDL_BUTTON_LEFT) pointer_held = 1;
        if (ev->type == SDL_MOUSEBUTTONUP && ev->button.button == SDL_BUTTON_LEFT) pointer_held = 0;
        return 1;
    }
    return 0;
}

static int host_poll_event(SDL_Event *ev) {
    if (!stage.window || desk_open) return poll_desktop_event(ev);
    for (;;) {
        touch_timers(SDL_GetTicks());
        if (!take_made_event(ev)) {
            if (!SDL_PollEvent(ev)) {
                type_unanswered_chord(SDL_GetTicks());
                return 0;
            }
            if (touch_consumes(ev)) continue;
        }
        if (ev->type == SDL_MOUSEBUTTONDOWN && ev->button.button == SDL_BUTTON_LEFT) pointer_held = 1;
        if (ev->type == SDL_MOUSEBUTTONUP && ev->button.button == SDL_BUTTON_LEFT) pointer_held = 0;
        return 1;
    }
}

static int host_wait_event(SDL_Event *ev, int wait_ms) {
    if (!stage.window || desk_open) {
        if (poll_desktop_event(ev)) return 1;
        return wait_ms > 0 && SDL_WaitEventTimeout(NULL, wait_ms) && poll_desktop_event(ev);
    }
    Uint32 started = SDL_GetTicks();
    for (;;) {
        if (host_poll_event(ev)) return 1;
        int left = wait_ms - (int)(SDL_GetTicks() - started);
        if (left <= 0) return 0;
        SDL_WaitEventTimeout(NULL, left < TOUCH_POLL_MS ? left : TOUCH_POLL_MS);
    }
}

static int tracking_event(SDL_Event *ev, int wait_ms) {
    if (stage.window) script_tick();
    return host_wait_event(ev, wait_ms);
}

static int host_button_held(void) {
    if (stage.window) return pointer_held;
    return (SDL_GetMouseState(NULL, NULL) & SDL_BUTTON(SDL_BUTTON_LEFT)) ? 1 : 0;
}
