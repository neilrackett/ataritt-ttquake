/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Gamepads, through Xpad (lib/xpad: github.com/neilrackett/atarist-xpad),
 * a block of pad state that a provider publishes through the cookie jar:
 * a Bluetooth pad through a SidecarTridge (MD/Sidepad) or the serial port
 * (COMpad), and so on. TTQuake reads the IKBD itself (in_tt.c), so a
 * provider's joystick and mouse injection never reaches it: it reads the
 * block, as ataritt-doom's i_xpad.c does.
 *
 * The pad's buttons press the keys of Quake's default controls, so they
 * follow the player's bindings: the d-pad is the arrows, south and the
 * right trigger fire (Ctrl), east jumps (Space), west strafes (Alt), north
 * changes weapon (/), the shoulders strafe left and right (, and .), the
 * left trigger runs (Shift), select shows the scores (Tab), start is
 * Escape and the right stick's click centres the view (End). In the menus
 * the d-pad moves, south selects (Enter, or y to a question) and east goes
 * back (Escape, or n). With analogue sticks the left one moves and strafes
 * and the right one turns and looks, in proportion (IN_PadMove).
 *
 * Joystick 1 counts too, as a one-button pad (its fire is south), with or
 * without a provider.
 */

#include "quakedef.h"
#include "tt.h"
#include "xpad.h"

/* Below this a stick is centred; past it, it ramps from 0 */
#define STICK_DEAD		24
/* A left stick this far off centre is what set the d-pad bits (providers
 * fold the stick into them), so in play they don't walk and turn too */
#define STICK_FOLDED	32
/* Xpad's buttons are bits 0 to 16 */
#define PAD_BUTTONS		17
/* The IKBD's joystick byte: up, down, left and right are bits 0 to 3, as
 * XPAD_UP to XPAD_RIGHT are, and fire is bit 7 */
#define JOY_FIRE		0x80

enum {PLAY, MENU, ASK};

static const XPAD *xpad;
static XPAD_PAD pad;			/* the last read */
static int joy1;				/* joystick 1, from the IKBD */
static unsigned long held;		/* the buttons down, as posted */
static unsigned long seen;		/* the pad's down at any read since then */
static int held_key[PAD_BUTTONS];	/* the key each button down pressed */

/* From main, in user mode: xpad_find uses Supexec */
void IN_PadFind (void)
{
	if (!COM_CheckParm ("-noxpad"))
		xpad = xpad_find ();
}

void IN_PadInit (void)
{
	if (xpad)
		Con_Printf ("Xpad: %.40s, %i pads\n",
					xpad->provider ? xpad->provider : "a provider",
					xpad->pad_count);
}

/* The first pad plugged in. A read that tore on every try keeps the last
 * state, rather than letting go of everything for a frame. */
static void read_pad (void)
{
	XPAD_PAD p;
	int i;

	for (i = 0; i < xpad->pad_count; i++)
	{
		if (!xpad_read (xpad, i, &p))
			return;
		if (p.type != XPAD_TYPE_NONE)
		{
			pad = p;
			return;
		}
	}
	memset (&pad, 0, sizeof (pad));
}

/* What the buttons mean now: play, a menu, or a question (y or n) */
static int pad_mode (void)
{
	if (key_count < 0 || (key_dest == key_menu && M_Asking ()))
		return ASK;
	return key_dest == key_menu ? MENU : PLAY;
}

/* The pad's buttons, read now */
static unsigned long pad_buttons (void)
{
	unsigned long b;

	if (!xpad)
		return 0;
	read_pad ();
	b = pad.buttons & ((1UL << PAD_BUTTONS) - 1);
	/* in play an analogue left stick moves and strafes (IN_PadMove), so
	 * the d-pad bits folded from it must not walk and turn as well */
	if ((pad.flags & XPAD_PAD_ANALOG) && pad_mode () == PLAY
		&& (pad.lx >= STICK_FOLDED || pad.lx <= -STICK_FOLDED
			|| pad.ly >= STICK_FOLDED || pad.ly <= -STICK_FOLDED))
		b &= ~XPAD_DPAD;
	return b;
}

static unsigned long joy_buttons (void)
{
	return (joy1 & XPAD_DPAD) | (joy1 & JOY_FIRE ? XPAD_SOUTH : 0);
}

/* The key a button presses, or 0 */
static int button_key (unsigned long button, int mode)
{
	if (mode != PLAY)
	{
		switch (button)
		{
		case XPAD_UP:		return K_UPARROW;
		case XPAD_DOWN:		return K_DOWNARROW;
		case XPAD_LEFT:		return K_LEFTARROW;
		case XPAD_RIGHT:	return K_RIGHTARROW;
		case XPAD_SOUTH:
		case XPAD_TR2:		return mode == ASK ? 'y' : K_ENTER;
		case XPAD_EAST:		return mode == ASK ? 'n' : K_ESCAPE;
		case XPAD_START:	return K_ESCAPE;
		default:			return 0;
		}
	}
	switch (button)
	{
	case XPAD_UP:		return K_UPARROW;
	case XPAD_DOWN:		return K_DOWNARROW;
	case XPAD_LEFT:		return K_LEFTARROW;
	case XPAD_RIGHT:	return K_RIGHTARROW;
	case XPAD_SOUTH:
	case XPAD_TR2:		return K_CTRL;
	case XPAD_EAST:		return K_SPACE;
	case XPAD_WEST:		return K_ALT;
	case XPAD_NORTH:	return '/';
	case XPAD_TL:		return ',';
	case XPAD_TR:		return '.';
	case XPAD_TL2:		return K_SHIFT;
	case XPAD_SELECT:	return K_TAB;
	case XPAD_START:	return K_ESCAPE;
	case XPAD_THUMBR:	return K_END;
	default:			return 0;
	}
}

static qboolean key_held (int key)
{
	int i;

	for (i = 0; i < PAD_BUTTONS; i++)
		if (held_key[i] == key)
			return true;
	return false;
}

/* Presses and lets go of keys, from the buttons down before to those
 * down now. A button lets go of the key it pressed, even if the menu
 * opened or closed while it was down, and two buttons on one key (south
 * and the right trigger both fire) press it once. */
static void post (unsigned long now)
{
	unsigned long changed = now ^ held, bit;
	int i, key;

	for (i = 0, bit = 1; changed; i++, bit <<= 1)
	{
		if (!(changed & bit))
			continue;
		changed &= ~bit;
		if (now & bit)
		{
			key = button_key (bit, pad_mode ());
			if (key && !key_held (key))
				Key_Event (key, true);
			held_key[i] = key;
		}
		else
		{
			key = held_key[i];
			held_key[i] = 0;
			if (key && !key_held (key))
				Key_Event (key, false);
		}
	}
	held = now;
}

/* A joystick packet, in its turn among the keys (in_tt.c) */
void IN_PadJoystick (int data)
{
	joy1 = data;
	post (pad_buttons () | joy_buttons ());
}

/* At the renderer's extra updates (S_ExtraUpdate): at a few frames a
 * second, a button pressed and let go between two frames is seen here */
void IN_Accumulate (void)
{
	if (xpad)
		seen |= pad_buttons ();
}

/* Once a frame, after the keys (in_tt.c) */
void IN_PadFrame (void)
{
	unsigned long now, taps;

	if (!xpad)
		return;
	now = pad_buttons () | joy_buttons ();
	/* pressed and let go since the last frame: pressed, then let go */
	taps = seen & ~now & ~held;
	seen = 0;
	if (taps)
		post (held | taps);
	post (now);
}

/* A stick's axis past the dead zone, -1 to 1 from the zone's edge */
static float stick (int v)
{
	float a;

	if (v > -STICK_DEAD && v < STICK_DEAD)
		return 0;
	a = (v < 0 ? v + STICK_DEAD : v - STICK_DEAD) * (1.0f / (127 - STICK_DEAD));
	return a < -1 ? -1 : a > 1 ? 1 : a;
}

/* The analogue sticks, in play: the left one moves and strafes as fast as
 * the keys do, and the right one turns and looks, squared, for fine aim
 * near the centre and the keys' speed at the edge. As the look keys do,
 * looking stops the view drifting level, and Invert Mouse inverts it. */
void IN_PadMove (usercmd_t *cmd)
{
	float lx, ly, rx, ry, speed, aspeed;

	if (!xpad || key_dest != key_game || !(pad.flags & XPAD_PAD_ANALOG))
		return;
	lx = stick (pad.lx);
	ly = stick (pad.ly);
	rx = stick (pad.rx);
	ry = stick (pad.ry);
	if (in_speed.state & 1)
	{
		speed = cl_movespeedkey.value;
		aspeed = host_frametime * cl_anglespeedkey.value;
	}
	else
	{
		speed = 1;
		aspeed = host_frametime;
	}

	/* +y is down: pushed away, the stick walks forward */
	cmd->forwardmove -= speed * ly
		* (ly < 0 ? cl_forwardspeed.value : cl_backspeed.value);
	cmd->sidemove += speed * lx * cl_sidespeed.value;

	cl.viewangles[YAW] -= aspeed * cl_yawspeed.value * rx * fabs (rx);
	if (ry)
	{
		if (m_pitch.value < 0)
			ry = -ry;
		V_StopPitchDrift ();
		cl.viewangles[PITCH] += aspeed * cl_pitchspeed.value * ry * fabs (ry);
		if (cl.viewangles[PITCH] > 80)
			cl.viewangles[PITCH] = 80;
		if (cl.viewangles[PITCH] < -70)
			cl.viewangles[PITCH] = -70;
	}
}
