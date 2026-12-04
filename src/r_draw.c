/*
 * Copyright (C) 2026 Neil Rackett (the TTQUAKE changes)
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
/*
Copyright (C) 1996-1997 Id Software, Inc.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/

// r_draw.c

#include "quakedef.h"
#include "r_local.h"
#include "d_local.h"	// FIXME: shouldn't need to include this

#define MAXLEFTCLIPEDGES		100

// !!! if these are changed, they must be changed in asm_draw.h too !!!
#define FULLY_CLIPPED_CACHED	0x80000000
#define FRAMECOUNT_MASK			0x7FFFFFFF

unsigned int	cacheoffset;

int			c_faceclip;					// number of faces clipped

zpointdesc_t	r_zpointdesc;

polydesc_t		r_polydesc;



clipplane_t	*entity_clipplanes;
clipplane_t	view_clipplanes[4];
clipplane_t	world_clipplanes[16];

medge_t			*r_pedge;

qboolean		r_leftclipped, r_rightclipped;
static qboolean	makeleftedge, makerightedge;
qboolean		r_nearzionly;

int		sintable[SIN_BUFFER_SIZE];
int		intsintable[SIN_BUFFER_SIZE];

mvertex_t	r_leftenter, r_leftexit;
mvertex_t	r_rightenter, r_rightexit;

typedef struct
{
	float	u,v;
	int		ceilv;
} evert_t;

int				r_emitted;
float			r_nearzi;
float			r_u1, r_v1, r_lzi1;
int				r_ceilv1;

qboolean	r_lastvertvalid;


#ifdef TTQUAKE
/*
================
TTQUAKE: R_EmitEdge and R_ClipEdge, in fixed point

Each vertex is transformed and projected once a frame (once for each brush
model's transform), not once for each edge it ends: its place in view
space and its projection are kept in it, good while its stamp is
r_vertstamp, which R_TransformFrustum moves on.

All in integers, as the 68882 takes tens of clocks for each float
operation, and a vertex took it fifty. A vertex is kept in eighths of a
unit (Mod_VertFixed: those of the shareware levels are, but for one in
twenty or so, which moves by at most a sixteenth). Its place relative to
the eye goes through the view's rows in 1.12, three 32-bit multiplies a
row, to view space in 2^-15 units, with the eye's own sub-eighth added
afterwards; the rows being unit vectors, a row's sum is no more than the
vertex's distance, so nothing overflows within the 8192 units a level
spans. u, v and 1/z are then a 64/32 divide each.

In view space the frustum's planes are screenedge's, through the eye, so
a distance to one is a dot product with the view position, of two terms
(the side planes' normals have no y, the top and bottom's no x), in 64
bits; it is worked out only for an edge that is clipped. A vertex made
by a clip is a point between two in view space, the fraction in 8.24,
projected the same way, and not kept.
================
*/
int		r_vertstamp = 1;
float	r_viewedge[4][3];

#define NEAR_CLIP_T	328				// NEAR_CLIP in 2^-15 units

static int	r_fixstamp;				// the stamp the rest were made for
static int	r_imat[3][3];			// vright, vup and vpn in 1.12
static int	r_iorg[3];				// modelorg in eighths, rounded down
static int	r_tbase[3];				// the rest of it, in view space
static int	r_iviewedge[4][3];		// r_viewedge in 1.14
static int	r_xs20, r_ys16;			// xscale in 12.20, yscale in 16.16
static int	r_xc20, r_yc16;			// xcenter and ycenter likewise
static int	r_umin20, r_umax20;		// u's and v's bounds
static int	r_vmin16, r_vmax16;

static int R_FixRound (float f)
{
	return (int)(f >= 0 ? f + 0.5f : f - 0.5f);
}

static void __attribute__((noinline)) R_FixSetup (void)
{
	int		i, j;
	float	f[3];
	float	*rows[3];

	rows[0] = vright;
	rows[1] = vup;
	rows[2] = vpn;
	for (i=0 ; i<3 ; i++)
	{
		r_iorg[i] = (int)floor (modelorg[i] * 8);
		f[i] = modelorg[i] * 8 - r_iorg[i];
	}
	for (i=0 ; i<3 ; i++)
	{
		for (j=0 ; j<3 ; j++)
			r_imat[i][j] = R_FixRound (rows[i][j] * 4096);
		r_tbase[i] = -R_FixRound ((f[0] * rows[i][0] + f[1] * rows[i][1] +
				f[2] * rows[i][2]) * 4096);
	}
	for (i=0 ; i<4 ; i++)
		for (j=0 ; j<3 ; j++)
			r_iviewedge[i][j] = R_FixRound (r_viewedge[i][j] * 16384);
	r_xs20 = R_FixRound (xscale * 0x100000);
	r_ys16 = R_FixRound (yscale * 0x10000);
	r_xc20 = R_FixRound (xcenter * 0x100000);
	r_yc16 = R_FixRound (ycenter * 0x10000);
	r_umin20 = R_FixRound (r_refdef.fvrectx_adj * 0x100000);
	r_umax20 = R_FixRound (r_refdef.fvrectright_adj * 0x100000);
	r_vmin16 = R_FixRound (r_refdef.fvrecty_adj * 0x10000);
	r_vmax16 = R_FixRound (r_refdef.fvrectbottom_adj * 0x10000);
	r_fixstamp = r_vertstamp;
}

/* hi:lo / d, as 32 bits, kept within them where it overflows */
static inline int R_Div64 (int hi, unsigned lo, int d)
{
	__asm__ ("divs.l %3,%1:%0\n\t"
			 "bvc.s 1f\n\t"
			 "move.l #0x7fffffff,%0\n\t"
			 "eor.l %3,%1\n\t"
			 "bpl.s 1f\n\t"
			 "not.l %0\n"
			 "1:"
			 : "=d" (lo), "=d" (hi) : "0" (lo), "d" (d), "1" (hi) : "cc");
	return lo;
}

/* a * b / d from the 64-bit product */
static inline int R_MulDiv (int a, int b, int d)
{
	long long	p = (long long)a * b;

	return R_Div64 ((int)(p >> 32), (unsigned)p, d);
}

/* the distance from plane i of view_clipplanes, in view space, worked out
 * once a frame */
static void __attribute__((noinline)) R_VDistSet (mvertex_t *pv, int i)
{
	long long	d;

	pv->dmask |= 1 << i;
	if (i < 2)
		d = (long long)r_iviewedge[i][0] * pv->t[0] +
			(long long)r_iviewedge[i][2] * pv->t[2];
	else
		d = (long long)r_iviewedge[i][1] * pv->t[1] +
			(long long)r_iviewedge[i][2] * pv->t[2];
	pv->d[i] = (int)(d >> 14);
}

static inline int R_VDist (mvertex_t *pv, int i)
{
	if (!(pv->dmask & (1 << i)))
		R_VDistSet (pv, i);
	return pv->d[i];
}

/* u, v, 1/z and the first scan line, from t */
static void R_ProjectT (mvertex_t *pv)
{
	int		z, u, v;

	z = pv->t[2];
	if (z < NEAR_CLIP_T)
		z = NEAR_CLIP_T;

	u = r_xc20 + R_MulDiv (pv->t[0], r_xs20, z);
	if (u < r_umin20)
		u = r_umin20;
	if (u > r_umax20)
		u = r_umax20;

	v = r_yc16 - R_MulDiv (pv->t[1], r_ys16, z);
	if (v < r_vmin16)
		v = r_vmin16;
	if (v > r_vmax16)
		v = r_vmax16;

	pv->u20 = u;
	pv->v16 = v;
	pv->ceilv = (v + 0xFFFF) >> 16;
	pv->izi = R_Div64 (1 << 7, 0, z);		// 2^39 / z: 1/z * 2^24
	pv->dmask = 0;
	pv->stamp = r_vertstamp;
}

void R_ProjectVert (mvertex_t *pv)		// r_draw_tt.S calls it too
{
	int		x, y, z;

	if (r_fixstamp != r_vertstamp)
		R_FixSetup ();
	x = pv->ipos[0] - r_iorg[0];
	y = pv->ipos[1] - r_iorg[1];
	z = pv->ipos[2] - r_iorg[2];
	pv->t[0] = x*r_imat[0][0] + y*r_imat[0][1] + z*r_imat[0][2] + r_tbase[0];
	pv->t[1] = x*r_imat[1][0] + y*r_imat[1][1] + z*r_imat[1][2] + r_tbase[1];
	pv->t[2] = x*r_imat[2][0] + y*r_imat[2][1] + z*r_imat[2][2] + r_tbase[2];
	R_ProjectT (pv);
}

/* a float's bits as an int: r_nearzi and an edge's nearzi hold 1/z * 2^24
 * so (and a positive float's bits order as the floats do) */
#define FBITS(f)	(*(int *)&(f))

/* (a << 16) / b, kept within 2^30 either way */
static inline int R_DivFix16 (int a, int b)
{
	int		hi = a >> 16, lo = a << 16;

	__asm__ ("divs.l %3,%1:%0\n\t"
			 "bvc.s 1f\n\t"
			 "eor.l %3,%1\n\t"
			 "move.l #0x3fffffff,%0\n\t"
			 "tst.l %1\n\t"
			 "bpl.s 2f\n\t"
			 "neg.l %0\n\t"
			 "bra.s 2f\n"
			 "1:\tcmp.l #0x3fffffff,%0\n\t"
			 "ble.s 3f\n\t"
			 "move.l #0x3fffffff,%0\n\t"
			 "bra.s 2f\n"
			 "3:\tcmp.l #-0x3fffffff,%0\n\t"
			 "bge.s 2f\n\t"
			 "move.l #-0x3fffffff,%0\n"
			 "2:"
			 : "=d" (lo), "=d" (hi) : "0" (lo), "d" (b), "1" (hi) : "cc");
	return lo;
}

/* (a * b) >> 16, from the 64-bit product */
static inline int R_MulFix16 (int a, int b)
{
	int		hi;

	__asm__ ("muls.l %3,%1:%0\n\t"
			 "move.w %1,%0\n\t"
			 "swap %0"
			 : "=d" (a), "=d" (hi) : "0" (a), "d" (b) : "cc");
	return a;
}

/*
================
R_EmitEdge

In fixed point: u in 12.20 and v in 16.16, as the vertices keep them
================
*/
void R_EmitEdge (mvertex_t *pv0, mvertex_t *pv1)
{
	edge_t	*edge, *pcheck;
	int		u_check, u, u_step, du, dv, vfrac;
	int		v, v2, ceilv0, ceilv1;
	int		izi0;
	int		side;

	ceilv0 = pv0->ceilv;
	ceilv1 = pv1->ceilv;

	izi0 = pv0->izi;
	if (pv1->izi > izi0)
		izi0 = pv1->izi;

	if (izi0 > FBITS (r_nearzi))	// for mipmap finding
		FBITS (r_nearzi) = izi0;

// for right edges, all we want is the effect on 1/z
	if (r_nearzionly)
		return;

	r_emitted = 1;

// create the edge
	if (ceilv0 == ceilv1)
	{
	// we cache unclipped horizontal edges as fully clipped
		if (cacheoffset != 0x7FFFFFFF)
		{
			cacheoffset = FULLY_CLIPPED_CACHED |
					(r_framecount & FRAMECOUNT_MASK);
		}

		return;		// horizontal edge
	}

	side = ceilv0 > ceilv1;

	edge = edge_p++;

	edge->owner = r_pedge;

	FBITS (edge->nearzi) = izi0;

	if (side == 0)
	{
	// trailing edge (go from p1 to p2)
		v = ceilv0;
		v2 = ceilv1 - 1;

		edge->surfs[0] = surface_p - surfaces;
		edge->surfs[1] = 0;

		du = pv1->u20 - pv0->u20;
		dv = pv1->v16 - pv0->v16;
		vfrac = (v << 16) - pv0->v16;
		u = pv0->u20;
	}
	else
	{
	// leading edge (go from p2 to p1)
		v2 = ceilv0 - 1;
		v = ceilv1;

		edge->surfs[0] = 0;
		edge->surfs[1] = surface_p - surfaces;

		du = pv0->u20 - pv1->u20;
		dv = pv0->v16 - pv1->v16;
		vfrac = (v << 16) - pv1->v16;
		u = pv1->u20;
	}

	u_step = R_DivFix16 (du, dv);
	u += R_MulFix16 (vfrac, u_step) + 0xFFFFF;
	edge->u_step = u_step;

// we need to do this to avoid stepping off the edges if a very nearly
// horizontal edge is less than epsilon above a scan, and numeric error causes
// it to incorrectly extend to the scan, and the extension of the line goes off
// the edge of the screen
	if (u < r_refdef.vrect_x_adj_shift20)
		u = r_refdef.vrect_x_adj_shift20;
	if (u > r_refdef.vrectright_adj_shift20)
		u = r_refdef.vrectright_adj_shift20;
	edge->u = u;

//
// sort the edge in normally
//
	u_check = u;
	if (edge->surfs[0])
		u_check++;	// sort trailers after leaders

	if (!newedges[v] || newedges[v]->u >= u_check)
	{
		edge->next = newedges[v];
		newedges[v] = edge;
	}
	else
	{
		pcheck = newedges[v];
		while (pcheck->next && pcheck->next->u < u_check)
			pcheck = pcheck->next;
		edge->next = pcheck->next;
		pcheck->next = edge;
	}

	edge->nextremove = removeedges[v2];
	removeedges[v2] = edge;
}

/* where the edge from pv0 to pv1 crosses plane i, in view space: the
 * fraction of the way in 8.24 */
static void R_ClipVert (mvertex_t *pv0, mvertex_t *pv1, int i, mvertex_t *out)
{
	int		d0 = pv0->d[i], f, k;

	f = R_Div64 (d0 >> 8, (unsigned)d0 << 24, d0 - pv1->d[i]);
	for (k=0 ; k<3 ; k++)
		out->t[k] = pv0->t[k] +
				(int)(((long long)(pv1->t[k] - pv0->t[k]) * f) >> 24);
	R_ProjectT (out);
}

/*
================
R_ClipEdge

both vertices up to date
================
*/
static void R_ClipEdgeT (mvertex_t *pv0, mvertex_t *pv1, clipplane_t *clip)
{
	int			i, d0, d1;
	mvertex_t	clipvert;

	if (clip)
	{
		do
		{
			i = clip->index;	// not clip - view_clipplanes: a divide by 24
			d0 = R_VDist (pv0, i);
			d1 = R_VDist (pv1, i);

			if (d0 >= 0)
			{
			// point 0 is unclipped
				if (d1 >= 0)
				{
				// both points are unclipped
					continue;
				}

			// only point 1 is clipped

			// we don't cache clipped edges
				cacheoffset = 0x7FFFFFFF;

				R_ClipVert (pv0, pv1, i, &clipvert);

				if (clip->leftedge)
				{
					r_leftclipped = true;
					r_leftexit = clipvert;
				}
				else if (clip->rightedge)
				{
					r_rightclipped = true;
					r_rightexit = clipvert;
				}

				R_ClipEdgeT (pv0, &clipvert, clip->next);
				return;
			}
			else
			{
			// point 0 is clipped
				if (d1 < 0)
				{
				// both points are clipped
				// we do cache fully clipped edges
					if (!r_leftclipped)
						cacheoffset = FULLY_CLIPPED_CACHED |
								(r_framecount & FRAMECOUNT_MASK);
					return;
				}

			// only point 0 is clipped
				r_lastvertvalid = false;

			// we don't cache partially clipped edges
				cacheoffset = 0x7FFFFFFF;

				R_ClipVert (pv0, pv1, i, &clipvert);

				if (clip->leftedge)
				{
					r_leftclipped = true;
					r_leftenter = clipvert;
				}
				else if (clip->rightedge)
				{
					r_rightclipped = true;
					r_rightenter = clipvert;
				}

				R_ClipEdgeT (&clipvert, pv1, clip->next);
				return;
			}
		} while ((clip = clip->next) != NULL);
	}

// add the edge
	R_EmitEdge (pv0, pv1);
}

void R_ClipEdge (mvertex_t *pv0, mvertex_t *pv1, clipplane_t *clip)
{
	if (pv0->stamp != r_vertstamp)
		R_ProjectVert (pv0);
	if (pv1->stamp != r_vertstamp)
		R_ProjectVert (pv1);
	R_ClipEdgeT (pv0, pv1, clip);
}

#else	// !TTQUAKE
#if	!id386

/*
================
R_EmitEdge
================
*/
void R_EmitEdge (mvertex_t *pv0, mvertex_t *pv1)
{
	edge_t	*edge, *pcheck;
	int		u_check;
	float	u, u_step;
	vec3_t	local, transformed;
	float	*world;
	int		v, v2, ceilv0;
	float	scale, lzi0, u0, v0;
	int		side;

	if (r_lastvertvalid)
	{
		u0 = r_u1;
		v0 = r_v1;
		lzi0 = r_lzi1;
		ceilv0 = r_ceilv1;
	}
	else
	{
		world = &pv0->position[0];
	
	// transform and project
		VectorSubtract (world, modelorg, local);
		TransformVector (local, transformed);
	
		if (transformed[2] < NEAR_CLIP)
			transformed[2] = NEAR_CLIP;
	
		lzi0 = 1.0 / transformed[2];
	
	// FIXME: build x/yscale into transform?
		scale = xscale * lzi0;
		u0 = (xcenter + scale*transformed[0]);
		if (u0 < r_refdef.fvrectx_adj)
			u0 = r_refdef.fvrectx_adj;
		if (u0 > r_refdef.fvrectright_adj)
			u0 = r_refdef.fvrectright_adj;
	
		scale = yscale * lzi0;
		v0 = (ycenter - scale*transformed[1]);
		if (v0 < r_refdef.fvrecty_adj)
			v0 = r_refdef.fvrecty_adj;
		if (v0 > r_refdef.fvrectbottom_adj)
			v0 = r_refdef.fvrectbottom_adj;
	
		ceilv0 = (int) ceil(v0);
	}

	world = &pv1->position[0];

// transform and project
	VectorSubtract (world, modelorg, local);
	TransformVector (local, transformed);

	if (transformed[2] < NEAR_CLIP)
		transformed[2] = NEAR_CLIP;

	r_lzi1 = 1.0 / transformed[2];

	scale = xscale * r_lzi1;
	r_u1 = (xcenter + scale*transformed[0]);
	if (r_u1 < r_refdef.fvrectx_adj)
		r_u1 = r_refdef.fvrectx_adj;
	if (r_u1 > r_refdef.fvrectright_adj)
		r_u1 = r_refdef.fvrectright_adj;

	scale = yscale * r_lzi1;
	r_v1 = (ycenter - scale*transformed[1]);
	if (r_v1 < r_refdef.fvrecty_adj)
		r_v1 = r_refdef.fvrecty_adj;
	if (r_v1 > r_refdef.fvrectbottom_adj)
		r_v1 = r_refdef.fvrectbottom_adj;

	if (r_lzi1 > lzi0)
		lzi0 = r_lzi1;

	if (lzi0 > r_nearzi)	// for mipmap finding
		r_nearzi = lzi0;

// for right edges, all we want is the effect on 1/z
	if (r_nearzionly)
		return;

	r_emitted = 1;

	r_ceilv1 = (int) ceil(r_v1);


// create the edge
	if (ceilv0 == r_ceilv1)
	{
	// we cache unclipped horizontal edges as fully clipped
		if (cacheoffset != 0x7FFFFFFF)
		{
			cacheoffset = FULLY_CLIPPED_CACHED |
					(r_framecount & FRAMECOUNT_MASK);
		}

		return;		// horizontal edge
	}

	side = ceilv0 > r_ceilv1;

	edge = edge_p++;

	edge->owner = r_pedge;

	edge->nearzi = lzi0;

	if (side == 0)
	{
	// trailing edge (go from p1 to p2)
		v = ceilv0;
		v2 = r_ceilv1 - 1;

		edge->surfs[0] = surface_p - surfaces;
		edge->surfs[1] = 0;

		u_step = ((r_u1 - u0) / (r_v1 - v0));
		u = u0 + ((float)v - v0) * u_step;
	}
	else
	{
	// leading edge (go from p2 to p1)
		v2 = ceilv0 - 1;
		v = r_ceilv1;

		edge->surfs[0] = 0;
		edge->surfs[1] = surface_p - surfaces;

		u_step = ((u0 - r_u1) / (v0 - r_v1));
		u = r_u1 + ((float)v - r_v1) * u_step;
	}

	edge->u_step = u_step*0x100000;
	edge->u = u*0x100000 + 0xFFFFF;

// we need to do this to avoid stepping off the edges if a very nearly
// horizontal edge is less than epsilon above a scan, and numeric error causes
// it to incorrectly extend to the scan, and the extension of the line goes off
// the edge of the screen
// FIXME: is this actually needed?
	if (edge->u < r_refdef.vrect_x_adj_shift20)
		edge->u = r_refdef.vrect_x_adj_shift20;
	if (edge->u > r_refdef.vrectright_adj_shift20)
		edge->u = r_refdef.vrectright_adj_shift20;

//
// sort the edge in normally
//
	u_check = edge->u;
	if (edge->surfs[0])
		u_check++;	// sort trailers after leaders

	if (!newedges[v] || newedges[v]->u >= u_check)
	{
		edge->next = newedges[v];
		newedges[v] = edge;
	}
	else
	{
		pcheck = newedges[v];
		while (pcheck->next && pcheck->next->u < u_check)
			pcheck = pcheck->next;
		edge->next = pcheck->next;
		pcheck->next = edge;
	}

	edge->nextremove = removeedges[v2];
	removeedges[v2] = edge;
}


/*
================
R_ClipEdge
================
*/
void R_ClipEdge (mvertex_t *pv0, mvertex_t *pv1, clipplane_t *clip)
{
	float		d0, d1, f;
	mvertex_t	clipvert;

	if (clip)
	{
		do
		{
			d0 = DotProduct (pv0->position, clip->normal) - clip->dist;
			d1 = DotProduct (pv1->position, clip->normal) - clip->dist;

			if (d0 >= 0)
			{
			// point 0 is unclipped
				if (d1 >= 0)
				{
				// both points are unclipped
					continue;
				}

			// only point 1 is clipped

			// we don't cache clipped edges
				cacheoffset = 0x7FFFFFFF;

				f = d0 / (d0 - d1);
				clipvert.position[0] = pv0->position[0] +
						f * (pv1->position[0] - pv0->position[0]);
				clipvert.position[1] = pv0->position[1] +
						f * (pv1->position[1] - pv0->position[1]);
				clipvert.position[2] = pv0->position[2] +
						f * (pv1->position[2] - pv0->position[2]);

				if (clip->leftedge)
				{
					r_leftclipped = true;
					r_leftexit = clipvert;
				}
				else if (clip->rightedge)
				{
					r_rightclipped = true;
					r_rightexit = clipvert;
				}

				R_ClipEdge (pv0, &clipvert, clip->next);
				return;
			}
			else
			{
			// point 0 is clipped
				if (d1 < 0)
				{
				// both points are clipped
				// we do cache fully clipped edges
					if (!r_leftclipped)
						cacheoffset = FULLY_CLIPPED_CACHED |
								(r_framecount & FRAMECOUNT_MASK);
					return;
				}

			// only point 0 is clipped
				r_lastvertvalid = false;

			// we don't cache partially clipped edges
				cacheoffset = 0x7FFFFFFF;

				f = d0 / (d0 - d1);
				clipvert.position[0] = pv0->position[0] +
						f * (pv1->position[0] - pv0->position[0]);
				clipvert.position[1] = pv0->position[1] +
						f * (pv1->position[1] - pv0->position[1]);
				clipvert.position[2] = pv0->position[2] +
						f * (pv1->position[2] - pv0->position[2]);

				if (clip->leftedge)
				{
					r_leftclipped = true;
					r_leftenter = clipvert;
				}
				else if (clip->rightedge)
				{
					r_rightclipped = true;
					r_rightenter = clipvert;
				}

				R_ClipEdge (&clipvert, pv1, clip->next);
				return;
			}
		} while ((clip = clip->next) != NULL);
	}

// add the edge
	R_EmitEdge (pv0, pv1);
}

#endif	// !id386
#endif	// TTQUAKE


/*
================
R_EmitCachedEdge
================
*/
void R_EmitCachedEdge (void)
{
	edge_t		*pedge_t;

	pedge_t = (edge_t *)((unsigned long)r_edges + r_pedge->cachededgeoffset);

	if (!pedge_t->surfs[0])
		pedge_t->surfs[0] = surface_p - surfaces;
	else
		pedge_t->surfs[1] = surface_p - surfaces;

#ifdef TTQUAKE
	if (FBITS (pedge_t->nearzi) > FBITS (r_nearzi))	// for mipmap finding
#else
	if (pedge_t->nearzi > r_nearzi)	// for mipmap finding
#endif
		r_nearzi = pedge_t->nearzi;

	r_emitted = 1;
}


/*
================
R_RenderFace
================
*/
#ifdef TTQUAKE
/*
================
R_SurfaceZi

surface_p's 1/z across the screen, from its plane's, worked out once a
frame (once for each brush model's transform) for all the surfaces on the
plane. Apart, so that R_RenderFace doesn't save the FPU's registers.
================
*/
static void __attribute__((noinline)) R_PlaneZi (mplane_t *pplane, surf_t *s)
{
	vec3_t		p_normal;
	float		distinv;

	if (pplane->stamp != r_vertstamp)
	{
		TransformVector (pplane->normal, p_normal);
		distinv = 1.0 / (pplane->dist - DotProduct (modelorg, pplane->normal));

		pplane->zistepu = p_normal[0] * xscaleinv * distinv;
		pplane->zistepv = -p_normal[1] * yscaleinv * distinv;
		pplane->ziorigin = p_normal[2] * distinv -
				xcenter * pplane->zistepu -
				ycenter * pplane->zistepv;
		pplane->stamp = r_vertstamp;
	}
	s->d_zistepu = pplane->zistepu;
	s->d_zistepv = pplane->zistepv;
	s->d_ziorigin = pplane->ziorigin;
	s->zilater = 0;
}

/* a brush model's surface: now, as it is sorted by its 1/z, and its
 * transform is gone after; a world surface's: when it is needed, under the
 * world's transform, which is back by then (most are never drawn) */
static inline void R_SurfaceZi (mplane_t *pplane)
{
	if (insubmodel)
		R_PlaneZi (pplane, surface_p);
	else
		surface_p->zilater = 1;
}

void R_SurfZiNow (surf_t *s)
{
	R_PlaneZi (((msurface_t *)s->data)->plane, s);
}
#endif

#if defined(TTQUAKE) && !defined(TT_CFACE)
#include <stddef.h>

void R_FaceEdges (int *psurfedges, int numedges, medge_t *pedges,
		mvertex_t *pverts, int surfnum, int umin, int umax);

// the layouts r_draw_tt.S knows
_Static_assert (sizeof (mvertex_t) == 76 && offsetof (mvertex_t, stamp) == 24
		&& offsetof (mvertex_t, u20) == 40 && offsetof (mvertex_t, v16) == 44
		&& offsetof (mvertex_t, ceilv) == 48 && offsetof (mvertex_t, izi) == 52,
		"mvertex_t");
_Static_assert (sizeof (medge_t) == 8
		&& offsetof (medge_t, cachededgeoffset) == 4, "medge_t");
_Static_assert (sizeof (edge_t) == 32 && offsetof (edge_t, u_step) == 4
		&& offsetof (edge_t, next) == 12 && offsetof (edge_t, surfs) == 16
		&& offsetof (edge_t, nextremove) == 20 && offsetof (edge_t, nearzi) == 24
		&& offsetof (edge_t, owner) == 28, "edge_t");
#endif

void R_RenderFace (msurface_t *fa, int clipflags)
{
	int			i, lindex;
	unsigned	mask;
	mplane_t	*pplane;
	float		distinv;
	vec3_t		p_normal;
	medge_t		*pedges, tedge;
	clipplane_t	*pclip;

// skip out if no more surfs
	if ((surface_p) >= surf_max)
	{
		r_outofsurfaces++;
		return;
	}

// ditto if not enough edges left, or switch to auxedges if possible
	if ((edge_p + fa->numedges + 4) >= edge_max)
	{
		r_outofedges += fa->numedges;
		return;
	}

	c_faceclip++;

// set up clip planes
	pclip = NULL;

	for (i=3, mask = 0x08 ; i>=0 ; i--, mask >>= 1)
	{
		if (clipflags & mask)
		{
			view_clipplanes[i].next = pclip;
			pclip = &view_clipplanes[i];
		}
	}

// push the edges through
	r_emitted = 0;
	r_nearzi = 0;
	r_nearzionly = false;
	makeleftedge = makerightedge = false;
#ifdef TTQUAKE
	// TTQUAKE: the model's tables, the surface's number and the frame's
	// held in locals, and a cached edge taken up here, not in a call
	{
		int			*psurfedges, numedges, framecount, surfnum;
		mvertex_t	*pverts;
		medge_t		*pedge;
		edge_t		*pcached;
		unsigned	off;
		qboolean	sub;

		pedges = currententity->model->edges;
		psurfedges = currententity->model->surfedges + fa->firstedge;
		pverts = r_pcurrentvertbase;
		numedges = fa->numedges;
		framecount = r_framecount;
		surfnum = surface_p - surfaces;
		sub = insubmodel;

#ifndef TT_CFACE
		// a world face inside the view, which no edge of needs clipping,
		// takes r_draw_tt.S's loop: two edges in three in E1M1
		if (!pclip && !sub)
			R_FaceEdges (psurfedges, numedges, pedges, pverts, surfnum,
					r_refdef.vrect_x_adj_shift20,
					r_refdef.vrectright_adj_shift20);
		else
#endif
		for (i=0 ; i<numedges ; i++)
		{
			mvertex_t	*pv0, *pv1;

			lindex = psurfedges[i];
			pedge = &pedges[lindex > 0 ? lindex : -lindex];

		// if the edge is cached, we can just reuse the edge
			if (!sub)
			{
				off = pedge->cachededgeoffset;
				if (off & FULLY_CLIPPED_CACHED)
				{
					if ((off & FRAMECOUNT_MASK) == framecount)
						continue;
				}
				else if ((unsigned long)edge_p - (unsigned long)r_edges > off &&
						 (pcached = (edge_t *)((byte *)r_edges + off))->owner == pedge)
				{
					if (!pcached->surfs[0])
						pcached->surfs[0] = surfnum;
					else
						pcached->surfs[1] = surfnum;
					if (FBITS (pcached->nearzi) > FBITS (r_nearzi))	// for mipmap finding
						r_nearzi = pcached->nearzi;
					r_emitted = 1;
					continue;
				}
			}

		// the vertices only now: the cached edges don't need them
			if (lindex > 0)
			{
				pv0 = &pverts[pedge->v[0]];
				pv1 = &pverts[pedge->v[1]];
			}
			else
			{
				pv0 = &pverts[pedge->v[1]];
				pv1 = &pverts[pedge->v[0]];
			}

		// assume it's cacheable
			r_pedge = pedge;
			cacheoffset = (byte *)edge_p - (byte *)r_edges;
			r_leftclipped = r_rightclipped = false;
			R_ClipEdge (pv0, pv1, pclip);
			pedge->cachededgeoffset = cacheoffset;

			if (r_leftclipped)
				makeleftedge = true;
			if (r_rightclipped)
				makerightedge = true;
		}
	}
#else
	pedges = currententity->model->edges;
	r_lastvertvalid = false;

	for (i=0 ; i<fa->numedges ; i++)
	{
		lindex = currententity->model->surfedges[fa->firstedge + i];

		if (lindex > 0)
		{
			r_pedge = &pedges[lindex];

		// if the edge is cached, we can just reuse the edge
			if (!insubmodel)
			{
				if (r_pedge->cachededgeoffset & FULLY_CLIPPED_CACHED)
				{
					if ((r_pedge->cachededgeoffset & FRAMECOUNT_MASK) ==
						r_framecount)
					{
						r_lastvertvalid = false;
						continue;
					}
				}
				else
				{
					if ((((unsigned long)edge_p - (unsigned long)r_edges) >
						 r_pedge->cachededgeoffset) &&
						(((edge_t *)((unsigned long)r_edges +
						 r_pedge->cachededgeoffset))->owner == r_pedge))
					{
						R_EmitCachedEdge ();
						r_lastvertvalid = false;
						continue;
					}
				}
			}

		// assume it's cacheable
			cacheoffset = (byte *)edge_p - (byte *)r_edges;
			r_leftclipped = r_rightclipped = false;
			R_ClipEdge (&r_pcurrentvertbase[r_pedge->v[0]],
						&r_pcurrentvertbase[r_pedge->v[1]],
						pclip);
			r_pedge->cachededgeoffset = cacheoffset;

			if (r_leftclipped)
				makeleftedge = true;
			if (r_rightclipped)
				makerightedge = true;
			r_lastvertvalid = true;
		}
		else
		{
			lindex = -lindex;
			r_pedge = &pedges[lindex];
		// if the edge is cached, we can just reuse the edge
			if (!insubmodel)
			{
				if (r_pedge->cachededgeoffset & FULLY_CLIPPED_CACHED)
				{
					if ((r_pedge->cachededgeoffset & FRAMECOUNT_MASK) ==
						r_framecount)
					{
						r_lastvertvalid = false;
						continue;
					}
				}
				else
				{
				// it's cached if the cached edge is valid and is owned
				// by this medge_t
					if ((((unsigned long)edge_p - (unsigned long)r_edges) >
						 r_pedge->cachededgeoffset) &&
						(((edge_t *)((unsigned long)r_edges +
						 r_pedge->cachededgeoffset))->owner == r_pedge))
					{
						R_EmitCachedEdge ();
						r_lastvertvalid = false;
						continue;
					}
				}
			}

		// assume it's cacheable
			cacheoffset = (byte *)edge_p - (byte *)r_edges;
			r_leftclipped = r_rightclipped = false;
			R_ClipEdge (&r_pcurrentvertbase[r_pedge->v[1]],
						&r_pcurrentvertbase[r_pedge->v[0]],
						pclip);
			r_pedge->cachededgeoffset = cacheoffset;

			if (r_leftclipped)
				makeleftedge = true;
			if (r_rightclipped)
				makerightedge = true;
			r_lastvertvalid = true;
		}
	}

#endif

// if there was a clip off the left edge, add that edge too
// FIXME: faster to do in screen space?
// FIXME: share clipped edges?
	if (makeleftedge)
	{
		r_pedge = &tedge;
		r_lastvertvalid = false;
		R_ClipEdge (&r_leftexit, &r_leftenter, pclip->next);
	}

// if there was a clip off the right edge, get the right r_nearzi
	if (makerightedge)
	{
		r_pedge = &tedge;
		r_lastvertvalid = false;
		r_nearzionly = true;
		R_ClipEdge (&r_rightexit, &r_rightenter, view_clipplanes[1].next);
	}

// if no edges made it out, return without posting the surface
	if (!r_emitted)
		return;

	r_polycount++;

	surface_p->data = (void *)fa;
#ifdef TTQUAKE
	// r_nearzi's bits are an int, 1/z * 2^24 (R_ProjectT)
	surface_p->nearzi = FBITS (r_nearzi) * (1.0f / 16777216.0f);
#else
	surface_p->nearzi = r_nearzi;
#endif
	surface_p->flags = fa->flags;
	surface_p->insubmodel = insubmodel;
	surface_p->spanstate = 0;
	surface_p->entity = currententity;
	surface_p->key = r_currentkey++;
	surface_p->spans = NULL;

	pplane = fa->plane;
#ifdef TTQUAKE
	R_SurfaceZi (pplane);
#else
// FIXME: cache this?
	TransformVector (pplane->normal, p_normal);
// FIXME: cache this?
	distinv = 1.0 / (pplane->dist - DotProduct (modelorg, pplane->normal));

	surface_p->d_zistepu = p_normal[0] * xscaleinv * distinv;
	surface_p->d_zistepv = -p_normal[1] * yscaleinv * distinv;
	surface_p->d_ziorigin = p_normal[2] * distinv -
			xcenter * surface_p->d_zistepu -
			ycenter * surface_p->d_zistepv;
#endif

//JDC	VectorCopy (r_worldmodelorg, surface_p->modelorg);
	surface_p++;
}


/*
================
R_RenderBmodelFace
================
*/
void R_RenderBmodelFace (bedge_t *pedges, msurface_t *psurf)
{
	int			i;
	unsigned	mask;
	mplane_t	*pplane;
	float		distinv;
	vec3_t		p_normal;
	medge_t		tedge;
	clipplane_t	*pclip;

// skip out if no more surfs
	if (surface_p >= surf_max)
	{
		r_outofsurfaces++;
		return;
	}

// ditto if not enough edges left, or switch to auxedges if possible
	if ((edge_p + psurf->numedges + 4) >= edge_max)
	{
		r_outofedges += psurf->numedges;
		return;
	}

	c_faceclip++;

// this is a dummy to give the caching mechanism someplace to write to
	r_pedge = &tedge;

// set up clip planes
	pclip = NULL;

	for (i=3, mask = 0x08 ; i>=0 ; i--, mask >>= 1)
	{
		if (r_clipflags & mask)
		{
			view_clipplanes[i].next = pclip;
			pclip = &view_clipplanes[i];
		}
	}

// push the edges through
	r_emitted = 0;
	r_nearzi = 0;
	r_nearzionly = false;
	makeleftedge = makerightedge = false;
// FIXME: keep clipped bmodel edges in clockwise order so last vertex caching
// can be used?
	r_lastvertvalid = false;

	for ( ; pedges ; pedges = pedges->pnext)
	{
		r_leftclipped = r_rightclipped = false;
		R_ClipEdge (pedges->v[0], pedges->v[1], pclip);

		if (r_leftclipped)
			makeleftedge = true;
		if (r_rightclipped)
			makerightedge = true;
	}

// if there was a clip off the left edge, add that edge too
// FIXME: faster to do in screen space?
// FIXME: share clipped edges?
	if (makeleftedge)
	{
		r_pedge = &tedge;
		R_ClipEdge (&r_leftexit, &r_leftenter, pclip->next);
	}

// if there was a clip off the right edge, get the right r_nearzi
	if (makerightedge)
	{
		r_pedge = &tedge;
		r_nearzionly = true;
		R_ClipEdge (&r_rightexit, &r_rightenter, view_clipplanes[1].next);
	}

// if no edges made it out, return without posting the surface
	if (!r_emitted)
		return;

	r_polycount++;

	surface_p->data = (void *)psurf;
#ifdef TTQUAKE
	// r_nearzi's bits are an int, 1/z * 2^24 (R_ProjectT)
	surface_p->nearzi = FBITS (r_nearzi) * (1.0f / 16777216.0f);
#else
	surface_p->nearzi = r_nearzi;
#endif
	surface_p->flags = psurf->flags;
	surface_p->insubmodel = true;
	surface_p->spanstate = 0;
	surface_p->entity = currententity;
	surface_p->key = r_currentbkey;
	surface_p->spans = NULL;

	pplane = psurf->plane;
#ifdef TTQUAKE
	R_SurfaceZi (pplane);
#else
// FIXME: cache this?
	TransformVector (pplane->normal, p_normal);
// FIXME: cache this?
	distinv = 1.0 / (pplane->dist - DotProduct (modelorg, pplane->normal));

	surface_p->d_zistepu = p_normal[0] * xscaleinv * distinv;
	surface_p->d_zistepv = -p_normal[1] * yscaleinv * distinv;
	surface_p->d_ziorigin = p_normal[2] * distinv -
			xcenter * surface_p->d_zistepu -
			ycenter * surface_p->d_zistepv;
#endif

//JDC	VectorCopy (r_worldmodelorg, surface_p->modelorg);
	surface_p++;
}


/*
================
R_RenderPoly
================
*/
void R_RenderPoly (msurface_t *fa, int clipflags)
{
	int			i, lindex, lnumverts, s_axis, t_axis;
	float		dist, lastdist, lzi, scale, u, v, frac;
	unsigned	mask;
	vec3_t		local, transformed;
	clipplane_t	*pclip;
	medge_t		*pedges;
	mplane_t	*pplane;
	mvertex_t	verts[2][100];	//FIXME: do real number
	polyvert_t	pverts[100];	//FIXME: do real number, safely
	int			vertpage, newverts, newpage, lastvert;
	qboolean	visible;

// FIXME: clean this up and make it faster
// FIXME: guard against running out of vertices

	s_axis = t_axis = 0;	// keep compiler happy

// set up clip planes
	pclip = NULL;

	for (i=3, mask = 0x08 ; i>=0 ; i--, mask >>= 1)
	{
		if (clipflags & mask)
		{
			view_clipplanes[i].next = pclip;
			pclip = &view_clipplanes[i];
		}
	}

// reconstruct the polygon
// FIXME: these should be precalculated and loaded off disk
	pedges = currententity->model->edges;
	lnumverts = fa->numedges;
	vertpage = 0;

	for (i=0 ; i<lnumverts ; i++)
	{
		lindex = currententity->model->surfedges[fa->firstedge + i];

		if (lindex > 0)
		{
			r_pedge = &pedges[lindex];
			verts[0][i] = r_pcurrentvertbase[r_pedge->v[0]];
		}
		else
		{
			r_pedge = &pedges[-lindex];
			verts[0][i] = r_pcurrentvertbase[r_pedge->v[1]];
		}
	}

// clip the polygon, done if not visible
	while (pclip)
	{
		lastvert = lnumverts - 1;
		lastdist = DotProduct (verts[vertpage][lastvert].position,
							   pclip->normal) - pclip->dist;

		visible = false;
		newverts = 0;
		newpage = vertpage ^ 1;

		for (i=0 ; i<lnumverts ; i++)
		{
			dist = DotProduct (verts[vertpage][i].position, pclip->normal) -
					pclip->dist;

			if ((lastdist > 0) != (dist > 0))
			{
				frac = dist / (dist - lastdist);
				verts[newpage][newverts].position[0] =
						verts[vertpage][i].position[0] +
						((verts[vertpage][lastvert].position[0] -
						  verts[vertpage][i].position[0]) * frac);
				verts[newpage][newverts].position[1] =
						verts[vertpage][i].position[1] +
						((verts[vertpage][lastvert].position[1] -
						  verts[vertpage][i].position[1]) * frac);
				verts[newpage][newverts].position[2] =
						verts[vertpage][i].position[2] +
						((verts[vertpage][lastvert].position[2] -
						  verts[vertpage][i].position[2]) * frac);
				newverts++;
			}

			if (dist >= 0)
			{
				verts[newpage][newverts] = verts[vertpage][i];
				newverts++;
				visible = true;
			}

			lastvert = i;
			lastdist = dist;
		}

		if (!visible || (newverts < 3))
			return;

		lnumverts = newverts;
		vertpage ^= 1;
		pclip = pclip->next;
	}

// transform and project, remembering the z values at the vertices and
// r_nearzi, and extract the s and t coordinates at the vertices
	pplane = fa->plane;
	switch (pplane->type)
	{
	case PLANE_X:
	case PLANE_ANYX:
		s_axis = 1;
		t_axis = 2;
		break;
	case PLANE_Y:
	case PLANE_ANYY:
		s_axis = 0;
		t_axis = 2;
		break;
	case PLANE_Z:
	case PLANE_ANYZ:
		s_axis = 0;
		t_axis = 1;
		break;
	}

	r_nearzi = 0;

	for (i=0 ; i<lnumverts ; i++)
	{
	// transform and project
		VectorSubtract (verts[vertpage][i].position, modelorg, local);
		TransformVector (local, transformed);

		if (transformed[2] < NEAR_CLIP)
			transformed[2] = NEAR_CLIP;

		lzi = 1.0 / transformed[2];

		if (lzi > r_nearzi)	// for mipmap finding
			r_nearzi = lzi;

	// FIXME: build x/yscale into transform?
		scale = xscale * lzi;
		u = (xcenter + scale*transformed[0]);
		if (u < r_refdef.fvrectx_adj)
			u = r_refdef.fvrectx_adj;
		if (u > r_refdef.fvrectright_adj)
			u = r_refdef.fvrectright_adj;

		scale = yscale * lzi;
		v = (ycenter - scale*transformed[1]);
		if (v < r_refdef.fvrecty_adj)
			v = r_refdef.fvrecty_adj;
		if (v > r_refdef.fvrectbottom_adj)
			v = r_refdef.fvrectbottom_adj;

		pverts[i].u = u;
		pverts[i].v = v;
		pverts[i].zi = lzi;
		pverts[i].s = verts[vertpage][i].position[s_axis];
		pverts[i].t = verts[vertpage][i].position[t_axis];
	}

// build the polygon descriptor, including fa, r_nearzi, and u, v, s, t, and z
// for each vertex
	r_polydesc.numverts = lnumverts;
	r_polydesc.nearzi = r_nearzi;
	r_polydesc.pcurrentface = fa;
	r_polydesc.pverts = pverts;

// draw the polygon
	D_DrawPoly ();
}


/*
================
R_ZDrawSubmodelPolys
================
*/
void R_ZDrawSubmodelPolys (model_t *pmodel)
{
	int			i, numsurfaces;
	msurface_t	*psurf;
	float		dot;
	mplane_t	*pplane;

	psurf = &pmodel->surfaces[pmodel->firstmodelsurface];
	numsurfaces = pmodel->nummodelsurfaces;

	for (i=0 ; i<numsurfaces ; i++, psurf++)
	{
	// find which side of the node we are on
		pplane = psurf->plane;

		dot = DotProduct (modelorg, pplane->normal) - pplane->dist;

	// draw the polygon
		if (((psurf->flags & SURF_PLANEBACK) && (dot < -BACKFACE_EPSILON)) ||
			(!(psurf->flags & SURF_PLANEBACK) && (dot > BACKFACE_EPSILON)))
		{
		// FIXME: use bounding-box-based frustum clipping info?
			R_RenderPoly (psurf, 15);
		}
	}
}

