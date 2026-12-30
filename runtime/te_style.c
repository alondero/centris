#include <limits.h>
#include "te_style.h"

enum { N_RUNS = 0, N_STYLES = 2, STYLE_TABLE = 4, LINE_TABLE = 8, NULL_STYLE = 16, RUNS = 20, RUN_SIZE = 4 };
enum { ST_COUNT = 0, ST_HEIGHT = 2, ST_ASCENT = 4, ST_STYLE = 6, ST_SIZE = 18 };
enum { NULL_SCRAP = 4, NULL_STYLE_SIZE = 8 };
enum { SCRAP_RUNS = 2, SCRAP_START = 0, SCRAP_HEIGHT = 4, SCRAP_ASCENT = 6, SCRAP_STYLE = 8, SCRAP_RUN_SIZE = 20 };
enum { LINE_SIZE = 4, MAX_RUNS = 8000, NO_STYLE = 0xFFFF };

TextStyle text_style_read(uint32_t address) {
    TextStyle s = {(int16_t)RD16(address), (int)RD8(address + 2), (int16_t)RD16(address + 4), {0}};
    for (uint32_t i = 0; i < 3; i++) s.colour[i] = (uint16_t)RD16(address + 6 + 2 * i);
    return s;
}

void text_style_write(uint32_t address, TextStyle s) {
    WR16(address, (uint16_t)s.font);
    WR8(address + 2, (uint32_t)s.face);
    WR8(address + 3, 0);
    WR16(address + 4, (uint16_t)s.size);
    for (uint32_t i = 0; i < 3; i++) WR16(address + 6 + 2 * i, s.colour[i]);
}

uint32_t style_rgb(TextStyle s) {
    return (uint32_t)(s.colour[0] >> 8) << 16 | (uint32_t)(s.colour[1] >> 8) << 8 | (uint32_t)(s.colour[2] >> 8);
}

static bool same_colour(TextStyle a, TextStyle b) { return !memcmp(a.colour, b.colour, sizeof a.colour); }

static bool same_style(TextStyle a, TextStyle b) {
    return a.font == b.font && a.face == b.face && a.size == b.size && same_colour(a, b);
}

LineMetrics style_metrics(TextStyle s) {
    int ascent, descent, widest, leading;
    font_info(s.font, s.size, s.face, &ascent, &descent, &widest, &leading);
    return (LineMetrics){ascent + descent + leading, ascent};
}

void style_apply(TextStyle *style, int mode, TextStyle change) {
    if (mode & doFont) style->font = change.font;
    if (mode & doFace) style->face = change.face;
    if (mode & doSize) style->size = change.size;
    if (mode & doColor) memcpy(style->colour, change.colour, sizeof style->colour);
    if (mode & addSize) {
        int size = (style->size ? style->size : font_actual_size(style->font, 0)) + change.size;
        style->size = size > 0 ? size : 1;
    }
}

static uint32_t run_address(uint32_t styles, int i) { return deref(styles) + RUNS + RUN_SIZE * (uint32_t)i; }

static StyleRuns runs_with_room(int count) {
    return (StyleRuns){(StyleRun *)calloc((size_t)count + 1, sizeof(StyleRun)), 0};
}

static void add_run(StyleRuns *runs, int start, TextStyle style) { runs->run[runs->count++] = (StyleRun){start, style}; }

static TextStyle style_of_run(uint32_t styles, int i) {
    uint32_t table = deref(RD32(deref(styles) + STYLE_TABLE));
    return text_style_read(table + ST_SIZE * RD16(run_address(styles, i) + 2) + ST_STYLE);
}

StyleRuns styles_read(uint32_t styles) {
    int count = (int)RD16(deref(styles) + N_RUNS);
    StyleRuns runs = runs_with_room(count);
    for (int i = 0; i < count; i++) add_run(&runs, (int)RD16(run_address(styles, i)), style_of_run(styles, i));
    return runs;
}

static StyleRuns joined(const StyleRuns *runs, int length) {
    StyleRuns out = runs_with_room(runs->count);
    for (int i = 0; i < runs->count; i++) {
        int start = runs->run[i].start, end = i + 1 < runs->count ? runs->run[i + 1].start : length;
        if ((start >= end || start >= length) && !(length == 0 && !out.count)) continue;
        if (out.count && same_style(out.run[out.count - 1].style, runs->run[i].style)) continue;
        if (out.count < MAX_RUNS) add_run(&out, out.count ? start : 0, runs->run[i].style);
    }
    if (!out.count && runs->count) add_run(&out, 0, runs->run[0].style);
    return out;
}

void styles_write(uint32_t styles, const StyleRuns *wanted, int length) {
    StyleRuns runs = joined(wanted, length);
    TextStyle *distinct = (TextStyle *)calloc((size_t)runs.count + 1, sizeof *distinct);
    int *uses = (int *)calloc((size_t)runs.count + 1, sizeof *uses), n = 0;
    mm_set_handle_size(styles, RUNS + RUN_SIZE * ((uint32_t)runs.count + 1));
    for (int i = 0; i < runs.count; i++) {
        int style = 0;
        while (style < n && !same_style(distinct[style], runs.run[i].style)) style++;
        if (style == n) distinct[n++] = runs.run[i].style;
        uses[style]++;
        WR16(run_address(styles, i), (uint16_t)runs.run[i].start);
        WR16(run_address(styles, i) + 2, (uint16_t)style);
    }
    WR16(run_address(styles, runs.count), (uint16_t)(length + 1));
    WR16(run_address(styles, runs.count) + 2, NO_STYLE);
    WR16(deref(styles) + N_RUNS, (uint16_t)runs.count);
    WR16(deref(styles) + N_STYLES, (uint16_t)n);
    uint32_t table = RD32(deref(styles) + STYLE_TABLE);
    mm_set_handle_size(table, ST_SIZE * (uint32_t)n);
    for (int i = 0; i < n; i++) {
        uint32_t element = deref(table) + ST_SIZE * (uint32_t)i;
        LineMetrics metrics = style_metrics(distinct[i]);
        WR16(element + ST_COUNT, (uint16_t)uses[i]);
        WR16(element + ST_HEIGHT, (uint16_t)metrics.height);
        WR16(element + ST_ASCENT, (uint16_t)metrics.ascent);
        text_style_write(element + ST_STYLE, distinct[i]);
    }
    free(uses);
    free(distinct);
    free(runs.run);
}

uint32_t styles_new(TextStyle first) {
    uint32_t styles = mm_new_handle(RUNS), table = mm_new_handle(0), lines = mm_new_handle(0);
    uint32_t null_style = mm_new_handle(NULL_STYLE_SIZE);
    memset(mem + deref(styles), 0, RUNS);
    memset(mem + deref(null_style), 0, NULL_STYLE_SIZE);
    WR32(deref(styles) + STYLE_TABLE, table);
    WR32(deref(styles) + LINE_TABLE, lines);
    WR32(deref(styles) + NULL_STYLE, null_style);
    StyleRun run = {0, first};
    styles_write(styles, &(StyleRuns){&run, 1}, 0);
    return styles;
}

static uint32_t null_scrap(uint32_t styles) {
    uint32_t null_style = RD32(deref(styles) + NULL_STYLE);
    return null_style ? RD32(deref(null_style) + NULL_SCRAP) : 0;
}

void styles_dispose(uint32_t styles) {
    if (null_scrap(styles)) mm_dispose_handle(null_scrap(styles));
    static const uint32_t owned[] = {NULL_STYLE, LINE_TABLE, STYLE_TABLE};
    for (int i = 0; i < 3; i++)
        if (RD32(deref(styles) + owned[i])) mm_dispose_handle(RD32(deref(styles) + owned[i]));
    mm_dispose_handle(styles);
}

void styles_fit(uint32_t styles, int length) {
    int count = (int)RD16(deref(styles) + N_RUNS);
    if ((int)RD16(run_address(styles, count)) == length + 1) return;
    StyleRuns runs = styles_read(styles);
    styles_write(styles, &runs, length);
    free(runs.run);
}

TextStyle style_at(uint32_t styles, int position, int *run_end) {
    int count = (int)RD16(deref(styles) + N_RUNS), i = 0;
    while (i + 1 < count && (int)RD16(run_address(styles, i + 1)) <= position) i++;
    if (run_end) *run_end = i + 1 < count ? (int)RD16(run_address(styles, i + 1)) : INT_MAX;
    return style_of_run(styles, i);
}

static void add_part(StyleRuns *out, const StyleRuns *from, int start, int end, int shift) {
    for (int i = 0; i < from->count && start < end; i++) {
        int run_start = from->run[i].start, run_end = i + 1 < from->count ? from->run[i + 1].start : INT_MAX;
        if (run_end <= start || run_start >= end) continue;
        add_run(out, (run_start > start ? run_start : start) + shift, from->run[i].style);
    }
}

void styles_replace(uint32_t styles, int from, int to, int inserted, const StyleRuns *with, int length) {
    TextStyle typed = insertion_style(styles, from, to);
    StyleRun plain = {0, typed};
    StyleRuns one = {&plain, 1}, old = styles_read(styles);
    if (!with || !with->count) with = &one;
    StyleRuns out = runs_with_room(2 * old.count + with->count + 1);
    add_part(&out, &old, 0, from, 0);
    add_part(&out, with, 0, inserted, from);
    add_part(&out, &old, to, length - inserted + (to - from), inserted - (to - from));
    if (!out.count) add_run(&out, 0, typed);
    styles_write(styles, &out, length);
    free(out.run);
    free(old.run);
}

typedef struct { int mode, face_to_remove; TextStyle old, style; bool only_matching; } StyleChange;

static bool matches(TextStyle a, TextStyle b, int mode) {
    return !((mode & doFont && a.font != b.font) || (mode & doFace && a.face != b.face) || (mode & doSize && a.size != b.size) ||
             (mode & doColor && !same_colour(a, b)));
}

static void change_range(uint32_t styles, int from, int to, int length, const StyleChange *change) {
    StyleRuns old = styles_read(styles), out = runs_with_room(old.count + 2), within = runs_with_room(old.count + 2);
    add_part(&within, &old, from, to, 0);
    for (int i = 0; i < within.count; i++) {
        TextStyle *style = &within.run[i].style;
        if (change->only_matching && !matches(*style, change->old, change->mode)) continue;
        TextStyle wanted = change->style;
        if (change->mode & doToggle) wanted.face = (style->face | wanted.face) & ~change->face_to_remove;
        style_apply(style, change->mode, wanted);
    }
    add_part(&out, &old, 0, from, 0);
    for (int i = 0; i < within.count; i++) add_run(&out, within.run[i].start, within.run[i].style);
    add_part(&out, &old, to, length, 0);
    styles_write(styles, &out, length);
    free(within.run);
    free(out.run);
    free(old.run);
}

void styles_change(uint32_t styles, int from, int to, int length, int mode, TextStyle style) {
    TextStyle common;
    styles_shared(styles, from, to, doFace, &common);
    int already = (common.face & style.face) == style.face;
    StyleChange change = {.mode = mode, .style = style, .face_to_remove = already ? style.face : 0};
    if (from < to) {
        change_range(styles, from, to, length, &change);
        return;
    }
    TextStyle typed = common;
    if (mode & doToggle) style.face = (typed.face | style.face) & ~change.face_to_remove;
    style_apply(&typed, mode, style);
    set_insertion_style(styles, &typed);
}

void styles_swap(uint32_t styles, int from, int to, int length, int mode, TextStyle old, TextStyle style) {
    StyleChange change = {.mode = mode, .old = old, .style = style, .only_matching = true};
    if (from < to) change_range(styles, from, to, length, &change);
}

int styles_shared(uint32_t styles, int from, int to, int mode, TextStyle *common) {
    int end;
    *common = from < to ? style_at(styles, from, &end) : insertion_style(styles, from, to);
    if (from >= to) return mode;
    while (end < to) {
        TextStyle next = style_at(styles, end, &end);
        if (next.font != common->font) mode &= ~doFont;
        if (next.size != common->size) mode &= ~doSize;
        if (!same_colour(next, *common)) mode &= ~doColor;
        if (next.face != common->face) {
            common->face &= next.face;
            if (!common->face) mode &= ~doFace;
        }
    }
    return mode;
}

int styles_count(uint32_t styles, int from, int to) {
    int end, count = 1;
    style_at(styles, from, &end);
    for (; end < to; count++) style_at(styles, end, &end);
    return count;
}

uint32_t style_scrap_new(uint32_t styles, int from, int to) {
    int count = from < to ? styles_count(styles, from, to) : 1, position = from;
    uint32_t scrap = mm_new_handle(SCRAP_RUNS + SCRAP_RUN_SIZE * (uint32_t)count);
    WR16(deref(scrap), (uint16_t)count);
    for (int i = 0; i < count; i++) {
        int end = to;
        TextStyle style = from < to ? style_at(styles, position, &end) : insertion_style(styles, from, to);
        LineMetrics metrics = style_metrics(style);
        uint32_t element = deref(scrap) + SCRAP_RUNS + SCRAP_RUN_SIZE * (uint32_t)i;
        WR32(element + SCRAP_START, (uint32_t)(position - from));
        WR16(element + SCRAP_HEIGHT, (uint16_t)metrics.height);
        WR16(element + SCRAP_ASCENT, (uint16_t)metrics.ascent);
        text_style_write(element + SCRAP_STYLE, style);
        position = end;
    }
    return scrap;
}

StyleRuns style_scrap_read(uint32_t scrap) {
    uint32_t size = scrap && deref(scrap) ? mm_handle_size(scrap) : 0;
    int count = size >= SCRAP_RUNS ? (int)RD16(deref(scrap)) : 0, held = size ? (int)((size - SCRAP_RUNS) / SCRAP_RUN_SIZE) : 0;
    if (count > held) count = held;
    StyleRuns runs = runs_with_room(count);
    for (int i = 0; i < count; i++) {
        uint32_t element = deref(scrap) + SCRAP_RUNS + SCRAP_RUN_SIZE * (uint32_t)i;
        add_run(&runs, i ? (int)RD32(element + SCRAP_START) : 0, text_style_read(element + SCRAP_STYLE));
    }
    return runs;
}

TextStyle insertion_style(uint32_t styles, int from, int to) {
    if (from < to) return style_at(styles, from, NULL);
    uint32_t scrap = null_scrap(styles);
    if (scrap && RD16(deref(scrap))) return text_style_read(deref(scrap) + SCRAP_RUNS + SCRAP_STYLE);
    return style_at(styles, from > 0 ? from - 1 : 0, NULL);
}

void set_insertion_style(uint32_t styles, const TextStyle *style) {
    uint32_t null_style = RD32(deref(styles) + NULL_STYLE);
    if (!null_style) return;
    if (!null_scrap(styles)) {
        if (!style) return;
        uint32_t made = mm_new_handle(SCRAP_RUNS + SCRAP_RUN_SIZE);
        memset(mem + deref(made), 0, SCRAP_RUNS + SCRAP_RUN_SIZE);
        WR32(deref(null_style) + NULL_SCRAP, made);
    }
    uint32_t scrap = deref(null_scrap(styles));
    WR16(scrap, style ? 1 : 0);
    if (!style) return;
    LineMetrics metrics = style_metrics(*style);
    WR16(scrap + SCRAP_RUNS + SCRAP_HEIGHT, (uint16_t)metrics.height);
    WR16(scrap + SCRAP_RUNS + SCRAP_ASCENT, (uint16_t)metrics.ascent);
    text_style_write(scrap + SCRAP_RUNS + SCRAP_STYLE, *style);
}

enum { FIXED_HEIGHT = 0x8000 };

void line_metrics_resize(uint32_t styles, int lines) {
    mm_set_handle_size(RD32(deref(styles) + LINE_TABLE), LINE_SIZE * ((uint32_t)lines + 1));
}

void line_metrics_set(uint32_t styles, int line, LineMetrics metrics) {
    uint32_t element = deref(RD32(deref(styles) + LINE_TABLE)) + LINE_SIZE * (uint32_t)line;
    WR16(element, (uint16_t)metrics.height);
    WR16(element + 2, (uint16_t)metrics.ascent);
}

LineMetrics line_metrics(uint32_t styles, int line) {
    uint32_t table = RD32(deref(styles) + LINE_TABLE), last = mm_handle_size(table) / LINE_SIZE;
    if (!last) return (LineMetrics){0, 0};
    uint32_t element = deref(table) + LINE_SIZE * ((uint32_t)line < last ? (uint32_t)line : last - 1);
    return (LineMetrics){(int)(RD16(element) & ~(uint32_t)FIXED_HEIGHT), (int16_t)RD16(element + 2)};
}

static uint32_t line_element(uint32_t styles, int line) {
    uint32_t table = RD32(deref(styles) + LINE_TABLE);
    return LINE_SIZE * ((uint32_t)line + 1) <= mm_handle_size(table) ? deref(table) + LINE_SIZE * (uint32_t)line : 0;
}

bool line_is_fixed(uint32_t styles, int line) {
    uint32_t element = line_element(styles, line);
    return element && RD16(element) & FIXED_HEIGHT;
}

void line_fix(uint32_t styles, int line, int height) { WR16(line_element(styles, line), (uint16_t)(height | FIXED_HEIGHT)); }

void line_metrics_forget(uint32_t styles) { mm_set_handle_size(RD32(deref(styles) + LINE_TABLE), 0); }
