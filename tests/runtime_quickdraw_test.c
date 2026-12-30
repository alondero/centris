#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runtime.h"
#include "display.h"
#include "qd.h"
#include "wm.h"
#include "palette.h"
#include "pixels.h"

static int failures;
#define CHECK(cond) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)
#define CHECK_EQ(a, b) do { \
    long long _a = (long long)(a), _b = (long long)(b); \
    if (_a != _b) { fprintf(stderr, "FAIL %s:%d: %s = %lld, expected %lld\n", __FILE__, __LINE__, #a, _a, _b); failures++; } \
} while (0)

static int cb_match_calls;
static int cb_match_mode;
static int cb_match_bad;
static uint16_t cb_seen_seed[3];
static uint32_t cb_seen_matchdata;
static int cb_seen_colors;
static uint32_t cb_seen_rgb[8];

static int in_colour_search;
static void answer_colour_search(uint32_t rgb_buf, int *handled, uint32_t *result);

static void cb_match_record(uint32_t rgb_buf, uint32_t res_buf, int *handled, uint32_t *result) {
    (void)res_buf;
    if (in_colour_search) {
        answer_colour_search(rgb_buf, handled, result);
        return;
    }
    cb_match_calls++;
    uint32_t gdh = RD32(LM_TheGDevice);
    uint32_t gd = gdh ? deref(gdh) : 0;
    uint32_t rec = gd ? RD32(gd + 26) : 0;
    if (!rec) {
        cb_match_bad = 1;
    } else if (cb_match_calls == 1) {
        cb_seen_seed[0] = (uint16_t)RD16(rec);
        cb_seen_seed[1] = (uint16_t)RD16(rec + 2);
        cb_seen_seed[2] = (uint16_t)RD16(rec + 4);
        cb_seen_matchdata = RD32(rec + 6);
    }
    if (cb_seen_colors < 8) {
        cb_seen_rgb[cb_seen_colors++] = ((uint32_t)(RD16(rgb_buf) >> 8) << 16) |
                                        ((uint32_t)(RD16(rgb_buf + 2) >> 8) << 8) |
                                        (uint32_t)(RD16(rgb_buf + 4) >> 8);
    }
    switch (cb_match_mode) {
    case 0: *handled = 1; *result = 0; break;
    case 1: *handled = 1; *result = 1; break;
    case 2:
        *handled = 0; *result = 0;
        WR16(rgb_buf, 0); WR16(rgb_buf + 2, 0); WR16(rgb_buf + 4, 0xFFFF);
        break;
    default: *handled = 0; *result = 0; break;
    }
}

static int cb_dev_count;
static uint32_t cb_dev_gdh[16];
static int cb_dev_depth[16];
static int cb_dev_flags[16];
static uint32_t cb_dev_user[16];

static void cb_dev_record(uint32_t depth, uint32_t flags, uint32_t gdh, uint32_t user) {
    if (cb_dev_count < 16) {
        cb_dev_gdh[cb_dev_count] = gdh;
        cb_dev_depth[cb_dev_count] = (int)(depth & 0xFFFFu);
        cb_dev_flags[cb_dev_count] = (int)(flags & 0xFFFFu);
        cb_dev_user[cb_dev_count] = user;
    }
    cb_dev_count++;
}

#if !RT_CPU_PPC
static void guest_cb_match(void) {
    uint32_t sp = cpu.a[7];
    uint32_t res_buf = RD32(sp + 4), rgb_buf = RD32(sp + 8);
    int handled;
    uint32_t result;
    cb_match_record(rgb_buf, res_buf, &handled, &result);
    WR32(res_buf, result);
    WR16(sp + 12, handled ? 0x0100u : 0u);
    cpu.a[7] = sp + 12;
    cpu.pc = LAYOUT_CALLBACK_RET;
}
static void guest_cb_device(void) {
    uint32_t sp = cpu.a[7];
    uint32_t user = RD32(sp + 4), gdh = RD32(sp + 8);
    uint32_t flags = RD16(sp + 12), depth = RD16(sp + 14);
    cb_dev_record(depth, flags, gdh, user);
    cpu.a[7] = sp + 16;
    cpu.pc = LAYOUT_CALLBACK_RET;
}
#else
static void guest_cb_match(void) {
    uint32_t rgb_buf = ppc.r[3], res_buf = ppc.r[4];
    int handled;
    uint32_t result;
    cb_match_record(rgb_buf, res_buf, &handled, &result);
    WR32(res_buf, result);
    ppc.r[3] = handled ? 1u : 0u;
}
static void guest_cb_device(void) {
    cb_dev_record((uint16_t)ppc.r[3], (uint16_t)ppc.r[4], ppc.r[5], ppc.r[6]);
}
#endif

static void guest_callback_placeholder(void) {}
const FuncEntry rt_functions[] = {{0x400000u, guest_callback_placeholder},
                                  {0x400010u, guest_cb_match},
                                  {0x400020u, guest_cb_device},
                                  {0, NULL}};
const int rt_function_count = 3;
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
const char *const rt_import_names[] = {
    "AddPt", "AllocCursor", "AllowPurgePixels", "AngleFromSlope", "BackPat",
    "BackPixPat", "BitMapToRegion", "CTabChanged", "CalcCMask",
    "CalcMask", "CharExtra", "CharWidth", "ClipRect",
    "ClosePicture", "ClosePort", "ColorBit", "CopyBits", "CopyDeepMask",
    "CopyMask", "CopyPixPat", "CopyRgn", "DeltaPoint",
    "DeviceLoop", "DiffRgn", "DisposPictInfo", "DisposeCCursor",
    "DisposeCTable", "DisposeGDevice", "DisposeGWorld", "DisposePictInfo",
    "DisposePixPat", "DisposeRgn", "DisposeScreenBuffer", "DrawChar",
    "DrawPicture", "DrawString", "DrawText", "EmptyRect",
    "EmptyRgn", "EqualPt", "EqualRect", "EqualRgn", "EraseRect", "FillCOval",
    "FillCPoly", "FillCRect", "FillCRgn", "FillCRoundRect",
    "FillPoly", "FillRect", "FillRgn", "FrameOval",
    "FramePoly", "FrameRect", "FrameRgn", "FrameRoundRect",
    "GDeviceChanged", "GetBackColor", "GetCCursor", "GetCPixel",
    "GetCTSeed", "GetCTable", "GetCursor", "GetDeviceList",
    "GetFNum", "GetFontInfo", "GetFontName", "GetForeColor",
    "GetGDevice", "GetGWorld", "GetGWorldDevice", "GetGWorldPixMap",
    "GetGray", "GetMainDevice", "GetMaskTable", "GetPen",
    "GetPenState", "GetPictInfo", "GetPicture", "GetPixBaseAddr",
    "GetPixMapInfo", "GetPixelsState", "GetPort", "GlobalToLocal",
    "HideCursor", "HidePen", "HiliteColor", "InitCursor",
    "InitPort", "InsetRect", "InsetRgn", "InvertRect",
    "KillPicture", "Line", "LineTo", "LocalToGlobal",
    "LockPixels", "MakeRGBPat", "MapPt", "MapRect",
    "MapRgn", "Move", "MovePortTo", "MoveTo",
    "NewGDevice", "NewGWorld", "NewPictInfo", "NewPixPat",
    "NewRgn", "NewScreenBuffer", "NewTempScreenBuffer", "NoPurgePixels",
    "ObscureCursor", "OffsetRect", "OffsetRgn", "OpColor",
    "OpenCPicture", "OpenPicture", "PaintOval", "PaintPoly",
    "PaintRect", "PaintRgn", "PaintRoundRect", "PenMode",
    "PenNormal", "PenPat", "PenPixPat", "PenSize",
    "PicComment", "PixMap32Bit", "PixPatChanged", "PortChanged",
    "PortSize", "Pt2Rect", "PtInRect", "PtInRgn",
    "PtToAngle", "QDDone", "QDError", "RGBBackColor",
    "RGBForeColor", "Random", "RealFont", "RecordPictInfo",
    "RecordPixMapInfo", "RectInRgn", "RetrievePictInfo", "ScalePt",
    "ScrollRect", "SectRect", "SectRgn", "SeedCFill",
    "SeedFill", "SetCCursor", "SetCPixel", "SetCursor",
    "SetDeviceAttribute", "SetEmptyRgn", "SetGDevice", "SetGWorld",
    "SetOrigin", "SetPenState", "SetPixelsState", "SetPort",
    "SetPortBits", "SetPt", "SetRect", "SetRectRgn",
    "ShieldCursor", "ShowCursor", "ShowPen", "SpaceExtra",
    "StdArc", "StdBits", "StdComment", "StdGetPic",
    "StdLine", "StdOval", "StdPoly", "StdPutPic",
    "StdRRect", "StdRect", "StdRgn", "StdText",
    "StdTxMeas", "StringWidth", "StuffHex", "SubPt", "TETextBox",
    "TestDeviceAttribute", "TextFace", "TextFont", "TextMode", "TextSize",
    "TextWidth", "UnionRect", "UnionRgn", "UnlockPixels",
    "UpdateGWorld", "XorRgn",
};
const int rt_import_count = (int)(sizeof rt_import_names / sizeof rt_import_names[0]);
const CodeFragment rt_fragment = {0};
#else
const CodeModule rt_modules[] = {{0}};
const int rt_module_count = 0;
const uint32_t rt_jump_table_offset = 0, rt_jump_table_size = 0;
const uint32_t rt_below_a5 = 0x20000, rt_above_a5 = 0x20000;
#endif

const RtGame rt_game = {
    .name = "quickdraw test",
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

static uint32_t qd_ext_sel(uint32_t sel, char ret, const char *sig, ...) {
    uint32_t save = cpu.a[7];
    if (ret == 'L' || ret == 'V') PUSH32(0);
    else PUSH16(0);
    va_list ap;
    va_start(ap, sig);
    for (int i = 0; sig[i]; i++) {
        uint32_t v = va_arg(ap, uint32_t);
        if (sig[i] == 'L') PUSH32(v);
        else if (sig[i] == 'B') PUSH16(v ? 0x0100u : 0u);
        else PUSH16(v & 0xFFFFu);
    }
    va_end(ap);
    cpu.d[0] = sel;
    TRAP(0xAB1D);
    uint32_t r = 0;
    if (ret == 'L') r = POP32();
    else if (ret == 'W') r = POP16();
    else if (ret == 'B') r = ((POP16() >> 8) & 1) ? 1u : 0u;
    else if (ret != 'V') POP16();
    cpu.a[7] = save;
    return r;
}

static int16_t new_gworld(uint32_t outp, int depth, uint32_t bounds, uint32_t ctab, uint32_t gdev, uint32_t flags) {
    return (int16_t)qd_ext_sel(0x00, 'W', "LWLLLL", outp, (uint32_t)depth, bounds, ctab, gdev, flags);
}
static uint32_t update_gworld(uint32_t outp, int depth, uint32_t bounds, uint32_t ctab, uint32_t gdev, uint32_t flags) {
    return qd_ext_sel(0x03, 'L', "LWLLLL", outp, (uint32_t)depth, bounds, ctab, gdev, flags);
}
static void dispose_gworld(uint32_t port) { qd_ext_sel(0x04, 'V', "L", port); }
static int lock_pixels(uint32_t pm) { return (int)qd_ext_sel(0x01, 'B', "L", pm); }
static void unlock_pixels(uint32_t pm) { qd_ext_sel(0x02, 'V', "L", pm); }
static void allow_purge_pixels(uint32_t pm) { qd_ext_sel(0x0B, 'V', "L", pm); }
static void no_purge_pixels(uint32_t pm) { qd_ext_sel(0x0C, 'V', "L", pm); }
static uint32_t get_pixels_state(uint32_t pm) { return qd_ext_sel(0x0D, 'L', "L", pm); }
static void set_pixels_state(uint32_t pm, uint32_t st) { qd_ext_sel(0x0E, 'V', "LL", pm, st); }
static uint32_t get_pix_base_addr(uint32_t pm) { return qd_ext_sel(0x0F, 'L', "L", pm); }
static int pixmap_32bit(uint32_t pm) { return (int)qd_ext_sel(0x16, 'B', "L", pm); }
static uint32_t get_gworld_device(uint32_t port) { return qd_ext_sel(0x12, 'L', "L", port); }
static uint32_t get_gworld_pixmap(uint32_t port) { return qd_ext_sel(0x17, 'L', "L", port); }
static void get_gworld(uint32_t portp, uint32_t gdhp) { qd_ext_sel(0x05, 'V', "LL", portp, gdhp); }
static void set_gworld(uint32_t port, uint32_t gdh) { qd_ext_sel(0x06, 'V', "LL", port, gdh); }
static int16_t new_screen_buffer(uint32_t rectp, int purgeable, uint32_t gdhp, uint32_t pmp) {
    return (int16_t)qd_ext_sel(0x10, 'W', "LBLL", rectp, purgeable, gdhp, pmp);
}
static int16_t new_temp_screen_buffer(uint32_t rectp, int purgeable, uint32_t gdhp, uint32_t pmp) {
    return (int16_t)qd_ext_sel(0x15, 'W', "LBLL", rectp, purgeable, gdhp, pmp);
}
static void dispose_screen_buffer(uint32_t pm) { qd_ext_sel(0x11, 'V', "L", pm); }
static int qd_done(uint32_t port) { return (int)qd_ext_sel(0x13, 'B', "L", port); }

static uint32_t make_ctab_rgbs(const uint32_t *rgbs, int n) {
    uint32_t h = mm_new_handle(8u + 8u * (uint32_t)n);
    uint32_t p = deref(h);
    memset(mem + p, 0, 8 + (size_t)n * 8);
    WR32(p, 8);
    WR16(p + 4, 0x8000);
    WR16(p + 6, (uint16_t)(n - 1));
    for (int i = 0; i < n; i++) {
        WR16(p + 8 + i * 8, (uint16_t)i);
        rgb_to_mac(rgbs[i], p + 8 + i * 8 + 2);
    }
    return h;
}

static uint32_t surface_raw(uint32_t port, int x, int y) {
    Surface s = port_surface(port);
    return qd_surface_get_raw(&s, x - s.bounds.left, y - s.bounds.top);
}

static uint32_t put_rect(uint32_t addr, Rect r) { wr_rect(addr, r); return addr; }

typedef struct { uint8_t *b; size_t n, cap; } Buf;

static void buf_init(Buf *b, uint8_t *store, size_t cap) { b->b = store; b->n = 0; b->cap = cap; }
static void buf_u8(Buf *b, uint8_t v) { if (b->n < b->cap) b->b[b->n++] = v; }
static void buf_u16(Buf *b, uint16_t v) { buf_u8(b, (uint8_t)(v >> 8)); buf_u8(b, (uint8_t)v); }
static void buf_u32(Buf *b, uint32_t v) { buf_u16(b, (uint16_t)(v >> 16)); buf_u16(b, (uint16_t)v); }
static void buf_bytes(Buf *b, const void *d, size_t n) {
    const uint8_t *p = (const uint8_t *)d;
    for (size_t i = 0; i < n; i++) buf_u8(b, p[i]);
}
static void buf_op(Buf *b, uint16_t op) { if (b->n & 1) buf_u8(b, 0); buf_u16(b, op); }
static void buf_rect(Buf *b, Rect r) {
    buf_u16(b, (uint16_t)r.top); buf_u16(b, (uint16_t)r.left);
    buf_u16(b, (uint16_t)r.bottom); buf_u16(b, (uint16_t)r.right);
}
static void buf_pict_begin(Buf *b, Rect frame, int extended, uint32_t hRes, uint32_t vRes, Rect src) {
    memset(b->b, 0, 10);
    b->n = 2;
    buf_rect(b, frame);
    buf_op(b, 0x0011); buf_u16(b, 0x02FF);
    buf_op(b, 0x0C00);
    if (extended) {
        buf_u16(b, 0xFFFE); buf_u16(b, 0);
        buf_u32(b, hRes); buf_u32(b, vRes); buf_rect(b, src); buf_u32(b, 0);
    } else {
        buf_u16(b, 0xFFFF); buf_u16(b, 0);
        buf_u32(b, (uint32_t)(uint16_t)frame.top << 16);
        buf_u32(b, (uint32_t)(uint16_t)frame.left << 16);
        buf_u32(b, (uint32_t)(uint16_t)frame.bottom << 16);
        buf_u32(b, (uint32_t)(uint16_t)frame.right << 16);
        buf_u32(b, 0);
    }
}
static uint32_t buf_finish_pict(Buf *b) {
    buf_op(b, 0x00FF);
    if (b->b && b->n >= 2) { b->b[0] = (uint8_t)(b->n >> 8); b->b[1] = (uint8_t)b->n; }
    return mm_new_handle_from(b->b, (uint32_t)b->n);
}

static void buf_default_indexed_pixmap(Buf *b, Rect bounds, int rowBytes, int depth) {
    buf_u16(b, (uint16_t)(0x8000 | rowBytes));
    buf_rect(b, bounds);
    buf_u16(b, 0); /* pmVersion */
    buf_u16(b, 0); /* packType 0: default packing */
    buf_u32(b, 0); /* packSize */
    buf_u32(b, 0x00480000u); buf_u32(b, 0x00480000u);
    buf_u16(b, 0); /* pixelType: indexed */
    buf_u16(b, (uint16_t)depth);
    buf_u16(b, 1); /* cmpCount */
    buf_u16(b, (uint16_t)depth); /* cmpSize */
    buf_u32(b, 0); buf_u32(b, 0); buf_u32(b, 0);
}
static void buf_device_ctab(Buf *b, const uint32_t *rgbs, int n) {
    buf_u32(b, 0); buf_u16(b, 0x8000); buf_u16(b, (uint16_t)(n - 1));
    for (int i = 0; i < n; i++) {
        buf_u16(b, (uint16_t)i);
        buf_u16(b, (uint16_t)(((rgbs[i] >> 16) & 0xFF) * 0x101));
        buf_u16(b, (uint16_t)(((rgbs[i] >> 8) & 0xFF) * 0x101));
        buf_u16(b, (uint16_t)((rgbs[i] & 0xFF) * 0x101));
    }
}
static void buf_packbits_literal8_row(Buf *b, const uint8_t row[8]) {
    buf_u8(b, 9); /* nine compressed bytes in this row */
    buf_u8(b, 7); /* PackBits literal run of eight bytes */
    buf_bytes(b, row, 8);
}

static uint32_t sel_trap(uint32_t trap, uint32_t sel, char ret, const char *sig, ...) {
    uint32_t save = cpu.a[7];
    if (ret == 'L' || ret == 'V') PUSH32(0);
    else PUSH16(0);
    va_list ap;
    va_start(ap, sig);
    for (int i = 0; sig[i]; i++) {
        uint32_t v = va_arg(ap, uint32_t);
        if (sig[i] == 'L') PUSH32(v);
        else if (sig[i] == 'B') PUSH16(v ? 0x0100u : 0u);
        else PUSH16(v & 0xFFFFu);
    }
    va_end(ap);
    cpu.d[0] = sel;
    TRAP(trap);
    uint32_t r = 0;
    if (ret == 'L') r = POP32();
    else if (ret == 'W') r = POP16();
    else if (ret == 'B') r = ((POP16() >> 8) & 1) ? 1u : 0u;
    else if (ret != 'V') POP16();
    cpu.a[7] = save;
    return r;
}

static void put_rgb_pixel(uint32_t port, int x, int y, uint32_t rgb) {
    Surface s = port_surface(port);
    if (x < s.bounds.left || x >= s.bounds.right || y < s.bounds.top || y >= s.bounds.bottom) return;
    qd_surface_put_raw(&s, x - s.bounds.left, y - s.bounds.top, qd_rgb_to_raw(s.depth, s.ctab, rgb));
}
static uint32_t get_rgb_pixel(uint32_t port, int x, int y) {
    Surface s = port_surface(port);
    if (x < s.bounds.left || x >= s.bounds.right || y < s.bounds.top || y >= s.bounds.bottom) return 0xFFFFFFFFu;
    return surf_get_rgb(&s, x - s.bounds.left, y - s.bounds.top);
}
static void fill_port_rgb(uint32_t port, uint32_t rgb) {
    Surface s = port_surface(port);
    int w = s.bounds.right - s.bounds.left, h = s.bounds.bottom - s.bounds.top;
    uint32_t raw = qd_rgb_to_raw(s.depth, s.ctab, rgb);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) qd_surface_put_raw(&s, x, y, raw);
}
static int port_bit(uint32_t port, int x, int y) {
    Surface s = port_surface(port);
    if (x < s.bounds.left || x >= s.bounds.right || y < s.bounds.top || y >= s.bounds.bottom) return -1;
    return (int)qd_surface_get_raw(&s, x - s.bounds.left, y - s.bounds.top);
}
static uint32_t make_rgb_ptr(uint32_t rgb) {
    uint32_t p = mm_new_ptr(6);
    rgb_to_mac(rgb, p);
    return p;
}
static uint32_t make_pixel_pixpat(uint32_t c0, uint32_t c1, const uint8_t idx[4]) {
    uint32_t pp = call_trap(0xAA07, 'L', "");
    uint32_t r = pp ? deref(pp) : 0;
    if (!r) return pp;
    uint32_t pmp = deref(RD32(r + 2));
    if (!pmp) return pp;
    WR16(pmp + 4, (uint16_t)(0x8000 | 2));
    wr_rect(pmp + 6, mkrect(0, 0, 2, 2));
    WR16(pmp + 14, 0); WR16(pmp + 16, 1);
    WR32(pmp + 22, 0x00480000u); WR32(pmp + 26, 0x00480000u);
    WR16(pmp + 30, 0); WR16(pmp + 32, 8); WR16(pmp + 34, 1); WR16(pmp + 36, 8);
    WR32(pmp + 38, 0);
    uint32_t rgbs[2] = {c0, c1};
    uint32_t ct = make_ctab_rgbs(rgbs, 2);
    uint32_t oldct = RD32(pmp + 42);
    if (oldct) mm_dispose_handle(oldct);
    WR32(pmp + 42, ct);
    uint32_t dp = deref(RD32(r + 6));
    if (dp) for (int i = 0; i < 4; i++) WR8(dp + (uint32_t)i, idx[i]);
    for (int i = 0; i < 8; i++) WR8(r + 20 + (uint32_t)i, (uint8_t)((i & 1) ? 0x55 : 0xAA));
    return pp;
}
static uint32_t make_bitmap_rec(uint32_t pixels, int rowBytes, Rect bounds) {
    uint32_t rec = mm_new_ptr(14);
    memset(mem + rec, 0, 14);
    WR32(rec, pixels); WR16(rec + 4, (uint16_t)rowBytes); wr_rect(rec + 6, bounds);
    return rec;
}
static void bit_put(uint32_t base, int rowBytes, int x, int y, int on) {
    uint32_t a = base + (uint32_t)(y * rowBytes + (x >> 3));
    uint8_t v = RD8(a), m = (uint8_t)(0x80u >> (x & 7));
    if (on) v |= m; else v &= (uint8_t)~m;
    WR8(a, v);
}
static int bit_get(uint32_t base, int rowBytes, int x, int y) {
    return (RD8(base + (uint32_t)(y * rowBytes + (x >> 3))) >> (7 - (x & 7))) & 1;
}
static uint32_t make_proc(uint32_t code) {
#if RT_CPU_PPC
    uint32_t tv = mm_new_ptr(8);
    if (tv) { WR32(tv, code); WR32(tv + 4, 0); }
    return tv;
#else
    return code;
#endif
}
static void snap_port_rgb(uint32_t port, int w, int h, uint32_t *out) {
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) out[y * w + x] = get_rgb_pixel(port, x, y);
}

static void pu_add_mac_rgb(Buf *b, uint16_t op, uint32_t rgb) {
    buf_op(b, op);
    buf_u16(b, (uint16_t)(((rgb >> 16) & 0xFF) * 0x101));
    buf_u16(b, (uint16_t)(((rgb >> 8) & 0xFF) * 0x101));
    buf_u16(b, (uint16_t)((rgb & 0xFF) * 0x101));
}

static uint32_t make_pu_fixture(void) {
    uint8_t store[2048];
    Buf b;
    buf_init(&b, store, sizeof store);
    Rect frame = mkrect(0, 0, 20, 40);
    Rect src = mkrect(0, 0, 21, 42);
    buf_pict_begin(&b, frame, 1, 0x00600000u, 0x00480000u, src);
    buf_op(&b, 0x0003); buf_u16(&b, 3);
    buf_op(&b, 0x0004); buf_u8(&b, 1);
    buf_op(&b, 0x000D); buf_u16(&b, 12);
    buf_op(&b, 0x002C); buf_u16(&b, 9); buf_u16(&b, 3); buf_u8(&b, 6); buf_bytes(&b, "Geneva", 6);
    pu_add_mac_rgb(&b, 0x001A, 0x0000FF);
    pu_add_mac_rgb(&b, 0x001B, 0x0000FF);
    buf_op(&b, 0x0028); buf_u16(&b, 14); buf_u16(&b, 16); buf_u8(&b, 2); buf_bytes(&b, "Hi", 2);
    buf_op(&b, 0x0004); buf_u8(&b, 2);
    buf_op(&b, 0x000D); buf_u16(&b, 20);
    buf_op(&b, 0x0028); buf_u16(&b, 18); buf_u16(&b, 16); buf_u8(&b, 2); buf_bytes(&b, "Lo", 2);
    pu_add_mac_rgb(&b, 0x001A, 0xFF0000);
    pu_add_mac_rgb(&b, 0x001B, 0x0000FF);
    buf_op(&b, 0x0031); buf_rect(&b, mkrect(0, 0, 5, 5));
    pu_add_mac_rgb(&b, 0x001A, 0x00FF00);
    pu_add_mac_rgb(&b, 0x001B, 0x00FF00);
    buf_op(&b, 0x0031); buf_rect(&b, mkrect(0, 0, 5, 5));
    buf_op(&b, 0x0031); buf_rect(&b, mkrect(0, 0, 5, 5));
    buf_op(&b, 0x00A0); buf_u16(&b, 10);
    buf_op(&b, 0x00A1); buf_u16(&b, 10); buf_u16(&b, 2); buf_bytes(&b, "ok", 2);
    buf_op(&b, 0x00A0); buf_u16(&b, (uint16_t)-5);
    return buf_finish_pict(&b);
}

static uint32_t make_pu_small_font_pict(void) {
    uint8_t store[512];
    Buf b;
    buf_init(&b, store, sizeof store);
    Rect frame = mkrect(0, 0, 16, 16);
    buf_pict_begin(&b, frame, 1, 0x00480000u, 0x00480000u, frame);
    buf_op(&b, 0x0003); buf_u16(&b, 50);
    buf_op(&b, 0x0004); buf_u8(&b, 4);
    buf_op(&b, 0x000D); buf_u16(&b, 10);
    buf_op(&b, 0x002C); buf_u16(&b, 9); buf_u16(&b, 50); buf_u8(&b, 6); buf_bytes(&b, "Geneva", 6);
    buf_op(&b, 0x0028); buf_u16(&b, 14); buf_u16(&b, 16); buf_u8(&b, 1); buf_bytes(&b, "A", 1);
    return buf_finish_pict(&b);
}

static uint32_t make_pu_bits_pict(void) {
    uint8_t store[512];
    Buf b;
    buf_init(&b, store, sizeof store);
    Rect frame = mkrect(0, 0, 1, 8);
    buf_pict_begin(&b, frame, 1, 0x00480000u, 0x00480000u, frame);
    buf_op(&b, 0x0098); buf_u16(&b, 8); buf_rect(&b, frame);
    buf_rect(&b, frame); buf_rect(&b, frame); buf_u16(&b, 0);
    buf_u8(&b, 2); buf_u8(&b, 0xF9); buf_u8(&b, 0xFF);
    return buf_finish_pict(&b);
}

static void pu_free_info(uint32_t info) {
    static const uint32_t offs[5] = {6, 10, 80, 88, 92};
    for (int i = 0; i < 5; i++) {
        uint32_t h = RD32(info + offs[i]);
        if (h) mm_dispose_handle(h);
    }
    memset(mem + info, 0, 104);
}

static int16_t pu_get_pict_info(uint32_t pich, uint32_t info, int verb, int colors, int pick, int version) {
    return (int16_t)sel_trap(0xA831, 0x0800, 'W', "LLWWWW", pich, info, (uint32_t)verb,
                             (uint32_t)colors, (uint32_t)pick, (uint32_t)version);
}
static int16_t pu_get_pixmap_info(uint32_t pm, uint32_t info, int verb, int colors, int pick, int version) {
    return (int16_t)sel_trap(0xA831, 0x0801, 'W', "LLWWWW", pm, info, (uint32_t)verb,
                             (uint32_t)colors, (uint32_t)pick, (uint32_t)version);
}
static int16_t pu_new_pict_info(uint32_t idp, int verb, int colors, int pick, int version) {
    return (int16_t)sel_trap(0xA831, 0x0602, 'W', "LWWWW", idp, (uint32_t)verb,
                             (uint32_t)colors, (uint32_t)pick, (uint32_t)version);
}
static int16_t pu_record_pict_info(uint32_t id, uint32_t pich) {
    return (int16_t)sel_trap(0xA831, 0x0403, 'W', "LL", id, pich);
}
static int16_t pu_record_pixmap_info(uint32_t id, uint32_t pm) {
    return (int16_t)sel_trap(0xA831, 0x0404, 'W', "LL", id, pm);
}
static int16_t pu_retrieve_pict_info(uint32_t id, uint32_t info, int colors) {
    return (int16_t)sel_trap(0xA831, 0x0505, 'W', "LLW", id, info, (uint32_t)colors);
}
static int16_t pu_dispose_pict_info(uint32_t id) {
    return (int16_t)sel_trap(0xA831, 0x0206, 'W', "L", id);
}

static void test_pict_roundtrip(void) {
    uint32_t main_gd = qd_get_device_list();
    uint32_t out = mm_new_ptr(4), rp = mm_new_ptr(8);
    Rect bounds = mkrect(0, 0, 32, 24);
    put_rect(rp, bounds);
    CHECK_EQ(new_gworld(out, 32, rp, 0, 0, 0), 0);
    uint32_t port = RD32(out);
    set_gworld(port, main_gd);
    fill_port_rgb(port, 0xFFFFFF);
    uint32_t fg_black = make_rgb_ptr(0x000000), fg_red = make_rgb_ptr(0xFF0000);
    uint32_t bg_white = make_rgb_ptr(0xFFFFFF), fg_green = make_rgb_ptr(0x00FF00);
    uint32_t bg_blue = make_rgb_ptr(0x0000FF);
    call_trap(0xAA14, 'V', "L", fg_black);
    call_trap(0xAA15, 'V', "L", bg_white);
    call_trap(0xA89E, 'V', "");
    uint8_t idx[4] = {1, 0, 0, 1};
    uint32_t pp = make_pixel_pixpat(0x000000, 0xFF0000, idx);
    Rect frame = mkrect(0, 0, 16, 16);
    uint32_t framep = put_rect(mm_new_ptr(8), frame);
    uint32_t pic = call_trap(0xA8F3, 'L', "L", framep);
    CHECK(pic != 0 && qd_pict_recording());
    Rect rpat = mkrect(0, 0, 8, 8);
    uint32_t rpatp = put_rect(mm_new_ptr(8), rpat);
    call_trap(0xAA0E, 'V', "LL", rpatp, pp);
    call_trap(0xAA14, 'V', "L", fg_red);
    call_trap(0xAA15, 'V', "L", bg_white);
    Rect rpaint = mkrect(0, 10, 6, 16);
    uint32_t rpaintp = put_rect(mm_new_ptr(8), rpaint);
    call_trap(0xA8A2, 'V', "L", rpaintp);
    call_trap(0xAA14, 'V', "L", fg_green);
    call_trap(0xAA15, 'V', "L", bg_blue);
    uint32_t patp = mm_new_ptr(8);
    memset(mem + patp, 0xAA, 8);
    Rect rfill = mkrect(8, 12, 12, 16);
    uint32_t rfillp = put_rect(mm_new_ptr(8), rfill);
    call_trap(0xA8A5, 'V', "LL", rfillp, patp);
    call_trap(0xAA14, 'V', "L", fg_black);
    call_trap(0xAA15, 'V', "L", bg_white);
    call_trap(0xA887, 'V', "W", 0);
    call_trap(0xA88A, 'V', "W", 9);
    call_trap(0xA888, 'V', "W", 0);
    call_trap(0xA893, 'V', "WW", 1, 14);
    uint32_t strp = mm_new_ptr(4);
    WR8(strp, 2); WR8(strp + 1, 'H'); WR8(strp + 2, 'i');
    call_trap(0xA884, 'V', "L", strp);
    uint32_t cmth = mm_new_handle(3);
    WR8(deref(cmth), 'a'); WR8(deref(cmth) + 1, 'b'); WR8(deref(cmth) + 2, 'c');
    call_trap(0xA8F2, 'V', "WWL", 42, 3, cmth);
    call_trap(0xA8F4, 'V', "");
    CHECK(!qd_pict_recording());
    uint32_t hp = deref(pic), hlen = mm_handle_size(pic);
    CHECK(hp != 0 && hlen > 40);
    CHECK_EQ(RD16(hp), (uint16_t)hlen);
    Rect pf = rd_rect(hp + 2);
    CHECK(pf.top == 0 && pf.left == 0 && pf.bottom == 16 && pf.right == 16);
    CHECK_EQ(RD16(hp + 10), 0x0011);
    CHECK_EQ(RD16(hp + 12), 0x02FF);
    CHECK_EQ(RD16(hp + 14), 0x0C00);
    CHECK_EQ(RD16(hp + 16), 0xFFFF);
    CHECK_EQ(RD16(hp + 18), 0);
    CHECK_EQ(RD32(hp + 20), 0);
    CHECK_EQ(RD32(hp + 24), 0);
    CHECK_EQ(RD32(hp + 28), 16u << 16);
    CHECK_EQ(RD32(hp + 32), 16u << 16);
    CHECK_EQ(RD32(hp + 36), 0);
    CHECK_EQ(RD16(hp + hlen - 2), 0x00FF);
    int has_pixpat = 0, has_longcomment = 0;
    for (uint32_t off = 10; off + 2 <= hlen; off += 2) {
        uint16_t w = RD16(hp + off);
        if (w == 0x0014 && off + 4 <= hlen && RD16(hp + off + 2) == 1) has_pixpat = 1;
        if (w == 0x00A1 && off + 8 <= hlen && RD16(hp + off + 2) == 42 && RD16(hp + off + 4) == 3 &&
            RD8(hp + off + 6) == 'a' && RD8(hp + off + 7) == 'b' && RD8(hp + off + 8) == 'c')
            has_longcomment = 1;
    }
    CHECK(has_pixpat);
    CHECK(has_longcomment);
    CHECK_EQ(get_rgb_pixel(port, 0, 0), 0xFF0000);
    CHECK_EQ(get_rgb_pixel(port, 1, 0), 0x000000);
    CHECK_EQ(get_rgb_pixel(port, 10, 0), 0xFF0000);
    CHECK_EQ(get_rgb_pixel(port, 12, 8), 0x00FF00);
    CHECK_EQ(get_rgb_pixel(port, 13, 8), 0x0000FF);
    int text_pixels = 0;
    for (int y = 5; y < 16; y++)
        for (int x = 1; x < 16; x++)
            if (get_rgb_pixel(port, x, y) != 0xFFFFFF) text_pixels++;
    CHECK(text_pixels > 0);
    uint32_t snap[32 * 24];
    snap_port_rgb(port, 32, 24, snap);
    fill_port_rgb(port, 0xFFFFFF);
    Rect dst = frame;
    uint32_t dstp = put_rect(mm_new_ptr(8), dst);
    call_trap(0xA8F6, 'V', "LL", pic, dstp);
    for (int y = 0; y < 24; y++)
        for (int x = 0; x < 32; x++) {
            uint32_t got = get_rgb_pixel(port, x, y);
            if (got != snap[y * 32 + x]) {
                fprintf(stderr, "FAIL roundtrip pixel %d,%d got %06X want %06X\n", x, y, got, snap[y * 32 + x]);
                failures++;
            }
        }
    call_trap(0xA8F5, 'V', "L", pic);
    call_trap(0xAA08, 'V', "L", pp);
    dispose_gworld(port);
    mm_dispose_handle(cmth);
    mm_dispose_ptr(out); mm_dispose_ptr(rp);
}

static void test_open_cpicture(void) {
    uint32_t main_gd = qd_get_device_list();
    uint32_t out = mm_new_ptr(4), rp = mm_new_ptr(8);
    Rect bounds = mkrect(0, 0, 16, 16);
    put_rect(rp, bounds);
    CHECK_EQ(new_gworld(out, 32, rp, 0, 0, 0), 0);
    uint32_t port = RD32(out);
    set_gworld(port, main_gd);
    uint32_t prelim = mm_new_ptr(24);
    memset(mem + prelim, 0, 24);
    wr_rect(prelim, mkrect(1, 2, 15, 16));
    WR32(prelim + 8, 0x00780000u);
    WR32(prelim + 12, 0x00900000u);
    WR16(prelim + 16, 0xFFFF);
    WR16(prelim + 18, 0);
    WR32(prelim + 20, 0);
    uint32_t pic = call_trap(0xAA20, 'L', "L", prelim);
    CHECK(pic != 0);
    call_trap(0xA8F4, 'V', "");
    CHECK(!qd_pict_recording());
    uint32_t hp = deref(pic);
    CHECK_EQ(RD16(hp + 10), 0x0011);
    CHECK_EQ(RD16(hp + 12), 0x02FF);
    CHECK_EQ(RD16(hp + 14), 0x0C00);
    CHECK_EQ(RD16(hp + 16), 0xFFFE);
    CHECK_EQ(RD16(hp + 18), 0);
    CHECK_EQ(RD32(hp + 20), 0x00780000u);
    CHECK_EQ(RD32(hp + 24), 0x00900000u);
    Rect sr = rd_rect(hp + 28);
    CHECK(sr.top == 1 && sr.left == 2 && sr.bottom == 15 && sr.right == 16);
    CHECK_EQ(RD32(hp + 36), 0);
    CHECK_EQ(RD16(hp + mm_handle_size(pic) - 2), 0x00FF);
    call_trap(0xA8F5, 'V', "L", pic);
    dispose_gworld(port);
    mm_dispose_ptr(prelim); mm_dispose_ptr(out); mm_dispose_ptr(rp);
}

static void test_pict_indexed_packbits_default(void) {
    uint32_t main_gd = qd_get_device_list();
    uint32_t out = mm_new_ptr(4), rp = mm_new_ptr(8);
    Rect frame = mkrect(0, 0, 8, 8);
    put_rect(rp, frame);
    CHECK_EQ(new_gworld(out, 32, rp, 0, 0, 0), 0);
    uint32_t port = RD32(out);
    set_gworld(port, main_gd);
    fill_port_rgb(port, 0xFFFFFF);

    static const uint32_t rgbs[4] = {0xFFFFFF, 0xFF0000, 0x00FF00, 0x0000FF};
    static const uint8_t row[8] = {1, 1, 1, 1, 2, 2, 2, 2};
    uint8_t store[1024];
    Buf b;
    buf_init(&b, store, sizeof store);
    buf_pict_begin(&b, frame, 1, 0x00480000u, 0x00480000u, frame);
    buf_op(&b, 0x0098); /* PackBitsRect */
    buf_default_indexed_pixmap(&b, frame, 8, 8);
    buf_device_ctab(&b, rgbs, 4);
    buf_rect(&b, frame); buf_rect(&b, frame); buf_u16(&b, 0); /* srcCopy */
    for (int y = 0; y < 8; y++) buf_packbits_literal8_row(&b, row);
    uint32_t pic = buf_finish_pict(&b);
    uint32_t dstp = put_rect(mm_new_ptr(8), frame);
    call_trap(0xA8F6, 'V', "LL", pic, dstp);
    CHECK_EQ(get_rgb_pixel(port, 0, 0), 0xFF0000);
    CHECK_EQ(get_rgb_pixel(port, 3, 0), 0xFF0000);
    CHECK_EQ(get_rgb_pixel(port, 4, 0), 0x00FF00);
    CHECK_EQ(get_rgb_pixel(port, 7, 0), 0x00FF00);
    CHECK_EQ(get_rgb_pixel(port, 0, 7), 0xFF0000);
    CHECK_EQ(get_rgb_pixel(port, 7, 7), 0x00FF00);
    call_trap(0xA8F5, 'V', "L", pic);
    dispose_gworld(port);
    mm_dispose_ptr(dstp); mm_dispose_ptr(out); mm_dispose_ptr(rp);
}

static void test_pict_pixpat_packbits_default(void) {
    uint32_t main_gd = qd_get_device_list();
    uint32_t out = mm_new_ptr(4), rp = mm_new_ptr(8);
    Rect frame = mkrect(0, 0, 8, 8);
    put_rect(rp, frame);
    CHECK_EQ(new_gworld(out, 32, rp, 0, 0, 0), 0);
    uint32_t port = RD32(out);
    set_gworld(port, main_gd);
    fill_port_rgb(port, 0xFFFFFF);

    static const uint32_t rgbs[4] = {0xFFFFFF, 0xFF0000, 0x00FF00, 0x0000FF};
    static const uint8_t row[8] = {1, 1, 1, 1, 2, 2, 2, 2};
    uint8_t store[1024];
    Buf b;
    buf_init(&b, store, sizeof store);
    buf_pict_begin(&b, frame, 1, 0x00480000u, 0x00480000u, frame);
    buf_op(&b, 0x0014); /* FillPixPat */
    buf_u16(&b, 1); /* colour pixel pattern */
    for (int i = 0; i < 8; i++) buf_u8(&b, 0);
    buf_default_indexed_pixmap(&b, frame, 8, 8);
    buf_device_ctab(&b, rgbs, 4);
    for (int y = 0; y < 8; y++) buf_packbits_literal8_row(&b, row);
    buf_op(&b, 0x0034); buf_rect(&b, frame); /* FillRect */
    uint32_t pic = buf_finish_pict(&b);
    uint32_t dstp = put_rect(mm_new_ptr(8), frame);
    call_trap(0xA8F6, 'V', "LL", pic, dstp);
    CHECK_EQ(get_rgb_pixel(port, 0, 0), 0xFF0000);
    CHECK_EQ(get_rgb_pixel(port, 3, 0), 0xFF0000);
    CHECK_EQ(get_rgb_pixel(port, 4, 0), 0x00FF00);
    CHECK_EQ(get_rgb_pixel(port, 7, 7), 0x00FF00);
    call_trap(0xA8F5, 'V', "L", pic);
    dispose_gworld(port);
    mm_dispose_ptr(dstp); mm_dispose_ptr(out); mm_dispose_ptr(rp);
}

static void test_pict_playback(void) {
    uint32_t main_gd = qd_get_device_list();
    uint32_t out = mm_new_ptr(4), rp = mm_new_ptr(8);
    Rect bounds = mkrect(0, 0, 16, 16);
    put_rect(rp, bounds);
    CHECK_EQ(new_gworld(out, 32, rp, 0, 0, 0), 0);
    uint32_t port = RD32(out);
    set_gworld(port, main_gd);
    fill_port_rgb(port, 0xFFFFFF);
    uint32_t fg_black = make_rgb_ptr(0x000000), bg_white = make_rgb_ptr(0xFFFFFF);
    call_trap(0xAA14, 'V', "L", fg_black);
    call_trap(0xAA15, 'V', "L", bg_white);
    uint8_t store[4096];
    Buf b;
    buf_init(&b, store, sizeof store);
    Rect frame = mkrect(0, 0, 16, 16);
    buf_pict_begin(&b, frame, 1, 0x00480000u, 0x00480000u, frame);
    buf_op(&b, 0x00A0); buf_u16(&b, 5);
    buf_op(&b, 0x00A1); buf_u16(&b, (uint16_t)-2); buf_u16(&b, 2); buf_u8(&b, 'o'); buf_u8(&b, 'k');
    buf_op(&b, 0x001A); buf_u16(&b, 0); buf_u16(&b, 0); buf_u16(&b, 0);
    buf_op(&b, 0x001B); buf_u16(&b, 0xFFFF); buf_u16(&b, 0xFFFF); buf_u16(&b, 0xFFFF);
    buf_op(&b, 0x0098); buf_u16(&b, 8); buf_rect(&b, mkrect(0, 0, 8, 8));
    buf_rect(&b, mkrect(0, 0, 8, 8)); buf_rect(&b, mkrect(0, 0, 8, 8)); buf_u16(&b, 0);
    for (int y = 0; y < 8; y++) { buf_u8(&b, 2); buf_u8(&b, 0xF9); buf_u8(&b, 0xFF); }
    buf_op(&b, 0x0099); buf_u16(&b, 8); buf_rect(&b, mkrect(0, 0, 8, 8));
    buf_rect(&b, mkrect(0, 0, 8, 8)); buf_rect(&b, mkrect(0, 8, 8, 16)); buf_u16(&b, 0);
    buf_u16(&b, 10); buf_rect(&b, mkrect(0, 8, 4, 16));
    for (int y = 0; y < 8; y++) { buf_u8(&b, 2); buf_u8(&b, 0xF9); buf_u8(&b, 0xFF); }
    buf_op(&b, 0x0090); buf_u16(&b, 1); buf_rect(&b, mkrect(0, 0, 8, 8));
    buf_rect(&b, mkrect(0, 0, 8, 8)); buf_rect(&b, mkrect(8, 0, 16, 8)); buf_u16(&b, 0);
    for (int y = 0; y < 8; y++) buf_u8(&b, (uint8_t)((y & 1) ? 0x00 : 0xFF));
    buf_op(&b, 0x0014); buf_u16(&b, 2);
    for (int i = 0; i < 8; i++) buf_u8(&b, 0xAA);
    buf_u16(&b, 0); buf_u16(&b, 0xFFFF); buf_u16(&b, 0);
    buf_op(&b, 0x0034); buf_rect(&b, mkrect(8, 8, 12, 12));
    buf_op(&b, 0x00D0); buf_u32(&b, 2); buf_u8(&b, 0x11); buf_u8(&b, 0x22);
    buf_op(&b, 0x8001);
    buf_op(&b, 0x001A); buf_u16(&b, 0xFFFF); buf_u16(&b, 0); buf_u16(&b, 0);
    buf_op(&b, 0x0031); buf_rect(&b, mkrect(12, 12, 16, 16));
    uint32_t pic = buf_finish_pict(&b);
    uint32_t dstp = put_rect(mm_new_ptr(8), frame);
    call_trap(0xA8F6, 'V', "LL", pic, dstp);
    CHECK_EQ(get_rgb_pixel(port, 0, 0), 0x000000);
    CHECK_EQ(get_rgb_pixel(port, 7, 7), 0x000000);
    CHECK_EQ(get_rgb_pixel(port, 8, 0), 0x000000);
    CHECK_EQ(get_rgb_pixel(port, 15, 3), 0x000000);
    CHECK_EQ(get_rgb_pixel(port, 8, 4), 0xFFFFFF);
    CHECK_EQ(get_rgb_pixel(port, 15, 7), 0xFFFFFF);
    CHECK_EQ(get_rgb_pixel(port, 0, 8), 0x000000);
    CHECK_EQ(get_rgb_pixel(port, 0, 9), 0xFFFFFF);
    CHECK_EQ(get_rgb_pixel(port, 0, 10), 0x000000);
    CHECK_EQ(get_rgb_pixel(port, 7, 15), 0xFFFFFF);
    CHECK_EQ(get_rgb_pixel(port, 8, 8), 0x00FF00);
    CHECK_EQ(get_rgb_pixel(port, 11, 11), 0x00FF00);
    CHECK_EQ(get_rgb_pixel(port, 12, 8), 0xFFFFFF);
    CHECK_EQ(get_rgb_pixel(port, 12, 12), 0xFF0000);
    CHECK_EQ(get_rgb_pixel(port, 15, 15), 0xFF0000);
    CHECK_EQ(get_rgb_pixel(port, 12, 11), 0xFFFFFF);
    call_trap(0xA8F5, 'V', "L", pic);
    fill_port_rgb(port, 0xFFFFFF);
    buf_init(&b, store, sizeof store);
    memset(store, 0, 10);
    b.n = 2; buf_rect(&b, frame);
    buf_u16(&b, 0x1234); buf_u16(&b, 0x00FF);
    pic = buf_finish_pict(&b);
    call_trap(0xA8F6, 'V', "LL", pic, dstp);
    CHECK_EQ(get_rgb_pixel(port, 0, 0), 0xFFFFFF);
    CHECK_EQ(get_rgb_pixel(port, 12, 12), 0xFFFFFF);
    call_trap(0xA8F5, 'V', "L", pic);
    buf_init(&b, store, sizeof store);
    buf_pict_begin(&b, frame, 0, 0x00480000u, 0x00480000u, frame);
    buf_op(&b, 0x0098); buf_u16(&b, 8); buf_rect(&b, mkrect(0, 0, 8, 8));
    buf_rect(&b, mkrect(0, 0, 8, 8)); buf_rect(&b, mkrect(0, 0, 8, 8)); buf_u16(&b, 0);
    buf_u8(&b, 2); buf_u8(&b, 0xF9);
    pic = mm_new_handle_from(store, (uint32_t)b.n);
    call_trap(0xA8F6, 'V', "LL", pic, dstp);
    CHECK_EQ(get_rgb_pixel(port, 0, 0), 0xFFFFFF);
    CHECK_EQ(get_rgb_pixel(port, 12, 12), 0xFFFFFF);
    call_trap(0xA8F5, 'V', "L", pic);
    buf_init(&b, store, sizeof store);
    buf_pict_begin(&b, frame, 0, 0x00480000u, 0x00480000u, frame);
    buf_op(&b, 0x0099); buf_u16(&b, 8); buf_rect(&b, mkrect(0, 0, 8, 8));
    buf_rect(&b, mkrect(0, 0, 8, 8)); buf_rect(&b, mkrect(0, 0, 8, 8)); buf_u16(&b, 0);
    buf_u16(&b, 64); buf_u16(&b, 0); buf_u16(&b, 0);
    pic = mm_new_handle_from(store, (uint32_t)b.n);
    call_trap(0xA8F6, 'V', "LL", pic, dstp);
    CHECK_EQ(get_rgb_pixel(port, 0, 0), 0xFFFFFF);
    CHECK_EQ(get_rgb_pixel(port, 12, 12), 0xFFFFFF);
    call_trap(0xA8F5, 'V', "L", pic);
    dispose_gworld(port);
    mm_dispose_ptr(out); mm_dispose_ptr(rp);
}

static void test_seed_bitmaps(void) {
    uint32_t src = mm_new_ptr(32), dst = mm_new_ptr(32);
    memset(mem + src, 0, 32);
    memset(mem + dst, 0, 32);
    for (int y = 0; y < 8; y++) bit_put(src, 4, 8, y, 1);
    call_trap(0xA839, 'V', "LLWWWWWW", src, dst, 4, 4, 8, 1, 3, 4);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 16; x++) CHECK_EQ(bit_get(dst, 4, x, y), x < 8 ? 1 : 0);
    memset(mem + dst, 0, 32);
    call_trap(0xA839, 'V', "LLWWWWWW", src, dst, 4, 4, 8, 1, 8, 4);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 16; x++) CHECK_EQ(bit_get(dst, 4, x, y), 0);
    memset(mem + src, 0, 32);
    for (int x = 2; x <= 13; x++) { bit_put(src, 4, x, 1, 1); bit_put(src, 4, x, 6, 1); }
    for (int y = 1; y <= 6; y++) { bit_put(src, 4, 2, y, 1); bit_put(src, 4, 13, y, 1); }
    memset(mem + dst, 0, 32);
    call_trap(0xA838, 'V', "LLWWWW", src, dst, 4, 4, 8, 1);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 16; x++) {
            int inside = (x >= 2 && x <= 13 && y >= 1 && y <= 6);
            CHECK_EQ(bit_get(dst, 4, x, y), inside ? 1 : 0);
        }
    memset(mem + src, 0, 32);
    memset(mem + dst, 0, 32);
    call_trap(0xA838, 'V', "LLWWWW", src, dst, 4, 4, 8, 1);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 16; x++) CHECK_EQ(bit_get(dst, 4, x, y), 0);
    mm_dispose_ptr(src); mm_dispose_ptr(dst);
}

static void test_seed_colour(void) {
    uint32_t main_gd = qd_get_device_list();
    uint32_t gd = main_gd ? deref(main_gd) : 0;
    uint32_t sentinel = 0x12345678u;
    uint32_t oldref = gd ? RD32(gd + 26) : 0;
    if (gd) WR32(gd + 26, sentinel);
    uint32_t out = mm_new_ptr(4), rp = mm_new_ptr(8);
    Rect r8x32 = mkrect(0, 0, 8, 32);
    put_rect(rp, r8x32);
    CHECK_EQ(new_gworld(out, 32, rp, 0, 0, 0), 0);
    uint32_t src_port = RD32(out);
    put_rect(rp, r8x32);
    CHECK_EQ(new_gworld(out, 32, rp, 0, 0, 0), 0);
    uint32_t cur_port = RD32(out);
    put_rect(rp, r8x32);
    CHECK_EQ(new_gworld(out, 1, rp, 0, 0, 0), 0);
    uint32_t dst_port = RD32(out);
    uint32_t src_bits = deref(get_gworld_pixmap(src_port));
    uint32_t dst_bits = deref(get_gworld_pixmap(dst_port));
    uint32_t srp = put_rect(mm_new_ptr(8), mkrect(0, 0, 8, 20));
    uint32_t drp = put_rect(mm_new_ptr(8), mkrect(0, 0,8,20));
    put_rect(srp, mkrect(0, 0, 8, 20));
    put_rect(drp, mkrect(0, 0, 8, 20));
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) put_rgb_pixel(src_port, x, y, 0xFF0000);
    set_gworld(cur_port, main_gd);
    fill_port_rgb(cur_port, 0xFF0000);
    fill_port_rgb(dst_port, 0xFFFFFF);
    call_trap(0xAA50, 'V', "LLLLWWLL", src_bits, dst_bits, srp, drp, 2, 2, 0, 0);
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 16; x++) CHECK_EQ(port_bit(dst_port, x, y), 1);
        for (int x = 16; x < 32; x++) CHECK_EQ(port_bit(dst_port, x, y), 0);
    }
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) put_rgb_pixel(cur_port, x, y, (x == 2 && y == 2) ? 0xFF0000 : 0x0000FF);
    CHECK_EQ(get_rgb_pixel(cur_port, 2, 2), 0xFF0000);
    fill_port_rgb(dst_port, 0xFFFFFF);
    call_trap(0xAA50, 'V', "LLLLWWLL", src_bits, dst_bits, srp, drp, 2, 2, 0, 0);
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 16; x++) CHECK_EQ(port_bit(dst_port, x, y), 1);
        for (int x = 16; x < 32; x++) CHECK_EQ(port_bit(dst_port, x, y), 0);
    }
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) put_rgb_pixel(cur_port, x, y, 0x0000FF);
    fill_port_rgb(dst_port, 0xFFFFFF);
    call_trap(0xAA50, 'V', "LLLLWWLL", src_bits, dst_bits, srp, drp, 2, 2, 0, 0);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) CHECK_EQ(port_bit(dst_port, x, y), 0);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) put_rgb_pixel(src_port, x, y, 0x0000FF);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) put_rgb_pixel(cur_port, x, y, (x == 2 && y == 2) ? 0xFF0000 : 0x0000FF);
    fill_port_rgb(dst_port, 0xFFFFFF);
    call_trap(0xAA50, 'V', "LLLLWWLL", src_bits, dst_bits, srp, drp, 2, 2, 0, 0);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) CHECK_EQ(port_bit(dst_port, x, y), 0);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) put_rgb_pixel(src_port, x, y, x < 16 ? 0xFF0000 : 0x0000FF);
    uint32_t seedred = make_rgb_ptr(0xFF0000);
    uint32_t srp32 = put_rect(mm_new_ptr(8), mkrect(0, 0, 8, 32));
    uint32_t drp32 = put_rect(mm_new_ptr(8), mkrect(0, 0, 8, 32));
    fill_port_rgb(dst_port, 0xFFFFFF);
    call_trap(0xAA4F, 'V', "LLLLLLL", src_bits, dst_bits, srp32, drp32, seedred, 0, 0);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) CHECK_EQ(port_bit(dst_port, x, y), x < 16 ? 1 : 0);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) put_rgb_pixel(src_port, x, y, 0x00FF00);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) put_rgb_pixel(cur_port, x, y, 0x0000FF);
    uint32_t match_proc = make_proc(0x400010);
    uint32_t match_data = 0xCAFEBABEu;
    fill_port_rgb(dst_port, 0xFFFFFF);
    cb_match_calls = 0; cb_match_mode = 0; cb_match_bad = 0; cb_seen_colors = 0;
    cb_seen_matchdata = 0; memset(cb_seen_seed, 0, sizeof cb_seen_seed);
    call_trap(0xAA50, 'V', "LLLLWWLL", src_bits, dst_bits, srp32, drp32, 2, 2, match_proc, match_data);
    CHECK_EQ(cb_match_calls, 1);
    CHECK_EQ(cb_match_bad, 0);
    CHECK_EQ(cb_seen_seed[0], 0);
    CHECK_EQ(cb_seen_seed[1], 0);
    CHECK_EQ(cb_seen_seed[2], 0xFFFF);
    CHECK_EQ(cb_seen_matchdata, match_data);
    CHECK_EQ(cb_seen_colors, 1);
    CHECK_EQ(cb_seen_rgb[0], 0x00FF00u);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) CHECK_EQ(port_bit(dst_port, x, y), 1);
    CHECK_EQ(RD32(gd + 26), sentinel);
    fill_port_rgb(dst_port, 0xFFFFFF);
    cb_match_calls = 0; cb_match_mode = 2; cb_match_bad = 0; cb_seen_colors = 0;
    call_trap(0xAA50, 'V', "LLLLWWLL", src_bits, dst_bits, srp32, drp32, 2, 2, match_proc, match_data);
    CHECK_EQ(cb_match_calls, 1);
    CHECK_EQ(cb_match_bad, 0);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) CHECK_EQ(port_bit(dst_port, x, y), 1);
    CHECK_EQ(RD32(gd + 26), sentinel);
    uint32_t seedred32 = make_rgb_ptr(0xFF0000);
    fill_port_rgb(dst_port, 0xFFFFFF);
    cb_match_calls = 0; cb_match_mode = 1; cb_match_bad = 0; cb_seen_colors = 0;
    memset(cb_seen_seed, 0, sizeof cb_seen_seed);
    call_trap(0xAA4F, 'V', "LLLLLLL", src_bits, dst_bits, srp32, drp32, seedred32, match_proc, match_data);
    CHECK_EQ(cb_match_calls, 1);
    CHECK_EQ(cb_match_bad, 0);
    CHECK_EQ(cb_seen_seed[0], 0xFFFF);
    CHECK_EQ(cb_seen_seed[1], 0);
    CHECK_EQ(cb_seen_seed[2], 0);
    CHECK_EQ(cb_seen_matchdata, match_data);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) CHECK_EQ(port_bit(dst_port, x, y), 1);
    fill_port_rgb(dst_port, 0xFFFFFF);
    cb_match_calls = 0; cb_match_mode = 0; cb_match_bad = 0; cb_seen_colors = 0;
    call_trap(0xAA4F, 'V', "LLLLLLL", src_bits, dst_bits, srp32, drp32, seedred32, match_proc, match_data);
    CHECK_EQ(cb_match_calls, 1);
    CHECK_EQ(cb_match_bad, 0);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) CHECK_EQ(port_bit(dst_port, x, y), 0);
    CHECK_EQ(RD32(gd + 26), sentinel);
    if (gd) WR32(gd + 26, oldref);
    dispose_gworld(dst_port);
    dispose_gworld(cur_port);
    dispose_gworld(src_port);
    mm_dispose_ptr(seedred); mm_dispose_ptr(seedred32);
    mm_dispose_ptr(srp); mm_dispose_ptr(drp); mm_dispose_ptr(srp32); mm_dispose_ptr(drp32);
    mm_dispose_ptr(out); mm_dispose_ptr(rp);
}

static void test_std_traps(void) {
    uint32_t main_gd = qd_get_device_list();
    uint32_t out = mm_new_ptr(4), rp = mm_new_ptr(8);
    Rect bounds = mkrect(0, 0, 32, 32);
    put_rect(rp, bounds);
    CHECK_EQ(new_gworld(out, 32, rp, 0, 0, 0), 0);
    uint32_t port = RD32(out);
    set_gworld(port, main_gd);
    fill_port_rgb(port, 0xFFFFFF);
    uint32_t fg_red = make_rgb_ptr(0xFF0000), bg_blue = make_rgb_ptr(0x0000FF);
    call_trap(0xAA14, 'V', "L", fg_red);
    call_trap(0xAA15, 'V', "L", bg_blue);
    call_trap(0xA89E, 'V', "");
    uint32_t rp1 = mm_new_ptr(8);
    put_rect(rp1, mkrect(1, 1, 4, 4));
    call_trap(0xA8A0, 'V', "WL", 1, rp1);
    CHECK_EQ(get_rgb_pixel(port, 2, 2), 0xFF0000);
    put_rect(rp1, mkrect(1, 6, 4, 9));
    call_trap(0xA8A0, 'V', "WL", 2, rp1);
    CHECK_EQ(get_rgb_pixel(port, 7, 2), 0x0000FF);
    put_rect(rp1, mkrect(1, 11, 4, 14));
    call_trap(0xA8A0, 'V', "WL", 3, rp1);
    CHECK_EQ(get_rgb_pixel(port, 12, 2), 0x000000);
    put_rect(rp1, mkrect(1, 16, 5, 20));
    call_trap(0xA8A0, 'V', "WL", 0, rp1);
    CHECK_EQ(get_rgb_pixel(port, 16, 1), 0xFF0000);
    CHECK_EQ(get_rgb_pixel(port, 18, 3), 0xFFFFFF);
    CHECK_EQ(get_rgb_pixel(port, 19, 4), 0xFF0000);
    uint32_t fillpp = RD32(port + CPORT_FILLPIXPAT);
    uint32_t fr = fillpp ? deref(fillpp) : 0;
    CHECK(fr != 0);
    if (fr) {
        WR16(fr, 0);
        for (int i = 0; i < 8; i++) WR8(fr + 20 + (uint32_t)i, 0xAA);
    }
    put_rect(rp1, mkrect(1, 22, 5, 26));
    call_trap(0xA8A0, 'V', "WL", 4, rp1);
    CHECK_EQ(get_rgb_pixel(port, 22, 1), 0xFF0000);
    CHECK_EQ(get_rgb_pixel(port, 23, 1), 0x0000FF);
    put_rect(rp1, mkrect(6, 1, 14, 9));
    call_trap(0xA8AF, 'V', "WLWW", 1, rp1, 4, 4);
    CHECK_EQ(get_rgb_pixel(port, 5, 10), 0xFF0000);
    CHECK_EQ(get_rgb_pixel(port, 1, 6), 0xFFFFFF);
    put_rect(rp1, mkrect(6, 11, 14, 19));
    call_trap(0xA8B6, 'V', "WL", 1, rp1);
    CHECK_EQ(get_rgb_pixel(port, 15, 10), 0xFF0000);
    CHECK_EQ(get_rgb_pixel(port, 11, 6), 0xFFFFFF);
    put_rect(rp1, mkrect(6, 21, 14, 29));
    call_trap(0xA8BD, 'V', "WLWW", 1, rp1, 0, 360);
    CHECK_EQ(get_rgb_pixel(port, 25, 10), 0xFF0000);
    CHECK_EQ(get_rgb_pixel(port, 21, 6), 0xFFFFFF);
    uint8_t pdata[22];
    pdata[0] = 0; pdata[1] = 22;
    pdata[2] = 0; pdata[3] = 16; pdata[4] = 0; pdata[5] = 2;
    pdata[6] = 0; pdata[7] = 26; pdata[8] = 0; pdata[9] = 10;
    pdata[10] = 0; pdata[11] = 16; pdata[12] = 0; pdata[13] = 2;
    pdata[14] = 0; pdata[15] = 16; pdata[16] = 0; pdata[17] = 10;
    pdata[18] = 0; pdata[19] = 26; pdata[20] = 0; pdata[21] = 6;
    uint32_t polyh = mm_new_handle_from(pdata, 22);
    call_trap(0xA8C5, 'V', "WL", 1, polyh);
    CHECK_EQ(get_rgb_pixel(port, 6, 20), 0xFF0000);
    CHECK_EQ(get_rgb_pixel(port, 2, 20), 0xFFFFFF);
    uint32_t rgnh = call_trap(0xA8D8, 'L', "");
    call_trap(0xA8DE, 'V', "LWWWW", rgnh, 17, 16, 25, 24);
    call_trap(0xA8D1, 'V', "WL", 1, rgnh);
    CHECK_EQ(get_rgb_pixel(port, 20, 20), 0xFF0000);
    CHECK_EQ(get_rgb_pixel(port, 16, 16), 0xFFFFFF);
    call_trap(0xA8D9, 'V', "L", rgnh);
    call_trap(0xA89E, 'V', "");
    call_trap(0xA893, 'V', "WW", 2, 29);
    call_trap(0xA890, 'V', "L", pt_to_l((Point){29, 12}));
    CHECK_EQ(get_rgb_pixel(port, 5, 29), 0xFF0000);
    uint32_t spix = mm_new_ptr(8);
    memset(mem + spix, 0, 8);
    WR8(spix, 0xF0);
    uint32_t sbm = make_bitmap_rec(spix, 1, mkrect(0, 0, 8, 8));
    uint32_t srp = put_rect(mm_new_ptr(8), mkrect(0, 0, 8, 8));
    uint32_t drp = put_rect(mm_new_ptr(8), mkrect(24, 16, 32, 24));
    call_trap(0xA8EB, 'V', "LLLWL", sbm, srp, drp, 0, 0);
    CHECK_EQ(get_rgb_pixel(port, 16, 24), 0xFF0000);
    CHECK_EQ(get_rgb_pixel(port, 20, 24), 0x0000FF);
    CHECK_EQ(get_rgb_pixel(port, 16, 25), 0x0000FF);
    call_trap(0xA887, 'V', "W", 3);
    call_trap(0xA88A, 'V', "W", 12);
    call_trap(0xA888, 'V', "W", 0);
    uint32_t textp = mm_new_ptr(4);
    WR8(textp, 'H'); WR8(textp + 1, 'i');
    uint32_t numerp = mm_new_ptr(4), denomp = mm_new_ptr(4), infop = mm_new_ptr(8);
    wr_pt(numerp, (Point){3, 2});
    wr_pt(denomp, (Point){1, 1});
    WR32(infop, 0xDEADBEEF); WR32(infop + 4, 0xDEADBEEF);
    uint16_t tw = (uint16_t)call_trap(0xA8ED, 'W', "WLLLL", 2, textp, numerp, denomp, infop);
    int basew = text_width(3, 12, 0, (const uint8_t *)"Hi", 2);
    CHECK_EQ((int)(int16_t)tw, basew * 2);
    int fa = 0, fd = 0, fw = 0, fl = 0;
    font_info(3, 12, 0, &fa, &fd, &fw, &fl);
    CHECK_EQ((int)(int16_t)RD16(infop), fa * 3);
    CHECK_EQ((int)(int16_t)RD16(infop + 2), fd * 3);
    CHECK_EQ((int)(int16_t)RD16(infop + 4), fw * 3);
    CHECK_EQ((int)(int16_t)RD16(infop + 6), fl * 3);
    uint32_t page = display_draw_page();
    CHECK(page >= LAYOUT_PIXELS_START && page < LAYOUT_PIXELS_END);
    uint8_t p0 = (uint8_t)PX_RD8(page), p1 = (uint8_t)PX_RD8(page + 1);
    PX_WR8(page, 'H'); PX_WR8(page + 1, 'i');
    uint16_t ptw = (uint16_t)call_trap(0xA8ED, 'W', "WLLLL", 2, page, numerp, denomp, infop);
    CHECK_EQ((int)(int16_t)ptw, basew * 2);
    PX_WR8(page, p0); PX_WR8(page + 1, p1);
    uint32_t tail = LAYOUT_PIXELS_END - 2;
    uint8_t t0 = (uint8_t)PX_RD8(tail), t1 = (uint8_t)PX_RD8(tail + 1);
    PX_WR8(tail, 'H'); PX_WR8(tail + 1, 'i');
    ptw = (uint16_t)call_trap(0xA8ED, 'W', "WLLLL", 100, tail, numerp, denomp, infop);
    CHECK_EQ((int)(int16_t)ptw, basew * 2);
    PX_WR8(tail, t0); PX_WR8(tail + 1, t1);
    uint32_t f8 = put_rect(mm_new_ptr(8), mkrect(0, 0, 8, 8));
    uint32_t pic = call_trap(0xA8F3, 'L', "L", f8);
    CHECK(pic != 0);
    uint32_t getbuf = mm_new_ptr(16);
    memset(mem + getbuf, 0xEE, 16);
    call_trap(0xA8EE, 'V', "LW", getbuf, 10);
    CHECK_EQ(RD16(getbuf), 0);
    CHECK_EQ(RD16(getbuf + 2), 0);
    CHECK_EQ(RD16(getbuf + 4), 0);
    CHECK_EQ(RD16(getbuf + 6), 8);
    CHECK_EQ(RD16(getbuf + 8), 8);
    call_trap(0xA8EE, 'V', "LW", getbuf, 4);
    CHECK_EQ(RD8(getbuf), 0x00);
    CHECK_EQ(RD8(getbuf + 1), 0x11);
    CHECK_EQ(RD8(getbuf + 2), 0x02);
    CHECK_EQ(RD8(getbuf + 3), 0xFF);
    uint32_t rawp = mm_new_ptr(4);
    WR8(rawp, 0x00); WR8(rawp + 1, 0xA0); WR8(rawp + 2, 0x00); WR8(rawp + 3, 0x07);
    call_trap(0xA8F0, 'V', "LW", rawp, 4);
    uint32_t cmth = mm_new_handle(2);
    WR8(deref(cmth), 'X'); WR8(deref(cmth) + 1, 'Y');
    call_trap(0xA8F1, 'V', "WWL", 9, 2, cmth);
    call_trap(0xA8F1, 'V', "WWL", 11, 0, 0);
    call_trap(0xA8F4, 'V', "");
    uint32_t php = deref(pic), plen = mm_handle_size(pic);
    CHECK_EQ(RD16(php + plen - 2), 0x00FF);
    static const uint8_t want[] = {0x00, 0xA0, 0x00, 0x07, 0x00, 0xA1, 0x00, 0x09, 0x00, 0x02,
                                   'X', 'Y', 0x00, 0xA0, 0x00, 0x0B};
    int found = 0;
    for (uint32_t i = 10; i + sizeof want <= plen; i++) {
        if (memcmp(mem + php + i, want, sizeof want) == 0) { found = 1; break; }
    }
    CHECK(found);
    call_trap(0xA8F5, 'V', "L", pic);
    dispose_gworld(port);
    mm_dispose_handle(polyh);
    mm_dispose_handle(cmth);
    mm_dispose_ptr(rp1); mm_dispose_ptr(out); mm_dispose_ptr(rp);
    mm_dispose_ptr(fg_red); mm_dispose_ptr(bg_blue);
    mm_dispose_ptr(srp); mm_dispose_ptr(drp);
    mm_dispose_ptr(textp); mm_dispose_ptr(numerp); mm_dispose_ptr(denomp); mm_dispose_ptr(infop);
    mm_dispose_ptr(f8); mm_dispose_ptr(getbuf); mm_dispose_ptr(rawp);
    mm_dispose_ptr(spix); mm_dispose_ptr(sbm);
}

static void test_depths(void) {
    static const int depths[] = {1, 2, 4, 8, 16, 32};
    uint32_t main_gd = qd_get_device_list();
    uint32_t out = mm_new_ptr(4), pm_out = mm_new_ptr(4), gd_out = mm_new_ptr(4);
    uint32_t gport_out = mm_new_ptr(4), ggdh_out = mm_new_ptr(4), rgb = mm_new_ptr(6);
    uint32_t rp = mm_new_ptr(8);
    Rect bounds = mkrect(5, 7, 21, 39);
    put_rect(rp, bounds);
    for (int i = 0; i < 6; i++) {
        int d = depths[i];
        WR32(out, 0);
        int16_t err = new_gworld(out, d, rp, 0, 0, 0);
        CHECK_EQ(err, 0);
        uint32_t port = RD32(out);
        CHECK(port != 0);
        CHECK(port_is_color(port));
        uint32_t pm = get_gworld_pixmap(port);
        CHECK(pm != 0 && pm == RD32(port + CPORT_PIXMAP));
        uint32_t pmp = deref(pm);
        CHECK(pmp != 0);
        int rb = (int)(((32 * d + 31) / 32) * 4);
        CHECK_EQ(RD16(pmp + 4) & 0x3FFF, rb);
        CHECK((RD16(pmp + 4) & 0x8000) != 0);
        Rect pb = rd_rect(pmp + 6);
        CHECK(pb.top == 5 && pb.left == 7 && pb.bottom == 21 && pb.right == 39);
        CHECK_EQ(RD16(pmp + 32), d);
        CHECK_EQ(get_pix_base_addr(pm), RD32(pmp));
        CHECK(RD32(pmp) != 0);
        CHECK_EQ(pixmap_32bit(pm), d == 32);
        uint32_t ct = RD32(pmp + 42);
        CHECK(ct != 0);
        if (d <= 8) CHECK_EQ((int)(int16_t)RD16(deref(ct) + 6), (1 << d) - 1);
        else CHECK_EQ((int)(int16_t)RD16(deref(ct) + 6), -1);
        CHECK_EQ(get_gworld_device(port), main_gd);
        Surface s = port_surface(port);
        CHECK_EQ(qd_surface_get_raw(&s, 0, 0), qd_rgb_to_raw(d, ct, 0xFFFFFF));
        set_gworld(port, main_gd);
        WR32(gport_out, 0); WR32(ggdh_out, 0);
        get_gworld(gport_out, ggdh_out);
        CHECK_EQ(RD32(gport_out), port);
        CHECK_EQ(RD32(ggdh_out), main_gd);
        rgb_to_mac(0x000000, rgb);
        call_trap(0xAA16, 'V', "WWL", 8, 6, rgb);
        WR32(rgb, 0);
        call_trap(0xAA17, 'V', "WWL", 8, 6, rgb);
        CHECK_EQ(rgb_from_mac(rgb), 0x000000);
        rgb_to_mac(0xFFFFFF, rgb);
        call_trap(0xAA16, 'V', "WWL", 0, 0, rgb);
        WR32(rgb, 0);
        call_trap(0xAA17, 'V', "WWL", 8, 6, rgb);
        CHECK_EQ(rgb_from_mac(rgb), 0x000000);
        CHECK_EQ(get_pixels_state(pm), 0);
        CHECK_EQ(lock_pixels(pm), 1);
        CHECK_EQ(get_pixels_state(pm), 0x80u);
        unlock_pixels(pm);
        CHECK_EQ(get_pixels_state(pm), 0);
        allow_purge_pixels(pm);
        CHECK_EQ(get_pixels_state(pm), 0x40u);
        CHECK_EQ(lock_pixels(pm), 1);
        CHECK_EQ(get_pixels_state(pm), 0x80u);
        allow_purge_pixels(pm);
        CHECK_EQ(get_pixels_state(pm), 0x40u);
        no_purge_pixels(pm);
        CHECK_EQ(get_pixels_state(pm), 0);
        set_pixels_state(pm, 0xC0u);
        CHECK_EQ(get_pixels_state(pm), 0xC0u);
        set_pixels_state(pm, 0xFFu);
        CHECK_EQ(get_pixels_state(pm), 0xC0u);
        CHECK_EQ(qd_done(port), 1);
        dispose_gworld(port);
    }
    for (uint32_t f = 0; f < 3; f++) {
        uint32_t flags = f == 0 ? 0x01u : f == 1 ? 0x40u : 0xC0u;
        WR32(out, 0);
        CHECK_EQ(new_gworld(out, 8, rp, 0, 0, flags), 0);
        uint32_t port = RD32(out), pm = get_gworld_pixmap(port);
        uint32_t st = get_pixels_state(pm);
        if (f == 0 || f == 1) CHECK_EQ(st, 0x40u);
        else CHECK_EQ(st, 0xC0u);
        dispose_gworld(port);
    }
    WR32(out, 0x12345678u);
    CHECK_EQ(new_gworld(out, 3, rp, 0, 0, 0), cDepthErr);
    CHECK_EQ(RD32(out), 0);
    WR32(out, 0x12345678u);
    CHECK_EQ(new_gworld(out, 8, rp, 0, 0, 0), 0);
    uint32_t badport = RD32(out);
    put_rect(rp, mkrect(0, 0, 0, 10));
    WR32(out, 0x12345678u);
    CHECK_EQ(new_gworld(out, 8, rp, 0, 0, 0), paramErr);
    CHECK_EQ(RD32(out), 0);
    dispose_gworld(badport);
    put_rect(rp, mkrect(0, 0, 16, 32));
    WR32(gd_out, 0); WR32(pm_out, 0);
    CHECK_EQ(new_screen_buffer(rp, 1, gd_out, pm_out), 0);
    CHECK_EQ(RD32(gd_out), main_gd);
    uint32_t sbpm = RD32(pm_out);
    CHECK(sbpm != 0 && deref(sbpm) != 0);
    CHECK(get_pix_base_addr(sbpm) != 0);
    CHECK_EQ(RD16(deref(sbpm) + 32), display_depth());
    CHECK_EQ(get_pixels_state(sbpm), 0x40u);
    CHECK_EQ(pixmap_32bit(sbpm), display_depth() == 32);
    dispose_screen_buffer(sbpm);
    CHECK_EQ(mm_handle_size(sbpm), 0u);
    WR32(gd_out, 0); WR32(pm_out, 0);
    CHECK_EQ(new_temp_screen_buffer(rp, 0, gd_out, pm_out), 0);
    uint32_t tbpm = RD32(pm_out);
    CHECK(tbpm != 0 && get_pix_base_addr(tbpm) != 0);
    CHECK_EQ(get_pixels_state(tbpm), 0);
    dispose_screen_buffer(tbpm);
    CHECK_EQ(mm_handle_size(tbpm), 0u);
    mm_dispose_ptr(out); mm_dispose_ptr(pm_out); mm_dispose_ptr(gd_out);
    mm_dispose_ptr(gport_out); mm_dispose_ptr(ggdh_out); mm_dispose_ptr(rgb);
    mm_dispose_ptr(rp);
}

static void test_update_gworld(void) {
    uint32_t out = mm_new_ptr(4);
    uint32_t rgb = mm_new_ptr(6);
    uint32_t rp = mm_new_ptr(8);
    Rect r8 = mkrect(0, 0, 8, 8);
    put_rect(rp, r8);
    CHECK_EQ(new_gworld(out, 8, rp, 0, 0, 0), 0);
    uint32_t port = RD32(out);
    uint32_t pm = get_gworld_pixmap(port);
    uint32_t base0 = get_pix_base_addr(pm);
    uint8_t *pix = mem + base0;
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) pix[y * 8 + x] = (uint8_t)((x + y * 3) & 0xFF);
    set_gworld(port, 0);
    uint32_t flags = update_gworld(out, 0, 0, 0, 0, 0);
    CHECK_EQ(flags, 0);
    CHECK_EQ(get_pix_base_addr(pm), base0);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++)
            CHECK_EQ(mem[get_pix_base_addr(pm) + y * 8 + x], (uint8_t)((x + y * 3) & 0xFF));
    Rect r4 = mkrect(0, 0, 4, 4);
    put_rect(rp, r4);
    uint32_t base_before = get_pix_base_addr(pm);
    flags = update_gworld(out, 0, rp, 0, 0, GW_CLIP_PIX);
    CHECK((flags & GW_REALLOC_PIX) != 0);
    CHECK((flags & GW_CLIP_PIX) != 0);
    CHECK((flags & GW_NEW_ROWBYTES) != 0);
    CHECK((flags & GW_MAP_PIX) == 0);
    CHECK((flags & GW_NEW_DEPTH) == 0);
    uint32_t base1 = get_pix_base_addr(pm);
    CHECK(base1 != 0 && base1 != base_before);
    uint32_t pmp = deref(pm);
    CHECK_EQ(RD16(pmp + 4) & 0x3FFF, 4);
    Rect pr = rd_rect(pmp + 6);
    CHECK(pr.top == 0 && pr.left == 0 && pr.bottom == 4 && pr.right == 4);
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            CHECK_EQ(mem[base1 + y * 4 + x], (uint8_t)((x + y * 3) & 0xFF));
    uint8_t old4[16];
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) old4[y * 4 + x] = mem[base1 + y * 4 + x];
    put_rect(rp, r8);
    flags = update_gworld(out, 0, rp, 0, 0, GW_CLIP_PIX);
    CHECK((flags & GW_CLIP_PIX) != 0);
    CHECK((flags & GW_REALLOC_PIX) != 0);
    CHECK((flags & GW_NEW_ROWBYTES) != 0);
    uint32_t base2 = get_pix_base_addr(pm);
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            CHECK_EQ(mem[base2 + y * 8 + x], old4[y * 4 + x]);
    uint8_t white = (uint8_t)qd_rgb_to_raw(8, RD32(deref(pm) + 42), 0xFFFFFF);
    CHECK_EQ(mem[base2 + 7 * 8 + 7], white);
    Rect r24 = mkrect(0, 0, 4, 2);
    put_rect(rp, r24);
    flags = update_gworld(out, 0, rp, 0, 0, GW_CLIP_PIX);
    CHECK((flags & GW_CLIP_PIX) != 0);
    Surface s = port_surface(port);
    uint32_t stored[2][4];
    for (int x = 0; x < 2; x++)
        for (int y = 0; y < 4; y++) {
            stored[x][y] = (uint32_t)((x * 4 + y + 1) & 0xFF);
            qd_surface_put_raw(&s, x, y, stored[x][y]);
        }
    put_rect(rp, r8);
    flags = update_gworld(out, 0, rp, 0, 0, GW_STRETCH_PIX);
    CHECK((flags & GW_STRETCH_PIX) != 0);
    CHECK((flags & GW_REALLOC_PIX) != 0);
    CHECK((flags & GW_MAP_PIX) == 0);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            uint32_t want = stored[x * 2 / 8][y * 4 / 8];
            CHECK_EQ(surface_raw(port, x, y), want);
        }
    uint32_t ct4_rgbs[16] = {0xFFFFFF, 0xFF0000, 0x00FF00, 0x0000FF, 0x000000, 0xFFFF00,
                             0x00FFFF, 0xFF00FF, 0x808080, 0xC0C0C0, 0x404040, 0x800000,
                             0x008000, 0x000080, 0x808000, 0x008080};
    uint32_t ct4 = make_ctab_rgbs(ct4_rgbs, 16);
    Rect r44 = mkrect(0, 0, 4, 4);
    put_rect(rp, r44);
    dispose_gworld(port);
    CHECK_EQ(new_gworld(out, 4, rp, ct4, 0, 0), 0);
    port = RD32(out);
    set_gworld(port, 0);
    pm = get_gworld_pixmap(port);
    for (int i = 0; i < 16; i++) {
        int x = i & 3, y = i >> 2;
        rgb_to_mac(ct4_rgbs[i], rgb);
        call_trap(0xAA16, 'V', "WWL", x, y, rgb);
    }
    flags = update_gworld(out, 32, rp, 0, 0, 0);
    CHECK((flags & GW_NEW_DEPTH) != 0);
    CHECK((flags & GW_REALLOC_PIX) != 0);
    CHECK((flags & GW_NEW_ROWBYTES) != 0);
    CHECK(pixmap_32bit(pm));
    for (int i = 0; i < 16; i++) {
        int x = i & 3, y = i >> 2;
        WR32(rgb, 0);
        call_trap(0xAA17, 'V', "WWL", x, y, rgb);
        CHECK_EQ(rgb_from_mac(rgb), ct4_rgbs[i]);
    }
    flags = update_gworld(out, 4, rp, ct4, 0, 0);
    CHECK((flags & GW_NEW_DEPTH) != 0);
    CHECK(!pixmap_32bit(pm));
    for (int i = 0; i < 16; i++) {
        int x = i & 3, y = i >> 2;
        WR32(rgb, 0);
        call_trap(0xAA17, 'V', "WWL", x, y, rgb);
        CHECK_EQ(rgb_from_mac(rgb), ct4_rgbs[i]);
    }
    uint32_t ct4b_rgbs[16];
    memcpy(ct4b_rgbs, ct4_rgbs, sizeof ct4b_rgbs);
    ct4b_rgbs[1] = 0x000000;
    ct4b_rgbs[4] = 0xFF0000;
    uint32_t ct4b = make_ctab_rgbs(ct4b_rgbs, 16);
    uint32_t base_before_remap = get_pix_base_addr(pm);
    flags = update_gworld(out, 0, rp, ct4b, 0, GW_CLIP_PIX);
    CHECK((flags & GW_MAP_PIX) != 0);
    WR32(rgb, 0);
    call_trap(0xAA17, 'V', "WWL", 1, 0, rgb);
    CHECK_EQ(rgb_from_mac(rgb), 0xFF0000);
    CHECK_EQ(get_pix_base_addr(pm), base_before_remap);
    Rect moved = mkrect(3, 4, 7, 8);
    put_rect(rp, moved);
    flags = update_gworld(out, 0, rp, 0, 0, 0);
    CHECK((flags & GW_ALIGN_PIX) != 0);
    CHECK((flags & GW_MAP_PIX) == 0);
    Rect nb = rd_rect(deref(pm) + 6);
    CHECK(nb.top == 3 && nb.left == 4 && nb.bottom == 7 && nb.right == 8);
    WR32(rgb, 0);
    call_trap(0xAA17, 'V', "WWL", 5, 3, rgb);
    CHECK_EQ(rgb_from_mac(rgb), 0xFF0000);
    put_rect(rp, r44);
    flags = update_gworld(out, 3, rp, 0, 0, 0);
    CHECK((flags & GW_FLAG_ERR) != 0);
    CHECK_EQ(RD32(out), port);
    CHECK_EQ(get_pix_base_addr(pm), base_before_remap);
    Rect empty = mkrect(0, 0, 0, 10);
    put_rect(rp, empty);
    flags = update_gworld(out, 4, rp, 0, 0, 0);
    CHECK((flags & GW_FLAG_ERR) != 0);
    dispose_gworld(port);
    mm_dispose_handle(ct4);
    mm_dispose_handle(ct4b);
    mm_dispose_ptr(out);
    mm_dispose_ptr(rgb);
    mm_dispose_ptr(rp);
}

static int bytes_contain(const uint8_t *hay, size_t n, const uint8_t *needle, size_t m) {
    if (m == 0 || m > n) return 0;
    for (size_t i = 0; i + m <= n; i++)
        if (!memcmp(hay + i, needle, m)) return 1;
    return 0;
}

enum { SHAPE_W = 40, SHAPE_H = 30 };

static uint32_t make_l_region(int hole) {
    uint32_t rgn = call_trap(0xA8D8, 'L', ""), part = call_trap(0xA8D8, 'L', "");
    call_trap(0xA8DE, 'V', "LWWWW", rgn, 6, 5, 18, 25);
    call_trap(0xA8DE, 'V', "LWWWW", part, 6, 15, 33, 25);
    call_trap(0xA8E5, 'V', "LLL", rgn, part, rgn);
    if (hole) {
        call_trap(0xA8DE, 'V', "LWWWW", part, 11, 10, 13, 13);
        call_trap(0xA8E6, 'V', "LLL", rgn, part, rgn);
    }
    call_trap(0xA8D9, 'V', "L", part);
    return rgn;
}

static int inset_axis_has(uint32_t rgn, int x, int y, int dv) {
    int n = dv < 0 ? -dv : dv;
    for (int i = -n; i <= n; i++) {
        int in = rgn_pt_in(rgn, (Point){(int16_t)(y + i), (int16_t)x});
        if (dv < 0 && in) return 1;
        if (dv >= 0 && !in) return 0;
    }
    return dv >= 0;
}

static void test_inset_region(void) {
    static const int d[][2] = {{1, 1}, {2, 1}, {0, 3}, {4, 0}, {-1, -1}, {-3, -2}, {5, 4}, {0, 0}};
    for (int hole = 0; hole < 2; hole++)
        for (size_t k = 0; k < sizeof d / sizeof d[0]; k++) {
            int dh = d[k][0], dv = d[k][1], n = dh < 0 ? -dh : dh, wrong = 0;
            uint32_t src = make_l_region(hole), rgn = make_l_region(hole);
            call_trap(0xA8E1, 'V', "LWW", rgn, dh, dv);
            for (int y = 0; y < SHAPE_H; y++)
                for (int x = 0; x < SHAPE_W; x++) {
                    int want = dh >= 0;
                    for (int i = -n; i <= n; i++) {
                        int in = inset_axis_has(src, x + i, y, dv);
                        if (dh < 0 && in) want = 1;
                        if (dh >= 0 && !in) want = 0;
                    }
                    if (rgn_pt_in(rgn, (Point){(int16_t)y, (int16_t)x}) != want) wrong++;
                }
            if (wrong) fprintf(stderr, "InsetRgn(%d, %d) hole %d:\n", dh, dv, hole);
            CHECK_EQ(wrong, 0);
            call_trap(0xA8D9, 'V', "L", src);
            call_trap(0xA8D9, 'V', "L", rgn);
        }

    uint32_t rgn = make_l_region(0);
    call_trap(0xA8E1, 'V', "LWW", rgn, 300, 1);
    CHECK_EQ(call_trap(0xA8E2, 'B', "L", rgn), 1);
    Rect b = rgn_bbox(rgn);
    CHECK(b.top == 0 && b.left == 0 && b.bottom == 0 && b.right == 0);
    call_trap(0xA8DE, 'V', "LWWWW", rgn, 6, 5, 18, 25);
    call_trap(0xA8E1, 'V', "LWW", rgn, -300, 2);
    b = rgn_bbox(rgn);
    CHECK(b.top == 7 && b.left == -294 && b.bottom == 23 && b.right == 318);
    call_trap(0xA8D9, 'V', "L", rgn);
}

static int frame_errors(uint32_t port, uint32_t outer, uint32_t inner) {
    int wrong = 0;
    for (int y = 0; y < SHAPE_H; y++)
        for (int x = 0; x < SHAPE_W; x++) {
            Point p = {(int16_t)y, (int16_t)x};
            int want = rgn_pt_in(outer, p) && !rgn_pt_in(inner, p);
            if ((get_rgb_pixel(port, x, y) == 0x000000u) != want) wrong++;
        }
    return wrong;
}

static void test_frame_pen_size(void) {
    uint32_t main_gd = qd_get_device_list();
    uint32_t out = mm_new_ptr(4), rp = put_rect(mm_new_ptr(8), mkrect(0, 0, SHAPE_H, SHAPE_W));
    CHECK_EQ(new_gworld(out, 32, rp, 0, 0, 0), 0);
    uint32_t port = RD32(out);
    set_gworld(port, main_gd);
    uint32_t none = call_trap(0xA8D8, 'L', "");

    static const int pens[][2] = {{1, 1}, {3, 3}, {1, 3}, {3, 1}, {0, 2}, {2, 0}};
    for (size_t k = 0; k < sizeof pens / sizeof pens[0]; k++) {
        int pw = pens[k][0], ph = pens[k][1], draws = pw > 0 && ph > 0;
        uint32_t outer = make_l_region(0), inner = make_l_region(0);
        call_trap(0xA89E, 'V', "");
        call_trap(0xA89B, 'V', "WW", pw, ph);
        if (draws) call_trap(0xA8E1, 'V', "LWW", inner, pw, ph);
        fill_port_rgb(port, 0xFFFFFF);
        call_trap(0xA8D2, 'V', "L", outer);
        CHECK_EQ(frame_errors(port, outer, inner), 0);

        put_rect(rp, mkrect(4, 5, 26, 35));
        for (int oval = 0; oval < 2; oval++) {
            fill_port_rgb(port, 0xFFFFFF);
            if (oval) call_trap(0xA8B7, 'V', "L", rp);
            else call_trap(0xA8B0, 'V', "LWW", rp, 8, 8);
            int top = 0, left = 0;
            while (top < 11 && get_rgb_pixel(port, 20, 4 + top) == 0x000000u) top++;
            while (left < 15 && get_rgb_pixel(port, 5 + left, 15) == 0x000000u) left++;
            CHECK_EQ(top, draws ? ph : 0);
            CHECK_EQ(left, draws ? pw : 0);
        }
        call_trap(0xA8D9, 'V', "L", outer);
        call_trap(0xA8D9, 'V', "L", inner);
    }

    uint32_t shape = make_l_region(1), got = call_trap(0xA8D8, 'L', "");
    call_trap(0xA89E, 'V', "");
    fill_port_rgb(port, 0xFFFFFF);
    call_trap(0xA8DA, 'V', "");
    call_trap(0xA8D2, 'V', "L", shape);
    call_trap(0xA8DB, 'V', "L", got);
    CHECK_EQ(call_trap(0xA8E3, 'B', "LL", shape, got), 1);
    CHECK_EQ(frame_errors(port, none, none), 0);

    call_trap(0xA8D9, 'V', "L", shape);
    call_trap(0xA8D9, 'V', "L", got);
    call_trap(0xA8D9, 'V', "L", none);
    set_gworld(0, main_gd);
    dispose_gworld(port);
    mm_dispose_ptr(rp);
    mm_dispose_ptr(out);
}

static void set_ctab_entry(uint32_t ctab, int i, uint16_t r, uint16_t g, uint16_t b) {
    uint32_t at = deref(ctab) + 8 + (uint32_t)i * 8 + 2;
    WR16(at, r);
    WR16(at + 2, g);
    WR16(at + 4, b);
    WR32(deref(ctab), RD32(deref(ctab)) + 1);   /* ctSeed */
}

static void test_near_matches_on_indexed_surfaces(void) {
    uint32_t rgbs[256];
    for (int i = 0; i < 256; i++) rgbs[i] = 0x404040u + (uint32_t)i;
    rgbs[0] = 0xFFFFFF;
    rgbs[255] = 0x000000;
    uint32_t ctab = make_ctab_rgbs(rgbs, 256);
    set_ctab_entry(ctab, 8, 0x0000, 0x00FA, 0x0000);
    set_ctab_entry(ctab, 9, 0x8000, 0x8000, 0x8000);
    set_ctab_entry(ctab, 10, 0x8000, 0x8000, 0x8000);
    CHECK_EQ(qd_rgb_to_raw(8, ctab, 0x000000), 255);
    CHECK_EQ(qd_rgb_to_raw(8, ctab, 0xFFFFFF), 0);
    CHECK_EQ(qd_rgb_to_raw(8, ctab, 0x808080), 9);

    set_ctab_entry(ctab, 0, 0xFFFF, 0xFF10, 0xFFFF);
    set_ctab_entry(ctab, 20, 0xFFFF, 0xFFFF, 0xFFFF);
    CHECK_EQ(qd_rgb_to_raw(8, ctab, 0xFFFFFF), 20);

    uint32_t main_gd = qd_get_device_list();
    uint32_t out = mm_new_ptr(4), rp = put_rect(mm_new_ptr(8), mkrect(0, 0, 8, 8));
    CHECK_EQ(new_gworld(out, 8, rp, ctab, 0, 0), 0);
    uint32_t port = RD32(out);
    set_gworld(port, main_gd);
    fill_port_rgb(port, 0xFFFFFF);
    call_trap(0xA89E, 'V', "");
    call_trap(0xA862, 'V', "L", 33);
    call_trap(0xA8A2, 'V', "L", rp);
    uint32_t port_ctab = port_surface(port).ctab;
    CHECK_EQ(get_rgb_pixel(port, 4, 4), 0x000000);
    set_ctab_entry(port_ctab, 8, 0x3232, 0x0000, 0x0000);
    CHECK_EQ(get_rgb_pixel(port, 4, 4), 0x000000);

    set_ctab_entry(ctab, 255, 0x7777, 0x7777, 0x7777);
    set_ctab_entry(ctab, 30, 0x0000, 0x0000, 0x0000);
    CHECK_EQ(qd_rgb_to_raw(8, ctab, 0x000000), 30);

    set_gworld(0, main_gd);
    dispose_gworld(port);
    mm_dispose_ptr(rp);
    mm_dispose_ptr(out);
    mm_dispose_handle(ctab);
}

static void test_port_geometry(void) {
    uint32_t main_gd = qd_get_device_list();
    uint32_t out = mm_new_ptr(4), rp = mm_new_ptr(8);
    Rect bounds = mkrect(2, 4, 10, 20);
    put_rect(rp, bounds);
    CHECK_EQ(new_gworld(out, 32, rp, 0, 0, 0), 0);
    uint32_t port = RD32(out);
    CHECK(port != 0 && port_is_color(port));
    set_gworld(port, main_gd);
    uint32_t pm = get_gworld_pixmap(port);
    CHECK(pm != 0);
    Rect pb = rd_rect(deref(pm) + 6);
    CHECK(pb.top == 2 && pb.left == 4 && pb.bottom == 10 && pb.right == 20);
    CHECK_EQ(RD16(deref(pm) + 4) & 0x3FFF, 64);
    Rect pr = rd_rect(port + PORT_RECT);
    CHECK(pr.top == 2 && pr.left == 4 && pr.bottom == 10 && pr.right == 20);
    Rect vis = rgn_bbox(RD32(port + PORT_VIS));
    CHECK(vis.top == 2 && vis.left == 4 && vis.bottom == 10 && vis.right == 20);

    fill_port_rgb(port, 0xFFFFFF);
    put_rgb_pixel(port, 15, 8, 0x0000FF);
    uint32_t fg_red = make_rgb_ptr(0xFF0000);
    call_trap(0xAA14, 'V', "L", fg_red);
    call_trap(0xA89E, 'V', "");
    uint32_t rpaint = put_rect(mm_new_ptr(8), mkrect(2, 4, 10, 20));
    call_trap(0xA876, 'V', "WW", 8, 4);
    pr = rd_rect(port + PORT_RECT);
    CHECK(pr.top == 2 && pr.left == 4 && pr.bottom == 6 && pr.right == 12);
    call_trap(0xA8A2, 'V', "L", rpaint);
    CHECK_EQ(get_rgb_pixel(port, 5, 3), 0xFF0000);
    CHECK_EQ(get_rgb_pixel(port, 8, 3), 0xFF0000);
    CHECK_EQ(get_rgb_pixel(port, 13, 3), 0xFFFFFF);
    CHECK_EQ(get_rgb_pixel(port, 5, 7), 0xFFFFFF);
    CHECK_EQ(get_rgb_pixel(port, 15, 8), 0x0000FF);

    call_trap(0xA878, 'V', "WW", 1, 3);
    pr = rd_rect(port + PORT_RECT);
    CHECK(pr.top == 3 && pr.left == 1 && pr.bottom == 7 && pr.right == 9);
    pb = rd_rect(deref(pm) + 6);
    CHECK(pb.top == 3 && pb.left == 1 && pb.bottom == 11 && pb.right == 17);
    vis = rgn_bbox(RD32(port + PORT_VIS));
    CHECK(vis.top == 3 && vis.left == 1 && vis.bottom == 11 && vis.right == 17);
    CHECK_EQ(get_rgb_pixel(port, 12, 9), 0x0000FF);
    CHECK_EQ(get_rgb_pixel(port, 15, 8), 0xFFFFFF);
    uint32_t pt = mm_new_ptr(4);
    wr_pt(pt, (Point){5, 10});
    call_trap(0xA870, 'V', "L", pt);
    Point q = rd_pt(pt);
    CHECK_EQ(q.v, 2);
    CHECK_EQ(q.h, 9);
    call_trap(0xA871, 'V', "L", pt);
    q = rd_pt(pt);
    CHECK_EQ(q.v, 5);
    CHECK_EQ(q.h, 10);
    call_trap(0xA878, 'V', "WW", 0, 0);
    call_trap(0xA876, 'V', "WW", 16, 8);
    pr = rd_rect(port + PORT_RECT);
    CHECK(pr.top == 0 && pr.left == 0 && pr.bottom == 8 && pr.right == 16);
    pb = rd_rect(deref(pm) + 6);
    CHECK(pb.top == 0 && pb.left == 0 && pb.bottom == 8 && pb.right == 16);

    uint32_t p1 = mm_new_ptr(4), p2 = mm_new_ptr(4);
    wr_pt(p1, (Point){5, 10});
    wr_pt(p2, (Point){3, 4});
    call_trap(0xA87E, 'V', "LL", (uint32_t)pt_to_l((Point){2, 5}), p1);
    q = rd_pt(p1);
    CHECK_EQ(q.v, 7);
    CHECK_EQ(q.h, 15);
    call_trap(0xA87F, 'V', "LL", (uint32_t)pt_to_l((Point){2, 5}), p1);
    q = rd_pt(p1);
    CHECK_EQ(q.v, 5);
    CHECK_EQ(q.h, 10);
    call_trap(0xA880, 'V', "LWW", p1, 9, 4);
    q = rd_pt(p1);
    CHECK_EQ(q.v, 4);
    CHECK_EQ(q.h, 9);
    CHECK_EQ(call_trap(0xA94F, 'L', "LL", 0x000A0014u, 0x00040005u), 0x0006000Fu);
    uint32_t rp2 = mm_new_ptr(8);
    call_trap(0xA8AC, 'V', "LLL", 0x0006000Au, 0x00020014u, rp2);
    Rect r2 = rd_rect(rp2);
    CHECK(r2.top == 2 && r2.left == 10 && r2.bottom == 6 && r2.right == 20);
    CHECK_EQ(call_trap(0xA8AD, 'B', "LL", (uint32_t)pt_to_l((Point){5, 15}), rp2), 1);
    CHECK_EQ(call_trap(0xA8AD, 'B', "LL", (uint32_t)pt_to_l((Point){20, 15}), rp2), 0);
    CHECK_EQ(call_trap(0xA8AD, 'B', "LL", (uint32_t)pt_to_l((Point){5, 15}), rp2), 1);
    CHECK_EQ(call_trap(0xA8AD, 'B', "LL", (uint32_t)pt_to_l((Point){5, 20}), rp2), 0);
    uint32_t r10 = put_rect(mm_new_ptr(8), mkrect(0, 0, 10, 10));
    CHECK_EQ(call_trap(0xA8AD, 'B', "LL", (uint32_t)pt_to_l((Point){5, 5}), r10), 1);
    CHECK_EQ(call_trap(0xA8AD, 'B', "LL", (uint32_t)pt_to_l((Point){5, 20}), r10), 0);

    uint32_t saved_port = qd_port();
    uint32_t pix = mm_new_ptr(32);
    memset(mem + pix, 0, 32);
    uint32_t bmrec = make_bitmap_rec(pix, 2, mkrect(0, 0, 8, 8));
    uint32_t bport = mm_new_ptr(PORT_SIZE + 16);
    call_trap(0xA86D, 'V', "L", bport);
    call_trap(0xA873, 'V', "L", bport);
    call_trap(0xA875, 'V', "L", bmrec);
    uint32_t rpbasic = put_rect(mm_new_ptr(8), mkrect(0, 0, 4, 8));
    call_trap(0xA8A2, 'V', "L", rpbasic);
    CHECK_EQ(bit_get(pix, 2, 0, 0), 1);
    CHECK_EQ(bit_get(pix, 2, 7, 3), 1);
    CHECK_EQ(bit_get(pix, 2, 0, 4), 0);
    CHECK_EQ(bit_get(pix, 2, 7, 7), 0);
    call_trap(0xA873, 'V', "L", saved_port);
    call_trap(0xA87D, 'V', "L", bport);
    mm_dispose_ptr(bport);

    uint32_t rgn = call_trap(0xA8D8, 'L', "");
    CHECK(rgn != 0 && deref(rgn) != 0);
    uint32_t bpix = mm_new_ptr(32);
    memset(mem + bpix, 0, 32);
    for (int y = 3; y < 7; y++)
        for (int x = 2; x < 6; x++) bit_put(bpix, 2, x, y, 1);
    uint32_t brec = make_bitmap_rec(bpix, 2, mkrect(0, 0, 16, 16));
    CHECK_EQ((int16_t)call_trap(0xA8D7, 'W', "LL", rgn, brec), 0);
    Rect rb = rgn_bbox(rgn);
    CHECK(rb.top == 3 && rb.left == 2 && rb.bottom == 7 && rb.right == 6);
    CHECK_EQ(call_trap(0xA8E8, 'B', "LL", (uint32_t)pt_to_l((Point){4, 4}), rgn), 1);
    CHECK_EQ(call_trap(0xA8E8, 'B', "LL", (uint32_t)pt_to_l((Point){4, 8}), rgn), 0);
    uint32_t regh = mm_new_handle(14);
    memcpy(mem + deref(regh), mem + brec, 14);
    uint32_t indirect = mm_new_ptr(8);
    memset(mem + indirect, 0, 8);
    WR32(indirect, regh);
    WR16(indirect + 4, 0xC000);
    uint32_t rgn2 = call_trap(0xA8D8, 'L', "");
    CHECK_EQ((int16_t)call_trap(0xA8D7, 'W', "LL", rgn2, indirect), 0);
    rb = rgn_bbox(rgn2);
    CHECK(rb.top == 3 && rb.left == 2 && rb.bottom == 7 && rb.right == 6);
    uint32_t pmrec = mm_new_ptr(50);
    memset(mem + pmrec, 0, 50);
    WR32(pmrec, bpix);
    WR16(pmrec + 4, (uint16_t)(0x8000 | 2));
    wr_rect(pmrec + 6, mkrect(0, 0, 16, 16));
    WR16(pmrec + 32, 1);
    WR32(pmrec + 42, 0);
    CHECK_EQ((int16_t)call_trap(0xA8D7, 'W', "LL", rgn2, pmrec), 0);
    rb = rgn_bbox(rgn2);
    CHECK(rb.top == 3 && rb.left == 2 && rb.bottom == 7 && rb.right == 6);
    WR16(pmrec + 32, 8);
    CHECK_EQ((int16_t)call_trap(0xA8D7, 'W', "LL", rgn2, pmrec), pixMapTooDeepErr);
    CHECK_EQ((int16_t)call_trap(0xA8D7, 'W', "LL", 0, brec), paramErr);
    CHECK_EQ((int16_t)call_trap(0xA8D7, 'W', "LL", rgn2, 0), paramErr);
    uint32_t bigpix = mm_new_ptr(8190);
    memset(mem + bigpix, 0, 8190);
    for (int y = 0; y < 8190; y += 2) WR8(bigpix + (uint32_t)y, 0x80);
    uint32_t bigrec = make_bitmap_rec(bigpix, 1, mkrect(0, 0, 8190, 1));
    uint32_t rgn3 = call_trap(0xA8D8, 'L', "");
    CHECK_EQ((int16_t)call_trap(0xA8D7, 'W', "LL", rgn3, bigrec), rgnTooBigErr);
    Rect eb = rgn_bbox(rgn3);
    CHECK(eb.top == 0 && eb.left == 0 && eb.bottom == 0 && eb.right == 0);

    uint32_t srcp = put_rect(mm_new_ptr(8), mkrect(0, 0, 10, 20));
    uint32_t dstp = put_rect(mm_new_ptr(8), mkrect(0, 0, 20, 40));
    uint32_t mrp = put_rect(mm_new_ptr(8), mkrect(2, 4, 6, 10));
    uint32_t mpt = mm_new_ptr(4);
    wr_pt(mpt, (Point){5, 10});
    call_trap(0xA8F9, 'V', "LLL", mpt, srcp, dstp);
    Point mp = rd_pt(mpt);
    CHECK_EQ(mp.v, 10);
    CHECK_EQ(mp.h, 20);
    call_trap(0xA8FA, 'V', "LLL", mrp, srcp, dstp);
    Rect mrr = rd_rect(mrp);
    CHECK(mrr.top == 4 && mrr.left == 8 && mrr.bottom == 12 && mrr.right == 20);
    wr_pt(mpt, (Point){5, 10});
    call_trap(0xA8F8, 'V', "LLL", mpt, srcp, dstp);
    mp = rd_pt(mpt);
    CHECK_EQ(mp.v, 10);
    CHECK_EQ(mp.h, 20);
    uint32_t maprgn = call_trap(0xA8D8, 'L', "");
    call_trap(0xA8DE, 'V', "LWWWW", maprgn, 4, 2, 10, 6);
    call_trap(0xA8FB, 'V', "LLL", maprgn, srcp, dstp);
    Rect mbx = rgn_bbox(maprgn);
    CHECK(mbx.top == 4 && mbx.left == 8 && mbx.bottom == 12 && mbx.right == 20);

    call_trap(0xA8D9, 'V', "L", maprgn);
    call_trap(0xA8D9, 'V', "L", rgn3);
    call_trap(0xA8D9, 'V', "L", rgn2);
    call_trap(0xA8D9, 'V', "L", rgn);
    dispose_gworld(port);
    mm_dispose_ptr(bigrec); mm_dispose_ptr(bigpix);
    mm_dispose_ptr(pmrec); mm_dispose_ptr(indirect);
    mm_dispose_handle(regh); mm_dispose_ptr(brec); mm_dispose_ptr(bpix);
    mm_dispose_ptr(mpt); mm_dispose_ptr(srcp); mm_dispose_ptr(dstp); mm_dispose_ptr(mrp);
    mm_dispose_ptr(r10); mm_dispose_ptr(rp2); mm_dispose_ptr(p1); mm_dispose_ptr(p2);
    mm_dispose_ptr(pt); mm_dispose_ptr(rpbasic); mm_dispose_ptr(bmrec); mm_dispose_ptr(pix);
    mm_dispose_ptr(rpaint); mm_dispose_ptr(fg_red);
    mm_dispose_ptr(out); mm_dispose_ptr(rp);
}

static void test_move_port_to(void) {
    uint32_t port = mm_new_ptr(PORT_SIZE);
    call_trap(0xAA00, 'V', "L", port);
    CHECK(port != 0 && port_is_color(port));
    CHECK_EQ(qd_port(), port);

    call_trap(0xA876, 'V', "WW", 100, 80);
    uint32_t clipr = put_rect(mm_new_ptr(8), mkrect(0, 0, 80, 100));
    call_trap(0xA87B, 'V', "L", clipr);

    uint32_t pm = RD32(port + CPORT_PIXMAP);
    uint32_t pmp = deref(pm);
    Rect pr0 = rd_rect(port + PORT_RECT);
    Rect vis0 = rgn_bbox(RD32(port + PORT_VIS));
    Rect clip0 = rgn_bbox(RD32(port + PORT_CLIP));

    uint32_t original[64];
    Surface ps = port_surface(port);
    uint32_t sentinel = qd_rgb_to_raw(ps.depth, ps.ctab, 0x0000FF);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            original[y * 8 + x] = qd_surface_get_raw(&ps, 600 + x, 88 + y);
            qd_surface_put_raw(&ps, 600 + x, 88 + y, sentinel);
        }

    call_trap(0xA877, 'V', "WW", 600, 88);
    Rect pr = rd_rect(port + PORT_RECT);
    CHECK(pr.top == pr0.top && pr.left == pr0.left && pr.bottom == pr0.bottom && pr.right == pr0.right);
    Rect vis = rgn_bbox(RD32(port + PORT_VIS));
    CHECK(vis.top == vis0.top && vis.left == vis0.left && vis.bottom == vis0.bottom && vis.right == vis0.right);
    Rect clip = rgn_bbox(RD32(port + PORT_CLIP));
    CHECK(clip.top == clip0.top && clip.left == clip0.left && clip.bottom == clip0.bottom && clip.right == clip0.right);
    Rect pb = rd_rect(pmp + 6);
    CHECK(pb.top == -88 && pb.left == -600 && pb.bottom == 512 && pb.right == 200);

    uint32_t fg_red = make_rgb_ptr(0xFF0000);
    call_trap(0xAA14, 'V', "L", fg_red);
    uint32_t spix = mm_new_ptr(8);
    memset(mem + spix, 0xFF, 8);
    uint32_t sbm = make_bitmap_rec(spix, 1, mkrect(0, 0, 8, 8));
    uint32_t srp = put_rect(mm_new_ptr(8), mkrect(0, 0, 8, 8));
    uint32_t drp = put_rect(mm_new_ptr(8), mkrect(0, 0, 8, 8));
    call_trap(0xA8EC, 'V', "LLLLWL", sbm, pmp, srp, drp, 0, 0);

    ps = port_surface(port);
    uint32_t want = qd_rgb_to_raw(ps.depth, ps.ctab, 0xFF0000);
    int drawn = 0;
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++)
            if (display_draw_raw(600 + x, 88 + y) == want) drawn++;
    CHECK_EQ(drawn, 64);

    Surface scr = {display_draw_page(), display_row_bytes(), display_depth(), display_bounds(), 0};
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++)
            qd_surface_put_raw(&scr, 600 + x, 88 + y, original[y * 8 + x]);

    call_trap(0xAA02, 'V', "L", port);
    call_trap(0xA873, 'V', "L", 0);
    mm_dispose_ptr(drp); mm_dispose_ptr(srp); mm_dispose_ptr(sbm); mm_dispose_ptr(spix);
    mm_dispose_ptr(fg_red); mm_dispose_ptr(clipr); mm_dispose_ptr(port);
}

static void test_move_port_to_leaves_the_window_where_it_is(void) {
    const Rect content = mkrect(100, 120, 180, 240);
    enum { DOWN = 16, RIGHT = 8, BLACK = 0x000000, WHITE = 0xFFFFFF };
    for (int colour = 0; colour < 2; colour++) {
        uint32_t w = wm_new_window(0, content, "moved port", 1, 0, 0xFFFFFFFFu, 0, 0, colour);
        uint32_t square = put_rect(mm_new_ptr(8), mkrect(0, 0, 4, 4));
        call_trap(0xA873, 'V', "L", w);
        Rect port_rect = rd_rect(w + PORT_RECT);

        call_trap(0xA877, 'V', "WW", content.left + RIGHT, content.top + DOWN);

        Rect now = wm_content_global(w);
        CHECK(now.top == content.top && now.left == content.left && now.bottom == content.bottom && now.right == content.right);
        now = rd_rect(w + PORT_RECT);
        CHECK(now.top == port_rect.top && now.left == port_rect.left && now.bottom == port_rect.bottom);
        Point corner = port_origin(w);
        CHECK_EQ(corner.v, -(content.top + DOWN));
        CHECK_EQ(corner.h, -(content.left + RIGHT));
        call_trap(0xA8A2, 'V', "L", square);
        CHECK_EQ(wm_content_pixel(w, 0, 0), WHITE);
        CHECK_EQ(wm_content_pixel(w, RIGHT, DOWN), BLACK);
        CHECK_EQ(wm_content_pixel(w, RIGHT + 3, DOWN + 3), BLACK);
        CHECK_EQ(wm_content_pixel(w, RIGHT + 4, DOWN), WHITE);

        wm_dispose(w, 1);
        mm_dispose_ptr(square);
    }
}

enum { RED = 0xFF0000, GREEN = 0x00FF00, BLUE = 0x0000FF, SEARCHED_ENTRY = 77, PROTECTION_ERROR = -154 };
static int colour_searches;
static uint32_t searched_colour = RED;

static void answer_colour_search(uint32_t rgb_buf, int *handled, uint32_t *result) {
    colour_searches++;
    *handled = rgb_from_mac(rgb_buf) == searched_colour;
    *result = *handled ? SEARCHED_ENTRY : 0;
    if (rgb_from_mac(rgb_buf) == GREEN) rgb_to_mac(BLUE, rgb_buf);
}

static uint32_t colour_index(uint32_t rgb) {
    uint32_t colour = make_rgb_ptr(rgb), index = call_trap(0xAA33, 'L', "L", colour);
    mm_dispose_ptr(colour);
    return index;
}

static uint32_t drawn_index(uint32_t port, uint32_t rgb) {
    uint32_t colour = make_rgb_ptr(rgb), r = put_rect(mm_new_ptr(8), mkrect(0, 0, 20, 20));
    call_trap(0xAA14, 'V', "L", colour);
    call_trap(0xA8A2, 'V', "L", r);
    mm_dispose_ptr(colour);
    mm_dispose_ptr(r);
    Surface s = port_surface(port);
    return qd_surface_get_raw(&s, 10 - s.bounds.left, 10 - s.bounds.top);
}

static uint32_t menu_bar_index(void) {
    wm_draw_menu_bar();
    Surface s = {display_draw_page(), display_row_bytes(), display_depth(), display_bounds(), 0};
    return qd_surface_get_raw(&s, 100, 2);
}

static int qd_error(void) { return (int16_t)call_trap(0xAA40, 'W', ""); }

static void test_colour_search(void) {
    uint32_t proc = make_proc(0x400010), never_called = make_proc(0x400000);
    uint32_t w = wm_new_window(0, mkrect(60, 60, 100, 100), "search", 1, 0, 0xFFFFFFFFu, 0, 0, 1);
    call_trap(0xA873, 'V', "L", w);
    uint32_t red = colour_index(RED), blue = colour_index(BLUE), gray = colour_index(0x808080);
    CHECK(red != SEARCHED_ENTRY && red != blue);

    in_colour_search = 1;
    call_trap(0xAA3A, 'V', "L", proc);
    CHECK_EQ(colour_index(RED), SEARCHED_ENTRY);
    CHECK_EQ(colour_index(GREEN), blue);
    CHECK_EQ(colour_index(0x808080), gray);
    colour_searches = 0;
    CHECK_EQ(drawn_index(w, RED), SEARCHED_ENTRY);
    CHECK_EQ(colour_searches, 1);
    menu_bar_index();
    searched_colour = 0xFFFFFF;
    CHECK_EQ(menu_bar_index(), SEARCHED_ENTRY);
    searched_colour = RED;

    call_trap(0xAA4C, 'V', "L", never_called);
    CHECK_EQ(colour_index(RED), SEARCHED_ENTRY);
    call_trap(0xAA4C, 'V', "L", proc);
    CHECK_EQ(colour_index(RED), red);
    CHECK_EQ(drawn_index(w, RED), red);
    in_colour_search = 0;
    wm_dispose(w, 1);
}

static void test_reserved_entries_match_no_colour(void) {
    uint32_t w = wm_new_window(0, mkrect(60, 60, 100, 100), "reserve", 1, 0, 0xFFFFFFFFu, 0, 0, 1);
    call_trap(0xA873, 'V', "L", w);
    uint32_t red = colour_index(RED), black = colour_index(0);
    call_trap(0xAA3E, 'V', "WB", red, 1);
    call_trap(0xAA3E, 'V', "WB", black, 1);
    CHECK_EQ(qd_error(), 0);
    call_trap(0xAA3E, 'V', "WB", red, 1);
    CHECK_EQ(qd_error(), PROTECTION_ERROR);
    CHECK(colour_index(RED) != red);
    CHECK(drawn_index(w, RED) != red);
    CHECK(colour_index(0) != black);
    call_trap(0xAA3E, 'V', "WB", red, 0);
    call_trap(0xAA3E, 'V', "WB", black, 0);
    call_trap(0xAA3E, 'V', "WB", black, 0);
    CHECK_EQ(qd_error(), 0);
    CHECK_EQ(colour_index(RED), red);
    CHECK_EQ(colour_index(0), black);
    call_trap(0xAA3E, 'V', "WB", 256, 1);
    CHECK_EQ(qd_error(), -153);
    wm_dispose(w, 1);
}

static void test_devices_and_gray(void) {
    uint32_t main_gd = qd_get_device_list();
    CHECK(main_gd != 0);
    uint32_t gd = deref(main_gd);
    CHECK(gd != 0);
    CHECK_EQ(RD16(gd + 0), 0);
    CHECK_EQ(RD16(gd + 4), 0);
    CHECK(RD16(gd + 2) != 0);
    CHECK_EQ(RD16(gd + 20), 0xFD01);
    Rect mb = rd_rect(gd + 34);
    CHECK(mb.top == 0 && mb.left == 0 && mb.bottom == 600 && mb.right == 800);
    uint32_t main_pm = deref(RD32(gd + 22));
    CHECK(main_pm != 0);
    CHECK_EQ(RD16(main_pm + 32), 8);
    uint32_t main_ct = RD32(main_pm + 42);
    CHECK(main_ct != 0 && deref(main_ct) != 0);
    CHECK_EQ(RD32(deref(main_ct)), 16);
    CHECK_EQ(RD16(deref(main_ct) + 6), 255);

    CHECK_EQ(call_trap(0xAA2A, 'L', ""), main_gd);
    CHECK_EQ(call_trap(0xAA29, 'L', ""), main_gd);
    CHECK_EQ(call_trap(0xAA2B, 'L', "L", main_gd), 0);
    call_trap(0xAA31, 'V', "L", main_gd);
    CHECK_EQ(call_trap(0xAA32, 'L', ""), main_gd);

    for (int d = 1; d <= 8; d *= 2) {
        uint32_t ct = call_trap(0xAA18, 'L', "W", (uint32_t)d);
        CHECK(ct != 0 && deref(ct) != 0);
        uint32_t cp = deref(ct);
        CHECK_EQ(RD32(cp), (uint32_t)(8 + d));
        CHECK_EQ(RD16(cp + 4), 0x8000);
        CHECK_EQ((int16_t)RD16(cp + 6), (1 << d) - 1);
        call_trap(0xAA24, 'V', "L", ct);
        CHECK_EQ(mm_handle_size(ct), 0);
    }

    uint32_t out = mm_new_ptr(4), rp = mm_new_ptr(8);
    put_rect(rp, mkrect(0, 0, 16, 16));
    CHECK_EQ(new_gworld(out, 32, rp, 0, 0, 0), 0);
    uint32_t active_port = RD32(out);
    set_gworld(active_port, main_gd);
    uint32_t seed32 = call_trap(0xAA28, 'L', "");
    CHECK(seed32 >= 1024);
    dispose_gworld(active_port);

    put_rect(rp, mkrect(0, 0, 16, 16));
    CHECK_EQ(new_gworld(out, 8, rp, 0, 0, 0), 0);
    uint32_t port8 = RD32(out);
    set_gworld(port8, main_gd);
    CHECK(call_trap(0xAA28, 'L', "") > seed32);
    dispose_gworld(port8);

    uint32_t ct_rgbs[16];
    for (int i = 0; i < 16; i++)
        ct_rgbs[i] = (uint32_t)(((i & 3) * 0x55) << 16) | (uint32_t)(((i >> 2) & 3) * 0x55) << 8 | (uint32_t)(i * 0x11);
    uint32_t ctcustom = make_ctab_rgbs(ct_rgbs, 16);
    put_rect(rp, mkrect(0, 0, 16, 16));
    CHECK_EQ(new_gworld(out, 4, rp, ctcustom, 0, 0), 0);
    uint32_t port4 = RD32(out);
    set_gworld(port4, main_gd);
    CHECK(call_trap(0xAA28, 'L', "") > seed32 + 1);
    dispose_gworld(port4);

    put_rect(rp, mkrect(0, 0, 16, 16));
    CHECK_EQ(new_gworld(out, 32, rp, 0, 0, 0), 0);
    active_port = RD32(out);
    set_gworld(active_port, main_gd);

    uint32_t gd8 = call_trap(0xAA2F, 'L', "WL", 5, 8);
    CHECK(gd8 != 0 && deref(gd8) != 0);
    uint32_t r8 = deref(gd8);
    CHECK_EQ(RD16(r8 + 0), 5);
    CHECK_EQ(RD16(r8 + 4), 0);
    CHECK_EQ(RD16(r8 + 20), 0x5401);
    Rect g8b = rd_rect(r8 + 34);
    CHECK(g8b.top == 0 && g8b.left == 0 && g8b.bottom == 600 && g8b.right == 800);
    uint32_t pm8h = RD32(r8 + 22);
    uint32_t pm8 = pm8h ? deref(pm8h) : 0;
    CHECK(pm8 != 0);
    CHECK_EQ(RD16(pm8 + 32), 8);
    uint32_t ct8 = RD32(pm8 + 42);
    CHECK(ct8 != 0 && deref(ct8) != 0);
    CHECK_EQ(RD32(deref(ct8)), 16);
    CHECK_EQ(RD16(deref(ct8) + 6), 255);
    CHECK_EQ(call_trap(0xAA2B, 'L', "L", main_gd), gd8);

    uint32_t gd32 = call_trap(0xAA2F, 'L', "WL", 6, 32);
    CHECK(gd32 != 0 && deref(gd32) != 0);
    uint32_t r32 = deref(gd32);
    CHECK_EQ(RD16(r32 + 0), 6);
    CHECK_EQ(RD16(r32 + 4), 2);
    CHECK_EQ(RD16(r32 + 20), 0x5501);
    uint32_t pm32h = RD32(r32 + 22);
    uint32_t pm32 = pm32h ? deref(pm32h) : 0;
    CHECK(pm32 != 0);
    CHECK_EQ(RD16(pm32 + 32), 32);
    uint32_t ct32 = RD32(pm32 + 42);
    CHECK(ct32 != 0 && deref(ct32) != 0);
    CHECK_EQ(RD32(deref(ct32)), 0);
    CHECK_EQ((int16_t)RD16(deref(ct32) + 6), -1);
    CHECK_EQ(call_trap(0xAA2B, 'L', "L", gd8), gd32);
    CHECK_EQ(call_trap(0xAA2B, 'L', "L", gd32), 0);

    CHECK_EQ(call_trap(0xAA2C, 'B', "LW", gd8, 0), 1);
    CHECK_EQ(call_trap(0xAA2C, 'B', "LW", gd8, 1), 0);
    CHECK_EQ(call_trap(0xAA2C, 'B', "LW", gd8, 14), 1);
    call_trap(0xAA2D, 'V', "LWB", gd8, 1, 1);
    CHECK((RD16(r8 + 20) & 2) != 0);
    CHECK_EQ(call_trap(0xAA2C, 'B', "LW", gd8, 1), 1);
    call_trap(0xAA2D, 'V', "LWB", gd8, 1, 0);
    CHECK_EQ(call_trap(0xAA2C, 'B', "LW", gd8, 1), 0);

    uint32_t proc = make_proc(0x400020);
    uint32_t user = 0x11223344u;
    uint32_t rgn = call_trap(0xA8D8, 'L', "");
    call_trap(0xA8DE, 'V', "LWWWW", rgn, 20, 10, 40, 30);
    cb_dev_count = 0;
    call_trap(0xABCA, 'V', "LLLL", rgn, proc, user, 0);
    CHECK_EQ(cb_dev_count, 2);
    CHECK_EQ(cb_dev_gdh[0], main_gd);
    CHECK_EQ(cb_dev_depth[0], 8);
    CHECK_EQ(cb_dev_flags[0], 0xFD01);
    CHECK_EQ(cb_dev_user[0], user);
    CHECK_EQ(cb_dev_gdh[1], gd32);
    CHECK_EQ(cb_dev_depth[1], 32);
    CHECK_EQ(cb_dev_flags[1], 0x5501);
    CHECK_EQ(cb_dev_user[1], user);
    cb_dev_count = 0;
    call_trap(0xABCA, 'V', "LLLL", rgn, proc, user, 1); /* single device pass */
    CHECK_EQ(cb_dev_count, 3);
    CHECK_EQ(cb_dev_gdh[0], main_gd);
    CHECK_EQ(cb_dev_gdh[1], gd8);
    CHECK_EQ(cb_dev_gdh[2], gd32);
    CHECK_EQ(cb_dev_depth[1], 8);
    CHECK_EQ(cb_dev_flags[1], 0x5401);
    cb_dev_count = 0;
    call_trap(0xABCA, 'V', "LLLL", rgn, proc, user, 2); /* dontMatch */
    CHECK_EQ(cb_dev_count, 2);
    CHECK_EQ(cb_dev_gdh[0], main_gd);
    CHECK_EQ(cb_dev_gdh[1], gd32);
    cb_dev_count = 0;
    call_trap(0xABCA, 'V', "LLLL", 0, proc, user, 4); /* all devices, ignore rgn */
    CHECK_EQ(cb_dev_count, 2);
    cb_dev_count = 0;
    call_trap(0xABCA, 'V', "LLLL", 0, proc, user, 0);
    CHECK_EQ(cb_dev_count, 0);
    call_trap(0xA8DE, 'V', "LWWWW", rgn, 0, 0, 0, 0);
    cb_dev_count = 0;
    call_trap(0xABCA, 'V', "LLLL", rgn, proc, user, 0);
    CHECK_EQ(cb_dev_count, 0);
    call_trap(0xA8DE, 'V', "LWWWW", rgn, 20, 10, 40, 30);
    uint32_t gd8ctp = deref(ct8);
    uint32_t oldseed = RD32(gd8ctp);
    WR32(gd8ctp, 0xDEC0ADDEu);
    cb_dev_count = 0;
    call_trap(0xABCA, 'V', "LLLL", rgn, proc, user, 0);
    CHECK_EQ(cb_dev_count, 3);
    CHECK_EQ(cb_dev_gdh[0], main_gd);
    CHECK_EQ(cb_dev_gdh[1], gd8);
    CHECK_EQ(cb_dev_gdh[2], gd32);
    cb_dev_count = 0;
    call_trap(0xABCA, 'V', "LLLL", rgn, proc, user, 2);
    CHECK_EQ(cb_dev_count, 2);
    WR32(gd8ctp, oldseed);

    call_trap(0xAA30, 'V', "L", gd8);
    CHECK_EQ(mm_handle_size(gd8), 0);
    CHECK_EQ(call_trap(0xAA2B, 'L', "L", main_gd), gd32);
    CHECK_EQ(call_trap(0xAA2B, 'L', "L", gd32), 0);

    dispose_gworld(active_port);
    put_rect(rp, mkrect(10, 20, 42, 52));
    CHECK_EQ(new_gworld(out, 32, rp, 0, 0, 0), 0);
    active_port = RD32(out);
    set_gworld(active_port, main_gd);
    call_trap(0xA8DE, 'V', "LWWWW", rgn, 100, 605, 200, 610);
    cb_dev_count = 0;
    call_trap(0xABCA, 'V', "LLLL", rgn, proc, user, 0);
    CHECK_EQ(cb_dev_count, 2);
    CHECK_EQ(cb_dev_gdh[0], main_gd);
    CHECK_EQ(cb_dev_gdh[1], gd32);

    uint32_t tm_h = mm_new_handle(62);
    CHECK(tm_h != 0 && deref(tm_h) != 0);
    memset(mem + deref(tm_h), 0, 62);
    call_trap(0xAA2E, 'V', "WLL", 9, 8, tm_h);
    CHECK_EQ(RD16(deref(tm_h) + 0), 9);
    CHECK_EQ(RD16(deref(tm_h) + 20), 0x5401);
    CHECK_EQ(call_trap(0xAA2B, 'L', "L", gd32), tm_h);
    CHECK_EQ(call_trap(0xAA2B, 'L', "L", tm_h), 0);
    call_trap(0xAA2E, 'V', "WLL", 9, 8, tm_h);
    CHECK_EQ(call_trap(0xAA2B, 'L', "L", gd32), tm_h);
    CHECK_EQ(call_trap(0xAA2B, 'L', "L", tm_h), 0);
    call_trap(0xAA30, 'V', "L", tm_h);
    CHECK_EQ(mm_handle_size(tm_h), 0);
    CHECK_EQ(call_trap(0xAA2B, 'L', "L", gd32), 0);

    uint32_t wantp = mm_new_ptr(8);
    put_rect(wantp, mkrect(0, 0, 600, 800));
    CHECK_EQ(call_trap(0xAA27, 'L', "L", wantp), main_gd);
    wr_rect(deref(gd32) + 34, mkrect(0, 0, 600, 1600));
    put_rect(wantp, mkrect(0, 0, 600, 1000));
    CHECK_EQ(call_trap(0xAA27, 'L', "L", wantp), gd32);
    put_rect(wantp, mkrect(0, 0, 600, 800));
    CHECK_EQ(call_trap(0xAA27, 'L', "L", wantp), main_gd);
    wr_rect(deref(gd32) + 34, mkrect(0, 0, 600, 800));
    CHECK_EQ(call_trap(0xAA27, 'L', "L", 0), main_gd);

    uint32_t gd1 = call_trap(0xAA2F, 'L', "WL", 7, 1);
    uint32_t gd4 = call_trap(0xAA2F, 'L', "WL", 8, 4);
    uint32_t gd16 = call_trap(0xAA2F, 'L', "WL", 9, 16);
    CHECK(gd1 != 0 && gd4 != 0 && gd16 != 0);
    uint32_t bgp = mm_new_ptr(6), fgp = mm_new_ptr(6);
    memset(mem + bgp, 0, 6);
    WR16(fgp, 0xFFFF); WR16(fgp + 2, 0xFFFF); WR16(fgp + 4, 0xFFFF);
    call_trap(0xAA31, 'V', "L", main_gd);
    CHECK_EQ(sel_trap(0xAAA2, 0x0C19, 'B', "LLL", main_gd, bgp, fgp), 1);
    CHECK_EQ(RD16(fgp), 0x7777);
    CHECK_EQ(RD16(fgp + 2), 0x7777);
    CHECK_EQ(RD16(fgp + 4), 0x7777);
    WR16(fgp, 0xFFFF); WR16(fgp + 2, 0xFFFF); WR16(fgp + 4, 0xFFFF);
    CHECK_EQ(sel_trap(0xAAA2, 0x000A0C19u, 'B', "LLL", main_gd, bgp, fgp), 1);
    CHECK_EQ(RD16(fgp), 0x7777);
    WR16(fgp, 0xFFFF); WR16(fgp + 2, 0xFFFF); WR16(fgp + 4, 0xFFFF);
    CHECK_EQ(sel_trap(0xAAA2, 0x0C19, 'B', "LLL", gd1, bgp, fgp), 0);
    CHECK_EQ(RD16(fgp), 0xFFFF);
    CHECK_EQ(RD16(fgp + 2), 0xFFFF);
    CHECK_EQ(RD16(fgp + 4), 0xFFFF);
    WR16(fgp, 0xFFFF); WR16(fgp + 2, 0xFFFF); WR16(fgp + 4, 0xFFFF);
    CHECK_EQ(sel_trap(0xAAA2, 0x0C19, 'B', "LLL", gd4, bgp, fgp), 1);
    CHECK_EQ(RD16(fgp), 0x8080);
    CHECK_EQ(RD16(fgp + 2), 0x8080);
    CHECK_EQ(RD16(fgp + 4), 0x8080);
    WR16(fgp, 0xFFFF); WR16(fgp + 2, 0xFFFF); WR16(fgp + 4, 0xFFFF);
    CHECK_EQ(sel_trap(0xAAA2, 0x0C19, 'B', "LLL", gd16, bgp, fgp), 1);
    CHECK_EQ(RD16(fgp), 0x7BDE);
    CHECK_EQ(RD16(fgp + 2), 0x7BDE);
    CHECK_EQ(RD16(fgp + 4), 0x7BDE);
    WR16(fgp, 0xFFFF); WR16(fgp + 2, 0xFFFF); WR16(fgp + 4, 0xFFFF);
    CHECK_EQ(sel_trap(0xAAA2, 0x0C19, 'B', "LLL", gd32, bgp, fgp), 1);
    CHECK_EQ(RD16(fgp), 0x7F7F);
    CHECK_EQ(RD16(fgp + 2), 0x7F7F);
    CHECK_EQ(RD16(fgp + 4), 0x7F7F);
    CHECK_EQ(sel_trap(0xAAA2, 0x0C19, 'B', "LLL", gd32, bgp, 0), 0);
    call_trap(0xAA31, 'V', "L", gd32);
    WR16(fgp, 0xFFFF); WR16(fgp + 2, 0xFFFF); WR16(fgp + 4, 0xFFFF);
    CHECK_EQ(sel_trap(0xAAA2, 0x0C19, 'B', "LLL", 0, bgp, fgp), 1);
    CHECK_EQ(RD16(fgp), 0x7F7F);
    call_trap(0xAA31, 'V', "L", main_gd);

    qd_ext_sel(0x07, 'V', "L", ct32);
    qd_ext_sel(0x07, 'V', "L", 0);
    qd_ext_sel(0x08, 'V', "L", 0);
    qd_ext_sel(0x09, 'V', "L", active_port);
    qd_ext_sel(0x09, 'V', "L", 0);
    qd_ext_sel(0x0A, 'V', "L", main_gd);
    qd_ext_sel(0x0A, 'V', "L", 0);

    call_trap(0xAA30, 'V', "L", main_gd);
    CHECK(mm_handle_size(main_gd) > 0);
    CHECK_EQ(call_trap(0xAA2A, 'L', ""), main_gd);

    uint32_t saved_port = qd_port();
    uint32_t bport = mm_new_ptr(PORT_SIZE + 16);
    call_trap(0xA86D, 'V', "L", bport);
    call_trap(0xA873, 'V', "L", bport);
    CHECK(call_trap(0xAA28, 'L', "") >= 1024);
    call_trap(0xA873, 'V', "L", saved_port);
    call_trap(0xA87D, 'V', "L", bport);
    mm_dispose_ptr(bport);

    call_trap(0xAA30, 'V', "L", gd16);
    call_trap(0xAA30, 'V', "L", gd4);
    call_trap(0xAA30, 'V', "L", gd1);
    call_trap(0xAA30, 'V', "L", gd32);
    CHECK_EQ(call_trap(0xAA2B, 'L', "L", main_gd), 0);
    mm_dispose_handle(ctcustom);
    call_trap(0xA8D9, 'V', "L", rgn);
    dispose_gworld(active_port);
    mm_dispose_ptr(wantp); mm_dispose_ptr(fgp); mm_dispose_ptr(bgp);
    mm_dispose_ptr(rp); mm_dispose_ptr(out);
}

static void check_std_cursor(uint32_t stdh, uint32_t curh, uint32_t arrow) {
    CHECK(stdh != 0 && stdh != curh && stdh != arrow);
    CHECK(deref(stdh) != 0);
    CHECK_EQ(mm_handle_size(stdh), 68u);
    uint32_t sp = deref(stdh);
    int nonzero_data = 0, nonzero_mask = 0;
    for (int j = 0; j < 16; j++) {
        if (RD16(sp + (uint32_t)(j * 2))) nonzero_data = 1;
        if (RD16(sp + 32u + (uint32_t)(j * 2))) nonzero_mask = 1;
    }
    CHECK(nonzero_data);
    CHECK(nonzero_mask);
    Point shot = rd_pt(sp + 64);
    CHECK(shot.v >= 0 && shot.v < 16 && shot.h >= 0 && shot.h < 16);
}

static void check_program_arrow(void) {
    uint32_t arrow = RD32(LAYOUT_A5) - 108;
    CHECK_EQ(RD16(arrow), 0x0000);
    CHECK_EQ(RD16(arrow + 2), 0x4000);
    CHECK_EQ(RD16(arrow + 32), 0xC000);
    CHECK_EQ(RD16(arrow + 34), 0xE000);
    CHECK_EQ(RD32(arrow + 64), 0x00010001);
    for (int i = 0; i < 8; i++) CHECK_EQ(RD8(arrow + 68 + i), i % 2 ? 0xDD : 0x77);
}

static void test_cursors(void) {
    Point m = plat_mouse();
    CHECK_EQ(m.v, 300);
    CHECK_EQ(m.h, 400);
    call_trap(0xA850, 'V', "");
    Rect r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 299 && r.left == 399 && r.bottom == 315 && r.right == 415);
    uint32_t curh = RD32(LM_TheCrsr);
    CHECK(curh != 0 && deref(curh) != 0);
    CHECK_EQ(mm_handle_size(curh), 68);
    uint32_t cp = deref(curh);
    CHECK_EQ(RD16(cp + 0), 0x0000);
    CHECK_EQ(RD16(cp + 2), 0x4000);
    CHECK_EQ(RD16(cp + 32), 0xC000);
    CHECK_EQ(RD16(cp + 34), 0xE000);
    Point hot = rd_pt(cp + 64);
    CHECK(hot.v == 1 && hot.h == 1);

    uint32_t arrow = call_trap(0xA9B9, 'L', "W", 128);
    CHECK(arrow != 0 && arrow != curh);
    CHECK_EQ(RD16(deref(arrow)), 0x0000);
    CHECK_EQ(RD16(deref(arrow) + 32), 0xC000);
    Point ahot = rd_pt(deref(arrow) + 64);
    CHECK(ahot.v == 1 && ahot.h == 1);
    uint32_t std_cursors[4];
    for (int i = 0; i < 4; i++) {
        int16_t id = (int16_t)(i + 1);
        uint32_t stdh = call_trap(0xA9B9, 'L', "W", (uint16_t)id);
        std_cursors[i] = stdh;
        check_std_cursor(stdh, curh, arrow);
        CHECK_EQ(call_trap(0xA9B9, 'L', "W", (uint16_t)id), stdh);
    }
    for (int i = 0; i < 4; i++) {
        for (int j = i + 1; j < 4; j++) CHECK(std_cursors[i] != std_cursors[j]);
    }
    CHECK_EQ(call_trap(0xA9B9, 'L', "W", 128), arrow);
    CHECK_EQ(call_trap(0xA9B9, 'L', "W", 129), 0);
    CHECK_EQ(call_trap(0xAA1B, 'L', "W", 128), 0);

    call_trap(0xA852, 'V', "");
    CHECK(rect_empty(rd_rect(LM_CrsrRect)));
    call_trap(0xA852, 'V', "");
    call_trap(0xA853, 'V', "");
    CHECK(rect_empty(rd_rect(LM_CrsrRect)));
    call_trap(0xA853, 'V', "");
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 299 && r.left == 399 && r.bottom == 315 && r.right == 415);

    call_trap(0xA856, 'V', "");
    CHECK(rect_empty(rd_rect(LM_CrsrRect)));
    call_trap(0xA850, 'V', "");
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 299 && r.left == 399 && r.bottom == 315 && r.right == 415);

    uint32_t shieldp = put_rect(mm_new_ptr(8), mkrect(10, 20, 30, 40));
    call_trap(0xA855, 'V', "LL", shieldp, (uint32_t)pt_to_l((Point){5, 6}));
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 299 && r.left == 399 && r.bottom == 315 && r.right == 415);
    mm_dispose_ptr(shieldp);

    uint32_t cdata = mm_new_ptr(68);
    memset(mem + cdata, 0, 68);
    WR16(cdata, 0xFFFF);
    WR16(cdata + 32, 0xFFFF);
    WR16(cdata + 64, 3);
    WR16(cdata + 66, 5);
    call_trap(0xA851, 'V', "L", cdata);
    cp = deref(RD32(LM_TheCrsr));
    CHECK_EQ(RD16(cp), 0xFFFF);
    CHECK_EQ(RD16(cp + 32), 0xFFFF);
    hot = rd_pt(cp + 64);
    CHECK(hot.v == 3 && hot.h == 5);
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 297 && r.left == 395 && r.bottom == 313 && r.right == 411);

    uint32_t program_arrow = RD32(LAYOUT_A5) - 108;
    check_program_arrow();
    call_trap(0xA851, 'V', "L", program_arrow);
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 299 && r.left == 399 && r.bottom == 315 && r.right == 415);
    CHECK(memcmp(mem + deref(RD32(LM_TheCrsr)), mem + deref(arrow), 68) == 0);
    call_trap(0xA851, 'V', "L", cdata);

    uint32_t cc_hot = mm_new_handle(88);
    memset(mem + deref(cc_hot), 0, 88);
    wr_pt(deref(cc_hot) + 84, (Point){2, 7});
    call_trap(0xAA1C, 'V', "L", cc_hot);
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 298 && r.left == 393 && r.bottom == 314 && r.right == 409);
    call_trap(0xA851, 'V', "L", cdata);
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 297 && r.left == 395 && r.bottom == 313 && r.right == 411);
    call_trap(0xAA26, 'V', "L", cc_hot);
    CHECK_EQ(mm_handle_size(cc_hot), 0);
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 297 && r.left == 395 && r.bottom == 313 && r.right == 411);

    uint32_t cc_bad = mm_new_handle(88);
    memset(mem + deref(cc_bad), 0, 88);
    wr_pt(deref(cc_bad) + 84, (Point){20, 30});
    call_trap(0xAA1C, 'V', "L", cc_bad);
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 297 && r.left == 395 && r.bottom == 313 && r.right == 411);
    call_trap(0xAA26, 'V', "L", cc_bad);
    CHECK_EQ(mm_handle_size(cc_bad), 0);
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 297 && r.left == 395 && r.bottom == 313 && r.right == 411);
    call_trap(0xAA1D, 'V', "");
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 297 && r.left == 395 && r.bottom == 313 && r.right == 411);
    CHECK(RD32(LM_TheCrsr) != 0);

    uint32_t cc_live = mm_new_handle(88);
    memset(mem + deref(cc_live), 0, 88);
    wr_pt(deref(cc_live) + 84, (Point){4, 6});
    call_trap(0xAA1C, 'V', "L", cc_live);
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 296 && r.left == 394 && r.bottom == 312 && r.right == 410);
    call_trap(0xAA26, 'V', "L", cc_live);
    CHECK_EQ(mm_handle_size(cc_live), 0);
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 296 && r.left == 394 && r.bottom == 312 && r.right == 410);
    call_trap(0xAA26, 'V', "L", 0);

    call_trap(0xA850, 'V', "");
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 299 && r.left == 399 && r.bottom == 315 && r.right == 415);
    cp = deref(RD32(LM_TheCrsr));
    CHECK_EQ(RD16(cp + 0), 0x0000);
    CHECK_EQ(RD16(cp + 2), 0x4000);
    hot = rd_pt(cp + 64);
    CHECK(hot.v == 1 && hot.h == 1);
    mm_dispose_ptr(cdata);
}

static void test_pixpat_and_modes(void) {
    uint32_t main_gd = qd_get_device_list();
    uint32_t out = mm_new_ptr(4), rp = mm_new_ptr(8);
    put_rect(rp, mkrect(0, 0, 16, 16));
    CHECK_EQ(new_gworld(out, 32, rp, 0, 0, 0), 0);
    uint32_t port = RD32(out);
    set_gworld(port, main_gd);
    fill_port_rgb(port, 0xFFFFFF);
    uint32_t fg_black = make_rgb_ptr(0x000000);
    uint32_t fg_white = make_rgb_ptr(0xFFFFFF);
    uint32_t bk_white = make_rgb_ptr(0xFFFFFF);
    uint32_t fg_green = make_rgb_ptr(0x00FF00);
    uint32_t hil_blue = make_rgb_ptr(0x0000FF);
    call_trap(0xAA14, 'V', "L", fg_black);
    call_trap(0xAA15, 'V', "L", bk_white);
    call_trap(0xA89E, 'V', "");

    uint32_t pp = call_trap(0xAA07, 'L', "");
    CHECK(pp != 0 && deref(pp) != 0);
    CHECK_EQ(mm_handle_size(pp), 28);
    uint32_t ppb = deref(pp);
    CHECK_EQ(RD16(ppb), 1);
    uint32_t pmh = RD32(ppb + 2);
    CHECK(pmh != 0 && deref(pmh) != 0);
    CHECK_EQ(mm_handle_size(pmh), 50);
    uint32_t pmp = deref(pmh);
    CHECK_EQ(RD32(pmp), 0);
    uint32_t main_gd_rec = deref(main_gd);
    uint32_t main_pmh = main_gd_rec ? RD32(main_gd_rec + 22) : 0;
    uint32_t main_pmp = main_pmh ? deref(main_pmh) : 0;
    CHECK(main_pmp != 0);
    for (int i = 4; i < 42; i += 2) CHECK_EQ(RD16(pmp + (uint32_t)i), RD16(main_pmp + (uint32_t)i));
    uint32_t emptyct = RD32(pmp + 42);
    CHECK(emptyct != 0 && mm_handle_size(emptyct) == 8);
    for (int i = 0; i < 8; i++) CHECK_EQ(RD8(deref(emptyct) + (uint32_t)i), 0);
    static const uint32_t child_off[3] = {6, 10, 16};
    for (int k = 0; k < 3; k++) {
        uint32_t h = RD32(ppb + child_off[k]);
        CHECK(h != 0 && mm_handle_size(h) == 8);
        for (int i = 0; i < 8; i++) CHECK_EQ(RD8(deref(h) + (uint32_t)i), 0);
    }
    CHECK_EQ(RD16(ppb + 14), 0);
    for (int i = 0; i < 8; i++) CHECK_EQ(RD8(ppb + 20 + (uint32_t)i), (i & 1) ? 0x55 : 0xAA);

    call_trap(0xAA0D, 'V', "LL", pp, fg_green);
    CHECK_EQ(RD16(ppb), 2);
    for (int i = 0; i < 8; i++) CHECK_EQ(RD8(ppb + 20 + (uint32_t)i), 0);
    uint32_t maph = RD32(ppb + 2);
    CHECK(maph != 0 && mm_handle_size(maph) == 6);
    CHECK_EQ(rgb_from_mac(deref(maph)), 0x00FF00);
    call_trap(0xAA0D, 'V', "LL", pp, 0);
    CHECK_EQ(RD16(ppb), 2);
    maph = RD32(ppb + 2);
    CHECK(maph != 0 && mm_handle_size(maph) == 6);
    for (int i = 0; i < 6; i++) CHECK_EQ(RD8(deref(maph) + (uint32_t)i), 0);
    call_trap(0xAA08, 'V', "L", pp);
    CHECK_EQ(mm_handle_size(pp), 0);
    CHECK_EQ(mm_handle_size(maph), 0);

    uint32_t orig_pn = RD32(port + CPORT_PNPIXPAT);
    uint32_t orig_bk = RD32(port + CPORT_BKPIXPAT);
    CHECK(orig_pn != 0 && orig_bk != 0);
    uint32_t ppg = call_trap(0xAA07, 'L', "");
    call_trap(0xAA0D, 'V', "LL", ppg, fg_green);
    uint32_t ppw = call_trap(0xAA07, 'L', "");
    call_trap(0xAA0D, 'V', "LL", ppw, fg_white);
    call_trap(0xAA0A, 'V', "L", ppg);
    CHECK_EQ(RD32(port + CPORT_PNPIXPAT), ppg);
    call_trap(0xAA0B, 'V', "L", ppw);
    CHECK_EQ(RD32(port + CPORT_BKPIXPAT), ppw);
    call_trap(0xAA0A, 'V', "L", orig_pn);
    call_trap(0xAA0B, 'V', "L", orig_bk);
    CHECK_EQ(RD32(port + CPORT_PNPIXPAT), orig_pn);
    CHECK_EQ(RD32(port + CPORT_BKPIXPAT), orig_bk);

    uint32_t gvh = RD32(port + 8);
    uint32_t gv = gvh ? deref(gvh) : 0;
    CHECK(gv != 0);
    uint32_t opcp = mm_new_ptr(6);
    WR16(opcp, 0x8000); WR16(opcp + 2, 0x4000); WR16(opcp + 4, 0);
    call_trap(0xAA21, 'V', "L", opcp);
    CHECK_EQ(RD16(gv), 0x8000);
    CHECK_EQ(RD16(gv + 2), 0x4000);
    CHECK_EQ(RD16(gv + 4), 0);
    call_trap(0xAA22, 'V', "L", hil_blue);
    CHECK_EQ(rgb_from_mac(gv + 6), 0x0000FF);

    fill_port_rgb(port, 0xFFFFFF);
    uint32_t rfill = put_rect(mm_new_ptr(8), mkrect(0, 0, 4, 4));
    call_trap(0xAA0E, 'V', "LL", rfill, ppg);
    CHECK_EQ(get_rgb_pixel(port, 1, 1), 0x00FF00);
    CHECK_EQ(get_rgb_pixel(port, 5, 1), 0xFFFFFF);
    uint8_t idx[4] = {1, 0, 0, 1};
    uint32_t pppix = make_pixel_pixpat(0xFF0000, 0x0000FF, idx);
    fill_port_rgb(port, 0xFFFFFF);
    uint32_t rpix = put_rect(mm_new_ptr(8), mkrect(4, 0, 8, 4));
    call_trap(0xAA0E, 'V', "LL", rpix, pppix);
    CHECK_EQ(get_rgb_pixel(port, 0, 4), 0x0000FF);
    CHECK_EQ(get_rgb_pixel(port, 1, 4), 0xFF0000);
    CHECK_EQ(get_rgb_pixel(port, 0, 5), 0xFF0000);
    CHECK_EQ(get_rgb_pixel(port, 1, 5), 0x0000FF);
    CHECK_EQ(get_rgb_pixel(port, 4, 4), 0xFFFFFF);

    call_trap(0xA89B, 'V', "WW", 3, 5);
    CHECK_EQ(RD32(port + PORT_PNSIZE), 0x00050003u);
    call_trap(0xA89C, 'V', "W", 50);
    CHECK_EQ(RD16(port + PORT_PNMODE), 50);
    call_trap(0xA89E, 'V', "");
    CHECK_EQ(RD32(port + PORT_PNSIZE), 0x00010001u);
    CHECK_EQ(RD16(port + PORT_PNMODE), 8);
    uint32_t pnpp = RD32(port + CPORT_PNPIXPAT);
    CHECK(pnpp != 0 && deref(pnpp) != 0 && RD16(deref(pnpp)) == 0);
    for (int i = 0; i < 8; i++) CHECK_EQ(RD8(deref(pnpp) + 20 + (uint32_t)i), 0xFF);

    fill_port_rgb(port, 0xFFFFFF);
    call_trap(0xAA0A, 'V', "L", ppg);
    call_trap(0xA89C, 'V', "W", 0);
    call_trap(0xA8A2, 'V', "L", rfill);
    CHECK_EQ(get_rgb_pixel(port, 1, 1), 0x00FF00);
    call_trap(0xAA0A, 'V', "L", orig_pn);
    call_trap(0xA89E, 'V', "");

    fill_port_rgb(port, 0x000000);
    call_trap(0xAA0A, 'V', "L", ppw);
    call_trap(0xA89C, 'V', "W", 32);
    uint32_t rblend = put_rect(mm_new_ptr(8), mkrect(0, 0, 4, 4));
    call_trap(0xA8A2, 'V', "L", rblend);
    CHECK_EQ(get_rgb_pixel(port, 1, 1), 0x804000u);
    call_trap(0xAA0A, 'V', "L", orig_pn);
    call_trap(0xA89E, 'V', "");

    uint8_t old_hilite_mode = RD8(LM_HiliteMode);
    WR8(LM_HiliteMode, 0);
    fill_port_rgb(port, 0xFFFFFF);
    call_trap(0xA89C, 'V', "W", 50);
    call_trap(0xA8A2, 'V', "L", rblend);
    CHECK_EQ(get_rgb_pixel(port, 1, 1), 0x0000FF);
    call_trap(0xA8A2, 'V', "L", rblend);
    CHECK_EQ(get_rgb_pixel(port, 1, 1), 0xFFFFFF);
    WR8(LM_HiliteMode, old_hilite_mode);
    call_trap(0xA89E, 'V', "");

    call_trap(0xAA08, 'V', "L", ppg);
    CHECK_EQ(mm_handle_size(ppg), 0);
    call_trap(0xAA08, 'V', "L", ppw);
    CHECK_EQ(mm_handle_size(ppw), 0);
    call_trap(0xAA08, 'V', "L", pppix);
    CHECK_EQ(mm_handle_size(pppix), 0);
    dispose_gworld(port);
    mm_dispose_ptr(rfill); mm_dispose_ptr(rpix); mm_dispose_ptr(rblend);
    mm_dispose_ptr(opcp); mm_dispose_ptr(fg_black); mm_dispose_ptr(fg_white);
    mm_dispose_ptr(bk_white); mm_dispose_ptr(fg_green); mm_dispose_ptr(hil_blue);
    mm_dispose_ptr(out); mm_dispose_ptr(rp);
}

static void test_pict_colour_roundtrip(void) {
    uint32_t main_gd = qd_get_device_list();
    uint32_t out = mm_new_ptr(4), rp = mm_new_ptr(8);
    put_rect(rp, mkrect(0, 0, 16, 16));
    CHECK_EQ(new_gworld(out, 32, rp, 0, 0, 0), 0);
    uint32_t port = RD32(out);
    set_gworld(port, main_gd);
    fill_port_rgb(port, 0xFFFFFF);
    uint32_t fg_black = make_rgb_ptr(0x000000);
    uint32_t bg_white = make_rgb_ptr(0xFFFFFF);
    uint32_t fg_white = make_rgb_ptr(0xFFFFFF);
    uint32_t bg_black = make_rgb_ptr(0x000000);
    uint32_t col_blue = make_rgb_ptr(0x0000FF);
    uint32_t col_green = make_rgb_ptr(0x00FF00);
    uint32_t col_white = make_rgb_ptr(0xFFFFFF);
    call_trap(0xAA14, 'V', "L", fg_black);
    call_trap(0xAA15, 'V', "L", bg_white);
    call_trap(0xA89E, 'V', "");
    uint32_t zero6 = mm_new_ptr(6);
    memset(mem + zero6, 0, 6);
    call_trap(0xAA21, 'V', "L", zero6);
    call_trap(0xAA22, 'V', "L", col_white);
    uint32_t gv = deref(RD32(port + 8));
    CHECK(gv != 0 && RD16(gv) == 0 && RD16(gv + 2) == 0 && RD16(gv + 4) == 0);
    CHECK_EQ(rgb_from_mac(gv + 6), 0xFFFFFF);

    uint32_t ppgreen = call_trap(0xAA07, 'L', "");
    call_trap(0xAA0D, 'V', "LL", ppgreen, col_green);
    Rect frame = mkrect(0, 0, 16, 16);
    uint32_t framep = put_rect(mm_new_ptr(8), frame);
    uint32_t pic = call_trap(0xA8F3, 'L', "L", framep);
    CHECK(pic != 0 && qd_pict_recording());

    call_trap(0xAA22, 'V', "L", col_blue);
    uint32_t wcp = mm_new_ptr(6);
    WR16(wcp, 0x8000); WR16(wcp + 2, 0x4000); WR16(wcp + 4, 0);
    call_trap(0xAA21, 'V', "L", wcp);
    uint32_t r1 = put_rect(mm_new_ptr(8), mkrect(0, 0, 4, 4));
    call_trap(0xA89C, 'V', "W", 50);
    call_trap(0xA8A2, 'V', "L", r1);
    call_trap(0xAA15, 'V', "L", bg_black);
    uint32_t r2 = put_rect(mm_new_ptr(8), mkrect(4, 0, 8, 4));
    call_trap(0xA8A3, 'V', "L", r2);
    call_trap(0xAA14, 'V', "L", fg_white);
    call_trap(0xA89C, 'V', "W", 32);
    call_trap(0xA8A2, 'V', "L", r2);
    call_trap(0xAA14, 'V', "L", fg_black);
    call_trap(0xAA15, 'V', "L", bg_white);
    uint32_t r3 = put_rect(mm_new_ptr(8), mkrect(8, 0, 12, 4));
    call_trap(0xAA0E, 'V', "LL", r3, ppgreen);
    call_trap(0xA8F4, 'V', "");
    CHECK(!qd_pict_recording());

    uint32_t hp = deref(pic);
    uint32_t hlen = mm_handle_size(pic);
    CHECK(hp != 0 && hlen > 40);
    const uint8_t *hbytes = mem + hp;
    static const uint8_t n_init_hil[8] = {0x00, 0x1D, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    static const uint8_t n_init_op[8] = {0x00, 0x1F, 0, 0, 0, 0, 0, 0};
    static const uint8_t n_hil[8] = {0x00, 0x1D, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF};
    static const uint8_t n_op[8] = {0x00, 0x1F, 0x80, 0x00, 0x40, 0x00, 0x00, 0x00};
    static const uint8_t n_r1[10] = {0x00, 0x31, 0, 0, 0, 0, 0x00, 0x04, 0x00, 0x04};
    static const uint8_t n_bgblack[8] = {0x00, 0x1B, 0, 0, 0, 0, 0, 0};
    static const uint8_t n_r2erase[10] = {0x00, 0x32, 0x00, 0x04, 0, 0, 0x00, 0x08, 0x00, 0x04};
    static const uint8_t n_fgwhite[8] = {0x00, 0x1A, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    static const uint8_t n_r2paint[10] = {0x00, 0x31, 0x00, 0x04, 0, 0, 0x00, 0x08, 0x00, 0x04};
    static const uint8_t n_fillpix[18] = {0x00, 0x14, 0x00, 0x02, 0, 0, 0, 0, 0, 0, 0, 0,
                                          0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00};
    static const uint8_t n_r3[10] = {0x00, 0x34, 0x00, 0x08, 0, 0, 0x00, 0x0C, 0x00, 0x04};
    CHECK(bytes_contain(hbytes, hlen, n_init_hil, sizeof n_init_hil));
    CHECK(bytes_contain(hbytes, hlen, n_init_op, sizeof n_init_op));
    CHECK(bytes_contain(hbytes, hlen, n_hil, sizeof n_hil));
    CHECK(bytes_contain(hbytes, hlen, n_op, sizeof n_op));
    CHECK(bytes_contain(hbytes, hlen, n_r1, sizeof n_r1));
    CHECK(bytes_contain(hbytes, hlen, n_bgblack, sizeof n_bgblack));
    CHECK(bytes_contain(hbytes, hlen, n_r2erase, sizeof n_r2erase));
    CHECK(bytes_contain(hbytes, hlen, n_fgwhite, sizeof n_fgwhite));
    CHECK(bytes_contain(hbytes, hlen, n_r2paint, sizeof n_r2paint));
    CHECK(bytes_contain(hbytes, hlen, n_fillpix, sizeof n_fillpix));
    CHECK(bytes_contain(hbytes, hlen, n_r3, sizeof n_r3));

    uint32_t play_out = mm_new_ptr(4);
    put_rect(rp, mkrect(0, 0, 16, 16));
    CHECK_EQ(new_gworld(play_out, 32, rp, 0, 0, 0), 0);
    uint32_t play_port = RD32(play_out);
    set_gworld(play_port, main_gd);
    fill_port_rgb(play_port, 0xFFFFFF);
    call_trap(0xAA14, 'V', "L", fg_black);
    call_trap(0xAA15, 'V', "L", bg_white);
    call_trap(0xA89E, 'V', "");
    uint32_t dstp = put_rect(mm_new_ptr(8), frame);
    call_trap(0xA8F6, 'V', "LL", pic, dstp);
    CHECK_EQ(get_rgb_pixel(play_port, 1, 1), 0x0000FF);
    CHECK_EQ(get_rgb_pixel(play_port, 1, 5), 0x804000u);
    CHECK_EQ(get_rgb_pixel(play_port, 1, 9), 0x00FF00);
    CHECK_EQ(get_rgb_pixel(play_port, 10, 10), 0xFFFFFF);
    CHECK_EQ(get_rgb_pixel(play_port, 5, 9), 0xFFFFFF);

    call_trap(0xA8F5, 'V', "L", pic);
    call_trap(0xAA08, 'V', "L", ppgreen);
    dispose_gworld(play_port);
    dispose_gworld(port);
    mm_dispose_ptr(framep); mm_dispose_ptr(dstp);
    mm_dispose_ptr(r1); mm_dispose_ptr(r2); mm_dispose_ptr(r3);
    mm_dispose_ptr(zero6); mm_dispose_ptr(wcp);
    mm_dispose_ptr(fg_black); mm_dispose_ptr(bg_white); mm_dispose_ptr(fg_white);
    mm_dispose_ptr(bg_black); mm_dispose_ptr(col_blue); mm_dispose_ptr(col_green);
    mm_dispose_ptr(col_white);
    mm_dispose_ptr(out); mm_dispose_ptr(rp); mm_dispose_ptr(play_out);
}

static void check_palette_entries(uint32_t pal, int count, const uint32_t *want) {
    CHECK(pal != 0 && deref(pal) != 0);
    uint32_t p = deref(pal);
    CHECK_EQ(RD16(p), (uint16_t)count);
    CHECK_EQ(mm_handle_size(pal), (uint32_t)(16 + 16 * count));
    for (int i = 0; i < count; i++) {
        uint32_t e = p + 16 + (uint32_t)i * 16;
        CHECK_EQ(rgb_from_mac(e), want[i]);
        CHECK_EQ(RD16(e + 6), 0);
        CHECK_EQ(RD16(e + 8), 0);
    }
}

static void check_ctab_entries(uint32_t ct, int count, const uint32_t *want) {
    CHECK(ct != 0 && deref(ct) != 0);
    uint32_t p = deref(ct);
    CHECK_EQ(mm_handle_size(ct), (uint32_t)(8 + 8 * count));
    CHECK_EQ(RD16(p + 4), 0x8000);
    CHECK_EQ((int16_t)RD16(p + 6), (int16_t)(count - 1));
    for (int i = 0; i < count; i++) {
        uint32_t e = p + 8 + (uint32_t)i * 8;
        CHECK_EQ(RD16(e), (uint16_t)i);
        CHECK_EQ(rgb_from_mac(e + 2), want[i]);
    }
}

static void check_pu_font(uint32_t info) {
    CHECK_EQ(RD32(info + 84), 1);
    uint32_t fh = RD32(info + 88);
    CHECK(fh != 0 && mm_handle_size(fh) == 26);
    uint32_t fp = deref(fh);
    CHECK_EQ(RD16(fp), 3);
    CHECK_EQ(RD16(fp + 2), 3);
    CHECK_EQ(RD32(fp + 4), 0x00101000u);
    CHECK_EQ(RD32(fp + 8), 0);
    CHECK_EQ(RD32(fp + 12), 0);
    CHECK_EQ(RD32(fp + 16), 0);
    CHECK_EQ(RD16(fp + 20), 3);
    CHECK_EQ(RD32(fp + 22), 0);
    uint32_t nh = RD32(info + 92);
    CHECK(nh != 0 && mm_handle_size(nh) == 7);
    uint32_t np = deref(nh);
    CHECK_EQ(RD8(np), 6);
    CHECK(!memcmp(mem + np + 1, "Geneva", 6));
}

static void check_pu_comments(uint32_t info) {
    CHECK_EQ(RD32(info + 72), 3);
    CHECK_EQ(RD32(info + 76), 2);
    uint32_t ch = RD32(info + 80);
    CHECK(ch != 0 && mm_handle_size(ch) == 8);
    uint32_t cp = deref(ch);
    CHECK_EQ(RD16(cp), 1);
    CHECK_EQ((int16_t)RD16(cp + 2), -5);
    CHECK_EQ(RD16(cp + 4), 2);
    CHECK_EQ((int16_t)RD16(cp + 6), 10);
}

static void test_picture_utilities(void) {
    uint32_t fixture = make_pu_fixture();
    uint32_t info = mm_new_ptr(104);
    CHECK(info != 0);
    memset(mem + info, 0, 104);
    static const uint32_t pal3[3] = {0x0000FF, 0x00FF00, 0xFF0000};
    static const uint32_t pal4[4] = {0x0000FF, 0x00FF00, 0xFF0000, 0x000000};
    static const uint32_t pal5[5] = {0x0000FF, 0x00FF00, 0xFF0000, 0x000000, 0xFFFFFF};
    static const uint32_t ctab5[5] = {0x0000FF, 0x00FF00, 0xFF0000, 0x000000, 0x000000};

    CHECK_EQ(pu_get_pict_info(fixture, info, 0x0F, 4, 0, 0), 0);
    CHECK_EQ(RD16(info + 0), 0);
    CHECK_EQ(RD32(info + 2), 3);
    CHECK_EQ(RD32(info + 14), 0x00600000u);
    CHECK_EQ(RD32(info + 18), 0x00480000u);
    CHECK_EQ(RD16(info + 22), 1);
    Rect sr = rd_rect(info + 24);
    CHECK(sr.top == 0 && sr.left == 0 && sr.bottom == 21 && sr.right == 42);
    CHECK_EQ(RD32(info + 32), 2);
    CHECK_EQ(RD32(info + 36), 0);
    CHECK_EQ(RD32(info + 40), 3);
    for (int off = 44; off <= 68; off += 4) CHECK_EQ(RD32(info + off), 0);
    check_palette_entries(RD32(info + 6), 4, pal4);
    check_ctab_entries(RD32(info + 10), 4, pal4);
    check_pu_comments(info);
    check_pu_font(info);
    pu_free_info(info);

    CHECK_EQ(pu_get_pict_info(fixture, info, 0x1F, 4, 0, 0), 0);
    CHECK_EQ(RD32(info + 2), 3);
    check_palette_entries(RD32(info + 6), 3, pal3);
    check_ctab_entries(RD32(info + 10), 4, pal4);
    check_pu_comments(info);
    check_pu_font(info);
    pu_free_info(info);

    CHECK_EQ(pu_get_pict_info(fixture, info, 0x13, 5, 0, 0), 0);
    CHECK_EQ(RD32(info + 2), 3);
    check_ctab_entries(RD32(info + 10), 5, ctab5);
    check_palette_entries(RD32(info + 6), 3, pal3);
    CHECK_EQ(RD32(info + 72), 0);
    CHECK_EQ(RD32(info + 76), 0);
    CHECK_EQ(RD32(info + 80), 0);
    CHECK_EQ(RD32(info + 84), 0);
    CHECK_EQ(RD32(info + 88), 0);
    CHECK_EQ(RD32(info + 92), 0);
    pu_free_info(info);

    CHECK_EQ(pu_get_pict_info(fixture, info, 0x03, 5, 0, 0), 0);
    check_ctab_entries(RD32(info + 10), 5, ctab5);
    check_palette_entries(RD32(info + 6), 5, pal5);
    CHECK_EQ(RD32(info + 72), 0);
    CHECK_EQ(RD32(info + 84), 0);
    pu_free_info(info);

    CHECK_EQ(pu_get_pict_info(fixture, info, 0x03, 3, 2, 0), 0);
    static const uint32_t med3[3] = {0x0000FF, 0xFF0000, 0x00FF00};
    check_palette_entries(RD32(info + 6), 3, med3);
    check_ctab_entries(RD32(info + 10), 3, med3);
    pu_free_info(info);
    CHECK_EQ(pu_get_pict_info(fixture, info, 0x03, 2, 2, 0), 0);
    static const uint32_t med2[2] = {0x0000FF, 0x00FF00};
    check_palette_entries(RD32(info + 6), 2, med2);
    check_ctab_entries(RD32(info + 10), 2, med2);
    pu_free_info(info);

    uint32_t smallpic = make_pu_small_font_pict();
    CHECK_EQ(pu_get_pict_info(smallpic, info, 0x0C, 0, 0, 0), 0);
    CHECK_EQ(RD32(info + 2), 2);
    CHECK_EQ(RD32(info + 6), 0);
    CHECK_EQ(RD32(info + 10), 0);
    CHECK_EQ(RD32(info + 14), 0x00480000u);
    CHECK_EQ(RD32(info + 18), 0x00480000u);
    sr = rd_rect(info + 24);
    CHECK(sr.top == 0 && sr.left == 0 && sr.bottom == 16 && sr.right == 16);
    CHECK_EQ(RD32(info + 32), 1);
    for (int off = 36; off <= 68; off += 4) CHECK_EQ(RD32(info + off), 0);
    CHECK_EQ(RD32(info + 72), 0);
    CHECK_EQ(RD32(info + 76), 0);
    CHECK_EQ(RD32(info + 80), 0);
    CHECK_EQ(RD32(info + 84), 1);
    uint32_t fh = RD32(info + 88);
    CHECK(fh != 0 && mm_handle_size(fh) == 26);
    uint32_t fp = deref(fh);
    CHECK_EQ(RD16(fp), 50);
    CHECK_EQ(RD16(fp + 2), 3);
    CHECK_EQ(RD32(fp + 4), 0x400u);
    CHECK_EQ(RD32(fp + 8), 0);
    CHECK_EQ(RD32(fp + 12), 0);
    CHECK_EQ(RD32(fp + 16), 0);
    CHECK_EQ(RD16(fp + 20), 4);
    CHECK_EQ(RD32(fp + 22), 0);
    uint32_t nh = RD32(info + 92);
    CHECK(nh != 0 && mm_handle_size(nh) == 7);
    CHECK_EQ(RD8(deref(nh)), 6);
    CHECK(!memcmp(mem + deref(nh) + 1, "Geneva", 6));
    pu_free_info(info);
    CHECK_EQ(pu_get_pict_info(smallpic, info, 0x0F, 0, 0, 0), colorsRequestedErr);

    uint32_t bitspic = make_pu_bits_pict();
    CHECK_EQ(pu_get_pict_info(bitspic, info, 0x03, 1, 0, 0), 0);
    CHECK_EQ(RD32(info + 2), 1);
    CHECK_EQ(RD32(info + 14), 0x00480000u);
    CHECK_EQ(RD32(info + 18), 0x00480000u);
    CHECK_EQ(RD16(info + 22), 1);
    sr = rd_rect(info + 24);
    CHECK(sr.top == 0 && sr.left == 0 && sr.bottom == 1 && sr.right == 8);
    for (int off = 32; off <= 60; off += 4) CHECK_EQ(RD32(info + off), 0);
    CHECK_EQ(RD32(info + 64), 1);
    CHECK_EQ(RD32(info + 68), 0);
    static const uint32_t black1[1] = {0};
    check_ctab_entries(RD32(info + 10), 1, black1);
    check_palette_entries(RD32(info + 6), 1, black1);
    CHECK_EQ(RD32(info + 72), 0);
    CHECK_EQ(RD32(info + 84), 0);
    pu_free_info(info);

    uint32_t out = mm_new_ptr(4), rp = mm_new_ptr(8);
    put_rect(rp, mkrect(0, 0, 4, 4));
    CHECK_EQ(new_gworld(out, 32, rp, 0, 0, 0), 0);
    uint32_t gport = RD32(out);
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) put_rgb_pixel(gport, x, y, (x < 2 && y < 2) ? 0x8000FF : 0x00FFFF);
    uint32_t gpm = get_gworld_pixmap(gport);
    CHECK_EQ(pu_get_pixmap_info(gpm, info, 0x1F, 4, 0, 0), pictInfoVerbErr);
    CHECK_EQ(pu_get_pixmap_info(gpm, info, 0x13, 4, 0, 0), 0);
    CHECK_EQ(RD32(info + 2), 2);
    static const uint32_t pal_cp[2] = {0x00FFFF, 0x8000FF};
    static const uint32_t ctab_cp[4] = {0x00FFFF, 0x8000FF, 0, 0};
    check_palette_entries(RD32(info + 6), 2, pal_cp);
    check_ctab_entries(RD32(info + 10), 4, ctab_cp);
    CHECK_EQ(RD32(info + 14), 0x00480000u);
    CHECK_EQ(RD32(info + 18), 0x00480000u);
    CHECK_EQ(RD16(info + 22), 32);
    sr = rd_rect(info + 24);
    CHECK(sr.top == 0 && sr.left == 0 && sr.bottom == 4 && sr.right == 4);
    CHECK_EQ(RD32(info + 64), 0);
    CHECK_EQ(RD32(info + 68), 1);
    CHECK_EQ(RD32(info + 72), 0);
    CHECK_EQ(RD32(info + 84), 0);
    pu_free_info(info);
    CHECK_EQ(pu_get_pixmap_info(gpm, info, 0x03, 4, 0, 0), 0);
    static const uint32_t pal_cp_bw[4] = {0x00FFFF, 0x8000FF, 0x000000, 0xFFFFFF};
    check_palette_entries(RD32(info + 6), 4, pal_cp_bw);
    check_ctab_entries(RD32(info + 10), 4, ctab_cp);
    pu_free_info(info);

    uint32_t idp = mm_new_ptr(4);
    WR32(idp, 0);
    CHECK_EQ(pu_new_pict_info(idp, 0x1F, 4, 0, 0), 0);
    uint32_t id = RD32(idp);
    CHECK(id != 0);
    CHECK_EQ(pu_record_pict_info(id, fixture), 0);
    CHECK_EQ(pu_record_pixmap_info(id, gpm), 0);
    CHECK_EQ(pu_retrieve_pict_info(id, info, 4), 0);
    CHECK_EQ(RD32(info + 2), 5);
    static const uint32_t pal_merge[4] = {0x00FFFF, 0x0000FF, 0x00FF00, 0x8000FF};
    check_palette_entries(RD32(info + 6), 4, pal_merge);
    check_ctab_entries(RD32(info + 10), 4, pal_merge);
    CHECK_EQ(RD32(info + 14), 0x00600000u);
    CHECK_EQ(RD32(info + 18), 0x00480000u);
    CHECK_EQ(RD16(info + 22), 32);
    sr = rd_rect(info + 24);
    CHECK(sr.top == 0 && sr.left == 0 && sr.bottom == 21 && sr.right == 42);
    CHECK_EQ(RD32(info + 32), 2);
    CHECK_EQ(RD32(info + 40), 3);
    CHECK_EQ(RD32(info + 64), 0);
    CHECK_EQ(RD32(info + 68), 1);
    check_pu_comments(info);
    check_pu_font(info);
    CHECK_EQ(pu_retrieve_pict_info(id, info, 5), colorsRequestedErr);
    CHECK_EQ(pu_retrieve_pict_info(id, info, 0), colorsRequestedErr);
    CHECK_EQ(pu_retrieve_pict_info(id, 0, 4), paramErr);
    pu_free_info(info);
    CHECK_EQ(pu_dispose_pict_info(id), 0);
    CHECK_EQ(pu_dispose_pict_info(id), pictInfoIDErr);

    CHECK_EQ(pu_get_pict_info(fixture, info, 0x0F, 4, 0, 1), pictInfoVersionErr);
    CHECK_EQ(pu_get_pict_info(fixture, info, 0x20, 4, 0, 0), pictInfoVerbErr);
    CHECK_EQ(pu_get_pict_info(fixture, info, 0x03, 0, 0, 0), colorsRequestedErr);
    CHECK_EQ(pu_get_pict_info(fixture, info, 0x03, 4, 3, 0), cantLoadPickMethodErr);
    CHECK_EQ(pu_get_pict_info(fixture, info, 0x03, 4, 128, 0), cantLoadPickMethodErr);
    CHECK_EQ(pu_get_pict_info(fixture, info, 0x03, 4, -1, 0), cantLoadPickMethodErr);
    CHECK_EQ(pu_get_pict_info(fixture, 0, 0x03, 4, 0, 0), paramErr);
    CHECK_EQ(pu_get_pict_info(0, info, 0x03, 4, 0, 0), pictureDataErr);
    uint32_t emptyh = mm_new_empty_handle();
    CHECK_EQ(pu_get_pict_info(emptyh, info, 0x03, 4, 0, 0), pictureDataErr);
    mm_dispose_handle(emptyh);
    CHECK_EQ(pu_get_pixmap_info(0, info, 0x03, 4, 0, 0), pictureDataErr);
    uint32_t emptypm = mm_new_empty_handle();
    CHECK_EQ(pu_get_pixmap_info(emptypm, info, 0x03, 4, 0, 0), pictureDataErr);
    mm_dispose_handle(emptypm);
    CHECK_EQ(pu_new_pict_info(0, 0x03, 4, 0, 0), paramErr);
    CHECK_EQ(pu_new_pict_info(idp, 0x03, 4, 0, 1), pictInfoVersionErr);
    CHECK_EQ(pu_new_pict_info(idp, 0x20, 4, 0, 0), pictInfoVerbErr);
    CHECK_EQ(pu_record_pict_info(0xDEADu, fixture), pictInfoIDErr);
    uint32_t errslotp = mm_new_ptr(4);
    WR32(errslotp, 0);
    CHECK_EQ(pu_new_pict_info(errslotp, 0x03, 4, 0, 0), 0);
    uint32_t errslot = RD32(errslotp);
    CHECK_EQ(pu_record_pict_info(errslot, 0), pictureDataErr);
    uint32_t emptyh2 = mm_new_empty_handle();
    CHECK_EQ(pu_record_pict_info(errslot, emptyh2), pictureDataErr);
    mm_dispose_handle(emptyh2);
    CHECK_EQ(pu_record_pixmap_info(errslot, 0), pictureDataErr);
    uint32_t emptyh3 = mm_new_empty_handle();
    CHECK_EQ(pu_record_pixmap_info(errslot, emptyh3), pictureDataErr);
    mm_dispose_handle(emptyh3);
    CHECK_EQ(pu_dispose_pict_info(errslot), 0);

    uint32_t ids[8];
    uint32_t slotp = mm_new_ptr(4);
    for (int i = 0; i < 8; i++) {
        WR32(slotp, 0);
        CHECK_EQ(pu_new_pict_info(slotp, 0x03, 4, 0, 0), 0);
        ids[i] = RD32(slotp);
        CHECK(ids[i] != 0);
    }
    WR32(slotp, 0);
    CHECK_EQ(pu_new_pict_info(slotp, 0x03, 4, 0, 0), memFullErr);
    CHECK_EQ(RD32(slotp), 0);
    for (int i = 0; i < 8; i++) CHECK_EQ(pu_dispose_pict_info(ids[i]), 0);
    CHECK_EQ(pu_dispose_pict_info(ids[0]), pictInfoIDErr);

    dispose_gworld(gport);
    call_trap(0xA8F5, 'V', "L", fixture);
    call_trap(0xA8F5, 'V', "L", smallpic);
    call_trap(0xA8F5, 'V', "L", bitspic);
    mm_dispose_ptr(slotp); mm_dispose_ptr(errslotp); mm_dispose_ptr(idp);
    mm_dispose_ptr(out); mm_dispose_ptr(rp);
    mm_dispose_ptr(info);
}

#if RT_CPU_PPC
static int import_index(const char *name) {
    for (int i = 0; i < rt_import_count; i++)
        if (strcmp(rt_import_names[i], name) == 0) return i;
    fprintf(stderr, "FAIL import not in rt_import_names: %s\n", name);
    failures++;
    return -1;
}
static uint32_t import_call(const char *name, char ret, const char *args, ...) {
    int idx = import_index(name);
    if (idx < 0) return 0;
    uint32_t save[8];
    for (int i = 0; i < 8; i++) save[i] = ppc.r[3 + i];
    for (int i = 0; i < 8; i++) ppc.r[3 + i] = 0;
    va_list ap;
    va_start(ap, args);
    for (int i = 0; args[i]; i++) {
        uint32_t v = va_arg(ap, uint32_t);
        if (args[i] == 'B') v = v ? 1u : 0u;
        else if (args[i] == 'W') v = (uint32_t)(int32_t)(int16_t)v;
        else if (args[i] == 'C') v &= 0xFFu;
        ppc.r[3 + i] = v;
    }
    va_end(ap);
    ppc_call_import((unsigned)idx);
    uint32_t r = ppc.r[3];
    for (int i = 0; i < 8; i++) ppc.r[3 + i] = save[i];
    if (ret == 'L') return r;
    if (ret == 'W') return (uint32_t)(int32_t)(int16_t)r;
    if (ret == 'B') return (r & 0xFFu) ? 1u : 0u;
    if (ret == 'C') return r & 0xFFu;
    return 0;
}

static void ppc_test_gworld(void) {
    uint32_t main_gd = import_call("GetMainDevice", 'L', "");
    CHECK(main_gd != 0);
    CHECK_EQ(import_call("GetDeviceList", 'L', ""), main_gd);
    uint32_t out = mm_new_ptr(4), rp = mm_new_ptr(8), gportp = mm_new_ptr(4), ggdhp = mm_new_ptr(4);
    uint32_t rgbp = mm_new_ptr(6);
    static const int depths[] = {1, 2, 4, 8, 16, 32};
    put_rect(rp, mkrect(5, 7, 21, 39));
    for (int i = 0; i < 6; i++) {
        int d = depths[i];
        WR32(out, 0);
        CHECK_EQ((int16_t)import_call("NewGWorld", 'W', "LWLLLL", out, (uint32_t)d, rp, 0, 0, 0), 0);
        uint32_t port = RD32(out);
        CHECK(port != 0 && port_is_color(port));
        uint32_t pm = import_call("GetGWorldPixMap", 'L', "L", port);
        CHECK(pm != 0 && pm == RD32(port + CPORT_PIXMAP));
        uint32_t pmp = deref(pm);
        CHECK(pmp != 0);
        int rb = ((32 * d + 31) / 32) * 4;
        CHECK_EQ(RD16(pmp + 4) & 0x3FFF, rb);
        CHECK((RD16(pmp + 4) & 0x8000) != 0);
        Rect pb = rd_rect(pmp + 6);
        CHECK(pb.top == 5 && pb.left == 7 && pb.bottom == 21 && pb.right == 39);
        CHECK_EQ(RD16(pmp + 32), d);
        CHECK_EQ(import_call("GetPixBaseAddr", 'L', "L", pm), RD32(pmp));
        CHECK(RD32(pmp) != 0);
        CHECK_EQ(import_call("PixMap32Bit", 'B', "L", pm), d == 32 ? 1u : 0u);
        CHECK_EQ(import_call("GetGWorldDevice", 'L', "L", port), main_gd);
        import_call("SetGWorld", 'V', "LL", port, main_gd);
        WR32(gportp, 0); WR32(ggdhp, 0);
        import_call("GetGWorld", 'V', "LL", gportp, ggdhp);
        CHECK_EQ(RD32(gportp), port);
        CHECK_EQ(RD32(ggdhp), main_gd);
        CHECK_EQ(import_call("QDDone", 'B', "L", port), 1u);
        CHECK_EQ(import_call("GetPixelsState", 'L', "L", pm), 0u);
        CHECK_EQ(import_call("LockPixels", 'B', "L", pm), 1u);
        CHECK_EQ(import_call("GetPixelsState", 'L', "L", pm), 0x80u);
        import_call("UnlockPixels", 'V', "L", pm);
        CHECK_EQ(import_call("GetPixelsState", 'L', "L", pm), 0u);
        import_call("AllowPurgePixels", 'V', "L", pm);
        CHECK_EQ(import_call("GetPixelsState", 'L', "L", pm), 0x40u);
        import_call("NoPurgePixels", 'V', "L", pm);
        CHECK_EQ(import_call("GetPixelsState", 'L', "L", pm), 0u);
        import_call("SetPixelsState", 'V', "LL", pm, 0xC0u);
        CHECK_EQ(import_call("GetPixelsState", 'L', "L", pm), 0xC0u);
        import_call("SetPixelsState", 'V', "LL", pm, 0xFFu);
        CHECK_EQ(import_call("GetPixelsState", 'L', "L", pm), 0xC0u);
        import_call("SetPixelsState", 'V', "LL", pm, 0u);
        rgb_to_mac(0x000000, rgbp);
        import_call("SetCPixel", 'V', "WWL", 8, 6, rgbp);
        WR32(rgbp, 0);
        import_call("GetCPixel", 'V', "WWL", 8, 6, rgbp);
        CHECK_EQ(rgb_from_mac(rgbp), 0x000000u);
        rgb_to_mac(0xFFFFFF, rgbp);
        import_call("SetCPixel", 'V', "WWL", 0, 0, rgbp);
        WR32(rgbp, 0);
        import_call("GetCPixel", 'V', "WWL", 8, 6, rgbp);
        CHECK_EQ(rgb_from_mac(rgbp), 0x000000u);
        import_call("DisposeGWorld", 'V', "L", port);
    }
    WR32(out, 0x12345678u);
    CHECK_EQ((int16_t)import_call("NewGWorld", 'W', "LWLLLL", out, 3, rp, 0, 0, 0), cDepthErr);
    CHECK_EQ(RD32(out), 0u);
    put_rect(rp, mkrect(0, 0, 0, 10));
    WR32(out, 0x12345678u);
    CHECK_EQ((int16_t)import_call("NewGWorld", 'W', "LWLLLL", out, 8, rp, 0, 0, 0), paramErr);
    CHECK_EQ(RD32(out), 0u);
    put_rect(rp, mkrect(0, 0, 8, 8));
    WR32(out, 0);
    CHECK_EQ((int16_t)import_call("NewGWorld", 'W', "LWLLLL", out, 8, rp, 0, 0, 0xC0u), 0);
    uint32_t flags_port = RD32(out);
    uint32_t flags_pm = import_call("GetGWorldPixMap", 'L', "L", flags_port);
    CHECK_EQ(import_call("GetPixelsState", 'L', "L", flags_pm), 0xC0u);
    import_call("DisposeGWorld", 'V', "L", flags_port);

    uint32_t uout = mm_new_ptr(4), urp = mm_new_ptr(8);
    put_rect(urp, mkrect(0, 0, 8, 8));
    WR32(uout, 0);
    CHECK_EQ((int16_t)import_call("NewGWorld", 'W', "LWLLLL", uout, 8, urp, 0, 0, 0), 0);
    uint32_t uport = RD32(uout);
    uint32_t upm = import_call("GetGWorldPixMap", 'L', "L", uport);
    uint32_t base0 = import_call("GetPixBaseAddr", 'L', "L", upm);
    import_call("SetGWorld", 'V', "LL", uport, main_gd);
    fill_port_rgb(uport, 0xFFFFFF);
    rgb_to_mac(0x000000, rgbp);
    import_call("SetCPixel", 'V', "WWL", 1, 2, rgbp);
    uint32_t flags = import_call("UpdateGWorld", 'L', "LWLLLL", uout, 0, 0, 0, 0, 0);
    CHECK_EQ(flags, 0u);
    CHECK_EQ(import_call("GetPixBaseAddr", 'L', "L", upm), base0);
    put_rect(urp, mkrect(0, 0, 4, 4));
    flags = import_call("UpdateGWorld", 'L', "LWLLLL", uout, 0, urp, 0, 0, GW_CLIP_PIX);
    CHECK((flags & (GW_REALLOC_PIX | GW_CLIP_PIX | GW_NEW_ROWBYTES)) ==
          (GW_REALLOC_PIX | GW_CLIP_PIX | GW_NEW_ROWBYTES));
    CHECK((flags & GW_NEW_DEPTH) == 0);
    uint32_t base1 = import_call("GetPixBaseAddr", 'L', "L", upm);
    CHECK(base1 != 0 && base1 != base0);
    CHECK_EQ(RD16(deref(upm) + 4) & 0x3FFF, 4);
    Rect ub = rd_rect(deref(upm) + 6);
    CHECK(ub.top == 0 && ub.left == 0 && ub.bottom == 4 && ub.right == 4);
    WR32(rgbp, 0);
    import_call("GetCPixel", 'V', "WWL", 1, 2, rgbp);
    CHECK_EQ(rgb_from_mac(rgbp), 0x000000u);
    flags = import_call("UpdateGWorld", 'L', "LWLLLL", uout, 32, urp, 0, 0, 0);
    CHECK((flags & GW_NEW_DEPTH) != 0);
    CHECK((flags & GW_REALLOC_PIX) != 0);
    CHECK_EQ(import_call("PixMap32Bit", 'B', "L", upm), 1u);
    WR32(rgbp, 0);
    import_call("GetCPixel", 'V', "WWL", 1, 2, rgbp);
    CHECK_EQ(rgb_from_mac(rgbp), 0x000000u);
    import_call("DisposeGWorld", 'V', "L", uport);

    put_rect(urp, mkrect(0, 0, 16, 32));
    uint32_t gd_out = mm_new_ptr(4), pm_out = mm_new_ptr(4);
    WR32(gd_out, 0); WR32(pm_out, 0);
    CHECK_EQ((int16_t)import_call("NewScreenBuffer", 'W', "LBLL", urp, 1, gd_out, pm_out), 0);
    CHECK_EQ(RD32(gd_out), main_gd);
    uint32_t sbpm = RD32(pm_out);
    CHECK(sbpm != 0 && deref(sbpm) != 0);
    CHECK(import_call("GetPixBaseAddr", 'L', "L", sbpm) != 0);
    CHECK_EQ(RD16(deref(sbpm) + 32), display_depth());
    CHECK_EQ(import_call("GetPixelsState", 'L', "L", sbpm), 0x40u);
    CHECK_EQ(import_call("PixMap32Bit", 'B', "L", sbpm), display_depth() == 32 ? 1u : 0u);
    import_call("DisposeScreenBuffer", 'V', "L", sbpm);
    CHECK_EQ(mm_handle_size(sbpm), 0u);
    WR32(gd_out, 0); WR32(pm_out, 0);
    CHECK_EQ((int16_t)import_call("NewTempScreenBuffer", 'W', "LBLL", urp, 0, gd_out, pm_out), 0);
    uint32_t tbpm = RD32(pm_out);
    CHECK(tbpm != 0 && import_call("GetPixBaseAddr", 'L', "L", tbpm) != 0);
    CHECK_EQ(import_call("GetPixelsState", 'L', "L", tbpm), 0u);
    import_call("DisposeScreenBuffer", 'V', "L", tbpm);
    CHECK_EQ(mm_handle_size(tbpm), 0u);

    mm_dispose_ptr(out); mm_dispose_ptr(rp); mm_dispose_ptr(gportp); mm_dispose_ptr(ggdhp);
    mm_dispose_ptr(rgbp); mm_dispose_ptr(uout); mm_dispose_ptr(urp);
    mm_dispose_ptr(gd_out); mm_dispose_ptr(pm_out);
}

static void ppc_test_colour_and_shapes(void) {
    uint32_t main_gd = import_call("GetMainDevice", 'L', "");
    uint32_t out = mm_new_ptr(4), rp = mm_new_ptr(8), q = mm_new_ptr(6);
    put_rect(rp, mkrect(0, 0, 32, 32));
    WR32(out, 0);
    CHECK_EQ((int16_t)import_call("NewGWorld", 'W', "LWLLLL", out, 32, rp, 0, 0, 0), 0);
    uint32_t port = RD32(out);
    CHECK(port != 0);
    import_call("SetGWorld", 'V', "LL", port, main_gd);
    uint32_t fg_red = make_rgb_ptr(0xFF0000), bg_blue = make_rgb_ptr(0x0000FF);
    uint32_t fg_black = make_rgb_ptr(0x000000), bg_white = make_rgb_ptr(0xFFFFFF);
    uint32_t fg_green = make_rgb_ptr(0x00FF00), fg_white = make_rgb_ptr(0xFFFFFF);

    import_call("RGBForeColor", 'V', "L", fg_red);
    import_call("RGBBackColor", 'V', "L", bg_blue);
    WR32(q, 0);
    import_call("GetForeColor", 'V', "L", q);
    CHECK_EQ(rgb_from_mac(q), 0xFF0000u);
    WR32(q, 0);
    import_call("GetBackColor", 'V', "L", q);
    CHECK_EQ(rgb_from_mac(q), 0x0000FFu);
    import_call("PenNormal", 'V', "");
    fill_port_rgb(port, 0xFFFFFF);

    uint32_t r = mm_new_ptr(8), patp = mm_new_ptr(8);
    memset(mem + patp, 0xAA, 8);
    put_rect(r, mkrect(1, 1, 4, 4));
    import_call("PaintRect", 'V', "L", r);
    CHECK_EQ(get_rgb_pixel(port, 2, 2), 0xFF0000u);
    put_rect(r, mkrect(1, 6, 4, 9));
    import_call("EraseRect", 'V', "L", r);
    CHECK_EQ(get_rgb_pixel(port, 7, 2), 0x0000FFu);
    put_rect(r, mkrect(1, 11, 4, 14));
    import_call("InvertRect", 'V', "L", r);
    CHECK_EQ(get_rgb_pixel(port, 12, 2), 0x000000u);
    put_rect(r, mkrect(1, 16, 5, 20));
    import_call("FrameRect", 'V', "L", r);
    CHECK_EQ(get_rgb_pixel(port, 16, 1), 0xFF0000u);
    CHECK_EQ(get_rgb_pixel(port, 18, 3), 0xFFFFFFu);
    CHECK_EQ(get_rgb_pixel(port, 19, 4), 0xFF0000u);
    put_rect(r, mkrect(8, 0, 12, 8));
    import_call("FillRect", 'V', "LL", r, patp);
    CHECK_EQ(get_rgb_pixel(port, 0, 8), 0xFF0000u);
    CHECK_EQ(get_rgb_pixel(port, 1, 8), 0x0000FFu);
    put_rect(r, mkrect(6, 1, 14, 9));
    import_call("PaintRoundRect", 'V', "LWW", r, 4, 4);
    CHECK_EQ(get_rgb_pixel(port, 5, 10), 0xFF0000u);
    CHECK_EQ(get_rgb_pixel(port, 1, 6), 0xFFFFFFu);
    put_rect(r, mkrect(6, 11, 14, 19));
    import_call("PaintOval", 'V', "L", r);
    CHECK_EQ(get_rgb_pixel(port, 15, 10), 0xFF0000u);
    CHECK_EQ(get_rgb_pixel(port, 11, 6), 0xFFFFFFu);
    put_rect(r, mkrect(6, 21, 14, 29));
    import_call("FrameOval", 'V', "L", r);
    CHECK_EQ(get_rgb_pixel(port, 25, 10), 0xFFFFFFu);
    int oval_border = 0;
    for (int y = 5; y < 15; y++)
        for (int x = 20; x < 30; x++)
            if (get_rgb_pixel(port, x, y) != 0xFFFFFFu) oval_border++;
    CHECK(oval_border > 0);

    uint32_t pp = import_call("NewPixPat", 'L', "");
    CHECK(pp != 0 && deref(pp) != 0);
    CHECK_EQ(mm_handle_size(pp), 28u);
    uint32_t ppb = deref(pp);
    CHECK_EQ(RD16(ppb), 1u);
    for (int i = 0; i < 8; i++) CHECK_EQ(RD8(ppb + 20 + (uint32_t)i), (i & 1) ? 0x55 : 0xAA);
    import_call("MakeRGBPat", 'V', "LL", pp, fg_green);
    CHECK_EQ(RD16(ppb), 2u);
    uint32_t maph = RD32(ppb + 2);
    CHECK(maph != 0 && mm_handle_size(maph) == 6u);
    CHECK_EQ(rgb_from_mac(deref(maph)), 0x00FF00u);
    uint32_t ppcopy = import_call("NewPixPat", 'L', "");
    import_call("CopyPixPat", 'V', "LL", pp, ppcopy);
    CHECK(ppcopy != 0 && ppcopy != pp && mm_handle_size(ppcopy) == 28u);
    CHECK_EQ(RD16(deref(ppcopy)), 2u);
    CHECK_EQ(rgb_from_mac(deref(RD32(deref(ppcopy) + 2))), 0x00FF00u);
    import_call("DisposePixPat", 'V', "L", ppcopy);
    CHECK_EQ(mm_handle_size(ppcopy), 0u);

    uint32_t orig_pn = RD32(port + CPORT_PNPIXPAT), orig_bk = RD32(port + CPORT_BKPIXPAT);
    CHECK(orig_pn != 0 && orig_bk != 0);
    uint32_t ppg = import_call("NewPixPat", 'L', "");
    import_call("MakeRGBPat", 'V', "LL", ppg, fg_green);
    uint32_t ppw = import_call("NewPixPat", 'L', "");
    import_call("MakeRGBPat", 'V', "LL", ppw, fg_white);
    import_call("PenPixPat", 'V', "L", ppg);
    CHECK_EQ(RD32(port + CPORT_PNPIXPAT), ppg);
    import_call("BackPixPat", 'V', "L", ppw);
    CHECK_EQ(RD32(port + CPORT_BKPIXPAT), ppw);
    import_call("PenPixPat", 'V', "L", orig_pn);
    import_call("BackPixPat", 'V', "L", orig_bk);
    CHECK_EQ(RD32(port + CPORT_PNPIXPAT), orig_pn);
    CHECK_EQ(RD32(port + CPORT_BKPIXPAT), orig_bk);

    fill_port_rgb(port, 0xFFFFFF);
    put_rect(r, mkrect(0, 0, 4, 4));
    import_call("FillCRect", 'V', "LL", r, ppg);
    CHECK_EQ(get_rgb_pixel(port, 1, 1), 0x00FF00u);
    CHECK_EQ(get_rgb_pixel(port, 5, 1), 0xFFFFFFu);
    uint8_t pdata[22];
    pdata[0] = 0; pdata[1] = 22;
    pdata[2] = 0; pdata[3] = 16; pdata[4] = 0; pdata[5] = 2;
    pdata[6] = 0; pdata[7] = 26; pdata[8] = 0; pdata[9] = 10;
    pdata[10] = 0; pdata[11] = 16; pdata[12] = 0; pdata[13] = 2;
    pdata[14] = 0; pdata[15] = 16; pdata[16] = 0; pdata[17] = 10;
    pdata[18] = 0; pdata[19] = 26; pdata[20] = 0; pdata[21] = 6;
    uint32_t polyh = mm_new_handle_from(pdata, 22);
    fill_port_rgb(port, 0xFFFFFF);
    import_call("FillCPoly", 'V', "LL", polyh, ppg);
    CHECK_EQ(get_rgb_pixel(port, 6, 20), 0x00FF00u);
    CHECK_EQ(get_rgb_pixel(port, 2, 20), 0xFFFFFFu);
    fill_port_rgb(port, 0xFFFFFF);
    import_call("FillPoly", 'V', "LL", polyh, patp);
    CHECK_EQ(get_rgb_pixel(port, 6, 20), 0xFF0000u);
    CHECK_EQ(get_rgb_pixel(port, 2, 20), 0xFFFFFFu);
    fill_port_rgb(port, 0xFFFFFF);
    import_call("PaintPoly", 'V', "L", polyh);
    CHECK_EQ(get_rgb_pixel(port, 6, 20), 0xFF0000u);
    CHECK_EQ(get_rgb_pixel(port, 2, 20), 0xFFFFFFu);
    fill_port_rgb(port, 0xFFFFFF);
    import_call("FramePoly", 'V', "L", polyh);
    int poly_border = 0;
    for (int y = 15; y < 27; y++)
        for (int x = 1; x < 11; x++)
            if (get_rgb_pixel(port, x, y) != 0xFFFFFFu) poly_border++;
    CHECK(poly_border > 0);
    uint32_t rgnh = import_call("NewRgn", 'L', "");
    import_call("SetRectRgn", 'V', "LWWWW", rgnh, 17, 16, 25, 24);
    fill_port_rgb(port, 0xFFFFFF);
    import_call("FillCRgn", 'V', "LL", rgnh, ppg);
    CHECK_EQ(get_rgb_pixel(port, 20, 20), 0x00FF00u);
    CHECK_EQ(get_rgb_pixel(port, 16, 16), 0xFFFFFFu);
    fill_port_rgb(port, 0xFFFFFF);
    import_call("FillRgn", 'V', "LL", rgnh, patp);
    CHECK_EQ(get_rgb_pixel(port, 17, 16), 0x0000FFu);
    CHECK_EQ(get_rgb_pixel(port, 18, 16), 0xFF0000u);
    fill_port_rgb(port, 0xFFFFFF);
    import_call("PaintRgn", 'V', "L", rgnh);
    CHECK_EQ(get_rgb_pixel(port, 20, 20), 0xFF0000u);
    CHECK_EQ(get_rgb_pixel(port, 16, 16), 0xFFFFFFu);
    fill_port_rgb(port, 0xFFFFFF);
    import_call("FrameRgn", 'V', "L", rgnh);
    import_call("DisposeRgn", 'V', "L", rgnh);
    fill_port_rgb(port, 0xFFFFFF);
    put_rect(r, mkrect(0, 0, 10, 10));
    import_call("FillCOval", 'V', "LL", r, ppg);
    CHECK_EQ(get_rgb_pixel(port, 5, 5), 0x00FF00u);
    CHECK_EQ(get_rgb_pixel(port, 0, 0), 0xFFFFFFu);
    fill_port_rgb(port, 0xFFFFFF);
    put_rect(r, mkrect(0, 0, 10, 10));
    import_call("FillCRoundRect", 'V', "LWWL", r, 6, 6, ppg);
    CHECK_EQ(get_rgb_pixel(port, 5, 5), 0x00FF00u);
    CHECK_EQ(get_rgb_pixel(port, 0, 0), 0xFFFFFFu);
    fill_port_rgb(port, 0xFFFFFF);
    put_rect(r, mkrect(0, 0, 10, 10));
    import_call("FrameRoundRect", 'V', "LWW", r, 6, 6);

    uint32_t gv = deref(RD32(port + 8));
    CHECK(gv != 0);
    WR16(q, 0x8000); WR16(q + 2, 0x4000); WR16(q + 4, 0);
    import_call("OpColor", 'V', "L", q);
    CHECK_EQ(RD16(gv), 0x8000u);
    CHECK_EQ(RD16(gv + 2), 0x4000u);
    CHECK_EQ(RD16(gv + 4), 0u);
    memset(mem + q, 0, 6);
    import_call("HiliteColor", 'V', "L", fg_green);
    CHECK_EQ(rgb_from_mac(gv + 6), 0x00FF00u);
    WR16(q, 0x8000); WR16(q + 2, 0x4000); WR16(q + 4, 0);
    import_call("OpColor", 'V', "L", q);
    fill_port_rgb(port, 0x000000);
    import_call("PenPixPat", 'V', "L", ppw);
    import_call("PenMode", 'V', "W", 32);
    put_rect(r, mkrect(0, 0, 4, 4));
    import_call("PaintRect", 'V', "L", r);
    CHECK_EQ(get_rgb_pixel(port, 1, 1), 0x804000u);
    import_call("PenPixPat", 'V', "L", orig_pn);
    import_call("PenNormal", 'V', "");
    uint8_t old_hilite_mode = RD8(LM_HiliteMode);
    WR8(LM_HiliteMode, 0);
    import_call("RGBForeColor", 'V', "L", fg_black);
    import_call("RGBBackColor", 'V', "L", bg_white);
    fill_port_rgb(port, 0xFFFFFF);
    import_call("PenMode", 'V', "W", 50);
    put_rect(r, mkrect(0, 0, 4, 4));
    import_call("PaintRect", 'V', "L", r);
    CHECK_EQ(get_rgb_pixel(port, 1, 1), 0x00FF00u);
    import_call("PaintRect", 'V', "L", r);
    CHECK_EQ(get_rgb_pixel(port, 1, 1), 0xFFFFFFu);
    WR8(LM_HiliteMode, old_hilite_mode);
    import_call("PenNormal", 'V', "");
    put_rect(r, mkrect(0, 4, 4, 8));
    import_call("PaintRect", 'V', "L", r);

    fill_port_rgb(port, 0xFFFFFF);
    put_rect(r, mkrect(0, 0, 4, 4));
    import_call("PenPixPat", 'V', "L", ppg);
    import_call("PenMode", 'V', "W", 0);
    import_call("PaintRect", 'V', "L", r);
    CHECK_EQ(get_rgb_pixel(port, 1, 1), 0x00FF00u);
    import_call("PenPixPat", 'V', "L", orig_pn);
    import_call("PenNormal", 'V', "");

    import_call("DisposePixPat", 'V', "L", ppg);
    CHECK_EQ(mm_handle_size(ppg), 0u);
    import_call("DisposePixPat", 'V', "L", ppw);
    CHECK_EQ(mm_handle_size(ppw), 0u);
    import_call("DisposePixPat", 'V', "L", pp);
    CHECK_EQ(mm_handle_size(pp), 0u);
    import_call("DisposeGWorld", 'V', "L", port);
    mm_dispose_handle(polyh);
    mm_dispose_ptr(patp); mm_dispose_ptr(r); mm_dispose_ptr(q); mm_dispose_ptr(rp); mm_dispose_ptr(out);
    mm_dispose_ptr(fg_red); mm_dispose_ptr(bg_blue); mm_dispose_ptr(fg_black);
    mm_dispose_ptr(bg_white); mm_dispose_ptr(fg_green); mm_dispose_ptr(fg_white);
}

static void ppc_test_geometry(void) {
    uint32_t main_gd = import_call("GetMainDevice", 'L', "");
    uint32_t out = mm_new_ptr(4), rp = mm_new_ptr(8);
    put_rect(rp, mkrect(2, 4, 10, 20));
    WR32(out, 0);
    CHECK_EQ((int16_t)import_call("NewGWorld", 'W', "LWLLLL", out, 32, rp, 0, 0, 0), 0);
    uint32_t port = RD32(out);
    CHECK(port != 0 && port_is_color(port));
    import_call("SetGWorld", 'V', "LL", port, main_gd);
    uint32_t pm = import_call("GetGWorldPixMap", 'L', "L", port);
    CHECK(pm != 0);
    Rect pr = rd_rect(port + PORT_RECT);
    CHECK(pr.top == 2 && pr.left == 4 && pr.bottom == 10 && pr.right == 20);
    Rect pb = rd_rect(deref(pm) + 6);
    CHECK(pb.top == 2 && pb.left == 4 && pb.bottom == 10 && pb.right == 20);
    CHECK_EQ(RD16(deref(pm) + 4) & 0x3FFF, 64);
    Rect vis = rgn_bbox(RD32(port + PORT_VIS));
    CHECK(vis.top == 2 && vis.left == 4 && vis.bottom == 10 && vis.right == 20);
    import_call("PortSize", 'V', "WW", 8, 4);
    pr = rd_rect(port + PORT_RECT);
    CHECK(pr.top == 2 && pr.left == 4 && pr.bottom == 6 && pr.right == 12);
    import_call("SetOrigin", 'V', "WW", 1, 3);
    pr = rd_rect(port + PORT_RECT);
    CHECK(pr.top == 3 && pr.left == 1 && pr.bottom == 7 && pr.right == 9);
    pb = rd_rect(deref(pm) + 6);
    CHECK(pb.top == 3 && pb.left == 1 && pb.bottom == 11 && pb.right == 17);
    vis = rgn_bbox(RD32(port + PORT_VIS));
    CHECK(vis.top == 3 && vis.left == 1 && vis.bottom == 11 && vis.right == 17);
    uint32_t pt = mm_new_ptr(4);
    wr_pt(pt, (Point){5, 10});
    import_call("LocalToGlobal", 'V', "L", pt);
    Point q = rd_pt(pt);
    CHECK_EQ(q.v, 2);
    CHECK_EQ(q.h, 9);
    import_call("GlobalToLocal", 'V', "L", pt);
    q = rd_pt(pt);
    CHECK_EQ(q.v, 5);
    CHECK_EQ(q.h, 10);
    put_rect(rp, mkrect(4, 2, 6, 8));
    import_call("ClipRect", 'V', "L", rp);
    import_call("MovePortTo", 'V', "WW", 2, 4);
    pr = rd_rect(port + PORT_RECT);
    CHECK(pr.top == 3 && pr.left == 1 && pr.bottom == 7 && pr.right == 9);
    pb = rd_rect(deref(pm) + 6);
    CHECK(pb.top == -1 && pb.left == -1 && pb.bottom == 7 && pb.right == 15);
    vis = rgn_bbox(RD32(port + PORT_VIS));
    CHECK(vis.top == 3 && vis.left == 1 && vis.bottom == 11 && vis.right == 17);
    Rect clip = rgn_bbox(RD32(port + PORT_CLIP));
    CHECK(clip.top == 4 && clip.left == 2 && clip.bottom == 6 && clip.right == 8);
    wr_pt(pt, (Point){3, 1});
    import_call("LocalToGlobal", 'V', "L", pt);
    q = rd_pt(pt);
    CHECK_EQ(q.v, 4);
    CHECK_EQ(q.h, 2);
    import_call("DisposeGWorld", 'V', "L", port);

    uint32_t p1 = mm_new_ptr(4), r1 = mm_new_ptr(8), r2 = mm_new_ptr(8), r3 = mm_new_ptr(8);
    wr_pt(p1, (Point){5, 10});
    import_call("AddPt", 'V', "LL", (uint32_t)pt_to_l((Point){2, 5}), p1);
    q = rd_pt(p1);
    CHECK_EQ(q.v, 7);
    CHECK_EQ(q.h, 15);
    import_call("SubPt", 'V', "LL", (uint32_t)pt_to_l((Point){2, 5}), p1);
    q = rd_pt(p1);
    CHECK_EQ(q.v, 5);
    CHECK_EQ(q.h, 10);
    import_call("SetPt", 'V', "LWW", p1, 9, 4);
    q = rd_pt(p1);
    CHECK_EQ(q.v, 4);
    CHECK_EQ(q.h, 9);
    CHECK_EQ(import_call("DeltaPoint", 'L', "LL", 0x000A0014u, 0x00040005u), 0x0006000Fu);
    import_call("SetRect", 'V', "LWWWW", r1, 10, 2, 20, 6);
    Rect rr = rd_rect(r1);
    CHECK(rr.top == 2 && rr.left == 10 && rr.bottom == 6 && rr.right == 20);
    CHECK_EQ(import_call("PtInRect", 'B', "LL", (uint32_t)pt_to_l((Point){5, 15}), r1), 1u);
    CHECK_EQ(import_call("PtInRect", 'B', "LL", (uint32_t)pt_to_l((Point){5, 20}), r1), 0u);
    CHECK_EQ(import_call("EmptyRect", 'B', "L", r1), 0u);
    import_call("SetRect", 'V', "LWWWW", r2, 0, 0, 10, 10);
    import_call("OffsetRect", 'V', "LWW", r2, 1, 2);
    rr = rd_rect(r2);
    CHECK(rr.top == 2 && rr.left == 1 && rr.bottom == 12 && rr.right == 11);
    import_call("InsetRect", 'V', "LWW", r2, 1, 2);
    rr = rd_rect(r2);
    CHECK(rr.top == 4 && rr.left == 2 && rr.bottom == 10 && rr.right == 10);
    CHECK_EQ(import_call("EqualRect", 'B', "LL", r1, r1), 1u);
    CHECK_EQ(import_call("EqualPt", 'B', "LL", (uint32_t)pt_to_l((Point){5, 15}),
                         (uint32_t)pt_to_l((Point){5, 15})), 1u);
    import_call("Pt2Rect", 'V', "LLL", 0x0006000Au, 0x00020014u, r3);
    rr = rd_rect(r3);
    CHECK(rr.top == 2 && rr.left == 10 && rr.bottom == 6 && rr.right == 20);
    import_call("UnionRect", 'V', "LLL", r1, r3, r2);
    rr = rd_rect(r2);
    CHECK(rr.top == 2 && rr.left == 10 && rr.bottom == 6 && rr.right == 20);
    uint32_t ra = mm_new_ptr(8), rb = mm_new_ptr(8);
    import_call("SetRect", 'V', "LWWWW", ra, 0, 0, 4, 4);
    import_call("SetRect", 'V', "LWWWW", rb, 2, 2, 6, 6);
    CHECK_EQ(import_call("SectRect", 'B', "LLL", ra, rb, r2), 1u);
    rr = rd_rect(r2);
    CHECK(rr.top == 2 && rr.left == 2 && rr.bottom == 4 && rr.right == 4);
    import_call("UnionRect", 'V', "LLL", ra, rb, r2);
    rr = rd_rect(r2);
    CHECK(rr.top == 0 && rr.left == 0 && rr.bottom == 6 && rr.right == 6);

    uint32_t rgn = import_call("NewRgn", 'L', "");
    CHECK(rgn != 0 && deref(rgn) != 0);
    import_call("SetRectRgn", 'V', "LWWWW", rgn, 17, 16, 25, 24);
    Rect bb = rgn_bbox(rgn);
    CHECK(bb.top == 16 && bb.left == 17 && bb.bottom == 24 && bb.right == 25);
    CHECK_EQ(import_call("PtInRgn", 'B', "LL", (uint32_t)pt_to_l((Point){20, 20}), rgn), 1u);
    CHECK_EQ(import_call("PtInRgn", 'B', "LL", (uint32_t)pt_to_l((Point){16, 16}), rgn), 0u);
    put_rect(r2, mkrect(18, 18, 22, 22));
    CHECK_EQ(import_call("RectInRgn", 'B', "LL", r2, rgn), 1u);
    put_rect(r2, mkrect(0, 0, 4, 4));
    CHECK_EQ(import_call("RectInRgn", 'B', "LL", r2, rgn), 0u);
    CHECK_EQ(import_call("EmptyRgn", 'B', "L", rgn), 0u);
    uint32_t empty_rgn = import_call("NewRgn", 'L', "");
    CHECK_EQ(import_call("EmptyRgn", 'B', "L", empty_rgn), 1u);
    import_call("SetRectRgn", 'V', "LWWWW", empty_rgn, 17, 16, 25, 24);
    CHECK_EQ(import_call("EqualRgn", 'B', "LL", rgn, empty_rgn), 1u);
    import_call("OffsetRgn", 'V', "LWW", empty_rgn, 1, 2);
    bb = rgn_bbox(empty_rgn);
    CHECK(bb.top == 18 && bb.left == 18 && bb.bottom == 26 && bb.right == 26);
    import_call("InsetRgn", 'V', "LWW", empty_rgn, 1, 2);
    bb = rgn_bbox(empty_rgn);
    CHECK(bb.top == 20 && bb.left == 19 && bb.bottom == 24 && bb.right == 25);
    uint32_t copy_rgn = import_call("NewRgn", 'L', "");
    import_call("CopyRgn", 'V', "LL", rgn, copy_rgn);
    CHECK_EQ(import_call("EqualRgn", 'B', "LL", copy_rgn, rgn), 1u);
    import_call("SetEmptyRgn", 'V', "L", copy_rgn);
    CHECK_EQ(import_call("EmptyRgn", 'B', "L", copy_rgn), 1u);
    uint32_t a = import_call("NewRgn", 'L', "");
    uint32_t b = import_call("NewRgn", 'L', "");
    uint32_t d = import_call("NewRgn", 'L', "");
    import_call("SetRectRgn", 'V', "LWWWW", a, 0, 0, 10, 10);
    import_call("SetRectRgn", 'V', "LWWWW", b, 5, 5, 15, 15);
    import_call("UnionRgn", 'V', "LLL", a, b, d);
    bb = rgn_bbox(d);
    CHECK(bb.top == 0 && bb.left == 0 && bb.bottom == 15 && bb.right == 15);
    import_call("SectRgn", 'V', "LLL", a, b, d);
    bb = rgn_bbox(d);
    CHECK(bb.top == 5 && bb.left == 5 && bb.bottom == 10 && bb.right == 10);
    import_call("DiffRgn", 'V', "LLL", a, b, d);
    CHECK_EQ(import_call("PtInRgn", 'B', "LL", (uint32_t)pt_to_l((Point){2, 2}), d), 1u);
    CHECK_EQ(import_call("PtInRgn", 'B', "LL", (uint32_t)pt_to_l((Point){7, 7}), d), 0u);
    import_call("XorRgn", 'V', "LLL", a, b, d);
    bb = rgn_bbox(d);
    CHECK(bb.top == 0 && bb.left == 0 && bb.bottom == 15 && bb.right == 15);
    CHECK_EQ(import_call("PtInRgn", 'B', "LL", (uint32_t)pt_to_l((Point){2, 2}), d), 1u);
    CHECK_EQ(import_call("PtInRgn", 'B', "LL", (uint32_t)pt_to_l((Point){7, 7}), d), 0u);
    CHECK_EQ(import_call("PtInRgn", 'B', "LL", (uint32_t)pt_to_l((Point){12, 12}), d), 1u);

    uint32_t bpix = mm_new_ptr(32);
    memset(mem + bpix, 0, 32);
    for (int y = 3; y < 7; y++)
        for (int x = 2; x < 6; x++) bit_put(bpix, 2, x, y, 1);
    uint32_t brec = make_bitmap_rec(bpix, 2, mkrect(0, 0, 16, 16));
    uint32_t bmrgn = import_call("NewRgn", 'L', "");
    CHECK_EQ((int16_t)import_call("BitMapToRegion", 'W', "LL", bmrgn, brec), 0);
    bb = rgn_bbox(bmrgn);
    CHECK(bb.top == 3 && bb.left == 2 && bb.bottom == 7 && bb.right == 6);
    CHECK_EQ((int16_t)import_call("BitMapToRegion", 'W', "LL", bmrgn, 0), paramErr);

    uint32_t srcp = put_rect(mm_new_ptr(8), mkrect(0, 0, 10, 20));
    uint32_t dstp = put_rect(mm_new_ptr(8), mkrect(0, 0, 20, 40));
    wr_pt(p1, (Point){5, 10});
    import_call("MapPt", 'V', "LLL", p1, srcp, dstp);
    q = rd_pt(p1);
    CHECK_EQ(q.v, 10);
    CHECK_EQ(q.h, 20);
    put_rect(r1, mkrect(2, 4, 6, 10));
    import_call("MapRect", 'V', "LLL", r1, srcp, dstp);
    rr = rd_rect(r1);
    CHECK(rr.top == 4 && rr.left == 8 && rr.bottom == 12 && rr.right == 20);
    wr_pt(p1, (Point){5, 10});
    import_call("ScalePt", 'V', "LLL", p1, srcp, dstp);
    q = rd_pt(p1);
    CHECK_EQ(q.v, 10);
    CHECK_EQ(q.h, 20);
    uint32_t maprgn = import_call("NewRgn", 'L', "");
    import_call("SetRectRgn", 'V', "LWWWW", maprgn, 4, 2, 10, 6);
    import_call("MapRgn", 'V', "LLL", maprgn, srcp, dstp);
    bb = rgn_bbox(maprgn);
    CHECK(bb.top == 4 && bb.left == 8 && bb.bottom == 12 && bb.right == 20);

    uint32_t savedp = mm_new_ptr(4);
    import_call("GetPort", 'V', "L", savedp);
    uint32_t saved_port = RD32(savedp);
    uint32_t gdev_saved = import_call("GetGDevice", 'L', "");
    uint32_t pix = mm_new_ptr(32);
    memset(mem + pix, 0, 32);
    uint32_t bmrec = make_bitmap_rec(pix, 2, mkrect(0, 0, 8, 8));
    uint32_t bport = mm_new_ptr(PORT_SIZE + 16);
    import_call("InitPort", 'V', "L", bport);
    import_call("SetPort", 'V', "L", bport);
    import_call("SetPortBits", 'V', "L", bmrec);
    uint32_t rbasic = put_rect(mm_new_ptr(8), mkrect(0, 0, 4, 8));
    import_call("PaintRect", 'V', "L", rbasic);
    CHECK_EQ(bit_get(pix, 2, 0, 0), 1);
    CHECK_EQ(bit_get(pix, 2, 7, 3), 1);
    CHECK_EQ(bit_get(pix, 2, 0, 4), 0);
    CHECK_EQ(bit_get(pix, 2, 7, 7), 0);
    import_call("SetPort", 'V', "L", saved_port);
    import_call("SetGDevice", 'V', "L", gdev_saved);
    import_call("ClosePort", 'V', "L", bport);
    mm_dispose_ptr(bport);

    import_call("DisposeRgn", 'V', "L", maprgn);
    import_call("DisposeRgn", 'V', "L", bmrgn);
    import_call("DisposeRgn", 'V', "L", d);
    import_call("DisposeRgn", 'V', "L", b);
    import_call("DisposeRgn", 'V', "L", a);
    import_call("DisposeRgn", 'V', "L", copy_rgn);
    import_call("DisposeRgn", 'V', "L", empty_rgn);
    import_call("DisposeRgn", 'V', "L", rgn);
    mm_dispose_ptr(brec); mm_dispose_ptr(bpix);
    mm_dispose_ptr(srcp); mm_dispose_ptr(dstp);
    mm_dispose_ptr(ra); mm_dispose_ptr(rb);
    mm_dispose_ptr(p1); mm_dispose_ptr(r1); mm_dispose_ptr(r2); mm_dispose_ptr(r3);
    mm_dispose_ptr(pt); mm_dispose_ptr(savedp); mm_dispose_ptr(pix); mm_dispose_ptr(bmrec);
    mm_dispose_ptr(rbasic); mm_dispose_ptr(out); mm_dispose_ptr(rp);
}

static void ppc_test_cursors(void) {
    Point m = plat_mouse();
    CHECK_EQ(m.v, 300);
    CHECK_EQ(m.h, 400);
    import_call("InitCursor", 'V', "");
    Rect r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 299 && r.left == 399 && r.bottom == 315 && r.right == 415);
    uint32_t curh = RD32(LM_TheCrsr);
    CHECK(curh != 0 && deref(curh) != 0);
    CHECK_EQ(mm_handle_size(curh), 68u);
    uint32_t cp = deref(curh);
    CHECK_EQ(RD16(cp + 0), 0x0000u);
    CHECK_EQ(RD16(cp + 2), 0x4000u);
    CHECK_EQ(RD16(cp + 32), 0xC000u);
    CHECK_EQ(RD16(cp + 34), 0xE000u);
    Point hot = rd_pt(cp + 64);
    CHECK(hot.v == 1 && hot.h == 1);
    check_program_arrow();
    import_call("SetCursor", 'V', "L", RD32(LAYOUT_A5) - 108);
    CHECK_EQ(RD16(deref(RD32(LM_TheCrsr)) + 32), 0xC000u);
    uint32_t arrow = import_call("GetCursor", 'L', "W", 128);
    CHECK(arrow != 0 && arrow != curh);
    CHECK_EQ(RD16(deref(arrow)), 0x0000u);
    CHECK_EQ(RD16(deref(arrow) + 32), 0xC000u);
    Point ahot = rd_pt(deref(arrow) + 64);
    CHECK(ahot.v == 1 && ahot.h == 1);
    uint32_t std_cursors[4];
    for (int i = 0; i < 4; i++) {
        int16_t id = (int16_t)(i + 1);
        uint32_t stdh = import_call("GetCursor", 'L', "W", (uint16_t)id);
        std_cursors[i] = stdh;
        check_std_cursor(stdh, curh, arrow);
        CHECK_EQ(import_call("GetCursor", 'L', "W", (uint16_t)id), stdh);
    }
    for (int i = 0; i < 4; i++) {
        for (int j = i + 1; j < 4; j++) CHECK(std_cursors[i] != std_cursors[j]);
    }
    CHECK_EQ(import_call("GetCursor", 'L', "W", 128), arrow);
    CHECK_EQ(import_call("GetCursor", 'L', "W", 129), 0u);
    CHECK_EQ(import_call("GetCCursor", 'L', "W", 128), 0u);
    import_call("HideCursor", 'V', "");
    CHECK(rect_empty(rd_rect(LM_CrsrRect)));
    import_call("HideCursor", 'V', "");
    import_call("ShowCursor", 'V', "");
    CHECK(rect_empty(rd_rect(LM_CrsrRect)));
    import_call("ShowCursor", 'V', "");
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 299 && r.left == 399 && r.bottom == 315 && r.right == 415);
    import_call("ObscureCursor", 'V', "");
    CHECK(rect_empty(rd_rect(LM_CrsrRect)));
    import_call("InitCursor", 'V', "");
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 299 && r.left == 399 && r.bottom == 315 && r.right == 415);
    uint32_t shieldp = put_rect(mm_new_ptr(8), mkrect(10, 20, 30, 40));
    import_call("ShieldCursor", 'V', "LL", shieldp, (uint32_t)pt_to_l((Point){5, 6}));
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 299 && r.left == 399 && r.bottom == 315 && r.right == 415);
    uint32_t cdata = mm_new_ptr(68);
    memset(mem + cdata, 0, 68);
    WR16(cdata, 0xFFFF);
    WR16(cdata + 32, 0xFFFF);
    WR16(cdata + 64, 3);
    WR16(cdata + 66, 5);
    import_call("SetCursor", 'V', "L", cdata);
    cp = deref(RD32(LM_TheCrsr));
    CHECK_EQ(RD16(cp), 0xFFFFu);
    CHECK_EQ(RD16(cp + 32), 0xFFFFu);
    hot = rd_pt(cp + 64);
    CHECK(hot.v == 3 && hot.h == 5);
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 297 && r.left == 395 && r.bottom == 313 && r.right == 411);
    uint32_t cc_hot = mm_new_handle(88);
    memset(mem + deref(cc_hot), 0, 88);
    wr_pt(deref(cc_hot) + 84, (Point){2, 7});
    import_call("SetCCursor", 'V', "L", cc_hot);
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 298 && r.left == 393 && r.bottom == 314 && r.right == 409);
    import_call("SetCursor", 'V', "L", cdata);
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 297 && r.left == 395 && r.bottom == 313 && r.right == 411);
    import_call("DisposeCCursor", 'V', "L", cc_hot);
    CHECK_EQ(mm_handle_size(cc_hot), 0u);
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 297 && r.left == 395 && r.bottom == 313 && r.right == 411);
    import_call("AllocCursor", 'V', "");
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 297 && r.left == 395 && r.bottom == 313 && r.right == 411);
    uint32_t cc_live = mm_new_handle(88);
    memset(mem + deref(cc_live), 0, 88);
    wr_pt(deref(cc_live) + 84, (Point){4, 6});
    import_call("SetCCursor", 'V', "L", cc_live);
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 296 && r.left == 394 && r.bottom == 312 && r.right == 410);
    import_call("DisposeCCursor", 'V', "L", cc_live);
    CHECK_EQ(mm_handle_size(cc_live), 0u);
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 296 && r.left == 394 && r.bottom == 312 && r.right == 410);
    import_call("InitCursor", 'V', "");
    r = rd_rect(LM_CrsrRect);
    CHECK(r.top == 299 && r.left == 399 && r.bottom == 315 && r.right == 415);
    cp = deref(RD32(LM_TheCrsr));
    hot = rd_pt(cp + 64);
    CHECK(hot.v == 1 && hot.h == 1);
    mm_dispose_ptr(cdata);
    mm_dispose_ptr(shieldp);
}

static void ppc_test_text_and_std(void) {
    uint32_t main_gd = import_call("GetMainDevice", 'L', "");
    uint32_t out = mm_new_ptr(4), rp = mm_new_ptr(8);
    put_rect(rp, mkrect(0, 0, 32, 32));
    WR32(out, 0);
    CHECK_EQ((int16_t)import_call("NewGWorld", 'W', "LWLLLL", out, 32, rp, 0, 0, 0), 0);
    uint32_t port = RD32(out);
    CHECK(port != 0);
    import_call("SetGWorld", 'V', "LL", port, main_gd);
    uint32_t fg_red = make_rgb_ptr(0xFF0000), bg_blue = make_rgb_ptr(0x0000FF);
    uint32_t fg_black = make_rgb_ptr(0x000000), bg_white = make_rgb_ptr(0xFFFFFF);
    import_call("RGBForeColor", 'V', "L", fg_red);
    import_call("RGBBackColor", 'V', "L", bg_blue);
    import_call("PenNormal", 'V', "");
    fill_port_rgb(port, 0xFFFFFF);
    uint32_t rp1 = mm_new_ptr(8);
    put_rect(rp1, mkrect(1, 1, 4, 4));
    import_call("StdRect", 'V', "WL", 1, rp1);
    CHECK_EQ(get_rgb_pixel(port, 2, 2), 0xFF0000u);
    put_rect(rp1, mkrect(1, 6, 4, 9));
    import_call("StdRect", 'V', "WL", 2, rp1);
    CHECK_EQ(get_rgb_pixel(port, 7, 2), 0x0000FFu);
    put_rect(rp1, mkrect(1, 11, 4, 14));
    import_call("StdRect", 'V', "WL", 3, rp1);
    CHECK_EQ(get_rgb_pixel(port, 12, 2), 0x000000u);
    put_rect(rp1, mkrect(1, 16, 5, 20));
    import_call("StdRect", 'V', "WL", 0, rp1);
    CHECK_EQ(get_rgb_pixel(port, 16, 1), 0xFF0000u);
    CHECK_EQ(get_rgb_pixel(port, 18, 3), 0xFFFFFFu);
    CHECK_EQ(get_rgb_pixel(port, 19, 4), 0xFF0000u);
    uint32_t fillpp = RD32(port + CPORT_FILLPIXPAT);
    uint32_t fr = fillpp ? deref(fillpp) : 0;
    CHECK(fr != 0);
    if (fr) {
        WR16(fr, 0);
        for (int i = 0; i < 8; i++) WR8(fr + 20 + (uint32_t)i, 0xAA);
    }
    put_rect(rp1, mkrect(1, 22, 5, 26));
    import_call("StdRect", 'V', "WL", 4, rp1);
    CHECK_EQ(get_rgb_pixel(port, 22, 1), 0xFF0000u);
    CHECK_EQ(get_rgb_pixel(port, 23, 1), 0x0000FFu);
    put_rect(rp1, mkrect(6, 1, 14, 9));
    import_call("StdRRect", 'V', "WLWW", 1, rp1, 4, 4);
    CHECK_EQ(get_rgb_pixel(port, 5, 10), 0xFF0000u);
    CHECK_EQ(get_rgb_pixel(port, 1, 6), 0xFFFFFFu);
    put_rect(rp1, mkrect(6, 11, 14, 19));
    import_call("StdOval", 'V', "WL", 1, rp1);
    CHECK_EQ(get_rgb_pixel(port, 15, 10), 0xFF0000u);
    CHECK_EQ(get_rgb_pixel(port, 11, 6), 0xFFFFFFu);
    put_rect(rp1, mkrect(6, 21, 14, 29));
    import_call("StdArc", 'V', "WLWW", 1, rp1, 0, 360);
    CHECK_EQ(get_rgb_pixel(port, 25, 10), 0xFF0000u);
    CHECK_EQ(get_rgb_pixel(port, 21, 6), 0xFFFFFFu);
    uint8_t pdata[22];
    pdata[0] = 0; pdata[1] = 22;
    pdata[2] = 0; pdata[3] = 16; pdata[4] = 0; pdata[5] = 2;
    pdata[6] = 0; pdata[7] = 26; pdata[8] = 0; pdata[9] = 10;
    pdata[10] = 0; pdata[11] = 16; pdata[12] = 0; pdata[13] = 2;
    pdata[14] = 0; pdata[15] = 16; pdata[16] = 0; pdata[17] = 10;
    pdata[18] = 0; pdata[19] = 26; pdata[20] = 0; pdata[21] = 6;
    uint32_t polyh = mm_new_handle_from(pdata, 22);
    import_call("StdPoly", 'V', "WL", 1, polyh);
    CHECK_EQ(get_rgb_pixel(port, 6, 20), 0xFF0000u);
    CHECK_EQ(get_rgb_pixel(port, 2, 20), 0xFFFFFFu);
    uint32_t rgnh = import_call("NewRgn", 'L', "");
    import_call("SetRectRgn", 'V', "LWWWW", rgnh, 17, 16, 25, 24);
    import_call("StdRgn", 'V', "WL", 1, rgnh);
    CHECK_EQ(get_rgb_pixel(port, 20, 20), 0xFF0000u);
    CHECK_EQ(get_rgb_pixel(port, 16, 16), 0xFFFFFFu);
    import_call("DisposeRgn", 'V', "L", rgnh);
    import_call("PenNormal", 'V', "");
    import_call("MoveTo", 'V', "WW", 2, 29);
    import_call("StdLine", 'V', "L", (uint32_t)pt_to_l((Point){29, 12}));
    CHECK_EQ(get_rgb_pixel(port, 5, 29), 0xFF0000u);
    import_call("MoveTo", 'V', "WW", 0, 0);
    import_call("LineTo", 'V', "WW", 10, 0);
    CHECK_EQ(get_rgb_pixel(port, 5, 0), 0xFF0000u);
    import_call("MoveTo", 'V', "WW", 0, 2);
    import_call("Line", 'V', "WW", 5, 0);
    CHECK_EQ(get_rgb_pixel(port, 3, 2), 0xFF0000u);
    import_call("Move", 'V', "WW", 1, 1);
    uint32_t ptp = mm_new_ptr(4);
    import_call("GetPen", 'V', "L", ptp);
    Point pen = rd_pt(ptp);
    CHECK_EQ(pen.v, 3);
    CHECK_EQ(pen.h, 6);
    import_call("PenSize", 'V', "WW", 3, 5);
    CHECK_EQ(RD32(port + PORT_PNSIZE), 0x00050003u);
    import_call("PenMode", 'V', "W", 50);
    CHECK_EQ(RD16(port + PORT_PNMODE), 50u);
    uint32_t psbuf = mm_new_ptr(18);
    memset(mem + psbuf, 0, 18);
    import_call("GetPenState", 'V', "L", psbuf);
    CHECK_EQ(RD32(psbuf + 4), RD32(port + PORT_PNSIZE));
    CHECK_EQ(RD16(psbuf + 8), RD16(port + PORT_PNMODE));
    import_call("PenNormal", 'V', "");
    CHECK_EQ(RD32(port + PORT_PNSIZE), 0x00010001u);
    CHECK_EQ(RD16(port + PORT_PNMODE), 8u);
    import_call("SetPenState", 'V', "L", psbuf);
    CHECK_EQ(RD32(port + PORT_PNSIZE), 0x00050003u);
    CHECK_EQ(RD16(port + PORT_PNMODE), 50u);
    import_call("PenNormal", 'V', "");
    int pnvis = (int16_t)RD16(port + PORT_PNVIS);
    import_call("HidePen", 'V', "");
    CHECK_EQ((int)(int16_t)RD16(port + PORT_PNVIS), pnvis - 1);
    import_call("ShowPen", 'V', "");
    CHECK_EQ((int)(int16_t)RD16(port + PORT_PNVIS), pnvis);
    uint32_t patp = mm_new_ptr(8);
    memset(mem + patp, 0xAA, 8);
    import_call("PenPat", 'V', "L", patp);
    import_call("BackPat", 'V', "L", patp);
    import_call("PenNormal", 'V', "");

    import_call("TextFont", 'V', "W", 3);
    import_call("TextSize", 'V', "W", 12);
    import_call("TextFace", 'V', "W", 0);
    import_call("TextMode", 'V', "W", 0);
    import_call("SpaceExtra", 'V', "L", 0);
    import_call("CharExtra", 'V', "L", 0);
    CHECK_EQ(RD16(port + PORT_TXFONT), 3u);
    CHECK_EQ(RD16(port + PORT_TXSIZE), 12u);
    CHECK_EQ(RD16(port + PORT_TXMODE), 0u);
    uint32_t textp = mm_new_ptr(4);
    WR8(textp, 'H');
    WR8(textp + 1, 'i');
    int basew = text_width(3, 12, 0, (const uint8_t *)"Hi", 2);
    CHECK_EQ((int)(int16_t)import_call("TextWidth", 'W', "LWW", textp, 0, 2), basew);
    uint32_t sp = mm_new_ptr(3);
    WR8(sp, 2);
    WR8(sp + 1, 'H');
    WR8(sp + 2, 'i');
    CHECK_EQ((int)(int16_t)import_call("StringWidth", 'W', "L", sp), basew);
    int hw = text_width(3, 12, 0, (const uint8_t *)"H", 1);
    CHECK_EQ((int)(int16_t)import_call("CharWidth", 'W', "C", 'H'), hw);
    uint32_t fontinfo = mm_new_ptr(16);
    memset(mem + fontinfo, 0, 16);
    import_call("GetFontInfo", 'V', "L", fontinfo);
    int fa = 0, fd = 0, fw = 0, fl = 0;
    font_info(3, 12, 0, &fa, &fd, &fw, &fl);
    CHECK_EQ((int)(int16_t)RD16(fontinfo), fa);
    CHECK_EQ((int)(int16_t)RD16(fontinfo + 2), fd);
    CHECK_EQ((int)(int16_t)RD16(fontinfo + 4), fw);
    CHECK_EQ((int)(int16_t)RD16(fontinfo + 6), fl);
    uint32_t nump = mm_new_ptr(2), gname = mm_new_ptr(8);
    WR16(nump, 0);
    WR8(gname, 6);
    memcpy(mem + gname + 1, "Geneva", 6);
    import_call("GetFNum", 'V', "LL", gname, nump);
    CHECK_EQ(RD16(nump), 3u);
    uint32_t nameout = mm_new_ptr(32);
    memset(mem + nameout, 0, 32);
    import_call("GetFontName", 'V', "WL", 3, nameout);
    CHECK_EQ(RD8(nameout), 6u);
    CHECK(!memcmp(mem + nameout + 1, "Geneva", 6));
    CHECK_EQ(import_call("RealFont", 'B', "WW", 3, 12), 1u);
    import_call("RGBForeColor", 'V', "L", fg_black);
    import_call("RGBBackColor", 'V', "L", bg_white);
    fill_port_rgb(port, 0xFFFFFF);
    import_call("MoveTo", 'V', "WW", 1, 14);
    import_call("DrawText", 'V', "LWW", textp, 0, 2);
    int drawn = 0;
    for (int y = 4; y < 14; y++)
        for (int x = 0; x < 24; x++)
            if (get_rgb_pixel(port, x, y) != 0xFFFFFFu) drawn++;
    CHECK(drawn > 0);
    fill_port_rgb(port, 0xFFFFFF);
    import_call("MoveTo", 'V', "WW", 1, 14);
    import_call("DrawString", 'V', "L", sp);
    drawn = 0;
    for (int y = 4; y < 14; y++)
        for (int x = 0; x < 24; x++)
            if (get_rgb_pixel(port, x, y) != 0xFFFFFFu) drawn++;
    CHECK(drawn > 0);
    fill_port_rgb(port, 0xFFFFFF);
    import_call("MoveTo", 'V', "WW", 1, 14);
    import_call("DrawChar", 'V', "C", 'H');
    drawn = 0;
    for (int y = 4; y < 14; y++)
        for (int x = 0; x < 24; x++)
            if (get_rgb_pixel(port, x, y) != 0xFFFFFFu) drawn++;
    CHECK(drawn > 0);
    uint32_t numerp = mm_new_ptr(4), denomp = mm_new_ptr(4), infop = mm_new_ptr(8);
    wr_pt(numerp, (Point){3, 2});
    wr_pt(denomp, (Point){1, 1});
    fill_port_rgb(port, 0xFFFFFF);
    import_call("MoveTo", 'V', "WW", 2, 14);
    import_call("StdText", 'V', "WLLL", 2, textp, numerp, denomp);
    drawn = 0;
    for (int y = 4; y < 14; y++)
        for (int x = 0; x < 24; x++)
            if (get_rgb_pixel(port, x, y) != 0xFFFFFFu) drawn++;
    CHECK(drawn > 0);
    WR32(infop, 0xDEADBEEF);
    WR32(infop + 4, 0xDEADBEEF);
    uint16_t tw = (uint16_t)import_call("StdTxMeas", 'W', "WLLLL", 2, textp, numerp, denomp, infop);
    CHECK_EQ((int)(int16_t)tw, basew * 2);
    CHECK_EQ((int)(int16_t)RD16(infop), fa * 3);
    CHECK_EQ((int)(int16_t)RD16(infop + 2), fd * 3);
    CHECK_EQ((int)(int16_t)RD16(infop + 4), fw * 3);
    CHECK_EQ((int)(int16_t)RD16(infop + 6), fl * 3);
    uint32_t page = display_draw_page();
    CHECK(page >= LAYOUT_PIXELS_START && page < LAYOUT_PIXELS_END);
    uint8_t p0 = (uint8_t)PX_RD8(page), p1 = (uint8_t)PX_RD8(page + 1);
    PX_WR8(page, 'H'); PX_WR8(page + 1, 'i');
    uint16_t ptw = (uint16_t)import_call("StdTxMeas", 'W', "WLLLL", 2, page, numerp, denomp, infop);
    CHECK_EQ((int)(int16_t)ptw, basew * 2);
    PX_WR8(page, p0); PX_WR8(page + 1, p1);
    uint32_t tail = LAYOUT_PIXELS_END - 2;
    uint8_t t0 = (uint8_t)PX_RD8(tail), t1 = (uint8_t)PX_RD8(tail + 1);
    PX_WR8(tail, 'H'); PX_WR8(tail + 1, 'i');
    ptw = (uint16_t)import_call("StdTxMeas", 'W', "WLLLL", 100, tail, numerp, denomp, infop);
    CHECK_EQ((int)(int16_t)ptw, basew * 2);
    PX_WR8(tail, t0); PX_WR8(tail + 1, t1);

    import_call("RGBForeColor", 'V', "L", fg_red);
    import_call("RGBBackColor", 'V', "L", bg_blue);
    import_call("PenNormal", 'V', "");
    uint32_t spix = mm_new_ptr(8);
    memset(mem + spix, 0, 8);
    WR8(spix, 0xF0);
    uint32_t sbm = make_bitmap_rec(spix, 1, mkrect(0, 0, 8, 8));
    uint32_t srp = put_rect(mm_new_ptr(8), mkrect(0, 0, 8, 8));
    fill_port_rgb(port, 0xFFFFFF);
    uint32_t drp = put_rect(mm_new_ptr(8), mkrect(24, 16, 32, 24));
    import_call("StdBits", 'V', "LLLWL", sbm, srp, drp, 0, 0);
    CHECK_EQ(get_rgb_pixel(port, 16, 24), 0xFF0000u);
    CHECK_EQ(get_rgb_pixel(port, 20, 24), 0x0000FFu);
    CHECK_EQ(get_rgb_pixel(port, 16, 25), 0x0000FFu);
    uint32_t pm = import_call("GetGWorldPixMap", 'L', "L", port);
    uint32_t pmp = deref(pm);
    fill_port_rgb(port, 0xFFFFFF);
    uint32_t cb_drp = put_rect(mm_new_ptr(8), mkrect(16, 8, 24, 16));
    import_call("CopyBits", 'V', "LLLLWL", sbm, pmp, srp, cb_drp, 0, 0);
    CHECK_EQ(get_rgb_pixel(port, 8, 16), 0xFF0000u);
    CHECK_EQ(get_rgb_pixel(port, 12, 16), 0x0000FFu);
    CHECK_EQ(get_rgb_pixel(port, 8, 17), 0x0000FFu);
    uint32_t src2pix = mm_new_ptr(8);
    memset(mem + src2pix, 0xFF, 8);
    uint32_t src2bm = make_bitmap_rec(src2pix, 1, mkrect(0, 0, 8, 8));
    uint32_t maskpix = mm_new_ptr(8);
    memset(mem + maskpix, 0, 8);
    WR8(maskpix, 0xF0);
    uint32_t maskbm = make_bitmap_rec(maskpix, 1, mkrect(0, 0, 8, 8));
    fill_port_rgb(port, 0xFFFFFF);
    uint32_t cm_drp = put_rect(mm_new_ptr(8), mkrect(0, 16, 8, 24));
    import_call("CopyMask", 'V', "LLLLLL", src2bm, maskbm, pmp, srp, srp, cm_drp);
    CHECK_EQ(get_rgb_pixel(port, 16, 0), 0xFF0000u);
    CHECK_EQ(get_rgb_pixel(port, 20, 0), 0xFFFFFFu);
    CHECK_EQ(get_rgb_pixel(port, 16, 1), 0xFFFFFFu);
    fill_port_rgb(port, 0xFFFFFF);
    uint32_t cdm_drp = put_rect(mm_new_ptr(8), mkrect(0, 24, 8, 32));
    import_call("CopyDeepMask", 'V', "LLLLLLWL", src2bm, maskbm, pmp, srp, srp, cdm_drp, 0, 0);
    CHECK_EQ(get_rgb_pixel(port, 24, 0), 0xFF0000u);
    CHECK_EQ(get_rgb_pixel(port, 28, 0), 0xFFFFFFu);
    CHECK_EQ(get_rgb_pixel(port, 24, 1), 0xFFFFFFu);
    fill_port_rgb(port, 0xFFFFFF);
    put_rect(rp1, mkrect(0, 0, 4, 4));
    import_call("PaintRect", 'V', "L", rp1);
    CHECK_EQ(get_rgb_pixel(port, 1, 1), 0xFF0000u);
    uint32_t scroll_r = put_rect(mm_new_ptr(8), mkrect(0, 0, 8, 8));
    uint32_t upd = import_call("NewRgn", 'L', "");
    import_call("ScrollRect", 'V', "LWWL", scroll_r, 2, 0, upd);
    CHECK_EQ(get_rgb_pixel(port, 3, 1), 0xFF0000u);
    import_call("DisposeRgn", 'V', "L", upd);

    import_call("RGBForeColor", 'V', "L", fg_red);
    import_call("RGBBackColor", 'V', "L", bg_blue);
    import_call("PenNormal", 'V', "");
    fill_port_rgb(port, 0xFFFFFF);
    Rect frame = mkrect(0, 0, 32, 32);
    uint32_t framep = put_rect(mm_new_ptr(8), frame);
    uint32_t pic = import_call("OpenPicture", 'L', "L", framep);
    CHECK(pic != 0 && qd_pict_recording());
    put_rect(rp1, mkrect(0, 0, 4, 4));
    import_call("PaintRect", 'V', "L", rp1);
    uint32_t cmth = mm_new_handle(3);
    WR8(deref(cmth), 'a');
    WR8(deref(cmth) + 1, 'b');
    WR8(deref(cmth) + 2, 'c');
    import_call("PicComment", 'V', "WWL", 42, 3, cmth);
    import_call("TextFont", 'V', "W", 3);
    import_call("TextSize", 'V', "W", 12);
    import_call("TextFace", 'V', "W", 0);
    import_call("RGBForeColor", 'V', "L", fg_black);
    import_call("MoveTo", 'V', "WW", 1, 14);
    import_call("DrawText", 'V', "LWW", textp, 0, 2);
    import_call("ClosePicture", 'V', "");
    CHECK(!qd_pict_recording());
    uint32_t hp = deref(pic), hlen = mm_handle_size(pic);
    CHECK(hp != 0 && hlen > 40);
    CHECK_EQ(RD16(hp), (uint16_t)hlen);
    CHECK_EQ(RD16(hp + 10), 0x0011u);
    CHECK_EQ(RD16(hp + 12), 0x02FFu);
    CHECK_EQ(RD16(hp + 14), 0x0C00u);
    CHECK_EQ(RD16(hp + hlen - 2), 0x00FFu);
    static const uint8_t comment_bytes[] = {0x00, 0xA1, 0x00, 42, 0x00, 0x03, 'a', 'b', 'c'};
    CHECK(bytes_contain(mem + hp, hlen, comment_bytes, sizeof comment_bytes));
    uint32_t snap[32 * 32];
    snap_port_rgb(port, 32, 32, snap);
    fill_port_rgb(port, 0xFFFFFF);
    uint32_t dstp = put_rect(mm_new_ptr(8), frame);
    import_call("DrawPicture", 'V', "LL", pic, dstp);
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++) {
            uint32_t got = get_rgb_pixel(port, x, y);
            if (got != snap[y * 32 + x]) {
                fprintf(stderr, "FAIL ppc DrawPicture pixel %d,%d got %06X want %06X\n", x, y, got, snap[y * 32 + x]);
                failures++;
            }
        }
    import_call("KillPicture", 'V', "L", pic);
    mm_dispose_handle(cmth);
    mm_dispose_ptr(framep);
    mm_dispose_ptr(dstp);
    mm_dispose_ptr(scroll_r);
    mm_dispose_ptr(cb_drp);
    mm_dispose_ptr(cm_drp);
    mm_dispose_ptr(cdm_drp);
    mm_dispose_ptr(srp);
    mm_dispose_ptr(drp);
    mm_dispose_ptr(sbm);
    mm_dispose_ptr(src2bm);
    mm_dispose_ptr(maskbm);
    mm_dispose_ptr(spix);
    mm_dispose_ptr(src2pix);
    mm_dispose_ptr(maskpix);
    mm_dispose_ptr(patp);
    mm_dispose_ptr(psbuf);
    mm_dispose_ptr(ptp);
    mm_dispose_ptr(rp1);
    mm_dispose_ptr(polyh);
    mm_dispose_ptr(textp);
    mm_dispose_ptr(sp);
    mm_dispose_ptr(fontinfo);
    mm_dispose_ptr(nump);
    mm_dispose_ptr(gname);
    mm_dispose_ptr(nameout);
    mm_dispose_ptr(numerp);
    mm_dispose_ptr(denomp);
    mm_dispose_ptr(infop);

    uint32_t prelim = mm_new_ptr(22);
    memset(mem + prelim, 0, 22);
    wr_rect(prelim, mkrect(1, 2, 15, 16));
    WR32(prelim + 8, 0x00780000u);
    WR32(prelim + 12, 0x00900000u);
    WR16(prelim + 16, 0xFFFF);
    WR16(prelim + 18, 0);
    WR32(prelim + 20, 0);
    uint32_t cpic = import_call("OpenCPicture", 'L', "L", prelim);
    CHECK(cpic != 0);
    import_call("ClosePicture", 'V', "");
    CHECK(!qd_pict_recording());
    hp = deref(cpic);
    hlen = mm_handle_size(cpic);
    CHECK_EQ(RD16(hp + 10), 0x0011u);
    CHECK_EQ(RD16(hp + 12), 0x02FFu);
    CHECK_EQ(RD16(hp + 14), 0x0C00u);
    CHECK_EQ(RD16(hp + 16), 0xFFFEu);
    CHECK_EQ(RD32(hp + 20), 0x00780000u);
    CHECK_EQ(RD32(hp + 24), 0x00900000u);
    Rect sr = rd_rect(hp + 28);
    CHECK(sr.top == 1 && sr.left == 2 && sr.bottom == 15 && sr.right == 16);
    CHECK_EQ(RD16(hp + hlen - 2), 0x00FFu);
    import_call("KillPicture", 'V', "L", cpic);
    mm_dispose_ptr(prelim);

    uint32_t f8 = put_rect(mm_new_ptr(8), mkrect(0, 0, 8, 8));
    uint32_t pic2 = import_call("OpenPicture", 'L', "L", f8);
    CHECK(pic2 != 0);
    uint32_t getbuf = mm_new_ptr(16);
    memset(mem + getbuf, 0xEE, 16);
    import_call("StdGetPic", 'V', "LW", getbuf, 10);
    CHECK_EQ(RD16(getbuf), 0u);
    CHECK_EQ(RD16(getbuf + 2), 0u);
    CHECK_EQ(RD16(getbuf + 4), 0u);
    CHECK_EQ(RD16(getbuf + 6), 8u);
    CHECK_EQ(RD16(getbuf + 8), 8u);
    import_call("StdGetPic", 'V', "LW", getbuf, 4);
    CHECK_EQ(RD8(getbuf), 0x00u);
    CHECK_EQ(RD8(getbuf + 1), 0x11u);
    CHECK_EQ(RD8(getbuf + 2), 0x02u);
    CHECK_EQ(RD8(getbuf + 3), 0xFFu);
    uint32_t rawp = mm_new_ptr(4);
    WR8(rawp, 0x00);
    WR8(rawp + 1, 0xA0);
    WR8(rawp + 2, 0x00);
    WR8(rawp + 3, 0x07);
    import_call("StdPutPic", 'V', "LW", rawp, 4);
    uint32_t cmth2 = mm_new_handle(2);
    WR8(deref(cmth2), 'X');
    WR8(deref(cmth2) + 1, 'Y');
    import_call("StdComment", 'V', "WWL", 9, 2, cmth2);
    import_call("StdComment", 'V', "WWL", 11, 0, 0);
    import_call("ClosePicture", 'V', "");
    uint32_t php = deref(pic2), plen = mm_handle_size(pic2);
    CHECK_EQ(RD16(php + plen - 2), 0x00FFu);
    static const uint8_t want[] = {0x00, 0xA0, 0x00, 0x07, 0x00, 0xA1, 0x00, 0x09, 0x00, 0x02,
                                   'X', 'Y', 0x00, 0xA0, 0x00, 0x0B};
    CHECK(bytes_contain(mem + php, plen, want, sizeof want));
    import_call("KillPicture", 'V', "L", pic2);
    CHECK_EQ(import_call("GetPicture", 'L', "W", 128), 0u);
    mm_dispose_handle(cmth2);
    mm_dispose_ptr(f8);
    mm_dispose_ptr(getbuf);
    mm_dispose_ptr(rawp);
    import_call("DisposeGWorld", 'V', "L", port);
    mm_dispose_ptr(rp);
    mm_dispose_ptr(out);
    mm_dispose_ptr(fg_red);
    mm_dispose_ptr(bg_blue);
    mm_dispose_ptr(fg_black);
    mm_dispose_ptr(bg_white);
}

static void ppc_test_seed_and_misc(void) {
    uint32_t src = mm_new_ptr(32), dst = mm_new_ptr(32);
    memset(mem + src, 0, 32);
    memset(mem + dst, 0, 32);
    for (int y = 0; y < 8; y++) bit_put(src, 4, 8, y, 1);
    import_call("SeedFill", 'V', "LLWWWWWW", src, dst, 4, 4, 8, 1, 3, 4);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 16; x++) CHECK_EQ(bit_get(dst, 4, x, y), x < 8 ? 1 : 0);
    memset(mem + src, 0, 32);
    for (int x = 2; x <= 13; x++) { bit_put(src, 4, x, 1, 1); bit_put(src, 4, x, 6, 1); }
    for (int y = 1; y <= 6; y++) { bit_put(src, 4, 2, y, 1); bit_put(src, 4, 13, y, 1); }
    memset(mem + dst, 0, 32);
    import_call("CalcMask", 'V', "LLWWWW", src, dst, 4, 4, 8, 1);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 16; x++) {
            int inside = (x >= 2 && x <= 13 && y >= 1 && y <= 6);
            CHECK_EQ(bit_get(dst, 4, x, y), inside ? 1 : 0);
        }
    CHECK(import_call("GetMaskTable", 'L', "") != 0);

    uint32_t main_gd = import_call("GetMainDevice", 'L', "");
    uint32_t out = mm_new_ptr(4), rp = mm_new_ptr(8);
    Rect r8x32 = mkrect(0, 0, 8, 32);
    put_rect(rp, r8x32);
    WR32(out, 0);
    CHECK_EQ((int16_t)import_call("NewGWorld", 'W', "LWLLLL", out, 32, rp, 0, 0, 0), 0);
    uint32_t src_port = RD32(out);
    put_rect(rp, r8x32);
    CHECK_EQ((int16_t)import_call("NewGWorld", 'W', "LWLLLL", out, 32, rp, 0, 0, 0), 0);
    uint32_t cur_port = RD32(out);
    put_rect(rp, r8x32);
    CHECK_EQ((int16_t)import_call("NewGWorld", 'W', "LWLLLL", out, 1, rp, 0, 0, 0), 0);
    uint32_t dst_port = RD32(out);
    uint32_t src_bits = deref(import_call("GetGWorldPixMap", 'L', "L", src_port));
    uint32_t dst_bits = deref(import_call("GetGWorldPixMap", 'L', "L", dst_port));
    uint32_t srp = put_rect(mm_new_ptr(8), mkrect(0, 0, 8, 20));
    uint32_t drp = put_rect(mm_new_ptr(8), mkrect(0, 0, 8, 20));
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) put_rgb_pixel(src_port, x, y, 0xFF0000);
    import_call("SetGWorld", 'V', "LL", cur_port, main_gd);
    fill_port_rgb(cur_port, 0xFF0000);
    fill_port_rgb(dst_port, 0xFFFFFF);
    import_call("SeedCFill", 'V', "LLLLWWLL", src_bits, dst_bits, srp, drp, 2, 2, 0, 0);
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 16; x++) CHECK_EQ(port_bit(dst_port, x, y), 1);
        for (int x = 16; x < 32; x++) CHECK_EQ(port_bit(dst_port, x, y), 0);
    }
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) put_rgb_pixel(src_port, x, y, 0x00FF00);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) put_rgb_pixel(cur_port, x, y, 0x0000FF);
    uint32_t match_proc = make_proc(0x400010);
    uint32_t match_data = 0xCAFEBABEu;
    uint32_t srp32 = put_rect(mm_new_ptr(8), mkrect(0, 0, 8, 32));
    uint32_t drp32 = put_rect(mm_new_ptr(8), mkrect(0, 0, 8, 32));
    fill_port_rgb(dst_port, 0xFFFFFF);
    cb_match_calls = 0; cb_match_mode = 0; cb_match_bad = 0; cb_seen_colors = 0;
    cb_seen_matchdata = 0; memset(cb_seen_seed, 0, sizeof cb_seen_seed);
    import_call("SeedCFill", 'V', "LLLLWWLL", src_bits, dst_bits, srp32, drp32, 2, 2,
                match_proc, match_data);
    CHECK_EQ(cb_match_calls, 1);
    CHECK_EQ(cb_match_bad, 0);
    CHECK_EQ(cb_seen_seed[0], 0);
    CHECK_EQ(cb_seen_seed[1], 0);
    CHECK_EQ(cb_seen_seed[2], 0xFFFF);
    CHECK_EQ(cb_seen_matchdata, match_data);
    CHECK_EQ(cb_seen_colors, 1);
    CHECK_EQ(cb_seen_rgb[0], 0x00FF00u);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) CHECK_EQ(port_bit(dst_port, x, y), 1);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) put_rgb_pixel(src_port, x, y, x < 16 ? 0xFF0000 : 0x0000FF);
    uint32_t seedred = make_rgb_ptr(0xFF0000);
    fill_port_rgb(dst_port, 0xFFFFFF);
    import_call("CalcCMask", 'V', "LLLLLLL", src_bits, dst_bits, srp32, drp32, seedred, 0, 0);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) CHECK_EQ(port_bit(dst_port, x, y), x < 16 ? 1 : 0);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) put_rgb_pixel(src_port, x, y, 0x0000FF);
    fill_port_rgb(dst_port, 0xFFFFFF);
    cb_match_calls = 0; cb_match_mode = 1; cb_match_bad = 0; cb_seen_colors = 0;
    memset(cb_seen_seed, 0, sizeof cb_seen_seed);
    import_call("CalcCMask", 'V', "LLLLLLL", src_bits, dst_bits, srp32, drp32, seedred,
                match_proc, match_data);
    CHECK_EQ(cb_match_calls, 1);
    CHECK_EQ(cb_match_bad, 0);
    CHECK_EQ(cb_seen_seed[0], 0xFFFF);
    CHECK_EQ(cb_seen_seed[1], 0);
    CHECK_EQ(cb_seen_seed[2], 0);
    CHECK_EQ(cb_seen_matchdata, match_data);
    CHECK_EQ(cb_seen_colors, 1);
    CHECK_EQ(cb_seen_rgb[0], 0x0000FFu);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) CHECK_EQ(port_bit(dst_port, x, y), 1);
    import_call("DisposeGWorld", 'V', "L", dst_port);
    import_call("DisposeGWorld", 'V', "L", cur_port);
    import_call("DisposeGWorld", 'V', "L", src_port);

    import_call("ColorBit", 'V', "W", 0);
    CHECK_EQ((int16_t)import_call("QDError", 'W', ""), 0);
    uint32_t rnd1 = import_call("Random", 'W', "");
    uint32_t rnd2 = import_call("Random", 'W', "");
    CHECK(rnd1 != rnd2);
    uint32_t hexout = mm_new_ptr(8), hexin = mm_new_ptr(20);
    memset(mem + hexout, 0, 8);
    WR8(hexin, 16);
    memcpy(mem + hexin + 1, "0123456789ABCDEF", 16);
    import_call("StuffHex", 'V', "LL", hexout, hexin);
    static const uint8_t wanthex[8] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF};
    CHECK(!memcmp(mem + hexout, wanthex, 8));
    CHECK_EQ((int)(int16_t)import_call("AngleFromSlope", 'W', "L", 0x00010000u), 135);
    CHECK_EQ((int)(int16_t)import_call("AngleFromSlope", 'W', "L", 0xFFFF0000u), 45);
    uint32_t angp = mm_new_ptr(2);
    uint32_t ar = put_rect(mm_new_ptr(8), mkrect(0, 0, 10, 10));
    WR16(angp, 0xEEEE);
    import_call("PtToAngle", 'V', "LLL", ar, (uint32_t)pt_to_l((Point){0, 5}), angp);
    CHECK_EQ(RD16(angp), 0u);
    WR16(angp, 0xEEEE);
    import_call("PtToAngle", 'V', "LLL", ar, (uint32_t)pt_to_l((Point){5, 10}), angp);
    CHECK_EQ(RD16(angp), 90u);
    mm_dispose_ptr(src); mm_dispose_ptr(dst);
    mm_dispose_ptr(out); mm_dispose_ptr(rp);
    mm_dispose_ptr(srp); mm_dispose_ptr(drp); mm_dispose_ptr(srp32); mm_dispose_ptr(drp32);
    mm_dispose_ptr(seedred); mm_dispose_ptr(hexout); mm_dispose_ptr(hexin);
    mm_dispose_ptr(angp); mm_dispose_ptr(ar);
}

static void ppc_test_devices(void) {
    uint32_t main_gd = import_call("GetMainDevice", 'L', "");
    uint32_t out = mm_new_ptr(4), rp = mm_new_ptr(8);
    put_rect(rp, mkrect(0, 0, 16, 16));
    WR32(out, 0);
    CHECK_EQ((int16_t)import_call("NewGWorld", 'W', "LWLLLL", out, 8, rp, 0, 0, 0), 0);
    uint32_t port8 = RD32(out);
    import_call("SetGWorld", 'V', "LL", port8, main_gd);
    uint32_t seed1 = import_call("GetCTSeed", 'L', "");
    CHECK(seed1 >= 1024);
    CHECK(import_call("GetCTSeed", 'L', "") > seed1);
    import_call("DisposeGWorld", 'V', "L", port8);
    put_rect(rp, mkrect(0, 0, 16, 16));
    WR32(out, 0);
    CHECK_EQ((int16_t)import_call("NewGWorld", 'W', "LWLLLL", out, 32, rp, 0, 0, 0), 0);
    uint32_t port32 = RD32(out);
    import_call("SetGWorld", 'V', "LL", port32, main_gd);

    uint32_t ct = import_call("GetCTable", 'L', "W", 4);
    CHECK(ct != 0 && deref(ct) != 0);
    CHECK_EQ(RD32(deref(ct)), 12u);
    CHECK_EQ((int16_t)RD16(deref(ct) + 6), 15);
    uint32_t gd8 = import_call("NewGDevice", 'L', "WL", 5, 8);
    CHECK(gd8 != 0 && deref(gd8) != 0);
    uint32_t gd8p = deref(gd8);
    CHECK_EQ(RD16(gd8p + 0), 5u);
    CHECK_EQ(RD16(gd8p + 4), 0u);
    CHECK_EQ(RD16(gd8p + 20), 0x5401u);
    CHECK_EQ(import_call("TestDeviceAttribute", 'B', "LW", gd8, 0), 1u);
    CHECK_EQ(import_call("TestDeviceAttribute", 'B', "LW", gd8, 1), 0u);
    CHECK_EQ(import_call("TestDeviceAttribute", 'B', "LW", gd8, 14), 1u);
    import_call("SetDeviceAttribute", 'V', "LWB", gd8, 1, 1);
    CHECK((RD16(gd8p + 20) & 2) != 0);
    CHECK_EQ(import_call("TestDeviceAttribute", 'B', "LW", gd8, 1), 1u);
    import_call("SetDeviceAttribute", 'V', "LWB", gd8, 1, 0);
    CHECK_EQ(import_call("TestDeviceAttribute", 'B', "LW", gd8, 1), 0u);
    import_call("DisposeGDevice", 'V', "L", gd8);
    CHECK_EQ(mm_handle_size(gd8), 0u);
    import_call("DisposeCTable", 'V', "L", ct);
    CHECK_EQ(mm_handle_size(ct), 0u);

    uint32_t bgp = mm_new_ptr(6), fgp = mm_new_ptr(6);
    memset(mem + bgp, 0, 6);
    WR16(fgp, 0xFFFF); WR16(fgp + 2, 0xFFFF); WR16(fgp + 4, 0xFFFF);
    CHECK_EQ(import_call("GetGray", 'B', "LLL", main_gd, bgp, fgp), 1u);
    CHECK_EQ(RD16(fgp), 0x7777u);
    CHECK_EQ(RD16(fgp + 2), 0x7777u);
    CHECK_EQ(RD16(fgp + 4), 0x7777u);
    WR16(fgp, 0xFFFF); WR16(fgp + 2, 0xFFFF); WR16(fgp + 4, 0xFFFF);
    import_call("SetGWorld", 'V', "LL", 0, main_gd);
    CHECK_EQ(import_call("GetGray", 'B', "LLL", 0, bgp, fgp), 1u);
    CHECK_EQ(RD16(fgp), 0x7777u);
    CHECK_EQ(import_call("GetGray", 'B', "LLL", main_gd, bgp, 0), 0u);

    uint32_t proc = make_proc(0x400020);
    uint32_t user = 0x11223344u;
    uint32_t rgn = import_call("NewRgn", 'L', "");
    import_call("SetRectRgn", 'V', "LWWWW", rgn, 10, 20, 30, 40);
    cb_dev_count = 0;
    import_call("DeviceLoop", 'V', "LLLL", rgn, proc, user, 0);
    CHECK_EQ(cb_dev_count, 1);
    CHECK_EQ(cb_dev_gdh[0], main_gd);
    CHECK_EQ(cb_dev_depth[0], 8);
    CHECK_EQ(cb_dev_flags[0], 0xFD01);
    CHECK_EQ(cb_dev_user[0], user);
    cb_dev_count = 0;
    import_call("DeviceLoop", 'V', "LLLL", 0, proc, user, 4);
    CHECK_EQ(cb_dev_count, 1);
    CHECK_EQ(cb_dev_gdh[0], main_gd);
    import_call("DisposeRgn", 'V', "L", rgn);

    uint32_t ct2 = import_call("GetCTable", 'L', "W", 4);
    import_call("CTabChanged", 'V', "L", ct2);
    import_call("CTabChanged", 'V', "L", 0);
    import_call("PixPatChanged", 'V', "L", 0);
    import_call("PortChanged", 'V', "L", port32);
    import_call("PortChanged", 'V', "L", 0);
    import_call("GDeviceChanged", 'V', "L", main_gd);
    import_call("GDeviceChanged", 'V', "L", 0);
    import_call("DisposeCTable", 'V', "L", ct2);
    import_call("DisposeGWorld", 'V', "L", port32);
    mm_dispose_ptr(bgp);
    mm_dispose_ptr(fgp);
    mm_dispose_ptr(out);
    mm_dispose_ptr(rp);
}

static void ppc_test_picture_utilities(void) {
    uint32_t fixture = make_pu_fixture();
    uint32_t info = mm_new_ptr(104);
    memset(mem + info, 0, 104);
    static const uint32_t pal3[3] = {0x0000FF, 0x00FF00, 0xFF0000};
    static const uint32_t pal4[4] = {0x0000FF, 0x00FF00, 0xFF0000, 0x000000};
    CHECK_EQ((int16_t)import_call("GetPictInfo", 'W', "LLWWWW", fixture, info, 0x0F, 4, 0, 0), 0);
    CHECK_EQ(RD16(info + 0), 0u);
    CHECK_EQ(RD32(info + 2), 3u);
    CHECK_EQ(RD32(info + 14), 0x00600000u);
    CHECK_EQ(RD32(info + 18), 0x00480000u);
    CHECK_EQ(RD16(info + 22), 1u);
    Rect sr = rd_rect(info + 24);
    CHECK(sr.top == 0 && sr.left == 0 && sr.bottom == 21 && sr.right == 42);
    CHECK_EQ(RD32(info + 32), 2u);
    CHECK_EQ(RD32(info + 40), 3u);
    check_palette_entries(RD32(info + 6), 4, pal4);
    check_ctab_entries(RD32(info + 10), 4, pal4);
    check_pu_comments(info);
    check_pu_font(info);
    pu_free_info(info);
    CHECK_EQ((int16_t)import_call("GetPictInfo", 'W', "LLWWWW", fixture, info, 0x1F, 4, 0, 0), 0);
    CHECK_EQ(RD32(info + 2), 3u);
    check_palette_entries(RD32(info + 6), 3, pal3);
    check_ctab_entries(RD32(info + 10), 4, pal4);
    check_pu_comments(info);
    check_pu_font(info);
    pu_free_info(info);
    CHECK_EQ((int16_t)import_call("GetPictInfo", 'W', "LLWWWW", fixture, info, 0x0F, 4, 0, 1),
             pictInfoVersionErr);
    CHECK_EQ((int16_t)import_call("GetPictInfo", 'W', "LLWWWW", fixture, info, 0x03, 4, 3, 0),
             cantLoadPickMethodErr);

    uint32_t out = mm_new_ptr(4), rp = mm_new_ptr(8);
    put_rect(rp, mkrect(0, 0, 4, 4));
    WR32(out, 0);
    CHECK_EQ((int16_t)import_call("NewGWorld", 'W', "LWLLLL", out, 32, rp, 0, 0, 0), 0);
    uint32_t gport = RD32(out);
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            put_rgb_pixel(gport, x, y, (x < 2 && y < 2) ? 0x8000FF : 0x00FFFF);
    uint32_t gpm = import_call("GetGWorldPixMap", 'L', "L", gport);
    CHECK_EQ((int16_t)import_call("GetPixMapInfo", 'W', "LLWWWW", gpm, info, 0x1F, 4, 0, 0),
             pictInfoVerbErr);
    CHECK_EQ((int16_t)import_call("GetPixMapInfo", 'W', "LLWWWW", gpm, info, 0x13, 4, 0, 0), 0);
    CHECK_EQ(RD32(info + 2), 2u);
    static const uint32_t pal_cp[2] = {0x00FFFF, 0x8000FF};
    static const uint32_t ctab_cp[4] = {0x00FFFF, 0x8000FF, 0, 0};
    check_palette_entries(RD32(info + 6), 2, pal_cp);
    check_ctab_entries(RD32(info + 10), 4, ctab_cp);
    CHECK_EQ(RD32(info + 14), 0x00480000u);
    CHECK_EQ(RD32(info + 18), 0x00480000u);
    CHECK_EQ(RD16(info + 22), 32u);
    sr = rd_rect(info + 24);
    CHECK(sr.top == 0 && sr.left == 0 && sr.bottom == 4 && sr.right == 4);
    CHECK_EQ(RD32(info + 64), 0u);
    CHECK_EQ(RD32(info + 68), 1u);
    pu_free_info(info);

    uint32_t idp = mm_new_ptr(4);
    WR32(idp, 0);
    CHECK_EQ((int16_t)import_call("NewPictInfo", 'W', "LWWWW", idp, 0x1F, 4, 0, 0), 0);
    uint32_t id = RD32(idp);
    CHECK(id != 0);
    CHECK_EQ((int16_t)import_call("RecordPictInfo", 'W', "LL", id, fixture), 0);
    CHECK_EQ((int16_t)import_call("RecordPixMapInfo", 'W', "LL", id, gpm), 0);
    CHECK_EQ((int16_t)import_call("RetrievePictInfo", 'W', "LLW", id, info, 4), 0);
    CHECK_EQ(RD32(info + 2), 5u);
    static const uint32_t pal_merge[4] = {0x00FFFF, 0x0000FF, 0x00FF00, 0x8000FF};
    check_palette_entries(RD32(info + 6), 4, pal_merge);
    check_ctab_entries(RD32(info + 10), 4, pal_merge);
    CHECK_EQ(RD32(info + 14), 0x00600000u);
    CHECK_EQ(RD32(info + 18), 0x00480000u);
    CHECK_EQ(RD16(info + 22), 32u);
    sr = rd_rect(info + 24);
    CHECK(sr.top == 0 && sr.left == 0 && sr.bottom == 21 && sr.right == 42);
    CHECK_EQ(RD32(info + 32), 2u);
    CHECK_EQ(RD32(info + 40), 3u);
    CHECK_EQ(RD32(info + 64), 0u);
    CHECK_EQ(RD32(info + 68), 1u);
    check_pu_comments(info);
    check_pu_font(info);
    pu_free_info(info);
    CHECK_EQ((int16_t)import_call("RetrievePictInfo", 'W', "LLW", id, info, 5), colorsRequestedErr);
    CHECK_EQ((int16_t)import_call("DisposePictInfo", 'W', "L", id), 0);
    CHECK_EQ((int16_t)import_call("DisposePictInfo", 'W', "L", id), pictInfoIDErr);
    WR32(idp, 0);
    CHECK_EQ((int16_t)import_call("NewPictInfo", 'W', "LWWWW", idp, 0x03, 4, 0, 0), 0);
    uint32_t id2 = RD32(idp);
    CHECK(id2 != 0);
    CHECK_EQ((int16_t)import_call("DisposPictInfo", 'W', "L", id2), 0);
    CHECK_EQ((int16_t)import_call("DisposePictInfo", 'W', "L", id2), pictInfoIDErr);
    import_call("DisposeGWorld", 'V', "L", gport);
    import_call("KillPicture", 'V', "L", fixture);
    mm_dispose_ptr(idp);
    mm_dispose_ptr(out);
    mm_dispose_ptr(rp);
    mm_dispose_ptr(info);
}

static void test_ppc_imports(void) {
    ppc_test_gworld();
    ppc_test_colour_and_shapes();
    ppc_test_geometry();
    ppc_test_cursors();
    ppc_test_text_and_std();
    ppc_test_seed_and_misc();
    ppc_test_devices();
    ppc_test_picture_utilities();
}
#endif

static void invoke_tetextbox(int use_ppc_import, uint32_t text, int len, uint32_t box, int just) {
#if RT_CPU_PPC
    if (use_ppc_import) {
        import_call("TETextBox", 'V', "LLLW", text, (uint32_t)len, box, (uint32_t)just);
        return;
    }
#else
    (void)use_ppc_import;
#endif
    call_trap(0xA9CE, 'V', "LLLW", text, (uint32_t)len, box, (uint32_t)just);
}

static void check_tetextbox_clears_background(int use_ppc_import) {
    uint32_t main_gd = qd_get_device_list();
    uint32_t out = mm_new_ptr(4), rp = mm_new_ptr(8);
    Rect port_bounds = mkrect(0, 0, 32, 64);
    Rect box = mkrect(3, 5, 25, 55);
    put_rect(rp, port_bounds);
    CHECK_EQ(new_gworld(out, 32, rp, 0, 0, 0), 0);
    uint32_t port = RD32(out);
    CHECK(port != 0);
    set_gworld(port, main_gd);
    fill_port_rgb(port, 0xFF0000);

    uint32_t fg_black = make_rgb_ptr(0x000000), bg_blue = make_rgb_ptr(0x0000FF);
    uint8_t bkidx[4] = {0, 1, 1, 0};
    uint32_t bkpp = make_pixel_pixpat(0x0000FF, 0x00FFFF, bkidx);
    uint32_t orig_bkpixpat = RD32(port + CPORT_BKPIXPAT);
    CHECK(bkpp != 0);
    call_trap(0xAA14, 'V', "L", fg_black);
    call_trap(0xAA15, 'V', "L", bg_blue);
    call_trap(0xAA0B, 'V', "L", bkpp);
    call_trap(0xA887, 'V', "W", 3);
    call_trap(0xA88A, 'V', "W", 12);
    call_trap(0xA888, 'V', "W", 0);
    call_trap(0xA889, 'V', "W", 1);

    uint32_t textp = mm_new_ptr(2);
    uint32_t boxp = put_rect(mm_new_ptr(8), box);
    WR8(textp, 'H');
    WR8(textp + 1, 'i');
    invoke_tetextbox(use_ppc_import, textp, 2, boxp, 1);

    int black_before = 0;
    for (int y = box.top; y < box.bottom; y++)
        for (int x = box.left; x < box.right; x++)
            if (get_rgb_pixel(port, x, y) == 0x000000u) black_before++;
    CHECK(black_before > 0);

    WR8(textp, '\r');
    invoke_tetextbox(use_ppc_import, textp, 1, boxp, 1);

    int inside_bad = 0;
    for (int y = box.top; y < box.bottom; y++) {
        for (int x = box.left; x < box.right; x++) {
            uint32_t want = bkidx[(y & 1) * 2 + (x & 1)] ? 0x00FFFFu : 0x0000FFu;
            uint32_t got = get_rgb_pixel(port, x, y);
            if (got != want) {
                if (!inside_bad)
                    fprintf(stderr, "FAIL TETextBox erase pixel %d,%d got %06X want %06X\n", x, y, got, want);
                inside_bad++;
            }
        }
    }
    CHECK_EQ(inside_bad, 0);
    CHECK_EQ(get_rgb_pixel(port, 0, 0), 0xFF0000u);
    CHECK_EQ(get_rgb_pixel(port, box.left - 1, (box.top + box.bottom) / 2), 0xFF0000u);
    CHECK_EQ(get_rgb_pixel(port, box.right, (box.top + box.bottom) / 2), 0xFF0000u);
    CHECK_EQ(get_rgb_pixel(port, (box.left + box.right) / 2, box.bottom), 0xFF0000u);

    call_trap(0xAA0B, 'V', "L", orig_bkpixpat);
    call_trap(0xAA08, 'V', "L", bkpp);
    dispose_gworld(port);
    mm_dispose_ptr(out);
    mm_dispose_ptr(rp);
    mm_dispose_ptr(fg_black);
    mm_dispose_ptr(bg_blue);
    mm_dispose_ptr(textp);
    mm_dispose_ptr(boxp);
}

static void check_tetextbox_wraps_words(int use_ppc_import) {
    uint32_t main_gd = qd_get_device_list();
    uint32_t out = mm_new_ptr(4), rp = mm_new_ptr(8);
    Rect port_bounds = mkrect(0, 0, 48, 64);
    Rect box = mkrect(2, 2, 44, 42);
    put_rect(rp, port_bounds);
    CHECK_EQ(new_gworld(out, 32, rp, 0, 0, 0), 0);
    uint32_t port = RD32(out);
    CHECK(port != 0);
    set_gworld(port, main_gd);
    fill_port_rgb(port, 0xFFFFFF);

    uint32_t fg_black = make_rgb_ptr(0x000000), bg_white = make_rgb_ptr(0xFFFFFF);
    call_trap(0xAA14, 'V', "L", fg_black);
    call_trap(0xAA15, 'V', "L", bg_white);
    call_trap(0xA887, 'V', "W", 3);
    call_trap(0xA88A, 'V', "W", 12);
    call_trap(0xA888, 'V', "W", 0);
    call_trap(0xA889, 'V', "W", 1);

    static const char words[] = "one two three";
    int len = (int)sizeof words - 1;
    uint32_t textp = mm_new_ptr((uint32_t)len);
    memcpy(mem + textp, words, (size_t)len);
    uint32_t boxp = put_rect(mm_new_ptr(8), box);
    invoke_tetextbox(use_ppc_import, textp, len, boxp, 0);

    int asc = 0, desc = 0, wid = 0, lead = 0;
    font_info(3, 12, 0, &asc, &desc, &wid, &lead);
    int lh = asc + desc + lead;
    int second_top = box.top + lh;
    int first_ink = 0, wrapped_ink = 0;
    for (int y = box.top; y < box.bottom; y++) {
        for (int x = box.left; x < box.right; x++) {
            if (get_rgb_pixel(port, x, y) != 0x000000u) continue;
            if (y < second_top) first_ink++;
            else wrapped_ink++;
        }
    }
    CHECK(first_ink > 0);
    CHECK(wrapped_ink > 0);

    dispose_gworld(port);
    mm_dispose_ptr(out);
    mm_dispose_ptr(rp);
    mm_dispose_ptr(fg_black);
    mm_dispose_ptr(bg_white);
    mm_dispose_ptr(textp);
    mm_dispose_ptr(boxp);
}

static void test_tetextbox(void) {
    check_tetextbox_clears_background(0);
    check_tetextbox_wraps_words(0);
#if RT_CPU_PPC
    check_tetextbox_clears_background(1);
    check_tetextbox_wraps_words(1);
#endif
}

static void test_1bit_transparent(void) {
    uint32_t pix = mm_new_ptr(8);
    memset(mem + pix, 0, 8);
    DrawCtx c;
    memset(&c, 0, sizeof c);
    c.s.base = pix;
    c.s.rowBytes = 1;
    c.s.depth = 1;
    c.s.bounds = mkrect(0, 0, 1, 8);
    c.fg = 0x000000;
    c.bk = 0x000000;
    ctx_put_rgb(&c, 0, 0, 0x000000, 36);
    CHECK_EQ(bit_get(pix, 1, 0, 0), 0);
    ctx_put_rgb(&c, 1, 0, 0x0000FF, 36);
    CHECK_EQ(bit_get(pix, 1, 1, 0), 1);
    bit_put(pix, 1, 2, 0, 1);
    ctx_put_rgb(&c, 2, 0, 0x000000, 36);
    CHECK_EQ(bit_get(pix, 1, 2, 0), 1);
    ctx_put_bit(&c, 3, 0, 1, 36);
    CHECK_EQ(bit_get(pix, 1, 3, 0), 1);
    bit_put(pix, 1, 4, 0, 1);
    ctx_put_bit(&c, 4, 0, 0, 36);
    CHECK_EQ(bit_get(pix, 1, 4, 0), 1);
    mm_dispose_ptr(pix);
}

static void test_copybits_between_matching_seeds(void) {
    static const uint32_t rgbs_a[4] = {0xFFFFFF, 0x102030, 0x102030, 0}, rgbs_b[4] = {0xFFFFFF, 0x102030, 0xFF0000, 0};
    uint32_t r = put_rect(mm_new_ptr(8), mkrect(0, 0, 4, 4)), out = mm_new_ptr(4), saved = qd_port();
    uint32_t cta = make_ctab_rgbs(rgbs_a, 4), ctb = make_ctab_rgbs(rgbs_b, 4);
    for (int same = 0; same < 2; same++) {
        CHECK_EQ(new_gworld(out, 2, r, cta, 0, 0), 0);
        uint32_t src = RD32(out);
        CHECK_EQ(new_gworld(out, 2, r, ctb, 0, 0), 0);
        uint32_t dst = RD32(out);
        uint32_t spm = RD32(src + CPORT_PIXMAP), dpm = RD32(dst + CPORT_PIXMAP);
        WR32(deref(RD32(deref(spm) + 42)), 5000);
        WR32(deref(RD32(deref(dpm) + 42)), same ? 5000 : 5001);
        Surface s = port_surface(src);
        qd_surface_put_raw(&s, 1, 1, 2);
        set_gworld(dst, 0);
        call_trap(0xA8EC, 'V', "LLLLWL", src + 2, dst + 2, r, r, 0u, 0);
        CHECK_EQ(surface_raw(dst, 1, 1), same ? 2 : 1);
        set_gworld(saved, 0);
        dispose_gworld(src);
        dispose_gworld(dst);
    }
}

static void test_get_ctable(void) {
    static uint8_t clut[24];
    clut[7] = 1;
    clut[17] = 1;
    clut[18] = 0x12;
    rsrc_add_system(FOURCC('c', 'l', 'u', 't'), 200, clut, sizeof clut);
    uint32_t h = call_trap(0xAA18, 'L', "W", 200u);
    CHECK(h != 0);
    CHECK_EQ(RD32(deref(h)), 200);
    CHECK_EQ(RD16(deref(h) + 18), 0x1200);
    CHECK_EQ(call_trap(0xAA18, 'L', "W", 201u), 0);
    h = call_trap(0xAA18, 'L', "W", 34u);                      /* four greys */
    CHECK_EQ(RD32(deref(h)), 34);
    CHECK_EQ(RD16(deref(h) + 8 + 8 + 2), 0xAAAA);
}

static void test_black_is_the_last_entry(void) {
    static const uint32_t rgbs[4] = {0xFFFFFF, 0, 0xFFFF00, 0};
    uint32_t ct = make_ctab_rgbs(rgbs, 4);
    WR32(deref(ct), 5002);
    CHECK_EQ(qd_rgb_to_raw(2, ct, 0), 3);
    CHECK_EQ(qd_rgb_to_raw(2, ct, 0xFFFF00), 2);
}

static void test_hilite_mode_bit(void) {
    uint8_t old = RD8(LM_HiliteMode);
    uint32_t out = mm_new_ptr(4), saved = qd_port(), r = put_rect(mm_new_ptr(8), mkrect(0, 0, 4, 4));
    CHECK_EQ(new_gworld(out, 32, r, 0, 0, 0), 0);
    uint32_t port = RD32(out);
    set_gworld(port, 0);
    fill_port_rgb(port, 0xFFFFFF);
    WR8(LM_HiliteMode, 0x7F);
    call_trap(0xA8A4, 'V', "L", r);
    CHECK(get_rgb_pixel(port, 1, 1) != 0);
    CHECK_EQ(RD8(LM_HiliteMode), 0xFF);
    fill_port_rgb(port, 0xFFFFFF);
    call_trap(0xA8A4, 'V', "L", r);
    CHECK_EQ(get_rgb_pixel(port, 1, 1), 0);
    set_gworld(saved, 0);
    dispose_gworld(port);
    WR8(LM_HiliteMode, old);
}

static void add_resource(uint32_t type, int id, const uint16_t *words, int n) {
    uint32_t h = mm_new_handle((uint32_t)n * 2), name = mm_new_ptr(2);
    for (int i = 0; i < n; i++) WR16(deref(h) + (uint32_t)i * 2, words[i]);
    WR8(name, 0);
    call_trap(0xA9AB, 'V', "LLWL", h, type, (uint32_t)id, name);
}

static void test_grayish_text_on_a_bitmap(void) {
    enum { grayishTextOr = 49, ALTERNATE_PIXELS = 0xAA, INK_KEPT = 0xBA };
    uint32_t pix = mm_new_ptr(8);
    memset(mem + pix, 0, 8);
    DrawCtx c = { .s = { .base = pix, .rowBytes = 1, .depth = 1, .bounds = mkrect(0, 0, 2, 8) }, .fg = 0, .bk = 0xFFFFFF };
    for (int x = 0; x < 8; x++) ctx_put_bit(&c, x, 0, 1, grayishTextOr);
    CHECK_EQ(RD8(pix), ALTERNATE_PIXELS);
    WR8(pix, 0x30);
    for (int x = 0; x < 8; x++) ctx_put_bit(&c, x, 0, 1, grayishTextOr);
    CHECK_EQ(RD8(pix), INK_KEPT);
    for (int x = 0; x < 8; x++) ctx_put_bit(&c, x, 0, 0, grayishTextOr);
    CHECK_EQ(RD8(pix), INK_KEPT);
    mm_dispose_ptr(pix);
}

static void test_grayish_text_in_colour(void) {
    enum { grayishTextOr = 49, WHITE = 0xFFFFFF, RED = 0xDD0000 };
    uint32_t pix = mm_new_ptr(16);
    memset(mem + pix, 0xFF, 16);
    DrawCtx c = { .s = { .base = pix, .rowBytes = 16, .depth = 32, .bounds = mkrect(0, 0, 1, 4) }, .fg = RED, .bk = WHITE };
    for (int x = 0; x < 4; x++) ctx_put_bit(&c, x, 0, 1, grayishTextOr);
    CHECK_EQ(RD32(pix) & WHITE, RED);
    CHECK_EQ(RD32(pix + 4) & WHITE, WHITE);
    CHECK_EQ(RD32(pix + 8) & WHITE, RED);
    CHECK_EQ(RD32(pix + 12) & WHITE, WHITE);
    mm_dispose_ptr(pix);
}

static void test_font_without_a_space(void) {
    enum { family = 500, fontID = 900 };
    /* first ' ', last '"', 5 wide, 4 high, ascent 3, one word a row; '!' and the symbol have ink */
    static const uint16_t font[] = {0x9000, 32, 34, 5, 0, 0, 5, 4, 14, 3, 1, 0, 1,
                                    0xF800, 0xF800, 0xF800, 0xF800,
                                    0, 0, 2, 2, 5,
                                    0xFFFF, 0x0003, 0xFFFF, 0x0104};
    uint16_t fond[30] = {0, family, 32, 34};
    fond[27] = 12;
    fond[29] = fontID;
    add_resource(FOURCC('F', 'O', 'N', 'T'), fontID, font, (int)(sizeof font / sizeof font[0]));
    add_resource(FOURCC('F', 'O', 'N', 'D'), family, fond, 30);
    const Strike *s = font_strike(family, 12, 0);
    CHECK_EQ(s->width['!'], 3);
    CHECK_EQ(s->gw['!'], 2);
    CHECK_EQ(s->width['"'], 4);
    CHECK_EQ(s->gw['"'], 3);
    CHECK_EQ(s->width[' '], 4);
    CHECK_EQ(s->gw[' '], 0);
}

static void test_bold_text_looks_for_its_font_only_once(void) {
    enum { family = 501, fontID = 901, bold = 1 };
    static const uint8_t text[] = "boldface";
    static const uint16_t font[] = {0x9000, 32, 32, 5, 0, 0, 5, 4, 10, 3, 1, 0, 1,
                                    0xF800, 0xF800, 0xF800, 0xF800,
                                    0, 2, 5,
                                    0x0003, 0x0104};
    uint16_t fond[30] = {0, family, 32, 32};
    fond[27] = 12;
    fond[29] = fontID;
    int width = text_width(family, 12, bold, text, 8);
    add_resource(FOURCC('F', 'O', 'N', 'T'), fontID, font, (int)(sizeof font / sizeof font[0]));
    add_resource(FOURCC('F', 'O', 'N', 'D'), family, fond, 30);
    CHECK_EQ(text_width(family, 12, bold, text, 8), width);
    CHECK_EQ(text_width(family, 14, bold, text, 8), text_width(family, 14, 0, text, 8) + 8);
}

static void test_system_fonts_have_the_line_height_of_the_mac(void) {
    enum { geneva = 3, courier = 22 };
    static const struct { int family, size, height; } cases[] = {
        {geneva, 9, 12}, {geneva, 10, 13}, {geneva, 12, 16}, {geneva, 18, 24},
        {courier, 9, 9}, {courier, 10, 10}, {courier, 12, 12}, {courier, 24, 24}};
    for (int i = 0; i < 8; i++) {
        const Strike *s = font_strike(cases[i].family, cases[i].size, 0);
        CHECK_EQ(s->ascent + s->descent + s->leading, cases[i].height);
        CHECK_EQ(s->height, s->ascent + s->descent);
    }
}

static void test_rgb_colours_on_a_basic_port_become_classic_ones(void) {
    static const struct { uint32_t rgb, fg; } cases[] = {
        {0x000000, 33}, {0xFFFFFF, 30}, {0xFF2010, 205}, {0x10C020, 341},
        {0x000090, 409}, {0x00FFFF, 273}, {0xF000F0, 137}, {0xFFFF33, 69}};
    uint32_t saved = qd_port(), port = mm_new_ptr(256), rgb = mm_new_ptr(8);
    call_trap(0xA86F, 'V', "L", port);
    for (int i = 0; i < 8; i++) {
        rgb_to_mac(cases[i].rgb, rgb);
        call_trap(0xAA14, 'V', "L", rgb);
        call_trap(0xAA15, 'V', "L", rgb);
        CHECK_EQ(RD32(port + PORT_FGCOLOR), cases[i].fg);
        CHECK_EQ(RD32(port + PORT_BKCOLOR), cases[i].fg);
    }
    qd_set_port(saved);
}

static void test_picture_starts_in_black(void) {
    uint32_t out = mm_new_ptr(4), rp = mm_new_ptr(8);
    Rect frame = mkrect(0, 0, 8, 8);
    put_rect(rp, frame);
    CHECK_EQ(new_gworld(out, 32, rp, 0, 0, 0), 0);
    uint32_t port = RD32(out), rgb = mm_new_ptr(8);
    set_gworld(port, qd_get_device_list());
    fill_port_rgb(port, 0xFFFFFF);
    uint8_t store[256];
    Buf b;
    buf_init(&b, store, sizeof store);
    buf_pict_begin(&b, frame, 1, 0x00480000u, 0x00480000u, frame);
    buf_op(&b, 0x0031); /* paintRect */
    buf_rect(&b, mkrect(2, 2, 6, 6));
    uint32_t pic = buf_finish_pict(&b);
    rgb_to_mac(0xFF0000, rgb);
    call_trap(0xAA14, 'V', "L", rgb);
    call_trap(0xA8F6, 'V', "LL", pic, rp);
    CHECK_EQ(get_rgb_pixel(port, 3, 3), 0x000000);
    CHECK_EQ(get_rgb_pixel(port, 0, 0), 0xFFFFFF);
    call_trap(0xA8F5, 'V', "L", pic);
    dispose_gworld(port);
    mm_dispose_ptr(rgb); mm_dispose_ptr(out); mm_dispose_ptr(rp);
}

typedef enum { NO_LENGTH, WORD_LENGTH, WORD_LENGTH_WITH_ITSELF, LONG_LENGTH } LengthField;

static bool drawing_continues_after(uint32_t port, uint16_t opcode, LengthField length, int data_bytes) {
    uint8_t store[512];
    Buf b;
    Rect frame = mkrect(0, 0, 8, 8);
    uint32_t at = mm_new_ptr(8);
    buf_init(&b, store, sizeof store);
    buf_pict_begin(&b, frame, 1, 0x00480000u, 0x00480000u, frame);
    buf_op(&b, opcode);
    if (length == WORD_LENGTH) buf_u16(&b, (uint16_t)data_bytes);
    if (length == WORD_LENGTH_WITH_ITSELF) buf_u16(&b, (uint16_t)(data_bytes + 2));
    if (length == LONG_LENGTH) buf_u32(&b, (uint32_t)data_bytes);
    for (int i = 0; i < data_bytes; i++) buf_u8(&b, i & 1 ? 0xFF : 0);
    buf_op(&b, 0x0031);
    buf_rect(&b, mkrect(2, 2, 6, 6));
    uint32_t pic = buf_finish_pict(&b);
    fill_port_rgb(port, 0xFFFFFF);
    call_trap(0xA8F6, 'V', "LL", pic, put_rect(at, frame));
    call_trap(0xA8F5, 'V', "L", pic);
    mm_dispose_ptr(at);
    return get_rgb_pixel(port, 3, 3) == 0;
}

static void test_reserved_picture_opcodes_are_skipped(void) {
    static const struct { uint16_t first, last; LengthField length; int data_bytes; } reserved[] = {
        { 0x0024, 0x0027, WORD_LENGTH, 6 }, { 0x002F, 0x002F, WORD_LENGTH, 6 }, { 0x0035, 0x0037, NO_LENGTH, 8 },
        { 0x003D, 0x003F, NO_LENGTH, 0 }, { 0x0045, 0x0047, NO_LENGTH, 8 }, { 0x004D, 0x004F, NO_LENGTH, 0 },
        { 0x0055, 0x0057, NO_LENGTH, 8 }, { 0x005D, 0x005F, NO_LENGTH, 0 }, { 0x0065, 0x0067, NO_LENGTH, 12 },
        { 0x006D, 0x006F, NO_LENGTH, 4 }, { 0x0075, 0x0077, WORD_LENGTH_WITH_ITSELF, 12 },
        { 0x007D, 0x007F, NO_LENGTH, 0 }, { 0x0085, 0x0087, WORD_LENGTH_WITH_ITSELF, 8 },
        { 0x008D, 0x008F, NO_LENGTH, 0 }, { 0x0092, 0x0097, WORD_LENGTH, 6 }, { 0x009C, 0x009F, WORD_LENGTH, 6 },
        { 0x00A2, 0x00AF, WORD_LENGTH, 6 }, { 0x00B0, 0x00CF, NO_LENGTH, 0 }, { 0x00D0, 0x00FE, LONG_LENGTH, 7 },
        { 0x0100, 0x01FF, NO_LENGTH, 2 }, { 0x0200, 0x0200, NO_LENGTH, 4 }, { 0x0BFF, 0x0BFF, NO_LENGTH, 22 },
        { 0x7F00, 0x7FFF, NO_LENGTH, 254 }, { 0x8000, 0x80FF, NO_LENGTH, 0 }, { 0x8100, 0x8100, LONG_LENGTH, 7 },
        { 0xFFFF, 0xFFFF, LONG_LENGTH, 7 }
    };
    uint32_t out = mm_new_ptr(4), bounds = mm_new_ptr(8);
    CHECK_EQ(new_gworld(out, 32, put_rect(bounds, mkrect(0, 0, 8, 8)), 0, 0, 0), 0);
    uint32_t port = RD32(out);
    set_gworld(port, qd_get_device_list());
    for (size_t i = 0; i < sizeof reserved / sizeof reserved[0]; i++)
        for (uint32_t opcode = reserved[i].first; opcode <= reserved[i].last; opcode++)
            if (!drawing_continues_after(port, (uint16_t)opcode, reserved[i].length, reserved[i].data_bytes)) {
                fprintf(stderr, "FAIL drawing stops at picture opcode %04X\n", opcode);
                failures++;
            }
    for (uint16_t opcode = 0x0017; opcode <= 0x0019; opcode++)
        CHECK(!drawing_continues_after(port, opcode, NO_LENGTH, 0));
    dispose_gworld(port);
    mm_dispose_ptr(bounds);
    mm_dispose_ptr(out);
}

int main(void) {
    px_alloc_screen(LAYOUT_HEAP_START - LAYOUT_SCREEN_BASE);
    screen_w = 800;
    screen_h = 600;
    screen_fixed = true;
    rt_init(true, 1, NULL);
    uint32_t globals = mm_new_ptr(512) + 256;
    call_trap(0xA86E, 'V', "L", globals);
    test_grayish_text_on_a_bitmap();
    test_grayish_text_in_colour();
    test_font_without_a_space();
    test_bold_text_looks_for_its_font_only_once();
    test_system_fonts_have_the_line_height_of_the_mac();
    test_rgb_colours_on_a_basic_port_become_classic_ones();
    test_1bit_transparent();
    test_depths();
    test_update_gworld();
    test_pict_roundtrip();
    test_open_cpicture();
    test_pict_playback();
    test_pict_indexed_packbits_default();
    test_pict_pixpat_packbits_default();
    test_picture_starts_in_black();
    test_reserved_picture_opcodes_are_skipped();
    test_seed_bitmaps();
    test_seed_colour();
    test_std_traps();
    test_move_port_to();
    test_move_port_to_leaves_the_window_where_it_is();
    test_port_geometry();
    test_near_matches_on_indexed_surfaces();
    test_colour_search();
    test_reserved_entries_match_no_colour();
    test_inset_region();
    test_frame_pen_size();
    test_devices_and_gray();
    test_cursors();
    test_pixpat_and_modes();
    test_pict_colour_roundtrip();
    test_picture_utilities();
    test_tetextbox();
    test_copybits_between_matching_seeds();
    test_get_ctable();
    test_black_is_the_last_entry();
    test_hilite_mode_bit();
#if RT_CPU_PPC
    test_ppc_imports();
#endif
    if (failures)
        fprintf(stderr, "quickdraw tests: %d failure(s)\n", failures);
    else
        printf("quickdraw tests: ok\n");
    return failures ? 1 : 0;
}
