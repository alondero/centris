#include "runtime.h"

enum {
    ALIAS_SIZE = 4, ALIAS_VERSION = 6, ALIAS_KIND = 8, ALIAS_VOLUME = 10, ALIAS_SIGNATURE = 42,
    ALIAS_PARENT_ID = 46, ALIAS_NAME = 50, ALIAS_FILE_ID = 114, ALIAS_TYPE = 122, ALIAS_LEVELS = 130,
    ALIAS_TAGS = 150, VERSION = 2, HFS_SIGNATURE = 0x4244
};
enum { TAG_PARENT_NAME = 0, TAG_FULL_PATH = 2, TAG_END = 0xFFFF };
enum { FULL_PATH_MAX = 255, FSSPEC_PARENT = 2, FSSPEC_NAME = 6, FSSPEC_BYTES = 70, IS_ALIAS = 0x8000 };
enum { ALIAS_ZONE_NAME = -3, ALIAS_SERVER_NAME = -2, ALIAS_VOLUME_NAME = -1, ALIAS_OWN_NAME = 0 };

static uint32_t append_tag(uint32_t at, int tag, const char *text, int n) {
    WR16(at, (uint16_t)tag);
    WR16(at + 2, (uint16_t)n);
    memcpy(mem + at + 4, text, (size_t)n);
    return at + 4 + (uint32_t)(n + (n & 1));
}

static uint32_t find_tag(uint32_t alias, int tag, int *length) {
    uint32_t p = deref(alias), end = p + mm_handle_size(alias), at = p + ALIAS_TAGS;
    while (at + 4 <= end && RD16(at) != TAG_END) {
        int n = RD16(at + 2);
        if (at + 4 + (uint32_t)n > end) return 0;
        if (RD16(at) == (uint32_t)tag) {
            *length = n;
            return at + 4;
        }
        at += 4 + (uint32_t)(n + (n & 1));
    }
    return 0;
}

static void path_part(const char *path, int from_end, char *out, size_t size) {
    int end = (int)strlen(path), start;
    if (end && path[end - 1] == ':') end--;
    for (;; from_end--) {
        for (start = end; start > 0 && path[start - 1] != ':'; start--) {}
        if (!from_end || !start) break;
        end = start - 1;
    }
    snprintf(out, size, "%.*s", from_end ? 0 : end - start, path + start);
}

static uint32_t new_alias(const char *path, bool folder, uint32_t spec) {
    char volume[28], name[64], parent[64];
    snprintf(volume, sizeof volume, "%.*s", (int)strcspn(path, ":"), path);
    path_part(path, 0, name, sizeof name);
    path_part(path, 1, parent, sizeof parent);
    int n = (int)strlen(path);
    uint32_t alias = mm_new_handle(ALIAS_TAGS + 4 + sizeof parent + 4 + (uint32_t)n + 1 + 4);
    if (!alias) return 0;
    uint32_t p = deref(alias);
    memset(mem + p, 0, mm_handle_size(alias));
    WR16(p + ALIAS_VERSION, VERSION);
    WR16(p + ALIAS_KIND, folder);
    c_to_pstr(volume, p + ALIAS_VOLUME);
    WR16(p + ALIAS_SIGNATURE, HFS_SIGNATURE);
    c_to_pstr(name, p + ALIAS_NAME);
    if (spec) {
        WR32(p + ALIAS_PARENT_ID, RD32(spec + FSSPEC_PARENT));
        if (!folder) ppc_FSpGetFInfo(spec, p + ALIAS_TYPE);
    }
    WR32(p + ALIAS_LEVELS, 0xFFFFFFFFu);
    memset(mem + p + ALIAS_LEVELS + 4, 0, ALIAS_TAGS - ALIAS_LEVELS - 4);
    uint32_t at = append_tag(p + ALIAS_TAGS, TAG_PARENT_NAME, parent, (int)strlen(parent));
    at = append_tag(at, TAG_FULL_PATH, path, n);
    at = append_tag(at, TAG_END, "", 0);
    WR16(p + ALIAS_SIZE, (uint16_t)(at - p));
    mm_set_handle_size(alias, at - p);
    return alias;
}

static int16_t alias_for_spec(uint32_t spec, uint32_t *alias) {
    char path[RT_PATH_MAX];
    bool folder;
    *alias = 0;
    int16_t err = file_spec_location(spec, path, sizeof path, &folder);
    if (err != noErr) return err;
    if (strlen(path) > FULL_PATH_MAX) return bdNamErr;
    *alias = new_alias(path, folder, spec);
    return *alias ? noErr : memFullErr;
}

static int16_t locate(int16_t vref, uint32_t dir, const char *name, uint32_t spec) {
    uint32_t text = mm_new_ptr(256);
    if (!text) return memFullErr;
    c_to_pstr(name, text);
    int16_t err = ppc_FSMakeFSSpec(vref, (int32_t)dir, text, spec);
    mm_dispose_ptr(text);
    return err;
}

static int16_t resolve(uint32_t from, uint32_t alias, uint32_t spec, bool *changed) {
    *changed = false;
    if (!alias || !deref(alias) || !spec || mm_handle_size(alias) < ALIAS_TAGS) return paramErr;
    uint32_t p = deref(alias);
    char path[FULL_PATH_MAX + 1], name[64];
    int n = 0;
    uint32_t text = find_tag(alias, TAG_FULL_PATH, &n);
    if (n > FULL_PATH_MAX) return paramErr;
    pstr_to_c(p + ALIAS_NAME, name, sizeof name);
    if (text) snprintf(path, sizeof path, "%.*s", n, (const char *)mem + text);
    else {
        char volume[28];
        pstr_to_c(p + ALIAS_VOLUME, volume, sizeof volume);
        snprintf(path, sizeof path, "%s:%s", volume, name);
    }
    int16_t err = locate(0, 0, path, spec);
    if (err == noErr || !from) return err;
    uint32_t beside = mm_new_ptr(FSSPEC_BYTES + 2);
    if (!beside) return memFullErr;
    if (locate((int16_t)RD16(from), RD32(from + FSSPEC_PARENT), name, beside) == noErr) {
        memcpy(mem + spec, mem + beside, FSSPEC_BYTES);
        *changed = true;
        err = noErr;
    }
    mm_dispose_ptr(beside);
    return err;
}

static int16_t replace_alias(uint32_t alias, uint32_t fresh) {
    uint32_t n = mm_handle_size(fresh), type = RD32(deref(alias));
    mm_set_handle_size(alias, n);
    if (mm_handle_size(alias) != n) return memFullErr;
    memcpy(mem + deref(alias), mem + deref(fresh), n);
    WR32(deref(alias), type);
    return noErr;
}

static int16_t update(uint32_t target, uint32_t alias, bool *changed) {
    uint32_t fresh;
    *changed = false;
    int16_t err = alias_for_spec(target, &fresh);
    if (err != noErr) return err;
    uint32_t n = mm_handle_size(fresh);
    *changed = n != mm_handle_size(alias) || memcmp(mem + deref(alias) + 4, mem + deref(fresh) + 4, n - 4);
    if (*changed) err = replace_alias(alias, fresh);
    mm_dispose_handle(fresh);
    return err;
}

static int16_t resolve_and_update(uint32_t from, uint32_t alias, uint32_t spec, uint32_t changed_out) {
    bool changed;
    int16_t err = resolve(from, alias, spec, &changed);
    if (err == noErr && changed) err = update(spec, alias, &changed);
    if (changed_out) WR8(changed_out, changed);
    return err;
}

static bool is_alias_file(uint32_t spec) {
    uint32_t info = mm_new_ptr(16);
    if (!info) return false;
    bool alias = ppc_FSpGetFInfo(spec, info) == noErr && RD16(info + 8) & IS_ALIAS;
    mm_dispose_ptr(info);
    return alias;
}

static int16_t read_alias_file(uint32_t spec, uint32_t *alias) {
    *alias = 0;
    int16_t ref = ppc_FSpOpenResFile(spec, 1);
    if (ref == -1) return (int16_t)RD16(LM_ResErr);
    uint32_t stored = rsrc_get(FOURCC('a', 'l', 'i', 's'), 0);
    if (stored && deref(stored)) *alias = mm_new_handle_from(mem + deref(stored), mm_handle_size(stored));
    PUSH16((uint16_t)ref);
    t_CloseResFile(0xA99A);
    return *alias ? noErr : resNotFound;
}

enum { LONGEST_CHAIN = 10 };

static int16_t resolve_file(uint32_t spec, bool chains, uint32_t folder_out, uint32_t aliased_out) {
    char path[RT_PATH_MAX];
    bool folder = false, aliased = false, changed;
    int16_t err = file_spec_location(spec, path, sizeof path, &folder);
    for (int i = 0; err == noErr && !folder && i < (chains ? LONGEST_CHAIN : 1) && is_alias_file(spec); i++) {
        uint32_t alias, from = mm_new_ptr(FSSPEC_BYTES + 2);
        if (!from) return memFullErr;
        aliased = true;
        memcpy(mem + from, mem + spec, FSSPEC_BYTES);
        err = read_alias_file(spec, &alias);
        if (err == noErr) {
            err = resolve(from, alias, spec, &changed);
            mm_dispose_handle(alias);
        }
        mm_dispose_ptr(from);
        if (err == noErr) err = file_spec_location(spec, path, sizeof path, &folder);
    }
    if (folder_out) WR8(folder_out, folder);
    if (aliased_out) WR8(aliased_out, aliased);
    return err;
}

static int16_t alias_info(uint32_t alias, int index, uint32_t out) {
    if (!alias || !deref(alias) || mm_handle_size(alias) < ALIAS_TAGS || index < ALIAS_ZONE_NAME) return paramErr;
    char path[FULL_PATH_MAX + 1], part[64] = "";
    int n = 0;
    uint32_t p = deref(alias), text = find_tag(alias, TAG_FULL_PATH, &n);
    snprintf(path, sizeof path, "%.*s", text ? n : 0, (const char *)mem + (text ? text : p));
    if (index == ALIAS_VOLUME_NAME) pstr_to_c(p + ALIAS_VOLUME, part, sizeof part);
    else if (index == ALIAS_OWN_NAME) pstr_to_c(p + ALIAS_NAME, part, sizeof part);
    else if (index > ALIAS_OWN_NAME) path_part(path, index, part, sizeof part);
    c_to_pstr(part, out);
    return noErr;
}

static int16_t match(uint32_t from, uint32_t alias, uint32_t count, uint32_t specs, uint32_t needs_update) {
    bool changed = false;
    int16_t err = noErr;
    if ((int16_t)RD16(count) < 1) return paramErr;
    err = resolve(from, alias, specs, &changed);
    WR16(count, err == noErr);
    if (needs_update) WR8(needs_update, changed);
    return err;
}

static int16_t alias_from_path(uint32_t text, int n, uint32_t *alias) {
    char path[FULL_PATH_MAX + 1];
    *alias = 0;
    if (n < 1 || n > FULL_PATH_MAX) return paramErr;
    snprintf(path, sizeof path, "%.*s", n, (const char *)mem + text);
    *alias = new_alias(path, path[n - 1] == ':', 0);
    return *alias ? noErr : memFullErr;
}

void alias_dispatch(int selector) {
    uint32_t a, b, c, d, alias = 0;
    bool changed = false;
    int16_t err;
    switch (selector) {
    case 0x02:
        a = pop_l();
        b = pop_l();
        pop_l();
        err = alias_for_spec(b, &alias);
        WR32(a, alias);
        break;
    case 0x2B:
        pop_l();
        __attribute__((fallthrough));
    case 0x03:
        a = pop_l();
        b = pop_l();
        c = pop_l();
        d = pop_l();
        err = resolve_and_update(d, c, b, a);
        break;
    case 0x05:
        pop_l();
        pop_l();
        a = pop_l();
        b = pop_l();
        c = pop_l();
        alias = pop_l();
        pop_l();
        d = pop_l();
        err = match(d, alias, c, b, a);
        break;
    case 0x06:
        a = pop_l();
        alias = pop_l();
        b = pop_l();
        pop_l();
        err = alias && deref(alias) ? update(b, alias, &changed) : paramErr;
        if (a) WR8(a, changed);
        break;
    case 0x07: {
        a = pop_l();
        int index = pop_w();
        err = alias_info(pop_l(), index, a);
        break;
    }
    case 0x08:
        a = pop_l();
        err = alias_for_spec(pop_l(), &alias);
        WR32(a, alias);
        break;
    case 0x09:
        a = pop_l();
        pop_l();
        pop_l();
        b = pop_l();
        err = alias_from_path(b, pop_w(), &alias);
        WR32(a, alias);
        break;
    case 0x29:
        pop_l();
        __attribute__((fallthrough));
    case 0x0C: {
        a = pop_l();
        b = pop_l();
        int chains = pop_bool();
        err = resolve_file(pop_l(), chains, b, a);
        break;
    }
    case 0x0F:
        a = pop_l();
        b = pop_l();
        pop_bool();
        c = pop_l();
        d = pop_l();
        err = resolve_and_update(d, c, b, a);
        break;
    case 0x2A: {
        char path[RT_PATH_MAX];
        a = pop_l();
        b = pop_l();
        c = pop_l();
        err = file_spec_location(c, path, sizeof path, &changed);
        if (a) WR8(a, changed);
        if (b) WR8(b, err == noErr && is_alias_file(c));
        break;
    }
    default:
        rt_fatal("AliasDispatch selector %04X: the size of its arguments is not known", selector);
        return;
    }
    ret_w((uint16_t)err);
    D(0) = (uint32_t)(int32_t)err;
}
