/* TUIEmu - NES & Game Boy emulation engine for the terminal.
 * TUI rendering layer written from scratch; cores are vendored (see README).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <dirent.h>

#include "fb.h"
#include "tui.h"
#include "port.h"
#include "nes.h"

typedef enum { SYS_NES, SYS_GB } Sys;

static uint64_t now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static unsigned char *load_file(const char *path, long *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *b = malloc(n > 0 ? (size_t)n : 1);
    if (!b) { fclose(f); return NULL; }
    if (fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); fclose(f); return NULL; }
    fclose(f);
    *out_len = n;
    return b;
}

static int detect_system(const unsigned char *d, long n, const char *path) {
    if (n >= 4 && d[0] == 'N' && d[1] == 'E' && d[2] == 'S' && d[3] == 0x1A)
        return (int)SYS_NES;
    if (n >= 156 && d[0x104] == 0xCE && d[0x105] == 0xED && d[0x106] == 0x66 && d[0x107] == 0x66)
        return (int)SYS_GB;
    const char *ext = strrchr(path, '.');
    if (ext) {
        if (!strcasecmp(ext, ".nes")) return (int)SYS_NES;
        if (!strcasecmp(ext, ".gb") || !strcasecmp(ext, ".gbc")) return (int)SYS_GB;
    }
    return -1;
}

/* host-neutral joypad bits; translated to each console's mapping */
#define JB_UP      0x01
#define JB_DOWN    0x02
#define JB_LEFT    0x04
#define JB_RIGHT   0x08
#define JB_A       0x10
#define JB_B       0x20
#define JB_START   0x40
#define JB_SELECT  0x80

/* ------------------------ engine driver ------------------------ */

typedef struct {
    void (*one_frame)(void *ctx);
    void (*apply_joy)(void *ctx, uint8_t joy);
    int w, h;
} Engine;

static void nes_one_frame(void *ctx) { nes_host_frame((nes_t *)ctx); }
static void gb_one_frame(void *ctx)  { gb_host_frame((GbHost *)ctx); }

static void nes_apply_joy(void *ctx, uint8_t j) {
    nes_t *nes = (nes_t *)ctx;
    nes->nes_cpu.joypad.joypad =
        ((j & JB_A)     ? 0x8000u : 0) |
        ((j & JB_B)     ? 0x4000u : 0) |
        ((j & JB_START) ? 0x2000u : 0) |
        ((j & JB_SELECT)? 0x1000u : 0) |
        ((j & JB_UP)    ? 0x0800u : 0) |
        ((j & JB_DOWN)  ? 0x0400u : 0) |
        ((j & JB_LEFT)  ? 0x0200u : 0) |
        ((j & JB_RIGHT) ? 0x0100u : 0);
}

static void gb_apply_joy(void *ctx, uint8_t j) {
    uint32_t bits =
        ((j & JB_UP)     ? GBJ_UP     : 0) |
        ((j & JB_DOWN)   ? GBJ_DOWN   : 0) |
        ((j & JB_LEFT)   ? GBJ_LEFT   : 0) |
        ((j & JB_RIGHT)  ? GBJ_RIGHT  : 0) |
        ((j & JB_A)      ? GBJ_A      : 0) |
        ((j & JB_B)      ? GBJ_B      : 0) |
        ((j & JB_START)  ? GBJ_START  : 0) |
        ((j & JB_SELECT) ? GBJ_SELECT : 0);
    gb_host_joy((GbHost *)ctx, bits);
}

/* ------------------------ headless dump ------------------------ */

static void dump_ansi(FILE *o, const FBuf *fb, int truecolor) {
    static Cell tmp[256 * 120];
    int cw = fb->w / 2, ch = fb->h / 2;
    fb_downscale(fb, tmp, cw, ch);
    for (int y = 0; y < ch; y++) {
        for (int x = 0; x < cw; x++) {
            const Cell *c = &tmp[y * cw + x];
            if (truecolor)
                fprintf(o, "\033[38;2;%u;%u;%um\033[48;2;%u;%u;%um\xE2\x96\x80",
                        (c->top >> 16) & 0xFF, (c->top >> 8) & 0xFF, c->top & 0xFF,
                        (c->bot >> 16) & 0xFF, (c->bot >> 8) & 0xFF, c->bot & 0xFF);
            else
                fprintf(o, "\033[38;5;%um\033[48;5;%um\xE2\x96\x80",
                        fb_to_ansi256(c->bot), fb_to_ansi256(c->top));
        }
        fputs("\033[0m\n", o);
    }
    fflush(o);
}

/* ------------------------ interactive ------------------------ */

static const char *mname_of(int m) {
    return m == GMODE_QUAD ? "quadrant"
         : m == GMODE_KITTY ? "kitty"
         : m == GMODE_SIXEL ? "sixel" : "half-block";
}

static const char *zname_of(int z) {
    return z ? (z == 1 ? "1:1" : z == 2 ? "2x" : z == 3 ? "3x" : "4x") : "fit";
}

/* colored [mode] chip for the status footer */
static const char *mode_chip(int m) {
    switch (m) {
        case GMODE_QUAD:  return "\033[38;2;235;150;235m[quadrant]\033[38;2;140;155;185m";
        case GMODE_KITTY: return "\033[38;2;120;225;245m[kitty]\033[38;2;140;155;185m";
        case GMODE_SIXEL: return "\033[38;2;255;205;110m[sixel]\033[38;2;140;155;185m";
        default:          return "\033[38;2;150;165;190m[half-block]\033[38;2;140;155;185m";
    }
}

/* status footer: bright key names against dim labels */
static void make_foot(char *b, size_t n, const Tui *t, int paused, int zoom) {
    const char *mname = mname_of(t->mode);
    const char *zname = zname_of(zoom);
    snprintf(b, n,
             "%s  %s %s%s  \033[38;2;190;205;235m│  "
             "\033[38;2;190;205;235m\u2191\u2193\u2190\u2192/WASD\033[38;2;120;140;170m move   "
             "\033[38;2;190;205;235mQ\033[38;2;120;140;170m=A   "
             "\033[38;2;190;205;235mE\033[38;2;120;140;170m=B   "
             "\033[38;2;190;205;235mEnter\033[38;2;120;140;170m:Start   "
             "\033[38;2;190;205;235mTab\033[38;2;120;140;170m:Select   "
             "\033[38;2;190;205;235mO\033[38;2;120;140;170m zoom(%d)   "
             "\033[38;2;190;205;235mM\033[38;2;120;140;170m mode   "
             "\033[38;2;190;205;235mP\033[38;2;120;140;170m pause   "
             "\033[38;2;190;205;235mESC\033[38;2;120;140;170m quit\033[38;2;140;155;185m",
             mode_chip(t->mode), mname, zname,
             paused ? " \033[38;2;255;120;120m[PAUSED]\033[38;2;140;155;185m" : "",
             zoom);
}

/* centered inverse-video pill over the playfield */
static int toast_draw(const Tui *t, const char *text) {
    int w = (int)strlen(text) + 4;
    int col = (t->cols - w) / 2 + 1;
    if (col < 1) col = 1;
    int row = (t->mode == GMODE_HALF || t->mode == GMODE_QUAD)
            ? (t->rows - 4) / 2 + 2 : t->rows / 2;
    if (row < 2) row = 2;
    char b[160];
    int n = snprintf(b, sizeof b,
                     "\033[%d;%dH\033[0m\033[48;2;52;84;180m\033[38;2;255;255;255m  %s",
                     row, col, text);
    int used = col + 2 + (int)strlen(text);
    while (used < col + w - 1 && n < (int)sizeof b - 6) b[n++] = ' ', used++;
    b[n++] = '\033'; b[n++] = '['; b[n++] = '0'; b[n++] = 'm';
    b[n] = '\0';
    fputs(b, stdout);
    return row;
}

static int interactive(const Engine *e, FBuf *fb, void *ctx, const char *sname,
                       const char *romname) {
    Tui tui;
    if (tui_open(&tui) != 0) {
        fprintf(stderr, "terminal setup failed\n");
        return 1;
    }
    snprintf(tui.title, sizeof tui.title, "TUIEmu %s \xC2\xB7 %s", sname, romname);

    Cell *grid = NULL;
    int gw = 0, gh = 0;
    QuadCell *qgrid = NULL;
    int qw = 0, qh = 0;
    int paused = 0, quit = 0, zoom = 0;
    uint64_t next = 0;
    char toast[64];
    toast[0] = '\0';
    uint64_t toast_since = 0;

    while (!quit) {
        uint32_t inp = tui_input(&tui, 1);
        uint64_t tm = now_us();
        if (inp & TUI_QUIT)
            quit = 1;
        if (inp & TUI_PAUSE) {
            paused = !paused;
            snprintf(toast, sizeof toast, "%s", paused ? "PAUSED" : "RUNNING");
            toast_since = tm;
        }
        if (inp & TUI_MODE) {
            /* half-block -> quadrant -> kitty -> sixel -> half-block ...
             * unsupported graphics modes are skipped; fresh terminal cells
             * on the next frame, whatever the mode */
            int m = tui.mode;
            do {
                m = (m + 1) % GMODE_COUNT;
            } while ((m == GMODE_KITTY && !tui.kitty) ||
                     (m == GMODE_SIXEL && !tui.sixel));
            tui.mode = m;
            tui.clear_screen = 1;
            snprintf(toast, sizeof toast, "%s", mname_of(tui.mode));
            toast_since = tm;
        }
        if (inp & TUI_ZOOM) {
            /* press-by-press: 4x -> 3x -> 2x -> 1x -> fit -> 4x ...
             * zoom_next is indexed by the current zoom code: 0(fit)->4,
             * 4->3, 3->2, 2->1, 1->0(fit). A zoom level is only offered if
             * it fits the terminal 1:1 (no cropping, no distortion);
             * otherwise wrap straight back to fit mode. The fit test uses
             * each mode's own cell grid (quadrants are 2x2 source pixels,
             * sixel rows are 6 source pixels tall, kitty is sized in
             * terminal pixels). Framed modes (half-block/quadrant) play
             * inside the window frame: cols-2 x rows-3. */
            static const int zoom_next[5] = { 4, 0, 1, 2, 3 };
            int cand = zoom_next[zoom];
            if (cand > 0) {
                long c = (long)e->w * cand;
                long r = (long)e->h * cand;
                if (tui.mode == GMODE_QUAD) { c = (c + 1) / 2; r = (r + 1) / 2; }
                else if (tui.mode == GMODE_SIXEL) { r = (r + 5) / 6; }
                if (tui.mode == GMODE_HALF || tui.mode == GMODE_QUAD) {
                    if (c > tui.cols - 2 || r > tui.rows - 3) cand = 0;
                } else if (c > tui.cols || r > tui.rows - 1) {
                    cand = 0;
                }
                if (cand > 0 && tui.mode == GMODE_KITTY) {
                    long aw = (long)tui.cols * tui.cellw;
                    long ah = (long)(tui.rows - 1) * tui.cellh;
                    if ((long)e->w * cand > aw || (long)e->h * cand > ah) cand = 0;
                }
            }
            zoom = cand;
            snprintf(toast, sizeof toast, "%s", zname_of(zoom));
            toast_since = tm;
        }
        /* bits 0-7 are the joypad state the core sees this frame:
         * directions are auto-repeated while held, buttons are one-shot */
        uint8_t joy = (uint8_t)(inp & 0xFF);

        if (!paused)
            e->one_frame(ctx);
        e->apply_joy(ctx, joy);
        if (getenv("TUEMU_DEBUG")) {
            static int dticks;
            if (++dticks % 4 == 0) {
                uint64_t sum = 0, nz = 0;
                for (int i = 0; i < fb->w * fb->h; i++) {
                    sum += (fb->px[i] >> 16) & 0xFF; sum += (fb->px[i] >> 8) & 0xFF; sum += fb->px[i] & 0xFF;
                    if (fb->px[i]) nz++;
                }
                uint16_t pc = 0;
                if (ctx && !strcmp(sname, "GB")) {
                    extern uint16_t gb_host_pc(const GbHost *);
                    pc = gb_host_pc((GbHost *)ctx);
                }
                fprintf(stderr, "[tui] pc=%04X fb_nz=%llu avgL=%llu zoom=%d joy=%02X\n",
                        pc, (unsigned long long)nz,
                        (unsigned long long)(nz ? sum / (3 * nz) : 0), zoom, joy);
            }
        }

        int minrows = (tui.mode == GMODE_KITTY || tui.mode == GMODE_SIXEL) ? 2 : 3;
        if (tui.rows > minrows) {
            int avail_h = (tui.mode == GMODE_HALF || tui.mode == GMODE_QUAD)
                        ? tui.rows - 3 : tui.rows - 1;
            int avail_w = (tui.mode == GMODE_HALF || tui.mode == GMODE_QUAD)
                        ? tui.cols - 2 : tui.cols;
            if (avail_h < 1) avail_h = 1;
            if (avail_w < 1) avail_w = 1;
            char foot[384];

            if (tui.mode == GMODE_KITTY) {
                /* the frame is uploaded at native resolution; the terminal
                 * scales it to the placement size in pixels */
                long aw = (long)avail_w * tui.cellw;
                long ah = (long)avail_h * tui.cellh;
                int pxw = zoom > 0 ? (int)((long)e->w * zoom) : (int)aw;
                int pxh = zoom > 0 ? (int)((long)e->h * zoom) : (int)ah;
                if (pxw < 1) pxw = 1;
                if (pxh < 1) pxh = 1;
                make_foot(foot, sizeof foot, &tui, paused, zoom);
                tui_blit_kitty(&tui, fb, pxw, pxh, foot);
            } else if (tui.mode == GMODE_SIXEL) {
                /* the raster is uploaded at native resolution; the terminal
                 * scales it to its own pixel grid */
                int pxw = zoom > 0 ? (int)((long)e->w * zoom) : fb->w;
                int pxh = zoom > 0 ? (int)((long)e->h * zoom) : fb->h;
                if (pxw < 1) pxw = 1;
                if (pxh < 1) pxh = 1;
                make_foot(foot, sizeof foot, &tui, paused, zoom);
                tui_blit_sixel(&tui, fb, pxw, pxh, foot);
            } else {
                int want_w, want_h;
                if (zoom > 0) {
                    /* integer zoom: replicate source pixels 1:1 across each
                     * mode's own grid (half-block 1x2 px, quadrants 2x2) */
                    want_w = (int)((long)e->w * zoom);
                    want_h = (int)((long)e->h * zoom);
                    if (tui.mode == GMODE_QUAD) {
                        want_w = (want_w + 1) / 2;
                        want_h = (want_h + 1) / 2;
                    }
                } else if (tui.mode == GMODE_QUAD) {
                    /* quadrant cells hold 2x2 source pixels; fit never goes
                     * below one source pixel per sub-quadrant (1-px features
                     * would land inside cells and smear), cap at the native
                     * grid (w/2 x h/2) and center the rest */
                    want_h = avail_h;
                    int maxh = fb->h / 2;
                    if (want_h > maxh) want_h = maxh;
                    int lvl = want_h * 2;
                    want_w = avail_w;
                    if (lvl < want_w) want_w = lvl;
                    int maxw = fb->w / 2;
                    if (want_w > maxw) want_w = maxw;
                } else {
                    /* half-block cells are built from 2x2 source pixels;
                     * sampling finer than that makes 1-px features (black
                     * borders) land inside cells and pepper the render with
                     * black holes. Fit never goes below 2 source px per
                     * cell - cap at the native half-block grid (w/2 x h/2)
                     * and center the rest. */
                    want_h = avail_h;
                    int maxh = fb->h / 2;
                    if (want_h > maxh) want_h = maxh;
                    int lvl = want_h * 2;
                    want_w = avail_w;
                    if (lvl < want_w) want_w = lvl;
                    int maxw = fb->w / 2;
                    if (want_w > maxw) want_w = maxw;
                }
                if (want_w > 800) want_w = 800;
                if (want_h > 400) want_h = 400;
                if (tui.mode == GMODE_QUAD) {
                    if (want_w != qw || want_h != qh) {
                        free(qgrid);
                        qgrid = malloc((size_t)want_w * want_h * sizeof(QuadCell));
                        qw = want_w;
                        qh = want_h;
                    }
                    if (qgrid) {
                        fb_quadrant(fb, qgrid, qw, qh);
                        make_foot(foot, sizeof foot, &tui, paused, zoom);
                        tui_blit_quadrant(&tui, qgrid, qw, qh, foot);
                    }
                } else if (want_w != gw || want_h != gh) {
                    free(grid);
                    grid = malloc((size_t)want_w * want_h * sizeof(Cell));
                    gw = want_w;
                    gh = want_h;
                }
                if (tui.mode != GMODE_QUAD && grid) {
                    fb_downscale(fb, grid, gw, gh);
                    make_foot(foot, sizeof foot, &tui, paused, zoom);
                    tui_blit(&tui, grid, gw, gh, foot);
                }
            }

            if (toast[0] && tui.rows > minrows) {
                if (tm - toast_since < 700000) {
                    toast_draw(&tui, toast);
                    fflush(stdout);
                } else {
                    toast[0] = '\0';
                    /* repaint whatever the pill covered */
                    if (tui.mode == GMODE_KITTY || tui.mode == GMODE_SIXEL)
                        tui.clear_screen = 1;
                    else
                        tui.needs_full_redraw = 1;
                }
            }
        }

        uint64_t now = now_us();
        if (next == 0) next = now;
        next += 16667;
        if (now > next) {
            if (now - next > 50000) next = now;   /* resync after stalls */
        } else {
            usleep((useconds_t)(next - now));
        }
    }
    free(grid);
    free(qgrid);
    tui_close(&tui);
    return 0;
}

/* ------------------------ launcher UI ------------------------ */

typedef struct {
    Sys sys;
    char path[512];
    char name[96];
    long size;
} RomSel;

static int cmp_roms(const void *a, const void *b) {
    return strcasecmp(((const RomSel *)a)->name, ((const RomSel *)b)->name);
}

static void launcher_render(const Tui *t, int n, const RomSel *roms,
                            int core, int cur, int top, int vis) {
    char tmp[1024];

    fputs("\033[H\033[0m", stdout);

    /* title bar */
    fputs("\033[48;2;24;20;40m\033[38;2;255;214;130m\033[K"
          "  TUIEmu - NES + Game Boy terminal emulator\033[0m\n", stdout);
    fputs("\033[38;2;150;165;205m  hold keys to auto-repeat like a real pad    "
          "(arrows: core)\033[0m\n", stdout);

    /* core pills */
    static const char *cores[3] = { "AUTO", "NES", "GB" };
    fputs("  core: ", stdout);
    for (int i = 0; i < 3; i++) {
        if (i == core)
            snprintf(tmp, sizeof tmp,
                     "\033[48;2;70;110;230m\033[38;2;16;18;34m %s \033[0m", cores[i]);
        else
            snprintf(tmp, sizeof tmp, "\033[38;2;150;170;210m %s \033[0m", cores[i]);
        fputs(tmp, stdout);
        fputs("  ", stdout);
    }
    fputs("\033[38;2;120;135;170m(arrows change core)\033[0m\n", stdout);

    /* list */
    fputs("\033[38;2;120;200;255m\033[1m  ROMs\033[0m\n", stdout);
    if (n == 0) {
        fputs("\033[38;2;130;120;110m  no .nes/.gb/.gbc in roms/ (or $TUEMU_ROMS)\n"
              "  run 'tuemu <rom>' to play a file directly\033[0m\n", stdout);
    } else {
        for (int i = top; i < n && i < top + vis; i++) {
            const char *tag = roms[i].sys == SYS_NES ? "NES" : "GB";
            if (i == cur)
                snprintf(tmp, sizeof tmp,
                         "\033[48;2;52;84;180m\033[38;2;255;255;255m \033[K> %-24s "
                         "(%s, %ldK)\033[0m\n",
                         roms[i].name, tag, roms[i].size / 1024);
            else
                snprintf(tmp, sizeof tmp,
                         "\033[38;2;190;200;230m   %-24s\033[38;2;110;130;170m (%s)\033[0m\n",
                         roms[i].name, tag);
            fputs(tmp, stdout);
        }
    }

    /* footer */
    snprintf(tmp, sizeof tmp, "%d;1H\033[38;2;140;155;185m\033[48;2;16;16;28m %d rom  "
             "up/down select   enter play   q quit  \033[K", t->rows, n);
    fputs(tmp, stdout);
    fflush(stdout);
}

/* menu until pick or quit. returns 0 with *out filled on pick, 1 on quit. */
static int launcher(RomSel *out) {
    Tui t;
    if (tui_open(&t) != 0) {
        fprintf(stderr, "terminal setup failed\n");
        return 1;
    }

    RomSel roms[128];
    int n = 0;
    const char *dir = getenv("TUEMU_ROMS");
    if (!dir || !*dir) dir = "roms";
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *de;
        while (n < (int)(sizeof roms / sizeof *roms) && (de = readdir(d))) {
            const char *e = strrchr(de->d_name, '.');
            if (!e) continue;
            if (strcasecmp(e, ".nes") && strcasecmp(e, ".gb") &&
                strcasecmp(e, ".gbc"))
                continue;
            RomSel *r = &roms[n++];
            snprintf(r->path, sizeof r->path, "%s/%s", dir, de->d_name);
            snprintf(r->name, sizeof r->name, "%s", de->d_name);
            long len = 0;
            unsigned char *buf = load_file(r->path, &len);
            int det = buf ? detect_system(buf, len, r->path) : -1;
            free(buf);
            r->sys = det >= 0 ? (Sys)det
                              : (strcasecmp(e, ".nes") ? SYS_GB : SYS_NES);
            r->size = len;
        }
        closedir(d);
    }
    qsort(roms, (size_t)n, sizeof *roms, cmp_roms);

    int core = 0, cur = 0;
    uint8_t had = 0;
    for (;;) {
        uint32_t inp = tui_input(&t, 15);
        uint8_t b = (uint8_t)(inp & 0xFF);
        uint8_t press = b & ~had;   /* rising edges of the repeat stream */
        had = b;

        if (inp & TUI_QUIT) break;
        if (!n) continue;
        if (press & 0x02) cur = (cur + 1) % n;
        if (press & 0x01) cur = (cur + n - 1) % n;
        if (press & 0x08) core = (core + 1) % 3;
        if (press & 0x04) core = (core + 2) % 3;
        if (inp & JB_START) {
            *out = roms[cur];
            if (core > 0) out->sys = core == 1 ? SYS_NES : SYS_GB;
            tui_close(&t);
            return 0;
        }
        if (inp & JB_SELECT) cur = (cur + 1) % n;

        int vis = t.rows - 6;
        if (vis < 1) vis = 1;
        int top = cur < vis ? 0 : cur - vis + 1;
        launcher_render(&t, n, roms, core, cur, top, vis);
        usleep(15000);
    }
    tui_close(&t);
    return 1;
}/* ------------------------ main ------------------------ */

static int run_sys(Sys sys, const unsigned char *rom, long len,
                   int headless, int frames_max, const char *out_path,
                   const char *romname) {
    FBuf fb;
    Engine e;   memset(&e, 0, sizeof e);
    void *ctx = NULL;
    const char *tool = sys == SYS_NES ? "NES" : "GB";
    int r = 0;

    if (sys == SYS_NES) {
        nes_t *nes = nes_init();
        if (!nes) return 1;
        if (nes_load_rom(nes, rom) != 0) { free(nes); return 1; }
        nes_cpu_reset(nes);
        fb.w = 256; fb.h = 240;
        nes_host_bind_fb(nes, &fb);
        e.w = 256; e.h = 240;
        e.one_frame = nes_one_frame;
        e.apply_joy = nes_apply_joy;
        ctx = nes;
    } else {
        GbHost *ghost = NULL;
        fb.w = 160; fb.h = 144;
        if (gb_host_init(&ghost, rom, (uint32_t)len, &fb) != 0) {
            return 1;
        }
        e.w = 160; e.h = 144;
        e.one_frame = gb_one_frame;
        e.apply_joy = gb_apply_joy;
        ctx = ghost;
    }

    if (headless) {
        FILE *f = out_path ? fopen(out_path, "w") : NULL;
        if (out_path && !f) {
            fprintf(stderr, "cannot open %s\n", out_path);
            r = 1;
            goto out;
        }
        for (int n = 0; frames_max < 0 || n < frames_max; n++) {
            e.one_frame(ctx);
            if (f) dump_ansi(f, &fb, 1);
            if (getenv("TUEMU_DEBUG")) {
                uint64_t sum = 0, nz = 0;
                const char *pc = "";
                char pcbuf[300];
                if (sys == SYS_GB) {
                    char io[160];
                    void gb_host_io_hex(const GbHost *, char *);
                    gb_host_io_hex((const GbHost *)ctx, io);
                    snprintf(pcbuf, sizeof pcbuf, " pc=%04X lcd=%u io=%s",
                             gb_host_pc((const GbHost *)ctx),
                             (unsigned)gb_host_px_show((const GbHost *)ctx), io);
                    pc = pcbuf;
                    const char *gb_host_serial(const GbHost *);
                    const char *s = gb_host_serial((const GbHost *)ctx);
                    if (s[0]) fprintf(stderr, "serial[%u]: %s\n",
                                      (unsigned)strlen(s), s);
                }
                for (int i = 0; i < fb.w * fb.h; i++) {
                    sum += (fb.px[i] >> 16) & 0xFF;
                    sum += (fb.px[i] >> 8) & 0xFF;
                    sum += fb.px[i] & 0xFF;
                    if (fb.px[i]) nz++;
                }
                fprintf(stderr, "f%5d%s  nbz=%7llu/%d avgL=%3llu\n",
                        n, pc, (unsigned long long)nz, fb.w * fb.h,
                        (unsigned long long)(nz ? sum / (3 * nz) : 0));
            }
        }
        if (f) fclose(f);
    } else {
        r = interactive(&e, &fb, ctx, tool, romname);
    }
out:
    if (sys == SYS_NES) {
        nes_t *nes = (nes_t *)ctx;
        nes_deinit(nes);
    } else {
        GbHost *ghost = (GbHost *)ctx;
        gb_host_free(ghost);
    }
    return r;
}

int main(int argc, char **argv) {
    Sys sys = SYS_NES;
    const char *rom_path = NULL;
    int sys_forced = 0, headless = 0, frames_max = -1;
    const char *out_path = NULL;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "nes")) { sys = SYS_NES; sys_forced = 1; }
        else if (!strcmp(argv[i], "gb")) { sys = SYS_GB; sys_forced = 1; }
        else if (!strcmp(argv[i], "--headless")) headless = 1;
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames_max = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--out") && i + 1 < argc) out_path = argv[++i];
        else if (argv[i][0] != '-') rom_path = argv[i];
    }

    if (!rom_path) {
        if (headless) {
            fprintf(stderr,
                    "usage: %s [nes|gb] <rom-file> [--headless] [--frames N] [--out capture.ansi]\n"
                    "  --headless : run without a terminal UI (automation/tests)\n"
                    "  --frames N : emulate N frames, then exit\n"
                    "  --out FILE : write an ANSI capture of every frame to FILE\n",
                    argv[0]);
            return 2;
        }
        /* no ROM on the command line: open the launcher menu */
        RomSel sel;
        if (launcher(&sel) != 0)
            return 0;              /* user quit the menu */
        rom_path = sel.path;
        sys = sel.sys;
        sys_forced = 1;
    }

    long len = 0;
    unsigned char *rom = load_file(rom_path, &len);
    if (!rom) { fprintf(stderr, "cannot read %s\n", rom_path); return 1; }

    if (!sys_forced) {
        int d = detect_system(rom, len, rom_path);
        if (d >= 0) sys = (Sys)d;
    }

    const char *base = strrchr(rom_path, '/');
    base = base ? base + 1 : rom_path;

    int r = run_sys(sys, rom, len, headless, frames_max, out_path, base);
    free(rom);
    return r;
}
