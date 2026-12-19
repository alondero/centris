/* Resource Manager over the application's embedded resource fork, host-synthesised "System
 * file" resources, and external classic Mac resource files opened by the game. */
#include "runtime.h"

typedef struct {
    uint32_t type;
    int16_t id;
    uint8_t attrs;
    char name[64];
    const uint8_t *data;
    uint8_t *owned;
    uint32_t len;
    uint32_t handle;
    int system;
    int file_ref;
} RsrcEntry;

#define MAX_RESFILES 16
typedef struct {
    int used;
    int16_t refnum;
    int16_t prev;
    char path[RT_PATH_MAX];
    int dirty;
} ResFile;

static RsrcEntry *entries;
static int nentries, capentries;
static ResFile resfiles[MAX_RESFILES];
static int16_t cur_ref = 1;
static int res_load = 1;

static uint32_t be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static uint16_t be16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }

static RsrcEntry *add_entry(void) {
    if (nentries == capentries) {
        capentries = capentries ? capentries * 2 : 512;
        entries = (RsrcEntry *)realloc(entries, sizeof(RsrcEntry) * capentries);
    }
    RsrcEntry *e = &entries[nentries++];
    memset(e, 0, sizeof *e);
    return e;
}

static void free_entry_data(RsrcEntry *e) {
    free(e->owned);
    e->owned = NULL;
    e->data = NULL;
    e->len = 0;
}

static ResFile *resfile_of(int16_t ref) {
    if (ref < 2) return NULL;
    for (int i = 0; i < MAX_RESFILES; i++)
        if (resfiles[i].used && resfiles[i].refnum == ref) return &resfiles[i];
    return NULL;
}

static void mark_dirty(int16_t ref) {
    ResFile *rf = resfile_of(ref);
    if (rf) rf->dirty = 1;
}

static void remove_entries_for_file(int16_t ref) {
    for (int i = 0; i < nentries;) {
        if (entries[i].file_ref == ref) {
            free_entry_data(&entries[i]);
            entries[i] = entries[--nentries];
        } else {
            i++;
        }
    }
}

static void sync_entry_from_handle(RsrcEntry *e) {
    if (!e->owned || !e->file_ref || !e->handle) return;
    uint32_t sz = mm_handle_size(e->handle);
    uint32_t p = RD32(e->handle);
    if (sz != e->len || (sz && p && memcmp(e->data, mem + p, sz) != 0)) {
        uint8_t *nd = (uint8_t *)realloc(e->owned, sz ? sz : 1);
        if (!nd) return;
        e->owned = nd;
        e->data = nd;
        e->len = sz;
        if (sz && p) memcpy(e->owned, mem + p, sz);
        mark_dirty(e->file_ref);
    }
}

static void sync_file_handles(int16_t ref) {
    for (int i = 0; i < nentries; i++)
        if (entries[i].file_ref == ref) sync_entry_from_handle(&entries[i]);
}

/* ---- resource file format ------------------------------------------------------- */
static int write_empty_resource_file(const char *path) {
    uint8_t buf[16 + 240 + 30];
    memset(buf, 0, sizeof buf);
    buf[2] = 1;  /* data offset = 0x00000100 */
    buf[6] = 1;  /* map offset = 0x00000100 */
    buf[15] = 30; /* map length = 30 */
    uint8_t *m = buf + 0x100;
    m[25] = 28;  /* type list offset */
    m[27] = 30;  /* name list offset */
    m[28] = 0xFF; m[29] = 0xFF; /* no types */
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    size_t put = fwrite(buf, 1, sizeof buf, f);
    return put == sizeof buf && fclose(f) == 0;
}

typedef struct {
    uint8_t *p;
    size_t len, cap;
} Buf;

static int buf_reserve(Buf *b, size_t extra) {
    if (b->len + extra <= b->cap) return 1;
    size_t cap = b->cap ? b->cap * 2 : 256;
    while (cap < b->len + extra) cap *= 2;
    uint8_t *np = (uint8_t *)realloc(b->p, cap);
    if (!np) return 0;
    b->p = np;
    b->cap = cap;
    return 1;
}
static int buf8(Buf *b, uint32_t v) {
    if (!buf_reserve(b, 1)) return 0;
    b->p[b->len++] = (uint8_t)v;
    return 1;
}
static int buf16(Buf *b, uint32_t v) {
    if (!buf_reserve(b, 2)) return 0;
    b->p[b->len++] = (uint8_t)(v >> 8);
    b->p[b->len++] = (uint8_t)v;
    return 1;
}
static int buf32(Buf *b, uint32_t v) {
    if (!buf_reserve(b, 4)) return 0;
    b->p[b->len++] = (uint8_t)(v >> 24);
    b->p[b->len++] = (uint8_t)(v >> 16);
    b->p[b->len++] = (uint8_t)(v >> 8);
    b->p[b->len++] = (uint8_t)v;
    return 1;
}
static int bufbytes(Buf *b, const void *src, size_t n) {
    if (!n) return 1;
    if (!buf_reserve(b, n)) return 0;
    if (src) memcpy(b->p + b->len, src, n);
    b->len += n;
    return 1;
}

static int write_file_entries(const char *path, int16_t ref) {
    sync_file_handles(ref);
    int nent = 0;
    for (int i = 0; i < nentries; i++)
        if (entries[i].file_ref == ref) nent++;
    int *idx = (int *)malloc(sizeof(int) * (nent ? nent : 1));
    uint32_t *doffs = (uint32_t *)malloc(sizeof(uint32_t) * (nent ? nent : 1));
    int *nameoffs = (int *)malloc(sizeof(int) * (nent ? nent : 1));
    uint32_t *types = (uint32_t *)malloc(sizeof(uint32_t) * (nent ? nent : 1));
    int *counts = (int *)calloc(nent ? nent : 1, sizeof(int));
    if (!idx || !doffs || !nameoffs || !types || !counts) {
        free(idx); free(doffs); free(nameoffs); free(types); free(counts);
        return 0;
    }
    Buf data = {0}, map = {0}, names = {0}, out = {0};
    int k = 0, ntypes = 0;
    for (int i = 0; i < nentries; i++) {
        RsrcEntry *e = &entries[i];
        if (e->file_ref != ref) continue;
        idx[k] = i;
        doffs[k] = (uint32_t)data.len;
        if (!buf32(&data, e->len) || (e->len && !bufbytes(&data, e->data, e->len))) goto fail;
        int ti = -1;
        for (int t = 0; t < ntypes; t++)
            if (types[t] == e->type) { ti = t; break; }
        if (ti < 0) { ti = ntypes++; types[ti] = e->type; counts[ti] = 0; }
        counts[ti]++;
        size_t nl = strlen(e->name);
        if (nl > 255) nl = 255;
        if (nl) {
            nameoffs[k] = (int)names.len;
            if (!buf8(&names, (uint32_t)nl) || !bufbytes(&names, e->name, nl)) goto fail;
        } else {
            nameoffs[k] = -1;
        }
        k++;
    }
    if (!bufbytes(&map, "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 16) ||
        !buf32(&map, 0) || !buf16(&map, 0) || !buf16(&map, 0) ||
        !buf16(&map, 28) || !buf16(&map, 0))
        goto fail;
    if (!buf16(&map, (uint32_t)(ntypes - 1))) goto fail;
    size_t typelist_entries = map.len;
    for (int t = 0; t < ntypes; t++)
        if (!buf32(&map, 0) || !buf16(&map, 0) || !buf16(&map, 0)) goto fail;
    for (int t = 0; t < ntypes; t++) {
        size_t at = typelist_entries + (size_t)t * 8;
        map.p[at] = (uint8_t)(types[t] >> 24);
        map.p[at + 1] = (uint8_t)(types[t] >> 16);
        map.p[at + 2] = (uint8_t)(types[t] >> 8);
        map.p[at + 3] = (uint8_t)types[t];
        uint16_t count = (uint16_t)(counts[t] - 1);
        map.p[at + 4] = (uint8_t)(count >> 8);
        map.p[at + 5] = (uint8_t)count;
        size_t ref_off = map.len - 28;
        map.p[at + 6] = (uint8_t)(ref_off >> 8);
        map.p[at + 7] = (uint8_t)ref_off;
        for (int j = 0; j < k; j++) {
            RsrcEntry *e = &entries[idx[j]];
            if (e->type != types[t]) continue;
            if (!buf16(&map, (uint16_t)e->id) ||
                !buf16(&map, (uint32_t)nameoffs[j]) ||
                !buf8(&map, e->attrs) ||
                !buf8(&map, doffs[j] >> 16) || !buf8(&map, doffs[j] >> 8) || !buf8(&map, doffs[j]) ||
                !buf32(&map, 0))
                goto fail;
        }
    }
    size_t name_list_off = map.len;
    map.p[26] = (uint8_t)(name_list_off >> 8);
    map.p[27] = (uint8_t)name_list_off;
    if (!bufbytes(&map, names.p, names.len)) goto fail;

    if (!buf32(&out, 0x100) || !buf32(&out, (uint32_t)(0x100 + data.len)) ||
        !buf32(&out, (uint32_t)data.len) || !buf32(&out, (uint32_t)map.len))
        goto fail;
    while (out.len < 0x100)
        if (!buf8(&out, 0)) goto fail;
    if (!bufbytes(&out, data.p, data.len) || !bufbytes(&out, map.p, map.len)) goto fail;
    FILE *f = fopen(path, "wb");
    if (!f) goto fail;
    size_t put = fwrite(out.p, 1, out.len, f);
    int ok = put == out.len && fclose(f) == 0;
    free(out.p);
    free(data.p); free(map.p); free(names.p);
    free(idx); free(doffs); free(nameoffs); free(types); free(counts);
    return ok;
fail:
    free(out.p);
    free(data.p); free(map.p); free(names.p);
    free(idx); free(doffs); free(nameoffs); free(types); free(counts);
    return 0;
}

static int load_resource_file(const char *path, int16_t ref) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 0; }
    long sz = ftell(f);
    if (sz < 16) { fclose(f); return 0; }
    rewind(f);
    uint8_t *fork = (uint8_t *)malloc((size_t)sz);
    if (!fork) { fclose(f); return 0; }
    if (fread(fork, 1, (size_t)sz, f) != (size_t)sz) { free(fork); fclose(f); return 0; }
    fclose(f);
    uint32_t data_off = be32(fork), map_off = be32(fork + 4);
    uint32_t data_len = be32(fork + 8), map_len = be32(fork + 12);
    if (map_len < 28 || (uint64_t)map_off + map_len > (uint64_t)sz ||
        (uint64_t)data_off + data_len > (uint64_t)sz) {
        free(fork);
        return 0;
    }
    const uint8_t *m = fork + map_off;
    uint16_t type_list_off = (uint16_t)((m[24] << 8) | m[25]);
    uint16_t name_list_off = (uint16_t)((m[26] << 8) | m[27]);
    if ((uint32_t)type_list_off + 2 > map_len || name_list_off > map_len) {
        free(fork);
        return 0;
    }
    int ntypes = (int16_t)be16(m + type_list_off) + 1;
    if (ntypes < 0) { free(fork); return 0; }
    int ok = 1;
    for (int i = 0; i < ntypes && ok; i++) {
        uint32_t to = type_list_off + 2 + (uint32_t)i * 8;
        if (to + 8 > map_len) { ok = 0; break; }
        uint32_t type = be32(m + to);
        int count = (int16_t)be16(m + to + 4) + 1;
        uint16_t ref_off = be16(m + to + 6);
        if (count < 0) { ok = 0; break; }
        for (int j = 0; j < count; j++) {
            uint32_t q = (uint32_t)type_list_off + ref_off + (uint32_t)j * 12;
            if (q + 12 > map_len) { ok = 0; break; }
            int16_t id = (int16_t)be16(m + q);
            int16_t name_off = (int16_t)be16(m + q + 2);
            uint8_t attrs = m[q + 4];
            uint32_t doff = ((uint32_t)m[q + 5] << 16) | ((uint32_t)m[q + 6] << 8) | m[q + 7];
            if ((uint64_t)data_off + doff + 4 > (uint64_t)sz) { ok = 0; break; }
            uint32_t dlen = be32(fork + data_off + doff);
            if ((uint64_t)data_off + doff + 4 + dlen > (uint64_t)sz) { ok = 0; break; }
            RsrcEntry *e = add_entry();
            e->type = type;
            e->id = id;
            e->attrs = attrs;
            e->file_ref = ref;
            e->len = dlen;
            e->owned = (uint8_t *)malloc(dlen ? dlen : 1);
            if (!e->owned) { ok = 0; break; }
            if (dlen) memcpy(e->owned, fork + data_off + doff + 4, dlen);
            e->data = e->owned;
            if (name_off != -1 && (uint32_t)name_list_off + (uint32_t)name_off < map_len) {
                const uint8_t *n = m + name_list_off + name_off;
                int len = n[0] < 63 ? n[0] : 63;
                if ((uint32_t)name_list_off + (uint32_t)name_off + 1 + len <= map_len) {
                    memcpy(e->name, n + 1, len);
                    e->name[len] = 0;
                }
            }
        }
    }
    free(fork);
    if (!ok) remove_entries_for_file(ref);
    return ok;
}

/* ---- lookups ---------------------------------------------------------------------- */
void rsrc_add_system(uint32_t type, int16_t id, const uint8_t *data, uint32_t len) {
    RsrcEntry *e = add_entry();
    e->type = type;
    e->id = id;
    e->data = data;
    e->len = len;
    e->system = 1;
    e->file_ref = 0;
}

void rsrc_init(void) {
    const uint8_t *f = rt_rsrc_fork;
    uint32_t data_off = be32(f), map_off = be32(f + 4);
    const uint8_t *m = f + map_off;
    uint16_t tl = be16(m + 24), nl = be16(m + 26);
    int ntypes = (int16_t)be16(m + tl) + 1;
    for (int i = 0; i < ntypes; i++) {
        const uint8_t *t = m + tl + 2 + i * 8;
        uint32_t type = be32(t);
        int count = (int16_t)be16(t + 4) + 1;
        uint16_t ref = be16(t + 6);
        for (int j = 0; j < count; j++) {
            const uint8_t *r = m + tl + ref + j * 12;
            RsrcEntry *e = add_entry();
            e->type = type;
            e->id = (int16_t)be16(r);
            int16_t name_off = (int16_t)be16(r + 2);
            e->attrs = r[4];
            uint32_t doff = ((uint32_t)r[5] << 16) | (r[6] << 8) | r[7];
            const uint8_t *d = f + data_off + doff;
            e->len = be32(d);
            e->data = d + 4;
            if (name_off != -1) {
                const uint8_t *n = m + nl + name_off;
                int len = n[0] < 63 ? n[0] : 63;
                memcpy(e->name, n + 1, len);
                e->name[len] = 0;
            }
        }
    }
}

static RsrcEntry *find_in_file(int16_t ref, uint32_t type, int16_t id) {
    for (int i = 0; i < nentries; i++)
        if (entries[i].file_ref == ref && entries[i].type == type && entries[i].id == id)
            return &entries[i];
    return NULL;
}

static RsrcEntry *find(uint32_t type, int16_t id) {
    if (cur_ref >= 2) {
        RsrcEntry *e = find_in_file(cur_ref, type, id);
        if (e) return e;
    }
    for (int i = 0; i < nentries; i++)
        if (entries[i].file_ref >= 2 && entries[i].file_ref != cur_ref &&
            entries[i].type == type && entries[i].id == id)
            return &entries[i];
    for (int i = 0; i < nentries; i++)
        if (entries[i].file_ref == 0 && !entries[i].system && entries[i].type == type &&
            entries[i].id == id)
            return &entries[i];
    for (int i = 0; i < nentries; i++)
        if (entries[i].system && entries[i].type == type && entries[i].id == id)
            return &entries[i];
    return NULL;
}

static RsrcEntry *find_handle(uint32_t h) {
    if (!h) return NULL;
    for (int i = 0; i < nentries; i++)
        if (entries[i].handle == h) return &entries[i];
    return NULL;
}

static void set_res_err(int e) { WR16(LM_ResErr, (uint16_t)e); }

static uint32_t load_entry(RsrcEntry *e) {
    if (e->handle && RD32(e->handle)) return e->handle;
    if (!e->handle) {
        e->handle = mm_new_handle_from(e->data, e->len);
        mm_set_state(e->handle, 0x20);
    } else {
        mm_set_handle_size(e->handle, e->len);
        if (e->len) memcpy(mem + RD32(e->handle), e->data, e->len);
    }
    return e->handle;
}

static uint32_t handle_for_entry(RsrcEntry *e) {
    set_res_err(noErr);
    if (!res_load && !e->handle) {
        e->handle = mm_new_empty_handle();
        mm_set_state(e->handle, 0x20);
        return e->handle;
    }
    return load_entry(e);
}

uint32_t rsrc_get(uint32_t type, int16_t id) {
    RsrcEntry *e = find(type, id);
    if (!e) { set_res_err(resNotFound); return 0; }
    return handle_for_entry(e);
}

uint32_t rsrc_get_named(uint32_t type, uint32_t pname) {
    if (cur_ref >= 2) {
        for (int i = 0; i < nentries; i++)
            if (entries[i].file_ref == cur_ref && entries[i].type == type &&
                pstr_eq_ci(pname, entries[i].name))
                return handle_for_entry(&entries[i]);
    }
    for (int i = 0; i < nentries; i++)
        if (entries[i].file_ref >= 2 && entries[i].file_ref != cur_ref && entries[i].type == type &&
            pstr_eq_ci(pname, entries[i].name))
            return handle_for_entry(&entries[i]);
    for (int i = 0; i < nentries; i++)
        if (!entries[i].system && entries[i].file_ref == 0 && entries[i].type == type &&
            pstr_eq_ci(pname, entries[i].name))
            return handle_for_entry(&entries[i]);
    for (int i = 0; i < nentries; i++)
        if (entries[i].system && entries[i].type == type && pstr_eq_ci(pname, entries[i].name))
            return handle_for_entry(&entries[i]);
    set_res_err(resNotFound);
    return 0;
}

static RsrcEntry *find_in_current(uint32_t type, int16_t id) {
    if (cur_ref >= 2) return find_in_file(cur_ref, type, id);
    for (int i = 0; i < nentries; i++)
        if (entries[i].file_ref == 0 && entries[i].type == type && entries[i].id == id) return &entries[i];
    return NULL;
}

uint32_t rsrc_get1(uint32_t type, int16_t id) {
    RsrcEntry *e = find_in_current(type, id);
    if (!e) { set_res_err(resNotFound); return 0; }
    return handle_for_entry(e);
}

uint32_t rsrc_get1_named(uint32_t type, uint32_t pname) {
    for (int i = 0; i < nentries; i++) {
        int matches = cur_ref >= 2 ? entries[i].file_ref == cur_ref : entries[i].file_ref == 0;
        if (matches && entries[i].type == type && pstr_eq_ci(pname, entries[i].name))
            return handle_for_entry(&entries[i]);
    }
    set_res_err(resNotFound);
    return 0;
}

const uint8_t *rsrc_raw(uint32_t type, int16_t id, uint32_t *len) {
    RsrcEntry *e = find(type, id);
    if (!e) return NULL;
    if (len) *len = e->len;
    return e->data;
}

int rsrc_info_by_handle(uint32_t h, uint32_t *type, int16_t *id) {
    RsrcEntry *e = find_handle(h);
    if (!e) return 0;
    if (type) *type = e->type;
    if (id) *id = e->id;
    return 1;
}

/* ---- traps ------------------------------------------------------------------------- */
void t_GetResource(uint32_t op) {
    (void)op;
    int16_t id = pop_w();
    uint32_t type = pop_l();
    ret_l(rsrc_get(type, id));
}
void t_Get1Resource(uint32_t op) {
    (void)op;
    int16_t id = pop_w();
    uint32_t type = pop_l();
    ret_l(rsrc_get1(type, id));
}
void t_GetNamedResource(uint32_t op) {
    (void)op;
    uint32_t name = pop_l();
    uint32_t type = pop_l();
    ret_l(rsrc_get_named(type, name));
}
void t_Get1NamedResource(uint32_t op) {
    (void)op;
    uint32_t name = pop_l();
    uint32_t type = pop_l();
    ret_l(rsrc_get1_named(type, name));
}
void t_ReleaseResource(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    RsrcEntry *e = find_handle(h);
    if (!e) { set_res_err(-192); return; }
    sync_entry_from_handle(e);
    mm_dispose_handle(h);
    e->handle = 0;
    set_res_err(noErr);
}
void t_DetachResource(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    RsrcEntry *e = find_handle(h);
    if (!e) { set_res_err(-192); return; }
    e->handle = 0;
    if (h) mm_set_state(h, mm_get_state(h) & ~0x20);
    set_res_err(noErr);
}
void t_LoadResource(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    RsrcEntry *e = find_handle(h);
    if (e) load_entry(e);
    set_res_err(e ? noErr : -192);
}
void t_SizeResource(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    RsrcEntry *e = find_handle(h);
    if (e) sync_entry_from_handle(e);
    ret_l(e ? e->len : (uint32_t)-1);
}
void t_ResError(uint32_t op) { (void)op; ret_w(RD16(LM_ResErr)); }
void t_CurResFile(uint32_t op) { (void)op; ret_w((uint16_t)cur_ref); }
void t_UseResFile(uint32_t op) {
    (void)op;
    int16_t ref = pop_w();
    if (ref == 1 || resfile_of(ref)) { cur_ref = ref; set_res_err(noErr); }
    else set_res_err(rfNumErr);
}
void t_SetResLoad(uint32_t op) { (void)op; res_load = pop_bool(); WR8(LM_ResLoad, res_load); }
void t_InitResources(uint32_t op) {
    (void)op;
    cur_ref = 1;
    res_load = 1;
    WR8(LM_ResLoad, 1);
    set_res_err(noErr);
    ret_w((uint16_t)cur_ref);
}
void t_GetString(uint32_t op) {
    (void)op;
    int16_t id = pop_w();
    ret_l(rsrc_get(FOURCC('S', 'T', 'R', ' '), id));
}
void t_CountResources(uint32_t op) {
    (void)op;
    uint32_t type = pop_l();
    int n = 0;
    for (int i = 0; i < nentries; i++) {
        if (entries[i].type != type) continue;
        if (cur_ref >= 2) { if (entries[i].file_ref == cur_ref) n++; }
        else if (entries[i].file_ref == 0) n++;
    }
    ret_w(n);
}
void t_GetIndResource(uint32_t op) {
    (void)op;
    int16_t index = pop_w();
    uint32_t type = pop_l();
    int n = 0;
    for (int i = 0; i < nentries; i++) {
        if (entries[i].type != type) continue;
        if (cur_ref >= 2 && entries[i].file_ref != cur_ref) continue;
        if (cur_ref < 2 && entries[i].file_ref != 0) continue;
        if (++n == index) { ret_l(load_entry(&entries[i])); set_res_err(0); return; }
    }
    set_res_err(resNotFound);
    ret_l(0);
}
void t_HomeResFile(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    RsrcEntry *e = find_handle(h);
    ret_w(e ? (uint16_t)(e->file_ref ? e->file_ref : 1) : 0);
}
void t_CloseResFile(uint32_t op) {
    (void)op;
    int16_t ref = pop_w();
    ResFile *rf = resfile_of(ref);
    if (!rf) { set_res_err(rfNumErr); return; }
    sync_file_handles(ref);
    if (rf->dirty) write_file_entries(rf->path, ref);
    for (int i = 0; i < nentries;) {
        RsrcEntry *e = &entries[i];
        if (e->file_ref == ref) {
            if (e->handle) {
                sync_entry_from_handle(e);
                mm_dispose_handle(e->handle);
                e->handle = 0;
            }
            free_entry_data(e);
            entries[i] = entries[--nentries];
        } else {
            i++;
        }
    }
    int16_t prev = rf->prev;
    rf->used = 0;
    if (cur_ref == ref) cur_ref = prev ? prev : 1;
    set_res_err(noErr);
}
void t_SetResPurge(uint32_t op) { (void)op; pop_w(); }
void t_GetResInfo(uint32_t op) {
    (void)op;
    uint32_t name = pop_l(), ptype = pop_l(), pid = pop_l(), h = pop_l();
    RsrcEntry *e = find_handle(h);
    if (!e) { set_res_err(-192); return; }
    if (pid) WR16(pid, (uint16_t)e->id);
    if (ptype) WR32(ptype, e->type);
    if (name) c_to_pstr(e->name, name);
    set_res_err(0);
}
void t_GetResAttrs(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    RsrcEntry *e = find_handle(h);
    ret_w(e ? e->attrs : 0);
}

static int open_resource_file(const char *path) {
    FILE *chk = fopen(path, "rb");
    if (!chk) return fnfErr;
    fclose(chk);
    for (int i = 0; i < MAX_RESFILES; i++) {
        if (resfiles[i].used && !rt_stricmp(resfiles[i].path, path)) {
            cur_ref = resfiles[i].refnum;
            return cur_ref;
        }
    }
    int slot = -1;
    for (int i = 0; i < MAX_RESFILES; i++)
        if (!resfiles[i].used) { slot = i; break; }
    if (slot < 0) return -42;
    int16_t ref = (int16_t)(slot + 2);
    if (!load_resource_file(path, ref)) return ioErr;
    ResFile *rf = &resfiles[slot];
    memset(rf, 0, sizeof *rf);
    rf->used = 1;
    rf->refnum = ref;
    rf->prev = cur_ref;
    snprintf(rf->path, sizeof rf->path, "%s", path);
    cur_ref = ref;
    return ref;
}

int rsrc_open_path(const char *path) {
    return open_resource_file(path);
}

int rsrc_create_path(const char *path) {
    return write_empty_resource_file(path) ? noErr : ioErr;
}

static int looks_like_resource_fork(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint8_t h[16];
    size_t got = fread(h, 1, sizeof h, f);
    fclose(f);
    if (got != sizeof h) return 0;
    uint32_t data_off = be32(h), map_off = be32(h + 4);
    uint32_t data_len = be32(h + 8), map_len = be32(h + 12);
    FILE *sz = fopen(path, "rb");
    if (!sz) return 0;
    fseek(sz, 0, SEEK_END);
    long size = ftell(sz);
    fclose(sz);
    if (data_off < 16 || map_off < 16) return 0;
    return (uint64_t)data_off + data_len <= (uint64_t)size &&
           (uint64_t)map_off + map_len <= (uint64_t)size;
}

static int resolve_resource_fork(int16_t vref, const char *name, int create, char *data_out, int dmax,
                                 char *rsrc_out, int rmax) {
    int err = host_mac_path_resolve(vref, name, data_out, dmax, create);
    if (err != noErr) return err;
    host_resource_sidecar_path(data_out, rsrc_out, rmax);
    if (!create) {
        PlatFsInfo side;
        if (plat_fs_stat(rsrc_out, &side) == noErr && !side.is_dir) return noErr;
        if (looks_like_resource_fork(data_out)) {
            snprintf(rsrc_out, (size_t)rmax, "%s", data_out);
            return noErr;
        }
        return fnfErr;
    }
    return noErr;
}

static void open_resource_result(int ref) {
    if (ref > 0) {
        set_res_err(noErr);
        ret_w((uint16_t)ref);
    } else {
        set_res_err((int16_t)ref);
        ret_w(0xFFFF);
    }
}

static void open_named_resource_file(uint32_t pname, int16_t vref) {
    char name[256], data[RT_PATH_MAX], path[RT_PATH_MAX + 64];
    pstr_to_c(pname, name, sizeof name);
    int err = resolve_resource_fork(vref, name, 0, data, sizeof data, path, sizeof path);
    if (err != noErr) { open_resource_result(err); return; }
    open_resource_result(open_resource_file(path));
}

void t_OpenResFile(uint32_t op) {
    (void)op;
    open_named_resource_file(pop_l(), -1);
}

void t_HOpenResFile(uint32_t op) {
    (void)op;
    pop_uw();              /* permission: the host files are opened as needed */
    uint32_t pname = pop_l();
    pop_l();               /* dirID */
    int16_t vref = pop_w();
    open_named_resource_file(pname, vref);
}

void t_OpenRFPerm(uint32_t op) {
    (void)op;
    pop_uw();              /* permission */
    int16_t vref = pop_w();
    open_named_resource_file(pop_l(), vref);
}

static void create_resource_file_at(int16_t vref, uint32_t pname) {
    char name[256], data[RT_PATH_MAX], path[RT_PATH_MAX + 64];
    pstr_to_c(pname, name, sizeof name);
    int err = host_mac_path_resolve(vref, name, data, sizeof data, 1);
    if (err != noErr) { set_res_err((int16_t)err); return; }
    host_resource_sidecar_path(data, path, sizeof path);
    PlatFsInfo ss;
    if (plat_fs_stat(path, &ss) == noErr && ss.size > 0) {
        set_res_err(noErr); /* already has a resource map */
        return;
    }
    PlatFsInfo ds;
    if (plat_fs_stat(data, &ds) != noErr) {
        FILE *f = fopen(data, "wb");
        if (!f) { set_res_err(ioErr); return; }
        fclose(f);
    }
    set_res_err(rsrc_create_path(path) == noErr ? noErr : ioErr);
}

void t_CreateResFile(uint32_t op) {
    (void)op;
    uint32_t pname = pop_l();
    create_resource_file_at(-1, pname);
}

void t_HCreateResFile(uint32_t op) {
    (void)op;
    uint32_t pname = pop_l();
    pop_l();               /* dirID */
    int16_t vref = pop_w();
    create_resource_file_at(vref, pname);
}

void t_UpdateResFile(uint32_t op) {
    (void)op;
    int16_t ref = pop_w();
    ResFile *rf = resfile_of(ref);
    if (!rf) { set_res_err(rfNumErr); return; }
    if (!write_file_entries(rf->path, ref)) { set_res_err(ioErr); return; }
    rf->dirty = 0;
    set_res_err(noErr);
}

void t_AddResource(uint32_t op) {
    (void)op;
    uint32_t nameptr = pop_l();
    int16_t id = pop_w();
    uint32_t type = pop_l();
    uint32_t h = pop_l();
    if (cur_ref < 2) { set_res_err(rfNumErr); return; }
    uint8_t *data = NULL;
    uint32_t len = 0;
    if (h) {
        len = mm_handle_size(h);
        uint32_t p = RD32(h);
        if (len) {
            data = (uint8_t *)malloc(len);
            if (!data) { set_res_err(memFullErr); return; }
            if (p) memcpy(data, mem + p, len);
            else memset(data, 0, len);
        }
    }
    char name[64] = "";
    if (nameptr) pstr_to_c(nameptr, name, sizeof name);
    /* Replace an existing resource with the same type and ID in this file. */
    for (int i = 0; i < nentries;) {
        RsrcEntry *old = &entries[i];
        if (old->file_ref == cur_ref && old->type == type && old->id == id) {
            free_entry_data(old);
            entries[i] = entries[--nentries];
        } else {
            i++;
        }
    }
    RsrcEntry *e = add_entry();
    e->type = type;
    e->id = id;
    e->attrs = 0;
    snprintf(e->name, sizeof e->name, "%s", name);
    e->len = len;
    e->owned = data;
    e->data = data;
    e->handle = h;
    e->file_ref = cur_ref;
    mark_dirty(cur_ref);
    set_res_err(noErr);
}

void t_RmveResource(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    RsrcEntry *e = find_handle(h);
    if (!e) { set_res_err(-192); return; }
    int16_t ref = e->file_ref;
    free_entry_data(e);
    int idx = (int)(e - entries);
    if (idx != nentries - 1) entries[idx] = entries[nentries - 1];
    nentries--;
    if (ref) mark_dirty(ref);
    set_res_err(noErr);
}

void t_SetResInfo(uint32_t op) {
    (void)op;
    uint32_t pname = pop_l();
    int16_t id = pop_w();
    uint32_t h = pop_l();
    RsrcEntry *e = find_handle(h);
    if (!e) { set_res_err(resNotFound); return; }
    e->id = id;
    if (pname) pstr_to_c(pname, e->name, sizeof e->name);
    if (e->file_ref) mark_dirty(e->file_ref);
    set_res_err(noErr);
}

void t_ChangedResource(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    RsrcEntry *e = find_handle(h);
    if (!e) { set_res_err(resNotFound); return; }
    sync_entry_from_handle(e);
    if (e->file_ref) mark_dirty(e->file_ref);
    set_res_err(noErr);
}

void t_WriteResource(uint32_t op) {
    (void)op;
    uint32_t h = pop_l();
    RsrcEntry *e = find_handle(h);
    if (!e) { set_res_err(resNotFound); return; }
    sync_entry_from_handle(e);
    ResFile *rf = resfile_of(e->file_ref);
    if (rf && !write_file_entries(rf->path, e->file_ref)) { set_res_err(ioErr); return; }
    if (rf) rf->dirty = 0;
    set_res_err(noErr);
}

void rsrc_register(void) {
    TB(0xA9A0, t_GetResource);
    TB(0xA81F, t_Get1Resource);
    TB(0xA9A1, t_GetNamedResource);
    TB(0xA820, t_Get1NamedResource);
    TB(0xA9A3, t_ReleaseResource);
    TB(0xA992, t_DetachResource);
    TB(0xA9A2, t_LoadResource);
    TB(0xA9A5, t_SizeResource);
    TB(0xA9AF, t_ResError);
    TB(0xA994, t_CurResFile);
    TB(0xA998, t_UseResFile);
    TB(0xA99B, t_SetResLoad);
    TB(0xA99C, t_CountResources);
    TB(0xA80D, t_CountResources);
    TB(0xA99D, t_GetIndResource);
    TB(0xA80E, t_GetIndResource);
    TB(0xA9A4, t_HomeResFile);
    TB(0xA99A, t_CloseResFile);
    TB(0xA993, t_SetResPurge);
    TB(0xA9A8, t_GetResInfo);
    TB(0xA9A6, t_GetResAttrs);
    TB(0xA997, t_OpenResFile);
    TB(0xA81A, t_HOpenResFile);
    TB(0xA81B, t_HCreateResFile);
    TB(0xA9C4, t_OpenRFPerm);
    TB(0xA995, t_InitResources);
    TB(0xA9BA, t_GetString);
    TB(0xA999, t_UpdateResFile);
    TB(0xA9B1, t_CreateResFile);
    TB(0xA9A9, t_SetResInfo);
    TB(0xA9AA, t_ChangedResource);
    TB(0xA9B0, t_WriteResource);
    TB(0xA9AB, t_AddResource);
    TB(0xA9AD, t_RmveResource);
}
