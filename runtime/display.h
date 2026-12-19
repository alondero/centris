/* Display model: variable modes (geometry and depth), double-buffered pages and vblank flips.
 *
 * The initial mode has the host's native screen geometry (the work area in a desktop run, 640x480
 * headless, rt_game.screen_w x screen_h when fixed, or --screen WxH) at rt_game.screen_depth.
 * The mode list adds standard Macintosh
 * resolutions that fit within it, at every QuickDraw depth (1, 2, 4, 8, 16 and 32 bits).
 *
 * Games and hooks can enumerate modes with display_mode_count()/display_mode_info(), switch with
 * display_set_mode() (or display_set_mode_index()), and use Double-buffer presentation with
 * display_set_double_buffer() and display_flip()/display_flip_now(). A queued flip swaps the
 * pages on the next 60 Hz tick when vblank locking is enabled (the default). */
#pragma once
#include "runtime.h"

typedef struct {
    int width, height, depth;
    short id;          /* mode identifier returned by HasDepth (>= 0x100) */
} DisplayMode;

#define DISPLAY_MODE_ID_BASE 0x100
#define DISPLAY_MAX_MODES 128

static inline int display_pixmap_row_bytes(int width, int depth) {
    return ((width * depth + 31) / 32) * 4;
}

int display_initialized(void);
int display_mode_count(void);
int display_mode_info(int index, DisplayMode *out);
int display_current_mode_index(void);
short display_current_mode_id(void);
short display_mode_id_for(int width, int height, int depth);
int display_mode_index_for(int width, int height, int depth);
int display_mode_supported(int width, int height, int depth);
int display_set_mode(int width, int height, int depth);
int display_set_mode_index(int index);
int display_set_mode_id(short mode_id);

int display_width(void);
int display_height(void);
int display_depth(void);
int display_row_bytes(void);
Rect display_bounds(void);
uint32_t display_draw_page(void);
uint32_t display_front_page(void);
uint32_t display_front_raw(int x, int y);
uint32_t display_draw_raw(int x, int y);

int display_double_buffered(void);
int display_set_double_buffer(int enable);
int display_vblank_locked(void);
void display_set_vblank_locked(int locked);
int display_flip(void);
int display_flip_now(void);
int display_flip_pending(void);
uint32_t display_flip_count(void);
uint32_t display_vblank_count(void);
void display_tick(uint32_t ticks);

/* Internal: called by qd_init_screen() and on mode/page changes. */
int display_init(int native_w, int native_h, int initial_depth, uint32_t *err);
