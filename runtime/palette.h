/* Palette Manager: Palette handles, the device colour table and indexed drawing.
 *
 * 'pltt' resources and NewPalette records are a 16-byte Palette header (entry count at offset 0)
 * followed by 16-byte ColorInfo entries (RGBColor at +0, usage at +6, tolerance at +8). */
#pragma once
#include "runtime.h"
#include "qd.h"

uint32_t palette_get_new(int16_t id);
uint32_t palette_new(int entries, uint32_t src_ctab, int usage, int tolerance);
void palette_dispose(uint32_t pal);

uint32_t palette_for_window(uint32_t win);
uint32_t palette_get(uint32_t win);
int palette_set(uint32_t win, uint32_t pal, int update);
int palette_activate(uint32_t win);
void palette_forget_window(uint32_t win);

void palette_animate_entry(uint32_t win, int dst_entry, uint32_t rgb_ptr);
void palette_animate_palette(uint32_t win, uint32_t src_ctab, int src_index, int dst_entry, int dst_len);
void palette_get_entry_color(uint32_t pal, int index, uint32_t rgb_ptr);
void palette_set_entry_color(uint32_t pal, int index, uint32_t rgb_ptr);
void palette_pm_color(uint32_t port, int index, int foreground);
void palette_reapply_active(void);
void palette_register(void);
