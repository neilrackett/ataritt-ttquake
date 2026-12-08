/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * TTQuake's sound: the TT's DMA sound, 8-bit mono at 12517 Hz (6258 with
 * -sndspeed 6258), looping over a buffer in ST-RAM that Quake's mixer
 * (snd_dma.c, snd_mix.c) keeps filled ahead of where it plays. A Falcon's
 * DMA plays it the same way, through its crossbar, at 12517 Hz only: it
 * has no 6258.
 */

#include <mint/osbind.h>
#include <mint/falcon.h>
#undef K_ALT
#undef K_CTRL
#undef K_LSHIFT
#undef K_RSHIFT

#include "quakedef.h"
#include "tt.h"

#define DMA_CTRL	(*(volatile unsigned char *)0xFFFF8901L)
#define DMA_START_H	(*(volatile unsigned char *)0xFFFF8903L)
#define DMA_START_M	(*(volatile unsigned char *)0xFFFF8905L)
#define DMA_START_L	(*(volatile unsigned char *)0xFFFF8907L)
#define DMA_COUNT_H	(*(volatile unsigned char *)0xFFFF8909L)
#define DMA_COUNT_M	(*(volatile unsigned char *)0xFFFF890BL)
#define DMA_COUNT_L	(*(volatile unsigned char *)0xFFFF890DL)
#define DMA_END_H	(*(volatile unsigned char *)0xFFFF890FL)
#define DMA_END_M	(*(volatile unsigned char *)0xFFFF8911L)
#define DMA_END_L	(*(volatile unsigned char *)0xFFFF8913L)
#define DMA_MODE	(*(volatile unsigned char *)0xFFFF8921L)

#define DMA_MONO	0x80
#define BUFFER_BYTES	16384	// a power of two, as the mixer wraps with a mask

// the Falcon's crossbar
#define XB_SRC		(*(volatile unsigned short *)0xFFFF8930L)
#define XB_DST		(*(volatile unsigned short *)0xFFFF8932L)
#define XB_EXTPRE	(*(volatile unsigned char *)0xFFFF8934L)
#define XB_INTPRE	(*(volatile unsigned char *)0xFFFF8935L)

static unsigned char *dma_buffer;
static int playing;

static unsigned short xb_src, xb_dst;
static unsigned char xb_extpre, xb_intpre;
static long xb_adder;

/*
 * A Falcon's DMA reaches the DAC through its crossbar, connected at the
 * STE-compatible clock the rates above need, and the DAC's mixer has to
 * take the matrix. TOS boots that way, but a program run before may have
 * left it otherwise, and silent. So it is connected, and what was there
 * put back at the end. As STDL does (https://github.com/neilrackett/
 * atarist-stdl, src/audio.c, Copyright (C) 2026 Neil Rackett,
 * LGPL-2.1-or-later).
 */
static void falcon_route (void)
{
	xb_src = XB_SRC;
	xb_dst = XB_DST;
	xb_extpre = XB_EXTPRE;
	xb_intpre = XB_INTPRE;
	xb_adder = Soundcmd (ADDERIN, SND_INQUIRE);
	Devconnect (DMAPLAY, DAC, CLK25M, CLKOLD, NO_SHAKE);
	Soundcmd (ADDERIN, (xb_adder & 3) | MATIN);
}

/* the registers and the XBIOS only: it runs from the terminate vector */
static void falcon_unroute (void)
{
	XB_SRC = xb_src;
	XB_DST = xb_dst;
	XB_EXTPRE = xb_extpre;
	XB_INTPRE = xb_intpre;
	Soundcmd (ADDERIN, xb_adder);
}

static unsigned long dma_counter (void)
{
	unsigned long a, b;

	do
	{
		a = ((unsigned long)DMA_COUNT_H << 16) | (DMA_COUNT_M << 8) | DMA_COUNT_L;
		b = ((unsigned long)DMA_COUNT_H << 16) | (DMA_COUNT_M << 8) | DMA_COUNT_L;
	} while (a != b);
	return a;
}

qboolean SNDDMA_Init (void)
{
	unsigned long start, end;
	int rate = 1;
	int p;

	if (!dma_buffer)
		dma_buffer = TT_AllocST (BUFFER_BYTES);
	if (!dma_buffer)
		return false;
	memset (dma_buffer, 0, BUFFER_BYTES);

	shm = &sn;
	shm->splitbuffer = 0;
	shm->samplebits = 8;
	shm->speed = 12517;
	p = COM_CheckParm ("-sndspeed");
	if (p && p < com_argc - 1 && Q_atoi (com_argv[p + 1]) < 12000 && !tt_falcon)
	{
		shm->speed = 6258;
		rate = 0;
	}
	shm->channels = 1;
	shm->samples = BUFFER_BYTES;
	shm->samplepos = 0;
	shm->soundalive = true;
	shm->gamealive = true;
	shm->submission_chunk = 1;
	shm->buffer = dma_buffer;

	start = (unsigned long)dma_buffer;
	end = start + BUFFER_BYTES;
	DMA_CTRL = 0;
	if (tt_falcon)
		falcon_route ();
	DMA_START_H = start >> 16;
	DMA_START_M = start >> 8;
	DMA_START_L = start;
	DMA_END_H = end >> 16;
	DMA_END_M = end >> 8;
	DMA_END_L = end;
	DMA_MODE = DMA_MONO | rate;
	DMA_CTRL = 3;		// play, looping
	playing = 1;
	return true;
}

int SNDDMA_GetDMAPos (void)
{
	if (!playing)
		return 0;
	shm->samplepos = (dma_counter () - (unsigned long)dma_buffer) & (BUFFER_BYTES - 1);
	return shm->samplepos;
}

void SNDDMA_Submit (void)
{
}

/* hardware only: it also runs from the terminate vector */
void SND_TT_Restore (void)
{
	if (!playing)
		return;
	DMA_CTRL = 0;
	playing = 0;
	if (tt_falcon)
		falcon_unroute ();
}

void SNDDMA_Shutdown (void)
{
	SND_TT_Restore ();
}
