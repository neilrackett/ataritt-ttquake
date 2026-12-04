/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Based on id Software's r_edge.c (R_GenerateSpans, R_LeadingEdge,
 * R_TrailingEdge, R_CleanupSpan):
 * Copyright (C) 1996-1997 Id Software, Inc.
 * GPL-2.0-or-later.
 */

/*
 * R_GenerateSpans for the 68030: a scan line's spans, from the edges that
 * cross it, left to right. Each leading edge puts its surface into the
 * stack of active surfaces, in order of their keys (front first), and a
 * trailing edge takes it out; whenever the surface on top changes, the one
 * that was there gets a span up to here. id's C called a function for each
 * edge, and kept span_p and the rest in memory; here they stay in
 * registers. r_bmodelactive, which nothing reads, is not kept.
 *
 * Two brush models' surfaces in the same leaf (equal keys) are ordered by
 * their 1/z, R_BmodelInFront's float test in r_edge.c.
 *
 * Built unless TT_CEDGE asks for id's C instead (to compare).
 */

#ifndef TT_CEDGE

/* edge_t */
#define E_U			0
#define E_PREV		8
#define E_NEXT		12
#define E_SURF0		16
#define E_SURF1		18

/* surf_t, 64 bytes */
#define S_NEXT		0
#define S_PREV		4
#define S_SPANS		8
#define S_KEY		12
#define S_LASTU		16
#define S_SPANSTATE	20
#define S_INSUB		40

/* espan_t, 16 bytes */
#define SP_U		0
#define SP_V		4
#define SP_COUNT	8
#define SP_NEXT		12

/*
 * registers:
 *   a0 edge            a1 surfaces (surfaces[0])
 *   a2 span_p          a3 &edge_tail
 *   a4 scratch         a5 surf
 *   a6 surf2           d7 current_iv
 */

/* a span on the surface at reg from its last_u to d0 (u >> 20), if any */
#define EMIT(reg) \
	move.l	S_LASTU(reg),%d1		; \
	cmp.l	%d1,%d0				; \
	ble.s	9f				; \
	move.l	%d1,SP_U(%a2)			; \
	move.l	%d7,SP_V(%a2)			; \
	move.l	%d0,%d2				; \
	sub.l	%d1,%d2				; \
	move.l	%d2,SP_COUNT(%a2)		; \
	move.l	S_SPANS(reg),SP_NEXT(%a2)	; \
	move.l	%a2,S_SPANS(reg)		; \
	lea	16(%a2),%a2			; \
9:

/* d0 = the edge's u >> 20 */
#define IU \
	move.l	E_U(%a0),%d0			; \
	swap	%d0				; \
	ext.l	%d0				; \
	asr.l	#4,%d0

	.text
	/* on an instruction cache line of its own, TT_PAD bytes in, so that
	 * the code before doesn't move its loops across the lines (AGENTS.md) */
	.balign	16
#ifndef TT_PAD
#define TT_PAD	12
#endif
#if TT_PAD
	.skip	TT_PAD
#endif
	.even
	.globl	R_GenerateSpans
R_GenerateSpans:
	movem.l	%d2-%d7/%a2-%a6,-(%sp)
	move.l	surfaces,%a1
	lea	64(%a1),%a4			/* the background surface */
	move.l	%a4,S_NEXT(%a4)
	move.l	%a4,S_PREV(%a4)
	move.l	edge_head_u_shift20,S_LASTU(%a4)
	move.l	span_p,%a2
	move.l	current_iv,%d7
	lea	edge_tail,%a3
	move.l	edge_head+E_NEXT,%a0
	cmp.l	%a3,%a0
	beq	cleanup

edge:
	moveq	#0,%d0
	move.w	E_SURF0(%a0),%d0
	beq.s	leading

	/* a trailing edge: its surface goes away */
	lsl.l	#6,%d0
	lea	(%a1,%d0.l),%a5
	subq.l	#1,S_SPANSTATE(%a5)
	bne.s	trailed
	cmp.l	64(%a1),%a5
	bne.s	unlink
	/* it was on top: a span up to here, and the one below starts here */
	IU
	EMIT(%a5)
	move.l	S_NEXT(%a5),%a4
	move.l	%d0,S_LASTU(%a4)
unlink:
	move.l	S_NEXT(%a5),%a4
	move.l	S_PREV(%a5),%a6
	move.l	%a4,S_NEXT(%a6)
	move.l	%a6,S_PREV(%a4)
trailed:
	moveq	#0,%d0

leading:
	move.w	E_SURF1(%a0),%d0
	beq	next

	/* a leading edge: its surface comes in, if it isn't in already */
	lsl.l	#6,%d0
	lea	(%a1,%d0.l),%a5
	addq.l	#1,S_SPANSTATE(%a5)
	cmp.l	#1,S_SPANSTATE(%a5)
	bne	next
	move.l	64(%a1),%a6			/* the top surface */
	move.l	S_KEY(%a5),%d3
	cmp.l	S_KEY(%a6),%d3
	blt.s	newtop
	bne.s	search
	tst.l	S_INSUB(%a5)
	beq.s	search
	bsr	infront
	bne.s	newtop

search:
	/* below the top: find the first surface with a key at least its own */
	move.l	S_NEXT(%a6),%a6
	cmp.l	S_KEY(%a6),%d3
	bgt.s	search
	bne.s	insert
	tst.l	S_INSUB(%a5)
	beq.s	search
	bsr	infront
	beq.s	search
	bra.s	insert

newtop:
	/* on top: the surface it covers gets a span up to here */
	IU
	EMIT(%a6)
	move.l	%d0,S_LASTU(%a5)

insert:
	/* in before surf2 */
	move.l	S_PREV(%a6),%a4
	move.l	%a6,S_NEXT(%a5)
	move.l	%a4,S_PREV(%a5)
	move.l	%a5,S_NEXT(%a4)
	move.l	%a5,S_PREV(%a6)

next:
	move.l	E_NEXT(%a0),%a0
	cmp.l	%a3,%a0
	bne	edge

cleanup:
	/* the right of the screen: a span for what's on top, and every
	 * surface in the stack out of its span */
	move.l	64(%a1),%a5
	move.l	edge_tail_u_shift20,%d0
	EMIT(%a5)
	lea	64(%a1),%a4
1:	clr.l	S_SPANSTATE(%a5)
	move.l	S_NEXT(%a5),%a5
	cmp.l	%a4,%a5
	bne.s	1b

	move.l	%a2,span_p
	movem.l	(%sp)+,%d2-%d7/%a2-%a6
	rts

/* R_BmodelInFront (surf, surf2, edge), its answer in Z: ne when in front.
 * d0-d1/a0-a1 are the C function's to change, so a0 and a1 are kept. */
infront:
	movem.l	%a0-%a1,-(%sp)
	move.l	%a0,-(%sp)
	move.l	%a6,-(%sp)
	move.l	%a5,-(%sp)
	jsr	R_BmodelInFront
	lea	12(%sp),%sp
	movem.l	(%sp)+,%a0-%a1
	tst.l	%d0
	rts

#endif
