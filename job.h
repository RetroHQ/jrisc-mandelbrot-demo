/* What the 68000 asks the GPU or the DSP to draw, in main RAM, shared by both
   processors' code (the 68000's `m68k_job', one for each processor, so
   that both can be drawing at once).  Long words only, so that both lay
   it out alike.  */

#ifndef JOB_H
#define JOB_H

#define SCREEN_W	320
#define SCREEN_H	240

/* The Julia set inset, top right.  */
#define INSET_W		96
#define INSET_H		72
#define INSET_X		(SCREEN_W - INSET_W - 8)
#define INSET_Y		8

/* job.core: which processor draws the frame */
#define CORE_GPU	0
#define CORE_DSP	1

/* job.kind */
#define KIND_MANDELBROT	0
#define KIND_SHIP	1

/* Coordinates are 8.24 fixed point.  */
#define FIX_ONE		(1L << 24)

struct mandel_job
{
  /* The frame number asked for, written last: a new job.  The 68000
     does not touch the job again until the processor has finished it
     (its gpu_done or dsp_done is this number).  */
  unsigned long request;
  unsigned long kind;
  long x0, y0;			/* the top left pixel */
  long step;			/* from one pixel to the next on a line */
  long ystep;			/* from one line to the next: signed */
  long jx, jy;			/* the inset's Julia constant */
  long jstep;			/* the inset's pixel step */
  unsigned long maxit;
  unsigned long cycle;		/* colour cycling */
  unsigned long *fb;		/* SCREEN_W x SCREEN_H CRY pixels */
} __attribute__ ((aligned (4)));

#endif
