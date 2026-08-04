CC      := gcc
CFLAGS  := -O2 -std=gnu11 -Wall -Wextra -Isrc -Ivendor/nes/inc -Ivendor/gb
LDLIBS  := -lm
BIN     := tuemu

NES_SRC := $(wildcard vendor/nes/src/nes.c vendor/nes/src/nes_cpu.c vendor/nes/src/nes_ppu.c \
           vendor/nes/src/nes_mapper.c vendor/nes/src/nes_rom.c vendor/nes/src/nes_mapper/*.c)

SRCS := src/main.c src/fb.c src/tui.c src/port_nes.c src/port_gb.c $(NES_SRC)

.PHONY: all clean

all: $(BIN)

$(BIN): $(SRCS)
	$(CC) $(CFLAGS) $(SRCS) $(LDLIBS) -o $(BIN)

clean:
	rm -f $(BIN)