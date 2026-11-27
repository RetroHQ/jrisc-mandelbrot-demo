/* The renderer, for the GPU and, compiled with -mdsp, the DSP: both run
   all the time, and each draws the frames the 68000 addresses to it.
   The main loop is resident; each fractal's line renderer is in an
   overlay of its own, all three in one overlay region, so the overlay
   manager swaps them as the 68000 asks for them: every frame draws the
   main view (overlay 1 or 3) and then the Julia set inset (overlay 2).

   The DSP has no PACK, UNPACK or STOREP: it does their work in C, and
   writes the frame buffer with 16-bit stores (STOREW), as its 32-bit
   stores to main RAM are unreliable.

   Arithmetic is 4.12 fixed point in 16 bits, so that each product is one
   IMULT.  Pixels are CRY: the colour (cyan and red, 4 bits each) in the
   high byte, the intensity in the low byte.  */

#include "job.h"

typedef unsigned long u32;
typedef long s32;
typedef short s16;

extern volatile struct mandel_job m68k_job[2];
#define job m68k_job[MY_CORE]

#ifdef __JRISC_DSP__
#define MY_CORE		CORE_DSP
#else
#define MY_CORE		CORE_GPU
#endif

/* The last frame drawn (gpu_done or dsp_done to the 68000).  */
volatile u32 done;

/* Set done.  The DSP writes it as two halves: GCC keeps a 32-bit store
   to a volatile variable a single store, guarded but not certain to
   escape the DSP's main RAM store bug, which writes the high half in
   both, here 0, and the 68000 would wait for ever.  */
static inline void
set_done (u32 v)
{
#ifdef __JRISC_DSP__
  volatile unsigned short *half = (volatile unsigned short *) &done;
  half[0] = v >> 16;
  half[1] = v;
#else
  done = v;
#endif
}

#define FRAC		12
#define ESCAPE		(4L << FRAC)

/* 8.24 to 4.12.  */
#define TO_412(v)	((v) >> 12)

/* The iteration's values are 16-bit (s16), so that each product is one
   IMULT: kept in s32 variables, they can reach a multiply through a loop
   PHI that hides that they fit in 16 bits, and GCC multiplies all 32.  */
static inline s32
fmul (s16 a, s16 b)
{
  return ((s32) a * b) >> FRAC;
}

/* Whether x2 + y2, both squares and so not negative, is past the escape
   radius: unsigned, as signed compares cost more on the RISCs.  */
#define ESCAPED(x2, y2)	((u32) ((x2) + (y2)) > (u32) ESCAPE)

/* A line is drawn into local RAM, where stores are fast, and then copied
   to the frame buffer: by the GPU a phrase (four pixels) at a time with
   STOREP, by the DSP a pixel at a time.  On the GPU, the two buffers take
   enough local RAM that the code no longer fits, so the line renderers
   below go in overlays; the DSP has more local RAM, but the DSP program
   is linked to leave half of it to sound code (see the makefile).

   The buffers, and the renderers' pointers to them, are __local: on the
   DSP, GCC then knows the stores through them are to local RAM, and
   needs no guard against its main RAM store bug (-mfix-dsp-stores).  */
static __local u32 linebuf[2][SCREEN_W / 2] __attribute__ ((aligned (8)));

static __attribute__ ((resident)) void
flush (u32 *dst, const __local u32 *src, int phrases)
{
#ifdef __JRISC_GPU__
  for (int i = 0; i < phrases; i++, src += 2)
    __builtin_jrisc_storep (dst + 2 * i,
			    (unsigned long long) src[0] << 32 | src[1]);
#else
  unsigned short *d = (unsigned short *) dst;
  for (int i = 0; i < 2 * phrases; i++, d += 2)
    {
      u32 v = src[i];
      d[0] = v >> 16;
      d[1] = v;
    }
#endif
}

/* A CRY pixel's fields spread apart, with room between them for the
   carries of a sum, and back: the GPU's UNPACK and PACK.  */
#ifdef __JRISC_GPU__
#define UNPACK(p)	__builtin_jrisc_unpack (p)
#define PACK(p)		__builtin_jrisc_pack (p)
#else
#define UNPACK(p)	((((p) & 0xf000) << 10) | (((p) & 0x0f00) << 5) \
			 | ((p) & 0xff))
#define PACK(p)		((((p) >> 10) & 0xf000) | (((p) >> 5) & 0x0f00) \
			 | ((p) & 0xff))
#endif

/* Colours (C and R) to cycle through, in local RAM, built at start.  */
static __local u32 hues[16];

static __attribute__ ((resident)) void
make_hues (void)
{
  /* Around the edge of the CRY colour square.  */
  static const unsigned char ring[16] = {
    0x0f, 0x2f, 0x4f, 0x8f, 0xcf, 0xff, 0xfc, 0xf8,
    0xf4, 0xf0, 0xc0, 0x80, 0x40, 0x00, 0x04, 0x08
  };
  for (int i = 0; i < 16; i++)
    hues[i] = (u32) ring[i] << 8;
}

/* The CRY pixel for IT iterations: black inside the set.  Inlined into
   each renderer, so that a renderer's overlay needs no other.  */
static inline __attribute__ ((always_inline)) u32
colour (u32 it, u32 maxit, u32 cycle)
{
  if (it >= maxit)
    return 0;
  return hues[(it + cycle) & 15] | (0x60 + ((it & 15) << 3) + (it & 0x10 ? 0x1f : 0));
}

/* --- Overlay 1: the Mandelbrot set ------------------------------------ */

/* Whether c = X0 + Y0i is in the main cardioid or the period-2 bulb,
   and so in the set: most of the points that take all the iterations.
   (q (q + x - 1/4) <= y^2 / 4, where q = (x - 1/4)^2 + y^2, for the
   cardioid, which has q <= 1; (x + 1)^2 + y^2 <= 1/16 for the bulb.)  */
static inline __attribute__ ((always_inline)) int
in_bulbs (s32 x0, s32 y0)
{
  s32 y2 = fmul (y0, y0);
  s32 xq = x0 - (1 << FRAC) / 4;
  s32 q = fmul (xq, xq) + y2;
  if (q <= 1 << FRAC && fmul (q, q + xq) <= y2 >> 2)
    return 1;
  s32 xb = x0 + (1 << FRAC);
  return fmul (xb, xb) + y2 <= (1 << FRAC) / 16;
}

/* The CRY pixel at c = X0 + Y0i (4.12).  */
static inline __attribute__ ((always_inline)) u32
mandel_pixel (s32 x0, s32 y0, u32 maxit, u32 cycle)
{
  s16 x = 0, y = 0;
  u32 it = 0;
  if (in_bulbs (x0, y0))
    it = maxit;
  for (; it < maxit; it++)
    {
      s32 x2 = fmul (x, x), y2 = fmul (y, y);
      if (ESCAPED (x2, y2))
	break;
      y = 2 * fmul (x, y) + y0;
      x = x2 - y2 + x0;
    }
  return colour (it, maxit, cycle);
}

/* The line at CY, from CX (8.24), two pixels a long word.  The pair is
   built in a register, not an array: GCC would store an array's elements
   through a pointer it no longer knows is to the stack, which the DSP
   guards.  */
__attribute__ ((overlay (1))) void
mandel_line (__local u32 *dst, s32 cx, s32 cy, s32 step, u32 maxit, u32 cycle)
{
  s32 y0 = TO_412 (cy);
  for (int i = 0; i < SCREEN_W / 2; i++)
    {
      u32 pair = 0;
      for (int k = 0; k < 2; k++, cx += step)
	pair = pair << 16 | mandel_pixel (TO_412 (cx), y0, maxit, cycle);
      *dst++ = pair;
    }
}

/* --- Overlay 3: the Burning Ship ------------------------------------- */

static inline __attribute__ ((always_inline)) u32
ship_pixel (s32 x0, s32 y0, u32 maxit, u32 cycle)
{
  s16 x = 0, y = 0;
  u32 it;
  for (it = 0; it < maxit; it++)
    {
      s32 x2 = fmul (x, x), y2 = fmul (y, y);
      if (ESCAPED (x2, y2))
	break;
      s16 ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
      y = 2 * fmul (ax, ay) + y0;
      x = x2 - y2 + x0;
    }
  return colour (it, maxit, cycle);
}

__attribute__ ((overlay (3))) void
ship_line (__local u32 *dst, s32 cx, s32 cy, s32 step, u32 maxit, u32 cycle)
{
  s32 y0 = TO_412 (cy);
  for (int i = 0; i < SCREEN_W / 2; i++)
    {
      u32 pair = 0;
      for (int k = 0; k < 2; k++, cx += step)
	pair = pair << 16 | ship_pixel (TO_412 (cx), y0, maxit, cycle);
      *dst++ = pair;
    }
}

/* --- Overlay 2: the Julia set inset, 2x2 supersampled ------------------ */

static inline u32
julia (s16 x, s16 y, s32 jx, s32 jy, u32 maxit)
{
  u32 it;
  for (it = 0; it < maxit; it++)
    {
      s32 x2 = fmul (x, x), y2 = fmul (y, y);
      if (ESCAPED (x2, y2))
	break;
      y = 2 * fmul (x, y) + jy;
      x = x2 - y2 + jx;
    }
  return it;
}

/* Four samples a pixel, averaged a field at a time: UNPACK spreads a CRY
   pixel's fields out with room between them for the carries of the sum,
   and PACK takes the top bits of each back.  The GPU has an instruction
   for each; the DSP takes several.  */
static inline __attribute__ ((always_inline)) u32
julia_pixel (s32 zx, s32 y0, s32 y1, s32 half, s32 jx, s32 jy, u32 maxit,
	     u32 cycle)
{
  s32 x0 = TO_412 (zx), x1 = TO_412 (zx + half);
  u32 c00 = colour (julia (x0, y0, jx, jy, maxit), maxit, cycle);
  u32 c10 = colour (julia (x1, y0, jx, jy, maxit), maxit, cycle);
  u32 c01 = colour (julia (x0, y1, jx, jy, maxit), maxit, cycle);
  u32 c11 = colour (julia (x1, y1, jx, jy, maxit), maxit, cycle);
  u32 sum = UNPACK (c00) + UNPACK (c10) + UNPACK (c01) + UNPACK (c11);
  return PACK (sum >> 2);
}

__attribute__ ((overlay (2))) void
julia_line (__local u32 *dst, s32 zx, s32 zy, s32 step, s32 jx, s32 jy,
	    u32 maxit, u32 cycle)
{
  s32 half = step >> 1;
  s32 y0 = TO_412 (zy), y1 = TO_412 (zy + half);
  jx = TO_412 (jx);
  jy = TO_412 (jy);
  for (int i = 0; i < INSET_W / 2; i++)
    {
      u32 pair = 0;
      for (int k = 0; k < 2; k++, zx += step)
	pair = pair << 16 | julia_pixel (zx, y0, y1, half, jx, jy, maxit,
					 cycle);
      *dst++ = pair;
    }
}

/* --- The resident main loop ------------------------------------------- */

__attribute__ ((resident)) int
main (void)
{
  make_hues ();
  for (;;)
    {
      u32 frame;
      /* Wait for a new job for this processor, not too often on the
	 bus.  */
      while ((frame = job.request) == done)
	for (int i = 0; i < 64; i++)
	  __asm__ volatile ("nop");

      u32 kind = job.kind, maxit = job.maxit;
      u32 cycle = job.cycle;
      s32 x0 = job.x0, cy = job.y0, step = job.step;
      s32 ystep = job.ystep;
      u32 *row = job.fb;

      for (int y = 0; y < SCREEN_H; y++, cy += ystep, row += SCREEN_W / 2)
	{
	  __local u32 *buf = linebuf[y & 1];
	  if (kind == KIND_SHIP)
	    ship_line (buf, x0, cy, step, maxit, cycle);
	  else
	    mandel_line (buf, x0, cy, step, maxit, cycle);
	  flush (row, buf, SCREEN_W / 4);
	}

      s32 jstep = job.jstep;
      s32 zx = -(INSET_W / 2) * jstep, zy = -(INSET_H / 2) * jstep;
      row = job.fb + (INSET_Y * SCREEN_W + INSET_X) / 2;
      for (int y = 0; y < INSET_H; y++, zy += jstep, row += SCREEN_W / 2)
	{
	  __local u32 *buf = linebuf[y & 1];
	  julia_line (buf, zx, zy, jstep, job.jx, job.jy, maxit,
		      cycle);
	  flush (row, buf, INSET_W / 4);
	}

      set_done (frame);
    }
}
