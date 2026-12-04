/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Based on id Software's r_surf.c (R_DrawSurfaceBlock8_mip0 to 3):
 * Copyright (C) 1996-1997 Id Software, Inc.
 * GPL-2.0-or-later.
 */

/*
 * R_DrawSurfaceBlock8_mip0 to 3 for the 68030: a column of a surface's
 * blocks into the surface cache, each texel lit through the colour map.
 * As id's C does, each row of a block steps its light from the right
 * edge's to the left's, so each row is drawn right to left: the light's
 * top byte is the colour map's row, the texel replaces its bottom byte,
 * and the pair indexes the map.
 *
 * Built unless TT_CSURF asks for id's C instead (to compare).
 */

#ifndef TT_CSURF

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
 *   d0 blocks left       a0 the texels, from the row's right end
 *   d1 scratch           a1 vid.colormap
 *   d2 rows left         a2 the cache, from the row's right end
 *   d3 light             a3 r_lightptr
 *   d4 light's step      a4 the right edge's light step
 *   d5 left edge's light a5 sourcetstep plus a row
 *   d6 right edge's light a6 surfrowbytes plus a row
 *   d7 left edge's light step
 */
.macro	SURFBLOCK name, size, shift
	.even
	.globl	\name
\name:
	movem.l	%d2-%d7/%a2-%a6,-(%sp)
	move.l	pbasesource,%a0
	lea	\size(%a0),%a0
	move.l	4+vid,%a1		/* vid.colormap: vid's second field */
	move.l	prowdestbase,%a2
	lea	\size(%a2),%a2
	move.l	r_lightptr,%a3
	move.l	sourcetstep,%a5
	lea	\size(%a5),%a5
	move.l	surfrowbytes,%a6
	lea	\size(%a6),%a6
	move.l	r_numvblocks,%d0
	subq.l	#1,%d0
	bmi	9f
1:
	/* the block's corner lights and their steps down its edges */
	move.l	(%a3),%d5
	move.l	4(%a3),%d6
	move.l	r_lightwidth,%d1
	lea	(%a3,%d1.l*4),%a3
	move.l	(%a3),%d7
	sub.l	%d5,%d7
	asr.l	#\shift,%d7
	move.l	4(%a3),%d1
	sub.l	%d6,%d1
	asr.l	#\shift,%d1
	move.l	%d1,%a4
	moveq	#\size-1,%d2
2:
	move.l	%d5,%d4
	sub.l	%d6,%d4
	asr.l	#\shift,%d4
	move.l	%d6,%d3
	.rept	\size
	move.w	%d3,%d1
	move.b	-(%a0),%d1
	move.b	(%a1,%d1.w),-(%a2)
	add.w	%d4,%d3
	.endr
	add.l	%a5,%a0
	add.l	%a6,%a2
	add.l	%a4,%d6
	add.l	%d7,%d5
	dbra	%d2,2b

	/* the texture repeats: back to its top */
	lea	-\size(%a0),%a0
	cmp.l	r_sourcemax,%a0
	blo.s	3f
	sub.l	r_stepback,%a0
3:	lea	\size(%a0),%a0
	dbra	%d0,1b
9:
	movem.l	(%sp)+,%d2-%d7/%a2-%a6
	rts
.endm

	SURFBLOCK R_DrawSurfaceBlock8_mip0, 16, 4
	SURFBLOCK R_DrawSurfaceBlock8_mip1, 8, 3
	SURFBLOCK R_DrawSurfaceBlock8_mip2, 4, 2
	SURFBLOCK R_DrawSurfaceBlock8_mip3, 2, 1

#endif
