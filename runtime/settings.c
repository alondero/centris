#include "settings.h"

enum { SETTINGS_MAX = 64, STORED_MAX = 128, LINE_MAX_CHARS = 256 };

typedef struct {
    char key[SETTING_KEY_MAX];
    int value;
} Stored;

typedef struct {
    Setting about;
    int value, started_with;
} Registered;

static Registered registered[SETTINGS_MAX];
static int nregistered;
static Stored stored[STORED_MAX];
static int nstored;
static char settings_path[RT_PATH_MAX];
static bool unsaved;

static Registered *find_registered(const char *key) {
    for (int i = 0; i < nregistered; i++)
        if (!strcmp(registered[i].about.key, key)) return &registered[i];
    return NULL;
}

static Registered *known(const char *key) {
    Registered *r = find_registered(key);
    if (!r) rt_fatal("unknown setting %s", key);
    return r;
}

static Stored *find_stored(const char *key) {
    for (int i = 0; i < nstored; i++)
        if (!strcmp(stored[i].key, key)) return &stored[i];
    return NULL;
}

static void store(const char *key, int value) {
    Stored *s = find_stored(key);
    if (!s) {
        if (nstored == STORED_MAX) return;
        s = &stored[nstored++];
        snprintf(s->key, sizeof s->key, "%s", key);
    }
    s->value = value;
}

static void forget_stored(const char *key) {
    Stored *s = find_stored(key);
    if (s) *s = stored[--nstored];
}

static int within(const Setting *s, int value) {
    return value < s->least ? s->least : value > s->most ? s->most : value;
}

static bool well_formed(const Setting *s) {
    const char *dot = strchr(s->key, '.');
    return dot && dot != s->key && dot[1] && strlen(s->key) < SETTING_KEY_MAX && (s->kind != SETTING_CHOICE || s->choices);
}

void settings_register(const Setting *setting) {
    if (!well_formed(setting)) rt_fatal("setting %s needs a key like page.name, and choices if it is a choice", setting->key);
    if (find_registered(setting->key)) rt_fatal("setting %s is registered twice", setting->key);
    if (nregistered == SETTINGS_MAX) rt_fatal("too many settings");
    Registered *r = &registered[nregistered++];
    r->about = *setting;
    if (setting->kind == SETTING_TOGGLE) {
        r->about.least = 0;
        r->about.most = 1;
    }
    if (r->about.step < 1) r->about.step = 1;
    const Stored *s = setting->kept_by_program ? NULL : find_stored(setting->key);
    r->value = r->started_with = within(&r->about, s ? s->value : setting->fallback);
}

int settings_count(void) { return nregistered; }
const Setting *settings_at(int index) { return index >= 0 && index < nregistered ? &registered[index].about : NULL; }
bool setting_is_known(const char *key) { return find_registered(key) != NULL; }
int setting_value(const char *key) { return known(key)->value; }
int setting_stored(const char *key, int otherwise) {
    const Stored *s = find_stored(key);
    return s ? s->value : otherwise;
}

int setting_started_with(const char *key) { return known(key)->started_with; }

bool setting_set(const char *key, int value) {
    Registered *r = known(key);
    value = within(&r->about, value);
    if (value == r->value) return false;
    r->value = value;
    if (!r->about.kept_by_program) {
        if (value == r->about.fallback) forget_stored(key);
        else store(key, value);
        unsaved = true;
    }
    if (r->about.changed) r->about.changed(value);
    return true;
}

bool setting_available(const Setting *s) { return !s->available || s->available(s); }

void setting_follow(const char *key, int value) {
    Registered *r = known(key);
    r->value = within(&r->about, value);
}

void settings_reset_page(SettingsPage page) {
    for (int i = 0; i < nregistered; i++) {
        const Setting *s = &registered[i].about;
        if (s->page == page && s->kind != SETTING_HIDDEN && setting_available(s) && !s->no_standard) setting_set(s->key, s->fallback);
    }
}

static const char *after_blanks(const char *s) {
    while (*s == ' ' || *s == '\t') s++;
    return s;
}

static void load_line(const char *line, char section[SETTING_KEY_MAX]) {
    char name[SETTING_KEY_MAX], key[2 * SETTING_KEY_MAX];
    int value;
    line = after_blanks(line);
    if (*line == '[') {
        size_t n = strcspn(line + 1, "]\r\n");
        if (n > 0 && n < SETTING_KEY_MAX) snprintf(section, SETTING_KEY_MAX, "%.*s", (int)n, line + 1);
        return;
    }
    if (sscanf(line, "%63[A-Za-z0-9_.-] = %d", name, &value) != 2) return;
    if (!section[0] && !strcmp(name, "ui_scale")) {
        store("video.window_scale", value);
        return;
    }
    if (!section[0]) return;
    snprintf(key, sizeof key, "%s.%s", section, name);
    if (strlen(key) < SETTING_KEY_MAX) store(key, value);
}

void settings_load(const char *path) {
    snprintf(settings_path, sizeof settings_path, "%s", path);
    nstored = 0;
    unsaved = false;
    FILE *f = fopen(path, "r");
    if (f) {
        char line[LINE_MAX_CHARS], section[SETTING_KEY_MAX] = "";
        while (fgets(line, sizeof line, f)) load_line(line, section);
        fclose(f);
    }
    for (int i = 0; i < nregistered; i++) {
        Registered *r = &registered[i];
        const Stored *s = r->about.kept_by_program ? NULL : find_stored(r->about.key);
        r->value = r->started_with = within(&r->about, s ? s->value : r->about.fallback);
    }
}

static int by_key(const void *a, const void *b) { return strcmp(((const Stored *)a)->key, ((const Stored *)b)->key); }

bool settings_save(void) {
    char unfinished[RT_PATH_MAX + 8];
    if (!settings_path[0]) return true;
    snprintf(unfinished, sizeof unfinished, "%s.new", settings_path);
    FILE *f = fopen(unfinished, "w");
    if (!f) return false;
    qsort(stored, (size_t)nstored, sizeof stored[0], by_key);
    char section[SETTING_KEY_MAX] = "";
    for (int i = 0; i < nstored; i++) {
        const char *dot = strchr(stored[i].key, '.');
        int length = (int)(dot - stored[i].key);
        if ((int)strlen(section) != length || strncmp(section, stored[i].key, (size_t)length)) {
            snprintf(section, sizeof section, "%.*s", length, stored[i].key);
            fprintf(f, "%s[%s]\n", i ? "\n" : "", section);
        }
        fprintf(f, "%s=%d\n", dot + 1, stored[i].value);
    }
    bool written = !ferror(f);
    if (fclose(f) != 0 || !written) {
        remove(unfinished);
        return false;
    }
    if (rename(unfinished, settings_path) != 0) {
        remove(settings_path);
        if (rename(unfinished, settings_path) != 0) return false;
    }
    unsaved = false;
    return true;
}

void settings_save_if_changed(void) {
    if (unsaved && !settings_save()) rt_warn_once("settings", "cannot write %s", settings_path);
}
