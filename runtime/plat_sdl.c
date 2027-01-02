#include "runtime.h"
#define HOST_BACKEND_SDL 1
#if defined(_WIN32) && !RT_STAGE_HOST
#include "plat_host_win32.inc"
#else
#include "plat_host_sdl.inc"
#endif
