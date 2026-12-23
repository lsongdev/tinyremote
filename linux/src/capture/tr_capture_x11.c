#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "tr_capture_x11.h"
#include "tr_capture_internal.h"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/XShm.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    Display *display;
    Window root;
    tr_display_t output;
    bool fixes;
    uint8_t *pixels;
    size_t pixels_size;
    bool try_shm;
    bool shm_attached;
    XImage *shm_image;
    XShmSegmentInfo shm;
} x11_capture_t;

static Display *open_display(void) {
    return tr_x11_init_threads() ? XOpenDisplay(NULL) : NULL;
}

static int list_displays(Display *dpy, tr_display_t *out, int max_out) {
    int count = 0, major = 1, minor = 5, event_base, error_base;
    Window root = DefaultRootWindow(dpy);
    if (XRRQueryExtension(dpy, &event_base, &error_base) &&
        XRRQueryVersion(dpy, &major, &minor) &&
        (major > 1 || (major == 1 && minor >= 5))) {
        int n = 0;
        XRRMonitorInfo *monitors = XRRGetMonitors(dpy, root, True, &n);
        for (int i = 0; monitors && i < n && count < max_out; ++i) {
            XRRMonitorInfo *m = &monitors[i];
            if (m->width <= 0 || m->height <= 0) continue;
            char *name = XGetAtomName(dpy, m->name);
            tr_display_t *o = &out[count++];
            memset(o, 0, sizeof(*o));
            snprintf(o->id, sizeof(o->id), "%s", name ? name : "x11-monitor");
            snprintf(o->name, sizeof(o->name), "%s", o->id);
            if (name) XFree(name);
            o->x = m->x; o->y = m->y;
            o->width = m->width; o->height = m->height;
            o->scale = 1.0f;
            o->primary = m->primary;
        }
        if (monitors) XRRFreeMonitors(monitors);
    }
    if (!count) {
        XWindowAttributes a;
        if (!XGetWindowAttributes(dpy, root, &a)) return -1;
        memset(out, 0, sizeof(*out));
        snprintf(out->id, sizeof(out->id), "x11-screen-%d", DefaultScreen(dpy));
        snprintf(out->name, sizeof(out->name), "X11 screen %d", DefaultScreen(dpy));
        out->width = a.width; out->height = a.height;
        out->scale = 1.0f;
        out->primary = true;
        return 1;
    }
    bool primary = false;
    for (int i = 0; i < count; ++i) primary |= out[i].primary;
    if (!primary) out[0].primary = true;
    return count;
}

int tr_capture_x11_list_displays(tr_display_t *out, int max_out) {
    if (!out || max_out <= 0) return -1;
    Display *dpy = open_display();
    if (!dpy) return -1;
    int n = list_displays(dpy, out, max_out);
    XCloseDisplay(dpy);
    return n;
}

static bool select_output(tr_capture_t *cap, x11_capture_t *x) {
    tr_display_t displays[TR_MAX_OUTPUTS];
    int n = list_displays(x->display, displays, TR_MAX_OUTPUTS);
    for (int i = 0; i < n; ++i) {
        if ((cap->display_id[0] && strcmp(cap->display_id, displays[i].id) == 0) ||
            (!cap->display_id[0] && displays[i].primary)) {
            x->output = displays[i];
            return true;
        }
    }
    return false;
}

bool tr_capture_x11_open(tr_capture_t *cap) {
    x11_capture_t *x = calloc(1, sizeof(*x));
    if (!x) return false;
    x->display = open_display();
    if (!x->display) {
        fprintf(stderr, "[capture] cannot open X11 DISPLAY (check DISPLAY/XAUTHORITY)\n");
        free(x);
        return false;
    }
    x->root = DefaultRootWindow(x->display);
    x->try_shm = XShmQueryExtension(x->display);
    x->shm.shmid = -1;
    int event_base, error_base;
    x->fixes = XFixesQueryExtension(x->display, &event_base, &error_base);
    if (!select_output(cap, x)) {
        fprintf(stderr, "[capture] X11 output not found: %s\n", cap->display_id);
        XCloseDisplay(x->display);
        free(x);
        return false;
    }
    cap->x11 = x;
    return true;
}

/* XShmAttach errors are asynchronous (e.g. a remote X server, or IPC
 * namespaces). Trap only errors from our private display, and preserve the
 * application's handler for other X connections during this short interval. */
static pthread_mutex_t shm_attach_mu = PTHREAD_MUTEX_INITIALIZER;
static _Atomic(Display *) attach_display;
static atomic_bool attach_failed;
typedef int (*x_error_handler_t)(Display *, XErrorEvent *);
static _Atomic(x_error_handler_t) previous_handler;

static int shm_attach_error(Display *display, XErrorEvent *event) {
    if (display == atomic_load(&attach_display)) {
        atomic_store(&attach_failed, true);
        return 0;
    }
    x_error_handler_t previous = atomic_load(&previous_handler);
    return previous ? previous(display, event) : 0;
}

static void release_shm(x11_capture_t *x) {
    if (x->shm_attached) {
        XShmDetach(x->display, &x->shm);
        XSync(x->display, False);
        x->shm_attached = false;
    }
    if (x->shm_image) {
        x->shm_image->data = NULL;
        XDestroyImage(x->shm_image);
        x->shm_image = NULL;
    }
    if (x->shm.shmaddr && x->shm.shmaddr != (char *)-1)
        shmdt(x->shm.shmaddr);
    if (x->shm.shmid >= 0) shmctl(x->shm.shmid, IPC_RMID, NULL);
    memset(&x->shm, 0, sizeof(x->shm));
    x->shm.shmid = -1;
}

static bool prepare_shm(x11_capture_t *x, int width, int height) {
    if (!x->try_shm) return false;
    if (x->shm_image && x->shm_image->width == width && x->shm_image->height == height)
        return true;
    release_shm(x);
    x->shm_image = XShmCreateImage(x->display, DefaultVisual(x->display, DefaultScreen(x->display)),
                                  (unsigned)DefaultDepth(x->display, DefaultScreen(x->display)),
                                  ZPixmap, NULL, &x->shm, (unsigned)width, (unsigned)height);
    if (!x->shm_image) goto fail;
    size_t size = (size_t)x->shm_image->bytes_per_line * height;
    x->shm.shmid = shmget(IPC_PRIVATE, size, IPC_CREAT | 0600);
    if (x->shm.shmid < 0) goto fail;
    x->shm.shmaddr = shmat(x->shm.shmid, NULL, 0);
    if (x->shm.shmaddr == (char *)-1) goto fail;
    x->shm_image->data = x->shm.shmaddr;
    x->shm.readOnly = False;
    XSync(x->display, False);
    pthread_mutex_lock(&shm_attach_mu);
    atomic_store(&attach_display, x->display);
    atomic_store(&attach_failed, false);
    atomic_store(&previous_handler, XSetErrorHandler(shm_attach_error));
    Bool attached = XShmAttach(x->display, &x->shm);
    XSync(x->display, False);
    XSetErrorHandler(atomic_load(&previous_handler));
    bool failed = atomic_load(&attach_failed);
    atomic_store(&attach_display, NULL);
    pthread_mutex_unlock(&shm_attach_mu);
    if (!attached || failed) goto fail;
    x->shm_attached = true;
    /* The segment disappears even if the process crashes; server/client
     * attachments keep it alive until both have detached. */
    if (shmctl(x->shm.shmid, IPC_RMID, NULL) == 0) x->shm.shmid = -1;
    fprintf(stderr, "[capture] X11 MIT-SHM enabled (%dx%d)\n", width, height);
    return true;
fail:
    release_shm(x);
    x->try_shm = false;
    fprintf(stderr, "[capture] X11 MIT-SHM unavailable, using XGetImage\n");
    return false;
}

void tr_capture_x11_close(tr_capture_t *cap) {
    x11_capture_t *x = cap->x11;
    if (!x) return;
    release_shm(x);
    free(x->pixels);
    XCloseDisplay(x->display);
    free(x);
    cap->x11 = NULL;
}

static int64_t now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static uint8_t component(unsigned long pixel, unsigned long mask) {
    if (!mask) return 0;
    while (!(mask & 1)) { mask >>= 1; pixel >>= 1; }
    return (uint8_t)(((pixel & mask) * 255ul) / mask);
}

static void composite_cursor(x11_capture_t *x, int width, int height) {
    if (!x->fixes) return;
    XFixesCursorImage *cursor = XFixesGetCursorImage(x->display);
    if (!cursor) return;
    int left = cursor->x - cursor->xhot - x->output.x;
    int top = cursor->y - cursor->yhot - x->output.y;
    for (int y = 0; y < cursor->height; ++y) {
        int dy = top + y;
        if (dy < 0 || dy >= height) continue;
        for (int col = 0; col < cursor->width; ++col) {
            int dx = left + col;
            if (dx < 0 || dx >= width) continue;
            unsigned long p = cursor->pixels[(size_t)y * cursor->width + col];
            unsigned int a = (p >> 24) & 255;
            uint8_t *dst = x->pixels + ((size_t)dy * width + dx) * 4;
            /* XFixes returns premultiplied ARGB in native unsigned longs. */
            for (int c = 0; c < 3; ++c) {
                unsigned int v = ((p >> (c * 8)) & 255) + (dst[c] * (255 - a) + 127) / 255;
                dst[c] = (uint8_t)(v > 255 ? 255 : v);
            }
        }
    }
    XFree(cursor);
}

static bool capture_frame(tr_capture_t *cap, x11_capture_t *x) {
    XWindowAttributes a;
    XImage *image = NULL;
    int left = x->output.x, top = x->output.y;
    /* SHM setup takes a process-global X error-handler lock. Do it before
     * grabbing the server so concurrent capture sessions cannot deadlock. */
    if (XGetWindowAttributes(x->display, x->root, &a) && left >= 0 && top >= 0) {
        int w = x->output.width < a.width - left ? x->output.width : a.width - left;
        int h = x->output.height < a.height - top ? x->output.height : a.height - top;
        if (w > 0 && h > 0) (void)prepare_shm(x, w, h);
    }
    /* Validate dimensions again under the grab, as RandR may have resized
     * between SHM allocation and GetImage. Conversion/encoding is outside. */
    XGrabServer(x->display);
    int width = 0, height = 0;
    if (XGetWindowAttributes(x->display, x->root, &a) && left >= 0 && top >= 0) {
        width = x->output.width < a.width - left ? x->output.width : a.width - left;
        height = x->output.height < a.height - top ? x->output.height : a.height - top;
        if (width > 0 && height > 0 && a.visual->class == TrueColor) {
            if (x->shm_attached && x->shm_image &&
                x->shm_image->width == width && x->shm_image->height == height) {
                if (XShmGetImage(x->display, x->root, x->shm_image, left, top, AllPlanes)) {
                    image = x->shm_image;
                } else {
                    release_shm(x);
                    x->try_shm = false;
                }
            }
            if (!image)
                image = XGetImage(x->display, x->root, left, top, (unsigned)width,
                                  (unsigned)height, AllPlanes, ZPixmap);
        }
    }
    XUngrabServer(x->display);
    XFlush(x->display);
    if (!image) return false;
    size_t size = (size_t)width * height * 4;
    if (size > x->pixels_size) {
        uint8_t *pixels = realloc(x->pixels, size);
        if (!pixels) {
            if (image != x->shm_image) XDestroyImage(image);
            return false;
        }
        x->pixels = pixels;
        x->pixels_size = size;
    }
    if (image->bits_per_pixel == 32 && image->byte_order == LSBFirst &&
        image->red_mask == 0xff0000 && image->green_mask == 0xff00 && image->blue_mask == 0xff) {
        for (int y = 0; y < height; ++y)
            memcpy(x->pixels + (size_t)y * width * 4,
                   image->data + (size_t)y * image->bytes_per_line, (size_t)width * 4);
    } else {
        for (int y = 0; y < height; ++y) {
            for (int col = 0; col < width; ++col) {
                unsigned long p = XGetPixel(image, col, y);
                uint8_t *dst = x->pixels + ((size_t)y * width + col) * 4;
                dst[0] = component(p, image->blue_mask);
                dst[1] = component(p, image->green_mask);
                dst[2] = component(p, image->red_mask);
                dst[3] = 255;
            }
        }
    }
    if (image != x->shm_image) XDestroyImage(image);
    if (atomic_load(&cap->show_cursor)) composite_cursor(x, width, height);
    tr_frame_t frame = {
        .width = (uint32_t)width, .height = (uint32_t)height,
        .stride = (uint32_t)width * 4, .drm_format = 0x34325258u,
        .dmabuf_fd = -1, .shm_data = x->pixels, .shm_size = size,
        .pts_us = now_us(), .is_settle = atomic_exchange(&cap->settle_req, false),
    };
    cap->on_frame(&frame, cap->userdata);
    return true;
}

void *tr_capture_x11_thread(void *arg) {
    tr_capture_t *cap = arg;
    x11_capture_t *x = cap->x11;
    int64_t next = now_us(), next_outputs = next + 1000000;
    int current_fps = 0;
    int64_t interval = 1000000 / 60;
    while (!atomic_load(&cap->stop_req)) {
        int fps = atomic_load(&cap->target_fps);
        if (fps <= 0) fps = 60;
        if (fps > 240) fps = 240;
        if (current_fps != fps) {
            current_fps = fps;
            interval = 1000000 / fps;
            next = now_us();
        }
        int64_t now = now_us();
        if (now >= next_outputs) {
            if (!select_output(cap, x)) break;
            next_outputs = now + 1000000;
        }
        if (now >= next) {
            if (!capture_frame(cap, x)) break;
            next += interval;
            if (next < now_us()) next = now_us() + interval;
        }
        int64_t delay = next - now_us();
        int timeout = delay > 0 ? (int)((delay + 999) / 1000) : 0;
        struct pollfd wake = {.fd = cap->wake_fd, .events = POLLIN};
        if (poll(&wake, 1, timeout) > 0 && (wake.revents & POLLIN)) {
            uint64_t value;
            ssize_t ignored = read(cap->wake_fd, &value, sizeof(value));
            (void)ignored;
            next = now_us();
        }
    }
    tr_capture_x11_close(cap);
    atomic_store(&cap->active, false);
    return NULL;
}
