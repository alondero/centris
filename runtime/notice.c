#include "notice.h"
#include "display.h"
#include "wm.h"

enum { WORD_GAP = 12 };

static struct {
    char text[NOTICE_MAX];
    Rect box;
    uint32_t fingerprint;
} prompt;

static uint32_t fingerprint_of(Rect r) {
    static const uint32_t fnv_start = 2166136261u, fnv_step = 16777619u;
    uint32_t hash = fnv_start;
    for (int y = r.top; y < r.bottom; y++)
        for (int x = r.left; x < r.right; x++) hash = (hash ^ display_front_raw(x, y)) * fnv_step;
    return hash;
}

static Rect within_menu_bar(Rect r) {
    return mkrect(r.top < 0 ? 0 : r.top, r.left < 0 ? 0 : r.left, r.bottom > MBAR_H ? MBAR_H : r.bottom,
                  r.right > display_width() ? display_width() : r.right);
}

static int continues_prompt(Rect box) {
    return prompt.text[0] && box.bottom == prompt.box.bottom && box.left >= prompt.box.right - 1 && box.left <= prompt.box.right + WORD_GAP;
}

void notice_text_drawn(const uint8_t *text, int length, Rect on_screen) {
    if (!rt_game.playfield.right || !display_initialized() || length <= 0) return;
    if (on_screen.bottom > MBAR_H || on_screen.bottom <= 0) return;
    Rect box = within_menu_bar(on_screen);
    if (box.right <= box.left) return;
    size_t used = continues_prompt(box) ? strlen(prompt.text) : 0;
    if (used) box.left = prompt.box.left;
    size_t room = sizeof prompt.text - 1 - used, n = (size_t)length < room ? (size_t)length : room;
    memcpy(prompt.text + used, text, n);
    prompt.text[used + n] = 0;
    if (prompt.text[0] >= 'a' && prompt.text[0] <= 'z') prompt.text[0] = (char)(prompt.text[0] - 'a' + 'A');
    prompt.box = box;
    prompt.fingerprint = fingerprint_of(box);
}

const char *notice_prompt(void) {
    if (prompt.text[0] && fingerprint_of(prompt.box) != prompt.fingerprint) prompt.text[0] = 0;
    return prompt.text;
}
