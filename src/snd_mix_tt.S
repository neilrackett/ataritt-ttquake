/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The mixer's inner loops (snd_mix.c), for the 68030: GCC indexed the scale
 * table with a 32-bit displacement, cleared and shifted the index for each
 * sample, and took twice the time.
 *
 * tt_paint8 (int *out, unsigned char *sfx, int *scale, int count): adds
 * count samples of an 8-bit sound, through its volume's scale table.
 *
 * tt_transfer8 (int *in, signed char *out, int count): the mix to signed
 * bytes for the DMA, each sum >> 8, clamped.
 *
 * count is 1 to 65536 in both.
 */

	.text
	/* on an instruction cache line of its own, TT_PAD bytes in, so that
	 * the code before doesn't move its loops across the lines (AGENTS.md) */
	.balign	16
#ifndef TT_PAD
#define TT_PAD	0
#endif
#if TT_PAD
	.skip	TT_PAD
#endif

	.even
	.globl	tt_paint8
tt_paint8:
	movem.l	%d2/%a2,-(%sp)
	move.l	12(%sp),%a0
	move.l	16(%sp),%a1
	move.l	20(%sp),%a2
	move.l	24(%sp),%d1
	moveq	#0,%d0
	subq.l	#1,%d1
1:	move.b	(%a1)+,%d0
	move.l	(%a2,%d0.w*4),%d2
	add.l	%d2,(%a0)+
	dbra	%d1,1b
	movem.l	(%sp)+,%d2/%a2
	rts

	.even
	.globl	tt_transfer8
tt_transfer8:
	movem.l	%d2-%d3,-(%sp)
	move.l	12(%sp),%a0
	move.l	16(%sp),%a1
	move.l	20(%sp),%d1
	moveq	#127,%d2
	moveq	#-128,%d3
	subq.l	#1,%d1
1:	move.l	(%a0)+,%d0
	asr.l	#8,%d0
	cmp.l	%d2,%d0
	bgt.s	3f
	cmp.l	%d3,%d0
	blt.s	4f
2:	move.b	%d0,(%a1)+
	dbra	%d1,1b
	movem.l	(%sp)+,%d2-%d3
	rts
3:	move.l	%d2,%d0
	bra.s	2b
4:	move.l	%d3,%d0
	bra.s	2b
