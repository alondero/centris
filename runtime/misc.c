/* OS utilities, desk accessory drivers, scrap, cursors and date conversion. */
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

/* ---- trap addresses -------------------------------------------------------------------------- */
#define FAKE_TB_BASE 0xFE0000u
#define FAKE_OS_BASE 0xFD0000u

void t_GetTrapAddress(uint32_t op) {
    uint32_t n = D(0) & 0xFFFF;
    int tool;
    if (op & 0x0200) tool = (op & 0x0400) != 0;
    else tool = (n & 0x0800) || (n & 0x3FF) >= 0x50;
    uint32_t full = tool ? (0xA800 | (n & 0x3FF)) : (0xA000 | (n & 0xFF));
    if (tool && !trap_is_registered(full)) full = 0xA89F;
    A(0) = tool ? FAKE_TB_BASE + 2 * (full & 0x3FF) : FAKE_OS_BASE + 2 * (full & 0xFF);
    D(0) = 0;
}

void t_SetTrapAddress(uint32_t op) { (void)op; D(0) = 0; }
void t_StripAddress(uint32_t op) { (void)op; D(0) &= ADDR_MASK; }
void t_CacheFlush(uint32_t op) { (void)op; D(0) = 0; }

/* ---- desk accessory drivers ------------------------------------------------------------------ */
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

/* Call a driver's control routine with csCode/csParam, as the Desk Manager does. Drivers are
 * 68k code resources taking their arguments in A0/A1. */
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

/* ---- scrap ------------------------------------------------------------------------------------ */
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
    if (type == FOURCC('T', 'E', 'X', 'T')) plat_clipboard_set((const char *)mem + src, (int)len);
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
    ret_l((uint32_t)-102);
}

/* ---- cursors ------------------------------------------------------------------------------------- */
void t_InitCursor(uint32_t op) { (void)op; }
void t_SetCursor(uint32_t op) { (void)op; pop_l(); }
void t_HideCursor(uint32_t op) { (void)op; }
void t_GetCursor(uint32_t op) {
    (void)op;
    int16_t id = pop_w();
    uint32_t h = rsrc_get(FOURCC('C', 'U', 'R', 'S'), id);
    if (!h) {
        static uint32_t dummy;
        if (!dummy) dummy = mm_new_handle(68);
        h = dummy;
    }
    ret_l(h);
}

/* ---- dates ----------------------------------------------------------------------------------- */
void t_SecondsToDate(uint32_t op) {
    (void)op;
    time_t t = (time_t)((int64_t)D(0) - 2082844800LL);
    struct tm tmv;
#ifdef _WIN32
    gmtime_s(&tmv, &t);
#else
    gmtime_r(&t, &tmv);
#endif
    uint32_t a = A(0);
    WR16(a, (uint16_t)(tmv.tm_year + 1900));
    WR16(a + 2, (uint16_t)(tmv.tm_mon + 1));
    WR16(a + 4, (uint16_t)tmv.tm_mday);
    WR16(a + 6, (uint16_t)tmv.tm_hour);
    WR16(a + 8, (uint16_t)tmv.tm_min);
    WR16(a + 10, (uint16_t)tmv.tm_sec);
    WR16(a + 12, (uint16_t)(tmv.tm_wday + 1));
}

void t_ReadDateTime(uint32_t op) {
    (void)op;
    WR32(A(0), RD32(LM_Time));
    D(0) = 0;
}

/* ---- process ---------------------------------------------------------------------------------- */
void t_ExitToShell(uint32_t op) {
    (void)op;
    plat_shutdown();
    exit(0);
}

void t_SysError(uint32_t op) { (void)op; rt_fatal("SysError %d", (int16_t)D(0)); }

void t_Debugger(uint32_t op) { (void)op; rt_log("Debugger() called by the game; continuing"); }

void t_DebugStr(uint32_t op) {
    (void)op;
    char s[256];
    pstr_to_c(pop_l(), s, sizeof s);
    rt_log("DebugStr: %s", s);
}

void t_PrGlue(uint32_t op) {
    (void)op;
    rt_fatal("printing is not supported (PrGlue selector %08X)", RD32(A(7)));
}

void os_register(void) {
    TB(0xA046, t_GetTrapAddress);
    TB(0xA047, t_SetTrapAddress);
    TB(0xA055, t_StripAddress);
    TB(0xA0BD, t_CacheFlush);
    TB(0xA03D, t_DrvrInstall);
    TB(0xA039, t_ReadDateTime);
}

void misc_register(void) {
    TB(0xA9B2, t_SystemEvent);
    TB(0xA9B3, t_SystemClick);
    TB(0xA9B4, t_SystemTask);
    TB(0xA9C2, t_SystemEdit);
    TB(0xA9B6, t_OpenDeskAcc);
    TB(0xA9B7, t_CloseDeskAcc);
    TB(0xA9FC, t_ZeroScrap);
    TB(0xA9FE, t_PutScrap);
    TB(0xA9FD, t_GetScrap);
    TB(0xA850, t_InitCursor);
    TB(0xA851, t_SetCursor);
    TB(0xA852, t_HideCursor);
    TB(0xA853, t_HideCursor);
    TB(0xA856, t_HideCursor);
    TB(0xA9B9, t_GetCursor);
    TB(0xA9C6, t_SecondsToDate);
    TB(0xA9F4, t_ExitToShell);
    TB(0xA9C9, t_SysError);
    TB(0xA9FF, t_Debugger);
    TB(0xABFF, t_DebugStr);
    TB(0xA8FD, t_PrGlue);
}
