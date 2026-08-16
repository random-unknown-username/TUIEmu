#ifndef TUIEMU_TUI_H
#define TUIEMU_TUI_H

#include "fb.h"
#include <stdint.h>
#include <stdio.h>

/* one-shot system events (upper bits of the tui_input() mask) */
#define TUI_ZOOM   0x0100u
#define TUI_PAUSE  0x0200u
#define TUI_QUIT   0x0400u
#define TUI_MODE   0x0800u

/* rasterization modes */
#define GMODE_HALF    0   /* half-blocks:  1x2 sub-pixels per cell */
#define GMODE_QUAD    1   /* quadrants:    2x2 truecolor sub-pixels per cell */
#define GMODE_KITTY   2   /* kitty protocol: real pixels */
#define GMODE_SIXEL   3   /* DEC sixel raster: real pixels */
#define GMODE_COUNT   4

typedef struct {
    int cols, rows;
    int truecolor;
    Cell *prev;               /* last blitted grid, for diffing */
    int prev_cols, prev_rows;
    int needs_full_redraw;
    int frame_no;

    /* input state */
    uint8_t held;             /* direction/button bits currently held */
    uint64_t held_from;       /* monotonic ms of last key evidence */
    uint8_t dir_visible;      /* what the game sees this frame (held latch) */
    uint8_t pulses;           /* one-shot button events, consumed by caller */
    uint16_t ui_events;       /* TUI_ZOOM/PAUSE/QUIT events pending */
    uint8_t zoom_presses;     /* burst-safe zoom count: one per key press */
    uint8_t pend[4];          /* partial escape sequence awaiting its tail */
    uint8_t pend_n;

    /* rasterization */
    int mode;                 /* GMODE_* currently active */
    char title[80];           /* window title shown in the frame top border */
    int kitty;                /* terminal answered the kitty graphics query */
    int kitty_sent;           /* an image with the current id is uploaded */
    int kitty_id;             /* increment on every re-upload */
    uint32_t psx, psy;        /* terminal size in pixels (0 = unknown) */
    int cellw, cellh;         /* terminal cell size in pixels */
    int image_col, image_row;  /* origin for kitty/sixel images, 0-based */
    uint8_t *kprev;           /* last transmitted framebuffer, for diffing */
    uint32_t kprev_n;
    int sixel;                /* terminal announced sixel graphics (DA1) */
    int clear_screen;         /* full repaint requested (mode switch/resize) */
} Tui;

int  tui_open(Tui *t);
void tui_close(Tui *t);
/* Returns a bitmask per frame:
 *   bits 0-7  = joypad state (JB_UP..JB_SELECT layout from port.h, i.e.
 *               UP=1 DOWN=2 LEFT=4 RIGHT=8 A=0x10 B=0x20 START=0x40 SELECT=0x80)
 *   bit  8    = KEY_ZOOM  (one-shot)
 *   bit  9    = KEY_PAUSE (one-shot)
 *   bit 10    = KEY_QUIT  (one-shot)
 *   bit 11    = KEY_MODE  (one-shot)
 * Direction/button bits are polled by the cores every frame; a held pad
 * stays visible on every one of those frames (continuous, no dead gaps),
 * and drops exactly one release window after the last key evidence. */
uint32_t tui_input(Tui *t, int timeout_ms);
void tui_blit(Tui *t, const Cell *grid, int cols, int rows, const char *footer);
void tui_blit_quadrant(Tui *t, const QuadCell *grid, int cols, int rows,
                       const char *footer);
void tui_blit_kitty(Tui *t, const FBuf *fb, int px_w, int px_h,
                    const char *footer);
void tui_blit_sixel(Tui *t, const FBuf *fb, int px_w, int px_h,
                    const char *footer);

#endif
