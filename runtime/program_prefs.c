#include "program_prefs.h"
#include "settings.h"
#include "wm.h"

static const RtPreference *preference_of(const Setting *s) {
    for (int i = 0; i < rt_game.preference_count; i++)
        if (!strcmp(rt_game.preferences[i].key, s->key)) return &rt_game.preferences[i];
    return NULL;
}

static bool opens(uint32_t holder, uint32_t m, int depth) {
    enum { DEEPEST = 4 };
    MenuItemState state;
    menu_item_state(holder, 0, &state);
    if (!state.enabled) return false;
    if (holder == m) return true;
    for (int k = 1; depth < DEEPEST && k <= menu_count_items(holder); k++) {
        menu_item_state(holder, k, &state);
        if (state.submenu && state.enabled && opens(state.submenu, m, depth + 1)) return true;
    }
    return false;
}

static bool reachable(uint32_t m) {
    for (int i = 0; i < menu_bar_count(); i++)
        if (opens(menu_bar_get(i), m, 0)) return true;
    return false;
}

static uint32_t find_choice(const RtPreference *p, MenuItemState *state) {
    uint32_t m = menu_by_title(p->menu);
    for (int k = 1; m && k <= menu_count_items(m); k++) {
        char text[256];
        menu_item_text(m, k, text, sizeof text);
        if (rt_stricmp(text, p->item)) continue;
        menu_item_state(m, k, state);
        return state->enabled && reachable(m) ? (uint32_t)(uint16_t)menu_get_id(m) << 16 | (uint32_t)k : 0;
    }
    return 0;
}

static bool offered_now(const Setting *s) {
    MenuItemState state;
    const RtPreference *p = preference_of(s);
    return p && find_choice(p, &state) != 0;
}

void program_prefs_register(void) {
    for (int i = 0; i < rt_game.preference_count; i++) {
        const RtPreference *p = &rt_game.preferences[i];
        settings_register(&(Setting){.key = p->key, .page = SETTINGS_GAMEPLAY, .kind = SETTING_TOGGLE, .label = p->label,
                                     .hint = p->hint, .fallback = p->fallback > 0, .available = offered_now,
                                     .kept_by_program = true, .no_fallback = p->fallback == PREFERENCE_HAS_NO_DEFAULT});
    }
}

void program_prefs_read(void) {
    for (int i = 0; i < rt_game.preference_count; i++) {
        MenuItemState state;
        if (find_choice(&rt_game.preferences[i], &state)) setting_follow(rt_game.preferences[i].key, state.checked);
    }
}

void program_prefs_apply(void) {
    for (int i = 0; i < rt_game.preference_count; i++) {
        MenuItemState state;
        uint32_t choice = find_choice(&rt_game.preferences[i], &state);
        if (choice && state.checked != setting_value(rt_game.preferences[i].key))
            plat_post_mouse_down((Point){0, 0}, 0, inMenuBar, choice);
    }
}
