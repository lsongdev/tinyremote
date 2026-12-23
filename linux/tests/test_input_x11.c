/* Run only against a disposable X server (e.g. Xvfb), never the user's desktop. */
#include "tr_input_x11.h"
#include <X11/Xlib.h>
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
    tr_input_mouse_move(in, 0.5, 0.5);
    tr_input_key(in, "KeyA", true, TR_MOD_SHIFT); /* physical KeyA */
    tr_input_mouse_button(in, 0, true);
    usleep(30000);
    char keys[32];
    XQueryKeymap(d, keys);
    assert(keys[38 / 8] & (1 << (38 % 8)));
    assert(keys[50 / 8] & (1 << (50 % 8)));
    Window rr, child;
    int rx, ry, wx, wy;
    unsigned mask;
    assert(XQueryPointer(d, root, &rr, &child, &rx, &ry, &wx, &wy, &mask));
    assert(rx == 320 && ry == 240 && (mask & Button1Mask));
    tr_input_release_all(in);
    tr_input_mouse_wheel(in, 40, -40);
    usleep(30000);
    XQueryKeymap(d, keys);
    assert(!(keys[38 / 8] & (1 << (38 % 8))));
    assert(!(keys[50 / 8] & (1 << (50 % 8))));
    assert(XQueryPointer(d, root, &rr, &child, &rx, &ry, &wx, &wy, &mask));
    assert(!(mask & Button1Mask));
    bool key_press = false, key_release = false, wheel = false;
    while (XPending(d)) {
        XEvent e;
        XNextEvent(d, &e);
        if (e.type == KeyPress && e.xkey.keycode == 38) key_press = true;
        if (e.type == KeyRelease && e.xkey.keycode == 38) key_release = true;
        if (e.type == ButtonPress && e.xbutton.button == 4) wheel = true;
    }
    assert(key_press && key_release && wheel);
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
