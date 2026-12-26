/*
 * Copyright (C) 2026 Neil Rackett (the TTQuake changes)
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
// r_alias.c: routines for setting up to draw alias models

#include "quakedef.h"
#include "r_local.h"
#include "d_local.h"	// FIXME: shouldn't be needed (is needed for patch
						// right now, but that should move)

#define LIGHT_MIN	5		// lowest light value we'll allow, to avoid the
							//  need for inner-loop light clamping

mtriangle_t		*ptriangles;
affinetridesc_t	r_affinetridesc;

void *			acolormap;	// FIXME: should go away

trivertx_t		*r_apverts;

// TODO: these probably will go away with optimized rasterization
mdl_t				*pmdl;
vec3_t				r_plightvec;
int					r_ambientlight;
float				r_shadelight;
aliashdr_t			*paliashdr;
finalvert_t			*pfinalverts;
auxvert_t			*pauxverts;
static float		ziscale;
static model_t		*pmodel;

static vec3_t		alias_forward, alias_right, alias_up;

static maliasskindesc_t	*pskindesc;

int				r_amodels_drawn;
int				a_skinwidth;
int				r_anumverts;

float	aliastransform[3][4];

typedef struct {
	int	index0;
	int	index1;
} aedge_t;

static aedge_t	aedges[12] = {
{0, 1}, {1, 2}, {2, 3}, {3, 0},
{4, 5}, {5, 6}, {6, 7}, {7, 4},
{0, 5}, {1, 4}, {2, 7}, {3, 6}
};

#define NUMVERTEXNORMALS	162

float	r_avertexnormals[NUMVERTEXNORMALS][3] = {
#include "anorms.h"
};

void R_AliasTransformAndProjectFinalVerts (finalvert_t *fv,
	stvert_t *pstverts);
void R_AliasSetUpTransform (int trivial_accept);
void R_AliasTransformVector (vec3_t in, vec3_t out);
void R_AliasTransformFinalVert (finalvert_t *fv, auxvert_t *av,
	trivertx_t *pverts, stvert_t *pstverts);
void R_AliasProjectFinalVert (finalvert_t *fv, auxvert_t *av);
#ifdef TTQUAKE
static void R_AliasPreparePointsFPU (void);

/* the entity whose transform aliastransform holds, unscaled, from
 * R_AliasCheckBBox: R_AliasDrawModel, which follows it, need not make it
 * again */
static entity_t	*alias_setent;

static int R_AliasFixedRows (float m[3][4], short c[3][3], int o[3]);

/* (2^31 << shift) / z, as a 64-bit divide */
static inline int R_AliasRecipZ (int shift, int z)
{
	int		hi, lo;

	if (shift)
	{
		hi = 1 << (shift - 1);
		lo = 0;
	}
	else
	{
		hi = 0;
		lo = 0x80000000;
	}
	__asm__ ("divs.l %2,%0:%1" : "+d" (hi), "+d" (lo) : "d" (z) : "cc");
	return lo;
}

/*
================
R_AliasCheckBBoxFixed

TTQuake: R_AliasCheckBBox's corners in fixed point, as R_AliasPreparePoints
does a model's vertices. A corner's place on the screen, divided in
integers, is within a pixel or so of id's, so each edge is tested with a
margin: a corner that may be past it keeps the model from being taken
whole (trivial_accept), and only corners surely past one side reject it.
Returns -1, for id's float test, if a corner is behind the near plane;
otherwise 0 for a model rejected, or 1 with trivial_accept set.
================
*/
#define BBOX_MARGIN	2

static aliascheck_t	bbox;		// where the last box was, for R_AliasCheck

static int R_AliasCheckBBoxFixed (maliasframedesc_t *pframedesc)
{
	float		m[3][4];
	short		c[3][3];
	int			o[3], shift, i, k, x, y, z, u, v, zc, minz;
	int			u0, u1, v0s, v1s;
	unsigned	maybe, sure, anyclip, allclip;
	trivertx_t	*mn = &pframedesc->bboxmin, *mx = &pframedesc->bboxmax;

	for (k=0 ; k<4 ; k++)
	{
		m[0][k] = aliastransform[0][k] * xscale + xcenter * aliastransform[2][k];
		m[1][k] = aliastransform[1][k] * yscale + ycenter * aliastransform[2][k];
		m[2][k] = aliastransform[2][k];
	}
	shift = R_AliasFixedRows (m, c, o);
	if (shift < 0)
		return -1;
	zc = ALIAS_Z_CLIP_PLANE << shift;
	anyclip = 0;
	allclip = ALIAS_XY_CLIP_MASK;
	minz = 0x7FFFFFFF;
	u0 = v0s = 0x7FFFFFFF;
	u1 = v1s = -0x7FFFFFFF;
	for (i=0 ; i<8 ; i++)
	{
		short	v0 = (i & 4) ? mx->v[0] : mn->v[0];
		short	v1 = (i & 2) ? mx->v[1] : mn->v[1];
		short	v2 = (i & 1) ? mx->v[2] : mn->v[2];

		z = c[2][0] * v0 + c[2][1] * v1 + c[2][2] * v2 + o[2];
		if (z < zc)
			return -1;
		if (z < minz)
			minz = z;
		x = c[0][0] * v0 + c[0][1] * v1 + c[0][2] * v2 + o[0];
		y = c[1][0] * v0 + c[1][1] * v1 + c[1][2] * v2 + o[1];
		u = x / z;
		v = y / z;
		if (u < u0)
			u0 = u;
		if (u > u1)
			u1 = u;
		if (v < v0s)
			v0s = v;
		if (v > v1s)
			v1s = v;
		maybe = sure = 0;
		if (u - BBOX_MARGIN < r_refdef.vrect.x)
			maybe |= ALIAS_LEFT_CLIP;
		if (u + BBOX_MARGIN < r_refdef.vrect.x)
			sure |= ALIAS_LEFT_CLIP;
		if (v - BBOX_MARGIN < r_refdef.vrect.y)
			maybe |= ALIAS_TOP_CLIP;
		if (v + BBOX_MARGIN < r_refdef.vrect.y)
			sure |= ALIAS_TOP_CLIP;
		if (u + BBOX_MARGIN > r_refdef.vrectright)
			maybe |= ALIAS_RIGHT_CLIP;
		if (u - BBOX_MARGIN > r_refdef.vrectright)
			sure |= ALIAS_RIGHT_CLIP;
		if (v + BBOX_MARGIN > r_refdef.vrectbottom)
			maybe |= ALIAS_BOTTOM_CLIP;
		if (v - BBOX_MARGIN > r_refdef.vrectbottom)
			sure |= ALIAS_BOTTOM_CLIP;
		anyclip |= maybe;
		allclip &= sure;
	}

	if (allclip)
		return 0;		// off one side

	// the pixels it covers, with the margin, and its nearest corner's 1/z
	// as the z buffer has it, with a little more for the rounding
	u0 -= BBOX_MARGIN;
	u1 += BBOX_MARGIN;
	v0s -= BBOX_MARGIN;
	v1s += BBOX_MARGIN;
	bbox.u0 = u0 < r_refdef.vrect.x ? r_refdef.vrect.x : u0;
	bbox.u1 = u1 >= r_refdef.vrectright ? r_refdef.vrectright - 1 : u1;
	bbox.v0 = v0s < r_refdef.vrect.y ? r_refdef.vrect.y : v0s;
	bbox.v1 = v1s >= r_refdef.vrectbottom ? r_refdef.vrectbottom - 1 : v1s;
	z = R_AliasRecipZ (shift, minz) >> 16;
	bbox.zi = z + (z >> 6) + 2;

	currententity->trivial_accept = !anyclip;
	if (currententity->trivial_accept)
	{
		if ((minz >> shift) > (r_aliastransition + (pmdl->size * r_resfudge)))
			currententity->trivial_accept |= 2;
	}
	return 1;
}
#endif


/*
================
R_AliasCheckBBox
================
*/
qboolean R_AliasCheckBBox (void)
{
	int					i, flags, frame, numv;
	aliashdr_t			*pahdr;
	float				zi, basepts[8][3], v0, v1, frac;
	finalvert_t			*pv0, *pv1, viewpts[16];
	auxvert_t			*pa0, *pa1, viewaux[16];
	maliasframedesc_t	*pframedesc;
	qboolean			zclipped, zfullyclipped;
	unsigned			anyclip, allclip;
	int					minz;
	
// expand, rotate, and translate points into worldspace

	currententity->trivial_accept = 0;
	pmodel = currententity->model;
	pahdr = Mod_Extradata (pmodel);
	pmdl = (mdl_t *)((byte *)pahdr + pahdr->model);

#ifdef TTQUAKE
	alias_setent = NULL;
	R_AliasSetUpTransform (0);
	alias_setent = currententity;
#else
	R_AliasSetUpTransform (0);
#endif

// construct the base bounding box for this frame
	frame = currententity->frame;
// TODO: don't repeat this check when drawing?
	if ((frame >= pmdl->numframes) || (frame < 0))
	{
		Con_DPrintf ("No such frame %d %s\n", frame,
				pmodel->name);
		frame = 0;
	}

	pframedesc = &pahdr->frames[frame];

#ifdef TTQUAKE
	i = R_AliasCheckBBoxFixed (pframedesc);
	if (i >= 0)
		return i;
#endif

// x worldspace coordinates
	basepts[0][0] = basepts[1][0] = basepts[2][0] = basepts[3][0] =
			(float)pframedesc->bboxmin.v[0];
	basepts[4][0] = basepts[5][0] = basepts[6][0] = basepts[7][0] =
			(float)pframedesc->bboxmax.v[0];

// y worldspace coordinates
	basepts[0][1] = basepts[3][1] = basepts[5][1] = basepts[6][1] =
			(float)pframedesc->bboxmin.v[1];
	basepts[1][1] = basepts[2][1] = basepts[4][1] = basepts[7][1] =
			(float)pframedesc->bboxmax.v[1];

// z worldspace coordinates
	basepts[0][2] = basepts[1][2] = basepts[4][2] = basepts[5][2] =
			(float)pframedesc->bboxmin.v[2];
	basepts[2][2] = basepts[3][2] = basepts[6][2] = basepts[7][2] =
			(float)pframedesc->bboxmax.v[2];

	zclipped = false;
	zfullyclipped = true;

	minz = 9999;
	for (i=0; i<8 ; i++)
	{
		R_AliasTransformVector  (&basepts[i][0], &viewaux[i].fv[0]);

		if (viewaux[i].fv[2] < ALIAS_Z_CLIP_PLANE)
		{
		// we must clip points that are closer than the near clip plane
			viewpts[i].flags = ALIAS_Z_CLIP;
			zclipped = true;
		}
		else
		{
			if (viewaux[i].fv[2] < minz)
				minz = viewaux[i].fv[2];
			viewpts[i].flags = 0;
			zfullyclipped = false;
		}
	}

	
	if (zfullyclipped)
	{
		return false;	// everything was near-z-clipped
	}

	numv = 8;

	if (zclipped)
	{
	// organize points by edges, use edges to get new points (possible trivial
	// reject)
		for (i=0 ; i<12 ; i++)
		{
		// edge endpoints
			pv0 = &viewpts[aedges[i].index0];
			pv1 = &viewpts[aedges[i].index1];
			pa0 = &viewaux[aedges[i].index0];
			pa1 = &viewaux[aedges[i].index1];

		// if one end is clipped and the other isn't, make a new point
			if (pv0->flags ^ pv1->flags)
			{
				frac = (ALIAS_Z_CLIP_PLANE - pa0->fv[2]) /
					   (pa1->fv[2] - pa0->fv[2]);
				viewaux[numv].fv[0] = pa0->fv[0] +
						(pa1->fv[0] - pa0->fv[0]) * frac;
				viewaux[numv].fv[1] = pa0->fv[1] +
						(pa1->fv[1] - pa0->fv[1]) * frac;
				viewaux[numv].fv[2] = ALIAS_Z_CLIP_PLANE;
				viewpts[numv].flags = 0;
				numv++;
			}
		}
	}

// project the vertices that remain after clipping
	anyclip = 0;
	allclip = ALIAS_XY_CLIP_MASK;

// TODO: probably should do this loop in ASM, especially if we use floats
	for (i=0 ; i<numv ; i++)
	{
	// we don't need to bother with vertices that were z-clipped
		if (viewpts[i].flags & ALIAS_Z_CLIP)
			continue;

		zi = 1.0 / viewaux[i].fv[2];

	// FIXME: do with chop mode in ASM, or convert to float
		v0 = (viewaux[i].fv[0] * xscale * zi) + xcenter;
		v1 = (viewaux[i].fv[1] * yscale * zi) + ycenter;

		flags = 0;

		if (v0 < r_refdef.fvrectx)
			flags |= ALIAS_LEFT_CLIP;
		if (v1 < r_refdef.fvrecty)
			flags |= ALIAS_TOP_CLIP;
		if (v0 > r_refdef.fvrectright)
			flags |= ALIAS_RIGHT_CLIP;
		if (v1 > r_refdef.fvrectbottom)
			flags |= ALIAS_BOTTOM_CLIP;

		anyclip |= flags;
		allclip &= flags;
	}

	if (allclip)
		return false;	// trivial reject off one side

	currententity->trivial_accept = !anyclip & !zclipped;

	if (currententity->trivial_accept)
	{
		if (minz > (r_aliastransition + (pmdl->size * r_resfudge)))
		{
			currententity->trivial_accept |= 2;
		}
	}

	return true;
}


#ifdef TTQUAKE
/*
================
R_AliasCheck

TTQuake: R_AliasCheckBBox for currententity ahead of its turn to be drawn,
with where it is on the screen (r_ent_tt.c); and R_AliasChecked, when its
turn comes, puts back what it left for R_AliasDrawModel
================
*/
void R_AliasCheck (aliascheck_t *c)
{
	// what id's float test, which gives no place, leaves
	bbox.u0 = r_refdef.vrect.x;
	bbox.u1 = r_refdef.vrectright - 1;
	bbox.v0 = r_refdef.vrect.y;
	bbox.v1 = r_refdef.vrectbottom - 1;
	bbox.zi = 0x7FFF;

	bbox.inview = R_AliasCheckBBox ();
	c->inview = bbox.inview;
	if (!c->inview)
		return;
	*c = bbox;
	memcpy (c->transform, aliastransform, sizeof (aliastransform));
	VectorCopy (alias_forward, c->forward);
	VectorCopy (alias_right, c->right);
	VectorCopy (alias_up, c->up);
}

void R_AliasChecked (aliascheck_t *c)
{
	memcpy (aliastransform, c->transform, sizeof (aliastransform));
	VectorCopy (c->forward, alias_forward);
	VectorCopy (c->right, alias_right);
	VectorCopy (c->up, alias_up);
	alias_setent = currententity;
}

/*
================
R_AliasGunSetup

TTQuake: the gun's transform, for r_ent_tt.c and then R_AliasDrawModel, and
a direction for its light that turns with it: down, away from the player and
a little to one side, in the model's frame
================
*/
void R_AliasGunSetup (vec3_t above)
{
	int		i;

	paliashdr = (aliashdr_t *)Mod_Extradata (currententity->model);
	pmdl = (mdl_t *)((byte *)paliashdr + paliashdr->model);
	alias_setent = NULL;
	R_AliasSetUpTransform (0);
	alias_setent = currententity;
	for (i=0 ; i<3 ; i++)
		above[i] = 0.5 * alias_forward[i] + 0.2 * alias_right[i] -
				0.84 * alias_up[i];
}
#endif


/*
================
R_AliasTransformVector
================
*/
void R_AliasTransformVector (vec3_t in, vec3_t out)
{
	out[0] = DotProduct(in, aliastransform[0]) + aliastransform[0][3];
	out[1] = DotProduct(in, aliastransform[1]) + aliastransform[1][3];
	out[2] = DotProduct(in, aliastransform[2]) + aliastransform[2][3];
}


/*
================
R_AliasPreparePoints

General clipped case

TTQuake: R_AliasPreparePointsFPU, which the fixed-point version (below)
falls back on for a model too big for it or with a vertex behind the near
plane
================
*/
#ifdef TTQUAKE
static void R_AliasPreparePointsFPU (void)
#else
void R_AliasPreparePoints (void)
#endif
{
	int			i;
	stvert_t	*pstverts;
	finalvert_t	*fv;
	auxvert_t	*av;
	mtriangle_t	*ptri;
	finalvert_t	*pfv[3];

	pstverts = (stvert_t *)((byte *)paliashdr + paliashdr->stverts);
	r_anumverts = pmdl->numverts;
 	fv = pfinalverts;
	av = pauxverts;

	for (i=0 ; i<r_anumverts ; i++, fv++, av++, r_apverts++, pstverts++)
	{
		R_AliasTransformFinalVert (fv, av, r_apverts, pstverts);
		if (av->fv[2] < ALIAS_Z_CLIP_PLANE)
			fv->flags |= ALIAS_Z_CLIP;
		else
		{
			 R_AliasProjectFinalVert (fv, av);

			if (fv->v[0] < r_refdef.aliasvrect.x)
				fv->flags |= ALIAS_LEFT_CLIP;
			if (fv->v[1] < r_refdef.aliasvrect.y)
				fv->flags |= ALIAS_TOP_CLIP;
			if (fv->v[0] > r_refdef.aliasvrectright)
				fv->flags |= ALIAS_RIGHT_CLIP;
			if (fv->v[1] > r_refdef.aliasvrectbottom)
				fv->flags |= ALIAS_BOTTOM_CLIP;	
		}
	}

//
// clip and draw all triangles
//
	r_affinetridesc.numtriangles = 1;

	ptri = (mtriangle_t *)((byte *)paliashdr + paliashdr->triangles);
	for (i=0 ; i<pmdl->numtris ; i++, ptri++)
	{
		pfv[0] = &pfinalverts[ptri->vertindex[0]];
		pfv[1] = &pfinalverts[ptri->vertindex[1]];
		pfv[2] = &pfinalverts[ptri->vertindex[2]];

		if ( pfv[0]->flags & pfv[1]->flags & pfv[2]->flags & (ALIAS_XY_CLIP_MASK | ALIAS_Z_CLIP) )
			continue;		// completely clipped
		
		if ( ! ( (pfv[0]->flags | pfv[1]->flags | pfv[2]->flags) &
			(ALIAS_XY_CLIP_MASK | ALIAS_Z_CLIP) ) )
		{	// totally unclipped
			r_affinetridesc.pfinalverts = pfinalverts;
			r_affinetridesc.ptriangles = ptri;
			D_PolysetDraw ();
		}
		else		
		{	// partially clipped
			R_AliasClipTriangle (ptri);
		}
	}
}


/*
================
R_AliasSetUpTransform
================
*/
void R_AliasSetUpTransform (int trivial_accept)
{
	int				i;
	float			rotationmatrix[3][4], t2matrix[3][4];
	static float	tmatrix[3][4];
	static float	viewmatrix[3][4];
	vec3_t			angles;

#ifdef TTQUAKE
	if (currententity == alias_setent)
	{
		alias_setent = NULL;
		goto scale;
	}
#endif

// TODO: should really be stored with the entity instead of being reconstructed
// TODO: should use a look-up table
// TODO: could cache lazily, stored in the entity

	angles[ROLL] = currententity->angles[ROLL];
	angles[PITCH] = -currententity->angles[PITCH];
	angles[YAW] = currententity->angles[YAW];
	AngleVectors (angles, alias_forward, alias_right, alias_up);

	tmatrix[0][0] = pmdl->scale[0];
	tmatrix[1][1] = pmdl->scale[1];
	tmatrix[2][2] = pmdl->scale[2];

	tmatrix[0][3] = pmdl->scale_origin[0];
	tmatrix[1][3] = pmdl->scale_origin[1];
	tmatrix[2][3] = pmdl->scale_origin[2];

// TODO: can do this with simple matrix rearrangement

	for (i=0 ; i<3 ; i++)
	{
		t2matrix[i][0] = alias_forward[i];
		t2matrix[i][1] = -alias_right[i];
		t2matrix[i][2] = alias_up[i];
	}

	t2matrix[0][3] = -modelorg[0];
	t2matrix[1][3] = -modelorg[1];
	t2matrix[2][3] = -modelorg[2];

// FIXME: can do more efficiently than full concatenation
#ifdef TTQUAKE
	// tmatrix only scales and moves
	for (i=0 ; i<3 ; i++)
	{
		rotationmatrix[i][0] = t2matrix[i][0] * pmdl->scale[0];
		rotationmatrix[i][1] = t2matrix[i][1] * pmdl->scale[1];
		rotationmatrix[i][2] = t2matrix[i][2] * pmdl->scale[2];
		rotationmatrix[i][3] = t2matrix[i][0] * pmdl->scale_origin[0] +
				t2matrix[i][1] * pmdl->scale_origin[1] +
				t2matrix[i][2] * pmdl->scale_origin[2] + t2matrix[i][3];
	}
#else
	R_ConcatTransforms (t2matrix, tmatrix, rotationmatrix);
#endif

// TODO: should be global, set when vright, etc., set
	VectorCopy (vright, viewmatrix[0]);
	VectorCopy (vup, viewmatrix[1]);
	VectorInverse (viewmatrix[1]);
	VectorCopy (vpn, viewmatrix[2]);

//	viewmatrix[0][3] = 0;
//	viewmatrix[1][3] = 0;
//	viewmatrix[2][3] = 0;

	R_ConcatTransforms (viewmatrix, rotationmatrix, aliastransform);

#ifdef TTQUAKE
scale:
#endif

// do the scaling up of x and y to screen coordinates as part of the transform
// for the unclipped case (it would mess up clipping in the clipped case).
// Also scale down z, so 1/z is scaled 31 bits for free, and scale down x and y
// correspondingly so the projected x and y come out right
// FIXME: make this work for clipped case too?
	if (trivial_accept)
	{
		for (i=0 ; i<4 ; i++)
		{
			aliastransform[0][i] *= aliasxscale *
					(1.0 / ((float)0x8000 * 0x10000));
			aliastransform[1][i] *= aliasyscale *
					(1.0 / ((float)0x8000 * 0x10000));
			aliastransform[2][i] *= 1.0 / ((float)0x8000 * 0x10000);

		}
	}
}


/*
================
R_AliasTransformFinalVert
================
*/
void R_AliasTransformFinalVert (finalvert_t *fv, auxvert_t *av,
	trivertx_t *pverts, stvert_t *pstverts)
{
	int		temp;
	float	lightcos, *plightnormal;

	av->fv[0] = DotProduct(pverts->v, aliastransform[0]) +
			aliastransform[0][3];
	av->fv[1] = DotProduct(pverts->v, aliastransform[1]) +
			aliastransform[1][3];
	av->fv[2] = DotProduct(pverts->v, aliastransform[2]) +
			aliastransform[2][3];

	fv->v[2] = pstverts->s;
	fv->v[3] = pstverts->t;

	fv->flags = pstverts->onseam;

// lighting
	plightnormal = r_avertexnormals[pverts->lightnormalindex];
	lightcos = DotProduct (plightnormal, r_plightvec);
	temp = r_ambientlight;

	if (lightcos < 0)
	{
		temp += (int)(r_shadelight * lightcos);

	// clamp; because we limited the minimum ambient and shading light, we
	// don't have to clamp low light, just bright
		if (temp < 0)
			temp = 0;
	}

	fv->v[4] = temp;
}


#ifdef TTQUAKE
/*
================
TTQuake: R_AliasTransformAndProjectFinalVerts with no FPU

A vertex is three bytes, so with the trivial-accept transform's rows
scaled into words, a row is three 16-bit multiplies. The screen's centre
is folded into the x and y rows, so x and y on the screen are each a
divide by z, and 1/z for the z buffer (2^31 / z, as id's) a 64-bit one.
The light is a dot product of words. A model too big for words in some
frame goes back to the FPU.
================
*/
static short	r_inormals[NUMVERTEXNORMALS][3];	// r_avertexnormals, 1.14
static qboolean	r_inormals_made;

static void R_AliasLightSetup (short *ilight, int *shadelight)
{
	int		i;

	if (!r_inormals_made)
	{
		for (i=0 ; i<NUMVERTEXNORMALS ; i++)
		{
			r_inormals[i][0] = r_avertexnormals[i][0] * 16384;
			r_inormals[i][1] = r_avertexnormals[i][1] * 16384;
			r_inormals[i][2] = r_avertexnormals[i][2] * 16384;
		}
		r_inormals_made = true;
	}
	ilight[0] = r_plightvec[0] * 16384;
	ilight[1] = r_plightvec[1] * 16384;
	ilight[2] = r_plightvec[2] * 16384;
	*shadelight = r_shadelight;
}

static inline int R_AliasLight (int index, short *ilight, int shadelight)
{
	short	*n = r_inormals[index];
	int		lightcos, temp;

	lightcos = n[0] * ilight[0] + n[1] * ilight[1] + n[2] * ilight[2];
	temp = r_ambientlight;
	if (lightcos < 0)
	{
		temp += (shadelight * (lightcos >> 14)) >> 14;
		if (temp < 0)
			temp = 0;
	}
	return temp;
}

static void R_AliasTransformAndProjectFinalVertsFPU (finalvert_t *fv, stvert_t *pstverts);

/*
the rows m in words c and longs o, scaled by 2^shift, as large as words
hold them; the shift, or -1 if they don't fit. The largest sizes, and the
largest shift that keeps them in words and longs, come from the floats'
bits: without its sign a float orders as an int does, and adding s to its
exponent multiplies it by 2^s.
*/
static int R_AliasFixedRows (float m[3][4], short c[3][3], int o[3])
{
	static float	wordmax = 32000, longmax = 1 << 30;
	int			i, j, b, big, off, shift;
	float		f;

	big = off = 0;
	for (i=0 ; i<3 ; i++)
	{
		for (j=0 ; j<3 ; j++)
			if ((b = TT_FBITS (m[i][j]) & 0x7fffffff) > big)
				big = b;
		if ((b = TT_FBITS (m[i][3]) & 0x7fffffff) > off)
			off = b;
	}
	// big * 2^shift < 32000 and off * 2^shift < 2^30
	shift = (TT_FBITS (wordmax) - big - 1) >> 23;
	if ((b = (TT_FBITS (longmax) - off - 1) >> 23) < shift)
		shift = b;
	if (shift > 16)
		shift = 16;
	if (shift < 0)
		return -1;
	b = (127 + shift) << 23;
	f = *(float *)&b;
	for (i=0 ; i<3 ; i++)
	{
		for (j=0 ; j<3 ; j++)
			c[i][j] = TT_FRound (m[i][j] * f);
		o[i] = TT_FRound (m[i][3] * f);
	}
	return shift;
}

void R_AliasTransformAndProjectFinalVerts (finalvert_t *fv, stvert_t *pstverts)
{
	int			i, j, shift, shadelight, x, y, z;
	short		c[3][3], ilight[3];
	int			o[3];
	float		m[3][4];
	trivertx_t	*pverts;

	// the rows in world units, the screen's centre in x's and y's
	for (i=0 ; i<3 ; i++)
		for (j=0 ; j<4 ; j++)
			m[i][j] = aliastransform[i][j] * ((float)0x8000 * 0x10000);
	for (j=0 ; j<4 ; j++)
	{
		m[0][j] += aliasxcenter * m[2][j];
		m[1][j] += aliasycenter * m[2][j];
	}
	shift = R_AliasFixedRows (m, c, o);
	if (shift < 0)
	{
		R_AliasTransformAndProjectFinalVertsFPU (fv, pstverts);
		return;
	}
	R_AliasLightSetup (ilight, &shadelight);

	pverts = r_apverts;
	for (i=0 ; i<r_anumverts ; i++, fv++, pverts++, pstverts++)
	{
		short	v0 = pverts->v[0], v1 = pverts->v[1], v2 = pverts->v[2];

		z = c[2][0] * v0 + c[2][1] * v1 + c[2][2] * v2 + o[2];
		if (z <= 0)
			z = 1;
		x = c[0][0] * v0 + c[0][1] * v1 + c[0][2] * v2 + o[0];
		y = c[1][0] * v0 + c[1][1] * v1 + c[1][2] * v2 + o[1];
		fv->v[0] = x / z;
		fv->v[1] = y / z;
		fv->v[5] = R_AliasRecipZ (shift, z);

		fv->v[2] = pstverts->s;
		fv->v[3] = pstverts->t;
		fv->flags = pstverts->onseam;
		fv->v[4] = R_AliasLight (pverts->lightnormalindex, ilight, shadelight);
	}
}

/*
================
R_AliasPreparePoints

TTQuake: the general clipped case with no FPU: each vertex as the
unclipped case does them, with the view's scale and centre folded into
the rows here (aliastransform is plain view space for this case), then
id's clip flags and triangles. A vertex behind the near plane is left to
id's float clipper, which needs each of its triangle's vertices in view
space (pauxverts): R_AliasAuxVert makes those for the triangles that need
them. The view model, close to the eye, nearly always has a few.
================
*/
static int	r_auxframe, r_auxstamp[MAXALIASVERTS];

static void __attribute__((noinline)) R_AliasAuxVert (trivertx_t *pverts,
	int i)
{
	auxvert_t	*av = &pauxverts[i];
	float		v0, v1, v2;

	if (r_auxstamp[i] == r_auxframe)
		return;
	r_auxstamp[i] = r_auxframe;
	v0 = pverts[i].v[0];
	v1 = pverts[i].v[1];
	v2 = pverts[i].v[2];
	av->fv[0] = v0 * aliastransform[0][0] + v1 * aliastransform[0][1] +
			v2 * aliastransform[0][2] + aliastransform[0][3];
	av->fv[1] = v0 * aliastransform[1][0] + v1 * aliastransform[1][1] +
			v2 * aliastransform[1][2] + aliastransform[1][3];
	av->fv[2] = v0 * aliastransform[2][0] + v1 * aliastransform[2][1] +
			v2 * aliastransform[2][2] + aliastransform[2][3];
}

void R_AliasPreparePoints (void)
{
	int			i, j, shift, shadelight, x, y, z, zclip, flags;
	short		c[3][3], ilight[3];
	int			o[3];
	float		m[3][4];
	stvert_t	*pstverts;
	finalvert_t	*fv;
	trivertx_t	*pverts;
	mtriangle_t	*ptri;
	finalvert_t	*pfv[3];
	qboolean	viewent;
	trivertx_t	*pbase;
	int			cmask;

	for (j=0 ; j<4 ; j++)
	{
		m[0][j] = aliastransform[0][j] * aliasxscale +
				aliasxcenter * aliastransform[2][j];
		m[1][j] = aliastransform[1][j] * aliasyscale +
				aliasycenter * aliastransform[2][j];
		m[2][j] = aliastransform[2][j];
	}
	shift = R_AliasFixedRows (m, c, o);
	if (shift < 0)
	{
		R_AliasPreparePointsFPU ();
		return;
	}
	zclip = ALIAS_Z_CLIP_PLANE << shift;
	r_auxframe++;
	viewent = currententity == &cl.viewent;		// its ziscale: 3 times
	R_AliasLightSetup (ilight, &shadelight);

	pstverts = (stvert_t *)((byte *)paliashdr + paliashdr->stverts);
	r_anumverts = pmdl->numverts;
	fv = pfinalverts;
	pverts = pbase = r_apverts;
	cmask = ALIAS_XY_CLIP_MASK;

	for (i=0 ; i<r_anumverts ; i++, fv++, pverts++, pstverts++)
	{
		short	v0 = pverts->v[0], v1 = pverts->v[1], v2 = pverts->v[2];

		z = c[2][0] * v0 + c[2][1] * v1 + c[2][2] * v2 + o[2];
		if (z < zclip)
		{
			// behind the near plane: for id's clipper
			fv->v[2] = pstverts->s;
			fv->v[3] = pstverts->t;
			fv->v[4] = R_AliasLight (pverts->lightnormalindex, ilight,
					shadelight);
			fv->flags = pstverts->onseam | ALIAS_Z_CLIP;
			cmask = ALIAS_XY_CLIP_MASK | ALIAS_Z_CLIP;
			continue;
		}
		x = c[0][0] * v0 + c[0][1] * v1 + c[0][2] * v2 + o[0];
		y = c[1][0] * v0 + c[1][1] * v1 + c[1][2] * v2 + o[1];
		fv->v[0] = x / z;
		fv->v[1] = y / z;
		fv->v[5] = R_AliasRecipZ (shift, z);
		if (viewent)
			fv->v[5] *= 3;

		fv->v[2] = pstverts->s;
		fv->v[3] = pstverts->t;
		fv->v[4] = R_AliasLight (pverts->lightnormalindex, ilight, shadelight);

		flags = pstverts->onseam;
		if (fv->v[0] < r_refdef.aliasvrect.x)
			flags |= ALIAS_LEFT_CLIP;
		if (fv->v[1] < r_refdef.aliasvrect.y)
			flags |= ALIAS_TOP_CLIP;
		if (fv->v[0] > r_refdef.aliasvrectright)
			flags |= ALIAS_RIGHT_CLIP;
		if (fv->v[1] > r_refdef.aliasvrectbottom)
			flags |= ALIAS_BOTTOM_CLIP;
		fv->flags = flags;
	}
	r_apverts = pverts;

//
// clip and draw all triangles
//
	r_affinetridesc.numtriangles = 1;

	ptri = (mtriangle_t *)((byte *)paliashdr + paliashdr->triangles);
	for (i=0 ; i<pmdl->numtris ; i++, ptri++)
	{
		pfv[0] = &pfinalverts[ptri->vertindex[0]];
		pfv[1] = &pfinalverts[ptri->vertindex[1]];
		pfv[2] = &pfinalverts[ptri->vertindex[2]];

		if ( pfv[0]->flags & pfv[1]->flags & pfv[2]->flags & cmask )
			continue;		// completely clipped

		flags = pfv[0]->flags | pfv[1]->flags | pfv[2]->flags;
		if ( ! ( flags & cmask ) )
		{	// totally unclipped
			r_affinetridesc.pfinalverts = pfinalverts;
			r_affinetridesc.ptriangles = ptri;
			D_PolysetDraw ();
		}
		else
		{	// partially clipped
			if (flags & ALIAS_Z_CLIP)
			{
				R_AliasAuxVert (pbase, ptri->vertindex[0]);
				R_AliasAuxVert (pbase, ptri->vertindex[1]);
				R_AliasAuxVert (pbase, ptri->vertindex[2]);
			}
			R_AliasClipTriangle (ptri);
		}
	}
}

#define R_AliasTransformAndProjectFinalVerts R_AliasTransformAndProjectFinalVertsFPU
static
#endif

#if	!id386

/*
================
R_AliasTransformAndProjectFinalVerts
================
*/
void R_AliasTransformAndProjectFinalVerts (finalvert_t *fv, stvert_t *pstverts)
{
	int			i, temp;
	float		lightcos, *plightnormal, zi;
	trivertx_t	*pverts;

	pverts = r_apverts;

	for (i=0 ; i<r_anumverts ; i++, fv++, pverts++, pstverts++)
	{
	// transform and project
		zi = 1.0 / (DotProduct(pverts->v, aliastransform[2]) +
				aliastransform[2][3]);

	// x, y, and z are scaled down by 1/2**31 in the transform, so 1/z is
	// scaled up by 1/2**31, and the scaling cancels out for x and y in the
	// projection
		fv->v[5] = zi;

		fv->v[0] = ((DotProduct(pverts->v, aliastransform[0]) +
				aliastransform[0][3]) * zi) + aliasxcenter;
		fv->v[1] = ((DotProduct(pverts->v, aliastransform[1]) +
				aliastransform[1][3]) * zi) + aliasycenter;

		fv->v[2] = pstverts->s;
		fv->v[3] = pstverts->t;
		fv->flags = pstverts->onseam;

	// lighting
		plightnormal = r_avertexnormals[pverts->lightnormalindex];
		lightcos = DotProduct (plightnormal, r_plightvec);
		temp = r_ambientlight;

		if (lightcos < 0)
		{
			temp += (int)(r_shadelight * lightcos);

		// clamp; because we limited the minimum ambient and shading light, we
		// don't have to clamp low light, just bright
			if (temp < 0)
				temp = 0;
		}

		fv->v[4] = temp;
	}
}

#endif
#ifdef TTQUAKE
#undef R_AliasTransformAndProjectFinalVerts
#endif


/*
================
R_AliasProjectFinalVert
================
*/
void R_AliasProjectFinalVert (finalvert_t *fv, auxvert_t *av)
{
	float	zi;

// project points
	zi = 1.0 / av->fv[2];

	fv->v[5] = zi * ziscale;

	fv->v[0] = (av->fv[0] * aliasxscale * zi) + aliasxcenter;
	fv->v[1] = (av->fv[1] * aliasyscale * zi) + aliasycenter;
}


/*
================
R_AliasPrepareUnclippedPoints
================
*/
void R_AliasPrepareUnclippedPoints (void)
{
	stvert_t	*pstverts;
	finalvert_t	*fv;

	pstverts = (stvert_t *)((byte *)paliashdr + paliashdr->stverts);
	r_anumverts = pmdl->numverts;
// FIXME: just use pfinalverts directly?
	fv = pfinalverts;

	R_AliasTransformAndProjectFinalVerts (fv, pstverts);

	if (r_affinetridesc.drawtype)
		D_PolysetDrawFinalVerts (fv, r_anumverts);

	r_affinetridesc.pfinalverts = pfinalverts;
	r_affinetridesc.ptriangles = (mtriangle_t *)
			((byte *)paliashdr + paliashdr->triangles);
	r_affinetridesc.numtriangles = pmdl->numtris;

	D_PolysetDraw ();
}

/*
===============
R_AliasSetupSkin
===============
*/
void R_AliasSetupSkin (void)
{
	int					skinnum;
	int					i, numskins;
	maliasskingroup_t	*paliasskingroup;
	float				*pskinintervals, fullskininterval;
	float				skintargettime, skintime;

	skinnum = currententity->skinnum;
	if ((skinnum >= pmdl->numskins) || (skinnum < 0))
	{
		Con_DPrintf ("R_AliasSetupSkin: no such skin # %d\n", skinnum);
		skinnum = 0;
	}

	pskindesc = ((maliasskindesc_t *)
			((byte *)paliashdr + paliashdr->skindesc)) + skinnum;
	a_skinwidth = pmdl->skinwidth;

	if (pskindesc->type == ALIAS_SKIN_GROUP)
	{
		paliasskingroup = (maliasskingroup_t *)((byte *)paliashdr +
				pskindesc->skin);
		pskinintervals = (float *)
				((byte *)paliashdr + paliasskingroup->intervals);
		numskins = paliasskingroup->numskins;
		fullskininterval = pskinintervals[numskins-1];
	
		skintime = cl.time + currententity->syncbase;
	
	// when loading in Mod_LoadAliasSkinGroup, we guaranteed all interval
	// values are positive, so we don't have to worry about division by 0
		skintargettime = skintime -
				((int)(skintime / fullskininterval)) * fullskininterval;
	
		for (i=0 ; i<(numskins-1) ; i++)
		{
			if (pskinintervals[i] > skintargettime)
				break;
		}
	
		pskindesc = &paliasskingroup->skindescs[i];
	}

	r_affinetridesc.pskindesc = pskindesc;
	r_affinetridesc.pskin = (void *)((byte *)paliashdr + pskindesc->skin);
	r_affinetridesc.skinwidth = a_skinwidth;
	r_affinetridesc.seamfixupX16 =  (a_skinwidth >> 1) << 16;
	r_affinetridesc.skinheight = pmdl->skinheight;
}

/*
================
R_AliasSetupLighting
================
*/
void R_AliasSetupLighting (alight_t *plighting)
{

// guarantee that no vertex will ever be lit below LIGHT_MIN, so we don't have
// to clamp off the bottom
	r_ambientlight = plighting->ambientlight;

	if (r_ambientlight < LIGHT_MIN)
		r_ambientlight = LIGHT_MIN;

	r_ambientlight = (255 - r_ambientlight) << VID_CBITS;

	if (r_ambientlight < LIGHT_MIN)
		r_ambientlight = LIGHT_MIN;

	r_shadelight = plighting->shadelight;

	if (r_shadelight < 0)
		r_shadelight = 0;

	r_shadelight *= VID_GRADES;

// rotate the lighting vector into the model's frame of reference
	r_plightvec[0] = DotProduct (plighting->plightvec, alias_forward);
	r_plightvec[1] = -DotProduct (plighting->plightvec, alias_right);
	r_plightvec[2] = DotProduct (plighting->plightvec, alias_up);
}

/*
=================
R_AliasSetupFrame

set r_apverts
=================
*/
void R_AliasSetupFrame (void)
{
	int				frame;
	int				i, numframes;
	maliasgroup_t	*paliasgroup;
	float			*pintervals, fullinterval, targettime, time;

	frame = currententity->frame;
	if ((frame >= pmdl->numframes) || (frame < 0))
	{
		Con_DPrintf ("R_AliasSetupFrame: no such frame %d\n", frame);
		frame = 0;
	}

	if (paliashdr->frames[frame].type == ALIAS_SINGLE)
	{
		r_apverts = (trivertx_t *)
				((byte *)paliashdr + paliashdr->frames[frame].frame);
		return;
	}
	
	paliasgroup = (maliasgroup_t *)
				((byte *)paliashdr + paliashdr->frames[frame].frame);
	pintervals = (float *)((byte *)paliashdr + paliasgroup->intervals);
	numframes = paliasgroup->numframes;
	fullinterval = pintervals[numframes-1];

	time = cl.time + currententity->syncbase;

//
// when loading in Mod_LoadAliasGroup, we guaranteed all interval values
// are positive, so we don't have to worry about division by 0
//
	targettime = time - ((int)(time / fullinterval)) * fullinterval;

	for (i=0 ; i<(numframes-1) ; i++)
	{
		if (pintervals[i] > targettime)
			break;
	}

	r_apverts = (trivertx_t *)
				((byte *)paliashdr + paliasgroup->frames[i].frame);
}


/*
================
R_AliasDrawModel
================
*/
void R_AliasDrawModel (alight_t *plighting)
{
	finalvert_t		finalverts[MAXALIASVERTS +
						((CACHE_SIZE - 1) / sizeof(finalvert_t)) + 1];
	auxvert_t		auxverts[MAXALIASVERTS];

	r_amodels_drawn++;

// cache align
	pfinalverts = (finalvert_t *)
			(((long)&finalverts[0] + CACHE_SIZE - 1) & ~(CACHE_SIZE - 1));
	pauxverts = &auxverts[0];

	paliashdr = (aliashdr_t *)Mod_Extradata (currententity->model);
	pmdl = (mdl_t *)((byte *)paliashdr + paliashdr->model);

	R_AliasSetupSkin ();
	R_AliasSetUpTransform (currententity->trivial_accept);
	R_AliasSetupLighting (plighting);
	R_AliasSetupFrame ();

	if (!currententity->colormap)
		Sys_Error ("R_AliasDrawModel: !currententity->colormap");

	r_affinetridesc.drawtype = (currententity->trivial_accept == 3) &&
			r_recursiveaffinetriangles;

	if (r_affinetridesc.drawtype)
	{
		D_PolysetUpdateTables ();		// FIXME: precalc...
	}
	else
	{
#if	id386
		D_Aff8Patch (currententity->colormap);
#endif
	}

	acolormap = currententity->colormap;

	if (currententity != &cl.viewent)
		ziscale = (float)0x8000 * (float)0x10000;
	else
		ziscale = (float)0x8000 * (float)0x10000 * 3.0;

	if (currententity->trivial_accept)
		R_AliasPrepareUnclippedPoints ();
	else
		R_AliasPreparePoints ();
}

