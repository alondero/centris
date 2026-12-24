/* QuickDraw internals shared by the graphics, window, menu, dialog and text modules. */
#pragma once
#include "runtime.h"
#include "display.h"

/* ---- host regions: per-row sorted boundary lists ([x0,x1) [x2,x3) ...) ------------ */
typedef struct {
    int top, bottom;   /* rows [top, bottom) */
    int *start;        /* start[i] .. start[i+1] index xs for row top+i */
    int16_t *xs;
    int nxs, capxs;
} HRgn;

enum { HR_SECT, HR_UNION, HR_DIFF, HR_XOR };

void hr_init(HRgn *r);
void hr_free(HRgn *r);
void hr_copy(HRgn *dst, const HRgn *src);
void hr_from_rect(HRgn *r, Rect rc);
void hr_from_mac(HRgn *r, uint32_t rgnh);
void hr_to_mac(const HRgn *r, uint32_t rgnh);
void hr_op(HRgn *out, const HRgn *a, const HRgn *b, int op);
void hr_offset(HRgn *r, int dh, int dv);
void hr_inset(HRgn *r, int dh, int dv);
int hr_row(const HRgn *r, int y, const int16_t **xs);
int hr_is_empty(const HRgn *r);
Rect hr_bbox(const HRgn *r);
int hr_contains(const HRgn *r, int h, int v);
void hr_sect_rect(HRgn *r, Rect rc);
void hr_map(HRgn *out, const HRgn *in, Rect src, Rect dst);
void hr_from_bitmap(HRgn *r, uint32_t base, int row_bytes, Rect bounds);
int hr_to_mac_checked(const HRgn *r, uint32_t rgnh);

/* Mac region handles */
uint32_t rgn_new(void);
void rgn_dispose(uint32_t h);
void rgn_set_rect(uint32_t h, Rect r);
Rect rgn_bbox(uint32_t h);
void rgn_copy(uint32_t src, uint32_t dst);
void rgn_op(uint32_t a, uint32_t b, uint32_t dst, int op);
void rgn_offset(uint32_t h, int dh, int dv);
int rgn_is_empty(uint32_t h);
int rgn_pt_in(uint32_t h, Point p);
void qd_rgn_open(void);
void qd_rgn_close(uint32_t dest);
int qd_rgn_is_open(void);

/* ---- pixel surfaces ------------------------------------------------------------------ */
typedef struct {
    uint32_t base;
    int rowBytes;
    int depth;
    Rect bounds;     /* local coordinate of pixel (0,0) is (bounds.left, bounds.top) */
    uint32_t ctab;   /* CTabHandle for indexed pixmaps, 0 = default for depth */
} Surface;

typedef struct {
    int type;            /* 0 = 8x8 bit pattern with fg/bk, 1 = colour pixels */
    uint8_t bits[8];
    int w, h;
    uint32_t *rgb;       /* host-owned when type 1 */
} Pat;

typedef struct {
    Surface s;
    HRgn clip;           /* local coordinates */
    uint32_t fg, bk;     /* 0xRRGGBB */
    uint16_t op[3];      /* rgbOpColor: blend weights / addPin max / subPin min */
    uint32_t hilite;     /* 0xRRGGBB */
    int hilite_used;     /* a transferred highlight bit must be reset */
    int basic;           /* GrafPort rather than CGrafPort (basic OpColor defaults) */
} DrawCtx;

/* ports */
#define PORT_RECT 16
#define PORT_VIS 24
#define PORT_CLIP 28
#define PORT_BKPAT 32
#define PORT_FILLPAT 40
#define PORT_PNLOC 48
#define PORT_PNSIZE 52
#define PORT_PNMODE 56
#define PORT_PNPAT 58
#define PORT_PNVIS 66
#define PORT_TXFONT 68
#define PORT_TXFACE 70
#define PORT_TXMODE 72
#define PORT_TXSIZE 74
#define PORT_SPEXTRA 76
#define PORT_FGCOLOR 80
#define PORT_BKCOLOR 84
#define PORT_SIZE 108
/* colour port only */
#define CPORT_PIXMAP 2
#define CPORT_VERSION 6
#define CPORT_CHEXTRA 12
#define CPORT_PNLOCFRAC 14
#define CPORT_BKPIXPAT 32
#define CPORT_RGBFG 36
#define CPORT_RGBBK 42
#define CPORT_PNPIXPAT 58
#define CPORT_FILLPIXPAT 62

uint32_t qd_port(void);
void qd_set_port(uint32_t p);
uint32_t qd_globals(void);
int port_is_color(uint32_t port);
Surface port_surface(uint32_t port);
Rect port_rect(uint32_t port);
Point port_origin(uint32_t port);
void port_init(uint32_t port, int color);
void port_close(uint32_t port); /* frees what port_init allocated, not the record */
void port_set_rgb_fg(uint32_t port, uint32_t rgb);
void port_set_rgb_bk(uint32_t port, uint32_t rgb);
uint32_t port_fg(uint32_t port);
uint32_t port_bk(uint32_t port);
uint32_t screen_pixmap(void);
uint32_t main_gdevice(void);

/* a window's bitmap draws into that window's own pixels (wm.c) */
int wm_window_surface(uint32_t bitmap, Surface *out);

void ctx_from_port(DrawCtx *c, uint32_t port);
void ctx_screen(DrawCtx *c, const HRgn *clip);
void ctx_free(DrawCtx *c);
void ctx_fill(DrawCtx *c, const HRgn *shape, const Pat *p, int mode);
void ctx_fill_rect(DrawCtx *c, Rect r, const Pat *p, int mode);
void ctx_solid_rect(DrawCtx *c, Rect r, uint32_t rgb);
void ctx_frame_rect(DrawCtx *c, Rect r, int pw, int ph, uint32_t rgb);
void ctx_invert_rect(DrawCtx *c, Rect r);
void ctx_line(DrawCtx *c, int h0, int v0, int h1, int v1, int pw, int ph, const Pat *p, int mode);
void ctx_oval(DrawCtx *c, Rect r, const Pat *p, int mode, int frame, int pw);
void ctx_round_rect(DrawCtx *c, Rect r, int ow, int oh, const Pat *p, int mode, int frame, int pw);
void ctx_put_bit(DrawCtx *c, int x, int y, int bit, int mode);
void ctx_put_rgb(DrawCtx *c, int x, int y, uint32_t rgb, int mode);
uint32_t surf_get_rgb(const Surface *s, int px, int py);
void hr_oval(HRgn *r, Rect rc);
void hr_round_rect(HRgn *r, Rect rc, int ow, int oh);

Pat pat_solid_black(void);
Pat pat_from_bits(uint32_t addr);
Pat pat_from_pixpat(uint32_t pixpat);
Pat port_pen_pat(uint32_t port);
Pat port_bk_pat(uint32_t port);
void pat_free(Pat *p);

uint32_t ctab_rgb(uint32_t ctab, int depth, int index);
uint32_t rgb_from_mac(uint32_t rgbaddr);
void rgb_to_mac(uint32_t rgb, uint32_t addr);
uint32_t classic_color(int32_t c);

/* colour conversion shared by window pixels, the host presentation layer and tests */
uint32_t qd_new_ctab_seed(void);
uint32_t qd_raw_to_rgb(int depth, uint32_t ctab, uint32_t raw);
uint32_t qd_rgb_to_raw(int depth, uint32_t ctab, uint32_t rgb);
uint32_t qd_surface_get_raw(const Surface *s, int px, int py);
void qd_surface_put_raw(const Surface *s, int px, int py, uint32_t raw);
void qd_decode_rows(int depth, uint32_t ctab, const uint8_t *base, int row_bytes, int width, int height,
                    uint32_t *out_rgb);

/* display/device helpers shared by QuickDraw, the Window Manager and PowerPC imports */
uint32_t qd_display_ctab(void);
void qd_pixmap_set(uint32_t pm, uint32_t base, int rowBytes, Rect bounds, int depth, uint32_t ctab);
void qd_on_display_mode_changed(void);
void qd_on_display_page_changed(void);
void qd_release_display_ctab(void);
short qd_has_depth(uint32_t gdh, int depth, int which_flags, int flags);
short qd_set_depth(uint32_t gdh, int depth, int which_flags, int flags);
int qd_test_device_attribute(uint32_t gdh, int attribute);
void qd_set_device_attribute(uint32_t gdh, int attribute, int value);
uint32_t qd_new_gdevice(int16_t ref_num, uint32_t mode);
void qd_init_gdevice(uint32_t gdh, int16_t ref_num, uint32_t mode);
void qd_dispose_gdevice(uint32_t gdh);
uint32_t qd_get_device_list(void);
uint32_t qd_get_next_device(uint32_t gdh);
uint32_t qd_get_max_device(uint32_t rectp);

/* Low-level QuickDraw routines shared by 68k traps and PowerPC imports. */
int qd_bitmap_to_region(uint32_t rgnh, uint32_t bm);
int qd_get_gray(uint32_t gdh, uint32_t bg_ptr, uint32_t fg_ptr);
void qd_device_loop(uint32_t drawing_rgn, uint32_t proc, uint32_t user_data, uint32_t flags);
void qd_ctab_changed(uint32_t ctab);
void qd_pixpat_changed(uint32_t pixpat);
void qd_port_changed(uint32_t port);
void qd_gdevice_changed(uint32_t gdh);

/* Picture Utilities (Pack15 selector dispatcher). Each returns an OSErr. */
int qd_get_pict_info(uint32_t pich, uint32_t info, int verb, int colors_req, int pick, int version);
int qd_get_pixmap_info(uint32_t pmh, uint32_t info, int verb, int colors_req, int pick, int version);
int qd_new_pict_info(uint32_t idp, int verb, int colors_req, int pick, int version);
int qd_record_pict_info(uint32_t id, uint32_t pich);
int qd_record_pixmap_info(uint32_t id, uint32_t pmh);
int qd_retrieve_pict_info(uint32_t id, uint32_t info, int colors_req);
int qd_dispose_pict_info(uint32_t id);

/* drawing helpers used by Window/Menu/Dialog managers */
void draw_bits_from_surface(DrawCtx *dst, const Surface *src, Rect srcR, Rect dstR, int mode,
                            const HRgn *mask);
void draw_mask_bits(DrawCtx *dst, const Surface *src, const Surface *mask, Rect srcR, Rect maskR, Rect dstR);
void draw_mask_bits_mode(DrawCtx *dst, const Surface *src, const Surface *mask, Rect srcR, Rect maskR, Rect dstR, int mode);
int qd_pict_recording(void);
void qd_pict_text(int h, int v, const uint8_t *s, int n);
void qd_pict_text_word(int op, int value);
void qd_pict_text_byte(int op, int value);
void qd_pict_text_long(int op, uint32_t value);
void qd_plot_cicn(uint32_t cicnh, Rect dst);
uint32_t qd_get_cicn(int16_t id);
void qd_draw_picture(uint32_t pich, Rect dst);
uint32_t qd_get_pixpat(int16_t id);

/* ---- offscreen GWorld helpers (shared by 68k QDExtensions and PowerPC native imports) --- */
/* GWorldFlags constants (Inside Macintosh: Imaging With QuickDraw, Offscreen Graphics Worlds) */
enum {
    GW_PIXPURGE = 1u << 0,
    GW_NONEWDEVICE = 1u << 1,
    GW_USETEMPMEM = 1u << 2,
    GW_KEEPLOCAL = 1u << 3,
    GW_PURGEABLE = 1u << 6,
    GW_LOCKED = 1u << 7,
    GW_MAP_PIX = 1u << 16,
    GW_NEW_DEPTH = 1u << 17,
    GW_ALIGN_PIX = 1u << 18,
    GW_NEW_ROWBYTES = 1u << 19,
    GW_REALLOC_PIX = 1u << 20,
    GW_CLIP_PIX = 1u << 28,
    GW_STRETCH_PIX = 1u << 29,
    GW_DITHER_PIX = 1u << 30,
    GW_FLAG_ERR = 1u << 31
};
int16_t qd_new_gworld(uint32_t out, int depth, uint32_t bounds, uint32_t ctab, uint32_t gdev, uint32_t flags);
uint32_t qd_make_device_ctab(int depth);
uint32_t qd_update_gworld(uint32_t out, int depth, uint32_t bounds, uint32_t ctab, uint32_t gdev, uint32_t flags);
void qd_dispose_gworld(uint32_t port);
uint32_t qd_current_gdevice(void);
void qd_set_gdevice(uint32_t gdh);
int qd_lock_pixels(uint32_t pm);
void qd_unlock_pixels(uint32_t pm);
uint32_t qd_get_pixels_state(uint32_t pm);
void qd_set_pixels_state(uint32_t pm, uint32_t state);
uint32_t qd_get_pix_base_addr(uint32_t pm);
int qd_pixmap_32bit(uint32_t pm);
uint32_t qd_gworld_device(uint32_t port);
uint32_t qd_gworld_pixmap(uint32_t port);
int16_t qd_new_screen_buffer(uint32_t rectp, int purgeable, uint32_t gdh_out, uint32_t pm_out);
void qd_dispose_screen_buffer(uint32_t pm);

/* ---- text ---------------------------------------------------------------------------- */
typedef struct {
    int ascent, descent, leading, widMax;
    int16_t width[256];
    int16_t xoff[256];
    int16_t gw[256];
    int height;          /* fRectHeight (ascent+descent) */
    uint8_t *bits[256];  /* gw x height, one byte per pixel */
} Strike;

const Strike *font_strike(int family, int size, int face);
/* Mac Roman byte <-> Unicode code point (used by host clipboard and text input). */
uint32_t mac_roman_unicode(int byte);
int mac_roman_from_unicode(uint32_t cp);
int text_width(int family, int size, int face, const uint8_t *s, int n);
void text_wrap_line(int family, int size, int face, const uint8_t *s, int start, int n, int width,
                    int *end, int *next);
int ctx_draw_text(DrawCtx *c, int h, int v, const uint8_t *s, int n, int family, int size, int face,
                  int mode);
void font_info(int family, int size, int face, int *ascent, int *descent, int *widMax, int *leading);
int font_family_from_name(const char *name);

/* port text drawing at pen location; advances pen */
void port_draw_text(uint32_t port, const uint8_t *s, int n);
int port_text_width(uint32_t port, const uint8_t *s, int n);
int text_visible_length(uint32_t text, int n);
void text_draw_justified(uint32_t text, int n, int slop);
enum { TEXT_BREAK_WORD, TEXT_BREAK_CHAR, TEXT_BREAK_OVERFLOW };
int text_line_break(uint32_t text, int from, int to, int line_start, int *width, int *end);
