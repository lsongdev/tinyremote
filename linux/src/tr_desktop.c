#include "tr_capture.h"
#include <stdlib.h>
#include <string.h>
#ifdef TAILREMOTE_HAS_X11
#include <X11/Xlib.h>
#include <pthread.h>
#endif

bool tr_capture_is_x11(void) {
    const char *backend = getenv("TAILREMOTE_BACKEND");
    if (backend && strcmp(backend, "x11") == 0) return true;
    if (backend && strcmp(backend, "wayland") == 0) return false;
    const char *display = getenv("DISPLAY");
    const char *wayland = getenv("WAYLAND_DISPLAY");
    const char *session = getenv("XDG_SESSION_TYPE");
    if (session && strcmp(session, "x11") == 0) return true;
    if (session && strcmp(session, "wayland") == 0) return false;
    return display && display[0] && (!wayland || !wayland[0]);
}

#ifdef TAILREMOTE_HAS_X11
/* Xlib must be initialized exactly once, before either capture or input opens a display. */
static pthread_once_t x11_once = PTHREAD_ONCE_INIT;
static bool x11_threaded;
static void init_x11(void) { x11_threaded = XInitThreads() != 0; }
bool tr_x11_init_threads(void) {
    pthread_once(&x11_once, init_x11);
    return x11_threaded;
}
#endif
