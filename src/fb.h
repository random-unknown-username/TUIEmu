#ifndef TUIEMU_FB_H
#define TUIEMU_FB_H

#include <stdint.h>

#define FB_MAX_W 256
#define FB_MAX_H 240

typedef struct {
    uint32_t px[FB_MAX_W * FB_MAX_H];   /* 0xFFRRGGBB */
    int w, h;
} FBuf;

/* one terminal cell: ▀ glyph, fg = top half, bg = bottom half */
typedef struct {
    uint32_t top, bot;
} Cell;

/* one quadrant cell: one of the ▖▗▘▝▀▄▌▐█ glyphs, with four truecolor
 * sub-pixels. The framebuffer mapper can downsample or nearest-neighbour
 * upscale those sub-pixels to fit the terminal. */
typedef struct {
    uint32_t tl, tr, bl, br;
} QuadCell;

void fb_copy(FBuf *f, const uint32_t *src);
void fb_downscale(const FBuf *f, Cell *grid, int cw, int ch);
void fb_quadrant(const FBuf *f, QuadCell *grid, int cw, int ch);
uint32_t fb_pal_gb(uint8_t i);
uint32_t fb_to_ansi256(uint32_t c);

#endif
