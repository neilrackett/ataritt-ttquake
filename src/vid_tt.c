/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Based on id Software's vid_null.c:
 * Copyright (C) 1996-1997 Id Software, Inc.
 * GPL-2.0-or-later.
 */

/*
 * TTQuake's display: TT low, 320x480 in 256 colours, double-buffered in
 * ST-RAM. On a Falcon, 320x240 in 256 colours: on VGA the VIDEL shows
 * each line twice, and on RGB or a TV its 200 lines are opened to 240.
 * The Falcon's mode set, its window and the way back to the desktop follow
 * STDL's (https://github.com/neilrackett/atarist-stdl, src/responsive.c
 * and src/video.c, Copyright (C) 2026 Neil Rackett, LGPL-2.1-or-later).
 *
 * Quake draws into two chunky buffers in TT-RAM:
 *
 * - the canvas, 320x240, where the 2D goes (status bar, console, menus,
 *   messages): each of its rows is two scanlines of the screen (a
 *   Falcon's one);
 * - the 3D view, at most 160x120, which R_RenderView draws into
 *   (VID_Begin3D points vid at it): each of its pixels is two screen
 *   pixels across and four scanlines down, square as the canvas's are.
 *
 * The view's place on the canvas is the view rectangle, which screen.c
 * keeps on a grid of 16 canvas pixels across and 2 down. Inside it the
 * canvas holds only what 2D drew over the 3D this frame, every other
 * pixel TRANSPARENT; each frame the view is converted at half width
 * (c2p_half4), and then each group of 16 pixels the 2D drew in is put
 * together at full width, the 3D doubled under the canvas's pixels, and
 * converted over it with c2p_full2. Outside the view, the canvas's rows
 * are converted only when something drew there: draw.c reports each row
 * it draws (VID_MarkRows), once for each page. The status bar's rows are
 * kept as they were converted, and only the groups of 16 pixels that
 * changed are converted again (convert_bar).
 *
 * With vid_scanlines 1, each canvas row goes to the first of its two
 * scanlines only (c2p_full1, c2p_half2), and the second stays black: half
 * the writes to ST-RAM, and a picture like a 15 kHz monitor's.
 *
 * With a SidecarT (sc_tt.c), the cartridge draws the view and leaves it in
 * its window as planes: the view's rows are copied from there, and the
 * groups the 2D drew in are put together from the cartridge's own copy of
 * the view, a byte a pixel.
 */

#include <mint/osbind.h>
#include <mint/falcon.h>
#undef K_ALT
#undef K_CTRL
#undef K_LSHIFT
#undef K_RSHIFT

#include "quakedef.h"
#include "d_local.h"
#include "tt.h"
#include "sc_tt.h"
#include "nr_logo.h"

viddef_t vid;					// global video state
unsigned short d_8to16table[256];
unsigned d_8to24table[256];

extern int sys_video_up;

#define CANVAS_W	320
#define CANVAS_H	240
#define VIEW_W		(CANVAS_W / 2)
#define VIEW_H		(CANVAS_H / 2)
#define LINE_BYTES	320					// a scanline: 320 pixels, 8 planes
#define TT_LOW_REZ	7

#define TT_PALETTE	((volatile unsigned short *)0xFFFF8400L)	// 0000RRRR GGGGBBBB
#define ST_PALETTE	((volatile unsigned short *)0xFFFF8240L)
#define FALCON_PALETTE	((volatile unsigned long *)0xFFFF9800L)	// RRRRRR00 GGGGGG00 00000000 BBBBBB00
// the Falcon's VIDEL: the vertical blank's start and end, the picture's
// first line and the line after its last, in half-lines of a field
#define VIDEL_VBB	(*(volatile unsigned short *)0xFFFF82A4L)
#define VIDEL_VBE	(*(volatile unsigned short *)0xFFFF82A6L)
#define VIDEL_VDB	(*(volatile unsigned short *)0xFFFF82A8L)
#define VIDEL_VDE	(*(volatile unsigned short *)0xFFFF82AAL)
#define VBASE_HI	(*(volatile unsigned char *)0xFFFF8201L)
#define VBASE_MID	(*(volatile unsigned char *)0xFFFF8203L)
#define VBASE_LO	(*(volatile unsigned char *)0xFFFF820DL)

#define TRANSPARENT	255

// rowdirty[]: a bit for each page that still has to have the row, and
// OVERLAY when the 2D drew in it this frame. KEPT, in the status bar's
// rows: the row's copy (bar_copy) is the canvas as last converted, and a
// page's bit says only that some of its groups (bar_dirty) are still to go
#define DIRTY_PAGES	3
#define OVERLAY		4
#define KEPT		8

// the status bar's rows, the canvas's last: id's Sbar_Draw draws the whole
// bar again when anything on it changes, most often a number or the face,
// so each of these rows is kept as it was converted, and only its groups of
// 16 pixels that changed are converted again, to each page
#define BAR_H		48			// sb_lines, with the inventory
#define BAR_Y		(CANVAS_H - BAR_H)
#define GROUPS		(CANVAS_W / 16)
static byte *bar_copy;
static byte bar_dirty[BAR_H][GROUPS];	// the pages that still need the group
static int bar_busy = 1;		// a bar row drawn in, without its copy, or with
								// groups still to go to a page

static byte *canvas;
static byte *viewbuf;
static short *zbuf;
static byte *page[2];
static int row_bytes;			// a canvas row on the page: two scanlines, a Falcon's one
static int shown;				// the page on screen
static unsigned long flip_clock;	// _frclock when the other page was shown
static int mode_set;
static void *old_log, *old_phys;
static short old_mode;			// Getrez's, or a Falcon's VsetMode's
static unsigned short old_st_palette[16];
static unsigned long old_palette[256];
static unsigned long hw_palette[256];	// as the registers take it
static int palette_changed;
static int rows_lost;			// a Falcon's RGB or TV with 200 rows
static int loading;				// until Host_Init is done: the nr_ logo
								// (nr_logo.c) has the screen, or TOS's text

// the conversions for the layout and vid_scanlines: a run of canvas rows,
// and of the 3D view's; and how SC_CopyRows lays the view's rows
typedef void (*c2p_t) (const unsigned char *, long, unsigned char *, long, long);
static c2p_t c2p_full, c2p_half;
static int sc_layout;

static unsigned char rowdirty[CANVAS_H];
static vrect_t view;			// the 3D view on the canvas; width 0 for none
static int view_drawn;			// R_RenderView drew this frame: 2, the SidecarT
static int view_was_drawn;
static viddef_t vid2d;
static int in3d;
static byte compose[CANVAS_W];

// while the view stays where it is, the sum of each of its rows as the page
// has it, 0 for not known, and whose sums they are: view_drawn's, 0 for none
static unsigned long page_sums[2][VIEW_H];
static byte page_sums_of[2];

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
	if (y1 > BAR_Y)
		bar_busy = 1;
	for ( ; y < y1; y++)
		rowdirty[y] |= DIRTY_PAGES | OVERLAY;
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
	bar_busy = 1;
	page_sums_of[0] = page_sums_of[1] = 0;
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

/* a TT's palette word from 8 bits of each of red, green and blue */
static unsigned short tt_word (int r, int g, int b)
{
	r = (r + 8) >> 4;
	g = (g + 8) >> 4;
	b = (b + 8) >> 4;
	if (r > 15) r = 15;
	if (g > 15) g = 15;
	if (b > 15) b = 15;
	return (r << 8) | (g << 4) | b;
}

/* a palette register's word from 8 bits of each of red, green and blue:
 * the TT's registers take 4 bits of each, a Falcon's 6 */
static unsigned long hw_word (int r, int g, int b)
{
	if (tt_falcon)
		return ((unsigned long)(r & 0xFC) << 24) |
				((unsigned long)(g & 0xFC) << 16) | (b & 0xFC);
	return tt_word (r, g, b);
}

/*
================
VID_SetPalette
================
*/
void VID_SetPalette (unsigned char *palette)
{
	int i;

	for (i = 0; i < 256; i++, palette += 3)
		hw_palette[i] = hw_word (palette[0], palette[1], palette[2]);
	palette_changed = 1;
}

void VID_ShiftPalette (unsigned char *palette)
{
	VID_SetPalette (palette);
}

static void put_palette (const unsigned long *words)
{
	int i;

	if (tt_falcon)
		for (i = 0; i < 256; i++)
			FALCON_PALETTE[i] = words[i];
	else
		for (i = 0; i < 256; i++)
			TT_PALETTE[i] = words[i];
}

static void write_palette (void)
{
	put_palette (hw_palette);
	palette_changed = 0;
}

/* the next vertical blank, or as long as one takes if they have stopped */
static void wait_vbl (void)
{
	unsigned long fc = TT_FRCLOCK;
	long n;

	for (n = 0; n < 400000L && TT_FRCLOCK == fc; n++)
		;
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
(tools/raw2png.py makes a PNG of it). As TT low on a Falcon too: the
palette in a TT's 4 bits, and each line twice, so that its shots compare
with a TT's.
================
*/
static void VID_Shot_f (void)
{
	static int n;
	FILE *f;
	char name[16];
	unsigned short pal[256];
	unsigned long w;
	byte *r;
	int i;

	sprintf (name, "SHOT%02d.RAW", n++);
	f = fopen (name, "wb");
	if (!f)
		return;
	for (i = 0; i < 256; i++)
		if (tt_falcon)
		{
			w = FALCON_PALETTE[i];
			pal[i] = tt_word ((w >> 24) & 0xFC, (w >> 16) & 0xFC, w & 0xFC);
		}
		else
			pal[i] = TT_PALETTE[i];
	fwrite (pal, 2, 256, f);
	// each canvas row's two lines: on a Falcon, its one twice
	for (i = 0; i < CANVAS_H; i++)
	{
		r = page[shown] + i * row_bytes;
		fwrite (r, 1, LINE_BYTES, f);
		fwrite (r + row_bytes - LINE_BYTES, 1, LINE_BYTES, f);
	}
	fclose (f);
	Con_Printf ("wrote %s\n", name);
}

/*
================
set_layout

The conversions for the page's layout, and vid_scanlines on a TT
================
*/
static void set_layout (void)
{
	if (tt_falcon)
	{
		c2p_full = c2p_falcon_full;
		c2p_half = c2p_falcon_half;
		sc_layout = SC_LAYOUT_FALCON;
	}
	else if (scanlines)
	{
		c2p_full = c2p_full1;
		c2p_half = c2p_half2;
		sc_layout = SC_LAYOUT_SCANLINES;
	}
	else
	{
		c2p_full = c2p_full2;
		c2p_half = c2p_half4;
		sc_layout = SC_LAYOUT_TT;
	}
}

/*
================
falcon_mode

A Falcon's 256 colours, 320 pixels across: 240 lines on VGA, each shown
twice; 200 on RGB or a TV, at the desktop's PAL or NTSC, as a monitor made
for one may not sync to the other (falcon_window makes them 240)
================
*/
static short falcon_mode (int vga)
{
	return BPS8 | COL40 | (vga ? VGA | VERTFLAG : old_mode & PAL);
}

/*
================
falcon_window

A Falcon's RGB or TV, its mode set, made 1.2 times as tall: the VIDEL's
window opened by 40 half-lines at each end, 20 lines of the beam. NTSC
has too few lines below the picture for 20 more, so the window moves up
into those above by what it lacks. 0, the window as it was, where there
is no room above either. After the VBL that takes the mode set.
================
*/
static int falcon_window (void)
{
	int vdb, vde, vbb, vbe;

	wait_vbl ();
	vdb = (VIDEL_VDB & 0x7FF) - 40;
	vde = (VIDEL_VDE & 0x7FF) + 40;
	vbb = VIDEL_VBB & 0x7FF;
	vbe = VIDEL_VBE & 0x7FF;
	if (vde > vbb)
	{
		vdb -= vde - vbb;
		vde = vbb;
	}
	if (vdb < vbe)
		return 0;
	VIDEL_VDB = vdb;
	VIDEL_VDE = vde;
	return 1;
}

/*
================
set_mode

TT low, or a Falcon's 256 colours, with page 0 on screen: from here
nothing is to be printed to TOS, whose text would go into the picture
================
*/
static void set_mode (void)
{
	int vga;

	sys_video_up = 1;
	mode_set = 1;
	if (tt_falcon)
	{
		vga = VgetMonitor () == MON_VGA;
		// TOS sets colours of its own a blank or two after: ours go after
		VsetScreen (page[0], page[0], 3, falcon_mode (vga));
		rows_lost = !vga && !falcon_window ();
		wait_vbl ();
		wait_vbl ();
	}
	else
		Setscreen (page[0], page[0], TT_LOW_REZ);
	shown = 0;
	flip_clock = TT_FRCLOCK;
}

/*
================
VID_TT_LogoStart

Before Host_Init, so that all of its loading is under the nr_ logo, which
types itself in on the page on screen until VID_TT_LogoEnd. It has the
screen and its first colours meanwhile, so VID_Update does nothing. With
-text there is no logo: the mode is the desktop's until then, and what
Host_Init prints goes to it (Sys_Printf).
================
*/
void VID_TT_LogoStart (void)
{
	byte *pages;
	long page_bytes;
	int i;

	// the pages: on 256 bytes, as the video base's low byte isn't on every
	// machine
	row_bytes = tt_falcon ? LINE_BYTES : 2 * LINE_BYTES;
	page_bytes = (long)row_bytes * CANVAS_H;
	pages = TT_AllocST (2 * page_bytes + 256);
	if (!pages)
		Sys_Error ("VID_TT_LogoStart: no ST-RAM for the screen");
	pages = (byte *)(((unsigned long)pages + 255) & ~255UL);
	page[0] = pages;
	page[1] = pages + page_bytes;
	memset (pages, 0, 2 * page_bytes);

	old_log = Logbase ();
	old_phys = Physbase ();
	if (tt_falcon)
	{
		if (VgetMonitor () == MON_MONO)
			Sys_Error ("TTQuake needs a colour monitor on a Falcon");
		old_mode = VsetMode (-1);
		for (i = 0; i < 16; i++)
			old_st_palette[i] = ST_PALETTE[i];
		for (i = 0; i < 256; i++)
			old_palette[i] = FALCON_PALETTE[i];
	}
	else
	{
		old_mode = Getrez ();
		for (i = 0; i < 256; i++)
			old_palette[i] = TT_PALETTE[i];
	}

	loading = 1;
	if (COM_CheckParm ("-text"))
		return;
	set_mode ();
	nr_logo_start (0);
}

/*
================
VID_TT_LogoEnd

Once Host_Init is done: the logo goes, after its 3 seconds at least, and
what the 2D has drawn by then is converted, with the game's colours.
================
*/
void VID_TT_LogoEnd (void)
{
	if (!loading)
		return;
	if (mode_set)
		nr_logo_finish ();
	else
		set_mode ();	// -text
	loading = 0;
	mark_all ();
	if (rows_lost)
		Con_Printf ("The Falcon's screen shows 200 of the 240 rows\n");
}

/*
================
VID_Init
================
*/
void VID_Init (unsigned char *palette)
{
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
	bar_copy = Hunk_HighAllocName (BAR_H * CANVAS_W, "barcopy");
	memset (canvas, 0, CANVAS_W * CANVAS_H);
	memset (viewbuf, 0, VIEW_W * VIEW_H);

	vid.buffer = vid.conbuffer = canvas;
	vid.rowbytes = vid.conrowbytes = CANVAS_W;
	vid.direct = NULL;

	// the z buffer and the surface cache: 256 KB, or with 16 MB of TT-RAM,
	// 1 MB, which makes a surface again a little less often (demo1 a
	// percent faster); in lean mode (tt.h) the TT draws no 3D, and has
	// neither
	if (!tt_lean)
	{
		zbuf = Hunk_HighAllocName (VIEW_W * VIEW_H * sizeof (short),
				"zbuffer");
		d_pzbuffer = zbuf;
		i = COM_CheckParm ("-surfcachesize");
		if (i && i < com_argc - 1)
			size = Q_atoi (com_argv[i + 1]) * 1024;
		else if (host_parms.memsize >= 12 * 1024 * 1024)
			size = 1024 * 1024;
		else
			size = 256 * 1024;
		D_InitCaches (Hunk_HighAllocName (size, "surfcache"), size);
	}

	set_layout ();
	VID_SetPalette (palette);	// written with the first page after the logo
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
	int i;

	if (!mode_set)
		return;
	mode_set = 0;
	if (tt_falcon)
		VsetScreen (old_log, old_phys, 3, old_mode);
	else
		Setscreen (old_log, old_phys, old_mode);
	wait_vbl ();
	if (tt_falcon)
		for (i = 0; i < 16; i++)
			ST_PALETTE[i] = old_st_palette[i];
	put_palette (old_palette);
}

void VID_Shutdown (void)
{
	if (loading && mode_set)
		nr_logo_finish ();	// an error: it would go on setting colours
	loading = 0;
	VID_TT_Restore ();
}

/*
================
set_scanlines

Scanlines on: both pages' odd scanlines black, as nothing will draw them.
On or off, every row converted again. A TT's: a Falcon's page has a line a
canvas row.
================
*/
static void set_scanlines (int on)
{
	int p, y;

	scanlines = on;
	if (on)
		for (p = 0; p < 2; p++)
			for (y = 1; y < 2 * CANVAS_H; y += 2)
				memset (page[p] + y * LINE_BYTES, 0, LINE_BYTES);
	set_layout ();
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
		c2p_full (canvas + start * CANVAS_W + x0, CANVAS_W,
				dst + start * row_bytes + x0, (x1 - x0) >> 4, y - start);
	}
}

/*
================
bar_changes

Of each status bar row from y0 down that the 2D drew in, the groups of 16
pixels that differ from the row's copy: copied, and marked for both pages
(VID_MarkRows set both pages' bits). Two rows of 320 bytes for each row the
bar drew, a long at a time with cmpm.l: GCC's loop, four longs at a time
in registers, took 1.7 times as long.
================
*/
static void __attribute__ ((noinline)) bar_changes (int y0)
{
	unsigned long *c, *k;
	byte *d;
	int y;

	if (!bar_busy)
		return;
	if (y0 < BAR_Y)
		y0 = BAR_Y;
	for (y = y0; y < CANVAS_H; y++)
	{
		if ((rowdirty[y] & (KEPT | OVERLAY)) != (KEPT | OVERLAY))
			continue;
		rowdirty[y] &= ~OVERLAY;
		c = (unsigned long *)(canvas + y * CANVAS_W);
		k = (unsigned long *)(bar_copy + (y - BAR_Y) * CANVAS_W);
		d = bar_dirty[y - BAR_Y];
		// at a difference, the group's longs from there on are copied
		__asm__ volatile (
			"1:	cmpm.l	(%0)+,(%1)+\n"
			"	bne.s	2f\n"
			"	cmpm.l	(%0)+,(%1)+\n"
			"	bne.s	3f\n"
			"	cmpm.l	(%0)+,(%1)+\n"
			"	bne.s	4f\n"
			"	cmpm.l	(%0)+,(%1)+\n"
			"	bne.s	5f\n"
			"	addq.l	#1,%2\n"
			"	cmp.l	%0,%3\n"
			"	bne.s	1b\n"
			"	bra.s	9f\n"
			"2:	move.l	-4(%1),-4(%0)\n"
			"	move.l	(%1)+,(%0)+\n"
			"	move.l	(%1)+,(%0)+\n"
			"	move.l	(%1)+,(%0)+\n"
			"	bra.s	6f\n"
			"3:	move.l	-4(%1),-4(%0)\n"
			"	move.l	(%1)+,(%0)+\n"
			"	move.l	(%1)+,(%0)+\n"
			"	bra.s	6f\n"
			"4:	move.l	-4(%1),-4(%0)\n"
			"	move.l	(%1)+,(%0)+\n"
			"	bra.s	6f\n"
			"5:	move.l	-4(%1),-4(%0)\n"
			"6:	move.b	%4,(%2)+\n"
			"	cmp.l	%0,%3\n"
			"	bne.s	1b\n"
			"9:\n"
			: "+a" (k), "+a" (c), "+a" (d)
			: "a" (k + CANVAS_W / 4), "i" (DIRTY_PAGES)
			: "cc", "memory");
	}
}

/*
================
convert_bar

Canvas rows y0 to the bottom, below the view or with none: above the
bar's, as convert_runs; of a bar row, the groups marked for this page. A
bar row with no copy is copied, and goes whole to both pages.
================
*/
static void convert_bar (byte *dst, int y0, int bit)
{
	byte *d;
	int y, g, g0, f, left = 0;

	if (y0 < BAR_Y)
	{
		convert_runs (dst, y0, BAR_Y, 0, CANVAS_W, bit);
		y0 = BAR_Y;
	}
	if (!bar_busy)
		return;
	for (y = y0; y < CANVAS_H; y++)
	{
		f = rowdirty[y];
		left |= f;
		if ((f & (KEPT | bit)) == KEPT)
			continue;
		d = bar_dirty[y - BAR_Y];
		if (!(f & KEPT))
		{
			memcpy (bar_copy + (y - BAR_Y) * CANVAS_W, canvas + y * CANVAS_W,
					CANVAS_W);
			memset (d, DIRTY_PAGES, GROUPS);
			rowdirty[y] = (f | KEPT | DIRTY_PAGES) & ~OVERLAY;
			left |= DIRTY_PAGES;
		}
		for (g = 0; g < GROUPS; )
		{
			if (!(d[g] & bit))
			{
				g++;
				continue;
			}
			g0 = g;
			while (g < GROUPS && (d[g] & bit))
				d[g++] &= ~bit;
			c2p_full (canvas + y * CANVAS_W + g0 * 16, CANVAS_W,
					dst + y * row_bytes + g0 * 16, g - g0, 1);
		}
	}
	// the other page's groups, or none
	bar_busy = (left & DIRTY_PAGES & ~bit) != 0;
}

/* a group of 16 canvas pixels that the 2D left alone: TRANSPARENT is 255,
 * so its four longs ANDed are all ones */
static inline int group_clear (const unsigned long *l)
{
	return (l[0] & l[1] & l[2] & l[3]) == 0xffffffffUL;
}

/*
================
compose_groups

A canvas row inside the view that the 2D drew in, over the view's own
pixels, which are on the page already. Only the groups of 16 pixels the
2D drew in are put together, the 3D under the 2D's pixels, and converted
(c2p_full), a run of them at a time: a message or the crosshair covers
a few of a row's groups. The 3D's pixels are the TT's view, or with sc
the SidecarT's copy of it, two a word, the first in the low byte. The
row's view pixels are TRANSPARENT again after. Not inline, as inside
VID_Update it took the registers of VID_Update's loop over the rows.
================
*/
static void __attribute__ ((noinline)) compose_groups (byte *dst, int y,
		int sc)
{
	unsigned long *row = (unsigned long *)(canvas + y * CANVAS_W + view.x);
	int groups = view.width >> 4;
	int g = 0, g0, i, p, w;
	byte *c, *o, *v;
	const volatile unsigned short *s;

	for (;;)
	{
		while (g < groups && group_clear (row + g * 4))
			g++;
		if (g == groups)
			return;
		g0 = g;
		while (g < groups && !group_clear (row + g * 4))
			g++;

		c = (byte *)(row + g0 * 4);
		o = compose + g0 * 16;
		if (sc)
		{
			s = SC_ViewRow ((y - view.y) >> 1) + g0 * 4;
			for (i = (g - g0) * 4; i; i--)
			{
				w = *s++;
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
		}
		else
		{
			v = viewbuf + (y >> 1) * VIEW_W + (view.x >> 1) + g0 * 8;
			for (i = (g - g0) * 8; i; i--)
			{
				p = *v++;
				*o++ = *c == TRANSPARENT ? p : *c;
				*c++ = TRANSPARENT;
				*o++ = *c == TRANSPARENT ? p : *c;
				*c++ = TRANSPARENT;
			}
		}
		c2p_full (compose + g0 * 16, CANVAS_W,
				dst + y * row_bytes + view.x + g0 * 16, g - g0, 1);
	}
}

/*
================
put_view

The view's pixels, to page p at dst. While the player stands still, most of
its rows are as they were: only those that differ from what the page holds,
by their sums, a long each
================
*/
static void put_rows (byte *dst, int row, int rows)
{
	dst += (view.y + row * 2) * row_bytes + view.x;
	if (view_drawn == 2)
		SC_CopyRows (dst, row, rows, sc_layout);
	else
		c2p_half (viewbuf + ((view.y >> 1) + row) * VIEW_W + (view.x >> 1),
				VIEW_W, dst, view.width >> 4, rows);
}

static void put_view (byte *dst, int p)
{
	unsigned long now[VIEW_H], *was = page_sums[p];
	int rows = view.height >> 1;
	int row, start;

	if (!(view_drawn == 2 ? SC_RowSums (now, rows) :
			R_RowSums (now, rows)))
	{
		page_sums_of[p] = 0;
		put_rows (dst, 0, rows);
		return;
	}
	if (page_sums_of[p] != view_drawn)
		memset (was, 0, sizeof (page_sums[p]));
	page_sums_of[p] = view_drawn;
	for (row = 0; row < rows; )
	{
		if (now[row] == was[row])
		{
			row++;
			continue;
		}
		start = row;
		for ( ; row < rows && now[row] != was[row]; row++)
			was[row] = now[row];
		put_rows (dst, start, row - start);
	}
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
	int y, y0, y1;
	int bus = 0;

	if (loading)
		return;		// the screen is the logo's until VID_TT_LogoEnd

	// the status bar's changes
	bar_changes (view_drawn && view.width ? view.y + view.height : 0);

	// the page went off screen at the VBL after the flip: wait for it
	while (TT_FRCLOCK == flip_clock)
		;
	dst = page[hidden];

	if (!tt_falcon && (vid_scanlines.value != 0) != scanlines)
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
		convert_bar (dst, y1, bit);
		convert_runs (dst, y0, y1, 0, view.x, bit);
		convert_runs (dst, y0, y1, view.x + view.width, CANVAS_W, bit);

		// the view, then the 2D over it, where it drew
		put_view (dst, hidden);
		for (y = y0; y < y1; y++)
			if (rowdirty[y] & OVERLAY)
			{
				compose_groups (dst, y, view_drawn == 2);
				page_sums[hidden][(y - y0) >> 1] = 0;
				rowdirty[y] &= ~OVERLAY;
			}
		for (y = 0; y < CANVAS_H; y++)
			rowdirty[y] &= ~bit;
		// a bar row in the view (viewsize 110 or 120) has no copy
		for (y = BAR_Y; y < y1; y++)
		{
			rowdirty[y] &= ~KEPT;
			bar_busy = 1;
		}
	}
	else
	{
		convert_bar (dst, 0, bit);
		for (y = 0; y < CANVAS_H; y++)
			rowdirty[y] &= ~(bit | OVERLAY);
		page_sums_of[hidden] = 0;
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
VID_TT_Box

While the level goes to the SidecarT, which takes tens of seconds with
nothing else moving: a box under the loading plaque, a title, a line of
text and a bar done/256 full, straight onto the page on screen; with no
title, only the text and the bar again. The canvas is left as it is, and
the box's rows are drawn again when the game draws.
================
*/
#define BOX_X		16
#define BOX_W		288
#define BOX_Y		112		// the plaque is on rows 84 to 107
#define BOX_H		37
#define BOX_FRAME	6		// Quake's palette: a grey
#define BOX_EMPTY	2		// a darker one
#define BOX_FULL	108		// an orange

extern byte *draw_chars;

// a line of 8x8 characters, centred in the box: row y of them
static void box_line (const char *s, int y, int gold)
{
	const byte *src;
	byte *o;
	int len = strlen (s), x, i, c;

	if (len > BOX_W / 8)
		len = BOX_W / 8;
	o = compose + (BOX_W - len * 8) / 2;
	for (x = 0; x < len; x++, o += 8)
	{
		c = (byte)s[x] | gold;
		src = draw_chars + ((c >> 4) << 10) + ((c & 15) << 3) + (y << 7);
		for (i = 0; i < 8; i++)
			if (src[i])
				o[i] = src[i];
	}
}

void VID_TT_Box (const char *title, const char *text, int done)
{
	byte *dst;
	int y, y1, fill;

	if (!mode_set)
		return;
	if (done < 0)
		done = 0;
	if (done > 256)
		done = 256;
	fill = (BOX_W - 10) * done >> 8;
	y = title ? 0 : 14;
	y1 = title ? BOX_H : 34;
	dst = page[shown] + (BOX_Y + y) * row_bytes + BOX_X;
	for ( ; y < y1; y++, dst += row_bytes)
	{
		memset (compose, 0, BOX_W);
		if (y >= 3 && y < 11)
			box_line (title, y - 3, 128);
		else if (y >= 14 && y < 22)
			box_line (text, y - 14, 0);
		else if (y >= 26 && y < 34)
		{
			memset (compose + 4, BOX_FRAME, BOX_W - 8);
			if (y > 26 && y < 33)
			{
				memset (compose + 5, BOX_EMPTY, BOX_W - 10);
				memset (compose + 5, BOX_FULL, fill);
			}
		}
		c2p_full (compose, CANVAS_W, dst, BOX_W >> 4, 1);
		rowdirty[BOX_Y + y] = (rowdirty[BOX_Y + y] | DIRTY_PAGES) & ~KEPT;
		bar_busy = 1;
	}
	page_sums_of[shown] = 0;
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
