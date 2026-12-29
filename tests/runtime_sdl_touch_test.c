#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <SDL.h>
#include "runtime.h"
#include "qd.h"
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
    .name = "sdl touch test",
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

static uint32_t new_window(const char *title, Rect r, int go_away) {
    return call_trap(0xA913, 'L', "LLLBWLBL", 0, rect_ptr(r), pstring(title), 1, 0, 0xFFFFFFFFu, go_away, 0);
}

enum { KEY_COLUMN = 53, SETTLE_MS = 450, fileMenu = 140, everyEvent = 0xFFFF, SEEN_MAX = 32 };

typedef struct {
    int what, message, modifiers;
    Point where;
} Seen;
static Seen seen[SEEN_MAX];
static int nseen;
static uint32_t event_rec, chosen;
static const char *script_path, *state_path;

static void play(const char *lines) {
    FILE *f = fopen(script_path, "w");
    CHECK(f != NULL);
    if (!f) return;
    fputs(lines, f);
    fclose(f);
    script_load(script_path);
    nseen = 0;
    Uint32 started = SDL_GetTicks();
    while (SDL_GetTicks() - started < SETTLE_MS) {
        if (!call_trap(0xA970, 'B', "WL", everyEvent, event_rec)) {
            SDL_Delay(2);
            continue;
        }
        Seen e = {RD16(event_rec), (int)RD32(event_rec + 2), RD16(event_rec + 14), rd_pt(event_rec + 10)};
        if (e.what != evMouseDown && e.what != evMouseUp && e.what != evKeyDown) continue;
        if (nseen < SEEN_MAX) seen[nseen++] = e;
        uint32_t window = mm_new_ptr(4);
        if (e.what == evMouseDown && call_trap(0xA92C, 'W', "LL", RD32(event_rec + 10), window) == inMenuBar)
            chosen = call_trap(0xA93D, 'L', "L", RD32(event_rec + 10));
    }
}

static const Seen *nth(int what, int n) {
    for (int i = 0; i < nseen; i++)
        if (seen[i].what == what && n-- == 0) return &seen[i];
    return NULL;
}

static int count(int what) {
    int n = 0;
    while (nth(what, n)) n++;
    return n;
}

static int state_is(const char *field) {
    char lines[256], line[1024] = "";
    snprintf(lines, sizeof lines, "dumpwindows %s\n", state_path);
    play(lines);
    FILE *f = fopen(state_path, "r");
    if (!f) return 0;
    char *got = fgets(line, sizeof line, f);
    fclose(f);
    return got && strstr(line, field) != NULL;
}

static void check_at(const Seen *e, int h, int v) {
    CHECK(e != NULL);
    if (!e) return;
    CHECK_EQ(e->where.h, h);
    CHECK_EQ(e->where.v, v);
}

static uint32_t stage_pixel(int x, int y) {
    SDL_Rect r = {KEY_COLUMN + x, y, 1, 1};
    uint32_t argb = 0;
    CHECK_EQ(SDL_RenderReadPixels(SDL_GetRenderer(SDL_GetWindowFromID(1)), &r, SDL_PIXELFORMAT_ARGB8888, &argb, 4), 0);
    return argb & 0xFFFFFF;
}

static void test_one_window_holds_all(uint32_t back, uint32_t front) {
    CHECK(SDL_GetWindowFromID(1) != NULL);
    CHECK(SDL_GetWindowFromID(2) == NULL);
    call_trap(0xA873, 'V', "L", front);
    call_trap(0xA8A2, 'V', "L", rect_ptr(mkrect(0, 0, 100, 100)));
    call_trap(0xA873, 'V', "L", back);
    call_trap(0xA8A3, 'V', "L", rect_ptr(mkrect(0, 0, 100, 100)));
    play("wait 1\n");
    CHECK_EQ(stage_pixel(150, 150), 0x000000);
    CHECK_EQ(stage_pixel(70, 70), 0xFFFFFF);
    CHECK_EQ(stage_pixel(600, 460), 0x808080);
}

static void test_tap_clicks_where_the_finger_was(void) {
    play("tap 300 180\n");
    CHECK_EQ(count(evMouseDown), 1);
    CHECK_EQ(count(evMouseUp), 1);
    check_at(nth(evMouseDown, 0), 300, 180);
    check_at(nth(evMouseUp, 0), 300, 180);
}

static void test_finger_drags_from_where_it_landed(void) {
    play("finger down 1 200 200\nwait 1\nfinger move 1 240 220\nwait 1\nfinger move 1 260 230\nwait 6\nfinger up 1 260 230\n");
    check_at(nth(evMouseDown, 0), 200, 200);
    check_at(nth(evMouseUp, 0), 260, 230);
}

static void test_menu_opens_and_chooses_by_tap(void) {
    chosen = 0;
    play("tap 24 10\nwait 12\ntap 24 58\n");
    CHECK_EQ(chosen, (uint32_t)fileMenu << 16 | 2);
}

static void test_second_finger_zooms_without_a_click(void) {
    play("finger down 1 280 200\nfinger down 2 320 200\nfinger move 1 260 200\nfinger move 2 340 200\n"
         "finger up 1 260 200\nfinger up 2 340 200\n");
    CHECK_EQ(count(evMouseDown), 0);
    CHECK(!state_is("zoom=1.00"));
    play("tap 300 180\n");
    check_at(nth(evMouseDown, 0), 300, 180);
    play("finger down 1 200 200\nfinger down 2 400 200\nfinger move 1 295 200\nfinger move 2 305 200\n"
         "finger up 1 295 200\nfinger up 2 305 200\n");
    CHECK(state_is("zoom=1.00"));
}

static void test_pointer_mode_moves_the_pointer_then_taps(void) {
    play("padkey pointer\n");
    CHECK(state_is("pointer=1"));
    play("tap 300 180\n");
    const Seen *before = nth(evMouseDown, 0);
    CHECK(before != NULL);
    Point was = before ? before->where : (Point){0, 0};
    play("finger down 1 100 400\nwait 1\nfinger move 1 140 400\nwait 1\nfinger up 1 140 400\n");
    CHECK_EQ(count(evMouseDown), 0);
    play("tap 500 400\n");
    check_at(nth(evMouseDown, 0), was.h + 60, was.v);
    play("padkey pointer\n");
    CHECK(state_is("pointer=0"));
}

static void test_pad_keys_type_with_a_modifier(void) {
    play("padkey more\nwait 2\npadkey command\nwait 2\npadkey return\n");
    const Seen *key = nth(evKeyDown, 0);
    CHECK(key != NULL);
    if (key) {
        CHECK_EQ(key->message & 0xFF, 13);
        CHECK(key->modifiers & modCmdKey);
    }
    play("padkey command\nwait 2\npadkey return\nwait 2\npadkey more\n");
    key = nth(evKeyDown, 0);
    CHECK(key != NULL);
    if (key) CHECK(!(key->modifiers & modCmdKey));
}

static void test_text_field_raises_the_keyboard(uint32_t window) {
    CHECK(state_is("keyboard=0"));
    call_trap(0xA873, 'V', "L", window);
    uint32_t field = rect_ptr(mkrect(20, 20, 40, 180));
    uint32_t te = call_trap(0xA9D2, 'L', "LL", field, field);
    call_trap(0xA9D8, 'V', "L", te);
    play("tap 140 130\n");
    check_at(nth(evMouseDown, 0), 140, 130);
    call_trap(0xA9D4, 'V', "LBL", 30u << 16 | 40, 0, te);
    CHECK(state_is("keyboard=1"));
    play("type ab\n");
    CHECK_EQ(count(evKeyDown), 2);
    call_trap(0xA9CD, 'V', "L", te);
    CHECK(state_is("keyboard=0"));
    play("padkey keyboard\n");
    CHECK(state_is("keyboard=1"));
    play("padkey keyboard\n");
    CHECK(state_is("keyboard=0"));
}

static void push_key(SDL_Scancode key) {
    SDL_Event ev = {0};
    ev.key.keysym.scancode = key;
    ev.type = SDL_KEYDOWN;
    SDL_PushEvent(&ev);
    ev.type = SDL_KEYUP;
    SDL_PushEvent(&ev);
}

static void push_text(const char *text) {
    SDL_Event ev = {0};
    ev.type = SDL_TEXTINPUT;
    snprintf(ev.text.text, sizeof ev.text.text, "%s", text);
    SDL_PushEvent(&ev);
}

static void check_one_chord(int ch, int modifier) {
    play("wait 1\n");
    CHECK_EQ(count(evKeyDown), 1);
    const Seen *key = nth(evKeyDown, 0);
    if (!key) return;
    CHECK_EQ(key->message & 0xFF, ch);
    CHECK(key->modifiers & modifier);
}

static void test_chords_arrive_once_while_the_keyboard_is_up(void) {
    static const struct { const char *toggle; int modifier; } chords[] = {
        {"padkey command\n", modCmdKey}, {"padkey option\n", modOptionKey},
    };
    play("padkey keyboard\nwait 2\npadkey more\n");
    for (size_t i = 0; i < sizeof chords / sizeof chords[0]; i++) {
        play(chords[i].toggle);
        push_key(SDL_SCANCODE_A);
        check_one_chord('a', chords[i].modifier);
        push_key(SDL_SCANCODE_MINUS);
        check_one_chord('-', chords[i].modifier);
        push_key(SDL_SCANCODE_EQUALS);
        push_text("+");
        check_one_chord('+', chords[i].modifier);
        push_text("@");
        push_key(SDL_SCANCODE_2);
        check_one_chord('@', chords[i].modifier);
        push_text("\xC0\x80");
        push_key(SDL_SCANCODE_A);
        check_one_chord('a', chords[i].modifier);
        play(chords[i].toggle);
    }
    push_key(SDL_SCANCODE_A);
    push_text("a");
    play("wait 1\n");
    CHECK_EQ(count(evKeyDown), 1);
    play("padkey more\nwait 2\npadkey keyboard\n");
    CHECK(state_is("keyboard=0"));
}

static void test_title_bar_moves_the_window(uint32_t window) {
    int from = wm_content_global(window).left;
    play("finger down 1 250 91\nwait 1\nfinger move 1 270 101\nwait 1\nfinger move 1 290 111\nwait 2\nfinger up 1 290 111\n");
    CHECK_EQ(wm_content_global(window).left, from + 40);
    CHECK_EQ(wm_content_global(window).top, 120);
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    script_path = argv[1];
    state_path = argv[2];
    plat_use_touch_screen(640 + 2 * KEY_COLUMN, 480);
    rt_init(false, 1, NULL);
    WR32(A(5), LAYOUT_A5 - 8);
    call_trap(0xA86E, 'V', "L", LAYOUT_A5 - 8);
    event_rec = mm_new_ptr(16);
    uint32_t file = call_trap(0xA931, 'L', "WL", fileMenu, pstring("File"));
    call_trap(0xA933, 'V', "LL", file, pstring("Open;Options"));
    call_trap(0xA935, 'V', "LW", file, 0u);
    call_trap(0xA937, 'V', "");
    uint32_t back = new_window("back", mkrect(60, 60, 400, 560), 0);
    uint32_t front = new_window("front", mkrect(100, 100, 300, 500), 1);
    play("wait 1\n");

    test_one_window_holds_all(back, front);
    test_tap_clicks_where_the_finger_was();
    test_finger_drags_from_where_it_landed();
    test_menu_opens_and_chooses_by_tap();
    test_second_finger_zooms_without_a_click();
    test_pointer_mode_moves_the_pointer_then_taps();
    test_pad_keys_type_with_a_modifier();
    test_text_field_raises_the_keyboard(front);
    test_chords_arrive_once_while_the_keyboard_is_up();
    test_title_bar_moves_the_window(front);

    plat_shutdown();
    if (failures) fprintf(stderr, "sdl touch tests: %d failure(s)\n", failures);
    else printf("sdl touch tests: ok\n");
    return failures ? 1 : 0;
}
