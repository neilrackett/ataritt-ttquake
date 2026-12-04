/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The alias models' scan conversion (d_polyse.c's) for the 68030. GCC kept
 * the steps in memory and added each from there, a pixel or a row at a
 * time; here they are in registers, and the texture's fractions carry into
 * its pointer with addx and a branch. Both give id's C's results exactly.
 *
 * D_PolysetScanLeftEdge (height): a triangle's left edge, height rows of
 * it from the d_ globals into span packages, at d_pedgespanpackage; the
 * globals are left as the C leaves them.
 *
 * D_PolysetDrawSpans8 (pspanpackage): the packages' spans, each to the
 * right edge that errorterm steps, up to the package whose count is
 * -999999; z buffered, lit through acolormap.
 *
 * Built unless TT_CPOLY asks for id's C instead (to compare).
 */

#ifndef TT_CPOLY

/* spanpackage_t */
#define SP_PDEST	0
#define SP_PZ		4
#define SP_COUNT	8
#define SP_PTEX		12
#define SP_SFRAC	16
#define SP_TFRAC	20
#define SP_LIGHT	24
#define SP_ZI		28
#define SP_SIZE		32

/* affinetridesc_t's skinwidth */
#define SKINWIDTH	(r_affinetridesc+8)

/* eight bytes of locals under eleven registers and the return address */
#define ARG0		56(%sp)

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
 * a0 package    d0 rows left   d4 light
 * a1 pdest      d1 scratch     d5 zi
 * a2 pz         d2 sfrac       d6 errorterm
 * a3 count      d3 tfrac       d7 ptex
 * a4 erroradjustup  a5 erroradjustdown  a6 skinwidth
 * 0(sp) the extra step of pz in bytes, 4(sp) its base step
 */
	.even
	.globl	D_PolysetScanLeftEdge
D_PolysetScanLeftEdge:
	movem.l	%d2-%d7/%a2-%a6,-(%sp)
	subq.l	#8,%sp
	move.l	d_pzextrastep,%d1
	add.l	%d1,%d1
	move.l	%d1,(%sp)
	move.l	d_pzbasestep,%d1
	add.l	%d1,%d1
	move.l	%d1,4(%sp)
	move.l	ARG0,%d0
	subq.l	#1,%d0
	move.l	d_pedgespanpackage,%a0
	move.l	d_pdest,%a1
	move.l	d_pz,%a2
	move.l	d_aspancount,%a3
	move.l	d_sfrac,%d2
	move.l	d_tfrac,%d3
	move.l	d_light,%d4
	move.l	d_zi,%d5
	move.l	errorterm,%d6
	move.l	d_ptex,%d7
	move.l	erroradjustup,%a4
	move.l	erroradjustdown,%a5
	move.l	SKINWIDTH,%a6
1:	move.l	%a1,(%a0)+
	move.l	%a2,(%a0)+
	move.l	%a3,(%a0)+
	move.l	%d7,(%a0)+
	move.l	%d2,(%a0)+
	move.l	%d3,(%a0)+
	move.l	%d4,(%a0)+
	move.l	%d5,(%a0)+
	add.l	%a4,%d6
	bmi.s	3f
	sub.l	%a5,%d6
	add.l	d_pdestextrastep,%a1
	add.l	(%sp),%a2
	add.l	d_countextrastep,%a3
	add.w	d_sfracextrastep+2,%d2
	move.l	d_ptexextrastep,%d1
	addx.l	%d1,%d7
	add.w	d_tfracextrastep+2,%d3
	bcc.s	2f
	add.l	%a6,%d7
2:	add.l	d_lightextrastep,%d4
	add.l	d_ziextrastep,%d5
	dbra	%d0,1b
	bra.s	5f
3:	add.l	d_pdestbasestep,%a1
	add.l	4(%sp),%a2
	add.l	ubasestep,%a3
	add.w	d_sfracbasestep+2,%d2
	move.l	d_ptexbasestep,%d1
	addx.l	%d1,%d7
	add.w	d_tfracbasestep+2,%d3
	bcc.s	4f
	add.l	%a6,%d7
4:	add.l	d_lightbasestep,%d4
	add.l	d_zibasestep,%d5
	dbra	%d0,1b
5:	move.l	%a0,d_pedgespanpackage
	move.l	%a1,d_pdest
	move.l	%a2,d_pz
	move.l	%a3,d_aspancount
	move.l	%d2,d_sfrac
	move.l	%d3,d_tfrac
	move.l	%d4,d_light
	move.l	%d5,d_zi
	move.l	%d6,errorterm
	move.l	%d7,d_ptex
	addq.l	#8,%sp
	movem.l	(%sp)+,%d2-%d7/%a2-%a6
	rts

/*
 * a0 pdest      d0 zi          d4 pixels left
 * a1 pz         d1 light       d5 scratch
 * a2 acolormap  d2 sfrac       d6 a_ststepxwhole
 * a3 0          d3 tfrac       d7 ptex
 * a4 r_zistepx  a5 r_lstepx    a6 a_sstepxfrac
 * 0(sp) a_tstepxfrac, 4(sp) skinwidth, ARG0 the next package
 *
 * The light's top byte is the colormap's row: under 64, so the index,
 * row and texel, is a positive word.
 */
	.even
	.globl	D_PolysetDrawSpans8
D_PolysetDrawSpans8:
	movem.l	%d2-%d7/%a2-%a6,-(%sp)
	subq.l	#8,%sp
	move.l	a_tstepxfrac,(%sp)
	move.l	SKINWIDTH,4(%sp)
	move.l	acolormap,%a2
	sub.l	%a3,%a3
	move.l	r_zistepx,%a4
	move.l	r_lstepx,%a5
	move.l	a_sstepxfrac,%a6
	move.l	a_ststepxwhole,%d6
	move.l	ARG0,%a0
1:	move.l	d_aspancount,%d4
	sub.l	SP_COUNT(%a0),%d4
	move.l	errorterm,%d5
	add.l	erroradjustup,%d5
	bmi.s	2f
	sub.l	erroradjustdown,%d5
	move.l	%d5,errorterm
	move.l	d_countextrastep,%d5
	bra.s	3f
2:	move.l	%d5,errorterm
	move.l	ubasestep,%d5
3:	add.l	%d5,d_aspancount
	lea	SP_SIZE(%a0),%a1
	move.l	%a1,ARG0
	tst.l	%d4
	ble.s	7f
	move.l	SP_PZ(%a0),%a1
	move.l	SP_PTEX(%a0),%d7
	move.l	SP_SFRAC(%a0),%d2
	move.l	SP_TFRAC(%a0),%d3
	move.l	SP_LIGHT(%a0),%d1
	move.l	SP_ZI(%a0),%d0
	move.l	SP_PDEST(%a0),%a0
	subq.l	#1,%d4
4:	move.l	%d0,%d5
	swap	%d5
	cmp.w	(%a1),%d5
	blt.s	5f
	move.w	%d5,(%a1)
	move.w	%d1,%d5
	move.b	(%a3,%d7.l),%d5
	move.b	(%a2,%d5.w),(%a0)
5:	addq.l	#1,%a0
	addq.l	#2,%a1
	add.l	%a4,%d0
	add.l	%a5,%d1
	add.w	%a6,%d2
	addx.l	%d6,%d7
	add.w	2(%sp),%d3
	bcc.s	6f
	add.l	4(%sp),%d7
6:	dbra	%d4,4b
7:	move.l	ARG0,%a0
	cmp.l	#-999999,SP_COUNT(%a0)
	bne	1b
	addq.l	#8,%sp
	movem.l	(%sp)+,%d2-%d7/%a2-%a6
	rts

#endif
