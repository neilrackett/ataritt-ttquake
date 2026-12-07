/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * TTQUAKE with a SidecarT: the level's pack, built from what the client
 * has loaded, for the cartridge to draw from (quake_md_protocol.h).
 *
 * The pack is made three times over, each the same bytes in the same
 * places: once to measure it (and lay it out), once for its sum, which
 * becomes its id, so that a level the cartridge already holds is not sent
 * again, and once to send it, 2 KB a command, each once the cartridge has
 * written the one before to flash.
 *
 * What goes in: the BSPs (the world, and b_*.bsp for the boxes), without
 * the hulls, the visibility or the edges, each face a list of its corners;
 * the light; the textures' mips 1 to 3 (the view is at most 160 pixels
 * across), the sky's and the water's mip 0; the alias models' triangles
 * and skins, at half size, but not their frames, which the TT sends as
 * each entity's pose; the sprites. If that is more than the flash holds,
 * the light goes to 4 bits a sample, then the textures lose mip 1, then
 * the skins go to a quarter.
 */

#include "quakedef.h"
#include "r_local.h"
#include "tt.h"
#include "sc_tt.h"
#include "quake_md_protocol.h"

#define PASS_SIZE	0
#define PASS_HASH	1
#define PASS_SEND	2

// a BSP's lumps, in md_pbsp_t's order
enum { L_PLANES, L_VERTS, L_NODES, L_LEAFS, L_MARKS, L_FACES, L_VERTLIST,
	L_TEXINFO, L_TEXTURES, L_LIGHT, L_SUBMODELS, L_NUM };

typedef struct
{
	model_t			*mod;
	int				numleafs;		// all, leaf 0 and the submodels' too
	int				firstsurface;
	unsigned long	o[L_NUM], n[L_NUM];
} pbsp_t;

static int		pass;
static unsigned long	pos;
static md_sum_t	sum;
static unsigned char	chunk[MD_CMD_MAX_BYTES];
static int		chunkn;
static unsigned long	chunkpos;
static qboolean	sendfail;

static unsigned long	packid, packsize;

// the quality
static qboolean	light4;			// light in 4 bits a sample
static int		dropn;			// textures without mip 1: drops[0..dropn)
static int		skinshift;		// skins at a half (1) or a quarter (2)

static model_t	*models[MD_MAX_PACK_MODELS];
static int		nummodels;
static unsigned long	modelofs[MD_MAX_PACK_MODELS];
static pbsp_t	bsps[MD_MAX_BSPS];
static int		numbsps;
static int		numsurfaces;
static unsigned long	colormapofs;

// the textures that can do without mip 1, those least seen first
#define MAXDROPS	512
static texture_t	*drops[MAXDROPS];
static int		numdrops;

/*
==============================================================================

THE BYTES

==============================================================================
*/

static void Pk_Flush (void)
{
	if (!chunkn)
		return;
	md_sum (&sum, chunk, chunkn);
	if (pass == PASS_SEND && !sendfail)
		if (SC_PackSend (chunk, chunkn, chunkpos, packid))
			sendfail = true;
	chunkpos += chunkn;
	chunkn = 0;
}

static void Pk_Out (const void *p, long n)
{
	const unsigned char	*b = p;
	long	take;

	pos += n;
	if (pass == PASS_SIZE)
		return;
	while (n)
	{
		take = sizeof (chunk) - chunkn;
		if (take > n)
			take = n;
		memcpy (chunk + chunkn, b, take);
		chunkn += take;
		b += take;
		n -= take;
		if (chunkn == sizeof (chunk))
			Pk_Flush ();
	}
}

static void Pk_8 (int v)
{
	unsigned char	b = v;

	Pk_Out (&b, 1);
}

static void Pk_16 (int v)
{
	unsigned char	b[2];

	b[0] = v;
	b[1] = v >> 8;
	Pk_Out (b, 2);
}

static void Pk_32 (unsigned long v)
{
	unsigned char	b[4];

	b[0] = v;
	b[1] = v >> 8;
	b[2] = v >> 16;
	b[3] = v >> 24;
	Pk_Out (b, 4);
}

static void Pk_F (float f)
{
	union { float f; unsigned long u; } v;

	v.f = f;
	Pk_32 (v.u);
}

static void Pk_Zeros (long n)
{
	static const unsigned char	zero[64];

	while (n > 0)
	{
		Pk_Out (zero, n > 64 ? 64 : n);
		n -= 64;
	}
}

static void Pk_Pad (void)
{
	Pk_Zeros ((4 - (pos & 3)) & 3);
}

/* in the measuring pass, n bytes that needn't be made */
static qboolean Pk_Skip (long n)
{
	if (pass != PASS_SIZE)
		return false;
	pos += n;
	return true;
}

/*
==============================================================================

THE BSPS

==============================================================================
*/

/* the leaves the nodes reach: the world's, and its submodels' after */
static int Pk_NumLeafs (model_t *m)
{
	int		i, j, n, l;
	mnode_t	*node;

	n = m->numleafs + 1;
	for (i = 0, node = m->nodes; i < m->numnodes; i++, node++)
		for (j = 0; j < 2; j++)
			if (node->children[j]->contents < 0)
			{
				l = (mleaf_t *)node->children[j] - m->leafs;
				if (l + 1 > n)
					n = l + 1;
			}
	return n;
}

static int Pk_TexIndex (model_t *m, texture_t *tx)
{
	int		i;

	if (!tx)
		return -1;
	if (tx == r_notexture_mip)
		return m->numtextures;
	for (i = 0; i < m->numtextures; i++)
		if (m->textures[i] == tx)
			return i;
	return -1;
}

/* which of a texture's mips go in: bit m for mip m */
static int Pk_Mips (texture_t *tx)
{
	int		i;

	if (!Q_strncmp (tx->name, "sky", 3) || tx->name[0] == '*')
		return 1;
	for (i = 0; i < dropn; i++)
		if (drops[i] == tx)
			return 12;
	return 14;
}

/* the textures with a mip 1 to leave out, by the area of the faces they
   cover for each texel, the least first */
static void Pk_Drops (void)
{
	static float	tiles[MAXDROPS];
	int		b, i, j;
	model_t	*m;
	texture_t	*tx;
	msurface_t	*s;
	float	t;

	numdrops = 0;
	for (b = 0; b < numbsps; b++)
	{
		m = bsps[b].mod;
		for (i = 0; i < m->numtextures; i++)
		{
			tx = m->textures[i];
			if (tx && Pk_Mips (tx) != 1 && numdrops < MAXDROPS)
			{
				drops[numdrops] = tx;
				tiles[numdrops++] = 0;
			}
		}
		for (i = 0, s = m->surfaces; i < m->numsurfaces; i++, s++)
			for (j = 0; j < numdrops; j++)
				if (drops[j] == s->texinfo->texture)
				{
					tiles[j] += (float)s->extents[0] * s->extents[1];
					break;
				}
	}
	for (i = 0; i < numdrops; i++)
		tiles[i] /= (float)drops[i]->width * drops[i]->height;
	for (i = 1; i < numdrops; i++)
	{
		tx = drops[i];
		t = tiles[i];
		for (j = i; j > 0 && tiles[j - 1] > t; j--)
		{
			drops[j] = drops[j - 1];
			tiles[j] = tiles[j - 1];
		}
		drops[j] = tx;
		tiles[j] = t;
	}
}

static void Pk_Make (void);

/* the pack's size, with mip 1 left out of as few of drops[0..numdrops)
   as make it fit */
static void Pk_Fit (unsigned long max)
{
	long	over;

	dropn = 0;
	pass = PASS_SIZE;
	Pk_Make ();
	while (pos > max && dropn < numdrops)
	{
		for (over = pos - max; over > 0 && dropn < numdrops; dropn++)
			over -= ((drops[dropn]->width >> 1) * (drops[dropn]->height >> 1)
					+ 3) & ~3;
		Pk_Make ();
	}
}

static int Pk_FaceLight (msurface_t *s)
{
	int		k, n;

	if (!s->samples || (s->flags & (SURF_DRAWSKY | SURF_DRAWTURB)))
		return 0;
	for (k = 0; k < MAXLIGHTMAPS && s->styles[k] != 255; k++)
		;
	n = ((s->extents[0] >> 4) + 1) * ((s->extents[1] >> 4) + 1);
	return k * md_light_bytes (n, light4);
}

float RadiusFromBounds (vec3_t mins, vec3_t maxs);	// model.c

static void Pk_Box (short *box)
{
	int		j;

	for (j = 0; j < 3; j++)
		Pk_16 ((box[j] - box[3 + j]) / 2);
	for (j = 0; j < 3; j++)
		Pk_16 ((box[j] + box[3 + j]) / 2);
}

static void Pk_Bsp (pbsp_t *b)
{
	model_t		*m = b->mod;
	int			i, j, k, n, e, v, t, mips, lpos, vpos, lo, hi, q;
	mplane_t	*pl;
	mnode_t		*node;
	mleaf_t		*leaf;
	msurface_t	*s;
	mtexinfo_t	*ti;
	texture_t	*tx;
	dmodel_t	*sm;
	byte		*src;
	unsigned long	dpos;
	unsigned char	nib[128];

	// planes
	b->o[L_PLANES] = pos;
	b->n[L_PLANES] = m->numplanes;
	if (!Pk_Skip (m->numplanes * 20))
		for (i = 0, pl = m->planes; i < m->numplanes; i++, pl++)
		{
			Pk_F (pl->normal[0]);
			Pk_F (pl->normal[1]);
			Pk_F (pl->normal[2]);
			Pk_F (pl->dist);
			Pk_8 (pl->type);
			Pk_8 (pl->signbits);
			Pk_16 (0);
		}

	// vertices, in eighths of a unit
	b->o[L_VERTS] = pos;
	b->n[L_VERTS] = m->numvertexes;
	if (!Pk_Skip (m->numvertexes * 6))
		for (i = 0; i < m->numvertexes; i++)
			for (j = 0; j < 3; j++)
				Pk_16 (m->vertexes[i].ipos[j]);
	Pk_Pad ();

	// nodes
	b->o[L_NODES] = pos;
	b->n[L_NODES] = m->numnodes;
	if (!Pk_Skip (m->numnodes * 28))
		for (i = 0, node = m->nodes; i < m->numnodes; i++, node++)
		{
			Pk_16 (0);
			Pk_16 (node->parent ? node->parent - m->nodes : -1);
			Pk_Box (node->box);
			Pk_16 (node->plane - m->planes);
			for (j = 0; j < 2; j++)
				if (node->children[j]->contents < 0)
					Pk_16 (-1 - ((mleaf_t *)node->children[j] - m->leafs));
				else
					Pk_16 (node->children[j] - m->nodes);
			Pk_16 (node->firstsurface);
			Pk_16 (node->numsurfaces);
			Pk_16 (0);
		}

	// leaves
	b->o[L_LEAFS] = pos;
	b->n[L_LEAFS] = b->numleafs;
	if (!Pk_Skip (b->numleafs * 20))
		for (i = 0, leaf = m->leafs; i < b->numleafs; i++, leaf++)
		{
			Pk_16 (leaf->contents);
			Pk_16 (leaf->parent ? leaf->parent - m->nodes : -1);
			Pk_Box (leaf->box);
			Pk_16 (leaf->nummarksurfaces ?
					leaf->firstmarksurface - m->marksurfaces : 0);
			Pk_16 (leaf->nummarksurfaces);
		}

	// the leaves' faces
	b->o[L_MARKS] = pos;
	b->n[L_MARKS] = m->nummarksurfaces;
	if (!Pk_Skip (m->nummarksurfaces * 2))
		for (i = 0; i < m->nummarksurfaces; i++)
			Pk_16 (m->marksurfaces[i] - m->surfaces);
	Pk_Pad ();

	// faces: their corners and light as they will be laid out
	b->o[L_FACES] = pos;
	b->n[L_FACES] = m->numsurfaces;
	lpos = vpos = 0;
	for (i = 0, s = m->surfaces; i < m->numsurfaces; i++, s++)
	{
		n = Pk_FaceLight (s);
		if (pass != PASS_SIZE)
		{
			Pk_16 (s->plane - m->planes);
			Pk_8 (s->flags & (SURF_PLANEBACK | SURF_DRAWSKY | SURF_DRAWTURB |
					SURF_DRAWTILED));
			Pk_8 (s->numedges);
			Pk_16 (vpos);
			Pk_16 (s->texinfo - m->texinfo);
			for (k = 0; k < 4; k++)
				Pk_8 (s->styles[k]);
			Pk_32 (n ? lpos : -1);
			Pk_16 (s->texturemins[0]);
			Pk_16 (s->texturemins[1]);
			Pk_16 (s->extents[0]);
			Pk_16 (s->extents[1]);
		}
		vpos += s->numedges;
		lpos += n;
	}
	Pk_Skip (m->numsurfaces * 24);

	// each face's corners, in order
	b->o[L_VERTLIST] = pos;
	b->n[L_VERTLIST] = vpos;
	if (!Pk_Skip (vpos * 2))
		for (i = 0, s = m->surfaces; i < m->numsurfaces; i++, s++)
			for (k = 0; k < s->numedges; k++)
			{
				e = m->surfedges[s->firstedge + k];
				Pk_16 (e >= 0 ? m->edges[e].v[0] : m->edges[-e].v[1]);
			}
	Pk_Pad ();

	b->o[L_TEXINFO] = pos;
	b->n[L_TEXINFO] = m->numtexinfo;
	if (!Pk_Skip (m->numtexinfo * 40))
		for (i = 0, ti = m->texinfo; i < m->numtexinfo; i++, ti++)
		{
			for (j = 0; j < 2; j++)
				for (k = 0; k < 4; k++)
					Pk_F (ti->vecs[j][k]);
			Pk_F (ti->mipadjust);
			t = Pk_TexIndex (m, ti->texture);
			Pk_16 (t < 0 ? m->numtextures : t);
			Pk_16 (ti->flags);
		}

	// textures: the table, then their mips; r_notexture_mip last
	b->o[L_TEXTURES] = pos;
	b->n[L_TEXTURES] = m->numtextures + 1;
	dpos = pos + b->n[L_TEXTURES] * 32;
	for (i = 0; i < b->n[L_TEXTURES]; i++)
	{
		tx = i < m->numtextures ? m->textures[i] : r_notexture_mip;
		if (!tx)
		{
			if (!Pk_Skip (32))
				Pk_Zeros (32);
			continue;
		}
		mips = Pk_Mips (tx);
		if (pass != PASS_SIZE)
		{
			Pk_16 (tx->width);
			Pk_16 (tx->height);
			Pk_16 (tx->anim_total);
			Pk_16 (tx->anim_min);
			Pk_16 (tx->anim_max);
			Pk_16 (Pk_TexIndex (m, tx->anim_next));
			Pk_16 (Pk_TexIndex (m, tx->alternate_anims));
			Pk_16 (0);
		}
		for (k = 0; k < MIPLEVELS; k++)
			if (mips & (1 << k))
			{
				if (pass != PASS_SIZE)
					Pk_32 (dpos);
				dpos += ((tx->width >> k) * (tx->height >> k) + 3) & ~3;
			}
			else if (pass != PASS_SIZE)
				Pk_32 (0);
		Pk_Skip (32);
	}
	for (i = 0; i < b->n[L_TEXTURES]; i++)
	{
		tx = i < m->numtextures ? m->textures[i] : r_notexture_mip;
		if (!tx)
			continue;
		mips = Pk_Mips (tx);
		for (k = 0; k < MIPLEVELS; k++)
			if (mips & (1 << k))
			{
				n = (tx->width >> k) * (tx->height >> k);
				if (!Pk_Skip (n))
					Pk_Out ((byte *)tx + tx->offsets[k], n);
				Pk_Pad ();
			}
	}

	// the light, face by face
	b->o[L_LIGHT] = pos;
	b->n[L_LIGHT] = lpos;
	if (!Pk_Skip (lpos))
		for (i = 0, s = m->surfaces; i < m->numsurfaces; i++, s++)
		{
			if (!Pk_FaceLight (s))
				continue;
			n = ((s->extents[0] >> 4) + 1) * ((s->extents[1] >> 4) + 1);
			for (k = 0; k < MAXLIGHTMAPS && s->styles[k] != 255; k++)
			{
				src = s->samples + k * n;
				if (!light4)
				{
					Pk_Out (src, n);
					continue;
				}
				// the least, the range, a nibble a sample
				lo = 255;
				hi = 0;
				for (j = 0; j < n; j++)
				{
					if (src[j] < lo)
						lo = src[j];
					if (src[j] > hi)
						hi = src[j];
				}
				Pk_8 (lo);
				Pk_8 (hi - lo);
				for (j = 0; j < n; j += 2)
				{
					q = hi > lo ? ((src[j] - lo) * 15 + ((hi - lo) >> 1)) /
							(hi - lo) : 0;
					v = 0;
					if (j + 1 < n && hi > lo)
						v = ((src[j + 1] - lo) * 15 + ((hi - lo) >> 1)) /
								(hi - lo);
					nib[(j >> 1) & 127] = (q << 4) | v;
					if (((j >> 1) & 127) == 127 || j + 2 >= n)
						Pk_Out (nib, ((j >> 1) & 127) + 1);
				}
			}
		}
	Pk_Pad ();

	b->o[L_SUBMODELS] = pos;
	b->n[L_SUBMODELS] = m->numsubmodels;
	if (!Pk_Skip (m->numsubmodels * 52))
		for (i = 0, sm = m->submodels; i < m->numsubmodels; i++, sm++)
		{
			for (j = 0; j < 3; j++)
				Pk_F (sm->mins[j]);
			for (j = 0; j < 3; j++)
				Pk_F (sm->maxs[j]);
			for (j = 0; j < 3; j++)
				Pk_F (sm->origin[j]);
			Pk_F (RadiusFromBounds (sm->mins, sm->maxs));
			Pk_32 (sm->headnode[0]);
			Pk_32 (sm->firstface);
			Pk_32 (sm->numfaces);
		}
}

/*
==============================================================================

THE MODELS

==============================================================================
*/

/* a model's place in the pack's list, or 0 if it isn't there */
int SC_ModelIndex (model_t *m)
{
	int		i = m->scindex;

	return i > 0 && i < nummodels && models[i] == m ? i : 0;
}

/* The pack lists an alias model's skins, and a sprite's frames, with each
 * group's in line: the place of the first of skin (or frame) n. */
int SC_FlatSkin (aliashdr_t *h, int n)
{
	maliasskindesc_t	*sd;
	int		i, flat = 0;

	sd = (maliasskindesc_t *)((byte *)h + h->skindesc);
	for (i = 0; i < n; i++)
		flat += sd[i].type == ALIAS_SKIN_GROUP ?
				((maliasskingroup_t *)((byte *)h + sd[i].skin))->numskins : 1;
	return flat;
}

int SC_FlatFrame (msprite_t *s, int n)
{
	int		i, flat = 0;

	for (i = 0; i < n; i++)
		flat += s->frames[i].type == SPR_SINGLE ? 1 :
				((mspritegroup_t *)s->frames[i].frameptr)->numframes;
	return flat;
}

/* the colour a skin has most of: the background where none of its
 * triangles are, which a texel at the edge of a part that is drawn must
 * not take when the skin is made smaller */
static int Pk_SkinBackground (const byte *src, int w, int h)
{
	static int	count[256];
	int		i, y, best = 0;

	// one texel in 64 is enough to find it
	memset (count, 0, sizeof (count));
	for (y = 0; y < h; y += 8)
	{
		const byte	*p = src + y * w, *e = p + w;

		for ( ; p < e; p += 8)
			count[*p]++;
	}
	for (i = 1; i < 256; i++)
		if (count[i] > count[best])
			best = i;
	return best;
}

/* the block of n x n texels at x, y, whose first is the background, as
 * one texel: its first that isn't, or else a texel next to the block
 * that isn't, so that a part that is drawn grows by a texel over the
 * background, as the smaller skin's coordinates are rounded down */
static int Pk_SkinTexel (const byte *skin, int w, int h, int x, int y,
		int n, int bg)
{
	const byte	*src = skin + y * w + x;
	int		i, j;

	for (j = 0; j < n; j++)
		for (i = 0; i < n; i++)
			if (src[j * w + i] != bg)
				return src[j * w + i];
	if (x + n < w && src[n] != bg)
		return src[n];
	if (y + n < h && src[n * w] != bg)
		return src[n * w];
	if (x > 0 && src[-1] != bg)
		return src[-1];
	if (y > 0 && src[-w] != bg)
		return src[-w];
	return bg;
}

static void Pk_Skin (byte *src, int w, int h)
{
	static byte	row[512];
	const byte	*p;
	int		sw = w >> skinshift, sh = h >> skinshift, x, y, bg;

	if (sw > (int)sizeof (row))
		sw = sizeof (row);
	if (Pk_Skip (sw * sh))
	{
		Pk_Pad ();
		return;
	}
	bg = Pk_SkinBackground (src, w, h);
	for (y = 0; y < sh; y++)
	{
		p = src + (y << skinshift) * w;
		if (skinshift == 1)
		{
			// half size, as Pk_SkinTexel, in line
			const byte	*q = p + w;
			const byte	*above = y ? p - w : NULL;
			const byte	*below = 2 * y + 2 < h ? q + w : NULL;
			int			t;

			for (x = 0; x < sw; x++, p += 2, q += 2)
			{
				t = p[0];
				if (t == bg)
				{
					if (p[1] != bg)
						t = p[1];
					else if (q[0] != bg)
						t = q[0];
					else if (q[1] != bg)
						t = q[1];
					else if (2 * x + 2 < w && p[2] != bg)
						t = p[2];
					else if (below && below[2 * x] != bg)
						t = below[2 * x];
					else if (x && p[-1] != bg)
						t = p[-1];
					else if (above && above[2 * x] != bg)
						t = above[2 * x];
				}
				row[x] = t;
			}
		}
		else
			for (x = 0; x < sw; x++, p += 1 << skinshift)
				row[x] = *p != bg ? *p : Pk_SkinTexel (src, w, h,
						x << skinshift, y << skinshift, 1 << skinshift, bg);
		Pk_Out (row, sw);
	}
	Pk_Pad ();
}

static void Pk_Alias (model_t *mod)
{
	aliashdr_t		*h;
	mdl_t			*pm;
	stvert_t		*st;
	mtriangle_t		*tri;
	maliasskindesc_t	*sd;
	maliasskingroup_t	*sg;
	int				i, j, nskins, sw, sh;
	unsigned long	base, stofs, triofs, skinofs;

	h = Mod_Extradata (mod);
	pm = (mdl_t *)((byte *)h + h->model);
	st = (stvert_t *)((byte *)h + h->stverts);
	tri = (mtriangle_t *)((byte *)h + h->triangles);
	nskins = SC_FlatSkin (h, pm->numskins);
	sw = pm->skinwidth >> skinshift;
	sh = pm->skinheight >> skinshift;
	if (sw > 512)
		sw = 512;

	base = pos;
	stofs = base + 48;
	triofs = stofs + pm->numverts * 4;
	skinofs = (triofs + pm->numtris * 6 + 3) & ~3;

	if (!Pk_Skip (skinofs - base))
	{
		for (j = 0; j < 3; j++)
			Pk_F (pm->scale[j]);
		for (j = 0; j < 3; j++)
			Pk_F (pm->scale_origin[j]);
		Pk_16 (pm->numverts);
		Pk_16 (pm->numtris);
		Pk_16 (nskins);
		Pk_16 (sw);
		Pk_16 (sh);
		Pk_16 ((int)(pm->size + 0.5));
		Pk_32 (stofs);
		Pk_32 (triofs);
		Pk_32 (skinofs);
		for (i = 0; i < pm->numverts; i++)
		{
			Pk_16 (((st[i].s >> 16) >> skinshift) |
					(st[i].onseam ? MD_STV_ONSEAM : 0));
			Pk_16 ((st[i].t >> 16) >> skinshift);
		}
		for (i = 0; i < pm->numtris; i++)
		{
			Pk_16 (tri[i].vertindex[0] |
					(tri[i].facesfront ? MD_TRI_FRONT : 0));
			Pk_16 (tri[i].vertindex[1]);
			Pk_16 (tri[i].vertindex[2]);
		}
		Pk_Pad ();
	}

	sd = (maliasskindesc_t *)((byte *)h + h->skindesc);
	for (i = 0; i < pm->numskins; i++)
		if (sd[i].type == ALIAS_SKIN_GROUP)
		{
			sg = (maliasskingroup_t *)((byte *)h + sd[i].skin);
			for (j = 0; j < sg->numskins; j++)
				Pk_Skin ((byte *)h + sg->skindescs[j].skin, pm->skinwidth,
						pm->skinheight);
		}
		else
			Pk_Skin ((byte *)h + sd[i].skin, pm->skinwidth, pm->skinheight);
}

static mspriteframe_t *Pk_SpriteFrame (msprite_t *s, int flat)
{
	mspritegroup_t	*g;
	int		i;

	for (i = 0; i < s->numframes; i++)
	{
		if (s->frames[i].type == SPR_SINGLE)
		{
			if (!flat--)
				return s->frames[i].frameptr;
			continue;
		}
		g = (mspritegroup_t *)s->frames[i].frameptr;
		if (flat < g->numframes)
			return g->frames[flat];
		flat -= g->numframes;
	}
	return NULL;
}

static void Pk_Sprite (model_t *mod)
{
	msprite_t		*s = mod->cache.data;
	mspriteframe_t	*f;
	int				i, n;
	unsigned long	dpos;

	n = SC_FlatFrame (s, s->numframes);

	Pk_16 (s->type);
	Pk_16 (n);
	Pk_16 (s->maxwidth);
	Pk_16 (s->maxheight);
	Pk_F (s->beamlength);
	Pk_32 (pos + 4);
	dpos = pos + n * 24;
	for (i = 0; i < n; i++)
	{
		f = Pk_SpriteFrame (s, i);
		Pk_16 (f->width);
		Pk_16 (f->height);
		Pk_F (f->up);
		Pk_F (f->down);
		Pk_F (f->left);
		Pk_F (f->right);
		Pk_32 (dpos);
		dpos += (f->width * f->height + 3) & ~3;
	}
	for (i = 0; i < n; i++)
	{
		f = Pk_SpriteFrame (s, i);
		if (!Pk_Skip (f->width * f->height))
			Pk_Out (f->pixels, f->width * f->height);
		Pk_Pad ();
	}
}

/*
==============================================================================

THE PACK

==============================================================================
*/

static void Pk_Make (void)
{
	int		i, j;
	model_t	*m;

	pos = 0;
	chunkn = 0;
	chunkpos = 0;
	sum.a = sum.b = 0;
	sendfail = false;

	// the header
	Pk_32 (MD_PACK_MAGIC);
	Pk_32 (MD_PACK_VERSION);
	Pk_32 (pass == PASS_SEND ? packid : 0);
	Pk_32 (packsize);
	Pk_32 (nummodels);
	Pk_32 (MD_PACK_HEADER_BYTES);
	Pk_32 (numbsps);
	Pk_32 (MD_PACK_HEADER_BYTES + nummodels * 8);
	Pk_32 (numsurfaces);
	Pk_32 (light4 ? MD_PKF_LIGHT4 : 0);
	Pk_32 (colormapofs);
	Pk_Zeros (MD_PACK_HEADER_BYTES - pos);

	// the models
	for (i = 0; i < nummodels; i++)
	{
		m = models[i];
		if (!m)
		{
			Pk_16 (MD_MOD_NONE);
			Pk_16 (0);
			Pk_32 (0);
			continue;
		}
		switch (m->type)
		{
		case mod_brush:
			Pk_16 (MD_MOD_BRUSH);
			if (m->name[0] == '*')
			{
				Pk_16 (Q_atoi (m->name + 1));
				Pk_32 (0);
				break;
			}
			for (j = 0; j < numbsps; j++)
				if (bsps[j].mod == m)
					break;
			Pk_16 (0);
			Pk_32 (j);
			break;
		case mod_alias:
			Pk_16 (MD_MOD_ALIAS);
			Pk_16 (0);
			Pk_32 (modelofs[i]);
			break;
		case mod_sprite:
			Pk_16 (MD_MOD_SPRITE);
			Pk_16 (0);
			Pk_32 (modelofs[i]);
			break;
		default:
			Pk_16 (MD_MOD_NONE);
			Pk_16 (0);
			Pk_32 (0);
			break;
		}
	}

	// the BSPs' lumps, as the last pass laid them out
	for (i = 0; i < numbsps; i++)
	{
		for (j = 0; j < L_NUM; j++)
		{
			Pk_32 (bsps[i].o[j]);
			Pk_32 (bsps[i].n[j]);
		}
		Pk_32 (bsps[i].firstsurface);
		Pk_32 (0);
	}

	colormapofs = pos;
	Pk_Out (host_colormap, 64 * 256);

	for (i = 0; i < numbsps; i++)
		Pk_Bsp (&bsps[i]);

	for (i = 0; i < nummodels; i++)
	{
		m = models[i];
		if (!m)
			continue;
		if (m->type == mod_alias)
		{
			modelofs[i] = pos;
			Pk_Alias (m);
		}
		else if (m->type == mod_sprite)
		{
			modelofs[i] = pos;
			Pk_Sprite (m);
		}
	}
	Pk_Pad ();
	Pk_Flush ();
}

/* the models the level may draw: the client's, and the beams it loads
 * when they are needed (cl_tent.c) */
static void Pk_Models (void)
{
	static char	*extra[] = {"progs/bolt.mdl", "progs/bolt2.mdl",
			"progs/bolt3.mdl", "progs/beam.mdl"};
	int		i, j;
	model_t	*m;
	aliashdr_t	*h;

	nummodels = 1;
	models[0] = NULL;
	for (i = 1; i < MAX_MODELS && cl.model_precache[i]; i++)
		models[nummodels++] = cl.model_precache[i];
	for (i = 0; i < (int)(sizeof (extra) / sizeof (extra[0])); i++)
	{
		m = Mod_ForName (extra[i], false);
		if (!m)
			continue;
		for (j = 1; j < nummodels; j++)
			if (models[j] == m)
				break;
		if (j == nummodels && nummodels < MD_MAX_PACK_MODELS)
			models[nummodels++] = m;
	}

	// those the cartridge can't draw are left out, and not sent
	for (i = 1; i < nummodels; i++)
		if (models[i]->type == mod_alias)
		{
			h = Mod_Extradata (models[i]);
			if (((mdl_t *)((byte *)h + h->model))->numverts >
					MD_MAX_ALIAS_VERTS)
				models[i] = NULL;
		}

	numbsps = 0;
	numsurfaces = 0;
	bsps[numbsps++].mod = cl.worldmodel;
	for (i = 1; i < nummodels; i++)
	{
		m = models[i];
		if (!m || m->type != mod_brush || m->name[0] == '*' ||
				m == cl.worldmodel)
			continue;
		for (j = 0; j < numbsps; j++)
			if (bsps[j].mod == m)
				break;
		if (j < numbsps)
			continue;
		if (numbsps < MD_MAX_BSPS)
			bsps[numbsps++].mod = m;
		else
			models[i] = NULL;
	}
	for (i = 1; i < nummodels; i++)
		if (models[i])
			models[i]->scindex = i;
	for (i = 0; i < numbsps; i++)
	{
		bsps[i].numleafs = Pk_NumLeafs (bsps[i].mod);
		bsps[i].firstsurface = numsurfaces;
		numsurfaces += bsps[i].mod->numsurfaces;
	}
}

/* what the pack can't hold: a reason, or NULL */
static char *Pk_Check (void)
{
	static char	why[80];
	int		i, j, k;
	model_t	*m;

	for (i = 0; i < numbsps; i++)
	{
		m = bsps[i].mod;
		for (j = 0; j < m->numvertexes; j++)
			for (k = 0; k < 3; k++)
				if (m->vertexes[j].ipos[k] < -32768 ||
						m->vertexes[j].ipos[k] > 32767)
				{
					sprintf (why, "%s reaches too far", m->name);
					return why;
				}
		if (m->numsurfedges > 65535 || m->numsurfaces > 65535 ||
				bsps[i].numleafs > 32767 || m->numnodes > 32767)
		{
			sprintf (why, "%s is too large", m->name);
			return why;
		}
	}
	return NULL;
}

/*
================
SC_BuildPack

The level to the cartridge: true once it is in its flash, in use
================
*/
qboolean SC_BuildPack (char *why, int whysize)
{
	unsigned long	max, t0;
	int		tier, rc;
	char	*err, quality[80];

	t0 = TT_HZ200;
	Pk_Models ();
	err = Pk_Check ();
	if (err)
	{
		Q_strncpy (why, err, whysize);
		return false;
	}

	// what it gives up to fit: the light's precision, then mip 1 of the
	// textures least seen, then the skins' size
	max = SC_PackMax ();
	numdrops = 0;
	for (tier = 0; tier < 4; tier++)
	{
		light4 = tier >= 1;
		skinshift = tier >= 3 ? 2 : 1;
		if (tier == 2)
			Pk_Drops ();
		Pk_Fit (max);
		if (pos <= max)
			break;
	}
	if (tier == 4)
	{
		sprintf (why, "the level needs %lu KB of flash, of %lu", pos >> 10,
				max >> 10);
		return false;
	}
	packsize = pos;

	pass = PASS_HASH;
	packid = 0;
	Pk_Make ();
	packid = (md_sum_value (&sum) ^ (packsize * 2654435761UL)) | 1;

	rc = SC_PackBegin (packid, packsize);
	if (rc < 0)
	{
		sprintf (why, "it couldn't make room for the level");
		return false;
	}
	if (rc == 0)
	{
		pass = PASS_SEND;
		Pk_Make ();
		if (sendfail || pos != packsize)
		{
			sprintf (why, "the level didn't arrive");
			return false;
		}
		if (SC_PackEnd (packid, md_sum_value (&sum)))
		{
			sprintf (why, "the level arrived damaged");
			return false;
		}
	}
	quality[0] = 0;
	if (light4)
		strcat (quality, ", light in 4 bits");
	if (dropn)
		sprintf (quality + strlen (quality), ", no mip 1 in %d of %d textures",
				dropn, numdrops);
	if (skinshift > 1)
		strcat (quality, ", quarter skins");
	Con_Printf ("SidecarT: %s, %lu KB%s, %s in %.1f s\n", cl.worldmodel->name,
			packsize >> 10, quality, rc ? "in its flash already" : "sent",
			(TT_HZ200 - t0) / 200.0);
	return true;
}
