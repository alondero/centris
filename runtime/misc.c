#include <time.h>
#include "wm.h"

int trap_is_registered(uint32_t op);

#define LM_UTableBase 0x11C
#define LM_UnitNtryCnt 0x1D2
#define LM_ScrapSize 0x960
#define LM_ScrapHandle 0x964
#define LM_ScrapCount 0x968
#define UNIT_ENTRIES 48

#define DCE_DRIVER 0
#define DCE_FLAGS 4
#define DCE_REFNUM 24
#define DCE_WINDOW 30
#define DCE_DELAY 34
#define DCE_EMASK 36
#define DCE_SIZE 52

enum { accEvent = 64, accRun = 65, accCursor = 66, accMenu = 67, accUndo = 68 };

#define FAKE_TB_BASE 0xFE0000u
#define FAKE_OS_BASE 0xFD0000u
#define HFS_TRAP_BIT 0x0200u
#define UNIMPLEMENTED_TRAP 0xA89Fu

void t_GetTrapAddress(uint32_t op) {
    uint32_t n = D(0) & 0xFFFF;
    int tool;
    if (op & 0x0200) tool = (op & 0x0400) != 0;
    else tool = (n & 0x0800) || (n & 0x3FF) >= 0x50;
    uint32_t full = tool ? (0xA800 | (n & 0x3FF)) : (0xA000 | (n & 0xFF));
    if (!trap_is_registered(tool ? full : full | HFS_TRAP_BIT)) {
        full = UNIMPLEMENTED_TRAP;
        tool = 1;
    }
    A(0) = tool ? FAKE_TB_BASE + 2 * (full & 0x3FF) : FAKE_OS_BASE + 2 * (full & 0xFF);
    D(0) = 0;
}

uint32_t trap_at_address(uint32_t address) {
    if (address >= FAKE_TB_BASE && address < FAKE_TB_BASE + 2 * 0x400) return 0xA800 | (address - FAKE_TB_BASE) / 2;
    if (address < FAKE_OS_BASE || address >= FAKE_OS_BASE + 2 * 0x100) return 0;
    uint32_t op = 0xA000 | (address - FAKE_OS_BASE) / 2;
    return trap_is_registered(op) ? op : op | HFS_TRAP_BIT;
}

void t_SetTrapAddress(uint32_t op) { (void)op; D(0) = 0; }
void t_StripAddress(uint32_t op) { (void)op; D(0) &= RD8(LM_MMU32Bit) ? 0xFFFFFFFFu : ADDR_MASK_24; }
void t_CacheFlush(uint32_t op) { (void)op; D(0) = 0; }

static uint32_t unit_table(void) {
    uint32_t t = RD32(LM_UTableBase);
    if (!t) {
        t = sys_alloc(4 * UNIT_ENTRIES);
        WR32(LM_UTableBase, t);
        WR16(LM_UnitNtryCnt, UNIT_ENTRIES);
    }
    return t;
}

void t_DrvrInstall(uint32_t op) {
    (void)op;
    int16_t ref = (int16_t)D(0);
    int unit = ~ref;
    if (unit < 0 || unit >= UNIT_ENTRIES) {
        D(0) = (uint32_t)-21;
        return;
    }
    uint32_t dce = mm_new_handle(DCE_SIZE);
    memset(mem + deref(dce), 0, DCE_SIZE);
    WR16(deref(dce) + DCE_REFNUM, (uint16_t)ref);
    WR32(unit_table() + 4 * unit, dce);
    A(0) = dce;
    D(0) = 0;
}

static uint32_t dce_for_window(uint32_t w) {
    if (!w) return 0;
    int16_t kind = (int16_t)RD16(w + W_KIND);
    if (kind >= 0) return 0;
    int unit = ~kind;
    if (unit >= UNIT_ENTRIES) return 0;
    uint32_t h = RD32(unit_table() + 4 * unit);
    return h ? deref(h) : 0;
}

static void driver_control(uint32_t dce, int code, uint32_t param) {
#if RT_CPU_PPC
    (void)dce; (void)code; (void)param;
#else
    uint32_t drv = RD32(dce + DCE_DRIVER);
    if (RD8(dce + DCE_FLAGS + 1) & 0x40) drv = deref(drv);
    if (!drv) return;
    uint32_t entry = drv + RD16(drv + 12);
    if (RD16(entry) == 0x4EF9) entry = RD32(entry + 2);
    static uint32_t pb;
    if (!pb) pb = sys_alloc(64);
    memset(mem + pb, 0, 64);
    WR16(pb + 6, 0xA004);
    WR16(pb + 24, RD16(dce + DCE_REFNUM));
    WR16(pb + 26, (uint16_t)code);
    WR32(pb + 28, param);
    CPU saved = cpu;
    A(0) = pb;
    A(1) = dce;
    call68k(entry);
    cpu = saved;
#endif
}

int drvr_window_event(uint32_t w, uint32_t ev) {
    uint32_t dce = dce_for_window(w);
    if (!dce) return 0;
    driver_control(dce, accEvent, ev);
    return 1;
}

void t_SystemEvent(uint32_t op) {
    (void)op;
    uint32_t ev = pop_l();
    int what = (int16_t)RD16(ev);
    uint32_t w = 0;
    switch (what) {
    case evKeyDown:
    case evAutoKey:
    case evKeyUp:
        if (RD16(ev + 14) & modCmdKey) break;
        w = wm_front();
        break;
    case evUpdate:
    case evActivate:
        w = RD32(ev + 2);
        break;
    }
    uint32_t dce = dce_for_window(w);
    if (dce && (RD16(dce + DCE_EMASK) & (1 << what))) {
        driver_control(dce, accEvent, ev);
        ret_bool(1);
        return;
    }
    ret_bool(0);
}

void t_SystemClick(uint32_t op) {
    (void)op;
    uint32_t w = pop_l(), ev = pop_l();
    uint32_t dce = dce_for_window(w);
    if (!dce) return;
    Point where = rd_pt(ev + 10);
    uint32_t hit;
    int part = wm_find_part(where, &hit);
    if (part == inDrag) {
        wm_drag(w, where);
    } else if (part == inGoAway) {
        wm_track_goaway(w);
    } else if (part == inContent || part == inGrow) {
        if (wm_front() != w) wm_select(w);
        else driver_control(dce, accEvent, ev);
    }
}

void t_SystemTask(uint32_t op) {
    (void)op;
    plat_pump(0);
    sound_idle();
    uint32_t t = unit_table();
    for (int u = 0; u < UNIT_ENTRIES; u++) {
        uint32_t h = RD32(t + 4 * u);
        if (!h) continue;
        uint32_t dce = deref(h);
        if (!(RD16(dce + DCE_FLAGS) & 0x2000)) continue;
        uint32_t now = plat_ticks(), due = RD32(dce + 26) + RD16(dce + DCE_DELAY);
        if (now >= due) {
            WR32(dce + 26, now);
            driver_control(dce, accRun, 0);
        }
    }
}

void t_SystemEdit(uint32_t op) {
    (void)op;
    int16_t cmd = pop_w();
    uint32_t dce = dce_for_window(wm_front());
    if (!dce) { ret_bool(0); return; }
    driver_control(dce, accUndo + cmd, 0);
    ret_bool(1);
}

void t_OpenDeskAcc(uint32_t op) { (void)op; pop_l(); ret_w(0); }
void t_CloseDeskAcc(uint32_t op) { (void)op; pop_w(); }

enum { noTypeErr = -102 };

static uint32_t scrap(void) {
    uint32_t h = RD32(LM_ScrapHandle);
    if (!h) {
        h = mm_new_handle(0);
        WR32(LM_ScrapHandle, h);
    }
    return h;
}

void t_ZeroScrap(uint32_t op) {
    (void)op;
    mm_set_handle_size(scrap(), 0);
    WR32(LM_ScrapSize, 0);
    WR16(LM_ScrapCount, (uint16_t)(RD16(LM_ScrapCount) + 1));
    ret_l(0);
}

static char *published_text;
static int published_length;

static void publish_text(uint32_t text, uint32_t length) {
    free(published_text);
    plat_clipboard_set((const char *)mem + text, (int)length);
    published_length = plat_clipboard_get(&published_text);
}

static bool clipboard_replaced(void) {
    char *text = NULL;
    int n = plat_clipboard_get(&text);
    bool replaced = n > 0 && (n != published_length || memcmp(text, published_text, (size_t)n));
    free(text);
    return replaced;
}

void t_PutScrap(uint32_t op) {
    (void)op;
    uint32_t src = pop_l(), type = pop_l(), len = pop_l();
    uint32_t h = scrap(), old = mm_handle_size(h);
    mm_set_handle_size(h, old + 8 + len + (len & 1));
    uint32_t p = deref(h) + old;
    WR32(p, type);
    WR32(p + 4, len);
    memcpy(mem + p + 8, mem + src, len);
    WR32(LM_ScrapSize, mm_handle_size(h));
    if (type == FOURCC('T', 'E', 'X', 'T')) publish_text(src, len);
    ret_l(0);
}

void t_GetScrap(uint32_t op) {
    (void)op;
    uint32_t offp = pop_l(), type = pop_l(), dst = pop_l();
    if (type == FOURCC('T', 'E', 'X', 'T')) {
        char *text = NULL;
        int n = plat_clipboard_get(&text);
        if (n > 0) {
            if (dst) {
                mm_set_handle_size(dst, n);
                memcpy(mem + deref(dst), text, n);
            }
            free(text);
            WR32(offp, 0);
            ret_l((uint32_t)n);
            return;
        }
        free(text);
    }
    if (type == FOURCC('s', 't', 'y', 'l') && clipboard_replaced()) { ret_l((uint32_t)noTypeErr); return; }
    uint32_t h = scrap(), size = mm_handle_size(h), p = 0;
    while (p + 8 <= size) {
        uint32_t t = RD32(deref(h) + p), len = RD32(deref(h) + p + 4);
        if (t == type) {
            if (dst) {
                mm_set_handle_size(dst, len);
                memcpy(mem + deref(dst), mem + deref(h) + p + 8, len);
            }
            WR32(offp, p + 8);
            ret_l(len);
            return;
        }
        p += 8 + len + (len & 1);
    }
    ret_l((uint32_t)noTypeErr);
}

static const uint16_t arrow_data[16] = {
    0x0000, 0x4000, 0x6000, 0x7000, 0x7800, 0x7C00, 0x7E00, 0x7F00,
    0x7F80, 0x7FC0, 0x7FE0, 0x7FF0, 0x7800, 0x6C00, 0x4600, 0x0700};
static const uint16_t arrow_mask[16] = {
    0xC000, 0xE000, 0xF000, 0xF800, 0xFC00, 0xFE00, 0xFF00, 0xFF80,
    0xFFC0, 0xFFE0, 0xFFF0, 0xFFF8, 0xFC00, 0xEE00, 0xC700, 0x0780};

static const uint16_t ibeam_data[16] = {
    0x03C0, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180,
    0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x03C0};
static const uint16_t ibeam_mask[16] = {
    0x07E0, 0x03C0, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180,
    0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x03C0, 0x07E0};
static const uint16_t cross_data[16] = {
    0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0xFFFF,
    0xFFFF, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180};
static const uint16_t cross_mask[16] = {
    0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0xFFFF,
    0xFFFF, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180};
static const uint16_t plus_data[16] = {
    0x0000, 0x0000, 0x03C0, 0x03C0, 0x03C0, 0x03C0, 0x3FFC, 0x3FFC,
    0x3FFC, 0x3FFC, 0x03C0, 0x03C0, 0x03C0, 0x03C0, 0x0000, 0x0000};
static const uint16_t plus_mask[16] = {
    0x0000, 0x0000, 0x03C0, 0x03C0, 0x03C0, 0x03C0, 0x3FFC, 0x3FFC,
    0x3FFC, 0x3FFC, 0x03C0, 0x03C0, 0x03C0, 0x03C0, 0x0000, 0x0000};
static const uint16_t watch_data[16] = {
    0x0180, 0x0180, 0x07E0, 0x0C30, 0x1998, 0x318C, 0x318C, 0x318C,
    0x31EC, 0x300C, 0x1818, 0x1818, 0x0C30, 0x07E0, 0x0180, 0x0180};
static const uint16_t watch_mask[16] = {
    0x0180, 0x0180, 0x07E0, 0x0FF0, 0x1FF8, 0x3FFC, 0x3FFC, 0x3FFC,
    0x3FFC, 0x3FFC, 0x1FF8, 0x1FF8, 0x0FF0, 0x07E0, 0x0180, 0x0180};

typedef struct {
    int16_t id;
    const uint16_t *data;
    const uint16_t *mask;
    Point hot;
} SysCursor;

static const SysCursor sys_cursors[] = {
    {1, ibeam_data, ibeam_mask, {8, 8}},   /* iBeamCursor */
    {2, cross_data, cross_mask, {8, 8}},   /* crossCursor */
    {3, plus_data, plus_mask, {8, 8}},     /* plusCursor */
    {4, watch_data, watch_mask, {8, 8}},   /* watchCursor */
};
#define SYS_CURSOR_COUNT (int)(sizeof(sys_cursors) / sizeof(sys_cursors[0]))

static uint32_t curl_handle;
static uint32_t curl_arrow_handle;
static uint32_t curl_sys_handles[SYS_CURSOR_COUNT];
static int curl_level;            /* 0 visible; positive = hidden that many times */
static int curl_obscured;
static Point curl_last_mouse;
static uint32_t curl_ccursor;

static void curl_write_data(uint32_t p, const uint16_t *data, const uint16_t *mask, Point hot) {
    memset(mem + p, 0, 68);
    for (int i = 0; i < 16; i++) {
        WR16(p + i * 2, data[i]);
        WR16(p + 32 + i * 2, mask[i]);
    }
    wr_pt(p + 64, hot);
}

void qd_write_arrow_cursor(uint32_t p) {
    curl_write_data(p, arrow_data, arrow_mask, (Point){1, 1});
}

static uint32_t curl_builtin_handle(int16_t id) {
    if (id == 128) {
        if (!curl_arrow_handle || !deref(curl_arrow_handle)) {
            curl_arrow_handle = mm_new_handle(68);
            if (curl_arrow_handle && deref(curl_arrow_handle)) qd_write_arrow_cursor(deref(curl_arrow_handle));
        }
        return curl_arrow_handle;
    }
    for (int i = 0; i < SYS_CURSOR_COUNT; i++) {
        if (sys_cursors[i].id != id) continue;
        if (!curl_sys_handles[i] || !deref(curl_sys_handles[i])) {
            curl_sys_handles[i] = mm_new_handle(68);
            if (curl_sys_handles[i] && deref(curl_sys_handles[i]))
                curl_write_data(deref(curl_sys_handles[i]), sys_cursors[i].data,
                                sys_cursors[i].mask, sys_cursors[i].hot);
        }
        return curl_sys_handles[i];
    }
    return 0;
}

int qd_cursor_system_id(uint32_t cursor) {
    uint16_t rows[32];
    for (int i = 0; i < 32; i++) rows[i] = RD16(cursor + 2 * i);
    if (!memcmp(rows, arrow_data, 32) && !memcmp(rows + 16, arrow_mask, 32)) return SYSTEM_ARROW;
    for (int i = 0; i < SYS_CURSOR_COUNT; i++)
        if (!memcmp(rows, sys_cursors[i].data, 32) && !memcmp(rows + 16, sys_cursors[i].mask, 32)) return sys_cursors[i].id;
    return 0;
}

static uint32_t curl_ensure(void) {
    if (!curl_handle || !deref(curl_handle)) {
        curl_handle = mm_new_handle(68);
        if (curl_handle && deref(curl_handle)) qd_write_arrow_cursor(deref(curl_handle));
    }
    return curl_handle;
}

static void curl_refresh(void) {
    Point m = plat_mouse();
    if (curl_obscured && (m.h != curl_last_mouse.h || m.v != curl_last_mouse.v)) curl_obscured = 0;
    curl_last_mouse = m;
    WR32(LM_TheCrsr, curl_handle);
    Rect r = mkrect(0, 0, 0, 0);
    if (curl_level <= 0 && !curl_obscured && curl_handle && deref(curl_handle)) {
        Point hot = rd_pt(deref(curl_handle) + 64);
        if (curl_ccursor && deref(curl_ccursor) && mm_handle_size(curl_ccursor) >= 88) {
            /* CCrsr hot spot: offset 84 (after crsr1Data and crsrMask). */
            Point chot = rd_pt(deref(curl_ccursor) + 84);
            if (chot.h >= 0 && chot.h < 16 && chot.v >= 0 && chot.v < 16) hot = chot;
        }
        r = mkrect(m.v - hot.v, m.h - hot.h, m.v - hot.v + 16, m.h - hot.h + 16);
    }
    wr_rect(LM_CrsrRect, r);
}

void t_InitCursor(uint32_t op) {
    (void)op;
    curl_ensure();
    if (curl_handle && deref(curl_handle)) qd_write_arrow_cursor(deref(curl_handle));
    curl_level = 0;
    curl_obscured = 0;
    curl_ccursor = 0;
    curl_refresh();
}
void t_SetCursor(uint32_t op) {
    (void)op;
    uint32_t src = pop_l();
    curl_ensure();
    uint32_t p = curl_handle ? deref(curl_handle) : 0;
    if (p) {
        if (src) for (int i = 0; i < 68; i++) WR8(p + (uint32_t)i, RD8(src + (uint32_t)i));
        curl_ccursor = 0;
    }
    curl_refresh();
}
void t_HideCursor(uint32_t op) {
    (void)op;
    if (curl_level < 32767) curl_level++;
    curl_ensure();
    curl_refresh();
}
void t_ShowCursor(uint32_t op) {
    (void)op;
    if (curl_level > 0) curl_level--;
    curl_ensure();
    curl_refresh();
}
void t_ObscureCursor(uint32_t op) {
    (void)op;
    curl_ensure();
    curl_last_mouse = plat_mouse();
    curl_obscured = 1;
    curl_refresh();
}
void t_ShieldCursor(uint32_t op) {
    (void)op;
    (void)pop_l(); /* offset */
    (void)pop_l(); /* shield rect */
    curl_ensure();
    curl_refresh();
}
uint32_t qd_cursor_handle(void) {
    curl_ensure();
    curl_refresh();
    return curl_handle;
}
uint32_t qd_cursor_alloc(void) {
    curl_ensure();
    WR32(LM_TheCrsr, curl_handle);
    curl_refresh();
    return curl_handle;
}
uint32_t qd_cursor_current(void) { return curl_ccursor; }
void qd_cursor_set_ccursor(uint32_t h) {
    curl_ccursor = h;
    curl_ensure();
    curl_refresh();
}
void qd_cursor_dispose_ccursor(uint32_t h) {
    if (!h) return;
    if (h == curl_ccursor) curl_ccursor = 0;
    if (mm_is_handle(h)) mm_dispose_handle(h);
}
int qd_cursor_level(void) { return curl_level; }
int qd_cursor_obscured(void) { return curl_obscured; }

void t_GetCursor(uint32_t op) {
    (void)op;
    int16_t id = pop_w();
    uint32_t h = rsrc_get(FOURCC('C', 'U', 'R', 'S'), id);
    if (!h) h = curl_builtin_handle(id);
    ret_l(h);
}
void t_GetCCursor(uint32_t op) {
    (void)op;
    int16_t id = pop_w();
    uint32_t len = 0;
    const uint8_t *d = rsrc_raw(FOURCC('c', 'r', 's', 'r'), id, &len);
    if (!d || len < 4) { ret_l(0); return; }
    ret_l(mm_new_handle_from(d, len));
}
static struct tm date_of_mac_seconds(uint32_t seconds) {
    enum { SECONDS_A_DAY = 86400, FRIDAY = 5, FOUR_YEARS = 4 * 365 + 1, LEAP_YEAR = 366 };
    static const uint8_t month_days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int days = (int)(seconds / SECONDS_A_DAY), rest = (int)(seconds % SECONDS_A_DAY);
    int year = 4 + days / FOUR_YEARS * 4, day = days % FOUR_YEARS, leap = day < LEAP_YEAR, month = 0;
    if (!leap) {
        year += 1 + (day - LEAP_YEAR) / 365;
        day = (day - LEAP_YEAR) % 365;
    }
    for (int length; day >= (length = month_days[month] + (month == 1 && leap)); month++) day -= length;
    return (struct tm){ .tm_year = year, .tm_mon = month, .tm_mday = day + 1, .tm_hour = rest / 3600,
                        .tm_min = rest / 60 % 60, .tm_sec = rest % 60, .tm_wday = (days + FRIDAY) % 7 };
}

void t_SetCCursor(uint32_t op) { (void)op; qd_cursor_set_ccursor(pop_l()); }
void t_DisposeCCursor(uint32_t op) { (void)op; qd_cursor_dispose_ccursor(pop_l()); }
void t_AllocCursor(uint32_t op) { (void)op; qd_cursor_alloc(); }
void t_DisposCCursor(uint32_t op) { t_DisposeCCursor(op); }

void t_SecondsToDate(uint32_t op) {
    (void)op;
    struct tm tmv = date_of_mac_seconds(D(0));
    uint32_t a = A(0);
    WR16(a, (uint16_t)(tmv.tm_year + 1900));
    WR16(a + 2, (uint16_t)(tmv.tm_mon + 1));
    WR16(a + 4, (uint16_t)tmv.tm_mday);
    WR16(a + 6, (uint16_t)tmv.tm_hour);
    WR16(a + 8, (uint16_t)tmv.tm_min);
    WR16(a + 10, (uint16_t)tmv.tm_sec);
    WR16(a + 12, (uint16_t)(tmv.tm_wday + 1));
}

static int64_t days_since_1904(int year, int month, int day) {
    static const int before_month[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    int64_t y = year + (month - 1) / 12, m = (month - 1) % 12;
    if (m < 0) { m += 12; y--; }
    int64_t past = y - 1;
    int64_t leaps = past / 4 - past / 100 + past / 400, leaps_to_1904 = 1903 / 4 - 1903 / 100 + 1903 / 400;
    int leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    return (y - 1904) * 365 + leaps - leaps_to_1904 + before_month[m] + (leap && m > 1) + day - 1;
}

uint32_t rt_date_to_seconds(uint32_t rec) {
    int64_t days = days_since_1904((int16_t)RD16(rec), (int16_t)RD16(rec + 2), (int16_t)RD16(rec + 4));
    return (uint32_t)(days * 86400 + (int16_t)RD16(rec + 6) * 3600 + (int16_t)RD16(rec + 8) * 60 + (int16_t)RD16(rec + 10));
}

void t_Date2Secs(uint32_t op) { (void)op; D(0) = rt_date_to_seconds(A(0)); }

static void t_Microseconds(uint32_t op) {
    (void)op;
    uint64_t now = plat_microseconds();
    A(0) = (uint32_t)(now >> 32);
    D(0) = (uint32_t)now;
}

void rt_text_case(uint32_t text, int length, int upper, int strip_marks) {
    enum { LOWER, UPPER, PLAIN };
    static const uint8_t accented[][3] = {
        { 0x87, 0xE7, 'a' }, { 0x88, 0xCB, 'a' }, { 0x89, 0xE5, 'a' }, { 0x8A, 0x80, 'a' }, { 0x8B, 0xCC, 'a' },
        { 0x8C, 0x81, 'a' }, { 0x8D, 0x82, 'c' }, { 0x8E, 0x83, 'e' }, { 0x8F, 0xE9, 'e' }, { 0x90, 0xE6, 'e' },
        { 0x91, 0xE8, 'e' }, { 0x92, 0xEA, 'i' }, { 0x93, 0xED, 'i' }, { 0x94, 0xEB, 'i' }, { 0x95, 0xEC, 'i' },
        { 0x96, 0x84, 'n' }, { 0x97, 0xEE, 'o' }, { 0x98, 0xF1, 'o' }, { 0x99, 0xEF, 'o' }, { 0x9A, 0x85, 'o' },
        { 0x9B, 0xCD, 'o' }, { 0x9C, 0xF2, 'u' }, { 0x9D, 0xF4, 'u' }, { 0x9E, 0xF3, 'u' }, { 0x9F, 0x86, 'u' },
        { 0xBE, 0xAE, 0 }, { 0xBF, 0xAF, 'o' }, { 0xCF, 0xCE, 0 }, { 0xD8, 0xD9, 'y' } };
    enum { CHANGE_CASE_BIT = 0x20 };
    for (int i = 0; i < length; i++) {
        uint8_t ch = RD8(text + i);
        for (size_t k = 0; k < sizeof accented / sizeof accented[0]; k++) {
            const uint8_t *a = accented[k];
            if (ch != a[LOWER] && ch != a[UPPER]) continue;
            int is_upper = ch == a[UPPER];
            if (strip_marks && a[PLAIN]) ch = is_upper ? a[PLAIN] ^ CHANGE_CASE_BIT : a[PLAIN];
            else if (upper >= 0) ch = a[upper ? UPPER : LOWER];
            break;
        }
        if (upper > 0 && ch >= 'a' && ch <= 'z') ch ^= CHANGE_CASE_BIT;
        if (upper == 0 && ch >= 'A' && ch <= 'Z') ch ^= CHANGE_CASE_BIT;
        WR8(text + i, ch);
    }
}

enum { MARKS_FLAG = 0x0200, UPPER_FLAG = 0x0400, KEEP_CASE = -1 };

static void t_UprString(uint32_t op) {
    rt_text_case(A(0), (int)(D(0) & 0xFFFF), 1, (op & MARKS_FLAG) != 0);
}

static void t_LwrString(uint32_t op) {
    int strip = (op & MARKS_FLAG) != 0, upper = (op & UPPER_FLAG) ? 1 : strip ? KEEP_CASE : 0;
    rt_text_case(A(0), (int)(D(0) & 0xFFFF), upper, strip);
    D(0) = noErr;
}

void t_NewString(uint32_t op) {
    (void)op;
    uint32_t s = pop_l();
    ret_l(mm_new_handle_from(mem + s, RD8(s) + 1u));
}

void t_SetString(uint32_t op) {
    (void)op;
    uint32_t s = pop_l(), h = pop_l(), size = RD8(s) + 1u;
    uint8_t copy[256];
    memcpy(copy, mem + s, size);
    if (mm_set_handle_size(h, size) == noErr) memcpy(mem + deref(h), copy, size);
}

enum { KCHR_MODIFIERS = 2, KCHR_TABLE_COUNT = 258, KCHR_TABLES = 260, KCHR_TABLE_SIZE = 128, KEY_UP = 0x80 };

static uint32_t kchr_next_dead_key(uint32_t record) { return record + 4 + 2 * RD16(record + 2) + 2; }

static uint32_t translate_key(uint32_t kchr, uint16_t code, uint32_t state) {
    int table = RD8(kchr + KCHR_MODIFIERS + (code >> 8)), key = code & 0x7F, tables = RD16(kchr + KCHR_TABLE_COUNT);
    if (table >= tables) return 0;
    uint32_t dead_keys = kchr + KCHR_TABLES + (uint32_t)tables * KCHR_TABLE_SIZE;
    uint8_t ch = RD8(kchr + KCHR_TABLES + (uint32_t)table * KCHR_TABLE_SIZE + (uint32_t)key);
    if (code & KEY_UP) return ch;
    uint32_t pending = RD32(state);
    WR32(state, 0);
    if (pending) {
        uint32_t record = kchr + pending, n = RD16(record + 2);
        for (uint32_t i = 0; i < n; i++)
            if (RD8(record + 4 + 2 * i) == ch) return RD8(record + 5 + 2 * i);
        return ((uint32_t)RD8(record + 5 + 2 * n) << 16) | ch;
    }
    if (ch) return ch;
    uint32_t record = dead_keys + 2;
    for (int i = RD16(dead_keys); i > 0; i--, record = kchr_next_dead_key(record))
        if (RD8(record) == table && RD8(record + 1) == key) {
            WR32(state, record - kchr);
            break;
        }
    return 0;
}

void t_KeyTrans(uint32_t op) {
    (void)op;
    uint32_t state = pop_l();
    uint16_t code = (uint16_t)pop_uw();
    uint32_t kchr = pop_l();
    ret_l(kchr ? translate_key(kchr, code, state) : 0);
}

void t_InitPack(uint32_t op) { (void)op; pop_w(); }
void t_InitAllPacks(uint32_t op) { (void)op; }
void t_SystemMenu(uint32_t op) { (void)op; pop_l(); }

void t_ReadDateTime(uint32_t op) {
    (void)op;
    WR32(A(0), RD32(LM_Time));
    D(0) = 0;
}

void t_ExitToShell(uint32_t op) {
    (void)op;
    guest_finish();
    plat_shutdown();
    exit(0);
}

enum { sdOnPowerOff = 1, sdOnRestart = 2, sdOnUnmount = 4, sdOnDrivers = 8, sdRestartOrPower = sdOnPowerOff | sdOnRestart };
enum { selShutDwnPower = 1, selShutDwnStart = 2, selShutDwnInstall = 3, selShutDwnRemove = 4 };
#define MAX_SHUTDOWN_PROCS 8
static struct { uint32_t proc; int flags; } shutdown_procs[MAX_SHUTDOWN_PROCS];

static int due_in_phase(int flags, int phase, int ending) {
    int endings = flags & sdRestartOrPower;
    return (flags & phase) && (!endings || (endings & ending));
}

static void call_shutdown_proc(uint32_t proc, int phase) {
#if RT_CPU_PPC
    guest_call(proc, 'V', "W", (uint32_t)phase);
#else
    D(0) = (uint32_t)phase;
    guest_call(proc, 'V', "");
#endif
}

void rt_shut_down(int restart) {
    const int ending = restart ? sdOnRestart : sdOnPowerOff, phases[] = { sdOnDrivers, sdOnUnmount, ending };
    for (int k = 0; k < 3; k++)
        for (int i = 0; i < MAX_SHUTDOWN_PROCS; i++) {
            uint32_t proc = shutdown_procs[i].proc;
            if (!proc || !due_in_phase(shutdown_procs[i].flags, phases[k], ending)) continue;
            shutdown_procs[i].proc = 0;
            call_shutdown_proc(proc, phases[k]);
        }
    t_ExitToShell(0);
}

void t_ShutDown(uint32_t op) {
    (void)op;
    int selector = pop_w();
    if (selector == selShutDwnPower || selector == selShutDwnStart) {
        rt_shut_down(selector == selShutDwnStart);
    } else if (selector == selShutDwnInstall || selector == selShutDwnRemove) {
        int flags = selector == selShutDwnInstall ? pop_w() : 0;
        uint32_t proc = pop_l(), wanted = flags ? 0 : proc;
        for (int i = 0; i < MAX_SHUTDOWN_PROCS; i++) {
            if (shutdown_procs[i].proc != wanted) continue;
            shutdown_procs[i].proc = flags ? proc : 0;
            shutdown_procs[i].flags = flags;
            return;
        }
        if (flags) rt_log("too many shutdown procedures: one will not be called");
    } else {
        rt_fatal("ShutDown selector %d not implemented", selector);
    }
}

static void t_PowerOff(uint32_t op) { (void)op; rt_shut_down(0); }

enum { LAUNCH_EXTENDED = 6, LAUNCH_FLAGS = 14, extendedBlock = 0x4C43, launchContinue = 0x4000 };

void t_Launch(uint32_t op) {
    uint32_t pb = A(0);
    if ((op & 0x3FF) == 0x1F2 && RD16(pb + LAUNCH_EXTENDED) == extendedBlock && (RD16(pb + LAUNCH_FLAGS) & launchContinue)) {
        D(0) = (uint32_t)(int32_t)fnfErr;
        return;
    }
    rt_log("the program ended to start another one, which has to be started by hand");
    t_ExitToShell(op);
}

static void t_SlotManager(uint32_t op) { (void)op; D(0) = (uint32_t)(int32_t)-300; }
static void t_AttachVBL(uint32_t op) { (void)op; D(0) = noErr; }
static void t_CountADBs(uint32_t op) { (void)op; D(0) = 0; }
static void t_ADBReInit(uint32_t op) { (void)op; }
static void adb_no_device(uint32_t op) { (void)op; D(0) = (uint32_t)-1; }

void t_SysError(uint32_t op) { (void)op; rt_fatal("SysError %d", (int16_t)D(0)); }

void t_Debugger(uint32_t op) { (void)op; rt_log("Debugger() called by the game; continuing"); }

void t_DebugStr(uint32_t op) {
    (void)op;
    char s[256];
    pstr_to_c(pop_l(), s, sizeof s);
    rt_log("DebugStr: %s", s);
}

#define PR_ABORT 128
#define PRINT_RECORD 120

void print_default_record(uint32_t h) {
    uint32_t p = h ? RD32(h) : 0;
    if (!p || mm_handle_size(h) < PRINT_RECORD) return;
    static const int16_t info[6] = { 72, 72, 0, 0, 730, 552 };
    memset(mem + p, 0, PRINT_RECORD);
    WR16(p, 3);                                                 /* iPrVersion */
    for (int copy = 0; copy < 2; copy++) {                      /* prInfo and prInfoPT */
        uint32_t at = p + (copy ? 34 : 4);
        for (int i = 0; i < 6; i++) WR16(at + 2 * i, (uint16_t)info[i]);
    }
    WR16(p + 16, (uint16_t)-31); WR16(p + 18, (uint16_t)-30);   /* rPaper */
    WR16(p + 20, 761); WR16(p + 22, 582);
    WR16(p + 26, 1320); WR16(p + 28, 1020);                     /* prStl: page size in 1/120 inch */
    WR16(p + 62, 1); WR16(p + 64, 9999); WR16(p + 66, 1);       /* prJob: first, last, copies */
}

void t_PrGlue(uint32_t op) {
    (void)op;
    uint32_t sel = POP32(), args = A(7);
    uint32_t result = args + ((sel >> 8) & 0xFF);
    switch (sel) {
    case 0xC8000000: case 0x80000000:                           /* PrOpen, PrDrvrOpen */
    case 0xD0000000: case 0x88000000:                           /* PrClose, PrDrvrClose */
        WR16(LM_PrintErr, 0);
        break;
    case 0x20040480: print_default_record(RD32(args)); break;   /* PrintDefault */
    case 0x52040498: {                                          /* PrValidate */
        uint32_t h = RD32(args), p = h ? RD32(h) : 0;
        int bad = p && RD16(p) != 3;
        if (bad) print_default_record(h);
        WR16(result, bad ? 0x0100 : 0);
        break;
    }
    case 0x2A040484: case 0x32040488:                           /* PrStlDialog, PrJobDialog */
        rt_log("printing is not supported: the print dialog was cancelled");
        WR16(result, 0);
        break;
    case 0x04000C00: {                                          /* PrOpenDoc */
        static uint32_t port;
        if (!port) port = mm_new_ptr(178);
        WR16(LM_PrintErr, PR_ABORT);
        WR32(result, port);
        break;
    }
    case 0xBA000000: WR16(result, RD16(LM_PrintErr)); break;    /* PrError */
    case 0xC0000200: WR16(LM_PrintErr, RD16(args)); break;      /* PrSetError */
    case 0x94000000: WR32(result, 0); break;                    /* PrDrvrDCE */
    case 0x9A000000: WR16(result, 0); break;                    /* PrDrvrVers */
    default:
        if (rt_trace_traps) rt_log("PrGlue selector %08X ignored", sel);
        break;
    }
    A(7) = result;
}

void t_BitAnd(uint32_t op) {
    (void)op;
    uint32_t b = pop_l(), a = pop_l();
    ret_l(a & b);
}

void t_BitXOr(uint32_t op) {
    (void)op;
    uint32_t b = pop_l(), a = pop_l();
    ret_l(a ^ b);
}

void t_BitNot(uint32_t op) {
    (void)op;
    ret_l(~pop_l());
}

void t_BitOr(uint32_t op) {
    (void)op;
    uint32_t b = pop_l(), a = pop_l();
    ret_l(a | b);
}

void t_BitShift(uint32_t op) {
    (void)op;
    int count = (int)(int16_t)pop_w();
    uint32_t value = pop_l();
    count %= 32;
    ret_l(count >= 0 ? value << count : value >> -count);
}

void t_LongMul(uint32_t op) {
    (void)op;
    uint32_t result = pop_l(), b = pop_l(), a = pop_l();
    int64_t product = (int64_t)(int32_t)a * (int64_t)(int32_t)b;
    WR32(result, (uint32_t)((uint64_t)product >> 32));
    WR32(result + 4, (uint32_t)product);
}

void t_BitTst(uint32_t op) {
    (void)op;
    uint32_t bit = pop_l(), ptr = pop_l();
    uint32_t mask = 0x80u >> (bit & 7);
    ret_bool((RD8(ptr + (bit >> 3)) & mask) != 0);
}

void t_BitSet(uint32_t op) {
    (void)op;
    uint32_t bit = pop_l(), ptr = pop_l();
    uint32_t a = ptr + (bit >> 3);
    WR8(a, RD8(a) | (0x80u >> (bit & 7)));
}

void t_BitClr(uint32_t op) {
    (void)op;
    uint32_t bit = pop_l(), ptr = pop_l();
    uint32_t a = ptr + (bit >> 3);
    WR8(a, RD8(a) & ~(0x80u >> (bit & 7)));
}

void t_LoadScrap(uint32_t op) { (void)op; ret_l(noErr); }

void t_Unimplemented(uint32_t op) {
    (void)op;
    rt_fatal("unimplemented Toolbox trap A89F");
}

void t_LoadSeg(uint32_t op) {
    (void)op;
    int16_t seg = pop_w();
    if (rt_trace_traps) rt_log("LoadSeg(%d)", seg);
}

void t_UnloadSeg(uint32_t op) {
    (void)op;
    uint32_t ptr = pop_l();
    if (rt_trace_traps) rt_log("UnloadSeg(%08X)", ptr);
}

void t_GetAppParms(uint32_t op) {
    (void)op;
    uint32_t aph = pop_l(), rnp = pop_l(), namep = pop_l();
    if (namep) {
        int n = RD8(LM_CurApName);
        WR8(namep, (uint16_t)n);
        for (int i = 0; i < n; i++) WR8(namep + 1 + i, RD8(LM_CurApName + 1 + i));
    }
    if (rnp) WR16(rnp, RD16(LM_CurApRefNum));
    if (aph) WR32(aph, 0);
}

void t_OffLine(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    if (pb) WR16(pb + 16, noErr);
    D(0) = noErr;
}

void t_Control(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    if (pb) WR16(pb + 16, (uint16_t)-17);
    D(0) = (uint32_t)(int32_t)-17; /* controlErr */
}

void t_Status(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    if (pb) WR16(pb + 16, (uint16_t)-18);
    D(0) = (uint32_t)(int32_t)-18; /* statusErr */
}

void t_KillIO(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    if (pb) WR16(pb + 16, noErr);
    D(0) = noErr;
}

void t_SetDateTime(uint32_t op) {
    (void)op;
    WR32(LM_Time, D(0));
    D(0) = noErr;
}

static void t_DrvrRemove(uint32_t op) {
    (void)op;
    int16_t ref = (int16_t)D(0);
    uint32_t t = unit_table();
    for (int u = 0; u < UNIT_ENTRIES; u++) {
        uint32_t h = RD32(t + 4 * u);
        if (!h) continue;
        uint32_t dce = deref(h);
        if (dce && (int16_t)RD16(dce + DCE_REFNUM) == ref) {
            WR32(t + 4 * u, 0);
            mm_dispose_handle(h);
        }
    }
    D(0) = noErr;
}

void t_RelString(uint32_t op) {
    uint32_t a = A(0), b = A(1);
    int na = (int)((D(0) >> 16) & 0xFFFF), nb = (int)(D(0) & 0xFFFF);
    int n = na < nb ? na : nb, cmp = 0;
    int casesig = (op & 0x0400) != 0;
    int diacsig = (op & 0x0200) != 0;
    (void)diacsig;
    for (int i = 0; i < n; i++) {
        int ca = RD8(a + i), cb = RD8(b + i);
        if (!casesig) { if (ca >= 'A' && ca <= 'Z') ca += 32; if (cb >= 'A' && cb <= 'Z') cb += 32; }
        if (ca != cb) { cmp = ca < cb ? -1 : 1; break; }
    }
    if (!cmp && na != nb) cmp = na < nb ? -1 : 1;
    D(0) = (uint32_t)(int32_t)cmp;
}

void t_HSetRBit(uint32_t op) {
    (void)op;
    uint32_t h = A(0);
    if (h) mm_set_state(h, (uint8_t)(mm_get_state(h) | 0x20));
}

void t_HClrRBit(uint32_t op) {
    (void)op;
    uint32_t h = A(0);
    if (h) mm_set_state(h, (uint8_t)(mm_get_state(h) & ~0x20));
}

static void t_InitZone(uint32_t op) { (void)op; D(0) = 0; }
static void t_InitApplZone(uint32_t op) { (void)op; D(0) = 0; }
static void t_InitUtil(uint32_t op) { (void)op; D(0) = noErr; }
static void t_InitQueue(uint32_t op) { (void)op; D(0) = 0; }
static void t_SetGrowZone(uint32_t op) { (void)op; }
static void t_PurgeMem(uint32_t op) { (void)op; }
void t_AddDrive(uint32_t op) { (void)op; }
static void t_ReadParam(uint32_t op) { (void)op; D(0) = noErr; }
static void t_WriteParam(uint32_t op) { (void)op; D(0) = noErr; }
static void t_ReadXPRam(uint32_t op) { (void)op; D(0) = noErr; }

void os_register(void) {
    TB(0xA046, t_GetTrapAddress);
    TB(0xA047, t_SetTrapAddress);
    TB(0xA055, t_StripAddress);
    TB(0xA0BD, t_CacheFlush);
    TB(0xA03D, t_DrvrInstall);
    TB(0xA039, t_ReadDateTime);
    TB(0xA004, t_Control);
    TB(0xA005, t_Status);
    TB(0xA006, t_KillIO);
    TB(0xA016, t_InitQueue);
    TB(0xA019, t_InitZone);
    TB(0xA02C, t_InitApplZone);
    TB(0xA035, t_OffLine);
    TB(0xA037, t_ReadParam);
    TB(0xA038, t_WriteParam);
    TB(0xA03A, t_SetDateTime);
    TB(0xA03E, t_DrvrRemove);
    TB(0xA03F, t_InitUtil);

    TB(0xA04B, t_SetGrowZone);
    TB(0xA04D, t_PurgeMem);
    TB(0xA04E, t_AddDrive);
    TB(0xA050, t_RelString);
    TB(0xA054, t_UprString);
    TB(0xA056, t_LwrString);
    TB(0xA05B, t_PowerOff);
    TB(0xA06E, t_SlotManager);
    TB(0xA071, t_AttachVBL);
    TB(0xA077, t_CountADBs);
    TB(0xA078, adb_no_device);
    TB(0xA079, adb_no_device);
    TB(0xA07A, adb_no_device);
    TB(0xA07B, t_ADBReInit);
    TB(0xA07C, adb_no_device);
    TB(0xA093, t_Microseconds);
    TB(0xA051, t_ReadXPRam);
    TB(0xA067, t_HSetRBit);
    TB(0xA068, t_HClrRBit);
}

void misc_register(void) {
    TB(0xA9B2, t_SystemEvent);
    TB(0xA9B3, t_SystemClick);
    TB(0xA9B4, t_SystemTask);
    TB(0xA9C2, t_SystemEdit);
    TB(0xA9B6, t_OpenDeskAcc);
    TB(0xA9B7, t_CloseDeskAcc);
    TB(0xA9FB, t_LoadScrap);
    TB(0xA9FC, t_ZeroScrap);
    TB(0xA858, t_BitAnd);
    TB(0xA859, t_BitXOr);
    TB(0xA85A, t_BitNot);
    TB(0xA85B, t_BitOr);
    TB(0xA85C, t_BitShift);
    TB(0xA867, t_LongMul);
    TB(0xA85D, t_BitTst);
    TB(0xA85E, t_BitSet);
    TB(0xA85F, t_BitClr);
    TB(0xA9FE, t_PutScrap);
    TB(0xA9FD, t_GetScrap);
    TB(0xA850, t_InitCursor);
    TB(0xA851, t_SetCursor);
    TB(0xA852, t_HideCursor);
    TB(0xA853, t_ShowCursor);
    TB(0xA855, t_ShieldCursor);
    TB(0xA856, t_ObscureCursor);
    TB(0xA9B9, t_GetCursor);
    TB(0xAA1B, t_GetCCursor);
    TB(0xAA1C, t_SetCCursor);
    TB(0xAA1D, t_AllocCursor);
    TB(0xAA26, t_DisposeCCursor);
    TB(0xA9C6, t_SecondsToDate);
    TB(0xA9C7, t_Date2Secs);
    TB(0xA9C3, t_KeyTrans);
    TB(0xA906, t_NewString);
    TB(0xA907, t_SetString);
    TB(0xA9E5, t_InitPack);
    TB(0xA9E6, t_InitAllPacks);
    TB(0xA9B5, t_SystemMenu);
    TB(0xA895, t_ShutDown);
    TB(0xA9F2, t_Launch);
    TB(0xA9F3, t_Launch);
    TB(0xA9F4, t_ExitToShell);
    TB(0xA9C9, t_SysError);
    TB(0xA9FF, t_Debugger);
    TB(0xABFF, t_DebugStr);
    TB(0xA8FD, t_PrGlue);
    TB(0xA89F, t_Unimplemented);
    TB(0xA9F0, t_LoadSeg);
    TB(0xA9F1, t_UnloadSeg);
    TB(0xA9F5, t_GetAppParms);
}
