/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Based on id Software's vid_null.c:
 * Copyright (C) 1996-1997 Id Software, Inc.
 * GPL-2.0-or-later.
 */

/*
 * TTQUAKE's display: TT low, 320x480 in 256 colours, double-buffered in
 * ST-RAM.
 *
 * Quake draws into two chunky buffers in TT-RAM:
 *
 * - the canvas, 320x240, where the 2D goes (status bar, console, menus,
 *   messages): each of its rows is two scanlines of the screen;
 * - the 3D view, at most 160x120, which R_RenderView draws into
 *   (VID_Begin3D points vid at it): each of its pixels is two screen
 *   pixels across and four scanlines down, square as the canvas's are.
 *
 * The view's place on the canvas is the view rectangle, which screen.c
 * keeps on a grid of 16 canvas pixels across and 2 down. Inside it the
 * canvas holds only what 2D drew over the 3D this frame, every other
 * pixel TRANSPARENT; each frame the view is converted at half width
 * (c2p_half4), and a row the 2D drew over is first put together at full
 * width, the 3D doubled under the canvas's pixels, and converted with
 * c2p_full2. Outside the view, the canvas's rows are converted only when
 * something drew there: draw.c reports each row it draws (VID_MarkRows),
 * once for each page.
 *
 * With vid_scanlines 1, each canvas row goes to the first of its two
 * scanlines only (c2p_full1, c2p_half2), and the second stays black: half
 * the writes to ST-RAM, and a picture like a 15 kHz monitor's.
 *
 * With a SidecarT (sc_tt.c), the cartridge draws the view and leaves it in
 * its window as planes: the view's rows are copied from there, and a row
 * the 2D drew over is put together from the cartridge's own copy of the
 * view, a byte a pixel.
 */

#include <mint/osbind.h>
#undef K_ALT
#undef K_CTRL
#undef K_LSHIFT
#undef K_RSHIFT

#include "quakedef.h"
#include "d_local.h"
#include "tt.h"
#include "sc_tt.h"

viddef_t vid;					// global video state
unsigned short d_8to16table[256];
unsigned d_8to24table[256];

extern int sys_video_up;

#define CANVAS_W	320
#define CANVAS_H	240
#define VIEW_W		(CANVAS_W / 2)
#define VIEW_H		(CANVAS_H / 2)
#define LINE_BYTES	320					// a TT low scanline: 320 pixels, 8 planes
#define PAGE_BYTES	(LINE_BYTES * 480L)
#define TT_LOW_REZ	7

#define TT_PALETTE	((volatile unsigned short *)0xFFFF8400L)
#define VBASE_HI	(*(volatile unsigned char *)0xFFFF8201L)
#define VBASE_MID	(*(volatile unsigned char *)0xFFFF8203L)
#define VBASE_LO	(*(volatile unsigned char *)0xFFFF820DL)

#define TRANSPARENT	255

// rowdirty[]: a bit for each page that still has to have the row, and
// OVERLAY when the 2D drew in it this frame
#define DIRTY_PAGES	3
#define OVERLAY		4

static byte *canvas;
static byte *viewbuf;
static short *zbuf;
static byte *page[2];
static int shown;				// the page on screen
static unsigned long flip_clock;	// _frclock when the other page was shown
static int mode_set;
static void *old_log, *old_phys;
static short old_rez;
static unsigned short old_palette[256];
static unsigned short tt_palette[256];
static int palette_changed;

static unsigned char rowdirty[CANVAS_H];
static vrect_t view;			// the 3D view on the canvas; width 0 for none
static int view_drawn;			// R_RenderView drew this frame: 2, the SidecarT
static int view_was_drawn;
static viddef_t vid2d;
static int in3d;
static byte compose[CANVAS_W];

cvar_t vid_scanlines = {"vid_scanlines", "0", true};
static int scanlines;			// the pages' odd scanlines are black

/*
================
VID_MarkRows

The 2D drew rows y to y+h-1 of the canvas
================
*/
void VID_MarkRows (int y, int h)
{
	int y1 = y + h;

	if (in3d)
		return;
	if (y < 0)
		y = 0;
	if (y1 > CANVAS_H)
		y1 = CANVAS_H;
	for ( ; y < y1; y++)
		rowdirty[y] = DIRTY_PAGES | OVERLAY;
}

/*
================
VID_TileClearView

Where Draw_TileClear's tile fell inside the view, TRANSPARENT again, while
there is a 3D view: id's drew the view over it afterwards. screen.c clears
the rows under the console, and those a message has left, across the
whole screen, every frame the console is down.
================
*/
void VID_TileClearView (int x, int y, int w, int h)
{
	int x1 = x + w, y1 = y + h;

	if (!view_was_drawn || !view.width)
		return;
	if (x < view.x)
		x = view.x;
	if (x1 > view.x + view.width)
		x1 = view.x + view.width;
	if (y < view.y)
		y = view.y;
	if (y1 > view.y + view.height)
		y1 = view.y + view.height;
	for ( ; x < x1 && y < y1; y++)
		memset (canvas + y * CANVAS_W + x, TRANSPARENT, x1 - x);
}

static void mark_all (void)
{
	memset (rowdirty, DIRTY_PAGES, sizeof (rowdirty));
}

/*
================
VID_SetView

screen.c's view rectangle, in canvas pixels, put on the grid the C2P
needs: x and width multiples of 16, y and height even. The 3D view is
half of it.
================
*/
void VID_SetView (vrect_t *r)
{
	int x0, x1, y0, y1, y;

	x0 = (r->x + 8) & ~15;
	x1 = (r->x + r->width + 8) & ~15;
	y0 = r->y & ~1;
	y1 = (r->y + r->height) & ~1;
	if (x1 - x0 < 32)
		x1 = x0 + 32;
	if (y1 - y0 < 16)
		y1 = y0 + 16;
	r->x = x0;
	r->y = y0;
	r->width = x1 - x0;
	r->height = y1 - y0;

	// what was the view is the canvas's again: black, until the 2D draws
	if (view.width)
		for (y = view.y; y < view.y + view.height; y++)
			memset (canvas + y * CANVAS_W + view.x, 0, view.width);
	view = *r;
	for (y = view.y; y < view.y + view.height; y++)
		memset (canvas + y * CANVAS_W + view.x, TRANSPARENT, view.width);
	mark_all ();
}

/* The 3D view in its own buffer's pixels: half of the canvas's */
void VID_GetView3D (vrect_t *r)
{
	r->x = view.x >> 1;
	r->y = view.y >> 1;
	r->width = view.width >> 1;
	r->height = view.height >> 1;
}

/*
================
VID_Begin3D, VID_End3D

Around R_RenderView and R_ViewChanged: the renderer sees the 3D view's
buffer as the screen
================
*/
void VID_Begin3D (void)
{
	if (in3d++)
		return;
	vid2d = vid;
	vid.buffer = viewbuf;
	vid.rowbytes = VIEW_W;
	vid.width = VIEW_W;
	vid.height = VIEW_H;
}

void VID_End3D (void)
{
	if (--in3d)
		return;
	vid.buffer = vid2d.buffer;
	vid.rowbytes = vid2d.rowbytes;
	vid.width = vid2d.width;
	vid.height = vid2d.height;
}

void VID_ViewDrawn (void)
{
	view_drawn = 1;
}

void VID_ViewSidecart (void)
{
	view_drawn = 2;
}

/*
================
VID_SetPalette

The TT's registers take 4 bits of each of red, green and blue
================
*/
void VID_SetPalette (unsigned char *palette)
{
	int i, r, g, b;

	for (i = 0; i < 256; i++, palette += 3)
	{
		r = (palette[0] + 8) >> 4;
		g = (palette[1] + 8) >> 4;
		b = (palette[2] + 8) >> 4;
		if (r > 15) r = 15;
		if (g > 15) g = 15;
		if (b > 15) b = 15;
		tt_palette[i] = (r << 8) | (g << 4) | b;
	}
	palette_changed = 1;
}

void VID_ShiftPalette (unsigned char *palette)
{
	VID_SetPalette (palette);
}

static void write_palette (void)
{
	int i;

	for (i = 0; i < 256; i++)
		TT_PALETTE[i] = tt_palette[i];
	palette_changed = 0;
}

static void show_page (byte *p)
{
	unsigned long a = (unsigned long)p;

	VBASE_HI = a >> 16;
	VBASE_MID = a >> 8;
	VBASE_LO = a;
}

/*
================
VID_Shot_f

ttshot: the page on screen and the palette, as SHOTnn.RAW
(tools/raw2png.py makes a PNG of it)
================
*/
static void VID_Shot_f (void)
{
	static int n;
	FILE *f;
	char name[16];
	unsigned short pal[256];
	int i;

	sprintf (name, "SHOT%02d.RAW", n++);
	f = fopen (name, "wb");
	if (!f)
		return;
	for (i = 0; i < 256; i++)
		pal[i] = TT_PALETTE[i];
	fwrite (pal, 2, 256, f);
	fwrite (page[shown], 1, PAGE_BYTES, f);
	fclose (f);
	Con_Printf ("wrote %s\n", name);
}

/*
================
VID_Init
================
*/
void VID_Init (unsigned char *palette)
{
	byte *pages;
	int size, i;

	Cmd_AddCommand ("ttshot", VID_Shot_f);
	Cvar_RegisterVariable (&vid_scanlines);

	vid.width = vid.conwidth = CANVAS_W;
	vid.height = vid.conheight = CANVAS_H;
	vid.maxwarpwidth = WARP_WIDTH;
	vid.maxwarpheight = WARP_HEIGHT;
	vid.aspect = 1.0;			// 320x240 on 4:3: square pixels
	vid.numpages = 1;			// the canvas keeps what was drawn
	vid.colormap = host_colormap;
	vid.fullbright = 256 - LittleLong (*((int *)vid.colormap + 2048));

	canvas = Hunk_HighAllocName (CANVAS_W * CANVAS_H, "canvas");
	viewbuf = Hunk_HighAllocName (VIEW_W * VIEW_H, "view");
	zbuf = Hunk_HighAllocName (VIEW_W * VIEW_H * sizeof (short), "zbuffer");
	memset (canvas, 0, CANVAS_W * CANVAS_H);
	memset (viewbuf, 0, VIEW_W * VIEW_H);

	vid.buffer = vid.conbuffer = canvas;
	vid.rowbytes = vid.conrowbytes = CANVAS_W;
	vid.direct = NULL;

	d_pzbuffer = zbuf;
	// the surface cache: 256 KB, or with 16 MB of TT-RAM, 1 MB, which
	// makes a surface again a little less often (demo1 a percent faster)
	i = COM_CheckParm ("-surfcachesize");
	if (i && i < com_argc - 1)
		size = Q_atoi (com_argv[i + 1]) * 1024;
	else if (host_parms.memsize >= 12 * 1024 * 1024)
		size = 1024 * 1024;
	else
		size = 256 * 1024;
	D_InitCaches (Hunk_HighAllocName (size, "surfcache"), size);

	// the pages: on 256 bytes, as the video base's low byte isn't on every
	// machine
	pages = TT_AllocST (2 * PAGE_BYTES + 256);
	if (!pages)
		Sys_Error ("VID_Init: no ST-RAM for the screen");
	pages = (byte *)(((unsigned long)pages + 255) & ~255UL);
	page[0] = pages;
	page[1] = pages + PAGE_BYTES;
	memset (pages, 0, 2 * PAGE_BYTES);

	old_rez = Getrez ();
	old_log = Logbase ();
	old_phys = Physbase ();
	for (i = 0; i < 256; i++)
		old_palette[i] = TT_PALETTE[i];

	sys_video_up = 1;
	mode_set = 1;
	Setscreen (page[0], page[0], TT_LOW_REZ);
	shown = 0;
	flip_clock = TT_FRCLOCK;

	VID_SetPalette (palette);
	write_palette ();
	mark_all ();
}

/*
================
VID_TT_Restore

The desktop's mode and colours. Hardware and the XBIOS only: it also runs
from the terminate vector.
================
*/
void VID_TT_Restore (void)
{
	unsigned long fc;
	long n;
	int i;

	if (!mode_set)
		return;
	mode_set = 0;
	Setscreen (old_log, old_phys, old_rez);
	fc = TT_FRCLOCK;
	for (n = 0; n < 400000L && TT_FRCLOCK == fc; n++)
		;
	for (i = 0; i < 256; i++)
		TT_PALETTE[i] = old_palette[i];
}

void VID_Shutdown (void)
{
	VID_TT_Restore ();
}

/*
================
set_scanlines

Scanlines on: both pages' odd scanlines black, as nothing will draw them.
On or off, every row converted again.
================
*/
static void set_scanlines (int on)
{
	int p, y;

	scanlines = on;
	if (on)
		for (p = 0; p < 2; p++)
			for (y = 1; y < 480; y += 2)
				memset (page[p] + y * LINE_BYTES, 0, LINE_BYTES);
	mark_all ();
}

/*
================
convert_runs

Canvas rows y0 to y1-1, pixels x0 to x1-1 (whole groups), to the page,
where they still need converting: consecutive rows as one call
================
*/
static void convert_runs (byte *dst, int y0, int y1, int x0, int x1, int bit)
{
	int y, start;

	if (x1 <= x0)
		return;
	for (y = y0; y < y1; )
	{
		if (!(rowdirty[y] & bit))
		{
			y++;
			continue;
		}
		start = y;
		while (y < y1 && (rowdirty[y] & bit))
			y++;
		(scanlines ? c2p_full1 : c2p_full2) (canvas + start * CANVAS_W + x0,
				CANVAS_W, dst + start * 2 * LINE_BYTES + x0, (x1 - x0) >> 4,
				y - start);
	}
}

/*
================
compose_row

A canvas row inside the view, put together at full width: the 3D under
the 2D's pixels. The row's view pixels are TRANSPARENT again after.
================
*/
static void compose_row (byte *dst, int y)
{
	byte *c = canvas + y * CANVAS_W + view.x;
	byte *v = viewbuf + (y >> 1) * VIEW_W + (view.x >> 1);
	byte *o = compose;
	int i, p;

	for (i = view.width >> 1; i; i--)
	{
		p = *v++;
		*o++ = *c == TRANSPARENT ? p : *c;
		*c++ = TRANSPARENT;
		*o++ = *c == TRANSPARENT ? p : *c;
		*c++ = TRANSPARENT;
	}
	(scanlines ? c2p_full1 : c2p_full2) (compose, CANVAS_W,
			dst + y * 2 * LINE_BYTES + view.x, view.width >> 4, 1);
}

/*
================
compose_row_sc

As compose_row, with the view's pixels from the SidecarT's copy of it,
two a word, the first in the low byte
================
*/
static void compose_row_sc (byte *dst, int y)
{
	byte *c = canvas + y * CANVAS_W + view.x;
	const volatile unsigned short *v = SC_ViewRow ((y - view.y) >> 1);
	byte *o = compose;
	int i, p, w;

	for (i = view.width >> 2; i; i--)
	{
		w = *v++;
		p = w & 0xff;
		*o++ = *c == TRANSPARENT ? p : *c;
		*c++ = TRANSPARENT;
		*o++ = *c == TRANSPARENT ? p : *c;
		*c++ = TRANSPARENT;
		p = w >> 8;
		*o++ = *c == TRANSPARENT ? p : *c;
		*c++ = TRANSPARENT;
		*o++ = *c == TRANSPARENT ? p : *c;
		*c++ = TRANSPARENT;
	}
	(scanlines ? c2p_full1 : c2p_full2) (compose, CANVAS_W,
			dst + y * 2 * LINE_BYTES + view.x, view.width >> 4, 1);
}

/*
================
VID_Update
================
*/
void VID_Update (vrect_t *rects)
{
	int hidden = shown ^ 1;
	int bit = 1 << hidden;
	byte *dst;
	int y, y0, y1, hy, start;
	int bus = 0;

	// the page went off screen at the VBL after the flip: wait for it
	while (TT_FRCLOCK == flip_clock)
		;
	dst = page[hidden];

	if ((vid_scanlines.value != 0) != scanlines)
		set_scanlines (vid_scanlines.value != 0);

	// the SidecarT's view: the frame sent last time, then this one's
	// records, so that it draws while the TT runs the next frame; or with
	// sc_pipeline 0, this one's and then the frame itself. Without a frame
	// to show (the first, or the view's size changed), black.
	if (view_drawn == 2)
	{
		bus = 1;
		SC_BusBegin ();
		if (!sc_pipeline.value)
			SC_SendFrame ();
		if (!view.width || !SC_WaitFrame (view.width >> 1, view.height >> 1))
		{
			memset (viewbuf, 0, VIEW_W * VIEW_H);
			view_drawn = 1;
		}
	}

	if (!view_drawn && view_was_drawn && view.width)
	{
		// no 3D this frame: the view's pixels are black canvas, until the
		// view comes back
		for (y = view.y; y < view.y + view.height; y++)
			memset (canvas + y * CANVAS_W + view.x, 0, view.width);
		mark_all ();
	}

	if (view_drawn && view.width)
	{
		y0 = view.y;
		y1 = view.y + view.height;
		convert_runs (dst, 0, y0, 0, CANVAS_W, bit);
		convert_runs (dst, y1, CANVAS_H, 0, CANVAS_W, bit);
		convert_runs (dst, y0, y1, 0, view.x, bit);
		convert_runs (dst, y0, y1, view.x + view.width, CANVAS_W, bit);

		// the view, its rows in pairs of canvas rows
		for (y = y0; y < y1; )
		{
			if (rowdirty[y] & OVERLAY || rowdirty[y + 1] & OVERLAY)
			{
				if (view_drawn == 2)
				{
					compose_row_sc (dst, y);
					compose_row_sc (dst, y + 1);
				}
				else
				{
					compose_row (dst, y);
					compose_row (dst, y + 1);
				}
				rowdirty[y] &= ~OVERLAY;
				rowdirty[y + 1] &= ~OVERLAY;
				y += 2;
				continue;
			}
			start = y;
			while (y < y1 && !(rowdirty[y] & OVERLAY) && !(rowdirty[y + 1] & OVERLAY))
				y += 2;
			hy = start >> 1;
			if (view_drawn == 2)
				SC_CopyRows (dst + start * 2 * LINE_BYTES + view.x,
						(start - y0) >> 1, (y - start) >> 1, scanlines ? 2 : 4);
			else
				(scanlines ? c2p_half2 : c2p_half4) (viewbuf + hy * VIEW_W +
						(view.x >> 1), VIEW_W, dst + start * 2 * LINE_BYTES +
						view.x, view.width >> 4, (y - start) >> 1);
		}
		for (y = 0; y < CANVAS_H; y++)
			rowdirty[y] &= ~bit;
	}
	else
	{
		convert_runs (dst, 0, CANVAS_H, 0, CANVAS_W, bit);
		for (y = 0; y < CANVAS_H; y++)
			rowdirty[y] &= ~(bit | OVERLAY);
	}
	if (bus)
	{
		if (sc_pipeline.value)
			SC_SendFrame ();
		SC_BusEnd ();
	}
	view_was_drawn = view_drawn;
	view_drawn = 0;

	show_page (dst);
	shown = hidden;
	flip_clock = TT_FRCLOCK;
	if (palette_changed)
		write_palette ();
}

/*
================
D_BeginDirectRect, D_EndDirectRect

The loading disc: not drawn
================
*/
void D_BeginDirectRect (int x, int y, byte *pbitmap, int width, int height)
{
}

void D_EndDirectRect (int x, int y, int width, int height)
{
}
