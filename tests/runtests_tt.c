/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * RUNTESTS.TOS: TTQuake's tests on a TT, one after another, with no one
 * there. It runs in TESTS, a folder beside TTQUAKE.TOS, which make tttests
 * makes in dist/ with the list of tests to run (RUN.LST) and each test's
 * command line (NAME.TXT) and AUTOEXEC.CFG (NAME.CFG), as in tests/.
 *
 * Each test's console log (QCONSOLE.LOG), what TTQuake printed to TOS
 * (TTQUAKE.LOG, which it writes with -condebug) and its screenshots
 * (SHOT*.RAW) go to a folder of their own in TESTS\RUNnn, and RUN.TXT there
 * says what the machine was and how each test ended. TTQuake's own files
 * that the tests would change (ID1's .CFG and .SAV files and QCONSOLE.LOG,
 * and the SHOT*.RAWs and TTQUAKE.LOG beside TTQUAKE.TOS) wait in
 * TESTS\KEEP until the run ends or Esc stops it, and each test starts
 * without them, from Quake's defaults, as in Hatari. Started again after a
 * test hung, it carries on with the next.
 *
 * It stays in memory while TTQuake runs, in ST-RAM (make tttests links it
 * so), as TTQuake's hunk is in TT-RAM: there it took 57K that a TT's lean
 * hunk needed. It is small: MiNTLib's printf would have been 100 KB of it,
 * with its floating point, so it has a formatter of its own.
 */

#include <stdarg.h>
#include <string.h>
#include <time.h>
#include <mint/osbind.h>
#include <mint/ostruct.h>
#include <mint/basepage.h>

/* MiNTLib keeps this much stack, and gives the rest back to TOS */
long _stksize = 8 * 1024L;

/* MiNTLib's start-up reaches fstat, which turns a file's date into a time
 * with mktime, and the rest of its localtime.o brings sprintf, and with it
 * printf's floating point. The runner wants no times from files, and has
 * these instead, as sys_tt.c does. */
long timezone = 0;
char *tzname[2] = {"UTC", "UTC"};
void tzset (void) { }
time_t mktime (struct tm *tm) { return 0; }

#define LIST		"TESTS\\RUN.LST"
#define KEEP		"TESTS\\KEEP"
#define KEPT		KEEP "\\KEPT.TXT"
#define MAX_TESTS	40
#define MAX_FILES	100
#define MAX_PATH	128
#define TAIL_MAX	124		/* the longest command line in Pexec's tail */
#define WAIT_SECS	5		/* before each test, for Esc */
#define FA_DIR		0x10

typedef struct
{
	char	name[9];		/* as in RUN.LST: demo1 */
	char	extra[80];		/* arguments to add to NAME.TXT's */
} test_t;

static test_t	tests[MAX_TESTS];
static int		numtests;
static char		run[16];		/* TESTS\RUNnn */
static long		runlog = -1;	/* run's RUN.TXT */
static char		buf[4096];		/* a file's text, or a piece of it */
static char		names[MAX_FILES][14];

/* ---- text ---- */

/* printf's formats that the runner uses: %s, %.Ns, %.*s, %c, %d, %u, %x,
 * with l, and a width (%02d) */
static void vformat (char *out, int size, const char *f, va_list ap)
{
	char *o = out, *end = out + size - 1, num[12], *s;
	int width, prec, lng, len, neg;
	unsigned long u;
	char pad;

	while (*f && o < end)
	{
		if (*f != '%')
		{
			*o++ = *f++;
			continue;
		}
		f++;
		pad = *f == '0' ? '0' : ' ';
		for (width = 0; *f >= '0' && *f <= '9'; f++)
			width = width * 10 + *f - '0';
		prec = -1;
		if (*f == '.')
		{
			f++;
			if (*f == '*')
				prec = va_arg (ap, int), f++;
			else
				for (prec = 0; *f >= '0' && *f <= '9'; f++)
					prec = prec * 10 + *f - '0';
		}
		lng = *f == 'l';
		if (lng)
			f++;
		neg = 0;
		s = num + sizeof (num);
		switch (*f++)
		{
		case 's':
			s = va_arg (ap, char *);
			len = strlen (s);
			if (prec >= 0 && len > prec)
				len = prec;
			pad = ' ';
			break;
		case 'c':
			num[0] = va_arg (ap, int);
			s = num;
			len = 1;
			break;
		case 'd':
			u = lng ? va_arg (ap, long) : va_arg (ap, int);
			if ((long)u < 0)
				neg = 1, u = -u;
			goto decimal;
		case 'u':
			u = lng ? va_arg (ap, unsigned long) : va_arg (ap, unsigned int);
		decimal:
			do
				*--s = '0' + u % 10;
			while (u /= 10);
			if (neg)
				*--s = '-';
			len = num + sizeof (num) - s;
			break;
		case 'x':
			u = lng ? va_arg (ap, unsigned long) : va_arg (ap, unsigned int);
			do
				*--s = "0123456789abcdef"[u & 15];
			while (u >>= 4);
			len = num + sizeof (num) - s;
			break;
		default:
			s = "%";
			len = 1;
			break;
		}
		for ( ; width > len && o < end; width--)
			*o++ = pad;
		while (len-- && o < end)
			*o++ = *s++;
	}
	*o = 0;
}

static void format (char *out, int size, const char *f, ...)
	__attribute__ ((format (printf, 3, 4)));

static void format (char *out, int size, const char *f, ...)
{
	va_list ap;

	va_start (ap, f);
	vformat (out, size, f, ap);
	va_end (ap);
}

/* to the screen, and to RUN.TXT */
static void out (const char *f, ...) __attribute__ ((format (printf, 1, 2)));

static void out (const char *f, ...)
{
	static char text[512];
	va_list ap;

	va_start (ap, f);
	vformat (text, sizeof (text), f, ap);
	va_end (ap);
	Cconws (text);
	if (runlog >= 0)
		Fwrite (runlog, strlen (text), text);
}

/* the next line of text from *s, 0-terminated, and *s past it */
static char *next_line (char **s)
{
	char *line = *s, *e = line + strcspn (line, "\r\n");

	*s = *e ? e + 1 : e;
	*e = 0;
	return line;
}

/* ---- the machine, in supervisor mode ---- */

static long sys_tos;
static long sys_jar[128];

static long read_hz200 (void)
{
	return *(volatile long *)0x4BA;
}

static unsigned long hz200 (void)
{
	return Supexec (read_hz200);
}

static long read_sys (void)
{
	long *p = *(long **)0x5A0;
	int i = 0;

	sys_tos = *(unsigned short *)(*(long *)0x4F2 + 2);
	if (p)
		for ( ; p[0] && i < 126; p += 2, i += 2)
			sys_jar[i] = p[0], sys_jar[i + 1] = p[1];
	sys_jar[i] = 0;
	return 0;
}

/* ---- files ---- */

static int exists (const char *path)
{
	return Fattrib (path, 0, 0) >= 0;
}

static void join (char *out, const char *dir, const char *name)
{
	format (out, MAX_PATH, *dir ? "%s\\%s" : "%.0s%s", dir, name);
}

/* the names that match pattern, files or (with FA_DIR) folders, into
 * names; how many */
static int find (const char *pattern, int attr)
{
	_DTA dta, *old = Fgetdta ();
	int n = 0;

	Fsetdta (&dta);
	if (Fsfirst (pattern, attr) == 0)
		do
			if (dta.dta_name[0] != '.' &&
					(dta.dta_attribute & FA_DIR) == (attr & FA_DIR))
				strcpy (names[n++], dta.dta_name);
		while (n < MAX_FILES && Fsnext () == 0);
	Fsetdta (old);
	return n;
}

/* dir\name to todir\name, over what is there */
static void move (const char *dir, const char *name, const char *todir)
{
	char from[MAX_PATH], to[MAX_PATH];

	join (from, dir, name);
	join (to, todir, name);
	Fdelete (to);
	Frename (0, from, to);
}

/* every file that matches dir\pattern to todir, or deleted if NULL */
static void move_all (const char *dir, const char *pattern, const char *todir)
{
	char p[MAX_PATH];
	int i, n;

	join (p, dir, pattern);
	n = find (p, 0);
	for (i = 0; i < n; i++)
		if (todir)
			move (dir, names[i], todir);
		else
		{
			join (p, dir, names[i]);
			Fdelete (p);
		}
}

static void copy (const char *from, const char *to)
{
	long in, o, n;

	in = Fopen (from, 0);
	if (in < 0)
		return;
	o = Fcreate (to, 0);
	if (o >= 0)
	{
		while ((n = Fread (in, sizeof (buf), buf)) > 0)
			Fwrite (o, n, buf);
		Fclose (o);
	}
	Fclose (in);
}

/* a small file into buf, whole, 0-terminated; false if it isn't there */
static int slurp (const char *path)
{
	long fh = Fopen (path, 0), n;

	if (fh < 0)
		return 0;
	n = Fread (fh, sizeof (buf) - 1, buf);
	Fclose (fh);
	buf[n > 0 ? n : 0] = 0;
	return 1;
}

static void write_text (const char *path, const char *text)
{
	long fh = Fcreate (path, 0);

	if (fh >= 0)
	{
		Fwrite (fh, strlen (text), text);
		Fclose (fh);
	}
}

/* ---- TTQuake's files, kept while the tests run ---- */

static const char *const kept[][2] =
{
	{ "ID1", "*.CFG" }, { "ID1", "*.SAV" }, { "ID1", "QCONSOLE.LOG" },
	{ "", "SHOT*.RAW" }, { "", "TTQUAKE.LOG" }
};
#define NUM_KEPT	(sizeof (kept) / sizeof (kept[0]))

/* to KEEP; KEPT says they are there, so that after a hang what is in ID1
 * is the tests', and is deleted */
static void keep (void)
{
	int i, already = exists (KEPT);

	Dcreate (KEEP);
	for (i = 0; i < NUM_KEPT; i++)
		move_all (kept[i][0], kept[i][1], already ? NULL : KEEP);
	if (!already)
		write_text (KEPT, "TTQuake's files, kept while RUNTESTS.TOS runs the"
				" tests: it puts them back when they end.\r\n");
}

/* the tests' files deleted and TTQuake's put back. KEPT goes first: if
 * this is cut short, what is in ID1 is then kept again, not deleted. */
static void give_back (void)
{
	int i;

	for (i = 0; i < NUM_KEPT; i++)
		move_all (kept[i][0], kept[i][1], NULL);
	Fdelete (KEPT);
	for (i = 0; i < NUM_KEPT; i++)
		move_all (KEEP, kept[i][1], kept[i][0]);
	Ddelete (KEEP);
}

/* ---- the tests ---- */

static void read_list (void)
{
	char *s = buf, *line, *e;
	test_t *t;

	if (!slurp (LIST))
		return;
	while (*s && numtests < MAX_TESTS)
	{
		line = next_line (&s);
		line += strspn (line, " \t");
		if (!*line || *line == '#')
			continue;
		t = &tests[numtests++];
		e = line + strcspn (line, " \t");
		format (t->name, sizeof (t->name), "%.*s", (int)(e - line), line);
		e += strspn (e, " \t");
		format (t->extra, sizeof (t->extra), "%s", e);
	}
}

/* run\nnNAME, for test i: two digits and six letters of the name, in
 * capitals, as TOS would have them */
static void test_dir (char *out, int i)
{
	format (out, MAX_PATH, "%s\\%02d%.6s", run, i + 1, tests[i].name);
	for ( ; *out; out++)
		if (*out >= 'a' && *out <= 'z')
			*out -= 'a' - 'A';
}

static int test_done (int i)
{
	char dir[MAX_PATH], p[MAX_PATH];

	test_dir (dir, i);
	join (p, dir, "RESULT.TXT");
	return exists (p);
}

#define ENDED	"The tests have ended"

/* whether run's RUN.TXT ends with ENDED: a run that ended isn't carried
 * on, though the list has tests it hasn't */
static int run_ended (void)
{
	char p[MAX_PATH];
	long fh, n;

	join (p, run, "RUN.TXT");
	if ((fh = Fopen (p, 0)) < 0)
		return 0;
	n = Fseek (0, fh, 2);			/* from the end: its size */
	Fseek (n > 128 ? n - 128 : 0, fh, 0);
	n = Fread (fh, 128, buf);
	Fclose (fh);
	buf[n > 0 ? n : 0] = 0;
	return strstr (buf, ENDED) != NULL;
}

/* the run to carry on, the last if it was cut short with tests left, or a
 * new one; true if carried on */
static int find_run (void)
{
	int i, n, num, last = 0;
	const char *s;

	n = find ("TESTS\\RUN*.*", FA_DIR);
	for (i = 0; i < n; i++)
	{
		for (num = 0, s = names[i] + 3; *s >= '0' && *s <= '9'; s++)
			num = num * 10 + *s - '0';
		if (num > last)
			last = num;
	}
	if (last)
	{
		format (run, sizeof (run), "TESTS\\RUN%02d", last);
		if (!run_ended ())
			for (i = 0; i < numtests; i++)
				if (!test_done (i))
					return 1;
	}
	format (run, sizeof (run), "TESTS\\RUN%02d", last + 1);
	Dcreate (run);
	return 0;
}

/* Where TTQuake's code lands moves its time (AGENTS.md), by where it falls
 * in the 68030's 16-byte cache lines. TOS loads a program at the start of
 * the largest free block, so the runner keeps the first few bytes of that
 * block (a spacer) while TOS loads TTQuake, to put its basepage BP_LINE
 * bytes into a line, wherever the memory below leaves it. From Hatari's
 * desktop, as tools/test_hatari.sh runs it and as TT_PAD was tuned, it is
 * 14 bytes in, but on Neil's TT a resident program (its XBRA id is PALN)
 * starts every program on a 4-byte boundary, so the runner aims
 * at a multiple of 4. Of those, 12 was the fastest in Hatari with TTQuake
 * drawing the view: demo1 took 1.7% longer than at 14, and up to 1.1%
 * longer again at the others. With the cartridge drawing it, they took
 * the same time. */
#define BP_LINE		12
static long spacer_size;	/* the bytes last needed */
static long loaded_at;		/* where TTQuake was last loaded */

/* spacer_size bytes at the start of the largest free block of the RAM
 * that TTQuake was last loaded in: the block, or NULL if none */
static void *spacer (void)
{
	int mode = loaded_at >= 0x1000000L;		/* TT-RAM */
	long size = Mxalloc (-1, mode), p;

	if (!spacer_size || size <= spacer_size)
		return NULL;
	p = Mxalloc (size, mode);
	if (p <= 0)
		return NULL;
	Mshrink ((void *)p, spacer_size);
	return (void *)p;
}

/* TTQuake run, its basepage BP_LINE bytes into a cache line if three
 * tries can put it there: what it returned, or Pexec's error */
static long run_ttquake (const char *tail)
{
	BASEPAGE *bp = NULL;
	void *sp;
	int tries, off;

	for (tries = 0; tries < 3; tries++)
	{
		sp = spacer ();
		bp = (BASEPAGE *)Pexec (PE_LOAD, "TTQUAKE.TOS", tail, NULL);
		if (sp)
			Mfree (sp);
		if ((long)bp < 0)
			return (long)bp;
		loaded_at = (long)bp;
		off = ((long)bp - BP_LINE) & 15;
		if (!off)
			break;
		if (tries == 2)
		{
			out ("   TTQuake's basepage is %d bytes into a cache line,"
					" not %d\r\n", (int)((long)bp & 15), BP_LINE);
			break;
		}
		Mfree (bp->p_env);
		Mfree (bp);
		spacer_size = (spacer_size + 16 - off) & 15;
	}
	return Pexec (PE_GO_FREE, NULL, (char *)bp, NULL);
}

/* the test's command line, in Pexec's tail: its NAME.TXT's lines that
 * don't start with #, joined by spaces as tools/test_hatari.sh joins them,
 * and its extra arguments; false if there is none or it is too long */
static int command_line (int i, char *tail)
{
	char p[MAX_PATH], *s = buf, *line, *d = tail + 1;
	int len;

	format (p, sizeof (p), "TESTS\\%s.TXT", tests[i].name);
	if (!slurp (p))
		return 0;
	*d = 0;
	while (*s)
	{
		line = next_line (&s);
		if (*line && *line != '#' && strlen (d) + strlen (line) < TAIL_MAX)
			strcat (strcat (d, line), " ");
	}
	if (strlen (d) + strlen (tests[i].extra) > TAIL_MAX)
		return 0;
	strcat (d, tests[i].extra);
	len = strlen (d);
	while (len && d[len - 1] == ' ')
		d[--len] = 0;
	tail[0] = len;
	return len > 0;
}

/* a line of a log worth having in RUN.TXT */
static int worth_saying (const char *s)
{
	return strstr (s, " fps") || strstr (s, "Sys_Error") ||
			strstr (s, "most held") || !strncmp (s, "TTQuake", 7) ||
			!strncmp (s, "Couldn't", 8) ||
			(!strncmp (s, "SidecarT: ", 10) && !strstr (s, "maps/"));
}

/* the lines of a log worth having, or all of them, to the screen and
 * RUN.TXT; false if there is no log */
static int say_from (const char *path, int all)
{
	char line[200];
	long fh = Fopen (path, 0), n, i;
	int len = 0;

	if (fh < 0)
		return 0;
	while ((n = Fread (fh, sizeof (buf), buf)) > 0)
		for (i = 0; i < n; i++)
			if (buf[i] == '\r' || buf[i] == '\n')
			{
				line[len] = 0;
				if (len && (all || worth_saying (line)))
					out ("   %s\r\n", line);
				len = 0;
			}
			else if (len < sizeof (line) - 1)
				line[len++] = buf[i];
	Fclose (fh);
	return 1;
}

/* what test i left, into its folder, and how it ended, in RESULT.TXT */
static void finish (int i, const char *how)
{
	char dir[MAX_PATH], p[MAX_PATH];

	test_dir (dir, i);
	move_all ("ID1", "QCONSOLE.LOG", dir);
	move_all ("", "SHOT*.RAW", dir);
	move_all ("", "TTQUAKE.LOG", dir);
	join (p, dir, "RESULT.TXT");
	write_text (p, how);
	out ("%02d %s%s%s: %s\r\n", i + 1, tests[i].name,
			*tests[i].extra ? " " : "", tests[i].extra, how);
	join (p, dir, "TTQUAKE.LOG");
	if (!say_from (p, 1))
		out ("   TTQuake left no TTQUAKE.LOG, which -condebug writes\r\n");
	join (p, dir, "QCONSOLE.LOG");
	say_from (p, 0);
}

static void run_test (int i)
{
	char dir[MAX_PATH], p[MAX_PATH], tail[TAIL_MAX + 2], how[80];
	long rc;
	unsigned long start;

	test_dir (dir, i);
	Dcreate (dir);
	if (!command_line (i, tail))
	{
		finish (i, "not run: no command line in its .TXT, or one too long");
		return;
	}
	move_all ("ID1", "*.CFG", NULL);	/* the test before's */
	move_all ("ID1", "*.SAV", NULL);
	format (p, sizeof (p), "TESTS\\%s.CFG", tests[i].name);
	if (exists (p))
		copy (p, "ID1\\AUTOEXEC.CFG");

	out ("\r\n%02d %s: TTQUAKE.TOS %s\r\n   free: ST-RAM %ldK, TT-RAM %ldK\r\n",
			i + 1, tests[i].name, tail + 1, Mxalloc (-1, 0) / 1024,
			Mxalloc (-1, 1) / 1024);

	start = hz200 ();
	rc = run_ttquake (tail);
	Cconws ("\033E");
	format (how, sizeof (how), "ended %ld in %lu s", rc,
			(hz200 () - start) / 200);
	finish (i, how);
}

/* WAIT_SECS for Esc; false if it was pressed */
static int wait_esc (int i)
{
	unsigned long start = hz200 ();

	while (Bconstat (2))
		Bconin (2);		/* what was typed in the test before */
	Cconws ("\r\nNext: ");
	Cconws (tests[i].name);
	Cconws (" in a few seconds; Esc stops the run.\r\n");
	while (hz200 () - start < WAIT_SECS * 200)
		if (Bconstat (2) && (Bconin (2) & 0xFF) == 27)
			return 0;
	return 1;
}

static void header (int carried)
{
	unsigned int d = Tgetdate () & 0xffff, t = Tgettime () & 0xffff;
	int i, j;
	char c;

	Supexec (read_sys);
	out ("%s%s %s, %u-%02u-%02u %02u:%02u\r\n", carried ? "\r\n" : "",
			carried ? "Carried on with" :
			"TTQuake's tests:", run + 6, (d >> 9) + 1980, (d >> 5) & 15,
			d & 31, t >> 11, (t >> 5) & 63);
	out ("TOS %lx.%02lx; RUNTESTS.TOS's program and stack %ldK, in %s\r\n",
			sys_tos >> 8, sys_tos & 255, (256 + _base->p_tlen +
			_base->p_dlen + _base->p_blen + _stksize) / 1024,
			(long)_base < 0x1000000 ? "ST-RAM" : "TT-RAM");
	out ("Cookies:");
	for (i = 0; sys_jar[i]; i += 2)
	{
		out (" ");
		for (j = 24; j >= 0; j -= 8)
		{
			c = sys_jar[i] >> j;
			out ("%c", c > ' ' && c < 127 ? c : '?');
		}
		out ("=%08lx", sys_jar[i + 1]);
	}
	out ("\r\n");
}

int main (void)
{
	char p[MAX_PATH];
	int i, carried;

	Cconws ("\033E\033eRUNTESTS.TOS: TTQuake's tests\r\n\r\n");
	Dsetpath ("..");
	if (!exists ("TTQUAKE.TOS") || !exists (LIST))
	{
		Cconws ("RUNTESTS.TOS runs in TESTS, a folder beside TTQUAKE.TOS,\r\n"
				"with RUN.LST and the tests in it.\r\n\r\nPress a key.\r\n");
		Cconin ();
		return 1;
	}
	read_list ();
	carried = find_run ();
	join (p, run, "RUN.TXT");
	if (carried && (runlog = Fopen (p, 1)) >= 0)
		Fseek (0, runlog, 2);
	else
		runlog = Fcreate (p, 0);
	header (carried);

	/* a test that was running when the TT stopped */
	for (i = 0; i < numtests; i++)
	{
		test_dir (p, i);
		if (exists (p) && !test_done (i))
			finish (i, "didn't end: it hung, or the TT was reset");
	}

	keep ();
	for (i = 0; i < numtests; i++)
		if (!test_done (i))
		{
			if (!wait_esc (i))
				break;
			run_test (i);
		}
	give_back ();

	if (i < numtests)
		out ("\r\nStopped. RUNTESTS.TOS carries on from %s when run again.\r\n",
				tests[i].name);
	else
		out ("\r\n" ENDED ": their results are in %s.\r\n", run);
	Fclose (runlog);
	runlog = -1;
	Cconws ("Press a key.\r\n");
	Cconin ();
	return 0;
}
