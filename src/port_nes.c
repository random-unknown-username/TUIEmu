/* TUIEmu host interface ("port layer") for the vendored PeakRacing/nes core.
 * The core sources are untouched; only this glue + a config header.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nes.h"
#include "nes_default.h"
#include "fb.h"

static FBuf *nes_fb;

void *nes_malloc(int num) { return malloc((size_t)num); }
void nes_free(void *address) { free(address); }
void *nes_memcpy(void *d, const void *s, size_t n) { return memcpy(d, s, n); }
void *nes_memset(void *d, int c, size_t n) { return memset(d, c, n); }
int nes_memcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }

int nes_initex(nes_t *nes) { (void)nes; return 0; }
int nes_deinitex(nes_t *nes) { (void)nes; return 0; }

/* The core assembles every frame in nes->nes_draw_data (NES_WIDTH*NES_HEIGHT
 * ARGB8888 pixels) and hands it to the host through this callback. */
int nes_draw(int x1, int y1, int x2, int y2, nes_color_t *color_data) {
    (void)x1; (void)y1; (void)x2; (void)y2; (void)color_data;
    return 0;
}

/* Called once per emulated frame; stop the core's internal loop here so the
   host can control pacing, input and redraw. */
void nes_frame(nes_t *nes) {
    if (nes_fb)
        memcpy(nes_fb->px, nes->nes_draw_data, NES_WIDTH * NES_HEIGHT * sizeof(uint32_t));
    nes->nes_quit = 1;
}

/* host helpers */
void nes_host_bind_fb(nes_t *nes, FBuf *fb) { (void)nes; nes_fb = fb; }
void nes_host_frame(nes_t *nes) {
    nes->nes_quit = 0;
    nes_run(nes); /* runs exactly one frame: nes_frame() sets quit */
}
