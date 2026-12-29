#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#ifdef _WIN32
#include <windows.h>
#else
#define SDL_MAIN_HANDLED 1
#include <SDL.h>
#include <SDL_syswm.h>
#undef SDL_ShowWindow
#undef SDL_RaiseWindow
#endif
#include "wm.h"

static int failures;
#define CHECK(cond) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)
#define CHECK_EQ(a, b) do { \
    long long _a = (long long)(a), _b = (long long)(b); \
    if (_a != _b) { fprintf(stderr, "FAIL %s:%d: %s = %lld, expected %lld\n", __FILE__, __LINE__, #a, _a, _b); failures++; } \
} while (0)

const FuncEntry rt_functions[] = {{0, NULL}};
const int rt_function_count = 0;
const ImageBlob rt_blobs[] = {{0, 0, NULL}};
const int rt_blob_count = 0;
const MdefEntry rt_mdefs[] = {{0, 0}};
const int rt_mdef_count = 0;
const DefEntry rt_defs[] = {{0, 0, 0}};
const int rt_def_count = 0;
const uint32_t rt_entry_point = 0;

#define EMPTY_RSRC_FORK_BYTES \
    0,0,0,16, 0,0,0,16, 0,0,0,0, 0,0,0,30, \
    0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, \
    0,0,0,0, 0,0,0,0, \
    0,28, 0,30, 0xFF, 0xFF
const uint8_t rt_rsrc_fork[] = {EMPTY_RSRC_FORK_BYTES};
const uint8_t rt_rsrc_fork_end[] = {0};

#if RT_CPU_PPC
const uint32_t rt_toc_base = 0;
const char *const rt_import_names[] = {NULL};
const int rt_import_count = 0;
const CodeFragment rt_fragment = {0};
#else
const CodeModule rt_modules[] = {{0}};
const int rt_module_count = 0;
const uint32_t rt_jump_table_offset = 0, rt_jump_table_size = 0;
const uint32_t rt_below_a5 = 0x20000, rt_above_a5 = 0x20000;
#endif

const RtGame rt_game = {
    .name = "window order test",
    .data_dir = ".",
    .default_save = "save.dat",
    .default_scale = 1,
    .modern_controls = 0,
    .enhancements_menu = 0,
    .screen_depth = 8,
    .init = NULL,
};

static uint32_t call_trap(uint32_t op, char ret, const char *sig, ...) {
    uint32_t save = cpu.a[7];
    va_list ap;
    va_start(ap, sig);
    if (ret == 'L' || ret == 'V') PUSH32(0);
    else PUSH16(0);
    for (int i = 0; sig[i]; i++) {
        uint32_t v = va_arg(ap, uint32_t);
        if (sig[i] == 'L') PUSH32(v);
        else if (sig[i] == 'B') PUSH16(v ? 0x0100u : 0u);
        else PUSH16(v & 0xFFFFu);
    }
    va_end(ap);
    TRAP(op);
    uint32_t r = 0;
    if (ret == 'L') r = POP32();
    else if (ret == 'W') r = POP16();
    else if (ret == 'B') r = ((POP16() >> 8) & 1) ? 1u : 0u;
    cpu.a[7] = save;
    return r;
}

enum { plainDBox = 2, dBoxProc = 1, titleWidth = 640, gameWidth = 620, messageWidth = 300, MAXSTACK = 16 };
#define IN_FRONT 0xFFFFFFFFu
#define AT_THE_BACK 0u

typedef struct { int widths[MAXSTACK], count; } Stack;

#ifdef _WIN32
static int client_width(HWND hwnd) {
    RECT r;
    GetClientRect(hwnd, &r);
    return (int)r.right;
}

static BOOL CALLBACK add_to_stack(HWND hwnd, LPARAM lp) {
    Stack *s = (Stack *)lp;
    if (IsWindowVisible(hwnd) && s->count < MAXSTACK) s->widths[s->count++] = client_width(hwnd);
    return TRUE;
}

static Stack native_stack(void) {
    Stack s = {{0}, 0};
    EnumThreadWindows(GetCurrentThreadId(), add_to_stack, (LPARAM)&s);
    return s;
}

typedef struct { int width; HWND hwnd; } WidthSearch;

static BOOL CALLBACK match_width(HWND hwnd, LPARAM lp) {
    WidthSearch *search = (WidthSearch *)lp;
    if (IsWindowVisible(hwnd) && client_width(hwnd) == search->width) search->hwnd = hwnd;
    return !search->hwnd;
}

static HWND window_of_width(int width) {
    WidthSearch search = {width, NULL};
    EnumThreadWindows(GetCurrentThreadId(), match_width, (LPARAM)&search);
    return search.hwnd;
}

static int owned_by(int width, int owner_width) {
    HWND owner = GetWindow(window_of_width(width), GW_OWNER);
    return owner && owner == window_of_width(owner_width);
}

static void settle(void) { for (int i = 0; i < 4; i++) plat_pump(0); }
#else
static SDL_Window *shown[MAXSTACK];
static int nshown, raises;

static void put_on_top(SDL_Window *w) {
    int at = 0;
    while (at < nshown && shown[at] != w) at++;
    if (at == nshown) {
        if (nshown == MAXSTACK) return;
        nshown++;
    }
    memmove(&shown[1], &shown[0], sizeof shown[0] * (size_t)at);
    shown[0] = w;
}

void test_ShowWindow(SDL_Window *w) {
    put_on_top(w);
    SDL_ShowWindow(w);
}

void test_RaiseWindow(SDL_Window *w) {
    raises++;
    put_on_top(w);
    SDL_RaiseWindow(w);
}

static int on_x11(void) { return !strcmp(SDL_GetCurrentVideoDriver(), "x11"); }

static int content_width(SDL_Window *w) {
    int width = 0;
    SDL_GetWindowSize(w, &width, NULL);
    return width;
}

static int is_shown(SDL_Window *w) { return !(SDL_GetWindowFlags(w) & SDL_WINDOW_HIDDEN); }

typedef int (*QueryTree)(Display *, Window, Window *, Window *, Window **, unsigned *);
typedef int (*FreeList)(void *);

static Stack x11_stack(void) {
    static QueryTree query_tree;
    static FreeList free_list;
    if (!query_tree) {
        void *x11 = SDL_LoadObject("libX11.so.6");
        *(void **)&query_tree = SDL_LoadFunction(x11, "XQueryTree");
        *(void **)&free_list = SDL_LoadFunction(x11, "XFree");
    }
    SDL_Window *top_level[256] = {0};
    Window order[256];
    unsigned count = 0;
    Stack s = {{0}, 0};
    for (Uint32 id = 1; id < 32; id++) {
        SDL_Window *w = SDL_GetWindowFromID(id);
        if (!w || !is_shown(w)) continue;
        SDL_SysWMinfo wm;
        SDL_VERSION(&wm.version);
        SDL_GetWindowWMInfo(w, &wm);
        Window at = wm.info.x11.window, root = 0, parent = 0, *children = NULL;
        unsigned n = 0;
        while (query_tree(wm.info.x11.display, at, &root, &parent, &children, &n) && parent != root) {
            free_list(children);
            at = parent;
        }
        free_list(children);
        query_tree(wm.info.x11.display, root, &root, &parent, &children, &n);
        count = n < 256 ? n : 256;
        memcpy(order, children, sizeof order[0] * count);
        free_list(children);
        for (unsigned i = 0; i < count; i++)
            if (order[i] == at) top_level[i] = w;
    }
    while (count-- && s.count < MAXSTACK)
        if (top_level[count]) s.widths[s.count++] = content_width(top_level[count]);
    return s;
}

static Stack native_stack(void) {
    if (on_x11()) return x11_stack();
    Stack s = {{0}, 0};
    for (int i = 0; i < nshown; i++)
        for (Uint32 id = 1; id < 32; id++)
            if (SDL_GetWindowFromID(id) == shown[i] && is_shown(shown[i])) s.widths[s.count++] = content_width(shown[i]);
    return s;
}

static void settle(void) {
    for (int i = 0; i < (on_x11() ? 60 : 4); i++) {
        plat_pump(0);
        if (on_x11()) SDL_Delay(10);
    }
}
#endif

static void check_stack(int line, int front, int middle, int back) {
    settle();
    int expected[] = {front, middle, back}, n = back ? 3 : 2;
    Stack s = native_stack();
    int same = s.count == n;
    for (int i = 0; same && i < n; i++) same = s.widths[i] == expected[i];
    if (same) return;
    failures++;
    fprintf(stderr, "FAIL line %d: expected %d %d %d from front to back, got", line, front, middle, back);
    for (int i = 0; i < s.count; i++) fprintf(stderr, " %d", s.widths[i]);
    fprintf(stderr, "\n");
}
#define CHECK_STACK(front, middle, back) check_stack(__LINE__, front, middle, back)

static uint32_t new_window(int left, int top, int width, int height, int proc, uint32_t behind) {
    uint32_t bounds = mm_new_ptr(8), title = mm_new_ptr(256);
    wr_rect(bounds, mkrect(top, left, top + height, left + width));
    c_to_pstr("", title);
    return call_trap(0xAA45, 'L', "LLLBWLBL", 0, bounds, title, 1, proc, behind, 0, 0);
}

static uint32_t front_window(void) { return call_trap(0xA924, 'L', ""); }

int main(void) {
    screen_w = 800;
    screen_h = 600;
    rt_init(false, 1, NULL);
    uint32_t title = new_window(60, 60, titleWidth, 480, plainDBox, IN_FRONT);
    new_window(60, 80, gameWidth, 460, plainDBox, AT_THE_BACK);
    CHECK_STACK(titleWidth, gameWidth, 0);
    CHECK_EQ(front_window(), title);

    uint32_t message = new_window(100, 100, messageWidth, 200, dBoxProc, IN_FRONT);
    CHECK_STACK(messageWidth, titleWidth, gameWidth);
#ifdef _WIN32
    CHECK(owned_by(messageWidth, titleWidth));
    CHECK(!owned_by(gameWidth, titleWidth));
#else
    int raises_before = raises;
#endif
    call_trap(0xA91B, 'V', "LWWB", message, 110, 110, 0);
    call_trap(0xA91D, 'V', "LWWB", message, messageWidth, 210, 0);
    CHECK_STACK(messageWidth, titleWidth, gameWidth);
#ifndef _WIN32
    CHECK_EQ(raises, raises_before);
#endif

    call_trap(0xA921, 'V', "LL", message, title);
    CHECK_STACK(titleWidth, messageWidth, gameWidth);
    CHECK_EQ(front_window(), title);
    call_trap(0xA921, 'V', "LL", message, 0);
    CHECK_STACK(titleWidth, gameWidth, messageWidth);
    CHECK_EQ(front_window(), title);
#ifdef _WIN32
    CHECK(!owned_by(messageWidth, titleWidth));
#endif

    call_trap(0xA920, 'V', "L", message);
    CHECK_STACK(messageWidth, titleWidth, gameWidth);
#ifdef _WIN32
    HWND main_window = window_of_width(titleWidth);
    ShowWindow(main_window, SW_MINIMIZE);
    settle();
    CHECK(!window_of_width(gameWidth));
    ShowWindow(main_window, SW_RESTORE);
    CHECK_STACK(titleWidth, messageWidth, gameWidth);
    call_trap(0xA920, 'V', "L", message);
    CHECK_STACK(messageWidth, titleWidth, gameWidth);
#endif

    call_trap(0xA916, 'V', "L", title);
    CHECK_STACK(messageWidth, gameWidth, 0);
    call_trap(0xA915, 'V', "L", title);
    CHECK_STACK(messageWidth, titleWidth, gameWidth);
    CHECK_EQ(front_window(), message);

    call_trap(0xA914, 'V', "L", title);
    CHECK_STACK(messageWidth, gameWidth, 0);

    plat_shutdown();
    if (failures) fprintf(stderr, "window order tests: %d failure(s)\n", failures);
    else printf("window order tests: ok\n");
    return failures ? 1 : 0;
}
