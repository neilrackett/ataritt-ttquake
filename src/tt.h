/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * TTQUAKE: what the TT's own drivers (sys_tt.c, vid_tt.c, in_tt.c,
 * snd_tt.c and c2p_tt.S) share. The game runs in supervisor mode from
 * start to finish, so the drivers read and write the hardware and TOS's
 * system variables directly.
 */

#ifndef TT_H
#define TT_H

/* TOS's system variables */
#define TT_HZ200        (*(volatile unsigned long *)0x4BAL)    /* 200 Hz clock */
#define TT_FRCLOCK      (*(volatile unsigned long *)0x466L)    /* VBL count */

/* Memory: TT-RAM where there is some, else ST-RAM; ST-RAM for what the
 * video and DMA sound read. Blocks start on 16 bytes. Never freed but by
 * the program's end. */
void *TT_AllocAny (long size);
void *TT_AllocST (long size);
long TT_FreeAny (void);			/* largest block TT_AllocAny could give */

/* Called by Sys_Quit and Sys_Error, and by TOS's terminate vector if the
 * program ends any other way: puts the machine back as it was */
void TT_Restore (void);

/* vid_tt.c */
void VID_TT_Restore (void);
void VID_Begin3D (void);		/* R_RenderView draws into the 3D view */
void VID_End3D (void);
void VID_MarkRows (int y, int h);	/* 2D drew rows y to y+h-1 of the canvas */
void VID_TileClearView (int x, int y, int w, int h);	/* no tile over the 3D */
void VID_ViewSidecart (void);	/* the SidecarT draws the view this frame */

/* in_tt.c */
void IN_TT_Restore (void);
void IN_TT_SendKeyEvents (void);

/* snd_tt.c */
void SND_TT_Restore (void);

/* c2p_tt.S: 8 planes, TT low's 320-byte scanlines. A group is 16 screen
 * pixels: 16 bytes of the canvas, or 8 of the 3D view each shown twice. */
void c2p_full2 (const unsigned char *src, long srcpitch, unsigned char *dst, long groups, long rows);
void c2p_half4 (const unsigned char *src, long srcpitch, unsigned char *dst, long groups, long rows);
void c2p_full1 (const unsigned char *src, long srcpitch, unsigned char *dst, long groups, long rows);
void c2p_half2 (const unsigned char *src, long srcpitch, unsigned char *dst, long groups, long rows);

#endif
