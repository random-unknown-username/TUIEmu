#include <ctype.h>
#include "tui.h"
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

/* ---------- terminal modes ---------- */

static struct termios g_saved;

static void gfx_probe(Tui *t);
static void kitty_delete_current(Tui *t);

int tui_open(Tui *t) {
struct termios raw;
    memset(t, 0, sizeof *t);

    if (tcgetattr(STDIN_FILENO, &g_saved) != 0)
        return -1;
    raw = g_saved;
    raw.c_lflag &= ~(ICANON | ECHO | ISIG | IEXTEN);
    raw.c_iflag &= ~(IXON | ICRNL | INLCR | ISTRIP);
    raw.c_cflag |= CS8;
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) != 0)
        return -1;

    fputs("\033[?1049h\033[?25l\033[H\033[2J", stdout);
    fflush(stdout);

    const char *ct = getenv("COLORTERM");
    t->truecolor = (ct && (strstr(ct, "truecolor") || strstr(ct, "24bit")));

    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        t->cols = ws.ws_col;
        t->rows = ws.ws_row;
    } else {
        t->cols = 80;
        t->rows = 24;
    }
    /* Kitty's query can provide the real cell size, but sixel-only and
     * ordinary terminals still need a sane physical-pixel estimate for
     * aspect-correct fit calculations. */
    t->cellw = 8;
    t->cellh = 16;
    t->needs_full_redraw = 1;
    t->clear_screen = 1;
    gfx_probe(t);
    return 0;
}

void tui_close(Tui *t) {
    kitty_delete_current(t);
    fputs("\x1b_G a=c\x1b\\", stdout);   /* delete any stale placements */
    free(t->kprev);
    t->kprev = NULL;
    free(t->prev);
    t->prev = NULL;
    tcsetattr(STDIN_FILENO, TCSANOW, &g_saved);
    fputs("\033[?25h\033[?1049l", stdout);
    fflush(stdout);
}

/* Probe the terminal's graphics capabilities once at tui_open:
 *  - kitty graphics:  q=1 -> "\x1b_G i=1;OK\x1b\\"  (or ENOSYS / EBADMSG /
 *                     no reply), q=2 -> "\x1b_G i=2;OK;<w>;<h>;<cw>;<ch>\x1b\\"
 *  - sixel:           ask DA1 ("\x1b[c"); a terminal that supports sixel
 *                     graphics answers with parameter "4" in the "?" list
 *                     (e.g. "\x1b[?1;2;4;22;28c").
 * Both queries go out together and one poll loop eats both replies.
 * Anything typed just before tui_open is drained first so it can't pretend
 * to be a reply. */
static void gfx_probe(Tui *t) {
    char dump[128];
    for (;;) {
        struct pollfd p = { STDIN_FILENO, POLLIN, 0 };
        if (poll(&p, 1, 0) <= 0) break;
        if (read(STDIN_FILENO, dump, sizeof dump) <= 0) break;
    }

    fputs("\x1b_G q=1\x1b\\\x1b_G q=2\x1b\\\x1b[c", stdout);
    fflush(stdout);

    char buf[480];
    size_t got = 0;
    int kitty_answered = 0;
    int kitty_ok = 0;
    struct pollfd p = { STDIN_FILENO, POLLIN, 0 };
for (int i = 0; i < 10 && got + 2 < sizeof buf; i++) {
        if (poll(&p, 1, 24) > 0) {
            ssize_t n = read(STDIN_FILENO, buf + got, sizeof buf - got - 1);
            if (n > 0)
                got += (size_t)n;
        }
        buf[got] = '\0';
        if (!kitty_answered) {
            if (strstr(buf, "i=1;OK")) {
                kitty_answered = 1;
                kitty_ok = 1;
            } else if (strstr(buf, "i=1;")) {
                /* Keep parsing the same burst: a sixel-capable terminal can
                 * quite legitimately reject kitty and answer DA1 too. */
                kitty_answered = 1;
            }
        }
        if (strstr(buf, "i=2;OK")) {
            int vals[4] = { 0, 0, 0, 0 };
            int nv = 0;
            const char *semi = strstr(buf, "i=2;OK") + 6;
            while (nv < 4 && (semi = strchr(semi, ';'))) {
                vals[nv++] = atoi(semi + 1);
                semi++;
            }
            if (vals[2] > 0 && vals[3] > 0) {
                t->cellw = vals[2];
                t->cellh = vals[3];
            }
            if (vals[0] > 0 && vals[1] > 0) {
                t->psx = (uint32_t)vals[0];
                t->psy = (uint32_t)vals[1];
            }
        }
        /* sixel: DA1 reply "\x1b[?p1;p2;...c" carries parameter 4 */
        if (!t->sixel) {
            const char *q = strstr(buf, "\x1b[?");
            if (q) {
                q += 3;
                for (;;) {
                    while (*q == ';') q++;
                    if (!isdigit((unsigned char)*q)) break;
                    char par[8];
                    size_t k = 0;
                    while (k + 1 < sizeof par && isdigit((unsigned char)q[k]))
                        par[k] = q[k], k++;
                    par[k] = '\0';
                    if (atoi(par) == 4)
                        t->sixel = 1;
                    q += k;
                }
            }
        }
    }
    if (!kitty_ok)
        return;                     /* no kitty reply at all */
    if (t->cellw <= 0 || t->cellh <= 0) {   /* old kitty without q=2 sizes */
        t->cellw = 8;
        t->cellh = 16;
    }
    if (!t->psx || !t->psy) {
        t->psx = (uint32_t)((long)t->cols * t->cellw);
        t->psy = (uint32_t)((long)t->rows * t->cellh);
    }
    t->kitty = 1;
}

static uint64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---- kitty graphics protocol ---- */

static const char b64tab[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void b64_append(char *o, int *n, const uint8_t *p, int len) {
    for (int i = 0; i < len; i += 3) {
        uint32_t v = ((uint32_t)p[i] << 16)
                   | ((i + 1 < len) ? (uint32_t)p[i + 1] << 8 : 0u)
                   | ((i + 2 < len) ? (uint32_t)p[i + 2] : 0u);
        o[(*n)++] = b64tab[(v >> 18) & 63];
        o[(*n)++] = b64tab[(v >> 12) & 63];
        o[(*n)++] = (i + 1 < len) ? b64tab[(v >> 6) & 63] : '=';
        o[(*n)++] = (i + 2 < len) ? b64tab[v & 63] : '=';
    }
}

static void kitty_delete_current(Tui *t) {
    if (!t->kitty_sent) return;
    printf("\x1b_Ga=d,d=I,i=%d\x1b\\", t->kitty_id);
    t->kitty_sent = 0;
}

/* upload fb as RGB888 and place it at the current image origin.
 * re-uploading the same image id replaces the previous placement. */
static void kitty_send(Tui *t, const FBuf *fb, int disp_w, int disp_h) {
    int cw = t->cellw > 0 ? t->cellw : 8;
    int ch = t->cellh > 0 ? t->cellh : 16;
    kitty_delete_current(t);
    t->kitty_id++;
    const int npx = fb->w * fb->h;
    uint8_t *rgb = malloc((size_t)npx * 3);
    if (!rgb) return;
    t->kitty_sent = 1;
    for (int i = 0; i < npx; i++) {
        uint32_t c = fb->px[i];
        rgb[i * 3] = (uint8_t)(c >> 16);
        rgb[i * 3 + 1] = (uint8_t)(c >> 8);
        rgb[i * 3 + 2] = (uint8_t)c;
    }
    char emu[6144];   /* worst chunk: 4096 bytes -> 5464 base64 + header + ST */
    const int CHUNK = 4096;
    int remaining = npx * 3, off = 0, chunk = 0;
    while (remaining > 0) {
        int take = remaining > CHUNK ? CHUNK : remaining;
        int more = remaining > take;
        int pn;
        if (chunk == 0)
            pn = snprintf(emu, sizeof emu,
                          "\x1b_G a=p,i=%d,q=2,f=24,s=%d,v=%d,c=%d,r=%d,m=%d;",
                          t->kitty_id, fb->w, fb->h,
                          (disp_w + cw - 1) / cw,
                          (disp_h + ch - 1) / ch,
                          more ? 1 : 0);
        else
            pn = snprintf(emu, sizeof emu, "\x1b_G m=%d;", more ? 1 : 0);
        b64_append(emu, &pn, rgb + off, take);
        fputs(emu, stdout);
        fputs("\x1b\\", stdout);
        off += take;
        remaining -= take;
        chunk++;
    }
    if (t->kprev_n != (uint32_t)npx) {
        free(t->kprev);
        t->kprev = malloc((size_t)npx * 3);
        t->kprev_n = (uint32_t)npx;
    }
    if (t->kprev)
        memcpy(t->kprev, rgb, (size_t)npx * 3);
    free(rgb);
}

/* ---------- input ---------- */

#define JB_UP      0x01
#define JB_DOWN    0x02
#define JB_LEFT    0x04
#define JB_RIGHT   0x08
#define JB_A       0x10
#define JB_B       0x20
#define JB_START   0x40
#define JB_SELECT  0x80

#define KEY_RELEASE_MS 600   /* how long a direction stays latched after the
                              * last evidence the key is still pressed */

/* consume one key press from a read chunk; returns:
 *   - a joypad bit (JB_*) for game controls,
 *   - 0 for a key with no mapping (X/Y/Z, modifiers, ...),
 *   - -1 if the chunk would need more bytes (incomplete CSI). */
static int decode_key(const uint8_t *buf, size_t n, size_t *used) {
    uint8_t c = buf[0];
    if (c == '\x1b') {
        if (n >= 2 && buf[1] == '[') {
            if (n < 3) return -1;
            switch (buf[2]) {
                case 'A': *used = 3; return (int)JB_UP;
                case 'B': *used = 3; return (int)JB_DOWN;
                case 'C': *used = 3; return (int)JB_RIGHT;
                case 'D': *used = 3; return (int)JB_LEFT;
                default:  *used = 3; return 0;
            }
        }
        if (n >= 3 && buf[1] == 'O') {   /* SS3: same arrows as CSI */
            switch (buf[2]) {
                case 'A': *used = 3; return (int)JB_UP;
                case 'B': *used = 3; return (int)JB_DOWN;
                case 'C': *used = 3; return (int)JB_RIGHT;
                case 'D': *used = 3; return (int)JB_LEFT;
                default:  *used = 3; return 0;
            }
        }
        if (n >= 2 && (buf[1] == '_' || buf[1] == ']' ||
                       buf[1] == 'P' || buf[1] == '^')) {
            /* APC/OSC/DCS/PM control string: skip everything up to the ST
             * terminator (ESC \). Terminals report things this way (kitty
             * graphics replies, OSC responses, ...), so the payload must
             * never be mistaken for keys or a quit. */
            for (size_t i = 2; i + 1 < n; i++)
                if (buf[i] == '\x1b' && buf[i + 1] == '\\') {
                    *used = i + 2;
                    return 0;
                }
            return -1;               /* string not finished in this chunk */
        }
        *used = 1;
        return -2;                   /* lone ESC: quit, unless more follows */
    }
    *used = 1;
    switch (c) {
        case 'q': case 'Q': return (int)JB_A;
        case 'e': case 'E': return (int)JB_B;
        case 'w': case 'W': case 'k': case 'K': return (int)JB_UP;
        case 's': case 'S': case 'j': case 'J': return (int)JB_DOWN;
        case 'a': case 'A': case 'h': case 'H': return (int)JB_LEFT;
        case 'd': case 'D': case 'l': case 'L': return (int)JB_RIGHT;
        case '\n': case '\r': return (int)JB_START;
        case '\t': case ' ': return (int)JB_SELECT;
        default: return 0;           /* X/Y/Z and the rest are dead */
    }
}

/* read whatever is currently queued on stdin, without ever blocking */
static size_t drain_keys(uint8_t *buf, size_t n) {
    size_t got = 0;
    for (;;) {
        struct pollfd p = { STDIN_FILENO, POLLIN, 0 };
        if (poll(&p, 1, 0) <= 0) break;   /* nothing more queued */
        ssize_t r = read(STDIN_FILENO, buf + got, n - got);
        if (r <= 0) break;
        got += (size_t)r;
        if (got >= n) break;
    }
    return got;
}

uint32_t tui_input(Tui *t, int timeout_ms) {
    uint64_t now = mono_ms();

    /* Wait for input, then read what's queued. */
    uint8_t raw[64];
    size_t n = 0;
    struct pollfd p = { STDIN_FILENO, POLLIN, 0 };
    if (poll(&p, 1, timeout_ms) > 0)
        n = drain_keys(raw, sizeof raw);

    /* prepend bytes stashed last call (an incomplete CSI sequence) */
    uint8_t buf[72];
    size_t bn = 0;
    if (t->pend_n > 0) {
        memcpy(buf, t->pend, t->pend_n);
        bn = t->pend_n;
        t->pend_n = 0;
    }
    if (n > sizeof buf - bn) n = sizeof buf - bn;
    memcpy(buf + bn, raw, n);
    bn += n;

    uint8_t press = 0;
    size_t off = 0;
    while (off < bn) {
        size_t used = 0;
        int jb = decode_key(buf + off, bn - off, &used);
        if (jb == -1) {             /* incomplete CSI: wait for the tail */
            t->pend_n = (uint8_t)(bn - off);
            memcpy(t->pend, buf + off, t->pend_n);
            break;
        }
        if (jb == -2) {             /* lone ESC: quit unless more follows */
            struct pollfd p = { STDIN_FILENO, POLLIN, 0 };
            if (poll(&p, 1, 30) > 0) {
                ssize_t r = read(STDIN_FILENO, raw, sizeof raw - 1);
                if (r > 0) {
                    memmove(raw + 1, raw, (size_t)r);
                    raw[0] = '\x1b';
                    size_t add = 1 + (size_t)r;
                    if (add > sizeof buf) add = sizeof buf;
                    memcpy(buf, raw, add);
                    bn = add;
                    off = 0;
                    continue;
                }
            }
            t->ui_events |= TUI_QUIT;
        } else if (jb > 0) {
            press |= (uint8_t)jb;
        } else {
            switch (buf[off]) {
                case 'o': case 'O': t->zoom_presses++;          break;
                case 'p': case 'P': t->ui_events |= TUI_PAUSE;  break;
                case 'm': case 'M': t->ui_events |= TUI_MODE;   break;
                default: break;
            }
        }
        off += used;
    }

    /* Pad model. Key presses remain "held" while the stream keeps coming;
     * a held direction stays latched for the whole hold - the gamepad is
     * polled by the cores every frame, so the button reads "pressed" on
     * every one of those frames (continuous, no dead gaps). The latch
     * drops exactly KEY_RELEASE_MS after the last key evidence, so a
     * single tap is exactly one press. */
    if (press) {
        if (!t->held || t->held_from + KEY_RELEASE_MS <= now) {
            t->held = press;                  /* fresh press starts the latch */
        } else {
            t->held |= press;
        }
        t->held_from = now;                   /* last evidence */
        t->dir_visible = t->held & 0x0F;      /* checked every frame, forever */
        if (press & ~0x0Fu)
            t->pulses |= press & ~0x0Fu;
    } else if (t->held && t->held_from + KEY_RELEASE_MS <= now) {
        t->held = 0;
        t->dir_visible = 0;
    }

    uint32_t out = t->dir_visible | t->pulses;
    t->pulses = 0;
    if (t->zoom_presses > 0) { out |= TUI_ZOOM; t->zoom_presses--; }
    if (t->ui_events & TUI_PAUSE) { out |= TUI_PAUSE; t->ui_events &= (uint16_t)~TUI_PAUSE; }
    if (t->ui_events & TUI_MODE)  { out |= TUI_MODE;  t->ui_events &= (uint16_t)~TUI_MODE; }
    if (t->ui_events & TUI_QUIT)  { out |= TUI_QUIT;  t->ui_events &= (uint16_t)~TUI_QUIT; }
    return out;
}

/* keep cols/rows in sync with the terminal; a size change forces a full
 * repaint of whatever mode is active */
static void tui_resize(Tui *t) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 &&
        ws.ws_col > 0 && ws.ws_row > 0 &&
        (ws.ws_col != t->cols || ws.ws_row != t->rows)) {
        t->cols = ws.ws_col;
        t->rows = ws.ws_row;
        t->needs_full_redraw = 1;
        t->clear_screen = 1;
    }
}

static void emit_cell(char *tmp, size_t n, int col, int row,
                      uint32_t top, uint32_t bot, int truecolor) {
    if (!truecolor) {
        int tp = (int)fb_to_ansi256(top);
        int bp = (int)fb_to_ansi256(bot);
        snprintf(tmp, n, "\033[%d;%dH\033[38;5;%dm\033[48;5;%dm\xE2\x96\x80",
                 row + 1, col + 1, bp, tp);
    } else {
        snprintf(tmp, n, "\033[%d;%dH\033[38;2;%d;%d;%dm\033[48;2;%d;%d;%dm\xE2\x96\x80",
                 row + 1, col + 1,
                 (top >> 16) & 0xFF, (top >> 8) & 0xFF, top & 0xFF,
                 (bot >> 16) & 0xFF, (bot >> 8) & 0xFF, bot & 0xFF);
    }
}

/* ---- framed window (half-block / quadrant) ----
 * row 1:  top border, title chip, and mode chip
 * rows 2..rows-2:  playfield, column 1 and `cols` carry the sides
 * rows-1:  bottom border
 * rows:    status footer
 */

static void frame_top(Tui *t, const char *label, const char *color) {
    char b[8192];
    int n = 0;
    int used = 2;                              /* ╭ ─ */
    int chip_cols = (int)strlen(label) + 4;     /* space + [label] + space */
    int tl = (int)strlen(t->title);
    if (tl > t->cols - chip_cols - 8)           /* keep the chip visible */
        tl = t->cols - chip_cols - 8;
    if (tl < 0) tl = 0;
    n += snprintf(b + n, sizeof b - n,
                  "\033[1;1H\033[0m\033[38;2;90;100;130m\xE2\x95\xAD\xE2\x94\x80"); /* ╭─ */
    if (tl > 0) {
        n += snprintf(b + n, sizeof b - n,
                      "\033[1;38;2;255;214;130m %.*s \033[38;2;90;100;130m",
                      tl, t->title);
        used += tl + 2;
    }
    n += snprintf(b + n, sizeof b - n,
                  " %s[%s] \033[38;2;90;100;130m", color, label);
    used += chip_cols;
    while (used < t->cols - 1 && n + 3 < (int)sizeof b) {
        b[n++] = (char)0xE2; b[n++] = (char)0x94; b[n++] = (char)0x80; /* ─ */
        used++;
    }
    n += snprintf(b + n, sizeof b - n, "\xE2\x95\xAE\033[K");          /* ╮ */
    fputs(b, stdout);
}

static void frame_bottom(Tui *t) {
    char b[8192];
    int n = 0;
    int used = 2;
    int r = t->rows - 1;                       /* just above the footer */
    n += snprintf(b + n, sizeof b - n,
                  "\033[%d;1H\033[0m\033[38;2;90;100;130m\xE2\x95\xB0", r); /* ╰ */
    while (used < t->cols - 1 && n + 3 < (int)sizeof b) {
        b[n++] = (char)0xE2; b[n++] = (char)0x94; b[n++] = (char)0x80; /* ─ */
        used++;
    }
    n += snprintf(b + n, sizeof b - n, "\xE2\x95\xAF\033[K");          /* ╯ */
    fputs(b, stdout);
}

static void frame_sides(Tui *t, int row) {      /* row: 0-based terminal row */
    printf("\033[%d;1H\033[38;2;90;100;130m\xE2\x95\x91"
           "\033[%d;%dH\xE2\x95\x91",
           row + 1, row + 1, t->cols > 1 ? t->cols : 2);
}

void tui_blit(Tui *t, const Cell *grid, int cols, int rows, const char *footer) {
    tui_resize(t);

    if (t->clear_screen) {
        kitty_delete_current(t);
        fputs("\033[H\033[2J", stdout);
        t->clear_screen = 0;
    }
    /* playfield sits inside the frame: rows 2..rows-2, cols 2..cols-1 */
    int iw = t->cols - 2, ih = t->rows - 3;
    if (iw < 1) iw = 1;
    if (ih < 1) ih = 1;
    int yoff = rows < ih ? (ih - rows) / 2 : 0;
    int xoff = 2 + (iw > cols ? (iw - cols) / 2 : 0);

    if (t->prev == NULL || t->prev_cols != cols || t->prev_rows != rows) {
        free(t->prev);
        t->prev = malloc((size_t)cols * rows * sizeof(Cell));
        t->prev_cols = cols;
        t->prev_rows = rows;
        memset(t->prev, 0, (size_t)cols * rows * sizeof(Cell));
        t->needs_full_redraw = 1;
    }

    char tmp[96];
    if (t->needs_full_redraw) {
        frame_top(t, "half-block", "\033[38;2;150;165;190m");
        frame_bottom(t);
        for (int cy = 0; cy < rows; cy++) {
            int r = 2 + yoff + cy;
            snprintf(tmp, sizeof tmp, "\033[%d;1H\033[0m\033[K", r);
            fputs(tmp, stdout);
            for (int cx = 0; cx < cols; cx++) {
                const Cell *c = &grid[(size_t)cy * cols + cx];
                emit_cell(tmp, sizeof tmp, cx + xoff, r, c->top, c->bot, t->truecolor);
                fputs(tmp, stdout);
                if (t->prev)
                    t->prev[(size_t)cy * cols + cx] = *c;
            }
            frame_sides(t, r);
        }
        t->needs_full_redraw = 0;
    } else {
        for (int cy = 0; cy < rows; cy++)
            for (int cx = 0; cx < cols; cx++) {
                const Cell *a = &grid[(size_t)cy * cols + cx];
                Cell *b = &t->prev[(size_t)cy * cols + cx];
                if (a->top == b->top && a->bot == b->bot)
                    continue;
                emit_cell(tmp, sizeof tmp, cx + xoff, 2 + yoff + cy,
                          a->top, a->bot, t->truecolor);
                fputs(tmp, stdout);
                *b = *a;
            }
    }
    char foot[768];
    snprintf(foot, sizeof foot,
             "\033[%d;1H\033[0m\033[38;2;140;155;185m\033[48;2;16;16;28m%s  \033[K",
             t->rows, footer);
    fputs(foot, stdout);
    fflush(stdout);
}

/* ---- quadrant ---- */

/* one quadrant cell: pick the block-element glyph that matches the 2x2
 * color pattern and paint it with the fg/bg pair. Covers every 1/2-color
 * pattern and both reachable 3-color corners; four distinct colors and the
 * two un-encodable 3-corner flips fall back to the nearest block. */
static void emit_quad(char *tmp, size_t n, int col, int row, const QuadCell *qc,
                      int truecolor) {
    uint32_t c[4] = { qc->tl, qc->tr, qc->bl, qc->br };
    uint32_t fg = c[0], bg = c[0];
    unsigned int pat = 1u;         /* bit i = sub-pixel i shares the fg color */
    for (int i = 1; i < 4; i++) {
        if (c[i] == fg) {
            pat |= 1u << i;
        } else if (bg == c[0]) {   /* no bg color claimed yet */
            bg = c[i];
        } else if (c[i] != bg) {
            /* a third distinct color: prefer the tl+br diagonal */
            pat = 0x9u;
            break;
        }
    }
    /* sub-pixel order: 0=tl 1=tr 2=bl 3=br */
    static const uint8_t glyphs[16] = {
        [0x0] = 0x20,              /* blank */
        [0x1] = 0x98,              /* tl  U+2598 */
        [0x2] = 0x9D,              /* tr  U+259D */
        [0x3] = 0x80,              /* tl+tr  U+2580 top half */
        [0x4] = 0x96,              /* bl  U+2596 */
        [0x5] = 0x99,              /* tl+bl  U+2599 */
        [0x6] = 0x9E,              /* tr+bl  U+259E diagonal */
        [0x7] = 0x9B,              /* tl+tr+bl  U+259B */
        [0x8] = 0x97,              /* br  U+2597 */
        [0x9] = 0x9A,              /* tl+br  U+259A diagonal */
        [0xA] = 0x9F,              /* tr+br  U+259F */
        [0xB] = 0x9C,              /* tl+tr+br  U+259C */
        [0xC] = 0x84,              /* bl+br  U+2584 bottom half */
        [0xD] = 0x88,              /* all but tr: no glyph, full block */
        [0xE] = 0x88,              /* all but tl: no glyph, full block */
        [0xF] = 0x88,              /* full  U+2588 */
    };
    uint8_t g = glyphs[pat];
    if (g == 0x20) fg = bg = c[0]; /* blank cell: paint the flat color */
    int pn = snprintf(tmp, n, "\033[%d;%dH", row + 1, col + 1);
    if (!truecolor) {
        pn += snprintf(tmp + pn, n - (size_t)pn, "\033[38;5;%dm\033[48;5;%dm",
                       fb_to_ansi256(fg), fb_to_ansi256(bg));
    } else {
        pn += snprintf(tmp + pn, n - (size_t)pn,
                       "\033[38;2;%d;%d;%dm\033[48;2;%d;%d;%dm",
                       (int)((fg >> 16) & 0xFF), (int)((fg >> 8) & 0xFF),
                       (int)(fg & 0xFF),
                       (int)((bg >> 16) & 0xFF), (int)((bg >> 8) & 0xFF),
                       (int)(bg & 0xFF));
    }
    if (g == 0x20) {
        tmp[pn++] = ' ';           /* reserve the cell, keep the bg */
    } else {
        uint32_t cp = 0x2580u | g; /* U+2580..U+259F */
        tmp[pn++] = (char)(0xE0 | (cp >> 12));
        tmp[pn++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        tmp[pn++] = (char)(0x80 | (cp & 0x3F));
    }
    tmp[pn] = '\0';
}

/* quadrant mode repaints fully every frame; leaving it invalidates the
 * half-block diff because the two modes use different cell encodings. */
void tui_blit_quadrant(Tui *t, const QuadCell *grid, int cols, int rows,
                       const char *footer) {
    tui_resize(t);
    if (t->clear_screen) {
        kitty_delete_current(t);
        fputs("\033[H\033[2J", stdout);
        t->clear_screen = 0;
    }
    t->prev_cols = -1;
    char tmp[96];
    int iw = t->cols - 2, ih = t->rows - 3;
    if (iw < 1) iw = 1;
    if (ih < 1) ih = 1;
    int yoff = rows < ih ? (ih - rows) / 2 : 0;
    int xoff = 2 + (iw > cols ? (iw - cols) / 2 : 0);
    frame_top(t, "quadrant", "\033[38;2;235;150;235m");
    frame_bottom(t);
    for (int cy = 0; cy < rows; cy++) {
        int r = 2 + yoff + cy;
        snprintf(tmp, sizeof tmp, "\033[%d;1H\033[0m\033[K", r);
        fputs(tmp, stdout);
        for (int cx = 0; cx < cols; cx++) {
            const QuadCell *qc = &grid[(size_t)cy * cols + cx];
            emit_quad(tmp, sizeof tmp, cx + xoff, r, qc, t->truecolor);
            fputs(tmp, stdout);
        }
        frame_sides(t, r);
    }
    char foot[768];
    snprintf(foot, sizeof foot,
             "\033[%d;1H\033[0m\033[38;2;140;155;185m\033[48;2;16;16;28m%s  \033[K",
             t->rows, footer);
    fputs(foot, stdout);
    fflush(stdout);
}

/* ---- kitty ---- */

void tui_blit_kitty(Tui *t, const FBuf *fb, int px_w, int px_h,
                    const char *footer) {
    tui_resize(t);
    if (t->clear_screen) {
        kitty_delete_current(t);
        fputs("\033[H\033[2J", stdout);
        t->clear_screen = 0;
    }
    t->prev_cols = -1;
    if (t->image_col < 0) t->image_col = 0;
    if (t->image_row < 0) t->image_row = 0;
    if (t->image_col >= t->cols) t->image_col = t->cols - 1;
    if (t->image_row >= t->rows) t->image_row = t->rows - 1;
    printf("\033[%d;%dH", t->image_row + 1, t->image_col + 1);
    kitty_send(t, fb, px_w, px_h);
    char foot[768];
    snprintf(foot, sizeof foot,
             "\033[%d;1H\033[0m\033[38;2;140;155;185m\033[48;2;16;16;28m%s  \033[K",
             t->rows, footer);
    fputs(foot, stdout);
    fflush(stdout);
}

/* ---- sixel ---- */

/* DEC sixel raster, uploaded at the computed fit resolution. DCS "q" carries
 * a palette and then
 * one band per sixel row: each character is one pixel column of six rows
 * (char = 63 + a bit per lit row). A band is drawn in horizontal slices
 * where the 6-row color vector is constant; within a slice every distinct
 * color gets one pass over its rows. LF advances to the next band. */
void tui_blit_sixel(Tui *t, const FBuf *fb, int pxw, int pxh, const char *footer) {
    tui_resize(t);
    if (t->clear_screen) {
        kitty_delete_current(t);
        fputs("\033[H\033[2J", stdout);
        t->clear_screen = 0;
    }
    t->prev_cols = -1;
    if (t->image_col < 0) t->image_col = 0;
    if (t->image_row < 0) t->image_row = 0;
    if (t->image_col >= t->cols) t->image_col = t->cols - 1;
    if (t->image_row >= t->rows) t->image_row = t->rows - 1;
    printf("\033[%d;%dH", t->image_row + 1, t->image_col + 1);

    /* sorted palette of distinct frame colors, capped at 256 */
    uint32_t pal[256];
    int np = 0;
    for (int i = 0; i < fb->w * fb->h; i++) {
        uint32_t c = fb->px[i] & 0xFFFFFFu;
        int lo = 0, hi = np;
        while (lo < hi) {
            int mid = (lo + hi) / 2;
            if (pal[mid] < c) lo = mid + 1; else hi = mid;
        }
        if (lo < np && pal[lo] == c)
            continue;
        if (np >= 256)
            continue;               /* too colorful: extra colors map to 0 */
        memmove(pal + lo + 1, pal + lo, (size_t)(np - lo) * sizeof pal[0]);
        pal[lo] = c;
        np++;
    }
    if (!np) {
        pal[0] = 0;
        np = 1;
    }

    int bands = (pxh + 5) / 6;
    fputs("\x1bPq", stdout);        /* DCS + sixel introducer */
    printf("\"1;1;%d;%d", pxw, pxh); /* raster size for exact placement */
    for (int i = 0; i < np; i++)    /* palette in 0..100 units */
        printf("#P%d;%d;%d;%d", i,
               (int)(((pal[i] >> 16) & 0xFF) * 100 / 255),
               (int)(((pal[i] >> 8) & 0xFF) * 100 / 255),
               (int)((pal[i] & 0xFF) * 100 / 255));

    uint8_t *vec = malloc((size_t)pxw * 6);
    if (!vec) {
        fputs("\x1b\\", stdout);
        return;
    }
    for (int b = 0; b < bands; b++) {
        int y0 = b * 6;
        for (int x = 0; x < pxw; x++) {
            int sx = (int)(((long)(x + 1) * fb->w - 1) / pxw);
            for (int r = 0; r < 6; r++) {
                if (y0 + r >= pxh) {
                    vec[x * 6 + r] = 0;
                    continue;
                }
                int sy = (int)(((long)(y0 + r + 1) * fb->h - 1) / pxh);
                if (sy < 0) sy = 0;
                if (sy >= fb->h) sy = fb->h - 1;
                uint32_t c = fb->px[(size_t)sy * fb->w + sx] & 0xFFFFFFu;
                uint8_t idx = 0;
                if (np == 1)
                    idx = 0;
                else if (np <= 8) {          /* linear scan for tiny palettes */
                    for (int k = 0; k < np; k++)
                        if (pal[k] == c) { idx = (uint8_t)k; break; }
                } else {
                    int lo = 0, hi = np;
                    while (lo < hi) {
                        int mid = (lo + hi) / 2;
                        if (pal[mid] < c) lo = mid + 1; else hi = mid;
                    }
                    if (lo < np && pal[lo] == c) idx = (uint8_t)lo;
                }
                vec[x * 6 + r] = idx;
            }
        }
        /* slices: maximal runs of identical 6-row color vectors */
        int x = 0;
        while (x < pxw) {
            int xe = x + 1;
            while (xe < pxw && !memcmp(vec + x * 6, vec + xe * 6, 6))
                xe++;
            fputs("$", stdout);             /* back to column 0 of the band */
            if (x > 0) printf("!%d ", x);   /* skip to the slice */
            int used[6], nu = 0;
            /* distinct colors present in the slice */
            nu = 0;
            for (int cx = 0; cx < xe - x; cx++)
                for (int r = 0; r < 6; r++) {
                    uint8_t c = vec[(x + cx) * 6 + r];
                    int seen = 0;
                    for (int k = 0; k < nu; k++)
                        if (used[k] == c) { seen = 1; break; }
                    if (!seen && nu < 6) used[nu++] = c;
                }
            for (int u = 0; u < nu; u++) {
                if (u > 0) { fputs("$", stdout); if (x > 0) printf("!%d ", x); }
                printf("#%d", used[u]);
                int i = x;
                while (i < xe) {
                    unsigned char ch = 63;
                    for (int r = 0; r < 6; r++)
                        if (vec[i * 6 + r] == (uint8_t)used[u])
                            ch |= (unsigned char)(1u << r);
                    int j = i + 1;
                    while (j < xe) {
                        unsigned char ch2 = 63;
                        for (int r = 0; r < 6; r++)
                            if (vec[j * 6 + r] == (uint8_t)used[u])
                                ch2 |= (unsigned char)(1u << r);
                        if (ch2 != ch) break;
                        j++;
                    }
                    if (j - i >= 3)
                        printf("!%d%c", j - i, ch);
                    else
                        for (int k = i; k < j; k++) putchar(ch);
                    i = j;
                }
            }
            x = xe;
        }
        fputs("\n", stdout);        /* LF: next sixel row */
    }
    free(vec);
    fputs("\x1b\\", stdout);        /* ST: leave sixel mode */

    char foot[768];
    snprintf(foot, sizeof foot,
             "\033[%d;1H\033[0m\033[38;2;140;155;185m\033[48;2;16;16;28m%s  \033[K",
             t->rows, footer);
    fputs(foot, stdout);
    fflush(stdout);
}
