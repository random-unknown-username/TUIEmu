<p align="center">
  <strong>TUIEmu</strong><br>
  <em>NES + Game Boy, running in ur terminal</em>
</p>

<!-- TODO: add demo gif -->

<p align="center">
  <a href="#why">Why</a> ·
  <a href="#build">Build</a> ·
  <a href="#usage">Usage</a> ·
  <a href="#controls">Controls</a> ·
  <a href="#how-it-works">How it works</a> ·
  <a href="#modes">Modes</a>
</p>

---

ngl i always wanted to play roborun on my way to class but i only ever had a terminal open. so instead of buying anything, i built this: a NES + Game Boy emulator that renders straight to ur terminal. no GPU, no windows, just escape codes and block glyphs.

it auto-detects the console from the rom file (or u can force it with `nes`/`gb`), and the whole UI stays in the terminal - framed playfield, a cartridge launcher, status footer with ur current mode, and toast popups when u switch stuff around.

fit is aspect-correct for both consoles and uses the terminal's available
resolution instead of hard-capping the text renderer to a tiny thumbnail.
Pixel art is sampled with crisp nearest-neighbour bands when the terminal is
large enough to upscale it.

## Build

```bash
make
```

that's it. needs gcc and (for the gb core) -lm. builds the `tuemu` binary.

## Usage

```bash
./tuemu nes roms/roborun.nes
./tuemu gb roms/tetris_homebrew.gb        # force gb
./tuemu --headless --frames 60 --out cap.ansi roms/roborun.nes   # render to a file
```

run with no rom and u get the rom picker instead.

## Controls

| key | pad |
|-----|-----|
| Q / E | A / B |
| arrows / WASD / HJKL | directions |
| Enter | Start |
| Tab | Select |
| O | zoom |
| M | switch render mode |
| P | pause |
| ESC | quit |

a held direction stays latched while ur finger is down - the pad gets read every frame, no stutter, no dead gaps. tapping a button is exactly one press.

## How it works

the cores are vendored (PeakRacing/nes and deltabeard/peanut-gb). all the fun is the glue: a port layer that boots the console, hands it a framebuffer, feeds it joypad bits every frame, and reads pixels back out.

then the render engine turns those pixels into escape codes. history of the project is basically a ladder of terminal graphics tricks:

1. half-blocks (▀)
2. quadrants - 2x2 truecolor per cell with block glyphs
3. kitty graphics - real pixels uploaded per frame
4. sixel - the 80s-era DEC raster format

on startup it pings the terminal (kitty q=1/q=2 + DA1) and auto-skips whatever ur terminal can't do. zoom and fit never crop or distort, whatever mode ur in.

## Modes

- `half-block` - the baseline, one source column and two source rows per cell
- `quadrant` - 2x2 truecolor sub-quadrants for sharper adjacent colours
- `kitty` - literal pixels, centered and aspect-correct, only if ur terminal speaks kitty
- `sixel` - DEC raster, centered and aspect-correct

cycle with M. unsupported ones just get skipped.

---

cores are MIT, roms are not included. go get ur own legally.
