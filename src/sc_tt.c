/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * TTQuake with a SidecarT (sc_tt.h): finding the cartridge, the frame's
 * records, and VID_Update's side of each frame. The transport and its
 * lessons are atarist-rott's (rott/sidecart_md.c): commands retried with
 * a fresh token, waits of about a quarter of a second, the data cache off
 * while the cartridge is read, and the TT's own renderer, with the reason
 * on screen, once the cartridge stops answering.
 */

#include "quakedef.h"
#include "r_local.h"
#include "tt.h"
#include "sc_tt.h"
#include "quake_md_protocol.h"

cvar_t	sc_draw = {"sc_draw", "1"};
cvar_t	sc_pipeline = {"sc_pipeline", "1"};
cvar_t	sc_stats = {"sc_stats", "0"};

extern cvar_t	r_drawviewmodel;
extern cvar_t	r_particles;
extern cvar_t	d_mipcap;
extern cvar_t	sv_gravity;

/* The token wait's passes: about a second for the first contact, a
 * quarter after (ROTT's, for a 68030, which reads the cartridge four
 * times as often as an 8 MHz 68000) */
#define TIMEOUT_DETECT	(0x00040000L << 2)
#define TIMEOUT_NORMAL	(0x0000C000L << 2)
#define RETRIES		3

long			sc_timeout = TIMEOUT_DETECT;
unsigned long	sc_token_salt;

#define STATUS		((volatile unsigned short *)(MD_ROM4_BASE + MD_STATUS_OFFSET))
#define ROM4B(off)	(*(volatile unsigned char *)(MD_ROM4_BASE + (off)))

static qboolean	sc_present;		// it answered HELLO
static qboolean	sc_ready;		// this level's pack is in its flash
static qboolean	sc_failed;		// it stopped answering: the TT draws
static unsigned long	sc_packid;
static unsigned short	sc_ask;

// this frame's records, made by SC_RenderView, sent by SC_SendFrame
static unsigned short	rec[MD_FRAME_MAX_BYTES / 2];
static int		recn;
static int		rec_ents;		// MD_REC_ENT records
static qboolean	rec_made;
static unsigned short	rec_ovf;

// particle effects since the last frame
#define PARTWORDS	1024
static unsigned short	parts[PARTWORDS];
static int		partn;

// the frame the cartridge is drawing
static unsigned short	sc_seq;			// the last sent
static unsigned short	sc_inflight;	// 0 for none
static int		sc_inflight_w, sc_inflight_h;

// sc_stats: the most of each count in a frame (MD_ST_EDGES on), and every
// overflow
#define ST_COUNTS	(MD_ST_PARTS - MD_ST_EDGES + 1)
static int		st_frames;
static unsigned long	st_wait, st_render, st_words, st_t0;
static unsigned		st_max[ST_COUNTS], st_ovf;

/*
==============================================================================

THE CARTRIDGE

==============================================================================
*/

/* the 68030's data cache off and empty while the cartridge is read: a
 * read the cache answered would never reach it */
#define CACR_ED		0x0100
#define CACR_CD		0x0800

static int		bus_depth;
static unsigned long	bus_cacr;

void SC_BusBegin (void)
{
	if (bus_depth++)
		return;
	bus_cacr = sc_cacr_swap (~CACR_ED, CACR_CD);
}

void SC_BusEnd (void)
{
	if (--bus_depth)
		return;
	sc_cacr_put (bus_cacr | CACR_CD);
}

static unsigned long SC_Ticks (void)
{
	return TT_HZ200;
}

/* A freshly booted cartridge can lose the first command to the bus
 * settling (md-js, stdoom): wait once before it */
static void SC_Settle (void)
{
	unsigned long t = SC_Ticks ();

	while (SC_Ticks () - t < 10)
		;
}

static int SC_Command (long cmd, const void *buf, int bytes, long d3, long d4,
		long d5)
{
	int		i, rc = -1;

	SC_BusBegin ();
	for (i = 0; i < RETRIES && rc; i++)
		rc = sc_write (cmd, buf, bytes, d3, d4, d5);
	SC_BusEnd ();
	return rc;
}

static unsigned long SC_Status32 (int word)
{
	unsigned short	lo, hi;

	do
	{
		hi = STATUS[word + 1];
		lo = STATUS[word];
	} while (hi != STATUS[word + 1]);
	return ((unsigned long)hi << 16) | lo;
}

/* a command the TT waits on: sent with an ask word, then the wait until
 * the cartridge has run it (MD_ST_ANSWER); 0, or -1 */
static int SC_Ask (long cmd, long d3, long d4, int seconds)
{
	static unsigned short	zero;
	unsigned long	t;
	int		rc;

	if (!sc_ask)
		sc_ask = (unsigned short)(SC_Ticks () * 2654435761UL >> 16) | 1;
	sc_ask += 2;
	SC_BusBegin ();
	rc = SC_Command (cmd, &zero, 2, d3, d4, sc_ask);
	if (!rc)
	{
		t = SC_Ticks ();
		while (STATUS[MD_ST_ANSWER] != sc_ask)
		{
			if (SC_Ticks () - t > 200 * seconds)
			{
				rc = -1;
				break;
			}
			SC_PackWaiting ();
		}
	}
	SC_BusEnd ();
	return rc;
}

static void SC_Result (char *buf, int size)
{
	int		i;

	SC_BusBegin ();
	for (i = 0; i < size - 1 && i < MD_RESULT_SIZE - 1; i++)
	{
		buf[i] = ROM4B (MD_RESULT_OFFSET + i);
		if (!buf[i])
			break;
	}
	buf[i] = 0;
	SC_BusEnd ();
}

/* gives up on the cartridge for good: the TT draws from now on, or in
 * lean mode (tt.h), which has nothing to draw from, the game stops */
static void SC_Fail (const char *why)
{
	if (tt_lean)
		Sys_Error ("The Quake Accelerator failed: %s", why);
	if (sc_failed)
		return;
	sc_failed = true;
	sc_inflight = 0;
	Con_Printf ("SidecarT: %s; the TT draws the view\n", why);
}

qboolean SC_Active (void)
{
	return sc_present && sc_ready && !sc_failed &&
			(sc_draw.value || tt_lean) && cl.worldmodel;
}

/*
==============================================================================

STARTING

==============================================================================
*/

static void SC_Info_f (void)
{
	char	text[MD_RESULT_SIZE];

	if (!sc_present)
	{
		Con_Printf ("SidecarT: none\n");
		return;
	}
	SC_Result (text, sizeof (text));
	SC_BusBegin ();
	Con_Printf ("%s\n", text);
	Con_Printf ("pack %08lx (%s), %d KB of flash for one\n",
			SC_Status32 (MD_ST_PACK_ID), sc_ready ? "this level's" : "not in use",
			STATUS[MD_ST_PACK_MAX_KB]);
	Con_Printf ("errors %04x, commands %u, checksum errors %u, dropped %u\n",
			STATUS[MD_ST_ERRORS], STATUS[MD_ST_CMDS], STATUS[MD_ST_CHKERRS],
			STATUS[MD_ST_DROPS]);
	Con_Printf ("frames %u, last: %u us to draw (world %u, models %u), "
			"%u us to planes\n", STATUS[MD_ST_FRAMES], STATUS[MD_ST_RENDER_US],
			STATUS[MD_ST_WORLD_US], STATUS[MD_ST_MODELS_US],
			STATUS[MD_ST_C2P_US]);
	Con_Printf ("edges %u, surfaces %u, spans %u, surfaces made %u, "
			"models %u, particles %u, ran out of %04x\n", STATUS[MD_ST_EDGES],
			STATUS[MD_ST_SURFS], STATUS[MD_ST_SPANS], STATUS[MD_ST_BUILDS],
			STATUS[MD_ST_ALIAS], STATUS[MD_ST_PARTS], STATUS[MD_ST_OVERFLOWS]);
	SC_BusEnd ();
	if (sc_failed)
		Con_Printf ("gave up on it: the TT draws\n");
}

/*
================
SC_Probe

Is there a cartridge with the Quake Accelerator, and does it speak this
protocol? In supervisor mode: from main through Supexec, to know whether
it can play with little memory, or from SC_Init. Asked once, and the
answer kept.
================
*/
static int		sc_probed;		// 1 it is there, -1 it isn't, 0 not asked
static char		sc_said[MD_RESULT_SIZE + 40];	// for SC_Init to say

long SC_Probe (void)
{
	char	text[MD_RESULT_SIZE];
	int		rc;

	if (sc_probed)
		return sc_probed > 0;
	sc_probed = -1;
	if (COM_CheckParm ("-nosidecart"))
	{
		strcpy (sc_said, "not looked for (-nosidecart)");
		return 0;
	}

	SC_BusBegin ();
	if (ROM4B (MD_READY_OFFSET) != MD_READY_MAGIC ||
			STATUS[MD_ST_MAGIC] != MD_STATUS_MAGIC)
	{
		SC_BusEnd ();
		strcpy (sc_said, "none");
		return 0;
	}
	SC_Settle ();
	sc_timeout = TIMEOUT_DETECT;
	rc = SC_Ask (MD_CMD_HELLO, MD_HELLO_MAGIC, MD_PROTOCOL_VERSION, 1);
	sc_timeout = TIMEOUT_NORMAL;
	SC_Result (text, sizeof (text));
	if (rc)
	{
		SC_BusEnd ();
		strcpy (sc_said, "no answer to HELLO");
		return 0;
	}
	if (STATUS[MD_ST_PROTO] != MD_PROTOCOL_VERSION ||
			!(STATUS[MD_ST_CAPS] & MD_CAP_PACK))
	{
		sprintf (sc_said, "%s speaks protocol %d, not %d", text,
				STATUS[MD_ST_PROTO], MD_PROTOCOL_VERSION);
		SC_BusEnd ();
		return 0;
	}
	SC_BusEnd ();
	sprintf (sc_said, "%s draws the view", text);
	sc_probed = 1;
	return 1;
}

/*
================
SC_Init

From R_Init: the cartridge, if SC_Probe finds it
================
*/
void SC_Init (void)
{
	Cvar_RegisterVariable (&sc_draw);
	Cvar_RegisterVariable (&sc_pipeline);
	Cvar_RegisterVariable (&sc_stats);
	Cmd_AddCommand ("scinfo", SC_Info_f);

	sc_present = SC_Probe ();
	Con_Printf ("SidecarT: %s\n", sc_said);
	if (tt_lean)
		Con_Printf ("SidecarT: lean, the TT keeping what the game needs\n");
}

/*
==============================================================================

THE LEVEL

==============================================================================
*/

unsigned long SC_PackMax (void)
{
	unsigned long	kb;

	SC_BusBegin ();
	kb = STATUS[MD_ST_PACK_MAX_KB];
	SC_BusEnd ();
	return kb * 1024;
}

/* 1: the pack is in flash already; 0: send it; -1: it failed */
int SC_PackBegin (unsigned long id, unsigned long size)
{
	int		state;

	SC_BusBegin ();
	// the erase is done before the answer
	if (SC_Ask (MD_CMD_PACK_BEGIN, id, size, 60))
	{
		SC_BusEnd ();
		return -1;
	}
	state = STATUS[MD_ST_PACK_STATE];
	SC_BusEnd ();
	sc_packid = id;
	if (state == MD_PACK_READY)
		return 1;
	return state == MD_PACK_WRITING ? 0 : -1;
}

/* the bytes at offset, sent once the cartridge has written the ones
 * before: 0, or -1 */
int SC_PackSend (const void *buf, int bytes, unsigned long offset,
		unsigned long id)
{
	unsigned long	t;

	SC_BusBegin ();
	t = SC_Ticks ();
	while (SC_Status32 (MD_ST_PACK_DONE) < offset)
	{
		if (STATUS[MD_ST_PACK_STATE] != MD_PACK_WRITING ||
				SC_Ticks () - t > 400)
		{
			SC_BusEnd ();
			return -1;
		}
		SC_PackWaiting ();
	}
	if (SC_Command (MD_CMD_PACK_DATA, buf, bytes, offset, id, bytes))
	{
		SC_BusEnd ();
		return -1;
	}
	SC_BusEnd ();
	return 0;
}

/* 0 once the pack checks out and is in use, or -1 */
int SC_PackEnd (unsigned long id, unsigned long sum)
{
	int		rc;

	SC_BusBegin ();
	rc = SC_Ask (MD_CMD_PACK_END, id, sum, 10);
	if (!rc && STATUS[MD_ST_PACK_STATE] != MD_PACK_READY)
		rc = -1;
	SC_BusEnd ();
	return rc;
}

/*
================
SC_NewMap

From R_NewMap, once the client has loaded the level's models: the level
to the cartridge. If it won't fit, or doesn't arrive, the TT draws this
level, and tries again at the next.
================
*/
void SC_NewMap (void)
{
	char	why[128], text[MD_RESULT_SIZE];

	sc_ready = false;
	sc_inflight = 0;
	rec_made = false;
	partn = 0;
	if (!sc_present || sc_failed)
		return;
	if (!SC_BuildPack (why, sizeof (why)))
	{
		if (tt_lean)
			Sys_Error ("The Quake Accelerator can't draw %s: %s",
					cl.worldmodel->name, why);
		SC_Result (text, sizeof (text));
		Con_Printf ("SidecarT: %s; the TT draws this level\n", why);
		if (text[0])
			Con_DPrintf ("SidecarT: %s\n", text);
		return;
	}
	sc_ready = true;
}

/*
==============================================================================

THE FRAME'S RECORDS

==============================================================================
*/

static unsigned short *SC_Rec (int type, int words)
{
	unsigned short	*p;

	// a word kept for MD_REC_END
	if (recn + 2 + words > (int)(sizeof (rec) / 2) - 1)
		return NULL;
	p = rec + recn;
	p[0] = type;
	p[1] = words;
	recn += 2 + words;
	return p + 2;
}

static void SC_PutV (unsigned short *p, const float *v)
{
	md_put_f (p, v[0]);
	md_put_f (p + 2, v[1]);
	md_put_f (p + 4, v[2]);
}

/*
================
SC_PartEvent

A particle effect, as r_part.c was asked for it: a and b are vectors,
i0 and i1 numbers, as the type takes them (quake_md_protocol.h). True if
the cartridge draws the view, and will make the particles.
================
*/
qboolean SC_PartEvent (int type, const float *a, const float *b, int i0,
		int i1)
{
	int		words;
	unsigned short	*p;

	if (!SC_Active ())
		return false;
	switch (type)
	{
	case MD_PE_EFFECT:		words = MD_PE_EFFECT_WORDS; break;
	case MD_PE_TRAIL:		words = MD_PE_TRAIL_WORDS; break;
	case MD_PE_EXPLOSION2:	words = MD_PE_X2_WORDS; break;
	default:				words = MD_PE_WORDS; break;
	}
	if (partn + 2 + words > PARTWORDS)
		return true;
	p = parts + partn;
	p[0] = type;
	p[1] = words;
	p += 2;
	SC_PutV (p + MD_PEA_ORG, a);
	switch (type)
	{
	case MD_PE_EFFECT:
		SC_PutV (p + MD_PEA_VEC, b);
		p[MD_PEA_EFFECT_COLOR] = i0;
		p[MD_PEA_EFFECT_COUNT] = i1;
		break;
	case MD_PE_TRAIL:
		SC_PutV (p + MD_PEA_VEC, b);
		p[MD_PEA_TRAIL_TYPE] = i0;
		break;
	case MD_PE_EXPLOSION2:
		p[MD_PEA_X2_START] = i0;
		p[MD_PEA_X2_LENGTH] = i1;
		break;
	}
	partn += 2 + words;
	return true;
}

/* what the view can see, as the cartridge will draw it: for leaving out
 * the models outside it, whose poses would cost the sending */
static vec3_t	f_fwd, f_right, f_up;
static float	f_tx, f_ty, f_kx, f_ky;

static void SC_FrustumSetup (void)
{
	AngleVectors (r_refdef.viewangles, f_fwd, f_right, f_up);
	f_tx = tan (r_refdef.fov_x * M_PI / 360.0);
	f_ty = f_tx * r_refdef.vrect.height / r_refdef.vrect.width;
	f_kx = sqrt (1 + f_tx * f_tx);
	f_ky = sqrt (1 + f_ty * f_ty);
}

static qboolean SC_InView (const float *org, float r)
{
	vec3_t	d;
	float	x, y, z;

	VectorSubtract (org, r_refdef.vieworg, d);
	z = DotProduct (d, f_fwd);
	if (z < -r)
		return false;
	x = fabs (DotProduct (d, f_right));
	if (x - f_tx * z > r * f_kx)
		return false;
	y = fabs (DotProduct (d, f_up));
	if (y - f_ty * z > r * f_ky)
		return false;
	return true;
}

static unsigned short *SC_EntRec (entity_t *e, int model, int flags, int frame,
		int skin, int extra)
{
	unsigned short	*p;

	p = rec_ents < MD_MAX_ENTS ?
			SC_Rec (MD_REC_ENT, MD_ENT_WORDS + extra) : NULL;
	if (!p)
	{
		rec_ovf |= MD_OVF_POSES;
		return NULL;
	}
	rec_ents++;
	p[MD_E_MODEL] = model;
	p[MD_E_FLAGS] = flags;
	p[MD_E_FRAME] = frame;
	p[MD_E_SKIN] = skin;
	SC_PutV (p + MD_E_ORG, e->origin);
	SC_PutV (p + MD_E_ANGLES, e->angles);
	return p;
}

/* which of a group's n members is shown now, from the intervals iv at
 * which each ends, as id's renderer chooses it */
static int SC_GroupPick (const float *iv, int n, float syncbase)
{
	float	full, time, target;
	int		i;

	full = iv[n - 1];
	time = cl.time + syncbase;
	target = time - ((int)(time / full)) * full;
	for (i = 0; i < n - 1; i++)
		if (iv[i] > target)
			break;
	return i;
}

/* an alias model's frame and skin, as R_AliasSetupFrame and
 * R_AliasSetupSkin choose them, and its pose */
static void SC_AliasEnt (entity_t *e, int model, int flags)
{
	aliashdr_t		*h;
	mdl_t			*pm;
	maliasgroup_t	*group;
	maliasskindesc_t	*sd;
	maliasskingroup_t	*sg;
	trivertx_t		*verts, *bmin, *bmax;
	float			lo, hi, m, r2;
	int				frame, i, j, skin, flat;
	unsigned short	*p;

	h = Mod_Extradata (e->model);
	pm = (mdl_t *)((byte *)h + h->model);

	frame = e->frame;
	if (frame >= pm->numframes || frame < 0)
		frame = 0;
	if (h->frames[frame].type == ALIAS_SINGLE)
	{
		verts = (trivertx_t *)((byte *)h + h->frames[frame].frame);
		bmin = &h->frames[frame].bboxmin;
		bmax = &h->frames[frame].bboxmax;
	}
	else
	{
		group = (maliasgroup_t *)((byte *)h + h->frames[frame].frame);
		i = SC_GroupPick ((float *)((byte *)h + group->intervals),
				group->numframes, e->syncbase);
		verts = (trivertx_t *)((byte *)h + group->frames[i].frame);
		bmin = &group->frames[i].bboxmin;
		bmax = &group->frames[i].bboxmax;
	}

	if (!(flags & MD_EF_VIEWMODEL))
	{
		r2 = 0;
		for (j = 0; j < 3; j++)
		{
			lo = fabs (bmin->v[j] * pm->scale[j] + pm->scale_origin[j]);
			hi = fabs (bmax->v[j] * pm->scale[j] + pm->scale_origin[j]);
			m = lo > hi ? lo : hi;
			r2 += m * m;
		}
		if (!SC_InView (e->origin, sqrt (r2) + 2))
			return;
	}

	// the skin's place in the pack's list: groups' skins in line
	skin = e->skinnum;
	if (skin >= pm->numskins || skin < 0)
		skin = 0;
	sd = (maliasskindesc_t *)((byte *)h + h->skindesc);
	flat = SC_FlatSkin (h, skin);
	if (sd[skin].type == ALIAS_SKIN_GROUP)
	{
		sg = (maliasskingroup_t *)((byte *)h + sd[skin].skin);
		flat += SC_GroupPick ((float *)((byte *)h + sg->intervals),
				sg->numskins, e->syncbase);
	}

	p = SC_EntRec (e, model, flags, 0, flat,
			MD_POSE_BBOX_WORDS + pm->numverts * 2);
	if (!p)
		return;
	p += MD_ENT_WORDS;
	memcpy (p, bmin, 4);
	memcpy (p + 2, bmax, 4);
	memcpy (p + MD_POSE_BBOX_WORDS, verts, pm->numverts * 4);
}

/* a sprite's frame, as R_GetSpriteframe chooses it, in the pack's list:
 * groups' frames in line */
static int SC_SpriteFrame (entity_t *e)
{
	msprite_t		*s;
	mspritegroup_t	*g;
	int				frame, flat;

	s = e->model->cache.data;
	frame = e->frame;
	if (frame >= s->numframes || frame < 0)
		frame = 0;
	flat = SC_FlatFrame (s, frame);
	if (s->frames[frame].type == SPR_SINGLE)
		return flat;
	g = (mspritegroup_t *)s->frames[frame].frameptr;
	return flat + SC_GroupPick (g->intervals, g->numframes, e->syncbase);
}

static void SC_Entity (entity_t *e, int flags)
{
	int		m;

	if (!e->model)
		return;
	m = SC_ModelIndex (e->model);
	if (!m)
		return;
	switch (e->model->type)
	{
	case mod_alias:
		SC_AliasEnt (e, m, flags);
		break;
	case mod_brush:
		SC_EntRec (e, m, flags, e->frame, 0, 0);
		break;
	case mod_sprite:
		SC_EntRec (e, m, flags, SC_SpriteFrame (e), 0, 0);
		break;
	default:
		break;
	}
}

/*
================
SC_RenderView

From R_RenderView, in place of the TT's renderer: what the cartridge needs
to draw this frame, for VID_Update to send
================
*/
qboolean SC_RenderView (void)
{
	mleaf_t		*leaf;
	byte		*vis;
	unsigned short	*p;
	int			i, k, n, bytes, num;
	entity_t	*e;
	efrag_t		*ef;
	dlight_t	*dl;

	if (!SC_Active ())
	{
		rec_made = false;
		sc_inflight = 0;	// shown no more
		partn = 0;
		return false;
	}

	// what R_SetupFrame does that the TT still needs
	R_AnimateLight ();
	leaf = Mod_PointInLeaf (r_refdef.vieworg, cl.worldmodel);
	V_SetContentsColor (leaf->contents);

	recn = 0;
	rec_ents = 0;
	rec_ovf = 0;
	SC_FrustumSetup ();

	p = SC_Rec (MD_REC_VIEW, MD_VIEW_WORDS);
	SC_PutV (p + MD_V_ORG, r_refdef.vieworg);
	SC_PutV (p + MD_V_ANGLES, r_refdef.viewangles);
	md_put_f (p + MD_V_FOVX, r_refdef.fov_x);
	md_put_f (p + MD_V_TIME, cl.time);
	md_put_f (p + MD_V_OLDTIME, cl.oldtime);
	p[MD_V_W] = r_refdef.vrect.width;
	p[MD_V_H] = r_refdef.vrect.height;
	p[MD_V_LEAF] = leaf - cl.worldmodel->leafs;
	p[MD_V_FLAGS] = r_fullbright.value ? MD_VF_FULLBRIGHT : 0;
	p[MD_V_AMBIENT] = r_ambient.value > 0 ? (int)r_ambient.value : 0;
	p[MD_V_GRAVITY] = (int)sv_gravity.value;
	p[MD_V_MIPCAP] = (int)d_mipcap.value;
	p[MD_V_PARTSKIP] = r_particles.value > 0 ? (int)r_particles.value : 0;

	// the leaves in sight
	vis = Mod_LeafPVS (leaf, cl.worldmodel);
	bytes = (cl.worldmodel->numleafs + 7) >> 3;
	p = SC_Rec (MD_REC_PVS, (bytes + 1) >> 1);
	p[(bytes - 1) >> 1] = 0;
	memcpy (p, vis, bytes);

	p = SC_Rec (MD_REC_STYLES, MD_STYLES);
	for (i = 0; i < MD_STYLES; i++)
		p[i] = d_lightstylevalue[i];

	n = 0;
	for (k = 0; k < MAX_DLIGHTS; k++)
	{
		dl = &cl_dlights[k];
		if (dl->die >= cl.time && dl->radius)
			n++;
	}
	if (n > MD_MAX_DLIGHTS)
		n = MD_MAX_DLIGHTS;
	if (n)
	{
		p = SC_Rec (MD_REC_DLIGHTS, n * MD_DLIGHT_WORDS);
		for (k = 0; k < MAX_DLIGHTS && n; k++)
		{
			dl = &cl_dlights[k];
			if (dl->die < cl.time || !dl->radius)
				continue;
			SC_PutV (p + MD_DL_ORG, dl->origin);
			md_put_f (p + MD_DL_RADIUS, dl->radius);
			md_put_f (p + MD_DL_MINLIGHT, dl->minlight);
			p[MD_DL_FLAGS] = dl->flash ? MD_DLF_MODELS : 0;
			p += MD_DLIGHT_WORDS;
			n--;
		}
	}

	if (r_drawentities.value)
	{
		// the client's, but the player
		for (i = 0; i < cl_numvisedicts; i++)
		{
			e = cl_visedicts[i];
			if (e == &cl_entities[cl.viewentity])
				continue;
			SC_Entity (e, 0);
		}
		// the static ones in the leaves in sight (R_StoreEfrags)
		for (i = 0; i < cl.num_statics; i++)
		{
			e = &cl_static_entities[i];
			for (ef = e->efrag; ef; ef = ef->entnext)
			{
				num = ef->leaf - cl.worldmodel->leafs - 1;
				if (num >= 0 && (vis[num >> 3] & (1 << (num & 7))))
				{
					SC_Entity (e, 0);
					break;
				}
			}
		}
	}

	// the gun, as R_DrawViewModel would draw it
	if (r_drawviewmodel.value && !r_fov_greater_than_90 &&
			!(cl.items & IT_INVISIBILITY) && cl.stats[STAT_HEALTH] > 0 &&
			cl.viewent.model)
		SC_Entity (&cl.viewent, MD_EF_VIEWMODEL);

	if (partn)
	{
		p = SC_Rec (MD_REC_PARTS, partn);
		if (p)
		{
			memcpy (p, parts, partn * 2);
			partn = 0;
		}
	}

	rec[recn++] = MD_REC_END;
	rec_made = true;
	VID_ViewSidecart ();
	return true;
}

/*
==============================================================================

VID_UPDATE'S SIDE

==============================================================================
*/

/*
================
SC_SendFrame

The records SC_RenderView made, in parts, for the cartridge to draw
================
*/
void SC_SendFrame (void)
{
	int		parts, part, words, per;

	if (!rec_made)
		return;
	rec_made = false;
	if (!++sc_seq)
		sc_seq = 1;
	per = MD_CMD_MAX_BYTES / 2;
	parts = (recn + per - 1) / per;
	SC_BusBegin ();
	for (part = 0; part < parts; part++)
	{
		words = recn - part * per;
		if (words > per)
			words = per;
		if (SC_Command (MD_CMD_FRAME, rec + part * per, words * 2, sc_seq,
				(part << 8) | parts, sc_packid))
		{
			SC_BusEnd ();
			SC_Fail ("a frame didn't arrive");
			return;
		}
	}
	SC_BusEnd ();
	sc_inflight = sc_seq;
	sc_inflight_w = r_refdef.vrect.width;
	sc_inflight_h = r_refdef.vrect.height;
	st_words += recn;
}

/*
================
SC_WaitFrame

Waits for the frame sent last: true if it is there to copy, and w x h
================
*/
qboolean SC_WaitFrame (int w, int h)
{
	unsigned long	t, t0;
	qboolean		ok;
	unsigned		i, n;

	if (!sc_inflight)
		return false;
	SC_BusBegin ();
	t0 = t = SC_Ticks ();
	while (STATUS[MD_ST_READY_SEQ] != sc_inflight)
	{
		if (STATUS[MD_ST_ERRORS] & (MD_ERR_NO_PACK | MD_ERR_FRAME |
				MD_ERR_BAD_CMD))
		{
			SC_BusEnd ();
			SC_Fail ("it couldn't draw a frame");
			return false;
		}
		if (SC_Ticks () - t > 400)
		{
			SC_BusEnd ();
			SC_Fail ("it stopped drawing");
			return false;
		}
	}
	t = SC_Ticks ();
	ok = sc_inflight_w == w && sc_inflight_h == h &&
			STATUS[MD_ST_VIEW_ROW] == w * 2 && STATUS[MD_ST_VIEW_H] == h;

	if (sc_stats.value)
	{
		if (!st_frames)
			st_t0 = t;
		st_wait += t - t0;
		st_render += STATUS[MD_ST_RENDER_US];
		for (i = 0; i < ST_COUNTS; i++)
		{
			n = STATUS[MD_ST_EDGES + i];
			if (n > st_max[i])
				st_max[i] = n;
		}
		st_ovf |= STATUS[MD_ST_OVERFLOWS] | rec_ovf;
		if (++st_frames == 100)
		{
			Con_Printf ("SidecarT: 100 frames in %lu ms; %lu ms waiting, "
					"%lu us drawing and %lu words sent a frame\n",
					(t - st_t0) * 5, st_wait * 5, st_render / 100,
					st_words / 100);
			// in MD_ST_EDGES' order
			Con_Printf ("SidecarT: at most %u edges, %u surfaces, %u spans, "
					"%u built, %u models, %u particles; overflows %x\n",
					st_max[0], st_max[1], st_max[2], st_max[3], st_max[4],
					st_max[5], st_ovf);
			st_frames = 0;
			st_wait = st_render = st_words = 0;
			memset (st_max, 0, sizeof (st_max));
			st_ovf = 0;
		}
	}
	SC_BusEnd ();
	sc_inflight = 0;
	return ok;
}

/* rows of the frame's planes to the screen, laid out as layout says
 * (SC_LAYOUT_*) */
void SC_CopyRows (unsigned char *dst, int row, int rows, int layout)
{
	int		bytes = sc_inflight_w * 2;

	SC_BusBegin ();
	sc_copy_rows ((const volatile unsigned char *)(MD_ROM4_BASE +
			MD_FRAME_OFFSET) + row * bytes, dst, rows, bytes, layout);
	SC_BusEnd ();
}

/* a row of the view as the cartridge drew it, a byte a pixel, two pixels
 * a word, the first in the low byte */
const volatile unsigned short *SC_ViewRow (int row)
{
	return (const volatile unsigned short *)(MD_ROM4_BASE + MD_CHUNKY_OFFSET +
			row * MD_VIEW_MAX_W);
}
