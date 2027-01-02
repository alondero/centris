#pragma once
#include "runtime.h"

typedef enum { SETTINGS_VIDEO, SETTINGS_AUDIO, SETTINGS_CONTROLS, SETTINGS_GAMEPLAY, SETTINGS_PAGES } SettingsPage;
typedef enum { SETTING_TOGGLE, SETTING_CHOICE, SETTING_SLIDER, SETTING_HIDDEN } SettingKind;

enum { SETTING_KEY_MAX = 64 };

typedef struct {
    const char *key;
    SettingsPage page;
    SettingKind kind;
    const char *label, *hint;
    int fallback, least, most, step;
    const char *const *choices;
    const char *unit;
    bool next_start;
    void (*changed)(int value);
} Setting;

void settings_register(const Setting *setting);
int settings_count(void);
const Setting *settings_at(int index);
int setting_value(const char *key);
int setting_started_with(const char *key);
bool setting_set(const char *key, int value);
bool setting_is_known(const char *key);
void settings_reset_page(SettingsPage page);

void settings_load(const char *path);
bool settings_save(void);
void settings_save_if_changed(void);
