/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Based on id Software's in_dos.c (IN_MouseMove):
 * Copyright (C) 1996-1997 Id Software, Inc.
 * GPL-2.0-or-later.
 */

/*
 * TTQUAKE's input: the keyboard, mouse and a joystick in port 1, read from
 * the IKBD. TOS's ikbdsys vector is replaced with a packet parser (after
 * STDL's, src/event.c), the only way to see a key let go: it keeps the
 * keys in a ring and adds up the mouse's moves, and Sys_SendKeyEvents
 * hands them to Quake.
 */

#include <mint/osbind.h>
#undef K_ALT
#undef K_CTRL
#undef K_LSHIFT
#undef K_RSHIFT

#include "quakedef.h"
#include "tt.h"

#define ACIA_CTRL	(*(volatile unsigned char *)0xFFFFFC00L)
#define ACIA_DATA	(*(volatile unsigned char *)0xFFFFFC02L)

typedef struct
{
	long midivec, vkbderr, vmiderr, statvec;
	long mousevec, clockvec, joyvec, midisys, ikbdsys;
} kbdvecs_t;

/* the ring: a key's scancode (bit 7 set when let go), or a mouse button
 * or joystick change */
#define RING_SIZE	64
#define TAG_KEY		0x0000
#define TAG_BUTTONS	0x0100
#define TAG_JOY		0x0200

static volatile unsigned short ring[RING_SIZE];
static volatile unsigned char ring_head, ring_tail;
static volatile short mouse_dx, mouse_dy;
static volatile unsigned char pkt_pending, pkt_type, pkt_idx;
static volatile unsigned char pkt_buf[8];

static long old_ikbdsys;
static int installed;

static const unsigned char *keytab;
static unsigned char buttons_down;	/* IKBD's bits: 2 left, 1 right */
static unsigned char joy_down;

cvar_t m_filter = {"m_filter", "0"};

/* ttbench: a scripted walk to time, and whether it quits after */
static int bench_left, bench_frames, bench_quit;
static double bench_start;

static float mouse_x, mouse_y, old_mouse_x, old_mouse_y;

static void ring_push (unsigned short v)
{
	unsigned char next = (ring_head + 1) & (RING_SIZE - 1);

	if (next != ring_tail)
	{
		ring[ring_head] = v;
		ring_head = next;
	}
}

static unsigned char packet_len (unsigned char header)
{
	switch (header)
	{
	case 0xF6: return 7;
	case 0xF7: return 5;
	case 0xF8: case 0xF9: case 0xFA: case 0xFB: return 2;
	case 0xFC: return 6;
	case 0xFD: return 2;
	case 0xFE: case 0xFF: return 1;
	default: return 0;
	}
}

/* in the keyboard's interrupt, with the ACIA holding a byte */
void in_tt_ikbd_process (void)
{
	while (ACIA_CTRL & 0x01)
	{
		unsigned char b = ACIA_DATA;

		if (pkt_pending)
		{
			pkt_buf[pkt_idx++] = b;
			if (--pkt_pending == 0)
			{
				switch (pkt_type)
				{
				case 0xF8: case 0xF9: case 0xFA: case 0xFB:
					mouse_dx += (signed char)pkt_buf[0];
					mouse_dy += (signed char)pkt_buf[1];
					ring_push (TAG_BUTTONS | (pkt_type & 3));
					break;
				case 0xFD:
					ring_push (TAG_JOY | pkt_buf[1]);
					break;
				case 0xFF:
					ring_push (TAG_JOY | pkt_buf[0]);
					break;
				default:
					break;
				}
			}
		}
		else if (b >= 0xF6)
		{
			pkt_type = b;
			pkt_idx = 0;
			pkt_pending = packet_len (b);
		}
		else
			ring_push (TAG_KEY | b);
	}
}

void in_tt_ikbd_handler (void);
__asm__ (
	"	.text\n"
	"	.globl	in_tt_ikbd_handler\n"
	"in_tt_ikbd_handler:\n"
	"	movem.l	%d0-%d1/%a0-%a1,-(%sp)\n"
	"	jsr	in_tt_ikbd_process\n"
	"	movem.l	(%sp)+,%d0-%d1/%a0-%a1\n"
	"	rts\n");

static void ikbd_send (unsigned char b)
{
	while (!(ACIA_CTRL & 0x02))
		;
	ACIA_DATA = b;
}

/* pause the IKBD and let what is in flight drain, so the vector changes
 * between packets */
static void ikbd_quiesce (void)
{
	unsigned long settle;

	ikbd_send (0x13);
	settle = TT_HZ200 + 4;
	while ((long)(TT_HZ200 - settle) < 0)
		;
}

/*
===========
Scancodes

Atari scancodes to Quake's keys: printable keys from TOS's own table, so
that every keyboard types what its keys say
===========
*/
static int scan_to_key (int sc)
{
	int c;

	switch (sc)
	{
	case 0x01: return K_ESCAPE;
	case 0x0E: return K_BACKSPACE;
	case 0x0F: return K_TAB;
	case 0x1C: return K_ENTER;
	case 0x1D: return K_CTRL;
	case 0x2A: case 0x36: return K_SHIFT;
	case 0x38: return K_ALT;
	case 0x39: return K_SPACE;
	case 0x3B: case 0x3C: case 0x3D: case 0x3E: case 0x3F:
	case 0x40: case 0x41: case 0x42: case 0x43: case 0x44:
		return K_F1 + sc - 0x3B;
	case 0x62: return K_F11;		// Help
	case 0x61: return K_PAUSE;		// Undo
	case 0x47: return K_HOME;		// Clr Home
	case 0x48: return K_UPARROW;
	case 0x50: return K_DOWNARROW;
	case 0x4B: return K_LEFTARROW;
	case 0x4D: return K_RIGHTARROW;
	case 0x52: return K_INS;
	case 0x53: return K_DEL;
	case 0x63: return K_PGUP;		// keypad (
	case 0x64: return K_PGDN;		// keypad )
	case 0x65: return K_END;		// keypad /
	case 0x72: return K_ENTER;		// keypad Enter
	case 0x68: return K_UPARROW;	// keypad 8
	case 0x6A: return K_LEFTARROW;	// keypad 4
	case 0x6C: return K_RIGHTARROW;	// keypad 6
	case 0x6E: return K_DOWNARROW;	// keypad 2
	default:
		break;
	}
	if (sc < 0x80 && keytab)
	{
		c = keytab[sc];
		if (c >= 'A' && c <= 'Z')
			c += 'a' - 'A';
		if (c > ' ' && c < 127)
			return c;
	}
	return 0;
}

void IN_TT_SendKeyEvents (void)
{
	unsigned short v;
	int key, changed, i;

	while (ring_tail != ring_head)
	{
		v = ring[ring_tail];
		ring_tail = (ring_tail + 1) & (RING_SIZE - 1);
		switch (v & 0xFF00)
		{
		case TAG_KEY:
			key = scan_to_key (v & 0x7F);
			if (key)
				Key_Event (key, !(v & 0x80));
			break;
		case TAG_BUTTONS:
			changed = (v ^ buttons_down) & 3;
			if (changed & 2)
				Key_Event (K_MOUSE1, (v & 2) != 0);
			if (changed & 1)
				Key_Event (K_MOUSE2, (v & 1) != 0);
			buttons_down = v & 3;
			break;
		case TAG_JOY:
			// port 1's stick: the arrows, and its fire button Ctrl
			changed = (v ^ joy_down) & 0x8F;
			for (i = 0; i < 4; i++)
			{
				static const int dirkeys[4] = {K_UPARROW, K_DOWNARROW,
											   K_LEFTARROW, K_RIGHTARROW};
				if (changed & (1 << i))
					Key_Event (dirkeys[i], (v & (1 << i)) != 0);
			}
			if (changed & 0x80)
				Key_Event (K_CTRL, (v & 0x80) != 0);
			joy_down = v & 0x8F;
			break;
		}
	}
}

/*
===========
IN_Bench_f

ttbench FRAMES [quit]: once in a level and the console gone, plays FRAMES
frames walking forward for 20 frames and turning right 10 degrees a frame
for 9, round and round, and logs the frames a second as timedemo does. With
host_framerate set, every build plays the same game.
===========
*/
static void IN_Bench_f (void)
{
	if (Cmd_Argc () < 2)
	{
		Con_Printf ("ttbench <frames> [quit]\n");
		return;
	}
	bench_frames = Q_atoi (Cmd_Argv (1));
	bench_left = bench_frames;
	bench_quit = Cmd_Argc () > 2 && !Q_strcasecmp (Cmd_Argv (2), "quit");
	bench_start = 0;
}

/* the bench's first frame, a function of its own so that a profile can
 * start there (PROFSTART in tools/test_hatari.sh) */
static void __attribute__((noinline)) IN_BenchStart (void)
{
	bench_start = Sys_FloatTime ();
}

static void IN_Bench (usercmd_t *cmd)
{
	int		f;
	double	t;

	if (!bench_start)
	{
		extern float	scr_con_current;

		if (scr_con_current)
			return;		// the console still going up, as it isn't in play
		IN_BenchStart ();
	}
	f = (bench_frames - bench_left) % 29;
	if (f < 20)
		cmd->forwardmove += 200;
	else
		cl.viewangles[YAW] -= 10;
	if (--bench_left == 0)
	{
		t = Sys_FloatTime () - bench_start;
		Con_Printf ("ttbench: %i frames %5.1f seconds %5.2f fps\n",
					bench_frames, t, bench_frames / t);
		if (bench_quit)
		{
			key_dest = key_console;		// quit, not the menu that asks
			Cbuf_AddText ("quit\n");
		}
	}
}

/*
===========
IN_Init
===========
*/
void IN_Init (void)
{
	kbdvecs_t *kv;
	struct { unsigned char *unshift, *shift, *caps; } *kt;

	Cvar_RegisterVariable (&m_filter);
	Cmd_AddCommand ("ttbench", IN_Bench_f);
	if (COM_CheckParm ("-nokbd"))
		return;

	kt = (void *)Keytbl ((void *)-1L, (void *)-1L, (void *)-1L);
	keytab = kt->unshift;

	ikbd_quiesce ();
	kv = (kbdvecs_t *)Kbdvbase ();
	old_ikbdsys = kv->ikbdsys;
	kv->ikbdsys = (long)in_tt_ikbd_handler;
	pkt_pending = 0;
	ikbd_send (0x11);		// resume
	ikbd_send (0x08);		// relative mouse; port 1 stays a joystick
	installed = 1;
}

/* hardware only: it also runs from the terminate vector */
void IN_TT_Restore (void)
{
	kbdvecs_t *kv;

	if (!installed)
		return;
	installed = 0;
	ikbd_quiesce ();
	kv = (kbdvecs_t *)Kbdvbase ();
	kv->ikbdsys = old_ikbdsys;
	ikbd_send (0x11);
	ikbd_send (0x08);
}

void IN_Shutdown (void)
{
	IN_TT_Restore ();
}

void IN_Commands (void)
{
}

/*
===========
IN_Move
===========
*/
void IN_Move (usercmd_t *cmd)
{
	int mx, my;
	short sr;

	__asm__ volatile ("move.w %%sr,%0\n\tor.w #0x0700,%%sr" : "=d" (sr) : : "memory");
	mx = mouse_dx;
	my = mouse_dy;
	mouse_dx = 0;
	mouse_dy = 0;
	__asm__ volatile ("move.w %0,%%sr" : : "d" (sr) : "memory");

	if (bench_left)
		IN_Bench (cmd);

	if (m_filter.value)
	{
		mouse_x = (mx + old_mouse_x) * 0.5;
		mouse_y = (my + old_mouse_y) * 0.5;
	}
	else
	{
		mouse_x = mx;
		mouse_y = my;
	}
	old_mouse_x = mx;
	old_mouse_y = my;

	mouse_x *= sensitivity.value;
	mouse_y *= sensitivity.value;

	// add mouse X/Y movement to cmd
	if ((in_strafe.state & 1) || (lookstrafe.value && (in_mlook.state & 1)))
		cmd->sidemove += m_side.value * mouse_x;
	else
		cl.viewangles[YAW] -= m_yaw.value * mouse_x;

	if (in_mlook.state & 1)
		V_StopPitchDrift ();

	if ((in_mlook.state & 1) && !(in_strafe.state & 1))
	{
		cl.viewangles[PITCH] += m_pitch.value * mouse_y;
		if (cl.viewangles[PITCH] > 80)
			cl.viewangles[PITCH] = 80;
		if (cl.viewangles[PITCH] < -70)
			cl.viewangles[PITCH] = -70;
	}
	else
	{
		if ((in_strafe.state & 1) && noclip_anglehack)
			cmd->upmove -= m_forward.value * mouse_y;
		else
			cmd->forwardmove -= m_forward.value * mouse_y;
	}
}

void IN_ClearStates (void)
{
}
