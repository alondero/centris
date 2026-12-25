#define HOST_BACKEND_SDL 1
#ifdef _WIN32
#include "plat_host_win32.inc"
#else
#define SDL_MAIN_HANDLED 1
#include "plat_host_posix.inc"
#endif
