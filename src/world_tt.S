/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * SV_HullPointContents (world.c) for the 68030: a hull's contents at a
 * point, from its clip nodes. Quake's hulls are deep, and the game's
 * physics and monsters ask this about 80 times a frame in play, some 45
 * nodes down each time. Which side of an axial plane the point is on comes
 * from the floats' bits, as Q_FORDER (mathlib.h) gives it, so those nodes
 * take no 68882 instruction.
 *
 * A slanted plane is tried in integers first: the plane as Mod_LoadPlanes
 * gives it (hull->iplanes: the normal in 1.14, the distance in quarter
 * units), the point in eighths of a unit, toward 0. Their rounding puts
 * the distance from the plane out by less than 0.75 of a unit, so where it
 * comes out more than a unit the side is sure. Nearer the plane, or with
 * the point 4096 units or more out, the 68882 decides, with the same
 * instructions as id's C, for the same answer.
 *
 * Like id's x86 version (worlda.s), it doesn't check the node numbers.
 * Built unless TT_CHULL asks for id's C instead (to compare).
 */

#ifndef TT_CHULL

/* hull_t */
#define H_CLIPNODES	0
#define H_PLANES	4
#define H_IPLANES	40
/* dclipnode_t: 8 bytes */
#define C_PLANENUM	0
#define C_CHILD0	4
#define C_CHILD1	6
/* mplane_t: 36 bytes */
#define P_NORMAL	0
#define P_DIST		12
#define P_TYPE		16

/* past p's three coordinates, 10 registers and the return address */
#define ARGS		(12 + 40 + 4)

/* a unit, in the integer test's 2^-17 */
#define MARGIN		0x20000

/* a float's bits, in a data register, as an int that orders as it does */
#define FORDER(r) \
	tst.l	r			; \
	bpl.s	1f			; \
	bclr	#31,r			; \
	neg.l	r			; \
1:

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

/*
 * int SV_HullPointContents (hull_t *hull, int num, vec3_t p)
 *
 *   d0 num                    a0 the clip node
 *   d1 the plane              a1 the plane
 *   d2 the plane's type       a2 the clip nodes
 *   d3-d5 p in eighths        a3 the planes
 *   d6 scratch                a4 p
 *   d7 d3-d5: 0 not made yet, a5 the planes in integers
 *      1 made, -1 out of reach
 *   (sp) p's coordinates as FORDER, to index by the type
 */
	.globl	SV_HullPointContents
SV_HullPointContents:
	movem.l	%d2-%d7/%a2-%a5,-(%sp)
	lea	-12(%sp),%sp
	move.l	ARGS(%sp),%a0
	move.l	ARGS+4(%sp),%d0
	move.l	ARGS+8(%sp),%a4
	move.l	H_CLIPNODES(%a0),%a2
	move.l	H_PLANES(%a0),%a3
	moveq	#0,%d7
	move.l	H_IPLANES(%a0),%d1
	move.l	%d1,%a5
	bne.s	1f
	moveq	#-1,%d7			/* none: the 68882 only */
1:	move.l	(%a4),%d1
	FORDER(%d1)
	move.l	%d1,(%sp)
	move.l	4(%a4),%d1
	FORDER(%d1)
	move.l	%d1,4(%sp)
	move.l	8(%a4),%d1
	FORDER(%d1)
	move.l	%d1,8(%sp)
	moveq	#0,%d2
	tst.l	%d0
	bmi.s	done

node:
	lea	(%a2,%d0.l*8),%a0
	move.l	C_PLANENUM(%a0),%d1
	move.l	%d1,%d0
	lsl.l	#3,%d0
	add.l	%d0,%d1
	lea	(%a3,%d1.l*4),%a1
	move.b	P_TYPE(%a1),%d2
	cmp.b	#2,%d2
	bhi.s	slant
	/* axial: behind (children[1]) where the point is less than dist */
	move.l	P_DIST(%a1),%d1
	FORDER(%d1)
	cmp.l	(%sp,%d2.l*4),%d1
	bgt.s	behind
front:
	move.w	C_CHILD0(%a0),%d0
	ext.l	%d0
	bpl.s	node
	bra.s	done
behind:
	move.w	C_CHILD1(%a0),%d0
	ext.l	%d0
	bpl.s	node

done:
	lea	12(%sp),%sp
	movem.l	(%sp)+,%d2-%d7/%a2-%a5
	rts

	/* slanted: the point in eighths, at the first slanted plane */
slant:
	tst.b	%d7
	bgt.s	islant
	bmi.s	fslant
	move.l	(%a4),%d1
	bsr	eighths
	bcs.s	far
	move.l	%d1,%d3
	move.l	4(%a4),%d1
	bsr	eighths
	bcs.s	far
	move.l	%d1,%d4
	move.l	8(%a4),%d1
	bsr	eighths
	bcs.s	far
	move.l	%d1,%d5
	moveq	#1,%d7

	/* the normal times the point, less the distance, in 2^-17 */
islant:
	move.l	C_PLANENUM(%a0),%d1
	move.w	(%a5,%d1.l*8),%d0
	muls.w	%d3,%d0
	move.w	2(%a5,%d1.l*8),%d6
	muls.w	%d4,%d6
	add.l	%d6,%d0
	move.w	4(%a5,%d1.l*8),%d6
	muls.w	%d5,%d6
	add.l	%d6,%d0
	move.w	6(%a5,%d1.l*8),%d6
	swap	%d6
	clr.w	%d6
	asr.l	#1,%d6
	sub.l	%d6,%d0
	cmp.l	#MARGIN,%d0
	bgt.s	front
	cmp.l	#-MARGIN,%d0
	blt.s	behind
	bra.s	fslant

far:
	moveq	#-1,%d7

	/* DotProduct (plane->normal, p) - plane->dist, as id's C */
fslant:
	fmove.s	P_NORMAL(%a1),%fp0
	fsglmul.s (%a4),%fp0
	fmove.s	P_NORMAL+4(%a1),%fp1
	fsglmul.s 4(%a4),%fp1
	fadd.x	%fp1,%fp0
	fmove.s	P_NORMAL+8(%a1),%fp1
	fsglmul.s 8(%a4),%fp1
	fadd.x	%fp1,%fp0
	fsub.s	P_DIST(%a1),%fp0
	ftst.x	%fp0
	fblt	behind
	bra	front

/*
 * a float's bits in d1, out as the float in eighths, toward 0, with the
 * carry clear; or the carry set, if it is 4096 or more across
 */
eighths:
	move.l	%d1,%d0
	swap	%d0
	lsr.w	#7,%d0
	and.w	#0xff,%d0		/* the exponent */
	cmp.w	#139,%d0
	bcc.s	3f			/* 4096 or more */
	sub.w	#147,%d0
	neg.w	%d0			/* the shift: 9 or more */
	cmp.w	#24,%d0
	bhi.s	2f			/* under an eighth */
	tst.l	%d1
	bmi.s	1f
	and.l	#0x7fffff,%d1
	bset	#23,%d1
	lsr.l	%d0,%d1
	tst.l	%d1
	rts
1:	and.l	#0x7fffff,%d1
	bset	#23,%d1
	lsr.l	%d0,%d1
	neg.l	%d1
	tst.l	%d1
	rts
2:	moveq	#0,%d1
	rts
3:	ori.b	#1,%ccr
	rts

#endif
