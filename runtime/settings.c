#include <errno.h>
#include <limits.h>
#include "settings.h"

enum { SETTINGS_MAX = 64 };

typedef struct {
    char section[SETTING_KEY_MAX], key[SETTING_KEY_MAX];
    int value;
    char *text;
} Line;

typedef struct {
    Setting about;
    int value, started_with;
} Registered;

static Registered registered[SETTINGS_MAX];
static int nregistered;
static Line *lines;
static int nlines, lines_cap;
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

static Line *find_stored(const char *key) {
    for (int i = nlines - 1; i >= 0; i--)
        if (!strcmp(lines[i].key, key)) return &lines[i];
    return NULL;
}

static char *copy_text(const char *text) {
    char *copy = (char *)malloc(strlen(text) + 1);
    if (!copy) rt_fatal("out of memory for settings");
    return strcpy(copy, text);
}

static Line *insert_line(int at, const char *section, const char *key, int value, const char *text) {
    if (nlines == lines_cap) {
        lines_cap = lines_cap ? 2 * lines_cap : 32;
        lines = (Line *)realloc(lines, (size_t)lines_cap * sizeof *lines);
        if (!lines) rt_fatal("out of memory for settings");
    }
    memmove(&lines[at + 1], &lines[at], (size_t)(nlines - at) * sizeof *lines);
    nlines++;
    Line *l = &lines[at];
    snprintf(l->section, sizeof l->section, "%s", section);
    snprintf(l->key, sizeof l->key, "%s", key);
    l->value = value;
    l->text = copy_text(text);
    return l;
}

static void remove_line(int at) {
    free(lines[at].text);
    nlines--;
    memmove(&lines[at], &lines[at + 1], (size_t)(nlines - at) * sizeof *lines);
}

static int end_of_section(const char *section) {
    for (int i = nlines - 1; i >= 0; i--)
        if (!strcmp(lines[i].section, section) && lines[i].text[0]) return i + 1;
    return 0;
}

static void store(const char *key, int value) {
    const char *dot = strchr(key, '.');
    char section[SETTING_KEY_MAX], text[SETTING_KEY_MAX + 16];
    snprintf(section, sizeof section, "%.*s", (int)(dot - key), key);
    snprintf(text, sizeof text, "%s=%d", dot + 1, value);
    Line *l = find_stored(key);
    if (l) {
        if (l->value == value) return;
        free(l->text);
        l->text = copy_text(text);
        l->value = value;
        return;
    }
    int at = end_of_section(section);
    if (!at) {
        char header[SETTING_KEY_MAX + 2];
        snprintf(header, sizeof header, "[%s]", section);
        if (nlines && lines[nlines - 1].text[0]) insert_line(nlines, "", "", 0, "");
        insert_line(nlines, section, "", 0, header);
        at = nlines;
    }
    insert_line(at, section, key, value, text);
}

static void forget_stored(const char *key) {
    for (int i = nlines - 1; i >= 0; i--)
        if (!strcmp(lines[i].key, key)) remove_line(i);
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
    const Line *s = setting->kept_by_program ? NULL : find_stored(setting->key);
    r->value = r->started_with = within(&r->about, s ? s->value : setting->fallback);
}

int settings_count(void) { return nregistered; }
const Setting *settings_at(int index) { return index >= 0 && index < nregistered ? &registered[index].about : NULL; }
bool setting_is_known(const char *key) { return find_registered(key) != NULL; }
int setting_value(const char *key) { return known(key)->value; }
int setting_stored(const char *key, int otherwise) {
    const Line *s = find_stored(key);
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
        if (s->page == page && s->kind != SETTING_HIDDEN && setting_available(s) && !s->no_fallback) setting_set(s->key, s->fallback);
    }
}

static const char *after_blanks(const char *s) {
    while (*s == ' ' || *s == '\t') s++;
    return s;
}

static bool whole_number(const char *text, int *value) {
    char *end;
    errno = 0;
    long n = strtol(text, &end, 10);
    if (end == text || *after_blanks(end) || errno || n < INT_MIN || n > INT_MAX) return false;
    *value = (int)n;
    return true;
}

static bool split_line(const char *line, char name[SETTING_KEY_MAX], int *value) {
    static const char allowed[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-";
    size_t n = strspn(line, allowed);
    const char *rest = after_blanks(line + n);
    if (!n || n >= SETTING_KEY_MAX || *rest != '=') return false;
    snprintf(name, SETTING_KEY_MAX, "%.*s", (int)n, line);
    return whole_number(rest + 1, value);
}

static void load_line(const char *text, char section[SETTING_KEY_MAX]) {
    char name[SETTING_KEY_MAX], key[2 * SETTING_KEY_MAX] = "";
    const char *line = after_blanks(text);
    int value = 0;
    if (*line == '[') {
        size_t n = strcspn(line + 1, "]");
        bool usable = n > 0 && n < SETTING_KEY_MAX && line[n + 1] == ']' && !memchr(line + 1, '.', n);
        snprintf(section, SETTING_KEY_MAX, "%.*s", usable ? (int)n : 0, line + 1);
    } else if (split_line(line, name, &value)) {
        if (!section[0] && !strcmp(name, "ui_scale")) {
            store("video.window_scale", value);
            return;
        }
        if (section[0]) snprintf(key, sizeof key, "%s.%s", section, name);
        if (strlen(key) >= SETTING_KEY_MAX) key[0] = 0;
    }
    insert_line(nlines, section, key, value, text);
}

static char *read_all(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    size_t used = 0, room = 4096;
    char *all = (char *)malloc(room);
    while (all) {
        size_t got = fread(all + used, 1, room - used - 1, f);
        used += got;
        if (!got) break;
        if (room - used > 1) continue;
        char *more = (char *)realloc(all, room *= 2);
        if (!more) free(all);
        all = more;
    }
    fclose(f);
    if (all) all[used] = 0;
    return all;
}

static void load_lines(char *all) {
    char section[SETTING_KEY_MAX] = "";
    while (*all) {
        size_t n = strcspn(all, "\n");
        char *next = all + n + (all[n] != 0);
        all[n] = 0;
        if (n && all[n - 1] == '\r') all[n - 1] = 0;
        load_line(all, section);
        all = next;
    }
}

void settings_load(const char *path) {
    snprintf(settings_path, sizeof settings_path, "%s", path);
    while (nlines) remove_line(nlines - 1);
    unsaved = false;
    char *all = read_all(path);
    if (all) load_lines(all);
    free(all);
    for (int i = 0; i < nregistered; i++) {
        Registered *r = &registered[i];
        const Line *s = r->about.kept_by_program ? NULL : find_stored(r->about.key);
        r->value = r->started_with = within(&r->about, s ? s->value : r->about.fallback);
    }
}

bool settings_save(void) {
    char unfinished[RT_PATH_MAX + 8];
    if (!settings_path[0]) return true;
    snprintf(unfinished, sizeof unfinished, "%s.new", settings_path);
    FILE *f = fopen(unfinished, "w");
    if (!f) return false;
    for (int i = 0; i < nlines; i++) fprintf(f, "%s\n", lines[i].text);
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
