#pragma once
#include "qd.h"

enum { DAMAGE_BANDS = 8 };

typedef struct {
    uint8_t *shown;
    size_t capacity;
    int width, height, depth, row_bytes;
    uint32_t colours[256];
} Damage;

int damage_take(Damage *d, const uint8_t *pixels, int row_bytes, int width, int height, int depth, uint32_t ctab,
                Rect bands[DAMAGE_BANDS]);
void damage_forget(Damage *d);
void damage_free(Damage *d);
void damage_decode(const uint8_t *pixels, int row_bytes, int depth, uint32_t ctab, Rect band, uint32_t *out);
