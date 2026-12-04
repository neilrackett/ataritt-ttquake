/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Based on id Software's sys_null.c and sys_dos.c:
 * Copyright (C) 1996-1997 Id Software, Inc.
 * GPL-2.0-or-later.
 */

/*
 * TTQUAKE's system driver: files, time, memory, errors and the main loop,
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

/* MiNTLib's stack: main()'s only. The game runs on a stack of its own,
 * GAME_STACK bytes in TT-RAM on 16 bytes (TOS loads a program 2 bytes off
 * a long as often as not, and every long on a stack 2 bytes off takes two
 * bus cycles): Quake's recursion and the alias models' arrays need more
 * than MiNTLib's default. */
long _stksize = 16 * 1024;
#define GAME_STACK	(192 * 1024)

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
static int in_super;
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

long TT_FreeAny (void)
{
	long tt = Mxalloc (-1, 1);
	long st = Mxalloc (-1, 0);

	return tt > st ? tt : st;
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
		Sys_DebugLog (va ("%s/qconsole.log", com_gamedir), "TTQUAKE quit\n");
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

static void check_machine (void)
{
	long vdo = 0, cpu = 0;

	if (Getcookie (C__VDO, &vdo) != C_FOUND || (vdo >> 16) != 2)
	{
		printf ("TTQUAKE needs an Atari TT: its 256-colour TT low resolution.\r\n");
		Cconin ();
		exit (1);
	}
	Getcookie (C__CPU, &cpu);
	if (cpu < 30)
	{
		printf ("TTQUAKE needs a 68030.\r\n");
		Cconin ();
		exit (1);
	}
}

static quakeparms_t parms;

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
		oldtime = newtime;
	}
}

int main (int argc, char **argv)
{
	long old_ssp;
	long size;
	byte *base, *stack;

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

	/* the hunk: what TT-RAM (or ST-RAM) is left, less what MiNTLib's own
	 * allocations need, or -mem MB */
	stack = TT_AllocAny (GAME_STACK);
	if (!stack)
	{
		printf ("Couldn't allocate the stack.\r\n");
		Cconin ();
		exit (1);
	}
	size = TT_FreeAny () - 96 * 1024;
	{
		int p = COM_CheckParm ("-mem");
		if (p && p < com_argc - 1)
			size = (long)(Q_atof (com_argv[p + 1]) * 1024 * 1024);
	}
	if (size < MINIMUM_MEMORY)
	{
		printf ("TTQUAKE needs at least %ldK of free memory in one block:"
				" there is %ldK.\r\n", (long)MINIMUM_MEMORY / 1024, size / 1024);
		Cconin ();
		exit (1);
	}
	base = TT_AllocAny (size);
	if (!base)
	{
		printf ("Couldn't allocate %ldK for the hunk.\r\n", size / 1024);
		Cconin ();
		exit (1);
	}

	parms.memsize = size - 16;
	parms.membase = base;
	parms.basedir = ".";
	parms.cachedir = NULL;
	parms.argc = com_argc;
	parms.argv = com_argv;

	old_ssp = Super (0L);
	in_super = 1;
	old_term = (void (*) (void))Setexc (0x102, (void *)term_handler);

	printf ("TTQUAKE: %ldK for the hunk at %08lx, program at %08lx\r\n",
			size / 1024, (long)base, (long)main);
	tt_call_on_stack (game_main, stack + GAME_STACK);

	TT_Restore ();
	Setexc (0x102, (void *)old_term);
	Super ((void *)old_ssp);
	in_super = 0;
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
