/* TUIEmu host interface for the vendored Peanut-GB (peanut_gb.h).
 * This translation unit is the ONLY place peanut_gb.h is compiled.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ENABLE_SOUND 0
#include "peanut_gb.h"
#include "fb.h"
#include "port.h"

struct GbHost {
    struct gb_s gb;
    uint8_t *rom;
    uint32_t rom_size;
    uint8_t *cart_ram;
    char serial[2048];
    uint32_t serial_len;
};

static FBuf *gb_fb;

static uint8_t gb_rom_read(struct gb_s *gb, uint_fast32_t addr) {
    GbHost *h = (GbHost *)gb->direct.priv;
    return h->rom[addr];
}

static uint8_t gb_cart_ram_read(struct gb_s *gb, uint_fast32_t addr) {
    GbHost *h = (GbHost *)gb->direct.priv;
    return h->cart_ram[addr];
}

static void gb_cart_ram_write(struct gb_s *gb, uint_fast32_t addr, uint8_t val) {
    GbHost *h = (GbHost *)gb->direct.priv;
    h->cart_ram[addr] = val;
}

static uint64_t gb_px_nonzero;

static void gb_error(struct gb_s *gb, enum gb_error_e err, uint16_t val) {
    (void)gb; (void)err; (void)val;
}

static void gb_serial_tx(struct gb_s *gb, const uint8_t tx) {
    GbHost *h = (GbHost *)gb->direct.priv;
    if (h->serial_len < sizeof(h->serial) - 1)
        h->serial[h->serial_len++] = tx >= 32 ? (char)tx : ' ';
}

static void lcd_draw_line(struct gb_s *gb, const uint8_t pixels[LCD_WIDTH],
                          const uint_fast8_t line) {
    (void)gb;
    for (unsigned x = 0; x < LCD_WIDTH; x++) {
        uint8_t pi = pixels[x] & 3;
        if (pi) gb_px_nonzero++;
        gb_fb->px[line * LCD_WIDTH + x] = fb_pal_gb(pi);
    }
}



int gb_host_init(GbHost **out, const uint8_t *rom, uint32_t len, FBuf *fb) {
    GbHost *h = calloc(1, sizeof *h);
    if (!h) return -1;
    h->rom = (uint8_t *)rom;
    h->rom_size = len;
    gb_fb = fb;

    enum gb_init_error_e err = gb_init(&h->gb, &gb_rom_read, &gb_cart_ram_read,
                                       &gb_cart_ram_write, &gb_error, h);
    if (err != GB_INIT_NO_ERROR) {
        free(h);
        return -1;
    }

    size_t save = 0;
    gb_get_save_size_s(&h->gb, &save);
    h->cart_ram = save ? malloc(save) : NULL;
    if (h->cart_ram) memset(h->cart_ram, 0xFF, save);

    gb_init_lcd(&h->gb, &lcd_draw_line);
    gb_init_serial(&h->gb, &gb_serial_tx, NULL);
    h->gb.direct.joypad = 0xFF;   /* all buttons released (active low) */
    if (getenv("TUEMU_GBPOKE")) {
        /* diagnostic: force LCD on + tilemap to palette so any tile shows */
        h->gb.hram_io[0x40] = 0x91; /* LCDC: on, bg tile 0x0000, bg 0x1800 */
        h->gb.hram_io[0x41] = 0x00;
        h->gb.hram_io[0x47] = 0xE4; /* BGP: 0,1,2,3 ascending shades */
        memset(h->gb.vram, 0x00, sizeof h->gb.vram);
        memset(h->gb.vram + 0x1800, 0x00, 0x400);
        for (int i = 0; i < 0x100; i++) h->gb.vram[i] = 0xFF; /* solid tile */
    }
    *out = h;
    return 0;
}

void gb_host_frame(GbHost *h) {
    gb_run_frame(&h->gb);
}

void gb_host_joy(GbHost *h, uint32_t joy_bits) {
    h->gb.direct.joypad = ~joy_bits & 0xFF;
}

void gb_host_free(GbHost *h) {
    free(h->cart_ram);
    free(h);
}
uint16_t gb_host_pc(const GbHost *h) {
    return h->gb.cpu_reg.pc.reg;
}

void gb_host_io_hex(const GbHost *h, char *out) {
    static const char *hex = "0123456789ABCDEF";
    char *p = out;
    for (int i = 0x40; i <= 0x4F; i++) {
        uint8_t v = h->gb.hram_io[i];
        *p++ = hex[v >> 4]; *p++ = hex[v & 15]; *p++ = ' ';
    }
    for (int i = 0x80; i <= 0x99; i++) {
        uint8_t v = h->gb.hram_io[i];
        *p++ = hex[v >> 4]; *p++ = hex[v & 15]; *p++ = ' ';
    }
    *p = 0;
}

uint64_t gb_host_px_show(const GbHost *h) {
    (void)h;
    return gb_px_nonzero;
}

const char *gb_host_serial(const GbHost *h) {
    return h->serial;
}
