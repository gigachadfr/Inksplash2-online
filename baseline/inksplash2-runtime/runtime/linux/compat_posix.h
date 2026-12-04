// TotK Linux port: force-included (-include) into the Vulkan backend TUs (runtime/nvn/vulkan, maxwell) instead of
// runtime/nvn/shim/compat.h (the Windows/UCRT one). Those TUs compile against the REAL SDL3 headers here (the declare-only
// subset in runtime/nvn/shim/SDL3 is the Windows stand-in); the three SDL calls below get thin wrappers in shim_sdl3.c:
//  - SDL_WaitEventTimeout: the UI loop (device.c ui_run, main thread) also handles the window hotkeys, title / fullscreen requests
//    posted by other threads, and swallows every event but quit, like shim_win.c's message pump
//  - SDL_SetWindowTitle: called from the present thread; SDL wants window calls on the thread that pumps events
//  - SDL_SavePNG: only in SDL >= 3.4; the PNG writer (stored deflate blocks) is shim_win.c's
#pragma once
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN       // (no winsock.h: spvgen.c has its own accept())
#include <windows.h>
#include <direct.h>
#define mkdir(p, m) _mkdir(p)     // (POSIX mkdir(path, mode) in the backend)
static inline size_t strlcpy(char *d, const char *s, size_t n) {
    size_t l = strlen(s);
    if (n) { size_t k = l < n - 1 ? l : n - 1; memcpy(d, s, k); d[k] = 0; }
    return l;
}
#else
#include <windows.h>      // runtime/linux shim: GetCurrentThread / SetThreadPriority (exec.c async_main), THREAD_PRIORITY_*
#endif
#include <stdbool.h>
#include <string.h>
#include <sys/stat.h>

#define SDL_WaitEventTimeout inksplash_wait_event
#define SDL_SetWindowTitle inksplash_set_window_title
#define SDL_SavePNG inksplash_save_png
typedef struct SDL_Surface SDL_Surface;
bool inksplash_save_png(SDL_Surface *s, const char *path);
