#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static char data_dir[RT_PATH_MAX];

static double host_uptime_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
}

void plat_set_data_dir(const char *dir) {
    char tmp[RT_PATH_MAX];
    if (dir[0] == '/') {
        snprintf(tmp, sizeof tmp, "%s", dir);
    } else {
        char cwd[RT_PATH_MAX];
        if (!getcwd(cwd, sizeof cwd)) snprintf(cwd, sizeof cwd, ".");
        snprintf(tmp, sizeof tmp, "%s/%s", cwd, dir);
    }
    size_t n = strlen(tmp);
    while (n > 1 && tmp[n - 1] == '/') tmp[--n] = 0;
    snprintf(data_dir, sizeof data_dir, "%s", tmp);
}

static uint32_t plat_fs_mactime(time_t t) {
    long long v = (long long)t + 2082844800LL;
    return v < 0 ? 0 : (uint32_t)v;
}

static int plat_fs_err_errno(int e) {
    switch (e) {
    case ENOENT: return fnfErr;
    case ENOTDIR: return dirNFErr;
    case EACCES:
    case EPERM:
    case EROFS:
    case EISDIR: return permErr;
    case EBUSY:
    case ETXTBSY:
    case ENOTEMPTY:
    case EEXIST: return dupFNErr;
    case ENOSPC: return dskFulErr;
    default: return ioErr;
    }
}

int plat_fs_stat(const char *path, PlatFsInfo *out) {
    struct stat st;
    if (stat(path, &st) != 0) return errno == ENOTDIR ? dirNFErr : fnfErr;
    if (out) {
        out->is_dir = S_ISDIR(st.st_mode);
        out->size = (uint64_t)st.st_size;
        out->crdate = plat_fs_mactime(st.st_ctime);
        out->mddate = plat_fs_mactime(st.st_mtime);
    }
    return noErr;
}

int plat_fs_mkdir(const char *path) {
    if (mkdir(path, 0777) == 0) return noErr;
    if (errno == EEXIST) return dupFNErr;
    if (errno == ENOENT) return dirNFErr;
    return plat_fs_err_errno(errno);
}

int plat_fs_remove_file(const char *path) {
    if (unlink(path) == 0) return noErr;
    return plat_fs_err_errno(errno);
}

int plat_fs_remove_dir(const char *path) {
    if (rmdir(path) == 0) return noErr;
    if (errno == ENOTEMPTY || errno == EEXIST) return fBsyErr;
    return plat_fs_err_errno(errno);
}

int plat_fs_rename(const char *from, const char *to) {
    if (rename(from, to) == 0) return noErr;
    if (errno == ENOTEMPTY || errno == EISDIR) return dupFNErr;
    return plat_fs_err_errno(errno);
}

int plat_fs_read_dir(const char *dir, PlatFsDirFn fn, void *ctx) {
    DIR *d = opendir(dir);
    if (!d) return errno == ENOTDIR ? dirNFErr : (errno == EACCES ? permErr : fnfErr);
    struct dirent *de;
    int err = noErr;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char full[RT_PATH_MAX];
        PlatFsInfo st;
        snprintf(full, sizeof full, "%s/%s", dir, de->d_name);
        int is_dir = plat_fs_stat(full, &st) == noErr && st.is_dir;
        if (fn && fn(de->d_name, is_dir, ctx)) break;
    }
    closedir(d);
    return err;
}

int plat_fs_chsize(FILE *f, uint64_t size) {
    if (!f) return ioErr;
    return ftruncate(fileno(f), (off_t)size) == 0 ? noErr : host_write_error(errno);
}

static void store_host_offset(int fd, int64_t *host_offset) {
    off_t offset = lseek(fd, 0, SEEK_CUR);
    if (offset >= 0) *host_offset = offset;
}

FILE *plat_fs_reopen_without_unwritten(FILE *f, int64_t *host_offset) {
    int fd = dup(fileno(f));
    if (fd < 0) store_host_offset(fileno(f), host_offset);
    fclose(f);
    if (fd < 0) return NULL;
    store_host_offset(fd, host_offset);
    FILE *reopened = fdopen(fd, "r+b");
    if (!reopened) close(fd);
    return reopened;
}

void plat_attach_console(void) {}
