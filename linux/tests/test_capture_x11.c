/* Integration test: run only against a disposable Xvfb with CTest or an
 * explicitly configured fixture, never against a real user desktop. */
#include "tr_capture.h"
#include "capture/tr_capture_x11.h"
#include <X11/Xlib.h>
#include <string.h>
#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static atomic_int frames;
static bool check_pixels;
static void on_frame(const tr_frame_t *f, void *data) {
    (void)data;
    assert(f->width > 0 && f->height > 0);
    assert(!f->is_dmabuf && f->dmabuf_fd == -1 && !f->y_invert);
    assert(f->drm_format == 0x34325258u); /* DRM_FORMAT_XRGB8888 */
    assert(f->stride == f->width * 4);
    assert(f->shm_data && f->shm_size == (size_t)f->stride * f->height);
    assert(f->pts_us > 0);
    if (check_pixels) {
        const uint8_t *p = f->shm_data + 12 * f->stride + 12 * 4;
        assert(p[0] == 0 && p[1] == 0 && p[2] == 255);
    }
    atomic_fetch_add(&frames, 1);
}

static void test_chooser(void) {
    const char *keys[] = {"TAILREMOTE_BACKEND", "XDG_SESSION_TYPE", "DISPLAY", "WAYLAND_DISPLAY"};
    char *saved[4];
    for (int i = 0; i < 4; ++i) {
        const char *v = getenv(keys[i]);
        saved[i] = v ? strdup(v) : NULL;
        unsetenv(keys[i]);
    }
    assert(!tr_capture_is_x11());
    setenv("DISPLAY", ":123", 1);
    assert(tr_capture_is_x11());
    setenv("WAYLAND_DISPLAY", "wayland-0", 1);
    assert(!tr_capture_is_x11());
    setenv("XDG_SESSION_TYPE", "x11", 1);
    assert(tr_capture_is_x11());
    setenv("TAILREMOTE_BACKEND", "wayland", 1);
    assert(!tr_capture_is_x11());
    setenv("TAILREMOTE_BACKEND", "x11", 1);
    assert(tr_capture_is_x11());
    for (int i = 0; i < 4; ++i) {
        if (saved[i]) { setenv(keys[i], saved[i], 1); free(saved[i]); }
        else unsetenv(keys[i]);
    }
}

int main(int argc, char **argv) {
    assert(getenv("TAILREMOTE_TEST_X11"));
    assert(argc == 2 && strcmp(argv[1], "--fixture") == 0);
    test_chooser();
    Display *fixture = NULL;
    Window window = None;
    /* Use only on a dedicated Xvfb: paint a known patch to verify byte order
     * and color conversion (including 16-bit server visuals). */
    if (argc > 1 && strcmp(argv[1], "--fixture") == 0) {
        check_pixels = true;
        assert(tr_x11_init_threads());
        fixture = XOpenDisplay(NULL);
        assert(fixture);
        XColor red = {.red = 65535, .green = 0, .blue = 0};
        assert(XAllocColor(fixture, DefaultColormap(fixture, DefaultScreen(fixture)), &red));
        window = XCreateSimpleWindow(fixture, DefaultRootWindow(fixture), 8, 8, 24, 24,
                                      0, red.pixel, red.pixel);
        XMapRaised(fixture, window);
        XSync(fixture, False);
    }
    tr_display_t displays[16];
    setenv("TAILREMOTE_BACKEND", "x11", 1);
    assert(tr_capture_list_displays(NULL, 16) == -1);
    assert(tr_capture_list_displays(displays, 0) == -1);
    int n = tr_capture_list_displays(displays, 16);
    assert(n > 0 && n <= 16);
    assert(displays[0].width > 0 && displays[0].height > 0);
    tr_capture_t *cap = tr_capture_create(displays[0].id, 15, on_frame, NULL);
    assert(cap && tr_capture_start(cap) == 0);
    /* Simultaneous SHM setup must not deadlock on the X server grab. */
    tr_capture_t *second = tr_capture_create(displays[0].id, 15, on_frame, NULL);
    assert(second && tr_capture_start(second) == 0);
    tr_capture_set_show_cursor(cap, true);
    for (int i = 0; i < 100 && atomic_load(&frames) < 3; ++i) usleep(20000);
    tr_capture_request_settle(cap);
    tr_capture_destroy(second);
    tr_capture_stop(cap);
    assert(atomic_load(&frames) >= 3);
    int stopped = atomic_load(&frames);
    usleep(100000);
    assert(atomic_load(&frames) == stopped);
    assert(tr_capture_start(cap) == 0);
    for (int i = 0; i < 100 && atomic_load(&frames) == stopped; ++i) usleep(20000);
    tr_capture_destroy(cap);
    assert(atomic_load(&frames) > stopped);
    assert(tr_capture_ensure_headless(800, 600, 30, 1, NULL, 0, NULL) == -1);
    cap = tr_capture_create("nonexistent-output", 15, on_frame, NULL);
    assert(cap && tr_capture_start(cap) == -1);
    tr_capture_destroy(cap);
    char *display = getenv("DISPLAY") ? strdup(getenv("DISPLAY")) : NULL;
    setenv("DISPLAY", ":59999", 1);
    assert(tr_capture_list_displays(displays, 16) == -1);
    cap = tr_capture_create(NULL, 15, on_frame, NULL);
    assert(cap && tr_capture_start(cap) == -1);
    tr_capture_destroy(cap);
    if (display) { setenv("DISPLAY", display, 1); free(display); }
    else unsetenv("DISPLAY");
    if (fixture) { XDestroyWindow(fixture, window); XCloseDisplay(fixture); }
    puts("test_capture_x11: chooser, pixels, enumeration, cursor, stop/restart, invalid output/display passed");
    return 0;
}
