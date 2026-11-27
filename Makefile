# Fractals on the Atari Jaguar's GPU and DSP.
#
# Needs the jrisc-elf and m68k-jaguar-elf toolchains on the PATH, or
# TOOLS set to the directory that holds them (with a trailing slash).
# Builds mandel.bin, a cartridge image that runs from $802000 (the
# cartridge header is not included), and mandel.elf.

TOOLS ?=
CC = $(TOOLS)m68k-jaguar-elf-gcc
RISCCC = $(TOOLS)jrisc-elf-gcc
OBJCOPY = $(TOOLS)m68k-jaguar-elf-objcopy

CFLAGS = -m68000 -O2 -Wall
# The renderer, linked with its overlays into a 68000 object.  The DSP
# leaves 3.5 KB of its 8 KB of local RAM free, as if for sound code.
GPUFLAGS = -O2 -Wall -mjaguar-object
DSPFLAGS = -mdsp -O2 -Wall -mjaguar-object -Wl,--reserved-space=3584
# Code in the cartridge, data in RAM.
LDFLAGS = -Wl,--defsym,__jag_text_start=0x802000 \
	-Wl,--defsym,__jag_data_start=0x4000

all: mandel.bin

mandel.bin: mandel.elf
	$(OBJCOPY) -O binary $< $@

mandel.elf: main.o fractal-gpu.o fractal-dsp.o
	$(CC) $(LDFLAGS) -o $@ $^

main.o: main.c job.h julia_path.h
	$(CC) $(CFLAGS) -c -o $@ $<

fractal-gpu.o: fractal.c job.h
	$(RISCCC) $(GPUFLAGS) -o $@ $<

fractal-dsp.o: fractal.c job.h
	$(RISCCC) $(DSPFLAGS) -o $@ $<

clean:
	rm -f *.o mandel.elf mandel.bin

.PHONY: all clean
