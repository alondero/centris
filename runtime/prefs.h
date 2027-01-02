#pragma once
#include <stdbool.h>
#include "ui_canvas.h"

typedef enum {
    PREFS_KEY_UP, PREFS_KEY_DOWN, PREFS_KEY_LEFT, PREFS_KEY_RIGHT, PREFS_KEY_NEXT_PAGE, PREFS_KEY_PREVIOUS_PAGE,
    PREFS_KEY_PRESS, PREFS_KEY_CLOSE,
} PrefsKey;

typedef enum { POINTER_MOVED, POINTER_PRESSED, POINTER_RELEASED } PrefsPointer;

enum { PREFS_WIDTH = 680, PREFS_HEIGHT = 482 };

void prefs_open(void);
bool prefs_is_open(void);
void prefs_close(void);
double prefs_scale_for(int width, int height);
void prefs_draw(Canvas *c, double scale);
bool prefs_pointer(PrefsPointer what, double x, double y);
bool prefs_key(PrefsKey key);
bool prefs_wheel(int rows);
