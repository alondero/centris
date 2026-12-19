#if RT_CPU_PPC
/* PPC-ABI wrappers for InterfaceLib / MathLib imports that need custom
 * handling (register-based arguments, high-level File Manager, Time Manager,
 * text utilities, QuickDraw region capture, memory manager, etc.). */
#include <math.h>
#include <time.h>
#include <string.h>
#include "runtime.h"
#include "qd.h"
#include "palette.h"

/* Legacy stack-based implementations invoked through ppc_bridge. */
extern void t_FrameRoundRect(uint32_t);
extern void t_NewCWindow(uint32_t);
extern void t_GetNewCWindow(uint32_t);
extern void t_GetNewWindow(uint32_t);
extern void t_TENew(uint32_t);
extern void t_FrameOval(uint32_t);
extern void t_InvertRgn(uint32_t);
extern void t_SetDItem(uint32_t);
extern void t_GetDItem(uint32_t);
extern void t_SetIText(uint32_t);
extern void t_GetIText(uint32_t);
extern void t_SelIText(uint32_t);
extern void t_SetCtlValue(uint32_t);
extern void t_GetCtlValue(uint32_t);
extern void t_SetCtlMax(uint32_t);
extern void t_SetCTitle(uint32_t);
extern void t_SndDoCommand(uint32_t);
extern void t_SndDoImmediate(uint32_t);
extern void t_GetResource(uint32_t);
extern void t_ClosePort(uint32_t);
extern void t_CloseCPort(uint32_t);
extern void t_GetDblTime(uint32_t);
extern void t_GetToolTrapAddress(uint32_t);
extern void t_Delay(uint32_t);
extern void t_FlushEvents(uint32_t);


/* ---- math library (double in f1/f2, result in f1) -------------------------------- */
void ppc_custom_atan(void) { ppc_fs(1, atan(ppc_fd(1))); }
void ppc_custom_cos(void) { ppc_fs(1, cos(ppc_fd(1))); }
void ppc_custom_sqrt(void) { ppc_fs(1, sqrt(ppc_fd(1))); }
void ppc_custom_sin(void) { ppc_fs(1, sin(ppc_fd(1))); }
void ppc_custom_atan2(void) { ppc_fs(1, atan2(ppc_fd(1), ppc_fd(2))); }

void ppc_custom_SndSoundManagerVersion(void) { ppc.r[3] = 0x00030001u; }

/* ---- memory manager -------------------------------------------------------------- */
void ppc_custom_NewPtr(void) {
    ppc.r[3] = mm_new_ptr(ppc.r[3]);
}
void ppc_custom_NewPtrClear(void) {
    uint32_t n = ppc.r[3], p = mm_new_ptr(n);
    if (p) memset(mem + p, 0, n);
    ppc.r[3] = p;
}
void ppc_custom_DisposePtr(void) {
    mm_dispose_ptr(ppc.r[3]);
}
void ppc_custom_NewHandle(void) {
    ppc.r[3] = mm_new_handle(ppc.r[3]);
}
void ppc_custom_DisposeHandle(void) {
    mm_dispose_handle(ppc.r[3]);
}
void ppc_custom_HLock(void) {
    uint32_t h = ppc.r[3];
    mm_set_state(h, (uint8_t)(mm_get_state(h) | 0x80));
    mm_set_err(0);
}
void ppc_custom_HUnlock(void) {
    uint32_t h = ppc.r[3];
    mm_set_state(h, (uint8_t)(mm_get_state(h) & ~0x80));
    mm_set_err(0);
}
void ppc_custom_HGetState(void) {
    ppc.r[3] = mm_get_state(ppc.r[3]) & 0xFF;
    mm_set_err(0);
}
void ppc_custom_HSetState(void) {
    uint32_t h = ppc.r[3], st = ppc.r[4];
    uint8_t old = mm_get_state(h);
    mm_set_state(h, (uint8_t)st);
    mm_set_err(0);
    ppc.r[3] = old;
}
void ppc_custom_MaxApplZone(void) {}
void ppc_custom_MoreMasters(void) {}
void ppc_custom_MemError(void) {
    ppc.r[3] = (uint32_t)(int32_t)(int16_t)RD16(LM_MemErr);
}
void ppc_custom_HandToHand(void) {
    uint32_t hp = ppc.r[3];
    uint32_t h = hp ? RD32(hp) : 0;
    if (!h) { ppc.r[3] = (uint32_t)(int32_t)paramErr; return; }
    uint32_t n = mm_handle_size(h);
    uint32_t nh = mm_new_handle(n);
    if (!nh) { ppc.r[3] = (uint32_t)(int32_t)memFullErr; return; }
    if (n) memcpy(mem + RD32(nh), mem + RD32(h), n);
    WR32(hp, nh);
    ppc.r[3] = 0;
}
void ppc_custom_BlockMove(void) {
    uint32_t src = ppc.r[3], dst = ppc.r[4], n = ppc.r[5];
    if ((int32_t)n > 0) memmove(mem + (dst & ADDR_MASK), mem + (src & ADDR_MASK), n);
}

/* ---- QuickDraw / regions / text face --------------------------------------------- */
void ppc_custom_OpenRgn(void) { qd_rgn_open(); }
void ppc_custom_CloseRgn(void) { qd_rgn_close(ppc.r[3]); }
void ppc_custom_FrameRoundRect(void) { ppc_bridge(t_FrameRoundRect, "LWW", 'V'); }
void ppc_custom_InvertRgn(void) { ppc_bridge(t_InvertRgn, "L", 'V'); }
void ppc_custom_TextFace(void) {
    uint32_t p = qd_port();
    uint32_t face = ppc.r[3] & 0xFF;
    if (p) WR8(p + PORT_TXFACE, (uint8_t)face);
    qd_pict_text_byte(0x0004, (int)face);
}
void ppc_custom_GetGrayRgn(void) { ppc.r[3] = RD32(LM_GrayRgn); }
void ppc_custom_LMGetGrayRgn(void) { ppc.r[3] = RD32(LM_GrayRgn); }
void ppc_custom_LMSetGrayRgn(void) { WR32(LM_GrayRgn, ppc.r[3]); }
void ppc_custom_LMGetMBarHeight(void) {
    ppc.r[3] = (uint32_t)(int32_t)(int16_t)RD16(LM_MBarHeight);
}
void ppc_custom_LMSetMBarHeight(void) { WR16(LM_MBarHeight, (uint16_t)ppc.r[3]); }
void ppc_custom_HasDepth(void) {
    /* HasDepth(GDHandle, short depth, short whichFlags, short wantFlags) -> short mode/Boolean */
    ppc.r[3] = (uint32_t)(int32_t)qd_has_depth(ppc.r[3], (int16_t)ppc.r[4], (int16_t)ppc.r[5],
                                               (int16_t)ppc.r[6]);
}
void ppc_custom_SetDepth(void) {
    /* SetDepth(GDHandle, short depth, short whichFlags, short newFlags) -> OSErr */
    ppc.r[3] = (uint32_t)(int32_t)qd_set_depth(ppc.r[3], (int16_t)ppc.r[4], (int16_t)ppc.r[5],
                                               (int16_t)ppc.r[6]);
}
void ppc_custom_TestDeviceAttribute(void) {
    ppc.r[3] = qd_test_device_attribute(ppc.r[3], (int16_t)ppc.r[4]) ? 1u : 0u;
}
void ppc_custom_GetNewPalette(void) {
    ppc.r[3] = palette_get_new((int16_t)ppc.r[3]);
}
void ppc_custom_NewPalette(void) {
    ppc.r[3] = palette_new((int16_t)ppc.r[3], ppc.r[4], (int16_t)ppc.r[5], (int16_t)ppc.r[6]);
}
void ppc_custom_DisposePalette(void) { palette_dispose(ppc.r[3]); }
void ppc_custom_GetPalette(void) {
    /* FUNCTION GetPalette(srcWindow: WindowPtr): PaletteHandle */
    ppc.r[3] = palette_get(ppc.r[3]);
}
void ppc_custom_SetPalette(void) {
    /* SetPalette(WindowPtr w, PaletteHandle pal, Boolean update) */
    palette_set(ppc.r[3], ppc.r[4], ppc.r[5] != 0);
}
void ppc_custom_ActivatePalette(void) { palette_activate(ppc.r[3]); }
void ppc_custom_AnimateEntry(void) {
    /* AnimateEntry(WindowPtr w, short dstEntry, RGBColor *rgb) */
    palette_animate_entry(ppc.r[3], (int16_t)ppc.r[4], ppc.r[5]);
}
void ppc_custom_AnimatePalette(void) {
    /* AnimatePalette(WindowPtr w, CTabHandle src, short srcIndex, short dstEntry, short dstLen) */
    palette_animate_palette(ppc.r[3], ppc.r[4], (int16_t)ppc.r[5], (int16_t)ppc.r[6], (int16_t)ppc.r[7]);
}
void ppc_custom_GetEntryColor(void) {
    /* GetEntryColor(PaletteHandle pal, short index, RGBColor *rgb) */
    palette_get_entry_color(ppc.r[3], (int16_t)ppc.r[4], ppc.r[5]);
}
void ppc_custom_SetEntryColor(void) {
    /* SetEntryColor(PaletteHandle pal, short index, RGBColor *rgb) */
    palette_set_entry_color(ppc.r[3], (int16_t)ppc.r[4], ppc.r[5]);
}
void ppc_custom_PmForeColor(void) { palette_pm_color(qd_port(), (int16_t)ppc.r[3], 1); }
void ppc_custom_PmBackColor(void) { palette_pm_color(qd_port(), (int16_t)ppc.r[3], 0); }
void ppc_custom_CloseCPort(void) { ppc_bridge(t_CloseCPort, "L", 'V'); }
void ppc_custom_NewGWorld(void) {
    uint32_t out = ppc.r[3];
    int16_t depth = (int16_t)ppc.r[4];
    uint32_t bounds = ppc.r[5], ctab = ppc.r[6], gdev = ppc.r[7], flags = ppc.r[8];
    ppc.r[3] = (uint32_t)(int32_t)qd_new_gworld(out, depth, bounds, ctab, gdev, flags);
}
void ppc_custom_UpdateGWorld(void) {
    uint32_t out = ppc.r[3];
    int16_t depth = (int16_t)ppc.r[4];
    uint32_t bounds = ppc.r[5], ctab = ppc.r[6], gdev = ppc.r[7], flags = ppc.r[8];
    ppc.r[3] = qd_update_gworld(out, depth, bounds, ctab, gdev, flags);
}
void ppc_custom_DisposeGWorld(void) { qd_dispose_gworld(ppc.r[3]); }
void ppc_custom_GetGWorld(void) {
    uint32_t portp = ppc.r[3], gdhp = ppc.r[4];
    if (portp) WR32(portp, qd_port());
    if (gdhp) WR32(gdhp, qd_current_gdevice());
}
void ppc_custom_SetGWorld(void) {
    uint32_t port = ppc.r[3], gdh = ppc.r[4];
    if (port) qd_set_port(port);
    if (gdh) qd_set_gdevice(gdh);
}
void ppc_custom_GetGWorldDevice(void) { ppc.r[3] = qd_gworld_device(ppc.r[3]); }
void ppc_custom_QDDone(void) { ppc.r[3] = 1; }
void ppc_custom_GetGWorldPixMap(void) { ppc.r[3] = qd_gworld_pixmap(ppc.r[3]); }
void ppc_custom_LockPixels(void) { ppc.r[3] = qd_lock_pixels(ppc.r[3]) ? 1u : 0u; }
void ppc_custom_UnlockPixels(void) { qd_unlock_pixels(ppc.r[3]); }
void ppc_custom_AllowPurgePixels(void) {
    uint32_t pm = ppc.r[3];
    qd_set_pixels_state(pm, (qd_get_pixels_state(pm) & ~0x80u) | 0x40u);
}
void ppc_custom_NoPurgePixels(void) {
    uint32_t pm = ppc.r[3];
    qd_set_pixels_state(pm, qd_get_pixels_state(pm) & ~0x40u);
}
void ppc_custom_GetPixelsState(void) { ppc.r[3] = qd_get_pixels_state(ppc.r[3]); }
void ppc_custom_SetPixelsState(void) { qd_set_pixels_state(ppc.r[3], ppc.r[4]); }
void ppc_custom_GetPixBaseAddr(void) { ppc.r[3] = qd_get_pix_base_addr(ppc.r[3]); }
void ppc_custom_PixMap32Bit(void) { ppc.r[3] = qd_pixmap_32bit(ppc.r[3]) ? 1u : 0u; }
void ppc_custom_NewScreenBuffer(void) {
    uint32_t rect = ppc.r[3];
    int purge = ppc.r[4] != 0;
    uint32_t gdhp = ppc.r[5], pmp = ppc.r[6];
    ppc.r[3] = (uint32_t)(int32_t)qd_new_screen_buffer(rect, purge, gdhp, pmp);
}
void ppc_custom_NewTempScreenBuffer(void) {
    uint32_t rect = ppc.r[3];
    int purge = ppc.r[4] != 0;
    uint32_t gdhp = ppc.r[5], pmp = ppc.r[6];
    ppc.r[3] = (uint32_t)(int32_t)qd_new_screen_buffer(rect, purge, gdhp, pmp);
}
void ppc_custom_DisposeScreenBuffer(void) { qd_dispose_screen_buffer(ppc.r[3]); }
void ppc_custom_GetDblTime(void) { ppc.r[3] = 60; }

/* Colour search, change notifications and Picture Utilities. */
void ppc_custom_GetGray(void) {
    ppc.r[3] = qd_get_gray(ppc.r[3], ppc.r[4], ppc.r[5]) ? 1u : 0u;
}
void ppc_custom_CTabChanged(void) { qd_ctab_changed(ppc.r[3]); }
void ppc_custom_PixPatChanged(void) { qd_pixpat_changed(ppc.r[3]); }
void ppc_custom_PortChanged(void) { qd_port_changed(ppc.r[3]); }
void ppc_custom_GDeviceChanged(void) { qd_gdevice_changed(ppc.r[3]); }
void ppc_custom_GetPictInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)qd_get_pict_info(ppc.r[3], ppc.r[4], (int16_t)ppc.r[5],
                                                   (int16_t)ppc.r[6], (int16_t)ppc.r[7],
                                                   (int16_t)ppc.r[8]);
}
void ppc_custom_GetPixMapInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)qd_get_pixmap_info(ppc.r[3], ppc.r[4], (int16_t)ppc.r[5],
                                                     (int16_t)ppc.r[6], (int16_t)ppc.r[7],
                                                     (int16_t)ppc.r[8]);
}
void ppc_custom_NewPictInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)qd_new_pict_info(ppc.r[3], (int16_t)ppc.r[4],
                                                   (int16_t)ppc.r[5], (int16_t)ppc.r[6],
                                                   (int16_t)ppc.r[7]);
}
void ppc_custom_RecordPictInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)qd_record_pict_info(ppc.r[3], ppc.r[4]);
}
void ppc_custom_RecordPixMapInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)qd_record_pixmap_info(ppc.r[3], ppc.r[4]);
}
void ppc_custom_RetrievePictInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)qd_retrieve_pict_info(ppc.r[3], ppc.r[4], (int16_t)ppc.r[5]);
}
void ppc_custom_DisposePictInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)qd_dispose_pict_info(ppc.r[3]);
}
void ppc_custom_DisposPictInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)qd_dispose_pict_info(ppc.r[3]);
}

/* ---- windows, controls, dialogs, menus ------------------------------------------- */
void ppc_custom_GetNewCWindow(void) { ppc_bridge(t_GetNewCWindow, "WLL", 'L'); }
void ppc_custom_GetNewWindow(void) { ppc_bridge(t_GetNewWindow, "WLL", 'L'); }
void ppc_custom_NewCWindow(void) { ppc_bridge(t_NewCWindow, "LLLBWLBL", 'L'); }
void ppc_custom_SetDialogItem(void) { ppc_bridge(t_SetDItem, "LWWLL", 'V'); }
void ppc_custom_GetDialogItem(void) { ppc_bridge(t_GetDItem, "LWLLL", 'V'); }
void ppc_custom_GetDialogItemText(void) { ppc_bridge(t_GetIText, "LL", 'V'); }
void ppc_custom_SetDialogItemText(void) { ppc_bridge(t_SetIText, "LL", 'V'); }
void ppc_custom_SelectDialogItemText(void) { ppc_bridge(t_SelIText, "LWWW", 'V'); }
void ppc_custom_SetControlValue(void) { ppc_bridge(t_SetCtlValue, "LW", 'V'); }
void ppc_custom_GetControlValue(void) { ppc_bridge(t_GetCtlValue, "L", 'W'); }
void ppc_custom_SetControlMaximum(void) { ppc_bridge(t_SetCtlMax, "LW", 'V'); }
void ppc_custom_SetControlTitle(void) { ppc_bridge(t_SetCTitle, "LL", 'V'); }
void ppc_custom_FindDialogItem(void) {
    Point p = pt_from_l(ppc.r[4]);
    ppc.r[3] = (uint32_t)(int32_t)dialog_find_item(ppc.r[3], p);
}
void ppc_custom_DrawMenuBar(void) { plat_menu_changed(); }

/* ---- TextEdit ---------------------------------------------------------------- */
void ppc_custom_TEStyleNew(void) { ppc_bridge(t_TENew, "LL", 'L'); }
void ppc_custom_TESetAlignment(void) {
    uint32_t h = ppc.r[4];
    if (h && deref(h)) WR16(deref(h) + 58, (uint16_t)ppc.r[3]);
}
void ppc_custom_TEUseStyleScrap(void) {}
void ppc_custom_TEStyleInsert(void) {}
void ppc_custom_TEScroll(void) {}
void ppc_custom_TETextBox(void) {
    uint32_t text = ppc.r[3], boxp = ppc.r[5];
    int len = (int32_t)ppc.r[4], just = (int16_t)ppc.r[6];
    uint32_t port = qd_port();
    if (!port || !text || !boxp) return;
    Rect box = rd_rect(boxp);
    DrawCtx c;
    ctx_from_port(&c, port);
    int font = (int16_t)RD16(port + PORT_TXFONT), size = (int16_t)RD16(port + PORT_TXSIZE);
    int face = RD8(port + PORT_TXFACE);
    int asc, desc, wid, lead;
    font_info(font, size, face, &asc, &desc, &wid, &lead);
    int lh = asc + desc + lead;
    if (lh <= 0) lh = size + 2;
    int y = box.top + asc;
    int i = 0;
    while (i < len && y - asc < box.bottom) {
        int j = i;
        while (j < len && RD8(text + j) != '\r') j++;
        int n = j - i;
        int x = box.left;
        if (just == 1) {
            int w = text_width(font, size, face, mem + text + i, n);
            x = (box.left + box.right - w) / 2;
        } else if (just == -1) {
            int w = text_width(font, size, face, mem + text + i, n);
            x = box.right - w;
        }
        if (n > 0) ctx_draw_text(&c, x, y, mem + text + i, n, font, size, face, RD16(port + PORT_TXMODE));
        i = j + 1;
        y += lh;
    }
    ctx_free(&c);
}
void ppc_custom_UprText(void) {
    uint32_t p = ppc.r[3];
    int n = (int32_t)ppc.r[4];
    for (int i = 0; i < n; i++) {
        uint8_t ch = RD8(p + i);
        if (ch >= 'a' && ch <= 'z') WR8(p + i, (uint8_t)(ch - 32));
    }
}

/* ---- strings, dates, resources --------------------------------------------------- */
void ppc_custom_NumToString(void) {
    char buf[32];
    snprintf(buf, sizeof buf, "%d", (int32_t)ppc.r[3]);
    c_to_pstr(buf, ppc.r[4]);
}
void ppc_custom_StringToNum(void) {
    char buf[256];
    pstr_to_c(ppc.r[3], buf, sizeof buf);
    WR32(ppc.r[4], (uint32_t)(int32_t)strtol(buf, NULL, 10));
}
void ppc_custom_GetDateTime(void) {
    if (ppc.r[3]) WR32(ppc.r[3], (uint32_t)(time(NULL) + 2082844800LL));
}
void ppc_custom_IUDatePString(void) {
    int32_t dt = (int32_t)ppc.r[3];
    int longFlag = (int16_t)ppc.r[4];
    uint32_t out = ppc.r[5];
    time_t t = (time_t)((int64_t)dt - 2082844800LL);
    struct tm tmv;
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    char buf[128];
    if (longFlag)
        strftime(buf, sizeof buf, "%A, %B %d, %Y", &tmv);
    else
        strftime(buf, sizeof buf, "%m/%d/%y", &tmv);
    c_to_pstr(buf, out);
}
void ppc_custom_GetIndString(void) {
    uint32_t out = ppc.r[3];
    int16_t resID = (int16_t)ppc.r[4];
    int index = (int16_t)ppc.r[5];
    uint32_t len;
    const uint8_t *d = rsrc_raw(FOURCC('S', 'T', 'R', '#'), resID, &len);
    if (!d || len < 2) { WR8(out, 0); return; }
    int count = (d[0] << 8) | d[1];
    int pos = 2;
    for (int i = 1; i <= count && pos < (int)len; i++) {
        int n = d[pos];
        if (i == index) {
            if (pos + 1 + n > (int)len) n = (int)len - pos - 1;
            if (n < 0) n = 0;
            WR8(out, (uint8_t)n);
            for (int k = 0; k < n; k++) WR8(out + 1 + k, d[pos + 1 + k]);
            return;
        }
        pos += 1 + n;
    }
    WR8(out, 0);
}
void ppc_custom_GetString(void) {
    int16_t id = (int16_t)ppc.r[3];
    /* GetString(stringID) returns a Handle to the STR resource. */
    ppc.r[3] = rsrc_get(FOURCC('S', 'T', 'R', ' '), id);
}
void ppc_custom_GetIndPattern(void) {
    uint32_t out = ppc.r[3];
    int16_t patID = (int16_t)ppc.r[4];
    int index = (int16_t)ppc.r[5];
    uint32_t len;
    const uint8_t *d = rsrc_raw(FOURCC('P', 'A', 'T', '#'), patID, &len);
    memset(mem + out, 0, 8);
    if (!d || len < 2) return;
    int off = 2 + (index - 1) * 8;
    if (off + 8 <= (int)len) memcpy(mem + out, d + off, 8);
}
void ppc_custom_Get1Resource(void) { ppc_bridge(t_GetResource, "LW", 'L'); }
void ppc_custom_GetResourceSizeOnDisk(void) {
    uint32_t len = 0;
    const uint8_t *d = rsrc_raw(ppc.r[3], (int16_t)ppc.r[4], &len);
    if (d) { WR16(LM_ResErr, 0); ppc.r[3] = len; }
    else { WR16(LM_ResErr, (uint16_t)resNotFound); ppc.r[3] = 0; }
}
void ppc_custom_GetIntlResource(void) { ppc.r[3] = 0; }
void ppc_custom_GetToolTrapAddress(void) {
    (void)t_GetToolTrapAddress;
    ppc.r[3] = 0x00FD0000u;
}

/* ---- standard file / file manager ------------------------------------------------ */
void ppc_custom_FSMakeFSSpec(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSMakeFSSpec((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5], ppc.r[6]);
}
void ppc_custom_FSpOpenDF(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpOpenDF(ppc.r[3], (int)(int16_t)ppc.r[4], ppc.r[5]);
}
void ppc_custom_FSpOpenRF(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpOpenRF(ppc.r[3], (int)(int16_t)ppc.r[4], ppc.r[5]);
}
void ppc_custom_FSpCreate(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpCreate(ppc.r[3], ppc.r[4], ppc.r[5], (int)(int16_t)ppc.r[6]);
}
void ppc_custom_FSpDirCreate(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpDirCreate(ppc.r[3], (int)(int16_t)ppc.r[4], ppc.r[5]);
}
void ppc_custom_FSpDelete(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpDelete(ppc.r[3]);
}
void ppc_custom_FSpGetFInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpGetFInfo(ppc.r[3], ppc.r[4]);
}
void ppc_custom_FSpSetFInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpSetFInfo(ppc.r[3], ppc.r[4]);
}
void ppc_custom_FSpSetFLock(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpSetFLock(ppc.r[3]);
}
void ppc_custom_FSpRstFLock(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpRstFLock(ppc.r[3]);
}
void ppc_custom_FSpRename(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpRename(ppc.r[3], ppc.r[4]);
}
void ppc_custom_FSpCatMove(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpCatMove(ppc.r[3], ppc.r[4]);
}
void ppc_custom_FSpOpenResFile(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpOpenResFile(ppc.r[3], (int)(int16_t)ppc.r[4]);
}
void ppc_custom_FSpCreateResFile(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpCreateResFile(ppc.r[3], ppc.r[4], ppc.r[5], (int)(int16_t)ppc.r[6]);
}
void ppc_custom_FSpExchangeFiles(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpExchangeFiles(ppc.r[3], ppc.r[4]);
}
void ppc_custom_HOpenDF(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HOpenDF((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5],
                                              (int)(int16_t)ppc.r[6], ppc.r[7]);
}
void ppc_custom_HOpenRF(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HOpenRF((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5],
                                              (int)(int16_t)ppc.r[6], ppc.r[7]);
}
void ppc_custom_HOpen(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HOpen((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5],
                                           (int)(int16_t)ppc.r[6], ppc.r[7]);
}
void ppc_custom_HCreate(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HCreate((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5],
                                              ppc.r[6], ppc.r[7]);
}
void ppc_custom_DirCreate(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_DirCreate((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5], ppc.r[6]);
}
void ppc_custom_HDelete(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HDelete((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5]);
}
void ppc_custom_HGetFInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HGetFInfo((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5], ppc.r[6]);
}
void ppc_custom_HSetFInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HSetFInfo((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5], ppc.r[6]);
}
void ppc_custom_HSetFLock(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HSetFLock((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5]);
}
void ppc_custom_HRstFLock(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HRstFLock((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5]);
}
void ppc_custom_HRename(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HRename((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5], ppc.r[6]);
}
void ppc_custom_CatMove(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_CatMove((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5],
                                              (int32_t)ppc.r[6], ppc.r[7]);
}
void ppc_custom_OpenWD(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_OpenWD((int16_t)ppc.r[3], (int32_t)ppc.r[4], (int32_t)ppc.r[5], ppc.r[6]);
}
void ppc_custom_CloseWD(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_CloseWD((int16_t)ppc.r[3]);
}
void ppc_custom_GetWDInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_GetWDInfo((int16_t)ppc.r[3], ppc.r[4], ppc.r[5], ppc.r[6]);
}
void ppc_custom_HGetVol(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HGetVol(ppc.r[3], ppc.r[4], ppc.r[5]);
}
void ppc_custom_HSetVol(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HSetVol(ppc.r[3], (int16_t)ppc.r[4], (int32_t)ppc.r[5]);
}
void ppc_custom_GetVol(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_GetVol(ppc.r[3], ppc.r[4]);
}
void ppc_custom_GetVInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_GetVInfo((int16_t)ppc.r[3], ppc.r[4], ppc.r[5], ppc.r[6]);
}
void ppc_custom_SetVol(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_SetVol(ppc.r[3], (int16_t)ppc.r[4]);
}
void ppc_custom_FlushVol(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FlushVol(ppc.r[3], (int16_t)ppc.r[4]);
}
void ppc_custom_UnmountVol(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_UnmountVol(ppc.r[3], (int16_t)ppc.r[4]);
}
void ppc_custom_Create(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_Create(ppc.r[3], (int16_t)ppc.r[4], ppc.r[5], ppc.r[6]);
}
void ppc_custom_Open(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_Open((int16_t)ppc.r[4], ppc.r[3], ppc.r[5]);
}
void ppc_custom_OpenRF(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_OpenRF((int16_t)ppc.r[4], ppc.r[3], ppc.r[5]);
}
void ppc_custom_FSDelete(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSDelete((int16_t)ppc.r[4], ppc.r[3]);
}
void ppc_custom_Rename(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_Rename((int16_t)ppc.r[4], ppc.r[3], ppc.r[5]);
}
void ppc_custom_GetFInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_GetFInfo((int16_t)ppc.r[4], ppc.r[3], ppc.r[5]);
}
void ppc_custom_SetFInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_SetFInfo((int16_t)ppc.r[4], ppc.r[3], ppc.r[5]);
}
void ppc_custom_SetFLock(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_SetFLock((int16_t)ppc.r[4], ppc.r[3]);
}
void ppc_custom_RstFLock(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_RstFLock((int16_t)ppc.r[4], ppc.r[3]);
}
void ppc_custom_FSRead(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSRead((int16_t)ppc.r[3], ppc.r[4], ppc.r[5]);
}
void ppc_custom_FSWrite(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSWrite((int16_t)ppc.r[3], ppc.r[4], ppc.r[5]);
}
void ppc_custom_FSClose(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSClose((int16_t)ppc.r[3]);
}
void ppc_custom_GetEOF(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_GetEOF((int16_t)ppc.r[3], ppc.r[4]);
}
void ppc_custom_SetEOF(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_SetEOF((int16_t)ppc.r[3], (int32_t)ppc.r[4]);
}
void ppc_custom_GetFPos(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_GetFPos((int16_t)ppc.r[3], ppc.r[4]);
}
void ppc_custom_SetFPos(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_SetFPos((int16_t)ppc.r[3], (int16_t)ppc.r[4], (int32_t)ppc.r[5]);
}
void ppc_custom_GetVRefNum(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_GetVRefNum((int16_t)ppc.r[3], ppc.r[4]);
}
void ppc_custom_FindFolder(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FindFolder((int16_t)ppc.r[3], ppc.r[4],
                                                (int)ppc.r[5], ppc.r[6], ppc.r[7]);
}
static int file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (f) { fclose(f); return 1; }
    return 0;
}

int (*rt_headless_open_hook)(char *out, int max);

void ppc_custom_CustomGetFile(void) {
    /* CustomGetFile(fileFilter, numTypes, typeList, reply, dlgID, where, dlgHook,
       filterProc, activeList, activateProc, yourDataPtr) */
    uint32_t reply = ppc.r[6];
    char out[RT_PATH_MAX] = "";
    int ok = 0;
    if (plat_headless) {
        ok = rt_headless_open_hook ? rt_headless_open_hook(out, sizeof out) : 0;
    } else {
        ok = plat_file_dialog(0, "Open", "", out, sizeof out);
    }
    ppc_fill_std_reply(reply, ok ? out : NULL, 0);
    ppc.r[3] = 0;
}

void ppc_custom_CustomPutFile(void) {
    /* CustomPutFile(prompt, defaultName, reply, dlgID, where, dlgHook, filterProc,
       activeList, activateProc, yourDataPtr) */
    uint32_t prompt = ppc.r[3], defname = ppc.r[4], reply = ppc.r[5];
    char pr[256] = "", def[256] = "";
    if (prompt) pstr_to_c(prompt, pr, sizeof pr);
    if (defname) pstr_to_c(defname, def, sizeof def);
    if (!def[0]) snprintf(def, sizeof def, "%s", rt_game.default_save);
    char out[RT_PATH_MAX] = "";
    int ok = 0;
    if (plat_headless) {
        snprintf(out, sizeof out, "%s%c%s", plat_data_dir(), RT_PATH_SEP, def);
        ok = 1;
    } else {
        ok = plat_file_dialog(1, pr, def, out, sizeof out);
    }
    int replacing = ok && file_exists(out);
    ppc_fill_std_reply(reply, ok ? out : NULL, replacing);
    ppc.r[3] = 0;
}

/* ---- printing (unused in the port) ----------------------------------------------- */
void ppc_custom_PrOpen(void) {}
void ppc_custom_PrClose(void) {}
void ppc_custom_PrCloseDoc(void) {}
void ppc_custom_PrOpenDoc(void) {}
void ppc_custom_PrPicFile(void) {}
void ppc_custom_PrOpenPage(void) {}
void ppc_custom_PrClosePage(void) {}
void ppc_custom_PrValidate(void) { ppc.r[3] = 0; }
void ppc_custom_PrJobDialog(void) { ppc.r[3] = 0; }
void ppc_custom_PrError(void) { ppc.r[3] = 0; }
void ppc_custom_PrintDefault(void) {}
void ppc_custom_PrDefault(void) {}

/* ---- AppleEvents (never delivered in the port) ----------------------------------- */
void ppc_custom_AEInstallEventHandler(void) { ppc.r[3] = 0; }
void ppc_custom_AEProcessAppleEvent(void) { ppc.r[3] = 0; }
void ppc_custom_AEGetNthPtr(void) { ppc.r[3] = (uint32_t)(int32_t)fnfErr; }
void ppc_custom_AEGetParamDesc(void) { ppc.r[3] = (uint32_t)(int32_t)fnfErr; }
void ppc_custom_AECountItems(void) {
    if (ppc.r[4]) WR32(ppc.r[4], 0);
    ppc.r[3] = 0;
}
void ppc_custom_AEDisposeDesc(void) { ppc.r[3] = 0; }

/* ---- sound ----------------------------------------------------------------------- */
void ppc_custom_SndDoImmediate(void) { ppc_bridge(t_SndDoImmediate, "LL", 'W'); }

/* ---- misc ------------------------------------------------------------------------ */
void ppc_custom_Delay(void) {
    cpu.a[0] = ppc.r[3];
    t_Delay(0);
}
void ppc_custom_FlushEvents(void) {
    cpu.d[0] = ppc.r[3] & 0xFFFF;
    t_FlushEvents(0);
}
void ppc_custom_SetCurrentA5(void) {}
void ppc_custom_NewRoutineDescriptor(void) {
    /* Every ProcPtr in this PPC image is already a transition vector. */
    ppc.r[3] = ppc.r[3];
}
void ppc_custom_Gestalt(void) {
    uint32_t sel = ppc.r[3], resp = ppc.r[4], value = 0;
    int err = gestalt_query(sel, &value);
    if (resp) WR32(resp, value);
    ppc.r[3] = (uint32_t)(int32_t)err;
}
#endif
