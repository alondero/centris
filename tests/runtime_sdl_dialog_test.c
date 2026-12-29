#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <SDL.h>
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
    .name = "sdl dialog test",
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

enum { dBoxProc = 1, documentProc = 4, buttonItem = 4, behindX = 40, behindY = 60, buttonX = 40, buttonY = 30 };

static uint32_t pstring(const char *s) {
    uint32_t p = mm_new_ptr(256);
    c_to_pstr(s, p);
    return p;
}

static uint32_t rect_ptr(Rect r) {
    uint32_t p = mm_new_ptr(8);
    wr_rect(p, r);
    return p;
}

static uint32_t new_dialog_with_a_button(void) {
    uint32_t items = mm_new_handle(64), q = deref(items) + 2;
    memset(mem + deref(items), 0, 64);
    wr_rect(q + 4, mkrect(20, 20, 40, 80));
    WR8(q + 12, buttonItem);
    WR8(q + 13, 2);
    memcpy(mem + q + 14, "OK", 2);
    return call_trap(0xA97D, 'L', "LLLBWLBLL", 0, rect_ptr(mkrect(200, 300, 300, 420)), pstring(""), 1,
                     dBoxProc, 0xFFFFFFFFu, 0, 0, items);
}

static Uint32 host_window_after(Uint32 other) {
    for (Uint32 id = other + 1; id < 32; id++) {
        SDL_Window *w = SDL_GetWindowFromID(id);
        if (w && !(SDL_GetWindowFlags(w) & SDL_WINDOW_HIDDEN)) return id;
    }
    return 0;
}

static void push_button(Uint32 win, int down, int x, int y) {
    SDL_Event ev = {0};
    ev.button.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
    ev.button.windowID = win;
    ev.button.button = SDL_BUTTON_LEFT;
    ev.button.state = down ? SDL_PRESSED : SDL_RELEASED;
    ev.button.x = x;
    ev.button.y = y;
    SDL_PushEvent(&ev);
}

static void push_moved(Uint32 win, int x, int y) {
    SDL_Event ev = {0};
    ev.window.type = SDL_WINDOWEVENT;
    ev.window.event = SDL_WINDOWEVENT_MOVED;
    ev.window.windowID = win;
    ev.window.data1 = x;
    ev.window.data2 = y;
    SDL_PushEvent(&ev);
}

static uint32_t button_after(Uint32 win, int down, int x, int y) {
    push_button(win, down, x, y);
    return call_trap(0xA974, 'B', "");
}

static Uint32 main_id, dialog_id;
static SDL_atomic_t button_seen_behind;

static Uint32 SDLCALL press_behind(Uint32 interval, void *param) {
    (void)interval;
    (void)param;
    push_button(main_id, 1, behindX, behindY);
    return 0;
}

static Uint32 SDLCALL look_and_release_behind(Uint32 interval, void *param) {
    (void)interval;
    (void)param;
    SDL_AtomicSet(&button_seen_behind, 1 + plat_button());
    push_button(main_id, 0, behindX, behindY);
    return 0;
}

static Uint32 SDLCALL press_the_button(Uint32 interval, void *param) {
    (void)interval;
    (void)param;
    push_button(dialog_id, 1, buttonX, buttonY);
    push_button(dialog_id, 0, buttonX, buttonY);
    return 0;
}

static void position(Uint32 id, int *x, int *y) { SDL_GetWindowPosition(SDL_GetWindowFromID(id), x, y); }

int main(void) {
    screen_w = 800;
    screen_h = 600;
    rt_init(false, 1, NULL);
    call_trap(0xA913, 'L', "LLLBWLBL", 0, rect_ptr(mkrect(60, 60, 460, 660)), pstring("main"), 1, documentProc,
              0xFFFFFFFFu, 0, 0);
    uint32_t dialog = new_dialog_with_a_button();
    for (int i = 0; i < 4; i++) plat_pump(0);
    main_id = host_window_after(0);
    dialog_id = host_window_after(main_id);
    CHECK(main_id && dialog_id);
    if (failures) return 1;
    CHECK(SDL_GetHintBoolean(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, SDL_FALSE));

    int placed_x, placed_y, framed_x, framed_y;
    position(dialog_id, &placed_x, &placed_y);
    SDL_SetWindowPosition(SDL_GetWindowFromID(dialog_id), placed_x + 1, placed_y + 20);
    push_moved(dialog_id, placed_x + 1, placed_y + 20);
    plat_pump(0);
    position(dialog_id, &framed_x, &framed_y);
    CHECK_EQ(framed_x, placed_x);
    CHECK_EQ(framed_y, placed_y);

    CHECK_EQ(button_after(main_id, 1, behindX, behindY), 1);
    CHECK_EQ(plat_mouse().h, 60 + behindX);
    CHECK_EQ(call_trap(0xA924, 'L', ""), dialog);
    CHECK_EQ(button_after(main_id, 0, behindX, behindY), 0);

    uint32_t item = mm_new_ptr(2);
    SDL_AddTimer(100, press_behind, NULL);
    SDL_AddTimer(300, look_and_release_behind, NULL);
    SDL_AddTimer(500, press_the_button, NULL);
    call_trap(0xA991, 'V', "LL", 0, item);
    CHECK_EQ(RD16(item), 1);
    CHECK_EQ(SDL_AtomicGet(&button_seen_behind), 1);
    CHECK_EQ(button_after(main_id, 1, behindX, behindY), 1);
    push_button(main_id, 0, behindX, behindY);

    int mx, my, dx, dy, mx2, my2, dx2, dy2;
    position(main_id, &mx, &my);
    position(dialog_id, &dx, &dy);
    SDL_SetWindowPosition(SDL_GetWindowFromID(main_id), mx + 30, my + 20);
    push_moved(main_id, mx + 30, my + 20);
    for (int i = 0; i < 4; i++) plat_pump(0);
    position(main_id, &mx2, &my2);
    position(dialog_id, &dx2, &dy2);
    CHECK_EQ(mx2 - mx, 30);
    CHECK_EQ(dx2 - dx, 30);
    CHECK_EQ(dy2 - dy, 20);

    call_trap(0xA983, 'V', "L", dialog);
    CHECK_EQ(button_after(main_id, 1, behindX, behindY), 1);
    push_button(main_id, 0, behindX, behindY);

    plat_shutdown();
    if (failures) fprintf(stderr, "sdl dialog tests: %d failure(s)\n", failures);
    else printf("sdl dialog tests: ok\n");
    return failures ? 1 : 0;
}
