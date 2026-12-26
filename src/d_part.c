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
// d_part.c: software driver module for drawing particles

#include "quakedef.h"
#include "d_local.h"


/*
==============
D_EndParticles
==============
*/
void D_EndParticles (void)
{
// not used by software driver
}


/*
==============
D_StartParticles
==============
*/
void D_StartParticles (void)
{
// not used by software driver
}


#if	!id386

/*
==============
D_DrawParticle
==============
*/
#ifdef TTQUAKE
/*
TTQuake: in integers, from the particle's iorg and R_DrawParticles' view
(r_pimat, r_piorg): the difference in eighths of a unit, so the view
space in 2^-16 units, and u, v and izi as id's floats give them, but for
the odd pixel at the view's edge
*/
static inline qboolean D_PlaceParticle (particle_t *pparticle, partspot_t *s)
{
	int		izi, pix, u, v, x, y, z, t2;

// transform point
	x = (pparticle->iorg[0] - r_piorg[0]) >> 13;
	y = (pparticle->iorg[1] - r_piorg[1]) >> 13;
	z = (pparticle->iorg[2] - r_piorg[2]) >> 13;
	t2 = x * r_pimat[2][0] + y * r_pimat[2][1] + z * r_pimat[2][2];
	if (t2 < (int)(PARTICLE_Z_CLIP * 65536))
		return false;

// project the point
	u = (r_pixc + TT_MulDiv (x * r_pimat[0][0] + y * r_pimat[0][1] +
			z * r_pimat[0][2], r_pixs, t2)) >> 16;
	if (u > d_vrectright_particle || u < d_vrectx)
		return false;
	v = (r_piyc - TT_MulDiv (x * r_pimat[1][0] + y * r_pimat[1][1] +
			z * r_pimat[1][2], r_piys, t2)) >> 16;
	if (v > d_vrectbottom_particle || v < d_vrecty)
		return false;

	izi = 0x80000000u / (unsigned)t2;	// 1/z * 0x8000

	pix = izi >> d_pix_shift;

	if (pix < d_pix_min)
		pix = d_pix_min;
	else if (pix > d_pix_max)
		pix = d_pix_max;

	s->u = u;
	s->v = v;
	s->izi = izi;
	s->pix = pix;
	s->color = pparticle->icolor;
	return true;
}

static void D_PutParticle (partspot_t *s)
{
	byte	*pdest;
	short	*pz;
	int		i, izi = s->izi, pix = s->pix, count, color = s->color;

	pz = d_pzbuffer + d_zwidth * s->v + s->u;
	pdest = d_viewbuffer + d_scantable[s->v] + s->u;
	for (count = pix << d_y_aspect_shift ; count ;
		 count--, pz += d_zwidth, pdest += screenwidth)
	{
		for (i=0 ; i<pix ; i++)
		{
			if (pz[i] <= izi)
			{
				pz[i] = izi;
				pdest[i] = color;
			}
		}
	}
}

void D_DrawParticle (particle_t *pparticle)
{
	partspot_t	s;

	if (D_PlaceParticle (pparticle, &s))
		D_PutParticle (&s);
}

/* TTQuake: the two halves apart, for a list of particles: the rows of the
 * z buffer they need are known before the world's spans are drawn
 * (r_ent_tt.c). D_PlaceParticles gives how many of the list can be seen,
 * or -1 if that is more than most. */
int D_PlaceParticles (particle_t *p, int time, partspot_t *s, int most)
{
	int		n = 0;

	for ( ; p ; p = p->next)
	{
		if (TT_FBITS (p->die) < time)
			continue;		// R_DrawParticles removes it
		if (n == most)
			return -1;
		if (D_PlaceParticle (p, s))
		{
			memset (d_zrows + s->v, 1, s->pix << d_y_aspect_shift);
			s++;
			n++;
		}
	}
	if (n)
		d_zany = 1;
	return n;
}

void D_PutParticles (partspot_t *s, int n)
{
	for ( ; n ; n--, s++)
		D_PutParticle (s);
}
#else
void D_DrawParticle (particle_t *pparticle)
{
	vec3_t	local, transformed;
	float	zi;
	byte	*pdest;
	short	*pz;
	int		i, izi, pix, count, u, v;

// transform point
	VectorSubtract (pparticle->org, r_origin, local);

	transformed[0] = DotProduct(local, r_pright);
	transformed[1] = DotProduct(local, r_pup);
	transformed[2] = DotProduct(local, r_ppn);		

	if (transformed[2] < PARTICLE_Z_CLIP)
		return;

// project the point
// FIXME: preadjust xcenter and ycenter
	zi = 1.0 / transformed[2];
	u = (int)(xcenter + zi * transformed[0] + 0.5);
	v = (int)(ycenter - zi * transformed[1] + 0.5);

	if ((v > d_vrectbottom_particle) || 
		(u > d_vrectright_particle) ||
		(v < d_vrecty) ||
		(u < d_vrectx))
	{
		return;
	}

	pz = d_pzbuffer + (d_zwidth * v) + u;
	pdest = d_viewbuffer + d_scantable[v] + u;
	izi = (int)(zi * 0x8000);

	pix = izi >> d_pix_shift;

	if (pix < d_pix_min)
		pix = d_pix_min;
	else if (pix > d_pix_max)
		pix = d_pix_max;

	switch (pix)
	{
	case 1:
		count = 1 << d_y_aspect_shift;

		for ( ; count ; count--, pz += d_zwidth, pdest += screenwidth)
		{
			if (pz[0] <= izi)
			{
				pz[0] = izi;
				pdest[0] = pparticle->color;
			}
		}
		break;

	case 2:
		count = 2 << d_y_aspect_shift;

		for ( ; count ; count--, pz += d_zwidth, pdest += screenwidth)
		{
			if (pz[0] <= izi)
			{
				pz[0] = izi;
				pdest[0] = pparticle->color;
			}

			if (pz[1] <= izi)
			{
				pz[1] = izi;
				pdest[1] = pparticle->color;
			}
		}
		break;

	case 3:
		count = 3 << d_y_aspect_shift;

		for ( ; count ; count--, pz += d_zwidth, pdest += screenwidth)
		{
			if (pz[0] <= izi)
			{
				pz[0] = izi;
				pdest[0] = pparticle->color;
			}

			if (pz[1] <= izi)
			{
				pz[1] = izi;
				pdest[1] = pparticle->color;
			}

			if (pz[2] <= izi)
			{
				pz[2] = izi;
				pdest[2] = pparticle->color;
			}
		}
		break;

	case 4:
		count = 4 << d_y_aspect_shift;

		for ( ; count ; count--, pz += d_zwidth, pdest += screenwidth)
		{
			if (pz[0] <= izi)
			{
				pz[0] = izi;
				pdest[0] = pparticle->color;
			}

			if (pz[1] <= izi)
			{
				pz[1] = izi;
				pdest[1] = pparticle->color;
			}

			if (pz[2] <= izi)
			{
				pz[2] = izi;
				pdest[2] = pparticle->color;
			}

			if (pz[3] <= izi)
			{
				pz[3] = izi;
				pdest[3] = pparticle->color;
			}
		}
		break;

	default:
		count = pix << d_y_aspect_shift;

		for ( ; count ; count--, pz += d_zwidth, pdest += screenwidth)
		{
			for (i=0 ; i<pix ; i++)
			{
				if (pz[i] <= izi)
				{
					pz[i] = izi;
					pdest[i] = pparticle->color;
				}
			}
		}
		break;
	}
}
#endif

#endif	// !id386

