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
#include <time.h>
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
 * GAME_STACK bytes, or LEAN_STACK lean (tt.h), in TT-RAM on 16 bytes (TOS
 * loads a program 2 bytes off a long as often as not, and every long on a
 * stack 2 bytes off takes two bus cycles). The stack is filled with
 * STACK_FILL so that ttmem can say how deep it has been. */
long _stksize = 16 * 1024;
#define STACK_FILL	0x5A
#define STACK_FILL4	0x5A5A5A5AL
#define STACK_GUARD	1024		// the bottom bytes checked each frame

static byte *game_stack;
long tt_stack_size = GAME_STACK;

long TT_StackUsed (void)
{
	byte *p = game_stack;

	while (p < game_stack + tt_stack_size && *p == STACK_FILL)
		p++;
	return game_stack + tt_stack_size - p;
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
/* 0 until the video mode is set, before Host_Init, or after it with -text:
 * until then Sys_Printf writes to TOS's console, which afterwards would
 * draw into the picture */
int sys_video_up;
static char sys_error_text[1024];

/*
===============================================================================

MEMORY

===============================================================================
*/

/* size bytes on a 16-byte boundary, by Mxalloc's mode: 0 ST-RAM, 1 TT-RAM,
 * 3 TT-RAM preferred, ST-RAM if there is none */
static void *alloc_mode (long size, int mode)
{
	unsigned long	p = (unsigned long)Mxalloc (size + 16, mode);

	return p ? (void *)((p + 15) & ~15UL) : NULL;
}

void *TT_AllocAny (long size)
{
	return alloc_mode (size, 3);
}

void *TT_AllocST (long size)
{
	return alloc_mode (size, 0);
}

/* what the screens and the sound's ring take of ST-RAM, at most: two TT
 * low pages (vid_tt.c) and 16 KB (snd_tt.c), with some to spare */
#define ST_NEEDS	(384 * 1024L)

/* and what MiNTLib's own allocations take of TT-RAM, if there is any, once
 * the hunk is made: none in save or a demo (a trace of GEMDOS), as its 8 KB
 * pool, taken before, holds its files and buffers. Room for its next 16 KB,
 * and more; short of it, its Malloc takes ST-RAM, which ST_NEEDS leaves
 * some of. It was 96 KB, when it set up the time zone (below). */
#define LIB_NEEDS	(24 * 1024L)

/* MiNTLib's time zone (localtime.o), left out: TTQuake has no use for the
 * local time, and MiNTLib set it up the first time it turned a file's date
 * into a time, in an fstat, as when TTQuake first created a file (the log,
 * config.cfg, a save): 72 KB of TT-RAM, the most MiNTLib took. These are
 * all that the rest of MiNTLib asks of it (unixtime.o, gettimeofday.o,
 * strftime.o), and take every time as UTC. */
long timezone = 0;
char *tzname[2] = {"UTC", "UTC"};

void tzset (void)
{
}

/* the days from 1 January 1970 to year y, month m (1 to 12), day d */
static long days_from_civil (long y, int m, int d)
{
	long era, yoe, doy;

	y -= m <= 2;
	era = (y >= 0 ? y : y - 399) / 400;
	yoe = y - era * 400;
	doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
	return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

time_t mktime (struct tm *tm)
{
	long y = tm->tm_year + 1900L, days;
	int m = tm->tm_mon % 12;

	y += tm->tm_mon / 12;
	if (m < 0)
		m += 12, y--;
	days = days_from_civil (y, m + 1, 1) + tm->tm_mday - 1;
	tm->tm_wday = (int)((days % 7 + 11) % 7);	// 1970-01-01 a Thursday
	tm->tm_yday = (int)(days - days_from_civil (y, 1, 1));
	tm->tm_isdst = 0;
	return (time_t)(days * 86400 + tm->tm_hour * 3600L + tm->tm_min * 60L +
			tm->tm_sec);
}

/* The memory: the hunk in the larger of TT-RAM and the ST-RAM the screens
 * and the sound leave, and the cache in the other too (Cache_Arena): on a
 * TT, the hunk in TT-RAM and the cache in ST-RAM as well. A Falcon has
 * ST-RAM only. */
static long hunk_size, arena_size;
static int hunk_mode, arena_mode;

static void plan_memory (long stack)
{
	long tt = Mxalloc (-1, 1);
	long st = Mxalloc (-1, 0) - ST_NEEDS;

	/* the game's stack (TT_AllocAny, in main): in TT-RAM if it fits */
	if (tt >= stack + 16)
		tt -= stack + 16;
	else
		st -= stack + 16;
	tt -= LIB_NEEDS;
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

/*
===============================================================================

FILE IO

===============================================================================
*/

/*
 * The files go through GEMDOS itself, not MiNTLib's stdio. An fread of
 * the pak, unbuffered, was 18 GEMDOS calls: a byte and the rest, and four
 * times MiNTLib's test for a terminal (an Fcntl and three Fseeks). An
 * alias model is read in pieces of about 128 bytes (Mod_ReadNext): 598 of
 * them for the zombie. A read smaller than the buffer goes through it, so
 * the pieces come from a few reads; a larger one goes straight to where
 * it is kept.
 */
#define MAX_HANDLES	16
#define READ_BUF	4096

typedef struct
{
	int		used;
	short	fd;		// GEMDOS's handle
	long	pos;	// where the next read or write is
	long	at;		// where GEMDOS has the file
} sysfile_t;

static sysfile_t sys_files[MAX_HANDLES];
static byte read_buf[READ_BUF];	// read_len bytes of read_h's file, from read_pos
static int read_h = -1;
static long read_pos, read_len;

static int findhandle (void)
{
	int i;

	for (i = 1; i < MAX_HANDLES; i++)
		if (!sys_files[i].used)
			return i;
	Sys_Error ("out of handles");
	return -1;
}

/* Quake's path for GEMDOS, its slashes backslashes */
static char *tos_path (char *path, char *out)
{
	int i;

	for (i = 0; path[i] && i < MAX_OSPATH - 1; i++)
		out[i] = path[i] == '/' ? '\\' : path[i];
	out[i] = 0;
	return out;
}

/* GEMDOS's place in the file moved to where the next read or write is */
static qboolean sys_place (sysfile_t *f)
{
	if (f->at != f->pos)
		f->at = Fseek (f->pos, f->fd, SEEK_SET);
	return f->at == f->pos;
}

/* count bytes at f->pos into dest; the number read */
static long sys_read (sysfile_t *f, void *dest, long count)
{
	long n;

	if (!sys_place (f))
		return 0;
	n = Fread (f->fd, count, dest);
	if (n < 0)
	{
		f->at = -1;		// not known
		return 0;
	}
	f->at += n;
	return n;
}

int Sys_FileOpenRead (char *path, int *hndl)
{
	char name[MAX_OSPATH];
	sysfile_t *f;
	long fd;
	int i;

	i = findhandle ();
	fd = Fopen (tos_path (path, name), 0);
	if (fd < 0)
	{
		*hndl = -1;
		return -1;
	}
	f = &sys_files[i];
	f->used = 1;
	f->fd = fd;
	f->pos = 0;
	f->at = Fseek (0, fd, SEEK_END);
	*hndl = i;
	return f->at;
}

int Sys_FileOpenWrite (char *path)
{
	char name[MAX_OSPATH];
	sysfile_t *f;
	long fd;
	int i;

	i = findhandle ();
	fd = Fcreate (tos_path (path, name), 0);
	if (fd < 0)
		Sys_Error ("Error opening %s: GEMDOS error %ld", path, fd);
	f = &sys_files[i];
	f->used = 1;
	f->fd = fd;
	f->pos = f->at = 0;
	return i;
}

void Sys_FileClose (int handle)
{
	Fclose (sys_files[handle].fd);
	sys_files[handle].used = 0;
	if (read_h == handle)
		read_h = -1;
}

void Sys_FileSeek (int handle, int position)
{
	sys_files[handle].pos = position;
}

int Sys_FileRead (int handle, void *dest, int count)
{
	sysfile_t *f = &sys_files[handle];
	byte *d = dest;
	long n, done = 0;

	// what the buffer has
	if (handle == read_h && f->pos >= read_pos && f->pos < read_pos + read_len)
	{
		n = read_pos + read_len - f->pos;
		if (n > count)
			n = count;
		memcpy (d, read_buf + (f->pos - read_pos), n);
		f->pos += n;
		d += n;
		count -= n;
		done = n;
	}
	if (count >= READ_BUF)
	{
		n = sys_read (f, d, count);
		f->pos += n;
		done += n;
	}
	else if (count > 0)
	{
		read_h = handle;
		read_pos = f->pos;
		read_len = sys_read (f, read_buf, READ_BUF);
		n = read_len < count ? read_len : count;
		memcpy (d, read_buf, n);
		f->pos += n;
		done += n;
	}
	return done;
}

int Sys_FileWrite (int handle, void *data, int count)
{
	sysfile_t *f = &sys_files[handle];
	long n;

	if (read_h == handle)
		read_h = -1;
	if (!sys_place (f))
		return 0;
	n = Fwrite (f->fd, count, data);
	if (n < 0)
	{
		f->at = -1;
		return 0;
	}
	f->pos = f->at += n;
	return n;
}

int Sys_FileTime (char *path)
{
	char name[MAX_OSPATH];
	long fd;

	fd = Fopen (tos_path (path, name), 0);
	if (fd < 0)
		return -1;
	Fclose (fd);
	return 1;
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

/* What TTQuake prints to TOS, before the game starts and after it ends:
 * with -condebug, to TTQUAKE.LOG beside TTQUAKE.TOS as well, for
 * tests/runtests_tt.c. It redirected TTQuake's output to a file of its own
 * at first (Fforce), and on Neil's TT that file came back empty. */
#define SAY_LOG	"TTQUAKE.LOG"
static int say_log;

static void say (int show, const char *fmt, va_list argptr)
{
	static char text[512];		// the cartridge's text is up to 256
	long fh;

	vsnprintf (text, sizeof (text), fmt, argptr);
	if (show)
	{
		fputs (text, stdout);
		fflush (stdout);
	}
	if (!say_log)
		return;
	fh = Fopen (SAY_LOG, 1);
	if (fh < 0)
		fh = Fcreate (SAY_LOG, 0);
	if (fh >= 0)
	{
		Fseek (0, fh, SEEK_END);
		Fwrite (fh, strlen (text), text);
		Fclose (fh);
	}
}

/* what the player must read */
void TT_Say (const char *fmt, ...)
{
	va_list argptr;

	va_start (argptr, fmt);
	say (1, fmt, argptr);
	va_end (argptr);
}

/* and what only a test needs: on the screen with -text, where the nr_ logo
 * is about to be without */
static void say_test (const char *fmt, ...)
{
	va_list argptr;

	va_start (argptr, fmt);
	say (COM_CheckParm ("-text"), fmt, argptr);
	va_end (argptr);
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
#define VDO_FALCON	3

/* For a message to be read before the program ends: a key, unless
 * -condebug, as tests/runtests_tt.c runs the tests with no one there (the
 * message goes to TTQUAKE.LOG) */
static void wait_key (void)
{
	if (!COM_CheckParm ("-condebug"))
		Cconin ();
}

/* A TT or a Falcon, with a 68030 and an FPU: _checkcpu (start_tt.S) saw
 * to that before main, and stopped any other machine with a message */
static void check_machine (void)
{
	long vdo = 0;

	Getcookie (C__VDO, &vdo);
	tt_falcon = (vdo >> 16) == VDO_FALCON;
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
			Sys_Error ("The game's stack is too small: %s, tt.h",
					tt_lean ? "LEAN_STACK" : "GAME_STACK");
}

/* on the game's stack: until Sys_Quit or Sys_Error */
static void game_main (void)
{
	double time, oldtime, newtime;

	if (setjmp (quit_jmp))
		return;
	VID_TT_LogoStart ();
	Host_Init (&parms);
	VID_TT_LogoEnd ();	// up 3 seconds at least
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

/* lean mode (tt.h): the hunk held at most 2.24 MB in a level of
 * tests/mem.txt, as E1M4 loaded a model (ttmem), and LEAN_HUNK leaves
 * 136 KB over that, as 2.5 MB left 159 KB over the 2.35 MB it held when
 * each model was read whole. The cache wants about 1 MB besides, in the
 * hunk or the other RAM. */
#define LEAN_HUNK	(2432 * 1024L)
#define LEAN_TOTAL	(3456 * 1024L)

/* the K, rounded up, that a need for at least need of have is short */
static long short_k (long need, long have)
{
	return need > have ? (need - have + 1023) >> 10 : 0;
}

/* What lean (tt.h) is short of, into text, and 0 if nothing: the hunk's
 * RAM for LEAN_HUNK, and for LEAN_TOTAL either RAM, as the cache takes
 * what the other has too. hunk and both are the hunk, and the hunk and
 * the arena, with lean's stack. */
static int lean_short (char *text, long hunk, long both)
{
	const char *ram = hunk_mode ? "TT-RAM" : "ST-RAM";
	long need = short_k (LEAN_HUNK, hunk);
	long more = short_k (LEAN_TOTAL, both) - need;	/* beyond need */

	if (more > 0 && !hunk_mode && !arena_size)
		need += more, more = 0;		/* ST-RAM is all there is */
	if (more <= 0)
		sprintf (text, "%ldK more %s", need, ram);
	else if (!need)
		sprintf (text, "%ldK more TT-RAM or ST-RAM", more);
	else
		sprintf (text, "%ldK more %s and %ldK more TT-RAM or ST-RAM", need,
				ram, more);
	return need || more > 0;
}

/* Too little memory for TTQuake: how much more, of which RAM, and what
 * the Quake Accelerator would need instead. lean_hunk and lean_both are
 * the hunk, and the hunk and the arena, with lean's stack. */
static void too_little (long hunk, long lean_hunk, long lean_both, int accel)
{
	char lean[80];

	if (accel)
	{
		lean_short (lean, lean_hunk, lean_both);
		TT_Say ("TTQuake needs %s to run with the Quake Accelerator.\r\n",
				lean);
	}
	else if (!lean_short (lean, lean_hunk, lean_both))
		TT_Say ("TTQuake needs %ldK more %s, or the Quake Accelerator.\r\n",
				short_k (MINIMUM_MEMORY, hunk), hunk_mode ? "TT-RAM" :
				"ST-RAM");
	else
		TT_Say ("TTQuake needs %ldK more %s, or %s and the Quake"
				" Accelerator.\r\n", short_k (MINIMUM_MEMORY, hunk),
				hunk_mode ? "TT-RAM" : "ST-RAM", lean);
	TT_Say ("See neilrackett.com/atarist for more information.\r\n");
	wait_key ();
	exit (1);
}

/* the hunk's size with a stack of stack bytes: what plan_memory leaves,
 * or -mem MB */
static long hunk_for (long stack)
{
	int p = COM_CheckParm ("-mem");

	plan_memory (stack);
	if (p && p < com_argc - 1)
		return (long)(Q_atof (com_argv[p + 1]) * 1024 * 1024);
	return hunk_size;
}

int main (int argc, char **argv)
{
	long old_ssp;
	long size;
	byte *base, *arena;
	int accel;

	/* stdout in binary mode, as TTQuake writes its own CR LF: to MiNTLib
	 * the console is a text stream, and each write to one did an fstat,
	 * which set up MiNTLib's time zone (above) the first time. When a pak
	 * copied to the Quake Accelerator's card printed before the hunk was
	 * planned, that took 88 KB from the hunk. */
	__set_binmode (stdout, 1);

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
	say_log = COM_CheckParm ("-condebug");
	if (say_log)
		Fdelete (SAY_LOG);
	check_machine ();

	/* the Quake Accelerator, if there is one, before the game takes the
	 * screen: the first time, it gets a copy of the paks */
	accel = SC_Start ();

	/* the hunk: what TT-RAM (or ST-RAM) is left, less the game's stack and
	 * what MiNTLib's own allocations need, or -mem MB */
	size = hunk_for (GAME_STACK);

	/* too little for the TT to draw, or -lean: lean, if the Quake
	 * Accelerator is there, with its smaller stack and so a larger hunk */
	if (size < MINIMUM_MEMORY || COM_CheckParm ("-lean"))
	{
		long lean = hunk_for (LEAN_STACK);

		if (accel && lean >= LEAN_HUNK && lean + arena_size >= LEAN_TOTAL)
			tt_lean = 1, tt_stack_size = LEAN_STACK, size = lean;
		else if (size < MINIMUM_MEMORY)
			too_little (size, lean, lean + arena_size, accel);
		else
			hunk_for (GAME_STACK);	/* -lean, without the accelerator */
	}

	game_stack = TT_AllocAny (tt_stack_size);
	if (!game_stack)
	{
		TT_Say ("Couldn't allocate the stack.\r\n");
		wait_key ();
		exit (1);
	}
	memset (game_stack, STACK_FILL, tt_stack_size);
	base = alloc_mode (size, hunk_mode);
	if (!base)
	{
		TT_Say ("Couldn't allocate %ldK for the hunk.\r\n", size / 1024);
		wait_key ();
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

	say_test ("TTQuake: %ldK for the hunk at %08lx, %ldK for the cache at"
			" %08lx, program at %08lx%s\r\n", size / 1024, (long)base,
			arena ? arena_size / 1024 : 0, (long)arena, (long)main,
			tt_lean ? ", lean" : "");
	tt_call_on_stack (game_main, game_stack + tt_stack_size);

	TT_Restore ();
	Setexc (0x102, (void *)old_term);
	Super ((void *)old_ssp);
	if (quit_code)
	{
		TT_Say ("\r\nSys_Error: %s\r\n", sys_error_text);
		if (!COM_CheckParm ("-condebug"))
		{
			TT_Say ("Press a key.\r\n");
			Cconin ();
		}
	}
	return quit_code;
}
