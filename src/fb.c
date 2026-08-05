#include "fb.h"
#include <stdlib.h>
#include <string.h>

/* DMG greenish classic palette */
static const uint32_t gb_pal[4] = {
    0x0F380F, 0x306230, 0x8BAC0F, 0x9BBC0F
};

uint32_t fb_pal_gb(uint8_t i) {
    return 0xFF000000u | gb_pal[i & 3];
}

/* dominant-color sample of a source region: the downscale for pixel art.
 * Averaging smears sprites into mud, and picking the single brightest pixel
 * makes white/light pixels shimmer through everywhere like noise. Instead,
 * count region colours in coarse buckets and output the average colour of
 * the most common bucket - sharp, stable, faithful. */
static uint32_t region_mode(const uint32_t *px, int fw,
                            int x0, int x1, int y0, int y1) {
    long cnt[64] = {0}, sr[64] = {0}, sg[64] = {0}, sb[64] = {0};
    for (int y = y0; y < y1; y++) {
        const uint32_t *row = &px[y * fw];
        for (int x = x0; x < x1; x++) {
            uint32_t c = row[x];
            int r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
            int k = ((r >> 6) << 4) | ((g >> 6) << 2) | (b >> 6);
            cnt[k]++;
            sr[k] += r;
            sg[k] += g;
            sb[k] += b;
        }
    }
    int best = 0;
    for (int k = 1; k < 64; k++)
        if (cnt[k] > cnt[best] || (cnt[k] == cnt[best] && k > best))
            best = k;
    if (!cnt[best])
        return 0;
    return 0xFF000000u
         | ((uint32_t)(sr[best] / cnt[best]) << 16)
         | ((uint32_t)(sg[best] / cnt[best]) << 8)
         | (uint32_t)(sb[best] / cnt[best]);
}

void fb_clear(FBuf *f, uint32_t c) {
    for (int i = 0; i < f->w * f->h; i++) f->px[i] = c;
}

void fb_downscale(const FBuf *f, Cell *grid, int cw, int ch) {
    for (int cy = 0; cy < ch; cy++) {
        int y0 = (cy * f->h) / ch;
        int y1 = ((cy + 1) * f->h) / ch;
        int ymid = (y0 + y1) / 2;
        if (ymid <= y0)        /* cell is taller than the source: pixel lives
                                * in the top half so it stays visible (fg) */
            ymid = y1;
        for (int cx = 0; cx < cw; cx++) {
            int x0 = (cx * f->w) / cw;
            int x1 = ((cx + 1) * f->w) / cw;
            int xmid = (x0 + x1) / 2;
            if (xmid <= x0)
                xmid = x1;
            Cell *out = &grid[cy * cw + cx];
            out->top = region_mode(f->px, f->w, x0, x1, y0, ymid);
            out->bot = region_mode(f->px, f->w, x0, x1, ymid, y1);
        }
    }
}

/* quadrant: each cell is a 2x2 region of source pixels; every sub-quadrant
 * gets its own color by mode bucket (crisp edges, like half-blocks). A
 * sub-quadrant with no pixels inherits its neighbor's color instead of
 * punching a black hole. */
void fb_quadrant(const FBuf *f, QuadCell *grid, int cw, int ch) {
    for (int cy = 0; cy < ch; cy++) {
        int y0 = (cy * f->h) / ch;
        int y1 = ((cy + 1) * f->h) / ch;
        if (y1 <= y0) y1 = y0 + 1;
        int ymid = y0 + (y1 - y0) / 2;
        if (ymid <= y0) ymid = y0 + 1;
        for (int cx = 0; cx < cw; cx++) {
            int x0 = (cx * f->w) / cw;
            int x1 = ((cx + 1) * f->w) / cw;
            if (x1 <= x0) x1 = x0 + 1;
            int xmid = x0 + (x1 - x0) / 2;
            if (xmid <= x0) xmid = x0 + 1;
            QuadCell *qc = &grid[cy * cw + cx];
            qc->tl = region_mode(f->px, f->w, x0, xmid, y0, ymid);
            qc->tr = region_mode(f->px, f->w, xmid, x1, y0, ymid);
            qc->bl = region_mode(f->px, f->w, x0, xmid, ymid, y1);
            qc->br = region_mode(f->px, f->w, xmid, x1, ymid, y1);
            if (!qc->tl) qc->tl = qc->tr ? qc->tr : (qc->bl ? qc->bl : qc->br);
            if (!qc->tr) qc->tr = qc->tl ? qc->tl : (qc->br ? qc->br : qc->bl);
            if (!qc->bl) qc->bl = qc->br ? qc->br : (qc->tl ? qc->tl : qc->tr);
            if (!qc->br) qc->br = qc->bl ? qc->bl : (qc->tr ? qc->tr : qc->tl);
        }
    }
}

uint32_t fb_to_ansi256(uint32_t c) {
    int r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
    int best = 16;
    uint32_t bestd = 0xFFFFFFFF;
    for (int i = 0; i < 256; i++) {
        int rr, gg, bb;
        if (i >= 232) {
            int v = 8 + (i - 232) * 10;
            rr = gg = bb = v;
        } else if (i >= 16) {
            int q = i - 16;
            rr = (q / 36) ? 55 + (q / 36) * 40 : 0;
            gg = (q / 6 % 6) ? 55 + (q / 6 % 6) * 40 : 0;
            bb = (q % 6) ? 55 + (q % 6) * 40 : 0;
        } else {
            rr = gg = bb = (i & 1) ? 128 : 0;
        }
        long dr = r - rr, d2 = g - gg, d3 = b - bb;
        uint32_t d = (uint32_t)(dr * dr + d2 * d2 + d3 * d3);
        if (d < bestd) { bestd = d; best = i; }
    }
    return best;
}