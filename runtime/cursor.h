#pragma once
#include <stdint.h>
#include <stdbool.h>

typedef enum { POINTER_HIDDEN, POINTER_ARROW, POINTER_TEXT, POINTER_CROSS, POINTER_WAIT, POINTER_IMAGE } PointerShape;

typedef struct {
    PointerShape shape;
    uint32_t serial;
    int w, h, hot_x, hot_y;
    const uint32_t *argb;
} Pointer;

const Pointer *pointer_now(double pixels_per_mac_pixel);
void pointer_register_settings(void);
