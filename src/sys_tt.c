/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Based on id Software's sys_null.c and sys_dos.c:
 * Copyright (C) 1996-1997 Id Software, Inc.
 * GPL-2.0-or-later.
 */

/*
 * TTQuake's system driver: files, time, memory, errors and the main loop,
 * on TOS. The game runs in supervisor mode throughout: main() enters it,
 * and Sys_Quit and Sys_Error come back to main() (longjmp) to leave it at
 * the same depth, whatever called them.
 */

#include <errno.h>
#include <setjmp.h>
#include <fcntl.h>
#include <unistd.h>
#include <mint/osbind.h>
#undef K_ALT
#undef K_CTRL
#undef K_LSHIFT
#undef K_RSHIFT
#include <mint/cookie.h>

#include "quakedef.h"
#include "tt.h"
#include "sc_tt.h"

/* MiNTLib's stack: main()'s only. The game runs on a stack of its own,
 * GAME_STACK bytes (tt.h) in TT-RAM on 16 bytes (TOS loads a program 2
 * bytes off a long as often as not, and every long on a stack 2 bytes off
 * takes two bus cycles). The stack is filled with STACK_FILL so that ttmem
 * can say how deep it has been. */
long _stksize = 16 * 1024;
#define STACK_FILL	0x5A
#define STACK_FILL4	0x5A5A5A5AL
#define STACK_GUARD	1024		// the bottom bytes checked each frame

static byte *game_stack;

long TT_StackUsed (void)
{
	byte *p = game_stack;

	while (p < game_stack + GAME_STACK && *p == STACK_FILL)
		p++;
	return game_stack + GAME_STACK - p;
}

/* calls fn with the stack pointer at top, and puts it back after */
void tt_call_on_stack (void (*fn) (void), void *top);
__asm__ (
	"	.text\n"
	"	.globl	tt_call_on_stack\n"
	"tt_call_on_stack:\n"
	"	move.l	4(%sp),%a0\n"
	"	move.l	8(%sp),%a1\n"
	"	move.l	%sp,-(%a1)\n"
	"	move.l	%a1,%sp\n"
	"	jsr	(%a0)\n"
	"	move.l	(%sp),%sp\n"
	"	rts\n");

qboolean isDedicated = false;
extern qboolean con_debuglog;

static jmp_buf quit_jmp;
static int quit_code;
static int restored;
/* 0 until the video mode is set: until then Sys_Printf writes to TOS's
 * console, which afterwards would draw into the picture */
int sys_video_up;
static char sys_error_text[1024];

/*
===============================================================================

MEMORY

===============================================================================
*/

static void *aligned (void *p)
{
	return p ? (void *)(((unsigned long)p + 15) & ~15UL) : NULL;
}

void *TT_AllocAny (long size)
{
	/* mode 3: TT-RAM preferred, ST-RAM if there is none */
	return aligned ((void *)Mxalloc (size + 16, 3));
}

void *TT_AllocST (long size)
{
	return aligned ((void *)Mxalloc (size + 16, 0));
}

/* what the screens and the sound's ring take of ST-RAM, at most: two TT
 * low pages (vid_tt.c) and 16 KB (snd_tt.c), with some to spare */
#define ST_NEEDS	(384 * 1024L)

/* and what MiNTLib's own allocations take of TT-RAM, if there is any */
#define LIB_NEEDS	(96 * 1024L)

/* The memory: the hunk in the larger of TT-RAM and the ST-RAM the screens
 * and the sound leave, and the cache in the other too (Cache_Arena): on a
 * TT, the hunk in TT-RAM and the cache in ST-RAM as well. A Falcon has
 * ST-RAM only. Mxalloc's modes: 0 ST-RAM, 1 TT-RAM. */
static long hunk_size, arena_size;
static int hunk_mode, arena_mode;

static void plan_memory (void)
{
	long tt = Mxalloc (-1, 1) - LIB_NEEDS;
	long st = Mxalloc (-1, 0) - ST_NEEDS;

	if (tt > st)
	{
		hunk_size = tt, hunk_mode = 1;
		arena_size = st, arena_mode = 0;
	}
	else
	{
		// a Falcon's, or a TT's with little TT-RAM: the hunk in ST-RAM
		hunk_size = st - LIB_NEEDS, hunk_mode = 0;
		arena_size = tt, arena_mode = 1;
	}
	if (arena_size < 64 * 1024)
		arena_size = 0;
}

static void *alloc_mode (long size, int mode)
{
	return aligned ((void *)Mxalloc (size + 16, mode));
}

/*
===============================================================================

FILE IO

===============================================================================
*/

#define MAX_HANDLES 16
static FILE *sys_handles[MAX_HANDLES];

static int findhandle (void)
{
	int i;

	for (i = 1; i < MAX_HANDLES; i++)
		if (!sys_handles[i])
			return i;
	Sys_Error ("out of handles");
	return -1;
}

static int filelength (FILE *f)
{
	int pos, end;

	pos = ftell (f);
	fseek (f, 0, SEEK_END);
	end = ftell (f);
	fseek (f, pos, SEEK_SET);
	return end;
}

int Sys_FileOpenRead (char *path, int *hndl)
{
	FILE *f;
	int i;

	i = findhandle ();
	f = fopen (path, "rb");
	if (!f)
	{
		*hndl = -1;
		return -1;
	}
	/* Quake reads its pak files in large pieces: no stdio buffer to copy
	 * them through */
	setvbuf (f, NULL, _IONBF, 0);
	sys_handles[i] = f;
	*hndl = i;
	return filelength (f);
}

int Sys_FileOpenWrite (char *path)
{
	FILE *f;
	int i;

	i = findhandle ();
	f = fopen (path, "wb");
	if (!f)
		Sys_Error ("Error opening %s: %s", path, strerror (errno));
	sys_handles[i] = f;
	return i;
}

void Sys_FileClose (int handle)
{
	fclose (sys_handles[handle]);
	sys_handles[handle] = NULL;
}

void Sys_FileSeek (int handle, int position)
{
	fseek (sys_handles[handle], position, SEEK_SET);
}

int Sys_FileRead (int handle, void *dest, int count)
{
	return fread (dest, 1, count, sys_handles[handle]);
}

int Sys_FileWrite (int handle, void *data, int count)
{
	return fwrite (data, 1, count, sys_handles[handle]);
}

int Sys_FileTime (char *path)
{
	FILE *f;

	f = fopen (path, "rb");
	if (f)
	{
		fclose (f);
		return 1;
	}
	return -1;
}

void Sys_mkdir (char *path)
{
	Dcreate (path);
}

void Sys_DebugLog (char *file, char *fmt, ...)
{
	va_list argptr;
	static char data[1024];
	int fd;

	va_start (argptr, fmt);
	vsprintf (data, fmt, argptr);
	va_end (argptr);
	fd = open (file, O_WRONLY | O_CREAT | O_APPEND, 0666);
	if (fd < 0)
		return;
	write (fd, data, strlen (data));
	close (fd);
}

/*
===============================================================================

SYSTEM IO

===============================================================================
*/

void Sys_MakeCodeWriteable (unsigned long startaddr, unsigned long length)
{
}

/* The TT's internal speaker: the PSG's port A (register 14), bit 6, set
 * for off. Off while TTQuake runs, and on again at the end if it was on.
 * Through the XBIOS, which changes the port with interrupts masked, as
 * TOS's floppy code changes the drive bits in the same register from its
 * VBL. Ongibit ORs its mask into the port and Offgibit ANDs it (MiNTLib
 * names their arguments the other way round). The Falcon's is left as it
 * is. */
#define PSG_PORT_A	14
#define SPEAKER_OFF	0x40

static int speaker_was_on;

static void speaker_off (void)
{
	if (tt_falcon)
		return;
	speaker_was_on = !(Giaccess (0, PSG_PORT_A) & SPEAKER_OFF);
	Ongibit (SPEAKER_OFF);
}

/* Puts the machine back: the drivers each undo only what they did, so
 * this is safe at any point, twice or from the terminate vector */
void TT_Restore (void)
{
	if (restored)
		return;
	restored = 1;
	SND_TT_Restore ();
	IN_TT_Restore ();
	VID_TT_Restore ();
	sys_video_up = 0;
	if (speaker_was_on)
		Offgibit (0xff & ~SPEAKER_OFF);
}

static void sys_leave (int code)
{
	quit_code = code;
	longjmp (quit_jmp, 1);
}

void Sys_Error (char *error, ...)
{
	va_list argptr;
	static int in_error;

	va_start (argptr, error);
	vsnprintf (sys_error_text, sizeof (sys_error_text), error, argptr);
	va_end (argptr);

	if (!in_error)
	{
		in_error = 1;
		if (con_debuglog)
			Sys_DebugLog (va ("%s/qconsole.log", com_gamedir), "Sys_Error: %s\n",
						  sys_error_text);
		Host_Shutdown ();
	}
	sys_leave (1);
}

void Sys_Printf (char *fmt, ...)
{
	va_list argptr;
	static char text[1024];
	char *s;

	if (sys_video_up)
		return;
	va_start (argptr, fmt);
	vsnprintf (text, sizeof (text), fmt, argptr);
	va_end (argptr);
	/* TOS's console wants CR LF; Quake's colour bit off */
	for (s = text; *s; s++)
	{
		if (*s == '\n')
			Bconout (2, '\r');
		Bconout (2, *s & 0x7f);
	}
}

void Sys_Quit (void)
{
	if (con_debuglog)
		Sys_DebugLog (va ("%s/qconsole.log", com_gamedir), "TTQuake quit\n");
	Host_Shutdown ();
	sys_leave (0);
}

double Sys_FloatTime (void)
{
	return TT_HZ200 * (1.0 / 200.0);
}

char *Sys_ConsoleInput (void)
{
	return NULL;
}

void Sys_Sleep (void)
{
}

void Sys_SendKeyEvents (void)
{
	IN_TT_SendKeyEvents ();
}

void Sys_HighFPPrecision (void)
{
}

void Sys_LowFPPrecision (void)
{
}

/*
===============================================================================

MAIN

===============================================================================
*/

/* Hatari can't give an autostarted program a command line: if there is
 * none, ARGS.TXT beside the program gives one, words split by spaces or
 * new lines */
static int sys_argc;
static char *sys_argv[MAX_NUM_ARGVS];
static char sys_argbuf[1024];

static void read_args_file (char *argv0)
{
	FILE *f;
	int n, i;
	char *s;

	f = fopen ("ARGS.TXT", "rb");
	if (!f)
		return;
	n = fread (sys_argbuf, 1, sizeof (sys_argbuf) - 1, f);
	fclose (f);
	if (n <= 0)
		return;
	sys_argbuf[n] = 0;
	sys_argv[0] = argv0;
	sys_argc = 1;
	s = sys_argbuf;
	while (*s && sys_argc < MAX_NUM_ARGVS)
	{
		while (*s && (unsigned char)*s <= ' ')
			s++;
		if (!*s)
			break;
		sys_argv[sys_argc++] = s;
		while (*s && (unsigned char)*s > ' ')
			s++;
		if (*s)
			*s++ = 0;
	}
	for (i = sys_argc; i < MAX_NUM_ARGVS; i++)
		sys_argv[i] = NULL;
}

/* TOS's terminate vector (etv_term, through Setexc): anything that ends
 * the program without going through Sys_Quit or Sys_Error (a bus error's
 * bombs, say) still puts the keyboard, sound and screen back */
static void (*old_term) (void);

static void term_handler (void)
{
	Setexc (0x102, (void *)old_term);
	TT_Restore ();
	if (old_term)
		old_term ();
}

int tt_falcon;
int tt_lean;

/* _VDO's high word */
#define VDO_TT		2
#define VDO_FALCON	3

/* A Falcon without an FPU doesn't get this far: MiNTLib's start-up, built
 * for one, says the program needs a 68881 or higher and stops. */
static void check_machine (void)
{
	long vdo = 0, cpu = 0;

	if (Getcookie (C__VDO, &vdo) != C_FOUND ||
			((vdo >> 16) != VDO_TT && (vdo >> 16) != VDO_FALCON))
	{
		printf ("Sorry, TTQuake needs an Atari TT or Falcon.\r\n");
		Cconin ();
		exit (1);
	}
	tt_falcon = (vdo >> 16) == VDO_FALCON;
	Getcookie (C__CPU, &cpu);
	if (cpu < 30)
	{
		printf ("TTQuake needs a 68030.\r\n");
		Cconin ();
		exit (1);
	}
}

static quakeparms_t parms;

/* Stops the game if it has gone into the bottom of its stack, as the next
 * frame might go past it, over whatever is below */
static void check_stack (void)
{
	const long *p = (const long *)game_stack;
	int i;

	for (i = 0; i < STACK_GUARD / 4; i++)
		if (p[i] != STACK_FILL4)
			Sys_Error ("The game's stack is too small: GAME_STACK, tt.h");
}

/* on the game's stack: until Sys_Quit or Sys_Error */
static void game_main (void)
{
	double time, oldtime, newtime;

	if (setjmp (quit_jmp))
		return;
	Host_Init (&parms);
	oldtime = Sys_FloatTime ();
	for (;;)
	{
		newtime = Sys_FloatTime ();
		time = newtime - oldtime;
		Host_Frame (time);
		check_stack ();
		oldtime = newtime;
	}
}

/* lean mode (tt.h): the hunk held at most 2.35 MB in a level of
 * tests/mem.txt, as E1M4 loaded (ttmem), and the cache wants about 1 MB
 * besides, in the hunk or the other RAM */
#define LEAN_HUNK	(2560 * 1024L)
#define LEAN_TOTAL	(3584 * 1024L)

/* the MB, rounded up, that a need for at least need of have is short */
static int short_mb (long need, long have)
{
	return need > have ? (int)((need - have + 0xFFFFF) >> 20) : 0;
}

/* Too little memory for TTQuake: how much more, and whether the Quake
 * Accelerator would do instead */
static void too_little (long hunk, long both, int accel)
{
	int more = short_mb (MINIMUM_MEMORY, hunk);
	int lean = short_mb (LEAN_HUNK, hunk);

	if (lean < short_mb (LEAN_TOTAL, both))
		lean = short_mb (LEAN_TOTAL, both);
	if (accel)
		printf ("TTQuake needs %d MB more memory to run with the Quake"
				" Accelerator.\r\n", lean);
	else if (!lean)
		printf ("TTQuake needs %d MB more memory, or the Quake"
				" Accelerator.\r\n", more);
	else
		printf ("TTQuake needs %d MB more memory, or %d MB more and the"
				" Quake Accelerator.\r\n", more, lean);
	printf ("See neilrackett.com/atarist for more information.\r\n");
	Cconin ();
	exit (1);
}

int main (int argc, char **argv)
{
	long old_ssp;
	long size;
	byte *base, *arena;
	int accel;

	check_machine ();

	if (argc <= 1)
	{
		read_args_file (argv[0]);
		if (sys_argc > 1)
		{
			argc = sys_argc;
			argv = sys_argv;
		}
	}
	COM_InitArgv (argc, argv);

	/* the Quake Accelerator, if there is one, before the game takes the
	 * screen: the first time, it gets a copy of the paks */
	accel = SC_Start ();

	/* the hunk: what TT-RAM (or ST-RAM) is left, less what MiNTLib's own
	 * allocations need, or -mem MB */
	game_stack = TT_AllocAny (GAME_STACK);
	if (!game_stack)
	{
		printf ("Couldn't allocate the stack.\r\n");
		Cconin ();
		exit (1);
	}
	memset (game_stack, STACK_FILL, GAME_STACK);
	plan_memory ();
	size = hunk_size;
	{
		int p = COM_CheckParm ("-mem");
		if (p && p < com_argc - 1)
			size = (long)(Q_atof (com_argv[p + 1]) * 1024 * 1024);
	}

	/* too little for the TT to draw, or -lean: lean, if the Quake
	 * Accelerator is there */
	if (size < MINIMUM_MEMORY || COM_CheckParm ("-lean"))
	{
		if (accel && size >= LEAN_HUNK && size + arena_size >= LEAN_TOTAL)
			tt_lean = 1;
		else if (size < MINIMUM_MEMORY)
			too_little (size, size + arena_size, accel);
	}
	base = alloc_mode (size, hunk_mode);
	if (!base)
	{
		printf ("Couldn't allocate %ldK for the hunk.\r\n", size / 1024);
		Cconin ();
		exit (1);
	}

	arena = arena_size ? alloc_mode (arena_size - 16, arena_mode) : NULL;
	if (arena)
		Cache_Arena (arena, arena_size - 16);

	parms.memsize = size - 16;
	parms.membase = base;
	parms.basedir = ".";
	parms.cachedir = NULL;
	parms.argc = com_argc;
	parms.argv = com_argv;

	IN_PadFind ();		/* in user mode: it uses Supexec */
	old_ssp = Super (0L);
	old_term = (void (*) (void))Setexc (0x102, (void *)term_handler);
	speaker_off ();

	printf ("TTQuake: %ldK for the hunk at %08lx, %ldK for the cache at"
			" %08lx, program at %08lx%s\r\n", size / 1024, (long)base,
			arena ? arena_size / 1024 : 0, (long)arena, (long)main,
			tt_lean ? ", lean" : "");
	tt_call_on_stack (game_main, game_stack + GAME_STACK);

	TT_Restore ();
	Setexc (0x102, (void *)old_term);
	Super ((void *)old_ssp);
	if (quit_code)
	{
		printf ("\r\nSys_Error: %s\r\n", sys_error_text);
		if (!COM_CheckParm ("-condebug"))
		{
			printf ("Press a key.\r\n");
			Cconin ();
		}
	}
	return quit_code;
}
