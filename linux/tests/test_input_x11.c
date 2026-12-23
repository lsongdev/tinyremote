/* Run only against a disposable X server (e.g. Xvfb), never the user's desktop. */
#include "tr_input_x11.h"
#include <X11/Xlib.h>
#include <X11/extensions/Xrandr.h>
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/wait.h>

/* An owner that offers only a MIME text target, not UTF8_STRING. */
static void set_mime_only_text(void) {
    int fds[2];
    assert(pipe(fds) == 0);
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        assert(dup2(fds[0], STDIN_FILENO) >= 0);
        close(fds[0]); close(fds[1]);
        execlp("xclip", "xclip", "-selection", "clipboard", "-in", "-target",
               "text/plain;charset=utf-8", (char *)NULL);
        _exit(127);
    }
    close(fds[0]);
    assert(write(fds[1], "MIME-only", 9) == 9);
    close(fds[1]);
    int status;
    assert(waitpid(pid, &status, 0) == pid);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

int main(void) {
    assert(getenv("TAILREMOTE_TEST_X11"));
    assert(tr_input_use_x11());
    assert(tr_x11_init_threads());
    Display *d = XOpenDisplay(NULL);
    assert(d);
    Window root = DefaultRootWindow(d);
    Window w = XCreateSimpleWindow(d, root, 0, 0, 640, 480, 0, 0, 0);
    XSelectInput(d, w, KeyPressMask | KeyReleaseMask | ButtonPressMask | ButtonReleaseMask);
    XMapWindow(d, w);
    XSetInputFocus(d, w, RevertToParent, CurrentTime);
    XSync(d, False);
    tr_input_t *in = tr_input_create_for_display(NULL);
    assert(in);
    /* Input is flushed on another Xlib connection. Poll observable state rather
       than assuming an overloaded X server processes the events within 30 ms. */
    char keys[32];
    Window rr, child;
    int rx = -1, ry = -1, wx, wy;
    unsigned mask = 0;
    tr_input_mouse_move(in, 0.5, 0.5);
    for (unsigned attempt = 0; attempt < 200; ++attempt) {
        assert(XQueryPointer(d, root, &rr, &child, &rx, &ry, &wx, &wy, &mask));
        if (rx == 320 && ry == 240) break;
        usleep(10000);
    }
    if (rx != 320 || ry != 240) {
        XWindowAttributes a;
        assert(XGetWindowAttributes(d, root, &a));
        int count = 0;
        XRRMonitorInfo *monitors = XRRGetMonitors(d, root, True, &count);
        fprintf(stderr, "X11 motion: pointer=%d,%d root=%dx%d monitors=%d\n", rx, ry, a.width, a.height, count);
        for (int i = 0; monitors && i < count; ++i)
            fprintf(stderr, "X11 monitor %d: origin=%d,%d size=%d,%d\n", i,
                    monitors[i].x, monitors[i].y, monitors[i].width, monitors[i].height);
        if (monitors) XRRFreeMonitors(monitors);
    }
    assert(rx == 320 && ry == 240);
    tr_input_key(in, "KeyA", true, TR_MOD_SHIFT); /* physical KeyA */
    for (unsigned attempt = 0; attempt < 200; ++attempt) {
        XQueryKeymap(d, keys);
        if ((keys[38 / 8] & (1 << (38 % 8))) && (keys[50 / 8] & (1 << (50 % 8)))) break;
        usleep(10000);
    }
    assert(XQueryPointer(d, root, &rr, &child, &rx, &ry, &wx, &wy, &mask));
    if (rx != 320 || ry != 240) fprintf(stderr, "X11 pointer changed after key: %d,%d\n", rx, ry);
    assert(rx == 320 && ry == 240);
    tr_input_mouse_button(in, 0, true);
    bool pressed = false;
    for (unsigned attempt = 0; attempt < 200; ++attempt) {
        XQueryKeymap(d, keys);
        assert(XQueryPointer(d, root, &rr, &child, &rx, &ry, &wx, &wy, &mask));
        pressed = (keys[38 / 8] & (1 << (38 % 8))) &&
                  (keys[50 / 8] & (1 << (50 % 8))) &&
                  rx == 320 && ry == 240 && (mask & Button1Mask);
        if (pressed) break;
        usleep(10000);
    }
    if (!pressed) fprintf(stderr, "X11 press state: x=%d y=%d mask=0x%x KeyA=%d Shift=%d\n",
                          rx, ry, mask, !!(keys[38 / 8] & (1 << (38 % 8))),
                          !!(keys[50 / 8] & (1 << (50 % 8))));
    assert(pressed);
    tr_input_release_all(in);
    tr_input_mouse_wheel(in, 40, -40);
    bool key_press = false, key_release = false, wheel = false, released = false;
    for (unsigned attempt = 0; attempt < 200; ++attempt) {
        XQueryKeymap(d, keys);
        assert(XQueryPointer(d, root, &rr, &child, &rx, &ry, &wx, &wy, &mask));
        released = !(keys[38 / 8] & (1 << (38 % 8))) &&
                   !(keys[50 / 8] & (1 << (50 % 8))) && !(mask & Button1Mask);
        while (XPending(d)) {
            XEvent e;
            XNextEvent(d, &e);
            if (e.type == KeyPress && e.xkey.keycode == 38) key_press = true;
            if (e.type == KeyRelease && e.xkey.keycode == 38) key_release = true;
            if (e.type == ButtonPress && e.xbutton.button == 4) wheel = true;
        }
        if (released && key_press && key_release && wheel) break;
        usleep(10000);
    }
    assert(released && key_press && key_release && wheel);
    const uint8_t text[] = "TailRemote X11 UTF-8: 日本語\n";
    assert(tr_clipboard_write("text/plain;charset=utf-8", text, sizeof(text) - 1) == 0);
    char mime[128] = {0};
    uint8_t *data = NULL;
    size_t len = 0;
    /* Let xclip acquire ownership. */
    usleep(50000);
    assert(tr_clipboard_read(mime, sizeof(mime), &data, &len) == 0);
    assert(len == sizeof(text) - 1 && memcmp(data, text, len) == 0);
    assert(strcmp(mime, "text/plain;charset=utf-8") == 0);
    free(data);
    set_mime_only_text();
    usleep(50000);
    mime[0] = '\0';
    assert(tr_clipboard_read(mime, sizeof(mime), &data, &len) == 0);
    assert(len == 9 && memcmp(data, "MIME-only", 9) == 0);
    assert(strcmp(mime, "text/plain;charset=utf-8") == 0);
    free(data);
    const uint8_t binary[] = {0, 1, 2, 0xff, 0};
    assert(tr_clipboard_write("image/png", binary, sizeof(binary)) == 0);
    usleep(50000);
    snprintf(mime, sizeof(mime), "image/png");
    assert(tr_clipboard_read(mime, sizeof(mime), &data, &len) == 0);
    assert(len == sizeof(binary) && memcmp(data, binary, len) == 0);
    free(data);
    tr_input_destroy(in);
    XDestroyWindow(d, w);
    XCloseDisplay(d);
    puts("X11 input + clipboard smoke test passed");
    return 0;
}
