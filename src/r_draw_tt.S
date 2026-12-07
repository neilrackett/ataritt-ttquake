/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Based on id Software's r_draw.c (R_RenderFace, R_EmitEdge):
 * Copyright (C) 1996-1997 Id Software, Inc.
 * GPL-2.0-or-later.
 */

/*
 * R_FaceEdges for the 68030: the edges of a world face that lies wholly
 * inside the view, for R_RenderFace, which takes it when the face has no
 * clip planes (about two edges in three). An edge already made this frame
 * gets the face's surface as its second; one cached as off the screen or
 * level (the frame's count with the top bit) is passed over; any other has
 * its vertices projected (R_ProjectVert, in C, once a frame each) and is
 * made, as R_EmitEdge makes it, or cached as level. In C each edge went
 * through R_ClipEdge, R_ClipEdgeT and R_EmitEdge, with r_nearzi, edge_p and
 * the rest in memory, and missed the instruction cache after each call;
 * here they stay in registers. A face to clip, and a brush model's, take
 * the C.
 *
 * Built unless TT_CFACE asks for the C instead (to compare).
 */

#ifndef TT_CFACE

/* mvertex_t, 76 bytes (r_draw.c checks) */
#define V_STAMP		24
#define V_U20		40
#define V_V16		44
#define V_CEILV		48
#define V_IZI		52

/* medge_t, 8 bytes */
#define M_CACHE		4

/* edge_t, 32 bytes */
#define E_U			0
#define E_USTEP		4
#define E_NEXT		12
#define E_SURF0		16
#define E_SURF1		18
#define E_NEXTREMOVE	20
#define E_NEARZI	24
#define E_OWNER		28

/* the arguments, past the saved registers and the return */
#define A_SURFEDGES	48
#define A_NUMEDGES	52
#define A_EDGES		56
#define A_VERTS		60
#define A_SURFNUM	64
#define A_UMIN		68
#define A_UMAX		72

/*
 * registers:
 *   a2 the face's surfedges   a3 the model's edges   a4 its vertices
 *   a5 edge_p                 a6 the frame's count, top bit set
 *   d3 the edge (medge_t)     d4 r_edges, but for u in R_EmitEdge's part
 *   d5 r_nearzi's bits        d6 the surface's number, and in bit 31
 *   d7 edges left                whether any edge was emitted
 */

/* r *= 76, the size of a vertex (d1 is used) */
#define VX(r) \
	lsl.l	#2,r				; \
	move.l	r,%d1				; \
	lsl.l	#4,r				; \
	add.l	%d1,r				; \
	add.l	%d1,%d1				; \
	add.l	%d1,r

/* the vertex at reg projected, if it isn't this frame */
#define PROJECT(reg) \
	move.l	r_vertstamp,%d0			; \
	cmp.l	V_STAMP(reg),%d0		; \
	beq.s	9f				; \
	movem.l	%a0-%a1,-(%sp)			; \
	move.l	reg,-(%sp)			; \
	jsr	R_ProjectVert			; \
	addq.l	#4,%sp				; \
	movem.l	(%sp)+,%a0-%a1			; \
9:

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
	.globl	R_FaceEdges
R_FaceEdges:
	movem.l	%d2-%d7/%a2-%a6,-(%sp)
	move.l	A_SURFEDGES(%sp),%a2
	move.l	A_NUMEDGES(%sp),%d7
	ble	fe_done
	move.l	A_EDGES(%sp),%a3
	move.l	A_VERTS(%sp),%a4
	move.l	A_SURFNUM(%sp),%d6
	move.l	edge_p,%a5
	move.l	r_nearzi,%d5
	move.l	r_edges,%d4
	move.l	r_framecount,%d0
	bset	#31,%d0
	move.l	%d0,%a6

fe_loop:
	/* the edge, and its vertices in order: the first in d2's top half */
	move.l	(%a2)+,%d0
	ble.s	fe_back
	lea	(%a3,%d0.l*8),%a0
	move.l	(%a0),%d2
	bra.s	fe_cached
fe_back:
	neg.l	%d0
	lea	(%a3,%d0.l*8),%a0
	move.l	(%a0),%d2
	swap	%d2

fe_cached:
	move.l	M_CACHE(%a0),%d1
	bpl.s	fe_made
	/* cached as off the screen or level: this frame's is passed over */
	cmp.l	%a6,%d1
	beq	fe_next
	bra.s	fe_uncached
fe_made:
	/* made this frame (below edge_p), and still this edge's */
	move.l	%a5,%d0
	sub.l	%d4,%d0
	cmp.l	%d1,%d0
	bls.s	fe_uncached
	move.l	%d4,%a1
	add.l	%d1,%a1
	cmp.l	E_OWNER(%a1),%a0
	bne.s	fe_uncached
	tst.w	E_SURF0(%a1)
	bne.s	1f
	move.w	%d6,E_SURF0(%a1)
	bra.s	2f
1:	move.w	%d6,E_SURF1(%a1)
2:	move.l	E_NEARZI(%a1),%d0		/* for mipmap finding */
	cmp.l	%d5,%d0
	ble.s	3f
	move.l	%d0,%d5
3:	bset	#31,%d6
	bra	fe_next

fe_uncached:
	move.l	%a0,%d3
	moveq	#0,%d0
	move.w	%d2,%d0
	VX(%d0)
	lea	(%a4,%d0.l),%a1			/* pv1 */
	swap	%d2
	moveq	#0,%d0
	move.w	%d2,%d0
	VX(%d0)
	lea	(%a4,%d0.l),%a0			/* pv0 */
	PROJECT(%a0)
	PROJECT(%a1)

	/* R_EmitEdge: the nearer 1/z, for mipmap finding */
	move.l	V_IZI(%a0),%d1
	move.l	V_IZI(%a1),%d0
	cmp.l	%d1,%d0
	ble.s	1f
	move.l	%d0,%d1
1:	cmp.l	%d5,%d1
	ble.s	2f
	move.l	%d1,%d5
2:	bset	#31,%d6
	move.l	V_CEILV(%a0),%d0
	move.l	V_CEILV(%a1),%d2
	cmp.l	%d0,%d2
	bne.s	fe_slanted
	/* level: cached as fully clipped */
	move.l	%d3,%a0
	move.l	%a6,M_CACHE(%a0)
	bra	fe_next

fe_slanted:
	move.l	%d3,E_OWNER(%a5)
	move.l	%d1,E_NEARZI(%a5)
	cmp.l	%d0,%d2
	blt.s	fe_leading
	/* trailing (p1 below p0): v from ceilv0 to ceilv1 - 1 */
	move.w	%d6,E_SURF0(%a5)
	clr.w	E_SURF1(%a5)
	subq.l	#1,%d2
	move.l	%d2,-(%sp)			/* v2 */
	move.l	V_U20(%a1),%d1
	move.l	V_U20(%a0),%d4			/* u */
	sub.l	%d4,%d1				/* du */
	move.l	V_V16(%a1),%d2
	move.l	V_V16(%a0),%a0
	sub.l	%a0,%d2				/* dv */
	move.l	%d0,%a1				/* v */
	bra.s	fe_slope
fe_leading:
	/* leading (p0 below p1): v from ceilv1 to ceilv0 - 1 */
	clr.w	E_SURF0(%a5)
	move.w	%d6,E_SURF1(%a5)
	subq.l	#1,%d0
	move.l	%d0,-(%sp)			/* v2 */
	move.l	V_U20(%a0),%d1
	move.l	V_U20(%a1),%d4			/* u */
	sub.l	%d4,%d1				/* du */
	move.l	%d2,%d0				/* v */
	move.l	V_V16(%a0),%d2
	move.l	V_V16(%a1),%a0
	sub.l	%a0,%d2				/* dv */
	move.l	%d0,%a1

fe_slope:
	/* vfrac: the first scan line's distance below the start, in a0 */
	move.l	%a1,%d0
	swap	%d0
	clr.w	%d0
	sub.l	%a0,%d0
	move.l	%d0,%a0
	/* u_step = (du << 16) / dv, kept within 2^30 either way (R_DivFix16) */
	move.l	%d1,%d0
	swap	%d0
	ext.l	%d0
	swap	%d1
	clr.w	%d1
	divs.l	%d2,%d0:%d1
	bvc.s	1f
	eor.l	%d2,%d0
	move.l	#0x3fffffff,%d1
	tst.l	%d0
	bpl.s	2f
	neg.l	%d1
	bra.s	2f
1:	cmp.l	#0x3fffffff,%d1
	ble.s	3f
	move.l	#0x3fffffff,%d1
	bra.s	2f
3:	cmp.l	#-0x3fffffff,%d1
	bge.s	2f
	move.l	#-0x3fffffff,%d1
2:	move.l	%d1,E_USTEP(%a5)
	/* u += vfrac * u_step >> 16, rounded up (TT_MulFix16) */
	move.l	%a0,%d0
	muls.l	%d1,%d2:%d0
	move.w	%d2,%d0
	swap	%d0
	add.l	%d0,%d4
	add.l	#0xFFFFF,%d4
	/* not off the view's sides, from a nearly level edge (v2 is pushed) */
	cmp.l	A_UMIN+4(%sp),%d4
	bge.s	4f
	move.l	A_UMIN+4(%sp),%d4
4:	cmp.l	A_UMAX+4(%sp),%d4
	ble.s	5f
	move.l	A_UMAX+4(%sp),%d4
5:	move.l	%d4,E_U(%a5)

	/* sorted into newedges[v], trailers after leaders */
	tst.w	E_SURF0(%a5)
	beq.s	6f
	addq.l	#1,%d4
6:	move.l	%a1,%d0
	lea	newedges,%a1
	lea	(%a1,%d0.l*4),%a1
	move.l	(%a1),%a0
	tst.l	%a0
	beq.s	fe_head
	cmp.l	E_U(%a0),%d4
	ble.s	fe_head
fe_walk:
	move.l	E_NEXT(%a0),%a1
	tst.l	%a1
	beq.s	fe_link
	cmp.l	E_U(%a1),%d4
	ble.s	fe_link
	move.l	%a1,%a0
	bra.s	fe_walk
fe_link:
	move.l	%a1,E_NEXT(%a5)
	move.l	%a5,E_NEXT(%a0)
	bra.s	fe_remove
fe_head:
	move.l	%a0,E_NEXT(%a5)
	move.l	%a5,(%a1)
fe_remove:
	/* and onto removeedges[v2] */
	move.l	(%sp)+,%d0
	lea	removeedges,%a0
	lea	(%a0,%d0.l*4),%a0
	move.l	(%a0),E_NEXTREMOVE(%a5)
	move.l	%a5,(%a0)
	/* the edge is cached as made, at its offset */
	move.l	r_edges,%d4
	move.l	%d3,%a0
	move.l	%a5,%d0
	sub.l	%d4,%d0
	move.l	%d0,M_CACHE(%a0)
	lea	32(%a5),%a5

fe_next:
	subq.l	#1,%d7
	bne	fe_loop

	move.l	%a5,edge_p
	move.l	%d5,r_nearzi
	tst.l	%d6
	bpl.s	fe_done
	moveq	#1,%d0
	move.l	%d0,r_emitted
fe_done:
	movem.l	(%sp)+,%d2-%d7/%a2-%a6
	rts

#endif
