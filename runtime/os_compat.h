/* Small operating-system differences shared by the runtime modules: case-insensitive
 * comparison, path limits/separators and string duplication. The desktop hosts live in
 * plat_host_win32.inc and plat_host_posix.inc. */
#pragma once
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define RT_WINDOWS 1
#define RT_PATH_SEP '\\'
#define RT_PATH_SEP_STR "\\"
static inline int rt_stricmp(const char *a, const char *b) { return _stricmp(a, b); }
#else
#define RT_WINDOWS 0
#define RT_PATH_SEP '/'
#define RT_PATH_SEP_STR "/"
#include <strings.h>
static inline int rt_stricmp(const char *a, const char *b) { return strcasecmp(a, b); }
#endif

/* Windows paths are historically MAX_PATH (260); POSIX paths are effectively unbounded. */
#ifndef RT_PATH_MAX
#define RT_PATH_MAX 4096
#endif

static inline char *rt_strdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

/* Last component of a host path, accepting either separator. */
static inline const char *rt_path_base(const char *path) {
    const char *base = path;
    for (const char *p = path; p && *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    return base;
}
