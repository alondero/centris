/* Shared Win32 host platform: native window integration, menu bar, input, timing, file dialogs and test scripts.
 * Included by plat_sdl.c or plat_win32.c, which select the presentation backend before inclusion.
 *
 * Every Mac window is a native window whose client area shows that window's own pixels, scaled.
 * Mac global (h, v) maps from the Mac screen origin on the desktop: the main window's client
 * origin after native chrome, shifted for a main window that does not sit at (0,0). Native chrome
 * never moves the Mac window frame; it moves the screen origin, so secondary windows stay aligned
 * with the main window's content and a screen-covering window still matches the display bounds.
 * The main window carries the game's menus as a native menu bar and owns the other windows, so
 * panels and dialogs stay above it. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <errno.h>
#include <io.h>
#if HOST_BACKEND_SDL
#include <SDL.h>
#include <SDL_syswm.h>
#endif
#include "wm.h"
#include "pixels.h"

bool plat_headless;
static int scale = 2;
static int screen_x, screen_y;   /* desktop pixels where Mac global (0, 0) lands */
static RECT work_area;
static LARGE_INTEGER freq, t0;
static double virtual_ms;
static double boot_ms;
static DWORD last_present_ms;
static Point mouse;
static int button;
static uint8_t keymap[16];
static char data_dir[MAX_PATH];
static int menu_dirty;

#define QSIZE 256
static HostEvent queue[QSIZE];
static int qhead, qtail;
static HostEvent pending_autokey;
static int autokey_pending;

/* Headless runs use virtual time only: it advances when the game waits or polls, never with the
 * wall clock, so scripted runs behave the same on a fast and a slow machine. */
static double now_ms(void) {
    if (plat_headless) return virtual_ms;
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return boot_ms + (double)(t.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart + virtual_ms;
}

uint32_t plat_ticks(void) { return (uint32_t)(uint64_t)(now_ms() * 60.0 / 1000.0); }
uint64_t plat_microseconds(void) { return (uint64_t)(now_ms() * 1000.0); }

uint32_t plat_uptime_ms(void) {
    return plat_headless ? (uint32_t)(uint64_t)virtual_ms : GetTickCount();
}

void plat_sleep_ms(int ms) {
    if (ms <= 0) return;
    if (plat_headless) virtual_ms += ms;
    else Sleep((DWORD)ms);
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

void plat_set_data_dir(const char *dir) {
    if (!GetFullPathNameA(dir, MAX_PATH, data_dir, NULL)) snprintf(data_dir, sizeof data_dir, "%s", dir);
    size_t n = strlen(data_dir);
    while (n > 3 && (data_dir[n - 1] == '\\' || data_dir[n - 1] == '/')) data_dir[--n] = 0;
}

/* ---- host file-system primitives for the File Manager ------------------------------------- */
static uint32_t plat_fs_mactime(const FILETIME *ft) {
    ULARGE_INTEGER u;
    u.LowPart = ft->dwLowDateTime;
    u.HighPart = ft->dwHighDateTime;
    unsigned long long ticks = (unsigned long long)u.QuadPart / 10000000ULL;
    if (ticks < 9561628800ULL) return 0;
    return (uint32_t)(ticks - 9561628800ULL);
}

static int plat_fs_err_win(DWORD e) {
    switch (e) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_NO_MORE_FILES: return fnfErr;
    case ERROR_PATH_NOT_FOUND: return dirNFErr;
    case ERROR_ACCESS_DENIED: return permErr;
    case ERROR_SHARING_VIOLATION: return fBsyErr;
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS: return dupFNErr;
    case ERROR_DIR_NOT_EMPTY: return fBsyErr;
    case ERROR_DISK_FULL: return dskFulErr;
    default: return ioErr;
    }
}

int plat_fs_stat(const char *path, PlatFsInfo *out) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &a)) return plat_fs_err_win(GetLastError());
    if (out) {
        out->is_dir = (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        out->size = ((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow;
        out->crdate = plat_fs_mactime(&a.ftCreationTime);
        out->mddate = plat_fs_mactime(&a.ftLastWriteTime);
    }
    return noErr;
}

int plat_fs_mkdir(const char *path) {
    if (CreateDirectoryA(path, NULL)) return noErr;
    DWORD e = GetLastError();
    if (e == ERROR_ALREADY_EXISTS && plat_fs_stat(path, NULL) == noErr) return dupFNErr;
    return plat_fs_err_win(e);
}

int plat_fs_remove_file(const char *path) {
    if (DeleteFileA(path)) return noErr;
    return plat_fs_err_win(GetLastError());
}

int plat_fs_remove_dir(const char *path) {
    if (RemoveDirectoryA(path)) return noErr;
    return plat_fs_err_win(GetLastError());
}

int plat_fs_rename(const char *from, const char *to) {
    if (MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING)) return noErr;
    return plat_fs_err_win(GetLastError());
}

int plat_fs_read_dir(const char *dir, PlatFsDirFn fn, void *ctx) {
    PlatFsInfo st;
    int err = plat_fs_stat(dir, &st);
    if (err != noErr) return err;
    if (!st.is_dir) return dirNFErr;
    char pattern[RT_PATH_MAX + 8];
    snprintf(pattern, sizeof pattern, "%s\\*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        return (e == ERROR_FILE_NOT_FOUND || e == ERROR_NO_MORE_FILES) ? noErr : plat_fs_err_win(e);
    }
    int stop = 0;
    do {
        if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
        int is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (fn && fn(fd.cFileName, is_dir, ctx)) { stop = 1; break; }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    (void)stop;
    return noErr;
}

int plat_fs_chsize(FILE *f, uint64_t size) {
    if (!f) return ioErr;
    if (size > 0x7FFFFFFFULL) return paramErr;
    return _chsize_s(_fileno(f), (__int64)size) == 0 ? noErr : ioErr;
}

static int mac_keycode(int vk) {
    static const struct { int vk, mac; } map[] = {
        {'A', 0x00}, {'S', 0x01}, {'D', 0x02}, {'F', 0x03}, {'H', 0x04}, {'G', 0x05}, {'Z', 0x06},
        {'X', 0x07}, {'C', 0x08}, {'V', 0x09}, {'B', 0x0B}, {'Q', 0x0C}, {'W', 0x0D}, {'E', 0x0E},
        {'R', 0x0F}, {'Y', 0x10}, {'T', 0x11}, {'1', 0x12}, {'2', 0x13}, {'3', 0x14}, {'4', 0x15},
        {'6', 0x16}, {'5', 0x17}, {VK_OEM_PLUS, 0x18}, {'9', 0x19}, {'7', 0x1A}, {VK_OEM_MINUS, 0x1B},
        {'8', 0x1C}, {'0', 0x1D}, {VK_OEM_6, 0x1E}, {'O', 0x1F}, {'U', 0x20}, {VK_OEM_4, 0x21},
        {'I', 0x22}, {'P', 0x23}, {VK_RETURN, 0x24}, {'L', 0x25}, {'J', 0x26}, {VK_OEM_7, 0x27},
        {'K', 0x28}, {VK_OEM_1, 0x29}, {VK_OEM_5, 0x2A}, {VK_OEM_COMMA, 0x2B}, {VK_OEM_2, 0x2C},
        {'N', 0x2D}, {'M', 0x2E}, {VK_OEM_PERIOD, 0x2F}, {VK_TAB, 0x30}, {VK_SPACE, 0x31},
        {VK_OEM_3, 0x32}, {VK_BACK, 0x33}, {VK_ESCAPE, 0x35}, {VK_SHIFT, 0x38}, {VK_CAPITAL, 0x39},
        {VK_MENU, 0x3A}, {VK_CONTROL, 0x37}, {VK_DECIMAL, 0x41}, {VK_MULTIPLY, 0x43}, {VK_ADD, 0x45},
        {VK_CLEAR, 0x47}, {VK_DIVIDE, 0x4B}, {VK_SUBTRACT, 0x4E}, {VK_NUMPAD0, 0x52},
        {VK_NUMPAD1, 0x53}, {VK_NUMPAD2, 0x54}, {VK_NUMPAD3, 0x55}, {VK_NUMPAD4, 0x56},
        {VK_NUMPAD5, 0x57}, {VK_NUMPAD6, 0x58}, {VK_NUMPAD7, 0x59}, {VK_NUMPAD8, 0x5B},
        {VK_NUMPAD9, 0x5C}, {VK_HOME, 0x73}, {VK_PRIOR, 0x74}, {VK_DELETE, 0x75}, {VK_END, 0x77},
        {VK_NEXT, 0x79}, {VK_LEFT, 0x7B}, {VK_RIGHT, 0x7C}, {VK_DOWN, 0x7D}, {VK_UP, 0x7E},
        {VK_F1, 0x7A}, {VK_F2, 0x78}, {VK_F3, 0x63}, {VK_F4, 0x76},
    };
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
        if (map[i].vk == vk) return map[i].mac;
    return -1;
}

static int special_char(int vk) {
    switch (vk) {
    case VK_LEFT: return 0x1C;
    case VK_RIGHT: return 0x1D;
    case VK_UP: return 0x1E;
    case VK_DOWN: return 0x1F;
    case VK_HOME: return 0x01;
    case VK_END: return 0x04;
    case VK_PRIOR: return 0x0B;
    case VK_NEXT: return 0x0C;
    case VK_DELETE: return 0x7F;
    case VK_ESCAPE: return 0x1B;
    case VK_CLEAR: return 0x1B;
    default: return -1;
    }
}

static uint16_t script_mods;   /* modifier keys held by the script */

uint16_t plat_modifiers(void) {
    uint16_t m = script_mods;
    if (!button) m |= modBtnState;
    if (!plat_headless) {
        if (GetKeyState(VK_CONTROL) & 0x8000) m |= modCmdKey;
        if (GetKeyState(VK_SHIFT) & 0x8000) m |= modShiftKey;
        if (GetKeyState(VK_MENU) & 0x8000) m |= modOptionKey;
        if (GetKeyState(VK_CAPITAL) & 1) m |= modAlphaLock;
    }
    return m;
}

static void set_key(int mac, int down) {
    if (mac < 0 || mac > 127) return;
    /* KeyMap bit order: byte k/8, bit k%8 (little-endian bits within each byte) */
    if (down) keymap[mac >> 3] |= (uint8_t)(1 << (mac & 7));
    else keymap[mac >> 3] &= (uint8_t)~(1 << (mac & 7));
}

/* Mac text is Mac Roman (code page 10000). */
static void mac_to_wide(const char *s, WCHAR *out, int n) {
    if (!MultiByteToWideChar(10000, 0, s, -1, out, n)) MultiByteToWideChar(CP_ACP, 0, s, -1, out, n);
}

static int wide_to_mac(WCHAR c) {
    if (c < 0x80) return c;
    char b[4];
    BOOL lossy = FALSE;
    int n = WideCharToMultiByte(10000, 0, &c, 1, b, sizeof b, NULL, &lossy);
    return n == 1 && !lossy ? (uint8_t)b[0] : '?';
}

static void wide_to_utf8(const WCHAR *s, char *out, int n) {
    if (!WideCharToMultiByte(CP_UTF8, 0, s, -1, out, n, NULL, NULL)) out[0] = 0;
}

static int floor_div(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

/* ---- native windows ---------------------------------------------------------------------- */
#define MAXHOST 64
typedef struct {
#if HOST_BACKEND_SDL
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture;
    SDL_Texture *target;
    WNDPROC old_proc;
#endif
    HWND hwnd;
    uint32_t macw;
    int proc, go_away, grow;
    char title[256];
    Rect content;      /* Mac global coordinates */
    uint32_t pixels;   /* Mac address of the pw x ph pixels at depth */
    int pw, ph, depth;
    uint32_t ctab;
    int fullscreen;    /* borderless full-screen presentation */
#if HOST_BACKEND_SDL
    int texw, texh, targetw, targeth;
#endif
    uint32_t *conv;
    int conv_cap;
    int in_sizemove, size_pending, dirty;
} HostWin;

static HostWin hosts[MAXHOST];   /* id = index + 1 */
static int main_id;
static int syncing;              /* the runtime is changing native windows itself */
static int grow_tracking, grow_w, grow_h;
static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp);
#if !HOST_BACKEND_SDL
static const WCHAR CLASS_NAME[] = L"MacRecompWindow";
#endif

static HostWin *host(int id) { return id > 0 && id <= MAXHOST && hosts[id - 1].hwnd ? &hosts[id - 1] : NULL; }
static int host_id(const HostWin *hw) { return (int)(hw - hosts) + 1; }

static HostWin *host_of(HWND h) {
    LONG_PTR id = GetWindowLongPtrW(h, GWLP_USERDATA);
    HostWin *hw = host((int)id);
    return hw && hw->hwnd == h ? hw : NULL;
}

static HWND main_hwnd(void) {
    HostWin *m = host(main_id);
    return m ? m->hwnd : NULL;
}

#if HOST_BACKEND_SDL
static HWND hwnd_from_sdl(SDL_Window *w) {
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(w, &info) || info.subsystem != SDL_SYSWM_WINDOWS) return NULL;
    return info.info.win.window;
}

static void subclass_window(HostWin *hw) {
    hw->hwnd = hwnd_from_sdl(hw->window);
    if (!hw->hwnd) rt_fatal("SDL window has no Windows handle");
    hw->old_proc = (WNDPROC)GetWindowLongPtrW(hw->hwnd, GWLP_WNDPROC);
    SetWindowLongPtrW(hw->hwnd, GWLP_WNDPROC, (LONG_PTR)wndproc);
}

static void unsubclass_window(HostWin *hw) {
    if (hw->hwnd && hw->old_proc && IsWindow(hw->hwnd))
        SetWindowLongPtrW(hw->hwnd, GWLP_WNDPROC, (LONG_PTR)hw->old_proc);
    hw->old_proc = NULL;
}

#endif

/* Native frames for the Mac window kinds: the main window is an application window, whose close
 * button runs the game's own Close or Quit (see sync_close_box and WM_CLOSE); dialog-style windows are captioned
 * popups, with a close button only if the Mac window has a close box; document windows are tool windows, resizable if they have a grow box. */
static int panel_window(const HostWin *hw) {
    return host_id(hw) != main_id && wm_borderless_panel(hw->proc, hw->go_away, hw->title);
}

static void host_style(const HostWin *hw, int is_main, DWORD *style, DWORD *ex) {
    if (hw->fullscreen) {
        *style = WS_POPUP;
        *ex = 0;
        return;
    }
    DWORD sizing = hw->grow ? WS_THICKFRAME | WS_MAXIMIZEBOX : 0;
    if (is_main) {
        *style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | sizing;
        *ex = 0;
    } else if (wm_borderless_panel(hw->proc, hw->go_away, hw->title)) {
        /* An untitled plainDBox with no close box is a borderless overlay panel. */
        *style = WS_POPUP;
        *ex = WS_EX_TOOLWINDOW;
    } else if (hw->proc == 1 || hw->proc == 2 || hw->proc == 3 || hw->proc == 5) {
        *style = WS_POPUP | WS_CAPTION | (hw->go_away ? WS_SYSMENU : 0);
        *ex = WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE;
    } else {
        *style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | sizing;
        *ex = WS_EX_TOOLWINDOW;
    }
}

static void apply_title(HostWin *hw) {
    /* Mac windows with a dialog-box frame have no title bar, so their title was never shown;
     * natively they get a caption and carry the game's name. A borderless panel has no caption
     * and no title. */
    int titled = !(hw->proc == 1 || hw->proc == 2 || hw->proc == 3) && !panel_window(hw);
    const char *title = panel_window(hw) ? "" : (titled && hw->title[0] ? hw->title : rt_game.name);
    WCHAR w[256];
    mac_to_wide(title, w, 256);
    syncing++;
    SetWindowTextW(hw->hwnd, w);
    syncing--;
}

/* ---- application icon ---------------------------------------------------------------------- */
static HICON app_icon_big, app_icon_small;

/* Build an icon resource image (BITMAPINFOHEADER + bottom-up BGRA + 1-bit AND mask) so
 * CreateIconFromResourceEx can turn it into a native taskbar and title-bar icon. */
static HICON make_app_hicon(const RtIcon *ic) {
    if (!ic || !ic->rgba || ic->width <= 0 || ic->height <= 0 || ic->width > 256 || ic->height > 256) return NULL;
    int w = ic->width, h = ic->height;
    int mask_stride = ((w + 31) / 32) * 4;
    size_t xor_bytes = (size_t)w * (size_t)h * 4;
    size_t and_bytes = (size_t)mask_stride * (size_t)h;
    size_t total = sizeof(BITMAPINFOHEADER) + xor_bytes + and_bytes;
    uint8_t *buf = (uint8_t *)calloc(1, total);
    if (!buf) return NULL;
    BITMAPINFOHEADER bi;
    memset(&bi, 0, sizeof bi);
    bi.biSize = sizeof(BITMAPINFOHEADER);
    bi.biWidth = w;
    bi.biHeight = h * 2;
    bi.biPlanes = 1;
    bi.biBitCount = 32;
    bi.biCompression = BI_RGB;
    memcpy(buf, &bi, sizeof bi);
    uint8_t *xor = buf + sizeof(BITMAPINFOHEADER);
    uint8_t *and_mask = xor + xor_bytes;
    for (int y = 0; y < h; y++) {
        const uint8_t *src = ic->rgba + (size_t)(h - 1 - y) * (size_t)w * 4;
        uint8_t *dst = xor + (size_t)y * (size_t)w * 4;
        uint8_t *arow = and_mask + (size_t)y * (size_t)mask_stride;
        for (int x = 0; x < w; x++) {
            uint8_t r = src[x * 4], g = src[x * 4 + 1], b = src[x * 4 + 2], a = src[x * 4 + 3];
            dst[x * 4] = b;
            dst[x * 4 + 1] = g;
            dst[x * 4 + 2] = r;
            dst[x * 4 + 3] = a;
            if (a < 128) arow[x >> 3] |= (uint8_t)(0x80u >> (x & 7));
        }
    }
    HICON hicon = CreateIconFromResourceEx(buf, (DWORD)total, TRUE, 0x00030000, w, h, LR_DEFAULTCOLOR);
    free(buf);
    return hicon;
}

static const RtIcon *pick_app_icon(int target) {
    const RtIcon *best = NULL;
    int best_diff = 0;
    for (int i = 0; i < rt_game.icon_count; i++) {
        const RtIcon *ic = &rt_game.icons[i];
        if (!ic->rgba || ic->width <= 0 || ic->height <= 0) continue;
        int diff = ic->width > target ? ic->width - target : target - ic->width;
        if (!best || diff < best_diff || (diff == best_diff && ic->width > best->width)) {
            best = ic;
            best_diff = diff;
        }
    }
    return best;
}

static void create_app_icons(void) {
    if (!rt_game.icons || rt_game.icon_count <= 0) return;
    int small_px = GetSystemMetrics(SM_CXSMICON);
    int big_px = GetSystemMetrics(SM_CXICON);
    if (small_px <= 0) small_px = 16;
    if (big_px <= 0) big_px = 32;
    const RtIcon *small_src = pick_app_icon(small_px);
    const RtIcon *big_src = pick_app_icon(big_px);
    if (small_src) app_icon_small = make_app_hicon(small_src);
    if (big_src == small_src) app_icon_big = app_icon_small;
    else if (big_src) app_icon_big = make_app_hicon(big_src);
    if (!app_icon_small) app_icon_small = app_icon_big;
    if (!app_icon_big) app_icon_big = app_icon_small;
}

static void apply_icon(HostWin *hw) {
    if (!hw || !hw->hwnd) return;
    if (app_icon_small) SendMessageW(hw->hwnd, WM_SETICON, ICON_SMALL, (LPARAM)app_icon_small);
    if (app_icon_big) SendMessageW(hw->hwnd, WM_SETICON, ICON_BIG, (LPARAM)app_icon_big);
}

/* Where the pixels are drawn inside the client area: the window's own scaled frame, or a
 * borderless full-screen view fitted to the client area with its aspect ratio kept. */
static int dest_rect(const HostWin *hw, RECT cr, int *dx, int *dy, int *dw, int *dh) {
    if (hw->pw <= 0 || hw->ph <= 0) return 0;
    if (!hw->fullscreen) {
        *dx = *dy = 0;
        *dw = hw->pw * scale;
        *dh = hw->ph * scale;
        return 1;
    }
    if (cr.right <= 0 || cr.bottom <= 0) return 0;
    double sx = (double)cr.right / hw->pw, sy = (double)cr.bottom / hw->ph;
    double s = sx < sy ? sx : sy;
    int dwv = (int)(hw->pw * s + 0.5), dhv = (int)(hw->ph * s + 0.5);
    if (dwv < 1) dwv = 1;
    if (dhv < 1) dhv = 1;
    *dx = (cr.right - dwv) / 2;
    *dy = (cr.bottom - dhv) / 2;
    *dw = dwv;
    *dh = dhv;
    return 1;
}

static void place(HostWin *hw);
static void reposition_after_origin_change(HostWin *except);
static int repositioning;

/* Move and size the native window so its client area covers the Mac content, allowing for the
 * frame, the menu bar (which may wrap) and a scaled position that is off by less than a pixel. */
static void place(HostWin *hw) {
    if (!hw->hwnd || IsIconic(hw->hwnd)) return;
    if (hw->fullscreen) {
        RECT wa = work_area;
        if (wa.right <= wa.left || wa.bottom <= wa.top) {
            HMONITOR mon = MonitorFromWindow(hw->hwnd, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi;
            mi.cbSize = sizeof mi;
            if (mon && GetMonitorInfoW(mon, &mi)) wa = mi.rcMonitor;
        }
        RECT now;
        GetWindowRect(hw->hwnd, &now);
        if (now.left != wa.left || now.top != wa.top || now.right != wa.right || now.bottom != wa.bottom) {
            syncing++;
            SetWindowPos(hw->hwnd, NULL, wa.left, wa.top, wa.right - wa.left, wa.bottom - wa.top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            syncing--;
        }
        return;
    }
    if (hw->pw <= 0 || hw->ph <= 0) return;
    RECT want = {screen_x + hw->content.left * scale, screen_y + hw->content.top * scale, 0, 0};
    want.right = want.left + hw->pw * scale;
    want.bottom = want.top + hw->ph * scale;
    int ww = want.right - want.left, wh = want.bottom - want.top;
    RECT cr;
    POINT o = {0, 0};
    GetClientRect(hw->hwnd, &cr);
    ClientToScreen(hw->hwnd, &o);
    if (abs(o.x - want.left) < scale && abs(o.y - want.top) < scale && abs(cr.right - ww) < scale &&
        abs(cr.bottom - wh) < scale)
        return;
    syncing++;
    if (IsZoomed(hw->hwnd)) ShowWindow(hw->hwnd, SW_SHOWNOACTIVATE);
#if HOST_BACKEND_SDL
    SDL_SetWindowSize(hw->window, ww, wh);
    GetClientRect(hw->hwnd, &cr);
    int dw = ww - cr.right, dh = wh - cr.bottom;
    if (dw || dh) SDL_SetWindowSize(hw->window, ww + dw, wh + dh);
#else
    RECT wr = want;
    AdjustWindowRectEx(&wr, (DWORD)GetWindowLongW(hw->hwnd, GWL_STYLE), GetMenu(hw->hwnd) != NULL,
                       (DWORD)GetWindowLongW(hw->hwnd, GWL_EXSTYLE));
    SetWindowPos(hw->hwnd, NULL, wr.left, wr.top, wr.right - wr.left, wr.bottom - wr.top, SWP_NOZORDER | SWP_NOACTIVATE);
    GetClientRect(hw->hwnd, &cr);
    o = (POINT){0, 0};
    ClientToScreen(hw->hwnd, &o);
    int rdx = want.left - o.x, rdy = want.top - o.y, dw = ww - cr.right, dh = wh - cr.bottom;
    if (rdx || rdy || dw || dh) {
        RECT now;
        GetWindowRect(hw->hwnd, &now);
        SetWindowPos(hw->hwnd, NULL, now.left + rdx, now.top + rdy, now.right - now.left + dw, now.bottom - now.top + dh,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
#endif
    /* Move the outer window (keeping its size) so its client area lands on the Mac content's
     * desktop position, with the native frame and menu bar kept inside the work area. */
    o = (POINT){0, 0};
    ClientToScreen(hw->hwnd, &o);
    int dx = want.left - o.x, dy = want.top - o.y;
    RECT now;
    GetWindowRect(hw->hwnd, &now);
    int left = now.left + dx, top = now.top + dy;
    if (!plat_headless) {
        if (left < work_area.left) left = work_area.left;
        if (top < work_area.top) top = work_area.top;
    }
    if (left != now.left || top != now.top)
        SetWindowPos(hw->hwnd, NULL, left, top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    syncing--;
    if (left != now.left + dx || top != now.top + dy) {
        POINT np = {0, 0};
        ClientToScreen(hw->hwnd, &np);
        if (host_id(hw) == main_id) {
            /* Keep the Mac window where it is; the native frame pushed the screen origin instead. */
            int nsx = np.x - hw->content.left * scale;
            int nsy = np.y - hw->content.top * scale;
            if (nsx != screen_x || nsy != screen_y) {
                screen_x = nsx;
                screen_y = nsy;
                reposition_after_origin_change(hw);
            }
        } else {
            /* The native frame was kept on the desktop, so move the Mac window with its client area. */
            int h = floor_div(np.x - screen_x, scale), v = floor_div(np.y - screen_y, scale);
            if (h != hw->content.left || v != hw->content.top) {
                hw->content = rect_offset(hw->content, h - hw->content.left, v - hw->content.top);
                wm_host_moved(hw->macw, h, v);
            }
        }
    }
}

/* Every window follows the Mac screen origin. Re-place the others when the main window's native
 * chrome or the user moves it; guard against re-entering from one of those placements. */
static void reposition_after_origin_change(HostWin *except) {
    if (repositioning) return;
    repositioning = 1;
    for (int i = 0; i < MAXHOST; i++) {
        HostWin *o = &hosts[i];
        if (o->hwnd && o != except) place(o);
    }
    repositioning = 0;
}

/* The close button, Alt+F4 and the window menu's Close follow the Mac close box, except on the
 * main window: it is the application's window, so it can always be closed (see WM_CLOSE). */
static uint32_t game_menu_choice(const char *item);

/* The native close button works when there is something for it to do: the Mac window has a
 * close box, or it is the main window and the game's Game/File menu offers Close or Quit. */
static void sync_close_box(HostWin *hw) {
    HMENU sys = GetSystemMenu(hw->hwnd, FALSE);
    int on = hw->go_away || ((int)(hw - hosts) + 1 == main_id && (game_menu_choice("Close") || game_menu_choice("Quit")));
    if (sys) EnableMenuItem(sys, SC_CLOSE, MF_BYCOMMAND | (on ? MF_ENABLED : MF_GRAYED));
}

static void restyle(HostWin *hw) {
    DWORD st, ex;
    host_style(hw, host_id(hw) == main_id, &st, &ex);
    DWORD keep = (DWORD)GetWindowLongW(hw->hwnd, GWL_STYLE) & (WS_VISIBLE | WS_DISABLED | WS_MAXIMIZE | WS_MINIMIZE);
    syncing++;
    SetWindowLongW(hw->hwnd, GWL_STYLE, (LONG)(st | keep));
    SetWindowLongW(hw->hwnd, GWL_EXSTYLE, (LONG)ex);
    SetWindowPos(hw->hwnd, NULL, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    syncing--;
    sync_close_box(hw);
    apply_title(hw);
    if (host_id(hw) == main_id) menu_dirty = 1;
    place(hw);
}

/* The rows of a window's own buffer or display page, NULL when the span is out of range. */
static const uint8_t *host_pixel_base(HostWin *hw, int depth, int *row_bytes) {
    int rb = display_pixmap_row_bytes(hw->pw, depth);
    *row_bytes = rb;
    return px_span(hw->pixels, (uint64_t)(uint32_t)rb * (uint64_t)hw->ph);
}

#if HOST_BACKEND_SDL
static SDL_Renderer *create_renderer(SDL_Window *window) {
    SDL_Renderer *renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_TARGETTEXTURE);
    if (!renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_TARGETTEXTURE);
    if (!renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
    if (!renderer) renderer = SDL_CreateRenderer(window, -1, 0);
    return renderer;
}

static void destroy_renderer(HostWin *hw) {
    if (hw->texture) SDL_DestroyTexture(hw->texture);
    if (hw->target) SDL_DestroyTexture(hw->target);
    if (hw->renderer) SDL_DestroyRenderer(hw->renderer);
    hw->texture = NULL;
    hw->target = NULL;
    hw->renderer = NULL;
    hw->texw = hw->texh = 0;
    hw->targetw = hw->targeth = 0;
}

/* Resize notifications can arrive through the Win32 proc while SDL's renderer still has the old
 * output size, so make the renderer track the actual client area before presenting. */
static void sync_renderer_output(HostWin *hw) {
    if (!hw->renderer) return;
    RECT cr;
    int rw = 0, rh = 0;
    GetClientRect(hw->hwnd, &cr);
    SDL_GetRendererOutputSize(hw->renderer, &rw, &rh);
    if (rw == cr.right && rh == cr.bottom) return;
    destroy_renderer(hw);
    hw->renderer = create_renderer(hw->window);
}

/* Show a window's pixels, scaled; anything past them (while a resize is pending) is the desktop-neutral background. */
static int ensure_texture(HostWin *hw) {
    if (!hw->renderer || hw->pw <= 0 || hw->ph <= 0) return 0;
    if (hw->texture && hw->texw == hw->pw && hw->texh == hw->ph) return 1;
    if (hw->texture) SDL_DestroyTexture(hw->texture);
    hw->texture = SDL_CreateTexture(hw->renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, hw->pw, hw->ph);
    if (!hw->texture) return 0;
    SDL_SetTextureBlendMode(hw->texture, SDL_BLENDMODE_NONE);
    hw->texw = hw->pw;
    hw->texh = hw->ph;
    return 1;
}

static int ensure_target(HostWin *hw, int w, int h) {
    if (!hw->renderer || w <= 0 || h <= 0) return 0;
    if (hw->target && hw->targetw == w && hw->targeth == h) return 1;
    if (hw->target) SDL_DestroyTexture(hw->target);
    hw->target = SDL_CreateTexture(hw->renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, w, h);
    if (!hw->target) {
        hw->targetw = hw->targeth = 0;
        return 0;
    }
    SDL_SetTextureBlendMode(hw->target, SDL_BLENDMODE_NONE);
    hw->targetw = w;
    hw->targeth = h;
    return 1;
}

static int draw_frame(HostWin *hw) {
    sync_renderer_output(hw);
    if (!hw->renderer || !hw->pixels || hw->pw <= 0 || hw->ph <= 0 || !ensure_texture(hw)) return 0;
    int n = hw->pw * hw->ph;
    if (n > hw->conv_cap) {
        free(hw->conv);
        hw->conv = (uint32_t *)malloc(sizeof(uint32_t) * (size_t)n);
        if (!hw->conv) {
            hw->conv_cap = 0;
            return 0;
        }
        hw->conv_cap = n;
    }
    int depth = hw->depth ? hw->depth : 32;
    int row_bytes = 0;
    const uint8_t *pixels = host_pixel_base(hw, depth, &row_bytes);
    if (!pixels) return 0;
    qd_decode_rows(depth, hw->ctab, pixels, row_bytes, hw->pw, hw->ph, hw->conv);
    if (wm_overlay_active()) {
        for (int y = 0; y < hw->ph; y++) {
            uint32_t *row = hw->conv + (size_t)y * (size_t)hw->pw;
            for (int x = 0; x < hw->pw; x++) {
                uint32_t rgb;
                if (wm_overlay_pixel(hw->content.left + x, hw->content.top + y, &rgb)) row[x] = rgb;
            }
        }
    }
    for (int i = 0; i < n; i++) hw->conv[i] |= 0xFF000000u;
    SDL_UpdateTexture(hw->texture, NULL, hw->conv, hw->pw * 4);
    RECT cr;
    GetClientRect(hw->hwnd, &cr);
    int dx = 0, dy = 0, dw = hw->pw * scale, dh = hw->ph * scale;
    if (!dest_rect(hw, cr, &dx, &dy, &dw, &dh)) return 0;
    int use_target = ensure_target(hw, cr.right, cr.bottom);
    if (use_target && SDL_SetRenderTarget(hw->renderer, hw->target) != 0) use_target = 0;
    if (hw->fullscreen) SDL_SetRenderDrawColor(hw->renderer, 0, 0, 0, 255);
    else SDL_SetRenderDrawColor(hw->renderer, 240, 240, 240, 255);
    SDL_RenderSetScale(hw->renderer, 1.0f, 1.0f);
    SDL_RenderSetViewport(hw->renderer, NULL);
    SDL_RenderSetClipRect(hw->renderer, NULL);
    SDL_RenderClear(hw->renderer);
    SDL_Rect dst = {dx, dy, dw, dh};
    SDL_RenderCopy(hw->renderer, hw->texture, NULL, &dst);
    if (!hw->fullscreen) {
        if (cr.right > dw) {
            SDL_Rect r = {dw, 0, cr.right - dw, cr.bottom};
            SDL_RenderFillRect(hw->renderer, &r);
        }
        if (cr.bottom > dh) {
            SDL_Rect r = {0, dh, dw < cr.right ? dw : cr.right, cr.bottom - dh};
            SDL_RenderFillRect(hw->renderer, &r);
        }
    }
    if (use_target) {
        if (SDL_SetRenderTarget(hw->renderer, NULL) != 0) return 0;
        SDL_RenderSetScale(hw->renderer, 1.0f, 1.0f);
        SDL_RenderSetViewport(hw->renderer, NULL);
        SDL_RenderSetClipRect(hw->renderer, NULL);
        SDL_RenderCopy(hw->renderer, hw->target, NULL, NULL);
    }
    return 1;
}

static void blit(HostWin *hw) {
    if (!draw_frame(hw)) return;
    SDL_RenderPresent(hw->renderer);
    hw->dirty = 0;
}

#else
static HBRUSH background_brush(const HostWin *hw) {
    return CreateSolidBrush(hw->fullscreen ? RGB(0, 0, 0) : RGB(240, 240, 240));
}

static void fill_client_background(const HostWin *hw, HDC dc, const RECT *r) {
    HBRUSH bg = background_brush(hw);
    FillRect(dc, r, bg);
    DeleteObject(bg);
}

static void fill_gutter(HDC dc, const RECT *cr, int l, int t, int r, int b, HBRUSH bg) {
    RECT area = {l, t, r, b}, out;
    if (area.right <= area.left || area.bottom <= area.top) return;
    if (IntersectRect(&out, &area, cr)) FillRect(dc, &out, bg);
}

/* Paint only the margins around the presented pixels. Filling the whole client first leaves the
 * unbuffered clear visible between FillRect and StretchDIBits, flashing the background colour. */
static void blit(HostWin *hw, HDC dc) {
    RECT cr;
    GetClientRect(hw->hwnd, &cr);
    int dx = 0, dy = 0, dw = 0, dh = 0;
    if (!hw->pixels || hw->pw <= 0 || hw->ph <= 0 || !dest_rect(hw, cr, &dx, &dy, &dw, &dh)) {
        fill_client_background(hw, dc, &cr);
        return;
    }
    int n = hw->pw * hw->ph;
    if (n > hw->conv_cap) {
        free(hw->conv);
        hw->conv = (uint32_t *)malloc(sizeof(uint32_t) * (size_t)n);
        if (!hw->conv) {
            hw->conv_cap = 0;
            fill_client_background(hw, dc, &cr);
            return;
        }
        hw->conv_cap = n;
    }
    int depth = hw->depth ? hw->depth : 32;
    int row_bytes = 0;
    const uint8_t *pixels = host_pixel_base(hw, depth, &row_bytes);
    if (!pixels) {
        fill_client_background(hw, dc, &cr);
        return;
    }
    qd_decode_rows(depth, hw->ctab, pixels, row_bytes, hw->pw, hw->ph, hw->conv);
    if (wm_overlay_active()) {
        for (int y = 0; y < hw->ph; y++) {
            uint32_t *row = hw->conv + (size_t)y * (size_t)hw->pw;
            for (int x = 0; x < hw->pw; x++) {
                uint32_t rgb;
                if (wm_overlay_pixel(hw->content.left + x, hw->content.top + y, &rgb)) row[x] = rgb;
            }
        }
    }
    int x0 = dx > cr.left ? dx : cr.left;
    int y0 = dy > cr.top ? dy : cr.top;
    int x1 = dx + dw < cr.right ? dx + dw : cr.right;
    int y1 = dy + dh < cr.bottom ? dy + dh : cr.bottom;
    if (x0 >= x1 || y0 >= y1) {
        fill_client_background(hw, dc, &cr);
    } else if (x0 > cr.left || x1 < cr.right || y0 > cr.top || y1 < cr.bottom) {
        HBRUSH bg = background_brush(hw);
        fill_gutter(dc, &cr, cr.left, cr.top, x0, cr.bottom, bg);
        fill_gutter(dc, &cr, x1, cr.top, cr.right, cr.bottom, bg);
        fill_gutter(dc, &cr, x0, cr.top, x1, y0, bg);
        fill_gutter(dc, &cr, x0, y1, x1, cr.bottom, bg);
        DeleteObject(bg);
    }
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = hw->pw;
    bi.bmiHeader.biHeight = -hw->ph;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    StretchDIBits(dc, dx, dy, dw, dh, 0, 0, hw->pw, hw->ph, hw->conv, &bi, DIB_RGB_COLORS, SRCCOPY);
    hw->dirty = 0;
}
#endif

static void paint_window(HostWin *hw, HDC dc) {
#if HOST_BACKEND_SDL
    (void)dc;
    blit(hw);
#else
    blit(hw, dc);
#endif
}

static void present_window(HostWin *hw) {
#if HOST_BACKEND_SDL
    blit(hw);
#else
    HDC dc = GetDC(hw->hwnd);
    blit(hw, dc);
    ReleaseDC(hw->hwnd, dc);
#endif
}

int plat_win_create(uint32_t macw, int proc, int go_away, const char *title) {
    if (plat_headless) return 0;
    int id = 0;
    for (int i = 0; i < MAXHOST && !id; i++)
        if (!hosts[i].hwnd) id = i + 1;
    if (!id) rt_fatal("too many native windows");
    HostWin *hw = &hosts[id - 1];
    memset(hw, 0, sizeof *hw);
    hw->macw = macw;
    hw->proc = proc;
    hw->go_away = go_away;
    hw->grow = proc == 0 || proc == 8;
    snprintf(hw->title, sizeof hw->title, "%s", title);
#if HOST_BACKEND_SDL
    Uint32 flags = SDL_WINDOW_HIDDEN;
    if (hw->grow) flags |= SDL_WINDOW_RESIZABLE;
    if (main_hwnd()) flags |= SDL_WINDOW_SKIP_TASKBAR;
    syncing++;
    hw->window = SDL_CreateWindow("", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, 100, 100, flags);
    syncing--;
    if (!hw->window) rt_fatal("cannot create an SDL window: %s", SDL_GetError());
    hw->renderer = create_renderer(hw->window);
    subclass_window(hw);
#else
    DWORD st, ex;
    host_style(hw, 0, &st, &ex);
    syncing++;
    hw->hwnd = CreateWindowExW(ex, CLASS_NAME, L"", st, CW_USEDEFAULT, CW_USEDEFAULT, 100, 100, main_hwnd(), NULL,
                               GetModuleHandleW(NULL), NULL);
    syncing--;
    if (!hw->hwnd) rt_fatal("cannot create a window");
#endif
    SetWindowLongPtrW(hw->hwnd, GWLP_USERDATA, id);
    if (main_hwnd()) SetWindowLongPtrW(hw->hwnd, GWLP_HWNDPARENT, (LONG_PTR)main_hwnd());
    restyle(hw);
    apply_title(hw);
    apply_icon(hw);
    return id;
}

void plat_win_destroy(int id) {
    HostWin *hw = host(id);
    if (!hw) return;
    if (id == main_id) plat_win_set_main(0);
    syncing++;
#if HOST_BACKEND_SDL
    unsubclass_window(hw);
    destroy_renderer(hw);
    SDL_DestroyWindow(hw->window);
#else
    DestroyWindow(hw->hwnd);
#endif
    syncing--;
    free(hw->conv);
    memset(hw, 0, sizeof *hw);
}

void plat_win_set_title(int id, const char *title) {
    HostWin *hw = host(id);
    if (!hw) return;
    snprintf(hw->title, sizeof hw->title, "%s", title);
    restyle(hw);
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
    hw->dirty = 1;
    place(hw);
    InvalidateRect(hw->hwnd, NULL, FALSE);
}

void plat_win_set_fullscreen(int id, int fullscreen) {
    HostWin *hw = host(id);
    if (!hw) return;
    fullscreen = fullscreen ? 1 : 0;
    if (hw->fullscreen == fullscreen) return;
    hw->fullscreen = fullscreen;
    restyle(hw);
    hw->dirty = 1;
    InvalidateRect(hw->hwnd, NULL, FALSE);
}

void plat_win_show(int id, int show, int activate) {
    HostWin *hw = host(id);
    if (!hw) return;
    syncing++;
    ShowWindow(hw->hwnd, show ? (activate ? SW_SHOW : SW_SHOWNOACTIVATE) : SW_HIDE);
    syncing--;
}

void plat_win_activate(int id) {
    HostWin *hw = host(id);
    if (!hw || !IsWindowVisible(hw->hwnd)) return;
    syncing++;
    SetWindowPos(hw->hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    if (IsWindowEnabled(hw->hwnd)) SetActiveWindow(hw->hwnd);
    syncing--;
}

void plat_win_enable(int id, int enable) {
    HostWin *hw = host(id);
    if (hw && !IsWindowEnabled(hw->hwnd) != !enable) EnableWindow(hw->hwnd, enable);
}

/* ---- menu bar ------------------------------------------------------------------------------- */
#define MAXPOP 16
static struct { HMENU h; uint32_t mac; } popups[MAXPOP];
static int npopups;

void plat_menu_changed(void) { menu_dirty = 1; }

static void escape_amp(const WCHAR *src, WCHAR *dst, int cap) {
    int o = 0;
    for (; *src && o < cap - 2; src++) {
        if (*src == L'&') dst[o++] = L'&';
        dst[o++] = *src;
    }
    dst[o] = 0;
}

/* Command ids carry the Mac menu id and item: (id << 8) | item. */
static void fill_popup_level(HMENU pm, uint32_t m, int depth) {
    while (GetMenuItemCount(pm) > 0) DeleteMenu(pm, 0, MF_BYPOSITION);
    int n = menu_count_items(m), id = menu_get_id(m) & 0xFF;
    for (int i = 1; i <= n && i < 256; i++) {
        MenuItemState st;
        menu_item_state(m, i, &st);
        if (st.separator) {
            AppendMenuW(pm, MF_SEPARATOR, 0, NULL);
            continue;
        }
        char t[256];
        WCHAR wt[256], label[600];
        menu_item_text(m, i, t, sizeof t);
        mac_to_wide(t, wt, 256);
        escape_amp(wt, label, 580);
        if (st.submenu && depth < 8) {
            HMENU sub = CreatePopupMenu();
            fill_popup_level(sub, st.submenu, depth + 1);
            AppendMenuW(pm, MF_POPUP | (st.enabled ? 0 : MF_GRAYED), (UINT_PTR)sub, label);
            continue;
        }
        if (st.key) {
            WCHAR k[] = L"\tCtrl+?";
            k[6] = (WCHAR)(st.key >= 'a' && st.key <= 'z' ? st.key - 32 : st.key);
            wcscat(label, k);
        }
        AppendMenuW(pm, MF_STRING | (st.enabled ? 0 : MF_GRAYED) | (st.checked ? MF_CHECKED : 0), (UINT_PTR)((id << 8) | i), label);
    }
}
/* DeleteMenu also destroys the submenus, which are filled again with their parent. */
static void fill_popup(HMENU pm, uint32_t m) { fill_popup_level(pm, m, 0); }

#define ID_UI_SCALE_2X 0xF001
#define ID_UI_SCALE_3X 0xF002
#define ID_UI_SCALE_4X 0xF003
#define ID_UI_SCALE_5X 0xF004

/* Runtime-owned Enhancements menu (shown before Help) for games that ask for it. */
static void append_enhancements(HMENU bar) {
    HMENU scale_menu = CreatePopupMenu();
    AppendMenuW(scale_menu, MF_STRING, ID_UI_SCALE_2X, L"&2x");
    AppendMenuW(scale_menu, MF_STRING, ID_UI_SCALE_3X, L"&3x");
    AppendMenuW(scale_menu, MF_STRING, ID_UI_SCALE_4X, L"&4x");
    AppendMenuW(scale_menu, MF_STRING, ID_UI_SCALE_5X, L"&5x");
    if (scale == 2) CheckMenuRadioItem(scale_menu, ID_UI_SCALE_2X, ID_UI_SCALE_5X, ID_UI_SCALE_2X, MF_BYCOMMAND);
    else if (scale == 3) CheckMenuRadioItem(scale_menu, ID_UI_SCALE_2X, ID_UI_SCALE_5X, ID_UI_SCALE_3X, MF_BYCOMMAND);
    else if (scale == 4) CheckMenuRadioItem(scale_menu, ID_UI_SCALE_2X, ID_UI_SCALE_5X, ID_UI_SCALE_4X, MF_BYCOMMAND);
    else if (scale == 5) CheckMenuRadioItem(scale_menu, ID_UI_SCALE_2X, ID_UI_SCALE_5X, ID_UI_SCALE_5X, MF_BYCOMMAND);
    HMENU enh = CreatePopupMenu();
    AppendMenuW(enh, MF_POPUP, (UINT_PTR)scale_menu, L"UI &Scale");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)enh, L"&Enhancements");
}

/* The Apple menu (titled with the Apple character) becomes Help, at the end as on Windows. */
static void rebuild_menubar(void) {
    menu_dirty = 0;
    HostWin *mw = host(main_id);
    if (!mw) return;
    /* The native menu bar stays attached in full-screen too: menu-driven games need it. */
    sync_close_box(mw);
    HMENU bar = CreateMenu();
    npopups = 0;
    int n = menu_bar_count();
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1 && rt_game.enhancements_menu) append_enhancements(bar);
        for (int i = 0; i < n && npopups < MAXPOP; i++) {
            uint32_t m = menu_bar_get(i);
            char t[256];
            menu_get_title(m, t, sizeof t);
            int apple = t[0] == 0x14;
            if (apple != pass) continue;
            if (!apple && !t[0] && menu_count_items(m) == 0) continue; /* invisible placeholder */
            HMENU pm = CreatePopupMenu();
            fill_popup(pm, m);
            popups[npopups].h = pm;
            popups[npopups++].mac = m;
            WCHAR wt[256], label[520] = L"&";
            if (apple) {
                wcscpy(label, L"&Help");
            } else {
                mac_to_wide(t, wt, 256);
                escape_amp(wt, label + 1, 510);
            }
            MenuItemState st;
            menu_item_state(m, 0, &st);
            AppendMenuW(bar, MF_POPUP | (st.enabled ? 0 : MF_GRAYED), (UINT_PTR)pm, label);
        }
    }
    HMENU old = GetMenu(mw->hwnd);
    syncing++;
    SetMenu(mw->hwnd, bar);
    syncing--;
    if (old) DestroyMenu(old);
    place(mw);
}

/* The UI scale chosen in the Enhancements menu is remembered in the data folder. */
static void host_settings_path(char *out, int n) { snprintf(out, n, "%s\\settings.ini", data_dir); }

static int load_saved_ui_scale(void) {
    char path[MAX_PATH];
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
    char path[MAX_PATH];
    host_settings_path(path, sizeof path);
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "ui_scale=%d\n", s);
    fclose(f);
}

/* Change the UI scale live: every native window keeps its Mac coordinates and is resized and
 * repositioned to the new pixel scale. */
void plat_set_ui_scale(int s) {
    if (s < 2 || s > 5) return;
    int changed = s != scale;
    scale = s;
    save_ui_scale(s);
    menu_dirty = 1;
    if (plat_headless || !changed) return;
    syncing++;
    for (int i = 0; i < MAXHOST; i++) {
        HostWin *hw = &hosts[i];
        if (!hw->hwnd) continue;
        place(hw);
        InvalidateRect(hw->hwnd, NULL, FALSE);
    }
    syncing--;
}

/* Handle a native menu command: the shell's own items first, then the Mac game's menus. */
static int run_menu_command(UINT id) {
    if (id == ID_UI_SCALE_2X) { plat_set_ui_scale(2); return 1; }
    if (id == ID_UI_SCALE_3X) { plat_set_ui_scale(3); return 1; }
    if (id == ID_UI_SCALE_4X) { plat_set_ui_scale(4); return 1; }
    if (id == ID_UI_SCALE_5X) { plat_set_ui_scale(5); return 1; }
    if (id >= 0x100) {
        plat_post_mouse_down((Point){0, 0}, 0, inMenuBar, ((uint32_t)(id >> 8) << 16) | (uint32_t)(id & 0xFF));
        return 1;
    }
    return 0;
}

/* An enabled item of the named menu (by its Mac text), as a menu choice result, or 0. */
static uint32_t named_menu_choice(const char *menu_title, const char *item) {
    for (int i = 0; i < menu_bar_count(); i++) {
        uint32_t m = menu_bar_get(i);
        char t[256];
        menu_get_title(m, t, sizeof t);
        if (_stricmp(t, menu_title)) continue;
        for (int k = 1; k <= menu_count_items(m); k++) {
            char it[256];
            MenuItemState st;
            menu_item_text(m, k, it, sizeof it);
            menu_item_state(m, k, &st);
            if (!st.separator && st.enabled && !_stricmp(it, item))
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

void plat_win_set_main(int id) {
    if (id == main_id || plat_headless) return;
    int old = main_id;
    main_id = id;
    screen_x = work_area.left;
    screen_y = work_area.top;
    HostWin *ow = host(old), *mw = host(id);
    if (ow) {
        HMENU m = GetMenu(ow->hwnd);
        syncing++;
        SetMenu(ow->hwnd, NULL);
        syncing--;
        if (m) DestroyMenu(m);
        npopups = 0;
    }
    for (int i = 0; i < MAXHOST; i++)
        if (hosts[i].hwnd && i + 1 != id) SetWindowLongPtrW(hosts[i].hwnd, GWLP_HWNDPARENT, (LONG_PTR)(mw ? mw->hwnd : NULL));
    if (mw) SetWindowLongPtrW(mw->hwnd, GWLP_HWNDPARENT, 0);
    if (ow) restyle(ow);
    if (mw) {
        restyle(mw);
        rebuild_menubar();
    }
}

/* Mac global coordinates to desktop screen pixels: mapped from the Mac screen origin when no
 * sized host window is available, or from the window's client area (scaled 1:1 when windowed, or
 * through the fitted full-screen view). */
static void host_mac_to_screen(const HostWin *hw, int h, int v, int *x, int *y) {
    if (!hw || hw->pw <= 0 || hw->ph <= 0) {
        *x = screen_x + h * scale;
        *y = screen_y + v * scale;
        return;
    }
    int cx, cy, mapped = 0;
    if (hw->fullscreen) {
        RECT cr;
        int dx = 0, dy = 0, dw = 0, dh = 0;
        GetClientRect(hw->hwnd, &cr);
        if (dest_rect(hw, cr, &dx, &dy, &dw, &dh) && dw > 0 && dh > 0) {
            double sx = (double)dw / hw->pw, sy = (double)dh / hw->ph;
            cx = dx + (int)((h - hw->content.left) * sx + 0.5);
            cy = dy + (int)((v - hw->content.top) * sy + 0.5);
            mapped = 1;
        }
    }
    if (!mapped) {
        cx = (h - hw->content.left) * scale;
        cy = (v - hw->content.top) * scale;
    }
    POINT p = {cx, cy};
    ClientToScreen(hw->hwnd, &p);
    *x = p.x;
    *y = p.y;
}

/* A drop-down list below the control (above it near the bottom of the desktop), never covering
 * it, with the current item ticked. Released where it was pressed, it stays open for a click. */
int plat_popup_menu(uint32_t m, Rect control, int cur) {
    if (plat_headless) return -1;
    HMENU pm = CreatePopupMenu();
    fill_popup(pm, m);
    if (cur > 0) CheckMenuItem(pm, (UINT)(cur - 1), MF_BYPOSITION | MF_CHECKED);
    HWND owner = GetActiveWindow();
    if (!owner) owner = main_hwnd();
    HostWin *oh = host_of(owner);
    if (!oh) oh = host(main_id);
    int x1, y1, x2, y2;
    host_mac_to_screen(oh, control.left, control.top, &x1, &y1);
    host_mac_to_screen(oh, control.right, control.bottom, &x2, &y2);
    ReleaseCapture();
    TPMPARAMS tp = {sizeof tp, {x1, y1, x2, y2}};
    int cmd = (int)TrackPopupMenuEx(pm, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_VERTICAL |
                                            TPM_LEFTBUTTON,
                                    tp.rcExclude.left, tp.rcExclude.bottom, owner, &tp);
    DestroyMenu(pm);
    button = GetAsyncKeyState(VK_LBUTTON) < 0;
    return cmd ? (cmd & 0xFF) : 0;
}

/* ---- changes the user makes to native windows ---------------------------------------------- */
static void post_part(HostWin *hw, int part, uint32_t result) {
    plat_post_mouse_down((Point){hw->content.top, hw->content.left}, hw->macw, part, result);
}

static void host_moved(HostWin *hw) {
    if (hw->fullscreen) return;
    POINT o = {0, 0};
    ClientToScreen(hw->hwnd, &o);
    if (host_id(hw) == main_id) {
        /* Dragging the main window moves the Mac screen origin and its secondary windows with it. */
        int nsx = o.x - hw->content.left * scale;
        int nsy = o.y - hw->content.top * scale;
        if (nsx == screen_x && nsy == screen_y) return;
        screen_x = nsx;
        screen_y = nsy;
        reposition_after_origin_change(hw);
        return;
    }
    int h = floor_div(o.x - screen_x, scale), v = floor_div(o.y - screen_y, scale);
    if (h == hw->content.left && v == hw->content.top) return;
    hw->content = rect_offset(hw->content, h - hw->content.left, v - hw->content.top);
    wm_host_moved(hw->macw, h, v);
}

/* The game resizes its windows itself (GrowWindow then SizeWindow), so a native resize is handed
 * over as a click in the grow box. */
static void host_resized(HostWin *hw) {
    if (hw->fullscreen) return;
    RECT cr;
    GetClientRect(hw->hwnd, &cr);
    int w = cr.right / scale, h = cr.bottom / scale;
    if (w < 1 || h < 1) return;
    if (grow_tracking) {
        grow_w = w;
        grow_h = h;
        return;
    }
    if (w != hw->pw || h != hw->ph) post_part(hw, inGrow, ((uint32_t)h << 16) | (uint32_t)w);
}

int plat_win_track_grow(int id, int *width, int *height) {
    HostWin *hw = host(id);
    if (!hw) return 0;
    grow_tracking = 1;
    grow_w = grow_h = 0;
    ReleaseCapture();
    POINT p;
    GetCursorPos(&p);
    SendMessageW(hw->hwnd, WM_NCLBUTTONDOWN, HTBOTTOMRIGHT, MAKELPARAM(p.x, p.y));
    grow_tracking = 0;
    button = GetAsyncKeyState(VK_LBUTTON) < 0;
    if (!grow_w) return 0;
    *width = grow_w;
    *height = grow_h;
    return 1;
}

static void set_mouse(const HostWin *hw, LPARAM lp) {
    if (hw->fullscreen) {
        RECT cr;
        GetClientRect(hw->hwnd, &cr);
        int dx = 0, dy = 0, dw = 0, dh = 0;
        int mx = GET_X_LPARAM(lp), my = GET_Y_LPARAM(lp);
        if (dest_rect(hw, cr, &dx, &dy, &dw, &dh) && dw > 0 && dh > 0) {
            int x = (mx - dx) * hw->pw / dw, y = (my - dy) * hw->ph / dh;
            if (x < 0) x = 0;
            if (x >= hw->pw) x = hw->pw - 1;
            if (y < 0) y = 0;
            if (y >= hw->ph) y = hw->ph - 1;
            mouse.h = (int16_t)(hw->content.left + x);
            mouse.v = (int16_t)(hw->content.top + y);
            return;
        }
    }
    mouse.h = (int16_t)(hw->content.left + floor_div(GET_X_LPARAM(lp), scale));
    mouse.v = (int16_t)(hw->content.top + floor_div(GET_Y_LPARAM(lp), scale));
}

static int pending_vk_code = -1;

static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    HostWin *hw = host_of(h);
    switch (msg) {
    case WM_CLOSE:
        if (hw && hw->go_away) {
            post_part(hw, inGoAway, 0);
        } else if (hw && (int)(hw - hosts) + 1 == main_id) {
            /* No Mac close box to click: close the main window the game's own way, Close in
             * its Game or File menu while a document is open, otherwise Quit. */
            uint32_t choice = game_menu_choice("Close");
            if (!choice) choice = game_menu_choice("Quit");
            if (choice) plat_post_mouse_down((Point){0, 0}, 0, inMenuBar, choice);
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(h, &ps);
        if (hw) paint_window(hw, ps.hdc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ACTIVATE:
        if (hw && !syncing && LOWORD(wp) != WA_INACTIVE) wm_host_activated(hw->macw);
        break;
    case WM_MOVE:
        if (hw && !syncing && !IsIconic(h)) host_moved(hw);
        break;
    case WM_ENTERSIZEMOVE:
        if (hw) hw->in_sizemove = 1;
        break;
    case WM_EXITSIZEMOVE:
        if (hw) {
            hw->in_sizemove = 0;
            if (hw->size_pending) {
                hw->size_pending = 0;
                host_resized(hw);
            }
        }
        break;
    case WM_SIZE:
        if (hw && !syncing && wp != SIZE_MINIMIZED) {
            if (hw->in_sizemove) hw->size_pending = 1;
            else host_resized(hw);
        }
        break;
    case WM_COMMAND:
        if (HIWORD(wp) == 0 && lp == 0 && run_menu_command(LOWORD(wp))) return 0;
        break;
    case WM_INITMENUPOPUP:
        for (int i = 0; i < npopups; i++)
            if (popups[i].h == (HMENU)wp) fill_popup(popups[i].h, popups[i].mac);
        return 0;
    case WM_MOUSEMOVE:
        if (hw) set_mouse(hw, lp);
        return 0;
    case WM_LBUTTONDOWN:
        if (!hw) return 0;
        set_mouse(hw, lp);
        button = 1;
        SetCapture(h);
        push_full(evMouseDown, 0, plat_modifiers() & ~modBtnState, mouse, hw->macw, 0, 0);
        return 0;
    case WM_LBUTTONUP:
        if (hw) set_mouse(hw, lp);
        button = 0;
        ReleaseCapture();
        push_event(evMouseUp, 0, plat_modifiers());
        return 0;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        int vk = (int)wp;
        int mk = mac_keycode(vk);
        set_key(mk, 1);
        int repeat = (lp & (1 << 30)) != 0;
        uint16_t mods = plat_modifiers();
        int sc = special_char(vk);
        if (sc >= 0) {
            post_key(repeat, (uint32_t)((mk & 0xFF) << 8) | (uint32_t)sc, mods);
        } else if ((mods & modCmdKey) && ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9') || vk == VK_OEM_PERIOD)) {
            int ch = vk == VK_OEM_PERIOD ? '.' : (vk >= 'A' && vk <= 'Z' ? vk + 32 : vk);
            post_key(repeat, (uint32_t)((mk & 0xFF) << 8) | (uint32_t)ch, mods);
        } else {
            pending_vk_code = mk;
        }
        if (msg == WM_SYSKEYDOWN) break; /* Alt and F10 open the menu bar, Alt+F4 closes */
        return 0;
    }
    case WM_KEYUP:
    case WM_SYSKEYUP: {
        int mk = mac_keycode((int)wp);
        set_key(mk, 0);
        post_key_up((uint32_t)(((mk < 0 ? 0 : mk) & 0xFF) << 8), plat_modifiers());
        if (msg == WM_SYSKEYUP) break;
        return 0;
    }
    case WM_CHAR: {
        int ch = wide_to_mac((WCHAR)wp);
        uint16_t mods = plat_modifiers();
        if ((mods & modCmdKey) && ch < 0x20 && ch != 0x0D && ch != 0x08 && ch != 0x09 && ch != 0x1B) return 0;
        if (ch == 0x0D && pending_vk_code < 0) pending_vk_code = 0x24;
        int repeat = (lp & (1 << 30)) != 0;
        post_key(repeat, (uint32_t)(((pending_vk_code < 0 ? 0 : pending_vk_code) & 0xFF) << 8) | (uint32_t)ch, mods);
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(LoadCursor(NULL, IDC_ARROW));
            return TRUE;
        }
        break;
    }
    #if HOST_BACKEND_SDL
    return CallWindowProcW(hw && hw->old_proc ? hw->old_proc : DefWindowProcW, h, msg, wp, lp);
#else
    return DefWindowProcW(h, msg, wp, lp);
#endif
}

/* The Mac screen covers the work area, at least 640x480. */
static void choose_screen_size(void) {
    if (!plat_headless) {
        RECT wa;
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        work_area = wa;
        screen_x = wa.left;
        screen_y = wa.top;
        if (!screen_fixed) {
            screen_w = (wa.right - wa.left) / scale;
            screen_h = (wa.bottom - wa.top) / scale;
        }
    }
    int least_w = screen_fixed ? 512 : 640, least_h = screen_fixed ? 342 : 480;
    if (screen_w < least_w) screen_w = least_w;
    if (screen_h < least_h) screen_h = least_h;
    if (screen_w > 4095) screen_w = 4095;
    if (screen_h > 4095) screen_h = 4095;
}

/* A GUI program has no console; started from one, its traces and test output still go there. */
void plat_attach_console(void) {
    HANDLE e = GetStdHandle(STD_ERROR_HANDLE);
    if ((e && e != INVALID_HANDLE_VALUE) || !AttachConsole(ATTACH_PARENT_PROCESS)) return;
    freopen("CONOUT$", "w", stderr);
    HANDLE o = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!o || o == INVALID_HANDLE_VALUE) freopen("CONOUT$", "w", stdout);
}

void plat_init(bool headless, int sc) {
    plat_headless = headless;
    scale = sc >= 1 ? sc : 2;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    /* TickCount counts 60 Hz ticks since boot on the Mac; the game seeds its RNG from it.
     * Windowed runs start from system uptime so separate launches get different seeds;
     * headless runs keep virtual time zero-based for repeatable scripted tests. */
    boot_ms = headless ? 0.0 : (double)GetTickCount64();
    if (!data_dir[0]) {
        GetModuleFileNameA(NULL, data_dir, MAX_PATH);
        char *slash = strrchr(data_dir, '\\');
        if (slash) *slash = 0;
        strncat(data_dir, "\\", MAX_PATH - strlen(data_dir) - 1);
        strncat(data_dir, rt_game.data_dir, MAX_PATH - strlen(data_dir) - 1);
    }
    CreateDirectoryA(data_dir, NULL);
    if (sc < 1) {
        int saved = load_saved_ui_scale();
        if (saved) scale = saved;
    }
    if (!headless) SetProcessDPIAware();
    choose_screen_size();
    mouse.h = (int16_t)(SCREEN_W / 2);
    mouse.v = (int16_t)(SCREEN_H / 2);
    if (headless) return;
    create_app_icons();
#if HOST_BACKEND_SDL
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    if (!SDL_WasInit(SDL_INIT_VIDEO) && SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0)
        rt_fatal("SDL_Init failed: %s", SDL_GetError());
#else
    WNDCLASSW wc;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = CLASS_NAME;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = app_icon_big ? app_icon_big : LoadIcon(wc.hInstance, MAKEINTRESOURCE(1));
    RegisterClassW(&wc);
#endif
}

void plat_shutdown(void) {
    for (int i = 0; i < MAXHOST; i++)
        if (hosts[i].hwnd) plat_win_destroy(i + 1);
    main_id = 0;
    if (app_icon_small && app_icon_small != app_icon_big) DestroyIcon(app_icon_small);
    if (app_icon_big) DestroyIcon(app_icon_big);
    app_icon_small = app_icon_big = NULL;
#if HOST_BACKEND_SDL
    if (SDL_WasInit(SDL_INIT_VIDEO)) SDL_Quit();
#endif
}

/* Look for drawing done straight into screen memory, at most once a frame. */
static void note_screen_writes(void) {
    static DWORD last;
    DWORD now = GetTickCount();
    if (now - last < 15) return;
    last = now;
    if (!wm_screen_written()) return;
    for (int i = 0; i < MAXHOST; i++)
        if (hosts[i].hwnd && hosts[i].fullscreen) hosts[i].dirty = 1;
}

void plat_present(void) {
    if (plat_headless) return;
    note_screen_writes();
    int presented = 0;
    for (int i = 0; i < MAXHOST; i++) {
        HostWin *hw = &hosts[i];
        if (!hw->hwnd || !hw->dirty || !IsWindowVisible(hw->hwnd) || IsIconic(hw->hwnd)) continue;
        present_window(hw);
        presented = 1;
    }
    if (presented) last_present_ms = GetTickCount();
}

void plat_present_fullscreen(uint32_t pixels, int width, int height, int depth, uint32_t ctab) {
    if (plat_headless) return;
    for (int i = 0; i < MAXHOST; i++) {
        HostWin *hw = &hosts[i];
        if (!hw->hwnd || !hw->fullscreen) continue;
        hw->pixels = pixels;
        hw->pw = width;
        hw->ph = height;
        hw->depth = depth;
        hw->ctab = ctab;
        hw->dirty = 1;
    }
    plat_present();
}

void plat_win_dirty(int id) {
    HostWin *hw = host(id);
    if (hw) hw->dirty = 1;
}

int plat_win_read_pixel(int id, int x, int y, uint32_t *rgb) {
#if HOST_BACKEND_SDL
    HostWin *hw = host(id);
    if (!hw || !hw->renderer || !hw->target || !rgb || x < 0 || y < 0) return 0;
    RECT cr;
    GetClientRect(hw->hwnd, &cr);
    if (cr.right != hw->targetw || cr.bottom != hw->targeth || x >= hw->targetw || y >= hw->targeth) return 0;
    if (SDL_SetRenderTarget(hw->renderer, hw->target) != 0) return 0;
    /* SDL 2.0.20's Direct3D 11 renderer binds a newly selected target only while flushing a draw. */
    SDL_RenderDrawPoint(hw->renderer, -1, -1);
    uint32_t px = 0;
    SDL_Rect r = {x, y, 1, 1};
    int read = SDL_RenderReadPixels(hw->renderer, &r, SDL_PIXELFORMAT_ARGB8888, &px, 4);
    SDL_SetRenderTarget(hw->renderer, NULL);
    if (read != 0) return 0;
    *rgb = px & 0xFFFFFFu;
    return 1;
#else
    (void)id; (void)x; (void)y; (void)rgb;
    return 0;
#endif
}

void plat_maybe_present(void) {
    if (!plat_headless && GetTickCount() - last_present_ms >= 15) plat_present();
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
    if (menu_dirty) rebuild_menubar();
    plat_maybe_present();
    if (wait_ms > 0 && qhead == qtail) MsgWaitForMultipleObjects(0, NULL, FALSE, (DWORD)wait_ms, QS_ALLINPUT);
    MSG m;
    while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
        if (m.message == WM_QUIT) ExitProcess(0);
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
#if HOST_BACKEND_SDL
    SDL_PumpEvents();
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_WINDOWEVENT && (ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || ev.window.event == SDL_WINDOWEVENT_RESIZED)) {
            SDL_Window *w = SDL_GetWindowFromID(ev.window.windowID);
            for (int i = 0; w && i < MAXHOST; i++)
                if (hosts[i].window == w) hosts[i].dirty = 1;
        }
    }
#endif
    script_tick();
}

void plat_beep(void) {
    if (!plat_headless) MessageBeep(MB_OK);
}

int plat_alert(int type, const char *title, const char *text,
               const char *const *buttons, int nbuttons, int default_button) {
    (void)buttons;
    if (nbuttons < 1) nbuttons = 1;
    if (default_button < 1 || default_button > nbuttons) default_button = 1;
    if (plat_headless) return default_button;
    UINT flags = MB_SETFOREGROUND | MB_TASKMODAL;
    if (nbuttons <= 1) flags |= MB_OK;
    else if (nbuttons == 2) flags |= MB_OKCANCEL;
    else flags |= MB_YESNOCANCEL;
    if (default_button == 2) flags |= MB_DEFBUTTON2;
    else if (default_button == 3) flags |= MB_DEFBUTTON3;
    if (type == 0) flags |= MB_ICONSTOP;
    else if (type == 1) flags |= MB_ICONINFORMATION;
    else if (type == 2) flags |= MB_ICONWARNING;
    HWND owner = GetActiveWindow();
    if (!owner) owner = main_hwnd();
    int r = MessageBoxA(owner, text && *text ? text : "", title && *title ? title : "", flags);
    if (nbuttons <= 1) return 1;
    if (nbuttons == 2) return r == IDCANCEL ? 2 : 1;
    if (r == IDYES) return 1;
    if (r == IDNO) return 2;
    if (r == IDCANCEL) return 3;
    return default_button;
}

static char **script_lines;

/* The answer when nobody can be asked: the suggested or default name in the data folder. As in
 * the dialog, only a file that exists can be opened; otherwise it counts as cancelled. */
static int scripted_file(int save, const char *defname, char *out, int outlen) {
    snprintf(out, outlen, "%s\\%s", data_dir, defname && *defname ? defname : rt_game.default_save);
    PlatFsInfo info;
    return save || plat_fs_stat(out, &info) == noErr;
}

int plat_file_dialog(int save, const char *prompt, const char *defname, char *out, int outlen) {
    if (plat_headless || script_lines) {
        return scripted_file(save, defname, out, outlen);
    }
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof ofn);
    char buf[MAX_PATH];
    snprintf(buf, sizeof buf, "%s", defname ? defname : "");
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = GetActiveWindow() ? GetActiveWindow() : main_hwnd();
    ofn.lpstrFilter = "All files\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = sizeof buf;
    ofn.lpstrInitialDir = data_dir;
    ofn.lpstrTitle = prompt && *prompt ? prompt : NULL;
    ofn.Flags = OFN_NOCHANGEDIR | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    BOOL ok = save ? GetSaveFileNameA(&ofn) : GetOpenFileNameA(&ofn);
    button = GetAsyncKeyState(VK_LBUTTON) < 0;
    if (!ok) return 0;
    snprintf(out, outlen, "%s", buf);
    return 1;
}

/* ---- input scripts -------------------------------------------------------------------------- */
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
    script_lines[script_n++] = _strdup(line);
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
        if (!hw->hwnd) continue;
        WCHAR wt[256];
        char title[512], owner[512] = "", menu[1024] = "";
        GetWindowTextW(hw->hwnd, wt, 256);
        wide_to_utf8(wt, title, sizeof title);
        HWND o = GetWindow(hw->hwnd, GW_OWNER);
        if (o) {
            GetWindowTextW(o, wt, 256);
            wide_to_utf8(wt, owner, sizeof owner);
        }
        HMENU m = GetMenu(hw->hwnd);
        for (int k = 0; m && k < GetMenuItemCount(m); k++) {
            char item[256];
            GetMenuStringW(m, (UINT)k, wt, 256, MF_BYPOSITION);
            wide_to_utf8(wt, item, sizeof item);
            if (k) strncat(menu, ",", sizeof menu - strlen(menu) - 1);
            strncat(menu, item, sizeof menu - strlen(menu) - 1);
        }
        char menuids[1024] = "";
        for (int k = 0; m && k < GetMenuItemCount(m); k++) {
            HMENU sub = GetSubMenu(m, k);
            if (k) strncat(menuids, ";", sizeof menuids - strlen(menuids) - 1);
            for (int j = 0; sub && j < GetMenuItemCount(sub); j++) {
                char id[16];
                snprintf(id, sizeof id, "%s%u", j ? "," : "", GetMenuItemID(sub, j));
                strncat(menuids, id, sizeof menuids - strlen(menuids) - 1);
            }
        }
        const char *close_state = "absent";
        HMENU sys = GetSystemMenu(hw->hwnd, FALSE);
        if (sys) {
            UINT stt = GetMenuState(sys, SC_CLOSE, MF_BYCOMMAND);
            if (stt != (UINT)-1) close_state = (stt & MF_GRAYED) ? "greyed" : "enabled";
        }
        DWORD st = (DWORD)GetWindowLongW(hw->hwnd, GWL_STYLE), ex = (DWORD)GetWindowLongW(hw->hwnd, GWL_EXSTYLE);
        RECT cr, wr;
        POINT cp = {0, 0};
        GetClientRect(hw->hwnd, &cr);
        GetWindowRect(hw->hwnd, &wr);
        ClientToScreen(hw->hwnd, &cp);
        int bar_top = 0, bar_bottom = 0;
        MENUBARINFO mbi;
        memset(&mbi, 0, sizeof mbi);
        mbi.cbSize = sizeof mbi;
        if (GetMenuBarInfo(hw->hwnd, OBJID_MENU, 0, &mbi)) {
            bar_top = mbi.rcBar.top;
            bar_bottom = mbi.rcBar.bottom;
        }
#if HOST_BACKEND_SDL
        fprintf(f, "backend=sdl2|title=%s|visible=%d|enabled=%d|owner=%s|menu=%s|caption=%d|sizable=%d|toolwindow=%d|client=%ldx%ld|mac=%dx%d|rect=%ld,%ld,%ld,%ld|clientpos=%ld,%ld|bar=%d,%d|work=%ld,%ld,%ld,%ld|",
                title, IsWindowVisible(hw->hwnd) ? 1 : 0, IsWindowEnabled(hw->hwnd) ? 1 : 0, owner, menu,
                (st & WS_CAPTION) == WS_CAPTION, (st & WS_THICKFRAME) != 0, (ex & WS_EX_TOOLWINDOW) != 0, cr.right, cr.bottom,
                hw->pw, hw->ph, wr.left, wr.top, wr.right, wr.bottom, cp.x, cp.y, bar_top, bar_bottom, work_area.left, work_area.top, work_area.right, work_area.bottom);
#else
        fprintf(f, "backend=win32|title=%s|visible=%d|enabled=%d|owner=%s|menu=%s|caption=%d|sizable=%d|toolwindow=%d|client=%ldx%ld|mac=%dx%d|rect=%ld,%ld,%ld,%ld|clientpos=%ld,%ld|bar=%d,%d|work=%ld,%ld,%ld,%ld|",
                title, IsWindowVisible(hw->hwnd) ? 1 : 0, IsWindowEnabled(hw->hwnd) ? 1 : 0, owner, menu,
                (st & WS_CAPTION) == WS_CAPTION, (st & WS_THICKFRAME) != 0, (ex & WS_EX_TOOLWINDOW) != 0, cr.right, cr.bottom,
                hw->pw, hw->ph, wr.left, wr.top, wr.right, wr.bottom, cp.x, cp.y, bar_top, bar_bottom, work_area.left, work_area.top, work_area.right, work_area.bottom);
#endif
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
        if (!_stricmp(name, named[i].name)) { *keycode = named[i].key; *charcode = named[i].ch; return 1; }
    if (strlen(name) == 1) {
        static const struct { int ch, key; } keys[] = {
            {'a',0x00},{'s',0x01},{'d',0x02},{'f',0x03},{'h',0x04},{'g',0x05},{'z',0x06},
            {'x',0x07},{'c',0x08},{'v',0x09},{'b',0x0B},{'q',0x0C},{'w',0x0D},{'e',0x0E},
            {'r',0x0F},{'y',0x10},{'t',0x11},{'1',0x12},{'2',0x13},{'3',0x14},{'4',0x15},
            {'6',0x16},{'5',0x17},{'=',0x18},{'9',0x19},{'7',0x1A},{'-',0x1B},{'8',0x1C},
            {'0',0x1D},{']',0x1E},{'o',0x1F},{'u',0x20},{'[',0x21},{'i',0x22},{'p',0x23},
            {'l',0x25},{'j',0x26},{'\'',0x27},{'k',0x28},{';',0x29},{'\\',0x2A},{',',0x2B},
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

/* A key press or release as the keyboard would deliver it: the key map changes too. */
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
            if (!run_menu_command((UINT)x)) rt_fatal("unknown native menu command: %s", l);
        } else if (!strcmp(l, "wmclose")) {
            if (!plat_headless && main_hwnd()) SendMessageW(main_hwnd(), WM_CLOSE, 0, 0);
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

/* The Mac screen as a Mac would show it: windows in their stacking order over the desktop. */
void plat_screenshot(const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    int w = SCREEN_W, h = SCREEN_H, row = w * 3, pad = (4 - row % 4) % 4;
    uint32_t size = 54 + (row + pad) * h;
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

/* Clipboard text: Mac line ends (CR) <-> Windows CRLF; bytes are passed through. */
void plat_clipboard_set(const char *mac_text, int n) {
    if (plat_headless || !OpenClipboard(NULL)) return;
    EmptyClipboard();
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)n * 2 + 1);
    if (g) {
        char *p = (char *)GlobalLock(g);
        int o = 0;
        for (int i = 0; i < n; i++) {
            if (mac_text[i] == '\r') p[o++] = '\r', p[o++] = '\n';
            else p[o++] = mac_text[i];
        }
        p[o] = 0;
        GlobalUnlock(g);
        SetClipboardData(CF_TEXT, g);
    }
    CloseClipboard();
}

int plat_clipboard_get(char **mac_text) {
    *mac_text = NULL;
    if (plat_headless || !OpenClipboard(NULL)) return 0;
    int n = 0;
    HANDLE g = GetClipboardData(CF_TEXT);
    if (g) {
        const char *p = (const char *)GlobalLock(g);
        if (p) {
            size_t len = strlen(p);
            *mac_text = (char *)malloc(len + 1);
            for (size_t i = 0; i < len; i++)
                if (p[i] != '\n') (*mac_text)[n++] = p[i] == '\r' ? '\r' : p[i];
            GlobalUnlock(g);
        }
    }
    CloseClipboard();
    return n;
}
