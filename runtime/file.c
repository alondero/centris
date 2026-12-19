/* File Manager (data forks only) and Standard File, backed by host directories.
 * Volume reference 0/-1 is the game's data folder; Standard File registers any other
 * folder the user picks as a working-directory reference number. */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "runtime.h"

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
#define IO_FLNUM 48
#define IO_FLLGLEN 54
#define IO_FLPYLEN 58
#define IO_FLRLGLEN 64
#define IO_FLRPYLEN 68
#define IO_FLCRDAT 72
#define IO_FLMDDAT 76

#define MAXDIRS 16
static char dirs[MAXDIRS][MAX_PATH];
static int ndirs;

#define MAXFILES 32
typedef struct { HANDLE h; int used; int16_t vref; char path[MAX_PATH]; } HostFile;
static HostFile files[MAXFILES];
#define REF_BASE 10

static char cur_dir[MAX_PATH];

static const char *dir_for(int16_t vref) {
    if (vref <= -100 && vref > -100 - ndirs) return dirs[-100 - vref];
    return cur_dir[0] ? cur_dir : plat_data_dir();
}

void file_set_volume(int16_t vref) {
    if (vref <= -100 && vref > -100 - ndirs) snprintf(cur_dir, sizeof cur_dir, "%s", dirs[-100 - vref]);
    else cur_dir[0] = 0;
}

static int16_t vref_for_dir(const char *dir) {
    if (!_stricmp(dir, plat_data_dir())) return -1;
    for (int i = 0; i < ndirs; i++)
        if (!_stricmp(dirs[i], dir)) return (int16_t)(-100 - i);
    if (ndirs >= MAXDIRS) return -1;
    snprintf(dirs[ndirs], MAX_PATH, "%s", dir);
    return (int16_t)(-100 - ndirs++);
}

/* Mac file name (possibly a "Volume:Folder:name" path) to a host path. */
static void build_host_path(int16_t vref, const char *name, char *out, int max) {
    char built[MAX_PATH];
    snprintf(built, sizeof built, "%s", dir_for(vref));
    const char *p = name;
    if (strchr(name, ':')) {
        /* "folder:file" path: treat all but the last component as subdirectories. */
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
            if (k < np - 1) {
                strncat(built, "\\", sizeof built - strlen(built) - 1);
                strncat(built, clean, sizeof built - strlen(built) - 1);
                CreateDirectoryA(built, NULL);
            } else {
                strncat(built, "\\", sizeof built - strlen(built) - 1);
                strncat(built, clean, sizeof built - strlen(built) - 1);
            }
        }
    } else {
        char clean[256];
        int n = 0;
        for (const char *s = name; *s && n < 255; s++) clean[n++] = strchr("/\\*?\"<>|", *s) ? '_' : *s;
        clean[n] = 0;
        strncat(built, "\\", sizeof built - strlen(built) - 1);
        strncat(built, clean, sizeof built - strlen(built) - 1);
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

static int16_t err_from_win(void) {
    DWORD e = GetLastError();
    switch (e) {
    case ERROR_FILE_NOT_FOUND: return fnfErr;
    case ERROR_PATH_NOT_FOUND: return dirNFErr;
    case ERROR_ACCESS_DENIED: return permErr;
    case ERROR_SHARING_VIOLATION: return fBsyErr;
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS: return dupFNErr;
    case ERROR_DISK_FULL: return -34;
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

/* Finder type/creator are kept in an NTFS alternate data stream next to the data. */
static void get_finder_info(const char *path, uint8_t info[8]) {
    char ads[MAX_PATH + 32];
    snprintf(ads, sizeof ads, "%s:MacFinderInfo", path);
    memcpy(info, "TEXT????", 8);
    HANDLE h = CreateFileA(ads, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD got = 0;
    uint8_t buf[8];
    if (ReadFile(h, buf, 8, &got, NULL) && got == 8) memcpy(info, buf, 8);
    CloseHandle(h);
}

static void set_finder_info(const char *path, const uint8_t info[8]) {
    char ads[MAX_PATH + 32];
    snprintf(ads, sizeof ads, "%s:MacFinderInfo", path);
    HANDLE h = CreateFileA(ads, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD put;
    WriteFile(h, info, 8, &put, NULL);
    CloseHandle(h);
}

static uint32_t mac_time(const FILETIME *ft) {
    ULARGE_INTEGER u;
    u.LowPart = ft->dwLowDateTime;
    u.HighPart = ft->dwHighDateTime;
    /* 1601 -> 1904 is 9561628800 seconds */
    return (uint32_t)(u.QuadPart / 10000000ULL - 9561628800ULL);
}

static void open_common(uint32_t pb, int16_t vref, uint32_t name) {
    char path[MAX_PATH];
    host_path(vref, name, path, sizeof path);
    int perm = RD8(pb + IO_PERMSSN);
    DWORD access = perm == 1 ? GENERIC_READ : perm == 2 ? GENERIC_WRITE : GENERIC_READ | GENERIC_WRITE;
    HANDLE h = CreateFileA(path, access, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE && perm == 0) h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        WR16(pb + IO_REFNUM, 0);
        result(pb, err_from_win());
        return;
    }
    for (int i = 0; i < MAXFILES; i++)
        if (!files[i].used) {
            files[i].used = 1;
            files[i].h = h;
            files[i].vref = vref;
            snprintf(files[i].path, sizeof files[i].path, "%s", path);
            WR16(pb + IO_REFNUM, (uint16_t)(REF_BASE + i));
            result(pb, noErr);
            return;
        }
    CloseHandle(h);
    result(pb, tmfoErr);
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
    CloseHandle(f->h);
    f->used = 0;
    result(pb, noErr);
}

static void seek(HostFile *f, uint32_t pb) {
    int mode = RD16(pb + IO_POSMODE) & 3;
    int32_t off = (int32_t)RD32(pb + IO_POSOFFSET);
    DWORD how = mode == 1 ? FILE_BEGIN : mode == 2 ? FILE_END : FILE_CURRENT;
    if (mode == 0) off = 0;
    SetFilePointer(f->h, off, NULL, how);
}

void t_Read(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    HostFile *f = file_of((int16_t)RD16(pb + IO_REFNUM));
    if (!f) { result(pb, rfNumErr); return; }
    seek(f, pb);
    uint32_t want = RD32(pb + IO_REQCOUNT), buf = RD32(pb + IO_BUFFER) & ADDR_MASK;
    uint16_t mode = (uint16_t)RD16(pb + IO_POSMODE);
    DWORD got = 0;
    if (mode & 0x80) {
        uint8_t nl = (uint8_t)(mode >> 8);
        while (got < want) {
            DWORD one = 0;
            if (!ReadFile(f->h, mem + buf + got, 1, &one, NULL) || !one) break;
            got++;
            if (mem[buf + got - 1] == nl) break;
        }
    } else {
        ReadFile(f->h, mem + buf, want, &got, NULL);
    }
    WR32(pb + IO_ACTCOUNT, got);
    WR32(pb + IO_POSOFFSET, SetFilePointer(f->h, 0, NULL, FILE_CURRENT));
    int hit_nl = (mode & 0x80) && got > 0 && mem[buf + got - 1] == (uint8_t)(mode >> 8);
    result(pb, got < want && !hit_nl ? eofErr : noErr);
}

void t_Write(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    HostFile *f = file_of((int16_t)RD16(pb + IO_REFNUM));
    if (!f) { result(pb, rfNumErr); return; }
    seek(f, pb);
    uint32_t want = RD32(pb + IO_REQCOUNT), buf = RD32(pb + IO_BUFFER) & ADDR_MASK;
    DWORD put = 0;
    BOOL ok = WriteFile(f->h, mem + buf, want, &put, NULL);
    WR32(pb + IO_ACTCOUNT, put);
    WR32(pb + IO_POSOFFSET, SetFilePointer(f->h, 0, NULL, FILE_CURRENT));
    result(pb, ok ? noErr : (int16_t)wrPermErr);
}

void t_Create(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    char path[MAX_PATH];
    host_path((int16_t)RD16(pb + IO_VREFNUM), RD32(pb + IO_NAMEPTR), path, sizeof path);
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) { result(pb, err_from_win()); return; }
    CloseHandle(h);
    result(pb, noErr);
}

void t_Delete(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    char path[MAX_PATH];
    host_path((int16_t)RD16(pb + IO_VREFNUM), RD32(pb + IO_NAMEPTR), path, sizeof path);
    result(pb, DeleteFileA(path) ? noErr : err_from_win());
}

static void fill_info(uint32_t pb, const char *path) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &a)) { result(pb, err_from_win()); return; }
    uint8_t info[8];
    get_finder_info(path, info);
    WR8(pb + IO_FLATTRIB, 0);
    for (int i = 0; i < 16; i++) WR8(pb + IO_FLFNDRINFO + i, 0);
    for (int i = 0; i < 8; i++) WR8(pb + IO_FLFNDRINFO + i, info[i]);
    WR32(pb + IO_FLLGLEN, a.nFileSizeLow);
    WR32(pb + IO_FLPYLEN, (a.nFileSizeLow + 511) & ~511u);
    WR32(pb + IO_FLRLGLEN, 0);
    WR32(pb + IO_FLRPYLEN, 0);
    WR32(pb + IO_FLCRDAT, mac_time(&a.ftCreationTime));
    WR32(pb + IO_FLMDDAT, mac_time(&a.ftLastWriteTime));
    result(pb, noErr);
}

void t_GetFileInfo(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    int16_t vref = (int16_t)RD16(pb + IO_VREFNUM);
    int16_t index = (int16_t)RD16(pb + IO_FDIRINDEX);
    char path[MAX_PATH];
    if (index > 0) {
        char pattern[MAX_PATH];
        snprintf(pattern, sizeof pattern, "%s\\*", dir_for(vref));
        WIN32_FIND_DATAA fd;
        HANDLE fh = FindFirstFileA(pattern, &fd);
        int k = 0, found = 0;
        if (fh != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                if (++k == index) { found = 1; break; }
            } while (FindNextFileA(fh, &fd));
            FindClose(fh);
        }
        if (!found) { result(pb, fnfErr); return; }
        uint32_t np = RD32(pb + IO_NAMEPTR);
        if (np) c_to_pstr(fd.cFileName, np);
        snprintf(path, sizeof path, "%s\\%s", dir_for(vref), fd.cFileName);
    } else {
        host_path(vref, RD32(pb + IO_NAMEPTR), path, sizeof path);
    }
    fill_info(pb, path);
}

void t_SetFileInfo(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    char path[MAX_PATH];
    host_path((int16_t)RD16(pb + IO_VREFNUM), RD32(pb + IO_NAMEPTR), path, sizeof path);
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) { result(pb, fnfErr); return; }
    uint8_t info[8];
    for (int i = 0; i < 8; i++) info[i] = (uint8_t)RD8(pb + IO_FLFNDRINFO + i);
    set_finder_info(path, info);
    result(pb, noErr);
}

void t_GetEOF(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    HostFile *f = file_of((int16_t)RD16(pb + IO_REFNUM));
    if (!f) { result(pb, rfNumErr); return; }
    WR32(pb + IO_MISC, GetFileSize(f->h, NULL));
    result(pb, noErr);
}

void t_SetEOF(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    HostFile *f = file_of((int16_t)RD16(pb + IO_REFNUM));
    if (!f) { result(pb, rfNumErr); return; }
    LONG cur = (LONG)SetFilePointer(f->h, 0, NULL, FILE_CURRENT);
    SetFilePointer(f->h, (LONG)RD32(pb + IO_MISC), NULL, FILE_BEGIN);
    BOOL ok = SetEndOfFile(f->h);
    SetFilePointer(f->h, cur, NULL, FILE_BEGIN);
    result(pb, ok ? noErr : (int16_t)ioErr);
}

void t_FlushVol(uint32_t op) { (void)op; result(A(0), noErr); }

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* OpenRF opens the resource fork. A file Manager Create makes an empty file that
 * still has an empty resource fork; a resource file written by CreateResFile has a
 * fork here too. Ordinary data files have no resource fork on the host. */
static int openrf_allowed(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    if (size == 0) { fclose(f); return 1; }
    if (size < 16) { fclose(f); return 0; }
    uint8_t h[16];
    fseek(f, 0, SEEK_SET);
    int got = (int)fread(h, 1, sizeof h, f);
    fclose(f);
    if (got != (int)sizeof h) return 0;
    uint32_t data_off = be32(h), map_off = be32(h + 4);
    uint32_t data_len = be32(h + 8), map_len = be32(h + 12);
    if (data_off < 16 || map_off < 16) return 0;
    return (uint64_t)data_off + data_len <= (uint64_t)size &&
           (uint64_t)map_off + map_len <= (uint64_t)size;
}

void t_OpenRF(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    if (!pb) { D(0) = (uint32_t)(int32_t)fnfErr; return; }
    WR16(pb + IO_REFNUM, 0);
    int16_t vref = (int16_t)RD16(pb + IO_VREFNUM);
    uint32_t name = RD32(pb + IO_NAMEPTR);
    if (!name) { result(pb, fnfErr); return; }
    char path[MAX_PATH];
    host_path(vref, name, path, sizeof path);
    if (!openrf_allowed(path)) { result(pb, fnfErr); return; }
    open_common(pb, vref, name);
}

void t_GetFPos(uint32_t op) {
    (void)op;
    uint32_t pb = A(0);
    HostFile *f = file_of((int16_t)RD16(pb + IO_REFNUM));
    if (!f) { result(pb, rfNumErr); return; }
    LONG pos = SetFilePointer(f->h, 0, NULL, FILE_CURRENT);
    if (pos == INVALID_SET_FILE_POINTER && GetLastError() != NO_ERROR) { result(pb, ioErr); return; }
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
    /* The host runtime already treats every directory reference as a direct path, so the
     * working-directory reference can be the reference the caller supplied. */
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
    WR16(pb + 32, 0xFFFF);       /* ioWDVRefNum: the one host volume */
    WR32(pb + 48, 2);            /* ioWDDirID: root directory */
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
    if (name) {
        const char *base = strrchr(f->path, '\\');
        c_to_pstr(base ? base + 1 : f->path, name);
    }
    DWORD size = GetFileSize(f->h, NULL);
    DWORD pos = SetFilePointer(f->h, 0, NULL, FILE_CURRENT);
    WR16(pb + IO_REFNUM, (uint16_t)actual_ref);
    WR32(pb + 32, (uint32_t)actual_ref);  /* ioFCBFlNm */
    WR16(pb + 36, 0);                     /* ioFCBFlags */
    WR16(pb + 38, 0);                     /* ioFCBStBlk */
    WR32(pb + 40, size);                  /* ioFCBEOF */
    WR32(pb + 44, (size + 511) & ~511u);  /* ioFCBPLen */
    WR32(pb + 48, pos);                   /* ioFCBCrPs */
    WR16(pb + 52, 0xFFFF);                /* ioFCBVRefNum */
    WR32(pb + 54, 512);                   /* ioFCBClpSiz */
    WR32(pb + 58, 2);                     /* ioFCBParID */
    result(pb, noErr);
}

static void pb_get_vol_parms(uint32_t pb) {
    uint32_t buf = RD32(pb + IO_BUFFER);
    uint32_t req = RD32(pb + IO_REQCOUNT);
    if (!buf || req < 6) { result(pb, paramErr); return; }
    WR16(buf, 1);          /* vMVersion */
    WR32(buf + 2, 0);      /* vMAttrib: no optional HFS services; callers use their fallbacks */
    if (req >= 22) {
        WR32(buf + 6, 0);
        WR32(buf + 10, 0);
        WR32(buf + 14, 0);
        WR16(buf + 18, 0);
        WR32(pb + IO_ACTCOUNT, 22);
    } else {
        WR32(pb + IO_ACTCOUNT, req < 22 ? req : 22);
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
    /* FSMakeFSSpec(vRefNum, dirID, fileName, VAR spec): OSErr */
    uint32_t spec = pop_l(), name = pop_l();
    pop_l();
    int16_t vref = pop_w();
    char path[MAX_PATH], cname[256];
    host_path(vref, name, path, sizeof path);
    pstr_to_c(name, cname, sizeof cname);
    const char *base = strrchr(cname, ':');
    WR16(spec, (uint16_t)(vref ? vref : -1));
    WR32(spec + 2, 2);
    c_to_pstr(base ? base + 1 : cname, spec + 6);
    int16_t err = GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES ? fnfErr : noErr;
    ret_w((uint16_t)err);
    D(0) = (uint32_t)(int32_t)err;
}

/* ---- Standard File ------------------------------------------------------------------------- */
static void fill_reply(uint32_t reply, int good, const char *path) {
    for (int i = 0; i < 74; i++) WR8(reply + i, 0);
    WR8(reply, good ? 1 : 0);
    if (!good) return;
    char dir[MAX_PATH];
    strncpy(dir, path, MAX_PATH - 1);
    dir[MAX_PATH - 1] = 0;
    char *slash = strrchr(dir, '\\');
    const char *name = slash ? slash + 1 : path;
    if (slash) *slash = 0;
    char nm[64];
    strncpy(nm, name, 63);
    nm[63] = 0;
    uint8_t info[8];
    get_finder_info(path, info);
    for (int i = 0; i < 4; i++) WR8(reply + 2 + i, info[i]);
    WR16(reply + 6, (uint16_t)vref_for_dir(slash ? dir : plat_data_dir()));
    c_to_pstr(nm, reply + 10);
}

void t_Pack3(uint32_t op) {
    (void)op;
    uint16_t sel = (uint16_t)pop_w();
    char out[MAX_PATH], prompt[256] = "", def[256] = "";
    if (sel == 1) { /* SFPutFile(where, prompt, origName, dlgHook, reply) */
        uint32_t reply = pop_l();
        pop_l();
        uint32_t orig = pop_l(), pr = pop_l();
        pop_l();
        if (pr) pstr_to_c(pr, prompt, sizeof prompt);
        if (orig) pstr_to_c(orig, def, sizeof def);
        int ok = plat_file_dialog(1, prompt, def, out, sizeof out);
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

/* StandardFileReply (enhanced) used by CustomGetFile / CustomPutFile. */
void ppc_fill_std_reply(uint32_t reply, const char *path, int replacing) {
    for (int i = 0; i < 88; i++) WR8(reply + i, 0);
    if (!path) return;
    char dir[MAX_PATH], name[64];
    const char *slash = strrchr(path, '\\');
    const char *base = slash ? slash + 1 : path;
    if (slash) { size_t n = (size_t)(slash - path); if (n >= sizeof dir) n = sizeof dir - 1; memcpy(dir, path, n); dir[n] = 0; }
    else snprintf(dir, sizeof dir, "%s", plat_data_dir());
    snprintf(name, sizeof name, "%s", base);
    uint8_t fi[8]; get_finder_info(path, fi);
    WR8(reply, 1);                 /* sfGood */
    WR8(reply + 1, replacing ? 1 : 0); /* sfReplacing */
    for (int i = 0; i < 4; i++) WR8(reply + 2 + i, fi[i]); /* sfType */
    WR16(reply + 6, (uint16_t)vref_for_dir(dir));
    WR32(reply + 8, 2);
    c_to_pstr(name, reply + 12);
    WR16(reply + 76, 0);
    WR16(reply + 78, 0);
}

/* ---- PPC high-level File Manager helpers --------------------------------------- */
static HostFile *host_open_path(const char *path, int perm, int16_t *err) {
    DWORD access = (perm == 1) ? GENERIC_READ : (perm == 2) ? GENERIC_WRITE : (GENERIC_READ | GENERIC_WRITE);
    HANDLE h = CreateFileA(path, access, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE && perm == 0)
        h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) { *err = err_from_win(); return NULL; }
    for (int i = 0; i < MAXFILES; i++)
        if (!files[i].used) {
            files[i].used = 1; files[i].h = h; *err = noErr;
            return &files[i];
        }
    CloseHandle(h); *err = tmfoErr; return NULL;
}

static int16_t ref_of(HostFile *f) {
    return (int16_t)(REF_BASE + (int)(f - files));
}

static void spec_path(uint32_t spec, char *path, int max) {
    int16_t vref = (int16_t)RD16(spec);
    host_path(vref, spec + 6, path, max);
}

int16_t ppc_FSpOpenDF(uint32_t spec, int perm, uint32_t refp) {
    char path[MAX_PATH]; int16_t err = noErr;
    spec_path(spec, path, sizeof path);
    if (rt_trace_traps) rt_log("FSpOpenDF spec=%08X path=%s perm=%d", spec, path, perm);
    HostFile *f = host_open_path(path, perm, &err);
    if (!f) { if (refp) WR16(refp, 0); return err; }
    if (refp) WR16(refp, (uint16_t)ref_of(f));
    return noErr;
}

int16_t ppc_FSpCreate(uint32_t spec, uint32_t creator, uint32_t ftype, int script) {
    (void)script;
    char path[MAX_PATH]; spec_path(spec, path, sizeof path);
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return err_from_win();
    CloseHandle(h);
    uint8_t info[8] = {(uint8_t)(ftype >> 24), (uint8_t)(ftype >> 16), (uint8_t)(ftype >> 8), (uint8_t)ftype,
                       (uint8_t)(creator >> 24), (uint8_t)(creator >> 16), (uint8_t)(creator >> 8), (uint8_t)creator};
    set_finder_info(path, info);
    return noErr;
}

int16_t ppc_FSpDelete(uint32_t spec) {
    char path[MAX_PATH]; spec_path(spec, path, sizeof path);
    return DeleteFileA(path) ? noErr : err_from_win();
}

int16_t ppc_FSpGetFInfo(uint32_t spec, uint32_t info) {
    char path[MAX_PATH]; spec_path(spec, path, sizeof path);
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &a)) return err_from_win();
    uint8_t fi[8]; get_finder_info(path, fi);
    for (int i = 0; i < 8; i++) WR8(info + i, fi[i]);
    WR16(info + 8, 0);
    WR32(info + 10, 0);
    WR16(info + 14, 0);
    return noErr;
}

int16_t ppc_HOpen(int16_t vref, int32_t dirID, uint32_t pname, int perm, uint32_t refp) {
    (void)dirID;
    char path[MAX_PATH]; int16_t err = noErr;
    host_path(vref, pname, path, sizeof path);
    HostFile *f = host_open_path(path, perm, &err);
    if (!f) { if (refp) WR16(refp, 0); return err; }
    if (refp) WR16(refp, (uint16_t)ref_of(f));
    return noErr;
}

int16_t ppc_HCreate(int16_t vref, int32_t dirID, uint32_t pname, uint32_t creator, uint32_t ftype) {
    (void)dirID;
    char path[MAX_PATH]; host_path(vref, pname, path, sizeof path);
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return err_from_win();
    CloseHandle(h);
    uint8_t info[8] = {(uint8_t)(ftype >> 24), (uint8_t)(ftype >> 16), (uint8_t)(ftype >> 8), (uint8_t)ftype,
                       (uint8_t)(creator >> 24), (uint8_t)(creator >> 16), (uint8_t)(creator >> 8), (uint8_t)creator};
    set_finder_info(path, info);
    return noErr;
}

int16_t ppc_HDelete(int16_t vref, int32_t dirID, uint32_t pname) {
    (void)dirID;
    char path[MAX_PATH]; host_path(vref, pname, path, sizeof path);
    return DeleteFileA(path) ? noErr : err_from_win();
}

int16_t ppc_HGetFInfo(int16_t vref, int32_t dirID, uint32_t pname, uint32_t info) {
    (void)dirID;
    char path[MAX_PATH]; host_path(vref, pname, path, sizeof path);
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &a)) return err_from_win();
    uint8_t fi[8]; get_finder_info(path, fi);
    for (int i = 0; i < 8; i++) WR8(info + i, fi[i]);
    WR16(info + 8, 0);
    WR32(info + 10, 0);
    WR16(info + 14, 0);
    return noErr;
}

int16_t ppc_HSetFInfo(int16_t vref, int32_t dirID, uint32_t pname, uint32_t info) {
    (void)dirID;
    char path[MAX_PATH]; host_path(vref, pname, path, sizeof path);
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) return fnfErr;
    uint8_t fi[8]; for (int i = 0; i < 8; i++) fi[i] = (uint8_t)RD8(info + i);
    set_finder_info(path, fi);
    return noErr;
}

int16_t ppc_FSRead(int16_t ref, uint32_t countp, uint32_t buf) {
    HostFile *f = file_of(ref);
    if (!f) return rfNumErr;
    uint32_t want = RD32(countp), got = 0;
    if (rt_trace_traps) rt_log("FSRead ref=%d countp=%08X want=%u buf=%08X", ref, countp, want, buf);
    ReadFile(f->h, mem + (buf & ADDR_MASK), want, (DWORD *)&got, NULL);
    if (rt_trace_traps) rt_log("  FSRead got=%u first=%02X %02X %02X %02X", got, mem[buf&ADDR_MASK], mem[(buf+1)&ADDR_MASK], mem[(buf+2)&ADDR_MASK], mem[(buf+3)&ADDR_MASK]);
    WR32(countp, got);
    return (got < want) ? eofErr : noErr;
}

int16_t ppc_FSWrite(int16_t ref, uint32_t countp, uint32_t buf) {
    HostFile *f = file_of(ref);
    if (!f) return rfNumErr;
    uint32_t want = RD32(countp), put = 0;
    BOOL ok = WriteFile(f->h, mem + (buf & ADDR_MASK), want, (DWORD *)&put, NULL);
    WR32(countp, put);
    return ok ? noErr : wrPermErr;
}

int16_t ppc_FSClose(int16_t ref) {
    HostFile *f = file_of(ref);
    if (!f) return rfNumErr;
    CloseHandle(f->h); f->used = 0; return noErr;
}

int16_t ppc_GetEOF(int16_t ref, uint32_t eofp) {
    HostFile *f = file_of(ref);
    if (!f) return rfNumErr;
    if (eofp) WR32(eofp, GetFileSize(f->h, NULL));
    return noErr;
}

int16_t ppc_SetFPos(int16_t ref, int16_t mode, int32_t off) {
    HostFile *f = file_of(ref);
    if (!f) return rfNumErr;
    DWORD how = (mode == 1) ? FILE_BEGIN : (mode == 2) ? FILE_END : FILE_CURRENT;
    if (mode == 0) return noErr;
    if (SetFilePointer(f->h, off, NULL, how) == INVALID_SET_FILE_POINTER && GetLastError() != NO_ERROR)
        return ioErr;
    return noErr;
}

int16_t ppc_FindFolder(int16_t vref, uint32_t folderType, int create, uint32_t outVRef, uint32_t outDirID) {
    (void)vref; (void)folderType; (void)create;
    if (outVRef) WR16(outVRef, (uint16_t)-1);
    if (outDirID) WR32(outDirID, 2);
    return noErr;
}
#else
#include "runtime.h"
#include "file_posix.inc"
#endif
