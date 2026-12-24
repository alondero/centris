#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <SDL.h>
#include "runtime.h"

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
#else
const CodeModule rt_modules[] = {{0}};
const int rt_module_count = 0;
const uint32_t rt_jump_table_offset = 0, rt_jump_table_size = 0;
const uint32_t rt_below_a5 = 0x20000, rt_above_a5 = 0x20000;
#endif

const RtGame rt_game = {
    .name = "sdl menu test",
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

/* The File menu of a 400 by 200 window, "Open" and "Options", and the submenu of "Options",
 * "Sound" and "A long name to make the list wide". Rows are 16 pixels below a bar of 20. */
enum { fileMenu = 140, optionsMenu = 5, titleX = 24, barY = 10, firstRow = 29, secondRow = 45, thirdRow = 61, subX = 220 };

static uint32_t event_rec;
static Uint32 window_id, other_id;

static uint32_t pstring(const char *s) {
    uint32_t p = mm_new_ptr(256);
    c_to_pstr(s, p);
    return p;
}

static uint32_t new_window(const char *title, Rect r) {
    uint32_t bounds = mm_new_ptr(8);
    wr_rect(bounds, r);
    return call_trap(0xA913, 'L', "LLLBWLBL", 0, bounds, pstring(title), 1, 4, 0xFFFFFFFFu, 0, 0); /* NewWindow */
}

static Uint32 host_window(const char *title) {
    for (Uint32 id = 1; id < 32; id++) {
        SDL_Window *w = SDL_GetWindowFromID(id);
        if (w && !strcmp(SDL_GetWindowTitle(w), title)) return id;
    }
    return 0;
}

static void push_move(Uint32 win, int x, int y, int held) {
    SDL_Event ev = {0};
    ev.motion.type = SDL_MOUSEMOTION;
    ev.motion.windowID = win;
    ev.motion.state = held ? SDL_BUTTON_LMASK : 0;
    ev.motion.x = x;
    ev.motion.y = y;
    SDL_PushEvent(&ev);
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

static Uint32 SDLCALL click_first_row(Uint32 interval, void *param) {
    (void)interval;
    (void)param;
    push_button(window_id, 1, titleX, firstRow);
    push_button(window_id, 0, titleX, firstRow);
    return 0;
}

static uint32_t next_choice(void) {
    for (int i = 0; i < 20; i++) {
        if (!call_trap(0xA970, 'B', "WL", 2u, event_rec)) continue; /* GetNextEvent(mDownMask) */
        return call_trap(0xA93D, 'L', "L", RD32(event_rec + 10));   /* MenuSelect */
    }
    return 0;
}

int main(void) {
    screen_w = 800;
    screen_h = 600;
    rt_init(false, 1, NULL);
    event_rec = mm_new_ptr(16);
    uint32_t file = call_trap(0xA931, 'L', "WL", fileMenu, pstring("File")); /* NewMenu */
    uint32_t sub = call_trap(0xA931, 'L', "WL", optionsMenu, pstring("Options"));
    call_trap(0xA933, 'V', "LL", file, pstring("Open;Options"));             /* AppendMenu */
    call_trap(0xA933, 'V', "LL", sub, pstring("Sound;A long name to make the list wide"));
    call_trap(0xA84F, 'V', "LWW", file, 2u, 0x1Bu);                          /* SetItemCmd */
    call_trap(0xA944, 'V', "LWW", file, 2u, optionsMenu);                    /* SetItemMark */
    call_trap(0xA935, 'V', "LW", file, 0u);                                  /* InsertMenu */
    call_trap(0xA935, 'V', "LW", sub, 0xFFFFu);
    call_trap(0xA937, 'V', "");                                              /* DrawMenuBar */
    new_window("centris-main", mkrect(60, 60, 260, 460));
    new_window("centris-other", mkrect(300, 500, 400, 700));
    for (int i = 0; i < 4; i++) plat_pump(0);
    window_id = host_window("centris-main");
    other_id = host_window("centris-other");
    CHECK(window_id && other_id);
    if (failures) return 1;

    /* clicks: the submenu opens as the pointer reaches its item */
    push_button(window_id, 1, titleX, barY);
    push_button(window_id, 0, titleX, barY);
    push_move(window_id, titleX, secondRow, 0);
    push_move(window_id, subX, thirdRow, 0);
    push_button(window_id, 1, subX, thirdRow);
    push_button(window_id, 0, subX, thirdRow);
    CHECK_EQ(next_choice(), (uint32_t)optionsMenu << 16 | 2);

    /* one press, held to the item, with the mouse reported relative to another window */
    int mx, my, ox, oy;
    SDL_GetWindowPosition(SDL_GetWindowFromID(window_id), &mx, &my);
    SDL_GetWindowPosition(SDL_GetWindowFromID(other_id), &ox, &oy);
    CHECK(mx != ox || my != oy);
    push_button(window_id, 1, titleX, barY);
    push_move(other_id, titleX + mx - ox, secondRow + my - oy, 1);
    push_move(other_id, subX + mx - ox, secondRow + my - oy, 1);
    push_button(other_id, 0, subX + mx - ox, secondRow + my - oy);
    CHECK_EQ(next_choice(), (uint32_t)optionsMenu << 16 | 1);

    /* back from the submenu to another item of the menu that opened it */
    push_button(window_id, 1, titleX, barY);
    push_button(window_id, 0, titleX, barY);
    push_move(window_id, titleX, secondRow, 0);
    push_move(window_id, titleX, firstRow, 0);
    SDL_AddTimer(400, click_first_row, NULL);
    CHECK_EQ(next_choice(), (uint32_t)fileMenu << 16 | 1);

    plat_shutdown();
    if (failures) fprintf(stderr, "sdl menu tests: %d failure(s)\n", failures);
    else printf("sdl menu tests: ok\n");
    return failures ? 1 : 0;
}
