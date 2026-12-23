#pragma once

#include "tr_input.h"
#include <stdlib.h>
#include <string.h>

#include "tr_capture.h"
static inline bool tr_input_use_x11(void) { return tr_capture_is_x11(); }

bool tr_x11_init_threads(void);
typedef struct tr_input_x11 tr_input_x11_t;
tr_input_x11_t *tr_input_x11_create(const char *output);
void tr_input_x11_destroy(tr_input_x11_t *in);
void tr_input_x11_set_output(tr_input_x11_t *in, const char *output);
void tr_input_x11_move(tr_input_x11_t *in, double x, double y);
void tr_input_x11_button(tr_input_x11_t *in, uint32_t button, bool down);
void tr_input_x11_wheel(tr_input_x11_t *in, double dx, double dy);
void tr_input_x11_key(tr_input_x11_t *in, uint32_t evdev, bool down, uint8_t mods);
void tr_input_x11_release_all(tr_input_x11_t *in);
