#include <stdio.h>
#include <string.h>
#include "runtime.h"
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
const char *const rt_import_names[] = {"DialogSelect", "IsDialogEvent", "TEStyleInsert"};
const int rt_import_count = (int)(sizeof rt_import_names / sizeof rt_import_names[0]);
const CodeFragment rt_fragment = {0};
#else
const CodeModule rt_modules[] = {{0}};
const int rt_module_count = 0;
const uint32_t rt_jump_table_offset = 0, rt_jump_table_size = 0;
const uint32_t rt_below_a5 = 0x20000, rt_above_a5 = 0x20000;
#endif

const RtGame rt_game = {
    .name = "dialog test",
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

#if RT_CPU_PPC
static int import_index(const char *name) {
    for (int i = 0; i < rt_import_count; i++)
        if (!strcmp(rt_import_names[i], name)) return i;
    return -1;
}
#endif

enum { itemButton = 1, itemCheck = 2, itemEdit = 3, itemDisabled = 4, itemStatic = 5, itemDisabledEdit = 6 };
enum { dialogTop = 100, dialogLeft = 100 };

static uint32_t put_item(uint32_t q, Rect r, int type, const char *text) {
    int len = (int)strlen(text);
    WR32(q, 0);
    wr_rect(q + 4, r);
    WR8(q + 12, (uint32_t)type);
    WR8(q + 13, (uint32_t)len);
    memcpy(mem + q + 14, text, (size_t)len);
    return q + 14 + len + (len & 1);
}

static uint32_t make_items(void) {
    uint32_t h = mm_new_handle(256);
    uint32_t p = deref(h);
    memset(mem + p, 0, 256);
    WR16(p, 5); /* six items: the count is stored minus one */
    uint32_t q = p + 2;
    q = put_item(q, mkrect(10, 10, 30, 90), 4, "Buy");          /* btnCtrl */
    q = put_item(q, mkrect(40, 10, 60, 110), 5, "Auction");     /* chkCtrl */
    q = put_item(q, mkrect(70, 10, 90, 220), 16, "");           /* editText */
    q = put_item(q, mkrect(100, 10, 120, 90), 4 | 128, "Off");  /* disabled btnCtrl */
    q = put_item(q, mkrect(130, 10, 150, 150), 8, "Static");    /* enabled statText */
    q = put_item(q, mkrect(160, 10, 180, 220), 16 | 128, "");   /* disabled editText */
    (void)q;
    return h;
}

static uint32_t new_dialog_with(uint32_t items, int top, int left) {
    uint32_t bounds = mm_new_ptr(8);
    uint32_t title = mm_new_ptr(256);
    wr_rect(bounds, mkrect(top, left, top + 220, left + 240));
    c_to_pstr("modeless", title);
    uint32_t d = call_trap(0xA97D, 'L', "LLLBWLBLL", 0, bounds, title, 1, 2, 0xFFFFFFFFu, 0, 0, items);
    mm_dispose_ptr(bounds);
    mm_dispose_ptr(title);
    return d;
}

static uint32_t new_test_dialog_at(int top, int left) { return new_dialog_with(make_items(), top, left); }

static uint32_t new_test_dialog(void) { return new_test_dialog_at(dialogTop, dialogLeft); }

static int write_script(const char *path, const char *menu_dump) {
    FILE *f = fopen(path, "w");
    if (!f) return 0;
    fprintf(f, "dumpmenus %s\n", menu_dump);
    fputs(
        "mousedown 150 120\n"
        "wait 1\n"
        "mouseup\n"
        "wait 1\n"
        "mousedown 160 150\n"
        "wait 1\n"
        "mouseup\n"
        "wait 1\n"
        "keydown x\n"
        "wait 1\n"
        "keyup x\n"
        "wait 1\n"
        "mousedown 150 210\n"
        "wait 1\n"
        "mouseup\n"
        "wait 1\n"
        "keydown option\n"
        "keydown shift\n"
        "click 700 500\n"
        "keyup shift\n"
        "keyup option\n"
        "click 700 500\n"
        "wait 600\n",
        f);
    return fclose(f) == 0;
}

static int next_event(uint32_t ev, int what) {
    for (int i = 0; i < 300; i++) {
        int got = (int)call_trap(0xA970, 'B', "WL", 0xFFFFu, ev);
        if (got && (int16_t)RD16(ev) == what) return 1;
    }
    return 0;
}

static void set_mouse_event(uint32_t ev, int h, int v) {
    memset(mem + ev, 0, 16);
    WR16(ev, evMouseDown);
    wr_pt(ev + 10, (Point){(int16_t)v, (int16_t)h});
}

static void set_key_event(uint32_t ev, int ch) {
    memset(mem + ev, 0, 16);
    WR16(ev, evKeyDown);
    WR32(ev + 2, (uint32_t)ch);
}

static uint32_t dialog_select(uint32_t ev, uint32_t dialog_out, uint32_t item_out) {
#if RT_CPU_PPC
    int i = import_index("DialogSelect");
    if (i < 0) return 0;
    ppc.r[3] = ev;
    ppc.r[4] = dialog_out;
    ppc.r[5] = item_out;
    ppc_call_import((unsigned)i);
    return ppc.r[3];
#else
    return call_trap(0xA980, 'B', "LLL", ev, dialog_out, item_out);
#endif
}

static uint32_t is_dialog_event(uint32_t ev) {
#if RT_CPU_PPC
    int i = import_index("IsDialogEvent");
    if (i < 0) return 0;
    ppc.r[3] = ev;
    ppc_call_import((unsigned)i);
    return ppc.r[3];
#else
    return call_trap(0xA97F, 'B', "L", ev);
#endif
}

static void expect_click_item(uint32_t ev, uint32_t dialog_out, uint32_t item_out, uint32_t d, int item) {
    CHECK(next_event(ev, evMouseDown));
    CHECK_EQ(is_dialog_event(ev), 1);
    WR32(dialog_out, 0);
    WR16(item_out, 0);
    uint32_t hit = dialog_select(ev, dialog_out, item_out);
    CHECK_EQ(hit, item > 0 ? 1u : 0u);
    CHECK_EQ(RD32(dialog_out), d);
    CHECK_EQ((int16_t)RD16(item_out), item);
}

static void expect_no_hit(uint32_t ev, uint32_t dialog_out, uint32_t item_out, uint32_t d) {
    WR32(dialog_out, 0);
    WR16(item_out, 0xFFFFu);
    CHECK_EQ(dialog_select(ev, dialog_out, item_out), 0);
    CHECK_EQ(RD32(dialog_out), d);
    CHECK_EQ((int16_t)RD16(item_out), 0);
}

static void test_dialog_select(void) {
    uint32_t d = new_test_dialog();
    CHECK(d != 0);
    CHECK_EQ(wm_front(), d);

    uint32_t ev = mm_new_ptr(16);
    uint32_t dialog_out = mm_new_ptr(4);
    uint32_t item_out = mm_new_ptr(2);
    uint32_t type_out = mm_new_ptr(2);
    uint32_t handle_out = mm_new_ptr(4);
    uint32_t rect_out = mm_new_ptr(8);
    uint32_t text_out = mm_new_ptr(256);

    expect_click_item(ev, dialog_out, item_out, d, itemButton);
    expect_click_item(ev, dialog_out, item_out, d, itemCheck);

    CHECK(next_event(ev, evKeyDown));
    CHECK_EQ(is_dialog_event(ev), 1);
    WR32(dialog_out, 0);
    WR16(item_out, 0);
    CHECK_EQ(dialog_select(ev, dialog_out, item_out), 1);
    CHECK_EQ(RD32(dialog_out), d);
    CHECK_EQ((int16_t)RD16(item_out), itemEdit);
    call_trap(0xA98D, 'V', "LWLLL", d, itemEdit, type_out, handle_out, rect_out);
    call_trap(0xA990, 'V', "LL", RD32(handle_out), text_out);
    CHECK_EQ(RD8(text_out), 1);
    CHECK_EQ(RD8(text_out + 1), 'x');

    CHECK(next_event(ev, evMouseDown));
    WR32(dialog_out, 0);
    WR16(item_out, 0xFFFFu);
    CHECK_EQ(dialog_select(ev, dialog_out, item_out), 0);
    CHECK_EQ((int16_t)RD16(item_out), 0);

    memset(mem + ev, 0, 16);
    WR16(ev, evUpdate);
    WR32(ev + 2, d);
    WR32(dialog_out, 0);
    WR16(item_out, 0xFFFFu);
    CHECK_EQ(dialog_select(ev, dialog_out, item_out), 0);
    CHECK_EQ(RD32(dialog_out), d);
    CHECK_EQ((int16_t)RD16(item_out), 0);

    set_key_event(ev, '\t');
    expect_no_hit(ev, dialog_out, item_out, d);
    call_trap(0xA97E, 'V', "LWWW", d, itemEdit, 0, 0);

    set_key_event(ev, '\r');
    expect_no_hit(ev, dialog_out, item_out, d);
    call_trap(0xA990, 'V', "LL", RD32(handle_out), text_out);
    CHECK_EQ(RD8(text_out), 1);
    CHECK_EQ(RD8(text_out + 1), 'x');

    call_trap(0xA97E, 'V', "LWWW", d, itemDisabledEdit, 0, 0);
    set_key_event(ev, 'y');
    expect_no_hit(ev, dialog_out, item_out, d);
    call_trap(0xA98D, 'V', "LWLLL", d, itemDisabledEdit, type_out, handle_out, rect_out);
    call_trap(0xA990, 'V', "LL", RD32(handle_out), text_out);
    CHECK_EQ(RD8(text_out), 1);
    CHECK_EQ(RD8(text_out + 1), 'y');

    Rect at = rd_rect(rect_out);
    uint32_t edge = wm_screen_pixel(dialogLeft + at.left - 3, dialogTop + at.top + 5);
    CHECK_EQ(edge, 0);
    call_trap(0xA827, 'V', "LW", d, itemDisabledEdit);
    call_trap(0xA827, 'V', "LW", d, itemDisabledEdit);
    call_trap(0xA98D, 'V', "LWLLL", d, itemDisabledEdit, type_out, handle_out, rect_out);
    CHECK_EQ(rd_rect(rect_out).left, at.left + 16384);
    CHECK_EQ(rd_rect(rect_out).right, at.right + 16384);
    CHECK_EQ(RD16(type_out), 16 | 128);
    CHECK_EQ(wm_screen_pixel(dialogLeft + at.left - 3, dialogTop + at.top + 5), 0xFFFFFF);
    call_trap(0xA981, 'V', "L", d);
    CHECK_EQ(wm_screen_pixel(dialogLeft + at.left - 3, dialogTop + at.top + 5), 0xFFFFFF);
    call_trap(0xA828, 'V', "LW", d, itemDisabledEdit);
    call_trap(0xA98D, 'V', "LWLLL", d, itemDisabledEdit, type_out, handle_out, rect_out);
    CHECK_EQ(rd_rect(rect_out).left, at.left);
    CHECK_EQ(rd_rect(rect_out).right, at.right);
    call_trap(0xA981, 'V', "L", d);
    CHECK_EQ(wm_screen_pixel(dialogLeft + at.left - 3, dialogTop + at.top + 5), 0);
    call_trap(0xA827, 'V', "LW", d, itemButton);
    call_trap(0xA98D, 'V', "LWLLL", d, itemButton, type_out, handle_out, rect_out);
    CHECK_EQ(RD8(deref(RD32(handle_out)) + 16), 0);
    call_trap(0xA828, 'V', "LW", d, itemButton);
    CHECK_EQ(RD8(deref(RD32(handle_out)) + 16), 255);

    uint32_t other = new_test_dialog_at(dialogTop + 220, dialogLeft + 300);
    CHECK(other != 0);
    CHECK_EQ(wm_front(), other);
    set_mouse_event(ev, dialogLeft + 80, dialogTop + 140);
    CHECK_EQ(is_dialog_event(ev), 1);
    WR32(dialog_out, 0);
    WR16(item_out, 0);
    CHECK_EQ(dialog_select(ev, dialog_out, item_out), 1);
    CHECK_EQ(RD32(dialog_out), d);
    CHECK_EQ((int16_t)RD16(item_out), itemStatic);
    call_trap(0xA983, 'V', "L", other);

    call_trap(0xA983, 'V', "L", d);
    mm_dispose_ptr(text_out);
    mm_dispose_ptr(rect_out);
    mm_dispose_ptr(handle_out);
    mm_dispose_ptr(type_out);
    mm_dispose_ptr(item_out);
    mm_dispose_ptr(dialog_out);
    mm_dispose_ptr(ev);
}

static uint8_t test_alrt[12], test_ditl[64], test_alrt2[12], test_ditl2[96];
static uint8_t test_str[8], test_mbar[8];
static uint8_t test_menu[20], test_menu2[20];

static void put16(uint8_t *p, int v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static int put_item_raw(uint8_t *p, int top, int left, int bottom, int right, int type, const char *text) {
    int n = (int)strlen(text);
    memset(p, 0, 14);
    put16(p + 4, top); put16(p + 6, left); put16(p + 8, bottom); put16(p + 10, right);
    p[12] = (uint8_t)type; p[13] = (uint8_t)n;
    memcpy(p + 14, text, (size_t)n);
    return 14 + n + (n & 1);
}

static void add_test_resources(void) {
    memset(test_alrt, 0, sizeof test_alrt);
    put16(test_alrt + 8, 128);  /* DITL id */
    put16(test_alrt + 10, 4);   /* stage 0: display, button 1 default */
    rsrc_add_system(FOURCC('A', 'L', 'R', 'T'), 128, test_alrt, sizeof test_alrt);

    int off = 0;
    put16(test_ditl, 1); off += 2; /* two items */
    off += put_item_raw(test_ditl + off, 10, 10, 30, 200, 8, "Hello");
    off += put_item_raw(test_ditl + off, 40, 10, 60, 80, 4, "OK");
    rsrc_add_system(FOURCC('D', 'I', 'T', 'L'), 128, test_ditl, (uint32_t)off);

    memset(test_alrt2, 0, sizeof test_alrt2);
    put16(test_alrt2 + 8, 129); /* DITL id */
    put16(test_alrt2 + 10, 0x000C); /* display, second button default */
    rsrc_add_system(FOURCC('A', 'L', 'R', 'T'), 129, test_alrt2, sizeof test_alrt2);
    off = 0;
    put16(test_ditl2, 2); off += 2; /* three items */
    off += put_item_raw(test_ditl2 + off, 10, 10, 30, 200, 8, "Choose");
    off += put_item_raw(test_ditl2 + off, 40, 10, 60, 80, 4, "Cancel");
    off += put_item_raw(test_ditl2 + off, 40, 90, 60, 160, 4, "OK");
    rsrc_add_system(FOURCC('D', 'I', 'T', 'L'), 129, test_ditl2, (uint32_t)off);

    test_str[0] = 5;
    memcpy(test_str + 1, "hello", 5);
    rsrc_add_system(FOURCC('S', 'T', 'R', ' '), 128, test_str, 6);

    for (int m = 0; m < 2; m++) {
        uint8_t *buf = m ? test_menu2 : test_menu;
        memset(buf, 0, 20);
        put16(buf, 128 + m);
        put16(buf + 2, 60);
        put32(buf + 10, 0xFFFFFFFFu);
        buf[14] = 4;
        memcpy(buf + 15, m ? "Edit" : "File", 4);
        buf[19] = 0;
        rsrc_add_system(FOURCC('M', 'E', 'N', 'U'), (int16_t)(128 + m), buf, 20);
    }
    put16(test_mbar, 2);
    put16(test_mbar + 2, 128);
    put16(test_mbar + 4, 129);
    rsrc_add_system(FOURCC('M', 'B', 'A', 'R'), 128, test_mbar, 6);
}

static void test_standard_traps(void) {
    add_test_resources();
    WR16(0xA9A, 0);
    CHECK_EQ(call_trap(0xA985, 'W', "WL", 128, 0), 2);
    WR16(0xA9A, 0);
    CHECK_EQ(call_trap(0xA986, 'W', "WL", 128, 0), 2);
    WR16(0xA9A, 0);
    CHECK_EQ(call_trap(0xA987, 'W', "WL", 128, 0), 2);
    WR16(0xA9A, 0);
    CHECK_EQ(call_trap(0xA988, 'W', "WL", 128, 0), 2);
    WR16(0xA9A, 0);
    CHECK_EQ(call_trap(0xA985, 'W', "WL", 129, 0), 3);
    WR16(0xA9A, 0);
    CHECK_EQ((int16_t)call_trap(0xA985, 'W', "WL", 999, 0), -1);

    uint32_t sh = call_trap(0xA9BA, 'L', "W", 128);
    CHECK(sh != 0);
    CHECK_EQ(mm_handle_size(sh), 6);
    CHECK_EQ(RD8(deref(sh)), 5);
    CHECK_EQ(RD8(deref(sh) + 1), 'h');

    CHECK_EQ(call_trap(0xA995, 'W', ""), 1);
    CHECK_EQ((int16_t)RD16(0xA60), 0);

    uint32_t mbar = call_trap(0xA9C0, 'L', "W", 128);
    CHECK(mbar != 0);
    CHECK_EQ(mm_handle_size(mbar), 8);
    CHECK(RD32(deref(mbar)) != 0);
    CHECK(RD32(deref(mbar) + 4) != 0);
    uint32_t mh = call_trap(0xA949, 'L', "W", 129);
    CHECK(mh != 0);
    CHECK_EQ(call_trap(0xA950, 'W', "L", mh), 0);
    uint32_t bar = call_trap(0xA93B, 'L', "");
    CHECK(bar != 0);
    CHECK_EQ(mm_handle_size(bar), 8);
    call_trap(0xA93C, 'V', "L", mbar);
    CHECK(call_trap(0xA949, 'L', "W", 128) != 0);

    uint32_t dest = mm_new_ptr(8), view = mm_new_ptr(8), text = mm_new_ptr(8);
    wr_rect(dest, mkrect(20, 20, 100, 200));
    wr_rect(view, mkrect(20, 20, 100, 200));
    const char *msg = "hello";
    for (int i = 0; i < 5; i++) WR8(text + i, (uint8_t)msg[i]);
    uint32_t teh = call_trap(0xA9D2, 'L', "LL", dest, view);
    CHECK(teh != 0);
    call_trap(0xA9CF, 'V', "LLL", text, 5, teh);
    call_trap(0xA9D1, 'V', "LLL", 1, 4, teh);
    call_trap(0xA9D6, 'V', "L", teh);
    uint32_t th = call_trap(0xA9CB, 'L', "L", teh);
    CHECK_EQ(mm_handle_size(th), 2);
    CHECK_EQ(RD8(deref(th)), 'h');
    CHECK_EQ(RD8(deref(th) + 1), 'o');
    uint32_t scrap = RD32(0xAB4);
    CHECK(scrap != 0);
    CHECK_EQ((int16_t)RD16(0xAB0), 3);
    CHECK_EQ(RD8(deref(scrap)), 'e');
    mm_dispose_ptr(view); mm_dispose_ptr(dest); mm_dispose_ptr(text);

    uint32_t saved_a7 = cpu.a[7];
    WR32(saved_a7, 0xDEADBEEFu);
    WR32(saved_a7 + 4, 0xCAFEBABEu);
    PUSH16(1);
    TRAP(0xA9F0);
    CHECK_EQ(cpu.a[7], saved_a7);
    CHECK_EQ(RD32(saved_a7), 0xDEADBEEFu);
    CHECK_EQ(RD32(saved_a7 + 4), 0xCAFEBABEu);
    PUSH16(2);
    TRAP(0xA9E9); /* Pack2 DILoad */
    CHECK_EQ(cpu.a[7], saved_a7);
    CHECK_EQ(RD32(saved_a7), 0xDEADBEEFu);
    CHECK_EQ(RD32(saved_a7 + 4), 0xCAFEBABEu);
    cpu.a[7] = saved_a7;

    uint32_t pb = mm_new_ptr(40);
    memset(mem + pb, 0, 40);
    WR16(pb + 24, 1);
    uint32_t saved_a0 = cpu.a[0];
    cpu.a[0] = pb;
    TRAP(0xA00A);
    cpu.a[0] = saved_a0;
    CHECK_EQ((int16_t)RD16(pb + 16), -43); /* fnfErr */
    CHECK_EQ((int16_t)RD16(pb + 24), 0);
    mm_dispose_ptr(pb);

    uint32_t vrefout = mm_new_ptr(2), dirid = mm_new_ptr(4);
    WR16(vrefout, 0);
    WR32(dirid, 0);
    uint32_t saved_d0 = cpu.d[0];
    cpu.d[0] = 0xFFFF0000u;
    CHECK_EQ(call_trap(0xA823, 'W', "WLWLL", 0, 0, 0, vrefout, dirid), 0);
    cpu.d[0] = saved_d0;
    CHECK_EQ((int16_t)RD16(vrefout), -1);
    CHECK_EQ(RD32(dirid), 2u);
    mm_dispose_ptr(vrefout);
    mm_dispose_ptr(dirid);

    uint32_t vpb = mm_new_ptr(64), vbuf = mm_new_ptr(32);
    memset(mem + vpb, 0, 64);
    memset(mem + vbuf, 0xAA, 32);
    WR32(vpb + 32, vbuf);
    WR32(vpb + 36, 32);
    saved_a0 = cpu.a[0];
    saved_d0 = cpu.d[0];
    cpu.a[0] = vpb;
    cpu.d[0] = 0x30;
    TRAP(0xA060);
    cpu.a[0] = saved_a0;
    cpu.d[0] = saved_d0;
    CHECK_EQ((int16_t)RD16(vpb + 16), 0);
    CHECK_EQ(RD32(vpb + 40), 20u);
    CHECK_EQ(RD16(vbuf), 1);
    CHECK_EQ(RD32(vbuf + 2), (1u << 6) | (1u << 7));
    mm_dispose_ptr(vpb);
    mm_dispose_ptr(vbuf);

    saved_a7 = cpu.a[7];
    PUSH32(0);
    cpu.d[0] = 0x00000010;
    TRAP(0xA800);
    CHECK_EQ(POP32(), SOUND_VERSION);
    PUSH32(0);
    cpu.d[0] = 0x00000014;
    TRAP(0xA800);
    CHECK_EQ(POP32(), SOUND_VERSION);
    PUSH32(0);
    cpu.d[0] = 0x000C0008;
    TRAP(0xA800);
    CHECK_EQ(POP32(), SOUND_VERSION);
    cpu.a[7] = saved_a7;
}

static void test_script_modifiers(void) {
    uint32_t ev = mm_new_ptr(16);
    int mods = modOptionKey | modShiftKey;
    CHECK(next_event(ev, evMouseDown));
    CHECK_EQ(RD16(ev + 14) & mods, mods);
    CHECK(next_event(ev, evMouseUp));
    CHECK_EQ(RD16(ev + 14) & mods, mods);
    CHECK(next_event(ev, evMouseDown));
    CHECK_EQ(RD16(ev + 14) & mods, 0);
    CHECK(next_event(ev, evMouseUp));
    mm_dispose_ptr(ev);
}

static uint32_t pstring(const char *s) {
    uint32_t p = mm_new_ptr(256);
    c_to_pstr(s, p);
    return p;
}

static void make_menu_bar(void) {
    uint32_t file = call_trap(0xA931, 'L', "WL", 130u, pstring("File"));
    call_trap(0xA933, 'V', "LL", file, pstring("New/N;(-;(Stop;Sound"));
    call_trap(0xA945, 'V', "LWB", file, 4u, 1u);
    call_trap(0xA935, 'V', "LW", file, 0u);
    uint32_t level = call_trap(0xA931, 'L', "WL", 131u, pstring("Level"));
    call_trap(0xA933, 'V', "LL", level, pstring("One"));
    call_trap(0xA935, 'V', "LW", level, 0u);
    call_trap(0xA93A, 'V', "LW", level, 0u);
}

static void test_dump_menus(const char *path) {
    static const char want[] =
        "menu|id=130|enabled=1|title=File\n"
        "item|menu=130|item=1|enabled=1|checked=0|key=N|text=New\n"
        "item|menu=130|item=2|enabled=0|checked=0|key=|text=-\n"
        "item|menu=130|item=3|enabled=0|checked=0|key=|text=Stop\n"
        "item|menu=130|item=4|enabled=1|checked=1|key=|text=Sound\n"
        "menu|id=131|enabled=0|title=Level\n"
        "item|menu=131|item=1|enabled=0|checked=0|key=|text=One\n";
    char got[1024] = "";
    FILE *f = fopen(path, "r");
    CHECK(f != NULL);
    if (!f) return;
    size_t n = fread(got, 1, sizeof got - 1, f);
    got[n] = 0;
    fclose(f);
    if (strcmp(got, want)) {
        fprintf(stderr, "FAIL dumpmenus wrote:\n%s\nexpected:\n%s\n", got, want);
        failures++;
    }
}

static void test_get_menu_shares_the_loaded_menu(void) {
    call_trap(0xA934, 'V', "");
    uint32_t menu = call_trap(0xA9BF, 'L', "W", 128u);
    CHECK(menu != 0);
    call_trap(0xA935, 'V', "LW", menu, 0u);
    CHECK_EQ(call_trap(0xA9BF, 'L', "W", 128u), menu);
    call_trap(0xA93A, 'V', "LW", call_trap(0xA9BF, 'L', "W", 128u), 0u);
    CHECK_EQ(call_trap(0xA949, 'L', "W", 128u), menu);
    CHECK_EQ(RD32(deref(menu) + 10) & 1, 0);
    call_trap(0xA936, 'V', "W", 128u);
    call_trap(0xA932, 'V', "L", menu);
    menu = call_trap(0xA9BF, 'L', "W", 128u);
    CHECK(menu != 0);
    CHECK_EQ(RD32(deref(menu) + 10) & 1, 1);
}

static uint32_t bytes_taken_by(uint32_t op, const char *args) {
    uint32_t top = cpu.a[7];
    for (int i = 0; args[i]; i++) {
        if (args[i] == 'L') PUSH32(0);
        else PUSH16(0);
    }
    uint32_t pushed = cpu.a[7];
    TRAP(op);
    uint32_t taken = cpu.a[7] - pushed;
    cpu.a[7] = top;
    return taken;
}

static void test_resource_menu_calls_take_their_arguments(void) {
    CHECK_EQ(bytes_taken_by(0xA94D, "LL"), 8);
    CHECK_EQ(bytes_taken_by(0xA951, "LLW"), 10);
}

static void test_hierarchical_menus(void) {
    call_trap(0xA934, 'V', "");
    uint32_t file = call_trap(0xA931, 'L', "WL", 140u, pstring("File"));
    call_trap(0xA933, 'V', "LL", file, pstring("Open/O;Options"));
    call_trap(0xA84F, 'V', "LWW", file, 2u, 0x1Bu);
    call_trap(0xA944, 'V', "LWW", file, 2u, 5u);
    uint32_t sub = call_trap(0xA931, 'L', "WL", 5u, pstring("Options"));
    call_trap(0xA933, 'V', "LL", sub, pstring("Sound/S"));
    call_trap(0xA935, 'V', "LW", file, 0u);
    call_trap(0xA935, 'V', "LW", sub, 0xFFFFu);
    CHECK_EQ(menu_bar_count(), 1);
    CHECK_EQ(call_trap(0xA949, 'L', "W", 5u), sub);
    MenuItemState st;
    menu_item_state(file, 2, &st);
    CHECK_EQ(st.submenu, sub);
    CHECK_EQ(st.checked, 0);
    CHECK_EQ(st.key, 0);
    uint32_t out = mm_new_ptr(2);
    call_trap(0xA84E, 'V', "LWL", file, 2u, out);
    CHECK_EQ(RD16(out), 0x1B);
    CHECK_EQ(call_trap(0xA93E, 'L', "W", 's'), 5u << 16 | 1);
    uint32_t saved = call_trap(0xA93B, 'L', "");
    call_trap(0xA934, 'V', "");
    CHECK_EQ(call_trap(0xA949, 'L', "W", 5u), 0);
    call_trap(0xA93C, 'V', "L", saved);
    CHECK_EQ(menu_bar_count(), 1);
    CHECK_EQ(call_trap(0xA949, 'L', "W", 5u), sub);
    call_trap(0xA936, 'V', "W", 5u);
    CHECK_EQ(call_trap(0xA949, 'L', "W", 5u), 0);
    call_trap(0xA934, 'V', "");
}

static uint32_t list_data(const char *s) {
    uint32_t p = mm_new_ptr((uint32_t)strlen(s) + 1);
    memcpy(mem + p, s, strlen(s) + 1);
    return p;
}
static void set_cell(uint32_t list, int v, int h, const char *s) {
    call_trap(0xA9E7, 'V', "LWLLW", list_data(s), (uint32_t)strlen(s), (uint32_t)v << 16 | (uint32_t)h, list, 0x58u); /* LSetCell */
}
static void check_cell(uint32_t list, int v, int h, const char *want) {
    uint32_t buf = mm_new_ptr(32), len = mm_new_ptr(2);
    WR16(len, 31);
    memset(mem + buf, 0, 32);
    call_trap(0xA9E7, 'V', "LLLLW", buf, len, (uint32_t)v << 16 | (uint32_t)h, list, 0x38u); /* LGetCell */
    CHECK_EQ(RD16(len), strlen(want));
    CHECK(!memcmp(mem + buf, want, strlen(want)));
}

static uint32_t plain_window(int left);
static void test_list_cells(void) {
    uint32_t w = plain_window(300), view = mm_new_ptr(8), data = mm_new_ptr(8), cell = mm_new_ptr(4), r = mm_new_ptr(8);
    wr_rect(view, mkrect(0, 0, 40, 60));
    wr_rect(data, mkrect(0, 0, 10, 2));
    uint32_t list = call_trap(0xA9E7, 'L', "LLLWLBBBBW", view, data, 10u << 16 | 30, 0, w, 1, 0, 0, 1, 0x44u); /* LNew */
    set_cell(list, 0, 0, "ab");
    set_cell(list, 0, 1, "cd");
    set_cell(list, 8, 1, "Efg");
    call_trap(0xA9E7, 'V', "LWLLW", list_data("X"), 1, 0, list, 0x0Cu);        /* LAddToCell */
    check_cell(list, 0, 0, "abX");
    check_cell(list, 0, 1, "cd");

    CHECK_EQ(call_trap(0xA9E7, 'W', "WWLW", 1, 1, list, 0x04u), 1);            /* LAddColumn */
    check_cell(list, 0, 0, "abX");
    check_cell(list, 0, 1, "");
    check_cell(list, 0, 2, "cd");
    check_cell(list, 8, 2, "Efg");
    set_cell(list, 8, 1, "gone");
    call_trap(0xA9E7, 'V', "WWLW", 1, 1, list, 0x20u);                         /* LDelColumn */
    check_cell(list, 0, 1, "cd");
    check_cell(list, 8, 1, "Efg");

    WR32(cell, 0);
    CHECK_EQ(call_trap(0xA9E7, 'B', "LWLLLW", list_data("eFG"), 3, 0, cell, list, 0x54u), 1); /* LSearch */
    CHECK_EQ(RD32(cell), 8u << 16 | 1);
    CHECK_EQ(call_trap(0xA9E7, 'B', "BBLLW", 1, 1, cell, list, 0x48u), 1);     /* LNextCell */
    CHECK_EQ(RD32(cell), 9u << 16);
    CHECK_EQ(call_trap(0xA9E7, 'B', "BBLLW", 0, 1, cell, list, 0x48u), 0);

    call_trap(0xA9E7, 'V', "BLLW", 1, 5u << 16, list, 0x5Cu);                  /* LSetSelect */
    call_trap(0xA9E7, 'V', "LW", list, 0x10u);                                 /* LAutoScroll */
    CHECK_EQ(RD16(deref(list) + 20), 5);                                       /* visible.top */
    call_trap(0xA9E7, 'V', "LLLW", r, 6u << 16 | 1, list, 0x4Cu);              /* LRect */
    CHECK_EQ(rd_rect(r).top, 10);
    CHECK_EQ(rd_rect(r).left, 30);
    call_trap(0xA9E7, 'V', "LLW", 20u << 16 | 30, list, 0x14u);                /* LCellSize */
    call_trap(0xA9E7, 'V', "LLLW", r, 6u << 16 | 1, list, 0x4Cu);
    CHECK_EQ(rd_rect(r).top, 20);
    call_trap(0xA9E7, 'V', "LLW", 0, list, 0x1Cu);                             /* LClrCell */
    check_cell(list, 0, 0, "");
    check_cell(list, 0, 1, "cd");
    call_trap(0xA914, 'V', "L", w);
}

static void test_closing_frees(void) {
    uint32_t port = mm_new_ptr(108), plain_port = qd_port(), before = 0;
    for (int i = 0; i < 4; i++) {
        call_trap(0xA983, 'V', "L", new_test_dialog());
        call_trap(0xAA00, 'V', "L", port);
        call_trap(0xA873, 'V', "L", plain_port);
        call_trap(0xAA02, 'V', "L", port);
        if (i == 0) before = mm_free_bytes();
    }
    CHECK_EQ(mm_free_bytes(), before);

    uint32_t h = mm_new_handle(8);
    mm_dispose_handle(h);
    mm_dispose_handle(h);
    uint32_t a = mm_new_handle(8), b = mm_new_handle(8);
    CHECK(a != b);
    mm_dispose_handle(a);
    mm_dispose_handle(b);
}

static void test_only_disposing_a_dialog_frees_its_item_list(void) {
    uint32_t items = make_items(), size = mm_handle_size(items);
    call_trap(0xA982, 'V', "L", new_dialog_with(items, 40, 40));
    CHECK_EQ(mm_handle_size(items), size);
    call_trap(0xA983, 'V', "L", new_dialog_with(items, 40, 40));
    CHECK_EQ(mm_handle_size(items), 0);
}

static void test_list_scroll_bar_follows_drawing(void) {
    uint32_t w = plain_window(300), view = mm_new_ptr(8), data = mm_new_ptr(8);
    wr_rect(view, mkrect(5, 5, 85, 60));
    wr_rect(data, mkrect(0, 0, 3, 1));
    uint32_t list = call_trap(0xA9E7, 'L', "LLLWLBBBBW", view, data, 0, 0, w, 0, 0, 0, 1, 0x44u); /* LNew */
    CHECK(list != 0);
    uint32_t bar = RD32(deref(list) + 28);
    CHECK(bar != 0);
    CHECK_EQ(RD8(deref(bar) + 16), 0);
    call_trap(0xA9E7, 'V', "BLW", 1, list, 0x2Cu);                     /* LDoDraw */
    CHECK_EQ(RD8(deref(bar) + 16), 255);
    call_trap(0xA914, 'V', "L", w);
}

enum { LIST_VIEW_RIGHT = 60, LIST_VIEW_BOTTOM = 40, VISIBLE_TOP = 20, VISIBLE_LEFT = 22, VERTICAL_BAR = 28, HORIZONTAL_BAR = 32 };
enum { BAR_RECT = 8, BAR_VALUE = 18, BAR_MAX = 22 };

static uint32_t new_wide_list(uint32_t w, int has_grow, int horizontal, int vertical) {
    uint32_t view = mm_new_ptr(8), data = mm_new_ptr(8);
    wr_rect(view, mkrect(0, 0, LIST_VIEW_BOTTOM, LIST_VIEW_RIGHT));
    wr_rect(data, mkrect(0, 0, 10, 6));
    return call_trap(0xA9E7, 'L', "LLLWLBBBBW", view, data, 10u << 16 | 20, 0, w, 1, has_grow, horizontal, vertical, 0x44u);
}

static uint32_t list_bar(uint32_t list, int which) { return deref(RD32(deref(list) + (uint32_t)which)); }
static void click_list(uint32_t list, int v, int h) {
    call_trap(0xA9E7, 'B', "LWLW", (uint32_t)v << 16 | (uint32_t)h, 0, list, 0x18u);
}

static void test_wide_list_scrolls_sideways(void) {
    uint32_t w = plain_window(300), list = new_wide_list(w, 0, 1, 1), cell = mm_new_ptr(8);
    CHECK(RD32(deref(list) + HORIZONTAL_BAR) != 0);
    Rect across = rd_rect(list_bar(list, HORIZONTAL_BAR) + BAR_RECT);
    CHECK_EQ(across.top, LIST_VIEW_BOTTOM);
    CHECK_EQ(across.left, -1);
    CHECK_EQ(across.right, LIST_VIEW_RIGHT + 1);
    CHECK_EQ(RD16(list_bar(list, HORIZONTAL_BAR) + BAR_MAX), 3);
    CHECK_EQ(RD16(list_bar(list, VERTICAL_BAR) + BAR_MAX), 6);

    click_list(list, across.top + 8, across.right - 4);
    CHECK_EQ(RD16(deref(list) + VISIBLE_LEFT), 1);
    CHECK_EQ(RD16(deref(list) + VISIBLE_TOP), 0);
    CHECK_EQ(RD16(list_bar(list, HORIZONTAL_BAR) + BAR_VALUE), 1);
    call_trap(0xA9E7, 'V', "LLLW", cell, 1, list, 0x4Cu);
    CHECK_EQ(rd_rect(cell).left, 0);
    click_list(list, across.top + 8, across.left + 4);
    CHECK_EQ(RD16(deref(list) + VISIBLE_LEFT), 0);

    call_trap(0xA9E7, 'V', "WWLW", 20, 2, list, 0x50u);
    CHECK_EQ(RD16(deref(list) + VISIBLE_LEFT), 3);
    CHECK_EQ(RD16(deref(list) + VISIBLE_TOP), 2);
    call_trap(0xA9E7, 'V', "BLLW", 1, 4u << 16 | 2, list, 0x5Cu);
    call_trap(0xA9E7, 'V', "LW", list, 0x10u);
    CHECK_EQ(RD16(deref(list) + VISIBLE_LEFT), 2);
    CHECK_EQ(RD16(deref(list) + VISIBLE_TOP), 4);

    call_trap(0xA9E7, 'V', "WWLW", 100, 50, list, 0x60u);
    across = rd_rect(list_bar(list, HORIZONTAL_BAR) + BAR_RECT);
    CHECK_EQ(across.top, 50);
    CHECK_EQ(across.right, 101);
    CHECK_EQ(RD16(list_bar(list, HORIZONTAL_BAR) + BAR_MAX), 1);
    call_trap(0xA9E7, 'V', "LW", list, 0x28u);
    CHECK_EQ(RD32(w + 140), 0);
    call_trap(0xA914, 'V', "L", w);
}

static void test_a_lone_list_bar_leaves_room_for_the_grow_box(void) {
    enum { GROW_BOX = 15 };
    uint32_t w = plain_window(300);
    Rect down = rd_rect(list_bar(new_wide_list(w, 1, 0, 1), VERTICAL_BAR) + BAR_RECT);
    CHECK_EQ(down.bottom, LIST_VIEW_BOTTOM + 1 - GROW_BOX);
    Rect across = rd_rect(list_bar(new_wide_list(w, 1, 1, 0), HORIZONTAL_BAR) + BAR_RECT);
    CHECK_EQ(across.right, LIST_VIEW_RIGHT + 1 - GROW_BOX);
    uint32_t both = new_wide_list(w, 1, 1, 1);
    CHECK_EQ(rd_rect(list_bar(both, VERTICAL_BAR) + BAR_RECT).bottom, LIST_VIEW_BOTTOM + 1);
    CHECK_EQ(rd_rect(list_bar(both, HORIZONTAL_BAR) + BAR_RECT).right, LIST_VIEW_RIGHT + 1);
    call_trap(0xA914, 'V', "L", w);
}

static int dark_pixels(int left, int top, int right, int bottom) {
    int n = 0;
    for (int y = top; y < bottom; y++)
        for (int x = left; x < right; x++) n += wm_screen_pixel(x, y) == 0;
    return n;
}

static void test_text_scrolls(void) {
    uint32_t w = plain_window(300), r = mm_new_ptr(8);
    call_trap(0xA873, 'V', "L", w);
    wr_rect(r, mkrect(0, 0, 40, 80));
    uint32_t te = call_trap(0xA9D2, 'L', "LL", r, r);
    call_trap(0xA9CF, 'V', "LLL", pstring("\rMMMM") + 1, 5, te);
    call_trap(0xA9D3, 'V', "LL", r, te);
    int line = (int16_t)RD16(deref(te) + 24);
    CHECK_EQ(dark_pixels(300, 300, 380, 300 + line), 0);
    int text = dark_pixels(300, 300 + line, 380, 340);
    CHECK(text > 0);
    call_trap(0xA9DD, 'V', "WWL", 0, (uint32_t)-line, te);
    CHECK_EQ((int16_t)RD16(deref(te)), -line);                         /* destRect.top */
    CHECK_EQ(dark_pixels(300, 300, 380, 300 + line), text);
    CHECK_EQ(dark_pixels(300, 300 + line, 380, 340), 0);
    call_trap(0xA9CD, 'V', "L", te);
    call_trap(0xA914, 'V', "L", w);
}

static uint32_t plain_window(int left) {
    uint32_t r = mm_new_ptr(8);
    wr_rect(r, mkrect(300, left, 400, left + 80));
    return call_trap(0xA913, 'L', "LLLBWLBL", 0, r, pstring("w"), 1, 0, 0xFFFFFFFFu, 0, 0);
}
static void style_insert(uint32_t text, uint32_t length, uint32_t style_scrap, uint32_t te) {
#if RT_CPU_PPC
    ppc.r[3] = text;
    ppc.r[4] = length;
    ppc.r[5] = style_scrap;
    ppc.r[6] = te;
    ppc_call_import((unsigned)import_index("TEStyleInsert"));
#else
    call_trap(0xA83D, 'V', "LLLLW", text, length, style_scrap, te, 7);
#endif
}

static void test_style_insert_adds_text_before_the_selection(void) {
    uint32_t w = plain_window(300), r = mm_new_ptr(8);
    call_trap(0xA873, 'V', "L", w);
    wr_rect(r, mkrect(0, 0, 40, 80));
    uint32_t te = call_trap(0xA9D2, 'L', "LL", r, r);
    call_trap(0xA9CF, 'V', "LLL", pstring("abcd") + 1, 4, te);
    call_trap(0xA9D1, 'V', "LLL", 1, 3, te);
    style_insert(pstring("XY") + 1, 2, 0, te);
    uint32_t text = call_trap(0xA9CB, 'L', "L", te);
    CHECK_EQ(mm_handle_size(text), 6);
    CHECK(!memcmp(mem + deref(text), "aXYbcd", 6));
    call_trap(0xA9CD, 'V', "L", te);
    call_trap(0xA914, 'V', "L", w);
    mm_dispose_ptr(r);
}

static void test_activation_skips_windows_never_in_front(void) {
    uint32_t ev = mm_new_ptr(16), a = plain_window(20);
    for (int i = 0; i < 40; i++) call_trap(0xA970, 'B', "WL", 1u << evActivate, ev);
    uint32_t b = plain_window(120), c = plain_window(220);
    uint32_t stack = cpu.a[7];
    PUSH32(b); TRAP(0xA909);
    PUSH32(b); PUSH32(0); TRAP(0xA90A);
    PUSH32(b); PUSH32(0); TRAP(0xA90C);
    PUSH32(b); PUSH32(0); TRAP(0xA90D);
    CHECK_EQ(cpu.a[7], stack);
    CHECK_EQ(call_trap(0xA924, 'L', ""), c);
    uint32_t seen[8];
    int n = 0;
    for (int i = 0; i < 40; i++)
        if (call_trap(0xA970, 'B', "WL", 1u << evActivate, ev) && n < 8) seen[n++] = RD32(ev + 2) | (RD16(ev + 14) & 1u) << 31;
    CHECK_EQ(n, 2);
    CHECK_EQ(seen[0], a);
    CHECK_EQ(seen[1], c | 1u << 31);
    call_trap(0xA914, 'V', "L", c);
    call_trap(0xA914, 'V', "L", b);
    call_trap(0xA914, 'V', "L", a);
}

static void test_only_the_current_field_shows_a_caret(void) {
    uint32_t d = new_test_dialog(), ev = mm_new_ptr(16), dialog_out = mm_new_ptr(4), item_out = mm_new_ptr(2);
    int left = dialogLeft + 10, right = dialogLeft + 200, first = dialogTop + 70, second = dialogTop + 160, height = 20;
    set_mouse_event(ev, left + 5, first + 5);
    dialog_select(ev, dialog_out, item_out);
    CHECK(dark_pixels(left, first, right, first + height) > 0);
    CHECK_EQ(dark_pixels(left, second, right, second + height), 0);
    set_mouse_event(ev, left + 5, second + 5);
    dialog_select(ev, dialog_out, item_out);
    CHECK_EQ(dark_pixels(left, first, right, first + height), 0);
    CHECK(dark_pixels(left, second, right, second + height) > 0);
    call_trap(0xA983, 'V', "L", d);
}

static uint32_t add_static_text_dialog(int proc, const char *text) {
    uint32_t items = mm_new_handle(256), bounds = mm_new_ptr(8);
    memset(mem + deref(items), 0, 256);
    put_item(deref(items) + 2, mkrect(10, 10, 110, 100), 8 | 128, text);
    wr_rect(bounds, mkrect(dialogTop, dialogLeft, dialogTop + 120, dialogLeft + 110));
    return call_trap(0xA97D, 'L', "LLLBWLBLL", 0, bounds, pstring(""), 1, (uint32_t)proc, 0xFFFFFFFFu, 0, 0, items);
}

static int text_bottom(uint32_t d) {
    call_trap(0xA981, 'V', "L", d);
    for (int y = dialogTop + 109; y >= dialogTop + 10; y--)
        if (dark_pixels(dialogLeft + 10, y, dialogLeft + 100, y + 1)) return y - dialogTop;
    return 0;
}

static void test_static_text_uses_the_font_of_the_dialog(void) {
    uint32_t d = add_static_text_dialog(3, "one two three four five six seven eight");
    int in_system_font = text_bottom(d);
    call_trap(0xA873, 'V', "L", d);
    call_trap(0xA887, 'V', "W", 22);
    call_trap(0xA88A, 'V', "W", 6);
    int in_small_font = text_bottom(d);
    CHECK(in_small_font > 0);
    CHECK(in_small_font < in_system_font);
    call_trap(0xA983, 'V', "L", d);
}

static void add_resource(uint32_t type, int id, const uint8_t *data, uint32_t len) {
    uint32_t h = mm_new_handle(len);
    memcpy(mem + deref(h), data, len);
    call_trap(0xA9AB, 'V', "LLWL", h, type, (uint32_t)id, pstring(""));
}

static int dialog_from_resource_is_colour(int id) {
    uint32_t d = call_trap(0xA97C, 'L', "WLL", (uint32_t)id, 0, 0xFFFFFFFFu);
    CHECK(d);
    if (!d) return -1;
    int colour = port_is_color(d);
    call_trap(0xA983, 'V', "L", d);
    return colour;
}

static void test_a_dialog_resource_has_a_colour_port_only_with_a_colour_table(void) {
    enum { basicId = 700, colourId = 701, itemsId = 702 };
    static const uint8_t template[22] = {0, 40, 0, 40, 0, 140, 0, 240, 0, 1, 1, 0, 0, 0,
                                         0, 0, 0, 0, itemsId >> 8, itemsId & 0xFF, 0, 0};
    static const uint8_t no_items[2] = {0xFF, 0xFF};
    static const uint8_t no_colours[8] = {0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
    call_trap(0xA9B1, 'V', "L", pstring("dialogs.rsrc"));
    CHECK((int16_t)call_trap(0xA997, 'W', "L", pstring("dialogs.rsrc")) > 0);
    add_resource(FOURCC('D', 'I', 'T', 'L'), itemsId, no_items, sizeof no_items);
    add_resource(FOURCC('D', 'L', 'O', 'G'), basicId, template, sizeof template);
    add_resource(FOURCC('D', 'L', 'O', 'G'), colourId, template, sizeof template);
    add_resource(FOURCC('d', 'c', 't', 'b'), colourId, no_colours, sizeof no_colours);
    CHECK(dialog_from_resource_is_colour(basicId) == 0);
    CHECK(dialog_from_resource_is_colour(colourId) == 1);
}

static void test_only_colour_dialogs_have_a_colour_port(void) {
    uint32_t d = new_test_dialog();
    CHECK(!port_is_color(d));
    call_trap(0xA983, 'V', "L", d);
    uint32_t bounds = mm_new_ptr(8);
    wr_rect(bounds, mkrect(dialogTop, dialogLeft, dialogTop + 220, dialogLeft + 240));
    d = call_trap(0xAA4B, 'L', "LLLBWLBLL", 0, bounds, pstring(""), 1, 2, 0xFFFFFFFFu, 0, 0, make_items());
    CHECK(port_is_color(d));
    call_trap(0xA983, 'V', "L", d);
}

enum { noPosition = 0, centreMain = 0x280A, alertMain = 0x300A, staggerMain = 0x380A, centreParent = 0xA80A,
       alertParent = 0xB00A, staggerParent = 0xB80A, centreParentScreen = 0x680A, alertParentScreen = 0x700A,
       withoutWord = -1 };

static uint32_t template_with_position(uint8_t *at, Rect r, int proc, const char *title, int items, int position) {
    uint8_t *p = at;
    int fields[] = {r.top, r.left, r.bottom, r.right, proc, 0, 0, 0, 0, items};
    int count = items ? 10 : 9;
    for (int i = 0; i < count; i++) {
        *p++ = (uint8_t)(fields[i] >> 8);
        *p++ = (uint8_t)fields[i];
    }
    *p++ = (uint8_t)strlen(title);
    memcpy(p, title, strlen(title));
    p += strlen(title);
    if (position != withoutWord) {
        if ((p - at) & 1) *p++ = 0;
        *p++ = (uint8_t)(position >> 8);
        *p++ = (uint8_t)position;
    }
    return (uint32_t)(p - at);
}

static void check_corner(uint32_t w, int top, int left) {
    Rect r = wm_content_global(w);
    CHECK_EQ(r.top, top);
    CHECK_EQ(r.left, left);
}

static void check_dialog_corner(int position, const char *title, int top, int left) {
    enum { itemsId = 702, plainDialog = 1 };
    static int id = 720;
    uint8_t template[64];
    uint32_t len = template_with_position(template, mkrect(-50, -60, 50, 140), plainDialog, title, itemsId, position);
    add_resource(FOURCC('D', 'L', 'O', 'G'), ++id, template, len);
    uint32_t d = call_trap(0xA97C, 'L', "WLL", (uint32_t)id, 0, 0xFFFFFFFFu);
    CHECK(d);
    check_corner(d, top, left);
    CHECK_EQ(wm_content_global(d).right - wm_content_global(d).left, 200);
    call_trap(0xA983, 'V', "L", d);
}

static uint32_t window_from_resource(int position, const char *title) {
    static int id = 760;
    uint8_t template[64];
    uint32_t len = template_with_position(template, mkrect(-50, -60, 150, 240), 0, title, 0, position);
    add_resource(FOURCC('W', 'I', 'N', 'D'), ++id, template, len);
    uint32_t w = call_trap(0xA9BD, 'L', "WLL", (uint32_t)id, 0, 0xFFFFFFFFu);
    CHECK(w);
    return w;
}

static void check_window_corner(int position, const char *title, int top, int left) {
    uint32_t w = window_from_resource(position, title);
    check_corner(w, top, left);
    call_trap(0xA914, 'V', "L", w);
}

static void test_resources_say_where_a_window_opens(void) {
    check_dialog_corner(withoutWord, "", -50, -60);
    check_dialog_corner(withoutWord, "Even", -50, -60);
    check_dialog_corner(noPosition, "", -50, -60);
    check_dialog_corner(0x1234, "", -50, -60);
    check_dialog_corner(centreMain, "", 260, 300);
    check_dialog_corner(centreMain, "Odd", 260, 300);
    check_dialog_corner(centreMain, "Even", 260, 300);
    check_dialog_corner(alertMain, "", 120, 300);
    check_window_corner(withoutWord, "Odd", -50, -60);
    check_window_corner(centreMain, "Odd", 218, 249);
    check_window_corner(centreMain, "Even", 218, 249);
}

static void test_centring_uses_the_room_of_a_hidden_menu_bar(void) {
    int height = RD16(LM_MBarHeight);
    WR16(LM_MBarHeight, 0);
    check_dialog_corner(centreMain, "", 250, 300);
    WR16(LM_MBarHeight, (uint16_t)height);
}

static void test_a_window_opens_relative_to_its_parent(void) {
    uint32_t bounds = mm_new_ptr(8);
    wr_rect(bounds, mkrect(100, 200, 400, 500));
    uint32_t parent = call_trap(0xA913, 'L', "LLLBWLBL", 0, bounds, pstring(""), 1, 0, 0xFFFFFFFFu, 0, 0);
    check_dialog_corner(centreParent, "", 200, 250);
    check_dialog_corner(alertParent, "", 144, 250);
    check_dialog_corner(centreParentScreen, "", 260, 300);
    check_dialog_corner(alertParentScreen, "", 120, 300);
    check_window_corner(staggerParent, "", 120, 220);
    wr_rect(bounds, mkrect(560, 760, 590, 790));
    uint32_t in_the_corner = call_trap(0xA913, 'L', "LLLBWLBL", 0, bounds, pstring(""), 1, 0, 0xFFFFFFFFu, 0, 0);
    check_dialog_corner(centreParent, "", 492, 592);
    call_trap(0xA914, 'V', "L", in_the_corner);
    call_trap(0xA914, 'V', "L", parent);
}

static void test_staggered_windows_do_not_cover_each_other(void) {
    uint32_t first = window_from_resource(staggerMain, ""), second;
    check_corner(first, 39, 1);
    call_trap(0xA915, 'V', "L", first);
    second = window_from_resource(staggerMain, "");
    check_corner(second, 59, 21);
    call_trap(0xA914, 'V', "L", second);
    call_trap(0xA914, 'V', "L", first);
}

int main(int argc, char **argv) {
    char menu_dump[1024];
    snprintf(menu_dump, sizeof menu_dump, "%s.menus", argc > 1 ? argv[1] : "dialog");
    if (argc < 2 || !write_script(argv[1], menu_dump)) {
        fprintf(stderr, "dialog tests: cannot write input script\n");
        return 2;
    }
    screen_w = 800;
    screen_h = 600;
    screen_fixed = true;
    rt_init(true, 1, NULL);
    uint32_t globals = mm_new_ptr(512) + 256;
    call_trap(0xA86E, 'V', "L", globals);
    call_trap(0xA912, 'V', "");
    call_trap(0xA930, 'V', "");
    call_trap(0xA97B, 'V', "L", 0);
    make_menu_bar();
    script_load(argc > 2 ? argv[2] : argv[1]);
    test_dialog_select();
    test_script_modifiers();
    test_dump_menus(menu_dump);
    test_standard_traps();
    test_get_menu_shares_the_loaded_menu();
    test_resource_menu_calls_take_their_arguments();
    test_hierarchical_menus();
    test_list_cells();
    test_closing_frees();
    test_only_disposing_a_dialog_frees_its_item_list();
    test_list_scroll_bar_follows_drawing();
    test_wide_list_scrolls_sideways();
    test_a_lone_list_bar_leaves_room_for_the_grow_box();
    test_text_scrolls();
    test_style_insert_adds_text_before_the_selection();
    test_activation_skips_windows_never_in_front();
    test_only_the_current_field_shows_a_caret();
    test_static_text_uses_the_font_of_the_dialog();
    test_only_colour_dialogs_have_a_colour_port();
    test_a_dialog_resource_has_a_colour_port_only_with_a_colour_table();
    test_resources_say_where_a_window_opens();
    test_centring_uses_the_room_of_a_hidden_menu_bar();
    test_a_window_opens_relative_to_its_parent();
    test_staggered_windows_do_not_cover_each_other();
    if (failures)
        fprintf(stderr, "dialog tests: %d failure(s)\n", failures);
    else
        printf("dialog tests: ok\n");
    return failures ? 1 : 0;
}
