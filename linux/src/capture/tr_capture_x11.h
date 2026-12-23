#pragma once
#include "tr_capture.h"

/* Internal X11 implementation; uses the session-owned Display on its thread. */
int tr_capture_x11_list_displays(tr_display_t *out, int max_out);
bool tr_capture_x11_open(tr_capture_t *cap);
void tr_capture_x11_close(tr_capture_t *cap);
void *tr_capture_x11_thread(void *arg);

bool tr_x11_init_threads(void);
