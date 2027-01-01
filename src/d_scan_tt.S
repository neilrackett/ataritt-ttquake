/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Based on id Software's d_scan.c (D_DrawSpans8, D_DrawZSpans):
 * Copyright (C) 1996-1997 Id Software, Inc.
 * GPL-2.0-or-later.
 */

/*
 * A surface's spans from its surface cache, and their 1/z into the z
 * buffer, for the 68030, with no FPU: D_DrawSpans8 and D_DrawZSpans in
 * d_scan.c hand over the surface's gradients as integers.
 *
 * tt_drawspans (pspan, g): perspective correct every 16 pixels (id's C,
 * every 8). At each 16th pixel s and t are S/Z and T/Z, a 64-bit divide
 * apiece; between, the texel's offset in the cache steps without a
 * multiply: the fractions of s and t ride in the tops of two registers,
 * and their carries add one more texel, or one more row (cachewidth) of
 * texels, to the integer step. A span's set-up took longer than its
 * pixels, so S, T and Z's row terms carry from one span to the next when
 * it is a row away, and the last segment's steps multiply by a table of
 * reciprocals instead of dividing.
 *
 * Where Z doesn't change along a row (G_ZU 0: a floor or a ceiling, the
 * view not rolled), s and t are linear in u, and a span longer than 16
 * pixels takes one step from its first pixel to its last (affine): two
 * divides, not one for every 16 pixels.
 *
 * tt_drawzspans (pspan, iz0, izu, izv): 1/z in 1.31, two pixels' words a
 * long in the 68030's order (id's C put the second in the first's place);
 * with izu 0, each span a fill (zflat). Only on the rows where
 * d_worldzneed says something will read it (r_ent_tt.c).
 *
 * The branches to affine and zflat, at the end, are made up to 16 bytes
 * with room that isn't run, so the loops keep their places on the cache's
 * lines.
 *
 * Built unless TT_CSPANS asks for id's C instead (to compare).
 */

#ifndef TT_CSPANS

	.text
	/* on an instruction cache line of its own, TT_PAD bytes in, so that
	 * the code before doesn't move its loops across the lines (AGENTS.md) */
	.balign	16
#ifndef TT_PAD
#define TT_PAD	4
#endif
#if TT_PAD
	.skip	TT_PAD
#endif

#define SPAN_U		0
#define SPAN_V		4
#define SPAN_COUNT	8
#define SPAN_NEXT	12

/* ttgrad_t (d_scan.c) */
#define G_S0		0
#define G_SU		4
#define G_SV		8
#define G_T0		12
#define G_TU		16
#define G_TV		20
#define G_Z0		24
#define G_ZU		28
#define G_ZV		32

/* tt_drawspans' locals: S, T and Z where the next pixels start, and s and t
 * there; the gradients across 16 pixels */
#define L_S		0
#define L_T		4
#define L_Z		8
#define L_SC		12
#define L_TC		16
#define L_SU16		20
#define L_TU16		24
#define L_ZU16		28
/* the row terms (sv * v + s0, and t's and z's) of the last span's row */
#define L_RV		32
#define L_RS		36
#define L_RT		40
#define L_RZ		44
#define LOCALS		48
/* past the locals, 11 registers and the return address */
#define ARGS		(LOCALS + 44 + 4)

/*
 * register use in the pixels:
 *   d0 offset of the texel in the cache   a1 cacheblock
 *   d1 s's fraction << 16                  a2 where the pixel goes
 *   d2 t's fraction << 16                  a4 where the run ends
 *   d3 s step's fraction << 16
 *   d4 t step's fraction << 16
 *   d5 the integer step: (sstep >> 16) + (tstep >> 16) * cachewidth
 *   d6 cachewidth
 *   d7 scratch: cachewidth when t carries
 */
#define PIXEL \
	move.b	(%a1,%d0.l),(%a2)+	; \
	add.l	%d4,%d2			; \
	subx.l	%d7,%d7			; \
	and.l	%d6,%d7			; \
	add.l	%d3,%d1			; \
	addx.l	%d5,%d0			; \
	add.l	%d7,%d0

/* Z (d4) at least 1, as it is in front of the eye */
#define ZGUARD \
	tst.l	%d4			; \
	bgt.s	1f			; \
	moveq	#1,%d4			; \
1:

/*
 * n = (n << 16) / Z (d4), as 16.16, clamped to [lo (a register), the long
 * at hi]; past what 32 bits hold, the end of the range on its side. Uses
 * d6 and d7.
 */
#define DIVZ(n, lo, hi) \
	move.l	n,%d6			; \
	swap	%d6			; \
	ext.l	%d6			; \
	swap	n			; \
	clr.w	n			; \
	divs.l	%d4,%d6:n		; \
	bvc.s	1f			; \
	move.l	hi,n			; \
	tst.l	%d6			; \
	bpl.s	2f			; \
	move.l	lo,n			; \
	bra.s	2f			; \
1:	cmp.l	hi,n			; \
	ble.s	3f			; \
	move.l	hi,n			; \
	bra.s	2f			; \
3:	cmp.l	lo,n			; \
	bge.s	2f			; \
	move.l	lo,n			; \
2:

	.even
	.globl	tt_drawspans
tt_drawspans:
	movem.l	%d2-%d7/%a2-%a6,-(%sp)
	lea	-LOCALS(%sp),%sp
	move.l	ARGS(%sp),%a0
	move.l	ARGS+4(%sp),%a5
	move.l	cacheblock,%a1
	move.l	G_SU(%a5),%d0
	lsl.l	#4,%d0
	move.l	%d0,L_SU16(%sp)
	move.l	G_TU(%a5),%d0
	lsl.l	#4,%d0
	move.l	%d0,L_TU16(%sp)
	move.l	G_ZU(%a5),%d0
	lsl.l	#4,%d0
	move.l	%d0,L_ZU16(%sp)
	move.l	#0x40000000,L_RV(%sp)	/* no row yet */

span:
	/* S, T and Z at the span's start: the row's terms, from the last
	 * span's when it was on the same row or the next (a surface's spans
	 * come a row apart, bottom up), and the column's */
	move.l	SPAN_U(%a0),%d0
	move.l	SPAN_V(%a0),%d1
	movem.l	L_RS(%sp),%d2-%d4
	move.l	%d1,%d5
	sub.l	L_RV(%sp),%d5
	beq.s	3f
	addq.l	#1,%d5
	bne.s	1f
	sub.l	G_SV(%a5),%d2		/* the row above */
	sub.l	G_TV(%a5),%d3
	sub.l	G_ZV(%a5),%d4
	bra.s	2f
1:	subq.l	#2,%d5
	bne.s	1f
	add.l	G_SV(%a5),%d2		/* the row below */
	add.l	G_TV(%a5),%d3
	add.l	G_ZV(%a5),%d4
	bra.s	2f
1:	move.l	G_SV(%a5),%d2		/* any other */
	muls.l	%d1,%d2
	add.l	G_S0(%a5),%d2
	move.l	G_TV(%a5),%d3
	muls.l	%d1,%d3
	add.l	G_T0(%a5),%d3
	move.l	G_ZV(%a5),%d4
	muls.l	%d1,%d4
	add.l	G_Z0(%a5),%d4
2:	movem.l	%d2-%d4,L_RS(%sp)
	move.l	%d1,L_RV(%sp)
3:	move.l	G_SU(%a5),%d5
	muls.l	%d0,%d5
	add.l	%d5,%d2
	move.l	G_TU(%a5),%d5
	muls.l	%d0,%d5
	add.l	%d5,%d3
	move.l	G_ZU(%a5),%d5
	muls.l	%d0,%d5
	add.l	%d5,%d4
	movem.l	%d2-%d4,L_S(%sp)

	move.l	d_worldrows,%a2
	move.l	(%a2,%d1.l*4),%a2
	add.l	d_viewbuffer,%a2
	add.l	%d0,%a2
	move.l	SPAN_COUNT(%a0),%a3

	/* s and t there */
	moveq	#0,%d0
	bsr	divst
	move.l	%d2,L_SC(%sp)
	move.l	%d3,L_TC(%sp)
	tst.l	G_ZU(%a5)
	beq.w	affine

segment:
	moveq	#16,%d7
	cmp.l	%d7,%a3
	ble	last

	/* 16 pixels with more after: s and t at their end, the steps by shifts */
	movem.l	L_S(%sp),%d2-%d4
	add.l	L_SU16(%sp),%d2
	add.l	L_TU16(%sp),%d3
	add.l	L_ZU16(%sp),%d4
	movem.l	%d2-%d4,L_S(%sp)
	moveq	#16,%d0
	bsr	divst
	move.l	L_SC(%sp),%d0
	move.l	%d2,L_SC(%sp)		/* s and t for the next 16 */
	move.l	%d2,%d4
	move.l	%d0,%d2
	sub.l	%d2,%d4
	asr.l	#4,%d4
	move.l	L_TC(%sp),%d0
	move.l	%d3,L_TC(%sp)
	move.l	%d3,%d5
	move.l	%d0,%d3
	sub.l	%d3,%d5
	asr.l	#4,%d5
	lea	-16(%a3),%a3
	moveq	#16,%d6
	bsr	pixels
	bra	segment
	.skip	8			/* (the branch to affine's 8 bytes, to 16) */

last:
	/* the last 16 or fewer: s and t at the last pixel, the steps by division */
	moveq	#0,%d4
	moveq	#0,%d5
	move.l	%a3,%d6
	subq.l	#1,%d6
	ble	4f
	movem.l	L_S(%sp),%d2-%d4
	move.l	G_SU(%a5),%d0
	muls.l	%d6,%d0
	add.l	%d0,%d2
	move.l	G_TU(%a5),%d0
	muls.l	%d6,%d0
	add.l	%d0,%d3
	move.l	G_ZU(%a5),%d0
	muls.l	%d6,%d0
	add.l	%d0,%d4
	moveq	#8,%d0
	bsr	divst
	/* the steps: the differences by 1/(count - 1) in 16.16, a multiply
	 * where a divide took twice as long; rounded down, so they never
	 * pass the last pixel's s and t */
	move.l	%a3,%d6
	subq.l	#1,%d6
	move.l	%d2,%d4
	sub.l	L_SC(%sp),%d4
	muls.l	recip(%pc,%d6.l*4),%d7:%d4
	move.w	%d7,%d4
	swap	%d4
	move.l	%d3,%d5
	sub.l	L_TC(%sp),%d5
	muls.l	recip(%pc,%d6.l*4),%d7:%d5
	move.w	%d7,%d5
	swap	%d5
4:
lastpix:
	move.l	L_SC(%sp),%d2
	move.l	L_TC(%sp),%d3
	move.l	%a3,%d6
	bsr	pixels

	move.l	SPAN_NEXT(%a0),%a0
	tst.l	%a0
	bne	span

	lea	LOCALS(%sp),%sp
	movem.l	(%sp)+,%d2-%d7/%a2-%a6
	rts

/*
 * s and t where S (d2), T (d3) and Z (d4) are, clamped to [d0, bbextents]
 * and [d0, bbextentt], into d2 and d3; once, for the 68030's 256-byte
 * instruction cache, where three copies of each took their misses.
 */
divst:
	ZGUARD
	DIVZ(%d2, %d0, bbextents)
	DIVZ(%d3, %d0, bbextentt)
	rts

/* 65536 / n, rounded down, for n 1 to 15 */
	.even
recip:
	.long	0, 65536, 32768, 21845, 16384, 13107, 10922, 9362
	.long	8192, 7281, 6553, 5957, 5461, 5041, 4681, 4369

/*
 * d6 pixels (1 to 16) from s d2 and t d3, stepping by d4 and d5 (all 16.16),
 * to a2 on
 */
pixels:
	lea	(%a2,%d6.l),%a4
	move.l	cachewidth,%d6
	/* the integer step */
	move.l	%d5,%d7
	swap	%d7
	muls.w	%d6,%d7
	move.l	%d4,%d0
	swap	%d0
	ext.l	%d0
	add.l	%d0,%d7
	/* the steps' fractions */
	swap	%d4
	clr.w	%d4
	swap	%d5
	clr.w	%d5
	/* the first texel */
	move.l	%d3,%d0
	clr.w	%d0
	swap	%d0
	mulu.w	%d6,%d0
	move.l	%d2,%d1
	clr.w	%d1
	swap	%d1
	add.l	%d1,%d0
	/* s's and t's fractions */
	swap	%d2
	clr.w	%d2
	swap	%d3
	clr.w	%d3
	move.l	%d2,%d1
	move.l	%d3,%d2
	move.l	%d4,%d3
	move.l	%d5,%d4
	move.l	%d7,%d5
	/* into the loop of four at the first pixel of the remainder */
	move.l	%a4,%d7
	sub.l	%a2,%d7
	neg.l	%d7
	and.w	#3,%d7
	lsl.w	#4,%d7
	jmp	9f(%pc,%d7.w)
9:	PIXEL
	PIXEL
	PIXEL
	PIXEL
	cmp.l	%a4,%a2
	bne.s	9b
	rts

/*
 * tt_drawzspans (pspan, iz0, izu, izv)
 */
#define ZARGS		(36 + 4)

	.skip	10			/* (the branch to zflat's 6 bytes, to 16) */
	.even
	.globl	tt_drawzspans
tt_drawzspans:
	movem.l	%d2-%d7/%a2-%a4,-(%sp)
	move.l	ZARGS(%sp),%a0
	move.l	ZARGS+8(%sp),%d3	/* 1/z's step across */
	move.l	d_worldzrows,%a1
	move.l	d_worldzneed,%a4
	move.l	#0x40000000,%d7		/* the last span's row: none yet */
	tst.l	%d3
	beq.w	zflat
zspan:
	/* the row's term (izv * v + iz0, in a3) from the last span's, as in
	 * tt_drawspans, and the column's */
	move.l	SPAN_V(%a0),%d0
	tst.b	(%a4,%d0.l)		/* not needed on this row? */
	beq.w	4f
	move.l	SPAN_U(%a0),%d1
	move.l	%d0,%d5
	sub.l	%d7,%d5
	beq.s	3f
	addq.l	#1,%d5
	bne.s	1f
	sub.l	ZARGS+12(%sp),%a3	/* the row above */
	bra.s	2f
1:	subq.l	#2,%d5
	bne.s	1f
	add.l	ZARGS+12(%sp),%a3	/* the row below */
	bra.s	2f
1:	move.l	%d0,%d5			/* any other */
	muls.l	ZARGS+12(%sp),%d5
	add.l	ZARGS+4(%sp),%d5
	move.l	%d5,%a3
2:	move.l	%d0,%d7
3:	move.l	%d1,%d2
	muls.l	%d3,%d2
	add.l	%a3,%d2			/* 1/z at the start, 1.31 */
	move.l	(%a1,%d0.l*4),%a2
	lea	(%a2,%d1.l*2),%a2
	move.l	SPAN_COUNT(%a0),%d1
	move.w	%a2,%d0
	btst	#1,%d0
	beq.s	1f
	move.l	%d2,%d0			/* a word to reach a long */
	swap	%d0
	move.w	%d0,(%a2)+
	add.l	%d3,%d2
	subq.l	#1,%d1
1:	move.l	%d1,%d0
	lsr.l	#1,%d0
	beq.s	3f
	subq.l	#1,%d0
2:	move.l	%d2,%d5
	add.l	%d3,%d2
	move.l	%d2,%d6
	swap	%d6
	move.w	%d6,%d5
	add.l	%d3,%d2
	move.l	%d5,(%a2)+
	dbra	%d0,2b
3:	btst	#0,%d1
	beq.s	4f
	swap	%d2
	move.w	%d2,(%a2)
4:	move.l	SPAN_NEXT(%a0),%a0
	tst.l	%a0
	bne	zspan
	movem.l	(%sp)+,%d2-%d7/%a2-%a4
	rts

/*
 * A span longer than 16 pixels where Z is the same all along (G_ZU 0): s
 * and t at its last pixel, and one step to it, from the differences by a
 * table of 2^24 / (count - 1). A step rounds down, so a falling s or t
 * can come out up to a 65536th lower at each pixel: the last pixel's are
 * kept 256 above 0 for it, as the view is at most 160 wide.
 */
affine:
	moveq	#16,%d7
	cmp.l	%d7,%a3
	ble	last			/* 16 or fewer: as any span */
	move.l	%a3,%d6
	subq.l	#1,%d6
	movem.l	L_S(%sp),%d2-%d4
	move.l	G_SU(%a5),%d0
	muls.l	%d6,%d0
	add.l	%d0,%d2
	move.l	G_TU(%a5),%d0
	muls.l	%d6,%d0
	add.l	%d0,%d3
	move.l	#256,%d0
	bsr	divst
	move.l	%a3,%d6			/* (divst used d6) */
	subq.l	#1,%d6
	lea	recip24(%pc),%a4
	move.l	%d2,%d4
	sub.l	L_SC(%sp),%d4
	muls.l	(%a4,%d6.l*4),%d7:%d4
	lsl.l	#8,%d7			/* the 64-bit product >> 24 */
	rol.l	#8,%d4
	move.b	%d4,%d7
	move.l	%d7,%d4
	move.l	%d3,%d5
	sub.l	L_TC(%sp),%d5
	muls.l	(%a4,%d6.l*4),%d7:%d5
	lsl.l	#8,%d7
	rol.l	#8,%d5
	move.b	%d5,%d7
	move.l	%d7,%d5
	bra	lastpix

/* tt_drawzspans with izu 0: each span the same word all along */
zflat:
	move.l	SPAN_V(%a0),%d0
	tst.b	(%a4,%d0.l)		/* not needed on this row? */
	beq.w	4f
	move.l	SPAN_U(%a0),%d1
	move.l	%d0,%d5
	sub.l	%d7,%d5
	beq.s	3f
	addq.l	#1,%d5
	bne.s	1f
	sub.l	ZARGS+12(%sp),%a3	/* the row above */
	bra.s	2f
1:	subq.l	#2,%d5
	bne.s	1f
	add.l	ZARGS+12(%sp),%a3	/* the row below */
	bra.s	2f
1:	move.l	%d0,%d5			/* any other */
	muls.l	ZARGS+12(%sp),%d5
	add.l	ZARGS+4(%sp),%d5
	move.l	%d5,%a3
2:	move.l	%d0,%d7
3:	move.l	(%a1,%d0.l*4),%a2
	lea	(%a2,%d1.l*2),%a2
	move.l	SPAN_COUNT(%a0),%d1
	move.l	%a3,%d2			/* 1/z all along, 1.31: its top word twice */
	swap	%d2
	move.w	%d2,%d5
	swap	%d5
	move.w	%d2,%d5
	move.w	%a2,%d0
	btst	#1,%d0
	beq.s	1f
	move.w	%d5,(%a2)+		/* a word to reach a long */
	subq.l	#1,%d1
1:	move.l	%d1,%d0
	lsr.l	#1,%d0
	beq.s	3f
	subq.l	#1,%d0
2:	move.l	%d5,(%a2)+
	dbra	%d0,2b
3:	btst	#0,%d1
	beq.s	4f
	move.w	%d5,(%a2)
4:	move.l	SPAN_NEXT(%a0),%a0
	tst.l	%a0
	bne	zflat
	movem.l	(%sp)+,%d2-%d7/%a2-%a4
	rts

/*
 * tt_affinespans (pspan, g): a surface whose s and t are straight lines
 * across the screen, near enough (D_AffineSpans, d_scan.c): s is g's s0 +
 * su * u + sv * v, in 16.16, and t likewise. A span's pixels step by su
 * and tu, which are the same for all of the surface's spans, so a span is
 * its first pixel's s and t, with no divide. Where the line puts a span's
 * s or t past the texture's edge, as it is out by a pixel or two at the
 * surface's own, the whole span moves over to stay inside.
 *
 * With tu 0, as a wall's is when the view is level, t is the same all
 * along a span, and a pixel is three instructions, not seven (PIXELS).
 *
 * register use, as the pixels' above, and:
 *   a3 the row's s (s0 + sv * v)           a5 the pixels' loop for tu
 *   a6 the row's t                         a0 the span
 */
#define A_S0		0
#define A_SU		4
#define A_SV		8
#define A_T0		12
#define A_TU		16
#define A_TV		20

#define AL_RV		0		/* the last span's row */
#define AL_ROWS		4		/* d_worldrows */
#define AL_VB		8		/* d_viewbuffer */
#define AL_EXS		12		/* bbextents */
#define AL_EXT		16		/* bbextentt */
#define AL_SU		20		/* g's steps */
#define AL_SV		24
#define AL_TU		28
#define AL_TV		32
#define AL_G		36
#define ALOCALS		40
#define AARGS		(ALOCALS + 44 + 4)

/* a pixel whose t stays: d0, d1, d3 and d5 as PIXEL's */
#define PIXELS \
	move.b	(%a1,%d0.l),(%a2)+	; \
	add.l	%d3,%d1			; \
	addx.l	%d5,%d0

	.balign	16
	.globl	tt_affinespans
tt_affinespans:
	movem.l	%d2-%d7/%a2-%a6,-(%sp)
	lea	-ALOCALS(%sp),%sp
	move.l	AARGS(%sp),%a0
	move.l	AARGS+4(%sp),%a5
	move.l	%a5,AL_G(%sp)
	move.l	cacheblock,%a1
	move.l	cachewidth,%d6
	/* the integer step, and the steps' fractions */
	move.l	A_TU(%a5),%d4
	move.l	%d4,AL_TU(%sp)
	swap	%d4
	move.w	%d4,%d5
	muls.w	%d6,%d5
	clr.w	%d4
	move.l	A_SU(%a5),%d3
	move.l	%d3,AL_SU(%sp)
	swap	%d3
	move.w	%d3,%d0
	ext.l	%d0
	add.l	%d0,%d5
	clr.w	%d3
	move.l	A_SV(%a5),AL_SV(%sp)
	move.l	A_TV(%a5),AL_TV(%sp)
	move.l	d_worldrows,AL_ROWS(%sp)
	move.l	d_viewbuffer,AL_VB(%sp)
	move.l	bbextents,AL_EXS(%sp)
	move.l	bbextentt,AL_EXT(%sp)
	move.l	#0x40000000,AL_RV(%sp)	/* no row yet */
	lea	apixels(%pc),%a5
	tst.l	AL_TU(%sp)
	bne.s	aspan
	lea	apixelss(%pc),%a5

aspan:
	move.l	SPAN_V(%a0),%d1
	move.l	%d1,%d7
	sub.l	AL_RV(%sp),%d7
	addq.l	#1,%d7
	bne.w	arow
	sub.l	AL_SV(%sp),%a3		/* the row above, as nearly all are */
	sub.l	AL_TV(%sp),%a6
arowdone:
	move.l	%d1,AL_RV(%sp)
	move.l	SPAN_U(%a0),%d0
	move.l	AL_ROWS(%sp),%a2
	move.l	(%a2,%d1.l*4),%a2
	add.l	AL_VB(%sp),%a2
	add.l	%d0,%a2
	move.l	SPAN_COUNT(%a0),%d7
	lea	(%a2,%d7.l),%a4
	subq.l	#1,%d7
	/* s at the first pixel (d1) and the last (d2) */
	move.l	AL_SU(%sp),%d1
	move.l	%d1,%d2
	muls.l	%d0,%d1
	add.l	%a3,%d1
	muls.l	%d7,%d2
	add.l	%d1,%d2
	cmp.l	AL_EXS(%sp),%d1
	bhi.w	afixs
	cmp.l	AL_EXS(%sp),%d2
	bhi.w	afixs
asok:
	/* t at the first pixel (d0) and the last (d2) */
	move.l	AL_TU(%sp),%d2
	muls.l	%d2,%d0
	add.l	%a6,%d0
	muls.l	%d7,%d2
	add.l	%d0,%d2
	cmp.l	AL_EXT(%sp),%d0
	bhi.w	afixt
	cmp.l	AL_EXT(%sp),%d2
	bhi.w	afixt
atok:
	/* the first texel, and s's and t's fractions */
	swap	%d0
	move.l	%d0,%d2
	clr.w	%d2
	mulu.w	%d6,%d0
	swap	%d1
	moveq	#0,%d7
	move.w	%d1,%d7
	add.l	%d7,%d0
	clr.w	%d1
	/* into a loop of four at the first pixel of the remainder */
	move.l	%a4,%d7
	sub.l	%a2,%d7
	neg.l	%d7
	and.w	#3,%d7
	jmp	(%a5)
apixels:
	lsl.w	#4,%d7
	jmp	9f(%pc,%d7.w)
9:	PIXEL
	PIXEL
	PIXEL
	PIXEL
	cmp.l	%a4,%a2
	bne.s	9b
anext:
	move.l	SPAN_NEXT(%a0),%a0
	tst.l	%a0
	bne.w	aspan
aend:
	lea	ALOCALS(%sp),%sp
	movem.l	(%sp)+,%d2-%d7/%a2-%a6
	rts

apixelss:
	jmp	9f(%pc,%d7.w*8)
9:	PIXELS
	PIXELS
	PIXELS
	PIXELS
	cmp.l	%a4,%a2
	bne.s	9b
	move.l	SPAN_NEXT(%a0),%a0
	tst.l	%a0
	bne.w	aspan
	bra.s	aend

	/* any other row: its s and t from the start */
arow:
	move.l	AL_G(%sp),%a2
	move.l	A_SV(%a2),%d7
	muls.l	%d1,%d7
	add.l	A_S0(%a2),%d7
	move.l	%d7,%a3
	move.l	A_TV(%a2),%d7
	muls.l	%d1,%d7
	add.l	A_T0(%a2),%d7
	move.l	%d7,%a6
	bra.w	arowdone

/*
 * A span's first and last (d2) values of s or t, one of them outside 0 to
 * ext: both moved by as much as puts the lower at 0, or else the higher at
 * ext. If the other is outside then, the span is wider than the texture,
 * which a surface's own spans never are: all of it takes one texel (aflat).
 * AFIX's scratch is sc.
 */
#define AFIX(first, ext, sc, flat) \
	move.l	first,sc		; \
	cmp.l	%d2,sc			; \
	ble.s	1f			; \
	move.l	%d2,sc			; \
1:	tst.l	sc			; \
	bpl.s	2f			; \
	sub.l	sc,first		; \
	sub.l	sc,%d2			; \
	bra.s	4f			; \
2:	move.l	first,sc		; \
	cmp.l	%d2,sc			; \
	bge.s	3f			; \
	move.l	%d2,sc			; \
3:	sub.l	ext,sc			; \
	sub.l	sc,first		; \
	sub.l	sc,%d2			; \
4:	cmp.l	ext,first		; \
	bhi.s	flat			; \
	cmp.l	ext,%d2			; \
	bhi.s	flat

afixs:
	move.l	%d0,-(%sp)		/* (the locals are 4 further on) */
	AFIX(%d1, 4+AL_EXS(%sp), %d0, 5f)
	move.l	(%sp)+,%d0
	bra.w	asok
5:	move.l	(%sp)+,%d0
	moveq	#0,%d1			/* s 0, and t where the span starts */
	muls.l	AL_TU(%sp),%d0
	add.l	%a6,%d0
	bpl.s	1f
	moveq	#0,%d0
1:	cmp.l	AL_EXT(%sp),%d0
	ble.s	aflat
	move.l	AL_EXT(%sp),%d0
	bra.s	aflat
afixt:
	AFIX(%d0, AL_EXT(%sp), %d7, 5f)
	bra.w	atok
5:	moveq	#0,%d0
	/* one texel for all of it: the steps put by, and back */
aflat:
	movem.l	%d3-%d5,-(%sp)
	moveq	#0,%d3
	moveq	#0,%d4
	moveq	#0,%d5
	swap	%d0
	move.l	%d0,%d2
	clr.w	%d2
	mulu.w	%d6,%d0
	swap	%d1
	moveq	#0,%d7
	move.w	%d1,%d7
	add.l	%d7,%d0
	clr.w	%d1
6:	PIXEL
	cmp.l	%a4,%a2
	bne.s	6b
	movem.l	(%sp)+,%d3-%d5
	bra.w	anext

/*
 * tt_flatspans (pspan, colours): a surface in one colour (d_flat,
 * r_ent_tt.c), which is two of the palette's, the high byte's and the low
 * byte's, on alternate pixels of a row and the other way about on the next:
 * between them they are nearer the texture's average than either.
 */
	.balign	16
	.globl	tt_flatspans
tt_flatspans:
	movem.l	%d2-%d5/%a2-%a3,-(%sp)
	move.l	28(%sp),%a0
	move.l	32(%sp),%d2
	move.w	%d2,%d3			/* the two, for a pixel where u + v is */
	swap	%d3			/* even (d3) and odd (d4) */
	move.w	%d2,%d3
	move.l	%d3,%d4
	rol.l	#8,%d4
	move.l	d_worldrows,%a2
	move.l	d_viewbuffer,%a3
1:	move.l	SPAN_V(%a0),%d0
	move.l	(%a2,%d0.l*4),%a1
	add.l	%a3,%a1
	move.l	SPAN_U(%a0),%d1
	add.l	%d1,%a1
	add.l	%d1,%d0
	move.l	%d3,%d5
	btst	#0,%d0
	beq.s	2f
	move.l	%d4,%d5
2:	move.l	SPAN_COUNT(%a0),%d1
	/* a byte to an even address, a word to a long's, longs, and the rest */
	move.l	%a1,%d0
	btst	#0,%d0
	beq.s	3f
	rol.l	#8,%d5
	move.b	%d5,(%a1)+
	subq.l	#1,%d1
	beq.s	8f
	addq.l	#1,%d0
3:	btst	#1,%d0
	beq.s	4f
	cmp.l	#2,%d1
	blt.s	6f
	move.w	%d5,(%a1)+
	subq.l	#2,%d1
4:	move.l	%d1,%d0
	lsr.l	#2,%d0
	beq.s	6f
	subq.l	#1,%d0
5:	move.l	%d5,(%a1)+
	dbra	%d0,5b
6:	btst	#1,%d1
	beq.s	7f
	move.w	%d5,(%a1)+
7:	btst	#0,%d1
	beq.s	8f
	rol.l	#8,%d5
	move.b	%d5,(%a1)
8:	move.l	SPAN_NEXT(%a0),%a0
	tst.l	%a0
	bne.s	1b
	movem.l	(%sp)+,%d2-%d5/%a2-%a3
	rts

/* 2^24 / n, rounded down, for n 1 to 159 */
	.even
recip24:
	.long	0
	.long	16777216, 8388608, 5592405, 4194304, 3355443, 2796202, 2396745, 2097152
	.long	1864135, 1677721, 1525201, 1398101, 1290555, 1198372, 1118481, 1048576
	.long	986895, 932067, 883011, 838860, 798915, 762600, 729444, 699050
	.long	671088, 645277, 621378, 599186, 578524, 559240, 541200, 524288
	.long	508400, 493447, 479349, 466033, 453438, 441505, 430185, 419430
	.long	409200, 399457, 390167, 381300, 372827, 364722, 356962, 349525
	.long	342392, 335544, 328965, 322638, 316551, 310689, 305040, 299593
	.long	294337, 289262, 284359, 279620, 275036, 270600, 266305, 262144
	.long	258111, 254200, 250406, 246723, 243148, 239674, 236298, 233016
	.long	229824, 226719, 223696, 220752, 217885, 215092, 212369, 209715
	.long	207126, 204600, 202135, 199728, 197379, 195083, 192841, 190650
	.long	188508, 186413, 184365, 182361, 180400, 178481, 176602, 174762
	.long	172960, 171196, 169466, 167772, 166111, 164482, 162885, 161319
	.long	159783, 158275, 156796, 155344, 153919, 152520, 151146, 149796
	.long	148470, 147168, 145888, 144631, 143395, 142179, 140985, 139810
	.long	138654, 137518, 136400, 135300, 134217, 133152, 132104, 131072
	.long	130055, 129055, 128070, 127100, 126144, 125203, 124275, 123361
	.long	122461, 121574, 120699, 119837, 118987, 118149, 117323, 116508
	.long	115704, 114912, 114130, 113359, 112598, 111848, 111107, 110376
	.long	109655, 108942, 108240, 107546, 106861, 106184, 105517

#endif
