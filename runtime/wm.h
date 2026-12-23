/* Window Manager internals shared with Event/Menu/Dialog/Control managers. */
#pragma once
#include "qd.h"

#define W_KIND 108
#define W_VISIBLE 110
#define W_HILITED 111
#define W_GOAWAY 112
#define W_SPARE 113
#define W_STRUC 114
#define W_CONT 118
#define W_UPDATE 122
#define W_DEFPROC 126
#define W_DATA 130
#define W_TITLE 134
#define W_TITLEW 138
#define W_CTLLIST 140
#define W_NEXT 144
#define W_PIC 148
#define W_REFCON 152
#define W_SIZE 156

enum { inDesk = 0, inMenuBar = 1, inSysWindow = 2, inContent = 3, inDrag = 4, inGrow = 5,
       inGoAway = 6, inZoomIn = 7, inZoomOut = 8 };

uint32_t wm_front(void);
uint32_t wm_main_window(void); /* the window carrying the menu bar */
int wm_is_window(uint32_t w);
void wm_move_window_to(uint32_t w, int h, int v);
/* A port's portBits.bounds origin already includes the window's screen position. */
static inline Point wm_to_local(uint32_t port, Point g) {
    Point o = port_origin(port);
    return (Point){(int16_t)(g.v + o.v), (int16_t)(g.h + o.h)};
}
static inline Point wm_to_global(uint32_t port, Point l) {
    Point o = port_origin(port);
    return (Point){(int16_t)(l.v - o.v), (int16_t)(l.h - o.h)};
}
uint32_t wm_new_window(uint32_t storage, Rect bounds, const char *title, int visible, int procID,
                       uint32_t behind, int goAway, uint32_t refCon, int color);
void wm_dispose(uint32_t w, int free_storage);
void wm_show(uint32_t w, int show);
void wm_select(uint32_t w);
void wm_invalidate_global(uint32_t w, const HRgn *global);
int wm_find(Point pt, uint32_t *win);
int wm_next_update(uint32_t *win);
int wm_next_activate(uint32_t *win, int *activate);
Rect wm_content_global(uint32_t w);
void wm_redraw_all(void);
void wm_draw_menu_bar(void);
int wm_proc_id(uint32_t w);
void wm_track_pump(void);

/* Display, page-flip and palette changes refresh window buffers, ports and native windows. */
void wm_display_mode_changed(void);
void wm_display_page_changed(void);
void wm_palette_changed(void);
int wm_is_fullscreen(uint32_t w);

/* Every mouse-down handed to the game is noted, so FindWindow can tell which native window it
 * came from and what a native close, resize or menu choice stands for. */
void wm_note_mouse_down(const HostEvent *e);
uint32_t wm_take_menu_choice(Point where);

/* A screen-sized overlay drawn above every window (open pop-up menus). The surface is read
 * directly by screenshots and composited by the native window presenters. */
void wm_overlay_show(const Surface *s);
void wm_overlay_hide(void);
int wm_overlay_active(void);
int wm_overlay_pixel(int h, int v, uint32_t *rgb);
void wm_overlay_dirty(void);

/* controls (control.c) */
void ctl_draw_all(uint32_t w);
void ctl_dispose_all(uint32_t w);

/* dialogs */
int dialog_is(uint32_t w);
void dialog_draw(uint32_t w);
int dialog_draw_te(uint32_t te);    /* redraw the edit item a dialog's textH is on; 0 for any other record */
uint32_t te_new_shared(uint32_t port, Rect box, uint32_t text);
void te_share(uint32_t h, Rect box, uint32_t text);
void te_set_selection(uint32_t h, int start, int end);
void te_selection(uint32_t h, int *start, int *end);

/* events (event.c) */
int ev_get(uint16_t mask, uint32_t ev, int remove);
int ev_wait(uint16_t mask, uint32_t ev, uint32_t sleep_ticks);
/* Menu tracking consumes the press/release or Escape that belongs to an open pop-up menu. */
int ev_popup_take_mouse_up(void);
int ev_popup_take_mouse_down(void);
int ev_popup_take_escape(void);

/* text layout shared by dialogs and TextEdit (te.c) */
void text_box(DrawCtx *c, Rect r, const uint8_t *s, int n, int font, int size, int face);

/* popup menus (menu.c) */
uint32_t menu_load(int16_t id);
int menu_popup_select(uint32_t m, Rect control, int cur);
/* PopUpMenuSelect: show menu m with item (1-based; 0 means the first) at global top-left,
 * track the mouse and return the chosen item, or 0 when cancelled. */
int menu_popup_select_at(uint32_t m, int top, int left, int item);

/* controls used by dialogs (control.c) */
int ctl_track(uint32_t c, Point pt);
void ctl_redraw(uint32_t c, int part);
int ctl_test(uint32_t c, Point pt);
uint32_t ctl_new(uint32_t w, Rect r, const char *title, int vis, int value, int min, int max, int proc,
                 uint32_t refcon);
void ctl_set_rect(uint32_t c, Rect r);

/* desk accessory windows (drvr.c) */
int drvr_window_event(uint32_t w, uint32_t ev);
int wm_find_part(Point pt, uint32_t *win);
void wm_drag(uint32_t w, Point start);
int wm_track_goaway(uint32_t w);

/* pixels as 0xRRGGBB: a window's content at local (h, v) from its top-left, and the screen as
 * it would be seen at global (h, v) */
uint32_t wm_content_pixel(uint32_t w, int h, int v);
uint32_t wm_screen_pixel(int h, int v);

/* A program that writes to the screen itself: between open and close the display draw page holds the
 * whole screen, and what the program changes in it goes to the windows it is in. */
void wm_screen_open(void);
void wm_screen_close(void);
void wm_screen_sync(void);      /* pass on what has changed so far, if the screen is open */

/* test hook: one line per Mac window, including the virtual background window */
void wm_debug_dump(FILE *f);
void menu_debug_dump(FILE *f);

/* An untitled plainDBox (proc 2) with no close box is a borderless overlay panel, not a dialog. */
static inline int wm_borderless_panel(int proc, int go_away, const char *title) {
    return proc == 2 && !go_away && (!title || !title[0]);
}

/* Policies a game may change from its init hook. */
extern int (*wm_main_rank_hook)(uint32_t w);   /* which window gets the menu bar */
extern int (*wm_fullscreen_hook)(uint32_t w);  /* borderless full-screen presentation; <0 = default */
extern int wm_all_dialogs_modal;               /* 1: every dialog blocks the other windows */
