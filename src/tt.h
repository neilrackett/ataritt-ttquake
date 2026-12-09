/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * TTQuake: what the TT's own drivers (sys_tt.c, vid_tt.c, in_tt.c,
 * snd_tt.c and c2p_tt.S) share. The game runs in supervisor mode from
 * start to finish, so the drivers read and write the hardware and TOS's
 * system variables directly. A Falcon with an FPU runs it too: the
 * drivers say where it differs (tt_falcon).
 */

#ifndef TT_H
#define TT_H

/* TOS's system variables */
#define TT_HZ200        (*(volatile unsigned long *)0x4BAL)    /* 200 Hz clock */
#define TT_FRCLOCK      (*(volatile unsigned long *)0x466L)    /* VBL count */

/* sys_tt.c: a Falcon, not a TT */
extern int tt_falcon;

/* sys_tt.c: lean, with too little memory for the TT's own renderer, and
 * the Quake Accelerator drawing the view. The TT keeps of each level what
 * the game needs, and of each alias model all but its skins; the
 * accelerator makes its pack from its own copies of the paks. There is no
 * surface cache or z buffer, and if the accelerator stops, so does the
 * game. -lean asks for it with memory enough. */
extern int tt_lean;

/* Memory: TT-RAM where there is some, else ST-RAM; ST-RAM for what the
 * video and DMA sound read. Blocks start on 16 bytes. Never freed but by
 * the program's end. */
void *TT_AllocAny (long size);
void *TT_AllocST (long size);

/* The game's stack. id's renderer keeps its work there: the edges and
 * surfaces (R_EdgeDrawing, 125 KB), and the spans (R_ScanEdges, 47 KB) or
 * a brush model's clipped edges (R_DrawSolidClippedSubmodelPolygons,
 * 49 KB, and its recursion through the BSP): 177 KB at most in mem.txt. It
 * was 192 KB with id's warp buffer (63 KB) on it too, and the spans ran
 * over the end of the program's BSS. */
#define GAME_STACK	(224 * 1024L)

/* Lean (above), the TT never draws, and needs far less: the deepest the
 * stack goes is a level's load, under id's 32 KB arrays of a line of a
 * saved game (Host_Loadgame_f) or of the level's model and sound names
 * (CL_ParseServerInfo), 53 KB at most in the tests. The rest is for what
 * Hatari's GEMDOS drive doesn't run, a hard disk's driver, and the
 * interrupts, as the game runs in supervisor mode. */
#define LEAN_STACK	(80 * 1024L)
extern long tt_stack_size;		/* GAME_STACK, or LEAN_STACK lean */
long TT_StackUsed (void);		/* the most of it used yet */

/* Called by Sys_Quit and Sys_Error, and by TOS's terminate vector if the
 * program ends any other way: puts the machine back as it was */
void TT_Restore (void);

/* printf to TOS, and with -condebug to TTQUAKE.LOG too (sys_tt.c) */
void TT_Say (const char *fmt, ...) __attribute__ ((format (printf, 1, 2)));

/* vid_tt.c (and its part in vid.h) */
void VID_TT_Restore (void);
void VID_TT_Box (const char *title, const char *text, int done);	/* of 256 */
void VID_TT_SplashEnd (void);	/* from game_main, once Host_Init is done */

/* splash_tt.c, made by tools/png2splash.py: the splash's colours, and its
 * pixels as (count, colour) runs */
extern const int splash_w, splash_h, splash_colours, splash_rle_bytes;
extern const unsigned char splash_palette[][3];
extern const unsigned char splash_rle[];

/* in_tt.c */
void IN_TT_Restore (void);
void IN_TT_SendKeyEvents (void);

/* in_pad_tt.c: joystick 1, and gamepads through Xpad. IN_PadFind runs in
 * user mode, before the game goes into supervisor mode. */
void IN_PadFind (void);
void IN_PadInit (void);
void IN_PadJoystick (int data);
void IN_PadFrame (void);
void IN_PadMove (usercmd_t *cmd);

/* snd_tt.c */
void SND_TT_Restore (void);

/* c2p_tt.S: 8 planes, 320-byte scanlines: TT low's, two a canvas row, or
 * a Falcon's, one a canvas row (c2p_falcon_*). A group is 16 screen
 * pixels: 16 bytes of the canvas, or 8 of the 3D view each shown twice. */
void c2p_full2 (const unsigned char *src, long srcpitch, unsigned char *dst, long groups, long rows);
void c2p_half4 (const unsigned char *src, long srcpitch, unsigned char *dst, long groups, long rows);
void c2p_full1 (const unsigned char *src, long srcpitch, unsigned char *dst, long groups, long rows);
void c2p_half2 (const unsigned char *src, long srcpitch, unsigned char *dst, long groups, long rows);
void c2p_falcon_full (const unsigned char *src, long srcpitch, unsigned char *dst, long groups, long rows);
void c2p_falcon_half (const unsigned char *src, long srcpitch, unsigned char *dst, long groups, long rows);

#endif
