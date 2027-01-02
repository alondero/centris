#define WIN32_LEAN_AND_MEAN
#include "runtime.h"
#include <windows.h>
#include <errno.h>
#include <io.h>
#include <process.h>

static char data_dir[MAX_PATH];

static inline double host_uptime_ms(void) {
    static LARGE_INTEGER frequency;
    LARGE_INTEGER now;
    if (!frequency.QuadPart) QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart * 1000.0 / (double)frequency.QuadPart;
}

void plat_set_data_dir(const char *dir) {
    if (!GetFullPathNameA(dir, MAX_PATH, data_dir, NULL)) snprintf(data_dir, sizeof data_dir, "%s", dir);
    size_t n = strlen(data_dir);
    while (n > 3 && (data_dir[n - 1] == '\\' || data_dir[n - 1] == '/')) data_dir[--n] = 0;
}

static uint32_t plat_fs_mactime(const FILETIME *ft) {
    ULARGE_INTEGER u;
    u.LowPart = ft->dwLowDateTime;
    u.HighPart = ft->dwHighDateTime;
    unsigned long long ticks = (unsigned long long)u.QuadPart / 10000000ULL;
    if (ticks < 9561628800ULL) return 0;
    return (uint32_t)(ticks - 9561628800ULL);
}

static int plat_fs_err_win(DWORD e) {
    switch (e) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_NO_MORE_FILES: return fnfErr;
    case ERROR_PATH_NOT_FOUND: return dirNFErr;
    case ERROR_ACCESS_DENIED: return permErr;
    case ERROR_SHARING_VIOLATION: return fBsyErr;
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS: return dupFNErr;
    case ERROR_DIR_NOT_EMPTY: return fBsyErr;
    case ERROR_DISK_FULL: return dskFulErr;
    default: return ioErr;
    }
}

int plat_fs_stat(const char *path, PlatFsInfo *out) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &a)) return plat_fs_err_win(GetLastError());
    if (out) {
        out->is_dir = (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        out->size = ((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow;
        out->crdate = plat_fs_mactime(&a.ftCreationTime);
        out->mddate = plat_fs_mactime(&a.ftLastWriteTime);
    }
    return noErr;
}

int plat_fs_mkdir(const char *path) {
    if (CreateDirectoryA(path, NULL)) return noErr;
    DWORD e = GetLastError();
    if (e == ERROR_ALREADY_EXISTS && plat_fs_stat(path, NULL) == noErr) return dupFNErr;
    return plat_fs_err_win(e);
}

int plat_fs_remove_file(const char *path) {
    if (DeleteFileA(path)) return noErr;
    return plat_fs_err_win(GetLastError());
}

int plat_fs_remove_dir(const char *path) {
    if (RemoveDirectoryA(path)) return noErr;
    return plat_fs_err_win(GetLastError());
}

int plat_fs_rename(const char *from, const char *to) {
    if (MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING)) return noErr;
    return plat_fs_err_win(GetLastError());
}

int plat_fs_read_dir(const char *dir, PlatFsDirFn fn, void *ctx) {
    PlatFsInfo st;
    int err = plat_fs_stat(dir, &st);
    if (err != noErr) return err;
    if (!st.is_dir) return dirNFErr;
    char pattern[RT_PATH_MAX + 8];
    snprintf(pattern, sizeof pattern, "%s\\*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        return (e == ERROR_FILE_NOT_FOUND || e == ERROR_NO_MORE_FILES) ? noErr : plat_fs_err_win(e);
    }
    int stop = 0;
    do {
        if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
        int is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (fn && fn(fd.cFileName, is_dir, ctx)) { stop = 1; break; }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    (void)stop;
    return noErr;
}

int plat_fs_chsize(FILE *f, uint64_t size) {
    if (!f) return ioErr;
    if (size > 0x7FFFFFFFULL) return paramErr;
    errno_t failure = _chsize_s(_fileno(f), (__int64)size);
    return failure == 0 ? noErr : host_write_error(failure);
}

static void store_host_offset(int fd, int64_t *host_offset) {
    int64_t offset = _lseeki64(fd, 0, SEEK_CUR);
    if (offset >= 0) *host_offset = offset;
}

FILE *plat_fs_reopen_without_unwritten(FILE *f, int64_t *host_offset) {
    int fd = _dup(_fileno(f));
    if (fd < 0) store_host_offset(_fileno(f), host_offset);
    fclose(f);
    if (fd < 0) return NULL;
    store_host_offset(fd, host_offset);
    FILE *reopened = _fdopen(fd, "r+b");
    if (!reopened) _close(fd);
    return reopened;
}

void plat_attach_console(void) {
    HANDLE e = GetStdHandle(STD_ERROR_HANDLE);
    if ((e && e != INVALID_HANDLE_VALUE) || !AttachConsole(ATTACH_PARENT_PROCESS)) return;
    freopen("CONOUT$", "w", stderr);
    HANDLE o = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!o || o == INVALID_HANDLE_VALUE) freopen("CONOUT$", "w", stdout);
}

void plat_program_dir(char *out, size_t size) {
    GetModuleFileNameA(NULL, out, (DWORD)size);
    char *slash = strrchr(out, '\\');
    if (slash) *slash = 0;
}

int plat_run_importer(const char *path) {
    char quoted[MAX_PATH + 3];
    snprintf(quoted, sizeof quoted, "\"%s\"", path);
    return _spawnl(_P_WAIT, path, quoted, NULL) == 0;
}

void plat_startup_error(const char *title, const char *text) {
    MessageBoxA(NULL, text, title, MB_OK | MB_ICONSTOP | MB_SETFOREGROUND);
}

void plat_report_fatal(const char *reason) { (void)reason; }
