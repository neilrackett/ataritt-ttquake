/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * TTQuake: what a view costs the TT when it draws it itself, and what it
 * can leave out: the world on every other row while the view moves
 * (r_halfrows), and the world again while it doesn't (r_keepworld), each
 * below; and for the models:
 *
 * The z buffer. Only models, sprites and particles read it, so the world's
 * 1/z is filled in only on the rows where one of them can be (d_zrows,
 * which d_scan_tt.S tests for each span). id's R_AliasCheckBBox finds a
 * model's place on the screen; it runs before the world's spans are drawn
 * now, not after, and what it worked out is kept until the model is drawn.
 *
 * Hidden models. The server sends every monster and item the player's part
 * of the level might see, and many are behind a wall. A model whose box is
 * behind the world at every pixel of it is not drawn.
 *
 * The gun. From one frame to the next it is nearly always the same picture:
 * it moves with the view, and only the walk's bob and a shot's kick change
 * its place. So its pixels are kept each time it is drawn (r_guncache), and
 * put back while its place is within a fraction of a unit of theirs. It is
 * drawn last, over everything, with the z buffer to itself. Its light, too,
 * is from above the player then, not from the level's east as id's is, so
 * turning doesn't change it; and a picture is made in good light and
 * darkened as it is put back, by the colormap's row for it.
 */

#include "quakedef.h"
#include "r_local.h"
#include "d_local.h"
#include "tt.h"

extern cvar_t	r_drawviewmodel;
extern cvar_t	d_mipcap, d_mipscale, d_affine, d_flat;
extern unsigned	blocklights[];
void R_BuildLightMap (void);

cvar_t	r_guncache = {"r_guncache", "1", true};

cvar_t	r_halfrows = {"r_halfrows", "0", true};
cvar_t	r_keepworld = {"r_keepworld", "1", true};
cvar_t	d_flat = {"d_flat", "0", true};

byte	d_zrows[MAXVIEWROWS];	// the rows whose 1/z is needed this frame
int		d_zany;					// whether any is

/*
=============================================================================

THE MODELS' PLACES, AND THE ROWS OF THE Z BUFFER THEY NEED

=============================================================================
*/

#define MAXCHECKS	64			// models past this many: checked as id did

static aliascheck_t	*checks;	// for each of cl_visedicts
static int			numchecks;	// this frame's

static int	keep;			// this frame's world is to be kept
static void HalfZRows (void);

partspot_t			*r_spots;	// the particles' places (r_part.c)

/* rows v0 to v1, both within the view */
static void ZRows (int v0, int v1)
{
	if (v0 < r_refdef.vrect.y)
		v0 = r_refdef.vrect.y;
	if (v1 >= r_refdef.vrectbottom)
		v1 = r_refdef.vrectbottom - 1;
	if (v0 > v1)
		return;
	memset (d_zrows + v0, 1, v1 - v0 + 1);
	d_zany = 1;
}

void R_AllRows (void)
{
	ZRows (0, MAXVIEWROWS);
}

/*
================
R_EntsCheck

Between the world's edges and its spans: which models are in view, and
where the z buffer is needed
================
*/
void R_EntsCheck (void)
{
	int				i;
	vec3_t			oldorg;
	aliascheck_t	*c;

	memset (d_zrows, 0, sizeof (d_zrows));
	d_zany = 0;
	numchecks = 0;

	// id's order draws the gun against the world's z
	if (keep || (!r_guncache.value && r_drawviewmodel.value))
		R_AllRows ();
	R_PartRows ();

	if (!r_drawentities.value)
	{
		HalfZRows ();
		return;
	}

	VectorCopy (modelorg, oldorg);
	for (i=0 ; i<cl_numvisedicts ; i++)
	{
		currententity = cl_visedicts[i];
		if (currententity == &cl_entities[cl.viewentity])
			continue;
		if (currententity->model->type == mod_sprite)
			R_AllRows ();
		else if (currententity->model->type == mod_alias)
		{
			if (i >= MAXCHECKS)
			{
				R_AllRows ();
				break;
			}
			c = &checks[i];
			VectorCopy (currententity->origin, r_entorigin);
			VectorSubtract (r_origin, r_entorigin, modelorg);
			R_AliasCheck (c);
			if (c->inview)
				ZRows (c->v0, c->v1);
		}
	}
	numchecks = i;
	VectorCopy (oldorg, modelorg);
	currententity = &cl_entities[0];
	HalfZRows ();
}

/* a model's box is behind what is drawn already, at each pixel it covers */
static qboolean Hidden (aliascheck_t *c)
{
	int		n, u, v, w, zi;
	short	*pz;

	w = c->u1 - c->u0 + 1;
	zi = c->zi;
	// from the middle row down, then from the top: a model that can be seen
	// nearly always can be at its middle
	v = (c->v0 + c->v1) >> 1;
	for (n = c->v1 - c->v0 + 1 ; n ; n--)
	{
		pz = d_pzbuffer + d_zwidth * v + c->u0;
		for (u = w ; u ; u--)
			if (*pz++ <= zi)
				return false;
		if (++v > c->v1)
			v = c->v0;
	}
	return true;
}

/*
================
R_EntVisible

For R_DrawEntitiesOnList, currententity being cl_visedicts[i]: whether to
draw it, with its transform ready for R_AliasDrawModel
================
*/
qboolean R_EntVisible (int i)
{
	aliascheck_t	*c;

	if (i >= numchecks)
		return R_AliasCheckBBox ();
	c = &checks[i];
	if (!c->inview || (c->zi < 0x7FFF && Hidden (c)))
		return false;
	R_AliasChecked (c);
	return true;
}


/*
=============================================================================

THE WORLD'S ROWS

r_halfrows: the world drawn on every other row of the view, and each shown
twice: 0, the default, never; 1, while the view moves, and on every row once
it is still (r_keepworld); 2, always. Most of what the world costs is by the
row (its spans' set-up, their divides, the edges' order), so half the rows
save more than half the columns would. Models, the gun, particles and the 2D
keep every row.

id's renderer reads the view's rows from globals: these are the view's, and
the world's in their place from R_WorldRows (1) to R_WorldRows (0).

=============================================================================
*/

typedef struct
{
	int		y, height, bottom;
	float	fy, fyadj, fbottom, fbottomadj;
	float	ycenter, yscale, yscaleinv;
	int		rowbytes;
} viewrows_t;

static viewrows_t	fullrows, halfrows;
static int			halfok, half;	// the view's height is even; this frame

static int		halfstart[MAXVIEWROWS / 2];		// d_worldrows
static short	*halfzstart[MAXVIEWROWS / 2];	// d_worldzrows
static byte		halfzneed[MAXVIEWROWS / 2];		// d_worldzneed

int		*d_worldrows = d_scantable;
short	**d_worldzrows = zspantable;
byte	*d_worldzneed = d_zrows;
int		d_worldshift;
int		d_worldmoves;

static int	keptents;		// where its static models go in cl_visedicts

static void WorldForget (void);
static void WorldKeep (void);

void R_EntViewChanged (void)
{
	int			i;
	viewrows_t	*f = &fullrows, *h = &halfrows;

	// their pixels are the last view's
	R_GunForget ();
	WorldForget ();

	f->y = r_refdef.vrect.y;
	f->height = r_refdef.vrect.height;
	f->bottom = r_refdef.vrectbottom;
	f->fy = r_refdef.fvrecty;
	f->fyadj = r_refdef.fvrecty_adj;
	f->fbottom = r_refdef.fvrectbottom;
	f->fbottomadj = r_refdef.fvrectbottom_adj;
	f->ycenter = ycenter;
	f->yscale = yscale;
	f->yscaleinv = yscaleinv;
	f->rowbytes = vid.rowbytes;

	halfok = !((f->y | f->height) & 1) && f->bottom <= MAXVIEWROWS;
	if (!halfok)
		return;
	// as R_ViewChanged works them out for a view this high
	h->y = f->y >> 1;
	h->height = f->height >> 1;
	h->bottom = h->y + h->height;
	h->fy = h->y;
	h->fyadj = h->fy - 0.5;
	h->fbottom = h->bottom;
	h->fbottomadj = h->fbottom - 0.5;
	h->ycenter = h->height * YCENTERING + h->fy - 0.5;
	h->yscale = yscale * 0.5;
	h->yscaleinv = 1.0 / h->yscale;
	h->rowbytes = f->rowbytes * 2;
	for (i=0 ; i<MAXVIEWROWS/2 ; i++)
	{
		halfstart[i] = i * h->rowbytes;
		halfzstart[i] = d_pzbuffer + i * 2 * d_zwidth;
	}
}

void R_WorldRows (int on)
{
	viewrows_t	*r = on ? &halfrows : &fullrows;

	if (!half)
		return;
	r_refdef.vrect.y = r->y;
	r_refdef.vrect.height = r->height;
	r_refdef.vrectbottom = r->bottom;
	r_refdef.fvrecty = r->fy;
	r_refdef.fvrecty_adj = r->fyadj;
	r_refdef.fvrectbottom = r->fbottom;
	r_refdef.fvrectbottom_adj = r->fbottomadj;
	ycenter = r->ycenter;
	yscale = r->yscale;
	yscaleinv = r->yscaleinv;
	screenwidth = r->rowbytes;
	d_worldshift = on;
}

/* before the world: whether it is on half the rows this frame. One to be
 * kept is on them all, unless r_halfrows is 2. */
void R_WorldBegin (void)
{
	half = halfok && r_halfrows.value && (!keep || r_halfrows.value > 1);
	d_worldmoves = 0;
	keptents = cl_numvisedicts;
	d_worldrows = half ? halfstart : d_scantable;
	d_worldzrows = half ? halfzstart : zspantable;
	d_worldzneed = half ? halfzneed : d_zrows;
	R_WorldRows (1);
}

/* the rows of 1/z the world draws, from the view's */
static void HalfZRows (void)
{
	int		i;

	if (half && d_zany)
		for (i=0 ; i<MAXVIEWROWS/2 ; i++)
			halfzneed[i] = d_zrows[i*2] | d_zrows[i*2+1];
}

/* after its spans: each row again below it, and its 1/z */
static void HalfFill (void)
{
	int		v;
	byte	*p;
	short	*pz;

	for (v=fullrows.y ; v<fullrows.bottom ; v+=2)
	{
		p = d_viewbuffer + v * fullrows.rowbytes + r_refdef.vrect.x;
		memcpy (p + fullrows.rowbytes, p, r_refdef.vrect.width);
		if (d_zany && halfzneed[v>>1])
		{
			pz = d_pzbuffer + v * d_zwidth + r_refdef.vrect.x;
			memcpy (pz + d_zwidth, pz, r_refdef.vrect.width * sizeof (short));
		}
	}
	half = 0;
}

void R_WorldEnd (void)
{
	if (half)
		HalfFill ();
	if (keep)
		WorldKeep ();
}


/*
=============================================================================

THE WORLD KEPT

r_keepworld: while the player stands still, the world is the same picture
frame after frame, and only the models in it move. In the first frame whose
view, and all that the world is made from, are the last one's, it is drawn on
every row and kept, with its 1/z; from then on it is put back. A door or a
lift that moves, a light that changes, an explosion's light, or the view
moving at all, and it is drawn again. With water, the sky or a texture that
moves in it, it is drawn again after MOVES_TIME: no sooner, as it takes as
long as half a dozen of the frames between.

=============================================================================
*/

#define MAXBMODELS	32
#define MAXSTATICS	64
#define MOVES_TIME	0.3f		// seconds of the game

typedef struct
{
	vec3_t	origin, forward, right, up;
	model_t	*world;
	float	fullbright, ambient, flat, mipcap, mipscale, affine, flatmip;
	int		numbmodels;
	struct
	{
		entity_t	*ent;
		model_t		*model;
		vec3_t		origin, angles;
		int			frame;
	} bmodels[MAXBMODELS];
} worldsight_t;

typedef struct
{
	worldsight_t	sight;
	int				lights[MAX_LIGHTSTYLES];
	entity_t		*statics[MAXSTATICS];
	short			z[VIEWROWBYTES * MAXVIEWROWS];
	byte			view[VIEWROWBYTES * MAXVIEWROWS];
} worldkept_t;

static worldkept_t	*kept;
static int			keptvalid;		// kept->z and view are kept->sight's
static int			keptmoves;		// with water, sky or such in it
static int			still;			// this frame's sight is the last one's
static int			numstatics;
static float		kepttime;

static void WorldForget (void)
{
	keptvalid = 0;
	if (kept)
		kept->sight.world = NULL;
}

/* what this frame's world is made from, or false if it can't be kept */
static qboolean WorldSight (worldsight_t *w)
{
	int			i, n;
	entity_t	*e;

	// a light on the walls: not a muzzle flash, which lights models only
	for (i=0 ; i<MAX_DLIGHTS ; i++)
		if (cl_dlights[i].radius && cl_dlights[i].die >= cl.time &&
			!cl_dlights[i].flash)
			return false;

	memset (w, 0, sizeof (*w));
	VectorCopy (r_origin, w->origin);
	VectorCopy (vpn, w->forward);
	VectorCopy (vright, w->right);
	VectorCopy (vup, w->up);
	w->world = cl.worldmodel;
	w->fullbright = r_fullbright.value;
	w->ambient = r_ambient.value;
	w->flat = r_drawflat.value;
	w->mipcap = d_mipcap.value;
	w->mipscale = d_mipscale.value;
	w->affine = d_affine.value;
	w->flatmip = d_flat.value;
	for (i=n=0 ; i<cl_numvisedicts ; i++)
	{
		e = cl_visedicts[i];
		if (e->model->type != mod_brush)
			continue;
		if (n == MAXBMODELS)
			return false;
		w->bmodels[n].ent = e;
		w->bmodels[n].model = e->model;
		VectorCopy (e->origin, w->bmodels[n].origin);
		VectorCopy (e->angles, w->bmodels[n].angles);
		w->bmodels[n].frame = e->frame;
		n++;
	}
	w->numbmodels = n;
	return true;
}

/*
================
R_WorldKept

Before the world is drawn: true if it was put back instead
================
*/
qboolean R_WorldKept (void)
{
	worldsight_t	now;
	int				i, v;

	keep = still = 0;
	if (!kept || !r_keepworld.value || r_drawentities.value == 0)
		return false;
	if (!WorldSight (&now))
	{
		WorldForget ();
		return false;
	}
	if (memcmp (&now, &kept->sight, sizeof (now)) ||
		memcmp (kept->lights, d_lightstylevalue, sizeof (kept->lights)))
	{
		// as most frames: it is kept if the next one's is the same
		kept->sight = now;
		memcpy (kept->lights, d_lightstylevalue, sizeof (kept->lights));
		keptvalid = 0;
		return false;
	}
	still = 1;
	if (!keptvalid || (keptmoves && fabsf (cl.time - kepttime) > MOVES_TIME))
	{
		keep = 1;		// drawn on every row, and kept (R_WorldEnd)
		return false;
	}

	for (i=0 ; i<numstatics && cl_numvisedicts < MAX_VISEDICTS ; i++)
	{
		kept->statics[i]->visframe = r_framecount;
		cl_visedicts[cl_numvisedicts++] = kept->statics[i];
	}
	half = 0;
	R_EntsCheck ();
	for (v = r_refdef.vrect.y ; v < r_refdef.vrectbottom ; v++)
	{
		i = v * VIEWROWBYTES + r_refdef.vrect.x;
		memcpy (d_viewbuffer + i, kept->view + i, r_refdef.vrect.width);
		if (d_zrows[v])
			memcpy (d_pzbuffer + i, kept->z + i,
					r_refdef.vrect.width * sizeof (short));
	}
	return true;
}

/*
================
R_RowSums

A sum of each of the view's rows, a long each and never 0, if the world is
what it was in the last frame: in a new view they would all differ. For
VID_Update, which converts only the rows its page hasn't got. The sum of a
row's longs, and the sum of that sum as it grows, so that pixels that
change places change it too
================
*/
qboolean R_RowSums (unsigned long *sums, int rows)
{
	unsigned long	a, b, *p;
	int				i;
	byte			*row;

	if (!still)
		return false;
	row = d_viewbuffer + r_refdef.vrect.y * screenwidth + r_refdef.vrect.x;
	for ( ; rows ; rows--, row += screenwidth)
	{
		a = b = 0;
		p = (unsigned long *)row;
		for (i = r_refdef.vrect.width >> 3 ; i ; i--)
		{
			a += *p++;
			b += a;
			a += *p++;
			b += a;
		}
		*sums++ = (b + ((a << 16) | (a >> 16))) | 1;
	}
	return true;
}

static void WorldKeep (void)
{
	int		i, v;

	numstatics = cl_numvisedicts - keptents;
	if (numstatics > MAXSTATICS || screenwidth != VIEWROWBYTES ||
		d_zwidth != VIEWROWBYTES)
		return;
	memcpy (kept->statics, cl_visedicts + keptents,
			numstatics * sizeof (entity_t *));
	for (v = r_refdef.vrect.y ; v < r_refdef.vrectbottom ; v++)
	{
		i = v * VIEWROWBYTES + r_refdef.vrect.x;
		memcpy (kept->view + i, d_viewbuffer + i, r_refdef.vrect.width);
		memcpy (kept->z + i, d_pzbuffer + i,
				r_refdef.vrect.width * sizeof (short));
	}
	keptvalid = 1;
	keptmoves = d_worldmoves;
	kepttime = cl.time;
}


/*
=============================================================================

THE GUN

=============================================================================
*/

#define GUNS		24				// pictures kept
#define GUN_BYTES	(96 * 1024)		// for their pixels
#define GUN_MOST	(24 * 1024)		// one the size of the view
#define GUN_NEAR	0.2f			// how far a point of it may have moved
#define GUN_DEEP	0.35f			// and away from the eye or nearer
#define GUN_LIGHT	96				// what its pictures are lit by, ambient and
									// from above, as id's light at its most

/* A picture is runs of pixels: a long, the run's offset in the view and its
 * length, then its pixels and padding to a long. A long of 0 ends it. */
typedef struct
{
	model_t	*model;			// NULL: none
	int		frame, skin;
	byte	*colormap;
	float	m[3][4];		// from the model to the view
	int		start, end;		// its bytes
} gun_t;

static gun_t	guns[GUNS];
static byte		*gunbytes;
static int		gunnext, gunpos;

/* another level, or the view's size changed */
void R_GunForget (void)
{
	int		i;

	for (i=0 ; i<GUNS ; i++)
		guns[i].model = NULL;
}

/* every point of the model as near as GUN_NEAR and GUN_DEEP say to where
 * the picture's was: its vertices are bytes */
static qboolean GunNear (float a[3][4], float b[3][4])
{
	int		i;
	float	d, most;

	for (i=2 ; i>=0 ; i--)
	{
		most = i == 2 ? GUN_DEEP : GUN_NEAR;
		d = fabsf (a[i][3] - b[i][3]);
		if (d > most)
			return false;
		d += 255 * (fabsf (a[i][0] - b[i][0]) + fabsf (a[i][1] - b[i][1]) +
				fabsf (a[i][2] - b[i][2]));
		if (d > most)
			return false;
	}
	return true;
}

/* a picture into the view, its colours through a row of the colormap */
static void GunPut (byte *p, byte *shade)
{
	unsigned	head;
	int			n, ofs;
	byte		*d;

	while ((head = *(unsigned *)p) != 0)
	{
		p += 4;
		n = head & 0xFFFF;
		ofs = head >> 16;
		d = d_viewbuffer + ofs;
		do
			*d++ = shade[*p++];
		while (--n);
		p = (byte *)(((int)p + 3) & ~3);
	}
}

/* the pixels the gun was just drawn in, those with a z, into g */
static void GunKeep (gun_t *g)
{
	int		u, v, u0, w, n, ofs;
	short	*pz;
	byte	*p, *s;

	if (gunpos + GUN_MOST > GUN_BYTES)
		gunpos = 0;
	p = gunbytes + gunpos;
	w = r_refdef.vrect.width;
	for (v = r_refdef.vrect.y ; v < r_refdef.vrectbottom ; v++)
	{
		pz = d_pzbuffer + d_zwidth * v + r_refdef.vrect.x;
		for (u=0 ; u<w ; )
		{
			if (!pz[u])
			{
				u++;
				while (u + 8 <= w && !((int)(pz + u) & 3) &&
						!(((int *)(pz + u))[0] | ((int *)(pz + u))[1] |
						((int *)(pz + u))[2] | ((int *)(pz + u))[3]))
					u += 8;
				continue;
			}
			u0 = u;
			while (u < w && pz[u])
				u++;
			n = u - u0;
			ofs = v * screenwidth + r_refdef.vrect.x + u0;
			if (p + n + 12 > gunbytes + gunpos + GUN_MOST)
				return;		// not kept: more runs than there is room for
			*(int *)p = (ofs << 16) | n;
			p += 4;
			s = d_viewbuffer + ofs;
			while (n--)
				*p++ = *s++;
			p = (byte *)(((int)p + 3) & ~3);
		}
	}
	*(int *)p = 0;
	p += 4;
	g->start = gunpos;
	g->end = gunpos = p - gunbytes;
	// the pictures it was written over
	for (n=0 ; n<GUNS ; n++)
		if (guns[n].model && guns[n].start < g->end && guns[n].end > g->start)
			guns[n].model = NULL;
	g->model = currententity->model;
}

/*
================
R_GunDraw

The gun, currententity, last of all
================
*/
void R_GunDraw (alight_t *light)
{
	int		i, l;
	vec3_t	above;
	gun_t	*g;
	byte	*shade;
	extern float	aliastransform[3][4];

	// id's light, as the row of the colormap that makes GUN_LIGHT into it:
	// a texel's light is all of it in proportion to the gun's, and row 32
	// leaves a colour as it is
	l = light->ambientlight;
	if (l > GUN_LIGHT)
		l = GUN_LIGHT;
	l = 64 - l * 32 / GUN_LIGHT;
	shade = (byte *)currententity->colormap + (l << 8);

	R_AliasGunSetup (above);
	for (i=0, g=guns ; i<GUNS ; i++, g++)
		if (g->model == currententity->model &&
			g->frame == currententity->frame &&
			g->skin == currententity->skinnum &&
			g->colormap == currententity->colormap &&
			GunNear (g->m, aliastransform))
		{
			GunPut (gunbytes + g->start, shade);
			return;
		}

	g = &guns[gunnext];
	if (++gunnext == GUNS)
		gunnext = 0;
	g->model = NULL;
	g->frame = currententity->frame;
	g->skin = currententity->skinnum;
	g->colormap = currententity->colormap;
	memcpy (g->m, aliastransform, sizeof (g->m));

	light->ambientlight = light->shadelight = GUN_LIGHT;
	light->plightvec = above;
	memset (d_pzbuffer + d_zwidth * r_refdef.vrect.y, 0,
			d_zwidth * r_refdef.vrect.height * sizeof (short));
	R_AliasDrawModel (light);
	GunKeep (g);
	if (g->model && l != 32)
		GunPut (gunbytes + g->start, shade);
}

/*
=============================================================================

FLAT SURFACES

d_flat: a surface far enough away is one colour, its texture's average in
the surface's own light, as doom8088 draws its floors: no surface cache, no
texture's steps, and a span is a fill. 0, never; 1, 2 and 3, those at mip
level 3, 2 and 1 and further; 4, all of them. Water and the sky keep their
textures.

=============================================================================
*/

/* The palette as the screen shows it: a TT's registers keep 4 bits of each
 * of red, green and blue (VID_SetPalette), so in the dark, where the steps
 * are wide, the nearest of id's colours can be another hue on the screen. */
static byte	shown[768];
static int	shown_made;

static void ShownPalette (void)
{
	int		i, c;

	for (i=0 ; i<768 ; i++)
	{
		c = host_basepal[i];
		if (!tt_falcon)
		{
			c = (c + 8) >> 4;
			if (c > 15)
				c = 15;
			c *= 17;
		}
		shown[i] = c;
	}
	shown_made = 1;
}

/* the palette's nearest colour to r, g and b, as the screen shows them */
static int NearestColour (int r, int g, int b)
{
	byte	*pal;
	int		i, d, best, bestd;
	short	dr, dg, db;

	best = 0;
	bestd = 0x7fffffff;
	for (i=0, pal=shown ; i<256 ; i++, pal+=3)
	{
		dr = pal[0] - r;
		dg = pal[1] - g;
		db = pal[2] - b;
		d = dr * dr + dg * dg + db * db;
		if (d < bestd)
		{
			bestd = d;
			best = i;
		}
	}
	return best;
}

/* A texture's average colour in one of 32 lights, as two of the palette's
 * colours to draw in turn: the nearest to the average of its smallest mip's
 * texels as that row of the colormap shows them, and the nearest to as far
 * the other side of the average, as the palette's own are few in the dark.
 * In the light, not before it: the colormap darkens each colour along its
 * own ramp, and the average's ramp isn't the texels'. */
static int __attribute__((noinline)) TextureFlat (texture_t *t, int level)
{
	byte		*p, *pal, *row;
	int			i, n, r, g, b, c1, c2;

	if (!shown_made)
		ShownPalette ();
	p = (byte *)t + t->offsets[3];
	n = (t->width >> 3) * (t->height >> 3);
	row = (byte *)vid.colormap + (((level << 1) | 1) << 8);
	r = g = b = 0;
	for (i=0 ; i<n ; i++)
	{
		pal = shown + row[p[i]] * 3;
		r += pal[0];
		g += pal[1];
		b += pal[2];
	}
	if (n)
	{
		r /= n;
		g /= n;
		b /= n;
	}
	c1 = NearestColour (r, g, b);
	pal = shown + c1 * 3;
	r += r - pal[0];
	g += g - pal[1];
	b += b - pal[2];
	c2 = NearestColour (r < 0 ? 0 : r, g < 0 ? 0 : g, b < 0 ? 0 : b);
	return (c1 << 8) | c2;
}

/* a surface's light with an explosion's on it: the average of its samples
 * as the surface cache would light it */
static int __attribute__((noinline)) FlatDlight (msurface_t *surf)
{
	int		i, size, light;

	r_drawsurf.surf = surf;
	for (i=0 ; i<MAXLIGHTMAPS ; i++)
		r_drawsurf.lightadj[i] = d_lightstylevalue[surf->styles[i]];
	R_BuildLightMap ();
	size = ((surf->extents[0] >> 4) + 1) * ((surf->extents[1] >> 4) + 1);
	light = 0;
	for (i=0 ; i<size ; i++)
		light += blocklights[i];
	return light / size;
}

/*
================
R_FlatColour

The colour of all of a surface, its texture's in the average of its light:
two colours, the first in the high byte, for tt_flatspans. The light is as
R_BuildLightMap makes a sample's, from the averages of the surface's
samples (Mod_LoadFaces).
================
*/
int R_FlatColour (msurface_t *surf)
{
	texture_t	*t;
	texflat_t	*f;
	int			i, light;

	t = R_TextureAnimation (surf->texinfo->texture);
	if (surf->dlightframe == r_framecount)
		light = FlatDlight (surf);
	else
	{
		light = 0;
		if (!r_fullbright.value && cl.worldmodel->lightdata)
		{
			light = r_refdef.ambientlight << 8;
			for (i=0 ; i<MAXLIGHTMAPS && surf->styles[i] != 255 ; i++)
				light += surf->avglight[i] *
						 d_lightstylevalue[surf->styles[i]];
		}
		light = (255*256 - light) >> (8 - VID_CBITS);
		if (light < (1 << 6))
			light = 1 << 6;
	}
	i = (light >> 9) & 31;
	f = TEX_FLAT (t);
	if (!(f->made & (1u << i)))
	{
		f->colours[i] = TextureFlat (t, i);
		f->made |= 1u << i;
	}
	return f->colours[i];
}

void R_EntNewMap (void)
{
	R_GunForget ();
	WorldForget ();
}

void R_EntInit (void)
{
	Cvar_RegisterVariable (&r_guncache);
	Cvar_RegisterVariable (&r_halfrows);
	Cvar_RegisterVariable (&r_keepworld);
	Cvar_RegisterVariable (&d_flat);
	if (tt_lean)
		return;
	checks = Hunk_AllocName (MAXCHECKS * sizeof (aliascheck_t), "checks");
	r_spots = Hunk_AllocName (MAXSPOTS * sizeof (partspot_t), "spots");
	kept = Hunk_AllocName (sizeof (worldkept_t), "world");
	gunbytes = Hunk_AllocName (GUN_BYTES, "gun");
}
