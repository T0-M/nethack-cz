/* SPDX-License-Identifier: MIT */
#define _POSIX_C_SOURCE 200809L
#include "fb.h"

#include <fcntl.h>
#include <linux/fb.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

int fb_open(fb_t *fb, const char *path)
{
    struct fb_var_screeninfo v;
    struct fb_fix_screeninfo f;

    fb->fd = -1;
    fb->mem = NULL;
    fb->fd = open(path, O_RDWR | O_CLOEXEC);
    if (fb->fd < 0) return -1;
    if (ioctl(fb->fd, FBIOGET_VSCREENINFO, &v) < 0 ||
        ioctl(fb->fd, FBIOGET_FSCREENINFO, &f) < 0) {
        close(fb->fd);
        fb->fd = -1;
        return -1;
    }
    if (v.bits_per_pixel != 16 && v.bits_per_pixel != 32) {
        fprintf(stderr, "nethack-cz: unsupported framebuffer depth %u\n", v.bits_per_pixel);
        close(fb->fd);
        fb->fd = -1;
        return -1;
    }
    fb->xres = (int)v.xres;
    fb->yres = (int)v.yres;
    fb->bpp = (int)v.bits_per_pixel;
    fb->line_length = (int)f.line_length;
    fb->roff = v.red.offset;   fb->rlen = v.red.length;
    fb->goff = v.green.offset; fb->glen = v.green.length;
    fb->boff = v.blue.offset;  fb->blen = v.blue.length;
    fb->size = (size_t)f.line_length * v.yres;
    fb->mem = mmap(NULL, fb->size, PROT_READ | PROT_WRITE, MAP_SHARED, fb->fd, 0);
    if (fb->mem == MAP_FAILED) {
        fb->mem = NULL;
        close(fb->fd);
        fb->fd = -1;
        return -1;
    }
    return 0;
}

void fb_close(fb_t *fb)
{
    if (fb->mem) munmap(fb->mem, fb->size);
    if (fb->fd >= 0) close(fb->fd);
    fb->mem = NULL;
    fb->fd = -1;
}

static inline uint32_t pack(const fb_t *fb, uint32_t rgb)
{
    uint32_t r = (rgb >> 16) & 0xff, g = (rgb >> 8) & 0xff, b = rgb & 0xff;
    return ((r >> (8 - fb->rlen)) << fb->roff) |
           ((g >> (8 - fb->glen)) << fb->goff) |
           ((b >> (8 - fb->blen)) << fb->boff);
}

void fb_flush(fb_t *fb)
{
    if (!fb->mem) return;
    int w = fb->xres < SCREEN_W ? fb->xres : SCREEN_W;
    int h = fb->yres < SCREEN_H ? fb->yres : SCREEN_H;
    for (int y = 0; y < h; y++) {
        uint8_t *row = fb->mem + (size_t)y * fb->line_length;
        const uint32_t *src = fb->px + y * SCREEN_W;
        if (fb->bpp == 16) {
            uint16_t *d = (uint16_t *)row;
            for (int x = 0; x < w; x++) d[x] = (uint16_t)pack(fb, src[x]);
        } else {
            uint32_t *d = (uint32_t *)row;
            for (int x = 0; x < w; x++) d[x] = pack(fb, src[x]);
        }
    }
}

void fb_clear(fb_t *fb, uint32_t rgb)
{
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) fb->px[i] = rgb;
}

void fb_rect(fb_t *fb, int x, int y, int w, int h, uint32_t rgb)
{
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > SCREEN_W ? SCREEN_W : x + w;
    int y1 = y + h > SCREEN_H ? SCREEN_H : y + h;
    for (int yy = y0; yy < y1; yy++)
        for (int xx = x0; xx < x1; xx++) fb->px[yy * SCREEN_W + xx] = rgb;
}

int fb_write_ppm(const fb_t *fb, const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "P6\n%d %d\n255\n", SCREEN_W, SCREEN_H);
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) {
        uint8_t c[3] = {(uint8_t)(fb->px[i] >> 16), (uint8_t)(fb->px[i] >> 8), (uint8_t)fb->px[i]};
        fwrite(c, 1, 3, f);
    }
    fclose(f);
    return 0;
}
