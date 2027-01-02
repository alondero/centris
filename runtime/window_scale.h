#pragma once
#include "settings.h"

enum { LEAST_MENU_SCALE = 2, MOST_MENU_SCALE = 5, COMFORTABLE_W = 800, COMFORTABLE_H = 500, WINDOW_TRIM = 60 };

static const char *const window_sizes[] = {"Automatic", "1x", "2x", "3x", "4x", "5x"};
static const char *const frame_caps[] = {"Match the display", "30 per second", "60 per second", "120 per second"};
static const int frame_cap_rates[] = {0, 30, 60, 120};

static inline int scale_to_fit(int room_w, int room_h, bool fixed, int w, int h) {
    int least_w = fixed ? w : COMFORTABLE_W, least_h = fixed ? h + MBAR_H : COMFORTABLE_H;
    int across = room_w / least_w, down = (room_h - WINDOW_TRIM) / least_h, fit = across < down ? across : down;
    return fit < 1 ? 1 : fit > MOST_MENU_SCALE ? MOST_MENU_SCALE : fit;
}

static inline void register_window_scale(int fallback, void (*changed)(int)) {
    settings_register(&(Setting){.key = "video.window_scale", .kind = SETTING_CHOICE, .label = "Window size",
                                 .hint = "Screen pixels for each original pixel", .fallback = fallback,
                                 .most = MOST_MENU_SCALE, .choices = window_sizes, .changed = changed});
}

static inline void register_frame_cap(void) {
    settings_register(&(Setting){.key = "video.frame_cap", .kind = SETTING_CHOICE, .label = "Frame rate",
                                 .hint = "The most frames to show", .most = 3, .choices = frame_caps});
}
