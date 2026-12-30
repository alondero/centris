#pragma once
#include "wm.h"

typedef struct {
    int font, face, size;
    uint16_t colour[3];
} TextStyle;

typedef struct {
    int start;
    TextStyle style;
} StyleRun;

typedef struct {
    StyleRun *run;
    int count;
} StyleRuns;

typedef struct { int height, ascent; } LineMetrics;

enum { doFont = 1, doFace = 2, doSize = 4, doColor = 8, addSize = 16, doToggle = 32 };
enum { TEXT_STYLE_SIZE = 12 };

uint32_t styles_new(TextStyle first);
void styles_dispose(uint32_t styles);
StyleRuns styles_read(uint32_t styles);
void styles_write(uint32_t styles, const StyleRuns *runs, int length);
void styles_replace(uint32_t styles, int from, int to, int inserted, const StyleRuns *with, int length);
void styles_change(uint32_t styles, int from, int to, int length, int mode, TextStyle style);
void styles_swap(uint32_t styles, int from, int to, int length, int mode, TextStyle old, TextStyle style);
void styles_fit(uint32_t styles, int length);
int styles_shared(uint32_t styles, int from, int to, int mode, TextStyle *common);
int styles_count(uint32_t styles, int from, int to);
TextStyle style_at(uint32_t styles, int position, int *run_end);
TextStyle insertion_style(uint32_t styles, int from, int to);
void set_insertion_style(uint32_t styles, const TextStyle *style);
LineMetrics style_metrics(TextStyle style);

void line_metrics_resize(uint32_t styles, int lines);
void line_metrics_set(uint32_t styles, int line, LineMetrics metrics);
LineMetrics line_metrics(uint32_t styles, int line);
bool line_is_fixed(uint32_t styles, int line);
void line_fix(uint32_t styles, int line, int height);
void line_metrics_forget(uint32_t styles);

uint32_t style_scrap_new(uint32_t styles, int from, int to);
StyleRuns style_scrap_read(uint32_t scrap);
void style_apply(TextStyle *style, int mode, TextStyle change);
TextStyle text_style_read(uint32_t address);
void text_style_write(uint32_t address, TextStyle style);
uint32_t style_rgb(TextStyle style);
