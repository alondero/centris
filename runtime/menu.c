/* Menu Manager: MenuInfo handles, menu bar, pull-down tracking, key equivalents. */
#include "wm.h"

#define MAXMENUS 16
static uint32_t bar[MAXMENUS];
static int nbar;
/* Menus inserted with beforeID -1: not in the bar, but opened by an item of another menu. */
static uint32_t subs[MAXMENUS];
static int nsubs;
static int16_t hilited_id;

#define ITEM_H 16
#define BAR_FONT 0

/* MenuInfo: menuID(0) menuWidth(2) menuHeight(4) menuProc(6) enableFlags(10) title(14) items... */
static uint32_t mp(uint32_t m) { return deref(m); }
static int16_t menu_id(uint32_t m) { return (int16_t)RD16(mp(m)); }

static uint32_t item_ptr(uint32_t m, int item) {
    uint32_t p = mp(m) + 14;
    p += RD8(p) + 1;
    for (int i = 1; RD8(p); i++) {
        if (i == item) return p;
        p += RD8(p) + 1 + 4;
    }
    return 0;
}

static int count_items(uint32_t m) {
    uint32_t p = mp(m) + 14;
    p += RD8(p) + 1;
    int n = 0;
    while (RD8(p)) {
        n++;
        p += RD8(p) + 1 + 4;
    }
    return n;
}

static uint32_t menu_end(uint32_t m) {
    uint32_t p = mp(m) + 14;
    p += RD8(p) + 1;
    while (RD8(p)) p += RD8(p) + 1 + 4;
    return p;
}

static int item_enabled(uint32_t m, int item) {
    uint32_t f = RD32(mp(m) + 10);
    if (!(f & 1)) return 0;
    if (item > 31) return 1;
    return (f >> item) & 1;
}

static void item_text(uint32_t m, int item, char *out, int max) {
    uint32_t p = item_ptr(m, item);
    if (!p) { out[0] = 0; return; }
    pstr_to_c(p, out, max);
}

static int is_separator(uint32_t m, int item) {
    uint32_t p = item_ptr(m, item);
    return p && RD8(p) >= 1 && RD8(p + 1) == '-';
}

static void calc_size(uint32_t m) {
    int n = count_items(m), w = 0;
    for (int i = 1; i <= n; i++) {
        char t[256];
        item_text(m, i, t, sizeof t);
        uint32_t p = item_ptr(m, i);
        int face = RD8(p + RD8(p) + 1 + 3);
        int tw = text_width(BAR_FONT, 12, face, (const uint8_t *)t, (int)strlen(t)) + 40;
        if (RD8(p + RD8(p) + 1 + 1)) tw += 50;
        if (tw > w) w = tw;
    }
    WR16(mp(m) + 2, (uint16_t)(w < 60 ? 60 : w));
    WR16(mp(m) + 4, (uint16_t)(n * ITEM_H));
}

static uint32_t new_menu(int16_t id, const char *title) {
    int tl = (int)strlen(title);
    uint32_t m = mm_new_handle(14 + 1 + tl + 1);
    uint32_t p = mp(m);
    WR16(p, (uint16_t)id);
    WR32(p + 10, 0xFFFFFFFFu);
    c_to_pstr(title, p + 14);
    WR8(p + 14 + 1 + tl, 0);
    return m;
}

static void append_item(uint32_t m, const char *text, int icon, int key, int mark, int style, int enabled) {
    uint32_t off = menu_end(m) - mp(m);
    int tl = (int)strlen(text);
    int n = count_items(m) + 1;
    mm_set_handle_size(m, off + 1 + tl + 4 + 1);
    uint32_t p = mp(m) + off;
    c_to_pstr(text, p);
    WR8(p + 1 + tl, icon);
    WR8(p + 2 + tl, key);
    WR8(p + 3 + tl, mark);
    WR8(p + 4 + tl, style);
    WR8(p + 5 + tl, 0);
    if (n <= 31) {
        uint32_t f = RD32(mp(m) + 10);
        if (enabled) f |= 1u << n;
        else f &= ~(1u << n);
        WR32(mp(m) + 10, f);
    }
}

/* AppendMenu meta-character parsing: ; separates items, ^icon !mark <style /key (disabled */
static void append_meta(uint32_t m, const char *data) {
    const char *s = data;
    while (*s) {
        char text[256];
        int tl = 0, icon = 0, key = 0, mark = 0, style = 0, enabled = 1;
        while (*s && *s != ';' && *s != '\r') {
            char c = *s++;
            if (c == '^' && *s) icon = *s++;
            else if (c == '!' && *s) mark = (uint8_t)*s++;
            else if (c == '<' && *s) {
                char st = *s++;
                style |= st == 'B' ? 1 : st == 'I' ? 2 : st == 'U' ? 4 : st == 'O' ? 8 : st == 'S' ? 16 : 0;
            } else if (c == '/' && *s) key = (uint8_t)*s++;
            else if (c == '(') enabled = 0;
            else if (tl < 255) text[tl++] = c;
        }
        text[tl] = 0;
        if (tl && text[0] == '-') enabled = 0;
        append_item(m, text, icon, key, mark, style, enabled);
        if (*s) s++;
    }
    calc_size(m);
}

/* ---- native menu bar data ------------------------------------------------------------- */
/* The menus are shown by the native menu bar of the main window (plat_win32.c), which reads
 * them through these functions whenever it is rebuilt or a menu is opened. */
int menu_bar_count(void) { return nbar; }
uint32_t menu_bar_get(int index) { return index >= 0 && index < nbar ? bar[index] : 0; }
int16_t menu_get_id(uint32_t m) { return menu_id(m); }
void menu_get_title(uint32_t m, char *out, int max) { pstr_to_c(mp(m) + 14, out, max); }

static int find_bar_index(int16_t id) {
    for (int i = 0; i < nbar; i++)
        if (menu_id(bar[i]) == id) return i;
    return -1;
}

static int find_sub_index(int16_t id) {
    for (int i = 0; i < nsubs; i++)
        if (menu_id(subs[i]) == id) return i;
    return -1;
}

/* A key equivalent of $1B marks a hierarchical item, whose mark is then the submenu's ID; $1C..$1F
 * say something about the item's script or icon. */
#define HMENU_CMD 0x1B
static int item_key(uint32_t p) {
    int key = RD8(p + RD8(p) + 2);
    return key >= HMENU_CMD && key < 0x20 ? 0 : key;
}

void menu_item_state(uint32_t m, int item, MenuItemState *out) {
    memset(out, 0, sizeof *out);
    uint32_t p = item_ptr(m, item);
    if (!p && item) return;
    out->enabled = item_enabled(m, 0) && item_enabled(m, item);
    if (!item) return;
    out->separator = is_separator(m, item);
    out->key = item_key(p);
    int mark = RD8(p + RD8(p) + 3);
    if (RD8(p + RD8(p) + 2) == HMENU_CMD) {
        int i = find_sub_index((int16_t)mark);
        out->submenu = i >= 0 ? subs[i] : 0;
    } else {
        out->checked = mark != 0;
    }
}

/* The script command `dumpmenus`: the Mac's own menus, so it works in headless runs too. */
static void dump_menu(FILE *f, uint32_t m) {
    char text[256];
    int id = menu_id(m), n = count_items(m);
    menu_get_title(m, text, sizeof text);
    fprintf(f, "menu|id=%d|enabled=%d|title=%s\n", id, item_enabled(m, 0), text);
    for (int k = 1; k <= n; k++) {
        MenuItemState st;
        char key[2] = "";
        menu_item_state(m, k, &st);
        if (st.key > ' ' && st.key < 0x7F) key[0] = (char)st.key;
        item_text(m, k, text, sizeof text);
        fprintf(f, "item|menu=%d|item=%d|enabled=%d|checked=%d|key=%s|", id, k, st.enabled ? 1 : 0,
                st.checked ? 1 : 0, key);
        if (st.submenu) fprintf(f, "submenu=%d|", menu_id(st.submenu));
        fprintf(f, "text=%s\n", text);
    }
}
void menu_debug_dump(FILE *f) {
    for (int i = 0; i < nbar; i++) dump_menu(f, bar[i]);
    for (int i = 0; i < nsubs; i++) dump_menu(f, subs[i]);
}

static uint32_t menu_key(int ch) {
    if (ch >= 'A' && ch <= 'Z') ch += 32;
    for (int i = 0; i < nbar + nsubs; i++) {
        uint32_t m = i < nbar ? bar[i] : subs[i - nbar];
        int n = count_items(m);
        for (int k = 1; k <= n; k++) {
            uint32_t p = item_ptr(m, k);
            int key = item_key(p);
            if (key >= 'A' && key <= 'Z') key += 32;
            if (key && key == ch && item_enabled(m, k)) {
                if (i < nbar) hilited_id = menu_id(m);
                return ((uint32_t)(uint16_t)menu_id(m) << 16) | (uint32_t)k;
            }
        }
    }
    return 0;
}

/* A choice from the native menu bar reaches the game as a click in the menu bar. */
static uint32_t menu_select(Point start) {
    uint32_t r = wm_take_menu_choice(start);
    if (r && find_bar_index((int16_t)(r >> 16)) >= 0) hilited_id = (int16_t)(r >> 16);
    return r;
}

/* ---- traps ------------------------------------------------------------------------------------ */
/* A menu from a 'MENU' resource is that resource's handle: loading it again finds the same menu,
 * so a program may fetch a menu that is already in the bar and change it. */
uint32_t menu_load(int16_t id) {
    int was_loaded = rsrc_loaded_data(FOURCC('M', 'E', 'N', 'U'), id) != 0;
    uint32_t m = rsrc_get(FOURCC('M', 'E', 'N', 'U'), id);
    if (!m || !mp(m)) return 0;
    mm_set_state(m, mm_get_state(m) & ~0x40);
    if (!was_loaded || !RD16(mp(m) + 2)) calc_size(m);
    return m;
}

static uint32_t menu_bar_handle(void) {
    /* the menus of the bar, then, if there are submenus, a zero and the submenus */
    uint32_t h = mm_new_handle((uint32_t)(nsubs ? nbar + 1 + nsubs : nbar) * 4);
    uint32_t p = deref(h);
    for (int i = 0; i < nbar; i++) WR32(p + 4 * i, bar[i]);
    if (nsubs) WR32(p + 4 * nbar, 0);
    for (int i = 0; i < nsubs; i++) WR32(p + 4 * (nbar + 1 + i), subs[i]);
    return h;
}

void t_InitMenus(uint32_t op) { (void)op; nbar = nsubs = 0; hilited_id = 0; plat_menu_changed(); }
void t_GetMenu(uint32_t op) {
    (void)op;
    ret_l(menu_load(pop_w()));
}
void t_NewMenu(uint32_t op) {
    (void)op;
    uint32_t t = pop_l();
    int16_t id = pop_w();
    char title[256];
    pstr_to_c(t, title, sizeof title);
    ret_l(new_menu(id, title));
}
void t_AppendMenu(uint32_t op) {
    (void)op;
    uint32_t d = pop_l(), m = pop_l();
    char s[256];
    pstr_to_c(d, s, sizeof s);
    append_meta(m, s);
}
void t_InsertMenuItem(uint32_t op) {
    (void)op;
    int16_t after = pop_w();
    uint32_t d = pop_l(), m = pop_l();
    char s[256];
    pstr_to_c(d, s, sizeof s);
    /* insert by rebuilding: append to a temp menu then splice */
    int n = count_items(m);
    if (after >= n) { append_meta(m, s); return; }
    uint32_t tmp = new_menu(0, "");
    append_meta(tmp, s);
    uint32_t ins_at = item_ptr(m, after + 1) - mp(m);
    uint32_t tstart = mp(tmp) + 14 + 1 + RD8(mp(tmp) + 14);
    uint32_t tlen = menu_end(tmp) - tstart;
    uint32_t old = mm_handle_size(m);
    mm_set_handle_size(m, old + tlen);
    uint8_t *b = mem + mp(m);
    memmove(b + ins_at + tlen, b + ins_at, old - ins_at);
    memcpy(b + ins_at, mem + mp(tmp) + 14 + 1 + RD8(mp(tmp) + 14), tlen);
    uint32_t f = RD32(mp(m) + 10);
    int added = count_items(tmp);
    uint32_t low = f & ((2u << after) - 1);
    uint32_t high = (f & ~((2u << after) - 1)) << added;
    WR32(mp(m) + 10, low | high | (((1u << added) - 1) << (after + 1)));
    mm_dispose_handle(tmp);
    calc_size(m);
}
void t_DeleteMenuItem(uint32_t op) {
    (void)op;
    int16_t item = pop_w();
    uint32_t m = pop_l();
    uint32_t p = item_ptr(m, item);
    if (!p) return;
    uint32_t len = RD8(p) + 5, off = p - mp(m), size = mm_handle_size(m);
    memmove(mem + p, mem + p + len, size - off - len);
    mm_set_handle_size(m, size - len);
    uint32_t f = RD32(mp(m) + 10);
    uint32_t low = f & ((1u << item) - 1);
    WR32(mp(m) + 10, low | ((f >> 1) & ~((1u << item) - 1)));
    calc_size(m);
}
void t_AppendResMenu(uint32_t op) { (void)op; pop_l(); pop_l(); }
void t_InsertMenu(uint32_t op) {
    (void)op;
    int16_t before = pop_w();
    uint32_t m = pop_l();
    if (before == -1) {
        if (find_sub_index(menu_id(m)) < 0 && nsubs < MAXMENUS) subs[nsubs++] = m;
        plat_menu_changed();
        return;
    }
    if (find_bar_index(menu_id(m)) >= 0 || nbar >= MAXMENUS) return;
    int at = nbar;
    if (before) {
        int i = find_bar_index(before);
        if (i >= 0) at = i;
    }
    memmove(&bar[at + 1], &bar[at], sizeof(uint32_t) * (nbar - at));
    bar[at] = m;
    nbar++;
    plat_menu_changed();
}
void t_DeleteMenu(uint32_t op) {
    (void)op;
    int16_t id = pop_w();
    int i = find_sub_index(id);
    if (i >= 0) {
        memmove(&subs[i], &subs[i + 1], sizeof(uint32_t) * (nsubs - i - 1));
        nsubs--;
    } else {
        i = find_bar_index(id);
        if (i < 0) return;
        memmove(&bar[i], &bar[i + 1], sizeof(uint32_t) * (nbar - i - 1));
        nbar--;
    }
    plat_menu_changed();
}
void t_ClearMenuBar(uint32_t op) { (void)op; nbar = nsubs = 0; plat_menu_changed(); }
void t_DrawMenuBar(uint32_t op) { (void)op; plat_menu_changed(); wm_draw_menu_bar(); }
/* A Mac redraws the bar at the next event; here it is redrawn at once. */
void t_InvalMenuBar(uint32_t op) { t_DrawMenuBar(op); }
void t_HiliteMenu(uint32_t op) { (void)op; hilited_id = pop_w(); }
void t_FlashMenuBar(uint32_t op) { (void)op; pop_w(); }
void t_DisposeMenu(uint32_t op) {
    (void)op;
    uint32_t m = pop_l();
    if (!rsrc_release(m)) mm_dispose_handle(m);
}
void t_CalcMenuSize(uint32_t op) { (void)op; calc_size(pop_l()); }
void t_GetMenuHandle(uint32_t op) {
    (void)op;
    int16_t id = pop_w();
    int i = find_bar_index(id);
    int k = find_sub_index(id);
    ret_l(i >= 0 ? bar[i] : k >= 0 ? subs[k] : 0);
}
static void set_enable(uint32_t m, int item, int on) {
    if (rt_trace_traps) rt_log("  menu %d item %d %s", (int16_t)RD16(mp(m)), item, on ? "on" : "off");
    uint32_t f = RD32(mp(m) + 10);
    if (item > 31) return;
    if (on) f |= 1u << item;
    else f &= ~(1u << item);
    WR32(mp(m) + 10, f);
}
void t_EnableItem(uint32_t op) { (void)op; int16_t i = pop_w(); uint32_t m = pop_l(); set_enable(m, i, 1); if (!i) plat_menu_changed(); }
void t_DisableItem(uint32_t op) { (void)op; int16_t i = pop_w(); uint32_t m = pop_l(); set_enable(m, i, 0); if (!i) plat_menu_changed(); }
void t_CheckItem(uint32_t op) {
    (void)op;
    int on = pop_bool();
    int16_t i = pop_w();
    uint32_t p = item_ptr(pop_l(), i);
    if (p) WR8(p + RD8(p) + 3, on ? 0x12 : 0);
}
void t_SetItemMark(uint32_t op) {
    (void)op;
    int mk = pop_char();
    int16_t i = pop_w();
    uint32_t p = item_ptr(pop_l(), i);
    if (p) WR8(p + RD8(p) + 3, mk);
}
void t_GetItemMark(uint32_t op) {
    (void)op;
    uint32_t out = pop_l();
    int16_t i = pop_w();
    uint32_t p = item_ptr(pop_l(), i);
    WR16(out, p ? RD8(p + RD8(p) + 3) : 0);
}
void t_GetItemCmd(uint32_t op) {
    (void)op;
    uint32_t out = pop_l();
    int16_t i = pop_w();
    uint32_t p = item_ptr(pop_l(), i);
    WR16(out, p ? RD8(p + RD8(p) + 2) : 0);
}
void t_SetItemStyle(uint32_t op) {
    (void)op;
    int st = POP16() & 0xFF;
    int16_t i = pop_w();
    uint32_t p = item_ptr(pop_l(), i);
    if (p) WR8(p + RD8(p) + 4, st);
}
void t_GetMenuItemText(uint32_t op) {
    (void)op;
    uint32_t out = pop_l();
    int16_t i = pop_w();
    uint32_t p = item_ptr(pop_l(), i);
    if (p) memcpy(mem + out, mem + p, RD8(p) + 1);
    else WR8(out, 0);
}
void t_SetMenuItemText(uint32_t op) {
    (void)op;
    uint32_t s = pop_l();
    int16_t i = pop_w();
    uint32_t m = pop_l();
    uint32_t p = item_ptr(m, i);
    if (!p) return;
    int oldlen = RD8(p), newlen = RD8(s);
    uint32_t off = p - mp(m), size = mm_handle_size(m);
    uint8_t tail[4];
    memcpy(tail, mem + p + 1 + oldlen, 4);
    if (newlen > oldlen) mm_set_handle_size(m, size + newlen - oldlen);
    uint8_t *b = mem + mp(m);
    memmove(b + off + 1 + newlen + 4, b + off + 1 + oldlen + 4, size - off - 1 - oldlen - 4);
    if (newlen < oldlen) mm_set_handle_size(m, size + newlen - oldlen);
    b = mem + mp(m);
    memcpy(b + off, mem + s, newlen + 1);
    memcpy(b + off + 1 + newlen, tail, 4);
    calc_size(m);
}
void t_CountMItems(uint32_t op) { (void)op; ret_w((uint16_t)count_items(pop_l())); }
void t_MenuSelect(uint32_t op) { (void)op; Point p = pt_from_l(pop_l()); ret_l(menu_select(p)); }
void t_MenuKey(uint32_t op) { (void)op; int ch = pop_char(); ret_l(menu_key(ch)); }
void t_GetMenuBar(uint32_t op) { (void)op; ret_l(menu_bar_handle()); }
void t_GetNewMBar(uint32_t op) {
    (void)op;
    int16_t id = pop_w();
    uint32_t len;
    const uint8_t *d = rsrc_raw(FOURCC('M', 'B', 'A', 'R'), id, &len);
    if (!d || len < 2) { ret_l(0); return; }
    int count = ((int)d[0] << 8) | d[1];
    if (count < 0 || 2 + 2 * count > (int)len) count = ((int)len - 2) / 2;
    nbar = nsubs = 0;
    hilited_id = 0;
    for (int i = 0; i < count && nbar < MAXMENUS; i++) {
        int16_t mid = (int16_t)(((uint16_t)d[2 + 2 * i] << 8) | d[3 + 2 * i]);
        uint32_t mh = menu_load(mid);
        if (mh) bar[nbar++] = mh;
    }
    plat_menu_changed();
    ret_l(menu_bar_handle());
}
void t_SetMenuBar(uint32_t op) {
    (void)op;
    uint32_t ml = pop_l();
    nbar = nsubs = 0;
    hilited_id = 0;
    if (ml && deref(ml)) {
        uint32_t count = mm_handle_size(ml) / 4;
        uint32_t p = deref(ml);
        int in_bar = 1;
        for (uint32_t i = 0; i < count; i++) {
            uint32_t mh = RD32(p + 4 * i);
            if (!mh) in_bar = 0;
            else if (in_bar && nbar < MAXMENUS) bar[nbar++] = mh;
            else if (!in_bar && nsubs < MAXMENUS) subs[nsubs++] = mh;
        }
    }
    plat_menu_changed();
}

void menu_register(void) {
    TB(0xA930, t_InitMenus);
    TB(0xA9BF, t_GetMenu);
    TB(0xA931, t_NewMenu);
    TB(0xA933, t_AppendMenu);
    TB(0xA826, t_InsertMenuItem);
    TB(0xA952, t_DeleteMenuItem);
    TB(0xA94D, t_AppendResMenu);
    TB(0xA951, t_AppendResMenu);
    TB(0xA935, t_InsertMenu);
    TB(0xA936, t_DeleteMenu);
    TB(0xA934, t_ClearMenuBar);
    TB(0xA937, t_DrawMenuBar);
    TB(0xA81D, t_InvalMenuBar);
    TB(0xA938, t_HiliteMenu);
    TB(0xA94C, t_FlashMenuBar);
    TB(0xA932, t_DisposeMenu);
    TB(0xA948, t_CalcMenuSize);
    TB(0xA949, t_GetMenuHandle);
    TB(0xA939, t_EnableItem);
    TB(0xA93A, t_DisableItem);
    TB(0xA945, t_CheckItem);
    TB(0xA944, t_SetItemMark);
    TB(0xA943, t_GetItemMark);
    TB(0xA942, t_SetItemStyle);
    TB(0xA946, t_GetMenuItemText);
    TB(0xA947, t_SetMenuItemText);
    TB(0xA84E, t_GetItemCmd);
    TB(0xA950, t_CountMItems);
    TB(0xA93D, t_MenuSelect);
    TB(0xA93E, t_MenuKey);
    TB(0xA93C, t_SetMenuBar);
    TB(0xA93B, t_GetMenuBar);
    TB(0xA9C0, t_GetNewMBar);
}

/* ---- popup menus ------------------------------------------------------------------------------ */
int menu_count_items(uint32_t m) { return count_items(m); }
void menu_item_text(uint32_t m, int item, char *out, int max) { item_text(m, item, out, max); }

/* A pop-up menu drops down from its control as a Windows list does, never covering it. Releasing
 * the press on an item picks it; releasing anywhere else leaves the list open for a click, which
 * picks the item under it, or nothing if it lands elsewhere or Escape is pressed. Headless runs
 * lay the list out below the control with ITEM_H rows. */
int menu_popup_select(uint32_t m, Rect control, int cur) {
    int item = plat_popup_menu(m, control, cur);
    if (item >= 0) return item;
    calc_size(m);
    int n = count_items(m);
    int w = (int16_t)RD16(mp(m) + 2) + 2;
    if (w < control.right - control.left) w = control.right - control.left;
    int top = control.bottom + 1;
    if (top + n * ITEM_H + 1 > SCREEN_H) top = control.top - 1 - n * ITEM_H;
    Rect list = mkrect(top, control.left, top + n * ITEM_H, control.left + w);
    while (plat_button()) wm_track_pump();
    Point p = plat_mouse();
    if (!pt_in_rect(p, list)) {
        HostEvent e;
        for (;;) {
            if (plat_next_event(&e, 1)) {
                if (e.what == evMouseDown) break;
                if (e.what == evKeyDown && (e.message & 0xFF) == 0x1B) return 0;
                continue;
            }
            wm_track_pump();
        }
        while (plat_button()) wm_track_pump();
        p = plat_mouse();
        if (!pt_in_rect(p, list)) return 0;
    }
    item = (p.v - top) / ITEM_H + 1;
    return item <= n && item_enabled(m, item) && !is_separator(m, item) ? item : 0;
}

/* ---- PopUpMenuSelect ------------------------------------------------------------------------- */
/* A pop-up menu is shown on a screen-sized overlay copied from the current screen. Standard
 * menus are drawn by the runtime; custom 68k 'MDEF' resources are recompiled and called with
 * the Menu Manager messages (mSizeMsg, mPopUpMsg, mDrawMsg, mChooseMsg). */
enum { mDrawMsg = 0, mChooseMsg = 1, mSizeMsg = 2, mPopUpMsg = 3 };

static uint32_t overlay_begin(int *ok) {
    *ok = 0;
    wm_overlay_hide();
    uint32_t rectp = mm_new_ptr(8), outp = mm_new_ptr(4);
    if (!rectp || !outp) {
        if (rectp) mm_dispose_ptr(rectp);
        if (outp) mm_dispose_ptr(outp);
        return 0;
    }
    wr_rect(rectp, mkrect(0, 0, SCREEN_H, SCREEN_W));
    int depth = display_depth();
    uint32_t ctab = depth <= 8 ? qd_display_ctab() : 0;
    int16_t err = qd_new_gworld(outp, depth, rectp, ctab, 0, 0);
    uint32_t port = RD32(outp);
    mm_dispose_ptr(rectp);
    mm_dispose_ptr(outp);
    if (err || !port) return 0;
    Surface s = port_surface(port);
    for (int y = 0; y < SCREEN_H; y++)
        for (int x = 0; x < SCREEN_W; x++) {
            uint32_t rgb = wm_screen_pixel(x, y) & 0xFFFFFF;
            qd_surface_put_raw(&s, x - s.bounds.left, y - s.bounds.top,
                               qd_rgb_to_raw(s.depth, s.ctab, rgb));
        }
    wm_overlay_show(&s);
    wm_overlay_dirty();
    *ok = 1;
    return port;
}

static void overlay_end(uint32_t saved_port, uint32_t port) {
    qd_set_port(saved_port);
    wm_overlay_hide();
    wm_overlay_dirty();
    if (port) qd_dispose_gworld(port);
}

typedef struct {
    void *ctx;
    int (*update)(void *ctx, Point p);
} PopupTrack;

static int popup_track(PopupTrack *t) {
    if (!plat_button()) {
        /* A scripted click delivers its mouse-down and mouse-up together: if the release that
         * belongs to the click is still queued, it ends the menu as soon as it opens. */
        if (ev_popup_take_mouse_up()) {
            return t->update(t->ctx, plat_mouse());
        }
        /* Opened without a press in progress: keep the menu up until the next click or Escape. */
        while (!plat_button()) {
            if (ev_popup_take_escape()) return 0;
            if (ev_popup_take_mouse_down()) break;
            wm_track_pump();
        }
    }
    for (;;) {
        t->update(t->ctx, plat_mouse());
        if (ev_popup_take_escape()) return 0;
        if (!plat_button()) {
            ev_popup_take_mouse_up();
            return t->update(t->ctx, plat_mouse());
        }
        wm_track_pump();
        if (ev_popup_take_mouse_up()) return t->update(t->ctx, plat_mouse());
    }
}

/* ---- standard menu drawing and tracking ------------------------------------------------------- */
typedef struct {
    uint32_t menu;
    int n, hover;
    Rect list;
} StdPopup;

static void std_draw(StdPopup *s, uint32_t port) {
    DrawCtx c;
    ctx_from_port(&c, port);
    ctx_solid_rect(&c, s->list, 0xFFFFFF);
    ctx_frame_rect(&c, s->list, 1, 1, 0x000000);
    for (int i = 1; i <= s->n; i++) {
        int y = s->list.top + 1 + (i - 1) * ITEM_H;
        Rect row = mkrect(y, s->list.left + 1, y + ITEM_H, s->list.right - 1);
        if (is_separator(s->menu, i)) {
            ctx_solid_rect(&c, mkrect(y + 7, s->list.left + 6, y + 8, s->list.right - 6), 0x808080);
            continue;
        }
        int enabled = item_enabled(s->menu, i);
        int hi = i == s->hover && enabled;
        uint32_t fg = enabled ? 0x000000 : 0x808080;
        uint32_t bg = 0xFFFFFF;
        if (hi) {
            bg = 0x000000;
            fg = 0xFFFFFF;
            ctx_solid_rect(&c, row, bg);
        }
        c.fg = fg;
        c.bk = bg;
        uint32_t p = item_ptr(s->menu, i);
        if (p && RD8(p + RD8(p) + 3))
            ctx_solid_rect(&c, mkrect(y + 5, s->list.left + 8, y + 10, s->list.left + 13), fg);
        char text[256];
        item_text(s->menu, i, text, sizeof text);
        ctx_draw_text(&c, s->list.left + 18, y + 13, (const uint8_t *)text, (int)strlen(text),
                      BAR_FONT, 12, 0, 0);
    }
    ctx_free(&c);
}

static int std_item_at(StdPopup *s, Point p) {
    if (p.v < s->list.top + 1 || p.v >= s->list.bottom - 1) return 0;
    if (p.h < s->list.left + 1 || p.h >= s->list.right - 1) return 0;
    int row = (p.v - (s->list.top + 1)) / ITEM_H;
    if (row < 0 || row >= s->n) return 0;
    int item = row + 1;
    if (is_separator(s->menu, item) || !item_enabled(s->menu, item)) return 0;
    return item;
}

static int std_update(void *ctx, Point p) {
    StdPopup *s = (StdPopup *)ctx;
    int item = std_item_at(s, p);
    if (item != s->hover) {
        s->hover = item;
        std_draw(s, qd_port());
        wm_overlay_dirty();
    }
    return s->hover;
}

static int popup_standard(uint32_t m, int top, int left, int init) {
    calc_size(m);
    int n = count_items(m);
    if (n <= 0) return 0;
    int sel = init > 0 ? init : 1;
    if (sel > n) sel = n;
    int w = (int16_t)RD16(mp(m) + 2);
    if (w < 40) w = 60;
    int lh = n * ITEM_H + 2;
    Rect list = mkrect(top - 1 - (sel - 1) * ITEM_H, left - 1,
                       top - 1 - (sel - 1) * ITEM_H + lh, left - 1 + w);
    int ok = 0;
    uint32_t saved = qd_port();
    uint32_t port = overlay_begin(&ok);
    if (!ok) {
        wm_overlay_hide();
        return 0;
    }
    qd_set_port(port);
    StdPopup s = {m, n, sel, list};
    std_draw(&s, port);
    wm_overlay_dirty();
    PopupTrack t = {&s, std_update};
    int result = popup_track(&t);
    overlay_end(saved, port);
    return result > 0 ? result : 0;
}

/* ---- custom MDEF menus ------------------------------------------------------------------------ */
static uint32_t mdef_entry(uint32_t m) {
    uint32_t proc = RD32(mp(m) + 6);
    if (!proc) return 0;
    uint32_t type = 0;
    int16_t id = 0;
    if (!rsrc_info_by_handle(proc, &type, &id) || type != FOURCC('M', 'D', 'E', 'F')) return 0;
    for (int i = 0; i < rt_mdef_count; i++)
        if (rt_mdefs[i].id == id) return rt_mdefs[i].base;
    return 0;
}

static void mdef_call(uint32_t entry, int msg, uint32_t menu, uint32_t rectp, uint32_t hit,
                      uint32_t whichp) {
    guest_call(rt_def_code(entry), 'V', "WLLLL", (uint32_t)(uint16_t)msg, menu, rectp, hit, whichp);
}

typedef struct {
    uint32_t menu, entry, rectp, whichp;
    int which;
} MDefPopup;

static int mdef_update(void *ctx, Point p) {
    MDefPopup *s = (MDefPopup *)ctx;
    WR16(s->whichp, (uint16_t)s->which);
    mdef_call(s->entry, mChooseMsg, s->menu, s->rectp, pt_to_l(p), s->whichp);
    int w = (int16_t)RD16(s->whichp);
    if (w != s->which) {
        s->which = w;
        wm_overlay_dirty();
    }
    return s->which;
}

static int popup_mdef(uint32_t m, uint32_t entry, int top, int left, int init) {
    int ok = 0;
    uint32_t saved = qd_port();
    uint32_t port = overlay_begin(&ok);
    if (!ok) {
        wm_overlay_hide();
        return 0;
    }
    uint32_t rectp = mm_new_ptr(8), whichp = mm_new_ptr(2);
    if (!rectp || !whichp) {
        if (rectp) mm_dispose_ptr(rectp);
        if (whichp) mm_dispose_ptr(whichp);
        overlay_end(saved, port);
        return 0;
    }
    qd_set_port(port);
    int sel = init > 0 ? init : 1;
    wr_rect(rectp, mkrect(0, 0, 0, 0));
    WR16(whichp, (uint16_t)sel);
    mdef_call(entry, mSizeMsg, m, rectp, 0, whichp);
    uint32_t hit = ((uint32_t)(uint16_t)left << 16) | (uint16_t)top;
    WR16(whichp, (uint16_t)sel);
    mdef_call(entry, mPopUpMsg, m, rectp, hit, whichp);
    mdef_call(entry, mDrawMsg, m, rectp, 0, whichp);
    wm_overlay_dirty();
    MDefPopup s = {m, entry, rectp, whichp, 0};
    WR16(whichp, 0);
    PopupTrack t = {&s, mdef_update};
    int result = popup_track(&t);
    mm_dispose_ptr(rectp);
    mm_dispose_ptr(whichp);
    overlay_end(saved, port);
    return result > 0 ? result : 0;
}

/* A custom menu whose definition procedure is not available (for example a PowerPC program
 * with a 68k MDEF) still shows a popup frame and can be dismissed, instead of leaving the icon
 * unresponsive. */
typedef struct { Rect box; } FallbackPopup;

static int fallback_update(void *ctx, Point p) {
    FallbackPopup *s = (FallbackPopup *)ctx;
    return pt_in_rect(p, s->box) ? 1 : 0;
}

static int popup_fallback(uint32_t m, int top, int left) {
    int ok = 0;
    uint32_t saved = qd_port();
    uint32_t port = overlay_begin(&ok);
    if (!ok) {
        wm_overlay_hide();
        return 0;
    }
    qd_set_port(port);
    int w = (int16_t)RD16(mp(m) + 2);
    int h = (int16_t)RD16(mp(m) + 4);
    if (w < 40 || w > SCREEN_W) w = 80;
    if (h < ITEM_H || h > SCREEN_H) h = ITEM_H + 2;
    Rect box = mkrect(top, left, top + h, left + w);
    DrawCtx c;
    ctx_from_port(&c, port);
    ctx_solid_rect(&c, box, 0xFFFFFF);
    ctx_frame_rect(&c, box, 1, 1, 0x000000);
    ctx_free(&c);
    wm_overlay_dirty();
    FallbackPopup s = {box};
    PopupTrack t = {&s, fallback_update};
    popup_track(&t);
    overlay_end(saved, port);
    return 0;
}

int menu_popup_select_at(uint32_t m, int top, int left, int item) {
    if (!m || !deref(m)) return 0;
    uint32_t entry = mdef_entry(m);
    if (entry) return popup_mdef(m, entry, top, left, item);
    if (RD32(mp(m) + 6)) {
        if (count_items(m) > 0) return popup_standard(m, top, left, item);
        return popup_fallback(m, top, left);
    }
    return popup_standard(m, top, left, item);
}
