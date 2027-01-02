#include <stdio.h>
#include <string.h>
#include "redraw.h"
#include "idle.h"
#include "runtime.h"
#include "cursor.h"
#include "damage.h"
#include "pixels.h"
#include "prefs.h"
#include "settings.h"
#include "window_scale.h"

void t_SetCursor(uint32_t op);
void t_HideCursor(uint32_t op);
void t_ShowCursor(uint32_t op);
void t_InitCursor(uint32_t op);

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

const CodeModule rt_modules[] = {{0}};
const int rt_module_count = 0;
const uint32_t rt_jump_table_offset = 0, rt_jump_table_size = 0;
const uint32_t rt_below_a5 = 0x20000, rt_above_a5 = 0x20000;

enum { ART_SIDE = 32 };
static uint8_t art[ART_SIDE * ART_SIDE * 4];
static RtCursor cursors[] = {{0, ART_SIDE, ART_SIDE, 8, 16, art}};

const RtGame rt_game = {
    .name = "settings test",
    .data_dir = ".",
    .default_save = "save.dat",
    .default_scale = 1,
    .screen_depth = 32,
    .cursors = cursors,
    .cursor_count = 1,
};

static const char *const sizes[] = {"Small", "Medium", "Large"};
static int reported;
static void report(int value) { reported = value; }

static void write_file(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    fputs(text, f);
    fclose(f);
}

static int file_holds(const char *path, const char *text) {
    char all[8192] = "";
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    all[fread(all, 1, sizeof all - 1, f)] = 0;
    fclose(f);
    return strstr(all, text) != NULL;
}

static void test_settings(void) {
    write_file("settings.ini", "ui_scale=3\n[test]\nsize=9\nunknown=7\n[audio]\nvolume = 40\n");
    settings_load("settings.ini");
    settings_register(&(Setting){.key = "test.size", .kind = SETTING_CHOICE, .label = "Size", .most = 2, .choices = sizes, .changed = report});
    settings_register(&(Setting){.key = "test.on", .kind = SETTING_TOGGLE, .label = "On", .fallback = 1, .next_start = true});
    CHECK_EQ(setting_value("audio.volume"), 40);
    CHECK_EQ(setting_value("test.size"), 2);
    CHECK_EQ(setting_value("test.on"), 1);
    CHECK_EQ(setting_stored("video.window_scale", 0), 3);

    CHECK(setting_set("test.size", 1));
    CHECK_EQ(reported, 1);
    CHECK(setting_set("test.on", 0));
    CHECK_EQ(setting_started_with("test.on"), 1);
    settings_save_if_changed();
    CHECK(file_holds("settings.ini", "[test]\nsize=1\nunknown=7\non=0\n"));
    CHECK(file_holds("settings.ini", "[video]\nwindow_scale=3\n"));

    settings_load("settings.ini");
    CHECK_EQ(setting_value("test.size"), 1);
    settings_reset_page(SETTINGS_VIDEO);
    CHECK_EQ(setting_value("test.size"), 0);
    CHECK_EQ(setting_value("test.on"), 1);
    CHECK_EQ(setting_value("audio.volume"), 40);
}

static void test_lines_of_other_builds_are_kept(void) {
    enum { LONG = 2000 };
    char all[LONG + 1024], longest[LONG + 1];
    memset(longest, 'x', LONG);
    longest[LONG] = 0;
    snprintf(all, sizeof all, "# mine\nloose=1\n\n[test]\n; note\nsize=2\nname=blue\nratio=1.5\nbig=99999999999\n\n[later]\ntext=%s\n", longest);
    write_file("kept.ini", all);
    settings_load("kept.ini");
    CHECK_EQ(setting_value("test.size"), 2);
    CHECK_EQ(setting_stored("test.ratio", -1), -1);
    CHECK_EQ(setting_stored("test.big", -1), -1);
    CHECK(settings_save());
    CHECK(file_holds("kept.ini", all));
    setting_set("test.on", 0);
    setting_set("test.size", 0);
    setting_set("audio.volume", 30);
    CHECK(settings_save());
    CHECK(file_holds("kept.ini", "# mine\nloose=1\n\n[test]\n; note\nname=blue\nratio=1.5\nbig=99999999999\non=0\n\n[later]\n"));
    CHECK(file_holds("kept.ini", "x\n\n[audio]\nvolume=30\n"));
    settings_load("unwritten.ini");
}

static void test_idle_watch(void) {
    enum { GAP_US = 300, ENOUGH = 8 };
    IdleWatch w = {0};
    uint64_t now = 1000000;
    for (int call = 1; call <= ENOUGH + 1; call++) {
        CHECK_EQ(idle_for(&w, 5, now, GAP_US, ENOUGH), call >= ENOUGH);
        w.left_us = now;
        now += GAP_US;
    }
    CHECK(!idle_for(&w, 6, now, GAP_US, ENOUGH));
    w = (IdleWatch){6, now, ENOUGH};
    CHECK(!idle_for(&w, 6, now + GAP_US + 1, GAP_US, ENOUGH));
    w = (IdleWatch){6, now, ENOUGH - 1};
    CHECK(idle_for(&w, 6, now + 1, GAP_US, ENOUGH));
}

static void test_preferences_panel(void) {
    Canvas c = canvas_new(PREFS_WIDTH, PREFS_HEIGHT);
    prefs_open();
    CHECK(prefs_is_open());
    setting_set("test.size", 0);
    prefs_key(PREFS_KEY_RIGHT);
    CHECK_EQ(setting_value("test.size"), 1);
    prefs_draw(&c, 1);
    uint32_t *before = (uint32_t *)malloc((size_t)c.w * (size_t)c.h * 4);
    memcpy(before, c.px, (size_t)c.w * (size_t)c.h * 4);
    prefs_key(PREFS_KEY_DOWN);
    prefs_key(PREFS_KEY_PRESS);
    CHECK_EQ(setting_value("test.on"), 0);
    prefs_draw(&c, 1);
    CHECK(memcmp(before, c.px, (size_t)c.w * (size_t)c.h * 4) != 0);
    enum { DONE_X = PREFS_WIDTH - 60, DONE_Y = PREFS_HEIGHT - 31, RESET_X = 250 };
    prefs_pointer(POINTER_PRESSED, RESET_X, DONE_Y);
    prefs_pointer(POINTER_RELEASED, RESET_X, DONE_Y);
    CHECK_EQ(setting_value("test.on"), 1);
    prefs_pointer(POINTER_PRESSED, DONE_X, DONE_Y);
    prefs_pointer(POINTER_RELEASED, 1, 1);
    CHECK(prefs_is_open());
    prefs_pointer(POINTER_PRESSED, DONE_X, DONE_Y);
    prefs_pointer(POINTER_RELEASED, DONE_X, DONE_Y);
    CHECK(!prefs_is_open());
    free(before);
    canvas_free(&c);
}

static uint32_t next_random(void) {
    static uint32_t state = 1;
    state = state * 1103515245u + 12345u;
    return state >> 8;
}

static void test_damage(int depth) {
    enum { W = 131, H = 90, ROUNDS = 40 };
    static uint8_t pixels[W * 4 * H + 64];
    static uint32_t shown[W * H], wanted[W * H], part[W * H];
    int row_bytes = ((W * depth + 15) / 16) * 2;
    Damage d = {0};
    Rect bands[DAMAGE_BANDS];
    for (int i = 0; i < row_bytes * H; i++) pixels[i] = (uint8_t)next_random();
    CHECK_EQ(damage_take(&d, pixels, row_bytes, W, H, depth, 0, bands), 1);
    CHECK_EQ(bands[0].right, W);
    CHECK_EQ(bands[0].bottom, H);
    damage_decode(pixels, row_bytes, depth, 0, bands[0], shown);
    CHECK_EQ(damage_take(&d, pixels, row_bytes, W, H, depth, 0, bands), 0);
    for (int round = 0; round < ROUNDS; round++) {
        for (uint32_t i = 0, n = next_random() % 12; i <= n; i++) pixels[next_random() % (uint32_t)(row_bytes * H)] ^= (uint8_t)next_random();
        int n = damage_take(&d, pixels, row_bytes, W, H, depth, 0, bands);
        CHECK(n <= DAMAGE_BANDS);
        for (int i = 0; i < n; i++) {
            int w = bands[i].right - bands[i].left;
            damage_decode(pixels, row_bytes, depth, 0, bands[i], part);
            for (int y = bands[i].top; y < bands[i].bottom; y++)
                memcpy(shown + y * W + bands[i].left, part + (y - bands[i].top) * w, (size_t)w * 4);
        }
        damage_decode(pixels, row_bytes, depth, 0, mkrect(0, 0, H, W), wanted);
        CHECK(!memcmp(shown, wanted, sizeof wanted));
    }
    damage_free(&d);
}

static void test_pointers(void) {
    enum { SCALE = 3, SIDE = 16, HOT_V = 2, HOT_H = 5, CURS_SIZE = 68 };
    uint32_t cursor = mm_new_ptr(CURS_SIZE);
    WR16(cursor, 0x8000);
    WR16(cursor + 32, 0xC000);
    WR16(cursor + 64, HOT_V);
    WR16(cursor + 66, HOT_H);
    cpu.a[7] -= 4;
    WR32(cpu.a[7], cursor);
    t_SetCursor(0);
    const Pointer *p = pointer_now(SCALE);
    CHECK_EQ(p->shape, POINTER_IMAGE);
    CHECK_EQ(p->w, SIDE * SCALE);
    CHECK_EQ(p->hot_x, HOT_H * SCALE + 1);
    CHECK_EQ(p->hot_y, HOT_V * SCALE + 1);
    CHECK_EQ(p->argb[0], 0xFF000000u);
    CHECK_EQ(p->argb[SCALE], 0xFFFFFFFFu);
    CHECK_EQ(p->argb[2 * SCALE], 0);
    uint32_t serial = p->serial;
    CHECK_EQ(pointer_now(SCALE)->serial, serial);

    enum { LARGEST_SIDE = 256 };
    CHECK_EQ(pointer_now(1000)->w, LARGEST_SIDE);
    CHECK_EQ(pointer_now(2.5)->w, 3 * SIDE);

    uint8_t record[CURS_SIZE];
    for (int i = 0; i < CURS_SIZE; i++) record[i] = RD8(cursor + (uint32_t)i);
    uint32_t crc = 0xFFFFFFFFu;
    for (int i = 0; i < CURS_SIZE; i++) {
        crc ^= record[i];
        for (int bit = 0; bit < 8; bit++) crc = crc & 1 ? crc >> 1 ^ 0xEDB88320u : crc >> 1;
    }
    cursors[0].key = ~crc;
    for (size_t i = 0; i < sizeof art; i += 4) memcpy(art + i, (uint8_t[]){0x10, 0x20, 0x30, 0xFF}, 4);
    setting_set("controls.cursor_art", 0);
    pointer_now(SCALE);
    setting_set("controls.cursor_art", 1);
    p = pointer_now(SCALE);
    CHECK_EQ(p->argb[0], 0xFF102030u);
    CHECK_EQ(p->w, SIDE * SCALE);
    CHECK_EQ(p->hot_x, 8 * SIDE * SCALE / ART_SIDE);
    CHECK_EQ(p->hot_y, 16 * SIDE * SCALE / ART_SIDE);

    t_HideCursor(0);
    CHECK_EQ(pointer_now(SCALE)->shape, POINTER_HIDDEN);
    t_ShowCursor(0);
    CHECK_EQ(pointer_now(SCALE)->shape, POINTER_IMAGE);
    t_InitCursor(0);
    CHECK_EQ(pointer_now(SCALE)->shape, POINTER_ARROW);
}

static void test_automatic_scale(void) {
    CHECK_EQ(scale_to_fit(1280, 800, false, 0, 0), 1);
    CHECK_EQ(scale_to_fit(1920, 1080, false, 0, 0), 2);
    CHECK_EQ(scale_to_fit(3840, 2160, false, 0, 0), 4);
    CHECK_EQ(scale_to_fit(1920, 1080, true, 640, 480), 2);
    CHECK_EQ(scale_to_fit(300, 200, false, 0, 0), 1);
}

static void test_redraw(void) {
    enum { WIDE = 40, HIGH = 30, TIMES = 3, FLAT = 0x336699 };
    static uint32_t from[WIDE * HIGH], whole[WIDE * HIGH * TIMES * TIMES], piece[WIDE * HIGH * TIMES * TIMES];
    const RedrawPart all = {0, 0, WIDE, HIGH};
    for (int i = 0; i < WIDE * HIGH; i++) from[i] = 0xFF000000u | FLAT;
    redraw_part(from, WIDE, HIGH, TIMES, all, whole);
    int changed = 0;
    for (int i = 0; i < WIDE * HIGH * TIMES * TIMES; i++) changed += (whole[i] & 0xFFFFFF) != FLAT;
    CHECK_EQ(changed, 0);

    const int centre_x = 21, centre_y = 14;
    for (int y = 0; y < HIGH; y++)
        for (int x = 0; x < WIDE; x++)
            if ((x - centre_x) * (x - centre_x) + (y - centre_y) * (y - centre_y) < 60) from[y * WIDE + x] = 0xFFFFCC00u;
    redraw_part(from, WIDE, HIGH, TIMES, all, whole);
    from[centre_y * WIDE + centre_x] = 0xFF000000u;
    const RedrawPart reach = redraw_reach((RedrawPart){centre_x, centre_y, centre_x + 1, centre_y + 1}, WIDE, HIGH);
    const int across = (reach.right - reach.left) * TIMES;
    redraw_part(from, WIDE, HIGH, TIMES, reach, piece);
    for (int y = reach.top * TIMES; y < reach.bottom * TIMES; y++)
        memcpy(whole + y * WIDE * TIMES + reach.left * TIMES, piece + (y - reach.top * TIMES) * across, (size_t)across * 4);
    redraw_part(from, WIDE, HIGH, TIMES, all, piece);
    CHECK(!memcmp(whole, piece, sizeof whole));

    CHECK_EQ(redraw_times_for(0.5), REDRAW_LEAST);
    CHECK_EQ(redraw_times_for(3), 3);
    CHECK_EQ(redraw_times_for(3.35), 4);
    CHECK_EQ(redraw_times_for(50), REDRAW_MOST);
}

static void test_tones(void) {
    const uint32_t before[] = {0xFF000000u, 0xFF808080u, 0xFFFFFFFFu, 0xFFC04040u};
    enum { COLOURS = sizeof before / sizeof before[0] };
    for (int tone = TONE_ORIGINAL; tone <= TONE_VIVID; tone++) {
        uint32_t after[COLOURS];
        memcpy(after, before, sizeof after);
        tone_apply((Tone)tone, after, COLOURS);
        CHECK(after[0] == before[0] && after[2] == before[2]);
        if (tone == TONE_ORIGINAL) CHECK(!memcmp(after, before, sizeof after));
        if (tone == TONE_MACINTOSH) CHECK((after[1] & 0xFF) > (before[1] & 0xFF));
        if (tone == TONE_VIVID) CHECK((int)(after[3] >> 16 & 0xFF) - (int)(after[3] & 0xFF) > 0x80);
    }
}

int main(void) {
    rt_init(true, 1, NULL);
    test_settings();
    test_lines_of_other_builds_are_kept();
    test_idle_watch();
    test_preferences_panel();
    for (int depth = 1; depth <= 32; depth *= 2) test_damage(depth);
    test_pointers();
    test_automatic_scale();
    test_redraw();
    test_tones();
    if (failures) return 1;
    puts("settings tests: ok");
    return 0;
}
