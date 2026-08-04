/*
 * TUIEmu host configuration for the vendored PeakRacing/nes core.
 * Interface written from scratch; core sources untouched (see vendor/PATCHES).
 * SPDX: Apache-2.0, interface code (c) TUIEmu.
 */
#pragma once

#define NES_ENABLE_SOUND        (0)       /* TUI target: audio is stubbed out */
#define NES_USE_SRAM            (0)
#define NES_USE_FS              (0)       /* ROMs are loaded from memory */

#define NES_FRAME_SKIP          (0)
#define NES_COLOR_DEPTH         (32)      /* ARGB8888 into our framebuffer */
#define NES_COLOR_SWAP          (0)
#define NES_RAM_LACK            (0)

/* The TUI host leaves banked-mapper support on; it is cheap on a desktop. */
#define NES_ENABLE_HEAVY_MAPPERS (1)
#define NES_ENABLE_PLANE1_MAPPERS (1)
#define NES_ENABLE_PLANE2_MAPPERS (1)

#define NES_LOG_LEVEL NES_LOG_LEVEL_NONE
#define nes_log_printf(format, ...) do { } while (0)