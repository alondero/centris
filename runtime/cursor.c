#include <math.h>
#include "cursor.h"
#include "qd.h"
#include "settings.h"

enum {
    SIDE = 16,
    CURS_SIZE = 68, CURS_MASK = 32, CURS_HOT = 64,
    CRSR_MAP = 2, CRSR_DATA = 6, CRSR_ONE_BIT = 20, CRSR_SIZE = 96,
    COLOUR_CRSR = 0x8001,
    PIXMAP_ROW_BYTES = 4, PIXMAP_DEPTH = 32, PIXMAP_TABLE = 42, PIXMAP_SIZE = 50,
    TABLE_COUNT = 6, TABLE_ENTRIES = 8, TABLE_ENTRY_SIZE = 8,
    LARGEST_SIDE = 256,
};

typedef struct {
    int w, h;
    double hot_x, hot_y;
    uint32_t argb[SIDE * SIDE];
} OriginalCursor;

static Pointer current;
static uint32_t *image;
static uint32_t shown_key;
static double shown_scale;
static int shown_art;

static uint32_t crc_of_guest(uint32_t at, int size) {
    uint32_t crc = 0xFFFFFFFFu;
    for (int i = 0; i < size; i++) {
        crc ^= RD8(at + i);
        for (int bit = 0; bit < 8; bit++) crc = crc & 1 ? crc >> 1 ^ 0xEDB88320u : crc >> 1;
    }
    return ~crc;
}

static void draw_one_bit(OriginalCursor *o, uint32_t cursor) {
    for (int y = 0; y < SIDE; y++) {
        unsigned data = RD16(cursor + 2 * y), mask = RD16(cursor + CURS_MASK + 2 * y);
        for (int x = 0; x < SIDE; x++) {
            unsigned bit = 0x8000u >> x;
            o->argb[y * SIDE + x] = data & bit ? 0xFF000000u : mask & bit ? 0xFFFFFFFFu : 0;
        }
    }
}

static int colour_in_table(uint32_t table, uint32_t size, int value, uint32_t *rgb) {
    int last = (int16_t)RD16(table + TABLE_COUNT), room = (int)((size - TABLE_ENTRIES) / TABLE_ENTRY_SIZE);
    for (int i = 0; i <= last && i < room; i++) {
        uint32_t entry = table + TABLE_ENTRIES + TABLE_ENTRY_SIZE * i;
        if (RD16(entry) != value) continue;
        *rgb = rgb_from_mac(entry + 2);
        return 1;
    }
    return 0;
}

static void draw_colours(OriginalCursor *o, uint32_t cursor, uint32_t size) {
    uint32_t map_at = RD32(cursor + CRSR_MAP), data_at = RD32(cursor + CRSR_DATA);
    if (RD16(cursor) != COLOUR_CRSR || map_at > size - PIXMAP_SIZE || data_at >= size) return;
    uint32_t map = cursor + map_at, table_at = RD32(map + PIXMAP_TABLE);
    int row_bytes = RD16(map + PIXMAP_ROW_BYTES) & 0x3FFF, depth = RD16(map + PIXMAP_DEPTH);
    if ((depth != 1 && depth != 2 && depth != 4 && depth != 8) || row_bytes * 8 < SIDE * depth) return;
    if ((uint32_t)row_bytes * SIDE > size - data_at || table_at > size - TABLE_ENTRIES) return;
    for (int y = 0; y < SIDE; y++)
        for (int x = 0; x < SIDE; x++) {
            uint32_t *pixel = &o->argb[y * SIDE + x], rgb;
            int byte = RD8(cursor + data_at + y * row_bytes + x * depth / 8);
            int value = byte >> (8 - depth - x * depth % 8) & ((1 << depth) - 1);
            if (*pixel && colour_in_table(cursor + table_at, size - table_at, value, &rgb)) *pixel = 0xFF000000u | rgb;
        }
}

static const RtCursor *replacement(uint32_t key) {
    if (!rt_game.cursor_count || !setting_value("controls.cursor_art")) return NULL;
    for (int i = 0; i < rt_game.cursor_count; i++)
        if (rt_game.cursors[i].key == key) return &rt_game.cursors[i];
    return NULL;
}

static void resize_into(uint32_t *out, int w, int h, const uint8_t *rgba, int from_w, int from_h) {
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            double top = (double)y * from_h / h, bottom = (double)(y + 1) * from_h / h;
            double left = (double)x * from_w / w, right = (double)(x + 1) * from_w / w;
            double sum[4] = {0}, area = 0;
            for (int sy = (int)top; sy < bottom && sy < from_h; sy++)
                for (int sx = (int)left; sx < right && sx < from_w; sx++) {
                    double high = fmin(sy + 1, bottom) - fmax(sy, top), wide = fmin(sx + 1, right) - fmax(sx, left);
                    const uint8_t *p = rgba + 4 * (sy * from_w + sx);
                    double part = high * wide, alpha = part * p[3];
                    for (int k = 0; k < 3; k++) sum[k] += alpha * p[k];
                    sum[3] += alpha;
                    area += part;
                }
            uint32_t px = 0;
            if (sum[3] > 0) {
                px = (uint32_t)(sum[3] / area + 0.5) << 24;
                for (int k = 0; k < 3; k++) px |= (uint32_t)(sum[k] / sum[3] + 0.5) << (16 - 8 * k);
            }
            out[y * w + x] = px;
        }
}

static int ready_image(int w, int h) {
    free(image);
    image = (uint32_t *)calloc((size_t)w * (size_t)h, sizeof *image);
    current.argb = image;
    current.w = w;
    current.h = h;
    return image != NULL;
}

static int side_at(double side, double scale) {
    int pixels = (int)(side * scale + 0.5);
    return pixels < 1 ? 1 : pixels > LARGEST_SIDE ? LARGEST_SIDE : pixels;
}

static void use_replacement(const RtCursor *r, double scale) {
    int w = side_at(SIDE, scale), h = side_at((double)SIDE * r->height / r->width, scale);
    if (!ready_image(w, h)) return;
    resize_into(image, w, h, r->rgba, r->width, r->height);
    current.hot_x = (int)(r->hot_x * w / r->width);
    current.hot_y = (int)(r->hot_y * h / r->height);
}

static void use_original(const OriginalCursor *o, double scale) {
    int times = side_at(1, scale);
    if (times > LARGEST_SIDE / SIDE) times = LARGEST_SIDE / SIDE;
    if (!ready_image(SIDE * times, SIDE * times)) return;
    for (int y = 0; y < SIDE * times; y++)
        for (int x = 0; x < SIDE * times; x++) image[y * SIDE * times + x] = o->argb[y / times * SIDE + x / times];
    current.hot_x = (int)((o->hot_x + 0.5) * times);
    current.hot_y = (int)((o->hot_y + 0.5) * times);
}

static PointerShape native_shape(uint32_t cursor) {
    switch (qd_cursor_system_id(cursor)) {
    case SYSTEM_ARROW: return POINTER_ARROW;
    case SYSTEM_IBEAM: return POINTER_TEXT;
    case SYSTEM_CROSS: return POINTER_CROSS;
    case SYSTEM_WATCH: return POINTER_WAIT;
    default: return POINTER_IMAGE;
    }
}

static void become(PointerShape shape, uint32_t key, double scale) {
    current.shape = shape;
    current.serial++;
    shown_key = key;
    shown_scale = scale;
}

static void show_plain(PointerShape shape) {
    if (current.shape != shape || !current.serial) become(shape, 0, 0);
}

const Pointer *pointer_now(double pixels_per_mac_pixel) {
    uint32_t plain = qd_cursor_handle(), colour = qd_cursor_current();
    uint32_t plain_at = plain ? deref(plain) : 0, colour_at = colour ? deref(colour) : 0;
    uint32_t colour_size = colour_at ? mm_handle_size(colour) : 0;
    if (colour_size < CRSR_SIZE) colour_at = 0;
    uint32_t cursor = colour_at ? colour_at + CRSR_ONE_BIT : plain_at;
    if (qd_cursor_level() > 0 || qd_cursor_obscured()) {
        show_plain(POINTER_HIDDEN);
        return &current;
    }
    if (!cursor) {
        show_plain(POINTER_ARROW);
        return &current;
    }
    double scale = pixels_per_mac_pixel * setting_value("controls.cursor_size") / 100.0;
    uint32_t crc = crc_of_guest(cursor, CURS_SIZE), key = crc ^ (colour_at ? 1 : 0);
    int art = rt_game.cursor_count && setting_value("controls.cursor_art");
    if (current.shape != POINTER_HIDDEN && current.serial && key == shown_key && scale == shown_scale && art == shown_art)
        return &current;
    const RtCursor *r = replacement(crc);
    PointerShape shape = r ? POINTER_IMAGE : native_shape(cursor);
    become(shape, key, scale);
    shown_art = art;
    if (shape != POINTER_IMAGE) return &current;
    if (r) {
        use_replacement(r, scale);
        return &current;
    }
    Point hot = rd_pt(cursor + CURS_HOT);
    OriginalCursor o = {SIDE, SIDE, hot.h, hot.v, {0}};
    draw_one_bit(&o, cursor);
    if (colour_at) draw_colours(&o, colour_at, colour_size);
    use_original(&o, scale);
    return &current;
}

void pointer_register_settings(void) {
    if (rt_game.cursor_count)
        settings_register(&(Setting){.key = "controls.cursor_art", .page = SETTINGS_CONTROLS, .kind = SETTING_TOGGLE,
                                     .label = "High-resolution pointers",
                                     .hint = "Redrawn pointers in place of the original 16-pixel ones", .fallback = 1});
    settings_register(&(Setting){.key = "controls.cursor_size", .page = SETTINGS_CONTROLS, .kind = SETTING_SLIDER,
                                 .label = "Pointer size", .hint = "Relative to the rest of the picture", .fallback = 100,
                                 .least = 50, .most = 300, .step = 25, .unit = "%"});
}
