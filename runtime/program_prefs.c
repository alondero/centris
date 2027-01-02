#include "program_prefs.h"
#include "settings.h"
#include "wm.h"

static const RtPreference *preference_of(const Setting *s) {
    for (int i = 0; i < rt_game.preference_count; i++)
        if (!strcmp(rt_game.preferences[i].key, s->key)) return &rt_game.preferences[i];
    return NULL;
}

static uint32_t find_choice(const RtPreference *p, MenuItemState *state) {
    uint32_t m = menu_by_title(p->menu);
    for (int k = 1; m && k <= menu_count_items(m); k++) {
        char text[256];
        menu_item_text(m, k, text, sizeof text);
        if (rt_stricmp(text, p->item)) continue;
        menu_item_state(m, k, state);
        return state->enabled ? (uint32_t)(uint16_t)menu_get_id(m) << 16 | (uint32_t)k : 0;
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
                                     .hint = p->hint, .fallback = p->standard > 0, .available = offered_now,
                                     .kept_by_program = true, .no_standard = p->standard == PREFERENCE_HAS_NO_DEFAULT});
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
