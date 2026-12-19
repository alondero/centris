/* POSIX File Manager backend (included by file.c on non-Windows hosts).
 * Mac file names are matched case-insensitively, and Finder type/creator bytes live in a
 * hidden .<name>.macfinder sidecar file next to the data file. */

#define IO_RESULT 16
#define IO_NAMEPTR 18
#define IO_VREFNUM 22
#define IO_REFNUM 24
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
#define IO_FLLGLEN 54
#define IO_FLPYLEN 58
#define IO_FLRLGLEN 64
#define IO_FLRPYLEN 68
#define IO_FLCRDAT 72
#define IO_FLMDDAT 76

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAXDIRS 16
static char dirs[MAXDIRS][RT_PATH_MAX];
static int ndirs;

#define MAXFILES 32
typedef struct { int fd; int used; int16_t vref; char path[RT_PATH_MAX]; } HostFile;
static HostFile files[MAXFILES];
#define REF_BASE 10

static char cur_dir[RT_PATH_MAX];

static const char *dir_for(int16_t vref) {
    if (vref <= -100 && vref > -100 - ndirs) return dirs[-100 - vref];
    return cur_dir[0] ? cur_dir : plat_data_dir();
}

void file_set_volume(int16_t vref) {
    if (vref <= -100 && vref > -100 - ndirs) snprintf(cur_dir, sizeof cur_dir, "%s", dirs[-100 - vref]);
    else cur_dir[0] = 0;
}

static int16_t vref_for_dir(const char *dir) {
    if (!rt_stricmp(dir, plat_data_dir())) return -1;
    for (int i = 0; i < ndirs; i++)
        if (!rt_stricmp(dirs[i], dir)) return (int16_t)(-100 - i);
    if (ndirs >= MAXDIRS) return -1;
    snprintf(dirs[ndirs], RT_PATH_MAX, "%s", dir);
    return (int16_t)(-100 - ndirs++);
}

static void path_append(char *built, size_t cap, const char *part) {
    size_t n = strlen(built);
    if (n && built[n - 1] != '/') {
        if (n + 1 < cap) built[n++] = '/';
        built[n] = 0;
    }
    strncat(built, part, cap - n - 1);
}

/* Mac file name (possibly a "Volume:Folder:name" path) to a host path. */
static void build_host_path(int16_t vref, const char *name, char *out, int max) {
    char built[RT_PATH_MAX];
    snprintf(built, sizeof built, "%s", dir_for(vref));
    const char *p = name;
    if (strchr(name, ':')) {
        char parts[4][128];
        int np = 0;
        while (p && *p && np < 4) {
            const char *colon = strchr(p, ':');
            int len = colon ? (int)(colon - p) : (int)strlen(p);
            if (len > 127) len = 127;
            memcpy(parts[np], p, len);
            parts[np][len] = 0;
            np++;
            p = colon ? colon + 1 : NULL;
        }
        for (int k = 0; k < np; k++) {
            char clean[128];
            int n = 0;
            for (const char *s = parts[k]; *s && n < 127; s++) clean[n++] = strchr("/\\*?\"<>|", *s) ? '_' : *s;
            clean[n] = 0;
            if (n == 0) continue;
            path_append(built, sizeof built, clean);
            if (k < np - 1) mkdir(built, 0777);
        }
    } else {
        char clean[256];
        int n = 0;
        for (const char *s = name; *s && n < 255; s++) clean[n++] = strchr("/\\*?\"<>|", *s) ? '_' : *s;
        clean[n] = 0;
        path_append(built, sizeof built, clean);
    }
    snprintf(out, max, "%s", built);
}

static void host_path(int16_t vref, uint32_t pname, char *out, int max) {
    char name[256];
    pstr_to_c(pname, name, sizeof name);
    build_host_path(vref, name, out, max);
}

void host_mac_path_vref(int16_t vref, const char *name, char *out, int max) {
    build_host_path(vref, name, out, max);
}

void host_mac_path(const char *name, char *out, int max) {
    host_mac_path_vref(-1, name, out, max);
}

/* Resolve a path the way a case-insensitive Mac volume would: exact first, then match each
 * component against the directory's entries. */
static int resolve_ci(const char *in, char *out, int max) {
    if (access(in, F_OK) == 0) {
        snprintf(out, max, "%s", in);
        return 1;
    }
    char work[RT_PATH_MAX], built[RT_PATH_MAX] = "";
    snprintf(work, sizeof work, "%s", in);
    char *p = work;
    if (*p == '/') {
        snprintf(built, sizeof built, "/");
        p++;
    }
    while (*p) {
        char *slash = strchr(p, '/');
        if (slash) *slash = 0;
        if (*p) {
            char candidate[RT_PATH_MAX];
            if (built[0])
                snprintf(candidate, sizeof candidate, "%s%s%s", built, strcmp(built, "/") == 0 ? "" : "/", p);
            else
                snprintf(candidate, sizeof candidate, "%s", p);
            if (access(candidate, F_OK) != 0) {
                char parent[RT_PATH_MAX];
                snprintf(parent, sizeof parent, "%s", built[0] ? built : ".");
                DIR *d = opendir(parent);
                char match[256] = "";
                if (d) {
                    struct dirent *de;
                    while ((de = readdir(d))) {
                        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
                        if (de->d_name[0] == '.' && p[0] != '.') continue;
                        if (!rt_stricmp(de->d_name, p)) {
                            snprintf(match, sizeof match, "%s", de->d_name);
                            if (!strcmp(de->d_name, p)) break;
                        }
                    }
                    closedir(d);
                }
                if (!match[0]) return 0;
                if (built[0])
                    snprintf(candidate, sizeof candidate, "%s%s%s", built, strcmp(built, "/") == 0 ? "" : "/", match);
                else
                    snprintf(candidate, sizeof candidate, "%s", match);
            }
            snprintf(built, sizeof built, "%s", candidate);
        }
        if (slash) p = slash + 1;
        else break;
    }
    if (!built[0]) return 0;
    snprintf(out, max, "%s", built);
    return 1;
}

static int exists_ci(const char *path) {
    char resolved[RT_PATH_MAX];
    return resolve_ci(path, resolved, sizeof resolved) && access(resolved, F_OK) == 0;
}

static int16_t err_from_errno(int e) {
    switch (e) {
    case ENOENT: return fnfErr;
    case ENOTDIR: return dirNFErr;
    case EACCES:
    case EPERM:
    case EROFS: return permErr;
    case EBUSY:
    case ETXTBSY: return fBsyErr;
    case EEXIST: return dupFNErr;
    case ENOSPC: return -34;
    default: return ioErr;
    }
}

static void result(uint32_t pb, int16_t err) {
    WR16(pb + IO_RESULT, (uint16_t)err);
    D(0) = (uint32_t)(int32_t)err;
}

static HostFile *file_of(int16_t ref) {
    int i = ref - REF_BASE;
    if (i < 0 || i >= MAXFILES || !files[i].used) return NULL;
    return &files[i];
}

static void finder_sidecar(const char *path, char *out, int max) {
    const char *base = rt_path_base(path);
    size_t dlen = (size_t)(base - path);
    snprintf(out, max, "%.*s.%s.macfinder", (int)dlen, path, base);
}

static void get_finder_info(const char *path, uint8_t info[8]) {
    char ads[RT_PATH_MAX + 300];
    finder_sidecar(path, ads, sizeof ads);
    memcpy(info, "TEXT????", 8);
    FILE *f = fopen(ads, "rb");
    if (!f) return;
    uint8_t buf[8];
    if (fread(buf, 1, 8, f) == 8) memcpy(info, buf, 8);
    fclose(f);
}

static void set_finder_info(const char *path, const uint8_t info[8]) {
    char ads[RT_PATH_MAX + 300];
    finder_sidecar(path, ads, sizeof ads);
    FILE *f = fopen(ads, "wb");
    if (!f) return;
    fwrite(info, 1, 8, f);
    fclose(f);
}

static uint32_t mac_time(time_t t) {
    long long v = (long long)t + 2082844800LL;
    return (uint32_t)v;
}

static HostFile *host_open_path(const char *path, int perm, int16_t *err) {
    char resolved[RT_PATH_MAX];
    const char *use = resolve_ci(path, resolved, sizeof resolved) ? resolved : path;
    int flags = (perm == 1) ? O_RDONLY : (perm == 2) ? O_WRONLY : O_RDWR;
    int fd = open(use, flags);
    if (fd < 0 && perm == 0) fd = open(use, O_RDONLY);
    if (fd < 0) {
        *err = err_from_errno(errno);
        return NULL;
    }
    for (int i = 0; i < MAXFILES; i++)
        if (!files[i].used) {
            files[i].used = 1;
            files[i].fd = fd;
            snprintf(files[i].path, sizeof files[i].path, "%s", use);
            *err = noErr;
            return &files[i];
        }
    close(fd);
    *err = tmfoErr;
    return NULL;
}

static int16_t ref_of(HostFile *f) { return (int16_t)(REF_BASE + (int)(f - files)); }

static void open_common(uint32_t pb, int16_t vref, uint32_t name) {
    char path[RT_PATH_MAX];
    host_path(vref, name, path, sizeof path);
    int perm = RD8(pb + IO_PERMSSN);
    int16_t err = noErr;
    HostFile *f = host_open_path(path, perm, &err);
    if (!f) {
        WR16(pb + IO_REFNUM, 0);
        result(pb, err);
        return;
    }
    f->vref = vref;
    WR16(pb + IO_REFNUM, (uint16_t)ref_of(f));
    result(pb, noErr);
}

void t_Open(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    open_common(pb, (int16_t)RD16(pb + IO_VREFNUM), RD32(pb + IO_NAMEPTR));
}

void t_Close(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    HostFile *f = file_of((int16_t)RD16(pb + IO_REFNUM));
    if (!f) { result(pb, rfNumErr); return; }
    close(f->fd);
    f->fd = -1;
    f->used = 0;
    result(pb, noErr);
}

static void seek(HostFile *f, uint32_t pb) {
    int mode = RD16(pb + IO_POSMODE) & 3;
    int32_t off = (int32_t)RD32(pb + IO_POSOFFSET);
    if (mode == 0) off = 0;
    int how = mode == 1 ? SEEK_SET : mode == 2 ? SEEK_END : SEEK_CUR;
    lseek(f->fd, (off_t)off, how);
}

void t_Read(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    HostFile *f = file_of((int16_t)RD16(pb + IO_REFNUM));
    if (!f) { result(pb, rfNumErr); return; }
    seek(f, pb);
    uint32_t want = RD32(pb + IO_REQCOUNT), buf = RD32(pb + IO_BUFFER) & ADDR_MASK;
    uint16_t mode = (uint16_t)RD16(pb + IO_POSMODE);
    uint32_t got = 0;
    int io_error = 0;
    if (mode & 0x80) {
        uint8_t nl = (uint8_t)(mode >> 8);
        while (got < want) {
            uint8_t b = 0;
            ssize_t n = read(f->fd, &b, 1);
            if (n < 0) { if (errno == EINTR) continue; io_error = 1; break; }
            if (n == 0) break;
            mem[buf + got++] = b;
            if (b == nl) break;
        }
    } else {
        while (got < want) {
            ssize_t n = read(f->fd, mem + buf + got, want - got);
            if (n < 0) { if (errno == EINTR) continue; io_error = 1; break; }
            if (n == 0) break;
            got += (uint32_t)n;
        }
    }
    WR32(pb + IO_ACTCOUNT, got);
    WR32(pb + IO_POSOFFSET, (uint32_t)lseek(f->fd, 0, SEEK_CUR));
    int hit_nl = (mode & 0x80) && got > 0 && mem[buf + got - 1] == (uint8_t)(mode >> 8);
    result(pb, io_error ? ioErr : (got < want && !hit_nl ? eofErr : noErr));
}

void t_Write(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    HostFile *f = file_of((int16_t)RD16(pb + IO_REFNUM));
    if (!f) { result(pb, rfNumErr); return; }
    seek(f, pb);
    uint32_t want = RD32(pb + IO_REQCOUNT), buf = RD32(pb + IO_BUFFER) & ADDR_MASK;
    uint32_t put = 0;
    int ok = 1;
    while (put < want) {
        ssize_t n = write(f->fd, mem + buf + put, want - put);
        if (n < 0) { if (errno == EINTR) continue; ok = 0; break; }
        if (n == 0) { ok = 0; break; }
        put += (uint32_t)n;
    }
    WR32(pb + IO_ACTCOUNT, put);
    WR32(pb + IO_POSOFFSET, (uint32_t)lseek(f->fd, 0, SEEK_CUR));
    result(pb, ok ? noErr : (int16_t)wrPermErr);
}

void t_Create(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    char path[RT_PATH_MAX], resolved[RT_PATH_MAX];
    host_path((int16_t)RD16(pb + IO_VREFNUM), RD32(pb + IO_NAMEPTR), path, sizeof path);
    if (resolve_ci(path, resolved, sizeof resolved)) { result(pb, dupFNErr); return; }
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd < 0) { result(pb, err_from_errno(errno)); return; }
    close(fd);
    result(pb, noErr);
}

static int16_t delete_path(const char *path) {
    char resolved[RT_PATH_MAX];
    const char *use = resolve_ci(path, resolved, sizeof resolved) ? resolved : path;
    if (unlink(use) != 0) return err_from_errno(errno);
    char ads[RT_PATH_MAX + 300];
    finder_sidecar(use, ads, sizeof ads);
    unlink(ads);
    return noErr;
}

void t_Delete(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    char path[RT_PATH_MAX];
    host_path((int16_t)RD16(pb + IO_VREFNUM), RD32(pb + IO_NAMEPTR), path, sizeof path);
    result(pb, delete_path(path));
}

static void fill_info(uint32_t pb, const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) { result(pb, err_from_errno(errno)); return; }
    uint8_t info[8];
    get_finder_info(path, info);
    WR8(pb + IO_FLATTRIB, 0);
    for (int i = 0; i < 16; i++) WR8(pb + IO_FLFNDRINFO + i, 0);
    for (int i = 0; i < 8; i++) WR8(pb + IO_FLFNDRINFO + i, info[i]);
    uint32_t size = (uint32_t)st.st_size;
    WR32(pb + IO_FLLGLEN, size);
    WR32(pb + IO_FLPYLEN, (size + 511) & ~511u);
    WR32(pb + IO_FLRLGLEN, 0);
    WR32(pb + IO_FLRPYLEN, 0);
    WR32(pb + IO_FLCRDAT, mac_time(st.st_ctime));
    WR32(pb + IO_FLMDDAT, mac_time(st.st_mtime));
    result(pb, noErr);
}

static int compare_names(const void *a, const void *b) {
    return strcmp((const char *)a, (const char *)b);
}

void t_GetFileInfo(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    int16_t vref = (int16_t)RD16(pb + IO_VREFNUM);
    int16_t index = (int16_t)RD16(pb + IO_FDIRINDEX);
    char path[RT_PATH_MAX];
    if (index > 0) {
        static char names[256][256];
        int count = 0;
        DIR *d = opendir(dir_for(vref));
        if (d) {
            struct dirent *de;
            while ((de = readdir(d)) && count < 256) {
                if (de->d_name[0] == '.') continue;
                char full[RT_PATH_MAX];
                snprintf(full, sizeof full, "%s/%s", dir_for(vref), de->d_name);
                struct stat st;
                if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) continue;
                snprintf(names[count], sizeof names[count], "%s", de->d_name);
                count++;
            }
            closedir(d);
        }
        if (count > 1) qsort(names, (size_t)count, sizeof names[0], compare_names);
        if (index > count) { result(pb, fnfErr); return; }
        uint32_t np = RD32(pb + IO_NAMEPTR);
        if (np) c_to_pstr(names[index - 1], np);
        snprintf(path, sizeof path, "%s/%s", dir_for(vref), names[index - 1]);
        fill_info(pb, path);
        return;
    }
    {
        char resolved[RT_PATH_MAX];
        host_path(vref, RD32(pb + IO_NAMEPTR), path, sizeof path);
        if (!resolve_ci(path, resolved, sizeof resolved)) { result(pb, fnfErr); return; }
        fill_info(pb, resolved);
    }
}

void t_SetFileInfo(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    char path[RT_PATH_MAX], resolved[RT_PATH_MAX];
    host_path((int16_t)RD16(pb + IO_VREFNUM), RD32(pb + IO_NAMEPTR), path, sizeof path);
    if (!resolve_ci(path, resolved, sizeof resolved)) { result(pb, fnfErr); return; }
    struct stat st;
    if (stat(resolved, &st) != 0) { result(pb, err_from_errno(errno)); return; }
    uint8_t info[8];
    for (int i = 0; i < 8; i++) info[i] = (uint8_t)RD8(pb + IO_FLFNDRINFO + i);
    set_finder_info(resolved, info);
    result(pb, noErr);
}

void t_GetEOF(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    HostFile *f = file_of((int16_t)RD16(pb + IO_REFNUM));
    if (!f) { result(pb, rfNumErr); return; }
    struct stat st;
    if (fstat(f->fd, &st) != 0) { result(pb, ioErr); return; }
    WR32(pb + IO_MISC, (uint32_t)st.st_size);
    result(pb, noErr);
}

void t_SetEOF(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    HostFile *f = file_of((int16_t)RD16(pb + IO_REFNUM));
    if (!f) { result(pb, rfNumErr); return; }
    off_t cur = lseek(f->fd, 0, SEEK_CUR);
    if (cur < 0) { result(pb, ioErr); return; }
    int ok = ftruncate(f->fd, (off_t)RD32(pb + IO_MISC)) == 0;
    lseek(f->fd, cur, SEEK_SET);
    result(pb, ok ? noErr : (int16_t)ioErr);
}

void t_FlushVol(uint32_t op) { (void)op; result(A(0), noErr); }

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static int openrf_allowed(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return 0;
    if (st.st_size == 0) return 1;
    if (st.st_size < 16) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint8_t h[16];
    int got = (int)fread(h, 1, sizeof h, f);
    fclose(f);
    if (got != (int)sizeof h) return 0;
    uint32_t data_off = be32(h), map_off = be32(h + 4);
    uint32_t data_len = be32(h + 8), map_len = be32(h + 12);
    if (data_off < 16 || map_off < 16) return 0;
    return (uint64_t)data_off + data_len <= (uint64_t)st.st_size &&
           (uint64_t)map_off + map_len <= (uint64_t)st.st_size;
}

void t_OpenRF(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    if (!pb) { D(0) = (uint32_t)(int32_t)fnfErr; return; }
    WR16(pb + IO_REFNUM, 0);
    int16_t vref = (int16_t)RD16(pb + IO_VREFNUM);
    uint32_t name = RD32(pb + IO_NAMEPTR);
    if (!name) { result(pb, fnfErr); return; }
    char path[RT_PATH_MAX], resolved[RT_PATH_MAX];
    host_path(vref, name, path, sizeof path);
    const char *use = resolve_ci(path, resolved, sizeof resolved) ? resolved : path;
    if (!openrf_allowed(use)) { result(pb, fnfErr); return; }
    open_common(pb, vref, name);
}

void t_GetFPos(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    HostFile *f = file_of((int16_t)RD16(pb + IO_REFNUM));
    if (!f) { result(pb, rfNumErr); return; }
    off_t pos = lseek(f->fd, 0, SEEK_CUR);
    if (pos < 0) { result(pb, ioErr); return; }
    WR32(pb + IO_POSOFFSET, (uint32_t)pos);
    result(pb, noErr);
}

void t_SetFPos(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    int16_t err = ppc_SetFPos((int16_t)RD16(pb + IO_REFNUM), (int16_t)RD16(pb + IO_POSMODE),
                              (int32_t)RD32(pb + IO_POSOFFSET));
    result(pb, err);
}

static int known_vref(int16_t vref) {
    return vref == 0 || vref == -1 || (vref <= -100 && vref > -100 - ndirs);
}

static void pb_open_wd(uint32_t pb) {
    int16_t vref = (int16_t)RD16(pb + IO_VREFNUM);
    if (!known_vref(vref)) { result(pb, nsvErr); return; }
    WR16(pb + IO_VREFNUM, (uint16_t)(vref ? vref : -1));
    result(pb, noErr);
}

static void pb_get_wd_info(uint32_t pb) {
    int16_t vref = (int16_t)RD16(pb + IO_VREFNUM);
    int16_t index = (int16_t)RD16(pb + 26);
    if (index > 0) {
        if (index > ndirs) { result(pb, nsvErr); return; }
        vref = (int16_t)(-100 - (index - 1));
    } else if (!known_vref(vref)) {
        result(pb, nsvErr);
        return;
    }
    uint32_t name = RD32(pb + IO_NAMEPTR);
    if (name) c_to_pstr("Macintosh HD", name);
    WR16(pb + IO_VREFNUM, (uint16_t)(vref ? vref : -1));
    WR16(pb + 32, 0xFFFF);
    WR32(pb + 48, 2);
    result(pb, noErr);
}

static void pb_get_fcb_info(uint32_t pb) {
    int16_t ref = (int16_t)RD16(pb + IO_REFNUM);
    int16_t index = (int16_t)RD16(pb + 28);
    HostFile *f = NULL;
    int actual_ref = ref;
    if (ref) {
        f = file_of(ref);
    } else if (index > 0) {
        int seen = 0;
        for (int i = 0; i < MAXFILES; i++)
            if (files[i].used && ++seen == index) {
                f = &files[i];
                actual_ref = REF_BASE + i;
                break;
            }
    }
    if (!f) { result(pb, fnfErr); return; }
    uint32_t name = RD32(pb + IO_NAMEPTR);
    if (name) c_to_pstr(rt_path_base(f->path), name);
    struct stat st;
    if (fstat(f->fd, &st) != 0) { result(pb, ioErr); return; }
    off_t pos = lseek(f->fd, 0, SEEK_CUR);
    if (pos < 0) { result(pb, ioErr); return; }
    WR16(pb + IO_REFNUM, (uint16_t)actual_ref);
    WR32(pb + 32, (uint32_t)actual_ref);
    WR16(pb + 36, 0);
    WR16(pb + 38, 0);
    WR32(pb + 40, (uint32_t)st.st_size);
    WR32(pb + 44, (uint32_t)((st.st_size + 511) & ~511));
    WR32(pb + 48, (uint32_t)pos);
    WR16(pb + 52, 0xFFFF);
    WR32(pb + 54, 512);
    WR32(pb + 58, 2);
    result(pb, noErr);
}

static void pb_get_vol_parms(uint32_t pb) {
    uint32_t buf = RD32(pb + IO_BUFFER);
    uint32_t req = RD32(pb + IO_REQCOUNT);
    if (!buf || req < 6) { result(pb, paramErr); return; }
    WR16(buf, 1);
    WR32(buf + 2, 0);
    if (req >= 22) {
        WR32(buf + 6, 0);
        WR32(buf + 10, 0);
        WR32(buf + 14, 0);
        WR16(buf + 18, 0);
        WR32(pb + IO_ACTCOUNT, 22);
    } else {
        WR32(pb + IO_ACTCOUNT, req);
    }
    result(pb, noErr);
}

void t_FSDispatch(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    switch (D(0) & 0xFFFF) {
    case 0x01: pb_open_wd(pb); break;
    case 0x02: result(pb, noErr); break;
    case 0x07: pb_get_wd_info(pb); break;
    case 0x08: pb_get_fcb_info(pb); break;
    case 0x30: pb_get_vol_parms(pb); break;
    case 0x1A: /* PBHOpenDF */
        open_common(pb, (int16_t)RD16(pb + IO_VREFNUM), RD32(pb + IO_NAMEPTR));
        break;
    default: rt_fatal("FSDispatch selector %04X not implemented", D(0) & 0xFFFF);
    }
}

void t_HighLevelFSDispatch(uint32_t op) {
    (void)op;
    uint32_t sel = D(0) & 0xFF;
    if (sel != 1) rt_fatal("HighLevelFSDispatch selector %u not implemented", sel);
    uint32_t spec = pop_l(), name = pop_l();
    pop_l();
    int16_t vref = pop_w();
    char path[RT_PATH_MAX], cname[256];
    host_path(vref, name, path, sizeof path);
    pstr_to_c(name, cname, sizeof cname);
    const char *base = strrchr(cname, ':');
    WR16(spec, (uint16_t)(vref ? vref : -1));
    WR32(spec + 2, 2);
    c_to_pstr(base ? base + 1 : cname, spec + 6);
    int16_t err = exists_ci(path) ? noErr : fnfErr;
    ret_w((uint16_t)err);
    D(0) = (uint32_t)(int32_t)err;
}

/* ---- Standard File ------------------------------------------------------------------------- */
static void fill_reply(uint32_t reply, int good, const char *path) {
    for (int i = 0; i < 74; i++) WR8(reply + i, 0);
    WR8(reply, good ? 1 : 0);
    if (!good) return;
    char dir[RT_PATH_MAX];
    snprintf(dir, sizeof dir, "%s", path);
    char *slash = NULL;
    for (char *s = dir; *s; s++)
        if (*s == '/' || *s == '\\') slash = s;
    const char *name = slash ? slash + 1 : path;
    if (slash) *slash = 0;
    char nm[64];
    snprintf(nm, sizeof nm, "%.63s", name);
    uint8_t info[8];
    get_finder_info(path, info);
    for (int i = 0; i < 4; i++) WR8(reply + 2 + i, info[i]);
    WR16(reply + 6, (uint16_t)vref_for_dir(slash ? dir : plat_data_dir()));
    c_to_pstr(nm, reply + 10);
}

void t_Pack3(uint32_t op) {
    (void)op;
    uint16_t sel = (uint16_t)pop_w();
    char out[RT_PATH_MAX], prompt[256] = "", def[256] = "";
    if (sel == 1) {
        uint32_t reply = pop_l();
        pop_l();
        uint32_t orig = pop_l(), pr = pop_l();
        pop_l();
        if (pr) pstr_to_c(pr, prompt, sizeof prompt);
        if (orig) pstr_to_c(orig, def, sizeof def);
        int ok = plat_file_dialog(1, prompt, def, out, sizeof out);
        fill_reply(reply, ok, out);
    } else if (sel == 2) {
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
    } else {
        rt_fatal("Standard File selector %u not implemented", sel);
    }
}

void file_register(void) {
    TB(0xA000, t_Open);
    TB(0xA001, t_Close);
    TB(0xA002, t_Read);
    TB(0xA003, t_Write);
    TB(0xA008, t_Create);
    TB(0xA009, t_Delete);
    TB(0xA00A, t_OpenRF);
    TB(0xA00C, t_GetFileInfo);
    TB(0xA00D, t_SetFileInfo);
    TB(0xA011, t_GetEOF);
    TB(0xA012, t_SetEOF);
    TB(0xA013, t_FlushVol);
    TB(0xA018, t_GetFPos);
    TB(0xA044, t_SetFPos);
    TB(0xA060, t_FSDispatch);
    TB(0xAA52, t_HighLevelFSDispatch);
    TB(0xA9EA, t_Pack3);
}

void ppc_fill_std_reply(uint32_t reply, const char *path, int replacing) {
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
    snprintf(name, sizeof name, "%s", base);
    uint8_t fi[8];
    get_finder_info(path, fi);
    WR8(reply, 1);
    WR8(reply + 1, replacing ? 1 : 0);
    for (int i = 0; i < 4; i++) WR8(reply + 2 + i, fi[i]);
    WR16(reply + 6, (uint16_t)vref_for_dir(dir));
    WR32(reply + 8, 2);
    c_to_pstr(name, reply + 12);
    WR16(reply + 76, 0);
    WR16(reply + 78, 0);
}

/* ---- PPC high-level File Manager helpers --------------------------------------- */
static void spec_path(uint32_t spec, char *path, int max) {
    int16_t vref = (int16_t)RD16(spec);
    host_path(vref, spec + 6, path, max);
}

int16_t ppc_FSpOpenDF(uint32_t spec, int perm, uint32_t refp) {
    char path[RT_PATH_MAX];
    int16_t err = noErr;
    spec_path(spec, path, sizeof path);
    if (rt_trace_traps) rt_log("FSpOpenDF spec=%08X path=%s perm=%d", spec, path, perm);
    HostFile *f = host_open_path(path, perm, &err);
    if (!f) { if (refp) WR16(refp, 0); return err; }
    if (refp) WR16(refp, (uint16_t)ref_of(f));
    return noErr;
}

int16_t ppc_FSpCreate(uint32_t spec, uint32_t creator, uint32_t ftype, int script) {
    (void)script;
    char path[RT_PATH_MAX], resolved[RT_PATH_MAX];
    spec_path(spec, path, sizeof path);
    if (resolve_ci(path, resolved, sizeof resolved)) return dupFNErr;
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd < 0) return err_from_errno(errno);
    close(fd);
    uint8_t info[8] = {(uint8_t)(ftype >> 24), (uint8_t)(ftype >> 16), (uint8_t)(ftype >> 8), (uint8_t)ftype,
                       (uint8_t)(creator >> 24), (uint8_t)(creator >> 16), (uint8_t)(creator >> 8), (uint8_t)creator};
    set_finder_info(path, info);
    return noErr;
}

int16_t ppc_FSpDelete(uint32_t spec) {
    char path[RT_PATH_MAX];
    spec_path(spec, path, sizeof path);
    return delete_path(path);
}

int16_t ppc_FSpGetFInfo(uint32_t spec, uint32_t info) {
    char path[RT_PATH_MAX], resolved[RT_PATH_MAX];
    spec_path(spec, path, sizeof path);
    if (!resolve_ci(path, resolved, sizeof resolved) || access(resolved, F_OK) != 0) return fnfErr;
    uint8_t fi[8];
    get_finder_info(resolved, fi);
    for (int i = 0; i < 8; i++) WR8(info + i, fi[i]);
    WR16(info + 8, 0);
    WR32(info + 10, 0);
    WR16(info + 14, 0);
    return noErr;
}

int16_t ppc_HOpen(int16_t vref, int32_t dirID, uint32_t pname, int perm, uint32_t refp) {
    (void)dirID;
    char path[RT_PATH_MAX];
    int16_t err = noErr;
    host_path(vref, pname, path, sizeof path);
    HostFile *f = host_open_path(path, perm, &err);
    if (!f) { if (refp) WR16(refp, 0); return err; }
    if (refp) WR16(refp, (uint16_t)ref_of(f));
    return noErr;
}

int16_t ppc_HCreate(int16_t vref, int32_t dirID, uint32_t pname, uint32_t creator, uint32_t ftype) {
    (void)dirID;
    char path[RT_PATH_MAX], resolved[RT_PATH_MAX];
    host_path(vref, pname, path, sizeof path);
    if (resolve_ci(path, resolved, sizeof resolved)) return dupFNErr;
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd < 0) return err_from_errno(errno);
    close(fd);
    uint8_t info[8] = {(uint8_t)(ftype >> 24), (uint8_t)(ftype >> 16), (uint8_t)(ftype >> 8), (uint8_t)ftype,
                       (uint8_t)(creator >> 24), (uint8_t)(creator >> 16), (uint8_t)(creator >> 8), (uint8_t)creator};
    set_finder_info(path, info);
    return noErr;
}

int16_t ppc_HDelete(int16_t vref, int32_t dirID, uint32_t pname) {
    (void)dirID;
    char path[RT_PATH_MAX];
    host_path(vref, pname, path, sizeof path);
    return delete_path(path);
}

int16_t ppc_HGetFInfo(int16_t vref, int32_t dirID, uint32_t pname, uint32_t info) {
    (void)dirID;
    char path[RT_PATH_MAX], resolved[RT_PATH_MAX];
    host_path(vref, pname, path, sizeof path);
    if (!resolve_ci(path, resolved, sizeof resolved) || access(resolved, F_OK) != 0) return fnfErr;
    uint8_t fi[8];
    get_finder_info(resolved, fi);
    for (int i = 0; i < 8; i++) WR8(info + i, fi[i]);
    WR16(info + 8, 0);
    WR32(info + 10, 0);
    WR16(info + 14, 0);
    return noErr;
}

int16_t ppc_HSetFInfo(int16_t vref, int32_t dirID, uint32_t pname, uint32_t info) {
    (void)dirID;
    char path[RT_PATH_MAX], resolved[RT_PATH_MAX];
    host_path(vref, pname, path, sizeof path);
    if (!resolve_ci(path, resolved, sizeof resolved) || access(resolved, F_OK) != 0) return fnfErr;
    uint8_t fi[8];
    for (int i = 0; i < 8; i++) fi[i] = (uint8_t)RD8(info + i);
    set_finder_info(resolved, fi);
    return noErr;
}

int16_t ppc_FSRead(int16_t ref, uint32_t countp, uint32_t buf) {
    HostFile *f = file_of(ref);
    if (!f) return rfNumErr;
    uint32_t want = RD32(countp), got = 0;
    if (rt_trace_traps) rt_log("FSRead ref=%d countp=%08X want=%u buf=%08X", ref, countp, want, buf);
    uint32_t addr = buf & ADDR_MASK;
    while (got < want) {
        ssize_t n = read(f->fd, mem + addr + got, want - got);
        if (n < 0) { if (errno == EINTR) continue; break; }
        if (n == 0) break;
        got += (uint32_t)n;
    }
    if (rt_trace_traps) rt_log("  FSRead got=%u first=%02X %02X %02X %02X", got, mem[addr], mem[(addr+1)&ADDR_MASK], mem[(addr+2)&ADDR_MASK], mem[(addr+3)&ADDR_MASK]);
    WR32(countp, got);
    return (got < want) ? eofErr : noErr;
}

int16_t ppc_FSWrite(int16_t ref, uint32_t countp, uint32_t buf) {
    HostFile *f = file_of(ref);
    if (!f) return rfNumErr;
    uint32_t want = RD32(countp), put = 0;
    uint32_t addr = buf & ADDR_MASK;
    int ok = 1;
    while (put < want) {
        ssize_t n = write(f->fd, mem + addr + put, want - put);
        if (n < 0) { if (errno == EINTR) continue; ok = 0; break; }
        if (n == 0) { ok = 0; break; }
        put += (uint32_t)n;
    }
    WR32(countp, put);
    return ok ? noErr : wrPermErr;
}

int16_t ppc_FSClose(int16_t ref) {
    HostFile *f = file_of(ref);
    if (!f) return rfNumErr;
    close(f->fd);
    f->fd = -1;
    f->used = 0;
    return noErr;
}

int16_t ppc_GetEOF(int16_t ref, uint32_t eofp) {
    HostFile *f = file_of(ref);
    if (!f) return rfNumErr;
    if (eofp) {
        struct stat st;
        if (fstat(f->fd, &st) != 0) return ioErr;
        WR32(eofp, (uint32_t)st.st_size);
    }
    return noErr;
}

int16_t ppc_SetFPos(int16_t ref, int16_t mode, int32_t off) {
    HostFile *f = file_of(ref);
    if (!f) return rfNumErr;
    if (mode == 0) return noErr;
    int how = mode == 1 ? SEEK_SET : mode == 2 ? SEEK_END : SEEK_CUR;
    if (lseek(f->fd, (off_t)off, how) < 0) return ioErr;
    return noErr;
}

int16_t ppc_FindFolder(int16_t vref, uint32_t folderType, int create, uint32_t outVRef, uint32_t outDirID) {
    (void)vref; (void)folderType; (void)create;
    if (outVRef) WR16(outVRef, (uint16_t)-1);
    if (outDirID) WR32(outDirID, 2);
    return noErr;
}
