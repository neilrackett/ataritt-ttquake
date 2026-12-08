/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * TTQuake's chunky to planar conversions, for TT low: 8 planes, 320-byte
 * scanlines, a 16-pixel group as 8 plane words (pixel 0 in each word's top
 * bit).
 *
 * Both work by exchanges: M(sh) swaps the bits of ra that a mask selects
 * with those of rb sh bits along, W swaps ra's low word with rb's high.
 *
 * c2p_full2: 16 canvas bytes a group, each row to two scanlines. The
 * exchanges are TTDOOM's (atari_c2p.c, C2P8B_GROUP).
 *
 * c2p_half4: 8 bytes of the 3D view a group, each pixel two screen pixels
 * wide, each row to four scanlines. Two longs, five exchanges (found by a
 * search over short sequences, checked against a reference conversion),
 * then each long's bits doubled into two: 51 instructions a group.
 *
 * c2p_full1 and c2p_half2 are the same with scanlines (vid_tt.c): only the
 * first of each canvas row's two scanlines, which leaves the other black.
 *
 * c2p_falcon_full and c2p_falcon_half are those two for a Falcon's page,
 * where a canvas row is one line: there, they leave none black.
 *
 * All: (src, src pitch, dst, groups, rows), groups and rows at least 1.
 */

/* (# before a macro argument would make it a string: the shifts by name) */
#define FWD_1	lsr.l	#1,%d7
#define FWD_2	lsr.l	#2,%d7
#define FWD_4	lsr.l	#4,%d7
#define FWD_8	lsr.l	#8,%d7
#define BACK_1	add.l	%d7,%d7
#define BACK_2	lsl.l	#2,%d7
#define BACK_4	lsl.l	#4,%d7
#define BACK_8	lsl.l	#8,%d7
#define M(sh, ra, rb, mask) \
	move.l	rb,%d7		; \
	FWD_##sh		; \
	eor.l	ra,%d7		; \
	and.l	mask,%d7	; \
	eor.l	%d7,ra		; \
	BACK_##sh		; \
	eor.l	%d7,rb

#define W(ra, rb) \
	swap	rb		; \
	move.w	rb,%d7		; \
	move.w	ra,rb		; \
	move.w	%d7,ra		; \
	swap	ra

/* z's even bits doubled stay in z, its odd bits doubled go to b (d6 is
 * 0x55555555) */
#define DOUBLE(z, b) \
	move.l	z,%d7		; \
	lsr.l	#1,%d7		; \
	eor.l	z,%d7		; \
	and.l	%d6,%d7		; \
	move.l	z,b		; \
	eor.l	%d7,b		; \
	add.l	%d7,%d7		; \
	eor.l	%d7,z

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

/* arguments past eleven registers and the return address */
#define ARG(n)	(48 + 4 * (n))(%sp)

/* FULL n, row: a canvas row to its first n scanlines (1 or 2), row bytes
 * on from the one before */
	.macro	FULL lines, row
	movem.l	%d2-%d7/%a2-%a6,-(%sp)
	move.l	ARG(0),%a0
	move.l	ARG(1),%a3
	move.l	ARG(2),%a1
	move.l	ARG(3),%a4
	move.l	ARG(4),%a5
	move.l	#0x0F0F0F0F,%d4
	move.l	#0x00FF00FF,%d5
1:	move.l	%a0,%a6
	move.l	%a1,%a2
	move.l	%a4,%d6
	subq.l	#1,%d6
2:	movem.l	(%a0)+,%d0-%d3
	M(4, %d0, %d1, %d4)
	M(4, %d2, %d3, %d4)
	M(8, %d0, %d2, %d5)
	M(8, %d1, %d3, %d5)
	M(1, %d0, %d2, #0x55555555)
	M(1, %d1, %d3, #0x55555555)
	W(%d0, %d2)
	W(%d1, %d3)
	M(2, %d0, %d2, #0x33333333)
	M(2, %d1, %d3, #0x33333333)
	move.l	%d3,(%a2)
	move.l	%d1,4(%a2)
	move.l	%d2,8(%a2)
	move.l	%d0,12(%a2)
	.if	\lines == 2
	move.l	%d3,320(%a2)
	move.l	%d1,324(%a2)
	move.l	%d2,328(%a2)
	move.l	%d0,332(%a2)
	.endif
	lea	16(%a2),%a2
	dbra	%d6,2b
	lea	(%a6,%a3.l),%a0
	lea	\row(%a1),%a1
	move.l	%a5,%d7
	subq.l	#1,%d7
	move.l	%d7,%a5
	bne	1b
	movem.l	(%sp)+,%d2-%d7/%a2-%a6
	rts
	.endm

	.even
	.globl	c2p_full2
c2p_full2:
	FULL	2, 640

/* HALF n, row: a view row to its two canvas rows, row bytes apart, and
 * each to its first n / 2 scanlines: 0 to 3 (n 4, row 640), 0 and 2 (n 2,
 * row 640), or a Falcon's 0 and 1 (n 2, row 320) */
	.macro	HALF lines, row
	movem.l	%d2-%d7/%a2-%a6,-(%sp)
	move.l	ARG(0),%a0
	move.l	ARG(1),%a3
	move.l	ARG(2),%a1
	move.l	ARG(3),%a4
	move.l	ARG(4),%a5
	move.l	#0x0F0F0F0F,%d4
	move.l	#0x00FF00FF,%d5
	/* the groups end at an address, not a count in d6: a mask in a
	 * register is 4 clocks less than one in the instruction */
	move.l	#0x55555555,%d6
	move.l	%a4,%d7
	lsl.l	#3,%d7
	move.l	%d7,%a4			/* the groups' bytes */
	sub.l	%d7,%a3			/* the source's pitch less them */
1:	lea	(%a0,%a4.l),%a6		/* the row's end */
	move.l	%a1,%a2
2:	move.l	(%a0)+,%d0
	move.l	(%a0)+,%d1
	M(8, %d0, %d1, %d5)
	M(2, %d0, %d1, #0x33333333)
	M(1, %d0, %d1, %d6)
	W(%d0, %d1)
	M(4, %d0, %d1, %d4)
	DOUBLE(%d0, %d2)
	DOUBLE(%d1, %d3)
	move.l	%d1,(%a2)
	move.l	%d3,4(%a2)
	move.l	%d0,8(%a2)
	move.l	%d2,12(%a2)
	.if	\lines == 4
	move.l	%d1,320(%a2)
	move.l	%d3,324(%a2)
	move.l	%d0,328(%a2)
	move.l	%d2,332(%a2)
	.endif
	move.l	%d1,\row(%a2)
	move.l	%d3,\row+4(%a2)
	move.l	%d0,\row+8(%a2)
	move.l	%d2,\row+12(%a2)
	.if	\lines == 4
	move.l	%d1,\row+320(%a2)
	move.l	%d3,\row+324(%a2)
	move.l	%d0,\row+328(%a2)
	move.l	%d2,\row+332(%a2)
	.endif
	lea	16(%a2),%a2
	cmp.l	%a6,%a0
	bne	2b
	add.l	%a3,%a0
	lea	2*\row(%a1),%a1
	move.l	%a5,%d7
	subq.l	#1,%d7
	move.l	%d7,%a5
	bne	1b
	movem.l	(%sp)+,%d2-%d7/%a2-%a6
	rts
	.endm

	.even
	.globl	c2p_half4
c2p_half4:
	HALF	4, 640

	.even
	.globl	c2p_full1
c2p_full1:
	FULL	1, 640

	.even
	.globl	c2p_half2
c2p_half2:
	HALF	2, 640

	.even
	.globl	c2p_falcon_full
c2p_falcon_full:
	FULL	1, 320

	.even
	.globl	c2p_falcon_half
c2p_falcon_half:
	HALF	2, 320
