#define SDL_MAIN_HANDLED 1
#include <SDL.h>
#include "wm.h"
#include "pixels.h"
#include "display.h"
#include <math.h>
#include "settings.h"
#include "window_scale.h"
#include "prefs.h"
#include "program_prefs.h"
#include "damage.h"
#include "cursor.h"
#include "notice.h"
#include "redraw.h"
#ifdef _WIN32
#include "plat_os_win32.inc"
#else
#include "plat_os_posix.inc"
#endif

bool plat_headless;
static int scale = 2;
static int desk_x, desk_y, desk_w, desk_h;
static int screen_x, screen_y;   /* desktop pixels where Mac global (0, 0) lands */
static double virtual_ms, boot_ms;
static double host_t0_ms;
static uint32_t last_present_ms, frame_cost_ms;
static Point mouse;
static int button;
static uint8_t keymap[16];

#define QSIZE 256
static HostEvent queue[QSIZE];
static int qhead, qtail;
static HostEvent pending_autokey;
static int autokey_pending;

static int floor_div(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

static double now_ms(void) {
    if (plat_headless) return virtual_ms;
    return boot_ms + (host_uptime_ms() - host_t0_ms) + virtual_ms;
}

uint32_t plat_ticks(void) { return (uint32_t)(uint64_t)(now_ms() * 60.0 / 1000.0); }
uint64_t plat_microseconds(void) { return (uint64_t)(now_ms() * 1000.0); }

uint32_t plat_uptime_ms(void) {
    return plat_headless ? (uint32_t)(uint64_t)virtual_ms : (uint32_t)(uint64_t)host_uptime_ms();
}

void plat_sleep_ms(int ms) {
    if (ms <= 0) return;
    if (plat_headless) virtual_ms += ms;
    else SDL_Delay((Uint32)ms);
}

static void push_full(int what, uint32_t msg, uint16_t mods, Point where, uint32_t win, int part, uint32_t result) {
    if (what == evKeyDown) rt_lag("host-key msg=%08X", msg);
    int n = (qtail + 1) % QSIZE;
    if (n == qhead) return;
    HostEvent *e = &queue[qtail];
    memset(e, 0, sizeof *e);
    e->what = what;
    e->message = msg;
    e->where = where;
    e->modifiers = mods;
    e->win = win;
    e->part = part;
    e->result = result;
    qtail = n;
}

static void push_event(int what, uint32_t msg, uint16_t mods) { push_full(what, msg, mods, mouse, 0, 0, 0); }

static void post_key(int repeat, uint32_t msg, uint16_t mods) {
    if (!repeat) {
        autokey_pending = 0;
        push_event(evKeyDown, msg, mods);
        return;
    }
    memset(&pending_autokey, 0, sizeof pending_autokey);
    pending_autokey.what = evAutoKey;
    pending_autokey.message = msg;
    pending_autokey.where = mouse;
    pending_autokey.modifiers = mods;
    autokey_pending = 1;
}

static void post_key_up(uint32_t msg, uint16_t mods) {
    if (autokey_pending && ((pending_autokey.message ^ msg) & 0xFF00) == 0) autokey_pending = 0;
    push_event(evKeyUp, msg, mods);
}

void plat_post_mouse_down(Point where, uint32_t win, int part, uint32_t result) {
    push_full(evMouseDown, 0, plat_modifiers() & ~modBtnState, where, win, part, result);
}

int plat_next_event(HostEvent *ev, int remove) {
    if (qhead == qtail) return 0;
    *ev = queue[qhead];
    if (remove) qhead = (qhead + 1) % QSIZE;
    return 1;
}

int plat_auto_key(HostEvent *ev, int remove) {
    if (!autokey_pending) return 0;
    *ev = pending_autokey;
    if (remove) autokey_pending = 0;
    return 1;
}

void plat_flush_events(void) {
    qhead = qtail;
    autokey_pending = 0;
}
Point plat_mouse(void) { return mouse; }
int plat_button(void) { return button; }
void plat_keymap(uint8_t out[16]) { memcpy(out, keymap, 16); }
const char *plat_data_dir(void) { return data_dir; }

static int utf8_put(char *out, int cap, int o, uint32_t cp) {
    if (cp < 0x80) {
        if (o + 1 >= cap) return o;
        out[o++] = (char)cp;
    } else if (cp < 0x800) {
        if (o + 2 >= cap) return o;
        out[o++] = (char)(0xC0 | (cp >> 6));
        out[o++] = (char)(0x80 | (cp & 0x3F));
    } else {
        if (o + 3 >= cap) return o;
        out[o++] = (char)(0xE0 | (cp >> 12));
        out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[o++] = (char)(0x80 | (cp & 0x3F));
    }
    out[o] = 0;
    return o;
}

static uint32_t utf8_next(const char **pp) {
    const unsigned char *p = (const unsigned char *)*pp;
    uint32_t cp = *p++;
    if (cp < 0x80) {
    } else if ((cp & 0xE0) == 0xC0 && (p[0] & 0xC0) == 0x80) {
        cp = ((cp & 0x1F) << 6) | (p[0] & 0x3F);
        p++;
    } else if ((cp & 0xF0) == 0xE0 && p[0] && (p[0] & 0xC0) == 0x80 && p[1] && (p[1] & 0xC0) == 0x80) {
        cp = ((cp & 0x0F) << 12) | ((uint32_t)(p[0] & 0x3F) << 6) | (p[1] & 0x3F);
        p += 2;
    } else if ((cp & 0xF8) == 0xF0 && p[0] && (p[0] & 0xC0) == 0x80 && p[1] && (p[1] & 0xC0) == 0x80 &&
               p[2] && (p[2] & 0xC0) == 0x80) {
        cp = ((cp & 0x07) << 18) | ((uint32_t)(p[0] & 0x3F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
        p += 3;
    } else {
        cp = '?';
    }
    *pp = (const char *)p;
    return cp;
}

static void mac_to_utf8(const char *s, char *out, int cap) {
    if (cap <= 0) return;
    int o = 0;
    out[0] = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p && o < cap - 1; p++)
        o = utf8_put(out, cap, o, mac_roman_unicode(*p));
}

static int mac_keycode_sc(SDL_Scancode sc) {
    static const struct { SDL_Scancode sc; int mac; } map[] = {
        {SDL_SCANCODE_A, 0x00}, {SDL_SCANCODE_S, 0x01}, {SDL_SCANCODE_D, 0x02}, {SDL_SCANCODE_F, 0x03},
        {SDL_SCANCODE_H, 0x04}, {SDL_SCANCODE_G, 0x05}, {SDL_SCANCODE_Z, 0x06}, {SDL_SCANCODE_X, 0x07},
        {SDL_SCANCODE_C, 0x08}, {SDL_SCANCODE_V, 0x09}, {SDL_SCANCODE_B, 0x0B}, {SDL_SCANCODE_Q, 0x0C},
        {SDL_SCANCODE_W, 0x0D}, {SDL_SCANCODE_E, 0x0E}, {SDL_SCANCODE_R, 0x0F}, {SDL_SCANCODE_Y, 0x10},
        {SDL_SCANCODE_T, 0x11}, {SDL_SCANCODE_1, 0x12}, {SDL_SCANCODE_2, 0x13}, {SDL_SCANCODE_3, 0x14},
        {SDL_SCANCODE_4, 0x15}, {SDL_SCANCODE_6, 0x16}, {SDL_SCANCODE_5, 0x17}, {SDL_SCANCODE_EQUALS, 0x18},
        {SDL_SCANCODE_9, 0x19}, {SDL_SCANCODE_7, 0x1A}, {SDL_SCANCODE_MINUS, 0x1B}, {SDL_SCANCODE_8, 0x1C},
        {SDL_SCANCODE_0, 0x1D}, {SDL_SCANCODE_RIGHTBRACKET, 0x1E}, {SDL_SCANCODE_O, 0x1F}, {SDL_SCANCODE_U, 0x20},
        {SDL_SCANCODE_LEFTBRACKET, 0x21}, {SDL_SCANCODE_I, 0x22}, {SDL_SCANCODE_P, 0x23}, {SDL_SCANCODE_RETURN, 0x24},
        {SDL_SCANCODE_L, 0x25}, {SDL_SCANCODE_J, 0x26}, {SDL_SCANCODE_APOSTROPHE, 0x27}, {SDL_SCANCODE_K, 0x28},
        {SDL_SCANCODE_SEMICOLON, 0x29}, {SDL_SCANCODE_BACKSLASH, 0x2A}, {SDL_SCANCODE_COMMA, 0x2B},
        {SDL_SCANCODE_SLASH, 0x2C}, {SDL_SCANCODE_N, 0x2D}, {SDL_SCANCODE_M, 0x2E}, {SDL_SCANCODE_PERIOD, 0x2F},
        {SDL_SCANCODE_TAB, 0x30}, {SDL_SCANCODE_SPACE, 0x31}, {SDL_SCANCODE_GRAVE, 0x32},
        {SDL_SCANCODE_BACKSPACE, 0x33}, {SDL_SCANCODE_ESCAPE, 0x35}, {SDL_SCANCODE_LCTRL, 0x37},
        {SDL_SCANCODE_RCTRL, 0x37}, {SDL_SCANCODE_LSHIFT, 0x38}, {SDL_SCANCODE_RSHIFT, 0x38},
        {SDL_SCANCODE_CAPSLOCK, 0x39}, {SDL_SCANCODE_LALT, 0x3A}, {SDL_SCANCODE_RALT, 0x3A},
        {SDL_SCANCODE_LGUI, 0x37}, {SDL_SCANCODE_RGUI, 0x37},
        {SDL_SCANCODE_KP_DECIMAL, 0x41}, {SDL_SCANCODE_KP_MULTIPLY, 0x43}, {SDL_SCANCODE_KP_PLUS, 0x45},
        {SDL_SCANCODE_KP_CLEAR, 0x47}, {SDL_SCANCODE_KP_DIVIDE, 0x4B}, {SDL_SCANCODE_KP_ENTER, 0x4C},
        {SDL_SCANCODE_KP_MINUS, 0x4E}, {SDL_SCANCODE_KP_0, 0x52}, {SDL_SCANCODE_KP_1, 0x53},
        {SDL_SCANCODE_KP_2, 0x54}, {SDL_SCANCODE_KP_3, 0x55}, {SDL_SCANCODE_KP_4, 0x56},
        {SDL_SCANCODE_KP_5, 0x57}, {SDL_SCANCODE_KP_6, 0x58}, {SDL_SCANCODE_KP_7, 0x59},
        {SDL_SCANCODE_KP_8, 0x5B}, {SDL_SCANCODE_KP_9, 0x5C},
        {SDL_SCANCODE_F1, 0x7A}, {SDL_SCANCODE_F2, 0x78}, {SDL_SCANCODE_F3, 0x63}, {SDL_SCANCODE_F4, 0x76},
        {SDL_SCANCODE_F5, 0x60}, {SDL_SCANCODE_F6, 0x61}, {SDL_SCANCODE_F7, 0x62}, {SDL_SCANCODE_F8, 0x64},
        {SDL_SCANCODE_F9, 0x65}, {SDL_SCANCODE_F10, 0x6D}, {SDL_SCANCODE_F11, 0x67}, {SDL_SCANCODE_F12, 0x6F},
        {SDL_SCANCODE_HOME, 0x73}, {SDL_SCANCODE_PAGEUP, 0x74}, {SDL_SCANCODE_DELETE, 0x75},
        {SDL_SCANCODE_END, 0x77}, {SDL_SCANCODE_PAGEDOWN, 0x79}, {SDL_SCANCODE_LEFT, 0x7B},
        {SDL_SCANCODE_RIGHT, 0x7C}, {SDL_SCANCODE_DOWN, 0x7D}, {SDL_SCANCODE_UP, 0x7E},
    };
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
        if (map[i].sc == sc) return map[i].mac;
    return -1;
}

static int special_char_sc(SDL_Scancode sc) {
    switch (sc) {
    case SDL_SCANCODE_LEFT: return 0x1C;
    case SDL_SCANCODE_RIGHT: return 0x1D;
    case SDL_SCANCODE_UP: return 0x1E;
    case SDL_SCANCODE_DOWN: return 0x1F;
    case SDL_SCANCODE_HOME: return 0x01;
    case SDL_SCANCODE_END: return 0x04;
    case SDL_SCANCODE_PAGEUP: return 0x0B;
    case SDL_SCANCODE_PAGEDOWN: return 0x0C;
    case SDL_SCANCODE_DELETE: return 0x7F;
    case SDL_SCANCODE_ESCAPE: return 0x1B;
    case SDL_SCANCODE_KP_CLEAR: return 0x1B;
    default: return -1;
    }
}

static int command_char_sc(SDL_Scancode sc) {
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) return 'a' + (sc - SDL_SCANCODE_A);
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) return '1' + (sc - SDL_SCANCODE_1);
    if (sc == SDL_SCANCODE_0) return '0';
    if (sc == SDL_SCANCODE_PERIOD) return '.';
    return 0;
}

static int control_char_sc(SDL_Scancode sc) {
    switch (sc) {
    case SDL_SCANCODE_RETURN: return 0x0D;
    case SDL_SCANCODE_KP_ENTER: return 0x03;
    case SDL_SCANCODE_TAB: return 0x09;
    case SDL_SCANCODE_BACKSPACE: return 0x08;
    case SDL_SCANCODE_ESCAPE: return 0x1B;
    case SDL_SCANCODE_DELETE: return 0x7F;
    default: return -1;
    }
}

static const struct { int ch, key; } char_keys[] = {
    {'a',0x00},{'s',0x01},{'d',0x02},{'f',0x03},{'h',0x04},{'g',0x05},{'z',0x06},
    {'x',0x07},{'c',0x08},{'v',0x09},{'b',0x0B},{'q',0x0C},{'w',0x0D},{'e',0x0E},
    {'r',0x0F},{'y',0x10},{'t',0x11},{'1',0x12},{'2',0x13},{'3',0x14},{'4',0x15},
    {'6',0x16},{'5',0x17},{'=',0x18},{'9',0x19},{'7',0x1A},{'-',0x1B},{'8',0x1C},
    {'0',0x1D},{']',0x1E},{'o',0x1F},{'u',0x20},{'[',0x21},{'i',0x22},{'p',0x23},
    {'l',0x25},{'j',0x26},{39,0x27},{'k',0x28},{';',0x29},{92,0x2A},{',',0x2B},
    {'/',0x2C},{'n',0x2D},{'m',0x2E},{'.',0x2F},{' ',0x31},{96,0x32},
};

static int mac_key_for_char(int ch) {
    if (ch >= 'A' && ch <= 'Z') ch += 32;
    for (size_t i = 0; i < sizeof char_keys / sizeof char_keys[0]; i++)
        if (char_keys[i].ch == ch) return char_keys[i].key;
    return 0;
}

static int mac_key_char(int key) {
    for (size_t i = 0; i < sizeof char_keys / sizeof char_keys[0]; i++)
        if (char_keys[i].key == key) return char_keys[i].ch;
    return 0;
}

static uint16_t script_mods;
static uint16_t pad_mods;

uint16_t plat_modifiers(void) {
    uint16_t m = script_mods | pad_mods;
    if (!button) m |= modBtnState;
    if (!plat_headless) {
        SDL_Keymod km = SDL_GetModState();
        if (km & (KMOD_CTRL | KMOD_GUI)) m |= modCmdKey;
        if (km & KMOD_SHIFT) m |= modShiftKey;
        if (km & KMOD_ALT) m |= modOptionKey;
        if (km & KMOD_CAPS) m |= modAlphaLock;
    }
    return m;
}

enum { MAC_KEYS = 128, KEY_VISIBLE_MS = 60 };
static uint32_t key_down_ms[MAC_KEYS];
static uint8_t key_up_waits[MAC_KEYS];

static void write_key(int mac, int down) {
    if (down) keymap[mac >> 3] |= (uint8_t)(1 << (mac & 7));
    else keymap[mac >> 3] &= (uint8_t)~(1 << (mac & 7));
}

static void set_key(int mac, int down) {
    if (mac < 0 || mac >= MAC_KEYS) return;
    write_key(mac, down);
}

static void set_brief_key(int mac, int down) {
    if (mac < 0 || mac >= MAC_KEYS) return;
    key_up_waits[mac] = (uint8_t)!down;
    if (!down) return;
    key_down_ms[mac] = SDL_GetTicks();
    write_key(mac, 1);
}

static void release_due_keys(uint32_t now) {
    for (int i = 0; i < MAC_KEYS; i++) {
        if (!key_up_waits[i] || now - key_down_ms[i] < KEY_VISIBLE_MS) continue;
        key_up_waits[i] = 0;
        write_key(i, 0);
    }
}

enum { ALERT_BUTTONS = 3 };

#define MAXHOST 64
typedef struct {
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture;
    uint32_t macw;
    int proc, go_away, grow;
    char title[256];
    Rect content;      /* Mac global coordinates */
    uint32_t pixels;   /* Mac address of the pw x ph pixels at depth */
    int pw, ph, depth;
    uint32_t ctab;
    int fullscreen;
    int texw, texh;
    uint32_t *conv;
    int conv_cap;
    Damage damage;
    SDL_Texture *sharp, *drawn;
    int sharp_w, sharp_h, sharp_stale;
    SDL_Texture *redrawn;
    uint32_t *plain;
    int plain_cap, redrawn_times;
    Rect stale_part, redrawn_area;
    int bar_looks;
    int dirty, redo, exposed;
    int borderless;
    int enabled, visible;
    int pending_grow, pending_grow_w, pending_grow_h;
    Uint32 pending_grow_ms;
    int redraws;                  /* presents to repeat although nothing changed */
    SDL_Texture *caption;
    char caption_title[256];
    int caption_w, caption_h, caption_active;
    int frame_pending;
    uint32_t shown_ms;
    int transient_for, restacked;
    uint32_t restacked_ms;
} HostWin;

static HostWin hosts[MAXHOST];   /* id = index + 1 */
static HostWin stage;
static int main_id;
static int active_id;
static int syncing;
static int desk_open;
enum { RESTACK_SETTLE_MS = 500 };

static HostWin *host(int id) { return id > 0 && id <= MAXHOST && hosts[id - 1].window ? &hosts[id - 1] : NULL; }
static int host_id(const HostWin *hw) { return (int)(hw - hosts) + 1; }
static int main_bar(const HostWin *hw) {
    if (stage.window) return hw == &stage ? MBAR_H : 0;
    return host_id(hw) == main_id ? MBAR_H : 0;
}

static HostWin *host_by_window(SDL_Window *w) {
    for (int i = 0; i < MAXHOST; i++)
        if (hosts[i].window == w) return &hosts[i];
    return NULL;
}

static HostWin *host_by_id(Uint32 wid) {
    return host_by_window(SDL_GetWindowFromID(wid));
}

#define LIST_MAX 64
typedef struct {
    int n;
    char text[LIST_MAX][256];
    int enabled[LIST_MAX], separator[LIST_MAX], checked[LIST_MAX], key[LIST_MAX];
    uint32_t submenu[LIST_MAX];
} MenuList;

#define BAR_MAX 24
typedef struct {
    uint32_t mac;
    int special;       /* runtime-owned Enhancements menu */
    int apple;
    int enabled;
    char label[256];
    int len;
    int x, w;
} BarEntry;

static BarEntry bar_entries[BAR_MAX];
static int nbar_entries;
static int menu_dirty = 1;

void plat_menu_changed(void) { menu_dirty = 1; }

typedef enum { ENHANCE_NOTHING, ENHANCE_PREFERENCES, ENHANCE_FULLSCREEN, ENHANCE_SCALE, ENHANCE_FRAMING, ENHANCE_PICTURE } EnhancementAction;
typedef struct {
    EnhancementAction action;
    int value, checked;
    char label[32];
} Enhancement;

static int has_playfield(void);
static Enhancement view_menu_at(int index);
static int view_menu_count(void);

static int enhancement_count(void) {
    if (has_playfield()) return view_menu_count();
    return desk_open ? 2 : stage.window ? 1 : 2 + MOST_MENU_SCALE - LEAST_MENU_SCALE + 1;
}

static Enhancement enhancement_at(int index) {
    Enhancement e = {ENHANCE_NOTHING, 0, 0, ""};
    if (has_playfield()) return view_menu_at(index);
    if (index == 0) {
        e.action = ENHANCE_PREFERENCES;
        snprintf(e.label, sizeof e.label, "Preferences\xC9");
    } else if (desk_open) {
        e.action = ENHANCE_FULLSCREEN;
        e.checked = setting_value("video.fullscreen");
        snprintf(e.label, sizeof e.label, "Full Screen");
    } else if (index > 1) {
        e.action = ENHANCE_SCALE;
        e.value = LEAST_MENU_SCALE + index - 2;
        e.checked = scale == e.value;
        snprintf(e.label, sizeof e.label, "%dx", e.value);
    }
    return e;
}

static void build_menu_list(uint32_t m, int enhancements, int cur, MenuList *out) {
    memset(out, 0, sizeof *out);
    if (enhancements) {
        out->n = enhancement_count();
        for (int i = 0; i < out->n; i++) {
            Enhancement e = enhancement_at(i);
            snprintf(out->text[i], sizeof out->text[i], "%s", e.label);
            out->enabled[i] = e.action != ENHANCE_NOTHING;
            out->separator[i] = e.action == ENHANCE_NOTHING;
            out->checked[i] = e.checked;
        }
        return;
    }
    int n = menu_count_items(m);
    if (n > LIST_MAX) n = LIST_MAX;
    for (int i = 1; i <= n; i++) {
        MenuItemState st;
        menu_item_state(m, i, &st);
        menu_item_text(m, i, out->text[i - 1], sizeof out->text[i - 1]);
        out->enabled[i - 1] = st.enabled && !st.separator;
        out->separator[i - 1] = st.separator;
        out->checked[i - 1] = st.checked || (cur > 0 && i == cur);
        out->key[i - 1] = st.key;
        out->submenu[i - 1] = st.submenu;
    }
    out->n = n;
}

enum { MENU_ROW = 16, MENU_TOUCH_ROW = 26, MENU_PAD = 4 };
static int desk_themed(void);
static int desk_menu_row(const MenuList *ml);
static int desk_menu_width(const MenuList *ml);
static int desk_text_width(const char *mac_text);

static int menu_row_height(const MenuList *ml) {
    if (desk_themed()) return desk_menu_row(ml);
    if (!stage.window || desk_open || ml->n <= 0) return MENU_ROW;
    int fit = (stage.ph - 2) / ml->n;
    return fit < MENU_ROW ? MENU_ROW : fit > MENU_TOUCH_ROW ? MENU_TOUCH_ROW : fit;
}

static int menu_edge(void) { return desk_themed() ? MENU_PAD : 1; }
static int menu_list_height(const MenuList *ml) { return ml->n * menu_row_height(ml) + 2 * menu_edge(); }

static int menu_list_width(const MenuList *ml) {
    if (desk_themed()) return desk_menu_width(ml);
    int w = 60;
    for (int i = 0; i < ml->n; i++) {
        if (ml->separator[i]) continue;
        int len = (int)strlen(ml->text[i]);
        int tw = text_width(0, 12, 0, (const uint8_t *)ml->text[i], len) + 18 + 10;
        if (ml->key[i] >= 32 || ml->submenu[i]) tw += 20;
        if (tw > w) w = tw;
    }
    return w;
}

static int bar_serial;

static void rebuild_menubar(void) {
    menu_dirty = 0;
    bar_serial++;
    nbar_entries = 0;
    int n = menu_bar_count();
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1 && rt_game.enhancements_menu && nbar_entries < BAR_MAX) {
            BarEntry *e = &bar_entries[nbar_entries++];
            memset(e, 0, sizeof *e);
            e->special = 1;
            snprintf(e->label, sizeof e->label, "%s", has_playfield() ? "View" : "Enhancements");
            e->len = (int)strlen(e->label);
            e->enabled = 1;
        }
        for (int i = 0; i < n && nbar_entries < BAR_MAX; i++) {
            uint32_t m = menu_bar_get(i);
            char t[256];
            menu_get_title(m, t, sizeof t);
            int apple = t[0] == 0x14;
            if (apple != pass) continue;
            if (!apple && !t[0] && menu_count_items(m) == 0) continue;
            BarEntry *e = &bar_entries[nbar_entries++];
            memset(e, 0, sizeof *e);
            e->mac = m;
            e->apple = apple;
            if (apple) {
                snprintf(e->label, sizeof e->label, "Help");
            } else {
                snprintf(e->label, sizeof e->label, "%s", t);
            }
            e->len = (int)strlen(e->label);
            MenuItemState st;
            menu_item_state(m, 0, &st);
            e->enabled = st.enabled;
        }
    }
    int x = 8;
    for (int i = 0; i < nbar_entries; i++) {
        BarEntry *e = &bar_entries[i];
        e->w = (desk_themed() ? desk_text_width(e->label) : text_width(0, 12, 0, (const uint8_t *)e->label, e->len)) + 16;
        e->x = x;
        x += e->w;
    }
}

static uint32_t game_menu_choice(const char *item);

static int menu_bar_entry_at_x(int mx) {
    for (int i = 0; i < nbar_entries; i++)
        if (mx >= bar_entries[i].x && mx < bar_entries[i].x + bar_entries[i].w) return i;
    return -1;
}

static void buf_fill(uint32_t *buf, int w, int h, int x0, int y0, int x1, int y1, uint32_t argb) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) buf[y * w + x] = argb;
}

static void buf_draw_text(uint32_t *buf, int w, int h, int x, int baseline, const uint8_t *s, int n,
                          int family, int size, int face, uint32_t argb) {
    const Strike *st = font_strike(family, size, face);
    if (!st) return;
    int cx = x;
    for (int i = 0; i < n; i++) {
        int ch = s[i];
        const uint8_t *bits = st->bits[ch];
        int gw = st->gw[ch], adv = st->width[ch];
        if (bits && gw > 0) {
            int top = baseline - st->ascent;
            for (int y = 0; y < st->height; y++) {
                int dy = top + y;
                if (dy < 0 || dy >= h) continue;
                for (int xx = 0; xx < gw; xx++) {
                    if (!bits[y * gw + xx]) continue;
                    int px = cx + st->xoff[ch] + xx;
                    if (px >= 0 && px < w) buf[dy * w + px] = argb;
                }
            }
        }
        cx += adv;
    }
}

static int highlight_bar = -1;

static void draw_bar_pixels(uint32_t *dst, int w) {
    for (int i = 0; i < w * MBAR_H; i++) dst[i] = 0xFFFFFFFFu;
    buf_fill(dst, w, MBAR_H, 0, MBAR_H - 1, w, MBAR_H, 0xFF808080u);
    for (int i = 0; i < nbar_entries; i++) {
        BarEntry *e = &bar_entries[i];
        if (e->x >= w) break;
        int hi = i == highlight_bar;
        uint32_t fg = hi ? 0xFFFFFFFFu : 0xFF000000u;
        if (hi) buf_fill(dst, w, MBAR_H, e->x, 0, e->x + e->w, MBAR_H - 1, 0xFF000000u);
        buf_draw_text(dst, w, MBAR_H, e->x + 8, 14, (const uint8_t *)e->label, e->len, 0, 12, 0, fg);
    }
}

static void draw_menu_list_pixels(const MenuList *ml, int hover, uint32_t *buf, int w, int h) {
    for (int i = 0; i < w * h; i++) buf[i] = 0xFFFFFFFFu;
    for (int x = 0; x < w; x++) {
        buf[x] = 0xFF000000u;
        buf[(h - 1) * w + x] = 0xFF000000u;
    }
    for (int y = 0; y < h; y++) {
        buf[y * w] = 0xFF000000u;
        buf[y * w + w - 1] = 0xFF000000u;
    }
    int row_h = menu_row_height(ml);
    for (int i = 0; i < ml->n; i++) {
        int row_top = 1 + i * row_h, y0 = row_top + (row_h - MENU_ROW) / 2;
        if (ml->separator[i]) {
            for (int x = 6; x < w - 6; x++) buf[(y0 + 8) * w + x] = 0xFF808080u;
            continue;
        }
        int id = i + 1;
        uint32_t fg = 0xFF000000u;
        if (id == hover && ml->enabled[i]) {
            buf_fill(buf, w, h, 1, row_top, w - 1, row_top + row_h, 0xFF000000u);
            fg = 0xFFFFFFFFu;
        } else if (!ml->enabled[i]) {
            fg = 0xFF808080u;
        }
        if (ml->checked[i]) {
            for (int yy = 5; yy < 10; yy++)
                for (int xx = 8; xx < 13; xx++) buf[(y0 + yy) * w + xx] = fg;
        }
        int len = (int)strlen(ml->text[i]);
        buf_draw_text(buf, w, h, 18, y0 + 13, (const uint8_t *)ml->text[i], len, 0, 12, 0, fg);
        if (ml->submenu[i])
            for (int yy = 0; yy < 9; yy++)
                for (int xx = 0; xx <= (yy < 5 ? yy : 8 - yy); xx++) buf[(y0 + 4 + yy) * w + w - 13 + xx] = fg;
        if (ml->key[i] >= 32) {
            char kbuf[4];
            int ch = (unsigned char)ml->key[i];
            if (ch >= 'a' && ch <= 'z') ch -= 32;
            kbuf[0] = (char)ch;
            kbuf[1] = 0;
            int kw = text_width(0, 12, 0, (const uint8_t *)kbuf, 1);
            buf_draw_text(buf, w, h, w - 8 - kw, y0 + 13, (const uint8_t *)kbuf, 1, 0, 12, 0, fg);
        }
    }
}

static int ensure_texture(HostWin *hw, int tw, int th) {
    if (!hw->renderer || tw <= 0 || th <= 0) return 0;
    if (hw->texture && hw->texw == tw && hw->texh == th) return 1;
    if (hw->texture) SDL_DestroyTexture(hw->texture);
    hw->texture = SDL_CreateTexture(hw->renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, tw, th);
    if (!hw->texture) {
        hw->texw = hw->texh = 0;
        return 0;
    }
    SDL_SetTextureBlendMode(hw->texture, SDL_BLENDMODE_NONE);
    hw->texw = tw;
    hw->texh = th;
    return 1;
}

static const uint8_t *host_pixel_base(HostWin *hw, int depth, int *row_bytes) {
    int rb = display_pixmap_row_bytes(hw->pw, depth);
    *row_bytes = rb;
    return px_span(hw->pixels, (uint64_t)(uint32_t)rb * (uint64_t)hw->ph);
}

static int fit_rect(int tw, int th, int cw, int ch, int *dx, int *dy, int *dw, int *dh) {
    if (tw <= 0 || th <= 0 || cw <= 0 || ch <= 0) return 0;
    double sx = (double)cw / tw, sy = (double)ch / th;
    double s = sx < sy ? sx : sy;
    int wv = (int)(tw * s + 0.5), hv = (int)(th * s + 0.5);
    if (wv < 1) wv = 1;
    if (hv < 1) hv = 1;
    *dx = (cw - wv) / 2;
    *dy = (ch - hv) / 2;
    *dw = wv;
    *dh = hv;
    return 1;
}

typedef struct {
    int offx, offy, dw, dh;   /* destination of the texture in window pixels */
    double sx, sy;            /* window pixels per texture pixel */
    int tw, th, bar;          /* texture size in Mac pixels and menu bar rows in it */
} WindowMetrics;

static int floor_d(double v) {
    int i = (int)v;
    return (v < 0 && (double)i != v) ? i - 1 : i;
}

typedef struct MenuTrack MenuTrack;
struct MenuTrack {
    HostWin *hw;
    const MenuList *ml;
    int bar_idx;      /* menu bar entry index, or -1 for a control pop-up */
    int list_x, list_y;
    int list_w, list_h;
    int bar;          /* MBAR_H for the main window, 0 otherwise */
    int offx, offy;   /* destination of the texture in window pixels */
    double sx, sy;    /* window pixels per texture pixel */
    int submenus;     /* a hierarchical item is reported as soon as the pointer is on it */
    int open;         /* the item whose submenu is showing, or 0 */
    struct MenuTrack *parent; /* the list this submenu was opened from, or NULL */
};
typedef enum { TEXTURE_FAILED, TEXTURE_SAME, TEXTURE_CHANGED } TextureUpdate;
static void stage_layout(void);
static int stage_first_row(void);
static TextureUpdate refresh_window_texture(HostWin *hw, int bar);
static void note_window_focus(const SDL_Event *ev);
static void save_hostshot(SDL_Renderer *renderer);
static void show_system_pointer(void);
static char hostshot_path[RT_PATH_MAX];
static void request_close(HostWin *hw);
static void menu_bar_track(HostWin *hw, int entry_idx, int start_px, int start_py);
static void update_mouse_for(HostWin *hw, int px, int py);
#include "plat_touch.inc"
#include "plat_stage.inc"
#include "plat_desk.inc"
#include "plat_playfield.inc"
#include "plat_notice.inc"
#include "plat_sdl_prefs.inc"

static int window_metrics(const HostWin *hw, WindowMetrics *m) {
    if (!hw->window || hw->pw <= 0 || hw->ph <= 0) return 0;
    if (stage.window) return stage_metrics(hw, m);
    m->bar = main_bar(hw);
    m->tw = hw->pw;
    m->th = hw->ph + m->bar;
    if (hw->fullscreen) {
        int cw = 0, ch = 0;
        SDL_GetWindowSize(hw->window, &cw, &ch);
        if (!fit_rect(m->tw, m->th, cw, ch, &m->offx, &m->offy, &m->dw, &m->dh)) return 0;
    } else {
        m->offx = m->offy = 0;
        m->dw = m->tw * scale;
        m->dh = m->th * scale;
    }
    m->sx = (double)m->dw / m->tw;
    m->sy = (double)m->dh / m->th;
    return m->sx > 0 && m->sy > 0;
}

static int upload_damage(HostWin *hw, int bar, const uint8_t *pixels, int row_bytes, int depth) {
    Rect bands[DAMAGE_BANDS];
    int n = damage_take(&hw->damage, pixels, row_bytes, hw->pw, hw->ph, depth, hw->ctab, bands);
    for (int i = 0; i < n; i++) {
        SDL_Rect part = {bands[i].left, bands[i].top + bar, bands[i].right - bands[i].left, bands[i].bottom - bands[i].top};
        damage_decode(pixels, row_bytes, depth, hw->ctab, bands[i], hw->conv);
        tone_apply((Tone)desk_choice("video.colours"), hw->conv, part.w * part.h);
        keep_plain(hw, bands[i], hw->conv);
        SDL_UpdateTexture(hw->texture, &part, hw->conv, part.w * 4);
    }
    return n;
}

static int upload_bar(HostWin *hw) {
    int looks = bar_serial << 8 | (highlight_bar + 1);
    if (hw->bar_looks == looks) return 0;
    hw->bar_looks = looks;
    SDL_Rect part = {0, 0, hw->pw, MBAR_H};
    draw_bar_pixels(hw->conv, hw->pw);
    SDL_UpdateTexture(hw->texture, &part, hw->conv, hw->pw * 4);
    return 1;
}

static TextureUpdate refresh_window_texture(HostWin *hw, int bar) {
    if (!hw->pixels) return TEXTURE_FAILED;
    int tw = hw->pw, th = hw->ph + bar, kept = hw->texture && hw->texw == tw && hw->texh == th;
    if (!ensure_texture(hw, tw, th)) return TEXTURE_FAILED;
    if (!kept || hw->redo) {
        damage_forget(&hw->damage);
        hw->bar_looks = 0;
    }
    hw->redo = 0;
    int n = tw * th;
    if (n > hw->conv_cap) {
        free(hw->conv);
        hw->conv = (uint32_t *)malloc(sizeof(uint32_t) * (size_t)n);
        if (!hw->conv) {
            hw->conv_cap = 0;
            return TEXTURE_FAILED;
        }
        hw->conv_cap = n;
    }
    int depth = hw->depth ? hw->depth : 32;
    int row_bytes = 0;
    const uint8_t *pixels = host_pixel_base(hw, depth, &row_bytes);
    if (!pixels) return TEXTURE_FAILED;
    if (!wm_overlay_active()) {
        int changed = upload_damage(hw, bar, pixels, row_bytes, depth);
        if (bar) changed |= upload_bar(hw);
        hw->sharp_stale |= changed != 0;
        return changed ? TEXTURE_CHANGED : TEXTURE_SAME;
    }
    hw->redo = hw->sharp_stale = 1;
    if (bar) draw_bar_pixels(hw->conv, hw->pw);
    uint32_t *dst = hw->conv + (size_t)bar * (size_t)hw->pw;
    qd_decode_rows(depth, hw->ctab, pixels, row_bytes, hw->pw, hw->ph, dst);
    for (int y = 0; y < hw->ph; y++) {
        uint32_t *row = dst + (size_t)y * (size_t)hw->pw;
        for (int x = 0; x < hw->pw; x++) {
            uint32_t rgb = row[x];
            if (wm_overlay_pixel(hw->content.left + x, hw->content.top + y, &rgb)) row[x] = rgb;
        }
    }
    int count = hw->pw * hw->ph;
    for (int i = 0; i < count; i++) dst[i] |= 0xFF000000u;
    tone_apply((Tone)desk_choice("video.colours"), dst, count);
    keep_plain(hw, mkrect(0, 0, hw->ph, hw->pw), dst);
    SDL_UpdateTexture(hw->texture, NULL, hw->conv, tw * 4);
    return TEXTURE_CHANGED;
}

static TextureUpdate refresh_window(HostWin *hw, WindowMetrics *m) {
    if (!hw->renderer || !hw->pixels || hw->pw <= 0 || hw->ph <= 0) return TEXTURE_FAILED;
    if (menu_dirty) rebuild_menubar();
    return window_metrics(hw, m) ? refresh_window_texture(hw, m->bar) : TEXTURE_FAILED;
}

static void copy_window_texture(const HostWin *hw, const WindowMetrics *m) {
    int cw = 0, ch = 0;
    SDL_GetWindowSize(hw->window, &cw, &ch);
    int dx = m->offx, dy = m->offy, dw = m->dw, dh = m->dh;
    if (hw->fullscreen) SDL_SetRenderDrawColor(hw->renderer, 0, 0, 0, 255);
    else SDL_SetRenderDrawColor(hw->renderer, 240, 240, 240, 255);
    SDL_RenderClear(hw->renderer);
    SDL_RenderSetScale(hw->renderer, 1.0f, 1.0f);
    SDL_RenderSetViewport(hw->renderer, NULL);
    SDL_RenderSetClipRect(hw->renderer, NULL);
    SDL_Rect dst_rect = {dx, dy, dw, dh};
    SDL_RenderCopy(hw->renderer, hw->texture, NULL, &dst_rect);
    if (!hw->fullscreen) {
        if (cw > dw) {
            SDL_Rect r = {dw, 0, cw - dw, ch};
            SDL_RenderFillRect(hw->renderer, &r);
        }
        if (ch > dh) {
            SDL_Rect r = {0, dh, dw < cw ? dw : cw, ch - dh};
            SDL_RenderFillRect(hw->renderer, &r);
        }
    }
}

static void draw_window_base(HostWin *hw) {
    WindowMetrics m;
    if (hw == &stage) draw_stage();
    else if (refresh_window(hw, &m) != TEXTURE_FAILED) copy_window_texture(hw, &m);
}

static void present_window(HostWin *hw) {
    WindowMetrics m;
    if (!hw->renderer || !hw->pixels) return;
    TextureUpdate update = refresh_window(hw, &m);
    if (update == TEXTURE_SAME && !hw->exposed && !hw->redraws) {
        hw->dirty = 0;
        return;
    }
    hw->exposed = 0;
    if (update != TEXTURE_FAILED) copy_window_texture(hw, &m);
    save_hostshot(hw->renderer);
    SDL_RenderPresent(hw->renderer);
    hw->dirty = hw->redraws > 0;
    if (hw->redraws > 0) hw->redraws--;
}

static void redraw_after_resize(HostWin *hw) {
    hw->dirty = hw->exposed = 1;
    hw->redraws = stage.window ? 0 : 4;
}

static void place(HostWin *hw);
static void reposition_after_origin_change(HostWin *except);
static int repositioning;

static void place(HostWin *hw) {
    stage.dirty = 1;
    if (stage.window || !hw->window || hw->pw <= 0 || hw->ph <= 0) return;
    if (hw->fullscreen) return;
    int is_main = host_id(hw) == main_id;
    int bar = main_bar(hw);
    int ww = hw->pw * scale, wh = (hw->ph + bar) * scale;
    int cw = 0, chh = 0;
    SDL_GetWindowSize(hw->window, &cw, &chh);
    syncing++;
    if (cw != ww || chh != wh) {
        SDL_SetWindowSize(hw->window, ww, wh);
        redraw_after_resize(hw);
    }
    int x = screen_x + hw->content.left * scale;
    int y = screen_y + (hw->content.top - bar) * scale;
    int xa = x < desk_x ? desk_x : x;
    int ya = y < desk_y ? desk_y : y;
    int wx = 0, wy = 0;
    SDL_GetWindowPosition(hw->window, &wx, &wy);
    if (wx != xa || wy != ya) SDL_SetWindowPosition(hw->window, xa, ya);
    syncing--;
    if (is_main && (xa != x || ya != y)) {
        int nsx = xa - hw->content.left * scale;
        int nsy = ya + bar * scale - hw->content.top * scale;
        if (nsx != screen_x || nsy != screen_y) {
            screen_x = nsx;
            screen_y = nsy;
            reposition_after_origin_change(hw);
        }
    }
}

static void reposition_after_origin_change(HostWin *except) {
    if (repositioning) return;
    repositioning = 1;
    for (int i = 0; i < MAXHOST; i++) {
        HostWin *o = &hosts[i];
        if (o->window && o != except) place(o);
    }
    repositioning = 0;
}

static int panel_window(const HostWin *hw) {
    return host_id(hw) != main_id && wm_borderless_panel(hw->proc, hw->go_away, hw->title);
}

static void apply_title(HostWin *hw) {
    stage.dirty = 1;
    if (stage.window) return;
    int panel = panel_window(hw);
    int titled = !(hw->proc == 1 || hw->proc == 2 || hw->proc == 3) && !panel;
    const char *t = panel ? "" : (titled && hw->title[0] ? hw->title : rt_game.name);
    char utf8[1024];
    mac_to_utf8(t, utf8, sizeof utf8);
    SDL_SetWindowTitle(hw->window, utf8);
}

static int stacked[MAXHOST], nstacked;

static void leave_stack(int id) {
    int kept = 0;
    for (int i = 0; i < nstacked; i++)
        if (stacked[i] != id) stacked[kept++] = stacked[i];
    nstacked = kept;
}

static void top_of_stack(int id) {
    leave_stack(id);
    memmove(&stacked[1], &stacked[0], sizeof stacked[0] * (size_t)nstacked);
    stacked[0] = id;
    nstacked++;
}

static void apply_style(HostWin *hw) {
    int borderless = panel_window(hw);
    if (!stage.window && hw->borderless != borderless) {
        hw->borderless = borderless;
#if SDL_VERSION_ATLEAST(2, 0, 5)
        syncing++;
        SDL_SetWindowBordered(hw->window, borderless ? SDL_FALSE : SDL_TRUE);
        syncing--;
        if (hw->visible) top_of_stack(host_id(hw));
#endif
    }
    apply_title(hw);
}

static void follow_view(MenuTrack *mt) {
    WindowMetrics m;
    if (!window_metrics(mt->hw, &m)) return;
    for (; mt; mt = mt->parent) {
        mt->offx = m.offx;
        mt->offy = m.offy;
        mt->sx = m.sx;
        mt->sy = m.sy;
    }
}

static void window_to_texture_pixels(const MenuTrack *mt, int mpx, int mpy, int *tx, int *ty) {
    *tx = floor_d((mpx - mt->offx) / mt->sx);
    *ty = floor_d((mpy - mt->offy) / mt->sy);
}

static int in_menu_list(const MenuTrack *mt, int mpx, int mpy) {
    int tx = 0, ty = 0;
    window_to_texture_pixels(mt, mpx, mpy, &tx, &ty);
    int cx = tx, cy = ty - mt->bar;
    return cx >= mt->list_x && cx < mt->list_x + mt->list_w && cy >= mt->list_y && cy < mt->list_y + mt->list_h;
}

static int item_at_window_pixels(const MenuTrack *mt, int mpx, int mpy) {
    int tx = 0, ty = 0;
    window_to_texture_pixels(mt, mpx, mpy, &tx, &ty);
    int cy = ty - mt->bar;
    if (!in_menu_list(mt, mpx, mpy)) return 0;
    if (cy < mt->list_y + menu_edge()) return 0;
    int row = (cy - (mt->list_y + menu_edge())) / menu_row_height(mt->ml);
    if (row < 0 || row >= mt->ml->n) return 0;
    if (mt->ml->separator[row]) return 0;
    return row + 1;
}

static int bar_hit_window_pixels(const MenuTrack *mt, int mpx, int mpy) {
    if (mt->bar <= 0) return -1;
    int tx = 0, ty = 0;
    window_to_texture_pixels(mt, mpx, mpy, &tx, &ty);
    if (ty < 0 || ty >= mt->bar) return -1;
    return menu_bar_entry_at_x(tx);
}

static const MenuTrack *ancestor_at(const MenuTrack *mt, int mpx, int mpy) {
    if (in_menu_list(mt, mpx, mpy)) return NULL;
    const MenuTrack *a = mt->parent;
    while (a && !in_menu_list(a, mpx, mpy)) a = a->parent;
    return a;
}

static void draw_menu_overlay(const MenuTrack *mt, int hover) {
    if (mt->parent) draw_menu_overlay(mt->parent, mt->parent->open);
    if (desk_themed()) {
        draw_desk_menu(mt, hover);
        return;
    }
    int w = mt->list_w, h = mt->list_h;
    uint32_t *buf = (uint32_t *)malloc(sizeof(uint32_t) * (size_t)w * (size_t)h);
    if (!buf) return;
    draw_menu_list_pixels(mt->ml, hover, buf, w, h);
    SDL_Texture *tex = SDL_CreateTexture(mt->hw->renderer, SDL_PIXELFORMAT_ARGB8888,
                                         SDL_TEXTUREACCESS_STATIC, w, h);
    if (tex) {
        SDL_UpdateTexture(tex, NULL, buf, w * 4);
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_NONE);
        SDL_Rect dst = {mt->offx + (int)(mt->list_x * mt->sx + 0.5),
                        mt->offy + (int)((mt->bar + mt->list_y) * mt->sy + 0.5),
                        (int)(w * mt->sx + 0.5), (int)(h * mt->sy + 0.5)};
        SDL_RenderCopy(mt->hw->renderer, tex, NULL, &dst);
        SDL_DestroyTexture(tex);
    }
    free(buf);
}

static void request_close(HostWin *hw) {
    if (!hw) return;
    if (hw == &stage) {
        desk_close_asked();
        return;
    }
    if (hw->go_away) {
        plat_post_mouse_down((Point){hw->content.top, hw->content.left}, hw->macw, inGoAway, 0);
        return;
    }
    if (host_id(hw) == main_id) {
        uint32_t choice = game_menu_choice("Close");
        if (!choice) choice = game_menu_choice("Quit");
        if (choice) plat_post_mouse_down((Point){0, 0}, 0, inMenuBar, choice);
    }
}

static void menu_mouse(const HostWin *hw, Uint32 from, int x, int y, int *mpx, int *mpy) {
    SDL_Window *w = SDL_GetWindowFromID(from);
    int fx = 0, fy = 0, tx = 0, ty = 0;
    if (w && w != hw->window) {
        SDL_GetWindowPosition(w, &fx, &fy);
        SDL_GetWindowPosition(hw->window, &tx, &ty);
    }
    *mpx = x + fx - tx;
    *mpy = y + fy - ty;
}

/* Returns the chosen item (1-based), 0 for cancel, -2 to switch to another bar menu (in
 * *switch_to), -3 when the window was asked to close, or -4 to go back from a submenu to the list
 * it was opened from. */
#define SUBMENU_LEAVE_MS 200
static int show_menu_list(MenuTrack *mt, int *mouse_px, int *mouse_py, int *switch_to) {
    HostWin *hw = mt->hw;
    Uint32 wid = SDL_GetWindowID(hw->window);
    show_system_pointer();
    int hover = -1, last_hover = -2, last_hover_bar = -2, dirty = 1, first_release = 1;
    int leaving = 0;
    Uint32 left_at = 0;
    for (;;) {
        int hover_bar = mt->bar_idx >= 0 ? bar_hit_window_pixels(mt, *mouse_px, *mouse_py) : -1;
        hover = item_at_window_pixels(mt, *mouse_px, *mouse_py);
        if (mt->submenus && hover > 0 && mt->ml->enabled[hover - 1] && mt->ml->submenu[hover - 1]) return hover;
        const MenuTrack *over = ancestor_at(mt, *mouse_px, *mouse_py);
        int other = over ? item_at_window_pixels(over, *mouse_px, *mouse_py) : 0;
        if (other > 0 && other != over->open) {
            if (!leaving) left_at = SDL_GetTicks();
            leaving = 1;
            if (SDL_GetTicks() - left_at >= SUBMENU_LEAVE_MS) return -4;
        } else {
            leaving = 0;
        }
        if (hover != last_hover || hover_bar != last_hover_bar) {
            if (hover_bar >= 0 && hover_bar != mt->bar_idx) highlight_bar = hover_bar;
            else highlight_bar = mt->bar_idx;
            last_hover = hover;
            last_hover_bar = hover_bar;
            dirty = 1;
        }
        if (stage.window && stage.dirty) {
            stage.dirty = 0;
            follow_view(mt);
            dirty = 1;
        }
        if (dirty) {
            draw_window_base(hw);
            draw_menu_overlay(mt, hover);
            save_hostshot(hw->renderer);
            SDL_RenderPresent(hw->renderer);
            dirty = 0;
        }
        SDL_Event ev;
        if (!tracking_event(&ev, 20)) continue;
        do {
            switch (ev.type) {
            case SDL_MOUSEMOTION:
                if (ev.motion.windowID == wid || (ev.motion.state & SDL_BUTTON_LMASK))
                    menu_mouse(hw, ev.motion.windowID, ev.motion.x, ev.motion.y, mouse_px, mouse_py);
                break;
            case SDL_MOUSEBUTTONDOWN:
                if (ev.button.button != SDL_BUTTON_LEFT) break;
                if (ev.button.windowID != wid) return 0;
                *mouse_px = ev.button.x;
                *mouse_py = ev.button.y;
                if (mt->bar_idx >= 0) {
                    int hb = bar_hit_window_pixels(mt, *mouse_px, *mouse_py);
                    if (hb >= 0) {
                        if (hb == mt->bar_idx) return 0;
                        *switch_to = hb;
                        return -2;
                    }
                }
                {
                    int it = item_at_window_pixels(mt, *mouse_px, *mouse_py);
                    if (it > 0) {
                        if (mt->ml->enabled[it - 1]) return it;
                        break;
                    }
                }
                if (ancestor_at(mt, *mouse_px, *mouse_py)) break;
                return 0;
            case SDL_MOUSEBUTTONUP:
                if (ev.button.button != SDL_BUTTON_LEFT) break;
                menu_mouse(hw, ev.button.windowID, ev.button.x, ev.button.y, mouse_px, mouse_py);
                {
                    int it = item_at_window_pixels(mt, *mouse_px, *mouse_py);
                    if (it > 0 && mt->ml->enabled[it - 1]) return it;
                    const MenuTrack *up = ancestor_at(mt, *mouse_px, *mouse_py);
                    if (up) {
                        it = item_at_window_pixels(up, *mouse_px, *mouse_py);
                        if (it > 0 && it != up->open && up->ml->enabled[it - 1]) {
                            SDL_PushEvent(&ev);
                            return -4;
                        }
                        break;
                    }
                    if (first_release) {
                        first_release = 0;
                        if (mt->bar_idx >= 0) {
                            int hb = bar_hit_window_pixels(mt, *mouse_px, *mouse_py);
                            if (hb >= 0 && hb != mt->bar_idx) {
                                *switch_to = hb;
                                return -2;
                            }
                            if (hb != mt->bar_idx) return 0;
                        }
                    }
                }
                break;
            case SDL_KEYDOWN:
                if (ev.key.keysym.scancode == SDL_SCANCODE_ESCAPE) return 0;
                if ((ev.key.keysym.scancode == SDL_SCANCODE_RETURN ||
                     ev.key.keysym.scancode == SDL_SCANCODE_KP_ENTER) && hover > 0)
                    return hover;
                break;
            case SDL_WINDOWEVENT:
                if (ev.window.windowID == wid) {
                    if (ev.window.event == SDL_WINDOWEVENT_CLOSE) return -3;
                    if (ev.window.event == SDL_WINDOWEVENT_EXPOSED ||
                        ev.window.event == SDL_WINDOWEVENT_SHOWN ||
                        ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
                        dirty = 1;
                }
                break;
            case SDL_QUIT:
                return -3;
            default:
                break;
            }
            if (ev.type == SDL_MOUSEMOTION) break;
        } while (host_poll_event(&ev));
    }
}

/* A list with the submenus it opens. Returns as show_menu_list does; *menu becomes the menu the
 * chosen item belongs to. */
static int show_menu_tree(MenuTrack *mt, uint32_t mac, int depth, uint32_t *menu, int *mpx, int *mpy, int *switch_to) {
    mt->submenus = depth < 8;
    for (;;) {
        int result = show_menu_list(mt, mpx, mpy, switch_to);
        *menu = mac;
        uint32_t child = result > 0 ? mt->ml->submenu[result - 1] : 0;
        if (!child) return result;
        MenuList *sub = (MenuList *)malloc(sizeof *sub);
        if (!sub) return 0;
        build_menu_list(child, 0, 0, sub);
        int lw = menu_list_width(sub), lh = menu_list_height(sub);
        MenuTrack st = *mt;
        st.ml = sub;
        st.list_y = mt->list_y + (result - 1) * menu_row_height(mt->ml) + menu_edge() - 1;
        st.list_x = mt->list_x + mt->list_w + lw <= mt->hw->pw ? mt->list_x + mt->list_w : mt->list_x - lw;
        if (st.list_x < 0) st.list_x = 0;
        if (st.list_y + lh > mt->hw->ph) st.list_y = mt->hw->ph - lh;
        if (st.list_y < 0) st.list_y = 0;
        st.list_w = lw;
        st.list_h = lh;
        st.open = 0;
        st.parent = mt;
        mt->open = result;
        result = depth < 8 ? show_menu_tree(&st, child, depth + 1, menu, mpx, mpy, switch_to) : 0;
        mt->open = 0;
        free(sub);
        if (result != -4) return result;
    }
}

static void enhance(Enhancement e) {
    if (e.action == ENHANCE_PREFERENCES) prefs_wanted = 1;
    if (e.action == ENHANCE_FULLSCREEN) toggle_fullscreen();
    if (e.action == ENHANCE_SCALE) plat_set_ui_scale(e.value);
    if (e.action == ENHANCE_FRAMING) setting_set("video.framing", e.value);
    if (e.action == ENHANCE_PICTURE) setting_set("video.filter", e.value);
}

static void menu_bar_track(HostWin *hw, int entry_idx, int start_px, int start_py) {
    if (entry_idx < 0 || entry_idx >= nbar_entries) return;
    if (menu_dirty) rebuild_menubar();
    int idx = entry_idx;
    int mpx = start_px, mpy = start_py;
    for (;;) {
        if (idx < 0 || idx >= nbar_entries) break;
        BarEntry *e = &bar_entries[idx];
        if (!e->enabled) break;
        MenuList ml;
        build_menu_list(e->mac, e->special, 0, &ml);
        if (ml.n <= 0) break;
        int lw = menu_list_width(&ml), lh = menu_list_height(&ml);
        int lx = e->x, ly = 0;
        if (lx + lw > hw->pw) lx = hw->pw - lw;
        if (lx < 0) lx = 0;
        if (ly + lh > hw->ph) ly = hw->ph - lh;
        if (ly < 0) ly = 0;
        WindowMetrics wm;
        if (!window_metrics(hw, &wm)) break;
        MenuTrack mt = {hw, &ml, idx, lx, ly, lw, lh, wm.bar, wm.offx, wm.offy, wm.sx, wm.sy, 0, 0, NULL};
        highlight_bar = idx;
        int switch_to = -1;
        uint32_t menu = e->mac;
        int result = show_menu_tree(&mt, e->mac, 0, &menu, &mpx, &mpy, &switch_to);
        highlight_bar = -1;
        hw->dirty = 1;
        if (result == -2 && switch_to >= 0 && switch_to < nbar_entries) {
            idx = switch_to;
            continue;
        }
        if (result == -3) {
            request_close(hw);
        } else if (result > 0) {
            if (e->special) {
                enhance(enhancement_at(result - 1));
            } else {
                uint32_t choice = ((uint32_t)(uint16_t)menu_get_id(menu) << 16) | (uint32_t)result;
                plat_post_mouse_down((Point){0, 0}, 0, inMenuBar, choice);
            }
        }
        break;
    }
    if (host(main_id)) host(main_id)->dirty = 1;
}

static uint32_t named_menu_choice(const char *menu_title, const char *item) {
    for (int i = 0; i < menu_bar_count(); i++) {
        uint32_t m = menu_bar_get(i);
        char t[256];
        menu_get_title(m, t, sizeof t);
        if (rt_stricmp(t, menu_title)) continue;
        for (int k = 1; k <= menu_count_items(m); k++) {
            char it[256];
            MenuItemState st;
            menu_item_text(m, k, it, sizeof it);
            menu_item_state(m, k, &st);
            if (!st.separator && st.enabled && !rt_stricmp(it, item))
                return ((uint32_t)(uint16_t)menu_get_id(m) << 16) | (uint32_t)k;
        }
        return 0;
    }
    return 0;
}

static uint32_t game_menu_choice(const char *item) {
    uint32_t choice = named_menu_choice("Game", item);
    if (!choice) choice = named_menu_choice("File", item);
    return choice;
}

static SDL_Surface *app_icon_surface;

static void create_app_icon_surface(void) {
    if (!rt_game.icons || rt_game.icon_count <= 0) return;
    const RtIcon *best = NULL;
    int best_diff = 0;
    for (int i = 0; i < rt_game.icon_count; i++) {
        const RtIcon *ic = &rt_game.icons[i];
        if (!ic->rgba || ic->width <= 0 || ic->height <= 0) continue;
        int diff = ic->width > 48 ? ic->width - 48 : 48 - ic->width;
        if (!best || diff < best_diff || (diff == best_diff && ic->width > best->width)) {
            best = ic;
            best_diff = diff;
        }
    }
    if (!best) return;
#if SDL_BYTEORDER == SDL_BIG_ENDIAN
    Uint32 rmask = 0xFF000000u, gmask = 0x00FF0000u, bmask = 0x0000FF00u, amask = 0x000000FFu;
#else
    Uint32 rmask = 0x000000FFu, gmask = 0x0000FF00u, bmask = 0x00FF0000u, amask = 0xFF000000u;
#endif
    app_icon_surface = SDL_CreateRGBSurfaceFrom((void *)best->rgba, best->width, best->height, 32,
                                               best->width * 4, rmask, gmask, bmask, amask);
}

static void keep_modal_frame_above_main(HostWin *hw) {
    if (hw->transient_for == main_id || !wm_modal_frame(hw->proc)) return;
    hw->transient_for = main_id;
#if SDL_VERSION_ATLEAST(2, 0, 5)
    SDL_SetWindowModalFor(hw->window, host(main_id)->window);
#endif
}

static int windows_to_raise(const int *wanted, int count) {
    int below = nstacked;
    while (count > 0) {
        int at = below - 1;
        while (at >= 0 && stacked[at] != wanted[count - 1]) at--;
        if (at < 0) break;
        below = at;
        count--;
    }
    return count;
}

static void raise_in_place(int id, int front) {
    HostWin *hw = host(id);
    hw->restacked = !front;
    hw->restacked_ms = SDL_GetTicks();
    syncing++;
    SDL_RaiseWindow(hw->window);
    syncing--;
    top_of_stack(id);
}

void plat_win_order(const int *front_to_back, int count, int host_raised_front) {
    if (stage.window) return;
    int visible[MAXHOST], nvisible = 0, above = main_id != 0;
    for (int i = 0; i < count; i++) {
        HostWin *hw = host(front_to_back[i]);
        if (!hw) continue;
        if (front_to_back[i] == main_id) above = 0;
        if (above) keep_modal_frame_above_main(hw);
        if (hw->visible) visible[nvisible++] = front_to_back[i];
    }
    if (host_raised_front && nvisible) top_of_stack(visible[0]);
    for (int i = windows_to_raise(visible, nvisible) - 1; i >= 0; i--) raise_in_place(visible[i], i == 0);
}

static int focus_follows_restacking(HostWin *hw) {
    int follows = hw->restacked && SDL_GetTicks() - hw->restacked_ms < RESTACK_SETTLE_MS;
    hw->restacked = 0;
    return follows;
}

int plat_win_create(uint32_t macw, int proc, int go_away, const char *title) {
    if (plat_headless) return 0;
    int id = 0;
    for (int i = 0; i < MAXHOST && !id; i++)
        if (!hosts[i].window) id = i + 1;
    if (!id) rt_fatal("too many native windows");
    HostWin *hw = &hosts[id - 1];
    memset(hw, 0, sizeof *hw);
    hw->macw = macw;
    hw->proc = proc;
    hw->go_away = go_away;
    hw->grow = proc == 0 || proc == 8;
    hw->enabled = 1;
    snprintf(hw->title, sizeof hw->title, "%s", title);
    if (stage.window) {
        hw->window = stage.window;
        hw->renderer = stage.renderer;
        return id;
    }
    Uint32 flags = SDL_WINDOW_HIDDEN;
    if (hw->grow) flags |= SDL_WINDOW_RESIZABLE;
    syncing++;
    hw->window = SDL_CreateWindow("", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, 100, 100, flags);
    syncing--;
    if (!hw->window) rt_fatal("cannot create an SDL window: %s", SDL_GetError());
    if (app_icon_surface) SDL_SetWindowIcon(hw->window, app_icon_surface);
    hw->renderer = SDL_CreateRenderer(hw->window, -1, SDL_RENDERER_ACCELERATED);
    if (!hw->renderer) hw->renderer = SDL_CreateRenderer(hw->window, -1, 0);
    if (!hw->renderer) rt_fatal("cannot create an SDL renderer: %s", SDL_GetError());
    apply_style(hw);
    place(hw);
    return id;
}

void plat_win_destroy(int id) {
    HostWin *hw = host(id);
    if (!hw) return;
    if (id == main_id) plat_win_set_main(0);
    leave_stack(id);
    syncing++;
    drop_window_textures(hw);
    if (stage.window) {
        if (!desk_open) touch_text_field(hw->macw, NULL);
        stage.dirty = 1;
    } else {
        if (hw->renderer) SDL_DestroyRenderer(hw->renderer);
        if (hw->window) SDL_DestroyWindow(hw->window);
    }
    syncing--;
    free(hw->conv);
    free(hw->plain);
    damage_free(&hw->damage);
    memset(hw, 0, sizeof *hw);
}

void plat_win_set_title(int id, const char *title) {
    HostWin *hw = host(id);
    if (!hw) return;
    snprintf(hw->title, sizeof hw->title, "%s", title);
    apply_style(hw);
}

void plat_win_set_frame(int id, Rect content, uint32_t pixels, int width, int height, int depth, uint32_t ctab) {
    HostWin *hw = host(id);
    if (!hw) return;
    hw->content = content;
    hw->pixels = pixels;
    hw->pw = width;
    hw->ph = height;
    hw->depth = depth;
    hw->ctab = ctab;
    if (hw->pending_grow && hw->pending_grow_w == width && hw->pending_grow_h == height)
        hw->pending_grow = 0;
    hw->dirty = 1;
    place(hw);
}

void plat_win_set_fullscreen(int id, int fullscreen) {
    HostWin *hw = host(id);
    if (!hw) return;
    fullscreen = fullscreen ? 1 : 0;
    if (hw->fullscreen == fullscreen) return;
    hw->fullscreen = fullscreen;
    hw->dirty = 1;
    if (stage.window) return;
    syncing++;
    SDL_SetWindowFullscreen(hw->window, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    syncing--;
    if (!fullscreen) place(hw);
    hw->dirty = 1;
}

void plat_win_show(int id, int show, int activate) {
    HostWin *hw = host(id);
    if (!hw) return;
    if (stage.window) {
        hw->visible = show ? 1 : 0;
        hw->dirty = stage.dirty = 1;
        if (show && activate) active_id = id;
        if (!show && !desk_open) touch_text_field(hw->macw, NULL);
        return;
    }
    syncing++;
    if (show) {
        if (!hw->visible) {
#ifdef SDL_HINT_WINDOW_NO_ACTIVATION_WHEN_SHOWN
            SDL_SetHint(SDL_HINT_WINDOW_NO_ACTIVATION_WHEN_SHOWN, activate ? "0" : "1");
#endif
            SDL_ShowWindow(hw->window);
            top_of_stack(id);
            hw->restacked = !activate;
            hw->restacked_ms = SDL_GetTicks();
            hw->frame_pending = 1;
            hw->shown_ms = SDL_GetTicks();
        }
        hw->visible = 1;
        if (activate) {
            SDL_RaiseWindow(hw->window);
            top_of_stack(id);
            active_id = id;
#if SDL_VERSION_ATLEAST(2, 0, 5)
            if (hw->enabled) SDL_SetWindowInputFocus(hw->window);
#endif
        }
    } else {
        if (hw->visible) SDL_HideWindow(hw->window);
        leave_stack(id);
        hw->visible = 0;
    }
    syncing--;
    if (show) redraw_after_resize(hw);
    hw->dirty = 1;
}

void plat_win_activate(int id) {
    HostWin *hw = host(id);
    if (!hw || !hw->visible) return;
    if (stage.window) {
        active_id = id;
        stage.dirty = 1;
        return;
    }
    syncing++;
    SDL_RaiseWindow(hw->window);
    top_of_stack(id);
    hw->restacked = 0;
#if SDL_VERSION_ATLEAST(2, 0, 5)
    if (hw->enabled) SDL_SetWindowInputFocus(hw->window);
#endif
    active_id = id;
    syncing--;
}

void plat_win_enable(int id, int enable) {
    HostWin *hw = host(id);
    if (hw) hw->enabled = enable ? 1 : 0;
}

void plat_win_dirty(int id) {
    HostWin *hw = host(id);
    if (hw) hw->dirty = 1;
}

void plat_win_set_main(int id) {
    if (id == main_id || plat_headless) return;
    int old = main_id;
    main_id = id;
    screen_x = desk_x;
    screen_y = desk_y;
    HostWin *ow = host(old), *mw = host(id);
    if (ow) apply_style(ow);
    if (mw) apply_style(mw);
    menu_dirty = 1;
    if (menu_dirty) rebuild_menubar();
    for (int i = 0; i < MAXHOST; i++) {
        HostWin *hw = &hosts[i];
        if (!hw->window) continue;
        hw->transient_for = 0;
        place(hw);
        hw->dirty = 1;
    }
}

int plat_win_read_pixel(int id, int x, int y, uint32_t *rgb) {
    HostWin *hw = host(id);
    if (!hw || !hw->renderer || !rgb || x < 0 || y < 0) return 0;
    uint32_t px = 0;
    SDL_Rect r = {x, y, 1, 1};
    if (SDL_RenderReadPixels(hw->renderer, &r, SDL_PIXELFORMAT_ARGB8888, &px, 4) != 0) return 0;
    *rgb = px & 0xFFFFFFu;
    return 1;
}

void plat_text_field(uint32_t win, const Rect *field) {
    if (stage.window && !desk_open) touch_text_field(win, field);
}

int plat_popup_menu(uint32_t m, Rect control, int cur) {
    if (plat_headless) return -1;
    MenuList ml;
    build_menu_list(m, 0, cur, &ml);
    if (ml.n <= 0) return 0;
    HostWin *hw = stage.window ? &stage : host(active_id);
    if (!hw || !hw->visible || !hw->enabled) {
        for (int i = 0; i < MAXHOST && !hw; i++) {
            HostWin *h = &hosts[i];
            if (!h->window || !h->visible || !h->enabled) continue;
            Point mid = {(int16_t)((control.top + control.bottom) / 2), (int16_t)((control.left + control.right) / 2)};
            if (pt_in_rect(mid, h->content)) hw = h;
        }
    }
    if (!hw) hw = host(main_id);
    if (!hw) {
        for (int i = 0; i < MAXHOST; i++)
            if (hosts[i].window && hosts[i].visible) { hw = &hosts[i]; break; }
    }
    if (!hw) return 0;
    int lw = menu_list_width(&ml), lh = menu_list_height(&ml);
    int lx = control.left - hw->content.left;
    int ly = control.bottom + 1 - hw->content.top;
    if (ly + lh > hw->ph) ly = control.top - 1 - lh - hw->content.top;
    if (lx + lw > hw->pw) lx = hw->pw - lw;
    if (lx < 0) lx = 0;
    if (ly + lh > hw->ph) ly = hw->ph - lh;
    if (ly < 0) ly = 0;
    WindowMetrics wm;
    if (!window_metrics(hw, &wm)) return 0;
    int mpx = wm.offx + (int)((mouse.h - hw->content.left) * wm.sx + 0.5);
    int mpy = wm.offy + (int)((mouse.v - hw->content.top + wm.bar) * wm.sy + 0.5);
    MenuTrack mt = {hw, &ml, -1, lx, ly, lw, lh, wm.bar, wm.offx, wm.offy, wm.sx, wm.sy, 0, 0, NULL};
    int switch_to = -1;
    int result = show_menu_list(&mt, &mpx, &mpy, &switch_to);
    if (result == -3) {
        request_close(hw);
        result = 0;
    }
    hw->dirty = 1;
    button = host_button_held();
    return result > 0 ? result : 0;
}

int plat_win_track_grow(int id, int *width, int *height) {
    HostWin *hw = host(id);
    if (!hw) return 0;
    if (stage.window) return dock_of(hw) ? 0 : stage_track_grow(hw, width, height);
    int w0 = hw->pw, h0 = hw->ph;
    int dx = 0, dy = 0, done = 0, cancelled = 0;
    Uint32 wid = SDL_GetWindowID(hw->window);
    SDL_Event ev;
    while (!done && !cancelled) {
        while (host_poll_event(&ev)) {
            if (ev.type == SDL_MOUSEMOTION) {
                dx += ev.motion.xrel;
                dy += ev.motion.yrel;
                if (ev.motion.windowID == wid) {
                    int bar = main_bar(hw);
                    mouse.h = (int16_t)(hw->content.left + floor_div(ev.motion.x, scale));
                    mouse.v = (int16_t)(hw->content.top + floor_div(ev.motion.y - bar * scale, scale));
                }
            } else if (ev.type == SDL_MOUSEBUTTONUP && ev.button.button == SDL_BUTTON_LEFT) {
                done = 1;
            } else if (ev.type == SDL_KEYDOWN && ev.key.keysym.scancode == SDL_SCANCODE_ESCAPE) {
                cancelled = 1;
            } else if (ev.type == SDL_WINDOWEVENT && ev.window.windowID == wid &&
                       ev.window.event == SDL_WINDOWEVENT_CLOSE) {
                cancelled = 1;
            } else if (ev.type == SDL_QUIT) {
                cancelled = 1;
            }
        }
        if (!done && !cancelled) {
            Uint32 mb = SDL_GetMouseState(NULL, NULL);
            if (!(mb & SDL_BUTTON(SDL_BUTTON_LEFT))) done = 1;
            else SDL_Delay(10);
        }
    }
    button = 0;
    int nw = w0 + floor_div(dx, scale);
    int nh = h0 + floor_div(dy, scale);
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    if (cancelled || (nw == w0 && nh == h0)) return 0;
    *width = nw;
    *height = nh;
    return 1;
}

static int key_host_enabled(void) {
    if (stage.window) return 1;
    HostWin *hw = host_by_window(SDL_GetKeyboardFocus());
    if (!hw) hw = host(active_id);
    if (!hw) hw = host(main_id);
    return hw && hw->enabled;
}

static void update_mouse_for(HostWin *hw, int px, int py) {
    WindowMetrics m;
    if (!window_metrics(hw, &m)) return;
    if (hw == &stage && desk_open) {
        mouse_from_view(px, py);
        return;
    }
    int x = floor_d((px - m.offx) / m.sx);
    int y = floor_d((py - m.offy) / m.sy) - m.bar;
    if (hw->fullscreen) {
        if (x < 0) x = 0;
        if (x >= hw->pw) x = hw->pw - 1;
        if (y < -m.bar) y = -m.bar;
        if (y >= hw->ph) y = hw->ph - 1;
    }
    mouse.h = (int16_t)(hw->content.left + x);
    mouse.v = (int16_t)(hw->content.top + y);
}

static int pending_key_code = -1;
static int text_expected;
static int text_repeat;

enum { CHORD_KEYS = modCmdKey | modOptionKey, CHORD_TEXT_MS = 60 };
static struct {
    int ch;
    uint16_t mods;
    Uint32 pressed_ms, text_ms;
} chord;

static void type_brief_key(int ch, uint16_t mods) {
    int key = mac_key_for_char(ch);
    uint32_t msg = (uint32_t)key << 8 | (uint32_t)ch;
    set_brief_key(key, 1);
    post_key(0, msg, mods);
    set_brief_key(key, 0);
    post_key_up(msg, mods);
}

static void post_soft_text(const char *utf8) {
    while (*utf8) {
        uint32_t code = utf8_next(&utf8);
        if (!code) continue;
        chord.ch = 0;
        chord.text_ms = SDL_GetTicks();
        type_brief_key(mac_roman_from_unicode(code) & 0xFF, plat_modifiers());
    }
}

static void type_chord(void) {
    int ch = chord.ch;
    chord.ch = 0;
    if (ch) type_brief_key(ch, chord.mods);
}

static void type_unanswered_chord(Uint32 now) {
    if (now - chord.pressed_ms >= CHORD_TEXT_MS) type_chord();
}

static void press_chord(int ch) {
    Uint32 now = SDL_GetTicks();
    uint16_t mods = plat_modifiers();
    type_chord();
    if (!(mods & CHORD_KEYS) || (chord.text_ms && now - chord.text_ms < CHORD_TEXT_MS)) return;
    chord.ch = ch;
    chord.mods = mods;
    chord.pressed_ms = now;
}

static int soft_keyboard_handles(const SDL_Event *ev) {
    if (!stage.window || desk_open) return 0;
    if (ev->type == SDL_TEXTINPUT) {
        if (!keyboard_raised()) return 0;
        text_expected = 0;
        post_soft_text(ev->text.text);
        return 1;
    }
    if (ev->type != SDL_KEYDOWN && ev->type != SDL_KEYUP) return 0;
    SDL_Scancode sc = ev->key.keysym.scancode;
    int typed = special_char_sc(sc) < 0 && control_char_sc(sc) < 0 ? mac_key_char(mac_keycode_sc(sc)) : 0;
    if (keyboard_raised() && typed) {
        if (ev->type == SDL_KEYDOWN) press_chord(typed);
        return 1;
    }
    set_brief_key(mac_keycode_sc(sc), ev->type == SDL_KEYDOWN);
    return 0;
}

static void main_window_moved(HostWin *hw, int client_x, int client_y) {
    if (host_id(hw) != main_id || hw->fullscreen || syncing || repositioning) return;
    int x = client_x - hw->content.left * scale;
    int y = client_y + (main_bar(hw) - hw->content.top) * scale;
    if (x == screen_x && y == screen_y) return;
    screen_x = x;
    screen_y = y;
    reposition_after_origin_change(hw);
}

enum { FRAME_SETTLE_MS = 500 };

static void put_back_after_framing(HostWin *hw) {
    if (host_id(hw) == main_id || !hw->frame_pending || syncing || repositioning) return;
    hw->frame_pending = 0;
    if (SDL_GetTicks() - hw->shown_ms < FRAME_SETTLE_MS) place(hw);
}

static void note_window_focus(const SDL_Event *ev) {
    if (ev->type != SDL_WINDOWEVENT) return;
    if (ev->window.event != SDL_WINDOWEVENT_FOCUS_GAINED && ev->window.event != SDL_WINDOWEVENT_FOCUS_LOST) return;
    sound_host_focus(SDL_GetKeyboardFocus() != NULL);
}

static void handle_sdl_event(const SDL_Event *ev) {
    note_window_focus(ev);
    if (stage.window && stage_handles(ev)) return;
    if (soft_keyboard_handles(ev)) return;
    switch (ev->type) {
    case SDL_QUIT: {
        HostWin *hw = desk_open ? &stage : host(main_id);
        if (hw) request_close(hw);
        else exit(0);
        break;
    }
    case SDL_WINDOWEVENT: {
        HostWin *hw = host_by_id(ev->window.windowID);
        if (!hw) break;
        switch (ev->window.event) {
        case SDL_WINDOWEVENT_FOCUS_GAINED:
            if (focus_follows_restacking(hw)) break;
            active_id = host_id(hw);
            if (!syncing && hw->visible && hw->enabled) wm_host_activated(hw->macw);
            break;
        case SDL_WINDOWEVENT_CLOSE:
            request_close(hw);
            break;
        case SDL_WINDOWEVENT_MOVED:
            main_window_moved(hw, ev->window.data1, ev->window.data2);
            put_back_after_framing(hw);
            break;
        case SDL_WINDOWEVENT_EXPOSED:
        case SDL_WINDOWEVENT_SHOWN:
        case SDL_WINDOWEVENT_RESTORED:
            hw->dirty = hw->exposed = 1;
            break;
        case SDL_WINDOWEVENT_SIZE_CHANGED: {
            redraw_after_resize(hw);
            if (hw->fullscreen || syncing) break;
            int bar = main_bar(hw);
            int ew = hw->pw * scale, eh = (hw->ph + bar) * scale;
            if (plat_headless || !hw->visible) break;
            if (ev->window.data1 == ew && ev->window.data2 == eh) {
                hw->pending_grow = 0;
                break;
            }
            int nw = ev->window.data1 / scale;
            int nh = ev->window.data2 / scale - bar;
            if (nw >= 1 && nh >= 1 && (nw != hw->pw || nh != hw->ph)) {
                hw->pending_grow = 1;
                hw->pending_grow_w = nw;
                hw->pending_grow_h = nh;
                hw->pending_grow_ms = SDL_GetTicks();
            }
            break;
        }
        default:
            break;
        }
        break;
    }
    case SDL_MOUSEMOTION: {
        HostWin *hw = host_by_id(ev->motion.windowID);
        if (hw && hw->enabled) update_mouse_for(hw, ev->motion.x, ev->motion.y);
        break;
    }
    case SDL_MOUSEBUTTONDOWN: {
        if (ev->button.button != SDL_BUTTON_LEFT) break;
        HostWin *hw = host_by_id(ev->button.windowID);
        if (!hw || !hw->enabled) break;
        active_id = host_id(hw);
        if (!syncing && hw->visible) wm_host_activated(hw->macw);
        int bar = main_bar(hw);
        if (bar) {
            WindowMetrics m;
            int tx = 0, ty = -1;
            if (window_metrics(hw, &m)) {
                tx = floor_d((ev->button.x - m.offx) / m.sx);
                ty = floor_d((ev->button.y - m.offy) / m.sy);
            }
            if (ty >= 0 && ty < bar) {
                if (menu_dirty) rebuild_menubar();
                int idx = menu_bar_entry_at_x(tx);
                if (idx >= 0) menu_bar_track(hw, idx, ev->button.x, ev->button.y);
                break;
            }
        }
        update_mouse_for(hw, ev->button.x, ev->button.y);
        button = 1;
        push_full(evMouseDown, 0, plat_modifiers() & ~modBtnState, mouse, hw->macw, 0, 0);
        break;
    }
    case SDL_MOUSEBUTTONUP: {
        if (ev->button.button != SDL_BUTTON_LEFT) break;
        HostWin *hw = host_by_id(ev->button.windowID);
        if (hw) update_mouse_for(hw, ev->button.x, ev->button.y);
        button = 0;
        push_event(evMouseUp, 0, plat_modifiers());
        break;
    }
    case SDL_KEYDOWN: {
        if (!key_host_enabled()) {
            int mk = mac_keycode_sc(ev->key.keysym.scancode);
            set_key(mk, 1);
            break;
        }
        SDL_Scancode sc = ev->key.keysym.scancode;
        int mk = mac_keycode_sc(sc);
        set_key(mk, 1);
        int repeat = ev->key.repeat ? 1 : 0;
        uint16_t mods = plat_modifiers();
        int special = special_char_sc(sc);
        if (special >= 0) {
            text_expected = 0;
            post_key(repeat, (uint32_t)((mk & 0xFF) << 8) | (uint32_t)special, mods);
        } else if ((mods & modCmdKey) && command_char_sc(sc)) {
            text_expected = 0;
            post_key(repeat, (uint32_t)((mk & 0xFF) << 8) | (uint32_t)command_char_sc(sc), mods);
        } else if (control_char_sc(sc) >= 0) {
            text_expected = 0;
            post_key(repeat, (uint32_t)(((mk < 0 ? 0 : mk) & 0xFF) << 8) | (uint32_t)control_char_sc(sc), mods);
        } else {
            pending_key_code = mk;
            text_expected = 1;
            text_repeat = repeat;
        }
        break;
    }
    case SDL_KEYUP: {
        int mk = mac_keycode_sc(ev->key.keysym.scancode);
        if (!stage.window || desk_open) set_key(mk, 0);
        post_key_up((uint32_t)(((mk < 0 ? 0 : mk) & 0xFF) << 8), plat_modifiers());
        break;
    }
    case SDL_TEXTINPUT: {
        if (!text_expected || !key_host_enabled()) break;
        text_expected = 0;
        const char *p = ev->text.text;
        uint16_t mods = plat_modifiers();
        while (*p) {
            uint32_t cp = utf8_next(&p);
            int ch = mac_roman_from_unicode(cp);
            if ((mods & modCmdKey) && ch < 0x20 && ch != 0x0D && ch != 0x08 && ch != 0x09 && ch != 0x1B) continue;
            if (ch == 0x0D && pending_key_code < 0) pending_key_code = 0x24;
            post_key(text_repeat, (uint32_t)(((pending_key_code < 0 ? 0 : pending_key_code) & 0xFF) << 8) |
                                     (uint32_t)ch, mods);
        }
        break;
    }
    default:
        break;
    }
}

static int automatic_scale(void) {
    SDL_Rect room;
    if (SDL_GetDisplayUsableBounds(0, &room) != 0 || room.w <= 0) return LEAST_MENU_SCALE;
    return scale_to_fit(room.w, room.h, screen_fixed, screen_w, screen_h);
}

static void choose_screen_size(void) {
    if (desk_open && !screen_fixed) {
        desk_screen_size(&screen_w, &screen_h);
    } else if (stage.window && !screen_fixed) {
        screen_w = STAGE_DEFAULT_W;
        screen_h = STAGE_DEFAULT_H;
    }
    if (!stage.window && !plat_headless && scale < 1) scale = automatic_scale();
    if (stage.window) {
        desk_w = screen_w * scale;
        desk_h = screen_h * scale;
    } else if (!plat_headless) {
        SDL_Rect wa;
        if (SDL_GetDisplayUsableBounds(0, &wa) == 0) {
            desk_x = wa.x;
            desk_y = wa.y;
            desk_w = wa.w > 0 ? wa.w : 1280;
            desk_h = wa.h > 0 ? wa.h : 720;
        } else {
            SDL_DisplayMode mode;
            if (SDL_GetDesktopDisplayMode(0, &mode) == 0) {
                desk_x = desk_y = 0;
                desk_w = mode.w > 0 ? mode.w : 1280;
                desk_h = mode.h > 0 ? mode.h : 720;
            } else {
                desk_x = desk_y = 0;
                desk_w = 1280;
                desk_h = 720;
            }
        }
        if (!screen_fixed) {
            screen_w = desk_w / scale;
            screen_h = desk_h / scale;
        }
    } else {
        desk_x = desk_y = 0;
        desk_w = screen_w * scale;
        desk_h = screen_h * scale;
    }
    screen_x = desk_x;
    screen_y = desk_y;
    int least_w = screen_fixed ? 512 : 640, least_h = screen_fixed ? 342 : 480;
    if (screen_w < least_w) screen_w = least_w;
    if (screen_h < least_h) screen_h = least_h;
    if (screen_w > 4095) screen_w = 4095;
    if (screen_h > 4095) screen_h = 4095;
}

static void host_settings_path(char *out, int n) {
    snprintf(out, (size_t)n, "%s%csettings.ini", data_dir, RT_PATH_SEP);
}

static void window_scale_changed(int chosen) {
    if (stage.window || plat_headless) return;
    scale = chosen > 0 ? chosen : automatic_scale();
    menu_dirty = 1;
    for (int i = 0; i < MAXHOST; i++) {
        HostWin *hw = &hosts[i];
        if (!hw->window) continue;
        place(hw);
        hw->dirty = hw->exposed = 1;
    }
}

void plat_set_ui_scale(int s) {
    if (s < LEAST_MENU_SCALE || s > MOST_MENU_SCALE) return;
    if (setting_is_known("video.window_scale")) {
        setting_set("video.window_scale", s);
        settings_save_if_changed();
    }
    scale = s;
    menu_dirty = 1;
}

static void register_video_settings(int desk, int can_be_desk, int window_scale) {
    enum { FAR_AWAY = 32767 };
    if (can_be_desk && desk) {
        settings_register(&(Setting){.key = "video.fullscreen", .kind = SETTING_TOGGLE, .label = "Full screen",
                                     .hint = "Also Alt+Enter or F11", .fallback = 1, .changed = fullscreen_changed});
        if (rt_game.playfield.right) register_playfield_settings();
        if (!screen_fixed)
            settings_register(&(Setting){.key = "video.interface_size", .kind = SETTING_CHOICE, .label = "Interface size",
                                         .hint = "Larger shows less of the world at once", .most = 7, .choices = interface_sizes,
                                         .next_start = true});
        settings_register(&(Setting){.key = "video.filter", .kind = SETTING_CHOICE, .label = "Picture",
                                     .hint = rt_game.playfield.right ? "How the pixels are enlarged. Also F9" : "How the original pixels are enlarged",
                                     .fallback = rt_game.picture, .most = FILTER_VINTAGE,
                                     .choices = filter_names, .changed = picture_changed});
        settings_register(&(Setting){.key = "video.colours", .kind = SETTING_CHOICE, .label = "Colours",
                                     .hint = "Brighter like a Macintosh, or richer", .most = TONE_VIVID, .choices = tone_names,
                                     .changed = picture_changed});
        if (rt_game.modern_controls)
            settings_register(&(Setting){.key = "video.look", .kind = SETTING_CHOICE, .label = "Menus and messages", .hint = "The interface around the picture",
                                         .most = LOOK_SYSTEM_7, .choices = look_names, .changed = interface_changed});
        settings_register(&(Setting){.key = "video.maximized", .kind = SETTING_HIDDEN, .label = "", .most = 1});
        settings_register(&(Setting){.key = "video.welcomed", .kind = SETTING_HIDDEN, .label = "", .most = 1});
        settings_register(&(Setting){.key = "video.vsync", .kind = SETTING_TOGGLE, .label = "Vertical sync",
                                     .hint = "Show each frame between two refreshes", .fallback = 1, .changed = vsync_changed});
    } else {
        register_window_scale(window_scale, window_scale_changed);
    }
    register_frame_cap();
    if (can_be_desk && desk && rt_game.dock_count)
        settings_register(&(Setting){.key = "video.dock_panels", .kind = SETTING_TOGGLE, .label = "Dock panels",
                                     .hint = "Keep the windows side by side, filling the screen", .fallback = 1});
    if (can_be_desk && !desk_requested && !rt_game.playfield.right)
        settings_register(&(Setting){.key = "video.separate_windows", .kind = SETTING_TOGGLE, .label = "Separate windows",
                                     .hint = "Give every window its own place on the desktop", .next_start = true});
    for (int i = 0; can_be_desk && desk && i < 4; i++) {
        static const char *const keys[] = {"video.window_x", "video.window_y", "video.window_w", "video.window_h"};
        settings_register(&(Setting){.key = keys[i], .kind = SETTING_HIDDEN, .label = "", .least = i < 2 ? -FAR_AWAY : 0, .most = FAR_AWAY});
    }
}

static int wants_desk(void) {
    if (stage_requested_w > 0) return 0;
    if (desk_requested) return 1;
    if (!rt_game.stage || plat_headless) return 0;
    return rt_game.playfield.right || !setting_stored("video.separate_windows", 0);
}

#ifdef __ANDROID__
#include "plat_android.inc"
#elif defined(_WIN32)
#include "plat_windows.inc"
#else
#include "plat_desktop.inc"
#endif

int plat_alert(int type, const char *title, const char *text,
               const char *const *buttons, int nbuttons, int default_button) {
    if (nbuttons < 1) nbuttons = 1;
    if (nbuttons > ALERT_BUTTONS) nbuttons = ALERT_BUTTONS;
    if (default_button < 1 || default_button > nbuttons) default_button = 1;
    if (plat_headless) return default_button;
    char heading[1024], message[8192], labels[ALERT_BUTTONS][256];
    const char *label[ALERT_BUTTONS];
    mac_to_utf8(title && *title ? title : "Alert", heading, sizeof heading);
    mac_to_utf8(text ? text : "", message, sizeof message);
    for (char *c = message; *c; c++)
        if (*c == '\r') *c = '\n';
    for (int i = 0; i < nbuttons; i++) {
        mac_to_utf8(buttons && buttons[i] && *buttons[i] ? buttons[i] : "OK", labels[i], sizeof labels[i]);
        label[i] = labels[i];
    }
    if (desk_themed()) return ask_on_stage(message, label, nbuttons, default_button);
    return native_alert(type, heading, message, label, nbuttons, default_button);
}

void plat_init(bool headless, int sc) {
    plat_headless = headless;
    scale = sc >= 1 || !headless ? sc : 2;
    host_t0_ms = host_uptime_ms();
    boot_ms = headless ? 0.0 : host_t0_ms;
    if (!data_dir[0]) {
        char dir[RT_PATH_MAX], tmp[RT_PATH_MAX];
        plat_program_dir(dir, sizeof dir);
        snprintf(tmp, sizeof tmp, "%s%c%s", dir, RT_PATH_SEP, rt_game.data_dir);
        plat_set_data_dir(tmp);
    }
    plat_fs_mkdir(data_dir);
    if (!headless) {
        char path[RT_PATH_MAX];
        host_settings_path(path, sizeof path);
        settings_load(path);
        atexit(settings_save_if_changed);
    }
    int desk = wants_desk();
    if (!headless && stage_requested_w <= 0) {
        register_video_settings(desk, rt_game.stage || desk_requested, sc >= 1 && sc <= MOST_MENU_SCALE ? sc : 0);
        if (!desk && sc < 1) scale = setting_value("video.window_scale");
    }
    sound_register_settings();
    pointer_register_settings();
    program_prefs_register();
    if (rt_game.accent) ui_theme_set_accent(rt_game.accent);
    if (!headless) {
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
        SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
#ifdef SDL_HINT_WINDOWS_DPI_AWARENESS
        SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
#endif
        if (stage_requested_w > 0) stage_hints();
        if (!SDL_WasInit(SDL_INIT_VIDEO) && SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0)
            rt_fatal("SDL_Init failed: %s", SDL_GetError());
        if (stage_requested_w > 0) stage_open();
        if (desk) {
            desk_open_stage();
            welcome();
        }
#ifdef __ANDROID__
        atexit(close_app);
#endif
    }
    choose_screen_size();
    mouse.h = (int16_t)(SCREEN_W / 2);
    mouse.v = (int16_t)(SCREEN_H / 2);
    if (headless) return;
    create_app_icon_surface();
    if (stage.window && app_icon_surface) SDL_SetWindowIcon(stage.window, app_icon_surface);
    if (!stage.window || desk_open) SDL_StartTextInput();
}

void plat_shutdown(void) {
    settings_save_if_changed();
    for (int i = 0; i < MAXHOST; i++)
        if (hosts[i].window) plat_win_destroy(i + 1);
    stage_close();
    main_id = 0;
    if (app_icon_surface) {
        SDL_FreeSurface(app_icon_surface);
        app_icon_surface = NULL;
    }
    if (SDL_WasInit(SDL_INIT_VIDEO)) SDL_Quit();
}

static int display_rate(void) {
    static Uint32 asked_ms;
    static int rate;
    Uint32 now = SDL_GetTicks();
    if (rate && now - asked_ms < 2000) return rate;
    SDL_DisplayMode mode;
    SDL_Window *window = stage.window ? stage.window : host(main_id) ? host(main_id)->window : NULL;
    int display = window ? SDL_GetWindowDisplayIndex(window) : 0;
    asked_ms = now;
    rate = SDL_GetCurrentDisplayMode(display < 0 ? 0 : display, &mode) == 0 && mode.refresh_rate > 0 ? mode.refresh_rate : 60;
    return rate;
}

static uint32_t frame_gap_ms(void) {
    int cap = setting_is_known("video.frame_cap") ? frame_cap_rates[setting_value("video.frame_cap")] : 0, rate = display_rate();
    int synced = desk_open && setting_value("video.vsync") && (!cap || cap >= rate);
    uint32_t gap = 1000u / (uint32_t)(cap && cap < rate ? cap : rate);
    if (synced) gap = gap * 3 / 4;
    return gap > 2 * frame_cost_ms ? gap : 2 * frame_cost_ms;
}

static int frame_due_in(void) {
    uint32_t since = plat_uptime_ms() - last_present_ms, gap = frame_gap_ms();
    return since >= gap ? 0 : (int)(gap - since);
}

static int something_to_show(void) {
    if (stage.dirty || surface_settling || (desk_open && notices_moving())) return 1;
    for (int i = 0; i < MAXHOST; i++)
        if (hosts[i].window && hosts[i].visible && hosts[i].dirty) return 1;
    return 0;
}

static void note_screen_writes(void) {
    static uint32_t last;
    uint32_t now = plat_uptime_ms();
    if (now - last < 15) return;
    last = now;
    if (!wm_screen_written()) return;
    for (int i = 0; i < MAXHOST; i++)
        if (hosts[i].window && hosts[i].fullscreen) hosts[i].dirty = 1;
}

void plat_present(void) {
    if (plat_headless) return;
    note_screen_writes();
    if (stage.window) {
        present_stage();
        return;
    }
    int presented = 0;
    for (int i = 0; i < MAXHOST; i++) {
        HostWin *hw = &hosts[i];
        if (!hw->window || !hw->dirty || !hw->visible) continue;
        present_window(hw);
        presented = 1;
    }
    if (presented) last_present_ms = plat_uptime_ms();
}

void plat_present_fullscreen(uint32_t pixels, int width, int height, int depth, uint32_t ctab) {
    if (plat_headless) return;
    for (int i = 0; i < MAXHOST; i++) {
        HostWin *hw = &hosts[i];
        if (!hw->window || !hw->fullscreen) continue;
        hw->pixels = pixels;
        hw->pw = width;
        hw->ph = height;
        hw->depth = depth;
        hw->ctab = ctab;
        hw->dirty = 1;
    }
    plat_present();
}

void plat_maybe_present(void) {
    if (!plat_headless && frame_due_in() == 0) plat_present();
}

static double poll_ms = 1.0;
static void show_pointer(void);

void plat_pump(int wait_ms) {
    if (plat_headless) {
        if (wait_ms > 0 || !rt_poll_suspended()) virtual_ms += wait_ms > 0 ? wait_ms : poll_ms;
        script_tick();
        return;
    }
    if (menu_dirty) {
        rebuild_menubar();
        stage.dirty = 1;
        if (host(main_id)) host(main_id)->dirty = 1;
    }
    plat_maybe_present();
    if (wait_ms > 1 && something_to_show()) {
        int due = frame_due_in();
        if (due < wait_ms) wait_ms = due < 1 ? 1 : due;
    }
    if (wait_ms > 0 && qhead == qtail) {
        SDL_Event ev;
        if (host_wait_event(&ev, wait_ms)) {
            handle_sdl_event(&ev);
            while (host_poll_event(&ev)) handle_sdl_event(&ev);
        }
    } else {
        SDL_Event ev;
        while (host_poll_event(&ev)) handle_sdl_event(&ev);
    }
    for (int i = 0; i < MAXHOST; i++) {
        HostWin *hw = &hosts[i];
        if (!hw->window || !hw->pending_grow || SDL_GetTicks() - hw->pending_grow_ms < 60) continue;
        hw->pending_grow = 0;
        if (hw->visible && hw->enabled && (hw->pending_grow_w != hw->pw || hw->pending_grow_h != hw->ph))
            plat_post_mouse_down((Point){hw->content.top, hw->content.left}, hw->macw, inGrow,
                                 ((uint32_t)hw->pending_grow_h << 16) | (uint32_t)hw->pending_grow_w);
    }
    arrange_docks();
    show_pointer();
    script_tick();
    if (prefs_wanted) prefs_show();
}

static char **script_lines;

static SDL_Cursor *system_pointers[POINTER_IMAGE];
static SDL_Cursor *made_pointer;
static uint32_t pointer_serial;
static int pointer_is_system;

static SDL_Cursor *system_pointer(PointerShape shape) {
    static const SDL_SystemCursor ids[POINTER_IMAGE] = {
        [POINTER_ARROW] = SDL_SYSTEM_CURSOR_ARROW, [POINTER_TEXT] = SDL_SYSTEM_CURSOR_IBEAM,
        [POINTER_CROSS] = SDL_SYSTEM_CURSOR_CROSSHAIR, [POINTER_WAIT] = SDL_SYSTEM_CURSOR_WAIT,
    };
    if (!system_pointers[shape]) system_pointers[shape] = SDL_CreateSystemCursor(ids[shape]);
    return system_pointers[shape];
}

static void show_system_pointer(void) {
    if (pointer_is_system) return;
    pointer_is_system = 1;
    pointer_serial = 0;
    SDL_SetCursor(system_pointer(POINTER_ARROW));
    SDL_ShowCursor(SDL_ENABLE);
}

static int pointer_over_program(double *pixels_per_mac_pixel) {
    SDL_Window *under = SDL_GetMouseFocus();
    if (!under) return 0;
    if (!stage.window) {
        *pixels_per_mac_pixel = scale;
        HostWin *hw = host_by_window(under);
        int x = 0, y = 0;
        WindowMetrics m;
        SDL_GetMouseState(&x, &y);
        return hw && window_metrics(hw, &m) && (!m.bar || y >= m.offy + m.bar * m.sy);
    }
    if (!desk_open) return 0;
    int units = 0, pixels = 0;
    SDL_GetWindowSize(stage.window, &units, NULL);
    SDL_GetRendererOutputSize(stage.renderer, &pixels, NULL);
    *pixels_per_mac_pixel = pixels > 0 ? view.scale * units / pixels : view.scale;
    return !(pointer_y < bar_at.y + MBAR_H * bar_at.scale && desk_bar_shown()) && !close_hover;
}

static void show_pointer(void) {
    double size = 1;
    if (!pointer_over_program(&size)) {
        show_system_pointer();
        return;
    }
    const Pointer *p = pointer_now(size);
    if (p->serial == pointer_serial) return;
    pointer_serial = p->serial;
    pointer_is_system = 0;
    if (p->shape == POINTER_HIDDEN) {
        SDL_ShowCursor(SDL_DISABLE);
        return;
    }
    SDL_Cursor *old = made_pointer, *now = NULL;
    made_pointer = NULL;
    if (p->shape == POINTER_IMAGE && p->argb) {
        SDL_Surface *s = SDL_CreateRGBSurfaceWithFormatFrom((void *)p->argb, p->w, p->h, 32, p->w * 4, SDL_PIXELFORMAT_ARGB8888);
        now = made_pointer = s ? SDL_CreateColorCursor(s, p->hot_x, p->hot_y) : NULL;
        SDL_FreeSurface(s);
    }
    SDL_SetCursor(now ? now : system_pointer(p->shape == POINTER_IMAGE ? POINTER_ARROW : p->shape));
    SDL_ShowCursor(SDL_ENABLE);
    if (old) SDL_FreeCursor(old);
}

static void save_hostshot(SDL_Renderer *renderer) {
    int w = 0, h = 0;
    if (!hostshot_path[0] || SDL_GetRendererOutputSize(renderer, &w, &h) != 0) return;
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 24, SDL_PIXELFORMAT_BGR24);
    if (!s || SDL_RenderReadPixels(renderer, NULL, SDL_PIXELFORMAT_BGR24, s->pixels, s->pitch) != 0 || SDL_SaveBMP(s, hostshot_path) != 0)
        rt_warn_once("hostshot", "cannot write %s: %s", hostshot_path, SDL_GetError());
    SDL_FreeSurface(s);
    hostshot_path[0] = 0;
}

static int scripted_file(int save, const char *defname, char *out, int outlen) {
    snprintf(out, outlen, "%s%c%s", data_dir, RT_PATH_SEP, defname && *defname ? defname : rt_game.default_save);
    PlatFsInfo info;
    return save || plat_fs_stat(out, &info) == noErr;
}

int plat_file_dialog(int save, const char *prompt, const char *defname, char *out, int outlen) {
    if (plat_headless || script_lines) {
        return scripted_file(save, defname, out, outlen);
    }
    char utf_prompt[1024], def_utf[1024], initfile[RT_PATH_MAX + 32], title[1024];
    mac_to_utf8(prompt ? prompt : "", utf_prompt, sizeof utf_prompt);
    mac_to_utf8(defname ? defname : "", def_utf, sizeof def_utf);
    const char *def = def_utf[0] ? def_utf : rt_game.default_save;
    if (def[0] == '/') snprintf(initfile, sizeof initfile, "%s", def);
    else snprintf(initfile, sizeof initfile, "%s/%s", data_dir, def);
    snprintf(title, sizeof title, "%s", utf_prompt[0] ? utf_prompt : (save ? "Save" : "Open"));
    int answer = native_file_dialog(save, title, initfile, out, outlen);
    button = answer < 0 ? 0 : host_button_held();
    return answer < 0 ? scripted_file(save, defname, out, outlen) : answer;
}

static int script_n, script_pos;
static double script_wait_until;
static int script_wait_line = -1;
static double script_wait_deadline;
bool script_exit_when_done;
static bool script_live;

static int script_wait_timed_out(int timeout) {
    int line_index = script_pos - 1;
    if (script_wait_line != line_index) {
        script_wait_line = line_index;
        script_wait_deadline = now_ms() + timeout * 1000.0 / 60.0;
    }
    if (now_ms() >= script_wait_deadline) return 1;
    script_pos--;
    script_wait_until = now_ms() + 1000.0 / 60.0;
    return 0;
}

static void script_wait_done(void) { script_wait_line = -1; }

static void script_add(char *line) {
    line[strcspn(line, "\r\n")] = 0;
    if (!line[0] || line[0] == '#') return;
    script_lines = (char **)realloc(script_lines, sizeof(char *) * (size_t)(script_n + 1));
    script_lines[script_n++] = rt_strdup(line);
}

void script_load(const char *path) {
    for (int i = 0; i < script_n; i++) free(script_lines[i]);
    script_n = script_pos = 0;
    script_wait_until = 0;
    script_wait_line = -1;
    script_live = !strcmp(path, "-");
    if (script_live) {
        if (!plat_headless) rt_fatal("--script - needs --headless");
        return;
    }
    FILE *f = fopen(path, "r");
    if (!f) rt_fatal("cannot open script %s", path);
    char line[512];
    while (fgets(line, sizeof line, f)) script_add(line);
    fclose(f);
}

static int script_read_live(void) {
    char line[512];
    while (script_pos >= script_n) {
        if (!fgets(line, sizeof line, stdin)) {
            script_live = false;
            return 0;
        }
        script_add(line);
    }
    return 1;
}

static uint32_t script_window(const char *title) {
    uint32_t w = wm_find_by_title(title);
    if (!w) rt_fatal("script: no window titled '%s'", title);
    return w;
}

static void dump_windows(const char *path) {
    FILE *f = fopen(path, "w");
    if (!f) return;
    if (menu_dirty && !plat_headless) rebuild_menubar();
    fprintf(f, "state|scale=%d|headless=%d|screen=%dx%d|origin=%d,%d", scale, plat_headless ? 1 : 0, screen_w, screen_h,
            screen_x, screen_y);
    if (stage.window) fprintf(f, "|keyboard=%d|pointer=%d|zoom=%.2f", keyboard_raised(), pointer_mode, view.zoom);
    if (desk_open) {
        SDL_Rect r = picture_rect();
        fprintf(f, "|stage=%d,%d|picture=%d,%d,%d,%d|shown=%d,%d,%d,%d|menubar=%s|mouse=%d,%d|asking=%d|prompt=%s|toasts=%d", view.area.w, view.area.h, r.x, r.y, r.w, r.h,
                picture_part.left, picture_part.top, picture_part.right, picture_part.bottom, desk_bar_shown() ? "shown" : "hidden",
                mouse.h, mouse.v, asking, prompt_shown, ntoasts);
    }
    fputc('\n', f);
    for (int i = 0; i < MAXHOST; i++) {
        HostWin *hw = &hosts[i];
        if (!hw->window) continue;
        char title[512], owner[512] = "", menu[1024] = "", menuids[1024] = "";
        mac_to_utf8(hw->title, title, sizeof title);
        HostWin *mw = host(main_id);
        if (mw && mw != hw) mac_to_utf8(mw->title, owner, sizeof owner);
        if (host_id(hw) == main_id) {
            for (int k = 0; k < nbar_entries; k++) {
                BarEntry *e = &bar_entries[k];
                char item[512];
                mac_to_utf8(e->label, item, sizeof item);
                if (k) strncat(menu, ",", sizeof menu - strlen(menu) - 1);
                strncat(menu, item, sizeof menu - strlen(menu) - 1);
                if (k) strncat(menuids, ";", sizeof menuids - strlen(menuids) - 1);
                if (e->special) {
                    strncat(menuids, "61697,61698", sizeof menuids - strlen(menuids) - 1);
                } else {
                    int n = menu_count_items(e->mac), id = menu_get_id(e->mac) & 0xFF;
                    for (int j = 1; j <= n; j++) {
                        char idbuf[24];
                        snprintf(idbuf, sizeof idbuf, "%s%u", j > 1 ? "," : "", (unsigned)((id << 8) | j));
                        strncat(menuids, idbuf, sizeof menuids - strlen(menuids) - 1);
                    }
                }
            }
        }
        int cw = 0, ch = 0, wx = 0, wy = 0;
        SDL_GetWindowSize(hw->window, &cw, &ch);
        SDL_GetWindowPosition(hw->window, &wx, &wy);
        WindowMetrics m;
        if (stage.window && stage_metrics(hw, &m)) {
            cw = m.dw;
            ch = m.dh;
            wx = m.offx;
            wy = m.offy;
        }
        int popup = hw->proc == 1 || hw->proc == 2 || hw->proc == 3 || hw->proc == 5;
        const char *close_state = "absent";
        if (!popup || hw->go_away) {
            int on = hw->go_away || (host_id(hw) == main_id && (game_menu_choice("Close") || game_menu_choice("Quit")));
            close_state = on ? "enabled" : "greyed";
        }
        int caption = !hw->borderless && !hw->fullscreen;
        int toolwindow = hw->borderless || (!popup && host_id(hw) != main_id);
        fprintf(f, "backend=sdl2|title=%s|visible=%d|enabled=%d|owner=%s|menu=%s|caption=%d|sizable=%d|toolwindow=%d|client=%dx%d|mac=%dx%d|rect=%d,%d,%d,%d|clientpos=%d,%d|bar=%d,%d|work=%d,%d,%d,%d|",
                title, hw->visible ? 1 : 0, hw->enabled ? 1 : 0, owner, menu, caption, hw->grow, toolwindow,
                cw, ch, hw->pw, hw->ph, wx, wy, wx + cw, wy + ch, wx, wy, 0, 0,
                desk_x, desk_y, desk_x + desk_w, desk_y + desk_h);
        fprintf(f, "close=%s|menuids=%s\n", close_state, menuids);
    }
    wm_debug_dump(f);
    fclose(f);
}

static int script_key(const char *name, int *keycode, int *charcode) {
    static const struct { const char *name; int key, ch; } named[] = {
        {"space", 0x31, 0x20}, {"return", 0x24, 0x0D}, {"enter", 0x4C, 0x03},
        {"tab", 0x30, 0x09}, {"escape", 0x35, 0x1B}, {"delete", 0x33, 0x08},
        {"left", 0x7B, 0x1C}, {"right", 0x7C, 0x1D}, {"up", 0x7E, 0x1E}, {"down", 0x7D, 0x1F},
        {"home", 0x73, 0x01}, {"end", 0x77, 0x04}, {"pgup", 0x74, 0x0B}, {"pgdn", 0x79, 0x0C},
    };
    for (size_t i = 0; i < sizeof named / sizeof named[0]; i++)
        if (!rt_stricmp(name, named[i].name)) { *keycode = named[i].key; *charcode = named[i].ch; return 1; }
    if (strlen(name) == 1) {
        int ch = (unsigned char)name[0] >= 'A' && (unsigned char)name[0] <= 'Z' ? (unsigned char)name[0] + 32 : (unsigned char)name[0];
        *charcode = ch;
        *keycode = mac_key_for_char(ch);
        return 1;
    }
    return 0;
}

enum { HOSTSHOT_MS = 200 };
#define SCRIPT_TICK_MS (1000.0 / 60.0)

static void script_finger(const char *phase, int id, int x, int y) {
    WindowMetrics m;
    int w = 0, h = 0;
    if (!stage.window || !stage_metrics(&stage, &m)) rt_fatal("script: finger needs --touch");
    SDL_GetWindowSize(stage.window, &w, &h);
    SDL_Event ev = {0};
    ev.tfinger.type = !strcmp(phase, "down") ? SDL_FINGERDOWN : !strcmp(phase, "up") ? SDL_FINGERUP : SDL_FINGERMOTION;
    ev.tfinger.touchId = 1;
    ev.tfinger.fingerId = id;
    ev.tfinger.x = (float)((view.x + (x + 0.5) * view.scale) / w);
    ev.tfinger.y = (float)((view.y + (y - stage_first_row() + 0.5) * view.scale) / h);
    SDL_PushEvent(&ev);
}

static void script_pad_key(const char *name, int down) {
    int w = 0, h = 0;
    if (!stage.window) rt_fatal("script: padkey needs --touch");
    stage_layout();
    SDL_GetWindowSize(stage.window, &w, &h);
    for (int i = 0; i < PAD_KEYS; i++) {
        const PadKey *k = &pad_keys[i];
        if (rt_stricmp(k->name, name) || !k->shown) continue;
        SDL_Event ev = {0};
        ev.tfinger.type = down ? SDL_FINGERDOWN : SDL_FINGERUP;
        ev.tfinger.touchId = 1;
        ev.tfinger.fingerId = 100 + i;
        ev.tfinger.x = (float)(k->rect.x + k->rect.w / 2) / w;
        ev.tfinger.y = (float)(k->rect.y + k->rect.h / 2) / h;
        SDL_PushEvent(&ev);
        return;
    }
    rt_fatal("script: no on-screen key %s is showing", name);
}

static int script_modifier(const char *name, int down) {
    static const struct { const char *name; int key; uint16_t bit; } mods[] = {
        {"command", 0x37, modCmdKey}, {"shift", 0x38, modShiftKey}, {"capslock", 0x39, modAlphaLock},
        {"option", 0x3A, modOptionKey}, {"control", 0x3B, modControlKey},
    };
    for (size_t i = 0; i < sizeof mods / sizeof mods[0]; i++)
        if (!strcmp(name, mods[i].name)) {
            set_key(mods[i].key, down);
            script_mods = (uint16_t)(down ? script_mods | mods[i].bit : script_mods & ~mods[i].bit);
            return 1;
        }
    return 0;
}

static void script_key_event(const char *name, int down) {
    if (script_modifier(name, down)) return;
    int key = 0, ch = 0;
    if (!script_key(name, &key, &ch)) rt_fatal("bad script key: %s", name);
    set_key(key, down);
    uint32_t msg = ((uint32_t)(key & 0xFF) << 8) | (uint32_t)(ch & 0xFF);
    push_event(down ? evKeyDown : evKeyUp, msg, modBtnState | script_mods);
}

enum { ANSWER_TICKS = 600 };

static void script_pointer(Uint32 type, int x, int y) {
    if (plat_headless || !stage.window) rt_fatal("script: the host's pointer needs a stage");
    SDL_Event ev;
    int units = 0, pixels = 0;
    SDL_GetWindowSize(stage.window, &units, NULL);
    SDL_GetRendererOutputSize(stage.renderer, &pixels, NULL);
    double density = units > 0 && pixels > 0 ? (double)units / pixels : 1;
    memset(&ev, 0, sizeof ev);
    ev.type = type;
    if (type == SDL_MOUSEMOTION) {
        ev.motion.windowID = SDL_GetWindowID(stage.window);
        ev.motion.x = pixel_of(x * density);
        ev.motion.y = pixel_of(y * density);
    } else {
        ev.button.windowID = SDL_GetWindowID(stage.window);
        ev.button.button = SDL_BUTTON_LEFT;
        ev.button.state = type == SDL_MOUSEBUTTONDOWN ? SDL_PRESSED : SDL_RELEASED;
        ev.button.x = pixel_of(x * density);
        ev.button.y = pixel_of(y * density);
    }
    SDL_PushEvent(&ev);
}

static void script_host_key(const char *name) {
    if (plat_headless) rt_fatal("script: the host's keys need a window");
    SDL_Keycode key = SDL_GetKeyFromName(name);
    if (key == SDLK_UNKNOWN) rt_fatal("script: no key called %s", name);
    SDL_Event ev;
    memset(&ev, 0, sizeof ev);
    ev.key.keysym.sym = key;
    ev.key.keysym.scancode = SDL_GetScancodeFromKey(key);
    ev.key.windowID = stage.window ? SDL_GetWindowID(stage.window) : 0;
    ev.type = SDL_KEYDOWN;
    ev.key.state = SDL_PRESSED;
    SDL_PushEvent(&ev);
    ev.type = SDL_KEYUP;
    ev.key.state = SDL_RELEASED;
    SDL_PushEvent(&ev);
}

void script_tick(void) {
    while ((script_pos < script_n || script_live) && now_ms() >= script_wait_until) {
        if (script_pos >= script_n && !script_read_live()) break;
        char *l = script_lines[script_pos++];
        char arg[256] = {0};
        int x, y, finger;
        if (sscanf(l, "pace %d", &x) == 1) {
            poll_ms = (x < 1 ? 1 : x) / 1000.0;
        } else if (sscanf(l, "wait %d", &x) == 1) {
            script_wait_until = now_ms() + x * 1000.0 / 60.0;
        } else if (!strncmp(l, "type ", 5)) {
            for (const char *p = l + 5; *p; p++) {
                push_event(evKeyDown, (uint8_t)*p, modBtnState | script_mods);
                push_event(evKeyUp, 0, modBtnState | script_mods);
            }
        } else if (!strncmp(l, "key ", 4)) {
            const char *name = l + 4;
            struct { const char *name; int code, ch; } keys[] = {
                {"left", 0x7B, 0x1C}, {"right", 0x7C, 0x1D}, {"down", 0x7D, 0x1F}, {"up", 0x7E, 0x1E}
            };
            for (int i = 0; i < 4; i++)
                if (!strcmp(name, keys[i].name)) {
                    rt_measure_input();
                    push_event(evKeyDown, (keys[i].code << 8) | keys[i].ch, modBtnState | script_mods);
                }
            if (!strcmp(name, "left") || !strcmp(name, "right") || !strcmp(name, "down") || !strcmp(name, "up")) continue;
            script_key_event(name, 1);
            script_key_event(name, 0);
        } else if (!strncmp(l, "keydown ", 8)) {
            script_key_event(l + 8, 1);
        } else if (!strncmp(l, "keyup ", 6)) {
            script_key_event(l + 6, 0);
        } else if (sscanf(l, "trace %d", &x) == 1) {
            rt_trace_traps = x;
        } else if (sscanf(l, "menucmd %d", &x) == 1) {
            if (x == 0xF005) prefs_wanted = 1;
            else if (x == 0xF001) plat_set_ui_scale(2);
            else if (x == 0xF002) plat_set_ui_scale(3);
            else if (x == 0xF003) plat_set_ui_scale(4);
            else if (x == 0xF004) plat_set_ui_scale(5);
            else rt_fatal("unknown native menu command: %s", l);
        } else if (sscanf(l, "answer %d", &x) == 1) {
            if (asking) {
                scripted_answer = x < 1 ? 1 : x;
                script_wait_done();
            } else if (script_wait_timed_out(ANSWER_TICKS)) {
                rt_fatal("script: no question to answer");
            }
        } else if (sscanf(l, "hostmove %d %d", &x, &y) == 2) {
            script_pointer(SDL_MOUSEMOTION, x, y);
        } else if (sscanf(l, "hostclick %d %d", &x, &y) == 2) {
            script_pointer(SDL_MOUSEMOTION, x, y);
            script_pointer(SDL_MOUSEBUTTONDOWN, x, y);
            script_pointer(SDL_MOUSEBUTTONUP, x, y);
        } else if (sscanf(l, "hostkey %255s", arg) == 1) {
            script_host_key(arg);
        } else if (!strcmp(l, "wmclose")) {
            if (!plat_headless) request_close(host(main_id));
        } else if (!strcmp(l, "preferences open")) {
            prefs_wanted = !plat_headless;
            script_wait_until = now_ms() + SCRIPT_TICK_MS;
        } else if (!strcmp(l, "preferences close")) {
            if (prefs_is_open()) prefs_close();
        } else if (sscanf(l, "setting %255s %d", arg, &x) == 2) {
            if (!setting_is_known(arg)) rt_fatal("script: no setting %s", arg);
            setting_set(arg, x);
        } else if (sscanf(l, "hostshot %255s", arg) == 1) {
            if (plat_headless) rt_fatal("script: hostshot needs a window");
            snprintf(hostshot_path, sizeof hostshot_path, "%s", arg);
            stage.dirty = 1;
            if (host(main_id)) host(main_id)->dirty = host(main_id)->exposed = 1;
            script_wait_until = now_ms() + HOSTSHOT_MS;
        } else if (sscanf(l, "scale %d", &x) == 1) {
            plat_set_ui_scale(x);
        } else if (sscanf(l, "cmd %255s", arg) == 1) {
            push_event(evKeyDown, (uint8_t)arg[0], modBtnState | script_mods | modCmdKey);
        } else if (sscanf(l, "menu %d %d", &x, &y) == 2) {
            plat_post_mouse_down((Point){0, 0}, 0, inMenuBar, ((uint32_t)x << 16) | (uint16_t)y);
        } else if (!strncmp(l, "close ", 6)) {
            uint32_t w = script_window(l + 6);
            Rect c = wm_content_global(w);
            plat_post_mouse_down((Point){c.top, c.left}, w, inGoAway, 0);
        } else if (!strncmp(l, "resize ", 7)) {
            char title[256];
            snprintf(title, sizeof title, "%s", l + 7);
            char *hs = strrchr(title, ' ');
            if (!hs) rt_fatal("bad script line: %s", l);
            *hs = 0;
            char *ws = strrchr(title, ' ');
            if (!ws) rt_fatal("bad script line: %s", l);
            *ws = 0;
            uint32_t w = script_window(title);
            Rect c = wm_content_global(w);
            plat_post_mouse_down((Point){c.top, c.left}, w, inGrow, ((uint32_t)atoi(hs + 1) << 16) | (uint16_t)atoi(ws + 1));
        } else if (!strncmp(l, "waitdialog ", 11)) {
            int wantw = 0, wanth = 0, timeout = 600;
            int fields = sscanf(l, "waitdialog %d %d %d", &wantw, &wanth, &timeout);
            if (fields < 2) rt_fatal("bad script line: %s", l);
            uint32_t front = wm_front();
            int actualw = 0, actualh = 0;
            if (front) {
                Rect r = wm_content_global(front);
                actualw = r.right - r.left;
                actualh = r.bottom - r.top;
            }
            if (!front || !dialog_is(front) || actualw != wantw || actualh != wanth) {
                if (script_wait_timed_out(timeout))
                    rt_fatal("script: timed out waiting for dialog %dx%d: front is %dx%d", wantw, wanth, actualw, actualh);
            } else {
                script_wait_done();
            }
        } else if (!strncmp(l, "waitpixel ", 10)) {
            unsigned want = 0;
            int timeout = 600, fields = sscanf(l, "waitpixel %d %d %x %d", &x, &y, &want, &timeout);
            if (fields < 3) rt_fatal("bad script line: %s", l);
            uint32_t actual = wm_screen_pixel(x, y) & 0xFFFFFF;
            if (actual != (want & 0xFFFFFF)) {
                if (script_wait_timed_out(timeout))
                    rt_fatal("script: timed out waiting for pixel %d %d: got %06X", x, y, actual);
            } else {
                script_wait_done();
            }
        } else if (sscanf(l, "click %d %d", &x, &y) == 2) {
            mouse.h = (int16_t)x;
            mouse.v = (int16_t)y;
            button = 1;
            push_event(evMouseDown, 0, script_mods);
            button = 0;
            push_event(evMouseUp, 0, modBtnState | script_mods);
        } else if (sscanf(l, "mousedown %d %d", &x, &y) == 2) {
            mouse.h = (int16_t)x;
            mouse.v = (int16_t)y;
            button = 1;
            push_event(evMouseDown, 0, script_mods);
        } else if (sscanf(l, "mousemove %d %d", &x, &y) == 2) {
            mouse.h = (int16_t)x;
            mouse.v = (int16_t)y;
        } else if (!strcmp(l, "mouseup")) {
            button = 0;
            push_event(evMouseUp, 0, modBtnState | script_mods);
        } else if (sscanf(l, "finger %15s %d %d %d", arg, &finger, &x, &y) == 4) {
            script_finger(arg, finger, x, y);
        } else if (sscanf(l, "tap %d %d", &x, &y) == 2) {
            script_finger("down", 0, x, y);
            script_finger("up", 0, x, y);
        } else if (sscanf(l, "padkey %255s", arg) == 1) {
            script_pad_key(arg, 1);
            script_pad_key(arg, 0);
        } else if (sscanf(l, "padkeydown %255s", arg) == 1) {
            script_pad_key(arg, 1);
        } else if (sscanf(l, "padkeyup %255s", arg) == 1) {
            script_pad_key(arg, 0);
        } else if (sscanf(l, "lagreport %255s", arg) == 1) {
            if (!rt_measure_report(arg)) rt_fatal("cannot write lag report %s", arg);
        } else if (sscanf(l, "screenshot %255s", arg) == 1) {
            rt_lag("screenshot %s", arg);
            plat_screenshot(arg);
        } else if (sscanf(l, "dumpwindows %255s", arg) == 1) {
            dump_windows(arg);
        } else if (!strcmp(l, "watchpixel off")) {
            rt_watch_pixel(0, 0, 0);
        } else if (sscanf(l, "watchpixel %d %d", &x, &y) == 2) {
            rt_watch_pixel(1, x, y);
        } else if (sscanf(l, "dumpmenus %255s", arg) == 1) {
            FILE *f = fopen(arg, "w");
            if (!f) rt_fatal("cannot write menu dump %s", arg);
            menu_debug_dump(f);
            fclose(f);
        } else if (!strcmp(l, "quit")) {
            rt_log("script: quit");
            plat_shutdown();
            exit(0);
        } else {
            rt_fatal("bad script line: %s", l);
        }
    }
    if (script_exit_when_done && script_lines && script_pos >= script_n && now_ms() >= script_wait_until) {
        rt_log("script: finished");
        exit(0);
    }
}

void plat_screenshot(const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    int w = SCREEN_W, h = SCREEN_H, row = w * 3, pad = (4 - row % 4) % 4;
    uint32_t size = 54 + (uint32_t)(row + pad) * (uint32_t)h;
    uint8_t hdr[54] = {'B', 'M'};
    memcpy(hdr + 2, &size, 4);
    hdr[10] = 54;
    hdr[14] = 40;
    memcpy(hdr + 18, &w, 4);
    memcpy(hdr + 22, &h, 4);
    hdr[26] = 1;
    hdr[28] = 24;
    fwrite(hdr, 1, 54, f);
    for (int yy = h - 1; yy >= 0; yy--) {
        for (int xx = 0; xx < w; xx++) {
            uint32_t c = wm_screen_pixel(xx, yy);
            uint8_t px[3] = {(uint8_t)c, (uint8_t)(c >> 8), (uint8_t)(c >> 16)};
            fwrite(px, 1, 3, f);
        }
        static const uint8_t z[4] = {0};
        fwrite(z, 1, pad, f);
    }
    fclose(f);
    rt_log("script: screenshot %s", path);
}

void plat_clipboard_set(const char *mac_text, int n) {
    if (plat_headless) return;
    char *out = (char *)malloc((size_t)n * 3 + 1);
    if (!out) return;
    int o = 0;
    for (int i = 0; i < n; i++) {
        if (mac_text[i] == '\r') {
            if (o + 1 >= (int)((size_t)n * 3 + 1)) break;
            out[o++] = '\n';
        } else {
            o = utf8_put(out, n * 3 + 1, o, mac_roman_unicode((unsigned char)mac_text[i]));
        }
    }
    out[o] = 0;
    SDL_SetClipboardText(out);
    free(out);
}

int plat_clipboard_get(char **mac_text) {
    *mac_text = NULL;
    if (plat_headless) return 0;
    char *utf = SDL_GetClipboardText();
    if (!utf) return 0;
    size_t cap = strlen(utf) + 1;
    char *out = (char *)malloc(cap ? cap : 1);
    if (!out) {
        SDL_free(utf);
        return 0;
    }
    int n = 0;
    const char *p = utf;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        if (cp == '\r') {
            if (*p == '\n') p++;
            out[n++] = '\r';
        } else if (cp == '\n') {
            out[n++] = '\r';
        } else {
            out[n++] = (char)mac_roman_from_unicode(cp);
        }
    }
    out[n] = 0;
    SDL_free(utf);
    *mac_text = out;
    return n;
}

void plat_beep(void) {
    if (plat_headless) return;
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) return;
    SDL_AudioSpec want, got;
    SDL_zero(want);
    want.freq = 8000;
    want.format = AUDIO_U8;
    want.channels = 1;
    want.samples = 256;
    want.callback = NULL;
    SDL_AudioDeviceID dev = SDL_OpenAudioDevice(NULL, 0, &want, &got, 0);
    if (!dev) return;
    int n = 8000 * 90 / 1000;
    uint8_t *buf = (uint8_t *)malloc((size_t)n);
    if (!buf) {
        SDL_CloseAudioDevice(dev);
        return;
    }
    for (int i = 0; i < n; i++) buf[i] = ((i * 800 / 8000) & 1) ? 220 : 40;
    SDL_QueueAudio(dev, buf, (Uint32)n);
    SDL_PauseAudioDevice(dev, 0);
    free(buf);
    for (int i = 0; i < 40 && SDL_GetQueuedAudioSize(dev) > 0; i++) SDL_Delay(5);
    SDL_CloseAudioDevice(dev);
}
