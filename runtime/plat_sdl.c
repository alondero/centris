/* SDL2 presentation backend: window creation, sizing and pixel presentation.
 * On Windows it drives native Win32 windows and menus through SDL; on other systems the host
 * implements the presentation and input itself with SDL2. */
#define HOST_BACKEND_SDL 1
#ifdef _WIN32
#include "plat_host_win32.inc"
#else
#define SDL_MAIN_HANDLED 1
#include "plat_host_posix.inc"
#endif
