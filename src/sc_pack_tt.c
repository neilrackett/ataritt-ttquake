/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * TTQuake with a SidecarT: what goes in the level's pack, which the
 * cartridge makes from its own copies of the TT's paks
 * (quake_md_protocol.h, and the firmware's md_build.c).
 *
 * LEVEL's request lists the models the level may draw, as the client has
 * them (cl.model_precache, and the beams it loads when they are needed),
 * and the BSP files, the world's first, then the b_*.bsp of the boxes,
 * with each file's place in a pak HELLO named, as COM_FindFile would find
 * it. A file found loose, or in a pak the cartridge hasn't, can't go in:
 * the TT draws that level itself. The frame's records name a model by
 * its place in this list, and a skin or a sprite's frame by its place in
 * the model's, each group's in line.
 *
 * While the cartridge makes the pack, a box under the loading plaque
 * says what it is doing, and a bar how far it has got.
 */

#include "quakedef.h"
#include "r_local.h"
#include "tt.h"
#include "sc_tt.h"
#include "quake_md_protocol.h"

static model_t	*models[MD_MAX_PACK_MODELS];
static int		nummodels;
static model_t	*bsps[MD_MAX_BSPS];
static int		numbsps;

/*
==============================================================================

THE BOX

Making a level's pack can take tens of seconds, with the loading plaque
up and nothing else moving, so a box under the plaque says what the
cartridge is doing, and a bar how far it has got. Twice a second, dots
after the step move on, while the TT waits.

==============================================================================
*/

static const char	*step;		// what is being done, or NULL
static int		bar;			// of 256
static int		dots;
static unsigned long	boxdrawn;	// TT_HZ200 when the box was drawn

/* the whole box with its title, or the step and the bar again */
static void Pk_ShowBox (qboolean whole)
{
	char	text[48];

	sprintf (text, "%s%.*s%*s", step, dots, "...", 3 - dots, "");
	VID_TT_Box (whole ? "Quake Accelerator" : NULL, text, bar);
	boxdrawn = TT_HZ200;
}

/* a step, and the bar at "at" */
void SC_PackBox (const char *name, int at)
{
	qboolean	whole = !step;

	step = name;
	if (!step)
		return;
	bar = at;
	Pk_ShowBox (whole);
}

/* the box again, after half a second */
void SC_PackWaiting (void)
{
	if (step && TT_HZ200 - boxdrawn >= 100)
	{
		dots = (dots + 1) & 3;
		Pk_ShowBox (false);
	}
}

/*
==============================================================================

THE REQUEST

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
	bsps[numbsps++] = cl.worldmodel;
	for (i = 1; i < nummodels; i++)
	{
		m = models[i];
		if (!m || m->type != mod_brush || m->name[0] == '*' ||
				m == cl.worldmodel)
			continue;
		for (j = 0; j < numbsps; j++)
			if (bsps[j] == m)
				break;
		if (j < numbsps)
			continue;
		if (numbsps < MD_MAX_BSPS)
			bsps[numbsps++] = m;
		else
			models[i] = NULL;
	}
	for (i = 1; i < nummodels; i++)
		if (models[i])
			models[i]->scindex = i;
}

/* a file's place in a pak HELLO named, into a request's MD_LF_*: false,
 * and why, if it isn't in one */
static qboolean Pk_File (unsigned short *f, char *name, char *why,
		int whysize)
{
	char	*pak = NULL;
	int		pos = 0, len, i;

	len = COM_FilePlace (name, &pak, &pos);
	i = len < 0 ? -1 : SC_PakIndex (pak);
	if (i < 0)
	{
		Q_strncpy (why, va ("%.64s isn't in the paks it has", name),
				whysize - 1);
		why[whysize - 1] = 0;
		return false;
	}
	f[MD_LF_PAK] = i;
	md_put32 (f + MD_LF_POS, pos);
	md_put32 (f + MD_LF_LEN, len);
	return true;
}

int SC_LevelRequest (unsigned short *req, int max, char *why, int whysize)
{
	unsigned short	*q;
	model_t	*m;
	int		i, j, words;

	Pk_Models ();
	words = MD_LEVEL_WORDS (numbsps, nummodels);
	if (words > max)
	{
		Q_strncpy (why, "the level has too many models", whysize);
		return 0;
	}
	memset (req, 0, words * 2);
	req[MD_LV_NUMMODELS] = nummodels;
	req[MD_LV_NUMBSPS] = numbsps;
	if (!Pk_File (req + MD_LV_COLORMAP, "gfx/colormap.lmp", why, whysize))
		return 0;
	for (i = 0; i < numbsps; i++)
		if (!Pk_File (req + MD_LV_FILES + i * MD_LF_WORDS, bsps[i]->name, why,
				whysize))
			return 0;
	q = req + MD_LV_FILES + numbsps * MD_LF_WORDS;
	for (i = 0; i < nummodels; i++, q += MD_LM_WORDS)
	{
		m = models[i];
		if (!m)
			continue;	// MD_MOD_NONE
		switch (m->type)
		{
		case mod_brush:
			// "*n" is the world's submodel n; a b_*.bsp, its own first
			q[MD_LM_TYPE] = MD_MOD_BRUSH;
			j = 0;
			if (m->name[0] == '*')
				q[MD_LM_SUB] = atoi (m->name + 1);
			else
				for (j = 0; j < numbsps; j++)
					if (bsps[j] == m)
						break;
			md_put32 (q + MD_LM_FILE + MD_LF_POS, j);
			break;
		case mod_alias:
			q[MD_LM_TYPE] = MD_MOD_ALIAS;
			if (!Pk_File (q + MD_LM_FILE, m->name, why, whysize))
				return 0;
			break;
		case mod_sprite:
			q[MD_LM_TYPE] = MD_MOD_SPRITE;
			if (!Pk_File (q + MD_LM_FILE, m->name, why, whysize))
				return 0;
			break;
		}
	}
	return words;
}
