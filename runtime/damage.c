#include "damage.h"

enum { BAND_GAP = 16 };

void damage_forget(Damage *d) { d->width = d->height = 0; }

void damage_free(Damage *d) {
    free(d->shown);
    memset(d, 0, sizeof *d);
}

static int colours_changed(Damage *d, int depth, uint32_t ctab) {
    if (depth > 8) return 0;
    int changed = 0;
    for (int i = 0; i < 1 << depth; i++) {
        uint32_t rgb = qd_raw_to_rgb(depth, ctab, (uint32_t)i);
        changed |= rgb != d->colours[i];
        d->colours[i] = rgb;
    }
    return changed;
}

static int pixels_per_unit(int depth) { return depth < 8 ? 8 / depth : 1; }
static int bytes_per_unit(int depth) { return depth < 8 ? 1 : depth / 8; }

static Rect changed_part_of_row(const uint8_t *now, const uint8_t *shown, int used, int y, int width, int depth) {
    int first = 0, last = used - 1;
    while (now[first] == shown[first]) first++;
    while (now[last] == shown[last]) last--;
    int per_unit = pixels_per_unit(depth), unit = bytes_per_unit(depth);
    int left = first / unit * per_unit, right = (last / unit + 1) * per_unit;
    return mkrect(y, left, y + 1, right > width ? width : right);
}

static void join(Rect *to, Rect r) {
    if (r.left < to->left) to->left = r.left;
    if (r.right > to->right) to->right = r.right;
    to->bottom = r.bottom;
}

int damage_take(Damage *d, const uint8_t *pixels, int row_bytes, int width, int height, int depth, uint32_t ctab,
                Rect bands[DAMAGE_BANDS]) {
    size_t size = (size_t)row_bytes * (size_t)height;
    if (!size || width <= 0) return 0;
    int all = colours_changed(d, depth, ctab);
    all |= d->width != width || d->height != height || d->depth != depth || d->row_bytes != row_bytes;
    if (size > d->capacity) {
        free(d->shown);
        d->shown = (uint8_t *)malloc(size);
        d->capacity = d->shown ? size : 0;
        all = 1;
        if (!d->shown) {
            damage_forget(d);
            bands[0] = mkrect(0, 0, height, width);
            return 1;
        }
    }
    if (all) {
        memcpy(d->shown, pixels, size);
        d->width = width;
        d->height = height;
        d->depth = depth;
        d->row_bytes = row_bytes;
        bands[0] = mkrect(0, 0, height, width);
        return 1;
    }
    int n = 0, used = (width * depth + 7) / 8;
    for (int y = 0; y < height; y++) {
        const uint8_t *now = pixels + (size_t)y * (size_t)row_bytes;
        uint8_t *shown = d->shown + (size_t)y * (size_t)row_bytes;
        if (!memcmp(now, shown, (size_t)used)) continue;
        Rect r = changed_part_of_row(now, shown, used, y, width, depth);
        memcpy(shown, now, (size_t)used);
        if (n && (y - bands[n - 1].bottom <= BAND_GAP || n == DAMAGE_BANDS)) join(&bands[n - 1], r);
        else bands[n++] = r;
    }
    return n;
}

void damage_decode(const uint8_t *pixels, int row_bytes, int depth, uint32_t ctab, Rect band, uint32_t *out) {
    int first_byte = band.left / pixels_per_unit(depth) * bytes_per_unit(depth);
    int width = band.right - band.left, height = band.bottom - band.top;
    qd_decode_rows(depth, ctab, pixels + (size_t)band.top * (size_t)row_bytes + first_byte, row_bytes, width, height, out);
    for (int i = 0; i < width * height; i++) out[i] |= 0xFF000000u;
}
