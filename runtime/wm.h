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

extern uint32_t wm_drawings;
uint32_t wm_front(void);
uint32_t wm_main_window(void);
int wm_is_window(uint32_t w);
void wm_move_window_to(uint32_t w, int h, int v);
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
Rect wm_position_from_resource(Rect content, int procID, const uint8_t *resource, uint32_t length, uint32_t title_offset);
void wm_redraw_all(void);
void wm_draw_menu_bar(void);
int wm_proc_id(uint32_t w);
void wm_track_pump(void);

void wm_display_mode_changed(void);
void wm_display_page_changed(void);
void wm_palette_changed(void);
int wm_is_fullscreen(uint32_t w);

void wm_note_mouse_down(const HostEvent *e);
uint32_t wm_take_menu_choice(Point where);

void wm_overlay_show(const Surface *s);
void wm_overlay_hide(void);
int wm_overlay_active(void);
int wm_overlay_pixel(int h, int v, uint32_t *rgb);
void wm_overlay_dirty(void);

void ctl_draw_all(uint32_t w);
void ctl_dispose_all(uint32_t w);

int dialog_is(uint32_t w);
int dialog_runs_modally(uint32_t w);
void dialog_draw(uint32_t w);
int dialog_draw_te(uint32_t te);
uint32_t te_new_shared(uint32_t port, Rect box, uint32_t text);
void te_share(uint32_t h, Rect box, uint32_t text);
void te_set_selection(uint32_t h, int start, int end);
void te_selection(uint32_t h, int *start, int *end);

int ev_get(uint16_t mask, uint32_t ev, int remove);
int ev_wait(uint16_t mask, uint32_t ev, uint32_t sleep_ticks);
int ev_popup_take_mouse_up(void);
int ev_popup_take_mouse_down(void);
int ev_popup_take_escape(void);


uint32_t menu_load(int16_t id);
int menu_popup_select(uint32_t m, Rect control, int cur);
/* PopUpMenuSelect: show menu m with item (1-based; 0 means the first) at global top-left,
 * track the mouse and return the chosen item, or 0 when cancelled. */
int menu_popup_select_at(uint32_t m, int top, int left, int item);

int ctl_track(uint32_t c, Point pt);
void ctl_redraw(uint32_t c, int part);
int ctl_test(uint32_t c, Point pt);
uint32_t ctl_new(uint32_t w, Rect r, const char *title, int vis, int value, int min, int max, int proc,
                 uint32_t refcon);
void ctl_set_rect(uint32_t c, Rect r);

int drvr_window_event(uint32_t w, uint32_t ev);
int wm_find_part(Point pt, uint32_t *win);
void wm_drag(uint32_t w, Point start);
int wm_track_goaway(uint32_t w);

uint32_t wm_content_pixel(uint32_t w, int h, int v);
uint32_t wm_screen_pixel(int h, int v);

void wm_screen_open(void);
void wm_screen_close(void);
void wm_screen_sync(void);

void wm_debug_dump(FILE *f);
void menu_debug_dump(FILE *f);

static inline int wm_modal_frame(int proc) { return proc == 1 || proc == 2 || proc == 3 || proc == 5; }

static inline int wm_borderless_panel(int proc, int go_away, const char *title) {
    return proc == 2 && !go_away && (!title || !title[0]);
}

extern int (*wm_main_rank_hook)(uint32_t w);
extern int (*wm_fullscreen_hook)(uint32_t w);
extern int wm_all_dialogs_modal;
void wm_modal_dialog_changed(void);
