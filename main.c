/* Fractals on the Atari Jaguar's GPU and DSP at once: the 68000 side.

   The 68000 sets up a 320x240 CRY display and asks the GPU and the DSP
   for frames (struct mandel_job, job.h), which they draw at the same
   time, the GPU the odd ones and the DSP the even ones, each in a frame
   buffer of its own; the 68000 shows them in turn, evenly spaced.  The
   program both run (fractal.c, compiled for each) has three line
   renderers, the Mandelbrot set, the Burning Ship and a Julia set, each
   in its own overlay, all in one overlay region.

   The view zooms in and out, switching fractal each time it is back
   out.  The name of the processor that drew each frame is shown at the
   bottom left.

   No library: the toolchain's startup code (crt0) copies the data and
   clears the bss, and jaguar.h starts the GPU and DSP programs; the
   video, the object list and the vertical blank interrupt are set up
   here.  */

#include <jaguar.h>

#include "job.h"
#include "julia_path.h"

typedef unsigned short u16;
typedef unsigned long u32;

#define REG16(a)	(*(volatile u16 *) (a))
#define REG32(a)	(*(volatile u32 *) (a))

/* Tom: video and object processor.  */
#define OLP		REG32 (0xF00020)	/* object list, words swapped */
#define VMODE		REG16 (0xF00028)
#define BORD1		REG32 (0xF0002A)
#define HDB1		REG16 (0xF00038)
#define HDB2		REG16 (0xF0003A)
#define HDE		REG16 (0xF0003C)
#define VDB		REG16 (0xF00046)
#define VDE		REG16 (0xF00048)
#define VI		REG16 (0xF0004E)
#define BG		REG16 (0xF00058)
#define INT1		REG16 (0xF000E0)
#define INT2		REG16 (0xF000E2)
#define G_END		REG32 (0xF0210C)
/* Jerry.  */
#define J_INT		REG16 (0xF10020)
#define D_END		REG32 (0xF1A10C)
#define JOYSTICK	REG16 (0xF14000)
#define CONFIG		REG16 (0xF14002)	/* bit 4: NTSC */

/* VMODE: video on, 16-bit CRY, composite sync, the line buffer cleared
   to BG, pixels 4 clocks wide (320 across).  */
#define VMODE_320_CRY	(3 << 9 | 0x80 | 0x40 | 0x01)

/* Where the frame is on the screen, in pixels from the top left of the
   display area.  */
#define SCREEN_X	16
#define SCREEN_Y	24

/* The frame's top left in the 8.24 fixed point of job.h, and its pixel
   step: the full view, and the finest that the 4.12 fixed point of
   fractal.c can tell apart.  */
#define STEP_FULL	((long) (3.2 * FIX_ONE) / SCREEN_W)
#define STEP_MIN	(1L << 12)

static const struct
{
  long cx, cy;
} centres[2] = {
  [KIND_MANDELBROT] = { (long) (-0.743644 * FIX_ONE), (long) (0.131826 * FIX_ONE) },
  [KIND_SHIP] = { (long) (-1.7621 * FIX_ONE), (long) (-0.0281 * FIX_ONE) },
};

/* The renderers' symbols (prefixed gpu_ and dsp_ by ld).  */
extern volatile unsigned long gpu_done, dsp_done;

volatile struct mandel_job m68k_job[2];

/* Four frame buffers: one on screen, one for each processor to draw
   into, and one finished frame waiting for its turn on the screen.
   Frame N is drawn in fb[N % NBUF].  */
#define NBUF 4
static u16 fb[NBUF][SCREEN_W * SCREEN_H] __attribute__ ((aligned (8)));

/* Video.  */

/* The object list: two branches that skip the bitmap outside the
   display area, a stop, and the bitmap.  The object processor changes
   the bitmap's first phrase as it draws it, so the vertical blank
   interrupt writes it again for each frame.  */
static u32 object_list[12] __attribute__ ((aligned (32)));
#define OBJ_BRANCH1	0
#define OBJ_BRANCH2	2
#define OBJ_STOP	4
#define OBJ_BITMAP	8	/* 16-byte aligned, as bitmaps must be */

static volatile u16 *screen = fb[0];	/* the frame buffer on screen */
static volatile u32 vblanks;		/* vertical blanks so far */
static u16 bitmap_ypos;			/* in half lines */

/* An object's link field: an address in phrases, bits 24-42 of its
   first phrase, which straddle its two longs.  */
#define LINK_HI(a)	((u32) (a) >> 11)
#define LINK_LO(a)	(((u32) (a) >> 3) << 24)

static void
write_bitmap_phrase1 (void)
{
  u32 *o = &object_list[OBJ_BITMAP];
  u32 data = (u32) screen >> 3, link = (u32) &object_list[OBJ_STOP];
  o[0] = data << 11 | LINK_HI (link);
  o[1] = LINK_LO (link) | (u32) SCREEN_H << 14 | (u32) bitmap_ypos << 3
	 | 0;				/* type 0: bitmap */
}

__attribute__ ((interrupt_handler)) static void
vblank_interrupt (void)
{
  write_bitmap_phrase1 ();
  vblanks++;
  INT1 = 0x0101;		/* clear the video interrupt, keep it on */
  INT2 = 0;
}

static void
wait_vblank (void)
{
  u32 v = vblanks;
  while (vblanks == v)
    __asm__ volatile ("stop #0x2000");	/* off the bus until then */
}

/* A branch object: to TARGET while the line is before YPOS (half
   lines).  */
static void
branch (int i, u16 ypos, u32 *target)
{
  object_list[i] = LINK_HI (target);
  object_list[i + 1] = LINK_LO (target) | 1 << 14 | (u32) ypos << 3 | 3;
}

static void
video_init (void)
{
  int ntsc = CONFIG & 0x10;
  u16 width = ntsc ? 1409 : 1381;	/* pixel clocks in a line */
  u16 hmid = ntsc ? 823 : 843;
  u16 height = ntsc ? 241 : 287;	/* lines */
  u16 vmid = ntsc ? 266 : 322;		/* half lines */
  u16 vdb = vmid - height, vde = vmid + height;

  branch (OBJ_BRANCH1, vdb, &object_list[OBJ_STOP]);
  branch (OBJ_BRANCH2, vde, &object_list[OBJ_BITMAP]);
  object_list[OBJ_STOP + 1] = 4;	/* stop */

  /* The bitmap: 16-bit pixels, SCREEN_W / 4 phrases a line.  */
  bitmap_ypos = ((vdb >> 1) + SCREEN_Y) * 2;
  write_bitmap_phrase1 ();
  object_list[OBJ_BITMAP + 2] = (SCREEN_W / 4) >> 4;
  object_list[OBJ_BITMAP + 3] = (u32) (SCREEN_W / 4) << 28
				| (u32) (SCREEN_W / 4) << 18
				| 1 << 15	/* pitch 1 */
				| 4 << 12	/* 16 bits a pixel */
				| SCREEN_X;

  HDB1 = HDB2 = hmid - width / 2 + 4;
  HDE = 0x400 | width / 2;
  BORD1 = 0;
  BG = 0;
  u32 list = (u32) object_list;
  OLP = list << 16 | list >> 16;

  /* Tom's interrupts come through vector 64, at $100.  */
  __asm__ volatile ("move.l %0, 0x100.w" : : "g" (vblank_interrupt) : "memory");
  INT1 = 0x0101;		/* the video interrupt on */
  VDB = vdb;
  VDE = vde;
  VI = (vde + 2) | 1;		/* after the display area */
  VMODE = VMODE_320_CRY;
}

/* "GPU" and "DSP" in a 3x5 font, a row of 3 bits per byte.  */
static const unsigned char font[][5] = {
  { 7, 4, 5, 5, 7 },		/* G */
  { 7, 5, 7, 4, 4 },		/* P */
  { 5, 5, 5, 5, 7 },		/* U */
  { 6, 5, 5, 5, 6 },		/* D */
  { 7, 4, 7, 1, 7 },		/* S */
};
static const unsigned char names[2][3] = { { 0, 1, 2 }, { 3, 4, 1 } };

#define LABEL_SCALE	2
#define LABEL_X		24
#define LABEL_Y		(SCREEN_H - 6 - 5 * LABEL_SCALE)

/* Write which processor drew FB in its bottom left corner: white
   letters on black.  */
static void
label (u16 *buf, int core)
{
  for (int y = -1; y < 5 * LABEL_SCALE + 1; y++)
    {
      u16 *row = buf + (LABEL_Y + y) * SCREEN_W + LABEL_X - 1;
      for (int x = 0; x < 3 * 4 * LABEL_SCALE + 1; x++)
	{
	  /* Column LX of the text, in character CH, its column CX.  */
	  int lx = x - 1;
	  int ch = lx / (4 * LABEL_SCALE), cx = lx % (4 * LABEL_SCALE) / LABEL_SCALE;
	  int on = y >= 0 && y < 5 * LABEL_SCALE && lx >= 0 && ch < 3 && cx < 3
		   && (font[names[core][ch]][y / LABEL_SCALE] >> (2 - cx) & 1);
	  row[x] = on ? 0x88ff : 0x0000;	/* CRY white and black */
	}
    }
}

/* Frames.  */

/* What is drawn: the fractal and its zoom.  */
static unsigned long kind = KIND_MANDELBROT;
static long step = STEP_FULL;
static int zoom_in = 1;

/* Which processor draws frame N (from 1): the GPU the odd ones, the DSP
   the even ones.  */
static int
core_of (unsigned long n)
{
  return (n - 1) & 1;
}

/* The last frame finished by CORE.  */
static unsigned long
finished (int core)
{
  return core == CORE_DSP ? dsp_done : gpu_done;
}

/* Ask for frame N, the next view of the zoom.  */
static void
ask (unsigned long n)
{
  volatile struct mandel_job *job = &m68k_job[core_of (n)];
  long cx = centres[kind].cx, cy = centres[kind].cy;
  job->kind = kind;
  /* The imaginary axis up, except for the Burning Ship, which is drawn
     the other way up, as is usual.  */
  long ystep = kind == KIND_SHIP ? step : -step;
  job->step = step;
  job->ystep = ystep;
  job->x0 = cx - (SCREEN_W / 2) * step;
  job->y0 = cy - (SCREEN_H / 2) * ystep;
  job->jx = julia_path[(n - 1) & 63][0];
  job->jy = julia_path[(n - 1) & 63][1];
  job->jstep = (long) (3.0 * FIX_ONE) / INSET_W;
  job->maxit = 32;
  job->cycle = n - 1;
  job->fb = (unsigned long *) fb[n % NBUF];
  job->request = n;

  if (zoom_in)
    {
      step -= step >> 3;
      if (step <= STEP_MIN)
	step = STEP_MIN, zoom_in = 0;
    }
  else
    {
      step += step >> 3;
      if (step >= STEP_FULL)
	step = STEP_FULL, zoom_in = 1, kind ^= 1;
    }
}

/* When each processor was last given a frame, the last frame of each
   that has been timed, and how long their frames take (a running
   average, in 1/16 vertical blanks).  */
static unsigned long asked_at[2], timed[2], frame_time[2];

/* Time CORE's frame if it has just finished it.  */
static void
time_frame (int core)
{
  unsigned long done = finished (core);
  if (done == timed[core] || m68k_job[core].request != done)
    return;
  unsigned long t = (vblanks - asked_at[core]) << 4;
  frame_time[core] = frame_time[core] ? (frame_time[core] * 3 + t) / 4 : t;
  timed[core] = done;
}

int
main (void)
{
  JOYSTICK = 0x100;		/* sound off */
  G_END = D_END = 0x70007;	/* the GPU and DSP big-endian */
  J_INT = 0xff00;		/* Jerry's interrupts off */
  video_init ();
  __asm__ volatile ("move.w #0x2000, %sr");	/* interrupts on */

  m68k_job[CORE_GPU].request = m68k_job[CORE_DSP].request = 0;
  jag_gpu_start ();
  jag_dsp_start ();

  /* Both processors draw at once, so a frame is shown every half the
     time a frame takes, rather than two in quick succession.  */
  unsigned long shown = 0, shown_at = 0, asked = 0;

  for (;;)
    {
      /* A processor that has finished its frame draws the next one for
	 it, N, in frame N - NBUF's buffer once that has been off the
	 screen for a vertical blank: frame N - NBUF + 1 is on the
	 screen, and was put there before the last vertical blank, or a
	 later frame is.  */
      for (;;)
	{
	  unsigned long n = asked + 1;
	  int core = core_of (n);
	  if (n > 2 && finished (core) != n - 2)
	    break;
	  if (n > NBUF - 1
	      && !(shown > n - NBUF + 1
		   || (shown == n - NBUF + 1 && vblanks > shown_at)))
	    break;
	  time_frame (core);
	  ask (n);
	  asked = n;
	  asked_at[core] = vblanks;
	}

      wait_vblank ();
      time_frame (CORE_GPU);
      time_frame (CORE_DSP);

      /* Show the next frame when it is ready and its turn has come.  */
      unsigned long n = shown + 1;
      int core = core_of (n);
      unsigned long gap = (frame_time[CORE_GPU] + frame_time[CORE_DSP]) >> 6;
      if (n <= asked && finished (core) >= n && vblanks - shown_at >= gap)
	{
	  label (fb[n % NBUF], core);
	  screen = fb[n % NBUF];
	  shown = n;
	  shown_at = vblanks;
	}
    }
}
