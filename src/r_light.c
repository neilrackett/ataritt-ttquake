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
// r_light.c

#include "quakedef.h"
#include "r_local.h"

int	r_dlightframecount;


/*
==================
R_AnimateLight
==================
*/
void R_AnimateLight (void)
{
	int			i,j,k;
	
//
// light animations
// 'm' is normal light, 'a' is no light, 'z' is double bright
	i = (int)(cl.time*10);
	for (j=0 ; j<MAX_LIGHTSTYLES ; j++)
	{
		if (!cl_lightstyle[j].length)
		{
			d_lightstylevalue[j] = 256;
			continue;
		}
#ifdef TTQUAKE
		// TTQUAKE: r_flatlightstyles 1 holds the style at its average
		if (r_flatlightstyles.value)
		{
			int		n;

			k = 0;
			for (n=0 ; n<cl_lightstyle[j].length ; n++)
				k += cl_lightstyle[j].map[n] - 'a';
			d_lightstylevalue[j] = k*22 / cl_lightstyle[j].length;
			continue;
		}
#endif
		k = i % cl_lightstyle[j].length;
		k = cl_lightstyle[j].map[k] - 'a';
		k = k*22;
		d_lightstylevalue[j] = k;
	}	
}


/*
=============================================================================

DYNAMIC LIGHTS

=============================================================================
*/

/*
=============
R_MarkLights
=============
*/
void R_MarkLights (dlight_t *light, int bit, mnode_t *node)
{
	mplane_t	*splitplane;
	float		dist;
	msurface_t	*surf;
	int			i;
	
	if (node->contents < 0)
		return;

	splitplane = node->plane;
	dist = DotProduct (light->origin, splitplane->normal) - splitplane->dist;
	
	if (dist > light->radius)
	{
		R_MarkLights (light, bit, node->children[0]);
		return;
	}
	if (dist < -light->radius)
	{
		R_MarkLights (light, bit, node->children[1]);
		return;
	}
		
// mark the polygons
	surf = cl.worldmodel->surfaces + node->firstsurface;
	for (i=0 ; i<node->numsurfaces ; i++, surf++)
	{
		if (surf->dlightframe != r_dlightframecount)
		{
			surf->dlightbits = 0;
			surf->dlightframe = r_dlightframecount;
		}
		surf->dlightbits |= bit;
	}

	R_MarkLights (light, bit, node->children[0]);
	R_MarkLights (light, bit, node->children[1]);
}


/*
=============
R_PushDlights
=============
*/
void R_PushDlights (void)
{
	int		i;
	dlight_t	*l;

	r_dlightframecount = r_framecount + 1;	// because the count hasn't
											//  advanced yet for this frame
	l = cl_dlights;

	for (i=0 ; i<MAX_DLIGHTS ; i++, l++)
	{
		if (l->die < cl.time || !l->radius)
			continue;
#ifdef TTQUAKE
		if (l->flash && !r_muzzlelight.value)
			continue;
#endif
		R_MarkLights ( l, 1<<i, cl.worldmodel->nodes );
	}
}


/*
=============================================================================

LIGHT SAMPLING

=============================================================================
*/

#ifdef TTQUAKE
/*
TTQUAKE: R_LightPoint keeps, for each point it was asked about, which
lightmap sample lies under it, so that a model that stays put (an item, a
torch, a monster standing) costs a lookup and not a trace each frame; the
light styles are weighed afresh every time.
*/
static msurface_t	*lp_surf;		// the surface RecursiveLightPoint hit
static int			lp_offset;		// and its sample's place

typedef struct
{
	unsigned	p[3];			// the point, as bits
	int			valid;
	msurface_t	*surf;			// its sample's surface, or NULL
	int			offset;
	int			r;				// with no surface, the answer
} lightcache_t;

#define LIGHTCACHE	64
static lightcache_t	lightcache[LIGHTCACHE];

void R_ClearLightCache (void)
{
	memset (lightcache, 0, sizeof (lightcache));
}

/* the light at a sample, its styles as they are now */
static int R_LightSample (msurface_t *surf, int offset)
{
	byte		*lightmap;
	int			maps, r, size;

	lightmap = surf->samples + offset;
	size = ((surf->extents[0]>>4)+1) * ((surf->extents[1]>>4)+1);
	r = 0;
	for (maps = 0 ; maps < MAXLIGHTMAPS && surf->styles[maps] != 255 ;
			maps++)
	{
		r += *lightmap * d_lightstylevalue[surf->styles[maps]];
		lightmap += size;
	}
	return r >> 8;
}
#endif

#ifdef TTQUAKE
/*
TTQUAKE: R_LightPoint's trace goes straight down from its point, so only z
changes along it, and x and y stay lp_x and lp_y: a plane of x or y never
splits it, and where a plane does, only z is worked out. Which side of an
axial plane the trace is on comes from the floats' bits (Q_FORDER), with no
68882 instruction: those planes took half the trace's.
*/
static float	lp_x, lp_y;
static int		lp_ox, lp_oy;		// lp_x and lp_y as Q_FORDER

static int RecursiveLightPoint (mnode_t *node, float z0, float z1)
{
	int			r, side, d, i, s, t, ds, dt;
	float		front, back, frac, zm;
	mplane_t	*plane;
	msurface_t	*surf;
	mtexinfo_t	*tex;
	vec3_t		mid;

	for ( ;; )
	{
		if (node->contents < 0)
			return -1;		// didn't hit anything

		plane = node->plane;
		d = Q_FORDER (plane->dist);
		if (plane->type == PLANE_X)
			node = node->children[lp_ox < d];
		else if (plane->type == PLANE_Y)
			node = node->children[lp_oy < d];
		else if (plane->type == PLANE_Z)
		{
			side = Q_FORDER (z0) < d;
			if ((Q_FORDER (z1) < d) != side)
			{
				front = z0 - plane->dist;
				back = z1 - plane->dist;
				break;
			}
			node = node->children[side];
		}
		else
		{
			front = lp_x * plane->normal[0] + lp_y * plane->normal[1];
			back = front + z1 * plane->normal[2] - plane->dist;
			front = front + z0 * plane->normal[2] - plane->dist;
			side = front < 0;
			if ((back < 0) != side)
				break;
			node = node->children[side];
		}
	}

// the plane splits the trace
	frac = front / (front-back);
	zm = z0 + (z1 - z0)*frac;

// go down front side
	r = RecursiveLightPoint (node->children[side], z0, zm);
	if (r >= 0)
		return r;		// hit something

// check for impact on this node
	mid[0] = lp_x;
	mid[1] = lp_y;
	mid[2] = zm;
	surf = cl.worldmodel->surfaces + node->firstsurface;
	for (i=0 ; i<node->numsurfaces ; i++, surf++)
	{
		if (surf->flags & SURF_DRAWTILED)
			continue;	// no lightmaps

		tex = surf->texinfo;

		s = DotProduct (mid, tex->vecs[0]) + tex->vecs[0][3];
		t = DotProduct (mid, tex->vecs[1]) + tex->vecs[1][3];

		if (s < surf->texturemins[0] ||
		t < surf->texturemins[1])
			continue;

		ds = s - surf->texturemins[0];
		dt = t - surf->texturemins[1];

		if ( ds > surf->extents[0] || dt > surf->extents[1] )
			continue;

		if (!surf->samples)
		{
			lp_surf = NULL;
			return 0;
		}

		ds >>= 4;
		dt >>= 4;

		lp_surf = surf;
		lp_offset = dt * ((surf->extents[0]>>4)+1) + ds;
		return R_LightSample (surf, lp_offset);
	}

// go down back side
	return RecursiveLightPoint (node->children[!side], zm, z1);
}
#else
int RecursiveLightPoint (mnode_t *node, vec3_t start, vec3_t end)
{
	int			r;
	float		front, back, frac;
	int			side;
	mplane_t	*plane;
	vec3_t		mid;
	msurface_t	*surf;
	int			s, t, ds, dt;
	int			i;
	mtexinfo_t	*tex;
	byte		*lightmap;
	unsigned	scale;
	int			maps;

	if (node->contents < 0)
		return -1;		// didn't hit anything
	
// calculate mid point

// FIXME: optimize for axial
	plane = node->plane;
	front = DotProduct (start, plane->normal) - plane->dist;
	back = DotProduct (end, plane->normal) - plane->dist;
	side = front < 0;
	
	if ( (back < 0) == side)
		return RecursiveLightPoint (node->children[side], start, end);
	
	frac = front / (front-back);
	mid[0] = start[0] + (end[0] - start[0])*frac;
	mid[1] = start[1] + (end[1] - start[1])*frac;
	mid[2] = start[2] + (end[2] - start[2])*frac;
	
// go down front side	
	r = RecursiveLightPoint (node->children[side], start, mid);
	if (r >= 0)
		return r;		// hit something
		
	if ( (back < 0) == side )
		return -1;		// didn't hit anuthing
		
// check for impact on this node

	surf = cl.worldmodel->surfaces + node->firstsurface;
	for (i=0 ; i<node->numsurfaces ; i++, surf++)
	{
		if (surf->flags & SURF_DRAWTILED)
			continue;	// no lightmaps

		tex = surf->texinfo;
		
		s = DotProduct (mid, tex->vecs[0]) + tex->vecs[0][3];
		t = DotProduct (mid, tex->vecs[1]) + tex->vecs[1][3];;

		if (s < surf->texturemins[0] ||
		t < surf->texturemins[1])
			continue;
		
		ds = s - surf->texturemins[0];
		dt = t - surf->texturemins[1];
		
		if ( ds > surf->extents[0] || dt > surf->extents[1] )
			continue;

		if (!surf->samples)
			return 0;

		ds >>= 4;
		dt >>= 4;

		lightmap = surf->samples;
		r = 0;
		if (lightmap)
		{

			lightmap += dt * ((surf->extents[0]>>4)+1) + ds;

			for (maps = 0 ; maps < MAXLIGHTMAPS && surf->styles[maps] != 255 ;
					maps++)
			{
				scale = d_lightstylevalue[surf->styles[maps]];
				r += *lightmap * scale;
				lightmap += ((surf->extents[0]>>4)+1) *
						((surf->extents[1]>>4)+1);
			}
			
			r >>= 8;
		}
		
		return r;
	}

// go down back side
	return RecursiveLightPoint (node->children[!side], mid, end);
}
#endif

int R_LightPoint (vec3_t p)
{
	vec3_t		end;
	int			r;
	
	if (!cl.worldmodel->lightdata)
		return 255;
	
#ifdef TTQUAKE
	{
		unsigned		*bits = (unsigned *)p;
		lightcache_t	*c;

		c = &lightcache[(bits[0] ^ (bits[1] >> 3) ^ (bits[2] >> 6) ^
						 (bits[0] >> 15) ^ (bits[1] >> 17)) & (LIGHTCACHE - 1)];
		if (c->p[0] == bits[0] && c->p[1] == bits[1] && c->p[2] == bits[2] &&
			c->valid)
		{
			r = c->surf ? R_LightSample (c->surf, c->offset) : c->r;
		}
		else
		{
			lp_surf = NULL;
			lp_x = p[0];
			lp_y = p[1];
			lp_ox = Q_FOrderBits (bits[0]);
			lp_oy = Q_FOrderBits (bits[1]);
			r = RecursiveLightPoint (cl.worldmodel->nodes, p[2], p[2] - 2048);
			if (r == -1)
				r = 0;
			c->p[0] = bits[0];
			c->p[1] = bits[1];
			c->p[2] = bits[2];
			c->surf = lp_surf;
			c->offset = lp_offset;
			c->r = r;
			c->valid = 1;
		}
	}
#else
	end[0] = p[0];
	end[1] = p[1];
	end[2] = p[2] - 2048;
	
	r = RecursiveLightPoint (cl.worldmodel->nodes, p, end);
	
	if (r == -1)
		r = 0;
#endif

	if (r < r_refdef.ambientlight)
		r = r_refdef.ambientlight;

	return r;
}

