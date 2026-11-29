/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>

enum {
    K_NONE = 0,
    K_CHAR,      /* ch holds a Unicode code point (already shifted / symbol layer) */
    K_ENTER, K_BACKSPACE, K_ESC, K_TAB,
    K_UP, K_DOWN, K_LEFT, K_RIGHT,
    K_HOME, K_END, K_PGUP, K_PGDN, K_DEL,
};

enum { MOD_SHIFT = 1, MOD_CTRL = 2, MOD_ALT = 4, MOD_FN = 8 };

typedef struct {
    int type;
    uint32_t ch;
    int mods;
    int pressed;  /* 1 = press/repeat, 0 = release (only reported for K_ESC) */
    int repeat;
} key_event_t;

#define INPUT_MAX_FDS 8

typedef struct {
    int fds[INPUT_MAX_FDS];
    int custom_ok[INPUT_MAX_FDS]; /* apply the CardputerZero symbol-layer codes */
    int nfds;
    int shift, ctrl, alt, fn, caps;
} input_t;

void input_open(input_t *in);
void input_close(input_t *in);
/* Read one device fd; returns number of events written to out (max n). */
int  input_read(input_t *in, int idx, key_event_t *out, int n);
