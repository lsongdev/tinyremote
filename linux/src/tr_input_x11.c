#include "tr_input_x11.h"

#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <X11/extensions/Xrandr.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>

struct tr_input_x11 {
    Display *display;
    pthread_mutex_t lock;
    char output[64];
    bool keys[256];
    unsigned buttons;
    double wheel_x, wheel_y;
};

tr_input_x11_t *tr_input_x11_create(const char *output) {
    if (!tr_x11_init_threads()) return NULL;
    /* Xlib connections are private and every operation is serialized. */
    tr_input_x11_t *in = calloc(1, sizeof(*in));
    if (!in) return NULL;
    if (pthread_mutex_init(&in->lock, NULL) != 0) { free(in); return NULL; }
    in->display = XOpenDisplay(NULL);
    int event, error, major, minor;
    if (!in->display || !XTestQueryExtension(in->display, &event, &error, &major, &minor)) {
        if (in->display) XCloseDisplay(in->display);
        pthread_mutex_destroy(&in->lock);
        free(in);
        return NULL;
    }
    snprintf(in->output, sizeof(in->output), "%s", output ? output : "");
    return in;
}

void tr_input_x11_set_output(tr_input_x11_t *in, const char *output) {
    pthread_mutex_lock(&in->lock);
    snprintf(in->output, sizeof(in->output), "%s", output ? output : "");
    pthread_mutex_unlock(&in->lock);
}

static void key_locked(tr_input_x11_t *in, unsigned key, bool down) {
    if (key < 8 || key > 255) return;
    XTestFakeKeyEvent(in->display, key, down, CurrentTime);
    in->keys[key] = down;
}

void tr_input_x11_release_all(tr_input_x11_t *in) {
    pthread_mutex_lock(&in->lock);
    for (unsigned key = 8; key < 256; ++key)
        if (in->keys[key]) key_locked(in, key, false);
    for (unsigned button = 1; button <= 9; ++button)
        if (in->buttons & (1u << button))
            XTestFakeButtonEvent(in->display, button, False, CurrentTime);
    in->buttons = 0;
    in->wheel_x = in->wheel_y = 0;
    XFlush(in->display);
    pthread_mutex_unlock(&in->lock);
}

void tr_input_x11_destroy(tr_input_x11_t *in) {
    tr_input_x11_release_all(in);
    XCloseDisplay(in->display);
    pthread_mutex_destroy(&in->lock);
    free(in);
}

void tr_input_x11_move(tr_input_x11_t *in, double x, double y) {
    if (!isfinite(x)) x = 0;
    if (!isfinite(y)) y = 0;
    x = fmin(1, fmax(0, x));
    y = fmin(1, fmax(0, y));
    pthread_mutex_lock(&in->lock);
    Display *d = in->display;
    int screen = DefaultScreen(d);
    Window root = RootWindow(d, screen);
    XWindowAttributes attr;
    if (!XGetWindowAttributes(d, root, &attr)) {
        pthread_mutex_unlock(&in->lock);
        return;
    }
    int ox = 0, oy = 0, width = attr.width, height = attr.height;
    int rr_event, rr_error, major = 1, minor = 5;
    if (XRRQueryExtension(d, &rr_event, &rr_error) &&
        XRRQueryVersion(d, &major, &minor) &&
        (major > 1 || (major == 1 && minor >= 5))) {
        /* Match capture's RandR 1.5 monitor names (not connector names). */
        int count = 0;
        XRRMonitorInfo *monitors = XRRGetMonitors(d, root, True, &count);
        int selected = -1;
        for (int i = 0; monitors && i < count; ++i) {
            if (monitors[i].width <= 0 || monitors[i].height <= 0) continue;
            char *name = XGetAtomName(d, monitors[i].name);
            if (in->output[0]) {
                if (name && strcmp(in->output, name) == 0) selected = i;
            } else if (selected < 0 || monitors[i].primary) {
                selected = i;
            }
            if (name) XFree(name);
        }
        if (selected >= 0) {
            ox = monitors[selected].x; oy = monitors[selected].y;
            width = monitors[selected].width; height = monitors[selected].height;
        } else if (in->output[0] && monitors && count > 0) {
            width = height = 0; /* Never target a different monitor. */
        }
        if (monitors) XRRFreeMonitors(monitors);
    }
    /* The remote viewer supplies an absolute pixel position, independent of
       pointer acceleration or XTEST device valuator scaling. Warp to the
       selected root-window coordinate; XTEST remains used for keys/buttons. */
    if (width > 0 && height > 0)
        XWarpPointer(d, None, root, 0, 0, 0, 0,
                     ox + (int)lround(x * (width - 1)),
                     oy + (int)lround(y * (height - 1)));
    XFlush(d);
    pthread_mutex_unlock(&in->lock);
}

void tr_input_x11_button(tr_input_x11_t *in, uint32_t button, bool down) {
    static const unsigned map[] = {1, 2, 3, 8, 9};
    if (button >= sizeof(map) / sizeof(map[0])) return;
    pthread_mutex_lock(&in->lock);
    unsigned b = map[button];
    if (down) in->buttons |= 1u << b;
    else in->buttons &= ~(1u << b);
    XTestFakeButtonEvent(in->display, b, down, CurrentTime);
    XFlush(in->display);
    pthread_mutex_unlock(&in->lock);
}

static void wheel_locked(tr_input_x11_t *in, double *acc, double delta,
                         unsigned negative, unsigned positive) {
    if (!isfinite(delta)) return;
    /* DOM delta pixels: accumulate high-resolution trackpad events. */
    *acc += fmin(10000, fmax(-10000, delta)) / 40.0;
    while (fabs(*acc) >= 1) {
        unsigned button = *acc > 0 ? positive : negative;
        XTestFakeButtonEvent(in->display, button, True, CurrentTime);
        XTestFakeButtonEvent(in->display, button, False, CurrentTime);
        *acc += *acc > 0 ? -1 : 1;
    }
}

void tr_input_x11_wheel(tr_input_x11_t *in, double dx, double dy) {
    pthread_mutex_lock(&in->lock);
    wheel_locked(in, &in->wheel_y, dy, 4, 5);
    wheel_locked(in, &in->wheel_x, dx, 6, 7);
    XFlush(in->display);
    pthread_mutex_unlock(&in->lock);
}

void tr_input_x11_key(tr_input_x11_t *in, uint32_t evdev, bool down, uint8_t mods) {
    /* Xorg's evdev keyboard uses the Linux physical keycode plus eight. */
    if (!evdev || evdev > 247) return;
    static const unsigned left[] = {42, 29, 56, 125};
    static const unsigned right[] = {54, 97, 100, 126};
    bool modifier = false;
    for (unsigned i = 0; i < 4; ++i)
        if (evdev == left[i] || evdev == right[i]) modifier = true;
    pthread_mutex_lock(&in->lock);
    if (!modifier) {
        for (unsigned i = 0; i < 4; ++i) {
            bool want = (mods & (1u << i)) != 0;
            if (want && !in->keys[left[i] + 8] && !in->keys[right[i] + 8])
                key_locked(in, left[i] + 8, true);
            if (!want) {
                if (in->keys[left[i] + 8]) key_locked(in, left[i] + 8, false);
                if (in->keys[right[i] + 8]) key_locked(in, right[i] + 8, false);
            }
        }
    }
    key_locked(in, evdev + 8, down);
    XFlush(in->display);
    pthread_mutex_unlock(&in->lock);
}
