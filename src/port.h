#ifndef TUIEMU_PORT_H
#define TUIEMU_PORT_H

#include "fb.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- NES (PeakRacing/nes core) ---- */
typedef struct nes nes_t;
void nes_host_frame(nes_t *nes);
void nes_host_bind_fb(nes_t *nes, FBuf *fb);

/* ---- GB (Peanut-GB core; header compiled in src/port_gb.c only) ---- */
typedef struct GbHost GbHost;

/* GB joypad bits, host wire format (matches peanut's JOYPAD_* layout) */
#define GBJ_A      0x01
#define GBJ_B      0x02
#define GBJ_SELECT 0x04
#define GBJ_START  0x08
#define GBJ_RIGHT  0x10
#define GBJ_LEFT   0x20
#define GBJ_UP     0x40
#define GBJ_DOWN   0x80

int  gb_host_init(GbHost **out, const uint8_t *rom, uint32_t len, FBuf *fb);
void gb_host_frame(GbHost *h);
void gb_host_joy(GbHost *h, uint32_t joy_bits);
void gb_host_free(GbHost *h);
uint16_t gb_host_pc(const GbHost *h);
void gb_host_io_hex(const GbHost *h, char *out);
uint64_t gb_host_px_show(const GbHost *h);
const char *gb_host_serial(const GbHost *h);

#ifdef __cplusplus
}
#endif

#endif