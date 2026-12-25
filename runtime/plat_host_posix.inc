/* POSIX SDL2 host platform: SDL windows and rendering, in-window menu bar, input,
 * file dialogs, timing and the shared headless script driver.
 *
 * Every Mac window is an SDL window showing that window's own pixels, scaled. The main window
 * reserves MBAR_H Mac pixels at the top for the game's menu bar; drop-down and pop-up menus
 * are drawn over the owning window so they work on X11 and Wayland alike. Mac global mouse
 * coordinates map onto each window's content directly, so native window placement is only
 * cosmetic. Headless runs use virtual time and match the Windows host's script behaviour. */
#define SDL_MAIN_HANDLED 1
#include <SDL.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "wm.h"
#include "pixels.h"

bool plat_headless;
static int scale = 2;
static int desk_x, desk_y, desk_w, desk_h;
static int screen_x, screen_y;   /* desktop pixels where Mac global (0, 0) lands */
static double virtual_ms, boot_ms;
static double host_t0_ms;
static uint32_t last_present_ms;
static Point mouse;
static int button;
static uint8_t keymap[16];
static char data_dir[RT_PATH_MAX];

#define QSIZE 256
static HostEvent queue[QSIZE];
static int qhead, qtail;
static HostEvent pending_autokey;
static int autokey_pending;

static int floor_div(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

/* ---- time ---------------------------------------------------------------------------------- */
static double host_uptime_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
}

/* Headless runs use virtual time only: it advances when the game waits or polls, never with the
 * wall clock, so scripted runs behave the same on a fast and a slow machine. */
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

/* ---- input queue --------------------------------------------------------------------------- */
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

void plat_set_data_dir(const char *dir) {
    char tmp[RT_PATH_MAX];
    if (dir[0] == '/') {
        snprintf(tmp, sizeof tmp, "%s", dir);
    } else {
        char cwd[RT_PATH_MAX];
        if (!getcwd(cwd, sizeof cwd)) snprintf(cwd, sizeof cwd, ".");
        snprintf(tmp, sizeof tmp, "%s/%s", cwd, dir);
    }
    size_t n = strlen(tmp);
    while (n > 1 && tmp[n - 1] == '/') tmp[--n] = 0;
    snprintf(data_dir, sizeof data_dir, "%s", tmp);
}

/* ---- host file-system primitives for the File Manager ------------------------------------- */
static uint32_t plat_fs_mactime(time_t t) {
    long long v = (long long)t + 2082844800LL;
    return v < 0 ? 0 : (uint32_t)v;
}

static int plat_fs_err_errno(int e) {
    switch (e) {
    case ENOENT: return fnfErr;
    case ENOTDIR: return dirNFErr;
    case EACCES:
    case EPERM:
    case EROFS:
    case EISDIR: return permErr;
    case EBUSY:
    case ETXTBSY:
    case ENOTEMPTY:
    case EEXIST: return dupFNErr;
    case ENOSPC: return dskFulErr;
    default: return ioErr;
    }
}

int plat_fs_stat(const char *path, PlatFsInfo *out) {
    struct stat st;
    if (stat(path, &st) != 0) return errno == ENOTDIR ? dirNFErr : fnfErr;
    if (out) {
        out->is_dir = S_ISDIR(st.st_mode);
        out->size = (uint64_t)st.st_size;
        out->crdate = plat_fs_mactime(st.st_ctime);
        out->mddate = plat_fs_mactime(st.st_mtime);
    }
    return noErr;
}

int plat_fs_mkdir(const char *path) {
    if (mkdir(path, 0777) == 0) return noErr;
    if (errno == EEXIST) return dupFNErr;
    if (errno == ENOENT) return dirNFErr;
    return plat_fs_err_errno(errno);
}

int plat_fs_remove_file(const char *path) {
    if (unlink(path) == 0) return noErr;
    return plat_fs_err_errno(errno);
}

int plat_fs_remove_dir(const char *path) {
    if (rmdir(path) == 0) return noErr;
    if (errno == ENOTEMPTY || errno == EEXIST) return fBsyErr;
    return plat_fs_err_errno(errno);
}

int plat_fs_rename(const char *from, const char *to) {
    if (rename(from, to) == 0) return noErr;
    if (errno == ENOTEMPTY || errno == EISDIR) return dupFNErr;
    return plat_fs_err_errno(errno);
}

int plat_fs_read_dir(const char *dir, PlatFsDirFn fn, void *ctx) {
    DIR *d = opendir(dir);
    if (!d) return errno == ENOTDIR ? dirNFErr : (errno == EACCES ? permErr : fnfErr);
    struct dirent *de;
    int err = noErr;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char full[RT_PATH_MAX];
        PlatFsInfo st;
        snprintf(full, sizeof full, "%s/%s", dir, de->d_name);
        int is_dir = plat_fs_stat(full, &st) == noErr && st.is_dir;
        if (fn && fn(de->d_name, is_dir, ctx)) break;
    }
    closedir(d);
    return err;
}

int plat_fs_chsize(FILE *f, uint64_t size) {
    if (!f) return ioErr;
    return ftruncate(fileno(f), (off_t)size) == 0 ? noErr : ioErr;
}

/* ---- text and UTF-8 helpers ---------------------------------------------------------------- */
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
        /* one byte */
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

/* ---- keyboard maps ------------------------------------------------------------------------- */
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

/* Character produced by a key with no Command modifier, as used for Command key equivalents. */
static int command_char_sc(SDL_Scancode sc) {
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) return 'a' + (sc - SDL_SCANCODE_A);
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) return '1' + (sc - SDL_SCANCODE_1);
    if (sc == SDL_SCANCODE_0) return '0';
    if (sc == SDL_SCANCODE_PERIOD) return '.';
    return 0;
}

/* Control characters delivered as text on the Mac but not through SDL_TEXTINPUT. */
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

static uint16_t script_mods;   /* modifier keys held by the script */

uint16_t plat_modifiers(void) {
    uint16_t m = script_mods;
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

static void set_key(int mac, int down) {
    if (mac < 0 || mac > 127) return;
    if (down) keymap[mac >> 3] |= (uint8_t)(1 << (mac & 7));
    else keymap[mac >> 3] &= (uint8_t)~(1 << (mac & 7));
}

/* ---- windows and menu geometry ------------------------------------------------------------- */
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
    int fullscreen;    /* borderless full-screen presentation */
    int texw, texh;
    uint32_t *conv;
    int conv_cap;
    int dirty;
    int borderless;    /* untitled plainDBox panel without a close box */
    int enabled, visible;
    int pending_grow, pending_grow_w, pending_grow_h;
    Uint32 pending_grow_ms;
    int redraws;                  /* presents to repeat although nothing changed */
} HostWin;

static HostWin hosts[MAXHOST];   /* id = index + 1 */
static int main_id;
static int active_id;
static int syncing;

static HostWin *host(int id) { return id > 0 && id <= MAXHOST && hosts[id - 1].window ? &hosts[id - 1] : NULL; }
static int host_id(const HostWin *hw) { return (int)(hw - hosts) + 1; }
static int main_bar(const HostWin *hw) { return host_id(hw) == main_id ? MBAR_H : 0; }

static HostWin *host_by_window(SDL_Window *w) {
    for (int i = 0; i < MAXHOST; i++)
        if (hosts[i].window == w) return &hosts[i];
    return NULL;
}

static HostWin *host_by_id(Uint32 wid) {
    return host_by_window(SDL_GetWindowFromID(wid));
}

/* ---- menu data and drawing ----------------------------------------------------------------- */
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

static void build_menu_list(uint32_t m, int enhancements, int cur, MenuList *out) {
    memset(out, 0, sizeof *out);
    if (enhancements) {
        out->n = 4;
        snprintf(out->text[0], sizeof out->text[0], "2x");
        snprintf(out->text[1], sizeof out->text[1], "3x");
        snprintf(out->text[2], sizeof out->text[2], "4x");
        snprintf(out->text[3], sizeof out->text[3], "5x");
        out->enabled[0] = out->enabled[1] = out->enabled[2] = out->enabled[3] = 1;
        out->checked[0] = scale == 2;
        out->checked[1] = scale == 3;
        out->checked[2] = scale == 4;
        out->checked[3] = scale == 5;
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

static int menu_list_width(const MenuList *ml) {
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

static void rebuild_menubar(void) {
    menu_dirty = 0;
    nbar_entries = 0;
    int n = menu_bar_count();
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1 && rt_game.enhancements_menu && nbar_entries < BAR_MAX) {
            BarEntry *e = &bar_entries[nbar_entries++];
            memset(e, 0, sizeof *e);
            e->special = 1;
            snprintf(e->label, sizeof e->label, "Enhancements");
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
        e->w = text_width(0, 12, 0, (const uint8_t *)e->label, e->len) + 16;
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
    for (int i = 0; i < ml->n; i++) {
        int y0 = 1 + i * 16;
        if (ml->separator[i]) {
            for (int x = 6; x < w - 6; x++) buf[(y0 + 8) * w + x] = 0xFF808080u;
            continue;
        }
        int id = i + 1;
        uint32_t fg = 0xFF000000u;
        if (id == hover && ml->enabled[i]) {
            buf_fill(buf, w, h, 1, y0, w - 1, y0 + 16, 0xFF000000u);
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

/* ---- window presentation ------------------------------------------------------------------- */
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

/* The rows of a window's own buffer or display page, NULL when the span is out of range. */
static const uint8_t *host_pixel_base(HostWin *hw, int depth, int *row_bytes) {
    int rb = display_pixmap_row_bytes(hw->pw, depth);
    *row_bytes = rb;
    return px_span(hw->pixels, (uint64_t)(uint32_t)rb * (uint64_t)hw->ph);
}

/* Fit a tw x th image into cw x ch keeping its aspect ratio (borderless full-screen view). */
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

/* The texture holds the window content below the main window's menu bar; it is scaled by the
 * integer UI scale when windowed, or fitted to the full-screen window. */
static int window_metrics(const HostWin *hw, WindowMetrics *m) {
    if (!hw->window || hw->pw <= 0 || hw->ph <= 0) return 0;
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

static int floor_d(double v) {
    int i = (int)v;
    return (v < 0 && (double)i != v) ? i - 1 : i;
}

static void draw_window_base(HostWin *hw) {
    if (!hw->renderer || !hw->pixels || hw->pw <= 0 || hw->ph <= 0) return;
    if (menu_dirty) rebuild_menubar();
    WindowMetrics m;
    if (!window_metrics(hw, &m)) return;
    int bar = m.bar;
    int tw = m.tw, th = m.th;
    if (!ensure_texture(hw, tw, th)) return;
    int n = tw * th;
    if (n > hw->conv_cap) {
        free(hw->conv);
        hw->conv = (uint32_t *)malloc(sizeof(uint32_t) * (size_t)n);
        if (!hw->conv) {
            hw->conv_cap = 0;
            return;
        }
        hw->conv_cap = n;
    }
    int depth = hw->depth ? hw->depth : 32;
    int row_bytes = 0;
    const uint8_t *pixels = host_pixel_base(hw, depth, &row_bytes);
    if (!pixels) return;
    if (bar) draw_bar_pixels(hw->conv, hw->pw);
    uint32_t *dst = hw->conv + (size_t)bar * (size_t)hw->pw;
    qd_decode_rows(depth, hw->ctab, pixels, row_bytes, hw->pw, hw->ph, dst);
    if (wm_overlay_active()) {
        for (int y = 0; y < hw->ph; y++) {
            uint32_t *row = dst + (size_t)y * (size_t)hw->pw;
            for (int x = 0; x < hw->pw; x++) {
                uint32_t rgb;
                if (wm_overlay_pixel(hw->content.left + x, hw->content.top + y, &rgb)) row[x] = rgb;
            }
        }
    }
    int count = hw->pw * hw->ph;
    for (int i = 0; i < count; i++) dst[i] |= 0xFF000000u;
    SDL_UpdateTexture(hw->texture, NULL, hw->conv, tw * 4);
    int cw = 0, ch = 0;
    SDL_GetWindowSize(hw->window, &cw, &ch);
    int dx = m.offx, dy = m.offy, dw = m.dw, dh = m.dh;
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

static void present_window(HostWin *hw) {
    if (!hw->renderer || !hw->pixels) return;
    draw_window_base(hw);
    SDL_RenderPresent(hw->renderer);
    hw->dirty = hw->redraws > 0;
    if (hw->redraws > 0) hw->redraws--;
}

/* The window system applies a new size when it gets to it, and an accelerated renderer may only
 * notice on the present after that: until then a frame covers the old size. A window that is not
 * drawn again would stay that way, so present a few more times. */
static void redraw_after_resize(HostWin *hw) {
    hw->dirty = 1;
    hw->redraws = 4;
}

static void place(HostWin *hw);
static void reposition_after_origin_change(HostWin *except);
static int repositioning;

static void place(HostWin *hw) {
    if (!hw->window || hw->pw <= 0 || hw->ph <= 0) return;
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
        /* Native chrome or the desktop edge pushed the main window: move the Mac screen origin. */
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
    int panel = panel_window(hw);
    int titled = !(hw->proc == 1 || hw->proc == 2 || hw->proc == 3) && !panel;
    const char *t = panel ? "" : (titled && hw->title[0] ? hw->title : rt_game.name);
    char utf8[1024];
    mac_to_utf8(t, utf8, sizeof utf8);
    SDL_SetWindowTitle(hw->window, utf8);
}

/* Untitled plainDBox panels have no native title bar; main and ordinary windows keep theirs. */
static void apply_style(HostWin *hw) {
    int borderless = panel_window(hw);
    if (hw->borderless != borderless) {
        hw->borderless = borderless;
#if SDL_VERSION_ATLEAST(2, 0, 5)
        syncing++;
        SDL_SetWindowBordered(hw->window, borderless ? SDL_FALSE : SDL_TRUE);
        syncing--;
#endif
    }
    apply_title(hw);
}

/* ---- menu list interaction ----------------------------------------------------------------- */
typedef struct MenuTrack {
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
    const struct MenuTrack *parent; /* the list this submenu was opened from, or NULL */
} MenuTrack;

/* Window pixels to texture (Mac) pixels, through the integer scale or full-screen fit. */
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
    if (cy < mt->list_y + 1) return 0;
    int row = (cy - (mt->list_y + 1)) / 16;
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

/* The nearest list under the pointer that this submenu was opened from. */
static const MenuTrack *ancestor_at(const MenuTrack *mt, int mpx, int mpy) {
    if (in_menu_list(mt, mpx, mpy)) return NULL;
    const MenuTrack *a = mt->parent;
    while (a && !in_menu_list(a, mpx, mpy)) a = a->parent;
    return a;
}

static void draw_menu_overlay(const MenuTrack *mt, int hover) {
    if (mt->parent) draw_menu_overlay(mt->parent, mt->parent->open);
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

/* While the button is down SDL reports the mouse relative to the window with the keyboard focus,
 * which need not be the one with the menu. */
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
#define SUBMENU_LEAVE_MS 200 /* long enough to cross a corner of the parent on the way to the submenu */
static int show_menu_list(MenuTrack *mt, int *mouse_px, int *mouse_py, int *switch_to) {
    HostWin *hw = mt->hw;
    Uint32 wid = SDL_GetWindowID(hw->window);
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
        if (dirty) {
            draw_window_base(hw);
            draw_menu_overlay(mt, hover);
            SDL_RenderPresent(hw->renderer);
            dirty = 0;
        }
        SDL_Event ev;
        if (!SDL_WaitEventTimeout(&ev, 20)) continue;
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
                if (ancestor_at(mt, *mouse_px, *mouse_py)) break; /* its release decides */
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
                            SDL_PushEvent(&ev); /* the list it belongs to takes the choice */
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
            if (ev.type == SDL_MOUSEMOTION) break; /* a quick move must not skip a submenu item */
        } while (SDL_PollEvent(&ev));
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
        int lw = menu_list_width(sub), lh = sub->n * 16 + 2;
        MenuTrack st = *mt;
        st.ml = sub;
        st.list_y = mt->list_y + (result - 1) * 16;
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
        int lw = menu_list_width(&ml), lh = ml.n * 16 + 2;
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
                if (result == 1) plat_set_ui_scale(2);
                else if (result == 2) plat_set_ui_scale(3);
                else if (result == 3) plat_set_ui_scale(4);
                else if (result == 4) plat_set_ui_scale(5);
            } else {
                uint32_t choice = ((uint32_t)(uint16_t)menu_get_id(menu) << 16) | (uint32_t)result;
                plat_post_mouse_down((Point){0, 0}, 0, inMenuBar, choice);
            }
        }
        break;
    }
    if (host(main_id)) host(main_id)->dirty = 1;
}

/* An enabled item of the named menu (by its Mac text), as a menu choice result, or 0. */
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

/* ---- application icon ---------------------------------------------------------------------- */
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

/* ---- window management --------------------------------------------------------------------- */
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
    syncing++;
    if (hw->texture) SDL_DestroyTexture(hw->texture);
    if (hw->renderer) SDL_DestroyRenderer(hw->renderer);
    if (hw->window) SDL_DestroyWindow(hw->window);
    syncing--;
    free(hw->conv);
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
    syncing++;
    SDL_SetWindowFullscreen(hw->window, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    syncing--;
    if (!fullscreen) place(hw);
    hw->dirty = 1;
}

void plat_win_show(int id, int show, int activate) {
    HostWin *hw = host(id);
    if (!hw) return;
    syncing++;
    if (show) {
        if (!hw->visible) SDL_ShowWindow(hw->window);
        hw->visible = 1;
        if (activate) {
            SDL_RaiseWindow(hw->window);
            active_id = id;
#if SDL_VERSION_ATLEAST(2, 0, 5)
            if (hw->enabled) SDL_SetWindowInputFocus(hw->window);
#endif
        }
    } else {
        if (hw->visible) SDL_HideWindow(hw->window);
        hw->visible = 0;
    }
    syncing--;
    if (show) redraw_after_resize(hw);
    hw->dirty = 1;
}

void plat_win_activate(int id) {
    HostWin *hw = host(id);
    if (!hw || !hw->visible) return;
    syncing++;
    SDL_RaiseWindow(hw->window);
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

/* ---- pop-up menus and native resizing ------------------------------------------------------ */
int plat_popup_menu(uint32_t m, Rect control, int cur) {
    if (plat_headless) return -1;
    MenuList ml;
    build_menu_list(m, 0, cur, &ml);
    if (ml.n <= 0) return 0;
    HostWin *hw = host(active_id);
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
    int lw = menu_list_width(&ml), lh = ml.n * 16 + 2;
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
    button = (SDL_GetMouseState(NULL, NULL) & SDL_BUTTON(SDL_BUTTON_LEFT)) ? 1 : 0;
    return result > 0 ? result : 0;
}

int plat_win_track_grow(int id, int *width, int *height) {
    HostWin *hw = host(id);
    if (!hw) return 0;
    int w0 = hw->pw, h0 = hw->ph;
    int dx = 0, dy = 0, done = 0, cancelled = 0;
    Uint32 wid = SDL_GetWindowID(hw->window);
    SDL_Event ev;
    while (!done && !cancelled) {
        while (SDL_PollEvent(&ev)) {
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

/* ---- SDL input events ---------------------------------------------------------------------- */
static int key_host_enabled(void) {
    HostWin *hw = host_by_window(SDL_GetKeyboardFocus());
    if (!hw) hw = host(active_id);
    if (!hw) hw = host(main_id);
    return hw && hw->enabled;
}

static void update_mouse_for(HostWin *hw, int px, int py) {
    WindowMetrics m;
    if (!window_metrics(hw, &m)) return;
    int x = floor_d((px - m.offx) / m.sx);
    int y = floor_d((py - m.offy) / m.sy) - m.bar;
    if (hw->fullscreen) {
        if (x < 0) x = 0;
        if (x >= hw->pw) x = hw->pw - 1;
        if (y < 0) y = 0;
        if (y >= hw->ph) y = hw->ph - 1;
    }
    mouse.h = (int16_t)(hw->content.left + x);
    mouse.v = (int16_t)(hw->content.top + y);
}

static int pending_key_code = -1;
static int text_expected;
static int text_repeat;

static void handle_sdl_event(const SDL_Event *ev) {
    switch (ev->type) {
    case SDL_QUIT: {
        HostWin *hw = host(main_id);
        if (hw) request_close(hw);
        else exit(0);
        break;
    }
    case SDL_WINDOWEVENT: {
        HostWin *hw = host_by_id(ev->window.windowID);
        if (!hw) break;
        switch (ev->window.event) {
        case SDL_WINDOWEVENT_FOCUS_GAINED:
            active_id = host_id(hw);
            if (!syncing && hw->visible && hw->enabled) wm_host_activated(hw->macw);
            break;
        case SDL_WINDOWEVENT_CLOSE:
            request_close(hw);
            break;
        case SDL_WINDOWEVENT_EXPOSED:
        case SDL_WINDOWEVENT_SHOWN:
        case SDL_WINDOWEVENT_RESTORED:
            hw->dirty = 1;
            break;
        case SDL_WINDOWEVENT_SIZE_CHANGED: {
            redraw_after_resize(hw);
            if (hw->fullscreen || syncing) break;
            int bar = main_bar(hw);
            int ew = hw->pw * scale, eh = (hw->ph + bar) * scale;
            if (plat_headless || !hw->visible) break;
            if (ev->window.data1 == ew && ev->window.data2 == eh) {
                /* X can report a size the window had before the program's own resize, late enough
                 * to look like the user's. The size expected then follows and settles it. */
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
        set_key(mk, 0);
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

/* ---- screen, startup and shutdown ---------------------------------------------------------- */
static void choose_screen_size(void) {
    if (!plat_headless) {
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

void plat_attach_console(void) {}

static void host_settings_path(char *out, int n) {
    snprintf(out, n, "%s%csettings.ini", data_dir, RT_PATH_SEP);
}

static int load_saved_ui_scale(void) {
    char path[RT_PATH_MAX];
    host_settings_path(path, sizeof path);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[128];
    int saved = 0;
    while (fgets(line, sizeof line, f)) {
        int v = 0;
        if (sscanf(line, "ui_scale=%d", &v) == 1 && v >= 2 && v <= 5) saved = v;
    }
    fclose(f);
    return saved;
}

static void save_ui_scale(int s) {
    char path[RT_PATH_MAX];
    host_settings_path(path, sizeof path);
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "ui_scale=%d\n", s);
    fclose(f);
}

void plat_set_ui_scale(int s) {
    if (s < 2 || s > 5) return;
    int changed = s != scale;
    scale = s;
    save_ui_scale(s);
    menu_dirty = 1;
    HostWin *mw = host(main_id);
    if (mw) mw->dirty = 1;
    if (plat_headless || !changed) return;
    for (int i = 0; i < MAXHOST; i++) {
        HostWin *hw = &hosts[i];
        if (!hw->window) continue;
        place(hw);
        hw->dirty = 1;
    }
}

void plat_init(bool headless, int sc) {
    plat_headless = headless;
    scale = sc >= 1 ? sc : 2;
    host_t0_ms = host_uptime_ms();
    /* TickCount counts 60 Hz ticks since boot on the Mac; the game seeds its RNG from it.
     * Windowed runs start from system uptime so separate launches get different seeds;
     * headless runs keep virtual time zero-based for repeatable scripted tests. */
    boot_ms = headless ? 0.0 : host_t0_ms;
    if (!data_dir[0]) {
        char exe[RT_PATH_MAX];
        ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
        if (n > 0) {
            exe[n] = 0;
            char *slash = strrchr(exe, '/');
            if (slash) *slash = 0;
            char tmp[RT_PATH_MAX];
            snprintf(tmp, sizeof tmp, "%s/%s", exe, rt_game.data_dir);
            plat_set_data_dir(tmp);
        } else {
            plat_set_data_dir(rt_game.data_dir);
        }
    }
    mkdir(data_dir, 0777);
    if (sc < 1) {
        int saved = load_saved_ui_scale();
        if (saved) scale = saved;
    }
    if (!headless) {
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
        if (!SDL_WasInit(SDL_INIT_VIDEO) && SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0)
            rt_fatal("SDL_Init failed: %s", SDL_GetError());
    }
    choose_screen_size();
    mouse.h = (int16_t)(SCREEN_W / 2);
    mouse.v = (int16_t)(SCREEN_H / 2);
    if (headless) return;
    create_app_icon_surface();
    SDL_StartTextInput();
}

void plat_shutdown(void) {
    for (int i = 0; i < MAXHOST; i++)
        if (hosts[i].window) plat_win_destroy(i + 1);
    main_id = 0;
    if (app_icon_surface) {
        SDL_FreeSurface(app_icon_surface);
        app_icon_surface = NULL;
    }
    if (SDL_WasInit(SDL_INIT_VIDEO)) SDL_Quit();
}

/* Look for drawing done straight into screen memory, at most once a frame. */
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
    if (!plat_headless && plat_uptime_ms() - last_present_ms >= 15) plat_present();
}

/* What a poll or a Toolbox call costs in a headless run. A millisecond keeps polling loops
 * short; a program that makes thousands of calls a frame needs less (script command "pace"). */
static double poll_ms = 1.0;

void plat_pump(int wait_ms) {
    if (plat_headless) {
        /* Polling loops still consume a little virtual time so delays and scripts progress.
         * A zero-time poll inside an atomic definition call is only a query, though, and
         * must not perturb the outer operation's timing. */
        if (wait_ms > 0 || !rt_poll_suspended()) virtual_ms += wait_ms > 0 ? wait_ms : poll_ms;
        script_tick();
        return;
    }
    if (menu_dirty) {
        rebuild_menubar();
        if (host(main_id)) host(main_id)->dirty = 1;
    }
    plat_maybe_present();
    if (wait_ms > 0 && qhead == qtail) {
        SDL_Event ev;
        if (SDL_WaitEventTimeout(&ev, wait_ms)) {
            handle_sdl_event(&ev);
            while (SDL_PollEvent(&ev)) handle_sdl_event(&ev);
        }
    } else {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) handle_sdl_event(&ev);
    }
    for (int i = 0; i < MAXHOST; i++) {
        HostWin *hw = &hosts[i];
        if (!hw->window || !hw->pending_grow || SDL_GetTicks() - hw->pending_grow_ms < 60) continue;
        hw->pending_grow = 0;
        if (hw->visible && hw->enabled && (hw->pending_grow_w != hw->pw || hw->pending_grow_h != hw->ph))
            plat_post_mouse_down((Point){hw->content.top, hw->content.left}, hw->macw, inGrow,
                                 ((uint32_t)hw->pending_grow_h << 16) | (uint32_t)hw->pending_grow_w);
    }
    script_tick();
}

/* ---- file dialogs -------------------------------------------------------------------------- */
static int run_tool(char *const argv[], char *out, int outlen) {
    int fds[2];
    if (pipe(fds) != 0) return 127;
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return 127;
    }
    if (pid == 0) {
        dup2(fds[1], STDOUT_FILENO);
        int dn = open("/dev/null", O_WRONLY);
        if (dn >= 0) {
            dup2(dn, STDERR_FILENO);
            close(dn);
        }
        close(fds[0]);
        close(fds[1]);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(fds[1]);
    char buf[RT_PATH_MAX];
    int n = 0;
    for (;;) {
        ssize_t r = read(fds[0], buf + n, sizeof buf - 1 - (size_t)n);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) break;
        n += (int)r;
        if (n >= (int)sizeof buf - 1) {
            char tmp[256];
            while (read(fds[0], tmp, sizeof tmp) > 0) {}
            break;
        }
    }
    buf[n] = 0;
    close(fds[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (!(WIFEXITED(status) && WEXITSTATUS(status) == 0)) {
        if (WIFEXITED(status)) return WEXITSTATUS(status);
        return 1;
    }
    size_t len = strlen(buf);
    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) buf[--len] = 0;
    if (len == 0) return 1;
    snprintf(out, outlen, "%s", buf);
    return 0;
}

static char **script_lines;

/* The answer when nobody can be asked: the suggested or default name in the data folder. As in
 * the dialog, only a file that exists can be opened; otherwise it counts as cancelled. */
static int scripted_file(int save, const char *defname, char *out, int outlen) {
    snprintf(out, outlen, "%s%c%s", data_dir, RT_PATH_SEP, defname && *defname ? defname : rt_game.default_save);
    PlatFsInfo info;
    return save || plat_fs_stat(out, &info) == noErr;
}

int plat_file_dialog(int save, const char *prompt, const char *defname, char *out, int outlen) {
    if (plat_headless || script_lines) {
        return scripted_file(save, defname, out, outlen);
    }
    char utf_prompt[1024], def_utf[1024], initfile[RT_PATH_MAX + 32], title[1024], filearg[RT_PATH_MAX + 32];
    mac_to_utf8(prompt ? prompt : "", utf_prompt, sizeof utf_prompt);
    mac_to_utf8(defname ? defname : "", def_utf, sizeof def_utf);
    const char *def = def_utf[0] ? def_utf : rt_game.default_save;
    if (def[0] == '/') snprintf(initfile, sizeof initfile, "%s", def);
    else snprintf(initfile, sizeof initfile, "%s/%s", data_dir, def);
    snprintf(title, sizeof title, "%s", utf_prompt[0] ? utf_prompt : (save ? "Save" : "Open"));
    snprintf(filearg, sizeof filearg, "--filename=%s", initfile);
    char *za[10];
    int zi = 0;
    za[zi++] = "zenity";
    za[zi++] = "--file-selection";
    if (save) za[zi++] = "--save";
    za[zi++] = filearg;
    za[zi++] = "--title";
    za[zi++] = title;
    za[zi++] = "--file-filter=All files | *";
    za[zi++] = NULL;
    int r = run_tool(za, out, outlen);
    if (r == 0) {
        button = (SDL_GetMouseState(NULL, NULL) & SDL_BUTTON(SDL_BUTTON_LEFT)) ? 1 : 0;
        return 1;
    }
    if (r != 127 && r != 126) {
        button = (SDL_GetMouseState(NULL, NULL) & SDL_BUTTON(SDL_BUTTON_LEFT)) ? 1 : 0;
        return 0;
    }
    {
        char *ka[8];
        int ki = 0;
        ka[ki++] = "kdialog";
        ka[ki++] = "--title";
        ka[ki++] = title;
        ka[ki++] = save ? "--getsavefilename" : "--getopenfilename";
        ka[ki++] = initfile;
        ka[ki++] = "All files (*)";
        ka[ki++] = NULL;
        int kr = run_tool(ka, out, outlen);
        if (kr == 0) {
            button = (SDL_GetMouseState(NULL, NULL) & SDL_BUTTON(SDL_BUTTON_LEFT)) ? 1 : 0;
            return 1;
        }
        if (kr != 127 && kr != 126) {
            button = (SDL_GetMouseState(NULL, NULL) & SDL_BUTTON(SDL_BUTTON_LEFT)) ? 1 : 0;
            return 0;
        }
    }
    /* No dialog tool available: behave like a scripted/headless save in the data folder. */
    button = 0;
    return scripted_file(save, defname, out, outlen);
}

/* ---- input scripts ------------------------------------------------------------------------- */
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

/* "-" reads the commands from standard input while the program runs. Virtual time stands still until
 * the next line arrives, so typing a session by hand gives the same run as a script file with it. */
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

/* One line per native window, for tests: fields separated by '|'. */
static void dump_windows(const char *path) {
    FILE *f = fopen(path, "w");
    if (!f) return;
    if (menu_dirty && !plat_headless) rebuild_menubar();
    fprintf(f, "state|scale=%d|headless=%d|screen=%dx%d|origin=%d,%d\n", scale, plat_headless ? 1 : 0, screen_w, screen_h,
            screen_x, screen_y);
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

/* Translate a script key name to a Mac virtual key code and character code. */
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
        static const struct { int ch, key; } keys[] = {
            {'a',0x00},{'s',0x01},{'d',0x02},{'f',0x03},{'h',0x04},{'g',0x05},{'z',0x06},
            {'x',0x07},{'c',0x08},{'v',0x09},{'b',0x0B},{'q',0x0C},{'w',0x0D},{'e',0x0E},
            {'r',0x0F},{'y',0x10},{'t',0x11},{'1',0x12},{'2',0x13},{'3',0x14},{'4',0x15},
            {'6',0x16},{'5',0x17},{'=',0x18},{'9',0x19},{'7',0x1A},{'-',0x1B},{'8',0x1C},
            {'0',0x1D},{']',0x1E},{'o',0x1F},{'u',0x20},{'[',0x21},{'i',0x22},{'p',0x23},
            {'l',0x25},{'j',0x26},{39,0x27},{'k',0x28},{';',0x29},{92,0x2A},{',',0x2B},
            {'/',0x2C},{'n',0x2D},{'m',0x2E},{'.',0x2F},{' ',0x31},{96,0x32},
        };
        int ch = (unsigned char)name[0] >= 'A' && (unsigned char)name[0] <= 'Z' ? (unsigned char)name[0] + 32 : (unsigned char)name[0];
        *charcode = ch;
        *keycode = 0;
        for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
            if (keys[i].ch == ch) { *keycode = keys[i].key; break; }
        return 1;
    }
    return 0;
}

/* A modifier key changes the state later events carry; like on a Mac it is not an event itself. */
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

void script_tick(void) {
    while ((script_pos < script_n || script_live) && now_ms() >= script_wait_until) {
        if (script_pos >= script_n && !script_read_live()) break;
        char *l = script_lines[script_pos++];
        char arg[256] = {0};
        int x, y;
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
            if (x == 0xF001) plat_set_ui_scale(2);
            else if (x == 0xF002) plat_set_ui_scale(3);
            else if (x == 0xF003) plat_set_ui_scale(4);
            else if (x == 0xF004) plat_set_ui_scale(5);
            else rt_fatal("unknown native menu command: %s", l);
        } else if (!strcmp(l, "wmclose")) {
            if (!plat_headless) request_close(host(main_id));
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

/* ---- screenshot and clipboard -------------------------------------------------------------- */
/* The Mac screen as a Mac would show it: windows in their stacking order over the desktop. */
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

/* Clipboard text: Mac Roman CR <-> UTF-8 LF (the Linux desktop clipboard). */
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

static int run_alert_tool(char *const argv[], int *status, char *out, int outlen) {
    if (out && outlen > 0) out[0] = 0;
    int fds[2];
    if (pipe(fds) != 0) return 0;
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return 0;
    }
    if (pid == 0) {
        close(fds[0]);
        dup2(fds[1], STDOUT_FILENO);
        close(fds[1]);
        int dn = open("/dev/null", O_WRONLY);
        if (dn >= 0) {
            dup2(dn, STDERR_FILENO);
            close(dn);
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    close(fds[1]);
    char buf[256];
    int n = 0;
    for (;;) {
        ssize_t r = read(fds[0], buf, sizeof buf);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) break;
        if (out && outlen > 1 && n < outlen - 1) {
            int copy = (int)r;
            if (copy > outlen - 1 - n) copy = outlen - 1 - n;
            memcpy(out + n, buf, (size_t)copy);
            n += copy;
        }
    }
    close(fds[0]);
    if (out && outlen > 0) {
        out[n] = 0;
        while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r' ||
                         out[n - 1] == ' ' || out[n - 1] == '\t'))
            out[--n] = 0;
    }
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    if (!WIFEXITED(st)) { *status = -1; return 1; }
    *status = WEXITSTATUS(st);
    return 1;
}

int plat_alert(int type, const char *title, const char *text,
               const char *const *buttons, int nbuttons, int default_button) {
    if (nbuttons < 1) nbuttons = 1;
    if (default_button < 1 || default_button > nbuttons) default_button = 1;
    if (plat_headless) return default_button;
    char *za[14];
    int zi = 0, status = 127;
    za[zi++] = "zenity";
    za[zi++] = nbuttons <= 1 ? (type == 0 ? "--error" : type == 2 ? "--warning" : "--info")
                             : "--question";
    za[zi++] = "--title";
    za[zi++] = (char *)(title && *title ? title : "Alert");
    za[zi++] = "--text";
    za[zi++] = (char *)(text ? text : "");
    if (nbuttons > 1 && buttons && buttons[0]) {
        za[zi++] = "--ok-label";
        za[zi++] = (char *)buttons[0];
    }
    if (nbuttons > 1 && buttons && buttons[1]) {
        za[zi++] = "--cancel-label";
        za[zi++] = (char *)buttons[1];
    }
    if (nbuttons > 2 && buttons && buttons[2]) {
        za[zi++] = "--extra-button";
        za[zi++] = (char *)buttons[2];
    }
    za[zi++] = NULL;
    char answer[128];
    if (run_alert_tool(za, &status, answer, sizeof answer) && status != 127 && status != 126) {
        if (nbuttons <= 1) return 1;
        if (status == 0) return 1;
        if (status == 1) {
            if (nbuttons > 2 && buttons && buttons[2] && strcmp(answer, buttons[2]) == 0)
                return 3;
            return 2;
        }
        if (status == 2 || status == 3) return 3;
        return default_button;
    }
    char *ka[10];
    int ki = 0;
    ka[ki++] = "kdialog";
    ka[ki++] = "--title";
    ka[ki++] = (char *)(title && *title ? title : "Alert");
    if (nbuttons <= 1) {
        ka[ki++] = type == 2 ? "--msgbox" : "--sorry";
        ka[ki++] = (char *)(text ? text : "");
    } else {
        ka[ki++] = "--yesnocancel";
        ka[ki++] = (char *)(text ? text : "");
    }
    ka[ki++] = NULL;
    if (run_alert_tool(ka, &status, NULL, 0) && status != 127 && status != 126) {
        if (nbuttons <= 1) return 1;
        if (status == 0) return 1;
        if (status == 1) return 2;
        if (status == 2) return 3;
        return default_button;
    }
    return default_button;
}