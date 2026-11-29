/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>
#include <stddef.h>

#define SCREEN_W 320
#define SCREEN_H 170

/* Back buffer is always 320x170 XRGB8888; fb_flush converts to the panel. */
typedef struct {
    uint32_t px[SCREEN_W * SCREEN_H];
    int fd;
    uint8_t *mem;
    size_t size;
    int xres, yres, bpp, line_length;
    int roff, goff, boff, rlen, glen, blen;
} fb_t;

int  fb_open(fb_t *fb, const char *path);   /* 0 ok, -1 failed (headless) */
void fb_close(fb_t *fb);
void fb_flush(fb_t *fb);
void fb_clear(fb_t *fb, uint32_t rgb);
void fb_rect(fb_t *fb, int x, int y, int w, int h, uint32_t rgb);
int  fb_write_ppm(const fb_t *fb, const char *path);
