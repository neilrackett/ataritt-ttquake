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
// d_scan.c
//
// Portable C scan-level rasterization code, all pixel depths.

#include "quakedef.h"
#include "r_local.h"
#include "d_local.h"

unsigned char	*r_turb_pbase, *r_turb_pdest;
fixed16_t		r_turb_s, r_turb_t, r_turb_sstep, r_turb_tstep;
int				*r_turb_turb;
int				r_turb_spancount;

void D_DrawTurbulent8Span (void);


/*
=============
D_WarpScreen

// this performs a slight compression of the screen at the same time as
// the sine warp, to keep the edges from wrapping
=============
*/
void D_WarpScreen (void)
{
	int		w, h;
	int		u,v;
	byte	*dest;
	int		*turb;
	int		*col;
	byte	**row;
	byte	*rowptr[MAXHEIGHT+(AMP2*2)];
	int		column[MAXWIDTH+(AMP2*2)];
	float	wratio, hratio;

	w = r_refdef.vrect.width;
	h = r_refdef.vrect.height;

	wratio = w / (float)scr_vrect.width;
	hratio = h / (float)scr_vrect.height;

	for (v=0 ; v<scr_vrect.height+AMP2*2 ; v++)
	{
		rowptr[v] = d_viewbuffer + (r_refdef.vrect.y * screenwidth) +
				 (screenwidth * (int)((float)v * hratio * h / (h + AMP2 * 2)));
	}

	for (u=0 ; u<scr_vrect.width+AMP2*2 ; u++)
	{
		column[u] = r_refdef.vrect.x +
				(int)((float)u * wratio * w / (w + AMP2 * 2));
	}

	turb = intsintable + ((int)(cl.time*SPEED)&(CYCLE-1));
	dest = vid.buffer + scr_vrect.y * vid.rowbytes + scr_vrect.x;

	for (v=0 ; v<scr_vrect.height ; v++, dest += vid.rowbytes)
	{
		col = &column[turb[v]];
		row = &rowptr[v];

		for (u=0 ; u<scr_vrect.width ; u+=4)
		{
			dest[u+0] = row[turb[u+0]][col[u+0]];
			dest[u+1] = row[turb[u+1]][col[u+1]];
			dest[u+2] = row[turb[u+2]][col[u+2]];
			dest[u+3] = row[turb[u+3]][col[u+3]];
		}
	}
}


#if	!id386

/*
=============
D_DrawTurbulent8Span
=============
*/
void D_DrawTurbulent8Span (void)
{
	int		sturb, tturb;

	do
	{
		sturb = ((r_turb_s + r_turb_turb[(r_turb_t>>16)&(CYCLE-1)])>>16)&63;
		tturb = ((r_turb_t + r_turb_turb[(r_turb_s>>16)&(CYCLE-1)])>>16)&63;
		*r_turb_pdest++ = *(r_turb_pbase + (tturb<<6) + sturb);
		r_turb_s += r_turb_sstep;
		r_turb_t += r_turb_tstep;
	} while (--r_turb_spancount > 0);
}

#endif	// !id386


/*
=============
Turbulent8
=============
*/
void Turbulent8 (espan_t *pspan)
{
	int				count;
	fixed16_t		snext, tnext;
	float			sdivz, tdivz, zi, z, du, dv, spancountminus1;
	float			sdivz16stepu, tdivz16stepu, zi16stepu;
	
	r_turb_turb = sintable + ((int)(cl.time*SPEED)&(CYCLE-1));

	r_turb_sstep = 0;	// keep compiler happy
	r_turb_tstep = 0;	// ditto

	r_turb_pbase = (unsigned char *)cacheblock;

	sdivz16stepu = d_sdivzstepu * 16;
	tdivz16stepu = d_tdivzstepu * 16;
	zi16stepu = d_zistepu * 16;

	do
	{
		r_turb_pdest = (unsigned char *)((byte *)d_viewbuffer +
				(screenwidth * pspan->v) + pspan->u);

		count = pspan->count;

	// calculate the initial s/z, t/z, 1/z, s, and t and clamp
		du = (float)pspan->u;
		dv = (float)pspan->v;

		sdivz = d_sdivzorigin + dv*d_sdivzstepv + du*d_sdivzstepu;
		tdivz = d_tdivzorigin + dv*d_tdivzstepv + du*d_tdivzstepu;
		zi = d_ziorigin + dv*d_zistepv + du*d_zistepu;
		z = (float)0x10000 / zi;	// prescale to 16.16 fixed-point

		r_turb_s = (int)(sdivz * z) + sadjust;
		if (r_turb_s > bbextents)
			r_turb_s = bbextents;
		else if (r_turb_s < 0)
			r_turb_s = 0;

		r_turb_t = (int)(tdivz * z) + tadjust;
		if (r_turb_t > bbextentt)
			r_turb_t = bbextentt;
		else if (r_turb_t < 0)
			r_turb_t = 0;

		do
		{
		// calculate s and t at the far end of the span
			if (count >= 16)
				r_turb_spancount = 16;
			else
				r_turb_spancount = count;

			count -= r_turb_spancount;

			if (count)
			{
			// calculate s/z, t/z, zi->fixed s and t at far end of span,
			// calculate s and t steps across span by shifting
				sdivz += sdivz16stepu;
				tdivz += tdivz16stepu;
				zi += zi16stepu;
				z = (float)0x10000 / zi;	// prescale to 16.16 fixed-point

				snext = (int)(sdivz * z) + sadjust;
				if (snext > bbextents)
					snext = bbextents;
				else if (snext < 16)
					snext = 16;	// prevent round-off error on <0 steps from
								//  from causing overstepping & running off the
								//  edge of the texture

				tnext = (int)(tdivz * z) + tadjust;
				if (tnext > bbextentt)
					tnext = bbextentt;
				else if (tnext < 16)
					tnext = 16;	// guard against round-off error on <0 steps

				r_turb_sstep = (snext - r_turb_s) >> 4;
				r_turb_tstep = (tnext - r_turb_t) >> 4;
			}
			else
			{
			// calculate s/z, t/z, zi->fixed s and t at last pixel in span (so
			// can't step off polygon), clamp, calculate s and t steps across
			// span by division, biasing steps low so we don't run off the
			// texture
				spancountminus1 = (float)(r_turb_spancount - 1);
				sdivz += d_sdivzstepu * spancountminus1;
				tdivz += d_tdivzstepu * spancountminus1;
				zi += d_zistepu * spancountminus1;
				z = (float)0x10000 / zi;	// prescale to 16.16 fixed-point
				snext = (int)(sdivz * z) + sadjust;
				if (snext > bbextents)
					snext = bbextents;
				else if (snext < 16)
					snext = 16;	// prevent round-off error on <0 steps from
								//  from causing overstepping & running off the
								//  edge of the texture

				tnext = (int)(tdivz * z) + tadjust;
				if (tnext > bbextentt)
					tnext = bbextentt;
				else if (tnext < 16)
					tnext = 16;	// guard against round-off error on <0 steps

				if (r_turb_spancount > 1)
				{
					r_turb_sstep = (snext - r_turb_s) / (r_turb_spancount - 1);
					r_turb_tstep = (tnext - r_turb_t) / (r_turb_spancount - 1);
				}
			}

			r_turb_s = r_turb_s & ((CYCLE<<16)-1);
			r_turb_t = r_turb_t & ((CYCLE<<16)-1);

			D_DrawTurbulent8Span ();

			r_turb_s = snext;
			r_turb_t = tnext;

		} while (count > 0);

	} while ((pspan = pspan->pnext) != NULL);
}


#if	!id386

/*
=============
D_DrawSpans8
=============
*/
#if !defined(TTQUAKE) || defined(TT_CSPANS)	// TTQUAKE: d_scan_tt.S
void D_DrawSpans8 (espan_t *pspan)
{
	int				count, spancount;
	unsigned char	*pbase, *pdest;
	fixed16_t		s, t, snext, tnext, sstep, tstep;
	float			sdivz, tdivz, zi, z, du, dv, spancountminus1;
	float			sdivz8stepu, tdivz8stepu, zi8stepu;

	sstep = 0;	// keep compiler happy
	tstep = 0;	// ditto

	pbase = (unsigned char *)cacheblock;

	sdivz8stepu = d_sdivzstepu * 8;
	tdivz8stepu = d_tdivzstepu * 8;
	zi8stepu = d_zistepu * 8;

	do
	{
		pdest = (unsigned char *)((byte *)d_viewbuffer +
				(screenwidth * pspan->v) + pspan->u);

		count = pspan->count;

	// calculate the initial s/z, t/z, 1/z, s, and t and clamp
		du = (float)pspan->u;
		dv = (float)pspan->v;

		sdivz = d_sdivzorigin + dv*d_sdivzstepv + du*d_sdivzstepu;
		tdivz = d_tdivzorigin + dv*d_tdivzstepv + du*d_tdivzstepu;
		zi = d_ziorigin + dv*d_zistepv + du*d_zistepu;
		z = (float)0x10000 / zi;	// prescale to 16.16 fixed-point

		s = (int)(sdivz * z) + sadjust;
		if (s > bbextents)
			s = bbextents;
		else if (s < 0)
			s = 0;

		t = (int)(tdivz * z) + tadjust;
		if (t > bbextentt)
			t = bbextentt;
		else if (t < 0)
			t = 0;

		do
		{
		// calculate s and t at the far end of the span
			if (count >= 8)
				spancount = 8;
			else
				spancount = count;

			count -= spancount;

			if (count)
			{
			// calculate s/z, t/z, zi->fixed s and t at far end of span,
			// calculate s and t steps across span by shifting
				sdivz += sdivz8stepu;
				tdivz += tdivz8stepu;
				zi += zi8stepu;
				z = (float)0x10000 / zi;	// prescale to 16.16 fixed-point

				snext = (int)(sdivz * z) + sadjust;
				if (snext > bbextents)
					snext = bbextents;
				else if (snext < 8)
					snext = 8;	// prevent round-off error on <0 steps from
								//  from causing overstepping & running off the
								//  edge of the texture

				tnext = (int)(tdivz * z) + tadjust;
				if (tnext > bbextentt)
					tnext = bbextentt;
				else if (tnext < 8)
					tnext = 8;	// guard against round-off error on <0 steps

				sstep = (snext - s) >> 3;
				tstep = (tnext - t) >> 3;
			}
			else
			{
			// calculate s/z, t/z, zi->fixed s and t at last pixel in span (so
			// can't step off polygon), clamp, calculate s and t steps across
			// span by division, biasing steps low so we don't run off the
			// texture
				spancountminus1 = (float)(spancount - 1);
				sdivz += d_sdivzstepu * spancountminus1;
				tdivz += d_tdivzstepu * spancountminus1;
				zi += d_zistepu * spancountminus1;
				z = (float)0x10000 / zi;	// prescale to 16.16 fixed-point
				snext = (int)(sdivz * z) + sadjust;
				if (snext > bbextents)
					snext = bbextents;
				else if (snext < 8)
					snext = 8;	// prevent round-off error on <0 steps from
								//  from causing overstepping & running off the
								//  edge of the texture

				tnext = (int)(tdivz * z) + tadjust;
				if (tnext > bbextentt)
					tnext = bbextentt;
				else if (tnext < 8)
					tnext = 8;	// guard against round-off error on <0 steps

				if (spancount > 1)
				{
					sstep = (snext - s) / (spancount - 1);
					tstep = (tnext - t) / (spancount - 1);
				}
			}

			do
			{
				*pdest++ = *(pbase + (s >> 16) + (t >> 16) * cachewidth);
				s += sstep;
				t += tstep;
			} while (--spancount > 0);

			s = snext;
			t = tnext;

		} while (count > 0);

	} while ((pspan = pspan->pnext) != NULL);
}
#endif

#endif


#if	!id386

/*
=============
D_DrawZSpans
=============
*/
#if !defined(TTQUAKE) || defined(TT_CSPANS)	// TTQUAKE: d_scan_tt.S
void D_DrawZSpans (espan_t *pspan)
{
	int				count, doublecount, izistep;
	int				izi;
	short			*pdest;
	unsigned		ltemp;
	double			zi;
	float			du, dv;

// FIXME: check for clamping/range problems
// we count on FP exceptions being turned off to avoid range problems
	izistep = (int)(d_zistepu * 0x8000 * 0x10000);

	do
	{
		pdest = d_pzbuffer + (d_zwidth * pspan->v) + pspan->u;

		count = pspan->count;

	// calculate the initial 1/z
		du = (float)pspan->u;
		dv = (float)pspan->v;

		zi = d_ziorigin + dv*d_zistepv + du*d_zistepu;
	// we count on FP exceptions being turned off to avoid range problems
		izi = (int)(zi * 0x8000 * 0x10000);

		if ((long)pdest & 0x02)
		{
			*pdest++ = (short)(izi >> 16);
			izi += izistep;
			count--;
		}

		if ((doublecount = count >> 1) > 0)
		{
			do
			{
				ltemp = izi >> 16;
				izi += izistep;
				ltemp |= izi & 0xFFFF0000;
				izi += izistep;
				*(int *)pdest = ltemp;
				pdest += 2;
			} while (--doublecount > 0);
		}

		if (count & 1)
			*pdest = (short)(izi >> 16);

	} while ((pspan = pspan->pnext) != NULL);
}
#endif

#endif


#if defined(TTQUAKE) && !defined(TT_CSPANS)
/*
==============
TTQuake: D_DrawSpans8 and D_DrawZSpans for the 68030 (d_scan_tt.S)

s/z, t/z and 1/z are linear across the screen, and s is (s/z) / (1/z), so
any factor common to the two cancels. With sadjust and tadjust folded in,
the three are scaled by one factor that keeps every partial sum over the
view within 2^30, and taken as integers: a span then starts with two
multiplies apiece and two divides, where id's took the FPU tens of clocks
an operation for dozens of them.
==============
*/
typedef struct
{
	int		s0, su, sv;
	int		t0, tu, tv;
	int		z0, zu, zv;
} ttgrad_t;

void tt_drawspans (espan_t *pspan, ttgrad_t *g);
void tt_drawzspans (espan_t *pspan, int iz0, int izu, int izv);

static double	d_gradw, d_gradh;		// vid's size, converted when it changes
static int		d_gradiw, d_gradih;

#define D_GradBound(a, b, c) (fabs (a) * d_gradw + fabs (b) * d_gradh + fabs (c))

void D_DrawSpans8 (espan_t *pspan)
{
	ttgrad_t	g;
	double		sa, ta, su, sv, s0, tu, tv, t0, b, k;

	if (d_gradiw != vid.width || d_gradih != vid.height)
	{
		d_gradiw = vid.width;
		d_gradih = vid.height;
		d_gradw = vid.width;
		d_gradh = vid.height;
	}

	sa = sadjust * (1.0 / 65536);
	ta = tadjust * (1.0 / 65536);
	su = d_sdivzstepu + sa * d_zistepu;
	sv = d_sdivzstepv + sa * d_zistepv;
	s0 = d_sdivzorigin + sa * d_ziorigin;
	tu = d_tdivzstepu + ta * d_zistepu;
	tv = d_tdivzstepv + ta * d_zistepv;
	t0 = d_tdivzorigin + ta * d_ziorigin;

	b = D_GradBound (su, sv, s0);
	k = D_GradBound (tu, tv, t0);
	if (k > b)
		b = k;
	k = D_GradBound (d_zistepu, d_zistepv, d_ziorigin);
	if (k > b)
		b = k;
	if (b <= 0)
		return;
	k = (double)(1 << 30) / b;

	g.s0 = s0 * k;
	g.su = su * k;
	g.sv = sv * k;
	g.t0 = t0 * k;
	g.tu = tu * k;
	g.tv = tv * k;
	g.z0 = d_ziorigin * k;
	g.zu = d_zistepu * k;
	g.zv = d_zistepv * k;
	tt_drawspans (pspan, &g);
}

/*
==============
D_DrawSurfSpans

TTQuake: a surface's spans, set up from its texinfo's gradients
(D_TexinfoView) and its plane's 1/z, as D_CalcGradients and D_DrawSpans8
did between them, with half the 68882's instructions. s over 1/z is the
texinfo's gradient plus 1/z's times the eye's s less texturemins; at a mip
level it is that much smaller, a power of two that joins the scale common
to s, t and 1/z.
==============
*/
/*
==============
D_AffineSpans

TTQuake: a surface whose 1/z hardly changes across it, as one far away or
one the eye faces squarely: s and t are then nearly straight lines across
the screen, and each span takes them from the surface's steps, with no
divide (tt_affinespans). They are made at the middle of the box its spans
are in, where s is S/Z: its slope there is (S's step - s * Z's step) / Z.
At the box's edge, half its size D away, that puts the texture out of
place by about D/4 pixels times 1/z's change across the box, as a part of
itself. d_affine is the most pixels that may be, and 0 for never. False
if the surface's are more, and its spans are still to draw.
==============
*/
typedef struct
{
	int		s0, su, sv;
	int		t0, tu, tv;
} ttaffine_t;

void tt_affinespans (espan_t *pspan, ttaffine_t *g);

cvar_t	d_affine = {"d_affine", "1.5", true};

static qboolean D_AffineSpans (msurface_t *pface, int miplevel, espan_t *pspan)
{
	static const float	mipscale[4] = {65536, 32768, 16384, 8192};
	mtexinfo_t	*tex = pface->texinfo;
	ttaffine_t	g;
	espan_t		*p;
	int			u0, u1, v0, v1, d;
	float		zu, zv, z0, a, b, lo, hi, uc, vc, iz, m, es, et, sc, du, dv;

	// the box of its spans: they come in the rows' order, either way
	u0 = pspan->u;
	u1 = u0 + pspan->count;
	v0 = v1 = pspan->v;
	for (p = pspan->pnext ; p ; p = p->pnext)
	{
		if (p->u < u0)
			u0 = p->u;
		if (p->u + p->count > u1)
			u1 = p->u + p->count;
		v1 = p->v;
	}
	if (v1 < v0)
	{
		d = v0;
		v0 = v1;
		v1 = d;
	}
	u1--;
	d = u1 - u0;
	if (v1 - v0 > d)
		d = v1 - v0;

	// 1/z at the box's corners: the least and the most
	zu = d_zistepu;
	zv = d_zistepv;
	z0 = d_ziorigin;
	a = zu * u0;
	b = zu * u1;
	if (a > b)
	{
		lo = b;
		hi = a;
	}
	else
	{
		lo = a;
		hi = b;
	}
	a = zv * v0;
	b = zv * v1;
	if (a > b)
	{
		lo += b;
		hi += a;
	}
	else
	{
		lo += a;
		hi += b;
	}
	hi -= lo;
	lo += z0;
	if (lo <= 0 || (d + 1) * hi > 4 * d_affine.value * lo)
		return false;

	uc = (u0 + u1) * 0.5f;
	vc = (v0 + v1) * 0.5f;
	iz = 1.0f / (zu * uc + zv * vc + z0);
	m = mipscale[miplevel];
	es = tex->grad[0][3] - pface->texturemins[0];
	et = tex->grad[1][3] - pface->texturemins[1];

	// s over 1/z is the texinfo's gradient, and the eye's s less
	// texturemins, which is the same everywhere: so s is that, and the
	// gradient times z
	sc = (tex->grad[0][0] * uc + tex->grad[0][1] * vc + tex->grad[0][2]) * iz;
	du = (tex->grad[0][0] - sc * zu) * iz;
	dv = (tex->grad[0][1] - sc * zv) * iz;
	g.su = TT_FRound (du * m);
	g.sv = TT_FRound (dv * m);
	g.s0 = TT_FRound ((sc + es - du * uc - dv * vc) * m);

	sc = (tex->grad[1][0] * uc + tex->grad[1][1] * vc + tex->grad[1][2]) * iz;
	du = (tex->grad[1][0] - sc * zu) * iz;
	dv = (tex->grad[1][1] - sc * zv) * iz;
	g.tu = TT_FRound (du * m);
	// under half a texel's change across the box: t stays along a span
	if (abs (g.tu) * (u1 - u0) < 0x8000)
		g.tu = 0;
	g.tv = TT_FRound (dv * m);
	g.t0 = TT_FRound ((sc + et - du * uc - dv * vc) * m);

	tt_affinespans (pspan, &g);
	return true;
}

void D_DrawSurfSpans (msurface_t *pface, int miplevel, espan_t *pspan)
{
	static const double	mipscale[4] = {1, 0.5, 0.25, 0.125};
	mtexinfo_t	*tex = pface->texinfo;
	ttgrad_t	g;
	double		zu, zv, z0, es, et, su, sv, s0, tu, tv, t0, b, k, m;

	if (tex->stamp != r_vertstamp)
		D_TexinfoView (tex);
	if (d_gradiw != vid.width || d_gradih != vid.height)
	{
		d_gradiw = vid.width;
		d_gradih = vid.height;
		d_gradw = vid.width;
		d_gradh = vid.height;
	}

	bbextents = ((pface->extents[0] << 16) >> miplevel) - 1;
	bbextentt = ((pface->extents[1] << 16) >> miplevel) - 1;

	if (d_affine.value && D_AffineSpans (pface, miplevel, pspan))
		return;

	zu = d_zistepu;
	zv = d_zistepv;
	z0 = d_ziorigin;
	es = tex->grad[0][3] - pface->texturemins[0];
	et = tex->grad[1][3] - pface->texturemins[1];
	su = tex->grad[0][0] + es * zu;
	sv = tex->grad[0][1] + es * zv;
	s0 = tex->grad[0][2] + es * z0;
	tu = tex->grad[1][0] + et * zu;
	tv = tex->grad[1][1] + et * zv;
	t0 = tex->grad[1][2] + et * z0;

	m = mipscale[miplevel];
	b = D_GradBound (su, sv, s0);
	k = D_GradBound (tu, tv, t0);
	if (k > b)
		b = k;
	b *= m;
	k = D_GradBound (zu, zv, z0);
	if (k > b)
		b = k;
	if (b <= 0)
		return;
	k = (double)(1 << 30) / b;

	g.z0 = TT_FRound (z0 * k);
	g.zu = TT_FRound (zu * k);
	g.zv = TT_FRound (zv * k);
	k *= m;
	g.s0 = TT_FRound (s0 * k);
	g.su = TT_FRound (su * k);
	g.sv = TT_FRound (sv * k);
	g.t0 = TT_FRound (t0 * k);
	g.tu = TT_FRound (tu * k);
	g.tv = TT_FRound (tv * k);
	tt_drawspans (pspan, &g);
}

/* 1/z in 1.31 for the z buffer: where it is past 1 it wraps, as id's step
 * did (through a 64-bit conversion, the library's, only then) */
static int D_ZFixed (double zi)
{
	double	x = zi * 2147483648.0;

	if (x < 2147483647.0 && x > -2147483648.0)
		return (int)x;
	return (int)(long long)x;
}

void D_DrawZSpans (espan_t *pspan)
{
	if (!d_zany)
		return;			// nothing will read it (r_ent_tt.c)
	tt_drawzspans (pspan, D_ZFixed (d_ziorigin), D_ZFixed (d_zistepu),
				   D_ZFixed (d_zistepv));
}
#endif
