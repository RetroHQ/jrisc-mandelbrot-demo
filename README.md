# Jaguar fractals on the GPU and DSP

A zoom into the Mandelbrot set and the Burning Ship, with a Julia set
inset, drawn by the Atari Jaguar's GPU and DSP at the same time: the GPU
draws the odd frames and the DSP the even ones, and the 68000 shows them
in turn, evenly spaced. The processor that drew each frame is named at
the bottom left.

Both processors run the same C program, `fractal.c`, compiled once for
each. Its three line renderers (Mandelbrot, Burning Ship, Julia) do not
all fit in local RAM, so each is in an overlay, and the linker's overlay
manager loads them as they are called.

## Building

Needs the `jrisc-elf` (GPU/DSP) and `m68k-jaguar-elf` (68000) GCC
toolchains, built from the `jrisc` branches of
[jrisc-gcc](https://github.com/RetroHQ/jrisc-gcc/tree/jrisc) and
[jrisc-binutils-gdb](https://github.com/RetroHQ/jrisc-binutils-gdb/tree/jrisc),
on the `PATH`, or `TOOLS` set to their `bin/` directory:

    make
    make TOOLS=$HOME/jrisc-toolchain/bin/

This builds `mandel.bin`, a cartridge image that runs from `$802000`,
without the cartridge header, and `mandel.elf`.

## Files

| File | |
|---|---|
| `main.c` | 68000: video, object list, vertical blank interrupt, and handing out frames |
| `fractal.c` | GPU and DSP: the renderers |
| `job.h` | `struct mandel_job`, a frame request, shared by both sides |
| `julia_path.h` | the Julia constants the inset cycles through |

## How it works

- `main.c` uses no library. The toolchain's startup code copies the
  data and clears the bss; `jag_gpu_start()` and `jag_dsp_start()` from
  `<jaguar.h>` load and start the two programs, which `jrisc-elf-gcc
  -mjaguar-object` links into 68000 objects. The display is 320x240
  16-bit CRY, PAL or NTSC as the console is.
- Each processor has its own request block (`m68k_job[2]`) and reports
  the last frame it finished in `gpu_done` or `dsp_done`.
- Four frame buffers: one on screen, one for each processor to draw
  into, and one finished frame waiting its turn. The 68000 times the
  processors' frames and shows one every half of that time.
- Arithmetic is 4.12 fixed point in 16 bits, so that each product is
  one `IMULT`.
- The DSP writes main RAM with 16-bit stores, as its 32-bit stores
  there are unreliable.

## Licence

Public domain: see `LICENSE` (the Unlicense).
