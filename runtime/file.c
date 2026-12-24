/* File Manager and Standard File, backed by host directories and host files.
 *
 * The platform-neutral code below implements the classic File Manager model over host files:
 *   - volume reference numbers map to host directories; the game's data folder is the default
 *     volume (-1), and further directories can be mounted, including by name (a host directory
 *     with that name under the data folder is used when one exists);
 *   - working directory reference numbers (-100 and below) name a directory on a volume;
 *   - every host file is a data fork, with its resource fork in a hidden ".<name>.rsrc"
 *     sidecar and Finder information in ".<name>.macfinder";
 *   - file and directory catalog metadata, directory IDs, file IDs, Finder info and lock bits
 *     are tracked so System 7 high-level and low-level calls agree with one another.
 *
 * Host operations that are inherently platform-specific go through plat_fs_* (implemented by
 * the Win32 and POSIX hosts in runtime.h). */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "runtime.h"

/* ---- parameter block offsets ------------------------------------------------------------ */
#define IO_RESULT 16
#define IO_NAMEPTR 18
#define IO_VREFNUM 22
#define IO_REFNUM 24
#define IO_FVERSNUM 26
#define IO_PERMSSN 27
#define IO_MISC 28
#define IO_BUFFER 32
#define IO_REQCOUNT 36
#define IO_ACTCOUNT 40
#define IO_POSMODE 44
#define IO_POSOFFSET 46
#define IO_FDIRINDEX 28
#define IO_FLATTRIB 30
#define IO_FLFNDRINFO 32
#define IO_FLNUM 48
#define IO_FLSTBLK 52
#define IO_FLLGLEN 54
#define IO_FLPYLEN 58
#define IO_FLRSTBLK 62
#define IO_FLRLGLEN 64
#define IO_FLRPYLEN 68
#define IO_FLCRDAT 72
#define IO_FLMDDAT 76
#define IO_FLBKDAT 80
#define IO_FLXFNDRINFO 84
#define IO_FLPARID 100
#define IO_FLCLPSIZ 104
#define IO_DIRID 48
#define IO_WDINDEX 26
#define IO_WDPROCID 28
#define IO_WDVREFNUM 32
#define IO_WDDIRID 48
#define IO_FCBINDX 28
#define IO_FCBFLNM 32
#define IO_FCBFLAGS 36
#define IO_FCBEOF 40
#define IO_FCBPLEN 44
#define IO_FCBCRPS 48
#define IO_FCBVREFNUM 52
#define IO_FCBCLPSIZ 54
#define IO_FCBPARID 58
#define IO_VOLINDEX 28
#define IO_VOLCRDATE 30
#define IO_VOLLSMOD 34
#define IO_VOLATRB 38
#define IO_VOLNMFLS 40
#define IO_VOLBITMAP 42
#define IO_VOLALLOCPTR 44
#define IO_VOLNMALBLKS 46
#define IO_VOLALBLKSIZ 48
#define IO_VOLCLPSIZ 52
#define IO_VOLALBLST 56
#define IO_VOLNXTID 58
#define IO_VOLFRBLK 62
#define IO_VOLSIGWORD 64
#define IO_VOLDRVINFO 66
#define IO_VOLDREFNUM 68
#define IO_VOLFSID 70
#define IO_VOLBKUP 72
#define IO_VOLSEQNUM 76
#define IO_VOLWRCNT 78
#define IO_VOLFILCNT 82
#define IO_VOLDIRCNT 86
#define IO_VOLFNDRINFO 90

#define MAXFILES 32
#define REF_BASE 10
#define APP_REF 1            /* the program's own resource file, as CurApRefNum says */
#define MAXVOLS 8
#define MAXWD 32
#define MAXIDS 512
#define MAXLIST 256

typedef struct {
    int used;
    int mounted;
    int is_default;
    int16_t ref;
    char name[64];
    char root[RT_PATH_MAX];
    uint32_t crdate;
} Volume;

typedef struct {
    int used;
    int16_t ref;
    int vol;
    int32_t proc_id;
    uint32_t dir_id;
    char path[RT_PATH_MAX];
} WorkDir;

typedef struct {
    int used;
    int vol;
    uint32_t id;
    int is_dir;
    char path[RT_PATH_MAX];
} IdRec;

typedef struct {
    FILE *fp;
    int used;
    int vol;
    int perm;
    int is_rsrc;
    int writable;
    int io_state;          /* 0 = no direction pending, 1 = last read, 2 = last write */
    int16_t vref;
    int16_t ref;
    long pos;              /* mark while there is no host file: an empty resource fork, or image */
    uint32_t file_id;
    char name[256];
    char data_path[RT_PATH_MAX];
    char open_path[RT_PATH_MAX];
    char rsrc_path[RT_PATH_MAX];
    const uint8_t *image;   /* contents held in memory instead of a host file (see app_file) */
    long image_len;
} HostFile;

typedef struct {
    uint8_t info[16];
    uint32_t cr, md;
    int has_cr, has_md;
    int locked;
} FileMeta;

static Volume volumes[MAXVOLS];
static WorkDir wds[MAXWD];
static IdRec ids[MAXIDS];
static HostFile files[MAXFILES];
static int env_ready;
static char active_data_dir[RT_PATH_MAX];
static int16_t default_vref = -1;
static int default_is_wd;
static char default_dir[RT_PATH_MAX];
static uint32_t default_dir_id = 2;
static uint32_t next_id = 16;
static int16_t next_vol_ref = -2;

static const char *volume_root_path(int vi) {
    if (vi < 0 || vi >= MAXVOLS || !volumes[vi].used) return NULL;
    return volumes[vi].is_default ? plat_data_dir() : volumes[vi].root;
}

static int path_is_sep(char c) { return c == '/' || c == '\\'; }

static void path_join(const char *a, const char *b, char *out, int max) {
    if (!a || !*a) { snprintf(out, (size_t)max, "%s", b ? b : ""); return; }
    if (!b || !*b) { snprintf(out, (size_t)max, "%s", a); return; }
    size_t n = strlen(a);
    if (n && (a[n - 1] == '/' || a[n - 1] == '\\'))
        snprintf(out, (size_t)max, "%s%s", a, b);
    else
        snprintf(out, (size_t)max, "%s%c%s", a, RT_PATH_SEP, b);
}

static void path_parent_leaf(const char *path, char *parent, int pmax, char *leaf, int lmax) {
    const char *base = rt_path_base(path);
    if (base == path) {
        snprintf(parent, (size_t)pmax, ".");
        snprintf(leaf, (size_t)lmax, "%s", path);
        return;
    }
    size_t n = (size_t)(base - path);
    if (n > 1 && path_is_sep(path[n - 1])) n--;
    if (n == 0) n = 1;
    if (n >= (size_t)pmax) n = (size_t)pmax - 1;
    memcpy(parent, path, n);
    parent[n] = 0;
    snprintf(leaf, (size_t)lmax, "%s", base);
}

static int path_eq(const char *a, const char *b) {
    if (!a || !b) return 0;
    char ta[RT_PATH_MAX], tb[RT_PATH_MAX];
    snprintf(ta, sizeof ta, "%s", a);
    snprintf(tb, sizeof tb, "%s", b);
    size_t na = strlen(ta), nb = strlen(tb);
    while (na > 1 && path_is_sep(ta[na - 1])) ta[--na] = 0;
    while (nb > 1 && path_is_sep(tb[nb - 1])) tb[--nb] = 0;
    return rt_stricmp(ta, tb) == 0;
}

static int path_has_prefix(const char *path, const char *prefix) {
    size_t n = strlen(prefix);
    if (rt_stricmp(path, prefix) == 0) return 1;
    if (strlen(path) <= n) return 0;
#if RT_WINDOWS
    if (_strnicmp(path, prefix, n) != 0) return 0;
#else
    if (strncasecmp(path, prefix, n) != 0) return 0;
#endif
    return path_is_sep(path[n]);
}

/* Host paths arriving from native dialogs or game hooks may mix separators. Normalise the
 * separators before comparing paths or using one as an ID-cache key. */
static void path_clean_copy(const char *in, char *out, int max) {
    size_t n = 0;
    if (!in) in = "";
    for (const char *p = in; *p && n + 1 < (size_t)max; p++)
        out[n++] = path_is_sep(*p) ? RT_PATH_SEP : *p;
    out[n] = 0;
    while (n > 1 && path_is_sep(out[n - 1])) {
#if RT_WINDOWS
        if (n == 3 && out[1] == ':') break;
#endif
        out[--n] = 0;
    }
}

static int is_sidecar_name(const char *n) {
    if (!n || n[0] != '.') return 0;
    size_t len = strlen(n);
    if (len > 5 && !strcmp(n + len - 5, ".rsrc")) return 1;
    if (len > 10 && !strcmp(n + len - 10, ".macfinder")) return 1;
    return 0;
}

static void sidecar_path(const char *data_path, const char *suffix, char *out, int max) {
    const char *base = rt_path_base(data_path);
    size_t dlen = (size_t)(base - data_path);
    snprintf(out, (size_t)max, "%.*s.%s.%s", (int)dlen, data_path, base, suffix);
}

void host_resource_sidecar_path(const char *data_path, char *out, int max) {
    sidecar_path(data_path, "rsrc", out, max);
}

static void finder_sidecar_path(const char *data_path, char *out, int max) {
    sidecar_path(data_path, "macfinder", out, max);
}

static uint32_t mac_now(void) {
    return rt_mactime();
}

static uint32_t be32p(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static void put32p(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

/* ---- volumes, working directories and directory IDs ------------------------------------- */
static void init_default_volume(void) {
    memset(volumes, 0, sizeof volumes);
    volumes[0].used = 1;
    volumes[0].mounted = 1;
    volumes[0].is_default = 1;
    volumes[0].ref = -1;
    snprintf(volumes[0].name, sizeof volumes[0].name, "Macintosh HD");
    next_vol_ref = -2;
}

static void sync_env(void) {
    const char *dd = plat_data_dir();
    if (!dd) dd = "";
    if (!env_ready) {
        env_ready = 1;
        init_default_volume();
        snprintf(active_data_dir, sizeof active_data_dir, "%s", dd);
        default_vref = -1;
        default_is_wd = 0;
        default_dir[0] = 0;
        default_dir_id = 2;
        return;
    }
    if (strcmp(active_data_dir, dd) != 0) {
        for (int i = 0; i < MAXFILES; i++)
            if (files[i].used) {
                if (files[i].fp) fclose(files[i].fp);
                files[i].used = 0;
            }
        memset(wds, 0, sizeof wds);
        memset(ids, 0, sizeof ids);
        next_id = 16;
        init_default_volume();
        default_vref = -1;
        default_is_wd = 0;
        default_dir[0] = 0;
        default_dir_id = 2;
        snprintf(active_data_dir, sizeof active_data_dir, "%s", dd);
    }
}

static int volume_find_ref(int16_t vref) {
    if (vref == 0 || vref == -1) return 0;
    for (int i = 0; i < MAXVOLS; i++)
        if (volumes[i].used && volumes[i].ref == vref) return i;
    return -1;
}

static int volume_find_name(const char *name) {
    if (!name || !*name) return -1;
    char clean[64];
    snprintf(clean, sizeof clean, "%s", name);
    size_t n = strlen(clean);
    if (n && clean[n - 1] == ':') clean[--n] = 0;
    if (!clean[0]) return -1;
    for (int i = 0; i < MAXVOLS; i++)
        if (volumes[i].used && !rt_stricmp(volumes[i].name, clean)) return i;
    return -1;
}

static WorkDir *wd_of(int16_t vref) {
    if (vref > -100) return NULL;
    int idx = -100 - vref;
    if (idx < 0 || idx >= MAXWD || !wds[idx].used) return NULL;
    return &wds[idx];
}

/* Resolve a volume or working-directory reference to a volume index and a starting path. */
static int resolve_vol_base(int16_t vref, int *vol_out, const char **base_out, uint32_t *base_id) {
    if (vref <= -100) {
        WorkDir *w = wd_of(vref);
        if (!w) return nsvErr;
        int vi = w->vol;
        if (vi < 0 || vi >= MAXVOLS || !volumes[vi].used || !volumes[vi].mounted) return nsvErr;
        if (vol_out) *vol_out = vi;
        if (base_out) *base_out = w->path;
        if (base_id) *base_id = w->dir_id;
        return noErr;
    }
    int vi;
    if (vref == 0 && default_is_wd && wd_of(default_vref))
        vi = wd_of(default_vref)->vol;
    else
        vi = volume_find_ref(vref);
    if (vi < 0) return nsvErr;
    if (!volumes[vi].mounted) return nsvErr;
    if (vol_out) *vol_out = vi;
    if (base_out) *base_out = vref == 0 && default_dir[0] ? default_dir : volume_root_path(vi);
    if (base_id) *base_id = vref == 0 && default_dir[0] ? default_dir_id : 2;
    return noErr;
}

static uint32_t id_for_path(int vol, const char *path, int is_dir, int create) {
    const char *root = volume_root_path(vol);
    if (root && path_eq(path, root)) return 2;
    for (int i = 0; i < MAXIDS; i++)
        if (ids[i].used && ids[i].vol == vol && path_eq(ids[i].path, path)) return ids[i].id;
    if (!create) return 0;
    for (int i = 0; i < MAXIDS; i++) {
        if (ids[i].used) continue;
        ids[i].used = 1;
        ids[i].vol = vol;
        ids[i].id = next_id++;
        ids[i].is_dir = is_dir;
        snprintf(ids[i].path, sizeof ids[i].path, "%s", path);
        return ids[i].id;
    }
    return 0;
}

static int path_for_id(int vol, uint32_t id, char *out, int max, int *is_dir) {
    if (id == 1) id = 2;
    if (id == 2) {
        const char *root = volume_root_path(vol);
        if (!root) return 0;
        PlatFsInfo st;
        if (plat_fs_stat(root, &st) != noErr || !st.is_dir) return 0;
        if (out) snprintf(out, (size_t)max, "%s", root);
        if (is_dir) *is_dir = 1;
        return 1;
    }
    for (int i = 0; i < MAXIDS; i++) {
        if (!ids[i].used || ids[i].vol != vol || ids[i].id != id) continue;
        PlatFsInfo st;
        if (plat_fs_stat(ids[i].path, &st) != noErr) return 0;
        if (out) snprintf(out, (size_t)max, "%s", ids[i].path);
        if (is_dir) *is_dir = st.is_dir;
        return 1;
    }
    return 0;
}

static void id_rename_prefix(int vol, const char *oldp, const char *newp) {
    size_t oldn = strlen(oldp);
    for (int i = 0; i < MAXIDS; i++) {
        if (!ids[i].used || ids[i].vol != vol) continue;
        if (path_has_prefix(ids[i].path, oldp)) {
            char tail[RT_PATH_MAX];
            snprintf(tail, sizeof tail, "%s", ids[i].path + oldn);
            if (tail[0] && path_is_sep(tail[0])) snprintf(ids[i].path, sizeof ids[i].path, "%s%s", newp, tail);
            else snprintf(ids[i].path, sizeof ids[i].path, "%s", newp);
        }
    }
}

static void id_remove_prefix(int vol, const char *path) {
    for (int i = 0; i < MAXIDS; i++) {
        if (!ids[i].used || ids[i].vol != vol) continue;
        if (path_has_prefix(ids[i].path, path)) ids[i].used = 0;
    }
}

/* ---- case-insensitive host path resolution ---------------------------------------------- */
typedef struct {
    const char *want;
    char match[256];
    int found_exact;
} LookupCtx;

static int lookup_cb(const char *name, int is_dir, void *ctxv) {
    (void)is_dir;
    LookupCtx *c = (LookupCtx *)ctxv;
    if (!rt_stricmp(name, c->want)) {
        snprintf(c->match, sizeof c->match, "%s", name);
        if (!strcmp(name, c->want)) { c->found_exact = 1; return 1; }
    }
    return 0;
}

static int lookup_child(const char *parent, const char *name, char *out, int max) {
    char candidate[RT_PATH_MAX];
    path_join(parent, name, candidate, sizeof candidate);
    PlatFsInfo st;
    if (plat_fs_stat(candidate, &st) == noErr) {
        snprintf(out, (size_t)max, "%s", candidate);
        return 1;
    }
    LookupCtx c;
    memset(&c, 0, sizeof c);
    c.want = name;
    const char *dir = parent && *parent ? parent : ".";
    if (plat_fs_read_dir(dir, lookup_cb, &c) != noErr || !c.match[0]) return 0;
    path_join(parent, c.match, candidate, sizeof candidate);
    PlatFsInfo st2;
    if (plat_fs_stat(candidate, &st2) != noErr) return 0;
    snprintf(out, (size_t)max, "%s", candidate);
    return 1;
}

/* Resolve an existing host path component by component, matching case like HFS. */
static int resolve_existing(const char *in, char *out, int max) {
    if (!in || !*in) return 0;
    PlatFsInfo st;
    if (plat_fs_stat(in, &st) == noErr) {
        snprintf(out, (size_t)max, "%s", in);
        return 1;
    }
    char work[RT_PATH_MAX];
    snprintf(work, sizeof work, "%s", in);
    char built[RT_PATH_MAX] = "";
    char *p = work;
#if RT_WINDOWS
    if (p[0] && p[1] == ':') {
        built[0] = p[0]; built[1] = p[1]; built[2] = 0;
        p += 2;
        if (*p == '\\' || *p == '/') p++;
    } else if (*p == '/' || *p == '\\') {
        snprintf(built, sizeof built, "%c", RT_PATH_SEP);
        p++;
    }
#else
    if (*p == '/') { snprintf(built, sizeof built, "/"); p++; }
#endif
    while (*p) {
        while (*p && path_is_sep(*p)) p++;
        if (!*p) break;
        char *start = p;
        while (*p && !path_is_sep(*p)) p++;
        char saved = *p;
        *p = 0;
        char next[RT_PATH_MAX];
        const char *parent = built[0] ? built : ".";
        if (!lookup_child(parent, start, next, sizeof next)) return 0;
        snprintf(built, sizeof built, "%s", next);
        if (saved) *p++ = saved;
    }
    if (!built[0]) return 0;
    snprintf(out, (size_t)max, "%s", built);
    return plat_fs_stat(out, &st) == noErr;
}

static int resolve_dir_ci(const char *in, char *out, int max, int create) {
    if (!in || !*in) { snprintf(out, (size_t)max, "."); return 1; }
    PlatFsInfo st;
    if (plat_fs_stat(in, &st) == noErr) {
        if (!st.is_dir) return 0;
        snprintf(out, (size_t)max, "%s", in);
        return 1;
    }
    char work[RT_PATH_MAX];
    snprintf(work, sizeof work, "%s", in);
    char built[RT_PATH_MAX] = "";
    char *p = work;
#if RT_WINDOWS
    if (p[0] && p[1] == ':') {
        built[0] = p[0]; built[1] = p[1]; built[2] = 0;
        p += 2;
        if (*p == '\\' || *p == '/') p++;
    } else if (*p == '/' || *p == '\\') {
        snprintf(built, sizeof built, "%c", RT_PATH_SEP);
        p++;
    }
#else
    if (*p == '/') { snprintf(built, sizeof built, "/"); p++; }
#endif
    while (*p) {
        while (*p && path_is_sep(*p)) p++;
        if (!*p) break;
        char *start = p;
        while (*p && !path_is_sep(*p)) p++;
        char saved = *p;
        *p = 0;
        char next[RT_PATH_MAX];
        const char *parent = built[0] ? built : ".";
        if (lookup_child(parent, start, next, sizeof next)) {
            if (plat_fs_stat(next, &st) != noErr || !st.is_dir) return 0;
            snprintf(built, sizeof built, "%s", next);
        } else if (create) {
            path_join(parent, start, next, sizeof next);
            int err = plat_fs_mkdir(next);
            if (err != noErr && err != dupFNErr) return 0;
            if (err == dupFNErr && (plat_fs_stat(next, &st) != noErr || !st.is_dir)) return 0;
            snprintf(built, sizeof built, "%s", next);
        } else {
            return 0;
        }
        if (saved) *p++ = saved;
    }
    if (!built[0]) return 0;
    snprintf(out, (size_t)max, "%s", built);
    return 1;
}

static void canonical_dir_copy(const char *in, char *out, int max) {
    char clean[RT_PATH_MAX];
    path_clean_copy(in, clean, sizeof clean);
    if (!resolve_dir_ci(clean, out, max, 0)) snprintf(out, (size_t)max, "%s", clean);
}

/* The mounted volume with the longest root prefix for a host directory. */
static int volume_for_host_dir(const char *dir) {
    char clean_dir[RT_PATH_MAX], clean_root[RT_PATH_MAX];
    path_clean_copy(dir, clean_dir, sizeof clean_dir);
    int vol = 0;
    size_t root_len = 0;
    for (int i = 0; i < MAXVOLS; i++) {
        if (!volumes[i].used || !volumes[i].mounted) continue;
        const char *root = volume_root_path(i);
        if (!root) continue;
        path_clean_copy(root, clean_root, sizeof clean_root);
        if (path_has_prefix(clean_dir, clean_root) && strlen(clean_root) >= root_len) {
            vol = i;
            root_len = strlen(clean_root);
        }
    }
    return vol;
}

/* ---- Mac names to host paths ------------------------------------------------------------- */
static void clean_component(const char *in, char *out, int max) {
    int n = 0;
    for (const char *s = in; *s && n < max - 1; s++) {
        char c = *s;
        if (strchr("/\\*?\"<>|", c)) c = '_';
        out[n++] = c;
    }
    out[n] = 0;
}

/* Build the host path for a Mac name relative to a volume/working directory and optional
 * directory ID. Returns an OSError; *exists tells whether the final component exists. */
static int build_path_ex(int16_t vref, int32_t dirID, const char *name, int create_parents,
                         char *full, int fmax, char *parent_out, int pmax, char *leaf_out, int lmax,
                         int *exists_out, int *vol_out, uint32_t *parent_id_out) {
    int vol = 0;
    const char *base = NULL;
    uint32_t base_id = 2;
    int err = resolve_vol_base(vref, &vol, &base, &base_id);
    if (err != noErr) return err;
    if (dirID != 0) {
        char dp[RT_PATH_MAX];
        if (!path_for_id(vol, (uint32_t)dirID, dp, sizeof dp, NULL)) return dirNFErr;
        base = dp;
        base_id = (uint32_t)dirID;
    }
    char base_buf[RT_PATH_MAX];
    snprintf(base_buf, sizeof base_buf, "%s", base);
    base = base_buf;
    PlatFsInfo bst;
    if (plat_fs_stat(base, &bst) != noErr || !bst.is_dir) return dirNFErr;

    char namebuf[256] = "";
    if (name) snprintf(namebuf, sizeof namebuf, "%s", name);
    if (!namebuf[0]) {
        snprintf(full, (size_t)fmax, "%s", base);
        path_parent_leaf(base, parent_out, pmax, leaf_out, lmax);
        if (exists_out) *exists_out = 1;
        if (vol_out) *vol_out = vol;
        if (parent_id_out) *parent_id_out = base_id;
        return noErr;
    }

    char comps[10][256];
    int nc = 0;
    const char *p = namebuf;
    int any_colon = strchr(namebuf, ':') != NULL;
    while (nc < 10) {
        const char *colon = strchr(p, ':');
        int len = colon ? (int)(colon - p) : (int)strlen(p);
        if (len > 255) len = 255;
        memcpy(comps[nc], p, (size_t)len);
        comps[nc][len] = 0;
        nc++;
        if (!colon) break;
        p = colon + 1;
        if (!*p) { /* trailing colon: empty component */
            comps[nc][0] = 0;
            nc++;
            break;
        }
    }

    int start = 0;
    if (any_colon && nc > 0) {
        int vi = volume_find_name(comps[0]);
        if (vi >= 0) {
            if (!volumes[vi].used || !volumes[vi].mounted) return nsvErr;
            vol = vi;
            base = volume_root_path(vi);
            snprintf(base_buf, sizeof base_buf, "%s", base);
            base = base_buf;
            base_id = 2;
            start = 1;
        }
    }

    int last = nc - 1;
    while (last >= start && !comps[last][0]) last--;
    if (last < start) return bdNamErr;

    char cur[RT_PATH_MAX];
    snprintf(cur, sizeof cur, "%s", base);
    for (int k = start; k < last; k++) {
        if (!comps[k][0]) continue;
        char clean[256], next[RT_PATH_MAX];
        clean_component(comps[k], clean, sizeof clean);
        if (!clean[0]) continue;
        path_join(cur, clean, next, sizeof next);
        char resolved[RT_PATH_MAX];
        if (!resolve_dir_ci(next, resolved, sizeof resolved, create_parents)) return dirNFErr;
        snprintf(cur, sizeof cur, "%s", resolved);
    }
    char leaf[256], clean_leaf[256];
    clean_component(comps[last], clean_leaf, sizeof clean_leaf);
    if (!clean_leaf[0]) return bdNamErr;
    char candidate[RT_PATH_MAX], actual[RT_PATH_MAX];
    path_join(cur, clean_leaf, candidate, sizeof candidate);
    int exists = 0;
    if (resolve_existing(candidate, actual, sizeof actual)) {
        exists = 1;
        snprintf(full, (size_t)fmax, "%s", actual);
        snprintf(leaf, sizeof leaf, "%s", rt_path_base(actual));
    } else {
        snprintf(full, (size_t)fmax, "%s", candidate);
        snprintf(leaf, sizeof leaf, "%s", clean_leaf);
    }
    snprintf(parent_out, (size_t)pmax, "%s", cur);
    snprintf(leaf_out, (size_t)lmax, "%s", leaf);
    if (exists_out) *exists_out = exists;
    if (vol_out) *vol_out = vol;
    if (parent_id_out) *parent_id_out = id_for_path(vol, cur, 1, 1);
    return noErr;
}

static int mac_path_c(int16_t vref, const char *name, char *out, int max, int create_parents) {
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int exists = 0;
    int err = build_path_ex(vref, 0, name, create_parents, full, sizeof full, parent, sizeof parent,
                            leaf, sizeof leaf, &exists, NULL, NULL);
    if (err != noErr) return err;
    snprintf(out, (size_t)max, "%s", full);
    return noErr;
}

int host_mac_path_resolve(int16_t vref, const char *name, char *out, int max, int create_parents) {
    sync_env();
    return mac_path_c(vref, name, out, max, create_parents);
}

int host_mac_path_resolve_dir(int16_t vref, int32_t dirID, const char *name, char *out, int max,
                              int create_parents) {
    sync_env();
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int exists = 0;
    int err = build_path_ex(vref, dirID, name, create_parents, full, sizeof full, parent, sizeof parent,
                            leaf, sizeof leaf, &exists, NULL, NULL);
    if (err != noErr) return err;
    snprintf(out, (size_t)max, "%s", full);
    return noErr;
}

/* Wrapper implementations live in the per-platform include so the POSIX backend keeps its
 * documented host_mac_path_vref entry point. */
static void file_mac_path_vref(int16_t vref, const char *name, char *out, int max) {
    sync_env();
    char full[RT_PATH_MAX];
    if (mac_path_c(vref, name, full, sizeof full, 0) == noErr) {
        snprintf(out, (size_t)max, "%s", full);
        return;
    }
    char base[RT_PATH_MAX];
    path_join(plat_data_dir(), name && name[0] ? name : "", base, sizeof base);
    snprintf(out, (size_t)max, "%s", base);
}

#ifdef _WIN32
#include "file_win32.inc"
#else
#include "file_posix.inc"
#endif

/* ---- Finder info and dates in hidden sidecars ------------------------------------------- */
static int read_meta(const char *data_path, FileMeta *m) {
    memset(m, 0, sizeof *m);
    memcpy(m->info, "TEXT????", 8);
    char side[RT_PATH_MAX + 64];
    finder_sidecar_path(data_path, side, sizeof side);
    FILE *f = fopen(side, "rb");
    if (!f) return 0;
    uint8_t buf[32];
    memset(buf, 0, sizeof buf);
    size_t got = fread(buf, 1, sizeof buf, f);
    fclose(f);
    if (got >= 8) memcpy(m->info, buf, got >= 16 ? 16 : got);
    if (got >= 20) {
        m->cr = be32p(buf + 16);
        m->has_cr = m->cr != 0;
    }
    if (got >= 24) {
        m->md = be32p(buf + 20);
        m->has_md = m->md != 0;
    }
    if (got >= 25) m->locked = buf[24] != 0;
    return 1;
}

static void write_meta(const char *data_path, const FileMeta *m) {
    char side[RT_PATH_MAX + 64];
    finder_sidecar_path(data_path, side, sizeof side);
    uint8_t buf[32];
    memset(buf, 0, sizeof buf);
    memcpy(buf, m->info, 16);
    put32p(buf + 16, m->has_cr ? m->cr : 0);
    put32p(buf + 20, m->has_md ? m->md : 0);
    buf[24] = m->locked ? 1 : 0;
    FILE *f = fopen(side, "wb");
    if (!f) return;
    fwrite(buf, 1, sizeof buf, f);
    fclose(f);
}

static int get_meta(const char *path, FileMeta *m, PlatFsInfo *st_out) {
    PlatFsInfo st;
    int err = plat_fs_stat(path, &st);
    if (err != noErr) return err;
    read_meta(path, m);
    if (!m->has_cr) m->cr = st.crdate;
    if (!m->has_md) m->md = st.mddate;
    if (st_out) *st_out = st;
    return noErr;
}

static void remove_meta(const char *data_path) {
    char side[RT_PATH_MAX + 64];
    finder_sidecar_path(data_path, side, sizeof side);
    plat_fs_remove_file(side);
}

static void remove_forks(const char *data_path) {
    char side[RT_PATH_MAX + 64];
    host_resource_sidecar_path(data_path, side, sizeof side);
    if (plat_fs_stat(side, NULL) == noErr) plat_fs_remove_file(side);
    remove_meta(data_path);
}

static int err_from_errno(int e) {
    switch (e) {
    case ENOENT: return fnfErr;
    case ENOTDIR: return dirNFErr;
    case EACCES:
    case EPERM:
    case EROFS: return permErr;
    case EBUSY: return fBsyErr;
    case EEXIST: return dupFNErr;
    case ENOSPC: return dskFulErr;
    default: return ioErr;
    }
}

/* ---- open files ------------------------------------------------------------------------- */
/* The Mac opens an application's resource fork before starting it and leaves the reference number
 * in CurApRefNum. Programs measure or read their own file through it, to check that nothing altered
 * them, so it answers as an open, read-only file holding the embedded fork. */
static HostFile *app_file(void) {
    static HostFile f;
    if (!f.used) {
        f.used = 1;
        f.perm = 1;
        f.is_rsrc = 1;
        f.ref = APP_REF;
        f.vref = volumes[0].ref;
        f.image = rt_rsrc_fork;
        f.image_len = (long)(rt_rsrc_fork_end - rt_rsrc_fork);
        snprintf(f.name, sizeof f.name, "%.60s", rt_game.name);
    }
    return &f;
}

static HostFile *file_of(int16_t ref) {
    if (ref == APP_REF) return app_file();
    int i = ref - REF_BASE;
    if (i < 0 || i >= MAXFILES || !files[i].used) return NULL;
    return &files[i];
}

static int any_open(const char *data_path, int *data_open, int *rsrc_open, int16_t *first_ref) {
    int any = 0;
    if (data_open) *data_open = 0;
    if (rsrc_open) *rsrc_open = 0;
    if (first_ref) *first_ref = 0;
    for (int i = 0; i < MAXFILES; i++) {
        if (!files[i].used || !path_eq(files[i].data_path, data_path)) continue;
        any = 1;
        if (first_ref && !*first_ref) *first_ref = files[i].ref;
        if (files[i].is_rsrc) { if (rsrc_open) *rsrc_open = 1; }
        else { if (data_open) *data_open = 1; }
    }
    return any;
}

static HostFile *open_fork(int16_t vref, int32_t dirID, const char *name, int perm, int is_rsrc,
                           int16_t *ref_out, int16_t *err_out) {
    if (ref_out) *ref_out = 0;
    int vol = 0, exists = 0;
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int err = build_path_ex(vref, dirID, name, 0, full, sizeof full, parent, sizeof parent,
                            leaf, sizeof leaf, &exists, &vol, NULL);
    if (err != noErr) { if (err_out) *err_out = (int16_t)err; return NULL; }
    if (!exists) { if (err_out) *err_out = fnfErr; return NULL; }
    PlatFsInfo st;
    if (plat_fs_stat(full, &st) != noErr) { if (err_out) *err_out = fnfErr; return NULL; }
    if (st.is_dir) { if (err_out) *err_out = dirNFErr; return NULL; }

    int writable = perm == 0 || perm == 2 || perm == 3 || perm == 4;
    FileMeta m;
    get_meta(full, &m, NULL);
    if (m.locked && writable) { if (err_out) *err_out = permErr; return NULL; }
    /* Opening a second access path for exclusive write or an already-written fork fails with
     * opWrErr, returning the existing reference as System 7 does. */
    for (int i = 0; i < MAXFILES; i++) {
        if (!files[i].used || !path_eq(files[i].data_path, full) || files[i].is_rsrc != is_rsrc) continue;
        if (perm == 3 || ((perm == 2 || perm == 4) && files[i].writable)) {
            if (ref_out) *ref_out = files[i].ref;
            if (err_out) *err_out = opWrErr;
            return NULL;
        }
    }

    char rsrc[RT_PATH_MAX + 64];
    host_resource_sidecar_path(full, rsrc, sizeof rsrc);
    FILE *fp = NULL;
    if (!is_rsrc) {
        const char *mode = writable ? "r+b" : "rb";
        fp = fopen(full, mode);
        if (!fp && perm == 0) fp = fopen(full, "rb");
        if (!fp) { if (err_out) *err_out = err_from_errno(errno); return NULL; }
    } else {
        if (perm == 1) {
            fp = fopen(rsrc, "rb");
            /* an existing file's empty resource fork reads as zero bytes */
        } else {
            fp = fopen(rsrc, "r+b");
            if (!fp && errno != ENOENT) { if (err_out) *err_out = err_from_errno(errno); return NULL; }
            /* missing sidecar: a virtual empty resource fork; writes create it */
        }
    }

    int slot = -1;
    for (int i = 0; i < MAXFILES; i++)
        if (!files[i].used) { slot = i; break; }
    if (slot < 0) {
        if (fp) fclose(fp);
        if (err_out) *err_out = tmfoErr;
        return NULL;
    }
    HostFile *f = &files[slot];
    memset(f, 0, sizeof *f);
    f->used = 1;
    f->fp = fp;
    f->vol = vol;
    f->perm = perm;
    f->is_rsrc = is_rsrc;
    f->writable = writable;
    f->vref = (int16_t)volumes[vol].ref;
    f->ref = (int16_t)(REF_BASE + slot);
    f->file_id = id_for_path(vol, full, 0, 1);
    snprintf(f->name, sizeof f->name, "%s", rt_path_base(full));
    snprintf(f->data_path, sizeof f->data_path, "%s", full);
    snprintf(f->rsrc_path, sizeof f->rsrc_path, "%s", rsrc);
    snprintf(f->open_path, sizeof f->open_path, "%s", is_rsrc ? rsrc : full);
    if (ref_out) *ref_out = f->ref;
    if (err_out) *err_out = noErr;
    return f;
}

static void close_fork(HostFile *f) {
    if (!f || f->image) return;
    if (f->fp) fclose(f->fp);
    f->fp = NULL;
    f->used = 0;
}

static int open_result_pb(uint32_t pb, int16_t vref, int32_t dirID, const char *name, int fork) {
    int16_t ref = 0, err = noErr;
    open_fork(vref, dirID, name, (int)RD8(pb + IO_PERMSSN), fork, &ref, &err);
    WR16(pb + IO_REFNUM, (uint16_t)ref);
    WR16(pb + IO_RESULT, (uint16_t)err);
    D(0) = (uint32_t)(int32_t)err;
    return err;
}

static int do_seek(HostFile *f, int mode, int32_t off) {
    if (!f) return rfNumErr;
    if (mode == 0) return noErr;
    if (!f->fp) {
        long np = mode == 1 ? off : mode == 3 ? f->pos + off : f->image_len + off;
        if (np < 0) return posErr;
        f->pos = np;
        return noErr;
    }
    long base = 0;
    if (mode == 2) {
        if (fseek(f->fp, 0, SEEK_END) != 0) return ioErr;
        base = ftell(f->fp);
        if (base < 0) return ioErr;
    } else if (mode == 3) {
        base = ftell(f->fp);
        if (base < 0) return ioErr;
    }
    long target = (mode == 1 ? 0 : base) + (long)off;
    if (target < 0) return posErr;
    if (fseek(f->fp, target, SEEK_SET) != 0) return ioErr;
    f->io_state = 0;
    return noErr;
}

/* C update streams need a positioning operation when input changes to output, and a flush plus
 * positioning when output changes to input. The Mac File Manager has no such rule, so keep the
 * direction of the last operation and insert the required transition here. */
static void stream_direction(HostFile *f, int writing) {
    if (!f || !f->fp) return;
    if (writing && f->io_state == 1) {
        fseek(f->fp, 0, SEEK_CUR);
    } else if (!writing && f->io_state == 2) {
        fflush(f->fp);
        fseek(f->fp, 0, SEEK_CUR);
    }
}

static long do_tell(HostFile *f) {
    if (!f) return 0;
    if (!f->fp) return f->pos;
    long p = ftell(f->fp);
    return p < 0 ? 0 : p;
}

static int16_t do_read(HostFile *f, uint32_t want, uint32_t buf, uint16_t mode, uint32_t *got_out) {
    if (!f) return rfNumErr;
    stream_direction(f, 0);
    buf &= ADDR_MASK;
    uint32_t got = 0;
    int io_error = 0;
    int nl_mode = (mode & 0x80) != 0;
    uint8_t nl = (uint8_t)(mode >> 8);
    if (!f->fp) {
        while (got < want && f->pos < f->image_len) {
            uint8_t b = f->image[f->pos++];
            mem[buf + got++] = b;
            if (nl_mode && b == nl) { *got_out = got; return noErr; }
        }
        *got_out = got;
        return got < want ? eofErr : noErr;
    }
    if (nl_mode) {
        while (got < want) {
            uint8_t b = 0;
            size_t n = fread(&b, 1, 1, f->fp);
            if (n == 0) { if (ferror(f->fp)) io_error = 1; break; }
            mem[buf + got] = b;
            got++;
            if (b == nl) break;
        }
    } else if (want) {
        size_t n = fread(mem + buf, 1, want, f->fp);
        got = (uint32_t)n;
        if (n < want && ferror(f->fp)) io_error = 1;
    }
    *got_out = got;
    f->io_state = 1;
    if (io_error) return ioErr;
    int hit_nl = nl_mode && got > 0 && mem[buf + got - 1] == nl;
    return (got < want && !hit_nl) ? eofErr : noErr;
}

static int16_t do_write(HostFile *f, uint32_t want, uint32_t buf, uint32_t *put_out) {
    *put_out = 0;
    if (!f) return rfNumErr;
    if (!f->writable) return wrPermErr;
    if (!f->fp && f->is_rsrc) {
        f->fp = fopen(f->rsrc_path, "w+b");
        if (f->fp && f->pos) fseek(f->fp, f->pos, SEEK_SET);
    }
    if (!f->fp) return wrPermErr;
    stream_direction(f, 1);
    buf &= ADDR_MASK;
    size_t n = want ? fwrite(mem + buf, 1, want, f->fp) : 0;
    *put_out = (uint32_t)n;
    f->io_state = 2;
    if (n < want) return dskFulErr;
    return noErr;
}

static int16_t do_get_eof(HostFile *f, int32_t *eofp) {
    if (!f) return rfNumErr;
    if (!f->fp) { *eofp = (int32_t)f->image_len; return noErr; }
    long cur = ftell(f->fp);
    if (fseek(f->fp, 0, SEEK_END) != 0) return ioErr;
    long end = ftell(f->fp);
    if (fseek(f->fp, cur, SEEK_SET) == 0) f->io_state = 0;
    if (end < 0) return ioErr;
    *eofp = (int32_t)end;
    return noErr;
}

static int16_t do_set_eof(HostFile *f, int32_t size) {
    if (!f) return rfNumErr;
    if (!f->writable) return wrPermErr;
    if (size < 0) return paramErr;
    if (!f->fp && f->is_rsrc) {
        f->fp = fopen(f->rsrc_path, "w+b");
        if (!f->fp) return ioErr;
    }
    if (!f->fp) return ioErr;
    long cur = ftell(f->fp);
    int err = plat_fs_chsize(f->fp, (uint64_t)size);
    if (cur >= 0 && fseek(f->fp, cur, SEEK_SET) == 0) f->io_state = 0;
    return (int16_t)err;
}

static int16_t do_get_fpos(HostFile *f, int32_t *posp) {
    if (!f) return rfNumErr;
    *posp = (int32_t)do_tell(f);
    return noErr;
}

/* ---- Catalog metadata ------------------------------------------------------------------- */
typedef struct {
    int n;
    int include_dirs;
    char names[MAXLIST][256];
    int is_dir[MAXLIST];
} DirList;

static int list_cb(const char *name, int is_dir, void *ctxv) {
    DirList *l = (DirList *)ctxv;
    if (is_sidecar_name(name)) return 0;
    if (!l->include_dirs && is_dir) return 0;
    if (l->n >= MAXLIST) return 1;
    snprintf(l->names[l->n], sizeof l->names[l->n], "%s", name);
    l->is_dir[l->n] = is_dir;
    l->n++;
    return 0;
}

static int list_dir(const char *path, int include_dirs, DirList *out) {
    memset(out, 0, sizeof *out);
    out->include_dirs = include_dirs;
    int err = plat_fs_read_dir(path, list_cb, out);
    if (err != noErr) return err;
    /* Sort parallel arrays together through a temporary index array. */
    int idx[MAXLIST];
    for (int i = 0; i < out->n; i++) idx[i] = i;
    for (int i = 1; i < out->n; i++) {
        int key = idx[i], j = i - 1;
        while (j >= 0) {
            int c = rt_stricmp(out->names[idx[j]], out->names[key]);
            if (!c) c = strcmp(out->names[idx[j]], out->names[key]);
            if (c <= 0) break;
            idx[j + 1] = idx[j];
            j--;
        }
        idx[j + 1] = key;
    }
    DirList sorted = *out;
    sorted.n = out->n;
    for (int i = 0; i < out->n; i++) {
        snprintf(sorted.names[i], sizeof sorted.names[i], "%s", out->names[idx[i]]);
        sorted.is_dir[i] = out->is_dir[idx[i]];
    }
    *out = sorted;
    return noErr;
}

static void fill_catalog_record(uint32_t pb, int vol, const char *path, int is_dir, int set_name,
                                const char *name_override) {
    PlatFsInfo st;
    if (plat_fs_stat(path, &st) != noErr) return;
    FileMeta m;
    memset(&m, 0, sizeof m);
    get_meta(path, &m, NULL);
    int data_open = 0, rsrc_open = 0;
    int16_t open_ref = 0;
    int any = is_dir ? 0 : any_open(path, &data_open, &rsrc_open, &open_ref);
    char parent[RT_PATH_MAX], leaf[256];
    path_parent_leaf(path, parent, sizeof parent, leaf, sizeof leaf);
    const char *shown = name_override ? name_override : leaf;
    uint32_t node_id = id_for_path(vol, path, is_dir, 1);
    uint32_t parent_id = id_for_path(vol, parent, 1, 1);

    if (set_name) {
        uint32_t np = RD32(pb + IO_NAMEPTR);
        if (np) c_to_pstr(shown, np);
    }
    if (is_dir) {
        WR16(pb + IO_REFNUM, 0);
        WR8(pb + IO_FLATTRIB, (uint32_t)(0x10 | (m.locked ? 1 : 0)));
        WR8(pb + 31, 0);
        for (int i = 0; i < 16; i++) WR8(pb + IO_FLFNDRINFO + (uint32_t)i, m.info[i]);
        WR32(pb + IO_DIRID, node_id);
        DirList dl;
        int entries = 0;
        if (list_dir(path, 1, &dl) == noErr) entries = dl.n;
        WR16(pb + 52, (uint16_t)entries);
        for (int i = 54; i < 72; i++) WR8(pb + (uint32_t)i, 0);
        WR32(pb + 72, m.cr);
        WR32(pb + 76, m.md);
        WR32(pb + 80, 0);
        for (int i = 0; i < 16; i++) WR8(pb + 84 + (uint32_t)i, 0);
        WR32(pb + 100, parent_id);
        return;
    }

    PlatFsInfo rst;
    char rsrc[RT_PATH_MAX + 64];
    host_resource_sidecar_path(path, rsrc, sizeof rsrc);
    uint32_t rsize = 0;
    if (plat_fs_stat(rsrc, &rst) == noErr) rsize = (uint32_t)rst.size;
    WR16(pb + IO_REFNUM, (uint16_t)open_ref);
    int attrs = 0;
    if (m.locked) attrs |= 0x01;
    if (rsrc_open) attrs |= 0x04;
    if (data_open) attrs |= 0x08;
    if (any) attrs |= 0x80;
    WR8(pb + IO_FLATTRIB, (uint32_t)attrs);
    WR8(pb + 31, 0);
    for (int i = 0; i < 16; i++) WR8(pb + IO_FLFNDRINFO + (uint32_t)i, m.info[i]);
    WR32(pb + IO_DIRID, node_id);
    int32_t dsize = (int32_t)st.size;
    WR16(pb + IO_FLSTBLK, dsize ? 1 : 0);
    WR32(pb + IO_FLLGLEN, (uint32_t)dsize);
    WR32(pb + IO_FLPYLEN, ((uint32_t)dsize + 511u) & ~511u);
    WR16(pb + IO_FLRSTBLK, rsize ? 1 : 0);
    WR32(pb + IO_FLRLGLEN, rsize);
    WR32(pb + IO_FLRPYLEN, (rsize + 511u) & ~511u);
    WR32(pb + IO_FLCRDAT, m.cr);
    WR32(pb + IO_FLMDDAT, m.md);
    WR32(pb + IO_FLBKDAT, 0);
    for (int i = 0; i < 16; i++) WR8(pb + IO_FLXFNDRINFO + (uint32_t)i, 0);
    WR32(pb + IO_FLPARID, parent_id);
    WR32(pb + IO_FLCLPSIZ, 512);
}

static void fill_fileparam(uint32_t pb, int vol, const char *path, int set_name,
                           const char *name_override) {
    PlatFsInfo st;
    if (plat_fs_stat(path, &st) != noErr) return;
    FileMeta m;
    memset(&m, 0, sizeof m);
    get_meta(path, &m, NULL);
    int data_open = 0, rsrc_open = 0;
    int16_t open_ref = 0;
    int any = any_open(path, &data_open, &rsrc_open, &open_ref);
    char parent[RT_PATH_MAX], leaf[256];
    path_parent_leaf(path, parent, sizeof parent, leaf, sizeof leaf);
    uint32_t node_id = id_for_path(vol, path, 0, 1);
    if (set_name) {
        uint32_t np = RD32(pb + IO_NAMEPTR);
        if (np) c_to_pstr(name_override ? name_override : leaf, np);
    }
    PlatFsInfo rst;
    char rsrc[RT_PATH_MAX + 64];
    host_resource_sidecar_path(path, rsrc, sizeof rsrc);
    uint32_t rsize = 0;
    if (plat_fs_stat(rsrc, &rst) == noErr) rsize = (uint32_t)rst.size;
    WR16(pb + IO_REFNUM, (uint16_t)open_ref);
    int attrs = 0;
    if (m.locked) attrs |= 0x01;
    if (rsrc_open) attrs |= 0x04;
    if (data_open) attrs |= 0x08;
    if (any) attrs |= 0x80;
    WR8(pb + IO_FLATTRIB, (uint32_t)attrs);
    WR8(pb + 31, 0);
    for (int i = 0; i < 16; i++) WR8(pb + IO_FLFNDRINFO + (uint32_t)i, m.info[i]);
    WR32(pb + IO_FLNUM, node_id);
    int32_t dsize = (int32_t)st.size;
    WR16(pb + IO_FLSTBLK, dsize ? 1 : 0);
    WR32(pb + IO_FLLGLEN, (uint32_t)dsize);
    WR32(pb + IO_FLPYLEN, ((uint32_t)dsize + 511u) & ~511u);
    WR16(pb + IO_FLRSTBLK, rsize ? 1 : 0);
    WR32(pb + IO_FLRLGLEN, rsize);
    WR32(pb + IO_FLRPYLEN, (rsize + 511u) & ~511u);
    WR32(pb + IO_FLCRDAT, m.cr);
    WR32(pb + IO_FLMDDAT, m.md);
}

static void finish_pb(uint32_t pb, int16_t err) {
    WR16(pb + IO_RESULT, (uint16_t)err);
    D(0) = (uint32_t)(int32_t)err;
}

/* ---- create / delete / rename ----------------------------------------------------------- */
static int16_t do_create_file(int16_t vref, int32_t dirID, const char *name, const uint8_t *info16,
                              int create_resfile, int16_t *out_ref) {
    if (out_ref) *out_ref = 0;
    if (!name || !*name) return bdNamErr;
    int vol = 0, exists = 0;
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int err = build_path_ex(vref, dirID, name, 1, full, sizeof full, parent, sizeof parent,
                            leaf, sizeof leaf, &exists, &vol, NULL);
    if (err != noErr) return (int16_t)err;
    if (exists) return dupFNErr;
    FILE *f = fopen(full, "wb");
    if (!f) return (int16_t)err_from_errno(errno);
    fclose(f);
    FileMeta m;
    memset(&m, 0, sizeof m);
    if (info16) memcpy(m.info, info16, 16);
    m.cr = m.md = mac_now();
    m.has_cr = m.has_md = 1;
    write_meta(full, &m);
    id_for_path(vol, full, 0, 1);
    if (create_resfile) {
        char side[RT_PATH_MAX + 64];
        host_resource_sidecar_path(full, side, sizeof side);
        int rerr = rsrc_create_path(side);
        if (rerr != noErr) {
            plat_fs_remove_file(full);
            remove_meta(full);
            return (int16_t)rerr;
        }
    }
    if (out_ref) *out_ref = 0;
    return noErr;
}

static int16_t do_create_dir(int16_t vref, int32_t dirID, const char *name, uint32_t *created_id) {
    if (created_id) *created_id = 0;
    if (!name || !*name) return bdNamErr;
    int vol = 0, exists = 0;
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int err = build_path_ex(vref, dirID, name, 1, full, sizeof full, parent, sizeof parent,
                            leaf, sizeof leaf, &exists, &vol, NULL);
    if (err != noErr) return (int16_t)err;
    if (exists) return dupFNErr;
    int merr = plat_fs_mkdir(full);
    if (merr != noErr) return (int16_t)merr;
    FileMeta m;
    memset(&m, 0, sizeof m);
    m.cr = m.md = mac_now();
    m.has_cr = m.has_md = 1;
    write_meta(full, &m);
    uint32_t id = id_for_path(vol, full, 1, 1);
    if (created_id) *created_id = id;
    return noErr;
}

static int wd_references(const char *path) {
    for (int i = 0; i < MAXWD; i++)
        if (wds[i].used && path_eq(wds[i].path, path)) return 1;
    return 0;
}

static int16_t do_delete(int16_t vref, int32_t dirID, const char *name) {
    if (!name || !*name) return paramErr;
    int vol = 0, exists = 0;
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int err = build_path_ex(vref, dirID, name, 0, full, sizeof full, parent, sizeof parent,
                            leaf, sizeof leaf, &exists, &vol, NULL);
    if (err != noErr) return (int16_t)err;
    if (!exists) return fnfErr;
    PlatFsInfo st;
    if (plat_fs_stat(full, &st) != noErr) return fnfErr;
    FileMeta m;
    get_meta(full, &m, NULL);
    if (m.locked) return fLckdErr;
    if (st.is_dir) {
        const char *root = volume_root_path(vol);
        if (root && path_eq(full, root)) return fBsyErr;
        if (wd_references(full)) return fBsyErr;
        DirList dl;
        if (list_dir(full, 1, &dl) != noErr) return ioErr;
        if (dl.n > 0) return fBsyErr;
        int r = plat_fs_remove_dir(full);
        if (r != noErr) return (int16_t)r;
        remove_meta(full);
        id_remove_prefix(vol, full);
        return noErr;
    }
    if (any_open(full, NULL, NULL, NULL)) return fBsyErr;
    int r = plat_fs_remove_file(full);
    if (r != noErr) return (int16_t)r;
    remove_forks(full);
    id_remove_prefix(vol, full);
    return noErr;
}

static int ends_with_colon_sep(const char *name, char *leaf, int max) {
    if (!name) { leaf[0] = 0; return 0; }
    const char *colon = strrchr(name, ':');
    const char *src = colon ? colon + 1 : name;
    snprintf(leaf, (size_t)max, "%s", src);
    return 1;
}

static void update_open_paths(const char *oldp, const char *newp, int is_dir) {
    size_t oldn = strlen(oldp);
    for (int i = 0; i < MAXFILES; i++) {
        if (!files[i].used) continue;
        int match = path_eq(files[i].data_path, oldp) ||
                    (is_dir && path_has_prefix(files[i].data_path, oldp));
        if (!match) continue;
        char tail[RT_PATH_MAX];
        snprintf(tail, sizeof tail, "%s", files[i].data_path + oldn);
        char nd[RT_PATH_MAX];
        snprintf(nd, sizeof nd, "%s%s", newp, tail);
        snprintf(files[i].data_path, sizeof files[i].data_path, "%s", nd);
        snprintf(files[i].name, sizeof files[i].name, "%s", rt_path_base(nd));
        host_resource_sidecar_path(nd, files[i].rsrc_path, sizeof files[i].rsrc_path);
        if (files[i].is_rsrc && files[i].fp) {
            /* keep the already-open stream; the path is updated for FCB reporting */
        }
        snprintf(files[i].open_path, sizeof files[i].open_path, "%s",
                 files[i].is_rsrc ? files[i].rsrc_path : files[i].data_path);
    }
}

static void rename_forks(const char *oldp, const char *newp) {
    char os[RT_PATH_MAX + 64], ns[RT_PATH_MAX + 64];
    host_resource_sidecar_path(oldp, os, sizeof os);
    host_resource_sidecar_path(newp, ns, sizeof ns);
    if (plat_fs_stat(os, NULL) == noErr) plat_fs_rename(os, ns);
    finder_sidecar_path(oldp, os, sizeof os);
    finder_sidecar_path(newp, ns, sizeof ns);
    if (plat_fs_stat(os, NULL) == noErr) plat_fs_rename(os, ns);
}

static void update_wd_paths(const char *oldp, const char *newp) {
    size_t oldn = strlen(oldp);
    for (int i = 0; i < MAXWD; i++) {
        if (!wds[i].used || !path_has_prefix(wds[i].path, oldp)) continue;
        char tail[RT_PATH_MAX];
        snprintf(tail, sizeof tail, "%s", wds[i].path + oldn);
        char np[RT_PATH_MAX];
        snprintf(np, sizeof np, "%s%s", newp, tail);
        snprintf(wds[i].path, sizeof wds[i].path, "%s", np);
    }
    if (default_dir[0] && path_has_prefix(default_dir, oldp)) {
        char tail[RT_PATH_MAX];
        snprintf(tail, sizeof tail, "%s", default_dir + oldn);
        char np[RT_PATH_MAX];
        snprintf(np, sizeof np, "%s%s", newp, tail);
        snprintf(default_dir, sizeof default_dir, "%s", np);
    }
}

static int16_t do_rename(int16_t vref, int32_t dirID, const char *oldname, const char *newname) {
    if (!newname || !*newname) return bdNamErr;
    char newleaf[256];
    ends_with_colon_sep(newname, newleaf, sizeof newleaf);
    clean_component(newleaf, newleaf, sizeof newleaf);
    if (!newleaf[0]) return bdNamErr;

    if (!oldname || !*oldname) {
        /* rename a volume by reference */
        int vi = volume_find_ref(vref);
        if (vi < 0) return nsvErr;
        snprintf(volumes[vi].name, sizeof volumes[vi].name, "%.63s", newleaf);
        return noErr;
    }

    int vol = 0, exists = 0;
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int err = build_path_ex(vref, dirID, oldname, 0, full, sizeof full, parent, sizeof parent,
                            leaf, sizeof leaf, &exists, &vol, NULL);
    if (err != noErr) return (int16_t)err;
    if (!exists) {
        int vi = volume_find_name(oldname);
        if (vi < 0) return fnfErr;
        snprintf(volumes[vi].name, sizeof volumes[vi].name, "%.63s", newleaf);
        return noErr;
    }
    PlatFsInfo st;
    if (plat_fs_stat(full, &st) != noErr) return fnfErr;
    FileMeta m;
    get_meta(full, &m, NULL);
    if (m.locked) return fLckdErr;
    const char *root = volume_root_path(vol);
    if (st.is_dir && root && path_eq(full, root)) {
        snprintf(volumes[vol].name, sizeof volumes[vol].name, "%.63s", newleaf);
        return noErr;
    }
    char dest[RT_PATH_MAX];
    path_join(parent, newleaf, dest, sizeof dest);
    char actual[RT_PATH_MAX];
    if (resolve_existing(dest, actual, sizeof actual) && !path_eq(actual, full)) return dupFNErr;
    if (path_eq(full, dest)) return noErr;
    int r = plat_fs_rename(full, dest);
    if (r != noErr) return (int16_t)r;
    rename_forks(full, dest);
    update_open_paths(full, dest, st.is_dir);
    id_rename_prefix(vol, full, dest);
    if (st.is_dir) update_wd_paths(full, dest);
    return noErr;
}

static int16_t do_catmove(int16_t vref, int32_t dirID, const char *oldname, int32_t newDirID,
                          const char *newname) {
    if (!oldname || !*oldname || !newname || !*newname) return paramErr;
    int vol = 0, exists = 0;
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int err = build_path_ex(vref, dirID, oldname, 0, full, sizeof full, parent, sizeof parent,
                            leaf, sizeof leaf, &exists, &vol, NULL);
    if (err != noErr) return (int16_t)err;
    if (!exists) return fnfErr;
    char newparent[RT_PATH_MAX];
    uint32_t parent_id = 2;
    err = build_path_ex(vref, newDirID, "", 0, newparent, sizeof newparent, parent, sizeof parent,
                        leaf, sizeof leaf, &exists, &vol, &parent_id);
    (void)parent_id;
    if (err != noErr) return (int16_t)err;
    char newleaf[256];
    ends_with_colon_sep(newname, newleaf, sizeof newleaf);
    clean_component(newleaf, newleaf, sizeof newleaf);
    if (!newleaf[0]) return bdNamErr;
    if (path_eq(parent, newparent)) return do_rename(vref, dirID, oldname, newleaf);
    PlatFsInfo st;
    if (plat_fs_stat(full, &st) != noErr) return fnfErr;
    FileMeta m;
    get_meta(full, &m, NULL);
    if (m.locked) return fLckdErr;
    if (st.is_dir && path_has_prefix(newparent, full)) return badMovErr;
    char dest[RT_PATH_MAX], actual[RT_PATH_MAX];
    path_join(newparent, newleaf, dest, sizeof dest);
    if (resolve_existing(dest, actual, sizeof actual)) return dupFNErr;
    int r = plat_fs_rename(full, dest);
    if (r != noErr) return (int16_t)r;
    rename_forks(full, dest);
    update_open_paths(full, dest, st.is_dir);
    id_rename_prefix(vol, full, dest);
    if (st.is_dir) update_wd_paths(full, dest);
    return noErr;
}

static int16_t do_exchange_files(int16_t vref, int32_t dirID1, const char *n1,
                                 int16_t vref2, int32_t dirID2, const char *n2) {
    char a[RT_PATH_MAX], b[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int x1 = 0, x2 = 0, v1 = 0, v2 = 0;
    int err1 = build_path_ex(vref, dirID1, n1, 0, a, sizeof a, parent, sizeof parent, leaf, sizeof leaf,
                             &x1, &v1, NULL);
    int err2 = build_path_ex(vref2, dirID2, n2, 0, b, sizeof b, parent, sizeof parent, leaf, sizeof leaf,
                             &x2, &v2, NULL);
    if (err1) return (int16_t)err1;
    if (err2) return (int16_t)err2;
    if (!x1 || !x2) return fnfErr;
    if (v1 != v2) return -1303; /* diffVolErr */
    if (path_eq(a, b)) return noErr;
    if (any_open(a, NULL, NULL, NULL) || any_open(b, NULL, NULL, NULL)) return fBsyErr;
    char tmp[RT_PATH_MAX], rs1[RT_PATH_MAX + 64], rs2[RT_PATH_MAX + 64];
    snprintf(tmp, sizeof tmp, "%s.exchange", a);
    if (plat_fs_rename(a, tmp) != noErr) return ioErr;
    if (plat_fs_rename(b, a) != noErr) { plat_fs_rename(tmp, a); return ioErr; }
    if (plat_fs_rename(tmp, b) != noErr) return ioErr;
    host_resource_sidecar_path(a, rs1, sizeof rs1);
    host_resource_sidecar_path(b, rs2, sizeof rs2);
    int have1 = plat_fs_stat(rs1, NULL) == noErr;
    int have2 = plat_fs_stat(rs2, NULL) == noErr;
    if (have1 || have2) {
        char tr[RT_PATH_MAX + 64];
        snprintf(tr, sizeof tr, "%s.exchange", rs1);
        if (have1) plat_fs_rename(rs1, tr);
        if (have2) plat_fs_rename(rs2, rs1);
        if (have1) plat_fs_rename(tr, rs2);
    }
    return noErr;
}

/* ---- volume information ----------------------------------------------------------------- */
static void fill_volume_info(uint32_t pb, int hfs, int vi) {
    const char *root = volume_root_path(vi);
    PlatFsInfo st;
    if (root) plat_fs_stat(root, &st); else memset(&st, 0, sizeof st);
    int nfiles = 0;
    if (root) {
        DirList dl;
        if (list_dir(root, 1, &dl) == noErr) nfiles = dl.n;
    }
    uint32_t np = RD32(pb + IO_NAMEPTR);
    if (np) c_to_pstr(volumes[vi].name, np);
    WR16(pb + IO_VREFNUM, (uint16_t)volumes[vi].ref);
    WR16(pb + 24, 0);
    WR32(pb + 26, 0);
    int volindex = 1;
    for (int i = 0; i < vi; i++)
        if (volumes[i].used && volumes[i].mounted) volindex++;
    WR16(pb + IO_VOLINDEX, (uint16_t)volindex);
    WR32(pb + IO_VOLCRDATE, volumes[vi].crdate ? volumes[vi].crdate : st.crdate);
    WR32(pb + IO_VOLLSMOD, st.mddate);
    uint16_t atrb = 0;
    if (volumes[vi].ref == default_vref || (default_vref == -1 && volumes[vi].is_default)) atrb |= 0x20;
    for (int i = 0; i < MAXFILES; i++)
        if (files[i].used && files[i].vol == vi) { atrb |= 0x40; break; }
    WR16(pb + IO_VOLATRB, atrb);
    WR16(pb + IO_VOLNMFLS, (uint16_t)nfiles);
    WR16(pb + IO_VOLBITMAP, 0);
    WR16(pb + IO_VOLALLOCPTR, 0);
    WR16(pb + IO_VOLNMALBLKS, 2048);
    WR32(pb + IO_VOLALBLKSIZ, 512);
    WR32(pb + IO_VOLCLPSIZ, 1024);
    WR16(pb + IO_VOLALBLST, 0);
    WR32(pb + IO_VOLNXTID, next_id);
    WR16(pb + IO_VOLFRBLK, 1024);
    if (hfs) {
        WR16(pb + IO_VOLSIGWORD, 0x4244);
        WR16(pb + IO_VOLDRVINFO, 0);
        WR16(pb + IO_VOLDREFNUM, 0);
        WR16(pb + IO_VOLFSID, 0);
        WR32(pb + IO_VOLBKUP, 0);
        WR16(pb + IO_VOLSEQNUM, 0);
        WR32(pb + IO_VOLWRCNT, 0);
        WR32(pb + IO_VOLFILCNT, 0);
        WR32(pb + IO_VOLDIRCNT, 0);
        for (int i = 0; i < 8; i++) WR32(pb + IO_VOLFNDRINFO + (uint32_t)i * 4, 0);
    }
}

static int volume_from_pb(uint32_t pb, int *by_name) {
    const char *root = plat_data_dir();
    (void)root;
    uint32_t np = RD32(pb + IO_NAMEPTR);
    int16_t vref = (int16_t)RD16(pb + IO_VREFNUM);
    if (by_name) *by_name = 0;
    int vi = -1;
    if (np) {
        char name[256];
        pstr_to_c(np, name, sizeof name);
        if (name[0]) {
            vi = volume_find_name(name);
            if (vi >= 0 && !volumes[vi].mounted) vi = -1;
            else if (vi >= 0 && by_name) *by_name = 1;
        }
    }
    if (vi < 0 && vref != 0) {
        if (vref <= -100) {
            WorkDir *w = wd_of(vref);
            if (w && volumes[w->vol].mounted) vi = w->vol;
        } else {
            vi = volume_find_ref(vref);
            if (vi >= 0 && !volumes[vi].mounted) vi = -1;
        }
    }
    if (vi < 0 && np && RD8(np) == 0 && vref == 0) vi = volume_find_ref(default_vref);
    if (vi < 0 && vref == 0 && default_is_wd) {
        WorkDir *w = wd_of(default_vref);
        if (w) vi = w->vol;
    }
    if (vi < 0 && vref == 0 && (!np || RD8(np) == 0)) {
        int index = (int16_t)RD16(pb + IO_VOLINDEX);
        if (index > 0) {
            int seen = 0;
            for (int i = 0; i < MAXVOLS; i++)
                if (volumes[i].used && volumes[i].mounted && ++seen == index) { vi = i; break; }
        }
    }
    if (vi < 0) {
        /* fall back to the default volume when no name/ref selected one */
        int vf = default_is_wd && wd_of(default_vref) ? wd_of(default_vref)->vol : volume_find_ref(default_vref);
        if (vref == 0 && !np && vf >= 0 && volumes[vf].mounted) vi = vf;
    }
    if (vi >= 0 && (!volumes[vi].used || !volumes[vi].mounted)) return -1;
    return vi;
}

/* ---- trap handlers: basic file I/O ------------------------------------------------------ */
void t_Open(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    char name[256];
    pstr_to_c(RD32(pb + IO_NAMEPTR), name, sizeof name);
    open_result_pb(pb, (int16_t)RD16(pb + IO_VREFNUM), 0, name, 0);
}

void t_Close(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    HostFile *f = file_of((int16_t)RD16(pb + IO_REFNUM));
    if (!f) { finish_pb(pb, rfNumErr); return; }
    close_fork(f);
    finish_pb(pb, noErr);
}

static void read_pb_common(uint32_t pb) {
    HostFile *f = file_of((int16_t)RD16(pb + IO_REFNUM));
    if (!f) { finish_pb(pb, rfNumErr); return; }
    uint16_t mode = (uint16_t)RD16(pb + IO_POSMODE);
    int16_t perr = (int16_t)do_seek(f, mode & 3, (int32_t)RD32(pb + IO_POSOFFSET));
    if (perr != noErr) { finish_pb(pb, perr); return; }
    uint32_t got = 0;
    int16_t err = do_read(f, RD32(pb + IO_REQCOUNT), RD32(pb + IO_BUFFER), mode, &got);
    WR32(pb + IO_ACTCOUNT, got);
    WR32(pb + IO_POSOFFSET, (uint32_t)do_tell(f));
    finish_pb(pb, err);
}

void t_Read(uint32_t op) {
    (void)op;
    sync_env();
    read_pb_common(A(0));
}

static void write_pb_common(uint32_t pb) {
    HostFile *f = file_of((int16_t)RD16(pb + IO_REFNUM));
    if (!f) { finish_pb(pb, rfNumErr); return; }
    uint16_t mode = (uint16_t)RD16(pb + IO_POSMODE);
    int16_t perr = (int16_t)do_seek(f, mode & 3, (int32_t)RD32(pb + IO_POSOFFSET));
    if (perr != noErr) { finish_pb(pb, perr); return; }
    uint32_t put = 0;
    int16_t err = do_write(f, RD32(pb + IO_REQCOUNT), RD32(pb + IO_BUFFER), &put);
    WR32(pb + IO_ACTCOUNT, put);
    WR32(pb + IO_POSOFFSET, (uint32_t)do_tell(f));
    finish_pb(pb, err);
}

void t_Write(uint32_t op) {
    (void)op;
    sync_env();
    write_pb_common(A(0));
}

void t_Create(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    char name[256];
    pstr_to_c(RD32(pb + IO_NAMEPTR), name, sizeof name);
    uint8_t info[16];
    for (int i = 0; i < 16; i++) info[i] = (uint8_t)RD8(pb + IO_FLFNDRINFO + (uint32_t)i);
    int16_t err = do_create_file((int16_t)RD16(pb + IO_VREFNUM), 0, name, info, 0, NULL);
    finish_pb(pb, err);
}

void t_Delete(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    char name[256];
    pstr_to_c(RD32(pb + IO_NAMEPTR), name, sizeof name);
    finish_pb(pb, do_delete((int16_t)RD16(pb + IO_VREFNUM), 0, name));
}

void t_OpenRF(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    if (!pb) { D(0) = (uint32_t)(int32_t)fnfErr; return; }
    WR16(pb + IO_REFNUM, 0);
    char name[256];
    pstr_to_c(RD32(pb + IO_NAMEPTR), name, sizeof name);
    if (!name[0]) { finish_pb(pb, fnfErr); return; }
    open_result_pb(pb, (int16_t)RD16(pb + IO_VREFNUM), 0, name, 1);
}

void t_Rename(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    char oldn[256], newn[256];
    pstr_to_c(RD32(pb + IO_NAMEPTR), oldn, sizeof oldn);
    pstr_to_c(RD32(pb + IO_MISC), newn, sizeof newn);
    finish_pb(pb, do_rename((int16_t)RD16(pb + IO_VREFNUM), 0, oldn, newn));
}

void t_GetFileInfo(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    int16_t vref = (int16_t)RD16(pb + IO_VREFNUM);
    int16_t index = (int16_t)RD16(pb + IO_FDIRINDEX);
    int vol = 0;
    const char *base = NULL;
    int err = resolve_vol_base(vref, &vol, &base, NULL);
    if (err != noErr) { finish_pb(pb, (int16_t)err); return; }
    if (index > 0) {
        DirList dl;
        if (list_dir(base, 0, &dl) != noErr || index > dl.n) { finish_pb(pb, fnfErr); return; }
        char path[RT_PATH_MAX];
        path_join(base, dl.names[index - 1], path, sizeof path);
        fill_fileparam(pb, vol, path, 1, dl.names[index - 1]);
        finish_pb(pb, noErr);
        return;
    }
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int exists = 0;
    err = build_path_ex(vref, 0, "", 0, full, sizeof full, parent, sizeof parent, leaf, sizeof leaf,
                        &exists, &vol, NULL);
    char name[256];
    pstr_to_c(RD32(pb + IO_NAMEPTR), name, sizeof name);
    if (name[0]) {
        err = build_path_ex(vref, 0, name, 0, full, sizeof full, parent, sizeof parent, leaf, sizeof leaf,
                            &exists, &vol, NULL);
    }
    if (err != noErr) { finish_pb(pb, (int16_t)err); return; }
    if (!exists) { finish_pb(pb, fnfErr); return; }
    PlatFsInfo st;
    if (plat_fs_stat(full, &st) != noErr || st.is_dir) { finish_pb(pb, fnfErr); return; }
    fill_fileparam(pb, vol, full, 1, leaf);
    finish_pb(pb, noErr);
}

static int16_t set_meta_info_for(const char *full, const uint8_t info[16], int set_dates,
                                 uint32_t cr, uint32_t md) {
    FileMeta m;
    if (get_meta(full, &m, NULL) != noErr) return fnfErr;
    if (m.locked) return fLckdErr;
    if (info) memcpy(m.info, info, 16);
    if (set_dates) {
        if (cr) { m.cr = cr; m.has_cr = 1; }
        if (md) { m.md = md; m.has_md = 1; }
    }
    write_meta(full, &m);
    return noErr;
}

void t_SetFileInfo(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    char name[256];
    pstr_to_c(RD32(pb + IO_NAMEPTR), name, sizeof name);
    int16_t vref = (int16_t)RD16(pb + IO_VREFNUM);
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int exists = 0;
    int err = build_path_ex(vref, 0, name, 0, full, sizeof full, parent, sizeof parent, leaf, sizeof leaf,
                            &exists, NULL, NULL);
    if (err != noErr) { finish_pb(pb, (int16_t)err); return; }
    if (!exists) { finish_pb(pb, fnfErr); return; }
    uint8_t info[16];
    for (int i = 0; i < 16; i++) info[i] = (uint8_t)RD8(pb + IO_FLFNDRINFO + (uint32_t)i);
    uint32_t cr = RD32(pb + IO_FLCRDAT), md = RD32(pb + IO_FLMDDAT);
    finish_pb(pb, set_meta_info_for(full, info, 1, cr, md));
}

void t_GetEOF(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    HostFile *f = file_of((int16_t)RD16(pb + IO_REFNUM));
    if (!f) { finish_pb(pb, rfNumErr); return; }
    int32_t eof = 0;
    int16_t err = do_get_eof(f, &eof);
    WR32(pb + IO_MISC, (uint32_t)eof);
    finish_pb(pb, err);
}

void t_SetEOF(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    HostFile *f = file_of((int16_t)RD16(pb + IO_REFNUM));
    if (!f) { finish_pb(pb, rfNumErr); return; }
    finish_pb(pb, do_set_eof(f, (int32_t)RD32(pb + IO_MISC)));
}

static int16_t do_flush_volume(int vi) {
    if (vi < 0) return nsvErr;
    for (int i = 0; i < MAXFILES; i++)
        if (files[i].used && files[i].fp) fflush(files[i].fp);
    return noErr;
}

static int16_t do_get_vol(uint32_t nameptr, int16_t *out_vref) {
    int vi = default_is_wd && wd_of(default_vref) ? wd_of(default_vref)->vol : volume_find_ref(default_vref);
    if (vi < 0 || !volumes[vi].used || !volumes[vi].mounted) {
        int alt = -1;
        for (int i = 0; i < MAXVOLS; i++) if (volumes[i].used && volumes[i].mounted) { alt = i; break; }
        if (alt < 0) return nsvErr;
        default_vref = volumes[alt].ref;
        default_is_wd = 0;
        vi = alt;
    }
    if (nameptr) {
        if (default_is_wd && wd_of(default_vref)) {
            char p[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
            snprintf(p, sizeof p, "%s", wd_of(default_vref)->path);
            path_parent_leaf(p, parent, sizeof parent, leaf, sizeof leaf);
            c_to_pstr(leaf, nameptr);
        } else {
            c_to_pstr(volumes[vi].name, nameptr);
        }
    }
    if (out_vref) *out_vref = default_vref;
    return noErr;
}

static int16_t do_set_vol(const char *name, int16_t vref) {
    int vi = -1;
    if (name && *name) {
        vi = volume_find_name(name);
        if (vi >= 0 && !volumes[vi].mounted) vi = -1;
    } else if (vref <= -100) {
        WorkDir *w = wd_of(vref);
        if (w && volumes[w->vol].mounted) {
            default_vref = vref;
            default_is_wd = 1;
            snprintf(default_dir, sizeof default_dir, "%s", w->path);
            default_dir_id = w->dir_id;
            return noErr;
        }
    } else {
        vi = volume_find_ref(vref);
        if (vi >= 0 && !volumes[vi].mounted) vi = -1;
    }
    if (vi < 0) return nsvErr;
    default_vref = volumes[vi].ref;
    default_is_wd = 0;
    snprintf(default_dir, sizeof default_dir, "%s", volume_root_path(vi));
    default_dir_id = 2;
    return noErr;
}

void t_FlushVol(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    finish_pb(pb, do_flush_volume(volume_from_pb(pb, NULL)));
}

void t_GetVol(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    int16_t vref = 0;
    int16_t err = do_get_vol(RD32(pb + IO_NAMEPTR), &vref);
    if (err == noErr) WR16(pb + IO_VREFNUM, (uint16_t)vref);
    finish_pb(pb, err);
}

void t_SetVol(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    char name[256] = "";
    uint32_t np = RD32(pb + IO_NAMEPTR);
    if (np) pstr_to_c(np, name, sizeof name);
    finish_pb(pb, do_set_vol(name, (int16_t)RD16(pb + IO_VREFNUM)));
}

void t_GetVolInfo(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    int vi = volume_from_pb(pb, NULL);
    if (vi < 0) { finish_pb(pb, nsvErr); return; }
    fill_volume_info(pb, 0, vi);
    finish_pb(pb, noErr);
}

void file_set_volume(int16_t vref) {
    sync_env();
    if (vref == 0 || vref == -1) { default_vref = -1; default_is_wd = 0; }
    else if (vref <= -100) {
        WorkDir *w = wd_of(vref);
        if (w) { default_vref = vref; default_is_wd = 1; snprintf(default_dir, sizeof default_dir, "%s", w->path); default_dir_id = w->dir_id; }
    } else if (volume_find_ref(vref) >= 0) {
        default_vref = vref; default_is_wd = 0; snprintf(default_dir, sizeof default_dir, "%s", volume_root_path(volume_find_ref(vref))); default_dir_id = 2;
    }
}

static int16_t do_mount_volume(const char *name, int16_t vref) {
    if (name && *name) {
        int vi = volume_find_name(name);
        if (vi >= 0) {
            if (volumes[vi].mounted) return noErr;
            volumes[vi].mounted = 1;
            return noErr;
        }
        /* Map a host directory of that name under the data folder as a mountable volume. */
        char dir[RT_PATH_MAX], resolved[RT_PATH_MAX];
        path_join(plat_data_dir(), name, dir, sizeof dir);
        if (resolve_existing(dir, resolved, sizeof resolved)) {
            PlatFsInfo st;
            if (plat_fs_stat(resolved, &st) == noErr && st.is_dir) {
                for (int i = 0; i < MAXVOLS; i++) {
                    if (volumes[i].used) continue;
                    volumes[i].used = 1;
                    volumes[i].mounted = 1;
                    volumes[i].is_default = 0;
                    volumes[i].ref = next_vol_ref--;
                    snprintf(volumes[i].name, sizeof volumes[i].name, "%.63s", name);
                    snprintf(volumes[i].root, sizeof volumes[i].root, "%s", resolved);
                    volumes[i].crdate = st.crdate;
                    return noErr;
                }
                return tmfoErr;
            }
        }
    }
    if (vref != 0) {
        int vi = volume_find_ref(vref);
        if (vi >= 0) { volumes[vi].mounted = 1; return noErr; }
    }
    return nsvErr;
}

static int16_t do_unmount_volume(const char *name, int16_t vref) {
    int vi = -1;
    if (name && *name) vi = volume_find_name(name);
    if (vi < 0 && vref != 0) {
        if (vref <= -100) {
            WorkDir *w = wd_of(vref);
            if (w) vi = w->vol;
        } else vi = volume_find_ref(vref);
    }
    if (vi < 0) return nsvErr;
    if (!volumes[vi].mounted) return nsvErr;
    for (int i = 0; i < MAXFILES; i++)
        if (files[i].used && files[i].vol == vi) return fBsyErr;
    volumes[vi].mounted = 0;
    if (default_is_wd && wd_of(default_vref) && wd_of(default_vref)->vol == vi) {
        default_is_wd = 0;
        default_vref = -1;
    } else if (volume_find_ref(default_vref) == vi) {
        default_vref = -1;
    }
    return noErr;
}

void t_UnmountVol(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    char name[256] = "";
    uint32_t np = RD32(pb + IO_NAMEPTR);
    if (np) pstr_to_c(np, name, sizeof name);
    finish_pb(pb, do_unmount_volume(name, (int16_t)RD16(pb + IO_VREFNUM)));
}

void t_MountVol(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    char name[256] = "";
    uint32_t np = RD32(pb + IO_NAMEPTR);
    if (np) pstr_to_c(np, name, sizeof name);
    finish_pb(pb, do_mount_volume(name, (int16_t)RD16(pb + IO_VREFNUM)));
}

void t_Eject(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    char name[256] = "";
    uint32_t np = RD32(pb + IO_NAMEPTR);
    if (np) pstr_to_c(np, name, sizeof name);
    finish_pb(pb, do_unmount_volume(name, (int16_t)RD16(pb + IO_VREFNUM)));
}

void t_Allocate(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    HostFile *f = file_of((int16_t)RD16(pb + IO_REFNUM));
    if (!f) { finish_pb(pb, rfNumErr); return; }
    WR32(pb + IO_ACTCOUNT, RD32(pb + IO_REQCOUNT));
    finish_pb(pb, noErr);
}

void t_GetFPos(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    HostFile *f = file_of((int16_t)RD16(pb + IO_REFNUM));
    if (!f) { finish_pb(pb, rfNumErr); return; }
    int32_t pos = 0;
    int16_t err = do_get_fpos(f, &pos);
    WR32(pb + IO_POSOFFSET, (uint32_t)pos);
    finish_pb(pb, err);
}

void t_SetFPos(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    HostFile *f = file_of((int16_t)RD16(pb + IO_REFNUM));
    if (!f) { finish_pb(pb, rfNumErr); return; }
    int16_t err = (int16_t)do_seek(f, (int)RD16(pb + IO_POSMODE) & 3, (int32_t)RD32(pb + IO_POSOFFSET));
    finish_pb(pb, err);
}

void t_FlushFile(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    HostFile *f = file_of((int16_t)RD16(pb + IO_REFNUM));
    if (!f) { finish_pb(pb, rfNumErr); return; }
    if (f->fp) fflush(f->fp);
    finish_pb(pb, noErr);
}

void t_SetFilLock(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    char name[256];
    pstr_to_c(RD32(pb + IO_NAMEPTR), name, sizeof name);
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int exists = 0;
    int err = build_path_ex((int16_t)RD16(pb + IO_VREFNUM), 0, name, 0, full, sizeof full,
                            parent, sizeof parent, leaf, sizeof leaf, &exists, NULL, NULL);
    if (err != noErr) { finish_pb(pb, (int16_t)err); return; }
    if (!exists) { finish_pb(pb, fnfErr); return; }
    FileMeta m;
    get_meta(full, &m, NULL);
    m.locked = 1;
    write_meta(full, &m);
    finish_pb(pb, noErr);
}

void t_RstFilLock(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    char name[256];
    pstr_to_c(RD32(pb + IO_NAMEPTR), name, sizeof name);
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int exists = 0;
    int err = build_path_ex((int16_t)RD16(pb + IO_VREFNUM), 0, name, 0, full, sizeof full,
                            parent, sizeof parent, leaf, sizeof leaf, &exists, NULL, NULL);
    if (err != noErr) { finish_pb(pb, (int16_t)err); return; }
    if (!exists) { finish_pb(pb, fnfErr); return; }
    FileMeta m;
    get_meta(full, &m, NULL);
    m.locked = 0;
    write_meta(full, &m);
    finish_pb(pb, noErr);
}

void t_SetFilType(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    char name[256];
    pstr_to_c(RD32(pb + IO_NAMEPTR), name, sizeof name);
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int exists = 0;
    int err = build_path_ex((int16_t)RD16(pb + IO_VREFNUM), 0, name, 0, full, sizeof full,
                            parent, sizeof parent, leaf, sizeof leaf, &exists, NULL, NULL);
    if (err != noErr) { finish_pb(pb, (int16_t)err); return; }
    if (!exists) { finish_pb(pb, fnfErr); return; }
    FileMeta m;
    get_meta(full, &m, NULL);
    uint32_t type = RD32(pb + IO_MISC);
    if (type) put32p(m.info, type);
    write_meta(full, &m);
    finish_pb(pb, noErr);
}

/* ---- trap handlers: HFS parameter-block variants (A2xx) -------------------------------- */
static void hfs_common_open(uint32_t pb, int fork) {
    char name[256];
    uint32_t np = RD32(pb + IO_NAMEPTR);
    pstr_to_c(np, name, sizeof name);
    int16_t vref = (int16_t)RD16(pb + IO_VREFNUM);
    int32_t dirID = (int32_t)RD32(pb + IO_DIRID);
    open_result_pb(pb, vref, dirID, name, fork);
}

void t_HOpen(uint32_t op) { (void)op; sync_env(); hfs_common_open(A(0), 0); }
void t_HOpenRF(uint32_t op) { (void)op; sync_env(); hfs_common_open(A(0), 1); }

void t_HCreate(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    char name[256];
    pstr_to_c(RD32(pb + IO_NAMEPTR), name, sizeof name);
    int16_t vref = (int16_t)RD16(pb + IO_VREFNUM);
    int32_t dirID = (int32_t)RD32(pb + IO_DIRID);
    uint8_t info[16];
    int any_info = 0;
    for (int i = 0; i < 16; i++) {
        info[i] = (uint8_t)RD8(pb + IO_FLFNDRINFO + (uint32_t)i);
        if (info[i]) any_info = 1;
    }
    int16_t err = do_create_file(vref, dirID, name, any_info ? info : NULL, 0, NULL);
    finish_pb(pb, err);
}

void t_HDelete(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    char name[256];
    pstr_to_c(RD32(pb + IO_NAMEPTR), name, sizeof name);
    finish_pb(pb, do_delete((int16_t)RD16(pb + IO_VREFNUM), (int32_t)RD32(pb + IO_DIRID), name));
}

void t_HRename(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    char oldn[256], newn[256];
    pstr_to_c(RD32(pb + IO_NAMEPTR), oldn, sizeof oldn);
    pstr_to_c(RD32(pb + IO_MISC), newn, sizeof newn);
    finish_pb(pb, do_rename((int16_t)RD16(pb + IO_VREFNUM), (int32_t)RD32(pb + IO_DIRID), oldn, newn));
}

void t_HGetFInfo(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    int16_t vref = (int16_t)RD16(pb + IO_VREFNUM);
    int32_t dirID = (int32_t)RD32(pb + IO_DIRID);
    int16_t index = (int16_t)RD16(pb + IO_FDIRINDEX);
    int vol = 0;
    const char *base = NULL;
    uint32_t base_id = 2;
    char dp[RT_PATH_MAX];
    int err = resolve_vol_base(vref, &vol, &base, &base_id);
    if (err != noErr) { finish_pb(pb, (int16_t)err); return; }
    if (dirID != 0) {
        if (!path_for_id(vol, (uint32_t)dirID, dp, sizeof dp, NULL)) { finish_pb(pb, dirNFErr); return; }
        base = dp;
    }
    if (index > 0) {
        DirList dl;
        if (list_dir(base, 0, &dl) != noErr || index > dl.n) { finish_pb(pb, fnfErr); return; }
        char path[RT_PATH_MAX];
        path_join(base, dl.names[index - 1], path, sizeof path);
        fill_fileparam(pb, vol, path, 1, dl.names[index - 1]);
        finish_pb(pb, noErr);
        return;
    }
    char name[256];
    pstr_to_c(RD32(pb + IO_NAMEPTR), name, sizeof name);
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int exists = 0;
    err = build_path_ex(vref, dirID, name, 0, full, sizeof full, parent, sizeof parent, leaf, sizeof leaf,
                        &exists, &vol, NULL);
    if (err != noErr) { finish_pb(pb, (int16_t)err); return; }
    if (!exists) { finish_pb(pb, fnfErr); return; }
    PlatFsInfo st;
    if (plat_fs_stat(full, &st) != noErr) { finish_pb(pb, fnfErr); return; }
    if (st.is_dir) { finish_pb(pb, fnfErr); return; }
    fill_fileparam(pb, vol, full, 1, leaf);
    finish_pb(pb, noErr);
}

void t_HSetFInfo(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    char name[256];
    pstr_to_c(RD32(pb + IO_NAMEPTR), name, sizeof name);
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int exists = 0;
    int err = build_path_ex((int16_t)RD16(pb + IO_VREFNUM), (int32_t)RD32(pb + IO_DIRID), name, 0,
                            full, sizeof full, parent, sizeof parent, leaf, sizeof leaf, &exists, NULL, NULL);
    if (err != noErr) { finish_pb(pb, (int16_t)err); return; }
    if (!exists) { finish_pb(pb, fnfErr); return; }
    uint8_t info[16];
    for (int i = 0; i < 16; i++) info[i] = (uint8_t)RD8(pb + IO_FLFNDRINFO + (uint32_t)i);
    finish_pb(pb, set_meta_info_for(full, info, 1, RD32(pb + IO_FLCRDAT), RD32(pb + IO_FLMDDAT)));
}

static void set_flock_common(uint32_t pb, int locked) {
    char name[256];
    pstr_to_c(RD32(pb + IO_NAMEPTR), name, sizeof name);
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int exists = 0;
    int err = build_path_ex((int16_t)RD16(pb + IO_VREFNUM), (int32_t)RD32(pb + IO_DIRID), name, 0,
                            full, sizeof full, parent, sizeof parent, leaf, sizeof leaf, &exists, NULL, NULL);
    if (err != noErr) { finish_pb(pb, (int16_t)err); return; }
    if (!exists) { finish_pb(pb, fnfErr); return; }
    FileMeta m;
    get_meta(full, &m, NULL);
    m.locked = locked;
    write_meta(full, &m);
    finish_pb(pb, noErr);
}

void t_HSetFLock(uint32_t op) { (void)op; sync_env(); set_flock_common(A(0), 1); }
void t_HRstFLock(uint32_t op) { (void)op; sync_env(); set_flock_common(A(0), 0); }

void t_HGetVInfo(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    int vi = volume_from_pb(pb, NULL);
    if (vi < 0) { finish_pb(pb, nsvErr); return; }
    fill_volume_info(pb, 1, vi);
    finish_pb(pb, noErr);
}

static int16_t do_h_get_vol(uint32_t nameptr, int16_t *out_vref, int16_t *out_wdvref, uint32_t *out_dirid) {
    int vi = default_is_wd && wd_of(default_vref) ? wd_of(default_vref)->vol : volume_find_ref(default_vref);
    if (vi < 0 || !volumes[vi].mounted) {
        vi = -1;
        for (int i = 0; i < MAXVOLS; i++) if (volumes[i].used && volumes[i].mounted) { vi = i; break; }
        if (vi < 0) return nsvErr;
        default_vref = volumes[vi].ref;
        default_is_wd = 0;
    }
    if (nameptr) c_to_pstr(volumes[vi].name, nameptr);
    if (out_vref) *out_vref = volumes[vi].ref;
    if (out_wdvref) *out_wdvref = volumes[vi].ref;
    if (out_dirid) *out_dirid = default_dir_id ? default_dir_id : 2;
    return noErr;
}

static int16_t do_h_set_vol(const char *name, int16_t vref, int32_t dirID) {
    int vol = 0;
    const char *base = NULL;
    uint32_t base_id = 2;
    if (name && *name) {
        int vi = volume_find_name(name);
        if (vi < 0 || !volumes[vi].mounted) return nsvErr;
        vref = volumes[vi].ref;
    }
    int err = resolve_vol_base(vref, &vol, &base, &base_id);
    if (err != noErr) return (int16_t)err;
    char dir[RT_PATH_MAX];
    if (dirID != 0) {
        if (!path_for_id(vol, (uint32_t)dirID, dir, sizeof dir, NULL)) return dirNFErr;
    } else if (vref <= -100 && wd_of(vref)) {
        snprintf(dir, sizeof dir, "%s", wd_of(vref)->path);
        dirID = (int32_t)wd_of(vref)->dir_id;
    } else {
        snprintf(dir, sizeof dir, "%s", volume_root_path(vol));
        dirID = 2;
    }
    default_vref = volumes[vol].ref;
    default_is_wd = 0;
    snprintf(default_dir, sizeof default_dir, "%s", dir);
    default_dir_id = (uint32_t)dirID;
    return noErr;
}

void t_HGetVol(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    int16_t vref = 0, wdvref = 0;
    uint32_t dirid = 2;
    int16_t err = do_h_get_vol(RD32(pb + IO_NAMEPTR), &vref, &wdvref, &dirid);
    if (err == noErr) {
        WR16(pb + IO_VREFNUM, (uint16_t)vref);
        WR16(pb + IO_WDVREFNUM, (uint16_t)wdvref);
        WR32(pb + IO_WDDIRID, dirid);
    }
    finish_pb(pb, err);
}

void t_HSetVol(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t pb = A(0);
    char name[256] = "";
    uint32_t np = RD32(pb + IO_NAMEPTR);
    if (np) pstr_to_c(np, name, sizeof name);
    finish_pb(pb, do_h_set_vol(name, (int16_t)RD16(pb + IO_VREFNUM), (int32_t)RD32(pb + IO_WDDIRID)));
}

/* ---- trap handlers: FSDispatch selectors ------------------------------------------------ */
static int known_vref(int16_t vref) {
    return vref == 0 || vref == -1 || volume_find_ref(vref) >= 0 || wd_of(vref) != NULL;
}

static int16_t do_open_wd(int16_t vref, int32_t dirID, int32_t procID, const char *name,
                          int16_t *out_ref, uint32_t *out_dirid) {
    int vol = 0;
    const char *base = NULL;
    uint32_t base_id = 2;
    int err = resolve_vol_base(vref, &vol, &base, &base_id);
    if (err != noErr) return (int16_t)err;
    char dir[RT_PATH_MAX];
    uint32_t id = dirID ? (uint32_t)dirID : base_id;
    if (dirID != 0) {
        if (!path_for_id(vol, (uint32_t)dirID, dir, sizeof dir, NULL)) return fnfErr;
    } else {
        snprintf(dir, sizeof dir, "%s", base);
    }
    if (name && name[0]) {
        char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
        int exists = 0;
        int e2 = build_path_ex((int16_t)volumes[vol].ref, (int32_t)id, name, 0, full, sizeof full,
                               parent, sizeof parent, leaf, sizeof leaf, &exists, &vol, NULL);
        if (e2 != noErr) return (int16_t)e2;
        if (!exists) return fnfErr;
        PlatFsInfo st;
        if (plat_fs_stat(full, &st) != noErr || !st.is_dir) return fnfErr;
        snprintf(dir, sizeof dir, "%s", full);
        id = id_for_path(vol, dir, 1, 1);
    }
    if (id == 2 && path_eq(dir, volume_root_path(vol))) {
        if (out_ref) *out_ref = volumes[vol].ref;
        if (out_dirid) *out_dirid = 2;
        return noErr;
    }
    for (int i = 0; i < MAXWD; i++) {
        if (wds[i].used && wds[i].vol == vol && path_eq(wds[i].path, dir) && wds[i].proc_id == procID) {
            if (out_ref) *out_ref = wds[i].ref;
            if (out_dirid) *out_dirid = wds[i].dir_id;
            return noErr;
        }
    }
    for (int i = 0; i < MAXWD; i++) {
        if (wds[i].used) continue;
        memset(&wds[i], 0, sizeof wds[i]);
        wds[i].used = 1;
        wds[i].ref = (int16_t)(-100 - i);
        wds[i].vol = vol;
        wds[i].proc_id = procID;
        wds[i].dir_id = id;
        snprintf(wds[i].path, sizeof wds[i].path, "%s", dir);
        if (out_ref) *out_ref = wds[i].ref;
        if (out_dirid) *out_dirid = id;
        return noErr;
    }
    return tmwdoErr;
}

static int16_t do_close_wd(int16_t vref) {
    WorkDir *w = wd_of(vref);
    if (!w) return volume_find_ref(vref) >= 0 ? noErr : rfNumErr;
    if (default_is_wd && default_vref == vref) { default_is_wd = 0; default_vref = volumes[w->vol].ref; }
    w->used = 0;
    return noErr;
}

static int16_t do_get_wd_info(int16_t vref, int16_t index, uint32_t nameptr,
                              int16_t *out_vref, int16_t *out_wdvref, uint32_t *out_dirid,
                              int32_t *out_procid) {
    WorkDir *w = NULL;
    int vi = -1;
    if (index > 0) {
        int seen = 0;
        int filter = vref != 0 ? volume_find_ref(vref) : -1;
        for (int i = 0; i < MAXVOLS; i++) {
            if (!volumes[i].used || !volumes[i].mounted) continue;
            if (filter >= 0 && filter != i) continue;
            if (++seen == index) {
                if (nameptr) c_to_pstr(volumes[i].name, nameptr);
                if (out_vref) *out_vref = volumes[i].ref;
                if (out_wdvref) *out_wdvref = volumes[i].ref;
                if (out_dirid) *out_dirid = 2;
                if (out_procid) *out_procid = 0;
                return noErr;
            }
        }
        for (int i = 0; i < MAXWD; i++) {
            if (!wds[i].used) continue;
            if (filter >= 0 && filter != wds[i].vol) continue;
            if (++seen == index) { w = &wds[i]; vi = w->vol; break; }
        }
        if (!w && vi < 0) return nsvErr;
    } else if (vref <= -100) {
        w = wd_of(vref);
        if (!w) return rfNumErr;
        vi = w->vol;
    } else if (known_vref(vref)) {
        vi = volume_find_ref(vref);
        if (vi < 0 && default_is_wd && wd_of(default_vref)) vi = wd_of(default_vref)->vol;
        if (vi < 0) vi = 0;
    } else {
        return nsvErr;
    }
    if (vi < 0 || !volumes[vi].used || !volumes[vi].mounted) return nsvErr;
    if (nameptr) c_to_pstr(volumes[vi].name, nameptr);
    if (w) {
        if (out_vref) *out_vref = w->ref;
        if (out_wdvref) *out_wdvref = volumes[vi].ref;
        if (out_dirid) *out_dirid = w->dir_id;
        if (out_procid) *out_procid = w->proc_id;
    } else {
        if (out_vref) *out_vref = volumes[vi].ref;
        if (out_wdvref) *out_wdvref = volumes[vi].ref;
        if (out_dirid) *out_dirid = 2;
        if (out_procid) *out_procid = 0;
    }
    return noErr;
}

static void pb_open_wd(uint32_t pb) {
    char name[256] = "";
    uint32_t np = RD32(pb + IO_NAMEPTR);
    if (np) pstr_to_c(np, name, sizeof name);
    int16_t ref = 0;
    uint32_t dirid = 2;
    int16_t err = do_open_wd((int16_t)RD16(pb + IO_VREFNUM), (int32_t)RD32(pb + IO_WDDIRID),
                             (int32_t)RD32(pb + IO_WDPROCID), name, &ref, &dirid);
    if (err == noErr) {
        WR16(pb + IO_VREFNUM, (uint16_t)ref);
        WR32(pb + IO_WDDIRID, dirid);
    }
    finish_pb(pb, err);
}

static void pb_close_wd(uint32_t pb) {
    finish_pb(pb, do_close_wd((int16_t)RD16(pb + IO_VREFNUM)));
}

static void pb_get_wd_info(uint32_t pb) {
    int16_t vref = 0, wdvref = 0;
    uint32_t dirid = 2;
    int32_t procid = 0;
    int16_t err = do_get_wd_info((int16_t)RD16(pb + IO_VREFNUM), (int16_t)RD16(pb + IO_WDINDEX),
                                 RD32(pb + IO_NAMEPTR), &vref, &wdvref, &dirid, &procid);
    if (err == noErr) {
        WR16(pb + IO_VREFNUM, (uint16_t)vref);
        WR16(pb + IO_WDVREFNUM, (uint16_t)wdvref);
        WR32(pb + IO_WDDIRID, dirid);
        WR32(pb + IO_WDPROCID, (uint32_t)procid);
    }
    finish_pb(pb, err);
}

static void pb_get_fcb_info(uint32_t pb) {
    int16_t ref = (int16_t)RD16(pb + IO_REFNUM);
    int16_t index = (int16_t)RD16(pb + IO_FCBINDX);
    HostFile *f = NULL;
    int actual_ref = ref;
    if (ref) {
        f = file_of(ref);
    } else if (index > 0) {
        int seen = 0;
        for (int i = 0; i < MAXFILES; i++)
            if (files[i].used && ++seen == index) { f = &files[i]; actual_ref = files[i].ref; break; }
    }
    if (!f || f->image) { finish_pb(pb, fnfErr); return; }
    PlatFsInfo st;
    if (plat_fs_stat(f->data_path, &st) != noErr) { finish_pb(pb, ioErr); return; }
    int32_t eof = 0, pos = 0;
    do_get_eof(f, &eof);
    do_get_fpos(f, &pos);
    uint32_t np = RD32(pb + IO_NAMEPTR);
    if (np) c_to_pstr(f->name, np);
    WR16(pb + IO_REFNUM, (uint16_t)actual_ref);
    WR16(pb + IO_VREFNUM, (uint16_t)volumes[f->vol].ref);
    WR32(pb + IO_FCBFLNM, f->file_id);
    int flags = 0;
    if (f->writable) flags |= 0x0100;
    if (f->is_rsrc) flags |= 0x0200;
    FileMeta m;
    get_meta(f->data_path, &m, NULL);
    if (m.locked) flags |= 0x2000;
    WR16(pb + IO_FCBFLAGS, (uint16_t)flags);
    WR16(pb + 38, 0);
    WR32(pb + IO_FCBEOF, (uint32_t)eof);
    WR32(pb + IO_FCBPLEN, ((uint32_t)eof + 511u) & ~511u);
    WR32(pb + IO_FCBCRPS, (uint32_t)pos);
    WR16(pb + IO_FCBVREFNUM, (uint16_t)volumes[f->vol].ref);
    WR32(pb + IO_FCBCLPSIZ, 512);
    char parent[RT_PATH_MAX], leaf[256];
    path_parent_leaf(f->data_path, parent, sizeof parent, leaf, sizeof leaf);
    WR32(pb + IO_FCBPARID, id_for_path(f->vol, parent, 1, 1));
    finish_pb(pb, noErr);
}

static void pb_get_cat_info(uint32_t pb) {
    int16_t vref = (int16_t)RD16(pb + IO_VREFNUM);
    int32_t dirID = (int32_t)RD32(pb + IO_DIRID);
    int16_t index = (int16_t)RD16(pb + IO_FDIRINDEX);
    int vol = 0;
    const char *base = NULL;
    uint32_t base_id = 2;
    char dp[RT_PATH_MAX];
    int err = resolve_vol_base(vref, &vol, &base, &base_id);
    if (err != noErr) { finish_pb(pb, (int16_t)err); return; }
    if (index < 0) {
        if (!path_for_id(vol, (uint32_t)dirID, dp, sizeof dp, NULL)) { finish_pb(pb, dirNFErr); return; }
        fill_catalog_record(pb, vol, dp, 1, 0, NULL);
        finish_pb(pb, noErr);
        return;
    }
    if (dirID != 0) {
        if (!path_for_id(vol, (uint32_t)dirID, dp, sizeof dp, NULL)) { finish_pb(pb, dirNFErr); return; }
        base = dp;
    }
    if (index > 0) {
        DirList dl;
        if (list_dir(base, 1, &dl) != noErr || index > dl.n) { finish_pb(pb, fnfErr); return; }
        char path[RT_PATH_MAX];
        path_join(base, dl.names[index - 1], path, sizeof path);
        PlatFsInfo st;
        if (plat_fs_stat(path, &st) != noErr) { finish_pb(pb, fnfErr); return; }
        fill_catalog_record(pb, vol, path, st.is_dir, 1, dl.names[index - 1]);
        finish_pb(pb, noErr);
        return;
    }
    char name[256];
    pstr_to_c(RD32(pb + IO_NAMEPTR), name, sizeof name);
    if (!name[0]) {
        PlatFsInfo st;
        if (plat_fs_stat(base, &st) != noErr) { finish_pb(pb, fnfErr); return; }
        fill_catalog_record(pb, vol, base, st.is_dir, 0, NULL);
        finish_pb(pb, noErr);
        return;
    }
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int exists = 0;
    err = build_path_ex(vref, dirID, name, 0, full, sizeof full, parent, sizeof parent, leaf, sizeof leaf,
                        &exists, &vol, NULL);
    if (err != noErr) { finish_pb(pb, (int16_t)err); return; }
    if (!exists) { finish_pb(pb, fnfErr); return; }
    PlatFsInfo st;
    if (plat_fs_stat(full, &st) != noErr) { finish_pb(pb, fnfErr); return; }
    fill_catalog_record(pb, vol, full, st.is_dir, 1, leaf);
    finish_pb(pb, noErr);
}

static void pb_set_cat_info(uint32_t pb) {
    int16_t vref = (int16_t)RD16(pb + IO_VREFNUM);
    int32_t dirID = (int32_t)RD32(pb + IO_DIRID);
    uint32_t np = RD32(pb + IO_NAMEPTR);
    char name[256];
    pstr_to_c(np, name, sizeof name);
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int exists = 0;
    int err;
    if (!name[0]) {
        err = build_path_ex(vref, dirID, "", 0, full, sizeof full, parent, sizeof parent, leaf, sizeof leaf,
                            &exists, NULL, NULL);
    } else {
        err = build_path_ex(vref, dirID, name, 0, full, sizeof full, parent, sizeof parent, leaf, sizeof leaf,
                            &exists, NULL, NULL);
    }
    if (err != noErr) { finish_pb(pb, (int16_t)err); return; }
    if (!exists) { finish_pb(pb, fnfErr); return; }
    FileMeta m;
    if (get_meta(full, &m, NULL) != noErr) { finish_pb(pb, fnfErr); return; }
    if (m.locked) { finish_pb(pb, fLckdErr); return; }
    for (int i = 0; i < 16; i++) m.info[i] = (uint8_t)RD8(pb + IO_FLFNDRINFO + (uint32_t)i);
    uint32_t cr = RD32(pb + IO_FLCRDAT), md = RD32(pb + IO_FLMDDAT);
    if (cr) { m.cr = cr; m.has_cr = 1; }
    if (md) { m.md = md; m.has_md = 1; }
    write_meta(full, &m);
    finish_pb(pb, noErr);
}

static void pb_dir_create(uint32_t pb) {
    char name[256];
    pstr_to_c(RD32(pb + IO_NAMEPTR), name, sizeof name);
    uint32_t id = 0;
    int16_t err = do_create_dir((int16_t)RD16(pb + IO_VREFNUM), (int32_t)RD32(pb + IO_DIRID), name, &id);
    if (err == noErr) WR32(pb + IO_DIRID, id);
    finish_pb(pb, err);
}

static void pb_make_fsspec(uint32_t pb) {
    int16_t vref = (int16_t)RD16(pb + IO_VREFNUM);
    int32_t dirID = (int32_t)RD32(pb + IO_DIRID);
    uint32_t pname = RD32(pb + IO_NAMEPTR);
    uint32_t spec = RD32(pb + IO_MISC);
    finish_pb(pb, ppc_FSMakeFSSpec(vref, dirID, pname, spec));
}

static void pb_get_vol_parms(uint32_t pb) {
    int vi = volume_from_pb(pb, NULL);
    if (vi < 0) { finish_pb(pb, nsvErr); return; }
    uint32_t buf = RD32(pb + IO_BUFFER);
    uint32_t req = RD32(pb + IO_REQCOUNT);
    if (!buf || req < 6) { finish_pb(pb, paramErr); return; }
    WR16(buf, 1);
    WR32(buf + 2, 0);
    if (req >= 20) {
        WR32(buf + 6, 0);
        WR32(buf + 10, 0);
        WR32(buf + 14, 0);
        WR16(buf + 18, 0);
        WR32(pb + IO_ACTCOUNT, 20);
    } else {
        for (uint32_t i = 6; i < req; i++) WR8(buf + i, 0);
        WR32(pb + IO_ACTCOUNT, req);
    }
    finish_pb(pb, noErr);
}

void t_FSDispatch(uint32_t op) {
    sync_env();
    uint32_t pb = A(0);
    switch (D(0) & 0xFFFF) {
    case 0x01: pb_open_wd(pb); break;
    case 0x02: pb_close_wd(pb); break;
    case 0x05: { /* PBCatMove: ioNewName is the destination directory (or NIL), not a rename */
        char oldn[256], destname[256];
        pstr_to_c(RD32(pb + IO_NAMEPTR), oldn, sizeof oldn);
        uint32_t pnewname = RD32(pb + 28);
        if (pnewname) pstr_to_c(pnewname, destname, sizeof destname); else destname[0] = 0;
        int16_t vref = (int16_t)RD16(pb + IO_VREFNUM);
        int32_t newDirID = (int32_t)RD32(pb + 36);
        const char *colon = strrchr(oldn, ':');
        const char *oldleaf = colon ? colon + 1 : oldn;
        if (destname[0]) {
            char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
            int exists = 0, vol = 0;
            int err = build_path_ex(vref, newDirID, destname, 0, full, sizeof full, parent, sizeof parent,
                                    leaf, sizeof leaf, &exists, &vol, NULL);
            if (err != noErr) { finish_pb(pb, (int16_t)err); break; }
            if (!exists) { finish_pb(pb, fnfErr); break; }
            PlatFsInfo st;
            if (plat_fs_stat(full, &st) != noErr || !st.is_dir) { finish_pb(pb, fnfErr); break; }
            newDirID = (int32_t)id_for_path(vol, full, 1, 1);
        }
        finish_pb(pb, do_catmove(vref, (int32_t)RD32(pb + IO_DIRID), oldn, newDirID, oldleaf));
        break;
    }
    case 0x06: pb_dir_create(pb); break;
    case 0x07: pb_get_wd_info(pb); break;
    case 0x08: pb_get_fcb_info(pb); break;
    case 0x09: pb_get_cat_info(pb); break;
    case 0x0A: pb_set_cat_info(pb); break;
    case 0x0B: { /* PBSetVInfo */
        int vi = volume_from_pb(pb, NULL);
        finish_pb(pb, vi >= 0 ? noErr : nsvErr);
        break;
    }
    case 0x10: /* PBLockRange: local volumes do not need range locks */
    case 0x11: finish_pb(pb, noErr); break;
    case 0x14: /* PBCreateFileIDRef: file IDs are already returned by PBGetCatInfo */
    case 0x15: /* PBDeleteFileIDRef */
    case 0x16: /* PBResolveFileIDRef */
        finish_pb(pb, noErr);
        break;
    case 0x17: {
        char n1[256], n2[256];
        pstr_to_c(RD32(pb + IO_NAMEPTR), n1, sizeof n1);
        pstr_to_c(RD32(pb + 28), n2, sizeof n2);
        int32_t destDir = (int32_t)RD32(pb + 36);
        int32_t srcDir = (int32_t)RD32(pb + 48);
        finish_pb(pb, do_exchange_files((int16_t)RD16(pb + IO_VREFNUM), srcDir, n1,
                                        (int16_t)RD16(pb + IO_VREFNUM), destDir, n2));
        break;
    }
    case 0x18: /* PBCatSearch: report no matches rather than failing */
        WR32(pb + 32, 0);
        finish_pb(pb, noErr);
        break;
    case 0x1A: { /* PBHOpenDF */
        char name[256];
        pstr_to_c(RD32(pb + IO_NAMEPTR), name, sizeof name);
        int32_t dirID = (op & 0x0200) ? (int32_t)RD32(pb + IO_DIRID) : 0;
        open_result_pb(pb, (int16_t)RD16(pb + IO_VREFNUM), dirID, name, 0);
        break;
    }
    case 0x1B: /* PBMakeFSSpec */
        pb_make_fsspec(pb);
        break;
    case 0x30: pb_get_vol_parms(pb); break;
    case 0x31: /* PBHGetLogInInfo */
        finish_pb(pb, paramErr);
        break;
    case 0x32: /* PBHGetDirAccess */
    case 0x33: /* PBHSetDirAccess */
        finish_pb(pb, noErr);
        break;
    case 0x34: /* PBHMapID */
    case 0x35: /* PBHMapName */
        finish_pb(pb, fnfErr);
        break;
    case 0x36: /* PBHCopyFile */
    case 0x37: /* PBHMoveRename */
        finish_pb(pb, paramErr);
        break;
    case 0x38: /* PBHOpenDeny */
    case 0x39: { /* PBHOpenRFDeny */
        char name[256];
        pstr_to_c(RD32(pb + IO_NAMEPTR), name, sizeof name);
        open_result_pb(pb, (int16_t)RD16(pb + IO_VREFNUM), (int32_t)RD32(pb + IO_DIRID), name,
                       (D(0) & 0xFFFF) == 0x39);
        break;
    }
    case 0x3F: /* PBGetVolMountInfoSize */
        if (RD32(pb + IO_BUFFER)) WR32(RD32(pb + IO_BUFFER), 0);
        WR32(pb + IO_ACTCOUNT, 0);
        finish_pb(pb, noErr);
        break;
    case 0x40: case 0x41: finish_pb(pb, noErr); break;
    case 0x42: /* PBShare */
    case 0x43: /* PBUnshare */
        finish_pb(pb, paramErr);
        break;
    case 0x44: /* PBGetUGEntry */
        finish_pb(pb, fnfErr);
        break;
    case 0x60: /* PBGetForeignPrivs */
    case 0x61: /* PBSetForeignPrivs */
        finish_pb(pb, paramErr);
        break;
    default: rt_fatal("FSDispatch selector %04X not implemented", D(0) & 0xFFFF);
    }
}

/* ---- FSSpec and HighLevelFSDispatch ----------------------------------------------------- */
static void make_spec_impl(int16_t vref, int32_t dirID, uint32_t pname, uint32_t spec) {
    if (!spec) return;
    memset(&mem[spec & ADDR_MASK], 0, 72);
    int vol = 0;
    const char *base = NULL;
    uint32_t base_id = 2;
    int err = resolve_vol_base(vref, &vol, &base, &base_id);
    if (err != noErr) return;
    char name[256];
    pstr_to_c(pname, name, sizeof name);
    if (!name[0]) {
        char dp[RT_PATH_MAX];
        if (dirID != 0) {
            if (!path_for_id(vol, (uint32_t)dirID, dp, sizeof dp, NULL)) return;
        } else {
            snprintf(dp, sizeof dp, "%s", base);
        }
        char parent[RT_PATH_MAX], leaf[256];
        int is_root = path_eq(dp, volume_root_path(vol));
        if (is_root) {
            WR16(spec, (uint16_t)volumes[vol].ref);
            WR32(spec + 2, 1);
            char vn[64];
            snprintf(vn, sizeof vn, "%.63s", volumes[vol].name);
            c_to_pstr(vn, spec + 6);
        } else {
            path_parent_leaf(dp, parent, sizeof parent, leaf, sizeof leaf);
            WR16(spec, (uint16_t)volumes[vol].ref);
            WR32(spec + 2, id_for_path(vol, parent, 1, 1));
            char ln[64];
            snprintf(ln, sizeof ln, "%.63s", leaf);
            c_to_pstr(ln, spec + 6);
        }
        return;
    }
    int exists = 0;
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    uint32_t parent_id = 2;
    err = build_path_ex((int16_t)volumes[vol].ref, dirID, name, 0, full, sizeof full, parent, sizeof parent,
                        leaf, sizeof leaf, &exists, &vol, &parent_id);
    if (err != noErr) {
        memset(&mem[spec & ADDR_MASK], 0, 72);
        return;
    }
    WR16(spec, (uint16_t)volumes[vol].ref);
    WR32(spec + 2, parent_id);
    char ln[64];
    snprintf(ln, sizeof ln, "%.63s", leaf);
    c_to_pstr(ln, spec + 6);
}

void t_HighLevelFSDispatch(uint32_t op) {
    (void)op;
    sync_env();
    uint32_t sel = D(0) & 0xFFFF;
    int16_t err = noErr;
    switch (sel) {
    case 0x0001: { /* FSMakeFSSpec(vRefNum, dirID, fileName, spec) */
        uint32_t spec = pop_l(), name = pop_l(), dirID = pop_l();
        int16_t vref = pop_w();
        make_spec_impl(vref, (int32_t)dirID, name, spec);
        char cname[256];
        pstr_to_c(name, cname, sizeof cname);
        if (!cname[0]) {
            char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
            int exists = 0;
            err = (int16_t)build_path_ex(vref, (int32_t)dirID, "", 0, full, sizeof full, parent, sizeof parent,
                                         leaf, sizeof leaf, &exists, NULL, NULL);
            if (err == noErr && !exists) err = fnfErr;
        } else {
            char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
            int exists = 0;
            err = (int16_t)build_path_ex(vref, (int32_t)dirID, cname, 0, full, sizeof full, parent, sizeof parent,
                                         leaf, sizeof leaf, &exists, NULL, NULL);
            if (err == noErr && !exists) err = fnfErr;
        }
        break;
    }
    case 0x0002: { /* FSpOpenDF(spec, permission, refNum) */
        uint32_t refp = pop_l();
        int perm = (int8_t)pop_w();
        uint32_t spec = pop_l();
        err = ppc_FSpOpenDF(spec, perm, refp);
        break;
    }
    case 0x0003: { /* FSpOpenRF */
        uint32_t refp = pop_l();
        int perm = (int8_t)pop_w();
        uint32_t spec = pop_l();
        err = ppc_FSpOpenRF(spec, perm, refp);
        break;
    }
    case 0x0004: { /* FSpCreate(spec, creator, fileType, scriptTag) */
        int16_t script = pop_w();
        uint32_t ftype = pop_l(), creator = pop_l(), spec = pop_l();
        err = ppc_FSpCreate(spec, creator, ftype, script);
        break;
    }
    case 0x0005: { /* FSpDirCreate(spec, scriptTag, createdDirID) */
        uint32_t createdp = pop_l();
        int16_t script = pop_w();
        uint32_t spec = pop_l();
        err = ppc_FSpDirCreate(spec, script, createdp);
        break;
    }
    case 0x0006: { /* FSpDelete(spec) */
        uint32_t spec = pop_l();
        err = ppc_FSpDelete(spec);
        break;
    }
    case 0x0007: { /* FSpGetFInfo(spec, fndrInfo) */
        uint32_t info = pop_l(), spec = pop_l();
        err = ppc_FSpGetFInfo(spec, info);
        break;
    }
    case 0x0008: { /* FSpSetFInfo(spec, fndrInfo) */
        uint32_t info = pop_l(), spec = pop_l();
        err = ppc_FSpSetFInfo(spec, info);
        break;
    }
    case 0x0009: { /* FSpSetFLock(spec) */
        uint32_t spec = pop_l();
        err = ppc_FSpSetFLock(spec);
        break;
    }
    case 0x000A: { /* FSpRstFLock(spec) */
        uint32_t spec = pop_l();
        err = ppc_FSpRstFLock(spec);
        break;
    }
    case 0x000B: { /* FSpRename(spec, newName) */
        uint32_t newname = pop_l(), spec = pop_l();
        err = ppc_FSpRename(spec, newname);
        break;
    }
    case 0x000C: { /* FSpCatMove(source, dest) */
        uint32_t dest = pop_l(), src = pop_l();
        err = ppc_FSpCatMove(src, dest);
        break;
    }
    case 0x000D: { /* FSpOpenResFile(spec, permission) -> refNum */
        int perm = (int8_t)pop_w();
        uint32_t spec = pop_l();
        int16_t ref = ppc_FSpOpenResFile(spec, perm);
        ret_w((uint16_t)ref);
        D(0) = (uint32_t)(int32_t)ref;
        return;
    }
    case 0x000E: { /* FSpCreateResFile(spec, creator, fileType, scriptTag): void, errors via ResError */
        int16_t script = pop_w();
        uint32_t ftype = pop_l(), creator = pop_l(), spec = pop_l();
        err = ppc_FSpCreateResFile(spec, creator, ftype, script);
        D(0) = (uint32_t)(int32_t)err;
        return;
    }
    case 0x000F: { /* FSpExchangeFiles(source, dest) */
        uint32_t dest = pop_l(), src = pop_l();
        err = ppc_FSpExchangeFiles(src, dest);
        break;
    }
    default:
        rt_fatal("HighLevelFSDispatch selector %04X not implemented", sel);
    }
    ret_w((uint16_t)err);
    D(0) = (uint32_t)(int32_t)err;
}

/* ---- Standard File ---------------------------------------------------------------------- */
static int16_t vref_for_dir(const char *dir) {
    if (!dir || !*dir || path_eq(dir, plat_data_dir())) return -1;
    for (int i = 0; i < MAXVOLS; i++)
        if (volumes[i].used && volumes[i].mounted && path_eq(volume_root_path(i), dir))
            return volumes[i].ref;
    for (int i = 0; i < MAXWD; i++)
        if (wds[i].used && path_eq(wds[i].path, dir)) return wds[i].ref;
    for (int i = 0; i < MAXWD; i++) {
        if (wds[i].used) continue;
        memset(&wds[i], 0, sizeof wds[i]);
        int vi = volume_for_host_dir(dir);
        wds[i].used = 1;
        wds[i].ref = (int16_t)(-100 - i);
        wds[i].vol = vi;
        wds[i].dir_id = id_for_path(vi, dir, 1, 1);
        snprintf(wds[i].path, sizeof wds[i].path, "%s", dir);
        return wds[i].ref;
    }
    return -1;
}

static void fill_reply(uint32_t reply, int good, const char *path) {
    for (int i = 0; i < 74; i++) WR8(reply + i, 0);
    WR8(reply, good ? 1 : 0);
    if (!good) return;
    char dir[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    snprintf(dir, sizeof dir, "%s", path);
    path_parent_leaf(dir, parent, sizeof parent, leaf, sizeof leaf);
    char nm[64];
    snprintf(nm, sizeof nm, "%.63s", leaf);
    FileMeta m;
    read_meta(path, &m);
    for (int i = 0; i < 4; i++) WR8(reply + 2 + i, m.info[i]);
    WR16(reply + 6, (uint16_t)vref_for_dir(parent));
    c_to_pstr(nm, reply + 10);
}

/* Asks the host where to save. The suggested name may hold characters the host does not allow, "/"
 * above all, which would name a folder. */
int file_save_dialog(const char *prompt, const char *defname, char *out, int outlen) {
    char clean[256];
    clean_component(defname, clean, sizeof clean);
    return plat_file_dialog(1, prompt, clean, out, outlen);
}

void t_Pack3(uint32_t op) {
    (void)op;
    sync_env();
    uint16_t sel = (uint16_t)pop_w();
    char out[RT_PATH_MAX], prompt[256] = "", def[256] = "";
    if (sel == 3 || sel == 4) {
        /* SFPPutFile and SFPGetFile add a dialog of the program's own and its filter. The host's
         * file dialog takes the place of any dialog. */
        pop_l();
        pop_w();
        sel -= 2;
    }
    PlatFsInfo st;
    if (sel == 1) { /* SFPutFile(where, prompt, origName, dlgHook, reply) */
        uint32_t reply = pop_l();
        pop_l();
        uint32_t orig = pop_l(), pr = pop_l();
        pop_l();
        if (pr) pstr_to_c(pr, prompt, sizeof prompt);
        if (orig) pstr_to_c(orig, def, sizeof def);
        int ok = file_save_dialog(prompt, def, out, sizeof out);
        fill_reply(reply, ok, out);
    } else if (sel == 2) { /* SFGetFile(where, prompt, fileFilter, numTypes, typeList, dlgHook, reply) */
        uint32_t reply = pop_l();
        pop_l();
        pop_l();
        pop_w();
        pop_l();
        uint32_t pr = pop_l();
        pop_l();
        if (pr) pstr_to_c(pr, prompt, sizeof prompt);
        int ok = plat_file_dialog(0, prompt, "", out, sizeof out);
        fill_reply(reply, ok, out);
    } else if (sel == 5) { /* StandardPutFile(prompt, defaultName, reply) */
        uint32_t reply = pop_l(), orig = pop_l(), pr = pop_l();
        if (pr) pstr_to_c(pr, prompt, sizeof prompt);
        if (orig) pstr_to_c(orig, def, sizeof def);
        int ok = file_save_dialog(prompt, def, out, sizeof out);
        ppc_fill_std_reply(reply, ok ? out : NULL, ok && plat_fs_stat(out, &st) == noErr);
    } else if (sel == 6) { /* StandardGetFile(fileFilter, numTypes, typeList, reply) */
        uint32_t reply = pop_l();
        pop_l();
        pop_w();
        pop_l();
        int ok = plat_file_dialog(0, "Open", "", out, sizeof out);
        ppc_fill_std_reply(reply, ok ? out : NULL, 0);
    } else {
        rt_fatal("Standard File selector %u not implemented", sel);
    }
}

void file_register(void) {
    TB(0xA000, t_Open);
    TB(0xA001, t_Close);
    TB(0xA002, t_Read);
    TB(0xA003, t_Write);
    TB(0xA007, t_GetVolInfo);
    TB(0xA008, t_Create);
    TB(0xA009, t_Delete);
    TB(0xA00A, t_OpenRF);
    TB(0xA00B, t_Rename);
    TB(0xA00C, t_GetFileInfo);
    TB(0xA00D, t_SetFileInfo);
    TB(0xA00E, t_UnmountVol);
    TB(0xA00F, t_MountVol);
    TB(0xA010, t_Allocate);
    TB(0xA011, t_GetEOF);
    TB(0xA012, t_SetEOF);
    TB(0xA013, t_FlushVol);
    TB(0xA014, t_GetVol);
    TB(0xA015, t_SetVol);
    TB(0xA017, t_Eject);
    TB(0xA018, t_GetFPos);
    TB(0xA041, t_SetFilLock);
    TB(0xA042, t_RstFilLock);
    TB(0xA043, t_SetFilType);
    TB(0xA044, t_SetFPos);
    TB(0xA045, t_FlushFile);
    TB(0xA060, t_FSDispatch);
    TB(0xA200, t_HOpen);
    TB(0xA207, t_HGetVInfo);
    TB(0xA208, t_HCreate);
    TB(0xA209, t_HDelete);
    TB(0xA20A, t_HOpenRF);
    TB(0xA20B, t_HRename);
    TB(0xA20C, t_HGetFInfo);
    TB(0xA20D, t_HSetFInfo);
    TB(0xA20E, t_UnmountVol);
    TB(0xA214, t_HGetVol);
    TB(0xA215, t_HSetVol);
    TB(0xA241, t_HSetFLock);
    TB(0xA242, t_HRstFLock);
    TB(0xA260, t_FSDispatch);
    TB(0xAA52, t_HighLevelFSDispatch);
    TB(0xA9EA, t_Pack3);
}

/* StandardFileReply (enhanced) used by CustomGetFile / CustomPutFile. */
void ppc_fill_std_reply(uint32_t reply, const char *path, int replacing) {
    sync_env();
    for (int i = 0; i < 88; i++) WR8(reply + i, 0);
    if (!path) return;
    char dir[RT_PATH_MAX], name[64];
    const char *base = rt_path_base(path);
    if (base != path) {
        size_t n = (size_t)(base - path - 1);
        if (n >= sizeof dir) n = sizeof dir - 1;
        memcpy(dir, path, n);
        dir[n] = 0;
    } else {
        snprintf(dir, sizeof dir, "%s", plat_data_dir());
    }
    snprintf(name, sizeof name, "%.63s", base);
    FileMeta m;
    read_meta(path, &m);

    /* Enhanced Standard File returns a real volume reference and parent directory ID in the
     * embedded FSSpec (unlike the original SFReply's working-directory reference). */
    char canonical[RT_PATH_MAX], clean_root[RT_PATH_MAX];
    canonical_dir_copy(dir, canonical, sizeof canonical);
    int vol = volume_for_host_dir(canonical);
    /* A file at the root of its volume always reports directory ID 2, regardless of how the
     * host path's separators were written. */
    const char *vroot = volume_root_path(vol);
    path_clean_copy(vroot ? vroot : "", clean_root, sizeof clean_root);
    uint32_t parID = path_eq(canonical, clean_root) ? 2 : id_for_path(vol, canonical, 1, 1);
    if (!parID) parID = 2;

    WR8(reply, 1);
    WR8(reply + 1, replacing ? 1 : 0);
    for (int i = 0; i < 4; i++) WR8(reply + 2 + i, m.info[i]);
    WR16(reply + 6, (uint16_t)volumes[vol].ref);
    WR32(reply + 8, parID);
    c_to_pstr(name, reply + 12);
    WR16(reply + 76, 0);
    WR16(reply + 78, 0);
}

/* ---- PowerPC / high-level File Manager functions ---------------------------------------- */
static int spec_resolve(uint32_t spec, char *full, int max, int *vol, int *exists, int create_parents) {
    int16_t vref = (int16_t)RD16(spec);
    int32_t parID = (int32_t)RD32(spec + 2);
    char name[256];
    pstr_to_c(spec + 6, name, sizeof name);
    char parent[RT_PATH_MAX], leaf[256];
    return build_path_ex(vref, parID, name, create_parents, full, max, parent, sizeof parent,
                         leaf, sizeof leaf, exists, vol, NULL);
}

static int16_t fsp_open(uint32_t spec, int perm, uint32_t refp, int fork) {
    char name[256];
    pstr_to_c(spec + 6, name, sizeof name);
    int16_t ref = 0, err = noErr;
    open_fork((int16_t)RD16(spec), (int32_t)RD32(spec + 2), name, perm, fork, &ref, &err);
    if (refp) WR16(refp, err == noErr ? (uint16_t)ref : 0);
    return err;
}

int16_t ppc_FSMakeFSSpec(int16_t vref, int32_t dirID, uint32_t pname, uint32_t spec) {
    sync_env();
    if (!spec) return paramErr;
    make_spec_impl(vref, dirID, pname, spec);
    char name[256];
    pstr_to_c(pname, name, sizeof name);
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int exists = 0;
    int err;
    if (!name[0]) {
        err = build_path_ex(vref, dirID, "", 0, full, sizeof full, parent, sizeof parent, leaf, sizeof leaf,
                            &exists, NULL, NULL);
        if (err == noErr && !exists) err = fnfErr;
    } else {
        err = build_path_ex(vref, dirID, name, 0, full, sizeof full, parent, sizeof parent, leaf, sizeof leaf,
                            &exists, NULL, NULL);
        if (err == noErr && !exists) err = fnfErr;
    }
    if (err != noErr && err != fnfErr) memset(&mem[spec & ADDR_MASK], 0, 72);
    return (int16_t)err;
}

int16_t ppc_FSpOpenDF(uint32_t spec, int perm, uint32_t refp) {
    sync_env();
    if (rt_trace_traps) rt_log("FSpOpenDF spec=%08X perm=%d", spec, perm);
    return fsp_open(spec, perm, refp, 0);
}

int16_t ppc_FSpOpenRF(uint32_t spec, int perm, uint32_t refp) {
    sync_env();
    return fsp_open(spec, perm, refp, 1);
}

int16_t ppc_FSpCreate(uint32_t spec, uint32_t creator, uint32_t ftype, int script) {
    (void)script;
    sync_env();
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int vol = 0, exists = 0;
    int err = build_path_ex((int16_t)RD16(spec), (int32_t)RD32(spec + 2), "", 0,
                            full, sizeof full, parent, sizeof parent, leaf, sizeof leaf, &exists, &vol, NULL);
    (void)err;
    char name[256];
    pstr_to_c(spec + 6, name, sizeof name);
    uint8_t info[16];
    memset(info, 0, sizeof info);
    info[0] = (uint8_t)(ftype >> 24); info[1] = (uint8_t)(ftype >> 16);
    info[2] = (uint8_t)(ftype >> 8); info[3] = (uint8_t)ftype;
    info[4] = (uint8_t)(creator >> 24); info[5] = (uint8_t)(creator >> 16);
    info[6] = (uint8_t)(creator >> 8); info[7] = (uint8_t)creator;
    return do_create_file((int16_t)RD16(spec), (int32_t)RD32(spec + 2), name, info, 0, NULL);
}

int16_t ppc_FSpDirCreate(uint32_t spec, int script, uint32_t createdp) {
    (void)script;
    sync_env();
    char name[256];
    pstr_to_c(spec + 6, name, sizeof name);
    uint32_t id = 0;
    int16_t err = do_create_dir((int16_t)RD16(spec), (int32_t)RD32(spec + 2), name, &id);
    if (err == noErr && createdp) WR32(createdp, id);
    return err;
}

int16_t ppc_FSpDelete(uint32_t spec) {
    sync_env();
    char name[256];
    pstr_to_c(spec + 6, name, sizeof name);
    return do_delete((int16_t)RD16(spec), (int32_t)RD32(spec + 2), name);
}

static int16_t fsp_get_info(uint32_t spec, uint32_t info, int allow_dir) {
    char full[RT_PATH_MAX];
    int vol = 0, exists = 0;
    int err = spec_resolve(spec, full, sizeof full, &vol, &exists, 0);
    if (err != noErr) return (int16_t)err;
    if (!exists) return fnfErr;
    PlatFsInfo st;
    if (plat_fs_stat(full, &st) != noErr) return fnfErr;
    if (st.is_dir && !allow_dir) return fnfErr;
    FileMeta m;
    get_meta(full, &m, NULL);
    if (info) for (int i = 0; i < 16; i++) WR8(info + (uint32_t)i, m.info[i]);
    return noErr;
}

int16_t ppc_FSpGetFInfo(uint32_t spec, uint32_t info) {
    sync_env();
    return fsp_get_info(spec, info, 1);
}

static int16_t fsp_set_info(uint32_t spec, uint32_t info, int set_dates) {
    char full[RT_PATH_MAX];
    int vol = 0, exists = 0;
    int err = spec_resolve(spec, full, sizeof full, &vol, &exists, 0);
    if (err != noErr) return (int16_t)err;
    if (!exists) return fnfErr;
    uint8_t fi[16];
    for (int i = 0; i < 16; i++) fi[i] = info ? (uint8_t)RD8(info + (uint32_t)i) : 0;
    (void)set_dates;
    return set_meta_info_for(full, fi, 0, 0, 0);
}

int16_t ppc_FSpSetFInfo(uint32_t spec, uint32_t info) {
    sync_env();
    return fsp_set_info(spec, info, 0);
}

static int16_t fsp_lock(uint32_t spec, int locked) {
    char full[RT_PATH_MAX];
    int vol = 0, exists = 0;
    int err = spec_resolve(spec, full, sizeof full, &vol, &exists, 0);
    if (err != noErr) return (int16_t)err;
    if (!exists) return fnfErr;
    FileMeta m;
    if (get_meta(full, &m, NULL) != noErr) return fnfErr;
    m.locked = locked;
    write_meta(full, &m);
    return noErr;
}

int16_t ppc_FSpSetFLock(uint32_t spec) { sync_env(); return fsp_lock(spec, 1); }
int16_t ppc_FSpRstFLock(uint32_t spec) { sync_env(); return fsp_lock(spec, 0); }

int16_t ppc_FSpRename(uint32_t spec, uint32_t pnewname) {
    sync_env();
    char oldn[256], newn[256];
    pstr_to_c(spec + 6, oldn, sizeof oldn);
    pstr_to_c(pnewname, newn, sizeof newn);
    return do_rename((int16_t)RD16(spec), (int32_t)RD32(spec + 2), oldn, newn);
}

int16_t ppc_FSpCatMove(uint32_t src, uint32_t dst) {
    sync_env();
    char srcname[256], dstname[256];
    pstr_to_c(src + 6, srcname, sizeof srcname);
    pstr_to_c(dst + 6, dstname, sizeof dstname);
    int16_t srcvref = (int16_t)RD16(src), dstvref = (int16_t)RD16(dst);
    int32_t srcpar = (int32_t)RD32(src + 2), dstpar = (int32_t)RD32(dst + 2);
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int src_exists = 0, dst_exists = 0, src_vol = 0, dst_vol = 0;
    int err = build_path_ex(srcvref, srcpar, srcname, 0, full, sizeof full, parent, sizeof parent,
                            leaf, sizeof leaf, &src_exists, &src_vol, NULL);
    if (err != noErr) return (int16_t)err;
    if (!src_exists) return fnfErr;
    char srcleaf[256];
    snprintf(srcleaf, sizeof srcleaf, "%s", rt_path_base(full));
    err = build_path_ex(dstvref, dstpar, dstname, 0, full, sizeof full, parent, sizeof parent,
                        leaf, sizeof leaf, &dst_exists, &dst_vol, NULL);
    if (err != noErr) return (int16_t)err;
    if (!dst_exists) return fnfErr;
    if (src_vol != dst_vol) return diffVolErr;
    PlatFsInfo st;
    if (plat_fs_stat(full, &st) != noErr) return fnfErr;
    if (!st.is_dir) return dirNFErr;
    uint32_t destID = id_for_path(dst_vol, full, 1, 1);
    if (!destID) return ioErr;
    return do_catmove(srcvref, srcpar, srcname, (int32_t)destID, srcleaf);
}

static int16_t resource_path_open(uint32_t spec, char *out, int max, int create) {
    char data[RT_PATH_MAX];
    int vol = 0, exists = 0;
    int err = spec_resolve(spec, data, sizeof data, &vol, &exists, create);
    if (err != noErr) return (int16_t)err;
    char side[RT_PATH_MAX + 64];
    host_resource_sidecar_path(data, side, sizeof side);
    if (create) {
        if (!exists) {
            FILE *f = fopen(data, "wb");
            if (!f) return (int16_t)err_from_errno(errno);
            fclose(f);
        } else {
            PlatFsInfo st;
            plat_fs_stat(data, &st);
            if (st.size > 0) return dupFNErr;
        }
        PlatFsInfo ss;
        if (plat_fs_stat(side, &ss) == noErr && ss.size > 0) return dupFNErr;
        snprintf(out, (size_t)max, "%s", side);
        return noErr;
    }
    PlatFsInfo ss;
    if (plat_fs_stat(side, &ss) == noErr) {
        snprintf(out, (size_t)max, "%s", side);
        return noErr;
    }
    if (exists) {
        /* legacy host layout: the visible file itself holds a resource fork */
        FILE *f = fopen(data, "rb");
        if (f) {
            uint8_t h[16];
            size_t got = fread(h, 1, sizeof h, f);
            fclose(f);
            if (got == 16) {
                uint32_t doff = be32p(h), moff = be32p(h + 4);
                uint32_t dlen = be32p(h + 8), mlen = be32p(h + 12);
                PlatFsInfo ds;
                plat_fs_stat(data, &ds);
                if (doff >= 16 && moff >= 16 && (uint64_t)doff + dlen <= ds.size &&
                    (uint64_t)moff + mlen <= ds.size) {
                    snprintf(out, (size_t)max, "%s", data);
                    return noErr;
                }
            }
        }
    }
    return fnfErr;
}

int16_t ppc_FSpOpenResFile(uint32_t spec, int perm) {
    (void)perm;
    sync_env();
    char path[RT_PATH_MAX];
    int16_t err = resource_path_open(spec, path, sizeof path, 0);
    if (err != noErr) { WR16(LM_ResErr, (uint16_t)err); return -1; }
    int ref = rsrc_open_path(path);
    if (ref < 0) { WR16(LM_ResErr, (uint16_t)ref); return -1; }
    WR16(LM_ResErr, 0);
    return (int16_t)ref;
}

int16_t ppc_FSpCreateResFile(uint32_t spec, uint32_t creator, uint32_t ftype, int script) {
    (void)script;
    sync_env();
    char data[RT_PATH_MAX];
    int vol = 0, exists = 0;
    int err = spec_resolve(spec, data, sizeof data, &vol, &exists, 1);
    if (err != noErr) { WR16(LM_ResErr, (uint16_t)err); return (int16_t)err; }
    char path[RT_PATH_MAX + 64];
    host_resource_sidecar_path(data, path, sizeof path);
    PlatFsInfo ss;
    if (plat_fs_stat(path, &ss) == noErr && ss.size > 0) {
        WR16(LM_ResErr, (uint16_t)dupFNErr);
        return dupFNErr;
    }
    if (exists) {
        FileMeta m;
        if (get_meta(data, &m, NULL) != noErr) {
            WR16(LM_ResErr, (uint16_t)fnfErr);
            return fnfErr;
        }
        if (m.locked) {
            WR16(LM_ResErr, (uint16_t)fLckdErr);
            return fLckdErr;
        }
    } else {
        FILE *f = fopen(data, "wb");
        if (!f) {
            int e = err_from_errno(errno);
            WR16(LM_ResErr, (uint16_t)e);
            return (int16_t)e;
        }
        fclose(f);
        uint8_t info[16];
        memset(info, 0, sizeof info);
        info[0] = (uint8_t)(ftype >> 24); info[1] = (uint8_t)(ftype >> 16);
        info[2] = (uint8_t)(ftype >> 8); info[3] = (uint8_t)ftype;
        info[4] = (uint8_t)(creator >> 24); info[5] = (uint8_t)(creator >> 16);
        info[6] = (uint8_t)(creator >> 8); info[7] = (uint8_t)creator;
        set_meta_info_for(data, info, 0, 0, 0);
    }
    err = rsrc_create_path(path);
    WR16(LM_ResErr, (uint16_t)err);
    return (int16_t)err;
}

int16_t ppc_FSpExchangeFiles(uint32_t src, uint32_t dst) {
    sync_env();
    char n1[256], n2[256];
    pstr_to_c(src + 6, n1, sizeof n1);
    pstr_to_c(dst + 6, n2, sizeof n2);
    return do_exchange_files((int16_t)RD16(src), (int32_t)RD32(src + 2), n1,
                             (int16_t)RD16(dst), (int32_t)RD32(dst + 2), n2);
}

static int16_t h_open(int16_t vref, int32_t dirID, uint32_t pname, int perm, uint32_t refp, int fork) {
    char name[256];
    pstr_to_c(pname, name, sizeof name);
    int16_t ref = 0, err = noErr;
    open_fork(vref, dirID, name, perm, fork, &ref, &err);
    if (refp) WR16(refp, err == noErr ? (uint16_t)ref : 0);
    return err;
}

int16_t ppc_HOpenDF(int16_t vref, int32_t dirID, uint32_t pname, int perm, uint32_t refp) {
    sync_env(); return h_open(vref, dirID, pname, perm, refp, 0);
}
int16_t ppc_HOpenRF(int16_t vref, int32_t dirID, uint32_t pname, int perm, uint32_t refp) {
    sync_env(); return h_open(vref, dirID, pname, perm, refp, 1);
}
int16_t ppc_HOpen(int16_t vref, int32_t dirID, uint32_t pname, int perm, uint32_t refp) {
    sync_env(); return h_open(vref, dirID, pname, perm, refp, 0);
}

int16_t ppc_HCreate(int16_t vref, int32_t dirID, uint32_t pname, uint32_t creator, uint32_t ftype) {
    sync_env();
    char name[256];
    pstr_to_c(pname, name, sizeof name);
    uint8_t info[16];
    memset(info, 0, sizeof info);
    info[0] = (uint8_t)(ftype >> 24); info[1] = (uint8_t)(ftype >> 16);
    info[2] = (uint8_t)(ftype >> 8); info[3] = (uint8_t)ftype;
    info[4] = (uint8_t)(creator >> 24); info[5] = (uint8_t)(creator >> 16);
    info[6] = (uint8_t)(creator >> 8); info[7] = (uint8_t)creator;
    return do_create_file(vref, dirID, name, info, 0, NULL);
}

int16_t ppc_DirCreate(int16_t vref, int32_t parentDirID, uint32_t pname, uint32_t createdp) {
    sync_env();
    char name[256];
    pstr_to_c(pname, name, sizeof name);
    uint32_t id = 0;
    int16_t err = do_create_dir(vref, parentDirID, name, &id);
    if (err == noErr && createdp) WR32(createdp, id);
    return err;
}

int16_t ppc_HDelete(int16_t vref, int32_t dirID, uint32_t pname) {
    sync_env();
    char name[256];
    pstr_to_c(pname, name, sizeof name);
    return do_delete(vref, dirID, name);
}

static int16_t h_get_info(int16_t vref, int32_t dirID, uint32_t pname, uint32_t info) {
    char name[256];
    pstr_to_c(pname, name, sizeof name);
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int exists = 0;
    int err = build_path_ex(vref, dirID, name, 0, full, sizeof full, parent, sizeof parent, leaf, sizeof leaf,
                            &exists, NULL, NULL);
    if (err != noErr) return (int16_t)err;
    if (!exists) return fnfErr;
    FileMeta m;
    get_meta(full, &m, NULL);
    if (info) for (int i = 0; i < 16; i++) WR8(info + (uint32_t)i, m.info[i]);
    return noErr;
}

int16_t ppc_HGetFInfo(int16_t vref, int32_t dirID, uint32_t pname, uint32_t info) {
    sync_env(); return h_get_info(vref, dirID, pname, info);
}

int16_t ppc_HSetFInfo(int16_t vref, int32_t dirID, uint32_t pname, uint32_t info) {
    sync_env();
    char name[256];
    pstr_to_c(pname, name, sizeof name);
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int exists = 0;
    int err = build_path_ex(vref, dirID, name, 0, full, sizeof full, parent, sizeof parent, leaf, sizeof leaf,
                            &exists, NULL, NULL);
    if (err != noErr) return (int16_t)err;
    if (!exists) return fnfErr;
    uint8_t fi[16];
    for (int i = 0; i < 16; i++) fi[i] = info ? (uint8_t)RD8(info + (uint32_t)i) : 0;
    return set_meta_info_for(full, fi, 0, 0, 0);
}

static int16_t h_lock(int16_t vref, int32_t dirID, uint32_t pname, int locked) {
    char name[256];
    pstr_to_c(pname, name, sizeof name);
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int exists = 0;
    int err = build_path_ex(vref, dirID, name, 0, full, sizeof full, parent, sizeof parent, leaf, sizeof leaf,
                            &exists, NULL, NULL);
    if (err != noErr) return (int16_t)err;
    if (!exists) return fnfErr;
    FileMeta m;
    get_meta(full, &m, NULL);
    m.locked = locked;
    write_meta(full, &m);
    return noErr;
}

int16_t ppc_HSetFLock(int16_t vref, int32_t dirID, uint32_t pname) {
    sync_env(); return h_lock(vref, dirID, pname, 1);
}
int16_t ppc_HRstFLock(int16_t vref, int32_t dirID, uint32_t pname) {
    sync_env(); return h_lock(vref, dirID, pname, 0);
}

int16_t ppc_HRename(int16_t vref, int32_t dirID, uint32_t pold, uint32_t pnew) {
    sync_env();
    char oldn[256], newn[256];
    pstr_to_c(pold, oldn, sizeof oldn);
    pstr_to_c(pnew, newn, sizeof newn);
    return do_rename(vref, dirID, oldn, newn);
}

int16_t ppc_CatMove(int16_t vref, int32_t dirID, uint32_t pold, int32_t newDirID, uint32_t pnew) {
    sync_env();
    char oldn[256], newn[256];
    pstr_to_c(pold, oldn, sizeof oldn);
    pstr_to_c(pnew, newn, sizeof newn);
    return do_catmove(vref, dirID, oldn, newDirID, newn);
}

int16_t ppc_OpenWD(int16_t vref, int32_t dirID, int32_t procID, uint32_t wdrefp) {
    sync_env();
    int16_t ref = 0;
    uint32_t outid = 2;
    int16_t err = do_open_wd(vref, dirID, procID, "", &ref, &outid);
    if (wdrefp) WR16(wdrefp, err == noErr ? (uint16_t)ref : 0);
    return err;
}

int16_t ppc_CloseWD(int16_t wdref) {
    sync_env();
    return do_close_wd(wdref);
}

int16_t ppc_GetWDInfo(int16_t wdref, uint32_t vrefp, uint32_t diridp, uint32_t procidp) {
    sync_env();
    int16_t vref = 0, wdvref = 0;
    uint32_t dirid = 2;
    int32_t procid = 0;
    int16_t err = do_get_wd_info(wdref, 0, 0, &vref, &wdvref, &dirid, &procid);
    if (err == noErr) {
        if (vrefp) WR16(vrefp, (uint16_t)wdvref);
        if (diridp) WR32(diridp, dirid);
        if (procidp) WR32(procidp, (uint32_t)procid);
    }
    return err;
}

int16_t ppc_HGetVol(uint32_t namep, uint32_t vrefp, uint32_t diridp) {
    sync_env();
    int16_t vref = 0, wdvref = 0;
    uint32_t dirid = 2;
    int16_t err = do_h_get_vol(namep, &vref, &wdvref, &dirid);
    if (err == noErr) {
        if (vrefp) WR16(vrefp, (uint16_t)vref);
        if (diridp) WR32(diridp, dirid);
    }
    return err;
}

int16_t ppc_HSetVol(uint32_t namep, int16_t vref, int32_t dirID) {
    sync_env();
    char name[256] = "";
    if (namep) pstr_to_c(namep, name, sizeof name);
    return do_h_set_vol(name, vref, dirID);
}

int16_t ppc_GetVol(uint32_t namep, uint32_t vrefp) {
    sync_env();
    int16_t vref = 0;
    int16_t err = do_get_vol(namep, &vref);
    if (err == noErr && vrefp) WR16(vrefp, (uint16_t)vref);
    return err;
}

int16_t ppc_GetVInfo(int16_t drvNum, uint32_t namep, uint32_t vrefp, uint32_t freep) {
    sync_env();
    int vi = volume_find_ref(drvNum);
    if (vi < 0) vi = volume_find_ref(default_vref);
    if (vi < 0) vi = 0;
    if (!volumes[vi].used || !volumes[vi].mounted) return nsvErr;
    if (namep) c_to_pstr(volumes[vi].name, namep);
    if (vrefp) WR16(vrefp, (uint16_t)volumes[vi].ref);
    if (freep) WR32(freep, 1048576);
    return noErr;
}

int16_t ppc_SetVol(uint32_t namep, int16_t vref) {
    sync_env();
    char name[256] = "";
    if (namep) pstr_to_c(namep, name, sizeof name);
    return do_set_vol(name, vref);
}

int16_t ppc_FlushVol(uint32_t namep, int16_t vref) {
    sync_env();
    int vi;
    if (namep && RD8(namep)) {
        char name[256];
        pstr_to_c(namep, name, sizeof name);
        vi = volume_find_name(name);
        if (vi >= 0 && !volumes[vi].mounted) vi = -1;
    } else if (vref <= -100) {
        WorkDir *w = wd_of(vref);
        vi = w ? w->vol : -1;
    } else {
        vi = volume_find_ref(vref);
    }
    return do_flush_volume(vi);
}

int16_t ppc_UnmountVol(uint32_t namep, int16_t vref) {
    sync_env();
    char name[256] = "";
    if (namep) pstr_to_c(namep, name, sizeof name);
    return do_unmount_volume(name, vref);
}

int16_t ppc_Create(uint32_t pname, int16_t vref, uint32_t creator, uint32_t ftype) {
    sync_env();
    char name[256];
    pstr_to_c(pname, name, sizeof name);
    uint8_t info[16];
    memset(info, 0, sizeof info);
    info[0] = (uint8_t)(ftype >> 24); info[1] = (uint8_t)(ftype >> 16);
    info[2] = (uint8_t)(ftype >> 8); info[3] = (uint8_t)ftype;
    info[4] = (uint8_t)(creator >> 24); info[5] = (uint8_t)(creator >> 16);
    info[6] = (uint8_t)(creator >> 8); info[7] = (uint8_t)creator;
    return do_create_file(vref, 0, name, info, 0, NULL);
}

int16_t ppc_Open(int16_t vref, uint32_t pname, uint32_t refp) {
    sync_env();
    char name[256];
    pstr_to_c(pname, name, sizeof name);
    int16_t ref = 0, err = noErr;
    open_fork(vref, 0, name, 0, 0, &ref, &err);
    if (refp) WR16(refp, err == noErr ? (uint16_t)ref : 0);
    return err;
}

int16_t ppc_OpenRF(int16_t vref, uint32_t pname, uint32_t refp) {
    sync_env();
    char name[256];
    pstr_to_c(pname, name, sizeof name);
    int16_t ref = 0, err = noErr;
    open_fork(vref, 0, name, 0, 1, &ref, &err);
    if (refp) WR16(refp, err == noErr ? (uint16_t)ref : 0);
    return err;
}

int16_t ppc_FSDelete(int16_t vref, uint32_t pname) {
    sync_env();
    char name[256];
    pstr_to_c(pname, name, sizeof name);
    return do_delete(vref, 0, name);
}

int16_t ppc_Rename(int16_t vref, uint32_t pold, uint32_t pnew) {
    sync_env();
    char oldn[256], newn[256];
    pstr_to_c(pold, oldn, sizeof oldn);
    pstr_to_c(pnew, newn, sizeof newn);
    return do_rename(vref, 0, oldn, newn);
}

int16_t ppc_GetFInfo(int16_t vref, uint32_t pname, uint32_t info) {
    sync_env();
    char name[256];
    pstr_to_c(pname, name, sizeof name);
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int exists = 0;
    int err = build_path_ex(vref, 0, name, 0, full, sizeof full, parent, sizeof parent, leaf, sizeof leaf,
                            &exists, NULL, NULL);
    if (err != noErr) return (int16_t)err;
    if (!exists) return fnfErr;
    FileMeta m;
    get_meta(full, &m, NULL);
    if (info) for (int i = 0; i < 16; i++) WR8(info + (uint32_t)i, m.info[i]);
    return noErr;
}

int16_t ppc_SetFInfo(int16_t vref, uint32_t pname, uint32_t info) {
    sync_env();
    char name[256];
    pstr_to_c(pname, name, sizeof name);
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int exists = 0;
    int err = build_path_ex(vref, 0, name, 0, full, sizeof full, parent, sizeof parent, leaf, sizeof leaf,
                            &exists, NULL, NULL);
    if (err != noErr) return (int16_t)err;
    if (!exists) return fnfErr;
    uint8_t fi[16];
    for (int i = 0; i < 16; i++) fi[i] = info ? (uint8_t)RD8(info + (uint32_t)i) : 0;
    return set_meta_info_for(full, fi, 0, 0, 0);
}

int16_t ppc_SetFLock(int16_t vref, uint32_t pname) {
    sync_env();
    char name[256];
    pstr_to_c(pname, name, sizeof name);
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int exists = 0;
    int err = build_path_ex(vref, 0, name, 0, full, sizeof full, parent, sizeof parent, leaf, sizeof leaf,
                            &exists, NULL, NULL);
    if (err != noErr) return (int16_t)err;
    if (!exists) return fnfErr;
    FileMeta m;
    get_meta(full, &m, NULL);
    m.locked = 1;
    write_meta(full, &m);
    return noErr;
}

int16_t ppc_RstFLock(int16_t vref, uint32_t pname) {
    sync_env();
    char name[256];
    pstr_to_c(pname, name, sizeof name);
    char full[RT_PATH_MAX], parent[RT_PATH_MAX], leaf[256];
    int exists = 0;
    int err = build_path_ex(vref, 0, name, 0, full, sizeof full, parent, sizeof parent, leaf, sizeof leaf,
                            &exists, NULL, NULL);
    if (err != noErr) return (int16_t)err;
    if (!exists) return fnfErr;
    FileMeta m;
    get_meta(full, &m, NULL);
    m.locked = 0;
    write_meta(full, &m);
    return noErr;
}

int16_t ppc_FSRead(int16_t ref, uint32_t countp, uint32_t buf) {
    sync_env();
    HostFile *f = file_of(ref);
    if (!f) return rfNumErr;
    uint32_t want = RD32(countp), got = 0;
    if (rt_trace_traps) rt_log("FSRead ref=%d countp=%08X want=%u buf=%08X", ref, countp, want, buf);
    int16_t err = do_read(f, want, buf, 0, &got);
    WR32(countp, got);
    return err;
}

int16_t ppc_FSWrite(int16_t ref, uint32_t countp, uint32_t buf) {
    sync_env();
    HostFile *f = file_of(ref);
    if (!f) return rfNumErr;
    uint32_t put = 0;
    int16_t err = do_write(f, RD32(countp), buf, &put);
    WR32(countp, put);
    return err;
}

int16_t ppc_FSClose(int16_t ref) {
    sync_env();
    HostFile *f = file_of(ref);
    if (!f) return rfNumErr;
    close_fork(f);
    return noErr;
}

int16_t ppc_GetEOF(int16_t ref, uint32_t eofp) {
    sync_env();
    HostFile *f = file_of(ref);
    if (!f) return rfNumErr;
    int32_t eof = 0;
    int16_t err = do_get_eof(f, &eof);
    if (eofp) WR32(eofp, (uint32_t)eof);
    return err;
}

int16_t ppc_SetEOF(int16_t ref, int32_t size) {
    sync_env();
    HostFile *f = file_of(ref);
    if (!f) return rfNumErr;
    return do_set_eof(f, size);
}

int16_t ppc_GetFPos(int16_t ref, uint32_t posp) {
    sync_env();
    HostFile *f = file_of(ref);
    if (!f) return rfNumErr;
    int32_t pos = 0;
    int16_t err = do_get_fpos(f, &pos);
    if (posp) WR32(posp, (uint32_t)pos);
    return err;
}

int16_t ppc_SetFPos(int16_t ref, int16_t mode, int32_t off) {
    sync_env();
    HostFile *f = file_of(ref);
    if (!f) return rfNumErr;
    return (int16_t)do_seek(f, mode & 3, off);
}

int16_t ppc_GetVRefNum(int16_t ref, uint32_t vrefp) {
    sync_env();
    HostFile *f = file_of(ref);
    if (!f) return rfNumErr;
    if (vrefp) WR16(vrefp, (uint16_t)volumes[f->vol].ref);
    return noErr;
}

int16_t ppc_FindFolder(int16_t vref, uint32_t folderType, int create, uint32_t outVRef, uint32_t outDirID) {
    (void)vref; (void)folderType; (void)create;
    if (outVRef) WR16(outVRef, (uint16_t)-1);
    if (outDirID) WR32(outDirID, 2);
    return noErr;
}

int file_add_volume(const char *name, const char *host_dir, int16_t *vref_out) {
    sync_env();
    if (!name || !*name || !host_dir || !*host_dir) return paramErr;
    char resolved[RT_PATH_MAX];
    if (!resolve_existing(host_dir, resolved, sizeof resolved)) return fnfErr;
    PlatFsInfo st;
    if (plat_fs_stat(resolved, &st) != noErr || !st.is_dir) return dirNFErr;
    int vi = volume_find_name(name);
    if (vi < 0) {
        for (int i = 0; i < MAXVOLS; i++) {
            if (!volumes[i].used) { vi = i; break; }
        }
        if (vi < 0) return tmfoErr;
        volumes[vi].used = 1;
        volumes[vi].is_default = 0;
        volumes[vi].ref = next_vol_ref--;
        snprintf(volumes[vi].name, sizeof volumes[vi].name, "%.63s", name);
    }
    volumes[vi].mounted = 1;
    snprintf(volumes[vi].root, sizeof volumes[vi].root, "%s", resolved);
    volumes[vi].crdate = st.crdate;
    if (vref_out) *vref_out = volumes[vi].ref;
    return noErr;
}
