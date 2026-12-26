/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * TTQuake with a SidecarTridge Multi-device and the Quake Accelerator
 * firmware (sidecart/): the cartridge draws the 3D view.
 *
 * The cartridge keeps copies of the TT's paks on its SD card, which the
 * TT sends it the first time. At each level the TT sends the list of
 * the models it has loaded and where their files are in the paks
 * (sc_pack_tt.c), and the cartridge makes a pack of the level from them
 * into its flash, or takes one it made before. Each frame the TT sends
 * what id's renderer would have taken from the client: the view,
 * the leaves in sight, the light styles and dynamic lights, the entities
 * with each alias model's pose, and the particle effects the client asked
 * for. The cartridge draws the view and leaves it in its window as TT low
 * planes, which VID_Update copies to the screen.
 *
 * The cartridge draws a frame while the TT runs the game for the next:
 * VID_Update waits for the frame sent before, copies it, then sends this
 * one's (sc_pipeline 1, the default), so the view is a frame behind the
 * 2D. sc_pipeline 0 sends a frame and waits for it in the same update.
 *
 * Without a cartridge, with -nosidecart, with sc_draw 0, or once it has
 * failed, the TT draws the view itself, as before.
 */

#ifndef SC_TT_H
#define SC_TT_H

extern cvar_t	sc_draw;
extern cvar_t	sc_pipeline;

long SC_Start (void);			/* main, in user mode: is it there, with the
								   TT's paks? */
void SC_Init (void);			/* R_Init: what SC_Start found */
void SC_NewMap (void);			/* R_NewMap: the level's pack */
qboolean SC_Active (void);		/* the cartridge draws the view */
qboolean SC_RenderView (void);	/* R_RenderView: the frame's records */

/* vid_tt.c, inside VID_Update */
void SC_BusBegin (void);		/* the data cache off, for the cartridge */
void SC_BusEnd (void);
void SC_SendFrame (void);		/* the records SC_RenderView made */
qboolean SC_WaitFrame (int w, int h);	/* the frame sent last, w x h: ready */
qboolean SC_RowSums (unsigned long *sums, int rows);
void SC_CopyRows (unsigned char *dst, int row, int rows, int layout);

/* SC_CopyRows' layouts: a view row to TT low's four scanlines, to the
 * first and third of them (vid_scanlines 1), or to a Falcon's two lines */
#define SC_LAYOUT_TT		4
#define SC_LAYOUT_SCANLINES	2
#define SC_LAYOUT_FALCON	1
const volatile unsigned short *SC_ViewRow (int row);	/* its pixels, 2 a word */

/* r_part.c: a particle effect, for the cartridge to make: true if it
 * will, and the TT needn't */
qboolean SC_PartEvent (int type, const float *a, const float *b, int i0,
		int i1);

/* sc_pack_tt.c */
int SC_ModelIndex (struct model_s *m);	/* its place in the pack, or 0 */
int SC_FlatSkin (aliashdr_t *h, int n);	/* the pack's place of skin n */
int SC_FlatFrame (msprite_t *s, int n);	/* and of a sprite's frame n */

/* sc_pack_tt.c, for sc_tt.c: LEVEL's request, in at most max words: its
 * words, or 0 and why */
int SC_LevelRequest (unsigned short *req, int max, char *why, int whysize);
/* the box under the loading plaque: a step and a bar of 256 (NULL: none),
 * and again with its dots moving on, while the TT waits */
void SC_PackBox (const char *step, int bar);
void SC_PackWaiting (void);

/* sc_tt.c, for sc_pack_tt.c: a pak's place in HELLO's list, or -1 */
int SC_PakIndex (const char *path);

/* sc_cart_tt.S */
extern long	sc_timeout;
extern unsigned long	sc_token_salt;
int sc_write (long cmd, const void *buf, long bytes, long d3, long d4, long d5);
void sc_copy_rows (const volatile void *src, void *dst, long rows, long bytes,
		long layout);
unsigned long sc_cacr_swap (unsigned long keep, unsigned long set);
void sc_cacr_put (unsigned long value);

#endif
